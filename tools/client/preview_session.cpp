#include "preview_session.hpp"

#include "area_navigation.hpp"
#include "object_edits.hpp"

#include <nw/formats/StaticTwoDA.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/ModelCache.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/nav/NavGeometry.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/nav/NavWorld.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaSpatialIndex.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_world.hpp>
#include <nw/server/world.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace nw::toolset {
namespace {

struct EquipmentAnimationTiming {
    float duration = 0.0f;
    float draw_marker = -1.0f;
};

struct CreatureActionAnimationTimings {
    float pickup_duration = 0.0f;
    std::array<EquipmentAnimationTiming, 2> hands;
};

bool resolve_creature_action_animation_timings(std::span<const ObjectHandle> actors,
    std::span<CreatureActionAnimationTimings> timings)
{
    std::fill(timings.begin(), timings.end(), CreatureActionAnimationTimings{});
    if (actors.size() != timings.size()) { return false; }
    std::vector<CreatureModelSelection> selections;
    std::vector<size_t> indices;
    for (size_t index = 0; index < actors.size(); ++index) {
        const auto actor = actors[index];
        const auto* visual = actor.type == ObjectType::creature && kernel::objects().valid(actor)
            ? kernel::objects().components().find_visual(actor)
            : nullptr;
        if (!visual) { continue; }
        selections.push_back({visual->appearance, visual->body_variant});
        indices.push_back(index);
    }
    std::vector<CreatureModelDisplay> displays(selections.size());
    for (size_t begin = 0; begin < selections.size(); begin += 4096) {
        const size_t count = std::min(size_t{4096}, selections.size() - begin);
        String error;
        if (!kernel::runtime().profile_creature_models(std::span{selections}.subspan(begin, count),
                std::span{displays}.subspan(begin, count), error)) {
            LOG_F(WARNING, "Creature action model projection failed: {}", error);
        }
    }
    for (size_t row = 0; row < displays.size(); ++row) {
        if (!displays[row].valid()) { continue; }
        const size_t index = indices[row];
        std::optional<std::string> resource;
        for (const auto& candidate : displays[row].models) {
            if (kernel::resman().contains({Resref{candidate}, ResourceType::mdl})) {
                resource = candidate;
                break;
            }
        }
        if (!resource) { continue; }
        auto* mdl = kernel::models().load(*resource);
        if (!mdl) { continue; }
        constexpr std::array names{"getlow", "drwright", "drwleft"};
        for (size_t animation = 0; animation < names.size(); ++animation) {
            for (auto* source = mdl; source; source = source->model.supermodel.get()) {
                const auto* clip = source->model.find_animation(names[animation]);
                if (!clip) { continue; }
                if (!std::isfinite(clip->length) || clip->length <= 0.0f) { break; }
                if (animation == 0) {
                    timings[index].pickup_duration = clip->length;
                } else {
                    auto& hand = timings[index].hands[animation - 1];
                    hand.duration = clip->length;
                    for (const auto& event : clip->events) {
                        if (event.name == "draw_weapon" && std::isfinite(event.time)
                            && event.time >= 0.0f && event.time <= clip->length
                            && (hand.draw_marker < 0.0f || event.time < hand.draw_marker)) {
                            hand.draw_marker = event.time;
                        }
                    }
                }
                break;
            }
        }
        kernel::models().release(*resource);
    }
    return true;
}

constexpr double fixed_step_seconds = 1.0 / gameplay::action_ticks_per_second;
constexpr double maximum_frame_seconds = 0.1;
constexpr size_t maximum_catchup_ticks = 6;
constexpr float fallback_walk_rate = 2.0f;
constexpr float pickup_reach = 1.0f;
constexpr float movement_axis_epsilon = 1.0e-5f;
constexpr float turn_radians_per_second = 2.5f;
constexpr float look_radians_per_second = 2.5f;
constexpr float zoom_units_per_second = 8.0f;
constexpr float zoom_units_per_wheel_step = 1.25f;
constexpr float minimum_camera_pitch = -1.45f;
constexpr float maximum_camera_pitch = -0.05f;
constexpr float minimum_camera_distance = 2.0f;
constexpr float maximum_camera_distance = 40.0f;
constexpr uint32_t edge_input_flags = preview_input_click_target
    | preview_input_cancel | preview_input_click_door | preview_input_item_action;

bool finite(const glm::vec2& value)
{
    return std::isfinite(value.x) && std::isfinite(value.y);
}

bool finite(const glm::vec3& value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

float horizontal_distance_squared(const glm::vec3& lhs, const glm::vec3& rhs)
{
    const glm::vec2 delta{lhs.x - rhs.x, lhs.y - rhs.y};
    return glm::dot(delta, delta);
}

bool valid_camera(const PreviewCameraState& camera)
{
    return finite(camera.focus)
        && std::isfinite(camera.yaw)
        && std::isfinite(camera.pitch)
        && std::isfinite(camera.distance)
        && camera.distance > 0.0f;
}

float resolve_walk_rate(ObjectHandle actor, bool& fallback, bool& disabled)
{
    fallback = false;
    disabled = false;
    if (const auto* spatial
        = kernel::objects().components().find_spatial(actor)) {
        if (spatial->movement_rate == 0.0f) {
            disabled = true;
            return 0.0f;
        }
        if (spatial->movement_rate > 0.0f) {
            return spatial->movement_rate;
        }
    }

    fallback = true;
    return fallback_walk_rate;
}

glm::vec2 clamped_movement_axis(glm::vec2 axis)
{
    axis = glm::clamp(axis, glm::vec2{-1.0f}, glm::vec2{1.0f});
    const float length_squared = glm::dot(axis, axis);
    return length_squared > 1.0f ? axis / std::sqrt(length_squared) : axis;
}

glm::vec3 horizontal_facing(glm::vec3 facing)
{
    facing.z = 0.0f;
    const float facing_length_squared = glm::dot(facing, facing);
    return facing_length_squared > movement_axis_epsilon
        ? facing / std::sqrt(facing_length_squared)
        : glm::vec3{1.0f, 0.0f, 0.0f};
}

PreviewActorLocomotion to_preview_locomotion(uint16_t locomotion) noexcept
{
    switch (locomotion) {
    case server::locomotion_walking_forward:
        return PreviewActorLocomotion::walking_forward;
    case server::locomotion_walking_backward:
        return PreviewActorLocomotion::walking_backward;
    case server::locomotion_strafing_left:
        return PreviewActorLocomotion::strafing_left;
    case server::locomotion_strafing_right:
        return PreviewActorLocomotion::strafing_right;
    case server::locomotion_turning_left:
        return PreviewActorLocomotion::turning_left;
    case server::locomotion_turning_right:
        return PreviewActorLocomotion::turning_right;
    default:
        return PreviewActorLocomotion::idle;
    }
}

PreviewDoorState to_preview_door_state(nav::NavDoorState state) noexcept
{
    switch (state) {
    case nav::NavDoorState::open1:
        return PreviewDoorState::open1;
    case nav::NavDoorState::open2:
        return PreviewDoorState::open2;
    case nav::NavDoorState::closed:
    default:
        return PreviewDoorState::closed;
    }
}

bool build_projected_door_links(nav::NavAreaBuildSource& source,
    Vector<nav::NavDoorObstacleRow>& doors,
    std::span<const uint8_t> authored_active,
    const nav::NavTileBuildConfig& config)
{
    source.door_links.clear();
    if (doors.empty()) return true;

    Vector<uint8_t> projection_active{
        authored_active.begin(), authored_active.end()};
    Vector<nav::NavAgentRegistrationInput> projection_inputs;
    Vector<uint32_t> projection_doors;
    projection_inputs.reserve(doors.size() * 2);
    projection_doors.reserve(doors.size());
    const float eroded_radius
        = static_cast<float>(config.erosion_cells) * config.cell_size;
    for (size_t door_index = 0; door_index < doors.size(); ++door_index) {
        auto& door = doors[door_index];
        if (door.closed_obstacle_state >= projection_active.size()
            || door.open1_obstacle_state >= projection_active.size()
            || door.open2_obstacle_state >= projection_active.size()
            || !finite(door.position) || !finite(door.normal)
            || !std::isfinite(door.closed_half_depth)
            || door.closed_half_depth <= 0.0f) {
            continue;
        }
        projection_active[door.closed_obstacle_state] = 0;
        projection_active[door.open1_obstacle_state] = 0;
        projection_active[door.open2_obstacle_state] = 0;
        const float offset
            = door.closed_half_depth + eroded_radius + config.cell_size;
        projection_inputs.push_back(
            {door.position - door.normal * offset});
        projection_inputs.push_back(
            {door.position + door.normal * offset});
        projection_doors.push_back(static_cast<uint32_t>(door_index));
    }
    if (projection_inputs.empty()) return true;

    nav::NavWorldState projection_world;
    nav::NavTiledWorldBuildStats build_stats;
    if (nav::build_tiled_nav_world(source, projection_active, config,
            projection_world, build_stats)
        != nav::NavStatus::ok) {
        return false;
    }
    Vector<nav::NavAgentRegistrationResult> projected(
        projection_inputs.size());
    nav::register_nav_agents(
        projection_world, projection_inputs, projected);
    source.door_links.reserve(projection_doors.size() * 2);
    for (size_t row = 0; row < projection_doors.size(); ++row) {
        auto& door = doors[projection_doors[row]];
        const auto& side0 = projected[row * 2];
        const auto& side1 = projected[row * 2 + 1];
        door.approach_valid[0] = static_cast<uint8_t>(
            side0.status == nav::NavStatus::ok
            || side0.status == nav::NavStatus::clamped);
        door.approach_valid[1] = static_cast<uint8_t>(
            side1.status == nav::NavStatus::ok
            || side1.status == nav::NavStatus::clamped);
        if (door.approach_valid[0]) {
            door.approach_positions[0] = side0.position;
        }
        if (door.approach_valid[1]) {
            door.approach_positions[1] = side1.position;
        }
        if (!door.approach_valid[0] || !door.approach_valid[1]) continue;
        source.door_links.push_back({
            .start = side0.position,
            .end = side1.position,
            .radius = config.cell_size,
            .door_index = door.door_index,
            .side = 0,
        });
        source.door_links.push_back({
            .start = side1.position,
            .end = side0.position,
            .radius = config.cell_size,
            .door_index = door.door_index,
            .side = 1,
        });
    }
    return true;
}

bool valid_item_request(const PreviewItemRequest& request) noexcept
{
    if (request.item.type != ObjectType::item
        || (request.action > PreviewItemAction::drop && request.action != PreviewItemAction::move_inventory)
        || ((request.action == PreviewItemAction::equip || request.action == PreviewItemAction::unequip)
            && (request.slot < 0 || request.slot >= 18))) { return false; }
    const auto& cell = request.inventory_cell;
    const bool automatic = cell.page == -1 && cell.row == -1 && cell.col == -1;
    const bool explicit_cell = cell.page >= 0 && cell.page < UINT8_MAX && cell.row >= 0
        && cell.row < Inventory::max_rows && cell.col >= 0 && cell.col < Inventory::max_columns;
    if (request.action == PreviewItemAction::move_inventory) { return explicit_cell; }
    return automatic || (request.action == PreviewItemAction::unequip && explicit_cell);
}

} // namespace

bool valid_preview_pointer_action(const PreviewInputSample& sample) noexcept
{
    const auto actions = sample.flags & (preview_input_click_target | preview_input_click_door | preview_input_item_action);
    if ((sample.flags & ~edge_input_flags) != 0 || (actions & (actions - 1u)) != 0) { return false; }
    if ((sample.flags & preview_input_click_target) != 0 && !finite(sample.click_target)) { return false; }
    if ((sample.flags & preview_input_click_door) != 0
        && (sample.door_index == UINT32_MAX || !finite(sample.door_bounds_min) || !finite(sample.door_bounds_max)
            || glm::any(glm::greaterThan(sample.door_bounds_min, sample.door_bounds_max)))) { return false; }
    if ((sample.flags & preview_input_item_action) != 0 && !valid_item_request(sample.item_action)) { return false; }
    return true;
}

void clear_preview_pointer_action(PreviewInputSample& sample) noexcept
{
    sample.flags &= ~(preview_input_click_target | preview_input_click_door | preview_input_item_action);
}

bool set_preview_item_action(PreviewInputSample& sample, PreviewItemRequest request) noexcept
{
    clear_preview_pointer_action(sample);
    if (!valid_item_request(request)) { return false; }
    sample.item_action = request;
    sample.flags |= preview_input_item_action;
    return true;
}

bool set_preview_click_target(
    PreviewInputSample& sample,
    const glm::vec3& target) noexcept
{
    clear_preview_pointer_action(sample);
    if (!finite(target)) return false;

    sample.click_target = target;
    sample.door_bounds_min = {};
    sample.door_bounds_max = {};
    sample.door_index = UINT32_MAX;
    sample.flags |= preview_input_click_target;
    return true;
}

bool set_preview_click_door(
    PreviewInputSample& sample,
    uint32_t door_index,
    const glm::vec3& bounds_min,
    const glm::vec3& bounds_max) noexcept
{
    clear_preview_pointer_action(sample);
    if (door_index == UINT32_MAX
        || !finite(bounds_min)
        || !finite(bounds_max)
        || glm::any(glm::greaterThan(bounds_min, bounds_max))) {
        return false;
    }

    sample.click_target = {};
    sample.door_bounds_min = bounds_min;
    sample.door_bounds_max = bounds_max;
    sample.door_index = door_index;
    sample.flags |= preview_input_click_door;
    return true;
}

struct ToolsetPreviewSession::Impl {
    // In-process authoritative simulation state shared with rollnw-server
    // (Resolved Decision #4: zero-latency local preview backed by SimWorld +
    // AreaNavigationState, keeping the --mode preview loopback seam clean).
    server::World sim_world_meta;
    server::SimWorld sim;
    server::AreaInstanceId sim_area_id{};
    server::AreaNavigationState sim_nav;

    Vector<ObjectHandle> door_handles;
    Vector<PreviewDoorVisualState> door_visual_states;
    Vector<glm::vec3> debug_route_corners;
    Vector<nav::NavDebugTriangle> navigation_debug_triangles;
    Vector<glm::vec3> door_probe_corners;
    nav::NavRouteArena door_probe_arena;

    ObjectHandle area{};
    ObjectHandle actor{};
    ObjectHandle item_area{};
    Vector<ObjectHandle> authored_items;
    Vector<ObjectHandle> ground_items;
    uint64_t service_generation = 0;
    uint64_t item_revision = 0;

    uint32_t route_action_door = UINT32_MAX;
    uint8_t route_action_side = 0;
    glm::vec3 route_action_bounds_min{0.0f};
    glm::vec3 route_action_bounds_max{0.0f};

    ObjectSpatialState spatial;
    PreviewCameraState camera;
    PreviewActorLocomotion locomotion = PreviewActorLocomotion::idle;
    glm::vec3 debug_requested_target{0.0f};
    uint32_t debug_active_route_corner = 0;
    float walk_rate = 0.0f;
    float clearance = 0.0f;
    float radius_class = 0.0f;
    nav::NavStatus debug_path_status = nav::NavStatus::rejected;
    uint64_t debug_revision = 0;
    bool active = false;
    bool navigation_debug_enabled = false;
    bool debug_has_requested_target = false;

    ~Impl() { clear(); }

    void clear() noexcept
    {
        if (sim_nav.initialized) {
            if (auto* sim_area = server::find_sim_area(sim, sim_area_id)) {
                if (!sim_area->actor_handles.empty()) {
                    const std::array<uint32_t, 1> actor_indices{0};
                    server::release_area_nav_actors(*sim_area, sim_nav, actor_indices);
                }
            }
        }
        sim_nav = server::AreaNavigationState{};
        sim = server::SimWorld{};
        sim_world_meta = server::World{};
        sim_area_id = server::AreaInstanceId{};

        if (service_generation == kernel::services().generation()) {
            if (auto* item_area_obj = kernel::objects().get<Area>(item_area)) {
                // Area destruction releases its rows; clear explicitly destroys
                // the objects referenced by those native owning containers.
                item_area_obj->clear();
                kernel::objects().destroy(item_area);
            }
            if (actor.type != ObjectType::invalid && kernel::objects().valid(actor)) {
                kernel::objects().destroy(actor);
            }
        }
        item_area = ObjectHandle{};
        authored_items.clear();
        ground_items.clear();
        service_generation = 0;
        item_revision = 0;
        debug_route_corners.clear();
        navigation_debug_triangles.clear();
        door_probe_corners.clear();
        door_probe_arena.clear();
        door_handles.clear();
        door_visual_states.clear();
        area = ObjectHandle{};
        actor = ObjectHandle{};
        route_action_door = UINT32_MAX;
        route_action_side = 0;
        route_action_bounds_min = {};
        route_action_bounds_max = {};
        spatial = ObjectSpatialState{};
        camera = PreviewCameraState{};
        locomotion = PreviewActorLocomotion::idle;
        debug_requested_target = {};
        debug_active_route_corner = 0;
        walk_rate = 0.0f;
        clearance = 0.0f;
        radius_class = 0.0f;
        debug_path_status = nav::NavStatus::rejected;
        debug_revision = 0;
        active = false;
        navigation_debug_enabled = false;
        debug_has_requested_target = false;
    }
};

ToolsetPreviewSession::ToolsetPreviewSession()
    : impl_{std::make_unique<Impl>()}
{
}

ToolsetPreviewSession::~ToolsetPreviewSession()
{
    stop_toolset_preview(*this);
}

ToolsetPreviewSession::ToolsetPreviewSession(ToolsetPreviewSession&&) noexcept = default;
ToolsetPreviewSession& ToolsetPreviewSession::operator=(ToolsetPreviewSession&&) noexcept = default;

bool ToolsetPreviewSession::active() const noexcept
{
    return impl_ && impl_->active;
}

ObjectHandle ToolsetPreviewSession::actor() const noexcept
{
    return impl_ ? impl_->actor : ObjectHandle{};
}

const PreviewCameraState& ToolsetPreviewSession::camera() const noexcept
{
    static const PreviewCameraState empty;
    return impl_ ? impl_->camera : empty;
}

PreviewFixedStepStats build_preview_tick_samples(
    PreviewFixedStepState& state,
    double elapsed_seconds,
    const PreviewInputSample& frame_sample,
    std::span<PreviewInputSample> output)
{
    PreviewFixedStepStats stats;
    if (!std::isfinite(elapsed_seconds) || elapsed_seconds < 0.0
        || !finite(frame_sample.move_axis)
        || !std::isfinite(frame_sample.turn_axis)
        || !finite(frame_sample.look_axis)
        || !std::isfinite(frame_sample.zoom_axis)
        || !std::isfinite(frame_sample.zoom_delta)
        || !valid_preview_pointer_action(frame_sample)) {
        stats.status = PreviewStatus::invalid_input;
        return stats;
    }

    const double accumulator = state.accumulator + std::min(elapsed_seconds, maximum_frame_seconds);
    const size_t available_ticks = static_cast<size_t>(accumulator / fixed_step_seconds);
    const size_t consumed_ticks = std::min(available_ticks, maximum_catchup_ticks);
    if (output.size() < consumed_ticks) {
        stats.status = PreviewStatus::output_full;
        return stats;
    }
    const size_t emitted_ticks = consumed_ticks;

    for (size_t index = 0; index < emitted_ticks; ++index) {
        output[index] = frame_sample;
        if (index > 0) {
            output[index].flags &= ~edge_input_flags;
            output[index].zoom_delta = 0.0f;
        }
    }

    double remainder = accumulator - static_cast<double>(consumed_ticks) * fixed_step_seconds;
    if (available_ticks > maximum_catchup_ticks) {
        stats.dropped_tick_count = available_ticks - maximum_catchup_ticks;
        remainder -= static_cast<double>(stats.dropped_tick_count) * fixed_step_seconds;
    }
    state.accumulator = std::max(0.0, remainder);
    stats.tick_count = emitted_ticks;
    return stats;
}

glm::vec2 preview_radial_deadzone(glm::vec2 axis, float deadzone) noexcept
{
    if (!finite(axis) || !std::isfinite(deadzone)
        || deadzone < 0.0f || deadzone >= 1.0f) {
        return {};
    }

    const float magnitude_squared = glm::dot(axis, axis);
    if (magnitude_squared <= deadzone * deadzone) return {};

    const float magnitude = std::sqrt(magnitude_squared);
    const float clamped_magnitude = std::min(magnitude, 1.0f);
    const float scaled_magnitude = (clamped_magnitude - deadzone) / (1.0f - deadzone);
    return axis * (scaled_magnitude / magnitude);
}

void stop_toolset_preview(ToolsetPreviewSession& session) noexcept
{
    if (!session.impl_) return;
    session.impl_->clear();
}

PreviewSessionStartResult start_toolset_preview(
    ToolsetPreviewSession& session,
    const PreviewSessionStartInput& input)
{
    if (!session.impl_) session.impl_ = std::make_unique<ToolsetPreviewSession::Impl>();
    stop_toolset_preview(session);
    PreviewSessionStartResult result;

    auto* area = input.area.type == ObjectType::area
        ? kernel::objects().get<Area>(input.area)
        : nullptr;
    const bool spawn_position_valid = input.spawn_source
            == PreviewSessionStartInput::SpawnSource::position
        && finite(input.spawn_position);
    const bool spawn_ray_valid = input.spawn_source
            == PreviewSessionStartInput::SpawnSource::navigation_ray
        && finite(input.spawn_ray.origin)
        && finite(input.spawn_ray.displacement)
        && glm::dot(input.spawn_ray.displacement, input.spawn_ray.displacement) > 1.0e-12f;
    if (!area || area->width <= 0 || area->height <= 0
        || input.actor.type != ResourceType::utc
        || !input.actor.valid()
        || !kernel::resman().contains(input.actor)
        || (!spawn_position_valid && !spawn_ray_valid)
        || !valid_camera(input.camera)) {
        result.diagnostic = "Preview area, actor, spawn target, or camera is invalid";
        return result;
    }

    glm::vec3 spawn_position
        = input.spawn_source == PreviewSessionStartInput::SpawnSource::position
        ? input.spawn_position
        : glm::vec3{0.0f};
    const glm::vec3 spawn_facing{
        std::cos(input.camera.yaw),
        std::sin(input.camera.yaw),
        0.0f,
    };
    const AreaObjectBlueprintPlacement placement{
        .resource = input.actor,
        .transform = {
            .position = spawn_position,
            .orientation = spawn_facing,
            .scale = {1.0f, 1.0f, 1.0f},
        },
    };
    auto loaded = load_area_object_blueprints(input.area,
        std::span<const AreaObjectBlueprintPlacement>{&placement, 1});
    if (!loaded.ok() || loaded.objects.size() != 1) {
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = loaded.diagnostic.empty()
            ? "Preview actor instantiation failed"
            : std::move(loaded.diagnostic);
        return result;
    }

    auto& state = *session.impl_;
    state.service_generation = kernel::services().generation();
    state.area = input.area;
    state.actor = loaded.objects[0];
    state.clearance = creature_navigation_clearance(state.actor, placement.transform.scale);
    if (state.clearance < 0.0f) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = "Preview actor appearance has no valid PERSPACE clearance";
        return result;
    }
    result.stats.actor_clearance = state.clearance;

    AreaNavigationSource navigation;
    if (!build_area_navigation_source(*area, navigation, result.diagnostic)) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::navigation_failed;
        return result;
    }
    result.stats.tile_count = navigation.tiles.tile_count;
    result.stats.authored_surface_triangle_count
        = navigation.geometry.surface_indices.size() / 3;
    result.stats.obstacle_triangle_count
        = navigation.geometry.obstacle_indices.size() / 3;

    nav::NavTileBuildConfig nav_config;
    const double erosion_cells = std::ceil(
        static_cast<double>(state.clearance)
        / static_cast<double>(nav_config.cell_size));
    if (!std::isfinite(erosion_cells) || erosion_cells < 1.0
        || erosion_cells > std::numeric_limits<uint16_t>::max()) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic
            = "Preview actor clearance is outside the navigation class range";
        return result;
    }
    nav_config.erosion_cells = static_cast<uint16_t>(erosion_cells);
    state.radius_class = static_cast<float>(nav_config.erosion_cells)
        * nav_config.cell_size;
    if (!build_projected_door_links(navigation.geometry, navigation.doors,
            navigation.obstacle_active, nav_config)) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::navigation_failed;
        result.diagnostic = "Door approach projection failed";
        return result;
    }

    state.door_handles.clear();
    state.door_handles.reserve(navigation.doors.size());
    state.door_visual_states.clear();
    state.door_visual_states.reserve(navigation.doors.size());
    std::vector<server::AreaNavDoorSpec> door_specs;
    door_specs.reserve(navigation.doors.size());
    for (const auto& door : navigation.doors) {
        state.door_handles.push_back(door.door);
        state.door_visual_states.push_back({
            .door = door.door,
            .state = to_preview_door_state(door.state),
        });
        door_specs.push_back(server::AreaNavDoorSpec{
            .door = door.door,
            .position = door.position,
            .normal = door.normal,
            .approach_positions = door.approach_positions,
            .approach_valid = door.approach_valid,
            .closed_obstacle_state = door.closed_obstacle_state,
            .open1_obstacle_state = door.open1_obstacle_state,
            .open2_obstacle_state = door.open2_obstacle_state,
            .initial_state = door.state,
        });
    }

    nav::NavTiledWorldBuildStats nav_stats;
    if (!server::initialize_area_navigation(state.sim_nav,
            std::move(navigation.geometry),
            std::move(navigation.obstacle_active),
            nav_config,
            door_specs,
            state.radius_class,
            &nav_stats)) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::navigation_failed;
        result.diagnostic = "Area Recast navigation construction failed";
        return result;
    }
    state.sim_nav.turn_radians_per_second = turn_radians_per_second;
    result.stats.navigation_payload_bytes = nav_stats.payload_bytes;
    result.stats.navigation_polygon_count = nav_stats.polygon_count;
    result.stats.rasterized_obstacle_triangle_count
        = nav_stats.rasterized_obstacle_triangle_count;

    state.debug_route_corners.reserve(nav::maximum_nav_path_corners);
    state.door_probe_corners.reserve(nav::maximum_nav_path_corners);
    state.door_probe_arena.polygons.reserve(nav::maximum_nav_path_polygons);
    state.door_probe_arena.tile_keys.reserve(nav::maximum_nav_path_polygons);
    state.door_probe_arena.traversals.reserve(nav::maximum_nav_path_corners);

    if (input.spawn_source
        == PreviewSessionStartInput::SpawnSource::navigation_ray) {
        std::array<nav::NavRayProjectionResult, 1> projected{};
        nav::project_nav_rays(state.sim_nav.nav_world,
            std::span<const nav::NavRayProjectionInput>{&input.spawn_ray, 1},
            projected);
        if (projected[0].status != nav::NavStatus::ok) {
            stop_toolset_preview(session);
            result.status = PreviewStatus::navigation_failed;
            result.diagnostic
                = "Preview placement ray did not hit walkable navigation geometry";
            return result;
        }
        spawn_position = projected[0].position;
    }

    // Only participating objects are cloned. The detached Area is their native
    // lifetime owner; navigation continues to use the authored geometry snapshot.
    auto* item_area = kernel::objects().make<Area>();
    if (!item_area) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = "Preview item world could not be allocated";
        return result;
    }
    state.item_area = item_area->handle();
    item_area->width = area->width;
    item_area->height = area->height;
    item_area->creatures.push_back(kernel::objects().get<Creature>(state.actor));
    item_area->items.reserve(area->items.size());
    state.authored_items.reserve(area->items.size());
    state.ground_items.reserve(area->items.size());
    for (const auto* source : area->items) {
        nlohmann::json archive;
        if (!source || !object_to_component_propset_json(source, archive, &kernel::runtime(), SerializationProfile::instance)) {
            stop_toolset_preview(session);
            result.status = PreviewStatus::actor_failed;
            result.diagnostic = "Preview item snapshot failed";
            return result;
        }
        auto* clone = kernel::objects().load_instance<Item>(archive);
        if (!clone) {
            stop_toolset_preview(session);
            result.status = PreviewStatus::actor_failed;
            result.diagnostic = "Preview item instantiation failed";
            return result;
        }
        item_area->items.push_back(clone);
        if (!kernel::objects().components().set_area(clone->handle(), state.item_area.id)) {
            stop_toolset_preview(session);
            result.status = PreviewStatus::actor_failed;
            result.diagnostic = "Preview item spatial initialization failed";
            return result;
        }
        state.authored_items.push_back(source->handle());
        state.ground_items.push_back(clone->handle());
    }
    if (!kernel::objects().components().set_area(state.actor, state.item_area.id)) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = "Preview actor ownership initialization failed";
        return result;
    }

    // Mount the detached preview area inside an in-process SimWorld.
    state.sim_world_meta = server::World{};
    if (!server::initialize_world(state.sim_world_meta, 1, 1)
        || !server::initialize_sim_world(state.sim, state.sim_world_meta,
            server::RunMode::preview_game, 0x50524556u, 0, 1)) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = "Preview simulation world initialization failed";
        return result;
    }
    const std::array<server::SimAreaRegistration, 1> area_regs{
        server::SimAreaRegistration{.area_handle = state.item_area},
    };
    std::array<server::AreaInstanceId, 1> area_ids{};
    std::array<server::Status, 1> area_statuses{};
    if (!server::register_sim_areas(state.sim, area_regs, area_ids, area_statuses)
        || area_statuses[0] != server::Status::ok) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = "Preview simulation area registration failed";
        return result;
    }
    state.sim_area_id = area_ids[0];
    auto* sim_area = server::find_sim_area(state.sim, state.sim_area_id);
    if (!sim_area) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = "Preview simulation area lookup failed";
        return result;
    }

    const float spawn_yaw = std::atan2(spawn_facing.y, spawn_facing.x);
    const std::array<server::SimActorSpawn, 1> spawn_reqs{
        server::SimActorSpawn{
            .area = state.sim_area_id,
            .actor = state.actor,
            .position = spawn_position,
            .yaw = spawn_yaw,
        },
    };
    std::array<uint32_t, 1> spawn_indices{};
    std::array<server::Status, 1> spawn_statuses{};
    if (!server::spawn_sim_actors(state.sim, spawn_reqs, spawn_indices, spawn_statuses)
        || spawn_statuses[0] != server::Status::ok) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = "Preview actor simulation spawn failed";
        return result;
    }

    std::array<nav::NavStatus, 1> reg_statuses{};
    if (!server::register_area_nav_actors(*sim_area, state.sim_nav, spawn_indices, reg_statuses)
        || (reg_statuses[0] != nav::NavStatus::ok && reg_statuses[0] != nav::NavStatus::clamped)) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = "Preview actor could not be placed on reachable geometry";
        return result;
    }

    auto* spatial = kernel::objects().components().find_spatial(state.actor);
    if (!spatial) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = "Preview actor spatial initialization failed";
        return result;
    }
    state.spatial = *spatial;
    state.camera = input.camera;
    state.camera.focus = state.spatial.position;
    state.camera.pitch = std::clamp(state.camera.pitch, minimum_camera_pitch, maximum_camera_pitch);
    state.camera.distance = std::clamp(
        state.camera.distance, minimum_camera_distance, maximum_camera_distance);
    state.walk_rate = resolve_walk_rate(
        state.actor, result.stats.walk_rate_fallback, result.stats.movement_disabled);
    result.stats.walk_rate = state.walk_rate;
    state.sim_nav.default_walk_rate = state.walk_rate;
    if (!state.sim_nav.actor_walk_rates.empty()) {
        state.sim_nav.actor_walk_rates[0] = state.walk_rate;
    }

    state.item_revision = 1;
    auto& action = sim_area->actions[0];
    action.actor = state.actor;
    CreatureActionAnimationTimings timings;
    resolve_creature_action_animation_timings({&state.actor, 1}, {&timings, 1});
    const auto ticks = [](float seconds) {
        const double value = std::ceil(static_cast<double>(seconds) * gameplay::action_ticks_per_second);
        return std::isfinite(value) && value > 0.0 && value <= UINT32_MAX ? static_cast<uint32_t>(value) : 0u;
    };
    action.pickup_ticks = ticks(timings.pickup_duration);
    for (size_t hand = 0; hand < timings.hands.size(); ++hand) {
        const auto& source = timings.hands[hand];
        auto& target = action.hand_timings[hand];
        target.duration_ticks = ticks(source.duration);
        if (target.duration_ticks == 0) { continue; }
        target.equip_tick = source.draw_marker >= 0.0f ? ticks(source.draw_marker) : target.duration_ticks;
        target.unequip_tick = source.draw_marker >= 0.0f ? ticks(source.duration - source.draw_marker) : target.duration_ticks;
    }
    if (sim_area->spatial_dirty) {
        const std::array<ObjectID, 1> dirty_areas{state.item_area.id};
        nw::reindex_area_spatials(kernel::objects().components(), dirty_areas);
        sim_area->spatial_dirty = false;
    }
    state.active = true;

    result.status = PreviewStatus::ok;
    result.actor = state.actor;
    return result;
}

PreviewItemWorldView toolset_preview_item_world(const ToolsetPreviewSession& session) noexcept
{
    if (!session.impl_ || !session.impl_->active) { return {}; }
    const auto& state = *session.impl_;
    return {state.item_area, state.authored_items, state.ground_items, state.item_revision};
}

gameplay::ActorActionState toolset_preview_action_state(const ToolsetPreviewSession& session) noexcept
{
    if (!session.impl_ || !session.impl_->active) { return {}; }
    const auto* sim_area = server::find_sim_area(session.impl_->sim, session.impl_->sim_area_id);
    if (!sim_area || sim_area->actions.empty()) { return {}; }
    return sim_area->actions[0];
}

const char* preview_item_message(const PreviewItemResult& result) noexcept
{
    switch (result.status) {
    case PreviewItemStatus::none:
        return "";
    case PreviewItemStatus::accepted:
        return "Action started";
    case PreviewItemStatus::cancelled:
        return "Action cancelled";
    case PreviewItemStatus::movement_failed:
        return "Could not reach the target";
    case PreviewItemStatus::applied:
        return "Done";
    case PreviewItemStatus::inactive:
        return "Play preview is no longer active";
    case PreviewItemStatus::invalid_input:
        return "Item selection is invalid or stale";
    case PreviewItemStatus::profile_failed:
        return "Equipment changed, but a rule callback failed; see Output";
    case PreviewItemStatus::rejected:
        return result.transfer_status != ItemTransferStatus::success
            ? item_transfer_message(result.transfer_status)
            : "Equipment change rejected by the rules or available inventory space";
    }
    return "Item action failed";
}

nav::NavBatchStats project_toolset_preview_rays(
    const ToolsetPreviewSession& session,
    std::span<const nav::NavRayProjectionInput> inputs,
    std::span<nav::NavRayProjectionResult> results)
{
    if (!session.impl_ || !session.impl_->active) {
        nav::NavBatchStats stats;
        stats.input_count = inputs.size();
        stats.rejected_count = inputs.size();
        return stats;
    }
    return nav::project_nav_rays(session.impl_->sim_nav.nav_world, inputs, results);
}

PreviewStatus set_toolset_preview_navigation_debug(
    ToolsetPreviewSession& session, bool enabled)
{
    if (!session.impl_ || !session.impl_->active) {
        return PreviewStatus::idle;
    }

    auto& state = *session.impl_;
    if (state.navigation_debug_enabled == enabled) {
        return PreviewStatus::ok;
    }
    if (!enabled) {
        state.navigation_debug_triangles.clear();
        state.navigation_debug_enabled = false;
        ++state.debug_revision;
        return PreviewStatus::ok;
    }

    const auto stats = nav::collect_nav_debug_triangles(
        state.sim_nav.nav_world, state.navigation_debug_triangles);
    if (stats.output_count == 0) {
        state.navigation_debug_triangles.clear();
        return PreviewStatus::navigation_failed;
    }
    state.navigation_debug_enabled = true;
    ++state.debug_revision;
    return PreviewStatus::ok;
}

PreviewNavigationDebugView toolset_preview_navigation_debug(
    const ToolsetPreviewSession& session) noexcept
{
    if (!session.impl_ || !session.impl_->active
        || !session.impl_->navigation_debug_enabled) {
        return {};
    }

    const auto& state = *session.impl_;
    return {
        .triangles = state.navigation_debug_triangles,
        .route_corners = state.debug_route_corners,
        .requested_target = state.debug_requested_target,
        .active_route_corner = state.debug_active_route_corner,
        .path_status = state.debug_path_status,
        .revision = state.debug_revision,
        .enabled = true,
        .has_requested_target = state.debug_has_requested_target,
    };
}

std::span<const PreviewDoorVisualState>
toolset_preview_door_visual_states(
    const ToolsetPreviewSession& session) noexcept
{
    if (!session.impl_ || !session.impl_->active) return {};
    return session.impl_->door_visual_states;
}

bool preview_door_requires_interaction(
    std::span<const PreviewDoorVisualState> doors,
    uint32_t door_index) noexcept
{
    return door_index < doors.size()
        && doors[door_index].state == PreviewDoorState::closed;
}

std::span<const ObjectHandle> toolset_preview_door_handles(
    const ToolsetPreviewSession& session) noexcept
{
    if (!session.impl_ || !session.impl_->active) return {};
    return session.impl_->door_handles;
}

PreviewTickStats tick_toolset_preview(
    ToolsetPreviewSession& session,
    std::span<const PreviewInputSample> samples,
    std::span<ObjectSpatialState> spatial_output,
    std::span<PreviewActorLocomotion> locomotion_output)
{
    PreviewTickStats stats;
    if (!session.impl_ || !session.impl_->active) {
        stats.action_result.status = PreviewItemStatus::inactive;
        return stats;
    }
    auto& state = *session.impl_;
    auto* sim_area = server::find_sim_area(state.sim, state.sim_area_id);
    if (state.service_generation != kernel::services().generation()
        || !kernel::objects().valid(state.actor)
        || !sim_area
        || sim_area->actor_handles.empty()) {
        stats.status = PreviewStatus::actor_failed;
        return stats;
    }
    if (spatial_output.empty() || locomotion_output.empty()) {
        stats.status = PreviewStatus::output_full;
        return stats;
    }

    server::SimExecutionScope exec{state.sim};
    stats.status = PreviewStatus::ok;
    stats.sample_count = samples.size();
    for (auto& door : state.door_visual_states) {
        door.transition = false;
    }

    const auto clear_door_action = [&state]() noexcept {
        state.route_action_door = UINT32_MAX;
        state.route_action_side = 0;
        state.route_action_bounds_min = {};
        state.route_action_bounds_max = {};
    };
    const auto sync_debug_route = [&state, sim_area]() {
        const auto& route = sim_area->routes[0];
        if ((route.flags & server::route_flag_active) != 0
            && route.corner_count > 0
            && route.corner_offset + route.corner_count <= state.sim_nav.retained_corners.size()) {
            state.debug_route_corners.assign(
                state.sim_nav.retained_corners.begin() + route.corner_offset,
                state.sim_nav.retained_corners.begin() + route.corner_offset + route.corner_count);
            state.debug_active_route_corner = route.active_corner;
        } else {
            state.debug_route_corners.clear();
            state.debug_active_route_corner = 0;
        }
        if (!state.sim_nav.actor_paths.empty()) {
            state.debug_path_status = state.sim_nav.actor_paths[0].status;
        }
    };
    const auto clear_active_route = [&state, sim_area, &clear_door_action]() {
        auto& route = sim_area->routes[0];
        route.corner_offset = 0;
        route.corner_count = 0;
        route.active_corner = 0;
        route.pending_door = server::sim_invalid_slot;
        route.pending_door_side = 0;
        route.flags = server::route_flag_none;
        if (!state.sim_nav.actor_paths.empty()) {
            state.sim_nav.actor_paths[0] = nav::NavPathResult{};
        }
        state.sim_nav.pending_paths.clear();
        state.debug_route_corners.clear();
        state.debug_active_route_corner = 0;
        clear_door_action();
    };

    for (const auto& sample : samples) {
        if (!finite(sample.move_axis) || !finite(sample.look_axis)
            || !std::isfinite(sample.turn_axis)
            || !std::isfinite(sample.zoom_axis)
            || !std::isfinite(sample.zoom_delta)
            || !valid_preview_pointer_action(sample)
            || ((sample.flags & preview_input_click_door) != 0 && sample.door_index >= state.sim_nav.doors.size())) {
            stats.status = PreviewStatus::invalid_input;
            continue;
        }

        const uint32_t prev_active_corner = sim_area->routes[0].active_corner;
        const uint32_t prev_corner_count = sim_area->routes[0].corner_count;
        bool debug_route_changed = false;

        state.camera.yaw += sample.look_axis.x * look_radians_per_second
            * static_cast<float>(fixed_step_seconds);
        state.camera.pitch = std::clamp(
            state.camera.pitch + sample.look_axis.y * look_radians_per_second * static_cast<float>(fixed_step_seconds),
            minimum_camera_pitch, maximum_camera_pitch);
        state.camera.distance = std::clamp(
            state.camera.distance
                - sample.zoom_axis * zoom_units_per_second * static_cast<float>(fixed_step_seconds)
                - sample.zoom_delta * zoom_units_per_wheel_step,
            minimum_camera_distance, maximum_camera_distance);

        const glm::vec2 movement_axis = clamped_movement_axis(sample.move_axis);
        const float turn_axis = std::clamp(sample.turn_axis, -1.0f, 1.0f);
        const bool direct_movement = std::abs(movement_axis.x) > movement_axis_epsilon
            || std::abs(movement_axis.y) > movement_axis_epsilon;
        const bool direct_input = direct_movement
            || std::abs(turn_axis) > movement_axis_epsilon;

        if ((sample.flags & preview_input_cancel) != 0 || direct_input) {
            clear_door_action();
        }

        auto& action = sim_area->actions[0];
        const auto action_states = std::span{sim_area->actions.data(), 1};
        std::array<gameplay::ActorActionResult, 1> action_results;
        const bool interrupt = direct_input || (sample.flags & (preview_input_cancel | preview_input_click_door)) != 0;
        const bool has_action = action.phase != gameplay::ActionPhase::idle
            && action.phase != gameplay::ActionPhase::finished;
        if ((interrupt && has_action) || (!interrupt && (sample.flags & (preview_input_click_target | preview_input_item_action)) != 0)) {
            gameplay::ActorActionRequest request{.actor_index = 0};
            if (!interrupt && (sample.flags & preview_input_item_action) != 0) {
                request.kind = sample.item_action.action;
                request.target = sample.item_action.item;
                request.slot = sample.item_action.slot;
                request.inventory_cell = sample.item_action.inventory_cell;
            } else if (!interrupt) {
                request.kind = gameplay::ActionKind::move_to;
                request.destination = sample.click_target;
            }
            gameplay::submit_actor_actions(action_states, {&request, 1}, action_results);
            stats.action_result = action_results[0];
        }

        std::array<gameplay::ActionMovement, 1> action_movement{};
        gameplay::prepare_actor_actions(state.item_area, action_states, action_movement, action_results);
        if (action_results[0].status != gameplay::ActionStatus::none) {
            stats.action_result = action_results[0];
        }
        if (action_movement[0].kind != gameplay::ActionMovementKind::none) {
            clear_door_action();
        }
        if ((sample.flags & preview_input_cancel) != 0
            && action_movement[0].kind == gameplay::ActionMovementKind::none) {
            action_movement[0].kind = gameplay::ActionMovementKind::stop;
        }
        if (action_movement[0].kind == gameplay::ActionMovementKind::move_to) {
            state.debug_requested_target = action_movement[0].destination;
            state.debug_has_requested_target = true;
            debug_route_changed = true;
        }

        if ((sample.flags & preview_input_click_door) != 0) {
            clear_active_route();
            const auto& door = state.sim_nav.doors[sample.door_index];
            std::array<uint8_t, 2> side_order{0, 1};
            if (horizontal_distance_squared(sim_area->poses[0].position, door.approach_positions[1])
                < horizontal_distance_squared(sim_area->poses[0].position, door.approach_positions[0])) {
                std::swap(side_order[0], side_order[1]);
            }
            bool assigned = false;
            for (const uint8_t side : side_order) {
                if (!door.approach_valid[side]) continue;
                const std::array probe_req{
                    nav::NavPathRequest{
                        .start = sim_area->poses[0].position,
                        .end = door.approach_positions[side],
                    },
                };
                std::array<nav::NavPathResult, 1> probe_res{};
                nav::find_nav_paths(state.sim_nav.nav_world, probe_req,
                    state.door_probe_corners, state.door_probe_arena, probe_res);
                if (probe_res[0].status != nav::NavStatus::ok
                    && probe_res[0].status != nav::NavStatus::clamped) {
                    ++stats.path_request_count;
                    continue;
                }
                bool traverses_self = false;
                if (probe_res[0].traversal_count > 0
                    && probe_res[0].traversal_offset < state.door_probe_arena.traversals.size()) {
                    traverses_self = state.door_probe_arena.traversals[probe_res[0].traversal_offset].door_index
                        == sample.door_index;
                }
                if (traverses_self) {
                    ++stats.path_request_count;
                    continue;
                }
                action_movement[0].kind = gameplay::ActionMovementKind::move_to;
                action_movement[0].destination = door.approach_positions[side];
                state.route_action_door = sample.door_index;
                state.route_action_side = side;
                state.route_action_bounds_min = sample.door_bounds_min;
                state.route_action_bounds_max = sample.door_bounds_max;
                state.debug_requested_target = door.approach_positions[side];
                state.debug_has_requested_target = true;
                debug_route_changed = true;
                assigned = true;
                break;
            }
            if (!assigned) {
                action_movement[0].kind = gameplay::ActionMovementKind::stop;
                ++stats.path_failure_count;
            }
        }

        std::array<server::AreaDirectMoveInput, 1> direct_inputs{};
        std::span<const server::AreaDirectMoveInput> direct_span{};
        if (direct_input) {
            direct_inputs[0] = server::AreaDirectMoveInput{
                .actor_index = 0,
                .move_axis = movement_axis,
                .turn_axis = turn_axis,
                .walk_rate = state.walk_rate,
            };
            direct_span = direct_inputs;
        }

        std::array<gameplay::ActionMovementStatus, 1> motion_statuses{
            gameplay::ActionMovementStatus::arrived,
        };
        server::AreaNavigationStepStats nav_step_stats{};
        if (!server::step_area_navigation(*sim_area, state.sim_nav,
                action_movement, direct_span, {},
                static_cast<float>(fixed_step_seconds),
                motion_statuses, nav_step_stats)) {
            stats.status = PreviewStatus::actor_failed;
            break;
        }

        stats.movement_count += nav_step_stats.moved_actors;
        stats.blocked_count += nav_step_stats.blocked_actors;
        stats.path_request_count += nav_step_stats.path_requests_run;
        stats.path_failure_count += nav_step_stats.path_failures;
        stats.door_open_count += nav_step_stats.doors_opened;
        stats.door_close_count += nav_step_stats.doors_closed;
        stats.door_close_blocked_count += nav_step_stats.door_close_blocked;
        stats.rebuilt_tile_count += nav_step_stats.rebuilt_tile_count;
        stats.door_rebuild_nanoseconds += nav_step_stats.door_rebuild_nanoseconds;

        bool doors_rebuilt_this_sample = nav_step_stats.rebuilt_tile_count > 0;
        if (!direct_input
            && state.route_action_door != UINT32_MAX
            && motion_statuses[0] == gameplay::ActionMovementStatus::arrived) {
            const uint32_t door_index = state.route_action_door;
            if (door_index < state.sim_nav.doors.size()) {
                auto& door = state.sim_nav.doors[door_index];
                door.bounds_min = state.route_action_bounds_min;
                door.bounds_max = state.route_action_bounds_max;
                const auto current = door.state;
                const uint8_t side = current == nav::NavDoorState::open1
                    ? 0
                    : current == nav::NavDoorState::open2
                    ? 1
                    : state.route_action_side;
                const auto target = current == nav::NavDoorState::closed
                    ? (state.route_action_side == 0
                              ? nav::NavDoorState::open1
                              : nav::NavDoorState::open2)
                    : nav::NavDoorState::closed;
                const std::array<server::AreaDoorToggleRequest, 1> toggle_reqs{
                    server::AreaDoorToggleRequest{
                        .door_index = door_index,
                        .target_state = target,
                        .side = side,
                    },
                };
                std::array<server::Status, 1> toggle_results{};
                server::AreaNavigationStepStats toggle_stats{};
                server::apply_area_door_toggles(*sim_area, state.sim_nav,
                    toggle_reqs, toggle_results, toggle_stats);
                stats.door_open_count += toggle_stats.doors_opened;
                stats.door_close_count += toggle_stats.doors_closed;
                stats.door_close_blocked_count += toggle_stats.door_close_blocked;
                stats.rebuilt_tile_count += toggle_stats.rebuilt_tile_count;
                stats.door_rebuild_nanoseconds += toggle_stats.door_rebuild_nanoseconds;
                if (toggle_results[0] == server::Status::unavailable) {
                    ++stats.path_failure_count;
                }
                doors_rebuilt_this_sample = doors_rebuilt_this_sample
                    || toggle_stats.rebuilt_tile_count > 0;
            } else {
                ++stats.path_failure_count;
            }
            clear_door_action();
        } else if (motion_statuses[0] == gameplay::ActionMovementStatus::failed) {
            clear_door_action();
        }

        for (size_t d = 0; d < state.sim_nav.doors.size() && d < state.door_visual_states.size(); ++d) {
            const auto& door = state.sim_nav.doors[d];
            auto& visual = state.door_visual_states[d];
            visual.state = to_preview_door_state(door.state);
            visual.side = door.side;
            if (door.transitioned_this_tick) {
                visual.transition = true;
            }
        }

        if (doors_rebuilt_this_sample && state.navigation_debug_enabled) {
            nav::collect_nav_debug_triangles(state.sim_nav.nav_world,
                state.navigation_debug_triangles);
            ++state.debug_revision;
        }
        sync_debug_route();
        if (sim_area->routes[0].active_corner != prev_active_corner
            || sim_area->routes[0].corner_count != prev_corner_count) {
            debug_route_changed = true;
        }
        if (state.navigation_debug_enabled && debug_route_changed) {
            ++state.debug_revision;
        }

        if (sim_area->spatial_dirty) {
            const std::array<ObjectID, 1> dirty_areas{state.item_area.id};
            nw::reindex_area_spatials(kernel::objects().components(), dirty_areas);
            sim_area->spatial_dirty = false;
        }

        auto motion_status = motion_statuses[0];
        if (state.walk_rate <= 0.0f && motion_status == gameplay::ActionMovementStatus::moving) {
            // NOMOVE actors may still pick up reachable items, but cannot wait
            // indefinitely for an approach they cannot perform.
            motion_status = action.kind == gameplay::ActionKind::pickup
                ? gameplay::ActionMovementStatus::arrived
                : gameplay::ActionMovementStatus::failed;
        }
        if (action.kind == gameplay::ActionKind::drop && action.phase == gameplay::ActionPhase::requested) {
            const auto* area = kernel::objects().get<Area>(state.item_area);
            if (!area) {
                stats.status = PreviewStatus::actor_failed;
                break;
            }
            state.ground_items.reserve(area->items.size() + 1);
        }

        gameplay::complete_actor_actions(state.item_area, state.sim_nav.nav_world, pickup_reach,
            action_states, {&motion_status, 1}, action_results);
        auto& components = kernel::objects().components();
        if (action.phase == gameplay::ActionPhase::grabbing
            || action.phase == gameplay::ActionPhase::recovering
            || action.phase == gameplay::ActionPhase::drawing) {
            clear_active_route();
            sim_area->poses[0].locomotion = server::locomotion_idle;
            sim_area->poses[0].speed = 0.0f;
            sim_area->poses[0].flags = static_cast<uint16_t>(
                sim_area->poses[0].flags & ~server::pose_flag_moving);
            if (action.phase == gameplay::ActionPhase::grabbing && action.elapsed_ticks == 0) {
                const auto delta = action.destination - sim_area->poses[0].position;
                if (horizontal_distance_squared(action.destination, sim_area->poses[0].position) > movement_axis_epsilon) {
                    const glm::vec3 facing = horizontal_facing(delta);
                    sim_area->poses[0].yaw = std::atan2(facing.y, facing.x);
                    components.set_orientation(state.actor, facing);
                }
            }
            components.set_velocity(state.actor, glm::vec3{0.0f});
        }
        if (action_results[0].status != gameplay::ActionStatus::none) {
            stats.action_result = action_results[0];
            clear_active_route();
        }
        if (state.service_generation != kernel::services().generation() || !kernel::objects().valid(state.actor)) {
            stats.status = PreviewStatus::actor_failed;
            break;
        }
        if (action_results[0].changed) {
            ++state.item_revision;
            if (action.kind == gameplay::ActionKind::pickup || action.kind == gameplay::ActionKind::drop) {
                const auto* area = kernel::objects().get<Area>(state.item_area);
                if (!area) {
                    stats.status = PreviewStatus::actor_failed;
                    break;
                }
                state.ground_items.clear();
                for (const auto* item : area->items) {
                    state.ground_items.push_back(item->handle());
                }
            }
        }

        const auto* live_spatial = components.find_spatial(state.actor);
        if (!live_spatial) {
            stats.status = PreviewStatus::actor_failed;
            break;
        }
        state.spatial = *live_spatial;
        state.locomotion = to_preview_locomotion(sim_area->poses[0].locomotion);
        state.camera.focus = state.spatial.position;
        ++state.sim.clock.current_tick;
    }

    spatial_output[0] = state.spatial;
    locomotion_output[0] = state.locomotion;
    stats.output_count = 1;
    return stats;
}

} // namespace nw::toolset
