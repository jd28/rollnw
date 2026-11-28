#include "workbench_appearance.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::smalls;
using namespace nw::server;
using namespace nw::toolset;

TEST(WorkbenchAppearanceDeclarations, InstalledAlternateAndEmptyNamesAreOwned)
{
    auto& runtime = kernel::runtime();
    runtime.add_module_path("stdlib/toolset");
    std::vector<WorkbenchAppearanceBinding> output;
    std::string error;
    ASSERT_TRUE(load_workbench_appearance_bindings(runtime, "toolset.ui", output, error)) << error;
    ASSERT_EQ(output.size(), 17);
    EXPECT_EQ(output[0].source, "object_appearance");
    EXPECT_EQ(output[0].keys, (std::vector<std::string>{"appearance", "wings", "tail"}));
    const auto retained = output;
    const std::string shape = R"(
type Binding { role: string; source: string; columns: array!(string); parameters: array!(string); keys: array!(string); };
fn __toolset_appearance_bindings_v1(): array!(Binding) { return {
)";
    ASSERT_NE(runtime.load_module_from_source("test.appearance_empty", shape + "}; }"), nullptr);
    ASSERT_TRUE(load_workbench_appearance_bindings(runtime, "test.appearance_empty", output, error)) << error;
    EXPECT_TRUE(output.empty());
    const std::string declarations = R"(
Binding {role = "parts", source = "limbs", columns = {"index", "caption", "mesh"}, parameters = {}, keys = {}},
Binding {role = "fields", source = "form", columns = {"key", "number", "caption", "asset", "origin", "exists"}, parameters = {"locale"}, keys = {"primary", "first", "second"}},
Binding {role = "colors", source = "tints", columns = {"channel", "caption", "index", "table"}, parameters = {}, keys = {}}
)";
    ASSERT_NE(runtime.load_module_from_source("test.appearance_other", shape + declarations + "}; }"), nullptr);
    ASSERT_TRUE(load_workbench_appearance_bindings(runtime, "test.appearance_other", output, error)) << error;
    EXPECT_EQ(output[1].source, "form");
    EXPECT_EQ(output[1].keys[0], "primary");
    EXPECT_EQ(retained[0].source, "object_appearance");
    const auto previous = output;
    const std::array bad{
        std::string{"fn __toolset_appearance_bindings_v1(): int { return 3; }"},
        std::string{"fn __toolset_appearance_bindings_v1(): array!(int) { return {}; }"},
        shape + R"(Binding {role = "fields", source = "x", columns = {}, parameters = {}, keys = {}}}; })",
        shape + declarations + R"(, Binding {role = "colors", source = "x", columns = {}, parameters = {}, keys = {}}}; })"};
    for (size_t i = 0; i < bad.size(); ++i) {
        const auto name = "test.appearance_bad_" + std::to_string(i);
        ASSERT_NE(runtime.load_module_from_source(name, bad[i]), nullptr);
        EXPECT_FALSE(load_workbench_appearance_bindings(runtime, name, output, error));
        EXPECT_EQ(output, previous);
        EXPECT_NE(error.find(name), std::string::npos) << error;
    }
}

class WorkbenchAppearances : public ::testing::Test {
protected:
    ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    ObjectHandle area{ObjectID{40000}, ObjectType::area, 7};
    std::vector<WorkbenchAppearanceBinding> bindings{
        {WorkbenchAppearanceRole::fields, "form", {"key", "number", "caption", "asset", "origin", "exists"}, {"locale"}, {"primary", "first", "second"}},
        {WorkbenchAppearanceRole::colors, "tints", {"channel", "caption", "index", "table"}, {}, {}},
        {WorkbenchAppearanceRole::parts, "limbs", {"index", "caption", "mesh"}, {}, {}}};
    PropsetManifest manifest{7, 9, {}, {{"form", {}, 0, {3, "other.Form", {{"unused", "resref[2]", "resref", DataValueType::resref, true, 2}, {"number", "int", "int", DataValueType::integer}, {"key", "string", "string", DataValueType::string}, {"caption", "string", "string", DataValueType::string}, {"asset", "string", "string", DataValueType::string}, {"origin", "string", "string", DataValueType::string}, {"exists", "bool", "bool", DataValueType::boolean}}, {"locale"}}}, {"limbs", {}, 0, {3, "other.Limb", {{"index", "int", "int", DataValueType::integer}, {"caption", "string", "string", DataValueType::string}, {"mesh", "int", "int", DataValueType::integer}}, {}}}, {"tints", {}, 0, {3, "other.Tint", {{"channel", "int", "int", DataValueType::integer}, {"caption", "string", "string", DataValueType::string}, {"index", "int", "int", DataValueType::integer}, {"table", "int", "int", DataValueType::integer}}, {}}}}};
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1, area};
    InformationRecordsView input;
    std::vector<WorkbenchAppearance> output;
    std::string error;
    void SetUp() override
    {
        request.source_sequence = 11;
        request.propset_generation = 9;
        request.catalogue_generation = 77;
        request.manifest_subscription = 5;
        ASSERT_TRUE(select_workbench_appearances(bindings, manifest, {&owner, 1}, LanguageID::french, request.records, error)) << error;
        input = {{7, 6, 11}, area, 9, 5, 77, {}};
        input.results.push_back({request.records[0], 3, {{{17, 21, 22}, {}, {1, 1, 0}, {"a", "b", "a", "b", "a", "b", "primary", "first", "second", "Remote <Body>", "Accessory A", "Accessory B", "body_model", "model_a", "", "Profile", "", ""}}}});
        input.results.push_back({request.records[1], 2, {{{0, 3, 175, 0, 0, 1}, {}, {}, {"Skin", "Hair"}}}});
        input.results.push_back({request.records[2], 2, {{{10, 90, 255, 0}, {}, {}, {"Head", "Foot"}}}});
        std::string encoded;
        ASSERT_TRUE(encode_information_records({&input, 1}, {&encoded, 1}, error)) << error;
        const std::string_view wire = encoded;
        ASSERT_TRUE(decode_information_records({&wire, 1}, {&input, 1}, error)) << error;
    }
    bool build() { return build_workbench_appearances(bindings, manifest, request, input, output, error); }
};

TEST_F(WorkbenchAppearances, AlternateColumnsAndKeysBecomeOwnedRowsWithoutLocalObjects)
{
    ASSERT_FALSE(kernel::objects().valid(owner));
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(output.size(), 1);
    EXPECT_EQ(output[0].object, owner);
    EXPECT_EQ(output[0].fields[0]->value, 17);
    EXPECT_EQ(output[0].fields[0]->name, "Remote <Body>");
    EXPECT_EQ(output[0].fields[0]->model, "body_model");
    EXPECT_EQ(output[0].fields[1]->name, "Accessory A");
    EXPECT_FALSE(output[0].fields[2]->available);
    EXPECT_EQ(output[0].colors, (std::vector<AppearanceColorValue>{{0, 175, 0, "Skin"}, {3, 0, 1, "Hair"}}));
    EXPECT_EQ(output[0].parts, (std::vector<AppearancePartValue>{{10, 255, "Head"}, {90, 0, "Foot"}}));
    input = {};
    manifest = {};
    bindings.clear();
    EXPECT_EQ(output[0].fields[0]->name, "Remote <Body>");
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(WorkbenchAppearances, FixedModelsKeepEmptySourcesAndPartialOwnerRequestsReject)
{
    input.results[0].total = 1;
    input.results[0].pages = {{{17}, {}, {1}, {"a", "b", "primary", "Fixed model", "model", ""}}};
    for (size_t i = 1; i < 3; ++i) {
        input.results[i].total = 0;
        input.results[i].pages = {{}};
    }
    ASSERT_TRUE(build()) << error;
    EXPECT_FALSE(output[0].fields[1]);
    EXPECT_FALSE(output[0].fields[2]);
    EXPECT_TRUE(output[0].colors.empty());
    EXPECT_TRUE(output[0].parts.empty());
    const auto previous = output;
    // A valid generic request/reply is still insufficient for this widget if
    // its selected owner is missing a required source.
    request.records.pop_back();
    input.results.pop_back();
    ASSERT_TRUE(validate_information_records(manifest, request, input, error)) << error;
    EXPECT_FALSE(build());
    EXPECT_EQ(output, previous);
}

TEST_F(WorkbenchAppearances, MixedOwnerRequestsUseOneBatchAndRejectExcessOrDuplicateOwners)
{
    const std::array owners{owner, ObjectHandle{ObjectID{40002}, ObjectType::placeable, 7}, ObjectHandle{ObjectID{40003}, ObjectType::door, 7}};
    std::vector<InformationRecordSelection> selected;
    ASSERT_TRUE(select_workbench_appearances(bindings, manifest, owners, LanguageID::english, selected, error)) << error;
    ASSERT_EQ(selected.size(), 5);
    EXPECT_EQ(selected[3].owner, owners[1]);
    EXPECT_EQ(selected[4].owner, owners[2]);
    const auto previous = selected;
    std::vector<ObjectHandle> excessive;
    for (uint32_t i = 0; i < 6; ++i) {
        excessive.push_back(ObjectHandle{ObjectID{50000 + i}, ObjectType::creature, 1});
    }
    for (auto invalid : {std::vector<ObjectHandle>{owner, owner}, std::vector<ObjectHandle>{area}, excessive}) {
        EXPECT_FALSE(select_workbench_appearances(bindings, manifest, invalid, LanguageID::english, selected, error));
        EXPECT_EQ(selected, previous);
    }
}

TEST_F(WorkbenchAppearances, RejectsMalformedAndStaleRepliesWithoutPartialPublication)
{
    ASSERT_TRUE(build()) << error;
    const auto previous = output;
    const auto good = input;
    for (int i = 0; i < 18; ++i) {
        input = good;
        switch (i) {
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
            ++input.catalogue_generation;
            break;
        case 4:
            ++input.manifest_subscription;
            break;
        case 5:
            input.results.pop_back();
            break;
        case 6:
            input.results[2].selection.owner = area;
            break;
        case 7:
            input.results[0].pages[0].strings[6] = "unknown";
            break;
        case 8:
            input.results[0].pages[0].strings[8] = "first";
            break;
        case 9:
            input.results[0].pages[0].integers[0] = -1;
            break;
        case 10:
            input.results[1].pages[0].integers[2] = 176;
            break;
        case 11:
            input.results[1].pages[0].integers[4] = 2;
            break;
        case 12:
            input.results[1].pages[0].integers[1] = 0;
            break;
        case 13:
            input.results[2].pages[0].integers[1] = 10;
            break;
        case 14:
            input.results[2].pages[0].integers[2] = 256;
            break;
        case 15:
            input.results[2].pages[0].strings[0] = std::string{"bad\0label", 9};
            break;
        case 16:
            input.results[0].pages[0].strings[9] = std::string{"\xff"};
            break;
        case 17:
            input.results[0].selection.arguments[0] = 99;
            break;
        }
        SCOPED_TRACE(i);
        EXPECT_FALSE(build());
        EXPECT_EQ(output, previous);
        EXPECT_NE(error.find("[client/appearance]"), std::string::npos) << error;
    }
}

TEST_F(WorkbenchAppearances, MissingRolesAndWrongColumnsRejectWithoutReplacingOutput)
{
    ASSERT_TRUE(build()) << error;
    const auto previous = output;
    const auto original = manifest;
    manifest.views[0].records.columns[2].type = DataValueType::integer;
    EXPECT_FALSE(build());
    EXPECT_EQ(output, previous);
    manifest = original;
    bindings[0].keys[0] = bindings[0].keys[1];
    EXPECT_FALSE(build());
    EXPECT_EQ(output, previous);
}
TEST_F(WorkbenchAppearances, OptionPagesUseInstalledColumnsAndRejectDuplicateIdsAtomically)
{
    bindings = {{WorkbenchAppearanceRole::options, "forms", {"key", "kind", "caption", "tag", "asset"}, {"locale", "cursor", "count"}, {}}};
    manifest.views = {{"forms", {}, 0, {3, "other.Option", {{"asset", "string", "string", DataValueType::string}, {"kind", "int", "int", DataValueType::integer}, {"caption", "string", "string", DataValueType::string}, {"tag", "string", "string", DataValueType::string}, {"key", "int", "int", DataValueType::integer}}, {"locale", "cursor", "count"}}}};
    ASSERT_TRUE(select_workbench_appearance_options(bindings, manifest, {&owner, 1}, LanguageID::english, AppearanceEditorField::appearance, -1, request.records, error)) << error;
    input.results = {{request.records[0], 130, {}}};
    for (uint32_t first = 0; first < 130; first += record_snapshot_page_limit) {
        const auto count = std::min(record_snapshot_page_limit, 130 - first);
        auto& page = input.results[0].pages.emplace_back();
        page.integers.resize(count, 0);
        for (uint32_t i = 0; i < count; ++i) {
            page.integers.push_back(int32_t(first + i));
        }
        page.strings.resize(count, "asset");
        for (uint32_t i = 0; i < count; ++i) {
            page.strings.push_back("Form " + std::to_string(first + i));
        }
        page.strings.resize(count * 3, "tag");
    }
    AppearanceCatalog catalog;
    ASSERT_TRUE(build_workbench_appearance_options(bindings, manifest, request, input, {&catalog, 1}, error)) << error;
    ASSERT_EQ(catalog.rows.size(), 130u);
    EXPECT_EQ(catalog.rows[0].id, 0);
    EXPECT_EQ(catalog.rows[2].id, 10);
    std::vector<uint32_t> matches;
    filter_appearance_catalog(catalog, "form 129", matches);
    ASSERT_EQ(matches.size(), 1u);
    EXPECT_EQ(catalog.rows[matches[0]].id, 129);
    EXPECT_FALSE(kernel::objects().valid(owner));
    input.results[0].pages.back().integers[2] = 0;
    EXPECT_FALSE(build_workbench_appearance_options(bindings, manifest, request, input, {&catalog, 1}, error));
    EXPECT_EQ(catalog.rows.size(), 130u);
    EXPECT_NE(find_appearance_catalog_row(catalog, 129), nullptr);
    input.results[0].pages.back().integers[2] = 128;
    request.records[0].arguments[1] = 127;
    input.results[0].selection = request.records[0];
    EXPECT_FALSE(build_workbench_appearance_options(bindings, manifest, request, input, {&catalog, 1}, error));
    EXPECT_EQ(catalog.rows.size(), 130u); // IDs at/before the cursor cannot advance enumeration.
}
TEST_F(WorkbenchAppearances, BodyOptionsUseDeclaredColumnsAndRejectInvalidRowsAtomically)
{
    bindings.push_back({WorkbenchAppearanceRole::body_options, "models", {"number", "caption", "note"}, {"part"}, {}});
    manifest.views.push_back({"models", {}, 0, {3, "other.BodyModel", {{"note", "string", "string", DataValueType::string}, {"number", "int", "int", DataValueType::integer}, {"caption", "string", "string", DataValueType::string}}, {"part"}}});
    std::ranges::sort(manifest.views, {}, &PropsetInformationView::name);
    ASSERT_TRUE(select_workbench_body_options(bindings, manifest, {&owner, 1}, 9, request.records, error)) << error;
    input.results = {{request.records[0], 2, {{{0, 255}, {}, {}, {"None", "Current", "No model", "Last model"}}}}};
    std::vector<AppearanceBodyOption> options;
    auto build_options = [&] { return build_workbench_body_options(bindings, manifest, request, input, {&options, 1}, error); };
    ASSERT_TRUE(build_options()) << error;
    ASSERT_EQ(options.size(), 2u);
    EXPECT_EQ(options[1].id, 255);
    EXPECT_EQ(options[1].label, "Last model");
    EXPECT_EQ(options[1].detail, "Current");
    const auto retained = options;
    const auto valid = input;
    for (int failure = 0; failure < 6; ++failure) {
        input = valid;
        auto& page = input.results[0].pages[0];
        switch (failure) {
        case 0:
            page.integers[0] = -1;
            break;
        case 1:
            page.integers[1] = 256;
            break;
        case 2:
            page.integers[1] = 0;
            break;
        case 3:
            page.strings[2].clear();
            break;
        case 4:
            page.strings[0].assign(257, 'x');
            break;
        case 5:
            ++input.generation;
            break;
        }
        EXPECT_FALSE(build_options()) << failure;
        ASSERT_EQ(options.size(), retained.size());
        for (size_t i = 0; i < options.size(); ++i) {
            EXPECT_EQ(options[i].id, retained[i].id);
            EXPECT_EQ(options[i].label, retained[i].label);
            EXPECT_EQ(options[i].detail, retained[i].detail);
        }
    }
    const auto selected = request.records;
    const std::array duplicate{owner, owner};
    EXPECT_FALSE(select_workbench_body_options(bindings, manifest, duplicate, 9, request.records, error));
    EXPECT_EQ(request.records, selected);
    EXPECT_FALSE(select_workbench_body_options(bindings, manifest, {&owner, 1}, -1, request.records, error));
    EXPECT_EQ(request.records, selected);
}
TEST_F(WorkbenchAppearances, ItemModelOptionsUseDeclaredColumnsAndRejectInvalidRowsAtomically)
{
    const ObjectHandle item{ObjectID{40009}, ObjectType::item, 7};
    bindings.push_back({WorkbenchAppearanceRole::item_model_options, "item_models", {"num", "packed", "caption", "note"}, {"part", "axis"}, {}});
    manifest.views.push_back({"item_models", {}, 0, {3, "other.ItemModel", {{"note", "string", "string", DataValueType::string}, {"packed", "int", "int", DataValueType::integer}, {"num", "int", "int", DataValueType::integer}, {"caption", "string", "string", DataValueType::string}}, {"part", "axis"}}});
    std::ranges::sort(manifest.views, {}, &PropsetInformationView::name);
    ASSERT_TRUE(select_workbench_item_model_options(bindings, manifest, {&item, 1}, 0, 1, request.records, error)) << error;
    input.results = {{request.records[0], 2, {{{12, 23, 1, 2}, {}, {}, {"Current", "", "Model 1", "Model 2"}}}}};
    std::vector<ItemEditorModelOption> options;
    auto build_options = [&] { return build_workbench_item_model_options(bindings, manifest, request, input, {&options, 1}, error); };
    ASSERT_TRUE(build_options()) << error;
    ASSERT_EQ(options.size(), 2u);
    EXPECT_EQ(options[0].value, 1);
    EXPECT_EQ(options[0].packed_value, 12);
    EXPECT_EQ(options[0].label, "Model 1");
    EXPECT_EQ(options[0].detail, "Current");
    EXPECT_EQ(options[1].value, 2);
    EXPECT_EQ(options[1].packed_value, 23);
    const auto retained = options;
    const auto valid = input;
    for (int failure = 0; failure < 6; ++failure) {
        input = valid;
        auto& page = input.results[0].pages[0];
        switch (failure) {
        case 0:
            page.integers[2] = -1;
            break;
        case 1:
            page.integers[3] = 1; // Duplicate/unordered value
            break;
        case 2:
            page.integers[1] = 256; // Out-of-range packed value
            break;
        case 3:
            page.strings[2].clear();
            break;
        case 4:
            page.strings[0].assign(257, 'x');
            break;
        case 5:
            ++input.generation;
            break;
        }
        EXPECT_FALSE(build_options()) << failure;
        ASSERT_EQ(options.size(), retained.size());
        for (size_t i = 0; i < options.size(); ++i) {
            EXPECT_EQ(options[i].value, retained[i].value);
            EXPECT_EQ(options[i].packed_value, retained[i].packed_value);
            EXPECT_EQ(options[i].label, retained[i].label);
            EXPECT_EQ(options[i].detail, retained[i].detail);
        }
    }
    const auto selected = request.records;
    const std::array duplicate{item, item};
    EXPECT_FALSE(select_workbench_item_model_options(bindings, manifest, duplicate, 0, 0, request.records, error));
    EXPECT_FALSE(select_workbench_item_model_options(bindings, manifest, {&owner, 1}, 0, 0, request.records, error));
    EXPECT_FALSE(select_workbench_item_model_options(bindings, manifest, {&item, 1}, -1, 0, request.records, error));
    EXPECT_FALSE(select_workbench_item_model_options(bindings, manifest, {&item, 1}, 0, 2, request.records, error));
    EXPECT_EQ(request.records, selected);
}
} // namespace
