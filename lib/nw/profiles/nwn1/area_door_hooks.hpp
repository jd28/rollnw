#pragma once

#include "../../objects/ObjectHandle.hpp"

#include <glm/vec3.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nw {
struct Area;
struct AreaTile;
struct Tileset;
struct ObjectSpatialState;
}

namespace nwn1 {

inline constexpr int32_t k_area_door_any_hook_type = -1;

struct AreaDoorHook {
    glm::vec3 position{0.0f};
    glm::vec3 orientation{1.0f, 0.0f, 0.0f};
    nw::ObjectHandle occupant{};
    int32_t type = -1;
    uint32_t tile_index = 0;
    uint32_t slot_index = 0;
};

// One active nw::Area owns a cold snapshot. tile_offsets has tile_count + 1 rows;
// hooks for tile i occupy [tile_offsets[i], tile_offsets[i + 1]).
struct AreaDoorHookSnapshot {
    nw::ObjectHandle area{};
    std::vector<uint32_t> tile_offsets;
    std::vector<AreaDoorHook> hooks;
    int32_t width = 0;
    int32_t height = 0;
};

// Borrowed only for one synchronous build; no native lookup or ownership.
struct AreaDoorPosition {
    nw::ObjectHandle object{};
    glm::vec3 position{0.0f};
};
struct AreaDoorHookSource {
    nw::ObjectHandle area{};
    int32_t width = 0, height = 0;
    std::span<const nw::AreaTile> tiles;
    const nw::Tileset* tileset = nullptr;
    std::span<const AreaDoorPosition> doors;
};
[[nodiscard]] bool build_area_door_hooks(const AreaDoorHookSource& source,
    AreaDoorHookSnapshot& output, std::string& diagnostic);

// Replaces output from native nw::Area tiles plus parsed SET door-slot rows. Invalid
// tiles and slots are dropped; invalid nw::Area shape rejects the complete snapshot.
[[nodiscard]] bool build_area_door_hooks(
    const nw::Area& area, AreaDoorHookSnapshot& output, std::string& diagnostic);

// Builds the same snapshot against a complete candidate tile array without
// mutating the nw::Area. This is used to reject structural edits that would make
// their own inverse unsafe. Removed doors are omitted from occupancy when
// preflighting a combined erase, so another door at the same hook still blocks.
[[nodiscard]] bool build_area_door_hooks(
    const nw::Area& area,
    std::span<const nw::AreaTile> tiles,
    AreaDoorHookSnapshot& output,
    std::string& diagnostic,
    std::span<const nw::ObjectHandle> removed_doors = {});

// Returns the one tile whose current hooks contain door. Repeated slots on the
// same tile are accepted; no match or matches on different tiles return empty.
[[nodiscard]] std::optional<uint32_t> area_door_hook_tile(
    const AreaDoorHookSnapshot& snapshot, nw::ObjectHandle door) noexcept;

// Searches the pointer tile and its eight neighbors. Nonnegative types must match
// exactly; k_area_door_any_hook_type accepts any hook. Occupied hooks are rejected
// unless occupied by exclude. Ties resolve by flat hook order so identical input
// always produces the same result.
[[nodiscard]] std::optional<AreaDoorHook> nearest_area_door_hook(
    const AreaDoorHookSnapshot& snapshot,
    glm::vec3 position,
    int32_t type,
    nw::ObjectHandle exclude = nw::ObjectHandle{});

// Projects the profile-owned Door state into the SET hook type. Generic Door
// models return k_area_door_any_hook_type; invalid profile data returns no type.
// C++ never reads DoorState fields.
[[nodiscard]] std::optional<int32_t> area_door_hook_type(nw::ObjectHandle door);

// <=4 received nonnegative visual appearances, aligned caller-owned outputs.
// Uses the same profile script policy as native Door lookup. Failure preserves
// all outputs; no native object lookup, allocation or mutation is required.
[[nodiscard]] bool resolve_area_door_hook_types(std::span<const int32_t> appearances,
    std::span<int32_t> output, std::string& diagnostic);

// Validates a borrowed batch against current profile hooks, claiming hooks only
// in a temporary snapshot. Non-door rows are ignored. Self-exclusion permits a
// live door to retain its own hook; restoration callers must leave it false.
// Optional complete candidate tiles replace current geometry for this check.
// Invalid/nonfinite transforms or unavailable/occupied hooks reject; no writes.
[[nodiscard]] bool validate_area_door_hook_transforms(nw::ObjectHandle area,
    std::span<const nw::ObjectSpatialState> transforms, bool exclude_live_owners,
    std::string& diagnostic, std::span<const nw::AreaTile> candidate_tiles = {});

} // namespace nwn1
