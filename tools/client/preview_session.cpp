#include "preview_session.hpp"

#include "area_navigation.hpp"
#include "object_edits.hpp"
#include "pc_input.hpp"

#include <nw/formats/StaticTwoDA.hpp>
#include <nw/kernel/EventSystem.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/nav/CreatureClearance.hpp>
#include <nw/nav/NavGeometry.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/nav/NavWorld.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaSpatialIndex.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectDisplay.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/server/navigation_bake.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_runtime.hpp>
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

constexpr double fixed_step_seconds = 1.0 / gameplay::action_ticks_per_second;
constexpr double maximum_frame_seconds = 0.1;
constexpr size_t maximum_catchup_ticks = 6;
constexpr float fallback_walk_rate = 2.0f;
constexpr float movement_axis_epsilon = 1.0e-5f;
constexpr float turn_radians_per_second = 2.5f;
constexpr uint32_t edge_input_flags = preview_input_click_target
    | preview_input_cancel | preview_input_click_door | preview_input_item_action;
constexpr uint32_t valid_input_flags = edge_input_flags | preview_input_camera_relative_move;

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
    return finite(camera.focus) && finite(camera.pan_offset)
        && std::isfinite(camera.orbit_distance) && camera.orbit_distance >= 0.0f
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

bool valid_item_request(const PreviewItemRequest& request) noexcept
{
    if (request.item.type != ObjectType::item
        || (request.action == PreviewItemAction::drop && (request.slot < -1 || request.slot >= 18))
        || (request.drop_position && (request.action != PreviewItemAction::drop || !finite(*request.drop_position)))
        || (request.action > PreviewItemAction::drop && request.action != PreviewItemAction::move_inventory && request.action != PreviewItemAction::use_item)
        || (request.action == PreviewItemAction::use_item && request.slot != -1)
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
    if ((sample.flags & ~valid_input_flags) != 0 || (actions & (actions - 1u)) != 0) { return false; }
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
    server::SimRuntime runtime;
    std::optional<kernel::EventSystem> timeline;
    server::AreaInstanceId sim_area_id{};
    server::AreaNavigationState sim_nav;

    // The preview session owns exactly one controlled actor.
    nav::NavWorldState& actor_world()
    {
        const auto* shard = server::find_sim_area(runtime.world, sim_area_id);
        return server::actor_nav_world(sim_nav, shard && !shard->routes.empty() ? shard->routes[0].surface : 0);
    }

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
    Vector<ObjectHandle> containers;
    server::SimLootState loot;
    ObjectHandle approaching{};
    size_t approaching_index = 0;
    ObjectHandle open_container{};
    std::optional<server::SimCommand> pending_loot;
    std::optional<gameplay::ActorActionRequest> pending_ability;
    struct SpellTarget {
        ObjectHandle authored;
        ObjectHandle copy;
    };
    Vector<SpellTarget> spell_targets;
    Vector<ObjectHandle> aim_actors;
    Vector<int32_t> aim_factions;
    Vector<ObjectHandle> ground_items;
    uint64_t service_generation = 0;
    uint64_t item_revision = 0;

    uint32_t route_action_door = UINT32_MAX;
    uint8_t route_action_side = 0;

    ObjectSpatialState spatial;
    PreviewCameraState camera;
    PreviewActorLocomotion locomotion = PreviewActorLocomotion::idle;
    glm::vec3 debug_requested_target{0.0f};
    uint32_t debug_active_route_corner = 0;
    float walk_rate = 0.0f;
    float clearance = 0.0f;
    nav::NavStatus debug_path_status = nav::NavStatus::rejected;
    uint64_t debug_revision = 0;
    bool active = false;
    bool navigation_debug_enabled = false;
    bool debug_has_requested_target = false;

    ~Impl() { clear(); }

    void clear() noexcept
    {
        if (loot.chest != ObjectHandle{} && service_generation == kernel::services().generation()) {
            try {
                server::close_loot(loot, runtime.game_events);
                server::SimScriptTickStats scripts;
                server::flush_sim_events(runtime, scripts);
            } catch (...) {
                // Always release owned objects, even if a close hook failed.
            }
        }
        if (sim_nav.initialized) {
            if (auto* sim_area = server::find_sim_area(runtime.world, sim_area_id)) {
                if (!sim_area->actor_handles.empty()) {
                    const std::array<uint32_t, 1> actor_indices{0};
                    server::release_area_nav_actors(*sim_area, sim_nav, actor_indices);
                }
            }
        }
        sim_nav = server::AreaNavigationState{};
        timeline.reset();
        runtime = server::SimRuntime{};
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
        containers.clear();
        loot = {};
        approaching = ObjectHandle{};
        pending_loot.reset();
        pending_ability.reset();
        spell_targets.clear();
        open_container = ObjectHandle{};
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
        spatial = ObjectSpatialState{};
        camera = PreviewCameraState{};
        locomotion = PreviewActorLocomotion::idle;
        debug_requested_target = {};
        debug_active_route_corner = 0;
        walk_rate = 0.0f;
        clearance = 0.0f;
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
        || !finite(frame_sample.pan_axis) || glm::any(glm::greaterThan(glm::abs(frame_sample.pan_axis), glm::vec2{1.0f}))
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
        result.diagnostic = "Preview actor appearance has no valid navigation clearance";
        return result;
    }
    result.stats.actor_clearance = state.clearance;

    const auto& limits = kernel::rules().navigation_clearances;
    const auto spawn_surface = nav::clearance_surface(limits, state.clearance,
        nav::NavTileBuildConfig{}.agent_height * placement.transform.scale.z);
    if (spawn_surface == UINT16_MAX) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = "Preview actor clearance is outside the navigation class range";
        return result;
    }

    // Editor previews may include unsaved geometry. Compare that one area to
    // its project bake and use the same door sides and tile loader as live play.
    const auto& resources = kernel::resman();
    std::filesystem::path project;
    if (resources.module_format() == ModuleResourceFormat::native_json) {
        project = resources.module_path();
    }
    server::NavigationBakeStats bake_stats;
    server::AreaNavAsset asset;
    nav::NavTiledWorldBuildStats nav_stats;
    if (!server::bake_area_navigation({&area, 1}, project, {&asset, 1}, bake_stats, result.diagnostic)
        || !server::load_area_navigation(*area, asset, state.sim_nav, &nav_stats)) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::navigation_failed;
        if (result.diagnostic.empty()) { result.diagnostic = "Cannot load preview navigation"; }
        return result;
    }
    result.stats.tile_count = nav_stats.declared_tile_count;
    result.stats.authored_surface_triangle_count = state.sim_nav.source->surface_indices.size() / 3;
    result.stats.obstacle_triangle_count = state.sim_nav.source->obstacle_indices.size() / 3;
    state.door_handles.clear();
    state.door_handles.reserve(state.sim_nav.doors.size());
    state.door_visual_states.clear();
    state.door_visual_states.reserve(state.sim_nav.doors.size());
    for (const auto& door : state.sim_nav.doors) {
        state.door_handles.push_back(door.door);
        state.door_visual_states.push_back({
            .door = door.door,
            .state = to_preview_door_state(door.state),
        });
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
        nav::project_nav_rays(state.sim_nav.surfaces[spawn_surface],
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
    for (const auto* source : area->placeables) {
        if (!source) { continue; }
        const auto handle = source->handle();
        uint8_t flags = 0;
        if (!kernel::runtime().profile_object_interaction_flags({&handle, 1}, {&flags, 1})
            || !(flags & object_interact_inventory)) { continue; }
        nlohmann::json archive;
        auto* clone = object_to_component_propset_json(source, archive, &kernel::runtime(), SerializationProfile::instance)
            ? kernel::objects().load_instance<Placeable>(archive)
            : nullptr;
        if (clone) { item_area->placeables.push_back(clone); }
        if (!clone || !kernel::objects().components().set_area(clone->handle(), state.item_area.id)) {
            stop_toolset_preview(session);
            result.status = PreviewStatus::actor_failed;
            result.diagnostic = "Preview container snapshot failed";
            return result;
        }
        state.containers.push_back(handle);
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
        || !server::initialize_sim_runtime(state.runtime, state.sim_world_meta,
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
    if (!server::register_sim_areas(state.runtime.world, area_regs, area_ids, area_statuses)
        || area_statuses[0] != server::Status::ok) {
        stop_toolset_preview(session);
        result.status = PreviewStatus::actor_failed;
        result.diagnostic = "Preview simulation area registration failed";
        return result;
    }
    state.sim_area_id = area_ids[0];
    auto* sim_area = server::find_sim_area(state.runtime.world, state.sim_area_id);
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
    if (!server::spawn_sim_actors(state.runtime.world, spawn_reqs, spawn_indices, spawn_statuses)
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
    state.camera.pitch = std::clamp(state.camera.pitch, pc_camera_min_pitch, pc_camera_max_pitch);
    state.camera.distance = std::clamp(
        state.camera.distance, pc_camera_min_distance, pc_camera_max_distance);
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
    gameplay::resolve_actor_animation_timings({&action, 1});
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

gameplay::GroundMesh ToolsetPreviewSession::ground_mesh() const noexcept
{
    return active() ? impl_->sim_nav.ground_mesh() : gameplay::GroundMesh{};
}

std::optional<bool> ToolsetPreviewSession::hover_hostile(ObjectHandle creature) const
{
    if (!active()) { return std::nullopt; }
    const auto copy = std::ranges::find(impl_->spell_targets, creature, &Impl::SpellTarget::authored);
    if (copy != impl_->spell_targets.end()) { creature = copy->copy; }
    const auto* hp = kernel::objects().components().find_vitals(creature);
    if (!hp || hp->hp_current <= 0) { return std::nullopt; }
    if (creature == impl_->actor) { return false; }
    const std::array actors{impl_->actor, creature};
    std::array<int32_t, 2> factions{-1, -1};
    kernel::runtime().profile_enemy_factions(actors, factions);
    return factions[0] >= 0 && factions[1] >= 0 && factions[0] != factions[1];
}

void ToolsetPreviewSession::collect_ground_enemies(std::vector<glm::vec3>& positions) const
{
    positions.clear();
    if (!active()) { return; }
    auto& objects = kernel::objects();
    const auto* area = objects.get<Area>(impl_->area);
    if (!area) { return; }
    auto& actors = impl_->aim_actors;
    actors.clear();
    actors.push_back(impl_->actor);
    for (const auto* source : area->creatures) {
        const auto copy = std::ranges::find(impl_->spell_targets, source->handle(), &Impl::SpellTarget::authored);
        actors.push_back(copy == impl_->spell_targets.end() ? source->handle() : copy->copy);
    }
    auto& factions = impl_->aim_factions;
    factions.resize(actors.size());
    kernel::runtime().profile_enemy_factions(actors, factions);
    if (factions.front() < 0) { return; }
    for (size_t i = 1; i < actors.size(); ++i) {
        const auto* hp = objects.components().find_vitals(actors[i]);
        const auto* spatial = objects.components().find_spatial(actors[i]);
        if (hp && hp->hp_current > 0 && spatial && factions[i] >= 0 && factions[i] != factions.front()) {
            positions.push_back(spatial->position);
        }
    }
}

bool ToolsetPreviewSession::queue_ability(const server::SimCommand& command)
{
    if (!active() || impl_->pending_ability) { return false; }
    auto& state = *impl_;
    gameplay::ActorActionRequest request;
    if (server::resolve_ability_requests(state.actor, 0, {&command, 1}, {&request, 1}) != server::Status::ok) { return false; }
    auto& objects = kernel::objects();
    auto* detached = objects.get<Area>(state.item_area);
    const auto* authored = objects.get<Area>(state.area);
    if (!authored || !detached) { return false; }
    // A copy persists across point and creature casts. Its spawn hook runs once.
    const auto copy_target = [&](const Creature* source) -> ObjectHandle {
        const auto found = std::ranges::find(state.spell_targets, source->handle(), &Impl::SpellTarget::authored);
        if (found != state.spell_targets.end()) { return found->copy; }
        nlohmann::json archive;
        if (!object_to_component_propset_json(source, archive, &kernel::runtime(), SerializationProfile::instance)) { return ObjectHandle{}; }
        auto* clone = objects.load_instance<Creature>(archive);
        if (!clone) { return ObjectHandle{}; }
        if (!objects.components().set_area(clone->handle(), state.item_area.id)) {
            objects.destroy(clone->handle());
            return ObjectHandle{};
        }
        detached->creatures.push_back(clone);
        state.spell_targets.push_back({source->handle(), clone->handle()});
        const gameplay::GameEvent spawn{.target = clone->handle(), .kind = gameplay::GameEventKind::creature_spawn};
        gameplay::enqueue_game_events(state.runtime.game_events, {&spawn, 1});
        return clone->handle();
    };
    const bool ground = command.flags & server::sim_command_flag_has_point;
    const bool hostile = command.flags & server::sim_command_flag_hostile;
    if (ground) {
        if (command.target != ObjectHandle{} || !hostile || !(request.ability_aoe_radius > 0.f)) { return false; }
        gameplay::GroundPatch patch;
        if (!gameplay::prepare_ground_aim(ground_mesh(), command.point, state.spatial.position, request.ability_aoe_radius, patch)) { return false; }
        // The editor's untouched actors are stationary. Materialize only those
        // inside the candidate sphere, leaving final selection to the script.
        for (const auto* creature : authored->creatures) {
            const auto* pos = objects.components().find_spatial(creature->handle());
            if (pos && glm::distance(pos->position, command.point) <= request.ability_aoe_radius
                && !objects.valid(copy_target(creature))) { return false; }
        }
    } else {
        if (command.target.type != ObjectType::creature || request.ability_aoe_radius > 0.f) { return false; }
        if (command.target == state.actor) {
            if (hostile) { return false; }
        } else {
            const auto* source = objects.get<Creature>(command.target);
            if (!source || std::ranges::find(authored->creatures, source) == authored->creatures.end()) { return false; }
            const std::array actors{state.actor, command.target};
            std::array<int32_t, 2> factions{-1, -1};
            kernel::runtime().profile_enemy_factions(actors, factions);
            if (factions[0] < 0 || factions[1] < 0 || hostile != (factions[0] != factions[1])) { return false; }
            request.target = copy_target(source);
            if (!objects.valid(request.target)) { return false; }
        }
        const auto* hp = objects.components().find_vitals(request.target);
        if (!hp || hp->hp_current <= 0) { return false; }
    }
    state.pending_ability = request;
    return true;
}

bool ToolsetPreviewSession::queue_loot(const server::SimCommand& command)
{
    if (!active() || (command.kind != server::SimCommandKind::loot && command.kind != server::SimCommandKind::stack_item && command.kind != server::SimCommandKind::interact_placeable)) { return false; }
    const auto page = static_cast<uint8_t>(server::LootOperation::page);
    if (impl_->pending_loot && command.flags != static_cast<uint8_t>(server::LootOperation::close)
        && !(impl_->pending_loot->flags == page && command.flags == page)) { return false; }
    impl_->pending_loot = command;
    impl_->pending_loot->actor = impl_->actor;
    return true;
}

PreviewItemWorldView toolset_preview_item_world(const ToolsetPreviewSession& session) noexcept
{
    if (!session.impl_ || !session.impl_->active) { return {}; }
    const auto& state = *session.impl_;
    return {state.item_area, state.authored_items, state.ground_items, state.item_revision,
        state.containers, state.loot.chest, state.loot.page, state.open_container};
}

gameplay::ActorActionState toolset_preview_action_state(const ToolsetPreviewSession& session) noexcept
{
    if (!session.impl_ || !session.impl_->active) { return {}; }
    const auto* sim_area = server::find_sim_area(session.impl_->runtime.world, session.impl_->sim_area_id);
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
    case PreviewItemStatus::full_health:
        return "Already at full health. Potion kept.";
    case PreviewItemStatus::inactive:
        return "Play preview is no longer active";
    case PreviewItemStatus::invalid_input:
        return "Item selection is invalid or stale";
    case PreviewItemStatus::profile_failed:
        return "Item rule failed. See Output for details.";
    case PreviewItemStatus::rejected:
        return result.transfer_status != ItemTransferStatus::success
            ? item_transfer_message(result.transfer_status)
            : "Item action rejected by the rules or available inventory space";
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
    return nav::project_nav_rays(session.impl_->actor_world(), inputs, results);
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
        state.actor_world(), state.navigation_debug_triangles);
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
    auto* sim_area = server::find_sim_area(state.runtime.world, state.sim_area_id);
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

    server::SimExecutionScope exec{state.runtime.world};
    // Effect application and expiry both consult the kernel clock. Borrow the
    // service only during this fixed-step batch, leaving editor events parked.
    if (!state.timeline) { state.timeline.emplace(kernel::global_allocator()); }
    struct RestoreTimeline {
        kernel::EventSystem& service;
        kernel::EventSystem& preview;
        ~RestoreTimeline() { service.swap_timeline(preview); }
    } timeline{kernel::events(), *state.timeline};
    timeline.service.swap_timeline(timeline.preview);
    const auto meshes = [&](ObjectHandle area) {
        return area == state.item_area ? state.sim_nav.ground_mesh() : gameplay::GroundMesh{};
    };
    const gameplay::ScopedGroundQuery::Lookup lookup{meshes};
    const gameplay::ScopedGroundQuery ground{lookup};
    server::refresh_area_actor_dimensions(*sim_area, state.sim_nav);
    if (state.spatial.scale != sim_area->dimensions[0].scale && state.navigation_debug_enabled) {
        nav::collect_nav_debug_triangles(state.actor_world(), state.navigation_debug_triangles);
        ++state.debug_revision;
    }
    stats.status = PreviewStatus::ok;
    stats.sample_count = samples.size();
    for (auto& door : state.door_visual_states) {
        door.transition = false;
    }

    const auto clear_door_action = [&state]() noexcept {
        state.route_action_door = UINT32_MAX;
        state.route_action_side = 0;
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

    for (auto sample : samples) {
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

        if (step_pc_follow_camera(state.camera, sample, fixed_step_seconds) != PreviewStatus::ok) {
            stats.status = PreviewStatus::invalid_input;
            continue;
        }

        const glm::vec2 movement_axis = clamped_movement_axis(sample.move_axis);
        const float turn_axis = std::clamp(sample.turn_axis, -1.0f, 1.0f);
        const bool direct_movement = std::abs(movement_axis.x) > movement_axis_epsilon
            || std::abs(movement_axis.y) > movement_axis_epsilon;
        const bool direct_input = direct_movement
            || std::abs(turn_axis) > movement_axis_epsilon;

        if ((sample.flags & preview_input_cancel) != 0 || direct_input) {
            clear_door_action();
        }

        if (state.pending_ability || direct_input || (sample.flags & (preview_input_cancel | preview_input_click_target | preview_input_click_door | preview_input_item_action))) {
            state.approaching = ObjectHandle{};
        }
        auto& events = state.runtime.game_events;
        if (state.pending_loot) {
            const auto cmd = *state.pending_loot;
            state.pending_loot.reset();
            if (cmd.kind == server::SimCommandKind::interact_placeable) {
                const auto found = std::ranges::find(state.containers, cmd.target);
                const auto* world = kernel::objects().get<Area>(state.item_area);
                if (world && found != state.containers.end() && !direct_input) {
                    const auto handle = world->placeables[found - state.containers.begin()]->handle();
                    const auto* plc = kernel::objects().components().find_spatial(handle);
                    if (plc && set_preview_click_target(sample, server::resolve_placeable_approach_position(state.sim_nav, sim_area->routes[0].surface, plc->position, sim_area->poses[0].position))) {
                        state.approaching = handle;
                        state.approaching_index = size_t(found - state.containers.begin());
                    }
                }
            } else if (!server::apply_loot_commands(state.loot, state.actor, state.item_area, sim_area->poses[0].position, {&cmd, 1}, events)) {
                stats.action_result.status = gameplay::ActionStatus::rejected;
                if (cmd.kind == server::SimCommandKind::stack_item) {
                    LOG_F(INFO, "[inventory] Cannot stack those items. Check the quantity and destination.");
                }
            } else if (cmd.kind == server::SimCommandKind::stack_item && cmd.flags == uint8_t(server::LootOperation::pack)) {
                ++state.item_revision;
            } else if (cmd.flags == static_cast<uint8_t>(server::LootOperation::page)) {
                // The local view exposes the selected page directly. Reading
                // another page leaves the backpack and the item revision intact.
                state.loot.dirty = false;
            }
        }

        auto& action = sim_area->actions[0];
        const auto action_states = std::span{sim_area->actions.data(), 1};
        std::array<gameplay::ActorActionResult, 1> action_results;
        const bool interrupt = direct_input || (sample.flags & (preview_input_cancel | preview_input_click_door)) != 0;
        const bool has_action = action.previous.kind != gameplay::ActionKind::cancel
            || (action.phase != gameplay::ActionPhase::idle && action.phase != gameplay::ActionPhase::finished);
        const auto ability = std::exchange(state.pending_ability, std::nullopt);
        if ((interrupt && has_action) || (!interrupt && (ability || (sample.flags & (preview_input_click_target | preview_input_item_action)) != 0))) {
            gameplay::ActorActionRequest request{.actor_index = 0};
            if (!interrupt && (sample.flags & preview_input_item_action) != 0) {
                request.kind = sample.item_action.action;
                request.target = sample.item_action.item;
                request.slot = sample.item_action.slot;
                request.inventory_cell = sample.item_action.inventory_cell;
                if (request.kind == gameplay::ActionKind::drop) {
                    state.ground_items.reserve(state.ground_items.size() + 1);
                }
                if (sample.item_action.drop_position) {
                    request.drop_at_point = true;
                    request.destination = *sample.item_action.drop_position;
                }
            } else if (!interrupt && ability && !(sample.flags & preview_input_click_target)) {
                request = *ability;
            } else if (!interrupt) {
                request.kind = gameplay::ActionKind::move_to;
                request.target = state.approaching;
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
                const auto clearance = state.sim_nav.clearances[sim_area->routes[0].surface].radius;
                const auto approach = server::door_interaction_position(door, door.approach_positions[side],
                    std::max(clearance, sim_area->poses[0].collision_radius), state.sim_nav.config.cell_size);
                const std::array probe_req{
                    nav::NavPathRequest{
                        .start = sim_area->poses[0].position,
                        .end = approach,
                    },
                };
                std::array<nav::NavPathResult, 1> probe_res{};
                nav::find_nav_paths(state.actor_world(), probe_req,
                    state.door_probe_corners, state.door_probe_arena, probe_res);
                if (probe_res[0].status != nav::NavStatus::ok
                    && (probe_res[0].status != nav::NavStatus::clamped || !probe_res[0].corner_count
                        || horizontal_distance_squared(approach, state.door_probe_corners[probe_res[0].corner_count - 1])
                            > server::door_approach_tolerance * server::door_approach_tolerance)) {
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
                action_movement[0].destination = approach;
                state.route_action_door = sample.door_index;
                state.route_action_side = side;
                state.debug_requested_target = approach;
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
            const bool camera_relative = (sample.flags & preview_input_camera_relative_move) != 0;
            const glm::vec2 resolved_move = camera_relative
                ? project_camera_relative_move(movement_axis, state.camera.yaw)
                : movement_axis;
            direct_inputs[0] = server::AreaDirectMoveInput{
                .actor_index = 0,
                .move_axis = resolved_move,
                .turn_axis = camera_relative ? 0.0f : turn_axis,
                .walk_rate = state.walk_rate,
                .world_relative = camera_relative,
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
                // The click target can be wider than the closed DWK. Keep the
                // baked obstacle bounds for the same overlap test as live play.
                const auto current = state.sim_nav.doors[door_index].state;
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
            nav::collect_nav_debug_triangles(state.actor_world(),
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
        if (!server::complete_area_actions(*sim_area, state.sim_nav, {&motion_status, 1}, action_results)) {
            stats.status = PreviewStatus::actor_failed;
            break;
        }
        auto& components = kernel::objects().components();
        if (gameplay::item_action_pose(action)) {
            state.debug_route_corners.clear();
            state.debug_active_route_corner = 0;
            clear_door_action();
        }
        if (action_results[0].status != gameplay::ActionStatus::none) {
            stats.action_result = action_results[0];
            clear_active_route();
        }
        if (state.service_generation != kernel::services().generation() || !kernel::objects().valid(state.actor)) {
            stats.status = PreviewStatus::actor_failed;
            break;
        }
        // A failed cast can still consume a prepared slot.
        if (action_results[0].changed || action_results[0].ability_status != 0) {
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

        const auto position = sim_area->poses[0].position;
        if (state.approaching != ObjectHandle{}) {
            if (server::can_loot(state.approaching, state.item_area, position)) {
                const server::SimCommand open{.actor = state.actor, .target = state.approaching, .kind = server::SimCommandKind::interact_placeable};
                const gameplay::GameEvent used{.target = open.target, .actor = state.actor, .kind = gameplay::GameEventKind::placeable_used};
                gameplay::enqueue_game_events(events, {&used, 1});
                if (server::apply_loot_commands(state.loot, state.actor, state.item_area, position, {&open, 1}, events)) {
                    state.open_container = state.containers[state.approaching_index];
                }
                state.approaching = ObjectHandle{};
                action.phase = gameplay::ActionPhase::idle;
                action.kind = gameplay::ActionKind::cancel;
                clear_active_route();
            } else if (action_results[0].status != gameplay::ActionStatus::none) {
                state.approaching = ObjectHandle{};
            }
        }
        if (state.loot.chest != ObjectHandle{} && !server::can_loot(state.loot.chest, state.item_area, position)) {
            server::close_loot(state.loot, events);
        }
        server::SimScriptTickStats scripts;
        timeline.service.advance();
        timeline.service.process();
        server::dispatch_delayed_commands(state.runtime, scripts);
        auto& impacts = state.runtime.world.combat_scheduler.recent_ability_damage;
        for (const auto& hit : impacts) {
            if (hit.caster == state.actor) {
                stats.ability_damage += std::min(hit.damage, INT32_MAX - stats.ability_damage);
            }
        }
        impacts.clear();
        if (!events.pending.empty()) {
            server::flush_sim_events(state.runtime, scripts);
        }
        if (state.loot.dirty) {
            if (state.loot.chest == ObjectHandle{}) { state.open_container = ObjectHandle{}; }
            ++state.item_revision;
            state.loot.dirty = false;
        }
        const auto* live_spatial = components.find_spatial(state.actor);
        if (!live_spatial) {
            stats.status = PreviewStatus::actor_failed;
            break;
        }
        state.spatial = *live_spatial;
        state.locomotion = to_preview_locomotion(sim_area->poses[0].locomotion);
        state.camera.focus = state.spatial.position;
        ++state.runtime.world.clock.current_tick;
    }

    // The preview sim targets detached copies. Sockets belong to the authored
    // models in the viewport. Keep every cue from the whole fixed-step batch.
    stats.active_spells = project_active_spells(state.actor);
    append_effect_visuals(stats.effect_visuals, state.actor, state.actor);
    for (const auto& row : state.spell_targets) {
        append_effect_visuals(stats.effect_visuals, row.copy, row.authored);
    }
    stats.visual_cues.swap(state.runtime.world.visual_cues);
    for (auto& cue : stats.visual_cues) {
        for (const auto& row : state.spell_targets) {
            if (cue.target == row.copy) { cue.target = row.authored; }
            if (cue.source == row.copy) { cue.source = row.authored; }
        }
    }
    spatial_output[0] = state.spatial;
    locomotion_output[0] = state.locomotion;
    stats.output_count = 1;
    return stats;
}

} // namespace nw::toolset
