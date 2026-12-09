#include "live_play_runtime.hpp"

#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/Equips.hpp>
#include <nw/render/viewer/area_lighting.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_world.hpp>
#include <nw/smalls/runtime.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

namespace nw::toolset {
namespace {

constexpr size_t k_max_actor_inserts_per_frame = 16;
constexpr size_t k_max_actor_removals_per_frame = 128;

[[nodiscard]] bool finite_vec3(glm::vec3 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool looks_like_ipv4(std::string_view host) noexcept
{
    if (host.empty()) {
        return false;
    }
    std::string_view rem = host;
    for (int octet = 0; octet < 4; ++octet) {
        const size_t dot = rem.find('.');
        if ((octet < 3 && dot == std::string_view::npos)
            || (octet == 3 && dot != std::string_view::npos)) {
            return false;
        }
        const std::string_view part = dot == std::string_view::npos ? rem : rem.substr(0, dot);
        if (part.empty() || part.size() > 3) {
            return false;
        }
        uint32_t value = 0;
        const auto [end, ec] = std::from_chars(part.data(), part.data() + part.size(), value);
        if (ec != std::errc{} || end != part.data() + part.size() || value > 255u) {
            return false;
        }
        if (dot != std::string_view::npos) {
            rem.remove_prefix(dot + 1);
        }
    }
    return true;
}

[[nodiscard]] render::viewer::AreaDoorAnimationState to_viewer_door_state(
    nav::NavDoorState state) noexcept
{
    switch (state) {
    case nav::NavDoorState::open1:
        return render::viewer::AreaDoorAnimationState::open1;
    case nav::NavDoorState::open2:
        return render::viewer::AreaDoorAnimationState::open2;
    case nav::NavDoorState::closed:
    default:
        return render::viewer::AreaDoorAnimationState::closed;
    }
}

[[nodiscard]] bool resolve_local_creature_binding(const ResourceManager& resman,
    CreatureModelSelection selection,
    CreatureModelBinding& out_binding)
{
    std::array<CreatureModelDisplay, 1> displays{};
    std::string error;
    if (!kernel::runtime().profile_creature_models(std::span{&selection, 1}, displays, error)
        || !displays[0].valid()) {
        return false;
    }
    std::string resolved_model;
    for (const auto& candidate : displays[0].models) {
        if (!candidate.empty() && resman.contains({Resref{candidate}, ResourceType::mdl})) {
            resolved_model = candidate;
            break;
        }
    }
    if (resolved_model.empty()) {
        return false;
    }
    out_binding.selection = selection;
    out_binding.display = std::move(displays[0]);
    out_binding.model = std::move(resolved_model);
    return true;
}

template <typename Rows>
bool prepare_single_view_object(const Rows& rows,
    size_t object_index,
    ObjectHandle override_owner,
    std::optional<glm::vec3> override_position,
    std::optional<glm::vec3> override_orientation,
    const ResourceManager& resman,
    std::vector<CreatureModelBinding>& creatures,
    render::viewer::PreparedAreaObject& out)
{
    const auto& src = rows.objects[object_index];
    const ObjectHandle owner = override_owner != ObjectHandle{} ? override_owner : src.object;
    if (owner.id == object_invalid || owner.version == ObjectHandle::max_version) {
        return false;
    }

    uint32_t creature_slot = UINT32_MAX;
    const CreatureModelDisplay* creature_display = nullptr;
    if (owner.type == ObjectType::creature) {
        CreatureModelBinding binding;
        if (!resolve_local_creature_binding(resman, {src.appearance, src.body_variant}, binding)) {
            return false;
        }
        creature_slot = static_cast<uint32_t>(creatures.size());
        creatures.push_back(std::move(binding));
        creature_display = &creatures[creature_slot].display;
    }

    const auto src_models = std::span{rows.models}.subspan(src.models.first, src.models.count);
    std::vector<SceneModelSelection> selections;
    selections.reserve(src_models.size());
    for (const auto& model : src_models) {
        selections.push_back({
            static_cast<int32_t>(owner.type),
            model.kind,
            model.slot,
            model.part,
            creature_display && creature_display->humanoid,
            !creature_display || creature_display->hand_item_visible,
        });
    }

    std::vector<int32_t> uses(selections.size(), 0);
    if (!selections.empty()) {
        std::string error;
        if (!kernel::runtime().profile_model_uses(selections, uses, error)) {
            if (creature_slot != UINT32_MAX) {
                creatures.pop_back();
            }
            return false;
        }
    }

    out = render::viewer::PreparedAreaObject{};
    out.spatial = {
        override_position.value_or(src.position),
        override_orientation.value_or(src.orientation),
        src.scale,
    };
    out.ground_rotation = owner.type == ObjectType::item ? src.ground_rotation : 0;
    out.creature = creature_slot;
    out.helper = UINT32_MAX;
    out.helper_available = false;
    out.has_overlay = false;

    auto& visual = out.visual;
    visual.owner = owner;
    visual.appearance = src.appearance;
    visual.body_variant = src.body_variant;
    visual.base_plt_colors = src.base_plt_colors;
    visual.base_plt_color_mask = src.base_plt_color_mask;
    visual.hold_animation = Resref{src.hold_animation};

    bool first_selected = false;
    for (size_t i = 0; i < src_models.size(); ++i) {
        const int32_t use = uses[i];
        if (!use) {
            continue;
        }
        const auto& model = src_models[i];
        ObjectVisualModel flags_check;
        flags_check.flags = model.flags;
        if (!object_visual_model_visible_in_mode(flags_check, ObjectVisualRenderMode::game)) {
            continue;
        }
        if (use >= 2) {
            if (first_selected || (use == 2 && model.model.empty())) {
                continue;
            }
            first_selected = true;
        }
        if (model.model.empty()) {
            continue;
        }
        visual.models.push_back({
            .model = Resref{model.model},
            .plt_texture = Resref{model.plt_texture},
            .attach_to = Resref{model.attach_to},
            .attach_from = Resref{model.attach_from},
            .kind = model.kind,
            .slot = model.slot,
            .part = model.part,
            .source_part = model.source_part,
            .model_part = model.model_part,
            .flags = model.flags,
            .plt_colors = model.plt_colors,
            .plt_color_mask = model.plt_color_mask,
        });
    }

    const auto lights = std::span{rows.lights}.subspan(src.lights.first, src.lights.count);
    visual.lights.assign(lights.begin(), lights.end());

    // Humanoid creatures require at least one resolvable body-part model row
    // (otherwise RenderModel humanoid assembly fails and aborts the area scene).
    if (owner.type == ObjectType::creature && creature_display && creature_display->humanoid) {
        const bool has_body_part = std::ranges::any_of(visual.models, [&](const ObjectVisualModel& row) {
            return row.kind == ObjectVisualModelKind::creature_model_part
                && (row.slot == ObjectVisualModelSlot::none
                    || row.slot == static_cast<int32_t>(EquipIndex::chest))
                && !row.model.empty()
                && resman.contains({row.model, ResourceType::mdl});
        });
        if (!has_body_part) {
            if (creature_slot != UINT32_MAX) {
                creatures.pop_back();
            }
            return false;
        }
    }
    if (owner.type == ObjectType::item) {
        const bool has_item_model = std::ranges::any_of(visual.models, [&](const ObjectVisualModel& row) {
            return !row.model.empty() && resman.contains({row.model, ResourceType::mdl});
        });
        if (!has_item_model) {
            return false;
        }
    }
    return true;
}

} // namespace

LivePlayTargetKind classify_live_play_target(std::string_view target) noexcept
{
    if (target.empty()) {
        return LivePlayTargetKind::invalid;
    }
    const size_t colon = target.rfind(':');
    if (colon != std::string_view::npos && colon > 0 && colon + 1 < target.size()) {
        const std::string_view host = target.substr(0, colon);
        const std::string_view port_text = target.substr(colon + 1);
        if (host == "localhost" || looks_like_ipv4(host)) {
            uint16_t port = 0;
            const auto [end, ec] = std::from_chars(
                port_text.data(), port_text.data() + port_text.size(), port);
            if (ec == std::errc{} && end == port_text.data() + port_text.size() && port > 0) {
                return LivePlayTargetKind::endpoint;
            }
            return LivePlayTargetKind::invalid;
        }
    }
    return LivePlayTargetKind::module_path;
}

bool build_live_world_click_commands(std::span<const LiveWorldClickInput> inputs,
    std::span<std::optional<LiveActionRequest>> outputs) noexcept
{
    if (inputs.size() != outputs.size()) {
        std::fill(outputs.begin(), outputs.end(), std::nullopt);
        return false;
    }

    for (size_t i = 0; i < inputs.size(); ++i) {
        const auto& in = inputs[i];
        outputs[i].reset();
        switch (in.kind) {
        case LiveWorldClickKind::ground:
            if (finite_vec3(in.point)) {
                if (in.dm_teleport_modifier) {
                    outputs[i] = LiveActionRequest{
                        .kind = server::SimCommandKind::dm_jump_area,
                        .point = in.point,
                        .param0 = -1,
                        .param1 = 0,
                        .flags = server::sim_command_flag_has_point,
                    };
                } else {
                    outputs[i] = LiveActionRequest{
                        .kind = server::SimCommandKind::move_to,
                        .point = in.point,
                        .flags = server::sim_command_flag_has_point,
                    };
                }
            }
            break;

        case LiveWorldClickKind::door:
            if (in.door_index != UINT32_MAX
                && in.door_index <= static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
                && in.door_side <= 1u
                && (in.target == ObjectHandle{} || in.target.type == ObjectType::door)) {
                outputs[i] = LiveActionRequest{
                    .kind = server::SimCommandKind::interact_door,
                    .target = in.target,
                    .param0 = static_cast<int32_t>(in.door_index),
                    .param1 = -1,
                    .param2 = static_cast<int32_t>(in.door_side),
                };
            }
            break;

        case LiveWorldClickKind::placeable:
            if (in.target.type == ObjectType::placeable && in.target.id != object_invalid) {
                outputs[i] = LiveActionRequest{
                    .kind = server::SimCommandKind::interact_placeable,
                    .target = in.target,
                };
            }
            break;

        case LiveWorldClickKind::item:
            if (in.target.type == ObjectType::item && in.target.id != object_invalid) {
                outputs[i] = LiveActionRequest{
                    .kind = server::SimCommandKind::pickup_item,
                    .target = in.target,
                };
            }
            break;

        case LiveWorldClickKind::creature:
            if (in.target.type == ObjectType::creature && in.target.id != object_invalid) {
                outputs[i] = LiveActionRequest{
                    .kind = in.hostile_modifier ? server::SimCommandKind::attack_target
                                                : server::SimCommandKind::start_conversation,
                    .target = in.target,
                };
            }
            break;

        case LiveWorldClickKind::none:
        default:
            break;
        }
    }
    return true;
}

std::optional<LiveActionRequest> build_live_world_click_command(
    const LiveWorldClickInput& input) noexcept
{
    std::array<std::optional<LiveActionRequest>, 1> output{};
    (void)build_live_world_click_commands(std::span{&input, 1}, output);
    return output[0];
}

render::viewer::AreaCreatureLocomotion resolve_live_creature_locomotion(
    const LiveActorRenderPose& pose) noexcept
{
    using Loc = render::viewer::AreaCreatureLocomotion;
    if ((pose.pose_flags & server::pose_flag_dead) != 0
        || (pose.hp_max > 0 && pose.hp_current <= 0)) {
        return Loc::dead;
    }

    const float speed = std::isfinite(pose.speed) ? pose.speed : 0.0f;
    switch (pose.locomotion) {
    case server::locomotion_walking_backward:
        return Loc::walking_backward;
    case server::locomotion_strafing_left:
        return Loc::strafing_left;
    case server::locomotion_strafing_right:
        return Loc::strafing_right;
    case server::locomotion_turning_left:
        return Loc::turning_left;
    case server::locomotion_turning_right:
        return Loc::turning_right;
    case server::locomotion_walking_forward:
        return speed >= k_live_run_speed_threshold ? Loc::running_forward : Loc::walking_forward;
    case server::locomotion_idle:
    default:
        if (speed >= k_live_run_speed_threshold) {
            return Loc::running_forward;
        }
        if (speed > k_live_walk_speed_threshold) {
            return Loc::walking_forward;
        }
        return Loc::idle;
    }
}

bool build_live_scene_frame_updates(const LivePlaySession& session,
    double render_time_s,
    PreviewCameraState& camera,
    LiveSceneFrameUpdates& out)
{
    out.poses.clear();
    out.spatial_rows.clear();
    out.creature_animations.clear();
    out.door_animations.clear();
    out.has_camera_focus = false;

    if (!std::isfinite(render_time_s)) {
        return false;
    }

    out.poses.resize(session.actors.size());
    const size_t pose_count = sample_interpolated_live_poses(session, render_time_s, out.poses);
    out.poses.resize(pose_count);

    out.spatial_rows.reserve(pose_count);
    out.creature_animations.reserve(pose_count);

    for (size_t i = 0; i < pose_count; ++i) {
        const auto& pose = out.poses[i];
        if (pose.actor == ObjectHandle{} || !finite_vec3(pose.position)
            || !std::isfinite(pose.yaw)) {
            continue;
        }

        out.spatial_rows.push_back(nw::ObjectSpatialState{
            .owner = pose.actor,
            .area = session.area_handle.id,
            .position = pose.position,
            .orientation = {std::cos(pose.yaw), std::sin(pose.yaw), 0.0f},
            .scale = {1.0f, 1.0f, 1.0f},
        });

        if (pose.actor.type == ObjectType::creature) {
            const auto locomotion = resolve_live_creature_locomotion(pose);
            float playback_scale = 1.0f;
            if (std::isfinite(pose.speed) && pose.speed > k_live_walk_speed_threshold) {
                if (locomotion == render::viewer::AreaCreatureLocomotion::running_forward) {
                    playback_scale = std::clamp(pose.speed / 4.0f, 0.75f, 2.5f);
                } else if (locomotion == render::viewer::AreaCreatureLocomotion::walking_forward
                    || locomotion == render::viewer::AreaCreatureLocomotion::walking_backward
                    || locomotion == render::viewer::AreaCreatureLocomotion::strafing_left
                    || locomotion == render::viewer::AreaCreatureLocomotion::strafing_right) {
                    playback_scale = std::clamp(pose.speed / 2.0f, 0.5f, 2.5f);
                }
            }
            out.creature_animations.push_back(render::viewer::AreaCreatureAnimationInput{
                .owner = pose.actor,
                .locomotion = locomotion,
                .action_time = 0.0f,
                .playback_scale = playback_scale,
                .action = render::viewer::AreaCreatureActionAnimation::none,
            });
        }

        if (pose.actor == session.controlled_actor) {
            camera.focus = pose.position + glm::vec3{0.0f, 0.0f, k_live_camera_focus_height_offset};
            if (out.camera_aligned_actor != pose.actor) {
                camera.yaw = pose.yaw;
                out.camera_aligned_actor = pose.actor;
            }
            out.has_camera_focus = true;
        }
    }

    out.door_animations.reserve(session.doors.size());
    for (const auto& door : session.doors) {
        if (door.door.type != ObjectType::door || door.door.id == object_invalid) {
            continue;
        }
        const uint64_t key = door.door.to_ull();
        const auto [it, inserted] = out.previous_door_states.try_emplace(key, door.state);
        const bool transitioned = !inserted && it->second != door.state;
        it->second = door.state;

        out.door_animations.push_back(render::viewer::AreaDoorAnimationInput{
            .owner = door.door,
            .state = to_viewer_door_state(door.state),
            .phase = transitioned ? render::viewer::AreaDoorAnimationPhase::transition
                                  : render::viewer::AreaDoorAnimationPhase::hold,
            .side = static_cast<uint8_t>(door.side <= 1u ? door.side : 0u),
        });
    }

    return true;
}

bool update_live_follow_camera(PreviewCameraState& camera,
    const PreviewInputSample& sample,
    double frame_seconds) noexcept
{
    return step_pc_follow_camera(camera, sample, frame_seconds) == PreviewStatus::ok;
}

bool compute_live_day_night_elapsed_seconds_batch(const LiveModuleTimeConfig& config,
    std::span<const uint64_t> ticks,
    std::span<float> out_elapsed) noexcept
{
    if (ticks.size() != out_elapsed.size()) {
        std::fill(out_elapsed.begin(), out_elapsed.end(), 0.0f);
        return false;
    }

    const uint8_t start_hour = config.start_hour < 24u ? config.start_hour : uint8_t{13};
    const bool valid_dawn_dusk = config.dawn_hour < 24u
        && config.dusk_hour < 24u
        && config.dawn_hour != config.dusk_hour;
    const uint8_t dawn_hour = valid_dawn_dusk ? config.dawn_hour : uint8_t{6};
    const uint8_t dusk_hour = valid_dawn_dusk ? config.dusk_hour : uint8_t{18};
    const uint8_t minutes_per_hour = (config.minutes_per_hour >= 1u && config.minutes_per_hour <= 60u)
        ? config.minutes_per_hour
        : uint8_t{2};
    const uint64_t ticks_per_second = (config.ticks_per_second >= 1u && config.ticks_per_second <= 1000u)
        ? config.ticks_per_second
        : uint64_t{60};

    const double ticks_per_game_hour = static_cast<double>(ticks_per_second)
        * static_cast<double>(minutes_per_hour) * 60.0;
    const double day_span = static_cast<double>((static_cast<int>(dusk_hour) - static_cast<int>(dawn_hour) + 24) % 24);
    const double night_span = 24.0 - day_span;

    for (size_t i = 0; i < ticks.size(); ++i) {
        const double elapsed_hours = static_cast<double>(ticks[i]) / ticks_per_game_hour;
        double hour = std::fmod(static_cast<double>(start_hour) + elapsed_hours, 24.0);
        if (!std::isfinite(hour) || hour < 0.0) {
            hour = 0.0;
        }
        double since_dawn = std::fmod(hour - static_cast<double>(dawn_hour) + 24.0, 24.0);
        if (!std::isfinite(since_dawn) || since_dawn < 0.0) {
            since_dawn = 0.0;
        }
        const double cycle_t = (since_dawn < day_span)
            ? (0.5 * since_dawn / day_span)
            : (0.5 + 0.5 * (since_dawn - day_span) / night_span);
        out_elapsed[i] = render::viewer::normalize_area_day_night_elapsed_seconds(
            static_cast<float>(cycle_t) * render::viewer::kAreaDayNightCycleSeconds);
    }
    return true;
}

float compute_live_day_night_elapsed_seconds(const LiveModuleTimeConfig& config, uint64_t tick) noexcept
{
    float out = 0.0f;
    (void)compute_live_day_night_elapsed_seconds_batch(config, std::span{&tick, 1}, std::span{&out, 1});
    return out;
}

void apply_live_preview_camera(render::viewer::Camera& target,
    const PreviewCameraState& source) noexcept
{
    if (!finite_vec3(source.focus) || !std::isfinite(source.distance)
        || source.distance <= 0.0f || !std::isfinite(source.yaw)
        || !std::isfinite(source.pitch)) {
        return;
    }
    target.set_orbit_view(
        source.focus,
        source.distance,
        glm::degrees(source.yaw) + 180.0f,
        glm::degrees(-source.pitch));
}

bool build_live_area_preview_scene(const server::AreaViewSnapshot& snapshot,
    render::viewer::PreviewRenderResources& resources,
    std::unique_ptr<render::viewer::PreviewScene>& out_scene,
    std::vector<ObjectHandle>& out_installed_actors,
    std::string& error)
{
    error.clear();
    out_scene.reset();
    out_installed_actors.clear();

    if (!server::validate_area_views(std::span{&snapshot, 1}, error)) {
        return false;
    }

    const auto& view = snapshot.view;
    auto& resman = kernel::resman();
    const Resource set_key{view.tileset, ResourceType::set};
    ResourceData set_data = resman.demand(set_key);
    if (set_data.bytes.size() == 0) {
        error = "Live area tileset is unavailable: " + set_key.filename();
        return false;
    }
    Tileset tileset;
    if (!decode_tilesets(std::span{&set_data, 1}, std::span{&tileset, 1}, error)) {
        return false;
    }
    if (!std::isfinite(tileset.tile_height) || tileset.tile_height <= 0.0f) {
        error = "Live area tileset has invalid tile height";
        return false;
    }

    std::vector<std::string> tile_model_names;
    absl::flat_hash_map<std::string, uint32_t> model_lookup;
    std::vector<uint32_t> tile_models;
    tile_models.reserve(view.tiles.size());
    for (const auto& tile : view.tiles) {
        if (tile.id == kAreaTileVoidId) {
            tile_models.push_back(UINT32_MAX);
            continue;
        }
        if (tile.id < 0 || static_cast<size_t>(tile.id) >= tileset.tiles.size()) {
            error = "Live area tile ID " + std::to_string(tile.id)
                + " out of range for tileset '" + set_key.filename()
                + "' (tiles=" + std::to_string(tileset.tiles.size()) + ")";
            return false;
        }
        const auto& name = tileset.tiles[static_cast<size_t>(tile.id)].model;
        if (name.empty()) {
            tile_models.push_back(UINT32_MAX);
            continue;
        }
        const Resource mdl_key{name, ResourceType::mdl};
        const auto [it, inserted] = model_lookup.try_emplace(
            std::string{mdl_key.resref.view()}, static_cast<uint32_t>(tile_model_names.size()));
        if (inserted) {
            tile_model_names.push_back(it->first);
        }
        tile_models.push_back(it->second);
    }

    std::vector<CreatureModelBinding> creatures;
    std::vector<render::viewer::PreparedAreaObject> prepared_objects;
    prepared_objects.reserve(view.objects.size());
    for (size_t i = 0; i < view.objects.size(); ++i) {
        const auto type = view.objects[i].object.type;
        // Skip editor-only marker objects in gameplay mode.
        if (type == ObjectType::waypoint || type == ObjectType::sound
            || type == ObjectType::store || type == ObjectType::trigger
            || type == ObjectType::encounter) {
            continue;
        }
        render::viewer::PreparedAreaObject prepared{};
        if (!prepare_single_view_object(view, i, ObjectHandle{}, std::nullopt, std::nullopt,
                resman, creatures, prepared)) {
            LOG_F(WARNING, "Live play: skipping object {} (visual assets unavailable)",
                view.objects[i].object.to_ull());
            continue;
        }
        if (prepared.visual.owner.type == ObjectType::creature) {
            out_installed_actors.push_back(prepared.visual.owner);
        }
        prepared_objects.push_back(std::move(prepared));
    }

    const render::viewer::PreparedAreaVisual visual{
        .width = view.width,
        .height = view.height,
        .flags = view.flags,
        .weather = view.weather,
        .tile_height = tileset.tile_height,
        .tiles = view.tiles,
        .tile_model_names = tile_model_names,
        .tile_models = tile_models,
        .objects = prepared_objects,
        .creatures = creatures,
        .helpers = {},
    };

    std::array<std::unique_ptr<render::viewer::PreviewScene>, 1> built{};
    constexpr render::viewer::PreviewSceneLoadOptions load_options{
        .visual_render_mode = ObjectVisualRenderMode::game,
        .area_object_editing = false,
    };
    if (!render::viewer::build_area_visual_scenes(
            resources, std::span{&visual, 1}, built, error, load_options)) {
        // Cold fallback: if a single dynamic creature/item failed visual assembly
        // (e.g., corrupt MDL or missing rig socket), filter out unbuildable
        // creatures/items and retry so the area terrain and valid objects still render.
        const bool has_dynamic_objects = std::ranges::any_of(prepared_objects,
            [](const render::viewer::PreparedAreaObject& obj) {
                return obj.visual.owner.type == ObjectType::creature
                    || obj.visual.owner.type == ObjectType::item;
            });
        if (!has_dynamic_objects) {
            out_installed_actors.clear();
            return false;
        }
        LOG_F(WARNING,
            "Live play: area visual build failed ({}); retrying without unbuildable creatures/items",
            error);

        std::vector<CreatureModelBinding> filtered_creatures;
        std::vector<render::viewer::PreparedAreaObject> filtered_objects;
        std::vector<ObjectHandle> filtered_actors;
        filtered_objects.reserve(prepared_objects.size());
        filtered_creatures.reserve(creatures.size());

        for (auto& obj : prepared_objects) {
            const auto obj_type = obj.visual.owner.type;
            if (obj_type == ObjectType::creature && obj.creature < creatures.size()) {
                std::array<std::unique_ptr<render::viewer::PreviewScene>, 1> probe{};
                std::string probe_err;
                const auto& binding = creatures[obj.creature];
                if (!render::viewer::build_creature_visual_scenes(
                        resources,
                        std::span{&obj.visual, 1},
                        std::span{&binding, 1},
                        probe,
                        probe_err,
                        load_options)) {
                    LOG_F(WARNING, "Live play: skipping unbuildable creature {} ({})",
                        obj.visual.owner.to_ull(), probe_err);
                    continue;
                }
                obj.creature = static_cast<uint32_t>(filtered_creatures.size());
                filtered_creatures.push_back(binding);
                filtered_actors.push_back(obj.visual.owner);
                filtered_objects.push_back(std::move(obj));
            } else if (obj_type == ObjectType::item) {
                LOG_F(WARNING, "Live play: skipping ground item {} during fallback area build",
                    obj.visual.owner.to_ull());
                continue;
            } else {
                filtered_objects.push_back(std::move(obj));
            }
        }

        const render::viewer::PreparedAreaVisual fallback_visual{
            .width = view.width,
            .height = view.height,
            .flags = view.flags,
            .weather = view.weather,
            .tile_height = tileset.tile_height,
            .tiles = view.tiles,
            .tile_model_names = tile_model_names,
            .tile_models = tile_models,
            .objects = filtered_objects,
            .creatures = filtered_creatures,
            .helpers = {},
        };
        std::string fallback_error;
        if (!render::viewer::build_area_visual_scenes(
                resources, std::span{&fallback_visual, 1}, built, fallback_error, load_options)) {
            error = std::move(fallback_error);
            out_installed_actors.clear();
            return false;
        }
        error.clear();
        out_installed_actors = std::move(filtered_actors);
    }

    out_scene = std::move(built[0]);
    return out_scene != nullptr;
}

void collect_live_door_pick_candidates(const LivePlaySession& session,
    std::vector<ObjectHandle>& out_handles,
    std::vector<uint32_t>& out_indices)
{
    out_handles.clear();
    out_indices.clear();
    if (!session.doors.empty()) {
        out_handles.reserve(session.doors.size());
        out_indices.reserve(session.doors.size());
        for (const auto& door : session.doors) {
            if (door.door.type == ObjectType::door && door.door_index != UINT32_MAX) {
                out_handles.push_back(door.door);
                out_indices.push_back(door.door_index);
            }
        }
        return;
    }
    if (session.area_view.has_value()) {
        uint32_t door_index = 0;
        for (const auto& obj : session.area_view->view.objects) {
            if (obj.object.type == ObjectType::door) {
                out_handles.push_back(obj.object);
                out_indices.push_back(door_index++);
            }
        }
    }
}

void reset_live_play_runtime(LivePlayRuntime& runtime) noexcept
{
    runtime.fixed_step = {};
    runtime.tick_inputs = {};
    runtime.scene_installed = false;
    runtime.scene_build_failed = false;
    runtime.installed_scene_generation = 0;
    runtime.installed_area_switch_generation = 0;
    runtime.installed_area_handle = ObjectHandle{};
    runtime.installed_area_sequence = 0;
    runtime.failed_area_switch_generation = 0;
    runtime.failed_area_handle = ObjectHandle{};
    runtime.failed_area_sequence = 0;
    runtime.selected_target = ObjectHandle{};
    runtime.dm_jump_targeting = false;
    runtime.scene_actors.clear();
    runtime.skipped_actors.clear();
    runtime.frame_updates.previous_door_states.clear();
    runtime.frame_updates.camera_aligned_actor = ObjectHandle{};
    runtime.door_handles_scratch.clear();
    runtime.door_indices_scratch.clear();
    runtime.requested_role = server::SimSessionRole::player;
    runtime.local_server_connecting = false;
    runtime.diagnostic.clear();
}

bool sync_live_play_scene(LivePlayRuntime& runtime,
    render::viewer::ViewerSession& viewer,
    double render_time_s)
{
    const auto& session = runtime.session;
    if (runtime.selected_target != ObjectHandle{}
        && runtime.selected_target.id == object_invalid) {
        runtime.selected_target = ObjectHandle{};
    }
    if (session.area_switch_generation != runtime.installed_area_switch_generation) {
        runtime.scene_installed = false;
        runtime.installed_area_handle = ObjectHandle{};
        runtime.installed_area_sequence = 0;
        if (runtime.scene_build_failed
            && runtime.failed_area_switch_generation != session.area_switch_generation) {
            runtime.scene_build_failed = false;
            runtime.failed_area_handle = ObjectHandle{};
            runtime.failed_area_sequence = 0;
        }
        runtime.selected_target = ObjectHandle{};
        runtime.scene_actors.clear();
        runtime.skipped_actors.clear();
        runtime.frame_updates.previous_door_states.clear();
        runtime.frame_updates.camera_aligned_actor = ObjectHandle{};
    }
    if (!session.area_view.has_value()) {
        runtime.scene_installed = false;
        return false;
    }

    const auto& snapshot = *session.area_view;
    if (runtime.scene_build_failed
        && runtime.failed_area_switch_generation == session.area_switch_generation
        && runtime.failed_area_handle == snapshot.view.area
        && runtime.failed_area_sequence == snapshot.context.sequence) {
        return false;
    }

    const bool needs_install = !runtime.scene_installed
        || !viewer.scene()
        || !viewer.scene()->external_object_identities
        || viewer.scene_generation() != runtime.installed_scene_generation
        || runtime.installed_area_switch_generation != session.area_switch_generation
        || runtime.installed_area_handle != snapshot.view.area
        || runtime.installed_area_sequence != snapshot.context.sequence;

    if (needs_install) {
        std::unique_ptr<render::viewer::PreviewScene> scene;
        std::vector<ObjectHandle> installed_actors;
        std::string error;
        if (!build_live_area_preview_scene(snapshot, viewer.render_resources(),
                scene, installed_actors, error)) {
            if (runtime.diagnostic != error) {
                LOG_F(ERROR, "Live play: failed to build area scene: {}", error);
                runtime.diagnostic = std::move(error);
            }
            runtime.scene_installed = false;
            runtime.scene_build_failed = true;
            runtime.failed_area_switch_generation = session.area_switch_generation;
            runtime.failed_area_handle = snapshot.view.area;
            runtime.failed_area_sequence = snapshot.context.sequence;
            return false;
        }

        const std::string source = session.area_resref.empty()
            ? std::string{"live_area"}
            : session.area_resref;
        if (!viewer.install_prepared_area(scene, source)) {
            runtime.diagnostic = "Failed to install prepared live area scene";
            LOG_F(ERROR, "Live play: {}", runtime.diagnostic);
            runtime.scene_installed = false;
            runtime.scene_build_failed = true;
            runtime.failed_area_switch_generation = session.area_switch_generation;
            runtime.failed_area_handle = snapshot.view.area;
            runtime.failed_area_sequence = snapshot.context.sequence;
            return false;
        }

        runtime.scene_installed = true;
        runtime.scene_build_failed = false;
        runtime.dm_jump_targeting = false;
        runtime.failed_area_switch_generation = 0;
        runtime.failed_area_handle = ObjectHandle{};
        runtime.failed_area_sequence = 0;
        runtime.installed_scene_generation = viewer.scene_generation();
        runtime.installed_area_switch_generation = session.area_switch_generation;
        runtime.installed_area_handle = snapshot.view.area;
        runtime.installed_area_sequence = snapshot.context.sequence;
        runtime.scene_actors.clear();
        runtime.skipped_actors.clear();
        runtime.frame_updates.previous_door_states.clear();
        for (const auto actor : installed_actors) {
            runtime.scene_actors.insert(actor.to_ull());
        }
        bool positioned_camera = false;
        if (session.controlled_actor != ObjectHandle{}) {
            for (const auto& obj : snapshot.view.objects) {
                if (obj.object == session.controlled_actor && finite_vec3(obj.position)) {
                    runtime.camera.focus = obj.position
                        + glm::vec3{0.0f, 0.0f, k_live_camera_focus_height_offset};
                    if (finite_vec3(obj.orientation)
                        && (obj.orientation.x != 0.0f || obj.orientation.y != 0.0f)) {
                        runtime.camera.yaw = std::atan2(obj.orientation.y, obj.orientation.x);
                        runtime.frame_updates.camera_aligned_actor = session.controlled_actor;
                    }
                    positioned_camera = true;
                    break;
                }
            }
        }
        if (!positioned_camera) {
            runtime.camera.focus = glm::vec3{
                static_cast<float>(snapshot.view.width) * 5.0f,
                static_cast<float>(snapshot.view.height) * 5.0f,
                k_live_camera_focus_height_offset,
            };
        }
        apply_live_preview_camera(viewer.camera(), runtime.camera);
        viewer.set_area_day_night_autoplay(false);
        viewer.set_area_day_night_elapsed_seconds(
            compute_live_day_night_elapsed_seconds(session.module_time, session.last_pose_tick), false);
        runtime.diagnostic.clear();
    }

    // Reconcile dynamic AOI actor membership (actors joining or leaving session.actors).
    // Wait until at least one RNSP pose frame has arrived (and no resync is in flight)
    // before pruning area_view actors, avoiding thrash during initial join/resync.
    std::vector<ObjectHandle> removed_actors;
    if (session.has_pose_tick && !session.resync_in_progress) {
        for (const uint64_t key : runtime.scene_actors) {
            if (!session.actor_index_by_handle.contains(key)) {
                removed_actors.push_back(ObjectHandle::from_ull(key));
                if (removed_actors.size() >= k_max_actor_removals_per_frame) {
                    break;
                }
            }
        }
    }

    std::vector<CreatureModelBinding> added_creatures;
    std::vector<render::viewer::PreparedAreaObject> added_objects;
    std::vector<ObjectHandle> added_handles;
    const auto& area_objects = snapshot.view.objects;

    size_t fallback_creature_index = area_objects.size();
    for (size_t i = 0; i < area_objects.size(); ++i) {
        if (area_objects[i].object.type == ObjectType::creature) {
            const bool has_models = area_objects[i].models.count > 0;
            if (area_objects[i].object == session.controlled_actor && has_models) {
                fallback_creature_index = i;
                break;
            }
            if (fallback_creature_index == area_objects.size()
                || (has_models && area_objects[fallback_creature_index].models.count == 0)) {
                fallback_creature_index = i;
            }
        }
    }

    auto& resman = kernel::resman();
    for (const auto& actor_state : session.actors) {
        const ObjectHandle handle = actor_state.actor;
        if (handle.type != ObjectType::creature) {
            continue;
        }
        const uint64_t key = handle.to_ull();
        if (runtime.scene_actors.contains(key) || runtime.skipped_actors.contains(key)) {
            continue;
        }
        if (added_objects.size() >= k_max_actor_inserts_per_frame) {
            break;
        }

        size_t source_index = area_objects.size();
        for (size_t i = 0; i < area_objects.size(); ++i) {
            if (area_objects[i].object == handle) {
                source_index = i;
                break;
            }
        }
        if (source_index == area_objects.size()) {
            source_index = fallback_creature_index;
        }
        if (source_index == area_objects.size()) {
            runtime.skipped_actors.insert(key);
            continue;
        }

        const glm::vec3 pos = finite_vec3(actor_state.current.position)
            ? actor_state.current.position
            : glm::vec3{0.0f};
        const float yaw = std::isfinite(actor_state.current.yaw) ? actor_state.current.yaw : 0.0f;
        render::viewer::PreparedAreaObject prepared{};
        if (!prepare_single_view_object(snapshot.view, source_index, handle, pos,
                glm::vec3{std::cos(yaw), std::sin(yaw), 0.0f}, resman, added_creatures, prepared)) {
            runtime.skipped_actors.insert(key);
            continue;
        }
        added_handles.push_back(handle);
        added_objects.push_back(std::move(prepared));
    }

    std::vector<std::unique_ptr<render::viewer::PreviewScene>> inserted_scenes;
    if (!added_objects.empty()) {
        inserted_scenes.resize(added_objects.size());
        std::string build_error;
        if (!render::viewer::build_placed_object_visual_scenes(
                viewer.render_resources(),
                added_objects,
                added_creatures,
                {},
                inserted_scenes,
                build_error,
                {.visual_render_mode = ObjectVisualRenderMode::game, .area_object_editing = false})) {
            LOG_F(WARNING, "Live play: skipping dynamic actor batch visual build: {}", build_error);
            for (const auto handle : added_handles) {
                runtime.skipped_actors.insert(handle.to_ull());
            }
            inserted_scenes.clear();
            added_handles.clear();
        }
    }

    if (!removed_actors.empty() || !inserted_scenes.empty()) {
        const auto update = viewer.update_prepared_area_memberships(
            viewer.scene_generation(),
            viewer.prepared_visual_publication(),
            removed_actors,
            inserted_scenes);
        if (update.ok()) {
            for (const auto handle : removed_actors) {
                runtime.scene_actors.erase(handle.to_ull());
                runtime.skipped_actors.erase(handle.to_ull());
            }
            for (const auto handle : added_handles) {
                runtime.scene_actors.insert(handle.to_ull());
            }
        } else {
            LOG_F(WARNING, "Live play: membership update failed: {}", update.diagnostic);
            for (const auto handle : added_handles) {
                runtime.skipped_actors.insert(handle.to_ull());
            }
            if (update.status == render::viewer::ObjectVisualRefreshStatus::failed) {
                runtime.scene_installed = false;
                return false;
            }
        }
    }

    viewer.set_area_day_night_autoplay(false);
    viewer.set_area_day_night_elapsed_seconds(
        compute_live_day_night_elapsed_seconds(session.module_time, session.last_pose_tick), false);

    // Sample interpolated poses & apply batch spatial + animation updates + follow camera.
    if (build_live_scene_frame_updates(session, render_time_s, runtime.camera, runtime.frame_updates)) {
        if (!runtime.frame_updates.spatial_rows.empty()) {
            (void)viewer.update_area_object_spatial_states(runtime.frame_updates.spatial_rows);
        }
        if (!runtime.frame_updates.creature_animations.empty()) {
            (void)viewer.update_area_creature_animations(runtime.frame_updates.creature_animations);
        }
        if (!runtime.frame_updates.door_animations.empty()) {
            (void)viewer.update_area_door_animations(runtime.frame_updates.door_animations);
        }
        apply_live_preview_camera(viewer.camera(), runtime.camera);
    }

    return runtime.scene_installed;
}

} // namespace nw::toolset
