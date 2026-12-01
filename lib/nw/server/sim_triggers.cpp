#include "sim_triggers.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/Area.hpp"
#include "../objects/AreaTransforms.hpp"
#include "../objects/ObjectComponentSystem.hpp"
#include "../objects/ObjectManager.hpp"
#include "../objects/Trigger.hpp"
#include "../smalls/PropsetPool.hpp"
#include "../smalls/runtime.hpp"

#include <absl/container/flat_hash_map.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace nw::server {
namespace {

bool finite_vec2(glm::vec2 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y);
}

bool point_on_segment_2d(glm::vec2 p, glm::vec2 a, glm::vec2 b, float eps) noexcept
{
    const double dx = static_cast<double>(b.x) - static_cast<double>(a.x);
    const double dy = static_cast<double>(b.y) - static_cast<double>(a.y);
    const double px = static_cast<double>(p.x) - static_cast<double>(a.x);
    const double py = static_cast<double>(p.y) - static_cast<double>(a.y);
    const double len2 = dx * dx + dy * dy;
    const double eps_d = static_cast<double>(eps);
    const double eps2 = eps_d * eps_d;
    if (len2 <= eps2) {
        return px * px + py * py <= eps2;
    }
    double t = (px * dx + py * dy) / len2;
    t = std::clamp(t, 0.0, 1.0);
    const double cx = px - t * dx;
    const double cy = py - t * dy;
    return cx * cx + cy * cy <= eps2;
}

void read_trigger_scripts(ObjectHandle trigger_handle, Resref& on_enter, Resref& on_exit, Resref& on_heartbeat)
{
    on_enter = Resref{};
    on_exit = Resref{};
    on_heartbeat = Resref{};

    auto* rt = nw::kernel::services().get_mut<nw::smalls::Runtime>();
    if (!rt) {
        return;
    }
    const auto propset_type = rt->type_id("nwn1.propsets.TriggerState", false);
    const auto resref_type = rt->type_id("core.types.ResRef", false);
    if (propset_type == nw::smalls::invalid_type_id || resref_type == nw::smalls::invalid_type_id) {
        return;
    }
    const auto ref = rt->find_propset_ref(propset_type, trigger_handle);
    if (ref.storage != nw::smalls::ValueStorage::propset || !ref.data.propset_ptr) {
        return;
    }
    const auto* hdr = reinterpret_cast<const nw::smalls::PropsetHeader*>(ref.data.propset_ptr);
    if (!hdr->alive()) {
        return;
    }
    const auto* def = rt->get_struct_def(propset_type);
    if (!def) {
        return;
    }
    const auto* base = static_cast<const uint8_t*>(ref.data.propset_ptr) + sizeof(nw::smalls::PropsetHeader);
    for (uint32_t i = 0; i < def->field_count; ++i) {
        const auto& f = def->fields[i];
        if (f.type_id != resref_type || static_cast<size_t>(f.offset) + sizeof(Resref) > def->size) {
            continue;
        }
        const StringView name = f.name.view();
        if (name == "on_enter") {
            std::memcpy(&on_enter, base + f.offset, sizeof(Resref));
        } else if (name == "on_exit") {
            std::memcpy(&on_exit, base + f.offset, sizeof(Resref));
        } else if (name == "on_heartbeat") {
            std::memcpy(&on_heartbeat, base + f.offset, sizeof(Resref));
        }
    }
}

bool handle_less(ObjectHandle a, ObjectHandle b) noexcept
{
    return a.to_ull() < b.to_ull();
}

} // namespace

bool point_in_polygon_2d(glm::vec2 point, std::span<const glm::vec2> polygon,
    float boundary_epsilon) noexcept
{
    if (polygon.size() < 3 || !finite_vec2(point) || !(boundary_epsilon >= 0.0f) || !std::isfinite(boundary_epsilon)) {
        return false;
    }

    const size_t n = polygon.size();
    bool inside = false;
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const glm::vec2 a = polygon[j];
        const glm::vec2 b = polygon[i];
        if (!finite_vec2(a) || !finite_vec2(b)) {
            return false;
        }
        if (point_on_segment_2d(point, a, b, boundary_epsilon)) {
            return true;
        }
        const bool ay_above = a.y > point.y;
        const bool by_above = b.y > point.y;
        if (ay_above != by_above) {
            const double dy = static_cast<double>(b.y) - static_cast<double>(a.y);
            const double x_intersect = static_cast<double>(a.x)
                + (static_cast<double>(point.y) - static_cast<double>(a.y))
                    * (static_cast<double>(b.x) - static_cast<double>(a.x)) / dy;
            if (static_cast<double>(point.x) < x_intersect) {
                inside = !inside;
            }
        }
    }
    return inside;
}

bool sync_area_triggers(const AreaSimState& area, AreaTriggerState& state)
{
    if (!area.occupied || !area.instance_id.valid() || area.area_handle.id == object_invalid) {
        return false;
    }

    auto& objects = nw::kernel::objects();
    auto* area_obj = objects.get<nw::Area>(area.area_handle);
    if (!area_obj) {
        return false;
    }
    const auto& components = objects.components();

    // Preserve previous occupants by trigger handle when refreshing in-place for the same area instance.
    absl::flat_hash_map<uint64_t, std::vector<ObjectHandle>> prev_occupants;
    if (state.initialized && state.instance_id == area.instance_id) {
        prev_occupants.reserve(state.triggers.size());
        for (auto& existing : state.triggers) {
            prev_occupants.emplace(existing.trigger.to_ull(), std::move(existing.occupants));
        }
    }

    AreaTriggerState next;
    next.instance_id = area.instance_id;
    next.area_handle = area.area_handle;

    const size_t trigger_count = area_obj->triggers.size();
    std::vector<nw::AreaObjectTransformInput> transform_inputs;
    std::vector<nw::Trigger*> candidate_triggers;
    transform_inputs.reserve(trigger_count);
    candidate_triggers.reserve(trigger_count);

    for (auto* trig : area_obj->triggers) {
        if (!trig) {
            continue;
        }
        const auto* geom = components.find_geometry(trig->handle());
        const auto* spatial = components.find_spatial(trig->handle());
        if (!geom || geom->points.size() < 3 || !spatial) {
            continue;
        }
        transform_inputs.push_back(nw::AreaObjectTransformInput{
            .position = spatial->position,
            .orientation = spatial->orientation,
            .scale = spatial->scale,
        });
        candidate_triggers.push_back(trig);
    }

    std::vector<glm::mat4> world_transforms(transform_inputs.size(), glm::mat4{1.0f});
    if (!transform_inputs.empty()) {
        nw::build_area_object_world_transforms(transform_inputs, world_transforms);
    }

    next.triggers.reserve(candidate_triggers.size());
    for (size_t i = 0; i < candidate_triggers.size(); ++i) {
        auto* trig = candidate_triggers[i];
        const auto* geom = components.find_geometry(trig->handle());
        if (!geom || geom->points.size() < 3) {
            continue;
        }
        const glm::mat4& xform = world_transforms[i];
        const uint32_t offset = static_cast<uint32_t>(next.vertices.size());

        float min_x = std::numeric_limits<float>::infinity();
        float max_x = -std::numeric_limits<float>::infinity();
        float min_y = std::numeric_limits<float>::infinity();
        float max_y = -std::numeric_limits<float>::infinity();
        bool valid_poly = true;

        for (const glm::vec3& local_pt : geom->points) {
            if (!std::isfinite(local_pt.x) || !std::isfinite(local_pt.y) || !std::isfinite(local_pt.z)) {
                valid_poly = false;
                break;
            }
            const glm::vec4 world_pt = xform * glm::vec4{local_pt, 1.0f};
            const glm::vec2 p{world_pt.x, world_pt.y};
            if (!finite_vec2(p)) {
                valid_poly = false;
                break;
            }
            min_x = std::min(min_x, p.x);
            max_x = std::max(max_x, p.x);
            min_y = std::min(min_y, p.y);
            max_y = std::max(max_y, p.y);
            next.vertices.push_back(p);
        }

        if (!valid_poly || next.vertices.size() - offset < 3) {
            next.vertices.resize(offset);
            continue;
        }

        AreaTriggerPolygon poly;
        poly.trigger = trig->handle();
        read_trigger_scripts(poly.trigger, poly.on_enter, poly.on_exit, poly.on_heartbeat);
        poly.vertex_offset = offset;
        poly.vertex_count = static_cast<uint32_t>(next.vertices.size() - offset);
        poly.min_x = min_x;
        poly.max_x = max_x;
        poly.min_y = min_y;
        poly.max_y = max_y;

        if (const auto it = prev_occupants.find(poly.trigger.to_ull()); it != prev_occupants.end()) {
            poly.occupants = std::move(it->second);
        }
        next.triggers.push_back(std::move(poly));
    }

    next.initialized = true;
    state = std::move(next);
    return true;
}

bool step_area_triggers(const AreaSimState& area, AreaTriggerState& state,
    const nw::AreaSpatialIndex& spatial_index,
    std::vector<SimTriggerCrossing>& out_crossings,
    AreaTriggerStepStats& out_stats)
{
    out_stats = {};
    if (!area.occupied || !state.initialized || state.instance_id != area.instance_id) {
        return false;
    }
    if (state.triggers.empty()) {
        return true;
    }

    constexpr float eps = 1e-5f;
    const auto* bucket = spatial_index.find_area(area.area_handle.id);
    const bool use_sorted_bucket = bucket && !bucket->dirty && !bucket->needs_sync;

    std::vector<ObjectHandle> current_occupants;
    current_occupants.reserve(16);

    for (uint32_t ti = 0; ti < state.triggers.size(); ++ti) {
        auto& poly = state.triggers[ti];
        if (poly.vertex_count < 3 || static_cast<size_t>(poly.vertex_offset) + poly.vertex_count > state.vertices.size()) {
            continue;
        }
        ++out_stats.triggers_tested;
        const std::span<const glm::vec2> verts{state.vertices.data() + poly.vertex_offset, poly.vertex_count};
        const float min_x = poly.min_x - eps;
        const float max_x = poly.max_x + eps;
        const float min_y = poly.min_y - eps;
        const float max_y = poly.max_y + eps;

        current_occupants.clear();

        if (use_sorted_bucket) {
            const auto& entries = bucket->entries;
            auto it = std::lower_bound(entries.begin(), entries.end(), min_x,
                [](const nw::SpatialEntry& entry, float bound) noexcept {
                    return entry.x < bound;
                });
            for (; it != entries.end() && it->x <= max_x; ++it) {
                if ((it->type_bit & nw::spatial_type_mask_creatures) == 0) {
                    continue;
                }
                if (it->y < min_y || it->y > max_y) {
                    continue;
                }
                // Only live actors currently active in this AreaSimState shard count as occupants.
                if (!area.actor_index_by_handle.contains(it->object.to_ull())) {
                    continue;
                }
                ++out_stats.broadphase_candidates;
                ++out_stats.point_tests;
                if (point_in_polygon_2d(glm::vec2{it->x, it->y}, verts, eps)) {
                    current_occupants.push_back(it->object);
                }
            }
        } else {
            for (size_t a = 0; a < area.actor_handles.size(); ++a) {
                const glm::vec3 p = area.poses[a].position;
                if (p.x < min_x || p.x > max_x || p.y < min_y || p.y > max_y) {
                    continue;
                }
                ++out_stats.broadphase_candidates;
                ++out_stats.point_tests;
                if (point_in_polygon_2d(glm::vec2{p.x, p.y}, verts, eps)) {
                    current_occupants.push_back(area.actor_handles[a]);
                }
            }
        }

        std::sort(current_occupants.begin(), current_occupants.end(), handle_less);
        current_occupants.erase(std::unique(current_occupants.begin(), current_occupants.end()),
            current_occupants.end());

        // Sorted linear diff between previous occupants and current_occupants:
        // emits exits first, then enters, strictly once per crossing.
        const auto& prev = poly.occupants;
        size_t pi = 0;
        size_t ci = 0;
        while (pi < prev.size() && ci < current_occupants.size()) {
            const uint64_t pk = prev[pi].to_ull();
            const uint64_t ck = current_occupants[ci].to_ull();
            if (pk == ck) {
                ++pi;
                ++ci;
            } else if (pk < ck) {
                out_crossings.push_back(SimTriggerCrossing{
                    .trigger = poly.trigger,
                    .actor = prev[pi],
                    .area = area.instance_id,
                    .trigger_index = ti,
                    .kind = SimTriggerCrossingKind::exit,
                });
                ++out_stats.exits;
                ++pi;
            } else {
                out_crossings.push_back(SimTriggerCrossing{
                    .trigger = poly.trigger,
                    .actor = current_occupants[ci],
                    .area = area.instance_id,
                    .trigger_index = ti,
                    .kind = SimTriggerCrossingKind::enter,
                });
                ++out_stats.enters;
                ++ci;
            }
        }
        while (pi < prev.size()) {
            out_crossings.push_back(SimTriggerCrossing{
                .trigger = poly.trigger,
                .actor = prev[pi],
                .area = area.instance_id,
                .trigger_index = ti,
                .kind = SimTriggerCrossingKind::exit,
            });
            ++out_stats.exits;
            ++pi;
        }
        while (ci < current_occupants.size()) {
            out_crossings.push_back(SimTriggerCrossing{
                .trigger = poly.trigger,
                .actor = current_occupants[ci],
                .area = area.instance_id,
                .trigger_index = ti,
                .kind = SimTriggerCrossingKind::enter,
            });
            ++out_stats.enters;
            ++ci;
        }

        poly.occupants = current_occupants;
    }

    return true;
}

} // namespace nw::server
