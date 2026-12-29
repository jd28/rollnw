#include "area_render_scene.hpp"

#include "preview_model_draws.hpp"
#include "preview_scene.hpp"
#include "water_shore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/frustum.hpp>
#include <nw/render/model_asset.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <optional>
#include <tuple>

namespace nw::render::viewer {
namespace {

static constexpr uint32_t kInvalidChunkId = std::numeric_limits<uint32_t>::max();
static constexpr uint32_t kSortedVisibleStaticSurfaceThreshold = 4096;
static constexpr uint32_t kSortedVisibleStaticSurfaceMinimumSceneCoveragePercent = 50;
static constexpr float kAreaTileSelectionOutlineHeight = 1.0f;

uint32_t saturating_count(size_t value)
{
    return static_cast<uint32_t>(std::min<size_t>(value, std::numeric_limits<uint32_t>::max()));
}

bool finite_vec3(const glm::vec3& value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool finite_ordered_bounds(const nw::render::Bounds& bounds) noexcept
{
    return finite_vec3(bounds.min) && finite_vec3(bounds.max)
        && bounds.min.x <= bounds.max.x
        && bounds.min.y <= bounds.max.y
        && bounds.min.z <= bounds.max.z;
}

bool object_matches_record_kind(nw::ObjectType kind, nw::ObjectHandle object) noexcept
{
    return kind == object.type
        && kind != nw::ObjectType::invalid
        && kind != nw::ObjectType::tile;
}

std::optional<float> ray_bounds_intersection(
    const ViewerRay& ray, const nw::render::Bounds& bounds) noexcept
{
    if (!finite_ordered_bounds(bounds)) {
        return std::nullopt;
    }

    float t_min = 0.0f;
    float t_max = std::numeric_limits<float>::infinity();
    for (glm::length_t axis = 0; axis < 3; ++axis) {
        const float origin = ray.origin[axis];
        const float direction = ray.direction[axis];
        const float minimum = bounds.min[axis];
        const float maximum = bounds.max[axis];
        if (std::abs(direction) <= 1.0e-8f) {
            if (origin < minimum || origin > maximum) {
                return std::nullopt;
            }
            continue;
        }

        const float inverse = 1.0f / direction;
        float near_distance = (minimum - origin) * inverse;
        float far_distance = (maximum - origin) * inverse;
        if (near_distance > far_distance) {
            std::swap(near_distance, far_distance);
        }
        t_min = std::max(t_min, near_distance);
        t_max = std::min(t_max, far_distance);
        if (t_max < t_min) {
            return std::nullopt;
        }
    }
    return t_min;
}

// Inscribe an ellipsoid in one moving model part. Transforming the ray to
// unit-sphere space leaves its parameter in world metres.
std::optional<float> ray_part_intersection(
    const ViewerRay& ray, const nw::render::Bounds& bounds) noexcept
{
    const auto radius = (bounds.max - bounds.min) * 0.5f;
    if (glm::any(glm::lessThanEqual(radius, glm::vec3{1.0e-6f}))) { return std::nullopt; }
    const auto origin = (ray.origin - bounds.center()) / radius;
    const auto direction = ray.direction / radius;
    const float speed_sq = glm::dot(direction, direction);
    if (!std::isfinite(speed_sq) || speed_sq <= 0.0f) { return std::nullopt; }
    const float center_t = -glm::dot(origin, direction) / speed_sq;
    const auto closest = origin + center_t * direction;
    const float chord_sq = 1.0f - glm::dot(closest, closest);
    if (!std::isfinite(chord_sq) || chord_sq < 0.0f) { return std::nullopt; }
    const float half_chord = std::sqrt(chord_sq / speed_sq);
    if (center_t + half_chord < 0.0f) { return std::nullopt; }
    return std::max(0.0f, center_t - half_chord);
}

std::optional<float> ray_triangle_intersection(
    const ViewerRay& ray, const AreaSurfaceTriangle& triangle) noexcept
{
    constexpr float kEpsilon = 1.0e-7f;
    const glm::vec3 edge0 = triangle.v1 - triangle.v0;
    const glm::vec3 edge1 = triangle.v2 - triangle.v0;
    // Use the same triangle normal for both distance terms. On a long,
    // thin blade, crossing a distant ray origin with an edge loses precision.
    const glm::vec3 normal = glm::cross(edge0, edge1);
    const float determinant = -glm::dot(ray.direction, normal);
    if (!std::isfinite(determinant) || std::abs(determinant) <= kEpsilon) {
        return std::nullopt;
    }

    const float inverse_determinant = 1.0f / determinant;
    const glm::vec3 origin_delta = ray.origin - triangle.v0;
    const glm::vec3 perpendicular = glm::cross(origin_delta, ray.direction);
    const float u = glm::dot(perpendicular, edge1) * inverse_determinant;
    if (!std::isfinite(u) || u < 0.0f || u > 1.0f) {
        return std::nullopt;
    }

    const float v = -glm::dot(perpendicular, edge0) * inverse_determinant;
    if (!std::isfinite(v) || v < 0.0f || u + v > 1.0f) {
        return std::nullopt;
    }

    const float distance = glm::dot(origin_delta, normal) * inverse_determinant;
    return std::isfinite(distance) && distance >= 0.0f
        ? std::optional<float>{distance}
        : std::nullopt;
}

bool upward_surface_normal(
    const AreaSurfaceTriangle& triangle, glm::vec3& normal) noexcept
{
    constexpr float kMinimumUpwardRatio = 1.0e-4f;
    const glm::vec3 cross = glm::cross(
        triangle.v1 - triangle.v0, triangle.v2 - triangle.v0);
    const float length_squared = glm::dot(cross, cross);
    if (!finite_vec3(cross) || !std::isfinite(length_squared)
        || length_squared <= 1.0e-12f) {
        return false;
    }

    const float length = std::sqrt(length_squared);
    if (cross.z <= length * kMinimumUpwardRatio) {
        return false;
    }
    normal = cross / length;
    return finite_vec3(normal);
}

void expand_bounds_with_point(
    nw::render::Bounds& bounds, const glm::vec3& point, bool& initialized) noexcept
{
    if (!initialized) {
        bounds = {.min = point, .max = point};
        initialized = true;
        return;
    }
    bounds.min = glm::min(bounds.min, point);
    bounds.max = glm::max(bounds.max, point);
}

template <typename Vertex, typename Index>
bool append_tile_surface_triangles(
    std::span<const Vertex> vertices,
    std::span<const Index> indices,
    const glm::mat4& world,
    std::optional<glm::vec2> shore_heights,
    std::vector<AreaSurfaceTriangle>& triangles,
    nw::render::Bounds& bounds,
    bool& has_bounds)
{
    const size_t triangle_count = indices.size() / 3u;
    for (size_t triangle_index = 0; triangle_index < triangle_count; ++triangle_index) {
        const size_t i0 = static_cast<size_t>(indices[triangle_index * 3u]);
        const size_t i1 = static_cast<size_t>(indices[triangle_index * 3u + 1u]);
        const size_t i2 = static_cast<size_t>(indices[triangle_index * 3u + 2u]);
        if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) {
            continue;
        }

        const AreaSurfaceTriangle triangle{
            .v0 = glm::vec3(world * glm::vec4(vertices[i0].position, 1.0f)),
            .v1 = glm::vec3(world * glm::vec4(vertices[i1].position, 1.0f)),
            .v2 = glm::vec3(world * glm::vec4(vertices[i2].position, 1.0f)),
        };
        glm::vec3 normal{0.0f};
        if (!finite_vec3(triangle.v0) || !finite_vec3(triangle.v1) || !finite_vec3(triangle.v2)) {
            continue;
        }
        // Picking still checks for an upward normal. Keep walls and hull
        // undersides only where they can intersect this tile's waterline.
        if (!upward_surface_normal(triangle, normal)) {
            if (!shore_heights
                || std::min({triangle.v0.z, triangle.v1.z, triangle.v2.z}) > shore_heights->y
                || std::max({triangle.v0.z, triangle.v1.z, triangle.v2.z}) <= shore_heights->x) {
                continue;
            }
        }
        if (triangles.size() == std::numeric_limits<uint32_t>::max()) {
            return false;
        }

        triangles.push_back(triangle);
        expand_bounds_with_point(bounds, triangle.v0, has_bounds);
        expand_bounds_with_point(bounds, triangle.v1, has_bounds);
        expand_bounds_with_point(bounds, triangle.v2, has_bounds);
    }
    return true;
}

bool append_tile_surface_range(
    const nw::render::RenderModel& model,
    const nw::render::ModelInstance* instance,
    const glm::mat4& root,
    const glm::mat4& output_from_world,
    std::vector<AreaSurfaceRange>& ranges,
    std::vector<AreaSurfaceTriangle>& triangles)
{
    if (triangles.size() > std::numeric_limits<uint32_t>::max()) {
        return false;
    }

    const size_t triangle_begin = triangles.size();
    nw::render::Bounds bounds{};
    bool has_bounds = false;
    size_t solid_triangle_end = triangle_begin;
    size_t neighbor_triangle_begin = triangle_begin;
    size_t liquid_end = triangle_begin;
    constexpr uint8_t liquid_group = 255;
    for (const uint8_t group : {liquid_group, kTileFadeNone, kTileFadeFadeable, kTileFadeNeighbor}) {
        std::optional<glm::vec2> shore_heights;
        if (group == kTileFadeNone) {
            liquid_end = triangles.size();
            if (liquid_end > triangle_begin) {
                shore_heights = glm::vec2{bounds.min.z + kShoreHeight - kWaterLevelTolerance,
                    bounds.max.z + kShoreHeight + kWaterLevelTolerance};
            }
        }
        if (group == kTileFadeFadeable) { solid_triangle_end = triangles.size(); }
        if (group == kTileFadeNeighbor) { neighbor_triangle_begin = triangles.size(); }
        for (const auto& primitive : model.primitives) {
            const auto* surface = primitive.material < model.materials.size() ? &model.materials[primitive.material] : nullptr;
            const bool liquid = surface && (surface->alpha_mode == MaterialMode::water || surface->procedural_liquid);
            const auto flag = liquid ? liquid_group : tile_fade_is_fadeable(primitive.tile_fade) ? primitive.tile_fade
                                                                                                 : kTileFadeNone;
            if (flag != group) { continue; }
            if (primitive.skinned || primitive.vertex_count == 0u || primitive.index_count < 3u) {
                continue;
            }
            if (!liquid && surface) {
                if (surface->alpha_mode == MaterialMode::cutout || surface->alpha_mode == MaterialMode::transparent
                    || surface->double_sided) {
                    continue;
                }
            }
            if (!primitive.vertices.valid() || !primitive.indices.valid()) {
                triangles.resize(triangle_begin);
                return false;
            }

            const auto* vertices = static_cast<const nw::render::Vertex*>(nw::gfx::map_buffer(primitive.vertices));
            const auto* indices = nw::gfx::map_buffer(primitive.indices);
            if (!vertices || !indices) {
                if (vertices) {
                    nw::gfx::unmap_buffer(primitive.vertices);
                }
                if (indices) {
                    nw::gfx::unmap_buffer(primitive.indices);
                }
                triangles.resize(triangle_begin);
                return false;
            }

            const glm::mat4 world = output_from_world
                * nw::render::model_instance_primitive_world_transform(
                    instance, root, primitive);
            bool appended = false;
            if (primitive.index_stride == sizeof(uint16_t)) {
                appended = append_tile_surface_triangles(
                    std::span{vertices, primitive.vertex_count},
                    std::span{static_cast<const uint16_t*>(indices), primitive.index_count},
                    world,
                    shore_heights,
                    triangles,
                    bounds,
                    has_bounds);
            } else if (primitive.index_stride == sizeof(uint32_t)) {
                appended = append_tile_surface_triangles(
                    std::span{vertices, primitive.vertex_count},
                    std::span{static_cast<const uint32_t*>(indices), primitive.index_count},
                    world,
                    shore_heights,
                    triangles,
                    bounds,
                    has_bounds);
            }
            nw::gfx::unmap_buffer(primitive.vertices);
            nw::gfx::unmap_buffer(primitive.indices);
            if (!appended) {
                triangles.resize(triangle_begin);
                return false;
            }
        }
    }

    if (!has_bounds || triangles.size() == triangle_begin) {
        return true;
    }
    ranges.push_back(AreaSurfaceRange{
        .bounds = bounds,
        .first_triangle = static_cast<uint32_t>(triangle_begin),
        .triangle_count = static_cast<uint32_t>(triangles.size() - triangle_begin),
        .fadeable_triangle_count = static_cast<uint32_t>(triangles.size() - solid_triangle_end),
        .neighbor_triangle_count = static_cast<uint32_t>(triangles.size() - neighbor_triangle_begin),
        .liquid_triangle_count = static_cast<uint32_t>(liquid_end - triangle_begin),
    });
    return true;
}

const AreaRenderSourceInfo& source_info_for_render_model(const PreviewScene& scene, size_t index)
{
    static const AreaRenderSourceInfo kDefaultInfo{};
    if (index < scene.static_area_model_info.size()) {
        return scene.static_area_model_info[index];
    }
    return kDefaultInfo;
}

bool has_opaque_cutout_pass(uint8_t pass_mask) noexcept
{
    return (pass_mask & 0x1u) != 0;
}

bool has_water_pass(uint8_t pass_mask) noexcept
{
    return (pass_mask & 0x2u) != 0;
}

bool has_transparent_pass(uint8_t pass_mask) noexcept
{
    return (pass_mask & 0x4u) != 0;
}

bool has_flag(uint8_t flags, AreaRenderScene::RecordFlag flag) noexcept
{
    return (flags & static_cast<uint8_t>(flag)) != 0;
}

void set_flag(uint8_t& flags, AreaRenderScene::RecordFlag flag, bool enabled) noexcept
{
    if (enabled) {
        flags |= static_cast<uint8_t>(flag);
    } else {
        flags &= static_cast<uint8_t>(~static_cast<uint8_t>(flag));
    }
}

uint8_t render_model_pass_mask(const nw::render::RenderModel& model, const ModelInstance* instance, const ModelMaterialOverrideStore& overrides) noexcept
{
    uint8_t result = 0;
    for (const auto& primitive : model.primitives) {
        if (primitive.index_count == 0 || primitive.material >= model.materials.size()) {
            continue;
        }
        const auto* replacement = instance && primitive.material < instance->material_override_handles.size()
            ? overrides.get(instance->material_override_handles[primitive.material])
            : nullptr;
        switch (replacement ? replacement->material.alpha_mode : model.materials[primitive.material].alpha_mode) {
        case nw::render::MaterialMode::opaque:
        case nw::render::MaterialMode::cutout:
            result |= 0x1u;
            break;
        case nw::render::MaterialMode::water:
            result |= 0x2u;
            break;
        case nw::render::MaterialMode::transparent:
            result |= 0x4u;
            break;
        }
    }
    return result;
}

bool render_model_casts_shadow(const nw::render::RenderModel& model) noexcept
{
    const auto summary = model.shadow.valid
        ? model.shadow
        : nw::render::summarize_render_model_shadows(model);
    return summary.casts_shadow;
}

bool local_light_affects_bounds(
    const nw::render::LocalLight& light,
    const nw::render::Bounds& bounds) noexcept
{
    if (light.radius <= 1.0e-4f) {
        return false;
    }
    const glm::vec3 closest
        = glm::clamp(light.position, bounds.min, bounds.max);
    glm::vec3 delta = light.position - closest;
    if (light.contribution
        == nw::render::LocalLightContribution::ambient) {
        delta.z *= std::clamp(light.vertical_scale, 0.0f, 1.0f);
    }
    return glm::dot(delta, delta) < light.radius * light.radius;
}

void collect_local_light_indices_for_bounds(
    std::vector<uint32_t>& indices,
    std::span<const nw::render::LocalLight> lights,
    const nw::render::Bounds& bounds)
{
    for (size_t light_index = 0; light_index < lights.size(); ++light_index) {
        if (light_index > std::numeric_limits<uint32_t>::max()) {
            break;
        }
        if (local_light_affects_bounds(lights[light_index], bounds)) {
            indices.push_back(static_cast<uint32_t>(light_index));
        }
    }
}

std::span<const uint32_t> prepared_surface_index_span(
    std::span<const uint32_t> indices,
    const std::array<uint32_t, 5>& offsets,
    uint32_t first_pass_index,
    uint32_t one_past_last_pass_index) noexcept
{
    if (first_pass_index >= one_past_last_pass_index || one_past_last_pass_index >= offsets.size()) {
        return {};
    }
    const uint32_t begin = offsets[first_pass_index];
    const uint32_t end = offsets[one_past_last_pass_index];
    if (end <= begin || end > indices.size()) {
        return {};
    }
    return std::span<const uint32_t>{
        indices.data() + begin,
        static_cast<size_t>(end - begin),
    };
}

bool prepared_surface_index_less(
    std::span<const nw::render::PreparedModelSurfaceDraw> surfaces,
    uint32_t lhs,
    uint32_t rhs) noexcept
{
    const bool lhs_valid = lhs < surfaces.size();
    const bool rhs_valid = rhs < surfaces.size();
    if (lhs_valid != rhs_valid) {
        return lhs_valid;
    }
    if (!lhs_valid) {
        return lhs < rhs;
    }
    const auto& lhs_surface = surfaces[lhs];
    const auto& rhs_surface = surfaces[rhs];
    if (nw::render::prepared_model_surface_sort_less(lhs_surface, rhs_surface)) {
        return true;
    }
    if (nw::render::prepared_model_surface_sort_less(rhs_surface, lhs_surface)) {
        return false;
    }
    return lhs < rhs;
}

void sort_prepared_surface_indices(
    std::vector<uint32_t>& indices,
    std::span<const nw::render::PreparedModelSurfaceDraw> surfaces)
{
    std::sort(indices.begin(), indices.end(), [&](uint32_t lhs, uint32_t rhs) noexcept {
        return prepared_surface_index_less(surfaces, lhs, rhs);
    });
}

void rebuild_prepared_surface_pass_offsets(
    std::array<uint32_t, 5>& offsets,
    std::span<const uint32_t> indices,
    std::span<const nw::render::PreparedModelSurfaceDraw> surfaces) noexcept
{
    offsets.fill(saturating_count(indices.size()));
    uint32_t cursor = 0;
    for (uint32_t pass_index = 0; pass_index < 4u; ++pass_index) {
        offsets[pass_index] = cursor;
        while (cursor < indices.size()) {
            const uint32_t surface_index = indices[cursor];
            if (surface_index >= surfaces.size()
                || nw::render::prepared_model_surface_pass_index(surfaces[surface_index].material_mode)
                    != pass_index) {
                break;
            }
            ++cursor;
        }
    }
    offsets[4] = cursor;
}

void rebuild_prepared_surface_indices(
    std::vector<uint32_t>& indices,
    std::array<uint32_t, 5>& offsets,
    std::span<const nw::render::PreparedModelSurfaceDraw> surfaces)
{
    indices.clear();
    const uint32_t count = saturating_count(surfaces.size());
    indices.reserve(count);
    for (uint32_t surface_index = 0; surface_index < count; ++surface_index) {
        indices.push_back(surface_index);
    }
    sort_prepared_surface_indices(indices, surfaces);
    rebuild_prepared_surface_pass_offsets(offsets, indices, surfaces);
}

bool rebuild_area_prepared_surface_indices(
    std::vector<uint32_t>& indices,
    std::array<uint32_t, 5>& offsets,
    std::span<const nw::render::PreparedModelSurfaceDraw> surfaces,
    std::span<const uint32_t> surface_offsets,
    std::span<const uint32_t> model_indices)
{
    if (surface_offsets.size() != model_indices.size() + 1u
        || surface_offsets.empty()
        || surface_offsets.front() != 0u
        || surface_offsets.back() != surfaces.size()) {
        return false;
    }

    std::array<uint32_t, 8> bucket_counts{};
    for (size_t record_index = 0;
        record_index < model_indices.size(); ++record_index) {
        if ((record_index > 0u
                && model_indices[record_index - 1u]
                    >= model_indices[record_index])
            || surface_offsets[record_index]
                > surface_offsets[record_index + 1u]
            || surface_offsets[record_index + 1u]
                > surfaces.size()) {
            return false;
        }
        for (uint32_t surface_index
            = surface_offsets[record_index];
            surface_index < surface_offsets[record_index + 1u];
            ++surface_index) {
            const auto& surface = surfaces[surface_index];
            const uint32_t pass
                = nw::render::prepared_model_surface_pass_index(
                    surface.material_mode);
            if (pass >= 4u
                || surface.instance_source_index
                    != model_indices[record_index]) {
                return false;
            }
            ++bucket_counts[pass * 2u
                + (surface.skinned ? 1u : 0u)];
        }
    }

    std::array<uint32_t, 8> bucket_offsets{};
    uint32_t cursor = 0u;
    for (uint32_t bucket = 0u;
        bucket < bucket_counts.size(); ++bucket) {
        bucket_offsets[bucket] = cursor;
        cursor += bucket_counts[bucket];
    }
    if (cursor != surfaces.size()) {
        return false;
    }

    indices.resize(surfaces.size());
    auto write_offsets = bucket_offsets;
    std::vector<uint32_t> record_indices;
    for (size_t record_index = 0;
        record_index < model_indices.size(); ++record_index) {
        record_indices.clear();
        const uint32_t begin = surface_offsets[record_index];
        const uint32_t end = surface_offsets[record_index + 1u];
        record_indices.reserve(end - begin);
        for (uint32_t surface_index = begin;
            surface_index < end; ++surface_index) {
            record_indices.push_back(surface_index);
        }
        sort_prepared_surface_indices(record_indices, surfaces);
        for (const uint32_t surface_index : record_indices) {
            const auto& surface = surfaces[surface_index];
            const uint32_t pass
                = nw::render::prepared_model_surface_pass_index(
                    surface.material_mode);
            const uint32_t bucket = pass * 2u
                + (surface.skinned ? 1u : 0u);
            indices[write_offsets[bucket]++] = surface_index;
        }
    }

    for (uint32_t pass = 0u; pass < 4u; ++pass) {
        offsets[pass] = bucket_offsets[pass * 2u];
    }
    offsets[4] = cursor;
    return true;
}

void append_area_visible_dynamic_render_model_handle(
    std::vector<nw::render::ModelInstanceHandle>& out,
    const AreaRenderScene& scene,
    uint32_t record_index)
{
    const auto handles = scene.model_instance_handles();
    const auto flags = scene.flags();
    if (record_index >= handles.size()
        || record_index >= flags.size()
        || has_flag(flags[record_index],
            AreaRenderScene::RecordFlag::static_candidate)) {
        return;
    }

    const auto handle = handles[record_index];
    if (handle.valid()) {
        out.push_back(handle);
    }
}

void expand_bounds(Bounds& target, const Bounds& source, bool& initialized) noexcept
{
    if (!initialized) {
        target = source;
        initialized = true;
        return;
    }
    target.min = glm::min(target.min, source.min);
    target.max = glm::max(target.max, source.max);
}

void count_kind(AreaRenderSceneStats& stats, nw::ObjectType kind) noexcept
{
    switch (kind) {
    case nw::ObjectType::tile:
        ++stats.tile_record_count;
        break;
    case nw::ObjectType::creature:
        ++stats.creature_record_count;
        break;
    case nw::ObjectType::door:
        ++stats.door_record_count;
        break;
    case nw::ObjectType::item:
        ++stats.item_record_count;
        break;
    case nw::ObjectType::placeable:
        ++stats.placeable_record_count;
        break;
    case nw::ObjectType::waypoint:
        ++stats.waypoint_record_count;
        break;
    case nw::ObjectType::invalid:
        ++stats.unknown_record_count;
        break;
    default:
        ++stats.unknown_record_count;
        break;
    }
}

void decrement_count(uint32_t& value) noexcept
{
    if (value > 0) {
        --value;
    }
}

uint32_t area_chunk_id(const PreviewScene& scene, const AreaRenderSourceInfo& info, const nw::render::Bounds& bounds)
{
    if (scene.area_width <= 0 || scene.area_height <= 0) {
        return kInvalidChunkId;
    }
    if (info.object.type != nw::ObjectType::invalid && !info.static_candidate) {
        return kInvalidChunkId;
    }

    int32_t chunk_x = info.tile_x;
    int32_t chunk_y = info.tile_y;
    if (chunk_x < 0 || chunk_y < 0) {
        const glm::vec3 center = bounds.center();
        chunk_x = static_cast<int32_t>(std::floor(center.x / kAreaRenderTileSize));
        chunk_y = static_cast<int32_t>(std::floor(center.y / kAreaRenderTileSize));
    }

    chunk_x = std::clamp(chunk_x, 0, scene.area_width - 1);
    chunk_y = std::clamp(chunk_y, 0, scene.area_height - 1);
    return static_cast<uint32_t>(chunk_y * scene.area_width + chunk_x);
}

std::optional<ViewerRay> normalized_viewer_ray(const ViewerRay& ray) noexcept
{
    if (!finite_vec3(ray.origin) || !finite_vec3(ray.direction)) {
        return std::nullopt;
    }

    const float direction_length = glm::length(ray.direction);
    if (!std::isfinite(direction_length) || direction_length <= 1.0e-8f) {
        return std::nullopt;
    }
    return ViewerRay{
        .origin = ray.origin,
        .direction = ray.direction / direction_length,
    };
}

uint32_t packed_u8_lane(uint32_t value, uint32_t lane) noexcept
{
    return (value >> (lane * 8u)) & 0xffu;
}

template <typename SkinnedVertex>
glm::vec3 skinned_vertex_position(
    const SkinnedVertex& vertex,
    std::span<const glm::mat4> bones) noexcept
{
    glm::mat4 skin{0.0f};
    for (uint32_t lane = 0; lane < 4u; ++lane) {
        const uint32_t joint = packed_u8_lane(vertex.joint_indices, lane);
        const float weight = static_cast<float>(packed_u8_lane(vertex.joint_weights, lane)) / 255.0f;
        if (joint < bones.size()) {
            skin += bones[joint] * weight;
        }
    }
    return glm::vec3(skin * glm::vec4(vertex.position, 1.0f));
}

template <typename Index, typename PositionAt>
bool visit_indexed_triangles(
    const auto& visit,
    const Index* indices,
    uint32_t index_count,
    uint32_t vertex_count,
    PositionAt&& position_at) noexcept
{
    if (!indices) {
        return false;
    }

    bool traceable = false;
    const uint32_t triangle_index_count = index_count - index_count % 3u;
    for (uint32_t offset = 0; offset < triangle_index_count; offset += 3u) {
        const uint32_t i0 = static_cast<uint32_t>(indices[offset]);
        const uint32_t i1 = static_cast<uint32_t>(indices[offset + 1u]);
        const uint32_t i2 = static_cast<uint32_t>(indices[offset + 2u]);
        if (i0 >= vertex_count || i1 >= vertex_count || i2 >= vertex_count) {
            continue;
        }

        const AreaSurfaceTriangle triangle{
            .v0 = position_at(i0),
            .v1 = position_at(i1),
            .v2 = position_at(i2),
        };
        if (!traceable) {
            const auto normal = glm::cross(triangle.v1 - triangle.v0, triangle.v2 - triangle.v0);
            traceable = finite_vec3(normal) && glm::dot(normal, normal) > 0.0f;
        }
        visit(triangle);
    }
    return traceable;
}

template <typename Vertex>
bool visit_static_geometry(
    const auto& visit,
    const Vertex* vertices,
    uint32_t vertex_count,
    const void* indices,
    uint32_t index_count,
    uint32_t index_stride,
    const glm::mat4& world) noexcept
{
    if (!vertices || !indices) {
        return false;
    }
    const auto position_at = [vertices, &world](uint32_t index) noexcept {
        return glm::vec3(world * glm::vec4(vertices[index].position, 1.0f));
    };
    if (index_stride == sizeof(uint16_t)) {
        return visit_indexed_triangles(
            visit, static_cast<const uint16_t*>(indices), index_count, vertex_count, position_at);
    } else if (index_stride == sizeof(uint32_t)) {
        return visit_indexed_triangles(
            visit, static_cast<const uint32_t*>(indices), index_count, vertex_count, position_at);
    }
    return false;
}

template <typename Vertex>
bool visit_skinned_geometry(
    const auto& visit,
    const Vertex* vertices,
    uint32_t vertex_count,
    const void* indices,
    uint32_t index_count,
    uint32_t index_stride,
    std::span<const glm::mat4> bones,
    const glm::mat4& world) noexcept
{
    if (!vertices || !indices || bones.empty()) {
        return false;
    }
    const auto position_at = [vertices, bones, &world](uint32_t index) noexcept {
        const glm::vec3 local = skinned_vertex_position(vertices[index], bones);
        return glm::vec3(world * glm::vec4(local, 1.0f));
    };
    if (index_stride == sizeof(uint16_t)) {
        return visit_indexed_triangles(
            visit, static_cast<const uint16_t*>(indices), index_count, vertex_count, position_at);
    } else if (index_stride == sizeof(uint32_t)) {
        return visit_indexed_triangles(
            visit, static_cast<const uint32_t*>(indices), index_count, vertex_count, position_at);
    }
    return false;
}

bool build_render_model_selection_bones(
    std::array<glm::mat4, nw::render::kModelMaxSkinBones>& bones,
    const nw::render::RenderModel& model,
    const nw::render::Primitive& primitive,
    const nw::render::ModelInstance* instance) noexcept
{
    std::span<const glm::mat4> source_matrices;
    bool source_available = false;
    if (instance && primitive.skin < instance->animation.skin_matrices.size()) {
        const auto& sampled = instance->animation.skin_matrices[primitive.skin];
        source_matrices = sampled;
        source_available = true;
    }
    uint32_t matrix_count = 0;
    return nw::render::build_model_primitive_skinning_matrices(
        bones,
        model,
        primitive,
        source_matrices,
        source_available,
        matrix_count);
}

constexpr float kClickThroughFadeThreshold = 0.05f;

// Returns whether the record had geometry available for picking.
bool visit_render_model_triangles(
    const auto& visit,
    uint32_t model_index,
    const nw::render::ModelInstanceHandle instance_handle,
    const PreviewScene& scene,
    TileCutaway fade = {}) noexcept
{
    if (model_index >= scene.static_models.size() || !scene.static_models[model_index]) {
        return false;
    }
    const auto* instance = scene.model_instances.get(instance_handle);
    if (!instance || instance->render_model_index != model_index) {
        return false;
    }

    bool traceable = false;
    const auto& model = *scene.static_models[model_index];
    for (const auto& primitive : model.primitives) {
        if (fade.amount(primitive.tile_fade) > kClickThroughFadeThreshold) {
            continue;
        }
        if (primitive.vertex_count == 0u || primitive.index_count == 0u
            || !primitive.vertices.valid() || !primitive.indices.valid()) {
            continue;
        }

        const auto* vertices = nw::gfx::map_buffer(primitive.vertices);
        const auto* indices = nw::gfx::map_buffer(primitive.indices);
        if (!vertices || !indices) {
            if (vertices) {
                nw::gfx::unmap_buffer(primitive.vertices);
            }
            if (indices) {
                nw::gfx::unmap_buffer(primitive.indices);
            }
            continue;
        }

        const glm::mat4 world = nw::render::model_instance_primitive_world_transform(
            instance, instance->root_transform, primitive);
        if (primitive.skinned) {
            std::array<glm::mat4, nw::render::kModelMaxSkinBones> bones;
            if (build_render_model_selection_bones(bones, model, primitive, instance)) {
                traceable |= visit_skinned_geometry(
                    visit,
                    static_cast<const nw::render::SkinnedVertex*>(vertices),
                    primitive.vertex_count,
                    indices,
                    primitive.index_count,
                    primitive.index_stride,
                    bones,
                    world);
            }
        } else {
            traceable |= visit_static_geometry(
                visit,
                static_cast<const nw::render::Vertex*>(vertices),
                primitive.vertex_count,
                indices,
                primitive.index_count,
                primitive.index_stride,
                world);
        }
        nw::gfx::unmap_buffer(primitive.vertices);
        nw::gfx::unmap_buffer(primitive.indices);
    }
    return traceable;
}

bool valid_area_object_selection_records(const AreaRenderScene& records) noexcept
{
    const size_t count = records.bounds().size();
    return count <= std::numeric_limits<uint32_t>::max()
        && records.flags().size() == count
        && records.kinds().size() == count
        && records.object_handles().size() == count
        && records.model_indices().size() == count
        && records.model_instance_handles().size() == count
        && records.tile_xs().size() == count
        && records.tile_ys().size() == count;
}

bool debug_selection_category_enabled(
    const DebugShapeSelectionRange& range,
    AreaObjectSelectionOptions options) noexcept
{
    switch (range.category) {
    case DebugShapeCategory::trigger:
        return options.triggers_enabled && range.object.type == nw::ObjectType::trigger;
    case DebugShapeCategory::encounter:
        return options.encounters_enabled && range.object.type == nw::ObjectType::encounter;
    case DebugShapeCategory::sound:
        return range.object.type == nw::ObjectType::sound;
    case DebugShapeCategory::store:
        return range.object.type == nw::ObjectType::store;
    case DebugShapeCategory::waypoint:
        return range.object.type == nw::ObjectType::waypoint;
    case DebugShapeCategory::light:
    case DebugShapeCategory::general:
        return false;
    }
    return false;
}

bool point_on_polygon_edge_xy(
    const glm::vec2& point,
    const glm::vec2& a,
    const glm::vec2& b) noexcept
{
    const glm::vec2 edge = b - a;
    const glm::vec2 offset = point - a;
    const float edge_length_squared = glm::dot(edge, edge);
    if (edge_length_squared <= 1.0e-10f) {
        return glm::dot(offset, offset) <= 1.0e-8f;
    }
    const float cross = edge.x * offset.y - edge.y * offset.x;
    if (std::abs(cross) > 1.0e-4f * std::sqrt(edge_length_squared)) {
        return false;
    }
    const float projection = glm::dot(offset, edge);
    return projection >= 0.0f && projection <= edge_length_squared;
}

bool point_in_polygon_xy(const glm::vec2& point, std::span<const glm::vec3> polygon) noexcept
{
    if (polygon.size() < 3) {
        return false;
    }

    bool inside = false;
    size_t previous = polygon.size() - 1u;
    for (size_t current = 0; current < polygon.size(); ++current) {
        const glm::vec2 a{polygon[previous]};
        const glm::vec2 b{polygon[current]};
        if (point_on_polygon_edge_xy(point, a, b)) {
            return true;
        }
        if ((a.y > point.y) != (b.y > point.y)) {
            const float crossing_x = a.x + (point.y - a.y) * (b.x - a.x) / (b.y - a.y);
            if (point.x < crossing_x) {
                inside = !inside;
            }
        }
        previous = current;
    }
    return inside;
}

void trace_debug_shape_selection_range(
    const ViewerRay& ray,
    const DebugShapeSelectionRange& range,
    const PreviewScene& scene,
    float& nearest_distance) noexcept
{
    const auto bounds_distance = ray_bounds_intersection(ray, range.bounds);
    if (!bounds_distance || *bounds_distance >= nearest_distance) {
        return;
    }

    if (range.point_count >= 3u) {
        const uint64_t point_end = static_cast<uint64_t>(range.first_point) + range.point_count;
        if (point_end > scene.debug_shape_selection_points.size()
            || !std::isfinite(range.plane_z)
            || std::abs(ray.direction.z) <= 1.0e-8f) {
            return;
        }
        const float distance = (range.plane_z - ray.origin.z) / ray.direction.z;
        if (!std::isfinite(distance) || distance < 0.0f || distance >= nearest_distance) {
            return;
        }
        const glm::vec3 position = ray.origin + ray.direction * distance;
        const std::span polygon{
            scene.debug_shape_selection_points.data() + range.first_point,
            static_cast<size_t>(range.point_count)};
        if (point_in_polygon_xy(glm::vec2{position}, polygon)) {
            nearest_distance = distance;
        }
        return;
    }

    if (range.debug_shape_range_index >= scene.debug_shape_ranges.size()) {
        return;
    }
    const auto& debug_range = scene.debug_shape_ranges[range.debug_shape_range_index];
    const uint64_t index_end = static_cast<uint64_t>(debug_range.first_index) + debug_range.index_count;
    if (index_end > scene.debug_shape_indices.size()
        || scene.debug_shape_vertices.size() > std::numeric_limits<uint32_t>::max()) {
        return;
    }
    const auto position_at = [&scene](uint32_t index) noexcept {
        return scene.debug_shape_vertices[index].position;
    };
    visit_indexed_triangles(
        [&](const AreaSurfaceTriangle& triangle) {
            const auto distance = ray_triangle_intersection(ray, triangle);
            if (distance && *distance < nearest_distance) { nearest_distance = *distance; }
        },
        scene.debug_shape_indices.data() + debug_range.first_index,
        debug_range.index_count,
        static_cast<uint32_t>(scene.debug_shape_vertices.size()),
        position_at);
}

AreaObjectSelection select_area_object_geometry(
    const ViewerRay& ray,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    AreaObjectSelectionOptions options,
    std::span<const nw::ObjectHandle> candidates = {},
    AreaCandidateMode mode = AreaCandidateMode::exact)
{
    if (options.target != AreaObjectSelectionTarget::object
        && options.target != AreaObjectSelectionTarget::tile) {
        return {};
    }
    const auto normalized_ray = normalized_viewer_ray(ray);
    if (!normalized_ray) {
        return {};
    }

    const auto bounds = records.bounds();
    const auto flags = records.flags();
    const auto kinds = records.kinds();
    const auto objects = records.object_handles();
    const auto model_indices = records.model_indices();
    const auto instance_handles = records.model_instance_handles();
    const auto tile_xs = records.tile_xs();
    const auto tile_ys = records.tile_ys();
    AreaObjectSelection result;
    float nearest_distance = std::numeric_limits<float>::infinity();
    uint32_t body_part = kInvalidAreaRenderRecordIndex;
    float body_distance = std::numeric_limits<float>::infinity();
    const bool select_tiles = options.target == AreaObjectSelectionTarget::tile;

    for (uint32_t record_index = 0; record_index < bounds.size(); ++record_index) {
        if ((flags[record_index]
                & AreaRenderScene::RecordFlag::render_enabled)
            == 0u) {
            continue;
        }
        const bool preview_suppressed = (flags[record_index]
                                            & AreaRenderScene::RecordFlag::preview_suppressed)
            != 0u;
        const bool tile_preview = (flags[record_index]
                                      & AreaRenderScene::RecordFlag::tile_preview)
            != 0u;
        const bool tile_record = kinds[record_index] == nw::ObjectType::tile
            && tile_xs[record_index] >= 0
            && tile_ys[record_index] >= 0;
        const bool object_record = object_matches_record_kind(kinds[record_index], objects[record_index])
            && scene.valid_object_identity(objects[record_index]);
        if ((select_tiles && !tile_record) || (!select_tiles && !object_record)) {
            continue;
        }
        if ((select_tiles && tile_preview)
            || (!select_tiles && preview_suppressed)) {
            continue;
        }
        if (!candidates.empty()
            && std::find(candidates.begin(), candidates.end(), objects[record_index])
                == candidates.end()) {
            continue;
        }
        const auto bounds_distance = ray_bounds_intersection(*normalized_ray, bounds[record_index]);
        if (!bounds_distance || *bounds_distance >= nearest_distance) {
            continue;
        }

        float record_distance = nearest_distance;
        if (kinds[record_index] == nw::ObjectType::sound) {
            record_distance = *bounds_distance;
        } else {
            const auto model = model_indices[record_index];
            const auto fade = tile_cutaway_at(options.model_fade_amounts, model);
            const bool traceable = visit_render_model_triangles(
                [&](const AreaSurfaceTriangle& triangle) {
                    const auto distance = ray_triangle_intersection(*normalized_ray, triangle);
                    if (distance && *distance < record_distance) { record_distance = *distance; }
                },
                model_indices[record_index], instance_handles[record_index], scene, fade);
            // Keep a fallback separately so even a farther mesh hit wins.
            if (mode == AreaCandidateMode::live_interaction && traceable
                && kinds[record_index] == nw::ObjectType::creature
                && record_distance == std::numeric_limits<float>::infinity()
                && *bounds_distance < body_distance) {
                const auto distance = ray_part_intersection(*normalized_ray, bounds[record_index]);
                if (distance && *distance < body_distance) {
                    body_part = record_index;
                    body_distance = *distance;
                }
            }
        }
        if (record_distance >= nearest_distance) {
            continue;
        }

        nearest_distance = record_distance;
        result = {
            .record_index = record_index,
            // Tile preview rows carry an internal handle used only to remove
            // their retained model rows. It is not an object selection.
            .object = tile_record ? nw::ObjectHandle{} : objects[record_index],
            .position = normalized_ray->origin + normalized_ray->direction * record_distance,
            .distance = record_distance,
            .tile_x = tile_xs[record_index],
            .tile_y = tile_ys[record_index],
            .kind = kinds[record_index],
            .source = AreaObjectSelectionSource::area_record,
            .status = AreaObjectSelectionStatus::hit,
        };
    }

    if (!select_tiles) {
        const size_t debug_range_count = std::min<size_t>(
            scene.debug_shape_selection_ranges.size(),
            static_cast<size_t>(std::numeric_limits<uint32_t>::max()));
        for (size_t range_index = 0; range_index < debug_range_count; ++range_index) {
            const auto& range = scene.debug_shape_selection_ranges[range_index];
            if (!debug_selection_category_enabled(range, options)
                || (range.debug_shape_range_index < scene.debug_shape_ranges.size()
                    && !scene.debug_shape_ranges[range.debug_shape_range_index].visible_for(scene.active_object))
                || !scene.valid_object_identity(range.object)
                || (!candidates.empty()
                    && std::find(candidates.begin(), candidates.end(), range.object)
                        == candidates.end())
                || !finite_ordered_bounds(range.bounds)) {
                continue;
            }

            float range_distance = nearest_distance;
            trace_debug_shape_selection_range(*normalized_ray, range, scene, range_distance);
            if (range_distance >= nearest_distance) {
                continue;
            }

            nearest_distance = range_distance;
            result = {
                .record_index = static_cast<uint32_t>(range_index),
                .object = range.object,
                .position = normalized_ray->origin + normalized_ray->direction * range_distance,
                .distance = range_distance,
                .source = AreaObjectSelectionSource::debug_shape,
                .status = AreaObjectSelectionStatus::hit,
            };
        }
    }

    if (result.status == AreaObjectSelectionStatus::hit) {
        return result;
    }
    if (body_part != kInvalidAreaRenderRecordIndex) {
        return {
            .record_index = body_part,
            .object = objects[body_part],
            .position = normalized_ray->origin + normalized_ray->direction * body_distance,
            .distance = body_distance,
            .kind = nw::ObjectType::creature,
            .source = AreaObjectSelectionSource::area_record,
            .status = AreaObjectSelectionStatus::hit,
        };
    }
    AreaObjectSelection miss;
    miss.status = AreaObjectSelectionStatus::miss;
    return miss;
}

bool finite_mat4(const glm::mat4& value) noexcept
{
    for (glm::length_t column = 0; column < 4; ++column) {
        for (glm::length_t row = 0; row < 4; ++row) {
            if (!std::isfinite(value[column][row])) {
                return false;
            }
        }
    }
    return true;
}

bool rigid_yaw_transform(const glm::mat4& value) noexcept
{
    constexpr float kEpsilon = 1.0e-4f;
    if (!finite_mat4(value)) {
        return false;
    }

    const glm::vec2 x_axis{value[0]};
    const glm::vec2 y_axis{value[1]};
    return std::abs(glm::dot(x_axis, x_axis) - 1.0f) <= kEpsilon
        && std::abs(glm::dot(y_axis, y_axis) - 1.0f) <= kEpsilon
        && std::abs(glm::dot(x_axis, y_axis)) <= kEpsilon
        && std::abs(value[0].z) <= kEpsilon
        && std::abs(value[1].z) <= kEpsilon
        && std::abs(value[2].x) <= kEpsilon
        && std::abs(value[2].y) <= kEpsilon
        && std::abs(value[2].z - 1.0f) <= kEpsilon
        && std::abs(value[0].w) <= kEpsilon
        && std::abs(value[1].w) <= kEpsilon
        && std::abs(value[2].w) <= kEpsilon
        && std::abs(value[3].w - 1.0f) <= kEpsilon
        && std::abs(glm::determinant(glm::mat2{value}) - 1.0f)
        <= kEpsilon;
}

bool valid_area_surface_geometry_protocol(
    std::span<const AreaSurfaceRange> geometries,
    std::span<const AreaSurfaceTriangle> triangles) noexcept
{
    if (geometries.size() > std::numeric_limits<uint32_t>::max()
        || triangles.size() > std::numeric_limits<uint32_t>::max()) {
        return false;
    }

    uint64_t triangle_offset = 0u;
    for (const auto& geometry : geometries) {
        if (geometry.first_triangle != triangle_offset
            || geometry.fadeable_triangle_count > geometry.triangle_count
            || geometry.neighbor_triangle_count > geometry.fadeable_triangle_count
            || geometry.liquid_triangle_count > geometry.triangle_count - geometry.fadeable_triangle_count) {
            return false;
        }
        triangle_offset += geometry.triangle_count;
        if (triangle_offset > triangles.size()
            || (geometry.triangle_count != 0u
                && !finite_ordered_bounds(geometry.bounds))) {
            return false;
        }
    }
    return triangle_offset == triangles.size();
}

bool valid_area_surface_instance_protocol(
    std::span<const AreaSurfaceRange> geometries,
    std::span<const AreaSurfaceTriangle> triangles,
    std::span<const AreaSurfaceInstance> instances) noexcept
{
    if (!valid_area_surface_geometry_protocol(geometries, triangles)) {
        return false;
    }
    for (const auto& instance : instances) {
        if (instance.geometry_index == kInvalidAreaRenderRecordIndex) {
            continue;
        }
        if (instance.geometry_index >= geometries.size()
            || !finite_ordered_bounds(instance.bounds)
            || !rigid_yaw_transform(instance.root)
            || !rigid_yaw_transform(instance.inverse_root)) {
            return false;
        }
    }
    return true;
}

uint32_t find_area_surface_geometry(
    std::span<const std::shared_ptr<nw::render::RenderModel>> models,
    const std::shared_ptr<nw::render::RenderModel>& model) noexcept
{
    const auto found = std::find(models.begin(), models.end(), model);
    return found == models.end()
        ? kInvalidAreaRenderRecordIndex
        : static_cast<uint32_t>(std::distance(models.begin(), found));
}

bool append_area_surface_geometry(
    const std::shared_ptr<nw::render::RenderModel>& model,
    const nw::render::ModelInstance* instance,
    std::vector<std::shared_ptr<nw::render::RenderModel>>& models,
    std::vector<uint32_t>& use_counts,
    std::vector<AreaSurfaceRange>& geometries,
    std::vector<AreaSurfaceTriangle>& triangles,
    uint32_t& geometry_index)
{
    geometry_index = kInvalidAreaRenderRecordIndex;
    if (!model || !instance
        || models.size() != use_counts.size()
        || models.size() != geometries.size()
        || models.size() >= std::numeric_limits<uint32_t>::max()
        || !rigid_yaw_transform(instance->root_transform)) {
        return false;
    }

    const size_t triangle_begin = triangles.size();
    const size_t range_begin = geometries.size();
    const glm::mat4 local_from_world
        = glm::inverse(instance->root_transform);
    if (!rigid_yaw_transform(local_from_world)
        || !append_tile_surface_range(
            *model, instance, instance->root_transform,
            local_from_world, geometries, triangles)) {
        triangles.resize(triangle_begin);
        geometries.resize(range_begin);
        return false;
    }
    if (geometries.size() == range_begin) {
        geometries.push_back({
            .first_triangle = static_cast<uint32_t>(triangle_begin),
        });
    }

    geometry_index = static_cast<uint32_t>(models.size());
    models.push_back(model);
    use_counts.push_back(0u);
    return true;
}

} // namespace

bool update_area_surface_instances(
    std::span<const AreaSurfaceInstanceUpdate> updates,
    uint32_t geometry_count,
    std::span<AreaSurfaceInstance> instances) noexcept
{
    for (size_t index = 0; index < updates.size(); ++index) {
        const auto& update = updates[index];
        if ((index > 0
                && updates[index - 1].model_index
                    >= update.model_index)
            || update.model_index >= instances.size()
            || update.geometry_index >= geometry_count
            || !finite_ordered_bounds(update.bounds)
            || !rigid_yaw_transform(update.root)
            || !rigid_yaw_transform(glm::inverse(update.root))) {
            return false;
        }
    }

    for (const auto& update : updates) {
        instances[update.model_index] = {
            .bounds = update.bounds,
            .root = update.root,
            .inverse_root = glm::inverse(update.root),
            .geometry_index = update.geometry_index,
        };
    }
    return true;
}

void trace_area_surface_instances(
    std::span<const ViewerRay> rays,
    std::span<const AreaSurfaceRange> geometries,
    std::span<const AreaSurfaceTriangle> triangles,
    std::span<const AreaSurfaceInstance> instances,
    std::span<AreaSurfaceHit> hits,
    std::span<const TileCutaway> model_fade_amounts) noexcept
{
    std::fill(hits.begin(), hits.end(), AreaSurfaceHit{});
    if (rays.size() != hits.size()
        || !valid_area_surface_instance_protocol(
            geometries, triangles, instances)) {
        return;
    }

    for (size_t ray_index = 0; ray_index < rays.size(); ++ray_index) {
        const auto& input_ray = rays[ray_index];
        auto& result = hits[ray_index];
        if (!finite_vec3(input_ray.origin)
            || !finite_vec3(input_ray.direction)) {
            continue;
        }
        const float direction_length = glm::length(input_ray.direction);
        if (!std::isfinite(direction_length)
            || direction_length <= 1.0e-8f) {
            continue;
        }

        const ViewerRay world_ray{
            .origin = input_ray.origin,
            .direction = input_ray.direction / direction_length,
        };
        result.status = AreaSurfaceHitStatus::miss;
        float nearest_distance = std::numeric_limits<float>::infinity();
        for (size_t instance_index = 0u; instance_index < instances.size(); ++instance_index) {
            const auto& instance = instances[instance_index];
            if (instance.geometry_index
                    == kInvalidAreaRenderRecordIndex
                || !ray_bounds_intersection(world_ray, instance.bounds)) {
                continue;
            }

            const auto& geometry
                = geometries[instance.geometry_index];
            const auto fade = tile_cutaway_at(model_fade_amounts, instance_index);
            uint32_t active_triangle_count = geometry.triangle_count;
            if (fade.direct > kClickThroughFadeThreshold) {
                active_triangle_count -= geometry.fadeable_triangle_count;
            } else if (fade.neighbor > kClickThroughFadeThreshold) {
                active_triangle_count -= geometry.neighbor_triangle_count;
            }
            if (active_triangle_count == 0u) {
                continue;
            }
            const ViewerRay local_ray{
                .origin = glm::vec3(instance.inverse_root
                    * glm::vec4(world_ray.origin, 1.0f)),
                .direction = glm::vec3(instance.inverse_root
                    * glm::vec4(world_ray.direction, 0.0f)),
            };
            const uint32_t triangle_end
                = geometry.first_triangle + active_triangle_count;
            for (uint32_t triangle_index = geometry.first_triangle;
                triangle_index < triangle_end; ++triangle_index) {
                const auto distance = ray_triangle_intersection(
                    local_ray, triangles[triangle_index]);
                if (!distance || *distance >= nearest_distance) {
                    continue;
                }
                glm::vec3 local_normal{0.0f};
                if (!upward_surface_normal(
                        triangles[triangle_index], local_normal)) {
                    continue;
                }
                const glm::vec3 world_normal = glm::normalize(
                    glm::mat3(instance.root) * local_normal);
                if (!finite_vec3(world_normal)) {
                    continue;
                }

                nearest_distance = *distance;
                result = {
                    .position = world_ray.origin
                        + world_ray.direction * nearest_distance,
                    .normal = world_normal,
                    .distance = nearest_distance,
                    .range_index = instance.geometry_index,
                    .status = AreaSurfaceHitStatus::hit,
                };
            }
        }
    }
}

AreaSurfaceHit AreaRenderScene::trace_surface(
    const ViewerRay& ray,
    std::span<const TileCutaway> model_fade_amounts) const noexcept
{
    AreaSurfaceHit result;
    trace_area_surface_instances(
        std::span<const ViewerRay>{&ray, 1u},
        surface_geometry_ranges_, surface_geometry_triangles_,
        surface_instances_,
        std::span<AreaSurfaceHit>{&result, 1u},
        model_fade_amounts);
    return result;
}

void select_area_objects(
    std::span<const ViewerRay> rays,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    std::span<AreaObjectSelection> selections,
    AreaObjectSelectionOptions options)
{
    std::fill(selections.begin(), selections.end(), AreaObjectSelection{});
    if (rays.size() != selections.size() || !valid_area_object_selection_records(records)) {
        return;
    }

    for (size_t i = 0; i < rays.size(); ++i) {
        selections[i] = select_area_object_geometry(
            rays[i], records, scene, options);
    }
}

AreaObjectSelection select_area_object(
    const ViewerRay& ray,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    AreaObjectSelectionOptions options)
{
    AreaObjectSelection result;
    select_area_objects(
        std::span<const ViewerRay>{&ray, 1u},
        records,
        scene,
        std::span<AreaObjectSelection>{&result, 1u},
        options);
    return result;
}

std::optional<glm::vec2> nearest_item_sample(
    const PreviewScene& scene, uint32_t model, ModelInstanceHandle instance,
    const glm::mat4& view_projection, glm::vec2 origin, glm::vec2 extent,
    glm::vec2 pointer, float& distance_squared)
{
    std::optional<glm::vec2> sample;
    const auto visit = [&](const AreaSurfaceTriangle& triangle) {
        std::array<glm::vec2, 3> points;
        size_t index = 0;
        for (const auto vertex : {triangle.v0, triangle.v1, triangle.v2}) {
            const auto clip = view_projection * glm::vec4{vertex, 1.0f};
            if (!(clip.w > 1.0e-8f && clip.z >= 0.0f && clip.z <= clip.w)) { return; }
            points[index++] = origin + (glm::vec2{clip} / clip.w + 1.0f) * 0.5f * extent;
        }
        // The direct ray has already missed, so the closest point is on an
        // edge. Bias toward the interior to avoid a second ray on a seam.
        for (size_t i = 0; i < 3; ++i) {
            const auto a = points[i];
            const auto edge = points[(i + 1) % 3] - a;
            const auto length_sq = glm::dot(edge, edge);
            if (!(length_sq > 0)) { continue; }
            const auto t = std::clamp(glm::dot(pointer - a, edge) / length_sq, 0.0f, 1.0f);
            const auto closest = a + t * edge;
            const auto delta = closest - pointer;
            const auto d2 = glm::dot(delta, delta);
            if (!(d2 <= distance_squared)) { continue; }
            const auto center = (points[0] + points[1] + points[2]) / 3.0f;
            const auto pixel = glm::mix(closest, center, 0.1f);
            if (glm::any(glm::lessThan(pixel, origin)) || glm::any(glm::greaterThanEqual(pixel, origin + extent))) { continue; }
            distance_squared = d2;
            sample = pixel;
        }
    };
    visit_render_model_triangles(visit, model, instance, scene);
    return sample;
}

std::optional<nw::render::Bounds> area_tile_selection_bounds(
    const AreaObjectSelection& selection,
    const AreaRenderScene& records) noexcept
{
    if (selection.status != AreaObjectSelectionStatus::hit
        || selection.source != AreaObjectSelectionSource::area_record
        || selection.kind != nw::ObjectType::tile
        || selection.object.type != nw::ObjectType::invalid
        || selection.tile_x < 0
        || selection.tile_y < 0
        || !valid_area_object_selection_records(records)) {
        return std::nullopt;
    }

    const size_t record_index = selection.record_index;
    if (record_index >= records.bounds().size()
        || records.kinds()[record_index] != nw::ObjectType::tile
        || records.tile_xs()[record_index] != selection.tile_x
        || records.tile_ys()[record_index] != selection.tile_y
        || (records.flags()[record_index]
               & AreaRenderScene::RecordFlag::render_enabled)
            == 0u
        || (records.flags()[record_index]
               & AreaRenderScene::RecordFlag::tile_preview)
            != 0u) {
        return std::nullopt;
    }

    const float elevation = records.root_transforms()[record_index][3].z;
    const auto& rendered_bounds = records.bounds()[record_index];
    if (!std::isfinite(elevation)
        || !finite_ordered_bounds(rendered_bounds)) {
        return std::nullopt;
    }

    const float tile_min_x = static_cast<float>(selection.tile_x) * kAreaRenderTileSize;
    const float tile_min_y = static_cast<float>(selection.tile_y) * kAreaRenderTileSize;
    return nw::render::Bounds{
        .min = {tile_min_x, tile_min_y,
            std::min(elevation, rendered_bounds.min.z)},
        .max = {
            tile_min_x + kAreaRenderTileSize,
            tile_min_y + kAreaRenderTileSize,
            std::max(elevation + kAreaTileSelectionOutlineHeight,
                rendered_bounds.max.z),
        },
    };
}

AreaObjectBounds collect_area_object_bounds(
    nw::ObjectHandle object,
    std::span<const nw::render::Bounds> bounds,
    std::span<const uint8_t> flags,
    std::span<const nw::ObjectType> kinds,
    std::span<const nw::ObjectHandle> objects) noexcept
{
    AreaObjectBounds result;
    if (object.type == nw::ObjectType::invalid
        || bounds.size() != flags.size()
        || bounds.size() != kinds.size()
        || bounds.size() != objects.size()
        || bounds.size() > std::numeric_limits<uint32_t>::max()) {
        return result;
    }

    for (uint32_t record_index = 0; record_index < bounds.size(); ++record_index) {
        const auto& current = bounds[record_index];
        if (objects[record_index] != object
            || (flags[record_index] & AreaRenderScene::RecordFlag::render_enabled) == 0u
            || !object_matches_record_kind(kinds[record_index], objects[record_index])
            || !finite_ordered_bounds(current)) {
            continue;
        }

        if (result.record_count == 0) {
            result.bounds = current;
        } else {
            result.bounds.min = glm::min(result.bounds.min, current.min);
            result.bounds.max = glm::max(result.bounds.max, current.max);
        }
        ++result.record_count;
    }

    result.status = result.record_count == 0
        ? AreaObjectBoundsStatus::not_found
        : AreaObjectBoundsStatus::found;
    return result;
}

void select_area_object_candidates(
    std::span<const ViewerRay> rays,
    std::span<const nw::ObjectHandle> candidates,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    std::span<AreaObjectCandidateSelection> selections,
    std::span<const TileCutaway> model_fade_amounts,
    AreaCandidateMode mode)
{
    std::fill(selections.begin(), selections.end(), AreaObjectCandidateSelection{});
    if (rays.size() != selections.size()
        || candidates.size() > std::numeric_limits<uint32_t>::max()
        || !valid_area_object_selection_records(records)) {
        return;
    }
    for (size_t candidate = 0; candidate < candidates.size(); ++candidate) {
        if (candidates[candidate].type == nw::ObjectType::invalid
            || !scene.valid_object_identity(candidates[candidate])) {
            return;
        }
        for (size_t previous = 0; previous < candidate; ++previous) {
            if (candidates[previous] == candidates[candidate]) return;
        }
    }
    if (candidates.empty()) {
        for (auto& selection : selections) {
            selection.status = AreaObjectSelectionStatus::miss;
        }
        return;
    }

    const auto bounds = records.bounds();
    const auto flags = records.flags();
    const auto kinds = records.kinds();
    const auto objects = records.object_handles();
    for (size_t ray_index = 0; ray_index < rays.size(); ++ray_index) {
        const auto hit = select_area_object_geometry(
            rays[ray_index], records, scene,
            {
                .target = AreaObjectSelectionTarget::object,
                .triggers_enabled = false,
                .encounters_enabled = false,
                .model_fade_amounts = model_fade_amounts,
            },
            candidates, mode);
        auto& selection = selections[ray_index];
        selection.status = hit.status;
        if (hit.status != AreaObjectSelectionStatus::hit) continue;

        const auto candidate = std::find(
            candidates.begin(), candidates.end(), hit.object);
        if (candidate == candidates.end()) {
            selection = {};
            continue;
        }
        const auto joined = collect_area_object_bounds(
            hit.object, bounds, flags, kinds, objects);
        if (joined.status != AreaObjectBoundsStatus::found) {
            selection = {};
            continue;
        }
        selection = {
            .bounds = joined.bounds,
            .object = hit.object,
            .position = hit.position,
            .distance = hit.distance,
            .candidate_index = static_cast<uint32_t>(
                std::distance(candidates.begin(), candidate)),
            .status = AreaObjectSelectionStatus::hit,
        };
    }
}

AreaObjectCandidateSelection select_area_object_candidate(
    const ViewerRay& ray,
    std::span<const nw::ObjectHandle> candidates,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    std::span<const TileCutaway> model_fade_amounts,
    AreaCandidateMode mode)
{
    AreaObjectCandidateSelection result;
    select_area_object_candidates(
        std::span<const ViewerRay>{&ray, 1u}, candidates, records, scene,
        std::span<AreaObjectCandidateSelection>{&result, 1u},
        model_fade_amounts, mode);
    return result;
}

bool should_use_sorted_area_static_surface_lists(
    uint32_t visible_prepared_surface_count,
    uint32_t total_prepared_surface_count) noexcept
{
    if (visible_prepared_surface_count < kSortedVisibleStaticSurfaceThreshold || total_prepared_surface_count == 0u) {
        return false;
    }
    if (visible_prepared_surface_count >= total_prepared_surface_count) {
        return true;
    }
    return static_cast<uint64_t>(visible_prepared_surface_count) * 100u
        >= static_cast<uint64_t>(total_prepared_surface_count)
        * kSortedVisibleStaticSurfaceMinimumSceneCoveragePercent;
}

void AreaRenderScene::clear()
{
    model_indices_.clear();
    render_model_record_indices_.clear();
    model_instance_handles_.clear();
    bounds_.clear();
    root_transforms_.clear();
    pass_masks_.clear();
    flags_.clear();
    preview_suppressed_record_indices_.clear();
    chunk_ids_.clear();
    kinds_.clear();
    object_handles_.clear();
    tile_xs_.clear();
    tile_ys_.clear();
    chunk_bounds_.clear();
    chunk_has_bounds_.clear();
    chunk_offsets_.clear();
    chunk_record_indices_.clear();
    surface_geometry_models_.clear();
    surface_geometry_use_counts_.clear();
    surface_geometry_ranges_.clear();
    surface_geometry_triangles_.clear();
    surface_instances_.clear();
    prepared_model_draws_.clear();
    prepared_model_draw_ranges_.clear();
    prepared_model_surface_draws_.clear();
    prepared_shadow_ranges_.clear();
    prepared_shadow_range_stats_ = {};
    prepared_surface_material_bindings_ = {};
    prepared_surface_offsets_.clear();
    prepared_surface_indices_.clear();
    prepared_surface_pass_offsets_.fill(0u);
    submerged_surface_indices_.clear();
    remaining_transparent_surface_indices_.clear();
    light_index_offsets_.clear();
    light_indices_.clear();
    dynamic_light_indices_.clear();
    chunk_light_index_offsets_.clear();
    chunk_light_indices_.clear();
    scene_bounds_ = {};
    stats_ = {};
    last_tile_record_refresh_stats_ = {};
    has_scene_bounds_ = false;
    surface_cache_complete_ = false;
    shadow_batch_cache_.model_group_indices.clear();
    shadow_batch_cache_.group_model_counts.clear();
    shadow_batch_cache_.valid = false;
    surface_batch_cache_.batches = {};
    surface_batch_cache_.valid = false;
}

void AreaRenderScene::rebuild(const PreviewScene& scene)
{
    ++static_cache_generation_;
    rebuild_records(scene, true, true);
}

void AreaRenderScene::rebuild_records(
    const PreviewScene& scene,
    bool build_surface_cache,
    bool build_light_cache)
{
    clear();
    stats_.chunk_width = scene.area_width > 0 ? static_cast<uint32_t>(scene.area_width) : 0u;
    stats_.chunk_height = scene.area_height > 0 ? static_cast<uint32_t>(scene.area_height) : 0u;
    stats_.chunk_count = stats_.chunk_width * stats_.chunk_height;
    stats_.local_light_count = saturating_count(scene.render_local_lights.size());

    const size_t record_capacity = scene.static_models.size();
    model_indices_.reserve(record_capacity);
    render_model_record_indices_.assign(scene.static_models.size(), kInvalidAreaRenderRecordIndex);
    model_instance_handles_.reserve(record_capacity);
    bounds_.reserve(record_capacity);
    root_transforms_.reserve(record_capacity);
    pass_masks_.reserve(record_capacity);
    flags_.reserve(record_capacity);
    chunk_ids_.reserve(record_capacity);
    kinds_.reserve(record_capacity);
    object_handles_.reserve(record_capacity);
    tile_xs_.reserve(record_capacity);
    tile_ys_.reserve(record_capacity);
    prepared_model_draws_.instance_offsets.reserve(record_capacity + 1u);
    prepared_model_draws_.instance_offsets.push_back(0);
    std::vector<uint32_t> chunk_counts(stats_.chunk_count, 0u);
    chunk_bounds_.resize(stats_.chunk_count);
    chunk_has_bounds_.resize(stats_.chunk_count, 0u);
    uint32_t chunked_record_count = 0;
    bool surface_cache_valid = true;
    std::vector<AreaSurfaceInstanceUpdate> surface_updates;
    if (build_surface_cache) {
        surface_instances_.resize(scene.static_models.size());
        surface_updates.reserve(scene.static_models.size());
    }

    for (size_t i = 0; i < scene.static_models.size(); ++i) {
        const auto& model_ptr = scene.static_models[i];
        if (!model_ptr) {
            continue;
        }

        const auto& model = *model_ptr;
        const nw::render::ModelInstanceHandle instance_handle = i < scene.static_model_instance_handles.size()
            ? scene.static_model_instance_handles[i]
            : nw::render::ModelInstanceHandle{};
        const auto* instance = scene.model_instances.get(instance_handle);
        const bool valid_instance = instance
            && instance->render_model_index == static_cast<uint32_t>(i);
        const AreaRenderSourceInfo& info = source_info_for_render_model(scene, i);
        const nw::render::Bounds current_bounds = valid_instance ? instance->current_bounds : model.bounds;
        expand_bounds(scene_bounds_, current_bounds, has_scene_bounds_);

        const uint8_t pass_mask = render_model_pass_mask(model, instance, scene.material_overrides);
        const bool model_static = info.static_candidate
            && valid_instance
            && !instance->scene_animation_enabled;
        uint8_t flags = 0;
        if (valid_instance && instance->visible) {
            flags |= RecordFlag::render_enabled;
        } else {
            ++stats_.disabled_record_count;
        }
        if (model_static) {
            flags |= RecordFlag::static_candidate;
            ++stats_.static_record_count;
        } else {
            ++stats_.dynamic_record_count;
        }
        if (info.tile_preview) {
            flags |= RecordFlag::tile_preview;
        }
        const bool record_casts_shadow = valid_instance ? instance->shadow.casts_shadow : render_model_casts_shadow(model);
        if (record_casts_shadow) {
            flags |= RecordFlag::shadow_caster;
            ++stats_.shadow_caster_record_count;
        }
        if (has_opaque_cutout_pass(pass_mask)) {
            ++stats_.opaque_cutout_record_count;
        }
        if (has_water_pass(pass_mask)) {
            ++stats_.water_record_count;
        }
        if (has_transparent_pass(pass_mask)) {
            ++stats_.transparent_record_count;
        }

        count_kind(stats_, info.kind);
        const uint32_t chunk_id = area_chunk_id(scene, info, current_bounds);
        if (chunk_id != kInvalidChunkId && chunk_id < chunk_counts.size()) {
            ++chunk_counts[chunk_id];
            ++chunked_record_count;
            bool chunk_initialized = chunk_has_bounds_[chunk_id] != 0u;
            expand_bounds(chunk_bounds_[chunk_id], current_bounds, chunk_initialized);
            chunk_has_bounds_[chunk_id] = chunk_initialized ? 1u : 0u;
        }

        const uint32_t record_index = saturating_count(model_indices_.size());
        model_indices_.push_back(saturating_count(i));
        if (i < render_model_record_indices_.size()) {
            render_model_record_indices_[i] = record_index;
        }
        model_instance_handles_.push_back(instance_handle);
        bounds_.push_back(current_bounds);
        root_transforms_.push_back(valid_instance ? instance->root_transform : glm::mat4{1.0f});
        pass_masks_.push_back(pass_mask);
        flags_.push_back(flags);
        chunk_ids_.push_back(chunk_id);
        kinds_.push_back(info.kind);
        object_handles_.push_back(info.object);
        if ((flags & RecordFlag::render_enabled) != 0u
            && object_matches_record_kind(info.kind, info.object)
            && scene.valid_object_identity(info.object)) {
            ++stats_.selectable_object_record_count;
        }
        tile_xs_.push_back(info.tile_x);
        tile_ys_.push_back(info.tile_y);

        if (build_surface_cache
            && surface_cache_valid
            && info.kind == nw::ObjectType::tile
            && (flags & RecordFlag::render_enabled) != 0u) {
            uint32_t geometry_index = find_area_surface_geometry(
                surface_geometry_models_, model_ptr);
            if (geometry_index == kInvalidAreaRenderRecordIndex) {
                surface_cache_valid = append_area_surface_geometry(
                    model_ptr, instance,
                    surface_geometry_models_,
                    surface_geometry_use_counts_,
                    surface_geometry_ranges_,
                    surface_geometry_triangles_,
                    geometry_index);
            }
            if (surface_cache_valid) {
                surface_updates.push_back({
                    .bounds = current_bounds,
                    .root = instance->root_transform,
                    .model_index = saturating_count(i),
                    .geometry_index = geometry_index,
                });
            }
        }

        ++prepared_model_draws_.stats.handle_count;
        if (!valid_instance) {
            ++prepared_model_draws_.stats.stale_handle_count;
        } else if (!instance->visible) {
            ++prepared_model_draws_.stats.hidden_instance_count;
        } else {
            ++prepared_model_draws_.stats.visible_instance_count;
            if (model_static) {
                const size_t draw_begin = prepared_model_draws_.draws.size();
                append_prepared_render_model_draws(
                    prepared_model_draws_,
                    instance_handle,
                    *instance,
                    model,
                    scene.material_overrides);
                stats_.max_prepared_draws_per_record = std::max(
                    stats_.max_prepared_draws_per_record,
                    saturating_count(prepared_model_draws_.draws.size() - draw_begin));
            }
        }
        prepared_model_draws_.instance_offsets.push_back(saturating_count(prepared_model_draws_.draws.size()));
    }

    stats_.record_count = saturating_count(model_indices_.size());
    stats_.object_handle_bytes = saturating_count(object_handles_.size() * sizeof(nw::ObjectHandle));
    stats_.prepared_draw_count = saturating_count(prepared_model_draws_.draws.size());
    if (surface_cache_valid && build_surface_cache) {
        surface_cache_valid = update_area_surface_instances(
            surface_updates,
            saturating_count(surface_geometry_ranges_.size()),
            surface_instances_);
    }
    if (surface_cache_valid) {
        for (const auto& update : surface_updates) {
            ++surface_geometry_use_counts_[update.geometry_index];
        }
    } else {
        surface_geometry_models_.clear();
        surface_geometry_use_counts_.clear();
        surface_geometry_ranges_.clear();
        surface_geometry_triangles_.clear();
        surface_instances_.clear();
    }
    surface_cache_complete_ = build_surface_cache && surface_cache_valid;
    refresh_surface_stats();
    chunk_offsets_.resize(static_cast<size_t>(stats_.chunk_count) + 1u, 0u);
    for (uint32_t chunk_id = 0; chunk_id < stats_.chunk_count; ++chunk_id) {
        const uint32_t count = chunk_counts[chunk_id];
        if (count > 0) {
            ++stats_.nonempty_chunk_count;
            stats_.max_records_per_chunk = std::max(stats_.max_records_per_chunk, count);
        }
        chunk_offsets_[static_cast<size_t>(chunk_id) + 1u] = chunk_offsets_[chunk_id] + count;
    }

    chunk_record_indices_.resize(chunked_record_count);
    std::vector<uint32_t> write_offsets = chunk_offsets_;
    for (uint32_t record_index = 0; record_index < chunk_ids_.size(); ++record_index) {
        const uint32_t chunk_id = chunk_ids_[record_index];
        if (chunk_id == kInvalidChunkId || chunk_id >= stats_.chunk_count) {
            continue;
        }
        const uint32_t write_index = write_offsets[chunk_id]++;
        chunk_record_indices_[write_index] = record_index;
    }

    if (build_light_cache) {
        refresh_light_indices(scene);
    }
    nw::render::collect_prepared_model_draw_ranges(prepared_model_draw_ranges_, prepared_model_draws_);
    nw::render::collect_prepared_model_surface_draws(
        prepared_model_surface_draws_,
        prepared_model_draws_,
        prepared_model_draw_ranges_);
    prepared_surface_offsets_.assign(model_indices_.size() + 1u, 0u);
    size_t surface_cursor = 0;
    for (uint32_t record_index = 0; record_index < model_indices_.size(); ++record_index) {
        prepared_surface_offsets_[record_index] = saturating_count(surface_cursor);
        while (surface_cursor < prepared_model_surface_draws_.draws.size()
            && prepared_model_surface_draws_.draws[surface_cursor].handle_index == record_index) {
            ++surface_cursor;
        }
    }
    if (!prepared_surface_offsets_.empty()) {
        prepared_surface_offsets_.back() = saturating_count(surface_cursor);
    }
    const std::span<const nw::render::PreparedModelSurfaceDraw> prepared_surfaces{
        prepared_model_surface_draws_.draws.data(),
        prepared_model_surface_draws_.draws.size()};
    if (!rebuild_area_prepared_surface_indices(
            prepared_surface_indices_,
            prepared_surface_pass_offsets_, prepared_surfaces,
            prepared_surface_offsets_, model_indices_)) {
        rebuild_prepared_surface_indices(
            prepared_surface_indices_,
            prepared_surface_pass_offsets_, prepared_surfaces);
    }
    refresh_prepared_surface_protocol_stats();
    split_submerged_surfaces(scene);
}

bool AreaRenderScene::rebuild_tile_records(
    const PreviewScene& scene,
    std::span<const uint32_t> model_indices)
{
    return rebuild_tile_records_impl(
        scene, model_indices, model_indices, {}, false);
}

bool AreaRenderScene::rebuild_tile_records_with_stable_light_rows(
    const PreviewScene& scene,
    std::span<const uint32_t> model_indices,
    std::span<const uint32_t> replaced_model_indices,
    std::span<const uint32_t> changed_light_indices)
{
    return rebuild_tile_records_impl(
        scene, model_indices, replaced_model_indices,
        changed_light_indices, true);
}

bool AreaRenderScene::rebuild_tile_records_impl(
    const PreviewScene& scene,
    std::span<const uint32_t> model_indices,
    std::span<const uint32_t> replaced_model_indices,
    std::span<const uint32_t> changed_light_indices,
    bool stable_light_rows)
{
    if (model_indices.empty() || !surface_cache_complete_
        || surface_geometry_models_.size()
            != surface_geometry_use_counts_.size()
        || surface_geometry_models_.size()
            != surface_geometry_ranges_.size()
        || !valid_area_surface_geometry_protocol(
            surface_geometry_ranges_, surface_geometry_triangles_)
        || surface_instances_.size() != scene.static_models.size()
        || scene.static_model_instance_handles.size()
            != scene.static_models.size()
        || scene.static_area_model_info.size()
            != scene.static_models.size()) {
        return false;
    }
    for (size_t index = 0; index < model_indices.size(); ++index) {
        const uint32_t model_index = model_indices[index];
        if ((index > 0 && model_indices[index - 1] >= model_index)
            || model_index >= scene.static_models.size()
            || !scene.static_models[model_index]
            || model_index >= render_model_record_indices_.size()) {
            return false;
        }
        const uint32_t record_index
            = render_model_record_indices_[model_index];
        const auto* instance = scene.static_model_instance(model_index);
        const auto& info = scene.static_area_model_info[model_index];
        if (record_index >= model_indices_.size()
            || record_index >= root_transforms_.size()
            || model_indices_[record_index] != model_index
            || !instance || !instance->visible
            || instance->render_model_index != model_index
            || instance->scene_animation_enabled
            || info.kind != nw::ObjectType::tile
            || !info.static_candidate
            || info.tile_x < 0 || info.tile_y < 0
            || !has_flag(flags_[record_index], RecordFlag::static_candidate)
            || chunk_ids_[record_index] == kInvalidChunkId
            || !finite_ordered_bounds(instance->current_bounds)
            || !rigid_yaw_transform(instance->root_transform)
            || surface_instances_[model_index].geometry_index
                >= surface_geometry_models_.size()
            || surface_geometry_use_counts_[surface_instances_[model_index].geometry_index] == 0u) {
            return false;
        }
    }
    size_t changed_index = 0;
    for (size_t index = 0;
        index < replaced_model_indices.size(); ++index) {
        const uint32_t model_index = replaced_model_indices[index];
        while (changed_index < model_indices.size()
            && model_indices[changed_index] < model_index) {
            ++changed_index;
        }
        if ((index > 0
                && replaced_model_indices[index - 1] >= model_index)
            || changed_index == model_indices.size()
            || model_indices[changed_index] != model_index) {
            return false;
        }
    }
    if (stable_light_rows) {
        if (scene.render_local_lights.size() != stats_.local_light_count
            || light_index_offsets_.size()
                != model_indices_.size() + 1u
            || light_index_offsets_.back() != light_indices_.size()) {
            return false;
        }
        for (size_t index = 0;
            index < changed_light_indices.size(); ++index) {
            if ((index > 0
                    && changed_light_indices[index - 1]
                        >= changed_light_indices[index])
                || changed_light_indices[index]
                    >= scene.render_local_lights.size()) {
                return false;
            }
        }
    }

    // Model assets have no stable asset index in PreviewScene. Pointer
    // identity is paid only while resolving the small unique-geometry table;
    // placed tiles and the trace path remain dense index-addressed rows.
    std::vector<std::shared_ptr<nw::render::RenderModel>> pending_models;
    std::vector<uint32_t> pending_use_counts;
    std::vector<AreaSurfaceRange> pending_geometries;
    std::vector<AreaSurfaceTriangle> pending_triangles;
    std::vector<AreaSurfaceInstanceUpdate> surface_updates;
    pending_models.reserve(replaced_model_indices.size());
    pending_use_counts.reserve(replaced_model_indices.size());
    pending_geometries.reserve(replaced_model_indices.size());
    surface_updates.reserve(model_indices.size());
    for (const uint32_t model_index : model_indices) {
        const auto& model = scene.static_models[model_index];
        const auto* instance = scene.static_model_instance(model_index);
        uint32_t geometry_index = find_area_surface_geometry(
            surface_geometry_models_, model);
        if (geometry_index == kInvalidAreaRenderRecordIndex) {
            uint32_t pending_index = find_area_surface_geometry(
                pending_models, model);
            if (pending_index == kInvalidAreaRenderRecordIndex
                && !append_area_surface_geometry(
                    model, instance,
                    pending_models, pending_use_counts,
                    pending_geometries, pending_triangles,
                    pending_index)) {
                return false;
            }
            if (surface_geometry_models_.size()
                > std::numeric_limits<uint32_t>::max()
                    - pending_index) {
                return false;
            }
            geometry_index = static_cast<uint32_t>(
                                 surface_geometry_models_.size())
                + pending_index;
        }
        surface_updates.push_back({
            .bounds = instance->current_bounds,
            .root = instance->root_transform,
            .model_index = model_index,
            .geometry_index = geometry_index,
        });
    }

    const uint32_t resulting_geometry_count = saturating_count(
        surface_geometry_models_.size() + pending_models.size());
    const uint32_t triangle_base
        = saturating_count(surface_geometry_triangles_.size());
    if (resulting_geometry_count == kInvalidAreaRenderRecordIndex
        || triangle_base == kInvalidAreaRenderRecordIndex
        || pending_triangles.size()
            > std::numeric_limits<uint32_t>::max() - triangle_base) {
        return false;
    }
    for (auto& geometry : pending_geometries) {
        geometry.first_triangle += triangle_base;
    }

    std::vector<uint32_t> old_light_offsets;
    std::vector<uint32_t> old_light_indices;
    bool rebuilt_all_record_rows = false;
    if (!refresh_stable_tile_record_rows(scene, model_indices,
            !replaced_model_indices.empty())) {
        auto surface_models = std::move(surface_geometry_models_);
        auto surface_use_counts
            = std::move(surface_geometry_use_counts_);
        auto surface_ranges = std::move(surface_geometry_ranges_);
        auto surface_triangles
            = std::move(surface_geometry_triangles_);
        auto surface_instances = std::move(surface_instances_);
        rebuild_records(scene, false, true);
        surface_geometry_models_ = std::move(surface_models);
        surface_geometry_use_counts_
            = std::move(surface_use_counts);
        surface_geometry_ranges_ = std::move(surface_ranges);
        surface_geometry_triangles_
            = std::move(surface_triangles);
        surface_instances_ = std::move(surface_instances);
        surface_cache_complete_ = true;
        ++static_cache_generation_;
        rebuilt_all_record_rows = true;
    } else {
        split_submerged_surfaces(scene);
    }
    if (stable_light_rows && !rebuilt_all_record_rows) {
        old_light_offsets = std::move(light_index_offsets_);
        old_light_indices = std::move(light_indices_);
    } else if (!rebuilt_all_record_rows) {
        refresh_light_indices(scene);
    }

    std::vector<uint32_t> previous_use_counts
        = surface_geometry_use_counts_;
    previous_use_counts.resize(resulting_geometry_count, 0u);
    surface_geometry_models_.insert(
        surface_geometry_models_.end(),
        std::make_move_iterator(pending_models.begin()),
        std::make_move_iterator(pending_models.end()));
    surface_geometry_use_counts_.insert(
        surface_geometry_use_counts_.end(),
        pending_use_counts.begin(), pending_use_counts.end());
    surface_geometry_ranges_.insert(
        surface_geometry_ranges_.end(),
        pending_geometries.begin(), pending_geometries.end());
    surface_geometry_triangles_.insert(
        surface_geometry_triangles_.end(),
        pending_triangles.begin(), pending_triangles.end());

    for (const auto& update : surface_updates) {
        --surface_geometry_use_counts_[surface_instances_[update.model_index].geometry_index];
    }
    if (!update_area_surface_instances(
            surface_updates, resulting_geometry_count,
            surface_instances_)) {
        return false;
    }
    for (const auto& update : surface_updates) {
        ++surface_geometry_use_counts_[update.geometry_index];
    }

    // Keep the geometry displaced by this batch for the immediate undo/redo
    // path. A zero-use row retained by an older batch is stale and is removed,
    // bounding inactive storage by the unique geometries displaced by one
    // edit batch.
    bool has_stale_inactive_geometry = false;
    for (uint32_t geometry_index = 0;
        geometry_index < surface_geometry_use_counts_.size();
        ++geometry_index) {
        if (surface_geometry_use_counts_[geometry_index] == 0u
            && previous_use_counts[geometry_index] == 0u) {
            has_stale_inactive_geometry = true;
            break;
        }
    }
    if (has_stale_inactive_geometry) {
        std::vector<uint32_t> remap(
            surface_geometry_models_.size(),
            kInvalidAreaRenderRecordIndex);
        std::vector<std::shared_ptr<nw::render::RenderModel>> live_models;
        std::vector<uint32_t> live_use_counts;
        std::vector<AreaSurfaceRange> live_geometries;
        std::vector<AreaSurfaceTriangle> live_triangles;
        live_models.reserve(surface_geometry_models_.size());
        live_use_counts.reserve(surface_geometry_models_.size());
        live_geometries.reserve(surface_geometry_models_.size());
        live_triangles.reserve(surface_geometry_triangles_.size());
        for (uint32_t geometry_index = 0;
            geometry_index < surface_geometry_models_.size();
            ++geometry_index) {
            if (surface_geometry_use_counts_[geometry_index] == 0u
                && previous_use_counts[geometry_index] == 0u) {
                continue;
            }
            remap[geometry_index]
                = static_cast<uint32_t>(live_models.size());
            const auto& source
                = surface_geometry_ranges_[geometry_index];
            AreaSurfaceRange geometry = source;
            geometry.first_triangle
                = static_cast<uint32_t>(live_triangles.size());
            live_models.push_back(
                std::move(surface_geometry_models_[geometry_index]));
            live_use_counts.push_back(
                surface_geometry_use_counts_[geometry_index]);
            live_geometries.push_back(geometry);
            live_triangles.insert(live_triangles.end(),
                surface_geometry_triangles_.begin()
                    + source.first_triangle,
                surface_geometry_triangles_.begin()
                    + source.first_triangle + source.triangle_count);
        }
        for (auto& instance : surface_instances_) {
            if (instance.geometry_index
                != kInvalidAreaRenderRecordIndex) {
                instance.geometry_index = remap[instance.geometry_index];
            }
        }
        surface_geometry_models_ = std::move(live_models);
        surface_geometry_use_counts_ = std::move(live_use_counts);
        surface_geometry_ranges_ = std::move(live_geometries);
        surface_geometry_triangles_ = std::move(live_triangles);
    }

    surface_cache_complete_ = true;
    refresh_surface_stats();
    if (stable_light_rows && !rebuilt_all_record_rows
        && !rebuild_stable_light_indices(scene,
            old_light_offsets, old_light_indices,
            model_indices, changed_light_indices)) {
        return false;
    }
    ++tile_cache_generation_;
    return true;
}

bool AreaRenderScene::refresh_stable_tile_record_rows(
    const PreviewScene& scene,
    std::span<const uint32_t> changed_model_indices,
    bool surface_protocol_changed)
{
    using RefreshClock = std::chrono::steady_clock;
    const auto refresh_begin = RefreshClock::now();
    const auto elapsed = [](RefreshClock::time_point begin,
                             RefreshClock::time_point end) noexcept {
        return std::chrono::duration<float>(end - begin).count();
    };
    last_tile_record_refresh_stats_ = {};
    const size_t record_count = model_indices_.size();
    const size_t surface_count
        = prepared_model_surface_draws_.draws.size();
    if (record_count == 0u
        || model_instance_handles_.size() != record_count
        || bounds_.size() != record_count
        || root_transforms_.size() != record_count
        || pass_masks_.size() != record_count
        || flags_.size() != record_count
        || chunk_ids_.size() != record_count
        || kinds_.size() != record_count
        || object_handles_.size() != record_count
        || tile_xs_.size() != record_count
        || tile_ys_.size() != record_count
        || prepared_model_draws_.instance_offsets.size()
            != record_count + 1u
        || prepared_surface_offsets_.size() != record_count + 1u
        || prepared_model_draws_.instance_offsets.front() != 0u
        || prepared_model_draws_.instance_offsets.back()
            != prepared_model_draws_.draws.size()
        || prepared_surface_offsets_.front() != 0u
        || prepared_surface_offsets_.back() != surface_count
        || prepared_surface_indices_.size() != surface_count) {
        return false;
    }

    struct ReplacementRow {
        uint32_t model_index = kInvalidAreaRenderRecordIndex;
        uint32_t record_index = kInvalidAreaRenderRecordIndex;
        uint32_t draw_begin = 0u;
        uint32_t draw_count = 0u;
        uint32_t replacement_begin = 0u;
        uint32_t replacement_count = 0u;
        uint32_t surface_begin = 0u;
        uint32_t range_index = kInvalidAreaRenderRecordIndex;
    };
    std::vector<ReplacementRow> rows;
    rows.reserve(changed_model_indices.size());
    nw::render::PreparedModelDrawList replacement_draws;
    replacement_draws.draws.reserve(
        changed_model_indices.size() * 16u);
    bool variable_draw_counts = false;

    for (const uint32_t model_index : changed_model_indices) {
        const uint32_t record_index
            = render_model_record_indices_[model_index];
        if (!rows.empty()
            && rows.back().record_index >= record_index) {
            return false;
        }
        const uint32_t draw_begin
            = prepared_model_draws_.instance_offsets[record_index];
        const uint32_t draw_end
            = prepared_model_draws_.instance_offsets[record_index + 1u];
        const uint32_t surface_begin
            = prepared_surface_offsets_[record_index];
        const uint32_t surface_end
            = prepared_surface_offsets_[record_index + 1u];
        if (draw_begin > draw_end
            || draw_end > prepared_model_draws_.draws.size()
            || surface_begin > surface_end
            || surface_end > surface_count
            || draw_end - draw_begin
                != surface_end - surface_begin) {
            return false;
        }

        const auto* instance = scene.static_model_instance(model_index);
        const size_t replacement_begin
            = replacement_draws.draws.size();
        append_prepared_render_model_draws(replacement_draws,
            scene.static_model_instance_handles[model_index],
            *instance, *scene.static_models[model_index],
            scene.material_overrides);
        const size_t replacement_count
            = replacement_draws.draws.size() - replacement_begin;
        if (replacement_begin > std::numeric_limits<uint32_t>::max()
            || replacement_count
                > std::numeric_limits<uint32_t>::max()) {
            return false;
        }
        variable_draw_counts = variable_draw_counts
            || replacement_count != draw_end - draw_begin;

        uint32_t range_index = kInvalidAreaRenderRecordIndex;
        if (surface_begin != surface_end) {
            range_index = prepared_model_surface_draws_
                              .draws[surface_begin]
                              .range_index;
            if (range_index
                >= prepared_model_draw_ranges_.ranges.size()) {
                return false;
            }
            const auto& range
                = prepared_model_draw_ranges_.ranges[range_index];
            if (range.handle_index != record_index
                || range.draw_begin != draw_begin
                || range.draw_count != draw_end - draw_begin) {
                return false;
            }
        }
        rows.push_back({
            .model_index = model_index,
            .record_index = record_index,
            .draw_begin = draw_begin,
            .draw_count = draw_end - draw_begin,
            .replacement_begin
            = static_cast<uint32_t>(replacement_begin),
            .replacement_count
            = static_cast<uint32_t>(replacement_count),
            .surface_begin = surface_begin,
            .range_index = range_index,
        });
    }

    for (const auto& row : rows) {
        const auto* instance
            = scene.static_model_instance(row.model_index);
        const auto& info
            = scene.static_area_model_info[row.model_index];
        if (area_chunk_id(scene, info, instance->current_bounds)
            != chunk_ids_[row.record_index]) {
            return false;
        }
    }

    last_tile_record_refresh_stats_.prepare_seconds
        = elapsed(refresh_begin, RefreshClock::now());
    last_tile_record_refresh_stats_.variable_draw_counts
        = variable_draw_counts;

    if (variable_draw_counts) {
        uint64_t next_draw_count
            = prepared_model_draws_.draws.size();
        for (const auto& row : rows) {
            next_draw_count += row.replacement_count;
            next_draw_count -= row.draw_count;
        }
        if (next_draw_count
            > std::numeric_limits<uint32_t>::max()) {
            return false;
        }

        const auto draw_splice_begin = RefreshClock::now();
        nw::render::PreparedModelDrawList next_draws;
        next_draws.draws.reserve(
            static_cast<size_t>(next_draw_count));
        next_draws.instance_offsets.reserve(record_count + 1u);
        next_draws.instance_offsets.push_back(0u);
        size_t replacement_row = 0u;
        for (uint32_t record_index = 0u;
            record_index < record_count; ++record_index) {
            if (replacement_row < rows.size()
                && rows[replacement_row].record_index
                    == record_index) {
                const auto& row = rows[replacement_row++];
                next_draws.draws.insert(
                    next_draws.draws.end(),
                    replacement_draws.draws.begin()
                        + row.replacement_begin,
                    replacement_draws.draws.begin()
                        + row.replacement_begin
                        + row.replacement_count);
            } else {
                const uint32_t begin
                    = prepared_model_draws_
                          .instance_offsets[record_index];
                const uint32_t end
                    = prepared_model_draws_
                          .instance_offsets[record_index + 1u];
                next_draws.draws.insert(next_draws.draws.end(),
                    prepared_model_draws_.draws.begin() + begin,
                    prepared_model_draws_.draws.begin() + end);
            }
            next_draws.instance_offsets.push_back(
                saturating_count(next_draws.draws.size()));
        }
        if (replacement_row != rows.size()
            || next_draws.draws.size() != next_draw_count) {
            return false;
        }
        last_tile_record_refresh_stats_.draw_splice_seconds
            = elapsed(draw_splice_begin, RefreshClock::now());

        const auto surface_protocol_begin = RefreshClock::now();
        nw::render::PreparedModelDrawRangeList next_ranges;
        nw::render::PreparedModelSurfaceDrawList next_surfaces;
        nw::render::collect_prepared_model_draw_ranges(
            next_ranges, next_draws);
        nw::render::collect_prepared_model_surface_draws(
            next_surfaces, next_draws, next_ranges);
        if (!next_ranges.stats.valid()
            || !next_surfaces.stats.valid()
            || next_ranges.stats.draw_count
                != next_draws.draws.size()
            || next_surfaces.draws.size()
                != next_draws.draws.size()) {
            return false;
        }

        std::vector<uint32_t> next_surface_offsets(
            record_count + 1u, 0u);
        size_t next_surface_cursor = 0u;
        for (uint32_t record_index = 0u;
            record_index < record_count; ++record_index) {
            next_surface_offsets[record_index]
                = saturating_count(next_surface_cursor);
            while (next_surface_cursor
                    < next_surfaces.draws.size()
                && next_surfaces
                        .draws[next_surface_cursor]
                        .handle_index
                    == record_index) {
                ++next_surface_cursor;
            }
        }
        next_surface_offsets.back()
            = saturating_count(next_surface_cursor);
        if (next_surface_cursor
            != next_surfaces.draws.size()) {
            return false;
        }

        std::vector<uint32_t> next_surface_indices;
        std::array<uint32_t, 5> next_pass_offsets{};
        if (!rebuild_area_prepared_surface_indices(
                next_surface_indices, next_pass_offsets,
                next_surfaces.draws, next_surface_offsets,
                model_indices_)) {
            return false;
        }

        prepared_model_draws_ = std::move(next_draws);
        prepared_model_draw_ranges_ = std::move(next_ranges);
        prepared_model_surface_draws_
            = std::move(next_surfaces);
        prepared_surface_offsets_
            = std::move(next_surface_offsets);
        prepared_surface_indices_
            = std::move(next_surface_indices);
        prepared_surface_pass_offsets_ = next_pass_offsets;
        last_tile_record_refresh_stats_.surface_protocol_seconds
            = elapsed(surface_protocol_begin,
                RefreshClock::now());

        for (const auto& row : rows) {
            const auto* instance
                = scene.static_model_instance(row.model_index);
            const auto& info
                = scene.static_area_model_info[row.model_index];
            model_instance_handles_[row.record_index]
                = scene.static_model_instance_handles[row.model_index];
            bounds_[row.record_index] = instance->current_bounds;
            root_transforms_[row.record_index]
                = instance->root_transform;
            pass_masks_[row.record_index]
                = render_model_pass_mask(
                    *scene.static_models[row.model_index], instance, scene.material_overrides);
            flags_[row.record_index]
                = static_cast<uint8_t>(RecordFlag::render_enabled)
                | static_cast<uint8_t>(RecordFlag::static_candidate);
            if (instance->shadow.casts_shadow) {
                flags_[row.record_index]
                    |= static_cast<uint8_t>(
                        RecordFlag::shadow_caster);
            }
            kinds_[row.record_index] = info.kind;
            object_handles_[row.record_index] = info.object;
            tile_xs_[row.record_index] = info.tile_x;
            tile_ys_[row.record_index] = info.tile_y;
        }

        const auto summary_begin = RefreshClock::now();
        rebuild_record_summaries(scene);
        last_tile_record_refresh_stats_.summary_seconds
            = elapsed(summary_begin, RefreshClock::now());
        return true;
    }

    const auto surface_protocol_begin = RefreshClock::now();
    std::vector<uint8_t> surface_marks(surface_count, 0u);
    bool surface_sort_changed = false;
    for (const auto& row : rows) {
        for (uint32_t surface_index = row.surface_begin;
            surface_index
            < row.surface_begin + row.draw_count;
            ++surface_index) {
            surface_marks[surface_index] = 1u;
        }
    }

    for (const uint32_t surface_index : prepared_surface_indices_) {
        if (surface_index >= surface_count
            || (surface_marks[surface_index] & 2u) != 0u) {
            return false;
        }
        surface_marks[surface_index] |= 2u;
    }

    size_t replacement_offset = 0u;
    std::vector<uint32_t> changed_surface_indices;
    for (const auto& row : rows) {
        const auto* instance
            = scene.static_model_instance(row.model_index);
        const auto& info
            = scene.static_area_model_info[row.model_index];

        model_instance_handles_[row.record_index]
            = scene.static_model_instance_handles[row.model_index];
        bounds_[row.record_index] = instance->current_bounds;
        root_transforms_[row.record_index]
            = instance->root_transform;
        pass_masks_[row.record_index]
            = render_model_pass_mask(
                *scene.static_models[row.model_index], instance, scene.material_overrides);
        flags_[row.record_index]
            = static_cast<uint8_t>(RecordFlag::render_enabled)
            | static_cast<uint8_t>(RecordFlag::static_candidate);
        if (instance->shadow.casts_shadow) {
            flags_[row.record_index]
                |= static_cast<uint8_t>(RecordFlag::shadow_caster);
        }
        kinds_[row.record_index] = info.kind;
        object_handles_[row.record_index] = info.object;
        tile_xs_[row.record_index] = info.tile_x;
        tile_ys_[row.record_index] = info.tile_y;

        if (row.draw_count != 0u) {
            auto& range
                = prepared_model_draw_ranges_.ranges[row.range_index];
            range.instance
                = scene.static_model_instance_handles[row.model_index];
            range.instance_source_index = row.model_index;
        }
        for (uint32_t draw_offset = 0u;
            draw_offset < row.draw_count; ++draw_offset) {
            const uint32_t draw_index
                = row.draw_begin + draw_offset;
            const uint32_t surface_index
                = row.surface_begin + draw_offset;
            const auto& replacement
                = replacement_draws.draws[replacement_offset++];
            auto& surface
                = prepared_model_surface_draws_.draws[surface_index];
            const bool old_casts_shadow = surface.casts_shadow;
            const auto old_sort_key = std::tuple{
                surface.material_mode,
                bool{surface.skinned},
                surface.instance_source_index,
                surface.material_index,
                surface.material_override,
                surface.skin_index,
                surface.range_index,
                surface.source_draw_index,
                surface.handle_index,
            };
            prepared_model_draws_.draws[draw_index]
                = replacement;
            surface = {
                .instance = replacement.instance,
                .range_index = row.range_index,
                .draw_index = draw_index,
                .handle_index = row.record_index,
                .instance_source_index
                = replacement.instance_source_index,
                .source_draw_index = replacement.source_draw_index,
                .material_index = replacement.material_index,
                .material_override
                = replacement.material_override,
                .skin_index = replacement.skin_index,
                .skin_table_index
                = nw::render::kInvalidPreparedModelDrawIndex,
                .material_mode = replacement.material_mode,
                .material_uses_fallback
                = replacement.material_uses_fallback,
                .material_payload = replacement.material_payload,
                .skinned = replacement.skinned,
                .casts_shadow
                = replacement.instance_casts_shadow
                    && replacement.primitive_casts_shadow
                    && nw::render::prepared_model_surface_casts_shadow(
                        replacement.material_mode),
                .winding = nw::render::model_transform_winding(replacement.world),
                .world = replacement.world,
                .normal_matrix = replacement.normal_matrix,
                .bounds = replacement.bounds,
            };
            const auto new_sort_key = std::tuple{
                surface.material_mode,
                bool{surface.skinned},
                surface.instance_source_index,
                surface.material_index,
                surface.material_override,
                surface.skin_index,
                surface.range_index,
                surface.source_draw_index,
                surface.handle_index,
            };
            surface_sort_changed
                = surface_sort_changed
                || old_sort_key != new_sort_key;
            surface_protocol_changed = surface_protocol_changed
                || old_casts_shadow != surface.casts_shadow;
            changed_surface_indices.push_back(surface_index);
        }
    }

    if (surface_sort_changed) {
        std::vector<uint32_t> unchanged_surface_indices;
        unchanged_surface_indices.reserve(
            surface_count - changed_surface_indices.size());
        for (const uint32_t surface_index :
            prepared_surface_indices_) {
            if ((surface_marks[surface_index] & 1u) == 0u) {
                unchanged_surface_indices.push_back(surface_index);
            }
        }
        const auto surfaces = std::span<
            const nw::render::PreparedModelSurfaceDraw>{
            prepared_model_surface_draws_.draws.data(),
            prepared_model_surface_draws_.draws.size()};
        const auto less = [surfaces](uint32_t lhs,
                              uint32_t rhs) noexcept {
            return prepared_surface_index_less(
                surfaces, lhs, rhs);
        };
        std::sort(changed_surface_indices.begin(),
            changed_surface_indices.end(), less);
        std::vector<uint32_t> merged_surface_indices;
        merged_surface_indices.reserve(surface_count);
        std::merge(unchanged_surface_indices.begin(),
            unchanged_surface_indices.end(),
            changed_surface_indices.begin(),
            changed_surface_indices.end(),
            std::back_inserter(merged_surface_indices), less);
        prepared_surface_indices_
            = std::move(merged_surface_indices);
        rebuild_prepared_surface_pass_offsets(
            prepared_surface_pass_offsets_,
            prepared_surface_indices_, surfaces);
    }
    last_tile_record_refresh_stats_.surface_protocol_seconds
        = elapsed(surface_protocol_begin, RefreshClock::now());

    const auto summary_begin = RefreshClock::now();
    if (surface_protocol_changed) {
        rebuild_record_summaries(scene);
    } else {
        refresh_record_bounds_summaries();
    }
    last_tile_record_refresh_stats_.summary_seconds
        = elapsed(summary_begin, RefreshClock::now());
    return true;
}

void AreaRenderScene::rebuild_record_summaries(
    const PreviewScene& scene)
{
    stats_.record_count = saturating_count(model_indices_.size());
    stats_.static_record_count = 0u;
    stats_.dynamic_record_count = 0u;
    stats_.disabled_record_count = 0u;
    stats_.tile_record_count = 0u;
    stats_.creature_record_count = 0u;
    stats_.door_record_count = 0u;
    stats_.item_record_count = 0u;
    stats_.placeable_record_count = 0u;
    stats_.waypoint_record_count = 0u;
    stats_.unknown_record_count = 0u;
    stats_.selectable_object_record_count = 0u;
    stats_.object_handle_bytes = saturating_count(
        object_handles_.size() * sizeof(nw::ObjectHandle));
    stats_.opaque_cutout_record_count = 0u;
    stats_.water_record_count = 0u;
    stats_.transparent_record_count = 0u;
    stats_.shadow_caster_record_count = 0u;
    stats_.prepared_draw_count
        = saturating_count(prepared_model_draws_.draws.size());
    stats_.max_prepared_draws_per_record = 0u;
    prepared_model_draws_.stats = {};
    prepared_model_draw_ranges_.stats = {};
    prepared_model_surface_draws_.stats = {};
    scene_bounds_ = {};
    has_scene_bounds_ = false;
    std::fill(chunk_has_bounds_.begin(),
        chunk_has_bounds_.end(), 0u);

    for (uint32_t record_index = 0u;
        record_index < model_indices_.size(); ++record_index) {
        const uint8_t flags = flags_[record_index];
        const uint8_t pass_mask = pass_masks_[record_index];
        if (has_flag(flags, RecordFlag::static_candidate)) {
            ++stats_.static_record_count;
        } else {
            ++stats_.dynamic_record_count;
        }
        if (!has_flag(flags, RecordFlag::render_enabled)) {
            ++stats_.disabled_record_count;
        }
        if (has_flag(flags, RecordFlag::shadow_caster)) {
            ++stats_.shadow_caster_record_count;
        }
        if (has_opaque_cutout_pass(pass_mask)) {
            ++stats_.opaque_cutout_record_count;
        }
        if (has_water_pass(pass_mask)) {
            ++stats_.water_record_count;
        }
        if (has_transparent_pass(pass_mask)) {
            ++stats_.transparent_record_count;
        }
        count_kind(stats_, kinds_[record_index]);
        if (has_flag(flags, RecordFlag::render_enabled)
            && object_matches_record_kind(kinds_[record_index],
                object_handles_[record_index])
            && scene.valid_object_identity(
                object_handles_[record_index])) {
            ++stats_.selectable_object_record_count;
        }
        expand_bounds(scene_bounds_, bounds_[record_index],
            has_scene_bounds_);
        const uint32_t chunk_id = chunk_ids_[record_index];
        if (chunk_id < chunk_bounds_.size()) {
            bool chunk_initialized
                = chunk_has_bounds_[chunk_id] != 0u;
            expand_bounds(chunk_bounds_[chunk_id],
                bounds_[record_index], chunk_initialized);
            chunk_has_bounds_[chunk_id]
                = chunk_initialized ? 1u : 0u;
        }

        const uint32_t draw_begin
            = prepared_model_draws_.instance_offsets[record_index];
        const uint32_t draw_end
            = prepared_model_draws_.instance_offsets[record_index + 1u];
        stats_.max_prepared_draws_per_record = std::max(
            stats_.max_prepared_draws_per_record,
            draw_end - draw_begin);
        ++prepared_model_draws_.stats.handle_count;
        const uint32_t model_index = model_indices_[record_index];
        const auto* instance
            = scene.model_instances.get(
                model_instance_handles_[record_index]);
        if (!instance) {
            ++prepared_model_draws_.stats.stale_handle_count;
            continue;
        }
        if (instance->visible) {
            ++prepared_model_draws_.stats.visible_instance_count;
        } else {
            ++prepared_model_draws_.stats.hidden_instance_count;
        }
        if (!instance->visible
            || !has_flag(flags, RecordFlag::static_candidate)) {
            continue;
        }
        if (model_index >= scene.static_models.size()
            || !scene.static_models[model_index]) {
            ++prepared_model_draws_.stats.missing_asset_count;
            continue;
        }
        ++prepared_model_draws_.stats.render_model_instance_count;
        const auto& model = *scene.static_models[model_index];
        for (const auto& primitive : model.primitives) {
            if (primitive.index_count == 0u
                || primitive.material >= model.materials.size()) {
                ++prepared_model_draws_.stats.invalid_draw_count;
                continue;
            }
            ++prepared_model_draws_.stats.render_model_draw_count;
            nw::render::ModelMaterialOverrideHandle override_handle;
            if (primitive.material
                < instance->material_override_handles.size()) {
                override_handle = instance
                                      ->material_override_handles[primitive.material];
                if (override_handle.valid()
                    && scene.material_overrides.valid(
                        override_handle)) {
                    ++prepared_model_draws_.stats
                          .material_override_draw_count;
                } else if (override_handle.valid()) {
                    ++prepared_model_draws_.stats
                          .invalid_material_override_handle_count;
                    override_handle = {};
                }
            }
            const auto* material_override
                = scene.material_overrides.get(override_handle);
            const auto& material = material_override
                ? material_override->material
                : model.materials[primitive.material];
            if (material.material_uses_fallback) {
                ++prepared_model_draws_.stats
                      .material_fallback_draw_count;
                ++prepared_model_draws_.stats
                      .render_model_material_fallback_draw_count;
            }
        }
    }

    prepared_model_draw_ranges_.stats.handle_count
        = saturating_count(model_indices_.size());
    prepared_model_draw_ranges_.stats.range_count
        = saturating_count(
            prepared_model_draw_ranges_.ranges.size());
    prepared_model_draw_ranges_.stats.render_model_range_count
        = prepared_model_draw_ranges_.stats.range_count;
    prepared_model_draw_ranges_.stats.empty_range_count
        = prepared_model_draw_ranges_.stats.handle_count
        - prepared_model_draw_ranges_.stats.range_count;
    prepared_model_draw_ranges_.stats.draw_count
        = saturating_count(prepared_model_draws_.draws.size());

    prepared_model_surface_draws_.stats.range_count
        = saturating_count(
            prepared_model_draw_ranges_.ranges.size());
    prepared_model_surface_draws_.stats.draw_count
        = saturating_count(
            prepared_model_surface_draws_.draws.size());
    prepared_model_surface_draws_.stats.render_model_draw_count
        = prepared_model_surface_draws_.stats.draw_count;
    for (const auto& surface :
        prepared_model_surface_draws_.draws) {
        if (surface.casts_shadow) {
            ++prepared_model_surface_draws_.stats
                  .shadow_caster_draw_count;
        }
    }
    refresh_prepared_surface_protocol_stats();
}

void AreaRenderScene::refresh_record_bounds_summaries() noexcept
{
    scene_bounds_ = {};
    has_scene_bounds_ = false;
    std::fill(chunk_has_bounds_.begin(),
        chunk_has_bounds_.end(), 0u);
    const size_t record_count
        = std::min(bounds_.size(), chunk_ids_.size());
    for (size_t record_index = 0u;
        record_index < record_count; ++record_index) {
        expand_bounds(scene_bounds_, bounds_[record_index],
            has_scene_bounds_);
        const uint32_t chunk_id = chunk_ids_[record_index];
        if (chunk_id >= chunk_bounds_.size()) {
            continue;
        }
        bool initialized = chunk_has_bounds_[chunk_id] != 0u;
        expand_bounds(chunk_bounds_[chunk_id],
            bounds_[record_index], initialized);
        chunk_has_bounds_[chunk_id]
            = initialized ? 1u : 0u;
    }
}

void AreaRenderScene::refresh_prepared_surface_protocol_stats()
{
    const std::span<const nw::render::PreparedModelSurfaceDraw>
        surfaces{prepared_model_surface_draws_.draws.data(),
            prepared_model_surface_draws_.draws.size()};
    prepared_surface_material_bindings_
        = nw::render::validate_prepared_model_surface_material_bindings(
            surfaces, prepared_model_draws_,
            prepared_model_draw_ranges_);
    prepared_shadow_range_stats_ = nw::render::collect_prepared_model_surface_shadow_ranges(
        prepared_shadow_ranges_, surfaces, prepared_model_draw_ranges_.ranges.size());
}

void AreaRenderScene::split_submerged_surfaces(const PreviewScene& scene)
{
    submerged_surface_indices_.clear();
    remaining_transparent_surface_indices_.clear();
    if (water_prepared_surface_indices().empty()) {
        return;
    }

    // Water blends without writing depth. A basin-floor decal submitted in the
    // usual transparent pass would therefore cover the water above it.
    const auto submerged = [&](const PreparedModelSurfaceDraw& surface) {
        const auto record = surface.handle_index;
        if (record >= kinds_.size() || kinds_[record] != nw::ObjectType::tile
            || !has_water_pass(pass_masks_[record]) || surface.instance_source_index >= scene.static_models.size()) {
            return false;
        }
        // Static primitives share tile space. Their bounds already include the
        // mesh transform, so applying the draw matrix would offset them twice.
        const auto& model = scene.static_models[surface.instance_source_index];
        if (!model || surface.source_draw_index >= model->primitives.size()) {
            return false;
        }
        const auto& bounds = model->primitives[surface.source_draw_index].bounds;
        if (!finite_ordered_bounds(bounds)) {
            return false;
        }
        for (const auto& other : prepared_model_surface_draws_for_record(record)) {
            if (other.material_mode != MaterialMode::water || other.source_draw_index >= model->primitives.size()) {
                continue;
            }
            const auto& water = model->primitives[other.source_draw_index].bounds;
            if (finite_ordered_bounds(water)
                && bounds.max.z < water.min.z
                && bounds.min.x >= water.min.x && bounds.max.x <= water.max.x
                && bounds.min.y >= water.min.y && bounds.max.y <= water.max.y) {
                return true;
            }
        }
        return false;
    };

    const auto transparent = transparent_prepared_surface_indices();
    for (auto it = transparent.begin(); it != transparent.end(); ++it) {
        if (submerged(prepared_model_surface_draws_.draws[*it])) {
            if (submerged_surface_indices_.empty()) {
                remaining_transparent_surface_indices_.assign(transparent.begin(), it);
            }
            submerged_surface_indices_.push_back(*it);
        } else if (!submerged_surface_indices_.empty()) {
            remaining_transparent_surface_indices_.push_back(*it);
        }
    }
}

void AreaRenderScene::refresh_surface_stats() noexcept
{
    stats_.surface_range_count
        = saturating_count(surface_geometry_ranges_.size());
    stats_.surface_instance_count = 0u;
    for (const auto& instance : surface_instances_) {
        stats_.surface_instance_count += instance.geometry_index
                != kInvalidAreaRenderRecordIndex
            ? 1u
            : 0u;
    }
    stats_.surface_triangle_count
        = saturating_count(surface_geometry_triangles_.size());
    stats_.surface_bytes = saturating_count(
        surface_geometry_models_.size()
            * sizeof(std::shared_ptr<nw::render::RenderModel>)
        + surface_geometry_use_counts_.size() * sizeof(uint32_t)
        + surface_geometry_ranges_.size() * sizeof(AreaSurfaceRange)
        + surface_geometry_triangles_.size()
            * sizeof(AreaSurfaceTriangle)
        + surface_instances_.size() * sizeof(AreaSurfaceInstance));
}

void AreaRenderScene::refresh_runtime_records(const PreviewScene& scene)
{
    const size_t record_count = std::min({
        model_indices_.size(),
        model_instance_handles_.size(),
        flags_.size(),
        bounds_.size(),
        root_transforms_.size(),
    });

    for (size_t record_index = 0; record_index < record_count; ++record_index) {
        const uint32_t model_index = model_indices_[record_index];
        const auto* instance = scene.model_instances.get(model_instance_handles_[record_index]);
        const bool valid_instance = instance
            && instance->render_model_index == model_index;
        if (!valid_instance) {
            set_flag(flags_[record_index], RecordFlag::render_enabled, false);
            set_flag(flags_[record_index], RecordFlag::shadow_caster, false);
            continue;
        }

        set_flag(flags_[record_index], RecordFlag::render_enabled, instance->visible);
        if (has_flag(flags_[record_index], RecordFlag::static_candidate)) {
            continue;
        }

        bounds_[record_index] = instance->current_bounds;
        root_transforms_[record_index] = instance->root_transform;
        set_flag(flags_[record_index], RecordFlag::shadow_caster, instance->shadow.casts_shadow);
    }
}

bool AreaRenderScene::rebuild_dynamic_records(
    const PreviewScene& scene, bool light_topology_changed)
{
    const size_t old_record_count = model_indices_.size();
    if (scene.static_models.size() > std::numeric_limits<uint32_t>::max()
        || scene.static_model_instance_handles.size() != scene.static_models.size()
        || scene.static_area_model_info.size() != scene.static_models.size()
        || render_model_record_indices_.size() != old_record_count
        || model_instance_handles_.size() != old_record_count
        || bounds_.size() != old_record_count
        || root_transforms_.size() != old_record_count
        || pass_masks_.size() != old_record_count
        || flags_.size() != old_record_count
        || chunk_ids_.size() != old_record_count
        || kinds_.size() != old_record_count
        || object_handles_.size() != old_record_count
        || tile_xs_.size() != old_record_count
        || tile_ys_.size() != old_record_count
        || prepared_model_draws_.instance_offsets.size() != old_record_count + 1u
        || prepared_surface_offsets_.size() != old_record_count + 1u
        || light_index_offsets_.size() != old_record_count + 1u
        || surface_instances_.size() != old_record_count) {
        return false;
    }

    size_t static_record_count = 0;
    while (static_record_count < old_record_count
        && has_flag(flags_[static_record_count], RecordFlag::static_candidate)) {
        ++static_record_count;
    }
    if (static_record_count > scene.static_models.size()) {
        return false;
    }
    for (size_t record_index = static_record_count;
        record_index < old_record_count;
        ++record_index) {
        if (has_flag(flags_[record_index], RecordFlag::static_candidate)
            || chunk_ids_[record_index] != kInvalidChunkId
            || !prepared_model_draws_for_record(
                saturating_count(record_index))
                .empty()) {
            return false;
        }
    }
    if (prepared_model_draws_.instance_offsets[static_record_count]
            != prepared_model_draws_.draws.size()
        || prepared_surface_offsets_[static_record_count]
            != prepared_model_surface_draws_.draws.size()
        || light_index_offsets_[static_record_count]
            != light_indices_.size()) {
        return false;
    }

    for (size_t model_index = 0;
        model_index < scene.static_models.size();
        ++model_index) {
        const auto& model = scene.static_models[model_index];
        const auto* instance = scene.static_model_instance(model_index);
        const auto& info = scene.static_area_model_info[model_index];
        if (!model || !instance) {
            return false;
        }
        if (model_index < static_record_count) {
            if (model_indices_[model_index] != model_index
                || render_model_record_indices_[model_index] != model_index
                || model_instance_handles_[model_index]
                    != scene.static_model_instance_handles[model_index]
                || pass_masks_[model_index] != render_model_pass_mask(*model, instance, scene.material_overrides)
                || !info.static_candidate
                || kinds_[model_index] != info.kind
                || object_handles_[model_index] != info.object
                || tile_xs_[model_index] != info.tile_x
                || tile_ys_[model_index] != info.tile_y
                || chunk_ids_[model_index]
                    != area_chunk_id(scene, info, instance->current_bounds)) {
                return false;
            }
        } else if (info.static_candidate
            || area_chunk_id(scene, info, instance->current_bounds)
                != kInvalidChunkId) {
            return false;
        }
    }

    prepared_model_draws_.instance_offsets.resize(static_record_count + 1u);
    prepared_surface_offsets_.resize(static_record_count + 1u);
    light_index_offsets_.resize(static_record_count + 1u);
    model_indices_.clear();
    model_instance_handles_.clear();
    bounds_.clear();
    root_transforms_.clear();
    pass_masks_.clear();
    flags_.clear();
    chunk_ids_.clear();
    kinds_.clear();
    object_handles_.clear();
    tile_xs_.clear();
    tile_ys_.clear();
    render_model_record_indices_.assign(
        scene.static_models.size(), kInvalidAreaRenderRecordIndex);

    const size_t record_capacity = scene.static_models.size();
    model_indices_.reserve(record_capacity);
    model_instance_handles_.reserve(record_capacity);
    bounds_.reserve(record_capacity);
    root_transforms_.reserve(record_capacity);
    pass_masks_.reserve(record_capacity);
    flags_.reserve(record_capacity);
    chunk_ids_.reserve(record_capacity);
    kinds_.reserve(record_capacity);
    object_handles_.reserve(record_capacity);
    tile_xs_.reserve(record_capacity);
    tile_ys_.reserve(record_capacity);
    prepared_model_draws_.instance_offsets.reserve(record_capacity + 1u);
    prepared_surface_offsets_.reserve(record_capacity + 1u);
    light_index_offsets_.reserve(record_capacity + 1u);

    stats_.record_count = 0;
    stats_.static_record_count = 0;
    stats_.dynamic_record_count = 0;
    stats_.disabled_record_count = 0;
    stats_.tile_record_count = 0;
    stats_.creature_record_count = 0;
    stats_.door_record_count = 0;
    stats_.item_record_count = 0;
    stats_.placeable_record_count = 0;
    stats_.waypoint_record_count = 0;
    stats_.unknown_record_count = 0;
    stats_.selectable_object_record_count = 0;
    stats_.object_handle_bytes = 0;
    stats_.opaque_cutout_record_count = 0;
    stats_.water_record_count = 0;
    stats_.transparent_record_count = 0;
    stats_.shadow_caster_record_count = 0;
    prepared_model_draws_.stats.handle_count = 0;
    prepared_model_draws_.stats.visible_instance_count = 0;
    prepared_model_draws_.stats.hidden_instance_count = 0;
    prepared_model_draws_.stats.stale_handle_count = 0;
    scene_bounds_ = {};
    has_scene_bounds_ = false;

    for (size_t model_index = 0;
        model_index < scene.static_models.size();
        ++model_index) {
        const auto& model = *scene.static_models[model_index];
        const auto instance_handle
            = scene.static_model_instance_handles[model_index];
        const auto* instance = scene.static_model_instance(model_index);
        const auto& info = scene.static_area_model_info[model_index];
        const uint32_t record_index = saturating_count(model_indices_.size());
        const uint8_t pass_mask = render_model_pass_mask(model, instance, scene.material_overrides);
        const bool model_static = model_index < static_record_count;
        uint8_t flags = 0;
        if (instance->visible) {
            flags |= RecordFlag::render_enabled;
            ++prepared_model_draws_.stats.visible_instance_count;
        } else {
            ++stats_.disabled_record_count;
            ++prepared_model_draws_.stats.hidden_instance_count;
        }
        if (model_static) {
            flags |= RecordFlag::static_candidate;
            ++stats_.static_record_count;
        } else {
            ++stats_.dynamic_record_count;
        }
        if (info.tile_preview) {
            flags |= RecordFlag::tile_preview;
        }
        if (instance->shadow.casts_shadow) {
            flags |= RecordFlag::shadow_caster;
            ++stats_.shadow_caster_record_count;
        }
        if (has_opaque_cutout_pass(pass_mask)) {
            ++stats_.opaque_cutout_record_count;
        }
        if (has_water_pass(pass_mask)) {
            ++stats_.water_record_count;
        }
        if (has_transparent_pass(pass_mask)) {
            ++stats_.transparent_record_count;
        }
        count_kind(stats_, info.kind);

        model_indices_.push_back(saturating_count(model_index));
        render_model_record_indices_[model_index] = record_index;
        model_instance_handles_.push_back(instance_handle);
        bounds_.push_back(instance->current_bounds);
        root_transforms_.push_back(instance->root_transform);
        pass_masks_.push_back(pass_mask);
        flags_.push_back(flags);
        chunk_ids_.push_back(model_static
                ? area_chunk_id(scene, info, instance->current_bounds)
                : kInvalidChunkId);
        kinds_.push_back(info.kind);
        object_handles_.push_back(info.object);
        tile_xs_.push_back(info.tile_x);
        tile_ys_.push_back(info.tile_y);
        if ((flags & RecordFlag::render_enabled) != 0u
            && object_matches_record_kind(info.kind, info.object)
            && scene.valid_object_identity(info.object)) {
            ++stats_.selectable_object_record_count;
        }
        expand_bounds(scene_bounds_, instance->current_bounds, has_scene_bounds_);
        ++prepared_model_draws_.stats.handle_count;

        if (!model_static) {
            prepared_model_draws_.instance_offsets.push_back(
                prepared_model_draws_.instance_offsets.back());
            prepared_surface_offsets_.push_back(
                prepared_surface_offsets_.back());
            light_index_offsets_.push_back(light_index_offsets_.back());
        }
    }

    stats_.record_count = saturating_count(model_indices_.size());
    stats_.object_handle_bytes = saturating_count(
        object_handles_.size() * sizeof(nw::ObjectHandle));
    surface_instances_.resize(scene.static_models.size());
    refresh_surface_stats();
    if (light_topology_changed) {
        refresh_light_indices(scene);
    }
    return true;
}

bool AreaRenderScene::append_tile_preview_records(
    const PreviewScene& scene,
    std::span<const uint32_t> model_indices)
{
    if (model_indices.empty()) {
        return true;
    }

    const size_t record_count = model_indices_.size();
    const size_t first_model_index = render_model_record_indices_.size();
    if (record_count > std::numeric_limits<uint32_t>::max()
        || model_indices.size() > std::numeric_limits<uint32_t>::max() - record_count
        || first_model_index > std::numeric_limits<uint32_t>::max()
        || model_indices.size() > std::numeric_limits<uint32_t>::max() - first_model_index
        || model_instance_handles_.size() != record_count
        || bounds_.size() != record_count
        || root_transforms_.size() != record_count
        || pass_masks_.size() != record_count
        || flags_.size() != record_count
        || chunk_ids_.size() != record_count
        || kinds_.size() != record_count
        || object_handles_.size() != record_count
        || tile_xs_.size() != record_count
        || tile_ys_.size() != record_count
        || prepared_model_draws_.instance_offsets.size() != record_count + 1u
        || prepared_surface_offsets_.size() != record_count + 1u
        || light_index_offsets_.size() != record_count + 1u
        || surface_instances_.size() != first_model_index
        || first_model_index + model_indices.size() > scene.static_models.size()
        || first_model_index + model_indices.size() > scene.static_model_instance_handles.size()
        || first_model_index + model_indices.size() > scene.static_area_model_info.size()) {
        return false;
    }

    for (size_t index = 0; index < model_indices.size(); ++index) {
        const uint32_t model_index = model_indices[index];
        const size_t expected_model_index = first_model_index + index;
        if (model_index != expected_model_index
            || !scene.static_models[model_index]) {
            return false;
        }
        const auto* instance = scene.static_model_instance(model_index);
        const auto& info = scene.static_area_model_info[model_index];
        if (!instance || info.kind != nw::ObjectType::tile
            || info.object.type != nw::ObjectType::tile
            || info.tile_x < 0 || info.tile_y < 0
            || info.static_candidate || !info.tile_preview
            || area_chunk_id(scene, info, instance->current_bounds) != kInvalidChunkId) {
            return false;
        }
    }

    model_indices_.reserve(record_count + model_indices.size());
    render_model_record_indices_.reserve(first_model_index + model_indices.size());
    model_instance_handles_.reserve(record_count + model_indices.size());
    bounds_.reserve(record_count + model_indices.size());
    root_transforms_.reserve(record_count + model_indices.size());
    pass_masks_.reserve(record_count + model_indices.size());
    flags_.reserve(record_count + model_indices.size());
    chunk_ids_.reserve(record_count + model_indices.size());
    kinds_.reserve(record_count + model_indices.size());
    object_handles_.reserve(record_count + model_indices.size());
    tile_xs_.reserve(record_count + model_indices.size());
    tile_ys_.reserve(record_count + model_indices.size());
    prepared_model_draws_.instance_offsets.reserve(record_count + model_indices.size() + 1u);
    prepared_surface_offsets_.reserve(record_count + model_indices.size() + 1u);
    light_index_offsets_.reserve(record_count + model_indices.size() + 1u);

    for (const uint32_t model_index : model_indices) {
        const auto& model = *scene.static_models[model_index];
        const auto* instance = scene.static_model_instance(model_index);
        const auto& info = scene.static_area_model_info[model_index];
        const uint32_t record_index = saturating_count(model_indices_.size());
        const uint8_t pass_mask = render_model_pass_mask(model, instance, scene.material_overrides);
        uint8_t flags = RecordFlag::tile_preview;
        if (instance->visible) {
            flags |= RecordFlag::render_enabled;
            ++prepared_model_draws_.stats.visible_instance_count;
        } else {
            ++stats_.disabled_record_count;
            ++prepared_model_draws_.stats.hidden_instance_count;
        }
        if (instance->shadow.casts_shadow) {
            flags |= RecordFlag::shadow_caster;
            ++stats_.shadow_caster_record_count;
        }
        if (has_opaque_cutout_pass(pass_mask)) {
            ++stats_.opaque_cutout_record_count;
        }
        if (has_water_pass(pass_mask)) {
            ++stats_.water_record_count;
        }
        if (has_transparent_pass(pass_mask)) {
            ++stats_.transparent_record_count;
        }

        model_indices_.push_back(model_index);
        render_model_record_indices_.push_back(record_index);
        model_instance_handles_.push_back(scene.static_model_instance_handles[model_index]);
        bounds_.push_back(instance->current_bounds);
        root_transforms_.push_back(instance->root_transform);
        pass_masks_.push_back(pass_mask);
        flags_.push_back(flags);
        chunk_ids_.push_back(kInvalidChunkId);
        kinds_.push_back(info.kind);
        object_handles_.push_back(info.object);
        tile_xs_.push_back(info.tile_x);
        tile_ys_.push_back(info.tile_y);
        prepared_model_draws_.instance_offsets.push_back(
            prepared_model_draws_.instance_offsets.back());
        prepared_surface_offsets_.push_back(prepared_surface_offsets_.back());
        light_index_offsets_.push_back(light_index_offsets_.back());
        expand_bounds(scene_bounds_, instance->current_bounds, has_scene_bounds_);
        count_kind(stats_, info.kind);
        ++stats_.dynamic_record_count;
        ++prepared_model_draws_.stats.handle_count;
    }

    stats_.record_count = saturating_count(model_indices_.size());
    stats_.object_handle_bytes = saturating_count(
        object_handles_.size() * sizeof(nw::ObjectHandle));
    surface_instances_.resize(first_model_index + model_indices.size());
    refresh_surface_stats();
    nw::render::collect_prepared_model_draw_ranges(
        prepared_model_draw_ranges_, prepared_model_draws_);
    return true;
}

bool AreaRenderScene::refresh_tile_preview_records(
    const PreviewScene& scene,
    std::span<const uint32_t> model_indices)
{
    for (const uint32_t model_index : model_indices) {
        if (model_index >= render_model_record_indices_.size()
            || model_index >= scene.static_models.size()
            || model_index >= scene.static_area_model_info.size()
            || !scene.static_models[model_index]) {
            return false;
        }
        const uint32_t record_index = render_model_record_indices_[model_index];
        const auto* instance = scene.static_model_instance(model_index);
        if (record_index >= model_indices_.size()
            || model_indices_[record_index] != model_index
            || !instance
            || has_flag(flags_[record_index], RecordFlag::static_candidate)
            || !has_flag(flags_[record_index], RecordFlag::tile_preview)
            || chunk_ids_[record_index] != kInvalidChunkId
            || !prepared_model_draws_for_record(record_index).empty()
            || kinds_[record_index] != nw::ObjectType::tile
            || object_handles_[record_index].type
                != nw::ObjectType::tile
            || scene.static_area_model_info[model_index].kind
                != nw::ObjectType::tile
            || scene.static_area_model_info[model_index].object.type
                != nw::ObjectType::tile
            || scene.static_area_model_info[model_index].tile_x < 0
            || scene.static_area_model_info[model_index].tile_y < 0
            || scene.static_area_model_info[model_index].static_candidate
            || !scene.static_area_model_info[model_index].tile_preview
            || area_chunk_id(scene,
                   scene.static_area_model_info[model_index],
                   instance->current_bounds)
                != kInvalidChunkId) {
            return false;
        }
    }

    for (const uint32_t model_index : model_indices) {
        const uint32_t record_index = render_model_record_indices_[model_index];
        const auto& model = *scene.static_models[model_index];
        const auto* instance = scene.static_model_instance(model_index);
        const auto& info = scene.static_area_model_info[model_index];
        const uint8_t old_pass_mask = pass_masks_[record_index];
        const uint8_t new_pass_mask = render_model_pass_mask(model, instance, scene.material_overrides);
        if (has_opaque_cutout_pass(old_pass_mask)) {
            decrement_count(stats_.opaque_cutout_record_count);
        }
        if (has_water_pass(old_pass_mask)) {
            decrement_count(stats_.water_record_count);
        }
        if (has_transparent_pass(old_pass_mask)) {
            decrement_count(stats_.transparent_record_count);
        }
        if (has_flag(flags_[record_index], RecordFlag::shadow_caster)) {
            decrement_count(stats_.shadow_caster_record_count);
        }
        if (has_opaque_cutout_pass(new_pass_mask)) {
            ++stats_.opaque_cutout_record_count;
        }
        if (has_water_pass(new_pass_mask)) {
            ++stats_.water_record_count;
        }
        if (has_transparent_pass(new_pass_mask)) {
            ++stats_.transparent_record_count;
        }
        if (instance->shadow.casts_shadow) {
            ++stats_.shadow_caster_record_count;
        }

        model_instance_handles_[record_index]
            = scene.static_model_instance_handles[model_index];
        bounds_[record_index] = instance->current_bounds;
        root_transforms_[record_index] = instance->root_transform;
        pass_masks_[record_index] = new_pass_mask;
        set_flag(flags_[record_index], RecordFlag::render_enabled, instance->visible);
        set_flag(flags_[record_index], RecordFlag::shadow_caster, instance->shadow.casts_shadow);
        kinds_[record_index] = info.kind;
        object_handles_[record_index] = info.object;
        tile_xs_[record_index] = info.tile_x;
        tile_ys_[record_index] = info.tile_y;
        expand_bounds(scene_bounds_, instance->current_bounds, has_scene_bounds_);
    }
    return true;
}

bool AreaRenderScene::remove_tile_preview_records(
    std::span<const uint32_t> model_indices)
{
    if (model_indices.empty()) {
        return true;
    }
    if (model_indices.size() > model_indices_.size()
        || model_indices.size() > render_model_record_indices_.size()
        || surface_instances_.size()
            != render_model_record_indices_.size()) {
        return false;
    }

    const size_t first_record_index = model_indices_.size() - model_indices.size();
    const size_t first_model_index = render_model_record_indices_.size() - model_indices.size();
    for (size_t index = 0; index < model_indices.size(); ++index) {
        const uint32_t model_index = model_indices[index];
        const size_t record_index = first_record_index + index;
        if (model_index != first_model_index + index
            || model_indices_[record_index] != model_index
            || render_model_record_indices_[model_index] != record_index
            || has_flag(flags_[record_index], RecordFlag::static_candidate)
            || !has_flag(flags_[record_index], RecordFlag::tile_preview)
            || kinds_[record_index] != nw::ObjectType::tile
            || object_handles_[record_index].type
                != nw::ObjectType::tile
            || chunk_ids_[record_index] != kInvalidChunkId
            || !prepared_model_draws_for_record(saturating_count(record_index)).empty()) {
            return false;
        }
    }

    for (size_t record_index = first_record_index;
        record_index < model_indices_.size();
        ++record_index) {
        const uint8_t pass_mask = pass_masks_[record_index];
        if (has_opaque_cutout_pass(pass_mask)) {
            decrement_count(stats_.opaque_cutout_record_count);
        }
        if (has_water_pass(pass_mask)) {
            decrement_count(stats_.water_record_count);
        }
        if (has_transparent_pass(pass_mask)) {
            decrement_count(stats_.transparent_record_count);
        }
        if (has_flag(flags_[record_index], RecordFlag::shadow_caster)) {
            decrement_count(stats_.shadow_caster_record_count);
        }
        if (!has_flag(flags_[record_index], RecordFlag::render_enabled)) {
            decrement_count(stats_.disabled_record_count);
            decrement_count(prepared_model_draws_.stats.hidden_instance_count);
        } else {
            decrement_count(prepared_model_draws_.stats.visible_instance_count);
        }
        decrement_count(stats_.tile_record_count);
        decrement_count(stats_.dynamic_record_count);
        decrement_count(prepared_model_draws_.stats.handle_count);
    }

    model_indices_.resize(first_record_index);
    render_model_record_indices_.resize(first_model_index);
    model_instance_handles_.resize(first_record_index);
    bounds_.resize(first_record_index);
    root_transforms_.resize(first_record_index);
    pass_masks_.resize(first_record_index);
    flags_.resize(first_record_index);
    chunk_ids_.resize(first_record_index);
    kinds_.resize(first_record_index);
    object_handles_.resize(first_record_index);
    tile_xs_.resize(first_record_index);
    tile_ys_.resize(first_record_index);
    prepared_model_draws_.instance_offsets.resize(first_record_index + 1u);
    prepared_surface_offsets_.resize(first_record_index + 1u);
    light_index_offsets_.resize(first_record_index + 1u);
    stats_.record_count = saturating_count(first_record_index);
    stats_.object_handle_bytes = saturating_count(
        object_handles_.size() * sizeof(nw::ObjectHandle));
    surface_instances_.resize(first_model_index);
    refresh_surface_stats();
    nw::render::collect_prepared_model_draw_ranges(
        prepared_model_draw_ranges_, prepared_model_draws_);
    return true;
}

bool AreaRenderScene::set_tile_preview_suppressed_models(
    std::span<const uint32_t> model_indices)
{
    for (const uint32_t model_index : model_indices) {
        if (model_index >= render_model_record_indices_.size()) {
            return false;
        }
        const uint32_t record_index
            = render_model_record_indices_[model_index];
        if (record_index >= model_indices_.size()
            || model_indices_[record_index] != model_index
            || !has_flag(flags_[record_index],
                RecordFlag::static_candidate)
            || has_flag(flags_[record_index], RecordFlag::tile_preview)) {
            return false;
        }
    }

    for (const uint32_t record_index :
        preview_suppressed_record_indices_) {
        if (record_index < flags_.size()) {
            set_flag(flags_[record_index],
                RecordFlag::preview_suppressed, false);
        }
    }
    preview_suppressed_record_indices_.clear();
    preview_suppressed_record_indices_.reserve(
        model_indices.size());
    for (const uint32_t model_index : model_indices) {
        const uint32_t record_index
            = render_model_record_indices_[model_index];
        set_flag(flags_[record_index],
            RecordFlag::preview_suppressed, true);
        preview_suppressed_record_indices_.push_back(record_index);
    }
    return true;
}

void AreaRenderScene::rebuild_dynamic_light_indices(
    const PreviewScene& scene)
{
    dynamic_light_indices_.clear();
    dynamic_light_indices_.reserve(scene.local_lights.size());
    for (size_t light_index = 0; light_index < scene.local_lights.size(); ++light_index) {
        const auto& light = scene.local_lights[light_index];
        if (light.model_index < scene.static_models.size()) {
            dynamic_light_indices_.push_back(saturating_count(light_index));
        }
    }
    stats_.dynamic_light_count = saturating_count(dynamic_light_indices_.size());
}

void AreaRenderScene::rebuild_chunk_light_indices()
{
    chunk_light_index_offsets_.clear();
    chunk_light_indices_.clear();
    stats_.chunk_light_index_count = 0;
    stats_.max_light_indices_per_chunk = 0;

    chunk_light_index_offsets_.resize(
        static_cast<size_t>(stats_.chunk_count) + 1u, 0u);
    if (stats_.chunk_count > 0 && stats_.local_light_count > 0) {
        std::vector<uint32_t> light_marks(stats_.local_light_count, 0u);
        uint32_t light_generation = 1;
        chunk_light_indices_.reserve(light_indices_.size());
        for (uint32_t chunk_id = 0; chunk_id < stats_.chunk_count;
            ++chunk_id) {
            if (light_generation
                == std::numeric_limits<uint32_t>::max()) {
                std::fill(light_marks.begin(), light_marks.end(), 0u);
                light_generation = 1;
            }
            ++light_generation;

            const uint32_t begin = chunk_offsets_[chunk_id];
            const uint32_t end = chunk_offsets_[static_cast<size_t>(chunk_id) + 1u];
            const uint32_t clamped_end = std::min<uint32_t>(end,
                saturating_count(chunk_record_indices_.size()));
            const size_t chunk_light_begin
                = chunk_light_indices_.size();
            for (uint32_t offset = begin; offset < clamped_end; ++offset) {
                for (const uint32_t light_index :
                    light_indices_for_record(
                        chunk_record_indices_[offset])) {
                    if (light_index >= light_marks.size()
                        || light_marks[light_index]
                            == light_generation) {
                        continue;
                    }
                    light_marks[light_index] = light_generation;
                    chunk_light_indices_.push_back(light_index);
                }
            }
            stats_.max_light_indices_per_chunk = std::max(
                stats_.max_light_indices_per_chunk,
                saturating_count(chunk_light_indices_.size()
                    - chunk_light_begin));
            chunk_light_index_offsets_[static_cast<size_t>(chunk_id) + 1u]
                = saturating_count(chunk_light_indices_.size());
        }
    }
    stats_.chunk_light_index_count
        = saturating_count(chunk_light_indices_.size());
}

bool AreaRenderScene::rebuild_stable_light_indices(
    const PreviewScene& scene,
    std::span<const uint32_t> old_offsets,
    std::span<const uint32_t> old_indices,
    std::span<const uint32_t> changed_model_indices,
    std::span<const uint32_t> changed_light_indices)
{
    const size_t record_count = model_indices_.size();
    if (old_offsets.size() != record_count + 1u
        || old_offsets.back() != old_indices.size()) {
        return false;
    }

    ++light_cache_generation_;
    light_index_offsets_.clear();
    light_indices_.clear();
    stats_.local_light_count
        = saturating_count(scene.render_local_lights.size());
    stats_.light_index_count = 0;
    stats_.max_light_indices_per_record = 0;
    rebuild_dynamic_light_indices(scene);

    light_index_offsets_.reserve(record_count + 1u);
    light_index_offsets_.push_back(0u);
    light_indices_.reserve(old_indices.size());
    for (size_t record_index = 0; record_index < record_count;
        ++record_index) {
        const uint32_t old_begin = old_offsets[record_index];
        const uint32_t old_end = old_offsets[record_index + 1u];
        if (old_begin > old_end || old_end > old_indices.size()) {
            return false;
        }

        const bool static_record
            = record_index < flags_.size()
            && record_index < bounds_.size()
            && has_flag(flags_[record_index],
                AreaRenderScene::RecordFlag::static_candidate);
        const bool changed_record = static_record
            && std::binary_search(changed_model_indices.begin(),
                changed_model_indices.end(),
                model_indices_[record_index]);
        const size_t light_index_begin = light_indices_.size();
        if (changed_record) {
            collect_local_light_indices_for_bounds(light_indices_,
                scene.render_local_lights, bounds_[record_index]);
        } else if (static_record) {
            size_t old_offset = old_begin;
            size_t changed_offset = 0;
            uint32_t previous_old = 0u;
            bool has_previous_old = false;
            while (old_offset < old_end
                || changed_offset < changed_light_indices.size()) {
                const uint32_t old_light
                    = old_offset < old_end
                    ? old_indices[old_offset]
                    : std::numeric_limits<uint32_t>::max();
                const uint32_t changed_light
                    = changed_offset < changed_light_indices.size()
                    ? changed_light_indices[changed_offset]
                    : std::numeric_limits<uint32_t>::max();
                if (old_offset < old_end
                    && (old_light >= scene.render_local_lights.size()
                        || (has_previous_old
                            && previous_old >= old_light))) {
                    return false;
                }

                if (old_light < changed_light) {
                    light_indices_.push_back(old_light);
                    previous_old = old_light;
                    has_previous_old = true;
                    ++old_offset;
                    continue;
                }

                if (changed_light < old_light) {
                    if (local_light_affects_bounds(
                            scene.render_local_lights[changed_light],
                            bounds_[record_index])) {
                        light_indices_.push_back(changed_light);
                    }
                    ++changed_offset;
                    continue;
                }

                if (old_offset < old_end) {
                    previous_old = old_light;
                    has_previous_old = true;
                    ++old_offset;
                }
                if (changed_offset < changed_light_indices.size()) {
                    if (local_light_affects_bounds(
                            scene.render_local_lights[changed_light],
                            bounds_[record_index])) {
                        light_indices_.push_back(changed_light);
                    }
                    ++changed_offset;
                }
            }
        }

        const uint32_t light_index_count = saturating_count(
            light_indices_.size() - light_index_begin);
        stats_.max_light_indices_per_record = std::max(
            stats_.max_light_indices_per_record,
            light_index_count);
        light_index_offsets_.push_back(
            saturating_count(light_indices_.size()));
    }
    stats_.light_index_count = saturating_count(light_indices_.size());
    rebuild_chunk_light_indices();
    return true;
}

void AreaRenderScene::refresh_light_indices(const PreviewScene& scene)
{
    ++light_cache_generation_;
    light_index_offsets_.clear();
    light_indices_.clear();
    stats_.local_light_count
        = saturating_count(scene.render_local_lights.size());
    stats_.light_index_count = 0;
    stats_.max_light_indices_per_record = 0;
    rebuild_dynamic_light_indices(scene);

    const size_t record_count = model_indices_.size();

    light_index_offsets_.reserve(record_count + 1u);
    light_index_offsets_.push_back(0);
    for (size_t record_index = 0; record_index < record_count; ++record_index) {
        const size_t light_index_begin = light_indices_.size();
        if (record_index < flags_.size() && record_index < bounds_.size()
            && has_flag(flags_[record_index], AreaRenderScene::RecordFlag::static_candidate)
            && !scene.render_local_lights.empty()) {
            collect_local_light_indices_for_bounds(
                light_indices_, scene.render_local_lights, bounds_[record_index]);
        }

        const size_t light_index_end = light_indices_.size();
        const uint32_t light_index_count = saturating_count(light_index_end - light_index_begin);
        stats_.max_light_indices_per_record = std::max(
            stats_.max_light_indices_per_record,
            light_index_count);
        light_index_offsets_.push_back(saturating_count(light_indices_.size()));
    }
    stats_.light_index_count = saturating_count(light_indices_.size());
    rebuild_chunk_light_indices();
}

std::span<const nw::render::PreparedModelDraw> AreaRenderScene::prepared_model_draws_for_record(
    uint32_t record_index) const noexcept
{
    return nw::render::prepared_model_draws_for_handle_index(prepared_model_draws_, record_index);
}

std::span<const nw::render::PreparedModelSurfaceDraw> AreaRenderScene::prepared_model_surface_draws_for_record(
    uint32_t record_index) const noexcept
{
    if (static_cast<size_t>(record_index) + 1u >= prepared_surface_offsets_.size()) {
        return {};
    }
    const uint32_t begin = prepared_surface_offsets_[record_index];
    const uint32_t end = prepared_surface_offsets_[static_cast<size_t>(record_index) + 1u];
    if (end <= begin || end > prepared_model_surface_draws_.draws.size()) {
        return {};
    }
    return std::span<const nw::render::PreparedModelSurfaceDraw>{
        prepared_model_surface_draws_.draws.data() + begin,
        static_cast<size_t>(end - begin),
    };
}

std::span<const uint32_t> AreaRenderScene::opaque_prepared_surface_indices() const noexcept
{
    return prepared_surface_index_span(prepared_surface_indices_, prepared_surface_pass_offsets_, 0u, 1u);
}

std::span<const uint32_t> AreaRenderScene::cutout_prepared_surface_indices() const noexcept
{
    return prepared_surface_index_span(prepared_surface_indices_, prepared_surface_pass_offsets_, 1u, 2u);
}

std::span<const uint32_t> AreaRenderScene::opaque_cutout_prepared_surface_indices() const noexcept
{
    return prepared_surface_index_span(prepared_surface_indices_, prepared_surface_pass_offsets_, 0u, 2u);
}

std::span<const uint32_t> AreaRenderScene::water_prepared_surface_indices() const noexcept
{
    return prepared_surface_index_span(prepared_surface_indices_, prepared_surface_pass_offsets_, 2u, 3u);
}

std::span<const uint32_t> AreaRenderScene::transparent_prepared_surface_indices() const noexcept
{
    return prepared_surface_index_span(prepared_surface_indices_, prepared_surface_pass_offsets_, 3u, 4u);
}

std::span<const uint32_t> AreaRenderScene::light_indices_for_record(uint32_t record_index) const noexcept
{
    if (static_cast<size_t>(record_index) + 1u >= light_index_offsets_.size()) {
        return {};
    }
    const uint32_t begin = light_index_offsets_[record_index];
    const uint32_t end = light_index_offsets_[static_cast<size_t>(record_index) + 1u];
    if (end <= begin || end > light_indices_.size()) {
        return {};
    }
    return std::span<const uint32_t>{
        light_indices_.data() + begin,
        static_cast<size_t>(end - begin),
    };
}

std::span<const uint32_t> AreaRenderScene::light_indices_for_chunk(uint32_t chunk_id) const noexcept
{
    if (static_cast<size_t>(chunk_id) + 1u >= chunk_light_index_offsets_.size()) {
        return {};
    }
    const uint32_t begin = chunk_light_index_offsets_[chunk_id];
    const uint32_t end = chunk_light_index_offsets_[static_cast<size_t>(chunk_id) + 1u];
    if (end <= begin || end > chunk_light_indices_.size()) {
        return {};
    }
    return std::span<const uint32_t>{
        chunk_light_indices_.data() + begin,
        static_cast<size_t>(end - begin),
    };
}

size_t rebuild_area_visibility_mask(
    const AreaRenderScene& scene,
    const AreaVisibilityMaskOptions& options,
    std::vector<uint8_t>& mask)
{
    const auto& stats = scene.stats();
    const uint32_t width = stats.chunk_width;
    const uint32_t height = stats.chunk_height;
    const uint32_t chunk_count = stats.chunk_count;
    if (options.radius_tiles < 0 || width == 0 || height == 0 || chunk_count != width * height) {
        mask.clear();
        return 0;
    }

    mask.resize(chunk_count);
    std::fill(mask.begin(), mask.end(), uint8_t{0u});

    const int32_t center_x = std::clamp(
        static_cast<int32_t>(std::floor(options.camera_position.x / kAreaRenderTileSize)),
        0,
        static_cast<int32_t>(width) - 1);
    const int32_t center_y = std::clamp(
        static_cast<int32_t>(std::floor(options.camera_position.y / kAreaRenderTileSize)),
        0,
        static_cast<int32_t>(height) - 1);
    const int32_t radius = std::max(options.radius_tiles, 0);
    const int32_t min_x = std::max(center_x - radius, 0);
    const int32_t max_x = std::min(center_x + radius, static_cast<int32_t>(width) - 1);
    const int32_t min_y = std::max(center_y - radius, 0);
    const int32_t max_y = std::min(center_y + radius, static_cast<int32_t>(height) - 1);

    constexpr float kPi = 3.14159265358979323846f;
    const glm::vec2 camera_xy{options.camera_position.x, options.camera_position.y};
    glm::vec2 forward{
        options.camera_target.x - options.camera_position.x,
        options.camera_target.y - options.camera_position.y,
    };
    const float forward_length_squared = glm::dot(forward, forward);
    const bool use_view_cone = options.mode == AreaVisibilityMaskMode::view_cone
        && forward_length_squared > 1.0e-6f;
    if (use_view_cone) {
        forward /= std::sqrt(forward_length_squared);
    }
    const float half_angle = std::clamp(options.half_angle_degrees, 1.0f, 179.0f);
    const float cone_cos = std::cos(half_angle * kPi / 180.0f);
    const float near_keep_distance = kAreaRenderTileSize * 1.5f;
    const float near_keep_distance_squared = near_keep_distance * near_keep_distance;

    size_t visible_count = 0;
    for (int32_t y = min_y; y <= max_y; ++y) {
        for (int32_t x = min_x; x <= max_x; ++x) {
            bool visible = true;
            if (use_view_cone) {
                const glm::vec2 chunk_center{
                    (static_cast<float>(x) + 0.5f) * kAreaRenderTileSize,
                    (static_cast<float>(y) + 0.5f) * kAreaRenderTileSize,
                };
                const glm::vec2 delta = chunk_center - camera_xy;
                const float distance_squared = glm::dot(delta, delta);
                if (distance_squared > near_keep_distance_squared) {
                    visible = glm::dot(delta, forward) >= std::sqrt(distance_squared) * cone_cos;
                }
            }
            if (visible) {
                mask[static_cast<size_t>(y) * width + static_cast<size_t>(x)] = 1u;
                ++visible_count;
            }
        }
    }
    return visible_count;
}

void AreaRenderFrame::clear()
{
    visible_record_indices_.clear();
    visible_chunk_indices_.clear();
    opaque_cutout_record_indices_.clear();
    water_record_indices_.clear();
    transparent_record_indices_.clear();
    shadow_caster_record_indices_.clear();
    visible_dynamic_render_model_instance_handles_.clear();
    visible_light_indices_.clear();
    visible_prepared_surface_indices_.clear();
    visible_prepared_surface_pass_offsets_.fill(0u);
    record_marks_.clear();
    chunk_marks_.clear();
    light_marks_.clear();
    visible_bounds_ = {};
    shadow_caster_bounds_ = {};
    cached_draw_scene_ = nullptr;
    stats_ = {};
    record_mark_generation_ = 1;
    mark_generation_ = 1;
    light_mark_generation_ = 1;
    has_visible_bounds_ = false;
    has_shadow_caster_bounds_ = false;
    filtered_light_indices_valid_ = false;
    filters_cached_draw_records_ = false;
}

void AreaRenderFrame::reserve_for_scene(const AreaRenderScene& scene)
{
    const size_t record_count = scene.model_indices().size();
    visible_record_indices_.reserve(record_count);
    visible_chunk_indices_.reserve(scene.stats().chunk_count);
    opaque_cutout_record_indices_.reserve(record_count);
    water_record_indices_.reserve(record_count);
    transparent_record_indices_.reserve(record_count);
    shadow_caster_record_indices_.reserve(record_count);
    visible_dynamic_render_model_instance_handles_.reserve(record_count);
    visible_light_indices_.reserve(scene.stats().local_light_count);
    const size_t prepared_surface_count = scene.prepared_model_surface_draws().draws.size();
    visible_prepared_surface_indices_.reserve(prepared_surface_count);
    record_marks_.resize(record_count, 0u);
    chunk_marks_.resize(scene.stats().chunk_count, 0u);
    light_marks_.resize(scene.stats().local_light_count, 0u);
}

std::span<const uint32_t> AreaRenderFrame::visible_opaque_prepared_surface_indices() const noexcept
{
    if (cached_draw_scene_) {
        return cached_draw_scene_->opaque_prepared_surface_indices();
    }
    return prepared_surface_index_span(
        visible_prepared_surface_indices_,
        visible_prepared_surface_pass_offsets_,
        0u,
        1u);
}

std::span<const uint32_t> AreaRenderFrame::visible_cutout_prepared_surface_indices() const noexcept
{
    if (cached_draw_scene_) {
        return cached_draw_scene_->cutout_prepared_surface_indices();
    }
    return prepared_surface_index_span(
        visible_prepared_surface_indices_,
        visible_prepared_surface_pass_offsets_,
        1u,
        2u);
}

std::span<const uint32_t> AreaRenderFrame::visible_opaque_cutout_prepared_surface_indices() const noexcept
{
    if (cached_draw_scene_) {
        return cached_draw_scene_->opaque_cutout_prepared_surface_indices();
    }
    return prepared_surface_index_span(
        visible_prepared_surface_indices_,
        visible_prepared_surface_pass_offsets_,
        0u,
        2u);
}

std::span<const uint32_t> AreaRenderFrame::visible_water_prepared_surface_indices() const noexcept
{
    if (cached_draw_scene_) {
        return cached_draw_scene_->water_prepared_surface_indices();
    }
    return prepared_surface_index_span(
        visible_prepared_surface_indices_,
        visible_prepared_surface_pass_offsets_,
        2u,
        3u);
}

std::span<const uint32_t> AreaRenderFrame::visible_transparent_prepared_surface_indices() const noexcept
{
    if (cached_draw_scene_) {
        return cached_draw_scene_->transparent_prepared_surface_indices();
    }
    return prepared_surface_index_span(
        visible_prepared_surface_indices_,
        visible_prepared_surface_pass_offsets_,
        3u,
        4u);
}

void prepare_area_frame(const AreaRenderScene& scene, AreaRenderFrame& frame, const AreaRenderCullContext& cull)
{
    frame.reserve_for_scene(scene);
    frame.visible_record_indices_.clear();
    frame.visible_chunk_indices_.clear();
    frame.opaque_cutout_record_indices_.clear();
    frame.water_record_indices_.clear();
    frame.transparent_record_indices_.clear();
    frame.shadow_caster_record_indices_.clear();
    frame.visible_dynamic_render_model_instance_handles_.clear();
    frame.visible_light_indices_.clear();
    frame.visible_prepared_surface_indices_.clear();
    frame.visible_prepared_surface_pass_offsets_.fill(0u);
    frame.cached_draw_scene_ = nullptr;
    frame.visible_bounds_ = {};
    frame.shadow_caster_bounds_ = {};
    frame.has_visible_bounds_ = false;
    frame.has_shadow_caster_bounds_ = false;
    frame.filtered_light_indices_valid_ = false;
    frame.filters_cached_draw_records_ = false;
    frame.stats_ = {};

    if (frame.record_mark_generation_ == std::numeric_limits<uint32_t>::max()) {
        std::fill(frame.record_marks_.begin(), frame.record_marks_.end(), 0u);
        frame.record_mark_generation_ = 1;
    }
    ++frame.record_mark_generation_;
    if (frame.mark_generation_ == std::numeric_limits<uint32_t>::max()) {
        std::fill(frame.chunk_marks_.begin(), frame.chunk_marks_.end(), 0u);
        frame.mark_generation_ = 1;
    }
    ++frame.mark_generation_;
    if (frame.light_mark_generation_ == std::numeric_limits<uint32_t>::max()) {
        std::fill(frame.light_marks_.begin(), frame.light_marks_.end(), 0u);
        frame.light_mark_generation_ = 1;
    }
    ++frame.light_mark_generation_;

    const auto record_indices = scene.model_indices();
    const auto pass_masks = scene.pass_masks();
    const auto flags = scene.flags();
    const auto chunk_ids = scene.chunk_ids();
    const auto bounds = scene.bounds();
    const std::span<const nw::render::PreparedModelSurfaceDraw> prepared_surfaces{
        scene.prepared_model_surface_draws().draws.data(),
        scene.prepared_model_surface_draws().draws.size()};
    const auto chunk_bounds = scene.chunk_bounds();
    const auto chunk_has_bounds = scene.chunk_has_bounds();
    const uint32_t chunk_count = scene.stats().chunk_count;
    const bool chunk_visibility_enabled = cull.chunk_visibility_enabled
        && cull.visible_chunk_mask.size() >= chunk_count;
    const bool cull_enabled = cull.enabled
        && chunk_count > 0
        && chunk_bounds.size() >= chunk_count
        && chunk_has_bounds.size() >= chunk_count
        && scene.chunk_offsets().size() > chunk_count;
    const Frustum frustum = cull_enabled ? make_frustum(cull.view_projection) : Frustum{};

    const auto record_bounds = [&](uint32_t record_index) -> Bounds {
        if (record_index < bounds.size()) {
            return bounds[record_index];
        }
        return {};
    };

    const auto append_visible_record = [&](uint32_t record_index) {
        if (record_index >= record_indices.size() || record_index >= flags.size() || record_index >= chunk_ids.size()) {
            return;
        }
        if (!has_flag(flags[record_index],
                AreaRenderScene::RecordFlag::render_enabled)
            || has_flag(flags[record_index],
                AreaRenderScene::RecordFlag::preview_suppressed)) {
            return;
        }

        const Bounds current_bounds = record_bounds(record_index);
        frame.visible_record_indices_.push_back(record_index);
        if (record_index < frame.record_marks_.size()) {
            frame.record_marks_[record_index] = frame.record_mark_generation_;
        }
        expand_bounds(frame.visible_bounds_, current_bounds, frame.has_visible_bounds_);
        if (has_flag(flags[record_index], AreaRenderScene::RecordFlag::static_candidate)) {
            ++frame.stats_.visible_static_record_count;
            const auto surfaces = scene.prepared_model_surface_draws_for_record(record_index);
            frame.stats_.visible_prepared_surface_count += saturating_count(surfaces.size());
        } else {
            ++frame.stats_.visible_dynamic_record_count;
        }

        const uint32_t chunk_id = chunk_ids[record_index];
        if (chunk_id < frame.chunk_marks_.size() && frame.chunk_marks_[chunk_id] != frame.mark_generation_) {
            frame.chunk_marks_[chunk_id] = frame.mark_generation_;
            frame.visible_chunk_indices_.push_back(chunk_id);
            ++frame.stats_.visible_chunk_count;
        }
    };

    const auto append_record_if_visible = [&](uint32_t record_index) {
        if (frustum.valid && record_index < bounds.size()
            && !bounds_intersects_frustum(bounds[record_index].min, bounds[record_index].max, frustum)) {
            ++frame.stats_.culled_record_count;
            return;
        }
        append_visible_record(record_index);
    };

    if (cull_enabled && frustum.valid) {
        const auto chunk_offsets = scene.chunk_offsets();
        const auto chunk_record_indices = scene.chunk_record_indices();
        for (uint32_t chunk_id = 0; chunk_id < chunk_count; ++chunk_id) {
            const uint32_t begin = chunk_offsets[chunk_id];
            const uint32_t end = chunk_offsets[static_cast<size_t>(chunk_id) + 1u];
            if (begin >= end || begin >= chunk_record_indices.size()) {
                continue;
            }

            const uint32_t clamped_end = std::min<uint32_t>(end, saturating_count(chunk_record_indices.size()));
            if (chunk_visibility_enabled && cull.visible_chunk_mask[chunk_id] == 0u) {
                ++frame.stats_.culled_chunk_count;
                ++frame.stats_.visibility_culled_chunk_count;
                const uint32_t culled_records = clamped_end - begin;
                frame.stats_.culled_record_count += culled_records;
                frame.stats_.visibility_culled_record_count += culled_records;
                continue;
            }
            if (chunk_has_bounds[chunk_id] != 0u
                && !bounds_intersects_frustum(chunk_bounds[chunk_id].min, chunk_bounds[chunk_id].max, frustum)) {
                ++frame.stats_.culled_chunk_count;
                frame.stats_.culled_record_count += clamped_end - begin;
                continue;
            }

            for (uint32_t offset = begin; offset < clamped_end; ++offset) {
                append_record_if_visible(chunk_record_indices[offset]);
            }
        }

        for (uint32_t record_index = 0; record_index < chunk_ids.size(); ++record_index) {
            const uint32_t chunk_id = chunk_ids[record_index];
            if (chunk_id == kInvalidChunkId || chunk_id >= chunk_count) {
                append_record_if_visible(record_index);
            }
        }
    } else {
        for (uint32_t record_index = 0; record_index < record_indices.size(); ++record_index) {
            append_visible_record(record_index);
        }
    }

    frame.stats_.visible_record_count = saturating_count(frame.visible_record_indices_.size());
    const bool all_static_records_visible
        = scene.stats().disabled_record_count == 0
        && frame.stats_.visible_static_record_count
            == scene.stats().static_record_count;
    const bool filter_cached_draw_records
        = !all_static_records_visible
        && should_use_sorted_area_static_surface_lists(
            frame.stats_.visible_prepared_surface_count,
            saturating_count(prepared_surfaces.size()));
    const bool use_cached_draw_lists
        = all_static_records_visible || filter_cached_draw_records;
    frame.stats_.uses_cached_draw_lists = use_cached_draw_lists;
    if (use_cached_draw_lists) {
        frame.cached_draw_scene_ = &scene;
        frame.filters_cached_draw_records_
            = filter_cached_draw_records;
    }
    const bool use_sorted_visible_surfaces = !use_cached_draw_lists
        && should_use_sorted_area_static_surface_lists(
            frame.stats_.visible_prepared_surface_count,
            saturating_count(prepared_surfaces.size()));

    const bool build_filtered_lights = scene.stats().local_light_count > 0
        && frame.stats_.visible_record_count < scene.stats().record_count;
    if (build_filtered_lights) {
        frame.filtered_light_indices_valid_ = true;
        const auto append_light_index = [&](uint32_t light_index) {
            if (light_index >= frame.light_marks_.size()
                || frame.light_marks_[light_index] == frame.light_mark_generation_) {
                return;
            }
            frame.light_marks_[light_index] = frame.light_mark_generation_;
            frame.visible_light_indices_.push_back(light_index);
        };

        for (const uint32_t chunk_id : frame.visible_chunk_indices_) {
            for (const uint32_t light_index : scene.light_indices_for_chunk(chunk_id)) {
                append_light_index(light_index);
            }
        }

        for (const uint32_t record_index : frame.visible_record_indices_) {
            if (record_index >= chunk_ids.size()) {
                continue;
            }
            const uint32_t chunk_id = chunk_ids[record_index];
            if (chunk_id != kInvalidChunkId && chunk_id < chunk_count) {
                continue;
            }
            for (const uint32_t light_index : scene.light_indices_for_record(record_index)) {
                append_light_index(light_index);
            }
        }
        for (const uint32_t light_index : scene.dynamic_light_indices()) {
            append_light_index(light_index);
        }
        frame.stats_.visible_light_count = saturating_count(frame.visible_light_indices_.size());
    } else {
        frame.stats_.visible_light_count = scene.stats().local_light_count;
    }

    for (const uint32_t record_index : frame.visible_record_indices_) {
        if (record_index >= pass_masks.size() || record_index >= flags.size()) {
            continue;
        }

        const uint8_t pass_mask = pass_masks[record_index];
        append_area_visible_dynamic_render_model_handle(
            frame.visible_dynamic_render_model_instance_handles_,
            scene,
            record_index);
        if (has_opaque_cutout_pass(pass_mask)) {
            frame.opaque_cutout_record_indices_.push_back(record_index);
        }
        if (has_water_pass(pass_mask)) {
            frame.water_record_indices_.push_back(record_index);
        }
        if (has_transparent_pass(pass_mask)) {
            frame.transparent_record_indices_.push_back(record_index);
        }
        if (has_flag(flags[record_index], AreaRenderScene::RecordFlag::shadow_caster)) {
            frame.shadow_caster_record_indices_.push_back(record_index);
            expand_bounds(
                frame.shadow_caster_bounds_,
                record_bounds(record_index),
                frame.has_shadow_caster_bounds_);
        }

        if (use_cached_draw_lists || use_sorted_visible_surfaces
            || !has_flag(flags[record_index], AreaRenderScene::RecordFlag::static_candidate)) {
            continue;
        }
        const auto surfaces = scene.prepared_model_surface_draws_for_record(record_index);
        for (const auto& surface : surfaces) {
            const size_t surface_index = static_cast<size_t>(&surface - prepared_surfaces.data());
            if (surface_index < prepared_surfaces.size()) {
                frame.visible_prepared_surface_indices_.push_back(saturating_count(surface_index));
            }
        }
    }

    if (use_sorted_visible_surfaces) {
        for (const uint32_t surface_index : scene.prepared_surface_indices()) {
            if (surface_index >= prepared_surfaces.size()) {
                continue;
            }
            const uint32_t record_index = prepared_surfaces[surface_index].handle_index;
            if (record_index < frame.record_marks_.size()
                && frame.record_marks_[record_index] == frame.record_mark_generation_) {
                frame.visible_prepared_surface_indices_.push_back(surface_index);
            }
        }
    }
    if (!use_cached_draw_lists) {
        if (!use_sorted_visible_surfaces) {
            sort_prepared_surface_indices(frame.visible_prepared_surface_indices_, prepared_surfaces);
        }
        rebuild_prepared_surface_pass_offsets(
            frame.visible_prepared_surface_pass_offsets_,
            frame.visible_prepared_surface_indices_,
            prepared_surfaces);
    }

    frame.stats_.opaque_cutout_record_count = saturating_count(frame.opaque_cutout_record_indices_.size());
    frame.stats_.water_record_count = saturating_count(frame.water_record_indices_.size());
    frame.stats_.transparent_record_count = saturating_count(frame.transparent_record_indices_.size());
    frame.stats_.shadow_caster_record_count = saturating_count(frame.shadow_caster_record_indices_.size());
}

std::string_view area_render_record_kind_label(nw::ObjectType kind) noexcept
{
    switch (kind) {
    case nw::ObjectType::tile:
        return "tile";
    case nw::ObjectType::creature:
        return "creature";
    case nw::ObjectType::door:
        return "door";
    case nw::ObjectType::item:
        return "item";
    case nw::ObjectType::placeable:
        return "placeable";
    case nw::ObjectType::waypoint:
        return "waypoint";
    case nw::ObjectType::invalid:
        return "unknown";
    default:
        return "unknown";
    }
}

} // namespace nw::render::viewer
