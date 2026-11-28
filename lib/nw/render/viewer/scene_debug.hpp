#pragma once

#include <nw/gfx/gfx.hpp>
#include <nw/objects/ObjectHandle.hpp>
#include <nw/render/area_tile_grid.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include <glm/glm.hpp>

namespace nw::render {
struct Bounds;
struct RenderContext;
class ShaderProvider;
} // namespace nw::render

namespace nw {
struct Encounter;
struct ObjectSoundDisplay;
struct ObjectSpawnPoint;
struct Sound;
struct Store;
struct Trigger;
struct Waypoint;
} // namespace nw

namespace nw::render::viewer {

struct PreviewScene;
struct ObjectVisualRefreshResult;
struct DebugShapeVertex;
struct SoundDebugDotInstance;
enum class DebugShapeCategory : uint8_t;

// Borrowed values for one overlay batch; no native object or component reads.
struct PreparedObjectOverlay {
    nw::ObjectHandle object;
    glm::vec3 position{0.0f};
    glm::mat4 placement{1.0f};
    std::span<const glm::vec3> points;
    std::span<const nw::ObjectSpawnPoint> spawns;
    std::span<const nw::ObjectSoundDisplay> sound; // Empty or one row.
    float highlight_height = 0.0f;
    bool marker_model_loaded = false;
    std::string_view spawn_model;
    float spawn_scale = 1.0f;
};

// Replaces only overlay arrays after successful staging. Input bounds and
// identities reject before generation; optional missing marker sources omit
// their markers as in the native consumer. No GPU work or native ownership.
bool build_object_overlays(std::span<const PreparedObjectOverlay> input,
    PreviewScene& output, std::string& diagnostic);

struct DebugShapeOptions {
    bool enabled = true;
    bool triggers = true;
    bool encounters = true;
};

class SceneDebugRenderer {
public:
    explicit SceneDebugRenderer(nw::gfx::Context* ctx) noexcept;
    ~SceneDebugRenderer();

    [[nodiscard]] bool initialize(nw::render::ShaderProvider& shader_provider);

    void render_debug_grid(nw::gfx::CommandList* cmd, const PreviewScene& scene, const nw::render::RenderContext& ctx,
        float spacing, float major_interval, float minor_width, float major_width, float opacity, float z_offset);
    void render_debug_shapes(nw::gfx::CommandList* cmd, const PreviewScene& scene, const nw::render::RenderContext& ctx,
        DebugShapeOptions options = {});
    void render_transient_debug_shapes(
        nw::gfx::CommandList* cmd,
        std::span<const DebugShapeVertex> vertices,
        std::span<const uint32_t> indices,
        uint64_t revision,
        bool depth_test,
        const nw::render::RenderContext& ctx);
    void render_tile_grid_debug_shapes(
        nw::gfx::CommandList* cmd,
        std::span<const AreaTileGridVertex> vertices,
        std::span<const uint32_t> indices,
        uint64_t revision,
        const nw::render::RenderContext& ctx,
        glm::uvec2 viewport_size);
    void render_selection_bounds(
        nw::gfx::CommandList* cmd,
        const nw::render::Bounds& bounds,
        const nw::render::RenderContext& ctx,
        const glm::vec4& color);

private:
    void render_debug_shape_batch(
        nw::gfx::CommandList* cmd,
        std::span<const DebugShapeVertex> vertices,
        std::span<const uint32_t> indices,
        const nw::render::RenderContext& ctx,
        nw::gfx::Handle<nw::gfx::Pipeline> pipeline,
        nw::gfx::Handle<nw::gfx::Buffer>& vertex_buffer,
        size_t& vertex_capacity,
        nw::gfx::Handle<nw::gfx::Buffer>& index_buffer,
        size_t& index_capacity,
        uint64_t revision = 0,
        uint64_t* uploaded_revision = nullptr);
    void render_sound_debug_dots(
        nw::gfx::CommandList* cmd,
        std::span<const SoundDebugDotInstance> instances,
        const nw::render::RenderContext& ctx);

    nw::gfx::Context* ctx_ = nullptr;
    nw::gfx::Handle<nw::gfx::Pipeline> debug_grid_pipeline_;
    nw::gfx::Handle<nw::gfx::Pipeline> debug_shape_pipeline_;
    nw::gfx::Handle<nw::gfx::Pipeline> xray_debug_shape_pipeline_;
    nw::gfx::Handle<nw::gfx::Pipeline> tile_grid_pipeline_;
    nw::gfx::Handle<nw::gfx::Pipeline> sound_debug_dot_pipeline_;
    nw::gfx::Handle<nw::gfx::Buffer> debug_grid_vertices_;
    nw::gfx::Handle<nw::gfx::Buffer> debug_grid_indices_;
    nw::gfx::Handle<nw::gfx::Buffer> debug_shape_vertices_;
    nw::gfx::Handle<nw::gfx::Buffer> debug_shape_indices_;
    nw::gfx::Handle<nw::gfx::Buffer> transient_debug_shape_vertices_;
    nw::gfx::Handle<nw::gfx::Buffer> transient_debug_shape_indices_;
    nw::gfx::Handle<nw::gfx::Buffer> tile_grid_debug_shape_vertices_;
    nw::gfx::Handle<nw::gfx::Buffer> tile_grid_debug_shape_indices_;
    nw::gfx::Handle<nw::gfx::Buffer> selection_bounds_vertices_;
    nw::gfx::Handle<nw::gfx::Buffer> selection_bounds_indices_;
    nw::gfx::Handle<nw::gfx::Buffer> sound_debug_dot_vertices_;
    nw::gfx::Handle<nw::gfx::Buffer> sound_debug_dot_indices_;
    nw::gfx::Handle<nw::gfx::Buffer> sound_debug_dot_instances_;
    size_t debug_grid_vertex_capacity_ = 0;
    size_t debug_grid_index_capacity_ = 0;
    size_t debug_shape_vertex_capacity_ = 0;
    size_t debug_shape_index_capacity_ = 0;
    size_t transient_debug_shape_vertex_capacity_ = 0;
    size_t transient_debug_shape_index_capacity_ = 0;
    size_t tile_grid_debug_shape_vertex_capacity_ = 0;
    size_t tile_grid_debug_shape_index_capacity_ = 0;
    size_t sound_debug_dot_instance_capacity_ = 0;
    uint64_t uploaded_transient_debug_shape_revision_ = UINT64_MAX;
    uint64_t uploaded_tile_grid_debug_shape_revision_ = UINT64_MAX;
};

void append_debug_triangle(PreviewScene& scene, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c,
    const glm::vec4& color);
void append_debug_segment(PreviewScene& scene, const glm::vec3& a, const glm::vec3& b, const glm::vec4& color,
    float width);
uint32_t append_debug_shape_range(PreviewScene& scene, DebugShapeCategory category, size_t first_index);
bool append_trigger_debug_geometry(PreviewScene& scene, const nw::Trigger& trigger);
bool append_encounter_debug_geometry(PreviewScene& scene, const nw::Encounter& encounter);
bool append_debug_geometry(PreviewScene& destination, const PreviewScene& source);
// Replace overlays for a batch of live area Encounters/Sounds. Inputs are borrowed
// for the call; staged arrays publish only on success. Duplicate/stale/wrong-area
// handles or malformed ranges reject, leaving the scene unchanged. No model,
// light, particle, animation or GPU-resource lifetime changes occur.
[[nodiscard]] ObjectVisualRefreshResult refresh_area_debug_geometry(
    PreviewScene& scene, std::span<const nw::ObjectHandle> objects);
// Replace overlay rows owned by the supplied identities with staged geometry.
// Removed identities may be stale. No kernel objects are dereferenced. The
// caller owns replacement for this call; only validated arrays are published.
[[nodiscard]] ObjectVisualRefreshResult replace_area_debug_geometry(
    PreviewScene& scene, std::span<const nw::ObjectHandle> objects,
    const PreviewScene& replacement, bool replace_lights = false);
// Batch overlay handoff for 1..16 prepared external owners. Replacement scenes
// are borrowed and unchanged; displaced scenes must have matching owners.
// Stage vertices, dots, draw/picking ranges together, then publish atomically.
// Reject foreign/unowned geometry or malformed ranges without changing outputs.
// Models, lights, GPU resources and native objects are untouched.
[[nodiscard]] ObjectVisualRefreshResult exchange_area_debug_geometry(PreviewScene& area,
    std::span<const std::unique_ptr<PreviewScene>> replacements,
    std::span<std::unique_ptr<PreviewScene>> displaced);
bool append_sound_debug_geometry(
    PreviewScene& scene,
    const nw::Sound& sound,
    const nw::ObjectSoundDisplay* visual,
    bool marker_model_loaded);
bool append_store_debug_geometry(PreviewScene& scene, const nw::Store& store);
bool append_waypoint_debug_geometry(PreviewScene& scene, const nw::Waypoint& waypoint);

} // namespace nw::render::viewer
