#include "../tools/client/workbench_spells.hpp"
#include "test_nwn_root.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/view_interest.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::smalls;
using namespace nw::toolset;

RecordColumn integer(std::string name, uint32_t extent = 1)
{
    return {std::move(name), extent == 1 ? "int" : "int[2]", "int", DataValueType::integer, extent != 1, extent};
}
RecordColumn boolean(std::string name)
{
    return {std::move(name), "bool", "bool", DataValueType::boolean};
}
void compare(const CreatureSpellViewSnapshot& actual, const CreatureSpellViewSnapshot& expected)
{
    EXPECT_EQ(actual.object, expected.object);
    EXPECT_EQ(actual.status, expected.status);
    EXPECT_EQ(actual.diagnostic, expected.diagnostic);
    EXPECT_EQ(actual.selected_class, expected.selected_class);
    EXPECT_EQ(actual.selected_metamagic, expected.selected_metamagic);
    EXPECT_EQ(actual.memorizes, expected.memorizes);
    ASSERT_EQ(actual.classes.size(), expected.classes.size());
    ASSERT_EQ(actual.metamagic.size(), expected.metamagic.size());
    ASSERT_EQ(actual.rows.size(), expected.rows.size());
    for (size_t i = 0; i < actual.classes.size(); ++i) {
        EXPECT_EQ(actual.classes[i].value, expected.classes[i].value);
        EXPECT_EQ(actual.classes[i].memorizes, expected.classes[i].memorizes);
        EXPECT_EQ(actual.text_view(actual.classes[i].name), expected.text_view(expected.classes[i].name));
    }
    for (size_t i = 0; i < actual.metamagic.size(); ++i) {
        EXPECT_EQ(actual.metamagic[i].value, expected.metamagic[i].value);
        EXPECT_EQ(actual.text_view(actual.metamagic[i].name), expected.text_view(expected.metamagic[i].name));
    }
    for (size_t i = 0; i < actual.rows.size(); ++i) {
        EXPECT_EQ(actual.rows[i].spell_id, expected.rows[i].spell_id);
        EXPECT_EQ(actual.rows[i].level, expected.rows[i].level);
        EXPECT_EQ(actual.rows[i].uses, expected.rows[i].uses);
        EXPECT_EQ(actual.rows[i].known, expected.rows[i].known);
        EXPECT_EQ(actual.text_view(actual.rows[i].name), expected.text_view(expected.rows[i].name));
    }
}
class WorkbenchSpellsTest : public ::testing::Test {
protected:
    ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    ObjectHandle scope{ObjectID{40000}, ObjectType::area, 7};
    std::vector<WorkbenchSpellBinding> bindings{
        {WorkbenchSpellRole::state, "selected", {"key", "tier", "remaining", "owned"}, {"track", "flavor"}},
        {WorkbenchSpellRole::definitions, "abilities", {"caption"}, {}},
        {WorkbenchSpellRole::modifiers, "modes", {"mode", "caption"}, {}},
        {WorkbenchSpellRole::classes, "branches", {"track", "caption", "prepared"}, {}}};
    PropsetManifest manifest{7, 9, {}, {{"branches", {}, 0, {3, "other.Branch", {integer("unused", 2), integer("caption"), boolean("prepared"), integer("track")}, {}}}, {"modes", {}, 0, {3, "other.Mode", {integer("caption"), integer("mode")}, {}}}, {"selected", {}, 0, {3, "other.State", {boolean("owned"), integer("unused", 2), integer("remaining"), integer("key"), integer("tier")}, {"flavor", "track"}}}}};
    RuleCatalogueManifestView metadata{{7, 1, 10}, 77, {{"abilities", "other.Ability", PropsetClient::shared, LanguageID::invalid, 260, {integer("key"), integer("caption")}}}};
    RuleCatalogueCache cache;
    std::vector<InformationRecordsView> input;
    CreatureSpellViewSnapshot output;
    std::string error;
    void SetUp() override
    {
        ViewSnapshot received = metadata;
        const ViewTransferKey key{ViewKind::rule_catalogue_manifest, metadata.context};
        ASSERT_TRUE(install_rule_catalogue_manifests({&key, 1}, {&received, 1}, {&cache, 1}, error)) << error;
        input = {{{7, 6, 11}, scope, 9, 5, 77,
                     {{{owner, 1, 2, {}}, 2, {{{11, 12, 13, 14, -1, -1, 71, 43}, {}, {1, 0}, {}}}},
                         {{owner, 2, 2, {}}, 2, {{{-1, -1, 5, 9}, {}, {}, {}}}}}},
            {{7, 7, 11}, scope, 9, 5, 77, {{{owner, 3, 2, {5, 71}}, 129, {}}}}};
        for (uint32_t first = 0; first < 129; first += 128) {
            const auto count = std::min(128u, 129 - first);
            auto& page = input[1].results[0].pages.emplace_back();
            page.integers.resize(count * 2); // Unused fixed array still occupies wire columns.
            for (uint32_t i = 0; i < count; ++i) {
                page.integers.push_back(first + i);
            }
            for (uint32_t i = 0; i < count; ++i) {
                page.integers.push_back((first + i) * 3 + 2);
            }
            for (uint32_t i = 0; i < count; ++i) {
                page.integers.push_back((first + i) % 10);
            }
            for (uint32_t i = 0; i < count; ++i) {
                page.booleans.push_back(i % 2);
            }
        }
        std::array<std::string, 2> encoded;
        ASSERT_TRUE(encode_information_records(input, encoded, error)) << error;
        const std::array<std::string_view, 2> wire{encoded[0], encoded[1]};
        ASSERT_TRUE(decode_information_records(wire, input, error)) << error;
        output.text = "preserved";
    }
    void acquire(uint32_t page, int32_t label = -1)
    {
        const auto count = std::min(128u, 260 - page * 128);
        RuleCataloguePagesView source{{7, 10 + page, 10}, 77, 1, {{1, page}}};
        for (uint32_t i = 0; i < count; ++i) {
            source.pages[0].integers.push_back((page * 128 + count - i - 1) * 3 + 2);
        }
        source.pages[0].integers.insert(source.pages[0].integers.end(), count, label);
        ViewSnapshot received = source;
        const ViewTransferKey key{ViewKind::rule_catalogue_pages, source.context};
        const RuleCatalogueRequest request{7, 77, 1, page};
        ASSERT_TRUE(install_rule_catalogue_pages(key, {&request, 1}, received, cache, error)) << error;
    }
    void complete(int32_t label = -1)
    {
        for (uint32_t i = 0; i < 3; ++i) {
            acquire(i, label);
        }
    }
    bool build() { return build_workbench_spells(bindings, manifest, cache, owner, input, output, error); }
};

TEST_F(WorkbenchSpellsTest, RenamedReorderedColumnsParametersAndSparseKeysBuildOwnedSortedRows)
{
    WorkbenchSpellSelection selected;
    ASSERT_TRUE(select_workbench_spells(bindings, manifest, metadata, selected, error)) << error;
    EXPECT_EQ(selected.parameters, (std::array<uint32_t, 2>{1, 0}));
    EXPECT_EQ(selected.class_columns, (std::array<uint32_t, 3>{3, 2, 0}));
    EXPECT_EQ(selected.state_columns, (std::array<uint32_t, 4>{3, 4, 2, 0}));
    ASSERT_TRUE(build_workbench_spell_choices(bindings, manifest, metadata, owner, {input.data(), 1}, -1, -1, output, error)) << error;
    EXPECT_EQ(output.status, CreatureSpellViewStatus::empty);
    EXPECT_TRUE(output.read_only);
    EXPECT_EQ(output.selected_class, 71);
    EXPECT_EQ(output.selected_metamagic, 5);
    EXPECT_FALSE(build()); // Complete shared definitions are required before rows publish.
    EXPECT_TRUE(output.rows.empty());
    complete();
    ASSERT_TRUE(build()) << error;
    EXPECT_TRUE(output.read_only);
    ASSERT_EQ(output.rows.size(), 129u);
    EXPECT_EQ(output.text_view(output.classes[0].name), "Class 71");
    EXPECT_EQ(output.text_view(output.metamagic[0].name), "Metamagic 5");
    for (size_t i = 1; i < output.rows.size(); ++i) {
        EXPECT_LT(output.text_view(output.rows[i - 1].name), output.text_view(output.rows[i].name));
    }
    std::vector<uint32_t> filtered;
    filter_creature_spell_rows(output, "sPeLl 2", 0, filtered);
    ASSERT_FALSE(filtered.empty());
    for (auto row : filtered) {
        EXPECT_EQ(output.rows[row].level, 0);
        EXPECT_TRUE(output.text_view(output.rows[row].name).starts_with("Spell 2"));
    }
    const auto expected = output;
    std::ranges::reverse(input);
    ASSERT_TRUE(build()) << error;
    compare(output, expected);
    cache = {};
    input.clear();
    compare(output, expected);
}

TEST_F(WorkbenchSpellsTest, StandaloneScopePreservesChoicesAndRowsAndRejectsMissingIdentity)
{
    ASSERT_NO_FATAL_FAILURE(complete());
    ASSERT_TRUE(build()) << error;
    const auto expected = output;
    for (auto& batch : input) {
        batch.scope = owner;
    }
    ASSERT_TRUE(build_workbench_spell_choices(bindings, manifest, metadata, owner, {input.data(), 1}, -1, -1, output, error)) << error;
    EXPECT_EQ(output.selected_class, 71);
    EXPECT_EQ(output.selected_metamagic, 5);
    ASSERT_TRUE(build()) << error;
    compare(output, expected);
    for (auto& batch : input) {
        batch.scope = ObjectHandle{};
    }
    EXPECT_FALSE(build());
    compare(output, expected);
}

TEST_F(WorkbenchSpellsTest, IncompleteStaleMalformedAndUnselectedStatePreservePresentation)
{
    complete();
    ASSERT_TRUE(build()) << error;
    const auto expected = output;
    const auto original = input;
    for (int mode = 0; mode < 18; ++mode) {
        SCOPED_TRACE(mode);
        input = original;
        auto& state = input[1];
        switch (mode) {
        case 0:
            ++state.context.world;
            break;
        case 1:
            ++state.context.sequence;
            break;
        case 2:
            ++state.scope.version;
            break;
        case 3:
            ++state.generation;
            break;
        case 4:
            ++state.catalogue_generation;
            break;
        case 5:
            ++state.manifest_subscription;
            break;
        case 6:
            ++state.results[0].selection.owner.version;
            break;
        case 7:
            state.results[0].selection.arguments[1] = 99;
            break;
        case 8:
            state.results[0].selection.arguments[0] = -1;
            break;
        case 9:
            state.results[0].pages[0].integers.pop_back();
            break;
        case 10:
            state.results[0].pages[0].integers[3 * 128] = 1;
            break; // Unknown key.
        case 11:
            state.results[0].pages[0].integers[3 * 128] = 5;
            break; // Duplicate key.
        case 12:
            state.results[0].pages[0].integers[4 * 128] = 10;
            break;
        case 13:
            state.results[0].pages[0].integers[2 * 128] = -1;
            break;
        case 14:
            state.results[0].selection.client = 1;
            break;
        case 15:
            input.pop_back();
            break;
        case 16:
            input.push_back(input.front());
            break;
        case 17:
            input[0].results[0].pages[0].integers.back() = 71;
            break;
        }
        EXPECT_FALSE(build()) << error;
        EXPECT_FALSE(error.empty());
        compare(output, expected);
    }
}

TEST_F(WorkbenchSpellsTest, EmptyClassesNeedNeitherStateNorDownloadedCataloguePages)
{
    input.resize(1);
    auto& classes = input[0].results[0];
    classes.total = 0;
    classes.pages = {{}};
    ASSERT_FALSE(cache.complete(1));
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(output.status, CreatureSpellViewStatus::ready);
    EXPECT_EQ(output.diagnostic, "Creature has no spellcasting classes");
    EXPECT_EQ(output.selected_class, -1);
    EXPECT_TRUE(output.rows.empty());
    EXPECT_TRUE(output.read_only);
    const auto previous = output;
    EXPECT_FALSE(build_workbench_spell_choices(bindings, manifest, metadata, owner, input, 71, -1, output, error));
    compare(output, previous);
}

TEST_F(WorkbenchSpellsTest, BindingCompatibilityRejectsMissingDuplicateAndWrongTypedInputs)
{
    WorkbenchSpellSelection resolved;
    ASSERT_TRUE(select_workbench_spells(bindings, manifest, metadata, resolved, error)) << error;
    const auto original = resolved;
    for (int mode = 0; mode < 9; ++mode) {
        SCOPED_TRACE(mode);
        auto bad = bindings;
        auto fields = manifest;
        auto rules = metadata;
        switch (mode) {
        case 0:
            bad.pop_back();
            break;
        case 1:
            bad[0].role = bad[1].role;
            break;
        case 2:
            bad[0].columns[0] = "missing";
            break;
        case 3:
            bad[0].parameters[0] = "absent";
            break;
        case 4:
            bad[3].source = bad[2].source;
            break;
        case 5:
            fields.views[0].records.clients = 1;
            break;
        case 6:
            fields.views[0].records.columns[2] = integer("prepared");
            break;
        case 7:
            rules.catalogues[0].clients = PropsetClient::game;
            break;
        case 8:
            bad[0].parameters[1] = bad[0].parameters[0];
            break;
        }
        EXPECT_FALSE(select_workbench_spells(bad, fields, rules, resolved, error));
        EXPECT_EQ(resolved, original);
    }
    manifest.record_schemas.push_back({"other.Entry", {integer("key")}});
    PropsetSchemaField field;
    field.name = "entries";
    field.shape = PropsetFieldShape::record_array;
    field.record = 1;
    field.extent = 0;
    field.total_limit = 64;
    manifest.schemas.push_back({"other.Collection", ObjectType::creature, {field}});
    manifest.views.push_back({"take", {}, 0, {2, "other.Entry", {integer("key")}, {"ability", "branch"}}});
    manifest.views.push_back({"withdraw", {}, 0, {2, "other.Entry", {integer("key")}, {"branch", "ability"}}});
    bindings.push_back({WorkbenchSpellRole::known_add, "take", {}, {"branch", "ability"}, "other.Collection", "entries"});
    bindings.push_back({WorkbenchSpellRole::known_remove, "withdraw", {}, {"branch", "ability"}, "other.Collection", "entries"});
    ASSERT_TRUE(select_workbench_spells(bindings, manifest, metadata, resolved, error)) << error;
    EXPECT_EQ(resolved.edits[0].parameters, (std::array<uint32_t, 3>{1, 0, 0}));
    EXPECT_EQ(resolved.edits[1].parameters, (std::array<uint32_t, 3>{0, 1, 0}));
    EXPECT_EQ(resolved.edits[0].schema, 1u);
    EXPECT_EQ(resolved.edits[0].field, 1u);
    const auto editable = resolved;
    bindings.back().field = "missing";
    EXPECT_FALSE(select_workbench_spells(bindings, manifest, metadata, resolved, error));
    EXPECT_EQ(resolved, editable);
    bindings.back().field = "entries";
    manifest.views.back().records.schema = "other.State";
    EXPECT_FALSE(select_workbench_spells(bindings, manifest, metadata, resolved, error));
    EXPECT_EQ(resolved, editable);
    manifest.views.back().records.schema = "other.Entry";
    bindings.pop_back();
    EXPECT_FALSE(select_workbench_spells(bindings, manifest, metadata, resolved, error));
    EXPECT_EQ(resolved, editable);
    bindings.push_back({WorkbenchSpellRole::known_remove, "withdraw", {}, {"branch", "ability"}, "other.Collection", "entries"});
    manifest.views.push_back({"z_prepare", {}, 0, {2, "other.Entry", {integer("key")}, {"modifier", "ability", "branch"}}});
    manifest.views.push_back({"z_remove", {}, 0, {2, "other.Entry", {integer("key")}, {"modifier", "ability", "branch"}}});
    bindings.push_back({WorkbenchSpellRole::prepared_add, "z_prepare", {}, {"branch", "ability", "modifier"}, "other.Collection", "entries"});
    bindings.push_back({WorkbenchSpellRole::prepared_remove, "z_remove", {}, {"branch", "ability", "modifier"}, "other.Collection", "entries"});
    ASSERT_TRUE(select_workbench_spells(bindings, manifest, metadata, resolved, error)) << error;
    EXPECT_EQ(resolved.edits[2].parameters, (std::array<uint32_t, 3>{2, 1, 0}));
    const auto prepared = resolved;
    bindings.back().parameters.pop_back();
    EXPECT_FALSE(select_workbench_spells(bindings, manifest, metadata, resolved, error));
    EXPECT_EQ(resolved, prepared);
    ASSERT_TRUE(select_workbench_spells({}, manifest, metadata, resolved, error)) << error;
    EXPECT_EQ(resolved, WorkbenchSpellSelection{});
}

TEST_F(WorkbenchSpellsTest, CustomStringsRemainOwnedAfterTheirServiceIsUnloaded)
{
    ASSERT_TRUE(kernel::strings().load_custom_tlk(nw::test::dedicated_dialog_tlk().value()));
    scope_exit cleanup([] { kernel::strings().unload_custom_tlk(); });
    constexpr int32_t label = 0x01001000;
    complete(label);
    input[0].results[0].pages[0].integers[4] = label;
    input[0].results[1].pages[0].integers[0] = label;
    ASSERT_TRUE(build()) << error;
    const std::string name = kernel::strings().get(label);
    EXPECT_EQ(output.text_view(output.classes[0].name), name);
    EXPECT_EQ(output.text_view(output.metamagic[0].name), name);
    EXPECT_EQ(output.text_view(output.rows[0].name), name);
    kernel::strings().unload_custom_tlk();
    EXPECT_EQ(output.text_view(output.rows[0].name), name);
}

TEST(WorkbenchSpellDeclarations, InstalledAndAlternateBindingsAreOwnedAndStrict)
{
    auto& rt = kernel::runtime();
    rt.add_module_path("stdlib/toolset");
    std::string error;
    std::vector<WorkbenchSpellBinding> output;
    ASSERT_TRUE(load_workbench_spell_bindings(rt, "toolset.ui", output, error)) << error;
    ASSERT_EQ(output.size(), 8u);
    EXPECT_EQ(output.front().source, "creature_spell_classes");
    const auto shipped = output;
    const std::string shape = "type Binding { role: string; source: string; columns: array!(string); parameters: array!(string); };\n";
    const auto load = [&](std::string_view name, std::string_view body) {
        return rt.load_module_from_source(name, shape + "fn __toolset_spell_bindings_v1(): array!(Binding) { " + std::string{body} + " }");
    };
    ASSERT_NE(load("test.spell_empty", "return {};"), nullptr);
    ASSERT_TRUE(load_workbench_spell_bindings(rt, "test.spell_empty", output, error)) << error;
    EXPECT_TRUE(output.empty());
    output = shipped;
    ASSERT_NE(load("test.spell_bad", R"(return {Binding {role = "classes", source = "branches", columns = {"key"}, parameters = {}}};)"), nullptr);
    EXPECT_FALSE(load_workbench_spell_bindings(rt, "test.spell_bad", output, error));
    EXPECT_EQ(output, shipped);
    ASSERT_NE(load("test.spell_other", R"(return {
        Binding {role = "classes", source = "branches", columns = {"key", "caption", "prepared"}, parameters = {}},
        Binding {role = "modifiers", source = "modes", columns = {"mode", "caption"}, parameters = {}},
        Binding {role = "state", source = "selected", columns = {"key", "tier", "uses", "owned"}, parameters = {"track", "flavor"}},
        Binding {role = "definitions", source = "abilities", columns = {"caption"}, parameters = {}}};)"),
        nullptr);
    ASSERT_TRUE(load_workbench_spell_bindings(rt, "test.spell_other", output, error)) << error;
    rt.gc()->collect_full();
    EXPECT_EQ(output.front().source, "branches");
    EXPECT_EQ(output[2].parameters, (std::vector<std::string>{"track", "flavor"}));
    const auto previous = output;
    ASSERT_NE(rt.load_module_from_source("test.spell_wrong_shape", R"(
        type Binding { role: string; source: string; columns: int; parameters: array!(string); };
        fn __toolset_spell_bindings_v1(): array!(Binding) { return {}; }
    )"),
        nullptr);
    EXPECT_FALSE(load_workbench_spell_bindings(rt, "test.spell_wrong_shape", output, error));
    EXPECT_EQ(output, previous);
}

TEST(WorkbenchSpellPresentation, BoundedChoicesAndRowsRejectWithoutReplacingPriorOutput)
{
    const ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    const std::array classes{CreatureSpellChoiceData{71, -1, true}};
    const std::array modifiers{CreatureSpellChoiceData{5, -1, false}};
    CreatureSpellViewSnapshot choices, output;
    std::string error;
    ASSERT_TRUE(build_creature_spell_choices(classes, modifiers, owner, -1, -1, true, choices, error)) << error;
    const std::array rows{CreatureSpellRowData{7, -1, 1, 2, true}};
    ASSERT_TRUE(build_creature_spell_rows(rows, choices, output, error)) << error;
    const auto expected = output;
    std::vector<CreatureSpellChoiceData> oversized(65537);
    EXPECT_FALSE(build_creature_spell_choices(oversized, modifiers, owner, -1, -1, true, output, error));
    compare(output, expected);
    std::vector<CreatureSpellRowData> many(65537);
    EXPECT_FALSE(build_creature_spell_rows(many, choices, output, error));
    compare(output, expected);
    auto invalid = rows;
    invalid[0].level = -1;
    EXPECT_FALSE(build_creature_spell_rows(invalid, choices, output, error));
    compare(output, expected);
    const std::array repeated{rows[0], rows[0]};
    EXPECT_FALSE(build_creature_spell_rows(repeated, choices, output, error));
    compare(output, expected);
    auto invalid_choices = choices;
    invalid_choices.classes[0].name.offset = UINT32_MAX;
    EXPECT_FALSE(build_creature_spell_rows(rows, invalid_choices, output, error));
    compare(output, expected);
}
} // namespace

TEST(WorkbenchSpellsParity, EveryOfferedNativeSelectionMatchesAfterObjectsAreDestroyed)
{
    using namespace nw;
    using namespace nw::server;
    using namespace nw::smalls;
    using namespace nw::toolset;
    ASSERT_TRUE(kernel::load_module("test_data/user/modules/DockerDemo.mod"));
    auto& runtime = kernel::runtime();
    runtime.add_module_path("stdlib/toolset");
    std::string error;
    std::vector<WorkbenchSpellBinding> bindings;
    ASSERT_TRUE(load_workbench_spell_bindings(runtime, "toolset.ui", bindings, error)) << error;
    std::vector<ProfileRecordView> declarations;
    ASSERT_TRUE(runtime.profile_record_views(declarations, error)) << error;
    PropsetViewBindings exports;
    std::vector<PropsetAssignmentDefinition> assignments;
    ASSERT_TRUE(runtime.profile_propset_assignments(assignments, error)) << error;
    ASSERT_TRUE(declare_propset_views(runtime, 7, 9, {}, exports, error, declarations, assignments)) << error;
    const auto manifest = exports.fields().manifest();
    RuleCatalogues frozen;
    ASSERT_TRUE(freeze_profile_rule_catalogues(runtime, 7, 77, frozen, error)) << error;
    RuleCatalogueManifestView metadata;
    const ViewContext context{7, 1, 10};
    ASSERT_TRUE(describe_rule_catalogue_manifests({&frozen, 1}, {&context, 1}, {&metadata, 1}, error)) << error;
    WorkbenchSpellSelection selected;
    ASSERT_TRUE(select_workbench_spells(bindings, manifest, metadata, selected, error)) << error;
    RuleCatalogueCache cache;
    ViewSnapshot received = metadata;
    const ViewTransferKey key{ViewKind::rule_catalogue_manifest, context};
    ASSERT_TRUE(install_rule_catalogue_manifests({&key, 1}, {&received, 1}, {&cache, 1}, error)) << error;
    const auto total = metadata.catalogues[selected.catalogue - 1].total;
    for (uint32_t page = 0; page < (total + 127) / 128; ++page) {
        const RuleCatalogueRequest request{7, 77, selected.catalogue, page};
        const ViewContext page_context{7, page + 2, 10};
        RuleCataloguePagesView source;
        ASSERT_TRUE(capture_rule_catalogue_pages(frozen, PropsetClient::toolset, {&selected.catalogue, 1}, {&request, 1}, page_context, 1, source, error)) << error;
        const ViewTransferKey page_key{ViewKind::rule_catalogue_pages, page_context};
        received = source;
        ASSERT_TRUE(install_rule_catalogue_pages(page_key, {&request, 1}, received, cache, error)) << error;
    }
    size_t combinations = 0, state_rows = 0;
    for (const auto fixture : {"wizard_pm.utc", "sorcrdd.utc", "pl_agent_001.utc.json"}) {
        SCOPED_TRACE(fixture);
        auto* area = kernel::objects().make<Area>();
        ASSERT_NE(area, nullptr);
        const auto scope = area->handle();
        const auto cleanup = create_scope_exit([&] { if (auto* owned = kernel::objects().get<Area>(scope)) { owned->clear(); kernel::objects().destroy(scope); } });
        auto* actor = kernel::objects().load_file<Creature>(std::string{"test_data/user/development/"} + fixture);
        ASSERT_NE(actor, nullptr);
        const auto owner = actor->handle();
        area->creatures.push_back(actor);
        kernel::objects().components().get_or_create_spatial(owner)->area = scope.id;
        CreatureSpellViewSnapshot local;
        build_creature_spell_rows(runtime, owner, -1, -1, local);
        ASSERT_EQ(local.status, CreatureSpellViewStatus::ready) << local.diagnostic;
        ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1, scope};
        request.source_sequence = 11;
        request.propset_generation = 9;
        request.manifest_subscription = 5;
        request.catalogue_generation = 77;
        request.records = {{owner, selected.classes, 2, {}}, {owner, selected.modifiers, 2, {}}};
        InformationRecordsView choices;
        ASSERT_TRUE(capture_workspace_information_records(manifest, request, {7, 20, 11}, choices, error)) << error;
        CreatureSpellViewSnapshot offered;
        ASSERT_TRUE(build_workbench_spell_choices(bindings, manifest, metadata, owner, {&choices, 1}, -1, -1, offered, error)) << error;
        EXPECT_EQ(offered.selected_class, local.selected_class);
        EXPECT_EQ(offered.selected_metamagic, local.selected_metamagic);
        EXPECT_EQ(offered.classes.size(), local.classes.size());
        struct Case {
            InformationRecordsView state;
            CreatureSpellViewSnapshot expected;
        };
        std::vector<Case> cases;
        for (const auto& class_ : local.classes) {
            for (const auto& modifier : local.metamagic) {
                Case next;
                build_creature_spell_rows(runtime, owner, class_.value, modifier.value, next.expected);
                ASSERT_EQ(next.expected.status, CreatureSpellViewStatus::ready) << next.expected.diagnostic;
                std::vector<int32_t> arguments(2);
                arguments[selected.parameters[0]] = class_.value;
                arguments[selected.parameters[1]] = modifier.value;
                request.records = {{owner, selected.state, 2, arguments}};
                ASSERT_TRUE(capture_workspace_information_records(manifest, request, {7, 21 + cases.size(), 11}, next.state, error)) << error;
                state_rows += next.state.results[0].total;
                cases.push_back(std::move(next));
                ++combinations;
            }
        }
        area->clear();
        kernel::objects().destroy(scope);
        EXPECT_EQ(kernel::objects().get_object_base(owner), nullptr);
        const auto native_count = kernel::objects().object_count();
        CreatureSpellViewSnapshot remote;
        if (cases.empty()) {
            ASSERT_TRUE(build_workbench_spells(bindings, manifest, cache, owner, {&choices, 1}, remote, error)) << error;
            compare(remote, local);
            EXPECT_TRUE(remote.read_only);
        }
        for (const auto& item : cases) {
            const std::array input{choices, item.state};
            ASSERT_TRUE(build_workbench_spells(bindings, manifest, cache, owner, input, remote, error)) << error;
            compare(remote, item.expected);
            EXPECT_TRUE(remote.read_only);
            if (!remote.rows.empty()) {
                const std::string query{remote.text_view(remote.rows.front().name)};
                std::vector<uint32_t> expected, actual;
                filter_creature_spell_rows(item.expected, query, -1, expected);
                filter_creature_spell_rows(remote, query, -1, actual);
                EXPECT_EQ(actual, expected);
            }
        }
        EXPECT_EQ(kernel::objects().object_count(), native_count);
    }
    RecordProperty("selections", static_cast<int>(combinations));
    RecordProperty("selected_rows", static_cast<int>(state_rows));
    RecordProperty("catalogue_rows", static_cast<int>(total));
}

TEST(WorkbenchSpellPresentation, OversizedLocalizedTextPreservesThePriorRows)
{
    using namespace nw;
    using namespace nw::toolset;
    const auto name = "rollnw-spell-label-" + server::detail::workspace_random_token();
    const auto root = std::filesystem::temp_directory_path() / name;
    std::filesystem::create_directories(root);
    const auto path = root / (name + ".tlk");
    scope_exit cleanup([&] { kernel::strings().unload_custom_tlk(); std::filesystem::remove_all(root); });
    Tlk tlk{nw::test::dedicated_dialog_tlk().value()};
    tlk.set(4096, std::string(8192, 'a'));
    tlk.save_as(path);
    ASSERT_TRUE(kernel::strings().load_custom_tlk(path));
    ASSERT_EQ(kernel::strings().get(Tlk::custom_flag | 4096).size(), 8192u);
    const ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    const std::array classes{CreatureSpellChoiceData{71, -1, true}};
    const std::array modifiers{CreatureSpellChoiceData{5, -1, false}};
    CreatureSpellViewSnapshot choices, output;
    std::string error;
    ASSERT_TRUE(build_creature_spell_choices(classes, modifiers, owner, -1, -1, true, choices, error)) << error;
    const std::array initial{CreatureSpellRowData{7, -1, 1, 2, true}};
    ASSERT_TRUE(build_creature_spell_rows(initial, choices, output, error)) << error;
    const auto expected = output;
    std::vector<CreatureSpellRowData> rows;
    for (int32_t i = 0; i < 3000; ++i) {
        rows.push_back({i, int32_t(Tlk::custom_flag | 4096), 1, 0, false});
    }
    EXPECT_FALSE(build_creature_spell_rows(rows, choices, output, error));
    EXPECT_NE(error.find("budget"), error.npos) << error;
    compare(output, expected);
}
