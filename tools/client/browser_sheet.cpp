#include "browser_sheet.hpp"

#include "rml_smalls_bridge.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <stdexcept>

namespace nw::toolset {
namespace {
using Phase = BrowserSheetPhase;

ObjectInspectionSelection selected(const BrowserSheet& sheet)
{
    return {sheet.selection.object, ObjectInspectionSurface::creature_sheet, sheet.language};
}

bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserSheet& sheet)
{
    return session.dependencies.world == sheet.selection.context.world && views.world == sheet.selection.context.world
        && session.generation == sheet.selection.catalog_generation && views.generation == sheet.selection.catalog_generation
        && session.directory == sheet.selection.session_directory;
}

bool matches(const BrowserView& row, const BrowserSheet& sheet)
{
    return row.kind == server::ViewKind::inspections && row.manifest_request == sheet.manifest_request
        && row.parent == sheet.selection.area_request && row.requested_scope == sheet.scope
        && row.selections.empty() && row.information_selections.size() == 1
        && row.information_selections[0] == sheet.information
        && row.accepted.propset_generation == sheet.manifest_generation
        && row.accepted.manifest_subscription == sheet.manifest_context.subscription;
}

bool current_manifest(const BrowserViews& views, const BrowserSheet& sheet)
{
    const auto* manifest = browser_information(views, sheet.manifest_request);
    const auto row = std::ranges::find(views.rows, sheet.manifest_request, &BrowserView::request);
    return manifest && manifest->generation == sheet.manifest_generation && row != views.rows.end()
        && row->accepted.key.context == sheet.manifest_context;
}

bool waiting(const BrowserViews& views)
{
    if (!views.outgoing.empty() || std::ranges::any_of(views.rows, [](const auto& row) {
            return row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::receiving;
        })) { return true; }
    const auto inspections = std::span{views.rows}.subspan(2, 2);
    return std::ranges::any_of(inspections, [](const auto& row) {
        return row.phase == BrowserViewPhase::ready || row.phase == BrowserViewPhase::applying;
    }) || std::ranges::none_of(inspections, [](const auto& row) { return row.phase == BrowserViewPhase::empty; });
}

bool release(const BrowserSession& session, BrowserViews& views, BrowserAreaPresentation& presentation,
    RmlSmallsBridge& bridge, uint64_t now, const BrowserSheet& sheet, std::string& error)
{
    if (!bridge.publish_creature_sheet_inspections({}, error)) { return false; }
    if (presentation.inspection_request == sheet.request && presentation.area_request == sheet.selection.area_request
        && presentation.context == sheet.selection.context && presentation.session_directory == sheet.selection.session_directory) {
        presentation.details.clear();
        presentation.classes.clear();
        presentation.inspection_request = 0;
    }
    if (!sheet.request || !same_session(session, views, sheet)) { return true; }
    const auto row = std::ranges::find(views.rows, sheet.request, &BrowserView::request);
    if (row == views.rows.end()) { return true; }
    require_with_context(matches(*row, sheet), "Sheet request no longer belongs to this selection");
    return close_browser_views(views, {&sheet.request, 1}, now, error);
}
} // namespace

bool begin_browser_sheet(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    RmlSmallsBridge& bridge, const BrowserAreaSelection& selection,
    uint64_t manifest_request, std::span<const WorkbenchInformationBinding> bindings, LanguageID language,
    std::string_view active_resource, uint64_t now, BrowserSheet& output, std::string& error)
{
    ERRARE("[client/sheet] begin world {} area request {} object {} language {}",
        selection.context.world, selection.area_request, selection.object.to_ull(), uint32_t(language));
    error.clear();
    bool changed = false;
    try {
        require_with_context(output.phase != Phase::reset_required, "Sheet requires a connection reset");
        require_with_context(browser_area_selection_current(session, views, viewer, presentation, active_resource, selection),
            "Sheet selection no longer belongs to the active server root");
        const ObjectInspection empty{{selection.object, ObjectInspectionSurface::creature_sheet, language}, {}};
        require_with_context(valid_object_inspection_selection(empty.selection), "Sheet requires a Creature and a supported language");
        require_with_context(views.discovered && (views.capabilities & server::read_information_views), "Server named information capability is unavailable");
        const auto* manifest = browser_information(views, manifest_request);
        const auto metadata = std::ranges::find(views.rows, manifest_request, &BrowserView::request);
        require_with_context(manifest && metadata != views.rows.end(), "Sheet requires a live information manifest");
        BrowserSheet next{.phase = Phase::loading, .selection = selection, .scope = presentation.area, .language = language, .manifest_context = metadata->accepted.key.context, .manifest_request = manifest_request, .manifest_generation = manifest->generation, .started_ms = now};
        if (!select_workbench_information(bindings, ObjectWorkbenchSurface::sheet, {&selection.object, 1}, language, {&next.information, 1}, error)
            || !server::validate_information_selections(*manifest, {&next.information, 1}, error)) { return false; }
        if (!cancel_browser_sheet(session, views, presentation, bridge, now, output, error)) { return false; }
        changed = true;
        auto intent = next.selection;
        if (!apply_browser_area_selection(intent, session, views, viewer, presentation, active_resource, now, error)) {
            throw std::runtime_error(error_with_context(error));
        }
        if (!bridge.publish_creature_sheet_inspections({&empty, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (changed) {
            output.phase = Phase::reset_required;
            output.diagnostic = error;
        }
        return false;
    }
}

BrowserSheetPhase advance_browser_sheet(BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    RmlSmallsBridge& bridge, std::string_view active_resource, uint64_t now, BrowserSheet& output)
{
    if (output.phase != Phase::loading && output.phase != Phase::installed) { return output.phase; }
    ERRARE("[client/sheet] advance world {} object {} request {} phase {}",
        output.selection.context.world, output.selection.object.to_ull(), output.request, int(output.phase));
    std::string error;
    bool handoff = false;
    try {
        require_with_context(browser_area_selection_current(session, views, viewer, presentation, active_resource, output.selection)
                && browser_selected_object(viewer, presentation) == output.selection.object && current_manifest(views, output),
            "Sheet selection, active resource or information manifest is no longer current");
        if (!output.request) {
            require_with_context(now >= output.started_ms && now - output.started_ms < server::view_transfer_lease_ms,
                "Sheet timed out waiting for request capacity");
            if (waiting(views)) { return output.phase; }
            if (!open_browser_presentations(session, views, output.selection.area_request, output.manifest_request,
                    {&output.information, 1}, now, output.request, error)) {
                throw std::runtime_error(error_with_context(error));
            }
            return output.phase;
        }
        const auto row = std::ranges::find(views.rows, output.request, &BrowserView::request);
        require_with_context(row != views.rows.end() && matches(*row, output) && !row->cancelled,
            "Sheet request was replaced or cancelled");
        if (output.phase == Phase::installed) {
            require_with_context(row->phase != BrowserViewPhase::applying
                    || (now >= row->progress_ms && now - row->progress_ms < server::view_transfer_lease_ms),
                "Sheet installation acknowledgement timed out");
            require_with_context(presentation.inspection_request == output.request
                    && (row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live)
                    && row->accepted.key.context.world == output.selection.context.world
                    && row->accepted.key.context.sequence == output.selection.context.sequence
                    && presentation.details.size() == 1 && presentation.details[0].object == output.selection.object,
                "Installed Sheet was closed or invalidated");
            return output.phase;
        }
        require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving || row->phase == BrowserViewPhase::ready,
            "Sheet request was rejected, closed or invalidated");
        require_with_context(now >= row->progress_ms && now - row->progress_ms < server::view_transfer_lease_ms,
            "Sheet receipt or installation timed out");
        if (row->phase != BrowserViewPhase::ready || !views.outgoing.empty()) { return output.phase; }
        std::vector<NamedInspection> received;
        if (!build_browser_presentations(views, output.request, received, error)) { throw std::runtime_error(error_with_context(error)); }
        require_with_context(received.size() == 1 && received[0].selection == output.information,
            "Sheet receipt does not match the selected named information");
        const ObjectInspection value{selected(output), std::move(received[0].rows)};
        std::vector<ObjectDetailsSnapshot> details(1);
        if (!build_inspection_details({&value, 1}, details, error)
            || !bridge.publish_creature_sheet_inspections({&value, 1}, error)) { throw std::runtime_error(error_with_context(error)); }
        handoff = true;
        presentation.details = std::move(details);
        presentation.classes.clear();
        presentation.inspection_request = output.request;
        if (!install_browser_views(views, {&output.request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
        output.phase = Phase::installed;
        return output.phase;
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        bool reset = handoff;
        try {
            if (!release(session, views, presentation, bridge, now, output, error)) { reset = true; }
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (reset && !error.empty()) { output.diagnostic += "\n" + error; }
        output.phase = reset ? Phase::reset_required : Phase::failed;
        return output.phase;
    }
}

bool cancel_browser_sheet(const BrowserSession& session, BrowserViews& views,
    BrowserAreaPresentation& presentation, RmlSmallsBridge& bridge,
    uint64_t now, BrowserSheet& output, std::string& error)
{
    ERRARE("[client/sheet] cancel world {} object {} request {}",
        output.selection.context.world, output.selection.object.to_ull(), output.request);
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    try {
        require_with_context(output.phase != Phase::reset_required, "Sheet requires a connection reset");
        if (!release(session, views, presentation, bridge, now, output, error)) { throw std::runtime_error(error_with_context(error)); }
        output = {};
        return true;
    } catch (const std::exception& ex) {
        output.phase = Phase::reset_required;
        output.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::toolset
