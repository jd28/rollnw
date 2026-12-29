#include "browser_authoring.hpp"
#include "object_edits.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>

namespace nw::toolset {
namespace {
using namespace server;

bool resolved_variable_name(std::string_view requested, std::string_view received)
{
    if (received == requested) { return true; }
    if (!received.starts_with(requested)) { return false; }
    auto suffix = received.substr(requested.size());
    if (suffix.size() < 2 || suffix.front() != '_' || suffix[1] == '0') { return false; }
    suffix.remove_prefix(1);
    size_t number = 0;
    const auto parsed = std::from_chars(suffix.data(), suffix.data() + suffix.size(), number);
    return parsed.ec == std::errc{} && parsed.ptr == suffix.data() + suffix.size() && number >= 2;
}

bool same_spatial_value(glm::vec3 a, glm::vec3 b)
{
    for (int i = 0; i < 3; ++i) {
        if (std::bit_cast<uint32_t>(a[i]) != std::bit_cast<uint32_t>(b[i])) { return false; }
    }
    return true;
}

bool same_spawn_points(std::span<const ObjectSpawnPoint> a, std::span<const ObjectSpawnPoint> b)
{
    return std::ranges::equal(a, b, [](const auto& lhs, const auto& rhs) {
        return same_spatial_value(lhs.position, rhs.position)
            && std::bit_cast<uint32_t>(lhs.orientation) == std::bit_cast<uint32_t>(rhs.orientation);
    });
}

bool same_record_values(const smalls::RecordPage& left, const smalls::RecordPage& right)
{
    return left.schema == right.schema && left.total == right.total && left.first == right.first
        && left.count == right.count && left.columns == right.columns && left.integers == right.integers
        && left.booleans == right.booleans && left.strings == right.strings && left.objects == right.objects
        && std::ranges::equal(left.reals, right.reals,
            [](float a, float b) { return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b); });
}

bool changed_assignments(const ObjectAssignmentBatch& batch)
{
    return std::ranges::any_of(batch.records.fields, [](const auto& row) { return !same_record_values(row.expected, row.desired); })
        || batch.arrays.expected.integers != batch.arrays.desired.integers
        || batch.arrays.expected.booleans != batch.arrays.desired.booleans
        || batch.arrays.expected.resources != batch.arrays.desired.resources
        || !std::ranges::equal(batch.arrays.expected.reals, batch.arrays.desired.reals,
            [](float a, float b) { return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b); })
        || std::ranges::any_of(batch.arrays.fields, [](const auto& row) { return row.before_count != row.after_count; })
        || batch.propsets.expected.integers != batch.propsets.desired.integers
        || batch.propsets.expected.booleans != batch.propsets.desired.booleans
        || !std::ranges::equal(batch.propsets.expected.reals, batch.propsets.desired.reals,
            [](float a, float b) { return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b); })
        || std::ranges::any_of(batch.tiles.fields, [](const auto& row) { return row.expected != row.desired; })
        || std::ranges::any_of(batch.placements, [](const auto& row) { return row.expected != row.desired; })
        || std::ranges::any_of(batch.localized, [](const auto& row) {
               return row.expected_present != row.desired_present || row.expected != row.desired;
           })
        || std::ranges::any_of(batch.strrefs, [](const auto& row) { return row.expected != row.desired; }) || std::ranges::any_of(batch.strings, [](const auto& row) { return row.expected != row.desired; }) || std::ranges::any_of(batch.spatial, [](const auto& row) { return !same_spatial_value(row.expected, row.desired); }) || std::ranges::any_of(batch.spawns, [](const auto& row) { return !same_spawn_points(row.expected, row.desired); }) || std::ranges::any_of(batch.variables, [](const auto& row) {
               return row.values.expected_present != row.values.desired_present || row.values.expected != row.values.desired
                   || std::bit_cast<uint32_t>(row.values.expected.floating) != std::bit_cast<uint32_t>(row.values.desired.floating);
           });
}

void idle(const BrowserAuthoring& state)
{
    require_with_context(state.phase == BrowserAuthoringPhase::ready && state.outgoing.empty() && !state.pending,
        "Authoring requires an idle, reconciled stream");
}
bool fail(BrowserAuthoring& state, std::string& error, const std::exception& ex)
{
    error = error_with_context(ex.what());
    state.diagnostic = error;
    state.phase = BrowserAuthoringPhase::failed;
    state.outgoing.clear();
    state.captured.reset();
    return false;
}
void matches(const WorkspaceCaptureQuery& query, const WorkspaceCaptureReply& reply)
{
    require_with_context(query.request == reply.request && query.world == reply.assignments.propsets.world
            && query.generation == reply.assignments.propsets.generation,
        "Capture reply differs from the requested epoch or correlation");
    if (reply.status != WorkspaceCaptureStatus::ready) { return; }
    require_with_context(query.preview_area == reply.preview_area,
        "Capture preview destination differs from the requested Area");
    if (!query.preview_sources.empty()) { return; }
    const auto& rows = reply.assignments;
    require_with_context(rows.records.fields.size() == query.records.size(), "Capture record selection count differs");
    for (size_t i = 0; i < query.records.size(); ++i) {
        require_with_context(rows.records.fields[i].target == query.records[i], "Capture record selection differs");
    }
    require_with_context(rows.arrays.fields.size() == query.arrays.size(), "Capture array selection count differs");
    for (size_t i = 0; i < query.arrays.size(); ++i) {
        require_with_context(rows.arrays.fields[i].target == query.arrays[i], "Capture array selection differs");
    }
    require_with_context(rows.propsets.fields.size() == query.primitives.size(), "Capture primitive selection count differs");
    require_with_context(rows.dependencies.fields.size() == query.dependencies.size(), "Capture dependency selection count differs");
    for (size_t i = 0; i < query.dependencies.size(); ++i) {
        const auto& selected = query.dependencies[i];
        const auto& received = rows.dependencies.fields[i];
        require_with_context(selected.target == received.target && selected.first == received.first && selected.count == received.count,
            "Capture dependency selection differs");
    }
    for (size_t i = 0; i < query.primitives.size(); ++i) {
        const auto& selected = query.primitives[i];
        const auto& received = rows.propsets.fields[i];
        require_with_context(selected.target == received.target && selected.first == received.first && selected.count == received.count,
            "Capture primitive selection differs");
    }
    require_with_context(rows.spatial.size() == query.spatial.size(), "Capture spatial selection count differs");
    for (size_t i = 0; i < query.spatial.size(); ++i) {
        require_with_context(rows.spatial[i].target == query.spatial[i], "Capture spatial selection differs");
    }
    require_with_context(rows.spawns.size() == query.spawns.size(), "Capture spawn selection count differs");
    for (size_t i = 0; i < query.spawns.size(); ++i) {
        require_with_context(rows.spawns[i].target == query.spawns[i], "Capture spawn owner differs");
    }
    require_with_context(rows.variables.size() == query.variables.size(), "Capture variable selection count differs");
    for (size_t i = 0; i < query.variables.size(); ++i) {
        const auto& selected = query.variables[i];
        const auto& received = rows.variables[i];
        const bool new_name = !query.variable_new_names.empty() && query.variable_new_names[i];
        require_with_context(received.owner == selected.owner
                && (new_name ? !received.values.expected_present && resolved_variable_name(selected.name, received.values.expected.name)
                             : received.values.expected.name == selected.name)
                && received.values.expected.type == selected.type,
            "Capture variable selection differs");
    }
    require_with_context(rows.placements.size() == query.placements.size(), "Capture placement selection count differs");
    for (size_t i = 0; i < query.placements.size(); ++i) {
        require_with_context(rows.placements[i].target == query.placements[i], "Capture placement selection differs");
    }
    require_with_context(rows.tiles.grids == query.tile_grids && rows.tiles.fields.size() == query.tiles.size(),
        "Capture tile grid or selection count differs");
    for (size_t i = 0; i < query.tiles.size(); ++i) {
        require_with_context(rows.tiles.fields[i].target == query.tiles[i], "Capture tile selection differs");
    }
    size_t localized = 0, references = 0, strings = 0;
    std::array<uint32_t, object_locstring_batch_limit> fields{};
    require_with_context(query.texts.size() <= fields.size(), "Capture text selections exceed capacity");
    for (size_t i = 0; i < query.texts.size(); ++i) {
        const auto& selected = query.texts[i];
        if (selected.translation == plain_text_selector) {
            require_with_context(strings < rows.strings.size() && rows.strings[strings].target.owner == selected.owner,
                "Capture plain-string owner/count differs");
            fields[i] = rows.strings[strings++].target.field;
        } else if (selected.translation == UINT32_MAX) {
            require_with_context(references < rows.strrefs.size() && rows.strrefs[references].target.owner == selected.owner,
                "Capture reference owner/count differs");
            fields[i] = rows.strrefs[references++].target.field;
        } else {
            require_with_context(localized < rows.localized.size() && rows.localized[localized].target.owner == selected.owner
                    && rows.localized[localized].target.translation == selected.translation,
                "Capture translation owner/count differs");
            fields[i] = rows.localized[localized++].target.field;
        }
        for (size_t j = 0; j < i; ++j) {
            require_with_context((selected.field == query.texts[j].field) == (fields[i] == fields[j]),
                "Capture declared names have inconsistent field IDs");
        }
    }
    require_with_context(localized == rows.localized.size() && references == rows.strrefs.size() && strings == rows.strings.size(), "Capture contains unrequested text selectors");
}

void accept(BrowserAuthoring& state, const WorkspaceReady& ready)
{
    require_with_context(state.phase == BrowserAuthoringPhase::discovering && ready.context.world == state.world,
        "Unexpected authoring readiness");
    if (ready.typed_version != 1 || !ready.can_edit) {
        state.phase = BrowserAuthoringPhase::failed;
        state.diagnostic = "Server has not enabled typed authoring";
        return;
    }
    require_with_context(!state.stream || state.context.store_token == ready.context.store_token,
        "Workspace store changed; retained authoring state cannot be resumed");
    const bool resume = state.stream != 0;
    const WorkspaceStreamMessage request{resume ? WorkspaceStreamKind::resume : WorkspaceStreamKind::open,
        ready.context, state.stream, resume ? state.secret : std::string{}};
    std::string wire;
    require_with_context(encode_workspace_streams({&request, 1}, {&wire, 1}), "Cannot encode authoring stream request");
    state.context = ready.context;
    state.outgoing = std::move(wire);
    state.phase = resume ? BrowserAuthoringPhase::resuming : BrowserAuthoringPhase::opening;
}

void accept(BrowserAuthoring& state, const WorkspaceStreamMessage& message)
{
    const bool resume = state.phase == BrowserAuthoringPhase::resuming;
    require_with_context((resume || state.phase == BrowserAuthoringPhase::opening) && message.context == state.context
            && message.kind == (resume ? WorkspaceStreamKind::resumed : WorkspaceStreamKind::opened),
        "Unexpected authoring stream reply");
    if (message.status != WorkspaceStreamStatus::ok) {
        state.phase = BrowserAuthoringPhase::failed;
        state.diagnostic = "Authoring stream is unavailable or already in use";
        return;
    }
    require_with_context(!resume || message.stream == state.stream, "Resumed authoring stream differs");
    std::string wire;
    if (state.pending) {
        require_with_context(encode_workspace_queries({&state.pending_key, 1}, {&wire, 1}), "Cannot query pending authoring outcome");
    } else if (state.acknowledgment) {
        require_with_context(encode_workspace_acknowledgments({&*state.acknowledgment, 1}, {&wire, 1}), "Cannot acknowledge authoring outcome");
    }
    state.stream = message.stream;
    if (!resume) { state.secret = message.secret; }
    state.outgoing = std::move(wire);
    state.phase = state.pending ? BrowserAuthoringPhase::reconciling : BrowserAuthoringPhase::ready;
}

void accept(BrowserAuthoring& state, const WorkspaceOutcomeReply& reply)
{
    require_with_context(state.pending && (state.phase == BrowserAuthoringPhase::submitting || state.phase == BrowserAuthoringPhase::reconciling),
        "Unexpected authoring outcome");
    const auto& key = state.pending_key;
    require_with_context(key.store_token == reply.request.store_token && key.stream == reply.request.stream
            && key.sequence == reply.request.sequence && key.digest == reply.request.digest,
        "Authoring outcome identity differs");
    const auto status = reply.outcome.status;
    if (status == WorkspaceOutcomeStatus::unknown || status == WorkspaceOutcomeStatus::expired) {
        state.phase = BrowserAuthoringPhase::failed;
        state.diagnostic = "Authoring outcome is unknown or expired; pending intent retained";
        return;
    }
    std::string wire;
    std::optional<WorkspaceOutcomeAcknowledgment> ack;
    if (status != WorkspaceOutcomeStatus::not_committed) {
        ack = WorkspaceOutcomeAcknowledgment{key.store_token, {key.stream, key.sequence}};
        require_with_context(encode_workspace_acknowledgments({&*ack, 1}, {&wire, 1}), "Cannot encode authoring outcome acknowledgment");
    }
    auto outcome = reply;
    auto history = state.history;
    std::erase_if(history, [&](const auto& row) {
        return std::ranges::find(reply.outcome.expired_history, row.reference.operation) != reply.outcome.expired_history.end();
    });
    const auto& pending = *state.pending;
    if (status == WorkspaceOutcomeStatus::committed && pending.assignments.propsets.world == state.world
        && pending.assignments.propsets.generation == state.generation) {
        if (pending.kind == WorkspaceIntentKind::compensate) {
            const auto entry = std::ranges::find(history, pending.compensation.reference, &ObjectHistorySelection::reference);
            if (entry != history.end()) {
                entry->transition = key.sequence;
                entry->phase = pending.compensation.phase == ObjectHistoryPhase::applied ? ObjectHistoryPhase::undone : ObjectHistoryPhase::applied;
            }
        } else {
            std::erase_if(history, [&](const auto& row) {
                return std::ranges::find(pending.discards, row.reference) != pending.discards.end();
            });
            if (changed_assignments(pending.assignments) || !pending.members.empty() || !pending.drop.poses.empty()
                || !pending.resource_records.empty() || !pending.equipment.empty()
                || !pending.container_removals.empty() || !pending.container_placements.empty()) {
                if (history.size() == object_history_entries_limit) { history.erase(history.begin()); }
                history.push_back({{key.stream, key.sequence}, key.sequence, ObjectHistoryPhase::applied});
            }
        }
    }
    auto diagnostic = status == WorkspaceOutcomeStatus::not_committed && reply.outcome.diagnostic.empty()
        ? std::string{"Edit was not committed; capture current values before retrying"}
        : reply.outcome.diagnostic;
    state.outcome = std::move(outcome);
    state.history = std::move(history);
    state.diagnostic = std::move(diagnostic);
    if (ack) { state.next_sequence = key.sequence + 1; }
    state.acknowledgment = std::move(ack);
    state.outgoing = std::move(wire);
    state.pending.reset();
    state.pending_key = {};
    state.captured.reset();
    state.phase = BrowserAuthoringPhase::ready;
}

void accept(BrowserAuthoring& state, const WorkspaceOutcomeAcknowledgment& reply)
{
    require_with_context(state.acknowledgment && state.acknowledgment->store_token == reply.store_token
            && state.acknowledgment->applied.stream == reply.applied.stream && state.acknowledgment->applied.sequence == reply.applied.sequence,
        "Unexpected authoring outcome acknowledgment");
    state.acknowledgment.reset();
}

void accept(BrowserAuthoring& state, const WorkspaceLifecycleReply& reply)
{
    require_with_context(state.pending_lifecycle && state.pending_lifecycle->request == reply.request
            && state.pending_lifecycle->kind == reply.kind,
        "Unexpected workspace lifecycle reply");
    state.pending_lifecycle.reset();
    state.lifecycle_reply = reply;
    state.diagnostic = reply.ok ? std::string{} : reply.diagnostic;
}
} // namespace

std::string_view browser_authoring_notice(const BrowserAuthoring& state) noexcept
{
    switch (state.phase) {
    case BrowserAuthoringPhase::disconnected:
        return state.pending ? "Disconnected — edit confirmation pending" : "Disconnected — editing unavailable";
    case BrowserAuthoringPhase::discovering:
    case BrowserAuthoringPhase::opening:
    case BrowserAuthoringPhase::resuming:
        return state.pending ? "Reconnecting — edit confirmation pending" : "Connecting editor...";
    case BrowserAuthoringPhase::submitting:
        return "Saving edit on server...";
    case BrowserAuthoringPhase::reconciling:
        return "Checking edit outcome with server...";
    case BrowserAuthoringPhase::capturing:
        return "Reading current value from server...";
    case BrowserAuthoringPhase::failed:
        if (!state.diagnostic.empty()) { return state.diagnostic; }
        return state.pending ? "Edit outcome unconfirmed — editing stopped" : "Editing unavailable";
    default:
        break;
    }
    if (!state.diagnostic.empty()) { return state.diagnostic; }
    if (browser_edits_pending(state)) { return "Preparing edit..."; }
    if (state.outcome) {
        switch (state.outcome->outcome.status) {
        case server::WorkspaceOutcomeStatus::committed:
            return "Last edit saved on server";
        case server::WorkspaceOutcomeStatus::rejected:
            return "Last edit rejected by server";
        case server::WorkspaceOutcomeStatus::not_committed:
            return "Last edit was not committed";
        default:
            return "Last edit outcome unconfirmed";
        }
    }
    return "Server workspace — edit enabled fields; other controls are read-only";
}

bool begin_browser_authoring(BrowserAuthoring& state, uint64_t world, uint64_t generation, uint64_t now, std::string& error)
{
    ERRARE("[client/authoring] begin world={} generation={}", world, generation);
    error.clear();
    try {
        require_with_context(world && generation && (state.phase == BrowserAuthoringPhase::disabled || state.phase == BrowserAuthoringPhase::disconnected),
            "Authoring can begin only on a new or disconnected session");
        const WorkspaceStreamMessage request;
        std::string wire;
        require_with_context(encode_workspace_streams({&request, 1}, {&wire, 1}), "Cannot encode authoring discovery");
        if (state.world != world || state.generation != generation) { state.history.clear(); }
        state.world = world;
        state.generation = generation;
        state.capture.reset();
        state.captured.reset();
        state.diagnostic.clear();
        state.outgoing = std::move(wire);
        state.last_progress = now;
        state.phase = BrowserAuthoringPhase::discovering;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

void suspend_browser_authoring(BrowserAuthoring& state) noexcept
{
    state.string_edit.reset();
    state.record_edit.reset();
    state.array_edit.reset();
    state.integer_edit.reset();
    state.spatial_edit.reset();
    state.variable_edit.reset();
    state.placement_edit.reset();
    state.tile_edit.reset();
    state.member_edit.reset();
    state.queued_lifecycle.reset();
    state.pending_lifecycle.reset();
    if (state.phase == BrowserAuthoringPhase::disabled) { return; }
    state.outgoing.clear();
    state.capture.reset();
    state.captured.reset();
    state.phase = BrowserAuthoringPhase::disconnected;
}

bool browser_authoring_waiting(const BrowserAuthoring& state) noexcept
{
    return state.pending_lifecycle.has_value()
        || (state.phase != BrowserAuthoringPhase::disabled && state.phase != BrowserAuthoringPhase::ready
            && state.phase != BrowserAuthoringPhase::failed && state.phase != BrowserAuthoringPhase::disconnected);
}

bool browser_edits_pending(const BrowserAuthoring& state) noexcept
{
    return state.pending || state.tile_edit || state.member_edit || state.placement_edit
        || state.spatial_edit || state.integer_edit || state.string_edit
        || state.variable_edit || state.array_edit || state.record_edit;
}

bool queue_browser_lifecycle(BrowserAuthoring& state, WorkspaceLifecycleRequest request,
    uint64_t world, uint64_t generation, uint64_t content_revision, uint64_t now, std::string& error)
{
    error.clear();
    if (state.queued_lifecycle || state.pending_lifecycle) {
        error = "Another server lifecycle operation is already in progress";
        return false;
    }
    if (!world || !generation || !content_revision) {
        error = "Server workspace is not ready";
        return false;
    }
    if (state.phase == BrowserAuthoringPhase::disabled || state.phase == BrowserAuthoringPhase::disconnected) {
        if (!begin_browser_authoring(state, world, generation, now, error)) { return false; }
    }
    if (state.phase == BrowserAuthoringPhase::failed) {
        error = state.diagnostic.empty() ? "Server editing is unavailable" : state.diagnostic;
        return false;
    }
    request.world = world;
    request.catalog_generation = generation;
    request.content_revision = content_revision;
    state.queued_lifecycle = std::move(request);
    state.lifecycle_reply.reset();
    return advance_browser_lifecycle(state, content_revision, now, error);
}

bool advance_browser_lifecycle(BrowserAuthoring& state, uint64_t content_revision, uint64_t now, std::string& error)
{
    error.clear();
    if (!state.queued_lifecycle || state.pending_lifecycle) { return true; }
    if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
    if (!state.next_lifecycle || state.next_lifecycle == UINT64_MAX) {
        state.queued_lifecycle.reset();
        error = "Lifecycle request IDs exhausted";
        return false;
    }
    auto request = std::move(*state.queued_lifecycle);
    state.queued_lifecycle.reset();
    request.request = state.next_lifecycle;
    request.content_revision = content_revision;
    std::string wire;
    if (!encode_workspace_lifecycle_requests({&request, 1}, {&wire, 1})) {
        error = "Invalid lifecycle request payload";
        return false;
    }
    ++state.next_lifecycle;
    state.pending_lifecycle = std::move(request);
    state.outgoing = std::move(wire);
    state.last_progress = now;
    state.diagnostic.clear();
    return true;
}

bool request_browser_capture(BrowserAuthoring& state, WorkspaceCaptureQuery query, uint64_t now, std::string& error)
{
    ERRARE("[client/authoring] capture request={}", state.next_capture);
    error.clear();
    try {
        idle(state);
        require_with_context(state.next_capture && state.next_capture < UINT64_MAX, "Capture request IDs exhausted");
        query.request = state.next_capture;
        query.world = state.world;
        query.generation = state.generation;
        std::string wire;
        if (!encode_workspace_capture_queries({&query, 1}, {&wire, 1}, error)) { return false; }
        state.capture = std::move(query);
        state.captured.reset();
        state.outgoing = std::move(wire);
        ++state.next_capture;
        state.last_progress = now;
        state.phase = BrowserAuthoringPhase::capturing;
        state.diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool submit_browser_intent(BrowserAuthoring& state, WorkspaceIntent intent, uint64_t now, std::string& error)
{
    ERRARE("[client/authoring] submit stream={} sequence={}", state.stream, state.next_sequence);
    error.clear();
    try {
        idle(state);
        require_with_context(intent.assignments.propsets.world == state.world && intent.assignments.propsets.generation == state.generation,
            "Edit belongs to a different captured epoch");
        intent.store_token = state.context.store_token;
        intent.stream = state.stream;
        intent.sequence = state.next_sequence;
        if ((intent.kind == WorkspaceIntentKind::assign || intent.kind == WorkspaceIntentKind::remove_members
                || intent.kind == WorkspaceIntentKind::duplicate_members || intent.kind == WorkspaceIntentKind::place_members
                || intent.kind == WorkspaceIntentKind::resource_records)
            && (changed_assignments(intent.assignments) || !intent.members.empty() || !intent.drop.poses.empty()
                || !intent.resource_records.empty())) {
            for (const auto& entry : state.history) {
                if (entry.phase == ObjectHistoryPhase::undone
                    && std::ranges::find(intent.discards, entry.reference) == intent.discards.end()) {
                    intent.discards.push_back(entry.reference);
                }
            }
        }
        WorkspaceRequest key;
        std::string wire;
        if (!encode_workspace_intents({&intent, 1}, {&wire, 1}, error) || !identify_workspace_intents({&intent, 1}, {&key, 1}, error)) { return false; }
        state.pending = std::move(intent);
        state.pending_key = std::move(key);
        state.outgoing = std::move(wire);
        state.captured.reset();
        state.outcome.reset();
        state.diagnostic.clear();
        state.last_progress = now;
        state.phase = BrowserAuthoringPhase::submitting;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool submit_browser_history(BrowserAuthoring& state, bool redo, uint64_t now, std::string& error)
{
    if (browser_edits_pending(state)) {
        error = "Wait for the current edit before undo or redo";
        return false;
    }
    const ObjectHistorySelection* selected = nullptr;
    for (const auto& entry : state.history) {
        if (entry.phase == (redo ? ObjectHistoryPhase::undone : ObjectHistoryPhase::applied)) {
            selected = &entry;
            if (redo) { break; }
        }
    }
    if (!selected) {
        error = redo ? "No server edit available to redo" : "No server edit available to undo";
        return false;
    }
    WorkspaceIntent intent;
    intent.kind = WorkspaceIntentKind::compensate;
    intent.assignments.propsets.world = state.world;
    intent.assignments.propsets.generation = state.generation;
    intent.compensation = *selected;
    return submit_browser_intent(state, std::move(intent), now, error);
}

bool accept_browser_authoring(BrowserAuthoring& state, std::span<const WorkspaceServerMessage> input, uint64_t now, std::string& error)
{
    ERRARE("[client/authoring] receive controls={}", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= 8, "Authoring reply batch exceeds capacity");
        for (const auto& message : input) {
            std::visit([&](const auto& row) { accept(state, row); }, message);
            state.last_progress = now;
        }
        return true;
    } catch (const std::exception& ex) {
        return fail(state, error, ex);
    }
}

bool accept_browser_captures(BrowserAuthoring& state, std::span<const WorkspaceCaptureReply> input, uint64_t now, std::string& error)
{
    ERRARE("[client/authoring] receive captures={}", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= 8, "Capture reply batch exceeds capacity");
        for (const auto& reply : input) {
            require_with_context(state.phase == BrowserAuthoringPhase::capturing && state.capture, "Unexpected authoring capture reply");
            matches(*state.capture, reply);
            state.captured = reply;
            state.diagnostic = reply.status == WorkspaceCaptureStatus::ready ? "" : reply.status == WorkspaceCaptureStatus::denied ? "This field is not available for editing"
                                                                                                                                   : "Cannot capture this field right now";
            state.last_progress = now;
            state.phase = BrowserAuthoringPhase::ready;
        }
        return true;
    } catch (const std::exception& ex) {
        return fail(state, error, ex);
    }
}

bool current_browser_record_edits(const BrowserRecordEdit& edit, ObjectHandle owner, uint64_t publication)
{
    if (edit.resources) {
        return owner != ObjectHandle{} && publication && edit.publication == publication
            && !edit.resources->fields.empty() && edit.values.fields.empty() && !edit.candidate
            && std::ranges::all_of(edit.resources->fields, [&](const auto& row) { return row.target.owner == owner; });
    }
    return owner != ObjectHandle{} && publication && edit.publication == publication
        && !edit.values.fields.empty()
        && std::ranges::all_of(edit.values.fields, [&](const auto& row) { return row.target.owner == owner; });
}

bool advance_browser_record_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error)
{
    error.clear();
    if (!state.record_edit) { return true; }
    // Candidate acquisition owns cancellation until its temporary view is closed.
    if (state.record_edit->candidate) { return true; }
    if (!current) {
        state.record_edit.reset();
        return true;
    }
    if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
    auto& edit = *state.record_edit;
    try {
        const auto count = edit.resources ? edit.resources->fields.size() : edit.values.fields.size();
        require_with_context(count && count <= (edit.resources ? 4u : smalls::record_snapshot_batch_limit),
            "Record gesture requires 1..16 fields");
        require_with_context(!edit.resources || (edit.values.fields.empty() && !edit.resources->sources.empty() && edit.resources->sources.size() <= 4),
            "Resource record gesture requires 1..4 sources and no client record values");
        if (!edit.request) {
            WorkspaceCaptureQuery query;
            if (edit.resources) {
                for (const auto& row : edit.resources->fields) {
                    query.records.push_back(row.target);
                }
            } else {
                for (const auto& row : edit.values.fields) {
                    query.records.push_back(row.target);
                }
            }
            if (!request_browser_capture(state, std::move(query), now, error)) {
                state.record_edit.reset();
                return false;
            }
            edit.request = state.capture->request;
            return true;
        }
        require_with_context(state.captured && state.captured->request == edit.request
                && state.captured->status == WorkspaceCaptureStatus::ready,
            "This record collection is not available for editing");
        const auto& baseline = state.captured->assignments.records;
        require_with_context(baseline.fields.size() == count, "Record collection selection count changed");
        WorkspaceIntent intent;
        if (edit.resources) {
            intent.kind = WorkspaceIntentKind::resource_records;
            intent.assignments.propsets = {baseline.world, baseline.generation};
            intent.resource_records = edit.resources->fields;
            intent.resources = edit.resources->sources;
            for (size_t i = 0; i < count; ++i) {
                auto& selected = intent.resource_records[i];
                require_with_context(selected.target == baseline.fields[i].target, "Resource record capture target changed");
                selected.version = baseline.fields[i].version;
            }
        } else {
            intent.assignments = state.captured->assignments;
            for (size_t i = 0; i < count; ++i) {
                const auto& selected = edit.values.fields[i];
                require_with_context(selected.target == baseline.fields[i].target
                        && same_record_values(selected.expected, baseline.fields[i].expected),
                    "Record collection changed on the server; inspect its current values before editing");
                intent.assignments.records.fields[i].desired = selected.desired;
            }
        }
        state.record_edit.reset();
        return submit_browser_intent(state, std::move(intent), now, error);
    } catch (const std::exception& ex) {
        state.record_edit.reset();
        error = error_with_context(ex.what());
        state.diagnostic = error;
        return false;
    }
}

bool advance_browser_array_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error)
{
    error.clear();
    if (!state.array_edit) { return true; }
    if (!current) {
        state.array_edit.reset();
        return true;
    }
    if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
    auto& edit = *state.array_edit;
    try {
        if (edit.element_edit) {
            const auto& elem = *edit.element_edit;
            if (!edit.request) {
                WorkspaceCaptureQuery query;
                query.arrays.push_back(elem.target);
                if (!request_browser_capture(state, std::move(query), now, error)) {
                    state.array_edit.reset();
                    return false;
                }
                edit.request = state.capture->request;
                return true;
            }
            require_with_context(state.captured && state.captured->request == edit.request
                    && state.captured->status == WorkspaceCaptureStatus::ready,
                "This collection is not available for editing");
            const auto& baseline = state.captured->assignments.arrays;
            require_with_context(baseline.fields.size() == 1, "Array element capture count differs");
            const auto& captured = baseline.fields.front();
            require_with_context(captured.target == elem.target
                    && captured.primitive == smalls::PropsetPrimitive::integer
                    && elem.element < captured.before_count
                    && captured.before_offset + elem.element < baseline.expected.integers.size()
                    && baseline.expected.integers[captured.before_offset + elem.element] == elem.expected,
                "Collection changed on the server; inspect its current values before editing");
            WorkspaceIntent intent;
            intent.assignments = state.captured->assignments;
            intent.assignments.arrays.fields.front().after_offset = captured.before_offset;
            intent.assignments.arrays.fields.front().after_count = captured.before_count;
            intent.assignments.arrays.desired.integers = baseline.expected.integers;
            intent.assignments.arrays.desired.integers[captured.before_offset + elem.element] = elem.desired;
            state.array_edit.reset();
            return submit_browser_intent(state, std::move(intent), now, error);
        }
        require_with_context(!edit.values.fields.empty() && edit.values.fields.size() <= smalls::propset_snapshot_fields_limit,
            "Array gesture requires 1..128 fields");
        if (!edit.request) {
            WorkspaceCaptureQuery query;
            for (const auto& row : edit.values.fields) {
                query.arrays.push_back(row.target);
            }
            if (!request_browser_capture(state, std::move(query), now, error)) {
                state.array_edit.reset();
                return false;
            }
            edit.request = state.capture->request;
            return true;
        }
        require_with_context(state.captured && state.captured->request == edit.request
                && state.captured->status == WorkspaceCaptureStatus::ready,
            "This collection is not available for editing");
        const auto& baseline = state.captured->assignments.arrays;
        require_with_context(baseline.fields.size() == edit.values.fields.size()
                && baseline.expected.integers == edit.values.expected.integers
                && baseline.expected.booleans == edit.values.expected.booleans
                && baseline.expected.resources == edit.values.expected.resources
                && std::ranges::equal(baseline.expected.reals, edit.values.expected.reals,
                    [](float a, float b) { return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b); }),
            "Collection changed on the server; inspect its current values before editing");
        WorkspaceIntent intent;
        intent.assignments = state.captured->assignments;
        for (size_t i = 0; i < baseline.fields.size(); ++i) {
            const auto& expected = edit.values.fields[i];
            const auto& captured = baseline.fields[i];
            require_with_context(expected.target == captured.target && expected.primitive == captured.primitive
                    && expected.before_offset == captured.before_offset && expected.before_count == captured.before_count,
                "Collection selection changed before editing");
            intent.assignments.arrays.fields[i].after_offset = expected.after_offset;
            intent.assignments.arrays.fields[i].after_count = expected.after_count;
        }
        intent.assignments.arrays.desired = edit.values.desired;
        state.array_edit.reset();
        return submit_browser_intent(state, std::move(intent), now, error);
    } catch (const std::exception& ex) {
        state.array_edit.reset();
        error = error_with_context(ex.what());
        state.diagnostic = error;
        return false;
    }
}

bool advance_browser_integer_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error)
{
    error.clear();
    if (!state.integer_edit) { return true; }
    if (state.integer_edit->candidate) { return true; } // Its acquisition path owns cancellation/close.
    if (!current) {
        state.integer_edit.reset();
        return true;
    }
    if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
    auto& edit = *state.integer_edit;
    try {
        require_with_context(!edit.rows.empty() && edit.rows.size() <= smalls::propset_snapshot_fields_limit,
            "Integer property gesture requires 1..128 assignments");
        require_with_context(edit.dependencies.size() <= smalls::propset_snapshot_fields_limit - edit.rows.size(),
            "Integer gesture and dependencies exceed 128 fields");
        if (!edit.request) {
            WorkspaceCaptureQuery query;
            for (const auto& row : edit.rows) {
                query.primitives.push_back({row.target, row.element, 1});
            }
            for (const auto& row : edit.dependencies) {
                query.dependencies.push_back({row.target, row.element, 1});
            }
            if (!request_browser_capture(state, std::move(query), now, error)) {
                state.integer_edit.reset();
                return false;
            }
            edit.request = state.capture->request;
            return true;
        }
        require_with_context(state.captured && state.captured->request == edit.request
                && state.captured->status == WorkspaceCaptureStatus::ready,
            "This property is not available for editing");
        const auto& batch = state.captured->assignments;
        require_with_context(batch.localized.empty() && batch.strrefs.empty() && batch.strings.empty()
                && batch.spatial.empty() && batch.spawns.empty() && batch.variables.empty() && batch.placements.empty()
                && batch.propsets.elements.empty() && batch.propsets.fields.size() == edit.rows.size(),
            "Property changed on the server; inspect its current value before editing");
        WorkspaceIntent intent;
        intent.assignments = batch;
        require_with_context(batch.dependencies.fields.size() == edit.dependencies.size()
                && batch.dependencies.elements.empty() && batch.dependencies.expected.integers.size() == edit.dependencies.size()
                && batch.dependencies.expected.booleans.empty() && batch.dependencies.expected.reals.empty(),
            "Property dependencies changed on the server; inspect before editing");
        for (size_t i = 0; i < edit.dependencies.size(); ++i) {
            const auto& expected = edit.dependencies[i];
            const auto& field = batch.dependencies.fields[i];
            require_with_context(field.target == expected.target && field.first == expected.element && field.count == 1
                    && field.present && field.primitive == smalls::PropsetPrimitive::integer && field.offset == i
                    && batch.dependencies.expected.integers[i] == expected.expected,
                "Property dependencies changed on the server; inspect before editing");
        }
        size_t integers = 0, booleans = 0, reals = 0;
        for (size_t i = 0; i < edit.rows.size(); ++i) {
            const auto& row = edit.rows[i];
            const auto& field = batch.propsets.fields[i];
            require_with_context(field.target == row.target && field.first == row.element
                    && field.count == 1 && field.present,
                "Property changed on the server; inspect its current value before editing");
            if (field.primitive == smalls::PropsetPrimitive::real) {
                require_with_context(row.is_real && std::isfinite(row.desired_real)
                        && field.offset == reals && reals < batch.propsets.expected.reals.size()
                        && reals < batch.propsets.desired.reals.size()
                        && std::bit_cast<uint32_t>(batch.propsets.expected.reals[reals]) == std::bit_cast<uint32_t>(row.expected_real),
                    "Property changed on the server; inspect its current value before editing");
                intent.assignments.propsets.desired.reals[reals++] = row.desired_real;
            } else if (field.primitive == smalls::PropsetPrimitive::boolean) {
                require_with_context(!row.is_real && field.offset == booleans && booleans < batch.propsets.expected.booleans.size()
                        && booleans < batch.propsets.desired.booleans.size()
                        && batch.propsets.expected.booleans[booleans] == row.expected,
                    "Property changed on the server; inspect its current value before editing");
                require_with_context(row.desired == 0 || row.desired == 1, "Boolean property requires false or true");
                intent.assignments.propsets.desired.booleans[booleans++] = static_cast<uint8_t>(row.desired);
            } else {
                require_with_context(!row.is_real && field.primitive == smalls::PropsetPrimitive::integer
                        && field.offset == integers && integers < batch.propsets.expected.integers.size()
                        && integers < batch.propsets.desired.integers.size()
                        && batch.propsets.expected.integers[integers] == row.expected,
                    "Property changed on the server; inspect its current value before editing");
                intent.assignments.propsets.desired.integers[integers++] = row.desired;
            }
        }
        require_with_context(batch.propsets.expected.integers.size() == integers && batch.propsets.desired.integers.size() == integers
                && batch.propsets.expected.booleans.size() == booleans && batch.propsets.desired.booleans.size() == booleans
                && batch.propsets.expected.reals.size() == reals && batch.propsets.desired.reals.size() == reals,
            "Property capture contains unexpected values");
        state.integer_edit.reset();
        return submit_browser_intent(state, std::move(intent), now, error);
    } catch (const std::exception& ex) {
        state.integer_edit.reset();
        state.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}

bool advance_browser_spatial_edit(BrowserAuthoring& state, bool current, uint64_t now, std::string& error)
{
    error.clear();
    if (!state.spatial_edit) { return true; }
    if (!current) {
        state.spatial_edit.reset();
        return true;
    }
    if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
    try {
        auto& edit = *state.spatial_edit;
        require_with_context((!edit.rows.empty() || !edit.spawns.empty()) && edit.rows.size() <= object_spatial_slots_limit
                && edit.spawns.size() <= object_spawn_owners_limit,
            "Invalid spatial gesture size");
        for (const auto& row : edit.spawns) {
            require_with_context(row.expected.size() <= object_spawn_points_limit && row.desired.size() <= object_spawn_points_limit,
                "Spawn gesture exceeds point limit");
        }
        if (!edit.request) {
            WorkspaceCaptureQuery query;
            for (const auto& row : edit.rows) {
                query.spatial.push_back(row.target);
            }
            for (const auto& row : edit.spawns) {
                query.spawns.push_back(row.owner);
            }
            if (!request_browser_capture(state, std::move(query), now, error)) {
                state.spatial_edit.reset();
                return false;
            }
            edit.request = state.capture->request;
            return true;
        }
        require_with_context(state.captured && state.captured->request == edit.request
                && state.captured->status == WorkspaceCaptureStatus::ready,
            "This object is not available for movement");
        const auto& batch = state.captured->assignments;
        require_with_context(batch.spatial.size() == edit.rows.size() && batch.propsets.fields.empty()
                && batch.localized.empty() && batch.strrefs.empty() && batch.strings.empty() && batch.spawns.size() == edit.spawns.size(),
            "Spatial capture differs from the gesture");
        WorkspaceIntent intent;
        intent.assignments = batch;
        for (size_t i = 0; i < edit.rows.size(); ++i) {
            require_with_context(batch.spatial[i].target == edit.rows[i].target
                    && same_spatial_value(batch.spatial[i].expected, edit.rows[i].expected),
                "Object moved on the server; refresh before moving it again");
            intent.assignments.spatial[i].desired = edit.rows[i].desired;
        }
        for (size_t i = 0; i < edit.spawns.size(); ++i) {
            const auto& received = batch.spawns[i];
            const auto& displayed = edit.spawns[i];
            require_with_context(received.target == displayed.owner && same_spawn_points(received.expected, displayed.expected),
                "Spawn array changed on the server; refresh before editing");
            intent.assignments.spawns[i].desired = displayed.desired;
        }
        state.spatial_edit.reset();
        return submit_browser_intent(state, std::move(intent), now, error);
    } catch (const std::exception& ex) {
        state.spatial_edit.reset();
        state.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}

bool advance_browser_placement_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error)
{
    error.clear();
    if (!state.placement_edit) { return true; }
    if (!current) {
        state.placement_edit.reset();
        return true;
    }
    if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
    try {
        auto& edit = *state.placement_edit;
        if (!edit.equipment.empty()) {
            require_with_context(edit.rows.empty() && edit.container_removals.empty() && edit.container_placements.empty()
                    && edit.equipment.size() <= 18,
                "Invalid equipment gesture size");
            WorkspaceIntent intent;
            intent.kind = WorkspaceIntentKind::equip_items;
            intent.assignments.propsets.world = state.world;
            intent.assignments.propsets.generation = state.generation;
            intent.equipment = std::move(edit.equipment);
            state.placement_edit.reset();
            return submit_browser_intent(state, std::move(intent), now, error);
        }
        if (!edit.container_removals.empty()) {
            require_with_context(edit.rows.empty() && edit.container_placements.empty()
                    && edit.container_removals.size() <= inventory_placement_rows_limit,
                "Invalid container removal gesture size");
            WorkspaceIntent intent;
            intent.kind = WorkspaceIntentKind::remove_container_items;
            intent.assignments.propsets.world = state.world;
            intent.assignments.propsets.generation = state.generation;
            intent.container_removals = std::move(edit.container_removals);
            state.placement_edit.reset();
            return submit_browser_intent(state, std::move(intent), now, error);
        }
        if (!edit.container_placements.empty()) {
            require_with_context(edit.rows.empty()
                    && edit.container_placements.size() <= inventory_placement_rows_limit,
                "Invalid container placement gesture size");
            WorkspaceIntent intent;
            intent.kind = WorkspaceIntentKind::place_container_items;
            intent.assignments.propsets.world = state.world;
            intent.assignments.propsets.generation = state.generation;
            intent.container_placements = std::move(edit.container_placements);
            state.placement_edit.reset();
            return submit_browser_intent(state, std::move(intent), now, error);
        }
        require_with_context(!edit.rows.empty() && edit.rows.size() <= inventory_placement_rows_limit,
            "Invalid inventory placement gesture size");
        if (!edit.request) {
            WorkspaceCaptureQuery query;
            query.placements.reserve(edit.rows.size());
            for (const auto& row : edit.rows) {
                query.placements.push_back(row.target);
            }
            if (!request_browser_capture(state, std::move(query), now, error)) {
                state.placement_edit.reset();
                return false;
            }
            edit.request = state.capture->request;
            return true;
        }
        require_with_context(state.captured && state.captured->request == edit.request
                && state.captured->status == WorkspaceCaptureStatus::ready,
            "These inventory items are not available for movement");
        const auto& batch = state.captured->assignments;
        require_with_context(batch.placements.size() == edit.rows.size() && batch.propsets.fields.empty()
                && batch.localized.empty() && batch.strrefs.empty() && batch.strings.empty()
                && batch.spatial.empty() && batch.spawns.empty() && batch.variables.empty(),
            "Inventory capture differs from the gesture");
        WorkspaceIntent intent;
        intent.assignments = batch;
        for (size_t i = 0; i < edit.rows.size(); ++i) {
            require_with_context(batch.placements[i].target == edit.rows[i].target
                    && batch.placements[i].expected == edit.rows[i].expected,
                "Inventory changed on the server; refresh before moving items");
            intent.assignments.placements[i].desired = edit.rows[i].desired;
        }
        state.placement_edit.reset();
        return submit_browser_intent(state, std::move(intent), now, error);
    } catch (const std::exception& ex) {
        state.placement_edit.reset();
        state.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}

bool advance_browser_member_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error)
{
    error.clear();
    if (!state.member_edit) { return true; }
    if (state.phase == BrowserAuthoringPhase::failed) {
        state.member_edit.reset();
        error = state.diagnostic;
        return false;
    }
    if (!current) {
        state.member_edit.reset();
        return true;
    }
    if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
    try {
        auto& edit = *state.member_edit;
        auto targets = edit.targets;
        std::ranges::sort(targets);
        if (!edit.request) {
            WorkspaceCaptureQuery query;
            query.removals = targets;
            require_with_context(!query.removals.empty(), "No area members selected for editing");
            if (!request_browser_capture(state, std::move(query), now, error)) {
                state.member_edit.reset();
                return false;
            }
            edit.request = state.capture->request;
            return true;
        }
        require_with_context(state.capture && state.capture->request == edit.request
                && state.capture->removals == targets && state.captured
                && state.captured->request == edit.request
                && state.captured->status == WorkspaceCaptureStatus::ready,
            "Selected area members are no longer available for editing");
        matches(*state.capture, *state.captured);
        require_with_context(state.captured->removals.size() == targets.size(), "Captured member count differs from selection");
        for (size_t i = 0; i < targets.size(); ++i) {
            require_with_context(state.captured->removals[i].area == targets[i].area
                    && state.captured->removals[i].object == targets[i].object,
                "Captured member differs from selection");
        }
        WorkspaceIntent intent;
        intent.kind = edit.duplicate ? WorkspaceIntentKind::duplicate_members : WorkspaceIntentKind::remove_members;
        intent.assignments = state.captured->assignments;
        intent.members = state.captured->removals;
        if (edit.duplicate) {
            for (size_t i = 0; i < edit.targets.size(); ++i) {
                const auto found = std::ranges::find(targets, edit.targets[i]);
                intent.members[i] = state.captured->removals[static_cast<size_t>(found - targets.begin())];
            }
        }
        state.member_edit.reset();
        return submit_browser_intent(state, std::move(intent), now, error);
    } catch (const std::exception& ex) {
        state.member_edit.reset();
        state.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}

bool advance_browser_tile_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error)
{
    error.clear();
    if (!state.tile_edit) { return true; }
    if (!current) {
        state.tile_edit.reset();
        return true;
    }
    if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
    try {
        auto& edit = *state.tile_edit;
        require_with_context(!edit.rows.empty() && edit.rows.size() <= tile_assignment_fields_limit,
            "Invalid tile gesture size");
        if (!edit.request) {
            WorkspaceCaptureQuery query;
            query.tile_grids = edit.grids;
            query.removals = edit.removals;
            query.tiles.reserve(edit.rows.size());
            for (const auto& row : edit.rows) {
                query.tiles.push_back(row.target);
            }
            if (!request_browser_capture(state, std::move(query), now, error)) {
                state.tile_edit.reset();
                return false;
            }
            edit.request = state.capture->request;
            return true;
        }
        require_with_context(state.captured && state.captured->request == edit.request
                && state.captured->status == WorkspaceCaptureStatus::ready,
            "These tiles are not available for editing");
        const auto& batch = state.captured->assignments;
        require_with_context(batch.tiles.grids == edit.grids && batch.tiles.fields.size() == edit.rows.size()
                && batch.propsets.fields.empty() && batch.localized.empty() && batch.strrefs.empty()
                && batch.strings.empty() && batch.spatial.empty() && batch.spawns.empty()
                && batch.variables.empty() && batch.placements.empty(),
            "Tile capture differs from the gesture");
        require_with_context(state.capture && state.capture->removals == edit.removals
                && state.captured->removals.size() == edit.removals.size(),
            "Tile capture removals differ from the gesture");
        for (size_t i = 0; i < edit.removals.size(); ++i) {
            require_with_context(state.captured->removals[i].area == edit.removals[i].area
                    && state.captured->removals[i].object == edit.removals[i].object,
                "Tile capture returned different removal targets");
        }
        WorkspaceIntent intent;
        intent.assignments = batch;
        if (!edit.removals.empty()) {
            intent.kind = WorkspaceIntentKind::remove_members;
            intent.members = state.captured->removals;
        }
        for (size_t i = 0; i < edit.rows.size(); ++i) {
            ERRARE("[client/tile-edit] row={} owner={} cell={} field={}", i,
                edit.rows[i].target.owner.to_ull(), edit.rows[i].target.tile, edit.rows[i].target.field);
            require_with_context(batch.tiles.fields[i].target == edit.rows[i].target
                    && batch.tiles.fields[i].expected == edit.rows[i].expected,
                "Tiles changed on the server; refresh before editing");
            intent.assignments.tiles.fields[i].desired = edit.rows[i].desired;
        }
        state.tile_edit.reset();
        return submit_browser_intent(state, std::move(intent), now, error);
    } catch (const std::exception& ex) {
        state.tile_edit.reset();
        state.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}

bool advance_browser_variable_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error)
{
    error.clear();
    if (!state.variable_edit) { return true; }
    if (!current) {
        state.variable_edit.reset();
        return true;
    }
    if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
    try {
        auto& edit = *state.variable_edit;
        require_with_context(!edit.rows.empty() && edit.rows.size() <= scalar_variable_page_limit,
            "Invalid variable edit size");
        if (!edit.request) {
            WorkspaceCaptureQuery query;
            query.variables.reserve(edit.rows.size());
            for (const auto& row : edit.rows) {
                require_with_context(row.expected.name == row.desired.name && row.expected.type == row.desired.type,
                    "Variable rename/type changes require separate removal and insertion rows");
                query.variables.push_back({edit.owner, row.expected.name, row.expected.type});
                query.variable_new_names.push_back(!row.expected_present && row.desired_present);
            }
            if (std::ranges::none_of(query.variable_new_names, [](auto flag) { return flag != 0; })) { query.variable_new_names.clear(); }
            if (!request_browser_capture(state, std::move(query), now, error)) {
                state.variable_edit.reset();
                return false;
            }
            edit.request = state.capture->request;
            return true;
        }
        require_with_context(state.captured && state.captured->request == edit.request
                && state.captured->status == WorkspaceCaptureStatus::ready,
            "These variables are not available for editing");
        const auto& batch = state.captured->assignments;
        require_with_context(batch.variables.size() == edit.rows.size() && batch.propsets.fields.empty()
                && batch.localized.empty() && batch.strrefs.empty() && batch.strings.empty()
                && batch.spatial.empty() && batch.spawns.empty(),
            "Variable capture differs from the edit");
        WorkspaceIntent intent;
        intent.assignments = batch;
        for (size_t i = 0; i < edit.rows.size(); ++i) {
            const auto& received = batch.variables[i];
            auto displayed = edit.rows[i];
            if (!displayed.expected_present && displayed.desired_present) {
                require_with_context(resolved_variable_name(displayed.expected.name, received.values.expected.name),
                    "Captured variable destination differs from requested name");
                displayed.expected.name = displayed.desired.name = received.values.expected.name;
            }
            require_with_context(received.owner == edit.owner
                    && received.values.expected_present == displayed.expected_present
                    && received.values.expected == displayed.expected
                    && std::bit_cast<uint32_t>(received.values.expected.floating) == std::bit_cast<uint32_t>(displayed.expected.floating),
                "Variable changed on the server; refresh before editing");
            intent.assignments.variables[i].values.desired_present = displayed.desired_present;
            intent.assignments.variables[i].values.desired = displayed.desired;
        }
        state.variable_edit.reset();
        return submit_browser_intent(state, std::move(intent), now, error);
    } catch (const std::exception& ex) {
        state.variable_edit.reset();
        state.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}

bool advance_browser_string_edit(BrowserAuthoring& state, bool current, uint64_t now, std::string& error)
{
    error.clear();
    if (!state.string_edit) { return true; }
    if (!current) {
        state.string_edit.reset();
        return true;
    }
    if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
    auto& edit = *state.string_edit;
    if (!edit.request) {
        WorkspaceCaptureQuery query;
        query.texts.push_back({edit.owner, edit.field, plain_text_selector});
        if (!request_browser_capture(state, std::move(query), now, error)) {
            state.string_edit.reset();
            return false;
        }
        edit.request = state.capture->request;
        return true;
    }
    const BrowserTextSelection selection{edit.owner, edit.field, plain_text_selector, edit.publication};
    BrowserTextEditor editor{selection, edit.request, true};
    const bool accepted = submit_browser_text_editor(state, editor, selection, edit.expected, edit.desired, now, error);
    state.string_edit.reset();
    if (!accepted) { state.diagnostic = error; }
    return accepted;
}

bool advance_browser_text_editor(BrowserAuthoring& state, std::optional<BrowserTextSelection> selection,
    BrowserTextEditor& editor, uint64_t now, std::string& error)
{
    error.clear();
    editor.editable = false;
    if (selection != editor.selection) {
        editor.selection = std::move(selection);
        editor.request = 0;
    }
    if (!editor.selection || !editor.selection->publication || editor.selection->field.empty()
        || state.phase != BrowserAuthoringPhase::ready || !state.outgoing.empty() || state.pending) { return true; }
    if (editor.request && state.captured && state.captured->request == editor.request) {
        editor.editable = state.captured->status == WorkspaceCaptureStatus::ready;
        return true;
    }
    const auto& selected = *editor.selection;
    WorkspaceCaptureQuery query;
    query.texts.push_back({selected.owner, selected.field, selected.translation});
    if (!request_browser_capture(state, std::move(query), now, error)) { return false; }
    editor.request = state.capture->request;
    return true;
}

bool submit_browser_text_editor(BrowserAuthoring& state, BrowserTextEditor& editor,
    const BrowserTextSelection& selection, std::string_view expected, std::string_view desired,
    uint64_t now, std::string& error)
{
    error.clear();
    try {
        require_with_context(editor.editable && editor.selection == selection && state.captured
                && state.capture && state.captured->request == editor.request
                && state.captured->status == WorkspaceCaptureStatus::ready
                && state.capture->texts.size() == 1 && state.capture->primitives.empty()
                && state.capture->texts[0].owner == selection.owner
                && state.capture->texts[0].field == selection.field
                && state.capture->texts[0].translation == selection.translation,
            "Text editor capture or publication changed");
        WorkspaceIntent intent;
        intent.assignments = state.captured->assignments;
        if (selection.translation == plain_text_selector) {
            require_with_context(intent.assignments.strings.size() == 1 && intent.assignments.localized.empty()
                    && intent.assignments.strrefs.empty() && intent.assignments.strings[0].expected == expected,
                "Plain string differs from the captured value");
            intent.assignments.strings[0].desired = desired;
        } else if (selection.translation == UINT32_MAX) {
            const auto after = parse_locstring_strref(desired);
            require_with_context(after && intent.assignments.strrefs.size() == 1
                    && intent.assignments.localized.empty() && intent.assignments.strings.empty()
                    && (expected == std::to_string(intent.assignments.strrefs[0].expected)
                        || (expected.empty() && intent.assignments.strrefs[0].expected == UINT32_MAX)),
                "Text reference differs from the captured value or is invalid");
            intent.assignments.strrefs[0].desired = *after;
        } else {
            require_with_context(intent.assignments.localized.size() == 1 && intent.assignments.strrefs.empty() && intent.assignments.strings.empty()
                    && intent.assignments.localized[0].expected == expected,
                "Text differs from the captured value");
            intent.assignments.localized[0].desired = desired;
            intent.assignments.localized[0].desired_present = true;
        }
        if (!submit_browser_intent(state, std::move(intent), now, error)) { return false; }
        editor.editable = false;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
