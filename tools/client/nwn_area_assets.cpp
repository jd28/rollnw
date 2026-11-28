#include "nwn_area_assets.hpp"

#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <absl/container/flat_hash_set.h>

#include <algorithm>
#include <numeric>
#include <stdexcept>

namespace nw::toolset {
namespace {
using Phase = NwnTileAssetPhase;
void require(bool value, const std::string& error)
{
    require_with_context(value, error);
}

struct Preparation {
    const BrowserSession& session;
    const ResourceManager& resources;
    BrowserAssetIndex& index;
    NwnAreaAssets& output;
    absl::flat_hash_map<std::string, size_t> roots;

    void root(std::string_view name, bool render)
    {
        const Resource key{name, ResourceType::mdl};
        const auto [found, inserted] = roots.try_emplace(std::string{key.resref.view()}, output.roots.size());
        if (inserted) {
            output.roots.push_back({found->first, render});
        } else {
            output.roots[found->second].render |= render;
        }
    }

    template <typename Rows>
    void area(const Rows& view, ObjectVisualRenderMode mode, NwnAreaAssets::Area& out)
    {
        std::string error;
        std::vector<CreatureModelSelection> creatures;
        std::vector<uint32_t> creature_indices(view.objects.size(), UINT32_MAX);
        for (const auto i : out.objects) {
            const auto& object = view.objects[i];
            if (object.object.type != ObjectType::creature) { continue; }
            creature_indices[i] = static_cast<uint32_t>(creatures.size());
            out.creature_objects.push_back(i);
            creatures.push_back({object.appearance, object.body_variant});
        }
        require(resolve_nwn_creature_models(session, resources, index, creatures, out.creatures, error), error);
        for (const auto& binding : out.creatures) {
            root(binding.model, true);
        }

        std::vector<SceneModelSelection> selections;

        for (const auto i : out.objects) {
            const auto& object = view.objects[i];
            const auto* creature = creature_indices[i] == UINT32_MAX ? nullptr : &out.creatures[creature_indices[i]].display;
            for (const auto& model : std::span{view.models}.subspan(object.models.first, object.models.count)) {
                selections.push_back({static_cast<int32_t>(object.object.type), model.kind, model.slot, model.part,
                    creature && creature->humanoid, !creature || creature->hand_item_visible});
            }
        }
        std::vector<int32_t> uses(selections.size());
        for (size_t begin = 0; begin < selections.size(); begin += 4096) {
            const auto count = std::min(size_t{4096}, selections.size() - begin);
            require(kernel::runtime().profile_model_uses(std::span{selections}.subspan(begin, count),
                        std::span{uses}.subspan(begin, count), error),
                error);
        }
        std::vector<uint32_t> selected;
        size_t selection = 0;
        for (const auto object_index : out.objects) {
            const auto& object = view.objects[object_index];
            bool first = false;
            for (uint32_t i = object.models.first; i < object.models.first + object.models.count; ++i) {
                const auto use = uses[selection++];
                if (!use) { continue; }
                const auto& model = view.models[i];
                // Existing ground-item assembly uses game visibility in both modes.
                const auto visibility = object.object.type == ObjectType::item ? ObjectVisualRenderMode::game : mode;
                ObjectVisualModel flags;
                flags.flags = model.flags;
                if (!object_visual_model_visible_in_mode(flags, visibility)) { continue; }
                if (use >= 2) {
                    if (first || (use == 2 && model.model.empty())) { continue; }
                    first = true;
                }
                if (!model.model.empty()) { selected.push_back(i); }
            }
        }
        // Optional rows keep the renderer's missing-model fallback. Resolve keys
        // in transport-sized batches; installed winners need no download.
        for (size_t begin = 0; begin < selected.size(); begin += browser_asset_batch_limit) {
            const auto count = std::min(browser_asset_batch_limit, selected.size() - begin);
            std::vector<Resource> keys;
            for (size_t i = 0; i < count; ++i) {
                keys.emplace_back(view.models[selected[begin + i]].model, ResourceType::mdl);
            }
            std::vector<BrowserAssetLocation> locations(count);
            require(locate_browser_assets(session, resources, index, keys, locations, error), error);
            for (size_t i = 0; i < count; ++i) {
                const auto row = selected[begin + i];
                if (locations[i].available) {
                    out.models.push_back(row);
                    root(view.models[row].model, true);
                } else {
                    out.unavailable_models.push_back(row);
                }
            }
        }
        if (mode != ObjectVisualRenderMode::toolset) { return; }
        std::vector<ToolsetModelSelection> helpers;
        size_t overlay = 0;
        for (const auto i : out.objects) {
            const auto type = view.objects[i].object.type;
            while (overlay < view.toolset.objects.size() && view.toolset.objects[overlay].object < i) {
                ++overlay;
            }
            const auto* extra = overlay < view.toolset.objects.size() && view.toolset.objects[overlay].object == i
                ? &view.toolset.objects[overlay++]
                : nullptr;
            ToolsetModelSelection helper{static_cast<int32_t>(type)};
            if (type == ObjectType::sound && extra) {
                const auto& sound = view.toolset.sounds[extra->sound];
                helper.positional = sound.positional;
                helper.random_position = sound.random_position;
            } else if (type != ObjectType::store && !(type == ObjectType::encounter && extra && extra->spawns.count)) {
                continue;
            }
            out.helper_objects.push_back(i);
            helpers.push_back(helper);
        }
        out.helpers.resize(helpers.size());
        out.helper_available.resize(helpers.size());
        require(kernel::runtime().profile_toolset_models(helpers, out.helpers, error), error);
        for (size_t begin = 0; begin < out.helpers.size(); begin += browser_asset_batch_limit) {
            const auto end = std::min(begin + browser_asset_batch_limit, out.helpers.size());
            std::vector<Resource> keys;
            std::vector<size_t> rows;
            for (size_t i = begin; i < end; ++i) {
                if (!out.helpers[i].model.empty()) {
                    rows.push_back(i);
                    keys.emplace_back(out.helpers[i].model, ResourceType::mdl);
                }
            }
            std::vector<BrowserAssetLocation> locations(keys.size());
            require(locate_browser_assets(session, resources, index, keys, locations, error), error);
            for (size_t i = 0; i < rows.size(); ++i) {
                const auto row = rows[i];
                out.helper_available[row] = locations[i].available;
                if (locations[i].available) { root(out.helpers[row].model, out.helpers[row].render); }
            }
        }
    }
};
} // namespace

bool begin_nwn_area_assets(const BrowserSession& session, const ResourceManager& resources,
    std::span<const server::AreaViewSnapshot> input, ObjectVisualRenderMode mode,
    NwnAreaAssets& output, std::string& error)
{
    error.clear();
    try {
        require(mode == ObjectVisualRenderMode::game || mode == ObjectVisualRenderMode::toolset, "Invalid area render mode");
        require(server::validate_area_views(input, error), error);
        BrowserAssetIndex index;
        require(index_browser_assets(session, resources, index, error), error);
        absl::flat_hash_set<uint64_t> areas, objects, subscriptions;
        for (const auto& snapshot : input) {
            require(snapshot.context.world == index.scope.world, "Area snapshot belongs to another server");
            require(areas.insert(snapshot.view.area.to_ull()).second && subscriptions.insert(snapshot.context.subscription).second,
                "Duplicate area or subscription in asset batch");
            for (const auto& object : snapshot.view.objects) {
                require(objects.insert(object.object.to_ull()).second, "Repeated object across area snapshots");
            }
        }
        NwnAreaAssets next;
        next.mode = mode;
        next.areas.resize(input.size());
        Preparation preparation{session, resources, index, next, {}};
        std::vector<NwnTileAssetInput> tiles;
        for (size_t i = 0; i < input.size(); ++i) {
            auto& area = next.areas[i];
            area.context = input[i].context;
            area.area = input[i].view.area;
            area.objects.resize(input[i].view.objects.size());
            std::iota(area.objects.begin(), area.objects.end(), 0u);
            preparation.area(input[i].view, mode, area);
            tiles.push_back({input[i].view.tileset, input[i].view.tiles});
        }
        require(begin_nwn_tile_assets(session, resources, std::move(index), tiles, next.tiles, error), error);
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool begin_nwn_area_object_assets(const BrowserSession& session, const ResourceManager& resources,
    const server::AreaViewSnapshot& input, std::span<const uint32_t> objects,
    ObjectVisualRenderMode mode, NwnAreaAssets& output, std::string& error)
{
    ERRARE("[client/area-assets] select area {} sequence {} owners {}", input.view.area.to_ull(), input.context.sequence, objects.size());
    error.clear();
    try {
        require_with_context(mode == ObjectVisualRenderMode::game || mode == ObjectVisualRenderMode::toolset, "Invalid object render mode");
        require_with_context(!objects.empty() && objects.size() <= 16, "Object acquisition requires 1..16 indices");
        require_with_context(server::validate_area_views({&input, 1}, error), error);
        for (size_t i = 0; i < objects.size(); ++i) {
            require_with_context(objects[i] < input.view.objects.size() && (i == 0 || objects[i - 1] < objects[i]),
                "Object acquisition indices must be sorted, unique and in range");
        }
        BrowserAssetIndex index;
        require_with_context(index_browser_assets(session, resources, index, error), error);
        require_with_context(input.context.world == index.scope.world, "Object snapshot belongs to another server");
        NwnAreaAssets next;
        next.mode = mode;
        next.areas.resize(1);
        auto& area = next.areas[0];
        area.context = input.context;
        area.area = input.view.area;
        area.objects.assign(objects.begin(), objects.end());
        Preparation preparation{session, resources, index, next, {}};
        preparation.area(input.view, mode, area);
        require_with_context(begin_nwn_tile_assets(session, resources, std::move(index), {}, next.tiles, error), error);
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

namespace {
bool begin_selected_visual_assets(const BrowserSession& session, const ResourceManager& resources,
    server::ViewContext context, ObjectHandle scope, const server::ViewObjectRows& rows,
    std::span<const uint32_t> objects, ObjectVisualRenderMode mode, NwnAreaAssets& output, std::string& error)
{
    ERRARE("[client/area-assets] select area {} sequence {} owners {}", scope.to_ull(), context.sequence, objects.size());
    error.clear();
    try {
        require_with_context(mode == ObjectVisualRenderMode::game || mode == ObjectVisualRenderMode::toolset, "Invalid object render mode");
        require_with_context(!objects.empty() && objects.size() <= 16, "Object acquisition requires 1..16 indices");
        for (size_t i = 0; i < objects.size(); ++i) {
            require_with_context(objects[i] < rows.objects.size() && (i == 0 || objects[i - 1] < objects[i]),
                "Object acquisition indices must be sorted, unique and in range");
        }
        BrowserAssetIndex index;
        require_with_context(index_browser_assets(session, resources, index, error), error);
        require_with_context(context.world == index.scope.world, "Object snapshot belongs to another server");
        NwnAreaAssets next;
        next.mode = mode;
        next.areas.resize(1);
        auto& area = next.areas[0];
        area.context = context;
        area.area = scope;
        area.objects.assign(objects.begin(), objects.end());
        Preparation preparation{session, resources, index, next, {}};
        preparation.area(rows, mode, area);
        require_with_context(begin_nwn_tile_assets(session, resources, std::move(index), {}, next.tiles, error), error);
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace

bool begin_nwn_area_member_assets(const BrowserSession& session, const ResourceManager& resources,
    const server::AreaMembershipDelta& input, std::span<const uint32_t> objects,
    ObjectVisualRenderMode mode, NwnAreaAssets& output, std::string& error)
{
    if (!server::validate_area_membership_deltas({&input, 1}, error)) { return false; }
    return begin_selected_visual_assets(session, resources, input.context, input.area, input.inserted, objects, mode, output, error);
}

bool begin_nwn_visual_assets(const BrowserSession& session, const ResourceManager& resources,
    const server::ObjectVisualSnapshot& input, std::span<const uint32_t> objects,
    ObjectVisualRenderMode mode, NwnAreaAssets& output, std::string& error)
{
    if (!server::validate_object_visuals({&input, 1}, error)) { return false; }
    return begin_selected_visual_assets(session, resources, input.context, input.scope, input.view, objects, mode, output, error);
}

NwnTileAssetPhase advance_nwn_area_assets(BrowserSession& session,
    const ResourceManager& resources, NwnAreaAssets& state)
{
    if (state.tiles.phase == Phase::tilesets) { return resolve_nwn_tile_assets(session, resources, state.tiles); }
    if (state.tiles.phase != Phase::resolved) { return advance_nwn_tile_assets(session, resources, state.tiles); }
    try {
        std::vector<NwnModelRoot> roots;
        roots.reserve(state.roots.size() + state.tiles.model_names.size());
        for (const auto& root : state.roots) {
            roots.push_back({root.name, root.render});
        }
        for (const auto& name : state.tiles.model_names) {
            roots.push_back({name});
        }
        std::string error;
        require(begin_nwn_model_assets(session, resources, std::move(state.tiles.index), roots, state.tiles.model_assets, error), error);
        state.tiles.model_lookup = {};
        std::vector<NwnAreaAssets::Root>{}.swap(state.roots);
        state.tiles.phase = Phase::models;
    } catch (const std::exception& ex) {
        state.tiles.diagnostic = ex.what();
        state.tiles.phase = Phase::failed;
    }
    return state.tiles.phase;
}

bool publish_nwn_area_assets(BrowserSession& session, ResourceManager& resources,
    NwnAreaAssets& state, std::string& error)
{
    return publish_nwn_tile_assets(session, resources, state.tiles, error);
}

bool begin_nwn_area_tile_assets(const BrowserSession& session, const ResourceManager& resources,
    const server::AreaViewSnapshot& installed, const server::AreaTileDelta& delta,
    NwnTileAssets& output, std::string& error)
{
    try {
        if (session.dependencies.world != delta.context.world) {
            error = error_with_context("Tile asset update belongs to another world");
            return false;
        }
        if (!server::validate_area_tile_deltas({&delta, 1}, {&installed, 1}, error)) { return false; }
        std::vector<AreaTile> tiles;
        tiles.reserve(delta.tiles.size());
        for (const auto& row : delta.tiles) {
            tiles.push_back(row.tile);
        }
        const NwnTileAssetInput input{installed.view.tileset, tiles};
        return begin_nwn_tile_assets(session, resources, {&input, 1}, output, error);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
