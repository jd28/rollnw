#include <gtest/gtest.h>

#include "item_gff_builders.hpp"
#include "render_test_gfx.hpp"

#include "../tools/client/appearance_view.hpp"
#include "../tools/client/item_preview.hpp"
#include "../tools/client/object_edits.hpp"
#include "../tools/client/object_workbench.hpp"
#include "../tools/client/preview_session.hpp"
#include "../tools/client/workspace.hpp"
#include "../tools/ui/smalls_object_properties.hpp"

#include "nwn1_script_test_helpers.hpp"
#include <nw/formats/Image.hpp>
#include <nw/formats/Tileset.hpp>
#include <nw/gfx/gfx.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/ModelCache.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/render/area_tile_grid.hpp>
#include <nw/render/model_asset.hpp>
#include <nw/render/render_service.hpp>
#include <nw/render/viewer/area_lighting.hpp>
#include <nw/render/viewer/device.hpp>
#include <nw/render/viewer/preview_model_animation.hpp>
#include <nw/render/viewer/preview_nwn_creature.hpp>
#include <nw/render/viewer/preview_object.hpp>
#include <nw/render/viewer/preview_scene.hpp>
#include <nw/render/viewer/scene_debug.hpp>
#include <nw/render/viewer/scene_lights.hpp>
#include <nw/render/viewer/session.hpp>
#include <nw/resources/assets.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace {

using namespace std::literals;

std::filesystem::path cesium_man_path()
{
    const std::filesystem::path candidates[] = {
        "tests/test_data/renderer/CesiumMan/glTF-Binary/CesiumMan.glb",
        "test_data/renderer/CesiumMan/glTF-Binary/CesiumMan.glb",
    };
    for (const auto& candidate : candidates) {
        if (std::filesystem::exists(candidate)) {
            return candidate;
        }
    }
    return candidates[0];
}

testing::AssertionResult resource_payloads_available(std::span<const nw::Resource> resources)
{
    for (const auto& resource : resources) {
        const auto data = nw::kernel::resman().demand(resource);
        if (data.bytes.size() == 0u) {
            return testing::AssertionFailure()
                << "resource is indexed but has no payload: " << resource.filename();
        }
    }
    return testing::AssertionSuccess();
}

nw::Sound* make_toolset_sound(bool positional, bool random_position)
{
    nw::GffBuilder builder{nw::Sound::serial_id};
    builder.top.add_field("TemplateResRef", nw::Resref{"test_sound"});
    builder.top.add_field("MinDistance", 1.0f);
    builder.top.add_field("MaxDistance", 12.0f);
    builder.top.add_field("Elevation", 0.0f);
    builder.top.add_field("Positional", static_cast<uint8_t>(positional));
    builder.top.add_field(
        "RandomPosition", static_cast<uint8_t>(random_position));
    builder.build();
    nw::ResourceData resource;
    resource.bytes = builder.to_byte_array();
    nw::Gff gff{std::move(resource)};
    if (!gff.valid()) {
        return nullptr;
    }
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    if (!sound
        || !nw::deserialize(
            sound, gff.toplevel(), nw::SerializationProfile::blueprint)) {
        if (sound) {
            nw::kernel::objects().destroy(sound->handle());
        }
        return nullptr;
    }
    return sound;
}

TEST(RenderViewerPreparedDraws, AreaStaticModelCacheDoesNotExtendModelLifetime)
{
    nw::render::viewer::PreviewRenderResources resources{nullptr};
    auto model = std::make_shared<nw::render::RenderModel>();
    std::weak_ptr<nw::render::RenderModel> observed = model;
    const nw::Resref cache_key;

    resources.prepare_area_static_models(1);
    resources.store_area_static_model(cache_key, model);
    {
        const auto cached = resources.find_area_static_model(cache_key);
        EXPECT_EQ(cached, model);
    }
    resources.prepare_area_static_models(2);
    EXPECT_FALSE(resources.find_area_static_model(cache_key));
    resources.store_area_static_model(cache_key, model);

    model.reset();
    EXPECT_TRUE(observed.expired());
    resources.prepare_area_static_models(2);
    EXPECT_FALSE(resources.find_area_static_model(cache_key));
}

bool set_object_propset_int(
    nw::ObjectHandle object, const char* propset_name, const char* field, int32_t value)
{
    if (!nw::kernel::objects().valid(object)) { return false; }

    auto& rt = nw::kernel::runtime();
    rt.init_object_propsets(object);
    const auto tid = rt.type_id(propset_name, false);
    if (tid == nw::smalls::invalid_type_id) { return false; }

    auto ref = rt.get_or_create_propset_ref(tid, object);
    if (ref.type_id == nw::smalls::invalid_type_id) { return false; }

    const auto* def = rt.get_struct_def(ref.type_id);
    if (!def) { return false; }

    const uint32_t index = def->field_index(field);
    if (index == std::numeric_limits<uint32_t>::max()) { return false; }

    const auto& field_def = def->fields[index];
    return rt.write_value_field_at_offset(ref, field_def.offset, rt.int_type(),
        nw::smalls::Value::make_int(value));
}

bool set_creature_appearance_propset_int(nw::Creature* creature, const char* field, int32_t value)
{
    return creature
        && set_object_propset_int(creature->handle(),
            "nwn1.propsets.CreatureAppearance", field, value);
}

bool render_viewer_frame(
    nw::gfx::Context* context,
    nw::render::viewer::ViewerSession& session,
    const nw::render::viewer::ViewerViewport& viewport,
    std::string& failure,
    int32_t dt_ms = 0)
{
    auto* cmd = nw::gfx::begin_frame(context);
    if (!cmd) {
        failure = "begin_frame failed";
        return false;
    }

    session.tick(dt_ms);
    session.render(cmd, viewport);
    nw::gfx::end_frame(context);
    nw::gfx::wait_idle(context);
    return true;
}

TEST(RenderViewerPreparedDraws, SceneGpuTimingEnclosesPassesAndRejectsMissingQueries)
{
    namespace viewer = nw::render::viewer;
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto session = device.make_session();
    ASSERT_TRUE(session->load_model(cesium_man_path().string()));
    const viewer::ViewerViewport viewport{0, 0, 256, 256};
    std::string failure;
    for (int frame = 0; frame < 6; ++frame) {
        ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
        EXPECT_FALSE(session->last_frame_stats().gpu_scene_available);
    }
    session->set_gpu_scene_timing_enabled(true);

    auto* cmd = nw::gfx::begin_frame(gfx.context);
    ASSERT_NE(cmd, nullptr);
    const auto probe = nw::gfx::cmd_begin_gpu_timer(cmd, "probe");
    nw::gfx::cmd_end_gpu_timer(cmd, probe);
    nw::gfx::end_frame(gfx.context);
    nw::gfx::wait_idle(gfx.context);
    if (!probe.valid()) { GTEST_SKIP() << "GPU timestamps unavailable"; }

    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    EXPECT_FALSE(session->last_frame_stats().gpu_scene_available);
    for (int i = 0; i < 6; ++i) {
        ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    }
    const auto& stats = session->last_frame_stats();
    ASSERT_TRUE(stats.gpu_scene_available);
    EXPECT_GT(stats.gpu_scene_seconds, 0.0f);
    const float pass_seconds = stats.gpu_shadow_seconds + stats.gpu_opaque_seconds
        + stats.gpu_water_seconds + stats.gpu_transparent_seconds
        + stats.gpu_particles_seconds + stats.gpu_debug_seconds + stats.gpu_forward_plus_cull_seconds;
    EXPECT_GE(stats.gpu_scene_seconds + 1.0e-6f, pass_seconds);

    // Exhaust each frame's query capacity, then retire all previous scene timers.
    // Missing results must not preserve a stale measurement or become valid zeroes.
    for (int frame = 0; frame < 6; ++frame) {
        cmd = nw::gfx::begin_frame(gfx.context);
        ASSERT_NE(cmd, nullptr);
        while (true) {
            const auto timer = nw::gfx::cmd_begin_gpu_timer(cmd, "probe");
            if (!timer.valid()) { break; }
            nw::gfx::cmd_end_gpu_timer(cmd, timer);
        }
        session->render(cmd, viewport);
        nw::gfx::end_frame(gfx.context);
        nw::gfx::wait_idle(gfx.context);
    }
    EXPECT_FALSE(session->last_frame_stats().gpu_scene_available);
    EXPECT_EQ(session->last_frame_stats().gpu_scene_seconds, 0.0f);
    for (int frame = 0; frame < 6; ++frame) {
        ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    }
    EXPECT_TRUE(session->last_frame_stats().gpu_scene_available);
    session->set_gpu_scene_timing_enabled(false);
    for (int frame = 0; frame < 6; ++frame) {
        ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    }
    EXPECT_FALSE(session->last_frame_stats().gpu_scene_available);
}

TEST(RenderViewerPreparedDraws, ItemMannequinsRenderBothGendersWithoutChangingWorldSession)
{
    namespace viewer = nw::render::viewer;
    // The development fixtures contain an intentionally truncated female rig.
    // Render acceptance uses the install's complete bodies without that override.
    const auto install = nw::kernel::config().install_path();
    nw::kernel::services().shutdown();
    nw::kernel::config().set_paths(install, "tmp/item_preview_render_user");
    nw::kernel::services().start();
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    if (nw::kernel::resman().demand({nw::Resref{"tic01_j01_01"}, nw::ResourceType::mdl}).bytes.size() == 0) {
        GTEST_SKIP() << "DockerDemo desktop tile assets unavailable";
    }
    const std::array bodies{nw::Resource{"pmh0"sv, nw::ResourceType::mdl},
        nw::Resource{"pfh0"sv, nw::ResourceType::mdl}};
    if (!resource_payloads_available(bodies)) { GTEST_SKIP() << "full desktop human body assets unavailable"; }
    auto& runtime = nw::kernel::runtime();
    runtime.add_module_path(std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "tools/ui/scripts/toolset");
    auto* item = nw::kernel::objects().load_file<nw::Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(item, nullptr);
    nw::toolset::ObjectDocument item_owner;
    ASSERT_TRUE(item_owner.adopt(item->handle()));

    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto world = device.make_session();
    ASSERT_TRUE(world->load_area("start"));
    const auto root = world->scene()->root_object;
    const auto selected = world->active_object();
    const auto world_scene = world->scene();
    const auto camera = world->camera().get_view_matrix();
    nw::toolset::ItemPreviewState preview;
    const auto epoch = nw::toolset::object_mutation_state().epoch;
    ASSERT_TRUE(nw::toolset::refresh_item_preview(preview, item->handle(), nw::ObjectHandle{}, epoch));
    ASSERT_FALSE(preview.icon.empty()) << preview.diagnostic;
    auto mannequin = device.make_session();
    const viewer::ViewerViewport viewport{0, 0, 256, 256};
    std::vector<std::string> previous_models;
    for (int gender : {0, 1}) {
        ASSERT_TRUE(nw::toolset::select_item_preview_gender(preview, item->handle(), gender));
        ASSERT_TRUE(nw::toolset::refresh_item_preview(preview, item->handle(), nw::ObjectHandle{}, epoch));
        ASSERT_NE(preview.mannequin.object().type, nw::ObjectType::invalid) << preview.diagnostic;
        ASSERT_TRUE(mannequin->load_live_object(preview.preview_object(), "Armor mannequin"));
        ASSERT_FALSE(mannequin->scene()->static_models.empty());
        EXPECT_FALSE(mannequin->scene()->owns_root_object);
        if (!previous_models.empty()) { EXPECT_NE(mannequin->scene()->load_report.model_names, previous_models); }
        previous_models = mannequin->scene()->load_report.model_names;
        ASSERT_TRUE(mannequin->fit_to_scene(viewport));
        mannequin->camera().yaw(20.0f);
        auto* commands = nw::gfx::begin_frame(gfx.context);
        ASSERT_NE(commands, nullptr);
        nw::gfx::cmd_begin_render(commands, {}, nw::gfx::RenderLoadOp::clear);
        nw::gfx::cmd_end_render(commands);
        mannequin->tick(16);
        mannequin->render(commands, viewport);
        ASSERT_TRUE(nw::gfx::capture_screenshot(gfx.context, commands,
            gender == 0 ? "tmp/item-mannequin-male.png" : "tmp/item-mannequin-female.png"));
        EXPECT_EQ(world->scene(), world_scene);
        EXPECT_EQ(world->scene()->root_object, root);
        EXPECT_EQ(world->active_object(), selected);
        EXPECT_EQ(world->camera().get_view_matrix(), camera);
    }
    const auto before_icon = preview.icon;
    const auto mannequin_object = preview.preview_object();
    const auto* retained_scene = mannequin->scene();
    const auto retained_models = retained_scene->static_models;
    const auto retained_instances = retained_scene->static_model_instance_handles;
    const auto retained_camera = mannequin->camera().get_view_matrix();
    const auto override_count = retained_scene->material_overrides.size();
    for (const int32_t part : {-1, 18}) {
        const auto edit = nw::toolset::make_item_color_edits(runtime, item->handle(),
            std::array{part}, std::array{0}, std::array{14});
        ASSERT_TRUE(edit);
        for (const auto direction : {nw::toolset::ObjectEditDirection::forward, nw::toolset::ObjectEditDirection::inverse}) {
            ASSERT_TRUE(nw::toolset::apply_object_edits(runtime, *edit, direction).ok());
            ASSERT_TRUE(nw::toolset::refresh_item_preview(preview, item->handle(), nw::ObjectHandle{},
                nw::toolset::object_mutation_state().epoch));
            EXPECT_EQ(preview.preview_object(), mannequin_object);
            ASSERT_TRUE(mannequin->refresh_live_object_palettes());
            EXPECT_EQ(mannequin->scene(), retained_scene);
            EXPECT_EQ(retained_scene->static_models, retained_models);
            EXPECT_EQ(retained_scene->static_model_instance_handles, retained_instances);
            EXPECT_EQ(retained_scene->material_overrides.size(), override_count);
            EXPECT_EQ(mannequin->camera().get_view_matrix(), retained_camera);
            const auto* visual = nw::kernel::objects().components().find_visual(mannequin_object);
            ASSERT_NE(visual, nullptr);
            bool found_torso = false;
            for (size_t index = 0; index < retained_models.size(); ++index) {
                const auto row_index = retained_scene->model_palette_rows[index];
                if (row_index >= visual->models.size()) { continue; }
                const auto& row = visual->models[row_index];
                if (row.kind != nw::ObjectVisualModelKind::creature_model_part || row.part != 18) { continue; }
                const auto* instance = retained_scene->static_model_instance(index);
                for (const auto handle : instance->material_override_handles) {
                    const auto* material = retained_scene->material_overrides.get(handle);
                    if (!material || !material->material.plt_enabled) { continue; }
                    EXPECT_EQ(material->material.plt_colors1.x,
                        row.plt_colors.data[nw::plt_layer_cloth1]);
                    if (direction == nw::toolset::ObjectEditDirection::forward) {
                        EXPECT_EQ(material->material.plt_colors1.x, 14u);
                    }
                    found_torso = true;
                }
            }
            EXPECT_TRUE(found_torso);
            if (direction == nw::toolset::ObjectEditDirection::forward) {
                EXPECT_NE(preview.icon, before_icon);
            } else {
                EXPECT_EQ(preview.icon, before_icon);
            }
            std::string failure;
            EXPECT_TRUE(render_viewer_frame(gfx.context, *mannequin, viewport, failure)) << failure;
            EXPECT_EQ(world->scene(), world_scene);
            EXPECT_EQ(world->active_object(), selected);
            EXPECT_EQ(world->camera().get_view_matrix(), camera);
        }
    }
    EXPECT_FALSE(viewer::refresh_object_palettes(*mannequin->scene(),
        *nw::kernel::objects().components().find_visual(mannequin_object),
        nw::kernel::resman().generation() + 1));
    auto* changed_visual = nw::kernel::objects().components().find_visual(mannequin_object);
    ASSERT_FALSE(changed_visual->models.empty());
    ++changed_visual->models.front().model_part;
    EXPECT_FALSE(mannequin->refresh_live_object_palettes());
    --changed_visual->models.front().model_part;
    ASSERT_TRUE(mannequin->refresh_live_object_palettes());
    auto options = mannequin->preview_scene_load_options();
    options.visual_render_mode = nw::ObjectVisualRenderMode::game;
    mannequin->set_preview_scene_load_options(options);
    EXPECT_FALSE(mannequin->refresh_live_object_palettes());
    RecordProperty("mannequin_palette_models", retained_scene->model_palette_rows.size());
    RecordProperty("mannequin_palette_visual_rows", retained_scene->palette_visual.models.size());
    RecordProperty("visual_snapshot_bytes", sizeof(nw::ObjectVisualState));
}

TEST(RenderViewerPreparedDraws, PaletteBatchesPreserveOverridesAndRejectPartialPublication)
{
    namespace viewer = nw::render::viewer;
    viewer::PreviewScene scene;
    scene.root_object = nw::ObjectHandle{nw::ObjectID{42}, nw::ObjectType::creature};
    scene.owns_root_object = false;
    nw::ObjectVisualState visual;
    visual.owner = scene.root_object;
    visual.models.resize(3); // Row zero was skipped at load time.
    visual.base_plt_color_mask = 1u << nw::plt_layer_skin;
    visual.base_plt_colors.data[nw::plt_layer_skin] = 9;
    visual.models[1].plt_color_mask = 1u << nw::plt_layer_cloth1;
    visual.models[1].plt_colors.data[nw::plt_layer_cloth1] = 17;
    visual.models[2].plt_color_mask = 1u << nw::plt_layer_cloth1;
    visual.models[2].plt_colors.data[nw::plt_layer_cloth1] = 33;
    auto model = std::make_shared<nw::render::RenderModel>();
    model->materials.resize(1);
    model->materials[0].albedo_uses_plt = true;
    model->materials[0].albedo_index = 21u;
    std::vector<nw::render::ModelMaterialOverrideHandle> handles;
    for (size_t index = 0; index < 2; ++index) {
        scene.add(model); // Identical assets must retain distinct row palettes.
        const auto handle = scene.material_overrides.create({.material = model->materials[0]});
        scene.static_model_instance(index)->material_override_handles = {handle};
        handles.push_back(handle);
    }
    scene.model_palette_rows = {2, 1};
    scene.palette_resource_generation = 7;
    for (const auto type : {nw::ObjectType::creature, nw::ObjectType::item}) {
        scene.root_object.type = type;
        visual.owner = scene.root_object;
        scene.palette_visual = visual;
        ASSERT_TRUE(viewer::refresh_object_palettes(scene, visual, 7));
        EXPECT_EQ(scene.material_overrides.get(handles[0])->material.plt_colors1.x, 33u);
        EXPECT_EQ(scene.material_overrides.get(handles[1])->material.plt_colors1.x, 17u);
        EXPECT_EQ(scene.material_overrides.get(handles[0])->material.plt_colors0.x, 9u);
        EXPECT_EQ(scene.material_overrides.size(), 2u);
        EXPECT_EQ(scene.static_model_instance(1)->material_override_handles.front(), handles[1]);
    }

    auto changed = visual;
    changed.models[2].plt_colors.data[nw::plt_layer_cloth1] = 55;
    const auto unchanged = [&] {
        EXPECT_EQ(scene.material_overrides.get(handles[0])->material.plt_colors1.x, 33u);
    };
    EXPECT_FALSE(viewer::refresh_object_palettes(scene, changed, 8));
    unchanged();
    changed.models[0].attach_to = nw::Resref{"different"};
    EXPECT_FALSE(viewer::refresh_object_palettes(scene, changed, 7));
    unchanged();
    changed.models[0] = visual.models[0];
    changed.models[0].plt_color_mask = UINT32_MAX;
    EXPECT_FALSE(viewer::refresh_object_palettes(scene, changed, 7));
    unchanged();
    changed.models[0] = visual.models[0];
    scene.model_palette_rows.back() = viewer::PreviewScene::palette_row_unavailable;
    EXPECT_FALSE(viewer::refresh_object_palettes(scene, changed, 7));
    unchanged();
    scene.model_palette_rows.back() = 1;
    scene.material_overrides.destroy(handles.back());
    EXPECT_FALSE(viewer::refresh_object_palettes(scene, changed, 7));
    unchanged();
    scene.add(model);
    EXPECT_EQ(scene.palette_resource_generation, 0u);
    EXPECT_FALSE(viewer::refresh_object_palettes(scene, changed, 7));
    RecordProperty("visual_row_bytes", sizeof(nw::ObjectVisualModel));
    RecordProperty("palette_mapping_bytes", sizeof(uint32_t));
}

TEST(RenderViewerPreparedDraws, StandaloneItemPreviewsRenderWithoutChangingWorldSession)
{
    namespace viewer = nw::render::viewer;
    namespace toolset = nw::toolset;
    // Use full install models, not the generated triangle-only weapon fixtures.
    const auto install = nw::kernel::config().install_path();
    nw::kernel::services().shutdown();
    nw::kernel::config().set_paths(install, "tmp/item_preview_render_user");
    nw::kernel::services().start();
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    if (nw::kernel::resman().demand({nw::Resref{"tic01_j01_01"}, nw::ResourceType::mdl}).bytes.size() == 0) {
        GTEST_SKIP() << "DockerDemo desktop tile assets unavailable";
    }
    auto& runtime = nw::kernel::runtime();
    runtime.add_module_path(std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "tools/ui/scripts/toolset");
    auto& objects = nw::kernel::objects();
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto world = device.make_session();
    ASSERT_TRUE(world->load_area("start"));
    const auto* world_scene = world->scene();
    const auto world_root = world_scene->root_object;
    const auto world_selected = world->active_object();
    const auto world_camera = world->camera().get_view_matrix();
    const viewer::ViewerViewport viewport{0, 0, 256, 256};
    auto session = device.make_session();
    toolset::ItemPreviewState preview;
    for (const auto* resref : {"pl_aleu_shuriken", "nw_wswss001"}) {
        SCOPED_TRACE(resref);
        auto* item = std::string_view{resref} == "pl_aleu_shuriken"
            ? objects.load_file<nw::Item>("test_data/user/development/pl_aleu_shuriken.uti")
            : objects.load<nw::Item>(resref);
        ASSERT_NE(item, nullptr);
        toolset::ObjectDocument owner;
        ASSERT_TRUE(owner.adopt(item->handle()));
        nlohmann::json before, after;
        ASSERT_TRUE(nw::serialize(item, before, nw::SerializationProfile::instance));
        ASSERT_TRUE(toolset::refresh_item_preview(preview, item->handle(), nw::ObjectHandle{},
            toolset::object_mutation_state().epoch));
        EXPECT_FALSE(preview.armor);
        EXPECT_EQ(preview.preview_object(), item->handle());
        ASSERT_FALSE(preview.icon.empty()) << preview.diagnostic;
        ASSERT_TRUE(session->load_live_object(preview.preview_object(), "Item preview"));
        ASSERT_FALSE(session->scene()->static_models.empty());
        EXPECT_FALSE(session->scene()->owns_root_object);
        ASSERT_TRUE(session->fit_to_scene(viewport));
        const auto bounds = session->scene()->current_bounds();
        session->camera().set_orbit_view(bounds.center(), bounds.radius() * 2.5f, 135.0f, 20.0f);
        auto* commands = nw::gfx::begin_frame(gfx.context);
        ASSERT_NE(commands, nullptr);
        nw::gfx::cmd_begin_render(commands, {}, nw::gfx::RenderLoadOp::clear);
        nw::gfx::cmd_end_render(commands);
        session->tick(16);
        session->render(commands, viewport);
        const auto screenshot = std::string{"tmp/item-preview-"} + resref + ".png";
        ASSERT_TRUE(nw::gfx::capture_screenshot(gfx.context, commands, screenshot.c_str()));

        const auto camera_before = session->camera().get_view_matrix();
        session->camera().yaw(20.0f);
        session->camera().move_forward(4.0f, true);
        EXPECT_NE(session->camera().get_view_matrix(), camera_before);
        if (std::string_view{resref} == "nw_wswss001") {
            const auto model_names = session->scene()->load_report.model_names;
            ASSERT_EQ(model_names.size(), 3u);
            const auto edit = toolset::make_item_model_part_edits(runtime, item->handle(),
                std::array{int32_t{0}}, std::array{int32_t{0}});
            ASSERT_TRUE(edit);
            for (const auto direction : {toolset::ObjectEditDirection::forward, toolset::ObjectEditDirection::inverse}) {
                ASSERT_TRUE(toolset::apply_object_edits(runtime, *edit, direction).ok());
                const auto revision = preview.revision;
                ASSERT_TRUE(toolset::refresh_item_preview(preview, item->handle(), nw::ObjectHandle{},
                    toolset::object_mutation_state().epoch));
                EXPECT_GT(preview.revision, revision);
                ASSERT_TRUE(session->load_live_object(preview.preview_object(), "Updated item preview"));
                if (direction == toolset::ObjectEditDirection::forward) {
                    EXPECT_NE(session->scene()->load_report.model_names, model_names);
                } else {
                    EXPECT_EQ(session->scene()->load_report.model_names, model_names);
                }
                std::string failure;
                ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
            }
        }
        session->clear();
        preview = toolset::ItemPreviewState{};
        ASSERT_TRUE(objects.valid(item->handle()));
        ASSERT_TRUE(nw::serialize(item, after, nw::SerializationProfile::instance));
        EXPECT_EQ(after, before);
        EXPECT_EQ(world->scene(), world_scene);
        EXPECT_EQ(world->scene()->root_object, world_root);
        EXPECT_EQ(world->active_object(), world_selected);
        EXPECT_EQ(world->camera().get_view_matrix(), world_camera);
    }
}

TEST(RenderViewerPreparedDraws, PlacedArmorEditsRefreshBodyMaterialsAndSurviveEquipCycles)
{
    namespace viewer = nw::render::viewer;
    namespace toolset = nw::toolset;
    const auto install = nw::kernel::config().install_path();
    nw::kernel::services().shutdown();
    nw::kernel::config().set_paths(install, "tmp/item_preview_render_user");
    nw::kernel::services().start();
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    if (nw::kernel::resman().demand({nw::Resref{"tic01_j01_01"}, nw::ResourceType::mdl}).bytes.size() == 0) {
        GTEST_SKIP() << "DockerDemo desktop tile assets unavailable";
    }
    if (!resource_payloads_available(std::array{nw::Resource{"pmh0"sv, nw::ResourceType::mdl}})) {
        GTEST_SKIP() << "full desktop human body assets unavailable";
    }
    auto& runtime = nw::kernel::runtime();
    runtime.add_module_path(std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "tools/ui/scripts/toolset");
    auto& objects = nw::kernel::objects();
    auto* source = objects.load_file<nw::Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(source, nullptr);
    toolset::ObjectDocument source_owner;
    ASSERT_TRUE(source_owner.adopt(source->handle()));
    toolset::ItemPreviewState seed;
    ASSERT_TRUE(toolset::refresh_item_preview(seed, source->handle(), nw::ObjectHandle{}, 1));
    auto* actor = objects.get<nw::Creature>(seed.mannequin.object());
    ASSERT_NE(actor, nullptr) << seed.diagnostic;
    const auto* armor = nw::get_equipped_item(actor, nw::EquipIndex::chest);
    ASSERT_NE(armor, nullptr);
    const auto item = armor->handle();

    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto world = device.make_session();
    world->set_preview_scene_load_options({.area_object_editing = true});
    ASSERT_TRUE(world->load_area("start"));
    auto* area = objects.get<nw::Area>(world->scene()->root_object);
    ASSERT_NE(area, nullptr);
    area->creatures.push_back(actor);
    (void)seed.mannequin.release(); // The Area now owns this independent test creature.
    ASSERT_TRUE(objects.components().set_area(actor->handle(), area->handle().id));
    ASSERT_TRUE(world->synchronize_live_area(area->handle(), actor->handle()));
    const auto* scene = world->scene();
    const auto camera = world->camera().get_view_matrix();
    const auto body_models = [&] {
        return std::ranges::count_if(scene->static_area_model_info, [&](const auto& row) {
            return row.object == actor->handle();
        });
    };
    const auto torso_row = [&]() -> nw::ObjectVisualModel {
        const auto* visual = objects.components().find_visual(actor->handle());
        if (visual) {
            for (const auto& row : visual->models) {
                if (row.kind == nw::ObjectVisualModelKind::creature_model_part
                    && row.slot == static_cast<int32_t>(nw::EquipIndex::chest) && row.part == 18) { return row; }
            }
        }
        return {};
    };
    const auto before = torso_row();
    ASSERT_FALSE(before.model.empty());
    ASSERT_GT(body_models(), 1);
    const auto refresh = [&] {
        const auto owners = toolset::collect_placed_item_owners(area->handle());
        ASSERT_TRUE(owners.error.empty()) << owners.error;
        const auto equipped = std::ranges::find_if(owners.rows, [&](const auto& row) { return row.object == item; });
        ASSERT_NE(equipped, owners.rows.end());
        ASSERT_EQ(equipped->visual_object, actor->handle());
        ASSERT_TRUE(toolset::update_appearance_preview_rows(equipped->visual_object, true));
        ASSERT_TRUE(world->refresh_live_object_visual(equipped->visual_object));
        EXPECT_EQ(world->scene(), scene);
        EXPECT_EQ(world->active_object(), actor->handle());
        EXPECT_EQ(world->camera().get_view_matrix(), camera);
        EXPECT_GT(body_models(), 1);
        std::string failure;
        EXPECT_TRUE(render_viewer_frame(gfx.context, *world, {0, 0, 256, 256}, failure)) << failure;
    };
    const auto check_color = [&](int32_t expected) {
        const auto torso = torso_row();
        EXPECT_EQ(torso.plt_colors.data[nw::plt_layer_cloth1], expected);
        bool found = false;
        for (size_t index = 0; index < scene->static_models.size(); ++index) {
            if (scene->static_area_model_info[index].object != actor->handle()
                || scene->static_models[index]->name != torso.model.view()) { continue; }
            const auto* instance = scene->model_instances.get(scene->static_model_instance_handles[index]);
            ASSERT_NE(instance, nullptr);
            for (const auto handle : instance->material_override_handles) {
                const auto* material = scene->material_overrides.get(handle);
                if (material && material->material.plt_enabled) {
                    EXPECT_EQ(material->material.plt_colors1[0], static_cast<uint32_t>(expected));
                    found = true;
                }
            }
        }
        EXPECT_TRUE(found) << "Edited torso must have a rendered PLT material";
    };
    const int32_t color = before.plt_colors.data[nw::plt_layer_cloth1] == 14 ? 15 : 14;
    for (const int32_t part : {-1, 18}) {
        auto colors = toolset::make_item_color_edits(runtime, item, std::array{part}, std::array{0}, std::array{color});
        ASSERT_TRUE(colors);
        for (const auto direction : {toolset::ObjectEditDirection::forward, toolset::ObjectEditDirection::inverse}) {
            ASSERT_TRUE(toolset::apply_object_edits(runtime, *colors, direction).ok());
            refresh();
            check_color(direction == toolset::ObjectEditDirection::forward
                    ? color
                    : before.plt_colors.data[nw::plt_layer_cloth1]);
        }
    }
    auto models = toolset::make_item_model_part_edits(runtime, item, std::array{18}, std::array{1});
    ASSERT_TRUE(models);
    ASSERT_NE(models->patches.front().before, 1);
    for (const auto direction : {toolset::ObjectEditDirection::forward, toolset::ObjectEditDirection::inverse}) {
        ASSERT_TRUE(toolset::apply_object_edits(runtime, *models, direction).ok());
        refresh();
        EXPECT_EQ(torso_row().model_part, direction == toolset::ObjectEditDirection::forward ? 1 : models->patches.front().before);
    }
    for (int cycle = 0; cycle < 3; ++cycle) {
        auto edit = toolset::make_creature_inventory_unequip_edit(actor->handle(), nw::EquipIndex::chest);
        ASSERT_TRUE(edit);
        ASSERT_TRUE(toolset::apply_creature_inventory_edits(*edit, toolset::ObjectEditDirection::forward).ok());
        ASSERT_TRUE(world->refresh_live_object_visual(actor->handle()));
        EXPECT_GT(body_models(), 1);
        ASSERT_TRUE(toolset::apply_creature_inventory_edits(*edit, toolset::ObjectEditDirection::inverse).ok());
        refresh();
        check_color(before.plt_colors.data[nw::plt_layer_cloth1]);
    }
}

TEST(RenderViewerPreparedDraws, AreaTileGridSharesFlatEdgesAndPreservesHeightBreaks)
{
    nw::Tileset tileset;
    tileset.tile_height = 5.0f;
    nw::Area area;
    area.tileset = &tileset;
    area.width = 2;
    area.height = 1;
    area.tiles.resize(2);
    nw::render::AreaTileGridDebugGeometry geometry;

    ASSERT_TRUE(nw::render::build_area_tile_grid_debug_geometry(
        area, geometry));
    EXPECT_EQ(geometry.vertices.size(), 20u);
    EXPECT_EQ(geometry.indices.size(), 30u);
    EXPECT_EQ(geometry.vertices[0].position,
        (glm::vec3{0.0f, 0.0f, 0.14f}));
    EXPECT_EQ(geometry.vertices[0].opposite,
        (glm::vec3{20.0f, 0.0f, 0.14f}));
    EXPECT_EQ(geometry.vertices[0].extrusion,
        (glm::vec2{1.0f, 0.0f}));
    EXPECT_EQ(geometry.vertices[0].color,
        (glm::vec4{0.42f, 0.52f, 0.62f, 0.22f}));

    area.tiles[1].height = 1;
    ASSERT_TRUE(nw::render::build_area_tile_grid_debug_geometry(
        area, geometry));
    EXPECT_EQ(geometry.vertices.size(), 32u);
    EXPECT_EQ(geometry.indices.size(), 48u);

    area.tiles[0].id = nw::kAreaTileVoidId;
    ASSERT_TRUE(nw::render::build_area_tile_grid_debug_geometry(
        area, geometry));
    EXPECT_EQ(geometry.vertices.size(), 32u);
    EXPECT_EQ(geometry.indices.size(), 48u);
}

float max_abs_matrix_delta(const glm::mat4& lhs, const glm::mat4& rhs) noexcept
{
    float result = 0.0f;
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            result = std::max(result, std::abs(lhs[column][row] - rhs[column][row]));
        }
    }
    return result;
}

bool report_has_model_name(
    const nw::render::viewer::PreviewLoadReport& report,
    std::string_view name)
{
    return std::any_of(
        report.model_names.begin(),
        report.model_names.end(),
        [name](const std::string& model_name) {
            return nw::Resref{model_name} == nw::Resref{name};
        });
}

bool report_has_resource(
    const nw::render::viewer::PreviewLoadReport& report,
    nw::Resource resource)
{
    return std::any_of(
        report.resources.begin(),
        report.resources.end(),
        [resource](const nw::render::viewer::PreviewLoadResource& row) {
            return row.resource == resource;
        });
}

bool report_has_event_category(
    const nw::render::viewer::PreviewLoadReport& report,
    std::string_view category)
{
    return std::any_of(
        report.events.begin(),
        report.events.end(),
        [category](const nw::render::viewer::PreviewLoadEvent& event) {
            return event.category == category;
        });
}

std::vector<std::string> item_model_resrefs_for_test(nw::Item& item)
{
    std::vector<std::string> result;
    if (!item.instantiate()) {
        return result;
    }

    auto& rt = nw::kernel::runtime();
    nw::Vector<nw::smalls::Value> args;
    auto item_value = nw::smalls::Value::make_object(item.handle());
    item_value.type_id = rt.object_subtype_for_tag(item.handle().type);
    args.push_back(item_value);
    args.push_back(nw::smalls::Value::make_bool(false));

    auto update = rt.execute_script("nwn1.item", "update_standalone_visual", args);
    if (!update.ok() || update.value.type_id != rt.bool_type() || !update.value.data.bval) {
        return result;
    }

    const auto* visual = nw::kernel::objects().components().find_visual(item.handle());
    if (!visual) {
        return result;
    }

    result.reserve(visual->models.size());
    for (const auto& row : visual->models) {
        if (row.kind == nw::ObjectVisualModelKind::item_model && !row.model.empty()) {
            result.push_back(row.model.string());
        }
    }
    return result;
}

} // namespace

TEST(RenderViewerPreparedDraws, LoadReportIncludesStaticRenderModelNames)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    auto model = std::make_unique<nw::render::RenderModel>();
    model->name = "common_static_model";
    model->materials.resize(5);
    model->materials[0].albedo_index = 10u;
    model->materials[0].normal_index = 11u;
    model->materials[0].surface_index = 12u;
    model->materials[0].emissive_index = 13u;
    model->materials[1].alpha_mode = nw::render::MaterialMode::cutout;
    model->materials[1].albedo_uses_plt = true;
    model->materials[1].plt_enabled = true;
    model->materials[1].material_uses_fallback = true;
    model->materials[1].emissive = {1.0f, 0.0f, 0.0f};
    model->materials[1].double_sided = true;
    model->materials[1].roughness = 0.25f;
    model->materials[1].specular_strength = 0.2f;
    model->materials[1].normal_scale = 0.5f;
    model->materials[2].alpha_mode = nw::render::MaterialMode::transparent;
    model->materials[3].alpha_mode = nw::render::MaterialMode::water;
    model->materials[3].roughness = 0.9f;
    model->materials[3].specular_strength = 1.25f;
    model->materials[3].normal_scale = 1.5f;
    model->materials[4].alpha_mode = static_cast<nw::render::MaterialMode>(255);
    model->nodes.resize(2);
    model->sockets.resize(1);
    model->skins.resize(1);
    model->skeletons.resize(1);
    model->animations.resize(1);
    model->deformers.resize(1);
    model->particle_systems.resize(1);
    model->primitives.push_back(nw::render::Primitive{
        .vertex_count = 3,
        .index_count = 3,
        .casts_shadow = true,
    });
    model->primitives.push_back(nw::render::Primitive{
        .vertex_count = 4,
        .index_count = 6,
        .skin = 0,
        .deformer = 0,
        .skinned = true,
        .casts_shadow = false,
    });
    scene.add(std::move(model));

    scene.rebuild_load_report("common_static_model", "model");

    ASSERT_EQ(scene.load_report.model_names.size(), 1u);
    EXPECT_EQ(scene.load_report.model_names[0], "common_static_model");
    ASSERT_EQ(scene.load_report.materials.size(), 1u);
    const auto& materials = scene.load_report.materials[0];
    EXPECT_EQ(materials.owner, "common_static_model");
    EXPECT_EQ(materials.material_count, 5u);
    EXPECT_EQ(materials.fallback_material_count, 1u);
    EXPECT_EQ(materials.plt_albedo_count, 1u);
    EXPECT_EQ(materials.plt_enabled_count, 1u);
    EXPECT_EQ(materials.emissive_material_count, 1u);
    EXPECT_EQ(materials.double_sided_count, 1u);
    EXPECT_EQ(materials.opaque_count, 1u);
    EXPECT_EQ(materials.cutout_count, 1u);
    EXPECT_EQ(materials.transparent_count, 1u);
    EXPECT_EQ(materials.water_count, 1u);
    EXPECT_EQ(materials.unknown_alpha_mode_count, 1u);
    EXPECT_EQ(materials.albedo_bound_count, 1u);
    EXPECT_EQ(materials.normal_bound_count, 1u);
    EXPECT_EQ(materials.surface_bound_count, 1u);
    EXPECT_EQ(materials.emissive_bound_count, 1u);
    EXPECT_FLOAT_EQ(materials.roughness_min, 0.25f);
    EXPECT_FLOAT_EQ(materials.roughness_max, 0.9f);
    EXPECT_FLOAT_EQ(materials.specular_strength_min, 0.2f);
    EXPECT_FLOAT_EQ(materials.specular_strength_max, 1.25f);
    EXPECT_FLOAT_EQ(materials.normal_scale_min, 0.5f);
    EXPECT_FLOAT_EQ(materials.normal_scale_max, 1.5f);
    ASSERT_EQ(scene.load_report.geometries.size(), 1u);
    const auto& geometry = scene.load_report.geometries[0];
    EXPECT_EQ(geometry.owner, "common_static_model");
    EXPECT_EQ(geometry.primitive_count, 2u);
    EXPECT_EQ(geometry.static_primitive_count, 1u);
    EXPECT_EQ(geometry.skinned_primitive_count, 1u);
    EXPECT_EQ(geometry.deformed_primitive_count, 1u);
    EXPECT_EQ(geometry.shadow_caster_count, 1u);
    EXPECT_EQ(geometry.vertex_count, 7u);
    EXPECT_EQ(geometry.index_count, 9u);
    EXPECT_EQ(geometry.node_count, 2u);
    EXPECT_EQ(geometry.socket_count, 1u);
    EXPECT_EQ(geometry.skin_count, 1u);
    EXPECT_EQ(geometry.skeleton_count, 1u);
    EXPECT_EQ(geometry.animation_count, 1u);
    EXPECT_EQ(geometry.deformer_count, 1u);
    EXPECT_EQ(geometry.particle_system_count, 1u);
    EXPECT_EQ(scene.load_report.warning_count(), 0u);
    EXPECT_EQ(scene.load_report.error_count(), 0u);
}

TEST(RenderViewerPreparedDraws, StaticLoadReportIncludesNwnModelAssetMaterials)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path model_path{"test_data/user/development/test_mtr_material.mdl"};
    if (!std::filesystem::exists(model_path)) {
        GTEST_SKIP() << "development fixture unavailable: " << model_path.string();
    }

    const auto report = viewer::build_preview_load_report(model_path.string());

    ASSERT_EQ(report.materials.size(), 1u);
    const auto& materials = report.materials[0];
    EXPECT_FALSE(materials.owner.empty());
    EXPECT_GT(materials.material_count, 0u);
    EXPECT_EQ(materials.opaque_count + materials.cutout_count + materials.transparent_count + materials.water_count
            + materials.unknown_alpha_mode_count,
        materials.material_count);
    ASSERT_EQ(report.geometries.size(), 1u);
    const auto& geometry = report.geometries[0];
    EXPECT_FALSE(geometry.owner.empty());
    EXPECT_EQ(geometry.primitive_count, 1u);
    EXPECT_EQ(geometry.static_primitive_count, 1u);
    EXPECT_EQ(geometry.skinned_primitive_count, 0u);
    EXPECT_EQ(geometry.vertex_count, 3u);
    EXPECT_EQ(geometry.index_count, 3u);
    EXPECT_EQ(geometry.normal_repair_count, 0u);
    EXPECT_EQ(geometry.tangent_repair_count, 0u);
}

TEST(RenderViewerPreparedDraws, ResourceLoadReportsReuseSourcesWithoutLeavingNamePins)
{
    auto& cache = nw::kernel::models();
    const auto source = cache.acquire("c_satyr");
    ASSERT_TRUE(source);
    const auto count_pins = [&] {
        uint64_t pins = 0;
        for (const auto& [name, payload] : cache.map_) {
            pins += payload.refcount_;
        }
        return pins;
    };
    const auto before = count_pins();
    for (size_t i = 0; i < 3; ++i) {
        const auto report = nw::render::viewer::build_preview_load_report("c_satyr");
        EXPECT_FALSE(report.geometries.empty());
        EXPECT_EQ(cache.map_.at("c_satyr").original_.get(), source.get());
        EXPECT_EQ(count_pins(), before);
    }
}

TEST(RenderViewerPreparedDraws, StaticLoadReportCountsNwnGeometryRepairs)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path model_path{"test_data/user/development/test_invalid_vertex_frame.mdl"};
    if (!std::filesystem::exists(model_path)) {
        GTEST_SKIP() << "development fixture unavailable: " << model_path.string();
    }

    const auto report = viewer::build_preview_load_report(model_path.string());

    ASSERT_EQ(report.geometries.size(), 1u);
    const auto& geometry = report.geometries[0];
    EXPECT_EQ(geometry.primitive_count, 1u);
    EXPECT_EQ(geometry.static_primitive_count, 1u);
    EXPECT_EQ(geometry.normal_repair_count, 1u);
    EXPECT_EQ(geometry.tangent_repair_count, 1u);
}

TEST(RenderViewerPreparedDraws, LoadReportCountsRenderModelMaterialOverrides)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    auto model = std::make_unique<nw::render::RenderModel>();
    model->name = "common_plt_model";
    model->materials.resize(1);
    model->materials[0].albedo_uses_plt = true;
    scene.add(std::move(model));

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    auto override_material = scene.static_models[0]->materials[0];
    override_material.plt_enabled = true;
    override_material.albedo_index = 21u;
    instance->material_override_handles.resize(1);
    instance->material_override_handles[0] = scene.material_overrides.create(nw::render::ModelMaterialOverride{
        .material = override_material,
    });

    scene.rebuild_load_report("common_plt_model", "model");

    ASSERT_EQ(scene.load_report.materials.size(), 1u);
    EXPECT_EQ(scene.load_report.materials[0].plt_albedo_count, 1u);
    EXPECT_EQ(scene.load_report.materials[0].plt_enabled_count, 1u);
    EXPECT_EQ(scene.load_report.materials[0].albedo_bound_count, 1u);
}

TEST(RenderViewerPreparedDraws, StaticLoadReportCountsNwnPltAlbedoMaterials)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path model_path{"test_data/user/development/test_plt_material.mdl"};
    if (!std::filesystem::exists(model_path)) {
        GTEST_SKIP() << "development fixture unavailable: " << model_path.string();
    }

    const auto report = viewer::build_preview_load_report(model_path.string());

    ASSERT_EQ(report.materials.size(), 1u);
    EXPECT_EQ(report.materials[0].material_count, 1u);
    EXPECT_EQ(report.materials[0].albedo_source_count, 1u);
    EXPECT_EQ(report.materials[0].plt_albedo_count, 1u);
    EXPECT_EQ(report.materials[0].plt_enabled_count, 0u);
    EXPECT_EQ(report.materials[0].albedo_bound_count, 0u);
}

TEST(RenderViewerPreparedDraws, DynamicCreatureLoadReportUsesHumanoidResolverRows)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path creature_path{"test_data/user/development/drorry.utc"};
    if (!std::filesystem::exists(creature_path)) {
        GTEST_SKIP() << "development fixture unavailable: " << creature_path.string();
    }

    const auto report = viewer::build_preview_load_report(creature_path.string());

    EXPECT_EQ(report.kind, "dynamic_creature");
    EXPECT_TRUE(report_has_resource(report, {"pma0"sv, nw::ResourceType::mdl}));
    EXPECT_TRUE(report_has_resource(report, {"pma0_chest001"sv, nw::ResourceType::mdl}));
    EXPECT_TRUE(report_has_resource(report, {"pma0_head001"sv, nw::ResourceType::mdl}));
}

TEST(RenderViewerPreparedDraws, ItemLoadReportUsesVisualRows)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path item_path{"test_data/user/development/wduersc004.uti"};
    if (!std::filesystem::exists(item_path)) {
        GTEST_SKIP() << "development fixture unavailable: " << item_path.string();
    }

    const auto report = viewer::build_preview_load_report(item_path.string());

    EXPECT_EQ(report.kind, "item");
    EXPECT_TRUE(report_has_resource(report, {"wswsc_b_044"sv, nw::ResourceType::mdl}));
    EXPECT_TRUE(report_has_resource(report, {"wswsc_m_054"sv, nw::ResourceType::mdl}));
    EXPECT_TRUE(report_has_resource(report, {"wswsc_t_044"sv, nw::ResourceType::mdl}));
}

TEST(RenderViewerPreparedDraws, FileItemPaletteEditsRetainModelsAndOwnership)
{
    namespace viewer = nw::render::viewer;
    namespace toolset = nw::toolset;
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto session = device.make_session();
    ASSERT_TRUE(session->load_object_file("test_data/user/development/cloth028.uti"));
    auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_TRUE(scene->owns_root_object);
    const auto item = scene->root_object;
    auto& objects = nw::kernel::objects();
    nlohmann::json original;
    ASSERT_TRUE(nw::serialize(objects.get<nw::Item>(item), original, nw::SerializationProfile::instance));
    const viewer::ViewerViewport viewport{0, 0, 256, 256};
    ASSERT_TRUE(session->fit_to_scene(viewport));
    session->camera().yaw(20.0f);
    const auto camera = session->camera().get_view_matrix();
    const auto models = scene->static_models;
    const auto instances = scene->static_model_instance_handles;
    ASSERT_FALSE(models.empty());
    RecordProperty("file_item_models", models.size());
    RecordProperty("file_item_visual_rows", scene->palette_visual.models.size());

    // The desktop adopts the loaded Item while retaining its original scene.
    // Exercise colors both before and after that ownership transfer.
    toolset::ObjectDocument owner;
    for (const int32_t part : {-1, 18}) {
        if (part == 18) {
            ASSERT_TRUE(owner.adopt(item));
            scene->owns_root_object = false;
        }
        const auto edit = toolset::make_item_color_edits(nw::kernel::runtime(), item,
            std::array{part}, std::array{0}, std::array{14});
        ASSERT_TRUE(edit);
        ASSERT_FALSE(edit->patches.empty());
        for (const auto direction : {toolset::ObjectEditDirection::forward, toolset::ObjectEditDirection::inverse}) {
            ASSERT_TRUE(toolset::apply_object_edits(nw::kernel::runtime(), *edit, direction).ok());
            const auto result = session->refresh_live_object_visuals(std::array{item});
            ASSERT_TRUE(result.ok()) << result.diagnostic;
            EXPECT_EQ(result.object_count, 1u);
            EXPECT_EQ(result.removed_model_count, 0u);
            EXPECT_EQ(result.added_model_count, 0u);
            EXPECT_EQ(session->scene(), scene);
            EXPECT_EQ(session->active_object(), item);
            EXPECT_EQ(scene->static_models, models);
            EXPECT_EQ(scene->static_model_instance_handles, instances);
            EXPECT_EQ(session->camera().get_view_matrix(), camera);
            EXPECT_EQ(scene->owns_root_object, part == -1);
            std::string failure;
            ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
        }
        nlohmann::json restored;
        ASSERT_TRUE(nw::serialize(objects.get<nw::Item>(item), restored, nw::SerializationProfile::instance));
        EXPECT_EQ(restored, original);
    }
    session.reset();
    EXPECT_TRUE(objects.valid(item));
    owner.reset();
    EXPECT_FALSE(objects.valid(item));
}

TEST(RenderViewerPreparedDraws, StandaloneItemVisualEditRefreshesInPlace)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path item_path{
        "test_data/user/development/wduersc004.uti"};
    if (!std::filesystem::exists(item_path)) {
        GTEST_SKIP() << "development fixture unavailable: "
                     << item_path.string();
    }

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }
    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(
            viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(item_path));
    auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    const nw::ObjectHandle item = session->active_object();
    ASSERT_EQ(item.type, nw::ObjectType::item);
    ASSERT_EQ(scene->root_object, item);

    const auto* visuals
        = nw::kernel::objects().components().find_item_visuals(item);
    ASSERT_NE(visuals, nullptr);
    std::optional<nw::toolset::ObjectEditBatch> edit;
    int32_t edited_part = -1;
    int32_t edited_value = -1;
    for (size_t part = 0;
        part < nw::ObjectItemVisualState::model_part_count && !edit;
        ++part) {
        const int32_t current = visuals->model_parts[part];
        for (int32_t value = 0; value < 256; ++value) {
            if (value == current) {
                continue;
            }
            const std::array parts{static_cast<int32_t>(part)};
            const std::array values{value};
            auto candidate = nw::toolset::make_item_model_part_edits(
                nw::kernel::runtime(), item, parts, values);
            if (candidate) {
                edited_part = parts.front();
                edited_value = value;
                edit = std::move(candidate);
                break;
            }
        }
    }
    ASSERT_TRUE(edit) << "fixture exposes no alternate Item model";

    ASSERT_FALSE(scene->static_models.empty());
    const std::vector<std::string> model_names_before
        = scene->load_report.model_names;
    const auto* root_before = scene->static_model_instance(0);
    ASSERT_NE(root_before, nullptr);
    const glm::mat4 root_transform_before = root_before->root_transform;
    constexpr viewer::ViewerViewport viewport{
        .x = 0,
        .y = 0,
        .width = 256,
        .height = 256,
    };
    ASSERT_TRUE(session->fit_to_scene(viewport));
    session->camera().pan(24.0f, 12.0f);
    const glm::mat4 camera_before
        = session->camera().get_view_matrix();

    const auto applied = nw::toolset::apply_object_edits(
        nw::kernel::runtime(), *edit,
        nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(applied.ok()) << applied.diagnostic;
    ASSERT_EQ(nw::kernel::objects().components().find_item_visuals(item)->model_parts[static_cast<size_t>(edited_part)],
        edited_value);

    ASSERT_TRUE(session->refresh_live_object_visual(item));
    EXPECT_EQ(session->scene(), scene);
    EXPECT_EQ(session->active_object(), item);
    EXPECT_LT(max_abs_matrix_delta(
                  session->camera().get_view_matrix(), camera_before),
        1.0e-5f);
    ASSERT_FALSE(scene->static_models.empty());
    EXPECT_NE(scene->load_report.model_names, model_names_before);
    const auto* root_after = scene->static_model_instance(0);
    ASSERT_NE(root_after, nullptr);
    EXPECT_LT(max_abs_matrix_delta(
                  root_after->root_transform, root_transform_before),
        1.0e-5f);

    // A geometry rebuild must leave the next palette batch eligible, including
    // after undo; otherwise every later color edit falls back to reconstruction.
    const auto rebuilt_instances = scene->static_model_instance_handles;
    ASSERT_TRUE(session->refresh_live_object_palettes());
    EXPECT_EQ(scene->static_model_instance_handles, rebuilt_instances);
    ASSERT_TRUE(nw::toolset::apply_object_edits(nw::kernel::runtime(), *edit,
        nw::toolset::ObjectEditDirection::inverse)
            .ok());
    ASSERT_TRUE(session->refresh_live_object_visual(item));
    EXPECT_EQ(scene->load_report.model_names, model_names_before);
    const auto restored_instances = scene->static_model_instance_handles;
    ASSERT_TRUE(session->refresh_live_object_palettes());
    EXPECT_EQ(scene->static_model_instance_handles, restored_instances);

    std::string failure;
    ASSERT_TRUE(render_viewer_frame(
        gfx.context, *session, viewport, failure))
        << failure;
}

TEST(RenderViewerPreparedDraws, PlaceableLoadReportUsesVisualComponentRows)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path path{"test_data/user/development/arrowcorpse001.utp"};
    const auto visual = viewer::load_placeable_visual_from_file(path);
    ASSERT_TRUE(visual.loaded) << visual.error;
    EXPECT_EQ(visual.visual.hold_animation, nw::Resref{"default"sv});

    const auto report = viewer::build_preview_load_report(path.string());

    EXPECT_EQ(report.kind, "Placeable");
    EXPECT_TRUE(report_has_resource(report, {"plc_o01"sv, nw::ResourceType::mdl}));
}

TEST(RenderViewerPreparedDraws, StandalonePlaceablePreviewIgnoresPersistedGameplayAnimationState)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path path{"test_data/user/development/placeable_deactivated.utp.json"};
    const auto visual = viewer::load_placeable_visual_from_file(path);

    ASSERT_TRUE(visual.loaded) << visual.error;
    EXPECT_EQ(visual.visual.hold_animation, nw::Resref{"default"sv});
}

TEST(RenderViewerPreparedDraws, StandalonePlaceablePreviewPublishesLivePlaceable)
{
    namespace viewer = nw::render::viewer;

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(
        "test_data/user/development/arrowcorpse001.utp"sv));

    const auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    const auto active_object = session->active_object();
    EXPECT_EQ(active_object, scene->root_object);
    EXPECT_EQ(active_object, scene->active_object);
    EXPECT_EQ(active_object.type, nw::ObjectType::placeable);
    EXPECT_TRUE(nw::kernel::objects().valid(active_object));
    EXPECT_NE(nw::kernel::objects().get<nw::Placeable>(active_object), nullptr);

    auto& runtime = nw::kernel::runtime();
    runtime.add_module_path(std::filesystem::path{"stdlib/toolset"});
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);
    nw::toolset::ObjectDetailsSnapshot details;
    nw::toolset::build_object_details(runtime, active_object, details);
    EXPECT_EQ(details.status, nw::toolset::ObjectDetailsStatus::ready)
        << details.diagnostic;
    EXPECT_FALSE(details.rows.empty());

    session.reset();
    EXPECT_FALSE(nw::kernel::objects().valid(active_object));
}

TEST(RenderViewerPreparedDraws, DoorLoadReportUsesSmallsResolverRows)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path path{"test_data/user/development/door_ttr_002.utd"};
    const auto resolved = viewer::resolve_door_model_from_file(path);
    ASSERT_TRUE(resolved.valid) << resolved.error;
    const auto report = viewer::build_preview_load_report(path.string());

    EXPECT_EQ(report.kind, "Door");
    EXPECT_TRUE(report_has_resource(report, {resolved.model, nw::ResourceType::mdl}));
}

TEST(RenderViewerPreparedDraws, StandaloneDoorPreviewPublishesLiveDoor)
{
    namespace viewer = nw::render::viewer;

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    struct GenericDoorCandidate {
        int32_t row = 0;
        nw::Resref model;
    };

    auto* genericdoors = nw::kernel::twodas().get("genericdoors"sv);
    ASSERT_NE(genericdoors, nullptr);

    std::vector<GenericDoorCandidate> candidates;
    candidates.reserve(2);
    for (size_t row = 0; row < genericdoors->rows() && candidates.size() < 2; ++row) {
        std::string model_name;
        if (!genericdoors->get_to(row, "ModelName", model_name, false)) { continue; }
        const nw::Resref candidate{model_name};
        if (candidate.empty()
            || !nw::kernel::resman().contains(
                {candidate, nw::ResourceType::mdl})) {
            continue;
        }
        if (std::any_of(candidates.begin(), candidates.end(),
                [candidate](const GenericDoorCandidate& existing) {
                    return existing.model == candidate;
                })) {
            continue;
        }

        auto probe = device.make_session();
        if (!probe || !probe->load_model(candidate.view())) { continue; }
        candidates.push_back({static_cast<int32_t>(row), candidate});
    }
    ASSERT_EQ(candidates.size(), 2u)
        << "dedicated-server data has fewer than two renderable Generic Doors";

    const std::filesystem::path source_path{
        "test_data/user/development/door_ttr_002.utd"};
    auto* source_door = nw::kernel::objects().load_file<nw::Door>(source_path);
    ASSERT_NE(source_door, nullptr);

    auto& runtime = nw::kernel::runtime();
    const auto source_appearance = nw::toolset::door_appearance(
        runtime, source_door->handle());
    ASSERT_TRUE(source_appearance);
    const size_t initial_candidate = source_appearance->appearance == 0
            && source_appearance->generic_type == candidates[0].row
        ? 1u
        : 0u;
    const size_t alternate_candidate = initial_candidate == 0u ? 1u : 0u;
    auto initial_edit = nw::toolset::make_door_appearance_edit(
        runtime, source_door->handle(), 0, candidates[initial_candidate].row);
    ASSERT_TRUE(initial_edit);
    const auto initial_applied = nw::toolset::apply_object_appearance_edit(
        runtime, *initial_edit, nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(initial_applied.ok()) << initial_applied.diagnostic;

    std::filesystem::create_directories("tmp");
    const std::filesystem::path path{
        "tmp/standalone_generic_door.utd.json"};
    ASSERT_TRUE(source_door->save(path, "json"));
    nw::kernel::objects().destroy(source_door->handle());

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(path));

    const auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    const auto active_object = session->active_object();
    EXPECT_EQ(active_object, scene->root_object);
    EXPECT_EQ(active_object, scene->active_object);
    EXPECT_EQ(active_object.type, nw::ObjectType::door);
    EXPECT_TRUE(nw::kernel::objects().valid(active_object));
    EXPECT_NE(nw::kernel::objects().get<nw::Door>(active_object), nullptr);

    const size_t initial_light_count = scene->local_lights.size();
    ASSERT_TRUE(session->rebuild_live_object(active_object));
    scene = session->scene();
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(scene->local_lights.size(), initial_light_count);

    const auto before = nw::toolset::door_appearance(runtime, active_object);
    ASSERT_TRUE(before);
    EXPECT_EQ(before->appearance, 0);
    EXPECT_EQ(before->generic_type, candidates[initial_candidate].row);
    EXPECT_TRUE(report_has_model_name(
        scene->load_report, candidates[initial_candidate].model.view()));

    auto edit = nw::toolset::make_door_appearance_edit(
        runtime, active_object, 0, candidates[alternate_candidate].row);
    ASSERT_TRUE(edit);
    const auto applied = nw::toolset::apply_object_appearance_edit(
        runtime, *edit, nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(applied.ok()) << applied.diagnostic;
    ASSERT_TRUE(session->rebuild_live_object(active_object));
    scene = session->scene();
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(session->active_object(), active_object);
    EXPECT_TRUE(report_has_model_name(
        scene->load_report, candidates[alternate_candidate].model.view()));

    session.reset();
    EXPECT_FALSE(nw::kernel::objects().valid(active_object));
}

TEST(RenderViewerPreparedDraws, DynamicCreatureLoadReportUsesVisualAttachmentRows)
{
    namespace viewer = nw::render::viewer;

    auto* wingmodel = nw::kernel::twodas().get("wingmodel"sv);
    std::string wing_model;
    if (!wingmodel || !wingmodel->get_to(1u, "MODEL", wing_model) || wing_model.empty()) {
        GTEST_SKIP() << "wingmodel row 1 unavailable";
    }
    const nw::Resource wing_resource{std::string_view{wing_model}, nw::ResourceType::mdl};
    const std::array wing_resources{wing_resource};
    ASSERT_TRUE(resource_payloads_available(wing_resources));

    const std::filesystem::path creature_fixture{"test_data/user/development/nw_chicken.utc"};
    if (!std::filesystem::exists(creature_fixture)) {
        GTEST_SKIP() << "development fixture unavailable: " << creature_fixture.string();
    }

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(creature_fixture.string());
    if (!creature) {
        GTEST_SKIP() << "development fixture failed to load: " << creature_fixture.string();
    }

    std::filesystem::create_directories("tmp");
    const std::filesystem::path no_wing_path{"tmp/load_report_no_wing_creature.utc.json"};
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "wings", 0));
    ASSERT_TRUE(creature->save(no_wing_path, "json"));

    const std::filesystem::path wing_path{"tmp/load_report_wing_creature.utc.json"};
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "wings", 1));
    ASSERT_TRUE(creature->save(wing_path, "json"));
    nw::kernel::objects().destroy(creature->handle());

    const auto no_wing_report = viewer::build_preview_load_report(no_wing_path.string());
    const auto wing_report = viewer::build_preview_load_report(wing_path.string());

    EXPECT_EQ(no_wing_report.kind, "dynamic_creature");
    EXPECT_EQ(wing_report.kind, "dynamic_creature");
    EXPECT_FALSE(report_has_resource(no_wing_report, wing_resource));
    EXPECT_TRUE(report_has_resource(wing_report, wing_resource));
}

TEST(RenderViewerPreparedDraws, DynamicCreatureLoadReportCountsWingRowPolicy)
{
    namespace viewer = nw::render::viewer;

    auto* wingmodel = nw::kernel::twodas().get("wingmodel"sv);
    std::string wing_model;
    if (!wingmodel || !wingmodel->get_to(1u, "MODEL", wing_model) || wing_model.empty()) {
        GTEST_SKIP() << "wingmodel row 1 unavailable";
    }
    const nw::Resource wing_resource{std::string_view{wing_model}, nw::ResourceType::mdl};
    const std::array wing_resources{wing_resource};
    ASSERT_TRUE(resource_payloads_available(wing_resources));

    const auto policy = viewer::resolve_nwn_wing_attachment_visual_policy(nw::Appearance::invalid(), 1u);
    ASSERT_TRUE(policy.strip_non_render_meshes);
    EXPECT_EQ(policy.reason, viewer::NwnWingAttachmentVisualPolicyReason::strip_non_render_meshes);

    const std::filesystem::path creature_fixture{"test_data/user/development/drorry.utc"};
    if (!std::filesystem::exists(creature_fixture)) {
        GTEST_SKIP() << "development fixture unavailable: " << creature_fixture.string();
    }

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(creature_fixture.string());
    if (!creature) {
        GTEST_SKIP() << "development fixture failed to load: " << creature_fixture.string();
    }
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "wings", 1));

    std::filesystem::create_directories("tmp");
    const std::filesystem::path wing_path{"tmp/load_report_wing_policy_creature.utc.json"};
    ASSERT_TRUE(creature->save(wing_path, "json"));
    nw::kernel::objects().destroy(creature->handle());

    const auto report = viewer::build_preview_load_report(wing_path.string());

    EXPECT_EQ(report.kind, "dynamic_creature");
    EXPECT_TRUE(report_has_event_category(report, "nwn_wing_attachment_policy"));
}

TEST(RenderViewerPreparedDraws, DynamicCreatureLoadReportCountsSkinnedMindflayerAsset)
{
    namespace viewer = nw::render::viewer;

    auto* appearance = nw::kernel::rules().appearances.get(nw::Appearance::make(413));
    if (!appearance || appearance->model_type == nw::AppearanceModelType::parts || appearance->model.empty()) {
        GTEST_SKIP() << "single-model mindflayer appearance unavailable";
    }
    const std::array model_resources{
        nw::Resource{appearance->model, nw::ResourceType::mdl},
    };
    ASSERT_TRUE(resource_payloads_available(model_resources));

    const std::filesystem::path creature_fixture{"test_data/user/development/nw_chicken.utc"};
    if (!std::filesystem::exists(creature_fixture)) {
        GTEST_SKIP() << "development fixture unavailable: " << creature_fixture.string();
    }

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(creature_fixture.string());
    if (!creature) {
        GTEST_SKIP() << "development fixture failed to load: " << creature_fixture.string();
    }
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "appearance", *nw::Appearance::make(413)));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "wings", 0));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "tail", 0));
    for (auto& equip : creature->equipment.equips) {
        equip = nw::Resref{};
    }

    std::filesystem::create_directories("tmp");
    const std::filesystem::path creature_path{"tmp/load_report_mindflayer_creature.utc.json"};
    ASSERT_TRUE(creature->save(creature_path, "json"));
    nw::kernel::objects().destroy(creature->handle());

    const auto report = viewer::build_preview_load_report(creature_path.string(), "cpause1");

    EXPECT_EQ(report.kind, "dynamic_creature");
    EXPECT_TRUE(report_has_model_name(report, appearance->model.view()));
    const auto geometry = std::find_if(
        report.geometries.begin(),
        report.geometries.end(),
        [&](const viewer::PreviewLoadGeometryReport& row) {
            return row.owner == appearance->model.view();
        });
    ASSERT_NE(geometry, report.geometries.end());
    EXPECT_GT(geometry->skinned_primitive_count, 0u);
    EXPECT_GT(geometry->skin_count, 0u);
    EXPECT_GT(geometry->skeleton_count, 0u);
    EXPECT_GT(geometry->animation_count, 0u);
    EXPECT_GT(geometry->particle_system_count, 0u);
}

TEST(RenderViewerPreparedDraws, PreviewSceneLoadOptionsHaveExplicitDefaults)
{
    namespace viewer = nw::render::viewer;

    const viewer::PreviewSceneLoadOptions options{};

    EXPECT_EQ(options.visual_render_mode, nw::ObjectVisualRenderMode::toolset);
    EXPECT_FALSE(options.area_object_editing);
}

TEST(RenderViewerPreparedDraws, PreviewSceneDestroysOwnedRootObject)
{
    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    const auto handle = creature->handle();

    {
        nw::render::viewer::PreviewScene scene;
        scene.root_object = handle;
        scene.active_object = handle;
        EXPECT_TRUE(nw::kernel::objects().valid(handle));
    }

    EXPECT_FALSE(nw::kernel::objects().valid(handle));
}

TEST(RenderViewerPreparedDraws, NonVisualDataBlueprintPreviewsPublishOwnedLiveObjects)
{
    namespace viewer = nw::render::viewer;

    struct BlueprintCase {
        std::string_view path;
        nw::ObjectType type = nw::ObjectType::invalid;
    };

    constexpr std::array cases{
        BlueprintCase{"test_data/user/development/blue_bell.uts"sv,
            nw::ObjectType::sound},
        BlueprintCase{"test_data/user/development/pl_spray_sewage.utt"sv,
            nw::ObjectType::trigger},
    };

    viewer::PreviewRenderResources resources{nullptr};
    for (const auto& blueprint : cases) {
        SCOPED_TRACE(blueprint.path);

        auto scene = viewer::load_preview_scene(resources, blueprint.path);
        ASSERT_NE(scene, nullptr);
        EXPECT_TRUE(scene->static_models.empty());
        EXPECT_EQ(scene->root_object, scene->active_object);
        EXPECT_EQ(scene->root_object.type, blueprint.type);
        EXPECT_TRUE(nw::kernel::objects().valid(scene->root_object));

        const auto handle = scene->root_object;
        scene.reset();
        EXPECT_FALSE(nw::kernel::objects().valid(handle));
    }
}

TEST(RenderViewerPreparedDraws, LiveObjectPreviewIgnoresWorldPlacement)
{
    namespace viewer = nw::render::viewer;
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(viewer::ViewerDeviceOptions{.shader_roots = viewer_shader_roots()}));
    auto& resources = *device.preview_resources();

    constexpr std::string_view path = "nw_chicken.utc";
    auto* creature = nw::kernel::objects().load<nw::Creature>(
        nw::Resref{"nw_chicken"sv});
    ASSERT_NE(creature, nullptr);
    nw::toolset::ObjectDocument owner;
    ASSERT_TRUE(owner.adopt(creature->handle()));

    auto& components = nw::kernel::objects().components();
    ASSERT_TRUE(components.set_position(creature->handle(), {11.0f, 12.0f, 13.0f}));
    ASSERT_TRUE(components.set_orientation(creature->handle(), {1.0f, 0.0f, 0.0f}));
    ASSERT_TRUE(components.set_scale(creature->handle(), {2.0f, 3.0f, 4.0f}));
    auto live_scene = viewer::build_live_object_scene(
        resources, creature->handle(), path, {});
    ASSERT_NE(live_scene, nullptr);
    const auto* live_instance = live_scene->static_model_instance(0);
    ASSERT_NE(live_instance, nullptr);
    const glm::mat4 neutral_placement{1.0f};
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            EXPECT_FLOAT_EQ(live_instance->root_transform[column][row],
                neutral_placement[column][row]);
        }
    }
}

TEST(RenderViewerPreparedDraws, SoundToolsetMarkersFollowPlacementFlags)
{
    namespace viewer = nw::render::viewer;
    ASSERT_NE(nw::kernel::load_module(
                  "test_data/user/modules/DockerDemo.mod", false),
        nullptr);
    const std::array marker_models{
        nw::Resource{"gi_sound_area"sv, nw::ResourceType::mdl},
        nw::Resource{"gi_sound_pos"sv, nw::ResourceType::mdl},
        nw::Resource{"gi_sound_rndm"sv, nw::ResourceType::mdl},
    };
    if (!resource_payloads_available(marker_models)) {
        GTEST_SKIP() << "Aurora sound marker models unavailable";
    }
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(
        viewer::ViewerDeviceOptions{.shader_roots = viewer_shader_roots()}));
    auto& resources = *device.preview_resources();

    struct Case {
        bool positional;
        bool random_position;
        std::string_view model;
        glm::vec4 accent_color;
        bool has_dotted_geometry;
    };
    constexpr std::array cases{
        Case{false, false, "gi_sound_area", {1.0f, 0.0f, 0.0f, 1.0f}, false},
        Case{true, false, "gi_sound_pos", {1.0f, 0.0f, 0.0f, 1.0f}, true},
        Case{true, true, "gi_sound_rndm", {1.0f, 1.0f, 1.0f, 1.0f}, true},
    };
    for (const auto& expected : cases) {
        auto* sound = make_toolset_sound(
            expected.positional, expected.random_position);
        ASSERT_NE(sound, nullptr);
        auto scene = viewer::build_live_object_scene(
            resources, sound->handle(), "sound marker test", {});
        ASSERT_NE(scene, nullptr);
        ASSERT_EQ(scene->static_models.size(), 1u);
        EXPECT_EQ(scene->static_models[0]->name, expected.model);
        EXPECT_EQ(!scene->sound_debug_dot_instances.empty(),
            expected.has_dotted_geometry);
        const auto* instance = scene->static_model_instance(0);
        ASSERT_NE(instance, nullptr);
        EXPECT_TRUE(instance->material_override_handles.empty());
        const auto has_color = [&scene](const glm::vec4& color) {
            return std::any_of(scene->static_models[0]->materials.begin(),
                scene->static_models[0]->materials.end(),
                [&color](const auto& material) {
                    return glm::length(material.albedo - color) < 1.0e-5f;
                });
        };
        EXPECT_TRUE(has_color({0.0f, 0.0f, 0.0f, 1.0f}));
        EXPECT_TRUE(has_color(expected.accent_color));
        EXPECT_FLOAT_EQ(instance->root_transform[0][0], 0.25f);
        EXPECT_FLOAT_EQ(instance->root_transform[1][1], 0.25f);
        EXPECT_FLOAT_EQ(instance->root_transform[2][2], 0.25f);
        scene.reset();
        nw::kernel::objects().destroy(sound->handle());
    }
}

TEST(RenderViewerPreparedDraws, StoreBlueprintUsesAuroraToolsetMarker)
{
    namespace viewer = nw::render::viewer;
    const std::array marker_models{
        nw::Resource{"gi_store"sv, nw::ResourceType::mdl},
    };
    if (!resource_payloads_available(marker_models)) {
        GTEST_SKIP() << "Aurora store marker model unavailable";
    }
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(
        viewer::ViewerDeviceOptions{.shader_roots = viewer_shader_roots()}));
    auto& resources = *device.preview_resources();

    auto scene = viewer::load_preview_scene(
        resources, "test_data/user/development/storethief002.utm");
    ASSERT_NE(scene, nullptr);
    ASSERT_EQ(scene->static_models.size(), 1u);
    EXPECT_EQ(scene->static_models[0]->name, "gi_store");
    EXPECT_EQ(scene->root_object.type, nw::ObjectType::store);
    EXPECT_EQ(scene->root_object, scene->active_object);
}

TEST(RenderViewerPreparedDraws, AreaViewportRaysProjectOntoGeneratedNavigation)
{
    namespace viewer = nw::render::viewer;
    auto* module = nw::kernel::load_module(
        "test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(module, nullptr);

    TestGfxRuntime gfx;
    if (!gfx.initialize()) GTEST_SKIP() << "headless graphics context unavailable";
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(
        viewer::ViewerDeviceOptions{.shader_roots = viewer_shader_roots()}));
    auto render_session = device.make_session();
    ASSERT_TRUE(render_session);
    auto* area = module->get_area(0);
    ASSERT_NE(area, nullptr);
    ASSERT_TRUE(render_session->load_area("test_area"));

    nw::toolset::ToolsetPreviewSession preview;
    const nw::toolset::PreviewSessionStartInput start{
        .area = area->handle(),
        .actor = {nw::Resref{"pl_agent_001"}, nw::ResourceType::utc},
        .spawn_position = module->entry_position,
        .camera = {.focus = module->entry_position},
    };
    const auto started = nw::toolset::start_toolset_preview(preview, start);
    ASSERT_TRUE(started.ok()) << started.diagnostic;
    ASSERT_EQ(nw::toolset::set_toolset_preview_navigation_debug(preview, true),
        nw::toolset::PreviewStatus::ok);
    const auto debug = nw::toolset::toolset_preview_navigation_debug(preview);

    const viewer::ViewerViewport viewport{0, 0, 800, 600};
    render_session->update_viewport(viewport);
    const auto& camera = preview.camera();
    render_session->camera().set_orbit_view(camera.focus, camera.distance,
        glm::degrees(camera.yaw) + 180.0f,
        glm::degrees(-camera.pitch));
    const glm::mat4 view_projection
        = render_session->camera().get_projection_matrix()
        * render_session->camera().get_view_matrix();

    size_t visible_count = 0;
    for (const auto& triangle : debug.triangles) {
        if (triangle.state != nw::nav::NavDebugPolygonState::walkable) continue;
        const glm::vec3 target = (triangle.a + triangle.b + triangle.c) / 3.0f;
        const glm::vec4 clip = view_projection * glm::vec4{target, 1.0f};
        if (clip.w <= 0.0f) continue;
        const glm::vec2 ndc = glm::vec2{clip} / clip.w;
        const glm::vec2 pixel = (ndc + 1.0f) * 0.5f
            * glm::vec2{viewport.width, viewport.height};
        const auto viewport_width = static_cast<float>(viewport.width);
        const auto viewport_height = static_cast<float>(viewport.height);
        if (pixel.x < 0.0f || pixel.y < 0.0f
            || pixel.x >= viewport_width || pixel.y >= viewport_height) {
            continue;
        }
        ++visible_count;
        const auto ray = render_session->viewport_ray(
            pixel.x, pixel.y, viewport);
        ASSERT_TRUE(ray);
        const std::array direct_inputs{nw::nav::NavRayProjectionInput{
            .origin = ray->origin,
            .displacement = ray->direction,
        }};
        std::array<nw::nav::NavRayProjectionResult, 1> direct_results{};
        const auto projection = nw::toolset::project_toolset_preview_rays(
            preview, direct_inputs, direct_results);
        EXPECT_EQ(projection.output_count, 1u);
        EXPECT_EQ(direct_results[0].status, nw::nav::NavStatus::ok);
        EXPECT_LT(glm::distance(direct_results[0].position, target), 1.0e-3f);
    }
    EXPECT_GT(visible_count, 0u);
}

TEST(RenderViewerPreparedDraws, WorkspaceDocumentsSurviveSceneSwitchesAndRebuilds)
{
    namespace viewer = nw::render::viewer;
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(viewer::ViewerDeviceOptions{.shader_roots = viewer_shader_roots()}));
    nw::toolset::WorkspaceState workspace;
    auto session = device.make_session();
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->load_area("test_area"));
    const auto area = session->scene()->root_object;
    EXPECT_FALSE(session->load_live_object(area, "test_area"));
    EXPECT_TRUE(session->scene()->owns_root_object);
    ASSERT_TRUE(workspace.open_area_tab("test_area.caf.json", "Area").document.adopt(area));
    session->scene()->owns_root_object = false;
    auto* live_area = nw::kernel::objects().get<nw::Area>(area);
    ASSERT_NE(live_area, nullptr);
    ASSERT_FALSE(live_area->creatures.empty());
    const auto child = live_area->creatures.front()->handle();
    live_area->creatures.front()->comment = "unsaved area edit";
    ASSERT_TRUE(session->synchronize_live_area(area, child));
    EXPECT_FALSE(session->scene()->owns_root_object);

    const std::array paths{
        "test_data/user/development/cloth028.uti",
        "test_data/user/development/nw_chicken.utc",
        "test_data/user/development/arrowcorpse001.utp",
        "test_data/user/development/door_ttr_002.utd",
        "test_data/user/development/boundelementallo.ute",
        "test_data/user/development/wp_behexit001.utw",
        "test_data/user/development/blue_bell.uts",
        "test_data/user/development/storethief002.utm",
        "test_data/user/development/pl_spray_sewage.utt",
    };
    std::vector<nw::ObjectHandle> roots;
    for (const auto* path : paths) {
        ASSERT_TRUE(session->load_object_file(path));
        const auto root = session->scene()->root_object;
        ASSERT_TRUE(workspace.open_or_replace_tab(path, path, nw::toolset::WorkspaceTabKind::preview, path)
                .document.adopt(root));
        session->scene()->owns_root_object = false;
        nw::kernel::objects().get_object_base(root)->comment = "unsaved blueprint edit";
        roots.push_back(root);
    }
    session->clear();
    for (size_t i = 0; i < roots.size(); ++i) {
        ASSERT_TRUE(nw::kernel::objects().valid(roots[i]));
        ASSERT_TRUE(session->load_live_object(roots[i], paths[i]));
        ASSERT_TRUE(session->rebuild_live_object(roots[i]));
        EXPECT_FALSE(session->scene()->owns_root_object);
        EXPECT_EQ(nw::kernel::objects().get_object_base(roots[i])->comment, "unsaved blueprint edit");
    }
    ASSERT_TRUE(session->load_live_object(area, "test_area"));
    EXPECT_FALSE(session->scene()->owns_root_object);
    EXPECT_EQ(session->scene()->root_object, area);
    EXPECT_EQ(live_area->creatures.front()->handle(), child);
    EXPECT_EQ(live_area->creatures.front()->comment, "unsaved area edit");
    ASSERT_TRUE(session->synchronize_live_area(area, child));
    EXPECT_FALSE(session->load_live_object(nw::ObjectHandle{}, "missing"));
    EXPECT_EQ(session->scene()->root_object, area);
    // A UI close releases documents before the next frame clears old visuals.
    workspace.clear();
    session->clear();
    EXPECT_FALSE(nw::kernel::objects().valid(area));
    EXPECT_FALSE(nw::kernel::objects().valid(child));
    for (const auto root : roots) {
        EXPECT_FALSE(nw::kernel::objects().valid(root));
    }
}

TEST(RenderViewerPreparedDraws, LiveAreaWeatherRefreshPreservesSceneRows)
{
    namespace viewer = nw::render::viewer;

    ASSERT_NE(nw::kernel::load_module(
                  "test_data/user/modules/DockerDemo.mod", false),
        nullptr);
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }
    viewer::ViewerDevice device{
        gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(viewer::ViewerDeviceOptions{
        .shader_roots = viewer_shader_roots()}));
    auto session = device.make_session();
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->load_area("test_area"));

    auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    auto* area = nw::kernel::objects().get<nw::Area>(
        scene->root_object);
    ASSERT_NE(area, nullptr);
    const auto scene_models = scene->static_models;
    const auto* scene_address = scene;

    area->weather.day_night_cycle = 1;
    area->weather.is_night = 1;
    area->weather.sun_shadows = 0;
    area->weather.moon_shadows = 1;
    ASSERT_TRUE(session->refresh_live_area_weather(
        scene->root_object));

    ASSERT_EQ(session->scene(), scene_address);
    EXPECT_EQ(session->scene()->static_models, scene_models);
    EXPECT_EQ(session->scene()->area_weather.day_night_cycle, 1u);
    EXPECT_EQ(session->scene()->area_weather.is_night, 1u);
    EXPECT_EQ(session->scene()->area_weather.sun_shadows, 0u);
    EXPECT_EQ(session->scene()->area_weather.moon_shadows, 1u);
    EXPECT_FLOAT_EQ(session->area_day_night_elapsed_seconds(),
        viewer::kAreaDayNightCycleSeconds * 0.75f);

    session->set_area_day_night_elapsed_seconds(6.0f);
    const auto hour = session->area_day_night_elapsed_seconds();
    const auto night = scene->area_weather.is_night;
    ASSERT_TRUE(session->refresh_live_area_weather(scene->root_object));
    EXPECT_FLOAT_EQ(session->area_day_night_elapsed_seconds(), hour);
    area->weather.sun_shadows = 1;
    area->weather.lighting_scheme = 25;
    ASSERT_TRUE(session->refresh_live_area_weather(scene->root_object));
    EXPECT_EQ(scene->area_weather.sun_shadows, 1u);
    EXPECT_EQ(scene->area_weather.lighting_scheme, 25u);
    EXPECT_FLOAT_EQ(session->area_day_night_elapsed_seconds(), hour);
    area->weather.color_moon_fog = 0x123456;
    ASSERT_TRUE(session->refresh_live_area_weather(scene->root_object));
    EXPECT_EQ(scene->area_weather.color_moon_fog, 0x123456u);
    EXPECT_EQ(scene->area_weather.is_night, night);
    EXPECT_FLOAT_EQ(session->area_day_night_elapsed_seconds(), hour);
    area->weather_track = {{5, {}}, {5, {.rain = 0.4f}}, {5, {.rain = 1, .snow = 0.3f}}};
    ASSERT_TRUE(session->refresh_live_area_weather(scene->root_object));
    EXPECT_FLOAT_EQ(session->area_day_night_elapsed_seconds(), hour);
    EXPECT_EQ(scene->static_models, scene_models);

    area->weather.is_night = 0;
    ASSERT_TRUE(session->refresh_live_area_weather(scene->root_object));
    EXPECT_FLOAT_EQ(session->area_day_night_elapsed_seconds(), viewer::kAreaDayNightCycleSeconds * 0.25f);

    // Seek in both directions with the day/night preview stopped. The mixed
    // frame must submit two independent batches without rebuilding the area.
    session->set_area_day_night_autoplay(false);
    const auto generation = session->scene_generation();
    uint64_t dry_draws = 0;
    for (int sample : {0, 2, 1, 0}) {
        session->set_weather_time(sample * 5);
        auto* commands = nw::gfx::begin_frame(gfx.context);
        ASSERT_NE(commands, nullptr);
        nw::gfx::cmd_begin_render(commands, {}, nw::gfx::RenderLoadOp::clear);
        nw::gfx::cmd_end_render(commands);
        session->render(commands, {0, 0, 64, 64});
        nw::gfx::end_frame(gfx.context);
        const auto& stats = session->last_frame_stats().particle_command_stats;
        if (sample == 0) { dry_draws = stats.draw_count; }
        EXPECT_EQ(stats.draw_count, dry_draws + sample);
        EXPECT_EQ(stats.dropped_draw_count, 0u);
        EXPECT_EQ(session->scene_generation(), generation);
        EXPECT_EQ(scene->static_models, scene_models);
    }
}

TEST(RenderViewerPreparedDraws, ItemPlacementPreviewsUseGroundModelsAndPreserveLiveObjects)
{
    namespace viewer = nw::render::viewer;
    auto* module = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(module, nullptr);
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(viewer::ViewerDeviceOptions{.shader_roots = viewer_shader_roots()}));
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->width = area->height = 1;
    auto scene = std::make_unique<viewer::PreviewScene>();
    scene->is_area = true;
    scene->root_object = area->handle();
    scene->area_render_scene = std::make_unique<viewer::AreaRenderScene>();

    const std::array placements{
        nw::toolset::AreaObjectBlueprintPlacement{
            .resource = nw::Resource{nw::Resref{"cloth028"}, nw::ResourceType::uti},
            .transform = {.position = {3.0f, 4.0f, 1.0f}},
        },
        nw::toolset::AreaObjectBlueprintPlacement{
            .resource = nw::Resource{nw::Resref{"wduersc004"}, nw::ResourceType::uti},
            .transform = {.position = {6.0f, 7.0f, 0.0f}},
        },
    };
    const auto loaded = nw::toolset::load_area_object_blueprints(area->handle(), placements);
    ASSERT_TRUE(loaded.ok()) << loaded.diagnostic;
    ASSERT_EQ(loaded.objects.size(), 2u);
    const auto appended = viewer::append_area_object_previews(
        *scene, *device.preview_resources(), loaded.objects, 0.45f, {});
    ASSERT_TRUE(appended.ok()) << appended.diagnostic;
    EXPECT_EQ(appended.object_count, 2u);
    EXPECT_GT(appended.model_count, 0u);
    EXPECT_TRUE(area->items.empty());
    ASSERT_FALSE(scene->static_models.empty());

    const auto expect_pickable_items = [&loaded](const viewer::PreviewScene& target) {
        const auto& records = *target.area_render_scene;
        for (const auto object : loaded.objects) {
            const auto bounds = viewer::collect_area_object_bounds(object,
                records.bounds(), records.flags(), records.kinds(), records.object_handles());
            ASSERT_EQ(bounds.status, viewer::AreaObjectBoundsStatus::found);
            EXPECT_NEAR(bounds.bounds.min.z,
                nw::kernel::objects().components().find_spatial(object)->position.z, 1.0e-5f);
            std::vector<viewer::ViewerRay> rays;
            for (int axis = 0; axis < 3; ++axis) {
                for (int a = 1; a < 10; ++a) {
                    for (int b = 1; b < 10; ++b) {
                        glm::vec3 origin = bounds.bounds.min;
                        origin[axis] = bounds.bounds.max[axis] + 1.0f;
                        const auto extent = bounds.bounds.max - bounds.bounds.min;
                        origin[(axis + 1) % 3] += extent[(axis + 1) % 3] * (static_cast<float>(a) / 10.0f);
                        origin[(axis + 2) % 3] += extent[(axis + 2) % 3] * (static_cast<float>(b) / 10.0f);
                        glm::vec3 direction{0.0f};
                        direction[axis] = -1.0f;
                        rays.push_back({origin, direction});
                    }
                }
            }
            std::vector<viewer::AreaObjectSelection> hits(rays.size());
            viewer::select_area_objects(rays, records, target, hits);
            EXPECT_TRUE(std::any_of(hits.begin(), hits.end(), [object](const auto& hit) {
                return hit.status == viewer::AreaObjectSelectionStatus::hit && hit.object == object;
            })) << "No mesh selection hits for item "
                << nw::kernel::objects().get_object_base(object)->resref.view();
        }
    };
    expect_pickable_items(*scene);

    for (size_t index = 0; index < loaded.objects.size(); ++index) {
        const auto object = loaded.objects[index];
        auto proposed = *nw::kernel::objects().components().find_spatial(object);
        EXPECT_EQ(proposed.position, placements[index].transform.position);
        proposed.position.z += 2.0f;
        const std::array rows{proposed};
        const auto updated = viewer::update_area_object_spatial_states(*scene, rows);
        EXPECT_EQ(updated.rejected_input_count, 0u);
        EXPECT_GT(updated.render_model_root_count, 0u);
        EXPECT_EQ(nw::kernel::objects().components().find_spatial(object)->position,
            placements[index].transform.position);
        scene->area_render_scene->refresh_runtime_records(*scene);
        const auto& records = *scene->area_render_scene;
        const auto bounds = viewer::collect_area_object_bounds(object,
            records.bounds(), records.flags(), records.kinds(), records.object_handles());
        ASSERT_EQ(bounds.status, viewer::AreaObjectBoundsStatus::found);
        EXPECT_NEAR(bounds.bounds.min.z, proposed.position.z, 1.0e-5f);
    }
    for (size_t index = 0; index < scene->static_models.size(); ++index) {
        EXPECT_EQ(scene->static_area_model_info[index].kind, nw::ObjectType::item);
        const auto* instance = scene->static_model_instance(index);
        ASSERT_NE(instance, nullptr);
        EXPECT_FALSE(instance->shadow.casts_shadow);
        for (const auto& material : scene->static_models[index]->materials) {
            EXPECT_EQ(material.alpha_mode, nw::render::MaterialMode::transparent);
        }
    }

    auto wrong_area = loaded.objects;
    ASSERT_TRUE(nw::kernel::objects().components().set_area(wrong_area.back(), nw::object_invalid));
    const auto model_count = scene->static_models.size();
    EXPECT_FALSE(viewer::append_area_object_previews(
        *scene, *device.preview_resources(), wrong_area, 0.45f, {})
            .ok());
    EXPECT_EQ(scene->static_models.size(), model_count);

    scene.reset();
    for (const auto object : loaded.objects) {
        EXPECT_TRUE(nw::kernel::objects().valid(object));
        nw::kernel::objects().destroy(object);
        EXPECT_FALSE(nw::kernel::objects().valid(object));
    }
}

TEST(RenderViewerPreparedDraws, DroppedItemsRemainSelectableAfterAreaFrame)
{
    namespace viewer = nw::render::viewer;
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(viewer::ViewerDeviceOptions{.shader_roots = viewer_shader_roots()}));
    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_area("test_area"));
    const auto area = session->scene()->root_object;
    const std::array placements{
        nw::toolset::AreaObjectBlueprintPlacement{
            .resource = nw::Resource{nw::Resref{"cloth028"}, nw::ResourceType::uti},
            .transform = {.position = {3.0f, 4.0f, 1.0f}},
        },
        nw::toolset::AreaObjectBlueprintPlacement{
            .resource = nw::Resource{nw::Resref{"wduersc004"}, nw::ResourceType::uti},
            .transform = {.position = {6.0f, 7.0f, 0.0f}},
        },
    };
    const auto loaded = nw::toolset::load_area_object_blueprints(area, placements);
    ASSERT_TRUE(loaded.ok()) << loaded.diagnostic;
    nw::toolset::CommandContext context;
    const auto placed = nw::toolset::place_area_objects(area, loaded.objects, "Drop items", context);
    ASSERT_TRUE(placed.ok()) << placed.message;
    ASSERT_TRUE(session->synchronize_live_area(area, loaded.objects.front()));
    ASSERT_TRUE(session->refresh_live_object_visuals(loaded.objects).ok());
    const viewer::ViewerViewport viewport{0, 0, 256, 256};
    ASSERT_TRUE(session->fit_to_scene(viewport));
    for (size_t index = 0; index < loaded.objects.size(); ++index) {
        const auto object = loaded.objects[index];
        SCOPED_TRACE(placements[index].resource.filename());
        ASSERT_TRUE(session->set_area_object_selection(object));
        ASSERT_TRUE(session->focus_area_object_selection());
        const auto& records = *session->scene()->area_render_scene;
        const auto bounds = viewer::collect_area_object_bounds(object,
            records.bounds(), records.flags(), records.kinds(), records.object_handles());
        ASSERT_EQ(bounds.status, viewer::AreaObjectBoundsStatus::found);
        EXPECT_NEAR(bounds.bounds.min.z, placements[index].transform.position.z, 1.0e-5f);
        // The synthetic weapon meshes are planar; avoid testing edge-on to the
        // correctly rotated triangle in the area's default top-down camera.
        session->camera().set_orbit_view(bounds.bounds.center(), 0.5f, 45.0f, 45.0f);
        ASSERT_TRUE(session->clear_area_object_selection());
        std::string failure;
        ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure, 100)) << failure;
        const auto view_before_selection = session->camera().get_view_matrix();
        const auto projection_before_selection = session->camera().get_projection_matrix();
        const auto position_before_selection = nw::kernel::objects().components().find_spatial(object)->position;
        bool selected = false;
        for (uint32_t y = 8; y < viewport.height && !selected; y += 8) {
            for (uint32_t x = 8; x < viewport.width && !selected; x += 8) {
                const auto hit = session->select_area_object(
                    static_cast<float>(x), static_cast<float>(y), viewport);
                selected = hit.status == viewer::AreaObjectSelectionStatus::hit && hit.object == object;
            }
        }
        EXPECT_TRUE(selected);
        EXPECT_EQ(session->active_object(), object);
        EXPECT_EQ(session->camera().get_view_matrix(), view_before_selection);
        EXPECT_EQ(session->camera().get_projection_matrix(), projection_before_selection);
        EXPECT_EQ(nw::kernel::objects().components().find_spatial(object)->position, position_before_selection);
    }
}

TEST(RenderViewerPreparedDraws, EditableAreaDoorsKeepSelectionGeometryAtLiveTransform)
{
    namespace viewer = nw::render::viewer;
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(
        viewer::ViewerDeviceOptions{.shader_roots = viewer_shader_roots()}));
    auto session = device.make_session();
    ASSERT_TRUE(session);
    session->set_preview_scene_load_options({.area_object_editing = true});
    ASSERT_TRUE(session->load_area("test_area"));

    const auto area = session->scene()->root_object;
    const auto* live_area = nw::kernel::objects().get<nw::Area>(area);
    ASSERT_NE(live_area, nullptr);
    ASSERT_FALSE(live_area->doors.empty());
    const auto door = live_area->doors.front()->handle();

    auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_NE(scene->area_render_scene, nullptr);
    bool found_door_model = false;
    for (size_t model_index = 0;
        model_index < scene->static_area_model_info.size();
        ++model_index) {
        const auto& info = scene->static_area_model_info[model_index];
        if (info.object != door) {
            continue;
        }
        found_door_model = true;
        EXPECT_FALSE(info.static_candidate);
        auto* instance = scene->static_model_instance(model_index);
        ASSERT_NE(instance, nullptr);
    }
    ASSERT_TRUE(found_door_model);

    const auto& records = *scene->area_render_scene;
    const auto before = viewer::collect_area_object_bounds(
        door, records.bounds(), records.flags(), records.kinds(), records.object_handles());
    ASSERT_EQ(before.status, viewer::AreaObjectBoundsStatus::found);

    auto spatial = *nw::kernel::objects().components().find_spatial(door);
    spatial.position.x += 20.0f;
    const std::array spatial_rows{spatial};
    const auto updated = session->update_area_object_spatial_states(spatial_rows);
    EXPECT_EQ(updated.rejected_input_count, 0u);
    EXPECT_GT(updated.render_model_root_count, 0u);
    scene->area_render_scene->refresh_runtime_records(*scene);

    const auto after = viewer::collect_area_object_bounds(
        door, records.bounds(), records.flags(), records.kinds(), records.object_handles());
    ASSERT_EQ(after.status, viewer::AreaObjectBoundsStatus::found);
    EXPECT_NEAR(after.bounds.center().x, before.bounds.center().x + 20.0f, 1.0e-5f);

    bool candidate_hit = false;
    const std::array candidates{door};
    for (int axis = 0; axis < 3 && !candidate_hit; ++axis) {
        for (int a = 1; a < 8 && !candidate_hit; ++a) {
            for (int b = 1; b < 8 && !candidate_hit; ++b) {
                glm::vec3 origin = after.bounds.min;
                origin[axis] = after.bounds.max[axis] + 1.0f;
                const auto extent = after.bounds.max - after.bounds.min;
                origin[(axis + 1) % 3]
                    += extent[(axis + 1) % 3] * (static_cast<float>(a) / 8.0f);
                origin[(axis + 2) % 3]
                    += extent[(axis + 2) % 3] * (static_cast<float>(b) / 8.0f);
                glm::vec3 direction{0.0f};
                direction[axis] = -1.0f;
                const auto hit = viewer::select_area_object_candidate(
                    {.origin = origin, .direction = direction}, candidates, records, *scene);
                candidate_hit = hit.status == viewer::AreaObjectSelectionStatus::hit
                    && hit.object == door;
            }
        }
    }
    EXPECT_TRUE(candidate_hit);

    const auto* door_spatial
        = nw::kernel::objects().components().find_spatial(door);
    ASSERT_NE(door_spatial, nullptr);
    const nw::ObjectSpatialState replacement_spatial = *door_spatial;
    nw::toolset::CommandContext command_context;
    const std::array removed{door};
    const auto deleted = nw::toolset::delete_area_objects(
        area, removed, "Delete door", command_context);
    ASSERT_TRUE(deleted.ok()) << deleted.message;

    const std::array placements{nw::toolset::AreaObjectBlueprintPlacement{
        .resource = {nw::Resref{"door_ttr_002"}, nw::ResourceType::utd},
        .transform = {
            .position = replacement_spatial.position,
            .orientation = replacement_spatial.orientation,
            .scale = replacement_spatial.scale,
        },
    }};
    const auto loaded = nw::toolset::load_area_object_blueprints(
        area, placements);
    ASSERT_TRUE(loaded.ok()) << loaded.diagnostic;
    ASSERT_EQ(loaded.objects.size(), 1u);
    const auto replacement = loaded.objects.front();
    const auto placed = nw::toolset::place_area_objects(
        area, loaded.objects, "Place door", command_context);
    ASSERT_TRUE(placed.ok()) << placed.message;

    const std::array animation_inputs{viewer::AreaDoorAnimationInput{
        .owner = replacement,
        .state = viewer::AreaDoorAnimationState::closed,
        .phase = viewer::AreaDoorAnimationPhase::hold,
    }};
    viewer::AreaDoorAnimationLease stale_lease;
    const auto stale_animation = session->begin_area_door_animation_lease(
        animation_inputs, stale_lease);
    EXPECT_EQ(stale_animation.rejected_input_count, 0u);
    EXPECT_EQ(stale_animation.matched_model_count, 0u);
    EXPECT_TRUE(session->restore_area_door_animation_lease(stale_lease));

    ASSERT_TRUE(session->synchronize_live_area(area, replacement));
    scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_NE(scene->area_render_scene, nullptr);
    EXPECT_TRUE(std::any_of(scene->static_area_model_info.begin(),
        scene->static_area_model_info.end(),
        [replacement](const auto& info) {
            return info.kind == nw::ObjectType::door
                && info.object == replacement;
        }));
    EXPECT_FALSE(std::any_of(scene->static_area_model_info.begin(),
        scene->static_area_model_info.end(),
        [door](const auto& info) {
            return info.kind == nw::ObjectType::door
                && info.object == door;
        }));

    viewer::AreaDoorAnimationLease lease;
    const auto animation = session->begin_area_door_animation_lease(
        animation_inputs, lease);
    EXPECT_EQ(animation.rejected_input_count, 0u);
    EXPECT_GT(animation.matched_model_count, 0u);
    EXPECT_TRUE(session->restore_area_door_animation_lease(lease));
}

TEST(RenderViewerPreparedDraws, GroundItemsConsumeLiveSpatialRowsInGameAndToolsetModes)
{
    namespace viewer = nw::render::viewer;
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(viewer::ViewerDeviceOptions{.shader_roots = viewer_shader_roots()}));
    auto& resources = *device.preview_resources();
    auto owner_scene = viewer::load_area_scene(resources, "test_area");
    ASSERT_NE(owner_scene, nullptr);
    auto& objects = nw::kernel::objects();
    auto* area = objects.get<nw::Area>(owner_scene->root_object);
    ASSERT_NE(area, nullptr);

    // Seed live world state directly: no toolset commands, ghosts, or undo.
    const std::array blueprints{nw::Resref{"cloth028"}, nw::Resref{"wduersc004"}};
    std::array<nw::ObjectHandle, 2> items;
    for (size_t index = 0; index < items.size(); ++index) {
        auto* item = objects.load<nw::Item>(blueprints[index]);
        ASSERT_NE(item, nullptr);
        area->items.push_back(item);
        items[index] = item->handle();
        ASSERT_TRUE(objects.components().set_area(items[index], area->handle().id));
    }

    std::array<std::vector<glm::mat4>, 3> game_roots;
    for (const auto mode : {nw::ObjectVisualRenderMode::game, nw::ObjectVisualRenderMode::toolset}) {
        SCOPED_TRACE(static_cast<int>(mode));
        std::array<nw::ObjectSpatialState, 2> rows;
        for (size_t index = 0; index < items.size(); ++index) {
            ASSERT_TRUE(objects.components().set_position(items[index],
                {3.0f + 3.0f * static_cast<float>(index), 4.0f, 1.0f}));
            ASSERT_TRUE(objects.components().set_orientation(items[index], {0.0f, 1.0f, 0.0f}));
            ASSERT_TRUE(objects.components().set_scale(items[index], {2.0f, 3.0f, 4.0f}));
            rows[index] = *objects.components().find_spatial(items[index]);
        }
        const viewer::PreviewSceneLoadOptions options{.visual_render_mode = mode};
        auto scene = viewer::build_live_area_scene(resources, *area, "test_area", options);
        ASSERT_NE(scene, nullptr);
        for (size_t phase = 0; phase < game_roots.size(); ++phase) {
            SCOPED_TRACE(phase);
            if (phase == 1) {
                for (auto& row : rows) {
                    row.position.z += 2.0f;
                    ASSERT_TRUE(objects.components().set_position(row.owner, row.position));
                }
                const auto updated = viewer::update_area_object_spatial_states(*scene, rows);
                EXPECT_EQ(updated.rejected_input_count, 0u);
                EXPECT_GT(updated.render_model_root_count, 0u);
                scene->area_render_scene->refresh_runtime_records(*scene);
            } else if (phase == 2) {
                ASSERT_TRUE(viewer::refresh_object_visuals(*scene, resources, items, options).ok());
            }
            const auto& records = *scene->area_render_scene;
            for (const auto& row : rows) {
                EXPECT_EQ(objects.components().find_spatial(row.owner)->position, row.position);
                const auto bounds = viewer::collect_area_object_bounds(row.owner,
                    records.bounds(), records.flags(), records.kinds(), records.object_handles());
                ASSERT_EQ(bounds.status, viewer::AreaObjectBoundsStatus::found);
                EXPECT_NEAR(bounds.bounds.min.z, row.position.z, 1.0e-5f);
                std::vector<viewer::ViewerRay> rays;
                for (int axis = 0; axis < 3; ++axis) {
                    for (int a = 1; a < 5; ++a) {
                        for (int b = 1; b < 5; ++b) {
                            auto origin = bounds.bounds.min;
                            origin[axis] = bounds.bounds.max[axis] + 1.0f;
                            const auto extent = bounds.bounds.max - bounds.bounds.min;
                            origin[(axis + 1) % 3] += extent[(axis + 1) % 3] * (static_cast<float>(a) / 5.0f);
                            origin[(axis + 2) % 3] += extent[(axis + 2) % 3] * (static_cast<float>(b) / 5.0f);
                            glm::vec3 direction{0.0f};
                            direction[axis] = -1.0f;
                            rays.push_back({origin, direction});
                        }
                    }
                }
                std::vector<viewer::AreaObjectSelection> hits(rays.size());
                viewer::select_area_objects(rays, records, *scene, hits);
                EXPECT_TRUE(std::any_of(hits.begin(), hits.end(), [&row](const auto& hit) {
                    return hit.status == viewer::AreaObjectSelectionStatus::hit && hit.object == row.owner;
                }));
            }
            std::vector<glm::mat4> roots;
            for (size_t index = 0; index < scene->static_area_model_info.size(); ++index) {
                const auto object = scene->static_area_model_info[index].object;
                if (std::find(items.begin(), items.end(), object) != items.end()) {
                    roots.push_back(scene->static_model_instance(index)->root_transform);
                }
            }
            if (mode == nw::ObjectVisualRenderMode::game) {
                game_roots[phase] = std::move(roots);
            } else {
                EXPECT_EQ(roots, game_roots[phase]);
            }
        }
    }
}

TEST(RenderViewerPreparedDraws, EncounterSpawnsPreserveEquippedAnimationPolicy)
{
    namespace viewer = nw::render::viewer;

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots}));
    auto session = device.make_session();
    ASSERT_TRUE(session);

    const auto check_equipped_models = [&session](size_t spawn_count) {
        const auto* scene = session->scene();
        ASSERT_NE(scene, nullptr);
        ASSERT_EQ(scene->model_attachments.size(), spawn_count * 3u);
        size_t animated_equipment_count = 0;
        for (const auto& binding : scene->model_attachments) {
            const auto* owner = scene->model_instances.get(binding.owner_instance_handle);
            ASSERT_NE(owner, nullptr);
            EXPECT_TRUE(owner->scene_animation_enabled);
            EXPECT_TRUE(owner->animation.enabled);

            const auto* child = scene->model_instances.get(binding.child_instance_handle);
            ASSERT_NE(child, nullptr);
            ASSERT_LT(child->render_model_index, scene->static_models.size());
            const auto& model = scene->static_models[child->render_model_index];
            ASSERT_TRUE(model);
            SCOPED_TRACE(model->name);
            EXPECT_FALSE(child->scene_animation_enabled);
            EXPECT_FALSE(child->animation.enabled);
            EXPECT_FALSE(child->animation.backend);
            EXPECT_FLOAT_EQ(child->animation.time, 0.0f);

            if (!model->animations.empty()) {
                ++animated_equipment_count;
                ASSERT_EQ(model->animations.size(), 1u);
                EXPECT_EQ(model->animations.front().name, "bowshot");
            }
            for (size_t node_index = 0; node_index < model->nodes.size(); ++node_index) {
                glm::mat4 world{1.0f};
                ASSERT_TRUE(nw::render::model_instance_node_world_transform(
                    *child, static_cast<int32_t>(node_index), world));
                EXPECT_LT(max_abs_matrix_delta(world,
                              child->root_transform * model->nodes[node_index].world_transform),
                    1.0e-5f);
            }
        }
        EXPECT_EQ(animated_equipment_count, spawn_count * 2u);
    };

    ASSERT_TRUE(session->load_object_file(
        "test_data/renderer/equipped_bow/pause_test_arch.utc.json"sv));
    check_equipped_models(1);

    ASSERT_TRUE(session->load_object_file(
        "test_data/renderer/equipped_bow/pause_test_enc.ute.json"sv));
    const auto encounter = session->active_object();
    ASSERT_EQ(encounter.type, nw::ObjectType::encounter);
    check_equipped_models(2);

    constexpr viewer::ViewerViewport viewport{
        .x = 0,
        .y = 0,
        .width = 256,
        .height = 256,
    };
    std::string failure;
    ASSERT_TRUE(session->select_animation("walk"));
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure, 500)) << failure;
    check_equipped_models(2);

    ASSERT_TRUE(session->rebuild_live_object(encounter));
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure, 500)) << failure;
    check_equipped_models(2);
}

TEST(RenderViewerPreparedDraws, EncounterBlueprintPreviewsAndRebuildsSpawnGroup)
{
    namespace viewer = nw::render::viewer;

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(
        "test_data/user/development/boundelementallo.ute"sv));

    const auto encounter = session->active_object();
    ASSERT_EQ(encounter.type, nw::ObjectType::encounter);
    ASSERT_TRUE(nw::kernel::objects().valid(encounter));
    const auto before = nw::toolset::snapshot_encounter_spawns(
        nw::kernel::runtime(), encounter);
    ASSERT_TRUE(before);
    ASSERT_FALSE(before->empty());

    auto two_spawns = std::vector<nw::toolset::EncounterSpawnRecord>(
        2, before->front());
    for (auto& spawn : two_spawns) {
        spawn.resref = nw::Resref{"nw_chicken"sv};
    }
    const auto two_applied = nw::toolset::apply_encounter_spawn_edit(
        nw::kernel::runtime(),
        {encounter, *before, two_spawns},
        nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(two_applied.ok()) << two_applied.diagnostic;
    ASSERT_TRUE(session->rebuild_live_object(encounter));

    const auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_EQ(scene->root_object, encounter);
    ASSERT_EQ(scene->active_object, encounter);
    ASSERT_FALSE(scene->static_models.empty());
    ASSERT_EQ(scene->static_models.size() % 2, 0u);
    const size_t models_per_creature = scene->static_models.size() / 2;
    ASSERT_GT(models_per_creature, 0u);
    const auto* first = scene->static_model_instance(0);
    const auto* second = scene->static_model_instance(models_per_creature);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_GT(glm::distance(
                  glm::vec3{first->root_transform[3]},
                  glm::vec3{second->root_transform[3]}),
        0.5f);

    auto three_spawns = two_spawns;
    three_spawns.push_back(two_spawns.front());
    const auto three_applied = nw::toolset::apply_encounter_spawn_edit(
        nw::kernel::runtime(),
        {encounter, two_spawns, three_spawns},
        nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(three_applied.ok()) << three_applied.diagnostic;
    ASSERT_TRUE(session->rebuild_live_object(encounter));
    ASSERT_NE(session->scene(), nullptr);
    EXPECT_EQ(session->scene()->static_models.size(), models_per_creature * 3);
    EXPECT_EQ(session->active_object(), encounter);

    session.reset();
    EXPECT_FALSE(nw::kernel::objects().valid(encounter));
}

TEST(RenderViewerPreparedDraws, EncounterMarkersRefreshWithoutRestartingAreaParticles)
{
    namespace viewer = nw::render::viewer;
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) { GTEST_SKIP() << "viewer shader roots unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = shader_roots}));
    auto session = device.make_session();
    ASSERT_TRUE(session);
    session->set_preview_scene_load_options({.area_object_editing = true});
    ASSERT_TRUE(session->load_area("test_area"));
    session->set_area_debug_enabled(true);
    session->set_area_encounters_enabled(true);
    auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    auto* area = nw::kernel::objects().get<nw::Area>(scene->root_object);
    ASSERT_NE(area, nullptr);
    const viewer::ViewerViewport viewport{0, 0, 256, 256};
    ASSERT_TRUE(session->fit_to_scene(viewport));
    std::string failure;
    // Suppress selection outlines while measuring the actual marker draws.
    const auto draw_indices = [&] {
        session->set_area_object_selection_enabled(false);
        EXPECT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
        session->set_area_object_selection_enabled(true);
        return session->last_frame_stats().debug_command_stats.draw_index_count;
    };
    const auto baseline = draw_indices();
    std::array<nw::ObjectHandle, 2> encounters;
    std::array<uint64_t, 2> marker_indices{};
    uint64_t footprint_indices = 0;
    for (size_t index = 0; index < encounters.size(); ++index) {
        auto* encounter = nw::kernel::objects().make<nw::Encounter>();
        ASSERT_NE(encounter, nullptr);
        area->encounters.push_back(encounter);
        encounters[index] = encounter->handle();
        auto& components = nw::kernel::objects().components();
        ASSERT_TRUE(components.set_area(encounter->handle(), area->handle().id));
        const std::array footprint{
            glm::vec3{0.0f, 0.0f, 0.0f}, glm::vec3{2.0f, 0.0f, 0.0f},
            glm::vec3{2.0f, 2.0f, 0.0f}, glm::vec3{0.0f, 2.0f, 0.0f}};
        ASSERT_TRUE(components.set_geometry(encounter->handle(), footprint));
        std::vector<nw::ObjectSpawnPoint> points;
        for (size_t point = 0; point <= index; ++point) {
            points.push_back({.position = {20.0f + 10.0f * static_cast<float>(index),
                                  20.0f + 3.0f * static_cast<float>(point), 0.0f},
                .orientation = glm::radians(90.0f * static_cast<float>(point))});
        }
        ASSERT_TRUE(components.set_spawn_points(encounter->handle(), points));
        const auto first_range = scene->debug_shape_ranges.size();
        ASSERT_TRUE(viewer::append_encounter_debug_geometry(*scene, *encounter));
        footprint_indices += scene->debug_shape_ranges[first_range].index_count;
        for (size_t range = first_range + 1; range < scene->debug_shape_ranges.size(); ++range) {
            marker_indices[index] += scene->debug_shape_ranges[range].index_count;
        }
    }
    ASSERT_GT(marker_indices[0], 0u);
    ASSERT_GT(marker_indices[1], marker_indices[0]);
    EXPECT_EQ(draw_indices(), baseline + footprint_indices);
    ASSERT_TRUE(session->set_area_object_selection(encounters[0]));
    EXPECT_EQ(draw_indices(), baseline + footprint_indices + marker_indices[0]);
    ASSERT_TRUE(session->set_area_object_selection(encounters[1]));
    EXPECT_EQ(draw_indices(), baseline + footprint_indices + marker_indices[1]);
    uint64_t encounter_footprint_indices = 0;
    for (const auto& range : scene->debug_shape_ranges) {
        if (range.category == viewer::DebugShapeCategory::encounter
            && range.selected_object.type == nw::ObjectType::invalid) {
            encounter_footprint_indices += range.index_count;
        }
    }
    session->set_area_encounters_enabled(false);
    EXPECT_EQ(draw_indices(), baseline + footprint_indices - encounter_footprint_indices);
    session->set_area_encounters_enabled(true);
    EXPECT_EQ(draw_indices(), baseline + footprint_indices + marker_indices[1]);
    session->camera().set_orbit_view({30.0f, 21.5f, 1.25f}, 8.0f, -70.0f, 50.0f);
    session->set_area_object_selection_enabled(false);
    auto* cmd = nw::gfx::begin_frame(gfx.context);
    ASSERT_NE(cmd, nullptr);
    session->render(cmd, viewport);
    ASSERT_TRUE(nw::gfx::capture_screenshot(gfx.context, cmd, "tmp/encounter-native-markers.png"));
    session->set_area_object_selection_enabled(true);
    ASSERT_TRUE(session->clear_area_object_selection());
    EXPECT_EQ(draw_indices(), baseline + footprint_indices);

    // Real native candle model/emitter, kept alive across point edits.
    nw::GffBuilder candle_source{nw::Placeable::serial_id};
    candle_source.top.add_field("TemplateResRef", nw::Resref{"test_candle"});
    candle_source.top.add_field("Appearance", uint32_t{384});
    candle_source.top.add_field("AnimationState", uint8_t{0});
    candle_source.build();
    nw::ResourceData candle_data;
    candle_data.bytes = candle_source.to_byte_array();
    nw::Gff candle_gff{std::move(candle_data)};
    ASSERT_TRUE(candle_gff.valid());
    auto* candle = nw::kernel::objects().make<nw::Placeable>();
    ASSERT_NE(candle, nullptr);
    area->placeables.push_back(candle);
    ASSERT_TRUE(nw::deserialize(candle, candle_gff.toplevel(), nw::SerializationProfile::blueprint));
    ASSERT_TRUE(nw::kernel::objects().components().set_area(candle->handle(), area->handle().id));
    const std::array candle_objects{candle->handle()};
    const auto appended = session->append_area_transient_visuals(candle_objects);
    ASSERT_TRUE(appended.ok()) << appended.diagnostic;
    for (int tick = 0; tick < 10; ++tick) {
        session->tick(100);
    }
    ASSERT_FALSE(scene->particles.empty());
    const auto models_before = scene->static_model_instance_handles;
    const auto* particles_before = scene->particles.data();
    const auto* area_records_before = scene->area_render_scene.get();
    const auto static_cache_before = area_records_before->static_cache_generation();
    std::vector<nw::render::ParticleSystemInstance> systems_before;
    std::vector<float> animations_before;
    size_t live_particles = 0;
    for (const auto& particles : scene->particles) {
        systems_before.push_back(particles.system);
        animations_before.push_back(particles.animation_time);
        live_particles += particles.system.particles.core.age.size();
    }
    ASSERT_GT(live_particles, 0u);
    const auto expect_playback_preserved = [&] {
        ASSERT_EQ(session->scene(), scene);
        EXPECT_EQ(scene->static_model_instance_handles, models_before);
        EXPECT_EQ(scene->area_render_scene.get(), area_records_before);
        EXPECT_EQ(scene->area_render_scene->static_cache_generation(), static_cache_before);
        ASSERT_EQ(scene->particles.data(), particles_before);
        ASSERT_EQ(scene->particles.size(), systems_before.size());
        for (size_t index = 0; index < systems_before.size(); ++index) {
            const auto& current = scene->particles[index];
            const auto& before = systems_before[index];
            EXPECT_EQ(current.animation_time, animations_before[index]);
            EXPECT_EQ(current.system.effect, before.effect);
            EXPECT_EQ(current.system.particles.core.age, before.particles.core.age);
            EXPECT_EQ(current.system.particles.core.position, before.particles.core.position);
            ASSERT_EQ(current.system.emitters.size(), before.emitters.size());
            for (size_t emitter = 0; emitter < before.emitters.size(); ++emitter) {
                EXPECT_EQ(current.system.emitters[emitter].time, before.emitters[emitter].time);
                EXPECT_EQ(current.system.emitters[emitter].random_seed, before.emitters[emitter].random_seed);
                EXPECT_EQ(current.system.emitters[emitter].spawn_accumulator, before.emitters[emitter].spawn_accumulator);
            }
        }
    };
    // Ordinary object rotation uses the existing in-place spatial batch too.
    auto spatial = *nw::kernel::objects().components().find_spatial(candle->handle());
    spatial.orientation = {0.0f, 1.0f, 0.0f};
    const std::array spatial_rows{spatial};
    EXPECT_GT(session->update_area_object_spatial_states(spatial_rows).render_model_root_count, 0u);
    expect_playback_preserved();

    ASSERT_TRUE(session->set_area_object_selection(encounters[1]));
    const glm::vec4 clip = session->camera().get_projection_matrix()
        * session->camera().get_view_matrix() * glm::vec4{29.75f, 23.25f, 1.25f, 1.0f};
    const glm::vec2 pixel = (glm::vec2{clip} / clip.w + 1.0f) * 128.0f;
    ASSERT_EQ(session->select_area_object(pixel.x, pixel.y, viewport).object, encounters[1]);
    ASSERT_EQ(session->active_area_debug_subindex(encounters[1]), 1u);
    auto& components = nw::kernel::objects().components();
    const auto* geometry = components.find_geometry(encounters[1]);
    ASSERT_NE(geometry, nullptr);
    std::vector<nw::ObjectSpawnPoint> points{geometry->spawn_points.begin(), geometry->spawn_points.end()};
    for (float angle : {0.25f, -0.25f}) {
        points[1].orientation += angle;
        ASSERT_TRUE(components.set_spawn_points(encounters[1], points));
        ASSERT_TRUE(session->refresh_live_object_visual(encounters[1]));
        expect_playback_preserved();
        EXPECT_EQ(session->active_area_debug_subindex(encounters[1]), 1u);
    }
    auto moved = points;
    moved[1].position.x -= 1.0f;
    nw::toolset::CommandContext edit_context;
    auto command = nw::toolset::commit_encounter_spawn_point_edit(
        {.area = area->handle(), .encounter = encounters[1], .before = points, .after = moved},
        "Move point", edit_context);
    ASSERT_TRUE(command.ok()) << command.message;
    ASSERT_TRUE(command.undo_action);
    ASSERT_TRUE(session->refresh_live_object_visual(encounters[1]));
    expect_playback_preserved();
    ASSERT_TRUE(command.undo_action->undo(edit_context).ok());
    ASSERT_TRUE(session->refresh_live_object_visual(encounters[1]));
    expect_playback_preserved();
    ASSERT_TRUE(command.undo_action->redo(edit_context).ok());
    ASSERT_TRUE(session->refresh_live_object_visual(encounters[1]));
    expect_playback_preserved();
    points = moved;
    points.erase(points.begin());
    ASSERT_TRUE(components.set_spawn_points(encounters[1], points));
    ASSERT_TRUE(session->refresh_live_object_visual(encounters[1]));
    expect_playback_preserved();
    EXPECT_EQ(session->active_area_debug_subindex(encounters[1]), UINT32_MAX);
    EXPECT_EQ(session->active_object(), encounters[1]);
    points.push_back({.position = {32.0f, 23.0f, 0.0f}, .orientation = 0.5f});
    ASSERT_TRUE(components.set_spawn_points(encounters[1], points));
    ASSERT_TRUE(session->refresh_live_object_visual(encounters[1]));
    expect_playback_preserved();
    session->tick(100);
    bool advanced = false;
    for (size_t index = 0; index < scene->particles.size(); ++index) {
        for (size_t emitter = 0; emitter < systems_before[index].emitters.size(); ++emitter) {
            advanced |= scene->particles[index].system.emitters[emitter].time
                != systems_before[index].emitters[emitter].time;
        }
    }
    EXPECT_TRUE(advanced);
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
}

TEST(RenderViewerPreparedDraws, AreaEditsPreserveUnrelatedPlayback)
{
    namespace viewer = nw::render::viewer;
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto session = device.make_session();
    ASSERT_TRUE(session);
    session->set_preview_scene_load_options({.area_object_editing = true});
    ASSERT_TRUE(session->load_area("test_area"));
    auto* scene = session->scene();
    auto* area = nw::kernel::objects().get<nw::Area>(scene->root_object);
    ASSERT_NE(area, nullptr);
    auto& components = nw::kernel::objects().components();
    nw::toolset::CommandContext context;
    const viewer::ViewerViewport viewport{0, 0, 256, 256};
    ASSERT_TRUE(session->fit_to_scene(viewport));
    const auto camera = session->camera().get_view_matrix();

    nw::GffBuilder source{nw::Placeable::serial_id};
    source.top.add_field("TemplateResRef", nw::Resref{"test_candle"});
    source.top.add_field("Appearance", uint32_t{384});
    source.top.add_field("AnimationState", uint8_t{0});
    source.build();
    nw::ResourceData data;
    data.bytes = source.to_byte_array();
    nw::Gff gff{std::move(data)};
    auto* candle = nw::kernel::objects().make<nw::Placeable>();
    ASSERT_NE(candle, nullptr);
    ASSERT_TRUE(nw::deserialize(candle, gff.toplevel(), nw::SerializationProfile::blueprint));
    area->placeables.push_back(candle);
    ASSERT_TRUE(components.set_area(candle->handle(), area->handle().id));
    ASSERT_TRUE(session->synchronize_live_area(area->handle(), candle->handle()));
    for (int tick = 0; tick < 10; ++tick) {
        session->tick(100);
    }
    const auto models_for = [&](nw::ObjectHandle object) {
        std::vector<nw::render::ModelInstanceHandle> result;
        for (size_t index = 0; index < scene->static_models.size(); ++index) {
            if (scene->static_area_model_info[index].object == object) {
                result.push_back(scene->static_model_instance_handles[index]);
            }
        }
        return result;
    };
    const auto candle_models = models_for(candle->handle());
    ASSERT_FALSE(candle_models.empty());
    struct Playback {
        nw::render::ModelInstanceHandle owner;
        nw::render::ParticleSystemInstance system;
        float animation_time;
    };
    std::vector<Playback> playback;
    size_t live_particles = 0;
    for (const auto& particles : scene->particles) {
        if (std::find(candle_models.begin(), candle_models.end(), particles.owner_instance_handle) != candle_models.end()) {
            playback.push_back({particles.owner_instance_handle, particles.system, particles.animation_time});
            live_particles += particles.system.particles.core.age.size();
        }
    }
    ASSERT_GT(live_particles, 0u);
    const auto expect_preserved = [&] {
        EXPECT_EQ(session->scene(), scene);
        EXPECT_EQ(session->camera().get_view_matrix(), camera);
        EXPECT_EQ(models_for(candle->handle()), candle_models);
        for (const auto& before : playback) {
            const auto current = std::ranges::find_if(scene->particles, [&](const auto& row) {
                return row.owner_instance_handle == before.owner;
            });
            ASSERT_NE(current, scene->particles.end());
            EXPECT_EQ(current->animation_time, before.animation_time);
            EXPECT_EQ(current->system.particles.core.age, before.system.particles.core.age);
            EXPECT_EQ(current->system.particles.core.position, before.system.particles.core.position);
            ASSERT_EQ(current->system.emitters.size(), before.system.emitters.size());
            for (size_t emitter = 0; emitter < before.system.emitters.size(); ++emitter) {
                EXPECT_EQ(current->system.emitters[emitter].time, before.system.emitters[emitter].time);
                EXPECT_EQ(current->system.emitters[emitter].random_seed, before.system.emitters[emitter].random_seed);
                EXPECT_EQ(current->system.emitters[emitter].spawn_accumulator, before.system.emitters[emitter].spawn_accumulator);
            }
            ASSERT_LT(current->owner_model_index, scene->static_models.size());
            EXPECT_EQ(scene->static_model_instance_handles[current->owner_model_index], before.owner);
        }
        for (size_t index = 0; index < scene->area_tile_model_indices.size(); ++index) {
            const auto model = scene->area_tile_model_indices[index];
            if (nw::area_tile_is_void(area->tiles[index])) {
                EXPECT_EQ(model, nw::render::kInvalidModelInstanceIndex);
            } else {
                ASSERT_LT(model, scene->static_models.size());
                EXPECT_EQ(scene->static_area_model_info[model].tile_x, index % area->width);
                EXPECT_EQ(scene->static_area_model_info[model].tile_y, index / area->width);
            }
        }
        std::string failure;
        EXPECT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    };
    const auto synchronize = [&] {
        ASSERT_TRUE(session->synchronize_live_area(area->handle(), nw::toolset::object_mutation_state().object));
        expect_preserved();
    };

    // Item edits inside an Area rebuild the equipped creature, retaining the
    // Item identity and the rest of the Area's animation/particle state.
    auto* actor = nw::kernel::objects().load<nw::Creature>("nw_chicken");
    auto* weapon = nw::kernel::objects().load_file<nw::Item>("test_data/user/development/wduersc004.uti");
    ASSERT_TRUE(actor && weapon);
    ASSERT_TRUE(set_creature_appearance_propset_int(actor, "appearance", 23));
    area->creatures.push_back(actor);
    ASSERT_TRUE(components.set_area(actor->handle(), area->handle().id));
    actor->equipment.equips[static_cast<size_t>(nw::EquipIndex::righthand)] = weapon->handle();
    ASSERT_TRUE(session->synchronize_live_area(area->handle(), actor->handle()));
    const auto weapon_handle = weapon->handle();
    const auto weapon_models = item_model_resrefs_for_test(*weapon);
    const auto actor_models = models_for(actor->handle());
    ASSERT_FALSE(actor_models.empty());
    const auto owners = nw::toolset::collect_placed_item_owners(area->handle());
    ASSERT_TRUE(owners.error.empty()) << owners.error;
    const auto equipped = std::ranges::find_if(owners.rows, [&](const auto& row) { return row.object == weapon_handle; });
    ASSERT_NE(equipped, owners.rows.end());
    ASSERT_EQ(equipped->visual_object, actor->handle());
    std::optional<nw::toolset::ObjectEditBatch> weapon_edit;
    for (size_t part = 0; part < nw::ObjectItemVisualState::model_part_count && !weapon_edit; ++part) {
        for (int32_t value = 0; value < 256; ++value) {
            auto candidate = nw::toolset::make_item_model_part_edits(nw::kernel::runtime(), weapon_handle,
                std::array{static_cast<int32_t>(part)}, std::array{value});
            if (candidate && candidate->patches.front().before != value) {
                weapon_edit = std::move(candidate);
                break;
            }
        }
    }
    ASSERT_TRUE(weapon_edit);
    auto changed_weapon = nw::toolset::commit_object_edits(std::move(*weapon_edit), "Edit equipped Item", context);
    ASSERT_TRUE(changed_weapon.ok()) << changed_weapon.message;
    ASSERT_TRUE(changed_weapon.undo_action);
    ASSERT_TRUE(session->refresh_live_object_visual(equipped->visual_object));
    EXPECT_EQ(session->active_object(), actor->handle());
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::righthand)->handle(), weapon_handle);
    EXPECT_NE(models_for(actor->handle()), actor_models);
    EXPECT_NE(item_model_resrefs_for_test(*weapon), weapon_models);
    expect_preserved();
    ASSERT_TRUE(changed_weapon.undo_action->undo(context).ok());
    ASSERT_TRUE(session->refresh_live_object_visual(equipped->visual_object));
    EXPECT_EQ(item_model_resrefs_for_test(*weapon), weapon_models);
    expect_preserved();
    ASSERT_TRUE(changed_weapon.undo_action->redo(context).ok());
    ASSERT_TRUE(session->refresh_live_object_visual(equipped->visual_object));
    expect_preserved();

    auto* replacement_weapon = nw::kernel::objects().load<nw::Item>("nw_wswss001");
    ASSERT_NE(replacement_weapon, nullptr);
    ASSERT_TRUE(actor->inventory().add_item(replacement_weapon));
    auto swap = nw::toolset::make_creature_inventory_equip_edit(actor->handle(),
        static_cast<uint32_t>(actor->inventory().items.size() - 1), nw::EquipIndex::righthand);
    ASSERT_TRUE(swap);
    auto swapped = nw::toolset::commit_creature_inventory_edits(std::move(*swap), "Replace weapon", context);
    ASSERT_TRUE(swapped.ok()) << swapped.message;
    ASSERT_TRUE(swapped.undo_action);
    ASSERT_TRUE(session->refresh_live_object_visual(actor->handle()));
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::righthand), replacement_weapon);
    EXPECT_TRUE(actor->inventory().has_item(weapon));
    EXPECT_FALSE(models_for(actor->handle()).empty());
    expect_preserved();
    ASSERT_TRUE(swapped.undo_action->undo(context).ok());
    ASSERT_TRUE(session->refresh_live_object_visual(actor->handle()));
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::righthand), weapon);
    expect_preserved();
    ASSERT_TRUE(swapped.undo_action->redo(context).ok());
    ASSERT_TRUE(session->refresh_live_object_visual(actor->handle()));
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::righthand), replacement_weapon);
    expect_preserved();

    // Detached ghost cancellation, then promotion and undo/redo use the same
    // authored membership comparison, including stale destroyed handles.
    const std::array placements{nw::toolset::AreaObjectBlueprintPlacement{
        .resource = {nw::Resref{"arrowcorpse001"}, nw::ResourceType::utp},
        .transform = {.position = {5.0f, 5.0f, 0.0f}}}};
    auto loaded = nw::toolset::load_area_object_blueprints(area->handle(), placements);
    ASSERT_TRUE(loaded.ok()) << loaded.diagnostic;
    ASSERT_TRUE(session->append_area_object_previews(loaded.objects, 0.45f).ok());
    const auto cancelled = loaded.objects.front();
    nw::kernel::objects().destroy(cancelled);
    synchronize();
    EXPECT_TRUE(models_for(cancelled).empty());
    loaded = nw::toolset::load_area_object_blueprints(area->handle(), placements);
    ASSERT_TRUE(loaded.ok()) << loaded.diagnostic;
    ASSERT_TRUE(session->append_area_object_previews(loaded.objects, 0.45f).ok());
    auto placed = nw::toolset::place_area_objects(area->handle(), loaded.objects, "Place", context);
    ASSERT_TRUE(placed.ok()) << placed.message;
    ASSERT_TRUE(placed.undo_action);
    synchronize();
    const auto placed_handle = loaded.objects.front();
    ASSERT_FALSE(models_for(placed_handle).empty());
    auto authored = viewer::build_live_object_scene(*device.preview_resources(), placed_handle, "authored placement", {});
    ASSERT_TRUE(authored);
    ASSERT_EQ(authored->static_models.size(), 1u);
    for (size_t index = 0; index < scene->static_models.size(); ++index) {
        if (scene->static_area_model_info[index].object == placed_handle) {
            const auto& materials = scene->static_models[index]->materials;
            ASSERT_EQ(materials.size(), authored->static_models[0]->materials.size());
            for (size_t material = 0; material < materials.size(); ++material) {
                EXPECT_EQ(materials[material].albedo.a, authored->static_models[0]->materials[material].albedo.a);
                EXPECT_EQ(materials[material].alpha_mode, authored->static_models[0]->materials[material].alpha_mode);
            }
        }
    }
    authored.reset();
    ASSERT_TRUE(placed.undo_action->undo(context).ok());
    synchronize();
    EXPECT_TRUE(models_for(placed_handle).empty());
    ASSERT_TRUE(placed.undo_action->redo(context).ok());
    synchronize();
    auto duplicated = nw::toolset::duplicate_area_objects(area->handle(), loaded.objects, "Duplicate", context);
    ASSERT_TRUE(duplicated.ok()) << duplicated.message;
    synchronize();
    const auto duplicate = nw::toolset::object_mutation_state().object;
    auto deleted = nw::toolset::delete_area_objects(area->handle(), std::array{duplicate}, "Delete", context);
    ASSERT_TRUE(deleted.ok()) << deleted.message;
    synchronize();
    ASSERT_TRUE(deleted.undo_action->undo(context).ok());
    synchronize();
    ASSERT_TRUE(deleted.undo_action->redo(context).ok());
    synchronize();

    // A second candle exercises appearance replacement and owned light removal.
    auto edit = nw::toolset::make_object_appearance_edit(nw::kernel::runtime(), placed_handle, 384);
    ASSERT_TRUE(edit);
    auto appearance = nw::toolset::commit_object_appearance_edit(std::move(*edit), "Appearance", context);
    ASSERT_TRUE(appearance.ok()) << appearance.message;
    ASSERT_TRUE(session->refresh_live_object_visual(placed_handle));
    EXPECT_EQ(session->active_object(), placed_handle);
    expect_preserved();
    ASSERT_TRUE(appearance.undo_action->undo(context).ok());
    ASSERT_TRUE(session->refresh_live_object_visual(placed_handle));
    expect_preserved();
    ASSERT_TRUE(appearance.undo_action->redo(context).ok());
    ASSERT_TRUE(session->refresh_live_object_visual(placed_handle));
    expect_preserved();

    // Mixed overlay/model membership; Sound mode also updates its range dots
    // when the toolset marker model is unavailable in the asset fixture.
    auto* encounter = nw::kernel::objects().make<nw::Encounter>();
    ASSERT_NE(encounter, nullptr);
    area->encounters.push_back(encounter);
    ASSERT_TRUE(components.set_area(encounter->handle(), area->handle().id));
    const std::array footprint{glm::vec3{0, 0, 0}, glm::vec3{2, 0, 0}, glm::vec3{0, 2, 0}};
    ASSERT_TRUE(components.set_geometry(encounter->handle(), footprint));
    auto* sound = nw::kernel::objects().load_file<nw::Sound>("test_data/user/development/blue_bell.uts");
    ASSERT_NE(sound, nullptr);
    area->sounds.push_back(sound);
    ASSERT_TRUE(components.set_area(sound->handle(), area->handle().id));
    synchronize();
    const auto sound_models = models_for(sound->handle());
    const auto sound_dots_before = scene->sound_debug_dot_instances.size();
    ASSERT_TRUE(set_object_propset_int(sound->handle(), "nwn1.propsets.SoundState", "positional", 1));
    ASSERT_TRUE(session->refresh_live_object_visual(sound->handle()));
    if (!sound_models.empty()) { EXPECT_NE(models_for(sound->handle()), sound_models); }
    EXPECT_GT(scene->sound_debug_dot_instances.size(), sound_dots_before);
    expect_preserved();
    auto removed = nw::toolset::delete_area_objects(area->handle(), std::array{encounter->handle(), sound->handle()}, "Delete markers", context);
    ASSERT_TRUE(removed.ok()) << removed.message;
    synchronize();
    EXPECT_TRUE(std::ranges::none_of(scene->debug_shape_object_ranges, [&](const auto& row) {
        return row.object == encounter->handle() || row.object == sound->handle();
    }));
    ASSERT_TRUE(removed.undo_action->undo(context).ok());
    synchronize();

    // A missing play-preview door is repaired through the same batch visual
    // path as a Door appearance edit, without disturbing other scene owners.
    auto* door = nw::kernel::objects().load_file<nw::Door>("test_data/user/development/door_ttr_002.utd");
    ASSERT_NE(door, nullptr);
    area->doors.push_back(door);
    ASSERT_TRUE(components.set_area(door->handle(), area->handle().id));
    const std::array door_rows{door->handle()};
    ASSERT_TRUE(session->refresh_live_object_visuals(door_rows).ok());
    const auto door_models = models_for(door->handle());
    ASSERT_FALSE(door_models.empty());
    expect_preserved();
    ASSERT_TRUE(session->refresh_live_object_visual(door->handle()));
    EXPECT_NE(models_for(door->handle()), door_models);
    expect_preserved();
    synchronize();

    // Exercise owner removal even for a table light without a model-node link.
    scene->local_lights.push_back({.radius = 5.0f, .intensity = 1.0f, .source = viewer::SceneLocalLightSource::placeable_table, .object = placed_handle});
    viewer::refresh_scene_local_light_render_data(*scene);

    // Blueprint updates destroy the old handle before the renderer sees the replacement.
    auto* replacement = nw::kernel::objects().load_file<nw::Placeable>("test_data/user/development/arrowcorpse001.utp");
    ASSERT_NE(replacement, nullptr);
    ASSERT_TRUE(components.set_area(replacement->handle(), area->handle().id));
    auto member = std::ranges::find_if(area->placeables, [&](const auto* row) { return row->handle() == placed_handle; });
    ASSERT_NE(member, area->placeables.end());
    *member = replacement;
    nw::kernel::objects().destroy(placed_handle);
    synchronize();
    EXPECT_TRUE(models_for(placed_handle).empty());
    EXPECT_FALSE(models_for(replacement->handle()).empty());
    EXPECT_TRUE(std::ranges::none_of(scene->local_lights, [&](const auto& row) { return row.object == placed_handle; }));

    // Coalesced tile edits, void rows, restore, then an object compaction after
    // tile append (tile rows need not precede every object row any more).
    ASSERT_GE(area->tiles.size(), 2u);
    const auto first = area->tiles[0];
    const auto second = area->tiles[1];
    area->tiles[0].orientation = (first.orientation + 1) % 4;
    area->tiles[1].height += 1;
    synchronize();
    area->tiles[0].id = nw::kAreaTileVoidId;
    area->tiles[1].id = nw::kAreaTileVoidId;
    synchronize();
    area->tiles[0] = first;
    area->tiles[1] = second;
    synchronize();
    auto remove_replacement = nw::toolset::delete_area_objects(area->handle(), std::array{replacement->handle()}, "Delete replacement", context);
    ASSERT_TRUE(remove_replacement.ok()) << remove_replacement.message;
    synchronize();
    area->tiles[0].height += 1;
    ASSERT_TRUE(session->refresh_live_area_tiles(area->handle(), std::array<uint32_t, 1>{0}).ok());
    expect_preserved();
    const auto before_invalid = scene->static_model_instance_handles;
    area->tiles[0].id = -2;
    EXPECT_FALSE(session->synchronize_live_area(area->handle()));
    EXPECT_EQ(scene->static_model_instance_handles, before_invalid);
    area->tiles[0] = first;
    synchronize();
    session->tick(100);
    EXPECT_NE(scene->particles.front().system.emitters.front().time, playback.front().system.emitters.front().time);
}

TEST(RenderViewerPreparedDraws, WaypointBlueprintLoadsAppearanceModel)
{
    namespace viewer = nw::render::viewer;

    constexpr auto waypoint_model = "gi_waypoint02"sv;
    const nw::Resource model_resource{
        nw::Resref{waypoint_model}, nw::ResourceType::mdl};
    const std::array model_resources{model_resource};
    ASSERT_TRUE(resource_payloads_available(model_resources));

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(
        "test_data/user/development/wp_behexit001.utw"sv));

    const auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_FALSE(scene->static_models.empty());
    EXPECT_TRUE(report_has_model_name(scene->load_report, waypoint_model));
    EXPECT_EQ(scene->root_object.type, nw::ObjectType::waypoint);
    EXPECT_EQ(scene->root_object, scene->active_object);
}

TEST(RenderViewerPreparedDraws, PreviewSceneDestroysAreaRootAndContainedObjects)
{
    auto* area = nw::kernel::objects().make<nw::Area>();
    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(creature, nullptr);
    area->creatures.push_back(creature);
    const auto area_handle = area->handle();
    const auto creature_handle = creature->handle();

    {
        nw::render::viewer::PreviewScene scene;
        scene.root_object = area_handle;
        scene.active_object = creature_handle;
    }

    EXPECT_FALSE(nw::kernel::objects().valid(creature_handle));
    EXPECT_FALSE(nw::kernel::objects().valid(area_handle));
}

TEST(RenderViewerPreparedDraws, PreparedRenderModelSurfacePathSubmitsCesiumManWithoutDrops)
{
    namespace viewer = nw::render::viewer;

    const auto model_path = cesium_man_path();
    ASSERT_TRUE(std::filesystem::exists(model_path)) << model_path.string();

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    constexpr viewer::ViewerViewport viewport{
        .x = 0,
        .y = 0,
        .width = 256,
        .height = 256,
    };

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(model_path));
    std::string failure;
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    const auto& stats = session->last_frame_stats();
    EXPECT_TRUE(stats.prepared_render_model_draws_enabled);
    EXPECT_EQ(stats.render_model_animation_sample_stats.input_count, size_t{1});
    EXPECT_EQ(stats.render_model_animation_sample_stats.sampled_count, size_t{1});
    EXPECT_TRUE(stats.prepared_model_surface_stats_enabled);
    EXPECT_GT(stats.prepared_render_model_draw_count, 0u);
    EXPECT_TRUE(stats.prepared_model_surface_stats.valid());
    EXPECT_EQ(stats.prepared_model_surface_stats.render_model_draw_count,
        stats.prepared_render_model_draw_count);
    EXPECT_TRUE(stats.prepared_model_surface_material_bindings.valid());
    EXPECT_GT(stats.prepared_render_model_surface_submission.submitted_surface_count, 0u);
    EXPECT_GT(stats.prepared_render_model_surface_submission.submitted_run_count, 0u);
    EXPECT_EQ(stats.prepared_render_model_surface_submission.dropped_invalid_surface_count, 0u);
    EXPECT_TRUE(stats.prepared_render_model_surface_submission.valid());
}

TEST(RenderViewerPreparedDraws, ParticleMeshCacheImportsModernRenderModelOnce)
{
    constexpr auto model_name = "plc_cndl02"sv;
    const std::array resources{nw::Resource{model_name, nw::ResourceType::mdl}};
    ASSERT_TRUE(resource_payloads_available(resources));

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "offscreen graphics runtime unavailable";
    }

    nw::render::nwn::RenderAssetCache cache{gfx.context};
    const nw::render::ModelAssetTextureUploadDesc texture_upload{
        .ctx = gfx.context,
    };

    auto* model = cache.get_or_load_particle_mesh(model_name, texture_upload);
    EXPECT_NE(model, nullptr);
    if (model) {
        EXPECT_EQ(model->source_kind, nw::render::ModelAssetSourceKind::nwn);
        EXPECT_FALSE(model->primitives.empty());
        EXPECT_EQ(cache.get_or_load_particle_mesh("PLC_CNDL02", texture_upload), model);
    }

    const auto populated = cache.stats();
    EXPECT_EQ(populated.particle_mesh_count, 1u);
    EXPECT_GT(populated.particle_mesh_payload_bytes, 0u);

    cache.clear();
    EXPECT_TRUE(cache.stats().empty());
}

TEST(RenderViewerPreparedDraws, MeshParticlePacketSubmitsModernCachedModel)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path model_path{"test_data/user/development/plc_cndl02.mdl"};
    ASSERT_TRUE(std::filesystem::exists(model_path)) << model_path.string();
    const std::array resources{
        nw::Resource{"plc_chunk_w01"sv, nw::ResourceType::mdl},
    };
    ASSERT_TRUE(resource_payloads_available(resources));

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "offscreen graphics runtime unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_model(model_path.string()));
    ASSERT_TRUE(session->select_animation("die"));
    session->tick(33);

    constexpr viewer::ViewerViewport viewport{
        .x = 0,
        .y = 0,
        .width = 256,
        .height = 256,
    };
    std::string failure;
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;

    const auto& stats = session->last_frame_stats();
    EXPECT_GT(stats.particle_mesh_packet_count, 0u);
    EXPECT_GT(stats.particle_mesh_particle_count, 0u);
    EXPECT_EQ(stats.particle_mesh_submitted_particle_count, stats.particle_mesh_particle_count);
    EXPECT_EQ(stats.particle_mesh_dropped_particle_count, 0u);
    EXPECT_EQ(stats.particle_mesh_missing_resref_packet_count, 0u);
    EXPECT_EQ(stats.particle_mesh_missing_model_packet_count, 0u);
    EXPECT_EQ(stats.particle_mesh_invalid_particle_index_count, 0u);
    EXPECT_EQ(stats.particle_mesh_invalid_particle_data_count, 0u);

    const auto cache_stats = nw::render::render_service().asset_cache().stats();
    EXPECT_EQ(cache_stats.particle_mesh_count, 1u);
    EXPECT_GT(cache_stats.particle_mesh_payload_bytes, 0u);
}

TEST(RenderViewerPreparedDraws, NwnRenderModelLoadPathCreatesStaticRenderModelPreview)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path model_path{"test_data/user/development/test_mtr_material.mdl"};
    if (!std::filesystem::exists(model_path)) {
        GTEST_SKIP() << "development fixture unavailable: " << model_path.string();
    }

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_model(model_path.string()));

    const auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_EQ(scene->static_models.size(), 1u);
    ASSERT_EQ(scene->static_model_instance_handles.size(), 1u);

    const auto* instance = scene->static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_TRUE(instance->visible);
    EXPECT_GT(scene->static_models[0]->primitives.size(), 0u);
    ASSERT_EQ(scene->load_report.model_names.size(), 1u);
    EXPECT_EQ(scene->load_report.model_names[0], scene->static_models[0]->name);
    const auto render_model_path_event = std::find_if(
        scene->load_report.events.begin(),
        scene->load_report.events.end(),
        [](const viewer::PreviewLoadEvent& event) {
            return event.category == "nwn_render_model_path";
        });
    EXPECT_NE(render_model_path_event, scene->load_report.events.end());

    constexpr viewer::ViewerViewport viewport{
        .x = 0,
        .y = 0,
        .width = 256,
        .height = 256,
    };
    std::string failure;
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;

    const auto& stats = session->last_frame_stats();
    EXPECT_EQ(stats.model_count, 1u);
    EXPECT_TRUE(stats.prepared_render_model_draws_enabled);
    EXPECT_GT(stats.prepared_render_model_draw_count, 0u);
    EXPECT_GT(stats.prepared_render_model_surface_submission.submitted_surface_count, 0u);
}

TEST(RenderViewerPreparedDraws, NwnRenderModelLoadPathCreatesStaticRenderModelCreaturePreview)
{
    namespace viewer = nw::render::viewer;

    auto* appearance = nw::kernel::rules().appearances.get(nw::Appearance::make(23));
    if (!appearance || appearance->model_type == nw::AppearanceModelType::parts || appearance->model.empty()) {
        GTEST_SKIP() << "single-model bodak appearance unavailable";
    }
    const nw::Resource model_resource{appearance->model, nw::ResourceType::mdl};
    const std::array model_resources{model_resource};
    ASSERT_TRUE(resource_payloads_available(model_resources));

    const std::filesystem::path creature_fixture{"test_data/user/development/nw_chicken.utc"};
    if (!std::filesystem::exists(creature_fixture)) {
        GTEST_SKIP() << "development fixture unavailable: " << creature_fixture.string();
    }

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(creature_fixture.string());
    if (!creature) {
        GTEST_SKIP() << "development fixture failed to load: " << creature_fixture.string();
    }
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "appearance", *nw::Appearance::make(23)));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "wings", 1));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "tail", 0));
    for (auto& equip : creature->equipment.equips) {
        equip = nw::Resref{};
    }

    const std::filesystem::path creature_path{"tmp/render_model_single_creature.utc.json"};
    ASSERT_TRUE(creature->save(creature_path, "json"));
    nw::kernel::objects().destroy(creature->handle());

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(creature_path));

    const auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    const auto active_object = session->active_object();
    EXPECT_EQ(active_object, scene->active_object);
    EXPECT_EQ(active_object.type, nw::ObjectType::creature);
    EXPECT_TRUE(nw::kernel::objects().valid(active_object));
    ASSERT_GE(scene->static_models.size(), 1u);
    ASSERT_EQ(scene->static_model_instance_handles.size(), scene->static_models.size());
    EXPECT_EQ(scene->load_report.kind, "dynamic_creature");
    ASSERT_GE(scene->load_report.model_names.size(), 1u);
    EXPECT_EQ(scene->load_report.model_names[0], scene->static_models[0]->name);

    const auto* instance = scene->static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_TRUE(instance->visible);
    const glm::mat4 root_transform_before_refresh = instance->root_transform;

    const auto render_model_path_event = std::find_if(
        scene->load_report.events.begin(),
        scene->load_report.events.end(),
        [](const viewer::PreviewLoadEvent& event) {
            return event.category == "nwn_render_model_path";
        });
    EXPECT_NE(render_model_path_event, scene->load_report.events.end());
    const auto skipped_addons_event = std::find_if(
        scene->load_report.events.begin(),
        scene->load_report.events.end(),
        [](const viewer::PreviewLoadEvent& event) {
            return event.category == "nwn_render_model_creature_addons"
                && event.severity == viewer::PreviewLoadEventSeverity::warning;
        });
    const bool common_addon_attached = scene->static_models.size() > 1 && !scene->model_attachments.empty();
    EXPECT_TRUE(common_addon_attached || skipped_addons_event != scene->load_report.events.end());

    constexpr viewer::ViewerViewport viewport{
        .x = 0,
        .y = 0,
        .width = 256,
        .height = 256,
    };
    std::string failure;
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;

    const auto& stats = session->last_frame_stats();
    EXPECT_EQ(stats.model_count, scene->static_models.size());
    EXPECT_TRUE(stats.prepared_render_model_draws_enabled);
    EXPECT_GT(stats.prepared_render_model_draw_count, 0u);

    ASSERT_TRUE(session->fit_to_scene(viewport));
    const glm::mat4 fitted_view = session->camera().get_view_matrix();
    session->camera().pan(32.0f, 16.0f);
    const glm::mat4 edited_view = session->camera().get_view_matrix();
    EXPECT_NE(edited_view, fitted_view);
    const auto* scene_before_refresh = session->scene();
    ASSERT_TRUE(session->refresh_live_object_visual(active_object));
    EXPECT_EQ(session->scene(), scene_before_refresh);
    EXPECT_LT(max_abs_matrix_delta(session->camera().get_view_matrix(), edited_view), 1.0e-5f);
    EXPECT_EQ(session->active_object(), active_object);
    const auto* instance_after_refresh = session->scene()->static_model_instance(0);
    ASSERT_NE(instance_after_refresh, nullptr);
    EXPECT_LT(max_abs_matrix_delta(
                  instance_after_refresh->root_transform,
                  root_transform_before_refresh),
        1.0e-5f);
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    ASSERT_TRUE(session->rebuild_live_object(active_object));
    // Rebuilding refits from a freshly primed animated model. Its sampled
    // bounds may move by a small amount, so test stable framing rather than
    // byte-identical floating-point matrices.
    EXPECT_LT(max_abs_matrix_delta(session->camera().get_view_matrix(), fitted_view), 5.0e-3f);

    session.reset();
    EXPECT_FALSE(nw::kernel::objects().valid(active_object));
}

TEST(RenderViewerPreparedDraws, CreatureVisualBatchesPreserveModelsWithoutNativeObjects)
{
    namespace viewer = nw::render::viewer;
    // Development overrides include synthetic rigs and cloak-table rows.
    // Compare against the complete installed assets for this acceptance test.
    const auto install = nw::kernel::config().install_path();
    nw::kernel::services().shutdown();
    nw::kernel::config().set_paths(install, "tmp/creature_visual_render_user");
    nw::kernel::services().start();
    auto& objects = nw::kernel::objects();
    const auto initial_count = objects.object_count();
    auto* creature = objects.load_file<nw::Creature>("test_data/user/development/drorry.utc.json");
    ASSERT_NE(creature, nullptr);
    nw::toolset::ObjectDocument owner;
    ASSERT_TRUE(owner.adopt(creature->handle()));
    auto* cloak = rollnw::tests::make_item_from_gff({
        .base_item = nw::BaseItem::make(80),
        .model_shape = rollnw::tests::TestItemModelShape::layered,
        .model_parts = {1, 0, 0},
        .model_colors = {11, 12, 13, 14, 15, 16},
    });
    ASSERT_NE(cloak, nullptr);
    nw::toolset::ObjectDocument cloak_owner;
    ASSERT_TRUE(cloak_owner.adopt(cloak->handle()));
    ASSERT_TRUE(cloak->instantiate());
    ASSERT_TRUE(nwn1::equip_item(creature, cloak, nw::EquipIndex::cloak));
    const auto cloak_handle = cloak_owner.release(); // The creature now owns the equipped item.
    const auto* initial_visual = objects.components().find_visual(creature->handle());
    ASSERT_NE(initial_visual, nullptr);
    const auto initial_cloak = std::ranges::find(initial_visual->models,
        static_cast<int32_t>(nw::EquipIndex::cloak), &nw::ObjectVisualModel::slot);
    ASSERT_NE(initial_cloak, initial_visual->models.end());
    if (!resource_payloads_available(std::array{
            nw::Resource{initial_cloak->model, nw::ResourceType::mdl},
            nw::Resource{initial_cloak->plt_texture, nw::ResourceType::plt}})) {
        GTEST_SKIP() << "complete installed cloak assets unavailable";
    }

    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto& resources = *device.preview_resources();
    const auto reference = viewer::build_live_object_scene(resources, creature->handle(), "native reference", {});
    ASSERT_TRUE(reference);
    ASSERT_GT(reference->model_attachments.size(), 0u);
    const auto* prepared = objects.components().find_visual(creature->handle());
    ASSERT_NE(prepared, nullptr);
    std::array visuals{*prepared, *prepared};
    RecordProperty("native_objects", static_cast<int>(objects.object_count() - initial_count));
    RecordProperty("visual_models", static_cast<int>(prepared->models.size()));
    RecordProperty("render_models", static_cast<int>(reference->static_models.size()));
    RecordProperty("attachments", static_cast<int>(reference->model_attachments.size()));
    const auto cloak_row = std::ranges::find(visuals[0].models,
        static_cast<int32_t>(nw::EquipIndex::cloak), &nw::ObjectVisualModel::slot);
    ASSERT_NE(cloak_row, visuals[0].models.end());
    ASSERT_FALSE(cloak_row->model.empty());
    ASSERT_TRUE(std::ranges::any_of(reference->static_models,
        [&](const auto& model) { return model->name == cloak_row->model.view(); }));

    owner.reset();
    EXPECT_FALSE(objects.valid(visuals[0].owner));
    EXPECT_FALSE(objects.valid(cloak_handle));
    ASSERT_EQ(objects.object_count(), initial_count);

    std::array<std::unique_ptr<viewer::PreviewScene>, 2> scenes;
    std::string diagnostic;
    const std::array selections{nw::CreatureModelSelection{visuals[0].appearance, visuals[0].body_variant},
        nw::CreatureModelSelection{visuals[1].appearance, visuals[1].body_variant}};
    std::array<nw::CreatureModelBinding, 2> bindings;
    ASSERT_TRUE(viewer::prepare_creature_models(selections, bindings, diagnostic)) << diagnostic;
    {
        auto& appearance = nw::kernel::rules().appearances.entries[static_cast<size_t>(visuals[0].appearance)];
        const auto original = appearance;
        auto restore = scope_exit([&] { appearance = original; });
        appearance.model = {}; // A repeated profile lookup would now reject.
        ASSERT_TRUE(viewer::build_creature_visual_scenes(resources, visuals, bindings, scenes, diagnostic)) << diagnostic;
    }
    EXPECT_EQ(objects.object_count(), initial_count);
    for (const auto& scene : scenes) {
        ASSERT_TRUE(scene);
        EXPECT_EQ(scene->root_object, nw::ObjectHandle{});
        EXPECT_EQ(scene->active_object, nw::ObjectHandle{});
        EXPECT_FALSE(scene->owns_root_object);
        EXPECT_EQ(scene->hold_animation, visuals[0].hold_animation.view());
        EXPECT_EQ(scene->model_palette_rows, reference->model_palette_rows);
        ASSERT_EQ(scene->static_models.size(), reference->static_models.size());
        ASSERT_EQ(scene->model_attachments.size(), reference->model_attachments.size());
        for (size_t index = 0; index < scene->static_models.size(); ++index) {
            SCOPED_TRACE(index);
            const auto& model = *scene->static_models[index];
            const auto& expected = *reference->static_models[index];
            EXPECT_EQ(model.name, expected.name);
            EXPECT_EQ(model.primitives.size(), expected.primitives.size());
            EXPECT_EQ(model.materials.size(), expected.materials.size());
            const auto* instance = scene->static_model_instance(index);
            const auto* expected_instance = reference->static_model_instance(index);
            ASSERT_NE(instance, nullptr);
            ASSERT_NE(expected_instance, nullptr);
            EXPECT_EQ(instance->visible, expected_instance->visible);
            ASSERT_EQ(instance->material_override_handles.size(), expected_instance->material_override_handles.size());
            for (size_t material = 0; material < instance->material_override_handles.size(); ++material) {
                const auto* actual = scene->material_overrides.get(instance->material_override_handles[material]);
                const auto* expected_material = reference->material_overrides.get(expected_instance->material_override_handles[material]);
                ASSERT_EQ(actual != nullptr, expected_material != nullptr);
                if (!actual) { continue; }
                EXPECT_EQ(actual->material.plt_enabled, expected_material->material.plt_enabled);
                EXPECT_EQ(actual->material.plt_colors0, expected_material->material.plt_colors0);
                EXPECT_EQ(actual->material.plt_colors1, expected_material->material.plt_colors1);
                EXPECT_EQ(actual->material.plt_colors2, expected_material->material.plt_colors2);
            }
        }
        for (size_t index = 0; index < scene->model_attachments.size(); ++index) {
            SCOPED_TRACE(index);
            const auto& actual = scene->model_attachments[index];
            const auto& expected = reference->model_attachments[index];
            EXPECT_EQ(scene->model_instances.get(actual.owner_instance_handle)->render_model_index,
                reference->model_instances.get(expected.owner_instance_handle)->render_model_index);
            EXPECT_EQ(scene->model_instances.get(actual.child_instance_handle)->render_model_index,
                reference->model_instances.get(expected.child_instance_handle)->render_model_index);
            EXPECT_EQ(actual.owner_socket_index, expected.owner_socket_index);
            EXPECT_EQ(actual.child_source_socket_index, expected.child_source_socket_index);
            EXPECT_EQ(actual.child_local_transform, expected.child_local_transform);
            EXPECT_EQ(actual.child_root_bind_translation, expected.child_root_bind_translation);
            EXPECT_EQ(actual.child_local_scale, expected.child_local_scale);
            EXPECT_EQ(actual.orientation, expected.orientation);
            EXPECT_EQ(actual.source_offset, expected.source_offset);
        }
    }

    // Slot visibility is supplied by the rows, including when no native owner exists.
    for (auto& visual : visuals) {
        for (auto& row : visual.models) {
            if (row.kind == nw::ObjectVisualModelKind::item_model
                || row.slot == static_cast<int32_t>(nw::EquipIndex::cloak)) {
                row.flags |= nw::ObjectVisualModelFlags::hidden_in_toolset;
            }
        }
    }
    ASSERT_TRUE(viewer::build_creature_visual_scenes(resources, visuals, scenes, diagnostic)) << diagnostic;
    EXPECT_LT(scenes[0]->model_attachments.size(), reference->model_attachments.size());
    EXPECT_FALSE(std::ranges::any_of(scenes[0]->static_models,
        [&](const auto& model) { return model->name == cloak_row->model.view(); }));
    ASSERT_TRUE(viewer::build_creature_visual_scenes(resources, visuals, scenes, diagnostic,
        {.visual_render_mode = nw::ObjectVisualRenderMode::game}))
        << diagnostic;
    EXPECT_EQ(scenes[0]->model_attachments.size(), reference->model_attachments.size());
    EXPECT_EQ(scenes[0]->static_models.size(), reference->static_models.size());
    EXPECT_EQ(objects.object_count(), initial_count);
}

TEST(RenderViewerPreparedDraws, CreatureVisualBatchesPreserveOutputsOnFailure)
{
    namespace viewer = nw::render::viewer;
    auto& objects = nw::kernel::objects();
    auto* creature = objects.load_file<nw::Creature>("test_data/user/development/drorry.utc.json");
    ASSERT_NE(creature, nullptr);
    nw::toolset::ObjectDocument owner;
    ASSERT_TRUE(owner.adopt(creature->handle()));
    const auto* prepared = objects.components().find_visual(creature->handle());
    ASSERT_NE(prepared, nullptr);
    const std::array visuals{*prepared, *prepared};
    owner.reset();
    const auto native_count = objects.object_count();

    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto& resources = *device.preview_resources();
    std::array<std::unique_ptr<viewer::PreviewScene>, 2> scenes;
    std::string diagnostic;
    ASSERT_TRUE(viewer::build_creature_visual_scenes(resources, {}, {}, diagnostic));
    ASSERT_TRUE(viewer::build_creature_visual_scenes(resources, visuals, scenes, diagnostic)) << diagnostic;
    const std::array original{scenes[0].get(), scenes[1].get()};
    EXPECT_FALSE(viewer::build_creature_visual_scenes(resources, visuals, std::span{scenes}.first(1), diagnostic));
    EXPECT_FALSE(diagnostic.empty());
    EXPECT_EQ(scenes[0].get(), original[0]);
    EXPECT_EQ(scenes[1].get(), original[1]);
    for (int failure = 0; failure < 4; ++failure) {
        SCOPED_TRACE(failure);
        auto invalid = visuals;
        ASSERT_FALSE(invalid[1].models.empty());
        switch (failure) {
        case 0:
            invalid[1].base_plt_color_mask = UINT32_MAX;
            break;
        case 1:
            invalid[1].models[0].flags = UINT32_MAX;
            break;
        case 2:
            invalid[1].models[0].plt_color_mask = UINT32_MAX;
            break;
        case 3:
            invalid[1].appearance = -1;
            break; // Rejected before scene assembly.
        }
        EXPECT_FALSE(viewer::build_creature_visual_scenes(resources, invalid, scenes, diagnostic));
        EXPECT_FALSE(diagnostic.empty());
        EXPECT_EQ(scenes[0].get(), original[0]);
        EXPECT_EQ(scenes[1].get(), original[1]);
        EXPECT_EQ(objects.object_count(), native_count);
    }
}

TEST(RenderViewerPreparedDraws, NwnRenderModelLoadPathAttachesEquippedHandItems)
{
    namespace viewer = nw::render::viewer;

    auto* appearance = nw::kernel::rules().appearances.get(nw::Appearance::make(23));
    if (!appearance || appearance->model_type == nw::AppearanceModelType::parts || appearance->model.empty()) {
        GTEST_SKIP() << "single-model bodak appearance unavailable";
    }
    const nw::Resource model_resource{appearance->model, nw::ResourceType::mdl};
    const std::array model_resources{model_resource};
    ASSERT_TRUE(resource_payloads_available(model_resources));

    constexpr auto item_resref = "nw_wswbs001"sv;
    auto* item = nw::kernel::objects().load<nw::Item>(item_resref);
    if (!item) {
        GTEST_SKIP() << "test hand item unavailable";
    }
    const auto item_models = item_model_resrefs_for_test(*item);
    if (item_models.empty()) {
        GTEST_SKIP() << "test hand item has no model parts";
    }
    for (const auto& item_model : item_models) {
        ASSERT_GT(nw::kernel::resman()
                      .demand({nw::Resref{item_model}, nw::ResourceType::mdl})
                      .bytes.size(),
            0u)
            << "test hand item model unavailable: " << item_model;
    }

    auto* creature = nw::kernel::objects().load<nw::Creature>("nw_chicken"sv);
    if (!creature) {
        GTEST_SKIP() << "nw_chicken creature blueprint unavailable";
    }
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "appearance", *nw::Appearance::make(23)));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "wings", 0));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "tail", 0));
    for (auto& equip : creature->equipment.equips) {
        equip = nw::Resref{};
    }
    creature->equipment.equips[static_cast<size_t>(nw::EquipIndex::righthand)] = nw::Resref{item_resref};

    std::filesystem::create_directories("tmp");
    const std::filesystem::path creature_path{"tmp/render_model_single_creature_hand_item.utc.json"};
    ASSERT_TRUE(creature->save(creature_path, "json"));
    nw::kernel::objects().destroy(creature->handle());

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(creature_path));

    auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_EQ(scene->static_models.size(), item_models.size() + 1u);
    ASSERT_EQ(scene->static_model_instance_handles.size(), scene->static_models.size());
    ASSERT_EQ(scene->model_attachments.size(), item_models.size());

    for (size_t i = 0; i < scene->model_attachments.size(); ++i) {
        const auto& binding = scene->model_attachments[i];
        EXPECT_EQ(binding.owner_instance_handle, scene->static_model_instance_handles[0]);
        EXPECT_EQ(binding.child_instance_handle, scene->static_model_instance_handles[i + 1u]);
        const auto* owner = scene->model_instances.get(binding.owner_instance_handle);
        ASSERT_NE(owner, nullptr);
        EXPECT_EQ(owner->render_model_index, 0u);
        const auto* child = scene->model_instances.get(binding.child_instance_handle);
        ASSERT_NE(child, nullptr);
        EXPECT_EQ(child->render_model_index, static_cast<uint32_t>(i + 1u));
        EXPECT_NE(binding.owner_socket_index, nw::render::kInvalidModelNodeIndex);
        EXPECT_FLOAT_EQ(binding.child_local_scale, 1.0f);
    }

    const auto sync_stats = viewer::sync_model_instance_runtime_state(*scene);
    EXPECT_EQ(sync_stats.render_model_attachment_binding_count, item_models.size());
    EXPECT_EQ(sync_stats.render_model_attachment_root_resolved_count, item_models.size());
    EXPECT_EQ(sync_stats.render_model_attachment_root_failed_count, 0u);
}

TEST(RenderViewerPreparedDraws, NwnRenderModelDynamicSkinnedCreatureSamplesSkinMatricesAndParticles)
{
    namespace viewer = nw::render::viewer;

    auto* appearance = nw::kernel::rules().appearances.get(nw::Appearance::make(413));
    if (!appearance || appearance->model_type == nw::AppearanceModelType::parts || appearance->model.empty()) {
        GTEST_SKIP() << "single-model mindflayer appearance unavailable";
    }
    const nw::Resource model_resource{appearance->model, nw::ResourceType::mdl};
    const std::array model_resources{model_resource};
    ASSERT_TRUE(resource_payloads_available(model_resources));

    auto* creature = nw::kernel::objects().load<nw::Creature>("nw_chicken"sv);
    if (!creature) {
        GTEST_SKIP() << "nw_chicken creature blueprint unavailable";
    }
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "appearance", *nw::Appearance::make(413)));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "wings", 0));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "tail", 0));
    for (auto& equip : creature->equipment.equips) {
        equip = nw::Resref{};
    }

    std::filesystem::create_directories("tmp");
    const std::filesystem::path creature_path{"tmp/render_model_skinned_mindflayer.utc.json"};
    ASSERT_TRUE(creature->save(creature_path, "json"));
    nw::kernel::objects().destroy(creature->handle());

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(creature_path));

    const auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_GE(scene->static_models.size(), 1u);
    ASSERT_EQ(scene->static_model_instance_handles.size(), scene->static_models.size());

    const auto* model = scene->static_models.front().get();
    ASSERT_NE(model, nullptr);
    EXPECT_TRUE(std::any_of(model->primitives.begin(), model->primitives.end(), [](const auto& primitive) {
        return primitive.skinned;
    }));
    EXPECT_GT(model->particle_systems.size(), 0u);

    const auto* instance = scene->static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_TRUE(instance->animation.enabled);
    EXPECT_TRUE(instance->animation.backend);
    const auto cpause1 = std::find_if(model->animations.begin(), model->animations.end(), [](const auto& clip) {
        return clip.name == "cpause1";
    });
    ASSERT_NE(cpause1, model->animations.end());
    EXPECT_EQ(instance->animation.clip, static_cast<uint32_t>(std::distance(model->animations.begin(), cpause1)));
    EXPECT_FLOAT_EQ(instance->animation.time, 0.033f);
    EXPECT_GT(scene->particles.size(), 0u);

    constexpr viewer::ViewerViewport viewport{
        .x = 0,
        .y = 0,
        .width = 256,
        .height = 256,
    };
    std::string failure;
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;

    const auto& stats = session->last_frame_stats();
    EXPECT_EQ(stats.model_count, scene->static_models.size());
    EXPECT_GT(stats.render_model_animation_sample_stats.input_count, 0u);
    EXPECT_GT(stats.render_model_animation_sample_stats.sampled_count, 0u);
    EXPECT_EQ(stats.render_model_animation_sample_stats.invalid_skeleton_count, 0u);
    EXPECT_EQ(stats.render_model_animation_sample_stats.failed_sample_count, 0u);
    EXPECT_GT(stats.prepared_render_model_skin_table_stats.render_model_skinned_surface_count, 0u);
    EXPECT_EQ(stats.prepared_render_model_skin_table_stats.assigned_surface_count,
        stats.prepared_render_model_skin_table_stats.render_model_skinned_surface_count);
    EXPECT_EQ(stats.prepared_render_model_skin_table_stats.bind_pose_fallback_surface_count, 0u);
    EXPECT_EQ(stats.prepared_render_model_skin_table_stats.invalid_skin_index_count, 0u);
    EXPECT_GT(stats.particle_system_count, 0u);
}

TEST(RenderViewerPreparedDraws, NwnRenderModelLoadPathAssemblesHumanoidCreature)
{
    namespace viewer = nw::render::viewer;

    const std::array model_resources{
        nw::Resource{"pfh0"sv, nw::ResourceType::mdl},
        nw::Resource{"pfh0_head001"sv, nw::ResourceType::mdl},
        nw::Resource{"pfh0_pelvis001"sv, nw::ResourceType::mdl},
        nw::Resource{"pfh0_chest001"sv, nw::ResourceType::mdl},
    };
    ASSERT_TRUE(resource_payloads_available(model_resources));

    auto* appearance = nw::kernel::rules().appearances.get(nw::Appearance::make(6));
    if (!appearance || appearance->model_type != nw::AppearanceModelType::parts) {
        GTEST_SKIP() << "humanoid human appearance unavailable";
    }
    auto* replacement_appearance = nw::kernel::rules().appearances.get(
        nw::Appearance::make(23));
    if (!replacement_appearance
        || replacement_appearance->model_type == nw::AppearanceModelType::parts
        || replacement_appearance->model.empty()) {
        GTEST_SKIP() << "single-model bodak appearance unavailable";
    }
    const std::array replacement_resources{
        nw::Resource{replacement_appearance->model, nw::ResourceType::mdl},
    };
    ASSERT_TRUE(resource_payloads_available(replacement_resources));

    const std::filesystem::path creature_fixture{"test_data/user/development/nw_chicken.utc"};
    if (!std::filesystem::exists(creature_fixture)) {
        GTEST_SKIP() << "development fixture unavailable: " << creature_fixture.string();
    }

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(creature_fixture.string());
    if (!creature) {
        GTEST_SKIP() << "development fixture failed to load: " << creature_fixture.string();
    }
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "appearance", *nw::Appearance::make(6)));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "body_part_head", 1));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "body_part_pelvis", 1));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "body_part_torso", 1));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "wings", 0));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "tail", 0));
    for (auto& equip : creature->equipment.equips) {
        equip = nw::Resref{};
    }

    const std::filesystem::path creature_path{"tmp/render_model_humanoid_creature.utc.json"};
    std::filesystem::create_directories(creature_path.parent_path());
    ASSERT_TRUE(creature->save(creature_path, "json"));
    nw::kernel::objects().destroy(creature->handle());

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(creature_path));

    const auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_GE(scene->static_models.size(), 4u);
    ASSERT_EQ(scene->static_model_instance_handles.size(), scene->static_models.size());

    const auto* base_rig = scene->static_models.front().get();
    const auto* base_rig_instance = scene->static_model_instance(0);
    ASSERT_NE(base_rig, nullptr);
    ASSERT_NE(base_rig_instance, nullptr);
    const glm::mat4 root_transform_before_refresh = base_rig_instance->root_transform;
    EXPECT_FALSE(base_rig_instance->visible);
    EXPECT_TRUE(base_rig_instance->scene_animation_enabled);
    EXPECT_TRUE(base_rig_instance->animation.enabled);
    EXPECT_TRUE(base_rig->primitives.empty());

    size_t body_attachment_count = 0;
    std::vector<glm::mat4> body_attachment_roots;
    for (const auto& binding : scene->model_attachments) {
        if (binding.owner_instance_handle != scene->static_model_instance_handles.front()) {
            continue;
        }
        const auto* child = scene->model_instances.get(binding.child_instance_handle);
        ASSERT_NE(child, nullptr);
        ASSERT_LT(child->render_model_index, scene->static_models.size());
        EXPECT_FALSE(child->scene_animation_enabled);
        EXPECT_FALSE(child->animation.enabled);
        body_attachment_roots.push_back(child->root_transform);
        ++body_attachment_count;
    }
    EXPECT_GE(body_attachment_count, 3u);

    const auto fallback_event = std::find_if(
        scene->load_report.events.begin(),
        scene->load_report.events.end(),
        [](const viewer::PreviewLoadEvent& event) {
            return event.category == "nwn_render_model_humanoid_fallback"
                && event.severity == viewer::PreviewLoadEventSeverity::warning;
        });
    EXPECT_EQ(fallback_event, scene->load_report.events.end());

    constexpr viewer::ViewerViewport viewport{
        .x = 0,
        .y = 0,
        .width = 256,
        .height = 256,
    };
    std::string failure;
    ASSERT_TRUE(session->select_animation("walk"));
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure, 100)) << failure;

    std::vector<glm::mat4> rendered_attachment_roots;
    rendered_attachment_roots.reserve(body_attachment_count);
    for (const auto& binding : scene->model_attachments) {
        if (binding.owner_instance_handle != scene->static_model_instance_handles.front()) {
            continue;
        }
        const auto* child = scene->model_instances.get(binding.child_instance_handle);
        ASSERT_NE(child, nullptr);
        rendered_attachment_roots.push_back(child->root_transform);
    }
    ASSERT_EQ(rendered_attachment_roots.size(), body_attachment_roots.size());

    const auto resync_stats = viewer::sync_model_instance_runtime_state(*session->scene());
    EXPECT_EQ(resync_stats.render_model_attachment_root_failed_count, 0u);
    bool animated_attachment_moved = false;
    size_t body_attachment_index = 0;
    for (const auto& binding : scene->model_attachments) {
        if (binding.owner_instance_handle != scene->static_model_instance_handles.front()) {
            continue;
        }
        const auto* child = scene->model_instances.get(binding.child_instance_handle);
        ASSERT_NE(child, nullptr);
        ASSERT_LT(body_attachment_index, rendered_attachment_roots.size());
        EXPECT_LT(
            max_abs_matrix_delta(child->root_transform, rendered_attachment_roots[body_attachment_index]),
            1.0e-5f);
        animated_attachment_moved = animated_attachment_moved
            || max_abs_matrix_delta(
                   rendered_attachment_roots[body_attachment_index],
                   body_attachment_roots[body_attachment_index])
                > 1.0e-4f;
        ++body_attachment_index;
    }
    EXPECT_TRUE(animated_attachment_moved);

    const auto& stats = session->last_frame_stats();
    EXPECT_EQ(stats.model_count, scene->static_models.size());
    EXPECT_GT(stats.prepared_render_model_draw_count, 0u);

    const auto active_object = session->active_object();
    auto* active_creature = nw::kernel::objects().get<nw::Creature>(active_object);
    ASSERT_NE(active_creature, nullptr);
    ASSERT_TRUE(session->fit_to_scene(viewport));
    session->camera().orbit(35.0f, -7.0f);
    const glm::mat4 camera_before_refresh = session->camera().get_view_matrix();
    const std::string model_name_before_refresh = scene->static_models.front()->name;
    auto appearance_edit = nw::toolset::make_object_appearance_edit(
        nw::kernel::runtime(), active_object, *nw::Appearance::make(23));
    ASSERT_TRUE(appearance_edit);
    const auto appearance_result = nw::toolset::apply_object_appearance_edit(
        nw::kernel::runtime(), *appearance_edit, nw::toolset::ObjectEditDirection::forward);
    ASSERT_TRUE(appearance_result.ok()) << appearance_result.diagnostic;
    ASSERT_TRUE(session->refresh_live_object_visual(active_object));
    EXPECT_EQ(session->scene(), scene);
    EXPECT_LT(max_abs_matrix_delta(
                  session->camera().get_view_matrix(), camera_before_refresh),
        1.0e-5f);
    ASSERT_FALSE(scene->static_models.empty());
    EXPECT_NE(scene->static_models.front()->name, model_name_before_refresh);
    const auto* root_after_refresh = scene->static_model_instance(0);
    ASSERT_NE(root_after_refresh, nullptr);
    EXPECT_LT(max_abs_matrix_delta(
                  root_after_refresh->root_transform,
                  root_transform_before_refresh),
        1.0e-5f);
}

TEST(RenderViewerPreparedDraws, NwnRenderModelLoadPathKeepsSideSpecificThighAttachments)
{
    namespace viewer = nw::render::viewer;

    auto* module = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false);
    if (!module) {
        GTEST_SKIP() << "DockerDemo module fixture unavailable";
    }

    const std::array required_resources{
        nw::Resource{"pma0"sv, nw::ResourceType::mdl},
        nw::Resource{"pma0_legl004"sv, nw::ResourceType::mdl},
        nw::Resource{"pma0_legr004"sv, nw::ResourceType::mdl},
        nw::Resource{"pmh0_legl004"sv, nw::ResourceType::plt},
        nw::Resource{"pmh0_legr004"sv, nw::ResourceType::plt},
    };
    ASSERT_TRUE(resource_payloads_available(required_resources));

    const std::filesystem::path creature_path{"test_data/user/development/drorry.utc.json"};
    if (!std::filesystem::exists(creature_path)) {
        GTEST_SKIP() << "development fixture unavailable: " << creature_path.string();
    }

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(creature_path));

    const auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_FALSE(scene->static_models.empty());
    ASSERT_FALSE(scene->static_model_instance_handles.empty());

    const auto* owner = scene->static_models.front().get();
    ASSERT_NE(owner, nullptr);
    const uint32_t left_thigh_socket = owner->socket_index("lthigh_g");
    const uint32_t right_thigh_socket = owner->socket_index("rthigh_g");
    ASSERT_NE(left_thigh_socket, nw::render::kInvalidModelNodeIndex);
    ASSERT_NE(right_thigh_socket, nw::render::kInvalidModelNodeIndex);

    using AttachedModel = std::pair<const nw::render::RenderModel*, const nw::render::ModelInstance*>;
    const auto model_at_socket = [scene](uint32_t socket) -> AttachedModel {
        for (const auto& binding : scene->model_attachments) {
            if (binding.owner_instance_handle != scene->static_model_instance_handles.front()
                || binding.owner_socket_index != socket) {
                continue;
            }
            const auto* child = scene->model_instances.get(binding.child_instance_handle);
            if (!child || child->render_model_index >= scene->static_models.size()) {
                return {};
            }
            return {scene->static_models[child->render_model_index].get(), child};
        }
        return {};
    };

    const auto assert_plt_material = [scene](const AttachedModel& attached) {
        const auto [model, instance] = attached;
        ASSERT_NE(model, nullptr);
        ASSERT_NE(instance, nullptr);
        ASSERT_EQ(model->materials.size(), 1u);
        EXPECT_TRUE(model->materials[0].albedo_uses_plt);
        EXPECT_TRUE(nw::gfx::bindless_texture_index_valid(model->materials[0].albedo_index));
        ASSERT_EQ(instance->material_override_handles.size(), 1u);
        const auto* material_override = scene->material_overrides.get(instance->material_override_handles[0]);
        ASSERT_NE(material_override, nullptr);
        EXPECT_TRUE(material_override->material.albedo_uses_plt);
        EXPECT_TRUE(material_override->material.plt_enabled);
    };

    const auto left_thigh = model_at_socket(left_thigh_socket);
    ASSERT_NE(left_thigh.first, nullptr);
    EXPECT_EQ(left_thigh.first->name, "pma0_legl004");
    assert_plt_material(left_thigh);

    const auto right_thigh = model_at_socket(right_thigh_socket);
    ASSERT_NE(right_thigh.first, nullptr);
    EXPECT_EQ(right_thigh.first->name, "pma0_legr004");
    assert_plt_material(right_thigh);
}

TEST(RenderViewerPreparedDraws, HumanoidCreatureWingAndTailUseAnimatedSocketAttachments)
{
    namespace viewer = nw::render::viewer;

    auto* appearance = nw::kernel::rules().appearances.get(nw::Appearance::make(6));
    if (!appearance || appearance->model_type != nw::AppearanceModelType::parts) {
        GTEST_SKIP() << "humanoid human appearance unavailable";
    }

    std::array<nw::Resource, 2> attachment_resources{};
    size_t attachment_resource_count = 0;
    for (const std::string_view table_name : {"wingmodel"sv, "tailmodel"sv}) {
        auto* table = nw::kernel::twodas().get(table_name);
        std::string model_name;
        if (!table || !table->get_to(1u, "MODEL", model_name) || model_name.empty()) {
            GTEST_SKIP() << table_name << " row 1 model unavailable";
        }
        attachment_resources[attachment_resource_count++] = {model_name, nw::ResourceType::mdl};
    }
    ASSERT_EQ(attachment_resource_count, attachment_resources.size());
    ASSERT_TRUE(resource_payloads_available(attachment_resources));

    const std::filesystem::path creature_fixture{"test_data/user/development/nw_chicken.utc"};
    if (!std::filesystem::exists(creature_fixture)) {
        GTEST_SKIP() << "development fixture unavailable: " << creature_fixture.string();
    }

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(creature_fixture.string());
    if (!creature) {
        GTEST_SKIP() << "development fixture failed to load: " << creature_fixture.string();
    }
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "appearance", *nw::Appearance::make(6)));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "body_part_head", 1));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "body_part_pelvis", 1));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "body_part_torso", 1));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "wings", 1));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "tail", 1));
    for (auto& equip : creature->equipment.equips) {
        equip = nw::Resref{};
    }

    std::filesystem::create_directories("tmp");
    const std::filesystem::path creature_path{"tmp/animated_humanoid_accessories.utc.json"};
    ASSERT_TRUE(creature->save(creature_path, "json"));
    nw::kernel::objects().destroy(creature->handle());

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_object_file(creature_path));

    auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_GE(scene->static_models.size(), 6u);
    ASSERT_EQ(scene->static_model_instance_handles.size(), scene->static_models.size());

    const auto* owner = scene->static_models[0].get();
    ASSERT_NE(owner, nullptr);
    const uint32_t wing_socket = owner->socket_index("wings");
    const uint32_t tail_socket = owner->socket_index("tail");
    ASSERT_NE(wing_socket, nw::render::kInvalidModelNodeIndex);
    ASSERT_NE(tail_socket, nw::render::kInvalidModelNodeIndex);

    struct AnimatedAttachment {
        uint32_t model_index = 0;
        float animation_time = 0.0f;
    };
    std::array<AnimatedAttachment, 2> animated_attachments{};
    size_t animated_attachment_count = 0;
    for (const auto& binding : scene->model_attachments) {
        if (binding.owner_instance_handle != scene->static_model_instance_handles[0]
            || (binding.owner_socket_index != wing_socket && binding.owner_socket_index != tail_socket)) {
            continue;
        }

        ASSERT_LT(animated_attachment_count, animated_attachments.size());
        const auto* child_instance = scene->model_instances.get(binding.child_instance_handle);
        ASSERT_NE(child_instance, nullptr);
        ASSERT_LT(child_instance->render_model_index, scene->static_models.size());

        const auto* child = scene->static_models[child_instance->render_model_index].get();
        ASSERT_NE(child, nullptr);
        EXPECT_TRUE(child_instance->scene_animation_enabled);
        EXPECT_TRUE(child_instance->animation.enabled);
        ASSERT_LT(child_instance->animation.clip, child->animations.size());
        EXPECT_EQ(child->animations[child_instance->animation.clip].name,
            binding.owner_socket_index == wing_socket ? "default" : "pause1");
        EXPECT_EQ(binding.source_offset,
            nw::render::ModelAttachmentSourceOffsetPolicy::socket_bind);

        animated_attachments[animated_attachment_count++] = {
            .model_index = child_instance->render_model_index,
            .animation_time = child_instance->animation.time,
        };
    }
    ASSERT_EQ(animated_attachment_count, animated_attachments.size());

    const auto sync_stats = viewer::sync_model_instance_runtime_state(*scene);
    EXPECT_EQ(sync_stats.render_model_attachment_root_failed_count, 0u);

    session->tick(137);
    for (const auto& attachment : animated_attachments) {
        const auto* instance = scene->static_model_instance(attachment.model_index);
        ASSERT_NE(instance, nullptr);
        EXPECT_NEAR(instance->animation.time, attachment.animation_time + 0.137f, 1.0e-5f);
    }
}

TEST(RenderViewerPreparedDraws, NwnRenderModelUnsupportedDanglyDeformersRenderStatic)
{
    namespace viewer = nw::render::viewer;

    const std::array resources{
        nw::Resource{"c_aribeth"sv, nw::ResourceType::mdl},
    };
    ASSERT_TRUE(resource_payloads_available(resources));

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_model("c_aribeth"));

    const auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_EQ(scene->static_models.size(), 1u);
    ASSERT_EQ(scene->static_model_instance_handles.size(), scene->static_models.size());

    const auto static_deformer_event = std::find_if(
        scene->load_report.events.begin(),
        scene->load_report.events.end(),
        [](const viewer::PreviewLoadEvent& event) {
            return event.category == "nwn_render_model_static_deformer"
                && event.severity == viewer::PreviewLoadEventSeverity::warning;
        });
    EXPECT_NE(static_deformer_event, scene->load_report.events.end());
}

TEST(RenderViewerPreparedDraws, NwnRenderModelLoadPathCanSampleNamedAnimation)
{
    namespace viewer = nw::render::viewer;

    const std::filesystem::path model_path{"test_data/user/development/c_bodak.mdl"};
    if (!std::filesystem::exists(model_path)) {
        GTEST_SKIP() << "development fixture unavailable: " << model_path.string();
    }

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_model(model_path.string()));
    ASSERT_TRUE(session->select_animation("walk"));

    constexpr viewer::ViewerViewport viewport{
        .x = 0,
        .y = 0,
        .width = 256,
        .height = 256,
    };
    std::string failure;
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;

    const auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_EQ(scene->static_models.size(), 1u);
    const auto* model = scene->static_models.front().get();
    ASSERT_NE(model, nullptr);
    const auto clip_it = std::find_if(model->animations.begin(), model->animations.end(), [](const auto& clip) {
        return clip.name == "walk";
    });
    ASSERT_NE(clip_it, model->animations.end());

    const auto* instance = scene->static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_TRUE(instance->animation.enabled);
    EXPECT_EQ(instance->animation.clip, static_cast<uint32_t>(std::distance(model->animations.begin(), clip_it)));
    EXPECT_FALSE(instance->attachment_node_world_transforms.empty());
    EXPECT_EQ(instance->attachment_node_world_transforms.size(), instance->attachment_node_transform_valid.size());

    size_t valid_node_transform_count = 0;
    for (const auto valid : instance->attachment_node_transform_valid) {
        valid_node_transform_count += valid != 0u ? 1u : 0u;
    }
    EXPECT_GT(valid_node_transform_count, 0u);
}

TEST(RenderViewerPreparedDraws, AreaLoadUsesRenderModelPathForNonHumanoidCreatures)
{
    namespace viewer = nw::render::viewer;

    auto* module = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false);
    ASSERT_NE(module, nullptr) << "DockerDemo module fixture unavailable";

    const nw::Resref area_resref{"test_area"sv};
    const std::array area_resources{nw::Resource{area_resref, nw::ResourceType::are}};
    ASSERT_TRUE(resource_payloads_available(area_resources));

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_area(area_resref.view()));

    auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    EXPECT_TRUE(scene->is_area);
    EXPECT_EQ(scene->root_object.type, nw::ObjectType::area);
    ASSERT_TRUE(nw::kernel::objects().valid(scene->root_object));
    auto* live_area = nw::kernel::objects().get<nw::Area>(scene->root_object);
    ASSERT_NE(live_area, nullptr);
    const nw::ObjectHandle area_handle = scene->root_object;

    auto* area_waypoint = nw::kernel::objects().make<nw::Waypoint>();
    ASSERT_NE(area_waypoint, nullptr);
    ASSERT_TRUE(nw::kernel::objects().components().set_area(
        area_waypoint->handle(), area_handle.id));
    ASSERT_TRUE(nw::kernel::objects().components().set_position(
        area_waypoint->handle(), glm::vec3{15.0f, 15.0f, 0.0f}));
    ASSERT_TRUE(nw::kernel::objects().components().set_orientation(
        area_waypoint->handle(), glm::vec3{1.0f, 0.0f, 0.0f}));
    ASSERT_TRUE(set_object_propset_int(
        area_waypoint->handle(), "nwn1.propsets.WaypointState", "appearance", 2));
    live_area->waypoints.push_back(area_waypoint);
    ASSERT_TRUE(session->synchronize_live_area(area_handle, area_waypoint->handle()));
    ASSERT_TRUE(session->clear_area_object_selection());
    scene = session->scene();
    ASSERT_NE(scene, nullptr);
    live_area = nw::kernel::objects().get<nw::Area>(scene->root_object);
    ASSERT_NE(live_area, nullptr);
    ASSERT_NE(scene->area_render_scene, nullptr);
    EXPECT_EQ(scene->area_render_scene->stats().waypoint_record_count,
        live_area->waypoints.size());
    bool found_area_waypoint = false;
    const auto area_record_kinds = scene->area_render_scene->kinds();
    const auto area_record_objects = scene->area_render_scene->object_handles();
    ASSERT_EQ(area_record_kinds.size(), area_record_objects.size());
    for (size_t record_index = 0; record_index < area_record_kinds.size(); ++record_index) {
        if (area_record_kinds[record_index] == nw::ObjectType::waypoint
            && area_record_objects[record_index] == area_waypoint->handle()) {
            found_area_waypoint = true;
            ASSERT_LT(record_index, scene->area_render_scene->root_transforms().size());
            const glm::vec3 forward = scene->area_render_scene->root_transforms()[record_index]
                * glm::vec4{0.0f, 1.0f, 0.0f, 0.0f};
            EXPECT_NEAR(forward.x, 1.0f, 1.0e-5f);
            EXPECT_NEAR(forward.y, 0.0f, 1.0e-5f);
            break;
        }
    }
    EXPECT_TRUE(found_area_waypoint);
    EXPECT_GT(scene->static_models.size(), 0u);
    ASSERT_EQ(scene->static_model_instance_handles.size(), scene->static_models.size());

    ASSERT_NE(scene->area_render_scene, nullptr);
    const auto model_indices = scene->area_render_scene->model_indices();
    const auto record_kinds = scene->area_render_scene->kinds();
    ASSERT_EQ(model_indices.size(), record_kinds.size());

    size_t tile_record_count = 0;
    std::unordered_set<const nw::render::RenderModel*> unique_tile_models;
    for (size_t record_index = 0; record_index < record_kinds.size(); ++record_index) {
        if (record_kinds[record_index] != nw::ObjectType::tile) {
            continue;
        }

        ++tile_record_count;
        const uint32_t model_index = model_indices[record_index];
        ASSERT_LT(model_index, scene->static_models.size());
        const auto* instance = scene->static_model_instance(model_index);
        ASSERT_NE(instance, nullptr);
        EXPECT_FALSE(instance->scene_animation_enabled);
        unique_tile_models.insert(scene->static_models[model_index].get());
    }
    EXPECT_EQ(tile_record_count, live_area->tiles.size());
    EXPECT_FALSE(unique_tile_models.empty());
    EXPECT_LT(unique_tile_models.size(), tile_record_count);

    const auto& area_prepared_draws = scene->area_render_scene->prepared_model_draw_list();
    EXPECT_EQ(scene->area_render_scene->stats().prepared_draw_count, area_prepared_draws.draws.size());
    EXPECT_GT(area_prepared_draws.stats.render_model_draw_count, 0u);

    const auto surface_ranges = scene->area_render_scene->surface_ranges();
    const auto surface_triangles = scene->area_render_scene->surface_triangles();
    const auto surface_instances = scene->area_render_scene->surface_instances();
    ASSERT_FALSE(surface_ranges.empty());
    ASSERT_FALSE(surface_triangles.empty());
    ASSERT_EQ(surface_instances.size(), scene->static_models.size());
    EXPECT_EQ(scene->area_render_scene->stats().surface_range_count, surface_ranges.size());
    EXPECT_EQ(scene->area_render_scene->stats().surface_triangle_count, surface_triangles.size());
    EXPECT_EQ(scene->area_render_scene->stats().surface_instance_count,
        tile_record_count);
    const auto surface_instance = std::find_if(
        surface_instances.begin(), surface_instances.end(),
        [surface_ranges](const viewer::AreaSurfaceInstance& instance) {
            return instance.geometry_index < surface_ranges.size()
                && surface_ranges[instance.geometry_index].triangle_count > 0u;
        });
    ASSERT_NE(surface_instance, surface_instances.end());
    const auto& surface_range
        = surface_ranges[surface_instance->geometry_index];
    const auto& surface_triangle
        = surface_triangles[surface_range.first_triangle];
    const glm::vec3 local_centroid
        = (surface_triangle.v0 + surface_triangle.v1
              + surface_triangle.v2)
        / 3.0f;
    const glm::vec3 surface_centroid
        = surface_instance->root * glm::vec4{local_centroid, 1.0f};
    const viewer::ViewerRay surface_ray{
        .origin = {surface_centroid.x, surface_centroid.y,
            surface_instance->bounds.max.z + 100.0f},
        .direction = {0.0f, 0.0f, -1.0f},
    };
    const auto surface_hit = scene->area_render_scene->trace_surface(surface_ray);
    ASSERT_EQ(surface_hit.status, viewer::AreaSurfaceHitStatus::hit);
    EXPECT_TRUE(std::isfinite(surface_hit.position.z));

    const auto kinds = scene->area_render_scene->kinds();
    const auto objects = scene->area_render_scene->object_handles();
    const auto flags = scene->area_render_scene->flags();
    ASSERT_EQ(objects.size(), kinds.size());
    ASSERT_EQ(objects.size(), flags.size());
    uint32_t selectable_record_count = 0;
    bool found_non_humanoid_creature = false;
    for (size_t record_index = 0; record_index < objects.size(); ++record_index) {
        const auto object = objects[record_index];
        if (kinds[record_index] == nw::ObjectType::tile) {
            EXPECT_EQ(object.type, nw::ObjectType::invalid);
            continue;
        }
        if (kinds[record_index] == nw::ObjectType::invalid) {
            continue;
        }
        if ((flags[record_index] & viewer::AreaRenderScene::RecordFlag::render_enabled) != 0u) {
            ++selectable_record_count;
        }
        EXPECT_TRUE(nw::kernel::objects().valid(object));
        const auto contains_object = [object](const auto& entries) {
            return std::any_of(entries.begin(), entries.end(), [object](const auto* entry) {
                return entry && entry->handle() == object;
            });
        };
        switch (kinds[record_index]) {
        case nw::ObjectType::creature:
            EXPECT_EQ(object.type, nw::ObjectType::creature);
            EXPECT_TRUE(contains_object(live_area->creatures));
            if (const auto* visual = nw::kernel::objects().components().find_visual(object);
                visual && visual->appearance >= 0) {
                const auto* appearance = nw::kernel::rules().appearances.get(
                    nw::Appearance::make(visual->appearance));
                found_non_humanoid_creature = found_non_humanoid_creature
                    || (appearance && appearance->model_type != nw::AppearanceModelType::parts);
            }
            break;
        case nw::ObjectType::door:
            EXPECT_EQ(object.type, nw::ObjectType::door);
            EXPECT_TRUE(contains_object(live_area->doors));
            break;
        case nw::ObjectType::item:
            EXPECT_EQ(object.type, nw::ObjectType::item);
            EXPECT_TRUE(contains_object(live_area->items));
            break;
        case nw::ObjectType::placeable:
            EXPECT_EQ(object.type, nw::ObjectType::placeable);
            EXPECT_TRUE(contains_object(live_area->placeables));
            break;
        case nw::ObjectType::waypoint:
            EXPECT_EQ(object.type, nw::ObjectType::waypoint);
            EXPECT_TRUE(contains_object(live_area->waypoints));
            break;
        case nw::ObjectType::sound:
            EXPECT_EQ(object.type, nw::ObjectType::sound);
            EXPECT_TRUE(contains_object(live_area->sounds));
            break;
        case nw::ObjectType::store:
            EXPECT_EQ(object.type, nw::ObjectType::store);
            EXPECT_TRUE(contains_object(live_area->stores));
            break;
        case nw::ObjectType::tile:
        case nw::ObjectType::invalid:
            FAIL() << "non-selectable render record reached object validation";
            break;
        default:
            FAIL() << "unsupported object type reached object validation";
            break;
        }
    }
    EXPECT_TRUE(found_non_humanoid_creature);
    EXPECT_EQ(selectable_record_count, scene->area_render_scene->stats().selectable_object_record_count);
    EXPECT_EQ(scene->area_render_scene->stats().object_handle_bytes,
        objects.size() * sizeof(nw::ObjectHandle));

    std::vector<float> render_model_animation_times;
    render_model_animation_times.reserve(scene->static_models.size());
    for (size_t model_index = 0; model_index < scene->static_models.size(); ++model_index) {
        const auto* instance = scene->static_model_instance(model_index);
        render_model_animation_times.push_back(instance ? instance->animation.time : 0.0f);
    }
    session->tick(137);
    for (size_t model_index = 0; model_index < scene->static_models.size(); ++model_index) {
        const auto& model = scene->static_models[model_index];
        const auto* instance = scene->static_model_instance(model_index);
        if (!instance) {
            continue;
        }
        const bool advances = instance->scene_animation_enabled
            && model
            && !model->animations.empty();
        const float expected_time = render_model_animation_times[model_index]
            + (advances ? 0.137f : 0.0f);
        EXPECT_NEAR(instance->animation.time, expected_time, 1.0e-5f);
        if (!advances) {
            EXPECT_FALSE(instance->animation.enabled);
        }
    }

    const viewer::ViewerViewport viewport{0, 0, 800, 600};
    ASSERT_TRUE(session->fit_to_scene(viewport));
    const auto tile_selection = viewer::select_area_object(
        surface_ray,
        *scene->area_render_scene,
        *scene,
        {.target = viewer::AreaObjectSelectionTarget::tile});
    ASSERT_EQ(tile_selection.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(tile_selection.kind, nw::ObjectType::tile);
    EXPECT_EQ(tile_selection.source, viewer::AreaObjectSelectionSource::area_record);
    EXPECT_EQ(tile_selection.object.type, nw::ObjectType::invalid);
    EXPECT_EQ(session->active_object().type, nw::ObjectType::invalid);
    const auto tile_selection_bounds = viewer::area_tile_selection_bounds(
        tile_selection, *scene->area_render_scene);
    ASSERT_TRUE(tile_selection_bounds);
    ASSERT_LT(tile_selection.record_index, scene->area_render_scene->root_transforms().size());
    ASSERT_LT(tile_selection.record_index, scene->area_render_scene->bounds().size());
    const float tile_elevation
        = scene->area_render_scene->root_transforms()[tile_selection.record_index][3].z;
    const auto& rendered_tile_bounds
        = scene->area_render_scene->bounds()[tile_selection.record_index];
    EXPECT_FLOAT_EQ(
        tile_selection_bounds->min.z,
        std::min(tile_elevation, rendered_tile_bounds.min.z));
    EXPECT_FLOAT_EQ(tile_selection_bounds->max.z,
        std::max(tile_elevation + 1.0f, rendered_tile_bounds.max.z));
    std::string render_failure;
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, render_failure)) << render_failure;

    const auto selected_object = std::find_if(objects.begin(), objects.end(), [](nw::ObjectHandle object) {
        return nw::kernel::objects().valid(object);
    });
    ASSERT_NE(selected_object, objects.end());
    const nw::ObjectHandle selected_handle = *selected_object;
    ASSERT_TRUE(session->set_area_object_selection(selected_handle));
    EXPECT_EQ(session->active_object(), selected_handle);
    EXPECT_TRUE(session->area_object_selection_enabled());
    session->set_area_object_selection_enabled(false);
    EXPECT_FALSE(session->area_object_selection_enabled());
    EXPECT_EQ(
        session->select_area_object(0.0f, 0.0f, viewport).status,
        viewer::AreaObjectSelectionStatus::invalid_input);
    EXPECT_FALSE(session->set_area_object_selection(selected_handle));
    EXPECT_FALSE(session->focus_area_object_selection());
    EXPECT_EQ(session->active_object(), selected_handle);
    session->set_area_object_selection_enabled(true);
    EXPECT_TRUE(session->area_object_selection_enabled());
    const auto selected_bounds = viewer::collect_area_object_bounds(
        selected_handle,
        scene->area_render_scene->bounds(),
        scene->area_render_scene->flags(),
        scene->area_render_scene->kinds(),
        scene->area_render_scene->object_handles());
    ASSERT_EQ(selected_bounds.status, viewer::AreaObjectBoundsStatus::found);
    ASSERT_TRUE(session->focus_area_object_selection());
    EXPECT_EQ(session->camera().get_target(), selected_bounds.bounds.center());
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, render_failure)) << render_failure;
    EXPECT_TRUE(session->clear_area_object_selection());
    EXPECT_EQ(session->active_object().type, nw::ObjectType::invalid);
    EXPECT_FALSE(session->clear_area_object_selection());
    EXPECT_FALSE(session->set_area_object_selection(nw::ObjectHandle{}));
    EXPECT_EQ(session->active_object().type, nw::ObjectType::invalid);
    EXPECT_TRUE(session->set_area_object_selection(selected_handle));
    EXPECT_EQ(session->active_object(), selected_handle);
    EXPECT_FALSE(session->set_area_object_selection(scene->root_object));
    EXPECT_EQ(session->active_object(), selected_handle);

    ASSERT_FALSE(scene->debug_shape_selection_ranges.empty());
    const nw::ObjectHandle debug_selection_handle = scene->debug_shape_selection_ranges.front().object;
    EXPECT_TRUE(session->set_area_object_selection(debug_selection_handle));
    EXPECT_EQ(session->active_object(), debug_selection_handle);
    ASSERT_TRUE(session->focus_area_object_selection());
    EXPECT_EQ(
        session->camera().get_target(),
        scene->debug_shape_selection_ranges.front().bounds.center());
    EXPECT_TRUE(session->clear_area_object_selection());

    bool cleared_from_viewport = false;
    for (int32_t y = 0; y < 8 && !cleared_from_viewport; ++y) {
        for (int32_t x = 0; x < 8; ++x) {
            const float pixel_x = (static_cast<float>(x) + 0.5f)
                * static_cast<float>(viewport.width) / 8.0f;
            const float pixel_y = (static_cast<float>(y) + 0.5f)
                * static_cast<float>(viewport.height) / 8.0f;
            const auto selected = session->select_area_object(pixel_x, pixel_y, viewport);
            if (selected.status == viewer::AreaObjectSelectionStatus::miss) {
                EXPECT_EQ(session->active_object().type, nw::ObjectType::invalid);
                cleared_from_viewport = true;
                break;
            }
        }
    }
    EXPECT_TRUE(cleared_from_viewport);

    bool has_render_model_instance = false;
    for (size_t model_index = 0; model_index < scene->static_models.size(); ++model_index) {
        const auto* instance = scene->static_model_instance(model_index);
        if (instance) {
            has_render_model_instance = true;
            break;
        }
    }
    EXPECT_TRUE(has_render_model_instance);

    const auto selected_for_rebuild = std::find_if(objects.begin(), objects.end(), [](nw::ObjectHandle object) {
        return object.type == nw::ObjectType::creature;
    });
    ASSERT_NE(selected_for_rebuild, objects.end());
    const nw::ObjectHandle selected_for_rebuild_handle = *selected_for_rebuild;
    const size_t record_count_before_rebuild = scene->area_render_scene->stats().record_count;
    const glm::mat4 view_before_rebuild = session->camera().get_view_matrix();
    ASSERT_TRUE(session->refresh_live_object_visual(selected_for_rebuild_handle));
    EXPECT_EQ(session->scene(), scene);
    EXPECT_EQ(session->camera().get_view_matrix(), view_before_rebuild);
    EXPECT_EQ(session->active_object(), selected_for_rebuild_handle);
    EXPECT_EQ(scene->area_render_scene->stats().record_count, record_count_before_rebuild);
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, render_failure)) << render_failure;
    const std::array selected_objects{selected_for_rebuild_handle};
    nw::toolset::CommandContext command_context;
    const auto duplicated = nw::toolset::duplicate_area_objects(
        area_handle, selected_objects, "Duplicate area object", command_context);
    ASSERT_TRUE(duplicated.ok()) << duplicated.message;
    const nw::ObjectHandle duplicated_handle = nw::toolset::object_mutation_state().object;
    ASSERT_TRUE(nw::kernel::objects().valid(duplicated_handle));

    ASSERT_TRUE(session->synchronize_live_area(area_handle, duplicated_handle));
    ASSERT_NE(session->scene(), nullptr);
    EXPECT_EQ(session->scene()->root_object, area_handle);
    EXPECT_EQ(session->active_object(), duplicated_handle);
    EXPECT_TRUE(nw::kernel::objects().valid(area_handle));
    ASSERT_NE(session->scene()->area_render_scene, nullptr);
    EXPECT_EQ(session->scene()->area_render_scene->stats().record_count, record_count_before_rebuild + 1);
    EXPECT_EQ(session->camera().get_view_matrix(), view_before_rebuild);
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, render_failure)) << render_failure;
    EXPECT_GT(session->last_frame_stats().area_frame_visible_record_count, 0u);
    EXPECT_GT(session->last_frame_stats().area_cache_prepared_draw_count, 0u);

    ASSERT_TRUE(duplicated.undo_action);
    const auto undone = duplicated.undo_action->undo(command_context);
    ASSERT_TRUE(undone.ok()) << undone.message;
    EXPECT_EQ(nw::toolset::object_mutation_state().object, selected_for_rebuild_handle);
    ASSERT_TRUE(session->synchronize_live_area(area_handle, selected_for_rebuild_handle));
    EXPECT_EQ(session->active_object(), selected_for_rebuild_handle);
    EXPECT_EQ(session->scene()->area_render_scene->stats().record_count, record_count_before_rebuild);

    ASSERT_TRUE(session->synchronize_live_area(area_handle, debug_selection_handle));
    EXPECT_EQ(session->active_object(), debug_selection_handle);

    auto* list_only_sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(list_only_sound, nullptr);
    ASSERT_TRUE(nw::kernel::objects().components().set_area(
        list_only_sound->handle(), area_handle.id));
    const glm::vec3 list_only_sound_position{14.0f, 25.0f, 3.0f};
    ASSERT_TRUE(nw::kernel::objects().components().set_position(
        list_only_sound->handle(), list_only_sound_position));
    live_area->sounds.push_back(list_only_sound);
    ASSERT_TRUE(session->set_area_object_selection(list_only_sound->handle()));
    EXPECT_EQ(session->active_object(), list_only_sound->handle());
    const glm::vec2 list_only_sound_approach = glm::normalize(
        glm::vec2{session->camera().get_position() - list_only_sound_position});
    ASSERT_TRUE(session->focus_area_object_selection());
    EXPECT_EQ(session->camera().get_target(), list_only_sound_position);
    EXPECT_NEAR(
        glm::dot(
            glm::normalize(glm::vec2{
                session->camera().get_position() - session->camera().get_target()}),
            list_only_sound_approach),
        1.0f,
        1.0e-5f);
    ASSERT_TRUE(session->synchronize_live_area(area_handle, list_only_sound->handle()));
    EXPECT_EQ(session->active_object(), list_only_sound->handle());

    session->clear();
    EXPECT_FALSE(nw::kernel::objects().valid(area_handle));
}

TEST(RenderViewerPreparedDraws, AreaTileRecordRowsMatchFullRebuild)
{
    namespace viewer = nw::render::viewer;
    const auto make_model
        = [](std::span<const nw::render::MaterialMode> modes) {
              auto model
                  = std::make_shared<nw::render::RenderModel>();
              model->bounds = {
                  .min = {0.0f, 0.0f, 0.0f},
                  .max = {10.0f, 10.0f, 1.0f},
              };
              for (const auto mode : modes) {
                  nw::render::Material material;
                  material.alpha_mode = mode;
                  model->materials.push_back(material);
                  nw::render::Primitive primitive;
                  primitive.vertex_count = 3u;
                  primitive.index_count = 3u;
                  primitive.material = static_cast<uint32_t>(
                      model->materials.size() - 1u);
                  primitive.bounds = model->bounds;
                  primitive.skinned = true;
                  primitive.casts_shadow = mode == nw::render::MaterialMode::opaque;
                  model->primitives.push_back(primitive);
              }
              return model;
          };

    const std::array initial_modes{
        nw::render::MaterialMode::opaque,
        nw::render::MaterialMode::transparent,
    };
    const std::array replacement_modes{
        nw::render::MaterialMode::cutout,
        nw::render::MaterialMode::water,
    };
    const std::array fallback_modes{
        nw::render::MaterialMode::opaque,
        nw::render::MaterialMode::cutout,
        nw::render::MaterialMode::transparent,
    };
    const std::array second_replacement_modes{
        nw::render::MaterialMode::opaque,
        nw::render::MaterialMode::water,
    };
    const auto initial_model = make_model(initial_modes);
    const auto replacement_model = make_model(replacement_modes);
    const auto fallback_model = make_model(fallback_modes);
    const auto second_replacement_model
        = make_model(second_replacement_modes);

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 1;
    for (int16_t x = 0; x < 2; ++x) {
        scene.add(initial_model);
        const uint32_t model_index
            = static_cast<uint32_t>(scene.static_models.size() - 1u);
        auto* instance = scene.static_model_instance(model_index);
        ASSERT_NE(instance, nullptr);
        const glm::vec3 translation{
            static_cast<float>(x) * 10.0f, 0.0f, 0.0f};
        instance->root_transform[3]
            = glm::vec4{translation, 1.0f};
        instance->current_bounds = {
            .min = initial_model->bounds.min + translation,
            .max = initial_model->bounds.max + translation,
        };
        instance->scene_animation_enabled = false;
        instance->shadow.casts_shadow = true;
        scene.static_area_model_info[model_index] = {
            .kind = nw::ObjectType::tile,
            .tile_x = x,
            .tile_y = 0,
            .static_candidate = true,
        };
    }

    viewer::AreaRenderScene records;
    records.rebuild(scene);
    EXPECT_EQ(records.prepared_shadow_range_stats().shadow_range_count, 2u);
    scene.static_models[0] = replacement_model;
    for (auto& primitive : replacement_model->primitives) {
        primitive.transform[0][0] = -1.0f;
        primitive.transform[3][0] = 10.0f;
    }
    const std::array changed_model_indices{0u};
    ASSERT_TRUE(records.rebuild_tile_records(
        scene, changed_model_indices));
    ASSERT_EQ(records.prepared_shadow_ranges().size(), 2u);
    EXPECT_EQ(records.prepared_shadow_ranges()[0], 0u);
    EXPECT_EQ(records.prepared_shadow_ranges()[1], 1u);
    EXPECT_EQ(records.prepared_shadow_range_stats().shadow_range_count, 1u);
    const auto incremental_draws
        = records.prepared_model_draw_list().draws;
    const std::vector<nw::render::PreparedModelSurfaceDraw>
        incremental_surfaces(
            records.prepared_model_surface_draws().draws.begin(),
            records.prepared_model_surface_draws().draws.end());
    const std::vector<uint32_t> incremental_surface_indices(
        records.prepared_surface_indices().begin(),
        records.prepared_surface_indices().end());
    const auto incremental_stats = records.stats();

    records.rebuild(scene);
    ASSERT_EQ(records.prepared_shadow_ranges().size(), 2u);
    EXPECT_EQ(records.prepared_shadow_ranges()[0], 0u);
    EXPECT_EQ(records.prepared_shadow_ranges()[1], 1u);
    EXPECT_EQ(records.prepared_shadow_range_stats().shadow_range_count, 1u);
    const auto& rebuilt_draws
        = records.prepared_model_draw_list().draws;
    ASSERT_EQ(incremental_draws.size(), rebuilt_draws.size());
    for (size_t index = 0; index < rebuilt_draws.size(); ++index) {
        EXPECT_EQ(incremental_draws[index].instance,
            rebuilt_draws[index].instance);
        EXPECT_EQ(incremental_draws[index].instance_source_index,
            rebuilt_draws[index].instance_source_index);
        EXPECT_EQ(incremental_draws[index].source_draw_index,
            rebuilt_draws[index].source_draw_index);
        EXPECT_EQ(incremental_draws[index].material_index,
            rebuilt_draws[index].material_index);
        EXPECT_EQ(incremental_draws[index].material_mode,
            rebuilt_draws[index].material_mode);
        EXPECT_EQ(incremental_draws[index].world,
            rebuilt_draws[index].world);
        EXPECT_EQ(incremental_draws[index].bounds.min,
            rebuilt_draws[index].bounds.min);
        EXPECT_EQ(incremental_draws[index].bounds.max,
            rebuilt_draws[index].bounds.max);
    }
    const auto& rebuilt_surfaces
        = records.prepared_model_surface_draws().draws;
    ASSERT_EQ(incremental_surfaces.size(),
        rebuilt_surfaces.size());
    for (size_t index = 0;
        index < rebuilt_surfaces.size(); ++index) {
        EXPECT_EQ(incremental_surfaces[index].range_index,
            rebuilt_surfaces[index].range_index);
        EXPECT_EQ(incremental_surfaces[index].draw_index,
            rebuilt_surfaces[index].draw_index);
        EXPECT_EQ(incremental_surfaces[index].handle_index,
            rebuilt_surfaces[index].handle_index);
        EXPECT_EQ(incremental_surfaces[index].material_mode,
            rebuilt_surfaces[index].material_mode);
        EXPECT_EQ(incremental_surfaces[index].world,
            rebuilt_surfaces[index].world);
        EXPECT_EQ(incremental_surfaces[index].winding,
            rebuilt_surfaces[index].winding);
        EXPECT_EQ(incremental_surfaces[index].winding,
            incremental_surfaces[index].instance_source_index == 0u
                ? nw::render::ModelTransformWinding::mirrored
                : nw::render::ModelTransformWinding::regular);
        EXPECT_EQ(incremental_surfaces[index].bounds.min,
            rebuilt_surfaces[index].bounds.min);
        EXPECT_EQ(incremental_surfaces[index].bounds.max,
            rebuilt_surfaces[index].bounds.max);
    }
    const std::vector<uint32_t> rebuilt_surface_indices(
        records.prepared_surface_indices().begin(),
        records.prepared_surface_indices().end());
    EXPECT_EQ(incremental_surface_indices,
        rebuilt_surface_indices);
    EXPECT_EQ(incremental_stats.record_count,
        records.stats().record_count);
    EXPECT_EQ(incremental_stats.prepared_draw_count,
        records.stats().prepared_draw_count);
    EXPECT_EQ(incremental_stats.opaque_cutout_record_count,
        records.stats().opaque_cutout_record_count);
    EXPECT_EQ(incremental_stats.water_record_count,
        records.stats().water_record_count);
    EXPECT_EQ(incremental_stats.transparent_record_count,
        records.stats().transparent_record_count);

    scene.static_models[0] = initial_model;
    ASSERT_TRUE(records.rebuild_tile_records(
        scene, changed_model_indices));
    EXPECT_EQ(records.prepared_shadow_range_stats().shadow_range_count, 2u);
    EXPECT_EQ(records.stats().surface_range_count, 2u);
    scene.static_models[0] = replacement_model;
    ASSERT_TRUE(records.rebuild_tile_records(
        scene, changed_model_indices));
    EXPECT_EQ(records.stats().surface_range_count, 2u);
    scene.static_models[0] = second_replacement_model;
    ASSERT_TRUE(records.rebuild_tile_records(
        scene, changed_model_indices));
    EXPECT_EQ(records.stats().surface_range_count, 3u);
    ASSERT_TRUE(records.rebuild_tile_records(
        scene, changed_model_indices));
    EXPECT_EQ(records.stats().surface_range_count, 2u);

    scene.static_models[0] = fallback_model;
    ASSERT_TRUE(records.rebuild_tile_records(
        scene, changed_model_indices));
    EXPECT_EQ(records.prepared_model_draws_for_record(0u).size(),
        fallback_modes.size());
    EXPECT_EQ(records.prepared_shadow_range_stats().surface_count, 5u);
    EXPECT_EQ(records.prepared_shadow_range_stats().shadow_surface_count, 2u);
    EXPECT_EQ(records.prepared_shadow_range_stats().shadow_range_count, 2u);

    // A stable row can change its shadow flag without replacing its asset.
    scene.static_model_instance(0u)->shadow.casts_shadow = false;
    ASSERT_TRUE(records.rebuild_tile_records_with_stable_light_rows(
        scene, changed_model_indices, {}, {}));
    ASSERT_EQ(records.prepared_shadow_ranges().size(), 2u);
    EXPECT_EQ(records.prepared_shadow_ranges()[0], 0u);
    EXPECT_EQ(records.prepared_shadow_range_stats().shadow_range_count, 1u);
}

TEST(RenderViewerPreparedDraws, AreaStableLightRefreshMatchesFullRebuild)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 2;
    auto model = std::make_shared<nw::render::RenderModel>();
    model->bounds = {
        .min = {0.0f, 0.0f, 0.0f},
        .max = {10.0f, 10.0f, 1.0f},
    };
    for (int16_t y = 0; y < 2; ++y) {
        for (int16_t x = 0; x < 2; ++x) {
            scene.add(model);
            const uint32_t model_index
                = static_cast<uint32_t>(scene.static_models.size() - 1u);
            auto* instance = scene.static_model_instance(model_index);
            ASSERT_NE(instance, nullptr);
            const glm::vec3 translation{
                static_cast<float>(x) * 10.0f,
                static_cast<float>(y) * 10.0f,
                0.0f,
            };
            instance->root_transform[3]
                = glm::vec4{translation, 1.0f};
            instance->current_bounds = {
                .min = model->bounds.min + translation,
                .max = model->bounds.max + translation,
            };
            instance->scene_animation_enabled = false;
            scene.static_area_model_info[model_index] = {
                .kind = nw::ObjectType::tile,
                .tile_x = x,
                .tile_y = y,
                .static_candidate = true,
            };
            const glm::vec3 center
                = translation + glm::vec3{5.0f, 5.0f, 1.0f};
            scene.local_lights.push_back({
                .position = center,
                .radius = 7.0f,
                .source = viewer::SceneLocalLightSource::tile_model,
                .model_index = model_index,
            });
            scene.render_local_lights.push_back({
                .position = center,
                .radius = 7.0f,
            });
            scene.local_lights.push_back({
                .position = center + glm::vec3{2.0f, 0.0f, 0.0f},
                .radius = 4.0f,
                .source = viewer::SceneLocalLightSource::tile_model,
                .model_index = model_index,
            });
            scene.render_local_lights.push_back({
                .position = center + glm::vec3{2.0f, 0.0f, 0.0f},
                .radius = 4.0f,
            });
        }
    }

    viewer::AreaRenderScene records;
    records.rebuild(scene);
    const uint64_t static_generation
        = records.static_cache_generation();
    const uint64_t light_generation
        = records.light_cache_generation();
    const uint64_t tile_generation
        = records.tile_cache_generation();

    auto* changed_instance = scene.static_model_instance(0u);
    ASSERT_NE(changed_instance, nullptr);
    changed_instance->root_transform[3].z = 2.0f;
    changed_instance->current_bounds.min.z += 2.0f;
    changed_instance->current_bounds.max.z += 2.0f;
    scene.local_lights[0].position = {15.0f, 15.0f, 1.0f};
    scene.render_local_lights[0].position = {15.0f, 15.0f, 1.0f};
    const std::array changed_models{0u};
    const std::array changed_lights{0u};
    ASSERT_TRUE(records.rebuild_tile_records_with_stable_light_rows(
        scene, changed_models, {}, changed_lights));
    EXPECT_EQ(records.static_cache_generation(), static_generation);
    EXPECT_EQ(records.light_cache_generation(), light_generation + 1u);
    EXPECT_EQ(records.tile_cache_generation(), tile_generation + 1u);

    std::array<std::vector<uint32_t>, 4> incremental_record_lights;
    std::array<std::vector<uint32_t>, 4> incremental_chunk_lights;
    for (uint32_t index = 0; index < 4u; ++index) {
        const auto record_lights = records.light_indices_for_record(index);
        incremental_record_lights[index].assign(
            record_lights.begin(), record_lights.end());
        const auto chunk_lights = records.light_indices_for_chunk(index);
        incremental_chunk_lights[index].assign(
            chunk_lights.begin(), chunk_lights.end());
    }
    const auto incremental_stats = records.stats();

    records.rebuild(scene);
    for (uint32_t index = 0; index < 4u; ++index) {
        const auto record_lights = records.light_indices_for_record(index);
        EXPECT_EQ(incremental_record_lights[index],
            std::vector<uint32_t>(record_lights.begin(),
                record_lights.end()));
        const auto chunk_lights = records.light_indices_for_chunk(index);
        EXPECT_EQ(incremental_chunk_lights[index],
            std::vector<uint32_t>(chunk_lights.begin(),
                chunk_lights.end()));
    }
    EXPECT_EQ(incremental_stats.light_index_count,
        records.stats().light_index_count);
    EXPECT_EQ(incremental_stats.max_light_indices_per_record,
        records.stats().max_light_indices_per_record);
    EXPECT_EQ(incremental_stats.chunk_light_index_count,
        records.stats().chunk_light_index_count);
    EXPECT_EQ(incremental_stats.max_light_indices_per_chunk,
        records.stats().max_light_indices_per_chunk);
}

TEST(RenderViewerPreparedDraws, TileLightBatchRetainsRowsUntilCountChanges)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    auto model = std::make_shared<nw::render::RenderModel>();
    model->bounds = {
        .min = {0.0f, 0.0f, 0.0f},
        .max = {10.0f, 10.0f, 1.0f},
    };
    model->nodes.push_back({});
    model->lights.push_back({
        .node = 0u,
        .color = {1.0f, 1.0f, 1.0f},
        .radius = 8.0f,
        .external_color_slot = 0u,
    });
    model->lights.push_back({
        .node = 0u,
        .color = {1.0f, 1.0f, 1.0f},
        .radius = 4.0f,
        .external_color_slot = 1u,
    });
    scene.add(model);
    auto* instance = scene.static_model_instance(0u);
    ASSERT_NE(instance, nullptr);
    instance->scene_animation_enabled = false;
    nw::render::publish_render_model_static_node_world_transforms(
        *instance, *model);
    scene.static_area_model_info[0] = {
        .kind = nw::ObjectType::tile,
        .tile_x = 0,
        .tile_y = 0,
        .static_candidate = true,
    };
    nw::AreaTile tile;
    tile.mainlight1 = 4;
    tile.mainlight2 = 8;
    ASSERT_EQ(viewer::append_tile_render_model_lights(
                  scene, 0u, tile, 0, 0),
        2u);
    ASSERT_EQ(scene.local_lights.size(), 2u);
    ASSERT_EQ(scene.render_local_lights.size(), 2u);
    const glm::vec3 first_color = scene.local_lights[0].color;

    tile.mainlight1 = 12;
    const std::array model_indices{0u};
    const std::array tiles{tile};
    std::vector<uint32_t> changed_light_indices;
    EXPECT_EQ(viewer::refresh_scene_tile_model_lights(scene,
                  model_indices, tiles, changed_light_indices),
        viewer::SceneTileLightRefreshStatus::stable_rows);
    EXPECT_EQ(changed_light_indices,
        (std::vector<uint32_t>{0u, 1u}));
    EXPECT_EQ(scene.local_lights.size(), 2u);
    EXPECT_NE(scene.local_lights[0].color, first_color);

    model->lights.pop_back();
    EXPECT_EQ(viewer::refresh_scene_tile_model_lights(scene,
                  model_indices, tiles, changed_light_indices),
        viewer::SceneTileLightRefreshStatus::reindexed_rows);
    EXPECT_TRUE(changed_light_indices.empty());
    EXPECT_EQ(scene.local_lights.size(), 1u);
    EXPECT_EQ(scene.render_local_lights.size(), 1u);
}

TEST(RenderViewerPreparedDraws, LavaLightsFollowTilePlacementAndTintWithoutChangingAuthoredLights)
{
    namespace viewer = nw::render::viewer;
    using nw::LiquidStyle;
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 1;
    scene.area_tiles.resize(2);
    scene.area_tiles[0].liquid = nw::pack_liquid(LiquidStyle::flowing_lava);
    scene.area_tiles[1].liquid = nw::pack_liquid(LiquidStyle::lava);
    auto model = std::make_shared<nw::render::RenderModel>();
    model->nodes.push_back({});
    model->lights.push_back({.node = 0u, .color = {0.5f, 0.4f, 0.3f}, .radius = 4.0f});
    model->materials.resize(2);
    model->materials[0].procedural_liquid = true;
    // Two pieces of the same surface and a dry floor above them.
    model->primitives.push_back({.bounds = {{-3, -2, -1}, {-1, 2, -1}}});
    model->primitives.push_back({.bounds = {{-1, -2, -1}, {5, 2, -1}}});
    model->primitives.push_back({.material = 1, .bounds = {{-5, -5, 2}, {5, 5, 2}}});
    for (uint32_t i = 0; i < 2; ++i) {
        scene.add(model);
        auto* instance = scene.static_model_instance(i);
        ASSERT_NE(instance, nullptr);
        instance->root_transform[0] = {0, 1, 0, 0};
        instance->root_transform[1] = {-1, 0, 0, 0};
        instance->root_transform[3] = {5.0f + 10.0f * float(i), 5, 3, 1};
        scene.static_area_model_info[i] = {.kind = nw::ObjectType::tile, .tile_x = int16_t(i), .tile_y = 0};
        ASSERT_EQ(viewer::append_tile_render_model_lights(scene, i, scene.area_tiles[i], int(i), 0), 2u);
    }
    ASSERT_EQ(scene.render_local_lights.size(), 4u);
    const auto authored = scene.render_local_lights[0];
    const auto flow = scene.render_local_lights[1];
    const auto crust = scene.render_local_lights[3];
    EXPECT_FLOAT_EQ(flow.position.x, 5.0f);
    EXPECT_FLOAT_EQ(flow.position.y, 6.0f);
    EXPECT_LT(flow.position.z, 2.0f);
    EXPECT_FLOAT_EQ(crust.position.x, 15.0f);
    EXPECT_GT(flow.intensity, crust.intensity);
    EXPECT_GT(crust.intensity, 0.0f);
    EXPECT_FALSE(flow.casts_shadow);
    EXPECT_TRUE(scene.local_lights[1].affect_dynamic);

    const std::array selection{0u};
    viewer::preview_lava_light_tints(scene, selection, nw::pack_liquid(LiquidStyle::flowing_lava, 0));
    EXPECT_EQ(scene.render_local_lights[1].color, glm::vec3(0.0f));
    viewer::preview_lava_light_tints(scene, selection, nw::pack_liquid(LiquidStyle::flowing_lava, 0x0080ff));
    EXPECT_NEAR(scene.render_local_lights[1].color.g, 0.21586f, 1e-5f);
    EXPECT_FLOAT_EQ(scene.render_local_lights[1].color.b, 1.0f);
    EXPECT_EQ(scene.render_local_lights[1].intensity, flow.intensity);
    EXPECT_EQ(scene.render_local_lights[0].color, authored.color);
    EXPECT_EQ(scene.render_local_lights[3].color, crust.color);
    viewer::preview_lava_light_tints(scene, selection, 0);
    EXPECT_EQ(scene.render_local_lights[1].color, flow.color);

    std::vector<uint32_t> changed;
    const std::array indices{0u, 1u};
    scene.area_tiles[0].liquid = nw::pack_liquid(LiquidStyle::lava, 0x00ff00);
    scene.area_tiles[1].liquid = nw::pack_liquid(LiquidStyle::flowing_lava, 0);
    ASSERT_EQ(viewer::refresh_scene_tile_model_lights(scene, indices, scene.area_tiles, changed),
        viewer::SceneTileLightRefreshStatus::stable_rows);
    EXPECT_EQ(scene.render_local_lights[1].color, glm::vec3(0, 1, 0));
    EXPECT_EQ(scene.render_local_lights[3].color, glm::vec3(0.0f));
    scene.area_tiles[0].liquid = 0;
    scene.area_tiles[1].liquid = nw::pack_liquid(LiquidStyle::water);
    ASSERT_EQ(viewer::refresh_scene_tile_model_lights(scene, indices, scene.area_tiles, changed),
        viewer::SceneTileLightRefreshStatus::reindexed_rows);
    ASSERT_EQ(scene.render_local_lights.size(), 2u);
    EXPECT_EQ(scene.render_local_lights[0].color, authored.color);
}

TEST(RenderViewerPreparedDraws, LavaLightsRequireAValidHorizontalLiquidSurface)
{
    namespace viewer = nw::render::viewer;
    viewer::PreviewScene scene;
    auto model = std::make_shared<nw::render::RenderModel>();
    model->materials.resize(1);
    model->primitives.push_back({.bounds = {{-5, -5, 0}, {5, 5, 0}}});
    scene.add(model);
    nw::AreaTile tile;
    tile.liquid = nw::pack_liquid(nw::LiquidStyle::flowing_lava);
    EXPECT_EQ(viewer::append_tile_render_model_lights(scene, 0, tile, 0, 0), 0u);
    model->materials[0].alpha_mode = nw::render::MaterialMode::water;
    model->primitives[0].bounds.max.z = 4;
    EXPECT_EQ(viewer::append_tile_render_model_lights(scene, 0, tile, 0, 0), 0u);
    model->primitives[0].bounds.max.z = 0;
    for (auto word : {0u, 1u, 2u, 3u, 4u, 5u, UINT32_MAX}) {
        tile.liquid = word;
        EXPECT_EQ(viewer::append_tile_render_model_lights(scene, 0, tile, 0, 0), 0u);
    }
    tile.liquid = nw::pack_liquid(nw::LiquidStyle::lava);
    EXPECT_EQ(viewer::append_tile_render_model_lights(scene, 0, tile, 0, 0), 1u);
}

TEST(RenderViewerPreparedDraws, ShadowGroupsSurviveVisibilityAndRebuildAfterTileEdits)
{
    namespace viewer = nw::render::viewer;
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize({.shader_roots = viewer_shader_roots()}));
    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_area("test_area"));
    session->set_playing(false);
    session->set_area_lights_enabled(false);
    session->set_area_shadows_enabled(true);
    const viewer::ViewerViewport viewport{0, 0, 256, 256};
    ASSERT_TRUE(session->fit_to_scene(viewport));
    auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_NE(scene->area_render_scene, nullptr);
    // The small fixture tiles disable shadows; explicitly exercise static
    // caster grouping without depending on an installed game asset set.
    for (const uint32_t model_index : scene->area_tile_model_indices) {
        ASSERT_LT(model_index, scene->static_models.size());
        auto& model = *scene->static_models[model_index];
        for (auto& primitive : model.primitives) {
            primitive.casts_shadow = true;
        }
        model.shadow = nw::render::summarize_render_model_shadows(model);
    }
    viewer::sync_model_instance_runtime_state(*scene);
    scene->area_render_scene->rebuild(*scene);
    auto& cache = scene->area_render_scene->shadow_batch_cache();
    std::string failure;
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    ASSERT_TRUE(cache.valid);
    ASSERT_FALSE(cache.group_model_counts.empty());
    EXPECT_GT(session->last_frame_stats().shadow_command_stats.draw_count, 0u);
    auto& surface_cache = scene->area_render_scene->surface_batch_cache();
    ASSERT_TRUE(surface_cache.valid);
    const auto check_root_payloads = [&] {
        size_t rows = 0;
        for (const auto& group : surface_cache.batches.groups) {
            if (group.space != nw::render::PreparedModelSurfaceInstanceSpace::model_root
                || group.run_indices.size() < 2u) {
                EXPECT_TRUE(group.root_instances.empty());
                continue;
            }
            ASSERT_EQ(group.root_instances.size(), group.run_indices.size());
            rows += group.root_instances.size();
            for (size_t i = 0; i < group.run_indices.size(); ++i) {
                const auto source = surface_cache.batches.runs[group.run_indices[i]].instance_source_index;
                const auto* instance = scene->static_model_instance(source);
                ASSERT_NE(instance, nullptr);
                const auto normal = glm::mat4{glm::mat3{glm::transpose(glm::inverse(instance->root_transform))}};
                EXPECT_EQ(std::memcmp(&group.root_instances[i].root, &instance->root_transform, sizeof(glm::mat4)), 0);
                EXPECT_EQ(std::memcmp(&group.root_instances[i].root_normal_matrix, &normal, sizeof(glm::mat4)), 0);
            }
        }
        EXPECT_GT(rows, 0u);
    };
    check_root_payloads();
    const auto surface_builds = surface_cache.rebuild_count;
    const auto builds = cache.rebuild_count;
    const auto groups = cache.model_group_indices;
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    EXPECT_EQ(cache.rebuild_count, builds);
    EXPECT_EQ(surface_cache.rebuild_count, surface_builds);

    session->camera().pan(5.0f, 0.0f);
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    EXPECT_EQ(cache.rebuild_count, builds);
    EXPECT_EQ(surface_cache.rebuild_count, surface_builds);
    EXPECT_EQ(cache.model_group_indices, groups);

    auto* area = nw::kernel::objects().get<nw::Area>(scene->root_object);
    ASSERT_NE(area, nullptr);
    ASSERT_FALSE(area->tiles.empty());
    const std::array changed_tiles{0u};
    area->tiles[0].height += 1;
    const auto refresh = session->refresh_live_area_tiles(area->handle(), changed_tiles);
    ASSERT_TRUE(refresh.ok()) << refresh.diagnostic;
    ASSERT_TRUE(session->fit_to_scene(viewport));
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    EXPECT_EQ(cache.rebuild_count, builds + 1u);
    EXPECT_EQ(surface_cache.rebuild_count, surface_builds + 1u);
    EXPECT_EQ(surface_cache.tile_generation, scene->area_render_scene->tile_cache_generation());
    check_root_payloads();
    EXPECT_EQ(cache.tile_generation, scene->area_render_scene->tile_cache_generation());
    const auto draws = session->last_frame_stats().shadow_command_stats.draw_count;
    const auto shadow_batches = session->last_frame_stats().shadow_static_batch_count;
    ASSERT_TRUE(render_viewer_frame(gfx.context, *session, viewport, failure)) << failure;
    EXPECT_EQ(cache.rebuild_count, builds + 1u);
    EXPECT_EQ(surface_cache.rebuild_count, surface_builds + 1u);
    EXPECT_EQ(surface_cache.tile_generation, scene->area_render_scene->tile_cache_generation());
    EXPECT_EQ(session->last_frame_stats().shadow_command_stats.draw_count, draws);
    EXPECT_EQ(session->last_frame_stats().shadow_static_batch_count, shadow_batches);
}

TEST(RenderViewerPreparedDraws, AreaTilePreviewRepositionsRetainedModelRows)
{
    namespace viewer = nw::render::viewer;
    ASSERT_NE(nw::kernel::load_module(
                  "test_data/user/modules/DockerDemo.mod", false),
        nullptr);
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }
    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    ASSERT_TRUE(device.initialize(
        viewer::ViewerDeviceOptions{.shader_roots = viewer_shader_roots()}));
    auto session = device.make_session();
    ASSERT_TRUE(session);
    ASSERT_TRUE(session->load_area("test_area"));
    auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    ASSERT_NE(scene->area_render_scene, nullptr);
    auto* area
        = nw::kernel::objects().get<nw::Area>(scene->root_object);
    ASSERT_NE(area, nullptr);
    ASSERT_NE(area->tileset, nullptr);

    std::array<uint32_t, 3> target_cells{UINT32_MAX, UINT32_MAX, UINT32_MAX};
    size_t target_count = 0;
    for (uint32_t index = 0;
        index < scene->area_tile_model_indices.size()
        && target_count < target_cells.size();
        ++index) {
        if (scene->static_model_instance(
                scene->area_tile_model_indices[index])) {
            target_cells[target_count++] = index;
        }
    }
    ASSERT_EQ(target_count, target_cells.size());
    const int32_t preview_tile_id = area->tiles[target_cells[0]].id;
    ASSERT_GE(preview_tile_id, 0);
    ASSERT_LT(static_cast<size_t>(preview_tile_id), area->tileset->tiles.size());
    const auto& preview_tile_model
        = area->tileset->tiles[static_cast<size_t>(preview_tile_id)].model;
    int32_t alternate_preview_tile_id = -1;
    for (const auto& tile : area->tiles) {
        if (tile.id < 0
            || static_cast<size_t>(tile.id) >= area->tileset->tiles.size()) {
            continue;
        }
        const auto& model
            = area->tileset->tiles[static_cast<size_t>(tile.id)].model;
        if (!model.empty() && model != preview_tile_model) {
            alternate_preview_tile_id = tile.id;
            break;
        }
    }
    ASSERT_GE(alternate_preview_tile_id, 0);

    const size_t original_model_count = scene->static_models.size();
    const uint32_t original_record_count
        = scene->area_render_scene->stats().record_count;
    const uint64_t original_cache_generation
        = scene->area_render_scene->static_cache_generation();
    const uint64_t original_light_cache_generation
        = scene->area_render_scene->light_cache_generation();
    const auto tile_preview_suppressed = [&](uint32_t tile_index) {
        const uint32_t model_index
            = scene->area_tile_model_indices[tile_index];
        const uint32_t record_index = scene->area_render_scene
                                          ->record_index_for_render_model(
                                              model_index);
        return record_index
            < scene->area_render_scene->flags().size()
            && (scene->area_render_scene->flags()[record_index]
                   & viewer::AreaRenderScene::RecordFlag::preview_suppressed)
            != 0u;
    };
    viewer::AreaTilePreviewLease lease;
    const std::array first{
        viewer::AreaTilePreviewRow{
            .tile_index = target_cells[0],
            .tile_id = preview_tile_id,
        },
        viewer::AreaTilePreviewRow{
            .tile_index = target_cells[1],
            .tile_id = preview_tile_id,
        },
    };
    const auto appended = viewer::update_area_tile_previews(
        *scene, *device.preview_resources(), first, lease);
    ASSERT_TRUE(appended.ok()) << appended.diagnostic;
    ASSERT_TRUE(lease.active);
    ASSERT_EQ(lease.preview_model_indices.size(), 2u);
    EXPECT_EQ(scene->static_models.size(), original_model_count + 2u);
    EXPECT_EQ(scene->area_render_scene->stats().record_count,
        original_record_count + 2u);
    EXPECT_EQ(scene->area_render_scene->static_cache_generation(),
        original_cache_generation);
    EXPECT_EQ(scene->area_render_scene->light_cache_generation(),
        original_light_cache_generation);
    const uint32_t preview_model_index = lease.preview_model_indices[0];
    const auto preview_model_indices = lease.preview_model_indices;
    const auto* preview_instance
        = scene->static_model_instance(preview_model_index);
    ASSERT_NE(preview_instance, nullptr);
    ASSERT_EQ(preview_instance->material_override_handles.size(),
        scene->static_models[preview_model_index]->materials.size());
    EXPECT_FALSE(preview_instance->shadow.casts_shadow);
    EXPECT_EQ(preview_instance->shadow.caster_count, 0u);
    for (size_t material_index = 0;
        material_index < preview_instance->material_override_handles.size();
        ++material_index) {
        const auto* material_override = scene->material_overrides.get(
            preview_instance->material_override_handles[material_index]);
        ASSERT_NE(material_override, nullptr);
        EXPECT_EQ(material_override->material.alpha_mode,
            nw::render::MaterialMode::transparent);
        EXPECT_FLOAT_EQ(material_override->material.albedo.a,
            scene->static_models[preview_model_index]
                    ->materials[material_index]
                    .albedo.a
                * 0.20f);
    }
    const std::array preview_handles{
        scene->static_model_instance_handles.at(preview_model_indices.at(0)),
        scene->static_model_instance_handles.at(preview_model_indices.at(1)),
    };
    const auto preview_root
        = scene->static_model_instance(preview_model_index)->root_transform;
    const uint32_t preview_record = scene->area_render_scene
                                        ->record_index_for_render_model(
                                            preview_model_index);
    ASSERT_NE(preview_record, viewer::kInvalidAreaRenderRecordIndex);
    EXPECT_EQ(scene->area_render_scene->kinds()[preview_record],
        nw::ObjectType::tile);
    EXPECT_EQ(scene->area_render_scene->tile_xs()[preview_record],
        static_cast<int16_t>(target_cells[0]
            % static_cast<uint32_t>(area->width)));
    EXPECT_EQ(scene->area_render_scene->tile_ys()[preview_record],
        static_cast<int16_t>(target_cells[0]
            / static_cast<uint32_t>(area->width)));
    EXPECT_EQ(scene->area_render_scene->flags()[preview_record]
            & viewer::AreaRenderScene::RecordFlag::static_candidate,
        0u);
    EXPECT_NE(scene->area_render_scene->flags()[preview_record]
            & viewer::AreaRenderScene::RecordFlag::render_enabled,
        0u);
    EXPECT_NE(scene->area_render_scene->flags()[preview_record]
            & viewer::AreaRenderScene::RecordFlag::tile_preview,
        0u);
    EXPECT_TRUE(scene->static_model_instance(
                         scene->area_tile_model_indices[target_cells[0]])
            ->visible);
    EXPECT_TRUE(scene->static_model_instance(
                         scene->area_tile_model_indices[target_cells[1]])
            ->visible);
    EXPECT_TRUE(tile_preview_suppressed(target_cells[0]));
    EXPECT_TRUE(tile_preview_suppressed(target_cells[1]));

    const std::array second{
        viewer::AreaTilePreviewRow{
            .tile_index = target_cells[1],
            .tile_id = preview_tile_id,
        },
        viewer::AreaTilePreviewRow{
            .tile_index = target_cells[2],
            .tile_id = preview_tile_id,
        },
    };
    const auto repositioned = viewer::update_area_tile_previews(
        *scene, *device.preview_resources(), second, lease);
    ASSERT_TRUE(repositioned.ok()) << repositioned.diagnostic;
    ASSERT_EQ(lease.preview_model_indices, preview_model_indices);
    EXPECT_EQ(scene->static_model_instance_handles[preview_model_indices[0]],
        preview_handles[0]);
    EXPECT_EQ(scene->static_model_instance_handles[preview_model_indices[1]],
        preview_handles[1]);
    EXPECT_NE(scene->static_model_instance(preview_model_index)->root_transform,
        preview_root);
    EXPECT_TRUE(scene->static_model_instance(
                         scene->area_tile_model_indices[target_cells[0]])
            ->visible);
    EXPECT_TRUE(scene->static_model_instance(
                         scene->area_tile_model_indices[target_cells[1]])
            ->visible);
    EXPECT_TRUE(scene->static_model_instance(
                         scene->area_tile_model_indices[target_cells[2]])
            ->visible);
    EXPECT_FALSE(tile_preview_suppressed(target_cells[0]));
    EXPECT_TRUE(tile_preview_suppressed(target_cells[1]));
    EXPECT_TRUE(tile_preview_suppressed(target_cells[2]));
    const auto retained_model = scene->static_models[preview_model_index];
    const std::array changed_model{
        viewer::AreaTilePreviewRow{
            .tile_index = target_cells[0],
            .tile_id = alternate_preview_tile_id,
        },
        viewer::AreaTilePreviewRow{
            .tile_index = target_cells[2],
            .tile_id = preview_tile_id,
        },
    };
    const auto replaced = viewer::update_area_tile_previews(
        *scene, *device.preview_resources(), changed_model, lease);
    ASSERT_TRUE(replaced.ok()) << replaced.diagnostic;
    ASSERT_EQ(lease.preview_model_indices, preview_model_indices);
    EXPECT_EQ(scene->static_model_instance_handles[preview_model_indices[0]],
        preview_handles[0]);
    EXPECT_EQ(scene->static_model_instance_handles[preview_model_indices[1]],
        preview_handles[1]);
    EXPECT_NE(scene->static_models[preview_model_index], retained_model);
    EXPECT_EQ(scene->static_models.size(), original_model_count + 2u);
    EXPECT_EQ(scene->area_render_scene->stats().record_count,
        original_record_count + 2u);
    EXPECT_EQ(scene->area_render_scene->static_cache_generation(),
        original_cache_generation);
    EXPECT_EQ(scene->area_render_scene->light_cache_generation(),
        original_light_cache_generation);
    EXPECT_TRUE(scene->static_model_instance(
                         scene->area_tile_model_indices[target_cells[0]])
            ->visible);
    EXPECT_TRUE(scene->static_model_instance(
                         scene->area_tile_model_indices[target_cells[1]])
            ->visible);
    EXPECT_TRUE(scene->static_model_instance(
                         scene->area_tile_model_indices[target_cells[2]])
            ->visible);
    EXPECT_TRUE(tile_preview_suppressed(target_cells[0]));
    EXPECT_FALSE(tile_preview_suppressed(target_cells[1]));
    EXPECT_TRUE(tile_preview_suppressed(target_cells[2]));
    preview_instance = scene->static_model_instance(preview_model_index);
    ASSERT_NE(preview_instance, nullptr);
    ASSERT_EQ(preview_instance->material_override_handles.size(),
        scene->static_models[preview_model_index]->materials.size());
    EXPECT_FALSE(preview_instance->shadow.casts_shadow);
    for (size_t material_index = 0;
        material_index < preview_instance->material_override_handles.size();
        ++material_index) {
        const auto* material_override = scene->material_overrides.get(
            preview_instance->material_override_handles[material_index]);
        ASSERT_NE(material_override, nullptr);
        EXPECT_EQ(material_override->material.alpha_mode,
            nw::render::MaterialMode::transparent);
        EXPECT_FLOAT_EQ(material_override->material.albedo.a,
            scene->static_models[preview_model_index]
                    ->materials[material_index]
                    .albedo.a
                * 0.20f);
    }
    std::string render_failure;
    EXPECT_TRUE(render_viewer_frame(gfx.context, *session,
        viewer::ViewerViewport{0, 0, 256, 256}, render_failure, 100))
        << render_failure;

    const auto restored = viewer::restore_area_tile_previews(*scene, lease);
    ASSERT_TRUE(restored.ok()) << restored.diagnostic;
    EXPECT_FALSE(lease.active);
    ASSERT_EQ(lease.retained_models.size(), 2u);
    EXPECT_EQ(scene->static_models.size(), original_model_count);
    EXPECT_EQ(scene->area_render_scene->stats().record_count,
        original_record_count);
    EXPECT_EQ(scene->area_render_scene->static_cache_generation(),
        original_cache_generation);
    EXPECT_EQ(scene->area_render_scene->light_cache_generation(),
        original_light_cache_generation);
    EXPECT_TRUE(scene->static_model_instance(
                         scene->area_tile_model_indices[target_cells[0]])
            ->visible);
    EXPECT_TRUE(scene->static_model_instance(
                         scene->area_tile_model_indices[target_cells[1]])
            ->visible);
    EXPECT_TRUE(scene->static_model_instance(
                         scene->area_tile_model_indices[target_cells[2]])
            ->visible);
    EXPECT_FALSE(tile_preview_suppressed(target_cells[0]));
    EXPECT_FALSE(tile_preview_suppressed(target_cells[1]));
    EXPECT_FALSE(tile_preview_suppressed(target_cells[2]));

    const std::array void_preview{
        viewer::AreaTilePreviewRow{
            .tile_index = target_cells[0],
            .tile_id = nw::kAreaTileVoidId,
        },
        viewer::AreaTilePreviewRow{
            .tile_index = target_cells[1],
            .tile_id = nw::kAreaTileVoidId,
        },
    };
    viewer::AreaTilePreviewLease void_lease;
    const auto voided = viewer::update_area_tile_previews(
        *scene, *device.preview_resources(), void_preview, void_lease);
    ASSERT_TRUE(voided.ok()) << voided.diagnostic;
    EXPECT_TRUE(void_lease.active);
    EXPECT_TRUE(void_lease.preview_objects.empty());
    EXPECT_TRUE(void_lease.preview_model_indices.empty());
    EXPECT_EQ(void_lease.suppressed_tile_model_indices.size(), 2u);
    EXPECT_EQ(scene->static_models.size(), original_model_count);
    EXPECT_EQ(scene->area_render_scene->stats().record_count,
        original_record_count);
    EXPECT_TRUE(tile_preview_suppressed(target_cells[0]));
    EXPECT_TRUE(tile_preview_suppressed(target_cells[1]));

    const auto void_restored
        = viewer::restore_area_tile_previews(*scene, void_lease);
    ASSERT_TRUE(void_restored.ok()) << void_restored.diagnostic;
    EXPECT_FALSE(void_lease.active);
    EXPECT_TRUE(void_lease.retained_models.empty());
    EXPECT_FALSE(tile_preview_suppressed(target_cells[0]));
    EXPECT_FALSE(tile_preview_suppressed(target_cells[1]));

    const uint32_t committed_tile_index = target_cells[0];
    const uint32_t committed_model_index
        = scene->area_tile_model_indices[committed_tile_index];
    const auto rotated_model_before
        = scene->static_models[committed_model_index];
    auto* rotated_instance
        = scene->static_model_instance(committed_model_index);
    ASSERT_NE(rotated_instance, nullptr);
    rotated_instance->animation.time = 17.25f;
    const nw::AreaTile rotated_tile_before
        = area->tiles[committed_tile_index];
    area->tiles[committed_tile_index].orientation
        = (rotated_tile_before.orientation + 1) % 4;
    const std::array rotated_tiles{committed_tile_index};
    const auto rotated = session->refresh_live_area_tiles(
        scene->root_object, rotated_tiles);
    ASSERT_TRUE(rotated.ok()) << rotated.diagnostic;
    EXPECT_EQ(scene->static_models[committed_model_index],
        rotated_model_before);
    rotated_instance
        = scene->static_model_instance(committed_model_index);
    ASSERT_NE(rotated_instance, nullptr);
    EXPECT_FLOAT_EQ(rotated_instance->animation.time, 17.25f);
    EXPECT_EQ(scene->static_area_model_info[committed_model_index]
                  .tile_orientation,
        static_cast<uint8_t>(
            area->tiles[committed_tile_index].orientation));

    area->tiles[committed_tile_index] = rotated_tile_before;
    const auto rotation_undone = session->refresh_live_area_tiles(
        scene->root_object, rotated_tiles);
    ASSERT_TRUE(rotation_undone.ok())
        << rotation_undone.diagnostic;
    EXPECT_EQ(scene->static_models[committed_model_index],
        rotated_model_before);
    rotated_instance
        = scene->static_model_instance(committed_model_index);
    ASSERT_NE(rotated_instance, nullptr);
    EXPECT_FLOAT_EQ(rotated_instance->animation.time, 17.25f);

    const auto committed_instance_handle
        = scene->static_model_instance_handles[committed_model_index];
    const auto committed_model_before
        = scene->static_models[committed_model_index];
    const nw::AreaTile committed_tile_before
        = area->tiles[committed_tile_index];
    const uint64_t tile_cache_generation
        = scene->area_render_scene->tile_cache_generation();
    const uint64_t committed_light_cache_generation
        = scene->area_render_scene->light_cache_generation();
    area->tiles[committed_tile_index].id
        = alternate_preview_tile_id;
    area->tiles[committed_tile_index].orientation
        = (committed_tile_before.orientation + 1) % 4;
    const std::array committed_tiles{committed_tile_index};
    const auto committed = session->refresh_live_area_tiles(
        scene->root_object, committed_tiles);
    ASSERT_TRUE(committed.ok()) << committed.diagnostic;
    EXPECT_EQ(scene->static_models.size(), original_model_count);
    EXPECT_EQ(scene->area_render_scene->stats().record_count,
        original_record_count);
    EXPECT_EQ(scene->static_model_instance_handles[committed_model_index],
        committed_instance_handle);
    EXPECT_NE(scene->static_models[committed_model_index],
        committed_model_before);
    EXPECT_NE(std::find(lease.retained_models.begin(),
                  lease.retained_models.end(),
                  scene->static_models[committed_model_index]),
        lease.retained_models.end());
    EXPECT_EQ(scene->static_area_model_info[committed_model_index]
                  .tile_orientation,
        static_cast<uint8_t>(
            area->tiles[committed_tile_index].orientation));
    EXPECT_EQ(scene->area_render_scene->static_cache_generation(),
        original_cache_generation);
    EXPECT_EQ(scene->area_render_scene->tile_cache_generation(),
        tile_cache_generation + 1u);
    EXPECT_EQ(scene->area_render_scene->light_cache_generation(),
        committed_light_cache_generation + 1u);

    area->tiles[committed_tile_index] = committed_tile_before;
    const auto undone = session->refresh_live_area_tiles(
        scene->root_object, committed_tiles);
    ASSERT_TRUE(undone.ok()) << undone.diagnostic;
    EXPECT_EQ(scene->static_model_instance_handles[committed_model_index],
        committed_instance_handle);
    EXPECT_EQ(scene->static_models[committed_model_index],
        committed_model_before);
    EXPECT_EQ(scene->area_render_scene->static_cache_generation(),
        original_cache_generation);
    EXPECT_EQ(scene->area_render_scene->tile_cache_generation(),
        tile_cache_generation + 2u);
    EXPECT_EQ(scene->area_render_scene->light_cache_generation(),
        committed_light_cache_generation + 2u);
}

TEST(RenderViewerPreparedDraws, AreaTransientVisualsPreserveEditorSelectionAndRemoveAsBatch)
{
    namespace viewer = nw::render::viewer;

    auto* module = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false);
    ASSERT_NE(module, nullptr) << "DockerDemo module fixture unavailable";

    const nw::Resref area_resref{"test_area"sv};
    const std::array area_resources{nw::Resource{area_resref, nw::ResourceType::are}};
    ASSERT_TRUE(resource_payloads_available(area_resources));

    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    const auto shader_roots = viewer_shader_roots();
    if (shader_roots.empty()) {
        GTEST_SKIP() << "viewer shader roots unavailable";
    }

    viewer::ViewerDevice device{gfx.context, nw::kernel::resman()};
    if (!device.initialize(viewer::ViewerDeviceOptions{.shader_roots = shader_roots})) {
        GTEST_SKIP() << "viewer device unavailable";
    }

    auto session = device.make_session();
    ASSERT_TRUE(session);
    session->set_preview_scene_load_options({.area_object_editing = true});
    ASSERT_TRUE(session->load_area(area_resref.view()));

    auto* scene = session->scene();
    ASSERT_NE(scene, nullptr);
    const auto editor_selection = scene->active_object;
    const size_t baseline_model_count = scene->static_models.size();
    const size_t baseline_record_count = scene->area_render_scene->kinds().size();
    const uint64_t baseline_cache_generation
        = scene->area_render_scene->static_cache_generation();
    const uint64_t baseline_light_cache_generation
        = scene->area_render_scene->light_cache_generation();
    const size_t baseline_light_count = scene->local_lights.size();

    auto* creature = nw::kernel::objects().load<nw::Creature>("nw_chicken"sv);
    ASSERT_NE(creature, nullptr);
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "appearance", *nw::Appearance::make(23)));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "wings", 0));
    ASSERT_TRUE(set_creature_appearance_propset_int(creature, "tail", 0));
    for (auto& equip : creature->equipment.equips) {
        equip = nw::Resref{};
    }
    const std::filesystem::path transient_creature_path{"tmp/animated_transient_creature.utc.json"};
    std::filesystem::create_directories(transient_creature_path.parent_path());
    ASSERT_TRUE(creature->save(transient_creature_path, "json"));
    nw::kernel::objects().destroy(creature->handle());
    creature = nw::kernel::objects().load_file<nw::Creature>(transient_creature_path.string());
    ASSERT_NE(creature, nullptr);
    const auto creature_handle = creature->handle();
    ASSERT_TRUE(nw::kernel::objects().components().set_area(
        creature_handle, scene->root_object.id));
    ASSERT_TRUE(nw::kernel::objects().components().set_position(
        creature_handle, glm::vec3{15.0f, 15.0f, 0.0f}));

    const std::array transient_objects{creature_handle};
    const auto append = session->append_area_transient_visuals(transient_objects);
    ASSERT_TRUE(append.ok()) << append.diagnostic;
    EXPECT_EQ(append.object_count, 1u);
    EXPECT_GT(append.model_count, 0u);
    EXPECT_EQ(scene->active_object, editor_selection);
    EXPECT_EQ(scene->static_models.size(), baseline_model_count + append.model_count);
    EXPECT_GT(scene->area_render_scene->kinds().size(), baseline_record_count);
    EXPECT_EQ(scene->area_render_scene->static_cache_generation(),
        baseline_cache_generation);
    const bool appended_lights
        = scene->local_lights.size() != baseline_light_count;
    EXPECT_EQ(scene->area_render_scene->light_cache_generation(),
        baseline_light_cache_generation + (appended_lights ? 1u : 0u));

    bool found_transient_record = false;
    const auto record_objects = scene->area_render_scene->object_handles();
    for (const auto object : record_objects) {
        found_transient_record |= object == creature_handle;
    }
    EXPECT_TRUE(found_transient_record);

    nw::ObjectSpatialState moved_spatial{
        .owner = creature_handle,
        .area = scene->root_object.id,
        .position = {15.0f, 15.0f, 0.0f},
        .orientation = {1.0f, 0.0f, 0.0f},
        .scale = {1.0f, 1.0f, 1.0f},
        .velocity = {1.0f, 0.0f, 0.0f},
    };
    const std::array spatial_rows{moved_spatial};
    const auto spatial_stats = session->update_area_object_spatial_states(spatial_rows);
    EXPECT_GT(spatial_stats.render_model_root_count, 0u);

    bool found_oriented_root = false;
    for (size_t model_index = baseline_model_count; model_index < scene->static_models.size(); ++model_index) {
        if (scene->static_area_model_info[model_index].object != creature_handle
            || scene->static_model_attachment_binding_indices[model_index]
                != viewer::kInvalidSceneModelAttachmentBindingIndex) {
            continue;
        }
        const auto* instance = scene->static_model_instance(model_index);
        ASSERT_NE(instance, nullptr);
        const glm::vec3 rendered_forward = glm::normalize(
            glm::vec3{instance->root_transform * glm::vec4{0.0f, 1.0f, 0.0f, 0.0f}});
        EXPECT_NEAR(rendered_forward.x, 1.0f, 1.0e-5f);
        EXPECT_NEAR(rendered_forward.y, 0.0f, 1.0e-5f);
        found_oriented_root = true;
    }
    EXPECT_TRUE(found_oriented_root);

    const std::array walking_inputs{viewer::AreaCreatureAnimationInput{
        .owner = creature_handle,
        .locomotion = viewer::AreaCreatureLocomotion::walking_forward,
    }};
    const auto walking_stats = session->update_area_creature_animations(walking_inputs);
    EXPECT_EQ(walking_stats.rejected_input_count, 0u);
    EXPECT_GT(walking_stats.matched_model_count, 0u);
    EXPECT_GT(walking_stats.changed_model_count, 0u);

    bool found_walk_clip = false;
    for (size_t model_index = baseline_model_count; model_index < scene->static_models.size(); ++model_index) {
        if (scene->static_area_model_info[model_index].object != creature_handle) continue;
        const auto& model = scene->static_models[model_index];
        const auto* instance = scene->static_model_instance(model_index);
        if (!model || !instance) continue;
        if (!instance->animation.enabled) continue;
        ASSERT_LT(instance->animation.clip, model->animations.size());
        found_walk_clip |= model->animations[instance->animation.clip].name == "walk";
    }
    EXPECT_TRUE(found_walk_clip);

    const auto repeated_walking_stats = session->update_area_creature_animations(walking_inputs);
    EXPECT_EQ(repeated_walking_stats.changed_model_count, 0u);

    const std::array strafing_inputs{viewer::AreaCreatureAnimationInput{
        .owner = creature_handle,
        .locomotion = viewer::AreaCreatureLocomotion::strafing_right,
    }};
    const auto strafing_stats = session->update_area_creature_animations(strafing_inputs);
    EXPECT_GT(strafing_stats.changed_model_count, 0u);
    bool found_strafe_clip = false;
    for (size_t model_index = baseline_model_count; model_index < scene->static_models.size(); ++model_index) {
        if (scene->static_area_model_info[model_index].object != creature_handle) continue;
        const auto& model = scene->static_models[model_index];
        const auto* instance = scene->static_model_instance(model_index);
        if (!model || !instance || !instance->animation.enabled) continue;
        ASSERT_LT(instance->animation.clip, model->animations.size());
        const auto& name = model->animations[instance->animation.clip].name;
        found_strafe_clip |= name == "cwalkr" || name == "ccwalkr";
    }
    EXPECT_TRUE(found_strafe_clip);

    const std::array idle_inputs{viewer::AreaCreatureAnimationInput{
        .owner = creature_handle,
        .locomotion = viewer::AreaCreatureLocomotion::idle,
    }};
    const auto idle_stats = session->update_area_creature_animations(idle_inputs);
    EXPECT_GT(idle_stats.changed_model_count, 0u);
    bool found_idle_clip = false;
    for (size_t model_index = baseline_model_count; model_index < scene->static_models.size(); ++model_index) {
        if (scene->static_area_model_info[model_index].object != creature_handle) continue;
        const auto& model = scene->static_models[model_index];
        const auto* instance = scene->static_model_instance(model_index);
        if (!model || !instance || !instance->animation.enabled) continue;
        ASSERT_LT(instance->animation.clip, model->animations.size());
        const auto& name = model->animations[instance->animation.clip].name;
        found_idle_clip |= name == "cpause1" || name == "pause1";
    }
    EXPECT_TRUE(found_idle_clip);

    nw::kernel::objects().destroy(creature_handle);
    ASSERT_FALSE(nw::kernel::objects().valid(creature_handle));

    const auto removal = session->remove_area_transient_visuals(transient_objects);
    ASSERT_TRUE(removal.ok()) << removal.diagnostic;
    EXPECT_EQ(removal.object_count, 1u);
    EXPECT_EQ(removal.model_count, append.model_count);
    EXPECT_EQ(scene->active_object, editor_selection);
    EXPECT_EQ(scene->static_models.size(), baseline_model_count);
    EXPECT_EQ(scene->area_render_scene->kinds().size(), baseline_record_count);
    EXPECT_EQ(scene->area_render_scene->static_cache_generation(),
        baseline_cache_generation);
    EXPECT_EQ(scene->area_render_scene->light_cache_generation(),
        baseline_light_cache_generation + (appended_lights ? 2u : 0u));
}

TEST(RenderViewerPreparedDraws, PreparedCreatureBindingsRejectBeforeGraphics)
{
    namespace viewer = nw::render::viewer;
    viewer::PreviewRenderResources resources{nullptr}; // Never initialize graphics.
    const nw::ObjectVisualState visual{.appearance = 6, .body_variant = 0};
    const nw::CreatureModelBinding valid{.selection = {6, 0},
        .display = {.models = {"prepared_root"}},
        .model = "prepared_root"};
    std::array<std::unique_ptr<viewer::PreviewScene>, 1> output;
    std::string error;
    EXPECT_TRUE(viewer::build_creature_visual_scenes(resources, {}, {}, {}, error));
    EXPECT_FALSE(viewer::build_creature_visual_scenes(resources, std::span{&visual, 1}, {}, output, error));
    for (int failure = 0; failure < 8; ++failure) {
        SCOPED_TRACE(failure);
        auto binding = valid;
        switch (failure) {
        case 0:
            binding.selection.appearance = 7;
            break;
        case 1:
            binding.selection.body_variant = 1;
            break;
        case 2:
            binding.model = "unselected";
            break;
        case 3:
            binding.display.error = "invalid profile row";
            break;
        case 4:
            binding.display.helmet_scale = -1;
            break;
        case 5:
            binding.display.wing_tail_scale = std::numeric_limits<float>::infinity();
            break;
        case 6:
            binding.display.hand_item_scale = std::numeric_limits<float>::quiet_NaN();
            break;
        case 7:
            binding.display.models.clear();
            break;
        }
        EXPECT_FALSE(viewer::build_creature_visual_scenes(resources, std::span{&visual, 1},
            std::span{&binding, 1}, output, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output[0], nullptr);
    }
}
