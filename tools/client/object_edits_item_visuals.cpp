#include "object_edits.hpp"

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
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/profiles/nwn1/scriptbridge.hpp>
#include <nw/profiles/nwn1/toolset_visual.hpp>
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

namespace {
std::optional<std::vector<ItemPropertyRecord>> read_item_property_records(
    smalls::Runtime& runtime, ObjectHandle item)
{
    smalls::Value object = smalls::Value::make_object(item);
    object.type_id = runtime.object_subtype_for_tag(item.type);
    const auto result = runtime.execute_script(
        "nwn1.item", "get_applied_item_property_rows", {object});
    auto* rows = result.ok() && result.value.storage == smalls::ValueStorage::heap
        ? runtime.get_array_typed(result.value.data.hptr)
        : nullptr;
    if (!rows) {
        return std::nullopt;
    }
    std::vector<ItemPropertyRecord> output;
    output.reserve(rows->size());
    for (size_t index = 0; index < rows->size(); ++index) {
        smalls::Value value;
        ItemPropertyRecord record;
        int32_t source_index = -1;
        if (!rows->get_value(index, value, runtime)
            || !read_script_int_field(runtime, value, "index", source_index)
            || source_index != static_cast<int32_t>(index)
            || !read_script_int_field(runtime, value, "prop_type", record.prop_type)
            || !read_script_int_field(runtime, value, "subtype", record.subtype)
            || !read_script_int_field(runtime, value, "cost_table", record.cost_table)
            || !read_script_int_field(runtime, value, "cost_value", record.cost_value)
            || !read_script_int_field(runtime, value, "param_table", record.param_table)
            || !read_script_int_field(runtime, value, "param_value", record.param_value)
            || !read_script_string_field(runtime, value, "tag", record.tag)) {
            return std::nullopt;
        }
        output.push_back(record);
    }
    return output;
}

std::optional<smalls::Value> make_int_array_value(
    smalls::Runtime& runtime, std::span<const int32_t> input)
{
    const auto type = runtime.type_id("array!(int)", false);
    if (type == smalls::invalid_type_id) {
        return std::nullopt;
    }
    const auto ptr = runtime.create_array_typed(runtime.int_type(), input.size());
    auto* array = runtime.get_array_typed(ptr);
    if (!array) {
        return std::nullopt;
    }
    for (const int32_t value : input) {
        array->append_value(smalls::Value::make_int(value), runtime);
    }
    return smalls::Value::make_heap(ptr, type);
}

std::optional<smalls::Value> make_string_array_value(
    smalls::Runtime& runtime, std::span<const std::string> input)
{
    const auto type = runtime.type_id("array!(string)", false);
    if (type == smalls::invalid_type_id) {
        return std::nullopt;
    }
    const auto ptr = runtime.create_array_typed(runtime.string_type(), input.size());
    auto* array = runtime.get_array_typed(ptr);
    if (!array) {
        return std::nullopt;
    }
    for (const auto& value : input) {
        array->append_value(
            smalls::Value::make_string(runtime.alloc_string(value)), runtime);
    }
    return smalls::Value::make_heap(ptr, type);
}

std::optional<std::vector<int32_t>> prepare_item_model_values(
    smalls::Runtime& runtime,
    ObjectHandle item,
    std::span<const int32_t> parts,
    std::span<const int32_t> values)
{
    if (item.type != ObjectType::item || !valid_live_object(item)
        || parts.empty() || parts.size() != values.size()) {
        return std::nullopt;
    }

    const auto part_values = make_int_array_value(runtime, parts);
    const auto desired_values = make_int_array_value(runtime, values);
    if (!part_values || !desired_values) {
        return std::nullopt;
    }

    smalls::Value object = smalls::Value::make_object(item);
    object.type_id = runtime.object_subtype_for_tag(item.type);
    const auto result = runtime.execute_script("nwn1.item", "prepare_item_model_parts",
        {object, *part_values, *desired_values});
    auto before = copy_script_int_array(runtime, result);
    if (before.size() != parts.size()) {
        return std::nullopt;
    }
    return before;
}

std::optional<std::vector<int32_t>> prepare_item_color_edit_data(
    smalls::Runtime& runtime,
    ObjectHandle item,
    std::span<const int32_t> parts,
    std::span<const int32_t> colors,
    std::span<const int32_t> values)
{
    if (item.type != ObjectType::item || !valid_live_object(item)
        || parts.empty() || parts.size() != colors.size()
        || parts.size() != values.size()) {
        return std::nullopt;
    }

    const auto part_values = make_int_array_value(runtime, parts);
    const auto color_values = make_int_array_value(runtime, colors);
    const auto desired_values = make_int_array_value(runtime, values);
    if (!part_values || !color_values || !desired_values) {
        return std::nullopt;
    }

    smalls::Value object = smalls::Value::make_object(item);
    object.type_id = runtime.object_subtype_for_tag(item.type);
    const auto result = runtime.execute_script("nwn1.item", "prepare_item_color_edit_data",
        {object, *part_values, *color_values, *desired_values});
    auto data = copy_script_int_array(runtime, result);
    if (parts.size() > std::numeric_limits<size_t>::max() / 2
        || data.size() != parts.size() * 2) {
        return std::nullopt;
    }
    return data;
}

bool execute_item_property_inserts(smalls::Runtime& runtime,
    ObjectHandle item,
    const ItemPropertyEditBatch& batch)
{
    std::array<std::vector<int32_t>, 7> columns;
    std::vector<std::string> tags;
    tags.reserve(batch.rows.size());
    for (const auto& row : batch.rows) {
        const auto& record = batch.kind == ItemPropertyEditKind::insert
            ? row.after
            : row.before;
        columns[0].push_back(row.index);
        columns[1].push_back(record.prop_type);
        columns[2].push_back(record.subtype);
        columns[3].push_back(record.cost_table);
        columns[4].push_back(record.cost_value);
        columns[5].push_back(record.param_table);
        columns[6].push_back(record.param_value);
        tags.push_back(record.tag);
    }
    std::array<smalls::Value, 7> args;
    for (size_t index = 0; index < columns.size(); ++index) {
        const auto value = make_int_array_value(runtime, columns[index]);
        if (!value) {
            return false;
        }
        args[index] = *value;
    }
    const auto tag_values = make_string_array_value(runtime, tags);
    if (!tag_values) {
        return false;
    }
    smalls::Value object = smalls::Value::make_object(item);
    object.type_id = runtime.object_subtype_for_tag(item.type);
    const auto function = batch.kind == ItemPropertyEditKind::remove
        ? "restore_item_properties"
        : "insert_item_properties";
    const auto result = runtime.execute_script("nwn1.item", function,
        {object, args[0], args[1], args[2], args[3], args[4], args[5], args[6],
            *tag_values});
    return result.ok() && result.value.type_id == runtime.bool_type()
        && result.value.data.bval;
}

bool execute_item_property_removals(smalls::Runtime& runtime,
    ObjectHandle item,
    const ItemPropertyEditBatch& batch)
{
    std::vector<int32_t> indices;
    indices.reserve(batch.rows.size());
    for (const auto& row : batch.rows) {
        indices.push_back(row.index);
    }
    const auto index_values = make_int_array_value(runtime, indices);
    if (!index_values) {
        return false;
    }
    smalls::Value object = smalls::Value::make_object(item);
    object.type_id = runtime.object_subtype_for_tag(item.type);
    const auto result = runtime.execute_script(
        "nwn1.item", "remove_item_properties", {object, *index_values});
    return result.ok() && result.value.type_id == runtime.bool_type()
        && result.value.data.bval;
}

bool execute_item_property_values(smalls::Runtime& runtime,
    ObjectHandle item,
    const ItemPropertyEditBatch& batch,
    ObjectEditDirection direction)
{
    std::array<std::vector<int32_t>, 3> columns;
    for (const auto& row : batch.rows) {
        const auto& record = direction == ObjectEditDirection::forward
            ? row.after
            : row.before;
        columns[0].push_back(row.index);
        columns[1].push_back(row.field);
        columns[2].push_back(row.field == 0 ? record.subtype
                : row.field == 1            ? record.param_value
                                            : record.cost_value);
    }
    std::array<smalls::Value, 3> args;
    for (size_t index = 0; index < columns.size(); ++index) {
        const auto value = make_int_array_value(runtime, columns[index]);
        if (!value) {
            return false;
        }
        args[index] = *value;
    }
    smalls::Value object = smalls::Value::make_object(item);
    object.type_id = runtime.object_subtype_for_tag(item.type);
    const auto result = runtime.execute_script("nwn1.item", "set_item_property_values",
        {object, args[0], args[1], args[2]});
    return result.ok() && result.value.type_id == runtime.bool_type()
        && result.value.data.bval;
}
} // namespace

std::optional<std::vector<ItemPropertyRecord>> snapshot_item_property_records(
    smalls::Runtime& runtime, ObjectHandle item)
{
    return read_item_property_records(runtime, item);
}

std::optional<ObjectEditBatch> make_item_model_part_edits(
    smalls::Runtime& runtime,
    ObjectHandle item,
    std::span<const int32_t> parts,
    std::span<const int32_t> values)
{
    const auto before = prepare_item_model_values(runtime, item, parts, values);
    if (!before) {
        return std::nullopt;
    }

    ObjectEditBatch batch;
    batch.kind = ObjectEditKind::item_model_part;
    batch.patches.reserve(parts.size());
    for (size_t index = 0; index < parts.size(); ++index) {
        if (parts[index] < 0
            || (index > 0 && parts[index] <= parts[index - 1])) {
            return std::nullopt;
        }
        batch.patches.push_back({item, {}, static_cast<uint32_t>(parts[index]),
            (*before)[index], values[index]});
    }
    return batch;
}

std::optional<ObjectEditBatch> make_item_color_edits(
    smalls::Runtime& runtime,
    ObjectHandle item,
    std::span<const int32_t> parts,
    std::span<const int32_t> colors,
    std::span<const int32_t> values)
{
    const auto data = prepare_item_color_edit_data(
        runtime, item, parts, colors, values);
    if (!data) {
        return std::nullopt;
    }

    ObjectEditBatch batch;
    batch.kind = ObjectEditKind::item_color;
    batch.patches.reserve(parts.size());
    int32_t previous_key = -1;
    for (size_t index = 0; index < parts.size(); ++index) {
        const int32_t key = (*data)[index * 2];
        if (key < 0 || (index > 0 && key <= previous_key)) {
            return std::nullopt;
        }
        batch.patches.push_back(
            {item, {}, static_cast<uint32_t>(key), (*data)[index * 2 + 1], values[index]});
        previous_key = key;
    }
    return batch;
}

ObjectEditApplyResult apply_item_property_edits(
    smalls::Runtime& runtime,
    const ItemPropertyEditBatch& batch,
    ObjectEditDirection direction)
{
    if (batch.rows.empty()) {
        return edit_result(ObjectEditStatus::empty, "Item property edit batch is empty");
    }
    if (batch.item.type != ObjectType::item || !valid_live_object(batch.item)) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Item property edit target is invalid or stale");
    }
    const auto current = read_item_property_records(runtime, batch.item);
    if (!current) {
        return edit_result(ObjectEditStatus::failed,
            "Item property records could not be read through Smalls");
    }

    const bool inserting = batch.kind != ItemPropertyEditKind::value
        && ((batch.kind == ItemPropertyEditKind::insert)
            == (direction == ObjectEditDirection::forward));
    for (size_t row_index = 0; row_index < batch.rows.size(); ++row_index) {
        const auto& row = batch.rows[row_index];
        if (row.index < 0
            || (row_index > 0 && row.index <= batch.rows[row_index - 1].index)) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Item property edit rows must have strictly increasing indices");
        }
        if (batch.kind == ItemPropertyEditKind::value) {
            if (row.field < 0 || row.field > 2
                || row.before == row.after
                || row.before.prop_type != row.after.prop_type
                || row.before.cost_table != row.after.cost_table
                || row.before.param_table != row.after.param_table
                || (row.field != 0 && row.before.subtype != row.after.subtype)
                || (row.field != 1 && row.before.param_value != row.after.param_value)
                || (row.field != 2 && row.before.cost_value != row.after.cost_value)
                || static_cast<size_t>(row.index) >= current->size()) {
                return edit_result(ObjectEditStatus::invalid_batch,
                    "Item property value edit row is invalid");
            }
            const auto& expected = direction == ObjectEditDirection::forward
                ? row.before
                : row.after;
            if ((*current)[static_cast<size_t>(row.index)] != expected) {
                return edit_result(ObjectEditStatus::stale_value,
                    "Item property changed before the value edit was applied");
            }
        } else {
            const auto& record = batch.kind == ItemPropertyEditKind::insert
                ? row.after
                : row.before;
            if (inserting) {
                if (static_cast<size_t>(row.index) > current->size() + row_index) {
                    return edit_result(ObjectEditStatus::invalid_batch,
                        "Item property insertion index is outside the live array");
                }
            } else if (static_cast<size_t>(row.index) >= current->size()
                || (*current)[static_cast<size_t>(row.index)] != record) {
                return edit_result(ObjectEditStatus::stale_value,
                    "Item property changed before the insert/remove edit was applied");
            }
        }
    }

    bool applied = false;
    if (batch.kind == ItemPropertyEditKind::value) {
        applied = execute_item_property_values(runtime, batch.item, batch, direction);
    } else if (inserting) {
        applied = execute_item_property_inserts(runtime, batch.item, batch);
    } else {
        applied = execute_item_property_removals(runtime, batch.item, batch);
    }
    if (!applied) {
        return edit_result(ObjectEditStatus::failed,
            "Smalls rejected the Item property edit without changing the array");
    }

    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::properties;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
    g_mutation_state.object = batch.item;
    return {ObjectEditStatus::success,
        static_cast<uint32_t>(batch.rows.size()), {}};
}

CommandResult commit_item_property_edits(
    ItemPropertyEditBatch batch, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (active_tab
            && active_tab->kind != WorkspaceTabKind::preview
            && active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Item property editing is only available in blueprint preview and area tabs",
                CommandOutputChannel::warn);
        }
    }
    auto state = std::make_shared<ItemPropertyEditBatch>(std::move(batch));
    auto applied = apply_item_property_edits(
        kernel::runtime(), *state, ObjectEditDirection::forward);
    if (!applied.ok()) {
        const bool internal_failure = applied.status == ObjectEditStatus::failed;
        return command_edit_result(
            internal_failure ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty() ? "Item property edit rejected"
                                       : std::move(applied.diagnostic),
            internal_failure ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }
    mark_context_dirty(context);
    CommandResult result = command_edit_result(
        CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [state, label](CommandContext& undo_context) {
        auto replayed = apply_item_property_edits(
            kernel::runtime(), *state, ObjectEditDirection::inverse);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty() ? "Item property undo failed"
                                            : std::move(replayed.diagnostic),
                CommandOutputChannel::error);
        }
        mark_context_dirty(undo_context);
        return command_edit_result(
            CommandStatus::success, "Undo " + label, CommandOutputChannel::none);
    };
    action->redo = [state = std::move(state), label](CommandContext& redo_context) {
        auto replayed = apply_item_property_edits(
            kernel::runtime(), *state, ObjectEditDirection::forward);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty() ? "Item property redo failed"
                                            : std::move(replayed.diagnostic),
                CommandOutputChannel::error);
        }
        mark_context_dirty(redo_context);
        return command_edit_result(
            CommandStatus::success, "Redo " + label, CommandOutputChannel::none);
    };
    result.undo_action = std::move(action);
    return result;
}

} // namespace nw::toolset
