#include "browser_area_objects.hpp"
#include "object_workbench_view.hpp"
#include "workspace.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <tuple>

namespace nw::toolset {
namespace {
using Phase = BrowserAreaObjectsPhase;
using namespace server;

bool owns(const ObjectWorkbenchViewState& widget, const BrowserAreaObjects& value)
{
    return value.publication && widget.placed_objects_publication == value.publication
        && widget.placed_objects_resource == value.resource;
}

bool close_request(const BrowserSession& session, BrowserViews& views,
    uint64_t now, BrowserAreaObjects& value, std::string& error)
{
    if (value.request && session.directory == value.area.session_directory
        && session.dependencies.world == value.area.context.world && views.world == value.area.context.world
        && session.generation == value.area.catalog_generation && views.generation == value.area.catalog_generation) {
        const auto row = std::ranges::find(views.rows, value.request, &BrowserView::request);
        if (row != views.rows.end()) {
            require_with_context(row->kind == ViewKind::information_records && row->parent == value.area.area_request
                    && row->manifest_request == value.manifest_request && row->rules_request == value.rules_request
                    && row->record_selections == value.selections,
                "Placed-object title request belongs to another consumer");
            if (!close_browser_views(views, {&value.request, 1}, now, error)) { return false; }
        }
    }
    value.request = 0;
    value.selections.clear();
    return true;
}

bool waiting(const BrowserViews& views)
{
    size_t occupied = 0;
    for (const auto& row : views.rows) {
        if (row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::receiving) { return true; }
        if (row.kind != ViewKind::information_records || row.phase == BrowserViewPhase::empty) { continue; }
        ++occupied;
        if (row.phase == BrowserViewPhase::ready || row.phase == BrowserViewPhase::applying) { return true; }
    }
    return !views.discovered || !views.outgoing.empty() || occupied == 2;
}
} // namespace

bool cancel_browser_area_objects(const BrowserSession& session, BrowserViews& views,
    ObjectWorkbenchViewState& widget, uint64_t now, BrowserAreaObjects& output, std::string& error)
{
    error.clear();
    if (owns(widget, output)) {
        widget.placed_objects.clear();
        widget.placed_objects_resource.clear();
        widget.placed_objects_titles_pending = false;
    }
    try {
        require_with_context(output.phase != Phase::reset_required, "Placed-object list requires reconnection");
        if (!close_request(session, views, now, output, error)) { throw std::runtime_error(error_with_context(error)); }
        output = {};
        return true;
    } catch (const std::exception& ex) {
        output.diagnostic = error = error_with_context(ex.what());
        output.phase = Phase::reset_required;
        return false;
    }
}

bool advance_browser_area_objects(BrowserSession& session, BrowserViews& views,
    const BrowserMetadata& metadata, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, std::span<const WorkbenchTitleBinding> bindings,
    bool visible, uint64_t now, BrowserAreaObjects& output)
{
    ERRARE("[client/area-objects] world {} area {} request {} completed {} visible {}",
        presentation.context.world, presentation.area.to_ull(), output.request, output.completed, visible);
    const auto before = std::tuple{output.phase, output.publication, output.completed};
    if (output.phase == Phase::reset_required) { return false; }
    std::string error;
    try {
        const auto* tab = workspace.active_tab();
        const auto* manifest = browser_information(views, metadata.requests[0]);
        const auto* rules = browser_rule_catalogues(views, metadata.requests[1]);
        const bool available = tab && tab->kind == WorkspaceTabKind::area && workspace.read_only
            && metadata.phase == BrowserMetadataPhase::ready && manifest && rules;
        const bool metadata_current = available && owns(widget, output) && output.language == widget.toolset_language
            && output.resource == tab->detail && output.manifest_request == metadata.requests[0]
            && output.manifest_generation == manifest->generation && output.rules_request == metadata.requests[1]
            && output.rules_generation == rules->manifest().generation;
        bool current = metadata_current
            && browser_area_selection_current(session, views, viewer, presentation, tab->detail, output.area);
        if (output.phase == Phase::ready && !output.request && metadata_current && !current) {
            if (const auto selected = capture_browser_area_selection(session, views, viewer, presentation, tab->detail, presentation.area);
                selected && selected->area_request == output.area.area_request
                && selected->context.world == output.area.context.world
                && selected->catalog_generation == output.area.catalog_generation
                && selected->service_generation == output.area.service_generation
                && selected->scene_generation == output.area.scene_generation
                && selected->session_directory == output.area.session_directory
                && selected->resource == output.area.resource
                && selected->object == output.area.object) {
                const auto parent = std::ranges::find(views.rows, selected->area_request, &BrowserView::request);
                if (parent != views.rows.end()) {
                    if (const auto* snapshot = std::get_if<AreaViewSnapshot>(&parent->snapshot);
                        snapshot && snapshot->view.objects.size() == widget.placed_objects.size()
                        && std::equal(snapshot->view.objects.begin(), snapshot->view.objects.end(),
                            widget.placed_objects.begin(),
                            [](const ViewObject& a, const PlacedAreaObjectRow& b) { return a.object == b.object; })) {
                        output.area = *selected;
                        current = true;
                    }
                }
            }
        }
        if (output.phase != Phase::idle && !current) {
            if (!cancel_browser_area_objects(session, views, widget, now, output, error)) { return true; }
        }
        if (!visible || !available) {
            if (!close_request(session, views, now, output, error)) { throw std::runtime_error(error_with_context(error)); }
            output.progress_ms = now; // Hidden time is not a request-capacity lease.
            return before != std::tuple{output.phase, output.publication, output.completed};
        }
        if (output.phase == Phase::idle) {
            const auto selected = capture_browser_area_selection(session, views, viewer, presentation, tab->detail, presentation.area);
            if (!selected) { return before != std::tuple{output.phase, output.publication, output.completed}; }
            require_with_context(widget.placed_objects_publication != UINT64_MAX, "Placed-object publication counter exhausted");
            output.area = *selected;
            output.resource = tab->detail;
            output.language = widget.toolset_language;
            output.manifest_request = metadata.requests[0];
            output.manifest_generation = manifest->generation;
            output.rules_request = metadata.requests[1];
            output.rules_generation = rules->manifest().generation;
            output.bindings.assign(bindings.begin(), bindings.end());
            output.progress_ms = now;
            const auto parent = std::ranges::find(views.rows, selected->area_request, &BrowserView::request);
            const auto& snapshot = std::get<AreaViewSnapshot>(parent->snapshot);
            require_with_context(snapshot.view.objects.size() <= view_objects_limit, "Placed-object list exceeds the Area member limit");
            std::vector<PlacedAreaObjectRow> rows;
            rows.reserve(snapshot.view.objects.size());
            for (const auto& object : snapshot.view.objects) {
                rows.push_back({object.object, ""});
            }
            widget.placed_objects = std::move(rows);
            widget.placed_objects_resource = output.resource;
            widget.placed_objects_titles_pending = !widget.placed_objects.empty();
            output.publication = ++widget.placed_objects_publication;
            output.phase = widget.placed_objects.empty() ? Phase::ready : Phase::loading;
        }
        if (output.phase == Phase::loading) {
            require_with_context(output.completed < widget.placed_objects.size(), "Placed-object rows changed during title acquisition");
            if (!output.request) {
                require_with_context(now >= output.progress_ms && now - output.progress_ms < view_transfer_lease_ms,
                    "Placed-object titles timed out waiting for transfer capacity");
                if (!waiting(views)) {
                    const auto count = std::min(propset_baseline_batch_limit, widget.placed_objects.size() - output.completed);
                    std::vector<ObjectHandle> owners;
                    for (const auto& row : std::span{widget.placed_objects}.subspan(output.completed, count)) {
                        owners.push_back(row.object);
                    }
                    output.selections.resize(count);
                    if (!select_workbench_titles(output.bindings, *manifest, owners, output.language, output.selections, error)
                        || !open_browser_records(session, views, output.area.area_request, output.manifest_request, output.rules_request,
                            output.selections, now, output.request, error)) { throw std::runtime_error(error_with_context(error)); }
                }
            } else {
                const auto row = std::ranges::find(views.rows, output.request, &BrowserView::request);
                require_with_context(row != views.rows.end() && !row->cancelled && row->kind == ViewKind::information_records
                        && row->parent == output.area.area_request && row->manifest_request == output.manifest_request
                        && row->rules_request == output.rules_request && row->record_selections == output.selections
                        && (row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving || row->phase == BrowserViewPhase::ready),
                    "Placed-object title request was replaced, rejected or invalidated");
                require_with_context(now >= row->progress_ms && now - row->progress_ms < view_transfer_lease_ms,
                    "Placed-object title transfer timed out");
                if (row->phase == BrowserViewPhase::ready && views.outgoing.empty()) {
                    InformationRecordsView values;
                    if (!build_browser_record_values(views, output.request, values, error)) { throw std::runtime_error(error_with_context(error)); }
                    auto request = row->accepted;
                    request.op = ViewInterestOp::open;
                    request.source_sequence = output.area.context.sequence;
                    request.key.context = {output.area.context.world, 0, 0};
                    request.records = output.selections;
                    std::vector<std::string> titles(output.selections.size());
                    if (!build_workbench_titles(output.bindings, *manifest, request, values, titles, error)) { throw std::runtime_error(error_with_context(error)); }
                    require_with_context(titles.size() <= widget.placed_objects.size() - output.completed,
                        "Placed-object title batch exceeds remaining rows");
                    for (size_t i = 0; i < titles.size(); ++i) {
                        const auto& target = widget.placed_objects[output.completed + i];
                        require_with_context(target.object == output.selections[i].owner, "Placed-object row owner changed during title acquisition");
                        if (titles[i].empty()) { titles[i] = placed_area_object_type_label(target.object.type); }
                    }
                    for (size_t i = 0; i < titles.size(); ++i) {
                        widget.placed_objects[output.completed + i].name = std::move(titles[i]);
                    }
                    if (!install_browser_views(views, {&output.request, 1}, now, error)
                        || !close_request(session, views, now, output, error)) {
                        output.phase = Phase::reset_required;
                        throw std::runtime_error(error_with_context(error));
                    }
                    output.completed += titles.size();
                    output.progress_ms = now;
                    widget.placed_objects_titles_pending = false;
                    if (output.completed == widget.placed_objects.size()) { output.phase = Phase::ready; }
                }
            }
        }
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        try {
            if (!close_request(session, views, now, output, error)) { output.phase = Phase::reset_required; }
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            output.phase = Phase::reset_required;
        }
        if (!error.empty()) { output.diagnostic += "\n" + error; }
        if (output.phase != Phase::reset_required) { output.phase = output.publication ? Phase::failed : Phase::reset_required; }
        if (owns(widget, output) && output.completed <= widget.placed_objects.size()) {
            widget.placed_objects_titles_pending = false;
            for (auto& row : std::span{widget.placed_objects}.subspan(output.completed)) {
                row.name = placed_area_object_type_label(row.object.type);
            }
        }
    }
    return before != std::tuple{output.phase, output.publication, output.completed};
}
} // namespace nw::toolset
