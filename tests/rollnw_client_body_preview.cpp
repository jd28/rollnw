#include "workbench_body_preview.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::smalls;
using namespace nw::server;
using namespace nw::toolset;

TEST(BodyPreviewDeclarations, InstalledAlternateAndEmptyBindingsAreOwnedAndInvalidHooksReject)
{
    auto& runtime = kernel::runtime();
    runtime.add_module_path("stdlib/toolset");
    std::vector<BodyPreviewBinding> output;
    std::string error;
    ASSERT_TRUE(load_body_preview_bindings(runtime, "toolset.ui", output, error)) << error;
    ASSERT_EQ(output.size(), 2);
    EXPECT_EQ(output[0].source, "creature_body_setup");
    EXPECT_EQ(output[1].source, "creature_body_models");
    const auto installed = output;
    const std::string shape = R"(
type Binding { role: string; source: string; columns: array!(string); };
fn __toolset_body_preview_bindings_v1(): array!(Binding) { return {
)";
    const std::string rows = R"(
Binding {role = "models", source = "parts", columns = {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j"}},
Binding {role = "setup", source = "form", columns = {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j"}}
)";
    ASSERT_NE(runtime.load_module_from_source("test.body_bindings", shape + rows + "}; }"), nullptr);
    ASSERT_TRUE(load_body_preview_bindings(runtime, "test.body_bindings", output, error)) << error;
    EXPECT_EQ(output[0].role, BodyPreviewRole::models);
    EXPECT_EQ(output[1].source, "form");
    ASSERT_NE(runtime.load_module_from_source("test.body_empty", shape + "}; }"), nullptr);
    ASSERT_TRUE(load_body_preview_bindings(runtime, "test.body_empty", output, error)) << error;
    EXPECT_TRUE(output.empty());
    output = installed;
    const std::array invalid{
        std::string{"fn __toolset_body_preview_bindings_v1(): int { return 3; }"},
        std::string{"fn __toolset_body_preview_bindings_v1(): array!(int) { return {}; }"},
        shape + R"(Binding {role = "setup", source = "form", columns = {}}}; })",
        shape + rows + R"(, Binding {role = "models", source = "x", columns = {}}}; })"};
    for (size_t i = 0; i < invalid.size(); ++i) {
        const auto name = "test.body_invalid_" + std::to_string(i);
        ASSERT_NE(runtime.load_module_from_source(name, invalid[i]), nullptr);
        EXPECT_FALSE(load_body_preview_bindings(runtime, name, output, error));
        EXPECT_EQ(output, installed);
        EXPECT_NE(error.find(name), error.npos) << error;
    }
}

class BodyPreviews : public ::testing::Test {
protected:
    ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    ObjectHandle area{ObjectID{40000}, ObjectType::area, 7};
    std::vector<BodyPreviewBinding> bindings{
        {BodyPreviewRole::setup, "form", {"look", "variant", "rigs", "mask", "tints", "scale_a", "scale_b", "scale_c", "parts", "hands"}},
        {BodyPreviewRole::models, "pieces", {"mesh", "palette", "to", "from", "kind", "slot", "part", "source", "value", "flags"}}};
    PropsetManifest manifest{7, 9, {}, {
                                           {"form", {}, 0, {3, "other.Form", {{"unused", "string[2]", "string", DataValueType::string, true, 2}, {"variant", "int", "int", DataValueType::integer}, {"rigs", "resref[3]", "resref", DataValueType::resref, true, 3}, {"look", "int", "int", DataValueType::integer}, {"mask", "int", "int", DataValueType::integer}, {"tints", "int[10]", "int", DataValueType::integer, true, 10}, {"scale_c", "float", "float", DataValueType::floating}, {"scale_a", "float", "float", DataValueType::floating}, {"scale_b", "float", "float", DataValueType::floating}, {"hands", "bool", "bool", DataValueType::boolean}, {"parts", "bool", "bool", DataValueType::boolean}}, {}}},
                                           {"pieces", {}, 0, {3, "other.Piece", {{"unused", "int[2]", "int", DataValueType::integer, true, 2}, {"from", "resref", "resref", DataValueType::resref}, {"note", "string", "string", DataValueType::string}, {"mesh", "resref", "resref", DataValueType::resref}, {"palette", "resref", "resref", DataValueType::resref}, {"to", "resref", "resref", DataValueType::resref}, {"slot", "int", "int", DataValueType::integer}, {"kind", "int", "int", DataValueType::integer}, {"part", "int", "int", DataValueType::integer}, {"source", "int", "int", DataValueType::integer}, {"value", "int", "int", DataValueType::integer}, {"flags", "int", "int", DataValueType::integer}}, {}}},
                                       }};
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1, area};
    InformationRecordsView input;
    WorkbenchBodyPreviews output;
    std::string error;
    void models(uint32_t total)
    {
        auto& result = input.results[1];
        result.total = total;
        result.pages.clear();
        for (uint32_t first = 0; first < total || (first == 0 && total == 0); first += 128) {
            const auto count = std::min(128u, total - first);
            auto& page = result.pages.emplace_back();
            page.integers.resize(count * 8);
            for (uint32_t r = 0; r < count; ++r) {
                page.integers[2 * count + r] = -1;
                page.integers[3 * count + r] = 2;
                page.integers[4 * count + r] = int32_t(first + r);
                page.integers[5 * count + r] = 7;
                page.integers[6 * count + r] = 9;
            }
            page.strings.resize(count * 5);
            for (uint32_t r = 0; r < count; ++r) {
                page.strings[r] = "socket_from";
                page.strings[count + r] = "Ignored extra string";
                page.strings[2 * count + r] = "piece_" + std::to_string(first + r);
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
        ASSERT_TRUE(select_workbench_body_previews(bindings, manifest, {&owner, 1}, request.records, error)) << error;
        input = {{7, 6, 11}, area, 9, 5, 77, {}};
        input.results.push_back({request.records[0], 1, {{{4, 100000, 771, 0, 255, 0, 0, 0, 0, 0, 0, 22, 23}, {3, 1, 2}, {1, 0}, {"ignored", "extra", "first_rig", "second_rig", ""}}}});
        input.results.push_back({request.records[1], 0, {}});
        models(130);
        std::string encoded;
        ASSERT_TRUE(encode_information_records({&input, 1}, {&encoded, 1}, error)) << error;
        const std::string_view bytes = encoded;
        ASSERT_TRUE(decode_information_records({&bytes, 1}, {&input, 1}, error)) << error;
    }
    bool build() { return build_workbench_body_previews(bindings, manifest, request, input, output, error); }
};

TEST_F(BodyPreviews, StandaloneScopeDecodesWithoutNativeObjectsAndRejectsMismatchedSource)
{
    const auto count = kernel::objects().object_count();
    request.area = ObjectHandle{};
    request.object = input.scope = owner;
    std::string wire;
    ASSERT_TRUE(encode_view_interests({&request, 1}, {&wire, 1}, error)) << error;
    const std::string_view bytes = wire;
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&request, 1}, error)) << error;
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(output.scope, owner);
    EXPECT_EQ(output.objects[0].models.size(), 130u);
    EXPECT_FALSE(kernel::objects().valid(owner));
    EXPECT_EQ(kernel::objects().object_count(), count);
    const auto* retained = output.objects.data();
    ++input.scope.version;
    EXPECT_FALSE(build());
    EXPECT_EQ(output.objects.data(), retained);
    EXPECT_EQ(output.scope, owner);
    for (const auto type : {ObjectType::invalid, ObjectType::module, ObjectType::tile, ObjectType::player}) {
        auto invalid = output;
        invalid.scope.type = type;
        EXPECT_FALSE(validate_workbench_body_previews(invalid, error)) << int(type);
    }
}

TEST_F(BodyPreviews, AlternateColumnsFixedArraysAndSecondPageBecomeOwnedValues)
{
    const auto count = kernel::objects().object_count();
    ASSERT_FALSE(kernel::objects().valid(owner));
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(output.context, input.context);
    ASSERT_EQ(output.objects.size(), 1);
    const auto& body = output.objects[0];
    EXPECT_EQ(body.owner, owner);
    EXPECT_EQ(body.selection.appearance, 100000);
    EXPECT_EQ(body.selection.body_variant, 4);
    EXPECT_EQ(body.display.models, (std::vector<std::string>{"first_rig", "second_rig"}));
    EXPECT_EQ(body.colors.data[1], 255);
    EXPECT_EQ(body.colors.data[9], 23);
    EXPECT_EQ(body.palette_mask, 771);
    EXPECT_EQ(body.display.wing_tail_scale, 1);
    EXPECT_EQ(body.display.helmet_scale, 2);
    EXPECT_EQ(body.display.hand_item_scale, 3);
    EXPECT_TRUE(body.display.hand_item_visible);
    EXPECT_FALSE(body.display.humanoid);
    ASSERT_EQ(body.models.size(), 130);
    EXPECT_EQ(body.models[129].model, "piece_129");
    EXPECT_EQ(body.models[129].part, 129);
    EXPECT_EQ(body.models[129].source_part, 7);
    EXPECT_EQ(body.models[129].model_part, 9);
    EXPECT_EQ(body.models[129].slot, -1);
    EXPECT_EQ(body.models[129].attach_from, "socket_from");
    input = {};
    manifest = {};
    bindings.clear();
    EXPECT_EQ(body.models[128].model, "piece_128");
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(BodyPreviews, AcceptsFullIncarnationRangeZeroSequenceAndOpaquePartTags)
{
    manifest.world = input.context.world = request.key.context.world = UINT64_MAX;
    request.source_sequence = input.context.sequence = 0;
    input.results[1].pages[0].integers[4 * 128] = -1;
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(output.context.world, UINT64_MAX);
    EXPECT_EQ(output.context.sequence, 0);
    EXPECT_EQ(output.objects[0].models[0].part, -1);
}

TEST_F(BodyPreviews, EightOwnersUseOneBoundedRequestAndRejectDuplicateOrUnsupportedOwners)
{
    std::vector<ObjectHandle> owners;
    for (uint32_t i = 0; i < 8; ++i) {
        owners.emplace_back(ObjectID{50000 + i}, ObjectType::creature, 1);
    }
    std::vector<InformationRecordSelection> selections;
    ASSERT_TRUE(select_workbench_body_previews(bindings, manifest, owners, selections, error)) << error;
    ASSERT_EQ(selections.size(), 16);
    EXPECT_EQ(selections[14].owner, owners[7]);
    const auto previous = selections;
    owners.push_back(ObjectHandle{ObjectID{50009}, ObjectType::creature, 1});
    for (const auto& invalid : {owners, std::vector<ObjectHandle>{owner, owner}, std::vector<ObjectHandle>{area}, std::vector<ObjectHandle>{}}) {
        EXPECT_FALSE(select_workbench_body_previews(bindings, manifest, invalid, selections, error));
        EXPECT_EQ(selections, previous);
    }
}

TEST_F(BodyPreviews, EmptyModelsAreValidButPartialPairsAndMalformedRepliesRejectAtomically)
{
    models(0);
    ASSERT_TRUE(build()) << error;
    EXPECT_TRUE(output.objects[0].models.empty());
    models(130);
    const auto good = input;
    output.objects[0].display.models = {"retained"};
    for (int i = 0; i < 19; ++i) {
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
            ++input.manifest_subscription;
            break;
        case 4:
            ++input.catalogue_generation;
            break;
        case 5:
            input.scope = owner;
            break;
        case 6:
            input.results.pop_back();
            break;
        case 7:
            input.results[1].pages.pop_back();
            break;
        case 8:
            input.results[1].pages[1].integers.pop_back();
            break;
        case 9:
            input.results[0].pages[0].integers[3] = -1;
            break;
        case 10:
            input.results[0].pages[0].integers[3] = 256;
            break;
        case 11:
            input.results[0].pages[0].reals[1] = -1;
            break;
        case 12:
            input.results[0].pages[0].strings[2].clear();
            break;
        case 13:
            input.results[0].pages[0].integers[2] = -1;
            break;
        case 14:
            input.results[0].pages[0].integers[0] = -1;
            break;
        case 15:
            input.results[1].pages[1].integers[14] = -1;
            break;
        case 16:
            input.results[1].pages[1].strings[4].clear();
            break;
        case 17:
            input.results[0].total = 2;
            break;
        case 18:
            models(131);
            break;
        }
        EXPECT_FALSE(build()) << i;
        EXPECT_EQ(output.objects[0].display.models, (std::vector<std::string>{"retained"})) << i;
        EXPECT_FALSE(error.empty()) << i;
    }
    input = good;
    request.records.pop_back();
    input.results.pop_back();
    ASSERT_TRUE(validate_information_records(manifest, request, input, error)) << error;
    EXPECT_FALSE(build());
    EXPECT_EQ(output.objects[0].display.models[0], "retained");
}

TEST_F(BodyPreviews, IncompatibleBindingsSchemasAndAudiencesRejectBeforeCapture)
{
    const auto original = manifest;
    const auto selected = request.records;
    for (int i = 0; i < 6; ++i) {
        manifest = original;
        switch (i) {
        case 0:
            manifest.views[0].records.clients = 1;
            break;
        case 1:
            manifest.views[0].records.parameters = {"unexpected"};
            break;
        case 2:
            manifest.views[0].records.columns[2].extent = 2;
            break;
        case 3:
            manifest.views[1].records.columns[3].type = DataValueType::integer;
            break;
        case 4:
            manifest.views[0].records.columns[1].name = "unknown";
            break;
        case 5:
            manifest.views[0].records.columns[2].fixed_array = false;
            break;
        }
        EXPECT_FALSE(select_workbench_body_previews(bindings, manifest, {&owner, 1}, request.records, error)) << i;
        EXPECT_EQ(request.records, selected);
    }
    manifest = original;
    bindings[1].source = bindings[0].source;
    EXPECT_FALSE(select_workbench_body_previews(bindings, manifest, {&owner, 1}, request.records, error));
}

} // namespace
