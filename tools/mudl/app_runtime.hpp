#pragma once

#include "mudl_commands.hpp"

#include <nw/render/viewer/area_lighting.hpp>
#include <nw/render/viewer/camera.hpp>
#include <nw/render/viewer/forward_plus.hpp>
#include <nw/render/viewer/preview_model_animation.hpp>
#include <nw/render/viewer/preview_model_draws.hpp>
#include <nw/render/viewer/preview_render_resources.hpp>
#include <nw/render/viewer/preview_scene.hpp>
#include <nw/render/viewer/scene_debug.hpp>

#include <nw/gfx/gfx.hpp>
#include <nw/render/animation_backend.hpp>
#include <nw/render/model_draw.hpp>
#include <nw/render/model_instance_animation.hpp>
#include <nw/render/nwn/nwn_animation.hpp>
#include <nw/render/shader_provider.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw {
struct Module;
}

namespace mudl {

static constexpr float kVfxSequenceDefaultDistance = 10.0f;
static constexpr std::string_view kVfxSequenceCasterModel = "c_aribeth";
static constexpr std::string_view kVfxSequenceTargetModel = "c_aribeth";
inline constexpr size_t kInvalidVfxSequenceModelIndex = std::numeric_limits<size_t>::max();
inline constexpr const char* kDefaultStaticPbrEnvironmentPath = "tests/test_data/renderer/MetalRoughSpheres/glTF/papermill.ktx";
inline constexpr float kStaticPbrReferenceIblStrength = 0.80f;
inline constexpr float kStaticPbrReferenceExposure = 1.0f;

enum class DragMode {
    none,
    orbit,
    pan,
};

enum class LoadedSceneKind {
    none,
    model,
    vfx_sequence,
    area,
};

enum class StaticPbrEnvironmentPolicy {
    scene_authored,
    reference_ibl,
};

struct AppState {
    struct VfxSequencePlaybackStep {
        size_t model_index = 0;
        int start_ms = 0;
        int end_ms = 0;
        glm::vec3 start_pos{0.0f};
        glm::vec3 end_pos{0.0f};
        bool target_side = false;
        VfxSequenceStepKind kind = VfxSequenceStepKind::model;
        bool uses_target_point = false;
        VfxProjectileTransportKind projectile_transport = VfxProjectileTransportKind::none;
        VfxTargetPointKind target_point_kind = VfxTargetPointKind::none;
        VfxProjectilePathKind projectile_path = VfxProjectilePathKind::default_path;
        VfxProjectileOrientationKind projectile_orientation = VfxProjectileOrientationKind::none;
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 authored_axis{0.0f, 0.0f, 1.0f};
        bool has_authored_axis = false;
        std::string caster_animation;
        std::string animation;
        bool has_source_anchor = false;
        uint32_t source_anchor_socket_index = nw::render::kInvalidModelNodeIndex;
        float scale = 1.0f;
    };

    // Graphics
    nw::gfx::Core* gfx_core = nullptr;
    nw::gfx::Context* gfx_context = nullptr;
    nw::gfx::Handle<nw::gfx::Texture> static_pbr_ibl_diffuse_texture;
    nw::gfx::BindlessTextureIndex static_pbr_ibl_diffuse_texture_index = nw::gfx::kInvalidBindlessTextureIndex;
    nw::gfx::Handle<nw::gfx::Texture> static_pbr_ibl_specular_texture;
    nw::gfx::BindlessTextureIndex static_pbr_ibl_specular_texture_index = nw::gfx::kInvalidBindlessTextureIndex;
    nw::gfx::Handle<nw::gfx::Texture> static_pbr_brdf_lut_texture;
    nw::gfx::BindlessTextureIndex static_pbr_brdf_lut_texture_index = nw::gfx::kInvalidBindlessTextureIndex;
    std::string static_pbr_environment_path = kDefaultStaticPbrEnvironmentPath;
    std::string static_pbr_ibl_loaded_environment_path;
    StaticPbrEnvironmentPolicy static_pbr_environment_policy = StaticPbrEnvironmentPolicy::scene_authored;
    bool static_pbr_ibl_enabled = false;
    bool static_pbr_ibl_requested = true;

    // Rendering
    std::unique_ptr<nw::render::viewer::PreviewRenderResources> preview_resources;
    std::unique_ptr<nw::render::viewer::SceneDebugRenderer> debug_renderer;
    std::unique_ptr<nw::render::ShaderProvider> shader_provider;
    std::unique_ptr<nw::render::viewer::Camera> camera;
    nw::render::viewer::ForwardPlusRenderPolicy forward_plus_policy;
    nw::render::viewer::ForwardPlusFrame forward_plus_frame;

    // Model
    std::unique_ptr<nw::render::viewer::PreviewScene> current_scene;
    nw::render::viewer::PreviewPreparedModelDraws prepared_model_draws;
    nw::render::PreparedModelSurfaceDrawList prepared_model_surfaces;
    std::vector<nw::render::ModelInstanceAnimationSample> render_model_animation_samples;
    std::vector<std::vector<std::string>> gltf_animation_names;
    LoadedSceneKind loaded_scene_kind = LoadedSceneKind::none;
    std::string loaded_scene_source;
    std::optional<VfxSequence> loaded_vfx_sequence;

    // Window
    int window_width = 1280;
    int window_height = 720;
    bool running = true;
    bool enable_validation = false;
    bool show_debug_overlay = false;
    float debug_grid_spacing = 1.0f;
    float debug_grid_major_interval = 10.0f;
    float debug_grid_minor_width = 0.03f;
    float debug_grid_major_width = 0.08f;
    float debug_grid_opacity = 0.65f;
    float debug_grid_z_offset = 0.02f;
    bool renderer_reload_requested = false;
    bool scene_playing = true;
    float scene_time_seconds = 0.0f;
    nw::render::viewer::AreaWeatherFrame area_weather_frame;

    // Turntable
    bool turntable_mode = false;
    int turntable_frames = 36;
    bool turntable_capture = false;
    int capture_index = 0;
    std::string output_dir = ".";
    std::string screenshot_path;
    bool screenshot_requested = false;
    bool screenshot_captured = false;
    int screenshot_delay_frames = 0;
    std::string animation_override;
    bool area_navigation = false;
    bool area_day_night_autoplay = true;
    float area_day_night_elapsed = 0.0f;
    std::optional<nw::WeatherState> weather_override;
    bool show_authored_area_fog = false;
    uint32_t shadow_debug_mode = 0;
    float static_pbr_ibl_strength = 1.0f;
    float static_pbr_exposure = 1.0f;
    bool render_model_animation_report_logged = false;
    nw::render::viewer::PreviewSceneLoadOptions preview_scene_load_options{};
    bool gltf_animation_autoplay = true;
    uint32_t gltf_animation_clip = 0;
    float gltf_animation_time = 0.0f;
    std::string vfx_sequence_label;
    std::vector<VfxSequencePlaybackStep> vfx_sequence_steps;
    int vfx_sequence_time_ms = 0;
    int vfx_sequence_loop_ms = 0;
    uint32_t vfx_sequence_loop_seed = 0x12345678u;
    size_t vfx_sequence_static_models = 0;
    size_t vfx_sequence_caster_model_index = kInvalidVfxSequenceModelIndex;
    size_t vfx_sequence_target_model_index = kInvalidVfxSequenceModelIndex;
    int vfx_sequence_active_step = -1;
    bool vfx_sequence_autoplay = true;

    // Input
    DragMode drag_mode = DragMode::none;
    float last_mouse_x = 0.0f;
    float last_mouse_y = 0.0f;
};

inline bool static_pbr_ibl_active(const AppState& state) noexcept
{
    return state.static_pbr_environment_policy == StaticPbrEnvironmentPolicy::reference_ibl
        && state.static_pbr_ibl_enabled;
}

inline bool is_target_side_sequence_step(const VfxSequenceStep& step, bool source_target_layout)
{
    return source_target_layout && step.target_side;
}

inline std::string_view vfx_target_point_kind_label(VfxTargetPointKind kind)
{
    switch (kind) {
    case VfxTargetPointKind::none:
        return "none";
    case VfxTargetPointKind::point:
        return "point";
    case VfxTargetPointKind::root:
        return "root";
    case VfxTargetPointKind::center:
        return "center";
    case VfxTargetPointKind::anchor:
        return "anchor";
    }
    return "unknown";
}

inline glm::mat4 sequence_placement(const glm::vec3& position, const glm::quat& rotation)
{
    return glm::translate(glm::mat4{1.0f}, position) * glm::toMat4(rotation);
}

struct VfxSequenceAnimationSelection {
    size_t model_index = kInvalidVfxSequenceModelIndex;
    std::array<std::string_view, 7> preferred_names{};
    size_t preferred_name_count = 0;
};

struct VfxSequenceAnimationSelectionStats {
    size_t input_count = 0;
    size_t selected_count = 0;
    size_t invalid_model_count = 0;
    size_t static_model_count = 0;
    size_t backend_failed_count = 0;
    size_t sample_failed_count = 0;
};

inline VfxSequenceAnimationSelectionStats vfx_sequence_select_model_animations(
    nw::render::viewer::PreviewScene& scene,
    std::span<const VfxSequenceAnimationSelection> selections)
{
    VfxSequenceAnimationSelectionStats stats{.input_count = selections.size()};
    for (const auto& selection : selections) {
        if (selection.model_index >= scene.static_models.size()) {
            ++stats.invalid_model_count;
            continue;
        }
        const auto& model = scene.static_models[selection.model_index];
        auto* instance = scene.static_model_instance(selection.model_index);
        if (!model || !instance) {
            ++stats.invalid_model_count;
            continue;
        }
        if (model->animations.empty()) {
            instance->animation = {};
            nw::render::publish_render_model_static_node_world_transforms(*instance, *model);
            ++stats.static_model_count;
            continue;
        }

        uint32_t clip_index = 0;
        const size_t candidate_count = std::min(selection.preferred_name_count, selection.preferred_names.size());
        for (size_t candidate = 0; candidate < candidate_count; ++candidate) {
            if (selection.preferred_names[candidate].empty()) {
                continue;
            }
            const auto found = std::find_if(model->animations.begin(), model->animations.end(),
                [&](const auto& clip) { return clip.name == selection.preferred_names[candidate]; });
            if (found != model->animations.end()) {
                clip_index = static_cast<uint32_t>(std::distance(model->animations.begin(), found));
                break;
            }
        }

        instance->animation.clip = clip_index;
        instance->animation.time = 0.0f;
        instance->animation.looping = true;
        instance->animation.enabled = !model->skeletons.empty();
        if (!instance->animation.enabled) {
            nw::render::publish_render_model_static_node_world_transforms(*instance, *model);
            ++stats.selected_count;
            continue;
        }
        if (!instance->animation.backend) {
            instance->animation.backend = nw::render::make_render_model_animation_backend(*model);
        }
        if (!instance->animation.backend) {
            instance->animation.enabled = false;
            nw::render::publish_render_model_static_node_world_transforms(*instance, *model);
            ++stats.backend_failed_count;
            continue;
        }
        if (!nw::render::sample_model_instance_animation(*instance, *model)) {
            ++stats.sample_failed_count;
        }
        ++stats.selected_count;
    }
    return stats;
}

inline bool vfx_sequence_select_model_animation(
    nw::render::viewer::PreviewScene& scene,
    size_t model_index,
    std::span<const std::string_view> preferred_names)
{
    VfxSequenceAnimationSelection selection{.model_index = model_index};
    selection.preferred_name_count = std::min(preferred_names.size(), selection.preferred_names.size());
    std::copy_n(preferred_names.begin(), selection.preferred_name_count, selection.preferred_names.begin());
    const auto stats = vfx_sequence_select_model_animations(
        scene, std::span<const VfxSequenceAnimationSelection>{&selection, 1});
    return stats.selected_count == 1;
}

inline glm::vec3 vfx_sequence_anchor_world_position(
    const nw::render::viewer::PreviewScene& scene,
    size_t model_index,
    uint32_t anchor_socket_index = nw::render::kInvalidModelNodeIndex)
{
    if (model_index >= scene.static_models.size()) {
        return glm::vec3{0.0f};
    }
    const auto& model = scene.static_models[model_index];
    const auto* instance = scene.static_model_instance(model_index);
    if (!model || !instance) {
        return glm::vec3{0.0f};
    }
    if (const auto* socket = model->socket(anchor_socket_index)) {
        glm::mat4 socket_world{1.0f};
        if (socket->source_node_index <= static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
            && nw::render::model_instance_node_world_transform(
                *instance, static_cast<int32_t>(socket->source_node_index), socket_world)) {
            return glm::vec3{socket_world[3]};
        }
    }
    return glm::vec3{instance->root_transform[3]};
}

inline glm::vec3 vfx_sequence_sample_anchor_world_position(
    nw::render::viewer::PreviewScene& scene,
    size_t model_index,
    std::string_view animation,
    uint32_t anchor_socket_index = nw::render::kInvalidModelNodeIndex)
{
    const std::array preferred_names{animation};
    if (!animation.empty()) {
        vfx_sequence_select_model_animation(scene, model_index, preferred_names);
    }
    return vfx_sequence_anchor_world_position(scene, model_index, anchor_socket_index);
}

struct VfxSequenceParticleOwnerKey {
    nw::render::ModelInstanceHandle handle;
    uint32_t model_index = std::numeric_limits<uint32_t>::max();

    [[nodiscard]] bool valid() const noexcept
    {
        return handle.valid() && model_index != std::numeric_limits<uint32_t>::max();
    }
};

inline VfxSequenceParticleOwnerKey vfx_sequence_particle_owner_key(
    const nw::render::viewer::PreviewScene& scene,
    size_t model_index) noexcept
{
    if (model_index >= scene.static_models.size()
        || model_index >= scene.static_model_instance_handles.size()
        || model_index >= std::numeric_limits<uint32_t>::max()) {
        return {};
    }
    return VfxSequenceParticleOwnerKey{
        .handle = scene.static_model_instance_handles[model_index],
        .model_index = static_cast<uint32_t>(model_index),
    };
}

inline bool vfx_sequence_particles_owned_by_model(
    const nw::render::viewer::SceneParticleSystem& particles,
    VfxSequenceParticleOwnerKey owner_key) noexcept
{
    return owner_key.valid()
        && particles.owner_instance_handle == owner_key.handle
        && particles.owner_model_index == owner_key.model_index;
}

inline const nw::render::ModelInstance* vfx_sequence_particle_common_instance(
    const nw::render::viewer::PreviewScene& scene,
    const nw::render::viewer::SceneParticleSystem& particles) noexcept
{
    const auto* instance = scene.model_instances.get(particles.owner_instance_handle);
    if (!instance || instance->render_model_index != particles.owner_model_index) {
        return nullptr;
    }
    return instance;
}

inline bool vfx_sequence_common_attachment_local_transform(
    const nw::render::ModelInstance& instance,
    nw::render::ModelAttachmentPointIndex attachment_point,
    glm::mat4& out_transform) noexcept
{
    if (attachment_point == nw::render::kInvalidModelAttachmentPointIndex
        || attachment_point >= instance.attachment_node_world_transforms.size()
        || attachment_point >= instance.attachment_node_transform_valid.size()
        || instance.attachment_node_transform_valid[attachment_point] == 0u) {
        return false;
    }

    out_transform = glm::inverse(instance.root_transform) * instance.attachment_node_world_transforms[attachment_point];
    return true;
}

inline std::optional<glm::vec3> vfx_sequence_authored_axis(
    const nw::render::viewer::PreviewScene& scene,
    size_t model_index)
{
    glm::vec3 fallback_axis{0.0f};
    bool have_fallback_axis = false;
    const VfxSequenceParticleOwnerKey owner_key = vfx_sequence_particle_owner_key(scene, model_index);

    for (const auto& particles : scene.particles) {
        if (!vfx_sequence_particles_owned_by_model(particles, owner_key)) {
            continue;
        }

        const size_t count = particles.definition->compiled.effect.emitters.size();
        const auto* common_instance = vfx_sequence_particle_common_instance(scene, particles);
        for (size_t i = 0; i < count; ++i) {
            const auto& emitter = particles.definition->compiled.effect.emitters[i];
            const auto& attachment = emitter.attachment;
            if (emitter.targeting.mode == nw::render::ParticleTargetingMode::none) {
                glm::vec3 axis{0.0f};
                glm::mat4 local_transform{1.0f};
                if (common_instance
                    && vfx_sequence_common_attachment_local_transform(
                        *common_instance, attachment.emitter_attachment_point, local_transform)) {
                    axis = glm::vec3(local_transform * glm::vec4{0.0f, 0.0f, 1.0f, 0.0f});
                } else if (attachment.has_default_transform) {
                    axis = glm::vec3(attachment.default_transform * glm::vec4{0.0f, 0.0f, 1.0f, 0.0f});
                } else if (attachment.has_default_orientation) {
                    axis = attachment.default_orientation * glm::vec3{0.0f, 0.0f, 1.0f};
                }

                if (glm::dot(axis, axis) > 1.0e-6f) {
                    fallback_axis += glm::normalize(axis);
                    have_fallback_axis = true;
                }
                continue;
            }

            std::optional<glm::vec3> source;
            std::optional<glm::vec3> target;
            glm::mat4 local_transform{1.0f};
            if (common_instance
                && vfx_sequence_common_attachment_local_transform(
                    *common_instance, attachment.emitter_attachment_point, local_transform)) {
                source = glm::vec3(local_transform[3]);
            } else if (attachment.has_default_position) {
                source = attachment.default_position;
            }

            if (common_instance
                && vfx_sequence_common_attachment_local_transform(
                    *common_instance, attachment.target_attachment_point, local_transform)) {
                target = glm::vec3(local_transform[3]);
            } else if (attachment.has_default_target_offset) {
                target = attachment.default_target_offset;
            }

            if (!source || !target) {
                continue;
            }

            const glm::vec3 axis = *target - *source;
            if (glm::dot(axis, axis) > 1.0e-6f) {
                return glm::normalize(axis);
            }
        }
    }

    if (have_fallback_axis && glm::dot(fallback_axis, fallback_axis) > 1.0e-6f) {
        return glm::normalize(fallback_axis);
    }

    return std::nullopt;
}

inline float vfx_sequence_step_progress(const AppState::VfxSequencePlaybackStep& step, int time_ms)
{
    const int duration_ms = std::max(step.end_ms - step.start_ms, 1);
    return std::clamp(
        static_cast<float>(time_ms - step.start_ms) / static_cast<float>(duration_ms),
        0.0f, 1.0f);
}

inline glm::vec3 vfx_sequence_perpendicular(const glm::vec3& direction)
{
    glm::vec3 axis = glm::cross(direction, glm::vec3{0.0f, 0.0f, 1.0f});
    if (glm::dot(axis, axis) <= 1.0e-6f) {
        axis = glm::cross(direction, glm::vec3{1.0f, 0.0f, 0.0f});
    }
    const float length_sq = glm::dot(axis, axis);
    if (length_sq <= 1.0e-6f) {
        return glm::vec3{0.0f, 1.0f, 0.0f};
    }
    return axis / std::sqrt(length_sq);
}

inline float vfx_sequence_fract(float value)
{
    return value - std::floor(value);
}

inline float vfx_sequence_hash(float value)
{
    return vfx_sequence_fract(std::sin(value) * 43758.5453f);
}

inline glm::vec3 vfx_sequence_quadratic_bezier(
    const glm::vec3& start, const glm::vec3& control, const glm::vec3& end, float t)
{
    const float inv_t = 1.0f - t;
    return inv_t * inv_t * start + 2.0f * inv_t * t * control + t * t * end;
}

inline glm::vec3 vfx_sequence_projectile_position(
    const AppState::VfxSequencePlaybackStep& step, float t, uint32_t loop_seed)
{
    const glm::vec3 delta = step.end_pos - step.start_pos;
    const float distance = glm::length(delta);
    if (distance <= 1.0e-5f) {
        return step.start_pos;
    }

    const glm::vec3 direction = delta / distance;
    switch (step.projectile_path) {
    case VfxProjectilePathKind::burst_up:
    case VfxProjectilePathKind::linked_burst_up: {
        const glm::vec3 side = vfx_sequence_perpendicular(direction);
        const glm::vec3 bitangent = glm::normalize(glm::cross(direction, side));
        const float seed = static_cast<float>(step.model_index) * 12.9898f
            + static_cast<float>(step.start_ms) * 0.0137f
            + static_cast<float>(loop_seed) * 0.0000137f;
        const float angle = glm::two_pi<float>() * vfx_sequence_hash(seed);
        const float cone_mix = 0.32f + 0.48f * vfx_sequence_hash(seed + 3.17f);
        const glm::vec3 radial = side * std::cos(angle) + bitangent * std::sin(angle);
        const glm::vec3 burst_direction = glm::normalize(direction * (1.0f - cone_mix) + radial * cone_mix);
        const float burst_distance = std::clamp(distance * (0.18f + 0.12f * vfx_sequence_hash(seed + 7.31f)),
            0.35f, 2.2f);
        const glm::vec3 control = step.start_pos + burst_direction * burst_distance;
        return vfx_sequence_quadratic_bezier(step.start_pos, control, step.end_pos, t);
    }
    default:
        return step.start_pos + delta * t;
    }
}

inline glm::vec3 vfx_sequence_projectile_forward(
    const AppState::VfxSequencePlaybackStep& step, float t, uint32_t loop_seed)
{
    constexpr float epsilon = 0.01f;
    const glm::vec3 position = vfx_sequence_projectile_position(step, t, loop_seed);
    if (step.projectile_orientation == VfxProjectileOrientationKind::target) {
        const glm::vec3 target_delta = step.end_pos - position;
        if (glm::dot(target_delta, target_delta) > 1.0e-6f) {
            return glm::normalize(target_delta);
        }
    }

    const float next_t = std::min(t + epsilon, 1.0f);
    const glm::vec3 next_position = vfx_sequence_projectile_position(step, next_t, loop_seed);
    glm::vec3 forward = next_position - position;
    if (glm::dot(forward, forward) <= 1.0e-6f) {
        forward = step.end_pos - step.start_pos;
    }
    if (glm::dot(forward, forward) <= 1.0e-6f) {
        return glm::vec3{0.0f, 0.0f, 1.0f};
    }
    return glm::normalize(forward);
}

inline glm::quat vfx_sequence_projectile_rotation(
    const AppState::VfxSequencePlaybackStep& step, float t, uint32_t loop_seed)
{
    if (!step.has_authored_axis || step.projectile_orientation == VfxProjectileOrientationKind::none) {
        return step.rotation;
    }

    const glm::vec3 desired = vfx_sequence_projectile_forward(step, t, loop_seed);
    if (glm::dot(desired, desired) <= 1.0e-6f) {
        return step.rotation;
    }
    return glm::normalize(glm::rotation(step.authored_axis, desired));
}

inline glm::vec3 vfx_sequence_projectile_root_position(const nw::render::RenderModel& model,
    const AppState::VfxSequencePlaybackStep& step, float t, uint32_t loop_seed)
{
    const glm::vec3 source_position = vfx_sequence_projectile_position(step, t, loop_seed);
    const glm::quat rotation = vfx_sequence_projectile_rotation(step, t, loop_seed);
    glm::vec3 local_offset{0.0f};

    if (step.has_source_anchor) {
        if (const auto* anchor = model.socket(step.source_anchor_socket_index)) {
            local_offset = glm::vec3{anchor->bind_transform[3]};
        }
    } else if (!model.nodes.empty()) {
        local_offset = glm::vec3{model.nodes.front().world_transform[3]};
    }

    return source_position - (rotation * (local_offset * step.scale));
}

inline VfxProjectileTransportKind vfx_sequence_classify_projectile_transport(
    const nw::render::viewer::PreviewScene& scene, size_t model_index)
{
    const VfxSequenceParticleOwnerKey owner_key = vfx_sequence_particle_owner_key(scene, model_index);
    for (const auto& scene_particles : scene.particles) {
        if (!vfx_sequence_particles_owned_by_model(scene_particles, owner_key)) {
            continue;
        }
        for (const auto& emitter : scene_particles.definition->compiled.effect.emitters) {
            if (emitter.targeting.mode != nw::render::ParticleTargetingMode::none) {
                return VfxProjectileTransportKind::source_rooted_target_point;
            }
        }
    }
    return VfxProjectileTransportKind::moving_root;
}

inline glm::vec3 vfx_sequence_resolve_target_point(
    const nw::render::viewer::PreviewScene& scene,
    size_t target_model_index,
    const glm::vec3& fallback,
    VfxTargetPointKind kind, uint32_t anchor_socket_index = nw::render::kInvalidModelNodeIndex)
{
    const auto* target = scene.static_model_instance(target_model_index);
    if (!target || kind == VfxTargetPointKind::none || kind == VfxTargetPointKind::point) {
        return fallback;
    }

    switch (kind) {
    case VfxTargetPointKind::root:
        return glm::vec3{target->root_transform[3]};
    case VfxTargetPointKind::center: {
        const auto bounds = target->current_bounds;
        return 0.5f * (bounds.min + bounds.max);
    }
    case VfxTargetPointKind::anchor:
        if (target_model_index < scene.static_models.size()
            && scene.static_models[target_model_index]
            && scene.static_models[target_model_index]->socket(anchor_socket_index)) {
            return vfx_sequence_anchor_world_position(scene, target_model_index, anchor_socket_index);
        }
        {
            const auto bounds = target->current_bounds;
            return 0.5f * (bounds.min + bounds.max);
        }
    case VfxTargetPointKind::none:
    case VfxTargetPointKind::point:
        return fallback;
    }

    return fallback;
}

inline void vfx_sequence_set_particle_target_point(
    nw::render::viewer::PreviewScene& scene, size_t model_index, const glm::vec3& target_point)
{
    if (model_index >= scene.static_model_instance_handles.size()) {
        return;
    }
    const uint32_t owner_model_index = model_index >= std::numeric_limits<uint32_t>::max()
        ? std::numeric_limits<uint32_t>::max()
        : static_cast<uint32_t>(model_index);
    scene.set_particle_target_point(scene.static_model_instance_handles[model_index], owner_model_index, target_point);
}

inline bool vfx_sequence_apply_playback_step(nw::render::viewer::PreviewScene& scene,
    const AppState::VfxSequencePlaybackStep& step, uint32_t loop_seed, int time_ms)
{
    if (step.model_index >= scene.static_models.size()) {
        return false;
    }
    const auto& model = scene.static_models[step.model_index];
    auto* instance = scene.static_model_instance(step.model_index);
    if (!model || !instance) {
        return false;
    }

    glm::vec3 position = step.start_pos;
    glm::quat rotation = step.rotation;
    if (step.projectile_transport == VfxProjectileTransportKind::moving_root) {
        const float t = vfx_sequence_step_progress(step, time_ms);
        rotation = vfx_sequence_projectile_rotation(step, t, loop_seed);
        position = vfx_sequence_projectile_root_position(*model, step, t, loop_seed);
    }
    instance->root_transform = sequence_placement(position, rotation)
        * glm::scale(glm::mat4{1.0f}, glm::vec3{step.scale});
    if (step.uses_target_point) {
        vfx_sequence_set_particle_target_point(scene, step.model_index, step.end_pos);
    }
    return true;
}

inline void vfx_sequence_clear_state(AppState& state)
{
    state.vfx_sequence_label.clear();
    state.vfx_sequence_steps.clear();
    state.vfx_sequence_time_ms = 0;
    state.vfx_sequence_loop_ms = 0;
    state.vfx_sequence_static_models = 0;
    state.vfx_sequence_caster_model_index = kInvalidVfxSequenceModelIndex;
    state.vfx_sequence_target_model_index = kInvalidVfxSequenceModelIndex;
    state.vfx_sequence_active_step = -1;
}

struct VfxSequenceSceneLayout {
    bool use_source_target_layout = false;
    float distance = kVfxSequenceDefaultDistance;
    glm::vec3 source_pos{0.0f};
    glm::vec3 target_root_pos{0.0f};
    size_t caster_model_index = kInvalidVfxSequenceModelIndex;
    size_t target_model_index = kInvalidVfxSequenceModelIndex;
};

inline std::optional<VfxSequenceSceneLayout> vfx_sequence_prepare_scene(
    AppState& state, nw::render::viewer::PreviewScene& scene, const VfxSequence& sequence, std::string_view animation_override = {})
{
    VfxSequenceSceneLayout layout;
    layout.use_source_target_layout = sequence.source_target_layout;
    layout.distance = sequence.source_target_layout && sequence.source_target_distance > 0.0f
        ? sequence.source_target_distance
        : kVfxSequenceDefaultDistance;
    layout.source_pos = {-0.5f * layout.distance, 0.0f, 0.0f};
    layout.target_root_pos = {0.5f * layout.distance, 0.0f, 0.0f};

    const glm::quat caster_rotation = glm::angleAxis(-glm::half_pi<float>(), glm::vec3{0.0f, 0.0f, 1.0f});
    const glm::quat target_rotation = glm::angleAxis(glm::half_pi<float>(), glm::vec3{0.0f, 0.0f, 1.0f});

    const size_t actor_model_count = sequence.use_spell_actors ? 2u : 0u;
    const size_t expected_model_count = actor_model_count + sequence.steps.size();
    if (scene.static_models.size() != expected_model_count
        || scene.static_model_instance_handles.size() != expected_model_count
        || expected_model_count >= nw::render::kInvalidModelInstanceIndex) {
        return std::nullopt;
    }
    const auto finite_vec3 = [](glm::vec3 value) {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    };
    for (const auto& step : sequence.steps) {
        if (!finite_vec3(step.start_offset)
            || !finite_vec3(step.end_offset)
            || !std::isfinite(step.scale)
            || step.scale <= 0.0f) {
            return std::nullopt;
        }
    }

    state.vfx_sequence_steps.clear();
    state.vfx_sequence_caster_model_index = kInvalidVfxSequenceModelIndex;
    state.vfx_sequence_target_model_index = kInvalidVfxSequenceModelIndex;
    if (sequence.use_spell_actors) {
        auto* caster = scene.static_model_instance(0u);
        auto* target = scene.static_model_instance(1u);
        if (!caster || !target) {
            return std::nullopt;
        }
        layout.caster_model_index = 0u;
        layout.target_model_index = 1u;
        state.vfx_sequence_caster_model_index = layout.caster_model_index;
        state.vfx_sequence_target_model_index = layout.target_model_index;
        caster->root_transform = sequence_placement(layout.source_pos, caster_rotation);
        caster->visible = true;
        target->root_transform = sequence_placement(layout.target_root_pos, target_rotation);
        target->visible = true;

        constexpr std::array<std::string_view, 5> target_animations{
            "cpause1", "pause1", "default", "on", "impact"};
        vfx_sequence_select_model_animation(scene, layout.target_model_index, target_animations);
    }
    state.vfx_sequence_static_models = actor_model_count;

    std::vector<VfxSequenceAnimationSelection> animation_selections;
    animation_selections.reserve(sequence.steps.size());
    int start_ms = 0;
    int max_end_ms = 0;
    for (size_t i = 0; i < sequence.steps.size(); ++i) {
        const size_t model_index = i + actor_model_count;
        auto* instance = scene.static_model_instance(model_index);
        if (!scene.static_models[model_index] || !instance) {
            return std::nullopt;
        }
        instance->visible = false;
        animation_selections.push_back({
            .model_index = model_index,
            .preferred_names = {
                animation_override,
                sequence.steps[i].animation,
                "default",
                "on",
                "cast01",
                "impact",
                "pause1",
            },
            .preferred_name_count = 7u,
        });
    }
    vfx_sequence_select_model_animations(scene, animation_selections);

    scene.rebuild_particles();
    nw::render::viewer::sync_model_instance_runtime_state(scene);

    std::vector<nw::render::viewer::RenderModelAttachmentSetup> attachment_setups;
    attachment_setups.reserve(sequence.steps.size());
    for (size_t i = 0; i < sequence.steps.size(); ++i) {
        const size_t model_index = i + actor_model_count;
        const auto& model = *scene.static_models[model_index];
        auto* instance = scene.static_model_instance(model_index);
        if (!instance) {
            return std::nullopt;
        }
        const bool is_projectile = sequence.steps[i].kind == VfxSequenceStepKind::projectile;
        const bool target_side = is_target_side_sequence_step(sequence.steps[i], layout.use_source_target_layout);
        const bool anchor_relative = layout.caster_model_index != kInvalidVfxSequenceModelIndex
            && !sequence.steps[i].anchor.empty() && !target_side;
        const bool target_anchor_relative = layout.target_model_index != kInvalidVfxSequenceModelIndex
            && !sequence.steps[i].anchor.empty() && target_side;
        const uint32_t caster_anchor_socket_index = anchor_relative || is_projectile
            ? (layout.caster_model_index < scene.static_models.size()
                          && scene.static_models[layout.caster_model_index]
                      ? scene.static_models[layout.caster_model_index]->socket_index(sequence.steps[i].anchor)
                      : nw::render::kInvalidModelNodeIndex)
            : nw::render::kInvalidModelNodeIndex;
        const uint32_t target_anchor_socket_index = layout.target_model_index < scene.static_models.size()
                && scene.static_models[layout.target_model_index]
                && !sequence.steps[i].target_anchor.empty()
            ? scene.static_models[layout.target_model_index]->socket_index(sequence.steps[i].target_anchor)
            : nw::render::kInvalidModelNodeIndex;
        const glm::vec3 resolved_target_pos = vfx_sequence_resolve_target_point(
            scene, layout.target_model_index, layout.target_root_pos,
            sequence.steps[i].target_point_kind, target_anchor_socket_index);
        const glm::vec3 start_pos = (is_projectile
                                            ? (layout.caster_model_index != kInvalidVfxSequenceModelIndex
                                                          && !sequence.steps[i].anchor.empty()
                                                      ? vfx_sequence_sample_anchor_world_position(
                                                            scene, layout.caster_model_index,
                                                            sequence.steps[i].caster_animation, caster_anchor_socket_index)
                                                      : layout.source_pos)
                                            : (target_side ? resolved_target_pos
                                                           : (anchor_relative ? glm::vec3{0.0f}
                                                                              : (layout.use_source_target_layout ? layout.source_pos : glm::vec3{0.0f}))))
            + sequence.steps[i].start_offset;
        const auto projectile_transport = is_projectile
            ? vfx_sequence_classify_projectile_transport(scene, model_index)
            : VfxProjectileTransportKind::none;
        const glm::vec3 end_pos = ((is_projectile || sequence.steps[i].uses_target_point) ? resolved_target_pos : start_pos)
            + sequence.steps[i].end_offset;

        glm::quat step_rotation{1.0f, 0.0f, 0.0f, 0.0f};
        if (anchor_relative && layout.use_source_target_layout) {
            const glm::vec3 world_forward = glm::normalize(resolved_target_pos - layout.source_pos);
            glm::vec3 desired_local = caster_rotation.w == 1.0f && caster_rotation.x == 0.0f
                    && caster_rotation.y == 0.0f && caster_rotation.z == 0.0f
                ? world_forward
                : glm::inverse(caster_rotation) * world_forward;
            if (glm::dot(desired_local, desired_local) > 1.0e-6f) {
                desired_local = glm::normalize(desired_local);
                if (auto authored_axis = vfx_sequence_authored_axis(scene, model_index)) {
                    step_rotation = glm::normalize(glm::rotation(*authored_axis, desired_local));
                }
            }
        }

        const int step_start_ms = sequence.steps[i].start_offset_ms >= 0
            ? sequence.steps[i].start_offset_ms
            : start_ms;
        const int step_end_ms = step_start_ms + std::max(sequence.steps[i].duration_ms, 1);
        const uint32_t source_anchor_socket_index = sequence.steps[i].source_anchor.empty()
            ? nw::render::kInvalidModelNodeIndex
            : model.socket_index(sequence.steps[i].source_anchor);
        glm::vec3 authored_axis{0.0f, 0.0f, 1.0f};
        bool has_authored_axis = false;
        if (is_projectile) {
            if (!sequence.steps[i].source_anchor.empty()) {
                if (const auto* source_anchor = model.socket(source_anchor_socket_index)) {
                    const glm::vec3 root_to_source = glm::vec3{source_anchor->bind_transform[3]};
                    if (glm::dot(root_to_source, root_to_source) > 1.0e-6f) {
                        authored_axis = glm::normalize(root_to_source);
                        has_authored_axis = true;
                    }
                }
            }
            if (!has_authored_axis) {
                if (auto axis = vfx_sequence_authored_axis(scene, model_index)) {
                    authored_axis = glm::normalize(*axis);
                    has_authored_axis = true;
                }
            }
        }

        const glm::vec3 placement_pos = projectile_transport == VfxProjectileTransportKind::source_rooted_target_point
            ? start_pos
            : (is_projectile
                      ? vfx_sequence_projectile_root_position(model, {
                                                                         .model_index = model_index,
                                                                         .start_ms = step_start_ms,
                                                                         .end_ms = step_end_ms,
                                                                         .start_pos = start_pos,
                                                                         .end_pos = end_pos,
                                                                         .target_side = target_side,
                                                                         .kind = sequence.steps[i].kind,
                                                                         .uses_target_point = sequence.steps[i].uses_target_point,
                                                                         .projectile_transport = VfxProjectileTransportKind::moving_root,
                                                                         .target_point_kind = sequence.steps[i].target_point_kind,
                                                                         .projectile_path = sequence.steps[i].projectile_path,
                                                                         .projectile_orientation = sequence.steps[i].projectile_orientation,
                                                                         .rotation = step_rotation,
                                                                         .authored_axis = authored_axis,
                                                                         .has_authored_axis = has_authored_axis,
                                                                         .caster_animation = sequence.steps[i].caster_animation,
                                                                         .animation = sequence.steps[i].animation,
                                                                         .has_source_anchor = !sequence.steps[i].source_anchor.empty(),
                                                                         .source_anchor_socket_index = source_anchor_socket_index,
                                                                         .scale = sequence.steps[i].scale,
                                                                     },
                            0.0f, state.vfx_sequence_loop_seed)
                      : start_pos);
        instance->root_transform = sequence_placement(placement_pos, step_rotation)
            * glm::scale(glm::mat4{1.0f}, glm::vec3{sequence.steps[i].scale});
        if (!is_projectile && anchor_relative) {
            attachment_setups.push_back({
                .child_model_index = static_cast<uint32_t>(model_index),
                .owner_model_index = static_cast<uint32_t>(state.vfx_sequence_caster_model_index),
                .owner_socket = sequence.steps[i].anchor,
                .child_source_socket = sequence.steps[i].source_anchor,
                .child_local_transform = sequence_placement(placement_pos, step_rotation),
                .child_local_scale = sequence.steps[i].scale,
                .orientation = sequence.steps[i].anchor_position_only
                    ? nw::render::ModelAttachmentOrientationPolicy::owner_root
                    : nw::render::ModelAttachmentOrientationPolicy::owner_space_placement,
                .source_offset = nw::render::ModelAttachmentSourceOffsetPolicy::socket_bind_or_root_translation,
            });
        } else if (!is_projectile && target_anchor_relative) {
            attachment_setups.push_back({
                .child_model_index = static_cast<uint32_t>(model_index),
                .owner_model_index = static_cast<uint32_t>(state.vfx_sequence_target_model_index),
                .owner_socket = sequence.steps[i].anchor,
                .child_source_socket = sequence.steps[i].source_anchor,
                .child_local_transform = sequence_placement(placement_pos, step_rotation),
                .child_local_scale = sequence.steps[i].scale,
                .orientation = sequence.steps[i].anchor_position_only
                    ? nw::render::ModelAttachmentOrientationPolicy::owner_root
                    : nw::render::ModelAttachmentOrientationPolicy::owner_space_placement,
                .source_offset = nw::render::ModelAttachmentSourceOffsetPolicy::socket_bind_or_root_translation,
            });
        }
        state.vfx_sequence_steps.push_back({
            .model_index = model_index,
            .start_ms = step_start_ms,
            .end_ms = step_end_ms,
            .start_pos = start_pos,
            .end_pos = end_pos,
            .target_side = target_side,
            .kind = sequence.steps[i].kind,
            .uses_target_point = sequence.steps[i].uses_target_point
                || projectile_transport == VfxProjectileTransportKind::source_rooted_target_point,
            .projectile_transport = projectile_transport,
            .target_point_kind = sequence.steps[i].target_point_kind,
            .projectile_path = sequence.steps[i].projectile_path,
            .projectile_orientation = sequence.steps[i].projectile_orientation,
            .rotation = step_rotation,
            .authored_axis = authored_axis,
            .has_authored_axis = has_authored_axis,
            .caster_animation = sequence.steps[i].caster_animation,
            .animation = sequence.steps[i].animation,
            .has_source_anchor = !sequence.steps[i].source_anchor.empty(),
            .source_anchor_socket_index = source_anchor_socket_index,
            .scale = sequence.steps[i].scale,
        });
        if (sequence.steps[i].uses_target_point) {
            vfx_sequence_set_particle_target_point(scene, model_index, end_pos);
        }
        start_ms = std::max(start_ms, step_end_ms);
        max_end_ms = std::max(max_end_ms, step_end_ms);
    }

    const auto attachment_stats = scene.attach_render_models(attachment_setups);
    if (attachment_stats.attached_count != attachment_setups.size()) {
        return std::nullopt;
    }

    if (layout.caster_model_index != kInvalidVfxSequenceModelIndex
        && !state.vfx_sequence_steps.empty()
        && !state.vfx_sequence_steps.front().caster_animation.empty()) {
        const std::array preferred_names{std::string_view{state.vfx_sequence_steps.front().caster_animation}};
        vfx_sequence_select_model_animation(scene, layout.caster_model_index, preferred_names);
    }

    state.vfx_sequence_label = sequence.label;
    state.vfx_sequence_loop_ms = std::max(max_end_ms, 1);
    state.vfx_sequence_loop_seed = 0x12345678u;
    nw::render::viewer::sample_render_model_animations(state.render_model_animation_samples, scene);
    nw::render::viewer::sync_model_instance_runtime_state(scene);
    return layout;
}

inline void vfx_sequence_reset_runtime(AppState& state)
{
    state.vfx_sequence_time_ms = 0;
    if (!state.current_scene) {
        return;
    }

    for (size_t model_index = 0; model_index < state.current_scene->static_models.size(); ++model_index) {
        auto* instance = state.current_scene->static_model_instance(model_index);
        if (!instance) {
            continue;
        }
        instance->animation.time = 0.0f;
        instance->visible = false;
    }
    for (size_t i = 0; i < state.vfx_sequence_static_models && i < state.current_scene->static_models.size(); ++i) {
        if (auto* instance = state.current_scene->static_model_instance(i)) {
            instance->visible = true;
        }
    }
    state.vfx_sequence_active_step = -1;
    for (const auto& step : state.vfx_sequence_steps) {
        auto* instance = state.current_scene->static_model_instance(step.model_index);
        if (!instance) {
            continue;
        }
        instance->visible = false;
        vfx_sequence_apply_playback_step(*state.current_scene, step, state.vfx_sequence_loop_seed, 0);
    }
    state.current_scene->rebuild_particles();
    nw::render::viewer::sample_render_model_animations(
        state.render_model_animation_samples, *state.current_scene);
    nw::render::viewer::sync_model_instance_runtime_state(*state.current_scene);
}

inline void vfx_sequence_update_runtime(AppState& state, int32_t dt_ms)
{
    if (!state.current_scene || state.vfx_sequence_steps.empty() || state.vfx_sequence_loop_ms <= 0) {
        return;
    }

    state.vfx_sequence_time_ms += std::max(dt_ms, 0);
    if (state.vfx_sequence_time_ms >= state.vfx_sequence_loop_ms) {
        const int wrapped_time = state.vfx_sequence_time_ms % state.vfx_sequence_loop_ms;
        state.vfx_sequence_loop_seed = state.vfx_sequence_loop_seed * 1664525u + 1013904223u;
        vfx_sequence_reset_runtime(state);
        state.vfx_sequence_time_ms = wrapped_time;
    }

    for (const auto& step : state.vfx_sequence_steps) {
        auto* instance = state.current_scene->static_model_instance(step.model_index);
        if (!instance) {
            continue;
        }
        const bool was_enabled = instance->visible;
        instance->visible = state.vfx_sequence_time_ms >= step.start_ms
            && state.vfx_sequence_time_ms < step.end_ms;
        if (instance->visible) {
            instance->animation.time = static_cast<float>(state.vfx_sequence_time_ms - step.start_ms) * 0.001f;
        } else if (was_enabled) {
            instance->animation.time = 0.0f;
        }
        vfx_sequence_apply_playback_step(
            *state.current_scene, step, state.vfx_sequence_loop_seed, state.vfx_sequence_time_ms);
    }

    int active_step = -1;
    for (size_t i = 0; i < state.vfx_sequence_steps.size(); ++i) {
        const auto& step = state.vfx_sequence_steps[i];
        if (state.vfx_sequence_time_ms >= step.start_ms && state.vfx_sequence_time_ms < step.end_ms) {
            active_step = static_cast<int>(i);
            break;
        }
    }
    if (active_step != state.vfx_sequence_active_step) {
        state.vfx_sequence_active_step = active_step;
        if (active_step >= 0
            && state.vfx_sequence_caster_model_index < state.current_scene->static_models.size()
            && !state.vfx_sequence_steps[active_step].caster_animation.empty()
            && !state.current_scene->static_models.empty()) {
            const std::array preferred_names{
                std::string_view{state.vfx_sequence_steps[active_step].caster_animation}};
            vfx_sequence_select_model_animation(
                *state.current_scene, state.vfx_sequence_caster_model_index, preferred_names);
        }
    }
    if (auto* caster = state.current_scene->static_model_instance(state.vfx_sequence_caster_model_index)) {
        const int caster_start_ms = active_step >= 0
            ? state.vfx_sequence_steps[static_cast<size_t>(active_step)].start_ms
            : 0;
        caster->animation.time = static_cast<float>(state.vfx_sequence_time_ms - caster_start_ms) * 0.001f;
    }
    if (auto* target = state.current_scene->static_model_instance(state.vfx_sequence_target_model_index)) {
        target->animation.time = static_cast<float>(state.vfx_sequence_time_ms) * 0.001f;
    }
    nw::render::viewer::sample_render_model_animations(
        state.render_model_animation_samples, *state.current_scene);
    nw::render::viewer::sync_model_instance_runtime_state(*state.current_scene);
}

bool init_graphics(AppState& state, SDL_Window* window);
bool init_kernel_services(
    std::string_view module_path = {}, std::string_view user_path = {}, nw::Module** loaded_module = nullptr);
bool init_render_runtime(AppState& state);
bool init_viewer_renderers(AppState& state);
void reset_viewer_renderers(AppState& state);
void clear_static_pbr_ibl_textures(AppState& state);
bool ensure_static_pbr_ibl_textures(AppState& state);
bool command_is_headless(std::string_view command);
void shutdown_graphics(AppState& state);
bool reload_renderer_runtime(AppState& state);
void request_renderer_reload(AppState& state);
bool run_compute_smoke(AppState& state);

} // namespace mudl
