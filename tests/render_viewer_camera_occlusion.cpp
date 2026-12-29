#include <gtest/gtest.h>

#include <nw/formats/Image.hpp>
#include <nw/gfx/gfx.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/model/Mdl.hpp>
#include <nw/render/model.hpp>
#include <nw/render/model_gpu_backend.hpp>
#include <nw/render/model_renderer.hpp>
#include <nw/render/nwn/model_loader.hpp>
#include <nw/render/render_context.hpp>
#include <nw/render/render_service.hpp>
#include <nw/render/shader_provider.hpp>
#include <nw/render/viewer/area_render_scene.hpp>
#include <nw/render/viewer/camera_occlusion.hpp>
#include <nw/render/viewer/preview_model_draws.hpp>
#include <nw/render/viewer/preview_scene.hpp>
#include <nw/render/viewer/scene_particles.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>

#include <SDL3/SDL.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <vector>

namespace {

using namespace nw::render;
using namespace nw::render::viewer;

nw::ObjectHandle make_handle(uint32_t id, nw::ObjectType type) noexcept
{
    nw::ObjectHandle h{};
    h.id = static_cast<nw::ObjectID>(id);
    h.type = type;
    return h;
}

std::shared_ptr<RenderModel> make_synthetic_box_model(
    const Bounds& bounds,
    uint8_t tile_fade = 0,
    MaterialMode mode = MaterialMode::opaque,
    bool double_sided = false,
    bool backface_culling = false,
    const glm::mat4& prim_transform = glm::mat4{1.0f})
{
    auto model = std::make_shared<RenderModel>(nullptr);
    Material mat{};
    mat.alpha_mode = mode;
    mat.albedo = {1.0f, 1.0f, 1.0f, 1.0f};
    mat.double_sided = double_sided;
    mat.backface_culling = backface_culling;
    model->materials.push_back(mat);

    Primitive prim{};
    prim.material = 0;
    prim.bounds = bounds;
    prim.tile_fade = tile_fade;
    prim.transform = prim_transform;
    prim.inverse_mesh_transform = glm::inverse(prim_transform);
    model->primitives.push_back(prim);
    model->bounds = bounds;
    return model;
}

uint32_t add_area_record(
    PreviewScene& scene,
    std::shared_ptr<RenderModel> model,
    nw::ObjectType kind,
    nw::ObjectHandle object,
    int16_t tile_x,
    int16_t tile_y)
{
    const uint32_t index = static_cast<uint32_t>(scene.static_models.size());
    scene.add(std::move(model));
    scene.static_area_model_info.back() = {
        .kind = kind,
        .object = object,
        .tile_x = tile_x,
        .tile_y = tile_y,
        .static_candidate = true,
    };
    return index;
}

std::shared_ptr<RenderModel> make_gpu_quad_model(
    nw::gfx::Context* ctx,
    RenderService& service,
    float x0, float x1,
    float y_plane,
    float z0, float z1,
    const glm::vec3& color,
    const glm::vec3& normal_dir,
    uint8_t tile_fade = 0,
    MaterialLightingModel lighting = MaterialLightingModel::nwn_diffuse,
    bool double_sided = false)
{
    auto model = std::make_shared<RenderModel>(ctx);
    Material mat{};
    mat.lighting_model = lighting;
    mat.albedo = glm::vec4(color, 1.0f);
    mat.roughness = 0.85f;
    mat.metallic = 0.0f;
    mat.alpha_mode = MaterialMode::opaque;
    mat.double_sided = double_sided;
    mat.backface_culling = false;
    mat.albedo_index = service.model_backend().fallback_albedo_index();
    mat.normal_index = service.model_backend().fallback_normal_index();
    mat.surface_index = service.model_backend().fallback_surface_index();
    mat.emissive_index = service.model_backend().fallback_emissive_index();
    model->materials.push_back(mat);

    const glm::vec3 n = glm::normalize(normal_dir);
    std::array<Vertex, 4> verts{
        Vertex{{x0, y_plane, z0}, n, {0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
        Vertex{{x1, y_plane, z0}, n, {1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
        Vertex{{x1, y_plane, z1}, n, {1.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
        Vertex{{x0, y_plane, z1}, n, {0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
    };
    const glm::vec3 natural_cross = glm::cross(verts[1].position - verts[0].position,
        verts[2].position - verts[0].position);
    std::array<uint16_t, 6> indices = glm::dot(natural_cross, n) >= 0.0f
        ? std::array<uint16_t, 6>{0, 1, 2, 0, 2, 3}
        : std::array<uint16_t, 6>{0, 2, 1, 0, 3, 2};

    Primitive prim{};
    prim.vertices = nw::gfx::create_buffer(ctx, {
                                                    .size = sizeof(verts),
                                                    .usage = nw::gfx::BufferUsage::Vertex,
                                                    .cpu_visible = true,
                                                });
    prim.indices = nw::gfx::create_buffer(ctx, {
                                                   .size = sizeof(indices),
                                                   .usage = nw::gfx::BufferUsage::Index,
                                                   .cpu_visible = true,
                                               });
    if (prim.vertices.valid() && prim.indices.valid()) {
        std::memcpy(nw::gfx::map_buffer(prim.vertices), verts.data(), sizeof(verts));
        nw::gfx::unmap_buffer(prim.vertices);
        std::memcpy(nw::gfx::map_buffer(prim.indices), indices.data(), sizeof(indices));
        nw::gfx::unmap_buffer(prim.indices);
    }
    prim.vertex_count = 4;
    prim.index_count = 6;
    prim.index_stride = sizeof(uint16_t);
    prim.material = 0;
    prim.casts_shadow = true;
    prim.tile_fade = tile_fade;
    prim.bounds = Bounds{
        .min = {std::min(x0, x1), y_plane - 0.02f, std::min(z0, z1)},
        .max = {std::max(x0, x1), y_plane + 0.02f, std::max(z0, z1)},
    };
    model->bounds = prim.bounds;
    model->primitives.push_back(prim);
    return model;
}

TEST(RenderViewerCameraOcclusion, PreservesNwnMdlTilefadeMetadata)
{
    const std::filesystem::path data_dir = std::filesystem::path{ROLLNW_TEST_SOURCE_DIR}
        / "tests/test_data/user/development";

    const auto load_asset = [&](std::string_view filename) -> std::unique_ptr<ModelAsset> {
        const auto path = data_dir / filename;
        nw::model::Mdl mdl{path};
        EXPECT_TRUE(mdl.valid()) << path.string();
        return nw::render::nwn::import_nwn_model_asset(mdl).asset;
    };

    const auto forest_tile = load_asset("ttf02_j09_02.mdl");
    ASSERT_NE(forest_tile, nullptr);
    ASSERT_FALSE(forest_tile->primitives.empty());
    bool saw_zero = false;
    bool saw_nonzero = false;
    for (const auto& prim : forest_tile->primitives) {
        if (prim.tile_fade == 0u) {
            saw_zero = true;
        } else {
            saw_nonzero = true;
        }
    }
    EXPECT_TRUE(saw_zero);
    EXPECT_TRUE(saw_nonzero);

    // The splashes are next to solid geometry, even though the tile also
    // contains both direct and neighbor cutaway groups.
    ASSERT_FALSE(forest_tile->particle_systems.empty());
    ASSERT_EQ(forest_tile->particle_systems.front().effect.emitters.size(), 2u);
    for (const auto& system : forest_tile->particle_systems) {
        for (const auto& emitter : system.effect.emitters) {
            EXPECT_EQ(emitter.render.tile_fade, kTileFadeNone);
        }
    }

    // The chimney's emitter is parented to the model root. Its nearest
    // rendered surface is 12 cm away and belongs to the direct cutaway.
    const auto building = load_asset("tcm02_f05_06.mdl");
    ASSERT_TRUE(building);
    ASSERT_FALSE(building->particle_systems.empty());
    for (const auto& system : building->particle_systems) {
        ASSERT_EQ(system.effect.emitters.size(), 1u);
        EXPECT_EQ(system.effect.emitters.front().render.tile_fade, kTileFadeFadeable);
    }

    // An explicit emitter group takes precedence over the nearest triangle.
    nw::model::Mdl tagged{data_dir / "ttf02_j09_02.mdl"};
    ASSERT_TRUE(tagged.valid());
    for (const auto& node : tagged.model.nodes) {
        if (node->type == nw::model::NodeType::emitter) {
            static_cast<nw::model::EmitterNode&>(*node).tilefade = kTileFadeNeighbor;
        }
    }
    const auto neighbor = nwn::import_nwn_model_asset(tagged).asset;
    ASSERT_TRUE(neighbor);
    ASSERT_FALSE(neighbor->particle_systems.empty());
    for (const auto& emitter : neighbor->particle_systems.front().effect.emitters) {
        EXPECT_EQ(emitter.render.tile_fade, kTileFadeNeighbor);
    }

    const auto palm = load_asset("plc_palm02.mdl");
    ASSERT_NE(palm, nullptr);
    ASSERT_FALSE(palm->primitives.empty());
    EXPECT_TRUE(std::ranges::any_of(palm->primitives, [](const auto& p) { return p.tile_fade != 0u; }));

    const auto tree = load_asset("tnp_tree_t11.mdl");
    ASSERT_NE(tree, nullptr);
    ASSERT_FALSE(tree->primitives.empty());
    EXPECT_TRUE(std::ranges::all_of(tree->primitives, [](const auto& p) { return p.tile_fade == 0u; }));
}

TEST(RenderViewerCameraOcclusion, SightlineQueryDetectsSolidTilesAndPlaceablesAndProtectsFloor)
{
    PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 2;

    const nw::ObjectHandle pc_handle = make_handle(100, nw::ObjectType::creature);

    // 0: Flat floor tile below floor_cutoff_z (0.5m) -> must NOT trigger occlusion.
    add_area_record(scene,
        make_synthetic_box_model({{0.0f, 0.0f, -0.5f}, {10.0f, 10.0f, 0.2f}}, 0u),
        nw::ObjectType::tile, nw::ObjectHandle{}, 0, 0);
    // 1: Solid building wall tile above floor_cutoff_z at y in [2.5, 3.0].
    add_area_record(scene,
        make_synthetic_box_model({{3.0f, 2.5f, 0.0f}, {7.0f, 3.0f, 4.0f}}, 0u),
        nw::ObjectType::tile, nw::ObjectHandle{}, 0, 0);
    // 2: Tall placeable pillar at x in [12, 14], y in [2.5, 3.0].
    add_area_record(scene,
        make_synthetic_box_model({{12.0f, 2.5f, 0.0f}, {14.0f, 3.0f, 4.0f}}, 0u),
        nw::ObjectType::placeable, make_handle(201, nw::ObjectType::placeable), 1, 0);
    // 3: Controlled PC at (5, 5, 1.25) -> ignored_object, never occludes itself.
    add_area_record(scene,
        make_synthetic_box_model({{4.5f, 4.5f, 0.0f}, {5.5f, 5.5f, 2.0f}}, 0u),
        nw::ObjectType::creature, pc_handle, 0, 0);
    // 4: Water plane -> never occludes sightline.
    add_area_record(scene,
        make_synthetic_box_model({{0.0f, 1.0f, 0.6f}, {20.0f, 2.0f, 3.0f}}, 0u, MaterialMode::water),
        nw::ObjectType::tile, nw::ObjectHandle{}, 0, 0);

    AreaRenderScene area_scene;
    area_scene.rebuild(scene);
    ASSERT_EQ(area_scene.bounds().size(), 5u);

    CameraOcclusionConfig panned{};
    panned.enabled = true;
    panned.ignored_object = pc_handle;
    panned.focus_position = {12.0f, 5.0f, 1.25f};
    panned.actor_focus = glm::vec3{5.0f, 5.0f, 1.25f};
    const glm::vec3 eye{5.0f, -2.0f, 2.5f};
    AreaCameraOcclusionFrame frame;
    (void)update_area_camera_occlusion_frame(frame, panned, eye, area_scene, scene);
    EXPECT_TRUE(frame.occluded);
    std::swap(*panned.actor_focus, panned.focus_position);
    (void)update_area_camera_occlusion_frame(frame, panned, eye, area_scene, scene);
    EXPECT_FALSE(frame.occluded);

    const std::array<CameraOcclusionQuery, 4> queries{{
        // 0: Blocked by solid building tile wall.
        {
            .camera_position = {5.0f, -2.0f, 2.5f},
            .focus_position = {5.0f, 5.0f, 1.25f},
            .floor_cutoff_z = 0.5f,
            .probe_radius = 0.35f,
            .ignored_object = pc_handle,
        },
        // 1: Blocked by solid placeable pillar.
        {
            .camera_position = {13.0f, -2.0f, 2.5f},
            .focus_position = {13.0f, 5.0f, 1.25f},
            .floor_cutoff_z = 0.5f,
            .probe_radius = 0.35f,
            .ignored_object = pc_handle,
        },
        // 2: Clear open street (only floor tile & water along path).
        {
            .camera_position = {9.0f, -2.0f, 2.5f},
            .focus_position = {9.0f, 5.0f, 1.25f},
            .floor_cutoff_z = 0.5f,
            .probe_radius = 0.35f,
            .ignored_object = pc_handle,
        },
        // 3: Invalid query (NaN) -> fails explicitly without poisoning siblings.
        {
            .camera_position = {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f},
            .focus_position = {5.0f, 5.0f, 1.25f},
            .floor_cutoff_z = 0.5f,
            .probe_radius = 0.35f,
            .ignored_object = pc_handle,
        },
    }};

    std::array<CameraOcclusionQueryResult, 4> results{};
    ASSERT_TRUE(evaluate_area_camera_occlusion_queries(queries, area_scene, scene, results));

    EXPECT_TRUE(results[0].valid);
    EXPECT_TRUE(results[0].occluded);

    EXPECT_TRUE(results[1].valid);
    EXPECT_TRUE(results[1].occluded);

    EXPECT_TRUE(results[2].valid);
    EXPECT_FALSE(results[2].occluded);

    EXPECT_FALSE(results[3].valid);
    EXPECT_FALSE(results[3].occluded);

    // Mismatched output span length fails explicitly.
    std::array<CameraOcclusionQueryResult, 2> bad_results{};
    EXPECT_FALSE(evaluate_area_camera_occlusion_queries(queries, area_scene, scene, bad_results));
}

void check_particle_cutaways(nw::gfx::Context* ctx, RenderService& service, const std::filesystem::path& temp_dir)
{
    // Two instances share a definition. Each has identical billboard materials
    // at a roof and at ground level. Only the first roof should disappear.
    auto model = std::make_shared<RenderModel>();
    auto& effect = model->particle_systems.emplace_back().effect;
    effect.materials.emplace_back();
    for (const auto flag : {kTileFadeFadeable, kTileFadeNone}) {
        auto& emitter = effect.emitters.emplace_back();
        emitter.render.tile_fade = flag;
        emitter.emission.rate = 2.0f;
        emitter.initial.lifetime = {2.0f, 2.0f};
        emitter.initial.size_x = emitter.initial.size_y = {1.0f, 1.0f};
        emitter.max_particles = 4;
    }
    PreviewScene scene;
    scene.add(model);
    scene.add(model);
    ASSERT_EQ(scene.particles.size(), 2u);
    ASSERT_EQ(scene.particles[0].definition, scene.particles[1].definition);
    for (auto& row : scene.particles) {
        auto& system = row.system;
        tick_particle_system(system, 0.5f);
        auto& core = system.particles.core;
        ASSERT_EQ(core.position.size(), 2u);
        for (size_t i = 0; i < core.position.size(); ++i) {
            core.position[i] = {row.owner_model_index == 0 ? -1.0f : 1.0f, 0, core.emitter_id[i] == 0 ? 1.0f : -1.0f};
        }
        ASSERT_EQ(build_particle_render_packets(system).size(), 2u);
    }
    RenderContext render{};
    render.camera_position = {0, -4, 0};
    render.camera_target = {0, 0, 0};
    render.view = glm::lookAt(render.camera_position, render.camera_target, glm::vec3{0, 0, 1});
    render.projection = glm::orthoRH_ZO(-2.0f, 2.0f, -2.0f, 2.0f, 0.1f, 20.0f);
    render.projection[1][1] *= -1.0f;
    for (const auto fade : {TileCutaway{.neighbor = 1.0f}, TileCutaway{.direct = 0.5f}, TileCutaway{.direct = 1.0f}, TileCutaway{}}) {
        SCOPED_TRACE(fade.direct);
        const std::array fades{fade, TileCutaway{}};
        auto* cmd = nw::gfx::begin_frame(ctx);
        ASSERT_NE(cmd, nullptr);
        nw::gfx::cmd_begin_render(cmd, {}, nw::gfx::RenderLoadOp::clear);
        nw::gfx::cmd_set_viewport(cmd, 0, 0, 64, 64, 0, 1);
        nw::gfx::cmd_set_scissor(cmd, 0, 0, 64, 64);
        render_scene_particles(service, cmd, scene, render, {.model_fade_amounts = fades});
        nw::gfx::cmd_end_render(cmd);
        const auto png = temp_dir / "tilefade_particles.png";
        ASSERT_TRUE(nw::gfx::capture_screenshot(ctx, cmd, png.c_str()));
        const nw::Image image{png};
        ASSERT_TRUE(image.valid());
        // Count a complete 8x8 square inside each billboard.
        const auto visible = [&](unsigned x, unsigned y) {
            unsigned count = 0;
            for (unsigned j = y - 4; j < y + 4; ++j) {
                for (unsigned i = x - 4; i < x + 4; ++i) {
                    count += image.data()[4u * (j * image.width() + i)] > 128;
                }
            }
            return count;
        };
        EXPECT_EQ(visible(16, 16), unsigned(64 * (1.0f - fade.direct)));
        EXPECT_EQ(visible(16, 48), 64u);
        EXPECT_EQ(visible(48, 16), 64u);
        EXPECT_EQ(visible(48, 48), 64u);
    }
}

TEST(RenderViewerCameraOcclusion, GpuStencilSilhouetteIsUnifiedWithoutDoubleBlendAndProtectsFeet)
{
    const bool owns_video = (SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) == 0;
    if (owns_video) {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            GTEST_SKIP() << "SDL video init failed: " << SDL_GetError();
        }
    }

    auto* core = nw::gfx::create_core({.enable_validation = true});
    if (!core) {
        if (owns_video) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
        GTEST_SKIP() << "Headless gfx core unavailable";
    }
    auto* ctx = nw::gfx::create_context(core, {.width = 64, .height = 64});
    if (!ctx) {
        nw::gfx::destroy_core(core);
        if (owns_video) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
        GTEST_SKIP() << "Headless gfx context unavailable";
    }

    const auto temp_dir = nw::create_unique_tmp_path();
    std::filesystem::create_directories(temp_dir);
    const auto cleanup_dir = create_scope_exit([&] {
        std::error_code ec;
        std::filesystem::remove_all(temp_dir, ec);
    });

    {
        nw::ResourceManager resman{nw::kernel::global_allocator()};
        const auto shader_root = std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "lib/nw/render";
        ASSERT_TRUE(resman.add_base_container(shader_root, "shaders", nw::ResourceType::hlsl));
        resman.build_registry();

        ShaderProvider shaders{ctx, &resman};
        ASSERT_TRUE(shaders.initialize());

        RenderService service{nw::kernel::global_allocator()};
        service.configure(ctx, &shaders);
        ASSERT_TRUE(service.ensure_initialized());
        EXPECT_NO_FATAL_FAILURE(check_particle_cutaways(ctx, service, temp_dir));

        {
            // Walk backwards through a facade, looking away from it. The
            // sightline rays cannot see this face until the eye is inside.
            PreviewScene scene;
            scene.is_area = true;
            scene.area_width = scene.area_height = 1;
            auto wall = make_gpu_quad_model(ctx, service, -2, 2, 0, 0, 8, {1, 1, 1}, {0, -1, 0}, kTileFadeFadeable);
            add_area_record(scene, wall, nw::ObjectType::tile, nw::ObjectHandle{}, 0, 0);
            AreaRenderScene records;
            records.rebuild(scene);
            CameraOcclusionConfig config{};
            config.enabled = true;
            config.focus_position = {0, 6, 1.25f};
            AreaCameraOcclusionFrame frame;
            for (int step = 0; step <= 60; ++step) {
                const float y = 1.0f - static_cast<float>(step) / 30.0f;
                (void)update_area_camera_occlusion_frame(frame, config, {0, y, 6}, records, scene, 1.0f / 60.0f);
                const float fade = frame.model_fade_amounts[0].direct;
                if (step == 0) { EXPECT_FLOAT_EQ(fade, 0.0f); }
                if (step == 15) {
                    EXPECT_GT(fade, 0.0f);
                    EXPECT_LT(fade, 1.0f);
                }
                if (std::abs(y) < 0.25f) { EXPECT_FLOAT_EQ(fade, 1.0f) << step; }
            }
            // A fast cut must protect the near plane on its very first frame.
            frame.clear();
            (void)update_area_camera_occlusion_frame(frame, config, {0, 0.01f, 6}, records, scene, 1.0f / 60.0f);
            EXPECT_FLOAT_EQ(frame.model_fade_amounts[0].direct, 1.0f);
            const std::array probes{
                CameraOcclusionQuery{.camera_position = {0, 0.5f, 6}, .probe_radius = 1.0f},
                CameraOcclusionQuery{.camera_position = {2.3f, 0.4f, 6}, .probe_radius = 1.0f},
                CameraOcclusionQuery{.camera_position = {2.9f, 0.9f, 6}, .probe_radius = 1.0f},
                CameraOcclusionQuery{.camera_position = {0, 0.1f, 6}, .floor_cutoff_z = 8.5f, .probe_radius = 1.0f},
            };
            std::array<float, probes.size()> clearance{};
            measure_camera_tile_clearances(probes, records, scene, clearance);
            EXPECT_NEAR(clearance[0], 0.5f, 0.001f);
            EXPECT_NEAR(clearance[1], 0.5f, 0.001f);
            EXPECT_FLOAT_EQ(clearance[2], 1.0f);
            EXPECT_FLOAT_EQ(clearance[3], 1.0f);
        }

        {
            PreviewScene scene;
            scene.is_area = true;
            scene.area_width = scene.area_height = 1;
            const auto add_surface = [&](float height, MaterialMode mode, bool double_sided) {
                auto model = make_gpu_quad_model(ctx, service, 0, 4, 0, 0, 4, {1, 1, 1}, {0, -1, 0});
                model->materials.front().alpha_mode = mode;
                model->materials.front().double_sided = double_sided;
                auto& primitive = model->primitives.front();
                auto* vertices = static_cast<Vertex*>(nw::gfx::map_buffer(primitive.vertices));
                ASSERT_NE(vertices, nullptr);
                for (size_t i = 0; i < 4; ++i) {
                    vertices[i].position = {vertices[i].position.x, vertices[i].position.z, height};
                }
                nw::gfx::unmap_buffer(primitive.vertices);
                primitive.bounds = model->bounds = {{0, 0, height - 0.01f}, {4, 4, height + 0.01f}};
                add_area_record(scene, model, nw::ObjectType::tile, nw::ObjectHandle{}, 0, 0);
            };
            add_surface(0.0f, MaterialMode::opaque, false);
            add_surface(1.0f, MaterialMode::cutout, false);
            add_surface(2.0f, MaterialMode::transparent, false);
            add_surface(3.0f, MaterialMode::opaque, true);
            AreaRenderScene records;
            records.rebuild(scene);
            const auto hit = records.trace_surface({{2, 2, 5}, {0, 0, -1}});
            EXPECT_EQ(hit.status, AreaSurfaceHitStatus::hit);
            EXPECT_NEAR(hit.position.z, 0.0f, 0.001f);
        }
        for (const auto lighting : {MaterialLightingModel::pbr, MaterialLightingModel::nwn_diffuse}) {
            SCOPED_TRACE(lighting == MaterialLightingModel::pbr ? "pbr" : "nwn_diffuse");

            // Solid green building/placeable wall at y = 0.0, z in [-1.5, 2.6].
            auto solid_wall = make_gpu_quad_model(ctx, service, -2.5f, 2.5f, 0.0f, -1.5f, 2.6f,
                {0.05f, 1.0f, 0.05f}, {0.0f, -1.0f, 0.0f}, 0u, lighting, false);
            // Multi-part actor behind wall: torso (x in [-0.8, 0.8], z in [-0.2, 1.8], y = 2.0)
            // + overlapping arm (x in [0.0, 0.8], z in [0.2, 1.8], y = 2.2).
            auto actor_torso_behind = make_gpu_quad_model(ctx, service, -0.8f, 0.8f, 2.0f, -0.2f, 1.8f,
                {1.0f, 0.05f, 0.05f}, {0.0f, -1.0f, 0.0f}, 0u, lighting, true);
            auto actor_arm_behind = make_gpu_quad_model(ctx, service, 0.0f, 0.8f, 2.2f, 0.2f, 1.8f,
                {1.0f, 0.05f, 0.05f}, {0.0f, -1.0f, 0.0f}, 0u, lighting, true);
            // Unoccluded actor in front of wall (y = -1.5).
            auto actor_front = make_gpu_quad_model(ctx, service, -0.8f, 0.8f, -1.5f, 0.2f, 1.8f,
                {1.0f, 0.05f, 0.05f}, {0.0f, -1.0f, 0.0f}, 0u, lighting, true);

            const glm::vec3 eye{0.0f, -4.0f, 1.0f};
            const glm::vec3 focus{0.0f, 2.0f, 1.0f};
            RenderContext render{};
            render.camera_position = eye;
            render.camera_target = focus;
            render.view = glm::lookAt(eye, focus, glm::vec3{0.0f, 0.0f, 1.0f});
            render.projection = glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 50.0f);
            render.projection[1][1] *= -1.0f;
            render.lighting.ambient = {0.9f, 0.9f, 0.9f};
            render.lighting.key_intensity = 0.0f;
            render.lighting.fill_intensity = 0.0f;
            render.lighting.rim_intensity = 0.0f;
            render.static_pbr_ibl_strength = 0.0f;
            render.lighting_space = LightingSpace::world_space;

            // Verify real GPU sightline query detects solid wall occlusion for the silhouette gate.
            if (lighting == MaterialLightingModel::nwn_diffuse) {
                PreviewScene wall_scene;
                wall_scene.is_area = true;
                wall_scene.area_width = 1;
                wall_scene.area_height = 1;
                wall_scene.add(solid_wall);
                wall_scene.static_area_model_info.back() = {
                    .kind = nw::ObjectType::tile,
                    .tile_x = 0,
                    .tile_y = 0,
                    .static_candidate = true,
                };
                AreaRenderScene wall_area;
                wall_area.rebuild(wall_scene);

                AreaCameraOcclusionFrame occ_frame;
                CameraOcclusionConfig occ_cfg{};
                occ_cfg.enabled = true;
                occ_cfg.focus_position = focus;
                occ_cfg.floor_cutoff_z = 0.5f;
                occ_cfg.ignored_object = make_handle(10, nw::ObjectType::creature);
                (void)update_area_camera_occlusion_frame(occ_frame, occ_cfg, eye, wall_area, wall_scene);
                EXPECT_TRUE(occ_frame.active);
                EXPECT_TRUE(occ_frame.occluded);
            }

            auto run_silhouette_pass = [&](const std::vector<std::shared_ptr<RenderModel>>& actor_models,
                                           bool enable_floor_guard,
                                           const char* filename) {
                PreviewScene sil_scene;
                sil_scene.is_area = true;
                sil_scene.area_width = 1;
                sil_scene.area_height = 1;
                sil_scene.add(solid_wall);
                sil_scene.static_area_model_info.back() = {
                    .kind = nw::ObjectType::tile,
                    .tile_x = 0,
                    .tile_y = 0,
                    .static_candidate = true,
                };
                for (const auto& actor_model : actor_models) {
                    sil_scene.add(actor_model);
                    sil_scene.static_area_model_info.back() = {
                        .kind = nw::ObjectType::creature,
                        .object = make_handle(10, nw::ObjectType::creature),
                        .tile_x = 0,
                        .tile_y = 0,
                        .static_candidate = false,
                    };
                }
                PreviewPreparedModelDraws sil_prepared;
                PreparedModelSurfaceDrawList sil_surfaces;
                collect_prepared_model_surface_draws(sil_prepared, sil_surfaces, sil_scene);
                std::vector<PreparedModelSurfaceDraw> world_draws;
                std::vector<PreparedModelSurfaceDraw> actor_draws;
                for (const auto& d : sil_surfaces.draws) {
                    if (sil_scene.static_area_model_info[d.instance_source_index].object
                        == make_handle(10, nw::ObjectType::creature)) {
                        actor_draws.push_back(d);
                    } else {
                        world_draws.push_back(d);
                    }
                }

                RenderContext sil_render = render;
                if (enable_floor_guard) {
                    sil_render.camera_occlusion = SceneCameraOcclusion{
                        .enabled = true,
                        .focus_position = focus,
                        // feet.z = 0.0 -> floor_cutoff_z = 0.5 -> sole discard below z = 0.15
                        .floor_cutoff_z = 0.5f,
                    };
                }

                auto* cmd = nw::gfx::begin_frame(ctx);
                EXPECT_NE(cmd, nullptr);
                nw::gfx::cmd_begin_render(cmd, {}, nw::gfx::RenderLoadOp::clear);
                nw::gfx::cmd_set_viewport(cmd, 0, 0, 64, 64, 0, 1);
                nw::gfx::cmd_set_scissor(cmd, 0, 0, 64, 64);
                const auto view_ctx = prepare_render_model_view(service.model_render_context(), sil_render);
                render_prepared_render_model_surface_draws(view_ctx, cmd, sil_scene, world_draws,
                    sil_render, RenderPassSelection::opaque_cutout, &sil_surfaces.render_model_skins);
                render_prepared_render_model_surface_draws(view_ctx, cmd, sil_scene, actor_draws,
                    sil_render, RenderPassSelection::silhouette, &sil_surfaces.render_model_skins);
                render_prepared_render_model_surface_draws(view_ctx, cmd, sil_scene, actor_draws,
                    sil_render, RenderPassSelection::opaque_cutout, &sil_surfaces.render_model_skins);
                nw::gfx::cmd_end_render(cmd);

                const auto png = temp_dir / filename;
                EXPECT_TRUE(nw::gfx::capture_screenshot(ctx, cmd, png.c_str()));
                return nw::Image{png};
            };

            const nw::Image occluded_img = run_silhouette_pass(
                {actor_torso_behind, actor_arm_behind}, true, "sil_occluded.png");
            ASSERT_TRUE(occluded_img.valid());
            const nw::Image visible_img = run_silhouette_pass(
                {actor_front}, true, "sil_visible.png");
            ASSERT_TRUE(visible_img.valid());

            // 1. Wall outside actor footprint (10, 10): pure green baseline.
            const uint8_t* occ_wall = occluded_img.data() + (10u * occluded_img.width() + 10u) * 4u;
            EXPECT_GT(occ_wall[1], 140u);
            EXPECT_LT(occ_wall[2], 70u);

            // 2. Multi-part overlap check: single-layer torso (x=28, y=32) vs. torso+arm overlap
            //    (x=36, y=32) must produce IDENTICAL blended RGB via stencil write-once.
            const uint8_t* occ_single = occluded_img.data() + (32u * occluded_img.width() + 28u) * 4u;
            const uint8_t* occ_overlap = occluded_img.data() + (32u * occluded_img.width() + 36u) * 4u;
            EXPECT_GT(occ_single[2], static_cast<uint32_t>(occ_wall[2]) + 30u);
            EXPECT_LT(occ_single[0], 120u);
            EXPECT_EQ(occ_overlap[0], occ_single[0]);
            EXPECT_EQ(occ_overlap[1], occ_single[1]);
            EXPECT_EQ(occ_overlap[2], occ_single[2]);

            // 3. Sole-level floor guard: torso extends down to z=-0.2 (below feet.z + 0.15m = 0.15),
            //    projected near y_pixel = 45 (world z ~ -0.1) -> discarded, stays pure wall!
            const uint8_t* occ_sole = occluded_img.data() + (45u * occluded_img.width() + 28u) * 4u;
            EXPECT_EQ(occ_sole[2], occ_wall[2]);

            // 4. Unoccluded actor in front of wall: pure red, zero self-silhouetting!
            const uint8_t* vis_center = visible_img.data() + (32u * visible_img.width() + 32u) * 4u;
            EXPECT_GT(vis_center[0], 150u);
            EXPECT_LE(vis_center[2], static_cast<uint32_t>(occ_wall[2]) + 2u);

            // 5. Whole-mesh tile_fade rendering: fadeable (tile_fade = 1) green foreground wall
            //    in front of red actor dissolves via 4x4 Bayer dither at fade = 0.5 (both red & green
            //    pixels present across a 4x4 block) and is completely skipped at fade = 1.0 (pure red!),
            //    while a tile_fade = 0 solid wall stays opaque even when its model fade is 1.0.
            auto fadeable_wall = make_gpu_quad_model(ctx, service, -2.5f, 2.5f, 0.0f, -1.5f, 2.6f,
                {0.05f, 1.0f, 0.05f}, {0.0f, -1.0f, 0.0f}, 1u, lighting, false);
            auto render_with_wall_fade = [&](const std::shared_ptr<RenderModel>& wall_model,
                                             TileCutaway wall_fade, const char* filename) {
                PreviewScene fade_scene;
                fade_scene.is_area = true;
                fade_scene.area_width = 1;
                fade_scene.area_height = 1;
                fade_scene.add(wall_model);
                fade_scene.static_area_model_info.back() = {
                    .kind = nw::ObjectType::tile,
                    .tile_x = 0,
                    .tile_y = 0,
                    .static_candidate = true,
                };
                fade_scene.add(actor_torso_behind);
                fade_scene.static_area_model_info.back() = {
                    .kind = nw::ObjectType::creature,
                    .object = make_handle(10, nw::ObjectType::creature),
                    .tile_x = 0,
                    .tile_y = 0,
                    .static_candidate = false,
                };
                PreviewPreparedModelDraws fade_prepared;
                PreparedModelSurfaceDrawList fade_surfaces;
                collect_prepared_model_surface_draws(fade_prepared, fade_surfaces, fade_scene);
                const std::array model_fades{wall_fade, TileCutaway{}};

                auto* cmd = nw::gfx::begin_frame(ctx);
                EXPECT_NE(cmd, nullptr);
                nw::gfx::cmd_begin_render(cmd, {}, nw::gfx::RenderLoadOp::clear);
                nw::gfx::cmd_set_viewport(cmd, 0, 0, 64, 64, 0, 1);
                nw::gfx::cmd_set_scissor(cmd, 0, 0, 64, 64);
                const auto view_ctx = prepare_render_model_view(service.model_render_context(), render);
                render_prepared_render_model_surface_draws(view_ctx, cmd, fade_scene, fade_surfaces.draws,
                    render, RenderPassSelection::opaque_cutout, &fade_surfaces.render_model_skins,
                    nullptr, model_fades);
                nw::gfx::cmd_end_render(cmd);

                const auto png = temp_dir / filename;
                EXPECT_TRUE(nw::gfx::capture_screenshot(ctx, cmd, png.c_str()));
                return nw::Image{png};
            };

            const nw::Image dither_img = render_with_wall_fade(fadeable_wall, {.direct = 0.5f}, "tilefade_half.png");
            ASSERT_TRUE(dither_img.valid());
            uint32_t red_pixels = 0;
            uint32_t green_pixels = 0;
            for (uint32_t py = 28u; py < 36u; ++py) {
                for (uint32_t px = 28u; px < 36u; ++px) {
                    const uint8_t* p = dither_img.data() + (py * dither_img.width() + px) * 4u;
                    if (p[0] > 140u && p[1] < 80u) ++red_pixels;
                    if (p[1] > 140u && p[0] < 80u) ++green_pixels;
                }
            }
            EXPECT_GT(red_pixels, 0u);
            EXPECT_GT(green_pixels, 0u);

            const nw::Image full_fade_img = render_with_wall_fade(fadeable_wall, {.direct = 1.0f}, "tilefade_full.png");
            ASSERT_TRUE(full_fade_img.valid());
            const uint8_t* ff_center = full_fade_img.data() + (32u * full_fade_img.width() + 32u) * 4u;
            EXPECT_GT(ff_center[0], 150u);
            EXPECT_LT(ff_center[1], 70u);

            const auto adjacent = render_with_wall_fade(fadeable_wall, {.neighbor = 1.0f}, "adjacent_wall.png");
            ASSERT_TRUE(adjacent.valid());
            const size_t green = (32u * adjacent.width() + 32u) * 4u + 1u;
            EXPECT_GT(adjacent.data()[green], 140u);
            fadeable_wall->primitives.front().tile_fade = kTileFadeNeighbor;
            const auto cut = render_with_wall_fade(fadeable_wall, {.neighbor = 1.0f}, "adjacent_roof.png");
            ASSERT_TRUE(cut.valid());
            EXPECT_LT(cut.data()[green], 70u);

            const nw::Image solid_stays_img = render_with_wall_fade(solid_wall, {.direct = 1.0f}, "tilefade_solid_stays.png");
            ASSERT_TRUE(solid_stays_img.valid());
            const uint8_t* ss_center = solid_stays_img.data() + (32u * solid_stays_img.width() + 32u) * 4u;
            EXPECT_GT(ss_center[1], 140u);
            EXPECT_LT(ss_center[0], 70u);

            nw::gfx::wait_idle(ctx);
            fadeable_wall->release_gpu_resources();
            solid_wall->release_gpu_resources();
            actor_torso_behind->release_gpu_resources();
            actor_arm_behind->release_gpu_resources();
            actor_front->release_gpu_resources();
        }
        nw::gfx::wait_idle(ctx);
    }

    nw::gfx::wait_idle(ctx);
    nw::gfx::destroy_context(ctx);
    const auto report = nw::gfx::validation_report(core);
    EXPECT_EQ(report.error_count, 0u) << report.first_error;
    EXPECT_EQ(report.warning_count, 0u) << report.first_warning;
    nw::gfx::destroy_core(core);
    if (owns_video) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
}

TEST(RenderViewerCameraOcclusion, TileFadeClassifiesFadeableVsSolidNeighborPropagationAndSmoothFade)
{
    PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 3;
    scene.area_height = 2;

    const nw::ObjectHandle pc_handle = make_handle(100, nw::ObjectType::creature);

    // 0: Tile (0,0) — building upper wall tagged tile_fade = 1 in y in [2.5, 3.0], z in [0, 6].
    add_area_record(scene,
        make_synthetic_box_model({{3.0f, 2.5f, 0.0f}, {7.0f, 3.0f, 6.0f}}, 1u),
        nw::ObjectType::tile, nw::ObjectHandle{}, 0, 0);
    // 1: Tile (1,0) — adjacent neighbor tile tagged tile_fade = 4 (neighbor fade, off to the side).
    add_area_record(scene,
        make_synthetic_box_model({{12.0f, 2.5f, 0.0f}, {17.0f, 3.0f, 6.0f}}, 4u),
        nw::ObjectType::tile, nw::ObjectHandle{}, 1, 0);
    // 2: Tile (2,0) — distant tile tagged tile_fade = 4 (not 8-connected to (0,0), must NOT fade).
    add_area_record(scene,
        make_synthetic_box_model({{22.0f, 2.5f, 0.0f}, {27.0f, 3.0f, 6.0f}}, 4u),
        nw::ObjectType::tile, nw::ObjectHandle{}, 2, 0);
    // 3: Tile (0,1) — camera-enclosing fadeable roof box around (5, 14, 4) tagged tile_fade = 1.
    add_area_record(scene,
        make_synthetic_box_model({{1.0f, 11.0f, 1.0f}, {9.0f, 19.0f, 8.0f}}, 1u),
        nw::ObjectType::tile, nw::ObjectHandle{}, 0, 1);
    // 4: Tile (1,1) — base cutaway cap tagged tile_fade = 2 (MUST stay solid, never neighbor-fade!).
    add_area_record(scene,
        make_synthetic_box_model({{12.0f, 12.5f, 0.0f}, {17.0f, 13.0f, 3.0f}}, 2u),
        nw::ObjectType::tile, nw::ObjectHandle{}, 1, 1);

    AreaRenderScene area_scene;
    area_scene.rebuild(scene);
    ASSERT_EQ(area_scene.bounds().size(), 5u);

    // Query 0: sightline passes through tile (0,0) (tile_fade = 1) ONLY — no solid tile_fade = 0/2!
    // Must fade tile (0,0) AND 8-connected neighbor tile (1,0) (tile_fade = 4), NOT distant (2,0)
    // and NOT adjacent base-only tile (1,1) (tile_fade = 2), and must NOT trigger solid silhouette.
    const CameraOcclusionQuery q_fade_only{
        .camera_position = {5.0f, -2.0f, 2.5f},
        .focus_position = {5.0f, 5.0f, 1.25f},
        .floor_cutoff_z = 0.5f,
        .probe_radius = 0.35f,
        .ignored_object = pc_handle,
    };
    std::array<CameraOcclusionQueryResult, 1> results{};
    std::vector<uint32_t> faded_records;
    ASSERT_TRUE(evaluate_area_camera_occlusion_queries(
        std::span{&q_fade_only, 1u}, area_scene, scene, results, &faded_records));
    EXPECT_TRUE(results[0].valid);
    EXPECT_FALSE(results[0].occluded);
    EXPECT_TRUE(results[0].fade_occluded);
    EXPECT_EQ(results[0].faded_record_count, 2u);
    EXPECT_NE(std::find(faded_records.begin(), faded_records.end(), 0u), faded_records.end());
    EXPECT_NE(std::find(faded_records.begin(), faded_records.end(), 1u), faded_records.end());
    EXPECT_EQ(std::find(faded_records.begin(), faded_records.end(), 2u), faded_records.end());
    EXPECT_EQ(std::find(faded_records.begin(), faded_records.end(), 4u), faded_records.end());

    // Smooth fade transition over time: fade out at dt = 0.08s (half of 0.16s -> ~0.5),
    // then clear sightline fades smoothly back toward 0.0.
    AreaCameraOcclusionFrame frame;
    CameraOcclusionConfig cfg{};
    cfg.enabled = true;
    cfg.focus_position = {5.0f, 5.0f, 1.25f};
    cfg.floor_cutoff_z = 0.5f;
    cfg.ignored_object = pc_handle;
    cfg.fade_out_seconds = 0.16f;
    cfg.fade_in_seconds = 0.20f;

    (void)update_area_camera_occlusion_frame(frame, cfg, {5.0f, -2.0f, 2.5f}, area_scene, scene, 0.08f);
    ASSERT_TRUE(frame.active);
    ASSERT_TRUE(frame.has_active_fades);
    ASSERT_EQ(frame.model_fade_amounts.size(), 5u);
    EXPECT_NEAR(frame.model_fade_amounts[0].direct, 0.5f, 1.0e-3f);
    EXPECT_FLOAT_EQ(frame.model_fade_amounts[1].direct, 0.0f);
    EXPECT_NEAR(frame.model_fade_amounts[1].neighbor, 0.5f, 1.0e-3f);
    EXPECT_FLOAT_EQ(frame.model_fade_amounts[2].neighbor, 0.0f);
    EXPECT_FLOAT_EQ(frame.model_fade_amounts[4].neighbor, 0.0f);

    (void)update_area_camera_occlusion_frame(frame, cfg, {5.0f, -2.0f, 2.5f}, area_scene, scene, 0.10f);
    EXPECT_FLOAT_EQ(frame.model_fade_amounts[0].direct, 1.0f);

    // Move camera into open air next to tile (0,1) looking away from all buildings:
    // tile (0,1) must NOT fade because nothing obstructs sightline, while tile (0,0) eases back in.
    cfg.focus_position = {5.0f, 25.0f, 1.25f};
    (void)update_area_camera_occlusion_frame(frame, cfg, {5.0f, 20.5f, 4.0f}, area_scene, scene, 0.10f);
    EXPECT_FLOAT_EQ(frame.model_fade_amounts[3].direct, 0.0f);
    EXPECT_NEAR(frame.model_fade_amounts[0].direct, 0.5f, 1.0e-3f);

    // Move camera inside tile (0,1)'s hollow wall looking out through its far face toward focus:
    // double-sided sightline intersection fades tile (0,1) cleanly!
    (void)update_area_camera_occlusion_frame(frame, cfg, {5.0f, 14.0f, 4.0f}, area_scene, scene, 0.10f);
    EXPECT_GT(frame.model_fade_amounts[3].direct, 0.5f);

    // A direct-only fade still reaches picking and drawing while it eases in.
    frame.model_fade_amounts.assign(5, {});
    frame.model_fade_amounts[0].direct = 0.8f;
    (void)update_area_camera_occlusion_frame(frame, cfg, cfg.focus_position, area_scene, scene, 0.01f);
    ASSERT_EQ(frame.active_model_fade_amounts().size(), 5u);
    EXPECT_GT(frame.model_fade_amounts[0].direct, 0.0f);
    EXPECT_FLOAT_EQ(frame.model_fade_amounts[0].neighbor, 0.0f);
}

TEST(RenderViewerCameraOcclusion, ClickThroughPassesThroughFadedRoofAndCanopyOntoGroundAndObjects)
{
    // Each square covers the same XY footprint.
    const std::array<AreaSurfaceTriangle, 6> tris{{
        // Solid street quad at z = 0
        {{0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 0.0f}},
        {{0.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 0.0f}, {0.0f, 10.0f, 0.0f}},
        // Fadeable roof quad at z = 6
        {{0.0f, 0.0f, 6.0f}, {10.0f, 0.0f, 6.0f}, {10.0f, 10.0f, 6.0f}},
        {{0.0f, 0.0f, 6.0f}, {10.0f, 10.0f, 6.0f}, {0.0f, 10.0f, 6.0f}},
        // Neighbor-cut canopy at z = 8
        {{0, 0, 8}, {10, 0, 8}, {10, 10, 8}},
        {{0, 0, 8}, {10, 10, 8}, {0, 10, 8}},
    }};
    const std::array<AreaSurfaceRange, 1> ranges{{
        {
            .bounds = {{0.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 8.0f}},
            .first_triangle = 0u,
            .triangle_count = 6u,
            .fadeable_triangle_count = 4u,
            .neighbor_triangle_count = 2u,
        },
    }};
    const std::array<AreaSurfaceInstance, 1> instances{{
        {
            .bounds = {{0.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 8.0f}},
            .root = glm::mat4{1.0f},
            .inverse_root = glm::mat4{1.0f},
            .geometry_index = 0u,
        },
    }};
    const ViewerRay down_ray{.origin = {5.0f, 5.0f, 12.0f}, .direction = {0.0f, 0.0f, -1.0f}};

    // Opaque geometry receives the first hit on the canopy.
    AreaSurfaceHit opaque_hit{};
    const std::array opaque_fade{TileCutaway{}};
    trace_area_surface_instances(
        std::span{&down_ray, 1u}, ranges, tris, instances, std::span{&opaque_hit, 1u}, opaque_fade);
    ASSERT_EQ(opaque_hit.status, AreaSurfaceHitStatus::hit);
    EXPECT_NEAR(opaque_hit.position.z, 8.0f, 1.0e-3f);

    const std::array adjacent_fade{TileCutaway{.neighbor = 1.0f}};
    trace_area_surface_instances(std::span{&down_ray, 1u}, ranges, tris, instances,
        std::span{&opaque_hit, 1u}, adjacent_fade);
    ASSERT_EQ(opaque_hit.status, AreaSurfaceHitStatus::hit);
    EXPECT_NEAR(opaque_hit.position.z, 6.0f, 1.0e-3f);

    // Faded tile (fade = 0.8): ray passes straight through roof onto street at z = 0!
    AreaSurfaceHit faded_hit{};
    const std::array active_fade{TileCutaway{.direct = 0.8f}};
    trace_area_surface_instances(
        std::span{&down_ray, 1u}, ranges, tris, instances, std::span{&faded_hit, 1u}, active_fade);
    ASSERT_EQ(faded_hit.status, AreaSurfaceHitStatus::hit);
    EXPECT_NEAR(faded_hit.position.z, 0.0f, 1.0e-3f);
}

} // namespace
