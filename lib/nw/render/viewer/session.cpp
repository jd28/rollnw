#include "session.hpp"

#include "area_lighting.hpp"
#include "preview_model_animation.hpp"
#include "scene_debug.hpp"
#include "scene_lights.hpp"
#include "scene_particles.hpp"
#include "scene_shadow.hpp"
#include "visual_playback.hpp"

#include <nw/gfx/gfx.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/model_renderer.hpp>
#include <nw/render/render_service.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <span>

namespace nw::render::viewer {

namespace {

constexpr glm::vec4 kObjectSelectionOutlineColor{0.12f, 1.0f, 0.28f, 1.0f};
constexpr glm::vec4 kTileSelectionOutlineColor{0.12f, 0.42f, 1.0f, 1.0f};

constexpr float kItemPointerRadius = 18.0f;

bool environment_flag_disabled(const char* name)
{
    const char* value = std::getenv(name);
    return value
        && (std::strcmp(value, "0") == 0
            || std::strcmp(value, "false") == 0
            || std::strcmp(value, "FALSE") == 0
            || std::strcmp(value, "no") == 0
            || std::strcmp(value, "NO") == 0
            || std::strcmp(value, "off") == 0
            || std::strcmp(value, "OFF") == 0);
}

bool environment_flag_enabled(const char* name)
{
    const char* value = std::getenv(name);
    return value
        && (std::strcmp(value, "1") == 0
            || std::strcmp(value, "true") == 0
            || std::strcmp(value, "TRUE") == 0
            || std::strcmp(value, "yes") == 0
            || std::strcmp(value, "YES") == 0
            || std::strcmp(value, "on") == 0
            || std::strcmp(value, "ON") == 0);
}

bool viewer_water_enabled()
{
    static const bool enabled = !environment_flag_disabled("ROLLNW_VIEWER_WATER");
    return enabled;
}

bool finite_vec4(const glm::vec4& value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y)
        && std::isfinite(value.z) && std::isfinite(value.w);
}

std::optional<ViewerRay> viewer_ray_from_viewport(
    const glm::mat4& inverse_view_projection, float pixel_x, float pixel_y, ViewerViewport viewport) noexcept
{
    if (!viewport.valid() || !std::isfinite(pixel_x) || !std::isfinite(pixel_y)) {
        return std::nullopt;
    }

    const float left = static_cast<float>(viewport.x);
    const float top = static_cast<float>(viewport.y);
    const float width = static_cast<float>(viewport.width);
    const float height = static_cast<float>(viewport.height);
    if (pixel_x < left || pixel_y < top || pixel_x >= left + width || pixel_y >= top + height) {
        return std::nullopt;
    }

    const float ndc_x = ((pixel_x - left) / width) * 2.0f - 1.0f;
    const float ndc_y = ((pixel_y - top) / height) * 2.0f - 1.0f;
    glm::vec4 near_point = inverse_view_projection * glm::vec4{ndc_x, ndc_y, 0.0f, 1.0f};
    glm::vec4 far_point = inverse_view_projection * glm::vec4{ndc_x, ndc_y, 1.0f, 1.0f};
    if (!finite_vec4(near_point) || !finite_vec4(far_point)
        || std::abs(near_point.w) <= 1.0e-8f
        || std::abs(far_point.w) <= 1.0e-8f) {
        return std::nullopt;
    }

    near_point /= near_point.w;
    far_point /= far_point.w;
    const glm::vec3 origin{near_point};
    const glm::vec3 direction = glm::vec3{far_point} - origin;
    if (!finite_vec4(near_point) || !finite_vec4(far_point)
        || glm::dot(direction, direction) <= 1.0e-12f) {
        return std::nullopt;
    }
    return ViewerRay{.origin = origin, .direction = direction};
}

std::optional<ViewerRay> viewer_ray_from_viewport(
    const Camera& camera, float pixel_x, float pixel_y, ViewerViewport viewport) noexcept
{
    const auto inverse = glm::inverse(camera.get_projection_matrix() * camera.get_view_matrix());
    return viewer_ray_from_viewport(inverse,
        pixel_x, pixel_y, viewport);
}

AreaObjectSelection pick_visible_object(const ViewerRay& ray, const AreaRenderScene& records,
    const PreviewScene& scene, AreaObjectSelectionOptions options)
{
    const auto hit = select_area_object(ray, records, scene, options);
    if (hit.status != AreaObjectSelectionStatus::hit || hit.kind != nw::ObjectType::item) { return hit; }
    const auto tile = select_area_object(ray, records, scene,
        {.target = AreaObjectSelectionTarget::tile, .model_fade_amounts = options.model_fade_amounts});
    if (tile.status == AreaObjectSelectionStatus::hit && tile.distance + 1.0e-4f < hit.distance) {
        return {.status = AreaObjectSelectionStatus::miss};
    }
    return hit;
}

void assist_item_pick(glm::vec2 pixel, const glm::mat4& view_projection, const glm::mat4& inverse_view_projection,
    ViewerViewport viewport, const AreaRenderScene& records, const PreviewScene& scene,
    AreaObjectSelectionOptions options, AreaObjectSelection& result)
{
    options.triggers_enabled = false;
    options.encounters_enabled = false;
    float best = kItemPointerRadius * kItemPointerRadius;
    const auto bounds = records.bounds();
    const auto flags = records.flags();
    const auto kinds = records.kinds();
    const auto objects = records.object_handles();
    const glm::vec2 viewport_origin{viewport.x, viewport.y};
    const glm::vec2 viewport_size{viewport.width, viewport.height};
    for (size_t index = 0; index < bounds.size(); ++index) {
        if (kinds[index] != nw::ObjectType::item
            || (flags[index] & AreaRenderScene::RecordFlag::render_enabled) == 0
            || (flags[index] & AreaRenderScene::RecordFlag::preview_suppressed) != 0
            || !scene.valid_object_identity(objects[index])) {
            continue;
        }
        glm::vec2 minimum{std::numeric_limits<float>::infinity()};
        glm::vec2 maximum{-std::numeric_limits<float>::infinity()};
        unsigned projected_corners = 0;
        for (unsigned corner = 0; corner < 8; ++corner) {
            const glm::vec3 point{
                (corner & 1u) ? bounds[index].max.x : bounds[index].min.x,
                (corner & 2u) ? bounds[index].max.y : bounds[index].min.y,
                (corner & 4u) ? bounds[index].max.z : bounds[index].min.z};
            const glm::vec4 clip = view_projection * glm::vec4{point, 1.0f};
            if (!finite_vec4(clip) || clip.w <= 1.0e-8f || clip.z < 0.0f) { continue; }
            ++projected_corners;
            const auto projected = viewport_origin
                + (glm::vec2{clip} / clip.w + 1.0f) * 0.5f * viewport_size;
            minimum = glm::min(minimum, projected);
            maximum = glm::max(maximum, projected);
        }
        if (projected_corners == 0) { continue; }
        // A box crossing the near plane cannot be bounded by its corners.
        if (projected_corners == 8) {
            const auto delta = glm::clamp(pixel, minimum, maximum) - pixel;
            if (glm::dot(delta, delta) > best) { continue; }
        }
        auto distance_squared = best;
        const auto sample = nearest_item_sample(scene, records.model_indices()[index], records.model_instance_handles()[index],
            view_projection, viewport_origin, viewport_size, pixel, distance_squared);
        if (!sample) { continue; }
        const auto ray = viewer_ray_from_viewport(inverse_view_projection, sample->x, sample->y, viewport);
        if (!ray) { continue; }
        const auto hit = pick_visible_object(*ray, records, scene, options);
        if (hit.status != AreaObjectSelectionStatus::hit || hit.object != objects[index]) { continue; }
        best = distance_squared;
        result = hit;
    }
}

std::optional<uint32_t> debug_shape_selection_index(
    const PreviewScene& scene, nw::ObjectHandle object,
    std::optional<uint32_t> subindex = std::nullopt) noexcept
{
    const size_t range_count = std::min<size_t>(
        scene.debug_shape_selection_ranges.size(),
        static_cast<size_t>(std::numeric_limits<uint32_t>::max()));
    for (size_t range_index = 0; range_index < range_count; ++range_index) {
        const auto& range = scene.debug_shape_selection_ranges[range_index];
        if (range.object == object && (!subindex || range.subindex == *subindex)) {
            return static_cast<uint32_t>(range_index);
        }
    }
    return std::nullopt;
}

bool placed_object_belongs_to_area(
    nw::ObjectHandle object, nw::ObjectID area) noexcept
{
    const auto* spatial = nw::kernel::objects().components().find_spatial(object);
    return spatial && spatial->area == area;
}

// Forward+ GPU gather is the default; set ROLLNW_VIEWER_FORWARD_PLUS_GPU_CULL=0 to force CPU gather.
bool viewer_forward_plus_gpu_cull_enabled()
{
    static const bool enabled = !environment_flag_disabled("ROLLNW_VIEWER_FORWARD_PLUS_GPU_CULL");
    return enabled;
}

bool viewer_shadows_enabled()
{
    static const bool enabled = !environment_flag_disabled("ROLLNW_VIEWER_SHADOWS");
    return enabled;
}

bool viewer_local_shadows_enabled()
{
    static const bool enabled = !environment_flag_disabled("ROLLNW_VIEWER_LOCAL_SHADOWS");
    return enabled;
}

// Non-rendering bridge check: collects the common prepared model draw protocol
// and validates counts/indices without submitting through it.
bool viewer_prepared_model_draw_validation_enabled()
{
    static const bool enabled = environment_flag_enabled("ROLLNW_VIEWER_PREPARED_MODEL_DRAW_VALIDATION");
    return enabled;
}

void wait_for_preview_resources_idle(PreviewRenderResources* preview_resources)
{
    if (preview_resources && preview_resources->gfx_context()) {
        nw::gfx::wait_idle(preview_resources->gfx_context());
    }
}

using Clock = std::chrono::steady_clock;

constexpr const char* kGpuTimerScene = "scene";
constexpr const char* kGpuTimerShadow = "shadow";
constexpr const char* kGpuTimerOpaque = "opaque";
constexpr const char* kGpuTimerWater = "water";
constexpr const char* kGpuTimerTransparent = "transparent";
constexpr const char* kGpuTimerParticles = "particles";
constexpr const char* kGpuTimerDebug = "debug";

float elapsed_seconds(Clock::time_point start, Clock::time_point end)
{
    return std::chrono::duration<float>(end - start).count();
}

class ScopedGpuTimer {
public:
    ScopedGpuTimer(nw::gfx::CommandList* command_list, const char* label)
        : command_list_{command_list}
        , scope_{nw::gfx::cmd_begin_gpu_timer(command_list, label)}
    {
    }

    ~ScopedGpuTimer()
    {
        if (scope_.valid()) {
            nw::gfx::cmd_end_gpu_timer(command_list_, scope_);
        }
    }

    ScopedGpuTimer(const ScopedGpuTimer&) = delete;
    ScopedGpuTimer& operator=(const ScopedGpuTimer&) = delete;

private:
    nw::gfx::CommandList* command_list_ = nullptr;
    nw::gfx::GpuTimerScope scope_{};
};

uint32_t saturating_count(size_t value)
{
    return static_cast<uint32_t>(std::min<size_t>(value, std::numeric_limits<uint32_t>::max()));
}

void add_saturating(uint32_t& target, uint32_t value) noexcept
{
    const uint64_t next = static_cast<uint64_t>(target) + static_cast<uint64_t>(value);
    target = static_cast<uint32_t>(std::min<uint64_t>(next, std::numeric_limits<uint32_t>::max()));
}

void add_prepared_surface_submission_stats(
    ViewerFrameStats& target,
    const PreviewPreparedModelSurfaceSubmissionStats& source) noexcept
{
    auto& render_model = target.prepared_render_model_surface_submission;
    add_saturating(render_model.submitted_surface_count, source.render_model.submitted_surface_count);
    add_saturating(render_model.dropped_invalid_surface_count, source.render_model.dropped_invalid_surface_count);
    add_saturating(render_model.submitted_run_count, source.render_model.submitted_run_count);
    add_saturating(
        render_model.opaque_cutout_submitted_run_count,
        source.render_model.opaque_cutout_submitted_run_count);
    add_saturating(render_model.water_submitted_run_count, source.render_model.water_submitted_run_count);
    add_saturating(
        render_model.transparent_submitted_run_count,
        source.render_model.transparent_submitted_run_count);
    add_saturating(render_model.all_submitted_run_count, source.render_model.all_submitted_run_count);
    add_saturating(
        render_model.skin_bindings.skinned_surface_count,
        source.render_model.skin_bindings.skinned_surface_count);
    add_saturating(
        render_model.skin_bindings.table_bound_surface_count,
        source.render_model.skin_bindings.table_bound_surface_count);
    add_saturating(
        render_model.skin_bindings.bind_pose_fallback_surface_count,
        source.render_model.skin_bindings.bind_pose_fallback_surface_count);
    add_saturating(
        render_model.skin_bindings.missing_table_surface_count,
        source.render_model.skin_bindings.missing_table_surface_count);
    add_saturating(
        render_model.skin_bindings.invalid_table_index_surface_count,
        source.render_model.skin_bindings.invalid_table_index_surface_count);
    add_saturating(
        render_model.skin_bindings.invalid_table_range_surface_count,
        source.render_model.skin_bindings.invalid_table_range_surface_count);
}

void add_prepared_surface_material_stats(
    nw::render::PreparedModelSurfaceMaterialStats& target,
    const nw::render::PreparedModelSurfaceMaterialStats& source) noexcept
{
    add_saturating(target.opaque_count, source.opaque_count);
    add_saturating(target.cutout_count, source.cutout_count);
    add_saturating(target.water_count, source.water_count);
    add_saturating(target.transparent_count,
        source.transparent_count);
    add_saturating(target.invalid_mode_count,
        source.invalid_mode_count);
}

void add_prepared_surface_draw_stats(
    nw::render::PreparedModelSurfaceDrawStats& target,
    const nw::render::PreparedModelSurfaceDrawStats& source) noexcept
{
    add_saturating(target.range_count, source.range_count);
    add_saturating(target.draw_count, source.draw_count);
    add_saturating(target.render_model_draw_count,
        source.render_model_draw_count);
    add_saturating(target.shadow_caster_draw_count,
        source.shadow_caster_draw_count);
    add_saturating(target.invalid_range_count,
        source.invalid_range_count);
    add_saturating(target.range_mismatch_count,
        source.range_mismatch_count);
}

void add_prepared_surface_material_binding_stats(
    nw::render::PreparedModelSurfaceMaterialBindingStats& target,
    const nw::render::PreparedModelSurfaceMaterialBindingStats& source) noexcept
{
    add_saturating(target.surface_count, source.surface_count);
    add_saturating(target.bound_surface_count,
        source.bound_surface_count);
    add_saturating(target.invalid_range_count,
        source.invalid_range_count);
    add_saturating(target.invalid_draw_index_count,
        source.invalid_draw_index_count);
    add_saturating(target.range_mismatch_count,
        source.range_mismatch_count);
    add_saturating(target.payload_mismatch_count,
        source.payload_mismatch_count);
    add_saturating(target.material_mismatch_count,
        source.material_mismatch_count);
    add_saturating(target.material_fallback_count,
        source.material_fallback_count);
    add_saturating(target.render_model_material_fallback_count,
        source.render_model_material_fallback_count);
    add_saturating(target.fallback_material_payload_count,
        source.fallback_material_payload_count);
    add_saturating(
        target.render_model_fallback_material_payload_count,
        source.render_model_fallback_material_payload_count);
    add_saturating(target.material_override_surface_count,
        source.material_override_surface_count);
    add_saturating(target.shadow_mismatch_count,
        source.shadow_mismatch_count);
    add_prepared_surface_material_stats(
        target.materials, source.materials);
}

void apply_gpu_timer_result(ViewerFrameStats& stats, const nw::gfx::GpuTimerResult& result)
{
    if (!result.available || !result.label || !std::isfinite(result.seconds) || result.seconds < 0.0f) {
        return;
    }

    if (std::strcmp(result.label, kGpuTimerScene) == 0) {
        stats.gpu_scene_seconds += result.seconds;
        stats.gpu_scene_available = true;
    } else if (std::strcmp(result.label, kGpuTimerShadow) == 0) {
        stats.gpu_shadow_seconds += result.seconds;
    } else if (std::strcmp(result.label, kGpuTimerOpaque) == 0) {
        stats.gpu_opaque_seconds += result.seconds;
    } else if (std::strcmp(result.label, kGpuTimerWater) == 0) {
        stats.gpu_water_seconds += result.seconds;
    } else if (std::strcmp(result.label, kGpuTimerTransparent) == 0) {
        stats.gpu_transparent_seconds += result.seconds;
    } else if (std::strcmp(result.label, kGpuTimerParticles) == 0) {
        stats.gpu_particles_seconds += result.seconds;
    } else if (std::strcmp(result.label, kGpuTimerDebug) == 0) {
        stats.gpu_debug_seconds += result.seconds;
    } else if (std::strcmp(result.label, nw::render::kForwardPlusGpuTimerCull) == 0) {
        stats.gpu_forward_plus_cull_seconds += result.seconds;
    } else {
        return;
    }
    ++stats.gpu_timer_count;
}

Bounds render_bounds_for_scene(const PreviewScene& scene, ViewerSceneKind kind)
{
    if (kind == ViewerSceneKind::area
        && scene.area_render_scene
        && scene.area_render_scene->has_scene_bounds()
        && scene.area_render_scene->stats().dynamic_record_count == 0) {
        return scene.area_render_scene->scene_bounds();
    }
    return scene.current_bounds();
}

Bounds shadow_bounds_for_scene(
    const PreviewScene& scene,
    ViewerSceneKind kind,
    const AreaRenderFrame* area_frame)
{
    (void)area_frame;
    if (kind == ViewerSceneKind::area
        && scene.area_render_scene
        && scene.area_render_scene->has_scene_bounds()) {
        return scene.area_render_scene->scene_bounds();
    }
    return render_bounds_for_scene(scene, kind);
}

uint64_t counter_delta(uint64_t after, uint64_t before)
{
    return after >= before ? after - before : 0;
}

nw::gfx::CommandStats command_stats_delta(
    const nw::gfx::CommandStats& after,
    const nw::gfx::CommandStats& before)
{
    nw::gfx::CommandStats result{};
    result.render_pass_count = counter_delta(after.render_pass_count, before.render_pass_count);
    result.pipeline_bind_count = counter_delta(after.pipeline_bind_count, before.pipeline_bind_count);
    result.pipeline_bind_skipped_count = counter_delta(after.pipeline_bind_skipped_count, before.pipeline_bind_skipped_count);
    result.vertex_buffer_bind_count = counter_delta(after.vertex_buffer_bind_count, before.vertex_buffer_bind_count);
    result.vertex_buffer_bind_skipped_count = counter_delta(after.vertex_buffer_bind_skipped_count, before.vertex_buffer_bind_skipped_count);
    result.index_buffer_bind_count = counter_delta(after.index_buffer_bind_count, before.index_buffer_bind_count);
    result.index_buffer_bind_skipped_count = counter_delta(after.index_buffer_bind_skipped_count, before.index_buffer_bind_skipped_count);
    result.resource_bind_count = counter_delta(after.resource_bind_count, before.resource_bind_count);
    result.resource_bind_skipped_count = counter_delta(after.resource_bind_skipped_count, before.resource_bind_skipped_count);
    result.descriptor_buffer_bind_count = counter_delta(after.descriptor_buffer_bind_count, before.descriptor_buffer_bind_count);
    result.descriptor_buffer_bind_skipped_count = counter_delta(after.descriptor_buffer_bind_skipped_count, before.descriptor_buffer_bind_skipped_count);
    result.descriptor_allocation_count = counter_delta(after.descriptor_allocation_count, before.descriptor_allocation_count);
    result.descriptor_allocation_bytes = counter_delta(after.descriptor_allocation_bytes, before.descriptor_allocation_bytes);
    result.storage_descriptor_encode_count = counter_delta(after.storage_descriptor_encode_count, before.storage_descriptor_encode_count);
    result.storage_descriptor_reuse_count = counter_delta(after.storage_descriptor_reuse_count, before.storage_descriptor_reuse_count);
    result.descriptor_allocation_failure_count = counter_delta(after.descriptor_allocation_failure_count, before.descriptor_allocation_failure_count);
    result.descriptor_ring_capacity_bytes = after.descriptor_ring_capacity_bytes;
    result.descriptor_ring_required_bytes = counter_delta(after.descriptor_ring_required_bytes, before.descriptor_ring_required_bytes);
    result.pipeline_bind_failure_count = counter_delta(after.pipeline_bind_failure_count, before.pipeline_bind_failure_count);
    result.vertex_buffer_bind_failure_count = counter_delta(after.vertex_buffer_bind_failure_count, before.vertex_buffer_bind_failure_count);
    result.index_buffer_bind_failure_count = counter_delta(after.index_buffer_bind_failure_count, before.index_buffer_bind_failure_count);
    result.resource_bind_failure_count = counter_delta(after.resource_bind_failure_count, before.resource_bind_failure_count);
    result.dropped_draw_count = counter_delta(after.dropped_draw_count, before.dropped_draw_count);
    result.dropped_dispatch_count = counter_delta(after.dropped_dispatch_count, before.dropped_dispatch_count);
    result.draw_count = counter_delta(after.draw_count, before.draw_count);
    result.indexed_draw_count = counter_delta(after.indexed_draw_count, before.indexed_draw_count);
    result.nonindexed_draw_count = counter_delta(after.nonindexed_draw_count, before.nonindexed_draw_count);
    result.indirect_draw_call_count = counter_delta(after.indirect_draw_call_count, before.indirect_draw_call_count);
    result.draw_instance_count = counter_delta(after.draw_instance_count, before.draw_instance_count);
    result.draw_index_count = counter_delta(after.draw_index_count, before.draw_index_count);
    result.draw_vertex_count = counter_delta(after.draw_vertex_count, before.draw_vertex_count);
    result.dispatch_count = counter_delta(after.dispatch_count, before.dispatch_count);
    result.uniform_allocation_count = counter_delta(after.uniform_allocation_count, before.uniform_allocation_count);
    result.uniform_allocation_bytes = counter_delta(after.uniform_allocation_bytes, before.uniform_allocation_bytes);
    result.uniform_allocation_failure_count = counter_delta(after.uniform_allocation_failure_count, before.uniform_allocation_failure_count);
    result.uniform_ring_capacity_bytes = after.uniform_ring_capacity_bytes;
    result.uniform_ring_required_bytes = counter_delta(after.uniform_ring_required_bytes, before.uniform_ring_required_bytes);
    result.vertex_allocation_count = counter_delta(after.vertex_allocation_count, before.vertex_allocation_count);
    result.vertex_allocation_bytes = counter_delta(after.vertex_allocation_bytes, before.vertex_allocation_bytes);
    return result;
}

size_t live_particle_count(const PreviewScene& scene)
{
    size_t result = 0;
    for (const auto& scene_particles : scene.particles) {
        result += scene_particles.system.particles.core.position.size();
    }
    return result;
}

bool scene_forward_plus_lights_enabled(
    ViewerSceneKind kind,
    bool area_lights_enabled,
    const ForwardPlusRenderPolicy& policy) noexcept
{
    if (!policy.enabled) {
        return false;
    }
    return kind == ViewerSceneKind::area ? area_lights_enabled : kind != ViewerSceneKind::none;
}

ForwardPlusRenderPolicy resolve_scene_forward_plus_policy(
    const ForwardPlusRenderPolicy& base_policy,
    ViewerSceneKind kind,
    const AreaRenderFrame* area_frame)
{
    ForwardPlusRenderPolicy policy = base_policy;
    if (kind == ViewerSceneKind::area && policy.auto_configure_area) {
        if (area_frame) {
            const auto& stats = area_frame->stats();
            policy.config = area_forward_plus_config(stats.visible_record_count, stats.visible_light_count);
        } else {
            policy.config = {};
        }
    }
    return policy;
}

void bootstrap_scene_playback(PreviewScene& scene)
{
    const bool loaded_animation = prime_scene_hold_animation(scene);
    if (!loaded_animation) {
        scene.rebuild_particles();
    }

    if (!scene.particles.empty()) {
        const int32_t particle_prime_ms = compute_particle_prime_ms(scene, loaded_animation);
        scene.update(particle_prime_ms);
        LOG_F(INFO, "Viewer session: primed {} particle systems ({} live particles, {} ms)",
            scene.particles.size(),
            live_particle_count(scene),
            particle_prime_ms);
    }
}

} // namespace

void select_area_pointer_objects(
    std::span<const glm::vec2> pixels,
    const Camera& camera,
    ViewerViewport viewport,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    std::span<AreaObjectSelection> selections,
    AreaObjectSelectionOptions options)
{
    std::fill(selections.begin(), selections.end(), AreaObjectSelection{});
    if (pixels.size() != selections.size() || !viewport.valid()) return;
    const auto view_projection = camera.get_projection_matrix() * camera.get_view_matrix();
    const auto inverse_view_projection = glm::inverse(view_projection);
    for (size_t index = 0; index < pixels.size(); ++index) {
        const auto pixel = pixels[index];
        const auto ray = viewer_ray_from_viewport(inverse_view_projection, pixel.x, pixel.y, viewport);
        if (!ray) continue;
        auto& result = selections[index];
        result = pick_visible_object(*ray, records, scene, options);
        if (result.status == AreaObjectSelectionStatus::invalid_input
            || options.target != AreaObjectSelectionTarget::object
            || result.source == AreaObjectSelectionSource::area_record) {
            continue;
        }
        assist_item_pick(pixel, view_projection, inverse_view_projection, viewport, records, scene, options, result);
    }
}

void accumulate_area_selected_light_stats(
    ViewerFrameStats& stats,
    const AreaRenderScene& area_scene,
    const AreaRenderFrame& frame,
    std::span<const nw::render::LocalLight> lights) noexcept
{
    // The four cached material passes partition each visible record's range.
    // Inspect its shared light list once, weighted by the number of surfaces.
    for (const uint32_t record_index : frame.visible_record_indices()) {
        const auto surface_count = saturating_count(
            area_scene.prepared_model_surface_draws_for_record(record_index).size());
        if (surface_count == 0u) {
            continue;
        }

        uint32_t selected_count = 0u;
        uint32_t colored_count = 0u;
        for (const uint32_t light_index : area_scene.light_indices_for_record(record_index)) {
            if (light_index >= lights.size()) {
                continue;
            }
            const auto& light = lights[light_index];
            ++selected_count;
            const float color_max = std::max(light.color.x, std::max(light.color.y, light.color.z));
            stats.local_light_selected_color_max = std::max(stats.local_light_selected_color_max, color_max);
            stats.local_light_selected_intensity_max = std::max(stats.local_light_selected_intensity_max, light.intensity);
            colored_count += color_max > 1.0e-4f;
        }
        if (selected_count == 0u) {
            continue;
        }

        add_saturating(stats.local_light_selected_draw_count, surface_count);
        add_saturating(stats.local_light_selected_total,
            saturating_count(static_cast<uint64_t>(surface_count) * selected_count));
        add_saturating(stats.local_light_selected_colored_total,
            saturating_count(static_cast<uint64_t>(surface_count) * colored_count));
        stats.local_light_selected_max = std::max(stats.local_light_selected_max, selected_count);
    }
}

ViewerSession::ViewerSession(PreviewRenderResources& preview_resources, SceneDebugRenderer* debug_renderer)
    : preview_resources_(&preview_resources)
    , debug_renderer_(debug_renderer)
{
    preview_scene_load_options_ = default_preview_scene_load_options();
    forward_plus_policy_.gpu_culling = viewer_forward_plus_gpu_cull_enabled();
    completed_gpu_timer_results_.reserve(8);
}

ViewerSession::~ViewerSession()
{
    clear();
}

bool ViewerSession::load_model(std::string_view resref)
{
    if (!preview_resources_) {
        return false;
    }

    auto scene = load_preview_scene(*preview_resources_, resref, preview_scene_load_options_);
    if (!scene) {
        LOG_F(ERROR, "Viewer session: failed to load model '{}'", resref);
        return false;
    }

    if (!set_scene(std::move(scene), ViewerSceneKind::model, std::string{resref})) {
        return false;
    }

    if (scene_) {
        bootstrap_scene_playback(*scene_);
    }

    return true;
}

bool ViewerSession::load_area(std::string_view resref)
{
    last_area_load_stats_ = {};
    if (!preview_resources_) {
        return false;
    }

    const auto load_start = Clock::now();
    auto scene = load_area_scene(*preview_resources_, resref, preview_scene_load_options_);
    if (!scene) {
        LOG_F(ERROR, "Viewer session: failed to load area '{}'", resref);
        return false;
    }
    const auto build_end = Clock::now();
    const size_t model_count = scene->static_models.size();
    if (!set_scene(std::move(scene), ViewerSceneKind::area, std::string{resref})) {
        return false;
    }

    if (scene_) {
        bootstrap_scene_playback(*scene_);
    }

    const auto load_end = Clock::now();
    last_area_load_stats_ = {
        .build_seconds = std::chrono::duration<double>(build_end - load_start).count(),
        .replace_seconds = std::chrono::duration<double>(load_end - build_end).count(),
        .total_seconds = std::chrono::duration<double>(load_end - load_start).count(),
        .model_count = model_count,
    };
    LOG_F(
        INFO,
        "Viewer session: loaded area '{}' models={} build={:.3f} ms replace={:.3f} ms total={:.3f} ms",
        resref,
        model_count,
        last_area_load_stats_.build_seconds * 1000.0,
        last_area_load_stats_.replace_seconds * 1000.0,
        last_area_load_stats_.total_seconds * 1000.0);

    return true;
}

bool ViewerSession::install_prepared_area(std::unique_ptr<PreviewScene>& scene, std::string source)
{
    if (!preview_resources_ || !scene || !scene->is_area || !scene->area_render_scene
        || !scene->external_object_identities || scene->owns_root_object
        || scene->root_object != nw::ObjectHandle{} || source.empty()) {
        return false;
    }
    last_area_load_stats_ = {};
    if (!set_scene(std::move(scene), ViewerSceneKind::area, std::move(source))) { return false; }
    bootstrap_scene_playback(*scene_);
    return true;
}

namespace {
bool valid_prepared_object(const PreviewScene* scene)
{
    if (!scene || scene->is_area || scene->area_render_scene
        || !scene->external_object_identities || scene->owns_root_object
        || scene->root_object != ObjectHandle{}
        || scene->active_object.id == object_invalid
        || scene->active_object.version == ObjectHandle::max_version) {
        return false;
    }
    switch (scene->active_object.type) {
    case ObjectType::creature:
    case ObjectType::item:
    case ObjectType::door:
    case ObjectType::placeable:
    case ObjectType::waypoint:
    case ObjectType::sound:
    case ObjectType::store:
    case ObjectType::trigger:
    case ObjectType::encounter:
        break;
    default:
        return false;
    }
    return true;
}
} // namespace

bool ViewerSession::install_prepared_object(std::unique_ptr<PreviewScene>& scene, std::string source)
{
    if (!preview_resources_ || source.empty() || !valid_prepared_object(scene.get())) { return false; }
    if (!set_scene(std::move(scene), ViewerSceneKind::object_file, std::move(source))) { return false; }
    if (!scene_->playback_prepared) { bootstrap_scene_playback(*scene_); }
    return true;
}

ObjectVisualRefreshResult ViewerSession::replace_prepared_object(uint64_t expected_scene, std::unique_ptr<PreviewScene>& scene)
{
    ERRARE("[viewer/prepared] replace standalone scene {} expected {}", scene_generation_, expected_scene);
    if (!preview_resources_ || scene_kind_ != ViewerSceneKind::object_file
        || expected_scene != scene_generation_ || scene_generation_ == UINT64_MAX
        || !valid_prepared_object(scene_.get()) || !valid_prepared_object(scene.get())
        || scene_->active_object != scene->active_object) {
        return {.status = ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = error_with_context("Standalone handoff has a stale scene, different owner or invalid external scene")};
    }
    try {
        if (!scene->playback_prepared) { bootstrap_scene_playback(*scene); }
        if (!set_scene(std::move(scene), ViewerSceneKind::object_file, loaded_source_, true)) {
            return {.status = ObjectVisualRefreshStatus::invalid_input,
                .diagnostic = error_with_context("Standalone replacement scene is absent")};
        }
        return {.status = ObjectVisualRefreshStatus::success, .object_count = 1};
    } catch (const std::exception& ex) {
        const auto error = error_with_context(ex.what());
        clear();
        return {.status = ObjectVisualRefreshStatus::failed, .diagnostic = error};
    }
}

ObjectVisualRefreshResult ViewerSession::exchange_prepared_area_visuals(
    uint64_t expected_scene, uint64_t expected_publication,
    std::span<std::unique_ptr<PreviewScene>> scenes)
{
    return publish_prepared_area_visuals(expected_scene, expected_publication, false, {}, scenes);
}

ObjectVisualRefreshResult ViewerSession::update_prepared_area_memberships(
    uint64_t expected_scene, uint64_t expected_publication,
    std::span<const ObjectHandle> removed, std::span<std::unique_ptr<PreviewScene>> inserted)
{
    return publish_prepared_area_visuals(expected_scene, expected_publication, true, removed, inserted);
}

ObjectVisualRefreshResult ViewerSession::publish_prepared_area_visuals(
    uint64_t expected_scene, uint64_t expected_publication, bool membership,
    std::span<const ObjectHandle> removed, std::span<std::unique_ptr<PreviewScene>> scenes)
{
    ERRARE("[viewer/prepared] scene {} expected {} publication {} expected {} rows {}",
        scene_generation_, expected_scene, prepared_visual_publication_, expected_publication, scenes.size());
    if (!preview_resources_ || !scene_ || scene_kind_ != ViewerSceneKind::area || !scene_->external_object_identities
        || expected_scene != scene_generation_ || expected_publication != prepared_visual_publication_
        || prepared_visual_publication_ == UINT64_MAX) {
        return {.status = ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = error_with_context("Prepared visual handoff has a stale/exhausted publication or no external area")};
    }
    try {
        const auto selected = scene_->active_object;
        const auto subindex = active_area_debug_subindex(selected);
        wait_for_preview_resources_idle(preview_resources_);
        auto result = membership ? viewer::update_prepared_area_memberships(*scene_, removed, scenes)
                                 : viewer::exchange_prepared_area_visuals(*scene_, scenes);
        if (result.status == ObjectVisualRefreshStatus::failed) { clear(); }
        if (!result.ok()) { return result; }
        clear_area_item_hover();
        active_area_selection_ = {};
        if (area_object_selection_enabled_ && selected != ObjectHandle{}
            && std::ranges::find(removed, selected) == removed.end()) {
            (void)set_area_object_selection(selected);
            if (subindex != UINT32_MAX) {
                if (const auto index = debug_shape_selection_index(*scene_, selected, subindex)) {
                    active_area_selection_ = {.record_index = *index, .object = selected, .source = AreaObjectSelectionSource::debug_shape, .status = AreaObjectSelectionStatus::hit};
                }
            }
        }
        forward_plus_frame_.clear();
        area_frame_.clear();
        area_frame_.reserve_for_scene(*scene_->area_render_scene);
        prepared_model_draws_.clear();
        prepared_model_surfaces_.clear();
        ++prepared_visual_publication_;
        return result;
    } catch (const std::exception& ex) {
        const auto error = error_with_context(ex.what());
        clear();
        return {.status = ObjectVisualRefreshStatus::failed, .diagnostic = error};
    }
}

bool ViewerSession::load_live_object(nw::ObjectHandle object, std::string_view source)
{
    if (!preview_resources_ || (scene_ && scene_->external_object_identities)
        || !nw::kernel::objects().valid(object)
        || (scene_ && scene_->owns_root_object && scene_->root_object == object)) {
        return false;
    }
    const bool is_area = object.type == nw::ObjectType::area;
    auto scene = is_area
        ? build_live_area_scene(*preview_resources_, *nw::kernel::objects().get<nw::Area>(object),
              source, preview_scene_load_options_)
        : build_live_object_scene(*preview_resources_, object, source, preview_scene_load_options_);
    if (!scene || !set_scene(std::move(scene), is_area ? ViewerSceneKind::area : ViewerSceneKind::object_file, std::string{source})) {
        return false;
    }
    bootstrap_scene_playback(*scene_);
    return true;
}

bool ViewerSession::refresh_live_object_palettes()
{
    if (!scene_ || scene_->external_object_identities || scene_kind_ != ViewerSceneKind::object_file
        || !nw::kernel::objects().valid(scene_->root_object)) { return false; }
    const auto* visual = nw::kernel::objects().components().find_visual(scene_->root_object);
    return visual && refresh_object_palettes(*scene_, *visual, nw::kernel::resman().generation());
}

bool ViewerSession::synchronize_live_area(nw::ObjectHandle area, nw::ObjectHandle selected_object)
{
    if (!preview_resources_ || !scene_ || scene_->external_object_identities || scene_kind_ != ViewerSceneKind::area
        || scene_->root_object != area) {
        return false;
    }
    const auto subindex = active_area_debug_subindex(selected_object);
    clear_area_item_hover();
    wait_for_preview_resources_idle(preview_resources_);
    auto result = viewer::synchronize_area_rows(*scene_, *preview_resources_, preview_scene_load_options_);
    if (!result.ok()) {
        LOG_F(ERROR, "Viewer session: failed to synchronize live area '{}': {}", loaded_source_, result.diagnostic);
        return false;
    }
    clear_area_object_selection();
    if (nw::kernel::objects().valid(selected_object)) {
        set_area_object_selection(selected_object);
        if (subindex != UINT32_MAX) {
            if (const auto index = debug_shape_selection_index(*scene_, selected_object, subindex)) {
                active_area_selection_ = {.record_index = *index, .object = selected_object, .source = AreaObjectSelectionSource::debug_shape, .status = AreaObjectSelectionStatus::hit};
            }
        }
    }
    area_frame_.clear();
    area_frame_.reserve_for_scene(*scene_->area_render_scene);
    return true;
}

AreaTransientVisualResult ViewerSession::refresh_live_area_tiles(
    nw::ObjectHandle area,
    std::span<const uint32_t> tile_indices)
{
    if (!preview_resources_ || !scene_ || scene_->external_object_identities
        || scene_kind_ != ViewerSceneKind::area
        || scene_->root_object != area) {
        return {
            .status = AreaTransientVisualStatus::invalid_input,
            .diagnostic
            = "Viewer session does not contain the requested live area",
        };
    }
    wait_for_preview_resources_idle(preview_resources_);
    return nw::render::viewer::refresh_live_area_tiles(
        *scene_, *preview_resources_, tile_indices);
}

AreaTransientVisualResult ViewerSession::refresh_area_tiles(
    const AreaTilePreviewSource& source, std::span<const AreaTileRefreshRow> rows)
{
    if (!preview_resources_ || !scene_ || scene_kind_ != ViewerSceneKind::area
        || (!scene_->external_object_identities && scene_->root_object != source.area)) {
        return {.status = AreaTransientVisualStatus::invalid_input, .diagnostic = "Viewer session does not contain the requested area"};
    }
    wait_for_preview_resources_idle(preview_resources_);
    return nw::render::viewer::refresh_area_tiles(*scene_, *preview_resources_, source, rows);
}

bool ViewerSession::refresh_live_area_weather(nw::ObjectHandle area)
{
    if (!scene_ || scene_->external_object_identities || scene_kind_ != ViewerSceneKind::area
        || scene_->root_object != area) {
        return false;
    }
    const auto* live_area = nw::kernel::objects().get<nw::Area>(area);
    if (!live_area) {
        return false;
    }

    if (!valid_weather_keys(live_area->weather_track)) { return false; }
    if (scene_->weather_track != live_area->weather_track) { scene_->weather_track = live_area->weather_track; }
    if (scene_->area_weather.day_night_cycle == live_area->weather.day_night_cycle
        && area_starts_at_night_ == (live_area->weather.is_night != 0)) {
        scene_->area_weather = with_area_frame_inputs(scene_->area_weather, live_area->weather);
        return true;
    }

    area_starts_at_night_ = live_area->weather.is_night != 0;
    scene_->area_weather = live_area->weather;
    area_day_night_elapsed_seconds_ = supports_area_day_night_cycle(*scene_)
        ? initial_area_day_night_elapsed_seconds(*scene_)
        : 0.0f;
    refresh_scene_local_light_render_data(*scene_);
    if (scene_->area_render_scene) {
        scene_->area_render_scene->refresh_light_indices(*scene_);
        area_frame_.clear();
        area_frame_.reserve_for_scene(*scene_->area_render_scene);
    }
    return true;
}

bool ViewerSession::rebuild_live_object(nw::ObjectHandle object)
{
    if (!preview_resources_ || !scene_ || scene_->external_object_identities || scene_kind_ != ViewerSceneKind::object_file
        || scene_->root_object != object) {
        return false;
    }

    const auto rebuild_start = Clock::now();
    auto replacement = build_live_object_scene(
        *preview_resources_, object, loaded_source_, preview_scene_load_options_);
    if (!replacement) {
        LOG_F(ERROR, "Viewer session: failed to rebuild live object '{}'", loaded_source_);
        return false;
    }

    const float saved_scene_time = scene_time_seconds_;
    replacement->owns_root_object = scene_->owns_root_object;
    scene_->owns_root_object = false;
    if (!set_scene(std::move(replacement), ViewerSceneKind::object_file, loaded_source_)) {
        return false;
    }

    scene_time_seconds_ = saved_scene_time;
    bootstrap_scene_playback(*scene_);
    const auto rebuild_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now() - rebuild_start);
    LOG_F(INFO, "Viewer session: rebuilt live object '{}' models={} in {}ms",
        loaded_source_, scene_->static_models.size(), rebuild_ms.count());
    return true;
}

ObjectVisualRefreshResult ViewerSession::refresh_live_object_visuals(
    std::span<const nw::ObjectHandle> objects)
{
    if (!preview_resources_ || !scene_ || scene_->external_object_identities
        || (scene_kind_ != ViewerSceneKind::area
            && scene_kind_ != ViewerSceneKind::object_file)) {
        return {
            .status = ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = "Viewer session does not contain an editable live scene",
        };
    }

    clear_area_item_hover();
    const auto selected = scene_->active_object;
    const auto subindex = active_area_debug_subindex(selected);
    if (objects.size() == 1 && objects.front() == scene_->root_object
        && refresh_live_object_palettes()) {
        return {.status = ObjectVisualRefreshStatus::success, .object_count = 1};
    }
    // refresh_object_visuals removes scene-owned models. The gfx contract
    // destroys their resources immediately, so prior frame use must complete.
    wait_for_preview_resources_idle(preview_resources_);
    const auto refresh_start = Clock::now();
    auto result = viewer::refresh_object_visuals(
        *scene_, *preview_resources_, objects, preview_scene_load_options_);
    if (!result.ok()) {
        LOG_F(WARNING, "Viewer session: failed to refresh live object visuals: {}",
            result.diagnostic);
        return result;
    }

    if (scene_kind_ == ViewerSceneKind::area) {
        clear_area_object_selection();
        set_area_object_selection(selected);
        if (subindex != UINT32_MAX) {
            if (const auto index = debug_shape_selection_index(*scene_, selected, subindex)) {
                active_area_selection_ = {.record_index = *index, .object = selected, .source = AreaObjectSelectionSource::debug_shape, .status = AreaObjectSelectionStatus::hit};
            }
        }
    }

    const auto refresh_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now() - refresh_start);
    LOG_F(INFO,
        "Viewer session: refreshed {} live object visual(s), models {} -> {} in {}ms",
        result.object_count,
        result.removed_model_count,
        result.added_model_count,
        refresh_ms.count());
    return result;
}

ObjectVisualRefreshResult ViewerSession::refresh_live_area_debug_geometry(
    std::span<const nw::ObjectHandle> objects)
{
    if (!scene_ || scene_->external_object_identities || scene_kind_ != ViewerSceneKind::area) {
        return {.status = ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = "Viewer session does not contain a live area"};
    }
    const auto selected = active_area_selection_.object;
    const bool debug_selection = active_area_selection_.status == AreaObjectSelectionStatus::hit
        && active_area_selection_.source == AreaObjectSelectionSource::debug_shape;
    auto subindex = active_area_debug_subindex(selected);
    const auto point_range = [selected](const auto& range) {
        return range.object == selected && range.subindex != UINT32_MAX;
    };
    const auto old_point_count = std::ranges::count_if(scene_->debug_shape_selection_ranges, point_range);
    auto result = viewer::refresh_area_debug_geometry(*scene_, objects);
    if (!result.ok()) {
        if (result.status != ObjectVisualRefreshStatus::empty) {
            LOG_F(WARNING, "Viewer session: failed to refresh debug geometry: {}", result.diagnostic);
        }
        return result;
    }
    if (debug_selection) {
        // Insertion/deletion changes ordinal identity: return to the footprint.
        if (old_point_count != std::ranges::count_if(scene_->debug_shape_selection_ranges, point_range)) {
            subindex = UINT32_MAX;
        }
        active_area_selection_ = {};
        for (size_t index = 0; index < scene_->debug_shape_selection_ranges.size(); ++index) {
            const auto& range = scene_->debug_shape_selection_ranges[index];
            if (range.object == selected && range.subindex == subindex) {
                active_area_selection_ = {.record_index = static_cast<uint32_t>(index),
                    .object = selected,
                    .source = AreaObjectSelectionSource::debug_shape,
                    .status = AreaObjectSelectionStatus::hit};
                break;
            }
        }
    }
    return result;
}

bool ViewerSession::refresh_live_object_visual(nw::ObjectHandle object)
{
    const std::array objects{object};
    if (scene_kind_ == ViewerSceneKind::area && object.type == nw::ObjectType::encounter) {
        return refresh_live_area_debug_geometry(objects).ok();
    }
    const bool refreshed = refresh_live_object_visuals(objects).ok();
    if (refreshed && scene_kind_ == ViewerSceneKind::area) { set_area_object_selection(object); }
    return refreshed;
}

bool ViewerSession::load_object_file(const std::filesystem::path& path)
{
    if (!preview_resources_) {
        return false;
    }

    auto scene = load_preview_scene(*preview_resources_, path.string(), preview_scene_load_options_);
    if (!scene) {
        LOG_F(ERROR, "Viewer session: failed to load object file '{}'", path.string());
        return false;
    }
    if (!set_scene(std::move(scene), ViewerSceneKind::object_file, path.string())) {
        return false;
    }
    if (scene_) {
        bootstrap_scene_playback(*scene_);
    }
    return true;
}

AreaObjectSelection ViewerSession::select_area_object(
    float pixel_x,
    float pixel_y,
    ViewerViewport viewport,
    AreaObjectSelectionTarget target)
{
    if (!area_object_selection_enabled_ || !scene_
        || scene_kind_ != ViewerSceneKind::area || !scene_->area_render_scene) {
        return {};
    }

    update_viewport(viewport);
    const auto& records = *scene_->area_render_scene;
    const std::array pixels{glm::vec2{pixel_x, pixel_y}};
    std::array<AreaObjectSelection, 1> selections;
    select_area_pointer_objects(
        pixels,
        camera_,
        viewport,
        records,
        *scene_,
        selections,
        {
            .target = target,
            .triggers_enabled = area_debug_enabled_ && area_triggers_enabled_,
            .encounters_enabled = area_debug_enabled_ && area_encounters_enabled_,
        });
    const auto& result = selections.front();
    if (result.status == AreaObjectSelectionStatus::hit) {
        active_area_selection_ = result;
        scene_->active_object = result.object;
    } else if (result.status == AreaObjectSelectionStatus::miss) {
        active_area_selection_ = {};
        scene_->active_object = nw::ObjectHandle{};
    }
    return result;
}

AreaObjectSelection ViewerSession::area_tile_hit(
    float pixel_x,
    float pixel_y,
    ViewerViewport viewport)
{
    if (!area_object_selection_enabled_ || !scene_
        || scene_kind_ != ViewerSceneKind::area || !scene_->area_render_scene) {
        return {};
    }

    update_viewport(viewport);
    const std::array pixels{glm::vec2{pixel_x, pixel_y}};
    std::array<AreaObjectSelection, 1> selections;
    select_area_pointer_objects(
        pixels,
        camera_,
        viewport,
        *scene_->area_render_scene,
        *scene_,
        selections,
        {.target = AreaObjectSelectionTarget::tile});
    return selections.front();
}

AreaObjectCandidateSelection ViewerSession::select_area_object_candidate(
    float pixel_x,
    float pixel_y,
    ViewerViewport viewport,
    std::span<const nw::ObjectHandle> candidates)
{
    if (!scene_ || scene_kind_ != ViewerSceneKind::area
        || !scene_->area_render_scene) {
        return {};
    }

    update_viewport(viewport);
    const auto ray = viewer_ray_from_viewport(
        camera_, pixel_x, pixel_y, viewport);
    if (!ray) return {};

    const auto& records = *scene_->area_render_scene;
    return nw::render::viewer::select_area_object_candidate(
        *ray, candidates, records, *scene_,
        area_camera_occlusion_frame_.active_model_fade_amounts(), AreaCandidateMode::live_interaction);
}

void ViewerSession::set_area_containers(std::span<const ObjectHandle> containers,
    std::span<const ObjectHandle> open, AreaDoorAnimationLease* lease)
{
    area_containers_.assign(containers.begin(), containers.end());
    std::ranges::sort(area_containers_);
    open_containers_.assign(open.begin(), open.end());
    container_transitions_.clear();
    if (!scene_ || area_containers_.empty()) { return; }

    // Start a new area at the current pose, without replaying older opens.
    std::vector<AreaDoorAnimationInput> initial;
    initial.reserve(containers.size());
    for (auto owner : area_containers_) {
        const bool opened = std::ranges::binary_search(open, owner);
        initial.push_back({owner, opened ? AreaDoorAnimationState::open1 : AreaDoorAnimationState::closed});
    }
    if (lease) {
        (void)begin_area_door_animation_lease(initial, *lease);
    } else {
        (void)update_area_door_animations(initial);
    }
}

void ViewerSession::set_open_area_containers(std::span<const ObjectHandle> open)
{
    if (!scene_ || std::ranges::equal(open, open_containers_)) { return; }
    const auto changed = [&](std::span<const ObjectHandle> from, std::span<const ObjectHandle> to, AreaDoorAnimationState state) {
        for (const auto owner : from) {
            if (!area_container(owner) || std::ranges::binary_search(to, owner)) { continue; }
            auto found = std::ranges::find(container_transitions_, owner, &AreaDoorAnimationInput::owner);
            const AreaDoorAnimationInput row{owner, state, AreaDoorAnimationPhase::transition};
            if (found == container_transitions_.end()) {
                container_transitions_.push_back(row);
            } else {
                *found = row;
            }
        }
    };
    changed(open_containers_, open, AreaDoorAnimationState::closed);
    changed(open, open_containers_, AreaDoorAnimationState::open1);
    open_containers_.assign(open.begin(), open.end());
    (void)update_area_door_animations(container_transitions_);
    for (auto& row : container_transitions_) {
        row.phase = AreaDoorAnimationPhase::hold;
    }
}

void ViewerSession::set_area_remains(std::span<const ObjectHandle> remains)
{
    area_remains_.assign(remains.begin(), remains.end());
    std::ranges::sort(area_remains_);
}

bool ViewerSession::area_container(ObjectHandle object) const noexcept
{
    if (object.type == ObjectType::creature) { return std::ranges::binary_search(area_remains_, object); }
    return object.type == ObjectType::placeable && std::ranges::binary_search(area_containers_, object);
}

nw::ObjectHandle ViewerSession::update_area_hover(
    std::optional<glm::vec2> pixel, ViewerViewport viewport)
{
    nw::ObjectHandle item;
    if (pixel && viewport.valid() && scene_ && preview_resources_
        && scene_kind_ == ViewerSceneKind::area && scene_->area_render_scene) {
        update_viewport(viewport);
        const std::array pixels{*pixel};
        std::array<AreaObjectSelection, 1> hits;
        select_area_pointer_objects(pixels, camera_, viewport, *scene_->area_render_scene,
            *scene_, hits,
            {
                .triggers_enabled = false,
                .encounters_enabled = false,
                .model_fade_amounts = area_camera_occlusion_frame_.active_model_fade_amounts(),
            });
        if (hits[0].status == AreaObjectSelectionStatus::hit
            && (hits[0].kind == ObjectType::creature || area_container(hits[0].object))) {
            clear_area_item_hover();
            return hits[0].object;
        }
        if (hits[0].status == AreaObjectSelectionStatus::hit && hits[0].kind == nw::ObjectType::item) {
            item = hits[0].object;
        }
    }
    if (item == hovered_area_item_) { return item; }
    clear_area_item_hover();
    if (item.type == nw::ObjectType::invalid) { return nw::ObjectHandle{}; }

    // Item models are dynamic records: existing draw collection reads their
    // material bindings each frame. Shared assets and static caches stay intact.
    if (scene_->runtime_update_indices_dirty) {
        scene_->rebuild_runtime_update_indices();
    }
    const auto& rows = scene_->area_object_model_indices;
    auto row = std::lower_bound(rows.begin(), rows.end(), item,
        [](const AreaObjectModelIndexEntry& entry, nw::ObjectHandle object) {
            return entry.object < object;
        });
    for (; row != rows.end() && row->object == item; ++row) {
        auto* instance = scene_->static_model_instance(row->model_index);
        if (!instance || row->model_index >= scene_->static_models.size()
            || !scene_->static_models[row->model_index]) { continue; }
        const auto& materials = scene_->static_models[row->model_index]->materials;
        ItemHoverModel model{.instance = scene_->static_model_instance_handles[row->model_index]};
        model.previous = instance->material_override_handles;
        model.highlighted.reserve(materials.size());
        for (size_t index = 0; index < materials.size(); ++index) {
            const auto* previous = index < model.previous.size()
                ? scene_->material_overrides.get(model.previous[index])
                : nullptr;
            auto material = previous ? previous->material : materials[index];
            material.emissive = {0.16f, 0.45f, 0.84f};
            material.emissive_index = preview_resources_->fallback_albedo_index();
            model.highlighted.push_back(scene_->material_overrides.create({.material = material}));
        }
        instance->material_override_handles = model.highlighted;
        item_hover_models_.push_back(std::move(model));
    }
    if (!item_hover_models_.empty()) { hovered_area_item_ = item; }
    return hovered_area_item_;
}

void ViewerSession::clear_area_item_hover() noexcept
{
    if (scene_) {
        for (auto& model : item_hover_models_) {
            auto* instance = scene_->model_instances.get(model.instance);
            if (instance && instance->material_override_handles == model.highlighted) {
                instance->material_override_handles = std::move(model.previous);
            } else {
                // A removed/replaced instance cannot retain its saved overrides.
                for (const auto handle : model.previous) {
                    scene_->material_overrides.destroy(handle);
                }
            }
            for (const auto handle : model.highlighted) {
                scene_->material_overrides.destroy(handle);
            }
        }
    }
    item_hover_models_.clear();
    hovered_area_item_ = nw::ObjectHandle{};
}

bool ViewerSession::set_area_object_selection(nw::ObjectHandle object) noexcept
{
    if (!area_object_selection_enabled_ || !scene_
        || scene_kind_ != ViewerSceneKind::area || !scene_->area_render_scene
        || !scene_->valid_object_identity(object)) {
        return false;
    }

    const auto handles = scene_->area_render_scene->object_handles();
    if (std::find(handles.begin(), handles.end(), object) != handles.end()) {
        active_area_selection_ = {};
        scene_->active_object = object;
        return true;
    }

    const auto debug_range_index = debug_shape_selection_index(*scene_, object);
    if (debug_range_index) {
        active_area_selection_ = {
            .record_index = *debug_range_index,
            .object = object,
            .source = AreaObjectSelectionSource::debug_shape,
            .status = AreaObjectSelectionStatus::hit,
        };
        scene_->active_object = object;
        return true;
    }

    if (scene_->external_object_identities
            ? std::ranges::find(scene_->area_objects, object) == scene_->area_objects.end()
            : !placed_object_belongs_to_area(object, scene_->root_object.id)) {
        return false;
    }

    // Some placed object kinds have no viewport geometry yet. They remain
    // inspectable from the area's object list, without fabricating selection
    // bounds for data the renderer does not have.
    active_area_selection_ = {};
    scene_->active_object = object;
    return true;
}

uint32_t ViewerSession::active_area_debug_subindex(
    nw::ObjectHandle object) const noexcept
{
    if (!scene_
        || active_area_selection_.status != AreaObjectSelectionStatus::hit
        || active_area_selection_.source != AreaObjectSelectionSource::debug_shape
        || active_area_selection_.object != object
        || active_area_selection_.record_index
            >= scene_->debug_shape_selection_ranges.size()) {
        return UINT32_MAX;
    }
    return scene_->debug_shape_selection_ranges[active_area_selection_.record_index]
        .subindex;
}

bool ViewerSession::focus_area_object_selection() noexcept
{
    if (!area_object_selection_enabled_ || !scene_
        || scene_kind_ != ViewerSceneKind::area || !scene_->area_render_scene
        || scene_->active_object.type == nw::ObjectType::invalid) {
        return false;
    }

    const nw::ObjectHandle object = scene_->active_object;
    const auto& records = *scene_->area_render_scene;
    const auto object_bounds = collect_area_object_bounds(
        object,
        records.bounds(),
        records.flags(),
        records.kinds(),
        records.object_handles());

    std::optional<nw::render::Bounds> bounds;
    if (object_bounds.status == AreaObjectBoundsStatus::found) {
        bounds = object_bounds.bounds;
    } else if (const auto debug_range_index = debug_shape_selection_index(*scene_, object)) {
        bounds = scene_->debug_shape_selection_ranges[*debug_range_index].bounds;
    } else if (!scene_->external_object_identities) {
        const auto* spatial = nw::kernel::objects().components().find_spatial(object);
        if (spatial && spatial->area == scene_->root_object.id) {
            bounds = nw::render::Bounds{.min = spatial->position, .max = spatial->position};
        }
    }

    if (!bounds) {
        return false;
    }

    return camera_.focus_on(*bounds);
}

std::optional<glm::vec3> ViewerSession::area_surface_point(
    float pixel_x, float pixel_y, ViewerViewport viewport)
{
    if (!scene_ || scene_kind_ != ViewerSceneKind::area || !scene_->area_render_scene) {
        return std::nullopt;
    }

    const auto ray = viewport_ray(pixel_x, pixel_y, viewport);
    if (!ray) {
        return std::nullopt;
    }
    const auto hit = scene_->area_render_scene->trace_surface(
        *ray, area_camera_occlusion_frame_.active_model_fade_amounts());
    return hit.status == AreaSurfaceHitStatus::hit
        ? std::optional<glm::vec3>{hit.position}
        : std::nullopt;
}

std::optional<ViewerRay> ViewerSession::viewport_ray(
    float pixel_x, float pixel_y, ViewerViewport viewport)
{
    if (!scene_ || scene_kind_ != ViewerSceneKind::area) return std::nullopt;
    update_viewport(viewport);
    return viewer_ray_from_viewport(camera_, pixel_x, pixel_y, viewport);
}

AreaObjectSpatialUpdateStats ViewerSession::update_area_object_spatial_states(
    std::span<const nw::ObjectSpatialState> spatial_states)
{
    if (!scene_ || scene_kind_ != ViewerSceneKind::area || !scene_->area_render_scene) {
        return {};
    }
    return viewer::update_area_object_spatial_states(*scene_, spatial_states);
}

AreaCreatureAnimationStats ViewerSession::update_area_creature_animations(
    std::span<const AreaCreatureAnimationInput> inputs)
{
    if (!scene_ || scene_kind_ != ViewerSceneKind::area || !scene_->area_render_scene) {
        return {
            .input_count = static_cast<uint32_t>(
                std::min<size_t>(inputs.size(), std::numeric_limits<uint32_t>::max())),
            .rejected_input_count = static_cast<uint32_t>(
                std::min<size_t>(inputs.size(), std::numeric_limits<uint32_t>::max())),
        };
    }
    return viewer::update_area_creature_animations(*scene_, inputs);
}

AreaDoorAnimationStats ViewerSession::begin_area_door_animation_lease(
    std::span<const AreaDoorAnimationInput> inputs,
    AreaDoorAnimationLease& lease)
{
    if (!scene_ || scene_kind_ != ViewerSceneKind::area || !scene_->area_render_scene) {
        return {
            .input_count = static_cast<uint32_t>(
                std::min<size_t>(inputs.size(), std::numeric_limits<uint32_t>::max())),
            .rejected_input_count = static_cast<uint32_t>(
                std::min<size_t>(inputs.size(), std::numeric_limits<uint32_t>::max())),
        };
    }
    return viewer::begin_area_door_animation_lease(*scene_, inputs, lease);
}

AreaDoorAnimationStats ViewerSession::update_area_door_animations(
    std::span<const AreaDoorAnimationInput> inputs)
{
    if (!scene_ || scene_kind_ != ViewerSceneKind::area || !scene_->area_render_scene) {
        return {
            .input_count = static_cast<uint32_t>(
                std::min<size_t>(inputs.size(), std::numeric_limits<uint32_t>::max())),
            .rejected_input_count = static_cast<uint32_t>(
                std::min<size_t>(inputs.size(), std::numeric_limits<uint32_t>::max())),
        };
    }
    return viewer::update_area_door_animations(*scene_, inputs);
}

bool ViewerSession::restore_area_door_animation_lease(
    AreaDoorAnimationLease& lease) noexcept
{
    if (!lease.active) return true;
    if (!scene_ || scene_kind_ != ViewerSceneKind::area || !scene_->area_render_scene) {
        lease.rows.clear();
        lease.active = false;
        return false;
    }
    return viewer::restore_area_door_animation_lease(*scene_, lease);
}

AreaObjectPreviewAppendResult ViewerSession::append_area_object_previews(
    std::span<const nw::ObjectHandle> objects, float opacity)
{
    if (!preview_resources_ || !scene_ || scene_->external_object_identities || scene_kind_ != ViewerSceneKind::area) {
        return {
            .status = AreaObjectPreviewAppendStatus::invalid_input,
            .diagnostic = "Viewer session does not contain a live area scene",
        };
    }
    return viewer::append_area_object_previews(
        *scene_, *preview_resources_, objects, opacity, preview_scene_load_options_);
}

AreaTransientVisualResult ViewerSession::update_area_tile_previews(
    std::span<const AreaTilePreviewRow> rows,
    AreaTilePreviewLease& lease)
{
    if (!preview_resources_ || !scene_ || scene_->external_object_identities
        || scene_kind_ != ViewerSceneKind::area) {
        return {
            .status = AreaTransientVisualStatus::invalid_input,
            .diagnostic = "Viewer session does not contain a live area scene",
        };
    }
    return viewer::update_area_tile_previews(
        *scene_, *preview_resources_, rows, lease);
}

AreaTransientVisualResult ViewerSession::update_area_tile_previews(
    const AreaTilePreviewSource& source,
    std::span<const AreaTilePreviewRow> rows, AreaTilePreviewLease& lease)
{
    if (!preview_resources_ || !scene_ || scene_kind_ != ViewerSceneKind::area) {
        return {.status = AreaTransientVisualStatus::invalid_input, .diagnostic = "Viewer session does not contain an area scene"};
    }
    return viewer::update_area_tile_previews(*scene_, *preview_resources_, source, rows, lease);
}

AreaTransientVisualResult ViewerSession::restore_area_tile_previews(
    AreaTilePreviewLease& lease)
{
    if (!scene_ || scene_kind_ != ViewerSceneKind::area) {
        return {
            .status = AreaTransientVisualStatus::invalid_input,
            .diagnostic = "Viewer session does not contain a live area scene",
        };
    }
    return viewer::restore_area_tile_previews(*scene_, lease);
}

AreaTransientVisualResult ViewerSession::append_area_transient_visuals(
    std::span<const nw::ObjectHandle> objects)
{
    if (!preview_resources_ || !scene_ || scene_->external_object_identities || scene_kind_ != ViewerSceneKind::area) {
        return {
            .status = AreaTransientVisualStatus::invalid_input,
            .diagnostic = "Viewer session does not contain a live area scene",
        };
    }
    return viewer::append_area_transient_visuals(
        *scene_, *preview_resources_, objects, preview_scene_load_options_);
}

AreaTransientVisualResult ViewerSession::remove_area_transient_visuals(
    std::span<const nw::ObjectHandle> objects)
{
    if (!scene_ || scene_kind_ != ViewerSceneKind::area) {
        return {
            .status = AreaTransientVisualStatus::invalid_input,
            .diagnostic = "Viewer session does not contain a live area scene",
        };
    }
    clear_area_item_hover();
    return viewer::remove_area_transient_visuals(*scene_, objects);
}

ObjectVisualRefreshResult ViewerSession::replace_area_transient_visuals(
    std::span<const nw::ObjectHandle> removed,
    std::span<const nw::ObjectHandle> added, nw::ObjectHandle source_area)
{
    if (!preview_resources_ || !scene_ || scene_->external_object_identities || scene_kind_ != ViewerSceneKind::area) {
        return {.status = ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = "Viewer session does not contain a live area scene"};
    }
    clear_area_item_hover();
    wait_for_preview_resources_idle(preview_resources_);
    return viewer::replace_area_object_visuals(*scene_, *preview_resources_,
        removed, added, preview_scene_load_options_, source_area);
}

bool ViewerSession::clear_area_object_selection() noexcept
{
    if (scene_kind_ != ViewerSceneKind::area || !scene_) {
        return false;
    }
    const bool has_object_selection = scene_->active_object.type != nw::ObjectType::invalid;
    const bool has_render_selection = active_area_selection_.status == AreaObjectSelectionStatus::hit;
    if (!has_object_selection && !has_render_selection) {
        return false;
    }
    active_area_selection_ = {};
    scene_->active_object = nw::ObjectHandle{};
    return true;
}

bool ViewerSession::set_transient_debug_geometry(
    std::span<const DebugShapeVertex> vertices,
    std::span<const uint32_t> indices,
    bool depth_test)
{
    if (vertices.empty() != indices.empty()
        || vertices.size() > std::numeric_limits<uint32_t>::max()
        || indices.size() > std::numeric_limits<uint32_t>::max()
        || std::any_of(indices.begin(), indices.end(), [vertex_count = vertices.size()](uint32_t index) {
               return index >= vertex_count;
           })) {
        return false;
    }
    transient_debug_shape_vertices_.assign(vertices.begin(), vertices.end());
    transient_debug_shape_indices_.assign(indices.begin(), indices.end());
    transient_debug_shape_depth_test_ = depth_test;
    ++transient_debug_shape_revision_;
    return true;
}

void ViewerSession::clear_transient_debug_geometry() noexcept
{
    if (!transient_debug_shape_vertices_.empty()
        || !transient_debug_shape_indices_.empty()) {
        ++transient_debug_shape_revision_;
    }
    transient_debug_shape_vertices_.clear();
    transient_debug_shape_indices_.clear();
    transient_debug_shape_depth_test_ = true;
}

bool ViewerSession::set_tile_grid_debug_geometry(
    std::span<const AreaTileGridVertex> vertices,
    std::span<const uint32_t> indices)
{
    if (vertices.empty() != indices.empty()
        || vertices.size() > std::numeric_limits<uint32_t>::max()
        || indices.size() > std::numeric_limits<uint32_t>::max()
        || std::any_of(indices.begin(), indices.end(),
            [vertex_count = vertices.size()](uint32_t index) {
                return index >= vertex_count;
            })) {
        return false;
    }
    tile_grid_debug_shape_vertices_.assign(
        vertices.begin(), vertices.end());
    tile_grid_debug_shape_indices_.assign(indices.begin(), indices.end());
    ++tile_grid_debug_shape_revision_;
    return true;
}

void ViewerSession::clear_tile_grid_debug_geometry() noexcept
{
    if (!tile_grid_debug_shape_vertices_.empty()
        || !tile_grid_debug_shape_indices_.empty()) {
        ++tile_grid_debug_shape_revision_;
    }
    tile_grid_debug_shape_vertices_.clear();
    tile_grid_debug_shape_indices_.clear();
}

void ViewerSession::clear()
{
    ++scene_generation_;
    if (scene_) {
        wait_for_preview_resources_idle(preview_resources_);
    }
    clear_area_item_hover();
    scene_.reset();
    active_area_selection_ = {};
    forward_plus_frame_.clear();
    area_frame_.clear();
    prepared_model_draws_.clear();
    prepared_model_surfaces_.clear();
    silhouette_world_draws_.clear();
    silhouette_actor_draws_.clear();
    set_area_hover_outline(nw::ObjectHandle{});
    area_containers_.clear();
    area_remains_.clear();
    open_containers_.clear();
    container_transitions_.clear();
    outlined_item_draws_.clear();
    outlined_actor_draws_.clear();
    clear_transient_debug_geometry();
    clear_tile_grid_debug_geometry();
    clear_area_visibility_mask();
    clear_camera_occlusion();
    scene_kind_ = ViewerSceneKind::none;
    loaded_source_.clear();
    scene_time_seconds_ = 0.0f;
    weather_time_.reset();
    area_weather_frame_ = {};
    area_day_night_elapsed_seconds_ = 0.0f;
}

void ViewerSession::tick(int32_t dt_ms)
{
    const auto tick_start = Clock::now();
    if (dt_ms < 0) {
        dt_ms = 0;
    }

    camera_.update(static_cast<float>(dt_ms) * 0.001f);
    pending_camera_occlusion_dt_seconds_ = std::min(
        pending_camera_occlusion_dt_seconds_ + static_cast<float>(dt_ms) * 0.001f, 0.25f);
    if (playing_ && scene_) {
        const float dt = static_cast<float>(dt_ms) * 0.001f;
        scene_time_seconds_ += dt;
        if (area_day_night_autoplay_ && supports_area_day_night_cycle(*scene_)) {
            set_area_day_night_elapsed_seconds(area_day_night_elapsed_seconds_ + dt, true);
        }
        advance_render_model_animation_times(*scene_, dt);
        if (!container_transitions_.empty() && !update_area_door_animations(container_transitions_).playing_transition_count) {
            container_transitions_.clear();
        }
        scene_->update(dt_ms);
    }
    last_tick_seconds_ = elapsed_seconds(tick_start, Clock::now());
}

void ViewerSession::render(nw::gfx::CommandList* command_list, ViewerViewport viewport)
{
    if (!preview_resources_ || !scene_ || !command_list || !viewport.valid()) {
        last_frame_stats_ = {};
        return;
    }

    const auto pre_render_start = Clock::now();
    ViewerFrameStats frame_stats{};
    frame_stats.tick_seconds = last_tick_seconds_;
    if (nw::gfx::get_completed_gpu_timer_results(preview_resources_->context(), completed_gpu_timer_results_)) {
        for (const auto& result : completed_gpu_timer_results_) {
            apply_gpu_timer_result(frame_stats, result);
        }
    }
    frame_stats.model_count = saturating_count(scene_->static_models.size());
    frame_stats.particle_system_count = saturating_count(scene_->particles.size());
    frame_stats.prepared_render_model_draws_enabled = true;
    const bool area_directional_shadows
        = scene_kind_ != ViewerSceneKind::area
        || !area_lights_enabled_
        || area_directional_shadows_enabled(*scene_);
    const bool shadows_enabled = viewer_shadows_enabled()
        && (area_shadows_enabled_ || scene_kind_ != ViewerSceneKind::area)
        && area_directional_shadows;
    const bool validate_prepared_model_draws_this_frame = viewer_prepared_model_draw_validation_enabled();
    const bool collect_prepared_model_surfaces_for_shadows = shadows_enabled
        && scene_kind_ != ViewerSceneKind::area;
    const bool collect_all_prepared_model_draws_this_frame = validate_prepared_model_draws_this_frame
        || collect_prepared_model_surfaces_for_shadows;
    const bool collect_area_visible_prepared_model_draws = scene_kind_ == ViewerSceneKind::area
        && scene_->area_render_scene;

    frame_stats.render_model_animation_sample_stats = sample_render_model_animations(
        render_model_animation_samples_, *scene_);
    animated_root_model_indices_.clear();
    animated_root_model_indices_.reserve(render_model_animation_samples_.size());
    for (const auto& sample : render_model_animation_samples_) {
        if (!sample.updated || !sample.instance || !sample.instance->animation.enabled) {
            continue;
        }
        const uint32_t model_index = sample.instance->render_model_index;
        if (model_index >= scene_->static_model_attachment_binding_indices.size()
            || scene_->static_model_attachment_binding_indices[model_index]
                != kInvalidSceneModelAttachmentBindingIndex) {
            continue;
        }
        animated_root_model_indices_.push_back(model_index);
    }
    if (!animated_root_model_indices_.empty()) {
        frame_stats.runtime_sync_stats = sync_model_instance_runtime_state(
            *scene_, animated_root_model_indices_);
        // Animation moves model-bound light payloads without changing the
        // area renderer's stable dynamic-light membership.
        refresh_scene_dynamic_local_light_render_data(
            *scene_, scene_->runtime_sync_model_scratch);
    }

    update_cast_particles(*scene_, scene_->particles, cast_frame_lights_);

    const auto apply_prepared_model_draw_stats = [&]() {
        if (frame_stats.prepared_render_model_draws_enabled) {
            frame_stats.prepared_render_model_draw_count = prepared_model_draws_.common.stats.render_model_draw_count;
        }
        frame_stats.prepared_model_draw_material_fallback_count = prepared_model_draws_.common.stats.material_fallback_draw_count;
        frame_stats.prepared_model_draw_render_model_material_fallback_count = prepared_model_draws_.common.stats.render_model_material_fallback_draw_count;
        frame_stats.prepared_model_surface_stats_enabled = true;
        frame_stats.prepared_model_surface_stats = prepared_model_surfaces_.stats;
        frame_stats.prepared_render_model_skin_table_stats = prepared_model_surfaces_.render_model_skins.stats;
        if (validate_prepared_model_draws_this_frame) {
            frame_stats.prepared_model_surface_material_bindings = nw::render::validate_prepared_model_surface_material_bindings(
                prepared_model_surfaces_.draws,
                prepared_model_draws_.common,
                prepared_model_draws_.ranges);
        } else {
            frame_stats.prepared_model_surface_material_bindings = prepared_model_surfaces_.material_bindings;
        }
    };

    if (!collect_area_visible_prepared_model_draws) {
        if (collect_all_prepared_model_draws_this_frame) {
            collect_prepared_model_surface_draws(prepared_model_draws_, prepared_model_surfaces_, *scene_);
        } else {
            collect_prepared_model_surface_draws(
                prepared_model_draws_,
                prepared_model_surfaces_,
                *scene_,
                std::span<const nw::render::ModelInstanceHandle>{scene_->static_model_instance_handles});
        }
        apply_prepared_model_draw_stats();
    } else {
        prepared_model_draws_.clear();
        prepared_model_surfaces_.clear();
    }
    if (validate_prepared_model_draws_this_frame && !collect_area_visible_prepared_model_draws) {
        frame_stats.prepared_model_draw_validation_enabled = true;
        frame_stats.prepared_model_draw_validation = validate_prepared_model_draws(*scene_, prepared_model_draws_);
    }
    if (scene_->area_render_scene) {
        const auto& cache_stats = scene_->area_render_scene->stats();
        frame_stats.area_cache_record_count = cache_stats.record_count;
        frame_stats.area_cache_static_record_count = cache_stats.static_record_count;
        frame_stats.area_cache_dynamic_record_count = cache_stats.dynamic_record_count;
        frame_stats.area_cache_opaque_record_count = cache_stats.opaque_cutout_record_count;
        frame_stats.area_cache_water_record_count = cache_stats.water_record_count;
        frame_stats.area_cache_transparent_record_count = cache_stats.transparent_record_count;
        frame_stats.area_cache_shadow_caster_record_count = cache_stats.shadow_caster_record_count;
        frame_stats.area_cache_prepared_draw_count = cache_stats.prepared_draw_count;
        frame_stats.area_cache_light_index_count = cache_stats.light_index_count;
        frame_stats.area_cache_local_light_count = cache_stats.local_light_count;
        frame_stats.area_cache_max_light_indices_per_record = cache_stats.max_light_indices_per_record;
        frame_stats.area_cache_chunk_light_index_count = cache_stats.chunk_light_index_count;
        frame_stats.area_cache_max_light_indices_per_chunk = cache_stats.max_light_indices_per_chunk;
        frame_stats.area_cache_chunk_count = cache_stats.chunk_count;
        frame_stats.area_cache_nonempty_chunk_count = cache_stats.nonempty_chunk_count;
        frame_stats.area_cache_max_records_per_chunk = cache_stats.max_records_per_chunk;
    }
    const bool local_lights_enabled = scene_forward_plus_lights_enabled(scene_kind_, area_lights_enabled_, forward_plus_policy_);
    if (local_lights_enabled) {
        frame_stats.local_light_count = saturating_count(scene_->local_lights.size() + cast_frame_lights_.size());
        frame_stats.local_light_authored_model_count = saturating_count(cast_frame_lights_.size());
        for (const auto& light : cast_frame_lights_) {
            ++frame_stats.local_light_colored_count;
            frame_stats.local_light_color_max = std::max({frame_stats.local_light_color_max, light.color.x, light.color.y, light.color.z});
            frame_stats.local_light_intensity_max = std::max(frame_stats.local_light_intensity_max, light.intensity);
        }
        for (const auto& light : scene_->local_lights) {
            if (light.source == SceneLocalLightSource::tile_model) {
                ++frame_stats.local_light_tile_model_count;
            } else if (light.source == SceneLocalLightSource::placeable_table) {
                ++frame_stats.local_light_placeable_table_count;
            } else {
                ++frame_stats.local_light_authored_model_count;
            }
            const float color_max = std::max(light.color.x, std::max(light.color.y, light.color.z));
            frame_stats.local_light_color_max = std::max(frame_stats.local_light_color_max, color_max);
            frame_stats.local_light_intensity_max = std::max(frame_stats.local_light_intensity_max, light.intensity);
            if (color_max > 1.0e-4f) {
                ++frame_stats.local_light_colored_count;
            }
        }
    }
    const auto render_start = Clock::now();
    const ScopedGpuTimer scene_gpu_timer{gpu_scene_timing_enabled_ ? command_list : nullptr, kGpuTimerScene};
    frame_stats.pre_render_seconds = elapsed_seconds(pre_render_start, render_start);
    const auto command_stats_sample = [&]() {
        nw::gfx::CommandStats stats{};
        nw::gfx::get_command_stats(command_list, stats);
        return stats;
    };
    const auto render_command_stats_start = command_stats_sample();

    update_viewport(viewport);
    auto render_context = make_render_context();
    const auto area_prepare_start = Clock::now();
    AreaRenderScene* area_render_scene = nullptr;
    AreaRenderFrame* area_render_frame = nullptr;
    if (scene_kind_ == ViewerSceneKind::area && scene_->area_render_scene) {
        area_render_scene = scene_->area_render_scene.get();
        if (area_visibility_radius_tiles_ >= 0) {
            area_visibility_mask_visible_chunk_count_ = rebuild_area_visibility_mask(
                *area_render_scene,
                AreaVisibilityMaskOptions{
                    .camera_position = camera_.get_position(),
                    .camera_target = camera_.get_target(),
                    .radius_tiles = area_visibility_radius_tiles_,
                    .half_angle_degrees = area_visibility_half_angle_degrees_,
                    .mode = area_visibility_mask_mode_,
                },
                area_visibility_mask_);
            area_visibility_mask_enabled_ = area_visibility_mask_visible_chunk_count_ > 0;
        }
        area_render_scene->refresh_runtime_records(*scene_);
        AreaRenderCullContext area_cull{};
        area_cull.enabled = true;
        area_cull.view_projection = render_context.projection * render_context.view;
        if (area_visibility_mask_enabled_
            && area_visibility_mask_.size() >= scene_->area_render_scene->stats().chunk_count) {
            area_cull.chunk_visibility_enabled = true;
            area_cull.visible_chunk_mask = area_visibility_mask_;
        }
        prepare_area_frame(*area_render_scene, area_frame_, area_cull);
        area_render_frame = &area_frame_;
        const auto& area_frame_stats = area_frame_.stats();
        frame_stats.area_frame_visible_record_count = area_frame_stats.visible_record_count;
        frame_stats.area_frame_visible_static_record_count = area_frame_stats.visible_static_record_count;
        frame_stats.area_frame_visible_dynamic_record_count = area_frame_stats.visible_dynamic_record_count;
        frame_stats.area_frame_visible_chunk_count = area_frame_stats.visible_chunk_count;
        frame_stats.area_frame_culled_record_count = area_frame_stats.culled_record_count;
        frame_stats.area_frame_culled_chunk_count = area_frame_stats.culled_chunk_count;
        frame_stats.area_frame_visibility_culled_record_count = area_frame_stats.visibility_culled_record_count;
        frame_stats.area_frame_visibility_culled_chunk_count = area_frame_stats.visibility_culled_chunk_count;
        frame_stats.area_frame_opaque_record_count = area_frame_stats.opaque_cutout_record_count;
        frame_stats.area_frame_water_record_count = area_frame_stats.water_record_count;
        frame_stats.area_frame_transparent_record_count = area_frame_stats.transparent_record_count;
        frame_stats.area_frame_shadow_caster_record_count = area_frame_stats.shadow_caster_record_count;
        frame_stats.area_frame_visible_prepared_surface_count = area_frame_stats.visible_prepared_surface_count;
        frame_stats.area_frame_visible_light_count = area_frame_stats.visible_light_count;
        frame_stats.area_frame_uses_cached_draw_lists = area_frame_stats.uses_cached_draw_lists;
        frame_stats.area_prepare_seconds = elapsed_seconds(area_prepare_start, Clock::now());
        if (collect_area_visible_prepared_model_draws) {
            const auto visible_render_model_handles
                = area_render_frame
                      ->visible_dynamic_render_model_instance_handles();
            collect_prepared_model_surface_draws(
                prepared_model_draws_,
                prepared_model_surfaces_,
                *scene_,
                visible_render_model_handles);
            apply_prepared_model_draw_stats();
            const auto& cached_draws
                = area_render_scene->prepared_model_draw_list();
            const auto& cached_surfaces
                = area_render_scene->prepared_model_surface_draws();
            add_saturating(
                frame_stats.prepared_render_model_draw_count,
                cached_draws.stats.render_model_draw_count);
            add_saturating(
                frame_stats.prepared_model_draw_material_fallback_count,
                cached_draws.stats.material_fallback_draw_count);
            add_saturating(
                frame_stats
                    .prepared_model_draw_render_model_material_fallback_count,
                cached_draws.stats
                    .render_model_material_fallback_draw_count);
            add_prepared_surface_draw_stats(
                frame_stats.prepared_model_surface_stats,
                cached_surfaces.stats);
            add_prepared_surface_material_binding_stats(
                frame_stats.prepared_model_surface_material_bindings,
                area_render_scene
                    ->prepared_surface_material_bindings());
            if (validate_prepared_model_draws_this_frame) {
                frame_stats.prepared_model_draw_validation_enabled = true;
                frame_stats.prepared_model_draw_validation = validate_prepared_model_draws(
                    *scene_,
                    prepared_model_draws_,
                    visible_render_model_handles);
            }
        }
        accumulate_area_selected_light_stats(
            frame_stats, *area_render_scene, *area_render_frame,
            render_context.local_lights);
        if (camera_occlusion_config_.enabled) {
            const float occlusion_dt = pending_camera_occlusion_dt_seconds_;
            pending_camera_occlusion_dt_seconds_ = 0.0f;
            render_context.camera_occlusion = update_area_camera_occlusion_frame(
                area_camera_occlusion_frame_,
                camera_occlusion_config_,
                render_context.camera_position,
                *area_render_scene,
                *scene_,
                occlusion_dt);
        } else {
            area_camera_occlusion_frame_.clear();
            pending_camera_occlusion_dt_seconds_ = 0.0f;
        }
    }
    auto& render_service = nw::render::render_service();
    // Select shadow-casting local lights and assign atlas slots before Forward+
    // packing so each ForwardPlusLightGpu carries its shadow slot in params.z.
    const bool local_shadows_enabled = local_lights_enabled
        && local_shadows_enabled_
        && viewer_shadows_enabled()
        && viewer_local_shadows_enabled()
        && (area_shadows_enabled_ || scene_kind_ != ViewerSceneKind::area);
    if (local_shadows_enabled && !scene_->render_local_lights.empty()) {
        // Score all area local lights by distance to the camera focus rather than
        // camera-frustum-culled chunks so nearby torch/lantern shadows do not pop
        // off when distant chunks enter or leave view.
        render_context.local_shadows = resolve_local_shadows(
            scene_->render_local_lights, std::nullopt, render_context.camera_target);
    }
    if (local_lights_enabled && (!render_context.local_lights.empty() || !cast_frame_lights_.empty())) {
        ForwardPlusRenderPolicy forward_plus_policy = resolve_scene_forward_plus_policy(forward_plus_policy_, scene_kind_, area_render_frame);
        ForwardPlusRenderResult forward_plus_result{};
        auto& forward_plus_renderer = render_service.forward_plus_renderer();
        const auto apply_forward_plus_stats = [&](const auto& result) {
            const auto& forward_stats = render_context.forward_plus.stats;
            frame_stats.forward_plus_prepared = result.prepared;
            frame_stats.forward_plus_active = render_context.forward_plus.enabled;
            frame_stats.forward_plus_empty = forward_stats.light_count == 0;
            frame_stats.forward_plus_gpu_culling = result.gpu_culling;
            frame_stats.forward_plus_prepare_seconds = result.prepare_seconds;
            frame_stats.forward_plus_light_cull_seconds = forward_stats.light_cull_seconds;
            frame_stats.forward_plus_cluster_header_seconds = forward_stats.cluster_header_seconds;
            frame_stats.forward_plus_cluster_index_seconds = forward_stats.cluster_index_seconds;
            frame_stats.forward_plus_upload_seconds = result.upload_seconds;
            frame_stats.forward_plus_light_count = forward_stats.light_count;
            frame_stats.forward_plus_cluster_count = forward_stats.cluster_count;
            frame_stats.forward_plus_active_cluster_count = forward_stats.active_cluster_count;
            frame_stats.forward_plus_cluster_light_index_count = forward_stats.cluster_light_index_count;
            frame_stats.forward_plus_cluster_light_index_capacity = forward_stats.cluster_light_index_capacity;
            frame_stats.forward_plus_max_lights_per_cluster = forward_stats.max_lights_per_cluster;
            frame_stats.forward_plus_overflow_cluster_count = forward_stats.overflow_cluster_count;
            frame_stats.forward_plus_overflow_light_count = forward_stats.overflow_light_count;
            frame_stats.forward_plus_upload_bytes = forward_stats.upload_bytes;
            frame_stats.forward_plus_tile_size = render_context.forward_plus.tile_size;
            frame_stats.forward_plus_depth_slices = render_context.forward_plus.cluster_dimensions.z;
        };
        const bool use_filtered_lights = scene_kind_ == ViewerSceneKind::area
            && area_render_frame
            && area_render_frame->uses_filtered_light_indices();
        std::optional<std::span<const uint32_t>> light_indices = use_filtered_lights
            ? std::optional<std::span<const uint32_t>>{area_render_frame->visible_light_indices()}
            : std::nullopt;
        // Only a lit cast needs a merged list. Leave the area light indices,
        // shadow slots and culling cache intact across spell stages.
        if (!cast_frame_lights_.empty()) {
            const auto area = render_context.local_lights;
            if (light_indices) {
                for (const auto index : *light_indices) {
                    if (index < area.size()) { cast_frame_lights_.push_back(area[index]); }
                }
                light_indices.reset();
            } else {
                cast_frame_lights_.insert(cast_frame_lights_.end(), area.begin(), area.end());
            }
            render_context.local_lights = cast_frame_lights_;
        }
        forward_plus_result = forward_plus_renderer.prepare_render_context(
            forward_plus_frame_,
            command_list,
            render_context,
            viewport.x,
            viewport.y,
            viewport.width,
            viewport.height,
            forward_plus_policy,
            light_indices);
        apply_forward_plus_stats(forward_plus_result);
    } else {
        forward_plus_frame_.clear();
        render_context.forward_plus = {};
    }
    // Screen-space outlines use the viewport even in scenes without local lights.
    render_context.forward_plus.viewport = glm::vec4{viewport.x, viewport.y, viewport.width, viewport.height};
    auto render_model_ctx = render_service.model_render_context();
    const auto setup_end = Clock::now();
    frame_stats.setup_seconds = elapsed_seconds(render_start, setup_end);

    if (shadows_enabled) {
        const auto shadow_command_stats_start = command_stats_sample();
        const auto shadow_start = Clock::now();
        const uint32_t shadow_resolution = viewer_shadow_map_resolution();
        const uint32_t shadow_cascade_count = viewer_shadow_cascade_count();
        const Bounds shadow_bounds = shadow_bounds_for_scene(*scene_, scene_kind_, area_render_frame);
        render_context.shadow = resolve_scene_shadow(
            render_context, shadow_bounds, shadow_resolution, shadow_cascade_count);
        render_context.shadow.debug_mode = shadow_debug_mode_;
        ShadowRenderStats shadow_stats{};
        bool shadow_rendered = false;
        {
            const ScopedGpuTimer gpu_timer{command_list, kGpuTimerShadow};
            shadow_rendered = render_scene_shadow_maps(
                render_service, render_model_ctx,
                command_list, *scene_, render_context.shadow, shadow_resolution, &shadow_stats,
                area_render_scene ? &area_frame_ : nullptr,
                &prepared_model_draws_,
                &prepared_model_surfaces_);
        }
        const auto shadow_end = Clock::now();
        frame_stats.shadow_command_stats = command_stats_delta(command_stats_sample(), shadow_command_stats_start);
        frame_stats.shadow_seconds = elapsed_seconds(shadow_start, shadow_end);
        frame_stats.shadows_rendered = shadow_rendered && render_context.shadow.enabled;
        frame_stats.shadow_cascade_count = shadow_stats.cascade_count;
        frame_stats.shadow_resolution = shadow_resolution;
        frame_stats.shadow_caster_model_count = shadow_stats.caster_model_count;
        frame_stats.shadow_no_caster_model_count = shadow_stats.no_caster_model_count;
        frame_stats.shadow_submitted_model_count = shadow_stats.submitted_model_count;
        frame_stats.shadow_culled_model_count = shadow_stats.culled_model_count;
        frame_stats.shadow_prepared_surface_shadow_range_count = shadow_stats.prepared_surface_shadow_range_count;
        frame_stats.shadow_prepared_surface_invalid_range_count = shadow_stats.prepared_surface_invalid_range_count;
        frame_stats.shadow_static_batch_count = shadow_stats.static_batch_count;
        frame_stats.shadow_static_batched_model_count = shadow_stats.static_batched_model_count;
        frame_stats.shadow_static_batch_draw_count = shadow_stats.static_batch_draw_count;
    }

    if (local_shadows_enabled && render_context.local_shadows.count > 0) {
        const auto local_shadow_command_stats_start = command_stats_sample();
        const auto local_shadow_start = Clock::now();
        LocalShadowRenderStats local_shadow_stats{};
        bool local_shadow_rendered = false;
        {
            const ScopedGpuTimer gpu_timer{command_list, kGpuTimerShadow};
            local_shadow_rendered = render_local_shadow_maps(
                render_service, render_model_ctx, command_list,
                *scene_, render_context.local_shadows, viewer_shadow_map_resolution(), &local_shadow_stats,
                area_render_scene ? &area_frame_ : nullptr,
                &prepared_model_draws_,
                &prepared_model_surfaces_);
        }
        const auto local_shadow_end = Clock::now();
        frame_stats.local_shadow_command_stats = command_stats_delta(command_stats_sample(), local_shadow_command_stats_start);
        frame_stats.local_shadow_seconds = elapsed_seconds(local_shadow_start, local_shadow_end);
        frame_stats.local_shadows_rendered = local_shadow_rendered && render_context.local_shadows.count > 0;
        frame_stats.local_shadow_caster_light_count = local_shadow_stats.caster_light_count;
        frame_stats.local_shadow_submitted_model_count = local_shadow_stats.submitted_model_count;
        frame_stats.local_shadow_culled_model_count = local_shadow_stats.culled_model_count;
        frame_stats.local_shadow_static_batch_count = local_shadow_stats.static_batch_count;
        frame_stats.local_shadow_static_batched_model_count = local_shadow_stats.static_batched_model_count;
        frame_stats.local_shadow_static_batch_draw_count = local_shadow_stats.static_batch_draw_count;
    }

    const auto active_model_fades = area_camera_occlusion_frame_.active_model_fade_amounts();
    const bool scene_has_water = viewer_water_enabled() && scene_->contains_water();
    const bool split_transparency = scene_has_water && area_render_scene && area_render_frame
        && area_render_frame->stats().water_record_count != 0
        && !area_render_scene->submerged_surface_indices().empty();
    const auto render_area_transparency = [&](std::span<const uint32_t> indices) {
        if (indices.empty()) {
            return;
        }
        const auto& surfaces = area_render_scene->prepared_model_surface_draws();
        PreviewPreparedModelSurfaceSubmissionStats stats{};
        stats.render_model = render_prepared_render_model_surface_draw_indices(
            render_model_ctx, command_list, *scene_, surfaces.draws, indices,
            render_context, nw::render::RenderPassSelection::transparent, area_render_frame,
            &surfaces.render_model_skins, &prepared_model_surfaces_.render_model_surface_packets,
            active_model_fades);
        add_prepared_surface_submission_stats(frame_stats, stats);
    };
    const auto render_scene_pass = [&](const nw::render::RenderContext& pass_context,
                                       nw::render::RenderPassSelection pass) {
        const std::span<const nw::render::PreparedModelSurfaceDraw> dynamic_surfaces{
            prepared_model_surfaces_.draws.data(),
            prepared_model_surfaces_.draws.size()};
        const auto* render_model_skin_table = &prepared_model_surfaces_.render_model_skins;
        PreviewPreparedModelSurfaceSubmissionStats submission_stats{};
        if (split_transparency && pass == nw::render::RenderPassSelection::transparent) {
            render_area_transparency(area_render_scene->remaining_transparent_surface_indices());
        } else if (area_render_scene && area_render_frame) {
            submission_stats.render_model = render_area_model_surface_draws(
                render_model_ctx, command_list, *scene_, *area_render_scene,
                *area_render_frame, pass_context, pass,
                &prepared_model_surfaces_.render_model_surface_packets,
                active_model_fades);
            add_prepared_surface_submission_stats(
                frame_stats, submission_stats);
        }
        submission_stats = {};
        submission_stats.render_model
            = render_prepared_render_model_surface_draws(
                render_model_ctx,
                command_list,
                *scene_,
                dynamic_surfaces,
                pass_context,
                pass,
                render_model_skin_table,
                &prepared_model_surfaces_.render_model_surface_packets,
                active_model_fades);
        add_prepared_surface_submission_stats(frame_stats, submission_stats);
    };

    nw::gfx::cmd_begin_render(command_list, {}, nw::gfx::RenderLoadOp::load);
    nw::gfx::cmd_set_viewport(command_list,
        static_cast<float>(viewport.x),
        static_cast<float>(viewport.y),
        static_cast<float>(viewport.width),
        static_cast<float>(viewport.height),
        0.0f,
        1.0f);
    nw::gfx::cmd_set_scissor(command_list, viewport.x, viewport.y, viewport.width, viewport.height);

    const auto opaque_command_stats_start = command_stats_sample();
    const auto opaque_start = Clock::now();
    {
        const ScopedGpuTimer gpu_timer{command_list, kGpuTimerOpaque};
        render_model_ctx = prepare_render_model_view(render_model_ctx, render_context);
        const bool silhouette_enabled = scene_kind_ == ViewerSceneKind::area
            && camera_occlusion_config_.enabled
            && camera_occlusion_config_.character_silhouette
            && area_camera_occlusion_frame_.occluded
            && camera_occlusion_config_.ignored_object != nw::ObjectHandle{}
            && !prepared_model_surfaces_.draws.empty();
        const bool outline_enabled = scene_kind_ == ViewerSceneKind::area
            && outlined_actor_.type == nw::ObjectType::creature;
        const bool items_enabled = scene_kind_ == ViewerSceneKind::area
            && (locate_items_ || outlined_item_ != ObjectHandle{});
        bool partitioned = false;
        if (silhouette_enabled || outline_enabled || items_enabled) {
            outlined_actor_draws_.clear();
            outlined_item_draws_.clear();
            silhouette_world_draws_.clear();
            silhouette_actor_draws_.clear();
            const nw::ObjectHandle actor = camera_occlusion_config_.ignored_object;
            const auto& model_info = scene_->static_area_model_info;
            for (const auto& draw : prepared_model_surfaces_.draws) {
                const auto owner = draw.instance_source_index < model_info.size()
                    ? model_info[draw.instance_source_index].object
                    : nw::ObjectHandle{};
                // Weapon parts can be transparent. Outline them here and let
                // the normal transparent pass draw their interiors later.
                if (items_enabled && (locate_items_ ? owner.type == nw::ObjectType::item || area_container(owner) : owner == outlined_item_)) {
                    outlined_item_draws_.push_back(draw);
                } else if (draw.material_mode != nw::render::MaterialMode::opaque
                    && draw.material_mode != nw::render::MaterialMode::cutout) {
                    continue;
                } else if (outline_enabled && owner == outlined_actor_) {
                    outlined_actor_draws_.push_back(draw);
                } else if (silhouette_enabled && owner == actor) {
                    silhouette_actor_draws_.push_back(draw);
                } else {
                    silhouette_world_draws_.push_back(draw);
                }
            }
            partitioned = !silhouette_actor_draws_.empty() || !outlined_actor_draws_.empty() || !outlined_item_draws_.empty();
        }

        const auto draw_sky = [&] {
            if (scene_->is_area && (scene_->area_flags & AreaFlags::interior) == AreaFlags::none) {
                render_service.fog_renderer().render_sky(command_list, render_context);
            }
        };
        if (partitioned) {
            const auto* render_model_skin_table = &prepared_model_surfaces_.render_model_skins;
            PreviewPreparedModelSurfaceSubmissionStats submission_stats{};
            if (area_render_scene && area_render_frame) {
                submission_stats.render_model = render_area_model_surface_draws(
                    render_model_ctx, command_list, *scene_, *area_render_scene,
                    *area_render_frame, render_context, nw::render::RenderPassSelection::opaque_cutout,
                    &prepared_model_surfaces_.render_model_surface_packets,
                    active_model_fades);
                add_prepared_surface_submission_stats(frame_stats, submission_stats);
            }
            using Pass = nw::render::RenderPassSelection;
            const auto submit = [&](const auto& draws, Pass pass) {
                if (draws.empty()) { return; }
                submission_stats = {};
                submission_stats.render_model = render_prepared_render_model_surface_draws(
                    render_model_ctx, command_list, *scene_, draws, render_context, pass,
                    render_model_skin_table, &prepared_model_surfaces_.render_model_surface_packets,
                    pass == Pass::opaque_cutout ? active_model_fades : std::span<const TileCutaway>{});
                add_prepared_surface_submission_stats(frame_stats, submission_stats);
            };
            submit(silhouette_world_draws_, Pass::opaque_cutout);
            // Depth-fail against the world, then write the controlled actor's depth.
            submit(silhouette_actor_draws_, Pass::silhouette);
            submit(silhouette_actor_draws_, Pass::opaque_cutout);
            // The sky fills untouched depth. Draw it before the outline,
            // which only writes color, so the edge survives at the horizon.
            draw_sky();
            // Test against world and player depth. Cover the inner pixels of
            // every expanded part together with the normal creature draw.
            if (!outlined_actor_draws_.empty()) {
                if (silhouette_enabled && outlined_actor_ == camera_occlusion_config_.ignored_object) {
                    submit(outlined_actor_draws_, Pass::silhouette);
                }
                const auto previous = render_model_ctx.outline_color;
                render_model_ctx.outline_color = hovered_hostile_
                    ? glm::vec4{1.f, 0.035f, 0.01f, 0.05f}
                    : glm::vec4{1.f, 0.96f, 0.84f, 0.038f};
                submit(outlined_actor_draws_, Pass::outline);
                submit(outlined_actor_draws_, Pass::opaque_cutout);
                render_model_ctx.outline_color = previous;
            }
            if (!outlined_item_draws_.empty()) {
                render_model_ctx.outline_color = {0.24f, 0.68f, 1.0f, 1.0f};
                submit(outlined_item_draws_, Pass::outline);
                submit(outlined_item_draws_, Pass::opaque_cutout);
            }
        } else {
            render_scene_pass(render_context, nw::render::RenderPassSelection::opaque_cutout);
            draw_sky();
        }
    }
    const auto opaque_end = Clock::now();
    frame_stats.opaque_command_stats = command_stats_delta(command_stats_sample(), opaque_command_stats_start);
    frame_stats.opaque_seconds = elapsed_seconds(opaque_start, opaque_end);
    frame_stats.main_pass_count += 1;
    if (scene_has_water) {
        const auto water_command_stats_start = command_stats_sample();
        const auto water_start = Clock::now();
        {
            const ScopedGpuTimer gpu_timer{command_list, kGpuTimerWater};
            if (split_transparency) {
                render_area_transparency(area_render_scene->submerged_surface_indices());
            }
            render_scene_pass(render_context, nw::render::RenderPassSelection::water);
        }
        const auto water_end = Clock::now();
        frame_stats.water_command_stats = command_stats_delta(command_stats_sample(), water_command_stats_start);
        frame_stats.water_seconds = elapsed_seconds(water_start, water_end);
        frame_stats.water_rendered = true;
        frame_stats.main_pass_count += 1;
    }
    const auto transparent_command_stats_start = command_stats_sample();
    const auto transparent_start = Clock::now();
    {
        const ScopedGpuTimer gpu_timer{command_list, kGpuTimerTransparent};
        render_scene_pass(render_context, nw::render::RenderPassSelection::transparent);
    }
    const auto transparent_end = Clock::now();
    frame_stats.transparent_command_stats = command_stats_delta(command_stats_sample(), transparent_command_stats_start);
    frame_stats.transparent_seconds = elapsed_seconds(transparent_start, transparent_end);
    frame_stats.main_pass_count += 1;
    const auto particle_command_stats_start = command_stats_sample();
    const auto particles_start = Clock::now();
    ParticleRenderStats particle_render_stats{};
    {
        const ScopedGpuTimer gpu_timer{command_list, kGpuTimerParticles};
        particle_render_stats = render_scene_particles(
            render_service,
            command_list,
            *scene_,
            render_context,
            ParticleRenderFilter{
                .area_scene = area_render_scene,
                .area_frame = area_render_frame,
                .model_fade_amounts = active_model_fades,
            });
    }
    const auto particles_end = Clock::now();
    frame_stats.particle_command_stats = command_stats_delta(command_stats_sample(), particle_command_stats_start);
    frame_stats.particles_seconds = elapsed_seconds(particles_start, particles_end);
    frame_stats.particle_submitted_system_count = particle_render_stats.submitted_system_count;
    frame_stats.particle_culled_system_count = particle_render_stats.culled_system_count;
    frame_stats.particle_invalid_material_packet_count = particle_render_stats.invalid_material_packet_count;
    frame_stats.particle_mesh_packet_count = particle_render_stats.mesh_packet_count;
    frame_stats.particle_mesh_particle_count = particle_render_stats.mesh_particle_count;
    frame_stats.particle_mesh_submitted_particle_count = particle_render_stats.mesh_submitted_particle_count;
    frame_stats.particle_mesh_dropped_particle_count = particle_render_stats.mesh_dropped_particle_count;
    frame_stats.particle_mesh_missing_resref_packet_count = particle_render_stats.mesh_missing_resref_packet_count;
    frame_stats.particle_mesh_missing_model_packet_count = particle_render_stats.mesh_missing_model_packet_count;
    frame_stats.particle_mesh_invalid_particle_index_count = particle_render_stats.mesh_invalid_particle_index_count;
    frame_stats.particle_mesh_invalid_particle_data_count = particle_render_stats.mesh_invalid_particle_data_count;
    const auto debug_command_stats_start = command_stats_sample();
    const auto debug_start = Clock::now();
    const DebugShapeOptions debug_options{
        .enabled = area_debug_enabled_ || scene_kind_ != ViewerSceneKind::area,
        .triggers = area_triggers_enabled_ || scene_kind_ != ViewerSceneKind::area,
        .encounters = area_encounters_enabled_ || scene_kind_ != ViewerSceneKind::area,
    };
    {
        const ScopedGpuTimer gpu_timer{command_list, kGpuTimerDebug};
        if (debug_renderer_) {
            debug_renderer_->render_debug_shapes(command_list, *scene_, render_context, debug_options);
            const auto tile_grid_command_stats_start
                = command_stats_sample();
            debug_renderer_->render_tile_grid_debug_shapes(
                command_list,
                tile_grid_debug_shape_vertices_,
                tile_grid_debug_shape_indices_,
                tile_grid_debug_shape_revision_,
                render_context,
                {viewport.width, viewport.height});
            frame_stats.tile_grid_command_stats = command_stats_delta(
                command_stats_sample(), tile_grid_command_stats_start);
            frame_stats.tile_grid_vertex_count = saturating_count(
                tile_grid_debug_shape_vertices_.size());
            frame_stats.tile_grid_index_count = saturating_count(
                tile_grid_debug_shape_indices_.size());
            debug_renderer_->render_transient_debug_shapes(
                command_list,
                transient_debug_shape_vertices_,
                transient_debug_shape_indices_,
                transient_debug_shape_revision_,
                transient_debug_shape_depth_test_,
                render_context);
        }
        if (debug_renderer_ && area_object_selection_enabled_) {
            bool rendered_selection_bounds = false;
            const auto tile_selection_bounds = area_render_scene
                ? area_tile_selection_bounds(active_area_selection_, *area_render_scene)
                : std::nullopt;
            if (tile_selection_bounds) {
                debug_renderer_->render_selection_bounds(
                    command_list,
                    *tile_selection_bounds,
                    render_context,
                    kTileSelectionOutlineColor);
                rendered_selection_bounds = true;
            } else if (active_area_selection_.status == AreaObjectSelectionStatus::hit
                && active_area_selection_.source == AreaObjectSelectionSource::debug_shape
                && active_area_selection_.record_index < scene_->debug_shape_selection_ranges.size()) {
                const auto& range = scene_->debug_shape_selection_ranges[active_area_selection_.record_index];
                bool range_visible = false;
                if (area_debug_enabled_) {
                    switch (range.category) {
                    case DebugShapeCategory::trigger:
                        range_visible = area_triggers_enabled_;
                        break;
                    case DebugShapeCategory::encounter:
                        range_visible = area_encounters_enabled_;
                        break;
                    case DebugShapeCategory::sound:
                    case DebugShapeCategory::store:
                    case DebugShapeCategory::waypoint:
                        range_visible = true;
                        break;
                    case DebugShapeCategory::light:
                    case DebugShapeCategory::general:
                        break;
                    }
                }
                if (range_visible && range.object == active_area_selection_.object
                    && (range.debug_shape_range_index >= scene_->debug_shape_ranges.size()
                        || scene_->debug_shape_ranges[range.debug_shape_range_index].visible_for(scene_->active_object))) {
                    debug_renderer_->render_selection_bounds(
                        command_list,
                        range.bounds,
                        render_context,
                        kObjectSelectionOutlineColor);
                    rendered_selection_bounds = true;
                }
            }
            if (!rendered_selection_bounds
                && area_render_scene
                && scene_->active_object.type != nw::ObjectType::invalid) {
                const auto selection_bounds = collect_area_object_bounds(
                    scene_->active_object,
                    area_render_scene->bounds(),
                    area_render_scene->flags(),
                    area_render_scene->kinds(),
                    area_render_scene->object_handles());
                if (selection_bounds.status == AreaObjectBoundsStatus::found) {
                    debug_renderer_->render_selection_bounds(
                        command_list,
                        selection_bounds.bounds,
                        render_context,
                        kObjectSelectionOutlineColor);
                }
            }
        }
    }
    const auto debug_end = Clock::now();
    frame_stats.debug_command_stats = command_stats_delta(command_stats_sample(), debug_command_stats_start);
    frame_stats.debug_seconds = elapsed_seconds(debug_start, debug_end);

    nw::gfx::cmd_end_render(command_list);
    frame_stats.total_command_stats = command_stats_delta(command_stats_sample(), render_command_stats_start);
    frame_stats.total_render_seconds = elapsed_seconds(render_start, Clock::now());
    last_frame_stats_ = frame_stats;
}

bool ViewerSession::select_animation(std::string_view animation)
{
    return scene_ && set_render_model_animation_clip_by_name(*scene_, animation, 0.0f);
}

void ViewerSession::set_area_day_night_elapsed_seconds(float elapsed_seconds, bool log_transition)
{
    if (!scene_ || !supports_area_day_night_cycle(*scene_)) {
        area_day_night_elapsed_seconds_ = 0.0f;
        return;
    }

    area_day_night_elapsed_seconds_ = normalize_area_day_night_elapsed_seconds(elapsed_seconds);
    const bool day_night_changed = sync_area_day_night_state(*scene_, area_day_night_elapsed_seconds_, log_transition);
    if (day_night_changed && preview_resources_ && scene_->area_render_scene) {
        scene_->area_render_scene->refresh_light_indices(*scene_);
        area_frame_.clear();
        area_frame_.reserve_for_scene(*scene_->area_render_scene);
    }
}

void ViewerSession::set_static_pbr_environment(
    float ibl_strength,
    float exposure,
    uint32_t ibl_diffuse_texture_index,
    uint32_t ibl_specular_texture_index,
    uint32_t brdf_lut_texture_index,
    bool enabled) noexcept
{
    static_pbr_ibl_strength_ = ibl_strength;
    static_pbr_exposure_ = exposure;
    static_pbr_ibl_diffuse_texture_index_ = ibl_diffuse_texture_index;
    static_pbr_ibl_specular_texture_index_ = ibl_specular_texture_index;
    static_pbr_brdf_lut_texture_index_ = brdf_lut_texture_index;
    static_pbr_ibl_enabled_ = enabled;
}

void ViewerSession::reset_area_day_night_cycle()
{
    if (!scene_ || !supports_area_day_night_cycle(*scene_)) {
        return;
    }
    set_area_day_night_elapsed_seconds(initial_area_day_night_elapsed_seconds(*scene_), false);
}

bool ViewerSession::fit_to_scene(ViewerViewport viewport)
{
    if (!scene_ || !viewport.valid()) {
        return false;
    }
    viewport_ = viewport;
    fit_loaded_scene();
    return true;
}

bool ViewerSession::set_area_gameplay_view(ViewerViewport viewport, float fov_degrees)
{
    if (!scene_ || scene_kind_ != ViewerSceneKind::area || !viewport.valid()) {
        return false;
    }

    viewport_ = viewport;
    update_viewport(viewport_);
    camera_.set_area_gameplay_view(render_bounds_for_scene(*scene_, scene_kind_), fov_degrees);
    return true;
}

void ViewerSession::set_area_visibility_mask(std::span<const uint8_t> visible_chunk_mask)
{
    area_visibility_mask_.assign(visible_chunk_mask.begin(), visible_chunk_mask.end());
    area_visibility_mask_enabled_ = !area_visibility_mask_.empty();
    area_visibility_mask_visible_chunk_count_ = static_cast<size_t>(
        std::count(area_visibility_mask_.begin(), area_visibility_mask_.end(), uint8_t{1u}));
    area_visibility_radius_tiles_ = -1;
    area_visibility_mask_mode_ = AreaVisibilityMaskMode::radius;
}

void ViewerSession::set_area_visibility_radius_tiles(int32_t radius_tiles)
{
    area_visibility_radius_tiles_ = std::max(radius_tiles, int32_t{0});
    area_visibility_mask_mode_ = AreaVisibilityMaskMode::radius;
    area_visibility_mask_enabled_ = false;
    area_visibility_mask_visible_chunk_count_ = 0;
}

void ViewerSession::set_area_visibility_view_cone_tiles(int32_t radius_tiles, float half_angle_degrees)
{
    area_visibility_radius_tiles_ = std::max(radius_tiles, int32_t{0});
    area_visibility_half_angle_degrees_ = std::clamp(half_angle_degrees, 1.0f, 179.0f);
    area_visibility_mask_mode_ = AreaVisibilityMaskMode::view_cone;
    area_visibility_mask_enabled_ = false;
    area_visibility_mask_visible_chunk_count_ = 0;
}

void ViewerSession::clear_area_visibility_mask()
{
    area_visibility_mask_.clear();
    area_visibility_mask_enabled_ = false;
    area_visibility_mask_visible_chunk_count_ = 0;
    area_visibility_radius_tiles_ = -1;
    area_visibility_half_angle_degrees_ = 75.0f;
    area_visibility_mask_mode_ = AreaVisibilityMaskMode::radius;
}

void ViewerSession::update_viewport(ViewerViewport viewport)
{
    if (!scene_ || !viewport.valid()) {
        return;
    }

    viewport_ = viewport;
    const float aspect = static_cast<float>(std::max(1u, viewport.width))
        / static_cast<float>(std::max(1u, viewport.height));
    const auto bounds = render_bounds_for_scene(*scene_, scene_kind_);
    const float radius = std::max(bounds.radius(), 1.0f);
    const float camera_distance = glm::length(camera_.get_position() - bounds.center());
    const float far_plane = std::max({1000.0f, radius * 8.0f, camera_distance + radius * 2.0f + 64.0f});
    camera_.set_aspect_ratio(aspect);
    camera_.set_near_far(0.1f, far_plane);
}

bool ViewerSession::set_scene(std::unique_ptr<PreviewScene> scene, ViewerSceneKind kind, std::string source, bool retain_view)
{
    if (!scene) {
        return false;
    }

    if (scene_) {
        wait_for_preview_resources_idle(preview_resources_);
    }
    clear_area_item_hover();
    scene_ = std::move(scene);
    ++scene_generation_;
    active_area_selection_ = {};
    forward_plus_frame_.clear();
    area_frame_.clear();
    prepared_model_draws_.clear();
    prepared_model_surfaces_.clear();
    silhouette_world_draws_.clear();
    silhouette_actor_draws_.clear();
    set_area_hover_outline(nw::ObjectHandle{});
    area_containers_.clear();
    area_remains_.clear();
    open_containers_.clear();
    container_transitions_.clear();
    outlined_item_draws_.clear();
    outlined_actor_draws_.clear();
    clear_transient_debug_geometry();
    clear_tile_grid_debug_geometry();
    clear_area_visibility_mask();
    clear_camera_occlusion();
    scene_kind_ = kind;
    loaded_source_ = std::move(source);
    if (!retain_view) {
        scene_time_seconds_ = 0.0f;
        weather_time_.reset();
        area_weather_frame_ = {};
        area_day_night_elapsed_seconds_ = 0.0f;
    }
    area_starts_at_night_ = scene_->area_weather.is_night != 0;
    if (supports_area_day_night_cycle(*scene_)) {
        set_area_day_night_elapsed_seconds(initial_area_day_night_elapsed_seconds(*scene_), false);
    }
    if (scene_ && scene_->area_render_scene) {
        area_frame_.reserve_for_scene(*scene_->area_render_scene);
    }
    if (!retain_view) { fit_loaded_scene(); }
    return true;
}

void ViewerSession::fit_loaded_scene()
{
    if (!scene_) {
        return;
    }

    if (viewport_.valid()) {
        update_viewport(viewport_);
    }
    const auto bounds = render_bounds_for_scene(*scene_, scene_kind_);
    camera_.fit_to_bounds(bounds);
    if (scene_kind_ == ViewerSceneKind::area) {
        camera_.set_free_view(camera_.get_position(), camera_.get_target(), Camera::ProjectionMode::perspective);
    }
}

nw::render::RenderContext ViewerSession::make_render_context()
{
    nw::render::RenderContext result{};
    result.view = camera_.get_view_matrix();
    result.projection = camera_.get_projection_matrix();
    result.camera_position = camera_.get_position();
    result.camera_target = camera_.get_target();
    result.camera_near_plane = camera_.near_plane();
    result.camera_far_plane = camera_.far_plane();
    result.orthographic_camera = camera_.is_orthographic();
    result.time_seconds = scene_time_seconds_;
    result.static_pbr_ibl_strength = static_pbr_ibl_strength_;
    result.static_pbr_exposure = static_pbr_exposure_;
    result.static_pbr_ibl_diffuse_texture_index = static_pbr_ibl_diffuse_texture_index_;
    result.static_pbr_ibl_specular_texture_index = static_pbr_ibl_specular_texture_index_;
    result.static_pbr_brdf_lut_texture_index = static_pbr_brdf_lut_texture_index_;
    result.static_pbr_ibl_enabled = static_pbr_ibl_enabled_;

    if (scene_) {
        const bool area_inspection_daylight = !area_lights_enabled_ && scene_kind_ == ViewerSceneKind::area;
        const AreaLightingMode lighting_mode = area_inspection_daylight
            ? AreaLightingMode::inspection_daylight
            : AreaLightingMode::authored;
        result.lighting = resolve_preview_scene_lighting(*scene_, area_day_night_elapsed_seconds_, lighting_mode);
        result.lighting_space = resolve_preview_scene_lighting_space(*scene_, lighting_mode);
        result.unlit_preview_key_light_enabled = !scene_->is_area && scene_->has_gltf_models;
        result.fog = resolve_preview_scene_fog(*scene_, area_day_night_elapsed_seconds_, authored_area_fog_enabled_);
        apply_scene_weather(result, area_weather_frame_, *scene_, weather_time_.value_or(scene_time_seconds_),
            weather_override_, wind_override_);
        result.forward_plus_debug_mode = forward_plus_policy_.debug_mode;
        if (scene_forward_plus_lights_enabled(scene_kind_, area_lights_enabled_, forward_plus_policy_)) {
            result.local_lights = scene_->render_local_lights;
        }
    } else {
        result.lighting = studio_preview_lighting();
        result.lighting_space = studio_preview_lighting_space();
    }
    return result;
}

} // namespace nw::render::viewer
