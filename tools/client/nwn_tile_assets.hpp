#pragma once

#include "nwn_model_assets.hpp"

namespace nw {
struct AreaTile;
}

namespace nw::toolset {

struct NwnTileAssetInput {
    std::string_view tileset;
    std::span<const AreaTile> tiles;
};

enum class NwnTileAssetPhase { idle,
    tilesets,
    resolved,
    models,
    ready,
    failed };

// Owner-thread job for a batch of projected areas. Owns names and selected IDs;
// no service/container/tileset borrows survive a call. Bindings are usable only
// when ready; cells index model_names, with absent for void/empty-model cells.
// Placement and lighting remain in the caller's decoded area data.
struct NwnTileAssets {
    static constexpr uint32_t absent = UINT32_MAX;
    struct Area {
        size_t tileset = 0;
        std::vector<int32_t> tile_ids; // Released once this SET is resolved.
        std::vector<uint32_t> models;
        float tile_height = 0.0f;
    };
    NwnTileAssetPhase phase = NwnTileAssetPhase::idle;
    std::string diagnostic;
    BrowserAssetIndex index; // Moved into model_assets after SET resolution.
    std::vector<std::string> tilesets, model_names;
    std::vector<Area> areas;
    absl::flat_hash_map<std::string, uint32_t> model_lookup;
    size_t next_tileset = 0;
    NwnModelAssets model_assets;
};

// <=view_batch_limit inputs, each <=view_cells_limit cells. Names must be valid
// SET resrefs; tile IDs are >=-1. Copies inputs without admitting requests;
// invalid/missing inputs preserve output. Empty batches/selections are valid.
bool begin_nwn_tile_assets(const BrowserSession& session, const ResourceManager& resources,
    std::span<const NwnTileAssetInput> input, NwnTileAssets& output, std::string& error);

bool begin_nwn_tile_assets(const BrowserSession& session, const ResourceManager& resources,
    BrowserAssetIndex index, std::span<const NwnTileAssetInput> input,
    NwnTileAssets& output, std::string& error);

// Resolve SETs only, ending in resolved. Leaves index and model names available
// for composition into a shared graph; at most one SET decoded per call.
NwnTileAssetPhase resolve_nwn_tile_assets(BrowserSession& session,
    const ResourceManager& resources, NwnTileAssets& state);

// Decodes at most one unique SET per call, resolving selected IDs only, then
// advances the existing model graph on subsequent calls. Installed winners use
// local resources. Bad IDs/heights, malformed bytes, stale scope or IO errors
// fail with a diagnostic. No registry publication, native objects or GPU work.
NwnTileAssetPhase advance_nwn_tile_assets(BrowserSession& session,
    const ResourceManager& resources, NwnTileAssets& state);

// Explicit consumer-safe publication after acquisition. Scene installation and
// applied acknowledgment remain the caller's responsibility.
bool publish_nwn_tile_assets(BrowserSession& session, ResourceManager& resources,
    NwnTileAssets& state, std::string& error);

} // namespace nw::toolset
