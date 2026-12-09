#include "camera_occlusion.hpp"

#include "area_render_scene.hpp"
#include "preview_scene.hpp"

#include <nw/gfx/gfx.hpp>
#include <nw/render/model.hpp>

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace nw::render::viewer {
namespace {

constexpr float kMinSightlineLength = 0.25f;
constexpr float kRayEpsilon = 1.0e-7f;
constexpr float kFocusGuardDistance = 0.20f;
constexpr float kCameraNearGuardDistance = 0.05f;
constexpr float kMinTransparentOccluderAlpha = 0.2f;
constexpr size_t kSightlineRayCount = 5u;

[[nodiscard]] bool finite_vec3(const glm::vec3& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool finite_ordered_bounds(const nw::render::Bounds& bounds) noexcept
{
    return finite_vec3(bounds.min) && finite_vec3(bounds.max)
        && bounds.min.x <= bounds.max.x
        && bounds.min.y <= bounds.max.y
        && bounds.min.z <= bounds.max.z;
}

[[nodiscard]] bool bounds_overlap(
    const nw::render::Bounds& a,
    const nw::render::Bounds& b) noexcept
{
    return a.min.x <= b.max.x && a.max.x >= b.min.x
        && a.min.y <= b.max.y && a.max.y >= b.min.y
        && a.min.z <= b.max.z && a.max.z >= b.min.z;
}

[[nodiscard]] nw::render::Bounds transform_bounds(
    const nw::render::Bounds& local,
    const glm::mat4& transform) noexcept
{
    if (!finite_ordered_bounds(local)) {
        return {};
    }
    const std::array<glm::vec3, 8> corners{
        glm::vec3{local.min.x, local.min.y, local.min.z},
        glm::vec3{local.max.x, local.min.y, local.min.z},
        glm::vec3{local.min.x, local.max.y, local.min.z},
        glm::vec3{local.max.x, local.max.y, local.min.z},
        glm::vec3{local.min.x, local.min.y, local.max.z},
        glm::vec3{local.max.x, local.min.y, local.max.z},
        glm::vec3{local.min.x, local.max.y, local.max.z},
        glm::vec3{local.max.x, local.max.y, local.max.z},
    };
    nw::render::Bounds result;
    result.min = glm::vec3(transform * glm::vec4(corners[0], 1.0f));
    result.max = result.min;
    for (size_t i = 1u; i < corners.size(); ++i) {
        const glm::vec3 transformed = glm::vec3(transform * glm::vec4(corners[i], 1.0f));
        result.min = glm::min(result.min, transformed);
        result.max = glm::max(result.max, transformed);
    }
    return result;
}

struct SegmentRay {
    glm::vec3 origin{0.0f};
    glm::vec3 direction{0.0f};
    float t_min = 0.0f;
    float t_max = 0.0f;
};

[[nodiscard]] bool ray_bounds_interval(
    const SegmentRay& ray,
    const nw::render::Bounds& bounds,
    float& out_near,
    float& out_far) noexcept
{
    if (!finite_ordered_bounds(bounds)) {
        return false;
    }

    float t_near = ray.t_min;
    float t_far = ray.t_max;
    for (glm::length_t axis = 0; axis < 3; ++axis) {
        const float origin = ray.origin[axis];
        const float direction = ray.direction[axis];
        const float minimum = bounds.min[axis];
        const float maximum = bounds.max[axis];
        if (std::abs(direction) <= 1.0e-8f) {
            if (origin < minimum || origin > maximum) {
                return false;
            }
            continue;
        }
        const float inv = 1.0f / direction;
        float t0 = (minimum - origin) * inv;
        float t1 = (maximum - origin) * inv;
        if (t0 > t1) {
            std::swap(t0, t1);
        }
        t_near = std::max(t_near, t0);
        t_far = std::min(t_far, t1);
        if (t_far < t_near) {
            return false;
        }
    }
    out_near = t_near;
    out_far = t_far;
    return true;
}

[[nodiscard]] bool ray_triangle_hit(
    const glm::vec3& origin,
    const glm::vec3& direction,
    float t_min,
    float t_max,
    const glm::vec3& v0,
    const glm::vec3& v1,
    const glm::vec3& v2,
    float& out_t) noexcept
{
    const glm::vec3 edge0 = v1 - v0;
    const glm::vec3 edge1 = v2 - v0;
    const glm::vec3 pvec = glm::cross(direction, edge1);
    const float det = glm::dot(edge0, pvec);
    if (!std::isfinite(det) || std::abs(det) <= kRayEpsilon) {
        return false;
    }
    const float inv_det = 1.0f / det;
    const glm::vec3 tvec = origin - v0;
    const float u = glm::dot(tvec, pvec) * inv_det;
    if (!std::isfinite(u) || u < 0.0f || u > 1.0f) {
        return false;
    }
    const glm::vec3 qvec = glm::cross(tvec, edge0);
    const float v = glm::dot(direction, qvec) * inv_det;
    if (!std::isfinite(v) || v < 0.0f || u + v > 1.0f) {
        return false;
    }
    const float t = glm::dot(edge1, qvec) * inv_det;
    if (!std::isfinite(t) || t < t_min || t > t_max) {
        return false;
    }
    out_t = t;
    return true;
}

[[nodiscard]] bool valid_records_layout(const AreaRenderScene& records) noexcept
{
    const size_t count = records.bounds().size();
    return count <= std::numeric_limits<uint32_t>::max()
        && records.flags().size() == count
        && records.kinds().size() == count
        && records.object_handles().size() == count
        && records.model_indices().size() == count
        && records.model_instance_handles().size() == count;
}

[[nodiscard]] nw::render::Bounds primitive_world_bounds(
    const nw::render::Primitive& primitive,
    const glm::mat4& world) noexcept
{
    // Primitive::bounds is already stored in model-root bind space (with
    // primitive.transform applied). Multiply by world * inverse_mesh_transform
    // so primitive.transform is never applied twice.
    return transform_bounds(primitive.bounds, world * primitive.inverse_mesh_transform);
}

[[nodiscard]] bool record_is_occluder_candidate(
    uint8_t flags,
    nw::ObjectType kind,
    nw::ObjectHandle object,
    nw::ObjectHandle ignored_object) noexcept
{
    if ((flags & AreaRenderScene::RecordFlag::render_enabled) == 0u
        || (flags & AreaRenderScene::RecordFlag::preview_suppressed) != 0u) {
        return false;
    }
    if (kind != nw::ObjectType::tile
        && kind != nw::ObjectType::placeable
        && kind != nw::ObjectType::door) {
        return false;
    }
    if (ignored_object != nw::ObjectHandle{} && object == ignored_object) {
        return false;
    }
    return true;
}

[[nodiscard]] bool valid_occlusion_query(const CameraOcclusionQuery& query) noexcept
{
    return finite_vec3(query.camera_position)
        && finite_vec3(query.focus_position)
        && std::isfinite(query.floor_cutoff_z)
        && std::isfinite(query.probe_radius)
        && query.probe_radius >= 0.0f
        && query.probe_radius <= 8.0f;
}

void build_sightline_bundle(
    const CameraOcclusionQuery& query,
    std::array<SegmentRay, kSightlineRayCount>& rays,
    uint32_t& ray_count,
    nw::render::Bounds& bundle_bounds) noexcept
{
    ray_count = 0u;
    const glm::vec3 delta = query.focus_position - query.camera_position;
    const float dist = glm::length(delta);
    if (!std::isfinite(dist) || dist <= kMinSightlineLength) {
        return;
    }

    const glm::vec3 forward = delta / dist;
    glm::vec3 right = glm::cross(forward, glm::vec3{0.0f, 0.0f, 1.0f});
    const float right_len_sq = glm::dot(right, right);
    if (right_len_sq <= 1.0e-6f) {
        right = glm::vec3{1.0f, 0.0f, 0.0f};
    } else {
        right /= std::sqrt(right_len_sq);
    }
    const glm::vec3 up = glm::normalize(glm::cross(right, forward));

    const float r = query.probe_radius;
    const std::array<glm::vec3, kSightlineRayCount> target_offsets{
        glm::vec3{0.0f},
        right * r,
        -right * r,
        up * r,
        -up * (r * 0.5f),
    };

    bundle_bounds.min = query.camera_position;
    bundle_bounds.max = query.camera_position;

    const uint32_t count = r > 1.0e-4f ? static_cast<uint32_t>(kSightlineRayCount) : 1u;
    for (uint32_t i = 0u; i < count; ++i) {
        const glm::vec3 target = query.focus_position + target_offsets[i];
        const glm::vec3 ray_delta = target - query.camera_position;
        const float ray_len = glm::length(ray_delta);
        if (!std::isfinite(ray_len) || ray_len <= kMinSightlineLength) {
            continue;
        }
        const float t_max = std::max(ray_len - kFocusGuardDistance, kCameraNearGuardDistance);
        if (t_max <= kCameraNearGuardDistance) {
            continue;
        }
        rays[ray_count++] = SegmentRay{
            .origin = query.camera_position,
            .direction = ray_delta / ray_len,
            .t_min = kCameraNearGuardDistance,
            .t_max = t_max,
        };
        bundle_bounds.min = glm::min(bundle_bounds.min, target);
        bundle_bounds.max = glm::max(bundle_bounds.max, target);
    }
}

template <typename Index>
[[nodiscard]] bool indexed_triangles_block_sightline(
    const std::array<SegmentRay, kSightlineRayCount>& local_rays,
    uint32_t ray_count,
    const nw::render::Vertex* vertices,
    uint32_t vertex_count,
    const Index* indices,
    uint32_t index_count,
    const glm::mat4& world,
    float floor_cutoff_z) noexcept
{
    const uint32_t tri_indices = index_count - (index_count % 3u);
    for (uint32_t offset = 0u; offset < tri_indices; offset += 3u) {
        const uint32_t i0 = static_cast<uint32_t>(indices[offset]);
        const uint32_t i1 = static_cast<uint32_t>(indices[offset + 1u]);
        const uint32_t i2 = static_cast<uint32_t>(indices[offset + 2u]);
        if (i0 >= vertex_count || i1 >= vertex_count || i2 >= vertex_count) {
            continue;
        }
        const glm::vec3& v0 = vertices[i0].position;
        const glm::vec3& v1 = vertices[i1].position;
        const glm::vec3& v2 = vertices[i2].position;
        for (uint32_t r = 0u; r < ray_count; ++r) {
            float t_hit = 0.0f;
            if (!ray_triangle_hit(local_rays[r].origin, local_rays[r].direction,
                    local_rays[r].t_min, local_rays[r].t_max, v0, v1, v2, t_hit)) {
                continue;
            }
            const glm::vec3 local_hit = local_rays[r].origin + local_rays[r].direction * t_hit;
            const float world_hit_z = world[0][2] * local_hit.x
                + world[1][2] * local_hit.y
                + world[2][2] * local_hit.z
                + world[3][2];
            if (std::isfinite(world_hit_z) && world_hit_z > floor_cutoff_z) {
                return true;
            }
        }
    }
    return false;
}

[[nodiscard]] bool record_blocks_sightline(
    const std::array<SegmentRay, kSightlineRayCount>& world_rays,
    uint32_t ray_count,
    uint32_t model_index,
    nw::render::ModelInstanceHandle instance_handle,
    const PreviewScene& scene,
    float floor_cutoff_z) noexcept
{
    if (model_index >= scene.static_models.size() || !scene.static_models[model_index]) {
        return false;
    }
    const auto* instance = scene.model_instances.get(instance_handle);
    if (!instance || instance->render_model_index != model_index) {
        return false;
    }

    const auto& model = *scene.static_models[model_index];
    for (const auto& primitive : model.primitives) {
        if (primitive.skinned) {
            continue;
        }
        if (primitive.material < model.materials.size()) {
            const auto& mat = model.materials[primitive.material];
            if (mat.alpha_mode == nw::render::MaterialMode::water
                || (mat.alpha_mode == nw::render::MaterialMode::transparent
                    && mat.albedo.a < kMinTransparentOccluderAlpha)) {
                continue;
            }
        }

        const glm::mat4 world = nw::render::model_instance_primitive_world_transform(
            instance, instance->root_transform, primitive);
        const nw::render::Bounds prim_bounds = primitive_world_bounds(primitive, world);
        if (!finite_ordered_bounds(prim_bounds) || prim_bounds.max.z <= floor_cutoff_z) {
            continue;
        }

        bool any_ray_hits_bounds = false;
        bool aabb_hit_above_floor = false;
        for (uint32_t r = 0u; r < ray_count; ++r) {
            float t_near = 0.0f;
            float t_far = 0.0f;
            if (ray_bounds_interval(world_rays[r], prim_bounds, t_near, t_far)) {
                any_ray_hits_bounds = true;
                const float z0 = world_rays[r].origin.z + world_rays[r].direction.z * t_near;
                const float z1 = world_rays[r].origin.z + world_rays[r].direction.z * t_far;
                if (std::max(z0, z1) > floor_cutoff_z) {
                    aabb_hit_above_floor = true;
                }
            }
        }
        if (!any_ray_hits_bounds) {
            continue;
        }

        if (!primitive.vertices.valid() || !primitive.indices.valid()
            || primitive.vertex_count == 0u || primitive.index_count < 3u) {
            if (aabb_hit_above_floor) {
                return true;
            }
            continue;
        }

        const float det = glm::determinant(glm::mat3{world});
        if (!std::isfinite(det) || std::abs(det) <= 1.0e-10f) {
            continue;
        }
        const glm::mat4 inv_world = glm::inverse(world);
        std::array<SegmentRay, kSightlineRayCount> local_rays{};
        for (uint32_t r = 0u; r < ray_count; ++r) {
            local_rays[r] = SegmentRay{
                .origin = glm::vec3(inv_world * glm::vec4(world_rays[r].origin, 1.0f)),
                .direction = glm::vec3(inv_world * glm::vec4(world_rays[r].direction, 0.0f)),
                .t_min = world_rays[r].t_min,
                .t_max = world_rays[r].t_max,
            };
        }

        const auto* vertices = static_cast<const nw::render::Vertex*>(nw::gfx::map_buffer(primitive.vertices));
        const auto* indices = nw::gfx::map_buffer(primitive.indices);
        bool blocked = false;
        if (vertices && indices) {
            if (primitive.index_stride == sizeof(uint16_t)) {
                blocked = indexed_triangles_block_sightline(
                    local_rays, ray_count, vertices, primitive.vertex_count,
                    static_cast<const uint16_t*>(indices), primitive.index_count,
                    world, floor_cutoff_z);
            } else if (primitive.index_stride == sizeof(uint32_t)) {
                blocked = indexed_triangles_block_sightline(
                    local_rays, ray_count, vertices, primitive.vertex_count,
                    static_cast<const uint32_t*>(indices), primitive.index_count,
                    world, floor_cutoff_z);
            }
        }
        if (vertices) {
            nw::gfx::unmap_buffer(primitive.vertices);
        }
        if (indices) {
            nw::gfx::unmap_buffer(primitive.indices);
        }
        if (blocked) {
            return true;
        }
    }
    return false;
}

} // namespace

bool evaluate_area_camera_occlusion_queries(
    std::span<const CameraOcclusionQuery> queries,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    std::span<CameraOcclusionQueryResult> out_results) noexcept
{
    if (queries.size() != out_results.size() || !valid_records_layout(records)) {
        std::fill(out_results.begin(), out_results.end(), CameraOcclusionQueryResult{});
        return false;
    }

    std::fill(out_results.begin(), out_results.end(), CameraOcclusionQueryResult{});

    const auto bounds = records.bounds();
    const auto flags = records.flags();
    const auto kinds = records.kinds();
    const auto objects = records.object_handles();
    const auto model_indices = records.model_indices();
    const auto instance_handles = records.model_instance_handles();
    const size_t record_count = bounds.size();

    for (size_t q = 0u; q < queries.size(); ++q) {
        const auto& query = queries[q];
        auto& result = out_results[q];
        if (!valid_occlusion_query(query)) {
            continue;
        }
        result.valid = true;

        std::array<SegmentRay, kSightlineRayCount> rays{};
        uint32_t ray_count = 0u;
        nw::render::Bounds bundle_bounds{};
        build_sightline_bundle(query, rays, ray_count, bundle_bounds);
        if (ray_count == 0u) {
            continue;
        }

        for (size_t r = 0u; r < record_count; ++r) {
            if (!record_is_occluder_candidate(flags[r], kinds[r], objects[r], query.ignored_object)) {
                continue;
            }
            ++result.tested_record_count;
            if (!finite_ordered_bounds(bounds[r])
                || bounds[r].max.z <= query.floor_cutoff_z
                || !bounds_overlap(bounds[r], bundle_bounds)) {
                continue;
            }

            bool hits_record_bounds = false;
            for (uint32_t ray_i = 0u; ray_i < ray_count; ++ray_i) {
                float t_near = 0.0f;
                float t_far = 0.0f;
                if (ray_bounds_interval(rays[ray_i], bounds[r], t_near, t_far)) {
                    hits_record_bounds = true;
                    break;
                }
            }
            if (!hits_record_bounds) {
                continue;
            }
            ++result.bounds_hit_record_count;

            if (record_blocks_sightline(rays, ray_count, model_indices[r],
                    instance_handles[r], scene, query.floor_cutoff_z)) {
                result.occluded = true;
                break;
            }
        }
    }

    return true;
}

nw::render::SceneCameraOcclusion update_area_camera_occlusion_frame(
    AreaCameraOcclusionFrame& frame,
    const CameraOcclusionConfig& config,
    const glm::vec3& camera_position,
    const AreaRenderScene& records,
    const PreviewScene& scene) noexcept
{
    if (!config.enabled || !valid_records_layout(records)
        || !finite_vec3(camera_position) || !finite_vec3(config.focus_position)
        || !std::isfinite(config.floor_cutoff_z)) {
        frame.clear();
        return {};
    }

    const CameraOcclusionQuery query{
        .camera_position = camera_position,
        .focus_position = config.focus_position,
        .floor_cutoff_z = config.floor_cutoff_z,
        .probe_radius = config.probe_radius,
        .ignored_object = config.ignored_object,
    };
    CameraOcclusionQueryResult query_result{};
    if (!evaluate_area_camera_occlusion_queries(
            std::span{&query, 1u}, records, scene, std::span{&query_result, 1u})) {
        frame.clear();
        return {};
    }

    frame.occluded = query_result.occluded;
    frame.active = true;

    return nw::render::SceneCameraOcclusion{
        .enabled = true,
        .focus_position = config.focus_position,
        .floor_cutoff_z = config.floor_cutoff_z,
    };
}

} // namespace nw::render::viewer
