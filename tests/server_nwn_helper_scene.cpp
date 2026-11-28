#include "../tools/client/nwn_object_scene.hpp"
#include "server_browser_assets_fixture.hpp"

#include <nw/kernel/ModelCache.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/render/viewer/session.hpp>
#include <nw/resources/StaticDirectory.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>

#include <nlohmann/json.hpp>

#include <limits>

namespace {
namespace viewer = nw::render::viewer;

void compare_helper_scenes(const viewer::PreviewScene& actual, const viewer::PreviewScene& native)
{
    ASSERT_EQ(actual.static_models.size(), native.static_models.size());
    for (size_t i = 0; i < actual.static_models.size(); ++i) {
        EXPECT_EQ(actual.static_models[i]->name, native.static_models[i]->name);
        EXPECT_EQ(actual.static_model_instance(i)->root_transform, native.static_model_instance(i)->root_transform);
        EXPECT_EQ(actual.static_area_model_info[i].kind, native.static_area_model_info[i].kind);
        EXPECT_EQ(actual.static_area_model_info[i].object, native.static_area_model_info[i].object);
    }
    ASSERT_EQ(actual.local_lights.size(), native.local_lights.size());
    for (size_t i = 0; i < actual.local_lights.size(); ++i) {
        EXPECT_EQ(actual.local_lights[i].position, native.local_lights[i].position);
        EXPECT_EQ(actual.local_lights[i].color, native.local_lights[i].color);
        EXPECT_EQ(actual.local_lights[i].radius, native.local_lights[i].radius);
        EXPECT_EQ(actual.local_lights[i].intensity, native.local_lights[i].intensity);
    }
    ASSERT_EQ(actual.debug_shape_vertices.size(), native.debug_shape_vertices.size());
    for (size_t i = 0; i < actual.debug_shape_vertices.size(); ++i) {
        EXPECT_EQ(actual.debug_shape_vertices[i].position, native.debug_shape_vertices[i].position);
        EXPECT_EQ(actual.debug_shape_vertices[i].color, native.debug_shape_vertices[i].color);
    }
    EXPECT_EQ(actual.debug_shape_indices, native.debug_shape_indices);
    ASSERT_EQ(actual.debug_shape_ranges.size(), native.debug_shape_ranges.size());
    for (size_t i = 0; i < actual.debug_shape_ranges.size(); ++i) {
        EXPECT_EQ(actual.debug_shape_ranges[i].category, native.debug_shape_ranges[i].category);
        EXPECT_EQ(actual.debug_shape_ranges[i].first_index, native.debug_shape_ranges[i].first_index);
        EXPECT_EQ(actual.debug_shape_ranges[i].index_count, native.debug_shape_ranges[i].index_count);
        EXPECT_EQ(actual.debug_shape_ranges[i].selected_object, native.debug_shape_ranges[i].selected_object);
    }
    ASSERT_EQ(actual.sound_debug_dot_instances.size(), native.sound_debug_dot_instances.size());
    for (size_t i = 0; i < actual.sound_debug_dot_instances.size(); ++i) {
        EXPECT_EQ(actual.sound_debug_dot_instances[i].center_radius, native.sound_debug_dot_instances[i].center_radius);
        EXPECT_EQ(actual.sound_debug_dot_instances[i].normal, native.sound_debug_dot_instances[i].normal);
        EXPECT_EQ(actual.sound_debug_dot_instances[i].color, native.sound_debug_dot_instances[i].color);
    }
    ASSERT_EQ(actual.debug_shape_object_ranges.size(), native.debug_shape_object_ranges.size());
    for (size_t i = 0; i < actual.debug_shape_object_ranges.size(); ++i) {
        EXPECT_EQ(actual.debug_shape_object_ranges[i].object, native.debug_shape_object_ranges[i].object);
        EXPECT_EQ(actual.debug_shape_object_ranges[i].root_position, native.debug_shape_object_ranges[i].root_position);
        EXPECT_EQ(actual.debug_shape_object_ranges[i].vertex_count, native.debug_shape_object_ranges[i].vertex_count);
        EXPECT_EQ(actual.debug_shape_object_ranges[i].sound_dot_count, native.debug_shape_object_ranges[i].sound_dot_count);
    }
}

class NwnHelperScenes : public BrowserAssetAcquisition {
protected:
    WorkbenchHelperPreviews input{{7, 6, 11}, ObjectHandle{ObjectID{40001}, ObjectType::sound, 7}, 9, 5, 77, {}};
    NwnHelperAssets assets;
    std::vector<std::unique_ptr<viewer::PreviewScene>> scenes;
    viewer::PreviewRenderResources render{nullptr};
    std::vector<ObjectHandle> native_owners;
    std::unique_ptr<StaticDirectory> native_models;
    bool native_capture = false;

    void SetUp() override
    {
        BrowserAssetAcquisition::SetUp();
        for (const auto type : {ObjectType::sound, ObjectType::store, ObjectType::waypoint}) {
            auto& row = input.objects.emplace_back();
            row.owner = ObjectHandle{ObjectID{uint32_t(40000 + input.objects.size())}, type, 7};
            row.available = true;
            row.appearance = 100000;
            row.model = Resref{"zz_helper_scene"};
            row.position = {3, -2, 4};
            row.orientation = {0, 1, 0};
            row.scale = {2, 3, 4};
            if (type == ObjectType::sound) { row.sound = {1, 12, -2, true, true}; }
        }
    }
    void TearDown() override
    {
        scenes.clear();
        assets = {};
        for (const auto owner : native_owners) {
            kernel::objects().destroy(owner);
        }
        if (native_models) {
            resources.reset();
            kernel::unload_module(); // Release the borrowed custom container before its fixture files.
            native_models.reset();
        } else {
            kernel::resman().unload_module();
        }
        BrowserAssetAcquisition::TearDown();
    }
    void start(bool models_present = true)
    {
        std::vector<std::string> names;
        for (const auto& row : input.objects) {
            const std::string name{row.model.view()};
            if (!models_present || name.empty() || std::ranges::find(names, name) != names.end()) { continue; }
            names.push_back(name);
            auto source = model(name);
            source.insert(source.find("endmodelgeom"), "node light lamp\nparent root\nposition 1 2 3\ncolor 0.4 0.6 0.8\nradius 5\nendnode\n");
            add(name + ".mdl", source);
        }
        mount();
        kernel::resman().unfreeze();
        ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
        if (native_capture) {
            // Installed real marker meshes may outrank the module. A test-owned
            // MDL container makes native parity exercise CPU models, not fallbacks.
            native_models = std::make_unique<StaticDirectory>(root / "source");
            ASSERT_TRUE(kernel::resman().add_custom_container(native_models.get(), false, ResourceType::mdl));
        }
        kernel::resman().build_registry();
        scenes.resize(input.objects.size());
        ASSERT_TRUE(begin_nwn_helper_assets(session, kernel::resman(), input, assets, error)) << error;
    }
    void finish()
    {
        for (int i = 0; i < 10000; ++i) {
            const auto phase = advance_nwn_model_assets(session, kernel::resman(), assets.model_assets);
            ASSERT_NE(phase, NwnModelAssetPhase::failed) << assets.model_assets.diagnostic;
            if (phase == NwnModelAssetPhase::ready) { return; }
            if (!session.queued.empty()) {
                exchange();
                if (HasFatalFailure()) { return; }
            }
        }
        FAIL() << "Helper assets did not finish";
    }
    void publish()
    {
        ASSERT_NO_FATAL_FAILURE(finish());
        ASSERT_TRUE(publish_nwn_model_assets(session, kernel::resman(), assets.model_assets, error)) << error;
    }
    bool build() { return build_nwn_helper_scenes(session, assets, render, scenes, error); }
    void capture_native()
    {
        native_capture = true;
        ASSERT_NE(kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
        for (int i = 0; i < 3; ++i) {
            auto* sound = kernel::objects().load_file<Sound>("test_data/user/development/blue_bell.uts");
            ASSERT_NE(sound, nullptr);
            native_owners.push_back(sound->handle());
            nlohmann::json data;
            ASSERT_TRUE(serialize(sound, data, SerializationProfile::blueprint));
            auto& state = data["nwn1.propsets.SoundState"];
            state["distance_min"] = float(i + 1);
            state["distance_max"] = float(i + 11);
            state["elevation"] = float(i - 1);
            state["positional"] = i > 0 ? 1 : 0;
            state["random_position"] = i == 2 ? 1 : 0;
            ASSERT_TRUE(deserialize(sound, data, SerializationProfile::blueprint));
        }
        auto* store = kernel::objects().load_file<Store>("test_data/user/development/storethief002.utm");
        ASSERT_NE(store, nullptr);
        native_owners.push_back(store->handle());
        auto* waypoint = kernel::objects().load_file<Waypoint>("test_data/user/development/wp_behexit001.utw");
        ASSERT_NE(waypoint, nullptr);
        native_owners.push_back(waypoint->handle());
        for (const auto owner : native_owners) {
            ASSERT_TRUE(kernel::objects().components().set_position(owner, {3, -2, 4}));
            ASSERT_TRUE(kernel::objects().components().set_orientation(owner, {0, 1, 0}));
            ASSERT_TRUE(kernel::objects().components().set_scale(owner, {2, 3, 4}));
        }
        auto& rt = kernel::runtime();
        rt.add_module_path("stdlib/toolset");
        std::vector<smalls::ProfileRecordView> declarations;
        ASSERT_TRUE(rt.profile_record_views(declarations, error)) << error;
        PropsetViewBindings exports;
        ASSERT_TRUE(declare_propset_views(rt, 7, 9, {}, exports, error, declarations)) << error;
        const auto manifest = exports.fields().manifest();
        std::vector<PreviewRecordBinding> bindings;
        ASSERT_TRUE(load_helper_preview_bindings(rt, "toolset.ui", bindings, error)) << error;
        ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1};
        request.object = native_owners.front();
        request.source_sequence = 11;
        request.propset_generation = 9;
        request.catalogue_generation = 77;
        request.manifest_subscription = 5;
        ASSERT_TRUE(select_workbench_helper_previews(bindings, manifest, native_owners, request.records, error)) << error;
        InformationRecordsView records;
        ASSERT_TRUE(capture_workspace_information_records(manifest, request, {7, 6, 11}, records, error)) << error;
        std::string wire;
        ASSERT_TRUE(encode_information_records({&records, 1}, {&wire, 1}, error)) << error;
        const std::string_view bytes{wire};
        ASSERT_TRUE(decode_information_records({&bytes, 1}, {&records, 1}, error)) << error;
        ASSERT_TRUE(build_workbench_helper_previews(bindings, manifest, request, records, input, error)) << error;
    }
};

TEST_F(NwnHelperScenes, PublishedModelsUseStandalonePlacementAndSurviveJobReleaseWithoutNativeOwnership)
{
    auto* local = kernel::objects().make<Store>();
    ASSERT_NE(local, nullptr);
    native_owners.push_back(local->handle());
    input.objects[1].owner = local->handle();
    const auto count = kernel::objects().object_count();
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(scenes.size(), 3u);
    for (size_t i = 0; i < scenes.size(); ++i) {
        const auto& scene = *scenes[i];
        EXPECT_EQ(scene.active_object, input.objects[i].owner);
        EXPECT_TRUE(scene.external_object_identities);
        EXPECT_FALSE(scene.owns_root_object || scene.is_area);
        EXPECT_EQ(scene.root_object, ObjectHandle{});
        ASSERT_EQ(scene.static_models.size(), 1u);
        EXPECT_EQ(scene.static_models[0]->name, "zz_helper_scene");
        EXPECT_TRUE(scene.static_models[0]->primitives.empty());
        const auto& transform = scene.static_model_instance(0)->root_transform;
        EXPECT_EQ(transform[3], (glm::vec4{0, 0, 0, 1}));
        EXPECT_EQ(transform[0].x, i == 0 ? 0.25f : 1.0f);
        EXPECT_EQ(transform[1].y, i == 0 ? 0.25f : 1.0f);
        EXPECT_EQ(transform[2].z, i == 0 ? 0.25f : 1.0f);
        EXPECT_EQ(scene.local_lights.size(), 1u);
    }
    EXPECT_EQ(scenes[0]->sound_debug_dot_instances.size(), 944u);
    EXPECT_TRUE(scenes[1]->debug_shape_vertices.empty());
    EXPECT_TRUE(scenes[2]->debug_shape_vertices.empty());
    const auto owners = std::array{input.objects[0].owner, input.objects[1].owner, input.objects[2].owner};
    input = {};
    assets = {};
    viewer::ViewerSession view{render};
    for (size_t i = 0; i < scenes.size(); ++i) {
        ASSERT_TRUE(view.install_prepared_object(scenes[i], "received helper"));
        EXPECT_EQ(view.active_object(), owners[i]);
        EXPECT_EQ(view.local_active_object(), ObjectHandle{});
        view.tick(16);
        EXPECT_EQ(kernel::objects().object_count(), count);
    }
    view.clear();
    EXPECT_EQ(kernel::objects().get<Store>(native_owners[0]), local);
    RecordProperty("sound_dots", 944);
}

TEST_F(NwnHelperScenes, ServerRecordCodecAcquisitionAndSceneMatchNativeSoundVariantsStoreAndWaypoint)
{
    ASSERT_NO_FATAL_FAILURE(capture_native());
    const auto count = kernel::objects().object_count();
    const auto spatial = kernel::objects().components().spatial_count();
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(scenes.size(), native_owners.size());
    for (size_t i = 0; i < scenes.size(); ++i) {
        ASSERT_TRUE(input.objects[i].available);
        ASSERT_EQ(scenes[i]->static_models.size(), 1u);
        auto native = viewer::build_live_object_scene(render, native_owners[i], "native helper", {});
        ASSERT_TRUE(native);
        ASSERT_EQ(native->static_models.size(), 1u);
        ASSERT_EQ(native->local_lights.size(), 1u);
        ASSERT_NO_FATAL_FAILURE(compare_helper_scenes(*scenes[i], *native));
        EXPECT_EQ(scenes[i]->active_object, native_owners[i]);
        EXPECT_TRUE(scenes[i]->external_object_identities);
        EXPECT_FALSE(scenes[i]->owns_root_object);
    }
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::objects().components().spatial_count(), spatial);
    RecordProperty("waypoint_authored_lights", int(scenes.back()->local_lights.size()));
}

TEST_F(NwnHelperScenes, MissingAndUnavailableModelsKeepNativeFallbacksAndOwnedWarnings)
{
    for (auto& row : input.objects) {
        row.model = Resref{"zz_absent_marker"};
    }
    ASSERT_NO_FATAL_FAILURE(start(false));
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_TRUE(build()) << error;
    for (const auto& scene : scenes) {
        EXPECT_TRUE(scene->static_models.empty());
    }
    EXPECT_FALSE(scenes[0]->debug_shape_vertices.empty());
    EXPECT_EQ(scenes[0]->sound_debug_dot_instances.size(), 944u);
    EXPECT_FALSE(scenes[1]->debug_shape_vertices.empty());
    EXPECT_TRUE(scenes[2]->debug_shape_vertices.empty());
    EXPECT_TRUE(std::ranges::any_of(scenes[2]->load_report.events,
        [](const auto& event) { return event.category == "waypoint_model" && event.message.find("zz_absent_marker") != std::string::npos; }));
    for (auto& row : input.objects) {
        row.available = false;
        row.model = {};
        row.sound = {};
        row.diagnostic = "Received missing component";
    }
    ASSERT_TRUE(begin_nwn_helper_assets(session, kernel::resman(), input, assets, error)) << error;
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_TRUE(build()) << error;
    input = {};
    assets = {};
    EXPECT_TRUE(scenes[0]->sound_debug_dot_instances.empty());
    EXPECT_FALSE(scenes[0]->debug_shape_vertices.empty());
    EXPECT_FALSE(scenes[1]->debug_shape_vertices.empty());
    EXPECT_TRUE(scenes[2]->debug_shape_vertices.empty());
    for (const auto& scene : scenes) {
        EXPECT_TRUE(std::ranges::any_of(scene->load_report.events,
            [](const auto& event) { return event.message == "Received missing component"; }));
    }
}

TEST_F(NwnHelperScenes, PendingUnpublishedInvalidAndReplacedSourcesPreserveEveryScene)
{
    ASSERT_NO_FATAL_FAILURE(start());
    for (auto& scene : scenes) {
        scene = std::make_unique<viewer::PreviewScene>();
    }
    const auto previous = std::array{scenes[0].get(), scenes[1].get(), scenes[2].get()};
    const auto check = [&] {
        EXPECT_FALSE(build());
        EXPECT_NE(error.find("[client/helper-scene]"), error.npos) << error;
        for (size_t i = 0; i < scenes.size(); ++i) {
            EXPECT_EQ(scenes[i].get(), previous[i]);
        }
    };
    check();
    ASSERT_NO_FATAL_FAILURE(finish());
    check();
    ASSERT_TRUE(publish_nwn_model_assets(session, kernel::resman(), assets.model_assets, error)) << error;
    EXPECT_FALSE(build_nwn_helper_scenes(session, assets, render, {}, error));
    const auto good = assets;
    const auto models = kernel::models().map_.size();
    for (int mode = 0; mode < 6; ++mode) {
        assets = good;
        if (mode == 0) { ++assets.previews.context.world; }
        if (mode == 1) { assets.previews.objects[2].owner = assets.previews.objects[0].owner; }
        if (mode == 2) { assets.previews.objects[2].scale.x = 0; }
        if (mode == 3) { assets.previews.objects[2].owner.type = ObjectType::encounter; }
        if (mode == 4) { assets.previews.objects[0].sound.distance_max = -1; }
        if (mode == 5) { assets.previews.objects[0].available = false; }
        check();
        EXPECT_EQ(kernel::models().map_.size(), models);
    }
    assets = good;
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    check();
}

TEST_F(NwnHelperScenes, ReceivedResourceNamesCannotFallThroughToExistingLocalModelFiles)
{
    const auto local_path = root / "outside_catalog.mdl";
    write(local_path, model("outside_catalog"));
    for (auto& row : input.objects) {
        row.model = Resref{path_to_string(local_path)};
    }
    ASSERT_NO_FATAL_FAILURE(start(false));
    ASSERT_NO_FATAL_FAILURE(publish());
    EXPECT_TRUE(assets.model_assets.assets.empty());
    ASSERT_TRUE(build()) << error;
    for (const auto& scene : scenes) {
        EXPECT_TRUE(scene->static_models.empty());
    }
    EXPECT_FALSE(scenes[0]->debug_shape_vertices.empty());
    EXPECT_FALSE(scenes[1]->debug_shape_vertices.empty());
    EXPECT_TRUE(scenes[2]->debug_shape_vertices.empty());
    // Explicit local model selection remains a supported, separate entry point.
    auto local = viewer::load_preview_scene(render, path_to_string(local_path));
    ASSERT_TRUE(local);
    ASSERT_EQ(local->static_models.size(), 1u);
    EXPECT_EQ(local->static_models[0]->name, "outside_catalog");
}

TEST(PreparedHelperScenes, WholeBatchPreflightRejectsMalformedLastRowsBeforeResourceWork)
{
    viewer::PreviewRenderResources render{nullptr};
    std::string error;
    std::array<viewer::PreparedHelperVisual, 2> input;
    for (size_t i = 0; i < input.size(); ++i) {
        input[i].owner = ObjectHandle{ObjectID{uint32_t(40001 + i)}, ObjectType::sound, 7};
        input[i].model = "zz_unloaded";
        input[i].sound = {1, 12, 0, true, false};
        input[i].available = true;
    }
    std::array<std::unique_ptr<viewer::PreviewScene>, 2> scenes;
    for (auto& scene : scenes) {
        scene = std::make_unique<viewer::PreviewScene>();
    }
    const auto previous = std::array{scenes[0].get(), scenes[1].get()};
    const auto count = kernel::models().map_.size();
    EXPECT_TRUE(viewer::build_helper_visual_scenes(render, {}, {}, error));
    EXPECT_FALSE(viewer::build_helper_visual_scenes(render, input, {}, error));
    const std::string oversized_model(Resref::maximum_size + 1, 'a'), oversized_diagnostic(16 * 1024 + 1, 'a');
    const std::string invalid_utf8(1, char(0xff)), embedded_nul{"a\0b", 3};
    for (int mode = 0; mode < 15; ++mode) {
        auto bad = input;
        auto& last = bad[1];
        if (mode == 0) { last.owner.id = object_invalid; }
        if (mode == 1) { last.owner.version = ObjectHandle::max_version; }
        if (mode == 2) { last.owner.type = ObjectType::creature; }
        if (mode == 3) { last.model = oversized_model; }
        if (mode == 4) { last.diagnostic = oversized_diagnostic; }
        if (mode == 5) { last.diagnostic = invalid_utf8; }
        if (mode == 6) { last.model = embedded_nul; }
        if (mode == 7) { last.position.x = std::numeric_limits<float>::infinity(); }
        if (mode == 8) { last.sound.distance_min = -1; }
        if (mode == 9) { last.sound.distance_max = 0; }
        if (mode == 10) { last.sound.elevation = std::numeric_limits<float>::quiet_NaN(); }
        if (mode == 11) { last.available = false; }
        if (mode == 12) { last.owner = input[0].owner; }
        if (mode == 13) { last.appearance = -2; }
        if (mode == 14) { last.sound.distance_max = last.position.x = std::numeric_limits<float>::max(); }
        EXPECT_FALSE(viewer::build_helper_visual_scenes(render, bad, scenes, error)) << mode;
        EXPECT_NE(error.find("[viewer/helper-visuals]"), error.npos) << error;
        if (mode == 3) { EXPECT_NE(error.find("4097/4096"), error.npos) << error; }
        if (mode == 12) { EXPECT_NE(error.find(std::to_string(last.owner.to_ull())), error.npos) << error; }
        EXPECT_EQ(scenes[0].get(), previous[0]);
        EXPECT_EQ(scenes[1].get(), previous[1]);
        EXPECT_EQ(kernel::models().map_.size(), count);
    }
}

TEST(PreparedHelperScenes, MaximumBatchRetainsFallbackIdentitiesAndRejectsAnExcessOwner)
{
    viewer::PreviewRenderResources render{nullptr};
    std::string error;
    std::vector<viewer::PreparedHelperVisual> input(16);
    std::vector<std::unique_ptr<viewer::PreviewScene>> output(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        input[i].owner = ObjectHandle{ObjectID{uint32_t(40001 + i)}, ObjectType::store, 7};
    }
    ASSERT_TRUE(viewer::build_helper_visual_scenes(render, input, output, error)) << error;
    for (size_t i = 0; i < output.size(); ++i) {
        ASSERT_TRUE(output[i]);
        EXPECT_EQ(output[i]->active_object, input[i].owner);
        EXPECT_TRUE(output[i]->external_object_identities);
        EXPECT_FALSE(output[i]->debug_shape_vertices.empty());
    }
    input.push_back(input[0]);
    output.emplace_back();
    const auto* first = output[0].get();
    EXPECT_FALSE(viewer::build_helper_visual_scenes(render, input, output, error));
    EXPECT_EQ(output[0].get(), first);
    EXPECT_FALSE(output.back());
}

} // namespace
