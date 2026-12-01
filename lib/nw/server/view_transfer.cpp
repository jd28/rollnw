#include "view_transfer.hpp"

#include "../util/error_context.hpp"

#include <algorithm>
#include <array>
#include <exception>

namespace nw::server {
namespace {
bool expired(uint64_t progress, uint64_t now) { return now < progress || now - progress >= view_transfer_lease_ms; }
size_t storage_limit(ViewKind kind)
{
    if (kind == ViewKind::area_membership_delta) { return area_membership_delta_bytes_limit; }
    if (kind == ViewKind::area_tile_delta) { return area_tile_delta_bytes_limit; }
    if (kind == ViewKind::area_spatial_delta) { return area_spatial_delta_bytes_limit; }
    if (kind == ViewKind::object) { return object_view_bytes_limit; }
    if (kind == ViewKind::object_visuals) { return view_bytes_limit; }
    return kind == ViewKind::area                                                             ? view_bytes_limit
        : kind == ViewKind::lists                                                             ? object_list_bytes_limit
        : kind == ViewKind::variables                                                         ? scalar_variable_bytes_limit
        : kind == ViewKind::propset_manifest                                                  ? propset_manifest_view_bytes_limit
        : kind == ViewKind::propset_baseline                                                  ? propset_baseline_view_bytes_limit
        : kind == ViewKind::inventory_pages                                                   ? inventory_view_bytes_limit
        : kind == ViewKind::item_icons                                                        ? item_icon_view_bytes_limit
        : kind == ViewKind::information_records                                               ? information_records_bytes_limit
        : kind == ViewKind::rule_catalogue_manifest || kind == ViewKind::rule_catalogue_pages ? rule_catalogue_view_bytes_limit
                                                                                              : object_inspection_bytes_limit;
}
void release(ViewSendState& state)
{
    std::string{}.swap(state.bytes);
    std::string{}.swap(state.last.payload);
    state.last = {};
}
void release(ViewReceiveState& state)
{
    std::string{}.swap(state.bytes);
    std::string{}.swap(state.last.payload);
    state.last = {};
    state.pending = false;
}
template <typename State>
ViewTransferStatus fail(State& state, ViewTransferStatus status)
{
    release(state);
    state.phase = ViewTransferPhase::failed;
    return status;
}
ViewTransferStatus expire(ViewSendState& state, uint64_t now)
{
    if (state.phase == ViewTransferPhase::active && expired(state.progress_ms, now)) {
        return fail(state, ViewTransferStatus::expired);
    }
    return state.phase == ViewTransferPhase::complete ? ViewTransferStatus::complete : ViewTransferStatus::ok;
}
bool capacities(size_t count, size_t input, size_t output, size_t results)
{
    return count <= view_batch_limit && count == input && count == output && count == results;
}

ViewTransferStatus emit_next_part(ViewSendState& state, uint32_t offset, ViewTransferMessage& reply, uint64_t now)
{
    const auto count = static_cast<uint32_t>(std::min<size_t>(workspace_frame_decoded_limit, state.begin.total - offset));
    const std::string_view input{state.bytes.data() + offset, count};
    ViewTransferMessage part{ViewTransferOp::part, state.begin.key, state.begin.total, offset, count, {}};
    WorkspaceFrameStatus status;
    if (!encode_workspace_frames(std::span{&input, 1}, std::span{&part.payload, 1}, std::span{&status, 1})) {
        return fail(state, ViewTransferStatus::codec_failure);
    }
    state.last = std::move(part);
    state.sent_offset = offset + count;
    state.progress_ms = now;
    reply = state.last;
    return ViewTransferStatus::ok;
}

ViewTransferStatus advance_send(ViewSendState& state, ViewTransferMessage& reply, uint64_t now)
{
    if (state.phase != ViewTransferPhase::active || !state.window_bytes) {
        return state.phase == ViewTransferPhase::complete ? ViewTransferStatus::complete : ViewTransferStatus::ok;
    }
    if (expire(state, now) == ViewTransferStatus::expired) { return ViewTransferStatus::expired; }
    if (!valid_view_transfer_window(state.window_bytes) || state.acked_offset > state.sent_offset
        || state.sent_offset > state.begin.total) {
        return fail(state, ViewTransferStatus::invalid);
    }
    if (state.sent_offset == state.begin.total
        || state.sent_offset - state.acked_offset >= state.window_bytes) {
        return ViewTransferStatus::ok;
    }
    return emit_next_part(state, state.sent_offset, reply, now);
}

ViewTransferStatus request(ViewSendState& state, const ViewTransferMessage& message, ViewTransferMessage& reply, uint64_t now)
{
    if (message.key != state.begin.key) { return ViewTransferStatus::stale; }
    if (expire(state, now) == ViewTransferStatus::expired) { return ViewTransferStatus::expired; }
    std::string error;
    if (!valid_view_transfer_message(message, error) || message.total != state.begin.total) {
        return fail(state, ViewTransferStatus::invalid);
    }
    if (message.op == ViewTransferOp::cancel) { return fail(state, ViewTransferStatus::cancelled); }
    if (message.op != ViewTransferOp::request) { return fail(state, ViewTransferStatus::invalid); }
    if (state.phase == ViewTransferPhase::complete && message.offset == message.total) { return ViewTransferStatus::complete; }
    if (state.phase != ViewTransferPhase::active) { return ViewTransferStatus::stale; }
    if (state.window_bytes > 0) {
        if (!valid_view_transfer_window(state.window_bytes)) { return fail(state, ViewTransferStatus::invalid); }
        if (message.offset == message.total) {
            if (state.sent_offset != message.total) { return fail(state, ViewTransferStatus::invalid); }
            release(state);
            state.acked_offset = message.total;
            state.phase = ViewTransferPhase::complete;
            return ViewTransferStatus::complete;
        }
        if (message.offset > state.sent_offset || message.offset < state.acked_offset) {
            return fail(state, ViewTransferStatus::invalid);
        }
        state.acked_offset = message.offset;
        state.progress_ms = now;
        return ViewTransferStatus::ok;
    }
    if (state.last.op == ViewTransferOp::part && message.offset == state.last.offset) {
        reply = state.last;
        return ViewTransferStatus::ok;
    }
    const uint32_t next = state.last.offset + state.last.decoded;
    if (message.offset != next) { return fail(state, ViewTransferStatus::invalid); }
    if (next == message.total) {
        release(state);
        state.acked_offset = message.total;
        state.phase = ViewTransferPhase::complete;
        return ViewTransferStatus::complete;
    }
    state.acked_offset = next;
    return emit_next_part(state, next, reply, now);
}

ViewTransferStatus receive(ViewReceiveState& state, const ViewTransferMessage& message, ViewSnapshot& output, uint64_t now)
{
    if (message.key != state.expected) { return ViewTransferStatus::stale; }
    if (state.phase == ViewTransferPhase::active && expired(state.progress_ms, now)) {
        return fail(state, ViewTransferStatus::expired);
    }
    if (state.phase != ViewTransferPhase::active && state.phase != ViewTransferPhase::complete) { return ViewTransferStatus::stale; }
    std::string error;
    if (!valid_view_transfer_message(message, error) || (state.total && message.total != state.total)) {
        return fail(state, ViewTransferStatus::invalid);
    }
    if (message.op == ViewTransferOp::cancel) { return fail(state, ViewTransferStatus::cancelled); }
    if (message.op == ViewTransferOp::begin) {
        if (!state.total) {
            if (message.total > storage_limit(state.expected.kind)) { return fail(state, ViewTransferStatus::invalid); }
            state.bytes.reserve(message.total);
            state.total = message.total;
            state.progress_ms = now;
        }
        return ViewTransferStatus::ok;
    }
    if (message.op != ViewTransferOp::part || !state.total) { return fail(state, ViewTransferStatus::invalid); }
    if (state.last.op == ViewTransferOp::part && message.offset == state.last.offset) {
        if (message != state.last) { return fail(state, ViewTransferStatus::invalid); }
        // Re-send the final receipt if the sender repeated its final part.
        if (state.phase == ViewTransferPhase::complete) { state.pending = false; }
        return ViewTransferStatus::ok;
    }
    if (state.window_bytes > 0) {
        if (state.phase != ViewTransferPhase::active || !valid_view_transfer_window(state.window_bytes)
            || message.offset != state.offset || state.offset < state.acked_offset
            || (state.offset - state.acked_offset) >= state.window_bytes) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.phase != ViewTransferPhase::active || !state.pending || message.offset != state.offset) {
        return fail(state, ViewTransferStatus::invalid);
    }
    std::string decoded;
    const std::string_view input{message.payload};
    WorkspaceFrameStatus status;
    if (!decode_workspace_frames(std::span{&input, 1}, std::span{&decoded, 1}, std::span{&status, 1}) || decoded.size() != message.decoded) {
        return fail(state, ViewTransferStatus::codec_failure);
    }
    state.bytes.append(decoded);
    state.offset += message.decoded;
    state.last = message;
    state.pending = false;
    state.progress_ms = now;
    if (state.offset != state.total) { return ViewTransferStatus::ok; }

    const std::string_view bytes{state.bytes};
    ViewSnapshot staged;
    if (state.expected.kind == ViewKind::object_visuals) {
        auto& snapshot = staged.emplace<ObjectVisualSnapshot>();
        if (!decode_object_visuals({&bytes, 1}, {&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::area) {
        auto& snapshot = staged.emplace<AreaViewSnapshot>();
        if (!decode_area_views(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::area_spatial_delta) {
        auto& snapshot = staged.emplace<AreaSpatialDelta>();
        if (!decode_area_spatial_deltas(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::area_membership_delta) {
        auto& snapshot = staged.emplace<AreaMembershipDelta>();
        if (!decode_area_membership_deltas(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::area_tile_delta) {
        auto& snapshot = staged.emplace<AreaTileDelta>();
        if (!decode_area_tile_deltas(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::inspections) {
        auto& snapshot = staged.emplace<InspectionViewSnapshot>();
        if (!decode_inspection_views(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::lists) {
        auto& snapshot = staged.emplace<ListViewSnapshot>();
        if (!decode_list_views(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::module) {
        auto& snapshot = staged.emplace<ModuleViewSnapshot>();
        if (!decode_module_views(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::variables) {
        auto& snapshot = staged.emplace<VariableViewSnapshot>();
        if (!decode_variable_views(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::propset_manifest) {
        auto& snapshot = staged.emplace<PropsetManifestView>();
        if (!decode_propset_manifest_views(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::propset_baseline) {
        auto& snapshot = staged.emplace<PropsetBaselineView>();
        if (!decode_propset_baseline_views(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::inventory_pages) {
        auto& snapshot = staged.emplace<InventoryPageSnapshot>();
        if (!decode_inventory_views(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::item_icons) {
        auto& snapshot = staged.emplace<ItemIconViewSnapshot>();
        if (!decode_item_icon_views(std::span{&bytes, 1}, std::span{&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::rule_catalogue_manifest) {
        auto& snapshot = staged.emplace<RuleCatalogueManifestView>();
        if (!decode_rule_catalogue_manifests({&bytes, 1}, {&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::rule_catalogue_pages) {
        auto& snapshot = staged.emplace<RuleCataloguePagesView>();
        if (!decode_rule_catalogue_pages({&bytes, 1}, {&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::object) {
        auto& snapshot = staged.emplace<ObjectViewSnapshot>();
        if (!decode_object_views({&bytes, 1}, {&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else if (state.expected.kind == ViewKind::information_records) {
        auto& snapshot = staged.emplace<InformationRecordsView>();
        if (!decode_information_records({&bytes, 1}, {&snapshot, 1}, error) || snapshot.context != state.expected.context) {
            return fail(state, ViewTransferStatus::invalid);
        }
    } else {
        return fail(state, ViewTransferStatus::invalid);
    }
    output = std::move(staged);
    std::string{}.swap(state.bytes);
    state.phase = ViewTransferPhase::complete;
    return ViewTransferStatus::complete;
}
} // namespace

bool prepare_view_sends(std::span<const ViewSnapshot> input, std::span<ViewSendState> output, uint64_t now, std::string& error)
{
    ERRARE("[server/view_transfer] prepare_view_sends input={} output={}", input.size(), output.size());
    error.clear();
    if (input.size() != output.size() || input.size() > view_batch_limit) {
        error = error_with_context("Invalid view send batch capacity");
        return false;
    }
    try {
        std::array<ViewSendState, view_batch_limit> staged;
        size_t bytes = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            auto& state = staged[i];
            bool ok = false;
            if (const auto* area = std::get_if<AreaViewSnapshot>(&input[i])) {
                ok = encode_area_views(std::span{area, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::area, area->context};
            } else if (const auto* delta = std::get_if<AreaSpatialDelta>(&input[i])) {
                ok = encode_area_spatial_deltas(std::span{delta, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::area_spatial_delta, delta->context};
            } else if (const auto* membership = std::get_if<AreaMembershipDelta>(&input[i])) {
                ok = encode_area_membership_deltas(std::span{membership, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::area_membership_delta, membership->context};
            } else if (const auto* tile_delta = std::get_if<AreaTileDelta>(&input[i])) {
                ok = encode_area_tile_deltas(std::span{tile_delta, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::area_tile_delta, tile_delta->context};
            } else if (const auto* inspections = std::get_if<InspectionViewSnapshot>(&input[i])) {
                ok = encode_inspection_views(std::span{inspections, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::inspections, inspections->context};
            } else if (const auto* lists = std::get_if<ListViewSnapshot>(&input[i])) {
                ok = encode_list_views(std::span{lists, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::lists, lists->context};
            } else if (const auto* module = std::get_if<ModuleViewSnapshot>(&input[i])) {
                ok = encode_module_views(std::span{module, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::module, module->context};
            } else if (const auto* variables = std::get_if<VariableViewSnapshot>(&input[i])) {
                ok = encode_variable_views(std::span{variables, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::variables, variables->context};
            } else if (const auto* manifest = std::get_if<PropsetManifestView>(&input[i])) {
                ok = encode_propset_manifest_views(std::span{manifest, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::propset_manifest, manifest->context};
            } else if (const auto* baseline = std::get_if<PropsetBaselineView>(&input[i])) {
                ok = encode_propset_baseline_views(std::span{baseline, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::propset_baseline, baseline->context};
            } else if (const auto* inventory = std::get_if<InventoryPageSnapshot>(&input[i])) {
                ok = encode_inventory_views(std::span{inventory, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::inventory_pages, inventory->context};
            } else if (const auto* icons = std::get_if<ItemIconViewSnapshot>(&input[i])) {
                ok = encode_item_icon_views(std::span{icons, 1}, std::span{&state.bytes, 1}, error);
                state.begin.key = {ViewKind::item_icons, icons->context};
            } else if (const auto* catalogue_manifest = std::get_if<RuleCatalogueManifestView>(&input[i])) {
                ok = encode_rule_catalogue_manifests({catalogue_manifest, 1}, {&state.bytes, 1}, error);
                state.begin.key = {ViewKind::rule_catalogue_manifest, catalogue_manifest->context};
            } else if (const auto* catalogue_pages = std::get_if<RuleCataloguePagesView>(&input[i])) {
                ok = encode_rule_catalogue_pages({catalogue_pages, 1}, {&state.bytes, 1}, error);
                state.begin.key = {ViewKind::rule_catalogue_pages, catalogue_pages->context};
            } else if (const auto* visuals = std::get_if<ObjectVisualSnapshot>(&input[i])) {
                ok = encode_object_visuals({visuals, 1}, {&state.bytes, 1}, error);
                state.begin.key = {ViewKind::object_visuals, visuals->context};
            } else if (const auto* object = std::get_if<ObjectViewSnapshot>(&input[i])) {
                ok = encode_object_views({object, 1}, {&state.bytes, 1}, error);
                state.begin.key = {ViewKind::object, object->context};
            } else if (const auto* records = std::get_if<InformationRecordsView>(&input[i])) {
                ok = encode_information_records({records, 1}, {&state.bytes, 1}, error);
                state.begin.key = {ViewKind::information_records, records->context};
            } else {
                error = error_with_context("Empty view snapshot");
            }
            if (!ok) { return false; }
            if (state.bytes.size() > storage_limit(state.begin.key.kind)) {
                error = error_with_context("View send allocation exceeds storage limit");
                return false;
            }
            // The encoder grows its buffer geometrically. Trim excess geometric growth
            // after staging has finished without rejecting small std::string alignment
            // rounding (e.g. libc++ / MSVC 16-byte capacity quanta).
            if (state.bytes.capacity() > storage_limit(state.begin.key.kind)) { state.bytes.shrink_to_fit(); }
            if (state.bytes.size() > view_bytes_limit - bytes) {
                error = error_with_context("View send batch exceeds storage limit");
                return false;
            }
            bytes += state.bytes.size();
            state.begin.op = ViewTransferOp::begin;
            state.begin.total = static_cast<uint32_t>(state.bytes.size());
            state.progress_ms = now;
            state.phase = ViewTransferPhase::active;
        }
        for (size_t i = 0; i < input.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool expect_view_receives(std::span<const ViewTransferKey> input, std::span<ViewReceiveState> output, uint64_t now, std::string& error)
{
    ERRARE("[server/view_transfer] expect_view_receives input={} output={}", input.size(), output.size());
    error.clear();
    if (input.size() != output.size() || input.size() > view_batch_limit) {
        error = error_with_context("Invalid view receive batch capacity");
        return false;
    }
    for (const auto& key : input) {
        if (!valid_view_transfer_message({ViewTransferOp::begin, key, 32, 0, 0, {}}, error)) { return false; }
    }
    std::array<ViewTransferKey, view_batch_limit> keys;
    std::copy(input.begin(), input.end(), keys.begin());
    for (size_t i = 0; i < input.size(); ++i) {
        release(output[i]);
        output[i] = {};
        output[i].expected = keys[i];
        output[i].progress_ms = now;
        output[i].phase = ViewTransferPhase::active;
    }
    return true;
}

bool handle_view_requests(std::span<ViewSendState> states, std::span<const ViewTransferMessage> input,
    std::span<ViewTransferMessage> replies, std::span<ViewTransferStatus> results, uint64_t now)
{
    if (!capacities(states.size(), input.size(), replies.size(), results.size())) { return false; }
    for (size_t i = 0; i < states.size(); ++i) {
        replies[i] = {};
        try {
            results[i] = request(states[i], input[i], replies[i], now);
        } catch (const std::exception&) {
            results[i] = fail(states[i], ViewTransferStatus::codec_failure);
            replies[i] = {};
        }
    }
    return true;
}

bool advance_view_sends(std::span<ViewSendState> states, std::span<ViewTransferMessage> replies,
    std::span<ViewTransferStatus> results, uint64_t now)
{
    if (!capacities(states.size(), states.size(), replies.size(), results.size())) { return false; }
    for (size_t i = 0; i < states.size(); ++i) {
        replies[i] = {};
        try {
            results[i] = advance_send(states[i], replies[i], now);
        } catch (const std::exception&) {
            results[i] = fail(states[i], ViewTransferStatus::codec_failure);
            replies[i] = {};
        }
    }
    return true;
}

bool receive_view_parts(std::span<ViewReceiveState> states, std::span<const ViewTransferMessage> input,
    std::span<ViewSnapshot> output, std::span<ViewTransferStatus> results, uint64_t now)
{
    if (!capacities(states.size(), input.size(), output.size(), results.size())) { return false; }
    for (size_t i = 0; i < states.size(); ++i) {
        try {
            results[i] = receive(states[i], input[i], output[i], now);
        } catch (const std::exception&) {
            results[i] = fail(states[i], ViewTransferStatus::codec_failure);
        }
    }
    return true;
}

bool next_view_requests(std::span<ViewReceiveState> states, std::span<ViewTransferMessage> output,
    std::span<ViewTransferStatus> results, uint64_t now)
{
    if (!capacities(states.size(), states.size(), output.size(), results.size())) { return false; }
    for (size_t i = 0; i < states.size(); ++i) {
        auto& state = states[i];
        output[i] = {};
        results[i] = ViewTransferStatus::ok;
        if (state.phase == ViewTransferPhase::active && expired(state.progress_ms, now)) {
            results[i] = fail(state, ViewTransferStatus::expired);
        } else if (state.window_bytes > 0) {
            if (!valid_view_transfer_window(state.window_bytes)) {
                results[i] = fail(state, ViewTransferStatus::invalid);
            } else if (state.phase == ViewTransferPhase::complete && state.total && !state.pending) {
                output[i] = {ViewTransferOp::request, state.expected, state.total, state.total, 0, {}};
                state.acked_offset = state.total;
                state.pending = true;
            } else if (state.phase == ViewTransferPhase::active && state.total
                && state.offset > state.acked_offset
                && (state.offset - state.acked_offset) >= (state.window_bytes / 2)) {
                output[i] = {ViewTransferOp::request, state.expected, state.total, state.offset, 0, {}};
                state.acked_offset = state.offset;
            }
        } else if ((state.phase == ViewTransferPhase::active || state.phase == ViewTransferPhase::complete) && state.total && !state.pending) {
            output[i] = {ViewTransferOp::request, state.expected, state.total, state.offset, 0, {}};
            state.pending = true;
        }
    }
    return true;
}

bool expire_view_sends(std::span<ViewSendState> states, std::span<ViewTransferStatus> results, uint64_t now)
{
    if (states.size() > view_batch_limit || states.size() != results.size()) { return false; }
    for (size_t i = 0; i < states.size(); ++i) {
        results[i] = expire(states[i], now);
    }
    return true;
}
} // namespace nw::server
