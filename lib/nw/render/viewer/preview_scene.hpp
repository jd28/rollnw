#pragma once

#include "area_render_scene.hpp"
#include "preview_load_report.hpp"
#include "preview_nwn_creature.hpp"
#include "preview_render_resources.hpp"
#include "scene_debug.hpp"
#include "water_shore.hpp"

#include <nw/model/mdl_particle_import.hpp>
#include <nw/render/gltf/import_gltf.hpp>
#include <nw/render/model_instance_attachment.hpp>
#include <nw/render/nwn/model_loader.hpp>
#include <nw/render/particle_compile.hpp>
#include <nw/render/particle_def.hpp>
#include <nw/render/particle_system.hpp>

#include <nw/objects/Area.hpp>
#include <nw/objects/AreaTransforms.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectDisplay.hpp>

#include <absl/container/flat_hash_map.h>

#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <glm/glm.hpp>

namespace nw::render::viewer {

using nw::render::Bounds;
using nw::render::gltf::ImportGltfDesc;

enum class PreferredModelAnimationContext {
    sequence_effect,
    particle_preview,
    hold,
};

struct PreviewSceneLoadOptions {
    nw::ObjectVisualRenderMode visual_render_mode = nw::ObjectVisualRenderMode::toolset;
    bool area_object_editing = false;
};

// Setup-only owned visual rows and borrowed overlay payloads. Recipe edges are
// indices; UINT32_MAX means absent. No native pool identity is resolved.
struct PreparedAreaObject {
    ObjectVisualState visual;
    AreaObjectTransformInput spatial;
    int32_t ground_rotation = 0;
    uint32_t creature = UINT32_MAX, helper = UINT32_MAX;
    bool helper_available = false, has_overlay = false;
    PreparedObjectOverlay overlay;
    std::string_view visual_error;
};
struct PreparedAreaVisual {
    int32_t width = 0, height = 0;
    AreaFlags flags = AreaFlags::none;
    AreaWeather weather;
    float tile_height = 0.0f;
    std::span<const AreaTile> tiles;
    std::span<const std::string> tile_model_names;
    std::span<const uint32_t> tile_models; // UINT32_MAX is void/no model.
    std::span<const PreparedAreaObject> objects;
    std::span<const CreatureModelBinding> creatures;
    std::span<const ToolsetModelDisplay> helpers;
    std::span<const WeatherKey> weather_track{};
};

// Call-borrowed standalone helper values. Model placement is neutral as in live
// standalone previews; position is used only by Sound/Store overlays.
struct PreparedHelperVisual {
    ObjectHandle owner{};
    std::string_view model, diagnostic;
    glm::vec3 position{0};
    ObjectSoundDisplay sound;
    int32_t appearance = -1;
    bool available = false;
};

struct PreviewRuntimeModelReport {
    std::string owner;
    uint32_t model_index = std::numeric_limits<uint32_t>::max();
    bool instance_handle_valid = false;
    bool instance_present = false;
    bool visible = false;
    size_t primitive_count = 0;
    size_t skinned_primitive_count = 0;
    size_t skin_count = 0;
    size_t skeleton_count = 0;
    size_t animation_count = 0;
    size_t particle_system_count = 0;
    uint32_t selected_clip_index = std::numeric_limits<uint32_t>::max();
    std::string selected_clip_name;
    float clip_time = 0.0f;
    bool animation_enabled = false;
    bool animation_backend_ready = false;
    bool animation_looping = false;
    size_t skin_matrix_table_count = 0;
    size_t skin_matrix_row_count = 0;
    size_t attachment_node_count = 0;
    size_t valid_attachment_node_count = 0;
    size_t scene_particle_system_count = 0;
    size_t scene_particle_emitter_count = 0;
    size_t scene_particle_active_emitter_count = 0;
    uint32_t scene_particle_max_particles_total = 0;
    size_t scene_particle_event_count = 0;
    size_t scene_particle_live_particle_count = 0;
};

struct PreviewRuntimeModelReports {
    // Batch transform contract:
    // input layout: scene-owned RenderModel assets, common ModelInstance
    // handles, live SceneParticleSystem rows, and optional frame-owned prepared
    // skin table stats. output layout: caller-owned flat rows keyed by
    // model_index. owner/lifetime: strings and counts are copied into the
    // returned report; no pointers into the scene escape. valid ranges:
    // model_index is the static_models index, or uint32 max when unavailable;
    // selected_clip_index is uint32 max when no selected clip can be named.
    // Missing/stale instances emit a row with instance_present=false and zero
    // runtime-only counts.
    std::vector<PreviewRuntimeModelReport> models;
    size_t render_model_count = 0;
    size_t skinned_model_count = 0;
    size_t animated_model_count = 0;
    size_t animation_enabled_model_count = 0;
    size_t animation_backend_ready_model_count = 0;
    size_t skin_matrix_row_count = 0;
    size_t scene_particle_system_count = 0;
    size_t scene_particle_emitter_count = 0;
    size_t scene_particle_live_particle_count = 0;
    bool prepared_skin_table_available = false;
    nw::render::PreparedRenderModelSkinTableStats prepared_skin_table_stats{};
};

struct SceneParticleDefinition {
    nw::model::ParticleImportResult import;
    nw::render::ParticleCompileResult compiled;
};

struct SceneParticleDefinitionCacheEntry {
    std::weak_ptr<const nw::render::RenderModel> owner;
    // Indexed by ModelAssetParticleSystem row, not animation/model names.
    std::vector<std::weak_ptr<const SceneParticleDefinition>> definitions;
};

struct SceneVisualRecipe {
    std::shared_ptr<const SceneParticleDefinition> particles;
    std::string source_socket;
    std::string target_socket;
    float duration = 0.0f;
    bool burst_up = false;
    std::vector<nwn::EffectLight> lights;
    Resref sound;
    // Optional model-space positions in [sample][emitter] order, including
    // both ends of the clip. Shared by every playback of this recipe.
    std::vector<glm::vec3> emitter_positions;
};

struct SceneCastRecipe {
    float conjure_fraction = -1.0f;
    SceneVisualRecipe conjure;
    SceneVisualRecipe cast;
    std::array<Resref, 2> voices;
    std::string conjure_clip;
    std::string cast_clip;
    // Seconds to hold the final gesture and its light after impact.
    float follow_through = 0.f;
};

// One row per active caster, including phases with sound but no hand
// model. Recovery starts when locomotion takes over from the last pose.
struct SceneCastState {
    ObjectHandle owner{};
    uint64_t key = UINT64_MAX;
    float stage_time = 0.f;
    float duration = 0.f;
    bool releasing = false;
    float recovery = -1.f;
};

struct SceneVisualPlayback {
    ObjectHandle target{};
    glm::vec3 origin{0}, destination{0}, control{0};
    float duration = 0.0f;
    int32_t visual = -1;
    bool traveling = false;
    uint64_t cast_key = UINT64_MAX;
    bool releasing = false;
    float stage_time = 0.0f;
    bool persistent = false;
};

struct SceneParticleSystem {
    explicit SceneParticleSystem(std::shared_ptr<const SceneParticleDefinition> data);
    SceneParticleSystem(SceneParticleSystem&& other) noexcept = default;
    SceneParticleSystem& operator=(SceneParticleSystem&& other) noexcept = default;
    SceneParticleSystem(const SceneParticleSystem&) = delete;
    SceneParticleSystem& operator=(const SceneParticleSystem&) = delete;

    // Model effects follow their owner's transform and visibility. World-space
    // bursts keep both defaults and stay in the area across model exchanges.
    uint32_t owner_model_index = nw::render::kInvalidModelInstanceIndex;
    nw::render::ModelInstanceHandle owner_instance_handle;
    // Retained independently of the scene/cache so animation leases and vector
    // moves preserve system.effect. Moved-from rows are only assigned/destroyed.
    std::shared_ptr<const SceneParticleDefinition> definition;
    // Invariant: system.effect == &definition->compiled.effect.
    nw::render::ParticleSystemInstance system;
    float animation_time = 0.0f;
    float particle_animation_length = 0.0f;
    std::optional<SceneVisualPlayback> playback;
    bool animation_time_initialized = false;
    bool owner_visible_last = true;
};

inline constexpr uint32_t kInvalidSceneModelAttachmentBindingIndex = std::numeric_limits<uint32_t>::max();

struct PreviewSceneRuntimeSyncStats {
    uint32_t render_model_count = 0;
    uint32_t render_model_attachment_binding_count = 0;
    uint32_t render_model_attachment_root_resolved_count = 0;
    uint32_t render_model_attachment_root_failed_count = 0;
};

struct RenderModelAttachmentSetup {
    // Setup-only row. Socket names and this row are borrowed for the duration
    // of attach_render_models; the scene retains only resolved indices, handles,
    // transforms, and policies.
    uint32_t child_model_index = nw::render::kInvalidModelInstanceIndex;
    uint32_t owner_model_index = nw::render::kInvalidModelInstanceIndex;
    std::string_view owner_socket;
    std::string_view child_source_socket;
    glm::mat4 child_local_transform{1.0f};
    float child_local_scale = 1.0f;
    nw::render::ModelAttachmentOrientationPolicy orientation = nw::render::ModelAttachmentOrientationPolicy::socket;
    nw::render::ModelAttachmentSourceOffsetPolicy source_offset = nw::render::ModelAttachmentSourceOffsetPolicy::socket_bind;
};

struct RenderModelAttachmentSetupStats {
    uint32_t input_count = 0;
    uint32_t attached_count = 0;
    uint32_t invalid_model_count = 0;
    uint32_t missing_owner_socket_count = 0;
    uint32_t invalid_transform_count = 0;
    uint32_t invalid_scale_count = 0;
    uint32_t binding_limit_count = 0;
};

struct AreaObjectSpatialUpdateStats {
    uint32_t input_count = 0;
    uint32_t rejected_input_count = 0;
    uint32_t render_model_root_count = 0;
    uint32_t debug_shape_vertex_count = 0;
};

struct AreaObjectModelIndexEntry {
    nw::ObjectHandle object;
    uint32_t model_index = nw::render::kInvalidModelInstanceIndex;
};

enum class AreaObjectPreviewAppendStatus : uint8_t {
    success,
    empty,
    invalid_input,
    failed,
};

struct AreaObjectPreviewAppendResult {
    AreaObjectPreviewAppendStatus status = AreaObjectPreviewAppendStatus::empty;
    uint32_t object_count = 0;
    uint32_t model_count = 0;
    std::string diagnostic;

    [[nodiscard]] bool ok() const noexcept
    {
        return status == AreaObjectPreviewAppendStatus::success;
    }
};

enum class AreaTransientVisualStatus : uint8_t {
    success,
    empty,
    invalid_input,
    failed,
};

struct AreaTransientVisualResult {
    AreaTransientVisualStatus status = AreaTransientVisualStatus::empty;
    uint32_t object_count = 0;
    uint32_t model_count = 0;
    std::string diagnostic;

    [[nodiscard]] bool ok() const noexcept
    {
        return status == AreaTransientVisualStatus::success;
    }
};

struct AreaTilePreviewRow {
    uint32_t tile_index = 0;
    int32_t tile_id = -1;
    int32_t height = 0;
    int32_t orientation = 0;
};

// Borrowed for one batch; SET assets must already be available to synchronous
// model loading. The installed scene owns the original tile/model rows.
struct AreaTilePreviewSource {
    nw::ObjectHandle area{};
    int32_t width = 0;
    int32_t height = 0;
    const nw::Tileset* tileset = nullptr;
};

struct AreaTilePreviewLease {
    // Authored tile rows covered by the transient preview. Their common model
    // instances remain unchanged; the area render frame suppresses these
    // stable rows while drawing the preview batch.
    std::vector<uint32_t> suppressed_tile_model_indices;
    // Object handles identify replacement-model rows for the existing batch
    // removal transform; a suppression-only void preview leaves this empty.
    // These handles do not refer to live kernel objects.
    std::vector<nw::ObjectHandle> preview_objects;
    // Dense scene rows for the retained preview instances. When the next
    // batch uses the same models in the same order, only their transforms and
    // the suppressed authored-row batch change.
    std::vector<uint32_t> preview_model_indices;
    // Keeps the last preview batch's immutable assets alive after its scene
    // rows are removed, through the immediately following commit/undo refresh.
    // The next preview batch replaces these references.
    std::vector<std::shared_ptr<nw::render::RenderModel>> retained_models;
    bool active = false;
};

enum class ObjectVisualRefreshStatus : uint8_t {
    success,
    empty,
    invalid_input,
    failed,
};

struct ObjectVisualRefreshResult {
    ObjectVisualRefreshStatus status = ObjectVisualRefreshStatus::empty;
    uint32_t object_count = 0;
    uint32_t removed_model_count = 0;
    uint32_t added_model_count = 0;
    std::string diagnostic;

    [[nodiscard]] bool ok() const noexcept
    {
        return status == ObjectVisualRefreshStatus::success;
    }
};

struct DebugShapeVertex {
    glm::vec3 position{0.0f};
    glm::vec4 color{0.0f};
};

enum class DebugShapeCategory : uint8_t {
    general,
    light,
    trigger,
    encounter,
    sound,
    store,
    waypoint,
};

struct DebugShapeRange {
    DebugShapeCategory category = DebugShapeCategory::general;
    uint32_t first_index = 0;
    uint32_t index_count = 0;
    // Invalid means always visible; spawn markers require their owner selected.
    nw::ObjectHandle selected_object{};

    [[nodiscard]] bool visible_for(nw::ObjectHandle active_object) const noexcept
    {
        return selected_object.type == nw::ObjectType::invalid || selected_object == active_object;
    }
};

struct DebugShapeSelectionRange {
    Bounds bounds{};
    nw::ObjectHandle object{};
    uint32_t debug_shape_range_index = kInvalidAreaRenderRecordIndex;
    uint32_t first_point = 0;
    uint32_t point_count = 0;
    // Encounter point markers use the zero-based spawn_points array index;
    // their visible number is subindex + 1. UINT32_MAX denotes the footprint.
    uint32_t subindex = UINT32_MAX;
    float plane_z = 0.0f;
    DebugShapeCategory category = DebugShapeCategory::general;
};

// CPU/GPU protocol for the sound-range dot draw. Rows are contiguous and
// consumed by one instanced draw; center_radius.w is strictly positive.
struct SoundDebugDotInstance {
    glm::vec4 center_radius{0.0f};
    glm::vec4 normal{0.0f};
    glm::vec4 color{0.0f};
};

static_assert(std::is_standard_layout_v<SoundDebugDotInstance>);
static_assert(sizeof(SoundDebugDotInstance) == 48);

struct DebugShapeObjectRange {
    nw::ObjectHandle object{};
    glm::vec3 root_position{0.0f};
    uint32_t first_vertex = 0;
    uint32_t vertex_count = 0;
    uint32_t first_sound_dot = 0;
    uint32_t sound_dot_count = 0;
};

struct SceneTileLightSlots {
    uint8_t main1 = 0;
    uint8_t main2 = 0;
    uint8_t source1 = 0;
    uint8_t source2 = 0;
};

enum class SceneLocalLightSource : uint8_t {
    authored_model,
    tile_model,
    placeable_table,
};

inline constexpr uint32_t kInvalidSceneLocalLightModelIndex = std::numeric_limits<uint32_t>::max();

struct SceneLocalLight {
    glm::vec3 position{0.0f};
    float radius = 0.0f;
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
    float base_radius = 0.0f;
    float base_intensity = 1.0f;
    SceneLocalLightSource source = SceneLocalLightSource::authored_model;
    uint32_t model_index = kInvalidSceneLocalLightModelIndex;
    int32_t model_source_node_index = -1;
    nw::ObjectHandle object{}; // Owner of table lights, including objects without a model.
    SceneTileLightSlots tile_light_slots{};
    uint16_t tile_x = 0;
    uint16_t tile_y = 0;
    uint8_t tile_orientation = 0;
    uint8_t dynamic = 0;
    uint8_t affect_dynamic = 0;
    uint8_t ambient_contribution = 0;
    uint8_t casts_shadow = 0;
    uint8_t fading = 0;
};

// Timings for the last live AreaTile batch refresh. Inputs are sorted unique
// tile indices; outputs are the replaced scene rows and their derived caches.
// Durations cover CPU work only and remain zero when validation rejects input.
struct AreaTileRefreshStats {
    uint32_t changed_tile_count = 0;
    uint32_t retained_model_count = 0;
    uint32_t replaced_model_count = 0;
    float model_prepare_seconds = 0.0f;
    float instance_refresh_seconds = 0.0f;
    float light_refresh_seconds = 0.0f;
    float scene_summary_seconds = 0.0f;
    float record_refresh_seconds = 0.0f;
};

struct SceneParticleUpdates;

struct PreviewScene {
    PreviewScene();
    ~PreviewScene();

    PreviewScene(const PreviewScene&) = delete;
    PreviewScene& operator=(const PreviewScene&) = delete;

    // Immutable-by-convention RenderModel assets referenced by indexed common
    // ModelInstance rows. Repeated area tile placements share one uploaded
    // asset; refcounts change only while scenes are built or destroyed, never
    // in the frame traversal.
    std::vector<std::shared_ptr<nw::render::RenderModel>> static_models;
    std::vector<nw::render::ModelInstanceHandle> static_model_instance_handles;
    std::vector<uint32_t> static_model_attachment_binding_indices;
    std::vector<AreaRenderSourceInfo> static_area_model_info;
    // Row-major area tile index -> current model row. Compaction repairs the
    // indices; void tiles and missing models leave an invalid index.
    std::vector<uint32_t> area_tile_model_indices;
    // Last successfully displayed authored rows. Reconciliation reads these
    // only on editor mutations; frame traversal uses the model indices above.
    std::vector<nw::AreaTile> area_tiles;
    std::vector<nw::ObjectHandle> area_objects;
    AreaTileRefreshStats last_area_tile_refresh_stats;
    nw::render::ModelInstanceStore model_instances;
    nw::render::ModelMaterialOverrideStore material_overrides;
    std::unique_ptr<AreaRenderScene> area_render_scene;
    WaterShore water_shore;
    std::vector<nw::render::ModelInstanceAttachmentBinding> model_attachments;
    // Main-thread frame scratch retained across updates. Rows correspond 1:1
    // with model_attachments.
    std::vector<nw::render::ModelAttachmentRootTransformInput> attachment_transform_inputs;
    std::vector<nw::render::ModelAttachmentRootTransformOutput> attachment_transform_outputs;
    // Runtime-update index and retained scratch. The index is rebuilt once
    // after scene topology changes, then spatial updates touch only models
    // owned by the changed object rows and their attachment descendants.
    std::vector<AreaObjectModelIndexEntry> area_object_model_indices;
    std::vector<uint32_t> attachment_owner_offsets;
    std::vector<uint32_t> attachment_owner_binding_indices;
    std::vector<uint32_t> local_light_owner_offsets;
    std::vector<uint32_t> local_light_owner_indices;
    std::vector<uint32_t> spatial_update_model_scratch;
    std::vector<uint32_t> runtime_sync_model_scratch;
    std::vector<uint32_t> runtime_sync_binding_scratch;
    std::vector<uint32_t> particle_rebuild_model_scratch;
    std::vector<nw::ObjectHandle> spatial_update_owner_scratch;
    bool runtime_update_indices_dirty = true;
    // Setup-only weak cache. Full particle rebuilds reread authored payloads;
    // immutable model replacements use a new asset identity. Tick never looks up
    // this table or changes definition reference counts.
    absl::flat_hash_map<const nw::render::RenderModel*, SceneParticleDefinitionCacheEntry> particle_definitions;
    std::vector<SceneParticleSystem> particles;
    absl::flat_hash_map<int32_t, SceneVisualRecipe> visual_recipes;
    absl::flat_hash_map<int32_t, SceneVisualRecipe> attached_recipes;
    absl::flat_hash_map<uint64_t, SceneCastRecipe> cast_recipes;
    std::vector<SceneCastState> casts;
    std::vector<DebugShapeVertex> debug_shape_vertices;
    std::vector<uint32_t> debug_shape_indices;
    std::vector<DebugShapeRange> debug_shape_ranges;
    std::vector<SoundDebugDotInstance> sound_debug_dot_instances;
    std::vector<glm::vec3> debug_shape_selection_points;
    std::vector<DebugShapeSelectionRange> debug_shape_selection_ranges;
    std::vector<DebugShapeObjectRange> debug_shape_object_ranges;
    std::vector<SceneLocalLight> local_lights;
    std::vector<nw::render::LocalLight> render_local_lights;
    std::string hold_animation;
    // A composed gallery has already selected each child's pose/particle state.
    // Installing it must not choose one default animation across all children.
    bool playback_prepared = false;
    size_t vertex_count = 0;
    size_t index_count = 0;
    Bounds bounds{};
    bool is_area = false;
    int area_width = 0;
    int area_height = 0;
    float area_overlay_z = 0.0f;
    nw::AreaFlags area_flags = nw::AreaFlags::none;
    nw::AreaWeather area_weather{};
    std::vector<WeatherKey> weather_track;
    bool has_water = false;
    // Scene-level model provenance. glTF previews are authored with their own
    // lighting baked into the asset and render unlit; NWN and native content
    // needs the viewer to supply lighting. Maintained alongside has_water so no
    // consumer has to re-derive the policy by scanning static_models per frame.
    bool has_gltf_models = false;
    std::vector<PreviewLoadEvent> source_load_events;
    PreviewLoadReport load_report;
    // Loaded scenes own the root used to derive render rows. A replacement area
    // scene borrows that root until ViewerSession completes the ownership transfer.
    // The selected contained object is always non-owning.
    nw::ObjectHandle root_object;
    nw::ObjectHandle active_object;
    bool owns_root_object = true;
    // Presentation identities supplied by an external authority. Never resolve
    // these against the native pool, even if their bits happen to match.
    bool external_object_identities = false;

    // Standalone live-object palette recipe. Each model maps to a resolved
    // visual row, base colors, or an unavailable mapping. Topology changes
    // invalidate the snapshot instead of maintaining an area-wide recipe.
    static constexpr uint32_t palette_row_unavailable = UINT32_MAX;
    static constexpr uint32_t palette_row_base = UINT32_MAX - 1u;
    std::vector<uint32_t> model_palette_rows;
    nw::ObjectVisualState palette_visual;
    uint64_t palette_resource_generation = 0;

    void rebuild_load_report(std::string_view source, std::string_view kind);
    void rebuild_particles(std::string_view animation_name = {});
    // Replaces particle rows only for the borrowed dense model-index batch.
    // Duplicate and out-of-range indices are ignored. Unselected model rows
    // and standalone particle effects retain their live state.
    void rebuild_model_particles(std::span<const uint32_t> model_indices);
    void update(int32_t dt_ms);
    void set_particle_target_point(
        nw::render::ModelInstanceHandle owner_handle, uint32_t owner_model_index, const glm::vec3& target_point);
    Bounds current_bounds() const;
    bool valid_object_identity(nw::ObjectHandle object) const noexcept;
    bool contains_water() const noexcept;
    nw::render::ModelInstance* static_model_instance(size_t model_index) noexcept;
    const nw::render::ModelInstance* static_model_instance(size_t model_index) const noexcept;
    void add(std::unique_ptr<nw::render::RenderModel> model);
    void add(std::shared_ptr<nw::render::RenderModel> model);
    void add_attached(std::unique_ptr<nw::render::RenderModel> model, uint32_t owner_model_index,
        std::string_view owner_socket, std::string_view child_source_socket = {}, float child_local_scale = 1.0f);
    // Resolves setup names for a batch of already-added RenderModel rows and
    // stores only the common indexed attachment protocol. Invalid rows are
    // counted and left unattached; valid rows in the same batch still commit.
    RenderModelAttachmentSetupStats attach_render_models(
        std::span<const RenderModelAttachmentSetup> attachments);
    void add_particle_effect(nw::render::ParticleEffectDef effect);
    void invalidate_runtime_update_indices() noexcept;
    void rebuild_runtime_update_indices();

private:
    std::unique_ptr<SceneParticleUpdates> particle_updates_;
};

// In-process batch contract: borrow stable owner poses/visibility and exclusive
// mutable system rows for this call. Definitions remain shared const; outputs
// (clocks, RNG, particles, events, packets) stay in the same rows and order.
// Disjoint spans may run concurrently; scene edits/rendering must wait for all
// batches. Negative dt clamps to zero, empty spans do nothing, and stale owners
// retain the hidden-owner behavior. Allocation failures propagate; rows already
// updated are not rolled back or retried. Existing definition pointers and
// indexed owner handles avoid copying/migrating independently owned storage.
void update_scene_particles(const PreviewScene& scene,
    std::span<SceneParticleSystem> particles, int32_t dt_ms);

// Updates the complete standalone model/material batch in place. The scene
// owns the snapshot, indices and overrides; visual is borrowed for this call.
// Unchanged geometry/resources and valid palette masks/destinations are
// required. False leaves every material untouched and requests a full reload.
// Color bytes retain the existing shader's palette-row clamping behavior.
bool refresh_object_palettes(PreviewScene& scene, const nw::ObjectVisualState& visual,
    uint64_t resource_generation);

// Batch transform from scene-owned assets into common instance runtime state.
// Inputs are PreviewScene RenderModel rows plus stable instance handles.
// Outputs are common ModelInstance visibility, root transform, world-space
// current bounds, and world-space shadow summary. Stale handles, mismatched
// indices, and missing assets are skipped.
PreviewSceneRuntimeSyncStats sync_model_instance_runtime_state(PreviewScene& scene);
PreviewSceneRuntimeSyncStats sync_model_instance_runtime_state(
    PreviewScene& scene, std::span<const uint32_t> root_model_indices);

// Batch transform from live or preview spatial rows into scene-owned model
// roots. Inputs are borrowed for the call; the scene retains only the resulting
// matrices. Invalid owners, non-finite values, non-positive scales, missing
// objects, and attachment children are skipped. The first valid row wins when
// an owner is repeated.
AreaObjectSpatialUpdateStats update_area_object_spatial_states(
    PreviewScene& scene, std::span<const nw::ObjectSpatialState> spatial_states);

PreviewSceneLoadOptions default_preview_scene_load_options();
std::unique_ptr<PreviewScene> load_preview_scene(PreviewRenderResources& resources, std::string_view source);
std::unique_ptr<PreviewScene> load_preview_scene(
    PreviewRenderResources& resources, std::string_view source, PreviewSceneLoadOptions options);
std::unique_ptr<PreviewScene> load_preview_scene(PreviewRenderResources& resources, std::span<const std::string> sources);
std::unique_ptr<PreviewScene> load_area_scene(PreviewRenderResources& resources, std::string_view area_resref);
// <=16 areas, <=65536 cells/4096 objects/16384 visual rows per area. Inputs
// borrow for this call only; synchronous resource loading requires completed
// publication first. Atomic output replacement, no native objects or ownership.
// Required tiles/rigs fail assembly; optional rows use existing model fallbacks.
bool build_area_visual_scenes(PreviewRenderResources& resources,
    std::span<const PreparedAreaVisual> input,
    std::span<std::unique_ptr<PreviewScene>> output, std::string& diagnostic,
    PreviewSceneLoadOptions options = {});
// 1..16 already-acquired placed objects -> detached external scenes, using the
// same model placement/overlay construction as initial areas. Recipes and input
// borrow for this call; outputs own their render data. No tiles, native object
// lookup or network acquisition. Invalid batches preserve all output slots.
bool build_placed_object_visual_scenes(PreviewRenderResources& resources,
    std::span<const PreparedAreaObject> input, std::span<const CreatureModelBinding> creatures,
    std::span<const ToolsetModelDisplay> helpers, std::span<std::unique_ptr<PreviewScene>> output,
    std::string& diagnostic, PreviewSceneLoadOptions options = {});
std::unique_ptr<PreviewScene> load_area_scene(
    PreviewRenderResources& resources, std::string_view area_resref, PreviewSceneLoadOptions options);
// Builds render rows from an already-instantiated Area without taking ownership.
// ViewerSession transfers ownership only after the replacement scene succeeds.
std::unique_ptr<PreviewScene> build_live_area_scene(
    PreviewRenderResources& resources,
    nw::Area& area,
    std::string_view source,
    PreviewSceneLoadOptions options);
struct AreaTileRefreshRow {
    uint32_t index = 0;
    nw::AreaTile tile;
};
// Explicit received-data path. Source/rows borrow only for this call; changed
// indices are sorted/unique and belong to the installed fixed grid. Assets must
// already be mounted. Uses the same model/light/render-record refresh as native
// editing, without resolving source.area through ObjectManager.
[[nodiscard]] AreaTransientVisualResult refresh_area_tiles(
    PreviewScene& scene, PreviewRenderResources& resources,
    const AreaTilePreviewSource& source, std::span<const AreaTileRefreshRow> rows);
// Replaces a sorted batch of already-committed live area tile rows in place.
// Stable scene model indices and instance handles are retained. Invalid input
// and missing models reject during preparation. Failures during publication
// require the caller to rebuild the complete scene before using it again.
[[nodiscard]] AreaTransientVisualResult refresh_live_area_tiles(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    std::span<const uint32_t> tile_indices);
// Builds render rows from one already-instantiated live object without
// taking ownership. Invalid handles and unsupported object types fail.
std::unique_ptr<PreviewScene> build_live_object_scene(
    PreviewRenderResources& resources,
    nw::ObjectHandle object,
    std::string_view source,
    PreviewSceneLoadOptions options);
// Convert 1..16 detached externally identified scenes to ghosts using instance
// material overrides; shared model assets remain unchanged. Finite opacity (0,1).
// Invalid input preserves all scenes; allocation failure requires discarding
// staging. Call once before insertion. No native lookup or viewport mutation.
bool prepare_object_ghosts(std::span<std::unique_ptr<PreviewScene>> scenes,
    float opacity, std::string& diagnostic);

// Appends detached live Creature/Placeable/Item visuals as one translucent preview
// batch. Inputs are validated and built before the destination scene changes.
[[nodiscard]] AreaObjectPreviewAppendResult append_area_object_previews(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    std::span<const nw::ObjectHandle> objects,
    float opacity,
    PreviewSceneLoadOptions options);
// Replaces the current tile preview with one exact replacement per row and
// suppresses the corresponding authored rows at area-frame submission. Rows
// are a borrowed, strictly increasing row-major tile-index batch; the scene
// owns appended rows until the lease is restored. An active lease with the
// same ordered model layout is repositioned without rebuilding the area
// render cache or changing authored ModelInstance state.
[[nodiscard]] AreaTransientVisualResult update_area_tile_previews(
    PreviewScene& scene, PreviewRenderResources& resources,
    const AreaTilePreviewSource& source,
    std::span<const AreaTilePreviewRow> rows, AreaTilePreviewLease& lease);

[[nodiscard]] AreaTransientVisualResult update_area_tile_previews(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    std::span<const AreaTilePreviewRow> rows,
    AreaTilePreviewLease& lease);
[[nodiscard]] AreaTransientVisualResult restore_area_tile_previews(
    PreviewScene& scene, AreaTilePreviewLease& lease);
// Adds opaque, shadow-casting visuals for detached runtime objects without
// changing editor selection. The scene owns the appended render rows until the
// same object-handle batch is removed.
[[nodiscard]] AreaTransientVisualResult append_area_transient_visuals(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    std::span<const nw::ObjectHandle> objects,
    PreviewSceneLoadOptions options);
// Removes every render row owned by the input handles. Object validity is not
// required, so presentation teardown may follow object-lifetime teardown.
[[nodiscard]] AreaTransientVisualResult remove_area_transient_visuals(
    PreviewScene& scene,
    std::span<const nw::ObjectHandle> objects);
// Replaces visual rows after preparing all additions. source_area explicitly
// identifies detached simulation ownership; invalid defaults to the scene area.
// Removed handles need not be live. The caller owns simulation objects.
[[nodiscard]] ObjectVisualRefreshResult replace_area_object_visuals(
    PreviewScene& scene, PreviewRenderResources& resources,
    std::span<const nw::ObjectHandle> removed,
    std::span<const nw::ObjectHandle> added, PreviewSceneLoadOptions options,
    nw::ObjectHandle source_area = nw::ObjectHandle{});

// Prepared render-owner transforms; no native identity/resource lookup. Place
// 1..16 detached external Creature scenes using matching finite positive spatial
// rows. Invalid input preserves every scene; failure requires discarding them.
[[nodiscard]] ObjectVisualRefreshResult place_prepared_creature_scenes(
    std::span<const AreaObjectTransformInput> transforms,
    std::span<std::unique_ptr<PreviewScene>> scenes);
// Exchange 1..16 external object model visuals with matching area members.
// Input scenes are already placed. On success slots own the displaced visuals,
// ready for restoration through this same path. Owned overlays/picking ranges
// exchange with the models; tiles and unselected owners are retained.
// Invalid input preserves both sides; failed means a partial
// mutation is possible and the caller must clear the area. Prior GPU use must
// have completed before calling. Never owns or looks up native game objects.
[[nodiscard]] ObjectVisualRefreshResult exchange_prepared_area_visuals(
    PreviewScene& area, std::span<std::unique_ptr<PreviewScene>> scenes);
// Apply 1..128 disjoint removals/insertions to an external area. Insertions are
// detached, already placed scenes and are consumed on success. No native lookup.
// Invalid input preserves both sides; failure may partially mutate them and
// requires clearing the area. Prior GPU use must have completed before calling.
[[nodiscard]] ObjectVisualRefreshResult update_prepared_area_memberships(
    PreviewScene& area, std::span<const ObjectHandle> removed,
    std::span<std::unique_ptr<PreviewScene>> inserted);
// Main-thread batch contract: sorted authored membership is compared with
// scene-owned snapshots, and only changed object/tile rows are replaced.
// Stale removed handles are identities only; additions must be live members.
// The scene, unchanged instances and particle playback retain their lifetime.
// Invalid area shape or failed loads return a diagnostic for incremental retry.
[[nodiscard]] ObjectVisualRefreshResult synchronize_area_rows(
    PreviewScene& scene, PreviewRenderResources& resources,
    PreviewSceneLoadOptions options = {});

// Consume already prepared creature visual rows, without native object lookup,
// instantiation or gameplay policy. Input ResRefs and resources remain valid on
// the kernel owner for the call. The input owner handle is not a local lookup.
// Outputs have no native root/active object or ownership; the caller maintains
// presentation identity separately. Model loading retains its normal resource
// warnings/fallbacks. Empty batches succeed; capacity mismatch, invalid flags /
// palettes or failed assembly leave every output unchanged. Resource cache
// acquisitions during staging may survive a failed batch.
// Appearance must resolve in loaded rules. Other row selection and missing
// optional model behavior use the existing NWN adapter: unrelated kinds/slots
// are ignored and body variant 1 selects female, all others select male.
[[nodiscard]] bool build_creature_visual_scenes(
    PreviewRenderResources& resources,
    std::span<const nw::ObjectVisualState> input,
    std::span<std::unique_ptr<PreviewScene>> output,
    std::string& diagnostic,
    PreviewSceneLoadOptions options = {});

// Exact bindings from completed acquisition; no base-rig policy lookup or root
// selection occurs during assembly. Caller validates the resource generation
// at its publication boundary. Mismatched selection/policy rejects atomically.
[[nodiscard]] bool build_creature_visual_scenes(
    PreviewRenderResources& resources,
    std::span<const nw::ObjectVisualState> input,
    std::span<const CreatureModelBinding> models,
    std::span<std::unique_ptr<PreviewScene>> output,
    std::string& diagnostic,
    PreviewSceneLoadOptions options = {});

// Consume 0..16 detached external Creature scenes into the native encounter
// gallery grid. Models, attachments, materials, particles, lights and warnings
// retain their child associations. No native lookup or ownership; the caller
// supplies the gallery's presentation identity. Input ownership is surrendered
// even on failure; output is replaced only after complete composition.
[[nodiscard]] bool compose_creature_gallery_scenes(
    std::vector<std::unique_ptr<PreviewScene>> input,
    std::unique_ptr<PreviewScene>& output, std::string& diagnostic);

// Prepared standalone Item rows reuse the native Item assembler, with no native
// object/rules lookup. No placement/ground rotation is applied. Empty or missing
// optional model sets retain normal warnings/empty scenes. Valid Item identities,
// <=4096 outputs, <=16384 total model rows and valid render metadata are required.
// Output scenes have no native root/ownership; caller supplies external identity.
// Failure preserves all outputs; model cache acquisitions may survive staging.
[[nodiscard]] bool build_item_visual_scenes(PreviewRenderResources& resources,
    std::span<const ObjectVisualState> input,
    std::span<std::unique_ptr<PreviewScene>> output, std::string& diagnostic,
    PreviewSceneLoadOptions options = {});

// Prepared Door/Placeable/Waypoint previews reuse the native blueprint loader.
// <=4096 owners and <=16384 model/light rows; empty batches succeed. Toolset
// Placeables use the neutral pose; received state is never modified. Door and
// Placeable require a loadable first visible model; Waypoint retains the native
// warning/empty fallback. No native object/profile lookup or scene ownership.
// All outputs remain unchanged on failure; staged resource acquisitions may
// survive. The caller publishes resources and supplies external scene identity.
[[nodiscard]] bool build_static_object_visual_scenes(PreviewRenderResources& resources,
    std::span<const ObjectVisualState> input,
    std::span<std::unique_ptr<PreviewScene>> output, std::string& diagnostic,
    PreviewSceneLoadOptions options = {});

// 0..16 distinct Sound/Store/Waypoint owners -> owned external scenes in order.
// Shares native marker/Waypoint assembly, standalone placement and light policy.
// Missing models retain procedural Sound/Store or empty/warning Waypoint scenes.
// No native lookup, rules or root ownership. Validate the whole batch before model
// work; invalid inputs preserve every output (staged cache acquisitions may stay).
[[nodiscard]] bool build_helper_visual_scenes(PreviewRenderResources& resources,
    std::span<const PreparedHelperVisual> input,
    std::span<std::unique_ptr<PreviewScene>> output, std::string& diagnostic);

// Borrowed unique live handles: replace their models and overlays, including
// missing area visuals. Standalone previews accept their single root only.
// Stale, duplicate, non-finite and wrong-area additions reject. Replacement
// assets are staged before mutation; unchanged instances and playback survive.
[[nodiscard]] ObjectVisualRefreshResult refresh_object_visuals(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    std::span<const nw::ObjectHandle> objects,
    PreviewSceneLoadOptions options);
PreviewRuntimeModelReports build_preview_runtime_model_reports(
    const PreviewScene& scene,
    const nw::render::PreparedModelSurfaceDrawList* prepared_surfaces = nullptr);
Lighting studio_preview_lighting();
LightingSpace studio_preview_lighting_space() noexcept;
int32_t compute_particle_prime_ms(const PreviewScene& scene, bool explicit_animation);
std::string_view preferred_model_animation_name(
    const nw::model::Mdl& mdl, PreferredModelAnimationContext context);
} // namespace nw::render::viewer
