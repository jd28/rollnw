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
bool editable_appearance_object(ObjectHandle object) noexcept
{
    return object.type == ObjectType::creature
        || object.type == ObjectType::placeable
        || object.type == ObjectType::door;
}

std::vector<CreatureColorEditorRow> copy_color_editor_rows(
    smalls::Runtime& runtime, const smalls::ExecutionResult& result)
{
    auto* array = result.ok() ? runtime.get_array_typed(result.value.data.hptr) : nullptr;
    if (!array) {
        return {};
    }

    std::vector<CreatureColorEditorRow> rows;
    rows.reserve(array->size());
    for (size_t index = 0; index < array->size(); ++index) {
        smalls::Value value;
        CreatureColorEditorRow row;
        int32_t color = -1;
        if (!array->get_value(index, value, runtime)
            || !read_script_int_field(runtime, value, "color", color)
            || color < 0
            || !read_script_int_field(runtime, value, "value", row.value)
            || !read_script_int_field(runtime, value, "palette", row.palette)
            || !read_script_string_field(runtime, value, "label", row.label)) {
            return {};
        }
        row.color = static_cast<uint32_t>(color);
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<CreatureColorEditorRow> read_creature_color_editor_rows(
    smalls::Runtime& runtime, ObjectHandle object)
{
    if (object.type != ObjectType::creature || !valid_live_object(object)) {
        return {};
    }

    smalls::Value object_value = smalls::Value::make_object(object);
    object_value.type_id = runtime.object_subtype_for_tag(object.type);
    const auto result = runtime.execute_script(
        "nwn1.creature", "get_color_editor_rows", {object_value});
    return copy_color_editor_rows(runtime, result);
}

std::optional<CreatureBodyPartEditorSnapshot>
read_creature_body_part_editor_snapshot(
    smalls::Runtime& runtime, ObjectHandle object)
{
    if (object.type != ObjectType::creature || !valid_live_object(object)) {
        return std::nullopt;
    }

    smalls::Value object_value = smalls::Value::make_object(object);
    object_value.type_id = runtime.object_subtype_for_tag(object.type);
    const auto result = runtime.execute_script(
        "nwn1.creature", "get_body_part_editor_snapshot", {object_value});
    if (!result.ok() || result.value.storage != smalls::ValueStorage::heap
        || result.value.data.hptr.value == 0) {
        return std::nullopt;
    }

    CreatureBodyPartEditorSnapshot snapshot;
    if (!read_script_int_field(
            runtime, result.value, "assembly", snapshot.assembly)) {
        return std::nullopt;
    }
    const auto values = runtime.read_struct_field(
        result.value.data.hptr, result.value.type_id, "values");
    auto* array = values.storage == smalls::ValueStorage::heap
        ? runtime.get_array_typed(values.data.hptr)
        : nullptr;
    if (!array) {
        return std::nullopt;
    }
    snapshot.values.reserve(array->size());
    for (size_t index = 0; index < array->size(); ++index) {
        smalls::Value value;
        if (!array->get_value(index, value, runtime)
            || value.type_id != runtime.int_type()) {
            return std::nullopt;
        }
        snapshot.values.push_back(value.data.ival);
    }
    return snapshot;
}

const char* appearance_module(ObjectType type) noexcept
{
    switch (type) {
    case ObjectType::creature:
        return "nwn1.creature";
    case ObjectType::door:
        return "nwn1.doors";
    case ObjectType::placeable:
        return "nwn1.placeables";
    default:
        return nullptr;
    }
}

bool appearance_exists(smalls::Runtime& runtime,
    ObjectType type,
    const ObjectAppearanceSelectors& selectors)
{
    const char* module = appearance_module(type);
    if (!module) {
        return false;
    }
    auto args = type == ObjectType::door
        ? Vector<smalls::Value>{smalls::Value::make_int(selectors.appearance),
              smalls::Value::make_int(selectors.generic_type)}
        : Vector<smalls::Value>{smalls::Value::make_int(selectors.appearance)};
    const auto result = runtime.execute_script(module, "appearance_exists", args);
    return result.ok() && result.value.type_id == runtime.bool_type() && result.value.data.bval;
}

const char* appearance_propset_module(ObjectType type) noexcept
{
    switch (type) {
    case ObjectType::creature:
    case ObjectType::door:
    case ObjectType::placeable:
        return "nwn1.propsets";
    default:
        return nullptr;
    }
}

const char* appearance_propset_name(ObjectType type) noexcept
{
    switch (type) {
    case ObjectType::creature:
        return "nwn1.propsets.CreatureAppearance";
    case ObjectType::door:
        return "nwn1.propsets.DoorState";
    case ObjectType::placeable:
        return "nwn1.propsets.PlaceableState";
    default:
        return nullptr;
    }
}

std::optional<std::vector<ObjectEditPatch>> capture_propset_int_fields(
    smalls::Runtime& runtime, ObjectHandle object, smalls::TypeID propset_type)
{
    const auto* definition = runtime.get_struct_def(propset_type);
    const auto propset = runtime.find_propset_ref(propset_type, object);
    if (!definition || propset.type_id == smalls::invalid_type_id) {
        return std::nullopt;
    }

    std::vector<ObjectEditPatch> result;
    result.reserve(definition->field_count);
    for (uint32_t field_index = 0; field_index < definition->field_count; ++field_index) {
        const auto& field = definition->fields[field_index];
        if (field.is_object_component_array || field.type_id != runtime.int_type()) {
            continue;
        }
        const auto value = runtime.read_value_field_at_offset(
            propset, field.offset, runtime.int_type());
        if (value.type_id != runtime.int_type()) {
            return std::nullopt;
        }
        result.push_back({object, propset_type, field_index, value.data.ival, value.data.ival});
    }
    return result;
}

bool write_appearance(smalls::Runtime& runtime,
    ObjectHandle target,
    const ObjectAppearanceSelectors& replacement)
{
    const char* module = appearance_module(target.type);
    if (!module) {
        return false;
    }

    smalls::Value object = smalls::Value::make_object(target);
    object.type_id = runtime.object_subtype_for_tag(target.type);
    auto args = target.type == ObjectType::door
        ? Vector<smalls::Value>{object,
              smalls::Value::make_int(replacement.appearance),
              smalls::Value::make_int(replacement.generic_type)}
        : Vector<smalls::Value>{object,
              smalls::Value::make_int(replacement.appearance)};
    const auto result = runtime.execute_script(module, "set_appearance", args);
    return result.ok() && result.value.type_id == runtime.bool_type() && result.value.data.bval;
}

bool rebuild_object_visual(smalls::Runtime& runtime, ObjectHandle target)
{
    smalls::Value object = smalls::Value::make_object(target);
    object.type_id = runtime.object_subtype_for_tag(target.type);
    const char* module = appearance_module(target.type);
    if (!module) {
        return false;
    }
    const auto body = runtime.execute_script(module, "update_visual", {object});
    if (!body.ok() || body.value.type_id != runtime.bool_type() || !body.value.data.bval) {
        return false;
    }

    if (target.type != ObjectType::creature) {
        return true;
    }
    const auto equipment = runtime.execute_script(
        "nwn1.item", "update_creature_visual_equipment", {object});
    return equipment.ok() && equipment.value.type_id == runtime.bool_type() && equipment.value.data.bval;
}

bool write_appearance_state(
    smalls::Runtime& runtime, const ObjectAppearanceEdit& edit, ObjectEditDirection direction)
{
    const auto is_selector_field = [&](uint32_t key) {
        return key == edit.appearance_field || key == edit.generic_type_field;
    };
    size_t processed = 0;
    for (; processed < edit.int_fields.size(); ++processed) {
        const auto& patch = edit.int_fields[processed];
        if (is_selector_field(patch.key)) {
            continue;
        }
        if (!write_propset_int(runtime, patch, patch_values(patch, direction).replacement)) {
            break;
        }
    }

    if (processed == edit.int_fields.size()) {
        const auto& selectors = direction == ObjectEditDirection::forward
            ? edit.after
            : edit.before;
        if (write_appearance(runtime, edit.object, selectors)) {
            return true;
        }
    }

    while (processed > 0) {
        --processed;
        const auto& patch = edit.int_fields[processed];
        if (!is_selector_field(patch.key)) {
            write_propset_int(runtime, patch, patch_values(patch, direction).expected);
        }
    }
    rebuild_object_visual(runtime, edit.object);
    return false;
}

std::optional<ObjectAppearanceEdit> make_object_appearance_edit_impl(
    smalls::Runtime& runtime,
    ObjectHandle object,
    ObjectAppearanceSelectors selectors)
{
    if (!editable_appearance_object(object) || !valid_live_object(object)
        || selectors.appearance < 0 || selectors.generic_type < 0
        || !appearance_exists(runtime, object.type, selectors)) {
        return std::nullopt;
    }

    const char* module = appearance_propset_module(object.type);
    const char* propset_name = appearance_propset_name(object.type);
    if (!module || !propset_name || !runtime.load_module(module)) {
        return std::nullopt;
    }

    const auto propset_type = runtime.type_id(propset_name, false);
    const auto* definition = runtime.get_struct_def(propset_type);
    const uint32_t appearance_field = definition ? definition->field_index("appearance") : UINT32_MAX;
    const uint32_t generic_type_field = definition && object.type == ObjectType::door
        ? definition->field_index("generic_type")
        : UINT32_MAX;
    auto fields = capture_propset_int_fields(runtime, object, propset_type);
    if (!definition || appearance_field == UINT32_MAX
        || (object.type == ObjectType::door && generic_type_field == UINT32_MAX)
        || !fields) {
        return std::nullopt;
    }
    const auto appearance = std::find_if(fields->begin(), fields->end(), [appearance_field](const auto& patch) {
        return patch.key == appearance_field;
    });
    const auto generic_type = generic_type_field == UINT32_MAX
        ? fields->end()
        : std::find_if(fields->begin(), fields->end(), [generic_type_field](const auto& patch) {
              return patch.key == generic_type_field;
          });
    if (appearance == fields->end()
        || (generic_type_field != UINT32_MAX && generic_type == fields->end())) {
        return std::nullopt;
    }

    ObjectAppearanceEdit result;
    result.object = object;
    result.propset_type = propset_type;
    result.appearance_field = appearance_field;
    result.generic_type_field = generic_type_field;
    result.before.appearance = appearance->before;
    result.before.generic_type = generic_type_field == UINT32_MAX ? 0 : generic_type->before;
    result.after = selectors;
    if (result.before == result.after) {
        return std::nullopt;
    }
    result.int_fields = std::move(*fields);
    return result;
}
} // namespace

std::optional<ObjectAppearanceEdit> make_object_appearance_edit(
    smalls::Runtime& runtime, ObjectHandle object, int32_t appearance)
{
    if (object.type == ObjectType::door) {
        return std::nullopt;
    }
    return make_object_appearance_edit_impl(runtime, object, {appearance, 0});
}

std::optional<ObjectAppearanceEdit> make_door_appearance_edit(
    smalls::Runtime& runtime,
    ObjectHandle object,
    int32_t appearance,
    int32_t generic_type)
{
    if (object.type != ObjectType::door) {
        return std::nullopt;
    }
    return make_object_appearance_edit_impl(
        runtime, object, {appearance, generic_type});
}

ObjectEditApplyResult apply_object_appearance_edit(
    smalls::Runtime& runtime, ObjectAppearanceEdit& edit, ObjectEditDirection direction)
{
    const bool door = edit.object.type == ObjectType::door;
    const auto is_selector_field = [&](uint32_t key) {
        return key == edit.appearance_field || key == edit.generic_type_field;
    };
    if (!editable_appearance_object(edit.object) || !valid_live_object(edit.object)
        || edit.propset_type == smalls::invalid_type_id
        || edit.appearance_field == UINT32_MAX || edit.int_fields.empty()
        || (door != (edit.generic_type_field != UINT32_MAX))
        || edit.before.appearance < 0 || edit.before.generic_type < 0
        || edit.after.appearance < 0 || edit.after.generic_type < 0
        || edit.before == edit.after
        || (direction == ObjectEditDirection::inverse && !edit.after_captured)
        || !appearance_exists(runtime, edit.object.type, edit.before)
        || !appearance_exists(runtime, edit.object.type, edit.after)) {
        return edit_result(ObjectEditStatus::invalid_batch, "Object appearance edit is invalid");
    }

    const auto* definition = runtime.get_struct_def(edit.propset_type);
    const auto propset = runtime.find_propset_ref(edit.propset_type, edit.object);
    bool has_appearance = false;
    bool has_generic_type = !door;
    uint32_t previous_key = 0;
    for (size_t i = 0; i < edit.int_fields.size(); ++i) {
        const auto& patch = edit.int_fields[i];
        if (!definition || propset.type_id == smalls::invalid_type_id
            || patch.object != edit.object || patch.propset_type != edit.propset_type
            || patch.key >= definition->field_count || (i > 0 && patch.key <= previous_key)) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Object appearance field snapshot is invalid");
        }
        const auto& field = definition->fields[patch.key];
        if (field.is_object_component_array || field.type_id != runtime.int_type()) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Object appearance field snapshot contains a non-int field");
        }
        const auto value = runtime.read_value_field_at_offset(
            propset, field.offset, runtime.int_type());
        if (value.type_id != runtime.int_type()) {
            return edit_result(ObjectEditStatus::failed,
                "Object appearance field could not be read");
        }
        if (value.data.ival != patch_values(patch, direction).expected) {
            return edit_result(ObjectEditStatus::stale_value,
                "Object appearance state changed before the edit was applied");
        }
        has_appearance = has_appearance || patch.key == edit.appearance_field;
        has_generic_type = has_generic_type || patch.key == edit.generic_type_field;
        previous_key = patch.key;
    }
    if (!has_appearance || !has_generic_type) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Object appearance field snapshot is missing a selector");
    }

    if (direction == ObjectEditDirection::forward && !edit.after_captured) {
        if (!write_appearance(runtime, edit.object, edit.after)) {
            return edit_result(ObjectEditStatus::failed, "Object appearance write failed");
        }

        auto captured = capture_propset_int_fields(runtime, edit.object, edit.propset_type);
        bool capture_valid = captured && captured->size() == edit.int_fields.size();
        if (capture_valid) {
            for (size_t i = 0; i < edit.int_fields.size(); ++i) {
                if ((*captured)[i].key != edit.int_fields[i].key) {
                    capture_valid = false;
                    break;
                }
                edit.int_fields[i].after = (*captured)[i].before;
            }
        }
        if (!capture_valid) {
            for (const auto& patch : edit.int_fields) {
                if (!is_selector_field(patch.key)) {
                    write_propset_int(runtime, patch, patch.before);
                }
            }
            write_appearance(runtime, edit.object, edit.before);
            return edit_result(ObjectEditStatus::failed,
                "Object appearance state could not be captured; the edit was rolled back");
        }

        std::erase_if(edit.int_fields, [&](const auto& patch) {
            return !is_selector_field(patch.key) && patch.before == patch.after;
        });
        const auto appearance = std::find_if(
            edit.int_fields.begin(), edit.int_fields.end(), [&](const auto& patch) {
                return patch.key == edit.appearance_field;
            });
        const auto generic_type = edit.generic_type_field == UINT32_MAX
            ? edit.int_fields.end()
            : std::find_if(edit.int_fields.begin(), edit.int_fields.end(), [&](const auto& patch) {
                  return patch.key == edit.generic_type_field;
              });
        const bool selectors_match = appearance != edit.int_fields.end()
            && appearance->after == edit.after.appearance
            && (!door || (generic_type != edit.int_fields.end() && generic_type->after == edit.after.generic_type));
        if (!selectors_match) {
            for (const auto& patch : edit.int_fields) {
                if (!is_selector_field(patch.key)) {
                    write_propset_int(runtime, patch, patch.before);
                }
            }
            write_appearance(runtime, edit.object, edit.before);
            return edit_result(ObjectEditStatus::failed,
                "Smalls appearance mutation did not produce the requested appearance; the edit was rolled back");
        }
        edit.after_captured = true;
    } else {
        if (!write_appearance_state(runtime, edit, direction)) {
            return edit_result(ObjectEditStatus::failed,
                "Object appearance write failed; the prior state was restored");
        }
    }

    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::visual;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::base_appearance;
    g_mutation_state.object = edit.object;
    return {ObjectEditStatus::success, static_cast<uint32_t>(edit.int_fields.size()), {}};
}

CommandResult commit_object_appearance_edit(
    ObjectAppearanceEdit edit, std::string label, CommandContext& context)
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

    auto state = std::make_shared<ObjectAppearanceEdit>(std::move(edit));
    auto applied = apply_object_appearance_edit(
        kernel::runtime(), *state, ObjectEditDirection::forward);
    if (!applied.ok()) {
        const bool internal_failure = applied.status == ObjectEditStatus::failed;
        return command_edit_result(internal_failure ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty() ? "Object appearance edit rejected" : std::move(applied.diagnostic),
            internal_failure ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [state, label](CommandContext& undo_context) {
        auto replayed = apply_object_appearance_edit(
            kernel::runtime(), *state, ObjectEditDirection::inverse);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty() ? "Object appearance undo failed" : std::move(replayed.diagnostic),
                CommandOutputChannel::error);
        }
        mark_context_dirty(undo_context);
        return command_edit_result(
            CommandStatus::success, "Undo " + label, CommandOutputChannel::none);
    };
    action->redo = [state = std::move(state), label](CommandContext& redo_context) {
        auto replayed = apply_object_appearance_edit(
            kernel::runtime(), *state, ObjectEditDirection::forward);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty() ? "Object appearance redo failed" : std::move(replayed.diagnostic),
                CommandOutputChannel::error);
        }
        mark_context_dirty(redo_context);
        return command_edit_result(
            CommandStatus::success, "Redo " + label, CommandOutputChannel::none);
    };
    result.undo_action = std::move(action);
    return result;
}

std::optional<int32_t> object_appearance(smalls::Runtime& runtime, ObjectHandle object)
{
    const char* module = nullptr;
    const char* propset_name = nullptr;
    switch (object.type) {
    case ObjectType::creature:
        module = "nwn1.propsets";
        propset_name = "nwn1.propsets.CreatureAppearance";
        break;
    case ObjectType::placeable:
        module = "nwn1.propsets";
        propset_name = "nwn1.propsets.PlaceableState";
        break;
    default:
        return std::nullopt;
    }

    if (!runtime.load_module(module)) {
        return std::nullopt;
    }
    const auto propset_type = runtime.type_id(propset_name, false);
    const auto* definition = runtime.get_struct_def(propset_type);
    const uint32_t field_index = definition ? definition->field_index("appearance") : UINT32_MAX;
    if (!definition || field_index == UINT32_MAX) {
        return std::nullopt;
    }

    const auto propset = runtime.find_propset_ref(propset_type, object);
    const auto value = runtime.read_struct_value_field(propset, definition, field_index);
    if (value.type_id != runtime.int_type()) {
        return std::nullopt;
    }
    return value.data.ival;
}

std::optional<ObjectAppearanceSelectors> door_appearance(
    smalls::Runtime& runtime, ObjectHandle object)
{
    if (object.type != ObjectType::door
        || !runtime.load_module("nwn1.propsets")) {
        return std::nullopt;
    }

    const auto propset_type = runtime.type_id("nwn1.propsets.DoorState", false);
    const auto* definition = runtime.get_struct_def(propset_type);
    const uint32_t appearance_field = definition
        ? definition->field_index("appearance")
        : UINT32_MAX;
    const uint32_t generic_type_field = definition
        ? definition->field_index("generic_type")
        : UINT32_MAX;
    if (!definition || appearance_field == UINT32_MAX
        || generic_type_field == UINT32_MAX) {
        return std::nullopt;
    }

    const auto propset = runtime.find_propset_ref(propset_type, object);
    const auto appearance = runtime.read_struct_value_field(
        propset, definition, appearance_field);
    const auto generic_type = runtime.read_struct_value_field(
        propset, definition, generic_type_field);
    if (appearance.type_id != runtime.int_type()
        || generic_type.type_id != runtime.int_type()) {
        return std::nullopt;
    }
    return ObjectAppearanceSelectors{appearance.data.ival, generic_type.data.ival};
}

std::vector<int32_t> editable_creature_body_parts(
    smalls::Runtime& runtime, ObjectHandle object)
{
    return read_creature_int_values(
        runtime, object, "nwn1.creature", "get_editable_body_parts");
}

std::optional<CreatureBodyPartEditorSnapshot>
creature_body_part_editor_snapshot(
    smalls::Runtime& runtime, ObjectHandle object)
{
    return read_creature_body_part_editor_snapshot(runtime, object);
}

std::vector<int32_t> editable_creature_colors(
    smalls::Runtime& runtime, ObjectHandle object)
{
    return read_creature_int_values(
        runtime, object, "nwn1.creature", "get_editable_colors");
}

std::vector<CreatureColorEditorRow> creature_color_editor_rows(
    smalls::Runtime& runtime, ObjectHandle object)
{
    return read_creature_color_editor_rows(runtime, object);
}

std::vector<int32_t> editable_creature_accessories(
    smalls::Runtime& runtime, ObjectHandle object)
{
    return read_creature_int_values(
        runtime, object, "nwn1.creature", "get_editable_accessories");
}

} // namespace nw::toolset
