#include "sim_navigation.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/ObjectComponentSystem.hpp"
#include "../objects/ObjectManager.hpp"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace nw::server {
namespace {

constexpr float movement_axis_epsilon = 1e-4f;
constexpr float intermediate_corner_epsilon = 0.005f;
constexpr size_t nav_arena_compact_corner_threshold = 16384;
constexpr size_t nav_max_pending_paths = 4096;

float corner_reach_epsilon(uint32_t corner_index, uint32_t corner_count) noexcept
{
    return (corner_index + 1u < corner_count) ? intermediate_corner_epsilon : sim_route_corner_epsilon;
}

bool finite_vec3(glm::vec3 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool finite_vec2(glm::vec2 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y);
}

float horizontal_distance_squared(glm::vec3 a, glm::vec3 b) noexcept
{
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    return dx * dx + dy * dy;
}

glm::vec2 clamped_move_axis(glm::vec2 axis) noexcept
{
    const float len_sq = axis.x * axis.x + axis.y * axis.y;
    if (len_sq > 1.0f) {
        return axis / std::sqrt(len_sq);
    }
    return axis;
}

bool overlaps_expanded_bounds_xy(glm::vec3 point, glm::vec3 bmin, glm::vec3 bmax, float padding) noexcept
{
    return point.x >= bmin.x - padding && point.x <= bmax.x + padding
        && point.y >= bmin.y - padding && point.y <= bmax.y + padding;
}

void sync_live_object_position(ObjectHandle actor, glm::vec3 position, float yaw, glm::vec3 velocity)
{
    if (kernel::services().mode() != kernel::ServiceMode::game || !kernel::services().generation()) {
        return;
    }
    auto& objects = kernel::objects();
    if (!objects.valid(actor)) {
        return;
    }
    auto& components = objects.components();
    components.set_position(actor, position);
    components.set_orientation(actor, glm::vec3{std::cos(yaw), std::sin(yaw), 0.0f});
    components.set_velocity(actor, velocity);
}

// Resolves authoritative actor walk speed (m/s): explicit positive direct-input
// override takes precedence; otherwise live ObjectSpatialState::movement_rate
// (pushed by the selected profile on spawn and condition changes such as Slow)
// when finite >= 0.0f; otherwise falls back to nav.actor_walk_rates[idx].
float resolve_actor_walk_rate(const AreaSimState& area, const AreaNavigationState& nav,
    uint32_t idx, float override_rate) noexcept
{
    if (override_rate > 0.0f) {
        return override_rate;
    }
    if (kernel::services().mode() == kernel::ServiceMode::game && kernel::services().generation()) {
        const auto& objects = kernel::objects();
        const ObjectHandle actor = area.actor_handles[idx];
        if (objects.valid(actor)) {
            if (const auto* sp = objects.components().find_spatial(actor);
                sp && std::isfinite(sp->movement_rate) && sp->movement_rate >= 0.0f) {
                return sp->movement_rate;
            }
        }
    }
    return nav.actor_walk_rates[idx];
}

void ensure_nav_actor_tables(const AreaSimState& area, AreaNavigationState& nav)
{
    const size_t count = area.actor_handles.size();
    if (nav.actor_paths.size() != count) {
        nav.actor_paths.resize(count);
    }
    if (nav.actor_walk_rates.size() != count) {
        nav.actor_walk_rates.resize(count, nav.default_walk_rate);
    }
}

void clear_actor_route(AreaSimState& area, AreaNavigationState& nav, uint32_t idx) noexcept
{
    auto& route = area.routes[idx];
    route.corner_offset = 0;
    route.corner_count = 0;
    route.active_corner = 0;
    route.pending_door = sim_invalid_slot;
    route.pending_door_side = 0;
    route.flags = route_flag_none;
    if (idx < nav.actor_paths.size()) {
        nav.actor_paths[idx] = nav::NavPathResult{};
    }
}

void enqueue_pending_path(AreaNavigationState& nav, ObjectHandle actor, glm::vec3 destination)
{
    for (auto& existing : nav.pending_paths) {
        if (existing.actor == actor) {
            existing.destination = destination;
            return;
        }
    }
    if (nav.pending_paths.size() >= nav_max_pending_paths) {
        return;
    }
    nav.pending_paths.push_back(AreaNavPathQueueEntry{.actor = actor, .destination = destination});
}

void remove_pending_path(AreaNavigationState& nav, ObjectHandle actor)
{
    std::erase_if(nav.pending_paths, [actor](const AreaNavPathQueueEntry& entry) {
        return entry.actor == actor;
    });
}

void compact_retained_routes(AreaSimState& area, AreaNavigationState& nav)
{
    Vector<glm::vec3> new_corners;
    nav::NavRouteArena new_arena;
    new_corners.reserve(std::min<size_t>(nav.retained_corners.size(), 4096));
    new_arena.polygons.reserve(std::min<size_t>(nav.retained_route_arena.polygons.size(), 4096));
    new_arena.tile_keys.reserve(std::min<size_t>(nav.retained_route_arena.tile_keys.size(), 1024));
    new_arena.traversals.reserve(std::min<size_t>(nav.retained_route_arena.traversals.size(), 256));

    const size_t count = area.routes.size();
    for (size_t i = 0; i < count; ++i) {
        auto& route = area.routes[i];
        if ((route.flags & route_flag_active) == 0 || route.corner_count == 0) {
            continue;
        }
        auto& path = nav.actor_paths[i];
        const uint32_t remaining_corners = route.active_corner < route.corner_count
            ? (route.corner_count - route.active_corner)
            : 0;
        const uint32_t new_corner_offset = static_cast<uint32_t>(new_corners.size());
        for (uint32_t c = 0; c < remaining_corners; ++c) {
            new_corners.push_back(nav.retained_corners[route.corner_offset + route.active_corner + c]);
        }
        route.corner_offset = new_corner_offset;
        route.corner_count = remaining_corners;
        route.active_corner = 0;

        const uint32_t new_poly_offset = static_cast<uint32_t>(new_arena.polygons.size());
        for (uint32_t p = 0; p < path.polygon_count; ++p) {
            new_arena.polygons.push_back(nav.retained_route_arena.polygons[path.polygon_offset + p]);
        }
        const uint32_t new_tile_offset = static_cast<uint32_t>(new_arena.tile_keys.size());
        for (uint32_t t = 0; t < path.tile_count; ++t) {
            new_arena.tile_keys.push_back(nav.retained_route_arena.tile_keys[path.tile_offset + t]);
        }
        const uint32_t new_trav_offset = static_cast<uint32_t>(new_arena.traversals.size());
        for (uint32_t d = 0; d < path.traversal_count; ++d) {
            new_arena.traversals.push_back(nav.retained_route_arena.traversals[path.traversal_offset + d]);
        }
        path.corner_offset = new_corner_offset;
        path.corner_count = remaining_corners;
        path.polygon_offset = new_poly_offset;
        path.tile_offset = new_tile_offset;
        path.traversal_offset = new_trav_offset;
    }

    nav.retained_corners = std::move(new_corners);
    nav.retained_route_arena = std::move(new_arena);
}

void install_actor_path(AreaSimState& area, AreaNavigationState& nav, uint32_t idx,
    glm::vec3 destination, const nav::NavPathResult& batch_path)
{
    auto& route = area.routes[idx];
    if ((batch_path.status != nav::NavStatus::ok && batch_path.status != nav::NavStatus::clamped)
        || batch_path.corner_count == 0) {
        clear_actor_route(area, nav, idx);
        return;
    }

    uint32_t effective_corners = batch_path.corner_count;
    uint32_t pending_door = sim_invalid_slot;
    uint8_t pending_door_side = 0;

    if (batch_path.traversal_count > 0) {
        const size_t trav_row = batch_path.traversal_offset;
        if (trav_row >= nav.batch_route_arena_scratch.traversals.size()
            || batch_path.traversal_count > nav.batch_route_arena_scratch.traversals.size() - trav_row) {
            clear_actor_route(area, nav, idx);
            return;
        }
        const auto& traversal = nav.batch_route_arena_scratch.traversals[trav_row];
        if (traversal.door_index >= nav.doors.size() || traversal.corner >= batch_path.corner_count) {
            clear_actor_route(area, nav, idx);
            return;
        }
        // Truncate route at the approach corner of the first door traversal.
        effective_corners = traversal.corner + 1;
        pending_door = traversal.door_index;
        pending_door_side = traversal.side;
    }

    const uint32_t corner_offset = static_cast<uint32_t>(nav.retained_corners.size());
    for (uint32_t c = 0; c < effective_corners; ++c) {
        nav.retained_corners.push_back(nav.batch_corners_scratch[batch_path.corner_offset + c]);
    }

    const uint32_t poly_offset = static_cast<uint32_t>(nav.retained_route_arena.polygons.size());
    for (uint32_t p = 0; p < batch_path.polygon_count; ++p) {
        nav.retained_route_arena.polygons.push_back(
            nav.batch_route_arena_scratch.polygons[batch_path.polygon_offset + p]);
    }
    const uint32_t tile_offset = static_cast<uint32_t>(nav.retained_route_arena.tile_keys.size());
    for (uint32_t t = 0; t < batch_path.tile_count; ++t) {
        nav.retained_route_arena.tile_keys.push_back(
            nav.batch_route_arena_scratch.tile_keys[batch_path.tile_offset + t]);
    }
    const uint32_t trav_offset = static_cast<uint32_t>(nav.retained_route_arena.traversals.size());
    for (uint32_t d = 0; d < batch_path.traversal_count; ++d) {
        nav.retained_route_arena.traversals.push_back(
            nav.batch_route_arena_scratch.traversals[batch_path.traversal_offset + d]);
    }

    route.destination = destination;
    route.corner_offset = corner_offset;
    route.corner_count = effective_corners;
    route.active_corner = 0;
    route.pending_door = pending_door;
    route.pending_door_side = pending_door_side;
    route.flags = static_cast<uint8_t>(route_flag_active
        | (pending_door != sim_invalid_slot ? route_flag_door_approach : route_flag_none));

    while (route.active_corner < route.corner_count) {
        const glm::vec3 corner = nav.retained_corners[route.corner_offset + route.active_corner];
        const float eps = corner_reach_epsilon(route.active_corner, route.corner_count);
        if (horizontal_distance_squared(area.poses[idx].position, corner) > eps * eps) {
            break;
        }
        ++route.active_corner;
    }

    nav.actor_paths[idx] = nav::NavPathResult{
        .corner_offset = corner_offset,
        .corner_count = effective_corners,
        .polygon_offset = poly_offset,
        .polygon_count = batch_path.polygon_count,
        .tile_offset = tile_offset,
        .tile_count = batch_path.tile_count,
        .traversal_offset = trav_offset,
        .traversal_count = batch_path.traversal_count,
        .status = batch_path.status,
    };
}

void invalidate_and_requeue_routes(AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> rebuilt_tile_keys, AreaNavigationStepStats& stats)
{
    if (rebuilt_tile_keys.empty() || area.routes.empty()) {
        return;
    }

    std::vector<uint32_t> active_indices;
    std::vector<nav::NavRouteInvalidationInput> inputs;
    active_indices.reserve(area.routes.size());
    inputs.reserve(area.routes.size());

    for (uint32_t i = 0; i < area.routes.size(); ++i) {
        const auto& route = area.routes[i];
        if ((route.flags & route_flag_active) == 0 || i >= nav.actor_paths.size()) {
            continue;
        }
        const auto& path = nav.actor_paths[i];
        if (path.polygon_count == 0) {
            continue;
        }
        active_indices.push_back(i);
        inputs.push_back(nav::NavRouteInvalidationInput{
            .route = path,
            .first_remaining_polygon = 0,
        });
    }

    if (inputs.empty()) {
        return;
    }

    std::vector<nav::NavRouteInvalidationResult> results(inputs.size());
    nav::invalidate_nav_routes(nav.retained_route_arena, inputs, rebuilt_tile_keys, results);

    for (size_t k = 0; k < active_indices.size(); ++k) {
        if (results[k].status == nav::NavStatus::ok && results[k].invalidated) {
            const uint32_t idx = active_indices[k];
            const glm::vec3 dest = area.routes[idx].destination;
            clear_actor_route(area, nav, idx);
            enqueue_pending_path(nav, area.actor_handles[idx], dest);
            ++stats.invalidated_routes;
        }
    }
}

uint16_t direct_locomotion_kind(glm::vec2 move_axis, float turn_axis) noexcept
{
    if (std::abs(move_axis.y) >= std::abs(move_axis.x) && std::abs(move_axis.y) > movement_axis_epsilon) {
        return move_axis.y > 0.0f ? locomotion_walking_forward : locomotion_walking_backward;
    }
    if (std::abs(move_axis.x) > movement_axis_epsilon) {
        return move_axis.x > 0.0f ? locomotion_strafing_right : locomotion_strafing_left;
    }
    if (std::abs(turn_axis) > movement_axis_epsilon) {
        return turn_axis > 0.0f ? locomotion_turning_right : locomotion_turning_left;
    }
    return locomotion_idle;
}

} // namespace

bool initialize_area_navigation(AreaNavigationState& nav,
    nav::NavAreaBuildSource&& source,
    Vector<uint8_t>&& obstacle_active,
    const nav::NavTileBuildConfig& config,
    std::span<const AreaNavDoorSpec> doors,
    float radius_class,
    nav::NavTiledWorldBuildStats* out_stats)
{
    if (nav.initialized
        || !std::isfinite(radius_class)
        || radius_class < 0.0f
        || source.width == 0
        || source.height == 0
        || obstacle_active.size() != source.obstacle_state_count) {
        return false;
    }

    for (const auto& door : doors) {
        const auto valid_optional_state = [&](uint32_t state) noexcept {
            return state == UINT32_MAX || state < source.obstacle_state_count;
        };
        if (door.closed_obstacle_state >= source.obstacle_state_count
            || !valid_optional_state(door.open1_obstacle_state)
            || !valid_optional_state(door.open2_obstacle_state)) {
            return false;
        }
    }

    AreaNavigationState staged;
    staged.source = std::make_unique<nav::NavAreaBuildSource>(std::move(source));
    staged.obstacle_active = std::move(obstacle_active);
    staged.radius_class = radius_class;
    staged.doors.reserve(doors.size());
    for (const auto& spec : doors) {
        staged.doors.push_back(AreaNavDoorState{
            .door = spec.door,
            .position = spec.position,
            .normal = spec.normal,
            .bounds_min = spec.bounds_min,
            .bounds_max = spec.bounds_max,
            .approach_positions = spec.approach_positions,
            .approach_valid = spec.approach_valid,
            .closed_obstacle_state = spec.closed_obstacle_state,
            .open1_obstacle_state = spec.open1_obstacle_state,
            .open2_obstacle_state = spec.open2_obstacle_state,
            .state = spec.initial_state,
        });
    }

    nav::NavTiledWorldBuildStats build_stats;
    const auto status = nav::build_tiled_nav_world(
        *staged.source, staged.obstacle_active, config, staged.nav_world, build_stats);
    if (out_stats) {
        *out_stats = build_stats;
    }
    if (status != nav::NavStatus::ok) {
        return false;
    }

    const size_t tile_count = static_cast<size_t>(staged.source->width) * static_cast<size_t>(staged.source->height);
    staged.rebuilt_tile_keys_scratch.resize(tile_count);
    staged.batch_corners_scratch.reserve(static_cast<size_t>(staged.max_paths_per_tick) * 256u);
    staged.batch_route_arena_scratch.polygons.reserve(static_cast<size_t>(staged.max_paths_per_tick) * 512u);
    staged.batch_route_arena_scratch.tile_keys.reserve(static_cast<size_t>(staged.max_paths_per_tick) * 64u);
    staged.batch_route_arena_scratch.traversals.reserve(static_cast<size_t>(staged.max_paths_per_tick) * 16u);
    staged.initialized = true;

    nav = std::move(staged);
    return true;
}

bool register_area_nav_actors(AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> actor_indices,
    std::span<nav::NavStatus> results)
{
    if (!nav.initialized || actor_indices.size() != results.size()) {
        return false;
    }
    std::fill(results.begin(), results.end(), nav::NavStatus::rejected);
    ensure_nav_actor_tables(area, nav);

    std::vector<size_t> valid_positions;
    std::vector<nav::NavAgentRegistrationInput> inputs;
    valid_positions.reserve(actor_indices.size());
    inputs.reserve(actor_indices.size());

    for (size_t i = 0; i < actor_indices.size(); ++i) {
        const uint32_t idx = actor_indices[i];
        if (idx >= area.poses.size() || area.routes[idx].nav_agent != sim_invalid_slot) {
            continue;
        }
        valid_positions.push_back(i);
        inputs.push_back(nav::NavAgentRegistrationInput{.position = area.poses[idx].position});
    }

    if (inputs.empty()) {
        return true;
    }

    std::vector<nav::NavAgentRegistrationResult> reg_results(inputs.size());
    nav::register_nav_agents(nav.nav_world, inputs, reg_results);

    for (size_t k = 0; k < valid_positions.size(); ++k) {
        const size_t out_pos = valid_positions[k];
        const uint32_t idx = actor_indices[out_pos];
        const auto& res = reg_results[k];
        results[out_pos] = res.status;
        if (res.status == nav::NavStatus::ok || res.status == nav::NavStatus::clamped) {
            area.routes[idx].nav_agent = res.agent;
            area.poses[idx].position = res.position;
            area.poses[idx].flags |= pose_flag_grounded;
            mark_sim_actor_pose_dirty(area, idx);
            area.spatial_dirty = true;
            sync_live_object_position(area.actor_handles[idx], res.position, area.poses[idx].yaw, glm::vec3{0.0f});
        }
    }
    return true;
}

bool release_area_nav_actors(AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> actor_indices)
{
    if (!nav.initialized) {
        return false;
    }
    std::vector<uint32_t> agents;
    agents.reserve(actor_indices.size());
    for (const uint32_t idx : actor_indices) {
        if (idx >= area.routes.size() || area.routes[idx].nav_agent == sim_invalid_slot) {
            continue;
        }
        agents.push_back(area.routes[idx].nav_agent);
        area.routes[idx].nav_agent = sim_invalid_slot;
        clear_actor_route(area, nav, idx);
        remove_pending_path(nav, area.actor_handles[idx]);
    }
    if (!agents.empty()) {
        nav::release_nav_agents(nav.nav_world, agents);
    }
    return true;
}

bool apply_area_door_toggles(AreaSimState& area, AreaNavigationState& nav,
    std::span<const AreaDoorToggleRequest> requests,
    std::span<Status> results,
    AreaNavigationStepStats& stats)
{
    if (!nav.initialized || requests.size() != results.size()) {
        return false;
    }
    std::fill(results.begin(), results.end(), Status::invalid_input);
    ensure_nav_actor_tables(area, nav);

    if (requests.empty()) {
        return true;
    }

    std::vector<size_t> accepted_request_indices;
    std::vector<nav::NavObstacleStateChange> changes;
    accepted_request_indices.reserve(requests.size());
    changes.reserve(requests.size() * 3);

    for (size_t i = 0; i < requests.size(); ++i) {
        const auto& req = requests[i];
        if (req.door_index >= nav.doors.size() || req.side > 1) {
            results[i] = Status::unknown_target;
            continue;
        }
        const auto& door = nav.doors[req.door_index];
        if (door.state == req.target_state) {
            results[i] = Status::ok;
            continue;
        }
        if (req.target_state == nav::NavDoorState::closed) {
            bool blocked_by_actor = false;
            const bool has_bounds = door.bounds_max.x > door.bounds_min.x
                || door.bounds_max.y > door.bounds_min.y;
            if (has_bounds) {
                for (const auto& pose : area.poses) {
                    if (overlaps_expanded_bounds_xy(pose.position, door.bounds_min, door.bounds_max, nav.radius_class)) {
                        blocked_by_actor = true;
                        break;
                    }
                }
            }
            if (blocked_by_actor) {
                ++stats.door_close_blocked;
                results[i] = Status::rejected;
                continue;
            }
        }

        // Prevent duplicate toggles to the same door within one batch.
        const bool duplicate = std::ranges::any_of(accepted_request_indices, [&](size_t prior) {
            return requests[prior].door_index == req.door_index;
        });
        if (duplicate) {
            results[i] = Status::duplicate_conflict;
            continue;
        }

        accepted_request_indices.push_back(i);
        const auto append_obstacle_change = [&](uint32_t obstacle_state, bool active) {
            if (obstacle_state < nav.source->obstacle_state_count) {
                changes.push_back(nav::NavObstacleStateChange{
                    .obstacle_state = obstacle_state,
                    .active = static_cast<uint8_t>(active ? 1u : 0u),
                });
            }
        };
        append_obstacle_change(door.closed_obstacle_state, req.target_state == nav::NavDoorState::closed);
        append_obstacle_change(door.open1_obstacle_state, req.target_state == nav::NavDoorState::open1);
        append_obstacle_change(door.open2_obstacle_state, req.target_state == nav::NavDoorState::open2);
    }

    if (changes.empty()) {
        return true;
    }

    nav::NavTileRebuildStats rebuild_stats;
    const auto rebuild_status = nav::rebuild_nav_tiles(nav.nav_world, *nav.source, changes,
        nav.rebuilt_tile_keys_scratch, rebuild_stats);
    if (rebuild_status != nav::NavStatus::ok) {
        for (const size_t req_idx : accepted_request_indices) {
            results[req_idx] = Status::unavailable;
        }
        return true;
    }

    for (const auto& change : changes) {
        if (change.obstacle_state < nav.obstacle_active.size()) {
            nav.obstacle_active[change.obstacle_state] = change.active;
        }
    }

    for (const size_t req_idx : accepted_request_indices) {
        const auto& req = requests[req_idx];
        auto& door = nav.doors[req.door_index];
        door.state = req.target_state;
        door.side = req.side;
        door.transitioned_this_tick = true;
        results[req_idx] = Status::ok;
        if (req.target_state == nav::NavDoorState::closed) {
            ++stats.doors_closed;
        } else {
            ++stats.doors_opened;
        }
    }

    stats.rebuilt_tile_count += rebuild_stats.rebuilt_tile_count;
    stats.door_rebuild_nanoseconds += rebuild_stats.total_nanoseconds;
    const auto rebuilt_keys = std::span<const uint32_t>{
        nav.rebuilt_tile_keys_scratch.data(), rebuild_stats.rebuilt_tile_count};
    invalidate_and_requeue_routes(area, nav, rebuilt_keys, stats);
    return true;
}

bool step_area_navigation(AreaSimState& area, AreaNavigationState& nav,
    std::span<const gameplay::ActionMovement> action_movements,
    std::span<const AreaDirectMoveInput> direct_inputs,
    std::span<const AreaDoorToggleRequest> door_toggles,
    float dt,
    std::span<gameplay::ActionMovementStatus> out_movement_status,
    AreaNavigationStepStats& stats)
{
    stats = AreaNavigationStepStats{};
    const size_t actor_count = area.actor_handles.size();
    if (!nav.initialized
        || !std::isfinite(dt)
        || dt <= 0.0f
        || out_movement_status.size() != actor_count
        || (!action_movements.empty() && action_movements.size() != actor_count)) {
        return false;
    }

    ensure_nav_actor_tables(area, nav);
    for (auto& door : nav.doors) {
        door.transitioned_this_tick = false;
    }

    // Step 1: Apply explicit door toggles (tile rebuilds + route invalidation).
    if (!door_toggles.empty()) {
        std::vector<Status> toggle_results(door_toggles.size());
        apply_area_door_toggles(area, nav, door_toggles, toggle_results, stats);
    }

    std::vector<uint8_t> failed_this_tick(actor_count, 0);
    std::vector<uint8_t> direct_active(actor_count, 0);
    std::vector<glm::vec2> direct_axes(actor_count, glm::vec2{0.0f});
    std::vector<float> direct_turns(actor_count, 0.0f);
    std::vector<float> direct_rates(actor_count, -1.0f);

    // Step 2: Ingest action_movements and direct_inputs.
    for (uint32_t idx = 0; idx < action_movements.size(); ++idx) {
        const auto& move = action_movements[idx];
        if (move.kind == gameplay::ActionMovementKind::stop) {
            clear_actor_route(area, nav, idx);
            remove_pending_path(nav, area.actor_handles[idx]);
        } else if (move.kind == gameplay::ActionMovementKind::move_to) {
            if (!finite_vec3(move.destination)) {
                clear_actor_route(area, nav, idx);
                remove_pending_path(nav, area.actor_handles[idx]);
                failed_this_tick[idx] = 1;
                ++stats.path_failures;
                continue;
            }
            const bool already_routing_same = ((area.routes[idx].flags & route_flag_active) != 0)
                && horizontal_distance_squared(area.routes[idx].destination, move.destination) <= 1.0e-4f;
            const bool already_pending_same = std::ranges::any_of(nav.pending_paths, [&](const AreaNavPathQueueEntry& e) {
                return e.actor == area.actor_handles[idx]
                    && horizontal_distance_squared(e.destination, move.destination) <= 1.0e-4f;
            });
            if (!already_routing_same && !already_pending_same) {
                clear_actor_route(area, nav, idx);
                area.routes[idx].destination = move.destination;
                enqueue_pending_path(nav, area.actor_handles[idx], move.destination);
            }
        }
    }

    for (const auto& input : direct_inputs) {
        if (input.actor_index >= actor_count
            || !finite_vec2(input.move_axis)
            || !std::isfinite(input.turn_axis)
            || !std::isfinite(input.walk_rate)) {
            continue;
        }
        const glm::vec2 axis = clamped_move_axis(input.move_axis);
        const float turn = std::clamp(input.turn_axis, -1.0f, 1.0f);
        const bool has_direct = std::abs(axis.x) > movement_axis_epsilon
            || std::abs(axis.y) > movement_axis_epsilon
            || std::abs(turn) > movement_axis_epsilon;
        if (!has_direct) {
            continue;
        }
        clear_actor_route(area, nav, input.actor_index);
        remove_pending_path(nav, area.actor_handles[input.actor_index]);
        direct_active[input.actor_index] = input.world_relative ? uint8_t{2} : uint8_t{1};
        direct_axes[input.actor_index] = axis;
        direct_turns[input.actor_index] = input.world_relative ? 0.0f : turn;
        direct_rates[input.actor_index] = input.walk_rate;
    }

    // Step 3: Execute bounded pathfinding batch (<= nav.max_paths_per_tick).
    const uint32_t path_budget = nav.max_paths_per_tick > 0
        ? nav.max_paths_per_tick
        : sim_default_max_paths_per_area_tick;
    std::vector<uint32_t> path_actor_indices;
    std::vector<nav::NavPathRequest> path_requests;
    path_actor_indices.reserve(std::min<size_t>(nav.pending_paths.size(), path_budget));
    path_requests.reserve(std::min<size_t>(nav.pending_paths.size(), path_budget));

    while (!nav.pending_paths.empty() && path_requests.size() < path_budget) {
        const AreaNavPathQueueEntry entry = nav.pending_paths.front();
        nav.pending_paths.pop_front();
        const auto it = area.actor_index_by_handle.find(entry.actor.to_ull());
        if (it == area.actor_index_by_handle.end() || it->second >= actor_count) {
            continue;
        }
        const uint32_t idx = it->second;
        if (area.routes[idx].nav_agent == sim_invalid_slot) {
            failed_this_tick[idx] = 1;
            ++stats.path_failures;
            continue;
        }
        path_actor_indices.push_back(idx);
        path_requests.push_back(nav::NavPathRequest{
            .start = area.poses[idx].position,
            .end = entry.destination,
        });
    }
    stats.deferred_path_count = nav.pending_paths.size();

    if (!path_requests.empty()) {
        std::vector<nav::NavPathResult> path_results(path_requests.size());
        nav::find_nav_paths(nav.nav_world, path_requests, nav.batch_corners_scratch,
            nav.batch_route_arena_scratch, path_results);
        stats.path_requests_run = path_requests.size();

        for (size_t k = 0; k < path_actor_indices.size(); ++k) {
            const uint32_t idx = path_actor_indices[k];
            const auto& res = path_results[k];
            if (res.status == nav::NavStatus::output_full) {
                enqueue_pending_path(nav, area.actor_handles[idx], path_requests[k].end);
                stats.deferred_path_count = nav.pending_paths.size();
                continue;
            }
            if (res.status != nav::NavStatus::ok && res.status != nav::NavStatus::clamped) {
                clear_actor_route(area, nav, idx);
                failed_this_tick[idx] = 1;
                ++stats.path_failures;
                continue;
            }
            install_actor_path(area, nav, idx, path_requests[k].end, res);
        }
    }

    // Step 4: Batch locomotion over all moving actors (direct + active routes).
    std::vector<uint32_t> motion_actor_indices;
    std::vector<nav::NavAgentMotionInput> motion_inputs;
    motion_actor_indices.reserve(actor_count);
    motion_inputs.reserve(actor_count);

    for (uint32_t idx = 0; idx < actor_count; ++idx) {
        auto& pose = area.poses[idx];
        auto& route = area.routes[idx];

        if (direct_active[idx] == 2) {
            // World-relative 360-degree directional movement (camera-relative stick/touch):
            // move directly along the planar world axis and smoothly turn actor to face it.
            const float axis_len_sq = direct_axes[idx].x * direct_axes[idx].x
                + direct_axes[idx].y * direct_axes[idx].y;
            const float rate = resolve_actor_walk_rate(area, nav, idx, direct_rates[idx]);
            if (axis_len_sq > movement_axis_epsilon * movement_axis_epsilon) {
                constexpr float two_pi = 6.28318530717958647692f;
                constexpr float stick_turn_radians_per_second = 12.0f;
                const float target_yaw = std::atan2(direct_axes[idx].y, direct_axes[idx].x);
                const float delta = std::remainder(target_yaw - pose.yaw, two_pi);
                const float max_step = stick_turn_radians_per_second * dt;
                if (std::abs(delta) <= max_step) {
                    pose.yaw = target_yaw;
                } else {
                    pose.yaw += delta > 0.0f ? max_step : -max_step;
                }
                mark_sim_actor_pose_dirty(area, idx);
                pose.locomotion = locomotion_walking_forward;
                if (rate > 0.0f && route.nav_agent != sim_invalid_slot) {
                    const glm::vec3 desired{
                        direct_axes[idx].x * rate * dt,
                        direct_axes[idx].y * rate * dt,
                        0.0f,
                    };
                    motion_actor_indices.push_back(idx);
                    motion_inputs.push_back(nav::NavAgentMotionInput{
                        .agent = route.nav_agent,
                        .position = pose.position,
                        .desired_displacement = desired,
                    });
                } else {
                    pose.speed = 0.0f;
                    pose.flags = static_cast<uint16_t>(pose.flags & ~pose_flag_moving);
                    sync_live_object_position(area.actor_handles[idx], pose.position, pose.yaw, glm::vec3{0.0f});
                }
            } else {
                pose.speed = 0.0f;
                pose.locomotion = locomotion_idle;
                pose.flags = static_cast<uint16_t>(pose.flags & ~pose_flag_moving);
            }
            continue;
        }

        if (direct_active[idx] == 1) {
            if (std::abs(direct_turns[idx]) > movement_axis_epsilon) {
                pose.yaw -= direct_turns[idx] * nav.turn_radians_per_second * dt;
                mark_sim_actor_pose_dirty(area, idx);
                sync_live_object_position(area.actor_handles[idx], pose.position, pose.yaw, glm::vec3{0.0f});
            }
            pose.locomotion = direct_locomotion_kind(direct_axes[idx], direct_turns[idx]);
            const float rate = resolve_actor_walk_rate(area, nav, idx, direct_rates[idx]);
            if ((std::abs(direct_axes[idx].x) > movement_axis_epsilon
                    || std::abs(direct_axes[idx].y) > movement_axis_epsilon)
                && rate > 0.0f && route.nav_agent != sim_invalid_slot) {
                const glm::vec3 forward{std::cos(pose.yaw), std::sin(pose.yaw), 0.0f};
                const glm::vec3 right{forward.y, -forward.x, 0.0f};
                const glm::vec3 desired = (forward * direct_axes[idx].y + right * direct_axes[idx].x) * rate * dt;
                motion_actor_indices.push_back(idx);
                motion_inputs.push_back(nav::NavAgentMotionInput{
                    .agent = route.nav_agent,
                    .position = pose.position,
                    .desired_displacement = desired,
                });
            } else {
                pose.speed = 0.0f;
                pose.flags = static_cast<uint16_t>(pose.flags & ~pose_flag_moving);
            }
            continue;
        }

        if ((route.flags & route_flag_active) != 0) {
            while (route.active_corner < route.corner_count) {
                const glm::vec3 corner = nav.retained_corners[route.corner_offset + route.active_corner];
                const float eps = corner_reach_epsilon(route.active_corner, route.corner_count);
                if (horizontal_distance_squared(pose.position, corner) > eps * eps) {
                    break;
                }
                ++route.active_corner;
            }
            if (route.active_corner < route.corner_count && route.nav_agent != sim_invalid_slot) {
                const float rate = resolve_actor_walk_rate(area, nav, idx, -1.0f);
                if (rate > 0.0f) {
                    const glm::vec3 corner = nav.retained_corners[route.corner_offset + route.active_corner];
                    const float eps = corner_reach_epsilon(route.active_corner, route.corner_count);
                    glm::vec3 remaining = corner - pose.position;
                    remaining.z = 0.0f;
                    const float dist = glm::length(glm::vec2{remaining.x, remaining.y});
                    if (dist > eps) {
                        const glm::vec3 desired = (remaining / dist) * std::min(dist, rate * dt);
                        pose.locomotion = locomotion_walking_forward;
                        motion_actor_indices.push_back(idx);
                        motion_inputs.push_back(nav::NavAgentMotionInput{
                            .agent = route.nav_agent,
                            .position = pose.position,
                            .desired_displacement = desired,
                        });
                        continue;
                    }
                }
            }
        }

        const bool was_moving = (pose.flags & pose_flag_moving) != 0;
        pose.speed = 0.0f;
        pose.locomotion = locomotion_idle;
        pose.flags = static_cast<uint16_t>(pose.flags & ~pose_flag_moving);
        if (was_moving) {
            mark_sim_actor_pose_dirty(area, idx);
            sync_live_object_position(area.actor_handles[idx], pose.position, pose.yaw, glm::vec3{0.0f});
        }
    }

    if (!motion_inputs.empty()) {
        std::vector<nav::NavAgentMotionResult> motion_results(motion_inputs.size());
        nav::move_nav_agents(nav.nav_world, motion_inputs, motion_results);

        for (size_t k = 0; k < motion_actor_indices.size(); ++k) {
            const uint32_t idx = motion_actor_indices[k];
            auto& pose = area.poses[idx];
            auto& route = area.routes[idx];
            const auto& moved = motion_results[k];

            if (moved.status != nav::NavStatus::ok && moved.status != nav::NavStatus::clamped) {
                ++stats.blocked_actors;
                pose.speed = 0.0f;
                pose.flags = static_cast<uint16_t>(pose.flags & ~pose_flag_moving);
                if (!direct_active[idx]) {
                    clear_actor_route(area, nav, idx);
                    pose.locomotion = locomotion_idle;
                    failed_this_tick[idx] = 1;
                }
                continue;
            }

            const glm::vec3 applied = moved.applied_displacement;
            const float horiz_sq = applied.x * applied.x + applied.y * applied.y;
            pose.position = moved.position;

            if (horiz_sq > movement_axis_epsilon * movement_axis_epsilon) {
                const float horiz_dist = std::sqrt(horiz_sq);
                pose.speed = horiz_dist / dt;
                if (!direct_active[idx]) {
                    pose.yaw = std::atan2(applied.y, applied.x);
                }
                pose.flags |= pose_flag_moving;
                mark_sim_actor_pose_dirty(area, idx);
                area.spatial_dirty = true;
                sync_live_object_position(area.actor_handles[idx], pose.position, pose.yaw, applied / dt);
                ++stats.moved_actors;
            } else {
                pose.speed = 0.0f;
                pose.flags = static_cast<uint16_t>(pose.flags & ~pose_flag_moving);
                sync_live_object_position(area.actor_handles[idx], pose.position, pose.yaw, glm::vec3{0.0f});
                if (!direct_active[idx]) {
                    if (route.active_corner + 1 < route.corner_count) {
                        ++route.active_corner;
                    } else {
                        ++stats.blocked_actors;
                        clear_actor_route(area, nav, idx);
                        pose.locomotion = locomotion_idle;
                        failed_this_tick[idx] = 1;
                    }
                } else {
                    ++stats.blocked_actors;
                }
            }

            if ((route.flags & route_flag_active) != 0) {
                while (route.active_corner < route.corner_count) {
                    const glm::vec3 corner = nav.retained_corners[route.corner_offset + route.active_corner];
                    const float eps = corner_reach_epsilon(route.active_corner, route.corner_count);
                    if (horizontal_distance_squared(pose.position, corner) > eps * eps) {
                        break;
                    }
                    ++route.active_corner;
                }
            }
        }
    }

    // Step 5: Automatic door opening & batch crossing when arriving at a door approach.
    struct PendingDoorCrossing {
        uint32_t actor_index = sim_invalid_slot;
        uint32_t door_index = sim_invalid_slot;
        uint8_t side = 0;
        glm::vec3 destination{0.0f};
    };
    std::vector<PendingDoorCrossing> crossing_actors;
    std::vector<AreaDoorToggleRequest> doors_to_open;
    for (uint32_t idx = 0; idx < actor_count; ++idx) {
        const auto& route = area.routes[idx];
        if ((route.flags & route_flag_active) == 0
            || route.active_corner < route.corner_count
            || route.pending_door == sim_invalid_slot) {
            continue;
        }
        if (route.pending_door >= nav.doors.size()) {
            clear_actor_route(area, nav, idx);
            failed_this_tick[idx] = 1;
            ++stats.path_failures;
            continue;
        }
        crossing_actors.push_back(PendingDoorCrossing{
            .actor_index = idx,
            .door_index = route.pending_door,
            .side = route.pending_door_side,
            .destination = route.destination,
        });
        const auto& door = nav.doors[route.pending_door];
        if (door.state == nav::NavDoorState::closed) {
            const bool already_queued = std::ranges::any_of(doors_to_open, [&](const AreaDoorToggleRequest& req) {
                return req.door_index == route.pending_door;
            });
            if (!already_queued) {
                doors_to_open.push_back(AreaDoorToggleRequest{
                    .door_index = route.pending_door,
                    .target_state = route.pending_door_side == 0
                        ? nav::NavDoorState::open1
                        : nav::NavDoorState::open2,
                    .side = route.pending_door_side,
                });
            }
        }
        // Clear the approach route before apply_area_door_toggles so route
        // invalidation only repaths OTHER actors traversing rebuilt tiles.
        clear_actor_route(area, nav, idx);
    }

    if (!doors_to_open.empty()) {
        std::vector<Status> open_results(doors_to_open.size());
        apply_area_door_toggles(area, nav, doors_to_open, open_results, stats);
    }

    if (!crossing_actors.empty()) {
        std::vector<PendingDoorCrossing> valid_crossers;
        std::vector<nav::NavAgentRegistrationInput> reloc_inputs;
        valid_crossers.reserve(crossing_actors.size());
        reloc_inputs.reserve(crossing_actors.size());

        for (const auto& crossing : crossing_actors) {
            const auto& door = nav.doors[crossing.door_index];
            const uint8_t dest_side = static_cast<uint8_t>(1u - crossing.side);
            if (door.state == nav::NavDoorState::closed || !door.approach_valid[dest_side]) {
                failed_this_tick[crossing.actor_index] = 1;
                ++stats.path_failures;
                continue;
            }
            valid_crossers.push_back(crossing);
            reloc_inputs.push_back(nav::NavAgentRegistrationInput{
                .position = door.approach_positions[dest_side],
            });
        }

        if (!reloc_inputs.empty()) {
            std::vector<nav::NavAgentRegistrationResult> reloc_results(reloc_inputs.size());
            nav::register_nav_agents(nav.nav_world, reloc_inputs, reloc_results);

            std::vector<uint32_t> old_agents;
            old_agents.reserve(valid_crossers.size());

            for (size_t k = 0; k < valid_crossers.size(); ++k) {
                const uint32_t idx = valid_crossers[k].actor_index;
                const auto& res = reloc_results[k];
                if (res.status != nav::NavStatus::ok && res.status != nav::NavStatus::clamped) {
                    failed_this_tick[idx] = 1;
                    ++stats.path_failures;
                    continue;
                }
                if (area.routes[idx].nav_agent != sim_invalid_slot) {
                    old_agents.push_back(area.routes[idx].nav_agent);
                }
                area.routes[idx].nav_agent = res.agent;
                area.poses[idx].position = res.position;
                area.poses[idx].speed = 0.0f;
                mark_sim_actor_pose_dirty(area, idx);
                area.spatial_dirty = true;
                sync_live_object_position(area.actor_handles[idx], res.position, area.poses[idx].yaw, glm::vec3{0.0f});

                area.routes[idx].destination = valid_crossers[k].destination;
                enqueue_pending_path(nav, area.actor_handles[idx], valid_crossers[k].destination);
                ++stats.door_crossings;
            }

            if (!old_agents.empty()) {
                nav::release_nav_agents(nav.nav_world, old_agents);
            }
            stats.deferred_path_count = nav.pending_paths.size();
        }
    }

    // Step 6: Emit ActionMovementStatus and compact retained route arenas when needed.
    std::vector<uint8_t> has_pending(actor_count, 0);
    for (const auto& entry : nav.pending_paths) {
        const auto it = area.actor_index_by_handle.find(entry.actor.to_ull());
        if (it != area.actor_index_by_handle.end() && it->second < actor_count) {
            has_pending[it->second] = 1;
        }
    }

    for (uint32_t idx = 0; idx < actor_count; ++idx) {
        auto& route = area.routes[idx];
        if (failed_this_tick[idx]) {
            out_movement_status[idx] = gameplay::ActionMovementStatus::failed;
            continue;
        }
        const bool route_remaining = (route.flags & route_flag_active) != 0
            && (route.active_corner < route.corner_count || route.pending_door != sim_invalid_slot);
        if (route_remaining || has_pending[idx] || direct_active[idx]) {
            out_movement_status[idx] = gameplay::ActionMovementStatus::moving;
        } else {
            if ((route.flags & route_flag_active) != 0) {
                clear_actor_route(area, nav, idx);
            }
            out_movement_status[idx] = gameplay::ActionMovementStatus::arrived;
        }
    }

    if (nav.retained_corners.size() > nav_arena_compact_corner_threshold) {
        compact_retained_routes(area, nav);
    }

    return true;
}

} // namespace nw::server
