#pragma once

#include "../objects/AreaSpatialIndex.hpp"
#include "../objects/ObjectHandle.hpp"
#include "../resources/assets.hpp"
#include "sim_world.hpp"

#include <glm/vec2.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace nw::server {

enum class SimTriggerCrossingKind : uint8_t {
    enter = 1,
    exit = 2,
};

struct SimTriggerCrossing {
    ObjectHandle trigger{};
    ObjectHandle actor{};
    AreaInstanceId area{};
    uint32_t trigger_index = sim_invalid_slot;
    SimTriggerCrossingKind kind = SimTriggerCrossingKind::enter;
    uint8_t _pad[3] = {0, 0, 0};
};

// Flat world-space trigger polygon row inside AreaTriggerState.
// Vertices are packed contiguously into AreaTriggerState::vertices at
// [vertex_offset, vertex_offset + vertex_count).
struct AreaTriggerPolygon {
    ObjectHandle trigger{};
    Resref on_enter{};
    Resref on_exit{};
    Resref on_heartbeat{};
    uint32_t vertex_offset = 0;
    uint32_t vertex_count = 0;
    float min_x = 0.0f;
    float max_x = 0.0f;
    float min_y = 0.0f;
    float max_y = 0.0f;
    std::vector<ObjectHandle> occupants; // Sorted ascending by ObjectHandle::to_ull()
};

struct AreaTriggerState {
    AreaInstanceId instance_id{};
    ObjectHandle area_handle{};
    std::vector<AreaTriggerPolygon> triggers;
    std::vector<glm::vec2> vertices;
    bool initialized = false;
};

struct AreaTriggerStepStats {
    size_t triggers_tested = 0;
    size_t broadphase_candidates = 0;
    size_t point_tests = 0;
    size_t enters = 0;
    size_t exits = 0;
};

// Deterministic 2D point-in-polygon test (even-odd ray cast with inclusive
// boundary-edge tolerance). Rejects polygons with < 3 vertices or non-finite inputs.
[[nodiscard]] bool point_in_polygon_2d(glm::vec2 point, std::span<const glm::vec2> polygon,
    float boundary_epsilon = 1e-5f) noexcept;

// Builds or refreshes world-space trigger polygons for one registered AreaSimState
// from Area::triggers, ObjectGeometryState::points, ObjectSpatialState, and
// optional TriggerState propset script resrefs. Preserves existing occupant sets
// for unchanged trigger handles so live refreshes do not spuriously re-fire enters.
// Rejects triggers with < 3 vertices or invalid/non-finite transforms.
bool sync_area_triggers(const AreaSimState& area, AreaTriggerState& state);

// Batch trigger evaluation across one area using AreaSpatialIndex's sorted-X
// bucket for 2D AABB broadphase and exact 2D polygon narrowphase.
// Emits enter/exit crossings strictly once per boundary transition, handling
// spawn-inside, boundary edges, teleport, despawn/removal, and re-entry.
bool step_area_triggers(const AreaSimState& area, AreaTriggerState& state,
    const nw::AreaSpatialIndex& spatial_index,
    std::vector<SimTriggerCrossing>& out_crossings,
    AreaTriggerStepStats& out_stats);

} // namespace nw::server
