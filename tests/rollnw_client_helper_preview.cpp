#include "workbench_helper_preview.hpp"
#include "workbench_item_preview.hpp"
#include "workbench_object_preview.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/profiles/nwn1/toolset_visual.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <limits>

namespace {
using namespace nw;
using namespace nw::smalls;
using namespace nw::server;
using namespace nw::toolset;

nlohmann::json signature(const WorkbenchHelperPreviews& values)
{
    nlohmann::json result = {values.context.world, values.context.subscription, values.context.sequence,
        values.scope.to_ull(), values.generation, values.manifest_subscription, values.catalogue_generation};
    for (const auto& row : values.objects) {
        result.push_back({row.owner.to_ull(), row.available, row.appearance, row.model.view(), row.diagnostic,
            {row.position.x, row.position.y, row.position.z}, {row.orientation.x, row.orientation.y, row.orientation.z},
            {row.scale.x, row.scale.y, row.scale.z}, row.sound.distance_min, row.sound.distance_max, row.sound.elevation,
            row.sound.positional, row.sound.random_position});
    }
    return result;
}

TEST(HelperPreviewDeclarations, InstalledAndAlternateBindingsRetainExistingVisualConsumers)
{
    auto& rt = kernel::runtime();
    rt.add_module_path("stdlib/toolset");
    std::vector<PreviewRecordBinding> helper, item, object;
    std::string error;
    ASSERT_TRUE(load_helper_preview_bindings(rt, "toolset.ui", helper, error)) << error;
    ASSERT_EQ(helper.size(), 1u);
    EXPECT_EQ(helper[0].source, "object_toolset_preview");
    ASSERT_TRUE(load_item_preview_bindings(rt, "toolset.ui", item, error)) << error;
    ASSERT_TRUE(load_object_preview_bindings(rt, "toolset.ui", object, error)) << error;
    EXPECT_EQ(item.size(), 2u);
    EXPECT_EQ(object.size(), 3u);
    const std::string prefix = R"(type B {role: string; source: string; columns: array!(string);};
fn __toolset_helper_preview_bindings_v1(): array!(B) {return {)";
    const std::string row = R"(B {role = "setup", source = "markers", columns = {"a","b","c","d","e","f","g","h","i","j"}})";
    ASSERT_NE(rt.load_module_from_source("test.helper_binding", prefix + row + "};}"), nullptr);
    ASSERT_TRUE(load_helper_preview_bindings(rt, "test.helper_binding", helper, error)) << error;
    const auto previous = helper;
    for (int mode = 0; mode < 5; ++mode) {
        auto invalid = row;
        if (mode == 0) { invalid.replace(invalid.find("setup"), 5, "models"); }
        if (mode == 1) { invalid.replace(invalid.find("setup"), 5, "lights"); }
        if (mode == 2) { invalid.replace(invalid.find("\"j\""), 3, "\"a\""); }
        if (mode == 3) { invalid += "," + row; }
        if (mode == 4) { invalid.replace(invalid.find("markers"), 7, ""); }
        const auto name = "test.helper_binding_bad_" + std::to_string(mode);
        ASSERT_NE(rt.load_module_from_source(name, prefix + invalid + "};}"), nullptr);
        EXPECT_FALSE(load_helper_preview_bindings(rt, name, helper, error)) << mode;
        EXPECT_EQ(helper, previous);
    }
    ASSERT_NE(rt.load_module_from_source("test.helper_binding_empty", prefix + "};}"), nullptr);
    ASSERT_TRUE(load_helper_preview_bindings(rt, "test.helper_binding_empty", helper, error)) << error;
    EXPECT_TRUE(helper.empty());
}

TEST(HelperPreviewDeclarations, ObjectReferenceBindingsResolveIndependentContiguousOffsets)
{
    const std::array<PreviewRecordColumn, 2> columns{{{DataValueType::object, 2}, {DataValueType::object, 1}}};
    const PreviewRecordShape shape{columns, 0};
    const PreviewRecordBinding binding{PreviewRecordRole::setup, "relations", {"pair", "target"}};
    PropsetManifest manifest{7, 9, {}, {{"relations", {}, 0, {3, "other.Relations", {{"unused", "object[3]", "object", DataValueType::object, true, 3}, {"target", "object", "object", DataValueType::object}, {"label", "string", "string", DataValueType::string}, {"pair", "object[2]", "object", DataValueType::object, true, 2}}, {}}}}};
    PreviewRecordSource output;
    std::string error;
    ASSERT_TRUE(resolve_preview_record_sources({&binding, 1}, manifest, {&shape, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.columns[0], 4u);
    EXPECT_EQ(output.columns[1], 3u);
    const auto saved = output;
    manifest.views[0].records.columns[3].type = DataValueType::integer;
    EXPECT_FALSE(resolve_preview_record_sources({&binding, 1}, manifest, {&shape, 1}, {&output, 1}, error));
    EXPECT_EQ(output.columns, saved.columns);
    EXPECT_EQ(output.view, saved.view);
}

class HelperPreviewRecords : public ::testing::Test {
protected:
    ObjectHandle owner{ObjectID{40001}, ObjectType::sound, 7};
    std::vector<PreviewRecordBinding> bindings{{PreviewRecordRole::setup, "markers",
        {"enabled", "look", "mesh", "note", "pos", "rot", "stretch", "range", "spatial", "random"}}};
    PropsetManifest manifest{7, 9, {}, {{"markers", {}, 0, {2, "other.Helper", {{"ignored", "resref[2]", "resref", DataValueType::resref, true, 2}, {"note", "string", "string", DataValueType::string}, {"mesh", "resref", "resref", DataValueType::resref}, {"extra", "string", "string", DataValueType::string}, {"rot", "float[3]", "float", DataValueType::floating, true, 3}, {"range", "float[3]", "float", DataValueType::floating, true, 3}, {"stretch", "float[3]", "float", DataValueType::floating, true, 3}, {"pos", "float[3]", "float", DataValueType::floating, true, 3}, {"unused", "int[2]", "int", DataValueType::integer, true, 2}, {"look", "int", "int", DataValueType::integer}, {"random", "bool", "bool", DataValueType::boolean}, {"enabled", "bool", "bool", DataValueType::boolean}, {"spatial", "bool", "bool", DataValueType::boolean}}, {}}}}};
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1};
    InformationRecordsView input;
    WorkbenchHelperPreviews output;
    std::string error;
    void SetUp() override
    {
        request.object = owner;
        request.source_sequence = 11;
        request.propset_generation = 9;
        request.catalogue_generation = 77;
        request.manifest_subscription = 5;
        ASSERT_TRUE(select_workbench_helper_previews(bindings, manifest, {&owner, 1}, request.records, error)) << error;
        input = {{7, 6, 11}, owner, 9, 5, 77, {}};
        input.results.push_back({request.records[0], 1, {{{21, 22, 100000}, {0, 0, 1.5f, 1, 6, -2, 1, 2, 3, 2, 3, 4}, {1, 1, 0}, {"ignore_a", "ignore_b", "received diagnostic", "zz_marker", "ignored text"}}}});
    }
    bool build() { return build_workbench_helper_previews(bindings, manifest, request, input, output, error); }
};

TEST_F(HelperPreviewRecords, RenamedReorderedColumnsAndInterleavedTextPoolsProduceOwnedValues)
{
    const auto count = kernel::objects().object_count();
    ASSERT_FALSE(kernel::objects().valid(owner));
    ASSERT_TRUE(build()) << error;
    const auto& row = output.objects.front();
    EXPECT_EQ(row.owner, owner);
    EXPECT_TRUE(row.available);
    EXPECT_EQ(row.appearance, 100000);
    EXPECT_EQ(row.model.view(), "zz_marker");
    EXPECT_EQ(row.diagnostic, "received diagnostic");
    EXPECT_EQ(row.position, (glm::vec3{2, 3, 4}));
    EXPECT_EQ(row.orientation, (glm::vec3{0, 0, 1.5f}));
    EXPECT_EQ(row.scale, (glm::vec3{1, 2, 3}));
    EXPECT_EQ(row.sound.distance_min, 1);
    EXPECT_EQ(row.sound.distance_max, 6);
    EXPECT_EQ(row.sound.elevation, -2);
    EXPECT_FALSE(row.sound.positional);
    EXPECT_TRUE(row.sound.random_position);
    const auto saved = signature(output);
    input = {};
    request = {};
    manifest = {};
    bindings.clear();
    EXPECT_EQ(signature(output), saved);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(HelperPreviewRecords, MaximumMixedBatchAndAbsencePreserveOrderedIdentities)
{
    std::vector<ObjectHandle> owners;
    const auto row = input.results.front();
    input.results.clear();
    for (uint32_t i = 0; i < 16; ++i) {
        const auto type = i % 3 == 0 ? ObjectType::sound : i % 3 == 1 ? ObjectType::store
                                                                      : ObjectType::waypoint;
        owners.push_back(ObjectHandle{ObjectID{40001 + i}, type, 7});
    }
    ASSERT_TRUE(select_workbench_helper_previews(bindings, manifest, owners, request.records, error)) << error;
    for (size_t i = 0; i < owners.size(); ++i) {
        auto& result = input.results.emplace_back(row);
        result.selection = request.records[i];
        auto& page = result.pages.front();
        page.reals[3] = page.reals[4] = page.reals[5] = 0;
        page.booleans[0] = 0;
        if (i % 2) {
            page.booleans[1] = 0;
            page.strings[3].clear();
            page.strings[2] = "Explicitly unavailable";
        }
    }
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(output.objects.size(), 16u);
    for (size_t i = 0; i < owners.size(); ++i) {
        EXPECT_EQ(output.objects[i].owner, owners[i]);
        EXPECT_EQ(output.objects[i].available, i % 2 == 0);
    }
    request.object = ObjectHandle{};
    request.area = ObjectHandle{ObjectID{40000}, ObjectType::area, 7};
    input.scope = request.area;
    ASSERT_TRUE(build()) << error;
    const auto previous = signature(output);
    input.results.back().pages[0].reals[6] = 0;
    EXPECT_FALSE(build());
    EXPECT_EQ(signature(output), previous); // Failure in the final row preserves all sixteen.
    const auto saved = request.records;
    owners.push_back(ObjectHandle{ObjectID{40017}, ObjectType::store, 7});
    EXPECT_FALSE(select_workbench_helper_previews(bindings, manifest, owners, request.records, error));
    EXPECT_EQ(request.records, saved);
    owners.resize(2);
    owners[1] = owners[0];
    EXPECT_FALSE(select_workbench_helper_previews(bindings, manifest, owners, request.records, error));
    EXPECT_EQ(request.records, saved);
    for (const auto invalid : {ObjectHandle{}, ObjectHandle{ObjectID{40001}, ObjectType::creature, 7}, ObjectHandle{ObjectID{40001}, ObjectType::sound, ObjectHandle::max_version}}) {
        EXPECT_FALSE(select_workbench_helper_previews(bindings, manifest, {&invalid, 1}, request.records, error));
        EXPECT_EQ(request.records, saved);
    }
    EXPECT_FALSE(select_workbench_helper_previews(bindings, manifest, {}, request.records, error));
    EXPECT_EQ(request.records, saved);
}

TEST_F(HelperPreviewRecords, StaleIncompleteOrInvalidMetadataPreservesPreviousBatch)
{
    ASSERT_TRUE(build()) << error;
    const auto saved = signature(output);
    const auto good_input = input;
    const auto good_request = request;
    const auto good_manifest = manifest;
    for (int mode = 0; mode < 17; ++mode) {
        input = good_input;
        request = good_request;
        manifest = good_manifest;
        if (mode == 0) { ++input.context.world; }
        if (mode == 1) { ++input.context.sequence; }
        if (mode == 2) { ++input.generation; }
        if (mode == 3) { ++input.manifest_subscription; }
        if (mode == 4) { ++input.catalogue_generation; }
        if (mode == 5) { input.scope.version++; }
        if (mode == 6) { input.results.clear(); }
        if (mode == 7) { input.results[0].pages.clear(); }
        if (mode == 8) { input.results[0].pages[0].reals.pop_back(); }
        if (mode == 9) {
            input.results[0].total = 0;
            input.results[0].pages = {{}};
        }
        if (mode == 10) { input.results.push_back(input.results[0]); }
        if (mode == 11) { input.results[0].selection.client = request.records[0].client = 1; }
        if (mode == 12) { input.results[0].selection.arguments = request.records[0].arguments = {1}; }
        if (mode == 13) { manifest.views[0].records.columns[2].type = DataValueType::string; }
        if (mode == 14) { manifest.views[0].records.columns[4].extent = 2; }
        if (mode == 15) { manifest.views[0].records.columns[2].name = "missing"; }
        if (mode == 16) { input.context.subscription = input.manifest_subscription; }
        EXPECT_FALSE(build()) << mode;
        EXPECT_EQ(signature(output), saved) << mode;
        EXPECT_FALSE(error.empty());
    }
}

TEST_F(HelperPreviewRecords, InvalidValuesRejectBeforePublishingOrTruncatingResourceNames)
{
    ASSERT_TRUE(build()) << error;
    const auto saved = signature(output);
    const auto good = input;
    for (int mode = 0; mode < 17; ++mode) {
        input = good;
        auto& page = input.results[0].pages[0];
        if (mode == 0) { page.strings[3] = std::string(Resref::maximum_size + 1, 'a'); }
        if (mode == 1) { page.strings[3] = std::string{"a\0b", 3}; }
        if (mode == 2) { page.strings[3] = std::string(1, char(0xff)); }
        if (mode == 3) { page.strings[2] = std::string(record_snapshot_text_limit + 1, 'a'); }
        if (mode == 4) { page.strings[2] = std::string{"a\0b", 3}; }
        if (mode == 5) { page.strings[2] = std::string(1, char(0xff)); }
        if (mode == 6) { page.reals[9] = std::numeric_limits<float>::infinity(); }
        if (mode == 7) { page.reals[0] = std::numeric_limits<float>::quiet_NaN(); }
        if (mode == 8) { page.reals[6] = 0; }
        if (mode == 9) { page.reals[7] = -1; }
        if (mode == 10) { page.reals[3] = -1; }
        if (mode == 11) { page.reals[4] = 0; }
        if (mode == 12) { page.reals[5] = std::numeric_limits<float>::infinity(); }
        if (mode == 13) { page.booleans[1] = 0; }
        if (mode == 14) {
            page.booleans[1] = 0;
            page.strings[3].clear();
        }
        if (mode == 15) { page.integers[2] = -2; }
        if (mode == 16) { page.booleans[0] = 2; }
        EXPECT_FALSE(build()) << mode;
        EXPECT_EQ(signature(output), saved) << mode;
        EXPECT_NE(error.find("[client/helper-preview]"), std::string::npos) << error;
        if (mode == 8) { EXPECT_NE(error.find("scale (0, 2, 3)"), std::string::npos) << error; }
        if (mode == 10) { EXPECT_NE(error.find("Sound range [-1, 6]"), std::string::npos) << error; }
    }
    input = good;
    input.results[0].pages[0].strings[2] = std::string(record_snapshot_text_limit, 'a');
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(output.objects[0].diagnostic.size(), record_snapshot_text_limit);
    // Valid vector values with Sound data cannot be passed to a non-Sound helper.
    output.objects[0].owner.type = ObjectType::store;
    EXPECT_FALSE(validate_workbench_helper_previews(output, error));
}

TEST(HelperPreviewNative, ProfileProducerRoundTripsToInstalledClientBindingsWithoutMutation)
{
    ASSERT_NE(kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto& rt = kernel::runtime();
    rt.add_module_path("stdlib/toolset");
    std::vector<ProfileRecordView> declarations;
    std::string error;
    ASSERT_TRUE(rt.profile_record_views(declarations, error)) << error;
    PropsetViewBindings exports;
    ASSERT_TRUE(declare_propset_views(rt, 7, 9, {}, exports, error, declarations)) << error;
    const auto manifest = exports.fields().manifest();
    std::vector<PreviewRecordBinding> bindings;
    ASSERT_TRUE(load_helper_preview_bindings(rt, "toolset.ui", bindings, error)) << error;
    auto* sound = kernel::objects().load_file<Sound>("test_data/user/development/blue_bell.uts");
    auto* store = kernel::objects().load_file<Store>("test_data/user/development/storethief002.utm");
    auto* waypoint = kernel::objects().load_file<Waypoint>("test_data/user/development/wp_behexit001.utw");
    auto release = scope_exit([&] { if (sound) { kernel::objects().destroy(sound->handle()); } if (store) { kernel::objects().destroy(store->handle()); } if (waypoint) { kernel::objects().destroy(waypoint->handle()); } });
    ASSERT_NE(sound, nullptr);
    ASSERT_NE(store, nullptr);
    ASSERT_NE(waypoint, nullptr);
    const std::array owners{sound->handle(), store->handle(), waypoint->handle()};
    for (size_t i = 0; i < owners.size(); ++i) {
        ASSERT_TRUE(kernel::objects().components().set_position(owners[i], {float(i + 1), -2, 3}));
        ASSERT_TRUE(kernel::objects().components().set_orientation(owners[i], {0, 1, 0}));
        ASSERT_TRUE(kernel::objects().components().set_scale(owners[i], {2, 3, 4}));
    }
    const auto objects = kernel::objects().object_count();
    const auto spatials = kernel::objects().components().spatial_count();
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1};
    request.object = owners[0];
    request.source_sequence = 11;
    request.propset_generation = 9;
    request.catalogue_generation = 77;
    request.manifest_subscription = 5;
    ASSERT_TRUE(select_workbench_helper_previews(bindings, manifest, owners, request.records, error)) << error;
    InformationRecordsView captured;
    ASSERT_TRUE(capture_workspace_information_records(manifest, request, {7, 6, 11}, captured, error)) << error;
    std::array<std::string, 1> encoded;
    ASSERT_TRUE(encode_information_records({&captured, 1}, encoded, error)) << error;
    std::array<InformationRecordsView, 1> decoded;
    const std::array<std::string_view, 1> bytes{encoded[0]};
    ASSERT_TRUE(decode_information_records(bytes, decoded, error)) << error;
    WorkbenchHelperPreviews output;
    ASSERT_TRUE(build_workbench_helper_previews(bindings, manifest, request, decoded[0], output, error)) << error;
    ASSERT_EQ(output.objects.size(), 3u);
    for (size_t i = 0; i < owners.size(); ++i) {
        EXPECT_EQ(output.objects[i].owner, owners[i]);
        EXPECT_EQ(output.objects[i].position, (glm::vec3{float(i + 1), -2, 3}));
        EXPECT_EQ(output.objects[i].orientation, (glm::vec3{0, 1, 0}));
        EXPECT_EQ(output.objects[i].scale, (glm::vec3{2, 3, 4}));
    }
    const auto native_sound = nwn1::sound_toolset_visual_state(sound->handle());
    ASSERT_TRUE(native_sound);
    EXPECT_EQ(output.objects[0].sound.distance_min, native_sound->distance_min);
    EXPECT_EQ(output.objects[0].sound.distance_max, native_sound->distance_max);
    EXPECT_EQ(output.objects[0].sound.elevation, native_sound->elevation);
    EXPECT_EQ(output.objects[0].sound.positional, native_sound->positional);
    EXPECT_EQ(output.objects[0].sound.random_position, native_sound->random_position);
    std::array<nwn1::WaypointToolsetVisualState, 1> native_waypoint;
    ASSERT_TRUE(nwn1::waypoint_toolset_visual_states({&owners[2], 1}, native_waypoint));
    EXPECT_EQ(output.objects[2].model, native_waypoint[0].model);
    EXPECT_EQ(output.objects[2].appearance, native_waypoint[0].appearance);
    EXPECT_EQ(output.objects[2].diagnostic, native_waypoint[0].error);
    EXPECT_EQ(kernel::objects().object_count(), objects);
    EXPECT_EQ(kernel::objects().components().spatial_count(), spatials);
    RecordProperty("encoded_bytes", int(encoded[0].size()));
}

} // namespace
