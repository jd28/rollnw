#include "browser_area_loading.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
using Phase = BrowserAreaLoadingPhase;

bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserAreaLoading& loading)
{
    return session.dependencies.world == loading.world && views.world == loading.world
        && session.generation == loading.catalog_generation && views.generation == loading.catalog_generation
        && session.directory == loading.session_directory;
}

bool close_pending(const BrowserSession& session, BrowserViews& views,
    const BrowserAreaLoading& loading, uint64_t now, std::string& error)
{
    if (!loading.request || !same_session(session, views, loading)) { return true; }
    const auto row = std::ranges::find(views.rows, loading.request, &BrowserView::request);
    if (row == views.rows.end()) { return true; }
    require_with_context(row->kind == server::ViewKind::area && row->resource == loading.resource,
        "Area loading request no longer belongs to its catalog resource");
    return close_browser_views(views, {&loading.request, 1}, now, error);
}

bool waiting_for_capacity(const BrowserViews& views)
{
    const bool pipelined = views.transfer_window > 0;
    size_t in_flight = 0;
    for (const auto& row : views.rows) {
        if (row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::receiving) {
            if (!pipelined) { return true; }
            ++in_flight;
        }
    }
    if (pipelined ? (views.outgoing.size() >= views.rows.size() || in_flight >= server::view_transfer_concurrent_limit)
                  : !views.outgoing.empty()) {
        return true;
    }
    const auto areas = std::span{views.rows}.first(2);
    return std::ranges::any_of(areas, [](const auto& row) {
        return row.phase == BrowserViewPhase::ready || row.phase == BrowserViewPhase::applying;
    }) || std::ranges::none_of(areas, [](const auto& row) { return row.phase == BrowserViewPhase::empty; });
}
} // namespace

bool retained_browser_area_scene_current(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaLoading& loading)
{
    return loading.phase == Phase::loading && loading.retained_scene
        && session.phase == BrowserPhase::ready && same_session(session, views, loading)
        && browser_area_scene_current(session, loading.resource, *loading.retained_scene, viewer);
}

bool begin_browser_area_loading(BrowserSession& session, BrowserViews& views,
    uint32_t resource, bool toolset, uint64_t now, BrowserAreaLoading& output, std::string& error)
{
    ERRARE("[client/area] begin world {} catalog {} resource {} overlays {}",
        session.dependencies.world, session.generation, resource, toolset);
    error.clear();
    try {
        require_with_context(output.phase != Phase::loading && output.phase != Phase::reset_required,
            "Cancel the pending area or reset the connection before opening another area");
        require_with_context(session.phase == BrowserPhase::ready && session.dependencies.world && session.generation
                && resource && resource <= session.catalog.size() && session.catalog[resource - 1].id == resource
                && (session.catalog[resource - 1].type == ResourceType::caf && session.catalog[resource - 1].format == "json"),
            "Area loading requires a ready session and a supported catalog Area");
        BrowserAreaLoading next{.phase = Phase::loading, .resource = resource, .toolset = toolset, .started_ms = now, .world = session.dependencies.world, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .session_directory = session.directory};
        if (!views.world) {
            require_with_context(enable_browser_views(session, views, now, error), error);
        } else {
            require_with_context(same_session(session, views, next), "Area discovery belongs to another session");
        }
        output = std::move(next);
        LOG_F(INFO, "[client/area] opening '{}'", session.catalog[resource - 1].path);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

BrowserAreaLoadingPhase advance_browser_area_loading(BrowserSession& session, BrowserViews& views,
    BrowserAreaLoading& loading, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& presentation, uint64_t now)
{
    ERRARE("[client/area] advance world {} catalog {} resource {} request {} phase {}",
        loading.world, loading.catalog_generation, loading.resource, loading.request, int(loading.phase));
    (void)reconcile_browser_area_presentation(session, views, viewer, presentation);
    if (loading.phase != Phase::loading && loading.phase != Phase::installed) { return loading.phase; }
    std::string error;
    bool reset = false;
    try {
        require_with_context(session.phase == BrowserPhase::ready && same_session(session, views, loading)
                && kernel::services().generation() == loading.service_generation,
            "Area loading session or resource services changed");
        if (loading.phase == Phase::installed) {
            require_with_context(presentation.area_request == loading.request, "Installed area is no longer available");
            return loading.phase;
        }
        if (!loading.request) {
            require_with_context(now >= loading.started_ms && now - loading.started_ms < server::view_transfer_lease_ms,
                "Area loading timed out waiting for discovery or transfer capacity");
            if (!views.discovered || waiting_for_capacity(views)) { return loading.phase; }
            const bool live_updates = views.interest_revision >= server::view_interest_version;
            require_with_context(open_browser_area(session, views, loading.resource, loading.toolset, now, loading.request, error,
                                     live_updates, live_updates, live_updates),
                error);
            return loading.phase;
        }
        const auto row = std::ranges::find(views.rows, loading.request, &BrowserView::request);
        if (row != views.rows.end() && row->kind == server::ViewKind::area && row->resource == loading.resource
            && !row->cancelled && row->phase == BrowserViewPhase::invalid && row->resync_requested) {
            require_with_context(now >= loading.started_ms && now - loading.started_ms < server::view_transfer_lease_ms,
                "Area acquisition lease expired during resync");
            require_with_context(close_pending(session, views, loading, now, error), error);
            if (loading.next_object) {
                // Retain the repair set: some owners no longer match the old
                // snapshot, even if the next snapshot reverts to that baseline.
                require_with_context(loading.retained_scene
                        && viewer.scene_generation() == loading.retained_scene->scene_generation,
                    "Partially refreshed area scene was replaced");
            }
            loading.request = 0;
            loading.assets = {};
            loading.next_object = loading.visual_publication = 0;
            loading.refreshing = false;
            return loading.phase;
        }
        require_with_context(row != views.rows.end() && row->kind == server::ViewKind::area && row->resource == loading.resource
                && !row->cancelled && (row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving || row->phase == BrowserViewPhase::ready),
            "Area request was closed, rejected or invalidated");
        require_with_context(now >= row->progress_ms && now - row->progress_ms < server::view_transfer_lease_ms,
            "Area receipt or installation lease expired");
        if (row->phase != BrowserViewPhase::ready) { return loading.phase; }
        const auto* snapshot = std::get_if<server::AreaViewSnapshot>(&row->snapshot);
        require_with_context(snapshot && snapshot->context == row->accepted.key.context && snapshot->view.area == row->accepted.area,
            "Area loading snapshot does not match its accepted request");
        if (loading.retained_scene) {
            auto& retained = *loading.retained_scene;
            if (!loading.refreshing) {
                if (!views.outgoing.empty()) { return loading.phase; }
                if (loading.changed_objects.empty()
                    && reuse_browser_area_scene(session, views, loading.request, retained, viewer, presentation, now, error)) {
                    loading.retained_scene.reset();
                    loading.phase = Phase::installed;
                    return loading.phase;
                }
                require_with_context(error.empty(), error);
                if (browser_area_scene_current(session, row->resource, retained, viewer)) {
                    const server::AreaViewSnapshot previous{retained.context, retained.source};
                    BrowserAreaChanges changes;
                    require_with_context(compare_browser_area_views({&previous, 1}, {snapshot, 1}, {&changes, 1}, error), error);
                    if (!changes.structural) {
                        const bool repair = !loading.changed_objects.empty();
                        loading.changed_objects.reserve(loading.changed_objects.size() + changes.objects.size());
                        for (const auto& changed : changes.objects) {
                            loading.changed_objects.push_back(changed.index);
                        }
                        if (repair) {
                            std::sort(loading.changed_objects.begin(), loading.changed_objects.end());
                            loading.changed_objects.erase(
                                std::unique(loading.changed_objects.begin(), loading.changed_objects.end()),
                                loading.changed_objects.end());
                        }
                        loading.refreshing = true;
                        loading.visual_publication = viewer.prepared_visual_publication();
                    }
                }
                if (!loading.refreshing) {
                    viewer.clear();
                    loading.retained_scene.reset();
                }
            }
            if (loading.refreshing) {
                require_with_context(browser_area_scene_current(session, row->resource, retained, viewer)
                        && viewer.prepared_visual_publication() == loading.visual_publication,
                    "Area visual refresh lost its displayed scene or resource generation");
                if (loading.next_object < loading.changed_objects.size()) {
                    const auto count = std::min(size_t{16}, loading.changed_objects.size() - loading.next_object);
                    const auto selected = std::span{loading.changed_objects}.subspan(loading.next_object, count);
                    if (loading.assets.tiles.phase == NwnTileAssetPhase::idle) {
                        require_with_context(begin_nwn_area_object_assets(session, kernel::resman(), *snapshot, selected,
                                                 loading.toolset ? ObjectVisualRenderMode::toolset : ObjectVisualRenderMode::game,
                                                 loading.assets, error),
                            error);
                        return loading.phase;
                    }
                    if (loading.assets.tiles.phase != NwnTileAssetPhase::ready) {
                        const auto phase = advance_nwn_area_assets(session, kernel::resman(), loading.assets);
                        require_with_context(phase != NwnTileAssetPhase::failed, loading.assets.tiles.diagnostic);
                        return loading.phase;
                    }
                    if (!views.outgoing.empty()) { return loading.phase; }
                    require_with_context(publish_nwn_area_assets(session, kernel::resman(), loading.assets, error), error);
                    std::vector<std::unique_ptr<render::viewer::PreviewScene>> replacements(count);
                    require_with_context(build_nwn_area_object_scenes(session, loading.assets, *snapshot,
                                             viewer.render_resources(), replacements, error),
                        error);
                    const auto exchanged = viewer.exchange_prepared_area_visuals(retained.scene_generation,
                        loading.visual_publication, replacements);
                    reset = exchanged.status == render::viewer::ObjectVisualRefreshStatus::failed;
                    require_with_context(exchanged.ok(), exchanged.diagnostic);
                    loading.visual_publication = viewer.prepared_visual_publication();
                    retained.resource_generation = kernel::resman().generation();
                    loading.next_object += count;
                    loading.assets = {};
                    if (loading.next_object < loading.changed_objects.size()) { return loading.phase; }
                }
                // All owners now display this replacement. Only this handoff
                // rebinds authoring/inspection authority and acknowledges applied.
                retained.source = snapshot->view;
                retained.context = snapshot->context;
                const bool rebound = reuse_browser_area_scene(session, views, loading.request, retained,
                    viewer, presentation, now, error);
                require_with_context(rebound,
                    error.empty() ? "Cannot bind refreshed area publication" : error);
                loading.retained_scene.reset();
                loading.changed_objects.clear();
                loading.refreshing = false;
                loading.phase = Phase::installed;
                return loading.phase;
            }
        }
        if (loading.assets.tiles.phase == NwnTileAssetPhase::idle) {
            LOG_F(INFO, "[client/area] received '{}': {} tiles, {} objects, {} model rows",
                session.catalog[loading.resource - 1].path, snapshot->view.tiles.size(),
                snapshot->view.objects.size(), snapshot->view.models.size());
            require_with_context(begin_nwn_area_assets(session, kernel::resman(), {snapshot, 1},
                                     loading.toolset ? ObjectVisualRenderMode::toolset : ObjectVisualRenderMode::game, loading.assets, error),
                error);
            return loading.phase;
        }
        if (loading.assets.tiles.phase != NwnTileAssetPhase::ready) {
            const auto phase = advance_nwn_area_assets(session, kernel::resman(), loading.assets);
            require_with_context(phase != NwnTileAssetPhase::failed, loading.assets.tiles.diagnostic);
            return loading.phase;
        }
        if (!views.outgoing.empty()) { return loading.phase; }
        LOG_F(INFO, "[client/area] assets ready for '{}': {} resources, {} models",
            session.catalog[loading.resource - 1].path, loading.assets.tiles.model_assets.assets.size(),
            loading.assets.tiles.model_assets.models.size());
        require_with_context(publish_nwn_area_assets(session, kernel::resman(), loading.assets, error), error);
        const auto before = viewer.scene_generation();
        if (!install_browser_area_presentation(session, views, loading.request, loading.assets, viewer, presentation, now, error)) {
            reset = before != viewer.scene_generation();
            require_with_context(false, error.empty() ? "Area installation did not complete" : error);
        }
        loading.assets = {};
        loading.phase = Phase::installed;
        LOG_F(INFO, "[client/area] installed '{}'", session.catalog[loading.resource - 1].path);
        return loading.phase;
    } catch (const std::exception& ex) {
        loading.diagnostic = error_with_context(ex.what());
        if (loading.retained_scene) {
            if (viewer.scene_generation() == loading.retained_scene->scene_generation) { viewer.clear(); }
            loading.retained_scene.reset();
        }
        loading.assets = {};
        try {
            if (!close_pending(session, views, loading, now, error)) { reset = true; }
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (reset) {
            if (!error.empty() && loading.diagnostic.find(error) == std::string::npos) { loading.diagnostic += "\n" + error; }
            viewer.clear();
            presentation = {};
        }
        loading.phase = reset ? Phase::reset_required : Phase::failed;
        return loading.phase;
    }
}

bool cancel_browser_area_loading(const BrowserSession& session, BrowserViews& views,
    BrowserAreaLoading& loading, uint64_t now, std::string& error)
{
    ERRARE("[client/area] cancel world {} resource {} request {}", loading.world, loading.resource, loading.request);
    error.clear();
    try {
        require_with_context(loading.phase != Phase::reset_required, "Area loading requires a connection reset");
        if (loading.phase != Phase::installed) { require_with_context(close_pending(session, views, loading, now, error), error); }
        loading = {};
        return true;
    } catch (const std::exception& ex) {
        loading.assets = {};
        loading.diagnostic = error = error_with_context(ex.what());
        loading.phase = Phase::reset_required;
        return false;
    }
}

} // namespace nw::toolset
