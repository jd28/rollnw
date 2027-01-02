#include "live_play_runtime.hpp"

#include <nw/formats/Tileset.hpp>
#include <nw/gameplay/actions.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/ModelCache.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/log.hpp>
#include <nw/nav/NavGeometry.hpp>
#include <nw/nav/NavObstacleInputs.hpp>
#include <nw/objects/AreaTransforms.hpp>
#include <nw/objects/Equips.hpp>
#include <nw/render/nwn/model_loader.hpp>
#include <nw/render/projectile_motion.hpp>
#include <nw/render/viewer/area_lighting.hpp>
#include <nw/render/viewer/visual_playback.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_world.hpp>
#include <nw/smalls/runtime.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <limits>
#include <ranges>
#include <utility>

namespace nw::toolset {
namespace {

constexpr size_t k_max_actor_inserts_per_frame = 16;
constexpr size_t k_max_actor_removals_per_frame = 128;

[[nodiscard]] double live_ticks_per_second(const ModuleTimeConfig& config) noexcept
{
    const auto rate = config.ticks_per_second;
    return rate >= 1 && rate <= 1000 ? static_cast<double>(rate) : 60.0;
}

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

// Keep the dead actor's handle for picking. A fixed treasure model needs
// neither the former body parts nor the actor's equipment.
bool prepare_treasure_model(const ResourceManager& resman, uint8_t row, ObjectHandle actor,
    CreatureModelSelection selection, glm::vec3 position, glm::vec3 orientation,
    std::vector<CreatureModelBinding>& creatures, render::viewer::PreparedAreaObject& out)
{
    auto& rt = kernel::runtime();
    const auto profile = rt.profile_module_for_hook("treasure_model_resource");
    if (profile.empty()) { return false; }
    const auto result = rt.execute_script(profile, "treasure_model_resource", {smalls::Value::make_int(row)});
    if (!result.ok() || result.value.type_id != rt.string_type() || result.value.storage != smalls::ValueStorage::heap) { return false; }
    const auto name = rt.get_string_view(result.value.data.hptr);
    if (name.empty() || name.size() > Resref::maximum_size || !resman.contains({Resref{name}, ResourceType::mdl})) { return false; }
    out.visual.owner = actor;
    out.visual.appearance = selection.appearance;
    out.visual.body_variant = selection.body_variant;
    out.spatial = {position, orientation, glm::vec3{1.0f}};
    out.creature = static_cast<uint32_t>(creatures.size());
    auto& binding = creatures.emplace_back();
    binding.selection = selection;
    binding.model = std::string{name};
    binding.display.models.push_back(binding.model);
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
    if (owner.type == ObjectType::item || owner.type == ObjectType::placeable || owner.type == ObjectType::door) {
        std::erase_if(visual.models, [&](const ObjectVisualModel& row) {
            return row.model.empty() || !resman.contains({row.model, ResourceType::mdl});
        });
        if (visual.models.empty()) {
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
                && (in.door_side <= 1u || in.door_side == k_live_door_side_auto)
                && (in.target == ObjectHandle{} || in.target.type == ObjectType::door)) {
                outputs[i] = LiveActionRequest{
                    .kind = server::SimCommandKind::interact_door,
                    .target = in.target,
                    .param0 = static_cast<int32_t>(in.door_index),
                    .param1 = -1,
                    .param2 = (in.door_side == k_live_door_side_auto) ? -1 : static_cast<int32_t>(in.door_side),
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

        case LiveWorldClickKind::remains:
            if (in.target.type == ObjectType::creature && in.target.id != object_invalid) {
                outputs[i] = LiveActionRequest{.kind = server::SimCommandKind::loot, .target = in.target, .flags = uint8_t(server::LootOperation::open_remains)};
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

bool compute_live_hold_steer_axis(const glm::vec3& actor_position,
    const glm::vec3& cursor_ground_point,
    glm::vec2& out_world_axis) noexcept
{
    out_world_axis = glm::vec2{0.0f};
    if (!finite_vec3(actor_position) || !finite_vec3(cursor_ground_point)) {
        return false;
    }
    const glm::vec2 delta{
        cursor_ground_point.x - actor_position.x,
        cursor_ground_point.y - actor_position.y,
    };
    const float dist_sq = delta.x * delta.x + delta.y * delta.y;
    if (!std::isfinite(dist_sq) || dist_sq < k_live_hold_steer_deadzone_m * k_live_hold_steer_deadzone_m) {
        return false;
    }
    const float inv_dist = 1.0f / std::sqrt(dist_sq);
    out_world_axis = delta * inv_dist;
    return true;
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

void emit_potion_healing(render::viewer::PreviewScene& scene, glm::vec3 position)
{
    using namespace render;
    // One immutable recipe, no scene pointers retained. Transient model
    // replacements can reorder the particle rows between uses.
    static const auto recipe = [] {
        auto data = std::make_shared<viewer::SceneParticleDefinition>();
        auto& effect = data->import.effect;
        effect.materials.push_back({.texture = "fxpa_flare", .blend = ParticleBlendMode::additive});
        auto& pulse = effect.emitters.emplace_back();
        pulse.emission = {.mode = ParticleEmissionMode::event_burst, .rate = 30};
        pulse.region = {ParticleSpawnRegionType::rect, {88.0f, 88.0f}}; // Spawn extents are in centimetres.
        pulse.initial.lifetime = {1.15f, 1.15f};
        pulse.initial.speed = {1.2f, 1.85f};
        pulse.initial.spread_radians = 0.24f;
        pulse.initial.size_x = pulse.initial.size_y = {0.52f, 0.52f};
        pulse.over_life.size_x.keys = pulse.over_life.size_y.keys = {{0, 0.52f}, {0.45f, 0.38f}, {1, 0.06f}};
        pulse.initial.color = {0.24f, 1.0f, 0.52f, 1.0f};
        pulse.over_life.alpha.keys = {{0, 0}, {0.15f, 1}, {0.65f, 0.85f}, {1, 0}};
        pulse.max_particles = 30;
        data->compiled = compile_particle_effect(effect);
        return data;
    }();
    auto& rows = scene.particles;
    const auto found = std::ranges::find(rows, recipe, &viewer::SceneParticleSystem::definition);
    auto& row = found == rows.end() ? rows.emplace_back(recipe) : *found;
    auto& emitter = row.system.emitters.front();
    emitter.prev_world_pos = position + glm::vec3{0, 0, 0.25f};
    emitter.world_transform[3] = glm::vec4{emitter.prev_world_pos, 1};
    trigger_particle_emitter(row.system, 0);
}

namespace {

// Only the first use in a scene reads the profile and compiles local art.
render::viewer::SceneVisualRecipe import_visual(const std::string& name, std::string socket, bool attached, float size = 1.f, float light_scale = 1.f)
{
    using namespace render::viewer;
    if (name.empty() || name.size() > Resref::maximum_size
        || !kernel::resman().contains({Resref{name}, ResourceType::mdl})) { return {}; }
    const auto mdl = kernel::models().acquire(name);
    if (!mdl) { return {}; }
    const auto clip = preferred_model_animation_name(*mdl, PreferredModelAnimationContext::sequence_effect);
    const auto* animation = mdl->model.find_animation(clip);
    auto data = std::make_shared<SceneParticleDefinition>();
    data->import = model::import_particle_effect(*mdl, clip, false);
    if (data->import.effect.emitters.empty()) { return {}; }
    if (attached) {
        for (auto& emitter : data->import.effect.emitters) {
            emitter.simulation_space = render::ParticleSimulationSpace::local;
            if (size == 1.f) { continue; }
            // Bake the scale into the source tracks once, before compilation.
            for (auto* range : {&emitter.initial.size_x, &emitter.initial.size_y}) {
                range->min *= size;
                range->max *= size;
            }
            auto& spawn = emitter.spawn_over_time;
            for (auto* track : {&emitter.over_life.size_x, &emitter.over_life.size_y,
                     &spawn.size_start_x, &spawn.size_end_x, &spawn.size_start_y, &spawn.size_end_y}) {
                for (auto& key : track->keys) {
                    key.value *= size;
                }
            }
        }
    }
    SceneVisualRecipe recipe;
    if (animation) { recipe.emitter_positions = prepare_emitter_paths(*mdl, *animation, data->import.effect.emitters); }
    data->compiled = render::compile_particle_effect(data->import.effect);
    if (data->compiled.effect.emitters.empty()) { return {}; }
    const float duration = animation && std::isfinite(animation->length) && animation->length > 0.0f
        ? animation->length
        : 1.0f;
    recipe.particles = std::move(data);
    recipe.target_socket = std::move(socket);
    recipe.duration = duration;
    if (attached) {
        recipe.lights = render::nwn::import_nwn_effect_lights(*mdl, animation);
        for (auto& light : recipe.lights) {
            light.base.intensity *= light_scale;
        }
    }
    return recipe;
}

std::string recipe_text(const smalls::Value& row, std::string_view field)
{
    auto& rt = kernel::runtime();
    const auto value = rt.read_struct_field(row.data.hptr, row.type_id, field);
    if (value.type_id != rt.string_type() || value.storage != smalls::ValueStorage::heap || !value.data.hptr.value) { return {}; }
    return std::string{rt.get_string_view(value.data.hptr)};
}

Resref recipe_sound(const smalls::Value& row, std::string_view field)
{
    const auto name = recipe_text(row, field);
    return name.empty() || name.size() > Resref::maximum_size ? Resref{} : Resref{name};
}

bool valid_recipe(const smalls::ExecutionResult& result, size_t fields)
{
    const auto& row = result.value;
    if (!result.ok() || row.storage != smalls::ValueStorage::heap || !row.data.hptr.value) { return false; }
    const auto* shape = kernel::runtime().get_struct_def(row.type_id);
    return shape && shape->field_count == fields;
}

render::viewer::SceneVisualRecipe load_visual_recipe(int32_t visual, bool attached)
{
    auto& rt = kernel::runtime();
    const auto profile = rt.profile_module_for_hook("visual_recipe");
    if (profile.empty()) { return {}; }
    const auto result = rt.execute_script(profile, "visual_recipe", {smalls::Value::make_int(visual)});
    if (!valid_recipe(result, 5)) { return {}; }
    const auto& row = result.value;
    const auto path = rt.read_struct_field(row.data.hptr, row.type_id, "burst_up");
    if (path.type_id != rt.bool_type()) { return {}; }
    auto source = recipe_text(row, "source_socket");
    auto recipe = import_visual(recipe_text(row, "model"), recipe_text(row, "target_socket"), attached);
    recipe.source_socket = std::move(source);
    recipe.burst_up = path.data.bval;
    recipe.sound = recipe_sound(row, "sound");
    return recipe;
}

render::viewer::SceneCastRecipe load_cast_recipe(int32_t domain, int32_t ability)
{
    auto& rt = kernel::runtime();
    const auto profile = rt.profile_module_for_hook("cast_recipe");
    if (profile.empty()) { return {}; }
    const auto result = rt.execute_script(profile, "cast_recipe", {smalls::Value::make_int(domain), smalls::Value::make_int(ability)});
    const bool extended = valid_recipe(result, 14);
    if (!extended && !valid_recipe(result, 11)) { return {}; }
    const auto& row = result.value;
    float follow = 0.f;
    float size = 1.f;
    float light_scale = 1.f;
    if (extended) {
        const auto read = [&](std::string_view field, float& value) {
            const auto v = rt.read_struct_field(row.data.hptr, row.type_id, field);
            if (v.type_id != rt.float_type() || !std::isfinite(v.data.fval) || v.data.fval < 0.f) { return false; }
            value = v.data.fval;
            return true;
        };
        if (!read("follow_through", follow) || follow > 10.f
            || !read("hand_size", size) || size > 16.f
            || !read("light_scale", light_scale) || light_scale > 16.f) { return {}; }
    }
    const auto split = rt.read_struct_field(row.data.hptr, row.type_id, "conjure_fraction");
    if (split.type_id != rt.float_type() || !std::isfinite(split.data.fval)
        || split.data.fval < 0.0f || split.data.fval > 1.0f) { return {}; }
    const auto conjure = recipe_text(row, "conjure");
    const auto cast = recipe_text(row, "cast");
    const auto conjure_socket = recipe_text(row, "conjure_socket");
    const auto cast_socket = recipe_text(row, "cast_socket");
    auto hand = import_visual(conjure, conjure_socket, true, size, light_scale);
    auto release = cast == conjure && cast_socket == conjure_socket
        ? hand
        : import_visual(cast, cast_socket, true, size, light_scale);
    render::viewer::SceneCastRecipe phases{
        split.data.fval,
        std::move(hand), std::move(release),
        {recipe_sound(row, "male_voice"), recipe_sound(row, "female_voice")},
        recipe_text(row, "conjure_clip"), recipe_text(row, "cast_clip"), follow};
    phases.conjure.sound = recipe_sound(row, "conjure_sound");
    phases.cast.sound = recipe_sound(row, "cast_sound");
    return phases;
}

} // namespace

void sync_effect_visuals(render::viewer::PreviewScene& scene, std::span<const EffectVisual> effects)
{
    using namespace render::viewer;
    if (effects.empty() && scene.attached_recipes.empty()) { return; }
    if (scene.runtime_update_indices_dirty) { scene.rebuild_runtime_update_indices(); }
    effects = effects.first(std::min(effects.size(), effect_visual_limit));

    // A refresh or repeated pose keeps the existing particles and animation clock.
    std::array<bool, effect_visual_limit> retained{};
    std::erase_if(scene.particles, [&](const SceneParticleSystem& row) {
        if (!row.playback || !row.playback->persistent) { return false; }
        const EffectVisual key{row.playback->target, row.playback->visual};
        const auto found = std::ranges::find(effects, key);
        if (found == effects.end()) { return true; }
        retained[found - effects.begin()] = true;
        return false;
    });
    for (size_t i = 0; i < effects.size(); ++i) {
        const auto& effect = effects[i];
        if (retained[i] || effect.visual < 0) { continue; }
        auto [it, added] = scene.attached_recipes.try_emplace(effect.visual);
        if (added) { it->second = load_visual_recipe(effect.visual, true); }
        const auto& recipe = it->second;
        glm::mat4 root{1.0f};
        if (!recipe.particles || !visual_anchor_transform(scene, effect.target, recipe.target_socket, root)) { continue; }
        auto& row = scene.particles.emplace_back(recipe.particles);
        row.playback = SceneVisualPlayback{.target = effect.target, .duration = recipe.duration, .visual = effect.visual, .persistent = true};
        row.particle_animation_length = recipe.duration;
        position_visual_emitters(row.system, recipe.emitter_positions, root, 0.f, true);
    }
}

void play_visuals(render::viewer::PreviewScene& scene, std::span<const VisualCue> cues, PlaySounds& sounds)
{
    using namespace render;
    using namespace render::viewer;
    if (cues.empty()) { return; }
    if (scene.runtime_update_indices_dirty) { scene.rebuild_runtime_update_indices(); }
    auto& rows = scene.particles;
    size_t cursor = 0;
    size_t playback_count = 0;
    for (const auto& cue : cues) {
        if (cue.visual < 0 || !finite_vec3(cue.origin) || !finite_vec3(cue.destination)) { continue; }
        auto it = scene.visual_recipes.find(cue.visual);
        if (it == scene.visual_recipes.end()) {
            auto recipe = load_visual_recipe(cue.visual, false);
            if (!recipe.particles && recipe.sound.empty()) { continue; }
            it = scene.visual_recipes.emplace(cue.visual, std::move(recipe)).first;
        }
        const auto& recipe = it->second;
        const bool traveling = cue.flight_ticks > 0;
        const float flight = float(cue.flight_ticks) / gameplay::action_ticks_per_second;
        if (!recipe.sound.empty() && sounds.size() < live_recent_event_limit) {
            sounds.push_back({.resource = recipe.sound, .duration_seconds = flight});
        }
        if (!recipe.particles) { continue; }
        const auto target = cue.target.type == ObjectType::area ? cue.destination
                                                                : visual_anchor(scene, cue.target, recipe.target_socket, cue.destination + glm::vec3{0, 0, 1.0f});
        const auto origin = traveling
            ? visual_anchor(scene, cue.source, recipe.source_socket, cue.origin + glm::vec3{0, 0, 1.25f})
            : target;
        // Reuse only completed systems. Multiple missiles can share a recipe
        // but must never share their positions, clocks or particle tails.
        while (cursor < rows.size()) {
            const auto& row = rows[cursor];
            if (row.playback && !row.playback->persistent) {
                ++playback_count;
                if (row.playback->cast_key == UINT64_MAX && row.animation_time >= row.playback->duration && row.system.particles.core.position.empty()) { break; }
            }
            ++cursor;
        }
        if (cursor == rows.size()) {
            // Bound outstanding effects across batches, including long flights.
            if (playback_count >= live_recent_event_limit) { break; }
            rows.emplace_back(recipe.particles);
            ++playback_count;
        } else {
            rows[cursor] = SceneParticleSystem{recipe.particles};
        }
        auto& row = rows[cursor];
        const auto control = recipe.burst_up ? projectile_burst_control(origin, target, float(cursor) * 12.9898f) : origin;
        const float duration = traveling ? flight : recipe.duration;
        row.playback = SceneVisualPlayback{cue.target, origin, target, control, duration, cue.visual, traveling};
        position_visual_emitters(row.system, recipe.emitter_positions, glm::translate(glm::mat4{1.0f}, origin), 0.f, true);
        if (traveling) { start_projectile_particles(row.system); }
        if (recipe.particles->import.effect_events.empty()) {
            for (size_t i = 0; i < row.system.emitters.size(); ++i) {
                if (row.system.effect->emitters[i].emission.mode == ParticleEmissionMode::event_burst) {
                    trigger_particle_emitter(row.system, static_cast<uint16_t>(i));
                }
            }
        }
        ++cursor;
    }
}

void apply_cast_animation(render::viewer::AreaCreatureAnimationInput& input, float seconds,
    int32_t domain, int32_t ability, uint32_t duration_ticks, render::viewer::PreviewScene* scene)
{
    using Action = render::viewer::AreaCreatureActionAnimation;
    const auto& motions = creature_animations();
    float conjure = motions[CreatureMotion::conjure].duration;
    float total = conjure + motions[CreatureMotion::cast].duration;
    input.cast_key = UINT64_MAX;
    if (scene && ability >= 0 && domain >= 0 && domain <= 3) {
        const auto key = (uint64_t(domain) << 32) | uint32_t(ability);
        auto [it, added] = scene->cast_recipes.try_emplace(key);
        if (added) { it->second = load_cast_recipe(domain, ability); }
        if (it->second.conjure_fraction >= 0.0f) {
            if (duration_ticks) { total = float(duration_ticks) / gameplay::action_ticks_per_second; }
            conjure = total * it->second.conjure_fraction;
            input.cast_key = key;
        }
    }
    const bool releasing = seconds >= conjure && total > conjure;
    input.combat_ready = false;
    input.action = releasing ? Action::cast : Action::conjure;
    input.action_duration = releasing ? total - conjure : conjure;
    input.action_time = std::min(input.action_duration, releasing ? seconds - conjure : seconds);
}

// Both F9 and live supply the complete animation batch. Casting particles are
// owned by the current phase. Cancellation or disappearance removes them
// immediately, without touching already released projectiles.
void sync_cast_visuals(render::viewer::PreviewScene& scene, std::span<const render::viewer::AreaCreatureAnimationInput> animations, PlaySounds& sounds)
{
    using namespace render::viewer;
    if (scene.cast_recipes.empty() || (scene.casts.empty() && std::ranges::none_of(animations, [](const auto& input) { return input.cast_key != UINT64_MAX; }))) { return; }
    using Action = AreaCreatureActionAnimation;
    const float blend = creature_animations()[CreatureMotion::cast].delay;
    auto& casts = scene.casts;
    size_t retained = 0;
    for (auto cast : casts) {
        const auto it = std::ranges::find(animations, cast.owner, &AreaCreatureAnimationInput::owner);
        if (it != animations.end() && it->cast_key == cast.key && cast.recovery < 0.f) {
            // The chant and conjuring audio can continue through the gesture.
            if (!cast.releasing && it->action == Action::cast) {
                const auto& phases = scene.cast_recipes.at(cast.key);
                if (!phases.conjure.particles || phases.cast.particles != phases.conjure.particles) { continue; }
                // The gesture changes but the attached system stays alive.
                if (!phases.cast.sound.empty()) { sounds.push_back({phases.cast.sound, it->owner, it->action_time}); }
                cast.releasing = true;
                cast.duration = it->action_duration;
                cast.stage_time = 0.f;
            }
            if (cast.releasing == (it->action == Action::cast) && it->action_time >= cast.stage_time) {
                cast.stage_time = it->action_time;
                casts[retained++] = cast;
                continue;
            }
        }
        if (cast.recovery < 0.f) {
            sounds.push_back({.resource = {}, .caster = cast.owner});
            cast.recovery = 0.f;
        }
        if (it == animations.end() || it->action != Action::none || it->locomotion == AreaCreatureLocomotion::dead || !cast.releasing) { continue; }
        // Only a confirmed impact can extend the gesture beyond the usual
        // blend. Interruption near the last key must also drop the light.
        const float follow = scene.cast_recipes.at(cast.key).follow_through;
        if (follow > 0.f) {
            if (!it->cast_applied || it->locomotion != AreaCreatureLocomotion::idle || it->combat_ready) { continue; }
        } else if (cast.stage_time + blend < cast.duration) {
            continue;
        }
        if (cast.recovery < follow + blend) { casts[retained++] = cast; }
    }
    casts.resize(retained);
    size_t count = 0;
    auto write = scene.particles.begin();
    for (auto it = scene.particles.begin(); it != scene.particles.end(); ++it) {
        if (it->playback) {
            auto& playback = *it->playback;
            if (playback.cast_key != UINT64_MAX) {
                const auto active = std::ranges::find(casts, playback.target, &SceneCastState::owner);
                if (active == casts.end() || active->key != playback.cast_key) { continue; }
                const auto& phases = scene.cast_recipes.at(active->key);
                const float release = playback.duration - phases.follow_through;
                playback.releasing = active->releasing;
                if (active->recovery >= 0.f) {
                    // With no follow-through, keep the final shared hand
                    // pose for the first frame of the outgoing projectile.
                    if (phases.follow_through > 0.f) {
                        if (active->recovery >= phases.follow_through) { continue; }
                    } else if (phases.cast.particles != phases.conjure.particles || playback.stage_time >= release) {
                        continue;
                    }
                    playback.stage_time = release + active->recovery;
                } else {
                    playback.stage_time = active->stage_time;
                    if (active->releasing) { playback.stage_time += release - active->duration; }
                }
                ++count;
            } else if (!playback.persistent && (it->animation_time < playback.duration || !it->system.particles.core.position.empty())) {
                ++count;
            }
        }
        if (write != it) { *write = std::move(*it); }
        ++write;
    }
    scene.particles.erase(write, scene.particles.end());
    for (const auto& input : animations) {
        if (input.cast_key == UINT64_MAX || casts.size() >= live_recent_event_limit
            || std::ranges::find(casts, input.owner, &SceneCastState::owner) != casts.end()) { continue; }
        const bool releasing = input.action == Action::cast;
        const auto& phases = scene.cast_recipes.at(input.cast_key);
        const auto& recipe = releasing ? phases.cast : phases.conjure;
        casts.push_back({input.owner, input.cast_key, input.action_time, input.action_duration, releasing});
        if (!recipe.sound.empty()) {
            sounds.push_back({recipe.sound, input.owner, input.action_time});
        }
        if (!releasing) {
            const auto& models = scene.area_object_model_indices;
            const auto model = std::ranges::lower_bound(models, input.owner, std::less<>{}, &AreaObjectModelIndexEntry::object);
            if (model != models.end() && model->object == input.owner && model->model_index < scene.static_area_model_info.size()) {
                const auto variant = scene.static_area_model_info[model->model_index].body_variant;
                const auto voice = phases.voices[variant == 1 ? 1 : 0];
                if (!voice.empty()) { sounds.push_back({voice, input.owner, input.action_time}); }
            }
        }
        if (!recipe.particles || count >= live_recent_event_limit) { continue; }
        auto& row = scene.particles.emplace_back(recipe.particles);
        const bool continuous = !releasing && phases.conjure_fraction > 0.f && phases.cast.particles == phases.conjure.particles;
        const float duration = (continuous ? input.action_duration / phases.conjure_fraction : input.action_duration)
            + (continuous || releasing ? phases.follow_through : 0.f);
        row.playback = SceneVisualPlayback{.target = input.owner, .duration = duration, .cast_key = input.cast_key, .releasing = releasing, .stage_time = input.action_time};
        ++count;
    }
}

void apply_item_animation(render::viewer::AreaCreatureAnimationInput& input, uint16_t pose) noexcept
{
    using Action = render::viewer::AreaCreatureActionAnimation;
    constexpr std::array clips{Action::none, Action::pickup, Action::draw_right, Action::draw_left};
    input.combat_ready = false;
    if (gameplay::is_drink_pose(pose)) {
        input.action = Action::drink;
        input.combat_ready = (pose & gameplay::drink_pose_guard) != 0;
        pose &= gameplay::drink_pose_tick_mask;
    } else {
        input.action = clips[pose >> 14];
    }
    input.action_time = static_cast<float>(pose & gameplay::item_pose_tick_mask) / gameplay::action_ticks_per_second;
}

bool build_live_scene_frame_updates(const LivePlaySession& session,
    double render_time_s,
    PreviewCameraState& camera,
    LiveSceneFrameUpdates& out, render::viewer::PreviewScene* scene)
{
    out.poses.clear();
    out.damage.clear();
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

    const double tick = compute_live_continuous_tick(session, render_time_s);
    const double ticks_per_second = live_ticks_per_second(session.module_time);
    const auto& motions = creature_animations();
    out.spatial_rows.reserve(pose_count);
    out.creature_animations.reserve(pose_count);

    for (size_t i = 0; i < pose_count; ++i) {
        const auto& pose = out.poses[i];
        if (pose.actor == ObjectHandle{} || !finite_vec3(pose.position)
            || !std::isfinite(pose.yaw)) {
            continue;
        }

        if (pose.pose_flags & server::pose_flag_decayed) { continue; }
        out.spatial_rows.push_back(nw::ObjectSpatialState{
            .owner = pose.actor,
            .area = session.area_handle.id,
            .position = pose.position,
            .orientation = {std::cos(pose.yaw), std::sin(pose.yaw), 0.0f},
            .scale = pose.scale,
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
            // Simulation results are authoritative. Only presentation is offset
            // to match the selected profile's contact and recovery windows.
            using Action = render::viewer::AreaCreatureActionAnimation;
            using Loc = render::viewer::AreaCreatureLocomotion;
            const auto& actor = session.actors[i];
            auto& animation = out.creature_animations.back();
            animation.alternate_guard = actor.alternate_guard;
            animation.cast_applied = actor.cast_applied;
            const auto elapsed = [&](uint64_t start) {
                return static_cast<float>((tick - static_cast<double>(start)) / ticks_per_second);
            };
            // Use the same clock as the reaction, even when a swing or movement
            // wins animation priority. A miss never replaces a pending hit.
            for (const auto& hit : actor.damage) {
                if (hit.tick == UINT64_MAX) { break; }
                const auto& contact = motions[hit.lethal ? CreatureMotion::fall : CreatureMotion::flinch];
                const float age = elapsed(hit.tick) - (hit.at_contact ? 0.0f : contact.delay);
                constexpr float lifetime = 1.0f;
                if (age >= 0.0f && age < lifetime) {
                    out.damage.push_back({static_cast<uint32_t>(i), age / lifetime, hit.amount, hit.critical});
                }
            }
            if (locomotion == Loc::dead && actor.death_tick != UINT64_MAX) {
                const auto& fall = motions[CreatureMotion::fall];
                const float age = actor.lethal ? elapsed(actor.reaction_tick) - (actor.reaction_at_contact ? 0.0f : fall.delay) : elapsed(actor.death_tick);
                if (age < 0) {
                    animation.locomotion = Loc::idle;
                    animation.combat_ready = true;
                } else if (age < fall.duration) {
                    animation.action = Action::fall;
                    animation.action_time = age;
                }
            } else if (locomotion != Loc::dead && actor.current.action_phase == static_cast<uint8_t>(gameplay::ActionPhase::casting)
                && actor.cast_tick != UINT64_MAX) {
                const auto& cast = actor.current.cast;
                // Release events start projectiles immediately. Use the same
                // clock for the gesture, leaving position interpolation alone.
                const auto now = compute_live_continuous_tick(session, render_time_s + live_interpolation_delay_s);
                const auto cast_seconds = static_cast<float>((now - double(actor.cast_tick)) / ticks_per_second);
                apply_cast_animation(animation, std::max(0.f, cast_seconds),
                    cast.domain, cast.ability, cast.duration_ticks, scene);
            } else if (pose.item_pose && (locomotion == Loc::idle || (locomotion != Loc::dead && gameplay::is_drink_pose(pose.item_pose)))) {
                apply_item_animation(animation, pose.item_pose);
            } else if (locomotion == Loc::idle) {
                animation.combat_ready = pose.action_kind == static_cast<uint8_t>(gameplay::ActionKind::attack)
                    && pose.action_phase == static_cast<uint8_t>(gameplay::ActionPhase::attacking);
                const auto cue = [&](uint64_t start, CreatureMotion motion, Action action) {
                    if (start == UINT64_MAX) { return false; }
                    const auto& window = motions[motion];
                    const float age = elapsed(start) - (action == Action::flinch && actor.reaction_at_contact ? 0.0f : window.delay);
                    // Each swing starts in the previous guard and ends in the new one.
                    if (action == Action::swing && age < window.duration) {
                        animation.alternate_guard = actor.windup_tick == UINT64_MAX ? !actor.alternate_guard : actor.alternate_guard;
                    }
                    if (age < 0 || age >= window.duration) { return false; }
                    animation.action = action;
                    animation.action_time = age;
                    return true;
                };
                const auto swing = actor.windup_tick != UINT64_MAX ? actor.windup_tick : actor.swing_tick;
                if (!cue(swing, CreatureMotion::swing, Action::swing)) {
                    cue(actor.reaction_tick, actor.dodged ? CreatureMotion::dodge : CreatureMotion::flinch,
                        actor.dodged ? Action::dodge : Action::flinch);
                }
            }
        }

        if (pose.actor == session.controlled_actor) {
            camera.focus = pose.position + glm::vec3{0.0f, 0.0f, k_live_camera_focus_height_offset * pose.scale.z};
            if (!out.has_camera_heading) {
                camera.yaw = pose.yaw;
                out.has_camera_heading = true;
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

float compute_live_day_night_elapsed_seconds_continuous(
    const ModuleTimeConfig& config,
    double continuous_tick) noexcept
{
    const auto time = config.normalized();
    const double hour = time.hour_after(time.start_hour, continuous_tick / static_cast<double>(time.ticks_per_second));
    const double cycle_t = time.phase_at_hour(hour);
    return render::viewer::normalize_area_day_night_elapsed_seconds(
        static_cast<float>(cycle_t) * render::viewer::kAreaDayNightCycleSeconds);
}

bool compute_live_day_night_elapsed_seconds_batch(const ModuleTimeConfig& config,
    std::span<const uint64_t> ticks,
    std::span<float> out_elapsed) noexcept
{
    if (ticks.size() != out_elapsed.size()) {
        std::fill(out_elapsed.begin(), out_elapsed.end(), 0.0f);
        return false;
    }

    for (size_t i = 0; i < ticks.size(); ++i) {
        out_elapsed[i] = compute_live_day_night_elapsed_seconds_continuous(
            config, static_cast<double>(ticks[i]));
    }
    return true;
}

float compute_live_day_night_elapsed_seconds(const ModuleTimeConfig& config, uint64_t tick) noexcept
{
    float out = 0.0f;
    (void)compute_live_day_night_elapsed_seconds_batch(config, std::span{&tick, 1}, std::span{&out, 1});
    return out;
}

void project_live_damage_numbers(const LiveSceneFrameUpdates& frame, ObjectHandle controlled_actor,
    const render::viewer::ViewerSession& viewer, render::viewer::ViewerViewport viewport,
    std::vector<LiveDamageNumber>& out)
{
    out.clear();
    const auto* scene = viewer.scene();
    if (frame.damage.empty() || !viewport.valid() || !scene || !scene->area_render_scene
        || scene->runtime_update_indices_dirty) { return; }

    const auto& area = *scene->area_render_scene;
    const auto& models = scene->area_object_model_indices;
    const auto vp = viewer.camera().get_projection_matrix() * viewer.camera().get_view_matrix();
    const glm::vec2 extent{viewport.width, viewport.height};
    // Hits are grouped by dense pose index. Project once for the whole group.
    size_t first = 0;
    while (first < frame.damage.size()) {
        const auto idx = frame.damage[first].pose_index;
        const size_t start = first++;
        while (first < frame.damage.size() && frame.damage[first].pose_index == idx) {
            ++first;
        }
        if (idx >= frame.poses.size()) { continue; }
        const auto& pose = frame.poses[idx];
        const auto roots = std::ranges::equal_range(models, pose.actor, std::less<>{},
            &render::viewer::AreaObjectModelIndexEntry::object);
        float top = -std::numeric_limits<float>::infinity();
        const auto include_model = [&](uint32_t index) {
            const auto record = area.record_index_for_render_model(index);
            if (record < area.bounds().size() && viewer.area_record_visible(record)) {
                top = std::max(top, area.bounds()[record].max.z);
            }
        };
        for (const auto& root : roots) {
            include_model(root.model_index);
            // A multipart creature's root can be an invisible skeleton. Its
            // body parts have their own animated bounds and visibility bits.
            const auto& offsets = scene->attachment_owner_offsets;
            if (root.model_index + 1 >= offsets.size()) { continue; }
            for (auto j = offsets[root.model_index]; j < offsets[root.model_index + 1]; ++j) {
                const auto& binding = scene->model_attachments[scene->attachment_owner_binding_indices[j]];
                if (const auto* child = scene->model_instances.get(binding.child_instance_handle)) {
                    include_model(child->render_model_index);
                }
            }
        }
        if (!std::isfinite(top)) { continue; }
        const glm::vec4 clip = vp * glm::vec4{pose.position.x, pose.position.y, top, 1.0f};
        if (!(clip.w > 0.0f && clip.z >= 0.0f && clip.z <= clip.w
                && std::abs(clip.x) <= clip.w && std::abs(clip.y) <= clip.w)) { continue; }
        const glm::vec2 pixel = (glm::vec2{clip} / clip.w + 1.0f) * 0.5f * extent;
        float previous_y = pixel.y + 32.0f;
        for (size_t i = start; i < first; ++i) {
            const auto& hit = frame.damage[i];
            const float y = std::min(previous_y - 32.0f, pixel.y - 52.0f * hit.progress);
            out.push_back({{pixel.x, y}, hit.progress, hit.amount, pose.actor == controlled_actor, hit.critical});
            previous_y = y;
        }
    }
}

double compute_live_continuous_tick(const LivePlaySession& session, double render_time_s) noexcept
{
    if (!session.has_pose_tick) {
        return 0.0;
    }
    const double last_tick = static_cast<double>(session.last_pose_tick);
    if (session.paused || !session.has_pose_clock_origin || !std::isfinite(render_time_s)) {
        return last_tick;
    }
    const double estimated = (render_time_s - session.pose_clock_origin_s) * live_ticks_per_second(session.module_time);
    if (!std::isfinite(estimated)) {
        return last_tick;
    }
    const double min_tick = std::max(0.0, last_tick - 6.0);
    const double max_tick = last_tick + 6.0;
    return std::clamp(estimated, min_tick, max_tick);
}

void apply_live_preview_camera(render::viewer::Camera& target,
    const PreviewCameraState& source) noexcept
{
    const auto focus = source.orbit_focus();
    const float distance = source.view_distance();
    if (!finite_vec3(focus) || !std::isfinite(distance)
        || distance <= 0.0f || !std::isfinite(source.yaw)
        || !std::isfinite(source.pitch)) {
        return;
    }
    target.set_orbit_view(
        focus,
        distance,
        glm::degrees(source.yaw) + 180.0f,
        glm::degrees(-source.view_pitch()));
}

void apply_live_preview_camera_with_occlusion(render::viewer::ViewerSession& viewer,
    const PreviewCameraState& source,
    ObjectHandle controlled_actor,
    float dt_seconds,
    const physics::PhysicsWorldState* physics_world,
    physics::PhysicsCameraState* camera_physics_state,
    bool reset_camera_smoothing) noexcept
{
    const auto focus = source.orbit_focus();
    const float distance = source.view_distance();
    if (!finite_vec3(focus) || !std::isfinite(distance)
        || distance <= 0.0f || !std::isfinite(source.yaw)
        || !std::isfinite(source.pitch)) {
        return;
    }

    const float orbit_yaw_deg = glm::degrees(source.yaw) + 180.0f;
    const float orbit_pitch_deg = std::clamp(glm::degrees(-source.view_pitch()), -85.0f, 85.0f);

    const float yaw_rad = glm::radians(orbit_yaw_deg);
    float pitch_rad = glm::radians(orbit_pitch_deg);
    const float floor_cutoff = focus.z - k_live_camera_focus_height_offset + 0.5f;
    const glm::vec2 bearing{-std::cos(yaw_rad), -std::sin(yaw_rad)};
    const physics::PhysicsCameraConfig cam_cfg{.mode = physics::PhysicsCameraMode::crpg_free, .zoom_tau_s = 0.0f};
    if (const auto* scene = viewer.scene(); scene && scene->area_render_scene) {
        // Sample the player's orbit, never the displaced eye. A nearby facade
        // lifts the view by at most one probe radius without accumulating lag.
        constexpr float approach_distance = 1.25f;
        const glm::vec3 axis{bearing * std::cos(pitch_rad), -std::sin(pitch_rad)};
        const render::viewer::CameraOcclusionQuery contact{
            .camera_position = focus - distance * axis,
            .focus_position = focus,
            .floor_cutoff_z = floor_cutoff,
            .probe_radius = approach_distance,
        };
        float clearance = 1.0f;
        render::viewer::measure_camera_tile_clearances(std::span{&contact, 1}, *scene->area_render_scene,
            *scene, std::span{&clearance, 1});
        const float lift = cam_cfg.probe_radius * (1.0f - glm::smoothstep(0.0f, 1.0f, clearance));
        pitch_rad = std::min(glm::radians(85.0f), pitch_rad + lift / distance);
    }
    const float cos_pitch = std::cos(pitch_rad);
    const glm::vec3 forward{bearing * cos_pitch, -std::sin(pitch_rad)};
    const glm::vec3 desired_eye = focus - distance * forward;

    glm::vec3 eye = desired_eye;
    glm::vec3 target = focus;
    if (physics_world && physics_world->valid() && camera_physics_state) {
        const physics::PhysicsCameraInput cam_in{
            .focus = focus,
            .desired_eye = desired_eye,
            .desired_distance = distance,
            .dt_seconds = std::max(dt_seconds, 0.0f),
            .reset_smoothing = reset_camera_smoothing,
            .recenter = source.recenter_camera,
        };
        const auto cam_res = physics::resolve_physics_camera(
            *physics_world, cam_cfg, cam_in, *camera_physics_state);
        if (cam_res.status == physics::PhysicsStatus::ok && finite_vec3(cam_res.resolved_eye)) {
            eye = cam_res.resolved_eye;
            if (camera_physics_state->wall_offset != glm::vec3{0.0f} || camera_physics_state->ground_lift > 0.0f) {
                // Preserve the heading when a low eye reaches the shoulder.
                // From above, looking past it can turn the actor out of frame.
                const glm::vec3 to_actor = focus - eye;
                const float along = glm::dot(glm::vec2{to_actor}, bearing) / cos_pitch;
                const float overhead = glm::smoothstep(0.5f * k_live_camera_focus_height_offset,
                    k_live_camera_focus_height_offset, std::abs(to_actor.z));
                const float lead = (1.0f - overhead) * std::max(0.0f, k_live_camera_focus_height_offset - along);
                const glm::vec3 aim = to_actor + forward * lead;
                const float depth = std::max(cam_cfg.probe_radius, glm::dot(aim, forward));
                const glm::vec3 off_axis = aim - forward * depth;
                const float slack = depth * std::tan(glm::radians(viewer.camera().fov_degrees() * 0.25f));
                const float width = glm::length(off_axis);
                target = eye + forward * depth;
                if (width > slack) { target += off_axis * (1.0f - slack / width); }
            }
        }
    }
    viewer.camera().set_free_view(eye, target);

    render::viewer::CameraOcclusionConfig occlusion{};
    occlusion.enabled = true;
    if (source.pan_offset != glm::vec2{0.0f}) {
        occlusion.actor_focus = source.focus;
    }
    occlusion.focus_position = focus;
    // Floors below the focus should remain pickable during a cutaway.
    occlusion.floor_cutoff_z = floor_cutoff;
    occlusion.ignored_object = controlled_actor;
    viewer.set_camera_occlusion_config(occlusion);
}

static void build_ground_obstacles(const server::ViewArea& view, nav::NavObjectObstacleSnapshot& obstacles)
{
    auto& resources = kernel::resman();
    Vector<nav::NavObstacleInput> rows;
    for (const auto& obj : view.objects) {
        const bool door = obj.object.type == ObjectType::door;
        if (!door && obj.object.type != ObjectType::placeable) { continue; }
        if (obj.models.first > view.models.size() || obj.models.count > view.models.size() - obj.models.first) { continue; }
        for (const auto& model : std::span{view.models}.subspan(obj.models.first, obj.models.count)) {
            if (model.kind != static_cast<int>(ObjectVisualModelKind::root) || model.model.empty()
                || (model.flags & ObjectVisualModelFlags::hidden_in_game)) { continue; }
            const Resource resource{model.model, door ? ResourceType::dwk : ResourceType::pwk};
            if (resources.contains(resource)) {
                rows.push_back({obj.object, resource, {obj.position, obj.orientation, obj.scale},
                    door ? nav::NavGeometryKind::door_dwk : nav::NavGeometryKind::placeable_pwk});
            }
            break;
        }
    }
    nav::build_object_nav_obstacles(rows, resources, obstacles);
}

gameplay::GroundMesh LivePlayRuntime::ground_mesh() noexcept
{
    auto& active = ground_obstacles.active;
    for (auto& row : ground_obstacles.doors) {
        const auto* door = find_live_door(session, row.door_index);
        if (!door || door->door != row.door) {
            // A client missing a model may have a different local door order.
            const auto match = std::ranges::find(session.doors, row.door, &LiveDoorState::door);
            if (match == session.doors.end()) { continue; }
            door = &*match;
            row.door_index = door->door_index;
        }
        if (row.state == door->state) { continue; }
        row.state = door->state;
        active[row.closed_obstacle_state] = row.state == nav::NavDoorState::closed;
        active[row.open1_obstacle_state] = row.state == nav::NavDoorState::open1;
        active[row.open2_obstacle_state] = row.state == nav::NavDoorState::open2;
    }
    const auto& geometry = ground_obstacles.geometry;
    return {ground_geometry.vertices, ground_geometry.indices, ground_geometry.surface, ground_walkable,
        geometry.vertices, geometry.indices, geometry.surface, geometry.owner, active};
}

bool build_live_area_physics_world(const server::AreaViewSnapshot& snapshot,
    physics::PhysicsWorldState& out_world,
    physics::NwnAreaPhysicsHandles& out_handles,
    physics::NwnPhysicsHullStats& out_stats, nav::NavGeometry* ground)
{
    out_world = {};
    out_handles.clear();
    out_stats = {};
    if (ground) { ground->clear(); }

    const auto& view = snapshot.view;
    if (view.width <= 0 || view.height <= 0 || view.tiles.empty() || view.tileset.empty()) {
        return false;
    }

    auto& resman = kernel::resman();
    const Resource set_key{view.tileset, ResourceType::set};
    ResourceData set_data = resman.demand(set_key);
    if (set_data.bytes.size() == 0) {
        return false;
    }
    Tileset tileset;
    std::string decode_error;
    if (!decode_tilesets(std::span{&set_data, 1}, std::span{&tileset, 1}, decode_error)) {
        return false;
    }

    nav::NavGeometry tile_geom;
    (void)nav::build_area_tile_nav_geometry(
        view.width, view.height, tileset, view.tiles, resman, tile_geom, /*build_adjacency=*/false);
    const bool ready = build_gameplay_camera_world(tile_geom, out_world, out_handles, out_stats);
    if (ground) { *ground = std::move(tile_geom); }
    return ready;
}

bool build_gameplay_camera_world(nav::NavGeometry& tile_geom,
    physics::PhysicsWorldState& out_world,
    physics::NwnAreaPhysicsHandles& out_handles,
    physics::NwnPhysicsHullStats& out_stats)
{
    out_world = {};
    out_handles.clear();
    out_stats = {};
    if (!tile_geom.valid() || tile_geom.triangle_count() == 0u) {
        return false;
    }

    // The renderer cuts away roofs. Raising the WOK walls to the roof line
    // traps the eye behind buildings even when it has cleared the wall.
    Vector<uint8_t> surface_walkable;
    Vector<uint8_t> surface_obscuring;
    if (const auto* surfacemat = kernel::twodas().get("surfacemat")) {
        const auto surfaces = nav::build_nav_surface_obscuring(*surfacemat, surface_obscuring);
        if (surfaces.obscuring_count == 0u) {
            surface_obscuring.clear();
            (void)nav::build_nav_surface_walkability(*surfacemat, surface_walkable);
        }
    }

    // Only the legacy wall extrusion fallback needs welded edges. Camera
    // casts already collide with both sides of the authored wall triangles.
    if (surface_obscuring.empty() && !surface_walkable.empty() && tile_geom.adjacency.empty()) {
        (void)nav::build_nav_geometry_adjacency(tile_geom);
    }
    const physics::NwnPhysicsHullConfig hull_cfg{
        .double_sided_walls = false,
        .extrude_boundaries = surface_obscuring.empty(),
    };
    physics::NwnAreaPhysicsHulls hulls;
    out_stats = physics::build_nwn_area_physics_hulls(
        tile_geom, surface_walkable, nullptr, hull_cfg, hulls, surface_obscuring);
    if (out_stats.status != physics::PhysicsStatus::ok) {
        return false;
    }

    physics::PhysicsWorldConfig world_cfg{};
    world_cfg.query_only = true;
    world_cfg.max_bodies = 256u;
    world_cfg.max_body_pairs = 512u;
    world_cfg.max_contact_constraints = 256u;
    if (physics::initialize_physics_world(out_world, world_cfg) != physics::PhysicsStatus::ok) {
        out_world = {};
        return false;
    }
    if (physics::populate_nwn_area_physics_world(out_world, hulls, out_handles)
        != physics::PhysicsStatus::ok) {
        out_world = {};
        out_handles.clear();
        return false;
    }
    return true;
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
        .weather_track = view.weather_track,
    };

    std::array<std::unique_ptr<render::viewer::PreviewScene>, 1> built{};
    constexpr render::viewer::PreviewSceneLoadOptions load_options{
        .visual_render_mode = ObjectVisualRenderMode::game,
        .area_object_editing = false,
    };
    if (!render::viewer::build_area_visual_scenes(
            resources, std::span{&visual, 1}, built, error, load_options)) {
        // Cold fallback: if any dynamic or static object failed visual assembly
        // (e.g., corrupt MDL or missing rig socket), filter out unbuildable objects
        // so the area terrain and valid objects still render.
        if (prepared_objects.empty()) {
            out_installed_actors.clear();
            return false;
        }
        LOG_F(WARNING,
            "Live play: area visual build failed ({}); retrying with object fallback",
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
            .weather_track = view.weather_track,
        };
        std::string fallback_error;
        if (!render::viewer::build_area_visual_scenes(
                resources, std::span{&fallback_visual, 1}, built, fallback_error, load_options)) {
            LOG_F(WARNING,
                "Live play: object-filtered area build still failed ({}); falling back to terrain-only scene",
                fallback_error);
            const render::viewer::PreparedAreaVisual terrain_only_visual{
                .width = view.width,
                .height = view.height,
                .flags = view.flags,
                .weather = view.weather,
                .tile_height = tileset.tile_height,
                .tiles = view.tiles,
                .tile_model_names = tile_model_names,
                .tile_models = tile_models,
                .objects = {},
                .creatures = {},
                .helpers = {},
                .weather_track = view.weather_track,
            };
            std::string terrain_error;
            if (!render::viewer::build_area_visual_scenes(
                    resources, std::span{&terrain_only_visual, 1}, built, terrain_error, load_options)) {
                error = std::move(terrain_error);
                out_installed_actors.clear();
                return false;
            }
            filtered_actors.clear();
        }
        error.clear();
        out_installed_actors = std::move(filtered_actors);
    }

    out_scene = std::move(built[0]);
    return out_scene != nullptr;
}

void collect_live_door_pick_candidates(const LivePlaySession& session,
    std::vector<ObjectHandle>& out_handles,
    std::vector<uint32_t>& out_indices,
    bool closed_only)
{
    out_handles.clear();
    out_indices.clear();

    auto find_replicated_door = [&](ObjectHandle handle) -> const LiveDoorState* {
        for (const auto& door : session.doors) {
            if (door.door == handle && door.door_index != UINT32_MAX) {
                return &door;
            }
        }
        return nullptr;
    };

    if (session.area_view.has_value()) {
        uint32_t fallback_index = 0;
        for (const auto& obj : session.area_view->view.objects) {
            if (obj.object.type != ObjectType::door) {
                continue;
            }
            const uint32_t seq_index = fallback_index++;
            const LiveDoorState* replicated = find_replicated_door(obj.object);
            if (closed_only && replicated && replicated->state != nav::NavDoorState::closed) {
                const uint8_t flags = lookup_live_object_interaction_flags(session, obj.object);
                if ((flags & nw::object_interact_transition) == 0u) {
                    continue;
                }
            }
            out_handles.push_back(obj.object);
            out_indices.push_back(replicated ? replicated->door_index : seq_index);
        }
        for (const auto& door : session.doors) {
            if (door.door.type != ObjectType::door || door.door_index == UINT32_MAX) {
                continue;
            }
            if (closed_only && door.state != nav::NavDoorState::closed) {
                const uint8_t flags = lookup_live_object_interaction_flags(session, door.door);
                if ((flags & nw::object_interact_transition) == 0u) {
                    continue;
                }
            }
            if (std::ranges::find(out_handles, door.door) == out_handles.end()) {
                out_handles.push_back(door.door);
                out_indices.push_back(door.door_index);
            }
        }
        return;
    }

    out_handles.reserve(session.doors.size());
    out_indices.reserve(session.doors.size());
    for (const auto& door : session.doors) {
        if (door.door.type != ObjectType::door || door.door_index == UINT32_MAX) {
            continue;
        }
        if (closed_only && door.state != nav::NavDoorState::closed) {
            const uint8_t flags = lookup_live_object_interaction_flags(session, door.door);
            if ((flags & nw::object_interact_transition) == 0u) {
                continue;
            }
        }
        out_handles.push_back(door.door);
        out_indices.push_back(door.door_index);
    }
}

void collect_live_interactive_pick_candidates(const LivePlaySession& session,
    std::vector<ObjectHandle>& out_door_handles,
    std::vector<uint32_t>& out_door_indices,
    std::vector<ObjectHandle>& out_interactive_handles)
{
    collect_live_door_pick_candidates(session, out_door_handles, out_door_indices, true);
    out_interactive_handles.clear();

    absl::flat_hash_set<uint64_t> seen;
    const size_t approx = out_door_handles.size()
        + (session.area_view.has_value() ? session.area_view->view.objects.size() : 0u)
        + session.actors.size();
    seen.reserve(approx);
    out_interactive_handles.reserve(approx);

    auto append_unique = [&](ObjectHandle handle) {
        if (handle.type == ObjectType::invalid || handle.id == object_invalid) {
            return;
        }
        if (handle.type == ObjectType::creature && session.role != server::SimSessionRole::dm) {
            const auto* actor = find_live_actor(session, handle);
            if (actor && (actor->current.pose_flags & server::pose_flag_dead)
                && !server::lootable_remains(actor->current.pose_flags)) { return; }
        }
        if (seen.insert(handle.to_ull()).second) {
            out_interactive_handles.push_back(handle);
        }
    };

    for (const auto door : out_door_handles) {
        append_unique(door);
    }

    const bool is_dm = session.role == server::SimSessionRole::dm;
    if (session.area_view.has_value()) {
        for (const auto& obj : session.area_view->view.objects) {
            const ObjectHandle h = obj.object;
            switch (h.type) {
            case ObjectType::placeable:
                if (is_live_placeable_usable(session, h)) {
                    append_unique(h);
                }
                break;
            case ObjectType::item:
                if (!session.item_transfers.contains(h.to_ull())) { append_unique(h); }
                break;
            case ObjectType::creature:
                if (is_dm || h != session.controlled_actor) {
                    append_unique(h);
                }
                break;
            default:
                break;
            }
        }
    }

    for (const auto& [key, item] : session.item_transfers) {
        if (item) { append_unique(ObjectHandle::from_ull(key)); }
    }
    for (const auto& actor : session.actors) {
        if (actor.actor.type != ObjectType::creature) {
            continue;
        }
        if (is_dm || actor.actor != session.controlled_actor) {
            append_unique(actor.actor);
        }
    }
}

void reset_live_play_runtime(LivePlayRuntime& runtime) noexcept
{
    runtime.fixed_step = {};
    runtime.pending_sounds.clear();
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
    runtime.last_camera_render_time_s = -1.0;
    runtime.scene_actors.clear();
    runtime.installed_bags.clear();
    runtime.lootable_actors.clear();
    runtime.skipped_actors.clear();
    runtime.installed_items.clear();
    runtime.ground_items.clear();
    runtime.frame_updates.previous_door_states.clear();
    runtime.frame_updates.has_camera_heading = false;
    runtime.camera.pan_offset = {};
    runtime.door_handles_scratch.clear();
    runtime.door_indices_scratch.clear();
    runtime.interactive_handles_scratch.clear();
    runtime.overlay_anchors.clear();
    runtime.trigger_overlay_anchors.clear();
    runtime.overlay_door_open_scratch.clear();
    runtime.overlay_vertices_scratch.clear();
    runtime.overlay_indices_scratch.clear();
    runtime.hovered_overlay_target = ObjectHandle{};
    runtime.last_overlay_state_hash = 0;
    runtime.overlays_dirty = false;
    runtime.lmb_ground_held = false;
    runtime.lmb_hold_steering = false;
    runtime.lmb_hold_start_s = 0.0;
    runtime.lmb_hold_start_point = glm::vec2{0.0f};
    runtime.lmb_hold_cursor_point = glm::vec2{0.0f};
    runtime.physics_world = {};
    runtime.physics_handles.clear();
    runtime.camera_physics_state = {};
    runtime.physics_world_ready = false;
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
        runtime.installed_bags.clear();
        runtime.lootable_actors.clear();
        runtime.skipped_actors.clear();
        runtime.installed_items.clear();
        runtime.ground_items.clear();
        runtime.frame_updates.previous_door_states.clear();
        runtime.camera.pan_offset = {};
        runtime.overlay_anchors.clear();
        runtime.trigger_overlay_anchors.clear();
        runtime.hovered_overlay_target = ObjectHandle{};
        runtime.last_overlay_state_hash = 0;
        runtime.overlays_dirty = true;
        runtime.physics_world = {};
        runtime.physics_handles.clear();
        runtime.camera_physics_state = {};
        runtime.physics_world_ready = false;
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
        runtime.last_camera_render_time_s = -1.0;
        runtime.failed_area_switch_generation = 0;
        runtime.failed_area_handle = ObjectHandle{};
        runtime.failed_area_sequence = 0;
        runtime.installed_scene_generation = viewer.scene_generation();
        runtime.installed_area_switch_generation = session.area_switch_generation;
        runtime.installed_area_handle = snapshot.view.area;
        runtime.installed_area_sequence = snapshot.context.sequence;
        runtime.scene_actors.clear();
        runtime.installed_bags.clear();
        runtime.lootable_actors.clear();
        runtime.skipped_actors.clear();
        runtime.installed_items.clear();
        runtime.ground_items.clear();
        runtime.frame_updates.previous_door_states.clear();
        runtime.overlay_anchors.clear();
        runtime.trigger_overlay_anchors.clear();
        runtime.hovered_overlay_target = ObjectHandle{};
        runtime.last_overlay_state_hash = 0;
        runtime.overlays_dirty = true;
        if (const auto* installed_scene = viewer.scene();
            installed_scene && installed_scene->area_render_scene) {
            const auto& area_render = *installed_scene->area_render_scene;
            std::vector<ObjectHandle> containers;
            constexpr uint8_t k_overlay_flag_mask = nw::object_interact_transition
                | nw::object_interact_locked
                | nw::object_interact_trapped;
            for (const auto& obj : snapshot.view.objects) {
                if (obj.object.type == ObjectType::item) {
                    runtime.ground_items.push_back(obj.object);
                    runtime.installed_items.emplace(obj.object.to_ull(), obj.position);
                    continue;
                }
                if (obj.object.type != ObjectType::door && obj.object.type != ObjectType::placeable) {
                    continue;
                }
                const uint8_t flags = lookup_live_object_interaction_flags(session, obj.object);
                if (flags & object_interact_inventory) { containers.push_back(obj.object); }
                if ((flags & k_overlay_flag_mask) == 0u || !finite_vec3(obj.position)) {
                    continue;
                }
                // NWN door transforms rotate local +X (doorway width) onto obj.orientation.xy
                // and local +Y (doorway normal) onto (-orientation.y, orientation.x).
                glm::vec3 tangent{obj.orientation.x, obj.orientation.y, 0.0f};
                const float tlen = std::hypot(tangent.x, tangent.y);
                if (std::isfinite(tlen) && tlen > 1.0e-4f) {
                    tangent /= tlen;
                } else {
                    tangent = glm::vec3{1.0f, 0.0f, 0.0f};
                }
                const glm::vec3 normal{-tangent.y, tangent.x, 0.0f};

                LiveInteractiveOverlayAnchor anchor{};
                anchor.handle = obj.object;
                anchor.origin = obj.position;
                anchor.tangent = tangent;
                anchor.normal = normal;
                anchor.flags = flags;
                anchor.bounds_min = obj.position - glm::vec3{0.65f, 0.65f, 0.0f};
                anchor.bounds_max = obj.position + glm::vec3{0.65f, 0.65f, 1.4f};

                const auto ob = render::viewer::collect_area_object_bounds(
                    obj.object,
                    area_render.bounds(),
                    area_render.flags(),
                    area_render.kinds(),
                    area_render.object_handles());
                if (ob.status == render::viewer::AreaObjectBoundsStatus::found
                    && finite_vec3(ob.bounds.min) && finite_vec3(ob.bounds.max)) {
                    anchor.bounds_min = ob.bounds.min;
                    anchor.bounds_max = ob.bounds.max;
                    if (obj.object.type == ObjectType::door) {
                        const glm::vec3 center = (ob.bounds.min + ob.bounds.max) * 0.5f;
                        const glm::vec3 half_ext = (ob.bounds.max - ob.bounds.min) * 0.5f;
                        const float proj_half_w = std::abs(tangent.x) * half_ext.x + std::abs(tangent.y) * half_ext.y;
                        anchor.half_width = std::clamp(proj_half_w, 0.65f, 2.5f);
                        anchor.height = std::clamp(ob.bounds.max.z - ob.bounds.min.z, 1.8f, 4.5f);
                        anchor.origin = glm::vec3{center.x, center.y, ob.bounds.min.z};
                    }
                }
                runtime.overlay_anchors.push_back(anchor);
            }

            viewer.set_area_containers(containers, session.open_containers);
            // Extract interactive trigger polygons (area transitions and traps)
            // from the replicated ViewToolset geometry extension.
            const auto& toolset = snapshot.view.toolset;
            for (const auto& trow : toolset.objects) {
                if (trow.object >= snapshot.view.objects.size() || trow.points.count < 3u) {
                    continue;
                }
                const auto& obj = snapshot.view.objects[trow.object];
                if (obj.object.type != ObjectType::trigger || !finite_vec3(obj.position)) {
                    continue;
                }
                const uint8_t flags = lookup_live_object_interaction_flags(session, obj.object);
                if ((flags & (nw::object_interact_transition | nw::object_interact_trapped)) == 0u) {
                    continue;
                }
                if (trow.points.first > toolset.points.size()
                    || trow.points.count > toolset.points.size() - trow.points.first) {
                    continue;
                }
                LiveTriggerOverlayAnchor trig{};
                trig.handle = obj.object;
                trig.flags = flags;
                trig.highlight_height = (std::isfinite(trow.highlight_height) && trow.highlight_height > 0.1f)
                    ? std::clamp(trow.highlight_height, 0.35f, 2.5f)
                    : 0.65f;
                glm::mat4 trig_xform{1.0f};
                if (!nw::build_area_object_world_transform(
                        nw::AreaObjectTransformInput{obj.position, obj.orientation, obj.scale}, trig_xform)) {
                    trig_xform = glm::translate(glm::mat4{1.0f}, obj.position);
                }
                trig.world_points.reserve(trow.points.count);
                for (uint32_t k = 0; k < trow.points.count; ++k) {
                    const glm::vec3 wp = glm::vec3(trig_xform * glm::vec4{toolset.points[trow.points.first + k], 1.0f});
                    if (finite_vec3(wp)) {
                        trig.world_points.push_back(wp);
                    }
                }
                if (trig.world_points.size() >= 3u) {
                    runtime.trigger_overlay_anchors.push_back(std::move(trig));
                }
            }
        }
        for (const auto actor : installed_actors) {
            runtime.scene_actors.insert(actor.to_ull());
        }
        bool positioned_camera = false;
        if (session.controlled_actor != ObjectHandle{}) {
            for (const auto& obj : snapshot.view.objects) {
                if (obj.object == session.controlled_actor && finite_vec3(obj.position)) {
                    runtime.camera.focus = obj.position
                        + glm::vec3{0.0f, 0.0f, k_live_camera_focus_height_offset * obj.scale.z};
                    if (!runtime.frame_updates.has_camera_heading
                        && finite_vec3(obj.orientation)
                        && (obj.orientation.x != 0.0f || obj.orientation.y != 0.0f)) {
                        runtime.camera.yaw = std::atan2(obj.orientation.y, obj.orientation.x);
                        runtime.frame_updates.has_camera_heading = true;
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
        runtime.physics_world = {};
        runtime.physics_handles.clear();
        runtime.camera_physics_state = {};
        runtime.physics_world_ready = false;
        {
            const auto phys_start = std::chrono::steady_clock::now();
            physics::NwnPhysicsHullStats hull_stats{};
            runtime.physics_world_ready = build_live_area_physics_world(
                snapshot, runtime.physics_world, runtime.physics_handles, hull_stats, &runtime.ground_geometry);
            build_ground_obstacles(snapshot.view, runtime.ground_obstacles);
            runtime.ground_walkable.clear();
            if (const auto* table = kernel::twodas().get("surfacemat")) {
                nav::build_nav_surface_walkability(*table, runtime.ground_walkable);
            }
            const double phys_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - phys_start)
                                       .count();
            if (runtime.physics_world_ready) {
                LOG_F(INFO,
                    "Live play physics [{}] ready in {:.2f}ms (terrain_tris={} obscuring_tris={} structural_tris={} boundary_edges={})",
                    physics::physics_backend_name(),
                    phys_ms,
                    hull_stats.terrain_triangle_count,
                    hull_stats.obscuring_triangle_count,
                    hull_stats.structural_wall_triangle_count,
                    hull_stats.boundary_edge_count);
            } else {
                LOG_F(WARNING,
                    "Live play physics [{}]: unavailable for area '{}' (camera collision disabled)",
                    physics::physics_backend_name(),
                    source);
            }
        }
        apply_live_preview_camera_with_occlusion(
            viewer,
            runtime.camera,
            session.controlled_actor,
            0.0f,
            runtime.physics_world_ready ? &runtime.physics_world : nullptr,
            &runtime.camera_physics_state,
            true);
        runtime.last_camera_render_time_s = std::isfinite(render_time_s) ? render_time_s : -1.0;
        LOG_F(INFO, "Live play area '{}' ready (module time: start={}h dawn={}h dusk={}h min/hr={} tps={})",
            source, session.module_time.start_hour, session.module_time.dawn_hour,
            session.module_time.dusk_hour, session.module_time.minutes_per_hour,
            session.module_time.ticks_per_second);
        runtime.diagnostic.clear();
    }

    // Reconcile dynamic AOI actor membership (actors joining or leaving session.actors).
    // Wait until at least one RNSP pose frame has arrived (and no resync is in flight)
    // before pruning area_view actors, avoiding thrash during initial join/resync.
    std::vector<ObjectHandle> removed_actors;
    if (session.has_pose_tick && !session.resync_in_progress) {
        for (const uint64_t key : runtime.scene_actors) {
            const auto* actor = find_live_actor(session, ObjectHandle::from_ull(key));
            const bool decayed = actor && (actor->current.pose_flags & server::pose_flag_decayed);
            const bool bag = decayed && server::lootable_remains(actor->current.pose_flags);
            if (!actor || (decayed && !bag) || runtime.installed_bags.contains(key) != bag) {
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
    runtime.lootable_actors.clear();
    for (const auto& actor_state : session.actors) {
        const ObjectHandle handle = actor_state.actor;
        if (handle.type != ObjectType::creature) { continue; }
        const auto flags = actor_state.current.pose_flags;
        if (server::lootable_remains(flags)) {
            runtime.lootable_actors.push_back(handle);
        } else if (flags & server::pose_flag_decayed) {
            continue;
        }
        const uint64_t key = handle.to_ull();
        if (added_objects.size() >= k_max_actor_inserts_per_frame
            || runtime.scene_actors.contains(key) || runtime.skipped_actors.contains(key)) {
            continue;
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
        const glm::vec3 orientation{std::cos(yaw), std::sin(yaw), 0.0f};
        bool bag = false;
        if (flags & server::pose_flag_decayed) {
            const auto& src = area_objects[source_index];
            bag = prepare_treasure_model(resman, uint8_t(flags >> 8), handle,
                {src.appearance, src.body_variant}, pos, orientation, added_creatures, prepared);
            if (!bag) { LOG_F(WARNING, "Missing treasure model for {}, retaining body", key); }
        }
        if (!bag && !prepare_single_view_object(snapshot.view, source_index, handle, pos, orientation, resman, added_creatures, prepared)) {
            runtime.skipped_actors.insert(key);
            continue;
        }
        added_handles.push_back(handle);
        added_objects.push_back(std::move(prepared));
    }
    viewer.set_area_remains(runtime.lootable_actors);

    // A pickup and a later drop can both arrive between frames. Remove the
    // old placement first, then insert at the final position on the next sync.
    for (const auto& [key, item] : session.item_transfers) {
        const auto handle = ObjectHandle::from_ull(key);
        if (const auto installed = runtime.installed_items.find(key); installed != runtime.installed_items.end()) {
            if (!item || installed->second != item->position) { removed_actors.push_back(handle); }
            continue;
        }
        if (!item || runtime.skipped_actors.contains(key)) { continue; }
        render::viewer::PreparedAreaObject prepared{};
        if (!prepare_single_view_object(item->visual, 0, handle, item->position, std::nullopt, resman, added_creatures, prepared)) {
            LOG_F(WARNING, "Live play: missing ground model for dropped item {}", key);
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
                if (handle.type == ObjectType::item) {
                    runtime.installed_items.erase(handle.to_ull());
                    continue;
                }
                runtime.installed_bags.erase(handle.to_ull());
                runtime.scene_actors.erase(handle.to_ull());
                runtime.skipped_actors.erase(handle.to_ull());
            }
            for (const auto handle : added_handles) {
                if (handle.type == ObjectType::item) {
                    runtime.installed_items.emplace(handle.to_ull(), session.item_transfers.at(handle.to_ull())->position);
                    continue;
                }
                runtime.scene_actors.insert(handle.to_ull());
                if (const auto* actor = find_live_actor(session, handle); actor && (actor->current.pose_flags & server::pose_flag_decayed)) {
                    runtime.installed_bags.insert(handle.to_ull());
                }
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

    // Swap only the changed models at their latest replicated transforms.
    // A model arriving before its pose stays pending until membership is ready.
    auto& pending = runtime.session.pending_equipment_visuals;
    if (!pending.empty()) {
        std::vector<CreatureModelBinding> creatures;
        std::vector<render::viewer::PreparedAreaObject> models;
        for (auto it = pending.begin(); it != pending.end();) {
            const auto key = it->first;
            const auto* actor = find_live_actor(session, ObjectHandle::from_ull(key));
            if (actor && (actor->current.pose_flags & server::pose_flag_decayed)) {
                pending.erase(it++);
                continue;
            }
            if (!actor || !runtime.scene_actors.contains(key)) {
                ++it;
                continue;
            }
            render::viewer::PreparedAreaObject prepared{};
            const float yaw = actor->current.yaw;
            if (prepare_single_view_object(it->second.view, 0, actor->actor, actor->current.position,
                    glm::vec3{std::cos(yaw), std::sin(yaw), 0.0f}, resman, creatures, prepared)) {
                models.push_back(std::move(prepared));
            } else {
                LOG_F(WARNING, "Live equipment model unavailable for {}", key);
            }
            pending.erase(it++);
        }
        std::vector<std::unique_ptr<render::viewer::PreviewScene>> replacements(models.size());
        std::string error;
        if (!models.empty() && !render::viewer::build_placed_object_visual_scenes(viewer.render_resources(), models, creatures, {}, replacements, error, {.visual_render_mode = ObjectVisualRenderMode::game, .area_object_editing = false})) {
            LOG_F(WARNING, "Live equipment model unavailable: {}", error);
        } else if (!models.empty()) {
            const auto update = viewer.exchange_prepared_area_visuals(viewer.scene_generation(),
                viewer.prepared_visual_publication(), replacements);
            if (!update.ok()) {
                LOG_F(WARNING, "Live equipment visual rejected: {}", update.diagnostic);
                if (update.status == render::viewer::ObjectVisualRefreshStatus::failed) {
                    runtime.scene_installed = false;
                    return false;
                }
            }
        }
    }

    const double tick = compute_live_continuous_tick(session, render_time_s);
    viewer.set_weather_time(tick / live_ticks_per_second(session.module_time));
    viewer.set_area_day_night_autoplay(false);
    viewer.set_area_day_night_elapsed_seconds(
        compute_live_day_night_elapsed_seconds_continuous(session.module_time, tick), false);

    // Sample interpolated poses & apply batch spatial + animation updates + follow camera.
    const glm::vec3 previous_focus = runtime.camera.focus;
    viewer.set_open_area_containers(session.open_containers);
    if (build_live_scene_frame_updates(session, render_time_s, runtime.camera, runtime.frame_updates, viewer.scene())) {
        if (!runtime.frame_updates.spatial_rows.empty()) {
            (void)viewer.update_area_object_spatial_states(runtime.frame_updates.spatial_rows);
        }
        if (viewer.scene()) { sync_cast_visuals(*viewer.scene(), runtime.frame_updates.creature_animations, runtime.pending_sounds); }
        if (!runtime.frame_updates.creature_animations.empty()) {
            (void)viewer.update_area_creature_animations(runtime.frame_updates.creature_animations);
        }
        if (!runtime.frame_updates.door_animations.empty()) {
            (void)viewer.update_area_door_animations(runtime.frame_updates.door_animations);
        }
        float camera_dt = 0.0f;
        if (std::isfinite(render_time_s)) {
            if (runtime.last_camera_render_time_s >= 0.0 && render_time_s >= runtime.last_camera_render_time_s) {
                camera_dt = static_cast<float>(
                    std::min(render_time_s - runtime.last_camera_render_time_s, 0.25));
            }
            runtime.last_camera_render_time_s = render_time_s;
        }
        const glm::vec3 focus_step = runtime.camera.focus - previous_focus;
        apply_live_preview_camera_with_occlusion(
            viewer,
            runtime.camera,
            session.controlled_actor,
            camera_dt,
            runtime.physics_world_ready ? &runtime.physics_world : nullptr,
            &runtime.camera_physics_state,
            glm::dot(focus_step, focus_step) > live_teleport_distance_squared);
    }

    if (viewer.scene()) { sync_effect_visuals(*viewer.scene(), runtime.session.effect_visuals); }
    if (!runtime.session.pending_visuals.empty() && viewer.scene()) {
        play_visuals(*viewer.scene(), runtime.session.pending_visuals, runtime.pending_sounds);
        runtime.session.pending_visuals.clear();
    }

    // Refresh world-space interactive overlays (door transitions, locked/trapped markers)
    // only when door open states or hover target change.
    {
        runtime.overlay_door_open_scratch.resize(runtime.overlay_anchors.size());
        uint64_t state_hash = 14695981039346656037ULL;
        const auto mix = [&](uint64_t v) noexcept {
            state_hash ^= v;
            state_hash *= 1099511628211ULL;
        };
        mix(runtime.overlay_anchors.size());
        mix(runtime.trigger_overlay_anchors.size());
        mix(runtime.hovered_overlay_target.to_ull());
        for (size_t i = 0; i < runtime.overlay_anchors.size(); ++i) {
            const uint8_t open_bit = (runtime.overlay_anchors[i].handle.type == ObjectType::door
                                         && is_live_door_open(session, runtime.overlay_anchors[i].handle))
                ? uint8_t{1u}
                : uint8_t{0u};
            runtime.overlay_door_open_scratch[i] = open_bit;
            mix((static_cast<uint64_t>(i) << 1u) | open_bit);
        }
        if (runtime.overlays_dirty || state_hash != runtime.last_overlay_state_hash) {
            runtime.last_overlay_state_hash = state_hash;
            runtime.overlays_dirty = false;
            if (runtime.overlay_anchors.empty() && runtime.trigger_overlay_anchors.empty()) {
                viewer.clear_transient_debug_geometry();
            } else if (build_live_interactive_overlays(
                           runtime.overlay_anchors,
                           runtime.overlay_door_open_scratch,
                           runtime.trigger_overlay_anchors,
                           runtime.hovered_overlay_target,
                           runtime.overlay_vertices_scratch,
                           runtime.overlay_indices_scratch)) {
                if (runtime.overlay_vertices_scratch.empty()) {
                    viewer.clear_transient_debug_geometry();
                } else {
                    (void)viewer.set_transient_debug_geometry(
                        runtime.overlay_vertices_scratch,
                        runtime.overlay_indices_scratch,
                        true);
                }
            }
        }
    }

    return runtime.scene_installed;
}

uint8_t lookup_live_object_interaction_flags(
    const LivePlaySession& session,
    ObjectHandle handle) noexcept
{
    if (handle == ObjectHandle{} || !session.area_view.has_value()) {
        return 0u;
    }
    const auto& view = session.area_view->view;
    if (view.interaction_flags.size() == view.objects.size()) {
        for (size_t i = 0; i < view.objects.size(); ++i) {
            if (view.objects[i].object == handle) {
                return view.interaction_flags[i];
            }
        }
        if (handle.type == ObjectType::door
            || handle.type == ObjectType::item
            || handle.type == ObjectType::creature) {
            return nw::object_interact_usable;
        }
        return 0u;
    }
    switch (handle.type) {
    case ObjectType::door:
    case ObjectType::placeable:
    case ObjectType::item:
    case ObjectType::creature:
        return nw::object_interact_usable;
    default:
        return 0u;
    }
}

bool is_live_door_open(
    const LivePlaySession& session,
    ObjectHandle handle) noexcept
{
    if (handle.type != ObjectType::door || handle.id == object_invalid) {
        return false;
    }
    for (const auto& door : session.doors) {
        if (door.door == handle) {
            return door.state != nav::NavDoorState::closed;
        }
    }
    return false;
}

bool is_live_placeable_usable(
    const LivePlaySession& session,
    ObjectHandle handle) noexcept
{
    return handle.type == ObjectType::placeable
        && (lookup_live_object_interaction_flags(session, handle) & nw::object_interact_usable) != 0u;
}

ObjectHandle find_live_hovered_trigger(
    std::span<const LiveTriggerOverlayAnchor> triggers,
    const glm::vec3& world_point) noexcept
{
    if (!finite_vec3(world_point)) {
        return ObjectHandle{};
    }
    const float px = world_point.x;
    const float py = world_point.y;
    for (const auto& trig : triggers) {
        const size_t n = trig.world_points.size();
        if (n < 3u) {
            continue;
        }
        bool inside = false;
        for (size_t i = 0, j = n - 1u; i < n; j = i++) {
            const float xi = trig.world_points[i].x;
            const float yi = trig.world_points[i].y;
            const float xj = trig.world_points[j].x;
            const float yj = trig.world_points[j].y;
            const bool crosses = ((yi > py) != (yj > py))
                && (px < (xj - xi) * (py - yi) / (yj - yi) + xi);
            if (crosses) {
                inside = !inside;
            }
        }
        if (inside) {
            return trig.handle;
        }
    }
    return ObjectHandle{};
}

ObjectHandle find_live_hovered_open_transition_door(
    const LivePlaySession& session,
    std::span<const LiveInteractiveOverlayAnchor> anchors,
    const glm::vec3& ray_origin,
    const glm::vec3& ray_displacement) noexcept
{
    if (!finite_vec3(ray_origin) || !finite_vec3(ray_displacement)) {
        return ObjectHandle{};
    }
    ObjectHandle best{};
    float best_t = 2.0f;
    for (const auto& a : anchors) {
        if (a.handle.type != ObjectType::door
            || (a.flags & nw::object_interact_transition) == 0u
            || !is_live_door_open(session, a.handle)
            || !finite_vec3(a.origin) || !finite_vec3(a.tangent) || !finite_vec3(a.normal)) {
            continue;
        }
        const float denom = glm::dot(ray_displacement, a.normal);
        if (std::abs(denom) <= 1e-6f) {
            continue;
        }
        const float t = glm::dot(a.origin - ray_origin, a.normal) / denom;
        if (!std::isfinite(t) || t <= 0.0f || t > 1.0f || t >= best_t) {
            continue;
        }
        const glm::vec3 hit = ray_origin + ray_displacement * t;
        const glm::vec3 rel = hit - a.origin;
        const float u = glm::dot(rel, a.tangent);
        const float hw = std::clamp(a.half_width, 0.55f, 2.5f);
        const float h = std::clamp(a.height, 1.6f, 4.5f);
        if (std::abs(u) <= hw && rel.z >= 0.0f && rel.z <= h) {
            best = a.handle;
            best_t = t;
        }
    }
    return best;
}

bool build_ground_indicator(GroundAim& aim, gameplay::GroundMesh mesh, glm::vec3 point, glm::vec3 caster, float radius)
{
    aim.vertices.clear();
    aim.indices.clear();
    auto& patch = aim.patch;
    if (!gameplay::prepare_ground_aim(mesh, point, caster, radius, patch)) { return false; }

    // Radial strips follow the floor, ending at the first gap or wall. The
    // tighter rings mark eligible enemies, never an estimate of a saving throw.
    constexpr size_t sides = 96;
    constexpr size_t bands = 4;
    constexpr float tau = 6.28318530718f;
    auto& rays = aim.rays;
    rays.clear();
    const auto unit = [](size_t i, size_t count) {
        const float angle = tau * float(i) / float(count);
        return glm::vec3{std::cos(angle), std::sin(angle), 0};
    };
    for (size_t i = 0; i < sides; ++i) {
        const auto dir = unit(i, sides);
        for (size_t j = 1; j <= bands; ++j) {
            rays.push_back({patch.center + dir * (radius * float(j) / float(bands))});
        }
    }
    constexpr size_t first_enemy = sides * bands;
    for (auto pos : aim.enemies) {
        if (glm::distance(pos, point) <= radius) { rays.push_back({pos}); }
    }
    gameplay::trace_ground_rays(patch, rays);
    const auto vertex = [&](glm::vec3 v, glm::vec4 color) {
        v.z += 0.055f;
        aim.vertices.push_back({v, color});
    };
    const auto strip = [&](uint32_t start, uint32_t rows, uint32_t columns) {
        for (uint32_t i = 0; i < rows; ++i) {
            const auto a = start + i * columns;
            const auto b = start + ((i + 1) % rows) * columns;
            for (uint32_t j = 1; j < columns; ++j) {
                aim.indices.insert(aim.indices.end(), {a + j - 1, a + j, b + j, b + j, b + j - 1, a + j - 1});
            }
        }
    };
    for (size_t i = 0; i < sides; ++i) {
        const auto base = i * bands;
        const auto edge = rays[base + bands - 1].end;
        vertex(patch.center, {1.f, 0.19f, 0.02f, 0.18f});
        for (size_t j = 0; j < bands - 1; ++j) {
            const auto p = rays[base + j].end;
            vertex(glm::mix(p, patch.center, 0.045f), {1.f, 0.20f, 0.02f, 0.12f});
        }
        vertex(glm::mix(edge, patch.center, 0.04f), {1.f, 0.30f, 0.03f, 0.18f});
        vertex(glm::mix(edge, patch.center, 0.014f), {1.f, 0.62f, 0.13f, 0.96f});
        vertex(edge, {1.f, 0.32f, 0.02f, 0.15f});
    }
    strip(0, sides, bands + 3);
    const auto ring = [&](glm::vec3 center, float size, glm::vec4 color) {
        const auto start = static_cast<uint32_t>(aim.vertices.size());
        for (size_t i = 0; i < 32; ++i) {
            const auto dir = unit(i, 32);
            vertex(center + dir * (size - 0.065f), color);
            vertex(center + dir * size, color);
        }
        strip(start, 32, 2);
    };
    ring(patch.center, 0.22f, {1.f, 0.88f, 0.45f, 1.f});
    for (size_t i = first_enemy; i < rays.size(); ++i) {
        if (rays[i].reached) { ring(rays[i].end, 0.57f, {1.f, 0.12f, 0.015f, 0.98f}); }
    }
    return true;
}

bool build_live_interactive_overlays(
    std::span<const LiveInteractiveOverlayAnchor> anchors,
    std::span<const uint8_t> door_open_flags,
    std::span<const LiveTriggerOverlayAnchor> trigger_anchors,
    ObjectHandle hovered_target,
    std::vector<render::viewer::DebugShapeVertex>& out_vertices,
    std::vector<uint32_t>& out_indices)
{
    out_vertices.clear();
    out_indices.clear();
    if (anchors.size() != door_open_flags.size()) {
        return false;
    }
    if (anchors.empty() && trigger_anchors.empty()) {
        return true;
    }

    auto emit_quad = [&](const glm::vec3& p0, const glm::vec3& p1,
                         const glm::vec3& p2, const glm::vec3& p3,
                         const glm::vec4& c0, const glm::vec4& c1,
                         const glm::vec4& c2, const glm::vec4& c3) {
        const uint32_t base = static_cast<uint32_t>(out_vertices.size());
        out_vertices.push_back({p0, c0});
        out_vertices.push_back({p1, c1});
        out_vertices.push_back({p2, c2});
        out_vertices.push_back({p3, c3});
        out_indices.push_back(base + 0u);
        out_indices.push_back(base + 1u);
        out_indices.push_back(base + 2u);
        out_indices.push_back(base + 0u);
        out_indices.push_back(base + 2u);
        out_indices.push_back(base + 3u);
    };

    auto emit_door_rect = [&](const glm::vec3& origin, const glm::vec3& tangent,
                              const glm::vec3& normal, float n_off,
                              float u0, float u1, float z0, float z1,
                              const glm::vec4& c_bot, const glm::vec4& c_top) {
        const glm::vec3 base = origin + normal * n_off;
        const glm::vec3 p0 = base + tangent * u0 + glm::vec3{0.0f, 0.0f, z0};
        const glm::vec3 p1 = base + tangent * u1 + glm::vec3{0.0f, 0.0f, z0};
        const glm::vec3 p2 = base + tangent * u1 + glm::vec3{0.0f, 0.0f, z1};
        const glm::vec3 p3 = base + tangent * u0 + glm::vec3{0.0f, 0.0f, z1};
        emit_quad(p0, p1, p2, p3, c_bot, c_bot, c_top, c_top);
    };

    auto emit_door_frame = [&](const glm::vec3& origin, const glm::vec3& tangent,
                               const glm::vec3& normal, float n_off,
                               float hw, float h, float thick,
                               const glm::vec4& col) {
        // Left jamb, right jamb, and top lintel.
        emit_door_rect(origin, tangent, normal, n_off, -hw, -hw + thick, 0.03f, h, col, col);
        emit_door_rect(origin, tangent, normal, n_off, hw - thick, hw, 0.03f, h, col, col);
        emit_door_rect(origin, tangent, normal, n_off, -hw, hw, std::max(0.03f, h - thick), h, col, col);
    };

    auto emit_ground_outline = [&](const glm::vec3& bmin, const glm::vec3& bmax,
                                   float pad, float thick, float z_lift, const glm::vec4& col) {
        const float z = bmin.z + z_lift;
        const float x0 = bmin.x - pad;
        const float x1 = bmax.x + pad;
        const float y0 = bmin.y - pad;
        const float y1 = bmax.y + pad;
        emit_quad({x0, y0, z}, {x1, y0, z}, {x1, y0 + thick, z}, {x0, y0 + thick, z}, col, col, col, col);
        emit_quad({x0, y1 - thick, z}, {x1, y1 - thick, z}, {x1, y1, z}, {x0, y1, z}, col, col, col, col);
        emit_quad({x0, y0 + thick, z}, {x0 + thick, y0 + thick, z}, {x0 + thick, y1 - thick, z}, {x0, y1 - thick, z}, col, col, col, col);
        emit_quad({x1 - thick, y0 + thick, z}, {x1, y0 + thick, z}, {x1, y1 - thick, z}, {x1 - thick, y1 - thick, z}, col, col, col, col);
    };

    for (size_t i = 0; i < anchors.size(); ++i) {
        const auto& a = anchors[i];
        if (!finite_vec3(a.origin) || !finite_vec3(a.tangent) || !finite_vec3(a.normal)) {
            continue;
        }
        const bool hovered = (hovered_target != ObjectHandle{} && a.handle == hovered_target);
        const bool is_open = door_open_flags[i] != 0u;
        const bool is_trans = (a.flags & nw::object_interact_transition) != 0u;
        const bool is_trapped = (a.flags & nw::object_interact_trapped) != 0u;
        const bool is_locked = (a.flags & nw::object_interact_locked) != 0u;

        if (a.handle.type == ObjectType::door) {
            const float hw = std::clamp(a.half_width, 0.55f, 2.5f);
            const float h = std::clamp(a.height, 1.6f, 4.5f);

            // 1. NWN-style glowing cyan/blue doorway area transition (hover-only when open, matching NWN):
            //    one flat plane in the doorway centerline.
            if (is_trans && is_open && hovered) {
                const glm::vec4 c_bot{0.16f, 0.76f, 1.00f, 0.56f};
                const glm::vec4 c_top{0.08f, 0.48f, 0.96f, 0.22f};
                const glm::vec4 c_frame{0.24f, 0.86f, 1.00f, 0.94f};

                emit_door_rect(a.origin, a.tangent, a.normal, 0.0f, -hw, hw, 0.03f, h, c_bot, c_top);
                emit_door_frame(a.origin, a.tangent, a.normal, 0.0f, hw, h, 0.075f, c_frame);
            }

            // 2. NWN-style crimson-red trap warning: flat doorway frame + center diamond.
            if (is_trapped) {
                const glm::vec4 c_frame{0.98f, 0.16f, 0.16f, hovered ? 0.95f : 0.76f};
                const glm::vec4 c_diamond{1.00f, 0.28f, 0.20f, hovered ? 0.95f : 0.80f};
                const float pad_hw = hw + 0.04f;
                emit_door_frame(a.origin, a.tangent, a.normal, 0.0f, pad_hw, h + 0.04f, 0.085f, c_frame);
                if (!is_open) {
                    const glm::vec3 dc = a.origin + glm::vec3{0.0f, 0.0f, h * 0.54f};
                    const float dr = 0.22f;
                    emit_quad(dc - a.tangent * dr, dc + glm::vec3{0.0f, 0.0f, -dr},
                        dc + a.tangent * dr, dc + glm::vec3{0.0f, 0.0f, dr},
                        c_diamond, c_diamond, c_diamond, c_diamond);
                }
            }

            // 3. Warm amber-gold lock indicator on closed locked doors (flat doorway frame + lock bar).
            if (is_locked && !is_open) {
                const glm::vec4 c_lock_frame{0.98f, 0.74f, 0.18f, hovered ? 0.92f : 0.58f};
                const glm::vec4 c_lock_bar{1.00f, 0.80f, 0.24f, hovered ? 0.96f : 0.78f};
                if (!is_trapped) {
                    emit_door_frame(a.origin, a.tangent, a.normal, 0.0f, hw + 0.02f, h + 0.02f, 0.075f, c_lock_frame);
                }
                const float bar_hw = std::clamp(hw * 0.45f, 0.25f, 0.65f);
                const float bar_z = h * 0.40f;
                emit_door_rect(a.origin, a.tangent, a.normal, 0.0f, -bar_hw, bar_hw,
                    bar_z - 0.055f, bar_z + 0.055f, c_lock_bar, c_lock_bar);
                emit_door_rect(a.origin, a.tangent, a.normal, 0.0f, -0.10f, 0.10f,
                    bar_z - 0.13f, bar_z + 0.13f, c_lock_bar, c_lock_bar);
            }
        } else if (a.handle.type == ObjectType::placeable) {
            if (!finite_vec3(a.bounds_min) || !finite_vec3(a.bounds_max)) {
                continue;
            }
            if (is_trapped) {
                const glm::vec4 c_trap{0.98f, 0.18f, 0.18f, hovered ? 0.95f : 0.74f};
                emit_ground_outline(a.bounds_min, a.bounds_max, 0.14f, 0.10f, 0.04f, c_trap);
                const float pillar_h = std::clamp(a.bounds_max.z - a.bounds_min.z, 0.55f, 1.8f);
                const glm::vec4 c_pb{0.98f, 0.18f, 0.18f, hovered ? 0.65f : 0.42f};
                const glm::vec4 c_pt{0.98f, 0.18f, 0.18f, 0.0f};
                const float x0 = a.bounds_min.x - 0.14f;
                const float x1 = a.bounds_max.x + 0.14f;
                const float y0 = a.bounds_min.y - 0.14f;
                const float y1 = a.bounds_max.y + 0.14f;
                const float z0 = a.bounds_min.z + 0.04f;
                const float z1 = z0 + pillar_h;
                emit_quad({x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, c_pb, c_pb, c_pt, c_pt);
                emit_quad({x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {x1, y0, z1}, c_pb, c_pb, c_pt, c_pt);
                emit_quad({x1, y1, z0}, {x0, y1, z0}, {x0, y1, z1}, {x1, y1, z1}, c_pb, c_pb, c_pt, c_pt);
                emit_quad({x0, y1, z0}, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, c_pb, c_pb, c_pt, c_pt);
            }
            if (is_locked) {
                const glm::vec4 c_lock{0.98f, 0.74f, 0.18f, hovered ? 0.92f : 0.56f};
                const float pad = is_trapped ? 0.04f : 0.12f;
                emit_ground_outline(a.bounds_min, a.bounds_max, pad, 0.08f, 0.045f, c_lock);
            }
        }
    }

    // Paint trigger polygons:
    // - Area transition triggers paint ONLY on hover (NWN-style glowing cyan
    //   ground polygon + vertical perimeter ribbon).
    // - Trapped triggers paint a crimson ground warning polygon (brightening on hover).
    auto emit_polygon_fill_and_ribbon = [&](std::span<const glm::vec3> pts,
                                            float ribbon_h,
                                            const glm::vec4& fill_col,
                                            const glm::vec4& edge_bot,
                                            const glm::vec4& edge_top) {
        const size_t n = pts.size();
        if (n < 3u) {
            return;
        }
        float area2 = 0.0f;
        for (size_t i = 0; i < n; ++i) {
            const auto& a = pts[i];
            const auto& b = pts[(i + 1u) % n];
            area2 += a.x * b.y - b.x * a.y;
        }
        std::vector<uint32_t> poly_indices(n);
        const uint32_t base_v = static_cast<uint32_t>(out_vertices.size());
        for (size_t i = 0; i < n; ++i) {
            const size_t src = area2 >= 0.0f ? i : (n - 1u - i);
            out_vertices.push_back({pts[src] + glm::vec3{0.0f, 0.0f, 0.04f}, fill_col});
            poly_indices[i] = base_v + static_cast<uint32_t>(i);
        }
        auto cross2d = [&](uint32_t ia, uint32_t ib, uint32_t ic) noexcept {
            const auto& a = out_vertices[ia].position;
            const auto& b = out_vertices[ib].position;
            const auto& c = out_vertices[ic].position;
            return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        };
        auto point_in_tri = [&](const glm::vec3& p, uint32_t ia, uint32_t ib, uint32_t ic) noexcept {
            const auto& a = out_vertices[ia].position;
            const auto& b = out_vertices[ib].position;
            const auto& c = out_vertices[ic].position;
            const float c1 = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
            const float c2 = (c.x - b.x) * (p.y - b.y) - (c.y - b.y) * (p.x - b.x);
            const float c3 = (a.x - c.x) * (p.y - c.y) - (a.y - c.y) * (p.x - c.x);
            return c1 >= -1e-5f && c2 >= -1e-5f && c3 >= -1e-5f;
        };
        std::vector<uint32_t> ear_work = poly_indices;
        size_t guard = ear_work.size() * ear_work.size();
        while (ear_work.size() > 3u && guard-- > 0u) {
            bool clipped = false;
            const size_t m = ear_work.size();
            for (size_t i = 0; i < m; ++i) {
                const uint32_t prev = ear_work[(i + m - 1u) % m];
                const uint32_t curr = ear_work[i];
                const uint32_t next = ear_work[(i + 1u) % m];
                if (cross2d(prev, curr, next) <= 1e-6f) {
                    continue;
                }
                bool contains_other = false;
                for (size_t k = 0; k < m; ++k) {
                    const uint32_t cand = ear_work[k];
                    if (cand == prev || cand == curr || cand == next) {
                        continue;
                    }
                    if (point_in_tri(out_vertices[cand].position, prev, curr, next)) {
                        contains_other = true;
                        break;
                    }
                }
                if (!contains_other) {
                    out_indices.push_back(prev);
                    out_indices.push_back(curr);
                    out_indices.push_back(next);
                    ear_work.erase(ear_work.begin() + static_cast<std::ptrdiff_t>(i));
                    clipped = true;
                    break;
                }
            }
            if (!clipped) {
                break;
            }
        }
        if (ear_work.size() == 3u) {
            out_indices.push_back(ear_work[0]);
            out_indices.push_back(ear_work[1]);
            out_indices.push_back(ear_work[2]);
        }

        for (size_t i = 0; i < n; ++i) {
            const glm::vec3 p0 = pts[i] + glm::vec3{0.0f, 0.0f, 0.04f};
            const glm::vec3 p1 = pts[(i + 1u) % n] + glm::vec3{0.0f, 0.0f, 0.04f};
            emit_quad(p0, p1, p1 + glm::vec3{0.0f, 0.0f, ribbon_h}, p0 + glm::vec3{0.0f, 0.0f, ribbon_h},
                edge_bot, edge_bot, edge_top, edge_top);
        }
    };

    for (const auto& trig : trigger_anchors) {
        if (trig.world_points.size() < 3u) {
            continue;
        }
        const bool hovered = (hovered_target != ObjectHandle{} && trig.handle == hovered_target);
        const bool is_trans = (trig.flags & nw::object_interact_transition) != 0u;
        const bool is_trapped = (trig.flags & nw::object_interact_trapped) != 0u;

        if (is_trans && hovered) {
            emit_polygon_fill_and_ribbon(
                trig.world_points,
                std::clamp(trig.highlight_height, 0.45f, 1.8f),
                {0.16f, 0.78f, 1.00f, 0.34f},
                {0.24f, 0.88f, 1.00f, 0.80f},
                {0.10f, 0.54f, 0.98f, 0.0f});
        }
        if (is_trapped) {
            emit_polygon_fill_and_ribbon(
                trig.world_points,
                hovered ? 0.55f : 0.35f,
                {0.96f, 0.16f, 0.16f, hovered ? 0.28f : 0.14f},
                {0.98f, 0.20f, 0.18f, hovered ? 0.90f : 0.58f},
                {0.98f, 0.16f, 0.16f, 0.0f});
        }
    }

    return true;
}

const char* select_live_hold_cursor_name(
    glm::vec2 viewport_center,
    glm::vec2 cursor_point) noexcept
{
    static constexpr std::array<const char*, 16> k_hold_cursors{
        "game_hold_00",
        "game_hold_01",
        "game_hold_02",
        "game_hold_03",
        "game_hold_04",
        "game_hold_05",
        "game_hold_06",
        "game_hold_07",
        "game_hold_08",
        "game_hold_09",
        "game_hold_10",
        "game_hold_11",
        "game_hold_12",
        "game_hold_13",
        "game_hold_14",
        "game_hold_15",
    };
    const float dx = cursor_point.x - viewport_center.x;
    const float dy = cursor_point.y - viewport_center.y;
    if (!std::isfinite(dx) || !std::isfinite(dy) || (dx * dx + dy * dy) < 16.0f) {
        return "game_walk";
    }
    // Screen-up (dx = 0, dy < 0) maps to 0 rad -> game_hold_00; steps clockwise in 22.5 deg sectors.
    constexpr float k_pi = 3.14159265358979323846f;
    constexpr float k_two_pi = 2.0f * k_pi;
    constexpr float k_sector = k_two_pi / 16.0f;
    float angle = std::atan2(dx, -dy);
    if (angle < 0.0f) {
        angle += k_two_pi;
    }
    const int idx = static_cast<int>(std::floor((angle + k_sector * 0.5f) / k_sector)) & 15;
    return k_hold_cursors[static_cast<size_t>(idx)];
}

bool is_live_lootable_remains(const LivePlaySession& session, ObjectHandle target) noexcept
{
    if (target.type != ObjectType::creature || target == session.controlled_actor) { return false; }
    const auto* actor = find_live_actor(session, target);
    return actor && server::lootable_remains(actor->current.pose_flags);
}

bool is_live_hostile(const LivePlaySession& session, ObjectHandle target) noexcept
{
    if (target.type != ObjectType::creature || target == session.controlled_actor) { return false; }
    const auto* actor = find_live_actor(session, target);
    if (!actor) { return false; }
    const auto& pose = actor->current;
    return (pose.pose_flags & (server::sim_pose_flag_hostile | server::pose_flag_dead)) == server::sim_pose_flag_hostile
        && (pose.hp_max <= 0 || pose.hp_current > 0);
}

bool live_click_attacks(const LivePlaySession& session, ObjectHandle target, bool modifier) noexcept
{
    if (target == session.controlled_actor || target.type != ObjectType::creature) { return false; }
    if (modifier || session.role == server::SimSessionRole::dm) { return modifier; }
    return is_live_hostile(session, target);
}

const char* resolve_live_hover_cursor_name(
    const LivePlaySession& session,
    ObjectHandle hovered_door,
    ObjectHandle hovered_object,
    bool has_ground_hit,
    bool hostile_modifier,
    ObjectHandle hovered_trigger) noexcept
{
    auto door_cursor = [&](ObjectHandle door) noexcept -> const char* {
        const uint8_t flags = lookup_live_object_interaction_flags(session, door);
        const bool open = is_live_door_open(session, door);
        if (open) {
            if ((flags & nw::object_interact_transition) != 0u) {
                return "game_transition";
            }
            if ((flags & nw::object_interact_trapped) != 0u) {
                return "game_trap";
            }
            return "game_door";
        }
        if ((flags & nw::object_interact_trapped) != 0u) {
            return "game_trap";
        }
        if ((flags & nw::object_interact_locked) != 0u) {
            return "game_lock";
        }
        return "game_door";
    };

    if (hovered_door != ObjectHandle{}) {
        return door_cursor(hovered_door);
    }

    const bool is_dm = session.role == server::SimSessionRole::dm;
    if (hovered_object != ObjectHandle{} && (is_dm || hovered_object != session.controlled_actor)) {
        switch (hovered_object.type) {
        case ObjectType::door:
            return door_cursor(hovered_object);
        case ObjectType::placeable: {
            const uint8_t flags = lookup_live_object_interaction_flags(session, hovered_object);
            if ((flags & nw::object_interact_usable) != 0u) {
                if ((flags & nw::object_interact_trapped) != 0u) {
                    return "game_trap";
                }
                return (flags & nw::object_interact_locked) != 0u ? "game_lock" : "game_use";
            }
            break;
        }
        case ObjectType::item:
            return "game_pickup";
        case ObjectType::creature:
            if (is_live_lootable_remains(session, hovered_object)) { return "game_use"; }
            if (is_dm && !hostile_modifier) {
                return "game_default";
            }
            return live_click_attacks(session, hovered_object, hostile_modifier) ? "game_attack" : "game_talk";
        default:
            break;
        }
    }

    if (hovered_trigger != ObjectHandle{}) {
        const uint8_t flags = lookup_live_object_interaction_flags(session, hovered_trigger);
        if ((flags & nw::object_interact_transition) != 0u) {
            return "game_transition";
        }
        if ((flags & nw::object_interact_trapped) != 0u) {
            return "game_trap";
        }
    }

    return has_ground_hit ? "game_walk" : "game_default";
}

} // namespace nw::toolset
