#include "browser_object_loading.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
using Phase = BrowserObjectLoadingPhase;
using namespace server;

enum class Family { object,
    helper,
    item,
    gallery,
    empty };
Family family(ObjectType type)
{
    switch (type) {
    case ObjectType::creature:
    case ObjectType::door:
    case ObjectType::placeable:
        return Family::object;
    case ObjectType::sound:
    case ObjectType::store:
    case ObjectType::waypoint:
        return Family::helper;
    case ObjectType::item:
        return Family::item;
    case ObjectType::encounter:
        return Family::gallery;
    case ObjectType::trigger:
        return Family::empty;
    default:
        throw std::runtime_error(error_with_context("Unsupported standalone preview type"));
    }
}
const BrowserView* find(const BrowserViews& views, uint64_t request)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    return request && row != views.rows.end() ? &*row : nullptr;
}
bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserObjectLoading& demand)
{
    return session.dependencies.world == demand.world && views.world == demand.world
        && session.generation == demand.catalog_generation && views.generation == demand.catalog_generation
        && session.directory == demand.session_directory;
}
bool owns(const render::viewer::ViewerSession& viewer, const BrowserObjectLoading& demand)
{
    return demand.installed_scene && viewer.scene_generation() == demand.installed_scene && viewer.scene()
        && viewer.scene()->external_object_identities && viewer.active_object() == demand.owner;
}
bool retainable(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserObjectLoading& demand)
{
    return session.phase == BrowserPhase::ready && demand.phase == Phase::installed
        && same_session(session, views, demand) && owns(viewer, demand)
        && demand.service_generation == kernel::services().generation()
        && demand.resource && demand.resource <= session.catalog.size()
        && viewer.loaded_source() == session.catalog[demand.resource - 1].path;
}
bool matches(const BrowserView& row, const BrowserObjectLoading& demand)
{
    return row.kind == ViewKind::information_records && row.parent == demand.root_request
        && row.requested_scope == demand.owner && row.manifest_request == demand.manifest_request
        && row.rules_request == demand.rules_request && row.record_selections == demand.selections;
}
void lease(uint64_t progress, uint64_t now)
{
    ERRARE("[client/object-loading] progress {} now {} limit {}", progress, now, view_transfer_lease_ms);
    require_with_context(now >= progress && now - progress < view_transfer_lease_ms, "Standalone preview lease expired");
}
bool release(const BrowserSession& session, BrowserViews& views, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& presentation, uint64_t now, BrowserObjectLoading& demand, std::string& error, bool retain_scene = false)
{
    const bool retained = demand.retained_scene && viewer.scene_generation() == demand.retained_scene->scene_generation
        && viewer.scene() && viewer.scene()->external_object_identities && viewer.active_object() == demand.retained_scene->owner;
    if (!retain_scene && (owns(viewer, demand) || retained)) { viewer.clear(); }
    demand.installed_scene = 0;
    demand.retained_scene.reset();
    demand.assets = NwnObjectAssets{};
    demand.gallery = {};
    if (demand.root_request && presentation.area_request == demand.root_request && presentation.context == demand.root_context
        && presentation.catalog_generation == demand.catalog_generation && presentation.session_directory == demand.session_directory) { presentation = {}; }
    if (same_session(session, views, demand)) {
        std::vector<uint64_t> requests;
        if (const auto* row = find(views, demand.request)) {
            require_with_context(matches(*row, demand), "Standalone record cleanup belongs to another consumer");
            if (row->phase != BrowserViewPhase::closing) { requests.push_back(demand.request); }
        }
        if (const auto* row = find(views, demand.root_request)) {
            require_with_context(row->kind == ViewKind::object && row->resource == demand.resource,
                "Standalone root cleanup belongs to another resource");
            if (row->phase != BrowserViewPhase::closing) { requests.push_back(demand.root_request); }
        }
        if (!requests.empty() && !close_browser_views(views, requests, now, error)) { return false; }
    }
    demand.root_request = demand.request = 0;
    return true;
}
NwnModelAssets& graph(BrowserObjectLoading& demand)
{
    return std::visit([](auto& assets) -> NwnModelAssets& { return assets.model_assets; }, demand.assets);
}
bool select_records(const PropsetManifest& manifest, BrowserObjectLoading& demand, std::string& error)
{
    switch (family(demand.type)) {
    case Family::object:
        return select_workbench_object_previews(demand.bindings, manifest, {&demand.owner, 1}, demand.selections, error);
    case Family::helper:
        return select_workbench_helper_previews(demand.bindings, manifest, {&demand.owner, 1}, demand.selections, error);
    case Family::item: {
        const ItemPreviewSelection selected{demand.owner, -1};
        return select_workbench_item_previews(demand.bindings, manifest, {&selected, 1}, demand.selections, error);
    }
    case Family::gallery:
        return select_workbench_gallery_previews(demand.bindings, manifest, demand.owner, demand.selections, error);
    case Family::empty:
        return true;
    }
    return false;
}
bool decode_assets(const BrowserSession& session, const PropsetManifest& manifest,
    const BrowserView& row, const InformationRecordsView& received, BrowserObjectLoading& demand, std::string& error)
{
    auto request = row.accepted;
    request.op = ViewInterestOp::open;
    request.key.context = {demand.world, 0, 0};
    request.source_sequence = demand.root_context.sequence;
    request.records = demand.selections;
    switch (family(demand.type)) {
    case Family::object: {
        WorkbenchObjectPreviews values;
        return build_workbench_object_previews(demand.bindings, manifest, request, received, values, error)
            && begin_nwn_object_assets(session, kernel::resman(), values, demand.assets.emplace<NwnObjectAssets>(), error);
    }
    case Family::helper: {
        WorkbenchHelperPreviews values;
        return build_workbench_helper_previews(demand.bindings, manifest, request, received, values, error)
            && begin_nwn_helper_assets(session, kernel::resman(), values, demand.assets.emplace<NwnHelperAssets>(), error);
    }
    case Family::item: {
        WorkbenchItemPreviews values;
        return build_workbench_item_previews(demand.bindings, manifest, request, received, values, error)
            && begin_nwn_item_assets(session, kernel::resman(), values, demand.assets.emplace<NwnItemAssets>(), error);
    }
    case Family::gallery:
        return build_workbench_gallery_previews(demand.bindings, manifest, request, received, demand.gallery, error)
            && (demand.gallery.previews.objects.empty()
                || begin_nwn_object_assets(session, kernel::resman(), demand.gallery.previews, demand.assets.emplace<NwnObjectAssets>(), error));
    case Family::empty:
        return true;
    }
    return false;
}
bool build_scene(const BrowserSession& session, BrowserObjectLoading& demand,
    render::viewer::PreviewRenderResources& resources, std::unique_ptr<render::viewer::PreviewScene>& output, std::string& error)
{
    switch (family(demand.type)) {
    case Family::object:
        return build_nwn_object_scenes(session, std::get<NwnObjectAssets>(demand.assets), resources, {&output, 1}, error);
    case Family::helper:
        return build_nwn_helper_scenes(session, std::get<NwnHelperAssets>(demand.assets), resources, {&output, 1}, error);
    case Family::item:
        return build_nwn_item_scenes(session, std::get<NwnItemAssets>(demand.assets), resources, {&output, 1}, error);
    case Family::gallery:
        return build_nwn_gallery_scene(session, demand.gallery, std::get<NwnObjectAssets>(demand.assets), resources, output, error);
    case Family::empty:
        output = std::make_unique<render::viewer::PreviewScene>();
        output->external_object_identities = true;
        output->owns_root_object = false;
        output->active_object = demand.owner;
        return true;
    }
    return false;
}
} // namespace

std::optional<BrowserObjectSceneReuse> capture_browser_object_scene(const BrowserSession& session,
    const BrowserViews& views, const render::viewer::ViewerSession& viewer, const BrowserObjectLoading& demand)
{
    if (retained_browser_object_scene_current(session, views, viewer, demand)) { return demand.retained_scene; }
    if (!retainable(session, views, viewer, demand)) { return std::nullopt; }
    return BrowserObjectSceneReuse{demand.owner, demand.resource, demand.world, demand.catalog_generation,
        demand.service_generation, demand.installed_scene, demand.session_directory,
        demand.installed_resource_generation, demand.manifest_generation, demand.rules_generation, demand.records};
}

bool retained_browser_object_scene_current(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserObjectLoading& demand)
{
    if (demand.phase != Phase::loading || !demand.retained_scene || session.phase != BrowserPhase::ready
        || !same_session(session, views, demand) || demand.service_generation != kernel::services().generation()
        || !demand.resource || demand.resource > session.catalog.size()) { return false; }
    const auto& retained = *demand.retained_scene;
    return retained.world == demand.world && retained.catalog_generation == demand.catalog_generation
        && retained.service_generation == demand.service_generation && retained.session_directory == demand.session_directory
        && retained.resource == demand.resource && viewer.scene_generation() == retained.scene_generation
        && viewer.scene() && viewer.scene()->external_object_identities && viewer.active_object() == retained.owner
        && viewer.loaded_source() == session.catalog[demand.resource - 1].path;
}

bool load_browser_object_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    ObjectType type, std::vector<PreviewRecordBinding>& output, std::string& error)
{
    ERRARE("[client/object-loading] bindings '{}' type {}", module, int(type));
    try {
        switch (family(type)) {
        case Family::object:
            return load_object_preview_bindings(runtime, module, output, error);
        case Family::helper:
            return load_helper_preview_bindings(runtime, module, output, error);
        case Family::item:
            return load_item_preview_bindings(runtime, module, output, error);
        case Family::gallery:
            return load_gallery_preview_bindings(runtime, module, output, error);
        case Family::empty:
            output.clear();
            error.clear();
            return true;
        }
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
    }
    return false;
}

bool begin_browser_object_loading(const BrowserSession& session, const BrowserViews& views,
    const BrowserMetadata& metadata, uint32_t resource, std::span<const PreviewRecordBinding> bindings,
    uint64_t now, BrowserObjectLoading& output, std::string& error)
{
    ERRARE("[client/object-loading] begin world {} resource {}", session.dependencies.world, resource);
    try {
        require_with_context(output.phase == Phase::idle, "Cancel the previous standalone demand before replacing it");
        require_with_context(session.phase == BrowserPhase::ready && views.discovered
                && metadata.phase == BrowserMetadataPhase::ready && metadata.world == views.world
                && session.dependencies.world == views.world && session.generation == views.generation
                && metadata.catalog_generation == session.generation && metadata.session_directory == session.directory
                && resource && resource <= session.catalog.size() && session.catalog[resource - 1].id == resource,
            "Standalone loading requires the current ready catalog and metadata");
        const auto& source = session.catalog[resource - 1];
        const auto type = serial_id_to_obj_type(ResourceType::to_string(static_cast<ResourceType::type>(source.type)));
        require_with_context(source.format == "json"
                && (family(type) == Family::empty || !bindings.empty()),
            "Standalone preview format or installed bindings are unavailable");
        const auto* manifest = browser_information(views, metadata.requests[0]);
        const auto* information = find(views, metadata.requests[0]);
        const auto* rules = browser_rule_catalogues(views, metadata.requests[1]);
        require_with_context(manifest && information && rules, "Standalone display metadata is unavailable");
        BrowserObjectLoading next{.phase = Phase::loading, .type = type, .resource = resource, .world = views.world, .catalog_generation = views.generation, .service_generation = kernel::services().generation(), .started_ms = now, .manifest_request = metadata.requests[0], .rules_request = metadata.requests[1], .manifest_generation = manifest->generation, .rules_generation = rules->manifest().generation, .information_context = information->accepted.key.context, .rules_context = rules->manifest().context, .session_directory = session.directory};
        next.bindings.assign(bindings.begin(), bindings.end());
        output = std::move(next);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

BrowserObjectLoadingPhase advance_browser_object_loading(BrowserSession& session, BrowserViews& views,
    BrowserObjectLoading& demand, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& presentation, uint64_t now)
{
    if (demand.phase != Phase::loading && demand.phase != Phase::installed) { return demand.phase; }
    ERRARE("[client/object-loading] world {} resource {} root {} records {} phase {}", demand.world,
        demand.resource, demand.root_request, demand.request, int(demand.phase));
    std::string error;
    bool reset = false;
    try {
        require_with_context(session.phase == BrowserPhase::ready && same_session(session, views, demand)
                && kernel::services().generation() == demand.service_generation && views.discovered,
            "Standalone session, catalog or resource services changed");
        if (demand.retained_scene) {
            require_with_context(retained_browser_object_scene_current(session, views, viewer, demand),
                "Retained standalone scene or resource lifetime changed");
        }
        if (!demand.viewport_generation) { demand.viewport_generation = viewer.scene_generation(); }
        require_with_context(demand.installed_scene ? owns(viewer, demand) : viewer.scene_generation() == *demand.viewport_generation,
            "Standalone viewport was replaced");
        const auto* manifest = browser_information(views, demand.manifest_request);
        const auto* information = find(views, demand.manifest_request);
        const auto* rules = browser_rule_catalogues(views, demand.rules_request);
        require_with_context(manifest && information && rules && manifest->generation == demand.manifest_generation
                && information->accepted.key.context == demand.information_context
                && rules->manifest().generation == demand.rules_generation && rules->manifest().context == demand.rules_context,
            "Standalone information or rules metadata changed");
        if (!demand.root_request) {
            lease(demand.started_ms, now);
            if (!views.outgoing.empty() || std::ranges::any_of(views.rows, [](const auto& row) {
                    return row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::receiving;
                })) { return demand.phase; }
            if (!open_browser_object(session, views, demand.resource, now, demand.root_request, error)) { require_with_context(false, error); }
            return demand.phase;
        }
        const auto* root = find(views, demand.root_request);
        require_with_context(root && root->kind == ViewKind::object && root->resource == demand.resource && !root->cancelled,
            "Standalone root was replaced or cancelled");
        if (demand.phase == Phase::loading && root->phase == BrowserViewPhase::invalid && root->resync_requested) {
            lease(demand.started_ms, now);
            auto retained = capture_browser_object_scene(session, views, viewer, demand);
            if (!release(session, views, viewer, presentation, now, demand, error, retained.has_value())) { require_with_context(false, error); }
            demand.retained_scene = std::move(retained);
            demand.owner = ObjectHandle{};
            demand.root_context = {};
            demand.selections.clear();
            demand.records.clear();
            demand.decoded = demand.reuse_visuals = false;
            return demand.phase;
        }
        if (root->phase != BrowserViewPhase::live) {
            lease(root->progress_ms, now);
            require_with_context(root->phase == BrowserViewPhase::opening || root->phase == BrowserViewPhase::receiving
                    || root->phase == BrowserViewPhase::ready || root->phase == BrowserViewPhase::applying,
                "Standalone root was rejected or invalidated");
            if (root->phase == BrowserViewPhase::ready) {
                if (!install_browser_object_presentation(session, views, demand.root_request, presentation, now, error)) {
                    require_with_context(error.empty(), error);
                    return demand.phase;
                }
                demand.owner = presentation.area;
                demand.root_context = presentation.context;
                if (!select_records(*manifest, demand, error)) { require_with_context(false, error); }
            }
            return demand.phase;
        }
        require_with_context(presentation.area_request == demand.root_request && presentation.context == demand.root_context
                && root->accepted.key.context == demand.root_context && browser_object(views, demand.root_request),
            "Standalone installed root binding changed");
        if (family(demand.type) != Family::empty) {
            if (demand.phase == Phase::installed) {
                // Installed standalone scenes have root-object lifetime. Close the
                // acknowledged temporary record interest; a sibling consumer (such as
                // Details) may already have replaced or closed it without invalidating
                // the installed preview scene.
                if (!demand.request) { return demand.phase; }
                const auto* row = find(views, demand.request);
                if (!row) {
                    demand.request = 0;
                    return demand.phase;
                }
                require_with_context(matches(*row, demand)
                        && row->accepted.propset_generation == demand.manifest_generation
                        && row->accepted.catalogue_generation == demand.rules_generation
                        && row->accepted.manifest_subscription == demand.information_context.subscription,
                    "Standalone display request or metadata correlation changed");
                if (row->phase == BrowserViewPhase::closing || row->cancelled) {
                    demand.request = 0;
                    return demand.phase;
                }
                if (row->phase == BrowserViewPhase::applying) {
                    lease(row->progress_ms, now);
                    return demand.phase;
                }
                require_with_context(row->phase == BrowserViewPhase::live,
                    "Standalone installed display interest was invalidated");
                if (views.outgoing.size() < views.rows.size()) {
                    if (!close_browser_views(views, {&demand.request, 1}, now, error)) { require_with_context(false, error); }
                    demand.request = 0;
                } else {
                    lease(row->progress_ms, now);
                }
                return demand.phase;
            }
            if (!demand.request) {
                lease(demand.started_ms, now);
                if (browser_records_waiting(views)) { return demand.phase; }
                if (!open_browser_records(session, views, demand.root_request, demand.manifest_request,
                        demand.rules_request, demand.selections, now, demand.request, error)) { require_with_context(false, error); }
                return demand.phase;
            }
            const auto* row = find(views, demand.request);
            require_with_context(row && matches(*row, demand) && !row->cancelled
                    && row->accepted.propset_generation == demand.manifest_generation
                    && row->accepted.catalogue_generation == demand.rules_generation
                    && row->accepted.manifest_subscription == demand.information_context.subscription,
                "Standalone display request or metadata correlation changed");
            lease(row->progress_ms, now);
            require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving || row->phase == BrowserViewPhase::ready,
                "Standalone display request was rejected or invalidated");
            if (row->phase != BrowserViewPhase::ready) { return demand.phase; }
            if (!demand.decoded) {
                InformationRecordsView received;
                if (!build_browser_record_values(views, demand.request, received, error)) { require_with_context(false, error); }
                const auto* retained = demand.retained_scene ? &*demand.retained_scene : nullptr;
                demand.reuse_visuals = retained && retained->owner == demand.owner
                    && retained->resource_generation == kernel::resman().generation()
                    && retained->manifest_generation == demand.manifest_generation && retained->rules_generation == demand.rules_generation
                    && retained->records == received.results;
                if (!demand.reuse_visuals && !decode_assets(session, *manifest, *row, received, demand, error)) { require_with_context(false, error); }
                demand.records = std::move(received.results);
                demand.decoded = true;
                if (!demand.reuse_visuals) { return demand.phase; }
            }
        } else if (demand.phase == Phase::installed) {
            return demand.phase;
        }
        if (family(demand.type) == Family::empty && demand.retained_scene) {
            const auto& retained = *demand.retained_scene;
            demand.reuse_visuals = retained.owner == demand.owner && retained.resource_generation == kernel::resman().generation()
                && retained.manifest_generation == demand.manifest_generation && retained.rules_generation == demand.rules_generation;
        }
        // Resource publication by another consumer can occur between advances.
        if (demand.reuse_visuals && demand.retained_scene->resource_generation != kernel::resman().generation()) {
            demand.reuse_visuals = false;
            demand.decoded = false;
            return demand.phase;
        }
        const bool needs_assets = !demand.reuse_visuals && family(demand.type) != Family::empty
            && !(family(demand.type) == Family::gallery && demand.gallery.previews.objects.empty());
        if (needs_assets && graph(demand).phase != NwnModelAssetPhase::ready) {
            const auto phase = advance_nwn_model_assets(session, kernel::resman(), graph(demand));
            require_with_context(phase != NwnModelAssetPhase::failed, graph(demand).diagnostic);
            return demand.phase;
        }
        if (!views.outgoing.empty()) { return demand.phase; }
        if (needs_assets) {
            if (!publish_nwn_model_assets(session, kernel::resman(), graph(demand), error)) { require_with_context(false, error); }
        }
        if (!demand.reuse_visuals) {
            std::unique_ptr<render::viewer::PreviewScene> scene;
            if (!build_scene(session, demand, viewer.render_resources(), scene, error)) { require_with_context(false, error); }
            if (demand.retained_scene && demand.retained_scene->owner == demand.owner) {
                const auto result = viewer.replace_prepared_object(demand.retained_scene->scene_generation, scene);
                reset = result.status == render::viewer::ObjectVisualRefreshStatus::failed;
                require_with_context(result.ok(), result.diagnostic);
            } else {
                require_with_context(viewer.install_prepared_object(scene, session.catalog[demand.resource - 1].path), "Standalone scene installation failed");
            }
        }
        demand.retained_scene.reset();
        demand.installed_scene = viewer.scene_generation();
        demand.installed_resource_generation = kernel::resman().generation();
        reset = true;
        if (demand.request) {
            std::vector<uint64_t> retained;
            for (const auto& row : views.rows) {
                if (row.kind == ViewKind::information_records && row.phase == BrowserViewPhase::live) { retained.push_back(row.request); }
            }
            if (!install_browser_views(views, {&demand.request, 1}, now, error, retained)) { require_with_context(false, error); }
        }
        demand.assets = NwnObjectAssets{};
        demand.gallery = {};
        demand.phase = Phase::installed;
    } catch (const std::exception& ex) {
        demand.diagnostic = error_with_context(ex.what());
        try {
            if (!release(session, views, viewer, presentation, now, demand, error)) { reset = true; }
        } catch (const std::exception& cleanup) {
            reset = true;
            error = error_with_context(cleanup.what());
        }
        if (reset && !error.empty()) { demand.diagnostic += "\n" + error; }
        demand.phase = reset ? Phase::reset_required : Phase::failed;
    }
    return demand.phase;
}

bool cancel_browser_object_loading(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    uint64_t now, BrowserObjectLoading& output, std::string& error, bool retain_scene)
{
    ERRARE("[client/object-loading] cancel resource {} root {}", output.resource, output.root_request);
    error.clear();
    try {
        require_with_context(output.phase != Phase::reset_required, "Standalone loading requires connection reset");
        require_with_context(!retain_scene || retainable(session, views, viewer, output)
                || retained_browser_object_scene_current(session, views, viewer, output),
            "Standalone retention requires the exact installed or retained scene");
        if (!release(session, views, viewer, presentation, now, output, error, retain_scene)) { require_with_context(false, error); }
        output = {};
        return true;
    } catch (const std::exception& ex) {
        output.phase = Phase::reset_required;
        output.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
