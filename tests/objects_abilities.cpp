#include <bit>
#include <nlohmann/json.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectAbilityEdits.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/ObjectText.hpp>
#include <nw/profiles/nwn1/creature_ability_loadout.hpp>
#include <nw/profiles/nwn1/spellbook_migration.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

#include <array>
#include <limits>

namespace {
using namespace nw;
class ObjectAbilities : public ::testing::Test {
protected:
    std::array<ObjectHandle, 2> owners;
    std::string error;
    void SetUp() override
    {
        for (auto& owner : owners) {
            auto* object = kernel::objects().make<Item>();
            ASSERT_NE(object, nullptr);
            owner = object->handle();
        }
    }
    void TearDown() override
    {
        for (auto owner : owners) {
            kernel::objects().destroy(owner);
        }
    }
    auto& components() { return kernel::objects().components(); }
    uint64_t generation() { return kernel::services().generation(); }
    Vector<ObjectAbilityLoadoutEntry> values() { return {{7, 0, -1, 4, 0, UINT32_MAX}, {7, 0, 0, -1, 2, 1}, {9, 2, 3, 10, 0, 0}}; }
};

TEST_F(ObjectAbilities, LegacyGffSpellbooksStageProfileRowsAndPreserveMergeSemantics)
{
    GffBuilder builder{"UTC"};
    auto& classes = builder.top.add_list("ClassList");
    auto& first = classes.push_back(2);
    first.add_field("Class", int32_t{7});
    auto& known = first.add_list("KnownList0");
    known.push_back(3).add_field("Spell", uint16_t{4});
    known.push_back(3).add_field("Spell", uint16_t{4}); // legacy deduplication
    known.push_back(3);                                 // missing spell ignored
    auto& prepared = first.add_list("MemorizedList0");
    prepared.push_back(3).add_field("Spell", uint16_t{5}).add_field("SpellFlags", uint8_t{255}).add_field("SpellMetaMagic", uint8_t{2});
    prepared.push_back(3); // empty slot retained
    prepared.push_back(3).add_field("Spell", uint16_t{9});
    auto& duplicate = classes.push_back(2);
    duplicate.add_field("Class", int32_t{7});
    duplicate.add_list("KnownList0").push_back(3).add_field("Spell", uint16_t{6});
    auto& replacement = duplicate.add_list("MemorizedList0");
    replacement.push_back(3);                                 // retains prior spell 5
    replacement.push_back(3).add_field("Spell", uint16_t{8}); // truncates slot 2
    auto& ignored = classes.push_back(2);
    ignored.add_field("Class", int32_t{-2});
    ignored.add_list("KnownList0").push_back(3).add_field("Spell", uint16_t{3});
    builder.build();
    ResourceData resource;
    resource.bytes = builder.to_byte_array();
    Gff archive{std::move(resource)};
    const std::array input{archive.toplevel()};
    std::array<nlohmann::json, 1> output;
    ASSERT_TRUE(nwn1::read_legacy_creature_spellbooks(input, output, error)) << error;
    const auto expected = nlohmann::json::array({
        {{"class_id", 7}, {"spell_level", 0}, {"slot", -1}, {"spell_id", 4}, {"metamagic", 0}, {"flags", 0}},
        {{"class_id", 7}, {"spell_level", 0}, {"slot", -1}, {"spell_id", 6}, {"metamagic", 0}, {"flags", 0}},
        {{"class_id", 7}, {"spell_level", 0}, {"slot", 0}, {"spell_id", 5}, {"metamagic", 2}, {"flags", 255}},
        {{"class_id", 7}, {"spell_level", 0}, {"slot", 1}, {"spell_id", 8}, {"metamagic", 0}, {"flags", 0}},
    });
    EXPECT_EQ(output[0], expected);
    auto* creature = kernel::objects().make<Creature>();
    ASSERT_NE(creature, nullptr);
    const auto handle = creature->handle();
    EXPECT_TRUE(nwn1::import_creature_ability_loadout_from_gff(*creature, input[0]));
    auto& runtime = kernel::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.live_spellbook_sort", R"(
import nwn1.spellbook as S;
from nwn1.propsets import { CreatureSpellbook };
fn sort_live(owner: Creature) {
    var book = get_propset!(CreatureSpellbook)(owner);
    var first = book.entries[0];
    book.entries[0] = book.entries[3];
    book.entries[3] = first;
    S.sort_entries(book.entries);
}
)"),
        nullptr);
    auto argument = smalls::Value::make_object(handle);
    argument.type_id = runtime.object_subtype_for_tag(handle.type);
    const auto sorted = runtime.execute_script("test.live_spellbook_sort", "sort_live", {argument});
    EXPECT_TRUE(sorted.ok()) << sorted.error_message;
    ObjectAbilityAssignment captured;
    EXPECT_TRUE(nwn1::capture_creature_spellbooks({&handle, 1}, {&captured, 1}, error)) << error;
    const std::array legacy{serialize_ability_rows(captured.expected)};
    std::array<nlohmann::json, 1> converted;
    EXPECT_TRUE(nwn1::migrate_legacy_spellbook_rows(legacy, converted, error)) << error;
    EXPECT_EQ(converted[0], expected);
    kernel::objects().destroy(handle);
}

TEST_F(ObjectAbilities, LegacyGffSpellbookLateFailurePreservesAllOutputs)
{
    GffBuilder empty{"UTC"};
    empty.build();
    ResourceData empty_resource;
    empty_resource.bytes = empty.to_byte_array();
    Gff valid{std::move(empty_resource)};
    GffBuilder oversized{"UTC"};
    auto& classes = oversized.top.add_list("ClassList");
    for (int i = 0; i < 9; ++i) {
        classes.push_back(2).add_field("Class", int32_t{i});
    }
    oversized.build();
    ResourceData bad_resource;
    bad_resource.bytes = oversized.to_byte_array();
    Gff bad{std::move(bad_resource)};
    std::array input{valid.toplevel(), bad.toplevel()};
    std::array<nlohmann::json, 2> output{42, 43};
    const auto before = output;
    EXPECT_FALSE(nwn1::read_legacy_creature_spellbooks(input, output, error));
    EXPECT_NE(error.find("creature=1"), std::string::npos) << error;
    EXPECT_EQ(output, before);
    EXPECT_FALSE(nwn1::read_legacy_creature_spellbooks(input, {output.data(), 1}, error));
    EXPECT_EQ(output, before);
    auto* creature = kernel::objects().make<Creature>();
    ASSERT_NE(creature, nullptr);
    const auto handle = creature->handle();
    ObjectAbilityAssignment initial;
    initial.owner = handle;
    initial.desired = {{7, 0, -1, 4, 0, 0}};
    smalls::PropsetFieldBindings fields;
    ASSERT_TRUE(kernel::runtime().describe_propset_fields({}, fields, error)) << error;
    PreparedObjectFields prepared;
    EXPECT_TRUE(nwn1::prepare_creature_spellbooks({&initial, 1}, fields, {}, {}, prepared, error)) << error;
    EXPECT_TRUE(publish_object_fields(kernel::runtime(), kernel::strings(), std::move(prepared)));
    EXPECT_FALSE(nwn1::import_creature_ability_loadout_from_gff(*creature, input[1]));
    ObjectAbilityAssignment captured;
    EXPECT_TRUE(nwn1::capture_creature_spellbooks({&handle, 1}, {&captured, 1}, error)) << error;
    EXPECT_EQ(serialize_ability_rows(captured.expected), serialize_ability_rows(initial.desired));
    EXPECT_TRUE(nwn1::import_creature_ability_loadout_from_gff(*creature, input[0]));
    EXPECT_TRUE(nwn1::capture_creature_spellbooks({&handle, 1}, {&captured, 1}, error)) << error;
    EXPECT_TRUE(captured.expected.empty());
    kernel::objects().destroy(handle);
    input[1] = valid.toplevel();
    ASSERT_TRUE(nwn1::read_legacy_creature_spellbooks(input, output, error)) << error;
    EXPECT_EQ(output[0], nlohmann::json::array());
    EXPECT_EQ(output[1], nlohmann::json::array());
}

TEST_F(ObjectAbilities, LegacyGffSpellbooksBoundRawRowsBeforeDecoding)
{
    GffBuilder builder{"UTC"};
    auto& entry = builder.top.add_list("ClassList").push_back(2);
    entry.add_field("Class", int32_t{7});
    auto& spells = entry.add_list("KnownList0");
    // Even missing/duplicate spell rows consume the decoding budget.
    for (size_t i = 0; i < 65537; ++i) {
        spells.push_back(3);
    }
    builder.build();
    ResourceData resource;
    resource.bytes = builder.to_byte_array();
    Gff archive{std::move(resource)};
    const std::array input{archive.toplevel()};
    std::array<nlohmann::json, 1> output{42};
    EXPECT_FALSE(nwn1::read_legacy_creature_spellbooks(input, output, error));
    EXPECT_EQ(output[0], 42);
    EXPECT_NE(error.find("65536"), std::string::npos) << error;
    EXPECT_NE(error.find("KnownList"), std::string::npos) << error;
    std::vector<nw::GffStruct> oversized(17, input[0]);
    std::array<nlohmann::json, 17> destinations;
    EXPECT_FALSE(nwn1::read_legacy_creature_spellbooks(oversized, destinations, error));
    EXPECT_NE(error.find("16 creatures"), std::string::npos) << error;
}

} // namespace

TEST_F(ObjectAbilities, LegacySpellbookMigrationPreservesRowsAndUnsignedFlagBits)
{
    const auto old = values();
    std::array<nlohmann::json, 2> input{serialize_ability_rows(old), nlohmann::json::array()};
    std::reverse(input[0].begin(), input[0].end());
    const auto preserved = input;
    std::array<nlohmann::json, 2> output;
    ASSERT_TRUE(nwn1::migrate_legacy_spellbook_rows(input, output, error)) << error;
    EXPECT_EQ(input, preserved);
    EXPECT_TRUE(output[1].empty());
    ASSERT_EQ(output[0].size(), old.size());
    for (size_t i = 0; i < old.size(); ++i) {
        const auto& row = output[0][i];
        EXPECT_EQ(row["class_id"], old[i].source);
        EXPECT_EQ(row["spell_level"], old[i].tier);
        EXPECT_EQ(row["slot"], old[i].slot);
        EXPECT_EQ(row["spell_id"], old[i].ability);
        EXPECT_EQ(row["metamagic"], old[i].modifier);
        EXPECT_EQ(std::bit_cast<uint32_t>(row["flags"].get<int32_t>()), old[i].flags);
    }
    EXPECT_EQ(output[0][0]["flags"], -1);
    ASSERT_TRUE(nwn1::migrate_legacy_spellbook_rows(input, input, error)) << error;
    EXPECT_EQ(input, output);
}

TEST_F(ObjectAbilities, LegacySpellbookMigrationRejectsWholeBatchWithoutChangingOutput)
{
    const auto valid = serialize_ability_rows(values());
    for (int mode = 0; mode < 10; ++mode) {
        std::array<nlohmann::json, 2> input{valid, valid};
        auto& bad = input[1];
        if (mode == 0) { bad[0]["flags"] = uint64_t{UINT32_MAX} + 1; }
        if (mode == 1) { bad[0]["flags"] = -1; }
        if (mode == 2) { bad[0]["source"] = -1; }
        if (mode == 3) { bad[0]["modifier"] = 1.5; }
        if (mode == 4) { bad[0].erase("tier"); }
        if (mode == 5) { bad[0]["unknown"] = 1; }
        if (mode == 6) { bad.push_back(bad[0]); }
        if (mode == 7) {
            auto duplicate = bad[1];
            duplicate["ability"] = 50;
            bad.push_back(duplicate);
        }
        if (mode == 8) { bad[0]["source"] = uint64_t{UINT64_MAX}; }
        if (mode == 9) { bad = nlohmann::json::object(); }
        std::array<nlohmann::json, 2> output{"unchanged", "also unchanged"};
        const auto expected = output;
        EXPECT_FALSE(nwn1::migrate_legacy_spellbook_rows(input, output, error)) << mode;
        EXPECT_EQ(output, expected) << mode;
        EXPECT_FALSE(error.empty());
    }
}

TEST_F(ObjectAbilities, LegacySpellbookMigrationChecksBatchAndRowBudgetsBeforeConversion)
{
    EXPECT_TRUE(nwn1::migrate_legacy_spellbook_rows({}, {}, error));
    std::array<nlohmann::json, 17> many;
    std::array<nlohmann::json, 17> output;
    EXPECT_FALSE(nwn1::migrate_legacy_spellbook_rows(many, output, error));
    std::array<nlohmann::json, 2> input{nlohmann::json::array(), nlohmann::json::array()};
    EXPECT_FALSE(nwn1::migrate_legacy_spellbook_rows(input, std::span{output}.first(1), error));
    input[0].get_ref<nlohmann::json::array_t&>().resize(65536);
    input[1].push_back(nullptr);
    EXPECT_FALSE(nwn1::migrate_legacy_spellbook_rows(input, std::span{output}.first(2), error));
    EXPECT_NE(error.find("65536 rows"), std::string::npos);
    EXPECT_TRUE(output[0].is_null());
    EXPECT_TRUE(output[1].is_null());
}

TEST_F(ObjectAbilities, SpellbookArchiveNormalizationPreservesUnrelatedContentAndIsIdempotent)
{
    const auto legacy = serialize_ability_rows(values());
    const nlohmann::json archive = {
        {"object", {{"uuid", "keep-identity"}, {"name", "unchanged"}}},
        {"components", {{"ability_loadout", legacy}, {"locals", {{"a", 42}}}}},
        {"nwn1.propsets.CreatureSpellbook", {{"extension", "retain"}}},
        {"other.propset", {{"inventory", {1, 2, 3}}}}};
    std::array<nlohmann::json, 3> input{archive, {{"components", nlohmann::json::object()}},
        {{"nwn1.propsets.CreatureSpellbook", {{"entries", nlohmann::json::array()}}}}};
    const auto original = input;
    std::array<nlohmann::json, 3> output;
    ASSERT_TRUE(nwn1::migrate_creature_spellbook_archives(input, output, error)) << error;
    EXPECT_EQ(input, original);
    EXPECT_TRUE(output[1].is_null());
    EXPECT_TRUE(output[2].is_null());
    EXPECT_FALSE(output[0]["components"].contains("ability_loadout"));
    EXPECT_EQ(output[0]["object"], archive["object"]);
    EXPECT_EQ(output[0]["components"]["locals"], archive["components"]["locals"]);
    EXPECT_EQ(output[0]["other.propset"], archive["other.propset"]);
    EXPECT_EQ(output[0]["nwn1.propsets.CreatureSpellbook"]["extension"], "retain");
    EXPECT_EQ(output[0]["nwn1.propsets.CreatureSpellbook"]["entries"][0]["flags"], -1);
    const auto migrated = output[0];
    nlohmann::json unchanged = "sentinel";
    ASSERT_TRUE(nwn1::migrate_creature_spellbook_archives({&migrated, 1}, {&unchanged, 1}, error)) << error;
    EXPECT_TRUE(unchanged.is_null());
    ASSERT_TRUE(nwn1::migrate_creature_spellbook_archives(input, input, error)) << error;
    EXPECT_EQ(input, output);
}

TEST_F(ObjectAbilities, SpellbookArchiveNormalizationSuppliesMissingEmptyCreatureStorage)
{
    auto* creature = kernel::objects().make<Creature>();
    ASSERT_NE(creature, nullptr);
    nlohmann::json archive;
    const auto serialized = object_to_component_propset_json(creature, archive, &kernel::runtime());
    kernel::objects().destroy(creature->handle());
    ASSERT_TRUE(serialized.ok) << serialized.error;
    ASSERT_TRUE(archive.contains("nwn1.propsets.CreatureDescriptor"));
    // Reproduce the old no-spells envelope even after live schema activation.
    archive.erase("nwn1.propsets.CreatureSpellbook");
    archive["components"].erase("ability_loadout");
    nlohmann::json item;
    const auto item_result = object_to_component_propset_json(
        kernel::objects().get<Item>(owners[0]), item, &kernel::runtime());
    ASSERT_TRUE(item_result.ok) << item_result.error;
    std::array<nlohmann::json, 2> input{archive, item};
    const auto before = input;
    std::array<nlohmann::json, 2> output;
    ASSERT_TRUE(nwn1::migrate_creature_spellbook_archives(input, output, error)) << error;
    EXPECT_EQ(input, before);
    auto expected = archive;
    expected["nwn1.propsets.CreatureSpellbook"]["entries"] = nlohmann::json::array();
    EXPECT_EQ(output[0], expected);
    EXPECT_TRUE(output[1].is_null());
    const auto migrated = output[0];
    ASSERT_TRUE(nwn1::migrate_creature_spellbook_archives({&migrated, 1}, {output.data(), 1}, error)) << error;
    EXPECT_TRUE(output[0].is_null());
    ASSERT_TRUE(nwn1::migrate_creature_spellbook_archives(input, input, error)) << error;
    EXPECT_EQ(input[0], expected);
    EXPECT_TRUE(input[1].is_null());
}

TEST_F(ObjectAbilities, EmptySpellbookMigrationDoesNotRepairNewDataOrPublishBeforeLateFailure)
{
    const nlohmann::json empty_creature{
        {"components", nlohmann::json::object()},
        {"nwn1.propsets.CreatureDescriptor", nlohmann::json::object()}};
    for (const auto& section : {nlohmann::json{7}, nlohmann::json::object(),
             nlohmann::json{{"entries", "invalid"}}}) {
        auto source = empty_creature;
        source["nwn1.propsets.CreatureSpellbook"] = section;
        nlohmann::json output = "sentinel";
        ASSERT_TRUE(nwn1::migrate_creature_spellbook_archives({&source, 1}, {&output, 1}, error)) << error;
        EXPECT_TRUE(output.is_null()); // typed loader owns rejection; adapter cannot erase it
    }
    const nlohmann::json malformed{{"components", {{"ability_loadout", 7}}}};
    std::array input{empty_creature, malformed};
    std::array<nlohmann::json, 2> output{"keep", "also keep"};
    const auto before = output;
    EXPECT_FALSE(nwn1::migrate_creature_spellbook_archives(input, output, error));
    EXPECT_EQ(output, before);
}

TEST_F(ObjectAbilities, SpellbookArchiveNormalizationRejectsAmbiguousAndMalformedBatches)
{
    const nlohmann::json valid{{"components", {{"ability_loadout", nlohmann::json::array()}}}};
    for (int mode = 0; mode < 6; ++mode) {
        std::array<nlohmann::json, 2> input{valid, valid};
        if (mode == 0) { input[1]["nwn1.propsets.CreatureSpellbook"]["entries"] = nlohmann::json::array(); }
        if (mode == 1) { input[1]["nwn1.propsets.CreatureSpellbook"] = 7; }
        if (mode == 2) { input[1]["components"] = nullptr; }
        if (mode == 3) { input[1] = nlohmann::json::array(); }
        if (mode == 4) { input[1]["components"]["ability_loadout"] = 7; }
        if (mode == 5) { input[1]["components"]["ability_loadout"].push_back({{"unknown", 7}}); }
        std::array<nlohmann::json, 2> output{"keep", "also keep"};
        const auto before = output;
        EXPECT_FALSE(nwn1::migrate_creature_spellbook_archives(input, output, error)) << mode;
        EXPECT_EQ(output, before);
        EXPECT_FALSE(error.empty());
    }
    nlohmann::json converted;
    ASSERT_TRUE(nwn1::migrate_creature_spellbook_archives({&valid, 1}, {&converted, 1}, error)) << error;
    EXPECT_EQ(converted["nwn1.propsets.CreatureSpellbook"]["entries"], nlohmann::json::array());
}

TEST_F(ObjectAbilities, ProfileKnownSpellBatchesMatchExpectedRowsAndRejectAtomically)
{
    auto& runtime = kernel::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.profile_spellbook", R"(
import core.array as A;
import nwn1.spellbook as S;
from nwn1.spellbook import { SlotCount };
from nwn1.propsets import { SpellEntry };
fn rows(remove: bool): array!(SpellEntry) {
    var entries: array!(SpellEntry) = {
        SpellEntry {class_id = 7, spell_level = 0, slot = -1, spell_id = 4, metamagic = 0, flags = -1},
        SpellEntry {class_id = 7, spell_level = 0, slot = 0, spell_id = -1, metamagic = 2, flags = 1},
        SpellEntry {class_id = 9, spell_level = 2, slot = 3, spell_id = 10, metamagic = 0, flags = 0}
    };
    var additions: array!(SpellEntry) = {
        SpellEntry {class_id = 9, spell_level = 1, slot = -1, spell_id = 20, metamagic = 0, flags = 0},
        SpellEntry {class_id = 7, spell_level = 0, slot = -1, spell_id = 3, metamagic = 0, flags = 0}
    };
    if (!S.add_known_spells(entries, additions)) { A.clear(entries); return entries; }
    if (remove) { S.remove_known_spells(entries, additions); }
    return entries;
}
fn rejects(): bool {
    var entries = rows(false);
    var requests: array!(SpellEntry) = {
        SpellEntry {class_id = 5, spell_level = 1, slot = -1, spell_id = 8, metamagic = 0, flags = 0},
        SpellEntry {class_id = 7, spell_level = 0, slot = -1, spell_id = 4, metamagic = 0, flags = 0}
    };
    if (S.add_known_spells(entries, requests) || A.len(entries) != 5) { return false; }
    requests[1] = requests[0];
    if (S.add_known_spells(entries, requests) || A.len(entries) != 5) { return false; }
    requests[1] = SpellEntry {class_id = 5, spell_level = 1, slot = -1, spell_id = -1, metamagic = 0, flags = 0};
    if (S.add_known_spells(entries, requests) || A.len(entries) != 5) { return false; }
    return S.count_known_spells(entries, 7, -1) == 2
        && S.count_known_spells(entries, 9, 1) == 1
        && S.count_known_spells(entries, 9, 2) == 0;
}
)"),
        nullptr);
    for (bool remove : {false, true}) {
        const Vector<ObjectAbilityLoadoutEntry> expected_rows = remove ? values()
                                                                       : Vector<ObjectAbilityLoadoutEntry>{{7, 0, -1, 3, 0, 0}, {7, 0, -1, 4, 0, UINT32_MAX},
                                                                             {7, 0, 0, -1, 2, 1}, {9, 1, -1, 20, 0, 0}, {9, 2, 3, 10, 0, 0}};
        auto result = runtime.execute_script("test.profile_spellbook", "rows", {smalls::Value::make_bool(remove)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        ASSERT_EQ(runtime.array_size(result.value.data.hptr), expected_rows.size());
        for (size_t i = 0; i < expected_rows.size(); ++i) {
            smalls::Value row;
            ASSERT_TRUE(runtime.array_get(result.value.data.hptr, static_cast<uint32_t>(i), row));
            const auto* definition = runtime.get_struct_def(row.type_id);
            ASSERT_NE(definition, nullptr);
            const auto field = [&](const char* name) {
                return runtime.read_struct_value_field(row, definition, definition->field_index(name)).data.ival;
            };
            const auto& expected = expected_rows[i];
            EXPECT_EQ(field("class_id"), expected.source);
            EXPECT_EQ(field("spell_level"), expected.tier);
            EXPECT_EQ(field("slot"), expected.slot);
            EXPECT_EQ(field("spell_id"), expected.ability);
            EXPECT_EQ(field("metamagic"), expected.modifier);
            EXPECT_EQ(field("flags"), std::bit_cast<int32_t>(expected.flags));
        }
    }
    auto result = runtime.execute_script("test.profile_spellbook", "rejects");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
}

TEST_F(ObjectAbilities, ProfilePreparedSpellBatchesMatchExpectedRowsAndProtectKnownSpells)
{
    auto& runtime = kernel::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.profile_prepared_spells", R"(
import core.array as A;
import nwn1.spellbook as S;
from nwn1.spellbook import { SlotCount };
from nwn1.propsets import { SpellEntry };
fn rows(clear: bool): array!(SpellEntry) {
    var entries: array!(SpellEntry) = {
        SpellEntry {class_id = 7, spell_level = 0, slot = -1, spell_id = 4, metamagic = 0, flags = -1},
        SpellEntry {class_id = 7, spell_level = 0, slot = 0, spell_id = -1, metamagic = 2, flags = 1},
        SpellEntry {class_id = 9, spell_level = 2, slot = 3, spell_id = 10, metamagic = 0, flags = 0}
    };
    var requests: array!(SpellEntry) = {
        SpellEntry {class_id = 9, spell_level = 2, slot = 1, spell_id = 20, metamagic = 4, flags = -1},
        SpellEntry {class_id = 7, spell_level = 0, slot = 0, spell_id = 3, metamagic = 2, flags = 1}
    };
    if (!S.set_prepared_spells(entries, requests)) { A.clear(entries); return entries; }
    if (clear && !S.clear_prepared_spells(entries, requests)) { A.clear(entries); }
    return entries;
}
fn rejects(): bool {
    var entries = rows(false);
    var requests: array!(SpellEntry) = {
        SpellEntry {class_id = 5, spell_level = 1, slot = 0, spell_id = 8, metamagic = 0, flags = 0},
        SpellEntry {class_id = 7, spell_level = 0, slot = -1, spell_id = 4, metamagic = 0, flags = 0}
    };
    if (S.set_prepared_spells(entries, requests) || A.len(entries) != 4) { return false; }
    if (S.clear_prepared_spells(entries, requests) || entries[0].spell_id != 4) { return false; }
    requests[1] = requests[0];
    if (S.set_prepared_spells(entries, requests) || A.len(entries) != 4) { return false; }
    requests[1] = SpellEntry {class_id = 5, spell_level = 1, slot = 1, spell_id = 8, metamagic = -1, flags = 0};
    if (S.set_prepared_spells(entries, requests) || A.len(entries) != 4) { return false; }
    // A missing valid slot does not create a row or alter existing prepared data.
    A.pop(requests);
    if (!S.clear_prepared_spells(entries, requests) || A.len(entries) != 4) { return false; }
    return entries[0].flags == -1 && entries[1].spell_id == 3
        && entries[2].spell_id == 20 && entries[2].flags == -1;
}
)"),
        nullptr);
    for (bool clear : {false, true}) {
        const Vector<ObjectAbilityLoadoutEntry> expected_rows = clear
            ? Vector<ObjectAbilityLoadoutEntry>{{7, 0, -1, 4, 0, UINT32_MAX}, {7, 0, 0, -1, 0, 0},
                  {9, 2, 1, -1, 0, 0}, {9, 2, 3, 10, 0, 0}}
            : Vector<ObjectAbilityLoadoutEntry>{{7, 0, -1, 4, 0, UINT32_MAX}, {7, 0, 0, 3, 2, 1},
                  {9, 2, 1, 20, 4, UINT32_MAX}, {9, 2, 3, 10, 0, 0}};
        auto result = runtime.execute_script("test.profile_prepared_spells", "rows", {smalls::Value::make_bool(clear)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        ASSERT_EQ(runtime.array_size(result.value.data.hptr), expected_rows.size());
        for (size_t i = 0; i < expected_rows.size(); ++i) {
            smalls::Value row;
            ASSERT_TRUE(runtime.array_get(result.value.data.hptr, static_cast<uint32_t>(i), row));
            const auto* definition = runtime.get_struct_def(row.type_id);
            ASSERT_NE(definition, nullptr);
            const auto field = [&](const char* name) {
                return runtime.read_struct_value_field(row, definition, definition->field_index(name)).data.ival;
            };
            const auto& expected = expected_rows[i];
            EXPECT_EQ(field("class_id"), expected.source);
            EXPECT_EQ(field("spell_level"), expected.tier);
            EXPECT_EQ(field("slot"), expected.slot);
            EXPECT_EQ(field("spell_id"), expected.ability);
            EXPECT_EQ(field("metamagic"), expected.modifier);
            EXPECT_EQ(field("flags"), std::bit_cast<int32_t>(expected.flags));
        }
    }
    auto result = runtime.execute_script("test.profile_prepared_spells", "rejects");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
}

TEST_F(ObjectAbilities, ProfileSlotCapacityAndAllocationMatchExpectedRows)
{
    auto& runtime = kernel::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.profile_spell_slots", R"(
import core.array as A;
import nwn1.spellbook as S;
from nwn1.spellbook import { SlotCount };
from nwn1.propsets import { SpellEntry };
fn rows(phase: int): array!(SpellEntry) {
    var entries: array!(SpellEntry) = {
        SpellEntry {class_id = 7, spell_level = 0, slot = -1, spell_id = 4, metamagic = 0, flags = -1},
        SpellEntry {class_id = 7, spell_level = 0, slot = 0, spell_id = -1, metamagic = 2, flags = 1},
        SpellEntry {class_id = 9, spell_level = 2, slot = 3, spell_id = 10, metamagic = 0, flags = 0}
    };
    var counts: array!(SlotCount) = {
        SlotCount {class_id = 7, spell_level = 0, count = 2},
        SlotCount {class_id = 9, spell_level = 2, count = 4}
    };
    if (!S.resize_prepared_slots(entries, counts)) { A.clear(entries); return entries; }
    if (phase == 0) { return entries; }
    var requests: array!(SpellEntry) = {
        SpellEntry {class_id = 9, spell_level = 2, slot = -1, spell_id = 20, metamagic = 4, flags = -1},
        SpellEntry {class_id = 9, spell_level = 2, slot = -1, spell_id = 21, metamagic = 2, flags = 1},
        SpellEntry {class_id = 7, spell_level = 0, slot = -1, spell_id = 3, metamagic = 0, flags = 0}
    };
    if (!S.allocate_prepared_spells(entries, requests)) { A.clear(entries); return entries; }
    if (phase == 1) { return entries; }
    counts[0] = SlotCount {class_id = 7, spell_level = 0, count = 0};
    counts[1] = SlotCount {class_id = 9, spell_level = 2, count = 1};
    if (!S.resize_prepared_slots(entries, counts)) { A.clear(entries); }
    return entries;
}
fn rejects(): bool {
    var sparse: array!(SpellEntry) = {
        SpellEntry {class_id = 9, spell_level = 2, slot = -1, spell_id = 10, metamagic = 0, flags = 0},
        SpellEntry {class_id = 9, spell_level = 2, slot = 0, spell_id = 10, metamagic = 0, flags = 0},
        SpellEntry {class_id = 9, spell_level = 2, slot = 2, spell_id = -1, metamagic = 0, flags = 0},
        SpellEntry {class_id = 9, spell_level = 2, slot = 3, spell_id = 10, metamagic = 0, flags = 0},
        SpellEntry {class_id = 9, spell_level = 2, slot = 9, spell_id = 10, metamagic = 0, flags = 0}
    };
    var capacities: array!(SlotCount) = {
        SlotCount {class_id = 9, spell_level = 2, count = 4},
        SlotCount {class_id = 7, spell_level = 0, count = 2},
        SlotCount {class_id = 9, spell_level = 2, count = 1},
        SlotCount {class_id = 9, spell_level = 2, count = -1}
    };
    var available = S.available_prepared_slots(sparse, capacities);
    if (available[0].count != 2 || available[0].first != 1
        || available[1].count != 2 || available[1].first != 0
        || available[2].count != 0 || available[2].first != -1
        || available[3].count != 0 || available[3].first != -1
        || A.len(sparse) != 5 || sparse[2].spell_id != -1) { return false; }
    var entries = rows(2);
    var counts: array!(SlotCount) = {
        SlotCount {class_id = 9, spell_level = 2, count = 0},
        SlotCount {class_id = 7, spell_level = 0, count = -1}
    };
    if (S.resize_prepared_slots(entries, counts) || A.len(entries) != 2) { return false; }
    counts[1] = counts[0];
    if (S.resize_prepared_slots(entries, counts) || A.len(entries) != 2) { return false; }
    counts[0] = SlotCount {class_id = 9, spell_level = 2, count = 2};
    A.pop(counts);
    if (!S.resize_prepared_slots(entries, counts)) { return false; }
    var requests: array!(SpellEntry) = {
        SpellEntry {class_id = 9, spell_level = 2, slot = -1, spell_id = 30, metamagic = 0, flags = 0},
        SpellEntry {class_id = 9, spell_level = 2, slot = -1, spell_id = 31, metamagic = 0, flags = 0}
    };
    if (S.allocate_prepared_spells(entries, requests)) { return false; }
    return A.len(entries) == 3 && entries[0].slot == -1
        && entries[1].spell_id == 20 && entries[2].spell_id == -1;
}
)"),
        nullptr);
    for (int phase = 0; phase < 3; ++phase) {
        const std::array<Vector<ObjectAbilityLoadoutEntry>, 3> expected_phases{{{{7, 0, -1, 4, 0, UINT32_MAX}, {7, 0, 0, -1, 2, 1}, {7, 0, 1, -1, 0, 0},
                                                                                    {9, 2, 0, -1, 0, 0}, {9, 2, 1, -1, 0, 0}, {9, 2, 2, -1, 0, 0}, {9, 2, 3, 10, 0, 0}},
            {{7, 0, -1, 4, 0, UINT32_MAX}, {7, 0, 0, 3, 0, 0}, {7, 0, 1, -1, 0, 0},
                {9, 2, 0, 20, 4, UINT32_MAX}, {9, 2, 1, 21, 2, 1}, {9, 2, 2, -1, 0, 0}, {9, 2, 3, 10, 0, 0}},
            {{7, 0, -1, 4, 0, UINT32_MAX}, {9, 2, 0, 20, 4, UINT32_MAX}}}};
        const auto& expected_rows = expected_phases[phase];
        auto result = runtime.execute_script("test.profile_spell_slots", "rows", {smalls::Value::make_int(phase)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        ASSERT_EQ(runtime.array_size(result.value.data.hptr), expected_rows.size());
        for (size_t i = 0; i < expected_rows.size(); ++i) {
            smalls::Value row;
            ASSERT_TRUE(runtime.array_get(result.value.data.hptr, static_cast<uint32_t>(i), row));
            const auto* definition = runtime.get_struct_def(row.type_id);
            ASSERT_NE(definition, nullptr);
            const auto field = [&](const char* name) {
                return runtime.read_struct_value_field(row, definition, definition->field_index(name)).data.ival;
            };
            const auto& expected = expected_rows[i];
            EXPECT_EQ(field("class_id"), expected.source);
            EXPECT_EQ(field("spell_level"), expected.tier);
            EXPECT_EQ(field("slot"), expected.slot);
            EXPECT_EQ(field("spell_id"), expected.ability);
            EXPECT_EQ(field("metamagic"), expected.modifier);
            EXPECT_EQ(field("flags"), std::bit_cast<int32_t>(expected.flags));
        }
    }
    auto result = runtime.execute_script("test.profile_spell_slots", "rejects");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
}

TEST_F(ObjectAbilities, ProfileSpellQueriesAndCleanupMatchExpectedValues)
{
    auto& runtime = kernel::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.profile_spell_queries", R"(
import core.array as A;
import nwn1.spellbook as S;
from nwn1.propsets import { SpellEntry };
fn rows(): array!(SpellEntry) {
    return {
        SpellEntry {class_id = 7, spell_level = 0, slot = -1, spell_id = 4, metamagic = 0, flags = -1},
        SpellEntry {class_id = 7, spell_level = 0, slot = 0, spell_id = -1, metamagic = 2, flags = 1},
        SpellEntry {class_id = 9, spell_level = 2, slot = 3, spell_id = 10, metamagic = 0, flags = 0},
        SpellEntry {class_id = 9, spell_level = 2, slot = 4, spell_id = 10, metamagic = 1, flags = 1},
        SpellEntry {class_id = 9, spell_level = 3, slot = 1, spell_id = 10, metamagic = 2, flags = -1}
    };
}
fn query(): array!(int) {
    var entries = rows();
    var result: array!(int) = {
        S.count_empty_slots(entries, 7, 0),
        S.count_prepared_spells(entries, 9, 10, -1),
        S.count_prepared_spells(entries, 9, 10, 2)
    };
    var requests: array!(SpellEntry) = {
        SpellEntry {class_id = 9, spell_level = 2, slot = -1, spell_id = 10, metamagic = -1, flags = 0},
        SpellEntry {class_id = 9, spell_level = 2, slot = -1, spell_id = 10, metamagic = 1, flags = 0},
        SpellEntry {class_id = 8, spell_level = 2, slot = -1, spell_id = 10, metamagic = -1, flags = 0}
    };
    var slots = S.find_prepared_slots(entries, requests);
    for (var i = 0; i < A.len(slots); i += 1) { A.push(result, slots[i]); }
    requests = {SpellEntry {class_id = 9, spell_level = 3, slot = -1, spell_id = 10, metamagic = 0, flags = 0}};
    if (!S.clear_prepared_uses(entries, requests)) { return {}; }
    A.push(result, S.count_prepared_spells(entries, 9, 10, -1));
    A.push(result, S.count_empty_slots(entries, 9, 3));
    if (!S.remove_spellbook_classes(entries, {7, 7, 8})) { return {}; }
    A.push(result, A.len(entries));
    A.push(result, entries[0].spell_id);
    A.push(result, entries[2].spell_id);
    A.push(result, entries[2].metamagic);
    A.push(result, entries[2].flags);
    return result;
}
fn rejects(): bool {
    var entries = rows();
    if (S.remove_spellbook_classes(entries, {7, -1}) || A.len(entries) != 5) { return false; }
    var requests: array!(SpellEntry) = {
        SpellEntry {class_id = 9, spell_level = 2, slot = -1, spell_id = 10, metamagic = 0, flags = 0},
        SpellEntry {class_id = 9, spell_level = -1, slot = -1, spell_id = 10, metamagic = 0, flags = 0}
    };
    if (S.clear_prepared_uses(entries, requests)) { return false; }
    return S.count_prepared_spells(entries, 9, 10, -1) == 3 && entries[4].flags == -1;
}
)"),
        nullptr);
    const std::vector<int32_t> expected{1, 3, 1, 3, 4, -1, 2, 1, 3, 10, -1, 0, 0};
    auto result = runtime.execute_script("test.profile_spell_queries", "query");
    ASSERT_TRUE(result.ok()) << result.error_message;
    ASSERT_EQ(runtime.array_size(result.value.data.hptr), expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        smalls::Value cell;
        ASSERT_TRUE(runtime.array_get(result.value.data.hptr, static_cast<uint32_t>(i), cell));
        EXPECT_EQ(cell.data.ival, expected[i]) << i;
    }
    result = runtime.execute_script("test.profile_spell_queries", "rejects");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
}
