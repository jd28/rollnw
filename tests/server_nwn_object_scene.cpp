#include "../tools/client/nwn_object_scene.hpp"
#include "server_browser_assets_fixture.hpp"

#include <nw/kernel/ModelCache.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Equips.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/render/viewer/scene_lights.hpp>
#include <nw/render/viewer/session.hpp>
#include <nw/util/scope_exit.hpp>

#include <limits>

namespace {
namespace viewer = nw::render::viewer;

class NwnObjectScenes : public BrowserAssetAcquisition {
protected:
    WorkbenchObjectPreviews input{{7, 6, 11}, ObjectHandle{ObjectID{40001}, ObjectType::door, 7}, 9, 5, 77, {}};
    NwnObjectAssets assets;
    std::vector<std::unique_ptr<viewer::PreviewScene>> scenes;
    viewer::PreviewRenderResources render{nullptr};

    void SetUp() override
    {
        BrowserAssetAcquisition::SetUp();
        for (const auto type : {ObjectType::door, ObjectType::creature, ObjectType::placeable, ObjectType::waypoint}) {
            auto& object = input.objects.emplace_back();
            object.available = true;
            object.visual.owner = ObjectHandle{ObjectID{uint32_t(40000 + input.objects.size())}, type, 7};
            object.visual.appearance = 100000; // The received model/rig must win over local rules.
            if (type == ObjectType::door) { object.visual.hold_animation = Resref{"opened2"}; }
            if (type == ObjectType::creature) {
                object.visual.body_variant = 4;
                object.visual.hold_animation = Resref{"pause"};
                object.display.models = {"zz_object_rig"};
                object.display.humanoid = true;
                object.visual.models.push_back({.model = Resref{"zz_object_static"}, .kind = ObjectVisualModelKind::creature_model_part, .part = 3, .model_part = 1});
                object.visual.models.push_back({.model = Resref{"zz_object_static"}, .attach_to = Resref{"rhand"}, .kind = ObjectVisualModelKind::item_model, .slot = int32_t(EquipIndex::righthand)});
            } else {
                object.visual.models.push_back({.model = Resref{"zz_object_static"}, .kind = ObjectVisualModelKind::root});
            }
            if (type == ObjectType::placeable) {
                object.visual.hold_animation = Resref{"activated"};
                object.visual.lights.push_back({.light_offset = {1, 2, 3}, .light_color = 1});
            }
        }
    }
    void TearDown() override
    {
        scenes.clear();
        assets = {};
        kernel::resman().unload_module();
        BrowserAssetAcquisition::TearDown();
    }
    void start()
    {
        auto rig = model("zz_object_rig");
        rig.insert(rig.find("endmodelgeom"), "node dummy rhand\nparent root\nposition 1 0 0\nendnode\n");
        add("zz_object_rig.mdl", rig);
        add("zz_object_static.mdl", model("zz_object_static"));
        mount();
        kernel::resman().unfreeze();
        ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
        kernel::resman().build_registry();
        scenes.resize(input.objects.size());
        ASSERT_TRUE(begin_nwn_object_assets(session, kernel::resman(), input, assets, error)) << error;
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
        FAIL() << "Object assets did not finish";
    }
    void publish()
    {
        ASSERT_NO_FATAL_FAILURE(finish());
        ASSERT_TRUE(publish_nwn_model_assets(session, kernel::resman(), assets.model_assets, error)) << error;
    }
    bool build() { return build_nwn_object_scenes(session, assets, render, scenes, error); }
};

TEST_F(NwnObjectScenes, MixedReceivedModelsPreserveIdentityPoseLightsAndLifetimeWithoutGraphics)
{
    auto* local = kernel::objects().make<Placeable>();
    ASSERT_NE(local, nullptr);
    const auto native = local->handle();
    auto cleanup = scope_exit([&] { scenes.clear(); kernel::objects().destroy(native); });
    input.objects[2].visual.owner = native; // A server identity can collide with a local identity.
    const auto count = kernel::objects().object_count();
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(scenes.size(), 4u);
    EXPECT_EQ(scenes[0]->hold_animation, "opened2");
    viewer::PreviewScene expected_light;
    expected_light.owns_root_object = false;
    ASSERT_EQ(viewer::append_placeable_table_lights(expected_light, Location{}, &input.objects[2].visual, native), 1u);
    for (size_t i = 0; i < scenes.size(); ++i) {
        const auto& scene = *scenes[i];
        EXPECT_EQ(scene.active_object, input.objects[i].visual.owner);
        EXPECT_EQ(scene.root_object, ObjectHandle{});
        EXPECT_TRUE(scene.external_object_identities);
        EXPECT_FALSE(scene.owns_root_object || scene.is_area);
        ASSERT_EQ(scene.static_models.size(), i == 1 ? 3u : 1u);
        EXPECT_EQ(scene.static_models[0]->name, i == 1 ? "zz_object_rig" : "zz_object_static");
        EXPECT_TRUE(scene.static_models[0]->primitives.empty());
    }
    EXPECT_EQ(scenes[1]->hold_animation, "pause");
    ASSERT_EQ(scenes[1]->model_attachments.size(), 1u);
    EXPECT_EQ(scenes[1]->static_models[1]->name, "zz_object_static");
    EXPECT_EQ(scenes[1]->static_models[2]->name, "zz_object_static");
    EXPECT_EQ(scenes[2]->hold_animation, "default");
    EXPECT_EQ(assets.previews.objects[2].visual.hold_animation.view(), "activated");
    ASSERT_EQ(scenes[2]->local_lights.size(), 1u);
    const auto& actual = scenes[2]->local_lights[0];
    const auto& expected = expected_light.local_lights[0];
    EXPECT_EQ(actual.position, expected.position);
    EXPECT_EQ(actual.color, expected.color);
    EXPECT_EQ(actual.radius, expected.radius);
    EXPECT_EQ(actual.intensity, expected.intensity);
    EXPECT_EQ(actual.object, native);
    EXPECT_EQ(actual.source, viewer::SceneLocalLightSource::placeable_table);
    const auto handles = std::array{scenes[0]->active_object, scenes[1]->active_object, scenes[2]->active_object, scenes[3]->active_object};
    input.objects.clear();
    assets = {}; // Scenes own their renderer data after the acquisition job dies.
    viewer::ViewerSession view{render};
    for (size_t i = 0; i < scenes.size(); ++i) {
        ASSERT_TRUE(view.install_prepared_object(scenes[i], "received object"));
        EXPECT_EQ(view.active_object(), handles[i]);
        EXPECT_EQ(view.local_active_object(), ObjectHandle{});
        view.tick(16);
        EXPECT_EQ(kernel::objects().get<Placeable>(native), local);
        EXPECT_EQ(kernel::objects().object_count(), count);
    }
    view.clear();
    EXPECT_EQ(kernel::objects().get<Placeable>(native), local);
    EXPECT_EQ(kernel::objects().object_count(), count);
    RecordProperty("assembled_models", 6);
    RecordProperty("native_objects_created_by_preview", 0);
}

TEST_F(NwnObjectScenes, PublicationAndInvalidSourceOrBindingsPreserveEveryOutput)
{
    ASSERT_NO_FATAL_FAILURE(start());
    for (auto& scene : scenes) {
        scene = std::make_unique<viewer::PreviewScene>();
    }
    const auto retained = std::array{scenes[0].get(), scenes[1].get(), scenes[2].get(), scenes[3].get()};
    const auto check = [&] {
        EXPECT_FALSE(build());
        EXPECT_NE(error.find("[ec]"), error.npos) << error;
        for (size_t i = 0; i < scenes.size(); ++i) {
            EXPECT_EQ(scenes[i].get(), retained[i]);
        }
    };
    check();
    ASSERT_NO_FATAL_FAILURE(finish());
    check();
    EXPECT_NE(error.find("published"), error.npos);
    ASSERT_TRUE(publish_nwn_model_assets(session, kernel::resman(), assets.model_assets, error)) << error;
    EXPECT_FALSE(build_nwn_object_scenes(session, assets, render, {}, error));
    const auto good = assets;
    const auto model_count = kernel::models().map_.size();
    for (int mode = 0; mode < 12; ++mode) {
        SCOPED_TRACE(mode);
        assets = good;
        if (mode == 0) { ++assets.previews.context.world; }
        if (mode == 1) { assets.creatures[0] = 0; }
        if (mode == 2) { assets.bindings.clear(); }
        if (mode == 3) { ++assets.bindings[0].selection.appearance; }
        if (mode == 4) { ++assets.bindings[0].selection.body_variant; }
        if (mode == 5) { assets.bindings[0].display.helmet_scale += 1; }
        if (mode == 6) { assets.bindings[0].display.hand_item_visible = false; }
        if (mode == 7) { assets.bindings[0].display.humanoid = false; }
        if (mode == 8) { assets.bindings[0].model = "unreceived"; }
        if (mode == 9) { assets.previews.objects[3].visual.models[0].flags = UINT32_MAX; }
        if (mode == 10) { assets.previews.objects[2].visual.lights[0].light_offset.z = std::numeric_limits<float>::infinity(); }
        if (mode == 11) { assets.previews.objects[3].visual.owner = assets.previews.objects[0].visual.owner; }
        check();
        EXPECT_EQ(kernel::models().map_.size(), model_count);
    }
    assets = good;
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    check();
}

TEST_F(NwnObjectScenes, MissingRequiredModelFailsAtomicallyWhileWaypointKeepsItsWarningFallback)
{
    input.objects[3].visual.models[0].model = Resref{"zz_no_waypoint"};
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_TRUE(build()) << error;
    ASSERT_TRUE(scenes[3]);
    EXPECT_TRUE(scenes[3]->static_models.empty());
    EXPECT_TRUE(std::ranges::any_of(scenes[3]->load_report.events,
        [](const auto& event) { return event.category == "waypoint_model"; }));
    const auto retained = std::array{scenes[0].get(), scenes[1].get(), scenes[2].get(), scenes[3].get()};
    assets.previews.objects[2].visual.models[0].model = Resref{"zz_no_placeable"};
    EXPECT_FALSE(build());
    EXPECT_NE(error.find("zz_no_placeable"), error.npos) << error;
    EXPECT_NE(error.find(std::to_string(input.objects[2].visual.owner.to_ull())), error.npos) << error;
    for (size_t i = 0; i < scenes.size(); ++i) {
        EXPECT_EQ(scenes[i].get(), retained[i]);
    }
}

TEST_F(NwnObjectScenes, MissingComponentsAndOtherPreviewRoutesRejectBeforeModelAssembly)
{
    input.objects.resize(1);
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(publish());
    scenes[0] = std::make_unique<viewer::PreviewScene>();
    const auto* retained = scenes[0].get();
    const auto count = kernel::models().map_.size();
    const auto good = assets;
    for (const auto type : {ObjectType::item, ObjectType::sound, ObjectType::store, ObjectType::encounter, ObjectType::trigger}) {
        assets = good;
        assets.previews.objects[0].visual.owner.type = type;
        EXPECT_FALSE(build());
        EXPECT_NE(error.find("composition path"), error.npos) << error;
        EXPECT_EQ(scenes[0].get(), retained);
        EXPECT_EQ(kernel::models().map_.size(), count);
    }
    assets = good;
    auto& object = assets.previews.objects[0];
    object.available = false;
    object.visual.appearance = -1;
    object.visual.hold_animation = {};
    object.visual.models.clear();
    EXPECT_FALSE(build());
    EXPECT_NE(error.find("helper data"), error.npos) << error;
    EXPECT_EQ(scenes[0].get(), retained);
    EXPECT_EQ(kernel::models().map_.size(), count);
}

TEST(PreparedStaticObjectScenes, BoundsAndMalformedRowsRejectBeforeModelLookup)
{
    viewer::PreviewRenderResources render{nullptr};
    std::string error;
    std::array<ObjectVisualState, 2> input;
    for (size_t i = 0; i < input.size(); ++i) {
        input[i].owner = ObjectHandle{ObjectID{uint32_t(40001 + i)}, ObjectType::door, 7};
        input[i].models.push_back({.model = Resref{"zz_unknown"}, .kind = ObjectVisualModelKind::root});
    }
    std::array<std::unique_ptr<viewer::PreviewScene>, 2> scenes;
    for (auto& scene : scenes) {
        scene = std::make_unique<viewer::PreviewScene>();
    }
    const auto retained = std::array{scenes[0].get(), scenes[1].get()};
    const auto count = kernel::models().map_.size();
    EXPECT_TRUE(viewer::build_static_object_visual_scenes(render, {}, {}, error));
    EXPECT_FALSE(viewer::build_static_object_visual_scenes(render, input, {}, error));
    for (int mode = 0; mode < 11; ++mode) {
        SCOPED_TRACE(mode);
        auto bad = input;
        auto& last = bad[1];
        if (mode == 0) { last.owner.id = object_invalid; }
        if (mode == 1) { last.owner.version = ObjectHandle::max_version; }
        if (mode == 2) { last.owner.type = ObjectType::creature; }
        if (mode == 3) { last.models[0].flags = UINT32_MAX; }
        if (mode == 4) { last.models[0].plt_color_mask = UINT32_MAX; }
        if (mode == 5) { last.models[0].kind = ObjectVisualModelKind::item_model; }
        if (mode == 6) { last.base_plt_color_mask = UINT32_MAX; }
        if (mode == 7) { last.lights.push_back({.light_color = -1}); }
        if (mode == 8) { last.lights.push_back({.light_offset = {0, std::numeric_limits<float>::quiet_NaN(), 0}, .light_color = 1}); }
        if (mode == 9) { last.models.resize(16384, last.models[0]); }
        if (mode == 10) { last.lights.resize(16385, {.light_color = 1}); }
        EXPECT_FALSE(viewer::build_static_object_visual_scenes(render, bad, scenes, error));
        EXPECT_NE(error.find("[ec]"), error.npos) << error;
        EXPECT_EQ(scenes[0].get(), retained[0]);
        EXPECT_EQ(scenes[1].get(), retained[1]);
        EXPECT_EQ(kernel::models().map_.size(), count);
    }
    std::vector<ObjectVisualState> excess(4097, input[0]);
    std::vector<std::unique_ptr<viewer::PreviewScene>> output(excess.size());
    EXPECT_FALSE(viewer::build_static_object_visual_scenes(render, excess, output, error));
    EXPECT_FALSE(viewer::build_static_object_visual_scenes(render, input, scenes, error,
        {.visual_render_mode = static_cast<ObjectVisualRenderMode>(99)}));
}

TEST_F(NwnObjectScenes, StaticSelectionUsesVisibilityAndGamePoseWithoutMutatingReceivedState)
{
    input.objects.erase(input.objects.begin() + 1); // Only static objects for the renderer entry.
    auto hidden = input.objects[0].visual.models[0];
    hidden.model = Resref{"zz_hidden"};
    hidden.flags = ObjectVisualModelFlags::hidden_in_toolset;
    input.objects[0].visual.models.insert(input.objects[0].visual.models.begin(), hidden);
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(scenes[0]->static_models[0]->name, "zz_object_static");
    auto visual = input.objects[1].visual;
    std::array<std::unique_ptr<viewer::PreviewScene>, 1> game;
    ASSERT_TRUE(viewer::build_static_object_visual_scenes(render, {&visual, 1}, game, error,
        {.visual_render_mode = ObjectVisualRenderMode::game}))
        << error;
    EXPECT_EQ(game[0]->hold_animation, "activated");
    EXPECT_EQ(game[0]->root_object, ObjectHandle{});
    EXPECT_EQ(game[0]->active_object, ObjectHandle{});
    EXPECT_FALSE(game[0]->owns_root_object);
    EXPECT_EQ(visual.hold_animation.view(), "activated");
}

TEST_F(NwnObjectScenes, GeometryWithoutGraphicsFailsWithoutReplacingTheInstalledScene)
{
    input.objects.resize(1);
    auto mesh = std::string{ResourceData::from_file("test_data/user/development/test_mtr_material.mdl").bytes.string_view()};
    ASSERT_FALSE(mesh.empty());
    for (size_t pos = 0; (pos = mesh.find("test_mtr_material", pos)) != mesh.npos; pos += 14) {
        mesh.replace(pos, 17, "zz_object_mesh");
    }
    add("zz_object_mesh.mdl", mesh);
    input.objects[0].visual.models[0].model = Resref{"zz_object_mesh"};
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(publish());
    scenes[0] = std::make_unique<viewer::PreviewScene>();
    const auto* retained = scenes[0].get();
    EXPECT_FALSE(build());
    EXPECT_EQ(scenes[0].get(), retained);
    EXPECT_NE(error.find("zz_object_mesh"), error.npos) << error;
    EXPECT_NE(error.find("[ec]"), error.npos) << error;
}

TEST_F(NwnObjectScenes, GalleryCompactsMissingSourcesAndKeepsExternalParentAndChildIdentities)
{
    const auto creature = input.objects[1];
    input.objects.assign(2, creature);
    auto* local = kernel::objects().make<Creature>();
    ASSERT_NE(local, nullptr);
    const auto native = local->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(native); });
    input.objects[0].visual.owner = native;
    input.objects[1].visual.owner.id = ObjectID{45000};
    input.scope = ObjectHandle{ObjectID{50000}, ObjectType::encounter, 7};
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(publish());
    WorkbenchGalleryPreviews gallery{input.scope, 3, true, {}, {}, input};
    gallery.entries = {{Resref{"first"}, input.objects[0].visual.owner, {}, 0},
        {Resref{"missing"}, ObjectHandle{}, "Blueprint is missing", UINT32_MAX},
        {Resref{"last"}, input.objects[1].visual.owner, {}, 1}};
    const auto native_count = kernel::objects().object_count();
    std::unique_ptr<viewer::PreviewScene> result;
    ASSERT_TRUE(build_nwn_gallery_scene(session, gallery, assets, render, result, error)) << error;
    EXPECT_EQ(result->active_object, gallery.owner);
    EXPECT_TRUE(result->external_object_identities);
    EXPECT_FALSE(result->owns_root_object);
    EXPECT_EQ(result->root_object, ObjectHandle{});
    ASSERT_EQ(result->static_models.size(), 6u);
    ASSERT_EQ(result->model_attachments.size(), 2u);
    for (size_t i = 0; i < 6; ++i) {
        EXPECT_EQ(result->static_area_model_info[i].object, input.objects[i / 3].visual.owner);
    }
    EXPECT_TRUE(std::ranges::any_of(result->load_report.events, [](const auto& event) { return event.category == "gallery_source"; }));
    const auto expected_parent = gallery.owner;
    gallery = {};
    assets = {};
    viewer::ViewerSession view{render};
    ASSERT_TRUE(view.install_prepared_object(result, "gallery"));
    view.tick(16);
    EXPECT_EQ(view.active_object(), expected_parent);
    EXPECT_EQ(view.local_active_object(), ObjectHandle{});
    view.clear();
    EXPECT_EQ(kernel::objects().get<Creature>(native), local);
    EXPECT_EQ(kernel::objects().object_count(), native_count);
}

TEST_F(NwnObjectScenes, GallerySixteenChildrenUsesOneGridAndReportsPrefixLimit)
{
    const auto creature = input.objects[1];
    input.objects.assign(16, creature);
    input.scope = ObjectHandle{ObjectID{50000}, ObjectType::encounter, 7};
    for (size_t i = 0; i < input.objects.size(); ++i) {
        input.objects[i].visual.owner.id = ObjectID{uint32_t(45000 + i)};
    }
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(publish());
    WorkbenchGalleryPreviews gallery{input.scope, 19, true, {}, {}, input};
    for (uint32_t i = 0; i < 16; ++i) {
        gallery.entries.push_back({Resref{"creature"}, input.objects[i].visual.owner, {}, i});
    }
    std::unique_ptr<viewer::PreviewScene> result;
    ASSERT_TRUE(build_nwn_gallery_scene(session, gallery, assets, render, result, error)) << error;
    ASSERT_EQ(result->static_models.size(), 48u);
    EXPECT_EQ(result->model_attachments.size(), 16u);
    EXPECT_TRUE(std::ranges::any_of(result->load_report.events, [](const auto& event) { return event.category == "gallery_limit"; }));
    RecordProperty("gallery_children", 16);
    RecordProperty("gallery_models", 48);
}

TEST_F(NwnObjectScenes, GalleryInvalidMetadataOrAcquisitionKeepsDisplayedScene)
{
    input.objects = {input.objects[1]};
    input.scope = ObjectHandle{ObjectID{50000}, ObjectType::encounter, 7};
    ASSERT_NO_FATAL_FAILURE(start());
    WorkbenchGalleryPreviews good{input.scope, 1, true, {}, {{Resref{"creature"}, input.objects[0].visual.owner, {}, 0}}, input};
    auto result = std::make_unique<viewer::PreviewScene>();
    const auto* retained = result.get();
    EXPECT_FALSE(build_nwn_gallery_scene(session, good, assets, render, result, error));
    EXPECT_EQ(result.get(), retained);
    ASSERT_NO_FATAL_FAILURE(publish());
    const auto acquired = assets;
    const auto model_count = kernel::models().map_.size();
    for (int mode = 0; mode < 14; ++mode) {
        SCOPED_TRACE(mode);
        auto gallery = good;
        assets = acquired;
        if (mode == 0) { gallery.entries[0].object = 1; }
        if (mode == 1) { gallery.entries[0].child = ObjectHandle{}; }
        if (mode == 2) { gallery.entries.clear(); }
        if (mode == 3) { gallery.prepared = false; }
        if (mode == 4) { gallery.total = 0; }
        if (mode == 5) { gallery.owner = gallery.entries[0].child; }
        if (mode == 6) { ++gallery.previews.context.sequence; }
        if (mode == 7) { ++gallery.previews.generation; }
        if (mode == 8) { ++gallery.previews.manifest_subscription; }
        if (mode == 9) { ++gallery.previews.catalogue_generation; }
        if (mode == 10) { assets.previews.objects[0].visual.owner.id = ObjectID{1}; }
        if (mode == 11) { gallery.entries[0].object = UINT32_MAX; }
        if (mode == 12) {
            gallery.entries.resize(17);
            gallery.total = 17;
        }
        if (mode == 13) { assets.bindings[0].display.helmet_scale += 1; }
        EXPECT_FALSE(build_nwn_gallery_scene(session, gallery, assets, render, result, error));
        EXPECT_EQ(result.get(), retained);
        EXPECT_EQ(kernel::models().map_.size(), model_count);
        EXPECT_NE(error.find("[ec]"), error.npos) << error;
    }
    assets = acquired;
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    EXPECT_FALSE(build_nwn_gallery_scene(session, good, assets, render, result, error));
    EXPECT_EQ(result.get(), retained);
}

TEST_F(NwnObjectScenes, EmptyUnpreparedAndMissingOnlyGalleriesNeedNoAcquisition)
{
    mount();
    input.scope = ObjectHandle{ObjectID{50000}, ObjectType::encounter, 7};
    input.objects.clear();
    WorkbenchGalleryPreviews gallery{input.scope, 0, true, {}, {}, input};
    const auto native_count = kernel::objects().object_count();
    const auto model_count = kernel::models().map_.size();
    const auto queued = session.queued.size();
    std::unique_ptr<viewer::PreviewScene> result;
    for (int mode = 0; mode < 3; ++mode) {
        if (mode == 1) {
            gallery.prepared = false;
            gallery.total = 20;
            gallery.diagnostic = "Sources unavailable";
        }
        if (mode == 2) {
            gallery.prepared = true;
            gallery.total = 1;
            gallery.entries = {{Resref{"missing"}, ObjectHandle{}, "Missing blueprint", UINT32_MAX}};
        }
        ASSERT_TRUE(build_nwn_gallery_scene(session, gallery, assets, render, result, error)) << error;
        EXPECT_TRUE(result->static_models.empty());
        EXPECT_EQ(result->active_object, input.scope);
        EXPECT_FALSE(std::ranges::any_of(result->load_report.events, [](const auto& event) { return event.category == "gallery_limit"; }));
        EXPECT_EQ(session.queued.size(), queued);
        EXPECT_EQ(kernel::models().map_.size(), model_count);
        EXPECT_EQ(kernel::objects().object_count(), native_count);
    }
    const auto* retained = result.get();
    ++gallery.previews.context.world;
    EXPECT_FALSE(build_nwn_gallery_scene(session, gallery, assets, render, result, error));
    EXPECT_EQ(result.get(), retained);
    --gallery.previews.context.world;
    session.phase = BrowserPhase::failed;
    EXPECT_FALSE(build_nwn_gallery_scene(session, gallery, assets, render, result, error));
    EXPECT_EQ(result.get(), retained);
}

} // namespace
