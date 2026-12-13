#include <gtest/gtest.h>

#include <nw/formats/StaticTwoDA.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/nav/NavGeometry.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Module.hpp>
#include <nw/physics/PhysicsCamera.hpp>
#include <nw/physics/PhysicsNwnGeometry.hpp>
#include <nw/physics/PhysicsWorld.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace {

using namespace nw::physics;

TEST(PhysicsWorld, RejectsInvalidConfigAndHandlesExplicitly)
{
    EXPECT_FALSE(physics_backend_name().empty());

    PhysicsWorldState uninit;
    EXPECT_FALSE(uninit.valid());
    EXPECT_EQ(step_physics_world(uninit, 1.0f / 60.0f), PhysicsStatus::rejected);

    PhysicsWorldConfig bad_gravity{};
    bad_gravity.gravity = {0.0f, 0.0f, std::numeric_limits<float>::quiet_NaN()};
    EXPECT_EQ(initialize_physics_world(uninit, bad_gravity), PhysicsStatus::rejected);
    EXPECT_FALSE(uninit.valid());

    PhysicsWorldConfig zero_bodies{};
    zero_bodies.max_bodies = 0;
    EXPECT_EQ(initialize_physics_world(uninit, zero_bodies), PhysicsStatus::rejected);

    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world), PhysicsStatus::ok);
    EXPECT_TRUE(world.valid());

    // Invalid primitive inputs and mismatched output span lengths are rejected cleanly.
    const std::array<PhysicsPrimitiveShapeInput, 3> shape_inputs{{
        {.kind = PhysicsShapeKind::sphere, .radius = 0.0f},
        {.kind = PhysicsShapeKind::box, .half_extents = {1.0f, -1.0f, 1.0f}},
        {.kind = PhysicsShapeKind::sphere, .radius = 0.5f},
    }};
    std::array<PhysicsShapeResult, 2> short_out{};
    const auto bad_span = create_primitive_shapes(world, shape_inputs, short_out);
    EXPECT_EQ(bad_span.output_count, 0u);
    EXPECT_EQ(bad_span.rejected_count, 3u);

    std::array<PhysicsShapeResult, 3> shape_out{};
    const auto shape_stats = create_primitive_shapes(world, shape_inputs, shape_out);
    EXPECT_EQ(shape_stats.output_count, 1u);
    EXPECT_EQ(shape_stats.rejected_count, 2u);
    EXPECT_EQ(shape_out[0].status, PhysicsStatus::rejected);
    EXPECT_EQ(shape_out[1].status, PhysicsStatus::rejected);
    ASSERT_EQ(shape_out[2].status, PhysicsStatus::ok);
    const PhysicsShapeId valid_shape = shape_out[2].id;

    // Destroy shape -> stale generation must be rejected when creating a body.
    const auto destroy_stats = destroy_shapes(world, std::span{&valid_shape, 1u});
    EXPECT_EQ(destroy_stats.output_count, 1u);

    const PhysicsBodyCreateInput stale_body_in{.shape = valid_shape};
    PhysicsBodyCreateResult stale_body_out{};
    const auto body_stats = create_bodies(world, std::span{&stale_body_in, 1u}, std::span{&stale_body_out, 1u});
    EXPECT_EQ(body_stats.output_count, 0u);
    EXPECT_EQ(body_stats.rejected_count, 1u);
    EXPECT_EQ(stale_body_out.status, PhysicsStatus::rejected);

    EXPECT_EQ(step_physics_world(world, 0.0f), PhysicsStatus::rejected);
    EXPECT_EQ(step_physics_world(world, std::numeric_limits<float>::quiet_NaN()), PhysicsStatus::rejected);
}

TEST(PhysicsWorld, PrimitiveDynamicBodiesFallUnderZUpGravityAndRestOnFloor)
{
    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world, {.gravity = {0.0f, 0.0f, -9.81f}}), PhysicsStatus::ok);

    const std::array<PhysicsPrimitiveShapeInput, 4> shapes_in{{
        {.kind = PhysicsShapeKind::box, .half_extents = {20.0f, 20.0f, 0.5f}},      // floor
        {.kind = PhysicsShapeKind::box, .half_extents = {0.5f, 0.5f, 0.5f}},        // dynamic box
        {.kind = PhysicsShapeKind::sphere, .radius = 0.30f},                        // dynamic sphere
        {.kind = PhysicsShapeKind::capsule, .radius = 0.25f, .half_height = 0.45f}, // Z-up capsule (half total = 0.70)
    }};
    std::array<PhysicsShapeResult, 4> shapes_out{};
    ASSERT_EQ(create_primitive_shapes(world, shapes_in, shapes_out).output_count, 4u);

    const std::array<PhysicsBodyCreateInput, 4> bodies_in{{
        {
            .shape = shapes_out[0].id,
            .position = {0.0f, 0.0f, -0.5f},
            .motion = PhysicsMotionType::static_body,
            .layer = PhysicsLayer::world_static,
        },
        {
            .shape = shapes_out[1].id,
            .position = {-3.0f, 0.0f, 3.0f},
            .motion = PhysicsMotionType::dynamic,
            .layer = PhysicsLayer::dynamic,
        },
        {
            .shape = shapes_out[2].id,
            .position = {0.0f, 0.0f, 3.0f},
            .motion = PhysicsMotionType::dynamic,
            .layer = PhysicsLayer::dynamic,
        },
        {
            .shape = shapes_out[3].id,
            .position = {3.0f, 0.0f, 3.0f},
            .motion = PhysicsMotionType::dynamic,
            .layer = PhysicsLayer::dynamic,
        },
    }};
    std::array<PhysicsBodyCreateResult, 4> bodies_out{};
    ASSERT_EQ(create_bodies(world, bodies_in, bodies_out).output_count, 4u);

    constexpr float dt = 1.0f / 60.0f;
    for (int tick = 0; tick < 180; ++tick) {
        ASSERT_EQ(step_physics_world(world, dt), PhysicsStatus::ok);
    }

    const std::array<PhysicsBodyId, 3> dyn_ids{bodies_out[1].id, bodies_out[2].id, bodies_out[3].id};
    std::array<PhysicsBodyTransformResult, 3> transforms{};
    ASSERT_EQ(read_body_transforms(world, dyn_ids, transforms).output_count, 3u);

    EXPECT_NEAR(transforms[0].position.z, 0.50f, 0.05f);
    EXPECT_NEAR(transforms[1].position.z, 0.30f, 0.05f);
    EXPECT_NEAR(transforms[2].position.z, 0.70f, 0.08f);

    // Query-only worlds accept step calls cleanly without moving dynamic bodies.
    PhysicsWorldState query_world;
    ASSERT_EQ(initialize_physics_world(query_world, {.query_only = true}), PhysicsStatus::ok);
    PhysicsShapeResult qs{};
    ASSERT_EQ(create_primitive_shapes(query_world, std::span{&shapes_in[2], 1u}, std::span{&qs, 1u}).output_count, 1u);
    const PhysicsBodyCreateInput qbi{
        .shape = qs.id,
        .position = {0.0f, 0.0f, 5.0f},
        .motion = PhysicsMotionType::dynamic,
        .layer = PhysicsLayer::dynamic,
    };
    PhysicsBodyCreateResult qbo{};
    ASSERT_EQ(create_bodies(query_world, std::span{&qbi, 1u}, std::span{&qbo, 1u}).output_count, 1u);
    ASSERT_EQ(step_physics_world(query_world, dt), PhysicsStatus::ok);
    PhysicsBodyTransformResult qtr{};
    ASSERT_EQ(read_body_transforms(query_world, std::span{&qbo.id, 1u}, std::span{&qtr, 1u}).output_count, 1u);
    EXPECT_FLOAT_EQ(qtr.position.z, 5.0f);
}

TEST(PhysicsWorld, QueriesRespectLayersIgnoredBodiesBackfaceModeAndOverlaps)
{
    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world, {.query_only = true}), PhysicsStatus::ok);

    // Single-sided mesh wall at y = 2.0 facing -Y (front normal {0, -1, 0}).
    const std::array<glm::vec3, 4> wall_verts{{
        {-2.0f, 2.0f, 0.0f},
        {2.0f, 2.0f, 0.0f},
        {2.0f, 2.0f, 4.0f},
        {-2.0f, 2.0f, 4.0f},
    }};
    const std::array<uint32_t, 6> wall_indices{0, 1, 2, 0, 2, 3};
    const PhysicsMeshShapeInput mesh_in{.vertices = wall_verts, .indices = wall_indices};
    PhysicsShapeResult wall_shape{};
    ASSERT_EQ(create_mesh_shapes(world, std::span{&mesh_in, 1u}, std::span{&wall_shape, 1u}).output_count, 1u);

    const PhysicsPrimitiveShapeInput box_in{.kind = PhysicsShapeKind::box, .half_extents = {0.5f, 0.5f, 1.0f}};
    PhysicsShapeResult box_shape{};
    ASSERT_EQ(create_primitive_shapes(world, std::span{&box_in, 1u}, std::span{&box_shape, 1u}).output_count, 1u);

    const std::array<PhysicsBodyCreateInput, 2> bodies_in{{
        {
            .shape = wall_shape.id,
            .position = {0.0f, 0.0f, 0.0f},
            .motion = PhysicsMotionType::static_body,
            .layer = PhysicsLayer::camera_structural,
            .user_data = 101u,
        },
        {
            .shape = box_shape.id,
            .position = {0.0f, 1.0f, 1.0f},
            .motion = PhysicsMotionType::static_body,
            .layer = PhysicsLayer::placeable,
            .user_data = 202u,
        },
    }};
    std::array<PhysicsBodyCreateResult, 2> bodies_out{};
    ASSERT_EQ(create_bodies(world, bodies_in, bodies_out).output_count, 2u);
    const PhysicsBodyId wall_body = bodies_out[0].id;
    const PhysicsBodyId prop_body = bodies_out[1].id;

    const std::array<PhysicsRayInput, 5> rays{{
        // 0: All layers from y=-2 -> hits closer placeable at y=0.5.
        {.origin = {0.0f, -2.0f, 1.0f}, .displacement = {0.0f, 6.0f, 0.0f}, .layer_mask = PhysicsLayer::all},
        // 1: camera_structural only -> skips placeable, hits wall at y=2.0.
        {.origin = {0.0f, -2.0f, 1.0f}, .displacement = {0.0f, 6.0f, 0.0f}, .layer_mask = PhysicsLayer::camera_structural},
        // 2: All layers ignoring placeable -> hits wall.
        {.origin = {0.0f, -2.0f, 1.0f}, .displacement = {0.0f, 6.0f, 0.0f}, .layer_mask = PhysicsLayer::all, .ignored_body = prop_body},
        // 3: From behind wall (+Y to -Y), ignore backfaces -> misses wall.
        {.origin = {0.0f, 4.0f, 1.0f}, .displacement = {0.0f, -2.2f, 0.0f}, .layer_mask = PhysicsLayer::camera_structural, .back_face_mode = PhysicsBackFaceMode::ignore},
        // 4: From behind wall (+Y to -Y), collide backfaces -> hits wall.
        {.origin = {0.0f, 4.0f, 1.0f}, .displacement = {0.0f, -2.2f, 0.0f}, .layer_mask = PhysicsLayer::camera_structural, .back_face_mode = PhysicsBackFaceMode::collide},
    }};
    std::array<PhysicsRayHit, 5> ray_hits{};
    ASSERT_EQ(cast_rays(world, rays, ray_hits).output_count, 5u);

    EXPECT_TRUE(ray_hits[0].hit);
    EXPECT_EQ(ray_hits[0].body, prop_body);
    EXPECT_EQ(ray_hits[0].user_data, 202u);
    EXPECT_EQ(ray_hits[0].layer, PhysicsLayer::placeable);
    EXPECT_NEAR(ray_hits[0].position.y, 0.5f, 0.02f);

    EXPECT_TRUE(ray_hits[1].hit);
    EXPECT_EQ(ray_hits[1].body, wall_body);
    EXPECT_EQ(ray_hits[1].user_data, 101u);
    EXPECT_EQ(ray_hits[1].layer, PhysicsLayer::camera_structural);
    EXPECT_NEAR(ray_hits[1].position.y, 2.0f, 0.02f);

    EXPECT_TRUE(ray_hits[2].hit);
    EXPECT_EQ(ray_hits[2].body, wall_body);

    EXPECT_FALSE(ray_hits[3].hit);
    EXPECT_TRUE(ray_hits[4].hit);
    EXPECT_EQ(ray_hits[4].body, wall_body);

    // Swept sphere (radius 0.30) filtered to camera_structural stops 0.30 m in front of y=2.0.
    const PhysicsSphereCastInput sc_in{
        .origin = {0.0f, -2.0f, 1.0f},
        .displacement = {0.0f, 6.0f, 0.0f},
        .radius = 0.30f,
        .layer_mask = PhysicsLayer::camera_structural,
    };
    PhysicsSphereCastHit sc_hit{};
    ASSERT_EQ(cast_spheres(world, std::span{&sc_in, 1u}, std::span{&sc_hit, 1u}).output_count, 1u);
    EXPECT_TRUE(sc_hit.hit);
    EXPECT_EQ(sc_hit.body, wall_body);
    EXPECT_NEAR(sc_hit.center_at_hit.y, 1.70f, 0.03f);

    // Sphere overlap at (0, 1.5, 1.0) radius 0.65 touches both placeable (y in [0.5, 1.5]) and wall (y=2.0).
    const std::array<PhysicsSphereOverlapInput, 2> ov_in{{
        {.center = {0.0f, 1.5f, 1.0f}, .radius = 0.65f, .layer_mask = PhysicsLayer::all},
        {.center = {0.0f, 1.5f, 1.0f}, .radius = 0.65f, .layer_mask = PhysicsLayer::all, .ignored_body = prop_body},
    }};
    nw::Vector<PhysicsOverlapHit> hit_arena;
    std::array<PhysicsSphereOverlapResult, 2> ov_out{};
    ASSERT_EQ(overlap_spheres(world, ov_in, hit_arena, ov_out).output_count, 2u);
    EXPECT_EQ(ov_out[0].hit_count, 2u);
    EXPECT_EQ(ov_out[1].hit_count, 1u);
    EXPECT_EQ(hit_arena[ov_out[1].hit_offset].body, wall_body);
}

TEST(PhysicsWorld, BatchEnableToggleUpdatesDoorObstaclesCleanly)
{
    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world, {.query_only = true}), PhysicsStatus::ok);

    const PhysicsPrimitiveShapeInput door_shape_in{.kind = PhysicsShapeKind::box, .half_extents = {1.0f, 0.15f, 1.5f}};
    PhysicsShapeResult door_shape{};
    ASSERT_EQ(create_primitive_shapes(world, std::span{&door_shape_in, 1u}, std::span{&door_shape, 1u}).output_count, 1u);

    const PhysicsBodyCreateInput door_in{
        .shape = door_shape.id,
        .position = {0.0f, 3.0f, 1.5f},
        .motion = PhysicsMotionType::static_body,
        .layer = PhysicsLayer::door,
        .user_data = 77u,
        .enabled = true,
    };
    PhysicsBodyCreateResult door_out{};
    ASSERT_EQ(create_bodies(world, std::span{&door_in, 1u}, std::span{&door_out, 1u}).output_count, 1u);

    const PhysicsRayInput ray{.origin = {0.0f, 0.0f, 1.0f}, .displacement = {0.0f, 6.0f, 0.0f}, .layer_mask = PhysicsLayer::door};
    PhysicsRayHit hit{};
    ASSERT_EQ(cast_rays(world, std::span{&ray, 1u}, std::span{&hit, 1u}).output_count, 1u);
    EXPECT_TRUE(hit.hit);

    const PhysicsBodyToggleInput disable_in{.id = door_out.id, .enabled = false};
    PhysicsStatus toggle_status = PhysicsStatus::rejected;
    ASSERT_EQ(set_bodies_enabled(world, std::span{&disable_in, 1u}, std::span{&toggle_status, 1u}).output_count, 1u);
    EXPECT_EQ(toggle_status, PhysicsStatus::ok);

    ASSERT_EQ(cast_rays(world, std::span{&ray, 1u}, std::span{&hit, 1u}).output_count, 1u);
    EXPECT_FALSE(hit.hit);

    const PhysicsBodyToggleInput enable_in{.id = door_out.id, .enabled = true};
    ASSERT_EQ(set_bodies_enabled(world, std::span{&enable_in, 1u}, std::span{&toggle_status, 1u}).output_count, 1u);
    EXPECT_EQ(toggle_status, PhysicsStatus::ok);

    ASSERT_EQ(cast_rays(world, std::span{&ray, 1u}, std::span{&hit, 1u}).output_count, 1u);
    EXPECT_TRUE(hit.hit);
    EXPECT_EQ(hit.user_data, 77u);
}

TEST(PhysicsWorld, ZUpCharacterClimbsStepAndStopsAtStructuralWall)
{
    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world, {.gravity = {0.0f, 0.0f, -9.81f}}), PhysicsStatus::ok);

    const std::array<PhysicsPrimitiveShapeInput, 3> shapes_in{{
        {.kind = PhysicsShapeKind::box, .half_extents = {20.0f, 20.0f, 0.5f}}, // floor at z=0
        {.kind = PhysicsShapeKind::box, .half_extents = {5.0f, 2.0f, 0.125f}}, // 0.25m step platform (top z=0.25)
        {.kind = PhysicsShapeKind::box, .half_extents = {5.0f, 0.25f, 2.0f}},  // tall wall at y=5.0
    }};
    std::array<PhysicsShapeResult, 3> shapes_out{};
    ASSERT_EQ(create_primitive_shapes(world, shapes_in, shapes_out).output_count, 3u);

    const std::array<PhysicsBodyCreateInput, 3> bodies_in{{
        {.shape = shapes_out[0].id, .position = {0.0f, 0.0f, -0.5f}, .layer = PhysicsLayer::world_static},
        {.shape = shapes_out[1].id, .position = {0.0f, 3.0f, 0.125f}, .layer = PhysicsLayer::world_static},
        {.shape = shapes_out[2].id, .position = {0.0f, 5.0f, 2.0f}, .layer = PhysicsLayer::camera_structural},
    }};
    std::array<PhysicsBodyCreateResult, 3> bodies_out{};
    ASSERT_EQ(create_bodies(world, bodies_in, bodies_out).output_count, 3u);

    const PhysicsCharacterCreateInput ch_in{
        .position = {0.0f, 0.0f, 0.0f},
        .radius = 0.35f,
        .height = 1.80f,
        .max_step_height = 0.40f,
        .stick_to_floor_step_down = 0.50f,
    };
    PhysicsCharacterCreateResult ch_out{};
    ASSERT_EQ(create_characters(world, std::span{&ch_in, 1u}, std::span{&ch_out, 1u}).output_count, 1u);
    ASSERT_EQ(ch_out.status, PhysicsStatus::ok);

    PhysicsCharacterMoveResult move_out{};
    constexpr float dt = 1.0f / 60.0f;
    for (int tick = 0; tick < 120; ++tick) {
        const PhysicsCharacterMoveInput mv{
            .id = ch_out.id,
            .desired_velocity = {0.0f, 4.0f, 0.0f},
            .dt = dt,
        };
        ASSERT_EQ(move_characters(world, std::span{&mv, 1u}, std::span{&move_out, 1u}).output_count, 1u);
    }

    // Climbed onto the 0.25m step and stopped in front of the wall at y = 4.75 - radius (0.35) = 4.40.
    EXPECT_EQ(move_out.ground_state, PhysicsCharacterGroundState::on_ground);
    EXPECT_NEAR(move_out.position.z, 0.25f, 0.05f);
    EXPECT_GT(move_out.position.y, 3.5f);
    EXPECT_LT(move_out.position.y, 4.55f);

    ASSERT_EQ(destroy_characters(world, std::span{&ch_out.id, 1u}).output_count, 1u);
}

TEST(PhysicsNwnGeometry, ExtrudesWatertightStructuralWallsOnlyOnWalkableBoundariesAndPopulatesRealArea)
{
    // 1. Synthetic 2-quad strip: y in [0, 5] is walkable street (surface 1), y in [5, 10] is non-walkable building (surface 0).
    nw::nav::NavGeometry geom;
    geom.vertices = {
        {0.0f, 0.0f, 0.0f},
        {5.0f, 0.0f, 0.0f},
        {5.0f, 5.0f, 0.0f},
        {0.0f, 5.0f, 0.0f},
        {5.0f, 10.0f, 0.0f},
        {0.0f, 10.0f, 0.0f},
    };
    geom.indices = {
        0,
        1,
        2,
        0,
        2,
        3,
        3,
        2,
        4,
        3,
        4,
        5,
    };
    geom.surface = {1u, 1u, 0u, 0u};
    geom.kind.assign(4, nw::nav::NavGeometryKind::tile_wok);
    geom.owner.assign(4, 0u);
    (void)nw::nav::build_nav_geometry_adjacency(geom);

    const std::array<uint8_t, 2> surface_walkable{0u, 1u};
    NwnPhysicsHullConfig synth_cfg{};
    synth_cfg.extrude_void_boundaries = true;
    NwnAreaPhysicsHulls hulls;
    const auto hull_stats = build_nwn_area_physics_hulls(geom, surface_walkable, nullptr, synth_cfg, hulls);
    ASSERT_EQ(hull_stats.status, PhysicsStatus::ok);
    EXPECT_EQ(hull_stats.terrain_triangle_count, 4u);
    // 4 outer edges of the walkable quad (including the shared edge at y=5 against non-walkable building),
    // NOT the shared diagonal between triangles 0 and 1!
    EXPECT_EQ(hull_stats.boundary_edge_count, 4u);
    EXPECT_EQ(hull_stats.structural_wall_triangle_count, 16u);

    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world, {.query_only = true}), PhysicsStatus::ok);
    NwnAreaPhysicsHandles handles;
    ASSERT_EQ(populate_nwn_area_physics_world(world, hulls, handles), PhysicsStatus::ok);
    EXPECT_TRUE(handles.terrain_body.valid());
    EXPECT_TRUE(handles.structural_wall_body.valid());

    // Camera swept sphere from street center (2.5, 2.5, 1.5) toward building (y=8) stops at y=5 - radius.
    const std::array<PhysicsSphereCastInput, 2> casts{{
        {
            .origin = {2.5f, 2.5f, 1.5f},
            .displacement = {0.0f, 5.5f, 0.0f},
            .radius = 0.30f,
            .layer_mask = PhysicsLayer::camera_structural,
        },
        // Short cast along open street (staying inside [0.5, 4.5]) -> zero hit!
        {
            .origin = {1.0f, 2.5f, 1.5f},
            .displacement = {3.0f, 0.0f, 0.0f},
            .radius = 0.30f,
            .layer_mask = PhysicsLayer::camera_structural,
        },
    }};
    std::array<PhysicsSphereCastHit, 2> hits{};
    ASSERT_EQ(cast_spheres(world, casts, hits).output_count, 2u);
    EXPECT_TRUE(hits[0].hit);
    EXPECT_EQ(hits[0].layer, PhysicsLayer::camera_structural);
    EXPECT_NEAR(hits[0].center_at_hit.y, 4.70f, 0.03f);
    EXPECT_FALSE(hits[1].hit);

    // 2. Real NWN module area: DockerDemo.mod ('start').
    auto* mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_NE(mod, nullptr);
    ASSERT_GT(mod->area_count(), 0u);
    auto* area = mod->get_area(0);
    ASSERT_NE(area, nullptr);

    nw::Vector<uint8_t> real_walkable;
    const auto* surfacemat = nw::kernel::twodas().get("surfacemat");
    ASSERT_NE(surfacemat, nullptr);
    ASSERT_GT(nw::nav::build_nav_surface_walkability(*surfacemat, real_walkable).walkable_count, 0u);

    nw::nav::NavGeometry real_tiles;
    const auto real_tile_stats = nw::nav::build_area_tile_nav_geometry(*area, nw::kernel::resman(), real_tiles);
    ASSERT_GT(real_tile_stats.wok_tile_count, 0u);

    nw::nav::NavObjectObstacleSnapshot real_obs;
    (void)nw::nav::build_area_object_nav_obstacles(*area, nw::kernel::resman(), real_obs);

    NwnAreaPhysicsHulls real_hulls;
    const auto real_hull_stats = build_nwn_area_physics_hulls(real_tiles, real_walkable, &real_obs, {}, real_hulls);
    ASSERT_EQ(real_hull_stats.status, PhysicsStatus::ok);
    EXPECT_GT(real_hull_stats.terrain_triangle_count, 0u);
    EXPECT_GT(real_hull_stats.structural_wall_triangle_count, 0u);

    PhysicsWorldState real_world;
    ASSERT_EQ(initialize_physics_world(real_world, {.query_only = true}), PhysicsStatus::ok);
    NwnAreaPhysicsHandles real_handles;
    ASSERT_EQ(populate_nwn_area_physics_world(real_world, real_hulls, real_handles), PhysicsStatus::ok);
    EXPECT_TRUE(real_handles.terrain_body.valid());
    EXPECT_TRUE(real_handles.structural_wall_body.valid());

    // Verify downward terrain ray hits the real area floor near area center.
    const float cx = 0.5f * static_cast<float>(area->width) * 10.0f;
    const float cy = 0.5f * static_cast<float>(area->height) * 10.0f;
    const PhysicsRayInput down_ray{
        .origin = {cx, cy, 20.0f},
        .displacement = {0.0f, 0.0f, -40.0f},
        .layer_mask = PhysicsLayer::world_static,
    };
    PhysicsRayHit down_hit{};
    ASSERT_EQ(cast_rays(real_world, std::span{&down_ray, 1u}, std::span{&down_hit, 1u}).output_count, 1u);
    EXPECT_TRUE(down_hit.hit);
    EXPECT_EQ(down_hit.layer, PhysicsLayer::world_static);

    // 3. Verify tile-span overload parity and Obscuring-only wall extrusion on real area.
    ASSERT_NE(area->tileset, nullptr);
    nw::nav::NavGeometry span_tiles;
    const auto span_stats = nw::nav::build_area_tile_nav_geometry(
        area->width, area->height, *area->tileset, area->tiles, nw::kernel::resman(), span_tiles);
    EXPECT_EQ(span_stats.wok_tile_count, real_tile_stats.wok_tile_count);
    EXPECT_EQ(span_tiles.triangle_count(), real_tiles.triangle_count());

    nw::Vector<uint8_t> real_obscuring;
    const auto obs_stats = nw::nav::build_nav_surface_obscuring(*surfacemat, real_obscuring);
    ASSERT_GT(obs_stats.obscuring_count, 0u);
    EXPECT_EQ(real_obscuring[2], 1u);  // Obscuring
    EXPECT_EQ(real_obscuring[7], 0u);  // Nonwalk (curbs/ledges)
    EXPECT_EQ(real_obscuring[8], 0u);  // Transparent (fences)
    EXPECT_EQ(real_obscuring[17], 0u); // DeepWater (fountains/canals)

    NwnAreaPhysicsHulls obs_hulls;
    const auto obs_hull_stats = build_nwn_area_physics_hulls(
        real_tiles, real_walkable, nullptr, {}, obs_hulls, real_obscuring);
    ASSERT_EQ(obs_hull_stats.status, PhysicsStatus::ok);
    EXPECT_GT(obs_hull_stats.obscuring_triangle_count, 0u);
    EXPECT_GT(obs_hull_stats.structural_wall_triangle_count, obs_hull_stats.obscuring_triangle_count);
}

TEST(PhysicsWorld, NwnObscuringHullsExcludeWaterCurbsAndFences)
{
    // Build a 3-strip synthetic walkmesh:
    //   y in [0, 5]: walkable Stone (surf 4)
    //   y in [5, 10], x in [0, 5]: DeepWater / Nonwalk fountain (surf 17, non-obscuring)
    //   y in [5, 10], x in [5, 10]: Obscuring building footprint (surf 2, obscuring)
    nw::nav::NavGeometry geom;
    geom.vertices = {
        {0.0f, 0.0f, 0.0f},
        {5.0f, 0.0f, 0.0f},
        {10.0f, 0.0f, 0.0f},
        {0.0f, 5.0f, 0.0f},
        {5.0f, 5.0f, 0.0f},
        {10.0f, 5.0f, 0.0f},
        {0.0f, 10.0f, 0.0f},
        {5.0f, 10.0f, 0.0f},
        {10.0f, 10.0f, 0.0f},
    };
    auto add_quad = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t surf) {
        geom.indices.insert(geom.indices.end(), {a, b, c, a, c, d});
        for (int k = 0; k < 2; ++k) {
            geom.surface.push_back(surf);
            geom.kind.push_back(nw::nav::NavGeometryKind::tile_wok);
            geom.owner.push_back(0u);
        }
    };
    add_quad(0, 1, 4, 3, 4u);  // Stone (walkable)
    add_quad(1, 2, 5, 4, 4u);  // Stone (walkable)
    add_quad(3, 4, 7, 6, 17u); // DeepWater (non-walkable, NOT obscuring)
    add_quad(4, 5, 8, 7, 2u);  // Obscuring building
    (void)nw::nav::build_nav_geometry_adjacency(geom);

    nw::Vector<uint8_t> walkable(20, 0u);
    walkable[4] = 1u;
    nw::Vector<uint8_t> obscuring(20, 0u);
    obscuring[2] = 1u;

    // Verify default config (extrude_void_boundaries = false) creates ZERO phantom
    // walls on unwelded open-street tile-seam T-junctions (adj < 0).
    NwnAreaPhysicsHulls open_street_hulls;
    const auto default_obs_stats = build_nwn_area_physics_hulls(geom, walkable, nullptr, {}, open_street_hulls, obscuring);
    ASSERT_EQ(default_obs_stats.status, PhysicsStatus::ok);
    EXPECT_EQ(default_obs_stats.boundary_edge_count, 2u); // ONLY the 2 edges touching Obscuring (y=5 and x=5)

    NwnAreaPhysicsHulls hulls;
    const auto stats = build_nwn_area_physics_hulls(geom, walkable, nullptr, {}, hulls, obscuring);
    ASSERT_EQ(stats.status, PhysicsStatus::ok);
    EXPECT_GT(stats.obscuring_triangle_count, 0u);
    EXPECT_GT(stats.structural_wall_triangle_count, 0u);

    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world, {.query_only = true}), PhysicsStatus::ok);
    NwnAreaPhysicsHandles handles;
    ASSERT_EQ(populate_nwn_area_physics_world(world, hulls, handles), PhysicsStatus::ok);

    // Cast across the fountain (x = 2.5, y = 2 -> 9, z = 2.0): must NOT hit camera_structural!
    // Cast into the Obscuring building (x = 7.5, y = 2 -> 9, z = 2.0): MUST hit wall at y = 5!
    const std::array<PhysicsSphereCastInput, 2> casts{{
        {
            .origin = {2.5f, 2.0f, 2.0f},
            .displacement = {0.0f, 7.0f, 0.0f},
            .radius = 0.22f,
            .layer_mask = PhysicsLayer::camera_structural,
        },
        {
            .origin = {7.5f, 2.0f, 2.0f},
            .displacement = {0.0f, 7.0f, 0.0f},
            .radius = 0.22f,
            .layer_mask = PhysicsLayer::camera_structural,
        },
    }};
    std::array<PhysicsSphereCastHit, 2> hits{};
    ASSERT_EQ(cast_spheres(world, casts, hits).output_count, 2u);
    EXPECT_FALSE(hits[0].hit);
    EXPECT_TRUE(hits[1].hit);
    EXPECT_EQ(hits[1].layer, PhysicsLayer::camera_structural);
    EXPECT_NEAR(hits[1].center_at_hit.y, 4.78f, 0.05f);
}

TEST(PhysicsWorld, CameraBoomCollisionDampingAndInitialOverlapParity)
{
    // Rejection checks on uninitialized world, bad config, and non-finite rows.
    PhysicsWorldState uninit;
    PhysicsCameraState state{};
    const PhysicsCameraConfig cfg{};
    const PhysicsCameraInput valid_in{
        .focus = {0.0f, 0.0f, 1.5f},
        .desired_eye = {0.0f, -6.0f, 3.0f},
        .desired_distance = 6.0f,
        .dt_seconds = 1.0f / 60.0f,
    };
    EXPECT_EQ(resolve_physics_camera(uninit, cfg, valid_in, state).status, PhysicsStatus::rejected);

    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world, {.query_only = true}), PhysicsStatus::ok);

    // Build:
    //  - Ground plane at z = 0 on world_static
    //  - Structural wall at y = 5.0 (x in [-10, 10], z in [0, 8]) on camera_structural
    //  - Decorative pillar box at (0, -3.0, 2.0) on placeable (must be IGNORED by camera!)
    const std::array<PhysicsPrimitiveShapeInput, 3> shapes_in{{
        {.kind = PhysicsShapeKind::box, .half_extents = {20.0f, 20.0f, 0.5f}},
        {.kind = PhysicsShapeKind::box, .half_extents = {10.0f, 0.25f, 4.0f}},
        {.kind = PhysicsShapeKind::box, .half_extents = {0.4f, 0.4f, 2.0f}},
    }};
    std::array<PhysicsShapeResult, 3> shapes_out{};
    ASSERT_EQ(create_primitive_shapes(world, shapes_in, shapes_out).output_count, 3u);

    const std::array<PhysicsBodyCreateInput, 3> bodies_in{{
        {
            .shape = shapes_out[0].id,
            .position = {0.0f, 0.0f, -0.5f},
            .motion = PhysicsMotionType::static_body,
            .layer = PhysicsLayer::world_static,
        },
        {
            .shape = shapes_out[1].id,
            .position = {0.0f, 5.25f, 4.0f}, // front face at y = 5.0
            .motion = PhysicsMotionType::static_body,
            .layer = PhysicsLayer::camera_structural,
        },
        {
            .shape = shapes_out[2].id,
            .position = {0.0f, -3.0f, 2.0f},
            .motion = PhysicsMotionType::static_body,
            .layer = PhysicsLayer::placeable,
        },
    }};
    std::array<PhysicsBodyCreateResult, 3> bodies_out{};
    ASSERT_EQ(create_bodies(world, bodies_in, bodies_out).output_count, 3u);

    // Reject invalid config and non-finite input explicitly.
    PhysicsCameraConfig bad_cfg = cfg;
    bad_cfg.probe_radius = 0.0f;
    EXPECT_EQ(resolve_physics_camera(world, bad_cfg, valid_in, state).status, PhysicsStatus::rejected);
    PhysicsCameraInput nan_in = valid_in;
    nan_in.desired_distance = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(resolve_physics_camera(world, cfg, nan_in, state).status, PhysicsStatus::rejected);

    // 1. Open space with decorative placeable pillar right in the sightline -> ZERO hit!
    PhysicsCameraState cam_state{};
    const PhysicsCameraInput through_pillar{
        .focus = {0.0f, 0.0f, 1.5f},
        .desired_eye = {0.0f, -8.0f, 1.5f},
        .desired_distance = 8.0f,
        .dt_seconds = 1.0f / 60.0f,
        .reset_smoothing = true,
    };
    const auto r_pillar = resolve_physics_camera(world, cfg, through_pillar, cam_state);
    ASSERT_EQ(r_pillar.status, PhysicsStatus::ok);
    EXPECT_FALSE(r_pillar.collided);
    EXPECT_NEAR(r_pillar.resolved_distance, 8.0f, 1.0e-3f);

    // 2. Swing into solid structural wall at y = 5.0 -> INSTANT push-in!
    const PhysicsCameraInput into_wall{
        .focus = {0.0f, 0.0f, 1.5f},
        .desired_eye = {0.0f, 10.0f, 1.5f},
        .desired_distance = 10.0f,
        .dt_seconds = 1.0f / 60.0f,
    };
    const auto r_wall = resolve_physics_camera(world, cfg, into_wall, cam_state);
    ASSERT_EQ(r_wall.status, PhysicsStatus::ok);
    EXPECT_TRUE(r_wall.collided);
    EXPECT_EQ(r_wall.hit_layer, PhysicsLayer::camera_structural);
    // Wall face is at y=5.0, probe_radius=0.22, skin=0.08 -> resolved ~ 4.70m (< 5.0m!).
    EXPECT_LT(r_wall.resolved_eye.y, 4.85f);
    EXPECT_NEAR(r_wall.resolved_distance, 4.70f, 0.06f);

    // 3. Swing back to open space -> holds briefly during corner hysteresis,
    //    then eases out smoothly and monotonically (NOT instant snap!).
    EXPECT_TRUE(cam_state.collided);
    const PhysicsCameraInput clear_open{
        .focus = {0.0f, 0.0f, 1.5f},
        .desired_eye = {0.0f, -10.0f, 1.5f},
        .desired_distance = 10.0f,
        .dt_seconds = 1.0f / 60.0f,
    };
    const auto r_hold = resolve_physics_camera(world, cfg, clear_open, cam_state);
    ASSERT_EQ(r_hold.status, PhysicsStatus::ok);
    EXPECT_FALSE(r_hold.collided);
    EXPECT_FALSE(cam_state.collided);
    EXPECT_NEAR(r_hold.resolved_distance, r_wall.resolved_distance, 1.0e-4f);

    float prev_dist = r_hold.resolved_distance;
    bool moved_after_delay = false;
    for (int f = 0; f < 100; ++f) {
        const auto rf = resolve_physics_camera(world, cfg, clear_open, cam_state);
        ASSERT_EQ(rf.status, PhysicsStatus::ok);
        EXPECT_GE(rf.resolved_distance, prev_dist);
        if (f == 12 && rf.resolved_distance > r_wall.resolved_distance + 0.05f) {
            moved_after_delay = true;
            EXPECT_LT(rf.resolved_distance, 8.0f);
        }
        prev_dist = rf.resolved_distance;
    }
    EXPECT_TRUE(moved_after_delay);
    EXPECT_NEAR(prev_dist, 10.0f, 0.05f);

    // 4. Initial-overlap disambiguation (focus 0.12m from wall at y = 5.0, probe_radius = 0.22m):
    //    4a) Casting INTO the wall (+Y): must clamp immediately to min_collision_distance!
    //    4b) Casting AWAY from the rear wall (-Y into open space): must NOT clamp!
    PhysicsCameraState overlap_in_state{};
    const PhysicsCameraInput overlap_into_wall{
        .focus = {0.0f, 4.88f, 1.5f},
        .desired_eye = {0.0f, 10.88f, 1.5f},
        .desired_distance = 6.0f,
        .dt_seconds = 1.0f / 60.0f,
        .reset_smoothing = true,
    };
    const auto r_into = resolve_physics_camera(world, cfg, overlap_into_wall, overlap_in_state);
    ASSERT_EQ(r_into.status, PhysicsStatus::ok);
    EXPECT_TRUE(r_into.collided);
    EXPECT_NEAR(r_into.resolved_distance, cfg.min_collision_distance, 0.05f);

    PhysicsCameraState overlap_away_state{};
    const PhysicsCameraInput overlap_away_from_wall{
        .focus = {0.0f, 4.88f, 1.5f},
        .desired_eye = {0.0f, -1.12f, 1.5f},
        .desired_distance = 6.0f,
        .dt_seconds = 1.0f / 60.0f,
        .reset_smoothing = true,
    };
    const auto r_away = resolve_physics_camera(world, cfg, overlap_away_from_wall, overlap_away_state);
    ASSERT_EQ(r_away.status, PhysicsStatus::ok);
    EXPECT_FALSE(r_away.collided);
    EXPECT_NEAR(r_away.resolved_distance, 6.0f, 1.0e-3f);

    // 5. Ground clearance: camera pitching below z=0 stops cleanly above floor.
    PhysicsCameraState ground_state{};
    const PhysicsCameraInput below_ground{
        .focus = {0.0f, 0.0f, 1.5f},
        .desired_eye = {0.0f, -4.0f, -2.5f},
        .desired_distance = std::sqrt(4.0f * 4.0f + 4.0f * 4.0f),
        .dt_seconds = 1.0f / 60.0f,
        .reset_smoothing = true,
    };
    const auto r_ground = resolve_physics_camera(world, cfg, below_ground, ground_state);
    ASSERT_EQ(r_ground.status, PhysicsStatus::ok);
    EXPECT_TRUE(r_ground.collided);
    EXPECT_EQ(r_ground.hit_layer, PhysicsLayer::world_static);
    EXPECT_GT(r_ground.resolved_eye.z, 0.15f);

    // 6. Batch transform parity (3 simultaneous cameras).
    const std::array<PhysicsCameraInput, 3> batch_in{through_pillar, into_wall, overlap_away_from_wall};
    std::array<PhysicsCameraState, 3> batch_states{};
    std::array<PhysicsCameraResult, 3> batch_out{};
    const auto batch_stats = resolve_physics_cameras(world, cfg, batch_in, batch_states, batch_out);
    EXPECT_EQ(batch_stats.output_count, 3u);
    EXPECT_EQ(batch_stats.rejected_count, 0u);
    EXPECT_FALSE(batch_out[0].collided);
    EXPECT_TRUE(batch_out[1].collided);
    EXPECT_FALSE(batch_out[2].collided);

    // 7. Dragon Age: Origins style CRPG mode:
    //    - Zoom distance is 100% player-owned (smoothly glides, never wall-yanked).
    //    - Zoom-coupled pitch floor raises far zoom naturally over rooftops while
    //      close zoom allows eye-level angles.
    //    - Horizontal eye-altitude roof check lifts gently just above the 8m roof
    //      (~37 deg, NOT 75 deg!) and does NOT trigger at all when eye is already
    //      above the roofline.
    PhysicsCameraConfig dao_cfg{};
    dao_cfg.mode = PhysicsCameraMode::dao_crpg;
    PhysicsCameraState dao_state{};

    // 7a. Already above the 8m wall (distance = 12m, pitch = 42 deg -> eye.z = 9.5m):
    //     horizontal sweep at z = 9.5m clears the 8m wall -> ZERO collision!
    const float dao_dist = 12.0f;
    const float above_roof_pitch = 0.733f; // ~42 degrees -> eye.z ~ 9.53m (> 8.0m wall!)
    const PhysicsCameraInput dao_above_roof{
        .focus = {0.0f, 0.0f, 1.5f},
        .desired_eye = {0.0f, dao_dist * std::cos(above_roof_pitch), 1.5f + dao_dist * std::sin(above_roof_pitch)},
        .desired_distance = dao_dist,
        .dt_seconds = 1.0f / 60.0f,
        .reset_smoothing = true,
    };
    const auto r_above = resolve_physics_camera(world, dao_cfg, dao_above_roof, dao_state);
    ASSERT_EQ(r_above.status, PhysicsStatus::ok);
    EXPECT_FALSE(r_above.collided);
    EXPECT_NEAR(r_above.resolved_distance, dao_dist, 1.0e-3f);
    EXPECT_NEAR(r_above.resolved_pitch_rad, above_roof_pitch, 1.0e-3f);

    // 7b. Low pitch (20 deg -> eye.z = 5.6m, inside/behind the 8m wall):
    //     keeps distance 100% unchanged and lifts gently just above 8m (~36-42 deg, NOT 75 deg!).
    PhysicsCameraState dao_wall_state{};
    const float low_pitch = 0.35f; // ~20 degrees
    const PhysicsCameraInput dao_into_wall{
        .focus = {0.0f, 0.0f, 1.5f},
        .desired_eye = {0.0f, dao_dist * std::cos(low_pitch), 1.5f + dao_dist * std::sin(low_pitch)},
        .desired_distance = dao_dist,
        .dt_seconds = 1.0f / 60.0f,
        .reset_smoothing = true,
    };
    const auto r_dao_wall = resolve_physics_camera(world, dao_cfg, dao_into_wall, dao_wall_state);
    ASSERT_EQ(r_dao_wall.status, PhysicsStatus::ok);
    EXPECT_TRUE(r_dao_wall.collided);
    EXPECT_EQ(r_dao_wall.hit_layer, PhysicsLayer::camera_structural);
    EXPECT_NEAR(r_dao_wall.resolved_distance, dao_dist, 1.0e-3f);
    EXPECT_GT(r_dao_wall.resolved_eye.z, 8.0f);
    EXPECT_LT(r_dao_wall.resolved_pitch_rad, 0.80f); // gentle roofline pitch, NOT straight overhead!

    // 7c. Zoom-coupled minimum pitch floor: far zoom (20m) in open space automatically
    //     elevates pitch to dao_far_min_pitch_rad (~45 deg); close zoom (4m) allows low pitch!
    PhysicsCameraState dao_far_state{};
    const PhysicsCameraInput dao_far_open{
        .focus = {0.0f, 0.0f, 1.5f},
        .desired_eye = {0.0f, -20.0f * std::cos(0.20f), 1.5f + 20.0f * std::sin(0.20f)},
        .desired_distance = 20.0f,
        .dt_seconds = 1.0f / 60.0f,
        .reset_smoothing = true,
    };
    const auto r_dao_far = resolve_physics_camera(world, dao_cfg, dao_far_open, dao_far_state);
    ASSERT_EQ(r_dao_far.status, PhysicsStatus::ok);
    EXPECT_FALSE(r_dao_far.collided);
    EXPECT_NEAR(r_dao_far.resolved_pitch_rad, dao_cfg.dao_far_min_pitch_rad, 1.0e-3f);

    PhysicsCameraState dao_close_state{};
    const PhysicsCameraInput dao_close_open{
        .focus = {0.0f, 0.0f, 1.5f},
        .desired_eye = {0.0f, -4.0f * std::cos(0.20f), 1.5f + 4.0f * std::sin(0.20f)},
        .desired_distance = 4.0f,
        .dt_seconds = 1.0f / 60.0f,
        .reset_smoothing = true,
    };
    const auto r_dao_close = resolve_physics_camera(world, dao_cfg, dao_close_open, dao_close_state);
    ASSERT_EQ(r_dao_close.status, PhysicsStatus::ok);
    EXPECT_FALSE(r_dao_close.collided);
    EXPECT_NEAR(r_dao_close.resolved_pitch_rad, 0.20f, 1.0e-3f);

    // 7d. Ground clearance over a rising hill: add a static hill plateau at z = 4.0m
    //     on world_static behind the character; DA:O pitch floor alone puts eye at ~2.7m,
    //     so ground clearance lifts eye smoothly above z = 4.0 + ground_clearance without
    //     changing desired_distance!
    const PhysicsPrimitiveShapeInput hill_shape_in{
        .kind = PhysicsShapeKind::box,
        .half_extents = {4.0f, 4.0f, 2.0f},
    };
    PhysicsShapeResult hill_shape_out{};
    ASSERT_EQ(create_primitive_shapes(world, std::span{&hill_shape_in, 1u}, std::span{&hill_shape_out, 1u}).output_count, 1u);
    const PhysicsBodyCreateInput hill_body_in{
        .shape = hill_shape_out.id,
        .position = {0.0f, -6.0f, 2.0f}, // top surface at z = 4.0m
        .motion = PhysicsMotionType::static_body,
        .layer = PhysicsLayer::world_static,
    };
    PhysicsBodyCreateResult hill_body_out{};
    ASSERT_EQ(create_bodies(world, std::span{&hill_body_in, 1u}, std::span{&hill_body_out, 1u}).output_count, 1u);

    PhysicsCameraState dao_ground_state{};
    const float hill_dist = 7.0f;
    const PhysicsCameraInput dao_into_hill{
        .focus = {0.0f, 0.0f, 1.5f},
        .desired_eye = {0.0f, -hill_dist * std::cos(0.18f), 1.5f + hill_dist * std::sin(0.18f)},
        .desired_distance = hill_dist,
        .dt_seconds = 1.0f / 60.0f,
        .reset_smoothing = true,
    };
    const auto r_dao_ground = resolve_physics_camera(world, dao_cfg, dao_into_hill, dao_ground_state);
    ASSERT_EQ(r_dao_ground.status, PhysicsStatus::ok);
    EXPECT_TRUE(r_dao_ground.collided);
    EXPECT_EQ(r_dao_ground.hit_layer, PhysicsLayer::world_static);
    EXPECT_NEAR(r_dao_ground.resolved_distance, hill_dist, 1.0e-3f);
    EXPECT_GE(r_dao_ground.resolved_eye.z, 4.0f + dao_cfg.ground_clearance - 0.1f);

    // 7e. Tall-tower safety net: standing 0.6m from a 24m tall building wall at
    //     distance = 10m cannot clear the roof even at max pitch (83 deg); the
    //     anti-clip safety net must keep resolved_eye strictly on the street side
    //     of the wall (y < 5.0m) — NEVER inside the hollow building!
    const PhysicsPrimitiveShapeInput tower_shape_in{
        .kind = PhysicsShapeKind::box,
        .half_extents = {10.0f, 0.25f, 12.0f},
    };
    PhysicsShapeResult tower_shape_out{};
    ASSERT_EQ(create_primitive_shapes(world, std::span{&tower_shape_in, 1u}, std::span{&tower_shape_out, 1u}).output_count, 1u);
    const PhysicsBodyCreateInput tower_body_in{
        .shape = tower_shape_out.id,
        .position = {0.0f, 5.25f, 12.0f}, // front face at y = 5.0, z in [0, 24]
        .motion = PhysicsMotionType::static_body,
        .layer = PhysicsLayer::camera_structural,
    };
    PhysicsBodyCreateResult tower_body_out{};
    ASSERT_EQ(create_bodies(world, std::span{&tower_body_in, 1u}, std::span{&tower_body_out, 1u}).output_count, 1u);

    PhysicsCameraState dao_tower_state{};
    const PhysicsCameraInput dao_into_tower{
        .focus = {0.0f, 4.4f, 1.5f},
        .desired_eye = {0.0f, 4.4f + 10.0f * std::cos(0.4f), 1.5f + 10.0f * std::sin(0.4f)},
        .desired_distance = 10.0f,
        .dt_seconds = 1.0f / 60.0f,
        .reset_smoothing = true,
    };
    const auto r_dao_tower = resolve_physics_camera(world, dao_cfg, dao_into_tower, dao_tower_state);
    ASSERT_EQ(r_dao_tower.status, PhysicsStatus::ok);
    EXPECT_TRUE(r_dao_tower.collided);
    EXPECT_LT(r_dao_tower.resolved_eye.y, 4.95f);

    // 8. Zero-spring CRPG mode (crpg_free):
    //    - Zoom distance & pitch are 100% player-owned even right next to a 24m
    //      building wall (NEVER auto-zoomed or pitch-pushed by buildings).
    //    - Terrain ground clearance still protects against dipping underground
    //      on world_static hills/slopes.
    PhysicsCameraConfig free_cfg{};
    free_cfg.mode = PhysicsCameraMode::crpg_free;
    PhysicsCameraState free_state{};

    const auto r_free_wall = resolve_physics_camera(world, free_cfg, dao_into_tower, free_state);
    ASSERT_EQ(r_free_wall.status, PhysicsStatus::ok);
    EXPECT_FALSE(r_free_wall.collided);
    EXPECT_NEAR(r_free_wall.resolved_distance, 10.0f, 1.0e-3f);
    EXPECT_NEAR(r_free_wall.resolved_pitch_rad, 0.4f, 1.0e-3f);

    PhysicsCameraInput near_wall = dao_into_tower;
    near_wall.focus = {0.0f, 0.0f, 1.5f};
    near_wall.desired_eye = {0.0f, 5.05f, 2.5f};
    near_wall.desired_distance = glm::distance(near_wall.focus, near_wall.desired_eye);
    PhysicsCameraState wall_state{};
    const auto contact_wall = resolve_physics_camera(world, free_cfg, near_wall, wall_state);
    ASSERT_TRUE(contact_wall.collided);
    EXPECT_EQ(contact_wall.hit_layer, PhysicsLayer::camera_structural);
    EXPECT_LT(contact_wall.resolved_eye.y, 5.0f - free_cfg.probe_radius);
    EXPECT_FLOAT_EQ(wall_state.current_distance, near_wall.desired_distance);

    // Wheel zoom out smoothly glides toward desired_distance without jumping.
    PhysicsCameraInput free_zoom = dao_into_tower;
    free_zoom.desired_distance = 16.0f;
    free_zoom.desired_eye = {0.0f, 4.4f + 16.0f * std::cos(0.4f), 1.5f + 16.0f * std::sin(0.4f)};
    free_zoom.reset_smoothing = false;
    const auto r_free_glide = resolve_physics_camera(world, free_cfg, free_zoom, free_state);
    ASSERT_EQ(r_free_glide.status, PhysicsStatus::ok);
    EXPECT_GT(r_free_glide.resolved_distance, 10.0f);
    EXPECT_LT(r_free_glide.resolved_distance, 16.0f);

    // Terrain hill (world_static at z = 4.0m) still prevents underground clipping.
    PhysicsCameraState free_hill_state{};
    const auto r_free_hill = resolve_physics_camera(world, free_cfg, dao_into_hill, free_hill_state);
    ASSERT_EQ(r_free_hill.status, PhysicsStatus::ok);
    EXPECT_TRUE(r_free_hill.collided);
    EXPECT_EQ(r_free_hill.hit_layer, PhysicsLayer::world_static);
    EXPECT_FLOAT_EQ(free_hill_state.current_distance, hill_dist);
    EXPECT_NEAR(r_free_hill.resolved_eye.y, dao_into_hill.desired_eye.y, 1.0e-4f);
    auto clear = dao_into_hill;
    // Start east of the hill. Starting north would sweep through the tower
    // at y = 5 before the eye could reach the terrain being tested.
    clear.desired_eye.x = -clear.desired_eye.y;
    clear.desired_eye.y = 0.0f;
    ASSERT_FALSE(resolve_physics_camera(world, free_cfg, clear, free_hill_state).collided);
    auto entry = dao_into_hill;
    entry.reset_smoothing = false;
    const auto contact = resolve_physics_camera(world, free_cfg, entry, free_hill_state);
    ASSERT_TRUE(contact.collided);
    EXPECT_GE(contact.resolved_eye.z, 4.0f + free_cfg.ground_clearance - 0.001f);
    clear.reset_smoothing = false;
    EXPECT_GT(resolve_physics_camera(world, free_cfg, clear, free_hill_state).resolved_eye.z, clear.desired_eye.z);
    clear.recenter = true;
    EXPECT_NEAR(resolve_physics_camera(world, free_cfg, clear, free_hill_state).resolved_eye.z, clear.desired_eye.z, 0.001f);
    EXPECT_GE(r_free_hill.resolved_eye.z, 4.0f + free_cfg.ground_clearance - 0.1f);
}

TEST(PhysicsWorld, TacticalOrbitReleasesWallContactContinuously)
{
    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world, {.query_only = true}), PhysicsStatus::ok);
    const PhysicsPrimitiveShapeInput wall{
        .kind = PhysicsShapeKind::box,
        .half_extents = {10.0f, 0.01f, 5.0f},
    };
    PhysicsShapeResult shape{};
    ASSERT_EQ(create_primitive_shapes(world, std::span{&wall, 1u}, std::span{&shape, 1u}).output_count, 1u);
    const PhysicsBodyCreateInput place_wall{
        .shape = shape.id,
        .position = {0.0f, 5.01f, 5.0f},
        .layer = PhysicsLayer::camera_structural,
    };
    PhysicsBodyCreateResult body{};
    ASSERT_EQ(create_bodies(world, std::span{&place_wall, 1u}, std::span{&body, 1u}).output_count, 1u);

    PhysicsCameraConfig config{};
    config.mode = PhysicsCameraMode::crpg_free;
    config.zoom_tau_s = 0.0f;
    const glm::vec3 focus{0.0f, 0.0f, 1.25f};
    // Step the requested eye beyond both faces and beyond the local probe reach.
    PhysicsCameraState crossing{};
    for (float y : {4.4f, 4.7f, 5.0f, 5.3f, 5.6f, 6.2f, 6.2f}) {
        const glm::vec3 eye{0.0f, y, 2.5f};
        const auto result = resolve_physics_camera(world, config, {
                                                                      .focus = focus,
                                                                      .desired_eye = eye,
                                                                      .desired_distance = glm::distance(eye, focus),
                                                                      .dt_seconds = 1.0f / 60.0f,
                                                                  },
            crossing);
        ASSERT_EQ(result.status, PhysicsStatus::ok);
        EXPECT_LE(result.resolved_eye.y, 5.0f - config.probe_radius + 0.001f);
    }
    // Home must keep sweeping from the near side, even when the requested
    // position is farther through the wall than the initial local probe.
    PhysicsCameraInput home{
        .focus = focus,
        .desired_eye = {0.0f, 6.2f, 2.5f},
        .desired_distance = glm::distance(focus, glm::vec3{0.0f, 6.2f, 2.5f}),
        .dt_seconds = 1.0f / 60.0f,
        .recenter = true,
    };
    for (int tick = 0; tick < 3; ++tick) {
        const auto blocked = resolve_physics_camera(world, config, home, crossing);
        ASSERT_TRUE(blocked.collided);
        EXPECT_LE(blocked.resolved_eye.y, 5.0f - config.probe_radius);
    }
    home.desired_eye.y = 4.0f;
    home.desired_distance = glm::distance(home.desired_eye, focus);
    EXPECT_LT(glm::distance(resolve_physics_camera(world, config, home, crossing).resolved_eye, home.desired_eye), 0.001f);

    for (int hz : {30, 60, 120}) {
        SCOPED_TRACE(hz);
        PhysicsCameraState state{};
        const float dt = 1.0f / static_cast<float>(hz);
        glm::vec3 last_offset{};
        bool was_touching = false;
        int releases = 0;
        // A twelve-second orbit. Compare the collision correction between frames
        // so the angular motion commanded by the player does not count as jitter.
        for (int frame = 0; frame <= 12 * hz; ++frame) {
            const float yaw = glm::radians(30.0f) * static_cast<float>(frame) * dt;
            const glm::vec3 eye = focus + 8.0f * glm::vec3{std::cos(0.65f) * std::cos(yaw), std::cos(0.65f) * std::sin(yaw), std::sin(0.65f)};
            const PhysicsCameraInput input{
                .focus = focus,
                .desired_eye = eye,
                .desired_distance = 8.0f,
                .dt_seconds = dt,
            };
            const auto result = resolve_physics_camera(world, config, input, state);
            ASSERT_EQ(result.status, PhysicsStatus::ok);
            const auto offset = result.resolved_eye - eye;
            if (result.collided && eye.y < 5.0f) {
                EXPECT_LE(result.resolved_eye.y, 5.0f - config.probe_radius + 0.001f);
            }
            if (was_touching && !result.collided) {
                ++releases;
                // At most one frame of exponential release, not the whole offset.
                const float limit = glm::length(last_offset) * (1.0f - std::exp(-dt / config.ease_out_tau_s)) + 0.001f;
                EXPECT_LE(glm::distance(offset, last_offset), limit);
                auto held = state;
                for (int tick = 0; tick < 2 * hz; ++tick) {
                    const auto stopped = resolve_physics_camera(world, config, input, held);
                    ASSERT_LT(glm::distance(stopped.resolved_eye, result.resolved_eye), 1.0e-5f);
                }
                auto fresh = state;
                auto reset_input = input;
                reset_input.reset_smoothing = true;
                EXPECT_LT(glm::distance(resolve_physics_camera(world, config, reset_input, fresh).resolved_eye, eye), 0.001f);
            }
            was_touching = result.collided;
            last_offset = offset;
        }
        EXPECT_GT(releases, 0);
        EXPECT_LT(glm::length(last_offset), 0.001f);
    }

    // A fast diagonal step can cross two thin faces at once. The slide along
    // the first wall must collide with the second one before entering the corner.
    PhysicsBodyCreateInput cross_wall = place_wall;
    cross_wall.position = {5.01f, 0.0f, 5.0f};
    cross_wall.rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3{0.0f, 0.0f, 1.0f});
    ASSERT_EQ(create_bodies(world, std::span{&cross_wall, 1u}, std::span{&body, 1u}).output_count, 1u);
    PhysicsCameraState corner{};
    PhysicsCameraInput diagonal{
        .focus = focus,
        .desired_eye = {4.0f, 4.0f, 2.5f},
        .dt_seconds = 1.0f / 60.0f,
    };
    diagonal.desired_distance = glm::distance(focus, diagonal.desired_eye);
    ASSERT_FALSE(resolve_physics_camera(world, config, diagonal, corner).collided);
    diagonal.desired_eye = {6.5f, 7.0f, 2.5f};
    diagonal.desired_distance = glm::distance(focus, diagonal.desired_eye);
    const auto stopped = resolve_physics_camera(world, config, diagonal, corner);
    EXPECT_TRUE(stopped.collided);
    EXPECT_LE(stopped.resolved_eye.x, 5.0f - config.probe_radius);
    EXPECT_LE(stopped.resolved_eye.y, 5.0f - config.probe_radius);
    EXPECT_GT(stopped.resolved_eye.x, 4.5f);
}

TEST(PhysicsWorld, TacticalOrbitClearsWallOffsetWhenItsLengthUnderflows)
{
    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world, {.query_only = true}), PhysicsStatus::ok);
    PhysicsCameraConfig config{};
    config.mode = PhysicsCameraMode::crpg_free;
    PhysicsCameraInput input{.desired_eye = {0.0f, 4.0f, 0.0f}, .desired_distance = 4.0f, .dt_seconds = 1.0f / 60.0f};
    PhysicsCameraState state{};
    ASSERT_EQ(resolve_physics_camera(world, config, input, state).status, PhysicsStatus::ok);

    // The component is a normal float, but its square rounds to zero.
    state.wall_offset.x = std::numeric_limits<float>::min();
    input.focus.x += 1.0f;
    input.desired_eye.x += 1.0f;
    const auto result = resolve_physics_camera(world, config, input, state);
    ASSERT_EQ(result.status, PhysicsStatus::ok);
    EXPECT_EQ(state.wall_offset, glm::vec3{0.0f});
    EXPECT_EQ(result.resolved_eye, input.desired_eye);
}

TEST(PhysicsWorld, TacticalFollowPassesUnderAnOverheadFloor)
{
    PhysicsWorldState world;
    ASSERT_EQ(initialize_physics_world(world, {.query_only = true}), PhysicsStatus::ok);
    const PhysicsPrimitiveShapeInput slab{.kind = PhysicsShapeKind::box, .half_extents = {1.0f, 2.0f, 0.05f}};
    PhysicsShapeResult shape{};
    ASSERT_EQ(create_primitive_shapes(world, std::span{&slab, 1}, std::span{&shape, 1}).output_count, 1u);
    const PhysicsBodyCreateInput overhead{.shape = shape.id, .position = {0.0f, 0.0f, 3.0f}, .layer = PhysicsLayer::world_static};
    PhysicsBodyCreateResult body{};
    ASSERT_EQ(create_bodies(world, std::span{&overhead, 1}, std::span{&body, 1}).output_count, 1u);

    PhysicsCameraConfig config{};
    config.mode = PhysicsCameraMode::crpg_free;
    PhysicsCameraState state{};
    for (int frame = 0; frame <= 90; ++frame) {
        const glm::vec3 eye{-1.5f + static_cast<float>(frame) / 30.0f, 0.0f, 1.75f};
        const glm::vec3 focus = eye + glm::vec3{0.0f, 4.0f, -0.5f};
        const PhysicsCameraInput input{.focus = focus, .desired_eye = eye, .desired_distance = glm::distance(eye, focus), .dt_seconds = 1.0f / 60.0f};
        const auto result = resolve_physics_camera(world, config, input, state);
        ASSERT_EQ(result.status, PhysicsStatus::ok);
        EXPECT_NEAR(result.resolved_eye.z, eye.z, 0.0001f);
    }
}

} // namespace
