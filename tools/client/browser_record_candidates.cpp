#include "browser_record_candidates.hpp"
#include "workbench_choices.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <array>
#include <type_traits>

namespace nw::toolset {
namespace {
bool matches(const BrowserView& row, const BrowserRecordCandidate& candidate)
{
    return row.kind == server::ViewKind::information_records
        && (row.parent == candidate.parent || row.inventory_request == candidate.parent)
        && row.manifest_request == candidate.manifest && row.rules_request == candidate.rules
        && row.record_selections == candidate.selections;
}
bool close_candidate(BrowserViews& views, const BrowserRecordCandidate& candidate, uint64_t now, std::string& error)
{
    if (!candidate.request) { return true; }
    const auto row = std::ranges::find(views.rows, candidate.request, &BrowserView::request);
    if (row == views.rows.end() || !matches(*row, candidate)) { return true; }
    if (row->cancelled || row->phase == BrowserViewPhase::closing) { return true; }
    if (views.outgoing.size() >= views.rows.size()) { return false; }
    return close_browser_views(views, {&candidate.request, 1}, now, error);
}
bool candidate_slot_waiting(const BrowserViews& views)
{
    if (!views.outgoing.empty()) { return true; }
    size_t occupied = 0;
    for (const auto& active : views.rows) {
        if (active.phase == BrowserViewPhase::opening || active.phase == BrowserViewPhase::receiving) { return true; }
        if (active.kind != server::ViewKind::information_records || active.phase == BrowserViewPhase::empty) { continue; }
        ++occupied;
        if (active.phase == BrowserViewPhase::ready || active.phase == BrowserViewPhase::applying) { return true; }
    }
    return occupied >= 2;
}
bool build_candidates(const server::WorkspaceCaptureReply& capture,
    const server::PropsetManifest& manifest,
    const server::InformationRecordsView& candidates, uint64_t publication,
    BrowserRecordEdit& output, std::string& error)
{
    ERRARE("[client/record-candidates] capture={} fields={}", capture.request, candidates.results.size());
    error.clear();
    try {
        const auto& baseline = capture.assignments.records;
        require_with_context(capture.request && capture.status == server::WorkspaceCaptureStatus::ready
                && baseline.world == manifest.world && baseline.generation == manifest.generation
                && baseline.fields.size() == candidates.results.size(),
            "Record candidate capture identity or count changed");
        BrowserRecordEdit next;
        next.publication = publication;
        next.request = capture.request;
        next.values.world = baseline.world;
        next.values.generation = baseline.generation;
        next.values.fields.reserve(baseline.fields.size());
        size_t cells = 0, bytes = 0;
        const auto charge = [&](size_t count, size_t size) {
            require_with_context(count <= smalls::propset_edit_elements_limit - cells, "Record candidates exceed 16384 combined cells");
            cells += count;
            require_with_context(count <= (smalls::record_snapshot_bytes_limit - bytes) / size, "Record candidates exceed 1 MiB");
            bytes += count * size;
        };
        for (size_t i = 0; i < baseline.fields.size(); ++i) {
            const auto& row = baseline.fields[i];
            const auto& values = candidates.results[i];
            ERRARE("[client/record-candidates] field={} owner={} rows={}", i, row.target.owner.to_ull(), values.total);
            require_with_context(row.target.owner == values.selection.owner && row.target.schema
                    && row.target.schema <= manifest.schemas.size(),
                "Record candidate owner or schema differs from capture");
            const auto& schema = manifest.schemas[row.target.schema - 1];
            require_with_context(row.target.field && row.target.field <= schema.fields.size(), "Record candidate field is unavailable");
            const auto& field = schema.fields[row.target.field - 1];
            require_with_context(field.shape == smalls::PropsetFieldShape::record_array && field.record
                    && field.record <= manifest.record_schemas.size() && values.total <= field.total_limit,
                "Record candidate target or row limit is invalid");
            const auto& layout = manifest.record_schemas[field.record - 1];
            const auto& source = manifest.views[values.selection.view - 1].records;
            require_with_context(source.schema == layout.name && source.columns == layout.columns
                    && row.expected.schema == layout.name && row.expected.columns.size() == layout.columns.size()
                    && row.expected.first == 0 && row.expected.total == row.expected.count && row.expected.objects.empty(),
                "Record candidate layout differs from captured collection");
            charge(row.expected.integers.size(), sizeof(int32_t));
            charge(row.expected.reals.size(), sizeof(float));
            charge(row.expected.booleans.size(), sizeof(uint8_t));
            charge(row.expected.strings.size(), sizeof(std::string));
            for (const auto& text : row.expected.strings) {
                require_with_context(text.size() <= smalls::record_snapshot_bytes_limit - bytes, "Record candidate text exceeds 1 MiB");
                bytes += text.size();
            }
            auto& staged = next.values.fields.emplace_back();
            staged.target = row.target;
            staged.version = row.version;
            staged.expected = row.expected;
            auto& desired = staged.desired;
            desired.schema = layout.name;
            desired.columns = layout.columns;
            desired.total = desired.count = values.total;
            std::array<size_t, 4> widths{}, expected_offsets{};
            for (size_t c = 0; c < layout.columns.size(); ++c) {
                const auto& column = layout.columns[c];
                auto expected = row.expected.columns[c];
                const size_t kind = column.type == smalls::DataValueType::integer ? 0
                    : column.type == smalls::DataValueType::floating              ? 1
                    : column.type == smalls::DataValueType::boolean               ? 2
                                                                                  : 3;
                require_with_context(kind != 3 || column.type == smalls::DataValueType::resref || column.type == smalls::DataValueType::string,
                    "Record authoring requires primitive, string or resource-reference columns");
                require_with_context(expected.offset == expected_offsets[kind], "Captured record column offset is invalid");
                expected.offset = 0;
                require_with_context(expected == column, "Captured record column changed");
                expected_offsets[kind] += size_t(row.expected.count) * column.extent;
                const auto append = [&](auto& destination, const auto member) {
                    using Value = typename std::decay_t<decltype(destination)>::value_type;
                    charge(size_t(values.total) * column.extent, sizeof(Value));
                    desired.columns[c].offset = uint32_t(destination.size());
                    uint32_t first = 0;
                    for (const auto& page : values.pages) {
                        const auto count = std::min(smalls::record_snapshot_page_limit, values.total - first);
                        const auto& buffer = page.*member;
                        const auto begin = widths[kind] * count;
                        const auto size = size_t(count) * column.extent;
                        require_with_context(begin <= buffer.size() && size <= buffer.size() - begin, "Candidate record page is incomplete");
                        if constexpr (std::is_same_v<Value, std::string>) {
                            for (size_t cell = begin; cell < begin + size; ++cell) {
                                require_with_context(buffer[cell].size() <= smalls::record_snapshot_bytes_limit - bytes, "Record candidate text exceeds 1 MiB");
                                bytes += buffer[cell].size();
                            }
                        }
                        destination.insert(destination.end(), buffer.begin() + begin, buffer.begin() + begin + size);
                        first += count;
                    }
                    require_with_context(first == values.total, "Candidate record pages are incomplete");
                };
                switch (kind) {
                case 0:
                    append(desired.integers, &server::InformationRecordPage::integers);
                    break;
                case 1:
                    append(desired.reals, &server::InformationRecordPage::reals);
                    break;
                case 2:
                    append(desired.booleans, &server::InformationRecordPage::booleans);
                    break;
                case 3:
                    append(desired.strings, &server::InformationRecordPage::strings);
                    break;
                }
                widths[kind] += column.extent;
            }
            require_with_context(expected_offsets == std::array{row.expected.integers.size(), row.expected.reals.size(), row.expected.booleans.size(), row.expected.strings.size()}, "Captured record buffers are incomplete");
        }
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace

bool build_browser_record_candidates(const server::WorkspaceCaptureReply& capture,
    const server::PropsetManifest& manifest, const server::ViewInterestMessage& request,
    const server::InformationRecordsView& candidates, uint64_t publication,
    BrowserRecordEdit& output, std::string& error)
{
    if (!server::validate_information_records(manifest, request, candidates, error)) { return false; }
    return build_candidates(capture, manifest, candidates, publication, output, error);
}

bool advance_browser_record_candidates(BrowserSession& session, BrowserViews& views,
    BrowserAuthoring& state, bool current, uint64_t now, std::string& error)
{
    using namespace server;
    error.clear();
    if (!state.record_edit || !state.record_edit->candidate) { return true; }
    auto& edit = *state.record_edit;
    auto& candidate = *edit.candidate;
    // A view request is meaningful only within its originating connection.
    if (session.directory != candidate.directory || session.generation != candidate.catalog_generation
        || views.generation != candidate.catalog_generation || views.world != state.world) {
        state.record_edit.reset();
        return true;
    }
    const auto close = [&] { return close_candidate(views, candidate, now, error); };
    try {
        candidate.cancelled |= !current || session.phase != BrowserPhase::ready;
        if (candidate.cancelled) {
            if (close()) { state.record_edit.reset(); }
            return true;
        }
        if (!candidate.started_ms) { candidate.started_ms = now; }
        require_with_context(now >= candidate.started_ms && now - candidate.started_ms < view_transfer_lease_ms,
            "Record candidate acquisition timed out");
        require_with_context(!edit.resources && !edit.values.fields.empty() && edit.values.fields.size() <= smalls::record_snapshot_batch_limit
                && candidate.selections.size() == edit.values.fields.size(),
            "Record candidate requires matching bounded targets and selections");
        for (size_t i = 0; i < edit.values.fields.size(); ++i) {
            require_with_context(edit.values.fields[i].target.owner == candidate.selections[i].owner,
                "Record candidate source owner differs from its target");
        }
        require_with_context(state.phase != BrowserAuthoringPhase::failed && state.phase != BrowserAuthoringPhase::disconnected,
            "Record candidate authoring connection is unavailable");
        if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
        if (!edit.request) {
            WorkspaceCaptureQuery query;
            for (const auto& row : edit.values.fields) {
                query.records.push_back(row.target);
            }
            require_with_context(request_browser_capture(state, std::move(query), now, error), error);
            edit.request = state.capture->request;
            return true;
        }
        require_with_context(state.captured && state.captured->request == edit.request
                && state.captured->status == WorkspaceCaptureStatus::ready,
            "Record candidate baseline capture is unavailable");
        const auto& captured = state.captured->assignments.records.fields;
        require_with_context(captured.size() == edit.values.fields.size(), "Record candidate capture count changed");
        for (size_t i = 0; i < captured.size(); ++i) {
            require_with_context(captured[i].target == edit.values.fields[i].target, "Record candidate captured target changed");
        }
        if (!candidate.request) {
            if (candidate_slot_waiting(views)) { return true; }
            require_with_context(open_browser_records(session, views, candidate.parent, candidate.manifest,
                                     candidate.rules, candidate.selections, now, candidate.request, error),
                error);
            return true;
        }
        const auto row = std::ranges::find(views.rows, candidate.request, &BrowserView::request);
        require_with_context(row != views.rows.end() && matches(*row, candidate) && !row->cancelled,
            "Record candidate view was replaced or cancelled");
        if (row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving) { return true; }
        require_with_context(row->phase == BrowserViewPhase::ready, "Record candidate view was rejected or invalidated");
        // Leave the complete receipt in BrowserViews while close output is full.
        if (views.outgoing.size() >= views.rows.size()) { return true; }
        InformationRecordsView received;
        require_with_context(build_browser_record_values(views, candidate.request, received, error), error);
        const auto* manifest = browser_information(views, candidate.manifest);
        require_with_context(manifest, "Record candidate manifest is unavailable");
        BrowserRecordEdit complete;
        require_with_context(build_candidates(*state.captured, *manifest, received, edit.publication, complete, error), error);
        complete.origin = edit.origin;
        complete.publication_generation = edit.publication_generation;
        if (!close()) { return true; }
        state.record_edit = std::move(complete);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        state.diagnostic = error;
        candidate.cancelled = true;
        return false;
    }
}
bool advance_browser_integer_candidates(BrowserSession& session, BrowserViews& views,
    BrowserAuthoring& state, bool current, uint64_t now, std::string& error)
{
    using namespace server;
    error.clear();
    if (!state.integer_edit || !state.integer_edit->candidate) { return true; }
    auto& edit = *state.integer_edit;
    auto& candidate = *edit.candidate;
    if (session.directory != candidate.directory || session.generation != candidate.catalog_generation
        || views.generation != candidate.catalog_generation || views.world != state.world) {
        state.integer_edit.reset();
        return true;
    }
    try {
        candidate.cancelled |= !current || session.phase != BrowserPhase::ready;
        if (candidate.cancelled) {
            if (close_candidate(views, candidate, now, error)) { state.integer_edit.reset(); }
            return true;
        }
        if (!candidate.started_ms) { candidate.started_ms = now; }
        require_with_context(now >= candidate.started_ms && now - candidate.started_ms < view_transfer_lease_ms,
            "Integer candidate acquisition timed out");
        require_with_context(edit.rows.empty() && edit.dependencies.empty() && !edit.request && edit.choice
                && candidate.selections.size() == 1 && candidate.selections[0].view == edit.choice->source,
            "Integer candidate requires one selected provider and an uncaptured gesture");
        require_with_context(state.phase != BrowserAuthoringPhase::failed && state.phase != BrowserAuthoringPhase::disconnected,
            "Integer candidate authoring connection is unavailable");
        if (state.phase != BrowserAuthoringPhase::ready || state.pending || !state.outgoing.empty()) { return true; }
        if (!candidate.request) {
            if (candidate_slot_waiting(views)) { return true; }
            require_with_context(open_browser_records(session, views, candidate.parent, candidate.manifest,
                                     candidate.rules, candidate.selections, now, candidate.request, error),
                error);
            return true;
        }
        const auto row = std::ranges::find(views.rows, candidate.request, &BrowserView::request);
        require_with_context(row != views.rows.end() && matches(*row, candidate) && !row->cancelled,
            "Integer candidate view was replaced or cancelled");
        if (row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving) { return true; }
        require_with_context(row->phase == BrowserViewPhase::ready, "Integer candidate view was rejected or invalidated");
        if (views.outgoing.size() >= views.rows.size()) { return true; }
        InformationRecordsView received;
        require_with_context(build_browser_record_values(views, candidate.request, received, error), error);
        const auto* manifest = browser_information(views, candidate.manifest);
        require_with_context(manifest, "Integer candidate manifest is unavailable");
        auto request = row->accepted;
        request.op = ViewInterestOp::open;
        request.key.context = {received.context.world, 0, 0};
        request.source_sequence = received.context.sequence;
        request.records = candidate.selections;
        BrowserIntegerEdit complete;
        require_with_context(build_workbench_integer_candidates(*manifest, request, received, {&complete, 1}, error), error);
        require_with_context(complete.choice && complete.choice->source == edit.choice->source
                && (!edit.choice->property || complete.choice->property == edit.choice->property)
                && complete.choice->current == edit.choice->current,
            "Integer candidate no longer matches the displayed property");
        complete.publication = edit.publication;
        if (!close_candidate(views, candidate, now, error)) { return true; }
        state.integer_edit = std::move(complete);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        state.diagnostic = error;
        candidate.cancelled = true;
        return false;
    }
}
} // namespace nw::toolset
