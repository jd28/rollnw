#include "../tools/client/workbench_catalogues.hpp"
#include "test_nwn_root.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::toolset;
using namespace nw::smalls;

class WorkbenchCataloguesTest : public ::testing::Test {
protected:
    WorkbenchCatalogueBinding binding{ObjectWorkbenchSurface::feats, "learned", "ranks", "title"};
    ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    PropsetManifest fields{7, 2, {{"other.State", ObjectType::creature, {{"assignments", PropsetPrimitive::integer, PropsetFieldShape::dynamic_array, 0, 65536, {{PropsetTypeKind::primitive, "int"}}}}}},
        {{"learned", {{1, 1, PropsetClient::shared}}}}};
    RuleCatalogueManifestView metadata{{7, 1, 9}, 77, {{"ranks", "other.Record", PropsetClient::toolset, LanguageID::invalid, 260, {{"id", "int", "int", DataValueType::integer}, {"title", "int", "int", DataValueType::integer}}}}};
    RuleCatalogueCache cache;
    std::vector<PropsetBaseline> states;
    CreatureFeatViewSnapshot output;
    std::string error;

    void SetUp() override
    {
        ViewSnapshot received = metadata;
        const ViewTransferKey key{ViewKind::rule_catalogue_manifest, metadata.context};
        ASSERT_TRUE(install_rule_catalogue_manifests({&key, 1}, {&received, 1}, {&cache, 1}, error)) << error;
        for (uint32_t page = 0; page < 3; ++page) {
            PropsetBaseline state;
            state.world = 7;
            state.generation = 2;
            state.source_sequence = 11;
            state.catalogue_generation = 77;
            const uint32_t first = page * 128, count = std::min(128u, 260 - first);
            state.fields = {{{owner, 1, 1}, PropsetPrimitive::integer, true, 260, first, 0, count}};
            for (uint32_t i = 0; i < count; ++i) {
                state.integers.push_back((first + i) * 3 + 2);
            }
            states.push_back(std::move(state));
        }
        output.object = owner;
        output.text = "preserved";
    }
    void acquire(uint32_t page)
    {
        RuleCataloguePagesView source{{7, 2 + page, 9}, 77, 1, {{1, page}}};
        source.pages[0].integers = states[page].integers;
        std::ranges::reverse(source.pages[0].integers); // Keys are not physical row positions.
        source.pages[0].integers.insert(source.pages[0].integers.end(), states[page].integers.size(), INT32_MAX);
        ViewSnapshot received = source;
        const ViewTransferKey key{ViewKind::rule_catalogue_pages, source.context};
        const RuleCatalogueRequest request{7, 77, 1, page};
        ASSERT_TRUE(install_rule_catalogue_pages(key, {&request, 1}, received, cache, error)) << error;
    }
    void complete()
    {
        for (uint32_t i = 0; i < 3; ++i) {
            acquire(i);
        }
    }
    bool build(std::string_view query = {})
    {
        return build_workbench_catalogue_feats(binding, fields, cache, owner, states, query, output, error);
    }
};

TEST_F(WorkbenchCataloguesTest, CompleteSparseDefinitionsAndAssignmentPagesProduceSortedOwnedRows)
{
    complete();
    for (auto& state : states) {
        std::ranges::reverse(state.integers);
    }
    ASSERT_TRUE(build()) << error;
    EXPECT_TRUE(output.read_only);
    EXPECT_EQ(output.assigned_count, 260u);
    ASSERT_EQ(output.rows.size(), 260u);
    for (size_t i = 0; i < output.rows.size(); ++i) {
        const auto& row = output.rows[i];
        EXPECT_TRUE(row.assigned);
        EXPECT_EQ(output.text_view(row.name), "Feat " + std::to_string(row.feat_id));
        if (i) { EXPECT_LT(output.text_view(output.rows[i - 1].name), output.text_view(row.name)); }
    }
    ASSERT_TRUE(build("fEAt 5")) << error;
    EXPECT_GT(output.rows.size(), 0u);
    EXPECT_LT(output.rows.size(), 128u);
    EXPECT_EQ(output.assigned_count, 260u);
    for (const auto& row : output.rows) {
        EXPECT_TRUE(output.text_view(row.name).starts_with("Feat 5"));
    }
    cache = {};
    states.clear();
    EXPECT_GT(output.rows.size(), 0u);
    EXPECT_FALSE(build());
    EXPECT_TRUE(output.read_only);
}

TEST_F(WorkbenchCataloguesTest, IncompleteCorruptAndStaleInputsPreserveThePreviousPresentation)
{
    acquire(0);
    EXPECT_FALSE(build());
    EXPECT_EQ(output.text, "preserved");
    acquire(1);
    acquire(2);
    ASSERT_TRUE(build()) << error;
    const auto retained = output.text;
    const auto original = states;
    for (int mode = 0; mode < 13; ++mode) {
        states = original;
        if (mode == 0) { states.pop_back(); }
        if (mode == 1) { ++states[1].source_sequence; }
        if (mode == 2) { ++states[1].catalogue_generation; }
        if (mode == 3) { ++states[1].generation; }
        if (mode == 4) { ++states[1].world; }
        if (mode == 5) { ++states[1].fields[0].target.owner.version; }
        if (mode == 6) { states[1].fields[0].first = 0; }
        if (mode == 7) { --states[1].fields[0].total; }
        if (mode == 8) { states[1].integers[0] = -1; }
        if (mode == 9) { states[1].integers[0] = 1; }
        if (mode == 10) { states[1].integers[0] = states[0].integers[0]; }
        if (mode == 11) { states[0].fields[0].present = false; }
        if (mode == 12) { states.clear(); }
        EXPECT_FALSE(build()) << mode;
        EXPECT_FALSE(error.empty()) << mode;
        EXPECT_EQ(output.text, retained) << mode;
        EXPECT_EQ(output.rows.size(), 260u) << mode;
    }
}

TEST_F(WorkbenchCataloguesTest, EmptyCatalogueAndPresentEmptyAssignmentsAreComplete)
{
    cache = {};
    metadata.catalogues[0].total = 0;
    ViewSnapshot received = metadata;
    const ViewTransferKey key{ViewKind::rule_catalogue_manifest, metadata.context};
    ASSERT_TRUE(install_rule_catalogue_manifests({&key, 1}, {&received, 1}, {&cache, 1}, error)) << error;
    states.resize(1);
    states[0].fields[0].total = states[0].fields[0].count = 0;
    states[0].integers.clear();
    acquire(0);
    ASSERT_TRUE(build()) << error;
    EXPECT_TRUE(output.read_only);
    EXPECT_EQ(output.status, CreatureFeatViewStatus::ready);
    EXPECT_TRUE(output.rows.empty());
    EXPECT_EQ(output.assigned_count, 0u);
}

TEST_F(WorkbenchCataloguesTest, BindingResolutionUsesDeclaredNamesAndRejectsIncompatibleMetadata)
{
    WorkbenchCatalogueSelection result;
    ASSERT_TRUE(select_workbench_catalogues({&binding, 1}, fields, metadata, {&result, 1}, error)) << error;
    EXPECT_EQ(result.schema, 1u);
    EXPECT_EQ(result.field, 1u);
    EXPECT_EQ(result.catalogue, 1u);
    EXPECT_EQ(result.label_column, 1u);
    for (int mode = 0; mode < 8; ++mode) {
        auto bad = binding;
        auto schema = fields;
        auto rules = metadata;
        if (mode == 0) { bad.view = "missing"; }
        if (mode == 1) { bad.catalogue = "missing"; }
        if (mode == 2) { bad.label_strref = "missing"; }
        if (mode == 3) { bad.surface = ObjectWorkbenchSurface::spells; }
        if (mode == 4) { schema.views[0].fields[0].clients = PropsetClient::game; }
        if (mode == 5) { rules.catalogues[0].clients = PropsetClient::game; }
        if (mode == 6) { schema.schemas[0].fields[0].shape = PropsetFieldShape::scalar; }
        if (mode == 7) { rules.catalogues[0].columns[1].type = DataValueType::string; }
        EXPECT_FALSE(select_workbench_catalogues({&bad, 1}, schema, rules, {&result, 1}, error)) << mode;
        EXPECT_EQ(result.label_column, 1u);
    }
    EXPECT_TRUE(select_workbench_catalogues({}, fields, metadata, {}, error));
}

TEST(WorkbenchCatalogueDeclarations, ShippedAndUnrelatedUiDeclarationsAreOwnedAndStrict)
{
    auto& rt = kernel::runtime();
    rt.add_module_path("stdlib/toolset");
    std::string error;
    std::vector<WorkbenchCatalogueBinding> output;
    ASSERT_TRUE(load_workbench_catalogue_bindings(rt, "toolset.ui", output, error)) << error;
    ASSERT_EQ(output.size(), 1u);
    EXPECT_EQ(output.front().catalogue, "creature.feats");
    const auto shipped = output;
    const auto source = R"(
        type Binding { surface: string; view: string; catalogue: string; label_strref: string; };
        fn __toolset_catalogue_bindings_v1(): array!(Binding) {
            return {Binding {surface = "feats", view = "learned", catalogue = "ranks", label_strref = "title"}};
        }
    )";
    ASSERT_NE(rt.load_module_from_source("test.catalogue_binding", source), nullptr);
    ASSERT_TRUE(load_workbench_catalogue_bindings(rt, "test.catalogue_binding", output, error)) << error;
    EXPECT_EQ(output.front().catalogue, "ranks");
    ASSERT_NE(rt.load_module_from_source("test.empty_catalogue_binding", R"(
        type Binding { surface: string; view: string; catalogue: string; label_strref: string; };
        fn __toolset_catalogue_bindings_v1(): array!(Binding) { return {}; }
    )"),
        nullptr);
    ASSERT_TRUE(load_workbench_catalogue_bindings(rt, "test.empty_catalogue_binding", output, error)) << error;
    EXPECT_TRUE(output.empty());
    output = shipped;
    ASSERT_NE(rt.load_module_from_source("test.bad_catalogue_binding", R"(
        type Binding { surface: string; view: string; catalogue: string; label_strref: int; };
        fn __toolset_catalogue_bindings_v1(): array!(Binding) { return {}; }
    )"),
        nullptr);
    EXPECT_FALSE(load_workbench_catalogue_bindings(rt, "test.bad_catalogue_binding", output, error));
    EXPECT_EQ(output, shipped);
}
} // namespace

TEST(WorkbenchCatalogueFeats, LoadedProfileMatchesLocalPresentationWithoutAClientCreature)
{
    using namespace nw;
    using namespace nw::server;
    using namespace nw::smalls;
    using namespace nw::toolset;
    ASSERT_NE(kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto& rt = kernel::runtime();
    rt.add_module_path("stdlib/toolset");
    auto* actor = kernel::objects().load_file<Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    const auto owner = actor->handle();
    scope_exit cleanup([&] { if (kernel::objects().get_object_base(owner)) { kernel::objects().destroy(owner); } });
    CreatureFeatViewSnapshot local;
    build_creature_feat_rows(rt, owner, {}, local);
    ASSERT_EQ(local.status, CreatureFeatViewStatus::ready) << local.diagnostic;
    std::string error;
    std::vector<WorkbenchCatalogueBinding> declarations;
    ASSERT_TRUE(load_workbench_catalogue_bindings(rt, "toolset.ui", declarations, error)) << error;
    ASSERT_EQ(declarations.size(), 1u);
    std::vector<PropsetViewDefinition> exports;
    ASSERT_TRUE(rt.profile_replication_views(exports, error)) << error;
    PropsetViewBindings bindings;
    ASSERT_TRUE(declare_propset_views(rt, 7, 2, exports, bindings, error)) << error;
    RuleCatalogues frozen;
    ASSERT_TRUE(freeze_profile_rule_catalogues(rt, 7, 77, frozen, error)) << error;
    RuleCatalogueManifestView metadata;
    const ViewContext context{7, 1, 11};
    ASSERT_TRUE(describe_rule_catalogue_manifests({&frozen, 1}, {&context, 1}, {&metadata, 1}, error)) << error;
    RuleCatalogueCache cache;
    ViewSnapshot received = metadata;
    const ViewTransferKey key{ViewKind::rule_catalogue_manifest, context};
    ASSERT_TRUE(install_rule_catalogue_manifests({&key, 1}, {&received, 1}, {&cache, 1}, error)) << error;
    WorkbenchCatalogueSelection selected;
    ASSERT_TRUE(select_workbench_catalogues(declarations, bindings.fields().manifest(), metadata, {&selected, 1}, error)) << error;
    const auto count = metadata.catalogues[selected.catalogue - 1].total;
    ASSERT_GT(count, 128u);
    for (uint32_t page = 0; page < (count + 127) / 128; ++page) {
        const RuleCatalogueRequest request{7, 77, selected.catalogue, page};
        const ViewContext page_context{7, page + 2, 11};
        RuleCataloguePagesView source;
        ASSERT_TRUE(capture_rule_catalogue_pages(frozen, PropsetClient::toolset, {&selected.catalogue, 1}, {&request, 1}, page_context, 1, source, error)) << error;
        const ViewTransferKey page_key{ViewKind::rule_catalogue_pages, page_context};
        received = source;
        ASSERT_TRUE(install_rule_catalogue_pages(page_key, {&request, 1}, received, cache, error)) << error;
    }
    std::vector<PropsetBaseline> states;
    for (uint32_t first = 0;; first += 128) {
        const PropsetViewSelection wanted{owner, selected.view, PropsetClient::toolset, first, 128};
        PropsetCaptureRequest request;
        ASSERT_TRUE(select_propset_views(bindings, 11, {&wanted, 1}, request, error)) << error;
        ASSERT_EQ(request.fields.size(), 1u);
        PropsetReadGrant grant;
        ASSERT_TRUE(grant_propset_fields(bindings.fields(), 11, {&request.fields[0].target, 1}, grant, error)) << error;
        PropsetBaseline captured;
        ASSERT_TRUE(capture_propset_baselines(rt, bindings.fields(), grant, {&request, 1}, 11, {&captured, 1}, error)) << error;
        captured.catalogue_generation = 77;
        states.push_back(std::move(captured));
        if (first + 128 >= states.back().fields[0].total) { break; }
    }
    CreatureFeatViewSnapshot local_filtered;
    ASSERT_FALSE(local.rows.empty());
    const std::string query{local.text_view(local.rows.front().name)};
    build_creature_feat_rows(rt, owner, query, local_filtered);
    kernel::objects().destroy(owner);
    CreatureFeatViewSnapshot remote;
    for (const auto& filter : {std::string{}, query}) {
        ASSERT_TRUE(build_workbench_catalogue_feats(declarations[0], bindings.fields().manifest(), cache, owner, states, filter, remote, error)) << error;
        const auto& expected = filter.empty() ? local : local_filtered;
        ASSERT_EQ(remote.rows.size(), expected.rows.size());
        EXPECT_EQ(remote.assigned_count, expected.assigned_count);
        EXPECT_TRUE(remote.read_only);
        for (size_t i = 0; i < remote.rows.size(); ++i) {
            EXPECT_EQ(remote.rows[i].feat_id, expected.rows[i].feat_id);
            EXPECT_EQ(remote.rows[i].assigned, expected.rows[i].assigned);
            EXPECT_EQ(remote.text_view(remote.rows[i].name), expected.text_view(expected.rows[i].name));
        }
    }
    RecordProperty("catalogue_rows", static_cast<int>(count));
    RecordProperty("assignment_pages", static_cast<int>(states.size()));
    EXPECT_EQ(kernel::objects().get_object_base(owner), nullptr);
}

TEST(WorkbenchCatalogueFeats, InstalledCustomStringsAreOwnedAndOversizedInputsReject)
{
    using namespace nw;
    using namespace nw::toolset;
    ASSERT_TRUE(kernel::strings().load_custom_tlk(nw::test::dedicated_dialog_tlk().value()));
    scope_exit cleanup([] { kernel::strings().unload_custom_tlk(); });
    const ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    const std::array definitions{CreatureFeatDefinition{2, 0x01001000}, CreatureFeatDefinition{5, INT32_MAX}};
    const std::array assigned{5u};
    CreatureFeatViewSnapshot output;
    std::string error;
    ASSERT_TRUE(build_creature_feat_rows(definitions, assigned, owner, {}, true, output, error)) << error;
    const auto named = std::ranges::find(output.rows, 2u, &CreatureFeatRow::feat_id);
    ASSERT_NE(named, output.rows.end());
    const std::string name{output.text_view(named->name)};
    EXPECT_EQ(name, kernel::strings().get(0x01001000));
    kernel::strings().unload_custom_tlk();
    EXPECT_EQ(output.text_view(named->name), name);
    const auto before = output.text;
    std::vector<CreatureFeatDefinition> oversized(65537);
    EXPECT_FALSE(build_creature_feat_rows(oversized, assigned, owner, {}, true, output, error));
    EXPECT_EQ(output.text, before);
}
