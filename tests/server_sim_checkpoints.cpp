#include <gtest/gtest.h>

#include <nw/formats/Journal.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaSpatialIndex.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/rules/Dice.hpp>
#include <nw/server/sim_checkpoints.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/util/platform.hpp>

#ifdef ROLLNW_TEST_SERVER_EXECUTABLE
#include "project.hpp"
#include <nlohmann/json.hpp>
#include <nw/server/network_gns.hpp>
#include <nw/server/protocol.hpp>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {
using namespace nw::server;

struct ScopedTmpDir {
    std::filesystem::path path;
    ScopedTmpDir()
        : path(std::filesystem::canonical(nw::create_unique_tmp_path()))
    {
    }
    ~ScopedTmpDir()
    {
        std::error_code ec;
        std::filesystem::permissions(path, std::filesystem::perms::owner_all,
            std::filesystem::perm_options::add, ec);
        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                 path, std::filesystem::directory_options::skip_permission_denied, ec)) {
            std::error_code pec;
            std::filesystem::permissions(entry.path(), std::filesystem::perms::owner_all,
                std::filesystem::perm_options::add, pec);
        }
        std::filesystem::remove_all(path, ec);
    }
};

nw::ObjectHandle make_handle(uint32_t id, nw::ObjectType type, uint16_t version = 1) noexcept
{
    nw::ObjectHandle h{};
    h.id = static_cast<nw::ObjectID>(id);
    h.type = type;
    h.version = version;
    return h;
}

nw::nav::NavAreaBuildSource make_tiled_floor(uint32_t width, uint32_t height)
{
    nw::nav::NavAreaBuildSource source;
    source.surface_walkable = {0u, 1u, 0u};
    source.width = width;
    source.height = height;
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t v = static_cast<uint32_t>(source.surface_vertices.size());
            const float mx = static_cast<float>(x) * 10.0f;
            const float my = static_cast<float>(y) * 10.0f;
            source.surface_vertices.insert(source.surface_vertices.end(), {
                                                                              {mx, my, 0.0f},
                                                                              {mx + 10.0f, my, 0.0f},
                                                                              {mx, my + 10.0f, 0.0f},
                                                                              {mx + 10.0f, my + 10.0f, 0.0f},
                                                                          });
            source.surface_indices.insert(source.surface_indices.end(), {
                                                                            v,
                                                                            v + 2,
                                                                            v + 1,
                                                                            v + 1,
                                                                            v + 2,
                                                                            v + 3,
                                                                        });
            source.surface_ids.insert(source.surface_ids.end(), {1u, 1u});
        }
    }
    return source;
}

void append_vertical_wall(nw::nav::NavAreaBuildSource& source, float x,
    float min_y, float max_y, uint32_t obstacle_state)
{
    const uint32_t v = static_cast<uint32_t>(source.obstacle_vertices.size());
    source.obstacle_vertices.insert(source.obstacle_vertices.end(), {
                                                                        {x, min_y, 0.0f},
                                                                        {x, max_y, 0.0f},
                                                                        {x, min_y, 2.0f},
                                                                        {x, max_y, 2.0f},
                                                                    });
    source.obstacle_indices.insert(source.obstacle_indices.end(), {
                                                                      v,
                                                                      v + 1,
                                                                      v + 2,
                                                                      v + 2,
                                                                      v + 1,
                                                                      v + 3,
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

LiveCheckpointSnapshot make_sample_snapshot()
{
    LiveCheckpointSnapshot snap;
    snap.seed = 0x123456789abcdef0ULL;
    snap.current_tick = 1842;
    snap.ticks_per_second = 60;
    snap.world_rng_state = nw::DiceRng::from_seed(snap.seed).state_words();

    LiveCheckpointAreaRow area;
    area.template_resref = "tavern_01";
    area.occurrence = 0;
    area.area_rng_state = nw::DiceRng::from_seed(snap.seed ^ 0x55AAULL).state_words();
    area.doors = {
        LiveCheckpointDoorRow{.door_index = 0, .state = nw::nav::NavDoorState::open1, .side = 1},
        LiveCheckpointDoorRow{.door_index = 1, .state = nw::nav::NavDoorState::closed, .side = 0},
    };
    area.actors = {
        LiveCheckpointActorRow{
            .authored_slot = 0,
            .resref = "nw_barkeep",
            .tag = "TAG_BARKEEP",
            .position = {12.5f, 7.25f, 0.0f},
            .yaw = 1.5f,
            .pose_flags = pose_flag_grounded,
            .has_vitals = true,
            .hp_current = 27,
            .hp_max = 35,
            .locals = {
                LiveCheckpointLocalVar{.name = "gold_owed", .type = LiveCheckpointLocalType::integer, .integer = 42},
                LiveCheckpointLocalVar{.name = "mood", .type = LiveCheckpointLocalType::floating, .floating = 0.75f},
                LiveCheckpointLocalVar{.name = "mood", .type = LiveCheckpointLocalType::string, .string = "friendly"},
            },
        },
        LiveCheckpointActorRow{
            .authored_slot = 1,
            .resref = "nw_goblin01",
            .tag = "TAG_GOBLIN",
            .position = {4.0f, 3.0f, 0.0f},
            .yaw = -0.5f,
            .pose_flags = pose_flag_dead | pose_flag_grounded,
            .has_vitals = true,
            .hp_current = 0,
            .hp_max = 12,
        },
    };
    snap.areas.push_back(std::move(area));

    snap.journal_rows = {
        LiveCheckpointJournalRow{
            .area_template_resref = "tavern_01",
            .area_occurrence = 0,
            .actor_slot = 0,
            .actor_resref = "nw_barkeep",
            .actor_tag = "TAG_BARKEEP",
            .quest_tag = "q_rats_cellar",
            .entry_id = 20,
            .xp_awarded = 250,
            .updated_tick = 1800,
            .completed = true,
        },
    };
    return snap;
}

TEST(SimCheckpoints, RnlcV1CodecRoundTripAndAtomicRejection)
{
    const std::array<LiveCheckpointSnapshot, 2> batch{
        make_sample_snapshot(),
        LiveCheckpointSnapshot{
            .seed = 77,
            .current_tick = 0,
            .ticks_per_second = 60,
            .world_rng_state = nw::DiceRng::from_seed(77).state_words(),
        },
    };

    std::array<std::string, 2> encoded;
    std::string error;
    ASSERT_TRUE(encode_live_checkpoints(batch, encoded, error)) << error;
    EXPECT_EQ(encoded[0].substr(0, 4), "RNLC");
    EXPECT_EQ(encoded[0][4], 1);

    const std::array<std::string_view, 2> views{encoded[0], encoded[1]};
    std::array<LiveCheckpointSnapshot, 2> decoded;
    ASSERT_TRUE(decode_live_checkpoints(views, decoded, error)) << error;
    EXPECT_EQ(decoded[0], batch[0]);
    EXPECT_EQ(decoded[1], batch[1]);

    // Mismatched batch sizes reject without mutating output.
    std::string untouched = "keep_me";
    EXPECT_FALSE(encode_live_checkpoints(batch, std::span{&untouched, 1}, error));
    EXPECT_EQ(untouched, "keep_me");

    LiveCheckpointSnapshot sentinel;
    sentinel.seed = 99999;
    auto check_decode_reject = [&](std::string_view bad, const char* label) {
        SCOPED_TRACE(label);
        LiveCheckpointSnapshot out = sentinel;
        std::string err;
        EXPECT_FALSE(decode_live_checkpoints(std::span{&bad, 1}, std::span{&out, 1}, err));
        EXPECT_FALSE(err.empty());
        EXPECT_EQ(out.seed, 99999u);
    };

    // Bad magic.
    {
        std::string bad = encoded[0];
        bad[0] = 'X';
        check_decode_reject(bad, "bad_magic");
    }
    // Bad version.
    {
        std::string bad = encoded[0];
        bad[4] = live_checkpoint_format_version + 1;
        check_decode_reject(bad, "bad_version");
    }
    // Non-zero header flags.
    {
        std::string bad = encoded[0];
        bad[6] = 1;
        check_decode_reject(bad, "nonzero_flags");
    }
    // Corrupted payload bit (checksum failure).
    {
        std::string bad = encoded[0];
        bad.back() ^= 0x01;
        check_decode_reject(bad, "corrupted_payload_bit");
    }
    // Corrupted checksum field.
    {
        std::string bad = encoded[0];
        bad[12] = static_cast<char>(static_cast<uint8_t>(bad[12]) ^ 0x80u);
        check_decode_reject(bad, "corrupted_checksum");
    }
    // Truncated payload.
    {
        std::string bad = encoded[0].substr(0, encoded[0].size() - 1);
        check_decode_reject(bad, "truncated_payload");
    }
    // Truncated header.
    {
        check_decode_reject(std::string_view{encoded[0]}.substr(0, 10), "truncated_header");
    }
    // Trailing extra byte.
    {
        std::string bad = encoded[0];
        bad.push_back('\x00');
        check_decode_reject(bad, "trailing_byte");
    }

    // Encode rejects oversized counts, all-zero RNG, bad TPS, non-finite floats, invalid door states.
    auto check_encode_reject = [&](const LiveCheckpointSnapshot& bad_snap, const char* label) {
        SCOPED_TRACE(label);
        std::string out = "untouched";
        std::string err;
        EXPECT_FALSE(encode_live_checkpoints(std::span{&bad_snap, 1}, std::span{&out, 1}, err));
        EXPECT_FALSE(err.empty());
        EXPECT_EQ(out, "untouched");
    };

    {
        auto bad = batch[0];
        bad.world_rng_state = {0, 0, 0, 0};
        check_encode_reject(bad, "all_zero_world_rng");
    }
    {
        auto bad = batch[0];
        bad.ticks_per_second = 0;
        check_encode_reject(bad, "zero_tps");
    }
    {
        auto bad = batch[0];
        bad.areas.resize(live_checkpoint_max_areas + 1);
        check_encode_reject(bad, "oversized_areas");
    }
    {
        auto bad = batch[0];
        bad.areas[0].actors[0].position.x = std::numeric_limits<float>::quiet_NaN();
        check_encode_reject(bad, "nan_position");
    }
    {
        auto bad = batch[0];
        bad.areas[0].actors[0].scale.y = 0.0f;
        check_encode_reject(bad, "zero_scale");
    }
    {
        auto bad = batch[0];
        bad.areas[0].actors[0].locals[1].floating = std::numeric_limits<float>::infinity();
        check_encode_reject(bad, "inf_local_float");
    }
    {
        auto bad = batch[0];
        bad.areas[0].doors[0].side = 2;
        check_encode_reject(bad, "invalid_door_side");
    }
}

TEST(SimCheckpoints, FullSimRuntimeCaptureAsyncWriteAndRestore)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    ScopedTmpDir tmp;
    const std::filesystem::path ckpt_path = tmp.path / "live_checkpoint.rnlc";

    auto make_journal_catalog = []() {
        nw::Journal j;
        nw::JournalCategory cat;
        cat.tag = "q_main_gate";
        cat.xp = 500;
        nw::JournalEntry e10;
        e10.id = 10;
        e10.end = 0;
        nw::JournalEntry e20;
        e20.id = 20;
        e20.end = 1;
        cat.entries = {e10, e20};
        j.categories.push_back(std::move(cat));
        return j;
    };

    // Build source runtime A with nav + door + 2 authored actors + journal catalog.
    World world_a;
    ASSERT_TRUE(initialize_world(world_a, 1001, 4));
    SimRuntime sim_a;
    ASSERT_TRUE(initialize_sim_runtime(sim_a, world_a, RunMode::live_game, 0xCAFEBABE1234ULL, 0));
    nw::gameplay::set_journal_catalog(sim_a.journal, make_journal_catalog());

    auto& objects = nw::kernel::objects();
    auto& components = objects.components();

    auto* area_a_obj = objects.make<nw::Area>();
    ASSERT_NE(area_a_obj, nullptr);
    area_a_obj->resref = nw::Resref{"arena_gate"};

    const SimAreaRegistration area_reg_a{.area_handle = area_a_obj->handle(), .template_resref = area_a_obj->resref};
    AreaInstanceId area_id_a{};
    Status reg_status_a{};
    ASSERT_TRUE(register_sim_areas(sim_a.world, std::span{&area_reg_a, 1}, std::span{&area_id_a, 1}, std::span{&reg_status_a, 1}));
    ASSERT_EQ(reg_status_a, Status::ok);

    {
        auto nav_fix = make_two_room_fixture();
        nw::nav::NavTileBuildConfig cfg{};
        cfg.erosion_cells = 1;
        ASSERT_TRUE(initialize_area_navigation(sim_a.area_nav[area_id_a.slot],
            std::move(nav_fix.source), std::move(nav_fix.obstacle_active),
            cfg, nav_fix.doors, 0.35f));
    }

    auto* hero_a = objects.make<nw::Creature>();
    auto* guard_a = objects.make<nw::Creature>();
    ASSERT_NE(hero_a, nullptr);
    ASSERT_NE(guard_a, nullptr);
    components.get_or_create_visual(hero_a->handle())->appearance = 6;
    hero_a->resref = nw::Resref{"hero_bp"};
    hero_a->tag = nw::kernel::strings().intern("TAG_HERO");
    guard_a->resref = nw::Resref{"guard_bp"};
    guard_a->tag = nw::kernel::strings().intern("TAG_GUARD");

    const std::array<SimActorSpawn, 2> spawns_a{
        SimActorSpawn{.area = area_id_a, .actor = hero_a->handle(), .position = {5.0f, 10.0f, 0.0f}, .yaw = 0.0f},
        SimActorSpawn{.area = area_id_a, .actor = guard_a->handle(), .position = {20.0f, 10.0f, 0.0f}, .yaw = 0.0f},
    };
    std::array<uint32_t, 2> actor_idx_a{};
    std::array<Status, 2> spawn_st_a{};
    ASSERT_TRUE(spawn_sim_actors(sim_a.world, spawns_a, actor_idx_a, spawn_st_a));
    ASSERT_EQ(spawn_st_a[0], Status::ok);
    ASSERT_EQ(spawn_st_a[1], Status::ok);
    std::array<nw::nav::NavStatus, 2> nav_reg_a{};
    ASSERT_TRUE(register_area_nav_actors(sim_a.world.areas[area_id_a.slot], sim_a.area_nav[area_id_a.slot],
        actor_idx_a, nav_reg_a));

    // Mutate live world state: advance ticks, advance PRNGs, open door, move actors,
    // mutate vitals/dead flag, set scalar locals, and update journal rows.
    sim_a.world.clock.current_tick = 420;
    for (int i = 0; i < 17; ++i) {
        (void)nw::roll_dice(sim_a.world.world_rng, nw::DiceRoll{1, 20, 0});
    }
    for (int i = 0; i < 9; ++i) {
        (void)nw::roll_dice(sim_a.world.areas[area_id_a.slot].rng, nw::DiceRoll{2, 6, 1});
    }

    const AreaDoorToggleRequest open_req{
        .door_index = 0,
        .target_state = nw::nav::NavDoorState::open1,
        .side = 1,
    };
    Status door_st{};
    AreaNavigationStepStats door_stats{};
    ASSERT_TRUE(apply_area_door_toggles(sim_a.world.areas[area_id_a.slot],
        sim_a.area_nav[area_id_a.slot], std::span{&open_req, 1}, std::span{&door_st, 1}, door_stats));
    ASSERT_EQ(door_st, Status::ok);

    sim_a.world.areas[area_id_a.slot].poses[0].position = {11.0f, 9.0f, 0.0f};
    sim_a.world.areas[area_id_a.slot].poses[0].yaw = 1.25f;
    const glm::vec3 saved_scale{1.25f, 1.5f, 0.75f};
    ASSERT_TRUE(components.set_scale(hero_a->handle(), saved_scale));
    components.set_vitals(hero_a->handle(), 31, 45);
    auto* hero_locals = components.get_or_create_locals(hero_a->handle());
    ASSERT_NE(hero_locals, nullptr);
    hero_locals->set_int("kills", 7);
    hero_locals->set_float("reputation", 3.5f);
    hero_locals->set_string("title", "Gatekeeper");

    sim_a.world.areas[area_id_a.slot].poses[1].position = {22.0f, 11.0f, 0.0f};
    sim_a.world.areas[area_id_a.slot].poses[1].yaw = -0.75f;
    sim_a.world.areas[area_id_a.slot].poses[1].flags |= pose_flag_dead;
    components.set_vitals(guard_a->handle(), 0, 28);

    const nw::gameplay::JournalUpdateRequest jreq{
        .actor = hero_a->handle(),
        .quest_tag = "q_main_gate",
        .entry_id = 20,
    };
    nw::gameplay::JournalUpdateResult jres{};
    ASSERT_TRUE(nw::gameplay::update_journal_entries(sim_a.journal, std::span{&jreq, 1}, 415, std::span{&jres, 1}));
    ASSERT_EQ(jres.status, nw::gameplay::JournalStatus::ok);
    ASSERT_TRUE(jres.completed);
    ASSERT_EQ(jres.xp_awarded, 500u);

    const std::array objectives{
        nw::gameplay::JournalObjectiveUpdate{hero_a->handle(), "q_main_gate", {.name = "Reach the bridge", .target = 1}},
        nw::gameplay::JournalObjectiveUpdate{hero_a->handle(), "q_main_gate", {.name = "Escort villagers", .scope = nw::gameplay::JournalScope::party, .party = 1, .progress = 2, .target = 3}},
        nw::gameplay::JournalObjectiveUpdate{hero_a->handle(), "q_main_gate", {.name = "Hold the gate", .scope = nw::gameplay::JournalScope::world, .outcome = nw::gameplay::JournalOutcome::failed, .target = 1, .optional = true}}};
    std::array<nw::gameplay::JournalStatus, 3> results{};
    ASSERT_TRUE(nw::gameplay::update_journal_objectives(sim_a.journal, objectives, 416, results));
    for (auto result : results) {
        ASSERT_EQ(result, nw::gameplay::JournalStatus::ok);
    }

    // Verify scheduler strictly disables in preview_game mode.
    {
        World preview_world;
        ASSERT_TRUE(initialize_world(preview_world, 2002, 2));
        SimRuntime preview_sim;
        ASSERT_TRUE(initialize_sim_runtime(preview_sim, preview_world, RunMode::preview_game, 99, 0));
        LiveCheckpointWriter preview_writer;
        ASSERT_TRUE(start_live_checkpoint_writer(preview_writer));
        LiveCheckpointScheduler preview_sched;
        configure_live_checkpoint_scheduler(preview_sched, tmp.path / "never_created.rnlc", 1, 0);
        request_live_checkpoint(preview_sched);
        std::string preview_diag;
        EXPECT_EQ(tick_live_checkpoint_scheduler(preview_sched, preview_sim, preview_writer, preview_diag),
            LiveCheckpointTickStatus::disabled);
        stop_live_checkpoint_writer(preview_writer);
        EXPECT_FALSE(std::filesystem::exists(tmp.path / "never_created.rnlc"));
    }

    // Drive async writer via LiveCheckpointScheduler on sim_a.
    LiveCheckpointWriter writer;
    ASSERT_TRUE(start_live_checkpoint_writer(writer));
    LiveCheckpointScheduler sched;
    configure_live_checkpoint_scheduler(sched, ckpt_path, 60, 360);
    mark_live_checkpoint_dirty(sched);
    std::string sched_diag;
    EXPECT_EQ(tick_live_checkpoint_scheduler(sched, sim_a, writer, sched_diag),
        LiveCheckpointTickStatus::submitted)
        << sched_diag;

    // Wait for background writer completion.
    LiveCheckpointWriterStats wstats{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        poll_live_checkpoint_writer(writer, wstats);
        if (wstats.completed_count >= 1 || wstats.failed_count >= 1) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    stop_live_checkpoint_writer(writer);
    ASSERT_EQ(wstats.failed_count, 0u) << wstats.last_error;
    ASSERT_EQ(wstats.completed_count, 1u);
    EXPECT_EQ(wstats.last_completed_tick, 420u);
    EXPECT_GT(wstats.last_bytes_written, 20u);
    ASSERT_TRUE(std::filesystem::exists(ckpt_path));

    // Record next 8 PRNG draws from sim_a AFTER checkpoint cut!
    std::array<int, 8> expected_world_rolls{};
    std::array<int, 8> expected_area_rolls{};
    for (size_t i = 0; i < 8; ++i) {
        expected_world_rolls[i] = nw::roll_dice(sim_a.world.world_rng, nw::DiceRoll{1, 100, 0});
        expected_area_rolls[i] = nw::roll_dice(sim_a.world.areas[area_id_a.slot].rng, nw::DiceRoll{3, 8, 2});
    }

    // Construct fresh SimRuntime B with fresh objects, different seed, closed door, default positions/HP.
    World world_b;
    ASSERT_TRUE(initialize_world(world_b, 3003, 4));
    SimRuntime sim_b;
    ASSERT_TRUE(initialize_sim_runtime(sim_b, world_b, RunMode::live_game, 0x9999ULL, 0));
    nw::gameplay::set_journal_catalog(sim_b.journal, make_journal_catalog());

    auto* area_b_obj = objects.make<nw::Area>();
    ASSERT_NE(area_b_obj, nullptr);
    area_b_obj->resref = nw::Resref{"arena_gate"};
    const SimAreaRegistration area_reg_b{.area_handle = area_b_obj->handle(), .template_resref = area_b_obj->resref};
    AreaInstanceId area_id_b{};
    Status reg_status_b{};
    ASSERT_TRUE(register_sim_areas(sim_b.world, std::span{&area_reg_b, 1}, std::span{&area_id_b, 1}, std::span{&reg_status_b, 1}));
    ASSERT_EQ(reg_status_b, Status::ok);

    {
        auto nav_fix = make_two_room_fixture();
        nw::nav::NavTileBuildConfig cfg{};
        cfg.erosion_cells = 1;
        ASSERT_TRUE(initialize_area_navigation(sim_b.area_nav[area_id_b.slot],
            std::move(nav_fix.source), std::move(nav_fix.obstacle_active),
            cfg, nav_fix.doors, 0.35f));
    }

    auto* hero_b = objects.make<nw::Creature>();
    auto* guard_b = objects.make<nw::Creature>();
    ASSERT_NE(hero_b, nullptr);
    ASSERT_NE(guard_b, nullptr);
    components.get_or_create_visual(hero_b->handle())->appearance = 6;
    hero_b->resref = nw::Resref{"hero_bp"};
    hero_b->tag = nw::kernel::strings().intern("TAG_HERO");
    guard_b->resref = nw::Resref{"guard_bp"};
    guard_b->tag = nw::kernel::strings().intern("TAG_GUARD");

    const std::array<SimActorSpawn, 2> spawns_b{
        SimActorSpawn{.area = area_id_b, .actor = hero_b->handle(), .position = {2.0f, 2.0f, 0.0f}, .yaw = 0.0f},
        SimActorSpawn{.area = area_id_b, .actor = guard_b->handle(), .position = {25.0f, 15.0f, 0.0f}, .yaw = 0.0f},
    };
    std::array<uint32_t, 2> actor_idx_b{};
    std::array<Status, 2> spawn_st_b{};
    ASSERT_TRUE(spawn_sim_actors(sim_b.world, spawns_b, actor_idx_b, spawn_st_b));
    std::array<nw::nav::NavStatus, 2> nav_reg_b{};
    ASSERT_TRUE(register_area_nav_actors(sim_b.world.areas[area_id_b.slot], sim_b.area_nav[area_id_b.slot],
        actor_idx_b, nav_reg_b));

    // Read checkpoint from disk and restore into sim_b.
    LiveCheckpointSnapshot loaded_snap;
    std::string io_err;
    ASSERT_TRUE(read_live_checkpoint_file(ckpt_path, loaded_snap, io_err)) << io_err;
    std::string restore_diag;
    auto& rt = nw::kernel::runtime();
    ASSERT_TRUE(rt.load_module_from_source("test.pending", R"(
import core.time as Time;
fn arm(): bool { return Time.delay_ticks(1, fn() { panic("expired world"); }); }
)"));
    const auto roots = rt.pinned_root_count();
    {
        SimExecutionScope scope{sim_b.world};
        const auto armed = rt.execute_script("test.pending", "arm");
        ASSERT_TRUE(armed.ok()) << armed.error_message;
        ASSERT_TRUE(armed.value.data.bval);
    }
    sim_b.world.visual_cues.push_back({.source = hero_b->handle(), .target = guard_b->handle(), .visual = 181, .flight_ticks = 68});
    LiveCheckpointSnapshot while_pending;
    ASSERT_TRUE(capture_live_checkpoint(sim_b, while_pending));
    EXPECT_EQ(rt.pinned_root_count(), roots + 1);
    while_pending.ticks_per_second = 0;
    EXPECT_FALSE(restore_live_checkpoint(sim_b, while_pending, restore_diag));
    EXPECT_EQ(rt.pinned_root_count(), roots + 1);
    EXPECT_EQ(sim_b.world.visual_cues.size(), 1u);
    ASSERT_TRUE(restore_live_checkpoint(sim_b, loaded_snap, restore_diag)) << restore_diag;
    EXPECT_EQ(rt.pinned_root_count(), roots);
    EXPECT_EQ(sim_b.world.delayed_commands->size(), 0u);
    EXPECT_TRUE(sim_b.world.visual_cues.empty());

    // Verify world clock, seed, and exact PRNG continuity.
    EXPECT_EQ(sim_b.world.seed, 0xCAFEBABE1234ULL);
    EXPECT_EQ(sim_b.world.clock.current_tick, 420u);
    EXPECT_EQ(sim_b.world.clock.ticks_per_second, 60u);
    for (size_t i = 0; i < 8; ++i) {
        EXPECT_EQ(nw::roll_dice(sim_b.world.world_rng, nw::DiceRoll{1, 100, 0}), expected_world_rolls[i]);
        EXPECT_EQ(nw::roll_dice(sim_b.world.areas[area_id_b.slot].rng, nw::DiceRoll{3, 8, 2}), expected_area_rolls[i]);
    }

    // Verify door open state + nav obstacle state synced!
    const auto& nav_b = sim_b.area_nav[area_id_b.slot];
    ASSERT_EQ(nav_b.doors.size(), 1u);
    EXPECT_EQ(nav_b.doors[0].state, nw::nav::NavDoorState::open1);
    EXPECT_EQ(nav_b.doors[0].side, 1u);
    EXPECT_EQ(nav_b.obstacle_active[nav_b.doors[0].closed_obstacle_state], 0u);

    // Verify actor poses, vitals, dead flag, and local variables.
    const auto& area_b = sim_b.world.areas[area_id_b.slot];
    EXPECT_NEAR(area_b.poses[0].position.x, 11.0f, 1e-3f);
    EXPECT_NEAR(area_b.poses[0].position.y, 9.0f, 1e-3f);
    EXPECT_FLOAT_EQ(area_b.poses[0].yaw, 1.25f);
    ASSERT_NE(components.find_spatial(hero_b->handle()), nullptr);
    EXPECT_EQ(components.find_spatial(hero_b->handle())->scale, saved_scale);
    EXPECT_EQ(area_b.dimensions[0].scale, saved_scale);
    EXPECT_NE(area_b.routes[0].nav_agent, sim_invalid_slot);
    EXPECT_FLOAT_EQ(area_b.poses[0].collision_radius, 0.75f);
    EXPECT_EQ(area_b.routes[0].surface, 2u);
    EXPECT_EQ((area_b.poses[0].flags & pose_flag_dead), 0u);

    const auto* vitals_hero_b = components.find_vitals(hero_b->handle());
    ASSERT_NE(vitals_hero_b, nullptr);
    EXPECT_EQ(vitals_hero_b->hp_current, 31);
    EXPECT_EQ(vitals_hero_b->hp_max, 45);

    const auto* locals_hero_b = components.find_locals(hero_b->handle());
    ASSERT_NE(locals_hero_b, nullptr);
    EXPECT_EQ(locals_hero_b->get_int("kills"), 7);
    EXPECT_FLOAT_EQ(locals_hero_b->get_float("reputation"), 3.5f);
    EXPECT_EQ(locals_hero_b->get_string("title"), "Gatekeeper");

    EXPECT_NEAR(area_b.poses[1].position.x, 22.0f, 1e-3f);
    EXPECT_NEAR(area_b.poses[1].position.y, 11.0f, 1e-3f);
    EXPECT_FLOAT_EQ(area_b.poses[1].yaw, -0.75f);
    EXPECT_NE((area_b.poses[1].flags & pose_flag_dead), 0u);
    const auto* vitals_guard_b = components.find_vitals(guard_b->handle());
    ASSERT_NE(vitals_guard_b, nullptr);
    EXPECT_EQ(vitals_guard_b->hp_current, 0);
    EXPECT_EQ(vitals_guard_b->hp_max, 28);

    // Verify journal state restored cleanly with catalog index resolved.
    ASSERT_EQ(sim_b.journal.rows.size(), 4u);
    const auto legacy = std::ranges::find_if(sim_b.journal.rows, [](const auto& row) { return row.objective.name.empty(); });
    ASSERT_NE(legacy, sim_b.journal.rows.end());
    EXPECT_EQ(legacy->actor, hero_b->handle());
    EXPECT_EQ(legacy->quest_tag, "q_main_gate");
    EXPECT_EQ(legacy->entry_id, 20u);
    EXPECT_EQ(legacy->xp_awarded, 500u);
    EXPECT_EQ(legacy->updated_tick, 415u);
    EXPECT_TRUE(legacy->completed);
    EXPECT_EQ(legacy->category_index, 0u);
    std::vector<nw::gameplay::JournalEntryView> restored;
    nw::gameplay::collect_actor_journal(sim_b.journal, hero_b->handle(), restored);
    ASSERT_EQ(restored.size(), 4u);
    for (const auto& expected : objectives) {
        EXPECT_NE(std::ranges::find(restored, expected.objective, &nw::gameplay::JournalEntryView::objective), restored.end());
    }

    // Verify spatial bucket reflects restored positions.
    const auto* spatial_bucket = components.spatial_index().find_area(area_b_obj->handle().id);
    ASSERT_NE(spatial_bucket, nullptr);
    EXPECT_FALSE(spatial_bucket->dirty);
    bool found_hero_spatial = false;
    for (const auto& entry : spatial_bucket->entries) {
        if (entry.object == hero_b->handle()) {
            EXPECT_NEAR(entry.x, 11.0f, 1e-3f);
            EXPECT_NEAR(entry.y, 9.0f, 1e-3f);
            found_hero_spatial = true;
        }
    }
    EXPECT_TRUE(found_hero_spatial);

    // Reject impossible scales before touching the running clock, actor or route.
    auto oversized = loaded_snap;
    oversized.current_tick = 9999;
    oversized.areas[0].actors[0].scale.z = 5.0f;
    EXPECT_FALSE(restore_live_checkpoint(sim_b, oversized, restore_diag));
    EXPECT_NE(restore_diag.find("clearance"), std::string::npos);
    EXPECT_EQ(sim_b.world.clock.current_tick, 420u);
    EXPECT_EQ(components.find_spatial(hero_b->handle())->scale, saved_scale);
    EXPECT_NE(area_b.routes[0].nav_agent, sim_invalid_slot);

    // Verify mismatched area template fails restore loudly without mutating runtime.
    LiveCheckpointSnapshot wrong_area_snap = loaded_snap;
    wrong_area_snap.areas[0].template_resref = "nonexistent_area";
    wrong_area_snap.current_tick = 9999;
    std::string fail_diag;
    EXPECT_FALSE(restore_live_checkpoint(sim_b, wrong_area_snap, fail_diag));
    EXPECT_FALSE(fail_diag.empty());
    EXPECT_EQ(sim_b.world.clock.current_tick, 420u);
}

TEST(SimCheckpoints, WriterFaultInjectionPreservesExistingValidCheckpoint)
{
    ScopedTmpDir tmp;
    const std::filesystem::path valid_dir = tmp.path / "protected";
    std::filesystem::create_directories(valid_dir);
    const std::filesystem::path valid_path = valid_dir / "live_checkpoint.rnlc";

    const LiveCheckpointSnapshot good_snap = make_sample_snapshot();
    std::string err;
    uint64_t bytes = 0;
    uint64_t write_ns = 0;
    ASSERT_TRUE(write_live_checkpoint_file_sync(good_snap, valid_path, err, &bytes, &write_ns)) << err;
    ASSERT_GT(bytes, 20u);

    auto read_raw_bytes = [](const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::string original_bytes = read_raw_bytes(valid_path);
    ASSERT_EQ(original_bytes.size(), bytes);

    LiveCheckpointWriter writer;
    ASSERT_TRUE(start_live_checkpoint_writer(writer));

    // Case 1: Parent path is an existing regular file (unwritable invalid path).
    const std::filesystem::path blocker = tmp.path / "not_a_dir";
    {
        std::ofstream f(blocker, std::ios::binary);
        f << "block";
    }
    LiveCheckpointSnapshot next_snap = good_snap;
    next_snap.current_tick = 5000;
    ASSERT_TRUE(try_submit_live_checkpoint(writer, std::move(next_snap), blocker / "live_checkpoint.rnlc"));

    LiveCheckpointWriterStats stats{};
    const auto deadline1 = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline1) {
        poll_live_checkpoint_writer(writer, stats);
        if (stats.failed_count >= 1) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(stats.failed_count, 1u);
    EXPECT_EQ(stats.completed_count, 0u);
    EXPECT_FALSE(stats.last_error.empty());

    // Case 2: Target path is an existing directory.
    const std::filesystem::path existing_dir = tmp.path / "already_a_dir";
    std::filesystem::create_directories(existing_dir);
    LiveCheckpointSnapshot dir_snap = good_snap;
    dir_snap.current_tick = 6000;
    ASSERT_TRUE(try_submit_live_checkpoint(writer, std::move(dir_snap), existing_dir));
    const auto deadline2 = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline2) {
        poll_live_checkpoint_writer(writer, stats);
        if (stats.failed_count >= 2) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(stats.failed_count, 2u);
    EXPECT_FALSE(stats.last_error.empty());

#ifndef _WIN32
    // Case 3: Read-only directory containing an existing valid checkpoint file.
    if (::geteuid() != 0) {
        ASSERT_EQ(::chmod(valid_dir.c_str(), 0500), 0);
        LiveCheckpointSnapshot overwrite_snap = good_snap;
        overwrite_snap.current_tick = 7000;
        ASSERT_TRUE(try_submit_live_checkpoint(writer, std::move(overwrite_snap), valid_path));
        const auto deadline3 = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline3) {
            poll_live_checkpoint_writer(writer, stats);
            if (stats.failed_count >= 3) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        EXPECT_EQ(stats.failed_count, 3u);
        EXPECT_FALSE(stats.last_error.empty());
        ASSERT_EQ(::chmod(valid_dir.c_str(), 0700), 0);
    }
#endif

    stop_live_checkpoint_writer(writer);

    // Existing valid checkpoint file MUST remain byte-identical and decodable!
    EXPECT_EQ(read_raw_bytes(valid_path), original_bytes);
    LiveCheckpointSnapshot verify_snap;
    ASSERT_TRUE(read_live_checkpoint_file(valid_path, verify_snap, err)) << err;
    EXPECT_EQ(verify_snap, good_snap);
}

TEST(SimCheckpoints, MeasureCaptureLatency200Actors)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 4040, 16));
    SimRuntime sim;
    ASSERT_TRUE(initialize_sim_runtime(sim, world_meta, RunMode::live_game, 0x200AC705ULL, 0));

    auto& objects = nw::kernel::objects();
    auto& components = objects.components();

    constexpr uint32_t area_count = 4;
    constexpr uint32_t actors_per_area = 50; // 200 actors total
    std::array<AreaInstanceId, area_count> area_ids{};
    for (uint32_t a = 0; a < area_count; ++a) {
        auto* area_obj = objects.make<nw::Area>();
        ASSERT_NE(area_obj, nullptr);
        area_obj->resref = nw::Resref{"bench_area_" + std::to_string(a)};
        const SimAreaRegistration reg{.area_handle = area_obj->handle(), .template_resref = area_obj->resref};
        Status st{};
        ASSERT_TRUE(register_sim_areas(sim.world, std::span{&reg, 1}, std::span{&area_ids[a], 1}, std::span{&st, 1}));
        ASSERT_EQ(st, Status::ok);

        std::vector<SimActorSpawn> spawns;
        spawns.reserve(actors_per_area);
        for (uint32_t c = 0; c < actors_per_area; ++c) {
            auto* cre = objects.make<nw::Creature>();
            ASSERT_NE(cre, nullptr);
            cre->resref = nw::Resref{"npc_" + std::to_string(c)};
            cre->tag = nw::kernel::strings().intern("NPC_TAG_" + std::to_string(a * actors_per_area + c));
            components.set_vitals(cre->handle(), 40 + static_cast<int32_t>(c % 20), 60);
            if (auto* locals = components.get_or_create_locals(cre->handle())) {
                locals->set_int("ai_state", static_cast<int32_t>(c % 5));
                locals->set_float("alertness", 0.25f * static_cast<float>(c % 4));
                locals->set_string("home_wp", "WP_PATROL_" + std::to_string(c));
            }
            spawns.push_back(SimActorSpawn{
                .area = area_ids[a],
                .actor = cre->handle(),
                .position = {static_cast<float>(c) * 1.5f, static_cast<float>(a) * 10.0f, 0.0f},
                .yaw = 0.1f * static_cast<float>(c),
            });
        }
        std::vector<uint32_t> indices(actors_per_area);
        std::vector<Status> statuses(actors_per_area);
        ASSERT_TRUE(spawn_sim_actors(sim.world, spawns, indices, statuses));

        for (uint32_t c = 0; c < 10; ++c) {
            char tag_buf[24] = "quest_";
            const auto [ptr, ec] = std::to_chars(tag_buf + 6, tag_buf + sizeof(tag_buf), c);
            ASSERT_EQ(ec, std::errc{});
            const std::string_view quest_tag{tag_buf, static_cast<size_t>(ptr - tag_buf)};
            const nw::gameplay::JournalUpdateRequest jreq{
                .actor = spawns[c].actor,
                .quest_tag = quest_tag,
                .entry_id = 10 + c,
                .allow_uncataloged = true,
            };
            nw::gameplay::JournalUpdateResult jres{};
            ASSERT_TRUE(nw::gameplay::update_journal_entries(sim.journal, std::span{&jreq, 1}, 120, std::span{&jres, 1}));
        }
    }
    sim.world.clock.current_tick = 3600;

    // Warmup + 15 measured captures.
    LiveCheckpointSnapshot snap;
    uint64_t warmup_ns = 0;
    ASSERT_TRUE(capture_live_checkpoint(sim, snap, &warmup_ns));
    ASSERT_EQ(snap.areas.size(), area_count);
    size_t total_actors = 0;
    for (const auto& a : snap.areas) {
        total_actors += a.actors.size();
    }
    ASSERT_EQ(total_actors, 200u);
    ASSERT_EQ(snap.journal_rows.size(), 40u);

    constexpr size_t samples = 15;
    std::array<uint64_t, samples> capture_ns{};
    for (size_t i = 0; i < samples; ++i) {
        ASSERT_TRUE(capture_live_checkpoint(sim, snap, &capture_ns[i]));
    }
    std::sort(capture_ns.begin(), capture_ns.end());
    const uint64_t median_capture_ns = capture_ns[samples / 2];
    const uint64_t max_capture_ns = capture_ns.back();

    const auto enc_start = std::chrono::steady_clock::now();
    std::string encoded;
    std::string enc_err;
    ASSERT_TRUE(encode_live_checkpoints(std::span{&snap, 1}, std::span{&encoded, 1}, enc_err)) << enc_err;
    const auto enc_ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - enc_start)
            .count());

    std::cout << "[SimCheckpoints 200-actor benchmark] capture median="
              << (static_cast<double>(median_capture_ns) / 1000.0) << " us, max="
              << (static_cast<double>(max_capture_ns) / 1000.0) << " us, encode="
              << (static_cast<double>(enc_ns) / 1000.0) << " us, payload="
              << encoded.size() << " bytes\n";

    // Owner-thread capture must stay well below the 60 Hz (16.67 ms / <= 12 ms p99) budget.
    EXPECT_LT(median_capture_ns, 5'000'000ULL);
}

#ifdef ROLLNW_TEST_SERVER_EXECUTABLE
struct ScopedCheckpointServerChild {
#ifdef _WIN32
    PROCESS_INFORMATION pi{};
    bool active = false;
    bool start(const std::vector<std::string>& args, const std::filesystem::path& log_path)
    {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE log_file = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log_file == INVALID_HANDLE_VALUE) { return false; }
        std::wstring cmd;
        for (size_t i = 0; i < args.size(); ++i) {
            if (i != 0) { cmd.push_back(L' '); }
            cmd.push_back(L'"');
            size_t backslashes = 0;
            for (char c : args[i]) {
                if (c == '\\') {
                    ++backslashes;
                } else if (c == '"') {
                    cmd.append(backslashes * 2 + 1, L'\\');
                    cmd.push_back(L'"');
                    backslashes = 0;
                } else {
                    cmd.append(backslashes, L'\\');
                    cmd.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
                    backslashes = 0;
                }
            }
            cmd.append(backslashes * 2, L'\\');
            cmd.push_back(L'"');
        }
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = log_file;
        si.hStdError = log_file;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
        CloseHandle(log_file);
        active = (ok != 0);
        return active;
    }
    int wait_exit(int timeout_ms)
    {
        if (!active) { return -1; }
        if (WaitForSingleObject(pi.hProcess, static_cast<DWORD>(timeout_ms)) != WAIT_OBJECT_0) {
            return -1;
        }
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        active = false;
        return static_cast<int>(code);
    }
    void stop()
    {
        if (!active) { return; }
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        active = false;
    }
#else
    pid_t pid = -1;
    bool start(const std::vector<std::string>& args, const std::filesystem::path& log_path)
    {
        const int fd = ::open(log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) { return false; }
        pid = ::fork();
        if (pid == 0) {
            ::dup2(fd, STDOUT_FILENO);
            ::dup2(fd, STDERR_FILENO);
            ::close(fd);
            std::vector<char*> argv;
            argv.reserve(args.size() + 1);
            for (const auto& s : args) {
                argv.push_back(const_cast<char*>(s.c_str()));
            }
            argv.push_back(nullptr);
            ::execv(argv[0], argv.data());
            ::_exit(127);
        }
        ::close(fd);
        return pid > 0;
    }
    int wait_exit(int timeout_ms)
    {
        if (pid <= 0) { return -1; }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        int status = 0;
        while (std::chrono::steady_clock::now() < deadline) {
            const pid_t r = ::waitpid(pid, &status, WNOHANG);
            if (r == pid) {
                pid = -1;
                return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return -1;
    }
    void stop()
    {
        if (pid <= 0) { return; }
        ::kill(pid, SIGTERM);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        int status = 0;
        while (::waitpid(pid, &status, WNOHANG) == 0 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (::waitpid(pid, &status, WNOHANG) == 0) {
            ::kill(pid, SIGKILL);
            ::waitpid(pid, &status, 0);
        }
        pid = -1;
    }
#endif
    ~ScopedCheckpointServerChild() { stop(); }
};

TEST(SimCheckpoints, ServerExecutablePeriodicCheckpointAndResumeSubprocess)
{
    using Json = nlohmann::json;
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    ScopedTmpDir tmp;
    const std::filesystem::path project_dir = tmp.path / "demo_project";
    const auto imported = nw::toolset::import_module_project("test_data/user/modules/DockerDemo.mod", project_dir);
    ASSERT_TRUE(imported.ok) << imported.message;

    const std::filesystem::path server_exe{ROLLNW_TEST_SERVER_EXECUTABLE};
    const std::filesystem::path stdlib_dir = std::filesystem::canonical("stdlib");
    const std::string install_dir = nw::path_to_string(nw::kernel::config().install_path());
    const std::string user_dir = nw::path_to_string(nw::kernel::config().user_path());
    const std::filesystem::path ckpt_dir = tmp.path / "checkpoints";
    const std::filesystem::path ckpt_file = ckpt_dir / "live_checkpoint.rnlc";

    // 1. CLI guardrails: reject checkpoint flags outside --mode live, and reject corrupt resume file.
    {
        ScopedCheckpointServerChild bad_mode;
        ASSERT_TRUE(bad_mode.start({
                                       nw::path_to_string(server_exe),
                                       "--module",
                                       nw::path_to_string(project_dir),
                                       "--mode",
                                       "preview",
                                       "--checkpoint-dir",
                                       nw::path_to_string(ckpt_dir),
                                   },
            tmp.path / "bad_mode.log"));
        EXPECT_NE(bad_mode.wait_exit(5000), 0);
    }
    {
        const std::filesystem::path corrupt_file = tmp.path / "corrupt.rnlc";
        {
            std::ofstream out(corrupt_file, std::ios::binary);
            out << "NOT_A_VALID_RNLC_CHECKPOINT";
        }
        std::vector<std::string> bad_resume_args{
            nw::path_to_string(server_exe),
            "--module",
            nw::path_to_string(project_dir),
            "--mode",
            "live",
            "--port",
            "auto",
            "--bypass-authentication",
            "--resume-checkpoint",
            nw::path_to_string(corrupt_file),
            "--stdlib",
            nw::path_to_string(stdlib_dir),
        };
        if (!install_dir.empty()) {
            bad_resume_args.push_back("--install");
            bad_resume_args.push_back(install_dir);
        }
        if (!user_dir.empty()) {
            bad_resume_args.push_back("--user");
            bad_resume_args.push_back(user_dir);
        }
        ScopedCheckpointServerChild bad_resume;
        ASSERT_TRUE(bad_resume.start(bad_resume_args, tmp.path / "bad_resume.log"));
        EXPECT_NE(bad_resume.wait_exit(15000), 0);
    }

    std::string net_diag;
    ISteamNetworkingSockets* sockets = nw::server::detail::acquire_network(net_diag);
    ASSERT_NE(sockets, nullptr) << net_diag;
    struct NetGuard {
        ~NetGuard() { nw::server::detail::release_network(); }
    } net_guard;

    auto read_file_text = [](const std::filesystem::path& p) {
        std::ifstream in(p);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };

    auto connect_and_capture_pose = [&](uint16_t port, SimPoseFrame& out_pose) -> bool {
        SteamNetworkingIPAddr address;
        address.SetIPv4(0x7f000001, port);
        HSteamNetConnection conn = sockets->ConnectByIPAddress(address, 0, nullptr);
        if (conn == k_HSteamNetConnection_Invalid) {
            return false;
        }
        auto send_text = [&](const Json& msg) {
            const auto dump = msg.dump();
            return sockets->SendMessageToConnection(conn, dump.data(),
                       static_cast<uint32_t>(dump.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr)
                == k_EResultOK;
        };
        auto recv_json = [&]() -> Json {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (std::chrono::steady_clock::now() < deadline) {
                sockets->RunCallbacks();
                SteamNetworkingMessage_t* msg = nullptr;
                while (sockets->ReceiveMessagesOnConnection(conn, &msg, 1) == 1) {
                    const std::string text(static_cast<const char*>(msg->m_pData), static_cast<size_t>(msg->m_cbSize));
                    msg->Release();
                    if (text.size() >= 4
                        && (text.compare(0, 4, "RNSP") == 0 || text.compare(0, 4, "RNSE") == 0
                            || text.compare(0, 4, "RNCV") == 0 || text.compare(0, 4, "RNJV") == 0)) {
                        continue;
                    }
                    auto parsed = Json::parse(text, nullptr, false);
                    if (parsed.is_object()) { return parsed; }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            return {};
        };

        bool ok = false;
        if (send_text({{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, 'a')}})) {
            const auto deps = recv_json();
            if (deps.is_object() && deps.value("kind", "") == "module_dependencies"
                && send_text({{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", deps["world"]}})) {
                const auto ready = recv_json();
                if (ready.is_object() && ready.value("kind", "") == "session_ready") {
                    const auto pose_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                    std::string dec_err;
                    while (!ok && std::chrono::steady_clock::now() < pose_deadline) {
                        sockets->RunCallbacks();
                        SteamNetworkingMessage_t* msg = nullptr;
                        while (sockets->ReceiveMessagesOnConnection(conn, &msg, 1) == 1) {
                            const std::string_view payload(
                                static_cast<const char*>(msg->m_pData), static_cast<size_t>(msg->m_cbSize));
                            if (payload.size() >= 4 && payload.substr(0, 4) == "RNSP") {
                                SimPoseFrame frame;
                                if (decode_sim_pose_frames(std::span{&payload, 1}, std::span{&frame, 1}, dec_err)) {
                                    out_pose = std::move(frame);
                                    ok = true;
                                }
                            }
                            msg->Release();
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                }
            }
        }
        sockets->CloseConnection(conn, 0, "Test done", false);
        return ok;
    };

    // 2. Launch server #1 with periodic 1-second checkpoints and connect a live client.
    const std::filesystem::path ready1 = tmp.path / "ready1.json";
    const std::filesystem::path log1 = tmp.path / "server1.log";
    std::vector<std::string> args1{
        nw::path_to_string(server_exe),
        "--module",
        nw::path_to_string(project_dir),
        "--mode",
        "live",
        "--port",
        "auto",
        "--ready-file",
        nw::path_to_string(ready1),
        "--bypass-authentication",
        "--seed",
        "12345",
        "--checkpoint-dir",
        nw::path_to_string(ckpt_dir),
        "--checkpoint-interval-sec",
        "1",
        "--stdlib",
        nw::path_to_string(stdlib_dir),
    };
    if (!install_dir.empty()) {
        args1.push_back("--install");
        args1.push_back(install_dir);
    }
    if (!user_dir.empty()) {
        args1.push_back("--user");
        args1.push_back(user_dir);
    }

    {
        ScopedCheckpointServerChild server1;
        ASSERT_TRUE(server1.start(args1, log1));
        const auto ready_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!std::filesystem::exists(ready1) && std::chrono::steady_clock::now() < ready_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        ASSERT_TRUE(std::filesystem::exists(ready1)) << read_file_text(log1);
        const auto ready_json = Json::parse(std::ifstream{ready1}, nullptr, false);
        ASSERT_FALSE(ready_json.is_discarded());
        const uint16_t port1 = ready_json["port"].get<uint16_t>();

        SimPoseFrame pose1;
        ASSERT_TRUE(connect_and_capture_pose(port1, pose1)) << read_file_text(log1);

        // Wait for the periodic 1-second checkpoint file to be written while running!
        const auto ckpt_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!std::filesystem::exists(ckpt_file) && std::chrono::steady_clock::now() < ckpt_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        ASSERT_TRUE(std::filesystem::exists(ckpt_file)) << read_file_text(log1);

        server1.stop();
    }

    // Read the flushed checkpoint from disk and verify tick & seed.
    LiveCheckpointSnapshot saved_snap;
    std::string io_err;
    ASSERT_TRUE(read_live_checkpoint_file(ckpt_file, saved_snap, io_err)) << io_err;
    EXPECT_EQ(saved_snap.seed, 12345ULL);
    EXPECT_GE(saved_snap.current_tick, 60ULL);
    const uint64_t saved_tick = saved_snap.current_tick;

    // 3. Restart server #2 with --resume-checkpoint and verify restored tick & seed!
    const std::filesystem::path ready2 = tmp.path / "ready2.json";
    const std::filesystem::path log2 = tmp.path / "server2.log";
    std::vector<std::string> args2{
        nw::path_to_string(server_exe),
        "--module",
        nw::path_to_string(project_dir),
        "--mode",
        "live",
        "--port",
        "auto",
        "--ready-file",
        nw::path_to_string(ready2),
        "--bypass-authentication",
        "--resume-checkpoint",
        nw::path_to_string(ckpt_file),
        "--stdlib",
        nw::path_to_string(stdlib_dir),
    };
    if (!install_dir.empty()) {
        args2.push_back("--install");
        args2.push_back(install_dir);
    }
    if (!user_dir.empty()) {
        args2.push_back("--user");
        args2.push_back(user_dir);
    }

    {
        ScopedCheckpointServerChild server2;
        ASSERT_TRUE(server2.start(args2, log2));
        const auto ready_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!std::filesystem::exists(ready2) && std::chrono::steady_clock::now() < ready_deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        ASSERT_TRUE(std::filesystem::exists(ready2)) << read_file_text(log2);
        const auto ready_json = Json::parse(std::ifstream{ready2}, nullptr, false);
        ASSERT_FALSE(ready_json.is_discarded());
        const uint16_t port2 = ready_json["port"].get<uint16_t>();

        SimPoseFrame pose2;
        ASSERT_TRUE(connect_and_capture_pose(port2, pose2)) << read_file_text(log2);
        EXPECT_GE(pose2.tick, saved_tick);

        server2.stop();
    }

    const std::string log2_text = read_file_text(log2);
    EXPECT_NE(log2_text.find("Resumed live checkpoint"), std::string::npos) << log2_text;
    EXPECT_NE(log2_text.find("seed 12345"), std::string::npos) << log2_text;
    EXPECT_NE(log2_text.find("tick " + std::to_string(saved_tick)), std::string::npos) << log2_text;
}
#endif

} // namespace
