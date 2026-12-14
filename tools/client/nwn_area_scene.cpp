#include "nwn_area_scene.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <stdexcept>

namespace nw::toolset {
namespace {
void require(bool value, const std::string& error)
{
    require_with_context(value, error);
}
void validate_area_asset_publication(const BrowserSession& session, const NwnAreaAssets& assets, std::string& error)
{
    require(assets.tiles.phase == NwnTileAssetPhase::ready
            && assets.tiles.model_assets.phase == NwnModelAssetPhase::ready,
        "Area assets are not ready");
    const auto& graph = assets.tiles.model_assets;
    const auto& registry = kernel::resman();
    require(validate_browser_asset_index(session, registry, graph.index, error), error);
    // Readiness alone does not make module files visible to synchronous
    // loaders. Check only this job's SET/model dependency keys in batches.
    std::vector<Resource> keys;
    for (const auto& name : assets.tiles.tilesets) {
        keys.emplace_back(name, ResourceType::set);
    }
    for (const auto& asset : graph.assets) {
        keys.emplace_back(asset.name, asset.type);
    }
    for (size_t begin = 0; begin < keys.size(); begin += browser_asset_batch_limit) {
        const auto count = std::min(browser_asset_batch_limit, keys.size() - begin);
        std::vector<BrowserAssetLocation> locations(count);
        require(locate_browser_assets(session, registry, graph.index,
                    std::span{keys}.subspan(begin, count), locations, error),
            error);
        for (const auto& location : locations) {
            require(location.available && (!location.catalog || session.published[location.catalog - 1]),
                "Area resource has not been published");
        }
    }
}

template <typename Rows>
void convert_area_objects(const Rows& view, server::ViewContext context, ObjectHandle area, const NwnAreaAssets::Area& bound,
    std::vector<render::viewer::PreparedAreaObject>& converted)
{
    require(context == bound.context && area == bound.area,
        "Object snapshot does not match acquisition");
    const auto object_index = [&](uint32_t source) {
        const auto found = std::lower_bound(bound.objects.begin(), bound.objects.end(), source);
        return found != bound.objects.end() && *found == source
            ? static_cast<size_t>(found - bound.objects.begin())
            : bound.objects.size();
    };
    require(bound.creatures.size() == bound.creature_objects.size()
            && bound.helpers.size() == bound.helper_objects.size() && bound.helpers.size() == bound.helper_available.size(),
        "Invalid area recipe columns");
    std::vector<uint8_t> selected(view.models.size());
    for (const auto* rows : {&bound.models, &bound.unavailable_models}) {
        for (const auto row : *rows) {
            require(row < selected.size() && !selected[row], "Invalid selected model index");
            selected[row] = 1;
        }
    }
    converted.resize(bound.objects.size());
    for (size_t row = 0; row < bound.objects.size(); ++row) {
        require(bound.objects[row] < view.objects.size() && (row == 0 || bound.objects[row - 1] < bound.objects[row]), "Invalid acquired object indices");
        const auto& object = view.objects[bound.objects[row]];
        auto& out = converted[row];
        out.spatial = {object.position, object.orientation, object.scale};
        out.ground_rotation = object.ground_rotation;
        auto& visual = out.visual;
        visual.owner = object.object;
        visual.appearance = object.appearance;
        visual.body_variant = object.body_variant;
        visual.base_plt_colors = object.base_plt_colors;
        visual.base_plt_color_mask = object.base_plt_color_mask;
        visual.hold_animation = Resref{object.hold_animation};
        for (uint32_t j = object.models.first; j < object.models.first + object.models.count; ++j) {
            if (!selected[j]) { continue; }
            const auto& model = view.models[j];
            visual.models.push_back({.model = Resref{model.model}, .plt_texture = Resref{model.plt_texture}, .attach_to = Resref{model.attach_to}, .attach_from = Resref{model.attach_from}, .kind = model.kind, .slot = model.slot, .part = model.part, .source_part = model.source_part, .model_part = model.model_part, .flags = model.flags, .plt_colors = model.plt_colors, .plt_color_mask = model.plt_color_mask});
        }
        const auto lights = std::span{view.lights}.subspan(object.lights.first, object.lights.count);
        visual.lights.assign(lights.begin(), lights.end());
        out.has_overlay = object.object.type == ObjectType::sound || object.object.type == ObjectType::store
            || object.object.type == ObjectType::waypoint;
    }
    for (uint32_t row = 0; row < bound.creature_objects.size(); ++row) {
        const auto index = object_index(bound.creature_objects[row]);
        require(index < converted.size() && converted[index].creature == UINT32_MAX
                && converted[index].visual.owner.type == ObjectType::creature,
            "Invalid creature object index");
        converted[index].creature = row;
    }
    for (uint32_t row = 0; row < bound.helper_objects.size(); ++row) {
        const auto index = object_index(bound.helper_objects[row]);
        require(index < converted.size() && converted[index].helper == UINT32_MAX
                && bound.helper_available[row] <= 1,
            "Invalid helper object index");
        converted[index].helper = row;
        converted[index].helper_available = bound.helper_available[row];
    }
    for (const auto& overlay : view.toolset.objects) {
        const auto index = object_index(overlay.object);
        if (index == converted.size()) { continue; }
        auto& out = converted[index];
        out.has_overlay = true;
        out.visual_error = overlay.visual_error;
        out.overlay.points = std::span{view.toolset.points}.subspan(overlay.points.first, overlay.points.count);
        out.overlay.spawns = std::span{view.toolset.spawns}.subspan(overlay.spawns.first, overlay.spawns.count);
        out.overlay.highlight_height = overlay.highlight_height;
        if (overlay.sound != UINT32_MAX) { out.overlay.sound = std::span{view.toolset.sounds}.subspan(overlay.sound, 1); }
    }
}
}

bool build_nwn_area_scenes(const BrowserSession& session, const NwnAreaAssets& assets,
    std::span<const server::AreaViewSnapshot> input,
    render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error)
{
    error.clear();
    try {
        namespace viewer = render::viewer;
        require(input.size() == output.size() && input.size() == assets.areas.size()
                && input.size() == assets.tiles.areas.size(),
            "Prepared area batch capacity mismatch");
        require(server::validate_area_views(input, error), error);
        validate_area_asset_publication(session, assets, error);
        const auto& graph = assets.tiles.model_assets;
        std::vector<std::vector<viewer::PreparedAreaObject>> objects(input.size());
        std::vector<viewer::PreparedAreaVisual> prepared;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& snapshot = input[i];
            const auto& view = snapshot.view;
            const auto& bound = assets.areas[i];
            const auto& tiles = assets.tiles.areas[i];
            require(snapshot.context == bound.context && view.area == bound.area
                    && snapshot.context.world == graph.index.scope.world,
                "Area snapshot does not match acquisition");
            require(tiles.models.size() == view.tiles.size() && tiles.tileset < assets.tiles.tilesets.size()
                    && Resource{view.tileset, ResourceType::set}.resref.view() == assets.tiles.tilesets[tiles.tileset],
                "Area tile bindings do not match snapshot");
            auto& converted = objects[i];
            require(bound.objects.size() == view.objects.size(), "Full area acquisition has a partial object selection");
            convert_area_objects(view, snapshot.context, view.area, bound, converted);
            prepared.push_back({view.width, view.height, view.flags, view.weather, tiles.tile_height,
                view.tiles, assets.tiles.model_names, tiles.models, converted, bound.creatures, bound.helpers, view.weather_track});
        }
        // Toolset objects receive live spatial edits. Keep their models out of
        // static batches, just as the local editor viewport does; tiles retain
        // their independent static classification.
        return viewer::build_area_visual_scenes(resources, prepared, output, error,
            {.visual_render_mode = assets.mode, .area_object_editing = assets.mode == ObjectVisualRenderMode::toolset});
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool build_nwn_area_object_scenes(const BrowserSession& session, const NwnAreaAssets& assets,
    const server::AreaViewSnapshot& input, render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error)
{
    ERRARE("[client/area-assets] build detached area {} output {}", input.view.area.to_ull(), output.size());
    error.clear();
    try {
        require_with_context(assets.areas.size() == 1 && assets.tiles.areas.empty()
                && !output.empty() && output.size() <= 16 && assets.areas[0].objects.size() == output.size(),
            "Detached area object bindings or output size differ");
        require_with_context(server::validate_area_views({&input, 1}, error), error);
        validate_area_asset_publication(session, assets, error);
        require_with_context(input.context.world == assets.tiles.model_assets.index.scope.world,
            "Detached object snapshot belongs to another server");
        const auto& bound = assets.areas[0];
        std::vector<render::viewer::PreparedAreaObject> objects;
        convert_area_objects(input.view, input.context, input.view.area, bound, objects);
        return render::viewer::build_placed_object_visual_scenes(resources, objects, bound.creatures,
            bound.helpers, output, error, {.visual_render_mode = assets.mode, .area_object_editing = true});
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

namespace {
bool build_selected_visual_scenes(const BrowserSession& session, const NwnAreaAssets& assets,
    server::ViewContext context, ObjectHandle scope, const server::ViewObjectRows& rows,
    render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error)
{
    ERRARE("[client/area-assets] build detached area {} output {}", scope.to_ull(), output.size());
    error.clear();
    try {
        require_with_context(assets.areas.size() == 1 && assets.tiles.areas.empty()
                && !output.empty() && output.size() <= 16 && assets.areas[0].objects.size() == output.size(),
            "Detached area object bindings or output size differ");
        validate_area_asset_publication(session, assets, error);
        require_with_context(context.world == assets.tiles.model_assets.index.scope.world,
            "Detached object snapshot belongs to another server");
        const auto& bound = assets.areas[0];
        std::vector<render::viewer::PreparedAreaObject> objects;
        convert_area_objects(rows, context, scope, bound, objects);
        return render::viewer::build_placed_object_visual_scenes(resources, objects, bound.creatures,
            bound.helpers, output, error, {.visual_render_mode = assets.mode, .area_object_editing = true});
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace

bool build_nwn_area_member_scenes(const BrowserSession& session, const NwnAreaAssets& assets,
    const server::AreaMembershipDelta& input, render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error)
{
    if (!server::validate_area_membership_deltas({&input, 1}, error)) { return false; }
    return build_selected_visual_scenes(session, assets, input.context, input.area, input.inserted, resources, output, error);
}

bool build_nwn_visual_scenes(const BrowserSession& session, const NwnAreaAssets& assets,
    const server::ObjectVisualSnapshot& input, render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error)
{
    if (!server::validate_object_visuals({&input, 1}, error)) { return false; }
    return build_selected_visual_scenes(session, assets, input.context, input.scope, input.view, resources, output, error);
}

} // namespace nw::toolset
