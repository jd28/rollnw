#include "area_duplication.hpp"

#include "../../kernel/Kernel.hpp"
#include "../../objects/Area.hpp"
#include "../../objects/ObjectComponentSystem.hpp"
#include "../../objects/ObjectManager.hpp"
#include "area_door_hooks.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace nwn1 {
using namespace nw;
namespace {
bool finite_vec3(glm::vec3 value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

std::optional<glm::vec3> plan_area_duplicate_offsets(
    const Area& area,
    std::span<const ObjectHandle> objects,
    std::vector<int32_t>& door_hook_types,
    std::string& diagnostic)
{
    constexpr float k_tile_size = 10.0f;
    constexpr float k_axis_offset = 1.5f;
    constexpr int32_t k_not_a_door = -2;
    const float area_max_x = static_cast<float>(area.width) * k_tile_size;
    const float area_max_y = static_cast<float>(area.height) * k_tile_size;
    if (area.width <= 0 || area.height <= 0) {
        diagnostic = "Area dimensions do not define a valid duplicate placement boundary";
        return std::nullopt;
    }

    constexpr std::array candidates{
        glm::vec3{k_axis_offset, k_axis_offset, 0.0f},
        glm::vec3{-k_axis_offset, k_axis_offset, 0.0f},
        glm::vec3{k_axis_offset, -k_axis_offset, 0.0f},
        glm::vec3{-k_axis_offset, -k_axis_offset, 0.0f},
    };
    door_hook_types.clear();
    try {
        door_hook_types.reserve(objects.size());
        for (const auto object : objects) {
            if (object.type != ObjectType::door) {
                door_hook_types.push_back(k_not_a_door);
                continue;
            }
            const auto type = area_door_hook_type(object);
            if (!type) {
                diagnostic = "Door hook policy is invalid or unavailable";
                return std::nullopt;
            }
            door_hook_types.push_back(*type);
        }
    } catch (const std::bad_alloc&) {
        diagnostic = "Door duplicate policy allocation failed";
        return std::nullopt;
    } catch (const std::length_error&) {
        diagnostic = "Door duplicate policy exceeds container capacity";
        return std::nullopt;
    }
    const bool has_non_door_object = std::any_of(
        objects.begin(), objects.end(), [](ObjectHandle object) {
            return object.type != ObjectType::door;
        });
    if (!has_non_door_object) {
        return glm::vec3{0.0f};
    }
    for (const auto offset : candidates) {
        bool fits = true;
        for (size_t index = 0; index < objects.size(); ++index) {
            if (objects[index].type == ObjectType::door) {
                continue;
            }
            const auto object = objects[index];
            const auto* spatial = kernel::objects().components().find_spatial(object);
            if (!spatial || !finite_vec3(spatial->position)) {
                fits = false;
                break;
            }
            const glm::vec3 position = spatial->position + offset;
            if (position.x < 0.0f || position.x > area_max_x
                || position.y < 0.0f || position.y > area_max_y) {
                fits = false;
                break;
            }
        }
        if (fits) {
            return offset;
        }
    }

    diagnostic = "Selected objects cannot be duplicated within the active area bounds";
    return std::nullopt;
}

} // namespace

bool plan_area_duplicate_placements(const Area& area, std::span<const ObjectHandle> objects,
    AreaDuplicatePlan& output, std::string& diagnostic)
{
    diagnostic.clear();
    try {
        if (objects.empty()) {
            diagnostic = "Duplicate placement selection is empty";
            return false;
        }
        std::vector<int32_t> types;
        const auto offset = plan_area_duplicate_offsets(area, objects, types, diagnostic);
        if (!offset) { return false; }
        AreaDuplicatePlan staged{*offset, {}};
        staged.poses.reserve(objects.size());
        AreaDoorHookSnapshot hooks;
        bool hooks_ready = false;
        for (size_t i = 0; i < objects.size(); ++i) {
            const auto* spatial = kernel::objects().components().find_spatial(objects[i]);
            if (!spatial || !finite_vec3(spatial->position) || !finite_vec3(spatial->orientation)) {
                diagnostic = "Duplicate placement source is stale or has invalid spatial data";
                return false;
            }
            AreaDuplicatePose pose{spatial->position + *offset, spatial->orientation};
            if (objects[i].type == ObjectType::door) {
                if (!hooks_ready) {
                    if (!build_area_door_hooks(area, hooks, diagnostic)) { return false; }
                    hooks_ready = true;
                }
                const auto hook = nearest_area_door_hook(hooks, pose.position, types[i]);
                if (!hook) {
                    diagnostic = "No compatible unoccupied door hook is available for the duplicate";
                    return false;
                }
                const auto claimed = std::find_if(hooks.hooks.begin(), hooks.hooks.end(), [&](const auto& row) {
                    return row.tile_index == hook->tile_index && row.slot_index == hook->slot_index;
                });
                if (claimed == hooks.hooks.end()) {
                    diagnostic = "Duplicated Door hook row became stale";
                    return false;
                }
                // Occupied marker only: subsequent searches never self-exclude.
                claimed->occupant = objects[i];
                pose = {hook->position, hook->orientation};
            }
            staged.poses.push_back(pose);
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        diagnostic = ex.what();
        return false;
    }
}
} // namespace nwn1
