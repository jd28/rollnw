#include "PhysicsNwnGeometry.hpp"

#include <algorithm>
#include <cmath>

namespace nw::physics {
namespace {

[[nodiscard]] bool is_finite(float v) noexcept
{
    return std::isfinite(v);
}

[[nodiscard]] bool is_finite(const glm::vec3& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

} // namespace

void NwnAreaPhysicsHulls::clear()
{
    terrain_vertices.clear();
    terrain_indices.clear();
    structural_wall_vertices.clear();
    structural_wall_indices.clear();
    obstacles.clear();
}

void NwnAreaPhysicsHandles::clear()
{
    terrain_shape = {};
    terrain_body = {};
    structural_wall_shape = {};
    structural_wall_body = {};
    obstacle_shapes.clear();
    obstacle_bodies.clear();
    obstacle_states.clear();
}

NwnPhysicsHullStats build_nwn_area_physics_hulls(
    const nav::NavGeometry& tile_geometry,
    std::span<const uint8_t> surface_walkable,
    const nav::NavObjectObstacleSnapshot* obstacles,
    const NwnPhysicsHullConfig& config,
    NwnAreaPhysicsHulls& output,
    std::span<const uint8_t> surface_obscuring,
    std::span<const float> tile_max_z)
{
    output.clear();
    NwnPhysicsHullStats stats{};

    if (!tile_geometry.valid()
        || !is_finite(config.structural_wall_height)
        || !(config.structural_wall_height > 0.0f)
        || !is_finite(config.min_boundary_edge_length)
        || config.min_boundary_edge_length < 0.0f
        || (obstacles && !obstacles->geometry.valid())) {
        stats.status = PhysicsStatus::rejected;
        return stats;
    }

    const size_t tri_count = tile_geometry.triangle_count();
    output.terrain_vertices.reserve(tile_geometry.vertices.size());
    for (const auto& v : tile_geometry.vertices) {
        if (!is_finite(v)) {
            output.clear();
            stats.status = PhysicsStatus::rejected;
            return stats;
        }
        output.terrain_vertices.push_back(v);
    }

    const bool use_obscuring_surfaces = !surface_obscuring.empty();
    const size_t boundary_count = config.extrude_boundaries ? tri_count : 0u;
    Vector<uint8_t> tri_walkable(boundary_count, 0u);
    Vector<uint8_t> tri_obscuring(boundary_count, 0u);
    output.terrain_indices.reserve(tile_geometry.indices.size());
    for (size_t t = 0; t < tri_count; ++t) {
        const uint32_t i0 = tile_geometry.indices[t * 3u + 0u];
        const uint32_t i1 = tile_geometry.indices[t * 3u + 1u];
        const uint32_t i2 = tile_geometry.indices[t * 3u + 2u];
        if (i0 >= tile_geometry.vertices.size()
            || i1 >= tile_geometry.vertices.size()
            || i2 >= tile_geometry.vertices.size()
            || i0 == i1 || i1 == i2 || i2 == i0) {
            ++stats.rejected_triangle_count;
            continue;
        }
        const uint32_t surface_id = tile_geometry.surface[t];
        if (config.extrude_boundaries && surface_id < surface_walkable.size() && surface_walkable[surface_id] != 0u) {
            tri_walkable[t] = 1u;
        }
        const bool is_obscuring = use_obscuring_surfaces
            && surface_id < surface_obscuring.size()
            && surface_obscuring[surface_id] != 0u;
        if (is_obscuring) {
            if (config.extrude_boundaries) { tri_obscuring[t] = 1u; }
            if (config.include_obscuring_surfaces) {
                const uint32_t base = static_cast<uint32_t>(output.structural_wall_vertices.size());
                output.structural_wall_vertices.push_back(tile_geometry.vertices[i0]);
                output.structural_wall_vertices.push_back(tile_geometry.vertices[i1]);
                output.structural_wall_vertices.push_back(tile_geometry.vertices[i2]);
                output.structural_wall_indices.push_back(base + 0u);
                output.structural_wall_indices.push_back(base + 1u);
                output.structural_wall_indices.push_back(base + 2u);
                ++stats.obscuring_triangle_count;
                ++stats.structural_wall_triangle_count;
                if (config.double_sided_walls) {
                    output.structural_wall_indices.push_back(base + 0u);
                    output.structural_wall_indices.push_back(base + 2u);
                    output.structural_wall_indices.push_back(base + 1u);
                    ++stats.obscuring_triangle_count;
                    ++stats.structural_wall_triangle_count;
                }
            }
            continue;
        }

        output.terrain_indices.push_back(i0);
        output.terrain_indices.push_back(i1);
        output.terrain_indices.push_back(i2);
        ++stats.terrain_triangle_count;
    }

    // Extrude vertical structural wall quads along structural perimeter edges:
    // - With surface_obscuring: non-obscuring edges bordering Obscuring surfaces
    //   (buildings/room walls) plus walkable edges bordering area void.
    // - Without surface_obscuring: walkable edges bordering non-walkable or void.
    const float min_edge_sq = config.min_boundary_edge_length * config.min_boundary_edge_length;
    for (size_t t = 0; t < boundary_count; ++t) {
        if (use_obscuring_surfaces) {
            if (tri_obscuring[t] != 0u) continue;
        } else {
            if (tri_walkable[t] == 0u) continue;
        }
        for (size_t e = 0; e < 3u; ++e) {
            const size_t edge_slot = t * 3u + e;
            const int32_t adj = (edge_slot < tile_geometry.adjacency.size())
                ? tile_geometry.adjacency[edge_slot]
                : -1;
            bool should_extrude = false;
            if (use_obscuring_surfaces) {
                if (adj >= 0 && static_cast<size_t>(adj) < tri_count) {
                    should_extrude = tri_obscuring[static_cast<size_t>(adj)] != 0u;
                } else {
                    should_extrude = config.extrude_void_boundaries && tri_walkable[t] != 0u;
                }
            } else {
                const bool neighbor_walkable = adj >= 0
                    && static_cast<size_t>(adj) < tri_count
                    && tri_walkable[static_cast<size_t>(adj)] != 0u;
                should_extrude = !neighbor_walkable
                    && (adj >= 0 || config.extrude_void_boundaries);
            }
            if (!should_extrude) continue;

            const uint32_t idx0 = tile_geometry.indices[t * 3u + e];
            const uint32_t idx1 = tile_geometry.indices[t * 3u + ((e + 1u) % 3u)];
            if (idx0 >= tile_geometry.vertices.size() || idx1 >= tile_geometry.vertices.size()) {
                continue;
            }
            const glm::vec3& v0 = tile_geometry.vertices[idx0];
            const glm::vec3& v1 = tile_geometry.vertices[idx1];
            const float dx = v1.x - v0.x;
            const float dy = v1.y - v0.y;
            if (dx * dx + dy * dy < min_edge_sq) continue;

            float top_z = std::max(v0.z, v1.z) + config.structural_wall_height;
            if (!tile_max_z.empty()) {
                const auto apply_tile_top = [&](size_t tri_idx) {
                    if (tri_idx < tile_geometry.owner.size()) {
                        const uint32_t owner_tile = tile_geometry.owner[tri_idx];
                        if (owner_tile < tile_max_z.size()
                            && is_finite(tile_max_z[owner_tile])
                            && tile_max_z[owner_tile] > -1.0e8f) {
                            top_z = std::max(top_z, tile_max_z[owner_tile] + 1.0f);
                        }
                    }
                };
                apply_tile_top(t);
                if (adj >= 0 && static_cast<size_t>(adj) < tri_count) {
                    apply_tile_top(static_cast<size_t>(adj));
                }
            }

            const uint32_t base = static_cast<uint32_t>(output.structural_wall_vertices.size());
            output.structural_wall_vertices.push_back(v0);
            output.structural_wall_vertices.push_back(v1);
            output.structural_wall_vertices.push_back({v1.x, v1.y, top_z});
            output.structural_wall_vertices.push_back({v0.x, v0.y, top_z});

            output.structural_wall_indices.push_back(base + 0u);
            output.structural_wall_indices.push_back(base + 1u);
            output.structural_wall_indices.push_back(base + 2u);
            output.structural_wall_indices.push_back(base + 0u);
            output.structural_wall_indices.push_back(base + 2u);
            output.structural_wall_indices.push_back(base + 3u);
            stats.structural_wall_triangle_count += 2u;

            if (config.double_sided_walls) {
                output.structural_wall_indices.push_back(base + 0u);
                output.structural_wall_indices.push_back(base + 2u);
                output.structural_wall_indices.push_back(base + 1u);
                output.structural_wall_indices.push_back(base + 0u);
                output.structural_wall_indices.push_back(base + 3u);
                output.structural_wall_indices.push_back(base + 2u);
                stats.structural_wall_triangle_count += 2u;
            }
            ++stats.boundary_edge_count;
        }
    }

    if (obstacles && obstacles->geometry.triangle_count() > 0u) {
        const auto& g = obstacles->geometry;
        for (const auto& v : g.vertices) {
            if (!is_finite(v)) {
                output.clear();
                stats.status = PhysicsStatus::rejected;
                return stats;
            }
        }

        uint32_t max_state = 0u;
        for (uint32_t owner : g.owner) {
            max_state = std::max(max_state, owner + 1u);
        }
        Vector<NwnObstacleHull> buckets(max_state);
        for (uint32_t s = 0; s < max_state; ++s) {
            buckets[s].obstacle_state = s;
            buckets[s].initially_active = s < obstacles->active.size() && obstacles->active[s] != 0u;
        }

        const size_t obs_tris = g.triangle_count();
        for (size_t t = 0; t < obs_tris; ++t) {
            const uint32_t owner = g.owner[t];
            if (owner >= buckets.size()) continue;
            const uint32_t i0 = g.indices[t * 3u + 0u];
            const uint32_t i1 = g.indices[t * 3u + 1u];
            const uint32_t i2 = g.indices[t * 3u + 2u];
            if (i0 >= g.vertices.size()
                || i1 >= g.vertices.size()
                || i2 >= g.vertices.size()
                || i0 == i1 || i1 == i2 || i2 == i0) {
                ++stats.rejected_triangle_count;
                continue;
            }
            auto& hull = buckets[owner];
            hull.layer = (g.kind[t] == nav::NavGeometryKind::door_dwk)
                ? PhysicsLayer::door
                : PhysicsLayer::placeable;
            const uint32_t base = static_cast<uint32_t>(hull.vertices.size());
            hull.vertices.push_back(g.vertices[i0]);
            hull.vertices.push_back(g.vertices[i1]);
            hull.vertices.push_back(g.vertices[i2]);
            hull.indices.push_back(base + 0u);
            hull.indices.push_back(base + 1u);
            hull.indices.push_back(base + 2u);
        }

        for (auto& hull : buckets) {
            if (hull.indices.empty()) continue;
            glm::vec3 sum{0.0f};
            for (const auto& v : hull.vertices) {
                sum += v;
            }
            const float inv = 1.0f / static_cast<float>(hull.vertices.size());
            hull.origin = sum * inv;
            for (auto& v : hull.vertices) {
                v -= hull.origin;
            }
            stats.obstacle_triangle_count += hull.indices.size() / 3u;
            ++stats.obstacle_count;
            output.obstacles.push_back(std::move(hull));
        }
    }

    stats.status = PhysicsStatus::ok;
    return stats;
}

PhysicsStatus populate_nwn_area_physics_world(
    PhysicsWorldState& world,
    const NwnAreaPhysicsHulls& hulls,
    NwnAreaPhysicsHandles& handles)
{
    handles.clear();
    if (!world.valid()) {
        return PhysicsStatus::rejected;
    }

    Vector<PhysicsMeshShapeInput> mesh_inputs;
    enum class MeshSlotKind : uint8_t { terrain,
        structural_wall,
        obstacle };
    struct MeshSlotMeta {
        MeshSlotKind kind;
        size_t obstacle_index = 0;
    };
    Vector<MeshSlotMeta> metas;

    mesh_inputs.reserve(hulls.obstacles.size() + 2u);
    metas.reserve(hulls.obstacles.size() + 2u);

    if (!hulls.terrain_indices.empty()) {
        mesh_inputs.push_back({
            .vertices = hulls.terrain_vertices,
            .indices = hulls.terrain_indices,
            .weld_vertices = true,
            .weld_tolerance = 0.001f,
        });
        metas.push_back({.kind = MeshSlotKind::terrain});
    }
    if (!hulls.structural_wall_indices.empty()) {
        mesh_inputs.push_back({
            .vertices = hulls.structural_wall_vertices,
            .indices = hulls.structural_wall_indices,
            .weld_vertices = true,
            .weld_tolerance = 0.001f,
        });
        metas.push_back({.kind = MeshSlotKind::structural_wall});
    }
    for (size_t i = 0; i < hulls.obstacles.size(); ++i) {
        if (hulls.obstacles[i].indices.empty()) continue;
        mesh_inputs.push_back({
            .vertices = hulls.obstacles[i].vertices,
            .indices = hulls.obstacles[i].indices,
            .weld_vertices = true,
            .weld_tolerance = 0.001f,
        });
        metas.push_back({.kind = MeshSlotKind::obstacle, .obstacle_index = i});
    }

    if (mesh_inputs.empty()) {
        return PhysicsStatus::ok;
    }

    Vector<PhysicsShapeResult> shape_results(mesh_inputs.size());
    const auto shape_stats = create_mesh_shapes(world, mesh_inputs, shape_results);
    if (shape_stats.output_count == 0u) {
        return PhysicsStatus::rejected;
    }

    Vector<PhysicsBodyCreateInput> body_inputs;
    Vector<MeshSlotMeta> body_metas;
    body_inputs.reserve(shape_stats.output_count);
    body_metas.reserve(shape_stats.output_count);

    for (size_t i = 0; i < shape_results.size(); ++i) {
        if (shape_results[i].status != PhysicsStatus::ok) continue;
        const auto& meta = metas[i];
        PhysicsBodyCreateInput bi{};
        bi.shape = shape_results[i].id;
        bi.motion = PhysicsMotionType::static_body;
        if (meta.kind == MeshSlotKind::terrain) {
            handles.terrain_shape = shape_results[i].id;
            bi.layer = PhysicsLayer::world_static;
            bi.collision_mask = PhysicsLayer::all;
        } else if (meta.kind == MeshSlotKind::structural_wall) {
            handles.structural_wall_shape = shape_results[i].id;
            bi.layer = PhysicsLayer::camera_structural;
            bi.collision_mask = PhysicsLayer::all;
        } else {
            const auto& obs = hulls.obstacles[meta.obstacle_index];
            bi.position = obs.origin;
            bi.layer = obs.layer;
            bi.collision_mask = PhysicsLayer::all;
            bi.user_data = obs.obstacle_state;
            bi.enabled = obs.initially_active;
        }
        body_inputs.push_back(bi);
        body_metas.push_back(meta);
    }

    Vector<PhysicsBodyCreateResult> body_results(body_inputs.size());
    (void)create_bodies(world, body_inputs, body_results);

    for (size_t i = 0; i < body_results.size(); ++i) {
        if (body_results[i].status != PhysicsStatus::ok) continue;
        const auto& meta = body_metas[i];
        if (meta.kind == MeshSlotKind::terrain) {
            handles.terrain_body = body_results[i].id;
        } else if (meta.kind == MeshSlotKind::structural_wall) {
            handles.structural_wall_body = body_results[i].id;
        } else {
            const auto& obs = hulls.obstacles[meta.obstacle_index];
            handles.obstacle_shapes.push_back(body_inputs[i].shape);
            handles.obstacle_bodies.push_back(body_results[i].id);
            handles.obstacle_states.push_back(obs.obstacle_state);
        }
    }

    return PhysicsStatus::ok;
}

} // namespace nw::physics
