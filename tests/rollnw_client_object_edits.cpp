#include <gtest/gtest.h>

#include "../tools/client/appearance_catalog.hpp"
#include "../tools/client/area_door_hooks.hpp"
#include "../tools/client/object_document.hpp"
#include "../tools/client/object_edits.hpp"
#include "../tools/client/workspace.hpp"
#include "../tools/ui/smalls_object_properties.hpp"

#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/ObjectText.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/profiles/nwn1/area_duplication.hpp>
#include <nw/profiles/nwn1/creature_ability_loadout.hpp>
#include <nw/profiles/nwn1/scriptbridge.hpp>
#include <nw/profiles/nwn1/toolset_visual.hpp>
#include <nw/rules/Class.hpp>
#include <nw/rules/Spell.hpp>
#include <nw/rules/feats.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numeric>
#include <tuple>
#include <type_traits>

#include <nlohmann/json.hpp>

namespace nwk = nw::kernel;

namespace {

nw::Sound* make_test_sound(
    bool positional,
    float distance_min = 1.0f,
    float distance_max = 10.0f,
    bool random_position = false)
{
    nw::GffBuilder builder{nw::Sound::serial_id};
    builder.top.add_field("TemplateResRef", nw::Resref{"test_sound"});
    builder.top.add_field("MinDistance", distance_min);
    builder.top.add_field("MaxDistance", distance_max);
    builder.top.add_field("Elevation", 0.0f);
    builder.top.add_field("Positional", uint8_t{positional});
    builder.top.add_field("RandomPosition", uint8_t{random_position});
    builder.build();
    nw::ResourceData resource;
    resource.bytes = builder.to_byte_array();
    nw::Gff gff{std::move(resource)};
    if (!gff.valid()) { return nullptr; }

    auto* sound = nwk::objects().make<nw::Sound>();
    if (!sound || !nw::deserialize(sound, gff.toplevel(), nw::SerializationProfile::blueprint)) {
        if (sound) { nwk::objects().destroy(sound->handle()); }
        return nullptr;
    }
    return sound;
}

nw::toolset::ObjectEditPatch sound_state_patch(
    nw::Sound* sound,
    std::string_view field,
    int32_t before,
    int32_t after)
{
    auto& runtime = nwk::runtime();
    const auto propset_type = runtime.type_id(
        "nwn1.propsets.SoundState", false);
    const auto* definition = runtime.get_struct_def(propset_type);
    EXPECT_NE(definition, nullptr);
    return {
        sound->handle(),
        propset_type,
        definition ? definition->field_index(field) : UINT32_MAX,
        before,
        after,
    };
}

nw::toolset::ObjectEditPatch creature_plot_patch(nw::Creature* creature, int32_t before, int32_t after)
{
    auto& runtime = nwk::runtime();
    const auto propset_type = runtime.type_id("nwn1.propsets.CreatureStats", false);
    const auto* definition = runtime.get_struct_def(propset_type);
    EXPECT_NE(definition, nullptr);
    return {
        creature->handle(),
        propset_type,
        definition ? definition->field_index("plot") : UINT32_MAX,
        before,
        after,
    };
}

int32_t read_plot(nw::Creature* creature)
{
    auto& runtime = nwk::runtime();
    const auto propset_type = runtime.type_id("nwn1.propsets.CreatureStats", false);
    const auto* definition = runtime.get_struct_def(propset_type);
    if (!definition) { return -1; }
    const auto field_index = definition->field_index("plot");
    if (field_index == UINT32_MAX) { return -1; }
    const auto propset = runtime.find_propset_ref(propset_type, creature->handle());
    const auto value = runtime.read_value_field_at_offset(
        propset, definition->fields[field_index].offset, runtime.int_type());
    return value.type_id == runtime.int_type() ? value.data.ival : -1;
}

bool read_feat(nw::Creature* creature, nw::Feat feat)
{
    auto& runtime = nwk::runtime();
    auto object = nw::smalls::Value::make_object(creature->handle());
    object.type_id = runtime.object_subtype_for_tag(creature->handle().type);
    nw::Vector<nw::smalls::Value> args{object, nw::smalls::Value::make_int(*feat)};
    const auto result = runtime.execute_script("nwn1.creature_state", "has_feat", args);
    return result.ok() && result.value.type_id == runtime.bool_type() && result.value.data.bval;
}

int32_t read_spell_editor_value(nw::Creature* creature,
    std::string_view function,
    nw::Class class_id,
    nw::Spell spell,
    std::optional<nw::MetaMagicCode> metamagic = std::nullopt)
{
    auto& runtime = nwk::runtime();
    auto object = nw::smalls::Value::make_object(creature->handle());
    object.type_id = runtime.object_subtype_for_tag(creature->handle().type);
    nw::Vector<nw::smalls::Value> args{
        object,
        nw::smalls::Value::make_int(*class_id),
        nw::smalls::Value::make_int(*spell),
    };
    if (metamagic) {
        args.push_back(nw::smalls::Value::make_int(**metamagic));
    }
    const auto result = runtime.execute_script("nwn1.creature", function, args);
    return result.ok() && result.value.type_id == runtime.int_type()
        ? result.value.data.ival
        : -1;
}

bool clear_creature_feats(nw::Creature* creature)
{
    auto& runtime = nwk::runtime();
    const auto propset_type = runtime.type_id("nwn1.propsets.CreatureStats", false);
    const auto* definition = runtime.get_struct_def(propset_type);
    if (!definition) { return false; }
    const auto field_index = definition->field_index("feats");
    if (field_index == UINT32_MAX) { return false; }
    const auto propset = runtime.find_propset_ref(propset_type, creature->handle());
    const auto array_value = runtime.read_value_field_at_offset(
        propset, definition->fields[field_index].offset,
        definition->fields[field_index].type_id);
    auto* feats = runtime.resolve_array(array_value);
    if (!feats) { return false; }
    feats->clear();
    return true;
}

std::optional<bool> item_has_inventory(
    nw::smalls::Runtime& runtime, nw::ObjectHandle item)
{
    auto object = nw::smalls::Value::make_object(item);
    object.type_id = runtime.object_subtype_for_tag(item.type);
    const auto result = runtime.execute_script(
        "nwn1.item", "item_editor_has_inventory", {object});
    return result.ok() && result.value.type_id == runtime.bool_type()
        ? std::optional{result.value.data.bval}
        : std::nullopt;
}

bool write_item_stats_int(nw::smalls::Runtime& runtime,
    nw::ObjectHandle item,
    std::string_view field,
    int32_t value)
{
    const auto type = runtime.type_id("nwn1.propsets.ItemStats", false);
    const auto propset = runtime.find_propset_ref(type, item);
    const auto* definition = runtime.get_struct_def(type);
    if (propset.type_id == nw::smalls::invalid_type_id || !definition) {
        return false;
    }
    const uint32_t field_index = definition->field_index(field);
    return field_index != UINT32_MAX
        && runtime.write_value_field_at_offset(propset,
            definition->fields[field_index].offset,
            runtime.int_type(),
            nw::smalls::Value::make_int(value));
}

std::optional<nw::toolset::ObjectAppearanceSelectors> first_other_door_appearance(
    nw::smalls::Runtime& runtime,
    nw::toolset::ObjectAppearanceSelectors current)
{
    const auto count = runtime.execute_script(
        "nwn1.doors", "count_genericdoors", {});
    if (!count.ok() || count.value.type_id != runtime.int_type()) {
        return std::nullopt;
    }

    for (int32_t row = 0; row < count.value.data.ival; ++row) {
        const nw::toolset::ObjectAppearanceSelectors candidate{0, row};
        if (candidate == current) { continue; }
        const auto exists = runtime.execute_script("nwn1.doors",
            "appearance_exists",
            {nw::smalls::Value::make_int(candidate.appearance),
                nw::smalls::Value::make_int(candidate.generic_type)});
        if (exists.ok() && exists.value.type_id == runtime.bool_type()
            && exists.value.data.bval) {
            return candidate;
        }
    }
    return std::nullopt;
}

std::optional<nw::toolset::ObjectAppearanceSelectors> first_tileset_door_appearance(
    nw::smalls::Runtime& runtime)
{
    const auto count = runtime.execute_script(
        "nwn1.doors", "count_doortypes", {});
    if (!count.ok() || count.value.type_id != runtime.int_type()) {
        return std::nullopt;
    }

    for (int32_t row = 1; row < count.value.data.ival; ++row) {
        const auto exists = runtime.execute_script("nwn1.doors",
            "appearance_exists",
            {nw::smalls::Value::make_int(row),
                nw::smalls::Value::make_int(0)});
        if (exists.ok() && exists.value.type_id == runtime.bool_type()
            && exists.value.data.bval) {
            return nw::toolset::ObjectAppearanceSelectors{row, 0};
        }
    }
    return std::nullopt;
}

nw::toolset::ObjectTransformState read_transform(nw::ObjectHandle object)
{
    const auto* spatial = nwk::objects().components().find_spatial(object);
    EXPECT_NE(spatial, nullptr);
    return spatial
        ? nw::toolset::ObjectTransformState{spatial->position, spatial->orientation, spatial->scale}
        : nw::toolset::ObjectTransformState{};
}

} // namespace

TEST(ClientObjectEdits, ReadOnlyCommitsPreserveObjectsAndDoNotCreateHistory)
{
    auto* module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(module, nullptr);
    auto* creature = nwk::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    nw::toolset::WorkspaceState workspace;
    workspace.ensure_default_tabs();
    workspace.read_only = true;
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    const auto epoch = nw::toolset::object_mutation_state().epoch;
    const auto plot = read_plot(creature);
    nw::toolset::ObjectEditBatch properties;
    properties.patches.push_back(creature_plot_patch(creature, plot, 1 - plot));
    const auto edited = nw::toolset::commit_object_edits(std::move(properties), "Change Plot", context);
    EXPECT_EQ(edited.status, nw::toolset::CommandStatus::rejected);
    EXPECT_FALSE(edited.undo_action);
    EXPECT_EQ(read_plot(creature), plot);

    const auto locals = module->locals.to_json(nw::SerializationProfile::any);
    nw::toolset::ObjectVariableEditBatch variables;
    variables.object = module->handle();
    variables.kind = nw::toolset::ObjectVariableEditKind::insert;
    variables.rows.push_back({.after = {.name = "read_only_probe", .type = nw::toolset::ObjectVariableType::string, .string = "must not be written"}});
    const auto inserted = nw::toolset::commit_object_variable_edits(std::move(variables), "Insert Variable", context);
    EXPECT_EQ(inserted.status, nw::toolset::CommandStatus::rejected);
    EXPECT_FALSE(inserted.undo_action);
    EXPECT_EQ(module->locals.to_json(nw::SerializationProfile::any), locals);
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch);
    EXPECT_FALSE(workspace.has_dirty_tabs());
}

TEST(ClientObjectEdits, PropsetIntBatchAppliesAndRejectsStaleValues)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    const int32_t before = read_plot(creature);
    ASSERT_TRUE(before == 0 || before == 1);
    nw::toolset::ObjectEditBatch batch;
    batch.patches.push_back(creature_plot_patch(creature, before, 1 - before));

    const auto epoch = nw::toolset::object_mutation_state().epoch;
    auto result = nw::toolset::apply_object_edits(
        nwk::runtime(), batch, nw::toolset::ObjectEditDirection::forward);
    EXPECT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(result.applied_count, 1);
    EXPECT_EQ(read_plot(creature), 1 - before);
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);

    result = nw::toolset::apply_object_edits(
        nwk::runtime(), batch, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(result.status, nw::toolset::ObjectEditStatus::stale_value);
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);

    result = nw::toolset::apply_object_edits(
        nwk::runtime(), batch, nw::toolset::ObjectEditDirection::inverse);
    EXPECT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(read_plot(creature), before);

    nw::toolset::ObjectEditBatch duplicate_batch;
    duplicate_batch.patches.push_back(creature_plot_patch(creature, before, 1 - before));
    duplicate_batch.patches.push_back(creature_plot_patch(creature, before, 1 - before));
    result = nw::toolset::apply_object_edits(
        nwk::runtime(), duplicate_batch, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(result.status, nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_EQ(read_plot(creature), before);
}

TEST(ClientObjectEdits, ObjectVariableNumericInputRejectsInvalidPrefixes)
{
    using Type = nw::toolset::ObjectVariableType;
    constexpr std::array integer_valid{"", "-", "0", "-2147483648", "999999999999"};
    constexpr std::array integer_invalid{"+", " 1", "1 ", "1.0", "12x"};
    constexpr std::array floating_valid{
        "", "-", ".", "-.", "0", ".5", "1.", "1e", "1E+", "1e-", "1e-2"};
    constexpr std::array floating_invalid{
        "+", "e", "-e", "1e2e", "1..0", "nan", "inf", " 1", "1f"};

    for (const auto value : integer_valid) {
        EXPECT_TRUE(nw::toolset::valid_object_variable_input_prefix(
            Type::integer, value))
            << value;
    }
    for (const auto value : integer_invalid) {
        EXPECT_FALSE(nw::toolset::valid_object_variable_input_prefix(
            Type::integer, value))
            << value;
    }
    for (const auto value : floating_valid) {
        EXPECT_TRUE(nw::toolset::valid_object_variable_input_prefix(
            Type::floating, value))
            << value;
    }
    for (const auto value : floating_invalid) {
        EXPECT_FALSE(nw::toolset::valid_object_variable_input_prefix(
            Type::floating, value))
            << value;
    }

    EXPECT_TRUE(nw::toolset::valid_object_variable_input_prefix(
        Type::string, "arbitrary text: 1.5!"));
    EXPECT_FALSE(nw::toolset::valid_object_variable_input_prefix(
        static_cast<Type>(0), "1"));
}

TEST(ClientObjectEdits, LocStringStrrefAcceptsOnlyDecimalRangeAndUnset)
{
    using nw::toolset::parse_locstring_strref;
    using nw::toolset::valid_locstring_strref_input_prefix;
    EXPECT_EQ(parse_locstring_strref(""), UINT32_MAX);
    EXPECT_EQ(parse_locstring_strref("0"), 0u);
    EXPECT_EQ(parse_locstring_strref("0001"), 1u);
    EXPECT_EQ(parse_locstring_strref("4294967294"), UINT32_MAX - 1u);
    for (const auto value : {"-", "-1", "-2", "+1", " 1", "1 ", "1.0", "4294967295", "4294967296", "999999999999999999999"}) {
        EXPECT_FALSE(parse_locstring_strref(value)) << value;
    }
    EXPECT_TRUE(valid_locstring_strref_input_prefix(""));
    EXPECT_TRUE(valid_locstring_strref_input_prefix("0"));
    EXPECT_TRUE(valid_locstring_strref_input_prefix("4294967294"));
    EXPECT_FALSE(valid_locstring_strref_input_prefix("-"));
    EXPECT_FALSE(valid_locstring_strref_input_prefix("-1"));
    EXPECT_FALSE(valid_locstring_strref_input_prefix("-2"));
    EXPECT_FALSE(valid_locstring_strref_input_prefix("4294967295"));
}

TEST(ClientObjectEdits, ObjectVariableSnapshotAndBatchEditsRoundTripExactRows)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    auto* locals = nwk::objects().components().get_or_create_locals(creature->handle());
    ASSERT_NE(locals, nullptr);
    locals->set_string("variable_z", "text");
    locals->set_int("variable_a", std::numeric_limits<int32_t>::min());
    locals->set_float("variable_m", 1.25f);
    locals->set_string("warning_integer", "1");
    locals->set_string("warning_float", "1.5");
    locals->set_string("warning_overflow", "2147483648");
    locals->set_string("warning_text", "1.5 suffix");

    nw::toolset::ObjectVariableSnapshot snapshot;
    nw::toolset::snapshot_object_variables(creature->handle(), snapshot);
    ASSERT_EQ(snapshot.status,
        nw::toolset::ObjectVariableSnapshotStatus::ready)
        << snapshot.diagnostic;
    const auto find_row = [&](std::string_view name,
                              nw::toolset::ObjectVariableType type) {
        return std::ranges::find_if(snapshot.rows, [&](const auto& row) {
            return row.variable.name == name && row.variable.type == type;
        });
    };
    const auto first = find_row(
        "variable_a", nw::toolset::ObjectVariableType::integer);
    const auto middle = find_row(
        "variable_m", nw::toolset::ObjectVariableType::floating);
    const auto last = find_row(
        "variable_z", nw::toolset::ObjectVariableType::string);
    ASSERT_NE(first, snapshot.rows.end());
    ASSERT_NE(middle, snapshot.rows.end());
    ASSERT_NE(last, snapshot.rows.end());
    EXPECT_LT(first, middle);
    EXPECT_LT(middle, last);
    EXPECT_EQ(first->variable.integer, std::numeric_limits<int32_t>::min());
    EXPECT_FLOAT_EQ(middle->variable.floating, 1.25f);
    EXPECT_EQ(last->variable.string, "text");

    const auto warning_integer = find_row(
        "warning_integer", nw::toolset::ObjectVariableType::string);
    const auto warning_float = find_row(
        "warning_float", nw::toolset::ObjectVariableType::string);
    const auto warning_overflow = find_row(
        "warning_overflow", nw::toolset::ObjectVariableType::string);
    const auto warning_text = find_row(
        "warning_text", nw::toolset::ObjectVariableType::string);
    ASSERT_NE(warning_integer, snapshot.rows.end());
    ASSERT_NE(warning_float, snapshot.rows.end());
    ASSERT_NE(warning_overflow, snapshot.rows.end());
    ASSERT_NE(warning_text, snapshot.rows.end());
    EXPECT_TRUE(nw::toolset::has_object_variable_warning(warning_integer->warnings,
        nw::toolset::ObjectVariableWarning::string_looks_integer));
    EXPECT_TRUE(nw::toolset::has_object_variable_warning(warning_float->warnings,
        nw::toolset::ObjectVariableWarning::string_looks_floating));
    EXPECT_TRUE(nw::toolset::has_object_variable_warning(warning_overflow->warnings,
        nw::toolset::ObjectVariableWarning::string_looks_floating));
    EXPECT_EQ(warning_text->warnings, nw::toolset::ObjectVariableWarning::none);
    EXPECT_NE(nw::toolset::object_variable_warning_description(
                  warning_integer->warnings)
                  .find("looks like an integer"),
        std::string_view::npos);

    nw::toolset::ObjectVariableEditBatch replace;
    replace.object = creature->handle();
    replace.kind = nw::toolset::ObjectVariableEditKind::replace;
    replace.rows.push_back({
        .before = last->variable,
        .after = {
            .name = "variable_renamed",
            .type = nw::toolset::ObjectVariableType::floating,
            .floating = -3.5f,
        },
    });

    const auto epoch = nw::toolset::object_mutation_state().epoch;
    auto applied = nw::toolset::apply_object_variable_edits(
        replace, nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(applied.ok()) << applied.diagnostic;
    EXPECT_EQ(applied.applied_count, 1);
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);
    EXPECT_EQ(locals->get_string("variable_z"), "");
    EXPECT_FLOAT_EQ(locals->get_float("variable_renamed"), -3.5f);

    applied = nw::toolset::apply_object_variable_edits(
        replace, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(applied.status, nw::toolset::ObjectEditStatus::stale_value);
    EXPECT_FLOAT_EQ(locals->get_float("variable_renamed"), -3.5f);

    applied = nw::toolset::apply_object_variable_edits(
        replace, nw::toolset::ObjectEditDirection::inverse);
    ASSERT_TRUE(applied.ok()) << applied.diagnostic;
    EXPECT_EQ(locals->get_string("variable_z"), "text");
    EXPECT_FLOAT_EQ(locals->get_float("variable_renamed"), 0.0f);

    nw::toolset::ObjectVariableEditBatch atomic;
    atomic.object = creature->handle();
    atomic.kind = nw::toolset::ObjectVariableEditKind::replace;
    atomic.rows.push_back({
        .before = first->variable,
        .after = {
            .name = "variable_a",
            .type = nw::toolset::ObjectVariableType::integer,
            .integer = 42,
        },
    });
    atomic.rows.push_back({
        .before = {
            .name = "missing",
            .type = nw::toolset::ObjectVariableType::string,
            .string = "stale",
        },
        .after = {
            .name = "missing",
            .type = nw::toolset::ObjectVariableType::string,
            .string = "changed",
        },
    });
    applied = nw::toolset::apply_object_variable_edits(
        atomic, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(applied.status, nw::toolset::ObjectEditStatus::stale_value);
    EXPECT_EQ(locals->get_int("variable_a"), std::numeric_limits<int32_t>::min());

    nw::toolset::ObjectVariableEditBatch nonfinite;
    nonfinite.object = creature->handle();
    nonfinite.kind = nw::toolset::ObjectVariableEditKind::insert;
    nonfinite.rows.push_back({
        .after = {
            .name = "invalid_float",
            .type = nw::toolset::ObjectVariableType::floating,
            .floating = std::numeric_limits<float>::infinity(),
        },
    });
    applied = nw::toolset::apply_object_variable_edits(
        nonfinite, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(applied.status, nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_FLOAT_EQ(locals->get_float("invalid_float"), 0.0f);

    nw::toolset::ObjectVariableEditBatch occupied_insert;
    occupied_insert.object = creature->handle();
    occupied_insert.kind = nw::toolset::ObjectVariableEditKind::insert;
    occupied_insert.rows.push_back({
        .after = {
            .name = "variable_a",
            .type = nw::toolset::ObjectVariableType::integer,
            .integer = 99,
        },
    });
    applied = nw::toolset::apply_object_variable_edits(
        occupied_insert, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(applied.status, nw::toolset::ObjectEditStatus::stale_value);
    EXPECT_EQ(locals->get_int("variable_a"), std::numeric_limits<int32_t>::min());

    locals->set_string("variable_a", "ambiguous");
    nw::toolset::snapshot_object_variables(creature->handle(), snapshot);
    ASSERT_EQ(snapshot.status,
        nw::toolset::ObjectVariableSnapshotStatus::ready)
        << snapshot.diagnostic;
    const auto duplicate_integer = std::ranges::find_if(snapshot.rows, [](const auto& row) {
        return row.variable.name == "variable_a"
            && row.variable.type == nw::toolset::ObjectVariableType::integer;
    });
    const auto duplicate_string = std::ranges::find_if(snapshot.rows, [](const auto& row) {
        return row.variable.name == "variable_a"
            && row.variable.type == nw::toolset::ObjectVariableType::string;
    });
    ASSERT_NE(duplicate_integer, snapshot.rows.end());
    ASSERT_NE(duplicate_string, snapshot.rows.end());
    EXPECT_TRUE(nw::toolset::has_object_variable_warning(duplicate_integer->warnings,
        nw::toolset::ObjectVariableWarning::duplicate_name));
    EXPECT_TRUE(nw::toolset::has_object_variable_warning(duplicate_string->warnings,
        nw::toolset::ObjectVariableWarning::duplicate_name));
    nw::toolset::ObjectVariableEditBatch duplicate_type_change;
    duplicate_type_change.object = creature->handle();
    duplicate_type_change.kind = nw::toolset::ObjectVariableEditKind::replace;
    duplicate_type_change.rows.push_back({
        .before = duplicate_string->variable,
        .after = {
            .name = "variable_a",
            .type = nw::toolset::ObjectVariableType::integer,
            .integer = 0,
        },
    });
    applied = nw::toolset::apply_object_variable_edits(
        duplicate_type_change, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(applied.status, nw::toolset::ObjectEditStatus::stale_value);
    EXPECT_EQ(locals->get_int("variable_a"), std::numeric_limits<int32_t>::min());
    EXPECT_EQ(locals->get_string("variable_a"), "ambiguous");
    locals->delete_string("variable_a");
}

TEST(ClientObjectEdits, ModuleVariableCommitUsesHomeDirtyUndoRedo)
{
    auto* module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(module, nullptr);
    constexpr std::string_view name{"rollnw_variable_editor_test"};
    module->locals.clear(name, nw::LocalVarType::integer);
    module->locals.clear(name, nw::LocalVarType::float_);
    module->locals.clear(name, nw::LocalVarType::string);

    nw::toolset::ObjectVariableEditBatch batch;
    batch.object = module->handle();
    batch.kind = nw::toolset::ObjectVariableEditKind::insert;
    batch.rows.push_back({
        .after = {
            .name = std::string{name},
            .type = nw::toolset::ObjectVariableType::string,
            .string = "module value",
        },
    });

    nw::toolset::WorkspaceState workspace;
    workspace.ensure_default_tabs();
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_object_variable_edits(
        std::move(batch), "Add Module variable", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(module->locals.get_string(name), "module value");
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_TRUE(workspace.active_tab()->dirty);

    workspace.push_undo(*committed.undo_action);
    auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(module->locals.get_string(name), "");

    auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    EXPECT_EQ(module->locals.get_string(name), "module value");
    const auto serialized = module->locals.to_json(nw::SerializationProfile::any);
    ASSERT_TRUE(serialized.contains(name));
    EXPECT_EQ(serialized.at(name).at("string"), "module value");
}

TEST(ClientObjectEdits, ObjectVariableCommitSuffixesSameTypeCollisions)
{
    auto* module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(module, nullptr);
    constexpr std::string_view base{"rollnw_variable_collision"};
    constexpr std::string_view second{"rollnw_variable_collision_2"};
    constexpr std::string_view third{"rollnw_variable_collision_3"};
    for (const auto name : {base, second, third}) {
        module->locals.clear(name, nw::LocalVarType::integer);
        module->locals.clear(name, nw::LocalVarType::float_);
        module->locals.clear(name, nw::LocalVarType::string);
    }
    module->locals.set_int(base, 11);
    module->locals.set_int(second, 22);
    module->locals.set_string(base, "same name, different type");

    nw::toolset::WorkspaceState workspace;
    workspace.ensure_default_tabs();
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    nw::toolset::ObjectVariableEditBatch insert;
    insert.object = module->handle();
    insert.kind = nw::toolset::ObjectVariableEditKind::insert;
    insert.rows.push_back({
        .after = {
            .name = std::string{base},
            .type = nw::toolset::ObjectVariableType::integer,
            .integer = 99,
        },
    });
    auto committed = nw::toolset::commit_object_variable_edits(
        std::move(insert), "Add colliding Module variable", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(module->locals.get_int(base), 11);
    EXPECT_EQ(module->locals.get_int(second), 22);
    EXPECT_EQ(module->locals.get_int(third), 99);
    EXPECT_EQ(module->locals.get_string(base), "same name, different type");

    workspace.push_undo(*committed.undo_action);
    auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(module->locals.get_int(base), 11);
    EXPECT_EQ(module->locals.get_int(second), 22);
    EXPECT_EQ(module->locals.get_int(third), 0);

    auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    EXPECT_EQ(module->locals.get_int(base), 11);
    EXPECT_EQ(module->locals.get_int(second), 22);
    EXPECT_EQ(module->locals.get_int(third), 99);

    constexpr std::string_view source{"rollnw_variable_rename_source"};
    constexpr std::string_view target{"rollnw_variable_rename_target"};
    for (const auto name : {source, target}) {
        module->locals.clear(name, nw::LocalVarType::integer);
        module->locals.clear(name, nw::LocalVarType::float_);
        module->locals.clear(name, nw::LocalVarType::string);
    }
    module->locals.set_int(source, 33);
    module->locals.set_string(target, "occupied by string");

    nw::toolset::ObjectVariableEditBatch rename;
    rename.object = module->handle();
    rename.kind = nw::toolset::ObjectVariableEditKind::replace;
    rename.rows.push_back({
        .before = {
            .name = std::string{source},
            .type = nw::toolset::ObjectVariableType::integer,
            .integer = 33,
        },
        .after = {
            .name = std::string{target},
            .type = nw::toolset::ObjectVariableType::integer,
            .integer = 33,
        },
    });
    committed = nw::toolset::commit_object_variable_edits(
        std::move(rename), "Rename colliding Module variable", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(module->locals.get_int(source), 0);
    EXPECT_EQ(module->locals.get_string(target), "occupied by string");
    EXPECT_EQ(module->locals.get_int(target), 33);

    workspace.push_undo(*committed.undo_action);
    undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(module->locals.get_int(source), 33);
    EXPECT_EQ(module->locals.get_string(target), "occupied by string");
    EXPECT_EQ(module->locals.get_int(target), 0);
}

TEST(ClientObjectEdits, CreatureFeatCommitSharesDirtyUndoRedoAndEpoch)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    const auto feat = nw::Feat::make(754);
    ASSERT_FALSE(read_feat(creature, feat));

    nw::toolset::ObjectEditBatch batch;
    batch.kind = nw::toolset::ObjectEditKind::creature_feat;
    batch.patches.push_back({creature->handle(), {}, static_cast<uint32_t>(*feat), 0, 1});

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    const auto epoch = nw::toolset::object_mutation_state().epoch;
    auto committed = nw::toolset::commit_object_edits(std::move(batch), "Assign feat", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_TRUE(read_feat(creature, feat));
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_TRUE(workspace.active_tab()->dirty);
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);

    workspace.push_undo(*committed.undo_action);
    auto undone = workspace.undo(context);
    EXPECT_TRUE(undone.ok()) << undone.message;
    EXPECT_FALSE(read_feat(creature, feat));
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 2);

    auto redone = workspace.redo(context);
    EXPECT_TRUE(redone.ok()) << redone.message;
    EXPECT_TRUE(read_feat(creature, feat));
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 3);
}

TEST(ClientObjectEdits, CreatureClassBatchesRejectPartialDuplicateAndStaleChanges)
{
    using namespace nw::toolset;
    ASSERT_NE(nwk::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* creature = nwk::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    auto& runtime = nwk::runtime();
    const auto object = creature->handle();
    const auto before = editable_creature_class_slots(runtime, object);
    ASSERT_EQ(before.size(), 16);
    ASSERT_EQ(before[0], 4);
    ASSERT_EQ(before[2], 5);
    ASSERT_EQ(before[4], -1);
    const auto epoch = object_mutation_state().epoch;
    const auto reject = [&](std::vector<ObjectEditPatch> patches, ObjectEditStatus status) {
        ObjectEditBatch batch{ObjectEditKind::creature_class_slot, std::move(patches)};
        EXPECT_EQ(apply_object_edits(runtime, batch, ObjectEditDirection::forward).status, status);
        EXPECT_EQ(editable_creature_class_slots(runtime, object), before);
        EXPECT_EQ(object_mutation_state().epoch, epoch);
    };
    reject({{object, {}, 4, -1, 8}}, ObjectEditStatus::invalid_batch); // Missing level.
    reject({{object, {}, 4, -1, 8}, {object, {}, 5, 0, 61}}, ObjectEditStatus::invalid_batch);
    reject({{object, {}, 4, -1, 4}, {object, {}, 5, 0, 1}}, ObjectEditStatus::invalid_batch);
    reject({{object, {}, 4, -1, 999999}, {object, {}, 5, 0, 1}}, ObjectEditStatus::invalid_batch);
    reject({{object, {}, 16, -1, 8}}, ObjectEditStatus::invalid_batch);
    reject({{object, {}, 0, 4, -1}}, ObjectEditStatus::invalid_batch); // Missing level clear.
    reject({{object, {}, 4, -1, 8}, {object, {}, 5, 1, 2}}, ObjectEditStatus::stale_value);

    // The complete candidate is validated, so replacing both IDs can swap classes.
    ObjectEditBatch swap{ObjectEditKind::creature_class_slot,
        {{object, {}, 0, 4, 5}, {object, {}, 2, 5, 4}}};
    ASSERT_TRUE(apply_object_edits(runtime, swap, ObjectEditDirection::forward).ok());
    auto changed = editable_creature_class_slots(runtime, object);
    EXPECT_EQ(changed[0], 5);
    EXPECT_EQ(changed[2], 4);
    EXPECT_EQ(changed[1], before[1]);
    EXPECT_EQ(changed[3], before[3]);
    ASSERT_TRUE(apply_object_edits(runtime, swap, ObjectEditDirection::inverse).ok());
    EXPECT_EQ(editable_creature_class_slots(runtime, object), before);
}

TEST(ClientObjectEdits, CreatureClassRemovalAndReplacementRestoreExactSpellbooks)
{
    using namespace nw::toolset;
    ASSERT_NE(nwk::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto& runtime = nwk::runtime();
    std::string error;
    nw::smalls::PropsetFieldBindings fields;
    ASSERT_TRUE(runtime.describe_propset_fields({}, fields, error)) << error;
    const auto capture_spells = [&](nw::ObjectHandle owner) {
        nw::ObjectAbilityAssignment captured;
        EXPECT_TRUE(nwn1::capture_creature_spellbooks({&owner, 1}, {&captured, 1}, error)) << error;
        return nw::serialize_ability_rows(captured.expected);
    };
    const auto add_spell = [&](nw::ObjectHandle owner, int32_t source) {
        nw::ObjectAbilityAssignment row;
        if (!nwn1::capture_creature_spellbooks({&owner, 1}, {&row, 1}, error)) { return false; }
        row.desired = row.expected;
        row.desired.push_back({source, 1, -1, 100, 0, 0});
        std::ranges::sort(row.desired, [](const auto& a, const auto& b) {
            return std::tie(a.source, a.tier, a.slot, a.ability)
                < std::tie(b.source, b.tier, b.slot, b.ability);
        });
        nw::PreparedObjectFields token;
        if (!nwn1::prepare_creature_spellbooks({&row, 1}, fields, {}, {}, token, error)) { return false; }
        return nw::publish_object_fields(runtime, nwk::strings(), std::move(token));
    };
    for (bool prepared : {false, true}) {
        for (bool remove : {false, true}) {
            SCOPED_TRACE(prepared);
            SCOPED_TRACE(remove);
            auto* actor = nwk::objects().load_file<nw::Creature>(prepared
                    ? "test_data/user/development/wizard_pm.utc"
                    : "test_data/user/development/sorcrdd.utc");
            ASSERT_NE(actor, nullptr);
            const auto object = actor->handle();
            auto before = editable_creature_class_slots(runtime, object);
            ASSERT_EQ(before.size(), 16);
            const int32_t source = prepared ? 10 : 9;
            uint32_t slot = 0;
            while (slot < 8 && before[2 * slot] != source) {
                ++slot;
            }
            ASSERT_LT(slot, 8);
            if (prepared) {
                uint32_t empty = 0;
                while (empty < 8 && before[2 * empty] >= 0) {
                    ++empty;
                }
                ASSERT_LT(empty, 8);
                // Also exercise an unrelated source alongside the prepared book.
                ObjectEditBatch cleric{ObjectEditKind::creature_class_slot,
                    {{object, {}, 2 * empty, -1, 2}, {object, {}, 2 * empty + 1, 0, 1}}};
                ASSERT_TRUE(apply_object_edits(runtime, cleric, ObjectEditDirection::forward).ok());
                ASSERT_TRUE(add_spell(object, 2));
            }
            before = editable_creature_class_slots(runtime, object);
            const auto spells_before = capture_spells(object);
            ASSERT_GT(spells_before.size(), 1);
            auto spells_after = nlohmann::json::array();
            for (const auto& spell : spells_before) {
                if (spell.at("source") != source) { spells_after.push_back(spell); }
            }
            ASSERT_LT(spells_after.size(), spells_before.size());
            EXPECT_EQ(spells_after.empty(), !prepared);

            ObjectEditBatch batch{ObjectEditKind::creature_class_slot,
                {{object, {}, 2 * slot, source, remove ? -1 : 8}}};
            if (remove) { batch.patches.push_back({object, {}, 2 * slot + 1, before[2 * slot + 1], 0}); }
            WorkspaceState workspace;
            workspace.open_tab("preview:classes", "Classes", WorkspaceTabKind::preview);
            CommandContext context;
            context.workspace = &workspace;
            context.active_tab_id = workspace.active_tab_id();
            const auto epoch = object_mutation_state().epoch;
            auto result = commit_creature_class_edits(std::move(batch), "Edit classes", context);
            ASSERT_TRUE(result.ok()) << result.message;
            ASSERT_TRUE(result.undo_action);
            workspace.push_undo(*result.undo_action);
            EXPECT_EQ(workspace.undo_count(), 1);
            EXPECT_EQ(object_mutation_state().epoch, epoch + 1);
            EXPECT_EQ(capture_spells(object), spells_after);
            const auto after = editable_creature_class_slots(runtime, object);
            EXPECT_EQ(after[2 * slot], remove ? -1 : 8);
            EXPECT_EQ(after[2 * slot + 1], remove ? 0 : before[2 * slot + 1]);

            nlohmann::json serialized;
            ASSERT_TRUE(nw::object_to_component_propset_json(actor, serialized, &runtime, nw::SerializationProfile::blueprint));
            auto* reloaded = nwk::objects().make<nw::Creature>();
            ASSERT_NE(reloaded, nullptr);
            ASSERT_TRUE(nw::object_from_component_propset_json(reloaded, nlohmann::json::parse(serialized.dump()),
                &runtime, nw::SerializationProfile::blueprint));
            EXPECT_EQ(editable_creature_class_slots(runtime, reloaded->handle()), after);
            EXPECT_EQ(capture_spells(reloaded->handle()), spells_after);

            ASSERT_TRUE(workspace.undo(context).ok());
            EXPECT_EQ(editable_creature_class_slots(runtime, object), before);
            EXPECT_EQ(capture_spells(object), spells_before);
            ASSERT_TRUE(workspace.redo(context).ok());
            EXPECT_EQ(editable_creature_class_slots(runtime, object), after);
            EXPECT_EQ(capture_spells(object), spells_after);

            ASSERT_TRUE(add_spell(object, source));
            const auto stale_spells = capture_spells(object);
            const auto stale_epoch = object_mutation_state().epoch;
            EXPECT_FALSE(workspace.undo(context).ok());
            EXPECT_EQ(editable_creature_class_slots(runtime, object), after);
            EXPECT_EQ(capture_spells(object), stale_spells);
            EXPECT_EQ(object_mutation_state().epoch, stale_epoch);
        }
    }
}

TEST(ClientObjectEdits, CreatureClassLevelCommitUsesSmallsAndRestoresUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    auto& runtime = nwk::runtime();
    auto levels = nw::toolset::editable_creature_class_levels(
        runtime, creature->handle());
    ASSERT_EQ(levels.size(), 8);
    ASSERT_GT(levels[0], 0);
    const int32_t before = levels[0];

    nw::toolset::ObjectEditBatch batch;
    batch.kind = nw::toolset::ObjectEditKind::creature_class_level;
    batch.patches.push_back({creature->handle(), {}, 0, before, before + 1});

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    const auto epoch = nw::toolset::object_mutation_state().epoch;
    auto committed = nw::toolset::commit_object_edits(
        std::move(batch), "Adjust class level", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    levels = nw::toolset::editable_creature_class_levels(runtime, creature->handle());
    ASSERT_EQ(levels.size(), 8);
    EXPECT_EQ(levels[0], before + 1);
    EXPECT_EQ(nw::toolset::object_mutation_state().kind,
        nw::toolset::ObjectMutationKind::properties);
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);

    workspace.push_undo(*committed.undo_action);
    auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    levels = nw::toolset::editable_creature_class_levels(runtime, creature->handle());
    ASSERT_EQ(levels.size(), 8);
    EXPECT_EQ(levels[0], before);

    auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    levels = nw::toolset::editable_creature_class_levels(runtime, creature->handle());
    ASSERT_EQ(levels.size(), 8);
    EXPECT_EQ(levels[0], before + 1);

    nw::toolset::ObjectEditBatch stale;
    stale.kind = nw::toolset::ObjectEditKind::creature_class_level;
    stale.patches.push_back({creature->handle(), {}, 0, before, before - 1});
    const auto rejected = nw::toolset::apply_object_edits(
        runtime, stale, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(rejected.status, nw::toolset::ObjectEditStatus::stale_value);

    nwk::objects().destroy(creature->handle());
}

TEST(ClientObjectEdits, CreatureKnownSpellCommitUsesSmallsAndRestoresUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/sorcrdd.utc");
    ASSERT_NE(creature, nullptr);
    ASSERT_EQ(read_spell_editor_value(creature, "get_known_spell_editor_value",
                  nw::Class::make(9), nw::Spell::make(100)),
        1);

    auto& runtime = nwk::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.known_spell_candidates", R"(
import nwn1.creature as C;
import core.array as A;
from nwn1.propsets import { CreatureLevels };
fn candidate(obj: Creature, known: bool): bool {
    var candidates = C.prepare_known_spell_edits({obj}, {9}, {100}, {known});
    if (A.len(candidates) != 1 || !C.validate_spellbook_edits({obj}, candidates)) { return false; }
    for (var row in candidates[0]) {
        if (row.class_id == 9 && row.slot == -1 && row.spell_id == 100) { return known; }
    }
    return !known;
}
fn invalid(obj: Creature): bool {
    var candidates = C.prepare_known_spell_edits({obj}, {9}, {100}, {false});
    var row = candidates[0][0];
    row.flags += 1;
    candidates[0][0] = row;
    return C.validate_spellbook_edits({obj}, candidates);
}
fn changed_rules(obj: Creature): bool {
    var candidates = C.prepare_known_spell_edits({obj}, {9}, {100}, {false});
    var levels = get_propset!(CreatureLevels)(obj);
    for (var i = 0; i < 8; i += 1) {
        if (levels.classes[i] != 9) { continue; }
        var prior = levels.class_levels[i];
        levels.class_levels[i] = 0;
        var accepted = C.validate_spellbook_edits({obj}, candidates);
        levels.class_levels[i] = prior;
        return accepted;
    }
    panic("Expected caster class missing");
    return true;
}
fn duplicate(obj: Creature): bool {
    C.prepare_known_spell_edits({obj, obj}, {9, 9}, {100, 100}, {false, false});
    return true;
}
fn mismatched(obj: Creature): bool {
    C.prepare_known_spell_edits({obj}, {}, {100}, {false});
    return true;
}
fn empty(): bool { return A.len(C.prepare_known_spell_edits({}, {}, {}, {})) == 0; }
)"),
        nullptr);
    nlohmann::json before_candidate, after_candidate;
    ASSERT_TRUE(nw::serialize(creature, before_candidate, nw::SerializationProfile::instance));
    auto object = nw::smalls::Value::make_object(creature->handle());
    object.type_id = runtime.object_subtype_for_tag(creature->handle().type);
    const auto project_candidate = [&](const char* name) {
        const nw::smalls::ProfileRecordSelection selection{
            creature->handle(), name, nw::smalls::PropsetClient::toolset, {9, 100}};
        std::vector<nw::smalls::ProfileRecordView> exports;
        std::vector<nw::smalls::Value> sources;
        nw::smalls::Runtime::ScopedRoots roots{runtime, 1};
        std::string error;
        ASSERT_TRUE(runtime.profile_record_sources({&selection, 1}, exports, sources, roots, error)) << error;
        ASSERT_EQ(exports.size(), 1u);
        ASSERT_EQ(sources.size(), 1u);
        EXPECT_EQ(exports[0].parameters, (std::vector<std::string>{"class", "spell"}));
        EXPECT_EQ(exports[0].clients, nw::smalls::PropsetClient::toolset);
        EXPECT_EQ(exports[0].fields.size(), 6u);
        const nw::smalls::PropsetFieldRequest field{runtime.type_id("nwn1.propsets.CreatureSpellbook", false), 0};
        nw::smalls::PropsetRecordBindings bindings;
        ASSERT_TRUE(runtime.describe_propset_records({&field, 1}, bindings, error)) << error;
        nw::smalls::PropsetRecordAssignment assignment;
        assignment.owner = creature->handle();
        const nw::smalls::PropsetRecordTarget target{assignment.owner, 0};
        ASSERT_TRUE(runtime.capture_propset_record_arrays(bindings, {&target, 1}, {&assignment.expected, 1}, error)) << error;
        const nw::smalls::RecordPageSelection page{0, exports[0].fields, 0, nw::smalls::record_snapshot_rows_limit};
        ASSERT_TRUE(nw::smalls::capture_record_arrays(runtime, sources, {&page, 1}, {&assignment.desired, 1}, error)) << error;
        auto status = nw::smalls::ProfileValidationStatus::unavailable;
        ASSERT_TRUE(runtime.profile_validate_record_assignments(bindings, {&assignment, 1}, error, &status, true)) << error;
        ASSERT_GT(assignment.desired.count, 0u);
        ++assignment.desired.integers[assignment.desired.columns[5].offset];
        EXPECT_FALSE(runtime.profile_validate_record_assignments(bindings, {&assignment, 1}, error, &status, true));
        EXPECT_EQ(status, nw::smalls::ProfileValidationStatus::rejected);
        EXPECT_TRUE(runtime.profile_validate_record_assignments(bindings, {&assignment, 1}, error, &status)) << error;
        auto denied = selection;
        denied.client = nw::smalls::PropsetClient::game;
        EXPECT_FALSE(runtime.profile_record_sources({&denied, 1}, exports, sources, roots, error));
    };
    project_candidate("authored_known_spell_remove_v1");
    ASSERT_FALSE(HasFatalFailure());
    const auto candidate = runtime.execute_script("test.known_spell_candidates", "candidate", {object, nw::smalls::Value::make_bool(false)});
    ASSERT_TRUE(candidate.ok()) << candidate.error_message;
    EXPECT_TRUE(candidate.value.data.bval);
    const auto invalid = runtime.execute_script("test.known_spell_candidates", "invalid", {object});
    ASSERT_TRUE(invalid.ok()) << invalid.error_message;
    EXPECT_FALSE(invalid.value.data.bval);
    const auto changed_rules = runtime.execute_script("test.known_spell_candidates", "changed_rules", {object});
    ASSERT_TRUE(changed_rules.ok()) << changed_rules.error_message;
    EXPECT_FALSE(changed_rules.value.data.bval);
    EXPECT_FALSE(runtime.execute_script("test.known_spell_candidates", "duplicate", {object}).ok());
    EXPECT_FALSE(runtime.execute_script("test.known_spell_candidates", "mismatched", {object}).ok());
    const auto empty = runtime.execute_script("test.known_spell_candidates", "empty", {});
    ASSERT_TRUE(empty.ok()) << empty.error_message;
    EXPECT_TRUE(empty.value.data.bval);
    ASSERT_TRUE(nw::serialize(creature, after_candidate, nw::SerializationProfile::instance));
    EXPECT_EQ(after_candidate, before_candidate);

    auto edit = nw::toolset::make_creature_known_spell_edit(nwk::runtime(),
        creature->handle(), *nw::Class::make(9), *nw::Spell::make(100), false);
    ASSERT_TRUE(edit);

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_creature_spell_edits(
        std::move(*edit), "Remove known spell", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(read_spell_editor_value(creature, "get_known_spell_editor_value",
                  nw::Class::make(9), nw::Spell::make(100)),
        0);

    workspace.push_undo(*committed.undo_action);
    EXPECT_TRUE(workspace.undo(context).ok());
    EXPECT_EQ(read_spell_editor_value(creature, "get_known_spell_editor_value",
                  nw::Class::make(9), nw::Spell::make(100)),
        1);
    EXPECT_TRUE(workspace.redo(context).ok());
    EXPECT_EQ(read_spell_editor_value(creature, "get_known_spell_editor_value",
                  nw::Class::make(9), nw::Spell::make(100)),
        0);
    ASSERT_TRUE(nw::serialize(creature, before_candidate, nw::SerializationProfile::instance));
    project_candidate("authored_known_spell_add_v1");
    ASSERT_FALSE(HasFatalFailure());
    const auto addition = runtime.execute_script("test.known_spell_candidates", "candidate",
        {object, nw::smalls::Value::make_bool(true)});
    ASSERT_TRUE(addition.ok()) << addition.error_message;
    EXPECT_TRUE(addition.value.data.bval);
    ASSERT_TRUE(nw::serialize(creature, after_candidate, nw::SerializationProfile::instance));
    EXPECT_EQ(after_candidate, before_candidate);
}

TEST(ClientObjectEdits, CreatureMemorizedSpellCommitRemovesOneExactUse)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/wizard_pm.utc");
    ASSERT_NE(creature, nullptr);
    const auto owner = creature->handle();
    nw::ObjectAbilityAssignment loadout;
    std::string error;
    const auto capture = [&] {
        return nwn1::capture_creature_spellbooks({&owner, 1}, {&loadout, 1}, error);
    };
    ASSERT_TRUE(capture()) << error;
    const auto target = std::find_if(loadout.expected.begin(), loadout.expected.end(),
        [](const auto& entry) {
            return entry.slot >= 0 && entry.source == *nw::Class::make(10)
                && entry.ability == *nw::Spell::make(100)
                && entry.modifier == *nw::metamagic_none;
        });
    ASSERT_NE(target, loadout.expected.end());
    loadout.desired = loadout.expected;
    loadout.desired[static_cast<size_t>(target - loadout.expected.begin())].flags = 0;
    nw::smalls::PropsetFieldBindings fields;
    ASSERT_TRUE(nwk::runtime().describe_propset_fields({}, fields, error)) << error;
    nw::PreparedObjectFields prepared;
    ASSERT_TRUE(nwn1::prepare_creature_spellbooks({&loadout, 1}, fields, {}, {}, prepared, error)) << error;
    ASSERT_TRUE(nw::publish_object_fields(nwk::runtime(), nwk::strings(), std::move(prepared)));
    const int32_t before = read_spell_editor_value(creature,
        "get_memorized_spell_editor_value", nw::Class::make(10),
        nw::Spell::make(100), nw::metamagic_none);
    ASSERT_GT(before, 0);

    auto& runtime = nwk::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.prepared_spell_candidates", R"(
import nwn1.creature as C;
import nwn1.spellbook as S;
import core.array as A;
fn candidate(obj: Creature, delta: int): int {
    var candidates = C.prepare_memorized_spell_edits({obj}, {10}, {100}, {0}, {delta});
    if (A.len(candidates) != 1 || !C.validate_spellbook_edits({obj}, candidates)) { return -1; }
    return S.count_prepared_spells(candidates[0], 10, 100, 0);
}
fn duplicate(obj: Creature): bool {
    C.prepare_memorized_spell_edits({obj, obj}, {10, 10}, {100, 100}, {0, 0}, {-1, -1});
    return true;
}
fn mismatched(obj: Creature): bool {
    C.prepare_memorized_spell_edits({obj}, {10}, {100}, {}, {-1});
    return true;
}
fn empty(): bool { return A.len(C.prepare_memorized_spell_edits({}, {}, {}, {}, {})) == 0; }
)"),
        nullptr);
    nlohmann::json before_candidate, after_candidate;
    ASSERT_TRUE(nw::serialize(creature, before_candidate, nw::SerializationProfile::instance));
    auto object = nw::smalls::Value::make_object(owner);
    object.type_id = runtime.object_subtype_for_tag(owner.type);
    const auto candidate = runtime.execute_script("test.prepared_spell_candidates", "candidate",
        {object, nw::smalls::Value::make_int(-1)});
    ASSERT_TRUE(candidate.ok()) << candidate.error_message;
    EXPECT_EQ(candidate.value.data.ival, before - 1);
    EXPECT_FALSE(runtime.execute_script("test.prepared_spell_candidates", "duplicate", {object}).ok());
    EXPECT_FALSE(runtime.execute_script("test.prepared_spell_candidates", "mismatched", {object}).ok());
    EXPECT_FALSE(runtime.execute_script("test.prepared_spell_candidates", "candidate",
                            {object, nw::smalls::Value::make_int(0)})
            .ok());
    const auto empty = runtime.execute_script("test.prepared_spell_candidates", "empty", {});
    ASSERT_TRUE(empty.ok()) << empty.error_message;
    EXPECT_TRUE(empty.value.data.bval);
    ASSERT_TRUE(nw::serialize(creature, after_candidate, nw::SerializationProfile::instance));
    EXPECT_EQ(after_candidate, before_candidate);

    auto edit = nw::toolset::make_creature_memorized_spell_edit(nwk::runtime(),
        creature->handle(), *nw::Class::make(10), *nw::Spell::make(100),
        *nw::metamagic_none, -1);
    ASSERT_TRUE(edit);
    ASSERT_EQ(edit->rows.size(), 1);
    const auto edited_row = edit->rows.front();
    EXPECT_EQ(edited_row.flags, 0);

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_creature_spell_edits(
        std::move(*edit), "Remove memorized spell", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(read_spell_editor_value(creature, "get_memorized_spell_editor_value",
                  nw::Class::make(10), nw::Spell::make(100), nw::metamagic_none),
        before - 1);
    ASSERT_TRUE(capture()) << error;
    EXPECT_FALSE(std::any_of(loadout.expected.begin(), loadout.expected.end(),
        [&edited_row](const auto& entry) {
            return entry.source == edited_row.class_id && entry.tier == edited_row.tier
                && entry.slot == edited_row.slot && entry.ability == edited_row.spell_id;
        }));

    workspace.push_undo(*committed.undo_action);
    EXPECT_TRUE(workspace.undo(context).ok());
    EXPECT_EQ(read_spell_editor_value(creature, "get_memorized_spell_editor_value",
                  nw::Class::make(10), nw::Spell::make(100), nw::metamagic_none),
        before);
    ASSERT_TRUE(capture()) << error;
    const auto restored = std::find_if(loadout.expected.begin(), loadout.expected.end(),
        [&edited_row](const auto& entry) {
            return entry.source == edited_row.class_id && entry.tier == edited_row.tier
                && entry.slot == edited_row.slot && entry.ability == edited_row.spell_id
                && entry.modifier == edited_row.metamagic;
        });
    ASSERT_NE(restored, loadout.expected.end());
    EXPECT_EQ(restored->flags, 0);
    EXPECT_TRUE(workspace.redo(context).ok());
    EXPECT_EQ(read_spell_editor_value(creature, "get_memorized_spell_editor_value",
                  nw::Class::make(10), nw::Spell::make(100), nw::metamagic_none),
        before - 1);
    ASSERT_TRUE(capture()) << error;
    EXPECT_FALSE(std::any_of(loadout.expected.begin(), loadout.expected.end(),
        [&edited_row](const auto& entry) {
            return entry.source == edited_row.class_id && entry.tier == edited_row.tier
                && entry.slot == edited_row.slot && entry.ability == edited_row.spell_id;
        }));

    // Imported archives need not materialize empty slots. The normal add control
    // must use rule capacity and preserve exact spell counts through undo/redo.
    ASSERT_TRUE(capture()) << error;
    loadout.desired = loadout.expected;
    std::erase_if(loadout.desired, [](const auto& entry) {
        return entry.slot >= 0 && entry.ability < 0;
    });
    ASSERT_TRUE(nwn1::prepare_creature_spellbooks({&loadout, 1}, fields, {}, {}, prepared, error)) << error;
    ASSERT_TRUE(nw::publish_object_fields(nwk::runtime(), nwk::strings(), std::move(prepared)));
    ASSERT_TRUE(nw::serialize(creature, before_candidate, nw::SerializationProfile::instance));
    const auto prepared_candidate = runtime.execute_script("test.prepared_spell_candidates", "candidate",
        {object, nw::smalls::Value::make_int(1)});
    ASSERT_TRUE(prepared_candidate.ok()) << prepared_candidate.error_message;
    EXPECT_EQ(prepared_candidate.value.data.ival, before);
    ASSERT_TRUE(nw::serialize(creature, after_candidate, nw::SerializationProfile::instance));
    EXPECT_EQ(after_candidate, before_candidate);
    auto addition = nw::toolset::make_creature_memorized_spell_edit(nwk::runtime(),
        owner, 10, 100, *nw::metamagic_none, 1);
    ASSERT_TRUE(addition);
    ASSERT_TRUE(capture()) << error;
    const auto added_slot = addition->rows.front();
    EXPECT_FALSE(std::any_of(loadout.expected.begin(), loadout.expected.end(),
        [&](const auto& entry) {
            return entry.source == added_slot.class_id && entry.tier == added_slot.tier
                && entry.slot == added_slot.slot;
        }));
    auto added = nw::toolset::commit_creature_spell_edits(std::move(*addition), "Prepare spell", context);
    ASSERT_TRUE(added.ok()) << added.message;
    ASSERT_TRUE(added.undo_action);
    workspace.push_undo(*added.undo_action);
    EXPECT_EQ(read_spell_editor_value(creature, "get_memorized_spell_editor_value",
                  nw::Class::make(10), nw::Spell::make(100), nw::metamagic_none),
        before);
    EXPECT_TRUE(workspace.undo(context).ok());
    EXPECT_EQ(read_spell_editor_value(creature, "get_memorized_spell_editor_value",
                  nw::Class::make(10), nw::Spell::make(100), nw::metamagic_none),
        before - 1);
    EXPECT_TRUE(workspace.redo(context).ok());
    EXPECT_EQ(read_spell_editor_value(creature, "get_memorized_spell_editor_value",
                  nw::Class::make(10), nw::Spell::make(100), nw::metamagic_none),
        before);
}

TEST(ClientObjectEdits, CreatureInventoryEquipRestoresExactPositionAcrossUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    auto* item = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(item, nullptr);
    ASSERT_TRUE(creature->inventory().add_item(item));
    ASSERT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::belt), nullptr);

    const auto before = creature->inventory().items.back();
    auto edit = nw::toolset::make_creature_inventory_equip_edit(
        creature->handle(),
        static_cast<uint32_t>(creature->inventory().items.size() - 1),
        nw::EquipIndex::belt);
    ASSERT_TRUE(edit);

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    const auto epoch = nw::toolset::object_mutation_state().epoch;
    auto committed = nw::toolset::commit_creature_inventory_edits(
        std::move(*edit), "Equip item", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::belt), item);
    EXPECT_FALSE(creature->inventory().has_item(item));
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);
    EXPECT_EQ(nw::toolset::object_mutation_state().kind,
        nw::toolset::ObjectMutationKind::visual);
    EXPECT_EQ(nw::toolset::object_mutation_state().visual_kind,
        nw::toolset::ObjectVisualMutationKind::detail);
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_TRUE(workspace.active_tab()->dirty);

    workspace.push_undo(*committed.undo_action);
    auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::belt), nullptr);
    ASSERT_TRUE(creature->inventory().has_item(item));
    const auto restored = std::find_if(creature->inventory().items.begin(),
        creature->inventory().items.end(), [item](const auto& entry) {
            return entry.item.template is<nw::ObjectHandle>()
                && entry.item.template as<nw::ObjectHandle>() == item->handle();
        });
    ASSERT_NE(restored, creature->inventory().items.end());
    EXPECT_EQ(restored->pos_x, before.pos_x);
    EXPECT_EQ(restored->pos_y, before.pos_y);
    EXPECT_EQ(restored->infinite, before.infinite);

    auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::belt), item);
    EXPECT_FALSE(creature->inventory().has_item(item));
}

TEST(ClientObjectEdits, EquipmentReplacementUndoRestoresExactInventoryAndPersists)
{
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    auto& runtime = nwk::runtime();
    auto* callbacks = runtime.load_module_from_source("test.equipment_authoring_notifications", R"(
        import core.item as Base;
        import nwn1.item as Items;
        var authored = 0;
        var gameplay = 0;
        fn changed(_creature: Creature, _changes: array!(Base.EquipmentChange), authoring: bool) {
            if (authoring) { authored += 1; } else { gameplay += 1; }
        }
        fn setup() { Items.add_on_equipment_changed_callback(changed); }
        fn counts(): int { return authored * 10 + gameplay; }
    )");
    ASSERT_NE(callbacks, nullptr);
    ASSERT_EQ(callbacks->errors(), 0);
    ASSERT_TRUE(runtime.execute_script(callbacks, "setup").ok());
    auto* creature = nwk::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* old = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    auto* incoming = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_TRUE(creature && old && incoming);
    nwk::objects().components().get_or_create_locals(incoming->handle())->set_int("replacement", 1);
    ASSERT_TRUE(nw::equip_item_in_slot(creature, old, nw::EquipIndex::belt));
    ASSERT_TRUE(creature->inventory().add_item(incoming));
    const auto before = creature->inventory().items.front();
    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    auto edit = nw::toolset::make_creature_inventory_equip_edit(creature->handle(), 0, nw::EquipIndex::belt);
    ASSERT_TRUE(edit);
    auto result = nw::toolset::commit_creature_inventory_edits(std::move(*edit), "Replace equipment", context);
    ASSERT_TRUE(result.ok()) << result.message;
    ASSERT_TRUE(result.undo_action);
    workspace.push_undo(*result.undo_action);
    EXPECT_EQ(workspace.undo_count(), 1u);
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::belt), incoming);
    EXPECT_EQ(nw::inventory_item_ptr(creature->inventory().items.front()), old);
    ASSERT_TRUE(workspace.undo(context).ok());
    ASSERT_EQ(creature->inventory().items.size(), 1u);
    EXPECT_EQ(creature->inventory().items.front(), before);
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::belt), old);
    ASSERT_TRUE(workspace.redo(context).ok());
    const auto notifications = runtime.execute_script(callbacks, "counts");
    ASSERT_TRUE(notifications.ok()) << notifications.error_message;
    EXPECT_EQ(notifications.value.data.ival, 30);
    for (const auto profile : {nw::SerializationProfile::blueprint, nw::SerializationProfile::instance}) {
        nlohmann::json saved, roundtrip;
        ASSERT_TRUE(nw::serialize(creature, saved, profile));
        auto* copy = nwk::objects().make<nw::Creature>();
        ASSERT_TRUE(nw::deserialize(copy, saved, profile));
        ASSERT_TRUE(nw::serialize(copy, roundtrip, profile));
        EXPECT_EQ(roundtrip, saved);
        nwk::objects().destroy(copy->handle());
    }

    auto* area = nwk::objects().make_area(nw::Resref{"start"});
    ASSERT_NE(area, nullptr);
    area->creatures.push_back(creature);
    const std::filesystem::path project = "tmp/client_equipment_replacement";
    std::filesystem::create_directories(project);
    const std::string filename = "equipment.caf.json";
    {
        std::ofstream placeholder{project / filename};
        placeholder << "{}\n";
    }
    auto& area_tab = workspace.open_area_tab(filename, "Equipment");
    ASSERT_TRUE(area_tab.document.adopt(area->handle()));
    area_tab.dirty = true;
    const std::array<std::string_view, 1> ids{area_tab.id};
    const auto saved = nw::toolset::save_workspace_documents(workspace, project, ids);
    ASSERT_TRUE(saved.ok()) << saved.message;
    std::ifstream file{project / filename};
    ASSERT_TRUE(file);
    auto* loaded_area = nwk::objects().make<nw::Area>();
    ASSERT_TRUE(nw::deserialize(loaded_area, nlohmann::json::parse(file)));
    ASSERT_EQ(loaded_area->creatures.size(), area->creatures.size());
    nlohmann::json expected, persisted;
    ASSERT_TRUE(nw::serialize(creature, expected, nw::SerializationProfile::instance));
    ASSERT_TRUE(nw::serialize(loaded_area->creatures.back(), persisted, nw::SerializationProfile::instance));
    EXPECT_EQ(persisted, expected);
    loaded_area->clear();
    nwk::objects().destroy(loaded_area->handle());
}

TEST(ClientObjectEdits, CreatureItemPlacementUsesExactInventoryCellAcrossUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    auto* item = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(item, nullptr);
    const auto* layout = nwk::objects().components().find_item_layout(item->handle());
    ASSERT_NE(layout, nullptr);
    const auto target = creature->inventory().find_slot(
        layout->inventory_width, layout->inventory_height);
    ASSERT_GE(target.page, 0);

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    const std::array placements{nw::toolset::CreatureItemPlacement{
        .item = item->handle(),
        .target = nw::toolset::CreatureItemPlacementTarget::inventory,
        .page = target.page,
        .row = target.row,
        .column = target.col,
    }};

    auto committed = nw::toolset::place_creature_items(
        creature->handle(), placements, "Place item", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    ASSERT_TRUE(creature->inventory().has_item(item));
    const auto& entry = creature->inventory().items.back();
    EXPECT_EQ(creature->inventory().xy_to_slot(entry.pos_x, entry.pos_y).page, target.page);
    EXPECT_EQ(creature->inventory().xy_to_slot(entry.pos_x, entry.pos_y).row, target.row);
    EXPECT_EQ(creature->inventory().xy_to_slot(entry.pos_x, entry.pos_y).col, target.col);

    workspace.push_undo(*committed.undo_action);
    const auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_FALSE(creature->inventory().has_item(item));
    EXPECT_TRUE(nwk::objects().valid(item->handle()));

    const auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    EXPECT_TRUE(creature->inventory().has_item(item));
}

TEST(ClientObjectEdits, CreatureItemPlacementEquipsAndDetachesAcrossUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    ASSERT_TRUE(clear_creature_feats(creature));
    ASSERT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::righthand), nullptr);
    auto* item = nwk::objects().load<nw::Item>("nw_wswss001");
    ASSERT_NE(item, nullptr);
    EXPECT_FALSE(nwn1::equip_item(creature, item, nw::EquipIndex::righthand));

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    const std::array placements{nw::toolset::CreatureItemPlacement{
        .item = item->handle(),
        .target = nw::toolset::CreatureItemPlacementTarget::equipment,
        .slot = nw::EquipIndex::righthand,
    }};

    auto committed = nw::toolset::place_creature_items(
        creature->handle(), placements, "Equip item", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::righthand), item);

    workspace.push_undo(*committed.undo_action);
    const auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::righthand), nullptr);
    EXPECT_FALSE(creature->inventory().has_item(item));
    EXPECT_TRUE(nwk::objects().valid(item->handle()));

    const auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::righthand), item);
}

TEST(ClientObjectEdits, CreatureItemPlacementRejectsOutOfBoundsAndDestroysInput)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    auto* item = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(item, nullptr);
    const auto item_handle = item->handle();

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    const std::array placements{nw::toolset::CreatureItemPlacement{
        .item = item_handle,
        .target = nw::toolset::CreatureItemPlacementTarget::inventory,
        .page = 0,
        .row = creature->inventory().rows(),
        .column = 0,
    }};

    const auto rejected = nw::toolset::place_creature_items(
        creature->handle(), placements, "Place item", context);
    EXPECT_EQ(rejected.status, nw::toolset::CommandStatus::rejected);
    EXPECT_FALSE(nwk::objects().valid(item_handle));
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST(ClientObjectEdits, ItemPlacementUsesExactInventoryCellAcrossUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* owner = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    auto* item = nwk::objects().load<nw::Item>("nw_wswss001");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(item, nullptr);
    auto& runtime = nwk::runtime();
    ASSERT_EQ(item_has_inventory(runtime, owner->handle()), false);
    ASSERT_TRUE(write_item_stats_int(runtime, owner->handle(), "base_item", 66));
    ASSERT_EQ(item_has_inventory(runtime, owner->handle()), true);
    const auto* layout = nwk::objects().components().find_item_layout(item->handle());
    ASSERT_NE(layout, nullptr);
    const auto target = owner->inventory().find_slot(
        layout->inventory_width, layout->inventory_height);
    ASSERT_EQ(target.page, 0);

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    const std::array placements{nw::toolset::ItemPlacement{
        .item = item->handle(),
        .target = nw::toolset::ItemPlacementTarget::inventory,
        .page = target.page,
        .row = target.row,
        .column = target.col,
    }};

    auto committed = nw::toolset::place_items(
        owner->handle(), placements, "Place item", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    ASSERT_TRUE(owner->inventory().has_item(item));
    const auto placed = owner->inventory().xy_to_slot(
        owner->inventory().items.back().pos_x,
        owner->inventory().items.back().pos_y);
    EXPECT_EQ(placed.page, target.page);
    EXPECT_EQ(placed.row, target.row);
    EXPECT_EQ(placed.col, target.col);

    workspace.push_undo(*committed.undo_action);
    ASSERT_TRUE(workspace.undo(context).ok());
    EXPECT_FALSE(owner->inventory().has_item(item));
    EXPECT_TRUE(nwk::objects().valid(item->handle()));
    ASSERT_TRUE(workspace.redo(context).ok());
    EXPECT_TRUE(owner->inventory().has_item(item));
}

TEST(ClientObjectEdits, PlaceableItemPlacementUsesExactInventoryCellAcrossUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* owner = nwk::objects().make<nw::Placeable>();
    auto* item = nwk::objects().load<nw::Item>("nw_wswss001");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(item, nullptr);
    const auto* layout = nwk::objects().components().find_item_layout(item->handle());
    ASSERT_NE(layout, nullptr);
    const auto target = owner->inventory().find_slot(
        layout->inventory_width, layout->inventory_height);
    ASSERT_GE(target.page, 0);

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    const std::array placements{nw::toolset::ItemPlacement{
        .item = item->handle(),
        .target = nw::toolset::ItemPlacementTarget::inventory,
        .page = target.page,
        .row = target.row,
        .column = target.col,
    }};

    auto committed = nw::toolset::place_items(
        owner->handle(), placements, "Place item", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_TRUE(owner->inventory().has_item(item));

    workspace.push_undo(*committed.undo_action);
    EXPECT_TRUE(workspace.undo(context).ok());
    EXPECT_FALSE(owner->inventory().has_item(item));
    EXPECT_TRUE(nwk::objects().valid(item->handle()));
    EXPECT_TRUE(workspace.redo(context).ok());
    EXPECT_TRUE(owner->inventory().has_item(item));
}

TEST(ClientObjectEdits, InventoryRemovalRestoresExactRowsAndPersistsAllOwners)
{
    using namespace nw::toolset;
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    const std::filesystem::path project = "tmp/client_inventory_removal";
    std::filesystem::create_directories(project);
    const auto verify = [&](auto* owner, nw::Inventory& inventory, const char* filename) {
        using Object = std::remove_pointer_t<decltype(owner)>;
        SCOPED_TRACE(filename);
        std::array<nw::ObjectHandle, 3> added;
        for (size_t index = 0; index < added.size(); ++index) {
            auto* item = nwk::objects().load<nw::Item>("x2_it_mbelt001");
            ASSERT_NE(item, nullptr);
            if (!inventory.can_add_item(item)) { ASSERT_TRUE(inventory.add_page()); }
            ASSERT_TRUE(inventory.add_item(item));
            added[index] = item->handle();
            inventory.items.back().infinite = index == 0;
        }
        const auto before = inventory.to_json(nw::SerializationProfile::instance);
        const auto before_grid = inventory.inventory_bitset;
        const auto pages = inventory.pages();
        std::vector<nw::InventoryItem> before_entries(inventory.items.begin(), inventory.items.end());
        auto after = before;
        after.erase(after.size() - 1);
        after.erase(after.size() - 2);
        WorkspaceState workspace;
        auto& tab = workspace.open_tab(filename, filename, WorkspaceTabKind::preview);
        tab.detail = filename;
        ASSERT_TRUE(tab.document.adopt(owner->handle()));
        CommandContext context;
        context.workspace = &workspace;
        context.active_tab_id = workspace.active_tab_id();
        ASSERT_TRUE(owner->save(project / filename, "json"));
        const std::array removed{added[2], added[0]};
        const auto epoch = object_mutation_state().epoch;
        auto result = remove_inventory_items(owner->handle(), removed, "Remove inventory items", context);
        ASSERT_TRUE(result.ok()) << result.message;
        ASSERT_TRUE(result.undo_action);
        workspace.push_undo(*result.undo_action);
        result.undo_action.reset();
        EXPECT_EQ(object_mutation_state().epoch, epoch + 1);
        EXPECT_EQ(object_mutation_state().kind, ObjectMutationKind::properties);
        EXPECT_EQ(object_mutation_state().visual_kind, ObjectVisualMutationKind::none);
        EXPECT_TRUE(workspace.active_tab()->dirty);
        EXPECT_EQ(inventory.to_json(nw::SerializationProfile::instance), after);
        EXPECT_EQ(inventory.pages(), pages);
        EXPECT_TRUE(nwk::objects().valid(added[0]));
        EXPECT_TRUE(nwk::objects().valid(added[2]));

        const auto check_persisted = [&] {
            const std::array<std::string_view, 1> ids{filename};
            const auto saved = save_workspace_documents(workspace, project, ids);
            ASSERT_TRUE(saved.ok()) << saved.message;
            EXPECT_FALSE(workspace.active_tab()->dirty);
            auto* loaded = nwk::objects().load_file<Object>(project / filename);
            ASSERT_NE(loaded, nullptr);
            const auto& loaded_inventory = [&]() -> const nw::Inventory& {
                if constexpr (std::is_same_v<Object, nw::Store>) {
                    return loaded->inventory().potions;
                } else {
                    return loaded->inventory();
                }
            }();
            EXPECT_EQ(loaded_inventory.to_json(nw::SerializationProfile::instance),
                inventory.to_json(nw::SerializationProfile::instance));
            nwk::objects().destroy(loaded->handle());
        };
        check_persisted();
        ASSERT_TRUE(workspace.undo(context).ok());
        EXPECT_EQ(inventory.to_json(nw::SerializationProfile::instance), before);
        EXPECT_EQ(inventory.inventory_bitset, before_grid);
        ASSERT_EQ(inventory.items.size(), before_entries.size());
        for (size_t index = 0; index < before_entries.size(); ++index) {
            EXPECT_EQ(inventory.items[index].item, before_entries[index].item);
            EXPECT_EQ(inventory.items[index].infinite, before_entries[index].infinite);
        }
        check_persisted();
        ASSERT_TRUE(workspace.redo(context).ok());
        EXPECT_EQ(inventory.to_json(nw::SerializationProfile::instance), after);
        check_persisted();

        // The same owner and command also persist inside an Area document.
        auto* area = nwk::objects().make_area(nw::Resref{"start"});
        ASSERT_NE(area, nullptr);
        EXPECT_EQ(tab.document.release(), owner->handle());
        tab.undo_stack.clear();
        tab.redo_stack.clear();
        if constexpr (std::is_same_v<Object, nw::Creature>) {
            area->creatures.push_back(owner);
        } else if constexpr (std::is_same_v<Object, nw::Item>) {
            area->items.push_back(owner);
        } else if constexpr (std::is_same_v<Object, nw::Placeable>) {
            area->placeables.push_back(owner);
        } else {
            area->stores.push_back(owner);
        }
        const std::string area_filename = std::string{filename} + ".caf.json";
        {
            std::ofstream placeholder{project / area_filename};
            placeholder << "{}\n";
        }
        auto& area_tab = workspace.open_area_tab(area_filename, filename);
        ASSERT_TRUE(area_tab.document.adopt(area->handle()));
        context.active_tab_id = area_tab.id;
        const std::array remaining{added[1]};
        result = remove_inventory_items(owner->handle(), remaining, "Remove area inventory item", context);
        ASSERT_TRUE(result.ok()) << result.message;
        workspace.push_undo(*result.undo_action);
        result.undo_action.reset();
        EXPECT_TRUE(area_tab.dirty);
        ASSERT_TRUE(workspace.undo(context).ok());
        ASSERT_TRUE(workspace.redo(context).ok());
        const std::array<std::string_view, 1> area_ids{area_tab.id};
        const auto saved = save_workspace_documents(workspace, project, area_ids);
        ASSERT_TRUE(saved.ok()) << saved.message;
        std::ifstream file{project / area_filename};
        ASSERT_TRUE(file);
        auto* loaded_area = nwk::objects().make<nw::Area>();
        ASSERT_NE(loaded_area, nullptr);
        ASSERT_TRUE(nw::deserialize(loaded_area, nlohmann::json::parse(file)));
        const auto& loaded_inventory = [&]() -> const nw::Inventory& {
            if constexpr (std::is_same_v<Object, nw::Creature>) {
                return loaded_area->creatures.back()->inventory();
            } else if constexpr (std::is_same_v<Object, nw::Item>) {
                return loaded_area->items.back()->inventory();
            } else if constexpr (std::is_same_v<Object, nw::Placeable>) {
                return loaded_area->placeables.back()->inventory();
            } else {
                return loaded_area->stores.back()->inventory().potions;
            }
        }();
        EXPECT_EQ(loaded_inventory.to_json(nw::SerializationProfile::instance), inventory.to_json(nw::SerializationProfile::instance));
        loaded_area->clear();
        nwk::objects().destroy(loaded_area->handle());
        workspace.clear();
        for (const auto handle : added) {
            EXPECT_FALSE(nwk::objects().valid(handle));
        }
    };
    auto* creature = nwk::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    verify(creature, creature->inventory(), "owner.utc.json");
    auto* item = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(item, nullptr);
    ASSERT_TRUE(write_item_stats_int(nwk::runtime(), item->handle(), "base_item", 66));
    verify(item, item->inventory(), "owner.uti.json");
    auto* placeable = nwk::objects().make<nw::Placeable>();
    ASSERT_NE(placeable, nullptr);
    verify(placeable, placeable->inventory(), "owner.utp.json");
    auto* store = nwk::objects().load_file<nw::Store>("test_data/user/development/storethief002.utm");
    ASSERT_NE(store, nullptr);
    verify(store, store->inventory().potions, "owner.utm.json");
}

TEST(ClientObjectEdits, InventoryRemovalOwnsNestedTreesOnlyWhileDetached)
{
    using namespace nw::toolset;
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    for (const bool undo_before_discard : {false, true}) {
        auto* owner = nwk::objects().make<nw::Placeable>();
        auto* bag = nwk::objects().load<nw::Item>("x2_it_mbelt001");
        auto* child = nwk::objects().load<nw::Item>("x2_it_mbelt001");
        ASSERT_NE(owner, nullptr);
        ASSERT_NE(bag, nullptr);
        ASSERT_NE(child, nullptr);
        ASSERT_TRUE(write_item_stats_int(nwk::runtime(), bag->handle(), "base_item", 66));
        ASSERT_TRUE(bag->inventory().add_item(child));
        ASSERT_TRUE(owner->inventory().add_item(bag));
        const auto bag_handle = bag->handle();
        const auto child_handle = child->handle();
        WorkspaceState workspace;
        workspace.open_tab("inventory", {}, WorkspaceTabKind::preview);
        CommandContext context;
        context.workspace = &workspace;
        context.active_tab_id = workspace.active_tab_id();
        const std::array items{bag_handle};
        auto result = remove_inventory_items(owner->handle(), items, "Remove bag", context);
        ASSERT_TRUE(result.ok()) << result.message;
        workspace.push_undo(*result.undo_action);
        result.undo_action.reset();
        EXPECT_TRUE(nwk::objects().valid(bag_handle));
        EXPECT_TRUE(nwk::objects().valid(child_handle));
        ASSERT_TRUE(workspace.undo(context).ok());
        EXPECT_EQ(nw::inventory_item_ptr(owner->inventory().items.front()), bag);
        EXPECT_EQ(nw::inventory_item_ptr(bag->inventory().items.front()), child);
        if (!undo_before_discard) { ASSERT_TRUE(workspace.redo(context).ok()); }
        workspace.clear();
        EXPECT_EQ(nwk::objects().valid(bag_handle), undo_before_discard);
        EXPECT_EQ(nwk::objects().valid(child_handle), undo_before_discard);
        nwk::objects().destroy(owner->handle());
        EXPECT_FALSE(nwk::objects().valid(bag_handle));
        EXPECT_FALSE(nwk::objects().valid(child_handle));
    }
}

TEST(ClientObjectEdits, InventoryRemovalRejectsInvalidBatchesAndStaleReplayAtomically)
{
    using namespace nw::toolset;
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* store = nwk::objects().load_file<nw::Store>("test_data/user/development/storethief002.utm");
    ASSERT_NE(store, nullptr);
    auto* first = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    auto* second = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    auto* foreign = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_NE(foreign, nullptr);
    auto& armor = store->inventory().armor;
    auto& potions = store->inventory().potions;
    if (!armor.can_add_item(first)) { ASSERT_TRUE(armor.add_page()); }
    if (!potions.can_add_item(second)) { ASSERT_TRUE(potions.add_page()); }
    ASSERT_TRUE(armor.add_item(first));
    ASSERT_TRUE(potions.add_item(second));
    const auto before_armor = armor.to_json(nw::SerializationProfile::instance);
    const auto before_potions = potions.to_json(nw::SerializationProfile::instance);
    const auto first_handle = first->handle();
    const auto second_handle = second->handle();
    CommandContext context;
    const auto epoch = object_mutation_state().epoch;
    for (const auto& items : std::vector<std::vector<nw::ObjectHandle>>{
             {first_handle, first_handle}, {first_handle, foreign->handle()}, {first_handle, nw::ObjectHandle{}},
             std::vector<nw::ObjectHandle>(1025, first_handle)}) {
        const auto result = remove_inventory_items(store->handle(), items, "Invalid removal", context);
        EXPECT_EQ(result.status, CommandStatus::rejected);
        EXPECT_FALSE(result.undo_action);
        EXPECT_EQ(armor.to_json(nw::SerializationProfile::instance), before_armor);
        EXPECT_EQ(potions.to_json(nw::SerializationProfile::instance), before_potions);
        EXPECT_TRUE(nwk::objects().valid(first_handle));
        EXPECT_TRUE(nwk::objects().valid(foreign->handle()));
        EXPECT_EQ(object_mutation_state().epoch, epoch);
    }
    EXPECT_EQ(remove_inventory_items(store->handle(), {}, "Empty", context).status, CommandStatus::noop);
    const std::array items{first_handle, second_handle};
    EXPECT_EQ(remove_inventory_items(nw::ObjectHandle{}, items, "Invalid owner", context).status, CommandStatus::rejected);
    const auto original_x = armor.items.back().pos_x;
    armor.items.back().pos_x = UINT16_MAX;
    EXPECT_EQ(remove_inventory_items(store->handle(), items, "Invalid grid", context).status, CommandStatus::rejected);
    EXPECT_TRUE(armor.has_item(first));
    EXPECT_TRUE(potions.has_item(second));
    armor.items.back().pos_x = original_x;
    auto result = remove_inventory_items(store->handle(), items, "Remove category batch", context);
    ASSERT_TRUE(result.ok()) << result.message;
    EXPECT_FALSE(armor.has_item(first));
    EXPECT_FALSE(potions.has_item(second));
    const auto after_armor = armor.to_json(nw::SerializationProfile::instance);
    auto& components = nwk::objects().components();
    const auto layout = *components.find_item_layout(first_handle);
    ASSERT_TRUE(components.set_item_layout(first_handle, layout.inventory_width + 1, layout.inventory_height));
    EXPECT_EQ(result.undo_action->undo(context).status, CommandStatus::rejected);
    EXPECT_EQ(armor.to_json(nw::SerializationProfile::instance), after_armor);
    ASSERT_TRUE(components.set_item_layout(first_handle, layout.inventory_width, layout.inventory_height));
    ASSERT_FALSE(potions.items.empty());
    potions.items.front().infinite = !potions.items.front().infinite;
    EXPECT_EQ(result.undo_action->undo(context).status, CommandStatus::rejected);
    EXPECT_EQ(armor.to_json(nw::SerializationProfile::instance), after_armor);
    potions.items.front().infinite = !potions.items.front().infinite;
    ASSERT_TRUE(result.undo_action->undo(context).ok());
    EXPECT_EQ(armor.to_json(nw::SerializationProfile::instance), before_armor);
    EXPECT_EQ(potions.to_json(nw::SerializationProfile::instance), before_potions);
    ASSERT_TRUE(result.undo_action->redo(context).ok());
    const auto owner_handle = store->handle();
    nwk::objects().destroy(owner_handle);
    EXPECT_EQ(result.undo_action->undo(context).status, CommandStatus::rejected);
    result.undo_action.reset();
    EXPECT_FALSE(nwk::objects().valid(first_handle));
    EXPECT_FALSE(nwk::objects().valid(second_handle));
}

TEST(ClientObjectEdits, InventoryRemovalPreservesSharedCellsAndEmptyPageCount)
{
    using namespace nw::toolset;
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* owner = nwk::objects().make<nw::Placeable>();
    auto* first = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    auto* second = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    auto& inventory = owner->inventory();
    ASSERT_TRUE(inventory.add_item(first));
    auto overlapping = inventory.items.front();
    overlapping.item = second->handle();
    inventory.items.push_back(overlapping);
    const auto before_grid = inventory.inventory_bitset;
    const auto before = inventory.to_json(nw::SerializationProfile::instance);
    const auto pages = inventory.pages();
    CommandContext context;
    const std::array single{first->handle()};
    auto result = remove_inventory_items(owner->handle(), single, "Remove overlapping Item", context);
    ASSERT_TRUE(result.ok()) << result.message;
    EXPECT_EQ(inventory.inventory_bitset, before_grid);
    ASSERT_EQ(inventory.items.size(), 1u);
    EXPECT_EQ(nw::inventory_item_ptr(inventory.items.front()), second);
    ASSERT_TRUE(result.undo_action->undo(context).ok());
    EXPECT_EQ(inventory.to_json(nw::SerializationProfile::instance), before);
    result.undo_action.reset();
    const std::array both{first->handle(), second->handle()};
    result = remove_inventory_items(owner->handle(), both, "Remove all Items", context);
    ASSERT_TRUE(result.ok()) << result.message;
    EXPECT_TRUE(inventory.items.empty());
    EXPECT_EQ(inventory.pages(), pages);
    for (const auto& page : inventory.inventory_bitset) {
        EXPECT_TRUE(page.none());
    }
    ASSERT_TRUE(result.undo_action->undo(context).ok());
    EXPECT_EQ(inventory.to_json(nw::SerializationProfile::instance), before);
    EXPECT_EQ(inventory.inventory_bitset, before_grid);
    result.undo_action.reset();
    nwk::objects().destroy(owner->handle());
}

TEST(ClientObjectEdits, InventoryRemovalComposesWithPlacementHistory)
{
    using namespace nw::toolset;
    ASSERT_TRUE(nwk::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* owner = nwk::objects().make<nw::Placeable>();
    auto* item = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(item, nullptr);
    const auto item_handle = item->handle();
    const auto* layout = nwk::objects().components().find_item_layout(item_handle);
    ASSERT_NE(layout, nullptr);
    const auto slot = owner->inventory().find_slot(layout->inventory_width, layout->inventory_height);
    WorkspaceState workspace;
    workspace.open_tab("inventory", {}, WorkspaceTabKind::preview);
    CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    const std::array placements{ItemPlacement{.item = item_handle, .page = slot.page, .row = slot.row, .column = slot.col}};
    auto result = place_items(owner->handle(), placements, "Place item", context);
    ASSERT_TRUE(result.ok());
    workspace.push_undo(*result.undo_action);
    result.undo_action.reset();
    const std::array removed{item_handle};
    result = remove_inventory_items(owner->handle(), removed, "Remove item", context);
    ASSERT_TRUE(result.ok());
    workspace.push_undo(*result.undo_action);
    result.undo_action.reset();
    ASSERT_TRUE(workspace.undo(context).ok());
    ASSERT_TRUE(workspace.undo(context).ok());
    EXPECT_TRUE(owner->inventory().items.empty());
    EXPECT_TRUE(nwk::objects().valid(item_handle));
    ASSERT_TRUE(workspace.redo(context).ok());
    EXPECT_TRUE(owner->inventory().has_item(item));
    ASSERT_TRUE(workspace.redo(context).ok());
    EXPECT_TRUE(owner->inventory().items.empty());
    workspace.clear();
    EXPECT_FALSE(nwk::objects().valid(item_handle));
    nwk::objects().destroy(owner->handle());
}

TEST(ClientObjectEdits, EncounterSpawnReplacementPersistsAcrossUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* encounter = nwk::objects().load_file<nw::Encounter>(
        "test_data/user/development/boundelementallo.ute");
    ASSERT_NE(encounter, nullptr);

    auto before = nw::toolset::snapshot_encounter_spawns(
        nwk::runtime(), encounter->handle());
    ASSERT_TRUE(before);
    ASSERT_FALSE(before->empty());
    auto after = *before;
    after.pop_back();

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    nw::toolset::EncounterSpawnEdit edit{
        .encounter = encounter->handle(),
        .before = *before,
        .after = after,
    };
    auto committed = nw::toolset::commit_encounter_spawn_edit(
        edit, "Remove encounter spawn", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(nw::toolset::snapshot_encounter_spawns(
                  nwk::runtime(), encounter->handle()),
        std::optional{after});

    const auto stale = nw::toolset::apply_encounter_spawn_edit(
        nwk::runtime(), edit, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(stale.status, nw::toolset::ObjectEditStatus::stale_value);

    workspace.push_undo(*committed.undo_action);
    ASSERT_TRUE(workspace.undo(context).ok());
    EXPECT_EQ(nw::toolset::snapshot_encounter_spawns(
                  nwk::runtime(), encounter->handle()),
        before);
    ASSERT_TRUE(workspace.redo(context).ok());
    EXPECT_EQ(nw::toolset::snapshot_encounter_spawns(
                  nwk::runtime(), encounter->handle()),
        std::optional{after});

    auto invalid_after = after;
    auto invalid_row = before->front();
    invalid_row.cr = std::numeric_limits<float>::infinity();
    invalid_after.push_back(invalid_row);
    const auto invalid = nw::toolset::apply_encounter_spawn_edit(
        nwk::runtime(),
        {encounter->handle(), after, invalid_after},
        nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(invalid.status, nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_EQ(nw::toolset::snapshot_encounter_spawns(
                  nwk::runtime(), encounter->handle()),
        std::optional{after});

    nlohmann::json archive;
    const auto serialize_json = static_cast<bool (*)(
        const nw::Encounter*, nlohmann::json&, nw::SerializationProfile)>(
        &nw::serialize);
    ASSERT_TRUE(serialize_json(
        encounter, archive, nw::SerializationProfile::blueprint));
    auto* reloaded = nwk::objects().make<nw::Encounter>();
    ASSERT_NE(reloaded, nullptr);
    const auto deserialize_json = static_cast<bool (*)(
        nw::Encounter*, const nlohmann::json&, nw::SerializationProfile)>(
        &nw::deserialize);
    ASSERT_TRUE(deserialize_json(
        reloaded, archive, nw::SerializationProfile::blueprint));
    EXPECT_EQ(nw::toolset::snapshot_encounter_spawns(
                  nwk::runtime(), reloaded->handle()),
        std::optional{after});
}

TEST(ClientObjectEdits, EncounterSpawnRecordsUseCreatureBlueprintPropsets)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    const std::array creatures{creature->handle()};
    const auto rows = nw::toolset::make_encounter_spawn_records(
        nwk::runtime(), creatures);
    ASSERT_TRUE(rows);
    ASSERT_EQ(rows->size(), 1);
    EXPECT_EQ(rows->front().resref, creature->resref);
    EXPECT_GE(rows->front().appearance, 0);
    EXPECT_TRUE(std::isfinite(rows->front().cr));
    EXPECT_EQ(rows->front().single_spawn, 0);

    const std::array invalid_batch{
        creature->handle(),
        nw::ObjectHandle{},
    };
    EXPECT_FALSE(nw::toolset::make_encounter_spawn_records(
        nwk::runtime(), invalid_batch));
    const auto empty = nw::toolset::make_encounter_spawn_records(
        nwk::runtime(), std::span<const nw::ObjectHandle>{});
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty->empty());
}

TEST(ClientObjectEdits, SoundResourceReplacementPersistsAcrossUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* sound = nwk::objects().load_file<nw::Sound>(
        "test_data/user/development/blue_bell.uts");
    ASSERT_NE(sound, nullptr);

    auto before = nw::toolset::snapshot_sound_resources(
        nwk::runtime(), sound->handle());
    ASSERT_TRUE(before);
    ASSERT_FALSE(before->empty());
    const std::array additions{before->front()};
    auto edit = nw::toolset::make_sound_resource_additions(
        nwk::runtime(), sound->handle(), additions);
    ASSERT_TRUE(edit);
    EXPECT_EQ(edit->before, *before);
    ASSERT_EQ(edit->after.size(), before->size() + 1);
    EXPECT_EQ(edit->after.back(), before->front());
    EXPECT_FALSE(nw::toolset::make_sound_resource_additions(
        nwk::runtime(), sound->handle(), std::span<const nw::Resref>{}));
    const std::array invalid_additions{nw::Resref{}};
    EXPECT_FALSE(nw::toolset::make_sound_resource_additions(
        nwk::runtime(), sound->handle(), invalid_additions));
    const auto after = edit->after;

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_sound_resource_edit(
        *edit, "Add sound resource", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(nw::toolset::snapshot_sound_resources(
                  nwk::runtime(), sound->handle()),
        std::optional{after});

    const auto stale = nw::toolset::apply_sound_resource_edit(
        nwk::runtime(), *edit, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(stale.status, nw::toolset::ObjectEditStatus::stale_value);

    workspace.push_undo(*committed.undo_action);
    ASSERT_TRUE(workspace.undo(context).ok());
    EXPECT_EQ(nw::toolset::snapshot_sound_resources(
                  nwk::runtime(), sound->handle()),
        before);
    ASSERT_TRUE(workspace.redo(context).ok());
    EXPECT_EQ(nw::toolset::snapshot_sound_resources(
                  nwk::runtime(), sound->handle()),
        std::optional{after});

    auto invalid_after = after;
    invalid_after.emplace_back();
    const auto invalid = nw::toolset::apply_sound_resource_edit(
        nwk::runtime(),
        {sound->handle(), after, invalid_after},
        nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(invalid.status, nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_EQ(nw::toolset::snapshot_sound_resources(
                  nwk::runtime(), sound->handle()),
        std::optional{after});

    nlohmann::json archive;
    const auto serialize_json = static_cast<bool (*)(
        const nw::Sound*, nlohmann::json&, nw::SerializationProfile)>(
        &nw::serialize);
    ASSERT_TRUE(serialize_json(
        sound, archive, nw::SerializationProfile::blueprint));
    auto* reloaded = nwk::objects().make<nw::Sound>();
    ASSERT_NE(reloaded, nullptr);
    const auto deserialize_json = static_cast<bool (*)(
        nw::Sound*, const nlohmann::json&, nw::SerializationProfile)>(
        &nw::deserialize);
    ASSERT_TRUE(deserialize_json(
        reloaded, archive, nw::SerializationProfile::blueprint));
    EXPECT_EQ(nw::toolset::snapshot_sound_resources(
                  nwk::runtime(), reloaded->handle()),
        std::optional{after});
}

TEST(ClientObjectEdits, SoundResourceReorderMovesOneEntryAndReplaysExactOrder)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* sound = nwk::objects().load_file<nw::Sound>(
        "test_data/user/development/blue_bell.uts");
    ASSERT_NE(sound, nullptr);

    const std::array additions{
        nw::Resref{"zz_order_a"},
        nw::Resref{"zz_order_b"},
    };
    auto added = nw::toolset::make_sound_resource_additions(
        nwk::runtime(), sound->handle(), additions);
    ASSERT_TRUE(added);
    ASSERT_TRUE(nw::toolset::apply_sound_resource_edit(nwk::runtime(),
        *added, nw::toolset::ObjectEditDirection::forward)
            .ok());

    const size_t source = added->after.size() - 1;
    auto reordered = nw::toolset::make_reordered_sound_resources(
        nwk::runtime(), sound->handle(), source, 0);
    ASSERT_TRUE(reordered);
    ASSERT_EQ(reordered->before, added->after);
    ASSERT_EQ(reordered->after.size(), reordered->before.size());
    EXPECT_EQ(reordered->after.front(), additions.back());
    EXPECT_TRUE(std::ranges::equal(
        std::span{reordered->after}.subspan(1),
        std::span{reordered->before}.first(source)));
    EXPECT_FALSE(nw::toolset::make_reordered_sound_resources(
        nwk::runtime(), sound->handle(), 0, 0));
    EXPECT_FALSE(nw::toolset::make_reordered_sound_resources(
        nwk::runtime(), sound->handle(), reordered->before.size(), 0));

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test",
        nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context{
        .active_tab_id = workspace.active_tab_id(),
        .workspace = &workspace,
    };
    auto committed = nw::toolset::commit_sound_resource_edit(
        *reordered, "Reorder sound resources", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    workspace.push_undo(*committed.undo_action);
    EXPECT_EQ(nw::toolset::snapshot_sound_resources(
                  nwk::runtime(), sound->handle()),
        std::optional{reordered->after});

    ASSERT_TRUE(workspace.undo(context).ok());
    EXPECT_EQ(nw::toolset::snapshot_sound_resources(
                  nwk::runtime(), sound->handle()),
        std::optional{reordered->before});
    ASSERT_TRUE(workspace.redo(context).ok());
    EXPECT_EQ(nw::toolset::snapshot_sound_resources(
                  nwk::runtime(), sound->handle()),
        std::optional{reordered->after});
}

TEST(ClientObjectEdits, SoundRadiusReplacementUsesTypedProfilePolicyAndReplays)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* sound = make_test_sound(true);
    ASSERT_NE(sound, nullptr);
    const auto before = nwn1::sound_toolset_visual_state(sound->handle());
    ASSERT_TRUE(before);
    ASSERT_TRUE(before->positional);
    const std::array sound_rows{
        sound->handle(),
        nw::ObjectHandle{},
    };
    std::array<nwn1::SoundToolsetVisualState, 2> visual_rows{};
    std::array<uint8_t, 2> visual_valid{};
    const auto visual_stats = nwn1::sound_toolset_visual_states(
        sound_rows, visual_rows, visual_valid);
    EXPECT_EQ(visual_stats.input_count, 2u);
    EXPECT_EQ(visual_stats.output_count, 1u);
    EXPECT_EQ(visual_stats.rejected_count, 1u);
    EXPECT_EQ(visual_valid, (std::array<uint8_t, 2>{1, 0}));
    EXPECT_EQ(visual_rows[0].distance_max, before->distance_max);

    std::array<nwn1::SoundToolsetVisualState, 1> short_output{};
    const auto mismatched_stats = nwn1::sound_toolset_visual_states(
        sound_rows, short_output, visual_valid);
    EXPECT_EQ(mismatched_stats.output_count, 0u);
    EXPECT_EQ(mismatched_stats.rejected_count, sound_rows.size());
    EXPECT_EQ(visual_valid, (std::array<uint8_t, 2>{0, 0}));
    const float after = before->distance_max + 1.0f;

    nw::toolset::CommandContext context;
    auto command = nw::toolset::commit_sound_radius_edit(
        {
            .sound = sound->handle(),
            .before = before->distance_max,
            .after = after,
        },
        "Resize Sound radius",
        context);
    ASSERT_TRUE(command.ok()) << command.message;
    ASSERT_TRUE(command.undo_action);
    ASSERT_TRUE(nwn1::sound_toolset_visual_state(sound->handle()));
    EXPECT_EQ(nwn1::sound_toolset_visual_state(sound->handle())->distance_min,
        before->distance_min);
    EXPECT_EQ(nwn1::sound_toolset_visual_state(sound->handle())->distance_max,
        after);

    EXPECT_TRUE(command.undo_action->undo(context).ok());
    EXPECT_EQ(nwn1::sound_toolset_visual_state(sound->handle())->distance_min,
        before->distance_min);
    EXPECT_EQ(nwn1::sound_toolset_visual_state(sound->handle())->distance_max,
        before->distance_max);
    EXPECT_TRUE(command.undo_action->redo(context).ok());
    EXPECT_EQ(nwn1::sound_toolset_visual_state(sound->handle())->distance_min,
        before->distance_min);
    EXPECT_EQ(nwn1::sound_toolset_visual_state(sound->handle())->distance_max,
        after);

    EXPECT_EQ(nw::toolset::apply_sound_radius_edit(
                  {
                      .sound = sound->handle(),
                      .before = before->distance_max,
                      .after = after + 1.0f,
                  },
                  nw::toolset::ObjectEditDirection::forward)
                  .status,
        nw::toolset::ObjectEditStatus::stale_value);
    nwk::objects().destroy(sound->handle());
}

TEST(ClientObjectEdits, OnlySoundPlacementEditsRequestVisualRefresh)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* sound = make_test_sound(true);
    ASSERT_NE(sound, nullptr);

    nw::toolset::ObjectEditBatch positional;
    positional.kind = nw::toolset::ObjectEditKind::propset_int;
    positional.patches.push_back(
        sound_state_patch(sound, "positional", 1, 0));
    auto result = nw::toolset::apply_object_edits(
        nwk::runtime(), positional, nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    ASSERT_TRUE(nwn1::sound_toolset_visual_state(sound->handle()));
    EXPECT_FALSE(nwn1::sound_toolset_visual_state(sound->handle())->positional);
    EXPECT_EQ(nw::toolset::object_mutation_state().kind,
        nw::toolset::ObjectMutationKind::visual);
    EXPECT_EQ(nw::toolset::object_mutation_state().visual_kind,
        nw::toolset::ObjectVisualMutationKind::base_appearance);

    result = nw::toolset::apply_object_edits(
        nwk::runtime(), positional, nw::toolset::ObjectEditDirection::inverse);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    ASSERT_TRUE(nwn1::sound_toolset_visual_state(sound->handle()));
    EXPECT_TRUE(nwn1::sound_toolset_visual_state(sound->handle())->positional);

    nw::toolset::ObjectEditBatch random_position;
    random_position.kind = nw::toolset::ObjectEditKind::propset_int;
    random_position.patches.push_back(
        sound_state_patch(sound, "random_position", 0, 1));
    result = nw::toolset::apply_object_edits(nwk::runtime(),
        random_position,
        nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    ASSERT_TRUE(nwn1::sound_toolset_visual_state(sound->handle()));
    EXPECT_TRUE(
        nwn1::sound_toolset_visual_state(sound->handle())->random_position);
    EXPECT_EQ(nw::toolset::object_mutation_state().visual_kind,
        nw::toolset::ObjectVisualMutationKind::base_appearance);

    for (const auto* field : {"active", "volume", "continuous", "looping", "random"}) {
        const auto patch = sound_state_patch(sound, field, 0, 1);
        const auto propset = nwk::runtime().find_propset_ref(patch.propset_type, sound->handle());
        const auto* definition = nwk::runtime().get_struct_def(patch.propset_type);
        const auto value = nwk::runtime().read_value_field_at_offset(
            propset, definition->fields[patch.key].offset, nwk::runtime().int_type());
        nw::toolset::ObjectEditBatch playback;
        playback.kind = nw::toolset::ObjectEditKind::propset_int;
        playback.patches.push_back(sound_state_patch(sound, field, value.data.ival, value.data.ival == 0 ? 1 : 0));
        for (const auto direction : {nw::toolset::ObjectEditDirection::forward, nw::toolset::ObjectEditDirection::inverse}) {
            ASSERT_TRUE(nw::toolset::apply_object_edits(nwk::runtime(), playback, direction).ok()) << field;
            EXPECT_EQ(nw::toolset::object_mutation_state().kind, nw::toolset::ObjectMutationKind::properties) << field;
            EXPECT_EQ(nw::toolset::object_mutation_state().visual_kind, nw::toolset::ObjectVisualMutationKind::none) << field;
        }
    }

    nwk::objects().destroy(sound->handle());
}

TEST(ClientObjectEdits, RejectsRadiusReplacementForNonPositionalSound)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);

    auto* sound = nwk::objects().load_file<nw::Sound>(
        "test_data/user/development/blue_bell.uts");
    ASSERT_NE(sound, nullptr);
    const auto visual = nwn1::sound_toolset_visual_state(sound->handle());
    ASSERT_TRUE(visual);
    ASSERT_FALSE(visual->positional);
    const float distance_before = visual->distance_max;

    const auto result = nw::toolset::apply_sound_radius_edit(
        {
            .sound = sound->handle(),
            .before = visual->distance_max,
            .after = visual->distance_max + 2.0f,
        },
        nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(result.status, nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_EQ(result.diagnostic,
        "Non-positional Sounds have no editable radius");
    ASSERT_TRUE(nwn1::sound_toolset_visual_state(sound->handle()));
    EXPECT_EQ(nwn1::sound_toolset_visual_state(sound->handle())
                  ->distance_max,
        distance_before);
    nwk::objects().destroy(sound->handle());
}

TEST(ClientObjectEdits, LoadsValidatedRegionGeometryAndEncounterSpawns)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* area = nwk::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->width = area->height = 2;

    const std::array local_points{
        glm::vec3{0.0f, 0.0f, 0.0f},
        glm::vec3{3.0f, 0.0f, 0.0f},
        glm::vec3{1.5f, 2.0f, 0.0f},
    };
    const std::array spawn_points{
        nw::ObjectSpawnPoint{
            .position = {5.0f, 5.0f, 0.0f},
            .orientation = 0.5f,
        },
    };
    const std::array placements{
        nw::toolset::AreaObjectBlueprintPlacement{
            .resource = {nw::Resref{"boundelementallo"}, nw::ResourceType::ute},
            .transform = {
                .position = {4.0f, 4.0f, 0.0f},
                .orientation = {1.0f, 0.0f, 0.0f},
                .scale = {1.0f, 1.0f, 1.0f},
            },
            .geometry_points = local_points,
            .spawn_points = spawn_points,
        },
        nw::toolset::AreaObjectBlueprintPlacement{
            .resource = {nw::Resref{"newtransition001"}, nw::ResourceType::utt},
            .transform = {
                .position = {10.0f, 10.0f, 0.0f},
                .orientation = {1.0f, 0.0f, 0.0f},
                .scale = {1.0f, 1.0f, 1.0f},
            },
            .geometry_points = local_points,
        },
    };
    auto loaded = nw::toolset::load_area_object_blueprints(
        area->handle(), placements);
    ASSERT_TRUE(loaded.ok()) << loaded.diagnostic;
    ASSERT_EQ(loaded.objects.size(), placements.size());
    const auto* encounter_geometry
        = nwk::objects().components().find_geometry(loaded.objects[0]);
    const auto* trigger_geometry
        = nwk::objects().components().find_geometry(loaded.objects[1]);
    ASSERT_NE(encounter_geometry, nullptr);
    ASSERT_NE(trigger_geometry, nullptr);
    EXPECT_EQ(encounter_geometry->points,
        (nw::Vector<glm::vec3>{local_points.begin(), local_points.end()}));
    EXPECT_EQ(encounter_geometry->spawn_points,
        (nw::Vector<nw::ObjectSpawnPoint>{spawn_points.begin(), spawn_points.end()}));
    EXPECT_EQ(trigger_geometry->points,
        (nw::Vector<glm::vec3>{local_points.begin(), local_points.end()}));

    const auto trigger_before = read_transform(loaded.objects[1]);
    auto trigger_after = trigger_before;
    trigger_after.position = {19.0f, 19.0f, 0.0f};
    EXPECT_EQ(nw::toolset::apply_object_transform_edit(
                  {
                      .object = loaded.objects[1],
                      .before = trigger_before,
                      .after = trigger_after,
                      .area = area->handle(),
                  },
                  nw::toolset::ObjectEditDirection::forward)
                  .status,
        nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_EQ(read_transform(loaded.objects[1]), trigger_before);

    const std::array crossing{
        glm::vec3{0.0f, 0.0f, 0.0f},
        glm::vec3{3.0f, 3.0f, 0.0f},
        glm::vec3{0.0f, 3.0f, 0.0f},
        glm::vec3{3.0f, 0.0f, 0.0f},
    };
    const std::array invalid_rows{
        nw::toolset::AreaObjectBlueprintPlacement{
            .resource = placements[1].resource,
            .transform = placements[1].transform,
            .geometry_points = crossing,
        },
    };
    auto rejected = nw::toolset::load_area_object_blueprints(
        area->handle(), invalid_rows);
    EXPECT_EQ(rejected.status,
        nw::toolset::AreaObjectBlueprintLoadStatus::invalid_input);
    EXPECT_TRUE(rejected.objects.empty());

    for (const auto object : loaded.objects) {
        nwk::objects().destroy(object);
    }
    nwk::objects().destroy(area->handle());
}

TEST(ClientObjectEdits, EncounterSpawnPointBatchesAddMoveDeleteAndReplay)
{
    auto* area = nwk::objects().make<nw::Area>();
    auto* encounter = nwk::objects().make<nw::Encounter>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(encounter, nullptr);
    area->width = area->height = 2;
    area->encounters.push_back(encounter);
    auto* spatial = nwk::objects().components().get_or_create_spatial(
        encounter->handle());
    ASSERT_NE(spatial, nullptr);
    spatial->area = area->handle().id;

    const std::vector<nw::ObjectSpawnPoint> added{
        {.position = {2.0f, 3.0f, 0.0f}, .orientation = 0.25f},
        {.position = {7.0f, 8.0f, 1.0f}, .orientation = 1.5f},
    };
    nw::toolset::CommandContext context;
    auto command = nw::toolset::commit_encounter_spawn_point_edit(
        {
            .area = area->handle(),
            .encounter = encounter->handle(),
            .before = {},
            .after = added,
        },
        "Add spawn points",
        context);
    ASSERT_TRUE(command.ok()) << command.message;
    ASSERT_TRUE(command.undo_action);
    auto* geometry = nwk::objects().components().find_geometry(
        encounter->handle());
    ASSERT_NE(geometry, nullptr);
    EXPECT_EQ(geometry->spawn_points,
        nw::Vector<nw::ObjectSpawnPoint>(added.begin(), added.end()));

    EXPECT_TRUE(command.undo_action->undo(context).ok());
    geometry = nwk::objects().components().find_geometry(
        encounter->handle());
    EXPECT_TRUE(!geometry || geometry->spawn_points.empty());
    EXPECT_TRUE(command.undo_action->redo(context).ok());

    geometry = nwk::objects().components().find_geometry(
        encounter->handle());
    ASSERT_NE(geometry, nullptr);
    std::vector<nw::ObjectSpawnPoint> moved{
        geometry->spawn_points.begin(), geometry->spawn_points.end()};
    moved[0].position = {4.0f, 5.0f, 0.0f};
    EXPECT_TRUE(nw::toolset::apply_encounter_spawn_point_edit(
        {
            .area = area->handle(),
            .encounter = encounter->handle(),
            .before = added,
            .after = moved,
        },
        nw::toolset::ObjectEditDirection::forward)
            .ok());
    EXPECT_EQ(nwk::objects().components().find_geometry(encounter->handle())->spawn_points[0].position,
        moved[0].position);

    const std::vector<nw::ObjectSpawnPoint> outside{
        {.position = {21.0f, 3.0f, 0.0f}, .orientation = 0.0f},
    };
    EXPECT_FALSE(nw::toolset::apply_encounter_spawn_point_edit(
        {
            .area = area->handle(),
            .encounter = encounter->handle(),
            .before = moved,
            .after = outside,
        },
        nw::toolset::ObjectEditDirection::forward)
            .ok());

    area->clear();
    nwk::objects().destroy(area->handle());
}

TEST(ClientObjectEdits, StoreItemPlacementUsesExplicitCategoryAcrossUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* store = nwk::objects().load_file<nw::Store>(
        "test_data/user/development/storethief002.utm");
    auto* item = nwk::objects().load_file<nw::Item>(
        "test_data/user/development/cloth028.uti");
    ASSERT_NE(store, nullptr);
    ASSERT_NE(item, nullptr);
    ASSERT_NE(nwk::objects().components().find_item_layout(item->handle()), nullptr);

    auto& inventory = store->inventory();
    const size_t armor_before = inventory.armor.size();
    const size_t potions_before = inventory.potions.size();

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    const std::array placements{nw::toolset::StoreItemPlacement{
        .item = item->handle(),
        .category = nw::toolset::StoreInventoryCategory::potions,
    }};

    auto committed = nw::toolset::place_store_items(
        store->handle(), placements, "Place Store item", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    ASSERT_TRUE(inventory.potions.has_item(item));
    EXPECT_FALSE(inventory.armor.has_item(item));
    EXPECT_EQ(inventory.armor.size(), armor_before);
    EXPECT_EQ(inventory.potions.size(), potions_before + 1);

    const auto placed = std::ranges::find_if(inventory.potions.items,
        [handle = item->handle()](const nw::InventoryItem& entry) {
            return entry.item.is<nw::ObjectHandle>()
                && entry.item.as<nw::ObjectHandle>() == handle;
        });
    ASSERT_NE(placed, inventory.potions.items.end());
    const auto placed_x = placed->pos_x;
    const auto placed_y = placed->pos_y;

    workspace.push_undo(*committed.undo_action);
    ASSERT_TRUE(workspace.undo(context).ok());
    EXPECT_FALSE(inventory.potions.has_item(item));
    EXPECT_TRUE(nwk::objects().valid(item->handle()));
    EXPECT_EQ(inventory.potions.size(), potions_before);

    ASSERT_TRUE(workspace.redo(context).ok());
    ASSERT_TRUE(inventory.potions.has_item(item));
    const auto replaced = std::ranges::find_if(inventory.potions.items,
        [handle = item->handle()](const nw::InventoryItem& entry) {
            return entry.item.is<nw::ObjectHandle>()
                && entry.item.as<nw::ObjectHandle>() == handle;
        });
    ASSERT_NE(replaced, inventory.potions.items.end());
    EXPECT_EQ(replaced->pos_x, placed_x);
    EXPECT_EQ(replaced->pos_y, placed_y);
}

TEST(ClientObjectEdits, StoreItemPlacementRejectsUnknownCategory)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* store = nwk::objects().load_file<nw::Store>(
        "test_data/user/development/storethief002.utm");
    auto* item = nwk::objects().load_file<nw::Item>(
        "test_data/user/development/cloth028.uti");
    ASSERT_NE(store, nullptr);
    ASSERT_NE(item, nullptr);
    const auto item_handle = item->handle();

    nw::toolset::CommandContext context;
    const std::array placements{nw::toolset::StoreItemPlacement{
        .item = item_handle,
        .category = static_cast<nw::toolset::StoreInventoryCategory>(255),
    }};
    const auto rejected = nw::toolset::place_store_items(
        store->handle(), placements, "Place Store item", context);
    EXPECT_EQ(rejected.status, nw::toolset::CommandStatus::rejected);
    EXPECT_FALSE(nwk::objects().valid(item_handle));
}

TEST(ClientObjectEdits, ItemPlacementRejectsOwnerWithoutSmallsContainerPolicy)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* owner = nwk::objects().load<nw::Item>("x2_it_mbelt001");
    auto* item = nwk::objects().load<nw::Item>("nw_wswss001");
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(item, nullptr);
    ASSERT_EQ(item_has_inventory(nwk::runtime(), owner->handle()), false);
    const auto item_handle = item->handle();

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    const std::array placements{nw::toolset::ItemPlacement{
        .item = item_handle,
        .target = nw::toolset::ItemPlacementTarget::inventory,
        .page = 0,
        .row = 0,
        .column = 0,
    }};

    const auto rejected = nw::toolset::place_items(
        owner->handle(), placements, "Place item", context);
    EXPECT_EQ(rejected.status, nw::toolset::CommandStatus::rejected);
    EXPECT_FALSE(nwk::objects().valid(item_handle));
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST(ClientObjectEdits, AppearanceCommitRebuildsVisualAndSharesUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    auto& runtime = nwk::runtime();
    const auto before = nw::toolset::object_appearance(runtime, creature->handle());
    ASSERT_TRUE(before);
    ASSERT_EQ(*before, 6);
    constexpr int32_t after = 3;

    auto edit = nw::toolset::make_object_appearance_edit(
        runtime, creature->handle(), after);
    ASSERT_TRUE(edit);

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_object_appearance_edit(
        std::move(*edit), "Set appearance", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(nw::toolset::object_appearance(runtime, creature->handle()), after);
    EXPECT_EQ(nw::toolset::object_mutation_state().kind, nw::toolset::ObjectMutationKind::visual);
    EXPECT_EQ(nw::toolset::object_mutation_state().visual_kind,
        nw::toolset::ObjectVisualMutationKind::base_appearance);
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_TRUE(workspace.active_tab()->dirty);

    workspace.push_undo(*committed.undo_action);
    const auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(nw::toolset::object_appearance(runtime, creature->handle()), *before);
    EXPECT_EQ(nw::toolset::object_mutation_state().kind, nw::toolset::ObjectMutationKind::visual);
    EXPECT_EQ(nw::toolset::object_mutation_state().visual_kind,
        nw::toolset::ObjectVisualMutationKind::base_appearance);

    const auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    EXPECT_EQ(nw::toolset::object_appearance(runtime, creature->handle()), after);

    const auto invalid = nw::toolset::make_object_appearance_edit(
        runtime, creature->handle(), 1000000);
    EXPECT_FALSE(invalid);
    EXPECT_EQ(nw::toolset::object_appearance(runtime, creature->handle()), after);
}

TEST(ClientObjectEdits, DoorAppearanceCommitPreservesTaggedPairAcrossUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* door = nwk::objects().load_file<nw::Door>(
        "test_data/user/development/door_ttr_002.utd");
    ASSERT_NE(door, nullptr);

    auto& runtime = nwk::runtime();
    const auto before = nw::toolset::door_appearance(
        runtime, door->handle());
    ASSERT_TRUE(before);
    const auto after = first_other_door_appearance(runtime, *before);
    ASSERT_TRUE(after);
    ASSERT_NE(*after, *before);

    auto edit = nw::toolset::make_door_appearance_edit(runtime,
        door->handle(), after->appearance, after->generic_type);
    ASSERT_TRUE(edit);

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab(
        "preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_object_appearance_edit(
        std::move(*edit), "Set Door appearance", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(nw::toolset::door_appearance(runtime, door->handle()), after);
    EXPECT_EQ(nw::toolset::object_mutation_state().kind,
        nw::toolset::ObjectMutationKind::visual);
    EXPECT_EQ(nw::toolset::object_mutation_state().visual_kind,
        nw::toolset::ObjectVisualMutationKind::base_appearance);

    workspace.push_undo(*committed.undo_action);
    const auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(nw::toolset::door_appearance(runtime, door->handle()), before);

    const auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    EXPECT_EQ(nw::toolset::door_appearance(runtime, door->handle()), after);

    const auto invalid = nw::toolset::make_door_appearance_edit(runtime,
        door->handle(), std::numeric_limits<int32_t>::max(),
        std::numeric_limits<int32_t>::max());
    EXPECT_FALSE(invalid);
    EXPECT_EQ(nw::toolset::door_appearance(runtime, door->handle()), after);
}

TEST(ClientObjectEdits, AppearanceUndoRestoresBodyPartsInitializedBySmalls)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    auto& runtime = nwk::runtime();
    std::string_view source = R"(
        import nwn1.creature_state as Cre;
        import nwn1.creature as NwnCre;

        fn make_bodyless(target: Creature, appearance: int): int {
            if (!NwnCre.set_appearance(target, appearance)) { return 0; }
            for (var part = 0; part < Cre.body_part_count; part += 1) {
                if (!Cre.set_body_part(target, part, 0)) { return 0; }
            }
            return 1;
        }

        fn body_part_sum(target: Creature): int {
            var result = 0;
            for (var part = 0; part < Cre.body_part_count; part += 1) {
                result += Cre.get_body_part(target, part);
            }
            return result;
        }
    )";
    auto* script = runtime.load_module_from_source("test.client_appearance_body_part_undo", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto object = nw::smalls::Value::make_object(creature->handle());
    object.type_id = runtime.object_subtype_for_tag(creature->handle().type);
    auto prepared = runtime.execute_script(script,
        "make_bodyless",
        {object, nw::smalls::Value::make_int(*nw::Appearance::make(23))});
    ASSERT_TRUE(prepared.ok()) << prepared.error_message;
    ASSERT_EQ(prepared.value.data.ival, 1);

    auto body_part_sum = [&]() {
        auto result = runtime.execute_script(script, "body_part_sum", {object});
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.ok() ? result.value.data.ival : -1;
    };
    ASSERT_EQ(body_part_sum(), 0);

    auto edit = nw::toolset::make_object_appearance_edit(
        runtime, creature->handle(), *nw::Appearance::make(6));
    ASSERT_TRUE(edit);

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_object_appearance_edit(
        std::move(*edit), "Set appearance", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(nw::toolset::object_appearance(runtime, creature->handle()), *nw::Appearance::make(6));
    EXPECT_EQ(body_part_sum(), 16);

    workspace.push_undo(*committed.undo_action);
    const auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(nw::toolset::object_appearance(runtime, creature->handle()), *nw::Appearance::make(23));
    EXPECT_EQ(body_part_sum(), 0);

    const auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    EXPECT_EQ(nw::toolset::object_appearance(runtime, creature->handle()), *nw::Appearance::make(6));
    EXPECT_EQ(body_part_sum(), 16);
}

TEST(ClientObjectEdits, CreatureBodyPartBatchRebuildsVisualAndSharesUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    auto& runtime = nwk::runtime();
    auto before = nw::toolset::editable_creature_body_parts(
        runtime, creature->handle());
    ASSERT_EQ(before.size(), 20);
    ASSERT_EQ(before[9], 119);
    ASSERT_EQ(before[18], 1);
    constexpr uint32_t robe_part = 19;
    ASSERT_EQ(before[robe_part], 0);

    nw::toolset::ObjectEditBatch batch;
    batch.kind = nw::toolset::ObjectEditKind::creature_body_part;
    batch.patches.push_back({creature->handle(), {}, 9, before[9], 1});
    batch.patches.push_back({creature->handle(), {}, 18, before[18], 2});
    batch.patches.push_back({creature->handle(), {}, robe_part, before[robe_part], 255});

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    const auto epoch = nw::toolset::object_mutation_state().epoch;
    auto committed = nw::toolset::commit_object_edits(
        std::move(batch), "Set body parts", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    auto current = nw::toolset::editable_creature_body_parts(
        runtime, creature->handle());
    ASSERT_EQ(current.size(), 20);
    EXPECT_EQ(current[9], 1);
    EXPECT_EQ(current[18], 2);
    EXPECT_EQ(current[robe_part], 255);
    EXPECT_EQ(nw::toolset::object_mutation_state().kind,
        nw::toolset::ObjectMutationKind::visual);
    EXPECT_EQ(nw::toolset::object_mutation_state().visual_kind,
        nw::toolset::ObjectVisualMutationKind::detail);
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);

    workspace.push_undo(*committed.undo_action);
    auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    current = nw::toolset::editable_creature_body_parts(
        runtime, creature->handle());
    ASSERT_EQ(current.size(), 20);
    EXPECT_EQ(current[9], before[9]);
    EXPECT_EQ(current[18], before[18]);
    EXPECT_EQ(current[robe_part], before[robe_part]);

    auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    current = nw::toolset::editable_creature_body_parts(
        runtime, creature->handle());
    ASSERT_EQ(current.size(), 20);
    EXPECT_EQ(current[9], 1);
    EXPECT_EQ(current[18], 2);
    EXPECT_EQ(current[robe_part], 255);

    nlohmann::json serialized;
    bool (*serialize_json)(const nw::Creature*, nlohmann::json&, nw::SerializationProfile) = nw::serialize;
    ASSERT_TRUE(serialize_json(
        creature, serialized, nw::SerializationProfile::blueprint));
    EXPECT_EQ(serialized["nwn1.propsets.CreatureAppearance"]["body_part_robe"], 255);

    nw::toolset::ObjectEditBatch invalid;
    invalid.kind = nw::toolset::ObjectEditKind::creature_body_part;
    invalid.patches.push_back({creature->handle(), {}, 9, 1, 256});
    const auto rejected = nw::toolset::apply_object_edits(
        runtime, invalid, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(rejected.status, nw::toolset::ObjectEditStatus::invalid_batch);
    current = nw::toolset::editable_creature_body_parts(
        runtime, creature->handle());
    ASSERT_EQ(current.size(), 20);
    EXPECT_EQ(current[9], 1);

    nwk::objects().destroy(creature->handle());
}

TEST(ClientObjectEdits, CreatureColorBatchRebuildsVisualAndSharesUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    auto& runtime = nwk::runtime();
    const auto rows = nw::toolset::creature_color_editor_rows(
        runtime, creature->handle());
    ASSERT_EQ(rows.size(), 4);
    EXPECT_EQ(rows[0].label, "Hair");
    EXPECT_EQ(rows[0].palette, 1);
    EXPECT_EQ(rows[1].label, "Skin");
    EXPECT_EQ(rows[1].palette, 0);

    const auto before = nw::toolset::editable_creature_colors(
        runtime, creature->handle());
    ASSERT_EQ(before.size(), 4);

    nw::toolset::ObjectEditBatch batch;
    batch.kind = nw::toolset::ObjectEditKind::creature_color;
    batch.patches.push_back({creature->handle(), {}, 0, before[0], 62});
    batch.patches.push_back({creature->handle(), {}, 1, before[1], 29});
    batch.patches.push_back({creature->handle(), {}, 2, before[2], 52});
    batch.patches.push_back({creature->handle(), {}, 3, before[3], 91});

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    const auto epoch = nw::toolset::object_mutation_state().epoch;
    auto committed = nw::toolset::commit_object_edits(
        std::move(batch), "Set colors", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    auto current = nw::toolset::editable_creature_colors(
        runtime, creature->handle());
    ASSERT_EQ(current.size(), 4);
    EXPECT_EQ(current, (std::vector<int32_t>{62, 29, 52, 91}));
    const auto* visual = nwk::objects().components().find_visual(creature->handle());
    ASSERT_NE(visual, nullptr);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_hair], 62);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_skin], 29);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_tattoo1], 52);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_tattoo2], 91);
    EXPECT_EQ(nw::toolset::object_mutation_state().kind,
        nw::toolset::ObjectMutationKind::visual);
    EXPECT_EQ(nw::toolset::object_mutation_state().visual_kind,
        nw::toolset::ObjectVisualMutationKind::detail);
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);

    workspace.push_undo(*committed.undo_action);
    const auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(nw::toolset::editable_creature_colors(runtime, creature->handle()), before);

    const auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    EXPECT_EQ(nw::toolset::editable_creature_colors(runtime, creature->handle()),
        (std::vector<int32_t>{62, 29, 52, 91}));

    nlohmann::json serialized;
    bool (*serialize_json)(const nw::Creature*, nlohmann::json&, nw::SerializationProfile) = nw::serialize;
    ASSERT_TRUE(serialize_json(
        creature, serialized, nw::SerializationProfile::blueprint));
    EXPECT_EQ(serialized["nwn1.propsets.CreatureAppearance"]["color_hair"], 62);
    EXPECT_EQ(serialized["nwn1.propsets.CreatureAppearance"]["color_skin"], 29);

    nw::toolset::ObjectEditBatch invalid;
    invalid.kind = nw::toolset::ObjectEditKind::creature_color;
    invalid.patches.push_back({creature->handle(), {}, 0, 62, 176});
    const auto rejected = nw::toolset::apply_object_edits(
        runtime, invalid, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(rejected.status, nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_EQ(nw::toolset::editable_creature_colors(runtime, creature->handle())[0], 62);

    nwk::objects().destroy(creature->handle());
}

TEST(ClientObjectEdits, CreatureAccessoryBatchRebuildsSocketRowsAndSharesUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    auto& runtime = nwk::runtime();
    const auto before = nw::toolset::editable_creature_accessories(
        runtime, creature->handle());
    ASSERT_EQ(before.size(), 2);

    nw::toolset::AppearanceCatalog wings;
    nw::toolset::AppearanceCatalog tails;
    ASSERT_TRUE(nw::toolset::build_appearance_catalog(
        nw::toolset::AppearanceCatalogKind::wing, wings));
    ASSERT_TRUE(nw::toolset::build_appearance_catalog(
        nw::toolset::AppearanceCatalogKind::tail, tails));
    const auto usable_row = [](const nw::toolset::AppearanceCatalog& catalog, int32_t current) {
        return std::find_if(catalog.rows.begin(), catalog.rows.end(), [current](const auto& row) {
            return row.id > 0 && row.id != current && !row.model.empty()
                && row.model != "****" && row.model != "null" && row.model != "none";
        });
    };
    const auto wing = usable_row(wings, before[0]);
    const auto tail = usable_row(tails, before[1]);
    ASSERT_NE(wing, wings.rows.end());
    ASSERT_NE(tail, tails.rows.end());

    nw::toolset::ObjectEditBatch batch;
    batch.kind = nw::toolset::ObjectEditKind::creature_accessory;
    batch.patches.push_back({creature->handle(), {}, 0, before[0], wing->id});
    batch.patches.push_back({creature->handle(), {}, 1, before[1], tail->id});

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    const auto epoch = nw::toolset::object_mutation_state().epoch;
    auto committed = nw::toolset::commit_object_edits(
        std::move(batch), "Set accessories", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(nw::toolset::editable_creature_accessories(runtime, creature->handle()),
        (std::vector<int32_t>{wing->id, tail->id}));
    EXPECT_EQ(nw::toolset::object_mutation_state().kind,
        nw::toolset::ObjectMutationKind::visual);
    EXPECT_EQ(nw::toolset::object_mutation_state().visual_kind,
        nw::toolset::ObjectVisualMutationKind::detail);
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);

    const auto* visual = nwk::objects().components().find_visual(creature->handle());
    ASSERT_NE(visual, nullptr);
    const auto find_attachment = [&](int32_t part, int32_t source_part) {
        return std::find_if(visual->models.begin(), visual->models.end(), [&](const auto& row) {
            return row.kind == nw::ObjectVisualModelKind::creature_attachment
                && row.part == part && row.source_part == source_part;
        });
    };
    const auto wing_attachment = find_attachment(
        nw::ObjectVisualCreatureAttachmentPart::wing, wing->id);
    ASSERT_NE(wing_attachment, visual->models.end());
    EXPECT_EQ(wing_attachment->model, nw::Resref{wing->model});
    EXPECT_EQ(wing_attachment->attach_from, nw::Resref{"wings"});
    EXPECT_EQ(wing_attachment->attach_to, nw::Resref{"wings"});
    const auto tail_attachment = find_attachment(
        nw::ObjectVisualCreatureAttachmentPart::tail, tail->id);
    ASSERT_NE(tail_attachment, visual->models.end());
    EXPECT_EQ(tail_attachment->model, nw::Resref{tail->model});
    EXPECT_EQ(tail_attachment->attach_from, nw::Resref{"tail"});
    EXPECT_EQ(tail_attachment->attach_to, nw::Resref{"tail"});

    workspace.push_undo(*committed.undo_action);
    const auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(nw::toolset::editable_creature_accessories(runtime, creature->handle()), before);

    const auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    EXPECT_EQ(nw::toolset::editable_creature_accessories(runtime, creature->handle()),
        (std::vector<int32_t>{wing->id, tail->id}));

    nlohmann::json serialized;
    bool (*serialize_json)(const nw::Creature*, nlohmann::json&, nw::SerializationProfile) = nw::serialize;
    ASSERT_TRUE(serialize_json(
        creature, serialized, nw::SerializationProfile::blueprint));
    EXPECT_EQ(serialized["nwn1.propsets.CreatureAppearance"]["wings"], wing->id);
    EXPECT_EQ(serialized["nwn1.propsets.CreatureAppearance"]["tail"], tail->id);

    nw::toolset::ObjectEditBatch invalid;
    invalid.kind = nw::toolset::ObjectEditKind::creature_accessory;
    invalid.patches.push_back({creature->handle(), {}, 0, wing->id,
        std::numeric_limits<int32_t>::max()});
    const auto rejected = nw::toolset::apply_object_edits(
        runtime, invalid, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(rejected.status, nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_EQ(nw::toolset::editable_creature_accessories(runtime, creature->handle()),
        (std::vector<int32_t>{wing->id, tail->id}));

    nwk::objects().destroy(creature->handle());
}

TEST(ClientObjectEdits, AreaTabCommitsLiveObjectMutation)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    const int32_t before = read_plot(creature);
    ASSERT_TRUE(before == 0 || before == 1);

    nw::toolset::ObjectEditBatch batch;
    batch.patches.push_back(creature_plot_patch(creature, before, 1 - before));

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("area:test", "Test Area", nw::toolset::WorkspaceTabKind::area);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    const auto epoch = nw::toolset::object_mutation_state().epoch;
    auto committed = nw::toolset::commit_object_edits(std::move(batch), "Set plot", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(read_plot(creature), 1 - before);
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_TRUE(workspace.active_tab()->dirty);

    workspace.push_undo(*committed.undo_action);
    const auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(read_plot(creature), before);
}

TEST(ClientObjectEdits, DetailsBooleanCommitPersistsAndRestoresUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto& runtime = nwk::runtime();
    runtime.add_module_path(std::filesystem::path{"stdlib/toolset"});
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);

    auto* placeable = nwk::objects().make<nw::Placeable>();
    ASSERT_NE(placeable, nullptr);
    runtime.init_object_propsets(placeable->handle());

    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, placeable->handle(), snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
        << snapshot.diagnostic;
    const auto plot = std::ranges::find_if(snapshot.rows, [&](const auto& row) {
        return row.editor == nw::toolset::ObjectDetailsEditorKind::boolean
            && snapshot.text_view(row.label) == "Plot";
    });
    ASSERT_NE(plot, snapshot.rows.end());

    std::string diagnostic;
    const auto prepared = nw::toolset::prepare_object_details_boolean_edit(
        runtime,
        placeable->handle(),
        static_cast<uint32_t>(plot - snapshot.rows.begin()),
        plot->edit_value,
        plot->edit_value == 0,
        diagnostic);
    ASSERT_TRUE(prepared) << diagnostic;

    nw::toolset::ObjectEditBatch batch;
    batch.patches.push_back({
        prepared->object,
        prepared->propset_type,
        prepared->field_index,
        prepared->before,
        prepared->after,
    });

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("area:test", "Test Area", nw::toolset::WorkspaceTabKind::area);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_object_edits(
        std::move(batch), prepared->label, context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_TRUE(workspace.active_tab()->dirty);

    nlohmann::json serialized;
    bool (*serialize_json)(const nw::Placeable*, nlohmann::json&, nw::SerializationProfile) = nw::serialize;
    ASSERT_TRUE(serialize_json(
        placeable, serialized, nw::SerializationProfile::blueprint));
    EXPECT_EQ(serialized["nwn1.propsets.PlaceableState"]["plot"], prepared->after);

    workspace.push_undo(*committed.undo_action);
    auto result = workspace.undo(context);
    ASSERT_TRUE(result.ok()) << result.message;
    serialized.clear();
    ASSERT_TRUE(serialize_json(
        placeable, serialized, nw::SerializationProfile::blueprint));
    EXPECT_EQ(serialized["nwn1.propsets.PlaceableState"]["plot"], prepared->before);

    result = workspace.redo(context);
    ASSERT_TRUE(result.ok()) << result.message;
    serialized.clear();
    ASSERT_TRUE(serialize_json(
        placeable, serialized, nw::SerializationProfile::blueprint));
    EXPECT_EQ(serialized["nwn1.propsets.PlaceableState"]["plot"], prepared->after);

    nwk::objects().destroy(placeable->handle());
}

TEST(ClientObjectEdits, AreaLightingBooleansPersistAndRestoreUndoRedo)
{
    auto module = nwk::load_module(
        "test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto& runtime = nwk::runtime();
    runtime.add_module_path(
        std::filesystem::path{"stdlib/toolset"});
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);

    auto* area = nwk::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->weather.day_night_cycle = 0;
    area->weather.is_night = 0;
    area->weather.sun_shadows = 0;
    area->weather.moon_shadows = 0;

    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(
        runtime, area->handle(), snapshot);
    ASSERT_EQ(snapshot.status,
        nw::toolset::ObjectDetailsStatus::ready)
        << snapshot.diagnostic;

    constexpr std::array expected_labels{
        std::string_view{"Day/Night Cycle"},
        std::string_view{"Starts at Night"},
        std::string_view{"Sun Shadows"},
        std::string_view{"Moon Shadows"},
    };
    std::vector<size_t> weather_rows;
    for (size_t index = 0; index < snapshot.rows.size(); ++index) {
        const auto& row = snapshot.rows[index];
        if (row.editor
            != nw::toolset::ObjectDetailsEditorKind::area_weather_boolean) {
            continue;
        }
        weather_rows.push_back(index);
        ASSERT_EQ(row.edit_min, 0);
        ASSERT_EQ(row.edit_max, 1);
        ASSERT_TRUE(row.edit_value == 0 || row.edit_value == 1);
        ASSERT_LT(row.field_index,
            static_cast<uint32_t>(
                nw::toolset::ObjectDetailsAreaWeatherField::count));
    }
    ASSERT_EQ(weather_rows.size(), expected_labels.size());
    for (size_t index = 0; index < weather_rows.size(); ++index) {
        EXPECT_EQ(snapshot.text_view(
                      snapshot.rows[weather_rows[index]].label),
            expected_labels[index]);
    }

    std::vector<nw::toolset::ObjectDetailsValueEdit> prepared;
    prepared.reserve(weather_rows.size());
    for (const size_t row_index : weather_rows) {
        const auto& row = snapshot.rows[row_index];
        std::string diagnostic;
        auto edit = nw::toolset::prepare_object_details_boolean_edit(
            runtime, area->handle(), static_cast<uint32_t>(row_index),
            row.edit_value, row.edit_value == 0, diagnostic);
        ASSERT_TRUE(edit) << diagnostic;
        ASSERT_EQ(edit->editor,
            nw::toolset::ObjectDetailsEditorKind::area_weather_boolean);
        prepared.push_back(std::move(*edit));
    }

    nw::toolset::ObjectEditBatch invalid_batch;
    invalid_batch.kind
        = nw::toolset::ObjectEditKind::area_weather_boolean;
    invalid_batch.patches.push_back({
        prepared.front().object,
        prepared.front().propset_type,
        prepared.front().field_index,
        prepared.front().before,
        2,
        prepared.front().element_index,
    });
    const auto rejected = nw::toolset::apply_object_edits(
        runtime, invalid_batch,
        nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(rejected.status,
        nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_EQ(area->weather.day_night_cycle,
        static_cast<uint8_t>(prepared.front().before));

    nw::toolset::ObjectEditBatch batch;
    batch.kind
        = nw::toolset::ObjectEditKind::area_weather_boolean;
    for (const auto& edit : prepared) {
        batch.patches.push_back({
            edit.object,
            edit.propset_type,
            edit.field_index,
            edit.before,
            edit.after,
            edit.element_index,
        });
    }

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("area:test", "Test Area",
        nw::toolset::WorkspaceTabKind::area);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_object_edits(
        std::move(batch), "Set area lighting", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(area->weather.day_night_cycle, 1);
    EXPECT_EQ(area->weather.is_night, 1);
    EXPECT_EQ(area->weather.sun_shadows, 1);
    EXPECT_EQ(area->weather.moon_shadows, 1);
    EXPECT_EQ(nw::toolset::object_mutation_state().kind,
        nw::toolset::ObjectMutationKind::area_lighting);

    nlohmann::json serialized;
    nw::serialize(area, serialized);
    EXPECT_EQ(serialized["weather"]["day_night_cycle"], 1);
    EXPECT_EQ(serialized["weather"]["is_night"], 1);
    EXPECT_EQ(serialized["weather"]["sun_shadows"], 1);
    EXPECT_EQ(serialized["weather"]["moon_shadows"], 1);

    auto* reloaded = nwk::objects().make<nw::Area>();
    ASSERT_NE(reloaded, nullptr);
    ASSERT_TRUE(nw::deserialize(reloaded, serialized));
    EXPECT_EQ(reloaded->weather.day_night_cycle, 1);
    EXPECT_EQ(reloaded->weather.is_night, 1);
    EXPECT_EQ(reloaded->weather.sun_shadows, 1);
    EXPECT_EQ(reloaded->weather.moon_shadows, 1);
    reloaded->clear();
    nwk::objects().destroy(reloaded->handle());

    workspace.push_undo(*committed.undo_action);
    auto result = workspace.undo(context);
    ASSERT_TRUE(result.ok()) << result.message;
    EXPECT_EQ(area->weather.day_night_cycle, 0);
    EXPECT_EQ(area->weather.is_night, 0);
    EXPECT_EQ(area->weather.sun_shadows, 0);
    EXPECT_EQ(area->weather.moon_shadows, 0);

    result = workspace.redo(context);
    ASSERT_TRUE(result.ok()) << result.message;
    EXPECT_EQ(area->weather.day_night_cycle, 1);
    EXPECT_EQ(area->weather.is_night, 1);
    EXPECT_EQ(area->weather.sun_shadows, 1);
    EXPECT_EQ(area->weather.moon_shadows, 1);

    area->clear();
    nwk::objects().destroy(area->handle());
}

TEST(ClientObjectEdits, LocStringEditPreservesWholeValueAcrossSaveAndUndo)
{
    nw::LocString resolved{1000};
    ASSERT_TRUE(resolved.add(nw::LanguageID::english, "Authored name"));
    EXPECT_EQ(nw::toolset::locstring_resting_value(resolved,
                  nw::LanguageID::english),
        "Authored name");
    resolved.remove(nw::LanguageID::english);
    EXPECT_EQ(nw::toolset::locstring_resting_value(resolved,
                  nw::LanguageID::english),
        "Silence");
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto& runtime = nwk::runtime();
    runtime.add_module_path(std::filesystem::path{"stdlib/toolset"});
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);

    auto* item = nwk::objects().load_file<nw::Item>(
        "test_data/user/development/cloth028.uti");
    ASSERT_NE(item, nullptr);
    item->name = nw::LocString{91379};
    ASSERT_TRUE(item->name.add(nw::LanguageID::french, "Nom francais"));
    const nw::LocString before = item->name;

    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, item->handle(), snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
        << snapshot.diagnostic;
    const auto row = std::ranges::find_if(snapshot.rows, [](const auto& entry) {
        return entry.editor == nw::toolset::ObjectDetailsEditorKind::locstring;
    });
    ASSERT_NE(row, snapshot.rows.end());
    EXPECT_TRUE(item->name.get(nw::LanguageID::english).empty());
    EXPECT_EQ(snapshot.text_view(row->value),
        nw::toolset::locstring_resting_value(item->name, nw::LanguageID::english));
    nw::toolset::ObjectDetailsSnapshot french_snapshot;
    nw::toolset::build_object_details(runtime, item->handle(), french_snapshot,
        nw::LanguageID::french);
    ASSERT_EQ(french_snapshot.status, nw::toolset::ObjectDetailsStatus::ready);
    const auto french_display_row = std::ranges::find_if(french_snapshot.rows, [](const auto& entry) {
        return entry.editor == nw::toolset::ObjectDetailsEditorKind::locstring;
    });
    ASSERT_NE(french_display_row, french_snapshot.rows.end());
    EXPECT_EQ(item->name.get(nw::LanguageID::french), "Nom francais");

    const uint32_t row_index = static_cast<uint32_t>(row - snapshot.rows.begin());
    std::string diagnostic;
    EXPECT_FALSE(nw::toolset::prepare_object_details_locstring_text_edit(
        runtime, item->handle(), row_index, "stale", "New item name", diagnostic));
    EXPECT_FALSE(nw::toolset::prepare_object_details_locstring_text_edit(
        runtime, item->handle(), UINT32_MAX, "", "New item name", diagnostic));
    auto prepared = nw::toolset::prepare_object_details_locstring_text_edit(
        runtime, item->handle(), row_index, "", "New item name", diagnostic);
    ASSERT_TRUE(prepared) << diagnostic;
    EXPECT_EQ(prepared->before, before);
    EXPECT_EQ(prepared->after.strref(), 91379u);
    EXPECT_EQ(prepared->after.get(nw::LanguageID::french), "Nom francais");

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:test", "Test", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    nw::toolset::ObjectLocStringEdit prepared_row{
        prepared->target, prepared->before, prepared->after};
    auto committed = nw::toolset::commit_object_locstring_edits(
        {item->handle(), {prepared_row}}, "Set localized text", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(item->name, prepared->after);
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_TRUE(workspace.active_tab()->dirty);

    nlohmann::json serialized;
    ASSERT_TRUE(nw::serialize(item, serialized, nw::SerializationProfile::blueprint));
    EXPECT_EQ(serialized["object"]["name"].get<nw::LocString>(), prepared->after);
    auto* reloaded = nwk::objects().make<nw::Item>();
    ASSERT_NE(reloaded, nullptr);
    ASSERT_TRUE(nw::deserialize(reloaded, serialized, nw::SerializationProfile::blueprint));
    EXPECT_EQ(reloaded->name, prepared->after);
    nwk::objects().destroy(reloaded->handle());
    auto gff_builder = nw::serialize(item, nw::SerializationProfile::blueprint);
    nw::ResourceData gff_data;
    gff_data.bytes = gff_builder.to_byte_array();
    nw::Gff gff{std::move(gff_data)};
    ASSERT_TRUE(gff.valid());
    auto* reloaded_gff = nwk::objects().make<nw::Item>();
    ASSERT_NE(reloaded_gff, nullptr);
    ASSERT_TRUE(nw::deserialize(
        reloaded_gff, gff.toplevel(), nw::SerializationProfile::blueprint));
    EXPECT_EQ(reloaded_gff->name, prepared->after);
    nwk::objects().destroy(reloaded_gff->handle());

    workspace.push_undo(*committed.undo_action);
    ASSERT_TRUE(workspace.undo(context).ok());
    EXPECT_EQ(item->name, before);
    ASSERT_TRUE(workspace.redo(context).ok());
    EXPECT_EQ(item->name, prepared->after);

    auto stale = *prepared;
    stale.after.add(nw::LanguageID::english, "Another name");
    nw::toolset::ObjectLocStringEditBatch stale_batch{
        item->handle(), {{stale.target, stale.before, stale.after}}};
    EXPECT_EQ(nw::toolset::apply_object_locstring_edits(runtime,
                  stale_batch, nw::toolset::ObjectEditDirection::forward)
                  .status,
        nw::toolset::ObjectEditStatus::stale_value);
    EXPECT_EQ(item->name, prepared->after);

    auto invalid = nw::toolset::ObjectLocStringEdit{
        prepared->target, prepared->after, prepared->after};
    invalid.after.set_strref(12345);
    nw::toolset::ObjectLocStringEditBatch invalid_batch{
        item->handle(), {invalid}};
    EXPECT_EQ(nw::toolset::apply_object_locstring_edits(runtime,
                  invalid_batch, nw::toolset::ObjectEditDirection::forward)
                  .status,
        nw::toolset::ObjectEditStatus::invalid_batch);
    invalid.after = invalid.before;
    ASSERT_TRUE(invalid.after.add(nw::LanguageID::french, "Another French name"));
    invalid_batch.rows = {invalid};
    EXPECT_EQ(nw::toolset::apply_object_locstring_edits(runtime,
                  invalid_batch, nw::toolset::ObjectEditDirection::forward)
                  .status,
        nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_EQ(item->name, prepared->after);

    auto clear = nw::toolset::prepare_object_details_locstring_text_edit(
        runtime, item->handle(), row_index, "New item name", "", diagnostic);
    ASSERT_TRUE(clear) << diagnostic;
    EXPECT_FALSE(clear->after.contains(nw::LanguageID::english));
    EXPECT_EQ(clear->after.strref(), 91379u);
    EXPECT_EQ(clear->after.get(nw::LanguageID::french), "Nom francais");

    auto french = nw::toolset::prepare_object_details_locstring_text_edit(
        runtime, item->handle(), row_index, "Nom francais", "Nouveau nom",
        diagnostic, nw::LanguageID::french);
    ASSERT_TRUE(french) << diagnostic;
    nw::toolset::ObjectLocStringEdit french_row{
        french->target, french->before, french->after,
        nw::toolset::ObjectLocStringEditKind::localized_text,
        nw::LanguageID::french};
    auto french_commit = nw::toolset::commit_object_locstring_edits(
        {item->handle(), {std::move(french_row)}},
        "Set localized text", context);
    ASSERT_TRUE(french_commit.ok()) << french_commit.message;
    EXPECT_EQ(item->name.get(nw::LanguageID::french), "Nouveau nom");
    EXPECT_EQ(item->name.get(nw::LanguageID::english), "New item name");
    EXPECT_EQ(item->name.strref(), 91379u);

    auto strref = nw::toolset::prepare_object_details_locstring_strref_edit(
        runtime, item->handle(), row_index, 91379u, UINT32_MAX, diagnostic);
    ASSERT_TRUE(strref) << diagnostic;
    nw::toolset::ObjectLocStringEdit strref_row{
        strref->target, strref->before, strref->after,
        nw::toolset::ObjectLocStringEditKind::strref};
    auto strref_commit = nw::toolset::commit_object_locstring_edits(
        {item->handle(), {std::move(strref_row)}},
        "Set localized-string strref", context);
    ASSERT_TRUE(strref_commit.ok()) << strref_commit.message;
    EXPECT_EQ(item->name.strref(), UINT32_MAX);
    EXPECT_EQ(nw::toolset::locstring_resting_value(item->name,
                  nw::LanguageID::french),
        "Nouveau nom");
    EXPECT_EQ(nw::toolset::locstring_resting_value(item->name,
                  nw::LanguageID::german),
        "New item name");
    workspace.push_undo(*strref_commit.undo_action);
    ASSERT_TRUE(workspace.undo(context).ok());
    EXPECT_EQ(item->name.strref(), 91379u);
    ASSERT_TRUE(workspace.redo(context).ok());
    EXPECT_EQ(item->name.strref(), UINT32_MAX);
    nwk::objects().destroy(item->handle());
}

TEST(ClientObjectEdits, LocStringAdapterCapturesGenerationAndRejectsStaleReplay)
{
    auto* item = nwk::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    item->name.add(nw::LanguageID::english, "Before");
    auto after = item->name;
    after.add(nw::LanguageID::english, "After");
    nw::toolset::ObjectLocStringEditBatch batch{item->handle(),
        {{{item->handle(), nw::toolset::ObjectTextStorage::object_name}, item->name, after}}};
    auto& runtime = nwk::runtime();
    const auto applied = nw::toolset::apply_object_locstring_edits(runtime, batch, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(applied.status, nw::toolset::ObjectEditStatus::success) << applied.diagnostic;
    EXPECT_EQ(batch.service_generation, nwk::services().generation());
    ++batch.service_generation;
    const auto replayed = nw::toolset::apply_object_locstring_edits(runtime, batch, nw::toolset::ObjectEditDirection::inverse);
    EXPECT_EQ(replayed.status, nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_EQ(item->name, after);
    nwk::objects().destroy(item->handle());
}

TEST(ClientObjectEdits, ExistingLocStringRowsExposeExplicitStorageTargets)
{
    auto* module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(module, nullptr);
    auto& runtime = nwk::runtime();
    runtime.add_module_path(std::filesystem::path{"stdlib/toolset"});
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);

    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    auto* item = nwk::objects().make<nw::Item>();
    auto* door = nwk::objects().make<nw::Door>();
    auto* placeable = nwk::objects().make<nw::Placeable>();
    auto* waypoint = nwk::objects().make<nw::Waypoint>();
    auto* encounter = nwk::objects().make<nw::Encounter>();
    auto* sound = nwk::objects().make<nw::Sound>();
    auto* store = nwk::objects().make<nw::Store>();
    auto* trigger = nwk::objects().make<nw::Trigger>();
    auto* area = nwk::objects().make<nw::Area>();
    ASSERT_NE(creature, nullptr);
    ASSERT_NE(item, nullptr);
    ASSERT_NE(door, nullptr);
    ASSERT_NE(placeable, nullptr);
    ASSERT_NE(waypoint, nullptr);
    ASSERT_NE(encounter, nullptr);
    ASSERT_NE(sound, nullptr);
    ASSERT_NE(store, nullptr);
    ASSERT_NE(trigger, nullptr);
    ASSERT_NE(area, nullptr);

    const std::array created{
        creature->handle(), item->handle(), door->handle(),
        placeable->handle(), waypoint->handle(), encounter->handle(),
        sound->handle(), store->handle(), trigger->handle(), area->handle()};
    for (const auto object : created) {
        runtime.init_object_propsets(object);
    }

    // Raw propset allocation is zeroed; authoring defaults belong to the profile.
    {
        const std::array item_initializations{nw::smalls::ProfileBlueprintInitialization{
            .object = item->handle(), .base_item = 0}};
        nw::String item_initialization_error;
        ASSERT_TRUE(nw::kernel::runtime().profile_initialize_blueprints(
            item_initializations, item_initialization_error))
            << item_initialization_error;
    }

    struct ExpectedStorageCounts {
        nw::ObjectHandle object;
        std::array<size_t, 6> counts;
    };
    const std::array expected{
        ExpectedStorageCounts{creature->handle(), {0, 0, 0, 0, 0, 3}},
        ExpectedStorageCounts{item->handle(), {0, 1, 0, 0, 0, 2}},
        ExpectedStorageCounts{door->handle(), {0, 1, 0, 0, 0, 1}},
        ExpectedStorageCounts{placeable->handle(), {0, 1, 0, 0, 0, 1}},
        ExpectedStorageCounts{waypoint->handle(), {0, 1, 0, 0, 0, 2}},
        ExpectedStorageCounts{encounter->handle(), {0, 1, 0, 0, 0, 0}},
        ExpectedStorageCounts{sound->handle(), {0, 1, 0, 0, 0, 0}},
        ExpectedStorageCounts{store->handle(), {0, 1, 0, 0, 0, 0}},
        ExpectedStorageCounts{trigger->handle(), {0, 1, 0, 0, 0, 0}},
        ExpectedStorageCounts{area->handle(), {0, 0, 1, 0, 0, 0}},
        ExpectedStorageCounts{module->handle(), {0, 0, 0, 1, 1, 0}},
    };

    size_t total = 0;
    for (const auto& object : expected) {
        SCOPED_TRACE(static_cast<int>(object.object.type));
        nw::toolset::ObjectDetailsSnapshot snapshot;
        nw::toolset::build_object_details(runtime, object.object, snapshot);
        ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
            << snapshot.diagnostic;

        std::array<size_t, 6> actual{};
        for (const auto& row : snapshot.rows) {
            if (row.editor != nw::toolset::ObjectDetailsEditorKind::locstring) {
                continue;
            }
            const auto index = static_cast<size_t>(row.locstring_storage);
            ASSERT_LT(index, actual.size());
            ++actual[index];
            std::string diagnostic;
            EXPECT_TRUE(nw::toolset::read_object_locstring(runtime,
                {object.object, row.locstring_storage,
                    row.propset_type, row.field_index},
                &diagnostic))
                << diagnostic;
        }
        EXPECT_EQ(actual, object.counts);
        total += std::accumulate(actual.begin(), actual.end(), size_t{0});
    }
    EXPECT_EQ(total, 20u);

    for (const auto object : created) {
        nwk::objects().destroy(object);
    }
}

TEST(ClientObjectEdits, DirectAreaAndModuleNamesRefreshDetailsAcrossUndoRedo)
{
    auto* module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(module, nullptr);
    auto& runtime = nwk::runtime();
    runtime.add_module_path(std::filesystem::path{"stdlib/toolset"});
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);

    auto* area = nwk::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    runtime.init_object_propsets(area->handle());
    area->name = nw::LocString{};
    module->name = nw::LocString{};
    ASSERT_TRUE(area->name.add(nw::LanguageID::english, "Old area"));
    ASSERT_TRUE(module->name.add(nw::LanguageID::english, "Old module"));

    const auto verify = [&](nw::ObjectHandle object,
                            nw::toolset::ObjectTextStorage storage,
                            nw::toolset::WorkspaceTabKind tab_kind,
                            std::string_view before,
                            std::string_view after) {
        nw::toolset::ObjectDetailsSnapshot snapshot;
        nw::toolset::build_object_details(runtime, object, snapshot);
        ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
            << snapshot.diagnostic;
        const auto row = std::ranges::find_if(snapshot.rows,
            [storage](const auto& value) {
                return value.editor
                    == nw::toolset::ObjectDetailsEditorKind::locstring
                    && value.locstring_storage == storage;
            });
        ASSERT_NE(row, snapshot.rows.end());
        EXPECT_EQ(snapshot.text_view(row->value), before);
        const auto row_index = static_cast<size_t>(
            row - snapshot.rows.begin());

        std::string diagnostic;
        const auto prepared
            = nw::toolset::prepare_object_details_locstring_text_edit(
                runtime, object,
                static_cast<uint32_t>(row_index),
                before, after, diagnostic);
        ASSERT_TRUE(prepared) << diagnostic;

        nw::toolset::WorkspaceState workspace;
        workspace.open_tab("target", "Target", tab_kind, false, false);
        nw::toolset::CommandContext context;
        context.workspace = &workspace;
        context.active_tab_id = workspace.active_tab_id();
        auto committed = nw::toolset::commit_object_locstring_edits(
            {object, {{prepared->target, prepared->before, prepared->after}}},
            "Set localized text", context);
        ASSERT_TRUE(committed.ok()) << committed.message;
        ASSERT_TRUE(committed.undo_action);

        nw::toolset::build_object_details(runtime, object, snapshot);
        ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
            << snapshot.diagnostic;
        EXPECT_EQ(snapshot.text_view(snapshot.rows[row_index].value),
            after);

        workspace.push_undo(*committed.undo_action);
        ASSERT_TRUE(workspace.undo(context).ok());
        nw::toolset::build_object_details(runtime, object, snapshot);
        EXPECT_EQ(snapshot.text_view(snapshot.rows[row_index].value),
            before);
        ASSERT_TRUE(workspace.redo(context).ok());
        nw::toolset::build_object_details(runtime, object, snapshot);
        EXPECT_EQ(snapshot.text_view(snapshot.rows[row_index].value),
            after);
    };

    verify(area->handle(), nw::toolset::ObjectTextStorage::area_name,
        nw::toolset::WorkspaceTabKind::area, "Old area", "New area");
    verify(module->handle(), nw::toolset::ObjectTextStorage::module_name,
        nw::toolset::WorkspaceTabKind::home, "Old module", "New module");

    EXPECT_EQ(nw::toolset::live_object_display_name(area->handle()),
        "New area");
    EXPECT_EQ(nw::toolset::live_object_display_name(module->handle()),
        "New module");
    nwk::objects().destroy(area->handle());
}

TEST(ClientObjectEdits, PropsetLocStringEditReplacesTextRefAndRestoresUndoRedo)
{
    auto* module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(module, nullptr);
    auto& runtime = nwk::runtime();
    runtime.add_module_path(std::filesystem::path{"stdlib/toolset"});
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);

    auto* item = nwk::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    // Raw propset allocation is zeroed; authoring defaults belong to the profile.
    {
        const std::array item_initializations{nw::smalls::ProfileBlueprintInitialization{
            .object = item->handle(), .base_item = 0}};
        nw::String item_initialization_error;
        ASSERT_TRUE(nw::kernel::runtime().profile_initialize_blueprints(
            item_initializations, item_initialization_error))
            << item_initialization_error;
    }
    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, item->handle(), snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
        << snapshot.diagnostic;
    const auto row = std::ranges::find_if(snapshot.rows, [](const auto& value) {
        return value.editor == nw::toolset::ObjectDetailsEditorKind::locstring
            && value.locstring_storage
            == nw::toolset::ObjectTextStorage::propset_text_ref;
    });
    ASSERT_NE(row, snapshot.rows.end());
    const nw::toolset::ObjectLocStringTarget target{
        item->handle(), row->locstring_storage,
        row->propset_type, row->field_index};
    const auto before = nw::toolset::read_object_locstring(runtime, target);
    ASSERT_TRUE(before);

    std::string diagnostic;
    const auto prepared = nw::toolset::prepare_object_details_locstring_text_edit(
        runtime, item->handle(),
        static_cast<uint32_t>(row - snapshot.rows.begin()),
        before->get(nw::LanguageID::english),
        "First line\nSecond line", diagnostic);
    ASSERT_TRUE(prepared) << diagnostic;
    ASSERT_EQ(prepared->target, target);

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("preview:item", "Item", nw::toolset::WorkspaceTabKind::preview);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    auto committed = nw::toolset::commit_object_locstring_edits(
        {item->handle(), {{prepared->target, prepared->before, prepared->after}}},
        "Set localized text", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    auto current = nw::toolset::read_object_locstring(runtime, target);
    ASSERT_TRUE(current);
    EXPECT_EQ(*current, prepared->after);

    workspace.push_undo(*committed.undo_action);
    ASSERT_TRUE(workspace.undo(context).ok());
    current = nw::toolset::read_object_locstring(runtime, target);
    ASSERT_TRUE(current);
    EXPECT_EQ(*current, *before);
    ASSERT_TRUE(workspace.redo(context).ok());
    current = nw::toolset::read_object_locstring(runtime, target);
    ASSERT_TRUE(current);
    EXPECT_EQ(*current, prepared->after);

    nwk::objects().destroy(item->handle());
}

TEST(ClientObjectEdits, DetailsIntegerCommitPersistsAndRestoresUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto& runtime = nwk::runtime();
    runtime.add_module_path(std::filesystem::path{"stdlib/toolset"});
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);

    auto* door = nwk::objects().make<nw::Door>();
    ASSERT_NE(door, nullptr);
    runtime.init_object_propsets(door->handle());

    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, door->handle(), snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
        << snapshot.diagnostic;
    const auto lock_dc = std::ranges::find_if(snapshot.rows, [&](const auto& row) {
        return row.editor == nw::toolset::ObjectDetailsEditorKind::integer
            && snapshot.text_view(row.label) == "Lock DC";
    });
    ASSERT_NE(lock_dc, snapshot.rows.end());
    const int32_t desired = lock_dc->edit_value == lock_dc->edit_max
        ? lock_dc->edit_min
        : lock_dc->edit_value + 1;

    std::string diagnostic;
    const auto prepared = nw::toolset::prepare_object_details_integer_edit(
        runtime,
        door->handle(),
        static_cast<uint32_t>(lock_dc - snapshot.rows.begin()),
        lock_dc->edit_value,
        desired,
        diagnostic);
    ASSERT_TRUE(prepared) << diagnostic;

    nw::toolset::ObjectEditBatch batch;
    batch.patches.push_back({
        prepared->object,
        prepared->propset_type,
        prepared->field_index,
        prepared->before,
        prepared->after,
    });

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("area:test", "Test Area", nw::toolset::WorkspaceTabKind::area);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_object_edits(
        std::move(batch), prepared->label, context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);

    nlohmann::json serialized;
    bool (*serialize_json)(const nw::Door*, nlohmann::json&, nw::SerializationProfile) = nw::serialize;
    ASSERT_TRUE(serialize_json(door, serialized, nw::SerializationProfile::blueprint));
    EXPECT_EQ(serialized["nwn1.propsets.DoorState"]["lock_dc"], prepared->after);

    workspace.push_undo(*committed.undo_action);
    auto result = workspace.undo(context);
    ASSERT_TRUE(result.ok()) << result.message;
    serialized.clear();
    ASSERT_TRUE(serialize_json(door, serialized, nw::SerializationProfile::blueprint));
    EXPECT_EQ(serialized["nwn1.propsets.DoorState"]["lock_dc"], prepared->before);

    result = workspace.redo(context);
    ASSERT_TRUE(result.ok()) << result.message;
    serialized.clear();
    ASSERT_TRUE(serialize_json(door, serialized, nw::SerializationProfile::blueprint));
    EXPECT_EQ(serialized["nwn1.propsets.DoorState"]["lock_dc"], prepared->after);

    nwk::objects().destroy(door->handle());
}

TEST(ClientObjectEdits, DoorStateUsesNamedEditorAndUndoRestoresIdenticalSerialization)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto& runtime = nwk::runtime();
    runtime.add_module_path(std::filesystem::path{"stdlib/toolset"});
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);

    auto* door = nwk::objects().make<nw::Door>();
    ASSERT_NE(door, nullptr);
    runtime.init_object_propsets(door->handle());

    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, door->handle(), snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
        << snapshot.diagnostic;
    const auto state_row = std::ranges::find_if(snapshot.rows, [&](const auto& row) {
        return row.editor == nw::toolset::ObjectDetailsEditorKind::door_state
            && snapshot.text_view(row.label) == "State";
    });
    ASSERT_NE(state_row, snapshot.rows.end());
    ASSERT_GE(state_row->edit_value, 0);
    ASSERT_LE(state_row->edit_value, 2);
    EXPECT_EQ(state_row->edit_min, 0);
    EXPECT_EQ(state_row->edit_max, 2);
    constexpr std::array labels{
        std::string_view{"Closed"},
        std::string_view{"Open 1"},
        std::string_view{"Open 2"},
    };
    EXPECT_EQ(snapshot.text_view(state_row->value),
        labels[static_cast<size_t>(state_row->edit_value)]);

    nlohmann::json before_json;
    bool (*serialize_json)(const nw::Door*, nlohmann::json&,
        nw::SerializationProfile)
        = nw::serialize;
    ASSERT_TRUE(serialize_json(
        door, before_json, nw::SerializationProfile::blueprint));
    const std::string before_bytes = before_json.dump();

    const int32_t desired = (state_row->edit_value + 1) % 3;
    std::string diagnostic;
    const auto prepared = nw::toolset::prepare_object_details_integer_edit(
        runtime,
        door->handle(),
        static_cast<uint32_t>(state_row - snapshot.rows.begin()),
        state_row->edit_value,
        desired,
        diagnostic);
    ASSERT_TRUE(prepared) << diagnostic;

    nw::toolset::ObjectEditBatch batch;
    batch.patches.push_back({
        prepared->object,
        prepared->propset_type,
        prepared->field_index,
        prepared->before,
        prepared->after,
    });
    nw::toolset::WorkspaceState workspace;
    workspace.open_tab(
        "area:test", "Test Area", nw::toolset::WorkspaceTabKind::area);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_object_edits(
        std::move(batch), prepared->label, context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_TRUE(workspace.active_tab()->dirty);

    nlohmann::json changed_json;
    ASSERT_TRUE(serialize_json(
        door, changed_json, nw::SerializationProfile::blueprint));
    EXPECT_EQ(changed_json["nwn1.propsets.DoorState"]["open_state"],
        desired);

    workspace.push_undo(*committed.undo_action);
    ASSERT_TRUE(workspace.undo(context).ok());
    nlohmann::json restored_json;
    ASSERT_TRUE(serialize_json(
        door, restored_json, nw::SerializationProfile::blueprint));
    EXPECT_EQ(restored_json.dump(), before_bytes);

    ASSERT_TRUE(workspace.redo(context).ok());
    restored_json.clear();
    ASSERT_TRUE(serialize_json(
        door, restored_json, nw::SerializationProfile::blueprint));
    EXPECT_EQ(restored_json["nwn1.propsets.DoorState"]["open_state"],
        desired);

    nwk::objects().destroy(door->handle());
}

TEST(ClientObjectEdits, DetailsSavingThrowsPersistForEveryApplicableObject)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto& runtime = nwk::runtime();
    runtime.add_module_path(std::filesystem::path{"stdlib/toolset"});
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);

    const auto verify_object = [&](auto* object,
                                   std::string_view propset_name,
                                   int32_t expected_minimum,
                                   int32_t expected_maximum) {
        SCOPED_TRACE(propset_name);
        ASSERT_NE(object, nullptr);
        runtime.init_object_propsets(object->handle());

        const auto propset_type = runtime.type_id(propset_name, false);
        const auto* definition = runtime.get_struct_def(propset_type);
        ASSERT_NE(definition, nullptr);

        nw::toolset::ObjectDetailsSnapshot snapshot;
        nw::toolset::build_object_details(runtime, object->handle(), snapshot);
        ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
            << snapshot.diagnostic;

        constexpr std::array fields{
            std::string_view{"save_fort"},
            std::string_view{"save_reflex"},
            std::string_view{"save_will"},
        };
        std::vector<nw::toolset::ObjectDetailsValueEdit> prepared;
        prepared.reserve(fields.size());
        nw::toolset::ObjectEditBatch batch;
        for (const auto field : fields) {
            const uint32_t field_index = definition->field_index(field);
            ASSERT_NE(field_index, UINT32_MAX);
            const auto row = std::ranges::find_if(snapshot.rows, [&](const auto& candidate) {
                return candidate.editor == nw::toolset::ObjectDetailsEditorKind::integer
                    && candidate.propset_type == propset_type
                    && candidate.field_index == field_index
                    && candidate.element_index == -1;
            });
            ASSERT_NE(row, snapshot.rows.end());
            EXPECT_EQ(row->edit_min, expected_minimum);
            EXPECT_EQ(row->edit_max, expected_maximum);
            const int32_t desired = row->edit_value == row->edit_max
                ? row->edit_min
                : row->edit_value + 1;

            std::string diagnostic;
            auto edit = nw::toolset::prepare_object_details_integer_edit(
                runtime,
                object->handle(),
                static_cast<uint32_t>(row - snapshot.rows.begin()),
                row->edit_value,
                desired,
                diagnostic);
            ASSERT_TRUE(edit) << diagnostic;
            batch.patches.push_back({
                edit->object,
                edit->propset_type,
                edit->field_index,
                edit->before,
                edit->after,
            });
            prepared.push_back(std::move(*edit));
        }
        std::ranges::sort(batch.patches, {}, &nw::toolset::ObjectEditPatch::key);

        nw::toolset::WorkspaceState workspace;
        workspace.open_tab("area:test", "Test Area", nw::toolset::WorkspaceTabKind::area);
        nw::toolset::CommandContext context;
        context.workspace = &workspace;
        context.active_tab_id = workspace.active_tab_id();

        auto committed = nw::toolset::commit_object_edits(
            std::move(batch), "Set saving throws", context);
        ASSERT_TRUE(committed.ok()) << committed.message;
        ASSERT_TRUE(committed.undo_action);

        const std::string propset_key{propset_name};
        const auto verify_serialized_values = [&](bool after) {
            nlohmann::json serialized;
            using Object = std::remove_pointer_t<decltype(object)>;
            bool (*serialize_json)(const Object*, nlohmann::json&, nw::SerializationProfile) = nw::serialize;
            ASSERT_TRUE(serialize_json(
                object, serialized, nw::SerializationProfile::blueprint));
            const auto& propset = serialized[propset_key];
            for (size_t i = 0; i < fields.size(); ++i) {
                EXPECT_EQ(propset[fields[i]],
                    after ? prepared[i].after : prepared[i].before);
            }
        };
        verify_serialized_values(true);

        workspace.push_undo(*committed.undo_action);
        auto result = workspace.undo(context);
        ASSERT_TRUE(result.ok()) << result.message;
        verify_serialized_values(false);

        result = workspace.redo(context);
        ASSERT_TRUE(result.ok()) << result.message;
        verify_serialized_values(true);

        nwk::objects().destroy(object->handle());
    };

    verify_object(
        nwk::objects().load_file<nw::Creature>(
            "test_data/user/development/pl_agent_001.utc"),
        "nwn1.propsets.CreatureStats",
        std::numeric_limits<int16_t>::min(),
        std::numeric_limits<int16_t>::max());
    verify_object(
        nwk::objects().make<nw::Door>(),
        "nwn1.propsets.DoorState", 0, 250);
    verify_object(
        nwk::objects().make<nw::Placeable>(),
        "nwn1.propsets.PlaceableState", 0, 250);
}

TEST(ClientObjectEdits, DetailsCreatureAbilityAndSkillCommitPersistAndRestoreUndoRedo)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto& runtime = nwk::runtime();
    runtime.add_module_path(std::filesystem::path{"stdlib/toolset"});
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);

    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    const auto stats_type = runtime.type_id("nwn1.propsets.CreatureStats", false);
    const auto* stats_definition = runtime.get_struct_def(stats_type);
    ASSERT_NE(stats_definition, nullptr);
    const uint32_t abilities_field = stats_definition->field_index("abilities");
    const uint32_t skills_field = stats_definition->field_index("skills");
    ASSERT_NE(abilities_field, UINT32_MAX);
    ASSERT_NE(skills_field, UINT32_MAX);
    ASSERT_LT(abilities_field, skills_field);

    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, creature->handle(), snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
        << snapshot.diagnostic;
    const auto ability = std::ranges::find_if(snapshot.rows, [&](const auto& row) {
        return row.propset_type == stats_type
            && row.field_index == abilities_field
            && row.element_index == 0;
    });
    const auto skill = std::ranges::find_if(snapshot.rows, [&](const auto& row) {
        return row.propset_type == stats_type
            && row.field_index == skills_field
            && row.element_index == 3;
    });
    ASSERT_NE(ability, snapshot.rows.end());
    ASSERT_NE(skill, snapshot.rows.end());
    ASSERT_EQ(ability->editor, nw::toolset::ObjectDetailsEditorKind::integer);
    ASSERT_EQ(skill->editor, nw::toolset::ObjectDetailsEditorKind::integer);

    const auto sheet_value = [&](std::string_view label) {
        nw::toolset::ObjectDetailsSnapshot sheet;
        nw::toolset::build_creature_sheet(runtime, creature->handle(), sheet);
        EXPECT_EQ(sheet.status, nw::toolset::ObjectDetailsStatus::ready)
            << sheet.diagnostic;
        const auto row = std::ranges::find_if(sheet.rows, [&](const auto& candidate) {
            return candidate.kind == nw::toolset::ObjectDetailsRowKind::value
                && sheet.text_view(candidate.label) == label;
        });
        EXPECT_NE(row, sheet.rows.end());
        return row == sheet.rows.end()
            ? 0
            : std::stoi(std::string{sheet.text_view(row->value)});
    };
    const int32_t sheet_strength_before = sheet_value("Strength");
    const int32_t sheet_skill_before = sheet_value("Discipline");
    const int32_t sheet_attack_before = sheet_value("Primary Attack Bonus");

    std::string diagnostic;
    const auto prepared_ability = nw::toolset::prepare_object_details_integer_edit(
        runtime,
        creature->handle(),
        static_cast<uint32_t>(ability - snapshot.rows.begin()),
        ability->edit_value,
        ability->edit_value + 2,
        diagnostic);
    ASSERT_TRUE(prepared_ability) << diagnostic;
    const auto prepared_skill = nw::toolset::prepare_object_details_integer_edit(
        runtime,
        creature->handle(),
        static_cast<uint32_t>(skill - snapshot.rows.begin()),
        skill->edit_value,
        skill->edit_value + 1,
        diagnostic);
    ASSERT_TRUE(prepared_skill) << diagnostic;

    nw::toolset::ObjectEditBatch batch;
    batch.kind = nw::toolset::ObjectEditKind::propset_int_element;
    batch.patches.push_back({
        prepared_ability->object,
        prepared_ability->propset_type,
        prepared_ability->field_index,
        prepared_ability->before,
        prepared_ability->after,
        prepared_ability->element_index,
    });
    batch.patches.push_back({
        prepared_skill->object,
        prepared_skill->propset_type,
        prepared_skill->field_index,
        prepared_skill->before,
        prepared_skill->after,
        prepared_skill->element_index,
    });

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("area:test", "Test Area", nw::toolset::WorkspaceTabKind::area);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    auto committed = nw::toolset::commit_object_edits(
        std::move(batch), "Set creature ability and skill", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(sheet_value("Strength"), sheet_strength_before + 2);
    EXPECT_EQ(sheet_value("Discipline"), sheet_skill_before + 2);
    EXPECT_EQ(sheet_value("Primary Attack Bonus"), sheet_attack_before + 1);

    const auto verify_serialized_values = [&](int32_t ability_value, int32_t skill_value) {
        nlohmann::json serialized;
        bool (*serialize_json)(const nw::Creature*, nlohmann::json&, nw::SerializationProfile) = nw::serialize;
        ASSERT_TRUE(serialize_json(
            creature, serialized, nw::SerializationProfile::blueprint));
        const auto& stats = serialized["nwn1.propsets.CreatureStats"];
        EXPECT_EQ(stats["abilities"][prepared_ability->element_index], ability_value);
        EXPECT_EQ(stats["skills"][prepared_skill->element_index], skill_value);
    };
    verify_serialized_values(prepared_ability->after, prepared_skill->after);

    workspace.push_undo(*committed.undo_action);
    auto result = workspace.undo(context);
    ASSERT_TRUE(result.ok()) << result.message;
    verify_serialized_values(prepared_ability->before, prepared_skill->before);
    EXPECT_EQ(sheet_value("Strength"), sheet_strength_before);
    EXPECT_EQ(sheet_value("Discipline"), sheet_skill_before);

    result = workspace.redo(context);
    ASSERT_TRUE(result.ok()) << result.message;
    verify_serialized_values(prepared_ability->after, prepared_skill->after);
    EXPECT_EQ(sheet_value("Strength"), sheet_strength_before + 2);
    EXPECT_EQ(sheet_value("Discipline"), sheet_skill_before + 2);
    EXPECT_EQ(sheet_value("Primary Attack Bonus"), sheet_attack_before + 1);

    nw::toolset::ObjectEditBatch invalid;
    invalid.kind = nw::toolset::ObjectEditKind::propset_int_element;
    invalid.patches.push_back({
        creature->handle(),
        stats_type,
        abilities_field,
        prepared_ability->after,
        prepared_ability->before,
        6,
    });
    const auto rejected = nw::toolset::apply_object_edits(
        runtime, invalid, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(rejected.status, nw::toolset::ObjectEditStatus::invalid_batch);

    nwk::objects().destroy(creature->handle());
}

TEST(ClientObjectEdits, TransformCommitRejectsStaleValuesAndReplaysExactResult)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    ASSERT_NE(nwk::objects().components().get_or_create_spatial(creature->handle()), nullptr);

    auto before = read_transform(creature->handle());
    auto after = before;
    after.position += glm::vec3{2.0f, 3.0f, 0.0f};
    after.orientation = {0.0f, 1.0f, 0.0f};
    after.scale *= 1.25f;
    const nw::toolset::ObjectTransformEdit edit{creature->handle(), before, after};

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("area:test", "Test Area", nw::toolset::WorkspaceTabKind::area);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();

    const auto epoch = nw::toolset::object_mutation_state().epoch;
    auto committed = nw::toolset::commit_object_transform_edit(edit, "Transform object", context);
    ASSERT_TRUE(committed.ok()) << committed.message;
    ASSERT_TRUE(committed.undo_action);
    EXPECT_EQ(read_transform(creature->handle()).position, after.position);
    EXPECT_EQ(read_transform(creature->handle()).orientation, after.orientation);
    EXPECT_EQ(read_transform(creature->handle()).scale, after.scale);
    EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_TRUE(workspace.active_tab()->dirty);

    auto stale = nw::toolset::apply_object_transform_edit(edit, nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(stale.status, nw::toolset::ObjectEditStatus::stale_value);

    workspace.push_undo(*committed.undo_action);
    auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(read_transform(creature->handle()).position, before.position);
    EXPECT_EQ(read_transform(creature->handle()).orientation, before.orientation);
    EXPECT_EQ(read_transform(creature->handle()).scale, before.scale);
    EXPECT_EQ(nw::toolset::object_mutation_state().object, creature->handle());

    auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    EXPECT_EQ(read_transform(creature->handle()).position, after.position);
    EXPECT_EQ(read_transform(creature->handle()).orientation, after.orientation);
    EXPECT_EQ(read_transform(creature->handle()).scale, after.scale);
    EXPECT_EQ(nw::toolset::object_mutation_state().object, creature->handle());
}

TEST(ClientObjectEdits, TransformAppliesToPlaceableSpatialState)
{
    auto* placeable = nwk::objects().make<nw::Placeable>();
    ASSERT_NE(placeable, nullptr);
    ASSERT_NE(nwk::objects().components().get_or_create_spatial(placeable->handle()), nullptr);

    const auto before = read_transform(placeable->handle());
    auto after = before;
    after.position = {7.0f, 8.0f, 9.0f};
    after.orientation = {0.0f, -1.0f, 0.0f};
    after.scale = {1.5f, 1.5f, 1.5f};
    const auto applied = nw::toolset::apply_object_transform_edit(
        {placeable->handle(), before, after}, nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(applied.ok()) << applied.diagnostic;
    EXPECT_EQ(read_transform(placeable->handle()).position, after.position);
    EXPECT_EQ(read_transform(placeable->handle()).orientation, after.orientation);
    EXPECT_EQ(read_transform(placeable->handle()).scale, after.scale);

    nwk::objects().destroy(placeable->handle());
}

TEST(ClientObjectEdits, LoadedAreaSoundsWaypointsAndTriggersUseSharedTransformPath)
{
    auto* module = nwk::load_module(
        "test_data/user/modules/DockerDemo.mod", false);
    ASSERT_NE(module, nullptr);
    nw::Gff are{"test_data/user/development/test_area.are"};
    nw::Gff git{"test_data/user/development/test_area.git"};
    nw::Gff gic{"test_data/user/development/test_area.gic"};
    ASSERT_TRUE(are.valid());
    ASSERT_TRUE(git.valid());
    ASSERT_TRUE(gic.valid());

    auto* area = nwk::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    ASSERT_TRUE(nw::deserialize(
        area, are.toplevel(), git.toplevel(), gic.toplevel()));
    ASSERT_TRUE(area->instantiate());
    ASSERT_FALSE(area->sounds.empty());
    ASSERT_FALSE(area->waypoints.empty());
    ASSERT_FALSE(area->triggers.empty());
    const std::array objects{
        area->sounds.front()->handle(),
        area->waypoints.front()->handle(),
        area->triggers.front()->handle(),
    };

    for (const auto object : objects) {
        const auto before = read_transform(object);
        auto after = before;
        const float area_center_x
            = static_cast<float>(area->width) * 5.0f;
        const float area_center_y
            = static_cast<float>(area->height) * 5.0f;
        after.position.x += before.position.x < area_center_x ? 0.125f : -0.125f;
        after.position.y += before.position.y < area_center_y ? 0.125f : -0.125f;
        const auto applied = nw::toolset::apply_object_transform_edit(
            {
                .object = object,
                .before = before,
                .after = after,
                .area = area->handle(),
            },
            nw::toolset::ObjectEditDirection::forward);
        ASSERT_TRUE(applied.ok()) << applied.diagnostic;
        EXPECT_EQ(read_transform(object).position, after.position);
    }

    const auto area_handle = area->handle();
    area->clear();
    nwk::objects().destroy(area_handle);
}

TEST(ClientObjectEdits, AreaObjectMembershipDuplicatesDeletesAndReplaysStableHandles)
{
    auto* module = nwk::load_module("test_data/user/modules/DockerDemo.mod", false);
    ASSERT_NE(module, nullptr);
    nw::Gff are{"test_data/user/development/test_area.are"};
    nw::Gff git{"test_data/user/development/test_area.git"};
    nw::Gff gic{"test_data/user/development/test_area.gic"};
    ASSERT_TRUE(are.valid());
    ASSERT_TRUE(git.valid());
    ASSERT_TRUE(gic.valid());

    auto* area = nwk::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
    ASSERT_TRUE(area->instantiate());
    ASSERT_FALSE(area->creatures.empty());
    ASSERT_FALSE(area->placeables.empty());
    auto* source = area->creatures.front();
    ASSERT_NE(source, nullptr);
    const size_t original_count = area->creatures.size();
    const size_t original_placeable_count = area->placeables.size();
    const auto source_transform = read_transform(source->handle());
    const auto placeable_source_transform = read_transform(area->placeables.front()->handle());
    const int32_t source_plot = read_plot(source);
    nw::ObjectHandle clone_handle{};

    {
        nw::toolset::WorkspaceState workspace;
        workspace.open_tab("area:test", "Test Area", nw::toolset::WorkspaceTabKind::area);
        nw::toolset::CommandContext context;
        context.workspace = &workspace;
        context.active_tab_id = workspace.active_tab_id();
        context.area_object = area->handle();
        const std::array selection{source->handle(), area->placeables.front()->handle()};

        const std::array duplicate_selection{source->handle(), source->handle()};
        const auto rejected = nw::toolset::duplicate_area_objects(
            area->handle(), duplicate_selection, "Duplicate area objects", context);
        EXPECT_EQ(rejected.status, nw::toolset::CommandStatus::rejected);
        EXPECT_EQ(area->creatures.size(), original_count);

        const auto epoch = nw::toolset::object_mutation_state().epoch;
        auto duplicated = nw::toolset::duplicate_area_objects(
            area->handle(), selection, "Duplicate area object", context);
        ASSERT_TRUE(duplicated.ok()) << duplicated.message;
        ASSERT_TRUE(duplicated.undo_action);
        ASSERT_EQ(area->creatures.size(), original_count + 1);
        ASSERT_EQ(area->placeables.size(), original_placeable_count + 1);
        clone_handle = area->creatures.back()->handle();
        ASSERT_NE(clone_handle, source->handle());
        EXPECT_EQ(read_plot(area->creatures.back()), source_plot);
        EXPECT_EQ(read_transform(clone_handle).orientation, source_transform.orientation);
        EXPECT_EQ(read_transform(clone_handle).scale, source_transform.scale);
        const auto clone_offset = read_transform(clone_handle).position - source_transform.position;
        EXPECT_FLOAT_EQ(std::abs(clone_offset.x), 1.5f);
        EXPECT_FLOAT_EQ(std::abs(clone_offset.y), 1.5f);
        EXPECT_FLOAT_EQ(clone_offset.z, 0.0f);
        const auto placeable_clone_offset = read_transform(area->placeables.back()->handle()).position
            - placeable_source_transform.position;
        EXPECT_EQ(placeable_clone_offset, clone_offset);
        EXPECT_EQ(nw::toolset::object_mutation_state().epoch, epoch + 1);
        EXPECT_EQ(nw::toolset::object_mutation_state().area, area->handle());
        EXPECT_EQ(nw::toolset::object_mutation_state().object, clone_handle);
        const uint64_t structural_epoch = nw::toolset::object_mutation_state().area_structure_epoch;

        const auto clone_before = read_transform(clone_handle);
        auto clone_after = clone_before;
        clone_after.position.y += 0.25f;
        const nw::toolset::ObjectTransformEdit clone_edit{
            clone_handle, clone_before, clone_after, area->handle()};
        ASSERT_TRUE(nw::toolset::apply_object_transform_edit(
            clone_edit, nw::toolset::ObjectEditDirection::forward)
                .ok());
        EXPECT_EQ(nw::toolset::object_mutation_state().area_structure_epoch,
            structural_epoch);
        EXPECT_EQ(nw::toolset::object_mutation_state().area, area->handle());
        ASSERT_TRUE(nw::toolset::apply_object_transform_edit(
            clone_edit, nw::toolset::ObjectEditDirection::inverse)
                .ok());

        workspace.push_undo(*duplicated.undo_action);
        auto undone = workspace.undo(context);
        ASSERT_TRUE(undone.ok()) << undone.message;
        EXPECT_EQ(area->creatures.size(), original_count);
        EXPECT_EQ(area->placeables.size(), original_placeable_count);
        EXPECT_TRUE(nwk::objects().valid(clone_handle));
        EXPECT_EQ(nw::toolset::object_mutation_state().object, source->handle());

        auto redone = workspace.redo(context);
        ASSERT_TRUE(redone.ok()) << redone.message;
        ASSERT_EQ(area->creatures.size(), original_count + 1);
        ASSERT_EQ(area->placeables.size(), original_placeable_count + 1);
        EXPECT_EQ(area->creatures.back()->handle(), clone_handle);
        EXPECT_EQ(nw::toolset::object_mutation_state().object, clone_handle);

        const std::array clone_selection{clone_handle};
        auto deleted = nw::toolset::delete_area_objects(
            area->handle(), clone_selection, "Delete area object", context);
        ASSERT_TRUE(deleted.ok()) << deleted.message;
        ASSERT_TRUE(deleted.undo_action);
        EXPECT_EQ(area->creatures.size(), original_count);
        EXPECT_TRUE(nwk::objects().valid(clone_handle));
        EXPECT_EQ(nw::toolset::object_mutation_state().object, nw::ObjectHandle{});

        workspace.push_undo(*deleted.undo_action);
        undone = workspace.undo(context);
        ASSERT_TRUE(undone.ok()) << undone.message;
        ASSERT_EQ(area->creatures.size(), original_count + 1);
        EXPECT_EQ(area->creatures.back()->handle(), clone_handle);
        EXPECT_EQ(nw::toolset::object_mutation_state().object, clone_handle);

        redone = workspace.redo(context);
        ASSERT_TRUE(redone.ok()) << redone.message;
        EXPECT_EQ(area->creatures.size(), original_count);
        EXPECT_TRUE(nwk::objects().valid(clone_handle));
    }

    EXPECT_FALSE(nwk::objects().valid(clone_handle));
    area->clear();
    nwk::objects().destroy(area->handle());
}

TEST(ClientObjectEdits, DuplicatePlacementPlansReserveHooksWithoutMutatingSources)
{
    auto* area = nwk::objects().make<nw::Area>();
    auto* first = nwk::objects().make<nw::Door>();
    auto* second = nwk::objects().make<nw::Door>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    nw::Tileset tileset;
    tileset.tiles.resize(1);
    for (float x : {-3.0f, -1.0f, 1.0f, 3.0f}) {
        tileset.tiles[0].door_slots.push_back({.position = {x, 0, 0}, .type = 1});
    }
    area->tileset = &tileset;
    area->width = area->height = 1;
    area->tiles.push_back({});
    nw::toolset::AreaDoorHookSnapshot hooks;
    std::string diagnostic;
    ASSERT_TRUE(nwn1::build_area_door_hooks(*area, hooks, diagnostic)) << diagnostic;
    ASSERT_EQ(hooks.hooks.size(), 4u);
    area->doors = {first, second};
    const std::array sources{first->handle(), second->handle()};
    for (size_t i = 0; i < sources.size(); ++i) {
        ASSERT_TRUE(nwk::objects().components().set_area(sources[i], area->handle().id));
        ASSERT_TRUE(nwk::objects().components().set_position(sources[i], hooks.hooks[i].position));
        ASSERT_TRUE(nwk::objects().components().set_orientation(sources[i], hooks.hooks[i].orientation));
    }
    nwn1::AreaDuplicatePlan plan;
    ASSERT_TRUE(nwn1::plan_area_duplicate_placements(*area, sources, plan, diagnostic)) << diagnostic;
    EXPECT_EQ(plan.offset, glm::vec3{0});
    ASSERT_EQ(plan.poses.size(), 2u);
    EXPECT_EQ(plan.poses[0].position, hooks.hooks[2].position);
    EXPECT_EQ(plan.poses[1].position, hooks.hooks[3].position);
    const auto prior = plan;
    auto* first_copy = nwk::objects().make<nw::Door>();
    auto* second_copy = nwk::objects().make<nw::Door>();
    ASSERT_NE(first_copy, nullptr);
    ASSERT_NE(second_copy, nullptr);
    const std::array copies{first_copy->handle(), second_copy->handle()};
    for (const auto copy : copies) {
        ASSERT_TRUE(nwk::objects().components().set_area(copy, nw::object_invalid));
    }
    ASSERT_TRUE(nwk::runtime().profile_prepare_area_duplicates(area->handle(), sources, copies, diagnostic)) << diagnostic;
    for (size_t i = 0; i < copies.size(); ++i) {
        const auto* spatial = nwk::objects().components().find_spatial(copies[i]);
        ASSERT_NE(spatial, nullptr);
        EXPECT_EQ(spatial->position, plan.poses[i].position);
        EXPECT_EQ(spatial->orientation, plan.poses[i].orientation);
        EXPECT_EQ(spatial->area, nw::object_invalid);
    }
    // The first row can claim the sole free hook; failure on the second must
    // preserve both the previous plan and all native source state.
    tileset.tiles[0].door_slots.pop_back();
    EXPECT_FALSE(nwn1::plan_area_duplicate_placements(*area, sources, plan, diagnostic));
    EXPECT_NE(diagnostic.find("unoccupied door hook"), std::string::npos);
    EXPECT_EQ(plan, prior);
    EXPECT_FALSE(nwk::runtime().profile_prepare_area_duplicates(area->handle(), sources, copies, diagnostic));
    for (size_t i = 0; i < copies.size(); ++i) {
        EXPECT_EQ(nwk::objects().components().find_spatial(copies[i])->position, prior.poses[i].position);
    }
    EXPECT_FALSE(nwn1::plan_area_duplicate_placements(*area, {}, plan, diagnostic));
    EXPECT_EQ(plan, prior);
    ASSERT_EQ(area->doors.size(), 2u);
    for (size_t i = 0; i < sources.size(); ++i) {
        const auto* spatial = nwk::objects().components().find_spatial(sources[i]);
        ASSERT_NE(spatial, nullptr);
        EXPECT_EQ(spatial->position, hooks.hooks[i].position);
        EXPECT_EQ(spatial->orientation, hooks.hooks[i].orientation);
    }
    for (const auto copy : copies) {
        nwk::objects().destroy(copy);
    }
    nwk::objects().destroy(area->handle());
}

TEST(ClientObjectEdits, GenericDoorDuplicatesAtAnUnoccupiedHook)
{
    auto* area = nwk::objects().make<nw::Area>();
    auto* door = nwk::objects().make<nw::Door>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(door, nullptr);

    nw::Tileset tileset;
    tileset.tile_height = 5.0f;
    tileset.tiles.resize(1);
    tileset.tiles[0].door_slots.push_back({
        .position = {-2.0f, 0.0f, 0.0f},
        .orientation = 0.0f,
        .type = 65,
    });
    tileset.tiles[0].door_slots.push_back({
        .position = {2.0f, 0.0f, 0.0f},
        .orientation = 180.0f,
        .type = 66,
    });
    area->tileset = &tileset;
    area->width = area->height = 1;
    area->tiles.push_back({.id = 0, .height = 0, .orientation = 0});

    nw::toolset::AreaDoorHookSnapshot hooks;
    std::string diagnostic;
    ASSERT_TRUE(nw::toolset::build_area_door_hooks(*area, hooks, diagnostic))
        << diagnostic;
    ASSERT_EQ(hooks.hooks.size(), 2u);
    ASSERT_TRUE(nwk::objects().components().set_area(
        door->handle(), area->handle().id));
    ASSERT_TRUE(nwk::objects().components().set_position(
        door->handle(), hooks.hooks[0].position));
    ASSERT_TRUE(nwk::objects().components().set_orientation(
        door->handle(), hooks.hooks[0].orientation));
    area->doors.push_back(door);

    nw::toolset::CommandContext context;
    const std::array objects{door->handle()};
    auto duplicated = nw::toolset::duplicate_area_objects(
        area->handle(), objects, "Duplicate Door", context);
    ASSERT_TRUE(duplicated.ok()) << duplicated.message;
    ASSERT_TRUE(duplicated.undo_action);
    ASSERT_EQ(area->doors.size(), 2u);
    const auto clone = area->doors.back()->handle();
    const auto* clone_spatial
        = nwk::objects().components().find_spatial(clone);
    ASSERT_NE(clone_spatial, nullptr);
    EXPECT_EQ(clone_spatial->position, hooks.hooks[1].position);
    EXPECT_EQ(clone_spatial->orientation, hooks.hooks[1].orientation);

    auto off_hook = read_transform(clone);
    off_hook.position.x += 0.25f;
    const auto rejected = nw::toolset::apply_object_transform_edit(
        {
            .object = clone,
            .before = read_transform(clone),
            .after = off_hook,
            .area = area->handle(),
        },
        nw::toolset::ObjectEditDirection::forward);
    EXPECT_EQ(rejected.status, nw::toolset::ObjectEditStatus::invalid_batch);
    EXPECT_EQ(read_transform(clone).position, hooks.hooks[1].position);

    EXPECT_TRUE(duplicated.undo_action->undo(context).ok());
    EXPECT_EQ(area->doors.size(), 1u);
    EXPECT_TRUE(nwk::objects().valid(clone));
    EXPECT_TRUE(duplicated.undo_action->redo(context).ok());
    EXPECT_EQ(area->doors.size(), 2u);
    EXPECT_EQ(area->doors.back()->handle(), clone);

    area->clear();
    nwk::objects().destroy(area->handle());
}

TEST(ClientObjectEdits, TilesetDoorRedoRejectsAChangedHookTransform)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* area = nwk::objects().make<nw::Area>();
    auto* door = nwk::objects().make<nw::Door>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(door, nullptr);

    auto& runtime = nwk::runtime();
    const auto appearance = first_tileset_door_appearance(runtime);
    ASSERT_TRUE(appearance);
    auto appearance_edit = nw::toolset::make_door_appearance_edit(runtime,
        door->handle(), appearance->appearance, appearance->generic_type);
    ASSERT_TRUE(appearance_edit);
    ASSERT_TRUE(nw::toolset::apply_object_appearance_edit(runtime,
        *appearance_edit, nw::toolset::ObjectEditDirection::forward)
            .ok());

    nw::Tileset tileset;
    tileset.tile_height = 5.0f;
    tileset.tiles.resize(1);
    tileset.tiles[0].door_slots.push_back({
        .position = {0.0f, 0.0f, 0.0f},
        .orientation = 0.0f,
        .type = appearance->appearance,
    });
    area->tileset = &tileset;
    area->width = area->height = 1;
    area->tiles.push_back({.id = 0, .height = 0, .orientation = 0});

    auto& components = nwk::objects().components();
    ASSERT_TRUE(components.set_area(door->handle(), area->handle().id));
    ASSERT_TRUE(components.set_position(
        door->handle(), {5.0f, 5.0f, 0.0f}));
    ASSERT_TRUE(components.set_orientation(
        door->handle(), {1.0f, 0.0f, 0.0f}));

    nw::toolset::CommandContext context;
    const std::array objects{door->handle()};
    auto placed = nw::toolset::place_area_objects(
        area->handle(), objects, "Place Door", context);
    ASSERT_TRUE(placed.ok()) << placed.message;
    ASSERT_TRUE(placed.undo_action);
    ASSERT_EQ(area->doors.size(), 1u);

    ASSERT_TRUE(placed.undo_action->undo(context).ok());
    ASSERT_TRUE(area->doors.empty());
    area->tiles[0].orientation = 1;
    const auto rejected = placed.undo_action->redo(context);
    EXPECT_EQ(rejected.status, nw::toolset::CommandStatus::failed);
    EXPECT_NE(rejected.message.find("hook"), std::string::npos);
    EXPECT_TRUE(area->doors.empty());
    EXPECT_TRUE(nwk::objects().valid(door->handle()));

    area->clear();
    nwk::objects().destroy(area->handle());
}

TEST(ClientObjectEdits, AreaObjectMembershipDeletesAndRestoresAllAuthoredKinds)
{
    auto* area = nwk::objects().make<nw::Area>();
    auto* creature = nwk::objects().make<nw::Creature>();
    auto* door = nwk::objects().make<nw::Door>();
    auto* encounter = nwk::objects().make<nw::Encounter>();
    auto* item = nwk::objects().make<nw::Item>();
    auto* placeable = nwk::objects().make<nw::Placeable>();
    auto* sound = nwk::objects().make<nw::Sound>();
    auto* store = nwk::objects().make<nw::Store>();
    auto* trigger = nwk::objects().make<nw::Trigger>();
    auto* waypoint = nwk::objects().make<nw::Waypoint>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(creature, nullptr);
    ASSERT_NE(door, nullptr);
    ASSERT_NE(encounter, nullptr);
    ASSERT_NE(item, nullptr);
    ASSERT_NE(placeable, nullptr);
    ASSERT_NE(sound, nullptr);
    ASSERT_NE(store, nullptr);
    ASSERT_NE(trigger, nullptr);
    ASSERT_NE(waypoint, nullptr);

    area->width = 1;
    area->height = 1;
    area->creatures.push_back(creature);
    area->doors.push_back(door);
    area->encounters.push_back(encounter);
    area->items.push_back(item);
    area->placeables.push_back(placeable);
    area->sounds.push_back(sound);
    area->stores.push_back(store);
    area->triggers.push_back(trigger);
    area->waypoints.push_back(waypoint);

    const std::array objects{
        creature->handle(), door->handle(), encounter->handle(),
        item->handle(), placeable->handle(), sound->handle(),
        store->handle(), trigger->handle(), waypoint->handle()};
    for (const auto object : objects) {
        ASSERT_TRUE(nwk::objects().components().set_area(object, area->handle().id));
        ASSERT_TRUE(nwk::objects().components().set_position(object, {5.0f, 5.0f, 0.0f}));
    }

    nw::toolset::WorkspaceState workspace;
    workspace.open_tab("area:all-kinds", "All Kinds", nw::toolset::WorkspaceTabKind::area);
    nw::toolset::CommandContext context;
    context.workspace = &workspace;
    context.active_tab_id = workspace.active_tab_id();
    context.area_object = area->handle();

    auto deleted = nw::toolset::delete_area_objects(
        area->handle(), objects, "Delete area objects", context);
    ASSERT_TRUE(deleted.ok()) << deleted.message;
    ASSERT_TRUE(deleted.undo_action);
    EXPECT_TRUE(area->creatures.empty());
    EXPECT_TRUE(area->doors.empty());
    EXPECT_TRUE(area->encounters.empty());
    EXPECT_TRUE(area->items.empty());
    EXPECT_TRUE(area->placeables.empty());
    EXPECT_TRUE(area->sounds.empty());
    EXPECT_TRUE(area->stores.empty());
    EXPECT_TRUE(area->triggers.empty());
    EXPECT_TRUE(area->waypoints.empty());

    workspace.push_undo(*deleted.undo_action);
    const auto undone = workspace.undo(context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(area->creatures.front(), creature);
    EXPECT_EQ(area->doors.front(), door);
    EXPECT_EQ(area->encounters.front(), encounter);
    EXPECT_EQ(area->items.front(), item);
    EXPECT_EQ(area->placeables.front(), placeable);
    EXPECT_EQ(area->sounds.front(), sound);
    EXPECT_EQ(area->stores.front(), store);
    EXPECT_EQ(area->triggers.front(), trigger);
    EXPECT_EQ(area->waypoints.front(), waypoint);

    const auto redone = workspace.redo(context);
    ASSERT_TRUE(redone.ok()) << redone.message;
    area->clear();
    nwk::objects().destroy(area->handle());
}

TEST(ClientObjectEdits, LoadsDetachedBlueprintAndPlacesExactHandleWithUndoOwnership)
{
    auto* module = nwk::load_module("test_data/user/modules/module_as_dir", false);
    ASSERT_NE(module, nullptr);
    nw::Gff are{"test_data/user/development/test_area.are"};
    nw::Gff git{"test_data/user/development/test_area.git"};
    nw::Gff gic{"test_data/user/development/test_area.gic"};
    ASSERT_TRUE(are.valid());
    ASSERT_TRUE(git.valid());
    ASSERT_TRUE(gic.valid());

    auto* area = nwk::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
    ASSERT_TRUE(area->instantiate());
    ASSERT_FALSE(area->creatures.empty());
    const size_t original_count = area->creatures.size();
    const size_t original_placeable_count = area->placeables.size();
    const size_t original_item_count = area->items.size();

    auto* tag_probe = nwk::objects().load<nw::Creature>("test_creature");
    ASSERT_NE(tag_probe, nullptr);
    ASSERT_TRUE(tag_probe->tag);
    const std::string blueprint_tag{tag_probe->tag.view()};
    nwk::objects().destroy(tag_probe->handle());
    const auto count_blueprint_tag = [&]() {
        size_t count = 0;
        while (nwk::objects().get_by_tag(blueprint_tag, static_cast<int>(count))) {
            ++count;
        }
        return count;
    };
    const size_t tag_count_before_failed_batch = count_blueprint_tag();

    const std::array placements{
        nw::toolset::AreaObjectBlueprintPlacement{
            .resource = nw::Resource{nw::Resref{"test_creature"}, nw::ResourceType::utc},
            .transform = {
                .position = read_transform(area->creatures.front()->handle()).position,
                .orientation = {1.0f, 0.0f, 0.0f},
                .scale = {1.0f, 1.0f, 1.0f},
            },
        },
        nw::toolset::AreaObjectBlueprintPlacement{
            .resource = nw::Resource{nw::Resref{"arrowcorpse001"}, nw::ResourceType::utp},
            .transform = {
                .position = {4.0f, 5.0f, 0.0f},
                .orientation = {1.0f, 0.0f, 0.0f},
                .scale = {1.0f, 1.0f, 1.0f},
            },
        },
        nw::toolset::AreaObjectBlueprintPlacement{
            .resource = nw::Resource{nw::Resref{"cloth028"}, nw::ResourceType::uti},
            .transform = {
                .position = {6.0f, 7.0f, 1.0f},
                .orientation = {1.0f, 0.0f, 0.0f},
                .scale = {1.0f, 1.0f, 1.0f},
            },
        },
    };
    const std::array cleanup_placements{
        placements.front(),
        nw::toolset::AreaObjectBlueprintPlacement{
            .resource = nw::Resource{nw::Resref{"invalid_creature"}, nw::ResourceType::utc},
            .transform = placements.back().transform,
        },
    };
    auto failed_batch = nw::toolset::load_area_object_blueprints(
        area->handle(), cleanup_placements);
    EXPECT_EQ(failed_batch.status, nw::toolset::AreaObjectBlueprintLoadStatus::failed);
    EXPECT_TRUE(failed_batch.objects.empty());
    EXPECT_EQ(count_blueprint_tag(), tag_count_before_failed_batch);

    auto loaded = nw::toolset::load_area_object_blueprints(area->handle(), placements);
    ASSERT_TRUE(loaded.ok()) << loaded.diagnostic;
    ASSERT_EQ(loaded.objects.size(), 3);
    const nw::ObjectHandle placed_handle = loaded.objects.front();
    const nw::ObjectHandle placed_placeable_handle = loaded.objects[1];
    const nw::ObjectHandle placed_item_handle = loaded.objects[2];
    ASSERT_TRUE(nwk::objects().valid(placed_handle));
    ASSERT_TRUE(nwk::objects().valid(placed_placeable_handle));
    ASSERT_EQ(area->creatures.size(), original_count);
    ASSERT_EQ(area->placeables.size(), original_placeable_count);
    ASSERT_EQ(area->items.size(), original_item_count);
    EXPECT_EQ(placed_item_handle.type, nw::ObjectType::item);
    EXPECT_EQ(read_transform(placed_item_handle).position, placements[2].transform.position);
    const auto* spatial = nwk::objects().components().find_spatial(placed_handle);
    ASSERT_NE(spatial, nullptr);
    EXPECT_EQ(spatial->area, area->handle().id);
    EXPECT_EQ(spatial->position, placements.front().transform.position);

    nw::ObjectHandle rejected_handle{};
    nw::ObjectHandle rejected_placeable_handle{};
    {
        nw::toolset::WorkspaceState workspace;
        workspace.open_tab("area:test", "Test Area", nw::toolset::WorkspaceTabKind::area);
        nw::toolset::CommandContext context;
        context.workspace = &workspace;
        context.active_tab_id = workspace.active_tab_id();
        context.area_object = area->handle();
        const std::array objects{placed_handle, placed_placeable_handle, placed_item_handle};

        ASSERT_TRUE(nwk::objects().components().set_area(placed_handle, nw::object_invalid));
        auto rejected = nw::toolset::place_area_objects(
            area->handle(), objects, "Place area object", context);
        EXPECT_EQ(rejected.status, nw::toolset::CommandStatus::rejected);
        EXPECT_EQ(area->creatures.size(), original_count);
        EXPECT_EQ(area->placeables.size(), original_placeable_count);
        EXPECT_EQ(area->items.size(), original_item_count);
        ASSERT_TRUE(nwk::objects().components().set_area(placed_handle, area->handle().id));

        auto committed = nw::toolset::place_area_objects(
            area->handle(), objects, "Place area object", context);
        ASSERT_TRUE(committed.ok()) << committed.message;
        ASSERT_TRUE(committed.undo_action);
        ASSERT_EQ(area->creatures.size(), original_count + 1);
        ASSERT_EQ(area->placeables.size(), original_placeable_count + 1);
        ASSERT_EQ(area->items.size(), original_item_count + 1);
        EXPECT_EQ(area->creatures.back()->handle(), placed_handle);
        EXPECT_EQ(area->placeables.back()->handle(), placed_placeable_handle);
        EXPECT_EQ(area->items.back()->handle(), placed_item_handle);
        EXPECT_EQ(nw::toolset::object_mutation_state().object, placed_handle);

        workspace.push_undo(*committed.undo_action);
        auto undone = workspace.undo(context);
        ASSERT_TRUE(undone.ok()) << undone.message;
        EXPECT_EQ(area->creatures.size(), original_count);
        EXPECT_EQ(area->placeables.size(), original_placeable_count);
        EXPECT_EQ(area->items.size(), original_item_count);
        EXPECT_TRUE(nwk::objects().valid(placed_item_handle));
        EXPECT_TRUE(nwk::objects().valid(placed_handle));
        EXPECT_TRUE(nwk::objects().valid(placed_placeable_handle));

        auto redone = workspace.redo(context);
        ASSERT_TRUE(redone.ok()) << redone.message;
        ASSERT_EQ(area->creatures.size(), original_count + 1);
        ASSERT_EQ(area->placeables.size(), original_placeable_count + 1);
        ASSERT_EQ(area->items.size(), original_item_count + 1);
        EXPECT_EQ(area->creatures.back()->handle(), placed_handle);
        EXPECT_EQ(area->placeables.back()->handle(), placed_placeable_handle);
        EXPECT_EQ(area->items.back()->handle(), placed_item_handle);

        undone = workspace.undo(context);
        ASSERT_TRUE(undone.ok()) << undone.message;
        EXPECT_EQ(area->creatures.size(), original_count);
        EXPECT_EQ(area->placeables.size(), original_placeable_count);
        EXPECT_EQ(area->items.size(), original_item_count);
        EXPECT_TRUE(nwk::objects().valid(placed_handle));
        EXPECT_TRUE(nwk::objects().valid(placed_placeable_handle));

        const nw::toolset::AreaObjectBlueprintPlacement unsupported{
            .resource = nw::Resource{nw::Resref{"invalid"}, nw::ResourceType::wav},
            .transform = placements.front().transform,
        };
        const std::array unsupported_rows{unsupported};
        auto unsupported_result = nw::toolset::load_area_object_blueprints(
            area->handle(), unsupported_rows);
        EXPECT_EQ(unsupported_result.status,
            nw::toolset::AreaObjectBlueprintLoadStatus::invalid_input);
        EXPECT_TRUE(unsupported_result.objects.empty());

        rejected_handle = placed_handle;
        rejected_placeable_handle = placed_placeable_handle;
    }

    EXPECT_FALSE(nwk::objects().valid(rejected_handle));
    EXPECT_FALSE(nwk::objects().valid(rejected_placeable_handle));
    EXPECT_FALSE(nwk::objects().valid(placed_item_handle));
    area->clear();
    nwk::objects().destroy(area->handle());
}

TEST(ClientObjectEdits, LiveObjectDisplayNameReadsInstantiatedData)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc.json");
    ASSERT_NE(creature, nullptr);

    EXPECT_EQ(nw::toolset::live_object_display_name(creature->handle()), "Agent");
    nwk::objects().destroy(creature->handle());
}

TEST(ClientObjectEdits, BuildsPlacedAreaObjectRowsInCategoryOrder)
{
    auto* area = nwk::objects().make<nw::Area>();
    auto* creature = nwk::objects().make<nw::Creature>();
    auto* encounter = nwk::objects().make<nw::Encounter>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(creature, nullptr);
    ASSERT_NE(encounter, nullptr);
    area->creatures.push_back(creature);
    area->encounters.push_back(encounter);
    area->placeables.push_back(nullptr);

    std::vector<nw::toolset::PlacedAreaObjectRow> rows;
    nw::toolset::build_placed_area_object_rows(*area, rows);

    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows[0].object, creature->handle());
    EXPECT_EQ(rows[0].name, "Creature");
    EXPECT_EQ(rows[1].object, encounter->handle());
    EXPECT_EQ(rows[1].name, "Encounter");
    EXPECT_EQ(nw::toolset::placed_area_object_type_label(rows[0].object.type), "Creature");
    EXPECT_EQ(nw::toolset::placed_area_object_type_label(rows[1].object.type), "Encounter");

    area->clear();
    nwk::objects().destroy(area->handle());
}

TEST(ClientObjectEdits, SavesAndReloadsEditedLiveBlueprintJsonAtomically)
{
    auto module = nwk::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);
    auto* creature = nwk::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    const int32_t original_plot = read_plot(creature);
    ASSERT_TRUE(original_plot == 0 || original_plot == 1);
    const int32_t edited_plot = 1 - original_plot;
    const auto feat = nw::Feat::make(754);
    ASSERT_FALSE(read_feat(creature, feat));

    nw::toolset::ObjectEditBatch plot_batch;
    plot_batch.patches.push_back(creature_plot_patch(creature, original_plot, edited_plot));
    auto edit = nw::toolset::apply_object_edits(
        nwk::runtime(), plot_batch, nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(edit.ok()) << edit.diagnostic;

    nw::toolset::ObjectEditBatch feat_batch;
    feat_batch.kind = nw::toolset::ObjectEditKind::creature_feat;
    feat_batch.patches.push_back({creature->handle(), {}, static_cast<uint32_t>(*feat), 0, 1});
    edit = nw::toolset::apply_object_edits(
        nwk::runtime(), feat_batch, nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(edit.ok()) << edit.diagnostic;

    const std::filesystem::path root = "tmp/client_live_object_save";
    const auto target = root / "creature.utc.json";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    {
        std::ofstream placeholder{target, std::ios::binary};
        ASSERT_TRUE(placeholder);
        placeholder << "{}\n";
    }

    std::string error;
    ASSERT_TRUE(nw::toolset::save_live_blueprint_json_atomic(creature->handle(), target, error)) << error;
    EXPECT_FALSE(std::filesystem::exists(target.string() + ".rollnw-client-save.tmp"));

    nlohmann::json saved;
    std::ifstream input{target};
    ASSERT_TRUE(input);
    input >> saved;
    EXPECT_TRUE(saved.contains("nwn1.propsets.CreatureStats"));

    const auto original_handle = creature->handle();
    nwk::objects().destroy(original_handle);
    ASSERT_FALSE(nwk::objects().valid(original_handle));

    auto* reloaded = nwk::objects().load_file<nw::Creature>(target);
    ASSERT_NE(reloaded, nullptr);
    EXPECT_EQ(read_plot(reloaded), edited_plot);
    EXPECT_TRUE(read_feat(reloaded, feat));
    nwk::objects().destroy(reloaded->handle());
}

TEST(ClientObjectEdits, SavesAndReloadsEditedLiveAreaJsonAtomically)
{
    const std::filesystem::path root = "tmp/client_live_area_save";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    auto* module = nwk::load_module("test_data/user/modules/DockerDemo.mod", false);
    ASSERT_NE(module, nullptr);
    nw::Gff are{"test_data/user/development/test_area.are"};
    nw::Gff git{"test_data/user/development/test_area.git"};
    nw::Gff gic{"test_data/user/development/test_area.gic"};
    ASSERT_TRUE(are.valid());
    ASSERT_TRUE(git.valid());
    ASSERT_TRUE(gic.valid());

    auto* area = nwk::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
    ASSERT_TRUE(area->instantiate());
    ASSERT_FALSE(area->creatures.empty());
    auto* creature = area->creatures.front();
    ASSERT_NE(creature, nullptr);
    const size_t original_creature_count = area->creatures.size();

    const int32_t original_plot = read_plot(creature);
    ASSERT_TRUE(original_plot == 0 || original_plot == 1);
    const int32_t edited_plot = 1 - original_plot;
    nw::toolset::ObjectEditBatch batch;
    batch.patches.push_back(creature_plot_patch(creature, original_plot, edited_plot));
    const auto edit = nw::toolset::apply_object_edits(
        nwk::runtime(), batch, nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(edit.ok()) << edit.diagnostic;

    const auto original_transform = read_transform(creature->handle());
    auto saved_transform = original_transform;
    saved_transform.position += glm::vec3{1.0f, 2.0f, 0.0f};
    saved_transform.scale = {1.5f, 1.5f, 1.5f};
    const auto transform_edit = nw::toolset::apply_object_transform_edit(
        {creature->handle(), original_transform, saved_transform, area->handle()},
        nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(transform_edit.ok()) << transform_edit.diagnostic;

    nw::toolset::CommandContext context;
    const std::array selection{creature->handle()};
    auto duplicated = nw::toolset::duplicate_area_objects(
        area->handle(), selection, "Duplicate area object", context);
    ASSERT_TRUE(duplicated.ok()) << duplicated.message;
    ASSERT_EQ(area->creatures.size(), original_creature_count + 1);
    const auto duplicated_transform = read_transform(area->creatures.back()->handle());

    ASSERT_FALSE(area->placeables.empty());
    const auto placeable = area->placeables.front()->handle();
    const auto original_placeable_transform = read_transform(placeable);
    auto raised_placeable_transform = original_placeable_transform;
    raised_placeable_transform.position.z += 4.0f;
    const auto placeable_edit = nw::toolset::apply_object_transform_edit(
        {placeable, original_placeable_transform, raised_placeable_transform, area->handle()},
        nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(placeable_edit.ok()) << placeable_edit.diagnostic;

    const size_t original_item_count = area->items.size();
    const std::array item_placements{nw::toolset::AreaObjectBlueprintPlacement{
        .resource = nw::Resource{nw::Resref{"cloth028"}, nw::ResourceType::uti},
        .transform = {.position = {6.0f, 7.0f, 2.0f}},
    }};
    auto loaded_items = nw::toolset::load_area_object_blueprints(area->handle(), item_placements);
    ASSERT_TRUE(loaded_items.ok()) << loaded_items.diagnostic;
    auto dropped = nw::toolset::place_area_objects(area->handle(), loaded_items.objects, "Drop item", context);
    ASSERT_TRUE(dropped.ok()) << dropped.message;

    const auto target = root / "test_area.caf.json";
    {
        std::ofstream placeholder{target, std::ios::binary};
        ASSERT_TRUE(placeholder);
        placeholder << "{}\n";
    }
    std::string error;
    ASSERT_TRUE(nw::toolset::save_live_area_json_atomic(area->handle(), target, error)) << error;
    EXPECT_FALSE(std::filesystem::exists(target.string() + ".rollnw-client-save.tmp"));

    area->clear();
    nwk::objects().destroy(area->handle());

    nlohmann::json archive;
    {
        std::ifstream input{target};
        ASSERT_TRUE(input);
        input >> archive;
    }
    auto* reloaded = nwk::objects().make<nw::Area>();
    ASSERT_NE(reloaded, nullptr);
    ASSERT_TRUE(nw::deserialize(reloaded, archive));
    ASSERT_EQ(reloaded->creatures.size(), original_creature_count + 1);
    EXPECT_EQ(read_plot(reloaded->creatures.front()), edited_plot);
    EXPECT_EQ(read_transform(reloaded->creatures.front()->handle()).position, saved_transform.position);
    EXPECT_EQ(read_transform(reloaded->creatures.front()->handle()).scale, saved_transform.scale);
    EXPECT_EQ(read_plot(reloaded->creatures.back()), edited_plot);
    EXPECT_EQ(read_transform(reloaded->creatures.back()->handle()).position, duplicated_transform.position);
    ASSERT_FALSE(reloaded->placeables.empty());
    EXPECT_EQ(read_transform(reloaded->placeables.front()->handle()).position, raised_placeable_transform.position);
    ASSERT_EQ(reloaded->items.size(), original_item_count + 1);
    EXPECT_EQ(reloaded->items.back()->resref, "cloth028");
    EXPECT_EQ(read_transform(reloaded->items.back()->handle()).position, item_placements[0].transform.position);
    reloaded->clear();
    nwk::objects().destroy(reloaded->handle());
}

TEST(ClientObjectEdits, DuplicateProfilePreparesDetachedEncounterWithoutChangingSource)
{
    auto* area = nwk::objects().make<nw::Area>();
    auto* source = nwk::objects().make<nw::Encounter>();
    auto* copy = nwk::objects().make<nw::Encounter>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(source, nullptr);
    ASSERT_NE(copy, nullptr);
    area->width = area->height = 1;
    area->encounters.push_back(source);
    auto& components = nwk::objects().components();
    ASSERT_TRUE(components.set_area(source->handle(), area->handle().id));
    ASSERT_TRUE(components.set_area(copy->handle(), nw::object_invalid));
    const glm::vec3 position{4, 4, 0}, orientation{0, 1, 0};
    ASSERT_TRUE(components.set_position(source->handle(), position));
    ASSERT_TRUE(components.set_orientation(source->handle(), orientation));
    const std::array spawns{nw::ObjectSpawnPoint{.position = {5, 5, 0}, .orientation = 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(source->handle(), spawns));
    ASSERT_TRUE(components.set_spawn_points(copy->handle(), spawns));
    const std::array sources{source->handle()}, copies{copy->handle()};
    std::string error;
    ASSERT_TRUE(nwk::runtime().profile_prepare_area_duplicates(area->handle(), sources, copies, error)) << error;
    const auto* spatial = components.find_spatial(copy->handle());
    ASSERT_NE(spatial, nullptr);
    EXPECT_EQ(spatial->position, (position + glm::vec3{1.5f, 1.5f, 0}));
    EXPECT_EQ(spatial->orientation, orientation);
    EXPECT_EQ(spatial->area, nw::object_invalid);
    ASSERT_NE(components.find_geometry(copy->handle()), nullptr);
    EXPECT_EQ(components.find_geometry(copy->handle())->spawn_points[0].position, (glm::vec3{6.5f, 6.5f, 0}));
    EXPECT_EQ(components.find_geometry(copy->handle())->spawn_points[0].orientation, 0.5f);
    EXPECT_EQ(components.find_spatial(source->handle())->position, position);
    EXPECT_EQ(components.find_geometry(source->handle())->spawn_points[0], spawns[0]);
    EXPECT_EQ(area->encounters.size(), 1u);
    nwk::objects().destroy(copy->handle());
    nwk::objects().destroy(area->handle());
}
