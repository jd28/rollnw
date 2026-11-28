#include "object_document.hpp"
#include "object_workbench_view.hpp"
#include "workbench_titles.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::smalls;
using namespace nw::toolset;

const std::string shape = R"(
type Binding { view: string; column: string; language: string; };
fn __toolset_title_bindings_v1(): array!(Binding) { return {
)";
const std::string entry = R"(Binding {view = "heading", column = "caption", language = "locale"})";

TEST(WorkbenchTitleDeclarations, InstalledAlternateAndEmptyBindingsOwnTheirNames)
{
    auto& runtime = kernel::runtime();
    runtime.add_module_path("stdlib/toolset");
    std::vector<WorkbenchTitleBinding> output;
    std::string error;
    ASSERT_TRUE(load_workbench_title_bindings(runtime, "toolset.ui", output, error)) << error;
    EXPECT_EQ(output, (std::vector<WorkbenchTitleBinding>{{"authored_object_titles", "title", "language"}}));
    ASSERT_NE(runtime.load_module_from_source("test.title_other", shape + entry + "}; }"), nullptr);
    ASSERT_TRUE(load_workbench_title_bindings(runtime, "test.title_other", output, error)) << error;
    EXPECT_EQ(output, (std::vector<WorkbenchTitleBinding>{{"heading", "caption", "locale"}}));
    const auto retained = output;
    ASSERT_NE(runtime.load_module_from_source("test.title_empty", shape + "}; }"), nullptr);
    ASSERT_TRUE(load_workbench_title_bindings(runtime, "test.title_empty", output, error)) << error;
    EXPECT_TRUE(output.empty());
    EXPECT_EQ(retained[0].column, "caption");
}

TEST(WorkbenchTitleDeclarations, InvalidHooksPreservePreviousBindingWithContext)
{
    auto& runtime = kernel::runtime();
    std::string error;
    const std::vector<WorkbenchTitleBinding> previous{{"previous", "text", "locale"}};
    const std::array sources{
        std::string{"fn unrelated(): int { return 1; }"},
        std::string{"fn __toolset_title_bindings_v1(): int { return 1; }"},
        std::string{"fn __toolset_title_bindings_v1(): array!(int) { return {}; }"},
        std::string{R"(type Binding {view: string; column: int; language: string; };
            fn __toolset_title_bindings_v1(): array!(Binding) { return {}; })"},
        shape + entry + "," + entry + "}; }",
        shape + R"(Binding {view = "", column = "x", language = "x"})" + "}; }"};
    for (size_t i = 0; i < sources.size(); ++i) {
        const auto module = "test.title_bad_" + std::to_string(i);
        ASSERT_NE(runtime.load_module_from_source(module, sources[i]), nullptr);
        auto output = previous;
        EXPECT_FALSE(load_workbench_title_bindings(runtime, module, output, error));
        EXPECT_EQ(output, previous);
        EXPECT_NE(error.find(module), std::string::npos) << error;
    }
}

class WorkbenchTitles : public ::testing::Test {
protected:
    ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    ObjectHandle scope{ObjectID{40000}, ObjectType::area, 7};
    std::vector<WorkbenchTitleBinding> bindings{{"heading", "caption", "locale"}};
    PropsetManifest manifest{7, 9, {}, {{"heading", {}, 0, {3, "other.Heading", {{"assets", "resref[2]", "resref", DataValueType::resref, true, 2}, {"unused", "string", "string", DataValueType::string}, {"caption", "string", "string", DataValueType::string}}, {"locale"}}}}};
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1, scope};
    InformationRecordsView input;
    std::array<std::string, 2> output{"preserved one", "preserved two"};
    std::string error;
    void SetUp() override
    {
        request.source_sequence = 11;
        request.propset_generation = 9;
        request.manifest_subscription = 5;
        request.catalogue_generation = 77;
        request.records.resize(2);
        const std::array owners{owner, scope};
        ASSERT_TRUE(select_workbench_titles(bindings, manifest, owners, LanguageID::french, request.records, error)) << error;
        input = {{7, 6, 11}, scope, 9, 5, 77, {}};
        for (size_t i = 0; i < owners.size(); ++i) {
            input.results.push_back({request.records[i], 1, {{{}, {}, {}, {"asset_a", "asset_b", "not the title", i ? "Remote area" : "Remote <Creature>"}}}});
        }
        std::string encoded;
        ASSERT_TRUE(encode_information_records({&input, 1}, {&encoded, 1}, error)) << error;
        const std::string_view wire = encoded;
        ASSERT_TRUE(decode_information_records({&wire, 1}, {&input, 1}, error)) << error;
    }
    bool build() { return build_workbench_titles(bindings, manifest, request, input, output, error); }
};

TEST_F(WorkbenchTitles, AlternateTypedColumnsReachTheExistingWorkbenchWithoutNativeOwners)
{
    ASSERT_FALSE(kernel::objects().valid(owner));
    const auto objects = kernel::objects().object_count();
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(output, (std::array<std::string, 2>{"Remote <Creature>", "Remote area"}));
    WorkspaceState workspace;
    workspace.open_area_tab("remote.are.json", "Remote area");
    workspace.read_only = true;
    ObjectWorkbenchViewState workbench;
    const ObjectInspection details{{owner, ObjectInspectionSurface::details, LanguageID::french}, {{"group", "Nom", "unrelated detail"}}};
    ASSERT_TRUE(publish_object_workbench_inspections({&details, 1}, output[0], workbench, workspace, error)) << error;
    EXPECT_EQ(workbench.object_title, "Remote <Creature>");
    EXPECT_TRUE(workbench.object_details.external);
    EXPECT_EQ(workbench.object_details.object, owner);
    EXPECT_EQ(kernel::objects().object_count(), objects);
    EXPECT_EQ(workspace.undo_count(), 0u);
    input = {};
    EXPECT_EQ(workbench.object_title, "Remote <Creature>");
}

class WorkbenchTitleReplies : public WorkbenchTitles, public ::testing::WithParamInterface<int> { };
TEST_P(WorkbenchTitleReplies, MalformedStaleAndWrongSelectionsPreservePriorTitles)
{
    const auto previous = output;
    switch (GetParam()) {
    case 0:
        ++input.context.world;
        break;
    case 1:
        ++input.context.sequence;
        break;
    case 2:
        ++input.generation;
        break;
    case 3:
        ++input.manifest_subscription;
        break;
    case 4:
        ++input.catalogue_generation;
        break;
    case 5:
        ++input.scope.version;
        break;
    case 6:
        ++input.results[1].selection.owner.version;
        break;
    case 7:
        input.results[1].selection.arguments[0] = int(LanguageID::english);
        break;
    case 8:
        input.results[1].pages[0].strings.pop_back();
        break;
    case 9:
        input.results[1].pages[0].strings.back().push_back('\0');
        break;
    case 10:
        input.results[1].pages[0].strings.back() = std::string(1, char(0xff));
        break;
    case 11:
        input.results[1].pages[0].strings.back().assign(16385, 'x');
        break;
    case 12:
        input.results[1].total = 0;
        input.results[1].pages[0].strings.clear();
        break;
    case 13:
        input.results[1].total = 2;
        input.results[1].pages[0].strings.resize(8);
        break;
    case 14:
        std::swap(input.results[0], input.results[1]);
        break;
    case 15:
        input.results.pop_back();
        break;
    case 16:
        request.records[1].arguments[0] = input.results[1].selection.arguments[0] = -1;
        break;
    }
    EXPECT_FALSE(build()) << GetParam();
    EXPECT_EQ(output, previous);
    EXPECT_NE(error.find("[ec]"), std::string::npos) << error;
}
INSTANTIATE_TEST_SUITE_P(ReceivedTitles, WorkbenchTitleReplies, ::testing::Range(0, 17));

TEST_F(WorkbenchTitles, InvalidBindingsAndOwnerBatchesDoNotReplaceSelections)
{
    const auto previous = request.records;
    const std::array owners{owner, scope};
    const auto original_bindings = bindings;
    const auto original_manifest = manifest;
    for (int mode = 0; mode < 12; ++mode) {
        bindings = original_bindings;
        manifest = original_manifest;
        if (mode == 0) { bindings.clear(); }
        if (mode == 1) { bindings.push_back(bindings[0]); }
        if (mode == 2) { bindings[0].view = "missing"; }
        if (mode == 3) { bindings[0].column = "missing"; }
        if (mode == 4) { bindings[0].language = "different"; }
        if (mode == 5) { bindings[0].view.assign(257, 'x'); }
        if (mode == 6) { bindings[0].view = std::string(1, char(0xff)); }
        if (mode == 7) { bindings[0].column.push_back('\0'); }
        if (mode == 8) { manifest.views[0].records.columns.back().fixed_array = true; }
        if (mode == 9) { manifest.views[0].records.columns.back() = {"caption", "int", "int", DataValueType::integer}; }
        if (mode == 10) { manifest.views[0].records.clients = 1; }
        if (mode == 11) { manifest.views[0].records.parameters.push_back("extra"); }
        EXPECT_FALSE(select_workbench_titles(bindings, manifest, owners, LanguageID::french, request.records, error)) << mode;
        EXPECT_EQ(request.records, previous);
    }
    bindings = original_bindings;
    manifest = original_manifest;
    const std::array repeated{owner, owner};
    EXPECT_FALSE(select_workbench_titles(bindings, manifest, repeated, LanguageID::french, request.records, error));
    EXPECT_FALSE(select_workbench_titles(bindings, manifest, owners, LanguageID::invalid, request.records, error));
    EXPECT_FALSE(select_workbench_titles(bindings, manifest, {owners.data(), 1}, LanguageID::french, request.records, error));
    EXPECT_EQ(request.records, previous);
    std::vector<ObjectHandle> many(17, owner);
    std::vector<InformationRecordSelection> selections(17);
    EXPECT_FALSE(select_workbench_titles(bindings, manifest, many, LanguageID::english, selections, error));
}

class WorkbenchTitleParity : public ::testing::Test {
protected:
    std::vector<ObjectHandle> owners;
    std::vector<WorkbenchTitleBinding> bindings;
    PropsetManifest manifest;
    std::string error;
    void SetUp() override
    {
        ASSERT_TRUE(kernel::load_module("test_data/user/modules/DockerDemo.mod"));
        auto& rt = kernel::runtime();
        rt.add_module_path("stdlib/toolset");
        ASSERT_TRUE(load_workbench_title_bindings(rt, "toolset.ui", bindings, error)) << error;
        std::vector<ProfileRecordView> declarations;
        ASSERT_TRUE(rt.profile_record_views(declarations, error)) << error;
        PropsetViewBindings exports;
        ASSERT_TRUE(declare_propset_views(rt, 7, 9, {}, exports, error, declarations)) << error;
        manifest = exports.fields().manifest();
    }
    void TearDown() override
    {
        for (const auto owner : owners) {
            kernel::objects().destroy(owner);
        }
    }
    template <typename T>
    T* make()
    {
        auto* result = kernel::objects().make<T>();
        if (result) { owners.push_back(result->handle()); }
        return result;
    }
    ViewInterestMessage request(std::span<const ObjectHandle> selected, LanguageID language = LanguageID::english)
    {
        ViewInterestMessage result{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1, owners.front()};
        if (owners.front().type == ObjectType::module) {
            result.module = owners.front();
            result.area = ObjectHandle{};
        }
        result.source_sequence = 11;
        result.propset_generation = 9;
        result.manifest_subscription = 5;
        result.catalogue_generation = 77;
        result.records.resize(selected.size());
        EXPECT_TRUE(select_workbench_titles(bindings, manifest, selected, language, result.records, error)) << error;
        return result;
    }
    void capture(const ViewInterestMessage& selected, InformationRecordsView& output)
    {
        ASSERT_TRUE(capture_workspace_information_records(manifest, selected, {7, 6, 11}, output, error)) << error;
        std::string encoded;
        ASSERT_TRUE(encode_information_records({&output, 1}, {&encoded, 1}, error)) << error;
        const std::string_view bytes = encoded;
        ASSERT_TRUE(decode_information_records({&bytes, 1}, {&output, 1}, error)) << error;
    }
    std::vector<std::string> titles(LanguageID language = LanguageID::english)
    {
        auto selected = request(owners, language);
        InformationRecordsView received;
        capture(selected, received);
        std::vector<std::string> output(owners.size());
        EXPECT_TRUE(build_workbench_titles(bindings, manifest, selected, received, output, error)) << error;
        return output;
    }
};

TEST_F(WorkbenchTitleParity, AllAreaOwnerTypesAndFallbacksMatchLocalWithoutMaterializingDescriptors)
{
    ASSERT_NE(make<Area>(), nullptr);
    ASSERT_NE(make<Creature>(), nullptr);
    ASSERT_NE(make<Door>(), nullptr);
    ASSERT_NE(make<Encounter>(), nullptr);
    ASSERT_NE(make<Item>(), nullptr);
    ASSERT_NE(make<Placeable>(), nullptr);
    ASSERT_NE(make<Sound>(), nullptr);
    ASSERT_NE(make<Store>(), nullptr);
    ASSERT_NE(make<Trigger>(), nullptr);
    ASSERT_NE(make<Waypoint>(), nullptr);
    auto& rt = kernel::runtime();
    const auto descriptor = rt.type_id("nwn1.propsets.CreatureDescriptor", false);
    rt.free_object_propsets(owners[1]);
    for (int pass = 0; pass < 5; ++pass) {
        for (const auto owner : owners) {
            auto* base = kernel::objects().get_object_base(owner);
            auto& name = base->as_area() ? base->as_area()->name : base->name;
            if (pass == 1) { base->resref = Resref{"selected_resource"}; }
            if (pass == 2) { base->tag = kernel::strings().intern("Selected tag"); }
            if (pass == 3) { name.add(LanguageID::english, "Selected <name>"); }
            if (pass == 4) { name.set_strref(1000); }
        }
        const auto count = kernel::objects().object_count();
        const auto output = titles();
        ASSERT_EQ(output.size(), owners.size());
        for (size_t i = 0; i < owners.size(); ++i) {
            EXPECT_EQ(output[i], live_object_display_name(owners[i]));
        }
        EXPECT_EQ(kernel::objects().object_count(), count);
        EXPECT_NE(rt.find_propset_ref(descriptor, owners[1]).storage, ValueStorage::propset);
    }
}

TEST_F(WorkbenchTitleParity, AuthoredTitlesMatchDetailsWhileRuntimeTitlesRetainOverrides)
{
    auto* area = make<Area>();
    auto* creature = make<Creature>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(creature, nullptr);
    area->name.set_strref(1);
    area->name.add(LanguageID::english, "English area");
    area->name.add(LanguageID::french, "Zone française");
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.title_names", R"(
        from nwn1.propsets import {CreatureDescriptor};
        import core.types as T;
        fn setup(obj: Creature) {
            var d = get_propset!(CreatureDescriptor)(obj);
            d.name_first = T.make_text_ref(1000);
            T.set_text(d.name_first, "First", 0);
            d.name_last = T.make_inline_text_ref("Last", 0);
            T.set_text(d.name_first, "Prénom", 1);
            T.set_text(d.name_last, "Nom", 1);
            T.set_text_override(d.name_first, "Live", 0);
        }
    )"),
        nullptr);
    ASSERT_TRUE(rt.execute_script("test.title_names", "setup", {Value::make_object(creature->handle())}).ok());
    const auto saved = kernel::strings().global_language();
    const auto restore = create_scope_exit([&] { kernel::strings().set_global_language(saved); });
    for (const auto language : {LanguageID::english, LanguageID::french, LanguageID::german}) {
        kernel::strings().set_global_language(language);
        bindings[0].view = "authored_object_titles";
        const auto authored = titles(language);
        std::vector<ObjectInspectionSelection> selections;
        for (auto owner : owners) {
            selections.push_back({owner, ObjectInspectionSurface::details, language});
        }
        std::vector<ObjectInspection> details(owners.size());
        ASSERT_TRUE(rt.profile_object_inspections(selections, details, error)) << error;
        const auto field = [&](size_t index, std::string_view label) {
            for (const auto& row : details[index].rows) {
                if (row.label == label) { return row.value; }
            }
            ADD_FAILURE() << label;
            return std::string{};
        };
        EXPECT_EQ(authored[0], field(0, "Name"));
        EXPECT_EQ(authored[1], field(1, "First Name") + " " + field(1, "Last Name"));
        bindings[0].view = "object_titles";
        const auto output = titles(language);
        for (size_t i = 0; i < owners.size(); ++i) {
            EXPECT_EQ(output[i], live_object_display_name(owners[i]));
        }
        if (language == LanguageID::english) {
            EXPECT_EQ(output[0], "English area");
            EXPECT_EQ(output[1], "Live Last");
            EXPECT_EQ(authored[1], "First Last");
        }
        if (language == LanguageID::french) {
            EXPECT_EQ(output[1], "Prénom Nom");
            EXPECT_EQ(authored[1], "Prénom Nom");
        }
        if (language == LanguageID::german) { EXPECT_EQ(authored[1], "Silence Last"); }
    }
}

TEST_F(WorkbenchTitleParity, ModuleNativeNameAndCopiedRecordsSurviveRuntimeShutdown)
{
    auto* module = make<Module>();
    ASSERT_NE(module, nullptr);
    module->name.add(LanguageID::english, "Authoritative module");
    module->name.set_strref(1000);
    module->ObjectBase::name.add(LanguageID::english, "Wrong base name");
    const auto selected = request(owners);
    InformationRecordsView received;
    ASSERT_NO_FATAL_FAILURE(capture(selected, received));
    kernel::services().shutdown();
    owners.clear();
    std::string output;
    ASSERT_TRUE(build_workbench_titles(bindings, manifest, selected, received, {&output, 1}, error)) << error;
    EXPECT_EQ(output, "Authoritative module");
}

TEST_F(WorkbenchTitleParity, AuthoredTitlesRejectGameAudienceWithoutReplacingPriorRows)
{
    auto* area = make<Area>();
    ASSERT_NE(area, nullptr);
    area->name.add(LanguageID::english, "Selected area");
    auto selected = request(owners);
    InformationRecordsView output;
    ASSERT_NO_FATAL_FAILURE(capture(selected, output));
    const auto previous = output;
    selected.records[0].client = 1;
    EXPECT_FALSE(capture_workspace_information_records(manifest, selected, {7, 6, 11}, output, error));
    EXPECT_EQ(output, previous);
    bindings[0].view = "object_titles";
    selected = request(owners);
    selected.records[0].client = 1;
    ASSERT_NO_FATAL_FAILURE(capture(selected, output));
    EXPECT_EQ(output.results[0].pages[0].strings, (std::vector<std::string>{"Selected area"}));
}

TEST_F(WorkbenchTitleParity, InvalidLanguageStaleOwnerAndOversizedTextPreserveCapturedRows)
{
    auto* area = make<Area>();
    auto* item = make<Item>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(item, nullptr);
    const auto selected = request(owners);
    InformationRecordsView output;
    ASSERT_NO_FATAL_FAILURE(capture(selected, output));
    const auto previous = output;
    for (int mode = 0; mode < 4; ++mode) {
        auto invalid = selected;
        if (mode == 0) { invalid.records.back().arguments[0] = -1; }
        if (mode == 1) { invalid.records.back().arguments.clear(); }
        if (mode == 2) { ++invalid.records.back().owner.version; }
        if (mode == 3) { item->name.add(LanguageID::english, std::string(16385, 'x')); }
        EXPECT_FALSE(capture_workspace_information_records(manifest, invalid, {7, 6, 11}, output, error)) << mode;
        EXPECT_EQ(output, previous);
        EXPECT_NE(error.find("[ec]"), std::string::npos) << error;
    }
}

TEST_F(WorkbenchTitleParity, NativeNameBatchesValidateBoundsAndDoNotChangeTheGlobalLocale)
{
    auto* area = make<Area>();
    ASSERT_NE(area, nullptr);
    area->name.add(LanguageID::french, "Locale demandée");
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.native_names", R"(
        import core.array as A;
        import core.object as O;
        fn query(obj: object, count: int, mode: int, authored: bool): array!(string) {
            var owners: array!(object) = {};
            var locales: array!(int) = {};
            for (var i = 0; i < count; i += 1) {
                A.push(owners, obj);
                if (mode != 1) { A.push(locales, mode == 2 ? 700 : 1); }
            }
            return authored ? O.get_authored_names(owners, locales) : O.get_names(owners, locales);
        }
    )"),
        nullptr);
    const auto language = kernel::strings().global_language();
    for (const bool authored : {false, true}) {
        const auto query = [&](ObjectHandle owner, int count, int mode) {
            return rt.execute_script("test.native_names", "query", {Value::make_object(owner), Value::make_int(count), Value::make_int(mode), Value::make_bool(authored)});
        };
        for (const int count : {0, 1, 4096}) {
            const auto result = query(area->handle(), count, 0);
            ASSERT_TRUE(result.ok()) << result.error_message;
            Runtime::ScopedRoots roots{rt, 1};
            roots.add(result.value);
            rt.gc()->collect_full();
            EXPECT_EQ(rt.array_size(result.value.data.hptr), size_t(count));
            if (count) {
                Value text;
                ASSERT_TRUE(rt.array_get(result.value.data.hptr, count - 1, text));
                EXPECT_EQ(rt.get_string_view(text.data.hptr), "Locale demandée");
            }
        }
        EXPECT_FALSE(query(area->handle(), 4097, 0).ok());
        EXPECT_FALSE(query(area->handle(), 1, 1).ok());
        EXPECT_FALSE(query(area->handle(), 1, 2).ok());
        auto stale = area->handle();
        ++stale.version;
        EXPECT_FALSE(query(stale, 1, 0).ok());
    }
    EXPECT_EQ(kernel::strings().global_language(), language);
}
} // namespace
