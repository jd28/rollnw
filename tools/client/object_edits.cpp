#include "object_edits.hpp"
#include <nw/compat/nwn1/creature_ability_loadout.hpp>

#include "../ui/object_details_protocol.hpp"
#include "area_door_hooks.hpp"
#include "area_navigation.hpp"
#include "area_regions.hpp"
#include "area_tile_edits.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaTransforms.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectAreaModuleEdits.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/ObjectText.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/string.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>

#include <fmt/format.h>

#include "object_edits_internal.hpp"

namespace nw::toolset {
using namespace object_edit_detail;

namespace object_edit_detail {
ObjectMutationState g_mutation_state;
} // namespace object_edit_detail

namespace {
std::vector<uint32_t> g_area_tile_mutation_indices;
} // namespace

namespace object_edit_detail {
PatchValues patch_values(const ObjectEditPatch& patch, ObjectEditDirection direction) noexcept
{
    return direction == ObjectEditDirection::forward
        ? PatchValues{patch.before, patch.after}
        : PatchValues{patch.after, patch.before};
}

PatchValues patch_values(const CreatureSpellEditRow& row, ObjectEditDirection direction) noexcept
{
    return direction == ObjectEditDirection::forward
        ? PatchValues{row.before, row.after}
        : PatchValues{row.after, row.before};
}

ObjectEditApplyResult edit_result(ObjectEditStatus status, std::string diagnostic)
{
    return {status, 0, std::move(diagnostic)};
}

bool valid_live_object(ObjectHandle object)
{
    return object.type != ObjectType::invalid
        && kernel::objects().get_object_base(object) != nullptr;
}
} // namespace object_edit_detail

namespace {
bool patch_key_less(ObjectEditKind kind, const ObjectEditPatch& lhs, const ObjectEditPatch& rhs) noexcept
{
    if (kind == ObjectEditKind::propset_int
        || kind == ObjectEditKind::propset_int_element) {
        if (lhs.propset_type != rhs.propset_type) {
            return lhs.propset_type < rhs.propset_type;
        }
        if (lhs.key != rhs.key) {
            return lhs.key < rhs.key;
        }
        if (kind == ObjectEditKind::propset_int_element) {
            return lhs.element_index < rhs.element_index;
        }
    }
    return lhs.key < rhs.key;
}

uint8_t* area_weather_boolean_field(
    AreaWeather& weather, uint32_t key) noexcept
{
    switch (static_cast<ObjectDetailsAreaWeatherField>(key)) {
    case ObjectDetailsAreaWeatherField::day_night_cycle:
        return &weather.day_night_cycle;
    case ObjectDetailsAreaWeatherField::is_night:
        return &weather.is_night;
    case ObjectDetailsAreaWeatherField::sun_shadows:
        return &weather.sun_shadows;
    case ObjectDetailsAreaWeatherField::moon_shadows:
        return &weather.moon_shadows;
    case ObjectDetailsAreaWeatherField::count:
        break;
    }
    return nullptr;
}

ObjectEditApplyResult validate_batch_shape(const ObjectEditBatch& batch)
{
    if (batch.patches.empty()) {
        return edit_result(ObjectEditStatus::empty, "Object edit batch is empty");
    }
    if (batch.kind != ObjectEditKind::propset_int
        && batch.kind != ObjectEditKind::propset_int_element
        && batch.kind != ObjectEditKind::area_weather_boolean
        && batch.kind != ObjectEditKind::area_color
        && batch.kind != ObjectEditKind::creature_feat
        && batch.kind != ObjectEditKind::creature_body_part
        && batch.kind != ObjectEditKind::creature_color
        && batch.kind != ObjectEditKind::creature_accessory
        && batch.kind != ObjectEditKind::creature_class_slot
        && batch.kind != ObjectEditKind::creature_class_level
        && batch.kind != ObjectEditKind::item_model_part
        && batch.kind != ObjectEditKind::item_color) {
        return edit_result(ObjectEditStatus::invalid_batch, "Object edit batch has an invalid edit kind");
    }

    const ObjectHandle object = batch.patches.front().object;
    if (!valid_live_object(object)) {
        return edit_result(ObjectEditStatus::invalid_batch, "Object edit target is invalid or stale");
    }

    if (std::any_of(batch.patches.begin(), batch.patches.end(), [object](const ObjectEditPatch& patch) {
            return patch.object != object;
        })) {
        return edit_result(ObjectEditStatus::invalid_batch, "Object edit batch contains multiple targets");
    }

    for (size_t i = 1; i < batch.patches.size(); ++i) {
        if (!patch_key_less(batch.kind, batch.patches[i - 1], batch.patches[i])) {
            return edit_result(
                ObjectEditStatus::invalid_batch, "Object edit patch keys must be strictly ordered and unique");
        }
    }

    return edit_result(ObjectEditStatus::success);
}

ObjectEditApplyResult validate_area_weather_edits(
    const ObjectEditBatch& batch, ObjectEditDirection direction)
{
    auto* area = kernel::objects().get<Area>(batch.patches.front().object);
    if (!area) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Area-weather edit target is invalid or stale");
    }
    for (const auto& patch : batch.patches) {
        const bool color = batch.kind == ObjectEditKind::area_color;
        const auto maximum = color ? 0xFFFFFF : 1;
        const auto member = color ? object_area_color_member(patch.key) : nullptr;
        const auto* flag = color ? nullptr : area_weather_boolean_field(area->weather, patch.key);
        if ((!member && !flag) || patch.element_index != -1
            || patch.before < 0 || patch.before > maximum
            || patch.after < 0 || patch.after > maximum || patch.before == patch.after) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Area-weather patch has invalid metadata");
        }
        const int32_t current = member ? static_cast<int32_t>((area->weather.*member) & 0xFFFFFFu) : *flag;
        if (current != patch_values(patch, direction).expected) {
            return edit_result(ObjectEditStatus::stale_value,
                "Area-weather value changed before the edit was applied");
        }
    }
    return edit_result(ObjectEditStatus::success);
}

ObjectEditApplyResult validate_propset_ints(
    smalls::Runtime& runtime, const ObjectEditBatch& batch, ObjectEditDirection direction)
{
    for (const auto& patch : batch.patches) {
        if (patch.element_index != -1) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Propset integer patch has an array element index");
        }
        const auto* definition = runtime.get_struct_def(patch.propset_type);
        if (!definition || !definition->is_propset || patch.key >= definition->field_count) {
            return edit_result(ObjectEditStatus::invalid_batch, "Propset integer patch has invalid field metadata");
        }

        const auto& field = definition->fields[patch.key];
        if (field.is_object_component_array || field.type_id != runtime.int_type()) {
            return edit_result(ObjectEditStatus::invalid_batch, "Propset integer patch targets a non-int field");
        }
        if (patch.before == patch.after) {
            return edit_result(ObjectEditStatus::invalid_batch, "Propset integer patch does not change its field");
        }

        const auto propset = runtime.find_propset_ref(patch.propset_type, patch.object);
        if (propset.type_id == smalls::invalid_type_id) {
            return edit_result(ObjectEditStatus::invalid_batch, "Propset integer patch targets a missing propset");
        }

        const auto current = runtime.read_value_field_at_offset(propset, field.offset, field.type_id);
        if (current.type_id != runtime.int_type()) {
            return edit_result(ObjectEditStatus::failed, "Propset integer field could not be read");
        }
        if (current.data.ival != patch_values(patch, direction).expected) {
            return edit_result(ObjectEditStatus::stale_value, "Propset integer field changed before the edit was applied");
        }
    }
    return edit_result(ObjectEditStatus::success);
}

ObjectEditApplyResult validate_propset_int_elements(
    smalls::Runtime& runtime, const ObjectEditBatch& batch, ObjectEditDirection direction)
{
    for (const auto& patch : batch.patches) {
        const auto* definition = runtime.get_struct_def(patch.propset_type);
        if (!definition || !definition->is_propset || patch.key >= definition->field_count
            || patch.element_index < 0 || patch.before == patch.after) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Propset integer element patch has invalid metadata");
        }

        const auto propset = runtime.find_propset_ref(patch.propset_type, patch.object);
        if (propset.type_id == smalls::invalid_type_id) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Propset integer element patch targets a missing propset");
        }

        int32_t current = 0;
        if (!runtime.read_propset_int_element(
                propset, patch.key, patch.element_index, current)) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Propset integer element patch targets a missing or non-int element");
        }
        if (current != patch_values(patch, direction).expected) {
            return edit_result(ObjectEditStatus::stale_value,
                "Propset integer element changed before the edit was applied");
        }
    }
    return edit_result(ObjectEditStatus::success);
}

bool read_creature_feat(smalls::Runtime& runtime, ObjectHandle object, uint32_t feat_id, bool& assigned)
{
    smalls::Value object_value = smalls::Value::make_object(object);
    object_value.type_id = runtime.object_subtype_for_tag(object.type);

    Vector<smalls::Value> args;
    args.push_back(object_value);
    args.push_back(smalls::Value::make_int(static_cast<int32_t>(feat_id)));
    const auto result = runtime.execute_script("nwn1.creature_state", "has_feat", args);
    if (!result.ok() || result.value.type_id != runtime.bool_type()) {
        return false;
    }
    assigned = result.value.data.bval;
    return true;
}

bool write_creature_feat(smalls::Runtime& runtime, const ObjectEditPatch& patch, int32_t replacement)
{
    smalls::Value object_value = smalls::Value::make_object(patch.object);
    object_value.type_id = runtime.object_subtype_for_tag(patch.object.type);

    Vector<smalls::Value> args;
    args.push_back(object_value);
    args.push_back(smalls::Value::make_int(static_cast<int32_t>(patch.key)));
    args.push_back(smalls::Value::make_bool(replacement != 0));
    const auto result = runtime.execute_script("nwn1.creature_state", "set_feat", args);
    return result.ok() && result.value.type_id == runtime.bool_type() && result.value.data.bval;
}

ObjectEditApplyResult validate_creature_feats(
    smalls::Runtime& runtime, const ObjectEditBatch& batch, ObjectEditDirection direction)
{
    for (const auto& patch : batch.patches) {
        if (patch.object.type != ObjectType::creature || patch.key > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
            || (patch.before != 0 && patch.before != 1) || (patch.after != 0 && patch.after != 1)
            || patch.before == patch.after) {
            return edit_result(ObjectEditStatus::invalid_batch, "Creature feat patch is invalid");
        }

        bool assigned = false;
        if (!read_creature_feat(runtime, patch.object, patch.key, assigned)) {
            return edit_result(ObjectEditStatus::failed, "Creature feat assignment could not be read");
        }
        if (assigned != (patch_values(patch, direction).expected != 0)) {
            return edit_result(ObjectEditStatus::stale_value, "Creature feat assignment changed before the edit was applied");
        }
    }
    return edit_result(ObjectEditStatus::success);
}
} // namespace

namespace object_edit_detail {
std::vector<int32_t> copy_script_int_array(
    smalls::Runtime& runtime, const smalls::ExecutionResult& result)
{
    auto* array = result.ok() ? runtime.get_array_typed(result.value.data.hptr) : nullptr;
    if (!array) {
        return {};
    }

    std::vector<int32_t> values;
    values.reserve(array->size());
    for (size_t index = 0; index < array->size(); ++index) {
        smalls::Value value;
        if (!array->get_value(index, value, runtime)
            || value.type_id != runtime.int_type()) {
            return {};
        }
        values.push_back(value.data.ival);
    }
    return values;
}

bool read_script_int_field(smalls::Runtime& runtime,
    const smalls::Value& row,
    std::string_view field,
    int32_t& output)
{
    if (row.storage != smalls::ValueStorage::heap || row.data.hptr.value == 0) {
        return false;
    }
    const auto value = runtime.read_struct_field(row.data.hptr, row.type_id, field);
    if (value.type_id != runtime.int_type()) {
        return false;
    }
    output = value.data.ival;
    return true;
}

bool read_script_string_field(smalls::Runtime& runtime,
    const smalls::Value& row,
    std::string_view field,
    std::string& output)
{
    if (row.storage != smalls::ValueStorage::heap || row.data.hptr.value == 0) {
        return false;
    }
    const auto value = runtime.read_struct_field(row.data.hptr, row.type_id, field);
    if (value.type_id != runtime.string_type()
        || value.storage != smalls::ValueStorage::heap) {
        return false;
    }
    output = value.data.hptr.value == 0
        ? std::string{}
        : std::string{runtime.get_string_view(value.data.hptr)};
    return true;
}

std::vector<int32_t> read_creature_int_values(
    smalls::Runtime& runtime, ObjectHandle object, std::string_view module, std::string_view function)
{
    if (object.type != ObjectType::creature || !valid_live_object(object)) {
        return {};
    }

    smalls::Value object_value = smalls::Value::make_object(object);
    object_value.type_id = runtime.object_subtype_for_tag(object.type);
    const auto result = runtime.execute_script(module, function, {object_value});
    return copy_script_int_array(runtime, result);
}
} // namespace object_edit_detail

namespace {
struct IndexedIntScriptArgs {
    smalls::Value indices;
    smalls::Value values;
};

std::optional<IndexedIntScriptArgs> make_indexed_int_script_args(
    smalls::Runtime& runtime, const ObjectEditBatch& batch, ObjectEditDirection direction)
{
    const auto array_type = runtime.type_id("array!(int)", false);
    if (array_type == smalls::invalid_type_id) {
        return std::nullopt;
    }
    const auto indices_ptr = runtime.create_array_typed(runtime.int_type(), batch.patches.size());
    const auto values_ptr = runtime.create_array_typed(runtime.int_type(), batch.patches.size());
    auto* indices = runtime.get_array_typed(indices_ptr);
    auto* values = runtime.get_array_typed(values_ptr);
    if (!indices || !values) {
        return std::nullopt;
    }

    for (const auto& patch : batch.patches) {
        if (patch.key > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
            return std::nullopt;
        }
        indices->append_value(smalls::Value::make_int(static_cast<int32_t>(patch.key)), runtime);
        values->append_value(
            smalls::Value::make_int(patch_values(patch, direction).replacement), runtime);
    }
    return IndexedIntScriptArgs{
        smalls::Value::make_heap(indices_ptr, array_type),
        smalls::Value::make_heap(values_ptr, array_type),
    };
}

bool execute_creature_indexed_ints(smalls::Runtime& runtime,
    const ObjectEditBatch& batch,
    ObjectEditDirection direction,
    std::string_view function)
{
    auto args = make_indexed_int_script_args(runtime, batch, direction);
    if (!args) {
        return false;
    }

    smalls::Value object = smalls::Value::make_object(batch.patches.front().object);
    object.type_id = runtime.object_subtype_for_tag(batch.patches.front().object.type);
    const auto result = runtime.execute_script(
        "nwn1.creature", function, {object, args->indices, args->values});
    return result.ok() && result.value.type_id == runtime.bool_type() && result.value.data.bval;
}

struct ItemVisualScriptArgs {
    smalls::Value keys;
    smalls::Value values;
};

std::optional<ItemVisualScriptArgs> make_item_visual_script_args(
    smalls::Runtime& runtime,
    const ObjectEditBatch& batch,
    ObjectEditDirection direction)
{
    const auto array_type = runtime.type_id("array!(int)", false);
    if (array_type == smalls::invalid_type_id) {
        return std::nullopt;
    }
    const auto keys_ptr = runtime.create_array_typed(runtime.int_type(), batch.patches.size());
    const auto values_ptr = runtime.create_array_typed(runtime.int_type(), batch.patches.size());
    auto* keys = runtime.get_array_typed(keys_ptr);
    auto* values = runtime.get_array_typed(values_ptr);
    if (!keys || !values) {
        return std::nullopt;
    }

    for (const auto& patch : batch.patches) {
        if (patch.key > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
            return std::nullopt;
        }
        keys->append_value(
            smalls::Value::make_int(static_cast<int32_t>(patch.key)), runtime);
        values->append_value(
            smalls::Value::make_int(patch_values(patch, direction).replacement), runtime);
    }
    return ItemVisualScriptArgs{
        smalls::Value::make_heap(keys_ptr, array_type),
        smalls::Value::make_heap(values_ptr, array_type),
    };
}

std::vector<int32_t> read_item_visual_values(smalls::Runtime& runtime,
    const ObjectEditBatch& batch,
    bool include_colors)
{
    auto args = make_item_visual_script_args(runtime, batch, ObjectEditDirection::forward);
    if (!args) {
        return {};
    }
    smalls::Value object = smalls::Value::make_object(batch.patches.front().object);
    object.type_id = runtime.object_subtype_for_tag(batch.patches.front().object.type);
    const auto result = include_colors
        ? runtime.execute_script("nwn1.item", "prepare_item_color_patch_values",
              {object, args->keys, args->values})
        : runtime.execute_script("nwn1.item", "prepare_item_model_parts",
              {object, args->keys, args->values});
    return copy_script_int_array(runtime, result);
}

bool execute_item_visual_values(smalls::Runtime& runtime,
    const ObjectEditBatch& batch,
    ObjectEditDirection direction,
    bool include_colors)
{
    auto args = make_item_visual_script_args(runtime, batch, direction);
    if (!args) {
        return false;
    }
    smalls::Value object = smalls::Value::make_object(batch.patches.front().object);
    object.type_id = runtime.object_subtype_for_tag(batch.patches.front().object.type);
    const auto result = include_colors
        ? runtime.execute_script("nwn1.item", "set_item_color_patch_values",
              {object, args->keys, args->values})
        : runtime.execute_script("nwn1.item", "set_item_model_parts",
              {object, args->keys, args->values});
    return result.ok() && result.value.type_id == runtime.bool_type()
        && result.value.data.bval;
}

ObjectEditApplyResult validate_item_visuals(smalls::Runtime& runtime,
    const ObjectEditBatch& batch,
    ObjectEditDirection direction,
    bool include_colors)
{
    const auto object = batch.patches.front().object;
    if (object.type != ObjectType::item) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Item visual patch targets a non-Item");
    }
    for (const auto& patch : batch.patches) {
        if (patch.before == patch.after
            || patch.key > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Item visual patch has an invalid transaction key");
        }
    }
    const auto current = read_item_visual_values(runtime, batch, include_colors);
    if (current.size() != batch.patches.size()) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Item visual patch was rejected by Smalls policy");
    }
    for (size_t index = 0; index < batch.patches.size(); ++index) {
        if (current[index] != patch_values(batch.patches[index], direction).expected) {
            return edit_result(ObjectEditStatus::stale_value,
                "Item visual value changed before the edit was applied");
        }
    }
    return edit_result(ObjectEditStatus::success);
}

ObjectEditApplyResult validate_creature_body_parts(
    smalls::Runtime& runtime, const ObjectEditBatch& batch, ObjectEditDirection direction)
{
    const auto object = batch.patches.front().object;
    if (object.type != ObjectType::creature) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Creature body-part patch targets a non-Creature");
    }

    const auto current = read_creature_int_values(
        runtime, object, "nwn1.creature_state", "get_body_parts");
    if (current.empty()) {
        return edit_result(ObjectEditStatus::failed,
            "Creature body-part values could not be read");
    }
    for (const auto& patch : batch.patches) {
        if (patch.key >= current.size() || patch.before == patch.after) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Creature body-part patch is invalid");
        }
        if (current[patch.key] != patch_values(patch, direction).expected) {
            return edit_result(ObjectEditStatus::stale_value,
                "Creature body-part value changed before the edit was applied");
        }
    }
    const auto opposite = direction == ObjectEditDirection::forward
        ? ObjectEditDirection::inverse
        : ObjectEditDirection::forward;
    if (!execute_creature_indexed_ints(runtime, batch, direction, "can_set_body_parts")
        || !execute_creature_indexed_ints(runtime, batch, opposite, "can_set_body_parts")) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Smalls rejected the Creature body-part batch");
    }
    return edit_result(ObjectEditStatus::success);
}

ObjectEditApplyResult validate_creature_colors(
    smalls::Runtime& runtime, const ObjectEditBatch& batch, ObjectEditDirection direction)
{
    const auto object = batch.patches.front().object;
    if (object.type != ObjectType::creature) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Creature color patch targets a non-Creature");
    }

    const auto current = read_creature_int_values(
        runtime, object, "nwn1.creature_state", "get_colors");
    if (current.empty()) {
        return edit_result(ObjectEditStatus::failed,
            "Creature color values could not be read");
    }
    for (const auto& patch : batch.patches) {
        if (patch.key >= current.size() || patch.before == patch.after) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Creature color patch is invalid");
        }
        if (current[patch.key] != patch_values(patch, direction).expected) {
            return edit_result(ObjectEditStatus::stale_value,
                "Creature color value changed before the edit was applied");
        }
    }
    const auto opposite = direction == ObjectEditDirection::forward
        ? ObjectEditDirection::inverse
        : ObjectEditDirection::forward;
    if (!execute_creature_indexed_ints(runtime, batch, direction, "can_set_colors")
        || !execute_creature_indexed_ints(runtime, batch, opposite, "can_set_colors")) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Smalls rejected the Creature color batch");
    }
    return edit_result(ObjectEditStatus::success);
}

ObjectEditApplyResult validate_creature_accessories(
    smalls::Runtime& runtime, const ObjectEditBatch& batch, ObjectEditDirection direction)
{
    const auto object = batch.patches.front().object;
    if (object.type != ObjectType::creature) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Creature accessory patch targets a non-Creature");
    }

    const auto current = read_creature_int_values(
        runtime, object, "nwn1.creature_state", "get_accessories");
    if (current.empty()) {
        return edit_result(ObjectEditStatus::failed,
            "Creature accessory values could not be read");
    }
    for (const auto& patch : batch.patches) {
        if (patch.key >= current.size() || patch.before == patch.after) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Creature accessory patch is invalid");
        }
        if (current[patch.key] != patch_values(patch, direction).expected) {
            return edit_result(ObjectEditStatus::stale_value,
                "Creature accessory value changed before the edit was applied");
        }
    }
    const auto opposite = direction == ObjectEditDirection::forward
        ? ObjectEditDirection::inverse
        : ObjectEditDirection::forward;
    if (!execute_creature_indexed_ints(runtime, batch, direction, "can_set_accessories")
        || !execute_creature_indexed_ints(runtime, batch, opposite, "can_set_accessories")) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Smalls rejected the Creature accessory batch");
    }
    return edit_result(ObjectEditStatus::success);
}

ObjectEditApplyResult validate_creature_classes(
    smalls::Runtime& runtime, const ObjectEditBatch& batch, ObjectEditDirection direction)
{
    const bool slots = batch.kind == ObjectEditKind::creature_class_slot;
    const char* validator = slots ? "can_set_class_slots" : "can_set_class_levels";
    const auto object = batch.patches.front().object;
    if (object.type != ObjectType::creature) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Creature class patch targets a non-Creature");
    }

    const auto current = read_creature_int_values(
        runtime, object, "nwn1.creature", slots ? "get_class_slots" : "get_class_slot_levels");
    if (current.size() != (slots ? 16 : 8)) {
        return edit_result(ObjectEditStatus::failed,
            "Creature classes could not be read");
    }
    for (const auto& patch : batch.patches) {
        const int64_t difference = static_cast<int64_t>(patch.after) - patch.before;
        if (patch.key >= current.size() || patch.before == patch.after
            || (!slots && difference != -1 && difference != 1)) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Creature class patch is invalid");
        }
        if (current[patch.key] != patch_values(patch, direction).expected) {
            return edit_result(ObjectEditStatus::stale_value,
                "Creature class changed before the edit was applied");
        }
    }
    const auto opposite = direction == ObjectEditDirection::forward
        ? ObjectEditDirection::inverse
        : ObjectEditDirection::forward;
    if (!execute_creature_indexed_ints(runtime, batch, direction, validator)
        || !execute_creature_indexed_ints(runtime, batch, opposite, validator)) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Smalls rejected the Creature class batch");
    }
    return edit_result(ObjectEditStatus::success);
}
} // namespace

namespace object_edit_detail {
bool write_propset_int(smalls::Runtime& runtime, const ObjectEditPatch& patch, int32_t replacement)
{
    const auto* definition = runtime.get_struct_def(patch.propset_type);
    if (!definition || patch.key >= definition->field_count) {
        return false;
    }
    const auto& field = definition->fields[patch.key];
    const auto propset = runtime.find_propset_ref(patch.propset_type, patch.object);
    return patch.element_index == -1
        && propset.type_id != smalls::invalid_type_id
        && runtime.write_value_field_at_offset(
            propset, field.offset, runtime.int_type(), smalls::Value::make_int(replacement));
}
} // namespace object_edit_detail

namespace {
bool write_propset_int_element(
    smalls::Runtime& runtime, const ObjectEditPatch& patch, int32_t replacement)
{
    const auto propset = runtime.find_propset_ref(patch.propset_type, patch.object);
    return patch.element_index >= 0
        && propset.type_id != smalls::invalid_type_id
        && runtime.write_propset_int_element(
            propset, patch.key, patch.element_index, replacement);
}

bool write_patch(smalls::Runtime& runtime,
    ObjectEditKind kind,
    const ObjectEditPatch& patch,
    ObjectEditDirection direction)
{
    const int32_t replacement = patch_values(patch, direction).replacement;
    switch (kind) {
    case ObjectEditKind::propset_int:
        return write_propset_int(runtime, patch, replacement);
    case ObjectEditKind::propset_int_element:
        return write_propset_int_element(runtime, patch, replacement);
    case ObjectEditKind::area_color: {
        auto* area = kernel::objects().get<Area>(patch.object);
        const auto member = object_area_color_member(patch.key);
        if (!area || !member || replacement < 0 || replacement > 0xFFFFFF) { return false; }
        area->weather.*member = static_cast<uint32_t>(replacement);
        return true;
    }
    case ObjectEditKind::area_weather_boolean: {
        auto* area = kernel::objects().get<Area>(patch.object);
        auto* field = area
            ? area_weather_boolean_field(area->weather, patch.key)
            : nullptr;
        if (!field || (replacement != 0 && replacement != 1)) {
            return false;
        }
        *field = static_cast<uint8_t>(replacement);
        return true;
    }
    case ObjectEditKind::creature_feat:
        return write_creature_feat(runtime, patch, replacement);
    case ObjectEditKind::creature_body_part:
    case ObjectEditKind::creature_color:
    case ObjectEditKind::creature_accessory:
    case ObjectEditKind::creature_class_slot:
    case ObjectEditKind::creature_class_level:
    case ObjectEditKind::item_model_part:
    case ObjectEditKind::item_color:
        return false;
    }
    return false;
}
} // namespace

namespace object_edit_detail {
void mark_context_dirty(CommandContext& context)
{
    if (context.workspace && !context.active_tab_id.empty()) {
        context.workspace->set_tab_dirty(context.active_tab_id, true);
    }
}

CommandResult command_edit_result(CommandStatus status, std::string message, CommandOutputChannel channel)
{
    CommandResult result;
    result.status = status;
    result.message = std::move(message);
    result.output_channel = channel;
    return result;
}
} // namespace object_edit_detail

namespace {
// Cold authoring transaction. History owns the class patches and two contiguous
// loadout snapshots, shared by undo/redo. No live component pointer survives a call.
struct CreatureClassEdits {
    ObjectEditBatch classes;
    Vector<ObjectAbilityLoadoutEntry> before;
    Vector<ObjectAbilityLoadoutEntry> after;
};

ObjectEditApplyResult apply_creature_class_edits(
    const CreatureClassEdits& edit, ObjectEditDirection direction)
{
    auto& runtime = kernel::runtime();
    auto validation = validate_batch_shape(edit.classes);
    if (!validation.ok()) { return validation; }
    validation = validate_creature_classes(runtime, edit.classes, direction);
    if (!validation.ok()) { return validation; }

    const auto object = edit.classes.patches.front().object;
    ObjectAbilityAssignment row;
    row.owner = object;
    row.expected = direction == ObjectEditDirection::forward ? edit.before : edit.after;
    row.desired = direction == ObjectEditDirection::forward ? edit.after : edit.before;
    std::string error;
    const auto type = runtime.type_id("nwn1.propsets.CreatureLevels", false);
    const auto* definition = runtime.get_struct_def(type);
    if (!definition) { return edit_result(ObjectEditStatus::failed, "Creature class schema is unavailable"); }
    const std::array requests{
        smalls::PropsetFieldRequest{type, definition->field_index("classes")},
        smalls::PropsetFieldRequest{type, definition->field_index("class_levels")}};
    smalls::PropsetFieldBindings fields;
    smalls::PropsetSnapshot expected;
    const std::array selections{
        smalls::PropsetFieldSelection{object, 0, 0, 8},
        smalls::PropsetFieldSelection{object, 1, 0, 8}};
    if (!runtime.describe_propset_fields(requests, fields, error)
        || !runtime.capture_propset_fields(fields, selections, expected, error)) {
        return edit_result(ObjectEditStatus::failed, std::move(error));
    }
    if (expected.fields.size() != 2 || expected.integers.size() != 16
        || expected.fields[0].count != 8 || expected.fields[1].count != 8) {
        return edit_result(ObjectEditStatus::failed, "Creature class array layout changed");
    }
    auto desired = expected;
    for (const auto& patch : edit.classes.patches) {
        const auto column = patch.key % 2;
        const auto index = expected.fields[column].offset + patch.key / 2;
        const auto values = patch_values(patch, direction);
        if (expected.integers[index] != values.expected) {
            return edit_result(ObjectEditStatus::stale_value, "Creature class changed before publication");
        }
        desired.integers[index] = values.replacement;
    }
    PreparedObjectFields prepared;
    if (!nwn1::prepare_creature_spellbooks({&row, 1}, fields, expected, desired, prepared, error)) {
        return edit_result(ObjectEditStatus::stale_value, std::move(error));
    }
    if (!publish_object_fields(runtime, kernel::strings(), std::move(prepared))) {
        return edit_result(ObjectEditStatus::failed, "Prepared class spellbook publication failed");
    }
    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::properties;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
    g_mutation_state.object = object;
    g_mutation_state.area = ObjectHandle{};
    return {ObjectEditStatus::success, static_cast<uint32_t>(edit.classes.patches.size()), {}};
}

CommandResult replay_creature_class_edits(const CreatureClassEdits& edit,
    ObjectEditDirection direction, std::string_view label, CommandContext& context)
{
    auto applied = apply_creature_class_edits(edit, direction);
    if (!applied.ok()) {
        return command_edit_result(CommandStatus::rejected, std::move(applied.diagnostic), CommandOutputChannel::warn);
    }
    mark_context_dirty(context);
    return command_edit_result(CommandStatus::success, std::string{label}, CommandOutputChannel::none);
}

CommandResult replay_object_edits(
    const ObjectEditBatch& batch, ObjectEditDirection direction, std::string_view label, CommandContext& context)
{
    auto applied = apply_object_edits(kernel::runtime(), batch, direction);
    if (!applied.ok()) {
        return command_edit_result(CommandStatus::failed,
            applied.diagnostic.empty() ? "Object edit failed" : std::move(applied.diagnostic),
            CommandOutputChannel::error);
    }
    mark_context_dirty(context);
    return command_edit_result(CommandStatus::success, std::string{label}, CommandOutputChannel::none);
}
} // namespace

ObjectEditApplyResult apply_object_edits(
    smalls::Runtime& runtime, const ObjectEditBatch& batch, ObjectEditDirection direction)
{
    auto validation = validate_batch_shape(batch);
    if (!validation.ok()) {
        return validation;
    }

    switch (batch.kind) {
    case ObjectEditKind::propset_int:
        validation = validate_propset_ints(runtime, batch, direction);
        break;
    case ObjectEditKind::propset_int_element:
        validation = validate_propset_int_elements(runtime, batch, direction);
        break;
    case ObjectEditKind::area_weather_boolean:
    case ObjectEditKind::area_color:
        validation = validate_area_weather_edits(batch, direction);
        break;
    case ObjectEditKind::creature_feat:
        validation = validate_creature_feats(runtime, batch, direction);
        break;
    case ObjectEditKind::creature_body_part:
        validation = validate_creature_body_parts(runtime, batch, direction);
        break;
    case ObjectEditKind::creature_color:
        validation = validate_creature_colors(runtime, batch, direction);
        break;
    case ObjectEditKind::creature_accessory:
        validation = validate_creature_accessories(runtime, batch, direction);
        break;
    case ObjectEditKind::creature_class_slot:
    case ObjectEditKind::creature_class_level:
        validation = validate_creature_classes(runtime, batch, direction);
        break;
    case ObjectEditKind::item_model_part:
        validation = validate_item_visuals(runtime, batch, direction, false);
        break;
    case ObjectEditKind::item_color:
        validation = validate_item_visuals(runtime, batch, direction, true);
        break;
    }
    if (!validation.ok()) {
        return validation;
    }

    uint32_t applied_count = 0;
    if (batch.kind == ObjectEditKind::creature_body_part
        || batch.kind == ObjectEditKind::creature_color
        || batch.kind == ObjectEditKind::creature_accessory
        || batch.kind == ObjectEditKind::creature_class_slot
        || batch.kind == ObjectEditKind::creature_class_level
        || batch.kind == ObjectEditKind::item_model_part
        || batch.kind == ObjectEditKind::item_color) {
        const char* function = nullptr;
        const char* diagnostic = nullptr;
        if (batch.kind == ObjectEditKind::item_model_part
            || batch.kind == ObjectEditKind::item_color) {
            const bool color = batch.kind == ObjectEditKind::item_color;
            if (!execute_item_visual_values(runtime, batch, direction, color)) {
                return edit_result(ObjectEditStatus::failed,
                    color
                        ? "Item color write failed; Smalls restored the prior values"
                        : "Item model-part write failed; Smalls restored the prior values");
            }
            applied_count = static_cast<uint32_t>(batch.patches.size());
        } else if (batch.kind == ObjectEditKind::creature_body_part) {
            function = "set_body_parts";
            diagnostic = "Creature body-part write failed; Smalls restored the prior values";
        } else if (batch.kind == ObjectEditKind::creature_color) {
            function = "set_colors";
            diagnostic = "Creature color write failed; Smalls restored the prior values";
        } else if (batch.kind == ObjectEditKind::creature_accessory) {
            function = "set_accessories";
            diagnostic = "Creature accessory write failed; Smalls restored the prior values";
        } else if (batch.kind == ObjectEditKind::creature_class_slot) {
            function = "set_class_slots";
            diagnostic = "Creature class write failed";
        } else {
            function = "set_class_levels";
            diagnostic = "Creature class-level write failed; Smalls restored the prior values";
        }
        if (function
            && !execute_creature_indexed_ints(runtime, batch, direction, function)) {
            return edit_result(ObjectEditStatus::failed, diagnostic);
        }
        if (function) {
            applied_count = static_cast<uint32_t>(batch.patches.size());
        }
    } else {
        for (const auto& patch : batch.patches) {
            if (!write_patch(runtime, batch.kind, patch, direction)) {
                const auto rollback_direction = direction == ObjectEditDirection::forward
                    ? ObjectEditDirection::inverse
                    : ObjectEditDirection::forward;
                while (applied_count > 0) {
                    --applied_count;
                    write_patch(runtime, batch.kind, batch.patches[applied_count], rollback_direction);
                }
                return edit_result(
                    ObjectEditStatus::failed, "Object edit write failed; applied patches were rolled back");
            }
            ++applied_count;
        }
    }

    const bool sound_visual = batch.kind == ObjectEditKind::propset_int
        && batch.patches.front().object.type == ObjectType::sound
        && std::ranges::any_of(batch.patches, [&runtime](const auto& patch) {
               const auto* definition = runtime.get_struct_def(patch.propset_type);
               return definition && (patch.key == definition->field_index("positional") || patch.key == definition->field_index("random_position"));
           });
    const bool detail_visual = batch.kind == ObjectEditKind::creature_body_part
        || batch.kind == ObjectEditKind::creature_color
        || batch.kind == ObjectEditKind::creature_accessory
        || batch.kind == ObjectEditKind::item_model_part
        || batch.kind == ObjectEditKind::item_color;
    ++g_mutation_state.epoch;
    const bool lighting = batch.kind == ObjectEditKind::area_weather_boolean || batch.kind == ObjectEditKind::area_color;
    g_mutation_state.kind = lighting
        ? ObjectMutationKind::area_lighting
        : sound_visual || detail_visual
        ? ObjectMutationKind::visual
        : ObjectMutationKind::properties;
    g_mutation_state.visual_kind = sound_visual
        ? ObjectVisualMutationKind::base_appearance
        : detail_visual
        ? ObjectVisualMutationKind::detail
        : ObjectVisualMutationKind::none;
    g_mutation_state.object = batch.patches.front().object;
    g_mutation_state.area = lighting
        ? batch.patches.front().object
        : ObjectHandle{};
    return {ObjectEditStatus::success, applied_count, {}};
}

CommandResult commit_creature_class_edits(ObjectEditBatch batch, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (context.workspace) {
        const auto* tab = context.workspace->active_tab();
        if (tab && tab->kind != WorkspaceTabKind::preview && tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Class editing is only available in blueprint preview and area tabs", CommandOutputChannel::warn);
        }
    }
    const auto shape = validate_batch_shape(batch);
    if (!shape.ok() || batch.kind != ObjectEditKind::creature_class_slot) {
        return command_edit_result(CommandStatus::rejected, "Invalid Creature class edit batch", CommandOutputChannel::warn);
    }
    auto& runtime = kernel::runtime();
    const auto valid = validate_creature_classes(runtime, batch, ObjectEditDirection::forward);
    if (!valid.ok()) {
        return command_edit_result(CommandStatus::rejected, valid.diagnostic, CommandOutputChannel::warn);
    }
    const auto object = batch.patches.front().object;
    auto candidate = editable_creature_class_slots(runtime, object);
    for (const auto& patch : batch.patches) {
        candidate[patch.key] = patch.after;
    }
    auto edit = std::make_shared<CreatureClassEdits>();
    edit->classes = std::move(batch);
    ObjectAbilityAssignment captured;
    std::string capture_error;
    if (!nwn1::capture_creature_spellbooks({&object, 1}, {&captured, 1}, capture_error)) {
        return command_edit_result(CommandStatus::rejected, std::move(capture_error), CommandOutputChannel::warn);
    }
    edit->before = std::move(captured.expected);
    edit->after = edit->before;
    std::erase_if(edit->after, [&](const auto& spell) {
        // Remove only sources whose class was removed from the complete batch.
        // Class swaps retain both sources. Other classes' spell records survive.
        for (const auto& patch : edit->classes.patches) {
            if (patch.key % 2 != 0 || patch.before < 0 || patch.before != spell.source) { continue; }
            for (size_t field = 0; field < candidate.size(); field += 2) {
                if (candidate[field] == spell.source) { return false; }
            }
            return true;
        }
        return false;
    });
    auto result = replay_creature_class_edits(*edit, ObjectEditDirection::forward, label, context);
    if (!result.ok()) { return result; }
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [edit, label](CommandContext& undo_context) {
        return replay_creature_class_edits(*edit, ObjectEditDirection::inverse, "Undo " + label, undo_context);
    };
    action->redo = [edit, label](CommandContext& redo_context) {
        return replay_creature_class_edits(*edit, ObjectEditDirection::forward, "Redo " + label, redo_context);
    };
    result.undo_action = std::move(action);
    return result;
}

CommandResult commit_object_edits(ObjectEditBatch batch, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (active_tab
            && active_tab->kind != WorkspaceTabKind::preview
            && active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Object editing is only available in blueprint preview and area tabs",
                CommandOutputChannel::warn);
        }
    }

    auto applied = apply_object_edits(kernel::runtime(), batch, ObjectEditDirection::forward);
    if (applied.status == ObjectEditStatus::empty) {
        return command_edit_result(CommandStatus::noop, std::move(applied.diagnostic), CommandOutputChannel::none);
    }
    if (!applied.ok()) {
        const bool internal_failure = applied.status == ObjectEditStatus::failed;
        return command_edit_result(internal_failure ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty() ? (internal_failure ? "Object edit failed" : "Object edit rejected")
                                       : std::move(applied.diagnostic),
            internal_failure ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [batch, label](CommandContext& undo_context) {
        return replay_object_edits(batch, ObjectEditDirection::inverse, "Undo " + label, undo_context);
    };
    action->redo = [batch = std::move(batch), label](CommandContext& redo_context) {
        return replay_object_edits(batch, ObjectEditDirection::forward, "Redo " + label, redo_context);
    };
    result.undo_action = std::move(action);
    return result;
}

ObjectEditApplyResult apply_object_locstring_edits(smalls::Runtime& runtime,
    ObjectLocStringEditBatch& batch, ObjectEditDirection direction)
{
    if (direction != ObjectEditDirection::forward && direction != ObjectEditDirection::inverse) {
        return edit_result(ObjectEditStatus::invalid_batch, "Localized-string edit direction is invalid");
    }
    if (!std::ranges::all_of(batch.rows, [&](const auto& row) { return row.target.object == batch.object; })) {
        return edit_result(ObjectEditStatus::invalid_batch, "Localized-string UI edits require one owner");
    }
    if (!batch.service_generation) { batch.service_generation = kernel::services().generation(); }
    auto applied = nw::apply_object_locstrings(runtime, batch.rows,
        direction == ObjectEditDirection::inverse, batch.service_generation);
    ObjectEditStatus status = ObjectEditStatus::failed;
    switch (applied.status) {
    case ObjectTextStatus::success:
        status = ObjectEditStatus::success;
        break;
    case ObjectTextStatus::empty:
        status = ObjectEditStatus::empty;
        break;
    case ObjectTextStatus::invalid_batch:
        status = ObjectEditStatus::invalid_batch;
        break;
    case ObjectTextStatus::stale_value:
        status = ObjectEditStatus::stale_value;
        break;
    case ObjectTextStatus::failed:
        break;
    }
    if (status == ObjectEditStatus::success) {
        ++g_mutation_state.epoch;
        g_mutation_state.kind = ObjectMutationKind::properties;
        g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
        g_mutation_state.object = batch.object;
    }
    return {status, applied.applied_count, std::move(applied.diagnostic)};
}

CommandResult commit_object_locstring_edits(ObjectLocStringEditBatch batch,
    std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (context.workspace) {
        const auto* tab = context.workspace->active_tab();
        const bool module_home = tab
            && tab->kind == WorkspaceTabKind::home
            && batch.object.type == ObjectType::module;
        if (!tab || (!module_home && tab->kind != WorkspaceTabKind::preview && tab->kind != WorkspaceTabKind::area)) {
            return command_edit_result(CommandStatus::rejected,
                "Localized-string editing requires its preview, area, or module Home tab",
                CommandOutputChannel::warn);
        }
    }
    auto applied = apply_object_locstring_edits(
        kernel::runtime(), batch, ObjectEditDirection::forward);
    if (applied.status == ObjectEditStatus::empty) {
        return command_edit_result(CommandStatus::noop,
            std::move(applied.diagnostic), CommandOutputChannel::none);
    }
    if (!applied.ok()) {
        return command_edit_result(
            applied.status == ObjectEditStatus::failed
                ? CommandStatus::failed
                : CommandStatus::rejected,
            applied.diagnostic, applied.status == ObjectEditStatus::failed ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(
        CommandStatus::success, label, CommandOutputChannel::none);
    auto shared_batch = std::make_shared<ObjectLocStringEditBatch>(
        std::move(batch));
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [shared_batch, label](CommandContext& undo_context) {
        const auto replayed = apply_object_locstring_edits(kernel::runtime(),
            *shared_batch, ObjectEditDirection::inverse);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::rejected,
                replayed.diagnostic, CommandOutputChannel::warn);
        }
        mark_context_dirty(undo_context);
        return command_edit_result(CommandStatus::success,
            "Undo " + label, CommandOutputChannel::none);
    };
    action->redo = [shared_batch, label](CommandContext& redo_context) {
        const auto replayed = apply_object_locstring_edits(kernel::runtime(),
            *shared_batch, ObjectEditDirection::forward);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::rejected,
                replayed.diagnostic, CommandOutputChannel::warn);
        }
        mark_context_dirty(redo_context);
        return command_edit_result(CommandStatus::success,
            "Redo " + label, CommandOutputChannel::none);
    };
    result.undo_action = std::move(action);
    return result;
}

std::vector<int32_t> editable_creature_class_slots(
    smalls::Runtime& runtime, ObjectHandle object)
{
    return read_creature_int_values(
        runtime, object, "nwn1.creature", "get_class_slots");
}

std::vector<int32_t> editable_creature_class_levels(
    smalls::Runtime& runtime, ObjectHandle object)
{
    return read_creature_int_values(
        runtime, object, "nwn1.creature", "get_class_slot_levels");
}

ObjectMutationState object_mutation_state() noexcept
{
    auto result = g_mutation_state;
    result.area_tile_indices
        = result.kind == ObjectMutationKind::area_tiles
        ? std::span<const uint32_t>{g_area_tile_mutation_indices}
        : std::span<const uint32_t>{};
    return result;
}

void publish_area_structure_changes(ObjectHandle area, ObjectHandle selection) noexcept
{
    ++g_mutation_state.epoch;
    ++g_mutation_state.area_structure_epoch;
    g_mutation_state.kind = ObjectMutationKind::structure;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
    g_mutation_state.area = area;
    g_mutation_state.object = selection;
}

void publish_area_tile_changes(
    ObjectHandle area, std::span<const AreaTileEditRow> rows) noexcept
{
    try {
        g_area_tile_mutation_indices.clear();
        g_area_tile_mutation_indices.reserve(rows.size());
        for (const auto& row : rows) {
            g_area_tile_mutation_indices.push_back(row.tile_index);
        }
    } catch (const std::bad_alloc&) {
        publish_area_structure_changes(area, ObjectHandle{});
        return;
    } catch (const std::length_error&) {
        publish_area_structure_changes(area, ObjectHandle{});
        return;
    }

    ++g_mutation_state.epoch;
    ++g_mutation_state.area_structure_epoch;
    g_mutation_state.kind = ObjectMutationKind::area_tiles;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
    g_mutation_state.area = area;
    g_mutation_state.object = ObjectHandle{};
}

} // namespace nw::toolset
