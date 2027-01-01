#include "preview_model_animation.hpp"

#include "preview_scene.hpp"

#include <nw/log.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace nw::render::viewer {

AreaDoorAnimationLease::AreaDoorAnimationLease() = default;
AreaDoorAnimationLease::~AreaDoorAnimationLease() = default;
AreaDoorAnimationLease::AreaDoorAnimationLease(
    AreaDoorAnimationLease&&) noexcept = default;
AreaDoorAnimationLease& AreaDoorAnimationLease::operator=(
    AreaDoorAnimationLease&&) noexcept = default;

namespace {

using namespace std::string_view_literals;

uint32_t find_render_model_animation_clip(const nw::render::RenderModel& model, std::string_view clip_name) noexcept
{
    if (clip_name.empty()) {
        return std::numeric_limits<uint32_t>::max();
    }

    for (uint32_t i = 0; i < static_cast<uint32_t>(model.animations.size()); ++i) {
        if (model.animations[i].name == clip_name) {
            return i;
        }
    }
    return std::numeric_limits<uint32_t>::max();
}

uint32_t find_creature_clip(const nw::render::RenderModel& model, std::span<const std::string> clips)
{
    for (const auto& name : clips) {
        const auto clip = find_render_model_animation_clip(model, name);
        if (clip != UINT32_MAX) { return clip; }
    }
    return UINT32_MAX;
}

struct LocomotionClipSelection {
    uint32_t clip = std::numeric_limits<uint32_t>::max();
    float playback_rate = 1.0f;
};

struct DoorClipSelection {
    std::string_view transition;
    std::string_view hold;
};

bool ensure_render_model_animation_backend(
    nw::render::ModelInstance& instance,
    const nw::render::RenderModel& model,
    size_t model_index);

DoorClipSelection door_clip_selection(
    const AreaDoorAnimationInput& input) noexcept
{
    if (input.owner.type == nw::ObjectType::placeable) {
        return input.state == AreaDoorAnimationState::closed
            ? DoorClipSelection{"open2close"sv, "close"sv}
            : DoorClipSelection{"close2open"sv, "open"sv};
    }
    switch (input.state) {
    case AreaDoorAnimationState::closed:
        return {
            .transition = input.side == 0 ? "closing1"sv : "closing2"sv,
            .hold = "closed"sv,
        };
    case AreaDoorAnimationState::open1:
        return {.transition = "opening1"sv, .hold = "opened1"sv};
    case AreaDoorAnimationState::open2:
        return {.transition = "opening2"sv, .hold = "opened2"sv};
    }
    return {};
}

bool valid_door_animation_input(
    std::span<const AreaDoorAnimationInput> inputs,
    size_t index) noexcept
{
    const auto& input = inputs[index];
    if (input.owner.type == nw::ObjectType::placeable) {
        if (input.side || (input.state != AreaDoorAnimationState::closed && input.state != AreaDoorAnimationState::open1)) { return false; }
    } else if (input.owner.type != nw::ObjectType::door || input.side > 1) {
        return false;
    }
    for (size_t previous = 0; previous < index; ++previous) {
        if (inputs[previous].owner == inputs[index].owner) return false;
    }
    return true;
}

const AreaDoorAnimationInput* find_door_animation_input(
    std::span<const AreaDoorAnimationInput> inputs,
    nw::ObjectHandle owner) noexcept
{
    for (size_t index = 0; index < inputs.size(); ++index) {
        if (inputs[index].owner == owner
            && valid_door_animation_input(inputs, index)) {
            return &inputs[index];
        }
    }
    return nullptr;
}

bool select_door_clip(nw::render::ModelInstance& instance,
    const nw::render::RenderModel& model,
    size_t model_index,
    uint32_t clip,
    float time,
    float playback_rate,
    bool looping)
{
    if (clip == std::numeric_limits<uint32_t>::max()
        || clip >= model.animations.size()
        || model.skeletons.empty()
        || !ensure_render_model_animation_backend(instance, model, model_index)) {
        return false;
    }
    instance.scene_animation_enabled = true;
    instance.animation.clip = clip;
    instance.animation.time = time;
    instance.animation.playback_rate = playback_rate;
    instance.animation.looping = looping;
    instance.animation.enabled = true;
    return true;
}

bool ensure_render_model_animation_backend(
    nw::render::ModelInstance& instance,
    const nw::render::RenderModel& model,
    size_t model_index)
{
    if (instance.animation.backend) {
        return true;
    }

    auto backend = nw::render::make_render_model_animation_backend(model);
    if (!backend) {
        LOG_F(WARNING, "Failed to build Ozz RenderModel animation backend for model {} instance {}", model.name, model_index);
        return false;
    }
    LOG_F(INFO, "RenderModel animation backend for model {} instance {}: ozz", model.name, model_index);
    instance.animation.backend = std::move(backend);
    instance.animation.published_inputs.valid = false;
    return true;
}

} // namespace

std::vector<std::string> collect_render_model_animation_names(const nw::render::RenderModel& model)
{
    std::vector<std::string> result;
    result.reserve(model.animations.size());
    for (size_t i = 0; i < model.animations.size(); ++i) {
        const auto& clip = model.animations[i];
        if (!clip.name.empty()) {
            result.push_back(clip.name);
        } else {
            result.push_back("clip " + std::to_string(i));
        }
    }
    return result;
}

bool supports_render_model_animations(const PreviewScene& scene) noexcept
{
    if (scene.is_area) {
        return false;
    }
    for (const auto& model : scene.static_models) {
        if (model && !model->animations.empty()) {
            return true;
        }
    }
    return false;
}

void rebuild_render_model_animation_instances(PreviewScene& scene, uint32_t clip_index, float time)
{
    time = std::max(0.0f, time);
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        const auto& model = scene.static_models[model_index];
        auto* instance = scene.static_model_instance(model_index);
        if (!instance) {
            continue;
        }

        const bool scene_animation_enabled = instance->scene_animation_enabled;
        instance->animation = {};
        if (!scene_animation_enabled) {
            continue;
        }
        instance->animation.looping = true;
        instance->animation.clip = clip_index;
        instance->animation.time = time;
        instance->animation.enabled = model && !model->animations.empty() && !model->skeletons.empty();
        if (!model || !instance->animation.enabled) {
            continue;
        }

        ensure_render_model_animation_backend(*instance, *model, model_index);
    }
}

void set_render_model_animation_time(PreviewScene& scene, float time)
{
    time = std::max(0.0f, time);
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        const auto& model = scene.static_models[model_index];
        if (!model || model->animations.empty()) {
            continue;
        }
        if (auto* instance = scene.static_model_instance(model_index);
            instance && instance->scene_animation_enabled) {
            instance->animation.time = time;
        }
    }
}

void set_render_model_animation_clip(PreviewScene& scene, uint32_t clip_index, float time)
{
    time = std::max(0.0f, time);
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        const auto& model = scene.static_models[model_index];
        if (!model || model->animations.empty()) {
            continue;
        }
        if (auto* instance = scene.static_model_instance(model_index);
            instance && instance->scene_animation_enabled) {
            instance->animation.overlay = {};
            instance->animation.clip = clip_index;
            instance->animation.time = time;
            instance->animation.playback_rate = 1.0f;
            instance->animation.looping = true;
            instance->animation.enabled = !model->skeletons.empty();
        }
    }
}

bool set_render_model_animation_clip_by_name(PreviewScene& scene, std::string_view clip_name, float time)
{
    time = std::max(0.0f, time);
    bool selected = false;
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        const auto& model = scene.static_models[model_index];
        if (!model || model->animations.empty()) {
            continue;
        }

        const uint32_t clip_index = find_render_model_animation_clip(*model, clip_name);
        if (clip_index == std::numeric_limits<uint32_t>::max()) {
            continue;
        }

        auto* instance = scene.static_model_instance(model_index);
        if (!instance || !instance->scene_animation_enabled) {
            continue;
        }

        const bool can_sample_model_animation = !model->skeletons.empty();
        if (can_sample_model_animation && !ensure_render_model_animation_backend(*instance, *model, model_index)) {
            continue;
        }
        instance->animation.clip = clip_index;
        instance->animation.overlay = {};
        instance->animation.time = time;
        instance->animation.playback_rate = 1.0f;
        instance->animation.looping = true;
        instance->animation.enabled = can_sample_model_animation;
        selected = true;
    }
    if (selected) {
        scene.rebuild_particles(clip_name);
    }
    return selected;
}

std::string_view find_first_render_model_animation_clip_name(
    const PreviewScene& scene,
    std::span<const std::string_view> clip_names) noexcept
{
    if (scene.is_area) {
        return {};
    }

    for (const auto clip_name : clip_names) {
        if (clip_name.empty()) {
            continue;
        }

        for (const auto& model : scene.static_models) {
            if (!model || model->animations.empty()) {
                continue;
            }
            if (find_render_model_animation_clip(*model, clip_name) != std::numeric_limits<uint32_t>::max()) {
                return clip_name;
            }
        }
    }

    return {};
}

bool set_render_model_animation_clip_by_first_name(
    PreviewScene& scene,
    std::span<const std::string_view> clip_names,
    float time)
{
    const auto clip_name = find_first_render_model_animation_clip_name(scene, clip_names);
    return !clip_name.empty() && set_render_model_animation_clip_by_name(scene, clip_name, time);
}

bool set_default_render_model_animation_clip(
    PreviewScene& scene,
    std::span<const std::string_view> preferred_clip_names,
    float time)
{
    time = std::max(0.0f, time);
    bool selected = false;
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        const auto& model = scene.static_models[model_index];
        if (!model || model->animations.empty()) {
            continue;
        }

        auto* instance = scene.static_model_instance(model_index);
        if (!instance || !instance->scene_animation_enabled) {
            continue;
        }

        uint32_t clip_index = 0;
        for (const auto clip_name : preferred_clip_names) {
            const uint32_t candidate = find_render_model_animation_clip(*model, clip_name);
            if (candidate != std::numeric_limits<uint32_t>::max()) {
                clip_index = candidate;
                break;
            }
        }

        const bool can_sample_model_animation = !model->skeletons.empty();
        if (can_sample_model_animation && !ensure_render_model_animation_backend(*instance, *model, model_index)) {
            continue;
        }
        instance->animation.clip = clip_index;
        instance->animation.time = time;
        const bool door_hold = scene.root_object.type == nw::ObjectType::door
            || (model_index < scene.static_area_model_info.size()
                && scene.static_area_model_info[model_index].kind == nw::ObjectType::door);
        instance->animation.overlay = {};
        instance->animation.playback_rate = door_hold ? 0.0f : 1.0f;
        instance->animation.looping = !door_hold;
        instance->animation.enabled = can_sample_model_animation;
        selected = true;
    }
    if (selected) {
        scene.rebuild_particles();
    }
    return selected;
}

bool prime_scene_hold_animation(PreviewScene& scene)
{
    bool loaded_render_model_animation = false;
    if (!scene.hold_animation.empty()) {
        const std::string_view animation = scene.hold_animation;
        for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
            if (auto* instance = scene.static_model_instance(model_index)) {
                const bool scene_animation_enabled = instance->scene_animation_enabled;
                instance->animation = {};
                instance->scene_animation_enabled = scene_animation_enabled;
            }
        }
        loaded_render_model_animation = set_render_model_animation_clip_by_name(scene, animation, 0.0f);
    } else {
        rebuild_render_model_animation_instances(scene, 0, 0.0f);
        const auto& idle = creature_animations()[CreatureMotion::idle].clips;
        std::vector<std::string_view> holds(idle.begin(), idle.end());
        holds.insert(holds.end(), {"closed", "opened1", "open", "default", "on", "impact"});
        loaded_render_model_animation = set_default_render_model_animation_clip(scene, holds, 0.0f);
    }
    if (loaded_render_model_animation) {
        advance_render_model_animation_times(scene, 0.033f);
        scene.update(33);
    }
    return loaded_render_model_animation;
}

AreaCreatureAnimationStats update_area_creature_animations(
    PreviewScene& scene,
    std::span<const AreaCreatureAnimationInput> inputs)
{
    AreaCreatureAnimationStats stats{
        .input_count = static_cast<uint32_t>(
            std::min<size_t>(inputs.size(), std::numeric_limits<uint32_t>::max())),
    };
    if (!scene.is_area || inputs.empty()) {
        return stats;
    }

    const auto& motions = creature_animations();
    using Motion = CreatureMotion;
    using Action = AreaCreatureActionAnimation;
    using Loc = AreaCreatureLocomotion;
    const auto valid_input = [&inputs](size_t index) {
        if (inputs[index].owner.type != nw::ObjectType::creature
            || inputs[index].locomotion > AreaCreatureLocomotion::dead
            || inputs[index].action > Action::cast
            || !std::isfinite(inputs[index].action_time) || inputs[index].action_time < 0.0f) {
            return false;
        }
        for (size_t previous = 0; previous < index; ++previous) {
            if (inputs[previous].owner == inputs[index].owner) {
                return false;
            }
        }
        return true;
    };
    for (size_t input_index = 0; input_index < inputs.size(); ++input_index) {
        stats.rejected_input_count += !valid_input(input_index);
    }

    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        if (model_index >= scene.static_area_model_info.size()
            || scene.static_area_model_info[model_index].kind != nw::ObjectType::creature) {
            continue;
        }

        const auto owner = scene.static_area_model_info[model_index].object;
        const AreaCreatureAnimationInput* input = nullptr;
        for (size_t input_index = 0; input_index < inputs.size(); ++input_index) {
            if (inputs[input_index].owner == owner && valid_input(input_index)) {
                input = &inputs[input_index];
                break;
            }
        }
        if (!input) {
            continue;
        }
        ++stats.matched_model_count;

        const auto& model = scene.static_models[model_index];
        auto* instance = scene.static_model_instance(model_index);
        const auto cast = std::ranges::find(scene.casts, owner, &SceneCastState::owner);
        // Hand attachments have no clips of their own. Drinking and casting
        // hide both items. Pickup hides only the main hand.
        const auto& info = scene.static_area_model_info[model_index];
        if (instance && (info.main_hand_item || info.off_hand_item)) {
            instance->visible = cast == scene.casts.end() && input->action != Action::drink
                && input->action != Action::conjure && input->action != Action::cast && !(info.main_hand_item && input->action == Action::pickup);
            continue;
        }
        if (!model || !instance || !instance->scene_animation_enabled
            || model->animations.empty() || model->skeletons.empty()) {
            ++stats.missing_clip_count;
            continue;
        }

        const auto previous_overlay = instance->animation.overlay;
        instance->animation.overlay = {};
        LocomotionClipSelection selection;
        const auto clip = [&](Motion motion) { return find_creature_clip(*model, motions[motion].clips); };
        // Use the same gesture for the stage, its outgoing blend and recovery.
        // A rig may only supply the profile's default clips.
        const auto cast_key = cast == scene.casts.end() ? input->cast_key : cast->key;
        const auto recipe = cast_key == UINT64_MAX ? scene.cast_recipes.end() : scene.cast_recipes.find(cast_key);
        const float follow = recipe == scene.cast_recipes.end() ? 0.f : recipe->second.follow_through;
        const auto spell_clip = [&](Motion motion) {
            if (recipe != scene.cast_recipes.end()) {
                const auto& name = motion == Motion::conjure ? recipe->second.conjure_clip : recipe->second.cast_clip;
                const auto index = find_render_model_animation_clip(*model, name);
                if (index != UINT32_MAX) { return index; }
            }
            return clip(motion);
        };
        const auto guard_clip = [&](Motion motion) {
            if (input->alternate_guard) {
                const auto index = find_creature_clip(*model, motions[motion].alternate_clips);
                if (index != UINT32_MAX) { return index; }
            }
            return clip(motion);
        };
        const auto hand_clip = [&](Motion armed, Motion unarmed) {
            if (scene.static_area_model_info[model_index].main_hand_occupied) {
                const auto index = guard_clip(armed);
                if (index != UINT32_MAX) { return index; }
            }
            return guard_clip(unarmed);
        };
        const auto action = input->locomotion == Loc::dead ? Action::fall : input->action;
        float action_time = input->action_time;
        if (action != Action::none) {
            switch (action) {
            case Action::swing:
                selection.clip = hand_clip(Motion::armed_swing, Motion::swing);
                break;
            case Action::dodge:
                selection.clip = clip(Motion::dodge);
                break;
            case Action::flinch:
                selection.clip = clip(Motion::flinch);
                break;
            case Action::fall:
                if (input->action == Action::fall) { selection.clip = clip(Motion::fall); }
                if (selection.clip == UINT32_MAX) {
                    selection.clip = clip(Motion::dead);
                    action_time = 0;
                }
                if (selection.clip == UINT32_MAX && input->action != Action::fall) {
                    // A rig without a separate hold can rest on its last fall frame.
                    selection.clip = clip(Motion::fall);
                    if (selection.clip != UINT32_MAX) { action_time = model->animations[selection.clip].duration; }
                }
                break;
            case Action::conjure:
            case Action::cast: {
                const bool releasing = action == Action::cast;
                const auto motion = releasing ? Motion::cast : Motion::conjure;
                selection.clip = spell_clip(motion);
                if (selection.clip == UINT32_MAX) { break; }
                const float window = input->action_duration > 0.0f ? input->action_duration : motions[motion].duration;
                if (window <= 0.0f) { break; }
                if (releasing && (recipe == scene.cast_recipes.end() || recipe->second.conjure_fraction > 0.f)) {
                    const float blend = std::min(window, motions[motion].delay);
                    if (action_time < blend) {
                        const auto previous = spell_clip(Motion::conjure);
                        if (previous != UINT32_MAX) {
                            instance->animation.overlay = {previous, model->animations[previous].duration,
                                1.0f - glm::smoothstep(0.0f, blend, action_time)};
                        }
                    }
                }
                // The model's cast event is at its last key. Sample the full
                // clip over the gameplay window so the hand reaches it at release.
                action_time = model->animations[selection.clip].duration * std::clamp(action_time / window, 0.0f, 1.0f);
                break;
            }
            case Action::drink:
                selection.clip = clip(Motion::drink);
                break;
            case Action::pickup:
                selection.clip = clip(Motion::pickup);
                break;
            case Action::draw_right:
                selection.clip = clip(Motion::draw_right);
                break;
            case Action::draw_left:
                selection.clip = clip(Motion::draw_left);
                break;
            case Action::none:
                break;
            }
            if (selection.clip == UINT32_MAX) {
                ++stats.missing_clip_count;
            } else if (action == Action::draw_right || action == Action::draw_left || action == Action::drink) {
                instance->animation.overlay = {selection.clip,
                    std::min(action_time, model->animations[selection.clip].duration)};
            } else if (action != Action::flinch || action_time < model->animations[selection.clip].duration) {
                if (!ensure_render_model_animation_backend(*instance, *model, model_index)) {
                    ++stats.missing_clip_count;
                    continue;
                }
                const float time = std::min(action_time, model->animations[selection.clip].duration);
                stats.changed_model_count += previous_overlay.clip != UINT32_MAX || !instance->animation.enabled
                    || instance->animation.clip != selection.clip || instance->animation.time != time
                    || instance->animation.playback_rate != 0.0f || instance->animation.looping;
                instance->animation.clip = selection.clip;
                instance->animation.time = time;
                instance->animation.playback_rate = 0.0f;
                instance->animation.looping = false;
                instance->animation.enabled = true;
                continue;
            }
        }
        // Keep the last casting pose over the moving base, including changes
        // of direction during recovery. New actions take priority.
        if (action == Action::none && cast != scene.casts.end() && cast->recovery >= 0.f) {
            const auto index = spell_clip(Motion::cast);
            const float blend = motions[Motion::cast].delay;
            if (index != UINT32_MAX && blend > 0.f && cast->duration > 0.f) {
                const float progress = follow > 0.f ? 1.f : std::clamp(cast->stage_time / cast->duration, 0.f, 1.f);
                instance->animation.overlay = {index, model->animations[index].duration * progress,
                    1.f - glm::smoothstep(follow, follow + blend, cast->recovery)};
            }
        }
        const bool overlay_changed = previous_overlay.clip != instance->animation.overlay.clip
            || (previous_overlay.clip != UINT32_MAX && (previous_overlay.time != instance->animation.overlay.time || previous_overlay.weight != instance->animation.overlay.weight));
        selection = {};
        switch (action == Action::pickup ? Loc::idle : input->locomotion) {
        case Loc::walking_forward:
            selection.clip = clip(Motion::walk);
            break;
        case Loc::running_forward:
            selection.clip = clip(Motion::run);
            break;
        case Loc::walking_backward:
            selection.clip = clip(Motion::back);
            break;
        case Loc::strafing_left:
            selection.clip = clip(Motion::strafe_left);
            break;
        case Loc::strafing_right:
            selection.clip = clip(Motion::strafe_right);
            break;
        case Loc::turning_left:
            selection.clip = clip(Motion::turn_left);
            if (selection.clip == UINT32_MAX) {
                selection.clip = clip(Motion::turn_right);
                selection.playback_rate = -1.0f;
            }
            break;
        case Loc::turning_right:
            selection.clip = clip(Motion::turn_right);
            break;
        case Loc::dead:
            // No death clips. Stop the last pose instead of replaying a living action.
            stats.changed_model_count += overlay_changed || instance->animation.playback_rate != 0.0f;
            instance->animation.playback_rate = 0.0f;
            continue;
        case Loc::idle:
            if (input->combat_ready) { selection.clip = hand_clip(Motion::armed_ready, Motion::ready); }
            if (selection.clip == UINT32_MAX) { selection.clip = clip(Motion::idle); }
            break;
        }
        if (selection.clip == std::numeric_limits<uint32_t>::max()) {
            ++stats.missing_clip_count;
            stats.changed_model_count += overlay_changed;
            continue;
        }
        const float rate_scale = (std::isfinite(input->playback_scale) && input->playback_scale > 0.0f)
            ? std::clamp(input->playback_scale, 0.25f, 3.0f)
            : 1.0f;
        selection.playback_rate *= rate_scale;
        const bool same_direction = (instance->animation.playback_rate < 0.0f) == (selection.playback_rate < 0.0f);
        if (instance->animation.enabled
            && instance->animation.clip == selection.clip
            && instance->animation.looping
            && same_direction) {
            if (instance->animation.playback_rate != selection.playback_rate) {
                instance->animation.playback_rate = selection.playback_rate;
                ++stats.changed_model_count;
            } else {
                stats.changed_model_count += overlay_changed;
            }
            continue;
        }
        if (!ensure_render_model_animation_backend(*instance, *model, model_index)) {
            ++stats.missing_clip_count;
            continue;
        }
        instance->animation.clip = selection.clip;
        instance->animation.time = selection.playback_rate < 0.0f
            ? model->animations[selection.clip].duration
            : 0.0f;
        instance->animation.playback_rate = selection.playback_rate;
        instance->animation.looping = true;
        instance->animation.enabled = true;
        ++stats.changed_model_count;
    }
    return stats;
}

AreaDoorAnimationStats update_area_door_animations(
    PreviewScene& scene,
    std::span<const AreaDoorAnimationInput> inputs)
{
    AreaDoorAnimationStats stats{
        .input_count = static_cast<uint32_t>(
            std::min<size_t>(inputs.size(), std::numeric_limits<uint32_t>::max())),
    };
    if (!scene.is_area || inputs.empty()) return stats;

    auto& changed_particle_models = scene.particle_rebuild_model_scratch;
    changed_particle_models.clear();

    for (size_t input_index = 0; input_index < inputs.size(); ++input_index) {
        stats.rejected_input_count
            += !valid_door_animation_input(inputs, input_index);
    }

    // A door can own more than one joined model row. Read the model and
    // instance for the current row inside the loop; no row-zero state is
    // broadcast across a joined door.
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        if (model_index >= scene.static_area_model_info.size()) continue;
        const auto& info = scene.static_area_model_info[model_index];
        if (info.kind != nw::ObjectType::door && info.kind != nw::ObjectType::placeable) continue;

        const auto* input = find_door_animation_input(inputs, info.object);
        if (!input) continue;
        ++stats.matched_model_count;

        if (model_index > std::numeric_limits<uint32_t>::max()) {
            ++stats.missing_clip_count;
            continue;
        }

        const auto& model = scene.static_models[model_index];
        auto* instance = scene.static_model_instance(model_index);
        if (!model || !instance || model->animations.empty()
            || model->skeletons.empty()) {
            ++stats.missing_clip_count;
            continue;
        }

        const auto names = door_clip_selection(*input);
        const uint32_t transition_clip
            = find_render_model_animation_clip(*model, names.transition);
        const uint32_t hold_clip
            = find_render_model_animation_clip(*model, names.hold);

        if (input->phase == AreaDoorAnimationPhase::transition) {
            float start = 0.0f;
            const auto& previous = instance->animation;
            if (info.kind == ObjectType::placeable && previous.enabled && previous.playback_rate > 0.0f
                && previous.clip < model->animations.size() && transition_clip < model->animations.size()) {
                // Reversing a moving lid starts at the complementary fraction
                // of its opposite clip. The two durations need not be equal.
                const auto& old = model->animations[previous.clip];
                const auto opposite = input->state == AreaDoorAnimationState::closed ? "close2open"sv : "open2close"sv;
                if (old.name == opposite && old.duration > 0.f && previous.time < old.duration) {
                    start = (1.f - std::clamp(previous.time / old.duration, 0.f, 1.f)) * model->animations[transition_clip].duration;
                }
            }
            if (select_door_clip(*instance, *model, model_index,
                    transition_clip, start, 1.0f, false)) {
                changed_particle_models.push_back(
                    static_cast<uint32_t>(model_index));
                ++stats.changed_model_count;
                continue;
            }
            if (select_door_clip(*instance, *model, model_index,
                    hold_clip, 0.0f, 0.0f, false)) {
                changed_particle_models.push_back(
                    static_cast<uint32_t>(model_index));
                ++stats.changed_model_count;
            } else {
                ++stats.missing_clip_count;
            }
            continue;
        }

        if (instance->animation.enabled
            && instance->animation.clip == transition_clip
            && transition_clip < model->animations.size()) {
            const float duration = model->animations[transition_clip].duration;
            if (std::isfinite(duration) && duration > 0.0f
                && instance->animation.time < duration) {
                ++stats.playing_transition_count;
                continue;
            }
            if (hold_clip == std::numeric_limits<uint32_t>::max()) {
                instance->animation.time = std::max(0.0f, duration);
                instance->animation.playback_rate = 0.0f;
                instance->animation.looping = false;
                ++stats.frozen_transition_count;
                continue;
            }
        }

        if (instance->animation.enabled
            && instance->animation.clip == hold_clip
            && instance->animation.playback_rate == 0.0f) {
            continue;
        }
        if (select_door_clip(*instance, *model, model_index,
                hold_clip, 0.0f, 0.0f, false)) {
            changed_particle_models.push_back(
                static_cast<uint32_t>(model_index));
            ++stats.changed_model_count;
        } else {
            ++stats.missing_clip_count;
        }
    }
    scene.rebuild_model_particles(changed_particle_models);
    changed_particle_models.clear();
    return stats;
}

AreaDoorAnimationStats begin_area_door_animation_lease(
    PreviewScene& scene,
    std::span<const AreaDoorAnimationInput> inputs,
    AreaDoorAnimationLease& lease)
{
    AreaDoorAnimationStats stats{
        .input_count = static_cast<uint32_t>(
            std::min<size_t>(inputs.size(), std::numeric_limits<uint32_t>::max())),
    };
    if (lease.active || !scene.is_area) {
        stats.rejected_input_count = stats.input_count;
        return stats;
    }
    for (size_t input_index = 0; input_index < inputs.size(); ++input_index) {
        stats.rejected_input_count
            += !valid_door_animation_input(inputs, input_index);
    }
    if (stats.rejected_input_count != 0) return stats;

    lease.rows.clear();
    lease.rows.reserve(scene.static_models.size());
    lease.particle_model_indices.clear();
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        if (model_index >= scene.static_area_model_info.size()) continue;
        const auto& info = scene.static_area_model_info[model_index];
        if ((info.kind != nw::ObjectType::door && info.kind != nw::ObjectType::placeable)
            || !find_door_animation_input(inputs, info.object)) {
            continue;
        }
        auto* instance = scene.static_model_instance(model_index);
        if (!instance) continue;
        if (model_index > std::numeric_limits<uint32_t>::max()) {
            ++stats.missing_clip_count;
            continue;
        }
        lease.particle_model_indices.push_back(
            static_cast<uint32_t>(model_index));
        const auto& animation = instance->animation;
        lease.rows.push_back(AreaDoorAnimationRestoreRow{
            .instance = scene.static_model_instance_handles[model_index],
            .owner = info.object,
            .pose = animation.pose,
            .skin_matrices = animation.skin_matrices,
            .attachment_node_world_transforms
            = instance->attachment_node_world_transforms,
            .attachment_node_transform_valid
            = instance->attachment_node_transform_valid,
            .clip = animation.clip,
            .time = animation.time,
            .playback_rate = animation.playback_rate,
            .looping = animation.looping,
            .enabled = animation.enabled,
            .scene_animation_enabled = instance->scene_animation_enabled,
            .had_backend = static_cast<bool>(animation.backend),
        });
    }

    auto& changed_particle_models = scene.particle_rebuild_model_scratch;
    changed_particle_models.reserve(lease.rows.size());

    lease.particle_positions.clear();
    lease.particles.clear();
    lease.particle_positions.reserve(scene.particles.size());
    lease.particles.reserve(scene.particles.size());
    size_t write_index = 0;
    for (size_t read_index = 0; read_index < scene.particles.size(); ++read_index) {
        auto& particles = scene.particles[read_index];
        if (std::find(lease.particle_model_indices.begin(),
                lease.particle_model_indices.end(),
                particles.owner_model_index)
            != lease.particle_model_indices.end()) {
            lease.particle_positions.push_back(read_index);
            lease.particles.push_back(std::move(particles));
            continue;
        }
        if (write_index != read_index) {
            scene.particles[write_index] = std::move(particles);
        }
        ++write_index;
    }
    scene.particles.erase(
        scene.particles.begin() + static_cast<std::ptrdiff_t>(write_index),
        scene.particles.end());
    scene.rebuild_model_particles(lease.particle_model_indices);

    lease.active = true;
    return update_area_door_animations(scene, inputs);
}

bool restore_area_door_animation_lease(
    PreviewScene& scene,
    AreaDoorAnimationLease& lease) noexcept
{
    if (!lease.active) return true;
    bool restored_all = true;
    for (auto& row : lease.rows) {
        auto* instance = scene.model_instances.get(row.instance);
        if (!instance) {
            restored_all = false;
            continue;
        }
        auto& animation = instance->animation;
        std::swap(animation.pose, row.pose);
        animation.skin_matrices.swap(row.skin_matrices);
        instance->attachment_node_world_transforms.swap(
            row.attachment_node_world_transforms);
        instance->attachment_node_transform_valid.swap(
            row.attachment_node_transform_valid);
        animation.clip = row.clip;
        animation.time = row.time;
        animation.playback_rate = row.playback_rate;
        animation.looping = row.looping;
        animation.enabled = row.enabled;
        instance->scene_animation_enabled = row.scene_animation_enabled;
        if (!row.had_backend) animation.backend.reset();
        animation.published_inputs.valid = false;
    }

    scene.particles.erase(
        std::remove_if(scene.particles.begin(), scene.particles.end(),
            [&lease](const SceneParticleSystem& particles) {
                return std::find(lease.particle_model_indices.begin(),
                           lease.particle_model_indices.end(),
                           particles.owner_model_index)
                    != lease.particle_model_indices.end();
            }),
        scene.particles.end());
    bool particle_rows_valid
        = lease.particle_positions.size() == lease.particles.size()
        && lease.particles.size()
            <= scene.particles.capacity() - scene.particles.size();
    size_t restored_particle_count = scene.particles.size();
    for (const size_t position : lease.particle_positions) {
        if (position > restored_particle_count) {
            particle_rows_valid = false;
            break;
        }
        ++restored_particle_count;
    }
    if (!particle_rows_valid) {
        restored_all = false;
    } else {
        for (size_t index = 0; index < lease.particles.size(); ++index) {
            const size_t position = lease.particle_positions[index];
            scene.particles.insert(
                scene.particles.begin()
                    + static_cast<std::ptrdiff_t>(position),
                std::move(lease.particles[index]));
        }
    }
    lease.rows.clear();
    lease.particle_model_indices.clear();
    lease.particle_positions.clear();
    lease.particles.clear();
    lease.active = false;
    return restored_all;
}

void advance_render_model_animation_times(PreviewScene& scene, float dt)
{
    dt = std::max(0.0f, dt);
    for (auto& cast : scene.casts) {
        if (cast.recovery >= 0.f) { cast.recovery += dt; }
    }
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        const auto& model = scene.static_models[model_index];
        if (!model || model->animations.empty()) {
            continue;
        }
        if (auto* instance = scene.static_model_instance(model_index);
            instance && instance->scene_animation_enabled) {
            auto& animation = instance->animation;
            if (!std::isfinite(animation.playback_rate)) {
                animation.playback_rate = 1.0f;
            }
            animation.time += dt * animation.playback_rate;
            if (animation.playback_rate < 0.0f && animation.looping
                && animation.clip < model->animations.size()) {
                const float duration = model->animations[animation.clip].duration;
                if (duration > 0.0f && animation.time < 0.0f) {
                    animation.time = std::fmod(animation.time, duration) + duration;
                }
            }
        }
    }
}

void collect_render_model_animation_samples(
    std::vector<nw::render::ModelInstanceAnimationSample>& out,
    PreviewScene& scene)
{
    out.clear();
    out.reserve(scene.static_models.size());
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        const auto& model = scene.static_models[model_index];
        if (!model) {
            continue;
        }
        auto* instance = scene.static_model_instance(model_index);
        if (!instance) {
            continue;
        }
        out.push_back(nw::render::ModelInstanceAnimationSample{
            .instance = instance,
            .model = model.get(),
        });
    }
}

nw::render::ModelInstanceAnimationSampleStats sample_render_model_animations(
    std::vector<nw::render::ModelInstanceAnimationSample>& scratch,
    PreviewScene& scene,
    bool allow_reference_fallback)
{
    collect_render_model_animation_samples(scratch, scene);
    return nw::render::sample_changed_model_instance_animations(scratch, allow_reference_fallback);
}

} // namespace nw::render::viewer
