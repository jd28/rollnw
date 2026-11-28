#pragma once

#include "nwn_creature_assets.hpp"
#include "nwn_tile_assets.hpp"

#include <nw/server/view_protocol.hpp>

namespace nw::toolset {

// Bindings index the caller's immutable decoded snapshots, never native objects.
// Owns every name/policy needed during acquisition; no input/service borrows.
struct NwnAreaAssets {
    struct Area {
        server::ViewContext context;
        ObjectHandle area;
        std::vector<uint32_t> objects; // Sorted source snapshot indices bound by this job.
        std::vector<uint32_t> models, unavailable_models;
        std::vector<uint32_t> creature_objects, helper_objects;
        std::vector<CreatureModelBinding> creatures;
        std::vector<ToolsetModelDisplay> helpers;
        std::vector<uint8_t> helper_available;
    };
    struct Root {
        std::string name;
        bool render = true;
    };
    ObjectVisualRenderMode mode = ObjectVisualRenderMode::toolset;
    std::vector<Area> areas;
    std::vector<Root> roots; // Non-tile roots; released after graph admission.
    NwnTileAssets tiles;     // One catalog index, phase/diagnostic and model graph.
};

// Same bounds/schema as decoded area snapshots. Worlds must match the session;
// area/subscription/object identities must be unique. Copies selected data only.
// Missing required rigs/SETs or malformed inputs reject atomically, without queue
// admission. Unavailable optional visual rows/helpers retain fallback bindings.
bool begin_nwn_area_assets(const BrowserSession& session, const ResourceManager& resources,
    std::span<const server::AreaViewSnapshot> input, ObjectVisualRenderMode mode,
    NwnAreaAssets& output, std::string& error);
// One area's 1..16 sorted unique object indices. Same acquisition machinery and
// publication contract, with no SET/tile selection or document download.
// Output owns the selection; invalid/stale input preserves the prior job.
bool begin_nwn_area_object_assets(const BrowserSession& session, const ResourceManager& resources,
    const server::AreaViewSnapshot& input, std::span<const uint32_t> objects,
    ObjectVisualRenderMode mode, NwnAreaAssets& output, std::string& error);
// Same 1..16 sorted index selection, indexing the delta's inserted object rows.
// No complete Area snapshot, tile data or authored document is required.
bool begin_nwn_area_member_assets(const BrowserSession& session, const ResourceManager& resources,
    const server::AreaMembershipDelta& input, std::span<const uint32_t> objects,
    ObjectVisualRenderMode mode, NwnAreaAssets& output, std::string& error);

// Selected detached visuals; same acquisition and index contract, no membership.
bool begin_nwn_visual_assets(const BrowserSession& session, const ResourceManager& resources,
    const server::ObjectVisualSnapshot& input, std::span<const uint32_t> objects,
    ObjectVisualRenderMode mode, NwnAreaAssets& output, std::string& error);

// Changed cells only, with exact installed baseline validation. No authored
// document/object graph is acquired. Output retains the existing tile asset job.
bool begin_nwn_area_tile_assets(const BrowserSession& session, const ResourceManager& resources,
    const server::AreaViewSnapshot& installed, const server::AreaTileDelta& delta,
    NwnTileAssets& output, std::string& error);

// One SET resolution or one existing graph step per call, no GPU or publication.
NwnTileAssetPhase advance_nwn_area_assets(BrowserSession& session,
    const ResourceManager& resources, NwnAreaAssets& state);

// Only after whole-graph readiness, at a consumer-safe boundary. Does not install
// scenes, change subscriptions or acknowledge an applied snapshot.
bool publish_nwn_area_assets(BrowserSession& session, ResourceManager& resources,
    NwnAreaAssets& state, std::string& error);

} // namespace nw::toolset
