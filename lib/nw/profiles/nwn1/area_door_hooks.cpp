#include "area_door_hooks.hpp"

#include "../../formats/Tileset.hpp"
#include "../../objects/Area.hpp"
#include "../../objects/AreaTransforms.hpp"
#include "../../objects/Door.hpp"
#include "../../objects/ObjectComponentSystem.hpp"
#include "../../objects/ObjectManager.hpp"
#include "../../util/error_context.hpp"
#include "scriptbridge.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace nwn1 {
using namespace nw;
namespace {

bool finite(glm::vec3 value) noexcept
{
    return std::isfinite(value.x)
        && std::isfinite(value.y)
        && std::isfinite(value.z);
}

ObjectHandle hook_occupant(std::span<const AreaDoorPosition> doors, glm::vec3 position) noexcept
{
    constexpr float occupied_distance_squared = 0.05f * 0.05f;
    for (const auto& door : doors) {
        if (door.object.type == ObjectType::door && finite(door.position)
            && glm::dot(door.position - position, door.position - position) <= occupied_distance_squared) {
            return door.object;
        }
    }
    return ObjectHandle{};
}

} // namespace

bool build_area_door_hooks(
    const Area& area, AreaDoorHookSnapshot& output, std::string& diagnostic)
{
    return build_area_door_hooks(area, area.tiles, output, diagnostic);
}

bool build_area_door_hooks(
    const Area& area,
    std::span<const AreaTile> tiles,
    AreaDoorHookSnapshot& output,
    std::string& diagnostic,
    std::span<const ObjectHandle> removed_doors)
{
    try {
        std::vector<AreaDoorPosition> doors;
        doors.reserve(area.doors.size());
        for (const auto* door : area.doors) {
            if (!door || std::ranges::find(removed_doors, door->handle()) != removed_doors.end()) { continue; }
            const auto* spatial = kernel::objects().components().find_spatial(door->handle());
            if (spatial) { doors.push_back({door->handle(), spatial->position}); }
        }
        return build_area_door_hooks({area.handle(), area.width, area.height, tiles, area.tileset, doors}, output, diagnostic);
    } catch (const std::exception& ex) {
        output = {};
        diagnostic = error_with_context(ex.what());
        return false;
    }
}

bool build_area_door_hooks(const AreaDoorHookSource& area,
    AreaDoorHookSnapshot& output, std::string& diagnostic)
{
    const auto tiles = area.tiles;
    output = {};
    diagnostic.clear();
    if (area.area.type != ObjectType::area || area.width <= 0 || area.height <= 0 || !area.tileset
        || !std::isfinite(area.tileset->tile_height)
        || area.tileset->tile_height <= 0.0f) {
        diagnostic = "Area or tileset does not define valid door-hook data";
        return false;
    }

    const uint64_t tile_count_64 = static_cast<uint64_t>(area.width)
        * static_cast<uint64_t>(area.height);
    if (tile_count_64 > UINT32_MAX || tile_count_64 != tiles.size()) {
        diagnostic = "Area tile rows do not match the door-hook grid or exceed its index range";
        return false;
    }

    try {
        output.area = area.area;
        output.width = area.width;
        output.height = area.height;
        output.tile_offsets.reserve(static_cast<size_t>(tile_count_64) + 1u);
        output.tile_offsets.push_back(0u);

        for (uint32_t tile_index = 0;
            tile_index < static_cast<uint32_t>(tile_count_64);
            ++tile_index) {
            const auto& area_tile = tiles[tile_index];
            if (area_tile.id >= 0
                && static_cast<size_t>(area_tile.id) < area.tileset->tiles.size()) {
                const auto& tile = area.tileset->tiles[static_cast<size_t>(area_tile.id)];
                glm::mat4 transform{1.0f};
                const int32_t x = static_cast<int32_t>(tile_index
                    % static_cast<uint32_t>(area.width));
                const int32_t y = static_cast<int32_t>(tile_index
                    / static_cast<uint32_t>(area.width));
                if (build_area_tile_world_transform(
                        area.tileset->tile_height,
                        {x, y, area_tile.height, area_tile.orientation},
                        transform)) {
                    for (uint32_t slot_index = 0;
                        slot_index < tile.door_slots.size();
                        ++slot_index) {
                        const auto& slot = tile.door_slots[slot_index];
                        if (slot.type < 0 || !finite(slot.position)
                            || !std::isfinite(slot.orientation)) {
                            continue;
                        }
                        const glm::vec3 position{
                            transform * glm::vec4{slot.position, 1.0f}};
                        const float degrees = slot.orientation
                            + 90.0f * static_cast<float>(area_tile.orientation);
                        const float radians = glm::radians(degrees);
                        const glm::vec3 orientation{
                            std::cos(radians), std::sin(radians), 0.0f};
                        if (!finite(position) || !finite(orientation)
                            || output.hooks.size() >= UINT32_MAX) {
                            continue;
                        }
                        output.hooks.push_back({
                            .position = position,
                            .orientation = orientation,
                            .occupant = hook_occupant(area.doors, position),
                            .type = slot.type,
                            .tile_index = tile_index,
                            .slot_index = slot_index,
                        });
                    }
                }
            }
            output.tile_offsets.push_back(
                static_cast<uint32_t>(output.hooks.size()));
        }
    } catch (const std::bad_alloc&) {
        output = {};
        diagnostic = "Area door-hook snapshot allocation failed";
        return false;
    } catch (const std::length_error&) {
        output = {};
        diagnostic = "Area door-hook snapshot exceeds container capacity";
        return false;
    }
    return true;
}

std::optional<uint32_t> area_door_hook_tile(
    const AreaDoorHookSnapshot& snapshot, ObjectHandle door) noexcept
{
    if (snapshot.area.type != ObjectType::area
        || door.type != ObjectType::door
        || snapshot.width <= 0 || snapshot.height <= 0) {
        return std::nullopt;
    }
    const uint64_t tile_count = static_cast<uint64_t>(snapshot.width)
        * static_cast<uint64_t>(snapshot.height);
    if (tile_count > UINT32_MAX
        || snapshot.tile_offsets.size() != tile_count + 1u) {
        return std::nullopt;
    }
    std::optional<uint32_t> result;
    for (const auto& hook : snapshot.hooks) {
        if (hook.occupant != door) { continue; }
        if (hook.tile_index >= tile_count) { return std::nullopt; }
        if (result && *result != hook.tile_index) { return std::nullopt; }
        result = hook.tile_index;
    }
    return result;
}

std::optional<AreaDoorHook> nearest_area_door_hook(
    const AreaDoorHookSnapshot& snapshot,
    glm::vec3 position,
    int32_t type,
    ObjectHandle exclude)
{
    constexpr float tile_size = 10.0f;
    if (snapshot.area.type != ObjectType::area
        || snapshot.width <= 0 || snapshot.height <= 0
        || snapshot.tile_offsets.size()
            != static_cast<size_t>(snapshot.width)
                    * static_cast<size_t>(snapshot.height)
                + 1u
        || type < k_area_door_any_hook_type || !finite(position)) {
        return std::nullopt;
    }

    const int32_t tile_x = static_cast<int32_t>(std::clamp(std::floor(position.x / tile_size),
        0.0f,
        static_cast<float>(snapshot.width - 1)));
    const int32_t tile_y = static_cast<int32_t>(std::clamp(std::floor(position.y / tile_size),
        0.0f,
        static_cast<float>(snapshot.height - 1)));
    float nearest_distance_squared = std::numeric_limits<float>::max();
    const AreaDoorHook* nearest = nullptr;
    for (int32_t y = std::max(0, tile_y - 1);
        y <= std::min(snapshot.height - 1, tile_y + 1);
        ++y) {
        for (int32_t x = std::max(0, tile_x - 1);
            x <= std::min(snapshot.width - 1, tile_x + 1);
            ++x) {
            const size_t tile_index = static_cast<size_t>(y * snapshot.width + x);
            const uint32_t first = snapshot.tile_offsets[tile_index];
            const uint32_t last = snapshot.tile_offsets[tile_index + 1u];
            if (first > last || last > snapshot.hooks.size()) {
                return std::nullopt;
            }
            for (uint32_t hook_index = first; hook_index < last; ++hook_index) {
                const auto& hook = snapshot.hooks[hook_index];
                if ((type != k_area_door_any_hook_type && hook.type != type)
                    || (hook.occupant.type != ObjectType::invalid
                        && hook.occupant != exclude)) {
                    continue;
                }
                const glm::vec2 delta{hook.position.x - position.x,
                    hook.position.y - position.y};
                const float distance_squared = glm::dot(delta, delta);
                if (distance_squared < nearest_distance_squared) {
                    nearest_distance_squared = distance_squared;
                    nearest = &hook;
                }
            }
        }
    }
    return nearest ? std::optional<AreaDoorHook>{*nearest} : std::nullopt;
}

bool resolve_area_door_hook_types(std::span<const int32_t> appearances,
    std::span<int32_t> output, std::string& diagnostic)
{
    ERRARE("[nwn1/door-hooks] resolve {} received appearances", appearances.size());
    diagnostic.clear();
    try {
        require_with_context(appearances.size() <= 4 && appearances.size() == output.size(), "Invalid door appearance batch size");
        require_with_context(std::ranges::all_of(appearances, [](int32_t appearance) { return appearance >= 0; }), "Invalid received door appearance");
        std::array<int32_t, 4> staged{};
        Vector<smalls::Value> args{smalls::Value::make_int(0)};
        for (size_t i = 0; i < appearances.size(); ++i) {
            args[0] = smalls::Value::make_int(appearances[i]);
            const auto type = bridge::call_nwn1_module_int("nwn1.doors", "toolset_hook_type_for_appearance", args);
            require_with_context(type && *type >= k_area_door_any_hook_type, "Door hook policy is unavailable");
            staged[i] = *type;
        }
        std::copy_n(staged.begin(), appearances.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        diagnostic = error_with_context(ex.what());
        return false;
    }
}

std::optional<int32_t> area_door_hook_type(ObjectHandle door)
{
    if (door.type != ObjectType::door || !kernel::objects().valid(door)) {
        return std::nullopt;
    }
    const Vector<smalls::Value> args{nwn1::bridge::make_object_arg(door)};
    const auto type = nwn1::bridge::call_nwn1_module_int(
        "nwn1.doors", "toolset_hook_type", args);
    return type && *type >= k_area_door_any_hook_type
        ? type
        : std::nullopt;
}

bool validate_area_door_hook_transforms(
    ObjectHandle area,
    std::span<const ObjectSpatialState> transforms,
    bool exclude_live_owners,
    std::string& diagnostic, std::span<const AreaTile> candidate_tiles)
{
    diagnostic.clear();
    constexpr float k_hook_epsilon_squared = 1.0e-6f;
    const auto* live_area = kernel::objects().get<Area>(area);
    if (!live_area) {
        diagnostic = "Door hook Area is invalid or stale";
        return false;
    }

    AreaDoorHookSnapshot snapshot;
    bool snapshot_ready = false;
    for (const auto& transform : transforms) {
        if (transform.owner.type != ObjectType::door) continue;
        if (!finite(transform.position) || !finite(transform.orientation)) {
            diagnostic = "Door transform contains nonfinite coordinates";
            return false;
        }
        const auto hook_type = area_door_hook_type(transform.owner);
        if (!hook_type) {
            diagnostic = "Door hook policy is invalid or unavailable";
            return false;
        }
        if (!snapshot_ready) {
            if (!build_area_door_hooks(*live_area, candidate_tiles.empty() ? std::span<const AreaTile>{live_area->tiles} : candidate_tiles, snapshot, diagnostic)) {
                return false;
            }
            snapshot_ready = true;
        }

        const ObjectHandle exclude = exclude_live_owners
            ? transform.owner
            : ObjectHandle{};
        const auto hook = nearest_area_door_hook(
            snapshot, transform.position, *hook_type, exclude);
        if (!hook) {
            diagnostic = "No compatible unoccupied door hook is available";
            return false;
        }
        const glm::vec3 position_delta = hook->position - transform.position;
        const glm::vec3 orientation_delta
            = hook->orientation - transform.orientation;
        if (glm::dot(position_delta, position_delta) > k_hook_epsilon_squared
            || glm::dot(orientation_delta, orientation_delta)
                > k_hook_epsilon_squared) {
            diagnostic = "Door transform does not match its door hook";
            return false;
        }
        const auto claimed = std::find_if(snapshot.hooks.begin(),
            snapshot.hooks.end(), [&hook](const AreaDoorHook& row) {
                return row.tile_index == hook->tile_index
                    && row.slot_index == hook->slot_index;
            });
        if (claimed == snapshot.hooks.end()) {
            diagnostic = "Door hook snapshot became inconsistent";
            return false;
        }
        claimed->occupant = transform.owner;
    }
    return true;
}

} // namespace nwn1
