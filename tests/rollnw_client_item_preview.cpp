#include "workbench_item_preview.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace {
using namespace nw;
using namespace nw::smalls;
using namespace nw::server;
using namespace nw::toolset;

nlohmann::json signature(const WorkbenchItemPreviews& values)
{
    nlohmann::json result = {values.context.world, values.context.subscription, values.context.sequence,
        values.scope.to_ull(), values.generation, values.manifest_subscription, values.catalogue_generation};
    for (const auto& object : values.objects) {
        const auto& visual = object.visual;
        nlohmann::json models = nlohmann::json::array();
        for (const auto& row : visual.models) {
            models.push_back({row.model.view(), row.plt_texture.view(), row.attach_to.view(), row.attach_from.view(),
                row.kind, row.slot, row.part, row.source_part, row.model_part, row.flags, row.plt_color_mask, row.plt_colors.data});
        }
        result.push_back({visual.owner.to_ull(), visual.appearance, visual.body_variant, visual.base_plt_color_mask,
            visual.base_plt_colors.data, object.mannequin, object.display.models, object.display.error,
            object.display.wing_tail_scale, object.display.helmet_scale, object.display.hand_item_scale,
            object.display.humanoid, object.display.hand_item_visible, models});
    }
    return result;
}

TEST(ItemPreviewDeclarations, InstalledAlternateEmptyAndMalformedBindingsUseTheSharedReader)
{
    auto& runtime = kernel::runtime();
    runtime.add_module_path("stdlib/toolset");
    std::vector<PreviewRecordBinding> output;
    std::string error;
    ASSERT_TRUE(load_item_preview_bindings(runtime, "toolset.ui", output, error)) << error;
    ASSERT_EQ(output.size(), 2u);
    EXPECT_EQ(output[0].source, "item_preview_setup");
    EXPECT_EQ(output[1].columns.size(), 12u);
    const auto original = output;
    const std::string shape = R"(
type Binding { role: string; source: string; columns: array!(string); };
fn __toolset_item_preview_bindings_v1(): array!(Binding) { return {
)";
    const std::string rows = R"(
Binding {role = "models", source = "pieces", columns = {"a","b","c","d","e","f","g","h","i","j","k","l"}},
Binding {role = "setup", source = "form", columns = {"a","b","c","d","e","f","g","h","i","j","k"}}
)";
    ASSERT_NE(runtime.load_module_from_source("test.item_bindings", shape + rows + "}; }"), nullptr);
    ASSERT_TRUE(load_item_preview_bindings(runtime, "test.item_bindings", output, error)) << error;
    EXPECT_EQ(output[0].role, PreviewRecordRole::models);
    EXPECT_EQ(output[1].source, "form");
    ASSERT_NE(runtime.load_module_from_source("test.item_empty", shape + "}; }"), nullptr);
    ASSERT_TRUE(load_item_preview_bindings(runtime, "test.item_empty", output, error)) << error;
    EXPECT_TRUE(output.empty());
    output = original;
    const std::array invalid{
        std::string{"fn __toolset_item_preview_bindings_v1(): int { return 3; }"},
        shape + R"(Binding {role = "setup", source = "form", columns = {}}}; })",
        shape + rows + R"(, Binding {role = "models", source = "extra", columns = {}}}; })"};
    for (size_t i = 0; i < invalid.size(); ++i) {
        const auto module = "test.item_invalid_" + std::to_string(i);
        ASSERT_NE(runtime.load_module_from_source(module, invalid[i]), nullptr);
        EXPECT_FALSE(load_item_preview_bindings(runtime, module, output, error));
        EXPECT_EQ(output, original);
        EXPECT_NE(error.find(module), error.npos) << error;
    }
}

class ItemPreviewRecords : public ::testing::Test {
protected:
    ObjectHandle owner{ObjectID{40001}, ObjectType::item, 7};
    ObjectHandle area{ObjectID{40000}, ObjectType::area, 7};
    std::vector<PreviewRecordBinding> bindings{
        {PreviewRecordRole::setup, "form", {"look", "variant", "rigs", "mask", "tints", "scale_a", "scale_b", "scale_c", "parts", "hands", "rigged"}},
        {PreviewRecordRole::models, "pieces", {"mesh", "palette", "to", "from", "kind", "slot", "part", "source", "value", "flags", "mask", "tints"}}};
    PropsetManifest manifest{7, 9, {}, {
                                           {"form", {}, 0, {3, "other.Form", {{"unused", "string[2]", "string", DataValueType::string, true, 2}, {"variant", "int", "int", DataValueType::integer}, {"rigs", "resref[3]", "resref", DataValueType::resref, true, 3}, {"look", "int", "int", DataValueType::integer}, {"mask", "int", "int", DataValueType::integer}, {"tints", "int[10]", "int", DataValueType::integer, true, 10}, {"scale_c", "float", "float", DataValueType::floating}, {"scale_a", "float", "float", DataValueType::floating}, {"scale_b", "float", "float", DataValueType::floating}, {"rigged", "bool", "bool", DataValueType::boolean}, {"hands", "bool", "bool", DataValueType::boolean}, {"parts", "bool", "bool", DataValueType::boolean}}, {"costume"}}},
                                           {"pieces", {}, 0, {3, "other.Piece", {{"unused", "int[2]", "int", DataValueType::integer, true, 2}, {"from", "resref", "resref", DataValueType::resref}, {"note", "string", "string", DataValueType::string}, {"mesh", "resref", "resref", DataValueType::resref}, {"palette", "resref", "resref", DataValueType::resref}, {"to", "resref", "resref", DataValueType::resref}, {"slot", "int", "int", DataValueType::integer}, {"kind", "int", "int", DataValueType::integer}, {"part", "int", "int", DataValueType::integer}, {"source", "int", "int", DataValueType::integer}, {"value", "int", "int", DataValueType::integer}, {"flags", "int", "int", DataValueType::integer}, {"tints", "int[10]", "int", DataValueType::integer, true, 10}, {"mask", "int", "int", DataValueType::integer}}, {"costume"}}},
                                       }};
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1, area};
    InformationRecordsView input;
    WorkbenchItemPreviews output;
    std::string error;
    void models(uint32_t total, bool mannequin = true)
    {
        auto& result = input.results[1];
        result.total = total;
        result.pages.clear();
        for (uint32_t first = 0; first < total || (first == 0 && total == 0); first += 128) {
            const auto count = std::min(128u, total - first);
            auto& page = result.pages.emplace_back();
            page.integers.resize(count * 19);
            page.strings.resize(count * 5);
            for (uint32_t r = 0; r < count; ++r) {
                page.integers[2 * count + r] = -1;
                page.integers[3 * count + r] = mannequin ? 2 : 1;
                page.integers[4 * count + r] = int32_t(first + r);
                page.integers[5 * count + r] = 7;
                page.integers[6 * count + r] = 9;
                for (size_t j = 0; j < 10; ++j) {
                    page.integers[8 * count + r * 10 + j] = int32_t((first + r + j) % 256);
                }
                page.integers[18 * count + r] = 1023;
                page.strings[r] = "socket_from";
                page.strings[count + r] = "Ignored extra string";
                page.strings[2 * count + r] = "piece_" + std::to_string(first + r);
                page.strings[3 * count + r] = "plt_texture";
                page.strings[4 * count + r] = "socket_to";
            }
        }
    }
    void SetUp() override
    {
        request.source_sequence = 11;
        request.propset_generation = 9;
        request.catalogue_generation = 77;
        request.manifest_subscription = 5;
        const ItemPreviewSelection selected{owner, 37}; // Alternate profile value, not an NWN gender.
        ASSERT_TRUE(select_workbench_item_previews(bindings, manifest, {&selected, 1}, request.records, error)) << error;
        input = {{7, 6, 11}, area, 9, 5, 77, {}};
        input.results.push_back({request.records[0], 1, {{{4, 100000, 771, 0, 255, 0, 0, 0, 0, 0, 0, 22, 23}, {3, 1, 2}, {1, 1, 0}, {"ignored", "extra", "first_rig", "second_rig", ""}}}});
        input.results.push_back({request.records[1], 0, {}});
        models(130);
        std::string wire;
        ASSERT_TRUE(encode_information_records({&input, 1}, {&wire, 1}, error)) << error;
        const std::string_view bytes = wire;
        ASSERT_TRUE(decode_information_records({&bytes, 1}, {&input, 1}, error)) << error;
    }
    bool build() { return build_workbench_item_previews(bindings, manifest, request, input, output, error); }
};

TEST_F(ItemPreviewRecords, StandaloneAndInventoryScopesRetainOrderedValuesAndRejectMismatchedSource)
{
    const auto count = kernel::objects().object_count();
    request.area = ObjectHandle{};
    const std::array scopes{owner,
        ObjectHandle{ObjectID{60001}, ObjectType::creature, 7},
        ObjectHandle{ObjectID{60002}, ObjectType::placeable, 7},
        ObjectHandle{ObjectID{60003}, ObjectType::store, 7},
        ObjectHandle{ObjectID{60004}, ObjectType::item, 7}};
    for (const auto scope : scopes) {
        request.object = input.scope = scope;
        std::string wire;
        ASSERT_TRUE(encode_view_interests({&request, 1}, {&wire, 1}, error)) << error;
        const std::string_view bytes = wire;
        ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&request, 1}, error)) << error;
        ASSERT_TRUE(build()) << error;
        EXPECT_EQ(output.scope, scope);
        EXPECT_EQ(output.objects[0].visual.owner, owner);
        EXPECT_EQ(output.objects[0].visual.models.size(), 130u);
        const auto* retained = output.objects.data();
        ++input.scope.version;
        EXPECT_FALSE(build());
        EXPECT_EQ(output.objects.data(), retained);
        EXPECT_EQ(output.scope, scope);
    }
    for (const auto type : {ObjectType::invalid, ObjectType::module, ObjectType::tile, ObjectType::player}) {
        auto invalid = output;
        invalid.scope.type = type;
        EXPECT_FALSE(validate_workbench_item_previews(invalid, error)) << int(type);
    }
    EXPECT_FALSE(kernel::objects().valid(owner));
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(ItemPreviewRecords, RenamedReorderedColumnsAndSecondPagePalettesRetainTheServerItemIdentity)
{
    const auto count = kernel::objects().object_count();
    ASSERT_FALSE(kernel::objects().valid(owner));
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(output.objects.size(), 1u);
    const auto& object = output.objects[0];
    EXPECT_TRUE(object.mannequin);
    EXPECT_EQ(object.visual.owner, owner);
    EXPECT_EQ(object.visual.appearance, 100000);
    EXPECT_EQ(object.visual.body_variant, 4);
    EXPECT_EQ(object.visual.base_plt_colors.data[9], 23);
    EXPECT_EQ(object.visual.base_plt_color_mask, 771);
    EXPECT_EQ(object.display.models, (std::vector<std::string>{"first_rig", "second_rig"}));
    EXPECT_EQ(object.display.wing_tail_scale, 1);
    EXPECT_EQ(object.display.helmet_scale, 2);
    EXPECT_EQ(object.display.hand_item_scale, 3);
    ASSERT_EQ(object.visual.models.size(), 130u);
    for (size_t i : {0u, 127u, 128u, 129u}) {
        const auto& model = object.visual.models[i];
        EXPECT_EQ(model.model.view(), "piece_" + std::to_string(i));
        EXPECT_EQ(model.plt_texture.view(), "plt_texture");
        EXPECT_EQ(model.attach_to.view(), "socket_to");
        EXPECT_EQ(model.attach_from.view(), "socket_from");
        EXPECT_EQ(model.plt_color_mask, 1023);
        for (size_t j = 0; j < 10; ++j) {
            EXPECT_EQ(model.plt_colors.data[j], (i + j) % 256);
        }
    }
    const auto prior = signature(output);
    input = {};
    manifest = {};
    bindings.clear();
    EXPECT_EQ(signature(output), prior);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(ItemPreviewRecords, StandaloneAndEmptyModelBatchesNeedNoRig)
{
    auto& setup = input.results[0].pages[0];
    setup.booleans[0] = 0;
    setup.integers[1] = -1;
    setup.strings[2].clear();
    setup.strings[3].clear();
    for (uint32_t count : {3u, 1u, 0u}) {
        models(count, false);
        ASSERT_TRUE(build()) << error;
        EXPECT_FALSE(output.objects[0].mannequin);
        EXPECT_EQ(output.objects[0].visual.owner, owner);
        EXPECT_EQ(output.objects[0].visual.models.size(), count);
        EXPECT_TRUE(output.objects[0].display.models.empty());
    }
}

TEST_F(ItemPreviewRecords, InvalidRepliesAndMetadataNeverReplacePreviouslyDecodedValues)
{
    ASSERT_TRUE(build()) << error;
    const auto prior = signature(output);
    const auto original_input = input;
    const auto original_manifest = manifest;
    const auto original_request = request;
    const auto original_bindings = bindings;
    for (int mode = 0; mode < 21; ++mode) {
        input = original_input;
        manifest = original_manifest;
        request = original_request;
        bindings = original_bindings;
        auto& setup = input.results[0].pages[0];
        auto& last = input.results[1].pages[1];
        if (mode == 0) { input.context.world++; }
        if (mode == 1) { input.generation++; }
        if (mode == 2) { input.results[0].total = 0; }
        if (mode == 3) { setup.strings[2].clear(); } // Candidate gap.
        if (mode == 4) { setup.reals[0] = -1; }
        if (mode == 5) { setup.integers[3] = 256; }
        if (mode == 6) { last.integers[16] = -1; } // Second-page palette, not scalar data.
        if (mode == 7) { last.integers[36] = 1024; }
        if (mode == 8) { last.strings[4] = std::string(Resref::maximum_size + 1, 'x'); }
        if (mode == 9) { last.integers[14] = -1; } // Unknown flags.
        if (mode == 10) { last.integers[6] = 5; }  // Unknown model kind.
        if (mode == 11) { setup.booleans[0] = 0; } // Standalone cannot supply a rig.
        if (mode == 12) { models(131); }
        if (mode == 13) { manifest.views[1].records.columns.back().type = DataValueType::floating; }
        if (mode == 14) { bindings[1].columns[11] = "missing"; }
        if (mode == 15) { bindings[1].columns[11] = bindings[1].columns[0]; }
        if (mode == 16) {
            request.records[1].arguments[0]++;
            input.results[1].selection = request.records[1];
        }
        if (mode == 17) {
            std::swap(request.records[0], request.records[1]);
            std::swap(input.results[0], input.results[1]);
        }
        if (mode == 18) { input.results[1].pages.pop_back(); }
        if (mode == 19) { setup.strings[2].assign("bad\0name", 8); }
        if (mode == 20) { manifest.views[1].records.parameters.push_back("extra"); }
        EXPECT_FALSE(build()) << mode;
        EXPECT_EQ(signature(output), prior) << mode;
        EXPECT_NE(error.find("[ec]"), error.npos) << mode << ": " << error;
    }
}

TEST_F(ItemPreviewRecords, EightOwnerSelectionsUseOneBatchAndKeepVariantsOpaque)
{
    std::vector<ItemPreviewSelection> choices;
    for (uint32_t i = 0; i < 8; ++i) {
        choices.push_back({ObjectHandle{ObjectID{40001 + i}, ObjectType::item, 7}, int32_t(i) - 3});
    }
    std::vector<InformationRecordSelection> selected;
    ASSERT_TRUE(select_workbench_item_previews(bindings, manifest, choices, selected, error)) << error;
    ASSERT_EQ(selected.size(), 16u);
    for (size_t i = 0; i < 8; ++i) {
        EXPECT_EQ(selected[i * 2].owner, choices[i].owner);
        EXPECT_EQ(selected[i * 2].arguments, (std::vector<int32_t>{choices[i].variant}));
        EXPECT_EQ(selected[i * 2 + 1].arguments, selected[i * 2].arguments);
    }
    const auto prior = selected;
    choices.push_back(choices[0]);
    EXPECT_FALSE(select_workbench_item_previews(bindings, manifest, choices, selected, error));
    choices.pop_back();
    choices[7] = choices[0];
    EXPECT_FALSE(select_workbench_item_previews(bindings, manifest, choices, selected, error));
    choices.resize(1);
    choices[0].owner.type = ObjectType::creature;
    EXPECT_FALSE(select_workbench_item_previews(bindings, manifest, choices, selected, error));
    EXPECT_FALSE(select_workbench_item_previews(bindings, manifest, {}, selected, error));
    EXPECT_EQ(selected, prior);
}
} // namespace
