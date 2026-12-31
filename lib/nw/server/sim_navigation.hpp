#pragma once

#include "../gameplay/actions.hpp"
#include "../gameplay/ground_target.hpp"
#include "../nav/CreatureClearance.hpp"
#include "../nav/NavGeometry.hpp"
#include "../nav/NavTileBuild.hpp"
#include "../nav/NavWorld.hpp"
#include "sim_world.hpp"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <vector>

namespace nw::server {

constexpr uint32_t sim_default_max_paths_per_area_tick = 32;
constexpr float sim_default_walk_rate = 4.0f;
constexpr float sim_default_dm_walk_rate = 11.0f;
constexpr float sim_default_turn_radians_per_second = 3.0f;
constexpr float sim_route_corner_epsilon = 0.05f;

enum AreaLocomotionKind : uint16_t {
    locomotion_idle = 0,
    locomotion_walking_forward = 1,
    locomotion_walking_backward = 2,
    locomotion_strafing_left = 3,
    locomotion_strafing_right = 4,
    locomotion_turning_left = 5,
    locomotion_turning_right = 6,
};

struct AreaNavDoorSpec {
    ObjectHandle door{};
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
    glm::vec3 bounds_min{0.0f};
    glm::vec3 bounds_max{0.0f};
    std::array<glm::vec3, 2> approach_positions{};
    std::array<uint8_t, 2> approach_valid{};
    uint32_t closed_obstacle_state = UINT32_MAX;
    uint32_t open1_obstacle_state = UINT32_MAX;
    uint32_t open2_obstacle_state = UINT32_MAX;
    nav::NavDoorState initial_state = nav::NavDoorState::closed;
};

struct AreaNavDoorState {
    ObjectHandle door{};
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
    glm::vec3 bounds_min{0.0f};
    glm::vec3 bounds_max{0.0f};
    std::array<glm::vec3, 2> approach_positions{};
    std::array<uint8_t, 2> approach_valid{};
    uint32_t closed_obstacle_state = UINT32_MAX;
    uint32_t open1_obstacle_state = UINT32_MAX;
    uint32_t open2_obstacle_state = UINT32_MAX;
    nav::NavDoorState state = nav::NavDoorState::closed;
    uint8_t side = 0;
    bool transitioned_this_tick = false;
};

inline constexpr float door_approach_tolerance = 0.65f;
glm::vec3 door_interaction_position(const AreaNavDoorState& door, glm::vec3 point, float padding, float margin) noexcept;

struct AreaDoorToggleRequest {
    uint32_t door_index = sim_invalid_slot;
    nav::NavDoorState target_state = nav::NavDoorState::closed;
    uint8_t side = 0;
};

struct AreaDirectMoveInput {
    uint32_t actor_index = sim_invalid_slot;
    glm::vec2 move_axis{0.0f}; // actor-local {strafe, forward} or planar world {x, y} when world_relative=true
    float turn_axis = 0.0f;    // clamped to [-1, 1] (ignored when world_relative=true)
    float walk_rate = -1.0f;   // <= 0 uses actor/default walk rate
    bool world_relative = false;
};

struct AreaNavPathQueueEntry {
    ObjectHandle actor{};
    glm::vec3 destination{0.0f};
};

struct AreaNavigationStepStats {
    size_t path_requests_run = 0;
    size_t path_failures = 0;
    size_t deferred_path_count = 0;
    size_t moved_actors = 0;
    size_t blocked_actors = 0;
    size_t doors_opened = 0;
    size_t doors_closed = 0;
    size_t door_close_blocked = 0;
    size_t door_crossings = 0;
    size_t rebuilt_tile_count = 0;
    uint64_t door_rebuild_nanoseconds = 0;
    size_t invalidated_routes = 0;
};

// Cold navigation owner + reusable per-tick flat arenas for one AreaSimState.
// Owns the immutable NavAreaBuildSource and Detour NavWorldState so tile
// rebuilds and route invalidations execute in batches without per-actor heap churn.
struct AreaNavigationState {
    // Heap-pinned cold build source so each world's internal area_source pointer
    // remains valid across AreaNavigationState moves.
    std::unique_ptr<nav::NavAreaBuildSource> source;

    [[nodiscard]] gameplay::GroundMesh ground_mesh() const noexcept
    {
        if (!source) { return {}; }
        return {source->surface_vertices, source->surface_indices, source->surface_ids, source->surface_walkable,
            source->obstacle_vertices, source->obstacle_indices, source->obstacle_surface_ids, source->obstacle_owner, obstacle_active};
    }
    Vector<uint8_t> obstacle_active;
    nav::NavTileBuildConfig config;
    // Parallel rows in profile order, retained even when a class has no actors.
    Vector<NavigationClearance> clearances;
    Vector<nav::NavWorldState> surfaces;
    std::vector<AreaNavDoorState> doors;
    float agent_height = 0.0f;
    float default_walk_rate = sim_default_walk_rate;
    float turn_radians_per_second = sim_default_turn_radians_per_second;
    uint32_t max_paths_per_tick = sim_default_max_paths_per_area_tick;

    // Contiguous retained route storage addressed by AreaRouteState offsets.
    Vector<glm::vec3> retained_corners;
    nav::NavRouteArena retained_route_arena;
    // Per-actor NavPathResult metadata parallel to AreaSimState::actor_handles,
    // needed by nav::invalidate_nav_routes on door tile rebuilds.
    std::vector<nav::NavPathResult> actor_paths;
    std::vector<float> actor_walk_rates;

    // Bounded FIFO decoupling pathfinding bursts from the per-tick path cap.
    std::deque<AreaNavPathQueueEntry> pending_paths;

    // Reusable per-tick scratch buffers (no steady-state allocations).
    Vector<glm::vec3> batch_corners_scratch;
    nav::NavRouteArena batch_route_arena_scratch;
    std::vector<uint32_t> rebuilt_tile_keys_scratch;
    std::vector<uint32_t> blockers_by_x;
    std::vector<glm::vec2> actor_steps;

    bool initialized = false;
};

// Cold area navigation initialization. Moves immutable source & obstacle_active
// into nav and builds every profile surface once. Failure leaves nav unchanged.
// out_stats reports the first surface. radius_class is the unprofiled fallback.
bool initialize_area_navigation(AreaNavigationState& nav,
    nav::NavAreaBuildSource&& source,
    Vector<uint8_t>&& obstacle_active,
    const nav::NavTileBuildConfig& config,
    std::span<const AreaNavDoorSpec> doors,
    float radius_class,
    nav::NavTiledWorldBuildStats* out_stats = nullptr,
    std::string_view* baked = nullptr);

struct AreaLocationRequest {
    ObjectHandle actor{};
    glm::vec3 position{0.0f};
    bool dead = false;
    bool search_area = false; // Auto-position DM jumps may look beyond the local surface.
};

struct AreaSafeLocation {
    glm::vec3 position{0.0f};
    float collision_radius = 0.0f;
    nav::NavStatus status = nav::NavStatus::rejected;
    uint32_t agent = sim_invalid_slot;
    uint16_t surface = 0;
    AreaActorDimensions dimensions;

    bool valid() const noexcept { return status == nav::NavStatus::ok || status == nav::NavStatus::clamped; }
};

// Check the saved scale against this profile before changing a live actor.
// Actual position admission still depends on the restored doors and occupants.
bool fits_area_clearance(const AreaNavigationState& nav, ObjectHandle actor, glm::vec3 scale);

// Each row queries the same live area independently, excluding its own actor.
// A probe retains nothing. Transfers reserve the destination agent before
// removing the source and must install or release it in the same operation.
// Commit in order so each request sees the preceding landings.
bool find_safe_actor_locations(const AreaSimState& area, AreaNavigationState& nav,
    std::span<const AreaLocationRequest> requests, std::span<AreaSafeLocation> results,
    bool reserve_agents = false);

// Consume or discard on the owning area before the next navigation mutation.
void release_area_nav_locations(AreaNavigationState& nav, std::span<AreaSafeLocation> locations);

// Apply pending shape changes, renewing routes and active attack ranges.
void refresh_area_actor_dimensions(AreaSimState& area, AreaNavigationState& nav);

nav::NavWorldState& actor_nav_world(AreaNavigationState& nav, uint16_t surface);

// Consume reservations for unregistered dense rows. No surface query is repeated.
void install_area_nav_actors(AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> actor_indices, std::span<AreaSafeLocation> locations);

// Batch registers dense actor indices on the navigation mesh, snapping poses
// to the admitted walkable surface and syncing live ObjectSpatialState rows.
bool register_area_nav_actors(AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> actor_indices,
    std::span<nav::NavStatus> results);

// Batch releases Detour agents for dense actor indices and clears nav_agent.
bool release_area_nav_actors(AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> actor_indices);

// After navigation, commit actions and stop/focus actors for timed item
// interactions. Movement and result spans cover every dense area actor.
bool complete_area_actions(AreaSimState& area, AreaNavigationState& nav,
    std::span<const gameplay::ActionMovementStatus> movement,
    std::span<gameplay::ActorActionResult> results, float pickup_reach = gameplay::default_pickup_reach);

// Cancel active and queued paths without releasing the actors' nav agents.
// Indices outside the area are ignored.
void cancel_area_routes(AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> actor_indices);

// Applies explicit door state transitions in a single nav tile rebuild batch,
// rejecting close requests overlapped by live actors, then invalidates and
// queues repaths for all active corridors intersecting rebuilt tiles.
bool apply_area_door_toggles(AreaSimState& area, AreaNavigationState& nav,
    std::span<const AreaDoorToggleRequest> requests,
    std::span<Status> results,
    AreaNavigationStepStats& stats);

// Batch-first per-tick navigation transform over all actors in one AreaSimState:
//   1. Apply explicit door toggles (tile rebuild + nav::invalidate_nav_routes).
//   2. Ingest action_movements and direct_inputs (enqueuing move_to into FIFO).
//   3. Run up to nav.max_paths_per_tick pathfinds in one nav::find_nav_paths batch.
//   4. Constrain direct and routed steps against live bodies, project onto
//      the mesh in one batch, reject conflicting slides, then sync poses.
//   5. Open doors & relocate crossing actors on pending-door arrival.
//   6. Emit per-actor ActionMovementStatus and compact retained arenas if needed.
// Rejects (returns false without mutation) on invalid dt or mismatched span sizes.
bool step_area_navigation(AreaSimState& area, AreaNavigationState& nav,
    std::span<const gameplay::ActionMovement> action_movements,
    std::span<const AreaDirectMoveInput> direct_inputs,
    std::span<const AreaDoorToggleRequest> door_toggles,
    float dt,
    std::span<gameplay::ActionMovementStatus> out_movement_status,
    AreaNavigationStepStats& stats);

} // namespace nw::server
