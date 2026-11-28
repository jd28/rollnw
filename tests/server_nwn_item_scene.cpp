#include "../tools/client/item_preview.hpp"
#include "../tools/client/nwn_item_scene.hpp"
#include "render_test_gfx.hpp"
#include "server_item_preview_fixture.hpp"

#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/render/model_asset.hpp>
#include <nw/render/viewer/area_render_scene.hpp>
#include <nw/render/viewer/device.hpp>
#include <nw/render/viewer/session.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

namespace {
namespace viewer = nw::render::viewer;

class NwnItemScenes : public NwnItemAcquisition {
protected:
    std::vector<std::unique_ptr<viewer::PreviewScene>> scenes;
    void start(bool geometry = false)
    {
        add("zz_item_rig.mdl", model("zz_item_rig"));
        if (geometry) {
            for (const auto name : {"zz_item_part"sv, "zz_item_model"sv}) {
                auto bytes = std::string{ResourceData::from_file("test_data/user/development/test_plt_material.mdl").bytes.string_view()};
                const std::string original = "test_plt_material";
                size_t pos = 0;
                while ((pos = bytes.find(original, pos)) != bytes.npos) {
                    bytes.replace(pos, original.size(), name);
                    pos += name.size();
                }
                add(std::string{name} + ".mdl", bytes);
            }
        }
        mount_kernel();
    }
    void mount_kernel()
    {
        mount();
        kernel::resman().unfreeze();
        ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
        kernel::resman().build_registry();
        scenes.resize(input.objects.size());
        ASSERT_TRUE(begin_nwn_item_assets(session, kernel::resman(), input, assets, error)) << error;
    }
    void publish()
    {
        finish(kernel::resman());
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_TRUE(publish_nwn_model_assets(session, kernel::resman(), assets.model_assets, error)) << error;
    }
    void TearDown() override
    {
        scenes.clear();
        kernel::resman().unload_module();
        NwnItemAcquisition::TearDown();
    }
    bool build(viewer::PreviewRenderResources& render) { return build_nwn_item_scenes(session, assets, render, scenes, error); }
    void capture(TestGfxRuntime& gfx, viewer::ViewerSession& view, const char* path)
    {
        const viewer::ViewerViewport viewport{0, 0, 256, 256};
        ASSERT_TRUE(view.fit_to_scene(viewport));
        const auto bounds = view.scene()->current_bounds();
        view.camera().set_orbit_view(bounds.center(), bounds.radius() * 2.5f, 135.0f, 20.0f);
        auto* commands = gfx::begin_frame(gfx.context);
        ASSERT_NE(commands, nullptr);
        gfx::cmd_begin_render(commands, {}, gfx::RenderLoadOp::clear);
        gfx::cmd_end_render(commands);
        view.tick(16);
        view.render(commands, viewport);
        ASSERT_TRUE(gfx::capture_screenshot(gfx.context, commands, path));
    }
};

TEST(PreparedObjectSession, HeadlessHandoffSupportsExistingObjectKindsAndPreservesNativeIdentities)
{
    viewer::PreviewRenderResources resources{nullptr};
    viewer::ViewerSession view{resources};
    auto* local = kernel::objects().make<Item>();
    ASSERT_NE(local, nullptr);
    const auto native = local->handle();
    auto cleanup = scope_exit([&] { view.clear(); kernel::objects().destroy(native); });
    const auto count = kernel::objects().object_count();
    const std::array types{ObjectType::creature, ObjectType::item, ObjectType::door,
        ObjectType::placeable, ObjectType::encounter, ObjectType::waypoint,
        ObjectType::sound, ObjectType::store, ObjectType::trigger};
    for (const auto type : types) {
        const auto owner = type == ObjectType::item ? native : ObjectHandle{ObjectID{40001}, type, 7};
        auto scene = std::make_unique<viewer::PreviewScene>();
        scene->owns_root_object = false;
        scene->external_object_identities = true;
        scene->active_object = owner;
        const auto generation = view.scene_generation();
        ASSERT_TRUE(view.install_prepared_object(scene, "received object"));
        EXPECT_FALSE(scene);
        EXPECT_GT(view.scene_generation(), generation);
        EXPECT_EQ(view.active_object(), owner);
        EXPECT_EQ(view.local_active_object(), ObjectHandle{});
        EXPECT_EQ(view.scene_kind(), viewer::ViewerSceneKind::object_file);
        view.tick(16);
        EXPECT_FALSE(view.refresh_live_object_palettes());
        EXPECT_EQ(kernel::objects().get<Item>(native), local);
        EXPECT_EQ(kernel::objects().object_count(), count);
    }
    view.clear();
    EXPECT_EQ(kernel::objects().get<Item>(native), local);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST(PreparedObjectSession, HeadlessInvalidHandoffPreservesBothScenesAndGeneration)
{
    viewer::PreviewRenderResources resources{nullptr};
    viewer::ViewerSession view{resources};
    const ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    auto installed = std::make_unique<viewer::PreviewScene>();
    installed->owns_root_object = false;
    installed->external_object_identities = true;
    installed->active_object = owner;
    ASSERT_TRUE(view.install_prepared_object(installed, "retained"));
    const auto* retained = view.scene();
    const auto generation = view.scene_generation();
    for (int mode = 0; mode < 12; ++mode) {
        auto candidate = std::make_unique<viewer::PreviewScene>();
        candidate->owns_root_object = false;
        candidate->external_object_identities = true;
        candidate->active_object = owner;
        if (mode == 0) { candidate->is_area = true; }
        if (mode == 1) { candidate->area_render_scene = std::make_unique<viewer::AreaRenderScene>(); }
        if (mode == 2) { candidate->external_object_identities = false; }
        if (mode == 3) { candidate->owns_root_object = true; }
        if (mode == 4) { candidate->root_object = owner; }
        if (mode == 5) { candidate->active_object.id = object_invalid; }
        if (mode == 6) { candidate->active_object.version = ObjectHandle::max_version; }
        if (mode == 7) { candidate->active_object.type = ObjectType::module; }
        if (mode == 8) { candidate->active_object.type = ObjectType::tile; }
        if (mode == 9) { candidate->active_object.type = ObjectType::player; }
        if (mode == 10) { candidate->active_object.type = ObjectType::invalid; }
        const auto* incoming = candidate.get();
        EXPECT_FALSE(view.install_prepared_object(candidate, mode == 11 ? "" : "invalid")) << mode;
        EXPECT_EQ(candidate.get(), incoming);
        EXPECT_EQ(view.scene(), retained);
        EXPECT_EQ(view.scene_generation(), generation);
        EXPECT_EQ(view.active_object(), owner);
        EXPECT_EQ(view.loaded_source(), "retained");
    }
}

TEST(PreparedObjectSession, SameOwnerReplacementPreservesCameraAndRejectsStaleHandoffs)
{
    viewer::PreviewRenderResources resources{nullptr};
    viewer::ViewerSession view{resources};
    const ObjectHandle owner{ObjectID{40001}, ObjectType::waypoint, 7};
    const auto make_scene = [&] {
        auto scene = std::make_unique<viewer::PreviewScene>();
        scene->owns_root_object = false;
        scene->external_object_identities = true;
        scene->active_object = owner;
        return scene;
    };
    auto initial = make_scene();
    ASSERT_TRUE(view.install_prepared_object(initial, "retained"));
    view.camera().set_free_view({10, 20, 30}, {1, 2, 3}, viewer::Camera::ProjectionMode::perspective);
    view.set_playing(false);
    const auto position = view.camera().get_position();
    const auto target = view.camera().get_target();
    const auto generation = view.scene_generation();
    auto replacement = make_scene();
    const auto* next = replacement.get();
    ASSERT_TRUE(view.replace_prepared_object(generation, replacement).ok());
    EXPECT_FALSE(replacement);
    EXPECT_EQ(view.scene(), next);
    EXPECT_EQ(view.scene_generation(), generation + 1);
    EXPECT_EQ(view.camera().get_position(), position);
    EXPECT_EQ(view.camera().get_target(), target);
    EXPECT_EQ(view.loaded_source(), "retained");
    EXPECT_FALSE(view.playing());
    auto stale = make_scene();
    const auto* incoming = stale.get();
    EXPECT_EQ(view.replace_prepared_object(generation, stale).status, viewer::ObjectVisualRefreshStatus::invalid_input);
    EXPECT_EQ(stale.get(), incoming);
    EXPECT_EQ(view.scene(), next);
    stale->active_object.version = 8;
    EXPECT_EQ(view.replace_prepared_object(view.scene_generation(), stale).status, viewer::ObjectVisualRefreshStatus::invalid_input);
    stale->active_object = owner;
    stale->is_area = true;
    EXPECT_EQ(view.replace_prepared_object(view.scene_generation(), stale).status, viewer::ObjectVisualRefreshStatus::invalid_input);
    EXPECT_EQ(stale.get(), incoming);
    EXPECT_EQ(view.scene(), next);
}

TEST_F(NwnItemScenes, RejectsPendingUnpublishedWrongMappingsAndStaleResourcesBeforeGraphics)
{
    viewer::PreviewRenderResources render{nullptr};
    start();
    ASSERT_FALSE(HasFatalFailure());
    scenes[0] = std::make_unique<viewer::PreviewScene>();
    auto* retained = scenes[0].get();
    EXPECT_FALSE(build(render));
    EXPECT_EQ(scenes[0].get(), retained);
    finish(kernel::resman());
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(build(render));
    EXPECT_NE(error.find("published"), error.npos) << error;
    ASSERT_TRUE(publish_nwn_model_assets(session, kernel::resman(), assets.model_assets, error)) << error;
    EXPECT_FALSE(build_nwn_item_scenes(session, assets, render, {}, error));
    const auto good = assets;
    for (int mode = 0; mode < 5; ++mode) {
        assets = good;
        if (mode == 0) { ++assets.previews.context.world; }
        if (mode == 1) { assets.mannequins[0] = 1; }
        if (mode == 2) { ++assets.bindings[0].selection.appearance; }
        if (mode == 3) { assets.bindings[0].display.helmet_scale += 1; }
        if (mode == 4) { assets.bindings[0].model = "zz_unreceived"; }
        EXPECT_FALSE(build(render)) << mode;
        EXPECT_EQ(scenes[0].get(), retained);
        EXPECT_NE(error.find("[ec]"), error.npos) << error;
    }
    assets = good;
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    EXPECT_FALSE(build(render));
    EXPECT_EQ(scenes[0].get(), retained);

    ordinary();
    auto visual = input.objects.back().visual;
    EXPECT_FALSE(viewer::build_item_visual_scenes(render, {&visual, 1}, {}, error));
    visual.models[0].flags = UINT32_MAX;
    EXPECT_FALSE(viewer::build_item_visual_scenes(render, {&visual, 1}, scenes, error));
    visual.models[0].flags = 0;
    visual.owner.type = ObjectType::creature;
    EXPECT_FALSE(viewer::build_item_visual_scenes(render, {&visual, 1}, scenes, error));
    EXPECT_EQ(scenes[0].get(), retained);
    EXPECT_TRUE(viewer::build_item_visual_scenes(render, {}, {}, error));
}

TEST_F(NwnItemScenes, OffscreenMixedPreviewsPreserveItemIdentityPalettesAndSessionOwnership)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "Offscreen graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto view = device.make_session();
    auto cleanup = scope_exit([&] { view->clear(); scenes.clear(); });
    ordinary();
    ordinary();
    input.objects.back().visual.models[0].flags = ObjectVisualModelFlags::hidden_in_game;
    std::swap(input.objects[0], input.objects[1]);
    start(true);
    ASSERT_FALSE(HasFatalFailure());
    publish();
    ASSERT_FALSE(HasFatalFailure());
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(build(*device.preview_resources())) << error;
    for (size_t i = 0; i < scenes.size(); ++i) {
        auto& scene = *scenes[i];
        const auto& object = input.objects[i];
        EXPECT_EQ(scene.active_object, object.visual.owner);
        EXPECT_FALSE(kernel::objects().valid(scene.active_object));
        EXPECT_EQ(scene.root_object, ObjectHandle{});
        EXPECT_TRUE(scene.external_object_identities);
        EXPECT_FALSE(scene.owns_root_object);
        EXPECT_EQ(scene.static_models.size(), object.mannequin ? 2u : 1u);
        size_t palettes = 0;
        for (size_t j = 0; j < scene.static_models.size(); ++j) {
            for (const auto handle : scene.static_model_instance(j)->material_override_handles) {
                const auto* material = scene.material_overrides.get(handle);
                if (!material || !material->material.albedo_uses_plt) { continue; }
                EXPECT_EQ(material->material.plt_colors0.x, object.mannequin ? 22u : 19u);
                EXPECT_EQ(material->material.plt_colors1.x, object.mannequin ? 37u : 51u);
                ++palettes;
            }
        }
        EXPECT_GT(palettes, 0u);
    }
    const auto first = input.objects[0].visual.owner;
    input.objects.clear();
    assets = {};
    ASSERT_TRUE(view->install_prepared_object(scenes[0], "received Item"));
    EXPECT_FALSE(scenes[0]);
    EXPECT_EQ(view->active_object(), first);
    EXPECT_FALSE(view->refresh_live_object_palettes());
    const auto* retained = view->scene();
    const auto generation = view->scene_generation();
    auto* incoming = scenes[1].get();
    EXPECT_FALSE(view->install_prepared_object(scenes[1], ""));
    scenes[1]->external_object_identities = false;
    EXPECT_FALSE(view->install_prepared_object(scenes[1], "invalid"));
    scenes[1]->external_object_identities = true;
    EXPECT_EQ(scenes[1].get(), incoming);
    EXPECT_EQ(view->scene(), retained);
    EXPECT_EQ(view->scene_generation(), generation);
    capture(gfx, *view, "tmp/received-item-palette.png");
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(view->install_prepared_object(scenes[1], "received mannequin"));
    EXPECT_GT(view->scene_generation(), generation);
    EXPECT_EQ(view->scene()->static_models.size(), 2u);
    view->tick(16);
    view->clear();
    scenes.clear();
    EXPECT_EQ(kernel::objects().object_count(), count);
    RecordProperty("native_objects_created", "0");
    RecordProperty("mixed_preview_count", "3");
}

TEST_F(NwnItemScenes, OffscreenExternalHandleCollisionPreservesLocalItem)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "Offscreen graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto view = device.make_session();
    auto* local = kernel::objects().make<Item>();
    ASSERT_NE(local, nullptr);
    const auto owner = local->handle();
    auto cleanup = scope_exit([&] { view->clear(); scenes.clear(); kernel::objects().destroy(owner); });
    input.objects[0].visual.owner = owner;
    const auto count = kernel::objects().object_count();
    nlohmann::json before, after;
    ASSERT_TRUE(serialize(local, before, SerializationProfile::instance));
    start(true);
    ASSERT_FALSE(HasFatalFailure());
    publish();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(build(*device.preview_resources())) << error;
    ASSERT_TRUE(view->install_prepared_object(scenes[0], "external Item"));
    EXPECT_EQ(view->active_object(), owner);
    view->tick(16);
    EXPECT_FALSE(view->refresh_live_object_palettes());
    view->clear();
    EXPECT_EQ(kernel::objects().get<Item>(owner), local);
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_TRUE(serialize(local, after, SerializationProfile::instance));
    EXPECT_EQ(after, before);
}

#if defined(ROLLNW_TEST_CLIENT_EXECUTABLE)
// The full client test target owns the existing native Item UI preview adapter.
TEST_F(NwnItemScenes, OffscreenArmorAndWeaponMatchNativeGeometryAndPalettesWithoutDownloads)
{
    // Avoid the triangle-only development overrides for this native comparison.
    const auto install = kernel::config().install_path();
    kernel::services().shutdown();
    kernel::config().set_paths(install, "tmp/received_item_render_user");
    kernel::services().start();
    if (kernel::resman().demand(Resource{"pmh0"sv, ResourceType::mdl}).bytes.size() == 0) {
        GTEST_SKIP() << "Full desktop human body assets unavailable; run with desktop NWN_ROOT";
    }
    auto& runtime = kernel::runtime();
    runtime.add_module_path(fs::path{ROLLNW_TEST_SOURCE_DIR} / "tools/ui/scripts/toolset");
    auto& objects = kernel::objects();
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "Offscreen graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto view = device.make_session();
    ItemPreviewState armor_preview, weapon_preview;
    std::array<ObjectDocument, 2> owners;
    std::array<std::unique_ptr<viewer::PreviewScene>, 2> native;
    auto cleanup = scope_exit([&] { view->clear(); scenes.clear(); native = {}; });
    auto* armor = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    auto* weapon = objects.load<Item>("nw_wswss001");
    ASSERT_NE(armor, nullptr);
    ASSERT_NE(weapon, nullptr);
    ASSERT_TRUE(owners[0].adopt(armor->handle()));
    ASSERT_TRUE(owners[1].adopt(weapon->handle()));
    ASSERT_TRUE(refresh_item_preview(armor_preview, armor->handle(), ObjectHandle{}, 1));
    ASSERT_TRUE(refresh_item_preview(weapon_preview, weapon->handle(), ObjectHandle{}, 1));
    ASSERT_TRUE(armor_preview.armor);
    ASSERT_FALSE(weapon_preview.armor);
    input.objects.clear();
    const std::array previews{armor_preview.preview_object(), weapon_preview.preview_object()};
    const viewer::PreviewSceneLoadOptions options{.visual_render_mode = ObjectVisualRenderMode::toolset};
    for (size_t i = 0; i < previews.size(); ++i) {
        native[i] = viewer::build_live_object_scene(*device.preview_resources(), previews[i], "native parity fixture", options);
        ASSERT_TRUE(native[i]);
        const auto* visual = objects.components().find_visual(previews[i]);
        ASSERT_NE(visual, nullptr);
        auto& received = input.objects.emplace_back();
        received.visual = *visual;
        received.visual.owner = owners[i].object();
        received.mannequin = i == 0;
        if (received.mannequin) {
            const CreatureModelSelection selection{visual->appearance, visual->body_variant};
            ASSERT_TRUE(runtime.profile_creature_models({&selection, 1}, {&received.display, 1}, error)) << error;
        }
    }
    mount_kernel();
    ASSERT_FALSE(HasFatalFailure());
    publish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(requests, 0u);
    const auto count = objects.object_count();
    std::array<nlohmann::json, 2> before, after;
    ASSERT_TRUE(serialize(armor, before[0], SerializationProfile::instance));
    ASSERT_TRUE(serialize(weapon, before[1], SerializationProfile::instance));
    ASSERT_TRUE(build(*device.preview_resources())) << error;
    for (size_t i = 0; i < scenes.size(); ++i) {
        SCOPED_TRACE(i);
        const auto& expected = *native[i];
        const auto& actual = *scenes[i];
        EXPECT_EQ(actual.load_report.model_names, expected.load_report.model_names);
        ASSERT_EQ(actual.static_models.size(), expected.static_models.size());
        EXPECT_EQ(actual.model_attachments.size(), expected.model_attachments.size());
        for (size_t j = 0; j < actual.static_models.size(); ++j) {
            const auto& actual_model = *actual.static_models[j];
            const auto& expected_model = *expected.static_models[j];
            EXPECT_EQ(actual_model.name, expected_model.name);
            EXPECT_EQ(actual_model.primitives.size(), expected_model.primitives.size());
            EXPECT_EQ(actual_model.nodes.size(), expected_model.nodes.size());
            EXPECT_EQ(actual_model.bounds.min, expected_model.bounds.min);
            EXPECT_EQ(actual_model.bounds.max, expected_model.bounds.max);
            const auto& actual_handles = actual.static_model_instance(j)->material_override_handles;
            const auto& expected_handles = expected.static_model_instance(j)->material_override_handles;
            ASSERT_EQ(actual_handles.size(), expected_handles.size());
            for (size_t k = 0; k < actual_handles.size(); ++k) {
                const auto* a = actual.material_overrides.get(actual_handles[k]);
                const auto* b = expected.material_overrides.get(expected_handles[k]);
                ASSERT_EQ(a != nullptr, b != nullptr);
                if (!a) { continue; }
                EXPECT_EQ(a->material.plt_colors0, b->material.plt_colors0);
                EXPECT_EQ(a->material.plt_colors1, b->material.plt_colors1);
                EXPECT_EQ(a->material.plt_colors2, b->material.plt_colors2);
            }
        }
        ASSERT_TRUE(view->install_prepared_object(scenes[i], "received native fixture"));
        capture(gfx, *view, i == 0 ? "tmp/received-item-armor.png" : "tmp/received-item-weapon.png");
        ASSERT_FALSE(HasFatalFailure());
        view->clear();
    }
    EXPECT_EQ(objects.object_count(), count);
    ASSERT_TRUE(serialize(armor, after[0], SerializationProfile::instance));
    ASSERT_TRUE(serialize(weapon, after[1], SerializationProfile::instance));
    EXPECT_EQ(after, before);
    RecordProperty("resource_request_batches", int(requests));
    RecordProperty("armor_models", native[0]->static_models.size());
    RecordProperty("weapon_models", native[1]->static_models.size());
}
#endif
} // namespace
