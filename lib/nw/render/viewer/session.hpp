#pragma once

#include "area_lighting.hpp"
#include "camera.hpp"
#include "camera_occlusion.hpp"
#include "forward_plus.hpp"
#include "preview_model_animation.hpp"
#include "preview_model_draws.hpp"
#include "preview_render_resources.hpp"
#include "preview_scene.hpp"

#include <nw/gfx/gfx.hpp>
#include <nw/render/area_tile_grid.hpp>
#include <nw/render/model_instance_animation.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::render::viewer {

class SceneDebugRenderer;

struct ViewerViewport {
    int32_t x = 0;
    int32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    [[nodiscard]] bool valid() const noexcept { return width > 0 && height > 0; }
};

// Shared game/toolset pointer selection. Borrowed pixel rows produce parallel
// selections without mutating the camera, scene, or live objects. Direct mesh
// hits win. Misses and debug footprints allow an item within 18 viewport
// pixels of its projected triangles. Bounds only reject candidates. Direct
// and assisted item hits both check tile occlusion.
// Invalid batch sizes, viewport coordinates, or rays produce invalid_input.
// Exact world-ray and candidate queries intentionally have no pointer tolerance.
void select_area_pointer_objects(
    std::span<const glm::vec2> pixels,
    const Camera& camera,
    ViewerViewport viewport,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    std::span<AreaObjectSelection> selections,
    AreaObjectSelectionOptions options = {});

enum class ViewerSceneKind : uint8_t {
    none,
    model,
    area,
    object_file,
};

struct ViewerFrameStats {
    float tick_seconds = 0.0f;
    // CPU preparation before total_render_seconds, including animation and runtime sync.
    float pre_render_seconds = 0.0f;
    float setup_seconds = 0.0f;
    float shadow_seconds = 0.0f;
    float opaque_seconds = 0.0f;
    float water_seconds = 0.0f;
    float transparent_seconds = 0.0f;
    float particles_seconds = 0.0f;
    float debug_seconds = 0.0f;
    float area_prepare_seconds = 0.0f;
    float local_shadow_seconds = 0.0f;
    float forward_plus_prepare_seconds = 0.0f;
    float forward_plus_light_cull_seconds = 0.0f;
    float forward_plus_cluster_header_seconds = 0.0f;
    float forward_plus_cluster_index_seconds = 0.0f;
    float forward_plus_upload_seconds = 0.0f;
    float total_render_seconds = 0.0f;
    // Completed scene GPU interval, including gaps between passes; excludes presentation.
    float gpu_scene_seconds = 0.0f;
    bool gpu_scene_available = false;
    float gpu_shadow_seconds = 0.0f;
    float gpu_opaque_seconds = 0.0f;
    float gpu_water_seconds = 0.0f;
    float gpu_transparent_seconds = 0.0f;
    float gpu_particles_seconds = 0.0f;
    float gpu_debug_seconds = 0.0f;
    float gpu_forward_plus_cull_seconds = 0.0f;
    uint32_t gpu_timer_count = 0;
    uint32_t model_count = 0;
    uint32_t particle_system_count = 0;
    PreviewSceneRuntimeSyncStats runtime_sync_stats{};
    nw::render::ModelInstanceAnimationSampleStats render_model_animation_sample_stats{};
    bool prepared_model_draw_validation_enabled = false;
    PreviewPreparedModelDrawValidation prepared_model_draw_validation{};
    bool prepared_render_model_draws_enabled = false;
    uint32_t prepared_render_model_draw_count = 0;
    uint32_t prepared_model_draw_material_fallback_count = 0;
    uint32_t prepared_model_draw_render_model_material_fallback_count = 0;
    bool prepared_model_surface_stats_enabled = false;
    nw::render::PreparedModelSurfaceDrawStats prepared_model_surface_stats{};
    nw::render::PreparedModelSurfaceMaterialBindingStats prepared_model_surface_material_bindings{};
    nw::render::PreparedRenderModelSkinTableStats prepared_render_model_skin_table_stats{};
    nw::render::PreparedRenderModelSurfaceSubmissionStats prepared_render_model_surface_submission{};
    uint32_t particle_submitted_system_count = 0;
    uint32_t particle_culled_system_count = 0;
    uint32_t particle_invalid_material_packet_count = 0;
    uint32_t particle_mesh_packet_count = 0;
    uint32_t particle_mesh_particle_count = 0;
    uint32_t particle_mesh_submitted_particle_count = 0;
    uint32_t particle_mesh_dropped_particle_count = 0;
    uint32_t particle_mesh_missing_resref_packet_count = 0;
    uint32_t particle_mesh_missing_model_packet_count = 0;
    uint32_t particle_mesh_invalid_particle_index_count = 0;
    uint32_t particle_mesh_invalid_particle_data_count = 0;
    uint32_t area_cache_record_count = 0;
    uint32_t area_cache_static_record_count = 0;
    uint32_t area_cache_dynamic_record_count = 0;
    uint32_t area_cache_opaque_record_count = 0;
    uint32_t area_cache_water_record_count = 0;
    uint32_t area_cache_transparent_record_count = 0;
    uint32_t area_cache_shadow_caster_record_count = 0;
    uint32_t area_cache_prepared_draw_count = 0;
    uint32_t area_cache_light_index_count = 0;
    uint32_t area_cache_local_light_count = 0;
    uint32_t area_cache_max_light_indices_per_record = 0;
    uint32_t area_cache_chunk_light_index_count = 0;
    uint32_t area_cache_max_light_indices_per_chunk = 0;
    uint32_t area_cache_chunk_count = 0;
    uint32_t area_cache_nonempty_chunk_count = 0;
    uint32_t area_cache_max_records_per_chunk = 0;
    uint32_t area_frame_visible_record_count = 0;
    uint32_t area_frame_visible_static_record_count = 0;
    uint32_t area_frame_visible_dynamic_record_count = 0;
    uint32_t area_frame_visible_chunk_count = 0;
    uint32_t area_frame_culled_record_count = 0;
    uint32_t area_frame_culled_chunk_count = 0;
    uint32_t area_frame_visibility_culled_record_count = 0;
    uint32_t area_frame_visibility_culled_chunk_count = 0;
    uint32_t area_frame_opaque_record_count = 0;
    uint32_t area_frame_water_record_count = 0;
    uint32_t area_frame_transparent_record_count = 0;
    uint32_t area_frame_shadow_caster_record_count = 0;
    uint32_t area_frame_visible_prepared_surface_count = 0;
    uint32_t area_frame_visible_light_count = 0;
    bool area_frame_uses_cached_draw_lists = false;
    uint32_t local_light_count = 0;
    uint32_t local_light_authored_model_count = 0;
    uint32_t local_light_tile_model_count = 0;
    uint32_t local_light_placeable_table_count = 0;
    uint32_t local_light_colored_count = 0;
    float local_light_color_max = 0.0f;
    float local_light_intensity_max = 0.0f;
    uint32_t local_light_selected_draw_count = 0;
    uint32_t local_light_selected_total = 0;
    uint32_t local_light_selected_max = 0;
    uint32_t local_light_selected_colored_total = 0;
    float local_light_selected_color_max = 0.0f;
    float local_light_selected_intensity_max = 0.0f;
    bool forward_plus_prepared = false;
    bool forward_plus_active = false;
    bool forward_plus_empty = false;
    bool forward_plus_gpu_culling = false;
    uint32_t forward_plus_light_count = 0;
    uint32_t forward_plus_cluster_count = 0;
    uint32_t forward_plus_active_cluster_count = 0;
    uint32_t forward_plus_cluster_light_index_count = 0;
    uint32_t forward_plus_cluster_light_index_capacity = 0;
    uint32_t forward_plus_max_lights_per_cluster = 0;
    uint32_t forward_plus_overflow_cluster_count = 0;
    uint32_t forward_plus_overflow_light_count = 0;
    uint32_t forward_plus_upload_bytes = 0;
    uint32_t forward_plus_tile_size = 0;
    uint32_t forward_plus_depth_slices = 0;
    uint32_t shadow_cascade_count = 0;
    uint32_t shadow_resolution = 0;
    uint32_t shadow_caster_model_count = 0;
    uint32_t shadow_no_caster_model_count = 0;
    uint32_t shadow_submitted_model_count = 0;
    uint32_t shadow_culled_model_count = 0;
    uint32_t shadow_prepared_surface_shadow_range_count = 0;
    uint32_t shadow_prepared_surface_invalid_range_count = 0;
    uint32_t shadow_static_batch_count = 0;
    uint32_t shadow_static_batched_model_count = 0;
    uint32_t shadow_static_batch_draw_count = 0;
    uint32_t local_shadow_caster_light_count = 0;
    uint32_t local_shadow_submitted_model_count = 0;
    uint32_t local_shadow_culled_model_count = 0;
    uint32_t local_shadow_static_batch_count = 0;
    uint32_t local_shadow_static_batched_model_count = 0;
    uint32_t local_shadow_static_batch_draw_count = 0;
    uint32_t main_pass_count = 0;
    nw::gfx::CommandStats total_command_stats{};
    nw::gfx::CommandStats shadow_command_stats{};
    nw::gfx::CommandStats local_shadow_command_stats{};
    nw::gfx::CommandStats opaque_command_stats{};
    nw::gfx::CommandStats water_command_stats{};
    nw::gfx::CommandStats transparent_command_stats{};
    nw::gfx::CommandStats particle_command_stats{};
    nw::gfx::CommandStats debug_command_stats{};
    nw::gfx::CommandStats tile_grid_command_stats{};
    uint32_t tile_grid_vertex_count = 0;
    uint32_t tile_grid_index_count = 0;
    bool shadows_rendered = false;
    bool local_shadows_rendered = false;
    bool water_rendered = false;
};

// Accumulate selected-light diagnostics for the visible cached surfaces. Frame
// and scene must describe the same prepared records. Invalid light indices are
// skipped; integer totals saturate. No ownership or data is retained.
void accumulate_area_selected_light_stats(
    ViewerFrameStats& stats,
    const AreaRenderScene& area_scene,
    const AreaRenderFrame& frame,
    std::span<const nw::render::LocalLight> lights) noexcept;

// One row describes the most recent user-requested area load. Area loads are
// genuinely singular state transitions; frame work remains batch-oriented.
struct ViewerAreaLoadStats {
    double build_seconds = 0.0;
    double replace_seconds = 0.0;
    double total_seconds = 0.0;
    size_t model_count = 0;
};

class ViewerSession {
public:
    explicit ViewerSession(PreviewRenderResources& preview_resources, SceneDebugRenderer* debug_renderer = nullptr);
    ~ViewerSession();

    ViewerSession(const ViewerSession&) = delete;
    ViewerSession& operator=(const ViewerSession&) = delete;

    bool load_model(std::string_view resref);
    bool load_area(std::string_view resref);
    // One active scene is a singleton. Takes a completed external area from the
    // shared batch builder; no native roots or ownership. Invalid input preserves
    // both scenes. Resources used to build it must belong to this viewer and
    // outlive it. Allocation failure during handoff requires clear/reset.
    bool install_prepared_area(std::unique_ptr<PreviewScene>& scene, std::string source);
    // One standalone viewport installs one complete external object scene. Invalid
    // identity/ownership/kind preserves both scenes; successful handoff consumes
    // the input and bootstraps playback through the normal session path. Caller
    // fences acquisition/publication and retains the server interest/cache.
    bool install_prepared_object(std::unique_ptr<PreviewScene>& scene, std::string source);
    // Same-owner standalone refresh at the render-safe boundary. One viewport is
    // a singleton; input comes from the existing batch builders. Preserves camera,
    // source and session clock, invalidates per-scene caches and advances generation.
    // Invalid input preserves both scenes; failure requires reset and clears this one.
    [[nodiscard]] ObjectVisualRefreshResult replace_prepared_object(
        uint64_t expected_scene, std::unique_ptr<PreviewScene>& scene);
    // Reversible prepared visual handoff within one area. Exact scene and visual
    // publication fence prevents stale cancellation from restoring over a newer
    // handoff. Success preserves camera/selection/time; failure clears the area.
    // Invalid input preserves area and incoming/displaced scene slots.
    [[nodiscard]] ObjectVisualRefreshResult exchange_prepared_area_visuals(
        uint64_t expected_scene, uint64_t expected_publication,
        std::span<std::unique_ptr<PreviewScene>> scenes);
    // The same publication fence for 1..128 disjoint membership changes.
    // Consumes prepared insertions on success; retains surviving selection.
    [[nodiscard]] ObjectVisualRefreshResult update_prepared_area_memberships(
        uint64_t expected_scene, uint64_t expected_publication,
        std::span<const ObjectHandle> removed, std::span<std::unique_ptr<PreviewScene>> inserted);
    [[nodiscard]] uint64_t prepared_visual_publication() const noexcept { return prepared_visual_publication_; }
    [[nodiscard]] PreviewRenderResources& render_resources() noexcept { return *preview_resources_; }
    [[nodiscard]] const PreviewRenderResources& render_resources() const noexcept { return *preview_resources_; }
    // The single active scene borrows this live root. Keep it alive while using
    // the scene; after document close, clear/replace before the next tick/draw.
    // Teardown does not access borrowed roots. Invalid or scene-owned roots
    // reject the transition and leave the current scene unchanged.
    bool load_live_object(nw::ObjectHandle object, std::string_view source);
    // The session has one root; its palette transform updates all material rows.
    // False requests the existing scene reload, without publishing any colors.
    bool refresh_live_object_palettes();
    bool load_object_file(const std::filesystem::path& path);
    bool synchronize_live_area(
        nw::ObjectHandle area, nw::ObjectHandle selected_object = nw::ObjectHandle{});
    [[nodiscard]] AreaTransientVisualResult refresh_live_area_tiles(
        nw::ObjectHandle area,
        std::span<const uint32_t> tile_indices);
    [[nodiscard]] AreaTransientVisualResult refresh_area_tiles(
        const AreaTilePreviewSource& source, std::span<const AreaTileRefreshRow> rows);
    bool refresh_live_area_weather(nw::ObjectHandle area);
    bool rebuild_live_object(nw::ObjectHandle object);
    [[nodiscard]] ObjectVisualRefreshResult refresh_live_area_debug_geometry(
        std::span<const nw::ObjectHandle> objects);
    [[nodiscard]] ObjectVisualRefreshResult refresh_live_object_visuals(
        std::span<const nw::ObjectHandle> objects);
    bool refresh_live_object_visual(nw::ObjectHandle object);
    void clear();

    void tick(int32_t dt_ms);
    // Loads existing frame color for viewport composition. Standalone callers
    // must initialize the target background before rendering the session.
    void render(nw::gfx::CommandList* command_list, ViewerViewport viewport);

    bool select_animation(std::string_view animation);
    [[nodiscard]] AreaObjectSelection select_area_object(
        float pixel_x,
        float pixel_y,
        ViewerViewport viewport,
        AreaObjectSelectionTarget target = AreaObjectSelectionTarget::object);
    // One pointer event is a size-one wrapper over select_area_pointer_objects.
    // It does not change the active object selection.
    [[nodiscard]] AreaObjectSelection area_tile_hit(
        float pixel_x, float pixel_y, ViewerViewport viewport);
    // One viewport has one pointer hover. Missing/invalid pixels or a miss
    // clear it. Uses the shared batch picker; never changes editor selection.
    // Material overrides belong to this session and are restored on clear.
    [[nodiscard]] nw::ObjectHandle update_area_hover(
        std::optional<glm::vec2> pixel, ViewerViewport viewport);
    void clear_area_item_hover() noexcept;
    // One pointer per viewport. The held locate key includes every visible
    // ground item, independently of the hostile creature under the pointer.
    void set_area_containers(std::span<const ObjectHandle> containers,
        std::span<const ObjectHandle> open = {}, AreaDoorAnimationLease* lease = nullptr);
    // Sorted unique handles from the area event stream, or the single F9 selection.
    void set_open_area_containers(std::span<const ObjectHandle> open);
    bool area_container(ObjectHandle object) const noexcept;
    void set_area_remains(std::span<const ObjectHandle> remains);
    void set_area_hover_outline(nw::ObjectHandle hovered, bool locate_items = false, bool hostile = false) noexcept
    {
        const bool container = area_container(hovered);
        outlined_actor_ = hovered.type == nw::ObjectType::creature && !container ? hovered : nw::ObjectHandle{};
        outlined_item_ = hovered.type == nw::ObjectType::item || container ? hovered : nw::ObjectHandle{};
        locate_items_ = locate_items;
        hovered_hostile_ = hostile;
    }
    [[nodiscard]] AreaObjectCandidateSelection select_area_object_candidate(
        float pixel_x,
        float pixel_y,
        ViewerViewport viewport,
        std::span<const nw::ObjectHandle> candidates);
    bool set_area_object_selection(nw::ObjectHandle object) noexcept;
    [[nodiscard]] uint32_t active_area_debug_subindex(
        nw::ObjectHandle object) const noexcept;
    // One viewport owns one active selection and one camera, so this event-level
    // transform is genuinely singular. Missing or non-finite focus data returns
    // false and leaves the camera unchanged.
    bool focus_area_object_selection() noexcept;
    [[nodiscard]] std::optional<ViewerRay> viewport_ray(
        float pixel_x, float pixel_y, ViewerViewport viewport);
    [[nodiscard]] std::optional<glm::vec3> area_surface_point(
        float pixel_x, float pixel_y, ViewerViewport viewport);
    [[nodiscard]] AreaObjectSpatialUpdateStats update_area_object_spatial_states(
        std::span<const nw::ObjectSpatialState> spatial_states);
    [[nodiscard]] AreaCreatureAnimationStats update_area_creature_animations(
        std::span<const AreaCreatureAnimationInput> inputs);
    [[nodiscard]] AreaDoorAnimationStats begin_area_door_animation_lease(
        std::span<const AreaDoorAnimationInput> inputs,
        AreaDoorAnimationLease& lease);
    [[nodiscard]] AreaDoorAnimationStats update_area_door_animations(
        std::span<const AreaDoorAnimationInput> inputs);
    bool restore_area_door_animation_lease(
        AreaDoorAnimationLease& lease) noexcept;
    [[nodiscard]] AreaObjectPreviewAppendResult append_area_object_previews(
        std::span<const nw::ObjectHandle> objects, float opacity);
    [[nodiscard]] AreaTransientVisualResult update_area_tile_previews(
        const AreaTilePreviewSource& source,
        std::span<const AreaTilePreviewRow> rows,
        AreaTilePreviewLease& lease);
    [[nodiscard]] AreaTransientVisualResult update_area_tile_previews(
        std::span<const AreaTilePreviewRow> rows,
        AreaTilePreviewLease& lease);
    [[nodiscard]] AreaTransientVisualResult restore_area_tile_previews(
        AreaTilePreviewLease& lease);
    [[nodiscard]] AreaTransientVisualResult append_area_transient_visuals(
        std::span<const nw::ObjectHandle> objects);
    [[nodiscard]] AreaTransientVisualResult remove_area_transient_visuals(
        std::span<const nw::ObjectHandle> objects);
    [[nodiscard]] ObjectVisualRefreshResult replace_area_transient_visuals(
        std::span<const nw::ObjectHandle> removed,
        std::span<const nw::ObjectHandle> added, nw::ObjectHandle source_area);
    /// Replaces the one viewport-owned transient debug batch. Invalid indices
    /// reject the whole batch and leave the previous batch unchanged.
    bool set_transient_debug_geometry(
        std::span<const DebugShapeVertex> vertices,
        std::span<const uint32_t> indices,
        bool depth_test = true);
    void clear_transient_debug_geometry() noexcept;
    bool set_tile_grid_debug_geometry(
        std::span<const AreaTileGridVertex> vertices,
        std::span<const uint32_t> indices);
    void clear_tile_grid_debug_geometry() noexcept;
    bool clear_area_object_selection() noexcept;
    [[nodiscard]] bool area_object_selection_enabled() const noexcept
    {
        return area_object_selection_enabled_;
    }
    void set_area_object_selection_enabled(bool enabled) noexcept
    {
        area_object_selection_enabled_ = enabled;
    }
    bool fit_to_scene(ViewerViewport viewport);
    bool set_area_gameplay_view(ViewerViewport viewport, float fov_degrees = 65.0f);
    void update_viewport(ViewerViewport viewport);

    [[nodiscard]] bool area_record_visible(uint32_t record) const noexcept { return area_frame_.record_visible(record); }
    [[nodiscard]] Camera& camera() noexcept { return camera_; }
    [[nodiscard]] const Camera& camera() const noexcept { return camera_; }
    [[nodiscard]] PreviewScene* scene() noexcept { return scene_.get(); }
    [[nodiscard]] const PreviewScene* scene() const noexcept { return scene_.get(); }
    [[nodiscard]] ViewerSceneKind scene_kind() const noexcept { return scene_kind_; }
    [[nodiscard]] std::string_view loaded_source() const noexcept { return loaded_source_; }
    // Replacements and clears invalidate consumer bindings even when the source
    // name is unchanged. Local accessors never expose external scene identities.
    [[nodiscard]] uint64_t scene_generation() const noexcept { return scene_generation_; }
    [[nodiscard]] nw::ObjectHandle local_active_object() const noexcept
    {
        return scene_ && !scene_->external_object_identities ? scene_->active_object : nw::ObjectHandle{};
    }
    [[nodiscard]] nw::ObjectHandle local_area_object() const noexcept
    {
        return scene_ && scene_->is_area && !scene_->external_object_identities ? scene_->root_object : nw::ObjectHandle{};
    }
    [[nodiscard]] nw::ObjectHandle active_object() const noexcept
    {
        return scene_ ? scene_->active_object : nw::ObjectHandle{};
    }
    [[nodiscard]] bool playing() const noexcept { return playing_; }
    void set_playing(bool playing) noexcept { playing_ = playing; }
    // Gameplay camera line-of-sight silhouette occlusion.
    // Disabled by default so editor/toolset/preview views remain untouched.
    void set_camera_occlusion_config(const CameraOcclusionConfig& config) noexcept
    {
        camera_occlusion_config_ = config;
        if (!camera_occlusion_config_.enabled) {
            area_camera_occlusion_frame_.clear();
            pending_camera_occlusion_dt_seconds_ = 0.0f;
        }
    }
    void clear_camera_occlusion() noexcept
    {
        camera_occlusion_config_ = {};
        area_camera_occlusion_frame_.clear();
        pending_camera_occlusion_dt_seconds_ = 0.0f;
    }
    [[nodiscard]] const CameraOcclusionConfig& camera_occlusion_config() const noexcept
    {
        return camera_occlusion_config_;
    }
    [[nodiscard]] const AreaCameraOcclusionFrame& area_camera_occlusion_frame() const noexcept
    {
        return area_camera_occlusion_frame_;
    }
    // Diagnostic-only: two extra timestamp queries per render. Results retire asynchronously.
    void set_gpu_scene_timing_enabled(bool enabled) noexcept { gpu_scene_timing_enabled_ = enabled; }
    [[nodiscard]] PreviewSceneLoadOptions preview_scene_load_options() const noexcept
    {
        return preview_scene_load_options_;
    }
    void set_preview_scene_load_options(PreviewSceneLoadOptions options) noexcept
    {
        if (scene_ && preview_scene_load_options_.visual_render_mode != options.visual_render_mode) {
            scene_->palette_resource_generation = 0;
        }
        preview_scene_load_options_ = options;
    }
    [[nodiscard]] bool area_day_night_autoplay() const noexcept { return area_day_night_autoplay_; }
    void set_area_day_night_autoplay(bool enabled) noexcept { area_day_night_autoplay_ = enabled; }
    [[nodiscard]] float area_day_night_elapsed_seconds() const noexcept { return area_day_night_elapsed_seconds_; }
    void set_area_day_night_elapsed_seconds(float elapsed_seconds, bool log_transition = false);
    void reset_area_day_night_cycle();
    [[nodiscard]] const AreaWeatherFrame& area_weather_frame() const noexcept { return area_weather_frame_; }
    void set_weather_time(double seconds) noexcept { weather_time_ = seconds; }
    void set_weather_override(std::optional<WeatherState> weather, std::optional<glm::vec2> wind = {}) noexcept
    {
        weather_override_ = weather;
        wind_override_ = wind;
    }
    [[nodiscard]] bool authored_area_fog_enabled() const noexcept { return authored_area_fog_enabled_; }
    void set_authored_area_fog_enabled(bool enabled) noexcept { authored_area_fog_enabled_ = enabled; }
    [[nodiscard]] bool area_lights_enabled() const noexcept { return area_lights_enabled_; }
    void set_area_lights_enabled(bool enabled) noexcept { area_lights_enabled_ = enabled; }
    [[nodiscard]] bool area_debug_enabled() const noexcept { return area_debug_enabled_; }
    void set_area_debug_enabled(bool enabled) noexcept { area_debug_enabled_ = enabled; }
    [[nodiscard]] bool area_triggers_enabled() const noexcept { return area_triggers_enabled_; }
    void set_area_triggers_enabled(bool enabled) noexcept { area_triggers_enabled_ = enabled; }
    [[nodiscard]] bool area_encounters_enabled() const noexcept { return area_encounters_enabled_; }
    void set_area_encounters_enabled(bool enabled) noexcept { area_encounters_enabled_ = enabled; }
    [[nodiscard]] bool area_shadows_enabled() const noexcept { return area_shadows_enabled_; }
    void set_area_shadows_enabled(bool enabled) noexcept { area_shadows_enabled_ = enabled; }
    [[nodiscard]] bool local_shadows_enabled() const noexcept { return local_shadows_enabled_; }
    void set_local_shadows_enabled(bool enabled) noexcept { local_shadows_enabled_ = enabled; }
    void set_area_visibility_mask(std::span<const uint8_t> visible_chunk_mask);
    void set_area_visibility_radius_tiles(int32_t radius_tiles);
    void set_area_visibility_view_cone_tiles(int32_t radius_tiles, float half_angle_degrees = 75.0f);
    void clear_area_visibility_mask();
    [[nodiscard]] size_t area_visibility_mask_visible_chunk_count() const noexcept
    {
        return area_visibility_mask_visible_chunk_count_;
    }
    [[nodiscard]] uint32_t shadow_debug_mode() const noexcept { return shadow_debug_mode_; }
    void set_shadow_debug_mode(uint32_t mode) noexcept { shadow_debug_mode_ = mode; }
    void set_static_pbr_environment(
        float ibl_strength,
        float exposure,
        uint32_t ibl_diffuse_texture_index,
        uint32_t ibl_specular_texture_index,
        uint32_t brdf_lut_texture_index,
        bool enabled) noexcept;
    [[nodiscard]] const ForwardPlusRenderPolicy& forward_plus_policy() const noexcept
    {
        return forward_plus_policy_;
    }
    void set_forward_plus_policy(const ForwardPlusRenderPolicy& policy) noexcept
    {
        forward_plus_policy_ = policy;
    }
    [[nodiscard]] bool forward_plus_enabled() const noexcept
    {
        return forward_plus_policy_.enabled;
    }
    void set_forward_plus_enabled(bool enabled) noexcept
    {
        forward_plus_policy_.enabled = enabled;
    }
    [[nodiscard]] nw::render::ForwardPlusDebugMode forward_plus_debug_mode() const noexcept
    {
        return forward_plus_policy_.debug_mode;
    }
    void set_forward_plus_debug_mode(nw::render::ForwardPlusDebugMode mode) noexcept
    {
        forward_plus_policy_.debug_mode = mode;
    }
    [[nodiscard]] const ViewerFrameStats& last_frame_stats() const noexcept { return last_frame_stats_; }
    [[nodiscard]] const ViewerAreaLoadStats& last_area_load_stats() const noexcept
    {
        return last_area_load_stats_;
    }

private:
    ObjectVisualRefreshResult publish_prepared_area_visuals(
        uint64_t expected_scene, uint64_t expected_publication, bool membership,
        std::span<const ObjectHandle> removed, std::span<std::unique_ptr<PreviewScene>> scenes);
    bool set_scene(std::unique_ptr<PreviewScene> scene, ViewerSceneKind kind, std::string source, bool retain_view = false);
    void fit_loaded_scene();
    [[nodiscard]] nw::render::RenderContext make_render_context();

    PreviewRenderResources* preview_resources_ = nullptr;
    SceneDebugRenderer* debug_renderer_ = nullptr;
    Camera camera_;
    std::unique_ptr<PreviewScene> scene_;
    ViewerViewport viewport_;
    ViewerSceneKind scene_kind_ = ViewerSceneKind::none;
    std::string loaded_source_;
    uint64_t scene_generation_ = 0;
    uint64_t prepared_visual_publication_ = 0;
    float scene_time_seconds_ = 0.0f;
    float area_day_night_elapsed_seconds_ = 0.0f;
    bool area_starts_at_night_ = false; // The scene's is_night follows the running clock.
    AreaWeatherFrame area_weather_frame_;
    std::optional<double> weather_time_;
    std::optional<WeatherState> weather_override_;
    std::optional<glm::vec2> wind_override_;
    float last_tick_seconds_ = 0.0f;
    float static_pbr_ibl_strength_ = 1.0f;
    float static_pbr_exposure_ = 1.0f;
    uint32_t static_pbr_ibl_diffuse_texture_index_ = 0;
    uint32_t static_pbr_ibl_specular_texture_index_ = 0;
    uint32_t static_pbr_brdf_lut_texture_index_ = 0;
    uint32_t shadow_debug_mode_ = 0;
    ForwardPlusRenderPolicy forward_plus_policy_{};
    ViewerFrameStats last_frame_stats_{};
    ViewerAreaLoadStats last_area_load_stats_{};
    AreaRenderFrame area_frame_;
    ForwardPlusFrame forward_plus_frame_;
    std::vector<LocalLight> cast_frame_lights_;
    PreviewPreparedModelDraws prepared_model_draws_;
    nw::render::PreparedModelSurfaceDrawList prepared_model_surfaces_;
    PreviewSceneLoadOptions preview_scene_load_options_{};
    // Reused per-frame sampling scratch. Runtime animation state lives on
    // ModelInstance; this vector must not own clip, time, pose, or skin state.
    std::vector<nw::render::ModelInstanceAnimationSample> render_model_animation_samples_;
    std::vector<uint32_t> animated_root_model_indices_;
    std::vector<DebugShapeVertex> transient_debug_shape_vertices_;
    std::vector<uint32_t> transient_debug_shape_indices_;
    uint64_t transient_debug_shape_revision_ = 0;
    bool transient_debug_shape_depth_test_ = true;
    std::vector<AreaTileGridVertex> tile_grid_debug_shape_vertices_;
    std::vector<uint32_t> tile_grid_debug_shape_indices_;
    uint64_t tile_grid_debug_shape_revision_ = 0;
    std::vector<nw::gfx::GpuTimerResult> completed_gpu_timer_results_;
    std::vector<uint8_t> area_visibility_mask_;
    AreaObjectSelection active_area_selection_{};
    struct ItemHoverModel {
        nw::render::ModelInstanceHandle instance;
        std::vector<nw::render::ModelMaterialOverrideHandle> previous;
        std::vector<nw::render::ModelMaterialOverrideHandle> highlighted;
    };
    nw::ObjectHandle hovered_area_item_{};
    std::vector<ItemHoverModel> item_hover_models_;
    size_t area_visibility_mask_visible_chunk_count_ = 0;
    int32_t area_visibility_radius_tiles_ = -1;
    float area_visibility_half_angle_degrees_ = 75.0f;
    AreaVisibilityMaskMode area_visibility_mask_mode_ = AreaVisibilityMaskMode::radius;
    bool area_day_night_autoplay_ = true;
    bool authored_area_fog_enabled_ = false;
    bool gpu_scene_timing_enabled_ = false;
    bool area_lights_enabled_ = true;
    bool area_debug_enabled_ = true;
    bool area_object_selection_enabled_ = true;
    bool area_triggers_enabled_ = true;
    bool area_encounters_enabled_ = true;
    bool area_shadows_enabled_ = true;
    bool local_shadows_enabled_ = true;
    bool area_visibility_mask_enabled_ = false;
    bool static_pbr_ibl_enabled_ = false;
    bool playing_ = true;
    CameraOcclusionConfig camera_occlusion_config_{};
    AreaCameraOcclusionFrame area_camera_occlusion_frame_{};
    float pending_camera_occlusion_dt_seconds_ = 0.0f;
    // Retained scratch buffers for partitioning controlled-actor draws so the
    // occluded silhouette pass runs after world depth write and before actor depth write.
    std::vector<nw::render::PreparedModelSurfaceDraw> silhouette_world_draws_;
    std::vector<nw::render::PreparedModelSurfaceDraw> silhouette_actor_draws_;
    nw::ObjectHandle outlined_actor_{};
    bool hovered_hostile_ = false;
    std::vector<nw::render::PreparedModelSurfaceDraw> outlined_actor_draws_;
    nw::ObjectHandle outlined_item_{};
    bool locate_items_ = false;
    std::vector<ObjectHandle> area_containers_;
    std::vector<ObjectHandle> area_remains_;
    std::vector<ObjectHandle> open_containers_;
    std::vector<AreaDoorAnimationInput> container_transitions_;
    std::vector<nw::render::PreparedModelSurfaceDraw> outlined_item_draws_;
};

} // namespace nw::render::viewer
