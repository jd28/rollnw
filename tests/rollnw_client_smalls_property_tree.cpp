#include "smalls_object_properties.hpp"
#include "smalls_property_tree.hpp"
#include "test_nwn_root.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/smalls/GarbageCollector.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <initializer_list>
#include <string_view>

namespace {

class ClientSmallsPropertyTree : public ::testing::Test {
protected:
    void SetUp() override
    {
        nw::kernel::services().start();
        auto& runtime = nw::kernel::runtime();
        runtime.add_module_path(std::filesystem::path{"stdlib/core"});
        runtime.add_module_path(std::filesystem::path{"stdlib/nwn1"});
        runtime.add_module_path(std::filesystem::path{"stdlib/toolset"});
        ASSERT_NE(runtime.load_module("core.creature"), nullptr);
        ASSERT_NE(runtime.load_module("core.item"), nullptr);
        ASSERT_NE(runtime.load_module("nwn1.propsets"), nullptr);
        ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);
    }

    void TearDown() override
    {
        nw::kernel::services().shutdown();
        nw::kernel::services().start();
    }

    nw::Item* make_item()
    {
        return nw::kernel::objects().load_file<nw::Item>("test_data/user/development/cloth028.uti");
    }

    nw::Creature* make_creature()
    {
        auto* creature = nw::kernel::objects().make<nw::Creature>();
        if (creature) {
            nw::kernel::runtime().init_object_propsets(creature->handle());
        }
        return creature;
    }
};

const nw::toolset::PropertyNodeRow* find_row(
    const nw::toolset::PropertyTreeSnapshot& snapshot,
    std::string_view root_name,
    std::string_view row_name)
{
    const auto found = std::find_if(snapshot.rows.begin(), snapshot.rows.end(), [&](const auto& row) {
        return snapshot.text_view(row.name) == row_name
            && snapshot.text_view(row.type_name).find(root_name) != std::string_view::npos;
    });
    return found == snapshot.rows.end() ? nullptr : &*found;
}

const nw::toolset::ObjectDetailsRow* find_details_value(
    const nw::toolset::ObjectDetailsSnapshot& snapshot,
    std::string_view label)
{
    const auto found = std::ranges::find_if(snapshot.rows, [&](const auto& row) {
        return row.kind == nw::toolset::ObjectDetailsRowKind::value
            && snapshot.text_view(row.label) == label;
    });
    return found == snapshot.rows.end() ? nullptr : &*found;
}

int details_integer_value(const nw::toolset::ObjectDetailsSnapshot& snapshot,
    std::string_view label)
{
    const auto* row = find_details_value(snapshot, label);
    return row ? std::stoi(std::string{snapshot.text_view(row->value)}) : 0;
}

bool write_fixed_int_field(nw::smalls::Runtime& runtime,
    const nw::smalls::Value& propset,
    std::string_view field_name,
    uint32_t element,
    int32_t value)
{
    const auto* definition = runtime.get_struct_def(propset.type_id);
    const auto* int_type = runtime.get_type(runtime.int_type());
    if (!definition || !int_type) {
        return false;
    }
    const uint32_t field_index = definition->field_index(field_name);
    if (field_index == UINT32_MAX) {
        return false;
    }
    return runtime.write_value_field_at_offset(propset,
        definition->fields[field_index].offset + element * int_type->size,
        runtime.int_type(),
        nw::smalls::Value::make_int(value));
}

} // namespace

TEST_F(ClientSmallsPropertyTree, BuildsPersistentPropsetsFromLiveObject)
{
    auto* creature = make_creature();
    ASSERT_NE(creature, nullptr);

    nw::toolset::PropertyTreeSnapshot snapshot;
    nw::toolset::PropertyTreeExpansionState expansion;
    nw::toolset::build_property_rows(
        nw::kernel::runtime(), creature->handle(), expansion, {}, snapshot);

    EXPECT_EQ(snapshot.status, nw::toolset::PropertyTreeStatus::ready);
    EXPECT_EQ(snapshot.registered_propset_count, 8);
    EXPECT_EQ(snapshot.persistent_propset_count, 6);
    EXPECT_FALSE(snapshot.truncated);

    const size_t root_count = std::count_if(snapshot.rows.begin(), snapshot.rows.end(), [](const auto& row) {
        return row.node_kind == nw::toolset::PropertyNodeKind::propset;
    });
    EXPECT_EQ(root_count, snapshot.persistent_propset_count);

    const auto* appearance = find_row(snapshot, "CreatureAppearance", "CreatureAppearance");
    ASSERT_NE(appearance, nullptr);
    EXPECT_TRUE(nw::toolset::has_property_flag(
        appearance->flags, nw::toolset::PropertyNodeFlags::expanded));
    EXPECT_EQ(appearance->direct_child_count, 31);
    EXPECT_NE(find_row(snapshot, "int", "hidden_equipment_slots"), nullptr);

    const auto visible = nw::toolset::slice_visible_property_rows(snapshot, 4, 7);
    EXPECT_EQ(visible.size(), 7);
    const auto clamped = nw::toolset::slice_visible_property_rows(snapshot, UINT32_MAX, 7);
    EXPECT_TRUE(clamped.empty());

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(ClientSmallsPropertyTree, GroupsCreatureScriptsFromSmallsPresentationRows)
{
    auto* creature = make_creature();
    ASSERT_NE(creature, nullptr);
    auto& runtime = nw::kernel::runtime();
    ASSERT_NE(runtime.load_module("nwn1.creature"), nullptr);

    nw::toolset::CreaturePropertyGroupSnapshot groups;
    nw::toolset::build_creature_property_groups(runtime, groups);
    ASSERT_EQ(groups.status, nw::toolset::CreaturePropertyGroupStatus::ready)
        << groups.diagnostic;
    ASSERT_EQ(groups.groups.size(), 1);
    EXPECT_EQ(groups.text_view(groups.groups.front().name), "Scripts");
    EXPECT_EQ(groups.groups.front().first_field, 0);
    EXPECT_EQ(groups.groups.front().field_count, 13);

    nw::toolset::PropertyTreeExpansionState expansion;
    nw::toolset::PropertyTreeSnapshot collapsed;
    const nw::toolset::PropertyTreeBuildOptions options{
        .field_groups = groups.groups,
        .field_group_text = groups.text,
    };
    nw::toolset::build_property_rows(
        runtime, creature->handle(), expansion, options, collapsed);
    ASSERT_EQ(collapsed.status, nw::toolset::PropertyTreeStatus::ready)
        << collapsed.diagnostic;

    const auto descriptor_type = runtime.type_id(
        "nwn1.propsets.CreatureDescriptor", false);
    const auto descriptor = std::ranges::find(collapsed.rows,
        descriptor_type, &nw::toolset::PropertyNodeRow::root_propset_type);
    ASSERT_NE(descriptor, collapsed.rows.end());
    EXPECT_EQ(descriptor->direct_child_count, 9);

    const auto collapsed_group = std::ranges::find_if(collapsed.rows, [&](const auto& row) {
        return row.node_kind == nw::toolset::PropertyNodeKind::group
            && row.root_propset_type == descriptor_type
            && collapsed.text_view(row.name) == "Scripts";
    });
    ASSERT_NE(collapsed_group, collapsed.rows.end());
    EXPECT_FALSE(nw::toolset::has_property_flag(
        collapsed_group->flags, nw::toolset::PropertyNodeFlags::expanded));
    EXPECT_EQ(collapsed_group->direct_child_count, 0);
    const auto group_path = collapsed.path(*collapsed_group);
    ASSERT_EQ(group_path.size(), 1);
    EXPECT_EQ(group_path.front().kind,
        nw::toolset::PropertyPathSegmentKind::presentation_group);

    expansion.toggle(collapsed_group->root_propset_type, group_path, false);
    nw::toolset::PropertyTreeSnapshot expanded;
    nw::toolset::build_property_rows(
        runtime, creature->handle(), expansion, options, expanded);
    ASSERT_EQ(expanded.status, nw::toolset::PropertyTreeStatus::ready)
        << expanded.diagnostic;

    const auto expanded_group = std::ranges::find_if(expanded.rows, [&](const auto& row) {
        return row.node_kind == nw::toolset::PropertyNodeKind::group
            && row.root_propset_type == descriptor_type
            && expanded.text_view(row.name) == "Scripts";
    });
    ASSERT_NE(expanded_group, expanded.rows.end());
    EXPECT_TRUE(nw::toolset::has_property_flag(
        expanded_group->flags, nw::toolset::PropertyNodeFlags::expanded));
    EXPECT_EQ(expanded_group->direct_child_count, 13);

    const auto attacked = std::ranges::find_if(expanded.rows, [&](const auto& row) {
        return row.root_propset_type == descriptor_type
            && expanded.text_view(row.name) == "on_attacked";
    });
    ASSERT_NE(attacked, expanded.rows.end());
    EXPECT_EQ(attacked->parent,
        static_cast<uint32_t>(expanded_group - expanded.rows.begin()));
    const auto attacked_path = expanded.path(*attacked);
    ASSERT_EQ(attacked_path.size(), 1);
    EXPECT_EQ(attacked_path.front().kind,
        nw::toolset::PropertyPathSegmentKind::field);
    EXPECT_EQ(attacked_path.front().value, 0);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(ClientSmallsPropertyTree, BuildsCreatureDetailsAndClassRowsFromLivePropsets)
{
    auto* creature = make_creature();
    ASSERT_NE(creature, nullptr);
    auto& runtime = nw::kernel::runtime();
    ASSERT_NE(runtime.load_module("nwn1.creature"), nullptr);

    const auto levels_type = runtime.type_id("nwn1.propsets.CreatureLevels", false);
    const auto levels = runtime.find_propset_ref(levels_type, creature->handle());
    ASSERT_TRUE(write_fixed_int_field(runtime, levels, "classes", 0, 4));
    ASSERT_TRUE(write_fixed_int_field(runtime, levels, "class_levels", 0, 7));

    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, creature->handle(), snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready) << snapshot.diagnostic;
    EXPECT_EQ(snapshot.object, creature->handle());
    EXPECT_LE(snapshot.rows.size(), 128);

    nw::toolset::CreatureClassPresentationSnapshot classes;
    nw::toolset::build_creature_class_presentation(runtime, creature->handle(), classes);
    ASSERT_EQ(classes.status, nw::toolset::ObjectDetailsStatus::ready) << classes.diagnostic;
    EXPECT_LE(classes.rows.size(), 8);

    const auto class_row = std::ranges::find(classes.rows, 7,
        &nw::toolset::CreatureClassPresentationRow::level);
    ASSERT_NE(class_row, classes.rows.end());
    EXPECT_EQ(class_row->slot, 0);
    EXPECT_EQ(class_row->minimum_level, 1);
    EXPECT_EQ(class_row->maximum_level, 60);
    EXPECT_FALSE(classes.text_view(class_row->label).empty());

    const std::array expected_sections{
        std::string_view{"Identity"},
        std::string_view{"Abilities"},
        std::string_view{"Save Bonus"},
        std::string_view{"Scripts"},
        std::string_view{"Skills"},
        std::string_view{"Interface"},
        std::string_view{"Advanced"},
        std::string_view{"Description"},
    };
    size_t expected_section = 0;
    for (const auto& row : snapshot.rows) {
        if (row.kind != nw::toolset::ObjectDetailsRowKind::section) {
            continue;
        }
        ASSERT_LT(expected_section, expected_sections.size());
        EXPECT_EQ(snapshot.text_view(row.label), expected_sections[expected_section]);
        ++expected_section;
    }
    EXPECT_EQ(expected_section, expected_sections.size());
    EXPECT_TRUE(snapshot.comment.present);
    EXPECT_FALSE(snapshot.comment.editable);
    EXPECT_EQ(snapshot.text_view(snapshot.comment.label), "Comments");

    const auto strength = std::ranges::find_if(snapshot.rows, [&](const auto& row) {
        return row.kind == nw::toolset::ObjectDetailsRowKind::value
            && snapshot.text_view(row.label) == "Strength";
    });
    ASSERT_NE(strength, snapshot.rows.end());
    EXPECT_FALSE(snapshot.text_view(strength->value).empty());

    std::vector<std::string_view> skill_names;
    bool reading_skills = false;
    for (const auto& row : snapshot.rows) {
        if (row.kind == nw::toolset::ObjectDetailsRowKind::section) {
            reading_skills = snapshot.text_view(row.label) == "Skills";
            continue;
        }
        if (reading_skills) {
            skill_names.push_back(snapshot.text_view(row.label));
        }
    }
    ASSERT_FALSE(skill_names.empty());
    EXPECT_TRUE(std::ranges::is_sorted(skill_names));

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(ClientSmallsPropertyTree, BuildsCreatureSheetFromDerivedSmallsRules)
{
    auto* creature = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    auto& runtime = nw::kernel::runtime();
    runtime.init_object_propsets(creature->handle());

    nw::toolset::ObjectDetailsSnapshot before;
    nw::toolset::build_creature_sheet(runtime, creature->handle(), before);
    ASSERT_EQ(before.status, nw::toolset::ObjectDetailsStatus::ready)
        << before.diagnostic;
    EXPECT_EQ(before.object, creature->handle());
    EXPECT_LE(before.rows.size(), 128);

    const std::array expected_sections{
        std::string_view{"Summary"},
        std::string_view{"Combat"},
        std::string_view{"Abilities"},
        std::string_view{"Saving Throws"},
        std::string_view{"Skills"},
    };
    size_t expected_section = 0;
    std::vector<std::string_view> skill_names;
    bool reading_skills = false;
    for (const auto& row : before.rows) {
        if (row.kind == nw::toolset::ObjectDetailsRowKind::section) {
            ASSERT_LT(expected_section, expected_sections.size());
            const auto label = before.text_view(row.label);
            EXPECT_EQ(label, expected_sections[expected_section]);
            reading_skills = label == "Skills";
            ++expected_section;
            continue;
        }

        EXPECT_EQ(row.editor, nw::toolset::ObjectDetailsEditorKind::read_only);
        EXPECT_EQ(row.propset_type, nw::smalls::invalid_type_id);
        EXPECT_EQ(row.field_index, UINT32_MAX);
        EXPECT_EQ(row.element_index, -1);
        if (reading_skills) {
            skill_names.push_back(before.text_view(row.label));
        }
    }
    EXPECT_EQ(expected_section, expected_sections.size());
    ASSERT_FALSE(skill_names.empty());
    EXPECT_TRUE(std::ranges::is_sorted(skill_names));

    const std::array required_values{
        std::string_view{"Name"},
        std::string_view{"Level"},
        std::string_view{"Hit Points"},
        std::string_view{"Armor Class"},
        std::string_view{"Base Attack Bonus"},
        std::string_view{"Primary Attack Bonus"},
        std::string_view{"Strength"},
        std::string_view{"Dexterity"},
        std::string_view{"Constitution"},
        std::string_view{"Intelligence"},
        std::string_view{"Wisdom"},
        std::string_view{"Charisma"},
        std::string_view{"Fortitude"},
        std::string_view{"Reflex"},
        std::string_view{"Will"},
        std::string_view{"Hide"},
    };
    for (const auto label : required_values) {
        SCOPED_TRACE(label);
        const auto* row = find_details_value(before, label);
        ASSERT_NE(row, nullptr);
        if (label != "Name") {
            EXPECT_FALSE(before.text_view(row->value).empty());
        }
    }

    const int strength_before = details_integer_value(before, "Strength");
    const int armor_class_before = details_integer_value(before, "Armor Class");
    const int fortitude_before = details_integer_value(before, "Fortitude");
    const int hide_before = details_integer_value(before, "Hide");
    const auto* hit_points_before_row = find_details_value(before, "Hit Points");
    ASSERT_NE(hit_points_before_row, nullptr);
    const std::string hit_points_before{before.text_view(hit_points_before_row->value)};
    const auto hit_points_separator = hit_points_before.find('/');
    ASSERT_NE(hit_points_separator, std::string::npos);
    const int current_hit_points_before = std::stoi(hit_points_before);
    const int maximum_hit_points_before = std::stoi(
        hit_points_before.substr(hit_points_separator + 1));

    constexpr std::string_view effect_source = R"(
        import core.object as Object;
        import nwn1.constants as Constants;
        import nwn1.effects as Effects;

        fn apply_sheet_effects(target: Creature): int {
            if (!Object.apply_effect(target,
                Effects.ability_modifier(Constants.ability_strength, 2))) { return 0; }
            if (!Object.apply_effect(target,
                Effects.armor_class_modifier(Constants.ac_dodge, 2))) { return 0; }
            if (!Object.apply_effect(target,
                Effects.hitpoints_temporary(5))) { return 0; }
            if (!Object.apply_effect(target,
                Effects.save_modifier(Constants.saving_throw_fort, 2,
                    Constants.saving_throw_vs_all))) { return 0; }
            if (!Object.apply_effect(target,
                Effects.skill_modifier(Constants.skill_hide, 2))) { return 0; }
            return 1;
        }
    )";
    auto* effects = runtime.load_module_from_source(
        "test.toolset_creature_sheet_effects", effect_source);
    ASSERT_NE(effects, nullptr);
    ASSERT_EQ(effects->errors(), 0);
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = runtime.object_subtype_for_tag(creature->handle().type);
    const auto apply_result = runtime.execute_script(
        effects, "apply_sheet_effects", {creature_value});
    ASSERT_TRUE(apply_result.ok()) << apply_result.error_message;
    ASSERT_EQ(apply_result.value.data.ival, 1);

    nw::toolset::ObjectDetailsSnapshot after;
    nw::toolset::build_creature_sheet(runtime, creature->handle(), after);
    ASSERT_EQ(after.status, nw::toolset::ObjectDetailsStatus::ready)
        << after.diagnostic;
    EXPECT_EQ(details_integer_value(after, "Strength"), strength_before + 2);
    EXPECT_EQ(details_integer_value(after, "Armor Class"), armor_class_before + 2);
    EXPECT_EQ(details_integer_value(after, "Fortitude"), fortitude_before + 2);
    EXPECT_EQ(details_integer_value(after, "Hide"), hide_before + 2);

    const auto* hit_points_after_row = find_details_value(after, "Hit Points");
    ASSERT_NE(hit_points_after_row, nullptr);
    const std::string hit_points_after{after.text_view(hit_points_after_row->value)};
    const auto after_separator = hit_points_after.find('/');
    ASSERT_NE(after_separator, std::string::npos);
    EXPECT_EQ(std::stoi(hit_points_after), current_hit_points_before + 5);
    EXPECT_EQ(std::stoi(hit_points_after.substr(after_separator + 1)),
        maximum_hit_points_before + 5);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(ClientSmallsPropertyTree, ComposesCreatureSheetNameFromFirstAndLastName)
{
    auto& runtime = nw::kernel::runtime();
    const auto verify_name = [&](std::string_view path, std::string_view expected) {
        auto* creature = nw::kernel::objects().load_file<nw::Creature>(path);
        ASSERT_NE(creature, nullptr);
        runtime.init_object_propsets(creature->handle());

        nw::toolset::ObjectDetailsSnapshot sheet;
        nw::toolset::build_creature_sheet(runtime, creature->handle(), sheet);
        ASSERT_EQ(sheet.status, nw::toolset::ObjectDetailsStatus::ready)
            << sheet.diagnostic;
        const auto* name = find_details_value(sheet, "Name");
        ASSERT_NE(name, nullptr);
        EXPECT_EQ(sheet.text_view(name->value), expected);

        const nw::ObjectInspectionSelection selection{creature->handle(), nw::ObjectInspectionSurface::creature_sheet};
        nw::ObjectInspection inspection;
        std::string error;
        ASSERT_TRUE(runtime.profile_object_inspections(std::span{&selection, 1}, std::span{&inspection, 1}, error)) << error;
        nw::toolset::ObjectDetailsSnapshot remote;
        ASSERT_TRUE(nw::toolset::build_inspection_details(std::span{&inspection, 1}, std::span{&remote, 1}, error)) << error;
        ASSERT_EQ(remote.rows.size(), sheet.rows.size());
        for (size_t i = 0; i < sheet.rows.size(); ++i) {
            EXPECT_EQ(remote.text_view(remote.rows[i].label), sheet.text_view(sheet.rows[i].label));
            EXPECT_EQ(remote.text_view(remote.rows[i].value), sheet.text_view(sheet.rows[i].value));
        }

        nw::kernel::objects().destroy(creature->handle());
    };

    verify_name("test_data/user/development/pl_agent_001.utc", "Agent");
    verify_name("test_data/user/development/drorry.utc", "Drorry Tildspeas");
}

TEST_F(ClientSmallsPropertyTree, BuildsDetailsForEveryPlacedObjectType)
{
    auto& runtime = nw::kernel::runtime();
    const auto verify_object = [&](auto* object, std::string_view label) {
        SCOPED_TRACE(label);
        ASSERT_NE(object, nullptr);
        runtime.init_object_propsets(object->handle());
        nw::toolset::ObjectDetailsSnapshot snapshot;
        nw::toolset::build_object_details(runtime, object->handle(), snapshot);
        EXPECT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
            << snapshot.diagnostic;
        EXPECT_FALSE(snapshot.rows.empty());
        EXPECT_LE(snapshot.rows.size(), 128);
        nw::kernel::objects().destroy(object->handle());
    };

    verify_object(make_creature(), "Creature");
    verify_object(nw::kernel::objects().make<nw::Door>(), "Door");
    verify_object(nw::kernel::objects().make<nw::Encounter>(), "Encounter");
    verify_object(make_item(), "Item");
    verify_object(nw::kernel::objects().make<nw::Placeable>(), "Placeable");
    verify_object(nw::kernel::objects().make<nw::Sound>(), "Sound");
    verify_object(nw::kernel::objects().make<nw::Store>(), "Store");
    verify_object(nw::kernel::objects().make<nw::Trigger>(), "Trigger");
    verify_object(nw::kernel::objects().make<nw::Waypoint>(), "Waypoint");
}

TEST_F(ClientSmallsPropertyTree, PreparesExplicitBooleanDetailsForEverySupportedObjectType)
{
    auto& runtime = nw::kernel::runtime();
    const auto verify_object = [&](auto* object, size_t expected_boolean_count, std::string_view label) {
        SCOPED_TRACE(label);
        ASSERT_NE(object, nullptr);
        runtime.init_object_propsets(object->handle());

        nw::toolset::ObjectDetailsSnapshot snapshot;
        nw::toolset::build_object_details(runtime, object->handle(), snapshot);
        ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
            << snapshot.diagnostic;

        size_t boolean_count = 0;
        for (size_t index = 0; index < snapshot.rows.size(); ++index) {
            const auto& row = snapshot.rows[index];
            if (row.editor != nw::toolset::ObjectDetailsEditorKind::boolean) {
                continue;
            }
            ++boolean_count;
            ASSERT_EQ(row.kind, nw::toolset::ObjectDetailsRowKind::value);
            ASSERT_NE(row.propset_type, nw::smalls::invalid_type_id);
            ASSERT_NE(row.field_index, UINT32_MAX);
            ASSERT_TRUE(row.edit_value == 0 || row.edit_value == 1);

            std::string diagnostic;
            const auto edit = nw::toolset::prepare_object_details_boolean_edit(
                runtime,
                object->handle(),
                static_cast<uint32_t>(index),
                row.edit_value,
                row.edit_value == 0,
                diagnostic);
            ASSERT_TRUE(edit) << diagnostic;
            EXPECT_EQ(edit->object, object->handle());
            EXPECT_EQ(edit->propset_type, row.propset_type);
            EXPECT_EQ(edit->field_index, row.field_index);
            EXPECT_EQ(edit->before, row.edit_value);
            EXPECT_EQ(edit->after, 1 - row.edit_value);
            EXPECT_FALSE(edit->label.empty());
        }
        EXPECT_EQ(boolean_count, expected_boolean_count);

        const auto read_only = std::ranges::find(snapshot.rows,
            nw::toolset::ObjectDetailsEditorKind::read_only,
            &nw::toolset::ObjectDetailsRow::editor);
        ASSERT_NE(read_only, snapshot.rows.end());
        std::string diagnostic;
        EXPECT_FALSE(nw::toolset::prepare_object_details_boolean_edit(
            runtime,
            object->handle(),
            static_cast<uint32_t>(read_only - snapshot.rows.begin()),
            0,
            true,
            diagnostic));
        EXPECT_FALSE(diagnostic.empty());

        nw::kernel::objects().destroy(object->handle());
    };

    verify_object(make_creature(), 6, "Creature");
    verify_object(nw::kernel::objects().make<nw::Door>(), 10, "Door");
    verify_object(nw::kernel::objects().make<nw::Encounter>(), 3, "Encounter");
    verify_object(make_item(), 5, "Item"); // Includes Drop on NPC death.
    verify_object(nw::kernel::objects().make<nw::Placeable>(), 13, "Placeable");
    verify_object(nw::kernel::objects().make<nw::Sound>(), 4, "Sound");
    verify_object(nw::kernel::objects().make<nw::Store>(), 1, "Store");
    verify_object(nw::kernel::objects().make<nw::Trigger>(), 4, "Trigger");
    verify_object(nw::kernel::objects().make<nw::Waypoint>(), 2, "Waypoint");
}

TEST_F(ClientSmallsPropertyTree, SoundDetailsUseOneExclusivePlacementMode)
{
    auto& runtime = nw::kernel::runtime();
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    runtime.init_object_propsets(sound->handle());

    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, sound->handle(), snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
        << snapshot.diagnostic;

    const auto* playback = find_details_value(snapshot, "Random Playback");
    const auto* placement = find_details_value(snapshot, "Placement");
    ASSERT_NE(playback, nullptr);
    ASSERT_NE(placement, nullptr);
    EXPECT_EQ(playback->editor,
        nw::toolset::ObjectDetailsEditorKind::boolean);
    EXPECT_EQ(placement->editor,
        nw::toolset::ObjectDetailsEditorKind::sound_position);
    EXPECT_EQ(snapshot.text_view(placement->value), "Everywhere");
    EXPECT_EQ(placement->edit_value, 0);
    EXPECT_EQ(placement->edit_min, 0);
    EXPECT_EQ(placement->edit_max, 2);

    const auto propset_type = runtime.type_id(
        "nwn1.propsets.SoundState", false);
    const auto propset = runtime.find_propset_ref(
        propset_type, sound->handle());
    ASSERT_TRUE(write_fixed_int_field(
        runtime, propset, "positional", 0, 1));
    ASSERT_TRUE(write_fixed_int_field(
        runtime, propset, "random_position", 0, 0));
    nw::toolset::build_object_details(
        runtime, sound->handle(), snapshot);
    placement = find_details_value(snapshot, "Placement");
    ASSERT_NE(placement, nullptr);
    EXPECT_EQ(snapshot.text_view(placement->value), "Positional");
    EXPECT_EQ(placement->edit_value, 1);

    ASSERT_TRUE(write_fixed_int_field(
        runtime, propset, "random_position", 0, 1));
    nw::toolset::build_object_details(
        runtime, sound->handle(), snapshot);
    placement = find_details_value(snapshot, "Placement");
    ASSERT_NE(placement, nullptr);
    EXPECT_EQ(snapshot.text_view(placement->value), "Random Position");
    EXPECT_EQ(placement->edit_value, 2);

    std::string diagnostic;
    const auto edit
        = nw::toolset::prepare_object_details_sound_position_edit(
            runtime,
            sound->handle(),
            static_cast<uint32_t>(placement - snapshot.rows.data()),
            2,
            0,
            diagnostic);
    ASSERT_TRUE(edit) << diagnostic;
    EXPECT_EQ(edit->positional_before, 1);
    EXPECT_EQ(edit->positional_after, 0);
    EXPECT_EQ(edit->random_position_before, 1);
    EXPECT_EQ(edit->random_position_after, 0);

    nw::kernel::objects().destroy(sound->handle());
}

TEST_F(ClientSmallsPropertyTree, SoundVolumeUsesProjectedSliderScale)
{
    auto& runtime = nw::kernel::runtime();
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    runtime.init_object_propsets(sound->handle());

    const auto propset_type = runtime.type_id(
        "nwn1.propsets.SoundState", false);
    const auto propset = runtime.find_propset_ref(
        propset_type, sound->handle());
    ASSERT_TRUE(write_fixed_int_field(
        runtime, propset, "volume", 0, 63));

    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, sound->handle(), snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
        << snapshot.diagnostic;
    const auto* volume = find_details_value(snapshot, "Volume");
    ASSERT_NE(volume, nullptr);
    EXPECT_EQ(volume->editor,
        nw::toolset::ObjectDetailsEditorKind::sound_volume);
    EXPECT_EQ(volume->edit_value, 63);
    EXPECT_EQ(volume->edit_min, 0);
    EXPECT_EQ(volume->edit_max, 127);

    EXPECT_EQ(nw::toolset::sound_volume_editor_value(0), 0);
    EXPECT_EQ(nw::toolset::sound_volume_editor_value(63), 5);
    EXPECT_EQ(nw::toolset::sound_volume_editor_value(127), 10);
    EXPECT_FALSE(nw::toolset::sound_volume_editor_value(128));
    EXPECT_EQ(nw::toolset::sound_volume_storage_value(0), 0);
    EXPECT_EQ(nw::toolset::sound_volume_storage_value(5), 64);
    EXPECT_EQ(nw::toolset::sound_volume_storage_value(10), 127);
    EXPECT_FALSE(nw::toolset::sound_volume_storage_value(11));

    std::string diagnostic;
    const auto edit = nw::toolset::prepare_object_details_integer_edit(
        runtime,
        sound->handle(),
        static_cast<uint32_t>(volume - snapshot.rows.data()),
        volume->edit_value,
        *nw::toolset::sound_volume_storage_value(7),
        diagnostic);
    ASSERT_TRUE(edit) << diagnostic;
    EXPECT_EQ(edit->before, 63);
    EXPECT_EQ(edit->after, 89);

    nw::kernel::objects().destroy(sound->handle());
}

TEST_F(ClientSmallsPropertyTree, PreparesExplicitRangedIntegerDetails)
{
    auto& runtime = nw::kernel::runtime();
    struct ExpectedIntegerRange {
        int32_t minimum;
        int32_t maximum;
        size_t count;
    };
    const auto verify_object = [&](auto* object,
                                   std::initializer_list<ExpectedIntegerRange> expected_ranges,
                                   std::string_view label) {
        SCOPED_TRACE(label);
        ASSERT_NE(object, nullptr);
        runtime.init_object_propsets(object->handle());

        nw::toolset::ObjectDetailsSnapshot snapshot;
        nw::toolset::build_object_details(runtime, object->handle(), snapshot);
        ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
            << snapshot.diagnostic;

        size_t integer_count = 0;
        for (size_t index = 0; index < snapshot.rows.size(); ++index) {
            const auto& row = snapshot.rows[index];
            if (row.editor != nw::toolset::ObjectDetailsEditorKind::integer) {
                continue;
            }
            ++integer_count;
            const auto expected_range = std::ranges::find_if(
                expected_ranges, [&](const auto& expected) {
                    return row.edit_min == expected.minimum
                        && row.edit_max == expected.maximum;
                });
            ASSERT_NE(expected_range, expected_ranges.end());
            ASSERT_GE(row.edit_value, row.edit_min);
            ASSERT_LE(row.edit_value, row.edit_max);

            std::string diagnostic;
            const int32_t endpoint = row.edit_value == row.edit_max
                ? row.edit_min
                : row.edit_max;
            const auto edit = nw::toolset::prepare_object_details_integer_edit(
                runtime,
                object->handle(),
                static_cast<uint32_t>(index),
                row.edit_value,
                endpoint,
                diagnostic);
            ASSERT_TRUE(edit) << diagnostic;
            EXPECT_EQ(edit->before, row.edit_value);
            EXPECT_EQ(edit->after, endpoint);
            EXPECT_EQ(edit->element_index, row.element_index);

            EXPECT_FALSE(nw::toolset::prepare_object_details_integer_edit(
                runtime,
                object->handle(),
                static_cast<uint32_t>(index),
                row.edit_value,
                row.edit_max == INT32_MAX ? row.edit_min - 1 : row.edit_max + 1,
                diagnostic));
            EXPECT_FALSE(diagnostic.empty());

            const int32_t stale_expected = row.edit_value == row.edit_min
                ? row.edit_max
                : row.edit_min;
            EXPECT_FALSE(nw::toolset::prepare_object_details_integer_edit(
                runtime,
                object->handle(),
                static_cast<uint32_t>(index),
                stale_expected,
                endpoint,
                diagnostic));
            EXPECT_FALSE(diagnostic.empty());
        }
        size_t expected_integer_count = 0;
        for (const auto& expected : expected_ranges) {
            expected_integer_count += expected.count;
            const auto observed = std::ranges::count_if(snapshot.rows, [&](const auto& row) {
                return row.editor == nw::toolset::ObjectDetailsEditorKind::integer
                    && row.edit_min == expected.minimum
                    && row.edit_max == expected.maximum;
            });
            EXPECT_EQ(observed, expected.count);
        }
        EXPECT_EQ(integer_count, expected_integer_count);
        nw::kernel::objects().destroy(object->handle());
    };

    verify_object(nw::kernel::objects().make<nw::Door>(),
        {{0, 250, 7}, {0, 255, 3}, {0, 32767, 1}, {-32768, 32767, 1}, {0, 65535, 3}}, "Door");
    verify_object(nw::kernel::objects().make<nw::Placeable>(),
        {{0, 250, 7}, {0, 255, 4}, {0, 32767, 1}, {-32768, 32767, 1}, {0, 65535, 2}}, "Placeable");
    verify_object(nw::kernel::objects().make<nw::Sound>(),
        {{0, 127, 1}, {0, 255, 1}, {0, 16777215, 1}, {0, INT32_MAX, 2}}, "Sound");
    verify_object(nw::kernel::objects().make<nw::Trigger>(),
        {{0, 250, 2}, {0, 255, 2}, {0, 65535, 3}}, "Trigger");
    verify_object(make_creature(),
        {{0, 255, 9}, {0, 100, 2}, {-128, 127, 1}, {-100, 100, 1}, {0, 32767, 1},
            {-32768, 32767, 4}, {0, 65535, 2}, {0, INT32_MAX, 2}},
        "Creature");
    verify_object(
        nw::kernel::objects().load_file<nw::Creature>(
            "test_data/user/development/pl_agent_001.utc"),
        {{0, 255, 37}, {0, 100, 2}, {-128, 127, 1}, {-100, 100, 1}, {0, 32767, 1},
            {-32768, 32767, 4}, {0, 65535, 2}, {0, INT32_MAX, 2}},
        "Loaded Creature");
    verify_object(nw::kernel::objects().make<nw::Encounter>(),
        {{0, 255, 1}, {0, 65535, 1}, {0, INT32_MAX, 4}, {-1, INT32_MAX, 1}}, "Encounter");
    verify_object(make_item(), {{1, 65535, 1}, {0, 255, 1}, {0, INT32_MAX, 1}}, "Item");
    verify_object(nw::kernel::objects().make<nw::Store>(),
        {{0, 1000, 3}, {-1, INT32_MAX, 3}}, "Store");
    verify_object(nw::kernel::objects().make<nw::Waypoint>(), {{0, 255, 1}}, "Waypoint");
}

TEST_F(ClientSmallsPropertyTree, RejectsIntegerDetailsValuesOutsidePolicyRange)
{
    auto& runtime = nw::kernel::runtime();
    auto* door = nw::kernel::objects().make<nw::Door>();
    ASSERT_NE(door, nullptr);
    runtime.init_object_propsets(door->handle());

    const auto propset_type = runtime.type_id("nwn1.propsets.DoorState", false);
    const auto propset = runtime.find_propset_ref(propset_type, door->handle());
    const auto* definition = runtime.get_struct_def(propset_type);
    ASSERT_NE(definition, nullptr);
    const uint32_t field_index = definition->field_index("lock_dc");
    ASSERT_NE(field_index, UINT32_MAX);
    ASSERT_TRUE(runtime.write_struct_value_field(
        propset, definition, field_index, nw::smalls::Value::make_int(251)));

    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, door->handle(), snapshot);
    EXPECT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::invalid_data);
    EXPECT_TRUE(snapshot.rows.empty());
    EXPECT_FALSE(snapshot.diagnostic.empty());

    nw::kernel::objects().destroy(door->handle());
}

TEST_F(ClientSmallsPropertyTree, RejectsUninitializedItemStack)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    auto& runtime = nw::kernel::runtime();
    runtime.init_object_propsets(item->handle());
    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, item->handle(), snapshot);
    EXPECT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::invalid_data);
    EXPECT_TRUE(snapshot.rows.empty());
    EXPECT_FALSE(snapshot.diagnostic.empty());
    nw::kernel::objects().destroy(item->handle());
}

TEST_F(ClientSmallsPropertyTree, RejectsNonCanonicalBooleanDetailsValues)
{
    auto& runtime = nw::kernel::runtime();
    auto* door = nw::kernel::objects().make<nw::Door>();
    ASSERT_NE(door, nullptr);
    runtime.init_object_propsets(door->handle());

    const auto propset_type = runtime.type_id("nwn1.propsets.DoorState", false);
    const auto propset = runtime.find_propset_ref(propset_type, door->handle());
    const auto* definition = runtime.get_struct_def(propset_type);
    ASSERT_NE(definition, nullptr);
    const uint32_t field_index = definition->field_index("plot");
    ASSERT_NE(field_index, UINT32_MAX);
    ASSERT_TRUE(runtime.write_struct_value_field(
        propset, definition, field_index, nw::smalls::Value::make_int(2)));

    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, door->handle(), snapshot);
    EXPECT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::invalid_data);
    EXPECT_TRUE(snapshot.rows.empty());
    EXPECT_FALSE(snapshot.diagnostic.empty());

    nw::kernel::objects().destroy(door->handle());
}

TEST_F(ClientSmallsPropertyTree, BuildsModuleDetailsFromScalarNativeReads)
{
    auto* module = nw::kernel::objects().make<nw::Module>();
    ASSERT_NE(module, nullptr);
    module->name.add(nw::LanguageID::english, "Test Module");
    module->description.add(nw::LanguageID::english, "Module description");
    module->tag = nw::kernel::strings().intern("test_module");
    module->comment = "Module comment";
    module->min_game_version = "1.69";
    module->tlk = "custom";
    module->entry_area = nw::Resref{"start"};
    module->scripts.on_start = nw::Resref{"mod_start"};
    module->start_year = 1372;
    module->dawn_hour = 6;
    module->is_save_game = true;
    module->haks.push_back("first_hak");
    module->areas = nw::Vector<nw::Resref>{};
    auto& areas = module->areas.as<nw::Vector<nw::Resref>>();
    areas.push_back(nw::Resref{"start"});
    areas.push_back(nw::Resref{"second"});

    auto& runtime = nw::kernel::runtime();
    nw::toolset::ObjectDetailsSnapshot snapshot;
    nw::toolset::build_object_details(runtime, module->handle(), snapshot);
    ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
        << snapshot.diagnostic;

    const auto value_for = [&](std::string_view label) -> std::string_view {
        const auto row = std::ranges::find_if(snapshot.rows, [&](const auto& candidate) {
            return candidate.kind == nw::toolset::ObjectDetailsRowKind::value
                && snapshot.text_view(candidate.label) == label;
        });
        return row == snapshot.rows.end() ? std::string_view{}
                                          : snapshot.text_view(row->value);
    };
    EXPECT_EQ(value_for("Name"), "Test Module");
    EXPECT_EQ(value_for("Areas"), "2");
    EXPECT_TRUE(value_for("HAKs").empty());
    EXPECT_TRUE(value_for("HAK 1").empty());
    EXPECT_EQ(value_for("Area"), "start");
    EXPECT_EQ(value_for("On Start"), "mod_start");
    EXPECT_EQ(value_for("Save Game"), "Yes");
    EXPECT_EQ(value_for("Description"), "Module description");
    EXPECT_TRUE(value_for("Comments").empty());
    EXPECT_TRUE(snapshot.comment.present);
    EXPECT_FALSE(snapshot.comment.editable);
    EXPECT_EQ(snapshot.text_view(snapshot.comment.value), "Module comment");

    auto* gc = runtime.gc();
    ASSERT_NE(gc, nullptr);
    const auto original_gc_config = gc->config();
    auto stress_gc_config = original_gc_config;
    stress_gc_config.incremental_work_budget = 1;
    gc->set_config(stress_gc_config);
    gc->start_major_gc();
    nw::toolset::build_object_details(runtime, module->handle(), snapshot);
    if (gc->is_marking()) {
        gc->finish_major_gc();
    }
    gc->set_config(original_gc_config);
    ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
        << snapshot.diagnostic;

    for (size_t i = 0; i < 8; ++i) {
        gc->collect_major();
        nw::toolset::build_object_details(runtime, module->handle(), snapshot);
        ASSERT_EQ(snapshot.status, nw::toolset::ObjectDetailsStatus::ready)
            << snapshot.diagnostic;
    }

    nw::kernel::objects().destroy(module->handle());
}

TEST_F(ClientSmallsPropertyTree, RejectsInvalidPropertyFieldGroupRanges)
{
    auto* creature = make_creature();
    ASSERT_NE(creature, nullptr);
    auto& runtime = nw::kernel::runtime();
    const std::array groups{
        nw::toolset::PropertyFieldGroup{
            .root_propset_type = runtime.type_id(
                "nwn1.propsets.CreatureDescriptor", false),
            .first_field = 20,
            .field_count = 2,
            .name = {0, 7},
        },
    };

    nw::toolset::PropertyTreeSnapshot snapshot;
    nw::toolset::PropertyTreeExpansionState expansion;
    nw::toolset::build_property_rows(runtime,
        creature->handle(),
        expansion,
        {.field_groups = groups, .field_group_text = "Scripts"},
        snapshot);
    EXPECT_EQ(snapshot.status, nw::toolset::PropertyTreeStatus::invalid_options);
    EXPECT_TRUE(snapshot.rows.empty());
    EXPECT_FALSE(snapshot.diagnostic.empty());

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(ClientSmallsPropertyTree, RebuildReadsMutatedLivePropset)
{
    auto* creature = make_creature();
    ASSERT_NE(creature, nullptr);
    auto& runtime = nw::kernel::runtime();

    const auto appearance_type = runtime.type_id("nwn1.propsets.CreatureAppearance", false);
    const auto appearance = runtime.find_propset_ref(appearance_type, creature->handle());
    const auto* definition = runtime.get_struct_def(appearance_type);
    ASSERT_NE(definition, nullptr);
    const uint32_t field_index = definition->field_index("appearance");
    ASSERT_NE(field_index, UINT32_MAX);
    ASSERT_TRUE(runtime.write_struct_value_field(
        appearance, definition, field_index, nw::smalls::Value::make_int(42)));

    nw::toolset::PropertyTreeSnapshot snapshot;
    nw::toolset::PropertyTreeExpansionState expansion;
    nw::toolset::build_property_rows(runtime, creature->handle(), expansion, {}, snapshot);

    const auto found = std::find_if(snapshot.rows.begin(), snapshot.rows.end(), [&](const auto& row) {
        return row.root_propset_type == appearance_type
            && snapshot.text_view(row.name) == "appearance";
    });
    ASSERT_NE(found, snapshot.rows.end());
    EXPECT_EQ(snapshot.text_view(found->value), "42");
    EXPECT_EQ(found->value_kind, nw::toolset::PropertyValueKind::integer);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(ClientSmallsPropertyTree, ExcludesRequestedRootPropsets)
{
    auto* creature = make_creature();
    ASSERT_NE(creature, nullptr);
    auto& runtime = nw::kernel::runtime();
    const std::array excluded_root_propsets{
        runtime.type_id("nwn1.propsets.CreatureAppearance", false),
    };

    nw::toolset::PropertyTreeSnapshot snapshot;
    nw::toolset::PropertyTreeExpansionState expansion;
    nw::toolset::build_property_rows(runtime,
        creature->handle(),
        expansion,
        {.excluded_root_propsets = excluded_root_propsets},
        snapshot);

    EXPECT_EQ(snapshot.status, nw::toolset::PropertyTreeStatus::ready);
    EXPECT_EQ(snapshot.registered_propset_count, 8);
    EXPECT_EQ(snapshot.persistent_propset_count, 5);
    EXPECT_TRUE(std::none_of(snapshot.rows.begin(), snapshot.rows.end(), [&](const auto& row) {
        return row.root_propset_type == excluded_root_propsets.front();
    }));

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(ClientSmallsPropertyTree, ExpandsFixedArrayByExactFieldPath)
{
    auto* creature = make_creature();
    ASSERT_NE(creature, nullptr);
    auto& runtime = nw::kernel::runtime();

    nw::toolset::PropertyTreeSnapshot collapsed;
    nw::toolset::PropertyTreeExpansionState expansion;
    nw::toolset::build_property_rows(runtime, creature->handle(), expansion, {}, collapsed);
    const auto stats_type = runtime.type_id("nwn1.propsets.CreatureStats", false);
    const auto found = std::find_if(collapsed.rows.begin(), collapsed.rows.end(), [&](const auto& row) {
        return row.root_propset_type == stats_type
            && collapsed.text_view(row.name) == "abilities";
    });
    ASSERT_NE(found, collapsed.rows.end());
    EXPECT_FALSE(nw::toolset::has_property_flag(
        found->flags, nw::toolset::PropertyNodeFlags::expanded));

    expansion.toggle(found->root_propset_type, collapsed.path(*found), false);
    nw::toolset::PropertyTreeSnapshot expanded;
    nw::toolset::build_property_rows(runtime, creature->handle(), expansion, {}, expanded);
    const auto expanded_field = std::find_if(expanded.rows.begin(), expanded.rows.end(), [&](const auto& row) {
        return row.root_propset_type == stats_type
            && expanded.text_view(row.name) == "abilities";
    });
    ASSERT_NE(expanded_field, expanded.rows.end());
    EXPECT_TRUE(nw::toolset::has_property_flag(
        expanded_field->flags, nw::toolset::PropertyNodeFlags::expanded));
    EXPECT_EQ(expanded_field->direct_child_count, 6);
    EXPECT_EQ(expanded_field->subtree_end - static_cast<uint32_t>(expanded_field - expanded.rows.begin()), 7);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(ClientSmallsPropertyTree, RejectsInvalidObjectAndInvalidLimits)
{
    nw::toolset::ObjectDetailsSnapshot details;
    nw::toolset::build_object_details(
        nw::kernel::runtime(), nw::ObjectHandle{}, details);
    EXPECT_EQ(details.status, nw::toolset::ObjectDetailsStatus::invalid_object);
    EXPECT_TRUE(details.rows.empty());
    EXPECT_FALSE(details.diagnostic.empty());

    nw::toolset::PropertyTreeExpansionState expansion;
    nw::toolset::PropertyTreeSnapshot snapshot;
    nw::toolset::build_property_rows(
        nw::kernel::runtime(), nw::ObjectHandle{}, expansion, {}, snapshot);
    EXPECT_EQ(snapshot.status, nw::toolset::PropertyTreeStatus::invalid_object);
    EXPECT_TRUE(snapshot.rows.empty());
    EXPECT_FALSE(snapshot.diagnostic.empty());

    auto* creature = make_creature();
    ASSERT_NE(creature, nullptr);
    nw::toolset::build_property_rows(nw::kernel::runtime(), creature->handle(), expansion,
        {.max_rows = 0, .max_depth = 32}, snapshot);
    EXPECT_EQ(snapshot.status, nw::toolset::PropertyTreeStatus::invalid_options);
    EXPECT_TRUE(snapshot.rows.empty());

    nw::toolset::build_property_rows(nw::kernel::runtime(), creature->handle(), expansion,
        {.max_rows = 8, .max_depth = UINT16_MAX}, snapshot);
    EXPECT_EQ(snapshot.status, nw::toolset::PropertyTreeStatus::invalid_options);
    EXPECT_TRUE(snapshot.rows.empty());

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(ClientSmallsPropertyTree, MaterializationLimitProducesBoundedVisibleRow)
{
    auto* creature = make_creature();
    ASSERT_NE(creature, nullptr);

    nw::toolset::PropertyTreeExpansionState expansion;
    nw::toolset::PropertyTreeSnapshot snapshot;
    nw::toolset::build_property_rows(nw::kernel::runtime(), creature->handle(), expansion,
        {.max_rows = 8, .max_depth = 32}, snapshot);

    ASSERT_EQ(snapshot.rows.size(), 8);
    EXPECT_TRUE(snapshot.truncated);
    EXPECT_EQ(snapshot.rows.back().node_kind, nw::toolset::PropertyNodeKind::limit);
    EXPECT_TRUE(nw::toolset::has_property_flag(
        snapshot.rows.back().flags, nw::toolset::PropertyNodeFlags::truncated));
    EXPECT_EQ(snapshot.text_view(snapshot.rows.back().value), "Row materialization limit reached");

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(ClientSmallsPropertyTree, DisplaysItemEncounterAndTriggerPropsets)
{
    auto& runtime = nw::kernel::runtime();
    nw::toolset::PropertyTreeExpansionState expansion;

    const auto verify_object = [&](auto* object, std::string_view expected_root) {
        ASSERT_NE(object, nullptr);
        runtime.init_object_propsets(object->handle());
        nw::toolset::PropertyTreeSnapshot snapshot;
        nw::toolset::build_property_rows(runtime, object->handle(), expansion, {}, snapshot);
        EXPECT_EQ(snapshot.status, nw::toolset::PropertyTreeStatus::ready);
        EXPECT_GT(snapshot.persistent_propset_count, 0);
        EXPECT_FALSE(snapshot.rows.empty());
        const bool found = std::any_of(snapshot.rows.begin(), snapshot.rows.end(), [&](const auto& row) {
            return row.node_kind == nw::toolset::PropertyNodeKind::propset
                && snapshot.text_view(row.name) == expected_root;
        });
        EXPECT_TRUE(found) << expected_root;
        nw::kernel::objects().destroy(object->handle());
    };

    verify_object(make_item(), "ItemStats");
    verify_object(nw::kernel::objects().make<nw::Encounter>(), "EncounterState");
    verify_object(nw::kernel::objects().make<nw::Trigger>(), "TriggerState");
}

TEST_F(ClientSmallsPropertyTree, ProfileInspectionsMatchLocalDetailsWithoutNativeClientReplicas)
{
    using namespace nw;
    using namespace nw::toolset;
    auto& runtime = kernel::runtime();
    std::vector<ObjectHandle> handles;
    const auto add = [&](auto* object) {
        runtime.init_object_propsets(object->handle());
        handles.push_back(object->handle());
    };
    add(make_creature());
    add(kernel::objects().make<Area>());
    add(kernel::objects().make<Module>());
    add(kernel::objects().make<Door>());
    add(kernel::objects().make<Encounter>());
    add(make_item());
    add(kernel::objects().make<Placeable>());
    add(kernel::objects().make<Sound>());
    add(kernel::objects().make<Store>());
    add(kernel::objects().make<Trigger>());
    add(kernel::objects().make<Waypoint>());
    std::vector<ObjectInspectionSelection> selections;
    std::vector<ObjectDetailsSnapshot> local(handles.size() + 1);
    for (size_t i = 0; i < handles.size(); ++i) {
        selections.push_back({handles[i]});
        build_object_details(runtime, handles[i], local[i]);
        ASSERT_EQ(local[i].status, ObjectDetailsStatus::ready) << local[i].diagnostic;
    }
    selections.push_back({handles.front(), ObjectInspectionSurface::creature_sheet});
    build_creature_sheet(runtime, handles.front(), local.back());
    ASSERT_EQ(local.back().status, ObjectDetailsStatus::ready) << local.back().diagnostic;
    std::vector<ObjectInspection> inspections(selections.size());
    std::string error;
    const auto object_count = kernel::objects().object_count();
    ASSERT_TRUE(runtime.profile_object_inspections(selections, inspections, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), object_count);
    for (auto object : handles) {
        kernel::objects().destroy(object);
    }
    runtime.gc()->collect_major();
    // Destroyed native sources cannot supply a client presentation by accident.
    std::vector<ObjectDetailsSnapshot> remote(selections.size());
    ASSERT_TRUE(build_inspection_details(inspections, remote, error)) << error;
    for (size_t i = 0; i < remote.size(); ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(remote[i].object, selections[i].object);
        EXPECT_TRUE(remote[i].external);
        EXPECT_FALSE(local[i].external);
        const size_t comment_rows = local[i].comment.present ? 2u : 0u;
        ASSERT_EQ(remote[i].rows.size(), local[i].rows.size() + comment_rows);
        RecordProperty("inspection_rows_" + std::to_string(i), static_cast<int>(remote[i].rows.size()));
        for (size_t j = 0; j < local[i].rows.size(); ++j) {
            const auto& row = remote[i].rows[j];
            const auto& expected = local[i].rows[j];
            EXPECT_EQ(row.kind, expected.kind);
            EXPECT_EQ(remote[i].text_view(row.label), local[i].text_view(expected.label));
            EXPECT_EQ(remote[i].text_view(row.value), local[i].text_view(expected.value));
            EXPECT_EQ(row.editor, ObjectDetailsEditorKind::read_only);
            EXPECT_EQ(row.propset_type, smalls::TypeID{});
            EXPECT_EQ(row.field_index, UINT32_MAX);
            EXPECT_EQ(row.element_index, -1);
            EXPECT_EQ(row.locstring_storage, ObjectTextStorage::none);
        }
        if (local[i].comment.present) {
            const auto& section = remote[i].rows[local[i].rows.size()];
            const auto& value = remote[i].rows[local[i].rows.size() + 1];
            EXPECT_EQ(section.kind, ObjectDetailsRowKind::section);
            EXPECT_EQ(remote[i].text_view(section.label), local[i].text_view(local[i].comment.label));
            EXPECT_EQ(value.kind, ObjectDetailsRowKind::value);
            EXPECT_EQ(remote[i].text_view(value.label), local[i].text_view(local[i].comment.label));
            EXPECT_EQ(remote[i].text_view(value.value), local[i].text_view(local[i].comment.value));
        }
    }
}

TEST_F(ClientSmallsPropertyTree, InspectionAdapterRejectsMalformedBatchesAtomically)
{
    using namespace nw;
    using namespace nw::toolset;
    auto* collision = make_creature();
    ASSERT_NE(collision, nullptr);
    std::vector<ObjectInspection> input(2);
    input[0].selection.object = collision->handle();
    input[0].rows = {{"Server group", "Server label", "Server value"}};
    input[1].selection.object.id = static_cast<ObjectID>(123456);
    input[1].selection.object.type = ObjectType::item;
    input[1].selection.object.version = 3;
    input[1].rows = {{"Second", "Label", "Value"}};
    std::vector<ObjectDetailsSnapshot> output(2);
    std::string error;
    ASSERT_TRUE(build_inspection_details(input, output, error)) << error;
    EXPECT_EQ(output[0].text_view(output[0].rows[1].value), "Server value");
    const auto saved = output;
    const auto valid = input;
    const auto rejected = [&] {
        EXPECT_FALSE(build_inspection_details(input, output, error));
        EXPECT_FALSE(error.empty());
        for (size_t i = 0; i < output.size(); ++i) {
            EXPECT_EQ(output[i].object, saved[i].object);
            EXPECT_EQ(output[i].external, saved[i].external);
            EXPECT_EQ(output[i].text, saved[i].text);
            EXPECT_EQ(output[i].rows.size(), saved[i].rows.size());
        }
        input = valid;
    };
    input[1].rows[0].value = std::string(1, char(0xff));
    rejected();
    input[1].rows[0].value = std::string("a\0b", 3);
    rejected();
    input[1].rows[0].value.resize(object_inspection_text_limit + 1, 'x');
    rejected();
    input[1].rows[0].label.clear();
    rejected();
    input[1].rows.resize(object_inspection_rows_limit, input[1].rows[0]);
    rejected();
    input[1].selection = input[0].selection;
    rejected();
    input[1].selection.surface = ObjectInspectionSurface::creature_sheet;
    rejected();
    input[1].selection.language = LanguageID::invalid;
    rejected();
    input[1].rows[0].value.reserve(object_inspection_bytes_limit);
    rejected();
    kernel::objects().destroy(collision->handle());
}

TEST_F(ClientSmallsPropertyTree, InspectionDetailsPreserveAuthoredLanguageAndTlkPrecedence)
{
    using namespace nw;
    using namespace nw::toolset;
    auto& rt = kernel::runtime();
    auto& strings = kernel::strings();
    auto* area = kernel::objects().make<Area>();
    auto* module = kernel::objects().make<Module>();
    auto* item = make_item();
    auto* creature = make_creature();
    rt.init_object_propsets(item->handle());
    area->name.add(LanguageID::english, "Area English");
    area->name.add(LanguageID::french, "Zone française");
    module->name.add(LanguageID::english, "Module English");
    module->name.add(LanguageID::french, "Module français");
    module->description.add(LanguageID::german, "Beschreibung");
    item->name.add(LanguageID::french, "Objet français");
    const auto set_text = [&](ObjectHandle object, std::string_view type_name, std::string_view field_name, TextRef ref) {
        const auto type = rt.type_id(type_name, false);
        const auto* definition = rt.get_struct_def(type);
        ASSERT_NE(definition, nullptr);
        const auto propset = rt.find_propset_ref(type, object);
        ASSERT_TRUE(rt.write_struct_value_field(propset, definition, definition->field_index(field_name),
            smalls::detail::make_value(&rt, ref)));
    };
    LocString authored;
    authored.add(LanguageID::french, "Description française");
    const auto description = strings.make_text_ref(authored);
    ASSERT_TRUE(strings.set_text_override(description, LanguageID::french, "Runtime description"));
    set_text(item->handle(), "nwn1.propsets.ItemDescriptor", "description", description);
    const auto first = strings.make_text_ref(authored);
    ASSERT_TRUE(strings.set_text_override(first, LanguageID::french, "Runtime name"));
    set_text(creature->handle(), "nwn1.propsets.CreatureDescriptor", "name_first", first);
    std::vector<ObjectInspectionSelection> input;
    for (auto object : {area->handle(), module->handle(), item->handle(), creature->handle()}) {
        input.push_back({object, ObjectInspectionSurface::details, LanguageID::french});
    }
    std::vector<ObjectInspection> output(input.size());
    std::vector<ObjectDetailsSnapshot> remote(input.size());
    std::string error;
    const auto verify = [&] {
        ASSERT_TRUE(rt.profile_object_inspections(input, output, error)) << error;
        ASSERT_TRUE(build_inspection_details(output, remote, error)) << error;
        for (size_t i = 0; i < input.size(); ++i) {
            ObjectDetailsSnapshot local;
            build_object_details(rt, input[i].object, local, input[i].language);
            ASSERT_EQ(local.status, ObjectDetailsStatus::ready) << local.diagnostic;
            const size_t comment_rows = local.comment.present ? 2u : 0u;
            ASSERT_EQ(local.rows.size() + comment_rows, remote[i].rows.size());
            for (size_t j = 0; j < local.rows.size(); ++j) {
                EXPECT_EQ(local.text_view(local.rows[j].value), remote[i].text_view(remote[i].rows[j].value));
            }
            if (local.comment.present) {
                EXPECT_EQ(local.text_view(local.comment.value), remote[i].text_view(remote[i].rows[local.rows.size() + 1].value));
            }
        }
    };
    verify();
    const auto value = [&](size_t index, std::string_view label) -> std::string_view {
        const auto* row = find_details_value(remote[index], label);
        return row ? remote[index].text_view(row->value) : std::string_view{};
    };
    EXPECT_EQ(value(0, "Name"), "Zone française");
    EXPECT_EQ(value(1, "Name"), "Module français");
    EXPECT_EQ(value(1, "Description"), "Beschreibung");
    EXPECT_EQ(value(2, "Name"), "Objet français");
    EXPECT_EQ(value(2, "Description"), "Description française");
    EXPECT_EQ(value(3, "First Name"), "Description française");
    strings.load_custom_tlk(nw::test::dedicated_dialog_tlk().value());
    module->name.set_strref(0x010003e8);
    verify();
    EXPECT_EQ(value(1, "Name"), "Module français");
    module->name.remove(LanguageID::french);
    module->name.remove(LanguageID::english);
    verify();
    EXPECT_EQ(value(1, "Name"), "Silence");
    EXPECT_EQ(strings.get(description, LanguageID::french), "Runtime description");
    EXPECT_EQ(strings.get(first, LanguageID::french), "Runtime name");
    strings.unload_custom_tlk();
    for (const auto& selection : input) {
        kernel::objects().destroy(selection.object);
    }
}
