#pragma once

#include "../nav/NavGeometry.hpp"
#include "PhysicsWorld.hpp"

#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace nw::physics {

struct NwnPhysicsHullConfig {
    /// Height in meters to extrude vertical structural walls along structural
    /// perimeter edges (extends 3-4m WOK walls up through pitched building roofs).
    float structural_wall_height = 8.0f;
    /// Minimum horizontal edge length in meters eligible for wall extrusion.
    float min_boundary_edge_length = 0.05f;
    /// Emit both front and back faces on structural walls so single-sided
    /// queries stop cleanly from either side of a building shell.
    bool double_sided_walls = true;
    /// Include authored Obscuring (surfacemat Walk=0, WalkCheck=0, LineOfSight=1)
    /// 3D WOK triangles directly in the camera_structural hull.
    bool include_obscuring_surfaces = true;
    /// Extrude vertical walls along walkable edges with no welded neighbor
    /// (`adj < 0`). Disabled by default because unwelded NWN tile-seam
    /// T-junctions in open streets also have `adj < 0` and would otherwise
    /// create invisible mid-street walls.
    bool extrude_void_boundaries = false;
    /// Disable for tactical views that can pass over the authored walls.
    bool extrude_boundaries = true;
};

struct NwnObstacleHull {
    uint32_t obstacle_state = invalid_physics_index;
    uint32_t layer = PhysicsLayer::placeable;
    glm::vec3 origin{0.0f};
    Vector<glm::vec3> vertices;
    Vector<uint32_t> indices;
    bool initially_active = true;
};

/// Backend-neutral, world-space Z-up collision geometry extracted from NWN
/// tile walkmeshes and placeable/door obstacle snapshots.
struct NwnAreaPhysicsHulls {
    Vector<glm::vec3> terrain_vertices;
    Vector<uint32_t> terrain_indices;

    Vector<glm::vec3> structural_wall_vertices;
    Vector<uint32_t> structural_wall_indices;

    Vector<NwnObstacleHull> obstacles;

    void clear();
};

struct NwnPhysicsHullStats {
    size_t terrain_triangle_count = 0;
    size_t obscuring_triangle_count = 0;
    size_t boundary_edge_count = 0;
    size_t structural_wall_triangle_count = 0;
    size_t obstacle_count = 0;
    size_t obstacle_triangle_count = 0;
    size_t rejected_triangle_count = 0;
    PhysicsStatus status = PhysicsStatus::rejected;
};

/// Builds backend-neutral terrain, extruded structural camera-wall hulls, and
/// toggleable placeable/door obstacle meshes from NWN navigation geometry.
/// When surface_obscuring is non-empty, camera_structural uses authored
/// Obscuring surfaces + optional extruded perimeter walls
/// (excluding Nonwalk curbs, DeepWater fountains, and Transparent fences).
/// When surface_obscuring is empty, falls back to walkable/non-walkable edges.
/// Rejects invalid geometry or non-positive config without partial output.
NwnPhysicsHullStats build_nwn_area_physics_hulls(
    const nav::NavGeometry& tile_geometry,
    std::span<const uint8_t> surface_walkable,
    const nav::NavObjectObstacleSnapshot* obstacles,
    const NwnPhysicsHullConfig& config,
    NwnAreaPhysicsHulls& output,
    std::span<const uint8_t> surface_obscuring = {},
    std::span<const float> tile_max_z = {});

struct NwnAreaPhysicsHandles {
    PhysicsShapeId terrain_shape{};
    PhysicsBodyId terrain_body{};

    PhysicsShapeId structural_wall_shape{};
    PhysicsBodyId structural_wall_body{};

    Vector<PhysicsShapeId> obstacle_shapes;
    Vector<PhysicsBodyId> obstacle_bodies;
    Vector<uint32_t> obstacle_states;

    void clear();
};

/// Populates a PhysicsWorldState from extracted NWN area hulls using only the
/// backend-neutral nw::physics batch API.
PhysicsStatus populate_nwn_area_physics_world(
    PhysicsWorldState& world,
    const NwnAreaPhysicsHulls& hulls,
    NwnAreaPhysicsHandles& handles);

} // namespace nw::physics
