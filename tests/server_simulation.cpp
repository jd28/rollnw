#include <gtest/gtest.h>

#include <nw/kernel/EventSystem.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/rules/Dice.hpp>
#include <nw/rules/combat_scheduler.hpp>
#include <nw/server/sim_clock.hpp>
#include <nw/server/sim_world.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <utility>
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

TEST(SimClock, RejectsOutOfRangeInitAndPreventsReinit)
{
    SimClock clock;
    EXPECT_FALSE(initialize_sim_clock(clock, 1000, 0, 60));
    EXPECT_FALSE(initialize_sim_clock(clock, 1000, sim_max_catchup_ticks_limit + 1, 60));
    EXPECT_FALSE(initialize_sim_clock(clock, 1000, 4, 0));
    EXPECT_FALSE(initialize_sim_clock(clock, 1000, 4, sim_max_ticks_per_second + 1));
    EXPECT_FALSE(clock.initialized);

    SimTickPlan plan;
    EXPECT_FALSE(advance_sim_clock(clock, 2000, plan));
    EXPECT_FALSE(set_sim_clock_paused(clock, true, 2000));
    EXPECT_EQ(ns_until_next_sim_tick(clock), 0u);

    ASSERT_TRUE(initialize_sim_clock(clock, 1000, 4, 60));
    EXPECT_TRUE(clock.initialized);
    EXPECT_FALSE(initialize_sim_clock(clock, 2000, 2, 30));
    EXPECT_EQ(clock.ticks_per_second, 60u);
    EXPECT_EQ(clock.max_catchup_ticks, 4u);
    EXPECT_EQ(clock.last_wall_ns, 1000u);
}

TEST(SimClock, ExactRationalSixtyHzHasZeroDriftOverFullSecond)
{
    SimClock clock;
    ASSERT_TRUE(initialize_sim_clock(clock, 1000000ULL, 4, 60));

    // Advance 1,000 steps of exactly 1 ms (= 1.000000000 s total).
    uint64_t wall_ns = 1000000ULL;
    uint64_t total_ticks = 0;
    for (int ms = 0; ms < 1000; ++ms) {
        wall_ns += 1000000ULL;
        SimTickPlan plan;
        ASSERT_TRUE(advance_sim_clock(clock, wall_ns, plan));
        EXPECT_FALSE(plan.wall_time_reversed);
        EXPECT_FALSE(plan.paused);
        EXPECT_EQ(plan.dropped_overrun_ticks, 0u);
        if (plan.tick_count > 0) {
            EXPECT_EQ(plan.first_tick, total_ticks + 1);
        }
        total_ticks += plan.tick_count;
    }

    EXPECT_EQ(total_ticks, 60u);
    EXPECT_EQ(clock.current_tick, 60u);
    EXPECT_EQ(clock.accumulator, 0u);
    EXPECT_EQ(ns_until_next_sim_tick(clock), 16666667ULL);
}

TEST(SimClock, ReversedWallTimeClampsWithoutAdvancingOrMutatingLastWall)
{
    SimClock clock;
    ASSERT_TRUE(initialize_sim_clock(clock, 50000000ULL, 4, 60));

    SimTickPlan plan;
    ASSERT_TRUE(advance_sim_clock(clock, 40000000ULL, plan));
    EXPECT_TRUE(plan.wall_time_reversed);
    EXPECT_EQ(plan.tick_count, 0u);
    EXPECT_EQ(clock.current_tick, 0u);
    EXPECT_EQ(clock.last_wall_ns, 50000000ULL);
    EXPECT_EQ(clock.total_backwards_clamps, 1u);

    // Resumes cleanly once wall time moves past 50 ms.
    ASSERT_TRUE(advance_sim_clock(clock, 50000000ULL + 16666667ULL, plan));
    EXPECT_FALSE(plan.wall_time_reversed);
    EXPECT_EQ(plan.tick_count, 1u);
    EXPECT_EQ(clock.current_tick, 1u);
}

TEST(SimClock, PauseNeverAccumulatesElapsedWallTime)
{
    SimClock clock;
    ASSERT_TRUE(initialize_sim_clock(clock, 0ULL, 4, 60));

    SimTickPlan plan;
    ASSERT_TRUE(advance_sim_clock(clock, 10000000ULL, plan)); // 10 ms accumulated
    EXPECT_EQ(plan.tick_count, 0u);
    EXPECT_GT(clock.accumulator, 0u);

    ASSERT_TRUE(set_sim_clock_paused(clock, true, 10000000ULL));
    EXPECT_EQ(clock.accumulator, 0u);
    EXPECT_EQ(ns_until_next_sim_tick(clock), 0u);

    // 5 full seconds pass while paused.
    ASSERT_TRUE(advance_sim_clock(clock, 5010000000ULL, plan));
    EXPECT_TRUE(plan.paused);
    EXPECT_EQ(plan.tick_count, 0u);
    EXPECT_EQ(clock.current_tick, 0u);

    // Resume at 6 seconds: first 10 ms after resume must NOT burst prior time.
    ASSERT_TRUE(set_sim_clock_paused(clock, false, 6000000000ULL));
    ASSERT_TRUE(advance_sim_clock(clock, 6010000000ULL, plan));
    EXPECT_FALSE(plan.paused);
    EXPECT_EQ(plan.tick_count, 0u);
    EXPECT_EQ(clock.current_tick, 0u);
}

TEST(SimClock, CatchupCapShedsSpiralOfDeathDebtAndHandlesLargeJumps)
{
    SimClock clock;
    ASSERT_TRUE(initialize_sim_clock(clock, 0ULL, 4, 60));

    // 1 second stall = 60 ticks due; cap is 4, so 56 dropped and accumulator cleared.
    SimTickPlan plan;
    ASSERT_TRUE(advance_sim_clock(clock, 1000000000ULL, plan));
    EXPECT_EQ(plan.first_tick, 1u);
    EXPECT_EQ(plan.tick_count, 4u);
    EXPECT_EQ(plan.dropped_overrun_ticks, 56u);
    EXPECT_EQ(clock.current_tick, 4u);
    EXPECT_EQ(clock.accumulator, 0u);
    EXPECT_EQ(clock.total_overrun_ticks, 56u);

    // Multi-hour suspend jump (> 60 s overflow guard path) stays safe.
    const uint64_t ten_hours_ns = 36000ULL * 1000000000ULL;
    ASSERT_TRUE(advance_sim_clock(clock, 1000000000ULL + ten_hours_ns, plan));
    EXPECT_EQ(plan.tick_count, 4u);
    EXPECT_EQ(plan.dropped_overrun_ticks, 36000u * 60u - 4u);
    EXPECT_EQ(clock.current_tick, 8u);
    EXPECT_EQ(clock.accumulator, 0u);
}

TEST(DiceRng, SeedDeterminismBatchAndActiveBinding)
{
    auto a = nw::DiceRng::from_seed(0x123456789abcdef0ULL);
    auto b = nw::DiceRng::from_seed(0x123456789abcdef0ULL);
    auto c = nw::DiceRng::from_seed(0x0fedcba987654321ULL);

    EXPECT_EQ(a, b);
    EXPECT_NE(a, c);

    // Zero seed must produce a valid nonzero xoshiro256** state.
    const auto zero = nw::DiceRng::from_seed(0);
    EXPECT_NE((zero.state[0] | zero.state[1] | zero.state[2] | zero.state[3]), 0ULL);

    const std::array<nw::DiceRoll, 4> rolls{
        nw::DiceRoll{1, 20, 5},
        nw::DiceRoll{3, 6, 2},
        nw::DiceRoll{0, 0, 4},
        nw::DiceRoll{0, 0, 0},
    };
    const std::array<int, 4> mults{1, 2, 1, 1};
    std::array<int, 4> out_a{};
    std::array<int, 4> out_b{};

    // Mismatched batch sizes reject without mutating rng or results.
    const auto before = a;
    out_a.fill(-99);
    EXPECT_FALSE(nw::roll_dice_batch(a, rolls, std::span{mults}.first(2), out_a));
    EXPECT_EQ(a, before);
    EXPECT_EQ(out_a[0], -99);

    ASSERT_TRUE(nw::roll_dice_batch(a, rolls, mults, out_a));
    ASSERT_TRUE(nw::roll_dice_batch(b, rolls, mults, out_b));
    EXPECT_EQ(out_a, out_b);
    EXPECT_EQ(a, b);
    EXPECT_GE(out_a[0], 6);
    EXPECT_LE(out_a[0], 25);
    EXPECT_GE(out_a[1], 10);
    EXPECT_LE(out_a[1], 40);
    EXPECT_EQ(out_a[2], 4);
    EXPECT_EQ(out_a[3], 0);

    // Binding an explicit RNG routes legacy nw::roll_dice deterministically.
    auto scoped_a = nw::DiceRng::from_seed(42);
    auto scoped_b = nw::DiceRng::from_seed(42);
    auto* prev = nw::bind_active_dice_rng(&scoped_a);
    const int r1 = nw::roll_dice(nw::DiceRoll{2, 10, 3});
    const int r2 = nw::roll_dice_explode(nw::DiceRoll{2, 6, 1}, 6, 4);
    nw::bind_active_dice_rng(prev);

    EXPECT_EQ(r1, nw::roll_dice(scoped_b, nw::DiceRoll{2, 10, 3}));
    EXPECT_EQ(r2, nw::roll_dice_explode(scoped_b, nw::DiceRoll{2, 6, 1}, 6, 4));
    EXPECT_EQ(scoped_a, scoped_b);
}

TEST(CombatSchedulerState, IndexedSwapRemoveAndGenerationIsolation)
{
    nw::combat::CombatSchedulerState scheduler;
    const auto h1 = make_handle(10, nw::ObjectType::creature);
    const auto h2 = make_handle(20, nw::ObjectType::creature);
    const auto h3 = make_handle(30, nw::ObjectType::creature);

    auto* r1 = scheduler.upsert(h1);
    ASSERT_NE(r1, nullptr);
    r1->active = true;
    r1->initiative = 12;

    auto* r2 = scheduler.upsert(h2);
    ASSERT_NE(r2, nullptr);
    r2->active = true;
    r2->initiative = 18;

    auto* r3 = scheduler.upsert(h3);
    ASSERT_NE(r3, nullptr);
    r3->active = true;
    r3->initiative = 5;

    EXPECT_EQ(scheduler.rows.size(), 3u);
    EXPECT_EQ(nw::combat::current_initiative(scheduler, h2), 18);

    // Swap-removing middle row keeps remaining handles O(1) discoverable.
    EXPECT_TRUE(scheduler.remove(h2));
    EXPECT_FALSE(scheduler.remove(h2));
    EXPECT_EQ(scheduler.rows.size(), 2u);
    EXPECT_EQ(scheduler.find(h2), nullptr);
    ASSERT_NE(scheduler.find(h1), nullptr);
    ASSERT_NE(scheduler.find(h3), nullptr);
    EXPECT_EQ(scheduler.find(h3)->initiative, 5);

    // Batch mismatch rejects without mutating state.
    const std::array<nw::ObjectHandle, 2> stop_list{h1, h3};
    std::array<bool, 1> short_results{true};
    EXPECT_FALSE(nw::combat::stop_auto_attacks(scheduler, stop_list, short_results));
    EXPECT_EQ(scheduler.rows.size(), 2u);

    // Service generation bump clears all rows.
    scheduler.sync_service_generation(1);
    EXPECT_EQ(scheduler.rows.size(), 0u);
    EXPECT_TRUE(scheduler.attacker_index.empty());
}

TEST(CombatSchedulerState, BoundSchedulerHandlesStartStopRestartWithoutHeapPayloads)
{
    auto* attacker = nw::kernel::objects().make<nw::Creature>();
    auto* target = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(attacker, nullptr);
    ASSERT_NE(target, nullptr);

    auto& events = nw::kernel::events();
    events.process_until(std::numeric_limits<uint64_t>::max());
    events.set_current_tick(0);

    nw::combat::CombatSchedulerState scheduler;
    auto* prev = nw::combat::bind_scheduler_state(&scheduler);

    ASSERT_TRUE(nw::combat::start_auto_attack(attacker, target, 10, 60));
    ASSERT_EQ(scheduler.rows.size(), 1u);
    const uint64_t gen1 = scheduler.find(attacker->handle())->generation;
    EXPECT_GT(gen1, 1u);

    // Stopping removes the active row immediately; restarting allocates a strictly
    // higher generation so stale pending EventHandles cannot match.
    EXPECT_TRUE(nw::combat::stop_auto_attack(attacker));
    EXPECT_FALSE(nw::combat::stop_auto_attack(attacker));
    EXPECT_TRUE(scheduler.rows.empty());

    ASSERT_TRUE(nw::combat::start_auto_attack(attacker, target, 20, 60));
    ASSERT_EQ(scheduler.rows.size(), 1u);
    const uint64_t gen2 = scheduler.find(attacker->handle())->generation;
    EXPECT_GT(gen2, gen1);

    EXPECT_TRUE(nw::combat::stop_auto_attack(attacker));

    // Processing both now-stale pending events must safely ignore them without
    // recreating rows or rescheduling.
    EXPECT_EQ(events.process_until(30), 2);
    EXPECT_EQ(events.pending(), 0u);
    EXPECT_TRUE(scheduler.rows.empty());

    nw::combat::bind_scheduler_state(prev);

    nw::kernel::objects().destroy(attacker->handle());
    nw::kernel::objects().destroy(target->handle());
}

TEST(SimWorld, AreaLifecycleActorSwapRemoveAndSessionBindings)
{
    World world;
    ASSERT_TRUE(initialize_world(world, 999, 8));

    SimWorld sim;
    // Edit mode cannot initialize a SimWorld; capacity and reinit bounds enforced.
    EXPECT_FALSE(initialize_sim_world(sim, world, RunMode::edit_workspace, 1234, 0, 4));
    EXPECT_FALSE(initialize_sim_world(sim, world, RunMode::live_game, 1234, 0, 0));
    EXPECT_FALSE(initialize_sim_world(sim, world, RunMode::live_game, 1234, 0, sim_max_areas + 1));
    ASSERT_TRUE(initialize_sim_world(sim, world, RunMode::live_game, 1234, 0, 2));
    EXPECT_FALSE(initialize_sim_world(sim, world, RunMode::live_game, 1234, 0, 2));

    const auto area_a = make_handle(1, nw::ObjectType::area);
    const auto area_b = make_handle(2, nw::ObjectType::area);
    const auto area_c = make_handle(3, nw::ObjectType::area);
    const auto not_area = make_handle(4, nw::ObjectType::creature);

    const std::array<SimAreaRegistration, 5> area_regs{
        SimAreaRegistration{area_a, nw::Resref{"area_a"}},
        SimAreaRegistration{not_area, nw::Resref{"bad"}},
        SimAreaRegistration{area_a, nw::Resref{"dup"}},
        SimAreaRegistration{area_b, nw::Resref{"area_b"}},
        SimAreaRegistration{area_c, nw::Resref{"overflow"}},
    };
    std::array<AreaInstanceId, 5> area_ids{};
    std::array<Status, 5> area_results{};
    ASSERT_TRUE(register_sim_areas(sim, area_regs, area_ids, area_results));
    EXPECT_EQ(area_results, (std::array{Status::ok, Status::invalid_input, Status::duplicate_conflict, Status::ok, Status::capacity}));
    EXPECT_EQ(sim.active_area_count, 2u);
    ASSERT_NE(find_sim_area(sim, area_ids[0]), nullptr);
    ASSERT_NE(find_sim_area(sim, area_ids[3]), nullptr);

    // Spawn 3 actors in area_a, plus invalid NaN and duplicate rejections.
    const auto c0 = make_handle(100, nw::ObjectType::creature);
    const auto c1 = make_handle(101, nw::ObjectType::player);
    const auto c2 = make_handle(102, nw::ObjectType::creature);
    const float nan_val = std::numeric_limits<float>::quiet_NaN();

    const std::array<SimActorSpawn, 5> spawns{
        SimActorSpawn{area_ids[0], c0, {1.0f, 2.0f, 0.0f}, 0.5f},
        SimActorSpawn{area_ids[0], c1, {3.0f, 4.0f, 0.0f}, 1.0f},
        SimActorSpawn{area_ids[0], c2, {5.0f, 6.0f, 0.0f}, 1.5f},
        SimActorSpawn{area_ids[0], c0, {7.0f, 8.0f, 0.0f}, 0.0f},
        SimActorSpawn{area_ids[0], make_handle(103, nw::ObjectType::creature), {nan_val, 0.0f, 0.0f}, 0.0f},
    };
    std::array<uint32_t, 5> actor_indices{};
    std::array<Status, 5> spawn_results{};
    ASSERT_TRUE(spawn_sim_actors(sim, spawns, actor_indices, spawn_results));
    EXPECT_EQ(spawn_results, (std::array{Status::ok, Status::ok, Status::ok, Status::duplicate_conflict, Status::invalid_input}));
    EXPECT_EQ(sim.active_actor_count, 3u);

    // Bind sessions 0 -> c0 and 1 -> c2 (the last actor, which will be swap-moved!).
    const std::array<SimSessionControlRequest, 3> binds{
        SimSessionControlRequest{0, area_ids[0], c0},
        SimSessionControlRequest{1, area_ids[0], c2},
        SimSessionControlRequest{99, area_ids[0], c1},
    };
    std::array<Status, 3> bind_results{};
    ASSERT_TRUE(bind_sim_sessions(sim, binds, bind_results));
    EXPECT_EQ(bind_results, (std::array{Status::ok, Status::ok, Status::invalid_session}));
    EXPECT_EQ(sim.session_controls[0].actor_index, 0u);
    EXPECT_EQ(sim.session_controls[1].actor_index, 2u);

    // Retiring an occupied area must reject explicitly.
    Status retire_status = Status::ok;
    ASSERT_TRUE(retire_sim_areas(sim, std::span{&area_ids[0], 1}, std::span{&retire_status, 1}));
    EXPECT_EQ(retire_status, Status::rejected);

    // Register a combat row for c0 so we verify despawn stops combat cleanly.
    auto* combat_row = sim.combat_scheduler.upsert(c0);
    ASSERT_NE(combat_row, nullptr);
    combat_row->active = true;

    // Despawn c0 (index 0): c2 swaps into index 0, session 0 unbinds, session 1
    // updates to index 0, and c0's combat row is removed.
    const SimActorDespawn despawn_c0{area_ids[0], c0};
    Status despawn_status = Status::invalid_input;
    ASSERT_TRUE(despawn_sim_actors(sim, std::span{&despawn_c0, 1}, std::span{&despawn_status, 1}));
    EXPECT_EQ(despawn_status, Status::ok);
    EXPECT_EQ(sim.active_actor_count, 2u);
    EXPECT_FALSE(sim.session_controls[0].bound());
    EXPECT_TRUE(sim.session_controls[1].bound());
    EXPECT_EQ(sim.session_controls[1].actor, c2);
    EXPECT_EQ(sim.session_controls[1].actor_index, 0u);
    EXPECT_EQ(sim.combat_scheduler.find(c0), nullptr);

    auto* area_state = find_sim_area(sim, area_ids[0]);
    ASSERT_NE(area_state, nullptr);
    EXPECT_EQ(area_state->poses[0].actor_index, 0u);
    EXPECT_EQ(area_state->actor_handles[0], c2);

    // Clear remaining actors and retire area_a; reusing the slot bumps generation.
    const std::array<SimActorDespawn, 2> rest{
        SimActorDespawn{area_ids[0], c1},
        SimActorDespawn{area_ids[0], c2},
    };
    std::array<Status, 2> rest_results{};
    ASSERT_TRUE(despawn_sim_actors(sim, rest, rest_results));
    EXPECT_EQ(rest_results, (std::array{Status::ok, Status::ok}));

    ASSERT_TRUE(retire_sim_areas(sim, std::span{&area_ids[0], 1}, std::span{&retire_status, 1}));
    EXPECT_EQ(retire_status, Status::ok);
    EXPECT_EQ(find_sim_area(sim, area_ids[0]), nullptr);

    const SimAreaRegistration reg_c{area_c, nw::Resref{"area_c"}};
    AreaInstanceId id_c{};
    Status reg_c_status = Status::invalid_input;
    ASSERT_TRUE(register_sim_areas(sim, std::span{&reg_c, 1}, std::span{&id_c, 1}, std::span{&reg_c_status, 1}));
    EXPECT_EQ(reg_c_status, Status::ok);
    EXPECT_EQ(id_c.slot, area_ids[0].slot);
    EXPECT_GT(id_c.generation, area_ids[0].generation);
    EXPECT_EQ(find_sim_area(sim, area_ids[0]), nullptr);
    EXPECT_NE(find_sim_area(sim, id_c), nullptr);
}

TEST(SimWorld, IdenticalSeedsAndInputsProduceIdenticalCanonicalHash)
{
    World world;
    ASSERT_TRUE(initialize_world(world, 777, 4));

    auto run_scenario = [&](uint64_t seed, uint64_t wall_origin_ns, bool reverse_spawn_order) {
        SimWorld sim;
        EXPECT_TRUE(initialize_sim_world(sim, world, RunMode::live_game, seed, wall_origin_ns, 4));

        const SimAreaRegistration reg{make_handle(1, nw::ObjectType::area), nw::Resref{"arena"}};
        AreaInstanceId area_id{};
        Status area_status{};
        EXPECT_TRUE(register_sim_areas(sim, std::span{&reg, 1}, std::span{&area_id, 1}, std::span{&area_status, 1}));

        const auto a1 = make_handle(10, nw::ObjectType::creature);
        const auto a2 = make_handle(11, nw::ObjectType::creature);
        std::array<SimActorSpawn, 2> spawns{
            SimActorSpawn{area_id, a1, {2.0f, 3.0f, 0.0f}, 0.25f},
            SimActorSpawn{area_id, a2, {8.0f, 9.0f, 0.0f}, 1.25f},
        };
        if (reverse_spawn_order) {
            std::swap(spawns[0], spawns[1]);
        }
        std::array<uint32_t, 2> indices{};
        std::array<Status, 2> spawn_status{};
        EXPECT_TRUE(spawn_sim_actors(sim, spawns, indices, spawn_status));

        // Run 60 ticks and consume RNG via SimExecutionScope.
        SimTickPlan plan;
        uint64_t wall = wall_origin_ns;
        int checksum = 0;
        for (int step = 0; step < 60; ++step) {
            wall += 16666667ULL;
            EXPECT_TRUE(advance_sim_clock(sim.clock, wall, plan));
            SimExecutionScope scope{sim};
            for (uint32_t t = 0; t < plan.tick_count; ++t) {
                checksum += nw::roll_dice(nw::DiceRoll{1, 20, 0});
            }
        }
        return std::pair{compute_sim_world_hash(sim), checksum};
    };

    const auto [hash_a, rolls_a] = run_scenario(0xfeedfaceULL, 0ULL, false);
    const auto [hash_b, rolls_b] = run_scenario(0xfeedfaceULL, 987654321000ULL, true);
    const auto [hash_c, rolls_c] = run_scenario(0xdeadbeefULL, 0ULL, false);

    EXPECT_EQ(hash_a, hash_b);
    EXPECT_EQ(rolls_a, rolls_b);
    EXPECT_NE(hash_a, hash_c);
}

} // namespace
