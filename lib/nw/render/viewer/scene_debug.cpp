#include "scene_debug.hpp"

#include "preview_object.hpp"
#include "preview_scene.hpp"

#include <nw/gfx/gfx.hpp>
#include <nw/kernel/ModelCache.hpp>
#include <nw/log.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/profiles/nwn1/toolset_visual.hpp>
#include <nw/render/nwn/model_loader.hpp>
#include <nw/render/render_context.hpp>
#include <nw/render/shader_provider.hpp>
#include <nw/util/error_context.hpp>
#include <nw/util/scope_exit.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace nw::render::viewer {

namespace {

constexpr glm::vec4 kEncounterColor{1.0f, 0.18f, 0.72f, 0.9f};

struct DebugGridVertex {
    glm::vec3 position{0.0f};
};

struct SoundDebugDotVertex {
    glm::vec2 position{0.0f};
};

constexpr std::array<SoundDebugDotVertex, 6> kSoundDebugDotVertices{{
    {{1.0f, 0.0f}},
    {{0.5f, 0.8660254f}},
    {{-0.5f, 0.8660254f}},
    {{-1.0f, 0.0f}},
    {{-0.5f, -0.8660254f}},
    {{0.5f, -0.8660254f}},
}};

constexpr std::array<uint16_t, 12> kSoundDebugDotIndices{
    0,
    1,
    2,
    0,
    2,
    3,
    0,
    3,
    4,
    0,
    4,
    5,
};

nw::Location object_spatial_location(const nw::ObjectBase& object)
{
    return nw::kernel::objects().components().location(object.handle());
}

glm::mat4 object_spatial_transform(const nw::ObjectBase& object)
{
    const auto* spatial = nw::kernel::objects().components().find_spatial(
        object.handle());
    return area_object_placement_transform(
        object_spatial_location(object),
        spatial ? spatial->scale : glm::vec3{1.0f});
}

} // namespace

SceneDebugRenderer::SceneDebugRenderer(nw::gfx::Context* ctx) noexcept
    : ctx_(ctx)
{
}

SceneDebugRenderer::~SceneDebugRenderer()
{
    if (sound_debug_dot_instances_.valid()) nw::gfx::destroy_buffer(sound_debug_dot_instances_);
    if (sound_debug_dot_indices_.valid()) nw::gfx::destroy_buffer(sound_debug_dot_indices_);
    if (sound_debug_dot_vertices_.valid()) nw::gfx::destroy_buffer(sound_debug_dot_vertices_);
    if (selection_bounds_indices_.valid()) nw::gfx::destroy_buffer(selection_bounds_indices_);
    if (selection_bounds_vertices_.valid()) nw::gfx::destroy_buffer(selection_bounds_vertices_);
    if (debug_shape_indices_.valid()) nw::gfx::destroy_buffer(debug_shape_indices_);
    if (debug_shape_vertices_.valid()) nw::gfx::destroy_buffer(debug_shape_vertices_);
    if (transient_debug_shape_indices_.valid()) nw::gfx::destroy_buffer(transient_debug_shape_indices_);
    if (transient_debug_shape_vertices_.valid()) nw::gfx::destroy_buffer(transient_debug_shape_vertices_);
    if (tile_grid_debug_shape_indices_.valid()) nw::gfx::destroy_buffer(tile_grid_debug_shape_indices_);
    if (tile_grid_debug_shape_vertices_.valid()) nw::gfx::destroy_buffer(tile_grid_debug_shape_vertices_);
    if (debug_grid_indices_.valid()) nw::gfx::destroy_buffer(debug_grid_indices_);
    if (debug_grid_vertices_.valid()) nw::gfx::destroy_buffer(debug_grid_vertices_);
    if (sound_debug_dot_pipeline_.valid()) nw::gfx::destroy_pipeline(ctx_, sound_debug_dot_pipeline_);
    if (xray_debug_shape_pipeline_.valid()) nw::gfx::destroy_pipeline(ctx_, xray_debug_shape_pipeline_);
    if (tile_grid_pipeline_.valid()) nw::gfx::destroy_pipeline(ctx_, tile_grid_pipeline_);
    if (debug_shape_pipeline_.valid()) nw::gfx::destroy_pipeline(ctx_, debug_shape_pipeline_);
    if (debug_grid_pipeline_.valid()) nw::gfx::destroy_pipeline(ctx_, debug_grid_pipeline_);
}

bool SceneDebugRenderer::initialize(nw::render::ShaderProvider& shader_provider)
{
    if (!ctx_) {
        LOG_F(ERROR, "Scene debug renderer: missing graphics context");
        return false;
    }

    auto vs_debug = shader_provider.get_shader("render_debug_grid.vs.hlsl");
    auto ps_debug = shader_provider.get_shader("render_debug_grid.ps.hlsl");
    if (vs_debug.valid() && ps_debug.valid()) {
        nw::gfx::PipelineDesc debug_desc{};
        debug_desc.vs = vs_debug;
        debug_desc.fs = ps_debug;
        debug_desc.uses_single_texture = false;
        debug_desc.depth_test = true;
        debug_desc.depth_write = false;
        debug_desc.blend_mode = nw::gfx::BlendMode::premultiplied_alpha;
        debug_desc.vertex_stride = sizeof(DebugGridVertex);
        debug_desc.vertex_attributes = {
            {0, offsetof(DebugGridVertex, position), nw::gfx::VertexFormat::Float3},
        };
        debug_grid_pipeline_ = nw::gfx::create_pipeline(ctx_, debug_desc);
        if (!debug_grid_pipeline_.valid()) {
            LOG_F(WARNING, "Failed to create debug grid pipeline");
        }
    }

    auto vs_debug_shape = shader_provider.get_shader("render_debug_shape.vs.hlsl");
    auto ps_debug_shape = shader_provider.get_shader("render_debug_shape.ps.hlsl");
    if (vs_debug_shape.valid() && ps_debug_shape.valid()) {
        nw::gfx::PipelineDesc debug_shape_desc{};
        debug_shape_desc.vs = vs_debug_shape;
        debug_shape_desc.fs = ps_debug_shape;
        debug_shape_desc.uses_single_texture = false;
        debug_shape_desc.depth_test = true;
        debug_shape_desc.depth_write = false;
        debug_shape_desc.blend_mode = nw::gfx::BlendMode::premultiplied_alpha;
        debug_shape_desc.vertex_stride = sizeof(DebugShapeVertex);
        debug_shape_desc.vertex_attributes = {
            {0, offsetof(DebugShapeVertex, position), nw::gfx::VertexFormat::Float3},
            {1, offsetof(DebugShapeVertex, color), nw::gfx::VertexFormat::Float4},
        };
        debug_shape_pipeline_ = nw::gfx::create_pipeline(ctx_, debug_shape_desc);
        if (!debug_shape_pipeline_.valid()) {
            LOG_F(WARNING, "Failed to create debug shape pipeline");
        }
        debug_shape_desc.depth_test = false;
        xray_debug_shape_pipeline_ = nw::gfx::create_pipeline(ctx_, debug_shape_desc);
        if (!xray_debug_shape_pipeline_.valid()) {
            LOG_F(WARNING, "Failed to create x-ray debug shape pipeline");
        }
    }

    auto vs_tile_grid = shader_provider.get_shader(
        "render_area_tile_grid.vs.hlsl");
    if (vs_tile_grid.valid() && ps_debug_shape.valid()) {
        nw::gfx::PipelineDesc tile_grid_desc{};
        tile_grid_desc.vs = vs_tile_grid;
        tile_grid_desc.fs = ps_debug_shape;
        tile_grid_desc.uses_single_texture = false;
        tile_grid_desc.depth_test = true;
        tile_grid_desc.depth_write = false;
        tile_grid_desc.blend_mode
            = nw::gfx::BlendMode::premultiplied_alpha;
        tile_grid_desc.vertex_stride = sizeof(AreaTileGridVertex);
        tile_grid_desc.vertex_attributes = {
            {0, offsetof(AreaTileGridVertex, position),
                nw::gfx::VertexFormat::Float3},
            {1, offsetof(AreaTileGridVertex, opposite),
                nw::gfx::VertexFormat::Float3},
            {2, offsetof(AreaTileGridVertex, extrusion),
                nw::gfx::VertexFormat::Float2},
            {3, offsetof(AreaTileGridVertex, color),
                nw::gfx::VertexFormat::Float4},
        };
        tile_grid_pipeline_
            = nw::gfx::create_pipeline(ctx_, tile_grid_desc);
        if (!tile_grid_pipeline_.valid()) {
            LOG_F(WARNING, "Failed to create area tile grid pipeline");
        }
    }

    auto vs_sound_debug_dot = shader_provider.get_shader("render_sound_debug_dot.vs.hlsl");
    if (vs_sound_debug_dot.valid() && ps_debug_shape.valid()) {
        nw::gfx::BufferDesc vertex_desc{};
        vertex_desc.size = sizeof(kSoundDebugDotVertices);
        vertex_desc.usage = nw::gfx::BufferUsage::Vertex;
        vertex_desc.cpu_visible = true;
        sound_debug_dot_vertices_ = nw::gfx::create_buffer(ctx_, vertex_desc);

        nw::gfx::BufferDesc index_desc{};
        index_desc.size = sizeof(kSoundDebugDotIndices);
        index_desc.usage = nw::gfx::BufferUsage::Index;
        index_desc.cpu_visible = true;
        sound_debug_dot_indices_ = nw::gfx::create_buffer(ctx_, index_desc);

        if (!sound_debug_dot_vertices_.valid()
            || !sound_debug_dot_indices_.valid()) {
            LOG_F(WARNING, "Failed to create sound debug dot geometry buffers");
            return true;
        }
        auto* vertices = nw::gfx::map_buffer(sound_debug_dot_vertices_);
        auto* indices = nw::gfx::map_buffer(sound_debug_dot_indices_);
        if (!vertices || !indices) {
            if (vertices) nw::gfx::unmap_buffer(sound_debug_dot_vertices_);
            if (indices) nw::gfx::unmap_buffer(sound_debug_dot_indices_);
            LOG_F(WARNING, "Failed to map sound debug dot geometry");
        } else {
            std::memcpy(vertices, kSoundDebugDotVertices.data(), sizeof(kSoundDebugDotVertices));
            std::memcpy(indices, kSoundDebugDotIndices.data(), sizeof(kSoundDebugDotIndices));
            nw::gfx::unmap_buffer(sound_debug_dot_vertices_);
            nw::gfx::unmap_buffer(sound_debug_dot_indices_);

            nw::gfx::PipelineDesc sound_dot_desc{};
            sound_dot_desc.vs = vs_sound_debug_dot;
            sound_dot_desc.fs = ps_debug_shape;
            sound_dot_desc.uses_storage_buffer = true;
            sound_dot_desc.storage_buffer_count = 1;
            sound_dot_desc.uses_single_texture = false;
            sound_dot_desc.depth_test = true;
            sound_dot_desc.depth_write = false;
            sound_dot_desc.blend_mode = nw::gfx::BlendMode::premultiplied_alpha;
            sound_dot_desc.vertex_stride = sizeof(SoundDebugDotVertex);
            sound_dot_desc.vertex_attributes = {
                {0, offsetof(SoundDebugDotVertex, position), nw::gfx::VertexFormat::Float2},
            };
            sound_debug_dot_pipeline_ = nw::gfx::create_pipeline(ctx_, sound_dot_desc);
            if (!sound_debug_dot_pipeline_.valid()) {
                LOG_F(WARNING, "Failed to create sound debug dot pipeline");
            }
        }
    }

    return true;
}

namespace {

struct DebugGridConstants {
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::vec4 minor_color{0.0f};
    glm::vec4 major_color{0.0f};
    glm::vec4 grid_params{1.0f, 10.0f, 0.03f, 0.08f};
};

struct DebugShapeConstants {
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
};

struct AreaTileGridConstants {
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::vec4 viewport_line{1.0f, 1.0f, 1.0f, 0.0f};
};

constexpr float kAreaTileGridLineWidthPixels = 1.0f;
constexpr float kAreaTileGridDepthBias = 5.0e-4f;

template <typename Vertex>
bool synchronize_debug_shape_batch(
    nw::gfx::Context* ctx,
    std::span<const Vertex> vertices,
    std::span<const uint32_t> indices,
    nw::gfx::Handle<nw::gfx::Buffer>& vertex_buffer,
    size_t& vertex_capacity,
    nw::gfx::Handle<nw::gfx::Buffer>& index_buffer,
    size_t& index_capacity,
    uint64_t revision,
    uint64_t* uploaded_revision)
{
    if (!ctx || vertices.empty() || indices.empty()
        || indices.size() > std::numeric_limits<uint32_t>::max()) {
        return false;
    }

    const nw::gfx::BufferDesc vertex_desc{
        .size = vertices.size_bytes(),
        .usage = nw::gfx::BufferUsage::Vertex,
        .cpu_visible = true,
    };
    bool upload = !uploaded_revision || *uploaded_revision != revision;
    if (!vertex_buffer.valid() || vertex_capacity < vertices.size()) {
        if (vertex_buffer.valid()) {
            nw::gfx::destroy_buffer(vertex_buffer);
        }
        vertex_buffer = nw::gfx::create_buffer(ctx, vertex_desc);
        vertex_capacity = vertices.size();
        upload = true;
    }

    const nw::gfx::BufferDesc index_desc{
        .size = indices.size_bytes(),
        .usage = nw::gfx::BufferUsage::Index,
        .cpu_visible = true,
    };
    if (!index_buffer.valid() || index_capacity < indices.size()) {
        if (index_buffer.valid()) {
            nw::gfx::destroy_buffer(index_buffer);
        }
        index_buffer = nw::gfx::create_buffer(ctx, index_desc);
        index_capacity = indices.size();
        upload = true;
    }
    if (!vertex_buffer.valid() || !index_buffer.valid()) {
        return false;
    }

    if (upload) {
        auto* vertex_data = nw::gfx::map_buffer(vertex_buffer);
        auto* index_data = nw::gfx::map_buffer(index_buffer);
        if (!vertex_data || !index_data) {
            if (vertex_data) nw::gfx::unmap_buffer(vertex_buffer);
            if (index_data) nw::gfx::unmap_buffer(index_buffer);
            return false;
        }
        std::memcpy(vertex_data, vertices.data(), vertex_desc.size);
        std::memcpy(index_data, indices.data(), index_desc.size);
        nw::gfx::unmap_buffer(vertex_buffer);
        nw::gfx::unmap_buffer(index_buffer);
        if (uploaded_revision) *uploaded_revision = revision;
    }
    return true;
}

constexpr size_t kSelectionBoundsEdgeCount = 12;
constexpr size_t kSelectionBoundsVertexCount = kSelectionBoundsEdgeCount * 4;
constexpr size_t kSelectionBoundsIndexCount = kSelectionBoundsEdgeCount * 6;

struct SelectionBoundsGeometry {
    std::array<DebugShapeVertex, kSelectionBoundsVertexCount> vertices;
    std::array<uint32_t, kSelectionBoundsIndexCount> indices;
    uint32_t vertex_count = 0;
    uint32_t index_count = 0;
};

bool finite_ordered_bounds(const nw::render::Bounds& bounds) noexcept
{
    return std::isfinite(bounds.min.x) && std::isfinite(bounds.min.y) && std::isfinite(bounds.min.z)
        && std::isfinite(bounds.max.x) && std::isfinite(bounds.max.y) && std::isfinite(bounds.max.z)
        && bounds.min.x <= bounds.max.x && bounds.min.y <= bounds.max.y && bounds.min.z <= bounds.max.z;
}

void append_selection_bounds_edge(
    SelectionBoundsGeometry& out,
    const glm::vec3& a,
    const glm::vec3& b,
    const glm::vec3& camera_position,
    const glm::vec4& color)
{
    constexpr float kLineWidth = 0.06f;
    const glm::vec3 edge = b - a;
    const float edge_length_squared = glm::dot(edge, edge);
    if (edge_length_squared <= 1.0e-10f
        || out.vertex_count + 4 > out.vertices.size()
        || out.index_count + 6 > out.indices.size()) {
        return;
    }

    glm::vec3 side = glm::cross(edge, camera_position - (a + b) * 0.5f);
    float side_length_squared = glm::dot(side, side);
    if (side_length_squared <= 1.0e-10f) {
        side = glm::cross(edge, glm::vec3{0.0f, 0.0f, 1.0f});
        side_length_squared = glm::dot(side, side);
    }
    if (side_length_squared <= 1.0e-10f) {
        side = glm::cross(edge, glm::vec3{0.0f, 1.0f, 0.0f});
        side_length_squared = glm::dot(side, side);
    }
    if (side_length_squared <= 1.0e-10f) {
        return;
    }
    side *= (0.5f * kLineWidth) / std::sqrt(side_length_squared);

    const uint32_t base = out.vertex_count;
    out.vertices[out.vertex_count++] = {a + side, color};
    out.vertices[out.vertex_count++] = {b + side, color};
    out.vertices[out.vertex_count++] = {b - side, color};
    out.vertices[out.vertex_count++] = {a - side, color};
    out.indices[out.index_count++] = base;
    out.indices[out.index_count++] = base + 1;
    out.indices[out.index_count++] = base + 2;
    out.indices[out.index_count++] = base;
    out.indices[out.index_count++] = base + 2;
    out.indices[out.index_count++] = base + 3;
}

SelectionBoundsGeometry build_selection_bounds_geometry(
    const nw::render::Bounds& bounds,
    const glm::vec3& camera_position,
    const glm::vec4& color)
{
    SelectionBoundsGeometry result;
    if (!finite_ordered_bounds(bounds)) {
        return result;
    }

    constexpr float kBoundsPadding = 0.04f;
    const glm::vec3 minimum = bounds.min - glm::vec3{kBoundsPadding};
    const glm::vec3 maximum = bounds.max + glm::vec3{kBoundsPadding};
    std::array<glm::vec3, 8> corners;
    for (uint32_t corner = 0; corner < corners.size(); ++corner) {
        corners[corner] = {
            (corner & 1u) != 0u ? maximum.x : minimum.x,
            (corner & 2u) != 0u ? maximum.y : minimum.y,
            (corner & 4u) != 0u ? maximum.z : minimum.z,
        };
    }

    constexpr std::array<std::array<uint8_t, 2>, kSelectionBoundsEdgeCount> edges{{
        {{0, 1}},
        {{2, 3}},
        {{4, 5}},
        {{6, 7}},
        {{0, 2}},
        {{1, 3}},
        {{4, 6}},
        {{5, 7}},
        {{0, 4}},
        {{1, 5}},
        {{2, 6}},
        {{3, 7}},
    }};
    for (const auto& edge : edges) {
        append_selection_bounds_edge(result, corners[edge[0]], corners[edge[1]], camera_position, color);
    }
    return result;
}

} // namespace

void SceneDebugRenderer::render_debug_grid(nw::gfx::CommandList* cmd, const PreviewScene& scene, const nw::render::RenderContext& ctx,
    float spacing, float major_interval, float minor_width, float major_width, float opacity, float z_offset)
{
    if (!cmd || !debug_grid_pipeline_.valid()) {
        return;
    }

    // Keep the debug grid anchored to the authored scene bounds instead of
    // live particle bounds so it does not drift as effects expand and contract.
    const auto bounds = scene.bounds;
    const glm::vec3 center = bounds.center();
    const float radius = std::max(bounds.radius(), 1.0f);
    const float half_extent = std::max(radius * 4.0f, 20.0f);
    const float plane_z = (scene.is_area ? scene.area_overlay_z : bounds.min.z) + z_offset;
    spacing = std::max(spacing, 0.01f);
    major_interval = std::max(major_interval, 1.0f);
    minor_width = std::clamp(minor_width, 0.0f, 1.0f);
    major_width = std::clamp(major_width, 0.0f, 1.0f);
    opacity = std::clamp(opacity, 0.0f, 1.0f);

    std::vector<DebugGridVertex> vertices;
    std::vector<uint32_t> indices;
    vertices.reserve(4);
    indices = {0, 1, 2, 0, 2, 3};
    vertices.push_back(DebugGridVertex{
        {center.x - half_extent, center.y - half_extent, plane_z},
    });
    vertices.push_back(DebugGridVertex{
        {center.x + half_extent, center.y - half_extent, plane_z},
    });
    vertices.push_back(DebugGridVertex{
        {center.x + half_extent, center.y + half_extent, plane_z},
    });
    vertices.push_back(DebugGridVertex{
        {center.x - half_extent, center.y + half_extent, plane_z},
    });

    nw::gfx::BufferDesc vb_desc{};
    vb_desc.size = vertices.size() * sizeof(DebugGridVertex);
    vb_desc.usage = nw::gfx::BufferUsage::Vertex;
    vb_desc.cpu_visible = true;
    if (!debug_grid_vertices_.valid() || debug_grid_vertex_capacity_ < vertices.size()) {
        if (debug_grid_vertices_.valid()) {
            nw::gfx::destroy_buffer(debug_grid_vertices_);
        }
        debug_grid_vertices_ = nw::gfx::create_buffer(ctx_, vb_desc);
        debug_grid_vertex_capacity_ = vertices.size();
    }

    nw::gfx::BufferDesc ib_desc{};
    ib_desc.size = indices.size() * sizeof(uint32_t);
    ib_desc.usage = nw::gfx::BufferUsage::Index;
    ib_desc.cpu_visible = true;
    if (!debug_grid_indices_.valid() || debug_grid_index_capacity_ < indices.size()) {
        if (debug_grid_indices_.valid()) {
            nw::gfx::destroy_buffer(debug_grid_indices_);
        }
        debug_grid_indices_ = nw::gfx::create_buffer(ctx_, ib_desc);
        debug_grid_index_capacity_ = indices.size();
    }

    if (!debug_grid_vertices_.valid() || !debug_grid_indices_.valid()) {
        return;
    }

    auto* vp = nw::gfx::map_buffer(debug_grid_vertices_);
    auto* ip = nw::gfx::map_buffer(debug_grid_indices_);
    if (!vp || !ip) {
        if (vp) nw::gfx::unmap_buffer(debug_grid_vertices_);
        if (ip) nw::gfx::unmap_buffer(debug_grid_indices_);
        return;
    }
    std::memcpy(vp, vertices.data(), vb_desc.size);
    std::memcpy(ip, indices.data(), ib_desc.size);
    nw::gfx::unmap_buffer(debug_grid_vertices_);
    nw::gfx::unmap_buffer(debug_grid_indices_);

    DebugGridConstants sc{};
    sc.view = ctx.view;
    sc.projection = ctx.projection;
    sc.minor_color = glm::vec4{0.72f, 0.78f, 0.90f, opacity * 0.45f};
    sc.major_color = glm::vec4{0.92f, 0.96f, 1.0f, opacity};
    sc.grid_params = glm::vec4{spacing, major_interval, minor_width, major_width};

    auto uniforms = nw::gfx::allocate_uniform_span(ctx_, sizeof(DebugGridConstants));
    if (uniforms.data) {
        std::memcpy(uniforms.data, &sc, sizeof(DebugGridConstants));
        nw::gfx::cmd_bind_pipeline(cmd, debug_grid_pipeline_);
        nw::gfx::cmd_bind_vertex_buffer(cmd, debug_grid_vertices_, sizeof(DebugGridVertex));
        nw::gfx::cmd_bind_index_buffer(cmd, debug_grid_indices_, sizeof(uint32_t));
        nw::gfx::cmd_bind_resources(cmd, debug_grid_pipeline_, uniforms);
        nw::gfx::cmd_draw_indexed(cmd, static_cast<uint32_t>(indices.size()));
    }
}

namespace {

bool debug_shape_category_enabled(DebugShapeCategory category, DebugShapeOptions options) noexcept
{
    switch (category) {
    case DebugShapeCategory::light:
    case DebugShapeCategory::general:
        return true;
    case DebugShapeCategory::trigger:
        return options.triggers;
    case DebugShapeCategory::encounter:
        return options.encounters;
    case DebugShapeCategory::sound:
    case DebugShapeCategory::store:
    case DebugShapeCategory::waypoint:
        return true;
    }
    return true;
}

std::vector<glm::vec3> normalize_debug_polygon_points(
    std::span<const glm::vec3> geometry,
    const glm::mat4& placement,
    float z_offset)
{
    std::vector<glm::vec3> points;
    points.reserve(geometry.size());
    for (const auto& local_point : geometry) {
        auto point = glm::vec3(placement * glm::vec4{local_point, 1.0f});
        point.z += z_offset;
        if (!points.empty() && glm::length(glm::vec2{point.x - points.back().x, point.y - points.back().y}) <= 1.0e-5f) {
            continue;
        }
        points.push_back(point);
    }

    if (points.size() > 1) {
        const auto& first = points.front();
        const auto& last = points.back();
        if (glm::length(glm::vec2{first.x - last.x, first.y - last.y}) <= 1.0e-5f) {
            points.pop_back();
        }
    }
    return points;
}

void append_debug_polygon_outline(
    PreviewScene& scene,
    std::span<const glm::vec3> points,
    const glm::vec4& outline_color,
    float outline_width)
{
    if (points.size() < 2) {
        return;
    }

    for (size_t i = 0; i < points.size(); ++i) {
        append_debug_segment(scene, points[i], points[(i + 1) % points.size()], outline_color, outline_width);
    }
}

bool append_debug_shape_selection_range(
    PreviewScene& scene,
    DebugShapeCategory category,
    nw::ObjectHandle object,
    uint32_t debug_shape_range_index,
    std::span<const glm::vec3> polygon,
    uint32_t subindex = UINT32_MAX)
{
    if (!scene.valid_object_identity(object)
        || debug_shape_range_index >= scene.debug_shape_ranges.size()
        || scene.debug_shape_selection_ranges.size() >= kInvalidAreaRenderRecordIndex
        || scene.debug_shape_selection_points.size() > std::numeric_limits<uint32_t>::max()
        || polygon.size() > std::numeric_limits<uint32_t>::max() - scene.debug_shape_selection_points.size()) {
        return false;
    }

    nw::render::Bounds bounds{};
    bool has_bounds = false;
    const auto include_point = [&bounds, &has_bounds](const glm::vec3& point) {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
            return false;
        }
        if (!has_bounds) {
            bounds = {.min = point, .max = point};
            has_bounds = true;
        } else {
            bounds.min = glm::min(bounds.min, point);
            bounds.max = glm::max(bounds.max, point);
        }
        return true;
    };

    const uint32_t first_point = static_cast<uint32_t>(scene.debug_shape_selection_points.size());
    float plane_z = 0.0f;
    const bool polygon_selection = polygon.size() >= 3;
    if (polygon_selection) {
        for (size_t point_index = 0; point_index < polygon.size(); ++point_index) {
            const auto& point = polygon[point_index];
            if (!include_point(point)) {
                return false;
            }
            plane_z += (point.z - plane_z) / static_cast<float>(point_index + 1);
        }
        scene.debug_shape_selection_points.insert(
            scene.debug_shape_selection_points.end(), polygon.begin(), polygon.end());
    } else {
        bounds = {};
        has_bounds = false;
        const auto& debug_range = scene.debug_shape_ranges[debug_shape_range_index];
        const size_t first_index = debug_range.first_index;
        const size_t index_end = std::min<size_t>(
            first_index + debug_range.index_count,
            scene.debug_shape_indices.size());
        for (size_t index = first_index; index < index_end; ++index) {
            const uint32_t vertex_index = scene.debug_shape_indices[index];
            if (vertex_index >= scene.debug_shape_vertices.size()
                || !include_point(scene.debug_shape_vertices[vertex_index].position)) {
                return false;
            }
        }
    }
    if (!has_bounds) {
        return false;
    }

    scene.debug_shape_selection_ranges.push_back(DebugShapeSelectionRange{
        .bounds = bounds,
        .object = object,
        .debug_shape_range_index = debug_shape_range_index,
        .first_point = first_point,
        .point_count = polygon_selection ? static_cast<uint32_t>(polygon.size()) : 0u,
        .subindex = subindex,
        .plane_z = plane_z,
        .category = category,
    });
    return true;
}

std::vector<glm::vec3> load_spawn_marker_triangles(std::string_view model, float scale)
{
    auto& models = nw::kernel::models();
    const auto* mdl = models.load(model);
    if (!mdl) { return {}; }
    const auto release = create_scope_exit([&] { models.release(model); });
    auto imported = nw::render::nwn::import_nwn_model_asset(*mdl);
    if (!imported.asset) { return {}; }

    std::vector<glm::vec3> triangles;
    for (const auto& primitive : imported.asset->primitives) {
        if (primitive.uses_skinned_vertices() || primitive.indices.size() % 3 != 0) {
            return {};
        }
        for (const auto index : primitive.indices) {
            if (index >= primitive.vertices.size()) { return {}; }
            const auto position = glm::vec3{primitive.transform * glm::vec4{primitive.vertices[index].position, 1.0f}} * scale;
            if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
                return {};
            }
            triangles.push_back(position);
        }
    }
    return triangles;
}

void append_debug_spawn_markers(PreviewScene& scene, nw::ObjectHandle encounter,
    std::span<const nw::ObjectSpawnPoint> spawn_points, std::string_view model, float scale)
{
    // Seven-segment digits are baked with the marker, with no font/texture or
    // per-frame label work. Segment order: top, upper right, lower right,
    // bottom, lower left, upper left, middle.
    static constexpr std::array<uint8_t, 10> digits{
        0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};
    static constexpr std::array<std::array<glm::vec2, 2>, 7> segments{{
        {{{0.0f, 1.0f}, {0.4f, 1.0f}}},
        {{{0.4f, 1.0f}, {0.4f, 0.5f}}},
        {{{0.4f, 0.5f}, {0.4f, 0.0f}}},
        {{{0.4f, 0.0f}, {0.0f, 0.0f}}},
        {{{0.0f, 0.0f}, {0.0f, 0.5f}}},
        {{{0.0f, 0.5f}, {0.0f, 1.0f}}},
        {{{0.0f, 0.5f}, {0.4f, 0.5f}}},
    }};
    if (spawn_points.empty()) { return; }
    if (spawn_points.size() > UINT32_MAX) {
        LOG_F(ERROR, "Encounter spawn-point markers exceed the picking index range");
        return;
    }
    const auto triangles = model.empty() ? std::vector<glm::vec3>{} : load_spawn_marker_triangles(model, scale);
    if (triangles.empty()) {
        LOG_F(WARNING, "Encounter spawn-point model '{}' has no usable static triangles", model);
        return;
    }
    // At most ten decimal digits, seven strokes each, two triangles per stroke.
    constexpr size_t max_label_vertices = 10 * 7 * 6;
    const size_t used = std::max(scene.debug_shape_vertices.size(), scene.debug_shape_indices.size());
    if (used > UINT32_MAX || triangles.size() > UINT32_MAX - max_label_vertices
        || spawn_points.size() > (UINT32_MAX - used) / (triangles.size() + max_label_vertices)) {
        LOG_F(ERROR, "Encounter spawn-point geometry exceeds the debug index range");
        return;
    }
    Bounds model_bounds{.min = triangles.front(), .max = triangles.front()};
    for (const auto& vertex : triangles) {
        model_bounds.min = glm::min(model_bounds.min, vertex);
        model_bounds.max = glm::max(model_bounds.max, vertex);
    }
    for (size_t index = 0; index < spawn_points.size(); ++index) {
        const auto& spawn = spawn_points[index];
        const size_t first_index = scene.debug_shape_indices.size();
        const float cosine = std::cos(spawn.orientation);
        const float sine = std::sin(spawn.orientation);
        const auto placed = [&](glm::vec3 point) {
            return spawn.position + glm::vec3{cosine * point.x - sine * point.y, sine * point.x + cosine * point.y, point.z};
        };
        for (size_t triangle = 0; triangle < triangles.size(); triangle += 3) {
            append_debug_triangle(scene, placed(triangles[triangle]), placed(triangles[triangle + 1]),
                placed(triangles[triangle + 2]), kEncounterColor);
        }
        auto label_center = model_bounds.center();
        label_center.z = model_bounds.max.z + 0.05f;
        const auto top = placed(label_center);

        std::array<char, 10> number{};
        const auto formatted = std::to_chars(number.data(), number.data() + number.size(), index + 1);
        const size_t length = static_cast<size_t>(formatted.ptr - number.data());
        const float label_width = static_cast<float>(length) * 0.55f - 0.15f;
        // A horizontal number at the top stays readable from above without
        // mirrored back faces or overlapping labels from crossed planes.
        const auto label_origin = top - glm::vec3{label_width * 0.5f, 0.5f, 0.0f};
        for (size_t digit = 0; digit < length; ++digit) {
            const auto mask = digits[static_cast<size_t>(number[digit] - '0')];
            const auto digit_origin = label_origin + glm::vec3{static_cast<float>(digit) * 0.55f, 0.0f, 0.0f};
            for (size_t segment = 0; segment < segments.size(); ++segment) {
                if (!(mask & (1u << segment))) { continue; }
                const auto a = segments[segment][0];
                const auto b = segments[segment][1];
                const auto delta = glm::normalize(b - a);
                const glm::vec2 side{-delta.y * 0.035f, delta.x * 0.035f};
                const auto point = [&](glm::vec2 p) { return digit_origin + glm::vec3{p, 0.0f}; };
                append_debug_triangle(scene, point(a + side), point(b + side), point(b - side), {1.0f, 1.0f, 1.0f, 1.0f});
                append_debug_triangle(scene, point(a + side), point(b - side), point(a - side), {1.0f, 1.0f, 1.0f, 1.0f});
            }
        }
        const uint32_t range = append_debug_shape_range(scene, DebugShapeCategory::encounter, first_index);
        if (range != kInvalidAreaRenderRecordIndex) {
            scene.debug_shape_ranges[range].selected_object = encounter;
            append_debug_shape_selection_range(scene, DebugShapeCategory::encounter,
                encounter, range, {}, static_cast<uint32_t>(index));
        }
    }
}

bool append_debug_object_range(
    PreviewScene& scene,
    nw::ObjectHandle object,
    glm::vec3 root_position,
    size_t first_vertex,
    size_t first_sound_dot)
{
    const size_t vertex_count = scene.debug_shape_vertices.size() - first_vertex;
    const size_t sound_dot_count
        = scene.sound_debug_dot_instances.size() - first_sound_dot;
    if ((vertex_count == 0 && sound_dot_count == 0)
        || first_vertex > std::numeric_limits<uint32_t>::max()
        || vertex_count > std::numeric_limits<uint32_t>::max()
        || first_sound_dot > std::numeric_limits<uint32_t>::max()
        || sound_dot_count > std::numeric_limits<uint32_t>::max()) {
        return false;
    }
    scene.debug_shape_object_ranges.push_back({
        .object = object,
        .root_position = root_position,
        .first_vertex = static_cast<uint32_t>(first_vertex),
        .vertex_count = static_cast<uint32_t>(vertex_count),
        .first_sound_dot = static_cast<uint32_t>(first_sound_dot),
        .sound_dot_count = static_cast<uint32_t>(sound_dot_count),
    });
    return true;
}

void append_point_marker(
    PreviewScene& scene, glm::vec3 origin, const glm::vec4& color)
{
    constexpr float k_half_width = 0.28f;
    constexpr float k_height = 0.7f;
    constexpr float k_line_width = 0.07f;
    origin.z += 0.08f;
    const std::array base{
        origin + glm::vec3{k_half_width, 0.0f, 0.0f},
        origin + glm::vec3{0.0f, k_half_width, 0.0f},
        origin + glm::vec3{-k_half_width, 0.0f, 0.0f},
        origin + glm::vec3{0.0f, -k_half_width, 0.0f},
    };
    const glm::vec3 top = origin + glm::vec3{0.0f, 0.0f, k_height};
    for (size_t index = 0; index < base.size(); ++index) {
        append_debug_segment(scene, base[index], base[(index + 1) % base.size()],
            color, k_line_width);
        append_debug_segment(scene, base[index], top, color, k_line_width);
    }
}

void append_sound_dotted_surface(
    PreviewScene& scene,
    glm::vec3 center,
    float radius,
    float minimum_elevation,
    float maximum_elevation,
    uint32_t azimuth_samples,
    uint32_t elevation_samples,
    const glm::vec4& color)
{
    const bool finite_center = std::isfinite(center.x)
        && std::isfinite(center.y)
        && std::isfinite(center.z);
    if (!finite_center || !std::isfinite(radius) || radius <= 0.0f
        || !std::isfinite(minimum_elevation)
        || !std::isfinite(maximum_elevation)
        || minimum_elevation > maximum_elevation
        || azimuth_samples < 3 || elevation_samples == 0) {
        return;
    }
    const float dot_radius = std::clamp(radius * 0.006f, 0.025f, 0.09f);
    for (uint32_t elevation_index = 0;
        elevation_index <= elevation_samples;
        ++elevation_index) {
        const float elevation = minimum_elevation
            + (maximum_elevation - minimum_elevation)
                * static_cast<float>(elevation_index)
                / static_cast<float>(elevation_samples);
        const float ring_radius = std::cos(elevation);
        const float z = std::sin(elevation);
        const bool pole = std::abs(ring_radius) < 1.0e-5f;
        const uint32_t samples = pole ? 1u : azimuth_samples;
        for (uint32_t azimuth_index = 0;
            azimuth_index < samples;
            ++azimuth_index) {
            const float azimuth = glm::two_pi<float>()
                * static_cast<float>(azimuth_index)
                / static_cast<float>(azimuth_samples);
            const glm::vec3 normal{
                std::cos(azimuth) * ring_radius,
                std::sin(azimuth) * ring_radius,
                z,
            };
            scene.sound_debug_dot_instances.push_back({
                .center_radius = glm::vec4{
                    center + normal * radius, dot_radius},
                .normal = glm::vec4{normal, 0.0f},
                .color = color,
            });
        }
    }
}

} // namespace

void append_debug_triangle(
    PreviewScene& scene,
    const glm::vec3& a,
    const glm::vec3& b,
    const glm::vec3& c,
    const glm::vec4& color)
{
    const auto base = static_cast<uint32_t>(scene.debug_shape_vertices.size());
    scene.debug_shape_vertices.push_back({a, color});
    scene.debug_shape_vertices.push_back({b, color});
    scene.debug_shape_vertices.push_back({c, color});
    scene.debug_shape_indices.push_back(base);
    scene.debug_shape_indices.push_back(base + 1);
    scene.debug_shape_indices.push_back(base + 2);
}

void append_debug_segment(
    PreviewScene& scene,
    const glm::vec3& a,
    const glm::vec3& b,
    const glm::vec4& color,
    float width)
{
    const glm::vec2 delta{b.x - a.x, b.y - a.y};
    const float length = glm::length(delta);
    if (length <= 1.0e-5f) {
        return;
    }

    const glm::vec2 side = glm::vec2{-delta.y, delta.x} * (0.5f * width / length);
    const auto base = static_cast<uint32_t>(scene.debug_shape_vertices.size());
    scene.debug_shape_vertices.push_back({{a.x + side.x, a.y + side.y, a.z}, color});
    scene.debug_shape_vertices.push_back({{b.x + side.x, b.y + side.y, b.z}, color});
    scene.debug_shape_vertices.push_back({{b.x - side.x, b.y - side.y, b.z}, color});
    scene.debug_shape_vertices.push_back({{a.x - side.x, a.y - side.y, a.z}, color});
    scene.debug_shape_indices.insert(scene.debug_shape_indices.end(), {
                                                                          base,
                                                                          base + 1,
                                                                          base + 2,
                                                                          base,
                                                                          base + 2,
                                                                          base + 3,
                                                                      });
}

uint32_t append_debug_shape_range(PreviewScene& scene, DebugShapeCategory category, size_t first_index)
{
    const size_t last_index = scene.debug_shape_indices.size();
    if (last_index <= first_index
        || first_index > std::numeric_limits<uint32_t>::max()
        || scene.debug_shape_ranges.size() >= kInvalidAreaRenderRecordIndex) {
        return kInvalidAreaRenderRecordIndex;
    }

    const uint32_t range_index = static_cast<uint32_t>(scene.debug_shape_ranges.size());
    scene.debug_shape_ranges.push_back(DebugShapeRange{
        .category = category,
        .first_index = static_cast<uint32_t>(first_index),
        .index_count = static_cast<uint32_t>(std::min<size_t>(
            last_index - first_index,
            std::numeric_limits<uint32_t>::max())),
    });
    return range_index;
}

static bool append_trigger_values(PreviewScene& scene, const PreparedObjectOverlay& row)
{
    if (row.points.empty()) {
        return false;
    }

    const size_t first_object_vertex = scene.debug_shape_vertices.size();
    const size_t first_sound_dot = scene.sound_debug_dot_instances.size();
    const size_t first_debug_index = scene.debug_shape_indices.size();
    constexpr float k_floor_z_offset = 0.08f;
    constexpr float k_outline_width = 0.07f;
    const glm::vec4 outline_color{0.12f, 0.92f, 1.0f, 0.9f};
    const glm::mat4 placement = row.placement;
    const auto floor_points = normalize_debug_polygon_points(row.points, placement, k_floor_z_offset);
    append_debug_polygon_outline(scene, floor_points, outline_color, k_outline_width);

    if (row.highlight_height > 0.25f) {
        const auto highlight_points = normalize_debug_polygon_points(
            row.points,
            placement,
            k_floor_z_offset + row.highlight_height);
        append_debug_polygon_outline(
            scene, highlight_points, {0.12f, 0.92f, 1.0f, 0.55f}, k_outline_width * 0.8f);
    }
    const uint32_t debug_range_index = append_debug_shape_range(
        scene, DebugShapeCategory::trigger, first_debug_index);
    const bool selectable = append_debug_shape_selection_range(
        scene, DebugShapeCategory::trigger, row.object, debug_range_index, floor_points);
    return selectable
        && append_debug_object_range(scene,
            row.object, row.position,
            first_object_vertex, first_sound_dot);
}

static bool append_encounter_values(PreviewScene& scene, const PreparedObjectOverlay& row)
{
    const size_t first_object_vertex = scene.debug_shape_vertices.size();
    const size_t first_sound_dot = scene.sound_debug_dot_instances.size();
    const size_t first_debug_index = scene.debug_shape_indices.size();
    std::vector<glm::vec3> floor_points;
    if (!row.points.empty()) {
        constexpr float k_floor_z_offset = 0.12f;
        constexpr float k_outline_width = 0.07f;
        floor_points = normalize_debug_polygon_points(
            row.points,
            row.placement,
            k_floor_z_offset);
        append_debug_polygon_outline(
            scene, floor_points, kEncounterColor, k_outline_width);
    }

    const uint32_t footprint_range_index = append_debug_shape_range(
        scene, DebugShapeCategory::encounter, first_debug_index);
    if (floor_points.size() >= 3
        && footprint_range_index != kInvalidAreaRenderRecordIndex) {
        append_debug_shape_selection_range(
            scene,
            DebugShapeCategory::encounter,
            row.object,
            footprint_range_index,
            floor_points);
    }

    append_debug_spawn_markers(scene, row.object, row.spawns, row.spawn_model, row.spawn_scale);
    return scene.debug_shape_indices.size() > first_debug_index
        && append_debug_object_range(scene,
            row.object, row.position,
            first_object_vertex, first_sound_dot);
}

static bool append_sound_values(PreviewScene& scene, const PreparedObjectOverlay& row)
{
    const auto* visual = row.sound.empty() ? nullptr : &row.sound.front();
    const bool marker_model_loaded = row.marker_model_loaded;
    const size_t first_object_vertex = scene.debug_shape_vertices.size();
    const size_t first_sound_dot = scene.sound_debug_dot_instances.size();

    if (!visual || !visual->positional) {
        if (marker_model_loaded) {
            return true;
        }
        const size_t first_marker_index = scene.debug_shape_indices.size();
        append_point_marker(
            scene, row.position, {1.0f, 0.18f, 0.14f, 0.95f});
        const uint32_t marker_range = append_debug_shape_range(
            scene, DebugShapeCategory::sound, first_marker_index);
        return marker_range != kInvalidAreaRenderRecordIndex
            && append_debug_shape_selection_range(scene,
                DebugShapeCategory::sound,
                row.object,
                marker_range,
                {})
            && append_debug_object_range(
                scene, row.object, row.position,
                first_object_vertex, first_sound_dot);
    }

    if (!marker_model_loaded) {
        const size_t first_marker_index = scene.debug_shape_indices.size();
        append_point_marker(
            scene, row.position, {1.0f, 0.18f, 0.14f, 0.95f});
        const uint32_t marker_range = append_debug_shape_range(
            scene, DebugShapeCategory::sound, first_marker_index);
        if (marker_range == kInvalidAreaRenderRecordIndex
            || !append_debug_shape_selection_range(scene,
                DebugShapeCategory::sound,
                row.object,
                marker_range,
                {})) {
            return false;
        }
    }

    if (visual->distance_min > 0.0f) {
        append_sound_dotted_surface(
            scene,
            row.position,
            visual->distance_min,
            -glm::half_pi<float>(),
            glm::half_pi<float>(),
            20,
            10,
            {0.34f, 0.72f, 1.0f, 0.92f});
    }

    if (visual->distance_max > visual->distance_min) {
        append_sound_dotted_surface(
            scene,
            row.position,
            visual->distance_max,
            -glm::half_pi<float>(),
            glm::half_pi<float>(),
            40,
            20,
            {0.36f, 0.70f, 1.0f, 0.58f});
    }
    if (scene.debug_shape_vertices.size() == first_object_vertex
        && scene.sound_debug_dot_instances.size() == first_sound_dot) {
        return marker_model_loaded;
    }
    return append_debug_object_range(
        scene, row.object, row.position,
        first_object_vertex, first_sound_dot);
}

static bool append_store_values(PreviewScene& scene, const PreparedObjectOverlay& row)
{
    const size_t first_object_vertex = scene.debug_shape_vertices.size();
    const size_t first_sound_dot = scene.sound_debug_dot_instances.size();
    const size_t first_marker_index = scene.debug_shape_indices.size();
    append_point_marker(
        scene, row.position, {0.94f, 0.70f, 0.18f, 0.95f});
    const uint32_t marker_range = append_debug_shape_range(
        scene, DebugShapeCategory::store, first_marker_index);
    return marker_range != kInvalidAreaRenderRecordIndex
        && append_debug_shape_selection_range(scene,
            DebugShapeCategory::store,
            row.object,
            marker_range,
            {})
        && append_debug_object_range(
            scene, row.object, row.position,
            first_object_vertex, first_sound_dot);
}

bool append_debug_geometry(PreviewScene& destination, const PreviewScene& source)
{
    const size_t vertex_base = destination.debug_shape_vertices.size();
    const size_t index_base = destination.debug_shape_indices.size();
    const size_t range_base = destination.debug_shape_ranges.size();
    const size_t sound_dot_base = destination.sound_debug_dot_instances.size();
    const size_t point_base = destination.debug_shape_selection_points.size();
    if (vertex_base > std::numeric_limits<uint32_t>::max()
        || index_base > std::numeric_limits<uint32_t>::max()
        || range_base > std::numeric_limits<uint32_t>::max()
        || sound_dot_base > std::numeric_limits<uint32_t>::max()
        || point_base > std::numeric_limits<uint32_t>::max()
        || source.debug_shape_vertices.size()
            > std::numeric_limits<uint32_t>::max() - vertex_base
        || source.debug_shape_indices.size()
            > std::numeric_limits<uint32_t>::max() - index_base
        || source.debug_shape_ranges.size()
            > std::numeric_limits<uint32_t>::max() - range_base
        || source.sound_debug_dot_instances.size()
            > std::numeric_limits<uint32_t>::max() - sound_dot_base
        || source.debug_shape_selection_points.size()
            > std::numeric_limits<uint32_t>::max() - point_base) {
        return false;
    }

    destination.debug_shape_vertices.insert(
        destination.debug_shape_vertices.end(),
        source.debug_shape_vertices.begin(),
        source.debug_shape_vertices.end());
    for (const uint32_t index : source.debug_shape_indices) {
        destination.debug_shape_indices.push_back(
            index + static_cast<uint32_t>(vertex_base));
    }
    for (auto range : source.debug_shape_ranges) {
        range.first_index += static_cast<uint32_t>(index_base);
        destination.debug_shape_ranges.push_back(range);
    }
    destination.sound_debug_dot_instances.insert(
        destination.sound_debug_dot_instances.end(),
        source.sound_debug_dot_instances.begin(),
        source.sound_debug_dot_instances.end());
    destination.debug_shape_selection_points.insert(
        destination.debug_shape_selection_points.end(),
        source.debug_shape_selection_points.begin(),
        source.debug_shape_selection_points.end());
    for (auto range : source.debug_shape_selection_ranges) {
        if (range.debug_shape_range_index != kInvalidAreaRenderRecordIndex) {
            range.debug_shape_range_index += static_cast<uint32_t>(range_base);
        }
        range.first_point += static_cast<uint32_t>(point_base);
        destination.debug_shape_selection_ranges.push_back(range);
    }
    for (auto range : source.debug_shape_object_ranges) {
        range.first_vertex += static_cast<uint32_t>(vertex_base);
        range.first_sound_dot += static_cast<uint32_t>(sound_dot_base);
        destination.debug_shape_object_ranges.push_back(range);
    }
    return true;
}

ObjectVisualRefreshResult refresh_area_debug_geometry(
    PreviewScene& scene, std::span<const nw::ObjectHandle> objects)
{
    if (objects.empty()) { return {}; }
    const auto reject = [](std::string diagnostic) {
        return ObjectVisualRefreshResult{.status = ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = std::move(diagnostic)};
    };
    if (!scene.is_area || scene.root_object.type != nw::ObjectType::area
        || !nw::kernel::objects().get<nw::Area>(scene.root_object)
        || objects.size() > UINT32_MAX) {
        return reject("Debug geometry refresh requires a live area and a bounded object batch");
    }
    try {
        PreviewScene replacement;
        for (size_t index = 0; index < objects.size(); ++index) {
            const auto object = objects[index];
            const auto* spatial = nw::kernel::objects().components().find_spatial(object);
            if (!nw::kernel::objects().valid(object) || !spatial || spatial->area != scene.root_object.id
                || std::find(objects.begin(), objects.begin() + index, object) != objects.begin() + index) {
                return reject("Debug geometry refresh target is stale, duplicated or outside the area");
            }
            if (object.type == nw::ObjectType::encounter) {
                const auto* geometry = nw::kernel::objects().components().find_geometry(object);
                if (geometry) {
                    for (const auto& point : geometry->spawn_points) {
                        if (!std::isfinite(point.position.x) || !std::isfinite(point.position.y)
                            || !std::isfinite(point.position.z) || !std::isfinite(point.orientation)) {
                            return reject("Encounter spawn point is non-finite");
                        }
                    }
                }
                // Empty encounters legitimately produce no overlay rows.
                (void)append_encounter_debug_geometry(replacement,
                    *nw::kernel::objects().get<nw::Encounter>(object));
            } else if (object.type == nw::ObjectType::sound) {
                const auto visual = nwn1::sound_toolset_visual_state(object);
                bool model_loaded = false;
                for (size_t model = 0; model < scene.static_area_model_info.size(); ++model) {
                    if (scene.static_area_model_info[model].object == object && scene.static_model_instance(model)) {
                        model_loaded = true;
                        break;
                    }
                }
                (void)append_sound_debug_geometry(replacement,
                    *nw::kernel::objects().get<nw::Sound>(object), visual ? &*visual : nullptr, model_loaded);
            } else {
                return reject("Debug geometry refresh supports only Encounters and Sounds");
            }
        }

        return replace_area_debug_geometry(scene, objects, replacement);
    } catch (const std::bad_alloc&) {
        return {.status = ObjectVisualRefreshStatus::failed, .diagnostic = "Debug geometry refresh allocation failed"};
    } catch (const std::length_error&) {
        return {.status = ObjectVisualRefreshStatus::failed, .diagnostic = "Debug geometry refresh exceeds container capacity"};
    }
}

namespace {

ObjectVisualRefreshResult copy_debug_geometry_subset(
    const PreviewScene& scene, std::span<const nw::ObjectHandle> objects,
    bool retain_selected, bool replace_lights, PreviewScene& retained)
{
    ERRARE("[viewer/overlays] subset owners {} selected {} vertices {} indices {} points {}",
        objects.size(), retain_selected, scene.debug_shape_vertices.size(), scene.debug_shape_indices.size(), scene.debug_shape_selection_points.size());
    const auto reject = [](const char* diagnostic) {
        return ObjectVisualRefreshResult{.status = ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = error_with_context(diagnostic)};
    };
    const auto changed = [objects, retain_selected](nw::ObjectHandle object) {
        return (std::find(objects.begin(), objects.end(), object) != objects.end()) != retain_selected;
    };
    const auto valid_range = [](uint32_t first, uint32_t count, size_t size) {
        return first <= size && count <= size - first;
    };
    try {
        if (scene.debug_shape_vertices.size() > UINT32_MAX || scene.debug_shape_indices.size() > UINT32_MAX
            || scene.debug_shape_ranges.size() > UINT32_MAX || scene.debug_shape_selection_points.size() > UINT32_MAX
            || scene.sound_debug_dot_instances.size() > UINT32_MAX) {
            return reject("Debug geometry exceeds the index range");
        }
        // Before compaction UINT32_MAX marks removed rows. Afterward each entry
        // gives the number of retained rows preceding it, including an end slot.
        const auto initial = retain_selected ? UINT32_MAX : 0;
        std::vector<uint32_t> vertices(scene.debug_shape_vertices.size() + 1, initial);
        std::vector<uint32_t> dots(scene.sound_debug_dot_instances.size() + 1, initial);
        std::vector<uint32_t> points(scene.debug_shape_selection_points.size() + 1, initial);
        if (replace_lights || retain_selected) {
            for (const auto& range : scene.debug_shape_ranges) {
                if (range.category != DebugShapeCategory::light) { continue; }
                if (!valid_range(range.first_index, range.index_count, scene.debug_shape_indices.size())) {
                    return reject("Light debug draw range is invalid");
                }
                for (size_t index = range.first_index; index < static_cast<size_t>(range.first_index) + range.index_count; ++index) {
                    const auto vertex = scene.debug_shape_indices[index];
                    if (vertex >= scene.debug_shape_vertices.size()) { return reject("Light debug vertex index is invalid"); }
                    vertices[vertex] = UINT32_MAX;
                }
            }
        }
        for (const auto& range : scene.debug_shape_object_ranges) {
            if (!valid_range(range.first_vertex, range.vertex_count, scene.debug_shape_vertices.size())
                || !valid_range(range.first_sound_dot, range.sound_dot_count, scene.sound_debug_dot_instances.size())) {
                return reject("Debug object range is invalid");
            }
            if (changed(range.object)) {
                std::fill_n(vertices.begin() + range.first_vertex, range.vertex_count, UINT32_MAX);
                std::fill_n(dots.begin() + range.first_sound_dot, range.sound_dot_count, UINT32_MAX);
            } else if (retain_selected) {
                std::fill_n(vertices.begin() + range.first_vertex, range.vertex_count, 0);
                std::fill_n(dots.begin() + range.first_sound_dot, range.sound_dot_count, 0);
            }
        }
        for (const auto& range : scene.debug_shape_selection_ranges) {
            if (!valid_range(range.first_point, range.point_count, scene.debug_shape_selection_points.size())) {
                return reject("Debug selection polygon range is invalid");
            }
            if (changed(range.object)) {
                std::fill_n(points.begin() + range.first_point, range.point_count, UINT32_MAX);
            } else if (retain_selected) {
                std::fill_n(points.begin() + range.first_point, range.point_count, 0);
            }
        }
        const auto compact = [](const auto& source, auto& destination, auto& offsets) {
            destination.reserve(static_cast<size_t>(std::count(offsets.begin(), offsets.end() - 1, 0u)));
            for (size_t index = 0; index < source.size(); ++index) {
                const bool remove = offsets[index] == UINT32_MAX;
                offsets[index] = static_cast<uint32_t>(destination.size());
                if (!remove) { destination.push_back(source[index]); }
            }
            offsets.back() = static_cast<uint32_t>(destination.size());
        };
        compact(scene.debug_shape_vertices, retained.debug_shape_vertices, vertices);
        compact(scene.sound_debug_dot_instances, retained.sound_debug_dot_instances, dots);
        compact(scene.debug_shape_selection_points, retained.debug_shape_selection_points, points);

        std::vector<uint32_t> indices(scene.debug_shape_indices.size() + 1);
        if (!retain_selected) { retained.debug_shape_indices.reserve(scene.debug_shape_indices.size()); }
        for (size_t index = 0; index < scene.debug_shape_indices.size(); ++index) {
            const uint32_t vertex = scene.debug_shape_indices[index];
            if (vertex >= scene.debug_shape_vertices.size()) {
                return reject("Debug vertex index is invalid");
            }
            indices[index] = static_cast<uint32_t>(retained.debug_shape_indices.size());
            if (vertices[vertex] != vertices[static_cast<size_t>(vertex) + 1]) {
                retained.debug_shape_indices.push_back(vertices[vertex]);
            }
        }
        indices.back() = static_cast<uint32_t>(retained.debug_shape_indices.size());
        std::vector<uint32_t> ranges(scene.debug_shape_ranges.size(), UINT32_MAX);
        for (size_t index = 0; index < scene.debug_shape_ranges.size(); ++index) {
            auto range = scene.debug_shape_ranges[index];
            if (!valid_range(range.first_index, range.index_count, scene.debug_shape_indices.size())) {
                return reject("Debug draw range is invalid");
            }
            const uint32_t count = indices[static_cast<size_t>(range.first_index) + range.index_count] - indices[range.first_index];
            if (count == 0) { continue; }
            if (count != range.index_count) {
                return reject("Debug draw range crosses object ownership");
            }
            range.first_index = indices[range.first_index];
            ranges[index] = static_cast<uint32_t>(retained.debug_shape_ranges.size());
            retained.debug_shape_ranges.push_back(range);
        }
        for (auto range : scene.debug_shape_selection_ranges) {
            if (changed(range.object)) { continue; }
            if (range.debug_shape_range_index != kInvalidAreaRenderRecordIndex) {
                if (range.debug_shape_range_index >= ranges.size()
                    || ranges[range.debug_shape_range_index] == UINT32_MAX) {
                    return reject("Debug selection draw range is invalid");
                }
                range.debug_shape_range_index = ranges[range.debug_shape_range_index];
            }
            if (points[static_cast<size_t>(range.first_point) + range.point_count] - points[range.first_point] != range.point_count) {
                return reject("Debug selection polygon crosses object ownership");
            }
            range.first_point = points[range.first_point];
            retained.debug_shape_selection_ranges.push_back(range);
        }
        for (auto range : scene.debug_shape_object_ranges) {
            if (changed(range.object)) { continue; }
            if (vertices[static_cast<size_t>(range.first_vertex) + range.vertex_count] - vertices[range.first_vertex] != range.vertex_count
                || dots[static_cast<size_t>(range.first_sound_dot) + range.sound_dot_count] - dots[range.first_sound_dot] != range.sound_dot_count) {
                return reject("Debug object ranges overlap");
            }
            range.first_vertex = vertices[range.first_vertex];
            range.first_sound_dot = dots[range.first_sound_dot];
            retained.debug_shape_object_ranges.push_back(range);
        }
        return {.status = ObjectVisualRefreshStatus::success, .object_count = static_cast<uint32_t>(objects.size())};
    } catch (const std::bad_alloc&) {
        return {.status = ObjectVisualRefreshStatus::failed, .diagnostic = "Debug geometry refresh allocation failed"};
    } catch (const std::length_error&) {
        return {.status = ObjectVisualRefreshStatus::failed, .diagnostic = "Debug geometry refresh exceeds container capacity"};
    }
}

void swap_debug_geometry(PreviewScene& lhs, PreviewScene& rhs) noexcept
{
    lhs.debug_shape_vertices.swap(rhs.debug_shape_vertices);
    lhs.debug_shape_indices.swap(rhs.debug_shape_indices);
    lhs.debug_shape_ranges.swap(rhs.debug_shape_ranges);
    lhs.sound_debug_dot_instances.swap(rhs.sound_debug_dot_instances);
    lhs.debug_shape_selection_points.swap(rhs.debug_shape_selection_points);
    lhs.debug_shape_selection_ranges.swap(rhs.debug_shape_selection_ranges);
    lhs.debug_shape_object_ranges.swap(rhs.debug_shape_object_ranges);
}

} // namespace

ObjectVisualRefreshResult replace_area_debug_geometry(
    PreviewScene& scene, std::span<const nw::ObjectHandle> objects,
    const PreviewScene& replacement, bool replace_lights)
{
    try {
        PreviewScene retained;
        auto result = copy_debug_geometry_subset(scene, objects, false, replace_lights, retained);
        if (!result.ok()) { return result; }
        PreviewScene validated;
        result = copy_debug_geometry_subset(replacement, {}, false, false, validated);
        if (!result.ok()) { return result; }
        if (!append_debug_geometry(retained, validated)) {
            return {.status = ObjectVisualRefreshStatus::invalid_input, .diagnostic = "Debug geometry replacement exceeds the index range"};
        }
        swap_debug_geometry(scene, retained);
        return {.status = ObjectVisualRefreshStatus::success, .object_count = static_cast<uint32_t>(objects.size())};
    } catch (const std::exception& ex) {
        return {.status = ObjectVisualRefreshStatus::failed, .diagnostic = ex.what()};
    }
}

ObjectVisualRefreshResult exchange_area_debug_geometry(PreviewScene& area,
    std::span<const std::unique_ptr<PreviewScene>> replacements,
    std::span<std::unique_ptr<PreviewScene>> displaced)
{
    ERRARE("[viewer/overlays] exchange {} owners output {}", replacements.size(), displaced.size());
    const auto reject = [](const char* diagnostic) {
        return ObjectVisualRefreshResult{.status = ObjectVisualRefreshStatus::invalid_input, .diagnostic = error_with_context(diagnostic)};
    };
    try {
        if (replacements.empty() || replacements.size() > 16 || replacements.size() != displaced.size()) {
            return reject("Overlay exchange requires 1..16 matching scene slots");
        }
        std::array<ObjectHandle, 16> owners{};
        for (size_t i = 0; i < replacements.size(); ++i) {
            if (!replacements[i] || !displaced[i] || replacements[i].get() == &area || displaced[i].get() == &area
                || replacements[i]->active_object != displaced[i]->active_object
                || !replacements[i]->external_object_identities
                || !replacements[i]->valid_object_identity(replacements[i]->active_object)) {
                return reject("Overlay exchange scene or owner is invalid");
            }
            owners[i] = replacements[i]->active_object;
            for (const auto& output : displaced) {
                if (output.get() == replacements[i].get()) { return reject("Overlay exchange inputs and outputs alias"); }
            }
            for (size_t j = 0; j < i; ++j) {
                if (owners[i] == owners[j]) { return reject("Overlay exchange owners are repeated"); }
            }
        }
        PreviewScene retained;
        auto result = copy_debug_geometry_subset(area, std::span{owners}.first(replacements.size()), false, false, retained);
        if (!result.ok()) { return result; }
        std::vector<std::unique_ptr<PreviewScene>> previous(replacements.size());
        for (size_t i = 0; i < replacements.size(); ++i) {
            const auto& incoming = *replacements[i];
            ERRARE("[viewer/overlays] incoming row {} owner {}", i, owners[i].to_ull());
            for (const auto& row : incoming.debug_shape_object_ranges) {
                if (row.object != owners[i]) { return reject("Incoming overlay belongs to another object"); }
            }
            for (const auto& row : incoming.debug_shape_selection_ranges) {
                if (row.object != owners[i]) { return reject("Incoming picking geometry belongs to another object"); }
            }
            for (const auto& row : incoming.debug_shape_ranges) {
                if (row.selected_object != ObjectHandle{} && row.selected_object != owners[i]) {
                    return reject("Incoming overlay visibility belongs to another object");
                }
            }
            PreviewScene validated;
            result = copy_debug_geometry_subset(incoming, {&owners[i], 1}, true, false, validated);
            if (!result.ok()) { return result; }
            if (validated.debug_shape_vertices.size() != incoming.debug_shape_vertices.size()
                || validated.debug_shape_indices.size() != incoming.debug_shape_indices.size()
                || validated.debug_shape_ranges.size() != incoming.debug_shape_ranges.size()
                || validated.sound_debug_dot_instances.size() != incoming.sound_debug_dot_instances.size()
                || validated.debug_shape_selection_points.size() != incoming.debug_shape_selection_points.size()) {
                return reject("Incoming overlay contains geometry without object ownership");
            }
            if (!append_debug_geometry(retained, validated)) { return reject("Overlay exchange exceeds the index range"); }
            previous[i] = std::make_unique<PreviewScene>();
            result = copy_debug_geometry_subset(area, {&owners[i], 1}, true, false, *previous[i]);
            if (!result.ok()) { return result; }
        }
        swap_debug_geometry(area, retained);
        for (size_t i = 0; i < displaced.size(); ++i) {
            swap_debug_geometry(*displaced[i], *previous[i]);
        }
        return {.status = ObjectVisualRefreshStatus::success, .object_count = static_cast<uint32_t>(replacements.size())};
    } catch (const std::exception& ex) {
        return {.status = ObjectVisualRefreshStatus::failed, .diagnostic = error_with_context(ex.what())};
    }
}

void SceneDebugRenderer::render_debug_shapes(
    nw::gfx::CommandList* cmd, const PreviewScene& scene, const nw::render::RenderContext& ctx, DebugShapeOptions options)
{
    if (!options.enabled || !cmd) {
        return;
    }

    if (debug_shape_pipeline_.valid()
        && !scene.debug_shape_vertices.empty()
        && !scene.debug_shape_indices.empty()) {
        const uint32_t* index_data = scene.debug_shape_indices.data();
        size_t index_count = scene.debug_shape_indices.size();
        std::vector<uint32_t> filtered_indices;
        const bool filter_ranges = !scene.debug_shape_ranges.empty()
            && (!options.triggers || !options.encounters
                || std::any_of(scene.debug_shape_ranges.begin(), scene.debug_shape_ranges.end(),
                    [&](const auto& range) { return !range.visible_for(scene.active_object); }));
        if (filter_ranges) {
            filtered_indices.reserve(scene.debug_shape_indices.size());
            for (const auto& range : scene.debug_shape_ranges) {
                if (!debug_shape_category_enabled(range.category, options)
                    || !range.visible_for(scene.active_object)) {
                    continue;
                }

                const size_t first = range.first_index;
                if (first >= scene.debug_shape_indices.size()) {
                    continue;
                }
                const size_t count = std::min<size_t>(
                    range.index_count, scene.debug_shape_indices.size() - first);
                filtered_indices.insert(
                    filtered_indices.end(),
                    scene.debug_shape_indices.begin()
                        + static_cast<std::ptrdiff_t>(first),
                    scene.debug_shape_indices.begin()
                        + static_cast<std::ptrdiff_t>(first + count));
            }
            if (!filtered_indices.empty()) {
                index_data = filtered_indices.data();
                index_count = filtered_indices.size();
            } else {
                index_count = 0;
            }
        }
        if (index_count > 0) {
            render_debug_shape_batch(
                cmd,
                scene.debug_shape_vertices,
                {index_data, index_count},
                ctx,
                debug_shape_pipeline_,
                debug_shape_vertices_,
                debug_shape_vertex_capacity_,
                debug_shape_indices_,
                debug_shape_index_capacity_);
        }
    }

    render_sound_debug_dots(cmd, scene.sound_debug_dot_instances, ctx);
}

void SceneDebugRenderer::render_sound_debug_dots(
    nw::gfx::CommandList* cmd,
    std::span<const SoundDebugDotInstance> instances,
    const nw::render::RenderContext& ctx)
{
    const size_t instance_bytes = instances.size_bytes();
    if (!cmd || !sound_debug_dot_pipeline_.valid()
        || !sound_debug_dot_vertices_.valid()
        || !sound_debug_dot_indices_.valid()
        || instances.empty()
        || instances.size() > std::numeric_limits<uint32_t>::max()
        || instance_bytes > std::numeric_limits<uint32_t>::max()) {
        return;
    }

    if (!sound_debug_dot_instances_.valid()
        || sound_debug_dot_instance_capacity_ < instances.size()) {
        if (sound_debug_dot_instances_.valid()) {
            nw::gfx::destroy_buffer(sound_debug_dot_instances_);
        }
        sound_debug_dot_instances_ = nw::gfx::create_buffer(ctx_, {
                                                                      .size = instance_bytes,
                                                                      .usage = nw::gfx::BufferUsage::Storage,
                                                                      .cpu_visible = true,
                                                                  });
        sound_debug_dot_instance_capacity_ = sound_debug_dot_instances_.valid()
            ? instances.size()
            : 0;
    }
    if (!sound_debug_dot_instances_.valid()) {
        return;
    }

    auto* instance_data = nw::gfx::map_buffer(sound_debug_dot_instances_);
    if (!instance_data) {
        return;
    }
    std::memcpy(instance_data, instances.data(), instance_bytes);
    nw::gfx::unmap_buffer(sound_debug_dot_instances_);

    DebugShapeConstants constants{};
    constants.view = ctx.view;
    constants.projection = ctx.projection;
    const auto uniforms = nw::gfx::allocate_uniform_span(
        ctx_, sizeof(DebugShapeConstants));
    if (!uniforms.data) {
        return;
    }
    std::memcpy(uniforms.data, &constants, sizeof(DebugShapeConstants));

    nw::gfx::cmd_bind_pipeline(cmd, sound_debug_dot_pipeline_);
    nw::gfx::cmd_bind_vertex_buffer(
        cmd, sound_debug_dot_vertices_, sizeof(SoundDebugDotVertex));
    nw::gfx::cmd_bind_index_buffer(
        cmd, sound_debug_dot_indices_, sizeof(uint16_t));
    nw::gfx::cmd_bind_resources(cmd,
        sound_debug_dot_pipeline_, uniforms,
        nw::gfx::StorageSpan{
            sound_debug_dot_instances_, 0,
            static_cast<uint32_t>(instance_bytes)});
    nw::gfx::cmd_draw_indexed(cmd,
        static_cast<uint32_t>(kSoundDebugDotIndices.size()),
        static_cast<uint32_t>(instances.size()));
}

void SceneDebugRenderer::render_transient_debug_shapes(
    nw::gfx::CommandList* cmd,
    std::span<const DebugShapeVertex> vertices,
    std::span<const uint32_t> indices,
    uint64_t revision,
    bool depth_test,
    const nw::render::RenderContext& ctx)
{
    render_debug_shape_batch(
        cmd,
        vertices,
        indices,
        ctx,
        depth_test ? debug_shape_pipeline_ : xray_debug_shape_pipeline_,
        transient_debug_shape_vertices_,
        transient_debug_shape_vertex_capacity_,
        transient_debug_shape_indices_,
        transient_debug_shape_index_capacity_,
        revision,
        &uploaded_transient_debug_shape_revision_);
}

void SceneDebugRenderer::render_tile_grid_debug_shapes(
    nw::gfx::CommandList* cmd,
    std::span<const AreaTileGridVertex> vertices,
    std::span<const uint32_t> indices,
    uint64_t revision,
    const nw::render::RenderContext& ctx,
    glm::uvec2 viewport_size)
{
    if (!cmd || !tile_grid_pipeline_.valid()
        || !synchronize_debug_shape_batch(
            ctx_,
            vertices,
            indices,
            tile_grid_debug_shape_vertices_,
            tile_grid_debug_shape_vertex_capacity_,
            tile_grid_debug_shape_indices_,
            tile_grid_debug_shape_index_capacity_,
            revision,
            &uploaded_tile_grid_debug_shape_revision_)) {
        return;
    }

    AreaTileGridConstants constants{};
    constants.view = ctx.view;
    constants.projection = ctx.projection;
    constants.viewport_line = {
        static_cast<float>(std::max(viewport_size.x, 1u)),
        static_cast<float>(std::max(viewport_size.y, 1u)),
        kAreaTileGridLineWidthPixels,
        kAreaTileGridDepthBias,
    };
    const auto uniforms = nw::gfx::allocate_uniform_span(
        ctx_, sizeof(AreaTileGridConstants));
    if (!uniforms.data) {
        return;
    }
    std::memcpy(uniforms.data, &constants, sizeof(AreaTileGridConstants));
    nw::gfx::cmd_bind_pipeline(cmd, tile_grid_pipeline_);
    nw::gfx::cmd_bind_vertex_buffer(
        cmd, tile_grid_debug_shape_vertices_, sizeof(AreaTileGridVertex));
    nw::gfx::cmd_bind_index_buffer(
        cmd, tile_grid_debug_shape_indices_, sizeof(uint32_t));
    nw::gfx::cmd_bind_resources(cmd, tile_grid_pipeline_, uniforms);
    nw::gfx::cmd_draw_indexed(cmd, static_cast<uint32_t>(indices.size()));
}

void SceneDebugRenderer::render_debug_shape_batch(
    nw::gfx::CommandList* cmd,
    std::span<const DebugShapeVertex> vertices,
    std::span<const uint32_t> indices,
    const nw::render::RenderContext& ctx,
    nw::gfx::Handle<nw::gfx::Pipeline> pipeline,
    nw::gfx::Handle<nw::gfx::Buffer>& vertex_buffer,
    size_t& vertex_capacity,
    nw::gfx::Handle<nw::gfx::Buffer>& index_buffer,
    size_t& index_capacity,
    uint64_t revision,
    uint64_t* uploaded_revision)
{
    if (!cmd || !pipeline.valid()
        || !synchronize_debug_shape_batch(
            ctx_, vertices, indices,
            vertex_buffer, vertex_capacity,
            index_buffer, index_capacity,
            revision, uploaded_revision)) {
        return;
    }

    DebugShapeConstants sc{};
    sc.view = ctx.view;
    sc.projection = ctx.projection;

    auto uniforms = nw::gfx::allocate_uniform_span(ctx_, sizeof(DebugShapeConstants));
    if (uniforms.data) {
        std::memcpy(uniforms.data, &sc, sizeof(DebugShapeConstants));
        nw::gfx::cmd_bind_pipeline(cmd, pipeline);
        nw::gfx::cmd_bind_vertex_buffer(cmd, vertex_buffer, sizeof(DebugShapeVertex));
        nw::gfx::cmd_bind_index_buffer(cmd, index_buffer, sizeof(uint32_t));
        nw::gfx::cmd_bind_resources(cmd, pipeline, uniforms);
        nw::gfx::cmd_draw_indexed(cmd, static_cast<uint32_t>(indices.size()));
    }
}

void SceneDebugRenderer::render_selection_bounds(
    nw::gfx::CommandList* cmd,
    const nw::render::Bounds& bounds,
    const nw::render::RenderContext& ctx,
    const glm::vec4& color)
{
    if (!cmd || !xray_debug_shape_pipeline_.valid()) {
        return;
    }

    const auto geometry = build_selection_bounds_geometry(bounds, ctx.camera_position, color);
    if (geometry.index_count == 0) {
        return;
    }

    if (!selection_bounds_vertices_.valid()) {
        selection_bounds_vertices_ = nw::gfx::create_buffer(ctx_, {
                                                                      .size = kSelectionBoundsVertexCount * sizeof(DebugShapeVertex),
                                                                      .usage = nw::gfx::BufferUsage::Vertex,
                                                                      .cpu_visible = true,
                                                                  });
    }
    if (!selection_bounds_indices_.valid()) {
        selection_bounds_indices_ = nw::gfx::create_buffer(ctx_, {
                                                                     .size = kSelectionBoundsIndexCount * sizeof(uint32_t),
                                                                     .usage = nw::gfx::BufferUsage::Index,
                                                                     .cpu_visible = true,
                                                                 });
    }
    if (!selection_bounds_vertices_.valid() || !selection_bounds_indices_.valid()) {
        return;
    }

    auto* vertex_data = nw::gfx::map_buffer(selection_bounds_vertices_);
    auto* index_data = nw::gfx::map_buffer(selection_bounds_indices_);
    if (!vertex_data || !index_data) {
        if (vertex_data) nw::gfx::unmap_buffer(selection_bounds_vertices_);
        if (index_data) nw::gfx::unmap_buffer(selection_bounds_indices_);
        return;
    }
    std::memcpy(vertex_data, geometry.vertices.data(), geometry.vertex_count * sizeof(DebugShapeVertex));
    std::memcpy(index_data, geometry.indices.data(), geometry.index_count * sizeof(uint32_t));
    nw::gfx::unmap_buffer(selection_bounds_vertices_);
    nw::gfx::unmap_buffer(selection_bounds_indices_);

    DebugShapeConstants constants{};
    constants.view = ctx.view;
    constants.projection = ctx.projection;
    auto uniforms = nw::gfx::allocate_uniform_span(ctx_, sizeof(DebugShapeConstants));
    if (!uniforms.data) {
        return;
    }
    std::memcpy(uniforms.data, &constants, sizeof(DebugShapeConstants));
    nw::gfx::cmd_bind_pipeline(cmd, xray_debug_shape_pipeline_);
    nw::gfx::cmd_bind_vertex_buffer(cmd, selection_bounds_vertices_, sizeof(DebugShapeVertex));
    nw::gfx::cmd_bind_index_buffer(cmd, selection_bounds_indices_, sizeof(uint32_t));
    nw::gfx::cmd_bind_resources(cmd, xray_debug_shape_pipeline_, uniforms);
    nw::gfx::cmd_draw_indexed(cmd, geometry.index_count);
}

static bool append_waypoint_values(PreviewScene& scene, const PreparedObjectOverlay& row)
{
    const size_t first_object_vertex = scene.debug_shape_vertices.size();
    const size_t first_sound_dot = scene.sound_debug_dot_instances.size();
    const size_t first_marker_index = scene.debug_shape_indices.size();
    append_point_marker(
        scene, row.position, {0.32f, 0.95f, 0.48f, 0.95f});
    const uint32_t marker_range = append_debug_shape_range(
        scene, DebugShapeCategory::waypoint, first_marker_index);
    return marker_range != kInvalidAreaRenderRecordIndex
        && append_debug_shape_selection_range(scene,
            DebugShapeCategory::waypoint,
            row.object,
            marker_range,
            {})
        && append_debug_object_range(scene,
            row.object, row.position,
            first_object_vertex, first_sound_dot);
}

static bool append_overlay_values(PreviewScene& scene, std::span<const PreparedObjectOverlay> input)
{
    bool appended = false;
    for (const auto& row : input) {
        switch (row.object.type) {
        case nw::ObjectType::trigger:
            appended |= append_trigger_values(scene, row);
            break;
        case nw::ObjectType::encounter:
            appended |= append_encounter_values(scene, row);
            break;
        case nw::ObjectType::sound:
            appended |= append_sound_values(scene, row);
            break;
        case nw::ObjectType::store:
            if (!row.marker_model_loaded) { appended |= append_store_values(scene, row); }
            break;
        case nw::ObjectType::waypoint:
            if (!row.marker_model_loaded) { appended |= append_waypoint_values(scene, row); }
            break;
        default:
            throw std::runtime_error("Unsupported overlay object type");
        }
    }
    return appended;
}

static bool append_native_overlay(PreviewScene& scene, const PreparedObjectOverlay& input)
{
    return append_overlay_values(scene, std::span{&input, 1});
}

bool append_trigger_debug_geometry(PreviewScene& scene, const nw::Trigger& trigger)
{
    const auto* geometry = nw::kernel::objects().components().find_geometry(trigger.handle());
    if (!geometry) { return false; }
    return append_native_overlay(scene, {.object = trigger.handle(), .position = object_spatial_location(trigger).position, .placement = object_spatial_transform(trigger), .points = geometry->points, .highlight_height = geometry->highlight_height});
}

bool append_encounter_debug_geometry(PreviewScene& scene, const nw::Encounter& encounter)
{
    const auto* geometry = nw::kernel::objects().components().find_geometry(encounter.handle());
    if (!geometry) { return false; }
    return append_native_overlay(scene, {.object = encounter.handle(), .position = object_spatial_location(encounter).position, .placement = object_spatial_transform(encounter), .points = geometry->points, .spawns = geometry->spawn_points, .spawn_model = "spawnpoint"});
}

bool append_sound_debug_geometry(PreviewScene& scene, const nw::Sound& sound,
    const nw::ObjectSoundDisplay* visual, bool marker_model_loaded)
{
    return append_native_overlay(scene, {.object = sound.handle(), .position = object_spatial_location(sound).position, .sound = visual ? std::span{visual, 1} : std::span<const nw::ObjectSoundDisplay>{}, .marker_model_loaded = marker_model_loaded});
}

bool append_store_debug_geometry(PreviewScene& scene, const nw::Store& store)
{
    return append_native_overlay(scene, {.object = store.handle(), .position = object_spatial_location(store).position});
}

bool append_waypoint_debug_geometry(PreviewScene& scene, const nw::Waypoint& waypoint)
{
    return append_native_overlay(scene, {.object = waypoint.handle(), .position = object_spatial_location(waypoint).position});
}

bool build_object_overlays(std::span<const PreparedObjectOverlay> input,
    PreviewScene& output, std::string& diagnostic)
{
    diagnostic.clear();
    try {
        const auto require = [](bool value, const char* error) { if (!value) { throw std::runtime_error(error); } };
        const auto finite = [](glm::vec3 value) { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); };
        require(input.size() <= 4096, "Overlay batch exceeds object limit");
        size_t points = 0, spawns = 0;
        std::vector<uint64_t> identities;
        for (const auto& row : input) {
            require(output.valid_object_identity(row.object) && finite(row.position), "Invalid overlay identity or position");
            identities.push_back(row.object.to_ull());
            for (int col = 0; col < 4; ++col) {
                for (int part = 0; part < 4; ++part) {
                    require(std::isfinite(row.placement[col][part]), "Invalid overlay placement");
                }
            }
            require(row.points.size() <= 65536 - points && row.spawns.size() <= 65536 - spawns, "Overlay geometry limit exceeded");
            points += row.points.size();
            spawns += row.spawns.size();
            require(row.sound.size() <= 1 && std::isfinite(row.highlight_height)
                    && std::isfinite(row.spawn_scale) && row.spawn_scale > 0
                    && row.spawn_model.size() <= Resref::maximum_size && row.spawn_model.find('\0') == row.spawn_model.npos,
                "Invalid overlay recipe");
            for (auto point : row.points) {
                require(finite(point), "Non-finite overlay point");
            }
            for (const auto& spawn : row.spawns) {
                require(finite(spawn.position) && std::isfinite(spawn.orientation), "Non-finite spawn point");
            }
            for (const auto& sound : row.sound) {
                require(std::isfinite(sound.distance_min) && std::isfinite(sound.distance_max)
                        && sound.distance_min >= 0 && sound.distance_max >= sound.distance_min,
                    "Invalid sound range");
            }
        }
        std::ranges::sort(identities);
        require(std::adjacent_find(identities.begin(), identities.end()) == identities.end(), "Duplicate overlay identity");
        PreviewScene staged;
        staged.owns_root_object = false;
        staged.external_object_identities = output.external_object_identities;
        (void)append_overlay_values(staged, input);
        output.debug_shape_vertices.swap(staged.debug_shape_vertices);
        output.debug_shape_indices.swap(staged.debug_shape_indices);
        output.debug_shape_ranges.swap(staged.debug_shape_ranges);
        output.sound_debug_dot_instances.swap(staged.sound_debug_dot_instances);
        output.debug_shape_selection_points.swap(staged.debug_shape_selection_points);
        output.debug_shape_selection_ranges.swap(staged.debug_shape_selection_ranges);
        output.debug_shape_object_ranges.swap(staged.debug_shape_object_ranges);
        return true;
    } catch (const std::exception& error) {
        diagnostic = error.what();
        return false;
    }
}

} // namespace nw::render::viewer
