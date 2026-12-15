#include "workbench_choices.hpp"
#include "workbench_text.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/ObjectAreaModuleEdits.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/GarbageCollector.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::toolset;
using smalls::DataValueType;

const std::string declaration = R"(
type Binding {role: string; source: string; columns: array!(string); parameters: array!(string);};
fn __toolset_text_bindings_v1(): array!(Binding) { return {
)";
const std::string alternate = R"(
Binding {role = "values", source = "translations", columns = {"id", "inline", "preview", "has"}, parameters = {"identifier", "variant"}},
Binding {role = "details", source = "properties", columns = {"section", "caption", "display", "key"}, parameters = {"locale"}}
)";

TEST(WorkbenchTextDeclarations, InstalledAlternateAndEmptyBindingsOwnTheirNames)
{
    auto& runtime = kernel::runtime();
    runtime.add_module_path("stdlib/toolset");
    std::vector<WorkbenchTextBinding> output;
    std::string error;
    ASSERT_TRUE(load_workbench_text_bindings(runtime, "toolset.ui", output, error)) << error;
    EXPECT_EQ(output, (std::vector<WorkbenchTextBinding>{{WorkbenchTextRole::details, "authored_object_details_v3", {"group", "label", "value", "field", "assignment", "scalar_schema", "scalar_field", "scalar_value", "scalar_minimum", "scalar_maximum", "scalar_element", "scalar_editor", "choice_source", "choice_property", "choice_current", "scalar_real"}, {"language"}}, {WorkbenchTextRole::values, "authored_text_values_v2", {"reference", "text", "resolved", "present"}, {"field", "translation"}}}));
    ASSERT_NE(runtime.load_module_from_source("test.text_bindings", declaration + alternate + "}; }"), nullptr);
    ASSERT_TRUE(load_workbench_text_bindings(runtime, "test.text_bindings", output, error)) << error;
    const auto retained = output;
    runtime.gc()->collect_major();
    EXPECT_EQ(output, retained);
    ASSERT_NE(runtime.load_module_from_source("test.text_empty", declaration + "}; }"), nullptr);
    ASSERT_TRUE(load_workbench_text_bindings(runtime, "test.text_empty", output, error)) << error;
    EXPECT_TRUE(output.empty());
    EXPECT_EQ(retained[0].parameters, (std::vector<std::string>{"identifier", "variant"}));
}

TEST(WorkbenchTextDeclarations, InvalidInstalledHooksPreservePriorBindingsWithContext)
{
    auto& runtime = kernel::runtime();
    std::string error;
    std::vector<WorkbenchTextBinding> output{{WorkbenchTextRole::details, "retained", {}, {}}};
    const auto before = output;
    const std::array sources{
        std::string{"fn unrelated(): int { return 0; }"},
        std::string{"fn __toolset_text_bindings_v1(): int { return 0; }"},
        std::string{"fn __toolset_text_bindings_v1(): array!(int) { return {}; }"},
        declaration + R"(Binding {role="details", source="x", columns={"a","b","c","d"}, parameters={"p"}}}; })",
        declaration + alternate + "," + alternate + "}; }",
        declaration + R"(Binding {role="unknown", source="x", columns={"a","b","c","d"}, parameters={}}, Binding {role="values", source="y", columns={"a","b","c","d"}, parameters={"p","q"}}}; })"};
    for (size_t i = 0; i < sources.size(); ++i) {
        const auto module = "test.invalid_text_" + std::to_string(i);
        ASSERT_NE(runtime.load_module_from_source(module, sources[i]), nullptr);
        EXPECT_FALSE(load_workbench_text_bindings(runtime, module, output, error));
        EXPECT_EQ(output, before);
        EXPECT_NE(error.find(module), error.npos) << error;
    }
}

class WorkbenchText : public ::testing::Test {
protected:
    ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    ObjectHandle area{ObjectID{40000}, ObjectType::area, 7};
    std::vector<WorkbenchTextBinding> bindings{
        {WorkbenchTextRole::details, "properties", {"section", "caption", "display", "key"}, {"locale"}},
        {WorkbenchTextRole::values, "translations", {"id", "inline", "preview", "has"}, {"identifier", "variant"}}};
    PropsetManifest manifest{7, 9, {}, {
                                           {"properties", {}, 0, {3, "alternate.Properties", {{"assets", "resref[2]", "resref", DataValueType::resref, true, 2}, {"padding", "int[2]", "int", DataValueType::integer, true, 2}, {"caption", "string", "string", DataValueType::string}, {"key", "int", "int", DataValueType::integer}, {"section", "string", "string", DataValueType::string}, {"display", "string", "string", DataValueType::string}}, {"locale"}}},
                                           {"translations", {}, 0, {3, "alternate.Translations", {{"assets", "resref[2]", "resref", DataValueType::resref, true, 2}, {"preview", "string", "string", DataValueType::string}, {"has", "bool", "bool", DataValueType::boolean}, {"inline", "string", "string", DataValueType::string}, {"id", "string", "string", DataValueType::string}}, {"variant", "identifier"}}},
                                       }};
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1, area};
    InformationRecordsView input;
    std::vector<WorkbenchTextValue> output;
    std::string error;
    void SetUp() override
    {
        request.source_sequence = 11;
        request.propset_generation = 9;
        request.catalogue_generation = 77;
        request.manifest_subscription = 5;
        const std::array selections{WorkbenchTextSelection{owner, 700, LanguageID::french, true}, WorkbenchTextSelection{owner, 9001, LanguageID::english, false}};
        request.records.resize(selections.size());
        ASSERT_TRUE(select_workbench_text_values(bindings, manifest, selections, request.records, error)) << error;
        input = {{7, 6, 11}, area, 9, 5, 77, {}};
        for (const auto& selected : request.records) {
            input.results.push_back({selected, 1, {{{}, {}, {1}, {"asset_a", "asset_b", "Server resolved", "Inline authored", "0"}}}});
        }
        output.resize(2);
        output[0].text = "retained first";
        output[1].text = "retained second";
    }
    bool build() { return build_workbench_text_values(bindings, manifest, request, input, output, error); }
    void details()
    {
        request.records.resize(1);
        ASSERT_TRUE(select_workbench_text_details(bindings, manifest, {&owner, 1}, LanguageID::english, request.records, error)) << error;
        input.results = {{request.records[0], 3, {{{0, 0, 0, 0, 0, 0, 700, 0, 9001}, {}, {}, {"a", "a", "a", "b", "b", "b", "Name", "Code", "Description", "Identity", "Identity", "Description", "Inline name", "ABC", "Description value"}}}}};
    }
};

TEST_F(WorkbenchText, AlternateSchemaReordersParametersAndCopiesValuesWithoutNativeObjects)
{
    ASSERT_FALSE(kernel::objects().valid(owner));
    EXPECT_EQ(request.records[0].arguments, (std::vector<int32_t>{3, 700}));
    EXPECT_EQ(request.records[1].arguments, (std::vector<int32_t>{0, 9001}));
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(output[0], (WorkbenchTextValue{{owner, 700, LanguageID::french, true}, 0, "Inline authored", "Server resolved", true}));
    EXPECT_EQ(output[1].selection.field, 9001);
    input = {};
    EXPECT_EQ(output[0].text, "Inline authored");
    EXPECT_EQ(output[0].resolved, "Server resolved");
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(WorkbenchText, DetailsUseExistingSectionsAndKeepExternalKeysSeparateFromNativeStorage)
{
    RecordProperty("details_row_bytes", int(sizeof(ObjectDetailsRow)));
    ASSERT_NO_FATAL_FAILURE(details());
    ObjectDetailsSnapshot result;
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
    EXPECT_TRUE(result.external);
    EXPECT_EQ(result.object, owner);
    EXPECT_EQ(result.status, ObjectDetailsStatus::ready);
    ASSERT_EQ(result.rows.size(), 5u);
    EXPECT_EQ(result.text_view(result.rows[0].label), "Identity");
    EXPECT_EQ(result.text_view(result.rows[1].value), "Inline name");
    EXPECT_EQ(result.rows[1].authored_field, 700);
    EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::read_only);
    EXPECT_EQ(result.rows[4].authored_field, 9001);
    EXPECT_EQ(result.rows[4].editor, ObjectDetailsEditorKind::locstring);
    for (const auto& row : result.rows) {
        EXPECT_TRUE(result.text_view(row.authored_assignment).empty());
        EXPECT_EQ(row.locstring_storage, ObjectTextStorage::none);
        EXPECT_EQ(row.propset_type, smalls::TypeID{});
        EXPECT_EQ(row.field_index, UINT32_MAX);
    }
    input = {};
    EXPECT_EQ(result.text_view(result.rows[4].value), "Description value");
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(WorkbenchText, OptionalAssignmentMetadataPreservesLayoutAndOwnsItsText)
{
    ASSERT_NO_FATAL_FAILURE(details());
    bindings[0].columns.push_back("destination");
    manifest.views[0].records.columns.push_back({"destination", "string", "string", DataValueType::string});
    auto& strings = input.results[0].pages[0].strings;
    strings.insert(strings.end(), {"alternate_title", "", "alternate_description"});
    ObjectDetailsSnapshot result;
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
    input = {};
    ASSERT_EQ(result.rows.size(), 5u);
    EXPECT_EQ(result.text_view(result.rows[0].label), "Identity");
    EXPECT_EQ(result.text_view(result.rows[1].value), "Inline name");
    EXPECT_EQ(result.text_view(result.rows[1].authored_assignment), "alternate_title");
    EXPECT_TRUE(result.text_view(result.rows[2].authored_assignment).empty());
    EXPECT_EQ(result.text_view(result.rows[4].authored_assignment), "alternate_description");
    EXPECT_EQ(result.rows[1].locstring_storage, ObjectTextStorage::none);
}

TEST_F(WorkbenchText, AreaColorUsesNativeIdentityAndKeepsReceivedIntegerAssignment)
{
    owner = area;
    ASSERT_NO_FATAL_FAILURE(details());
    bindings[0].columns.insert(bindings[0].columns.end(), {"destination", "schema", "member", "integer", "minimum", "maximum"});
    auto& columns = manifest.views[0].records.columns;
    for (const auto name : {"destination", "schema", "member"}) {
        columns.push_back({name, "string", "string", DataValueType::string});
    }
    for (const auto name : {"integer", "minimum", "maximum"}) {
        columns.push_back({name, "int", "int", DataValueType::integer});
    }
    manifest.schemas = {{"core.area.AreaFields", ObjectType::area,
        {{"color_sun_fog", smalls::PropsetPrimitive::integer, smalls::PropsetFieldShape::scalar, 1, 1,
            {{PropsetTypeKind::primitive, "int"}}}}}};
    auto& page = input.results[0].pages[0];
    page.strings.insert(page.strings.end(), {"", "", "", "", "core.area.AreaFields", "", "", "color_sun_fog", ""});
    page.integers.insert(page.integers.end(), {0, 0x917e68, 0, 0, 0, 0, 0, 0xffffff, 0});
    ObjectDetailsSnapshot result;
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
    ASSERT_EQ(result.rows.size(), 5u);
    const auto& row = result.rows[2];
    EXPECT_EQ(row.editor, ObjectDetailsEditorKind::area_color);
    EXPECT_EQ(row.field_index, uint32_t(ObjectAreaField::color_sun_fog));
    EXPECT_EQ(row.edit_value, 0x917e68);
    const BrowserIntegerEdit edit{{{{owner, 1, 1}, 0x917e68, 0x563412}}, 42, 0};
    EXPECT_TRUE(current_workbench_integer_edits(edit, result, 42));
    EXPECT_FALSE(current_workbench_integer_edits(edit, result, 43));

    const auto area_schema = manifest.schemas[0];
    const auto area_strings = page.strings;
    const auto area_integers = page.integers;
    for (const auto field : {ObjectAreaField::chance_rain, ObjectAreaField::chance_snow, ObjectAreaField::chance_lightning}) {
        const std::string name{nw::kObjectAreaFieldSpecs[size_t(field)].name};
        manifest.schemas[0].fields[0].name = name;
        page.strings[22] = name;
        page.integers[page.integers.size() - 8] = 98;
        page.integers[page.integers.size() - 2] = 100;
        ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
        EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::integer);
        EXPECT_EQ(result.rows[2].field_index, field == ObjectAreaField::chance_lightning ? UINT32_MAX : uint32_t(field));
    }
    manifest.schemas[0] = area_schema;
    page.strings = area_strings;
    page.integers = area_integers;
    // Bounds and a similar member name alone do not grant color semantics.
    manifest.schemas[0].name = "alternate.Area";
    page.strings[19] = "alternate.Area";
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
    EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::integer);
}

TEST_F(WorkbenchText, ScalarMetadataResolvesAlternateProfileAndRejectsUnknownFields)
{
    ASSERT_NO_FATAL_FAILURE(details());
    bindings[0].columns.insert(bindings[0].columns.end(), {"destination", "schema", "member", "integer", "minimum", "maximum"});
    auto& columns = manifest.views[0].records.columns;
    for (const auto name : {"destination", "schema", "member"}) {
        columns.push_back({name, "string", "string", DataValueType::string});
    }
    for (const auto name : {"integer", "minimum", "maximum"}) {
        columns.push_back({name, "int", "int", DataValueType::integer});
    }
    manifest.schemas = {{"alternate.Flags", ObjectType::invalid,
        {{"enabled", smalls::PropsetPrimitive::integer, smalls::PropsetFieldShape::scalar, 1, 1,
            {{PropsetTypeKind::primitive, "int"}}}}}};
    auto& page = input.results[0].pages[0];
    page.strings.insert(page.strings.end(), {"", "", "", "", "alternate.Flags", "", "", "enabled", ""});
    page.integers.insert(page.integers.end(), {0, 1, 0, 0, -5, 0, 0, 20, 0});
    ObjectDetailsSnapshot result;
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
    ASSERT_EQ(result.rows.size(), 5u);
    EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::integer);
    EXPECT_EQ(result.rows[2].edit_min, -5);
    EXPECT_EQ(result.rows[2].edit_max, 20);
    EXPECT_EQ(result.rows[2].authored_schema, 1u);
    EXPECT_EQ(result.rows[2].authored_member, 1u);
    EXPECT_EQ(result.rows[2].edit_value, 1);
    EXPECT_EQ(result.rows[2].propset_type, smalls::TypeID{});
    const auto retained = result;
    page.strings[22] = "unknown";
    EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error));
    EXPECT_EQ(result.text, retained.text);
    EXPECT_EQ(result.rows[2].authored_member, retained.rows[2].authored_member);
    page.strings[22] = "enabled";
    page.integers.back() = 1; // No scalar destination on the final row.
    EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error));
    page.integers.back() = 0;
    bindings[0].columns.push_back("element");
    columns.push_back({"element", "int", "int", DataValueType::integer});
    page.integers.insert(page.integers.end(), {-1, 0, -1});
    auto& field = manifest.schemas[0].fields[0];
    EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)); // Scalar cannot select an element.
    field.shape = smalls::PropsetFieldShape::fixed_array;
    field.extent = field.total_limit = 6;
    for (const int element : {0, 5}) {
        page.integers[page.integers.size() - 2] = element;
        ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
        EXPECT_EQ(result.rows[2].element_index, element);
    }
    for (const int element : {-2, -1, 6}) {
        page.integers[page.integers.size() - 2] = element;
        EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error));
        EXPECT_EQ(result.rows[2].element_index, 5);
    }
    page.integers[page.integers.size() - 2] = 0;
    field.shape = smalls::PropsetFieldShape::dynamic_array;
    EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error));
    EXPECT_EQ(result.rows[2].element_index, 5);
    field.shape = smalls::PropsetFieldShape::scalar;
    field.extent = field.total_limit = 1;
    page.integers[19] = -1;
    page.integers[13] = 0;
    page.integers[16] = 127;
    bindings[0].columns.push_back("editor");
    columns.push_back({"editor", "int", "int", DataValueType::integer});
    page.integers.insert(page.integers.end(), {0, int32_t(ObjectDetailsEditorKind::sound_volume), 0});
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
    EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::sound_volume);
    for (const int editor : {0, 1, 3, 999}) {
        page.integers[22] = editor;
        EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error));
        EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::sound_volume);
    }
    page.integers[22] = int32_t(ObjectDetailsEditorKind::sound_volume);
    page.integers[16] = 128;
    EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error));
    EXPECT_EQ(result.rows[2].edit_max, 127);
}

TEST_F(WorkbenchText, NativeBooleanMetadataUsesCheckboxAndRejectsIntegerDomain)
{
    ASSERT_NO_FATAL_FAILURE(details());
    bindings[0].columns.insert(bindings[0].columns.end(), {"destination", "schema", "member", "integer", "minimum", "maximum"});
    auto& columns = manifest.views[0].records.columns;
    for (const auto name : {"destination", "schema", "member"}) {
        columns.push_back({name, "string", "string", DataValueType::string});
    }
    for (const auto name : {"integer", "minimum", "maximum"}) {
        columns.push_back({name, "int", "int", DataValueType::integer});
    }
    manifest.schemas = {{"alternate.Flags", ObjectType::invalid,
        {{"enabled", smalls::PropsetPrimitive::boolean, smalls::PropsetFieldShape::scalar, 1, 1,
            {{PropsetTypeKind::primitive, "bool"}}}}}};
    auto& page = input.results[0].pages[0];
    page.strings.insert(page.strings.end(), {"", "", "", "", "alternate.Flags", "", "", "enabled", ""});
    page.integers.insert(page.integers.end(), {0, 1, 0, 0, 0, 0, 0, 1, 0});
    ObjectDetailsSnapshot result;
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
    ASSERT_EQ(result.rows.size(), 5u);
    EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::boolean);
    EXPECT_EQ(result.rows[2].edit_value, 1);
    EXPECT_EQ(result.rows[2].authored_schema, 1u);
    EXPECT_EQ(result.rows[2].authored_member, 1u);
    const auto retained = result;
    page.integers[16] = 2;
    EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error));
    EXPECT_EQ(result.text, retained.text);
    EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::boolean);
    page.integers[16] = 1;
    bindings[0].columns.push_back("element");
    columns.push_back({"element", "int", "int", DataValueType::integer});
    page.integers.insert(page.integers.end(), {-1, 2, -1});
    auto& field = manifest.schemas[0].fields[0];
    field.shape = smalls::PropsetFieldShape::fixed_array;
    field.extent = field.total_limit = 3;
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
    EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::boolean);
    EXPECT_EQ(result.rows[2].element_index, 2);
}

TEST_F(WorkbenchText, InvalidAssignmentMetadataPreservesPriorSnapshot)
{
    ASSERT_NO_FATAL_FAILURE(details());
    bindings[0].columns.push_back("destination");
    manifest.views[0].records.columns.push_back({"destination", "string", "string", DataValueType::string});
    auto& strings = input.results[0].pages[0].strings;
    strings.insert(strings.end(), {"title", "", "description"});
    const auto valid = input;
    ObjectDetailsSnapshot result;
    result.text = "preserved";
    result.object = area;
    for (int mode = 0; mode < 3; ++mode) {
        input = valid;
        auto& names = input.results[0].pages[0].strings;
        if (mode == 0) { names[15].assign(257, 'a'); }
        if (mode == 1) { names[15] = std::string{"bad\0name", 8}; }
        if (mode == 2) { names[15] = "\xc0\xaf"; }
        EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << mode;
        EXPECT_EQ(result.text, "preserved");
        EXPECT_EQ(result.object, area);
    }
}

TEST_F(WorkbenchText, EmptyAndFullUnsignedReferencesPreserveEmptyVersusAbsentTranslations)
{
    for (const std::string reference : {"", "0", "2147483648", "4294967294"}) {
        for (const bool present : {false, true}) {
            for (auto& result : input.results) {
                result.pages[0].strings[2] = reference.empty() ? "" : "Resolution";
                result.pages[0].strings[3].clear();
                result.pages[0].strings[4] = reference;
                result.pages[0].booleans[0] = present;
            }
            ASSERT_TRUE(build()) << error;
            EXPECT_EQ(output[0].present, present);
            EXPECT_TRUE(output[0].text.empty());
            EXPECT_EQ(output[0].reference.has_value(), !reference.empty());
            if (!reference.empty()) { EXPECT_EQ(std::to_string(*output[0].reference), reference); }
        }
    }
}

class WorkbenchTextReplies : public WorkbenchText, public ::testing::WithParamInterface<int> { };
TEST_P(WorkbenchTextReplies, InvalidOrStaleRepliesPreserveTheEntireOutput)
{
    const auto before = output;
    auto& result = input.results.back();
    auto& page = result.pages[0];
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
        ++input.scope.version;
        break;
    case 4:
        ++input.manifest_subscription;
        break;
    case 5:
        ++input.catalogue_generation;
        break;
    case 6:
        ++result.selection.owner.version;
        break;
    case 7:
        result.selection.view = 1;
        break;
    case 8:
        result.selection.arguments[0] = request.records.back().arguments[0] = 12;
        break;
    case 9:
        result.selection.client = request.records.back().client = 1;
        break;
    case 10:
        page.strings.pop_back();
        break;
    case 11:
        page.strings[3].push_back('\0');
        break;
    case 12:
        page.strings[3] = std::string(1, char(0xff));
        break;
    case 13:
        page.strings[3].assign(16385, 'x');
        break;
    case 14:
        page.booleans[0] = false;
        break;
    case 15:
        page.strings[4].clear();
        break;
    case 16:
        page.strings[4] = "01";
        break;
    case 17:
        page.strings[4] = "4294967295";
        break;
    case 18:
        page.strings[4] = "4294967296";
        break;
    case 19:
        page.strings[4] = "-1";
        break;
    case 20:
        page.strings[4] = "0x1";
        break;
    case 21:
        result.total = 0;
        page = {};
        break;
    case 22:
        input.results.push_back(input.results[0]);
        break;
    case 23:
        std::swap(input.results[0], input.results[1]);
        break;
    case 24:
        result.selection.arguments[1] = request.records.back().arguments[1] = 0;
        break;
    case 25:
        result.selection.arguments[0] = request.records.back().arguments[0] = -1;
        break;
    }
    EXPECT_FALSE(build()) << GetParam();
    EXPECT_EQ(output, before);
    EXPECT_NE(error.find("[ec]"), error.npos) << error;
}
INSTANTIATE_TEST_SUITE_P(ReceivedText, WorkbenchTextReplies, ::testing::Range(0, 26));

TEST_F(WorkbenchText, InvalidDetailsKeysAndExcessSectionRowsPreserveExistingSnapshot)
{
    ASSERT_NO_FATAL_FAILURE(details());
    const auto valid = input;
    ObjectDetailsSnapshot result;
    result.text = "preserved";
    result.object = area;
    for (int mode = 0; mode < 3; ++mode) {
        input = valid;
        if (mode == 0) { input.results[0].pages[0].integers[6] = -1; }
        if (mode == 1) { input.results[0].pages[0].integers[8] = 700; }
        if (mode == 2) {
            auto& rows = input.results[0];
            rows.total = 128;
            rows.pages[0].integers.assign(128 * 3, 0);
            rows.pages[0].strings.assign(128 * 5, "row"); // One added heading exceeds 128 visible rows.
        }
        EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error));
        EXPECT_EQ(result.text, "preserved");
        EXPECT_EQ(result.object, area);
    }
}

TEST_F(WorkbenchText, EmptyAndMaximumVisibleDetailsRetainTheirExistingPresentation)
{
    ASSERT_NO_FATAL_FAILURE(details());
    ObjectDetailsSnapshot output_details;
    for (uint32_t count : {0u, 127u}) {
        auto& rows = input.results[0];
        rows.total = count;
        rows.pages[0].integers.assign(count * 3, 0);
        rows.pages[0].strings.assign(count * 5, "row");
        ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&output_details, 1}, error)) << error;
        EXPECT_EQ(output_details.rows.size(), count ? count + 1 : 0);
        EXPECT_TRUE(output_details.external);
        EXPECT_EQ(output_details.status, ObjectDetailsStatus::ready);
    }
}

TEST_F(WorkbenchText, InvalidBindingsAndSelectionsNeverReplacePriorRequests)
{
    const auto before = request.records;
    const auto valid_bindings = bindings;
    const auto valid_manifest = manifest;
    std::array rows{WorkbenchTextSelection{owner, 700, LanguageID::french, true}, WorkbenchTextSelection{owner, 9001, LanguageID::english, false}};
    for (int mode = 0; mode < 12; ++mode) {
        bindings = valid_bindings;
        manifest = valid_manifest;
        auto selected = rows;
        if (mode == 0) { bindings.clear(); }
        if (mode == 1) { bindings[1].role = WorkbenchTextRole::details; }
        if (mode == 2) { bindings[1].columns[0] = "missing"; }
        if (mode == 3) { bindings[1].parameters[0] = bindings[1].parameters[1]; }
        if (mode == 4) { manifest.views[1].records.clients = 1; }
        if (mode == 5) { manifest.views[1].records.columns[2].type = DataValueType::integer; }
        if (mode == 6) { bindings[0].source.assign(257, 'x'); }
        if (mode == 7) { selected[1].field = 0; }
        if (mode == 8) { selected[1].field = -1; }
        if (mode == 9) { selected[1].language = LanguageID::invalid; }
        if (mode == 10) { selected[1] = selected[0]; }
        if (mode == 11) { selected[1].owner = ObjectHandle{}; }
        EXPECT_FALSE(select_workbench_text_values(bindings, manifest, selected, request.records, error)) << mode;
        EXPECT_EQ(request.records, before);
    }
}

TEST_F(WorkbenchText, SelectionBatchesEnforceCapacityAndPreserveOrder)
{
    std::vector<WorkbenchTextSelection> selected;
    std::vector<ObjectHandle> owners;
    for (uint32_t i = 0; i < 17; ++i) {
        owners.push_back(ObjectHandle{ObjectID{40010 + i}, ObjectType::creature, 3});
        selected.push_back({owners.back(), int32_t(700 + i), LanguageID::japanese, i % 2 != 0});
    }
    for (size_t count : {1u, 16u}) {
        std::vector<InformationRecordSelection> values(count);
        ASSERT_TRUE(select_workbench_text_values(bindings, manifest, std::span{selected}.first(count), values, error)) << error;
        for (size_t i = 0; i < count; ++i) {
            EXPECT_EQ(values[i].owner, owners[i]);
            EXPECT_EQ(values[i].arguments, (std::vector<int32_t>{int32_t(Language::to_runtime_id(LanguageID::japanese, i % 2 != 0)), int32_t(700 + i)}));
        }
        ASSERT_TRUE(select_workbench_text_details(bindings, manifest, std::span{owners}.first(count), LanguageID::french, values, error)) << error;
        for (size_t i = 0; i < count; ++i) {
            EXPECT_EQ(values[i].owner, owners[i]);
        }
    }
    std::vector<InformationRecordSelection> previous(17);
    previous[0].arguments = {123};
    auto values = previous;
    EXPECT_FALSE(select_workbench_text_values(bindings, manifest, selected, values, error));
    EXPECT_EQ(values, previous);
    EXPECT_FALSE(select_workbench_text_details(bindings, manifest, owners, LanguageID::english, values, error));
    EXPECT_EQ(values, previous);
    EXPECT_FALSE(select_workbench_text_values(bindings, manifest, {}, {}, error));
    EXPECT_FALSE(select_workbench_text_details(bindings, manifest, {}, LanguageID::english, {}, error));
    EXPECT_FALSE(select_workbench_text_details(bindings, manifest, {&owner, 1}, LanguageID::invalid, {values.data(), 1}, error));
}

TEST(WorkbenchTextParity, RealProfileCapturesReachOwnedDetailsAndSelectedText)
{
    auto& runtime = kernel::runtime();
    ASSERT_NE(kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    runtime.add_module_path("stdlib/toolset");
    auto* item = kernel::objects().load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(item, nullptr);
    const auto handle = item->handle();
    SCOPE_EXIT([&] { kernel::objects().destroy(handle); });
    item->name.set_strref(1000);
    item->name.add(LanguageID::french, "Nom féminin", true);
    nlohmann::json before, after;
    ASSERT_TRUE(serialize(item, before, SerializationProfile::instance));
    std::string error;
    std::vector<smalls::ProfileRecordView> declarations;
    ASSERT_TRUE(runtime.profile_record_views(declarations, error)) << error;
    PropsetViewBindings schema;
    std::vector<smalls::PropsetViewDefinition> primitive_views;
    ASSERT_TRUE(runtime.profile_replication_views(primitive_views, error)) << error;
    std::vector<smalls::PropsetAssignmentDefinition> assignments;
    ASSERT_TRUE(runtime.profile_propset_assignments(assignments, error)) << error;
    ASSERT_TRUE(declare_propset_views(runtime, 7, 9, primitive_views, schema, error, declarations, assignments)) << error;
    const auto manifest = schema.fields().manifest();
    std::vector<WorkbenchTextBinding> bindings;
    ASSERT_TRUE(load_workbench_text_bindings(runtime, "toolset.ui", bindings, error)) << error;
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1};
    request.object = handle;
    request.source_sequence = 11;
    request.propset_generation = 9;
    request.catalogue_generation = 77;
    request.manifest_subscription = 5;
    request.records.resize(1);
    ASSERT_TRUE(select_workbench_text_details(bindings, manifest, {&handle, 1}, LanguageID::french, request.records, error)) << error;
    InformationRecordsView values;
    ASSERT_TRUE(capture_workspace_information_records(manifest, request, {7, 6, 11}, values, error)) << error;
    ObjectDetailsSnapshot details;
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, values, {&details, 1}, error)) << error;
    ASSERT_TRUE(details.external);
    auto row = std::ranges::find(details.rows, 1, &ObjectDetailsRow::authored_field);
    ASSERT_NE(row, details.rows.end());
    EXPECT_EQ(details.text_view(row->authored_assignment), "object_name");
    const WorkbenchTextSelection selection{handle, row->authored_field, LanguageID::french, true};
    ASSERT_TRUE(select_workbench_text_values(bindings, manifest, {&selection, 1}, request.records, error)) << error;
    ASSERT_TRUE(capture_workspace_information_records(manifest, request, {7, 6, 11}, values, error)) << error;
    WorkbenchTextValue text;
    ASSERT_TRUE(build_workbench_text_values(bindings, manifest, request, values, {&text, 1}, error)) << error;
    EXPECT_EQ(text.reference, item->name.strref());
    EXPECT_EQ(text.text, item->name.get(LanguageID::french, true));
    EXPECT_EQ(text.resolved, kernel::strings().get(item->name.strref(), true));
    EXPECT_TRUE(text.present);
    ASSERT_TRUE(serialize(item, after, SerializationProfile::instance));
    EXPECT_EQ(after, before);
    values = {};
    EXPECT_EQ(text.text, "Nom féminin");
    build_object_details(runtime, handle, details);
    ASSERT_EQ(details.status, ObjectDetailsStatus::ready) << details.diagnostic;
    EXPECT_FALSE(details.external);
    for (const auto& native : details.rows) {
        EXPECT_EQ(native.authored_field, 0);
        EXPECT_TRUE(details.text_view(native.authored_assignment).empty());
    }
}
} // namespace

TEST_F(WorkbenchText, PlainAssignmentsUseExistingRowsWithoutLocalizedSelectors)
{
    ASSERT_NO_FATAL_FAILURE(details());
    bindings[0].columns.push_back("destination");
    manifest.views[0].records.columns.push_back({"destination", "string", "string", DataValueType::string});
    auto& strings = input.results[0].pages[0].strings;
    strings.insert(strings.end(), {"title", "custom_code", "description"});
    ObjectDetailsSnapshot result;
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
    EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::plain_string);
    EXPECT_EQ(result.rows[2].authored_field, 0);
    EXPECT_EQ(result.text_view(result.rows[2].authored_assignment), "custom_code");
    EXPECT_EQ(result.text_view(result.rows[2].value), "ABC");
    EXPECT_FALSE(result.comment.present);
}

TEST_F(WorkbenchText, MultilineAssignmentsExtractToCommentSnapshotOutsideRows)
{
    ASSERT_NO_FATAL_FAILURE(details());
    bindings[0].columns.insert(bindings[0].columns.end(),
        {"destination", "scalar_schema", "scalar_field", "scalar_value", "scalar_min", "scalar_max", "scalar_element", "scalar_editor"});
    manifest.views[0].records.columns.insert(manifest.views[0].records.columns.end(),
        {{"destination", "string", "string", DataValueType::string},
            {"scalar_schema", "string", "string", DataValueType::string},
            {"scalar_field", "string", "string", DataValueType::string},
            {"scalar_value", "int32", "int", DataValueType::integer},
            {"scalar_min", "int32", "int", DataValueType::integer},
            {"scalar_max", "int32", "int", DataValueType::integer},
            {"scalar_element", "int32", "int", DataValueType::integer},
            {"scalar_editor", "int32", "int", DataValueType::integer}});
    auto& page = input.results[0].pages[0];
    page.integers[8] = 0;
    page.strings.insert(page.strings.end(), {
        "title", "object_tag", "object_comment",
        "", "", "",
        "", "", "",
    });
    page.integers.insert(page.integers.end(), {
        0, 0, 0,
        0, 0, 0,
        0, 0, 0,
        -1, -1, -1,
        0, 0, int32_t(ObjectDetailsEditorKind::multiline_string),
    });
    ObjectDetailsSnapshot result;
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
    EXPECT_EQ(result.rows.size(), 3u);
    EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::plain_string);
    EXPECT_EQ(result.text_view(result.rows[2].authored_assignment), "object_tag");
    EXPECT_TRUE(result.comment.present);
    EXPECT_TRUE(result.comment.editable);
    EXPECT_EQ(result.text_view(result.comment.authored_assignment), "object_comment");
    EXPECT_EQ(result.text_view(result.comment.value), "Description value");
}

TEST_F(WorkbenchText, DetailsV3ParsesFloatDynamicArrayAndReadOnlyModuleComment)
{
    ASSERT_NO_FATAL_FAILURE(details());
    bindings[0].columns.insert(bindings[0].columns.end(), {"destination", "scalar_schema", "scalar_field", "scalar_value", "scalar_min", "scalar_max", "scalar_element", "scalar_editor", "choice_source", "choice_property", "choice_current", "scalar_real"});
    manifest.schemas = {
        {"nwn1.propsets.CreatureStats", ObjectType::creature, {
                                                                  {"skills", smalls::PropsetPrimitive::integer, smalls::PropsetFieldShape::dynamic_array, 0, 256, {{PropsetTypeKind::primitive, "int"}}},
                                                              }},
        {"nwn1.propsets.SoundState", ObjectType::sound, {
                                                            {"distance_min", smalls::PropsetPrimitive::real, smalls::PropsetFieldShape::scalar, 1, 1, {{PropsetTypeKind::primitive, "float"}}},
                                                        }},
    };
    manifest.views[0].records.columns.insert(manifest.views[0].records.columns.end(), {
                                                                                          {"destination", "string", "string", DataValueType::string},
                                                                                          {"scalar_schema", "string", "string", DataValueType::string},
                                                                                          {"scalar_field", "string", "string", DataValueType::string},
                                                                                          {"scalar_value", "int32", "int", DataValueType::integer},
                                                                                          {"scalar_min", "int32", "int", DataValueType::integer},
                                                                                          {"scalar_max", "int32", "int", DataValueType::integer},
                                                                                          {"scalar_element", "int32", "int", DataValueType::integer},
                                                                                          {"scalar_editor", "int32", "int", DataValueType::integer},
                                                                                          {"choice_source", "string", "string", DataValueType::string},
                                                                                          {"choice_property", "int32", "int", DataValueType::integer},
                                                                                          {"choice_current", "int32", "int", DataValueType::integer},
                                                                                          {"scalar_real", "float32", "float", DataValueType::floating},
                                                                                      });
    auto& page = input.results[0].pages[0];
    page.integers[6] = 0; // key[0]
    page.integers[7] = 0; // key[1]
    page.integers[8] = 0; // key[2]
    page.strings.insert(page.strings.end(), {
                                                // destination
                                                "",
                                                "",
                                                "",
                                                // scalar_schema
                                                "nwn1.propsets.SoundState",
                                                "nwn1.propsets.CreatureStats",
                                                "",
                                                // scalar_field
                                                "distance_min",
                                                "skills",
                                                "",
                                                // choice_source
                                                "",
                                                "",
                                                "",
                                            });
    page.integers.insert(page.integers.end(), {
                                                  // scalar_value
                                                  0,
                                                  7,
                                                  0,
                                                  // scalar_min
                                                  0,
                                                  0,
                                                  0,
                                                  // scalar_max
                                                  0,
                                                  255,
                                                  0,
                                                  // scalar_element
                                                  -1,
                                                  3,
                                                  -1,
                                                  // scalar_editor
                                                  int32_t(ObjectDetailsEditorKind::floating),
                                                  int32_t(ObjectDetailsEditorKind::integer),
                                                  int32_t(ObjectDetailsEditorKind::multiline_string),
                                                  // choice_property
                                                  0,
                                                  0,
                                                  0,
                                                  // choice_current
                                                  0,
                                                  0,
                                                  0,
                                              });
    page.reals = {12.5f, 0.0f, 0.0f};
    ObjectDetailsSnapshot result;
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&result, 1}, error)) << error;
    ASSERT_EQ(result.rows.size(), 3u); // 1 section header ("Identity") + 2 value rows (comment stripped)
    EXPECT_EQ(result.rows[1].editor, ObjectDetailsEditorKind::floating);
    EXPECT_FLOAT_EQ(result.rows[1].edit_real, 12.5f);
    EXPECT_FALSE(result.rows[1].authored_dynamic_array);
    EXPECT_EQ(result.rows[2].editor, ObjectDetailsEditorKind::integer);
    EXPECT_EQ(result.rows[2].element_index, 3);
    EXPECT_EQ(result.rows[2].edit_value, 7);
    EXPECT_TRUE(result.rows[2].authored_dynamic_array);
    EXPECT_TRUE(result.comment.present);
    EXPECT_FALSE(result.comment.editable);
    EXPECT_EQ(result.text_view(result.comment.value), "Description value");

    // Non-finite float must be rejected cleanly.
    page.reals[0] = std::numeric_limits<float>::infinity();
    ObjectDetailsSnapshot bad_result;
    EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&bad_result, 1}, error));
}
