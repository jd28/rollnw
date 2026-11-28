#include "object_edits.hpp"
#include <nw/profiles/nwn1/creature_ability_loadout.hpp>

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
std::optional<int32_t> read_creature_spell_value(smalls::Runtime& runtime,
    ObjectHandle object,
    CreatureSpellEditKind kind,
    const CreatureSpellEditRow& row)
{
    smalls::Value object_value = smalls::Value::make_object(object);
    object_value.type_id = runtime.object_subtype_for_tag(object.type);
    Vector<smalls::Value> args{
        object_value,
        smalls::Value::make_int(row.class_id),
        smalls::Value::make_int(row.spell_id),
    };
    const char* function = "get_known_spell_editor_value";
    if (kind == CreatureSpellEditKind::memorized) {
        function = "get_memorized_spell_editor_value";
        args.push_back(smalls::Value::make_int(row.metamagic));
    }

    const auto result = runtime.execute_script("nwn1.creature", function, args);
    if (!result.ok() || result.value.type_id != runtime.int_type()
        || result.value.data.ival < 0) {
        return std::nullopt;
    }
    return result.value.data.ival;
}

std::optional<int32_t> read_creature_spell_tier(smalls::Runtime& runtime,
    int32_t class_id,
    int32_t spell_id,
    int32_t metamagic)
{
    const auto result = runtime.execute_script("nwn1.creature", "effective_spell_level",
        {smalls::Value::make_int(class_id),
            smalls::Value::make_int(spell_id),
            smalls::Value::make_int(metamagic)});
    if (!result.ok() || result.value.type_id != runtime.int_type()
        || result.value.data.ival < 0 || result.value.data.ival > 9) {
        return std::nullopt;
    }
    return result.value.data.ival;
}

bool creature_spell_slot_matches(ObjectHandle object,
    const CreatureSpellEditRow& row,
    bool assigned)
{
    ObjectAbilityAssignment loadout;
    std::string error;
    if (!nwn1::capture_creature_spellbooks({&object, 1}, {&loadout, 1}, error)) { return false; }
    const auto entry = std::find_if(loadout.expected.begin(), loadout.expected.end(),
        [&row](const auto& candidate) {
            return candidate.source == row.class_id && candidate.tier == row.tier && candidate.slot == row.slot;
        });
    if (entry == loadout.expected.end()) {
        return !assigned;
    }
    if (!assigned) {
        return entry->ability < 0 && entry->modifier == 0 && entry->flags == 0;
    }
    return entry->ability == row.spell_id && entry->modifier == row.metamagic
        && entry->flags == row.flags;
}

bool write_creature_spell_value(smalls::Runtime& runtime,
    ObjectHandle object,
    CreatureSpellEditKind kind,
    const CreatureSpellEditRow& row,
    ObjectEditDirection direction)
{
    const auto values = patch_values(row, direction);
    smalls::Value object_value = smalls::Value::make_object(object);
    object_value.type_id = runtime.object_subtype_for_tag(object.type);
    Vector<smalls::Value> args{
        object_value,
        smalls::Value::make_int(row.class_id),
        smalls::Value::make_int(row.spell_id),
    };

    const char* function = nullptr;
    if (kind == CreatureSpellEditKind::known) {
        function = values.replacement != 0 ? "add_known_spell" : "remove_known_spell";
    } else {
        args.push_back(smalls::Value::make_int(row.metamagic));
        args.push_back(smalls::Value::make_int(row.tier));
        args.push_back(smalls::Value::make_int(row.slot));
        args.push_back(smalls::Value::make_int(static_cast<int32_t>(row.flags)));
        args.push_back(smalls::Value::make_bool(values.replacement > values.expected));
        function = "set_memorized_spell_slot";
    }

    const auto result = runtime.execute_script("nwn1.creature", function, args);
    return result.ok() && result.value.type_id == runtime.bool_type()
        && result.value.data.bval;
}

bool creature_spell_key_less(
    const CreatureSpellEditRow& lhs, const CreatureSpellEditRow& rhs) noexcept
{
    return std::tie(lhs.class_id, lhs.spell_id, lhs.metamagic)
        < std::tie(rhs.class_id, rhs.spell_id, rhs.metamagic);
}

ObjectEditApplyResult validate_creature_spell_batch(smalls::Runtime& runtime,
    const CreatureSpellEditBatch& batch,
    ObjectEditDirection direction)
{
    if (batch.rows.empty()) {
        return edit_result(ObjectEditStatus::empty, "Creature spell edit batch is empty");
    }
    if (batch.creature.type != ObjectType::creature
        || !valid_live_object(batch.creature)
        || batch.rows.size() > static_cast<size_t>(std::numeric_limits<uint32_t>::max())) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Creature spell edit target is invalid or stale");
    }

    for (size_t index = 0; index < batch.rows.size(); ++index) {
        const auto& row = batch.rows[index];
        const bool valid_known = batch.kind == CreatureSpellEditKind::known
            && row.metamagic == 0
            && row.tier == -1 && row.slot == -1 && row.flags == 0
            && (row.before == 0 || row.before == 1)
            && (row.after == 0 || row.after == 1);
        const bool valid_memorized = batch.kind == CreatureSpellEditKind::memorized
            && row.metamagic >= 0 && row.metamagic <= 255
            && row.tier >= 0 && row.tier <= 9 && row.slot >= 0 && row.flags <= 255
            && row.before >= 0 && row.after >= 0
            && std::abs(row.after - row.before) == 1;
        if (row.class_id < 0 || row.spell_id < 0 || row.before == row.after
            || (!valid_known && !valid_memorized)
            || (index > 0 && !creature_spell_key_less(batch.rows[index - 1], row))) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Creature spell edit row is invalid, unordered, or duplicated");
        }

        const auto current = read_creature_spell_value(runtime, batch.creature, batch.kind, row);
        if (!current) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Smalls rejected the Creature spell edit row");
        }
        if (*current != patch_values(row, direction).expected) {
            return edit_result(ObjectEditStatus::stale_value,
                "Creature spell value changed before the edit was applied");
        }
        if (batch.kind == CreatureSpellEditKind::memorized) {
            const auto values = patch_values(row, direction);
            const bool expected_assigned = values.replacement < values.expected;
            if (!creature_spell_slot_matches(batch.creature, row, expected_assigned)) {
                return edit_result(ObjectEditStatus::stale_value,
                    "Creature memorized spell slot changed before the edit was applied");
            }
        }
    }
    return edit_result(ObjectEditStatus::success);
}

CommandResult replay_creature_spell_edits(const CreatureSpellEditBatch& batch,
    ObjectEditDirection direction,
    std::string_view label,
    CommandContext& context)
{
    auto applied = apply_creature_spell_edits(kernel::runtime(), batch, direction);
    if (!applied.ok()) {
        return command_edit_result(CommandStatus::failed,
            applied.diagnostic.empty() ? "Creature spell edit failed" : std::move(applied.diagnostic),
            CommandOutputChannel::error);
    }
    mark_context_dirty(context);
    return command_edit_result(CommandStatus::success, std::string{label}, CommandOutputChannel::none);
}
} // namespace

std::optional<CreatureSpellEditBatch> make_creature_known_spell_edit(
    smalls::Runtime& runtime,
    ObjectHandle creature,
    int32_t class_id,
    int32_t spell_id,
    bool known)
{
    CreatureSpellEditRow row{
        .class_id = class_id,
        .spell_id = spell_id,
    };
    const auto current = read_creature_spell_value(
        runtime, creature, CreatureSpellEditKind::known, row);
    if (!current || *current == static_cast<int32_t>(known)) {
        return std::nullopt;
    }
    row.before = *current;
    row.after = known ? 1 : 0;
    return CreatureSpellEditBatch{
        .creature = creature,
        .kind = CreatureSpellEditKind::known,
        .rows = {row},
    };
}

std::optional<CreatureSpellEditBatch> make_creature_memorized_spell_edit(
    smalls::Runtime& runtime,
    ObjectHandle creature,
    int32_t class_id,
    int32_t spell_id,
    int32_t metamagic,
    int32_t delta)
{
    if (delta != -1 && delta != 1) {
        return std::nullopt;
    }
    CreatureSpellEditRow row{
        .class_id = class_id,
        .spell_id = spell_id,
        .metamagic = metamagic == 255 ? 0 : metamagic,
    };
    const auto current = read_creature_spell_value(
        runtime, creature, CreatureSpellEditKind::memorized, row);
    if (!current || (delta < 0 && *current == 0)) {
        return std::nullopt;
    }
    const auto tier = read_creature_spell_tier(
        runtime, class_id, spell_id, row.metamagic);
    if (!tier) {
        return std::nullopt;
    }

    ObjectAbilityAssignment loadout;
    std::string error;
    if (!nwn1::capture_creature_spellbooks({&creature, 1}, {&loadout, 1}, error)) { return std::nullopt; }
    const ObjectAbilityLoadoutEntry* target = nullptr;
    if (delta < 0) {
        const auto found = std::find_if(loadout.expected.begin(), loadout.expected.end(),
            [&row, tier](const auto& entry) {
                return entry.slot >= 0 && entry.source == row.class_id
                    && entry.tier >= *tier && entry.ability == row.spell_id
                    && entry.modifier == row.metamagic;
            });
        target = found == loadout.expected.end() ? nullptr : &*found;
    } else {
        auto object_value = smalls::Value::make_object(creature);
        object_value.type_id = runtime.object_subtype_for_tag(creature.type);
        const auto available = runtime.execute_script("nwn1.creature", "get_first_available_spell_slot",
            {object_value, smalls::Value::make_int(class_id), smalls::Value::make_int(*tier)});
        if (!available.ok() || available.value.type_id != runtime.int_type()
            || available.value.data.ival < 0) {
            return std::nullopt;
        }
        row.tier = *tier;
        row.slot = available.value.data.ival;
        row.flags = 1;
    }
    if (delta < 0) {
        if (!target) { return std::nullopt; }
        row.tier = target->tier;
        row.slot = target->slot;
        row.flags = target->flags;
    }
    row.before = *current;
    row.after = *current + delta;
    return CreatureSpellEditBatch{
        .creature = creature,
        .kind = CreatureSpellEditKind::memorized,
        .rows = {row},
    };
}

ObjectEditApplyResult apply_creature_spell_edits(smalls::Runtime& runtime,
    const CreatureSpellEditBatch& batch,
    ObjectEditDirection direction)
{
    auto validation = validate_creature_spell_batch(runtime, batch, direction);
    if (!validation.ok()) {
        return validation;
    }

    uint32_t applied_count = 0;
    for (const auto& row : batch.rows) {
        if (!write_creature_spell_value(runtime, batch.creature, batch.kind, row, direction)) {
            const auto rollback_direction = direction == ObjectEditDirection::forward
                ? ObjectEditDirection::inverse
                : ObjectEditDirection::forward;
            while (applied_count > 0) {
                --applied_count;
                (void)write_creature_spell_value(runtime, batch.creature, batch.kind,
                    batch.rows[applied_count], rollback_direction);
            }
            return edit_result(ObjectEditStatus::failed,
                "Smalls rejected the Creature spell write; applied rows were rolled back");
        }
        ++applied_count;
    }

    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::properties;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
    g_mutation_state.object = batch.creature;
    return {ObjectEditStatus::success, applied_count, {}};
}

CommandResult commit_creature_spell_edits(
    CreatureSpellEditBatch batch, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (active_tab
            && active_tab->kind != WorkspaceTabKind::preview
            && active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Creature spell editing is only available in blueprint preview and area tabs",
                CommandOutputChannel::warn);
        }
    }

    auto applied = apply_creature_spell_edits(
        kernel::runtime(), batch, ObjectEditDirection::forward);
    if (applied.status == ObjectEditStatus::empty) {
        return command_edit_result(
            CommandStatus::noop, std::move(applied.diagnostic), CommandOutputChannel::none);
    }
    if (!applied.ok()) {
        const bool internal_failure = applied.status == ObjectEditStatus::failed;
        return command_edit_result(internal_failure ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty()
                ? (internal_failure ? "Creature spell edit failed" : "Creature spell edit rejected")
                : std::move(applied.diagnostic),
            internal_failure ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(
        CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [batch, label](CommandContext& undo_context) {
        return replay_creature_spell_edits(
            batch, ObjectEditDirection::inverse, "Undo " + label, undo_context);
    };
    action->redo = [batch = std::move(batch), label](CommandContext& redo_context) {
        return replay_creature_spell_edits(
            batch, ObjectEditDirection::forward, "Redo " + label, redo_context);
    };
    result.undo_action = std::move(action);
    return result;
}

} // namespace nw::toolset
