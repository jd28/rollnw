#include "sim_navigation.hpp"

#include "../log.hpp"
#include "../nav/CreatureClearance.hpp"
#include "../objects/Creature.hpp"
#include "../rules/combat_scheduler.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/Rules.hpp"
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

AreaActorDimensions actor_dimensions(ObjectHandle actor)
{
    AreaActorDimensions result;
    if (kernel::services().mode() != kernel::ServiceMode::game || !kernel::services().generation()) { return result; }
    const auto& components = kernel::objects().components();
    if (const auto* visual = components.find_visual(actor)) { result.appearance = visual->appearance; }
    if (const auto* spatial = components.find_spatial(actor)) { result.scale = spatial->scale; }
    return result;
}

bool select_surface(const AreaNavigationState& nav, AreaSafeLocation& location)
{
    const auto& dimensions = location.dimensions;
    if (!is_valid_scale(dimensions.scale)) { return false; }
    const auto* info = dimensions.appearance < 0 ? nullptr
                                                 : kernel::rules().appearances.get(Appearance::make(dimensions.appearance));
    // Unbound simulation actors have no appearance. Authored appearances must
    // resolve their dimensions through the profile, just as in the editor.
    if (dimensions.appearance >= 0 && !info) { return false; }
    if (info && info->collision_radius > 0) {
        location.collision_radius = info->collision_radius * horizontal_scale(dimensions.scale);
        if (!std::isfinite(location.collision_radius)) { return false; }
    }
    const float radius = info
        ? nav::creature_clearance(*info, dimensions.scale)
        : nav.clearances.front().radius * horizontal_scale(dimensions.scale);
    const auto surface = nav::clearance_surface(nav.clearances, radius, nav.agent_height * dimensions.scale.z);
    if (surface == UINT16_MAX) { return false; }
    location.surface = surface;
    return true;
}

bool blocks_movement(const AreaActorPose& pose) noexcept
{
    return pose.collision_radius > 0.0f && !(pose.flags & pose_flag_dead);
}

// All living pairs currently collide, including two player avatars.
float separation_radius(const AreaSimState& area, const AreaActorPose& a, const AreaActorPose& b, float height, float scale_z) noexcept
{
    if (b.position.z < a.position.z && b.actor_index < area.dimensions.size()) {
        scale_z = area.dimensions[b.actor_index].scale.z;
    }
    if (std::abs(a.position.z - b.position.z) >= height * scale_z) { return 0.0f; }
    return a.collision_radius + b.collision_radius;
}

// Admission and door transfers can give several actors the same point.
// Test against already committed positions, including earlier rows of this batch.
uint32_t landing_blocker(const AreaSimState& area, AreaActorPose candidate, glm::vec3 position, float height, float scale_z)
{
    if (!blocks_movement(candidate)) { return sim_invalid_slot; }
    candidate.position = position;
    for (uint32_t j = 0; j < area.poses.size(); ++j) {
        const auto& other = area.poses[j];
        if (candidate.actor_index == j || !blocks_movement(other) || area.routes[j].nav_agent == sim_invalid_slot) { continue; }
        const float radius = separation_radius(area, candidate, other, height, scale_z);
        if (horizontal_distance_squared(position, other.position) + 1.0e-6f < radius * radius) { return j; }
    }
    return sim_invalid_slot;
}

// A nearest polygon can return its outside edge. Require strict admission
// there too, and probe inwards on the connected surface if necessary.
nav::NavAgentRegistrationResult try_landing(const AreaSimState& area, AreaNavigationState& nav,
    const AreaActorPose& candidate, glm::vec3 origin, const AreaSafeLocation& location)
{
    auto& world = actor_nav_world(nav, location.surface);
    const nav::NavAgentRegistrationInput input{origin};
    nav::NavAgentRegistrationResult result;
    nav::register_nav_agents(world, {&input, 1}, {&result, 1});
    if (result.agent == sim_invalid_slot) { return result; }
    const auto walkable = [&](glm::vec3 position) {
        nav::NavStatus status{};
        nav::validate_nav_positions(world, {&position, 1}, {&status, 1});
        return status == nav::NavStatus::ok;
    };
    const auto blocker = landing_blocker(area, candidate, result.position, nav.agent_height, location.dimensions.scale.z);
    glm::vec2 axis{1, 0};
    glm::vec2 offset{0};
    float spacing = std::max(candidate.collision_radius, nav.clearances[location.surface].radius);
    if (blocker == sim_invalid_slot) {
        if (walkable(result.position)) { return result; }
        const glm::vec2 inward{result.position - origin};
        if (glm::dot(inward, inward) > 1.0e-8f) { axis = glm::normalize(inward); }
    } else {
        const auto& other = area.poses[blocker];
        spacing = candidate.collision_radius + other.collision_radius + 0.001f;
        offset = glm::vec2{result.position - other.position};
        // At a shared entrance start side by side, leaving the forward path clear.
        axis = glm::dot(offset, offset) > 1.0e-8f
            ? glm::normalize(offset)
            : glm::vec2{-std::sin(other.yaw), std::cos(other.yaw)};
    }
    for (int ring = 1; ring <= 4; ++ring) {
        glm::vec2 direction = axis;
        const float distance = spacing * static_cast<float>(ring);
        for (int sector = 0; sector < 8; ++sector) {
            const glm::vec3 step{direction * distance - offset, 0.0f};
            direction = 0.70710678f * glm::vec2{direction.x - direction.y, direction.x + direction.y};
            const nav::NavAgentMotionInput motion{result.agent, result.position, step};
            nav::NavAgentMotionResult moved;
            nav::move_nav_agents(world, {&motion, 1}, {&moved, 1});
            if ((moved.status == nav::NavStatus::ok || moved.status == nav::NavStatus::clamped)
                && walkable(moved.position)
                && landing_blocker(area, candidate, moved.position, nav.agent_height, location.dimensions.scale.z) == sim_invalid_slot) {
                return {.agent = result.agent, .position = moved.position, .status = nav::NavStatus::clamped};
            }
            nav::invalidate_nav_agent_polygons(world, {&result.agent, 1});
        }
    }
    nav::release_nav_agents(world, {&result.agent, 1});
    return {.status = nav::NavStatus::blocked};
}

// A successful result owns a nav slot until the caller installs or releases it.
nav::NavAgentRegistrationResult resolve_landing(const AreaSimState& area, AreaNavigationState& nav,
    const AreaLocationRequest& request, const AreaSafeLocation& location)
{
    if (!finite_vec3(request.position) || request.actor.id == object_invalid
        || (request.actor.type != ObjectType::creature && request.actor.type != ObjectType::player)) { return {}; }
    const auto it = area.actor_index_by_handle.find(request.actor.to_ull());
    AreaActorPose candidate{.position = request.position,
        .actor_index = it == area.actor_index_by_handle.end() ? sim_invalid_slot : it->second,
        .collision_radius = request.dead ? 0.0f : location.collision_radius};
    auto result = try_landing(area, nav, candidate, request.position, location);
    if (result.agent != sim_invalid_slot || !request.search_area) { return result; }

    // A DM area selection has no authored destination. Search tile centres
    // outwards from the middle, visiting each tile at most once.
    const int width = static_cast<int>(nav.source->width);
    const int height = static_cast<int>(nav.source->height);
    const int cx = width / 2, cy = height / 2;
    for (int ring = 0; ring <= std::max(cx, cy); ++ring) {
        for (int y = std::max(0, cy - ring); y <= std::min(height - 1, cy + ring); ++y) {
            const int step = std::abs(y - cy) == ring ? 1 : 2 * ring;
            for (int x = cx - ring; x <= cx + ring; x += step) {
                if (x < 0 || x >= width) { continue; }
                const glm::vec3 center{(static_cast<float>(x) + 0.5f) * nav::nav_tile_size,
                    (static_cast<float>(y) + 0.5f) * nav::nav_tile_size, request.position.z};
                auto fallback = try_landing(area, nav, candidate, center, location);
                if (fallback.agent != sim_invalid_slot) {
                    fallback.status = nav::NavStatus::clamped;
                    return fallback;
                }
            }
        }
    }
    return result;
}

// Keep dense actor order (and FIFO path order) while batching adjacent
// requests that address the same Detour world.
template <typename Fn>
void for_surface_runs(const AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> indices, Fn visit)
{
    for (size_t begin = 0; begin < indices.size();) {
        const auto surface = area.routes[indices[begin]].surface;
        size_t end = begin + 1;
        while (end < indices.size() && area.routes[indices[end]].surface == surface) {
            ++end;
        }
        visit(actor_nav_world(nav, surface), begin, end);
        begin = end;
    }
}

// Constrain against the starting positions and the steps reserved by earlier
// dense rows. A separating plane through the contact keeps the entire segment
// clear, even when a single tick would pass through the other creature.
void move_area_actors(const AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> indices, std::span<const uint8_t> direct,
    std::span<nav::NavAgentMotionInput> inputs, std::span<nav::NavAgentMotionResult> results)
{
    const auto project = [&] {
        for_surface_runs(area, nav, indices, [&](auto& world, size_t begin, size_t end) {
            nav::move_nav_agents(world, inputs.subspan(begin, end - begin), results.subspan(begin, end - begin));
        });
    };
    auto& blockers = nav.blockers_by_x;
    blockers.clear();
    float max_radius = 0.0f;
    for (uint32_t i = 0; i < area.poses.size(); ++i) {
        if (!blocks_movement(area.poses[i])) { continue; }
        blockers.push_back(i);
        max_radius = std::max(max_radius, area.poses[i].collision_radius);
    }
    if (blockers.size() < 2) {
        project();
        return;
    }
    const auto x = [&](uint32_t i) { return area.poses[i].position.x; };
    std::ranges::sort(blockers, {}, x);
    auto& steps = nav.actor_steps;
    steps.assign(area.poses.size(), glm::vec2{0.0f});
    float max_step = 0;
    for (const auto& input : inputs) {
        max_step = std::max(max_step, glm::length(glm::vec2{input.desired_displacement}));
    }

    // Direct input slides along a blocker. A route continuing beyond the
    // blocker gets a tangential step even when it approaches exactly head-on.
    const auto constrain = [&](uint32_t i, glm::vec2 step, bool steer) {
        const auto& pose = area.poses[i];
        if (!blocks_movement(pose) || !finite_vec2(step)) { return step; }
        const float length = glm::length(step);
        const float span = pose.collision_radius + max_radius + length + max_step;
        auto it = std::ranges::lower_bound(blockers, x(i) - span, {}, x);
        for (; it != blockers.end() && x(*it) <= x(i) + span; ++it) {
            const auto j = *it;
            if (i == j) { continue; }
            const auto& other = area.poses[j];
            const float radius = separation_radius(area, pose, other, nav.agent_height, area.dimensions[i].scale.z);
            if (radius <= 0) { continue; }
            const glm::vec2 delta{other.position - pose.position};
            const float distance_sq = glm::dot(delta, delta);
            const float reach = radius + length + max_step;
            if (distance_sq > reach * reach || distance_sq < 1.0e-12f) { continue; }
            const float distance = std::sqrt(distance_sq);
            const glm::vec2 normal = delta / distance;
            const float gap = std::max(0.0f, distance - radius);
            const float allowed = std::max(0.0f, gap + std::min(0.0f, glm::dot(steps[j], normal)));
            const float approach = glm::dot(step, normal);
            if (approach <= allowed) { continue; }
            if (!steer) {
                if (approach > allowed + 1.0e-5f) { return glm::vec2{0.0f}; }
                continue;
            }
            step -= normal * (approach - allowed);
            if (!direct[i] && horizontal_distance_squared(area.routes[i].destination, other.position) > radius * radius) {
                const glm::vec2 tangent{-normal.y, normal.x};
                const float side = glm::dot(step, tangent) < -movement_axis_epsilon ? -1.0f : 1.0f;
                step = normal * allowed + tangent * (side * std::sqrt(std::max(0.0f, length * length - allowed * allowed)));
            }
        }
        return step;
    };
    for (size_t k = 0; k < inputs.size(); ++k) {
        const auto i = indices[k];
        const auto step = constrain(i, glm::vec2{inputs[k].desired_displacement}, true);
        steps[i] = step;
        inputs[k].desired_displacement = glm::vec3{step, 0.0f};
    }
    project();

    // Detour may redirect a step along a wall. Verify the projected batch
    // before committing any pose, so an earlier row always has priority.
    std::fill(steps.begin(), steps.end(), glm::vec2{0.0f});
    for (size_t k = 0; k < inputs.size(); ++k) {
        const auto i = indices[k];
        auto& result = results[k];
        const glm::vec2 actual{result.applied_displacement};
        steps[i] = constrain(i, actual, false);
        if (actual != steps[i]) {
            nav::invalidate_nav_agent_polygons(actor_nav_world(nav, area.routes[i].surface), {&inputs[k].agent, 1});
            result = {.position = inputs[k].position, .status = nav::NavStatus::blocked};
        }
    }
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

void invalidate_and_requeue_routes(AreaSimState& area, AreaNavigationState& nav, uint16_t surface,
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
        if (route.surface != surface || (route.flags & route_flag_active) == 0 || i >= nav.actor_paths.size()) {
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

// Baked traversal ends are for the smallest surface. A wider actor needs a
// standing point outside the same padded bounds used by the close guard.
glm::vec3 door_interaction_position(const AreaNavDoorState& door, glm::vec3 point, float padding, float margin) noexcept
{
    if (!overlaps_expanded_bounds_xy(point, door.bounds_min, door.bounds_max, padding + margin)) { return point; }
    const auto offset = glm::vec2{point - door.position};
    const float length = glm::length(offset);
    if (length < 1.0e-5f) { return point; }
    const auto axis = offset / length;
    float exit = std::numeric_limits<float>::infinity();
    for (int i = 0; i < 2; ++i) {
        if (std::abs(axis[i]) < 1.0e-5f) { continue; }
        const float edge = axis[i] > 0 ? door.bounds_max[i] + padding : door.bounds_min[i] - padding;
        exit = std::min(exit, (edge - door.position[i]) / axis[i]);
    }
    return point + glm::vec3{axis, 0.0f} * std::max(0.0f, exit + margin - length);
}

bool initialize_area_navigation(AreaNavigationState& nav,
    nav::NavAreaBuildSource&& source,
    Vector<uint8_t>&& obstacle_active,
    const nav::NavTileBuildConfig& config,
    std::span<const AreaNavDoorSpec> doors,
    float radius_class,
    nav::NavTiledWorldBuildStats* out_stats, std::string_view* baked)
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
    staged.config = config;
    staged.agent_height = config.agent_height;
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

    if (const auto* rules = kernel::services().get<kernel::Rules>()) {
        staged.clearances = rules->navigation_clearances;
    }
    if (staged.clearances.empty()) {
        staged.clearances.push_back({radius_class, config.agent_height});
    }
    if (!nav::build_clearance_surfaces(*staged.source, staged.obstacle_active, config,
            staged.clearances, staged.surfaces, out_stats, baked)) {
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

nav::NavWorldState& actor_nav_world(AreaNavigationState& nav, uint16_t surface)
{
    return nav.surfaces[surface];
}

bool fits_area_clearance(const AreaNavigationState& nav, ObjectHandle actor, glm::vec3 scale)
{
    AreaSafeLocation location;
    location.dimensions = actor_dimensions(actor);
    location.dimensions.scale = scale;
    return nav.initialized && select_surface(nav, location);
}

void release_area_nav_locations(AreaNavigationState& nav, std::span<AreaSafeLocation> locations)
{
    for (auto& location : locations) {
        if (location.agent == sim_invalid_slot) { continue; }
        nav::release_nav_agents(actor_nav_world(nav, location.surface), {&location.agent, 1});
        location.agent = sim_invalid_slot;
        location.surface = 0;
    }
}

bool find_safe_actor_locations(const AreaSimState& area, AreaNavigationState& nav,
    std::span<const AreaLocationRequest> requests, std::span<AreaSafeLocation> results, bool reserve_agents)
{
    std::fill(results.begin(), results.end(), AreaSafeLocation{});
    if (!nav.initialized || requests.size() != results.size()) { return false; }
    for (size_t i = 0; i < requests.size(); ++i) {
        const auto& request = requests[i];
        auto& location = results[i];
        location.dimensions = actor_dimensions(request.actor);
        if (!select_surface(nav, location)) { continue; }
        const auto landing = resolve_landing(area, nav, request, location);
        location.position = landing.position;
        location.status = landing.status;
        location.agent = landing.agent;
        if (landing.agent == sim_invalid_slot) {
            location.surface = 0;
        }
    }
    if (!reserve_agents) { release_area_nav_locations(nav, results); }
    return true;
}

void install_area_nav_actors(AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> actor_indices, std::span<AreaSafeLocation> locations)
{
    if (!nav.initialized || actor_indices.size() != locations.size()) { return; }
    ensure_nav_actor_tables(area, nav);
    area.dimensions.resize(area.poses.size());
    for (size_t i = 0; i < actor_indices.size(); ++i) {
        const auto idx = actor_indices[i];
        auto& landing = locations[i];
        if (idx >= area.poses.size() || area.routes[idx].nav_agent != sim_invalid_slot
            || !landing.valid() || landing.agent == sim_invalid_slot) { continue; }
        auto& pose = area.poses[idx];
        area.dimensions[idx] = landing.dimensions;
        area.routes[idx].surface = landing.surface;
        area.routes[idx].nav_agent = landing.agent;
        landing.agent = sim_invalid_slot;
        pose.collision_radius = landing.collision_radius;
        pose.position = landing.position;
        pose.flags |= pose_flag_grounded;
        mark_sim_actor_pose_dirty(area, idx);
        area.spatial_dirty = true;
        sync_live_object_position(area.actor_handles[idx], pose.position, pose.yaw, glm::vec3{0.0f});
    }
}

bool register_area_nav_actors(AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> actor_indices,
    std::span<nav::NavStatus> results)
{
    std::fill(results.begin(), results.end(), nav::NavStatus::rejected);
    if (!nav.initialized || actor_indices.size() != results.size()) { return false; }
    // Resolve and commit in order: an earlier row can occupy the next origin.
    for (size_t i = 0; i < actor_indices.size(); ++i) {
        const uint32_t idx = actor_indices[i];
        if (idx >= area.poses.size() || area.routes[idx].nav_agent != sim_invalid_slot) { continue; }
        const auto& pose = area.poses[idx];
        const AreaLocationRequest request{area.actor_handles[idx], pose.position, (pose.flags & pose_flag_dead) != 0};
        AreaSafeLocation location;
        find_safe_actor_locations(area, nav, {&request, 1}, {&location, 1}, true);
        results[i] = location.status;
        if (location.valid()) { install_area_nav_actors(area, nav, {&idx, 1}, {&location, 1}); }
    }
    return true;
}

bool complete_area_actions(AreaSimState& area, AreaNavigationState& nav,
    std::span<const gameplay::ActionMovementStatus> movement,
    std::span<gameplay::ActorActionResult> results, float pickup_reach)
{
    if (area.actions.size() != area.poses.size() || area.actions.size() != area.routes.size()
        || (nav.initialized && nav.surfaces.empty())) { return false; }
    const nav::NavWorldState empty_world;
    const auto& ground = nav.initialized ? nav.surfaces.front() : empty_world;
    if (!gameplay::complete_actor_actions(area.area_handle, ground, pickup_reach,
            area.actions, movement, results)) { return false; }
    for (uint32_t i = 0; i < area.actions.size(); ++i) {
        const auto& action = area.actions[i];
        // Stop on the transfer tick, before walking over a placed item.
        const bool placed = action.drop_at_point && results[i].changed;
        const bool casting = action.phase == gameplay::ActionPhase::casting && !action.elapsed_ticks;
        if (!placed && !casting && (action.elapsed_ticks != 0 || !gameplay::item_action_pose(action))) { continue; }
        mark_sim_actor_pose_dirty(area, i);
        auto& pose = area.poses[i];
        cancel_area_routes(area, nav, {&i, 1});
        pose.locomotion = locomotion_idle;
        pose.speed = 0.0f;
        pose.flags &= ~pose_flag_moving;
        auto& components = kernel::objects().components();
        components.set_velocity(action.actor, glm::vec3{0.0f});
        if (placed || casting || (action.phase == gameplay::ActionPhase::grabbing && (action.kind == gameplay::ActionKind::pickup || action.drop_at_point))) {
            const glm::vec2 delta{action.destination - pose.position};
            if (glm::dot(delta, delta) > 1.0e-6f) {
                pose.yaw = std::atan2(delta.y, delta.x);
                components.set_orientation(action.actor, glm::vec3{glm::normalize(delta), 0.0f});
            }
        }
    }
    return true;
}

void cancel_area_routes(AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> actor_indices)
{
    for (const auto idx : actor_indices) {
        if (idx >= area.routes.size()) { continue; }
        clear_actor_route(area, nav, idx);
        remove_pending_path(nav, area.actor_handles[idx]);
    }
}

bool release_area_nav_actors(AreaSimState& area, AreaNavigationState& nav,
    std::span<const uint32_t> actor_indices)
{
    if (!nav.initialized) {
        return false;
    }
    for (const uint32_t idx : actor_indices) {
        if (idx >= area.routes.size() || area.routes[idx].nav_agent == sim_invalid_slot) {
            continue;
        }
        auto& route = area.routes[idx];
        nav::release_nav_agents(actor_nav_world(nav, route.surface), {&route.nav_agent, 1});
        route.surface = 0;
        area.routes[idx].nav_agent = sim_invalid_slot;
        area.poses[idx].collision_radius = 0;
    }
    cancel_area_routes(area, nav, actor_indices);
    return true;
}

void refresh_area_actor_dimensions(AreaSimState& area, AreaNavigationState& nav)
{
    if (kernel::services().mode() != kernel::ServiceMode::game || !kernel::services().generation()) { return; }
    auto& objects = kernel::objects();
    auto& components = objects.components();
    if (area.dimension_revision == components.dimension_revision()) { return; }

    area.dimensions.resize(area.actor_handles.size());
    std::vector<uint8_t> changed;
    for (uint32_t i = 0; i < area.actor_handles.size(); ++i) {
        const auto actor = area.actor_handles[i];
        const auto prior = area.dimensions[i];
        const auto next = actor_dimensions(actor);
        if (prior.scale == next.scale && prior.appearance == next.appearance) { continue; }
        auto& route = area.routes[i];
        if (nav.initialized && route.nav_agent != sim_invalid_slot) {
            const auto& pose = area.poses[i];
            const AreaLocationRequest request{actor, pose.position, (pose.flags & pose_flag_dead) != 0};
            AreaSafeLocation location;
            find_safe_actor_locations(area, nav, {&request, 1}, {&location, 1}, true);

            // A nearest point on a wider mesh may lie across a wall or on
            // another floor. A displacement must also be legal on the old mesh.
            bool fits = location.valid();
            if (fits && horizontal_distance_squared(location.position, pose.position) <= 1.0e-8f) {
                // Each erosion class resamples the floor independently.
                fits = std::abs(location.position.z - pose.position.z) <= nav.config.cell_height;
            } else if (fits) {
                auto& old_world = actor_nav_world(nav, route.surface);
                const nav::NavAgentMotionInput motion{route.nav_agent, pose.position, location.position - pose.position};
                nav::NavAgentMotionResult moved;
                nav::move_nav_agents(old_world, {&motion, 1}, {&moved, 1});
                nav::invalidate_nav_agent_polygons(old_world, {&route.nav_agent, 1});
                fits = (moved.status == nav::NavStatus::ok || moved.status == nav::NavStatus::clamped)
                    && horizontal_distance_squared(moved.position, location.position) <= 1.0e-6f
                    && std::abs(moved.position.z - location.position.z) <= nav.config.cell_height;
            }
            if (!fits) {
                LOG_F(WARNING, "[sim/navigation] actor {} cannot resize to ({}, {}, {}) at ({}, {}, {}), landing status {} at ({}, {}, {})",
                    actor.to_ull(), next.scale.x, next.scale.y, next.scale.z, pose.position.x, pose.position.y, pose.position.z,
                    static_cast<unsigned>(location.status), location.position.x, location.position.y, location.position.z);
                release_area_nav_locations(nav, {&location, 1});
                components.set_scale(actor, prior.scale);
                continue;
            }

            if (route.surface == location.surface && location.position == pose.position) {
                // The current corridor and polygon are still valid. The body
                // and combat dimensions can change inside a clearance class.
                release_area_nav_locations(nav, {&location, 1});
                area.poses[i].collision_radius = location.collision_radius;
                area.dimensions[i] = next;
                mark_sim_actor_pose_dirty(area, i);
                area.spatial_dirty = true;
            } else {
                // Preserve FIFO order for pending requests. Installed paths
                // need new polygon references after a surface switch.
                if (route.flags & route_flag_active) { enqueue_pending_path(nav, actor, route.destination); }
                clear_actor_route(area, nav, i);
                nav::release_nav_agents(actor_nav_world(nav, route.surface), {&route.nav_agent, 1});
                route.nav_agent = sim_invalid_slot;
                install_area_nav_actors(area, nav, {&i, 1}, {&location, 1});
            }
        } else {
            area.dimensions[i] = next;
            mark_sim_actor_pose_dirty(area, i);
        }
        if (changed.empty()) { changed.resize(area.actor_handles.size()); }
        changed[i] = 1;
    }
    area.dimension_revision = components.dimension_revision();
    if (changed.empty()) { return; }

    // The combat policy accepts live creatures and handles. Keep all
    // component/handle lookups on the resize path, outside movement.
    std::vector<uint32_t> indices;
    std::vector<const Creature*> attackers;
    std::vector<ObjectHandle> targets;
    for (uint32_t i = 0; i < area.actions.size(); ++i) {
        const auto& action = area.actions[i];
        const auto attack_target = action.kind == gameplay::ActionKind::attack ? action.target : action.previous.target;
        if (attack_target == ObjectHandle{} || (action.kind == gameplay::ActionKind::attack && action.phase == gameplay::ActionPhase::finished)) { continue; }
        const auto target = area.actor_index_by_handle.find(attack_target.to_ull());
        if (!changed[i] && (target == area.actor_index_by_handle.end() || !changed[target->second])) { continue; }
        indices.push_back(i);
        attackers.push_back(objects.get<Creature>(area.actor_handles[i]));
        targets.push_back(attack_target);
    }
    if (indices.empty()) { return; }
    std::vector<float> ranges(indices.size());
    if (combat::resolve_attack_ranges(attackers, ranges, 2.5f, targets)) {
        for (size_t k = 0; k < indices.size(); ++k) {
            auto& action = area.actions[indices[k]];
            if (action.kind == gameplay::ActionKind::attack) {
                action.ability_range = ranges[k];
            } else {
                action.previous.attack_range = ranges[k];
            }
        }
    }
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
                for (size_t j = 0; j < area.poses.size(); ++j) {
                    const auto& pose = area.poses[j];
                    const float radius = std::max(pose.collision_radius, nav.clearances[area.routes[j].surface].radius);
                    if (overlaps_expanded_bounds_xy(pose.position, door.bounds_min, door.bounds_max, radius)) {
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

    // Each surface borrows the same source but has its own obstacle state.
    // Roll earlier builds back if a later clearance fails to rebuild.
    for (size_t slot = 0; slot < nav.surfaces.size(); ++slot) {
        nav::NavTileRebuildStats rebuilt;
        auto& world = actor_nav_world(nav, static_cast<uint16_t>(slot));
        if (nav::rebuild_nav_tiles(world, *nav.source, changes, nav.rebuilt_tile_keys_scratch, rebuilt) != nav::NavStatus::ok) {
            for (auto& change : changes) {
                change.active = nav.obstacle_active[change.obstacle_state];
            }
            for (size_t prior = 0; prior < slot; ++prior) {
                auto& previous = actor_nav_world(nav, static_cast<uint16_t>(prior));
                if (nav::rebuild_nav_tiles(previous, *nav.source, changes, nav.rebuilt_tile_keys_scratch, rebuilt) != nav::NavStatus::ok) {
                    nav.initialized = false;
                    return false;
                }
            }
            for (const size_t req_idx : accepted_request_indices) {
                results[req_idx] = Status::unavailable;
            }
            return true;
        }
        stats.rebuilt_tile_count += rebuilt.rebuilt_tile_count;
        stats.door_rebuild_nanoseconds += rebuilt.total_nanoseconds;
        invalidate_and_requeue_routes(area, nav, static_cast<uint16_t>(slot),
            {nav.rebuilt_tile_keys_scratch.data(), rebuilt.rebuilt_tile_count}, stats);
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

    refresh_area_actor_dimensions(area, nav);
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
            cancel_area_routes(area, nav, {&idx, 1});
        } else if (move.kind == gameplay::ActionMovementKind::move_to) {
            if (!finite_vec3(move.destination)) {
                cancel_area_routes(area, nav, {&idx, 1});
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
        cancel_area_routes(area, nav, {&input.actor_index, 1});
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
        stats.path_requests_run = path_requests.size();
        for_surface_runs(area, nav, path_actor_indices, [&](auto& world, size_t begin, size_t end) {
            nav::find_nav_paths(world, std::span{path_requests}.subspan(begin, end - begin), nav.batch_corners_scratch,
                nav.batch_route_arena_scratch, std::span{path_results}.subspan(begin, end - begin));
            for (size_t k = begin; k < end; ++k) {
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
        });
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
        move_area_actors(area, nav, motion_actor_indices, direct_active, motion_inputs, motion_results);

        for (size_t k = 0; k < motion_actor_indices.size(); ++k) {
            const uint32_t idx = motion_actor_indices[k];
            auto& pose = area.poses[idx];
            auto& route = area.routes[idx];
            const auto& moved = motion_results[k];

            if ((moved.status != nav::NavStatus::ok && moved.status != nav::NavStatus::clamped)
                || (motion_inputs[k].desired_displacement.x == 0.0f && motion_inputs[k].desired_displacement.y == 0.0f)) {
                ++stats.blocked_actors;
                if (pose.speed != 0 || (pose.flags & pose_flag_moving)) {
                    mark_sim_actor_pose_dirty(area, idx);
                    sync_live_object_position(area.actor_handles[idx], pose.position, pose.yaw, glm::vec3{0.0f});
                }
                pose.locomotion = locomotion_idle;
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
            for (size_t k = 0; k < valid_crossers.size(); ++k) {
                const uint32_t idx = valid_crossers[k].actor_index;
                auto& world = actor_nav_world(nav, area.routes[idx].surface);
                nav::NavAgentRegistrationResult res;
                nav::register_nav_agents(world, {&reloc_inputs[k], 1}, {&res, 1});
                if (res.status != nav::NavStatus::ok && res.status != nav::NavStatus::clamped) {
                    failed_this_tick[idx] = 1;
                    ++stats.path_failures;
                    continue;
                }
                if (landing_blocker(area, area.poses[idx], res.position, nav.agent_height, area.dimensions[idx].scale.z) != sim_invalid_slot) {
                    nav::release_nav_agents(world, {&res.agent, 1});
                    enqueue_pending_path(nav, area.actor_handles[idx], valid_crossers[k].destination);
                    ++stats.blocked_actors;
                    continue;
                }
                if (area.routes[idx].nav_agent != sim_invalid_slot) {
                    nav::release_nav_agents(world, {&area.routes[idx].nav_agent, 1});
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
