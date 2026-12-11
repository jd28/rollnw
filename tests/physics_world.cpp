#include <gtest/gtest.h>

#include <nw/formats/StaticTwoDA.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/nav/NavGeometry.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Module.hpp>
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
    NwnAreaPhysicsHulls hulls;
    const auto hull_stats = build_nwn_area_physics_hulls(geom, surface_walkable, nullptr, {}, hulls);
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
}

} // namespace
