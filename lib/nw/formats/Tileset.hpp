#pragma once

#include "../config.hpp"

#include <glm/vec3.hpp>

#include <array>
#include <limits>
#include <span>
#include <stdint.h>
#include <string>

namespace nw {

struct ResourceData;

struct TileDoorSlot {
    glm::vec3 position{0.0f};
    float orientation = 0.0f;
    int32_t type = -1;
};

struct Tile {
    String model;
    String image_map_2d;
    // Raw SET routing hint. This is retained at the NWN adapter boundary for
    // corpus audit and possible long-range routing; local navigation does not
    // interpret it.
    String path_node;
    int32_t path_node_orientation = 0;
    Vector<TileDoorSlot> door_slots;
};

struct TilesetNamedType {
    String name;
};

// Cold authoring data parallel to Tileset::tiles. Terrain and crosser values
// index the SET catalogs; -1 means no crosser. Heights are relative to the
// AreaTile height.
struct TilesetTileTopology {
    std::array<int32_t, 4> terrain{-1, -1, -1, -1};
    std::array<int32_t, 4> height{};
    std::array<int32_t, 4> crosser{-1, -1, -1, -1};
    bool valid = false;
};

struct TilesetGroup {
    uint32_t rows = 0;
    uint32_t columns = 0;
    uint32_t tile_offset = 0;
    uint32_t tile_count = 0;
};

struct TilesetPrimaryRule {
    int32_t placed = -1;
    int32_t placed_height = 0;
    int32_t adjacent = -1;
    int32_t adjacent_height = 0;
    int32_t changed = -1;
    int32_t changed_height = 0;

    bool operator==(const TilesetPrimaryRule&) const noexcept = default;
};
static_assert(sizeof(TilesetPrimaryRule) == 24);

/// Abstraction of the SET tileset file.
struct Tileset {
    uint32_t strref = std::numeric_limits<uint32_t>::max();
    String name;
    Vector<Tile> tiles;
    Vector<TilesetNamedType> terrains;
    Vector<TilesetNamedType> crossers;
    Vector<TilesetTileTopology> tile_topologies;
    Vector<TilesetGroup> groups;
    Vector<int32_t> group_tile_ids;
    Vector<uint8_t> grouped_tiles;
    Vector<TilesetPrimaryRule> primary_rules;
    float tile_height = 5.0;
    int32_t default_terrain = -1;
    bool has_height_transition = false;
    bool primary_rules_valid = true;
};

// Parallel batches of complete named SET bytes. Input is consumed during parsing;
// count/type/empty-byte failures precede consumption. Output changes only on total
// success and owns all decoded data. Optional topology/door/group errors retain
// the existing rendering fallback; invalid counts or missing model fields fail.
// No resource lookup or registry publication. Empty batches are valid.
[[nodiscard]] bool decode_tilesets(std::span<ResourceData> input,
    std::span<Tileset> output, std::string& error);

} // namespace nw
