#include "../tools/client/nwn_body_scene.hpp"
#include "render_test_gfx.hpp"
#include "server_body_preview_fixture.hpp"

#include <nw/objects/Creature.hpp>
#include <nw/render/viewer/device.hpp>
#include <nw/render/viewer/session.hpp>
#include <nw/util/scope_exit.hpp>

namespace {
namespace viewer = nw::render::viewer;

class NwnBodyScenes : public NwnBodyAcquisition {
protected:
    std::array<std::unique_ptr<viewer::PreviewScene>, 1> scenes;
    void start(bool geometry = false)
    {
        auto bytes = model("zz_body_rig");
        if (geometry) {
            bytes = std::string{ResourceData::from_file("test_data/user/development/test_mtr_material.mdl").bytes.string_view()};
            const std::string original = "test_mtr_material";
            size_t pos = 0;
            while ((pos = bytes.find(original, pos)) != bytes.npos) {
                bytes.replace(pos, original.size(), "zz_body_rig");
                pos += 11;
            }
            const auto end = bytes.find("donemodel zz_body_rig");
            ASSERT_NE(end, bytes.npos);
            bytes.insert(end, "newanim pause zz_body_rig\nlength 1\ntranstime 0\nanimroot zz_body_rig\n"
                              "node dummy zz_body_rig\nparent NULL\npositionkey 2\n0 0 0 0\n1 0 0 0\nendnode\n"
                              "doneanim pause zz_body_rig\n");
        }
        add("zz_body_rig.mdl", bytes);
        mount();
        kernel::resman().unfreeze();
        ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
        kernel::resman().build_registry();
        ASSERT_TRUE(begin_nwn_body_assets(session, kernel::resman(), input, assets, error)) << error;
    }
    void TearDown() override
    {
        scenes[0].reset();
        kernel::resman().unload_module();
        NwnBodyAcquisition::TearDown();
    }
    bool build(viewer::PreviewRenderResources& render) { return build_nwn_body_scenes(session, assets, render, scenes, error); }
};

TEST_F(NwnBodyScenes, RejectsPendingUnpublishedWrongCapacityAndStaleResourcesBeforeGraphics)
{
    viewer::PreviewRenderResources render{nullptr};
    scenes[0] = std::make_unique<viewer::PreviewScene>();
    auto* retained = scenes[0].get();
    start();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(build(render));
    EXPECT_EQ(scenes[0].get(), retained);
    finish(kernel::resman());
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(build(render));
    EXPECT_NE(error.find("published"), error.npos) << error;
    EXPECT_EQ(scenes[0].get(), retained);
    ASSERT_TRUE(publish_nwn_model_assets(session, kernel::resman(), assets.model_assets, error)) << error;
    EXPECT_FALSE(build_nwn_body_scenes(session, assets, render, {}, error));
    ++assets.previews.context.world;
    EXPECT_FALSE(build(render));
    --assets.previews.context.world;
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    EXPECT_FALSE(build(render));
    EXPECT_EQ(scenes[0].get(), retained);
}

TEST_F(NwnBodyScenes, OffscreenReceivedRigBuildsGeometryWithExternalIdentityAndNoNativeOwner)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "Offscreen graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto cleanup = scope_exit([&] { scenes[0].reset(); });
    start(true);
    ASSERT_FALSE(HasFatalFailure());
    finish(kernel::resman());
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(publish_nwn_model_assets(session, kernel::resman(), assets.model_assets, error)) << error;
    const auto count = kernel::objects().object_count();
    const auto owner = input.objects[0].owner;
    ASSERT_FALSE(kernel::objects().valid(owner));
    ASSERT_TRUE(build(*device.preview_resources())) << error;
    ASSERT_TRUE(scenes[0]);
    EXPECT_EQ(scenes[0]->static_models.size(), 1);
    EXPECT_EQ(scenes[0]->root_object, ObjectHandle{});
    EXPECT_EQ(scenes[0]->active_object, owner);
    EXPECT_TRUE(scenes[0]->external_object_identities);
    EXPECT_FALSE(scenes[0]->owns_root_object);
    EXPECT_EQ(kernel::objects().object_count(), count);
    input.objects.clear();
    assets = {};
    EXPECT_EQ(scenes[0]->active_object, owner);
    EXPECT_EQ(scenes[0]->static_models.size(), 1);
    scenes[0].reset();
    EXPECT_EQ(kernel::objects().object_count(), count);
    RecordProperty("render_models", "1");
    RecordProperty("native_objects_created", "0");
}

TEST_F(NwnBodyScenes, OffscreenExternalHandleCollisionPreservesLocalCreature)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "Offscreen graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto* local = kernel::objects().make<Creature>();
    ASSERT_NE(local, nullptr);
    const auto owner = local->handle();
    auto cleanup = scope_exit([&] { scenes[0].reset(); kernel::objects().destroy(owner); });
    input.objects[0].owner = owner;
    const auto count = kernel::objects().object_count();
    start(true);
    ASSERT_FALSE(HasFatalFailure());
    finish(kernel::resman());
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(publish_nwn_model_assets(session, kernel::resman(), assets.model_assets, error)) << error;
    ASSERT_TRUE(build(*device.preview_resources())) << error;
    EXPECT_EQ(scenes[0]->active_object, owner);
    EXPECT_TRUE(scenes[0]->external_object_identities);
    EXPECT_FALSE(scenes[0]->owns_root_object);
    EXPECT_EQ(scenes[0]->root_object, ObjectHandle{});
    EXPECT_EQ(scenes[0]->static_models.size(), 1);
    scenes[0].reset();
    EXPECT_TRUE(kernel::objects().valid(owner));
    EXPECT_EQ(kernel::objects().get<Creature>(owner), local);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(NwnBodyScenes, OffscreenBodyInstallationAndRestorationRetainThePreparedArea)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "Offscreen graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    viewer::ViewerSession session_view{*device.preview_resources()};
    auto cleanup = scope_exit([&] { session_view.clear(); scenes[0].reset(); });
    start(true);
    ASSERT_FALSE(HasFatalFailure());
    finish(kernel::resman());
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(publish_nwn_model_assets(session, kernel::resman(), assets.model_assets, error)) << error;
    const auto count = kernel::objects().object_count();
    const auto owner = input.objects[0].owner;
    viewer::PreparedAreaObject object;
    object.visual.owner = owner;
    object.visual.appearance = assets.bindings[0].selection.appearance;
    object.visual.body_variant = assets.bindings[0].selection.body_variant;
    object.creature = 0;
    object.spatial.position = {3, 4, 0};
    const std::array<AreaTile, 1> tiles{};
    const std::array<uint32_t, 1> tile_models{UINT32_MAX};
    const viewer::PreparedAreaVisual area{1, 1, AreaFlags::none, {}, 5, tiles, {}, tile_models, {&object, 1}, assets.bindings, {}};
    std::array<std::unique_ptr<viewer::PreviewScene>, 1> original;
    ASSERT_TRUE(viewer::build_area_visual_scenes(*device.preview_resources(), {&area, 1}, original, error)) << error;
    ASSERT_EQ(original[0]->static_models.size(), 1);
    const auto original_asset = original[0]->static_models[0];
    ASSERT_TRUE(session_view.install_prepared_area(original[0], "remote.are"));
    session_view.set_area_object_selection_enabled(true);
    ASSERT_TRUE(session_view.set_area_object_selection(owner));
    const auto generation = session_view.scene_generation();
    const auto camera = session_view.camera().get_position();
    ASSERT_TRUE(build(*device.preview_resources())) << error;
    ASSERT_TRUE(scenes[0]->static_model_instance(0)->animation.backend);
    EXPECT_GT(scenes[0]->static_model_instance(0)->animation.time, 0);
    auto result = viewer::place_prepared_creature_scenes({&object.spatial, 1}, scenes);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    result = session_view.exchange_prepared_area_visuals(generation, 0, scenes);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_TRUE(session_view.scene()->is_area);
    EXPECT_EQ(session_view.scene()->area_objects, (std::vector<ObjectHandle>{owner}));
    EXPECT_EQ(session_view.active_object(), owner);
    EXPECT_EQ(session_view.camera().get_position(), camera);
    EXPECT_EQ(session_view.scene()->static_model_instance(0)->root_transform[3], glm::vec4(3, 4, 0, 1));
    ASSERT_EQ(scenes[0]->static_models.size(), 1);
    EXPECT_EQ(scenes[0]->static_models[0], original_asset);
    result = session_view.exchange_prepared_area_visuals(generation, 1, scenes);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(session_view.scene()->static_models[0], original_asset);
    EXPECT_EQ(session_view.active_object(), owner);
    EXPECT_EQ(session_view.scene_generation(), generation);
    EXPECT_EQ(session_view.prepared_visual_publication(), 2);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

} // namespace
