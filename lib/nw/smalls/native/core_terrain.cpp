#include "../runtime.hpp"
#include "../stdlib.hpp"

#include "../../objects/AreaDoorHooks.hpp"
#include "../../objects/AreaDuplication.hpp"
#include "../../objects/AreaRegions.hpp"
#include "../../objects/AreaTileValidation.hpp"
#include "../../objects/AreaTransforms.hpp"
#include "../../objects/ObjectManager.hpp"
#include "../../util/error_context.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace nw::smalls {
namespace {
using namespace nw;

Value validate_rows(Value owners, Value cells, Value before, Value after, Value removed)
{
    auto& runtime = kernel::runtime();
    std::string error;
    auto outcome = ProfileValidationStatus::unavailable;
    ERRARE("[core/terrain-native] validate candidate columns");
    try {
        const auto array = [&](Value value, TypeID element) {
            require_with_context(value.storage == ValueStorage::heap && value.data.hptr.value,
                "Invalid tile column storage");
            const auto* result = runtime.get_array_typed(value.data.hptr);
            require_with_context(result && result->element_type() == element, "Invalid tile column type");
            return result;
        };
        const auto* owner_values = array(owners, runtime.object_type());
        const auto* cell_values = array(cells, runtime.int_type());
        const auto* before_values = array(before, runtime.int_type());
        const auto* after_values = array(after, runtime.int_type());
        const auto* removed_values = array(removed, runtime.object_type());
        require_with_context(removed_values->size() <= 128, "Tile removal context exceeds limit");
        const auto count = owner_values->size();
        require_with_context(count <= area_tile_fields_limit && cell_values->size() == count
                && before_values->size() == count * area_tile_field_count && after_values->size() == count * area_tile_field_count,
            "Invalid tile column lengths");
        const auto read = [&](const auto* values, size_t index) {
            Value value;
            require_with_context(values->get_value(index, value, runtime), "Cannot read tile column value");
            return value;
        };
        const auto tile = [&](const auto* values, size_t offset) {
            std::array<int32_t, area_tile_field_count> fields;
            for (size_t i = 0; i < fields.size(); ++i) {
                fields[i] = read(values, offset + i).data.ival;
                ERRARE("[core/terrain-native] field={} value={}", i, fields[i]);
                require_with_context(!area_tile_byte_field(static_cast<AreaTileField>(i)) || (fields[i] >= 0 && fields[i] <= UINT8_MAX),
                    "Tile byte field is outside native storage range");
            }
            return AreaTile{fields[0], fields[1], fields[2], uint8_t(fields[3]), uint8_t(fields[4]),
                uint8_t(fields[5]), uint8_t(fields[6]), uint8_t(fields[7]), uint8_t(fields[8]), uint8_t(fields[9]), uint32_t(fields[10])};
        };
        std::vector<AreaTileFieldRow> rows(count);
        size_t owner_count = 0;
        for (size_t i = 0; i < count; ++i) {
            auto& row = rows[i];
            row.owner = read(owner_values, i).data.oval;
            const auto cell = read(cell_values, i).data.ival;
            ERRARE("[core/terrain-native] row={} owner={} cell={}", i, row.owner.to_ull(), cell);
            require_with_context(cell >= 0, "Negative tile cell index");
            row.tile = uint32_t(cell);
            require_with_context(!i || std::tie(rows[i - 1].owner, rows[i - 1].tile) < std::tie(row.owner, row.tile),
                "Tile validation requires sorted unique owner/cell rows");
            if (!i || rows[i - 1].owner != row.owner) {
                require_with_context(++owner_count <= area_tile_field_owners_limit, "Tile validation exceeds owner limit");
            }
            row.before = tile(before_values, i * area_tile_field_count);
            row.after = tile(after_values, i * area_tile_field_count);
        }
        outcome = ProfileValidationStatus::accepted;
        for (size_t first = 0; first < rows.size();) {
            size_t end = first + 1;
            while (end < rows.size() && rows[end].owner == rows[first].owner) {
                ++end;
            }
            ERRARE("[core/terrain-native] owner={} first={} count={}", rows[first].owner.to_ull(), first, end - first);
            const auto* object = kernel::objects().get_object_base(rows[first].owner);
            const auto* area = object ? object->as_area() : nullptr;
            if (!area || area->handle() != rows[first].owner) {
                outcome = ProfileValidationStatus::conflict;
                error = error_with_context("Tile validation Area is unavailable");
                break;
            }
            std::vector<ObjectHandle> removed_doors;
            for (size_t i = 0; i < removed_values->size(); ++i) {
                const auto removed_object = read(removed_values, i).data.oval;
                if (removed_object.type != ObjectType::door) { continue; }
                if (std::ranges::any_of(area->doors, [&](const auto* door) { return door && door->handle() == removed_object; })) {
                    removed_doors.push_back(removed_object);
                }
            }
            const auto status = validate_area_tile_rows(*area, std::span{rows}.subspan(first, end - first), error, removed_doors);
            switch (status) {
            case AreaTileValidationStatus::valid:
                break;
            case AreaTileValidationStatus::invalid:
                outcome = ProfileValidationStatus::rejected;
                break;
            case AreaTileValidationStatus::stale:
                outcome = ProfileValidationStatus::conflict;
                break;
            case AreaTileValidationStatus::failed:
                outcome = ProfileValidationStatus::unavailable;
                break;
            }
            if (outcome != ProfileValidationStatus::accepted) { break; }
            first = end;
        }
    } catch (const std::exception& ex) {
        outcome = ProfileValidationStatus::unavailable;
        error = error_with_context(ex.what());
    }
    Runtime::ScopedRoots roots{runtime, 1};
    const auto message = Value::make_string(runtime.alloc_string(error));
    roots.add(message);
    const ScriptValidationResult result{int32_t(outcome), ScriptString{message.data.hptr}};
    return nw::smalls::detail::make_value(&runtime, result);
}
Value validate_insertions(ObjectHandle owner, Value objects, Value cells, Value after)
{
    auto& runtime = kernel::runtime();
    std::string error;
    auto outcome = ProfileValidationStatus::unavailable;
    ERRARE("[core/insertions] area={}", owner.to_ull());
    try {
        const auto* area = kernel::objects().get<Area>(owner);
        require_with_context(area, "Insertion Area is unavailable");
        const auto array = [&](Value value, TypeID element) {
            require_with_context(value.storage == ValueStorage::heap && value.data.hptr.value, "Invalid insertion column storage");
            const auto* result = runtime.get_array_typed(value.data.hptr);
            require_with_context(result && result->element_type() == element, "Invalid insertion column type");
            return result;
        };
        const auto* object_values = array(objects, runtime.object_type());
        const auto* cell_values = array(cells, runtime.int_type());
        const auto* after_values = array(after, runtime.int_type());
        require_with_context(object_values->size() <= 128 && cell_values->size() <= area_tile_fields_limit
                && after_values->size() == cell_values->size() * area_tile_field_count,
            "Invalid insertion column lengths");
        const auto read = [&](const auto* values, size_t index) {
            Value value;
            require_with_context(values->get_value(index, value, runtime), "Cannot read insertion column value");
            return value;
        };
        Vector<AreaTile> candidate;
        if (cell_values->size()) { candidate = area->tiles; }
        int32_t prior = -1;
        for (size_t i = 0; i < cell_values->size(); ++i) {
            const auto cell = read(cell_values, i).data.ival;
            require_with_context(cell > prior && size_t(cell) < candidate.size(), "Invalid sorted unique insertion cells");
            prior = cell;
            std::array<int32_t, area_tile_field_count> fields;
            for (size_t f = 0; f < fields.size(); ++f) {
                fields[f] = read(after_values, i * area_tile_field_count + f).data.ival;
                require_with_context(!area_tile_byte_field(static_cast<AreaTileField>(f)) || (fields[f] >= 0 && fields[f] <= UINT8_MAX), "Insertion tile byte is out of range");
            }
            candidate[cell] = AreaTile{fields[0], fields[1], fields[2], uint8_t(fields[3]), uint8_t(fields[4]),
                uint8_t(fields[5]), uint8_t(fields[6]), uint8_t(fields[7]), uint8_t(fields[8]), uint8_t(fields[9]), uint32_t(fields[10])};
        }
        std::vector<ObjectSpatialState> transforms;
        std::vector<ObjectHandle> unique;
        std::vector<glm::vec3> region_points;
        outcome = ProfileValidationStatus::accepted;
        for (size_t i = 0; i < object_values->size(); ++i) {
            const auto object = read(object_values, i).data.oval;
            ERRARE("[core/insertions] row={} object={}", i, object.to_ull());
            require_with_context(kernel::objects().valid(object)
                    && std::ranges::find(unique, object) == unique.end(),
                "Stale or repeated insertion root");
            unique.push_back(object);
            if (object.type == ObjectType::trigger || object.type == ObjectType::encounter) {
                const auto& components = kernel::objects().components();
                const auto* geometry = components.find_geometry(object);
                const auto* spatial = components.find_spatial(object);
                glm::mat4 transform{1.0f};
                if (!geometry || geometry->points.size() < 3 || geometry->points.size() > k_maximum_area_region_points
                    || !spatial || !build_area_object_world_transform({spatial->position, spatial->orientation, spatial->scale}, transform)) {
                    outcome = ProfileValidationStatus::rejected;
                    error = error_with_context("Region insertion has missing, oversized or invalid footprint data");
                    break;
                }
                region_points.clear();
                region_points.reserve(geometry->points.size());
                for (const auto point : geometry->points) {
                    region_points.push_back(glm::vec3{transform * glm::vec4{point, 1.0f}});
                }
                if (!validate_area_region_path(area->width, area->height, region_points, true, error)) {
                    outcome = ProfileValidationStatus::rejected;
                    error = error_with_context(error);
                    break;
                }
            }
            if (object.type != ObjectType::door) { continue; }
            const auto* spatial = kernel::objects().components().find_spatial(object);
            require_with_context(spatial, "Insertion door has no spatial data");
            transforms.push_back(*spatial);
        }
        if (outcome == ProfileValidationStatus::accepted && !validate_area_door_hook_transforms(owner, transforms, false, error, candidate)) {
            outcome = ProfileValidationStatus::rejected;
            error = error_with_context(error);
        }
    } catch (const std::exception& ex) {
        outcome = ProfileValidationStatus::unavailable;
        error = error_with_context(ex.what());
    }
    Runtime::ScopedRoots roots{runtime, 1};
    const auto message = Value::make_string(runtime.alloc_string(error));
    roots.add(message);
    const ScriptValidationResult result{int32_t(outcome), ScriptString{message.data.hptr}};
    return nw::smalls::detail::make_value(&runtime, result);
}
Value prepare_duplicates(ObjectHandle owner, Value sources, Value copies)
{
    auto& runtime = kernel::runtime();
    std::string error;
    auto outcome = ProfileValidationStatus::unavailable;
    ERRARE("[core/duplicates] area={}", owner.to_ull());
    try {
        const auto* area = kernel::objects().get<Area>(owner);
        require_with_context(area, "Duplicate Area is unavailable");
        const auto read = [&](Value value) {
            require_with_context(value.storage == ValueStorage::heap && value.data.hptr.value, "Invalid duplicate column storage");
            const auto* array = runtime.get_array_typed(value.data.hptr);
            require_with_context(array && array->element_type() == runtime.object_type() && array->size() <= 128,
                "Invalid duplicate column type or size");
            std::vector<ObjectHandle> result;
            result.reserve(array->size());
            for (size_t i = 0; i < array->size(); ++i) {
                Value row;
                require_with_context(array->get_value(i, row, runtime), "Cannot read duplicate column");
                result.push_back(row.data.oval);
            }
            return result;
        };
        const auto source_handles = read(sources);
        const auto copy_handles = read(copies);
        require_with_context(!source_handles.empty() && source_handles.size() == copy_handles.size(), "Invalid duplicate column lengths");
        auto& components = kernel::objects().components();
        std::vector<ObjectHandle> unique;
        for (size_t i = 0; i < source_handles.size(); ++i) {
            const auto source = source_handles[i], copy = copy_handles[i];
            require_with_context(kernel::objects().valid(source) && kernel::objects().valid(copy)
                    && source.type == copy.type && area_membership_index(source.type) < area_membership_types.size(),
                "Invalid duplicate source or copy");
            const auto* from = components.find_spatial(source);
            const auto* to = components.find_spatial(copy);
            require_with_context(from && from->area == owner.id && to && to->area == object_invalid,
                "Duplicate requires area sources and detached copies");
            unique.push_back(source);
            unique.push_back(copy);
        }
        std::sort(unique.begin(), unique.end());
        require_with_context(std::adjacent_find(unique.begin(), unique.end()) == unique.end(), "Duplicate roots alias or repeat");
        AreaDuplicatePlan plan;
        if (!plan_area_duplicate_placements(*area, source_handles, plan, error)) {
            outcome = ProfileValidationStatus::rejected;
        } else {
            for (size_t i = 0; i < copy_handles.size(); ++i) {
                const auto copy = copy_handles[i];
                ERRARE("[core/duplicates] row={} copy={}", i, copy.to_ull());
                require_with_context(components.set_position(copy, plan.poses[i].position)
                        && components.set_orientation(copy, plan.poses[i].orientation),
                    "Cannot prepare duplicate pose");
                if (copy.type != ObjectType::encounter) { continue; }
                const auto* geometry = components.find_geometry(copy);
                if (!geometry || geometry->spawn_points.empty()) { continue; }
                std::vector<ObjectSpawnPoint> translated{geometry->spawn_points.begin(), geometry->spawn_points.end()};
                for (auto& spawn : translated) {
                    spawn.position += plan.offset;
                }
                require_with_context(components.set_spawn_points(copy, translated), "Cannot prepare duplicate spawn points");
            }
            outcome = ProfileValidationStatus::accepted;
        }
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
    }
    Runtime::ScopedRoots roots{runtime, 1};
    const auto message = Value::make_string(runtime.alloc_string(error));
    roots.add(message);
    return nw::smalls::detail::make_value(&runtime, ScriptValidationResult{int32_t(outcome), ScriptString{message.data.hptr}});
}
Value prepare_placements(ObjectHandle owner, Value objects, Value poses)
{
    auto& runtime = kernel::runtime();
    std::string error;
    auto outcome = ProfileValidationStatus::unavailable;
    ERRARE("[core/placements] area={}", owner.to_ull());
    try {
        const auto* area = kernel::objects().get<Area>(owner);
        require_with_context(area && area->width > 0 && area->height > 0, "Placement Area is unavailable or empty");
        require_with_context(objects.storage == ValueStorage::heap && poses.storage == ValueStorage::heap,
            "Invalid placement column storage");
        const auto* handles = runtime.get_array_typed(objects.data.hptr);
        const auto* values = runtime.get_array_typed(poses.data.hptr);
        require_with_context(handles && values && handles->element_type() == runtime.object_type()
                && values->element_type() == runtime.float_type() && handles->size() <= 128 && values->size() == handles->size() * 9,
            "Invalid placement column shape");
        auto& components = kernel::objects().components();
        std::vector<ObjectSpatialState> planned;
        std::vector<std::vector<ObjectSpawnPoint>> spawns;
        AreaDoorHookSnapshot hooks;
        bool hooks_ready = false;
        const auto finite = [](glm::vec3 value) { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); };
        for (size_t i = 0; i < handles->size(); ++i) {
            Value handle;
            require_with_context(handles->get_value(i, handle, runtime), "Cannot read placement handle");
            ObjectSpatialState row;
            row.owner = handle.data.oval;
            ERRARE("[core/placements] row={} object={}", i, row.owner.to_ull());
            row.area = object_invalid;
            const auto* original = components.find_spatial(row.owner);
            require_with_context(kernel::objects().valid(row.owner) && original && original->area == object_invalid
                    && area_membership_index(row.owner.type) < area_membership_types.size()
                    && std::ranges::find(planned, row.owner, &ObjectSpatialState::owner) == planned.end(),
                "Placement requires unique detached roots");
            std::array<glm::vec3*, 3> vectors{&row.position, &row.orientation, &row.scale};
            for (size_t v = 0; v < vectors.size(); ++v) {
                for (int axis = 0; axis < 3; ++axis) {
                    Value value;
                    require_with_context(values->get_value(i * 9 + v * 3 + axis, value, runtime), "Cannot read placement pose");
                    (*vectors[v])[axis] = value.data.fval;
                }
            }
            require_with_context(finite(row.position) && finite(row.orientation) && finite(row.scale)
                    && row.scale.x > 0 && row.scale.y > 0 && row.scale.z > 0,
                "Invalid placement pose");
            outcome = ProfileValidationStatus::rejected;
            const auto* footprint = components.find_geometry(row.owner);
            require_with_context(!footprint || footprint->points.empty()
                    || row.owner.type == ObjectType::trigger || row.owner.type == ObjectType::encounter,
                "NWN placement geometry requires a trigger or encounter");
            require_with_context(row.position.x >= 0 && row.position.y >= 0
                    && row.position.x <= static_cast<float>(area->width) * 10.0f && row.position.y <= static_cast<float>(area->height) * 10.0f,
                "Placement lies outside Area bounds");
            if (row.owner.type == ObjectType::door) {
                if (!hooks_ready) {
                    require_with_context(build_area_door_hooks(*area, hooks, error), error);
                    hooks_ready = true;
                }
                const auto type = area_door_hook_type(row.owner);
                require_with_context(type.has_value(), "Door hook policy is unavailable");
                const auto hook = nearest_area_door_hook(hooks, row.position, *type);
                require_with_context(hook.has_value(), "No compatible unoccupied door hook is available for placement");
                const auto claimed = std::ranges::find_if(hooks.hooks, [&](const auto& candidate) {
                    return candidate.tile_index == hook->tile_index && candidate.slot_index == hook->slot_index;
                });
                require_with_context(claimed != hooks.hooks.end(), "Placement door hook became stale");
                claimed->occupant = row.owner;
                row.position = hook->position;
                row.orientation = hook->orientation;
            }
            spawns.emplace_back();
            if (row.owner.type == ObjectType::encounter) {
                const auto* geometry = components.find_geometry(row.owner);
                if (geometry) {
                    spawns.back().assign(geometry->spawn_points.begin(), geometry->spawn_points.end());
                    for (auto& point : spawns.back()) {
                        point.position += row.position - original->position;
                        require_with_context(finite(point.position), "Placement spawn position is not finite");
                    }
                }
            }
            planned.push_back(row);
            outcome = ProfileValidationStatus::unavailable;
        }
        // All policy checks and allocations precede writes; unexpected setter
        // failure still requires discarding this detached batch, never attachment.
        for (size_t i = 0; i < planned.size(); ++i) {
            const auto& row = planned[i];
            require_with_context(components.set_position(row.owner, row.position)
                    && components.set_orientation(row.owner, row.orientation) && components.set_scale(row.owner, row.scale),
                "Cannot prepare placement pose");
            if (row.owner.type == ObjectType::encounter) {
                require_with_context(components.set_spawn_points(row.owner, spawns[i]), "Cannot prepare placement spawn points");
            }
        }
        outcome = ProfileValidationStatus::accepted;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
    }
    Runtime::ScopedRoots roots{runtime, 1};
    const auto message = Value::make_string(runtime.alloc_string(error));
    roots.add(message);
    return nw::smalls::detail::make_value(&runtime, ScriptValidationResult{int32_t(outcome), ScriptString{message.data.hptr}});
}
} // namespace

void register_core_terrain(Runtime& runtime)
{
    if (runtime.get_native_module("core.terrain_native")) { return; }
    runtime.module("core.terrain_native").function("validate_rows", &validate_rows).function("validate_insertions", &validate_insertions).function("prepare_duplicates", &prepare_duplicates).function("prepare_placements", &prepare_placements).finalize();
}
} // namespace nw::smalls
