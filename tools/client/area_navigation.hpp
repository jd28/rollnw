#pragma once

#include <nw/nav/NavGeometry.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/rules/attributes.hpp>

#include <span>
#include <string>

namespace nw {
struct Area;
}

namespace nw::toolset {

// One assembled area is the singleton source for many navigation queries.
// Source storage must not move/change while a NavWorld borrows its geometry.
struct AreaNavigationSource {
    nav::NavAreaBuildSource geometry;
    Vector<uint8_t> obstacle_active;
    Vector<nav::NavDoorObstacleRow> doors;
    nav::NavAreaGeometryStats tiles;
    nav::NavObjectGeometryStats obstacles;
};

bool build_area_navigation_source(
    const Area& area, AreaNavigationSource& output, std::string& diagnostic);

// Matches play-preview clearance from the selected profile. Unknown or
// non-finite radii reject; scale is applied conservatively in the XY plane.
float creature_navigation_clearance(ObjectHandle creature, glm::vec3 scale);

struct AreaPlacementCandidate {
    uint32_t input_index = 0;
    uint16_t surface = 0;
};

// One snapshot per active editor gesture or command thread.
// Non-movable because world borrows source.geometry. Input handles are
// non-owning generation checks. Placement and navigation queries use
// contiguous index rows.
struct AreaPlacementNavigation {
    AreaPlacementNavigation() = default;
    AreaPlacementNavigation(const AreaPlacementNavigation&) = delete;
    AreaPlacementNavigation& operator=(const AreaPlacementNavigation&) = delete;

    AreaNavigationSource source;
    Vector<NavigationClearance> clearances;
    Vector<nav::NavWorldState> surfaces;
    Vector<AreaPlacementCandidate> candidates;
    Vector<glm::vec3> region_points;
    Vector<nav::NavDebugTriangle> debug_triangles;
    ObjectHandle area{};
    uint64_t epoch = 0;
    uint64_t revision = 0;
    uint16_t surface = 0;
    bool source_attempted = false;
    bool world_ready = false;
    std::string diagnostic;
};

struct AreaPlacementResult {
    nav::NavStatus status = nav::NavStatus::rejected;
    uint32_t input_index = UINT32_MAX;
    std::string diagnostic;

    [[nodiscard]] bool ok() const noexcept { return status == nav::NavStatus::ok; }
};

// Read-only admission of proposed spatial rows in one live area. Empty batches
// succeed. Rejects invalid/stale/duplicate/wrong-area rows and malformed or
// out-of-bounds transforms before any navigation work. Creature rows must lie
// on their radius-class surface at the requested XYZ. Trigger and Encounter
// footprints must remain valid within Area bounds; Encounter spawn points move
// with the root translation and must remain in bounds. Other authored kinds
// retain free Z and non-walkable positioning. No objects, undo entries, or files
// are written. The cache is invalidated by area identity or the toolset mutation
// epoch.
AreaPlacementResult validate_area_placements(
    AreaPlacementNavigation& navigation,
    ObjectHandle area,
    std::span<const ObjectSpatialState> rows);

// Commands re-read the live input geometry before admitting rows, including redo.
// Reuse the last set of worlds only when the build inputs match exactly.
AreaPlacementResult validate_area_placements(
    ObjectHandle area, std::span<const ObjectSpatialState> rows);

// Explicit cold overlay collection; not performed by command validation.
bool collect_placement_navigation_debug(AreaPlacementNavigation& navigation);

// Projects one batch of finite viewport rays onto the current Area's walkable
// navigation surface. Results remain parallel to inputs. The gesture cache
// owns the navigation source/world; input and output spans are borrowed for
// this call. Invalid areas, mismatched spans, incomplete geometry, build
// failures, and rays without a hit reject explicitly in the returned rows.
nav::NavBatchStats project_area_navigation_rays(
    AreaPlacementNavigation& navigation,
    ObjectHandle area,
    std::span<const nav::NavRayProjectionInput> inputs,
    std::span<nav::NavRayProjectionResult> results,
    std::string& diagnostic);

} // namespace nw::toolset
