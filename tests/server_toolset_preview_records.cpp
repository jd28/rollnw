#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/profiles/nwn1/toolset_visual.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/catalog_blueprints.hpp>
#include <nw/server/view_interest.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <limits>

namespace {
using namespace nw;
using namespace nw::server;

class StandaloneHelperRecords : public ::testing::Test {
protected:
    PropsetManifest manifest;
    ObjectHandle module;
    std::vector<ObjectHandle> owners;
    std::filesystem::path blueprint_directory;
    uint32_t view = 0;
    std::string error;

    void SetUp() override
    {
        auto* loaded = kernel::load_module("test_data/user/modules/DockerDemo.mod");
        ASSERT_NE(loaded, nullptr);
        module = loaded->handle();
        std::vector<smalls::ProfileRecordView> declarations;
        ASSERT_TRUE(kernel::runtime().profile_record_views(declarations, error)) << error;
        PropsetViewBindings bindings;
        ASSERT_TRUE(declare_propset_views(kernel::runtime(), 7, 9, {}, bindings, error, declarations)) << error;
        manifest = bindings.fields().manifest();
        const auto row = std::ranges::find(manifest.views, "object_toolset_preview", &PropsetInformationView::name);
        ASSERT_NE(row, manifest.views.end());
        view = uint32_t(row - manifest.views.begin() + 1);
    }
    void TearDown() override
    {
        for (auto owner : owners) {
            kernel::objects().destroy(owner);
        }
        if (!blueprint_directory.empty()) {
            kernel::services().shutdown();
            std::filesystem::remove_all(blueprint_directory);
        }
    }
    template <typename T>
    T* load(const char* name)
    {
        auto* value = kernel::objects().load_file<T>(std::filesystem::path{"test_data/user/development"} / name);
        if (value) { owners.push_back(value->handle()); }
        return value;
    }
    template <typename T>
    T* make()
    {
        auto* value = kernel::objects().make<T>();
        if (value) { owners.push_back(value->handle()); }
        return value;
    }
    ViewInterestMessage request()
    {
        ViewInterestMessage result{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1};
        result.object = owners.front();
        result.source_sequence = 11;
        result.propset_generation = 9;
        result.catalogue_generation = 77;
        result.manifest_subscription = 5;
        for (auto owner : owners) {
            result.records.push_back({owner, view, 2, {}});
        }
        return result;
    }
    bool capture(const ViewInterestMessage& selected, InformationRecordsView& result)
    {
        return capture_workspace_information_records(manifest, selected, {7, 6, 11}, result, error);
    }
    void roundtrip(const ViewInterestMessage& selected, InformationRecordsView& result)
    {
        ASSERT_TRUE(capture(selected, result)) << error;
        ASSERT_TRUE(validate_information_records(manifest, selected, result, error)) << error;
        std::string wire;
        ASSERT_TRUE(encode_information_records({&result, 1}, {&wire, 1}, error)) << error;
        RecordProperty("record_bytes", int(wire.size()));
        const std::string_view bytes = wire;
        InformationRecordsView received;
        ASSERT_TRUE(decode_information_records({&bytes, 1}, {&received, 1}, error)) << error;
        EXPECT_EQ(received, result);
        result = std::move(received);
    }
};

TEST_F(StandaloneHelperRecords, MixedNativeMarkersSoundAndPlacementAreOwnedReadOnlyRows)
{
    auto* sound = load<Sound>("blue_bell.uts");
    auto* waypoint = load<Waypoint>("wp_behexit001.utw");
    auto* store = load<Store>("storethief002.utm");
    ASSERT_TRUE(sound && waypoint && store);
    auto& components = kernel::objects().components();
    for (size_t i = 0; i < owners.size(); ++i) {
        ASSERT_TRUE(components.set_position(owners[i], {float(i + 1), -2, 3}));
        ASSERT_TRUE(components.set_orientation(owners[i], {0, 1, 0}));
        ASSERT_TRUE(components.set_scale(owners[i], {2, 3, 4}));
    }
    std::array<nwn1::WaypointToolsetVisualState, 1> markers;
    const auto waypoint_handle = waypoint->handle();
    ASSERT_TRUE(nwn1::waypoint_toolset_visual_states({&waypoint_handle, 1}, markers));
    const auto native_sound = nwn1::sound_toolset_visual_state(sound->handle());
    ASSERT_TRUE(native_sound);
    const std::array selections{ToolsetModelSelection{int32_t(ObjectType::sound), native_sound->positional, native_sound->random_position},
        ToolsetModelSelection{int32_t(ObjectType::store)}};
    std::array<ToolsetModelDisplay, 2> models;
    ASSERT_TRUE(kernel::runtime().profile_toolset_models(selections, models, error)) << error;
    nlohmann::json before, after;
    ASSERT_TRUE(serialize(sound, before, SerializationProfile::instance));
    const auto count = kernel::objects().object_count();
    const auto spatial_count = components.spatial_count();
    InformationRecordsView result;
    auto selected = request();
    ASSERT_NO_FATAL_FAILURE(roundtrip(selected, result));
    ASSERT_EQ(result.results.size(), 3u);
    for (size_t i = 0; i < owners.size(); ++i) {
        const auto& rows = result.results[i];
        EXPECT_EQ(rows.total, 1u);
        ASSERT_EQ(rows.pages.size(), 1u);
        const auto& row = rows.pages[0];
        EXPECT_EQ(row.strings, (std::vector<std::string>{i == 0 ? models[0].model : i == 1 ? markers[0].model.string()
                                                                                           : models[1].model,
                                   ""}));
        EXPECT_EQ(row.integers, (std::vector<int32_t>{i == 1 ? markers[0].appearance : -1}));
        ASSERT_EQ(row.booleans.size(), 3u);
        EXPECT_EQ(row.booleans[0], 1);
        EXPECT_EQ(row.booleans[1], i == 0 && native_sound->positional);
        EXPECT_EQ(row.booleans[2], i == 0 && native_sound->random_position);
        ASSERT_EQ(row.reals.size(), 12u);
        EXPECT_EQ((std::vector<float>{row.reals.begin(), row.reals.begin() + 9}),
            (std::vector<float>{float(i + 1), -2, 3, 0, 1, 0, 2, 3, 4}));
        EXPECT_EQ(row.reals[9], i == 0 ? native_sound->distance_min : 0);
        EXPECT_EQ(row.reals[10], i == 0 ? native_sound->distance_max : 0);
        EXPECT_EQ(row.reals[11], i == 0 ? native_sound->elevation : 0);
    }
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(components.spatial_count(), spatial_count);
    ASSERT_TRUE(serialize(sound, after, SerializationProfile::instance));
    EXPECT_EQ(before, after);
    const auto retained = result;
    for (auto owner : owners) {
        kernel::objects().destroy(owner);
    }
    owners.clear();
    EXPECT_EQ(result, retained);
}

TEST_F(StandaloneHelperRecords, MissingComponentsRemainAbsentWithDefaultsAndDiagnostics)
{
    ASSERT_NE(make<Sound>(), nullptr);
    ASSERT_NE(make<Waypoint>(), nullptr);
    ASSERT_NE(make<Store>(), nullptr);
    auto& components = kernel::objects().components();
    auto& rt = kernel::runtime();
    rt.free_object_propsets(owners[0]);
    rt.free_object_propsets(owners[1]);
    const auto sound_type = rt.type_id("nwn1.propsets.SoundState", false);
    const auto waypoint_type = rt.type_id("nwn1.propsets.WaypointState", false);
    ASSERT_EQ(rt.find_propset_ref(sound_type, owners[0]).type_id, smalls::invalid_type_id);
    ASSERT_EQ(rt.find_propset_ref(waypoint_type, owners[1]).type_id, smalls::invalid_type_id);
    const auto count = components.spatial_count();
    InformationRecordsView result;
    ASSERT_NO_FATAL_FAILURE(roundtrip(request(), result));
    ASSERT_EQ(result.results.size(), 3u);
    for (size_t i = 0; i < 3; ++i) {
        const auto& row = result.results[i].pages[0];
        EXPECT_EQ(row.reals, (std::vector<float>{0, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0}));
        EXPECT_EQ(row.booleans, (std::vector<uint8_t>{uint8_t(i == 2), 0, 0}));
        if (i < 2) {
            EXPECT_TRUE(row.strings[0].empty());
            EXPECT_FALSE(row.strings[1].empty());
        }
        EXPECT_EQ(components.find_spatial(owners[i]), nullptr);
    }
    EXPECT_EQ(components.spatial_count(), count);
    EXPECT_EQ(rt.find_propset_ref(sound_type, owners[0]).type_id, smalls::invalid_type_id);
    EXPECT_EQ(rt.find_propset_ref(waypoint_type, owners[1]).type_id, smalls::invalid_type_id);
}

TEST_F(StandaloneHelperRecords, InvalidArgumentsAudienceAndOwnersPreserveThePreviousBatch)
{
    ASSERT_NE(make<Store>(), nullptr);
    ASSERT_NE(make<Store>(), nullptr);
    const auto good = request();
    InformationRecordsView output;
    ASSERT_TRUE(capture(good, output)) << error;
    const auto retained = output;
    for (int mode = 0; mode < 4; ++mode) {
        auto bad = good;
        if (mode == 0) { bad.records.back().arguments.push_back(0); }
        if (mode == 1) { bad.records.back().client = 1; }
        if (mode == 2) { ++bad.records.back().owner.version; }
        if (mode == 3) { bad.records.back().owner = module; }
        EXPECT_FALSE(capture(bad, output)) << mode;
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output, retained);
    }
}

TEST_F(StandaloneHelperRecords, MalformedSoundAndPlacementFailWithoutPartialOutput)
{
    auto* sound = load<Sound>("blue_bell.uts");
    ASSERT_NE(sound, nullptr);
    auto good = request();
    InformationRecordsView output;
    ASSERT_TRUE(capture(good, output)) << error;
    const auto retained = output;
    nlohmann::json data;
    ASSERT_TRUE(serialize(sound, data, SerializationProfile::blueprint));
    const auto original = data;
    data["nwn1.propsets.SoundState"]["distance_min"] = -1.0;
    ASSERT_TRUE(deserialize(sound, data, SerializationProfile::blueprint));
    EXPECT_FALSE(capture(good, output));
    EXPECT_EQ(output, retained);
    ASSERT_TRUE(deserialize(sound, original, SerializationProfile::blueprint));
    auto* spatial = kernel::objects().components().get_or_create_spatial(sound->handle());
    ASSERT_NE(spatial, nullptr);
    spatial->position.x = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(capture(good, output));
    EXPECT_EQ(output, retained);
    spatial->position.x = 0;
    spatial->scale.z = 0;
    EXPECT_FALSE(capture(good, output));
    EXPECT_EQ(output, retained);
}

TEST_F(StandaloneHelperRecords, MaximumSelectedBatchRoundTripsAndExcessRejects)
{
    for (size_t i = 0; i < smalls::record_snapshot_batch_limit; ++i) {
        ASSERT_NE(make<Store>(), nullptr);
    }
    InformationRecordsView output;
    ASSERT_NO_FATAL_FAILURE(roundtrip(request(), output));
    EXPECT_EQ(output.results.size(), smalls::record_snapshot_batch_limit);
    const auto retained = output;
    ASSERT_NE(make<Store>(), nullptr);
    EXPECT_FALSE(capture(request(), output));
    EXPECT_EQ(output, retained);
}

TEST_F(StandaloneHelperRecords, SoundVariantsKeepTheirValuesAcrossInterleavedWaypointPartitions)
{
    std::vector<std::string> expected_models;
    for (int i = 0; i < 3; ++i) {
        auto* sound = load<Sound>("blue_bell.uts");
        ASSERT_NE(sound, nullptr);
        nlohmann::json data;
        ASSERT_TRUE(serialize(sound, data, SerializationProfile::blueprint));
        auto& state = data["nwn1.propsets.SoundState"];
        state["distance_min"] = float(i + 1);
        state["distance_max"] = float(i + 11);
        state["elevation"] = float(i - 1);
        state["positional"] = i > 0 ? 1 : 0;
        state["random_position"] = i == 2 ? 1 : 0;
        ASSERT_TRUE(deserialize(sound, data, SerializationProfile::blueprint));
        const ToolsetModelSelection selection{int32_t(ObjectType::sound), i > 0, i == 2};
        ToolsetModelDisplay display;
        ASSERT_TRUE(kernel::runtime().profile_toolset_models({&selection, 1}, {&display, 1}, error)) << error;
        expected_models.push_back(display.model);
        if (i < 2) { ASSERT_NE(load<Waypoint>("wp_behexit001.utw"), nullptr); }
    }
    InformationRecordsView output;
    ASSERT_NO_FATAL_FAILURE(roundtrip(request(), output));
    ASSERT_EQ(output.results.size(), 5u);
    for (size_t i = 0; i < 3; ++i) {
        const auto& row = output.results[i * 2].pages[0];
        EXPECT_EQ(row.strings[0], expected_models[i]);
        EXPECT_EQ(row.booleans, (std::vector<uint8_t>{1, uint8_t(i > 0), uint8_t(i == 2)}));
        EXPECT_EQ(row.reals[9], float(i + 1));
        EXPECT_EQ(row.reals[10], float(i + 11));
        EXPECT_EQ(row.reals[11], float(int(i) - 1));
    }
    EXPECT_EQ(output.results[1].pages, output.results[3].pages);
}

TEST_F(StandaloneHelperRecords, PreviewResourcesPreserveNativeEncounterPrefixDuplicatesAndEmptyReferences)
{
    auto* encounter = load<Encounter>("boundelementallo.ute");
    ASSERT_NE(encounter, nullptr);
    ASSERT_NE(make<Store>(), nullptr);
    nlohmann::json before, after;
    ASSERT_TRUE(serialize(encounter, before, SerializationProfile::blueprint));
    auto& spawns = before["nwn1.propsets.EncounterState"]["creatures"];
    ASSERT_FALSE(spawns.empty());
    const auto first = spawns[0];
    spawns = nlohmann::json::array();
    for (int i = 0; i < 19; ++i) {
        auto row = first;
        if (i == 4) {
            row["resref"] = "";
        } else if (i > 1) {
            row["resref"] = fmt::format("preview_{}", i);
        }
        spawns.push_back(std::move(row));
    }
    ASSERT_TRUE(deserialize(encounter, before, SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(encounter, before, SerializationProfile::blueprint));
    auto& rt = kernel::runtime();
    const auto count = kernel::objects().object_count();
    const auto spatial = kernel::objects().components().spatial_count();
    std::array<smalls::ProfilePreviewResources, 2> result;
    ASSERT_TRUE(rt.profile_preview_resources(owners, result, error)) << error;
    EXPECT_EQ(result[0].total, 19u);
    ASSERT_EQ(result[0].resources.size(), 16u);
    for (size_t i = 0; i < result[0].resources.size(); ++i) {
        EXPECT_EQ(result[0].resources[i].type, ResourceType::utc);
        EXPECT_EQ(result[0].resources[i].resref.view(), before["nwn1.propsets.EncounterState"]["creatures"][i]["resref"].get<std::string>());
    }
    EXPECT_EQ(result[0].resources[0], result[0].resources[1]);
    EXPECT_TRUE(result[0].resources[4].resref.empty());
    EXPECT_EQ(result[1], smalls::ProfilePreviewResources{});
    EXPECT_TRUE(result[0].diagnostic.empty());
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::objects().components().spatial_count(), spatial);
    ASSERT_TRUE(serialize(encounter, after, SerializationProfile::blueprint));
    EXPECT_EQ(after, before);
    const auto saved = result;
    rt.gc()->collect_full();
    EXPECT_EQ(result, saved);
    RecordProperty("preview_total", 19);
    RecordProperty("preview_prefix", 16);
}

TEST_F(StandaloneHelperRecords, PreviewResourcesFeedFrozenServerBlueprintOwnership)
{
    blueprint_directory = std::filesystem::temp_directory_path() / ("rollnw-preview-records-" + server::detail::workspace_random_token());
    std::filesystem::create_directories(blueprint_directory / "installed");
    std::filesystem::copy_file(std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/drorry.utc.json",
        blueprint_directory / "installed/sh_preview.utc.json");
    auto& resources = kernel::resman();
    resources.unfreeze();
    ASSERT_TRUE(resources.add_base_container(blueprint_directory, "installed"));
    resources.build_registry();
    const Resource key{Resref{"sh_preview"}, ResourceType::utc};
    ResourceLayer layer{};
    ASSERT_TRUE(resources.resource_layers({&key, 1}, {&layer, 1}));
    ASSERT_EQ(layer, ResourceLayer::base);
    auto* encounter = load<Encounter>("boundelementallo.ute");
    ASSERT_NE(encounter, nullptr);
    nlohmann::json value;
    ASSERT_TRUE(serialize(encounter, value, SerializationProfile::blueprint));
    auto& spawns = value["nwn1.propsets.EncounterState"]["creatures"];
    ASSERT_FALSE(spawns.empty());
    auto selected = spawns[0];
    selected["resref"] = "sh_preview";
    spawns = nlohmann::json::array({selected, selected});
    ASSERT_TRUE(deserialize(encounter, value, SerializationProfile::blueprint));
    std::array<smalls::ProfilePreviewResources, 1> result;
    ASSERT_TRUE(kernel::runtime().profile_preview_resources(owners, result, error)) << error;
    ASSERT_EQ(result[0].resources.size(), 2u);
    const std::array sources{BlueprintResourceRoot{1, result[0].resources[0]}, BlueprintResourceRoot{2, result[0].resources[1]}};
    CatalogBlueprintSources frozen;
    ASSERT_TRUE(read_resource_blueprints(7, 1, sources, frozen, error)) << error;
    CatalogBlueprints native{frozen.data().world, frozen.data().generation, frozen.data().service_generation, frozen.data().resource_generation};
    const std::array<uint32_t, 2> ids{1, 2};
    SCOPE_EXIT([&] {
        std::vector<uint32_t> loaded;
        for (const auto& row : native.roots) {
            if (row.document) { loaded.push_back(row.document); }
        }
        EXPECT_TRUE(release_catalog_blueprints(native, loaded, error)) << error;
    });
    const auto count = kernel::objects().object_count();
    std::array<ObjectHandle, 2> handles;
    ASSERT_TRUE(load_catalog_blueprints(native, frozen, handles, error)) << error;
    EXPECT_NE(handles[0], handles[1]);
    EXPECT_EQ(handles[0].type, ObjectType::creature);
    EXPECT_EQ(handles[1].type, ObjectType::creature);
    EXPECT_EQ(kernel::objects().object_count(), count + 18);
    ASSERT_TRUE(release_catalog_blueprints(native, ids, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(StandaloneHelperRecords, PreviewResourcesReportAbsentEncounterStateWithoutMaterializingIt)
{
    ASSERT_NE(make<Encounter>(), nullptr);
    ASSERT_NE(make<Sound>(), nullptr);
    ASSERT_NE(make<Waypoint>(), nullptr);
    auto& rt = kernel::runtime();
    rt.free_object_propsets(owners[0]);
    const auto type = rt.type_id("nwn1.propsets.EncounterState", false);
    const auto count = kernel::objects().object_count();
    const auto spatial = kernel::objects().components().spatial_count();
    std::array<smalls::ProfilePreviewResources, 3> result;
    ASSERT_TRUE(rt.profile_preview_resources(owners, result, error)) << error;
    EXPECT_EQ(result[0].total, 0u);
    EXPECT_TRUE(result[0].resources.empty());
    EXPECT_EQ(result[0].diagnostic, "Encounter spawn data could not be read");
    EXPECT_EQ(result[1], smalls::ProfilePreviewResources{});
    EXPECT_EQ(result[2], smalls::ProfilePreviewResources{});
    EXPECT_EQ(rt.find_propset_ref(type, owners[0]).type_id, smalls::invalid_type_id);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::objects().components().spatial_count(), spatial);
}

TEST_F(StandaloneHelperRecords, GalleryEntryRecordsCopyHostContextThroughTheExistingCodec)
{
    ASSERT_NE(load<Encounter>("boundelementallo.ute"), nullptr);
    ASSERT_NE(load<Creature>("drorry.utc.json"), nullptr);
    const auto declared = std::ranges::find(manifest.views, "preview_gallery_entries", &PropsetInformationView::name);
    ASSERT_NE(declared, manifest.views.end());
    auto selected = request();
    selected.records = {{owners[0], uint32_t(declared - manifest.views.begin() + 1), 2, {}}};
    std::array rows{
        smalls::ProfilePreviewObject{Resource{Resref{"drorry"}, ResourceType::utc}, owners[1], {}},
        smalls::ProfilePreviewObject{Resource{Resref{"missing_preview"}, ResourceType::utc}, {}, "missing source"}};
    const std::array contexts{smalls::ProfilePreviewContext{true, 2, rows, {}}};
    const auto count = kernel::objects().object_count();
    InformationRecordsView output;
    ASSERT_TRUE(capture_workspace_information_records(manifest, selected, {7, 6, 11}, output, error, {}, {}, contexts)) << error;
    ASSERT_EQ(output.results.size(), 1u);
    EXPECT_EQ(output.results[0].total, 2u);
    const auto& page = output.results[0].pages[0];
    EXPECT_EQ(page.integers, (std::vector<int32_t>{0, 1, 2, 2}));
    EXPECT_EQ(page.booleans, (std::vector<uint8_t>{1, 1, 1, 0}));
    EXPECT_EQ(page.strings, (std::vector<std::string>{"drorry", "missing_preview", "", "missing source"}));
    EXPECT_EQ(page.objects, (std::vector<ObjectHandle>{owners[1], ObjectHandle{}}));
    EXPECT_EQ(kernel::objects().object_count(), count);
    const auto saved = output;
    rows[1].diagnostic = "changed";
    kernel::runtime().gc()->collect_full();
    EXPECT_EQ(output, saved);
    std::string wire;
    ASSERT_TRUE(encode_information_records({&output, 1}, {&wire, 1}, error)) << error;
    const std::string_view bytes = wire;
    InformationRecordsView decoded;
    ASSERT_TRUE(decode_information_records({&bytes, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, saved);
    const std::array wrong{contexts[0], contexts[0]};
    EXPECT_FALSE(capture_workspace_information_records(manifest, selected, {7, 6, 11}, output, error, {}, {}, wrong));
    EXPECT_EQ(output, saved);
}

TEST_F(StandaloneHelperRecords, GalleryEntryRecordsDistinguishEmptyAbsentAndUnavailableSelections)
{
    ASSERT_NE(make<Encounter>(), nullptr);
    const auto declared = std::ranges::find(manifest.views, "preview_gallery_entries", &PropsetInformationView::name);
    ASSERT_NE(declared, manifest.views.end());
    auto selected = request();
    selected.records = {{owners[0], uint32_t(declared - manifest.views.begin() + 1), 2, {}}};
    for (int mode = 0; mode < 3; ++mode) {
        const smalls::ProfilePreviewContext context{mode != 0, 0, {}, mode == 2 ? "Spawn data is unavailable" : ""};
        InformationRecordsView output;
        ASSERT_TRUE(capture_workspace_information_records(manifest, selected, {7, 6, 11}, output, error, {}, {}, {&context, 1})) << error;
        ASSERT_EQ(output.results.size(), 1u);
        EXPECT_EQ(output.results[0].total, 1u);
        const auto& page = output.results[0].pages[0];
        EXPECT_EQ(page.integers, (std::vector<int32_t>{-1, 0}));
        EXPECT_EQ(page.booleans, (std::vector<uint8_t>{uint8_t(mode != 0), 0}));
        EXPECT_EQ(page.objects, (std::vector<ObjectHandle>{ObjectHandle{}}));
        EXPECT_EQ(page.strings, (std::vector<std::string>{"", mode == 0 ? "Preview gallery has not been prepared" : mode == 1 ? ""
                                                                                                                              : "Spawn data is unavailable"}));
    }
}

TEST_F(StandaloneHelperRecords, ExistingSpatialReadsNeverAllocateAndSettersStillMaterialize)
{
    ASSERT_NE(make<Store>(), nullptr);
    ASSERT_NE(make<Sound>(), nullptr);
    auto& rt = kernel::runtime();
    auto* script = rt.load_module_from_source("test.readonly_spatial", R"(
import core.object as O;
import core.math as M;
fn reads(first: object, second: object): bool {
    var objects: array!(object) = {first, second, O.invalid};
    for (var obj in objects) {
        var p = O.get_position(obj);
        var o = O.get_orientation(obj);
        var s = O.get_scale(obj);
        var v = O.get_velocity(obj);
        var a = O.get_angular_velocity(obj);
        if (p.x != 0.0 || p.y != 0.0 || p.z != 0.0 || o.x != 0.0 || o.y != 0.0 || o.z != 0.0
            || s.x != 1.0 || s.y != 1.0 || s.z != 1.0 || v.x != 0.0 || v.y != 0.0 || v.z != 0.0
            || a.x != 0.0 || a.y != 0.0 || a.z != 0.0) { return false; }
    }
    return true;
}
fn writes(obj: object): bool {
    if (!O.set_position(obj, M.make_vec3(1.0, 2.0, 3.0))
        || !O.set_orientation(obj, M.make_vec3(0.0, 1.0, 0.0))
        || !O.set_scale(obj, M.make_vec3(2.0, 3.0, 4.0))
        || !O.set_velocity(obj, M.make_vec3(5.0, 6.0, 7.0))
        || !O.set_angular_velocity(obj, M.make_vec3(8.0, 9.0, 10.0))) { return false; }
    var p = O.get_position(obj); var o = O.get_orientation(obj); var s = O.get_scale(obj);
    var v = O.get_velocity(obj); var a = O.get_angular_velocity(obj);
    return p.x == 1.0 && p.y == 2.0 && p.z == 3.0 && o.y == 1.0
        && s.x == 2.0 && s.y == 3.0 && s.z == 4.0 && v.z == 7.0 && a.z == 10.0;
}
)");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    auto& components = kernel::objects().components();
    const auto before = components.spatial_count();
    nw::Vector<smalls::Value> args;
    for (auto owner : owners) {
        auto value = smalls::Value::make_object(owner);
        value.type_id = rt.object_type();
        args.push_back(value);
    }
    for (int i = 0; i < 3; ++i) {
        const auto result = rt.execute_script(script, "reads", args);
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_TRUE(result.value.data.bval);
        EXPECT_EQ(components.spatial_count(), before);
    }
    args.resize(1);
    const auto written = rt.execute_script(script, "writes", args);
    ASSERT_TRUE(written.ok()) << written.error_message;
    EXPECT_TRUE(written.value.data.bval);
    EXPECT_EQ(components.spatial_count(), before + 1);
    EXPECT_EQ(components.find_spatial(owners[1]), nullptr);
}

} // namespace
