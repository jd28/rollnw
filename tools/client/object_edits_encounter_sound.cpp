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
struct EncounterSpawnStorage {
    smalls::Value propset;
    const smalls::StructDef* propset_definition = nullptr;
    uint32_t creatures_field = UINT32_MAX;
    const smalls::StructDef* spawn_definition = nullptr;
    std::array<uint32_t, 4> spawn_fields{};
    smalls::IArray* spawns = nullptr;
};

struct SoundResourceStorage {
    smalls::Value propset;
    uint32_t sounds_field = UINT32_MAX;
    smalls::IArray* sounds = nullptr;
};

std::optional<SoundResourceStorage> sound_resource_storage(
    smalls::Runtime& runtime, ObjectHandle sound)
{
    if (sound.type != ObjectType::sound
        || !kernel::objects().get<Sound>(sound)
        || !runtime.load_module("nwn1.propsets")) {
        return std::nullopt;
    }

    const auto propset_type = runtime.type_id(
        "nwn1.propsets.SoundState", false);
    const auto resref_type = runtime.type_id("core.types.ResRef", false);
    const auto* definition = runtime.get_struct_def(propset_type);
    const uint32_t sounds_field = definition
        ? definition->field_index("sounds")
        : UINT32_MAX;
    if (!definition || sounds_field == UINT32_MAX
        || resref_type == smalls::invalid_type_id) {
        return std::nullopt;
    }

    const auto propset = runtime.find_propset_ref(propset_type, sound);
    if (propset.type_id == smalls::invalid_type_id) {
        return std::nullopt;
    }
    const auto& field = definition->fields[sounds_field];
    const auto array_value = runtime.read_value_field_at_offset(
        propset, field.offset, field.type_id);
    auto* array = runtime.resolve_array(array_value);
    if (!array || array->element_type() != resref_type) {
        return std::nullopt;
    }

    return SoundResourceStorage{
        .propset = propset,
        .sounds_field = sounds_field,
        .sounds = array,
    };
}

std::optional<EncounterSpawnStorage> encounter_spawn_storage(
    smalls::Runtime& runtime, ObjectHandle encounter)
{
    if (encounter.type != ObjectType::encounter
        || !kernel::objects().get<Encounter>(encounter)) {
        return std::nullopt;
    }

    const auto propset_type = runtime.type_id(
        "nwn1.propsets.EncounterState", false);
    const auto spawn_type = runtime.type_id(
        "nwn1.propsets.EncounterSpawn", false);
    const auto* propset_definition = runtime.get_struct_def(propset_type);
    const auto* spawn_definition = runtime.get_struct_def(spawn_type);
    if (!propset_definition || !spawn_definition) {
        return std::nullopt;
    }

    const uint32_t creatures_field = propset_definition->field_index("creatures");
    const std::array spawn_fields{
        spawn_definition->field_index("appearance"),
        spawn_definition->field_index("cr"),
        spawn_definition->field_index("resref"),
        spawn_definition->field_index("single_spawn"),
    };
    if (creatures_field == UINT32_MAX
        || std::ranges::find(spawn_fields, UINT32_MAX) != spawn_fields.end()) {
        return std::nullopt;
    }

    const auto propset = runtime.find_propset_ref(propset_type, encounter);
    if (propset.type_id == smalls::invalid_type_id) {
        return std::nullopt;
    }
    const auto& field = propset_definition->fields[creatures_field];
    const auto array_value = runtime.read_value_field_at_offset(
        propset, field.offset, field.type_id);
    auto* array = runtime.resolve_array(array_value);
    if (!array || array->element_type() != spawn_type) {
        return std::nullopt;
    }

    return EncounterSpawnStorage{
        .propset = propset,
        .propset_definition = propset_definition,
        .creatures_field = creatures_field,
        .spawn_definition = spawn_definition,
        .spawn_fields = spawn_fields,
        .spawns = array,
    };
}

bool valid_encounter_spawn_record(const EncounterSpawnRecord& spawn) noexcept
{
    return !spawn.resref.empty()
        && std::isfinite(spawn.cr)
        && (spawn.single_spawn == 0 || spawn.single_spawn == 1);
}

std::optional<EncounterSpawnRecord> encounter_spawn_record(
    smalls::Runtime& runtime,
    ObjectHandle creature,
    smalls::TypeID appearance_type,
    const smalls::StructDef* appearance_definition,
    uint32_t appearance_field,
    smalls::TypeID stats_type,
    const smalls::StructDef* stats_definition,
    uint32_t cr_field)
{
    const auto* object = creature.type == ObjectType::creature
        ? kernel::objects().get<Creature>(creature)
        : nullptr;
    if (!object || object->resref.empty()) {
        return std::nullopt;
    }

    const auto appearance_propset = runtime.find_propset_ref(
        appearance_type, creature);
    const auto stats_propset = runtime.find_propset_ref(stats_type, creature);
    const auto appearance = runtime.read_struct_value_field(
        appearance_propset, appearance_definition, appearance_field);
    const auto cr = runtime.read_struct_value_field(
        stats_propset, stats_definition, cr_field);
    if (appearance.type_id != runtime.int_type()
        || cr.type_id != runtime.float_type()
        || !std::isfinite(cr.data.fval)) {
        return std::nullopt;
    }

    return EncounterSpawnRecord{
        .appearance = appearance.data.ival,
        .cr = cr.data.fval,
        .resref = object->resref,
        .single_spawn = 0,
    };
}

const std::vector<EncounterSpawnRecord>& encounter_spawn_values(
    const EncounterSpawnEdit& edit,
    ObjectEditDirection direction,
    bool replacement) noexcept
{
    const bool forward = direction == ObjectEditDirection::forward;
    return replacement == forward ? edit.after : edit.before;
}

const std::vector<Resref>& sound_resource_values(
    const SoundResourceEdit& edit,
    ObjectEditDirection direction,
    bool replacement) noexcept
{
    const bool forward = direction == ObjectEditDirection::forward;
    return replacement == forward ? edit.after : edit.before;
}
} // namespace

std::optional<std::vector<EncounterSpawnRecord>> snapshot_encounter_spawns(
    smalls::Runtime& runtime, ObjectHandle encounter)
{
    const auto storage = encounter_spawn_storage(runtime, encounter);
    if (!storage || storage->spawns->size() > 1024) {
        return std::nullopt;
    }

    try {
        std::vector<EncounterSpawnRecord> result;
        result.reserve(storage->spawns->size());
        for (size_t index = 0; index < storage->spawns->size(); ++index) {
            const void* data = storage->spawns->element_data(index);
            EncounterSpawnRecord spawn;
            if (!runtime.read_struct_data_field(
                    data, storage->spawn_definition, storage->spawn_fields[0], spawn.appearance)
                || !runtime.read_struct_data_field(
                    data, storage->spawn_definition, storage->spawn_fields[1], spawn.cr)
                || !runtime.read_struct_data_field(
                    data, storage->spawn_definition, storage->spawn_fields[2], spawn.resref)
                || !runtime.read_struct_data_field(
                    data, storage->spawn_definition, storage->spawn_fields[3], spawn.single_spawn)
                || !valid_encounter_spawn_record(spawn)) {
                return std::nullopt;
            }
            result.push_back(spawn);
        }
        return result;
    } catch (const std::bad_alloc&) {
        return std::nullopt;
    } catch (const std::length_error&) {
        return std::nullopt;
    }
}

std::optional<std::vector<EncounterSpawnRecord>> make_encounter_spawn_records(
    smalls::Runtime& runtime, std::span<const ObjectHandle> creatures)
{
    if (creatures.size() > 1024 || !runtime.load_module("nwn1.propsets")) {
        return std::nullopt;
    }

    const auto appearance_type = runtime.type_id(
        "nwn1.propsets.CreatureAppearance", false);
    const auto stats_type = runtime.type_id(
        "nwn1.propsets.CreatureStats", false);
    const auto* appearance_definition = runtime.get_struct_def(appearance_type);
    const auto* stats_definition = runtime.get_struct_def(stats_type);
    const uint32_t appearance_field = appearance_definition
        ? appearance_definition->field_index("appearance")
        : UINT32_MAX;
    const uint32_t cr_field = stats_definition
        ? stats_definition->field_index("cr")
        : UINT32_MAX;
    if (!appearance_definition || !stats_definition
        || appearance_field == UINT32_MAX || cr_field == UINT32_MAX) {
        return std::nullopt;
    }

    try {
        std::vector<EncounterSpawnRecord> result;
        result.reserve(creatures.size());
        for (const auto creature : creatures) {
            auto row = encounter_spawn_record(runtime,
                creature,
                appearance_type,
                appearance_definition,
                appearance_field,
                stats_type,
                stats_definition,
                cr_field);
            if (!row || !valid_encounter_spawn_record(*row)) {
                return std::nullopt;
            }
            result.push_back(std::move(*row));
        }
        return result;
    } catch (const std::bad_alloc&) {
        return std::nullopt;
    } catch (const std::length_error&) {
        return std::nullopt;
    }
}

ObjectEditApplyResult apply_encounter_spawn_edit(
    smalls::Runtime& runtime,
    const EncounterSpawnEdit& edit,
    ObjectEditDirection direction)
{
    if (edit.encounter.type != ObjectType::encounter
        || !kernel::objects().get<Encounter>(edit.encounter)
        || edit.before.size() > 1024
        || edit.after.size() > 1024) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Encounter spawn edit target or list size is invalid");
    }
    if (!std::ranges::all_of(edit.before, valid_encounter_spawn_record)
        || !std::ranges::all_of(edit.after, valid_encounter_spawn_record)) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Encounter spawn edit contains an empty resref, non-finite CR, or invalid single-spawn flag");
    }

    const auto& expected = encounter_spawn_values(edit, direction, false);
    const auto& replacement = encounter_spawn_values(edit, direction, true);
    if (expected == replacement) {
        return edit_result(ObjectEditStatus::empty,
            "Encounter spawn list is already set");
    }

    const auto current = snapshot_encounter_spawns(runtime, edit.encounter);
    if (!current) {
        return edit_result(ObjectEditStatus::failed,
            "Encounter spawn list could not be read");
    }
    if (*current != expected) {
        return edit_result(ObjectEditStatus::stale_value,
            "Encounter spawn list changed before the edit was applied");
    }

    const auto storage = encounter_spawn_storage(runtime, edit.encounter);
    if (!storage) {
        return edit_result(ObjectEditStatus::failed,
            "Encounter spawn storage is unavailable");
    }

    try {
        std::vector<smalls::Value> values;
        values.reserve(replacement.size());
        smalls::Runtime::ScopedRoots roots{runtime, replacement.size() * 2};
        for (const auto& row : replacement) {
            const auto ptr = runtime.alloc_struct(storage->spawns->element_type());
            if (ptr.value == 0) {
                return edit_result(ObjectEditStatus::failed,
                    "Encounter spawn row allocation failed");
            }
            const auto spawn = smalls::Value::make_heap(
                ptr, storage->spawns->element_type());
            roots.add(spawn);

            const auto resref = smalls::detail::make_value(&runtime, row.resref);
            if (resref.type_id == smalls::invalid_type_id) {
                return edit_result(ObjectEditStatus::failed,
                    "Encounter spawn resref allocation failed");
            }
            roots.add(resref);

            if (!runtime.write_struct_value_field(spawn,
                    storage->spawn_definition, storage->spawn_fields[0],
                    smalls::Value::make_int(row.appearance))
                || !runtime.write_struct_value_field(spawn,
                    storage->spawn_definition, storage->spawn_fields[1],
                    smalls::Value::make_float(row.cr))
                || !runtime.write_struct_value_field(spawn,
                    storage->spawn_definition, storage->spawn_fields[2], resref)
                || !runtime.write_struct_value_field(spawn,
                    storage->spawn_definition, storage->spawn_fields[3],
                    smalls::Value::make_int(row.single_spawn))) {
                return edit_result(ObjectEditStatus::failed,
                    "Encounter spawn row could not be encoded");
            }
            values.push_back(spawn);
        }

        if (!runtime.replace_propset_component_array(
                storage->propset, storage->creatures_field, values)) {
            return edit_result(ObjectEditStatus::failed,
                "Encounter spawn list replacement failed");
        }
    } catch (const std::bad_alloc&) {
        return edit_result(ObjectEditStatus::failed,
            "Encounter spawn edit allocation failed");
    } catch (const std::length_error&) {
        return edit_result(ObjectEditStatus::failed,
            "Encounter spawn edit exceeds container capacity");
    }

    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::structure;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
    g_mutation_state.object = edit.encounter;
    return {ObjectEditStatus::success,
        static_cast<uint32_t>(std::max(expected.size(), replacement.size())), {}};
}

CommandResult commit_encounter_spawn_edit(
    EncounterSpawnEdit edit, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (active_tab
            && active_tab->kind != WorkspaceTabKind::preview
            && active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Encounter spawn editing is only available in blueprint preview and area tabs",
                CommandOutputChannel::warn);
        }
    }

    auto state = std::make_shared<EncounterSpawnEdit>(std::move(edit));
    auto applied = apply_encounter_spawn_edit(
        kernel::runtime(), *state, ObjectEditDirection::forward);
    if (applied.status == ObjectEditStatus::empty) {
        return command_edit_result(
            CommandStatus::noop, std::move(applied.diagnostic), CommandOutputChannel::none);
    }
    if (!applied.ok()) {
        const bool internal_failure = applied.status == ObjectEditStatus::failed;
        return command_edit_result(
            internal_failure ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty() ? "Encounter spawn edit rejected"
                                       : std::move(applied.diagnostic),
            internal_failure ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(
        CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [state, label](CommandContext& undo_context) {
        auto replayed = apply_encounter_spawn_edit(
            kernel::runtime(), *state, ObjectEditDirection::inverse);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty() ? "Encounter spawn undo failed"
                                            : std::move(replayed.diagnostic),
                CommandOutputChannel::error);
        }
        mark_context_dirty(undo_context);
        return command_edit_result(
            CommandStatus::success, "Undo " + label, CommandOutputChannel::none);
    };
    action->redo = [state = std::move(state), label](CommandContext& redo_context) {
        auto replayed = apply_encounter_spawn_edit(
            kernel::runtime(), *state, ObjectEditDirection::forward);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty() ? "Encounter spawn redo failed"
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

std::optional<std::vector<Resref>> snapshot_sound_resources(
    smalls::Runtime& runtime, ObjectHandle sound)
{
    const auto storage = sound_resource_storage(runtime, sound);
    if (!storage || storage->sounds->size() > 1024) {
        return std::nullopt;
    }

    try {
        std::vector<Resref> result;
        result.reserve(storage->sounds->size());
        for (size_t index = 0; index < storage->sounds->size(); ++index) {
            const void* data = storage->sounds->element_data(index);
            Resref resource;
            if (!data) {
                return std::nullopt;
            }
            std::memcpy(&resource, data, sizeof(resource));
            if (resource.empty()) {
                return std::nullopt;
            }
            result.push_back(resource);
        }
        return result;
    } catch (const std::bad_alloc&) {
        return std::nullopt;
    } catch (const std::length_error&) {
        return std::nullopt;
    }
}

std::optional<SoundResourceEdit> make_sound_resource_additions(
    smalls::Runtime& runtime,
    ObjectHandle sound,
    std::span<const Resref> additions)
{
    if (sound.type != ObjectType::sound || additions.empty()
        || additions.size() > 1024
        || std::ranges::any_of(additions, &Resref::empty)) {
        return std::nullopt;
    }

    auto before = snapshot_sound_resources(runtime, sound);
    if (!before || additions.size() > 1024 - before->size()) {
        return std::nullopt;
    }

    try {
        auto after = *before;
        after.reserve(before->size() + additions.size());
        after.insert(after.end(), additions.begin(), additions.end());
        return SoundResourceEdit{
            .sound = sound,
            .before = std::move(*before),
            .after = std::move(after),
        };
    } catch (const std::bad_alloc&) {
        return std::nullopt;
    } catch (const std::length_error&) {
        return std::nullopt;
    }
}

std::optional<SoundResourceEdit> make_reordered_sound_resources(
    smalls::Runtime& runtime,
    ObjectHandle sound,
    size_t source_index,
    size_t destination_index)
{
    auto before = snapshot_sound_resources(runtime, sound);
    if (!before || source_index >= before->size()
        || destination_index >= before->size()
        || source_index == destination_index) {
        return std::nullopt;
    }

    try {
        auto after = *before;
        if (source_index < destination_index) {
            std::rotate(after.begin() + source_index,
                after.begin() + source_index + 1,
                after.begin() + destination_index + 1);
        } else {
            std::rotate(after.begin() + destination_index,
                after.begin() + source_index,
                after.begin() + source_index + 1);
        }
        return SoundResourceEdit{
            .sound = sound,
            .before = std::move(*before),
            .after = std::move(after),
        };
    } catch (const std::bad_alloc&) {
        return std::nullopt;
    } catch (const std::length_error&) {
        return std::nullopt;
    }
}

ObjectEditApplyResult apply_sound_resource_edit(
    smalls::Runtime& runtime,
    const SoundResourceEdit& edit,
    ObjectEditDirection direction)
{
    if (edit.sound.type != ObjectType::sound
        || !kernel::objects().get<Sound>(edit.sound)
        || edit.before.size() > 1024
        || edit.after.size() > 1024
        || std::ranges::any_of(edit.before, &Resref::empty)
        || std::ranges::any_of(edit.after, &Resref::empty)) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Sound resource edit target, list size, or resref is invalid");
    }

    const auto& expected = sound_resource_values(edit, direction, false);
    const auto& replacement = sound_resource_values(edit, direction, true);
    if (expected == replacement) {
        return edit_result(ObjectEditStatus::empty,
            "Sound resource list is already set");
    }

    const auto current = snapshot_sound_resources(runtime, edit.sound);
    if (!current) {
        return edit_result(ObjectEditStatus::failed,
            "Sound resource list could not be read");
    }
    if (*current != expected) {
        return edit_result(ObjectEditStatus::stale_value,
            "Sound resource list changed before the edit was applied");
    }

    const auto storage = sound_resource_storage(runtime, edit.sound);
    if (!storage) {
        return edit_result(ObjectEditStatus::failed,
            "Sound resource storage is unavailable");
    }

    try {
        std::vector<smalls::Value> values;
        values.reserve(replacement.size());
        smalls::Runtime::ScopedRoots roots{runtime, replacement.size()};
        for (const auto& resource : replacement) {
            const auto value = smalls::detail::make_value(&runtime, resource);
            if (value.type_id == smalls::invalid_type_id) {
                return edit_result(ObjectEditStatus::failed,
                    "Sound resource resref allocation failed");
            }
            roots.add(value);
            values.push_back(value);
        }

        if (!runtime.replace_propset_component_array(
                storage->propset, storage->sounds_field, values)) {
            return edit_result(ObjectEditStatus::failed,
                "Sound resource list replacement failed");
        }
    } catch (const std::bad_alloc&) {
        return edit_result(ObjectEditStatus::failed,
            "Sound resource edit allocation failed");
    } catch (const std::length_error&) {
        return edit_result(ObjectEditStatus::failed,
            "Sound resource edit exceeds container capacity");
    }

    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::properties;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
    g_mutation_state.object = edit.sound;
    return {ObjectEditStatus::success,
        static_cast<uint32_t>(std::max(expected.size(), replacement.size())), {}};
}

CommandResult commit_sound_resource_edit(
    SoundResourceEdit edit, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (active_tab
            && active_tab->kind != WorkspaceTabKind::preview
            && active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Sound resource editing is only available in blueprint preview and area tabs",
                CommandOutputChannel::warn);
        }
    }

    auto state = std::make_shared<SoundResourceEdit>(std::move(edit));
    auto applied = apply_sound_resource_edit(
        kernel::runtime(), *state, ObjectEditDirection::forward);
    if (applied.status == ObjectEditStatus::empty) {
        return command_edit_result(
            CommandStatus::noop, std::move(applied.diagnostic), CommandOutputChannel::none);
    }
    if (!applied.ok()) {
        const bool internal_failure = applied.status == ObjectEditStatus::failed;
        return command_edit_result(
            internal_failure ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty() ? "Sound resource edit rejected"
                                       : std::move(applied.diagnostic),
            internal_failure ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(
        CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [state, label](CommandContext& undo_context) {
        auto replayed = apply_sound_resource_edit(
            kernel::runtime(), *state, ObjectEditDirection::inverse);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty() ? "Sound resource undo failed"
                                            : std::move(replayed.diagnostic),
                CommandOutputChannel::error);
        }
        mark_context_dirty(undo_context);
        return command_edit_result(
            CommandStatus::success, "Undo " + label, CommandOutputChannel::none);
    };
    action->redo = [state = std::move(state), label](CommandContext& redo_context) {
        auto replayed = apply_sound_resource_edit(
            kernel::runtime(), *state, ObjectEditDirection::forward);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty() ? "Sound resource redo failed"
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

ObjectEditApplyResult apply_sound_radius_edit(
    const SoundRadiusEdit& edit, ObjectEditDirection direction)
{
    const float expected = direction == ObjectEditDirection::forward
        ? edit.before
        : edit.after;
    const float replacement = direction == ObjectEditDirection::forward
        ? edit.after
        : edit.before;
    if (edit.sound.type != ObjectType::sound
        || !kernel::objects().get<Sound>(edit.sound)
        || !std::isfinite(expected)
        || !std::isfinite(replacement)
        || expected < 0.0f
        || replacement < 0.0f) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Sound radius edit target or value is invalid");
    }
    if (expected == replacement) {
        return edit_result(ObjectEditStatus::empty,
            "Sound radius is already set");
    }
    const auto current = nwn1::sound_toolset_visual_state(edit.sound);
    if (!current) {
        return edit_result(ObjectEditStatus::failed,
            "Sound radius could not be read through profile policy");
    }
    if (!current->positional) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Non-positional Sounds have no editable radius");
    }
    if (current->distance_max != expected) {
        return edit_result(ObjectEditStatus::stale_value,
            "Sound radius changed before the edit was applied");
    }
    if (replacement < current->distance_min) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Sound radius cannot be smaller than its minimum distance");
    }
    if (!nwn1::replace_sound_toolset_radius(
            edit.sound, expected, replacement)) {
        return edit_result(ObjectEditStatus::failed,
            "Smalls rejected the Sound radius replacement");
    }

    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::visual;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::debug_geometry;
    g_mutation_state.object = edit.sound;
    return {ObjectEditStatus::success, 1, {}};
}

CommandResult commit_sound_radius_edit(
    SoundRadiusEdit edit, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (!active_tab || active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Sound radius editing is only available in area tabs",
                CommandOutputChannel::warn);
        }
    }

    auto applied = apply_sound_radius_edit(edit, ObjectEditDirection::forward);
    if (applied.status == ObjectEditStatus::empty) {
        return command_edit_result(
            CommandStatus::noop, std::move(applied.diagnostic),
            CommandOutputChannel::none);
    }
    if (!applied.ok()) {
        const bool failed = applied.status == ObjectEditStatus::failed;
        return command_edit_result(
            failed ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty()
                ? "Sound radius edit rejected"
                : std::move(applied.diagnostic),
            failed ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(
        CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [edit, label](CommandContext& undo_context) {
        auto replayed = apply_sound_radius_edit(
            edit, ObjectEditDirection::inverse);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty()
                    ? "Sound radius undo failed"
                    : std::move(replayed.diagnostic),
                CommandOutputChannel::error);
        }
        mark_context_dirty(undo_context);
        return command_edit_result(CommandStatus::success,
            "Undo " + label, CommandOutputChannel::none);
    };
    action->redo = [edit, label](CommandContext& redo_context) {
        auto replayed = apply_sound_radius_edit(
            edit, ObjectEditDirection::forward);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty()
                    ? "Sound radius redo failed"
                    : std::move(replayed.diagnostic),
                CommandOutputChannel::error);
        }
        mark_context_dirty(redo_context);
        return command_edit_result(CommandStatus::success,
            "Redo " + label, CommandOutputChannel::none);
    };
    result.undo_action = std::move(action);
    return result;
}

ObjectEditApplyResult apply_encounter_spawn_point_edit(
    const EncounterSpawnPointBatchEdit& edit,
    ObjectEditDirection direction)
{
    constexpr size_t k_maximum_spawn_points = 1024;
    const auto* area = kernel::objects().get<Area>(edit.area);
    const auto* encounter = kernel::objects().get<Encounter>(edit.encounter);
    const auto* spatial
        = kernel::objects().components().find_spatial(edit.encounter);
    const auto& expected = direction == ObjectEditDirection::forward
        ? edit.before
        : edit.after;
    const auto& replacement = direction == ObjectEditDirection::forward
        ? edit.after
        : edit.before;
    if (!area || !encounter || !spatial
        || spatial->area != edit.area.id
        || area->width <= 0 || area->height <= 0
        || expected.size() > k_maximum_spawn_points
        || replacement.size() > k_maximum_spawn_points) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Encounter spawn-point edit target or batch is invalid");
    }
    const float max_x = static_cast<float>(area->width) * 10.0f;
    const float max_y = static_cast<float>(area->height) * 10.0f;
    for (const auto point : replacement) {
        if (!std::isfinite(point.position.x)
            || !std::isfinite(point.position.y)
            || !std::isfinite(point.position.z)
            || !std::isfinite(point.orientation)
            || point.position.x < 0.0f || point.position.x > max_x
            || point.position.y < 0.0f || point.position.y > max_y) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Encounter spawn point is non-finite or outside the Area");
        }
    }
    if (expected == replacement) {
        return edit_result(ObjectEditStatus::empty,
            "Encounter spawn points are already set");
    }

    auto& components = kernel::objects().components();
    const auto* geometry = components.find_geometry(edit.encounter);
    const std::span<const ObjectSpawnPoint> current = geometry
        ? std::span<const ObjectSpawnPoint>{geometry->spawn_points}
        : std::span<const ObjectSpawnPoint>{};
    if (!std::ranges::equal(current, expected)) {
        return edit_result(ObjectEditStatus::stale_value,
            "Encounter spawn points changed before the edit was applied");
    }
    if (!components.set_spawn_points(edit.encounter, replacement)) {
        return edit_result(ObjectEditStatus::failed,
            "Encounter spawn-point replacement failed");
    }

    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::visual;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::debug_geometry;
    g_mutation_state.object = edit.encounter;
    return {ObjectEditStatus::success,
        static_cast<uint32_t>(replacement.size()), {}};
}

CommandResult commit_encounter_spawn_point_edit(
    EncounterSpawnPointBatchEdit edit,
    std::string label,
    CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    auto applied = apply_encounter_spawn_point_edit(
        edit, ObjectEditDirection::forward);
    if (applied.status == ObjectEditStatus::empty) {
        return command_edit_result(CommandStatus::noop,
            std::move(applied.diagnostic), CommandOutputChannel::none);
    }
    if (!applied.ok()) {
        const bool failed = applied.status == ObjectEditStatus::failed;
        return command_edit_result(
            failed ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty()
                ? "Encounter spawn-point edit rejected"
                : std::move(applied.diagnostic),
            failed ? CommandOutputChannel::error
                   : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(
        CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [edit, label](CommandContext& undo_context) {
        auto replayed = apply_encounter_spawn_point_edit(
            edit, ObjectEditDirection::inverse);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty()
                    ? "Encounter spawn-point undo failed"
                    : std::move(replayed.diagnostic),
                CommandOutputChannel::error);
        }
        mark_context_dirty(undo_context);
        return command_edit_result(CommandStatus::success,
            "Undo " + label, CommandOutputChannel::none);
    };
    action->redo = [edit, label](CommandContext& redo_context) {
        auto replayed = apply_encounter_spawn_point_edit(
            edit, ObjectEditDirection::forward);
        if (!replayed.ok()) {
            return command_edit_result(CommandStatus::failed,
                replayed.diagnostic.empty()
                    ? "Encounter spawn-point redo failed"
                    : std::move(replayed.diagnostic),
                CommandOutputChannel::error);
        }
        mark_context_dirty(redo_context);
        return command_edit_result(CommandStatus::success,
            "Redo " + label, CommandOutputChannel::none);
    };
    result.undo_action = std::move(action);
    return result;
}

} // namespace nw::toolset
