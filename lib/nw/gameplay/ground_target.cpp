#include "ground_target.hpp"

#include <glm/geometric.hpp>
#include <glm/gtx/intersect.hpp>

#include <algorithm>
#include <cmath>

namespace nw::gameplay {
namespace {

thread_local const ScopedGroundQuery::Lookup* active_ground_query = nullptr;
constexpr float epsilon = 1e-5f;
constexpr float floor_tolerance = 0.45f;

bool finite(glm::vec3 v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

float cross_xy(glm::vec3 a, glm::vec3 b)
{
    return a.x * b.y - a.y * b.x;
}

// Barycentric weights vary linearly along the projected ray. Their zero
// crossings give the interval inside this triangle, including either winding.
bool floor_interval(const GroundPatch::Face& face, glm::vec3 origin, glm::vec3 delta,
    GroundPatch::Interval& out)
{
    const auto u = face.b - face.a;
    const auto v = face.c - face.a;
    const float det = cross_xy(u, v);
    if (std::abs(det) < epsilon) { return false; }
    const float b = cross_xy(origin - face.a, v) / det;
    const float c = cross_xy(u, origin - face.a) / det;
    const float db = cross_xy(delta, v) / det;
    const float dc = cross_xy(u, delta) / det;
    float lo = 0.f, hi = 1.f;
    const auto clip = [&](float w, float d) {
        if (std::abs(d) < epsilon) { return w >= -epsilon; }
        if (d > 0.f) {
            lo = std::max(lo, -w / d);
        } else {
            hi = std::min(hi, -w / d);
        }
        return lo <= hi + epsilon;
    };
    if (!clip(b, db) || !clip(c, dc) || !clip(1.f - b - c, -db - dc)) { return false; }
    const float z = face.a.z + b * u.z + c * v.z;
    const float dz = db * u.z + dc * v.z;
    out = {lo, hi, z, dz};
    return true;
}
} // namespace

ScopedGroundQuery::ScopedGroundQuery(const Lookup& lookup)
    : previous_(active_ground_query)
{
    active_ground_query = &lookup;
}

ScopedGroundQuery::~ScopedGroundQuery() { active_ground_query = previous_; }

GroundMesh ScopedGroundQuery::mesh(ObjectHandle area)
{
    return active_ground_query ? (*active_ground_query)(area) : GroundMesh{};
}

bool prepare_ground_patch(GroundMesh mesh, glm::vec3 center, float radius, GroundPatch& patch)
{
    patch.faces.clear();
    patch.center = center;
    patch.radius = 0;
    if (!finite(center) || !(radius > 0.f && radius <= 100.f)
        || mesh.indices.size() != mesh.material.size() * 3
        || mesh.obstacle_indices.size() != mesh.obstacle_material.size() * 3
        || mesh.obstacle_owner.size() != mesh.obstacle_material.size()) { return false; }
    const auto low = center - glm::vec3{radius};
    const auto high = center + glm::vec3{radius};
    float best = floor_tolerance;
    const auto append = [&](std::span<const glm::vec3> vertices, std::span<const uint32_t> indices,
                            std::span<const uint32_t> materials, bool obstacle) {
        for (size_t i = 0; i < materials.size(); ++i) {
            const auto mat = materials[i];
            const bool floor = mat < mesh.walkable.size() && mesh.walkable[mat];
            if (obstacle) {
                const auto owner = mesh.obstacle_owner[i];
                if (owner >= mesh.active.size()) { return false; }
                if (!mesh.active[owner] || floor) { continue; }
            }
            const auto a = indices[i * 3], b = indices[i * 3 + 1], c = indices[i * 3 + 2];
            if (std::max({a, b, c}) >= vertices.size()) { return false; }
            const GroundPatch::Face f{vertices[a], vertices[b], vertices[c], floor, obstacle};
            if (std::max({f.a.x, f.b.x, f.c.x}) < low.x || std::min({f.a.x, f.b.x, f.c.x}) > high.x
                || std::max({f.a.y, f.b.y, f.c.y}) < low.y || std::min({f.a.y, f.b.y, f.c.y}) > high.y
                || !finite(f.a) || !finite(f.b) || !finite(f.c)) { continue; }
            patch.faces.push_back(f);
            GroundPatch::Interval span;
            if (floor && floor_interval(f, center, {}, span) && std::abs(center.z - span.z0) <= best) {
                best = std::abs(center.z - span.z0);
                patch.center.z = span.z0;
                patch.radius = radius;
            }
        }
        return true;
    };
    if (!append(mesh.vertices, mesh.indices, mesh.material, false) || !patch.radius
        || !append(mesh.obstacle_vertices, mesh.obstacle_indices, mesh.obstacle_material, true)) {
        patch.faces.clear();
        patch.radius = 0.f;
        return false;
    }
    return true;
}

bool prepare_ground_aim(GroundMesh mesh, glm::vec3 center, glm::vec3 caster, float radius, GroundPatch& patch)
{
    if (!finite(caster) || !(radius > 0.f && radius <= 100.f)) { return false; }
    const float reach = glm::distance(caster, center);
    if (!prepare_ground_patch(mesh, center, std::max(radius, reach), patch)) { return false; }
    GroundRay ray{caster};
    trace_ground_rays(patch, {&ray, 1});
    return ray.reached;
}

void trace_ground_rays(GroundPatch& patch, std::span<GroundRay> rays)
{
    for (auto& ray : rays) {
        const auto origin = patch.center;
        const auto delta = ray.end - origin;
        ray = {origin};
        if (!finite(delta) || patch.radius <= 0.f) { continue; }
        const float length = glm::length(glm::vec2{delta});
        float limit = length > patch.radius ? patch.radius / length : 1.f;
        patch.spans.clear();
        for (const auto& face : patch.faces) {
            if (face.floor) {
                GroundPatch::Interval interval;
                if (floor_interval(face, origin, delta, interval)) { patch.spans.push_back(interval); }
            } else {
                // A flat PWK/DWK cutout has no vertical face. Clip to its
                // entry on this floor, preserving openings and other levels.
                GroundPatch::Interval span;
                if (face.footprint && floor_interval(face, origin, delta, span)
                    && std::abs(span.z0 + span.start * span.z1 - (origin.z + span.start * delta.z)) <= floor_tolerance) {
                    limit = std::min(limit, span.start);
                }
                float t;
                glm::vec2 uv;
                if (glm::intersectRayTriangle(origin + glm::vec3{0, 0, 0.75f}, delta, face.a, face.b, face.c, uv, t) && t > epsilon) { limit = std::min(limit, t); }
            }
        }
        std::ranges::sort(patch.spans, {}, &GroundPatch::Interval::start);
        float reached = 0.f;
        for (const auto& span : patch.spans) {
            if (span.start > reached + epsilon || reached >= limit) { break; }
            if (span.end <= reached || std::abs(span.z0 + reached * span.z1 - ray.end.z) > floor_tolerance) { continue; }
            reached = std::min(limit, span.end);
            ray.end = origin + delta * reached;
            ray.end.z = span.z0 + reached * span.z1;
        }
        ray.reached = reached >= 1.f - epsilon && std::abs(ray.end.z - (origin.z + delta.z)) <= floor_tolerance;
    }
}
} // namespace nw::gameplay
