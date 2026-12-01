#include <gtest/gtest.h>

#include <nw/kernel/Kernel.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaSpatialIndex.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_world.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace {
using namespace nw::server;

nw::ObjectHandle make_handle(uint32_t id, nw::ObjectType type, uint16_t version = 1) noexcept
{
    nw::ObjectHandle handle{};
    handle.id = static_cast<nw::ObjectID>(id);
    handle.type = type;
    handle.version = version;
    return handle;
}

nw::Location make_location(nw::ObjectID area, glm::vec3 pos) noexcept
{
    nw::Location loc;
    loc.area = area;
    loc.position = pos;
    loc.orientation = {1.0f, 0.0f, 0.0f};
    return loc;
}

nw::nav::NavAreaBuildSource make_tiled_floor(uint32_t width, uint32_t height)
{
    nw::nav::NavAreaBuildSource source;
    source.surface_walkable = {0u, 1u, 0u};
    source.width = width;
    source.height = height;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t vertex = static_cast<uint32_t>(source.surface_vertices.size());
            const float min_x = static_cast<float>(x) * 10.0f;
            const float min_y = static_cast<float>(y) * 10.0f;
            source.surface_vertices.insert(source.surface_vertices.end(), {
                                                                              {min_x, min_y, 0.0f},
                                                                              {min_x + 10.0f, min_y, 0.0f},
                                                                              {min_x, min_y + 10.0f, 0.0f},
                                                                              {min_x + 10.0f, min_y + 10.0f, 0.0f},
                                                                          });
            source.surface_indices.insert(source.surface_indices.end(), {
                                                                            vertex,
                                                                            vertex + 2,
                                                                            vertex + 1,
                                                                            vertex + 1,
                                                                            vertex + 2,
                                                                            vertex + 3,
                                                                        });
            source.surface_ids.insert(source.surface_ids.end(), {1u, 1u});
        }
    }
    return source;
}

void append_vertical_wall(nw::nav::NavAreaBuildSource& source, float x,
    float min_y, float max_y, uint32_t obstacle_state)
{
    const uint32_t vertex = static_cast<uint32_t>(source.obstacle_vertices.size());
    source.obstacle_vertices.insert(source.obstacle_vertices.end(), {
                                                                        {x, min_y, 0.0f},
                                                                        {x, max_y, 0.0f},
                                                                        {x, min_y, 2.0f},
                                                                        {x, max_y, 2.0f},
                                                                    });
    source.obstacle_indices.insert(source.obstacle_indices.end(), {
                                                                      vertex,
                                                                      vertex + 1,
                                                                      vertex + 2,
                                                                      vertex + 2,
                                                                      vertex + 1,
                                                                      vertex + 3,
                                                                  });
    source.obstacle_surface_ids.insert(source.obstacle_surface_ids.end(), 2, 2u);
    source.obstacle_owner.insert(source.obstacle_owner.end(), 2, obstacle_state);
    source.obstacle_state_count = std::max(source.obstacle_state_count, obstacle_state + 1u);
}

struct TwoRoomNavFixture {
    nw::nav::NavAreaBuildSource source;
    nw::Vector<uint8_t> obstacle_active;
    std::array<AreaNavDoorSpec, 1> doors;
};

// 3x2 tiles (30m x 20m) split by a wall at x=15 with a 4m doorway at y in [8, 12].
// Obstacle state 0 = permanent wall segments, obstacle state 1 = closed door panel.
TwoRoomNavFixture make_two_room_fixture()
{
    TwoRoomNavFixture f;
    f.source = make_tiled_floor(3, 2);
    append_vertical_wall(f.source, 15.0f, 0.0f, 8.0f, 0u);
    append_vertical_wall(f.source, 15.0f, 12.0f, 20.0f, 0u);
    append_vertical_wall(f.source, 15.0f, 8.0f, 12.0f, 1u);
    f.source.door_links = {
        nw::nav::NavDoorLink{
            .start = {13.5f, 10.0f, 0.0f},
            .end = {16.5f, 10.0f, 0.0f},
            .radius = 0.6f,
            .door_index = 0u,
            .side = 0u,
        },
        nw::nav::NavDoorLink{
            .start = {16.5f, 10.0f, 0.0f},
            .end = {13.5f, 10.0f, 0.0f},
            .radius = 0.6f,
            .door_index = 0u,
            .side = 1u,
        },
    };
    f.obstacle_active = {1u, 1u};
    f.doors[0] = AreaNavDoorSpec{
        .door = make_handle(9001, nw::ObjectType::door),
        .position = {15.0f, 10.0f, 0.0f},
        .normal = {1.0f, 0.0f, 0.0f},
        .bounds_min = {14.6f, 8.0f, -0.5f},
        .bounds_max = {15.4f, 12.0f, 2.5f},
        .approach_positions = {glm::vec3{13.5f, 10.0f, 0.0f}, glm::vec3{16.5f, 10.0f, 0.0f}},
        .approach_valid = {1u, 1u},
        .closed_obstacle_state = 1u,
        .open1_obstacle_state = UINT32_MAX,
        .open2_obstacle_state = UINT32_MAX,
        .initial_state = nw::nav::NavDoorState::closed,
    };
    return f;
}

TEST(SimNavigation, RejectsOutOfRangeInputsAndMismatchedSpans)
{
    AreaSimState area;
    AreaNavigationState nav;
    AreaNavigationStepStats stats;
    std::vector<nw::gameplay::ActionMovementStatus> status;

    // Uninitialized nav rejects every mutating call.
    EXPECT_FALSE(step_area_navigation(area, nav, {}, {}, {}, 1.0f / 60.0f, status, stats));
    EXPECT_FALSE(register_area_nav_actors(area, nav, {}, {}));
    EXPECT_FALSE(release_area_nav_actors(area, nav, {}));
    EXPECT_FALSE(apply_area_door_toggles(area, nav, {}, {}, stats));

    // Invalid door obstacle state index rejects initialize_area_navigation without initializing nav.
    auto bad_fixture = make_two_room_fixture();
    bad_fixture.doors[0].closed_obstacle_state = 99u;
    nw::nav::NavTileBuildConfig config;
    config.erosion_cells = 1;
    EXPECT_FALSE(initialize_area_navigation(nav, std::move(bad_fixture.source),
        std::move(bad_fixture.obstacle_active), config, bad_fixture.doors, 0.35f));
    EXPECT_FALSE(nav.initialized);

    // Valid init succeeds.
    auto fixture = make_two_room_fixture();
    ASSERT_TRUE(initialize_area_navigation(nav, std::move(fixture.source),
        std::move(fixture.obstacle_active), config, fixture.doors, 0.35f));
    EXPECT_TRUE(nav.initialized);

    // Invalid dt rejected cleanly.
    const float nan_val = std::numeric_limits<float>::quiet_NaN();
    const float inf_val = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(step_area_navigation(area, nav, {}, {}, {}, 0.0f, status, stats));
    EXPECT_FALSE(step_area_navigation(area, nav, {}, {}, {}, -0.016f, status, stats));
    EXPECT_FALSE(step_area_navigation(area, nav, {}, {}, {}, nan_val, status, stats));
    EXPECT_FALSE(step_area_navigation(area, nav, {}, {}, {}, inf_val, status, stats));

    // Span length mismatch rejected cleanly.
    std::array<nw::gameplay::ActionMovement, 1> one_move{};
    EXPECT_FALSE(step_area_navigation(area, nav, one_move, {}, {}, 1.0f / 60.0f, status, stats));
}

TEST(SimNavigation, DirectMoveClampsToNavmeshAndSyncsSpatialIndex)
{
    auto& objects = nw::kernel::objects();
    auto& components = objects.components();

    auto* live_area = objects.make<nw::Area>();
    ASSERT_NE(live_area, nullptr);
    const auto area_obj_id = live_area->handle().id;

    World world;
    ASSERT_TRUE(initialize_world(world, 100, 4));
    SimWorld sim;
    ASSERT_TRUE(initialize_sim_world(sim, world, RunMode::live_game, 42ULL, 0ULL, 4));

    const SimAreaRegistration reg{live_area->handle(), nw::Resref{"direct_area"}};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(sim, std::span{&reg, 1}, std::span{&area_id, 1}, std::span{&area_status, 1}));
    auto* area = find_sim_area(sim, area_id);
    ASSERT_NE(area, nullptr);

    nw::nav::NavAreaBuildSource source = make_tiled_floor(2, 2);
    nw::nav::NavTileBuildConfig config;
    config.erosion_cells = 1;
    AreaNavigationState nav;
    ASSERT_TRUE(initialize_area_navigation(nav, std::move(source), {}, config, {}, 0.35f));

    std::array<nw::Creature*, 4> creatures{};
    std::array<SimActorSpawn, 4> spawns{};
    for (size_t i = 0; i < 4; ++i) {
        creatures[i] = objects.make<nw::Creature>();
        ASSERT_NE(creatures[i], nullptr);
        const glm::vec3 pos{2.0f + static_cast<float>(i) * 2.0f, 6.0f, 0.0f};
        components.set_location(creatures[i]->handle(), make_location(area_obj_id, pos));
        spawns[i] = SimActorSpawn{area_id, creatures[i]->handle(), pos, 0.0f};
    }

    std::array<uint32_t, 4> actor_indices{};
    std::array<Status, 4> spawn_status{};
    ASSERT_TRUE(spawn_sim_actors(sim, spawns, actor_indices, spawn_status));

    std::array<nw::nav::NavStatus, 4> reg_status{};
    ASSERT_TRUE(register_area_nav_actors(*area, nav, actor_indices, reg_status));
    for (const auto st : reg_status) {
        EXPECT_TRUE(st == nw::nav::NavStatus::ok || st == nw::nav::NavStatus::clamped);
    }

    // Drive all 4 actors forward (+X) for 300 ticks (5 seconds at 4 m/s = 20 m, hitting the x=20 boundary).
    std::array<AreaDirectMoveInput, 4> direct{};
    for (size_t i = 0; i < 4; ++i) {
        direct[i] = AreaDirectMoveInput{
            .actor_index = actor_indices[i],
            .move_axis = {0.0f, 1.0f},
            .turn_axis = 0.0f,
            .walk_rate = 4.0f,
        };
    }

    std::array<nw::gameplay::ActionMovementStatus, 4> out_status{};
    AreaNavigationStepStats stats{};
    for (int tick = 0; tick < 300; ++tick) {
        ASSERT_TRUE(step_area_navigation(*area, nav, {}, direct, {}, 1.0f / 60.0f, out_status, stats));
    }

    // Every actor moved near the far edge and stayed strictly clamped within the walkable area.
    for (size_t i = 0; i < 4; ++i) {
        const glm::vec3 pos = area->poses[actor_indices[i]].position;
        EXPECT_GT(pos.x, 15.0f);
        EXPECT_LT(pos.x, 20.01f);
        const auto* spatial = components.find_spatial(creatures[i]->handle());
        ASSERT_NE(spatial, nullptr);
        EXPECT_NEAR(spatial->position.x, pos.x, 1e-4f);
        EXPECT_NEAR(spatial->position.y, pos.y, 1e-4f);
    }

    // Step slightly back from the eroded outer boundary so interior polygon admission
    // (validate_nav_positions) verifies every actor remained on the mesh with zero escape.
    for (auto& input : direct) {
        input.move_axis = {0.0f, -1.0f};
    }
    for (int tick = 0; tick < 10; ++tick) {
        ASSERT_TRUE(step_area_navigation(*area, nav, {}, direct, {}, 1.0f / 60.0f, out_status, stats));
    }

    std::array<glm::vec3, 4> final_positions{};
    for (size_t i = 0; i < 4; ++i) {
        final_positions[i] = area->poses[actor_indices[i]].position;
    }

    std::array<nw::nav::NavStatus, 4> admitted{};
    EXPECT_EQ(nw::nav::validate_nav_positions(nav.nav_world, final_positions, admitted).output_count, 4u);

    // Reindex spatial index and verify all 4 actors are found near the east boundary.
    EXPECT_GE(nw::reindex_area_spatials(components, std::span{&area_obj_id, 1}), 1u);
    std::vector<nw::ObjectHandle> matched;
    ASSERT_TRUE(nw::query_spatial_radius(components.spatial_index(),
        nw::SpatialRadiusQuery{
            .area = area_obj_id,
            .center = {19.0f, 6.0f, 0.0f},
            .radius = 5.0f,
            .type_mask = nw::spatial_type_mask_creatures,
        },
        matched));
    EXPECT_EQ(matched.size(), 4u);

    ASSERT_TRUE(release_area_nav_actors(*area, nav, actor_indices));
    for (auto* c : creatures) {
        objects.destroy(c->handle());
    }
    objects.destroy(live_area->handle());
}

TEST(SimNavigation, SixtyFourActorsPathfindOpenCrossDoorAndRepathOnToggle)
{
    constexpr size_t actor_count = 64;
    constexpr float dt = 1.0f / 60.0f;

    auto& objects = nw::kernel::objects();
    auto& components = objects.components();

    auto* live_area = objects.make<nw::Area>();
    ASSERT_NE(live_area, nullptr);
    const auto area_obj_id = live_area->handle().id;

    World world;
    ASSERT_TRUE(initialize_world(world, 200, 4));
    SimWorld sim;
    ASSERT_TRUE(initialize_sim_world(sim, world, RunMode::live_game, 1337ULL, 0ULL, 4));

    const SimAreaRegistration reg{live_area->handle(), nw::Resref{"two_room_64"}};
    AreaInstanceId area_id{};
    Status area_status{};
    ASSERT_TRUE(register_sim_areas(sim, std::span{&reg, 1}, std::span{&area_id, 1}, std::span{&area_status, 1}));
    auto* area = find_sim_area(sim, area_id);
    ASSERT_NE(area, nullptr);

    auto fixture = make_two_room_fixture();
    nw::nav::NavTileBuildConfig config;
    config.erosion_cells = 1;
    AreaNavigationState nav;
    nw::nav::NavTiledWorldBuildStats build_stats;
    ASSERT_TRUE(initialize_area_navigation(nav, std::move(fixture.source),
        std::move(fixture.obstacle_active), config, fixture.doors, 0.35f, &build_stats));
    ASSERT_EQ(build_stats.enabled_door_link_count, 2u);

    // Exercise bounded per-tick pathfinding budget (64 actors / 16 per tick = 4 ticks to drain).
    nav.max_paths_per_tick = 16;

    std::vector<nw::Creature*> creatures(actor_count, nullptr);
    std::vector<SimActorSpawn> spawns(actor_count);
    std::vector<glm::vec3> west_positions(actor_count);
    std::vector<glm::vec3> east_destinations(actor_count);

    for (size_t i = 0; i < actor_count; ++i) {
        creatures[i] = objects.make<nw::Creature>();
        ASSERT_NE(creatures[i], nullptr);

        const size_t col = i % 8u;
        const size_t row = i / 8u;
        const glm::vec3 start{3.0f + static_cast<float>(col) * 1.1f,
            3.0f + static_cast<float>(row) * 2.0f, 0.0f};
        const glm::vec3 dest{19.0f + static_cast<float>(col) * 1.1f,
            3.0f + static_cast<float>(row) * 2.0f, 0.0f};
        west_positions[i] = start;
        east_destinations[i] = dest;

        components.set_location(creatures[i]->handle(), make_location(area_obj_id, start));
        spawns[i] = SimActorSpawn{area_id, creatures[i]->handle(), start, 0.0f};
    }

    std::vector<uint32_t> actor_indices(actor_count, sim_invalid_slot);
    std::vector<Status> spawn_status(actor_count, Status::invalid_input);
    ASSERT_TRUE(spawn_sim_actors(sim, spawns, actor_indices, spawn_status));
    for (const auto st : spawn_status) {
        ASSERT_EQ(st, Status::ok);
    }

    std::vector<nw::nav::NavStatus> reg_status(actor_count, nw::nav::NavStatus::rejected);
    ASSERT_TRUE(register_area_nav_actors(*area, nav, actor_indices, reg_status));
    for (const auto st : reg_status) {
        ASSERT_TRUE(st == nw::nav::NavStatus::ok || st == nw::nav::NavStatus::clamped);
    }

    // Phase 1: Command all 64 actors from west room across the CLOSED door to the east room.
    std::vector<nw::gameplay::ActionMovement> moves(actor_count);
    for (size_t i = 0; i < actor_count; ++i) {
        moves[i] = nw::gameplay::ActionMovement{
            .destination = east_destinations[i],
            .kind = nw::gameplay::ActionMovementKind::move_to,
        };
    }

    std::vector<nw::gameplay::ActionMovementStatus> out_status(actor_count);
    size_t total_doors_opened = 0;
    size_t total_door_crossings = 0;
    size_t total_rebuilt_tiles = 0;
    bool all_arrived_east = false;

    for (int tick = 0; tick < 600; ++tick) {
        AreaNavigationStepStats stats{};
        const std::span<const nw::gameplay::ActionMovement> tick_moves
            = (tick == 0) ? std::span<const nw::gameplay::ActionMovement>{moves}
                          : std::span<const nw::gameplay::ActionMovement>{};
        ASSERT_TRUE(step_area_navigation(*area, nav, tick_moves, {}, {}, dt, out_status, stats));
        EXPECT_LE(stats.path_requests_run, nav.max_paths_per_tick);
        if (tick == 0) {
            EXPECT_EQ(stats.path_requests_run, 16u);
            EXPECT_EQ(stats.deferred_path_count, 48u);
        }
        total_doors_opened += stats.doors_opened;
        total_door_crossings += stats.door_crossings;
        total_rebuilt_tiles += stats.rebuilt_tile_count;

        size_t arrived = 0;
        for (const auto s : out_status) {
            if (s == nw::gameplay::ActionMovementStatus::arrived) {
                ++arrived;
            }
        }
        if (arrived == actor_count) {
            all_arrived_east = true;
            break;
        }
    }

    EXPECT_TRUE(all_arrived_east);
    EXPECT_GE(total_doors_opened, 1u);
    EXPECT_GE(total_door_crossings, 1u);
    EXPECT_GE(total_rebuilt_tiles, 1u);
    EXPECT_NE(nav.doors[0].state, nw::nav::NavDoorState::closed);

    // Zero off-mesh escapes: every actor is on-mesh and in the east room.
    std::vector<glm::vec3> positions(actor_count);
    for (size_t i = 0; i < actor_count; ++i) {
        positions[i] = area->poses[i].position;
        EXPECT_GT(positions[i].x, 16.0f) << "actor " << i << " did not cross to east room";
    }
    std::vector<nw::nav::NavStatus> admitted(actor_count, nw::nav::NavStatus::off_mesh);
    EXPECT_EQ(nw::nav::validate_nav_positions(nav.nav_world, positions, admitted).output_count, actor_count);

    // Spatial index stays synced with live positions in the east room.
    EXPECT_GE(nw::reindex_area_spatials(components, std::span{&area_obj_id, 1}), 1u);
    std::vector<nw::ObjectHandle> east_spatial;
    ASSERT_TRUE(nw::query_spatial_radius(components.spatial_index(),
        nw::SpatialRadiusQuery{
            .area = area_obj_id,
            .center = {23.0f, 10.0f, 0.0f},
            .radius = 12.0f,
            .type_mask = nw::spatial_type_mask_creatures,
        },
        east_spatial));
    EXPECT_EQ(east_spatial.size(), actor_count);

    // Phase 2: Door-close overlap guard (temporarily place actor 0 pose inside doorway bounds).
    {
        const glm::vec3 saved_pose = area->poses[0].position;
        area->poses[0].position = {15.0f, 10.0f, 0.0f};
        const std::array<AreaDoorToggleRequest, 1> close_req{{
            AreaDoorToggleRequest{.door_index = 0u, .target_state = nw::nav::NavDoorState::closed, .side = 0u},
        }};
        std::array<Status, 1> toggle_results{};
        AreaNavigationStepStats close_stats{};
        ASSERT_TRUE(apply_area_door_toggles(*area, nav, close_req, toggle_results, close_stats));
        EXPECT_EQ(toggle_results[0], Status::rejected);
        EXPECT_EQ(close_stats.door_close_blocked, 1u);
        EXPECT_NE(nav.doors[0].state, nw::nav::NavDoorState::closed);
        area->poses[0].position = saved_pose;
    }

    // Phase 3: Command all 64 actors back to the west room while the door is OPEN,
    // let them plan corridors through the open doorway for 5 ticks, then slam the door
    // CLOSED mid-walk and verify tile rebuild + route invalidation + repathing + reopening!
    for (size_t i = 0; i < actor_count; ++i) {
        moves[i] = nw::gameplay::ActionMovement{
            .destination = west_positions[i],
            .kind = nw::gameplay::ActionMovementKind::move_to,
        };
    }

    for (int tick = 0; tick < 5; ++tick) {
        AreaNavigationStepStats stats{};
        const std::span<const nw::gameplay::ActionMovement> tick_moves
            = (tick == 0) ? std::span<const nw::gameplay::ActionMovement>{moves}
                          : std::span<const nw::gameplay::ActionMovement>{};
        ASSERT_TRUE(step_area_navigation(*area, nav, tick_moves, {}, {}, dt, out_status, stats));
    }

    // Slam door closed mid-walk (all actors are still well east of x=15.4 after 5 ticks = 0.33 m).
    {
        const std::array<AreaDoorToggleRequest, 1> close_req{{
            AreaDoorToggleRequest{.door_index = 0u, .target_state = nw::nav::NavDoorState::closed, .side = 0u},
        }};
        AreaNavigationStepStats close_stats{};
        ASSERT_TRUE(step_area_navigation(*area, nav, {}, {}, close_req, dt, out_status, close_stats));
        EXPECT_EQ(close_stats.doors_closed, 1u);
        EXPECT_GE(close_stats.rebuilt_tile_count, 1u);
        EXPECT_GT(close_stats.invalidated_routes, 0u);
        EXPECT_EQ(nav.doors[0].state, nw::nav::NavDoorState::closed);
    }

    // Continue ticking: invalidated actors repath through the closed door link, reopen it, and arrive west.
    size_t return_doors_opened = 0;
    size_t return_crossings = 0;
    bool all_arrived_west = false;
    for (int tick = 0; tick < 600; ++tick) {
        AreaNavigationStepStats stats{};
        ASSERT_TRUE(step_area_navigation(*area, nav, {}, {}, {}, dt, out_status, stats));
        EXPECT_LE(stats.path_requests_run, nav.max_paths_per_tick);
        return_doors_opened += stats.doors_opened;
        return_crossings += stats.door_crossings;

        size_t arrived = 0;
        for (const auto s : out_status) {
            if (s == nw::gameplay::ActionMovementStatus::arrived) {
                ++arrived;
            }
        }
        if (arrived == actor_count) {
            all_arrived_west = true;
            break;
        }
    }

    EXPECT_TRUE(all_arrived_west);
    EXPECT_GE(return_doors_opened, 1u);
    EXPECT_GE(return_crossings, 1u);

    for (size_t i = 0; i < actor_count; ++i) {
        positions[i] = area->poses[i].position;
        EXPECT_LT(positions[i].x, 14.0f) << "actor " << i << " did not return to west room";
    }
    EXPECT_EQ(nw::nav::validate_nav_positions(nav.nav_world, positions, admitted).output_count, actor_count);

    ASSERT_TRUE(release_area_nav_actors(*area, nav, actor_indices));
    for (auto* c : creatures) {
        objects.destroy(c->handle());
    }
    objects.destroy(live_area->handle());
}

} // namespace
