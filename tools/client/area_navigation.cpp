#include "area_navigation.hpp"

#include "area_regions.hpp"
#include "object_edits.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/nav/CreatureClearance.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaTransforms.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace nw::toolset {
namespace {

bool finite(glm::vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool authored_area_object(ObjectType type)
{
    switch (type) {
    case ObjectType::creature:
    case ObjectType::door:
    case ObjectType::encounter:
    case ObjectType::item:
    case ObjectType::placeable:
    case ObjectType::sound:
    case ObjectType::store:
    case ObjectType::trigger:
    case ObjectType::waypoint:
        return true;
    default:
        return false;
    }
}

void reset_navigation_if_stale(
    AreaPlacementNavigation& navigation, ObjectHandle area)
{
    const auto epoch = object_mutation_state().epoch;
    if (navigation.area == area && navigation.epoch == epoch) {
        return;
    }
    if (navigation.area != area) {
        navigation.surfaces.clear();
        navigation.inputs = {};
    }
    navigation.candidates.clear();
    navigation.region_points.clear();
    navigation.debug_triangles.clear();
    navigation.area = area;
    navigation.epoch = epoch;
    navigation.source_attempted = false;
    navigation.surface = 0;
    navigation.world_ready = false;
    navigation.diagnostic.clear();
    ++navigation.revision;
}

bool same_placement_geometry(const server::AreaNavigationInputs& a, const server::AreaNavigationInputs& b)
{
    // Projected door links are derived output, never part of the input key.
    const auto& x = a.source;
    const auto& y = b.source;
    return x.width == y.width && x.height == y.height
        && a.active == b.active && a.doors == b.doors
        && x.surface_walkable == y.surface_walkable && x.surface_ids == y.surface_ids
        && x.surface_vertices == y.surface_vertices && x.surface_indices == y.surface_indices
        && x.obstacle_owner == y.obstacle_owner && x.obstacle_surface_ids == y.obstacle_surface_ids
        && x.obstacle_vertices == y.obstacle_vertices && x.obstacle_indices == y.obstacle_indices;
}

bool ensure_navigation_surfaces(AreaPlacementNavigation& navigation, const Area& area)
{
    if (navigation.source_attempted) { return navigation.world_ready; }
    navigation.source_attempted = true;
    navigation.world_ready = false;
    server::AreaNavigationInputs next;
    if (!server::gather_placement_inputs(area, next)) {
        navigation.diagnostic = "Area navigation geometry is incomplete";
        return false;
    }
    const auto& limits = kernel::rules().navigation_clearances;
    if (!navigation.surfaces.empty()
        && std::ranges::equal(navigation.clearances, limits, [](const auto& a, const auto& b) {
               return a.radius == b.radius && a.height == b.height;
           })
        && same_placement_geometry(navigation.inputs, next)) {
        navigation.world_ready = true;
        return true;
    }
    navigation.surfaces.clear();
    navigation.debug_triangles.clear();
    navigation.inputs = std::move(next);
    navigation.clearances = limits;
    const auto& resources = kernel::resman();
    if (resources.module_format() != ModuleResourceFormat::native_json
        || !server::load_placement_surfaces(area, resources.module_path(), navigation.inputs, navigation.surfaces)) {
        // Unpackaged or edited geometry has no matching bake. Prepare only
        // the rows actually queried and retain them for this input snapshot.
        navigation.surfaces.resize(limits.size());
    }
    ++navigation.revision;
    return true;
}

bool select_placement_surface(AreaPlacementNavigation& navigation, uint16_t surface)
{
    if (navigation.surface != surface) {
        navigation.surface = surface;
        navigation.debug_triangles.clear();
        ++navigation.revision;
    }
    if (surface >= navigation.surfaces.size()) {
        navigation.world_ready = false;
        navigation.diagnostic = "Area navigation clearance is unavailable";
        return false;
    }
    auto& world = navigation.surfaces[surface];
    if (!world.impl) {
        nav::NavTileBuildConfig config;
        nav::NavTiledWorldBuildStats stats;
        if (!nav::configure_clearance(config, navigation.clearances[surface])
            || nav::build_tiled_nav_world(navigation.inputs.source, navigation.inputs.active, config,
                   world, stats)
                != nav::NavStatus::ok) {
            navigation.world_ready = false;
            navigation.diagnostic = "Area navigation build failed";
            return false;
        }
    }
    navigation.world_ready = true;
    return true;
}

} // namespace

float creature_navigation_clearance(ObjectHandle creature, glm::vec3 scale)
{
    const auto* visual = kernel::objects().components().find_visual(creature);
    if (creature.type != ObjectType::creature || !kernel::objects().valid(creature)
        || !visual) { return -1.0f; }
    const auto* appearance = kernel::rules().appearances.get(Appearance::make(visual->appearance));
    return appearance ? nav::creature_clearance(*appearance, scale) : -1.0f;
}

AreaPlacementResult validate_area_placements(
    AreaPlacementNavigation& navigation,
    ObjectHandle area,
    std::span<const ObjectSpatialState> rows)
{
    const auto* live_area = area.type == ObjectType::area ? kernel::objects().get<Area>(area) : nullptr;
    if (!live_area || live_area->width <= 0 || live_area->height <= 0 || rows.size() > UINT32_MAX) {
        return {nav::NavStatus::rejected, UINT32_MAX, "Placement area or batch is invalid or stale"};
    }
    const float max_x = static_cast<float>(live_area->width) * nav::nav_tile_size;
    const float max_y = static_cast<float>(live_area->height) * nav::nav_tile_size;
    reset_navigation_if_stale(navigation, area);
    navigation.candidates.clear();
    try {
        for (size_t index = 0; index < rows.size(); ++index) {
            const auto& row = rows[index];
            const auto* live = kernel::objects().components().find_spatial(row.owner);
            if (!authored_area_object(row.owner.type)
                || !kernel::objects().valid(row.owner) || !live
                || row.area != area.id
                || (live->area != area.id && live->area != object_invalid)
                || !finite(row.position) || !finite(row.orientation) || !finite(row.scale)
                || row.scale.x <= 0.0f || row.scale.y <= 0.0f || row.scale.z <= 0.0f
                || row.position.x < 0.0f || row.position.x > max_x
                || row.position.y < 0.0f || row.position.y > max_y) {
                return {nav::NavStatus::rejected, static_cast<uint32_t>(index),
                    "Placement transform or target is invalid, stale, or out of bounds"};
            }
            for (size_t prior = 0; prior < index; ++prior) {
                if (rows[prior].owner == row.owner) {
                    return {nav::NavStatus::rejected, static_cast<uint32_t>(index),
                        "Placement batch contains duplicate objects"};
                }
            }
            if (row.owner.type == ObjectType::trigger
                || row.owner.type == ObjectType::encounter) {
                const auto* geometry = kernel::objects().components().find_geometry(
                    row.owner);
                glm::mat4 transform{1.0f};
                if (!geometry || geometry->points.size() < 3
                    || !build_area_object_world_transform(
                        {
                            .position = row.position,
                            .orientation = row.orientation,
                            .scale = row.scale,
                        },
                        transform)) {
                    return {nav::NavStatus::rejected,
                        static_cast<uint32_t>(index),
                        "Region object has no valid footprint transform"};
                }
                navigation.region_points.clear();
                navigation.region_points.reserve(geometry->points.size());
                for (const glm::vec3 point : geometry->points) {
                    navigation.region_points.push_back(
                        glm::vec3{transform * glm::vec4{point, 1.0f}});
                }
                std::string region_diagnostic;
                if (!validate_area_region_path(live_area->width,
                        live_area->height, navigation.region_points, true,
                        region_diagnostic)) {
                    return {nav::NavStatus::rejected,
                        static_cast<uint32_t>(index),
                        std::move(region_diagnostic)};
                }
                if (row.owner.type == ObjectType::encounter) {
                    const glm::vec3 delta = row.position - live->position;
                    for (const auto& spawn : geometry->spawn_points) {
                        const glm::vec3 position = spawn.position + delta;
                        if (!finite(position)
                            || !std::isfinite(spawn.orientation)
                            || position.x < 0.0f || position.x > max_x
                            || position.y < 0.0f || position.y > max_y) {
                            return {nav::NavStatus::rejected,
                                static_cast<uint32_t>(index),
                                "Encounter spawn point is invalid or outside the Area"};
                        }
                    }
                }
            }
            if (row.owner.type != ObjectType::creature) continue;
            const float clearance = creature_navigation_clearance(row.owner, row.scale);
            const auto surface = nav::clearance_surface(kernel::rules().navigation_clearances,
                clearance, nav::NavTileBuildConfig{}.agent_height * row.scale.z);
            if (surface == UINT16_MAX) {
                return {nav::NavStatus::rejected, static_cast<uint32_t>(index),
                    "Creature has no valid navigation clearance at this scale"};
            }
            navigation.candidates.push_back({static_cast<uint32_t>(index), surface});
        }
        if (navigation.candidates.empty()) return {nav::NavStatus::ok, UINT32_MAX, {}};

        if (!ensure_navigation_surfaces(navigation, *live_area)) {
            return {nav::NavStatus::rejected, navigation.candidates.front().input_index, navigation.diagnostic};
        }
        for (const auto candidate : navigation.candidates) {
            if (!select_placement_surface(navigation, candidate.surface)) {
                return {nav::NavStatus::rejected, candidate.input_index, navigation.diagnostic};
            }
            const std::array positions{rows[candidate.input_index].position};
            std::array<nav::NavStatus, 1> result{};
            nav::validate_nav_positions(navigation.surfaces[navigation.surface], positions, result);
            if (result[0] != nav::NavStatus::ok) {
                return {result[0], candidate.input_index,
                    "Creature must be on walkable ground with sufficient navigation clearance"};
            }
        }
    } catch (const std::bad_alloc&) {
        navigation.world_ready = false;
        navigation.diagnostic = "Creature placement navigation allocation failed";
        return {nav::NavStatus::rejected, UINT32_MAX, navigation.diagnostic};
    } catch (const std::length_error&) {
        navigation.world_ready = false;
        navigation.diagnostic = "Creature placement navigation exceeds container capacity";
        return {nav::NavStatus::rejected, UINT32_MAX, navigation.diagnostic};
    }
    return {nav::NavStatus::ok, UINT32_MAX, {}};
}

AreaPlacementResult validate_area_placements(ObjectHandle area, std::span<const ObjectSpatialState> rows)
{
    // One current authoring area per command thread. Detour queries are
    // non-reentrant. Commands can see edits before the mutation epoch advances.
    static thread_local AreaPlacementNavigation navigation;
    navigation.source_attempted = false;
    return validate_area_placements(navigation, area, rows);
}

bool collect_placement_navigation_debug(AreaPlacementNavigation& navigation)
{
    if (!navigation.world_ready) return false;
    if (!navigation.debug_triangles.empty()) return true;
    try {
        const auto stats = nav::collect_nav_debug_triangles(navigation.surfaces[navigation.surface], navigation.debug_triangles);
        if (stats.rejected_count == 0) return true;
    } catch (const std::bad_alloc&) {
    } catch (const std::length_error&) {
    }
    navigation.debug_triangles.clear();
    return false;
}

nav::NavBatchStats project_area_navigation_rays(
    AreaPlacementNavigation& navigation,
    ObjectHandle area,
    std::span<const nav::NavRayProjectionInput> inputs,
    std::span<nav::NavRayProjectionResult> results,
    std::string& diagnostic)
{
    nav::NavBatchStats stats{
        .input_count = inputs.size(),
    };
    diagnostic.clear();
    for (auto& result : results) {
        result = {};
    }
    const auto* live_area = area.type == ObjectType::area
        ? kernel::objects().get<Area>(area)
        : nullptr;
    if (!live_area || live_area->width <= 0 || live_area->height <= 0
        || inputs.size() != results.size()
        || inputs.size() > UINT32_MAX) {
        stats.rejected_count = inputs.size();
        diagnostic = "Region projection area or ray batch is invalid";
        return stats;
    }

    reset_navigation_if_stale(navigation, area);
    try {
        if (!ensure_navigation_surfaces(navigation, *live_area) || !select_placement_surface(navigation, 0)) {
            stats.rejected_count = inputs.size();
            diagnostic = navigation.diagnostic;
            return stats;
        }
        stats = nav::project_nav_rays(
            navigation.surfaces[navigation.surface], inputs, results);
        if (stats.output_count != inputs.size()) {
            diagnostic = "Region ray did not hit walkable navigation geometry";
        }
        return stats;
    } catch (const std::bad_alloc&) {
        navigation.world_ready = false;
        diagnostic = "Area navigation projection allocation failed";
    } catch (const std::length_error&) {
        navigation.world_ready = false;
        diagnostic = "Area navigation projection exceeds container capacity";
    }
    stats.rejected_count = inputs.size();
    return stats;
}

} // namespace nw::toolset
