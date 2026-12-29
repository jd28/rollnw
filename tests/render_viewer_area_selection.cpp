#include "smalls_property_tree.hpp"

#include <gtest/gtest.h>

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectDisplay.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/render/model_asset.hpp>
#include <nw/render/viewer/area_render_scene.hpp>
#include <nw/render/viewer/preview_scene.hpp>
#include <nw/render/viewer/scene_debug.hpp>
#include <nw/render/viewer/session.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/smalls/runtime.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>

namespace {

using namespace std::literals;

namespace viewer = nw::render::viewer;

constexpr uint8_t kRenderEnabled = viewer::AreaRenderScene::RecordFlag::render_enabled;

nw::render::Bounds test_bounds(float x, float y = 0.0f)
{
    return {
        .min = {x, y, 0.0f},
        .max = {x + 1.0f, y + 1.0f, 1.0f},
    };
}

struct LiveObjects {
    ~LiveObjects()
    {
        for (const auto handle : handles) {
            if (nw::kernel::objects().valid(handle)) {
                nw::kernel::objects().destroy(handle);
            }
        }
    }

    template <typename T>
    nw::ObjectHandle make()
    {
        auto* object = nw::kernel::objects().make<T>();
        EXPECT_NE(object, nullptr);
        if (!object) {
            return nw::ObjectHandle{};
        }
        handles.push_back(object->handle());
        return object->handle();
    }

    std::vector<nw::ObjectHandle> handles;
};

struct TestGfxRuntime {
    nw::gfx::Core* core = nullptr;
    nw::gfx::Context* context = nullptr;
    bool owns_sdl_video = false;

    ~TestGfxRuntime()
    {
        if (context) {
            nw::gfx::wait_idle(context);
            nw::gfx::destroy_context(context);
        }
        if (core) {
            nw::gfx::destroy_core(core);
        }
        if (owns_sdl_video) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
    }

    bool initialize()
    {
        if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) == 0u) {
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
            if (!SDL_Init(SDL_INIT_VIDEO)) {
                return false;
            }
            owns_sdl_video = true;
        }

        nw::gfx::CoreConfig core_config{};
        core_config.app_name = "rollnw_test";
        core_config.enable_validation = false;
        core = nw::gfx::create_core(core_config);
        if (!core) {
            return false;
        }

        nw::gfx::ContextDesc context_desc{};
        context_desc.width = 64;
        context_desc.height = 64;
        context = nw::gfx::create_context(core, context_desc);
        return context != nullptr;
    }
};

std::unique_ptr<nw::render::RenderModel> make_selection_model(
    nw::gfx::Context* context,
    const std::array<glm::vec3, 3>& positions,
    nw::render::Bounds bounds)
{
    std::array<nw::render::Vertex, 3> vertices;
    for (size_t i = 0; i < positions.size(); ++i) {
        vertices[i].position = positions[i];
    }
    constexpr std::array<uint16_t, 3> indices{0u, 1u, 2u};

    auto model = std::make_unique<nw::render::RenderModel>();
    model->materials.push_back(nw::render::Material{});
    nw::render::Primitive primitive;
    primitive.vertex_count = static_cast<uint32_t>(vertices.size());
    primitive.index_count = static_cast<uint32_t>(indices.size());
    primitive.index_stride = sizeof(uint16_t);
    primitive.bounds = bounds;
    primitive.vertices = nw::gfx::create_buffer(context, nw::gfx::BufferDesc{
                                                             .size = sizeof(vertices),
                                                             .usage = nw::gfx::BufferUsage::Vertex,
                                                             .cpu_visible = true,
                                                         });
    primitive.indices = nw::gfx::create_buffer(context, nw::gfx::BufferDesc{
                                                            .size = sizeof(indices),
                                                            .usage = nw::gfx::BufferUsage::Index,
                                                            .cpu_visible = true,
                                                        });
    auto* vertex_data = nw::gfx::map_buffer(primitive.vertices);
    auto* index_data = nw::gfx::map_buffer(primitive.indices);
    if (!vertex_data || !index_data) {
        if (vertex_data) {
            nw::gfx::unmap_buffer(primitive.vertices);
        }
        if (index_data) {
            nw::gfx::unmap_buffer(primitive.indices);
        }
        if (primitive.vertices.valid()) {
            nw::gfx::destroy_buffer(primitive.vertices);
        }
        if (primitive.indices.valid()) {
            nw::gfx::destroy_buffer(primitive.indices);
        }
        return nullptr;
    }
    std::memcpy(vertex_data, vertices.data(), sizeof(vertices));
    std::memcpy(index_data, indices.data(), sizeof(indices));
    nw::gfx::unmap_buffer(primitive.vertices);
    nw::gfx::unmap_buffer(primitive.indices);

    model->primitives.push_back(primitive);
    model->bounds = bounds;
    return model;
}

void destroy_selection_model_buffers(viewer::PreviewScene& scene)
{
    for (auto& model : scene.static_models) {
        if (!model) {
            continue;
        }
        for (auto& primitive : model->primitives) {
            if (primitive.vertices.valid()) {
                nw::gfx::destroy_buffer(primitive.vertices);
                primitive.vertices = {};
            }
            if (primitive.indices.valid()) {
                nw::gfx::destroy_buffer(primitive.indices);
                primitive.indices = {};
            }
        }
    }
}

nw::Sound* make_test_sound(
    bool positional,
    bool random_position = false,
    float distance_min = 3.0f,
    float distance_max = 12.0f)
{
    nw::GffBuilder builder{nw::Sound::serial_id};
    builder.top.add_field("TemplateResRef", nw::Resref{"test_sound"});
    builder.top.add_field("MinDistance", distance_min);
    builder.top.add_field("MaxDistance", distance_max);
    builder.top.add_field("Elevation", 1.0f);
    builder.top.add_field("Positional", uint8_t{positional});
    builder.top.add_field("RandomPosition", uint8_t{random_position});
    builder.build();
    nw::ResourceData resource;
    resource.bytes = builder.to_byte_array();
    nw::Gff gff{std::move(resource)};
    if (!gff.valid()) { return nullptr; }

    auto* sound = nw::kernel::objects().make<nw::Sound>();
    if (!sound || !nw::deserialize(sound, gff.toplevel(), nw::SerializationProfile::blueprint)) {
        if (sound) {
            nw::kernel::objects().destroy(sound->handle());
        }
        return nullptr;
    }
    return sound;
}

viewer::ViewerRay pointer_test_ray(const viewer::Camera& camera,
    viewer::ViewerViewport viewport, glm::vec2 pixel)
{
    const auto inverse = glm::inverse(camera.get_projection_matrix() * camera.get_view_matrix());
    const auto ndc = (pixel - glm::vec2{viewport.x, viewport.y})
            / glm::vec2{viewport.width, viewport.height} * 2.0f
        - 1.0f;
    auto near = inverse * glm::vec4{ndc, 0.0f, 1.0f};
    auto far = inverse * glm::vec4{ndc, 1.0f, 1.0f};
    near /= near.w;
    far /= far.w;
    return {glm::vec3{near}, glm::vec3{far - near}};
}

std::unique_ptr<nw::render::RenderModel> make_thin_pointer_model(
    nw::gfx::Context* context, const viewer::Camera& camera,
    viewer::ViewerViewport viewport, glm::vec2 center, float z = 0.0f)
{
    const std::array pixels{center + glm::vec2{-30.0f, -0.2f},
        center + glm::vec2{30.0f, -0.2f}, center + glm::vec2{0.0f, 0.2f}};
    std::array<glm::vec3, 3> positions;
    nw::render::Bounds bounds{.min = glm::vec3{std::numeric_limits<float>::infinity()},
        .max = glm::vec3{-std::numeric_limits<float>::infinity()}};
    for (size_t index = 0; index < pixels.size(); ++index) {
        const auto ray = pointer_test_ray(camera, viewport, pixels[index]);
        positions[index] = ray.origin + ray.direction * ((z - ray.origin.z) / ray.direction.z);
        bounds.min = glm::min(bounds.min, positions[index]);
        bounds.max = glm::max(bounds.max, positions[index]);
    }
    return make_selection_model(context, positions, bounds);
}

TEST(RenderViewerAreaSelection, ThinItemPointerToleranceIsBoundedInViewportPixels)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) GTEST_SKIP() << "headless graphics context unavailable";
    LiveObjects live;
    const auto item = live.make<nw::Item>();
    const auto trigger = live.make<nw::Trigger>();
    const viewer::ViewerViewport viewport{23, 31, 200, 200};
    for (const auto mode : {viewer::Camera::ProjectionMode::perspective, viewer::Camera::ProjectionMode::orthographic}) {
        for (float distance : {10.0f, 40.0f}) {
            SCOPED_TRACE(static_cast<int>(mode));
            SCOPED_TRACE(distance);
            viewer::Camera camera;
            camera.set_aspect_ratio(1.0f);
            camera.set_orbit_view({0.0f, 0.0f, 0.0f}, distance, 45.0f, 60.0f, mode);
            // Also exercise clipping of assistance samples at a viewport edge.
            for (const glm::vec2 center : {glm::vec2{123.0f, 131.0f}, glm::vec2{24.0f, 32.0f}}) {
                SCOPED_TRACE(center.x);
                viewer::PreviewScene scene;
                auto model = make_thin_pointer_model(gfx.context, camera, viewport, center);
                ASSERT_TRUE(model);
                scene.add(std::move(model));
                scene.static_area_model_info.back() = {.kind = nw::ObjectType::item, .object = item};
                viewer::AreaRenderScene records;
                records.rebuild(scene);
                const std::array pixels{center, center + glm::vec2{0.0f, 4.0f},
                    center + glm::vec2{0.0f, 6.0f}, center + glm::vec2{0.0f, 18.0f},
                    center + glm::vec2{18.5f, 13.5f}, center + glm::vec2{0.0f, 19.0f}};
                EXPECT_EQ(viewer::select_area_object(pointer_test_ray(camera, viewport, pixels[1]), records, scene).status,
                    viewer::AreaObjectSelectionStatus::miss);
                std::array<viewer::AreaObjectSelection, pixels.size()> hits;
                viewer::select_area_pointer_objects(pixels, camera, viewport, records, scene, hits);
                for (size_t index = 0; index + 1 < hits.size(); ++index) {
                    SCOPED_TRACE(index);
                    EXPECT_EQ(hits[index].status, viewer::AreaObjectSelectionStatus::hit);
                    EXPECT_EQ(hits[index].object, item);
                    EXPECT_NEAR(hits[index].position.z, 0.0f, 1.0e-4f);
                }
                EXPECT_EQ(hits.back().status, viewer::AreaObjectSelectionStatus::miss);
                viewer::select_area_pointer_objects(pixels, camera, viewport, records, scene, hits,
                    {.target = viewer::AreaObjectSelectionTarget::tile});
                for (const auto& hit : hits)
                    EXPECT_EQ(hit.status, viewer::AreaObjectSelectionStatus::miss);
                scene.static_model_instance(0)->visible = false;
                records.refresh_runtime_records(scene);
                viewer::select_area_pointer_objects(pixels, camera, viewport, records, scene, hits);
                for (const auto& hit : hits)
                    EXPECT_EQ(hit.status, viewer::AreaObjectSelectionStatus::miss);
                scene.static_model_instance(0)->visible = true;
                records.refresh_runtime_records(scene);

                // Authored trigger footprints must not swallow nearby items.
                scene.debug_shape_selection_points = {{-100.0f, -100.0f, 0.0f},
                    {100.0f, -100.0f, 0.0f}, {100.0f, 100.0f, 0.0f}, {-100.0f, 100.0f, 0.0f}};
                scene.debug_shape_selection_ranges.push_back({.bounds = {.min = {-100.0f, -100.0f, 0.0f}, .max = {100.0f, 100.0f, 0.0f}},
                    .object = trigger,
                    .point_count = 4,
                    .category = viewer::DebugShapeCategory::trigger});
                viewer::select_area_pointer_objects(pixels, camera, viewport, records, scene, hits);
                EXPECT_EQ(hits[1].object, item);
                EXPECT_EQ(hits[2].object, item);
                EXPECT_EQ(hits.back().object, trigger);
                viewer::select_area_pointer_objects(pixels, camera, viewport, records, scene, hits,
                    {.triggers_enabled = false});
                EXPECT_EQ(hits.back().status, viewer::AreaObjectSelectionStatus::miss);
                destroy_selection_model_buffers(scene);
            }
        }
    }
}

TEST(RenderViewerAreaSelection, ItemPointerAssistancePreservesDirectHitsAndRespectsOcclusion)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) GTEST_SKIP() << "headless graphics context unavailable";
    LiveObjects live;
    const auto item = live.make<nw::Item>();
    const auto blocker = live.make<nw::Placeable>();
    const auto near_item = live.make<nw::Item>();
    const viewer::ViewerViewport viewport{0, 0, 200, 200};
    viewer::Camera camera;
    camera.set_aspect_ratio(1.0f);
    camera.set_orbit_view({0.0f, 0.0f, 0.0f}, 10.0f, 45.0f, 60.0f);
    const glm::vec2 center{100.0f, 100.0f};
    for (const auto kind : {nw::ObjectType::placeable, nw::ObjectType::tile}) {
        viewer::PreviewScene scene;
        auto item_model = make_thin_pointer_model(gfx.context, camera, viewport, center);
        auto blocker_model = make_thin_pointer_model(gfx.context, camera, viewport, center, 1.0f);
        ASSERT_TRUE(item_model);
        ASSERT_TRUE(blocker_model);
        scene.add(std::move(item_model));
        scene.static_area_model_info.back() = {.kind = nw::ObjectType::item, .object = item};
        scene.add(std::move(blocker_model));
        scene.static_area_model_info.back() = {.kind = kind,
            .object = kind == nw::ObjectType::tile ? nw::ObjectHandle{} : blocker,
            .tile_x = 0,
            .tile_y = 0};
        viewer::AreaRenderScene records;
        records.rebuild(scene);
        const std::array pixels{center + glm::vec2{0.0f, 15.0f}};
        std::array<viewer::AreaObjectSelection, 1> hits;
        viewer::select_area_pointer_objects(pixels, camera, viewport, records, scene, hits);
        EXPECT_EQ(hits[0].status, viewer::AreaObjectSelectionStatus::miss);

        // Exact pointer hits obey tile occlusion too, not only assisted hits.
        viewer::select_area_pointer_objects(std::span{&center, 1u}, camera, viewport, records, scene, hits);
        if (kind == nw::ObjectType::tile) {
            EXPECT_EQ(hits[0].status, viewer::AreaObjectSelectionStatus::miss);
        } else {
            EXPECT_EQ(hits[0].object, blocker);
        }

        // A nearer screen-space item wins over a farther offset, but never
        // steals a direct mesh hit from the object actually under the pointer.
        auto near_model = make_thin_pointer_model(gfx.context, camera, viewport,
            center + glm::vec2{0.0f, 3.0f});
        ASSERT_TRUE(near_model);
        scene.add(std::move(near_model));
        scene.static_area_model_info.back() = {.kind = nw::ObjectType::item, .object = near_item};
        records.rebuild(scene);
        viewer::select_area_pointer_objects(pixels, camera, viewport, records, scene, hits);
        EXPECT_EQ(hits[0].object, near_item);
        if (kind == nw::ObjectType::placeable) {
            viewer::select_area_pointer_objects(std::span{&center, 1u}, camera, viewport, records, scene, hits);
            EXPECT_EQ(hits[0].object, blocker);
        }
        destroy_selection_model_buffers(scene);
    }
}

TEST(RenderViewerAreaSelection, PointerSelectionRejectsMalformedBatchesAndCoordinates)
{
    viewer::PreviewScene scene;
    viewer::AreaRenderScene records;
    records.rebuild(scene);
    viewer::Camera camera;
    const viewer::ViewerViewport viewport{23, 31, 200, 200};
    const std::array pixels{glm::vec2{23.0f, 31.0f}, glm::vec2{22.0f, 31.0f},
        glm::vec2{223.0f, 31.0f}, glm::vec2{23.0f, 231.0f},
        glm::vec2{std::numeric_limits<float>::quiet_NaN(), 31.0f}};
    std::array<viewer::AreaObjectSelection, 5> hits;
    viewer::select_area_pointer_objects(pixels, camera, viewport, records, scene, hits);
    EXPECT_EQ(hits.front().status, viewer::AreaObjectSelectionStatus::miss);
    for (size_t index = 1; index < hits.size(); ++index) {
        EXPECT_EQ(hits[index].status, viewer::AreaObjectSelectionStatus::invalid_input);
    }
    viewer::select_area_pointer_objects(pixels, camera, {}, records, scene, hits);
    for (const auto& hit : hits)
        EXPECT_EQ(hit.status, viewer::AreaObjectSelectionStatus::invalid_input);
    viewer::select_area_pointer_objects({}, camera, viewport, records, scene, hits);
    for (const auto& hit : hits)
        EXPECT_EQ(hit.status, viewer::AreaObjectSelectionStatus::invalid_input);
}

TEST(RenderViewerAreaSelection, WaterlineKeepsHullUndersidesWithoutPickingThem)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "headless graphics context unavailable"; }

    auto tile = make_selection_model(gfx.context, {{{0, 0, 0}, {10, 0, 0}, {0, 10, 0}}},
        {.min = {0, 0, 0}, .max = {10, 10, 0}});
    auto hull = make_selection_model(gfx.context, {{{2, 0, -1}, {2, 5, -1}, {4, 0, 1}}},
        {.min = {2, 0, -1}, .max = {4, 5, 1}});
    ASSERT_TRUE(tile);
    ASSERT_TRUE(hull);
    tile->materials.front().alpha_mode = nw::render::MaterialMode::water;
    tile->materials.push_back(hull->materials.front());
    tile->primitives.push_back(hull->primitives.front());
    tile->primitives.back().material = 1;
    hull->primitives.clear();
    tile->bounds = {.min = {0, 0, -1}, .max = {10, 10, 1}};

    viewer::PreviewScene scene;
    scene.add(std::move(tile));
    scene.static_area_model_info.back().kind = nw::ObjectType::tile;
    viewer::AreaRenderScene records;
    records.rebuild(scene);
    destroy_selection_model_buffers(scene);

    const auto map = viewer::build_water_shore_map(1, 1, 0, records.surface_ranges(),
        records.surface_triangles(), records.surface_instances());
    ASSERT_EQ(map.width, 64u);
    EXPECT_EQ(map.texels[6 * map.width + 19].r, 0);
    const auto hit = records.trace_surface({.origin = {3.5f, 0.5f, 2}, .direction = {0, 0, -1}});
    ASSERT_EQ(hit.status, viewer::AreaSurfaceHitStatus::hit);
    EXPECT_FLOAT_EQ(hit.position.z, 0.0f);
}

TEST(RenderViewerAreaSelection, UpdatesSharedSurfaceInstanceRowsAtomically)
{
    std::array<viewer::AreaSurfaceInstance, 3> instances;
    glm::mat4 translated{1.0f};
    translated[3] = {10.0f, 20.0f, 3.0f, 1.0f};
    const std::array updates{
        viewer::AreaSurfaceInstanceUpdate{
            .bounds = {.min = {0.0f, 0.0f, 0.0f},
                .max = {1.0f, 1.0f, 1.0f}},
            .root = glm::mat4{1.0f},
            .model_index = 0u,
            .geometry_index = 1u,
        },
        viewer::AreaSurfaceInstanceUpdate{
            .bounds = {.min = {10.0f, 20.0f, 3.0f},
                .max = {11.0f, 21.0f, 4.0f}},
            .root = translated,
            .model_index = 2u,
            .geometry_index = 0u,
        },
    };
    ASSERT_TRUE(viewer::update_area_surface_instances(
        updates, 2u, instances));
    EXPECT_EQ(instances[0].geometry_index, 1u);
    EXPECT_EQ(instances[1].geometry_index,
        viewer::kInvalidAreaRenderRecordIndex);
    EXPECT_EQ(instances[2].geometry_index, 0u);
    EXPECT_EQ(instances[2].inverse_root * translated,
        glm::mat4{1.0f});

    const auto retained = instances;
    auto invalid_updates = updates;
    invalid_updates[1].root[0].z = 0.5f;
    EXPECT_FALSE(viewer::update_area_surface_instances(
        invalid_updates, 2u, instances));
    EXPECT_EQ(instances[0].root, retained[0].root);
    EXPECT_EQ(instances[2].root, retained[2].root);
}

TEST(RenderViewerAreaSelection, TracesPlacedRowsAgainstSharedLocalGeometry)
{
    const std::array triangles{
        viewer::AreaSurfaceTriangle{
            .v0 = {0.0f, 0.0f, 0.0f},
            .v1 = {2.0f, 0.0f, 0.0f},
            .v2 = {0.0f, 2.0f, 0.0f},
        },
    };
    const std::array geometries{
        viewer::AreaSurfaceRange{
            .bounds = {.min = {0.0f, 0.0f, 0.0f},
                .max = {2.0f, 2.0f, 0.0f}},
            .first_triangle = 0u,
            .triangle_count = 1u,
        },
    };
    std::array<viewer::AreaSurfaceInstance, 2> instances;
    glm::mat4 translated{1.0f};
    translated[3] = {10.0f, 20.0f, 3.0f, 1.0f};
    const std::array updates{
        viewer::AreaSurfaceInstanceUpdate{
            .bounds = {.min = {0.0f, 0.0f, 0.0f},
                .max = {2.0f, 2.0f, 1.0f}},
            .root = glm::mat4{1.0f},
            .model_index = 0u,
            .geometry_index = 0u,
        },
        viewer::AreaSurfaceInstanceUpdate{
            .bounds = {.min = {10.0f, 20.0f, 3.0f},
                .max = {12.0f, 22.0f, 4.0f}},
            .root = translated,
            .model_index = 1u,
            .geometry_index = 0u,
        },
    };
    ASSERT_TRUE(viewer::update_area_surface_instances(
        updates, 1u, instances));

    const std::array rays{
        viewer::ViewerRay{
            .origin = {0.5f, 0.5f, 5.0f},
            .direction = {0.0f, 0.0f, -1.0f},
        },
        viewer::ViewerRay{
            .origin = {10.5f, 20.5f, 8.0f},
            .direction = {0.0f, 0.0f, -1.0f},
        },
    };
    std::array<viewer::AreaSurfaceHit, 2> hits;
    viewer::trace_area_surface_instances(
        rays, geometries, triangles, instances, hits);
    ASSERT_EQ(hits[0].status, viewer::AreaSurfaceHitStatus::hit);
    EXPECT_NEAR(hits[0].position.z, 0.0f, 1.0e-5f);
    ASSERT_EQ(hits[1].status, viewer::AreaSurfaceHitStatus::hit);
    EXPECT_NEAR(hits[1].position.z, 3.0f, 1.0e-5f);
    EXPECT_EQ(hits[1].range_index, 0u);
}

TEST(RenderViewerAreaSelection, UpdatesAllSceneRootsForOneSpatialRow)
{
    LiveObjects live;
    const auto creature = live.make<nw::Creature>();
    viewer::PreviewScene scene;
    for (int i = 0; i < 2; ++i) {
        auto model = std::make_unique<nw::render::RenderModel>();
        model->bounds = {
            .min = {-1.0f, -1.0f, -1.0f},
            .max = {1.0f, 1.0f, 1.0f},
        };
        scene.add(std::move(model));
        scene.static_area_model_info.back().object = creature;
    }

    const nw::ObjectSpatialState spatial{
        .owner = creature,
        .position = {5.0f, 6.0f, 7.0f},
        .orientation = {1.0f, 0.0f, 0.0f},
        .scale = {2.0f, 2.0f, 2.0f},
    };
    const std::array rows{spatial};
    const auto stats = viewer::update_area_object_spatial_states(scene, rows);
    EXPECT_EQ(stats.input_count, 1u);
    EXPECT_EQ(stats.rejected_input_count, 0u);
    EXPECT_EQ(stats.render_model_root_count, 2u);

    for (size_t i = 0; i < scene.static_models.size(); ++i) {
        const auto* instance = scene.static_model_instance(i);
        ASSERT_NE(instance, nullptr);
        EXPECT_EQ(glm::vec3(instance->root_transform[3]), spatial.position);
        EXPECT_EQ(instance->current_bounds.min, glm::vec3(3.0f, 4.0f, 5.0f));
        EXPECT_EQ(instance->current_bounds.max, glm::vec3(7.0f, 8.0f, 9.0f));
    }

    // The first update builds the retained lookup. A later topology change
    // must invalidate it so the newly added root participates immediately.
    auto added_model = std::make_unique<nw::render::RenderModel>();
    added_model->bounds = {
        .min = {-1.0f, -1.0f, -1.0f},
        .max = {1.0f, 1.0f, 1.0f},
    };
    scene.add(std::move(added_model));
    scene.static_area_model_info.back().object = creature;
    const auto added_stats = viewer::update_area_object_spatial_states(scene, rows);
    EXPECT_EQ(added_stats.render_model_root_count, 3u);

    auto invalid_spatial = spatial;
    invalid_spatial.scale.x = 0.0f;
    const std::array invalid_rows{invalid_spatial};
    const auto invalid_stats = viewer::update_area_object_spatial_states(scene, invalid_rows);
    EXPECT_EQ(invalid_stats.rejected_input_count, 1u);
    EXPECT_EQ(invalid_stats.render_model_root_count, 0u);
}

TEST(RenderViewerAreaSelection, ItemGroundPosesPreserveSharedBottomDuringSpatialUpdates)
{
    RecordProperty("area_render_source_bytes", sizeof(viewer::AreaRenderSourceInfo));
    LiveObjects live;
    viewer::PreviewScene scene;
    const std::array rotations{0, 1, 2, 0};
    const std::array offsets{4.0f, 4.0f, 3.0f, -2.0f};
    const std::array expected_x{
        glm::vec3{0.0f, 2.0f, 0.0f}, glm::vec3{0.0f, 0.0f, -4.0f},
        glm::vec3{0.0f, 2.0f, 0.0f}, glm::vec3{0.0f, 2.0f, 0.0f}};
    std::array<nw::ObjectSpatialState, 4> rows;
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto object = live.make<nw::Item>();
        rows[i] = {.owner = object, .position = {10.0f * float(i), 5.0f, 7.0f}, .orientation = {0.0f, 1.0f, 0.0f}, .scale = {2.0f, 3.0f, 4.0f}};
        for (int part = 0; part < 2; ++part) {
            auto model = std::make_unique<nw::render::RenderModel>();
            model->bounds = i == 3
                ? nw::render::Bounds{{-1.0f, -1.0f, 2.0f}, {1.0f, 1.0f, 3.0f}}
                : part == 0
                ? nw::render::Bounds{{-2.0f, -3.0f, -4.0f}, {1.0f, 2.0f, 3.0f}}
                : nw::render::Bounds{{-1.0f, -1.0f, 2.0f}, {4.0f, 1.0f, 5.0f}};
            scene.add(std::move(model));
            scene.static_area_model_info.back() = {
                .kind = nw::ObjectType::item, .object = object, .item_ground_rotation = rotations[i], .item_ground_offset = offsets[i]};
        }
    }
    for (int update = 0; update < 2; ++update) {
        const auto stats = viewer::update_area_object_spatial_states(scene, rows);
        EXPECT_EQ(stats.rejected_input_count, 0u);
        EXPECT_EQ(stats.render_model_root_count, 8u);
        for (size_t i = 0; i < rows.size(); ++i) {
            const auto* first = scene.static_model_instance(i * 2);
            const auto* second = scene.static_model_instance(i * 2 + 1);
            ASSERT_NE(first, nullptr);
            ASSERT_NE(second, nullptr);
            EXPECT_EQ(first->root_transform, second->root_transform);
            EXPECT_NEAR(glm::length(glm::vec3{first->root_transform[0]} - expected_x[i]), 0.0f, 1.0e-5f);
            EXPECT_NEAR(std::min(first->current_bounds.min.z, second->current_bounds.min.z),
                rows[i].position.z, 1.0e-5f);
            rows[i].position += glm::vec3{2.0f, 3.0f, -10.0f};
        }
    }
}

TEST(RenderViewerAreaSelection, UpdatesWaypointMarkerNativePositiveYToObjectHeading)
{
    LiveObjects live;
    const auto waypoint = live.make<nw::Waypoint>();
    viewer::PreviewScene scene;
    auto model = std::make_unique<nw::render::RenderModel>();
    model->bounds = {
        .min = {-1.0f, -1.0f, 0.0f},
        .max = {1.0f, 1.0f, 2.0f},
    };
    scene.add(std::move(model));
    scene.static_area_model_info.back().object = waypoint;

    nw::ObjectSpatialState spatial{
        .owner = waypoint,
        .position = {5.0f, 6.0f, 7.0f},
        .orientation = {1.0f, 0.0f, 0.0f},
        .scale = {1.0f, 1.0f, 1.0f},
    };
    std::array rows{spatial};
    auto stats = viewer::update_area_object_spatial_states(scene, rows);
    ASSERT_EQ(stats.render_model_root_count, 1u);
    const auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    glm::vec3 forward = instance->root_transform * glm::vec4{0.0f, 1.0f, 0.0f, 0.0f};
    EXPECT_NEAR(forward.x, 1.0f, 1.0e-5f);
    EXPECT_NEAR(forward.y, 0.0f, 1.0e-5f);

    spatial.orientation = {0.0f, 1.0f, 0.0f};
    rows[0] = spatial;
    stats = viewer::update_area_object_spatial_states(scene, rows);
    ASSERT_EQ(stats.render_model_root_count, 1u);
    instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    forward = instance->root_transform * glm::vec4{0.0f, 1.0f, 0.0f, 0.0f};
    EXPECT_NEAR(forward.x, 0.0f, 1.0e-5f);
    EXPECT_NEAR(forward.y, 1.0f, 1.0e-5f);
}

TEST(RenderViewerAreaSelection, RejectsBoundsOnlyHitsAndSelectsNearestTriangle)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    LiveObjects live;
    const std::array objects{live.make<nw::Creature>(), live.make<nw::Creature>()};
    viewer::PreviewScene scene;
    auto near_model = make_selection_model(
        gfx.context,
        {{{1.5f, 0.7f, 0.7f}, {1.5f, 0.9f, 0.7f}, {1.5f, 0.7f, 0.9f}}},
        {.min = {1.0f, 0.0f, 0.0f}, .max = {2.0f, 1.0f, 1.0f}});
    auto far_model = make_selection_model(
        gfx.context,
        {{{3.0f, 0.0f, 0.0f}, {3.0f, 1.0f, 0.0f}, {3.0f, 0.0f, 1.0f}}},
        {.min = {3.0f, 0.0f, 0.0f}, .max = {4.0f, 1.0f, 1.0f}});
    ASSERT_TRUE(near_model);
    ASSERT_TRUE(far_model);

    scene.add(std::move(near_model));
    scene.static_area_model_info.back().kind = nw::ObjectType::creature;
    scene.static_area_model_info.back().object = objects[0];
    scene.add(std::move(far_model));
    scene.static_area_model_info.back().kind = nw::ObjectType::creature;
    scene.static_area_model_info.back().object = objects[1];

    viewer::AreaRenderScene records;
    records.rebuild(scene);
    const std::array rays{
        viewer::ViewerRay{
            .origin = {0.0f, 0.25f, 0.25f},
            .direction = {2.0f, 0.0f, 0.0f},
        },
        viewer::ViewerRay{
            .origin = {0.0f, 0.75f, 0.75f},
            .direction = {1.0f, 0.0f, 0.0f},
        },
    };
    std::array<viewer::AreaObjectSelection, 2> selections;
    viewer::select_area_objects(rays, records, scene, selections);

    ASSERT_EQ(selections[0].status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(selections[0].record_index, 1u);
    EXPECT_EQ(selections[0].object, objects[1]);
    EXPECT_NEAR(selections[0].distance, 3.0f, 1.0e-5f);

    ASSERT_EQ(selections[1].status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(selections[1].record_index, 0u);
    EXPECT_EQ(selections[1].object, objects[0]);
    EXPECT_NEAR(selections[1].distance, 1.5f, 1.0e-5f);

    std::array<viewer::AreaObjectSelection, 1> mismatched_selection;
    viewer::select_area_objects(
        std::span<const viewer::ViewerRay>{}, records, scene, mismatched_selection);
    EXPECT_EQ(mismatched_selection[0].status, viewer::AreaObjectSelectionStatus::invalid_input);

    auto invalid_ray = rays[0];
    invalid_ray.direction = {};
    EXPECT_EQ(viewer::select_area_object(invalid_ray, records, scene).status,
        viewer::AreaObjectSelectionStatus::invalid_input);
    EXPECT_EQ(viewer::select_area_object(
                  rays[0],
                  records,
                  scene,
                  {.target = static_cast<viewer::AreaObjectSelectionTarget>(255)})
                  .status,
        viewer::AreaObjectSelectionStatus::invalid_input);

    nw::kernel::objects().destroy(objects[1]);
    EXPECT_EQ(viewer::select_area_object(rays[0], records, scene).status,
        viewer::AreaObjectSelectionStatus::miss);

    auto* near_instance = scene.static_model_instance(0);
    ASSERT_NE(near_instance, nullptr);
    near_instance->visible = false;
    records.rebuild(scene);
    EXPECT_EQ(viewer::select_area_object(rays[1], records, scene).status,
        viewer::AreaObjectSelectionStatus::miss);
    destroy_selection_model_buffers(scene);
}

TEST(RenderViewerAreaSelection, SeparatesObjectAndTileSelectionTargets)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    LiveObjects live;
    const auto object = live.make<nw::Creature>();
    viewer::PreviewScene scene;
    constexpr float tile_model_height = 4.0f;
    auto tile_model = make_selection_model(
        gfx.context,
        {{{1.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 1.0f}}},
        {.min = {1.0f, 0.0f, 0.0f},
            .max = {2.0f, 1.0f, tile_model_height}});
    auto object_model = make_selection_model(
        gfx.context,
        {{{3.0f, 0.0f, 0.0f}, {3.0f, 1.0f, 0.0f}, {3.0f, 0.0f, 1.0f}}},
        {.min = {3.0f, 0.0f, 0.0f}, .max = {4.0f, 1.0f, 1.0f}});
    ASSERT_TRUE(tile_model);
    ASSERT_TRUE(object_model);

    constexpr float tile_elevation = 6.0f;
    scene.add(std::move(tile_model));
    scene.static_area_model_info.back().kind = nw::ObjectType::tile;
    scene.static_area_model_info.back().object = nw::ObjectHandle{
        .id = static_cast<nw::ObjectID>(29),
        .type = nw::ObjectType::tile,
        .version = 1,
    };
    scene.static_area_model_info.back().tile_x = 4;
    scene.static_area_model_info.back().tile_y = 7;
    auto* tile_instance = scene.static_model_instance(0);
    ASSERT_NE(tile_instance, nullptr);
    tile_instance->root_transform = glm::translate(
        glm::mat4{1.0f}, glm::vec3{0.0f, 0.0f, tile_elevation});
    tile_instance->current_bounds.min.z += tile_elevation;
    tile_instance->current_bounds.max.z += tile_elevation;
    scene.add(std::move(object_model));
    scene.static_area_model_info.back().kind = nw::ObjectType::creature;
    scene.static_area_model_info.back().object = object;

    viewer::AreaRenderScene records;
    records.rebuild(scene);
    const viewer::ViewerRay object_ray{
        .origin = {0.0f, 0.25f, 0.25f},
        .direction = {1.0f, 0.0f, 0.0f},
    };
    const viewer::ViewerRay tile_ray{
        .origin = {0.0f, 0.25f, tile_elevation + 0.25f},
        .direction = {1.0f, 0.0f, 0.0f},
    };
    const auto object_hit = viewer::select_area_object(object_ray, records, scene);
    ASSERT_EQ(object_hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(object_hit.record_index, 1u);
    EXPECT_EQ(object_hit.kind, nw::ObjectType::creature);
    EXPECT_EQ(object_hit.object, object);
    EXPECT_EQ(object_hit.source, viewer::AreaObjectSelectionSource::area_record);
    EXPECT_NEAR(object_hit.position.x, 3.0f, 1.0e-5f);
    EXPECT_NEAR(object_hit.position.y, 0.25f, 1.0e-5f);
    EXPECT_NEAR(object_hit.position.z, 0.25f, 1.0e-5f);
    EXPECT_NEAR(object_hit.distance, 3.0f, 1.0e-5f);

    const auto tile_hit = viewer::select_area_object(
        tile_ray,
        records,
        scene,
        {.target = viewer::AreaObjectSelectionTarget::tile});
    ASSERT_EQ(tile_hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(tile_hit.record_index, 0u);
    EXPECT_EQ(tile_hit.kind, nw::ObjectType::tile);
    EXPECT_EQ(tile_hit.tile_x, 4);
    EXPECT_EQ(tile_hit.tile_y, 7);
    EXPECT_EQ(tile_hit.object.type, nw::ObjectType::invalid);
    EXPECT_EQ(tile_hit.source, viewer::AreaObjectSelectionSource::area_record);
    EXPECT_NEAR(tile_hit.position.x, 1.0f, 1.0e-5f);
    EXPECT_NEAR(tile_hit.position.y, 0.25f, 1.0e-5f);
    EXPECT_NEAR(tile_hit.position.z, tile_elevation + 0.25f, 1.0e-5f);
    EXPECT_NEAR(tile_hit.distance, 1.0f, 1.0e-5f);
    const auto tile_bounds = viewer::area_tile_selection_bounds(tile_hit, records);
    ASSERT_TRUE(tile_bounds);
    EXPECT_EQ(tile_bounds->min, glm::vec3(40.0f, 70.0f, tile_elevation));
    EXPECT_EQ(tile_bounds->max,
        glm::vec3(50.0f, 80.0f,
            tile_elevation + tile_model_height));

    const auto raised_tile_hit = viewer::select_area_object(
        viewer::ViewerRay{
            .origin = {0.0f, 0.1f, tile_elevation + 0.75f},
            .direction = {1.0f, 0.0f, 0.0f},
        },
        records,
        scene,
        {.target = viewer::AreaObjectSelectionTarget::tile});
    ASSERT_EQ(raised_tile_hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_NEAR(raised_tile_hit.position.z, tile_elevation + 0.75f, 1.0e-5f);
    const auto raised_tile_bounds = viewer::area_tile_selection_bounds(raised_tile_hit, records);
    ASSERT_TRUE(raised_tile_bounds);
    EXPECT_EQ(raised_tile_bounds->min, tile_bounds->min);
    EXPECT_EQ(raised_tile_bounds->max, tile_bounds->max);
    EXPECT_FALSE(viewer::area_tile_selection_bounds(object_hit, records));

    auto equal_depth_object_model = make_selection_model(
        gfx.context,
        {{{1.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 1.0f}}},
        {.min = {1.0f, 0.0f, 0.0f}, .max = {2.0f, 1.0f, 1.0f}});
    ASSERT_TRUE(equal_depth_object_model);
    scene.add(std::move(equal_depth_object_model));
    scene.static_area_model_info.back().kind = nw::ObjectType::creature;
    scene.static_area_model_info.back().object = object;
    records.rebuild(scene);

    const auto equal_depth_hit = viewer::select_area_object(object_ray, records, scene);
    ASSERT_EQ(equal_depth_hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(equal_depth_hit.record_index, 2u);
    EXPECT_EQ(equal_depth_hit.kind, nw::ObjectType::creature);
    EXPECT_EQ(equal_depth_hit.object, object);
    EXPECT_NEAR(equal_depth_hit.distance, 1.0f, 1.0e-5f);

    const auto equal_depth_tile_hit = viewer::select_area_object(
        tile_ray,
        records,
        scene,
        {.target = viewer::AreaObjectSelectionTarget::tile});
    ASSERT_EQ(equal_depth_tile_hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(equal_depth_tile_hit.record_index, 0u);
    EXPECT_EQ(equal_depth_tile_hit.kind, nw::ObjectType::tile);
    EXPECT_EQ(equal_depth_tile_hit.object.type, nw::ObjectType::invalid);
    destroy_selection_model_buffers(scene);
}

TEST(RenderViewerAreaSelection, TilePreviewDoesNotOwnTheNextTilePick)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    viewer::PreviewScene scene;
    auto authored_model = make_selection_model(
        gfx.context,
        {{{3.0f, 0.0f, 0.0f}, {3.0f, 1.0f, 0.0f}, {3.0f, 0.0f, 1.0f}}},
        {.min = {3.0f, 0.0f, 0.0f}, .max = {4.0f, 1.0f, 1.0f}});
    auto preview_model = make_selection_model(
        gfx.context,
        {{{1.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 1.0f}}},
        {.min = {1.0f, 0.0f, 0.0f}, .max = {2.0f, 1.0f, 1.0f}});
    ASSERT_TRUE(authored_model);
    ASSERT_TRUE(preview_model);

    scene.add(std::move(authored_model));
    scene.static_area_model_info.back() = {
        .kind = nw::ObjectType::tile,
        .tile_x = 4,
        .tile_y = 7,
        .static_candidate = true,
    };
    scene.add(std::move(preview_model));
    scene.static_area_model_info.back() = {
        .kind = nw::ObjectType::tile,
        .object = nw::ObjectHandle{
            .id = static_cast<nw::ObjectID>(29),
            .type = nw::ObjectType::tile,
            .version = 1,
        },
        .tile_x = 9,
        .tile_y = 11,
        .tile_preview = true,
    };

    viewer::AreaRenderScene records;
    records.rebuild(scene);
    constexpr std::array<uint32_t, 1> authored_model_indices{0u};
    ASSERT_TRUE(records.set_tile_preview_suppressed_models(
        authored_model_indices));

    const auto selected = viewer::select_area_object(
        {
            .origin = {0.0f, 0.25f, 0.25f},
            .direction = {1.0f, 0.0f, 0.0f},
        },
        records,
        scene,
        {.target = viewer::AreaObjectSelectionTarget::tile});
    ASSERT_EQ(selected.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(selected.record_index, 0u);
    EXPECT_EQ(selected.tile_x, 4);
    EXPECT_EQ(selected.tile_y, 7);
    EXPECT_FLOAT_EQ(selected.distance, 3.0f);
    EXPECT_TRUE(viewer::area_tile_selection_bounds(selected, records));

    destroy_selection_model_buffers(scene);
}

TEST(RenderViewerAreaSelection, SelectsTriggerAndEncounterFootprints)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    LiveObjects live;
    const auto trigger_handle = live.make<nw::Trigger>();
    const auto encounter_handle = live.make<nw::Encounter>();
    auto* trigger = nw::kernel::objects().get<nw::Trigger>(trigger_handle);
    auto* encounter = nw::kernel::objects().get<nw::Encounter>(encounter_handle);
    ASSERT_NE(trigger, nullptr);
    ASSERT_NE(encounter, nullptr);

    const std::array trigger_points{
        glm::vec3{0.0f, 0.0f, 0.0f},
        glm::vec3{2.0f, 0.0f, 0.0f},
        glm::vec3{2.0f, 2.0f, 0.0f},
        glm::vec3{0.0f, 2.0f, 0.0f},
    };
    const std::array encounter_points{
        glm::vec3{3.0f, 0.0f, 0.0f},
        glm::vec3{5.0f, 0.0f, 0.0f},
        glm::vec3{5.0f, 2.0f, 0.0f},
        glm::vec3{3.0f, 2.0f, 0.0f},
    };
    auto& components = nw::kernel::objects().components();
    ASSERT_TRUE(components.set_geometry(trigger_handle, trigger_points));
    ASSERT_TRUE(components.set_geometry(encounter_handle, encounter_points));

    viewer::PreviewScene scene;
    auto tile_model = make_selection_model(
        gfx.context,
        {{{0.0f, 0.0f, 0.0f}, {6.0f, 0.0f, 0.0f}, {0.0f, 6.0f, 0.0f}}},
        {.min = {0.0f, 0.0f, 0.0f}, .max = {6.0f, 6.0f, 0.0f}});
    ASSERT_TRUE(tile_model);
    scene.add(std::move(tile_model));
    scene.static_area_model_info.back().kind = nw::ObjectType::tile;
    scene.static_area_model_info.back().tile_x = 0;
    scene.static_area_model_info.back().tile_y = 0;
    ASSERT_TRUE(viewer::append_trigger_debug_geometry(scene, *trigger));
    ASSERT_TRUE(viewer::append_encounter_debug_geometry(scene, *encounter));
    ASSERT_EQ(scene.debug_shape_selection_ranges.size(), 2u);
    viewer::AreaRenderScene records;
    records.rebuild(scene);

    const auto trigger_hit = viewer::select_area_object(
        {
            .origin = {1.0f, 1.0f, 5.0f},
            .direction = {0.0f, 0.0f, -1.0f},
        },
        records,
        scene);
    ASSERT_EQ(trigger_hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(trigger_hit.source, viewer::AreaObjectSelectionSource::debug_shape);
    EXPECT_EQ(trigger_hit.record_index, 0u);
    EXPECT_EQ(trigger_hit.object, trigger_handle);
    EXPECT_NEAR(trigger_hit.distance, 4.92f, 1.0e-5f);

    const auto encounter_hit = viewer::select_area_object(
        {
            .origin = {4.0f, 1.0f, 5.0f},
            .direction = {0.0f, 0.0f, -1.0f},
        },
        records,
        scene);
    ASSERT_EQ(encounter_hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(encounter_hit.source, viewer::AreaObjectSelectionSource::debug_shape);
    EXPECT_EQ(encounter_hit.record_index, 1u);
    EXPECT_EQ(encounter_hit.object, encounter_handle);
    EXPECT_NEAR(encounter_hit.distance, 4.88f, 1.0e-5f);

    const auto disabled_trigger = viewer::select_area_object(
        {
            .origin = {1.0f, 1.0f, 5.0f},
            .direction = {0.0f, 0.0f, -1.0f},
        },
        records,
        scene,
        {.triggers_enabled = false, .encounters_enabled = true});
    EXPECT_EQ(disabled_trigger.status, viewer::AreaObjectSelectionStatus::miss);

    const auto underlying_tile = viewer::select_area_object(
        {
            .origin = {1.0f, 1.0f, 5.0f},
            .direction = {0.0f, 0.0f, -1.0f},
        },
        records,
        scene,
        {.target = viewer::AreaObjectSelectionTarget::tile});
    ASSERT_EQ(underlying_tile.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(underlying_tile.source, viewer::AreaObjectSelectionSource::area_record);
    EXPECT_EQ(underlying_tile.kind, nw::ObjectType::tile);
    EXPECT_EQ(underlying_tile.object.type, nw::ObjectType::invalid);
    EXPECT_NEAR(underlying_tile.distance, 5.0f, 1.0e-5f);
    destroy_selection_model_buffers(scene);
}

TEST(RenderViewerAreaSelection, SelectsEncounterFootprintAndSpawnMarkersSeparately)
{
    LiveObjects live;
    const auto encounter_handle = live.make<nw::Encounter>();
    auto* encounter = nw::kernel::objects().get<nw::Encounter>(encounter_handle);
    ASSERT_NE(encounter, nullptr);

    const std::array footprint_points{
        glm::vec3{0.0f, 0.0f, 0.0f},
        glm::vec3{2.0f, 0.0f, 1.0f},
        glm::vec3{2.0f, 2.0f, 2.0f},
        glm::vec3{0.0f, 2.0f, 1.0f},
    };
    const std::array spawn_points{
        nw::ObjectSpawnPoint{.position = {20.0f, 30.0f, 1.0f}, .orientation = 0.0f},
    };
    ASSERT_TRUE(nw::kernel::objects().components().set_geometry(
        encounter_handle, footprint_points));
    ASSERT_TRUE(nw::kernel::objects().components().set_spawn_points(encounter_handle, spawn_points));

    viewer::PreviewScene scene;
    ASSERT_TRUE(viewer::append_encounter_debug_geometry(scene, *encounter));
    ASSERT_EQ(scene.debug_shape_selection_ranges.size(), 2u);
    ASSERT_EQ(scene.debug_shape_ranges.size(), 2u);
    EXPECT_EQ(scene.debug_shape_selection_ranges[0].point_count, footprint_points.size());
    EXPECT_LT(scene.debug_shape_selection_ranges[0].bounds.max.x, spawn_points[0].position.x);
    EXPECT_LT(scene.debug_shape_selection_ranges[0].bounds.max.y, spawn_points[0].position.y);
    EXPECT_EQ(scene.debug_shape_selection_ranges[0].subindex, UINT32_MAX);
    EXPECT_EQ(scene.debug_shape_selection_ranges[1].subindex, 0u);
    EXPECT_FLOAT_EQ(scene.debug_shape_selection_ranges[1].bounds.min.z, 1.0f);
    EXPECT_FLOAT_EQ(scene.debug_shape_selection_ranges[1].bounds.max.z, 3.55f);
    const auto footprint_color = scene.debug_shape_vertices[scene.debug_shape_indices[scene.debug_shape_ranges[0].first_index]].color;
    for (size_t index = 0; index < 36; ++index) {
        EXPECT_EQ(scene.debug_shape_vertices[scene.debug_shape_indices[scene.debug_shape_ranges[1].first_index + index]].color,
            footprint_color);
    }
    viewer::AreaRenderScene records;
    records.rebuild(scene);

    const auto footprint_hit = viewer::select_area_object(
        {
            .origin = {1.0f, 1.0f, 5.0f},
            .direction = {0.0f, 0.0f, -1.0f},
        },
        records,
        scene);
    ASSERT_EQ(footprint_hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(footprint_hit.source, viewer::AreaObjectSelectionSource::debug_shape);
    EXPECT_EQ(footprint_hit.object, encounter_handle);
    EXPECT_NEAR(footprint_hit.distance, 3.88f, 1.0e-5f);
    const auto pick_spawn = [&] {
        return viewer::select_area_object(
            {.origin = {20.25f, 30.25f, 5.0f}, .direction = {0.0f, 0.0f, -1.0f}},
            records, scene);
    };
    EXPECT_EQ(pick_spawn().status, viewer::AreaObjectSelectionStatus::miss);
    scene.active_object = encounter_handle;
    const auto spawn_hit = pick_spawn();
    ASSERT_EQ(spawn_hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(spawn_hit.record_index, 1u);
    EXPECT_EQ(spawn_hit.object, encounter_handle);

    const auto spawn_marker_miss = viewer::select_area_object(
        {
            .origin = {21.0f, 30.0f, 5.0f},
            .direction = {0.0f, 0.0f, -1.0f},
        },
        records,
        scene);
    EXPECT_EQ(spawn_marker_miss.status, viewer::AreaObjectSelectionStatus::miss);
    scene.active_object = live.make<nw::Encounter>();
    EXPECT_EQ(pick_spawn().status, viewer::AreaObjectSelectionStatus::miss);
    scene.active_object = nw::ObjectHandle{};
    EXPECT_EQ(pick_spawn().status, viewer::AreaObjectSelectionStatus::miss);
}

TEST(RenderViewerAreaSelection, EncounterMarkersKeepTheirOrderedPointIndices)
{
    LiveObjects live;
    const auto handle = live.make<nw::Encounter>();
    auto* encounter = nw::kernel::objects().get<nw::Encounter>(handle);
    ASSERT_NE(encounter, nullptr);
    std::vector<nw::ObjectSpawnPoint> points;
    for (size_t index = 0; index < 12; ++index) {
        points.push_back({.position = {static_cast<float>(index) * 3.0f, 2.0f, 1.0f},
            .orientation = glm::radians(90.0f * static_cast<float>(index % 4))});
    }
    const auto verify = [&] {
        ASSERT_TRUE(nw::kernel::objects().components().set_spawn_points(handle, points));
        viewer::PreviewScene scene;
        scene.active_object = handle;
        ASSERT_TRUE(viewer::append_encounter_debug_geometry(scene, *encounter));
        ASSERT_EQ(scene.debug_shape_selection_ranges.size(), points.size());
        viewer::AreaRenderScene records;
        records.rebuild(scene);
        for (size_t index = 0; index < points.size(); ++index) {
            const auto& range = scene.debug_shape_selection_ranges[index];
            EXPECT_EQ(range.subindex, index);
            EXPECT_FLOAT_EQ(range.bounds.min.z, points[index].position.z);
            EXPECT_FLOAT_EQ(range.bounds.max.z, points[index].position.z + 2.55f);
            const auto rotation = glm::rotate(glm::mat4{1.0f}, points[index].orientation, glm::vec3{0.0f, 0.0f, 1.0f});
            const auto rotated = [&](glm::vec3 value) { return glm::vec3{rotation * glm::vec4{value, 0.0f}}; };
            // The native prism contributes twelve faces, before the number strokes.
            const auto first = scene.debug_shape_ranges[range.debug_shape_range_index].first_index;
            ASSERT_GE(scene.debug_shape_ranges[range.debug_shape_range_index].index_count, 36u);
            nw::render::Bounds body{.min = glm::vec3{std::numeric_limits<float>::max()},
                .max = glm::vec3{std::numeric_limits<float>::lowest()}};
            for (size_t vertex = first; vertex < first + 36; ++vertex) {
                const auto world = scene.debug_shape_vertices[scene.debug_shape_indices[vertex]].position;
                const auto local = glm::vec3{glm::transpose(rotation) * glm::vec4{world - points[index].position, 0.0f}};
                body.min = glm::min(body.min, local);
                body.max = glm::max(body.max, local);
            }
            // Preserve the model's dimensions and authored node translation.
            EXPECT_NEAR(body.min.x, -0.00515816f, 1.0e-5f);
            EXPECT_NEAR(body.max.x, 0.49484184f, 1.0e-5f);
            EXPECT_NEAR(body.min.y, -0.09392550f, 1.0e-5f);
            EXPECT_NEAR(body.max.y, 0.87432048f, 1.0e-5f);
            EXPECT_FLOAT_EQ(body.min.z, 0.0f);
            EXPECT_FLOAT_EQ(body.max.z, 2.5f);
            const auto hit = viewer::select_area_object(
                {.origin = points[index].position + rotated({0.25f, -2.0f, 2.0f}),
                    .direction = rotated({0.0f, 1.0f, 0.0f})},
                records, scene);
            ASSERT_EQ(hit.status, viewer::AreaObjectSelectionStatus::hit);
            EXPECT_EQ(hit.object, handle);
            EXPECT_EQ(hit.record_index, range.debug_shape_range_index);
            EXPECT_NEAR(hit.distance, 1.9060745f, 1.0e-5f);
            const auto above = viewer::select_area_object(
                {.origin = points[index].position + glm::vec3{0.0f, -2.0f, 9.0f},
                    .direction = {0.0f, 1.0f, 0.0f}},
                records, scene);
            EXPECT_EQ(above.status, viewer::AreaObjectSelectionStatus::miss);
        }
        // Numbers 1 and 2 have different stroke counts; 10 includes both digits.
        ASSERT_GE(scene.debug_shape_ranges.size(), 10u);
        EXPECT_LT(scene.debug_shape_ranges[0].index_count, scene.debug_shape_ranges[1].index_count);
        EXPECT_GT(scene.debug_shape_ranges[9].index_count, scene.debug_shape_ranges[0].index_count);
    };
    verify();
    const auto before = points;
    points.erase(points.begin());
    verify(); // The former point 2 is now point 1 at its unchanged position.
    points = before;
    verify();
}

TEST(RenderViewerAreaSelection, SelectsStoreAndWaypointDebugMarkers)
{
    LiveObjects live;
    const auto store_handle = live.make<nw::Store>();
    const auto waypoint_handle = live.make<nw::Waypoint>();
    auto* store = nw::kernel::objects().get<nw::Store>(store_handle);
    auto* waypoint = nw::kernel::objects().get<nw::Waypoint>(waypoint_handle);
    ASSERT_NE(store, nullptr);
    ASSERT_NE(waypoint, nullptr);
    ASSERT_TRUE(nw::kernel::objects().components().set_position(
        store_handle, {2.0f, 3.0f, 0.0f}));
    ASSERT_TRUE(nw::kernel::objects().components().set_position(
        waypoint_handle, {8.0f, 9.0f, 0.0f}));

    viewer::PreviewScene scene;
    ASSERT_TRUE(viewer::append_store_debug_geometry(scene, *store));
    ASSERT_TRUE(viewer::append_waypoint_debug_geometry(scene, *waypoint));
    ASSERT_EQ(scene.debug_shape_selection_ranges.size(), 2u);
    viewer::AreaRenderScene records;
    records.rebuild(scene);

    const auto store_hit = viewer::select_area_object(
        {
            .origin = {2.0f, 3.0f, 5.0f},
            .direction = {0.0f, 0.0f, -1.0f},
        },
        records,
        scene);
    ASSERT_EQ(store_hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(store_hit.object, store_handle);
    const auto waypoint_hit = viewer::select_area_object(
        {
            .origin = {8.0f, 9.0f, 5.0f},
            .direction = {0.0f, 0.0f, -1.0f},
        },
        records,
        scene);
    ASSERT_EQ(waypoint_hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(waypoint_hit.object, waypoint_handle);
}

TEST(RenderViewerAreaSelection, DebugRefreshBatchesPreserveUnrelatedGeometryAndRejectInvalidRanges)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod", false), nullptr);
    LiveObjects live;
    const auto area = live.make<nw::Area>();
    const std::array encounters{live.make<nw::Encounter>(), live.make<nw::Encounter>()};
    auto& components = nw::kernel::objects().components();
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.root_object = area;
    scene.owns_root_object = false;
    viewer::append_debug_triangle(scene, {90, 0, 0}, {91, 0, 0}, {90, 1, 0}, {0, 1, 0, 1});
    viewer::append_debug_shape_range(scene, viewer::DebugShapeCategory::general, 0);
    for (size_t index = 0; index < encounters.size(); ++index) {
        ASSERT_TRUE(components.set_area(encounters[index], area.id));
        const std::array footprint{glm::vec3{0, 0, 0}, glm::vec3{2, 0, 0}, glm::vec3{2, 2, 0}};
        const std::array points{nw::ObjectSpawnPoint{.position = {4.0f + 4.0f * static_cast<float>(index), 4, 0}, .orientation = 0}};
        ASSERT_TRUE(components.set_geometry(encounters[index], footprint));
        ASSERT_TRUE(components.set_spawn_points(encounters[index], points));
        ASSERT_TRUE(viewer::append_encounter_debug_geometry(scene, *nw::kernel::objects().get<nw::Encounter>(encounters[index])));
    }
    auto* sound = make_test_sound(true);
    ASSERT_NE(sound, nullptr);
    live.handles.push_back(sound->handle());
    ASSERT_TRUE(components.set_area(sound->handle(), area.id));
    const auto visual = nw::read_sound_display(sound->handle());
    ASSERT_TRUE(visual);
    ASSERT_TRUE(viewer::append_sound_debug_geometry(scene, *sound, &*visual, false));
    const auto original_dots = scene.sound_debug_dot_instances;
    const auto marker_vertices = [&](nw::ObjectHandle owner) {
        std::vector<glm::vec3> vertices;
        for (const auto& range : scene.debug_shape_object_ranges) {
            if (range.object != owner) { continue; }
            for (size_t index = range.first_vertex; index < static_cast<size_t>(range.first_vertex) + range.vertex_count; ++index) {
                vertices.push_back(scene.debug_shape_vertices[index].position);
            }
        }
        return vertices;
    };
    const auto untouched = marker_vertices(encounters[1]);
    const std::array first{encounters[0]};
    ASSERT_TRUE(components.set_spawn_points(encounters[0], {}));
    ASSERT_TRUE(viewer::refresh_area_debug_geometry(scene, first).ok());
    EXPECT_EQ(marker_vertices(encounters[1]), untouched);
    ASSERT_EQ(scene.sound_debug_dot_instances.size(), original_dots.size());
    for (size_t index = 0; index < original_dots.size(); ++index) {
        EXPECT_EQ(scene.sound_debug_dot_instances[index].center_radius, original_dots[index].center_radius);
    }
    EXPECT_EQ(scene.debug_shape_vertices[0].position, (glm::vec3{90, 0, 0}));
    scene.active_object = encounters[1];
    viewer::AreaRenderScene records;
    const auto hit = viewer::select_area_object({.origin = {8.25f, 4.25f, 10}, .direction = {0, 0, -1}}, records, scene);
    ASSERT_EQ(hit.object, encounters[1]);
    EXPECT_EQ(scene.debug_shape_selection_ranges[hit.record_index].subindex, 0u);

    // Mixed supported batch, including a sound-dot buffer replacement.
    const std::array added{nw::ObjectSpawnPoint{.position = {4, 4, 0}, .orientation = 1.0f},
        nw::ObjectSpawnPoint{.position = {6, 4, 0}, .orientation = -0.5f}};
    ASSERT_TRUE(components.set_spawn_points(encounters[0], added));
    ASSERT_TRUE(nw::kernel::runtime().profile_replace_sound_radius(sound->handle(), visual->distance_max, visual->distance_max + 2));
    const std::array changed{encounters[0], sound->handle()};
    ASSERT_TRUE(viewer::refresh_area_debug_geometry(scene, changed).ok());
    EXPECT_EQ(marker_vertices(encounters[1]), untouched);
    EXPECT_EQ(scene.debug_shape_vertices[0].color, (glm::vec4{0, 1, 0, 1}));
    bool larger_sound = false;
    for (size_t index = 0; index < original_dots.size(); ++index) {
        larger_sound |= scene.sound_debug_dot_instances[index].center_radius != original_dots[index].center_radius;
    }
    EXPECT_TRUE(larger_sound);
    for (const auto index : scene.debug_shape_indices) {
        EXPECT_LT(index, scene.debug_shape_vertices.size());
    }
    for (const auto& range : scene.debug_shape_selection_ranges) {
        EXPECT_LT(range.debug_shape_range_index, scene.debug_shape_ranges.size());
        EXPECT_LE(static_cast<size_t>(range.first_point) + range.point_count, scene.debug_shape_selection_points.size());
    }
    const auto vertices_before = marker_vertices(encounters[0]);
    const auto indices_before = scene.debug_shape_indices;
    const auto rejected = [&](std::span<const nw::ObjectHandle> objects) {
        EXPECT_FALSE(viewer::refresh_area_debug_geometry(scene, objects).ok());
        EXPECT_EQ(marker_vertices(encounters[0]), vertices_before);
        EXPECT_EQ(scene.debug_shape_indices, indices_before);
    };
    const std::array duplicate{encounters[0], encounters[0]};
    rejected(duplicate);
    const std::array invalid{nw::ObjectHandle{}};
    rejected(invalid);
    const std::array unsupported{area};
    rejected(unsupported);
    ASSERT_TRUE(components.set_area(encounters[0], nw::object_invalid));
    rejected(first);
    ASSERT_TRUE(components.set_area(encounters[0], area.id));
    const auto saved_range = scene.debug_shape_ranges[0];
    scene.debug_shape_ranges[0].index_count = UINT32_MAX;
    rejected(first);
    scene.debug_shape_ranges[0] = saved_range;
    auto malformed = added;
    malformed[0].orientation = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(components.set_spawn_points(encounters[0], malformed));
    // Also reject a corrupted internal row, without changing the live overlay.
    components.find_geometry(encounters[0])->spawn_points[0].orientation = malformed[0].orientation;
    rejected(first);
    ASSERT_TRUE(components.set_spawn_points(encounters[0], added));
    EXPECT_EQ(viewer::refresh_area_debug_geometry(scene, {}).status, viewer::ObjectVisualRefreshStatus::empty);
}

TEST(RenderViewerAreaSelection, PositionalSoundUsesConcentricDottedRangeSpheres)
{
    auto* module = nw::kernel::load_module(
        "test_data/user/modules/DockerDemo.mod", false);
    ASSERT_NE(module, nullptr);
    auto* sound = make_test_sound(true);
    ASSERT_NE(sound, nullptr);
    const auto visual = nw::read_sound_display(sound->handle());
    ASSERT_TRUE(visual);
    ASSERT_TRUE(visual->positional);
    ASSERT_GT(visual->distance_max, visual->distance_min);
    const glm::vec3 position{10.0f, 20.0f, 3.0f};
    ASSERT_TRUE(nw::kernel::objects().components().set_position(
        sound->handle(), position));

    viewer::PreviewScene scene;
    ASSERT_TRUE(viewer::append_sound_debug_geometry(
        scene, *sound, &*visual, true));
    constexpr size_t k_inner_dot_count = 182;
    constexpr size_t k_maximum_dot_count = 762;
    ASSERT_EQ(scene.sound_debug_dot_instances.size(),
        k_inner_dot_count + k_maximum_dot_count);
    EXPECT_TRUE(scene.debug_shape_vertices.empty());
    EXPECT_TRUE(scene.debug_shape_indices.empty());
    EXPECT_TRUE(scene.debug_shape_ranges.empty());

    const auto& first_dot = scene.sound_debug_dot_instances.front();
    const glm::vec3 first_dot_center{first_dot.center_radius};
    EXPECT_NEAR(glm::distance(first_dot_center, position),
        visual->distance_min,
        1.0e-5f);
    EXPECT_GT(first_dot.center_radius.w, 0.0f);
    EXPECT_NEAR(glm::length(glm::vec3{first_dot.normal}), 1.0f, 1.0e-5f);

    const float center_z = position.z;
    float min_z = std::numeric_limits<float>::max();
    float max_z = std::numeric_limits<float>::lowest();
    for (size_t index = k_inner_dot_count;
        index < scene.sound_debug_dot_instances.size(); ++index) {
        const float z = scene.sound_debug_dot_instances[index].center_radius.z;
        min_z = std::min(min_z, z);
        max_z = std::max(max_z, z);
    }
    EXPECT_LT(min_z,
        center_z - visual->distance_max * 0.9f);
    EXPECT_GT(max_z,
        center_z + visual->distance_max * 0.9f);
    nw::kernel::objects().destroy(sound->handle());
}

TEST(RenderViewerAreaSelection, ZeroMinimumSoundOmitsInnerSurface)
{
    auto* module = nw::kernel::load_module(
        "test_data/user/modules/DockerDemo.mod", false);
    ASSERT_NE(module, nullptr);
    auto* sound = make_test_sound(true, false, 0.0f, 12.0f);
    ASSERT_NE(sound, nullptr);
    const auto visual = nw::read_sound_display(sound->handle());
    ASSERT_TRUE(visual);

    viewer::PreviewScene scene;
    ASSERT_TRUE(viewer::append_sound_debug_geometry(
        scene, *sound, &*visual, true));
    constexpr size_t k_maximum_dot_count = 762;
    EXPECT_EQ(scene.sound_debug_dot_instances.size(), k_maximum_dot_count);
    EXPECT_TRUE(scene.debug_shape_vertices.empty());
    EXPECT_TRUE(scene.debug_shape_indices.empty());
    EXPECT_TRUE(scene.debug_shape_ranges.empty());
    nw::kernel::objects().destroy(sound->handle());
}

TEST(RenderViewerAreaSelection, SoundMarkerBoundsProvideAUsableHitTarget)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) GTEST_SKIP() << "headless graphics context unavailable";
    LiveObjects live;
    const auto sound = live.make<nw::Sound>();
    viewer::PreviewScene scene;
    auto model = make_selection_model(gfx.context,
        {{{0.75f, 0.75f, 0.0f}, {1.0f, 0.75f, 0.0f}, {0.75f, 1.0f, 0.0f}}},
        {.min = {-1.0f, -1.0f, 0.0f}, .max = {1.0f, 1.0f, 2.0f}});
    ASSERT_TRUE(model);
    scene.add(std::move(model));
    scene.static_area_model_info.back() = {
        .kind = nw::ObjectType::sound,
        .object = sound,
    };
    viewer::AreaRenderScene records;
    records.rebuild(scene);

    const auto hit = viewer::select_area_object(
        {
            .origin = {0.0f, 0.0f, 5.0f},
            .direction = {0.0f, 0.0f, -1.0f},
        },
        records,
        scene);
    ASSERT_EQ(hit.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(hit.object, sound);
    EXPECT_NEAR(hit.distance, 3.0f, 1.0e-5f);
    destroy_selection_model_buffers(scene);
}

TEST(RenderViewerAreaSelection, AreaWideSoundWithMarkerModelAddsNoDebugSphere)
{
    auto* module = nw::kernel::load_module(
        "test_data/user/modules/DockerDemo.mod", false);
    ASSERT_NE(module, nullptr);
    auto* sound = make_test_sound(false);
    ASSERT_NE(sound, nullptr);
    const auto visual = nw::read_sound_display(sound->handle());
    ASSERT_TRUE(visual);
    ASSERT_FALSE(visual->positional);

    viewer::PreviewScene scene;
    EXPECT_TRUE(viewer::append_sound_debug_geometry(
        scene, *sound, &*visual, true));
    EXPECT_TRUE(scene.debug_shape_vertices.empty());
    EXPECT_TRUE(scene.debug_shape_indices.empty());
    EXPECT_TRUE(scene.debug_shape_ranges.empty());
    EXPECT_TRUE(scene.sound_debug_dot_instances.empty());
    nw::kernel::objects().destroy(sound->handle());
}

TEST(RenderViewerAreaSelection, RandomPositionSoundStateSurvivesTypedProjection)
{
    auto* module = nw::kernel::load_module(
        "test_data/user/modules/DockerDemo.mod", false);
    ASSERT_NE(module, nullptr);
    auto* sound = make_test_sound(true, true);
    ASSERT_NE(sound, nullptr);
    const auto visual = nw::read_sound_display(sound->handle());
    ASSERT_TRUE(visual);
    EXPECT_TRUE(visual->positional);
    EXPECT_TRUE(visual->random_position);
    nw::kernel::objects().destroy(sound->handle());
}

TEST(RenderViewerAreaSelection, ReducesRepeatedObjectRecordsToOneBound)
{
    LiveObjects live;
    const auto selected_object = live.make<nw::Creature>();
    const auto other_object = live.make<nw::Creature>();
    const std::array objects{selected_object, other_object, selected_object, selected_object};
    std::array bounds{
        test_bounds(4.0f, 2.0f),
        test_bounds(-20.0f, -20.0f),
        nw::render::Bounds{.min = {2.0f, 1.0f, -1.0f}, .max = {7.0f, 5.0f, 3.0f}},
        test_bounds(100.0f, 100.0f),
    };
    const std::array<uint8_t, 4> flags{kRenderEnabled, kRenderEnabled, kRenderEnabled, 0};
    const std::array kinds{
        nw::ObjectType::creature,
        nw::ObjectType::creature,
        nw::ObjectType::creature,
        nw::ObjectType::creature,
    };

    auto result = viewer::collect_area_object_bounds(selected_object, bounds, flags, kinds, objects);
    ASSERT_EQ(result.status, viewer::AreaObjectBoundsStatus::found);
    EXPECT_EQ(result.record_count, 2u);
    EXPECT_EQ(result.bounds.min, glm::vec3(2.0f, 1.0f, -1.0f));
    EXPECT_EQ(result.bounds.max, glm::vec3(7.0f, 5.0f, 3.0f));

    bounds[2].min.x = std::numeric_limits<float>::quiet_NaN();
    result = viewer::collect_area_object_bounds(selected_object, bounds, flags, kinds, objects);
    ASSERT_EQ(result.status, viewer::AreaObjectBoundsStatus::found);
    EXPECT_EQ(result.record_count, 1u);
    EXPECT_EQ(result.bounds.min, glm::vec3(4.0f, 2.0f, 0.0f));

    EXPECT_EQ(viewer::collect_area_object_bounds(
                  selected_object, bounds, std::span<const uint8_t>{}, kinds, objects)
                  .status,
        viewer::AreaObjectBoundsStatus::invalid_input);
    EXPECT_EQ(viewer::collect_area_object_bounds(
                  nw::ObjectHandle{}, bounds, flags, kinds, objects)
                  .status,
        viewer::AreaObjectBoundsStatus::invalid_input);
}

TEST(RenderViewerAreaSelection, CandidateSelectionRejectsDoorBoundsWithoutGeometryHit)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }

    LiveObjects live;
    const auto far_door = live.make<nw::Door>();
    const auto near_door = live.make<nw::Door>();
    viewer::PreviewScene scene;
    auto near_model = make_selection_model(
        gfx.context,
        {{{1.5f, 0.7f, 0.7f}, {1.5f, 0.9f, 0.7f}, {1.5f, 0.7f, 0.9f}}},
        {.min = {1.0f, 0.0f, 0.0f}, .max = {2.0f, 1.0f, 1.0f}});
    auto far_model = make_selection_model(
        gfx.context,
        {{{3.0f, 0.0f, 0.0f}, {3.0f, 1.0f, 0.0f}, {3.0f, 0.0f, 1.0f}}},
        {.min = {3.0f, 0.0f, 0.0f}, .max = {4.0f, 1.0f, 1.0f}});
    ASSERT_TRUE(near_model);
    ASSERT_TRUE(far_model);

    scene.add(std::move(near_model));
    scene.static_area_model_info.back().kind
        = nw::ObjectType::door;
    scene.static_area_model_info.back().object = near_door;
    scene.add(std::move(far_model));
    scene.static_area_model_info.back().kind
        = nw::ObjectType::door;
    scene.static_area_model_info.back().object = far_door;

    viewer::AreaRenderScene records;
    records.rebuild(scene);
    const std::array candidates{far_door, near_door};

    const auto selected = viewer::select_area_object_candidate(
        {
            .origin = {0.0f, 0.25f, 0.25f},
            .direction = {1.0f, 0.0f, 0.0f},
        },
        candidates, records, scene);

    ASSERT_EQ(selected.status, viewer::AreaObjectSelectionStatus::hit);
    EXPECT_EQ(selected.object, far_door);
    EXPECT_EQ(selected.candidate_index, 0u);
    EXPECT_EQ(selected.bounds.min, glm::vec3(3.0f, 0.0f, 0.0f));
    EXPECT_EQ(selected.bounds.max, glm::vec3(4.0f, 1.0f, 1.0f));
    EXPECT_EQ(selected.position, glm::vec3(3.0f, 0.25f, 0.25f));
    EXPECT_FLOAT_EQ(selected.distance, 3.0f);

    const std::array duplicate_candidates{near_door, near_door};
    EXPECT_EQ(viewer::select_area_object_candidate(
                  {{0.0f, 0.25f, 0.25f}, {1.0f, 0.0f, 0.0f}},
                  duplicate_candidates, records, scene)
                  .status,
        viewer::AreaObjectSelectionStatus::invalid_input);
    destroy_selection_model_buffers(scene);
}

TEST(RenderViewerAreaSelection, LiveCreaturePickingFillsPartGapsWithoutStealingOtherTargets)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) {
        GTEST_SKIP() << "headless graphics context unavailable";
    }
    LiveObjects live;
    const auto scout = live.make<nw::Creature>();
    const auto door = live.make<nw::Door>();
    viewer::PreviewScene scene;
    // Two parts on one actor. The gap between their boxes must stay walkable.
    for (float z : {0.0f, 1.5f}) {
        auto part = make_selection_model(gfx.context,
            {{{1.5f, 0.1f, z}, {1.5f, 0.9f, z}, {1.5f, 0.5f, z + 1.0f}}},
            {.min = {1.0f, 0.1f, z}, .max = {2.0f, 0.9f, z + 1.0f}});
        ASSERT_TRUE(part);
        part->primitives[0].tile_fade = nw::render::kTileFadeFadeable;
        scene.add(std::move(part));
        scene.static_area_model_info.back().kind = nw::ObjectType::creature;
        scene.static_area_model_info.back().object = scout;
    }
    auto model = make_selection_model(gfx.context,
        {{{3.0f, 0.0f, 0.5f}, {3.0f, 0.5f, 0.5f}, {3.0f, 0.0f, 1.0f}}},
        {.min = {3.0f, 0.0f, 0.5f}, .max = {3.5f, 0.5f, 1.0f}});
    ASSERT_TRUE(model);
    scene.add(std::move(model));
    scene.static_area_model_info.back().kind = nw::ObjectType::door;
    scene.static_area_model_info.back().object = door;
    viewer::AreaRenderScene records;
    records.rebuild(scene);

    const std::array candidates{door, scout};
    const auto ray = [](float y, float z) {
        return viewer::ViewerRay{.origin = {0, y, z}, .direction = {1, 0, 0}};
    };
    const std::array rays{
        ray(0.80f, 0.7f),  // Empty triangle corner inside the lower part.
        ray(0.50f, 0.5f),  // Direct hit on the scout.
        ray(0.15f, 0.7f),  // Direct hit on the door through a gap.
        ray(0.50f, 1.2f),  // Between parts, inside the joined box.
        ray(0.95f, 0.5f),  // Beside the scout.
        ray(0.89f, 0.95f), // Empty outer corner of the lower box.
    };
    std::array<viewer::AreaObjectCandidateSelection, rays.size()> picks;
    viewer::select_area_object_candidates(rays, candidates, records, scene, picks);
    EXPECT_EQ(picks[0].status, viewer::AreaObjectSelectionStatus::miss);
    viewer::select_area_object_candidates(rays, candidates, records, scene, picks,
        {}, viewer::AreaCandidateMode::live_interaction);
    EXPECT_EQ(picks[0].object, scout);
    EXPECT_EQ(picks[0].candidate_index, 1u);
    EXPECT_NEAR(picks[0].distance, 1.5f - 0.5f * std::sqrt(1.0f - 0.75f * 0.75f - 0.4f * 0.4f), 1.0e-5f);
    EXPECT_EQ(picks[1].object, scout);
    EXPECT_FLOAT_EQ(picks[1].distance, 1.5f);
    EXPECT_EQ(picks[2].object, door);
    EXPECT_FLOAT_EQ(picks[2].distance, 3.0f);
    EXPECT_EQ(picks[3].status, viewer::AreaObjectSelectionStatus::miss);
    EXPECT_EQ(picks[4].status, viewer::AreaObjectSelectionStatus::miss);
    EXPECT_EQ(picks[5].status, viewer::AreaObjectSelectionStatus::miss);
    const std::array fades{viewer::TileCutaway{.direct = 1.0f}};
    EXPECT_EQ(viewer::select_area_object_candidate(rays[0], candidates, records, scene, fades,
                  viewer::AreaCandidateMode::live_interaction)
                  .status,
        viewer::AreaObjectSelectionStatus::miss);
    // A retained box with no usable triangle cannot supply a fallback.
    scene.static_models[0]->primitives[0].index_count = 2;
    EXPECT_EQ(viewer::select_area_object_candidate(rays[0], candidates, records, scene, {},
                  viewer::AreaCandidateMode::live_interaction)
                  .status,
        viewer::AreaObjectSelectionStatus::miss);
    destroy_selection_model_buffers(scene);
}

struct AreaSelectionCandidate {
    nw::ObjectHandle object;
    nw::ObjectType kind = nw::ObjectType::invalid;
};

TEST(RenderViewerAreaSelection, AreaFixtureObjectsProduceDistinctWorkbenchSnapshots)
{
    auto* module = nw::kernel::load_module("test_data/user/modules/module_as_dir", false);
    ASSERT_NE(module, nullptr);

    const nw::Resref area_resref{"test_area"sv};
    if (nw::kernel::resman().demand({area_resref, nw::ResourceType::are}).bytes.size() == 0u) {
        GTEST_SKIP() << "test_area fixture unavailable";
    }

    auto* area = nw::kernel::objects().make_area(area_resref);
    ASSERT_NE(area, nullptr);
    ASSERT_TRUE(area->instantiate());
    const auto area_handle = area->handle();

    std::vector<AreaSelectionCandidate> candidates;
    const auto append_first = [&candidates](const auto& objects, nw::ObjectType kind) {
        if (!objects.empty() && objects.front()) {
            candidates.push_back({objects.front()->handle(), kind});
        }
    };
    append_first(area->creatures, nw::ObjectType::creature);
    append_first(area->doors, nw::ObjectType::door);
    append_first(area->items, nw::ObjectType::item);
    append_first(area->placeables, nw::ObjectType::placeable);
    if (candidates.size() < 2) {
        area->clear();
        nw::kernel::objects().destroy(area_handle);
        GTEST_SKIP() << "test_area fixture has fewer than two selectable object types";
    }

    const std::array objects{candidates[0].object, candidates[1].object};
    nw::toolset::PropertyTreeExpansionState expansion;
    std::array<nw::toolset::PropertyTreeSnapshot, 2> snapshots;

    for (size_t index = 0; index < snapshots.size(); ++index) {
        nw::toolset::build_property_rows(
            nw::kernel::runtime(), objects[index], expansion, {}, snapshots[index]);
        EXPECT_EQ(snapshots[index].status, nw::toolset::PropertyTreeStatus::ready);
        EXPECT_GT(snapshots[index].persistent_propset_count, 0u);
        EXPECT_FALSE(snapshots[index].rows.empty());
    }

    EXPECT_NE(snapshots[0].object, snapshots[1].object);
    EXPECT_NE(snapshots[0].rows.front().root_propset_type, snapshots[1].rows.front().root_propset_type);

    const auto first_object = objects[0];
    const auto second_object = objects[1];
    area->clear();
    nw::kernel::objects().destroy(area_handle);
    EXPECT_FALSE(nw::kernel::objects().valid(first_object));
    EXPECT_FALSE(nw::kernel::objects().valid(second_object));
    EXPECT_FALSE(nw::kernel::objects().valid(area_handle));
}

} // namespace
