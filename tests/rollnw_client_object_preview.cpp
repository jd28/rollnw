#include "workbench_item_preview.hpp"
#include "workbench_object_preview.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <limits>

namespace {
using namespace nw;
using namespace nw::smalls;
using namespace nw::server;
using namespace nw::toolset;

nlohmann::json signature(const WorkbenchObjectPreviews& values)
{
    nlohmann::json result = {values.context.world, values.context.subscription, values.context.sequence,
        values.scope.to_ull(), values.generation, values.manifest_subscription, values.catalogue_generation};
    for (const auto& object : values.objects) {
        const auto& v = object.visual;
        nlohmann::json models = nlohmann::json::array(), lights = nlohmann::json::array();
        for (const auto& row : v.models) {
            models.push_back({row.model.view(), row.plt_texture.view(), row.attach_to.view(), row.attach_from.view(),
                row.kind, row.slot, row.part, row.source_part, row.model_part, row.flags, row.plt_color_mask, row.plt_colors.data});
        }
        for (const auto& row : v.lights) {
            lights.push_back({row.light_color, row.light_offset.x, row.light_offset.y, row.light_offset.z});
        }
        result.push_back({object.available, v.owner.to_ull(), v.appearance, v.body_variant, v.hold_animation.view(), v.base_plt_color_mask,
            v.base_plt_colors.data, object.display.models, object.display.error, object.display.wing_tail_scale,
            object.display.helmet_scale, object.display.hand_item_scale, object.display.humanoid, object.display.hand_item_visible, models, lights});
    }
    return result;
}

TEST(ObjectPreviewDeclarations, InstalledBindingsHaveThreeRolesAndMalformedHooksPreserveOutput)
{
    auto& rt = kernel::runtime();
    rt.add_module_path("stdlib/toolset");
    std::vector<PreviewRecordBinding> output;
    std::string error;
    ASSERT_TRUE(load_object_preview_bindings(rt, "toolset.ui", output, error)) << error;
    ASSERT_EQ(output.size(), 3u);
    EXPECT_EQ(output[2].role, PreviewRecordRole::lights);
    EXPECT_EQ(output[2].source, "object_visual_lights");
    const std::string prefix = R"(type B {role: string; source: string; columns: array!(string);};
fn __toolset_object_preview_bindings_v1(): array!(B) {return {)";
    const std::string rows = R"(
B {role = "lights", source = "lamps", columns = {"a","b","c","d"}},
B {role = "models", source = "pieces", columns = {"a","b","c","d","e","f","g","h","i","j","k","l"}},
B {role = "setup", source = "form", columns = {"a","b","c","d","e","f","g","h","i","j","k","l"}}
)";
    ASSERT_NE(rt.load_module_from_source("test.object_binding", prefix + rows + "};}"), nullptr);
    ASSERT_TRUE(load_object_preview_bindings(rt, "test.object_binding", output, error)) << error;
    EXPECT_EQ(output[0].role, PreviewRecordRole::lights);
    const auto alternate = output;
    for (int mode = 0; mode < 5; ++mode) {
        auto invalid = rows;
        if (mode == 0) { invalid.replace(invalid.find("lights"), 6, "unknown"); }
        if (mode == 1) { invalid.replace(invalid.find("models"), 6, "lights"); }
        if (mode == 2) { invalid.replace(invalid.find("pieces"), 6, "lamps"); }
        if (mode == 3) { invalid.replace(invalid.find("\"d\""), 3, "\"a\""); }
        if (mode == 4) { invalid.erase(invalid.find("B {role = \"setup\"")); }
        const auto name = "test.object_binding_bad_" + std::to_string(mode);
        ASSERT_NE(rt.load_module_from_source(name, prefix + invalid + "};}"), nullptr);
        EXPECT_FALSE(load_object_preview_bindings(rt, name, output, error)) << mode;
        EXPECT_EQ(output, alternate);
    }
    ASSERT_NE(rt.load_module_from_source("test.object_binding_empty", prefix + "};}"), nullptr);
    ASSERT_TRUE(load_object_preview_bindings(rt, "test.object_binding_empty", output, error));
    EXPECT_TRUE(output.empty());
    // A role valid for three shapes must reject before indexing a two-shape table.
    std::vector<PreviewRecordBinding> item;
    ASSERT_TRUE(load_item_preview_bindings(rt, "toolset.ui", item, error));
    const auto prior = item;
    auto two = prefix + rows.substr(0, rows.find("B {role = \"setup\"")) + "};}";
    two.replace(two.find("object_preview"), 14, "item_preview");
    ASSERT_NE(rt.load_module_from_source("test.object_binding_two", two), nullptr);
    EXPECT_FALSE(load_item_preview_bindings(rt, "test.object_binding_two", item, error));
    EXPECT_EQ(item, prior);
}

class ObjectPreviewRecords : public ::testing::Test {
protected:
    ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    ObjectHandle scope{ObjectID{40000}, ObjectType::area, 7};
    std::vector<PreviewRecordBinding> bindings{
        {PreviewRecordRole::lights, "lamps", {"color", "x", "y", "z"}},
        {PreviewRecordRole::models, "pieces", {"mesh", "palette", "to", "from", "kind", "slot", "part", "source", "value", "flags", "mask", "tints"}},
        {PreviewRecordRole::setup, "form", {"enabled", "look", "variant", "hold", "mask", "tints", "rigs", "scale_a", "scale_b", "scale_c", "parts", "hands"}}};
    PropsetManifest manifest{7, 9, {}, {{"form", {}, 0, {3, "other.Form", {{"unused", "string[2]", "string", DataValueType::string, true, 2}, {"variant", "int", "int", DataValueType::integer}, {"rigs", "resref[3]", "resref", DataValueType::resref, true, 3}, {"look", "int", "int", DataValueType::integer}, {"mask", "int", "int", DataValueType::integer}, {"tints", "int[10]", "int", DataValueType::integer, true, 10}, {"scale_c", "float", "float", DataValueType::floating}, {"scale_a", "float", "float", DataValueType::floating}, {"scale_b", "float", "float", DataValueType::floating}, {"enabled", "bool", "bool", DataValueType::boolean}, {"hands", "bool", "bool", DataValueType::boolean}, {"parts", "bool", "bool", DataValueType::boolean}, {"hold", "resref", "resref", DataValueType::resref}}, {}}}, {"lamps", {}, 0, {3, "other.Lamp", {{"z", "float", "float", DataValueType::floating}, {"unused", "int", "int", DataValueType::integer}, {"color", "int", "int", DataValueType::integer}, {"x", "float", "float", DataValueType::floating}, {"y", "float", "float", DataValueType::floating}}, {}}}, {"pieces", {}, 0, {3, "other.Piece", {{"unused", "int[2]", "int", DataValueType::integer, true, 2}, {"from", "resref", "resref", DataValueType::resref}, {"note", "string", "string", DataValueType::string}, {"mesh", "resref", "resref", DataValueType::resref}, {"palette", "resref", "resref", DataValueType::resref}, {"to", "resref", "resref", DataValueType::resref}, {"slot", "int", "int", DataValueType::integer}, {"kind", "int", "int", DataValueType::integer}, {"part", "int", "int", DataValueType::integer}, {"source", "int", "int", DataValueType::integer}, {"value", "int", "int", DataValueType::integer}, {"flags", "int", "int", DataValueType::integer}, {"tints", "int[10]", "int", DataValueType::integer, true, 10}, {"mask", "int", "int", DataValueType::integer}}, {}}}}};
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1, scope};
    InformationRecordsView input;
    WorkbenchObjectPreviews output;
    std::string error;
    void rows(uint32_t total)
    {
        for (size_t role : {1u, 2u}) {
            auto& result = input.results[role];
            result.total = total;
            result.pages.clear();
            for (uint32_t first = 0; first < total || (first == 0 && total == 0); first += 128) {
                const auto count = std::min(128u, total - first);
                auto& page = result.pages.emplace_back();
                if (role == 1) {
                    page.integers.resize(count * 19);
                    page.strings.resize(count * 5);
                    for (uint32_t r = 0; r < count; ++r) {
                        page.integers[2 * count + r] = -1;
                        page.integers[3 * count + r] = 2;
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
                } else {
                    page.integers.resize(count * 2);
                    page.reals.resize(count * 3);
                    for (uint32_t r = 0; r < count; ++r) {
                        page.integers[count + r] = int32_t(first + r + 1000);
                        page.reals[r] = 3.0f;
                        page.reals[count + r] = 1.25f;
                        page.reals[2 * count + r] = -2.5f;
                    }
                }
            }
        }
    }
    void SetUp() override
    {
        request.source_sequence = 11;
        request.propset_generation = 9;
        request.catalogue_generation = 77;
        request.manifest_subscription = 5;
        ASSERT_TRUE(select_workbench_object_previews(bindings, manifest, {&owner, 1}, request.records, error)) << error;
        input = {{7, 6, 11}, scope, 9, 5, 77, {}};
        input.results.push_back({request.records[0], 1, {{{4, 100000, 771, 0, 255, 0, 0, 0, 0, 0, 0, 22, 23}, {3, 1, 2}, {1, 1, 1}, {"ignored", "ignored", "rig", "fallback", "", "hold"}}}});
        input.results.push_back({request.records[1], 0, {}});
        input.results.push_back({request.records[2], 0, {}});
        rows(129);
    }
    bool build() { return build_workbench_object_previews(bindings, manifest, request, input, output, error); }
};

TEST_F(ObjectPreviewRecords, RenamedReorderedMultiPageRowsBecomeOwnedNativeVisualInputs)
{
    const auto count = kernel::objects().object_count();
    ASSERT_FALSE(kernel::objects().valid(owner));
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(output.objects.size(), 1u);
    const auto saved = signature(output);
    input = {};
    manifest = {};
    bindings.clear();
    const auto& object = output.objects[0];
    const auto& v = object.visual;
    EXPECT_TRUE(object.available);
    EXPECT_EQ(v.owner, owner);
    EXPECT_EQ(v.appearance, 100000);
    EXPECT_EQ(v.body_variant, 4);
    EXPECT_EQ(v.hold_animation.view(), "hold");
    EXPECT_EQ(v.base_plt_color_mask, 771u);
    EXPECT_EQ(v.base_plt_colors.data[9], 23);
    EXPECT_EQ(object.display.models, (std::vector<std::string>{"rig", "fallback"}));
    EXPECT_EQ(object.display.wing_tail_scale, 1);
    EXPECT_EQ(object.display.helmet_scale, 2);
    EXPECT_EQ(object.display.hand_item_scale, 3);
    ASSERT_EQ(v.models.size(), 129u);
    EXPECT_EQ(v.models.back().model.view(), "piece_128");
    EXPECT_EQ(v.models.back().attach_to.view(), "socket_to");
    EXPECT_EQ(v.models.back().attach_from.view(), "socket_from");
    EXPECT_EQ(v.models.back().plt_colors.data[9], 137);
    EXPECT_EQ(v.models.back().plt_color_mask, 1023u);
    ASSERT_EQ(v.lights.size(), 129u);
    EXPECT_EQ(v.lights.back().light_color, 1128);
    EXPECT_EQ(v.lights.back().light_offset, (glm::vec3{1.25f, -2.5f, 3.0f}));
    EXPECT_EQ(signature(output), saved);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(ObjectPreviewRecords, AllStandaloneKindsAndExplicitAbsenceKeepTheirIdentityWithoutNativeObjects)
{
    for (const auto type : {ObjectType::creature, ObjectType::item, ObjectType::door, ObjectType::placeable, ObjectType::waypoint, ObjectType::sound, ObjectType::store, ObjectType::trigger, ObjectType::encounter}) {
        owner.type = type;
        request.area = ObjectHandle{};
        request.object = owner;
        input.scope = owner;
        for (size_t i = 0; i < 3; ++i) {
            input.results[i].selection.owner = request.records[i].owner = owner;
        }
        if (type != ObjectType::creature) {
            for (size_t i = 2; i < 5; ++i) {
                input.results[0].pages[0].strings[i].clear();
            }
        }
        ASSERT_TRUE(build()) << error;
        EXPECT_EQ(output.objects[0].visual.owner, owner);
        EXPECT_EQ(output.scope, owner);
    }
    auto& setup = input.results[0].pages[0];
    setup.integers.assign(13, 0);
    setup.integers[1] = -1;
    setup.booleans[0] = 0;
    setup.strings[5].clear();
    rows(0);
    ASSERT_TRUE(build()) << error;
    EXPECT_FALSE(output.objects[0].available);
    EXPECT_TRUE(output.objects[0].visual.models.empty());
    EXPECT_TRUE(output.objects[0].visual.lights.empty());
}

TEST_F(ObjectPreviewRecords, FiveOwnersShareFifteenSelectionsAndInvalidRequestsPreserveOutput)
{
    std::vector<ObjectHandle> owners;
    for (uint32_t i = 0; i < 5; ++i) {
        owners.push_back(ObjectHandle{ObjectID{40001 + i}, ObjectType::creature, 7});
    }
    ASSERT_TRUE(select_workbench_object_previews(bindings, manifest, owners, request.records, error)) << error;
    const auto prototype = input.results;
    input.results.clear();
    for (size_t i = 0; i < owners.size(); ++i) {
        for (size_t j = 0; j < 3; ++j) {
            auto row = prototype[j];
            row.selection = request.records[i * 3 + j];
            input.results.push_back(std::move(row));
        }
    }
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(output.objects.size(), 5u);
    for (size_t i = 0; i < 5; ++i) {
        EXPECT_EQ(output.objects[i].visual.owner, owners[i]);
    }
    const auto prior = request.records;
    for (int mode = 0; mode < 5; ++mode) {
        auto invalid = owners;
        if (mode == 0) { invalid.push_back(ObjectHandle{ObjectID{40006}, ObjectType::creature, 7}); }
        if (mode == 1) { invalid[4] = invalid[0]; }
        if (mode == 2) { invalid[0].type = ObjectType::area; }
        if (mode == 3) { invalid[0].version = ObjectHandle::max_version; }
        if (mode == 4) { invalid.clear(); }
        EXPECT_FALSE(select_workbench_object_previews(bindings, manifest, invalid, request.records, error)) << mode;
        EXPECT_EQ(request.records, prior);
    }
}

TEST_F(ObjectPreviewRecords, MalformedValuesAndReplyContextsPreserveThePreviouslyAcceptedBatch)
{
    ASSERT_TRUE(build()) << error;
    const auto prior = signature(output);
    const auto good = input;
    for (int mode = 0; mode < 19; ++mode) {
        input = good;
        auto& setup = input.results[0].pages[0];
        auto& model = input.results[1].pages[0];
        auto& light = input.results[2].pages[0];
        if (mode == 0) { ++input.context.sequence; }
        if (mode == 1) { ++input.generation; }
        if (mode == 2) { ++input.scope.version; }
        if (mode == 3) { input.results.pop_back(); }
        if (mode == 4) { std::swap(input.results[1], input.results[2]); }
        if (mode == 5) { setup.integers[12] = 256; }
        if (mode == 6) { setup.integers[2] = -1; }
        if (mode == 7) { setup.strings[2].clear(); }
        if (mode == 8) { setup.reals[0] = -1; }
        if (mode == 9) { setup.booleans[0] = 0; }
        if (mode == 10) { model.integers[3 * 128] = 99; }
        if (mode == 11) { model.integers[7 * 128] = -1; }
        if (mode == 12) { model.integers[18 * 128] = -1; }
        if (mode == 13) { model.integers[8 * 128] = -1; }
        if (mode == 14) { model.strings[2 * 128].clear(); }
        if (mode == 15) { light.reals[0] = std::numeric_limits<float>::infinity(); }
        if (mode == 16) { light.integers[128] = -1; }
        if (mode == 17) { input.results[1].pages.pop_back(); }
        if (mode == 18) { input.results[0].selection.arguments.push_back(1); }
        EXPECT_FALSE(build()) << mode;
        EXPECT_EQ(signature(output), prior) << mode;
        EXPECT_NE(error.find("[ec]"), error.npos) << error;
    }
}

TEST_F(ObjectPreviewRecords, OwnedValidationBoundsAggregateRowsAndRetainsScopeGenerations)
{
    ASSERT_TRUE(build()) << error;
    const auto good = output;
    auto& object = output.objects[0];
    object.visual.models.resize(16384, object.visual.models[0]);
    object.visual.lights.resize(16384, object.visual.lights[0]);
    ASSERT_TRUE(validate_workbench_object_previews(output, error)) << error;
    output.objects.push_back(good.objects[0]);
    output.objects.back().visual.owner.id = ObjectID{40002};
    EXPECT_FALSE(validate_workbench_object_previews(output, error));
    for (int mode = 0; mode < 8; ++mode) {
        output = good;
        if (mode == 0) { output.context.world = 0; }
        if (mode == 1) { output.context.subscription = output.manifest_subscription; }
        if (mode == 2) { output.generation = 0; }
        if (mode == 3) { output.catalogue_generation = 0; }
        if (mode == 4) { output.scope.type = ObjectType::module; }
        if (mode == 5) { output.objects[0].visual.owner.version = ObjectHandle::max_version; }
        if (mode == 6) { output.objects[0].visual.lights[0].light_offset.x = NAN; }
        if (mode == 7) { output.objects.push_back(output.objects[0]); }
        EXPECT_FALSE(validate_workbench_object_previews(output, error)) << mode;
    }
}
} // namespace
