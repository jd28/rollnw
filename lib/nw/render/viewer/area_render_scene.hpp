#pragma once

#include "preview_model_draws.hpp"

#include <nw/objects/ObjectHandle.hpp>
#include <nw/render/model.hpp>
#include <nw/render/model_draw.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace nw::render::viewer {

struct PreviewScene;
class AreaRenderScene;

inline constexpr uint32_t kInvalidAreaRenderRecordIndex = std::numeric_limits<uint32_t>::max();
inline constexpr float kAreaRenderTileSize = 10.0f;

struct AreaRenderSourceInfo {
    nw::ObjectType kind = nw::ObjectType::invalid;
    nw::ObjectHandle object{};
    int16_t tile_x = -1;
    int16_t tile_y = -1;
    uint8_t tile_orientation = 0;
    bool static_candidate = false;
    uint8_t body_variant = 0;
    bool main_hand_occupied = false; // Set only on a rig with an attached main-hand model.
    bool off_hand_item = false;
    bool main_hand_item = false;     // Every part attached from the reaching hand slot.
    // Transient replacement geometry is rendered but never owns a tile pick.
    // The suppressed authored tile remains the stable picking source.
    bool tile_preview = false;
    // Cached area-item local pose. All parts share the combined-bottom offset.
    // Zero-initialized for other source kinds and standalone item previews.
    int32_t item_ground_rotation = 0;
    float item_ground_offset = 0.0f;
};

struct ViewerRay {
    glm::vec3 origin{0.0f};
    glm::vec3 direction{0.0f};
};

struct AreaSurfaceTriangle {
    glm::vec3 v0{0.0f};
    glm::vec3 v1{0.0f};
    glm::vec3 v2{0.0f};
};

struct AreaSurfaceRange {
    nw::render::Bounds bounds{};
    uint32_t first_triangle = 0;
    uint32_t triangle_count = 0;
    // Triangles are packed as liquid, other solid, direct-cut, then neighbor-cut.
    uint32_t fadeable_triangle_count = 0; // both cut groups
    uint32_t neighbor_triangle_count = 0; // suffix of the fadeable group
    uint32_t liquid_triangle_count = 0;   // prefix of the solid group
};

struct AreaSurfaceInstance {
    nw::render::Bounds bounds{};
    glm::mat4 root{1.0f};
    glm::mat4 inverse_root{1.0f};
    uint32_t geometry_index = kInvalidAreaRenderRecordIndex;
};

struct AreaSurfaceInstanceUpdate {
    nw::render::Bounds bounds{};
    glm::mat4 root{1.0f};
    uint32_t model_index = kInvalidAreaRenderRecordIndex;
    uint32_t geometry_index = kInvalidAreaRenderRecordIndex;
};

// Dense instance rows are indexed by stable PreviewScene model index. Updates
// must be strictly increasing, in range, and reference a valid geometry row.
// Finite rigid yaw/translation roots are inverted once here. The complete
// batch validates before any row is written.
[[nodiscard]] bool update_area_surface_instances(
    std::span<const AreaSurfaceInstanceUpdate> updates,
    uint32_t geometry_count,
    std::span<AreaSurfaceInstance> instances) noexcept;

enum class AreaSurfaceHitStatus : uint8_t {
    hit,
    miss,
    invalid_input,
};

struct AreaSurfaceHit {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 0.0f, 1.0f};
    float distance = 0.0f;
    uint32_t range_index = kInvalidAreaRenderRecordIndex;
    AreaSurfaceHitStatus status = AreaSurfaceHitStatus::invalid_input;
};

// Batch trace against shared model-local geometry and dense placed-tile rows.
// Geometry ranges and triangles are borrowed immutable arrays; instances own
// world bounds and rigid transforms. hits must match rays in length. Malformed
// protocols produce invalid_input rows without partial results.
void trace_area_surface_instances(
    std::span<const ViewerRay> rays,
    std::span<const AreaSurfaceRange> geometries,
    std::span<const AreaSurfaceTriangle> triangles,
    std::span<const AreaSurfaceInstance> instances,
    std::span<AreaSurfaceHit> hits,
    std::span<const TileCutaway> model_fade_amounts = {}) noexcept;

enum class AreaObjectSelectionStatus : uint8_t {
    hit,
    miss,
    invalid_input,
};

enum class AreaObjectSelectionSource : uint8_t {
    none,
    area_record,
    debug_shape,
};

enum class AreaObjectSelectionTarget : uint8_t {
    object,
    tile,
};

struct AreaObjectSelectionOptions {
    AreaObjectSelectionTarget target = AreaObjectSelectionTarget::object;
    bool triggers_enabled = true;
    bool encounters_enabled = true;
    // Optional dense per-model fade factor span indexed by PreviewScene::static_models.
    // Models with fade > 0.05 skip their tile_fade != 0 primitives so pointer clicks
    // pass through faded roofs and canopies onto objects behind them.
    std::span<const TileCutaway> model_fade_amounts{};
};

struct AreaObjectSelection {
    // Indexes AreaRenderScene rows for area_record and
    // PreviewScene::debug_shape_selection_ranges for debug_shape.
    uint32_t record_index = kInvalidAreaRenderRecordIndex;
    nw::ObjectHandle object{};
    glm::vec3 position{0.0f};
    float distance = 0.0f;
    int16_t tile_x = -1;
    int16_t tile_y = -1;
    nw::ObjectType kind = nw::ObjectType::invalid;
    AreaObjectSelectionSource source = AreaObjectSelectionSource::none;
    AreaObjectSelectionStatus status = AreaObjectSelectionStatus::invalid_input;
};

enum class AreaObjectBoundsStatus : uint8_t {
    found,
    not_found,
    invalid_input,
};

struct AreaObjectBounds {
    nw::render::Bounds bounds{};
    uint32_t record_count = 0;
    AreaObjectBoundsStatus status = AreaObjectBoundsStatus::invalid_input;
};

struct AreaObjectCandidateSelection {
    nw::render::Bounds bounds{};
    nw::ObjectHandle object{};
    glm::vec3 position{0.0f};
    float distance = 0.0f;
    uint32_t candidate_index = kInvalidAreaRenderRecordIndex;
    AreaObjectSelectionStatus status = AreaObjectSelectionStatus::invalid_input;
};

// Click-driven batch selection against the indexed geometry owned by the
// current preview scene. Each query targets either live objects or tiles.
// Object queries include mesh-backed objects, triggers, and encounters. Tile
// hits carry kind/tile coordinates and an invalid object handle. Every hit
// carries its finite world-space intersection position. Trigger and encounter
// hits carry their live object handle and index the scene's cold debug-selection
// sidecar. Bounds reject non-candidates before geometry is read. Invalid rays
// produce invalid_input; stale records, invalid geometry, and rays that cross
// only a bound produce miss. The scene and record cache are borrowed for the
// call.
void select_area_objects(
    std::span<const ViewerRay> rays,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    std::span<AreaObjectSelection> selections,
    AreaObjectSelectionOptions options = {});

// A pointer click is genuinely singular input. Keep it as a count-one wrapper
// over the batch transform so selection policy has one implementation.
[[nodiscard]] AreaObjectSelection select_area_object(
    const ViewerRay& ray,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    AreaObjectSelectionOptions options = {});

// One candidate model already inside the pointer's broad phase. Find its
// closest projected triangle edge within the squared pixel limit. The returned
// sample lies just inside that triangle for the ordinary visibility ray.
[[nodiscard]] std::optional<glm::vec2> nearest_item_sample(
    const PreviewScene& scene, uint32_t model, ModelInstanceHandle instance,
    const glm::mat4& view_projection, glm::vec2 origin, glm::vec2 extent,
    glm::vec2 pointer, float& distance_squared);

// Batch reduction over current area-render record columns. Repeated records
// for one live object (body and attachments) produce one world-space bound.
// Disabled, mismatched, and non-finite records are dropped; malformed columns
// fail without scanning.
[[nodiscard]] AreaObjectBounds collect_area_object_bounds(
    nw::ObjectHandle object,
    std::span<const nw::render::Bounds> bounds,
    std::span<const uint8_t> flags,
    std::span<const nw::ObjectType> kinds,
    std::span<const nw::ObjectHandle> objects) noexcept;

enum class AreaCandidateMode : uint8_t { exact,
    live_interaction };

// Traces each normalized pointer ray against the current rendered triangles.
// In live interaction mode only, a miss can select the nearest visible creature
// part by the ellipsoid inside its bounds. Mesh hits always win. The borrowed
// candidates array is snapshot-local and candidate_index indexes it. Empty batches
// produce misses; invalid, stale, or duplicate handles reject the whole batch.
// The transform does no allocation and does not mutate viewport selection.
void select_area_object_candidates(
    std::span<const ViewerRay> rays,
    std::span<const nw::ObjectHandle> candidates,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    std::span<AreaObjectCandidateSelection> selections,
    std::span<const TileCutaway> model_fade_amounts = {},
    AreaCandidateMode mode = AreaCandidateMode::exact);

// A pointer click is genuinely singular input. Keep it as a count-one wrapper
// over the batch transform so candidate selection has one implementation.
[[nodiscard]] AreaObjectCandidateSelection select_area_object_candidate(
    const ViewerRay& ray,
    std::span<const nw::ObjectHandle> candidates,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    std::span<const TileCutaway> model_fade_amounts = {},
    AreaCandidateMode mode = AreaCandidateMode::exact);

struct AreaRenderSceneStats {
    uint32_t record_count = 0;
    uint32_t static_record_count = 0;
    uint32_t dynamic_record_count = 0;
    uint32_t disabled_record_count = 0;
    uint32_t tile_record_count = 0;
    uint32_t creature_record_count = 0;
    uint32_t door_record_count = 0;
    uint32_t item_record_count = 0;
    uint32_t placeable_record_count = 0;
    uint32_t waypoint_record_count = 0;
    uint32_t unknown_record_count = 0;
    uint32_t selectable_object_record_count = 0;
    uint32_t object_handle_bytes = 0;
    uint32_t opaque_cutout_record_count = 0;
    uint32_t water_record_count = 0;
    uint32_t transparent_record_count = 0;
    uint32_t shadow_caster_record_count = 0;
    uint32_t prepared_draw_count = 0;
    uint32_t surface_range_count = 0;
    uint32_t surface_instance_count = 0;
    uint32_t surface_triangle_count = 0;
    uint32_t surface_bytes = 0;
    uint32_t max_prepared_draws_per_record = 0;
    uint32_t light_index_count = 0;
    uint32_t local_light_count = 0;
    uint32_t dynamic_light_count = 0;
    uint32_t max_light_indices_per_record = 0;
    uint32_t chunk_light_index_count = 0;
    uint32_t max_light_indices_per_chunk = 0;
    uint32_t chunk_count = 0;
    uint32_t nonempty_chunk_count = 0;
    uint32_t max_records_per_chunk = 0;
    uint32_t chunk_width = 0;
    uint32_t chunk_height = 0;
};

struct AreaRenderFrameStats {
    uint32_t visible_record_count = 0;
    uint32_t visible_static_record_count = 0;
    uint32_t visible_dynamic_record_count = 0;
    uint32_t visible_chunk_count = 0;
    uint32_t culled_record_count = 0;
    uint32_t culled_chunk_count = 0;
    uint32_t visibility_culled_record_count = 0;
    uint32_t visibility_culled_chunk_count = 0;
    uint32_t opaque_cutout_record_count = 0;
    uint32_t water_record_count = 0;
    uint32_t transparent_record_count = 0;
    uint32_t shadow_caster_record_count = 0;
    uint32_t visible_prepared_surface_count = 0;
    uint32_t visible_light_count = 0;
    bool uses_cached_draw_lists = false;
};

// CPU phase timings for the most recent stable tile-record batch refresh.
// The cache owns this diagnostic row until the next refresh or full rebuild.
struct AreaTileRecordRefreshStats {
    float prepare_seconds = 0.0f;
    float draw_splice_seconds = 0.0f;
    float surface_protocol_seconds = 0.0f;
    float summary_seconds = 0.0f;
    bool variable_draw_counts = false;
};

struct AreaRenderCullContext {
    glm::mat4 view_projection{1.0f};
    std::span<const uint8_t> visible_chunk_mask;
    bool enabled = false;
    bool chunk_visibility_enabled = false;
};

enum class AreaVisibilityMaskMode : uint8_t {
    radius,
    view_cone,
};

struct AreaVisibilityMaskOptions {
    glm::vec3 camera_position{0.0f};
    glm::vec3 camera_target{0.0f, 1.0f, 0.0f};
    int32_t radius_tiles = -1;
    float half_angle_degrees = 75.0f;
    AreaVisibilityMaskMode mode = AreaVisibilityMaskMode::radius;
};

// Static shadow compatibility, indexed by scene model index. Invalid group
// indices take the scalar path. The renderer rebuilds this flat table when
// prepared records or instanced pipeline availability change. No asset or
// per-frame candidate pointers are retained.
struct AreaShadowBatchCache {
    std::vector<uint32_t> model_group_indices;
    std::vector<uint32_t> group_model_counts;
    uint64_t static_generation = 0;
    uint64_t tile_generation = 0;
    uint64_t rebuild_count = 0;
    uint8_t pipeline_mask = 0;
    bool valid = false;
};

struct AreaSurfaceBatchCache {
    PreparedSurfaceBatches batches;
    uint64_t static_generation = 0;
    uint64_t tile_generation = 0;
    uint64_t rebuild_count = 0;
    bool valid = false;
};

class AreaRenderScene {
public:
    enum RecordFlag : uint8_t {
        render_enabled = 1u << 0u,
        static_candidate = 1u << 1u,
        shadow_caster = 1u << 2u,
        preview_suppressed = 1u << 3u,
        tile_preview = 1u << 4u,
    };

    void clear();
    void rebuild(const PreviewScene& scene);
    // Batch refresh from common ModelInstance runtime state into area record
    // cache fields. Dynamic records copy common world bounds/root/shadow flags;
    // static prepared records keep rebuild-time bounds/root because their
    // prepared draw payload is cached. Stale or mismatched handles are dropped
    // from frame selection by clearing render/shadow flags.
    void refresh_runtime_records(const PreviewScene& scene);
    // Rebuilds the current batch of non-static, unchunked model records while
    // retaining the authored static prefix, prepared draws, chunks, and tile
    // surface cache. PreviewScene owns the input for the call; this cache owns
    // the output until its next update. Every static prefix model must retain
    // its index, instance handle, pass mask, source, and chunk. All following
    // models must be dynamic and unchunked. A mismatched batch rejects without
    // mutation so the caller can use rebuild(). Light topology refresh is paid
    // only by edits that can add, remove, or replace authored model lights.
    [[nodiscard]] bool rebuild_dynamic_records(
        const PreviewScene& scene, bool light_topology_changed);
    // Rebuilds authored record/draw/light metadata after a sorted batch of
    // stable tile model rows changed. Each changed tile updates one dense
    // bounds/transform row. A newly referenced model extracts one shared local
    // geometry row for the whole batch. Invalid or stale protocols reject so
    // the caller can use rebuild().
    [[nodiscard]] bool rebuild_tile_records(
        const PreviewScene& scene,
        std::span<const uint32_t> model_indices);
    // Same stable tile-row transform when the caller replaced local-light
    // rows in place. replaced_model_indices is the sorted subset whose model
    // assets changed; repeated assets share one local geometry row.
    // changed_light_indices is the complete sorted set of stable light rows
    // whose bounds may have changed. Any count/order mismatch rejects before
    // using the protocol.
    [[nodiscard]] bool rebuild_tile_records_with_stable_light_rows(
        const PreviewScene& scene,
        std::span<const uint32_t> model_indices,
        std::span<const uint32_t> replaced_model_indices,
        std::span<const uint32_t> changed_light_indices);
    [[nodiscard]] bool append_tile_preview_records(
        const PreviewScene& scene,
        std::span<const uint32_t> model_indices);
    [[nodiscard]] bool refresh_tile_preview_records(
        const PreviewScene& scene,
        std::span<const uint32_t> model_indices);
    [[nodiscard]] bool remove_tile_preview_records(
        std::span<const uint32_t> model_indices);
    // Batch transform for the current tile-preview coverage. Input is a
    // borrowed model-index span; every index must map to one scene-owned
    // static record. Output replaces the cache-owned record-index batch and
    // its suppression flag bits until the next call or rebuild. Invalid input
    // rejects the complete batch without changing the previous output.
    [[nodiscard]] bool set_tile_preview_suppressed_models(
        std::span<const uint32_t> model_indices);
    void refresh_light_indices(const PreviewScene& scene);

    [[nodiscard]] AreaSurfaceBatchCache& surface_batch_cache() noexcept { return surface_batch_cache_; }
    [[nodiscard]] const AreaSurfaceBatchCache& surface_batch_cache() const noexcept { return surface_batch_cache_; }
    [[nodiscard]] AreaShadowBatchCache& shadow_batch_cache() noexcept { return shadow_batch_cache_; }
    [[nodiscard]] const AreaShadowBatchCache& shadow_batch_cache() const noexcept { return shadow_batch_cache_; }

    [[nodiscard]] bool empty() const noexcept { return model_indices_.empty(); }
    [[nodiscard]] const AreaRenderSceneStats& stats() const noexcept { return stats_; }
    [[nodiscard]] uint64_t static_cache_generation() const noexcept
    {
        return static_cache_generation_;
    }
    [[nodiscard]] uint64_t light_cache_generation() const noexcept
    {
        return light_cache_generation_;
    }
    [[nodiscard]] uint64_t tile_cache_generation() const noexcept
    {
        return tile_cache_generation_;
    }
    [[nodiscard]] const AreaTileRecordRefreshStats& last_tile_record_refresh_stats() const noexcept
    {
        return last_tile_record_refresh_stats_;
    }
    [[nodiscard]] bool has_scene_bounds() const noexcept { return has_scene_bounds_; }
    [[nodiscard]] const nw::render::Bounds& scene_bounds() const noexcept { return scene_bounds_; }
    [[nodiscard]] std::span<const uint32_t> model_indices() const noexcept { return model_indices_; }
    [[nodiscard]] uint32_t record_index_for_render_model(uint32_t model_index) const noexcept
    {
        return model_index < render_model_record_indices_.size()
            ? render_model_record_indices_[model_index]
            : kInvalidAreaRenderRecordIndex;
    }
    [[nodiscard]] std::span<const nw::render::ModelInstanceHandle> model_instance_handles() const noexcept
    {
        return model_instance_handles_;
    }
    [[nodiscard]] std::span<const nw::render::Bounds> bounds() const noexcept { return bounds_; }
    [[nodiscard]] std::span<const glm::mat4> root_transforms() const noexcept { return root_transforms_; }
    [[nodiscard]] std::span<const uint8_t> pass_masks() const noexcept { return pass_masks_; }
    [[nodiscard]] std::span<const uint8_t> flags() const noexcept { return flags_; }
    [[nodiscard]] std::span<const uint32_t> chunk_ids() const noexcept { return chunk_ids_; }
    [[nodiscard]] std::span<const nw::ObjectType> kinds() const noexcept { return kinds_; }
    [[nodiscard]] std::span<const nw::ObjectHandle> object_handles() const noexcept { return object_handles_; }
    [[nodiscard]] std::span<const int16_t> tile_xs() const noexcept { return tile_xs_; }
    [[nodiscard]] std::span<const int16_t> tile_ys() const noexcept { return tile_ys_; }
    [[nodiscard]] std::span<const uint32_t> chunk_offsets() const noexcept { return chunk_offsets_; }
    [[nodiscard]] std::span<const uint32_t> chunk_record_indices() const noexcept { return chunk_record_indices_; }
    [[nodiscard]] std::span<const nw::render::Bounds> chunk_bounds() const noexcept { return chunk_bounds_; }
    [[nodiscard]] std::span<const uint8_t> chunk_has_bounds() const noexcept { return chunk_has_bounds_; }
    [[nodiscard]] std::span<const AreaSurfaceRange> surface_ranges() const noexcept { return surface_geometry_ranges_; }
    [[nodiscard]] std::span<const AreaSurfaceTriangle> surface_triangles() const noexcept { return surface_geometry_triangles_; }
    [[nodiscard]] std::span<const AreaSurfaceInstance> surface_instances() const noexcept { return surface_instances_; }
    [[nodiscard]] AreaSurfaceHit trace_surface(
        const ViewerRay& ray,
        std::span<const TileCutaway> model_fade_amounts = {}) const noexcept;
    [[nodiscard]] const nw::render::PreparedModelDrawList& prepared_model_draw_list() const noexcept
    {
        return prepared_model_draws_;
    }
    [[nodiscard]] const nw::render::PreparedModelDrawRangeList& prepared_model_draw_ranges() const noexcept
    {
        return prepared_model_draw_ranges_;
    }
    [[nodiscard]] const nw::render::PreparedModelSurfaceDrawList& prepared_model_surface_draws() const noexcept
    {
        return prepared_model_surface_draws_;
    }
    // Indexed by cached prepared range; rebuilt with the source surfaces.
    // Invalid caster range indices are skipped and counted by the summary.
    [[nodiscard]] std::span<const uint8_t> prepared_shadow_ranges() const noexcept
    {
        return prepared_shadow_ranges_;
    }
    [[nodiscard]] const nw::render::PreparedModelSurfaceShadowRangeStats& prepared_shadow_range_stats() const noexcept
    {
        return prepared_shadow_range_stats_;
    }
    [[nodiscard]] const nw::render::PreparedModelSurfaceMaterialStats& prepared_surface_materials() const noexcept
    {
        return prepared_surface_material_bindings_.materials;
    }
    [[nodiscard]] const nw::render::PreparedModelSurfaceMaterialBindingStats& prepared_surface_material_bindings() const noexcept
    {
        return prepared_surface_material_bindings_;
    }
    [[nodiscard]] std::span<const nw::render::PreparedModelDraw> prepared_model_draws_for_record(
        uint32_t record_index) const noexcept;
    [[nodiscard]] std::span<const nw::render::PreparedModelSurfaceDraw> prepared_model_surface_draws_for_record(
        uint32_t record_index) const noexcept;
    // Common surface index protocol: the surface records remain owned by
    // prepared_model_surface_draws_. These sorted uint32_t indices provide a
    // renderer-facing pass stream without disturbing record-grouped offsets.
    [[nodiscard]] std::span<const uint32_t> prepared_surface_indices() const noexcept
    {
        return prepared_surface_indices_;
    }
    [[nodiscard]] std::span<const uint32_t> opaque_prepared_surface_indices() const noexcept;
    [[nodiscard]] std::span<const uint32_t> cutout_prepared_surface_indices() const noexcept;
    [[nodiscard]] std::span<const uint32_t> opaque_cutout_prepared_surface_indices() const noexcept;
    [[nodiscard]] std::span<const uint32_t> water_prepared_surface_indices() const noexcept;
    [[nodiscard]] std::span<const uint32_t> transparent_prepared_surface_indices() const noexcept;
    // Only populated when static tile details need to blend beneath water.
    [[nodiscard]] std::span<const uint32_t> submerged_surface_indices() const noexcept { return submerged_surface_indices_; }
    [[nodiscard]] std::span<const uint32_t> remaining_transparent_surface_indices() const noexcept { return remaining_transparent_surface_indices_; }
    [[nodiscard]] std::span<const uint32_t> light_indices() const noexcept { return light_indices_; }
    [[nodiscard]] std::span<const uint32_t> dynamic_light_indices() const noexcept { return dynamic_light_indices_; }
    [[nodiscard]] std::span<const uint32_t> light_indices_for_record(uint32_t record_index) const noexcept;
    [[nodiscard]] std::span<const uint32_t> chunk_light_indices() const noexcept { return chunk_light_indices_; }
    [[nodiscard]] std::span<const uint32_t> light_indices_for_chunk(uint32_t chunk_id) const noexcept;

private:
    void rebuild_records(const PreviewScene& scene,
        bool build_surface_cache, bool build_light_cache);
    [[nodiscard]] bool rebuild_tile_records_impl(
        const PreviewScene& scene,
        std::span<const uint32_t> model_indices,
        std::span<const uint32_t> replaced_model_indices,
        std::span<const uint32_t> changed_light_indices,
        bool stable_light_rows);
    [[nodiscard]] bool refresh_stable_tile_record_rows(
        const PreviewScene& scene,
        std::span<const uint32_t> model_indices,
        bool surface_protocol_changed);
    void rebuild_record_summaries(const PreviewScene& scene);
    void refresh_record_bounds_summaries() noexcept;
    void refresh_prepared_surface_protocol_stats();
    void split_submerged_surfaces(const PreviewScene& scene);
    void refresh_surface_stats() noexcept;
    [[nodiscard]] bool rebuild_stable_light_indices(
        const PreviewScene& scene,
        std::span<const uint32_t> old_offsets,
        std::span<const uint32_t> old_indices,
        std::span<const uint32_t> changed_model_indices,
        std::span<const uint32_t> changed_light_indices);
    void rebuild_dynamic_light_indices(const PreviewScene& scene);
    void rebuild_chunk_light_indices();

    std::vector<uint32_t> model_indices_;
    std::vector<uint32_t> render_model_record_indices_;
    std::vector<nw::render::ModelInstanceHandle> model_instance_handles_;
    std::vector<nw::render::Bounds> bounds_;
    std::vector<glm::mat4> root_transforms_;
    std::vector<uint8_t> pass_masks_;
    std::vector<uint8_t> flags_;
    std::vector<uint32_t> preview_suppressed_record_indices_;
    std::vector<uint32_t> chunk_ids_;
    std::vector<nw::ObjectType> kinds_;
    std::vector<nw::ObjectHandle> object_handles_;
    std::vector<int16_t> tile_xs_;
    std::vector<int16_t> tile_ys_;
    std::vector<nw::render::Bounds> chunk_bounds_;
    std::vector<uint8_t> chunk_has_bounds_;
    std::vector<uint32_t> chunk_offsets_;
    std::vector<uint32_t> chunk_record_indices_;
    std::vector<std::shared_ptr<nw::render::RenderModel>> surface_geometry_models_;
    std::vector<uint32_t> surface_geometry_use_counts_;
    std::vector<AreaSurfaceRange> surface_geometry_ranges_;
    std::vector<AreaSurfaceTriangle> surface_geometry_triangles_;
    std::vector<AreaSurfaceInstance> surface_instances_;
    nw::render::PreparedModelDrawList prepared_model_draws_;
    nw::render::PreparedModelDrawRangeList prepared_model_draw_ranges_;
    nw::render::PreparedModelSurfaceDrawList prepared_model_surface_draws_;
    std::vector<uint8_t> prepared_shadow_ranges_;
    nw::render::PreparedModelSurfaceShadowRangeStats prepared_shadow_range_stats_{};
    nw::render::PreparedModelSurfaceMaterialBindingStats prepared_surface_material_bindings_{};
    std::vector<uint32_t> prepared_surface_offsets_;
    std::vector<uint32_t> prepared_surface_indices_;
    std::array<uint32_t, 5> prepared_surface_pass_offsets_{};
    std::vector<uint32_t> submerged_surface_indices_;
    std::vector<uint32_t> remaining_transparent_surface_indices_;
    std::vector<uint32_t> light_index_offsets_;
    std::vector<uint32_t> light_indices_;
    std::vector<uint32_t> dynamic_light_indices_;
    std::vector<uint32_t> chunk_light_index_offsets_;
    std::vector<uint32_t> chunk_light_indices_;
    nw::render::Bounds scene_bounds_{};
    AreaRenderSceneStats stats_{};
    AreaTileRecordRefreshStats last_tile_record_refresh_stats_{};
    uint64_t static_cache_generation_ = 0;
    AreaShadowBatchCache shadow_batch_cache_;
    AreaSurfaceBatchCache surface_batch_cache_;
    uint64_t light_cache_generation_ = 0;
    uint64_t tile_cache_generation_ = 0;
    bool has_scene_bounds_ = false;
    bool surface_cache_complete_ = false;
};

// The active viewport selection is a true singleton. Tile hits retain their
// exact triangle intersection, while this derives a stable 10x10 m cell
// footprint spanning the rendered tile's vertical bounds, with at least one
// metre above its authored elevation. Stale, mismatched, disabled, or
// non-finite records have no outline.
[[nodiscard]] std::optional<nw::render::Bounds> area_tile_selection_bounds(
    const AreaObjectSelection& selection,
    const AreaRenderScene& records) noexcept;

class AreaRenderFrame {
public:
    void clear();
    void reserve_for_scene(const AreaRenderScene& scene);

    [[nodiscard]] const AreaRenderFrameStats& stats() const noexcept { return stats_; }
    [[nodiscard]] std::span<const uint32_t> visible_record_indices() const noexcept { return visible_record_indices_; }
    [[nodiscard]] bool has_visible_bounds() const noexcept { return has_visible_bounds_; }
    [[nodiscard]] const nw::render::Bounds& visible_bounds() const noexcept { return visible_bounds_; }
    [[nodiscard]] bool has_shadow_caster_bounds() const noexcept { return has_shadow_caster_bounds_; }
    [[nodiscard]] const nw::render::Bounds& shadow_caster_bounds() const noexcept { return shadow_caster_bounds_; }
    [[nodiscard]] std::span<const uint32_t> opaque_cutout_record_indices() const noexcept
    {
        return opaque_cutout_record_indices_;
    }
    [[nodiscard]] std::span<const uint32_t> water_record_indices() const noexcept { return water_record_indices_; }
    [[nodiscard]] std::span<const uint32_t> transparent_record_indices() const noexcept
    {
        return transparent_record_indices_;
    }
    [[nodiscard]] std::span<const uint32_t> shadow_caster_record_indices() const noexcept
    {
        return shadow_caster_record_indices_;
    }
    [[nodiscard]] std::span<const nw::render::ModelInstanceHandle> visible_dynamic_render_model_instance_handles() const noexcept
    {
        return visible_dynamic_render_model_instance_handles_;
    }
    [[nodiscard]] std::span<const uint32_t> visible_light_indices() const noexcept
    {
        return visible_light_indices_;
    }
    [[nodiscard]] bool uses_filtered_light_indices() const noexcept { return filtered_light_indices_valid_; }
    [[nodiscard]] std::span<const uint32_t> visible_prepared_surface_indices() const noexcept
    {
        return cached_draw_scene_ ? cached_draw_scene_->prepared_surface_indices() : visible_prepared_surface_indices_;
    }
    [[nodiscard]] std::span<const uint32_t> visible_opaque_prepared_surface_indices() const noexcept;
    [[nodiscard]] std::span<const uint32_t> visible_cutout_prepared_surface_indices() const noexcept;
    [[nodiscard]] std::span<const uint32_t> visible_opaque_cutout_prepared_surface_indices() const noexcept;
    [[nodiscard]] std::span<const uint32_t> visible_water_prepared_surface_indices() const noexcept;
    [[nodiscard]] std::span<const uint32_t> visible_transparent_prepared_surface_indices() const noexcept;
    [[nodiscard]] bool uses_cached_draw_lists() const noexcept { return cached_draw_scene_ != nullptr; }
    [[nodiscard]] bool filters_cached_draw_records() const noexcept
    {
        return filters_cached_draw_records_;
    }
    [[nodiscard]] bool record_visible(uint32_t record_index) const noexcept
    {
        return record_index < record_marks_.size()
            && record_marks_[record_index] == record_mark_generation_;
    }

private:
    friend void prepare_area_frame(
        const AreaRenderScene& scene,
        AreaRenderFrame& frame,
        const AreaRenderCullContext& cull);

    std::vector<uint32_t> visible_record_indices_;
    std::vector<uint32_t> visible_chunk_indices_;
    std::vector<uint32_t> opaque_cutout_record_indices_;
    std::vector<uint32_t> water_record_indices_;
    std::vector<uint32_t> transparent_record_indices_;
    std::vector<uint32_t> shadow_caster_record_indices_;
    std::vector<nw::render::ModelInstanceHandle> visible_dynamic_render_model_instance_handles_;
    std::vector<uint32_t> visible_light_indices_;
    std::vector<uint32_t> visible_prepared_surface_indices_;
    std::array<uint32_t, 5> visible_prepared_surface_pass_offsets_{};
    std::vector<uint32_t> record_marks_;
    std::vector<uint32_t> chunk_marks_;
    std::vector<uint32_t> light_marks_;
    nw::render::Bounds visible_bounds_{};
    nw::render::Bounds shadow_caster_bounds_{};
    const AreaRenderScene* cached_draw_scene_ = nullptr;
    AreaRenderFrameStats stats_{};
    uint32_t record_mark_generation_ = 1;
    uint32_t mark_generation_ = 1;
    uint32_t light_mark_generation_ = 1;
    bool has_visible_bounds_ = false;
    bool has_shadow_caster_bounds_ = false;
    bool filtered_light_indices_valid_ = false;
    bool filters_cached_draw_records_ = false;
};

[[nodiscard]] std::string_view area_render_record_kind_label(nw::ObjectType kind) noexcept;
[[nodiscard]] bool should_use_sorted_area_static_surface_lists(
    uint32_t visible_prepared_surface_count,
    uint32_t total_prepared_surface_count) noexcept;
size_t rebuild_area_visibility_mask(
    const AreaRenderScene& scene,
    const AreaVisibilityMaskOptions& options,
    std::vector<uint8_t>& mask);
void prepare_area_frame(
    const AreaRenderScene& scene,
    AreaRenderFrame& frame,
    const AreaRenderCullContext& cull = {});

} // namespace nw::render::viewer
