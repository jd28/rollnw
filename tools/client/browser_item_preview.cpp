#include "browser_item_preview.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
using Phase = BrowserItemPreviewsPhase;
using namespace server;

const BrowserView* find(const BrowserViews& views, uint64_t request)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    return request && row != views.rows.end() ? &*row : nullptr;
}
bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserItemPreviews& demand)
{
    return session.dependencies.world == demand.selection.context.world && views.world == demand.selection.context.world
        && session.generation == demand.selection.catalog_generation && views.generation == demand.selection.catalog_generation
        && session.directory == demand.selection.session_directory;
}
bool owns(const render::viewer::ViewerSession& viewer, const BrowserItemPreviews& demand)
{
    return demand.installed_scene && viewer.scene_generation() == demand.installed_scene && viewer.scene()
        && viewer.scene()->external_object_identities && viewer.active_object() == demand.item;
}
bool matches(const BrowserView& row, const BrowserItemPreviews& demand)
{
    return row.kind == ViewKind::information_records && row.parent == demand.selection.area_request
        && row.requested_scope == demand.area && row.inventory_request == demand.inventory_request
        && row.manifest_request == demand.manifest_request && row.rules_request == demand.rules_request
        && row.record_selections == demand.selections && row.accepted.propset_generation == demand.manifest_generation
        && row.accepted.manifest_subscription == demand.information_context.subscription
        && row.accepted.catalogue_generation == demand.rules_generation;
}
void lease(uint64_t then, uint64_t now)
{
    ERRARE("[client/item-preview] progress {} now {} limit {}", then, now, view_transfer_lease_ms);
    require_with_context(now >= then && now - then < view_transfer_lease_ms, "Item preview acquisition or acknowledgement timed out");
}
bool release(const BrowserSession& session, BrowserViews& views, render::viewer::ViewerSession& viewer,
    uint64_t now, BrowserItemPreviews& demand, std::string& error, bool retain_scene = false)
{
    if (!retain_scene) {
        if (owns(viewer, demand)) { viewer.clear(); }
        demand.installed_scene = 0;
        demand.renderable = false;
        demand.records.clear();
        demand.installed_resource_generation = 0;
    }
    demand.assets = {};
    demand.pending_records.clear();
    demand.reuse_visuals = false;
    if (same_session(session, views, demand)) {
        if (const auto* row = find(views, demand.request)) {
            require_with_context(matches(*row, demand), "Item preview cleanup request belongs to another consumer");
            if (!close_browser_views(views, {&demand.request, 1}, now, error)) { return false; }
        }
    }
    demand.request = 0;
    return true;
}
} // namespace

bool begin_browser_item_previews(const BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& area_viewer, const BrowserAreaPresentation& presentation,
    const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, const BrowserDetails& root,
    std::span<const PreviewRecordBinding> bindings, int32_t variant,
    render::viewer::ViewerSession& item_viewer, uint64_t now, BrowserItemPreviews& output, std::string& error)
{
    ERRARE("[client/item-preview] begin Item {} root {} inventory {} variant {}",
        root.object.to_ull(), root.publication, root.inventory_request, variant);
    error.clear();
    try {
        require_with_context(output.phase != Phase::reset_required && root.object.type == ObjectType::item
                && browser_details_current(session, views, area_viewer, presentation, widget, workspace, root),
            "Item preview requires current installed Item Details");
        require_with_context(&item_viewer != &area_viewer
                && &item_viewer.render_resources() == &area_viewer.render_resources()
                && (!item_viewer.scene() || owns(item_viewer, output)),
            "Item preview requires its separate matching render session");
        const auto* manifest = browser_information(views, root.manifest_request);
        const auto* metadata = find(views, root.manifest_request);
        const auto* rules = browser_rule_catalogues(views, root.rules_request);
        require_with_context(views.discovered && manifest && metadata && rules, "Item preview metadata is unavailable");
        BrowserItemPreviews next{.phase = Phase::loading, .selection = root.selection, .area = root.area, .item = root.object, .root_publication = root.publication, .inventory_request = root.inventory_request, .information_context = metadata->accepted.key.context, .rules_context = rules->manifest().context, .manifest_request = root.manifest_request, .manifest_generation = manifest->generation, .rules_request = root.rules_request, .rules_generation = rules->manifest().generation, .started_ms = now, .variant = variant};
        const ItemPreviewSelection selected{root.object, variant};
        if (!select_workbench_item_previews(bindings, *manifest, {&selected, 1}, next.selections, error)) { return false; }
        next.bindings.assign(bindings.begin(), bindings.end());
        const bool retain = output.item == root.object && owns(item_viewer, output)
            && same_session(session, views, output)
            && output.selection.service_generation == root.selection.service_generation;
        if (!cancel_browser_item_previews(session, views, item_viewer, now, output, error, retain)) { return false; }
        if (output.phase == Phase::suspended) {
            next.installed_scene = output.installed_scene;
            next.renderable = output.renderable;
            next.mannequin = output.mannequin;
            next.displayed_variant = output.displayed_variant;
            if (next.manifest_generation == output.manifest_generation && next.rules_generation == output.rules_generation
                && next.bindings == output.bindings) {
                next.records = std::move(output.records);
                next.installed_resource_generation = output.installed_resource_generation;
            }
        }
        next.viewport_generation = item_viewer.scene_generation();
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

BrowserItemPreviewsPhase advance_browser_item_previews(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& area_viewer, const BrowserAreaPresentation& presentation,
    const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace, const BrowserDetails& root,
    render::viewer::ViewerSession& item_viewer, uint64_t now, BrowserItemPreviews& output)
{
    if (output.phase == Phase::idle || output.phase == Phase::reset_required || output.phase == Phase::suspended) { return output.phase; }
    ERRARE("[client/item-preview] advance Item {} request {} phase {}", output.item.to_ull(), output.request, int(output.phase));
    std::string error;
    if (root.object != output.item || root.publication != output.root_publication || root.phase != BrowserDetailsPhase::installed) {
        (void)cancel_browser_item_previews(session, views, item_viewer, now, output, error);
        return output.phase;
    }
    if (output.phase == Phase::failed) { return output.phase; }
    bool reset = false;
    try {
        require_with_context(same_session(session, views, output) && views.discovered
                && root.inventory_request == output.inventory_request && root.area == output.area
                && browser_details_current(session, views, area_viewer, presentation, widget, workspace, root)
                && (output.installed_scene ? owns(item_viewer, output) : item_viewer.scene_generation() == output.viewport_generation),
            "Item preview source, selection or viewport was replaced");
        const auto* manifest = browser_information(views, output.manifest_request);
        const auto* metadata = find(views, output.manifest_request);
        const auto* rules = browser_rule_catalogues(views, output.rules_request);
        require_with_context(manifest && metadata && rules && manifest->generation == output.manifest_generation
                && metadata->accepted.key.context == output.information_context
                && rules->manifest().generation == output.rules_generation && rules->manifest().context == output.rules_context,
            "Item preview information or rules metadata was replaced");
        if (!output.request) {
            lease(output.started_ms, now);
            if (browser_records_waiting(views)) { return output.phase; }
            if (!open_browser_records(session, views, output.inventory_request ? output.inventory_request : output.selection.area_request,
                    output.manifest_request, output.rules_request, output.selections, now, output.request, error)) {
                throw std::runtime_error(error_with_context(error));
            }
            return output.phase;
        }
        const auto* row = find(views, output.request);
        require_with_context(row && matches(*row, output) && !row->cancelled, "Item preview request was replaced or cancelled");
        if (output.phase == Phase::installed) {
            require_with_context((row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live)
                    && row->accepted.key.context.sequence == output.selection.context.sequence,
                "Installed Item preview interest was invalidated");
            if (row->phase == BrowserViewPhase::applying) { lease(row->progress_ms, now); }
            return output.phase;
        }
        lease(row->progress_ms, now);
        require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving || row->phase == BrowserViewPhase::ready,
            "Item preview interest was rejected or invalidated");
        if (row->phase != BrowserViewPhase::ready) { return output.phase; }
        if (output.reuse_visuals && output.installed_resource_generation != kernel::resman().generation()) { output.reuse_visuals = false; }
        if (!output.reuse_visuals && output.assets.model_assets.phase == NwnModelAssetPhase::idle) {
            InformationRecordsView received;
            if (!build_browser_record_values(views, output.request, received, error)) { throw std::runtime_error(error_with_context(error)); }
            if (output.installed_scene && output.installed_resource_generation == kernel::resman().generation()
                && output.records == received.results) {
                output.reuse_visuals = true;
                return output.phase;
            }
            auto request = row->accepted;
            request.op = ViewInterestOp::open;
            request.key.context = {output.selection.context.world, 0, 0};
            request.source_sequence = output.selection.context.sequence;
            request.records = output.selections;
            WorkbenchItemPreviews values;
            if (!build_workbench_item_previews(output.bindings, *manifest, request, received, values, error)
                || !begin_nwn_item_assets(session, kernel::resman(), values, output.assets, error)) {
                throw std::runtime_error(error_with_context(error));
            }
            output.pending_records = std::move(received.results);
            return output.phase;
        }
        if (!output.reuse_visuals && output.assets.model_assets.phase != NwnModelAssetPhase::ready) {
            const auto phase = advance_nwn_model_assets(session, kernel::resman(), output.assets.model_assets);
            require_with_context(phase != NwnModelAssetPhase::failed, output.assets.model_assets.diagnostic);
            return output.phase;
        }
        if (!views.outgoing.empty()) { return output.phase; }
        std::vector<uint64_t> retained;
        for (const auto& other : views.rows) {
            if (other.kind == ViewKind::information_records && other.phase == BrowserViewPhase::live) { retained.push_back(other.request); }
        }
        if (!output.reuse_visuals) {
            if (!publish_nwn_model_assets(session, kernel::resman(), output.assets.model_assets, error)) { throw std::runtime_error(error_with_context(error)); }
            std::array<std::unique_ptr<render::viewer::PreviewScene>, 1> scenes;
            if (!build_nwn_item_scenes(session, output.assets, item_viewer.render_resources(), scenes, error)) { throw std::runtime_error(error_with_context(error)); }
            output.mannequin = output.assets.previews.objects[0].mannequin;
            output.displayed_variant = output.assets.previews.objects[0].visual.body_variant;
            output.renderable = !scenes[0]->static_models.empty();
            if (output.installed_scene) {
                const auto result = item_viewer.replace_prepared_object(output.installed_scene, scenes[0]);
                reset = result.status == render::viewer::ObjectVisualRefreshStatus::failed;
                require_with_context(result.ok(), result.diagnostic);
            } else {
                require_with_context(item_viewer.install_prepared_object(scenes[0], "Server Item preview"), "Item preview scene handoff failed");
            }
            output.installed_scene = item_viewer.scene_generation();
            output.records = std::move(output.pending_records);
            output.installed_resource_generation = kernel::resman().generation();
        }
        reset = true; // Applied failure after handoff requires connection reset.
        if (!install_browser_views(views, {&output.request, 1}, now, error, retained)) { throw std::runtime_error(error_with_context(error)); }
        output.assets = {};
        output.phase = Phase::installed;
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        try {
            if (!release(session, views, item_viewer, now, output, error)) { reset = true; }
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (reset && !error.empty()) { output.diagnostic += "\n" + error; }
        output.phase = reset ? Phase::reset_required : Phase::failed;
    }
    return output.phase;
}

bool cancel_browser_item_previews(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& item_viewer, uint64_t now, BrowserItemPreviews& output, std::string& error, bool retain_scene)
{
    ERRARE("[client/item-preview] cancel Item {} request {}", output.item.to_ull(), output.request);
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    try {
        require_with_context(output.phase != Phase::reset_required, "Item preview requires a connection reset");
        const bool retain = retain_scene && session.phase == BrowserPhase::ready
            && same_session(session, views, output) && owns(item_viewer, output)
            && output.selection.service_generation == kernel::services().generation()
            && (output.phase == Phase::installed || output.phase == Phase::loading || output.phase == Phase::suspended);
        if (!release(session, views, item_viewer, now, output, error, retain)) { throw std::runtime_error(error_with_context(error)); }
        if (retain) {
            output.phase = Phase::suspended;
        } else {
            output = {};
        }
        return true;
    } catch (const std::exception& ex) {
        output.phase = Phase::reset_required;
        output.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::toolset
