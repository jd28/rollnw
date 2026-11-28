#include "nwn_tile_assets.hpp"

#include <nw/formats/Tileset.hpp>
#include <nw/server/view_data.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace nw::toolset {
namespace {
using Phase = NwnTileAssetPhase;
static_assert(server::view_batch_limit <= (NwnTileAssets::absent - 1) / server::view_cells_limit);

void require(bool value, const std::string& error)
{
    if (!value) { throw std::runtime_error(std::string{error}); }
}

Resource key(std::string_view name, ResourceType::type type)
{
    require(!name.empty() && name.size() <= Resref::maximum_size, "Invalid tile asset name");
    return Resource{name, type};
}

void resolve_tiles(NwnTileAssets& state, const Tileset& tileset)
{
    require(std::isfinite(tileset.tile_height) && tileset.tile_height > 0,
        "Tileset height must be finite and positive");
    // A bounded dense lookup resolves each selected tile's model name once.
    // It dies with this decoded SET; unselected models never enter the graph.
    constexpr uint32_t unresolved = NwnTileAssets::absent - 1;
    std::vector<uint32_t> bindings(tileset.tiles.size(), unresolved);
    for (auto& area : state.areas) {
        if (area.tileset != state.next_tileset) { continue; }
        area.tile_height = tileset.tile_height;
        area.models.reserve(area.tile_ids.size());
        for (const auto id : area.tile_ids) {
            if (id == kAreaTileVoidId) {
                area.models.push_back(NwnTileAssets::absent);
                continue;
            }
            if (id < 0 || static_cast<size_t>(id) >= tileset.tiles.size()) {
                throw std::runtime_error("Selected tile ID is outside " + state.tilesets[state.next_tileset] + ".set");
            }
            auto& binding = bindings[static_cast<size_t>(id)];
            if (binding == unresolved) {
                const auto& name = tileset.tiles[static_cast<size_t>(id)].model;
                binding = NwnTileAssets::absent;
                if (!name.empty()) {
                    const auto resource = key(name, ResourceType::mdl);
                    const auto [found, inserted] = state.model_lookup.try_emplace(
                        std::string{resource.resref.view()}, static_cast<uint32_t>(state.model_names.size()));
                    binding = found->second;
                    if (inserted) { state.model_names.push_back(found->first); }
                }
            }
            area.models.push_back(binding);
        }
        std::vector<int32_t>{}.swap(area.tile_ids);
    }
}
} // namespace

bool begin_nwn_tile_assets(const BrowserSession& session, const ResourceManager& resources,
    std::span<const NwnTileAssetInput> input, NwnTileAssets& output, std::string& error)
{
    BrowserAssetIndex index;
    if (!index_browser_assets(session, resources, index, error)) { return false; }
    return begin_nwn_tile_assets(session, resources, std::move(index), input, output, error);
}

bool begin_nwn_tile_assets(const BrowserSession& session, const ResourceManager& resources,
    BrowserAssetIndex index, std::span<const NwnTileAssetInput> input,
    NwnTileAssets& output, std::string& error)
{
    error.clear();
    try {
        require(input.size() <= server::view_batch_limit, "Tile view batch exceeds limit");
        NwnTileAssets next;
        require(validate_browser_asset_index(session, resources, index, error), error);
        next.index = std::move(index);
        std::vector<Resource> keys;
        for (const auto& view : input) {
            require(view.tiles.size() <= server::view_cells_limit, "Tile selection exceeds cell limit");
            const auto resource = key(view.tileset, ResourceType::set);
            const auto found = std::ranges::find(next.tilesets, resource.resref.view());
            NwnTileAssets::Area area;
            area.tileset = static_cast<size_t>(found - next.tilesets.begin());
            if (found == next.tilesets.end()) {
                next.tilesets.emplace_back(resource.resref.view());
                keys.push_back(resource);
            }
            area.tile_ids.reserve(view.tiles.size());
            for (const auto& tile : view.tiles) {
                if (tile.id < kAreaTileVoidId) { throw std::runtime_error("Invalid negative tile ID"); }
                area.tile_ids.push_back(tile.id);
            }
            next.areas.push_back(std::move(area));
        }
        std::vector<BrowserAssetLocation> locations(keys.size());
        require(locate_browser_assets(session, resources, next.index, keys, locations, error), error);
        for (size_t i = 0; i < keys.size(); ++i) {
            require(locations[i].available, "Required tileset is unavailable: " + keys[i].filename());
        }
        next.phase = Phase::tilesets;
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

NwnTileAssetPhase resolve_nwn_tile_assets(BrowserSession& session,
    const ResourceManager& resources, NwnTileAssets& state)
{
    if (state.phase != Phase::tilesets) { return state.phase; }
    try {
        std::string error;
        require(validate_browser_asset_index(session, resources, state.index, error), error);
        if (state.next_tileset < state.tilesets.size()) {
            const auto resource = key(state.tilesets[state.next_tileset], ResourceType::set);
            BrowserAssets batch;
            require(queue_browser_assets(session, resources, state.index, std::span{&resource, 1}, batch, error), error);
            ResourceData data;
            if (!read_browser_assets(session, resources, state.index, std::span{&resource, 1}, std::span{&data, 1}, error)) {
                require(error.empty(), error);
                return state.phase;
            }
            Tileset tileset;
            require(decode_tilesets(std::span{&data, 1}, std::span{&tileset, 1}, error), error);
            resolve_tiles(state, tileset);
            ++state.next_tileset;
            return state.phase;
        }
        state.phase = Phase::resolved;
    } catch (const std::exception& ex) {
        state.diagnostic = ex.what();
        state.phase = Phase::failed;
    }
    return state.phase;
}

NwnTileAssetPhase advance_nwn_tile_assets(BrowserSession& session,
    const ResourceManager& resources, NwnTileAssets& state)
{
    if (state.phase == Phase::tilesets && resolve_nwn_tile_assets(session, resources, state) != Phase::resolved) { return state.phase; }
    if (state.phase == Phase::idle || state.phase == Phase::failed) { return state.phase; }
    try {
        std::string error;
        if (state.phase == Phase::resolved) {
            std::vector<std::string_view> roots;
            roots.reserve(state.model_names.size());
            for (const auto& name : state.model_names) {
                roots.push_back(name);
            }
            require(begin_nwn_model_assets(session, resources, std::move(state.index), roots, state.model_assets, error), error);
            state.model_lookup = {};
            state.phase = Phase::models;
            return state.phase;
        }
        const auto phase = advance_nwn_model_assets(session, resources, state.model_assets);
        require(phase != NwnModelAssetPhase::failed, state.model_assets.diagnostic);
        if (phase == NwnModelAssetPhase::ready) { state.phase = Phase::ready; }
    } catch (const std::exception& ex) {
        state.diagnostic = ex.what();
        state.phase = Phase::failed;
    }
    return state.phase;
}

bool publish_nwn_tile_assets(BrowserSession& session, ResourceManager& resources,
    NwnTileAssets& state, std::string& error)
{
    error.clear();
    if (state.phase != Phase::ready) {
        error = "Tile assets are not ready";
        return false;
    }
    return publish_nwn_model_assets(session, resources, state.model_assets, error);
}

} // namespace nw::toolset
