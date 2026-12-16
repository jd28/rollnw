#include "../tools/client/browser_area_loading.hpp"
#include "../tools/client/browser_area_presentation.hpp"
#include "../tools/client/browser_authoring.hpp"
#include "../tools/client/browser_membership_assets.hpp"
#include "../tools/client/browser_preview_assets.hpp"
#include "../tools/client/nwn_area_scene.hpp"
#include "../tools/client/viewer_viewport.hpp"
#include "render_test_gfx.hpp"
#include "server_browser_assets_fixture.hpp"
#include "server_view_fixtures.hpp"

#include <nw/formats/Tileset.hpp>

#include <nw/render/viewer/area_lighting.hpp>
#include <nw/render/viewer/device.hpp>
#include <nw/render/viewer/preview_model_animation.hpp>
#include <nw/render/viewer/scene_debug.hpp>
#include <nw/render/viewer/tile_light.hpp>

#include <nw/kernel/Rules.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

namespace {
namespace viewer = nw::render::viewer;

ObjectHandle scene_handle(ObjectType type, uint32_t id)
{
    return ObjectHandle::from_ull((uint64_t(type) << 56) | (uint64_t{1} << 32) | id);
}

class NwnAreaScenes : public BrowserAssetAcquisition {
protected:
    NwnAreaAssets assets;
    AreaViewSnapshot snapshot;
    std::array<std::unique_ptr<viewer::PreviewScene>, 1> scenes;
    void SetUp() override
    {
        BrowserAssetAcquisition::SetUp();
        snapshot.context = {7, 11, 1};
        snapshot.view.area = scene_handle(ObjectType::area, 100);
        snapshot.view.width = snapshot.view.height = 1;
        snapshot.view.tileset = "zz_scene_tiles";
        snapshot.view.tiles.resize(1);
    }
    void TearDown() override
    {
        scenes[0].reset();
        kernel::resman().unload_module();
        BrowserAssetAcquisition::TearDown();
    }
    void start(std::string_view tile_model = "")
    {
        add("zz_scene_tiles.set", "[GENERAL]\nTransition=5\n[TILES]\nCount=1\n[TILE0]\nModel=" + std::string{tile_model} + "\n");
        mount();
        kernel::resman().unfreeze();
        ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
        kernel::resman().build_registry();
        // Round-trip the actual snapshot protocol before starting acquisition.
        std::string bytes;
        ASSERT_TRUE(encode_area_views(std::span{&snapshot, 1}, std::span{&bytes, 1}, error)) << error;
        const std::string_view input = bytes;
        ASSERT_TRUE(decode_area_views(std::span{&input, 1}, std::span{&snapshot, 1}, error)) << error;
        ASSERT_TRUE(begin_nwn_area_assets(session, kernel::resman(), std::span{&snapshot, 1}, ObjectVisualRenderMode::toolset, assets, error)) << error;
    }
    void finish()
    {
        for (int i = 0; i < 10000; ++i) {
            const auto phase = advance_nwn_area_assets(session, kernel::resman(), assets);
            ASSERT_NE(phase, NwnTileAssetPhase::failed) << assets.tiles.diagnostic;
            if (phase == NwnTileAssetPhase::ready) { return; }
            if (!session.queued.empty()) { exchange(); }
            if (HasFatalFailure()) { return; }
        }
        FAIL() << "Asset acquisition did not finish";
    }
    bool build(viewer::PreviewRenderResources& render)
    {
        return build_nwn_area_scenes(session, assets, std::span{&snapshot, 1}, render, scenes, error);
    }
    void publish()
    {
        ASSERT_TRUE(publish_nwn_area_assets(session, kernel::resman(), assets, error)) << error;
    }
    std::string mesh(std::string_view name)
    {
        auto data = std::string{ResourceData::from_file("test_data/user/development/test_mtr_material.mdl").bytes.string_view()};
        const std::string original = "test_mtr_material";
        size_t pos = 0;
        while ((pos = data.find(original, pos)) != data.npos) {
            data.replace(pos, original.size(), name);
            pos += name.size();
        }
        return data;
    }
};

TEST_F(NwnAreaScenes, NativeWeatherSurvivesDetachedAreaPreparation)
{
    snapshot.view.weather_track = {{10, {.snow = 0.25f}}, {30, {.snow = 1, .haze = 0.8f}}};
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    viewer::PreviewRenderResources render{nullptr};
    ASSERT_TRUE(build(render)) << error;
    ASSERT_NE(scenes[0], nullptr);
    EXPECT_EQ(scenes[0]->weather_track, snapshot.view.weather_track);
    snapshot.view.weather_track.clear();
    EXPECT_FLOAT_EQ(sample_weather_keys(scenes[0]->weather_track, 10).snow, 1);
}

TEST_F(NwnAreaScenes, AuthoredDoorPoseIsSampledBeforeAreaCompositionWithoutGraphics)
{
    auto data = model("zz_door_pose");
    data.replace(data.find("node dummy root"), std::string_view{"node dummy root"}.size(), "node dummy zz_door_pose");
    const auto end = data.find("donemodel");
    data.insert(end, R"(
newanim closed zz_door_pose
length 1
transtime 0
animroot zz_door_pose
node dummy zz_door_pose
parent NULL
positionkey 1
0 0 0 0
endnode
doneanim closed zz_door_pose
newanim opened2 zz_door_pose
length 1
transtime 0
animroot zz_door_pose
node dummy zz_door_pose
parent NULL
positionkey 1
0 5 0 0
endnode
doneanim opened2 zz_door_pose
)");
    add("zz_door_pose.mdl", data);
    snapshot.view.objects = {{.object = scene_handle(ObjectType::door, 201), .models = {0, 1}, .hold_animation = "opened2"}};
    snapshot.view.models = {{.model = "zz_door_pose"}};
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    viewer::PreviewRenderResources render{nullptr};
    ASSERT_TRUE(build(render)) << error;
    ASSERT_EQ(scenes[0]->static_models.size(), 1u);
    const auto* instance = scenes[0]->static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    ASSERT_TRUE(instance->animation.enabled);
    ASSERT_LT(instance->animation.clip, scenes[0]->static_models[0]->animations.size());
    EXPECT_EQ(scenes[0]->static_models[0]->animations[instance->animation.clip].name, "opened2");
    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    ASSERT_EQ(viewer::sample_render_model_animations(samples, *scenes[0]).sampled_count, 1u);
    ASSERT_FALSE(instance->animation.pose.local.empty());
    EXPECT_FLOAT_EQ(instance->animation.pose.local[0].translation.x, 5.0f);
}

TEST_F(NwnAreaScenes, SoundMarkerAndSphereConsumeTheSameSpatialEditWithoutGraphics)
{
    add("gi_sound_pos.mdl", model("gi_sound_pos"));
    const auto owner = scene_handle(ObjectType::sound, 201);
    snapshot.view.objects = {{.object = owner, .position = {2, 3, 0}}};
    snapshot.view.toolset.objects = {{.object = 0, .sound = 0}};
    snapshot.view.toolset.sounds = {{.distance_min = 1, .distance_max = 10, .positional = true}};
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    viewer::PreviewRenderResources render{nullptr};
    ASSERT_TRUE(build(render)) << error;
    auto& scene = *scenes[0];
    ASSERT_EQ(scene.static_models.size(), 1u);
    EXPECT_FALSE(scene.static_area_model_info[0].static_candidate);
    ASSERT_FALSE(scene.debug_shape_object_ranges.empty());
    ObjectSpatialState moved;
    moved.owner = owner;
    moved.position = {7, 8, 0};
    const auto result = viewer::update_area_object_spatial_states(scene, std::span{&moved, 1});
    EXPECT_EQ(result.rejected_input_count, 0u);
    EXPECT_EQ(result.render_model_root_count, 1u);
    const auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_EQ(glm::vec3(instance->root_transform[3]), moved.position);
    EXPECT_EQ(scene.debug_shape_object_ranges[0].root_position, moved.position);
}

TEST_F(NwnAreaScenes, WaypointSelectionRollbackPreservesInitialOrientationWithoutGraphics)
{
    add("zz_waypoint_pose.mdl", model("zz_waypoint_pose"));
    const auto owner = scene_handle(ObjectType::waypoint, 202);
    snapshot.view.objects = {{.object = owner, .position = {2, 3, 0}, .orientation = {1, 0, 0}, .models = {0, 1}}};
    snapshot.view.models = {{.model = "zz_waypoint_pose"}};
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    viewer::PreviewRenderResources render{nullptr};
    ASSERT_TRUE(build(render)) << error;
    auto& scene = *scenes[0];
    ASSERT_EQ(scene.static_models.size(), 1u);
    const auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    const auto initial = instance->root_transform;
    ObjectSpatialState unchanged;
    unchanged.owner = owner;
    unchanged.position = snapshot.view.objects[0].position;
    unchanged.orientation = snapshot.view.objects[0].orientation;
    const auto result = viewer::update_area_object_spatial_states(scene, std::span{&unchanged, 1});
    ASSERT_EQ(result.render_model_root_count, 1u);
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            EXPECT_FLOAT_EQ(instance->root_transform[column][row], initial[column][row]);
        }
    }
}

TEST_F(NwnAreaScenes, DetachedPlacedObjectsMatchInitialAreaWithoutGraphics)
{
    add("zz_placed_waypoint.mdl", model("zz_placed_waypoint"));
    add("gi_sound_pos.mdl", model("gi_sound_pos"));
    snapshot.view.objects = {
        {.object = scene_handle(ObjectType::waypoint, 203), .position = {2, 3, 0}, .orientation = {1, 0, 0}, .models = {0, 1}},
        {.object = scene_handle(ObjectType::sound, 204), .position = {7, 8, 1}, .models = {1, 0}}};
    snapshot.view.models = {{.model = "zz_placed_waypoint"}};
    snapshot.view.toolset.objects = {{.object = 1, .sound = 0}};
    snapshot.view.toolset.sounds = {{.distance_min = 1, .distance_max = 10, .positional = true}};
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    viewer::PreviewRenderResources render{nullptr};
    ASSERT_TRUE(build(render)) << error;
    auto& initial = *scenes[0];
    std::array<viewer::PreparedAreaObject, 2> input;
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& row = snapshot.view.objects[i];
        input[i].visual.owner = row.object;
        input[i].spatial = {row.position, row.orientation, row.scale};
        input[i].has_overlay = true;
    }
    input[0].visual.models.push_back({.model = Resref{"zz_placed_waypoint"}});
    input[1].overlay.sound = snapshot.view.toolset.sounds;
    const auto& bindings = assets.areas[0];
    for (uint32_t i = 0; i < bindings.helpers.size(); ++i) {
        auto& row = input[bindings.helper_objects[i]];
        row.helper = i;
        row.helper_available = bindings.helper_available[i];
    }
    std::array<std::unique_ptr<viewer::PreviewScene>, 2> detached;
    const auto object_count = kernel::objects().object_count();
    const auto stale_model = std::make_shared<render::RenderModel>();
    render.prepare_area_static_models(kernel::resman().generation() + 1);
    render.store_area_static_model(Resref{"zz_placed_waypoint"}, stale_model);
    ASSERT_TRUE(viewer::build_placed_object_visual_scenes(render, input, {}, bindings.helpers, detached, error)) << error;
    ASSERT_FALSE(detached[0]->static_models.empty());
    EXPECT_NE(detached[0]->static_models[0], stale_model);
    for (size_t i = 0; i < input.size(); ++i) {
        auto& result = *detached[i];
        EXPECT_FALSE(result.is_area);
        EXPECT_TRUE(result.external_object_identities);
        EXPECT_FALSE(result.owns_root_object);
        EXPECT_EQ(result.active_object, input[i].visual.owner);
        EXPECT_TRUE(result.area_tiles.empty());
        ASSERT_EQ(result.static_models.size(), 1);
        const auto model_row = std::ranges::find(initial.static_area_model_info, input[i].visual.owner, &viewer::AreaRenderSourceInfo::object);
        ASSERT_NE(model_row, initial.static_area_model_info.end());
        const auto index = static_cast<uint32_t>(model_row - initial.static_area_model_info.begin());
        EXPECT_EQ(result.static_model_instance(0)->root_transform, initial.static_model_instance(index)->root_transform);
        EXPECT_FALSE(result.static_area_model_info[0].static_candidate);
        for (const auto& range : result.debug_shape_object_ranges) {
            const auto source = std::ranges::find(initial.debug_shape_object_ranges, range.object, &viewer::DebugShapeObjectRange::object);
            ASSERT_NE(source, initial.debug_shape_object_ranges.end());
            ASSERT_EQ(range.vertex_count, source->vertex_count);
            ASSERT_EQ(range.sound_dot_count, source->sound_dot_count);
            for (uint32_t j = 0; j < range.vertex_count; ++j) {
                EXPECT_EQ(result.debug_shape_vertices[range.first_vertex + j].position,
                    initial.debug_shape_vertices[source->first_vertex + j].position);
            }
            for (uint32_t j = 0; j < range.sound_dot_count; ++j) {
                EXPECT_EQ(result.sound_debug_dot_instances[range.first_sound_dot + j].center_radius,
                    initial.sound_debug_dot_instances[source->first_sound_dot + j].center_radius);
            }
        }
    }
    const auto result = viewer::exchange_prepared_area_visuals(initial, detached);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(kernel::objects().object_count(), object_count);
}

TEST_F(NwnAreaScenes, ObjectOnlyAcquisitionBuildsOnlyItsBoundOwnerWithoutGraphics)
{
    add("zz_selected_marker.mdl", model("zz_selected_marker"));
    add("zz_ignored_marker.mdl", "malformed unselected model");
    snapshot.view.objects = {
        {.object = scene_handle(ObjectType::waypoint, 205), .models = {0, 1}},
        {.object = scene_handle(ObjectType::waypoint, 206), .position = {7, 8, 1}, .models = {1, 1}}};
    snapshot.view.models = {{.model = "zz_ignored_marker"}, {.model = "zz_selected_marker"}};
    ASSERT_NO_FATAL_FAILURE(start());
    const uint32_t selected = 1;
    ASSERT_TRUE(begin_nwn_area_object_assets(session, kernel::resman(), snapshot, {&selected, 1},
        ObjectVisualRenderMode::toolset, assets, error))
        << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    EXPECT_TRUE(assets.tiles.areas.empty());
    EXPECT_TRUE(assets.tiles.tilesets.empty());
    viewer::PreviewRenderResources render{nullptr};
    scenes[0] = std::make_unique<viewer::PreviewScene>();
    const auto* retained = scenes[0].get();
    auto stale = snapshot;
    ++stale.context.sequence;
    EXPECT_FALSE(build_nwn_area_object_scenes(session, assets, stale, render, scenes, error));
    EXPECT_EQ(scenes[0].get(), retained);
    ASSERT_TRUE(build_nwn_area_object_scenes(session, assets, snapshot, render, scenes, error)) << error;
    EXPECT_EQ(scenes[0]->active_object, snapshot.view.objects[1].object);
    ASSERT_EQ(scenes[0]->static_models.size(), 1);
    EXPECT_EQ(glm::vec3(scenes[0]->static_model_instance(0)->root_transform[3]), snapshot.view.objects[1].position);
    EXPECT_FALSE(scenes[0]->is_area);
}

TEST_F(NwnAreaScenes, MembershipAcquisitionUsesOnlyInsertedRowsWithoutAreaTiles)
{
    add("zz_selected_marker.mdl", model("zz_selected_marker"));
    add("zz_ignored_marker.mdl", "malformed unselected model");
    snapshot.view.objects = {
        {.object = scene_handle(ObjectType::waypoint, 205), .models = {0, 1}},
        {.object = scene_handle(ObjectType::waypoint, 206), .position = {7, 8, 1}, .models = {1, 1}}};
    snapshot.view.models = {{.model = "zz_ignored_marker"}, {.model = "zz_selected_marker"}};
    ASSERT_NO_FATAL_FAILURE(start());
    server::AreaMembershipDelta delta{snapshot.context, snapshot.context.sequence - 1, snapshot.view.area};
    delta.inserted.objects = snapshot.view.objects;
    delta.inserted.models = snapshot.view.models;
    const uint32_t selected = 1;
    ASSERT_TRUE(begin_nwn_area_member_assets(session, kernel::resman(), delta, {&selected, 1},
        ObjectVisualRenderMode::toolset, assets, error))
        << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    EXPECT_TRUE(assets.tiles.areas.empty());
    EXPECT_TRUE(assets.tiles.tilesets.empty());
    viewer::PreviewRenderResources render{nullptr};
    scenes[0] = std::make_unique<viewer::PreviewScene>();
    const auto* retained = scenes[0].get();
    auto stale = delta;
    ++stale.context.sequence;
    EXPECT_FALSE(build_nwn_area_member_scenes(session, assets, stale, render, scenes, error));
    EXPECT_EQ(scenes[0].get(), retained);
    ASSERT_TRUE(build_nwn_area_member_scenes(session, assets, delta, render, scenes, error)) << error;
    EXPECT_EQ(scenes[0]->active_object, snapshot.view.objects[1].object);
    ASSERT_EQ(scenes[0]->static_models.size(), 1);
    EXPECT_EQ(glm::vec3(scenes[0]->static_model_instance(0)->root_transform[3]), snapshot.view.objects[1].position);
    EXPECT_FALSE(scenes[0]->is_area);
}

TEST_F(NwnAreaScenes, VisualAcquisitionUsesSelectedRowsWithoutMembershipOrNativeObjects)
{
    add("zz_selected_marker.mdl", model("zz_selected_marker"));
    add("zz_ignored_marker.mdl", "malformed unselected model");
    snapshot.view.objects = {
        {.object = scene_handle(ObjectType::waypoint, 205), .models = {0, 1}},
        {.object = scene_handle(ObjectType::waypoint, 206), .position = {7, 8, 1}, .models = {1, 1}}};
    snapshot.view.models = {{.model = "zz_ignored_marker"}, {.model = "zz_selected_marker"}};
    ASSERT_NO_FATAL_FAILURE(start());
    server::ObjectVisualSnapshot delta{snapshot.context, snapshot.view.area};
    const auto native_count = kernel::objects().object_count();
    delta.view.objects = snapshot.view.objects;
    delta.view.models = snapshot.view.models;
    const uint32_t selected = 1;
    ASSERT_TRUE(begin_nwn_visual_assets(session, kernel::resman(), delta, {&selected, 1},
        ObjectVisualRenderMode::toolset, assets, error))
        << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    EXPECT_TRUE(assets.tiles.areas.empty());
    EXPECT_TRUE(assets.tiles.tilesets.empty());
    viewer::PreviewRenderResources render{nullptr};
    scenes[0] = std::make_unique<viewer::PreviewScene>();
    const auto* retained = scenes[0].get();
    auto stale = delta;
    ++stale.context.sequence;
    EXPECT_FALSE(build_nwn_visual_scenes(session, assets, stale, render, scenes, error));
    EXPECT_EQ(scenes[0].get(), retained);
    ASSERT_TRUE(build_nwn_visual_scenes(session, assets, delta, render, scenes, error)) << error;
    EXPECT_EQ(scenes[0]->active_object, snapshot.view.objects[1].object);
    ASSERT_EQ(scenes[0]->static_models.size(), 1);
    EXPECT_EQ(glm::vec3(scenes[0]->static_model_instance(0)->root_transform[3]), snapshot.view.objects[1].position);
    EXPECT_FALSE(scenes[0]->is_area);
    EXPECT_EQ(kernel::objects().object_count(), native_count);
}

TEST(PreparedPlacedObjects, InvalidLaterRowsPreserveAllOutputSlots)
{
    viewer::PreviewRenderResources render{nullptr};
    std::string error;
    for (int invalid = 0; invalid < 4; ++invalid) {
        SCOPED_TRACE(invalid);
        std::array<viewer::PreparedAreaObject, 2> input;
        input[0].visual.owner = scene_handle(ObjectType::sound, 301);
        input[1].visual.owner = scene_handle(ObjectType::sound, 302);
        switch (invalid) {
        case 0:
            input[1].spatial.scale.x = 0;
            break;
        case 1:
            input[1].helper = 0;
            break;
        case 2:
            input[1].creature = 0;
            break;
        case 3:
            input[1].visual.owner = input[0].visual.owner;
            break;
        }
        std::array output{std::make_unique<viewer::PreviewScene>(), std::make_unique<viewer::PreviewScene>()};
        const std::array retained{output[0].get(), output[1].get()};
        EXPECT_FALSE(viewer::build_placed_object_visual_scenes(render, input, {}, {}, output, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output[0].get(), retained[0]);
        EXPECT_EQ(output[1].get(), retained[1]);
    }
}

TEST_F(NwnAreaScenes, RejectsUnpublishedStaleAndMismatchedBindingsBeforeGraphics)
{
    viewer::PreviewRenderResources render{nullptr};
    scenes[0] = std::make_unique<viewer::PreviewScene>();
    auto* retained = scenes[0].get();
    start();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(build(render));
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(build(render));
    EXPECT_NE(error.find("published"), error.npos);
    EXPECT_EQ(scenes[0].get(), retained);
    publish();
    ASSERT_FALSE(HasFatalFailure());
    for (int failure = 0; failure < 5; ++failure) {
        auto invalid = snapshot;
        if (failure == 0) { ++invalid.context.sequence; }
        if (failure == 1) { ++invalid.context.world; }
        if (failure == 2) { invalid.view.tileset = "different"; }
        if (failure == 3) { invalid.view.width = 2; }
        if (failure == 4) { invalid.view.tiles[0].orientation = 4; }
        EXPECT_FALSE(build_nwn_area_scenes(session, assets, std::span{&invalid, 1}, render, scenes, error));
        EXPECT_EQ(scenes[0].get(), retained);
    }
    ++assets.tiles.model_assets.index.scope.catalog_generation;
    EXPECT_FALSE(build(render));
    EXPECT_EQ(scenes[0].get(), retained);
}

TEST_F(NwnAreaScenes, EmptyAreaAndProceduralOverlaysNeedNoGraphicsOrNativeObjects)
{
    snapshot.view.objects.push_back({.object = scene_handle(ObjectType::waypoint, 200)});
    snapshot.view.toolset.objects.push_back({.object = 0, .visual_error = "Profile marker unavailable"});
    start();
    finish();
    publish();
    ASSERT_FALSE(HasFatalFailure());
    const auto count = kernel::objects().object_count();
    viewer::PreviewRenderResources render{nullptr};
    ASSERT_TRUE(build(render)) << error;
    ASSERT_TRUE(scenes[0]);
    const auto& scene = *scenes[0];
    EXPECT_TRUE(scene.external_object_identities);
    EXPECT_FALSE(scene.owns_root_object);
    EXPECT_EQ(scene.root_object, ObjectHandle{});
    EXPECT_EQ(scene.area_objects, (std::vector<ObjectHandle>{snapshot.view.objects[0].object}));
    EXPECT_TRUE(scene.static_models.empty());
    EXPECT_FALSE(scene.debug_shape_selection_ranges.empty());
    ASSERT_EQ(scene.source_load_events.size(), 1u);
    EXPECT_NE(scene.source_load_events[0].message.find("Profile marker unavailable"), std::string::npos);
    EXPECT_EQ(kernel::objects().object_count(), count);
    RecordProperty("native_objects_created", "0");
}

TEST_F(NwnAreaScenes, ReceivedTileRowsRefreshInPlaceWithoutNativeArea)
{
    snapshot.view.width = 2;
    snapshot.view.tiles.resize(2);
    add("zz_tile_refresh.mdl", model("zz_tile_refresh"));
    ASSERT_NO_FATAL_FAILURE(start("zz_tile_refresh"));
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    viewer::PreviewRenderResources render{nullptr};
    ASSERT_TRUE(build(render)) << error;
    auto& scene = *scenes[0];
    ASSERT_TRUE(scene.external_object_identities);
    ASSERT_FALSE(kernel::objects().valid(scene.root_object));
    const auto count = kernel::objects().object_count();
    Tileset tileset;
    tileset.tile_height = 5;
    tileset.tiles.resize(2);
    tileset.tiles[0].model = "zz_tile_refresh";
    tileset.tiles[1].model = "zz_missing_tile";
    const viewer::AreaTilePreviewSource source{snapshot.view.area, 2, 1, &tileset};
    const auto original = scene.area_tiles;
    const auto indices = scene.area_tile_model_indices;
    const auto models = scene.static_models;
    const auto unchanged_transform = scene.static_model_instance(indices[1])->root_transform;
    auto tile = original[0];
    tile.height = 2;
    tile.orientation = 1;
    const std::array rows{viewer::AreaTileRefreshRow{0, tile}};
    EXPECT_FALSE(viewer::refresh_live_area_tiles(scene, render, std::array<uint32_t, 1>{0}).ok());
    auto invalid = source;
    invalid.width = 1;
    invalid.height = 2;
    EXPECT_FALSE(viewer::refresh_area_tiles(scene, render, invalid, rows).ok());
    auto missing = original[1];
    missing.id = 1;
    const std::array mixed{rows[0], viewer::AreaTileRefreshRow{1, missing}};
    EXPECT_FALSE(viewer::refresh_area_tiles(scene, render, source, mixed).ok());
    EXPECT_EQ(scene.area_tiles, original);
    EXPECT_EQ(scene.area_tile_model_indices, indices);
    const auto changed = viewer::refresh_area_tiles(scene, render, source, rows);
    ASSERT_TRUE(changed.ok()) << changed.diagnostic;
    EXPECT_EQ(scene.area_tiles[0], tile);
    EXPECT_EQ(scene.area_tiles[1], original[1]);
    EXPECT_EQ(scene.area_tile_model_indices, indices);
    EXPECT_EQ(scene.static_models, models);
    EXPECT_EQ(scene.static_model_instance(indices[0])->root_transform[3].z, 10);
    EXPECT_EQ(scene.static_model_instance(indices[1])->root_transform, unchanged_transform);
    EXPECT_EQ(scene.static_area_model_info[indices[0]].tile_orientation, 1);
    const std::array restore{viewer::AreaTileRefreshRow{0, original[0]}};
    ASSERT_TRUE(viewer::refresh_area_tiles(scene, render, source, restore).ok());
    EXPECT_EQ(scene.area_tiles, original);
    EXPECT_EQ(scene.area_tile_model_indices, indices);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(NwnAreaScenes, ReceivedVoidTransitionsRemoveAndRestoreTileModelsAndLights)
{
    snapshot.view.width = 3;
    snapshot.view.tiles.resize(3);
    auto lit = model("zz_void_tile");
    lit.insert(lit.find("endmodelgeom"), "node light lamp\nparent root\nposition 1 2 3\ncolor 0.4 0.6 0.8\nradius 5\nendnode\n");
    add("zz_void_tile.mdl", lit);
    ASSERT_NO_FATAL_FAILURE(start("zz_void_tile"));
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    viewer::PreviewRenderResources render{nullptr};
    ASSERT_TRUE(build(render)) << error;
    auto& scene = *scenes[0];
    ASSERT_TRUE(scene.external_object_identities);
    ASSERT_EQ(scene.root_object, ObjectHandle{});
    ASSERT_EQ(scene.static_models.size(), 3u);
    ASSERT_EQ(scene.local_lights.size(), 3u);
    const auto native_count = kernel::objects().object_count();
    const auto original = scene.area_tiles;
    const auto middle_transform = scene.static_model_instance(scene.area_tile_model_indices[1])->root_transform;
    Tileset tileset;
    tileset.tile_height = 5;
    tileset.tiles.resize(1);
    tileset.tiles[0].model = "zz_void_tile";
    const viewer::AreaTilePreviewSource source{snapshot.view.area, 3, 1, &tileset};
    auto empty = original[0];
    empty.id = kAreaTileVoidId;
    const std::array erase{viewer::AreaTileRefreshRow{0, empty}, viewer::AreaTileRefreshRow{2, empty}};
    auto result = viewer::refresh_area_tiles(scene, render, source, erase);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    ASSERT_EQ(scene.static_models.size(), 1u);
    EXPECT_EQ(scene.area_tile_model_indices[0], render::kInvalidModelInstanceIndex);
    EXPECT_EQ(scene.area_tile_model_indices[2], render::kInvalidModelInstanceIndex);
    EXPECT_EQ(scene.area_tile_model_indices[1], 0u);
    EXPECT_EQ(scene.static_model_instance(0)->root_transform, middle_transform);
    ASSERT_EQ(scene.local_lights.size(), 1u);
    EXPECT_EQ(scene.local_lights[0].model_index, 0u);
    EXPECT_EQ(scene.local_lights[0].tile_x, 1);
    const std::array restore{viewer::AreaTileRefreshRow{0, original[0]}, viewer::AreaTileRefreshRow{2, original[2]}};
    result = viewer::refresh_area_tiles(scene, render, source, restore);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(scene.area_tiles, original);
    ASSERT_EQ(scene.static_models.size(), 3u);
    EXPECT_EQ(scene.area_tile_model_indices[1], 0u);
    ASSERT_EQ(scene.local_lights.size(), 3u);
    for (size_t tile = 0; tile < 3; ++tile) {
        const auto index = scene.area_tile_model_indices[tile];
        ASSERT_LT(index, scene.static_models.size());
        EXPECT_EQ(scene.static_area_model_info[index].tile_x, static_cast<int16_t>(tile));
        const auto light = std::ranges::find(scene.local_lights, index, &viewer::SceneLocalLight::model_index);
        ASSERT_NE(light, scene.local_lights.end());
        EXPECT_EQ(light->tile_x, tile);
    }
    const std::array erase_all{viewer::AreaTileRefreshRow{0, empty}, viewer::AreaTileRefreshRow{1, empty}, viewer::AreaTileRefreshRow{2, empty}};
    result = viewer::refresh_area_tiles(scene, render, source, erase_all);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_TRUE(scene.static_models.empty());
    EXPECT_TRUE(scene.local_lights.empty());
    const std::array restore_all{viewer::AreaTileRefreshRow{0, original[0]}, viewer::AreaTileRefreshRow{1, original[1]}, viewer::AreaTileRefreshRow{2, original[2]}};
    result = viewer::refresh_area_tiles(scene, render, source, restore_all);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(scene.area_tiles, original);
    EXPECT_EQ(scene.static_models.size(), 3u);
    EXPECT_EQ(scene.local_lights.size(), 3u);
    EXPECT_EQ(kernel::objects().object_count(), native_count);
}

TEST_F(NwnAreaScenes, ReceivedTileModelsPreviewAndRestoreWithoutNativeArea)
{
    snapshot.view.width = 2;
    snapshot.view.tiles.resize(2);
    add("zz_tile_preview.mdl", model("zz_tile_preview"));
    ASSERT_NO_FATAL_FAILURE(start("zz_tile_preview"));
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    viewer::PreviewRenderResources render{nullptr};
    ASSERT_TRUE(build(render)) << error;
    auto& scene = *scenes[0];
    ASSERT_TRUE(scene.external_object_identities);
    const auto count = kernel::objects().object_count();
    ASSERT_FALSE(kernel::objects().valid(scene.root_object));
    Tileset tileset;
    tileset.tile_height = 5;
    tileset.tiles.resize(1);
    tileset.tiles[0].model = "zz_tile_preview";
    const viewer::AreaTilePreviewSource source{snapshot.view.area, 2, 1, &tileset};
    const auto original_count = scene.static_models.size();
    const auto original_tiles = scene.area_tiles;
    const auto original_index = scene.area_tile_model_indices[0];
    viewer::AreaTilePreviewLease lease;
    const std::array rows{viewer::AreaTilePreviewRow{0, 0, 2, 1}};
    EXPECT_FALSE(viewer::update_area_tile_previews(scene, render, rows, lease).ok());
    const auto updated = viewer::update_area_tile_previews(scene, render, source, rows, lease);
    ASSERT_TRUE(updated.ok()) << updated.diagnostic;
    ASSERT_TRUE(lease.active);
    ASSERT_EQ(lease.preview_model_indices.size(), 1u);
    EXPECT_EQ(scene.static_models.size(), original_count + 1);
    EXPECT_EQ(scene.area_tile_model_indices[0], original_index);
    EXPECT_EQ(scene.area_tiles[0].height, original_tiles[0].height);
    EXPECT_EQ(scene.static_model_instance(lease.preview_model_indices[0])->root_transform[3].z, 10);
    auto invalid = source;
    invalid.width = 1;
    invalid.height = 2;
    EXPECT_FALSE(viewer::update_area_tile_previews(scene, render, invalid, rows, lease).ok());
    EXPECT_TRUE(lease.active);
    const auto restored = viewer::restore_area_tile_previews(scene, lease);
    ASSERT_TRUE(restored.ok()) << restored.diagnostic;
    EXPECT_FALSE(lease.active);
    EXPECT_EQ(scene.static_models.size(), original_count);
    EXPECT_EQ(scene.area_tiles[0].height, original_tiles[0].height);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(NwnAreaScenes, OffscreenMixedModelsPreserveServerOwnersTilesGroundPoseAndOptionalFallbacks)
{
    ASSERT_GT(kernel::rules().appearances.entries.size(), 6u);
    const auto original = kernel::rules().appearances.entries[6];
    auto restore = scope_exit([&] { kernel::rules().appearances.entries[6] = original; });
    auto& appearance = kernel::rules().appearances.entries[6];
    appearance.model_type = AppearanceModelType::simple;
    appearance.model = Resref{"zz_scene_rig"};
    appearance.label = "Prepared scene fixture";
    add("zz_scene_model.mdl", mesh("zz_scene_model"));
    add("zz_scene_rig.mdl", mesh("zz_scene_rig"));
    snapshot.view.objects = {
        {.object = scene_handle(ObjectType::door, 201), .position = {2, 3, 0}, .models = {0, 1}},
        {.object = scene_handle(ObjectType::item, 202), .position = {3, 4, 2}, .models = {1, 1}, .ground_rotation = 1},
        {.object = scene_handle(ObjectType::creature, 203), .position = {5, 6, 1}, .models = {2, 0}, .appearance = 6},
        {.object = scene_handle(ObjectType::waypoint, 204), .position = {8, 9, 0}, .models = {2, 1}},
    };
    snapshot.view.models = {{.model = "zz_scene_model"}, {.model = "zz_scene_model", .kind = ObjectVisualModelKind::item_model}, {.model = "zz_missing_waypoint"}};
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "Offscreen graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto cleanup = scope_exit([&] { scenes[0].reset(); });
    start("zz_scene_model");
    finish();
    publish();
    ASSERT_FALSE(HasFatalFailure());
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(build(*device.preview_resources())) << error;
    ASSERT_TRUE(scenes[0]);
    auto& scene = *scenes[0];
    ASSERT_EQ(scene.static_models.size(), 4u);
    EXPECT_EQ(scene.area_tile_model_indices, (std::vector<uint32_t>{0}));
    EXPECT_EQ(scene.static_area_model_info[0].kind, ObjectType::tile);
    EXPECT_FALSE(scene.static_model_instance(0)->animation.enabled);
    EXPECT_EQ(scene.static_model_instance(0)->root_transform[3], glm::vec4(5, 5, 0, 1));
    EXPECT_EQ(scene.static_area_model_info[1].object, snapshot.view.objects[0].object);
    EXPECT_EQ(scene.static_model_instance(1)->root_transform[3], glm::vec4(2, 3, 0, 1));
    EXPECT_EQ(scene.static_area_model_info[2].object, snapshot.view.objects[1].object);
    EXPECT_EQ(scene.static_area_model_info[2].item_ground_rotation, 1);
    EXPECT_NEAR(scene.static_model_instance(2)->current_bounds.min.z, 2.0f, 0.0001f);
    EXPECT_EQ(scene.static_area_model_info[3].object, snapshot.view.objects[2].object);
    EXPECT_EQ(scene.area_render_scene->stats().selectable_object_record_count, 3u);
    ASSERT_EQ(scene.debug_shape_selection_ranges.size(), 1u);
    EXPECT_EQ(scene.debug_shape_selection_ranges[0].object, snapshot.view.objects[3].object);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(kernel::objects().valid(snapshot.view.objects[0].object));
    const viewer::ViewerRay ray{.origin = {2.25f, 3.25f, 5}, .direction = {0, 0, -1}};
    const auto selected = viewer::select_area_object(ray, *scene.area_render_scene, scene);
    EXPECT_EQ(selected.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(selected.object, snapshot.view.objects[0].object);
    RecordProperty("render_models", "4");
    RecordProperty("native_objects_created", "0");
}

TEST(PreparedAreaOverlays, PolygonTranslationAndUndoPreserveSceneAndPickingWithoutGraphics)
{
    viewer::PreviewScene scene;
    scene.owns_root_object = false;
    scene.external_object_identities = true;
    const auto owner = scene_handle(ObjectType::trigger, 500);
    const std::array points{glm::vec3{0, 0, 0}, glm::vec3{2, 0, 0}, glm::vec3{0, 2, 0}};
    ObjectSpatialState pose;
    pose.owner = owner;
    pose.position = {4, 5, 2};
    pose.orientation = {0, 1, 0};
    pose.scale = {2, 3, 1};
    viewer::PreparedObjectOverlay overlay{.object = owner, .position = pose.position, .points = points, .highlight_height = 2};
    ASSERT_TRUE(build_area_object_world_transform({pose.position, pose.orientation, pose.scale}, overlay.placement));
    std::string error;
    ASSERT_TRUE(viewer::build_object_overlays({&overlay, 1}, scene, error)) << error;
    const auto vertices = scene.debug_shape_vertices;
    const auto selection = scene.debug_shape_selection_points;
    const auto ranges = scene.debug_shape_selection_ranges;
    const auto indices = scene.debug_shape_indices;
    ASSERT_FALSE(vertices.empty());
    ASSERT_FALSE(selection.empty());
    const glm::vec3 movement{3, -4, 2};
    for (const bool undo : {false, true}) {
        auto moved = pose;
        const auto delta = undo ? glm::vec3{0} : movement;
        moved.position += delta;
        const auto result = viewer::update_area_object_spatial_states(scene, std::span{&moved, 1});
        EXPECT_EQ(result.rejected_input_count, 0u);
        EXPECT_EQ(scene.debug_shape_indices, indices);
        ASSERT_EQ(scene.debug_shape_vertices.size(), vertices.size());
        for (size_t i = 0; i < vertices.size(); ++i) {
            EXPECT_LT(glm::length(scene.debug_shape_vertices[i].position - vertices[i].position - delta), 0.00001f);
        }
        for (size_t i = 0; i < selection.size(); ++i) {
            EXPECT_LT(glm::length(scene.debug_shape_selection_points[i] - selection[i] - delta), 0.00001f);
        }
        for (size_t i = 0; i < ranges.size(); ++i) {
            EXPECT_EQ(scene.debug_shape_selection_ranges[i].bounds.min, ranges[i].bounds.min + delta);
            EXPECT_EQ(scene.debug_shape_selection_ranges[i].bounds.max, ranges[i].bounds.max + delta);
            EXPECT_FLOAT_EQ(scene.debug_shape_selection_ranges[i].plane_z, ranges[i].plane_z + delta.z);
        }
    }
}

TEST(BrowserAreaChanges, PackedModelOffsetsDoNotInvalidateUnchangedObjects)
{
    auto before = view_test::area();
    before.view.objects = {{.object = scene_handle(ObjectType::door, 1), .models = {0, 1}},
        {.object = scene_handle(ObjectType::door, 2), .models = {1, 1}}};
    before.view.models = {{.model = "first"}, {.model = "second"}};
    auto after = before;
    ++after.context.sequence;
    after.view.models.insert(after.view.models.begin() + 1, {.model = "additional"});
    after.view.objects[0].models.count = 2;
    after.view.objects[1].models.first = 2;
    BrowserAreaChanges changes;
    std::string error;
    ASSERT_TRUE(compare_browser_area_views({&before, 1}, {&after, 1}, {&changes, 1}, error)) << error;
    EXPECT_FALSE(changes.structural);
    EXPECT_EQ(changes.objects, (std::vector<BrowserAreaObjectChange>{{0, false, true}}));
    after = before;
    ++after.context.sequence;
    after.view.objects[1].position.x = 3;
    ASSERT_TRUE(compare_browser_area_views({&before, 1}, {&after, 1}, {&changes, 1}, error)) << error;
    EXPECT_EQ(changes.objects, (std::vector<BrowserAreaObjectChange>{{1, true, false}}));
    ASSERT_TRUE(compare_browser_area_views({&before, 1}, {&before, 1}, {&changes, 1}, error)) << error;
    EXPECT_TRUE(changes.objects.empty());
}

TEST(BrowserAreaChanges, SoundAndPolygonPayloadsAreVisualChanges)
{
    auto before = view_test::area();
    before.view.objects = {{.object = scene_handle(ObjectType::sound, 1)}, {.object = scene_handle(ObjectType::trigger, 2)}};
    before.view.toolset.objects = {{.object = 0, .sound = 0}, {.object = 1, .points = {0, 3}}};
    before.view.toolset.sounds = {{.distance_min = 1, .distance_max = 10, .positional = true}};
    before.view.toolset.points = {{0, 0, 0}, {2, 0, 0}, {0, 2, 0}};
    auto after = before;
    ++after.context.sequence;
    after.view.toolset.sounds[0].random_position = true;
    after.view.toolset.points[1].x = 4;
    BrowserAreaChanges changes;
    std::string error;
    ASSERT_TRUE(compare_browser_area_views({&before, 1}, {&after, 1}, {&changes, 1}, error)) << error;
    EXPECT_EQ(changes.objects, (std::vector<BrowserAreaObjectChange>{{0, false, true}, {1, false, true}}));
}

TEST(BrowserAreaChanges, WeatherAndColorEditsKeepGeometryAndDayNightChangesRequireReplacement)
{
    const auto before = view_test::area();
    auto after = before;
    ++after.context.sequence;
    auto& weather = after.view.weather;
    weather.color_sun_ambient = 0x010203;
    weather.color_sun_diffuse = 0x040506;
    weather.color_sun_fog = 0x070809;
    weather.color_moon_ambient = 0x101112;
    weather.color_moon_diffuse = 0x131415;
    weather.color_moon_fog = 0x161718;
    weather.chance_snow = 70;
    weather.chance_rain = 25;
    weather.chance_lightning = 10;
    weather.wind_power = 2;
    weather.sun_shadows = !weather.sun_shadows;
    weather.moon_shadows = !weather.moon_shadows;
    BrowserAreaChanges changes;
    std::string error;
    ASSERT_TRUE(compare_browser_area_views({&before, 1}, {&after, 1}, {&changes, 1}, error)) << error;
    EXPECT_FALSE(changes.structural);
    EXPECT_TRUE(changes.objects.empty());
    weather.is_night = !weather.is_night;
    ASSERT_TRUE(compare_browser_area_views({&before, 1}, {&after, 1}, {&changes, 1}, error)) << error;
    EXPECT_TRUE(changes.structural);
}

TEST(BrowserAreaChanges, StructuralChangesAndInvalidBatchesRemainDistinct)
{
    const auto before = view_test::area();
    auto after = before;
    ++after.context.sequence;
    after.view.objects.push_back({.object = scene_handle(ObjectType::waypoint, 3)});
    BrowserAreaChanges changes;
    std::string error;
    ASSERT_TRUE(compare_browser_area_views({&before, 1}, {&after, 1}, {&changes, 1}, error)) << error;
    EXPECT_TRUE(changes.structural);
    EXPECT_TRUE(changes.objects.empty());
    for (int mode = 0; mode < 3; ++mode) {
        std::array old{before, before}, next{after, after};
        if (mode == 0) { next[1].view.objects[0].models.count = 1; }
        if (mode == 1) { next[1].context.world++; }
        if (mode == 2) { next[1].context.sequence = before.context.sequence - 1; }
        const std::array sentinel{BrowserAreaChanges{true, {{9, true, true}}}, BrowserAreaChanges{false, {{10, false, true}}}};
        auto output = sentinel;
        EXPECT_FALSE(compare_browser_area_views(old, next, output, error));
        EXPECT_EQ(output, sentinel);
    }
}

TEST(PreparedAreaOverlays, MatchNativeGeometryAfterNativeOwnersAreDestroyed)
{
    auto& objects = kernel::objects();
    auto* trigger = objects.make<Trigger>();
    auto* encounter = objects.make<Encounter>();
    auto* sound = objects.make<Sound>();
    auto* store = objects.make<Store>();
    auto* waypoint = objects.make<Waypoint>();
    ASSERT_TRUE(trigger && encounter && sound && store && waypoint);
    const std::array owners{trigger->handle(), encounter->handle(), sound->handle(), store->handle(), waypoint->handle()};
    auto cleanup = scope_exit([&] { for (auto object : owners) { if (objects.valid(object)) { objects.destroy(object); } } });
    const std::vector<glm::vec3> points{{0, 0, 0}, {2, 0, 0}, {2, 2, 0}, {0, 2, 0}};
    for (auto object : {owners[0], owners[1]}) {
        objects.components().get_or_create_geometry(object)->points = points;
    }
    objects.components().get_or_create_geometry(owners[0])->highlight_height = 2;
    ObjectSoundDisplay visual{.distance_min = 1, .distance_max = 3, .positional = true};
    viewer::PreviewScene native, prepared;
    native.owns_root_object = prepared.owns_root_object = false;
    prepared.external_object_identities = true;
    ASSERT_TRUE(viewer::append_trigger_debug_geometry(native, *trigger));
    ASSERT_TRUE(viewer::append_encounter_debug_geometry(native, *encounter));
    ASSERT_TRUE(viewer::append_sound_debug_geometry(native, *sound, &visual, false));
    ASSERT_TRUE(viewer::append_store_debug_geometry(native, *store));
    ASSERT_TRUE(viewer::append_waypoint_debug_geometry(native, *waypoint));
    const std::array rows{
        viewer::PreparedObjectOverlay{.object = owners[0], .points = points, .highlight_height = 2},
        viewer::PreparedObjectOverlay{.object = owners[1], .points = points},
        viewer::PreparedObjectOverlay{.object = owners[2], .sound = std::span{&visual, 1}},
        viewer::PreparedObjectOverlay{.object = owners[3]}, viewer::PreparedObjectOverlay{.object = owners[4]}};
    for (auto object : owners) {
        objects.destroy(object);
    }
    std::string error;
    ASSERT_TRUE(viewer::build_object_overlays(rows, prepared, error)) << error;
    EXPECT_EQ(prepared.debug_shape_indices, native.debug_shape_indices);
    ASSERT_EQ(prepared.debug_shape_vertices.size(), native.debug_shape_vertices.size());
    for (size_t i = 0; i < prepared.debug_shape_vertices.size(); ++i) {
        EXPECT_EQ(prepared.debug_shape_vertices[i].position, native.debug_shape_vertices[i].position);
        EXPECT_EQ(prepared.debug_shape_vertices[i].color, native.debug_shape_vertices[i].color);
    }
    EXPECT_EQ(prepared.sound_debug_dot_instances.size(), native.sound_debug_dot_instances.size());
    EXPECT_EQ(prepared.debug_shape_selection_ranges.size(), native.debug_shape_selection_ranges.size());
    const auto before = prepared.debug_shape_indices;
    auto invalid = rows;
    invalid[1].object = invalid[0].object;
    EXPECT_FALSE(viewer::build_object_overlays(invalid, prepared, error));
    EXPECT_EQ(prepared.debug_shape_indices, before);
    invalid = rows;
    invalid[0].placement[0][0] = INFINITY;
    EXPECT_FALSE(viewer::build_object_overlays(invalid, prepared, error));
    EXPECT_EQ(prepared.debug_shape_indices, before);
    EXPECT_FALSE(native.valid_object_identity(owners[0]));
    EXPECT_TRUE(prepared.valid_object_identity(owners[0]));
}

TEST(PreparedAreaOverlays, CollidingNativeHandlesDoNotSupplySpatialRowsOrOwnership)
{
    auto& objects = kernel::objects();
    auto* store = objects.make<Store>();
    ASSERT_NE(store, nullptr);
    const auto owner = store->handle();
    auto cleanup = scope_exit([&] { if (objects.valid(owner)) { objects.destroy(owner); } });
    ASSERT_TRUE(objects.components().set_position(owner, {1, 2, 3}));
    {
        viewer::PreviewScene scene;
        scene.external_object_identities = true;
        scene.root_object = owner; // Even a colliding root is never native ownership.
        const viewer::PreparedObjectOverlay row{.object = owner, .position = {50, 60, 70}};
        std::string error;
        ASSERT_TRUE(viewer::build_object_overlays(std::span{&row, 1}, scene, error)) << error;
        ASSERT_EQ(scene.debug_shape_object_ranges.size(), 1u);
        EXPECT_EQ(scene.debug_shape_object_ranges[0].root_position, glm::vec3(50, 60, 70));
        EXPECT_EQ(objects.components().find_spatial(owner)->position, glm::vec3(1, 2, 3));
    }
    EXPECT_TRUE(objects.valid(owner));
}

TEST(PreparedAreaScenes, InvalidLaterAreaPreservesEveryOutputWithoutGraphics)
{
    viewer::PreviewRenderResources render{nullptr};
    const AreaTile tile{};
    const uint32_t absent = UINT32_MAX;
    viewer::PreparedAreaVisual valid{.width = 1, .height = 1, .tile_height = 5, .tiles = std::span{&tile, 1}, .tile_models = std::span{&absent, 1}};
    std::array input{valid, valid};
    std::array<std::unique_ptr<viewer::PreviewScene>, 2> output;
    output[0] = std::make_unique<viewer::PreviewScene>();
    output[1] = std::make_unique<viewer::PreviewScene>();
    const std::array retained{output[0].get(), output[1].get()};
    std::string error;
    for (int failure = 0; failure < 6; ++failure) {
        input[1] = valid;
        uint32_t wrong = 0;
        if (failure == 0) { input[1].width = 2; }
        if (failure == 1) { input[1].tile_height = INFINITY; }
        if (failure == 2) { input[1].tile_models = {}; }
        if (failure == 3) { input[1].tile_models = std::span{&wrong, 1}; }
        if (failure == 4) { input[1].flags = static_cast<AreaFlags>(UINT32_MAX); }
        if (failure == 5) { input[1].weather.fog_clip_distance = INFINITY; }
        EXPECT_FALSE(viewer::build_area_visual_scenes(render, input, output, error));
        EXPECT_EQ(output[0].get(), retained[0]);
        EXPECT_EQ(output[1].get(), retained[1]);
    }
    input[1] = valid;
    EXPECT_TRUE(viewer::build_area_visual_scenes(render, input, output, error)) << error;
    EXPECT_NE(output[0].get(), retained[0]);
    EXPECT_NE(output[1].get(), retained[1]);
}

TEST(PreparedAreaOverlays, CpuSpawnMarkersUseTheSuppliedSourceAndScale)
{
    const ObjectSpawnPoint spawn{{2, 4, 1}, 0};
    viewer::PreparedObjectOverlay row{.object = scene_handle(ObjectType::encounter, 901),
        .spawns = std::span{&spawn, 1},
        .spawn_model = "test_mtr_material",
        .spawn_scale = 2};
    viewer::PreviewScene output;
    output.owns_root_object = false;
    output.external_object_identities = true;
    std::string error;
    ASSERT_TRUE(viewer::build_object_overlays(std::span{&row, 1}, output, error)) << error;
    ASSERT_GE(output.debug_shape_vertices.size(), 3u);
    EXPECT_EQ(output.debug_shape_vertices[0].position, glm::vec3(2, 4, 1));
    EXPECT_EQ(output.debug_shape_vertices[1].position, glm::vec3(4, 4, 1));
    EXPECT_EQ(output.debug_shape_vertices[2].position, glm::vec3(2, 6, 1));
    ASSERT_EQ(output.debug_shape_selection_ranges.size(), 1u);
    EXPECT_EQ(output.debug_shape_selection_ranges[0].object, row.object);
    EXPECT_EQ(output.debug_shape_selection_ranges[0].subindex, 0u);
    const auto before = output.debug_shape_indices;
    row.spawn_scale = 0;
    EXPECT_FALSE(viewer::build_object_overlays(std::span{&row, 1}, output, error));
    EXPECT_EQ(output.debug_shape_indices, before);
}

} // namespace

namespace {
class BrowserAreaPresentations : public NwnAreaScenes {
protected:
    BrowserViews views;
    BrowserAreaLoading loading;
    BrowserAreaPresentation presentation;
    viewer::PreviewRenderResources render{nullptr};
    viewer::ViewerSession viewport{render};
    uint64_t now = 100, request = 0;
    uint32_t resource = 0;

    void TearDown() override
    {
        viewport.clear();
        presentation = {};
        loading = {};
        NwnAreaScenes::TearDown();
    }
    template <typename T>
    void receive(const T& message)
    {
        std::string bytes;
        if constexpr (std::is_same_v<T, BrowserMessage>) {
            ASSERT_TRUE(encode_browser_messages(std::span{&message, 1}, std::span{&bytes, 1}));
        } else if constexpr (std::is_same_v<T, ViewInterestMessage>) {
            ASSERT_TRUE(encode_view_interests(std::span{&message, 1}, std::span{&bytes, 1}, error));
        } else {
            ASSERT_TRUE(encode_view_transfers(std::span{&message, 1}, std::span{&bytes, 1}, error));
        }
        const std::string_view input = bytes;
        ASSERT_TRUE(receive_browser_view_messages(views, std::span{&input, 1}, now, error)) << error;
    }
    std::vector<std::string> drain()
    {
        std::array<std::string, 4> output;
        EXPECT_TRUE(next_browser_view_messages(views, output, now, error)) << error;
        std::vector<std::string> result;
        for (auto& value : output) {
            if (!value.empty()) { result.push_back(std::move(value)); }
        }
        return result;
    }
    void prepare(uint32_t interest_revision = 0, std::string_view tile_model = "")
    {
        resource = add("selected.caf.json", "authored document is not acquired");
        start(tile_model);
        finish();
        publish();
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_TRUE(enable_browser_views(session, views, now, error));
        ASSERT_EQ(drain().size(), 1u);
        receive(BrowserMessage{.kind = BrowserMessageKind::view_capabilities, .world = 7, .generation = 1, .request = views.discovery_request, .capabilities = 29, .interest_revision = interest_revision});
    }
    void download(const ViewInterestMessage& accepted, const ViewSnapshot& source)
    {
        receive(accepted);
        ViewSendState sender;
        ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error)) << error;
        receive(sender.begin);
        while (sender.phase == ViewTransferPhase::active) {
            const auto messages = drain();
            ASSERT_EQ(messages.size(), 1u);
            const std::string_view bytes = messages[0];
            ViewTransferMessage pull, reply;
            ASSERT_TRUE(decode_view_transfers(std::span{&bytes, 1}, std::span{&pull, 1}, error));
            ViewTransferStatus status;
            ASSERT_TRUE(handle_view_requests(std::span{&sender, 1}, std::span{&pull, 1}, std::span{&reply, 1}, std::span{&status, 1}, now));
            if (reply.op != ViewTransferOp::none) { receive(reply); }
            ++now;
        }
        ASSERT_FALSE(HasFatalFailure());
    }
    ViewInterestMessage area(uint64_t subscription = 11, bool spatial_updates = false)
    {
        EXPECT_TRUE(open_browser_area(session, views, resource, true, now, request, error, spatial_updates)) << error;
        EXPECT_EQ(drain().size(), 1u);
        snapshot.context.subscription = subscription;
        for (auto& row : assets.areas) {
            row.context = snapshot.context;
        }
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::area, snapshot.context}, request, snapshot.view.area, true};
        accepted.spatial_updates = spatial_updates;
        download(accepted, snapshot);
        return accepted;
    }
    void applied(const ViewInterestMessage& accepted)
    {
        auto reply = accepted;
        reply.op = ViewInterestOp::applied;
        receive(reply);
        (void)drain();
    }
    ViewInterestMessage inspection(uint64_t subscription = 12, std::string text = "Remote area")
    {
        const ObjectInspectionSelection selected{snapshot.view.area};
        EXPECT_TRUE(open_browser_inspections(session, views, presentation.area_request,
            std::span{&selected, 1}, now, request, error))
            << error;
        EXPECT_EQ(drain().size(), 1u);
        const ViewContext context{7, subscription, 1};
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::inspections, context}, request, snapshot.view.area};
        download(accepted, InspectionViewSnapshot{context, snapshot.view.area, {{selected, {{"Identity", "Name", std::move(text)}}}}});
        return accepted;
    }
    ViewInterestMessage information(uint64_t subscription)
    {
        views.capabilities |= 256 | 512;
        EXPECT_TRUE(open_browser_information(session, views, now, request, error)) << error;
        EXPECT_EQ(drain().size(), 1u);
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::propset_manifest, {7, subscription, 1}}, request};
        accepted.propset_generation = 9;
        PropsetManifestView source{accepted.key.context,
            {7, 9, {{"demo.State", ObjectType::creature, {{"rank", smalls::PropsetPrimitive::integer, smalls::PropsetFieldShape::scalar, 1, 1, {{PropsetTypeKind::primitive, "int"}}}}}},
                {{"progression", {{1, 1, smalls::PropsetClient::shared}}, 3}}}};
        download(accepted, source);
        EXPECT_TRUE(install_browser_views(views, {&request, 1}, now, error)) << error;
        applied(accepted);
        return accepted;
    }
    ViewInterestMessage sheets(uint64_t subscription = 12)
    {
        const auto owner = snapshot.view.objects.front().object;
        const std::array selected{ObjectInspectionSelection{owner},
            ObjectInspectionSelection{owner, ObjectInspectionSurface::creature_sheet},
            ObjectInspectionSelection{owner, ObjectInspectionSurface::creature_sheet, LanguageID::french}};
        EXPECT_TRUE(open_browser_inspections(session, views, presentation.area_request, selected, now, request, error)) << error;
        EXPECT_EQ(drain().size(), 1);
        const ViewContext context{7, subscription, 1};
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::inspections, context}, request, snapshot.view.area};
        InspectionViewSnapshot source{context, snapshot.view.area};
        for (size_t i = 0; i < selected.size(); ++i) {
            source.views.push_back({selected[i], {{"Identity", "Name", "Selection " + std::to_string(i)}}});
        }
        download(accepted, source);
        return accepted;
    }
    ViewInterestMessage classes(uint64_t metadata, uint64_t subscription, bool receive_rows = true)
    {
        const std::array selected{NamedInspectionSelection{scene_handle(ObjectType::creature, 500), "progression", 2},
            NamedInspectionSelection{scene_handle(ObjectType::creature, 501), "progression", 2}};
        EXPECT_TRUE(open_browser_presentations(session, views, presentation.area_request, metadata, selected, now, request, error)) << error;
        const auto outgoing = drain();
        EXPECT_EQ(outgoing.size(), 1u);
        if (outgoing.empty()) { return {}; }
        const std::string_view bytes = outgoing[0];
        ViewInterestMessage accepted;
        EXPECT_TRUE(decode_view_interests({&bytes, 1}, {&accepted, 1}, error)) << error;
        accepted.op = ViewInterestOp::accepted;
        accepted.key.context = {7, subscription, 1};
        accepted.source_sequence = 0;
        accepted.information.clear();
        InspectionViewSnapshot source{accepted.key.context, snapshot.view.area, {}, 9, accepted.manifest_subscription,
            {{selected[0], {{"Progression", "Scholar <A>", "seventh"}}}, {selected[1], {{"Progression", "Mage", "third"}}}}};
        if (receive_rows) { download(accepted, source); }
        return accepted;
    }
    ViewInterestMessage lists(uint64_t subscription = 13, bool receive_page = true)
    {
        auto source = view_test::lists();
        source.scope = snapshot.view.area;
        source.context = {7, subscription, 1};
        const auto& selected = source.pages[0].selection;
        EXPECT_TRUE(open_browser_lists(session, views, presentation.area_request, std::span{&selected, 1}, now, request, error)) << error;
        EXPECT_EQ(drain().size(), 1u);
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::lists, source.context}, request, source.scope};
        if (receive_page) { download(accepted, source); }
        return accepted;
    }
    void install_area(const ViewInterestMessage& accepted)
    {
        ASSERT_TRUE(install_browser_area_presentation(session, views, accepted.request, assets, viewport, presentation, now, error)) << error;
        applied(accepted);
    }
    void prepare_loading(std::string_view document = "This authored document must not be acquired or parsed",
        std::string_view tile_model = "")
    {
        resource = add("selected.caf.json", document);
        add(snapshot.view.tileset + ".set", "[GENERAL]\nTransition=5\n[TILES]\nCount=1\n[TILE0]\nModel=" + std::string{tile_model} + "\n");
        mount();
        kernel::resman().unfreeze();
        ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
        kernel::resman().build_registry();
    }
    ViewInterestMessage load_receipt(uint64_t subscription = 11, bool receive_data = true, uint32_t interest_revision = 0)
    {
        EXPECT_TRUE(begin_browser_area_loading(session, views, resource, true, now, loading, error)) << error;
        if (!views.discovered) {
            EXPECT_EQ(drain().size(), 1);
            receive(BrowserMessage{.kind = BrowserMessageKind::view_capabilities, .world = 7, .generation = 1, .request = views.discovery_request, .capabilities = 29, .interest_revision = interest_revision});
        }
        EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, now), BrowserAreaLoadingPhase::loading);
        EXPECT_NE(loading.request, 0);
        const auto outgoing = drain();
        EXPECT_EQ(outgoing.size(), 1);
        if (outgoing.empty()) { return {}; }
        const std::string_view bytes = outgoing[0];
        BrowserMessage open;
        EXPECT_TRUE(decode_browser_messages({&bytes, 1}, {&open, 1}));
        EXPECT_EQ(open.kind, BrowserMessageKind::area_open);
        EXPECT_EQ(open.resource, resource);
        EXPECT_EQ(open.spatial_updates, views.interest_revision >= view_interest_version);
        request = loading.request;
        snapshot.context.subscription = subscription;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::area, snapshot.context}, loading.request, snapshot.view.area, true};
        accepted.spatial_updates = open.spatial_updates;
        accepted.tile_updates = open.tile_updates;
        accepted.membership_updates = open.membership_updates;
        if (receive_data) { download(accepted, snapshot); }
        return accepted;
    }
    void finish_loading()
    {
        for (size_t step = 0; step < 1000; ++step) {
            const auto phase = advance_browser_area_loading(session, views, loading, viewport, presentation, ++now);
            ASSERT_NE(phase, BrowserAreaLoadingPhase::failed) << loading.diagnostic;
            ASSERT_NE(phase, BrowserAreaLoadingPhase::reset_required) << loading.diagnostic;
            if (phase == BrowserAreaLoadingPhase::installed) { return; }
            ASSERT_EQ(phase, BrowserAreaLoadingPhase::loading);
            if (!session.queued.empty()) { exchange(); }
            if (HasFatalFailure()) { return; }
        }
        FAIL() << "Area loading did not finish";
    }
    bool ui_bindings(std::string_view source, std::vector<WorkbenchInformationBinding>& output)
    {
        static size_t serial = 0;
        const auto module = "workbench_bindings_test.case" + std::to_string(++serial);
        EXPECT_NE(kernel::runtime().load_module_from_source(module, source), nullptr);
        return load_workbench_information_bindings(kernel::runtime(), module, output, error);
    }
    void prepare_members()
    {
        prepare();
        ASSERT_TRUE(build(render)) << error;
        // This headless request test supplies prepared membership only. Creature
        // model construction requires an initialized graphics RenderService.
        snapshot.view.objects = {{.object = scene_handle(ObjectType::creature, 500), .appearance = 6},
            {.object = scene_handle(ObjectType::creature, 501), .appearance = 6}};
        for (const auto& row : snapshot.view.objects) {
            scenes[0]->area_objects.push_back(row.object);
        }
        const auto accepted = area();
        ASSERT_TRUE(viewport.install_prepared_area(scenes[0], "selected.caf.json"));
        presentation = {.area_request = accepted.request, .context = accepted.key.context, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = snapshot.view.area};
        ASSERT_TRUE(install_browser_views(views, {&request, 1}, now, error)) << error;
        applied(accepted);
    }
};
}

TEST_F(BrowserAreaPresentations, TileGesturesRequireCurrentDisplayedAreaAndMetadataWithoutNativeObjects)
{
    snapshot.tile_generation = 19;
    snapshot.tile_fields = {{"demo.Terrain", "elevation", {0, 10}}};
    prepare();
    ASSERT_FALSE(HasFatalFailure());
    install_area(area());
    ASSERT_FALSE(HasFatalFailure());
    const auto original = capture_browser_area_selection(session, views, viewport, presentation,
        "selected.caf.json", snapshot.view.area);
    ASSERT_TRUE(original);
    const auto count = kernel::objects().object_count();
    ASSERT_FALSE(kernel::objects().valid(snapshot.view.area));
    for (int mode = 0; mode < 16; ++mode) {
        SCOPED_TRACE(mode);
        auto lease = original;
        BrowserAuthoring authoring;
        authoring.world = snapshot.context.world;
        authoring.generation = snapshot.tile_generation;
        authoring.phase = BrowserAuthoringPhase::ready;
        authoring.tile_edit = BrowserTileEdit{presentation.scene_generation, 0,
            {{snapshot.view.area, snapshot.view.width, snapshot.view.height, Resref{snapshot.view.tileset}}},
            {{{snapshot.view.area, 0, 1}, 0, 1}}};
        std::string_view path = "selected.caf.json";
        switch (mode) {
        case 1:
            lease.reset();
            break;
        case 2:
            ++lease->context.sequence;
            break;
        case 3:
            ++lease->catalog_generation;
            break;
        case 4:
            ++lease->service_generation;
            break;
        case 5:
            ++lease->scene_generation;
            break;
        case 6:
            lease->session_directory /= "old";
            break;
        case 7:
            ++lease->resource;
            break;
        case 8:
            path = "another.caf.json";
            break;
        case 9:
            ++authoring.tile_edit->grids[0].width;
            break;
        case 10:
            authoring.tile_edit->grids[0].tileset = Resref{"different"};
            break;
        case 11:
            authoring.tile_edit->rows[0].target.field = 2;
            break;
        case 12:
            authoring.tile_edit->rows[0].desired = 11;
            break;
        case 13:
            ++authoring.generation;
            break;
        case 14:
            authoring.phase = BrowserAuthoringPhase::disabled;
            authoring.generation = 0;
            break;
        case 15:
            authoring.phase = BrowserAuthoringPhase::failed;
            break;
        }
        ASSERT_TRUE(advance_browser_area_tile_edits(session, views, viewport, presentation, path,
            lease, authoring, now, error))
            << error;
        if (mode == 0) {
            ASSERT_TRUE(authoring.capture);
            EXPECT_EQ(authoring.capture->generation, 19u);
            EXPECT_EQ(authoring.phase, BrowserAuthoringPhase::capturing);
        } else if (mode == 14) {
            EXPECT_EQ(authoring.generation, 19u);
            EXPECT_EQ(authoring.phase, BrowserAuthoringPhase::discovering);
            EXPECT_TRUE(authoring.tile_edit);
            EXPECT_FALSE(authoring.outgoing.empty());
        } else {
            EXPECT_FALSE(lease);
            EXPECT_FALSE(authoring.tile_edit);
            EXPECT_FALSE(authoring.capture);
            EXPECT_TRUE(authoring.outgoing.empty());
        }
        EXPECT_EQ(kernel::objects().object_count(), count);
    }
}

TEST_F(BrowserAreaPresentations, SpatialPreviewAndRollbackPreserveServerSnapshotWithoutNativeObjects)
{
    const auto door = scene_handle(ObjectType::door, 9010);
    const auto waypoint = scene_handle(ObjectType::waypoint, 9011);
    const auto encounter = scene_handle(ObjectType::encounter, 9012);
    add("zz_move_preview.mdl", model("zz_move_preview"));
    snapshot.view.objects = {
        {.object = door, .position = {2, 3, 0}, .models = {0, 1}},
        {.object = waypoint, .position = {4, 5, 0}, .models = {1, 0}},
        {.object = encounter, .position = {6, 7, 0}, .models = {1, 0}},
    };
    snapshot.view.models = {{.model = "zz_move_preview"}};
    snapshot.view.toolset.objects = {{.object = 2, .points = {0, 3}, .spawns = {0, 1}}};
    snapshot.view.toolset.points = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    snapshot.view.toolset.spawns = {{{7, 8, 0}, 0.5f}};
    prepare();
    ASSERT_FALSE(HasFatalFailure());
    install_area(area());
    ASSERT_FALSE(HasFatalFailure());
    const auto count = kernel::objects().object_count();
    ASSERT_FALSE(kernel::objects().valid(door));
    ASSERT_FALSE(kernel::objects().valid(waypoint));
    const auto lease = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", door);
    ASSERT_TRUE(lease);
    auto* scene = viewport.scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_EQ(scene->static_models.size(), 1u);
    const auto transform = scene->static_model_instance(0)->root_transform;
    const auto vertices = scene->debug_shape_vertices;
    ASSERT_FALSE(vertices.empty());
    std::array<ObjectSpatialState, 3> original;
    for (size_t i = 0; i < original.size(); ++i) {
        const auto& source = snapshot.view.objects[i];
        original[i].owner = source.object;
        original[i].area = snapshot.view.area.id;
        original[i].position = source.position;
        original[i].orientation = source.orientation;
        original[i].scale = source.scale;
    }
    auto moved = original;
    const glm::vec3 delta{8, 4, 2};
    for (auto& row : moved) {
        row.position += delta;
    }
    const auto result = viewport.update_area_object_spatial_states(moved);
    EXPECT_EQ(result.input_count, 3u);
    EXPECT_EQ(result.rejected_input_count, 0u);
    EXPECT_GT(result.render_model_root_count, 0u);
    EXPECT_GT(result.debug_shape_vertex_count, 0u);
    EXPECT_NE(scene->static_model_instance(0)->root_transform, transform);
    ASSERT_EQ(scene->debug_shape_vertices.size(), vertices.size());
    for (size_t i = 0; i < vertices.size(); ++i) {
        EXPECT_EQ(scene->debug_shape_vertices[i].position, vertices[i].position + delta);
    }
    EXPECT_TRUE(browser_area_selection_current(session, views, viewport, presentation, "selected.caf.json", *lease));
    const auto restored = viewport.update_area_object_spatial_states(original);
    EXPECT_EQ(restored.rejected_input_count, 0u);
    EXPECT_EQ(scene->static_model_instance(0)->root_transform, transform);
    for (size_t i = 0; i < vertices.size(); ++i) {
        EXPECT_LT(glm::length(scene->debug_shape_vertices[i].position - vertices[i].position), 0.00001f);
    }
    const auto row = std::ranges::find(views.rows, presentation.area_request, &BrowserView::request);
    ASSERT_NE(row, views.rows.end());
    const auto* received = std::get_if<AreaViewSnapshot>(&row->snapshot);
    ASSERT_NE(received, nullptr);
    for (size_t i = 0; i < original.size(); ++i) {
        EXPECT_EQ(received->view.objects[i].position, original[i].position);
    }
    EXPECT_EQ(received->view.toolset.spawns, snapshot.view.toolset.spawns);
    EXPECT_EQ(kernel::objects().object_count(), count);
    viewport.clear();
    EXPECT_FALSE(browser_area_selection_current(session, views, viewport, presentation, "selected.caf.json", *lease));
}

TEST_F(BrowserAreaPresentations, TileAssetsAndScenePublishBeforeAppliedWithoutReplacingArea)
{
    snapshot.view.width = 2;
    snapshot.view.tiles.resize(2);
    auto lit = model("zz_handoff_tile");
    for (const auto suffix : {"ml1", "ml2", "sl1", "sl2"}) {
        lit.insert(lit.find("endmodelgeom"), std::string{"node light tile_"} + suffix + "\nparent root\nposition 1 2 3\ncolor 0 0 0\nradius 5\nendnode\n");
    }
    add("zz_handoff_tile.mdl", lit);
    prepare(view_interest_version, "zz_handoff_tile");
    ASSERT_FALSE(HasFatalFailure());
    install_area(area(11, true));
    ASSERT_FALSE(HasFatalFailure());
    auto& subscription = views.rows[0];
    subscription.accepted.tile_updates = true; // Negotiated state; shell opt-in remains gated.
    auto* scene = viewport.scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_EQ(scene->local_lights.size(), 8u);
    const auto check_lights = [&] {
        ASSERT_EQ(scene->render_local_lights.size(), scene->local_lights.size());
        for (size_t i = 0; i < scene->local_lights.size(); ++i) {
            const auto& light = scene->local_lights[i];
            ASSERT_LT(light.tile_x, scene->area_tiles.size());
            ASSERT_LT(light.model_index, scene->static_models.size());
            const auto& model_lights = scene->static_models[light.model_index]->lights;
            const auto node = std::ranges::find(model_lights,
                static_cast<uint32_t>(light.model_source_node_index), &render::ModelLight::node);
            ASSERT_NE(node, model_lights.end());
            ASSERT_LT(node->external_color_slot, 4u);
            const auto& cell = scene->area_tiles[light.tile_x];
            const std::array expected{viewer::tile_main_light_color(cell.mainlight1),
                viewer::tile_main_light_color(cell.mainlight2),
                viewer::tile_source_light_color(cell.srclight1),
                viewer::tile_source_light_color(cell.srclight2)};
            EXPECT_EQ(light.color, expected[node->external_color_slot]);
            EXPECT_EQ(scene->render_local_lights[i].color, light.color);
            EXPECT_EQ(scene->render_local_lights[i].position, light.position);
        }
    };
    ASSERT_NO_FATAL_FAILURE(check_lights());
    const auto generation = viewport.scene_generation();
    const auto indices = scene->area_tile_model_indices;
    const auto native_count = kernel::objects().object_count();
    viewport.camera().set_position({21, 22, 23});
    const auto camera = viewport.camera().get_position();
    auto accepted = subscription.accepted;
    accepted.key.kind = ViewKind::area_tile_delta;
    ++accepted.key.context.sequence;
    accepted.spatial_updates = accepted.tile_updates = false;
    const auto& installed = std::get<AreaViewSnapshot>(subscription.snapshot);
    auto changed = installed.view.tiles[0];
    changed.height = 2;
    changed.orientation = 1;
    changed.mainlight1 = 1;
    changed.mainlight2 = 2;
    changed.srclight1 = 3;
    changed.srclight2 = 4;
    const AreaTileDelta delta{accepted.key.context, installed.context.sequence, installed.view.area, {{0, changed}}};
    download(accepted, delta);
    ASSERT_FALSE(HasFatalFailure());
    NwnTileAssets acquired;
    ASSERT_TRUE(begin_nwn_area_tile_assets(session, kernel::resman(), installed, delta, acquired, error)) << error;
    ASSERT_EQ(acquired.areas.size(), 1u);
    EXPECT_EQ(acquired.areas[0].tile_ids.size(), 1u); // Only the changed cell, not the whole grid.
    for (size_t steps = 0; steps < 1000 && acquired.phase != NwnTileAssetPhase::ready; ++steps) {
        ASSERT_NE(advance_nwn_tile_assets(session, kernel::resman(), acquired), NwnTileAssetPhase::failed) << acquired.diagnostic;
        if (!session.queued.empty()) { exchange(); }
    }
    ASSERT_EQ(acquired.phase, NwnTileAssetPhase::ready);
    auto stale = delta;
    ++stale.baseline;
    EXPECT_FALSE(begin_nwn_area_tile_assets(session, kernel::resman(), installed, stale, acquired, error));
    EXPECT_EQ(acquired.phase, NwnTileAssetPhase::ready);
    auto data = kernel::resman().demand({Resref{installed.view.tileset}, ResourceType::set});
    Tileset tileset;
    ASSERT_TRUE(decode_tilesets({&data, 1}, {&tileset, 1}, error)) << error;
    auto wrong = tileset;
    wrong.tiles[0].model = "wrong";
    EXPECT_FALSE(install_browser_area_tile_presentation(session, views, acquired, wrong, viewport, presentation, now, error));
    EXPECT_EQ(subscription.accepted.key.context.sequence, delta.baseline);
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(install_browser_area_tile_presentation(session, views, acquired, tileset, viewport, presentation, now, error)) << error;
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.scene_generation(), generation);
    EXPECT_EQ(viewport.camera().get_position(), camera);
    EXPECT_EQ(scene->area_tile_model_indices, indices);
    EXPECT_EQ(scene->area_tiles[0], changed);
    ASSERT_NO_FATAL_FAILURE(check_lights());
    EXPECT_EQ(scene->area_tiles[1], snapshot.view.tiles[1]);
    EXPECT_EQ(scene->static_model_instance(indices[0])->root_transform[3].z, 10);
    EXPECT_EQ(presentation.scene_source->source.tiles[0], changed);
    EXPECT_EQ(presentation.context, delta.context);
    EXPECT_EQ(installed.view.tiles[0], changed);
    EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::applying);
    const auto output = drain();
    ASSERT_EQ(output.size(), 1u);
    const std::string_view bytes = output[0];
    ViewInterestMessage applied;
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&applied, 1}, error));
    EXPECT_EQ(applied.key, accepted.key);
    EXPECT_EQ(applied.op, ViewInterestOp::applied);
    receive(applied);
    EXPECT_EQ(subscription.phase, BrowserViewPhase::live);
    EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    for (int step = 0; step < 4; ++step) {
        const bool erase = step == 2;
        auto next = subscription.accepted;
        next.key.kind = ViewKind::area_tile_delta;
        ++next.key.context.sequence;
        next.spatial_updates = next.tile_updates = false;
        const auto models_before = scene->static_models;
        const auto transform_before = scene->static_model_instance(scene->area_tile_model_indices[0])
            ? scene->static_model_instance(scene->area_tile_model_indices[0])->root_transform
            : glm::mat4{1};
        auto replacement = changed;
        if (step == 0) {
            replacement.mainlight1 = replacement.mainlight2 = 0;
            replacement.srclight1 = replacement.srclight2 = 0;
        }
        if (erase) { replacement.id = kAreaTileVoidId; }
        const AreaTileDelta topology{next.key.context, installed.context.sequence, installed.view.area, {{0, replacement}}};
        download(next, topology);
        ASSERT_FALSE(HasFatalFailure());
        NwnTileAssets selected;
        ASSERT_TRUE(begin_nwn_area_tile_assets(session, kernel::resman(), installed, topology, selected, error)) << error;
        for (size_t attempt = 0; attempt < 1000 && selected.phase != NwnTileAssetPhase::ready; ++attempt) {
            ASSERT_NE(advance_nwn_tile_assets(session, kernel::resman(), selected), NwnTileAssetPhase::failed) << selected.diagnostic;
            if (!session.queued.empty()) { exchange(); }
        }
        ASSERT_EQ(selected.phase, NwnTileAssetPhase::ready);
        ASSERT_TRUE(install_browser_area_tile_presentation(session, views, selected, tileset, viewport, presentation, now, error)) << error;
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_EQ(viewport.scene_generation(), generation);
        EXPECT_EQ(viewport.camera().get_position(), camera);
        EXPECT_EQ(scene->static_models.size(), erase ? 1u : 2u);
        EXPECT_EQ(scene->local_lights.size(), erase ? 4u : 8u);
        if (step < 2) {
            EXPECT_EQ(scene->static_models, models_before);
            EXPECT_EQ(scene->static_model_instance(scene->area_tile_model_indices[0])->root_transform, transform_before);
        }
        ASSERT_NO_FATAL_FAILURE(check_lights());
        EXPECT_EQ(scene->area_tiles[0], replacement);
        EXPECT_EQ(installed.view.tiles[0], replacement);
        EXPECT_EQ(presentation.scene_source->source.tiles[0], replacement);
        const auto controls = drain();
        ASSERT_EQ(controls.size(), 1u);
        const std::string_view control = controls[0];
        ViewInterestMessage acknowledged;
        ASSERT_TRUE(decode_view_interests({&control, 1}, {&acknowledged, 1}, error));
        EXPECT_EQ(acknowledged.key, next.key);
        EXPECT_EQ(acknowledged.op, ViewInterestOp::applied);
        receive(acknowledged);
        EXPECT_EQ(subscription.phase, BrowserViewPhase::live);
        EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    }
    EXPECT_EQ(kernel::objects().object_count(), native_count);
}

TEST_F(BrowserAreaPresentations, SpatialDeltasInstallInPlaceAndRetainAssetsAcrossAcknowledgedCuts)
{
    const auto door = scene_handle(ObjectType::door, 9020);
    const auto waypoint = scene_handle(ObjectType::waypoint, 9021);
    add("zz_delta_scene.mdl", model("zz_delta_scene"));
    snapshot.view.objects = {
        {.object = door, .position = {2, 3, 0}, .models = {0, 1}},
        {.object = waypoint, .position = {4, 5, 0}, .models = {1, 0}},
    };
    snapshot.view.models = {{.model = "zz_delta_scene"}};
    prepare(view_interest_version);
    ASSERT_FALSE(HasFatalFailure());
    install_area(area(11, true));
    ASSERT_FALSE(HasFatalFailure());
    const auto native_count = kernel::objects().object_count();
    auto* scene = viewport.scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_EQ(scene->static_models.size(), 1u);
    const auto* models = scene->static_models.data();
    const auto* instance = scene->static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    const auto scene_generation = viewport.scene_generation();
    auto& area_row = views.rows[0];
    const auto* source_models = std::get<AreaViewSnapshot>(area_row.snapshot).view.models.data();
    const auto* retained_models = presentation.scene_source->source.models.data();
    for (float offset : {0.0f, 1.0f}) {
        auto accepted = area_row.accepted;
        accepted.key.kind = ViewKind::area_spatial_delta;
        ++accepted.key.context.sequence;
        accepted.spatial_updates = false;
        AreaSpatialDelta delta{accepted.key.context, area_row.accepted.key.context.sequence, accepted.area,
            {{door, {8.0f + offset, 9, 1}, {0, 1, 0}, {2, 2, 2}},
                {waypoint, {12.0f + offset, 13, 0}, {0, 0, 1}, {1, 1, 1}}}};
        download(accepted, delta);
        ASSERT_FALSE(HasFatalFailure());
        const auto prior_transform = instance->root_transform;
        auto& staged = std::get<AreaSpatialDelta>(views.area_updates[0].snapshot);
        staged.objects[1].object = scene_handle(ObjectType::waypoint, 99999);
        EXPECT_FALSE(install_browser_area_spatial_presentation(session, views, viewport, presentation, now, error));
        EXPECT_EQ(instance->root_transform, prior_transform);
        EXPECT_EQ(area_row.accepted.key.context.sequence, delta.baseline);
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_TRUE(views.outgoing.empty());
        staged.objects[1].object = waypoint;
        ASSERT_TRUE(install_browser_area_spatial_presentation(session, views, viewport, presentation, now, error)) << error;
        EXPECT_NE(instance->root_transform, prior_transform);
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_EQ(viewport.scene_generation(), scene_generation);
        EXPECT_EQ(scene->static_models.data(), models);
        EXPECT_EQ(scene->static_model_instance(0), instance);
        EXPECT_EQ(std::get<AreaViewSnapshot>(area_row.snapshot).view.models.data(), source_models);
        EXPECT_EQ(presentation.scene_source->source.models.data(), retained_models);
        EXPECT_EQ(area_row.accepted.key.context, delta.context);
        EXPECT_EQ(presentation.context, delta.context);
        for (size_t i = 0; i < delta.objects.size(); ++i) {
            EXPECT_EQ(std::get<AreaViewSnapshot>(area_row.snapshot).view.objects[i].position, delta.objects[i].position);
            EXPECT_EQ(presentation.scene_source->source.objects[i].position, delta.objects[i].position);
            EXPECT_EQ(presentation.scene_source->source.objects[i].scale, delta.objects[i].scale);
        }
        EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::applying);
        const auto output = drain();
        ASSERT_EQ(output.size(), 1u);
        const std::string_view bytes = output[0];
        ViewInterestMessage ack;
        ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&ack, 1}, error));
        EXPECT_EQ(ack.op, ViewInterestOp::applied);
        EXPECT_EQ(ack.key, accepted.key);
        receive(ack);
        EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::live);
        EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    }
    EXPECT_EQ(kernel::objects().object_count(), native_count);
}

TEST_F(BrowserAreaPresentations, MembershipHandoffPreservesSceneAndAcknowledgesOnlyInstalledRows)
{
    const auto door = scene_handle(ObjectType::door, 9020);
    const auto waypoint = scene_handle(ObjectType::waypoint, 9021);
    const auto restored = scene_handle(ObjectType::waypoint, 9022);
    add("zz_member_scene.mdl", model("zz_member_scene"));
    snapshot.view.objects = {
        {.object = door, .position = {2, 3, 0}, .models = {0, 1}},
        {.object = waypoint, .position = {4, 5, 0}, .models = {1, 0}},
    };
    snapshot.view.models = {{.model = "zz_member_scene"}};
    prepare(view_interest_version);
    ASSERT_FALSE(HasFatalFailure());
    install_area(area(11, true));
    ASSERT_FALSE(HasFatalFailure());
    auto& row = views.rows[0];
    // Normal browser negotiation is enabled only after acquisition is connected.
    row.accepted.tile_updates = row.accepted.membership_updates = true;
    auto accepted = row.accepted;
    accepted.key.kind = ViewKind::area_membership_delta;
    ++accepted.key.context.sequence;
    accepted.spatial_updates = accepted.tile_updates = accepted.membership_updates = false;
    AreaMembershipDelta delta{accepted.key.context, row.accepted.key.context.sequence, accepted.area};
    delta.removed = {waypoint};
    delta.inserted.objects = {{.object = restored, .position = {8, 9, 0}}};
    download(accepted, delta);
    ASSERT_FALSE(HasFatalFailure());
    auto* scene = viewport.scene();
    ASSERT_NE(scene, nullptr);
    const auto model_handle = scene->static_model_instance_handles[0];
    const auto generation = viewport.scene_generation();
    const auto publication = viewport.prepared_visual_publication();
    const auto resource_generation = kernel::resman().generation();
    const auto camera = viewport.camera().get_position();
    const auto* tiles = std::get<AreaViewSnapshot>(row.snapshot).view.tiles.data();
    std::array<std::unique_ptr<viewer::PreviewScene>, 1> inserted;
    inserted[0] = std::make_unique<viewer::PreviewScene>();
    inserted[0]->external_object_identities = true;
    inserted[0]->owns_root_object = false;
    inserted[0]->active_object = restored;
    auto stale = accepted.key;
    ++stale.context.sequence;
    EXPECT_FALSE(install_browser_area_membership_presentation(session, views, stale, resource_generation, publication,
        inserted, viewport, presentation, now, error));
    EXPECT_FALSE(install_browser_area_membership_presentation(session, views, accepted.key, resource_generation, publication + 1,
        inserted, viewport, presentation, now, error));
    EXPECT_FALSE(install_browser_area_membership_presentation(session, views, accepted.key, resource_generation + 1, publication,
        inserted, viewport, presentation, now, error));
    inserted[0]->active_object = door;
    EXPECT_FALSE(install_browser_area_membership_presentation(session, views, accepted.key, resource_generation, publication,
        inserted, viewport, presentation, now, error));
    inserted[0]->active_object = restored;
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(row.accepted.key.context.sequence, delta.baseline);
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(install_browser_area_membership_presentation(session, views, accepted.key, resource_generation, publication,
        inserted, viewport, presentation, now, error))
        << error;
    EXPECT_FALSE(inserted[0]);
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.scene_generation(), generation);
    EXPECT_EQ(viewport.camera().get_position(), camera);
    EXPECT_EQ(scene->static_model_instance_handles[0], model_handle);
    EXPECT_EQ(scene->area_objects, (std::vector{door, restored}));
    EXPECT_EQ(std::get<AreaViewSnapshot>(row.snapshot).view.tiles.data(), tiles);
    EXPECT_EQ(row.accepted.key.context, delta.context);
    EXPECT_EQ(presentation.context, delta.context);
    ASSERT_EQ(presentation.scene_source->source.objects.size(), 2u);
    EXPECT_EQ(presentation.scene_source->source.objects[1].object, restored);
    const auto controls = drain();
    ASSERT_EQ(controls.size(), 1u);
    const std::string_view bytes = controls[0];
    ViewInterestMessage ack;
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&ack, 1}, error));
    EXPECT_EQ(ack.op, ViewInterestOp::applied);
    EXPECT_EQ(ack.key, accepted.key);
    receive(ack);
    EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::live);
    EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
}

TEST_F(BrowserAreaPresentations, MembershipPreparationBatchesInsertionsBeforeOneHandoff)
{
    prepare(view_interest_version);
    ASSERT_FALSE(HasFatalFailure());
    install_area(area(11, true));
    ASSERT_FALSE(HasFatalFailure());
    auto& row = views.rows[0];
    row.accepted.tile_updates = row.accepted.membership_updates = true;
    auto accepted = row.accepted;
    accepted.key.kind = ViewKind::area_membership_delta;
    ++accepted.key.context.sequence;
    accepted.spatial_updates = accepted.tile_updates = accepted.membership_updates = false;
    AreaMembershipDelta delta{accepted.key.context, row.accepted.key.context.sequence, accepted.area};
    for (uint32_t i = 0; i < 17; ++i) {
        delta.inserted.objects.push_back({.object = scene_handle(ObjectType::waypoint, 10000 + i), .position = {float(i), 1, 0}});
    }
    download(accepted, delta);
    ASSERT_FALSE(HasFatalFailure());
    BrowserMembershipAssets prepared;
    auto* scene = viewport.scene();
    EXPECT_FALSE(advance_browser_membership_assets(session, views, viewport, presentation, now, prepared, error));
    ASSERT_TRUE(error.empty()) << error;
    ++prepared.key.context.sequence;
    EXPECT_FALSE(advance_browser_membership_assets(session, views, viewport, presentation, now, prepared, error));
    EXPECT_FALSE(error.empty());
    --prepared.key.context.sequence;
    ++prepared.resource_generation;
    EXPECT_FALSE(advance_browser_membership_assets(session, views, viewport, presentation, now, prepared, error));
    EXPECT_FALSE(error.empty());
    --prepared.resource_generation;
    ++prepared.publication;
    EXPECT_FALSE(advance_browser_membership_assets(session, views, viewport, presentation, now, prepared, error));
    EXPECT_FALSE(error.empty());
    prepared = {};
    bool saw_partial = false, ready = false;
    for (size_t i = 0; i < 10000 && !ready; ++i) {
        ready = advance_browser_membership_assets(session, views, viewport, presentation, now, prepared, error);
        ASSERT_TRUE(error.empty()) << error;
        saw_partial |= prepared.completed == 16;
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_TRUE(scene->area_objects.empty());
        EXPECT_EQ(row.accepted.key.context.sequence, delta.baseline);
        EXPECT_TRUE(views.outgoing.empty());
        if (!session.queued.empty()) { exchange(); }
        ASSERT_FALSE(HasFatalFailure());
    }
    ASSERT_TRUE(ready);
    EXPECT_TRUE(saw_partial);
    ASSERT_EQ(prepared.completed, 17u);
    for (size_t i = 0; i < prepared.scenes.size(); ++i) {
        ASSERT_NE(prepared.scenes[i], nullptr);
        EXPECT_EQ(prepared.scenes[i]->active_object, delta.inserted.objects[i].object);
    }
    ASSERT_TRUE(install_browser_area_membership_presentation(session, views, prepared.key,
        prepared.resource_generation, prepared.publication, prepared.scenes, viewport, presentation, now, error))
        << error;
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(scene->area_objects.size(), 17u);
    const auto controls = drain();
    ASSERT_EQ(controls.size(), 1u);
    EXPECT_EQ(row.accepted.key.context, delta.context);
}

TEST_F(BrowserAreaPresentations, CombinedTilesAndMembershipPublishTogetherWithoutReplacingArea)
{
    const auto survivor = scene_handle(ObjectType::waypoint, 9000);
    const auto removed = scene_handle(ObjectType::waypoint, 9001);
    snapshot.view.objects = {{.object = survivor}, {.object = removed}};
    add("zz_combined_tile.mdl", model("zz_combined_tile"));
    add("zz_combined_object.mdl", model("zz_combined_object"));
    prepare(view_interest_version, "zz_combined_tile");
    ASSERT_FALSE(HasFatalFailure());
    install_area(area(11, true));
    ASSERT_FALSE(HasFatalFailure());
    auto& row = views.rows[0];
    row.accepted.tile_updates = row.accepted.membership_updates = true;
    auto accepted = row.accepted;
    accepted.key.kind = ViewKind::area_membership_delta;
    ++accepted.key.context.sequence;
    accepted.spatial_updates = accepted.tile_updates = accepted.membership_updates = false;
    AreaMembershipDelta delta{accepted.key.context, row.accepted.key.context.sequence, accepted.area};
    delta.removed = {removed};
    auto changed = snapshot.view.tiles[0];
    ++changed.height;
    delta.tiles = {{0, changed}};
    for (uint32_t i = 0; i < 17; ++i) {
        delta.inserted.objects.push_back({.object = scene_handle(ObjectType::waypoint, 10000 + i), .position = {float(i), 1, 0}});
    }
    delta.inserted.models = {{.model = "zz_combined_object"}};
    for (auto& object : delta.inserted.objects) {
        object.models = {1, 0};
    }
    delta.inserted.objects[0].models = {0, 1};
    download(accepted, delta);
    ASSERT_FALSE(HasFatalFailure());
    BrowserMembershipAssets prepared;
    auto* scene = viewport.scene();
    ASSERT_TRUE(viewport.set_area_object_selection(survivor));
    const auto camera = viewport.camera().get_position();
    const auto generation = viewport.scene_generation();
    EXPECT_FALSE(advance_browser_membership_assets(session, views, viewport, presentation, now, prepared, error));
    ASSERT_TRUE(error.empty()) << error;
    ++prepared.key.context.sequence;
    EXPECT_FALSE(advance_browser_membership_assets(session, views, viewport, presentation, now, prepared, error));
    EXPECT_FALSE(error.empty());
    --prepared.key.context.sequence;
    ++prepared.resource_generation;
    EXPECT_FALSE(advance_browser_membership_assets(session, views, viewport, presentation, now, prepared, error));
    EXPECT_FALSE(error.empty());
    --prepared.resource_generation;
    ++prepared.publication;
    EXPECT_FALSE(advance_browser_membership_assets(session, views, viewport, presentation, now, prepared, error));
    EXPECT_FALSE(error.empty());
    prepared = {};
    bool saw_partial = false, ready = false;
    for (size_t i = 0; i < 10000 && !ready; ++i) {
        ready = advance_browser_membership_assets(session, views, viewport, presentation, now, prepared, error);
        ASSERT_TRUE(error.empty()) << error;
        saw_partial |= prepared.completed == 16;
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_EQ(scene->area_objects.size(), 2u);
        EXPECT_EQ(scene->area_tiles[0], snapshot.view.tiles[0]);
        EXPECT_EQ(row.accepted.key.context.sequence, delta.baseline);
        EXPECT_TRUE(views.outgoing.empty());
        if (!session.queued.empty()) { exchange(); }
        ASSERT_FALSE(HasFatalFailure());
    }
    ASSERT_TRUE(ready);
    EXPECT_TRUE(saw_partial);
    ASSERT_EQ(prepared.completed, 17u);
    for (size_t i = 0; i < prepared.scenes.size(); ++i) {
        ASSERT_NE(prepared.scenes[i], nullptr);
        EXPECT_EQ(prepared.scenes[i]->active_object, delta.inserted.objects[i].object);
    }
    ASSERT_TRUE(prepared.tiles.has_value());
    ASSERT_EQ(prepared.tiles->phase, NwnTileAssetPhase::ready);
    auto data = kernel::resman().demand({Resref{snapshot.view.tileset}, ResourceType::set});
    Tileset tileset;
    ASSERT_TRUE(decode_tilesets({&data, 1}, {&tileset, 1}, error)) << error;
    auto wrong = tileset;
    wrong.tiles[0].model = "wrong";
    EXPECT_FALSE(install_browser_area_membership_presentation(session, views, prepared.key,
        prepared.resource_generation, prepared.publication, prepared.scenes, viewport, presentation, now, error,
        BrowserMembershipTilePreparation{*prepared.tiles, wrong}));
    EXPECT_EQ(scene->area_objects.size(), 2u);
    EXPECT_EQ(scene->area_tiles[0], snapshot.view.tiles[0]);
    EXPECT_EQ(row.accepted.key.context.sequence, delta.baseline);
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(install_browser_area_membership_presentation(session, views, prepared.key,
        prepared.resource_generation, prepared.publication, prepared.scenes, viewport, presentation, now, error, BrowserMembershipTilePreparation{*prepared.tiles, tileset}))
        << error;
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(scene->area_objects.size(), 18u);
    EXPECT_EQ(scene->area_tiles[0], changed);
    EXPECT_EQ(std::get<AreaViewSnapshot>(row.snapshot).view.tiles[0], changed);
    EXPECT_EQ(presentation.scene_source->source.tiles[0], changed);
    EXPECT_EQ(viewport.scene_generation(), generation);
    EXPECT_EQ(viewport.camera().get_position(), camera);
    EXPECT_EQ(scene->active_object, survivor);
    const auto controls = drain();
    ASSERT_EQ(controls.size(), 1u);
    EXPECT_EQ(row.accepted.key.context, delta.context);
}

TEST_F(BrowserAreaPresentations, CombinedPublicationFailureClearsSceneWithoutAcknowledgement)
{
    const auto removed = scene_handle(ObjectType::waypoint, 9001);
    snapshot.view.objects = {{.object = removed}};
    prepare(view_interest_version);
    ASSERT_FALSE(HasFatalFailure());
    install_area(area(11, true));
    ASSERT_FALSE(HasFatalFailure());
    auto& row = views.rows[0];
    row.accepted.tile_updates = row.accepted.membership_updates = true;
    auto accepted = row.accepted;
    accepted.key.kind = ViewKind::area_membership_delta;
    ++accepted.key.context.sequence;
    accepted.spatial_updates = accepted.tile_updates = accepted.membership_updates = false;
    AreaMembershipDelta delta{accepted.key.context, row.accepted.key.context.sequence, accepted.area};
    delta.removed = {removed};
    auto changed = snapshot.view.tiles[0];
    ++changed.height;
    delta.tiles = {{0, changed}};
    download(accepted, delta);
    ASSERT_FALSE(HasFatalFailure());
    BrowserMembershipAssets prepared;
    bool ready = false;
    for (size_t i = 0; i < 1000 && !ready; ++i) {
        ready = advance_browser_membership_assets(session, views, viewport, presentation, now, prepared, error);
        ASSERT_TRUE(error.empty()) << error;
        if (!session.queued.empty()) { exchange(); }
        ASSERT_FALSE(HasFatalFailure());
    }
    ASSERT_TRUE(ready);
    ASSERT_TRUE(prepared.tiles.has_value());
    auto data = kernel::resman().demand({Resref{snapshot.view.tileset}, ResourceType::set});
    Tileset tileset;
    ASSERT_TRUE(decode_tilesets({&data, 1}, {&tileset, 1}, error)) << error;
    // Force tile publication failure after membership publication has started.
    ++viewport.scene()->area_width;
    EXPECT_FALSE(install_browser_area_membership_presentation(session, views, prepared.key,
        prepared.resource_generation, prepared.publication, prepared.scenes, viewport, presentation, now, error,
        BrowserMembershipTilePreparation{*prepared.tiles, tileset}));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_EQ(presentation.area_request, 0u);
    EXPECT_EQ(row.accepted.key.context.sequence, delta.baseline);
    EXPECT_EQ(std::get<AreaViewSnapshot>(row.snapshot).view, snapshot.view);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(BrowserAreaPresentations, NormalAreaLoadingNegotiatesCombinedUpdatesAfterDiscovery)
{
    prepare_loading();
    ASSERT_FALSE(HasFatalFailure());
    const auto accepted = load_receipt(11, true, view_interest_version);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(accepted.spatial_updates);
    EXPECT_TRUE(accepted.tile_updates);
    finish_loading();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(views.rows[0].accepted.tile_updates);
}

TEST_F(BrowserAreaPresentations, NormalAreaLoadingNegotiatesMembershipUpdatesAfterDiscovery)
{
    prepare_loading();
    ASSERT_FALSE(HasFatalFailure());
    const auto accepted = load_receipt(11, true, view_interest_version);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(accepted.spatial_updates);
    EXPECT_TRUE(accepted.tile_updates);
    EXPECT_TRUE(accepted.membership_updates);
    finish_loading();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(views.rows[0].accepted.membership_updates);
}

TEST_F(BrowserAreaPresentations, NormalAreaLoadingNegotiatesVersionTwoMembershipAfterDiscovery)
{
    prepare_loading();
    ASSERT_FALSE(HasFatalFailure());
    const auto accepted = load_receipt(11, true, view_interest_version);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(accepted.spatial_updates);
    EXPECT_TRUE(accepted.tile_updates);
    EXPECT_TRUE(accepted.membership_updates);
    finish_loading();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(views.rows[0].accepted.membership_updates);
}

TEST_F(BrowserAreaPresentations, NormalAreaLoadingNegotiatesSpatialUpdatesAfterDiscovery)
{
    prepare_loading();
    ASSERT_FALSE(HasFatalFailure());
    const auto accepted = load_receipt(11, true, view_interest_version);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(accepted.spatial_updates);
    finish_loading();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(loading.phase, BrowserAreaLoadingPhase::installed);
    EXPECT_TRUE(views.rows[0].accepted.spatial_updates);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::applying);
    applied(accepted);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_NE(viewport.scene(), nullptr);
}

TEST_F(BrowserAreaPresentations, CompleteSceneAndDetailsInstallBeforeAcknowledgmentWithoutNativeReplicas)
{
    prepare();
    ASSERT_FALSE(HasFatalFailure());
    const auto count = kernel::objects().object_count();
    const auto accepted = area();
    EXPECT_EQ(viewport.scene(), nullptr);
    ASSERT_TRUE(install_browser_area_presentation(session, views, request, assets, viewport, presentation, now, error)) << error;
    ASSERT_NE(viewport.scene(), nullptr);
    EXPECT_TRUE(viewport.scene()->external_object_identities);
    EXPECT_EQ(presentation.area, accepted.area);
    EXPECT_EQ(viewport.scene()->root_object, ObjectHandle{});
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::applying);
    applied(accepted);
    const auto inspect = inspection();
    EXPECT_TRUE(presentation.details.empty());
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error)) << error;
    EXPECT_EQ(views.rows[2].phase, BrowserViewPhase::applying);
    ASSERT_EQ(presentation.details.size(), 1u);
    EXPECT_EQ(presentation.details[0].text_view(presentation.details[0].rows[1].value), "Remote area");
    EXPECT_EQ(presentation.details[0].rows[1].editor, ObjectDetailsEditorKind::read_only);
    applied(inspect);
    EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    EXPECT_FALSE(session.complete[resource - 1]);
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error));
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_EQ(drain().size(), 2u);
}

TEST_F(BrowserAreaPresentations, ReplacementRetainsOldConsumersUntilHandoffAndDropsOldDetails)
{
    prepare();
    const auto first = area();
    install_area(first);
    const auto inspect = inspection();
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    applied(inspect);
    auto* old = viewport.scene();
    const auto replacement = area(13);
    EXPECT_EQ(viewport.scene(), old);
    EXPECT_FALSE(presentation.details.empty());
    ++assets.areas[0].context.sequence;
    EXPECT_FALSE(install_browser_area_presentation(session, views, request, assets, viewport, presentation, now, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(viewport.scene(), old);
    EXPECT_EQ(presentation.area_request, first.request);
    --assets.areas[0].context.sequence;
    views.outgoing.push_back("pending control");
    EXPECT_FALSE(install_browser_area_presentation(session, views, request, assets, viewport, presentation, now, error));
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(viewport.scene(), old);
    views.outgoing.clear();
    ASSERT_TRUE(install_browser_area_presentation(session, views, request, assets, viewport, presentation, now, error)) << error;
    EXPECT_NE(viewport.scene(), old);
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_EQ(presentation.area_request, replacement.request);
    EXPECT_EQ(drain().size(), 3u);
}

TEST_F(BrowserAreaPresentations, IdenticalAuthoringRefreshRebindsSceneWithoutAcquisition)
{
    prepare();
    const auto first = area();
    install_area(first);
    auto* scene = viewport.scene();
    const auto generation = viewport.scene_generation();
    ASSERT_TRUE(presentation.scene_source);
    auto retained = std::move(presentation.scene_source);
    auto stale = first;
    stale.op = ViewInterestOp::resync;
    stale.status = ViewInterestStatus::stale;
    receive(stale);
    // Application releases old consumers but retains the ViewerSession scene.
    presentation.area = ObjectHandle{};
    ASSERT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error));
    (void)drain();
    auto closed = first;
    closed.op = ViewInterestOp::closed;
    receive(closed);
    ASSERT_EQ(viewport.scene(), scene);
    ASSERT_TRUE(begin_browser_area_loading(session, views, resource, true, now, loading, error));
    loading.retained_scene = std::move(retained);
    EXPECT_TRUE(retained_browser_area_scene_current(session, views, viewport, loading));
    ++views.generation;
    EXPECT_FALSE(retained_browser_area_scene_current(session, views, viewport, loading));
    --views.generation;
    ++snapshot.context.sequence;
    const auto replacement = area(13);
    loading.request = replacement.request;
    ASSERT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, now), BrowserAreaLoadingPhase::installed) << loading.diagnostic;
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.scene_generation(), generation);
    EXPECT_EQ(presentation.context, replacement.key.context);
    EXPECT_EQ(presentation.area_request, replacement.request);
    EXPECT_TRUE(presentation.scene_source);
    EXPECT_FALSE(loading.retained_scene);
    EXPECT_FALSE(retained_browser_area_scene_current(session, views, viewport, loading));
    EXPECT_EQ(loading.assets.tiles.phase, NwnTileAssetPhase::idle);
    EXPECT_TRUE(session.queued.empty());
    applied(replacement);
    EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
}

TEST_F(BrowserAreaPresentations, ChangedSoundRefreshKeepsAreaSelectionAndUnchangedWaypointWithoutGraphics)
{
    add("gi_sound_pos.mdl", model("gi_sound_pos"));
    add("gi_sound_rndm.mdl", model("gi_sound_rndm"));
    add("zz_retained_waypoint.mdl", model("zz_retained_waypoint"));
    const auto sound = scene_handle(ObjectType::sound, 207);
    const auto waypoint = scene_handle(ObjectType::waypoint, 208);
    snapshot.view.objects = {{.object = sound, .position = {2, 3, 0}},
        {.object = waypoint, .position = {7, 8, 0}, .models = {0, 1}}};
    snapshot.view.models = {{.model = "zz_retained_waypoint"}};
    snapshot.view.toolset.objects = {{.object = 0, .sound = 0}};
    snapshot.view.toolset.sounds = {{.distance_min = 1, .distance_max = 5, .positional = true}};
    ASSERT_NO_FATAL_FAILURE(prepare());
    const auto first = area();
    ASSERT_NO_FATAL_FAILURE(install_area(first));
    ASSERT_TRUE(viewport.set_area_object_selection(sound));
    auto* scene = viewport.scene();
    const auto generation = viewport.scene_generation();
    const auto waypoint_row = std::ranges::find(scene->static_area_model_info, waypoint, &viewer::AreaRenderSourceInfo::object);
    ASSERT_NE(waypoint_row, scene->static_area_model_info.end());
    const auto waypoint_index = static_cast<size_t>(waypoint_row - scene->static_area_model_info.begin());
    const auto waypoint_instance = scene->static_model_instance_handles[waypoint_index];
    const auto waypoint_model = scene->static_models[waypoint_index];
    const auto camera_position = viewport.camera().get_position();
    const auto camera_target = viewport.camera().get_target();
    auto retained = std::move(presentation.scene_source);
    auto stale = first;
    stale.op = ViewInterestOp::resync;
    stale.status = ViewInterestStatus::stale;
    receive(stale);
    presentation.area = ObjectHandle{};
    ASSERT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error));
    (void)drain();
    auto closed = first;
    closed.op = ViewInterestOp::closed;
    receive(closed);
    ASSERT_TRUE(begin_browser_area_loading(session, views, resource, true, now, loading, error));
    loading.retained_scene = std::move(retained);
    ++snapshot.context.sequence;
    snapshot.view.toolset.sounds[0].distance_max = 12;
    snapshot.view.toolset.sounds[0].random_position = true;
    const auto replacement = area(13);
    loading.request = replacement.request;
    bool acquired_subset = false;
    for (size_t step = 0; step < 1000; ++step) {
        const auto phase = advance_browser_area_loading(session, views, loading, viewport, presentation, now);
        ASSERT_NE(phase, BrowserAreaLoadingPhase::failed) << loading.diagnostic;
        ASSERT_NE(phase, BrowserAreaLoadingPhase::reset_required) << loading.diagnostic;
        ASSERT_EQ(viewport.scene(), scene);
        EXPECT_EQ(viewport.scene_generation(), generation);
        EXPECT_EQ(scene->active_object, sound);
        EXPECT_EQ(viewport.camera().get_position(), camera_position);
        EXPECT_EQ(viewport.camera().get_target(), camera_target);
        const auto* instance = scene->model_instances.get(waypoint_instance);
        ASSERT_NE(instance, nullptr);
        EXPECT_EQ(scene->static_models[instance->render_model_index], waypoint_model);
        if (!loading.assets.areas.empty()) {
            acquired_subset = true;
            EXPECT_EQ(loading.assets.areas[0].objects, (std::vector<uint32_t>{0}));
            EXPECT_TRUE(loading.assets.tiles.areas.empty());
            EXPECT_TRUE(loading.assets.tiles.tilesets.empty());
        }
        if (phase == BrowserAreaLoadingPhase::installed) { break; }
        EXPECT_EQ(presentation.area_request, 0);
        if (!session.queued.empty()) { exchange(); }
        ++now;
    }
    ASSERT_EQ(loading.phase, BrowserAreaLoadingPhase::installed) << loading.diagnostic;
    EXPECT_TRUE(acquired_subset);
    EXPECT_EQ(viewport.prepared_visual_publication(), 1);
    EXPECT_EQ(presentation.context, replacement.key.context);
    ASSERT_TRUE(presentation.scene_source);
    EXPECT_EQ(presentation.scene_source->context, replacement.key.context);
    EXPECT_EQ(presentation.scene_source->source, snapshot.view);
    EXPECT_FALSE(session.complete[resource - 1]);
    const auto range = std::ranges::find(scene->debug_shape_object_ranges, sound, &viewer::DebugShapeObjectRange::object);
    ASSERT_NE(range, scene->debug_shape_object_ranges.end());
    float outer_radius = 0;
    for (size_t i = range->first_sound_dot; i < range->first_sound_dot + range->sound_dot_count; ++i) {
        outer_radius = std::max(outer_radius, glm::length(glm::vec3(scene->sound_debug_dot_instances[i].center_radius) - snapshot.view.objects[0].position));
    }
    EXPECT_NEAR(outer_radius, 12, 0.001f);
    applied(replacement);
    EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
}

TEST_F(BrowserAreaPresentations, RefreshAcknowledgesOnlyAfterAllOwnerBatchesWithoutGraphics)
{
    for (uint32_t i = 0; i < 17; ++i) {
        snapshot.view.objects.push_back({.object = scene_handle(ObjectType::trigger, 400 + i), .position = {float(i), 0, 0}});
        snapshot.view.toolset.objects.push_back({.object = i, .points = {3 * i, 3}});
        snapshot.view.toolset.points.insert(snapshot.view.toolset.points.end(), {{0, 0, 0}, {2, 0, 0}, {0, 2, 0}});
    }
    ASSERT_NO_FATAL_FAILURE(prepare());
    const auto first = area();
    ASSERT_NO_FATAL_FAILURE(install_area(first));
    auto* scene = viewport.scene();
    const auto generation = viewport.scene_generation();
    auto retained = std::move(presentation.scene_source);
    auto stale = first;
    stale.op = ViewInterestOp::resync;
    stale.status = ViewInterestStatus::stale;
    receive(stale);
    presentation.area = ObjectHandle{};
    ASSERT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error));
    (void)drain();
    auto closed = first;
    closed.op = ViewInterestOp::closed;
    receive(closed);
    ASSERT_TRUE(begin_browser_area_loading(session, views, resource, true, now, loading, error));
    loading.retained_scene = std::move(retained);
    ++snapshot.context.sequence;
    for (auto& object : snapshot.view.objects) {
        object.position.y += 3;
    }
    const auto replacement = area(13);
    loading.request = replacement.request;
    bool between_batches = false;
    for (size_t step = 0; step < 1000; ++step) {
        const auto phase = advance_browser_area_loading(session, views, loading, viewport, presentation, now);
        ASSERT_NE(phase, BrowserAreaLoadingPhase::failed) << loading.diagnostic;
        ASSERT_NE(phase, BrowserAreaLoadingPhase::reset_required) << loading.diagnostic;
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_EQ(viewport.scene_generation(), generation);
        if (phase == BrowserAreaLoadingPhase::installed) { break; }
        EXPECT_EQ(presentation.area_request, 0);
        EXPECT_TRUE(views.outgoing.empty());
        between_batches |= loading.next_object == 16;
        if (!session.queued.empty()) { exchange(); }
        ++now;
    }
    ASSERT_EQ(loading.phase, BrowserAreaLoadingPhase::installed) << loading.diagnostic;
    EXPECT_TRUE(between_batches);
    EXPECT_EQ(viewport.prepared_visual_publication(), 2);
    EXPECT_EQ(presentation.context, replacement.key.context);
    for (const auto& range : scene->debug_shape_object_ranges) {
        EXPECT_FLOAT_EQ(range.root_position.y, 3);
    }
    EXPECT_FALSE(views.outgoing.empty());
    applied(replacement);
    EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
}

TEST_F(BrowserAreaPresentations, ResyncAfterPartialOwnerExchangeReconcilesRevertedObjectsInPlace)
{
    for (uint32_t i = 0; i < 17; ++i) {
        snapshot.view.objects.push_back({.object = scene_handle(ObjectType::trigger, 400 + i), .position = {float(i), 0, 0}});
        snapshot.view.toolset.objects.push_back({.object = i, .points = {3 * i, 3}});
        snapshot.view.toolset.points.insert(snapshot.view.toolset.points.end(), {{0, 0, 0}, {2, 0, 0}, {0, 2, 0}});
    }
    ASSERT_NO_FATAL_FAILURE(prepare());
    const auto first = area();
    ASSERT_NO_FATAL_FAILURE(install_area(first));
    auto retained = std::move(presentation.scene_source);
    auto stale = first;
    stale.op = ViewInterestOp::resync;
    stale.status = ViewInterestStatus::stale;
    receive(stale);
    presentation.area = ObjectHandle{};
    ASSERT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error));
    (void)drain();
    auto closed = first;
    closed.op = ViewInterestOp::closed;
    receive(closed);
    ASSERT_TRUE(begin_browser_area_loading(session, views, resource, true, now, loading, error));
    loading.retained_scene = std::move(retained);
    ++snapshot.context.sequence;
    for (auto& object : snapshot.view.objects) {
        object.position.y += 3;
    }
    const auto replacement = area(13);
    loading.request = replacement.request;
    for (size_t step = 0; step < 1000 && loading.next_object != 16; ++step) {
        ASSERT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::loading) << loading.diagnostic;
        if (!session.queued.empty()) { exchange(); }
    }
    ASSERT_EQ(loading.next_object, 16u);
    const auto* scene = viewport.scene();
    const auto generation = viewport.scene_generation();
    ASSERT_TRUE(viewport.set_area_object_selection(snapshot.view.objects[0].object));
    const auto selected = viewport.active_object();
    const auto camera = viewport.camera().get_view_matrix();
    const auto started = loading.started_ms;
    stale = replacement;
    stale.op = ViewInterestOp::resync;
    stale.status = ViewInterestStatus::stale;
    receive(stale);
    ASSERT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::loading) << loading.diagnostic;
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_TRUE(loading.retained_scene);
    EXPECT_EQ(loading.changed_objects.size(), 17u);
    EXPECT_FALSE(loading.refreshing);
    EXPECT_EQ(loading.next_object, 0u);
    EXPECT_EQ(loading.started_ms, started);
    (void)drain();
    ASSERT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::loading);
    ASSERT_NE(loading.request, 0u);
    (void)drain();
    auto latest = replacement;
    latest.request = loading.request;
    ++latest.key.context.subscription;
    ++latest.key.context.sequence;
    snapshot.context = latest.key.context;
    for (auto& object : snapshot.view.objects) {
        object.position.y = 0; // Revert to the original snapshot, not the partial scene.
    }
    download(latest, snapshot);
    ASSERT_NO_FATAL_FAILURE(finish_loading());
    ASSERT_TRUE(viewport.scene());
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.scene_generation(), generation);
    EXPECT_EQ(viewport.active_object(), selected);
    EXPECT_EQ(viewport.camera().get_view_matrix(), camera);
    EXPECT_EQ(presentation.context, latest.key.context);
    for (const auto& range : viewport.scene()->debug_shape_object_ranges) {
        EXPECT_FLOAT_EQ(range.root_position.y, 0);
    }
    applied(latest);
}

TEST_F(BrowserAreaPresentations, RetainedScenesRejectChangedRenderingAndLifetimeProofs)
{
    prepare();
    const auto first = area();
    install_area(first);
    ASSERT_TRUE(presentation.scene_source);
    const auto retained = *presentation.scene_source;
    auto* scene = viewport.scene();
    ++snapshot.context.sequence;
    const auto replacement = area(13);
    for (int changed = 0; changed < 14; ++changed) {
        SCOPED_TRACE(changed);
        auto candidate = retained;
        switch (changed) {
        case 0:
            ++candidate.world;
            break;
        case 1:
            ++candidate.catalog_generation;
            break;
        case 2:
            ++candidate.service_generation;
            break;
        case 3:
            ++candidate.resource_generation;
            break;
        case 4:
            ++candidate.scene_generation;
            break;
        case 5:
            ++candidate.resource;
            break;
        case 6:
            candidate.session_directory /= "other";
            break;
        case 7:
            ++candidate.source.tiles[0].orientation;
            break;
        case 8:
            candidate.source.weather.day_night_cycle ^= 1;
            break;
        case 9:
            candidate.source.objects.push_back({});
            break;
        case 10:
            candidate.source.models.push_back({});
            break;
        case 11:
            candidate.source.lights.push_back({});
            break;
        case 12:
            candidate.source.toolset.points.push_back({1, 2, 3});
            break;
        case 13:
            candidate.context.sequence = replacement.key.context.sequence + 1;
            candidate.source.weather.color_sun_fog ^= 0xFF;
            break;
        }
        EXPECT_FALSE(reuse_browser_area_scene(session, views, replacement.request, candidate, viewport, presentation, now, error));
        EXPECT_TRUE(error.empty()) << error;
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_EQ(presentation.area_request, first.request);
        EXPECT_TRUE(views.outgoing.empty());
    }
}

TEST_F(BrowserAreaPresentations, FailedRefreshReleasesDetachedScene)
{
    prepare();
    const auto first = area();
    install_area(first);
    auto retained = std::move(presentation.scene_source);
    presentation.area = ObjectHandle{};
    ASSERT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error));
    ASSERT_TRUE(begin_browser_area_loading(session, views, resource, true, now, loading, error));
    loading.retained_scene = std::move(retained);
    session.phase = BrowserPhase::failed;
    EXPECT_FALSE(retained_browser_area_scene_current(session, views, viewport, loading));
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, now), BrowserAreaLoadingPhase::failed);
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_FALSE(loading.retained_scene);
    EXPECT_FALSE(presentation.area_request);
}

TEST_F(BrowserAreaPresentations, InspectionReplacementAndInvalidationDoNotReplaceTheAreaScene)
{
    prepare();
    install_area(area());
    const auto first = inspection();
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    applied(first);
    auto* scene = viewport.scene();
    const auto second = inspection(13, "Replaced Details");
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_NE(presentation.details[0].text.find("Replaced Details"), std::string::npos);
    applied(second);
    auto stale = second;
    stale.op = ViewInterestOp::resync;
    stale.status = ViewInterestStatus::stale;
    receive(stale);
    EXPECT_TRUE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
}

TEST_F(BrowserAreaPresentations, AreaInvalidationReleasesSceneAndDetailsBeforeNextUse)
{
    prepare();
    const auto accepted = area();
    install_area(accepted);
    const auto inspect = inspection();
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    applied(inspect);
    auto stale = accepted;
    stale.op = ViewInterestOp::resync;
    stale.status = ViewInterestStatus::stale;
    receive(stale);
    EXPECT_TRUE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_EQ(presentation.area_request, 0u);
}

TEST_F(BrowserAreaPresentations, ScopeChangeAndDisconnectDiscardPresentationEvenWithReusedRequestNumbers)
{
    prepare();
    const auto accepted = area();
    install_area(accepted);
    for (int changed = 0; changed < 5; ++changed) {
        // Rebuild from the same retained complete snapshot, without new transport.
        views.rows[0].phase = BrowserViewPhase::ready;
        ASSERT_TRUE(install_browser_area_presentation(session, views, accepted.request, assets, viewport, presentation, now, error));
        applied(accepted);
        if (changed == 0) { ++presentation.context.world; }
        if (changed == 1) { ++presentation.catalog_generation; }
        if (changed == 2) { ++presentation.service_generation; }
        if (changed == 3) { presentation.session_directory /= "other-connection"; }
        if (changed == 4) { views = {}; }
        EXPECT_TRUE(reconcile_browser_area_presentation(session, views, viewport, presentation));
        EXPECT_EQ(viewport.scene(), nullptr);
    }
    EXPECT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error));
}

TEST_F(BrowserAreaPresentations, ReadyLeaseAndWrongParentRejectBeforeConsumerMutation)
{
    prepare();
    const auto accepted = area();
    const auto start = now;
    now += view_transfer_lease_ms;
    EXPECT_FALSE(install_browser_area_presentation(session, views, request, assets, viewport, presentation, now, error));
    EXPECT_EQ(viewport.scene(), nullptr);
    now = start;
    install_area(accepted);
    const auto inspect = inspection();
    auto* retained = viewport.scene();
    const auto saved = views.rows[2].parent;
    views.rows[2].parent = 999;
    EXPECT_FALSE(install_browser_inspection_presentation(session, views, inspect.request, viewport, presentation, now, error));
    EXPECT_EQ(viewport.scene(), retained);
    EXPECT_TRUE(presentation.details.empty());
    views.rows[2].parent = saved;
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, inspect.request, viewport, presentation, now, error));
}

TEST_F(BrowserAreaPresentations, FailedPostHandoffAcknowledgmentClearsTheConsumerForConnectionReset)
{
    prepare();
    install_area(area());
    const auto inspect = inspection();
    // Corrupt the accepted control so the common codec rejects acknowledgment.
    views.rows[2].accepted.area = ObjectHandle{};
    EXPECT_FALSE(install_browser_inspection_presentation(session, views, inspect.request, viewport, presentation, now, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_TRUE(presentation.details.empty());
}

TEST_F(NwnAreaScenes, ViewerSessionRejectsNativeInputsAndUsesOnlyExternalSelectionMembership)
{
    // A procedural waypoint keeps this identity test independent of client-only
    // helper models, which the dedicated-server resource fixture omits.
    auto* native = kernel::objects().make<Waypoint>();
    const auto handle = native->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(handle); });
    ASSERT_TRUE(kernel::objects().components().set_position(handle, {100, 200, 300}));
    snapshot.view.objects.push_back({.object = handle, .position = {1, 2, 3}});
    const auto absent = scene_handle(ObjectType::door, 9000);
    ASSERT_FALSE(kernel::objects().valid(absent));
    snapshot.view.objects.push_back({.object = absent});
    start();
    finish();
    publish();
    ASSERT_FALSE(HasFatalFailure());
    viewer::PreviewRenderResources render{nullptr};
    ASSERT_TRUE(build(render)) << error;
    viewer::ViewerSession viewport{render};
    for (int invalid = 0; invalid < 4; ++invalid) {
        scenes[0]->owns_root_object = invalid == 0;
        scenes[0]->external_object_identities = invalid != 1;
        scenes[0]->is_area = invalid != 2;
        scenes[0]->root_object = invalid == 3 ? handle : ObjectHandle{};
        EXPECT_FALSE(viewport.install_prepared_area(scenes[0], "remote"));
        EXPECT_TRUE(scenes[0]);
        EXPECT_EQ(viewport.scene(), nullptr);
    }
    scenes[0]->root_object = ObjectHandle{};
    ASSERT_TRUE(viewport.install_prepared_area(scenes[0], "remote"));
    EXPECT_FALSE(scenes[0]);
    EXPECT_TRUE(viewport.set_area_object_selection(absent));
    EXPECT_FALSE(viewport.focus_area_object_selection());
    EXPECT_TRUE(viewport.set_area_object_selection(handle));
    EXPECT_EQ(viewport.active_object(), handle);
    EXPECT_EQ(viewport.local_active_object(), ObjectHandle{});
    EXPECT_EQ(viewport.local_area_object(), ObjectHandle{});
    EXPECT_TRUE(viewport.focus_area_object_selection());
    const auto position = viewport.camera().get_target();
    EXPECT_LT(glm::distance(position, glm::vec3(1, 2, 3)), 10.0f);
    const std::array selected{handle};
    EXPECT_FALSE(viewport.load_live_object(handle, "colliding local waypoint"));
    EXPECT_FALSE(viewport.refresh_live_object_visuals(selected).ok());
    EXPECT_FALSE(viewport.refresh_live_area_debug_geometry(selected).ok());
    EXPECT_FALSE(viewport.append_area_object_previews(selected, 0.5f).ok());
    EXPECT_FALSE(viewport.append_area_transient_visuals(selected).ok());
    EXPECT_FALSE(viewport.replace_area_transient_visuals({}, selected, snapshot.view.area).ok());
    EXPECT_FALSE(viewport.set_area_object_selection(scene_handle(ObjectType::waypoint, 9001)));
    EXPECT_EQ(kernel::objects().components().find_spatial(handle)->position, glm::vec3(100, 200, 300));
    viewport.clear();
    EXPECT_TRUE(kernel::objects().valid(handle));
}

TEST_F(NwnAreaScenes, GeometrylessExternalSelectionNeverFallsBackToCollidingLocalSpatialData)
{
    auto* native = kernel::objects().make<Door>();
    const auto handle = native->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(handle); });
    ASSERT_TRUE(kernel::objects().components().set_position(handle, {100, 200, 300}));
    snapshot.view.objects.push_back({.object = handle});
    start();
    finish();
    publish();
    viewer::PreviewRenderResources render{nullptr};
    ASSERT_TRUE(build(render)) << error;
    viewer::ViewerSession viewport{render};
    ASSERT_TRUE(viewport.install_prepared_area(scenes[0], "remote"));
    EXPECT_TRUE(viewport.set_area_object_selection(handle));
    const auto target = viewport.camera().get_target();
    EXPECT_FALSE(viewport.focus_area_object_selection());
    EXPECT_EQ(viewport.camera().get_target(), target);
    viewport.clear();
    EXPECT_TRUE(kernel::objects().valid(handle));
}

TEST_F(BrowserAreaPresentations, ListRowsInstallBeforeAppliedWithoutNativeObjectsOrChangesToOtherConsumers)
{
    prepare();
    install_area(area());
    const auto inspect = inspection();
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    applied(inspect);
    auto* scene = viewport.scene();
    const auto count = kernel::objects().object_count();
    const auto first = lists();
    EXPECT_TRUE(presentation.lists.empty());
    ASSERT_TRUE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error)) << error;
    ASSERT_EQ(presentation.lists.size(), 1u);
    EXPECT_EQ(presentation.lists[0].items.size(), 2u);
    EXPECT_EQ(presentation.lists[0].total, 5u);
    EXPECT_EQ(presentation.lists[0].selection, view_test::lists().pages[0].selection);
    EXPECT_EQ(presentation.lists[0].items[0].key, std::to_string(view_test::lists().pages[0].rows[0].member.to_ull()));
    EXPECT_EQ(presentation.lists[0].items[0].cells[1], "Épée");
    EXPECT_EQ(views.rows[4].phase, BrowserViewPhase::applying);
    EXPECT_EQ(presentation.list_request, first.request);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_FALSE(presentation.details.empty());
    EXPECT_FALSE(session.complete[resource - 1]);
    applied(first);
    EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    const auto second = lists(14);
    EXPECT_EQ(presentation.list_request, first.request);
    views.outgoing.push_back("pending control");
    EXPECT_FALSE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error));
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(presentation.list_request, first.request);
    views.outgoing.clear();
    ++std::get<ListViewSnapshot>(views.rows[5].snapshot).pages[0].selection.owner.version;
    EXPECT_FALSE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error));
    EXPECT_EQ(presentation.list_request, first.request);
    --std::get<ListViewSnapshot>(views.rows[5].snapshot).pages[0].selection.owner.version;
    ASSERT_TRUE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error));
    EXPECT_EQ(views.rows[4].phase, BrowserViewPhase::closing);
    EXPECT_EQ(presentation.list_request, second.request);
    EXPECT_EQ(viewport.scene(), scene);
    applied(second);
    auto stale = second;
    stale.op = ViewInterestOp::resync;
    stale.status = ViewInterestStatus::stale;
    receive(stale);
    EXPECT_TRUE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    EXPECT_TRUE(presentation.lists.empty());
    EXPECT_EQ(presentation.list_request, 0u);
    EXPECT_FALSE(presentation.details.empty());
    EXPECT_EQ(viewport.scene(), scene);
}

TEST_F(BrowserAreaPresentations, SelectionCloseReleasesRowsAndCancelsDelayedReplacement)
{
    prepare();
    install_area(area());
    const auto first = lists();
    ASSERT_TRUE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error));
    applied(first);
    auto* scene = viewport.scene();
    const auto second = lists(14, false);
    ASSERT_TRUE(close_browser_list_presentation(views, presentation, now, error));
    EXPECT_TRUE(presentation.lists.empty());
    EXPECT_EQ(presentation.list_request, 0u);
    EXPECT_EQ(views.rows[4].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(views.rows[5].cancelled);
    EXPECT_EQ(drain().size(), 1u);
    receive(second);
    EXPECT_EQ(views.rows[5].phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 1u);
    EXPECT_EQ(viewport.scene(), scene);
    for (auto accepted : {first, second}) {
        accepted.op = ViewInterestOp::closed;
        receive(accepted);
    }
    EXPECT_EQ(views.rows[4].phase, BrowserViewPhase::empty);
    EXPECT_EQ(views.rows[5].phase, BrowserViewPhase::empty);
    EXPECT_TRUE(close_browser_list_presentation(views, presentation, now, error));
    EXPECT_TRUE(drain().empty());
}

TEST_F(BrowserAreaPresentations, AreaReplacementAndDisconnectReleaseListsWithTheirParent)
{
    prepare();
    install_area(area());
    const auto inspect = inspection();
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    applied(inspect);
    const auto list = lists();
    ASSERT_TRUE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error));
    applied(list);
    const auto replacement = area(14);
    EXPECT_FALSE(presentation.lists.empty());
    ASSERT_TRUE(install_browser_area_presentation(session, views, request, assets, viewport, presentation, now, error));
    EXPECT_TRUE(presentation.lists.empty());
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_EQ(drain().size(), 4u); // Applied plus old area, inspection and list closes.
    applied(replacement);
    for (auto closed : {inspect, list}) {
        closed.op = ViewInterestOp::closed;
        receive(closed);
    }
    // The list fixture must target the new live parent, regardless of its slot.
    const auto pending = lists(15);
    ASSERT_TRUE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error));
    applied(pending);
    views = {}; // The connection reset releases staging before consumer reconciliation.
    EXPECT_TRUE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_TRUE(presentation.lists.empty());
    EXPECT_EQ(presentation.list_request, 0u);
}

TEST_F(BrowserAreaPresentations, ListLeaseParentSequenceAndControlFailuresHaveExplicitCleanup)
{
    prepare();
    install_area(area());
    const auto list = lists();
    auto* scene = viewport.scene();
    const auto start = now;
    now += view_transfer_lease_ms;
    EXPECT_FALSE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error));
    now = start;
    ++presentation.context.sequence;
    EXPECT_FALSE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error));
    --presentation.context.sequence;
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_TRUE(presentation.lists.empty());
    // A malformed accepted control fails after handoff, requiring connection reset.
    views.rows[4].accepted.area = ObjectHandle{};
    EXPECT_FALSE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_TRUE(presentation.lists.empty());
    EXPECT_EQ(presentation.list_request, 0u);
}

TEST_F(BrowserAreaPresentations, EmptyAreaAndListCleanupLeavePendingModuleInspectionAlone)
{
    prepare();
    views.capabilities |= 32;
    uint64_t module = 0;
    ASSERT_TRUE(open_browser_module(session, views, LanguageID::english, now, module, error));
    EXPECT_EQ(drain().size(), 1u);
    ASSERT_TRUE(close_browser_list_presentation(views, presentation, now, error));
    ASSERT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error));
    EXPECT_EQ(views.rows[6].request, module);
    EXPECT_EQ(views.rows[6].phase, BrowserViewPhase::opening);
    EXPECT_FALSE(views.rows[6].cancelled);
    EXPECT_TRUE(drain().empty());
}

TEST_F(BrowserAreaPresentations, NamedClassesInstallAsOwnedBatchesBeforeAppliedWithoutNativeOwners)
{
    prepare();
    install_area(area());
    const auto metadata = information(12);
    const auto count = kernel::objects().object_count();
    auto* scene = viewport.scene();
    const auto selected = classes(metadata.request, 13);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(presentation.classes.empty());
    EXPECT_EQ(views.rows[2].phase, BrowserViewPhase::ready);
    ASSERT_TRUE(install_browser_class_presentation(session, views, request, viewport, presentation, now, error)) << error;
    ASSERT_EQ(presentation.classes.size(), 2);
    EXPECT_EQ(presentation.inspection_request, selected.request);
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_EQ(views.rows[2].phase, BrowserViewPhase::applying);
    for (size_t i = 0; i < presentation.classes.size(); ++i) {
        const auto& row = presentation.classes[i];
        EXPECT_EQ(row.object, scene_handle(ObjectType::creature, static_cast<uint32_t>(500 + i)));
        EXPECT_FALSE(kernel::objects().valid(row.object));
        EXPECT_TRUE(row.read_only);
        ASSERT_EQ(row.rows.size(), 1);
        EXPECT_EQ(row.rows[0].slot, -1);
        EXPECT_EQ(row.text_view(row.rows[0].value), i ? "third" : "seventh");
    }
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(session.complete[resource - 1]);
    applied(selected);
    EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    const auto owned = presentation.classes;
    ASSERT_TRUE(close_browser_inspection_presentation(views, presentation, now, error));
    EXPECT_TRUE(presentation.classes.empty());
    EXPECT_EQ(presentation.inspection_request, 0);
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_NE(browser_information(views, metadata.request), nullptr);
    EXPECT_EQ(owned[0].text_view(owned[0].rows[0].value), "seventh");
}

TEST_F(BrowserAreaPresentations, NamedAndFixedInspectionsReplaceEachOtherInTheSameConsumer)
{
    prepare();
    install_area(area());
    const auto details = inspection(12);
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    applied(details);
    const auto metadata = information(13);
    const auto named = classes(metadata.request, 14);
    EXPECT_FALSE(presentation.details.empty());
    auto* scene = viewport.scene();
    ASSERT_TRUE(install_browser_class_presentation(session, views, request, viewport, presentation, now, error)) << error;
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_EQ(presentation.classes.size(), 2);
    applied(named);
    auto closed = details;
    closed.op = ViewInterestOp::closed;
    receive(closed);
    const auto replacement = inspection(15);
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    EXPECT_TRUE(presentation.classes.empty());
    EXPECT_EQ(presentation.details.size(), 1);
    EXPECT_EQ(presentation.inspection_request, replacement.request);
    EXPECT_EQ(viewport.scene(), scene);
}

TEST_F(BrowserAreaPresentations, NamedClassAdapterRejectsLateUnsupportedRowsWithoutReplacingOldConsumers)
{
    prepare();
    install_area(area());
    const auto metadata = information(12);
    const auto first = classes(metadata.request, 13);
    ASSERT_TRUE(install_browser_class_presentation(session, views, request, viewport, presentation, now, error));
    applied(first);
    const auto replacement = classes(metadata.request, 14);
    ASSERT_FALSE(HasFatalFailure());
    auto* scene = viewport.scene();
    auto& row = *std::ranges::find(views.rows, replacement.request, &BrowserView::request);
    auto& source = std::get<InspectionViewSnapshot>(row.snapshot);
    source.information[1].rows.push_back({"Different group", "Unsupported shape", "unchanged"});
    EXPECT_FALSE(install_browser_class_presentation(session, views, request, viewport, presentation, now, error));
    EXPECT_NE(error.find("group"), error.npos) << error;
    EXPECT_NE(error.find("[client/classes] install"), error.npos) << error;
    EXPECT_EQ(presentation.inspection_request, first.request);
    ASSERT_EQ(presentation.classes.size(), 2);
    EXPECT_EQ(presentation.classes[0].text_view(presentation.classes[0].rows[0].value), "seventh");
    EXPECT_EQ(row.phase, BrowserViewPhase::ready);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(viewport.scene(), scene);
}

TEST_F(BrowserAreaPresentations, NamedSelectionCloseCancelsDelayedReplacementAndPreservesSceneAndLists)
{
    prepare();
    install_area(area());
    const auto list = lists(12);
    ASSERT_TRUE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error));
    applied(list);
    const auto metadata = information(13);
    const auto first = classes(metadata.request, 14);
    ASSERT_TRUE(install_browser_class_presentation(session, views, request, viewport, presentation, now, error));
    applied(first);
    const auto delayed = classes(metadata.request, 15, false);
    auto* scene = viewport.scene();
    ASSERT_TRUE(close_browser_inspection_presentation(views, presentation, now, error));
    EXPECT_TRUE(presentation.classes.empty());
    EXPECT_EQ(presentation.list_request, list.request);
    EXPECT_FALSE(presentation.lists.empty());
    EXPECT_EQ(viewport.scene(), scene);
    (void)drain();
    receive(delayed);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(views.rows[3].phase, BrowserViewPhase::closing);
    EXPECT_FALSE(install_browser_class_presentation(session, views, delayed.request, viewport, presentation, now, error));
    EXPECT_TRUE(presentation.classes.empty());
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(drain().size(), 1);
}

TEST_F(BrowserAreaPresentations, NamedManifestResyncClearsOnlyInspectionThenDisconnectClearsTheArea)
{
    prepare();
    install_area(area());
    const auto metadata = information(12);
    const auto named = classes(metadata.request, 13);
    ASSERT_TRUE(install_browser_class_presentation(session, views, request, viewport, presentation, now, error));
    applied(named);
    const auto owned = presentation.classes;
    auto* scene = viewport.scene();
    auto resync = metadata;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    receive(resync);
    EXPECT_TRUE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    EXPECT_TRUE(presentation.classes.empty());
    EXPECT_EQ(presentation.inspection_request, 0);
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_FALSE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    views = {};
    EXPECT_TRUE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_EQ(owned[0].text_view(owned[0].rows[0].label), "Scholar <A>");
}

TEST_F(BrowserAreaPresentations, NamedClassPreflightAndPostHandoffFailuresHaveDistinctCleanup)
{
    prepare();
    install_area(area());
    const auto metadata = information(12);
    const auto named = classes(metadata.request, 13);
    auto& row = *std::ranges::find(views.rows, named.request, &BrowserView::request);
    auto* scene = viewport.scene();
    EXPECT_FALSE(install_browser_class_presentation(session, views, request, viewport, presentation, now + view_transfer_lease_ms, error));
    EXPECT_EQ(viewport.scene(), scene);
    ++presentation.context.sequence;
    EXPECT_FALSE(install_browser_class_presentation(session, views, request, viewport, presentation, now, error));
    --presentation.context.sequence;
    views.outgoing.push_back("pending control");
    EXPECT_FALSE(install_browser_class_presentation(session, views, request, viewport, presentation, now, error));
    EXPECT_TRUE(error.empty());
    views.outgoing.clear();
    EXPECT_TRUE(presentation.classes.empty());
    EXPECT_EQ(viewport.scene(), scene);
    row.accepted.toolset = true; // Corrupt the ack only; named inspections cannot carry an Area overlay flag.
    EXPECT_FALSE(install_browser_class_presentation(session, views, request, viewport, presentation, now, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_EQ(presentation.area_request, 0);
    EXPECT_TRUE(presentation.classes.empty());
}

TEST_F(BrowserAreaPresentations, CreationSelectionWaitsForInstalledMembersAndConsumesOnce)
{
    prepare_members();
    ASSERT_FALSE(HasFatalFailure());
    const auto original = snapshot.view.objects[0].object;
    const auto copy = snapshot.view.objects[1].object;
    ASSERT_TRUE(viewport.set_area_object_selection(original));
    auto source = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", original);
    ASSERT_TRUE(source);
    auto* scene = viewport.scene();
    const auto generation = viewport.scene_generation();
    for (bool receipt_first : {false, true}) {
        ASSERT_TRUE(viewport.set_area_object_selection(original));
        BrowserAuthoring authoring;
        authoring.phase = BrowserAuthoringPhase::ready;
        authoring.pending_key = {std::string(64, 'a'), 1, 1, std::string(64, 'b')};
        authoring.pending = WorkspaceIntent{};
        std::optional<BrowserCreationSelection> pending{{*source, authoring.pending_key}};
        const WorkspaceOutcomeReply outcome{authoring.pending_key, {WorkspaceOutcomeStatus::committed, 1},
            WorkspaceCreationHint{session.dependencies.world, session.generation, presentation.area, {copy}}};
        auto& installed = std::get<AreaViewSnapshot>(views.rows.front().snapshot);
        const auto copied = installed.view.objects.back();
        if (receipt_first) {
            installed.view.objects.pop_back();
            authoring.outcome = outcome;
            authoring.pending.reset();
            authoring.pending_key = {};
        }
        EXPECT_FALSE(take_browser_creation_selection(session, views, viewport, presentation, "selected.caf.json", authoring, pending));
        EXPECT_TRUE(pending);
        EXPECT_EQ(viewport.active_object(), original);
        if (receipt_first) { installed.view.objects.push_back(copied); }
        authoring.outcome = outcome;
        authoring.pending.reset();
        authoring.pending_key = {};
        auto selected = take_browser_creation_selection(session, views, viewport, presentation, "selected.caf.json", authoring, pending);
        ASSERT_TRUE(selected);
        EXPECT_EQ(selected->object, copy);
        EXPECT_FALSE(pending);
        ASSERT_TRUE(apply_browser_area_selection(*selected, session, views, viewport, presentation, "selected.caf.json", now, error)) << error;
        EXPECT_EQ(viewport.active_object(), copy);
        EXPECT_FALSE(take_browser_creation_selection(session, views, viewport, presentation, "selected.caf.json", authoring, pending));
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_EQ(viewport.scene_generation(), generation);
    }
}

TEST_F(BrowserAreaPresentations, CreationSelectionDropsStaleIntentAndHintlessReceipts)
{
    prepare_members();
    ASSERT_FALSE(HasFatalFailure());
    const auto original = snapshot.view.objects[0].object;
    const auto copy = snapshot.view.objects[1].object;
    ASSERT_TRUE(viewport.set_area_object_selection(original));
    const auto source = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", original);
    ASSERT_TRUE(source);
    for (int mode = 0; mode < 12; ++mode) {
        SCOPED_TRACE(mode);
        ASSERT_TRUE(viewport.set_area_object_selection(original));
        BrowserAuthoring authoring;
        authoring.phase = BrowserAuthoringPhase::ready;
        authoring.pending_key = {std::string(64, 'a'), 1, 1, std::string(64, 'b')};
        authoring.outcome = WorkspaceOutcomeReply{authoring.pending_key, {WorkspaceOutcomeStatus::committed, 1},
            WorkspaceCreationHint{session.dependencies.world, session.generation, presentation.area, {copy}}};
        std::optional<BrowserCreationSelection> pending{{*source, authoring.pending_key}};
        std::string_view path = "selected.caf.json";
        switch (mode) {
        case 0:
            ASSERT_TRUE(viewport.set_area_object_selection(copy));
            break;
        case 1:
            ++pending->source.context.subscription;
            break;
        case 2:
            ++pending->source.scene_generation;
            break;
        case 3:
            ++pending->source.catalog_generation;
            break;
        case 4:
            ++pending->source.area_request;
            break;
        case 5:
            pending->source.session_directory /= "old";
            break;
        case 6:
            authoring.phase = BrowserAuthoringPhase::disconnected;
            break;
        case 7:
            ++authoring.outcome->request.sequence;
            break;
        case 8:
            authoring.outcome->created.reset();
            break;
        case 9:
            ++authoring.outcome->created->generation;
            break;
        case 10:
            authoring.outcome->outcome.status = WorkspaceOutcomeStatus::rejected;
            break;
        case 11:
            path = "another.caf.json";
            break;
        }
        EXPECT_FALSE(take_browser_creation_selection(session, views, viewport, presentation, path, authoring, pending));
        EXPECT_FALSE(pending);
        EXPECT_EQ(viewport.active_object(), mode == 0 ? copy : original);
    }
}

TEST_F(BrowserAreaPresentations, SelectionUsesServerScopeEvenWhenNativeHandlesCollide)
{
    auto* native = kernel::objects().make<Waypoint>();
    ASSERT_NE(native, nullptr);
    const auto colliding = native->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(colliding); });
    ASSERT_TRUE(kernel::objects().components().set_position(colliding, {100, 200, 300}));
    const auto absent = scene_handle(ObjectType::door, 9000);
    snapshot.view.objects = {{.object = colliding, .position = {1, 2, 3}}, {.object = absent}};
    prepare();
    ASSERT_TRUE(viewport.load_live_object(colliding, "local waypoint"));
    EXPECT_EQ(viewport.local_active_object(), colliding);
    EXPECT_EQ(viewport.local_area_object(), ObjectHandle{});
    const auto local_generation = viewport.scene_generation();
    install_area(area());
    ASSERT_GT(viewport.scene_generation(), local_generation);
    const auto count = kernel::objects().object_count();
    for (const auto object : {colliding, absent}) {
        auto intent = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", object);
        ASSERT_TRUE(intent);
        EXPECT_EQ(intent->context, presentation.context);
        ASSERT_TRUE(apply_browser_area_selection(*intent, session, views, viewport, presentation, "selected.caf.json", now, error)) << error;
        EXPECT_EQ(intent->area_request, 0);
        EXPECT_EQ(viewport.active_object(), object);
        EXPECT_EQ(viewport.local_active_object(), ObjectHandle{});
        EXPECT_EQ(viewport.local_area_object(), ObjectHandle{});
    }
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::objects().components().find_spatial(colliding)->position, glm::vec3(100, 200, 300));
    EXPECT_FALSE(kernel::objects().valid(absent));
    EXPECT_FALSE(session.complete[resource - 1]);
}

TEST_F(BrowserAreaPresentations, RefreshRebindsSelectionToNewPublication)
{
    const auto object = scene_handle(ObjectType::door, 9000);
    snapshot.view.objects.push_back({.object = object});
    prepare();
    install_area(area());
    const auto retained = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", object);
    ASSERT_TRUE(retained);
    ASSERT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error)) << error;
    (void)drain();
    ++snapshot.context.sequence;
    const auto replacement = area(21);
    ASSERT_TRUE(install_browser_area_presentation(session, views, replacement.request, assets, viewport, presentation, now, error)) << error;
    EXPECT_FALSE(rebind_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", *retained));
    applied(replacement);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(browser_area_selection_current(session, views, viewport, presentation, "selected.caf.json", *retained));
    auto rebound = rebind_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", *retained);
    ASSERT_TRUE(rebound);
    EXPECT_EQ(rebound->context, presentation.context);
    EXPECT_NE(rebound->area_request, retained->area_request);
    ASSERT_TRUE(apply_browser_area_selection(*rebound, session, views, viewport, presentation, "selected.caf.json", now, error)) << error;
    EXPECT_EQ(viewport.active_object(), object);
}

TEST_F(BrowserAreaPresentations, RefreshDropsForeignOrRemovedSelection)
{
    const auto object = scene_handle(ObjectType::door, 9000);
    snapshot.view.objects.push_back({.object = object});
    prepare();
    install_area(area());
    const auto retained = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", object);
    ASSERT_TRUE(retained);
    for (int mismatch = 0; mismatch < 7; ++mismatch) {
        auto selection = *retained;
        if (mismatch == 0) { ++selection.context.world; }
        if (mismatch == 1) { ++selection.catalog_generation; }
        if (mismatch == 2) { ++selection.service_generation; }
        if (mismatch == 3) { selection.session_directory /= "different-session"; }
        if (mismatch == 4) { ++selection.resource; }
        if (mismatch == 5) { selection.object = scene_handle(ObjectType::door, 9001); }
        const auto path = mismatch == 6 ? "different.caf.json" : "selected.caf.json";
        EXPECT_FALSE(rebind_browser_area_selection(session, views, viewport, presentation, path, selection)) << mismatch;
    }
    EXPECT_EQ(viewport.active_object(), ObjectHandle{});
}

TEST_F(BrowserAreaPresentations, StaleSelectionIntentsAreConsumedWithoutChangingInstalledConsumers)
{
    const auto object = scene_handle(ObjectType::door, 9000);
    snapshot.view.objects.push_back({.object = object});
    prepare();
    install_area(area());
    const auto details = inspection();
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    applied(details);
    const auto captured = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", object);
    ASSERT_TRUE(captured);
    EXPECT_FALSE(capture_browser_area_selection(session, views, viewport, presentation, "other.caf.json", object));
    EXPECT_FALSE(capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", ObjectHandle{}));
    auto* scene = viewport.scene();
    for (int failure = 0; failure < 12; ++failure) {
        auto intent = *captured;
        if (failure == 0) { ++intent.context.world; }
        if (failure == 1) { ++intent.context.subscription; }
        if (failure == 2) { ++intent.context.sequence; }
        if (failure == 3) { ++intent.area_request; }
        if (failure == 4) { ++intent.catalog_generation; }
        if (failure == 5) { ++intent.service_generation; }
        if (failure == 6) { ++intent.scene_generation; }
        if (failure == 7) { ++intent.resource; }
        if (failure == 8) { intent.session_directory /= "previous-session"; }
        if (failure == 9) { ++intent.object.version; }
        if (failure == 10) { intent.object = scene_handle(ObjectType::door, 9001); }
        const auto path = failure == 11 ? "other.caf.json" : "selected.caf.json";
        EXPECT_FALSE(apply_browser_area_selection(intent, session, views, viewport, presentation, path, now, error)) << failure;
        EXPECT_EQ(intent.area_request, 0);
        EXPECT_NE(error.find("[client/selection]"), error.npos) << error;
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_EQ(viewport.active_object(), ObjectHandle{});
        EXPECT_EQ(presentation.inspection_request, details.request);
        EXPECT_FALSE(presentation.details.empty());
        EXPECT_TRUE(views.outgoing.empty());
    }
}

TEST_F(BrowserAreaPresentations, SelectionChangeClosesCurrentAndDelayedChildBatches)
{
    const auto object = scene_handle(ObjectType::door, 9000);
    snapshot.view.objects.push_back({.object = object});
    prepare();
    install_area(area());
    const auto details = inspection(12);
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    applied(details);
    const auto list = lists(13);
    ASSERT_TRUE(install_browser_list_presentation(session, views, request, viewport, presentation, now, error));
    applied(list);
    const auto metadata = information(14);
    // Only one transfer may be in flight: receive the replacement Classes
    // batch first, then leave the replacement list awaiting acceptance.
    (void)classes(metadata.request, 15);
    const auto pending_list = lists(16, false);
    auto intent = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", object);
    ASSERT_TRUE(intent);
    auto* scene = viewport.scene();
    ASSERT_TRUE(apply_browser_area_selection(*intent, session, views, viewport, presentation, "selected.caf.json", now, error)) << error;
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.active_object(), object);
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_TRUE(presentation.classes.empty());
    EXPECT_TRUE(presentation.lists.empty());
    EXPECT_EQ(presentation.inspection_request, 0);
    EXPECT_EQ(presentation.list_request, 0);
    EXPECT_NE(browser_information(views, metadata.request), nullptr);
    EXPECT_EQ(drain().size(), 3);
    receive(pending_list);
    EXPECT_EQ(views.rows[3].phase, BrowserViewPhase::closing);
    EXPECT_EQ(views.rows[5].phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 1);
    EXPECT_EQ(viewport.scene(), scene);
}

TEST_F(BrowserAreaPresentations, HighlightedSelectionStillInvalidatesInspectionAndIntentCannotReplay)
{
    const auto object = scene_handle(ObjectType::door, 9000);
    snapshot.view.objects.push_back({.object = object});
    prepare();
    install_area(area());
    ASSERT_TRUE(viewport.set_area_object_selection(object));
    const auto details = inspection();
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    applied(details);
    auto intent = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", object);
    ASSERT_TRUE(intent);
    ASSERT_TRUE(apply_browser_area_selection(*intent, session, views, viewport, presentation, "selected.caf.json", now, error));
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_EQ(drain().size(), 1);
    EXPECT_FALSE(apply_browser_area_selection(*intent, session, views, viewport, presentation, "selected.caf.json", now, error));
    EXPECT_EQ(viewport.active_object(), object);
    intent = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", presentation.area);
    ASSERT_TRUE(intent);
    ASSERT_TRUE(apply_browser_area_selection(*intent, session, views, viewport, presentation, "selected.caf.json", now, error));
    EXPECT_EQ(viewport.active_object(), ObjectHandle{});
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_TRUE(drain().empty());
}

TEST_F(BrowserAreaPresentations, ReconnectAndSamePathSceneReplacementInvalidateCapturedSelections)
{
    const auto object = scene_handle(ObjectType::door, 9000);
    snapshot.view.objects.push_back({.object = object});
    prepare();
    install_area(area());
    const auto captured = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", object);
    ASSERT_TRUE(captured);
    const auto directory = session.directory;
    session.directory /= "reconnected";
    auto intent = *captured;
    EXPECT_FALSE(apply_browser_area_selection(intent, session, views, viewport, presentation, "selected.caf.json", now, error));
    session.directory = directory;
    ++views.world;
    intent = *captured;
    EXPECT_FALSE(apply_browser_area_selection(intent, session, views, viewport, presentation, "selected.caf.json", now, error));
    --views.world;
    ASSERT_TRUE(build(render)) << error;
    ASSERT_TRUE(viewport.install_prepared_area(scenes[0], "selected.caf.json"));
    EXPECT_NE(viewport.scene_generation(), presentation.scene_generation);
    EXPECT_FALSE(capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", object));
    intent = *captured;
    EXPECT_FALSE(apply_browser_area_selection(intent, session, views, viewport, presentation, "selected.caf.json", now, error));
    EXPECT_TRUE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_EQ(presentation.area_request, 0);
    EXPECT_GT(viewport.scene_generation(), captured->scene_generation);
}

TEST_F(BrowserAreaPresentations, SelectionControlFailureClearsConsumerForReset)
{
    const auto object = scene_handle(ObjectType::door, 9000);
    snapshot.view.objects.push_back({.object = object});
    prepare();
    install_area(area());
    const auto details = inspection();
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, request, viewport, presentation, now, error));
    applied(details);
    auto intent = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", object);
    ASSERT_TRUE(intent);
    views.rows[2].accepted.key.context.world = 0; // Make close encoding fail after the valid selection.
    EXPECT_FALSE(apply_browser_area_selection(*intent, session, views, viewport, presentation, "selected.caf.json", now, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_EQ(presentation.area_request, 0);
    EXPECT_TRUE(presentation.details.empty());
}

TEST_F(BrowserAreaPresentations, ExplicitLoadingDiscoversAcquiresAndInstallsWithoutAuthoredDocument)
{
    prepare_loading();
    const auto count = kernel::objects().object_count();
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, now), BrowserAreaLoadingPhase::idle);
    EXPECT_EQ(views.world, 0);
    EXPECT_TRUE(views.outgoing.empty());
    const auto accepted = load_receipt();
    ASSERT_FALSE(HasFailure());
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::ready);
    EXPECT_EQ(viewport.scene(), nullptr);
    finish_loading();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_NE(viewport.scene(), nullptr);
    EXPECT_EQ(presentation.area_request, accepted.request);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::applying);
    EXPECT_FALSE(session.complete[resource - 1]);
    EXPECT_TRUE(loading.assets.areas.empty());
    EXPECT_EQ(loading.assets.tiles.phase, NwnTileAssetPhase::idle);
    EXPECT_EQ(kernel::objects().object_count(), count);
    applied(accepted);
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, now), BrowserAreaLoadingPhase::installed);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_TRUE(cancel_browser_area_loading(session, views, loading, now, error));
    EXPECT_EQ(loading.phase, BrowserAreaLoadingPhase::idle);
    EXPECT_NE(viewport.scene(), nullptr); // Installed consumer has its own close.
    EXPECT_EQ(presentation.area_request, accepted.request);
    ASSERT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error));
}

TEST_F(BrowserAreaPresentations, NativeLoadingSelectionDetailsAndReplacementUseOnlyProjectedState)
{
    snapshot.view.objects.push_back({.object = scene_handle(ObjectType::waypoint, 9000), .position = {2, 3, 4}});
    prepare_loading();
    const auto count = kernel::objects().object_count();
    const auto first = load_receipt();
    finish_loading();
    ASSERT_FALSE(HasFailure());
    applied(first);
    EXPECT_TRUE(viewport.scene()->external_object_identities);
    auto selected = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", snapshot.view.objects[0].object);
    ASSERT_TRUE(selected);
    ASSERT_TRUE(apply_browser_area_selection(*selected, session, views, viewport, presentation, "selected.caf.json", now, error)) << error;
    EXPECT_EQ(viewport.active_object(), snapshot.view.objects[0].object);
    EXPECT_EQ(viewport.local_active_object(), ObjectHandle{});
    EXPECT_EQ(viewport.local_area_object(), ObjectHandle{});
    const auto details = inspection(12, "Native authored name");
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, details.request, viewport, presentation, now, error)) << error;
    applied(details);
    ASSERT_EQ(presentation.details.size(), 1);
    EXPECT_NE(presentation.details[0].text.find("Native authored name"), std::string::npos);
    auto* previous = viewport.scene();
    const auto replacement = load_receipt(13);
    ASSERT_FALSE(HasFailure());
    EXPECT_EQ(viewport.scene(), previous);
    EXPECT_EQ(presentation.inspection_request, details.request);
    finish_loading();
    ASSERT_FALSE(HasFailure());
    EXPECT_NE(viewport.scene(), previous);
    EXPECT_EQ(presentation.area_request, replacement.request);
    EXPECT_TRUE(presentation.details.empty());
    applied(replacement);
    EXPECT_EQ(kernel::objects().object_count(), count);
    for (const auto& row : session.catalog) {
        if (row.type != ResourceType::caf) { continue; }
        EXPECT_FALSE(session.complete[row.id - 1]);
        EXPECT_EQ(session.received[row.id - 1], 0);
        EXPECT_FALSE(fs::exists(session.resources_path / row.path));
    }
    views = {};
    EXPECT_TRUE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_EQ(presentation.area_request, 0);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(BrowserAreaPresentations, LegacyFormatsAreRejectedAndNativeCancellationNeverAcquiresDocuments)
{
    prepare_loading();
    for (const auto type : {ResourceType::are, ResourceType::caf}) {
        for (const auto format : {"json", "gff"}) {
            if (type == ResourceType::caf && std::string_view(format) == "json") { continue; }
            session.catalog[resource - 1].type = type;
            session.catalog[resource - 1].format = format;
            EXPECT_FALSE(begin_browser_area_loading(session, views, resource, true, now, loading, error));
            EXPECT_EQ(views.world, 0);
            EXPECT_EQ(loading.phase, BrowserAreaLoadingPhase::idle);
            EXPECT_TRUE(views.outgoing.empty());
            EXPECT_TRUE(session.queued.empty());
        }
    }
    session.catalog[resource - 1].type = ResourceType::caf;
    session.catalog[resource - 1].format = "json";
    const auto delayed = load_receipt(11, false);
    ASSERT_FALSE(HasFailure());
    ASSERT_TRUE(cancel_browser_area_loading(session, views, loading, now, error));
    receive(delayed);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 1);
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_TRUE(session.queued.empty());
    EXPECT_FALSE(session.pending);
    EXPECT_FALSE(session.complete[resource - 1]);
}

TEST_F(BrowserAreaPresentations, LoadingInvalidDemandAndDiscoveryCancellationNeverOpenAnArea)
{
    prepare_loading();
    for (const auto id : {uint32_t{0}, uint32_t{1}, uint32_t{999}}) {
        EXPECT_FALSE(begin_browser_area_loading(session, views, id, true, now, loading, error));
        EXPECT_EQ(views.world, 0);
        EXPECT_EQ(loading.phase, BrowserAreaLoadingPhase::idle);
        EXPECT_TRUE(views.outgoing.empty());
    }
    ASSERT_TRUE(begin_browser_area_loading(session, views, resource, true, now, loading, error));
    EXPECT_EQ(loading.request, 0);
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, now), BrowserAreaLoadingPhase::loading);
    EXPECT_EQ(drain().size(), 1);
    ASSERT_TRUE(cancel_browser_area_loading(session, views, loading, now, error));
    receive(BrowserMessage{.kind = BrowserMessageKind::view_capabilities, .world = 7, .generation = 1, .request = views.discovery_request, .capabilities = 29});
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, now), BrowserAreaLoadingPhase::idle);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_FALSE(session.complete[resource - 1]);
}

TEST_F(BrowserAreaPresentations, LoadingCancellationWaitsForDelayedAcceptanceBeforeRetryAdmission)
{
    prepare_loading();
    const auto delayed = load_receipt(11, false);
    ASSERT_FALSE(HasFailure());
    EXPECT_FALSE(begin_browser_area_loading(session, views, resource, true, now, loading, error));
    EXPECT_EQ(loading.request, delayed.request);
    ASSERT_TRUE(cancel_browser_area_loading(session, views, loading, now, error));
    EXPECT_TRUE(views.rows[0].cancelled);
    ASSERT_TRUE(begin_browser_area_loading(session, views, resource, true, now, loading, error));
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::loading);
    EXPECT_EQ(loading.request, 0);
    receive(delayed);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 1);
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::loading);
    EXPECT_NE(loading.request, 0);
    EXPECT_NE(loading.request, delayed.request);
    EXPECT_EQ(drain().size(), 1);
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_FALSE(session.complete[resource - 1]);
}

TEST_F(BrowserAreaPresentations, LoadingResyncReopensWithinOriginalLeaseAndDenialDoesNotRetry)
{
    prepare_loading();
    auto accepted = load_receipt();
    ASSERT_FALSE(HasFailure());
    const auto started = loading.started_ms;
    auto reply = accepted;
    reply.op = ViewInterestOp::resync;
    reply.status = ViewInterestStatus::stale;
    receive(reply);
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::loading);
    EXPECT_EQ(loading.request, 0u);
    EXPECT_EQ(loading.started_ms, started);
    (void)drain();
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::loading);
    ASSERT_NE(loading.request, 0u);
    EXPECT_NE(loading.request, accepted.request);
    EXPECT_EQ(drain().size(), 1u);
    accepted.request = loading.request;
    ++accepted.key.context.subscription;
    snapshot.context = accepted.key.context;
    download(accepted, snapshot);
    finish_loading();
    ASSERT_EQ(loading.phase, BrowserAreaLoadingPhase::installed) << loading.diagnostic;
    applied(accepted);
    accepted = load_receipt(13);
    reply = accepted;
    reply.op = ViewInterestOp::rejected;
    reply.status = ViewInterestStatus::stale;
    receive(reply);
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::failed);
    (void)drain();
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::failed);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(BrowserAreaPresentations, LoadingDiscoveryAndReadyLeasesFailWithoutRetry)
{
    prepare_loading();
    ASSERT_TRUE(begin_browser_area_loading(session, views, resource, true, now, loading, error));
    (void)drain();
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, now), BrowserAreaLoadingPhase::failed);
    EXPECT_NE(loading.diagnostic.find("timed out"), std::string::npos);
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, now), BrowserAreaLoadingPhase::failed);
    EXPECT_TRUE(views.outgoing.empty());
    views = {};
    loading = {};
    const auto accepted = load_receipt();
    ASSERT_FALSE(HasFailure());
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, now), BrowserAreaLoadingPhase::failed);
    EXPECT_NE(loading.diagnostic.find("lease expired"), std::string::npos);
    EXPECT_EQ(loading.request, accepted.request);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 1);
    EXPECT_EQ(viewport.scene(), nullptr);
}

TEST_F(BrowserAreaPresentations, LoadingMissingAssetsPreserveOldConsumerAndCloseOnlyReplacement)
{
    prepare_loading();
    const auto first = load_receipt();
    finish_loading();
    ASSERT_FALSE(HasFatalFailure());
    applied(first);
    auto* scene = viewport.scene();
    snapshot.view.tileset = "missing_tileset";
    const auto replacement = load_receipt(12);
    ASSERT_FALSE(HasFailure());
    for (int i = 0; i < 10 && loading.phase == BrowserAreaLoadingPhase::loading; ++i) {
        (void)advance_browser_area_loading(session, views, loading, viewport, presentation, ++now);
    }
    EXPECT_EQ(loading.phase, BrowserAreaLoadingPhase::failed) << loading.diagnostic;
    EXPECT_FALSE(loading.diagnostic.empty());
    EXPECT_NE(loading.diagnostic.find("[client/area]"), std::string::npos);
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(presentation.area_request, first.request);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_EQ(views.rows[1].request, replacement.request);
    EXPECT_EQ(views.rows[1].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(loading.assets.areas.empty());
    EXPECT_EQ(drain().size(), 1);
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, now), BrowserAreaLoadingPhase::failed);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(BrowserAreaPresentations, LoadingReplacementPublishesOnlyAtDrainedHandoff)
{
    prepare_loading();
    const auto first = load_receipt();
    finish_loading();
    ASSERT_FALSE(HasFatalFailure());
    applied(first);
    auto* scene = viewport.scene();
    const auto replacement = load_receipt(12);
    ASSERT_FALSE(HasFailure());
    for (int i = 0; i < 100 && loading.assets.tiles.phase != NwnTileAssetPhase::ready; ++i) {
        ASSERT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::loading) << loading.diagnostic;
        if (!session.queued.empty()) { exchange(); }
    }
    ASSERT_EQ(loading.assets.tiles.phase, NwnTileAssetPhase::ready);
    views.outgoing.push_back("pending control");
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::loading);
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(presentation.area_request, first.request);
    views.outgoing.clear();
    ASSERT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::installed) << loading.diagnostic;
    EXPECT_NE(viewport.scene(), scene);
    EXPECT_EQ(presentation.area_request, replacement.request);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::closing);
    EXPECT_EQ(views.rows[1].phase, BrowserViewPhase::applying);
    EXPECT_FALSE(session.complete[resource - 1]);
}

TEST_F(BrowserAreaPresentations, LoadingChangedSessionDoesNotCloseReusedRequests)
{
    prepare_loading();
    (void)load_receipt(11, false);
    ASSERT_FALSE(HasFailure());
    const auto original_directory = session.directory;
    session.directory /= "new-session";
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::failed);
    EXPECT_FALSE(views.rows[0].cancelled);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_TRUE(cancel_browser_area_loading(session, views, loading, now, error));
    EXPECT_FALSE(views.rows[0].cancelled);
    session.directory = original_directory;
}

TEST_F(BrowserAreaPresentations, LoadingInvalidAcknowledgmentRequiresResetAfterHandoff)
{
    prepare_loading();
    (void)load_receipt();
    ASSERT_FALSE(HasFailure());
    // Invalid mixed roots are rejected by applied/close encoding, after the
    // area snapshot and complete asset graph have passed their own validation.
    views.rows[0].accepted.module = scene_handle(ObjectType::module, 101);
    for (int i = 0; i < 100 && loading.phase == BrowserAreaLoadingPhase::loading; ++i) {
        (void)advance_browser_area_loading(session, views, loading, viewport, presentation, ++now);
        if (!session.queued.empty()) { exchange(); }
    }
    EXPECT_EQ(loading.phase, BrowserAreaLoadingPhase::reset_required) << loading.diagnostic;
    EXPECT_FALSE(loading.diagnostic.empty());
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_EQ(presentation.area_request, 0);
    EXPECT_FALSE(begin_browser_area_loading(session, views, resource, true, now, loading, error));
}

TEST_F(BrowserAreaPresentations, LoadingInstalledDisconnectReleasesConsumersAndDoesNotReopen)
{
    prepare_loading();
    const auto accepted = load_receipt();
    finish_loading();
    ASSERT_FALSE(HasFatalFailure());
    applied(accepted);
    views = {};
    session.phase = BrowserPhase::failed;
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::failed);
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_EQ(presentation.area_request, 0);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(advance_browser_area_loading(session, views, loading, viewport, presentation, ++now), BrowserAreaLoadingPhase::failed);
}

TEST_F(BrowserAreaPresentations, LocalWorkbenchBindingDrivesNamedWireAndOwnedClasses)
{
    std::vector<WorkbenchInformationBinding> bindings;
    ASSERT_TRUE(ui_bindings(R"(
        type Binding { surface: string; view: string; };
        fn __toolset_information_bindings_v1(): array!(Binding) {
            return {Binding { surface = "classes", view = "progression" }};
        }
    )",
        bindings))
        << error;
    ASSERT_EQ(bindings.size(), 1);
    EXPECT_EQ(bindings[0].view, "progression");
    prepare_members();
    ASSERT_FALSE(HasFatalFailure());
    const auto metadata = information(12);
    const std::array owners{snapshot.view.objects[0].object, snapshot.view.objects[1].object};
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(open_browser_workbench_presentations(session, views, viewport, presentation,
        "selected.caf.json", metadata.request, bindings, ObjectWorkbenchSurface::classes,
        owners, LanguageID::french, now, request, error))
        << error;
    const auto messages = drain();
    ASSERT_EQ(messages.size(), 1);
    const std::string_view bytes = messages[0];
    ViewInterestMessage opened;
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&opened, 1}, error)) << error;
    ASSERT_EQ(opened.information.size(), 2);
    EXPECT_EQ(opened.key.kind, ViewKind::inspections);
    EXPECT_EQ(opened.source_sequence, presentation.context.sequence);
    EXPECT_EQ(opened.manifest_subscription, metadata.key.context.subscription);
    EXPECT_EQ(opened.propset_generation, 9);
    InspectionViewSnapshot source{{7, 13, 1}, snapshot.view.area, {}, 9, opened.manifest_subscription};
    for (size_t i = 0; i < owners.size(); ++i) {
        EXPECT_EQ(opened.information[i], (NamedInspectionSelection{owners[i], "progression", 2, LanguageID::french}));
        EXPECT_FALSE(kernel::objects().valid(owners[i]));
        source.information.push_back({opened.information[i], {{"Career", "Rank <A>", "tier & β"}}});
    }
    auto accepted = opened;
    accepted.op = ViewInterestOp::accepted;
    accepted.key.context = source.context;
    accepted.source_sequence = 0;
    accepted.information.clear();
    download(accepted, source);
    ASSERT_TRUE(install_browser_class_presentation(session, views, request, viewport, presentation, now, error)) << error;
    applied(accepted);
    ASSERT_EQ(presentation.classes.size(), owners.size());
    for (const auto& item : presentation.classes) {
        ASSERT_EQ(item.rows.size(), 1);
        EXPECT_EQ(item.text_view(item.rows[0].value), "tier & β");
        EXPECT_TRUE(item.read_only);
    }
    EXPECT_FALSE(session.complete[resource - 1]);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(BrowserAreaPresentations, InventoryBindingSelectsAlternateProfileItemView)
{
    std::vector<WorkbenchInformationBinding> bindings;
    ASSERT_TRUE(ui_bindings(R"(
        type Binding { surface: string; view: string; };
        fn __toolset_information_bindings_v1(): array!(Binding) {
            return {Binding { surface = "classes", view = "progression" },
                Binding { surface = "inventory", view = "pack_cell" }};
        }
    )",
        bindings))
        << error;
    const ObjectHandle item{ObjectID{900002}, ObjectType::item, 3};
    NamedInspectionSelection selected;
    ASSERT_TRUE(select_workbench_information(bindings, ObjectWorkbenchSurface::inventory,
        {&item, 1}, LanguageID::french, {&selected, 1}, error))
        << error;
    EXPECT_EQ(selected, (NamedInspectionSelection{item, "pack_cell", 2, LanguageID::french}));
    auto wrong = item;
    wrong.type = ObjectType::creature;
    EXPECT_FALSE(select_workbench_information(bindings, ObjectWorkbenchSurface::inventory,
        {&wrong, 1}, LanguageID::french, {&selected, 1}, error));
    EXPECT_EQ(selected.object, item);
}

TEST_F(BrowserAreaPresentations, WorkbenchBindingShapesAndNamesFailAtomically)
{
    const std::vector<WorkbenchInformationBinding> retained{{ObjectWorkbenchSurface::classes, "retained"}};
    auto output = retained;
    for (const auto source : {
             "fn other(): int { return 0; }",
             "fn __toolset_information_bindings_v1(): int { return 1; }",
             "fn __toolset_information_bindings_v1(): array!(int) { return {}; }",
             "type B { surface: string; view: int; }; fn __toolset_information_bindings_v1(): array!(B) { return {}; }",
             "type B { surface: string; view: string; }; fn __toolset_information_bindings_v1(): array!(B) { return {B {surface = \"bogus\", view = \"x\"}}; }",
             "type B { surface: string; view: string; }; fn __toolset_information_bindings_v1(): array!(B) { return {B {surface = \"feats\", view = \"x\"}}; }",
             "type B { surface: string; view: string; }; fn __toolset_information_bindings_v1(): array!(B) { return {B {surface = \"classes\", view = \"\"}}; }",
             "type B { surface: string; view: string; }; fn __toolset_information_bindings_v1(): array!(B) { return {B {surface = \"classes\", view = \"x\"}, B {surface = \"classes\", view = \"y\"}}; }"}) {
        EXPECT_FALSE(ui_bindings(source, output));
        EXPECT_EQ(output, retained);
        EXPECT_NE(error.find("[client/workbench]"), error.npos);
    }
    ASSERT_TRUE(ui_bindings("type B { surface: string; view: string; }; fn __toolset_information_bindings_v1(): array!(B) { return {}; }", output)) << error;
    EXPECT_TRUE(output.empty());
    const auto owner = scene_handle(ObjectType::creature, 500);
    std::array selected{NamedInspectionSelection{owner, "retained", 2}};
    const auto before = selected;
    EXPECT_FALSE(select_workbench_information(output, ObjectWorkbenchSurface::classes, {&owner, 1}, LanguageID::english, selected, error));
    EXPECT_EQ(selected, before);
    for (const auto& name : {std::string{}, std::string(257, 'x'), std::string{"bad\0name", 8}, std::string{"\xff"}}) {
        const std::array invalid{WorkbenchInformationBinding{ObjectWorkbenchSurface::classes, name}};
        EXPECT_FALSE(select_workbench_information(invalid, ObjectWorkbenchSurface::classes, {&owner, 1}, LanguageID::english, selected, error));
        EXPECT_EQ(selected, before);
    }
}

TEST_F(BrowserAreaPresentations, DetailsBindingUsesAlternateNamesForMixedOwnerTypes)
{
    std::vector<WorkbenchInformationBinding> bindings;
    ASSERT_TRUE(ui_bindings(R"(
        type Binding { surface: string; view: string; };
        fn __toolset_information_bindings_v1(): array!(Binding) {
            return {Binding { surface = "details", view = "attributes" }};
        }
    )",
        bindings))
        << error;
    const std::array owners{scene_handle(ObjectType::item, 900002), scene_handle(ObjectType::creature, 900003),
        scene_handle(ObjectType::area, 900004)};
    std::array<NamedInspectionSelection, 3> selected;
    ASSERT_TRUE(select_workbench_information(bindings, ObjectWorkbenchSurface::details, owners,
        LanguageID::french, selected, error))
        << error;
    for (size_t i = 0; i < owners.size(); ++i) {
        EXPECT_EQ(selected[i], (NamedInspectionSelection{owners[i], "attributes", 2, LanguageID::french}));
    }
    const auto saved = selected;
    auto invalid = owners;
    invalid[1] = ObjectHandle{};
    EXPECT_FALSE(select_workbench_information(bindings, ObjectWorkbenchSurface::details, invalid,
        LanguageID::french, selected, error));
    EXPECT_EQ(selected, saved);
}

TEST_F(BrowserAreaPresentations, WorkbenchInformationRejectsInvalidOwnerBatchesAndUnsupportedSurfaces)
{
    const std::array bindings{WorkbenchInformationBinding{ObjectWorkbenchSurface::classes, "declared"}};
    const auto owner = scene_handle(ObjectType::creature, 500);
    std::array objects{owner, scene_handle(ObjectType::creature, 501)};
    std::array output{NamedInspectionSelection{owner, "retained", 2}, NamedInspectionSelection{owner, "retained2", 2}};
    const auto before = output;
    for (int failure = 0; failure < 6; ++failure) {
        auto invalid = objects;
        auto surface = ObjectWorkbenchSurface::classes;
        auto language = LanguageID::english;
        if (failure == 0) { invalid[1] = invalid[0]; }
        if (failure == 1) { invalid[1].type = ObjectType::door; }
        if (failure == 2) { invalid[1].id = object_invalid; }
        if (failure == 3) { invalid[1].version = ObjectHandle::max_version; }
        if (failure == 4) { surface = ObjectWorkbenchSurface::feats; }
        if (failure == 5) { language = static_cast<LanguageID>(UINT32_MAX); }
        EXPECT_FALSE(select_workbench_information(bindings, surface, invalid, language, output, error));
        EXPECT_EQ(output, before);
    }
    EXPECT_FALSE(select_workbench_information(bindings, ObjectWorkbenchSurface::classes, {}, LanguageID::english, output, error));
    EXPECT_FALSE(select_workbench_information(bindings, ObjectWorkbenchSurface::classes, objects, LanguageID::english, {}, error));
    std::vector<ObjectHandle> too_many(17, owner);
    EXPECT_FALSE(select_workbench_information(bindings, ObjectWorkbenchSurface::classes, too_many, LanguageID::english, output, error));
    EXPECT_EQ(output, before);
}

TEST_F(BrowserAreaPresentations, WorkbenchRequestsRejectForeignAndStaleScopeBeforeQueuing)
{
    prepare_members();
    ASSERT_FALSE(HasFatalFailure());
    const auto metadata = information(12);
    const auto owner = snapshot.view.objects[0].object;
    const auto sequence = session.sequence;
    auto* retained_scene = viewport.scene();
    for (int failure = 0; failure < 10; ++failure) {
        std::array bindings{WorkbenchInformationBinding{ObjectWorkbenchSurface::classes, "progression"}};
        auto invalid = presentation;
        auto object = owner;
        auto active = "selected.caf.json";
        auto manifest = metadata.request;
        if (failure == 0) { object = scene_handle(ObjectType::creature, 999); }
        if (failure == 1) { ++object.version; }
        if (failure == 2) { ++invalid.context.world; }
        if (failure == 3) { ++invalid.scene_generation; }
        if (failure == 4) { ++invalid.service_generation; }
        if (failure == 5) { ++invalid.context.sequence; }
        if (failure == 6) { active = "other.caf.json"; }
        if (failure == 7) { manifest = 999; }
        if (failure == 8) { bindings[0].view = "unadvertised"; }
        if (failure == 9) { std::get<PropsetManifestView>(views.rows[12].snapshot).manifest.views[0].presentation_clients = 1; }
        uint64_t output = 1234;
        EXPECT_FALSE(open_browser_workbench_presentations(session, views, viewport, invalid, active, manifest,
            bindings, ObjectWorkbenchSurface::classes, {&object, 1}, LanguageID::english, now, output, error))
            << failure;
        EXPECT_EQ(output, 1234);
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_TRUE(views.outgoing.empty());
        EXPECT_EQ(viewport.scene(), retained_scene);
    }
}

TEST_F(BrowserAreaPresentations, InstalledSheetBorrowMatchesSurfaceLanguageAndFullServerOwner)
{
    prepare_members();
    ASSERT_FALSE(HasFatalFailure());
    const auto count = kernel::objects().object_count();
    const auto owner = snapshot.view.objects.front().object;
    const auto received = sheets();
    ASSERT_FALSE(HasFailure());
    const ObjectInspectionSelection sheet{owner, ObjectInspectionSurface::creature_sheet};
    const auto lookup = [&](const ObjectInspectionSelection& selected) {
        return browser_area_inspection(session, views, viewport, presentation, "selected.caf.json", selected);
    };
    EXPECT_EQ(lookup(sheet), nullptr); // Receipt alone never publishes a widget.
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, received.request, viewport, presentation, now, error)) << error;
    ASSERT_NE(lookup(sheet), nullptr);
    EXPECT_EQ(lookup(sheet)->rows[0].value, "Selection 1");
    applied(received);
    ASSERT_NE(lookup({owner}), nullptr);
    EXPECT_EQ(lookup({owner})->rows[0].value, "Selection 0");
    ASSERT_NE(lookup({owner, ObjectInspectionSurface::creature_sheet, LanguageID::french}), nullptr);
    EXPECT_EQ(lookup({owner, ObjectInspectionSurface::creature_sheet, LanguageID::french})->rows[0].value, "Selection 2");
    EXPECT_EQ(lookup({owner, ObjectInspectionSurface::creature_sheet, LanguageID::german}), nullptr);
    auto reused = owner;
    ++reused.version;
    EXPECT_EQ(lookup({reused, ObjectInspectionSurface::creature_sheet}), nullptr);
    EXPECT_EQ(lookup({snapshot.view.objects[1].object, ObjectInspectionSurface::creature_sheet}), nullptr);
    const auto owned = *lookup(sheet);
    ASSERT_TRUE(close_browser_inspection_presentation(views, presentation, now, error)) << error;
    EXPECT_EQ(lookup(sheet), nullptr);
    EXPECT_EQ(owned.rows[0].value, "Selection 1");
    EXPECT_FALSE(kernel::objects().valid(owner));
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(BrowserAreaPresentations, SheetBorrowRejectsStaleSceneParentAndReceiptCorrelation)
{
    prepare_members();
    ASSERT_FALSE(HasFatalFailure());
    const auto received = sheets();
    ASSERT_TRUE(install_browser_inspection_presentation(session, views, received.request, viewport, presentation, now, error)) << error;
    applied(received);
    const ObjectInspectionSelection selected{snapshot.view.objects[0].object, ObjectInspectionSurface::creature_sheet};
    ASSERT_NE(browser_area_inspection(session, views, viewport, presentation, "selected.caf.json", selected), nullptr);
    for (int failure = 0; failure < 12; ++failure) {
        auto input = views;
        auto consumer = presentation;
        auto& row = input.rows[2];
        auto& batch = std::get<InspectionViewSnapshot>(row.snapshot);
        if (failure == 0) { ++consumer.scene_generation; }
        if (failure == 1) { ++consumer.service_generation; }
        if (failure == 2) { consumer.session_directory /= "reconnected"; }
        if (failure == 3) { ++row.accepted.key.context.sequence; }
        if (failure == 4) { ++row.parent; }
        if (failure == 5) { row.phase = BrowserViewPhase::ready; }
        if (failure == 6) { row.manifest_request = 1; }
        if (failure == 7) { ++batch.context.subscription; }
        if (failure == 8) { ++batch.views[1].selection.object.version; }
        if (failure == 9) { consumer.details.pop_back(); }
        if (failure == 10) { row.requested_scope = ObjectHandle{}; }
        if (failure == 11) { consumer.details[1].status = ObjectDetailsStatus::invalid_data; }
        EXPECT_EQ(browser_area_inspection(session, input, viewport, consumer, "selected.caf.json", selected), nullptr) << failure;
    }
    EXPECT_EQ(browser_area_inspection(session, views, viewport, presentation, "other.caf.json", selected), nullptr);
    auto change = capture_browser_area_selection(session, views, viewport, presentation,
        "selected.caf.json", snapshot.view.objects[1].object);
    ASSERT_TRUE(change);
    ASSERT_TRUE(apply_browser_area_selection(*change, session, views, viewport, presentation, "selected.caf.json", now, error)) << error;
    EXPECT_EQ(browser_area_inspection(session, views, viewport, presentation, "selected.caf.json", selected), nullptr);
}

namespace {
class BrowserClientViewport : public BrowserAreaPresentations {
protected:
    TestGfxRuntime gfx;
    std::unique_ptr<ClientViewerViewport> client;
    static constexpr ClientViewportRect rectangle{0, 0, 256, 256};

    void SetUp() override
    {
        BrowserAreaPresentations::SetUp();
        if (!gfx.initialize()) { GTEST_SKIP() << "Offscreen graphics context unavailable"; }
        client = std::make_unique<ClientViewerViewport>(gfx.context);
    }
    void TearDown() override
    {
        client.reset(); // Release renderer consumers before their cache mount.
        BrowserAreaPresentations::TearDown();
    }
    viewer::ViewerSession* prepare_client()
    {
        return client->prepare_browser_area(session, views, loading, presentation, ++now, rectangle);
    }
    viewer::ViewerSession* finish_client_loading()
    {
        for (size_t step = 0; step < 1000; ++step) {
            auto* prepared = prepare_client();
            if (prepared) { return prepared; }
            if (loading.phase != BrowserAreaLoadingPhase::loading || HasFatalFailure()) { break; }
            if (!session.queued.empty()) { exchange(); }
        }
        ADD_FAILURE() << "Client preparation did not install the area: " << loading.diagnostic;
        return nullptr;
    }
    bool draw_client(bool combined = false)
    {
        auto* commands = gfx::begin_frame(gfx.context);
        if (!commands) {
            ADD_FAILURE() << "begin_frame failed";
            return false;
        }
        const bool drawn = combined
            ? client->render_browser_area(commands, session, views, loading, presentation, ++now, rectangle, 0)
            : client->draw_browser_area(commands, session, views, loading, presentation, rectangle, 0);
        gfx::end_frame(gfx.context);
        gfx::wait_idle(gfx.context);
        return drawn;
    }
};
} // namespace

TEST_F(BrowserClientViewport, PlayPreviewReleasesItsPrivateAreaAndRestoresTheEditor)
{
    auto& objects = kernel::objects();
    auto* area = objects.make<Area>();
    ASSERT_NE(area, nullptr);
    area->resref = Resref{"selected"};
    snapshot.view.tileset = "zz_play_tiles";
    area->tileset_resref = Resref{"zz_play_tiles"};
    area->width = area->height = 1;
    area->tiles.resize(1);
    nlohmann::json document;
    serialize(area, document);
    objects.destroy(area->handle());
    add("zz_play_tile.mdl", model("zz_play_tile"));
    prepare_loading(document.dump(), "zz_play_tile");
    const auto installed = load_receipt();
    auto* editor = finish_client_loading();
    ASSERT_NE(editor, nullptr);
    applied(installed);
    const auto* scene = editor->scene();
    editor->camera().set_position({21, 22, 23});
    const auto camera = editor->camera().get_view_matrix();

    EXPECT_FALSE(client->begin_browser_play_preview("other.caf.json"));
    EXPECT_FALSE(session.complete[resource - 1]);
    for (const auto liquid : {0u, 6u}) {
        const std::array documents{resource};
        ASSERT_TRUE(request_browser_resources(session, documents));
        while (!session.queued.empty()) {
            exchange();
            ASSERT_FALSE(HasFatalFailure());
        }
        ASSERT_TRUE(prepare_browser_resources(session, documents, error)) << error;
        ASSERT_TRUE(sync_browser_preview_documents(session, presentation, error)) << error;
        ASSERT_TRUE(presentation.scene_source);
        ASSERT_TRUE(browser_area_scene_current(session, resource, *presentation.scene_source, *editor));
        ASSERT_TRUE(client->begin_browser_play_preview("selected.caf.json"));
        const auto native = client->area_object();
        ASSERT_TRUE(objects.valid(native));
        EXPECT_NE(native, snapshot.view.area);
        const auto* local = objects.get<Area>(native);
        ASSERT_NE(local, nullptr);
        ASSERT_EQ(local->tiles.size(), 1u);
        EXPECT_EQ(local->tiles.front().liquid, liquid);
        EXPECT_EQ(client->browser_viewer_session(), editor);
        EXPECT_FALSE(client->begin_browser_play_preview("selected.caf.json"));
        EXPECT_TRUE(draw_client());
        ASSERT_TRUE(client->end_toolset_preview_visuals());
        EXPECT_FALSE(objects.valid(native));
        EXPECT_EQ(client->area_object(), ObjectHandle{});
        EXPECT_EQ(editor->scene(), scene);
        EXPECT_EQ(editor->camera().get_view_matrix(), camera);
        EXPECT_TRUE(draw_client());
        if (liquid) { break; }

        // Change the liquid between previews using the resource patch protocol.
        document["tiles"][0]["liquid"] = 6;
        const auto updated = document.dump();
        auto& source = catalog.sources[resource - 1];
        write(source.path, updated);
        source.modified = fs::last_write_time(source.path);
        auto& row = catalog.resources[resource - 1];
        row.size = static_cast<uint32_t>(updated.size());
        BrowserMessage patch{.kind = BrowserMessageKind::resource_patch, .world = session.dependencies.world, .generation = session.generation};
        patch.previous_revision = session.content_revision;
        patch.content_revision = ++catalog.content_revision;
        patch.patches.push_back({resource, row.size, row.name, true});
        ASSERT_TRUE(accept_browser_messages(session, {&patch, 1})) << session.diagnostic;
        ASSERT_TRUE(session.revision_update);
        ASSERT_TRUE(sync_browser_preview_documents(session, presentation, error)) << error;
        EXPECT_FALSE(session.revision_update);
        EXPECT_FALSE(session.complete[resource - 1]);
        EXPECT_TRUE(browser_area_scene_current(session, resource, *presentation.scene_source, *editor));
        const auto ack = next_browser_request(session);
        ASSERT_TRUE(ack);
        EXPECT_EQ(ack->kind, BrowserMessageKind::revision_ack);
        EXPECT_EQ(ack->content_revision, catalog.content_revision);
    }
}

TEST_F(BrowserClientViewport, AreaEditorUsesOnlyTheSuppliedModulePhase)
{
    prepare_loading();
    snapshot.view.flags = AreaFlags::none;
    snapshot.view.weather.day_night_cycle = 1;
    const auto installed = load_receipt();
    ClientAreaViewerOptions options;
    options.day_night_phase = 7.0f / 24;
    client->set_area_options(options);
    auto* prepared = finish_client_loading();
    ASSERT_NE(prepared, nullptr);
    applied(installed);
    EXPECT_FALSE(prepared->area_day_night_autoplay());
    const float initial = options.day_night_phase * viewer::kAreaDayNightCycleSeconds;
    EXPECT_FLOAT_EQ(prepared->area_day_night_elapsed_seconds(), initial);
    prepared->tick(1000);
    EXPECT_FLOAT_EQ(prepared->area_day_night_elapsed_seconds(), initial);
    options.day_night_phase = 0.75f;
    client->set_area_options(options);
    ASSERT_TRUE(draw_client());
    EXPECT_FLOAT_EQ(prepared->area_day_night_elapsed_seconds(), viewer::kAreaDayNightCycleSeconds * 0.75f);
    EXPECT_EQ(prepared->scene()->area_weather.is_night, 1);
}

TEST_F(BrowserClientViewport, ColorApplyAndUndoDrawThroughResyncWithoutReplacingTheScene)
{
    prepare_loading();
    snapshot.view.weather.color_sun_ambient = 0x643232;
    snapshot.view.weather.color_moon_fog = 0x917e68;
    auto installed = load_receipt();
    auto* prepared = finish_client_loading();
    ASSERT_NE(prepared, nullptr);
    applied(installed);

    const auto generation = prepared->scene_generation();
    const auto publication = prepared->prepared_visual_publication();
    auto* scene = prepared->scene();
    ASSERT_NE(scene, nullptr);
    prepared->camera().set_position({21, 22, 23});
    const auto camera = prepared->camera().get_view_matrix();
    const auto original = snapshot.view.weather;
    auto edited = original;
    edited.color_sun_ambient = 0x9ecd39;
    edited.color_moon_fog = 0x123456;
    edited.chance_rain = 100;
    edited.wind_power = 2;
    edited.sun_shadows = !edited.sun_shadows;
    edited.moon_shadows = !edited.moon_shadows;
    for (const auto& weather : {edited, original}) {
        ASSERT_TRUE(presentation.scene_source);
        auto retained = std::move(presentation.scene_source);
        auto stale = installed;
        stale.op = ViewInterestOp::resync;
        stale.status = ViewInterestStatus::stale;
        receive(stale);
        presentation.area = ObjectHandle{};
        ASSERT_TRUE(close_browser_area_presentation(views, *prepared, presentation, now, error)) << error;
        (void)drain();
        auto closed = installed;
        closed.op = ViewInterestOp::closed;
        receive(closed);
        ++snapshot.context.sequence;
        snapshot.view.weather = weather;
        const auto replacement = load_receipt(installed.key.context.subscription + 1, false);
        loading.retained_scene = std::move(retained);

        // A detached scene can still draw but must not expose the old authoring binding.
        EXPECT_EQ(prepare_client(), nullptr);
        EXPECT_TRUE(draw_client());
        EXPECT_TRUE(draw_client(true));
        EXPECT_EQ(presentation.area_request, 0u);
        ++loading.retained_scene->scene_generation;
        EXPECT_FALSE(draw_client());
        --loading.retained_scene->scene_generation;
        download(replacement, snapshot);
        ASSERT_EQ(prepare_client(), prepared) << loading.diagnostic;
        ASSERT_TRUE(draw_client());
        EXPECT_EQ(prepared->scene(), scene);
        EXPECT_EQ(prepared->scene_generation(), generation);
        EXPECT_EQ(prepared->prepared_visual_publication(), publication);
        EXPECT_EQ(prepared->camera().get_view_matrix(), camera);
        EXPECT_EQ(scene->area_weather.color_sun_ambient, weather.color_sun_ambient);
        EXPECT_EQ(scene->area_weather.color_moon_fog, weather.color_moon_fog);
        EXPECT_EQ(scene->area_weather.chance_rain, weather.chance_rain);
        EXPECT_EQ(scene->area_weather.wind_power, weather.wind_power);
        EXPECT_EQ(scene->area_weather.sun_shadows, weather.sun_shadows);
        EXPECT_EQ(scene->area_weather.moon_shadows, weather.moon_shadows);
        ASSERT_TRUE(presentation.scene_source);
        EXPECT_EQ(presentation.scene_source->source.weather, weather);
        EXPECT_EQ(loading.assets.tiles.phase, NwnTileAssetPhase::idle);
        EXPECT_TRUE(session.queued.empty());
        applied(replacement);
        installed = replacement;
    }
}

TEST_F(BrowserClientViewport, PreparesWithoutCommandsThenExchangesVisualsBeforeDrawing)
{
    ASSERT_GT(kernel::rules().appearances.entries.size(), 6u);
    const auto saved = kernel::rules().appearances.entries[6];
    auto restore = scope_exit([&] { kernel::rules().appearances.entries[6] = saved; });
    auto& appearance = kernel::rules().appearances.entries[6];
    appearance.model_type = AppearanceModelType::simple;
    appearance.model = Resref{"zz_viewport_rig"};
    add("zz_viewport_rig.mdl", mesh("zz_viewport_rig"));
    const ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    snapshot.view.objects = {{.object = owner, .position = {3, 4, 0}, .appearance = 6}};
    prepare_loading();
    const auto accepted = load_receipt();
    ASSERT_FALSE(HasFatalFailure());
    const auto native_count = kernel::objects().object_count();
    auto* prepared = finish_client_loading();
    ASSERT_NE(prepared, nullptr);
    ASSERT_EQ(loading.phase, BrowserAreaLoadingPhase::installed);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::applying);
    EXPECT_EQ(prepared->last_frame_stats().total_render_seconds, 0.0f);
    EXPECT_FALSE(session.complete[resource - 1]);
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    applied(accepted);

    ASSERT_TRUE(prepared->set_area_object_selection(owner));
    const auto generation = prepared->scene_generation();
    const auto camera_position = prepared->camera().get_position();
    const auto camera_target = prepared->camera().get_target();
    ASSERT_FALSE(prepared->scene()->static_models.empty());
    std::array<std::unique_ptr<viewer::PreviewScene>, 1> replacement{std::make_unique<viewer::PreviewScene>()};
    replacement[0]->external_object_identities = true;
    replacement[0]->owns_root_object = false;
    replacement[0]->active_object = owner;
    replacement[0]->add(prepared->scene()->static_models[0]);
    replacement[0]->static_area_model_info[0] = {.kind = ObjectType::creature, .object = owner};
    const AreaObjectTransformInput transform{.position = {3, 4, 0}};
    auto result = viewer::place_prepared_creature_scenes({&transform, 1}, replacement);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    result = prepared->exchange_prepared_area_visuals(generation, 0, replacement);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(prepared->prepared_visual_publication(), 1u);

    const auto sequence = session.sequence;
    ASSERT_TRUE(draw_client());
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(session.queued.empty());
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(prepared->scene_generation(), generation);
    EXPECT_EQ(prepared->active_object(), owner);
    EXPECT_EQ(client->active_object(), ObjectHandle{});
    EXPECT_EQ(client->area_object(), ObjectHandle{});
    EXPECT_EQ(prepared->camera().get_position(), camera_position);
    EXPECT_EQ(prepared->camera().get_target(), camera_target);
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    EXPECT_FALSE(session.complete[resource - 1]);
}

TEST_F(BrowserClientViewport, DrawRejectsReplacedAndNativeScenesWithoutClearingThem)
{
    prepare_loading();
    const auto accepted = load_receipt();
    auto* prepared = finish_client_loading();
    ASSERT_NE(prepared, nullptr);
    applied(accepted);
    auto successor = std::make_unique<viewer::PreviewScene>();
    successor->is_area = true;
    successor->external_object_identities = true;
    successor->owns_root_object = false;
    successor->area_render_scene = std::make_unique<viewer::AreaRenderScene>();
    successor->area_render_scene->rebuild(*successor);
    ASSERT_TRUE(prepared->install_prepared_area(successor, "successor.caf.json"));
    auto* retained = prepared->scene();
    EXPECT_FALSE(draw_client());
    EXPECT_EQ(prepared->scene(), retained);
    EXPECT_EQ(prepared->loaded_source(), "successor.caf.json");

    auto* native = kernel::objects().make<Waypoint>();
    ASSERT_NE(native, nullptr);
    const auto handle = native->handle();
    auto cleanup = scope_exit([&] {
        prepared->clear();
        kernel::objects().destroy(handle);
    });
    prepared->clear(); // Native loading requires explicitly releasing the remote scene.
    ASSERT_TRUE(prepared->load_live_object(handle, "native waypoint"));
    retained = prepared->scene();
    // Even a coincident scene generation cannot make this a remote scene.
    presentation.scene_generation = prepared->scene_generation();
    EXPECT_FALSE(draw_client());
    EXPECT_EQ(prepared->scene(), retained);
    EXPECT_EQ(prepared->local_active_object(), handle);
}

TEST_F(BrowserClientViewport, DisconnectBetweenPrepareAndDrawReleasesOnlyTheBoundScene)
{
    prepare_loading();
    const auto accepted = load_receipt();
    auto* prepared = finish_client_loading();
    ASSERT_NE(prepared, nullptr);
    applied(accepted);
    views = {};
    EXPECT_FALSE(draw_client());
    EXPECT_EQ(prepared->scene(), nullptr);
    EXPECT_EQ(presentation.area_request, 0u);
    EXPECT_FALSE(draw_client());
}

TEST_F(BrowserClientViewport, CombinedPathUsesPreparationAndClearShutdownRejectStaleDraws)
{
    prepare_loading();
    const auto accepted = load_receipt();
    bool drawn = false;
    for (size_t step = 0; step < 1000 && !drawn; ++step) {
        drawn = draw_client(true);
        ASSERT_NE(loading.phase, BrowserAreaLoadingPhase::failed) << loading.diagnostic;
        ASSERT_NE(loading.phase, BrowserAreaLoadingPhase::reset_required) << loading.diagnostic;
        if (!session.queued.empty()) { exchange(); }
        ASSERT_FALSE(HasFatalFailure());
    }
    ASSERT_TRUE(drawn);
    EXPECT_EQ(loading.phase, BrowserAreaLoadingPhase::installed);
    applied(accepted);
    auto* prepared = prepare_client();
    ASSERT_NE(prepared, nullptr);
    const auto generation = prepared->scene_generation();
    EXPECT_TRUE(draw_client());
    EXPECT_EQ(prepared->scene_generation(), generation);
    EXPECT_TRUE(views.outgoing.empty());
    client->clear();
    EXPECT_FALSE(draw_client());
    client->shutdown();
    EXPECT_FALSE(draw_client());
}

TEST_F(BrowserClientViewport, InvalidInputsDoNotStartAcquisitionOrChangeAnInstalledScene)
{
    prepare_loading();
    const auto accepted = load_receipt();
    ClientViewerViewport no_context{nullptr};
    EXPECT_EQ(no_context.prepare_browser_area(session, views, loading, presentation, now, rectangle), nullptr);
    EXPECT_EQ(client->prepare_browser_area(session, views, loading, presentation, now, {}), nullptr);
    EXPECT_EQ(loading.assets.tiles.phase, NwnTileAssetPhase::idle);
    EXPECT_TRUE(session.queued.empty());
    auto* prepared = finish_client_loading();
    ASSERT_NE(prepared, nullptr);
    applied(accepted);
    auto* retained = prepared->scene();
    EXPECT_FALSE(client->draw_browser_area(nullptr, session, views, loading, presentation, rectangle, 0));
    auto* commands = gfx::begin_frame(gfx.context);
    ASSERT_NE(commands, nullptr);
    EXPECT_FALSE(client->draw_browser_area(commands, session, views, loading, presentation, {}, 0));
    gfx::end_frame(gfx.context);
    gfx::wait_idle(gfx.context);
    EXPECT_EQ(prepared->scene(), retained);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(BrowserAreaPresentations, PreparedGhostInsertsMovesAndRemovesWithoutChangingAuthoritativeArea)
{
    const auto existing = scene_handle(ObjectType::door, 9400);
    const auto ghost = scene_handle(ObjectType::door, 9401);
    add("zz_ghost_scene.mdl", model("zz_ghost_scene"));
    snapshot.view.objects = {{.object = existing, .position = {2, 3, 0}, .models = {0, 1}}};
    snapshot.view.models = {{.model = "zz_ghost_scene"}};
    prepare(view_interest_version);
    ASSERT_FALSE(HasFatalFailure());
    install_area(area(11, true));
    ASSERT_FALSE(HasFatalFailure());
    auto* scene = viewport.scene();
    ASSERT_NE(scene, nullptr);
    const auto generation = viewport.scene_generation();
    const auto camera = viewport.camera().get_position();
    const auto original = std::get<AreaViewSnapshot>(views.rows[0].snapshot);
    const auto native_count = kernel::objects().object_count();
    ObjectVisualSnapshot visual{{snapshot.context.world, 77, snapshot.context.sequence}, snapshot.view.area};
    visual.view.objects = {{.object = ghost, .position = {4, 5, 0}, .models = {0, 1}}};
    visual.view.models = {{.model = "zz_ghost_scene"}};
    const uint32_t index = 0;
    ASSERT_TRUE(begin_nwn_visual_assets(session, kernel::resman(), visual, {&index, 1},
        ObjectVisualRenderMode::toolset, assets, error))
        << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_TRUE(build_nwn_visual_scenes(session, assets, visual, render, scenes, error)) << error;
    ASSERT_FALSE(scenes[0]->static_models.empty());
    const auto shared_model = scenes[0]->static_models[0];
    // CPU-only material fixture: no geometry upload or graphics context.
    shared_model->materials.emplace_back();
    ASSERT_FALSE(shared_model->materials.empty());
    const auto original_alpha = shared_model->materials[0].albedo.a;
    const auto original_mode = shared_model->materials[0].alpha_mode;
    EXPECT_FALSE(viewer::prepare_object_ghosts(scenes, 1.0f, error));
    ASSERT_TRUE(viewer::prepare_object_ghosts(scenes, 0.35f, error)) << error;
    const auto* instance = scenes[0]->static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    ASSERT_FALSE(instance->material_override_handles.empty());
    const auto* material = scenes[0]->material_overrides.get(instance->material_override_handles[0]);
    ASSERT_NE(material, nullptr);
    EXPECT_FLOAT_EQ(material->material.albedo.a, original_alpha * 0.35f);
    EXPECT_EQ(material->material.alpha_mode, render::MaterialMode::transparent);
    EXPECT_FLOAT_EQ(shared_model->materials[0].albedo.a, original_alpha);
    EXPECT_EQ(shared_model->materials[0].alpha_mode, original_mode);
    const auto inserted = viewport.update_prepared_area_memberships(generation, viewport.prepared_visual_publication(), {}, scenes);
    ASSERT_TRUE(inserted.ok()) << inserted.diagnostic;
    EXPECT_FALSE(scenes[0]);
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_NE(std::ranges::find(scene->area_objects, ghost), scene->area_objects.end());
    ObjectSpatialState moved;
    moved.owner = ghost;
    moved.position = {8, 9, 0};
    const auto motion = viewport.update_area_object_spatial_states({&moved, 1});
    EXPECT_EQ(motion.rejected_input_count, 0u);
    EXPECT_EQ(motion.render_model_root_count, 1u);
    const auto removed = viewport.update_prepared_area_memberships(generation, viewport.prepared_visual_publication(), {&ghost, 1}, {});
    ASSERT_TRUE(removed.ok()) << removed.diagnostic;
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.scene_generation(), generation);
    EXPECT_EQ(viewport.camera().get_position(), camera);
    EXPECT_EQ(scene->area_objects, (std::vector{existing}));
    std::string before, after;
    const auto& installed = std::get<AreaViewSnapshot>(views.rows[0].snapshot);
    ASSERT_TRUE(encode_area_views({&original, 1}, {&before, 1}, error));
    ASSERT_TRUE(encode_area_views({&installed, 1}, {&after, 1}, error));
    EXPECT_EQ(after, before);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    EXPECT_FLOAT_EQ(shared_model->materials[0].albedo.a, original_alpha);
}

TEST_F(BrowserAreaPresentations, PreviewAssetLifecycleRejectsStaleHandoffsAndRetainsAuthoritativeArea)
{
    prepare(view_interest_version);
    ASSERT_FALSE(HasFatalFailure());
    install_area(area(11, true));
    ASSERT_FALSE(HasFatalFailure());
    auto* scene = viewport.scene();
    const auto generation = viewport.scene_generation();
    const auto camera = viewport.camera().get_position();
    const auto native_count = kernel::objects().object_count();
    std::string original;
    const auto& installed = std::get<AreaViewSnapshot>(views.rows[0].snapshot);
    ASSERT_TRUE(encode_area_views({&installed, 1}, {&original, 1}, error));
    BrowserPreview preview;
    preview.key = {ViewKind::object_visuals, {views.world, 77, presentation.context.sequence}};
    preview.area = presentation.area;
    preview.parent = presentation.context.subscription;
    preview.started_ms = now;
    preview.objects = 2;
    preview.active = true;
    preview.receiver.phase = ViewTransferPhase::complete;
    preview.receiver.pending = true;
    preview.snapshot = ObjectVisualSnapshot{preview.key.context, preview.area};
    // Deliberately retain source order rather than sorting handles.
    const auto first = scene_handle(ObjectType::waypoint, 9502);
    const auto second = scene_handle(ObjectType::waypoint, 9501);
    preview.snapshot->view.objects = {{.object = first, .position = {4, 5, 0}}, {.object = second, .position = {6, 7, 0}}};
    preview.snapshot->view.toolset.objects = {{.object = 0}, {.object = 1}};
    BrowserPreviewAssets staged;
    bool ready = false;
    for (size_t i = 0; i < 10000 && !ready; ++i) {
        ready = advance_browser_preview_assets(session, views, preview, viewport, presentation, now, staged, error);
        ASSERT_TRUE(error.empty()) << error;
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_TRUE(scene->area_objects.empty());
        EXPECT_TRUE(views.outgoing.empty());
        if (!session.queued.empty()) { exchange(); }
        ASSERT_FALSE(HasFatalFailure());
    }
    ASSERT_TRUE(ready);
    preview.cancelled = true;
    EXPECT_FALSE(install_browser_preview_ghost(session, views, preview, viewport, presentation, now, staged, error));
    EXPECT_FALSE(error.empty());
    preview.cancelled = false;
    ++staged.publication;
    EXPECT_FALSE(install_browser_preview_ghost(session, views, preview, viewport, presentation, now, staged, error));
    EXPECT_FALSE(error.empty());
    --staged.publication;
    ++staged.resource_generation;
    EXPECT_FALSE(install_browser_preview_ghost(session, views, preview, viewport, presentation, now, staged, error));
    EXPECT_FALSE(error.empty());
    --staged.resource_generation;
    ASSERT_TRUE(staged.scenes[0]);
    ASSERT_TRUE(staged.scenes[1]);
    ASSERT_TRUE(install_browser_preview_ghost(session, views, preview, viewport, presentation, now, staged, error)) << error;
    EXPECT_TRUE(staged.installed);
    EXPECT_EQ(scene->area_objects, (std::vector{first, second}));
    ASSERT_EQ(scene->debug_shape_object_ranges.size(), 2u);
    std::array<ObjectSpatialState, 2> motion;
    for (size_t i = 0; i < motion.size(); ++i) {
        motion[i].owner = staged.objects[i];
        motion[i].area = preview.area.id;
        motion[i].position = {float(i + 10), 12, 1};
        motion[i].orientation = {1, 0, 0};
    }
    const auto original_position = scene->debug_shape_object_ranges[0].root_position;
    motion[1].scale.x = 0;
    EXPECT_FALSE(move_browser_preview_ghosts(session, views, preview, viewport, presentation, now, staged, motion, error));
    EXPECT_EQ(scene->debug_shape_object_ranges[0].root_position, original_position);
    motion[1].scale.x = 1;
    preview.cancelled = true;
    EXPECT_FALSE(move_browser_preview_ghosts(session, views, preview, viewport, presentation, now, staged, motion, error));
    EXPECT_EQ(scene->debug_shape_object_ranges[0].root_position, original_position);
    preview.cancelled = false;
    ASSERT_TRUE(move_browser_preview_ghosts(session, views, preview, viewport, presentation, now, staged, motion, error)) << error;
    for (const auto& range : scene->debug_shape_object_ranges) {
        const auto found = std::ranges::find(motion, range.object, &ObjectSpatialState::owner);
        ASSERT_NE(found, motion.end());
        EXPECT_EQ(range.root_position, found->position);
    }
    ++staged.publication;
    EXPECT_FALSE(remove_browser_preview_ghost(viewport, staged, error));
    EXPECT_TRUE(staged.installed);
    EXPECT_EQ(scene->area_objects.size(), 2u);
    --staged.publication;
    ASSERT_TRUE(remove_browser_preview_ghost(viewport, staged, error)) << error;
    EXPECT_FALSE(staged.installed);
    EXPECT_TRUE(scene->area_objects.empty());
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.scene_generation(), generation);
    EXPECT_EQ(viewport.camera().get_position(), camera);
    std::string after;
    ASSERT_TRUE(encode_area_views({&installed, 1}, {&after, 1}, error));
    EXPECT_EQ(after, original);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(kernel::objects().object_count(), native_count);
}
