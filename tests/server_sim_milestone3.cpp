#include <gtest/gtest.h>

#include <nw/kernel/EventSystem.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/rules/effects.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/server/sim_scripts.hpp>
#include <nw/server/sim_triggers.hpp>
#include <nw/smalls/runtime.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {
using namespace nw::server;

void reset_kernel()
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();
}

void assign_object_tag(nw::ObjectBase* obj, nw::StringView tag)
{
    ASSERT_NE(obj, nullptr);
    const auto interned = nw::kernel::strings().intern(tag);
    obj->tag = interned;
    nw::kernel::objects().object_tag_map_.insert({interned, obj->handle()});
}

void advance_one_tick(SimRuntime& rt, SimTickStats& stats)
{
    ASSERT_TRUE(step_sim_world(rt, stats));
    ++rt.world.clock.current_tick;
}

nw::nav::NavAreaBuildSource make_two_room_source()
{
    nw::nav::NavAreaBuildSource source;
    source.surface_walkable = {0u, 1u, 0u};
    source.width = 3;
    source.height = 2;
    for (uint32_t y = 0; y < 2; ++y) {
        for (uint32_t x = 0; x < 3; ++x) {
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
    auto add_wall = [&](float x, float min_y, float max_y, uint32_t owner) {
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
        source.obstacle_owner.insert(source.obstacle_owner.end(), 2, owner);
        source.obstacle_state_count = std::max(source.obstacle_state_count, owner + 1u);
    };
    add_wall(15.0f, 0.0f, 8.0f, 0u);
    add_wall(15.0f, 12.0f, 20.0f, 0u);
    add_wall(15.0f, 8.0f, 12.0f, 1u);
    source.door_links = {
        nw::nav::NavDoorLink{.start = {13.5f, 10.0f, 0.0f}, .end = {16.5f, 10.0f, 0.0f}, .radius = 0.6f, .door_index = 0u, .side = 0u},
        nw::nav::NavDoorLink{.start = {16.5f, 10.0f, 0.0f}, .end = {13.5f, 10.0f, 0.0f}, .radius = 0.6f, .door_index = 0u, .side = 1u},
    };
    return source;
}

TEST(SimTriggers, EntersExitsStrictlyOnceAcrossSpawnBoundaryTeleportDespawnAndReentry)
{
    reset_kernel();

    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.m3_triggers", R"(
import core.object as O;

var enter_count: int = 0;
var exit_count: int = 0;
var last_trigger: object = O.invalid;
var last_actor: object = O.invalid;

fn on_enter(trig: object, actor: object) {
    enter_count += 1;
    last_trigger = trig;
    last_actor = actor;
}

fn on_exit(trig: object, actor: object) {
    exit_count += 1;
    last_trigger = trig;
    last_actor = actor;
}

fn get_enter_count(): int { return enter_count; }
fn get_exit_count(): int { return exit_count; }
fn get_last_trigger(): object { return last_trigger; }
fn get_last_actor(): object { return last_actor; }
)"),
        nullptr);

    auto& objects = nw::kernel::objects();
    auto& components = objects.components();
    auto* area = objects.make<nw::Area>();
    ASSERT_NE(area, nullptr);

    // Concave L-shaped polygon anchored at (10, 10, 0):
    // Local vertices: (0,0), (6,0), (6,2), (2,2), (2,6), (0,6)
    // World footprint covers [10..16]x[10..12] union [10..12]x[10..16];
    // concave notch (14, 14) is inside AABB [10..16]x[10..16] but OUTSIDE polygon.
    auto* trig = objects.make<nw::Trigger>();
    ASSERT_NE(trig, nullptr);
    area->triggers.push_back(trig);
    components.set_area(trig->handle(), area->handle().id);
    components.set_position(trig->handle(), {10.0f, 10.0f, 0.0f});
    const std::array<glm::vec3, 6> l_shape = {{
        {0.0f, 0.0f, 0.0f},
        {6.0f, 0.0f, 0.0f},
        {6.0f, 2.0f, 0.0f},
        {2.0f, 2.0f, 0.0f},
        {2.0f, 6.0f, 0.0f},
        {0.0f, 6.0f, 0.0f},
    }};
    ASSERT_TRUE(components.set_geometry(trig->handle(), l_shape));

    // Degenerate 2-point trigger must be explicitly rejected without crashing.
    auto* bad_trig = objects.make<nw::Trigger>();
    ASSERT_NE(bad_trig, nullptr);
    area->triggers.push_back(bad_trig);
    components.set_area(bad_trig->handle(), area->handle().id);
    components.set_position(bad_trig->handle(), {0.0f, 0.0f, 0.0f});
    const std::array<glm::vec3, 2> bad_pts = {{{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}}};
    ASSERT_TRUE(components.set_geometry(bad_trig->handle(), bad_pts));

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 101, 4));
    SimRuntime sim;
    ASSERT_TRUE(initialize_sim_runtime(sim, world_meta, RunMode::live_game, 0x3001ULL, 0));

    const SimAreaRegistration area_reg{.area_handle = area->handle(), .template_resref = nw::Resref{"trig_area"}};
    AreaInstanceId area_id{};
    Status reg_status{};
    ASSERT_TRUE(register_sim_areas(sim.world, {&area_reg, 1}, {&area_id, 1}, {&reg_status, 1}));
    ASSERT_EQ(reg_status, Status::ok);

    ASSERT_EQ(sync_sim_area_triggers(sim, {&area_id, 1}), 1u);
    ASSERT_EQ(sim.area_triggers[area_id.slot].triggers.size(), 1u); // Degenerate trigger rejected

    sim.script_overrides[trig->handle().to_ull()] = SimObjectScripts{
        .on_enter = "test.m3_triggers:on_enter",
        .on_exit = "test.m3_triggers:on_exit",
    };

    auto* cre = objects.make<nw::Creature>();
    ASSERT_NE(cre, nullptr);
    components.set_area(cre->handle(), area->handle().id);
    // Spawn directly inside the polygon at (11, 11, 0)
    components.set_position(cre->handle(), {11.0f, 11.0f, 0.0f});

    const SimActorSpawn spawn{.area = area_id, .actor = cre->handle(), .position = {11.0f, 11.0f, 0.0f}};
    uint32_t actor_idx = sim_invalid_slot;
    Status spawn_status{};
    ASSERT_TRUE(spawn_sim_actors(sim.world, {&spawn, 1}, {&actor_idx, 1}, {&spawn_status, 1}));
    ASSERT_EQ(spawn_status, Status::ok);

    auto read_int = [&](nw::StringView fn_name) -> int32_t {
        auto r = smalls_rt.execute_script("test.m3_triggers", fn_name, {});
        EXPECT_TRUE(r.ok()) << r.error_message;
        return r.value.data.ival;
    };

    SimTickStats stats{};
    // Tick 0: spawn-inside fires enter strictly once.
    advance_one_tick(sim, stats);
    EXPECT_EQ(stats.triggers.enters, 1u);
    EXPECT_EQ(stats.triggers.exits, 0u);
    EXPECT_EQ(read_int("get_enter_count"), 1);
    EXPECT_EQ(read_int("get_exit_count"), 0);

    // Tick 1: staying inside fires nothing.
    advance_one_tick(sim, stats);
    EXPECT_EQ(stats.triggers.enters, 0u);
    EXPECT_EQ(stats.triggers.exits, 0u);
    EXPECT_EQ(read_int("get_enter_count"), 1);

    // Tick 2: standing exactly on polygon boundary edge (16.0, 11.0) remains inside.
    components.set_position(cre->handle(), {16.0f, 11.0f, 0.0f});
    advance_one_tick(sim, stats);
    EXPECT_EQ(stats.triggers.enters, 0u);
    EXPECT_EQ(stats.triggers.exits, 0u);

    // Tick 3: move into concave notch (14.0, 14.0) — inside AABB, outside L-polygon -> exit once!
    components.set_position(cre->handle(), {14.0f, 14.0f, 0.0f});
    advance_one_tick(sim, stats);
    EXPECT_EQ(stats.triggers.enters, 0u);
    EXPECT_EQ(stats.triggers.exits, 1u);
    EXPECT_EQ(read_int("get_exit_count"), 1);

    // Tick 4: stay in concave notch -> no duplicate exit.
    advance_one_tick(sim, stats);
    EXPECT_EQ(stats.triggers.enters, 0u);
    EXPECT_EQ(stats.triggers.exits, 0u);
    EXPECT_EQ(read_int("get_exit_count"), 1);

    // Tick 5: re-enter upper arm (11.0, 15.0) -> enter fires once again.
    components.set_position(cre->handle(), {11.0f, 15.0f, 0.0f});
    advance_one_tick(sim, stats);
    EXPECT_EQ(stats.triggers.enters, 1u);
    EXPECT_EQ(stats.triggers.exits, 0u);
    EXPECT_EQ(read_int("get_enter_count"), 2);

    // Tick 6: teleport far outside (50.0, 50.0) -> exit fires once.
    components.set_position(cre->handle(), {50.0f, 50.0f, 0.0f});
    advance_one_tick(sim, stats);
    EXPECT_EQ(stats.triggers.enters, 0u);
    EXPECT_EQ(stats.triggers.exits, 1u);
    EXPECT_EQ(read_int("get_exit_count"), 2);

    // Tick 7: re-enter (11.0, 11.0), then Tick 8: despawn while inside -> exit fires once!
    components.set_position(cre->handle(), {11.0f, 11.0f, 0.0f});
    advance_one_tick(sim, stats);
    EXPECT_EQ(read_int("get_enter_count"), 3);

    const SimActorDespawn despawn{.area = area_id, .actor = cre->handle()};
    Status despawn_status{};
    ASSERT_TRUE(despawn_sim_actors(sim.world, {&despawn, 1}, {&despawn_status, 1}));
    ASSERT_EQ(despawn_status, Status::ok);

    advance_one_tick(sim, stats);
    EXPECT_EQ(stats.triggers.enters, 0u);
    EXPECT_EQ(stats.triggers.exits, 1u);
    EXPECT_EQ(read_int("get_exit_count"), 3);

    // Tick 9: remains empty -> zero crossings.
    advance_one_tick(sim, stats);
    EXPECT_EQ(stats.triggers.enters, 0u);
    EXPECT_EQ(stats.triggers.exits, 0u);
    EXPECT_EQ(read_int("get_exit_count"), 3);
}

TEST(SimScripts, DelayedClosuresKeepSharedCapturesAndRunInDeadlineOrder)
{
    reset_kernel();
    auto& rt = nw::kernel::runtime();
    ASSERT_TRUE(rt.load_module_from_source("test.delay", R"(
import core.time as Time;
var order: int = 0;
fn read(): int { return order; }
fn schedule(ticks: int): bool {
    var count = 0;
    var bump = fn() { count += 1; };
    return Time.delay_ticks(ticks, fn() {
        bump();
        order = order * 10 + count;
        assert(Time.delay_ticks(0, fn() { order = order * 10 + 4; }));
    }) && Time.delay_ticks(ticks, fn() {
        count += 1;
        order = order * 10 + count;
    }) && Time.delay_ticks(1, fn() { order = order * 10 + 3; });
}
)"));
    World world;
    ASSERT_TRUE(initialize_world(world, 101, 1));
    SimRuntime sim;
    ASSERT_TRUE(initialize_sim_runtime(sim, world, RunMode::live_game, 1, 0));
    const auto schedule = [&](int ticks) {
        auto res = rt.execute_script("test.delay", "schedule", {nw::smalls::Value::make_int(ticks)});
        EXPECT_TRUE(res.ok()) << res.error_message;
        return res.ok() && res.value.data.bval;
    };
    const auto roots = rt.pinned_root_count();
    EXPECT_FALSE(schedule(1));
    {
        SimExecutionScope scope{sim.world};
        EXPECT_FALSE(schedule(-1));
        sim.world.clock.current_tick = UINT64_MAX;
        EXPECT_FALSE(schedule(0));
        sim.world.clock.current_tick = 0;
        ASSERT_TRUE(schedule(2));
    }
    EXPECT_EQ(rt.pinned_root_count(), roots + 3);
    rt.gc()->collect_minor();
    rt.gc()->collect_major();

    SimTickStats stats;
    sim.world.clock.paused = true;
    EXPECT_FALSE(step_sim_world(sim, stats));
    sim.world.clock.paused = false;
    for (const auto expected : {0, 3, 312, 3124, 3124}) {
        advance_one_tick(sim, stats);
        const auto value = rt.execute_script("test.delay", "read");
        ASSERT_TRUE(value.ok()) << value.error_message;
        EXPECT_EQ(value.value.data.ival, expected);
    }
    EXPECT_EQ(rt.pinned_root_count(), roots);
}

TEST(SimScripts, DelayedClosuresRejectNullAndFrameBoundCaptures)
{
    reset_kernel();
    auto& rt = nw::kernel::runtime();
    ASSERT_TRUE(rt.load_module_from_source("test.delay_storage", R"(
import core.time as Time;
import nwn1.propsets as P;
[[value_type]] type Local { number: int; };
fn schedule(cre: Creature): bool {
    var empty: fn();
    var local = Local { number = 5 };
    var health = get_propset!(P.CreatureHealth)(cre);
    if (Time.delay_ticks(1, empty)) { return false; }
    if (Time.delay_ticks(1, fn() { assert(local.number == 5); })) { return false; }
    if (Time.delay_ticks(1, fn() { assert(health.hp_current >= 0); })) { return false; }
    // The inner closure escapes indirectly. Reading its frame offset must fail safely.
    var read = fn(): int { return local.number; };
    if (!Time.delay_ticks(1, fn() { assert(read() == 5); })) { return false; }
    var amount = local.number;
    return Time.delay_ticks(1, fn() { assert(amount == 5); });
}
)"));
    World world;
    ASSERT_TRUE(initialize_world(world, 101, 1));
    SimRuntime sim;
    ASSERT_TRUE(initialize_sim_runtime(sim, world, RunMode::live_game, 1, 0));
    auto* actor = nw::kernel::objects().make<nw::Creature>();
    ASSERT_TRUE(actor);
    auto arg = nw::smalls::Value::make_object(actor->handle());
    arg.type_id = rt.object_subtype_for_tag(nw::ObjectType::creature);
    const auto roots = rt.pinned_root_count();
    {
        SimExecutionScope scope{sim.world};
        const auto result = rt.execute_script("test.delay_storage", "schedule", {arg});
        ASSERT_TRUE(result.ok()) << result.error_message;
        ASSERT_TRUE(result.value.data.bval);
    }
    EXPECT_EQ(rt.pinned_root_count(), roots + 2);
    sim.world.clock.current_tick = 1;
    SimTickStats stats;
    advance_one_tick(sim, stats);
    EXPECT_EQ(stats.scripts.errors, 1u);
    EXPECT_EQ(stats.scripts.succeeded, 1u);
    EXPECT_EQ(rt.pinned_root_count(), roots);
}

TEST(SimScripts, DelayedClosuresRespectGasAndReleaseFailedCallbacks)
{
    reset_kernel();
    auto& rt = nw::kernel::runtime();
    ASSERT_TRUE(rt.load_module_from_source("test.delay_gas", R"(
import core.time as Time;
var calls: int = 0;
fn schedule() {
    assert(Time.delay_ticks(0, fn() { for (var i = 0; i < 1000000; i += 1) { calls += 1; } }));
    assert(Time.delay_ticks(0, fn() { panic("expected timer failure"); }));
    assert(Time.delay_ticks(0, fn() { calls = 42; }));
}
fn read(): int { return calls; }
)"));
    World world;
    ASSERT_TRUE(initialize_world(world, 101, 1));
    SimRuntime sim;
    ASSERT_TRUE(initialize_sim_runtime(sim, world, RunMode::live_game, 1, 0));
    const auto roots = rt.pinned_root_count();
    {
        SimExecutionScope scope{sim.world};
        const auto scheduled = rt.execute_script("test.delay_gas", "schedule");
        ASSERT_TRUE(scheduled.ok()) << scheduled.error_message;
    }
    sim.world.clock.current_tick = 1;
    sim.script_budget.per_call_gas_limit = 100;
    sim.script_budget.per_tick_gas_budget = 125;
    SimScriptTickStats scripts{.total_gas_used = 25};
    dispatch_delayed_commands(sim, scripts);
    EXPECT_EQ(scripts.gas_exhausted, 1u);
    EXPECT_EQ(scripts.dispatched, 1u);
    EXPECT_EQ(scripts.total_gas_used, 125u);
    EXPECT_EQ(rt.pinned_root_count(), roots + 2);

    // Damage and death hooks run after arrivals and must share their tick budget.
    const std::array calls{SimScriptCall{.module = "test.delay_gas", .function = "read"}};
    std::array<SimScriptStatus, 1> statuses{};
    ASSERT_TRUE(dispatch_sim_scripts(rt, sim.script_budget, calls, statuses, scripts));
    EXPECT_EQ(statuses[0], SimScriptStatus::tick_budget_exhausted);
    EXPECT_EQ(scripts.dispatched, 1u);
    EXPECT_EQ(scripts.total_gas_used, 125u);

    ++sim.world.clock.current_tick;
    SimTickStats stats;
    advance_one_tick(sim, stats);
    EXPECT_EQ(stats.scripts.errors, 1u);
    EXPECT_EQ(stats.scripts.succeeded, 1u);
    EXPECT_EQ(rt.execute_script("test.delay_gas", "read").value.data.ival, 42);
    EXPECT_EQ(rt.pinned_root_count(), roots);
}

TEST(SimScripts, DelayedClosuresStayInTheirWorldAndExpireBeforeEviction)
{
    reset_kernel();
    auto& rt = nw::kernel::runtime();
    ASSERT_TRUE(rt.load_module_from_source("test.delay_worlds", R"(
import core.time as Time;
var calls: int = 0;
fn schedule(n: int): bool {
    return Time.delay_ticks(1, fn() { calls += n; });
}
fn read(): int { return calls; }
)"));
    World world;
    ASSERT_TRUE(initialize_world(world, 101, 1));
    SimRuntime live;
    ASSERT_TRUE(initialize_sim_runtime(live, world, RunMode::live_game, 1, 0));
    const auto roots = rt.pinned_root_count();
    const auto schedule = [&](int n) {
        auto result = rt.execute_script("test.delay_worlds", "schedule", {nw::smalls::Value::make_int(n)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_TRUE(result.value.data.bval);
    };
    {
        SimExecutionScope scope{live.world};
        schedule(1);
        {
            SimRuntime other;
            ASSERT_TRUE(initialize_sim_runtime(other, world, RunMode::live_game, 2, 0));
            SimExecutionScope nested{other.world};
            schedule(10);
            EXPECT_EQ(rt.pinned_root_count(), roots + 2);
        }
        EXPECT_EQ(rt.pinned_root_count(), roots + 1);
        schedule(2);
    }
    live.world.clock.current_tick = 1;
    SimTickStats stats;
    advance_one_tick(live, stats);
    EXPECT_EQ(rt.execute_script("test.delay_worlds", "read").value.data.ival, 3);
    {
        SimExecutionScope scope{live.world};
        schedule(4);
    }
    EXPECT_FALSE(rt.evict_module("test.missing"));
    EXPECT_EQ(rt.pinned_root_count(), roots + 1);
    ASSERT_TRUE(rt.evict_module("test.delay_worlds"));
    EXPECT_EQ(rt.pinned_root_count(), roots);
    advance_one_tick(live, stats);
    EXPECT_EQ(stats.scripts.dispatched, 0u);

    // A replacement module can schedule fresh work, and the VM may exit first.
    ASSERT_TRUE(rt.load_module_from_source("test.delay_worlds", R"(
import core.time as Time;
fn schedule(n: int): bool { return Time.delay_ticks(n, fn() { panic("retired VM"); }); }
)"));
    {
        SimExecutionScope scope{live.world};
        schedule(1);
    }
    ASSERT_EQ(live.world.delayed_commands->size(), 1u);
    nw::kernel::services().shutdown();
    EXPECT_EQ(live.world.delayed_commands->size(), 0u);
}

TEST(SimScripts, DelayedQueueRejectsExcessWorkWithoutLeakingCaptures)
{
    reset_kernel();
    auto& rt = nw::kernel::runtime();
    ASSERT_TRUE(rt.load_module_from_source("test.delay_batch", R"(
import core.time as Time;
var count: int = 0;
fn arm(n: int, amount: int): int {
    for (var i = 0; i < n; i += 1) {
        if (!Time.delay_ticks(1, fn() { count += amount; })) { return i; }
    }
    return n;
}
fn read(): int { return count; }
)"));
    World world;
    ASSERT_TRUE(initialize_world(world, 101, 1));
    SimRuntime sim;
    ASSERT_TRUE(initialize_sim_runtime(sim, world, RunMode::live_game, 1, 0));
    const auto roots = rt.pinned_root_count();
    constexpr int capacity = nw::smalls::DelayedCommands::capacity;
    using nw::smalls::Value;
    {
        SimExecutionScope scope{sim.world};
        const auto result = rt.execute_script("test.delay_batch", "arm",
            {Value::make_int(capacity + 1), Value::make_int(1)}, 1'000'000);
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_EQ(result.value.data.ival, capacity);
    }
    ASSERT_EQ(rt.pinned_root_count(), roots + capacity);
    rt.gc()->collect_major();
    const auto retained = rt.heap_.young_bytes() + rt.heap_.old_bytes();
    sim.world.clock.current_tick = 1;
    SimScriptTickStats stats;
    const auto start = std::chrono::steady_clock::now();
    dispatch_delayed_commands(sim, stats);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_EQ(stats.succeeded, capacity);
    EXPECT_EQ(rt.pinned_root_count(), roots);
    EXPECT_EQ(rt.execute_script("test.delay_batch", "read").value.data.ival, capacity);
    rt.gc()->collect_major();
    const auto remaining = rt.heap_.young_bytes() + rt.heap_.old_bytes();
    std::cout << "[SimScripts] " << stats.succeeded << " delayed calls, "
              << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
              << " us, VM heap delta " << int64_t(retained) - int64_t(remaining) << " bytes\n";
}

TEST(SimScripts, RunawayInfiniteLoopTerminatesAtGasLimitWithoutStarvingOtherActors)
{
    reset_kernel();

    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.m3_gas", R"(
var good_runs: int = 0;

fn runaway(self: object) {
    var acc = 0;
    for (var i = 0; i < 1000000000; i += 1) {
        acc += i;
    }
}

fn good_actor(self: object) {
    good_runs += 1;
}

fn get_good_runs(): int {
    return good_runs;
}
)"),
        nullptr);

    SimScriptBudget budget;
    budget.per_call_gas_limit = 2000;
    budget.per_tick_gas_budget = 20000;

    const std::array<SimScriptCall, 5> calls = {{
        SimScriptCall{.module = "test.m3_gas", .function = "good_actor", .kind = SimScriptKind::creature_heartbeat},
        SimScriptCall{.module = "test.m3_gas", .function = "runaway", .kind = SimScriptKind::creature_heartbeat},
        SimScriptCall{.module = "test.m3_gas", .function = "good_actor", .kind = SimScriptKind::creature_heartbeat},
        SimScriptCall{.module = "test.m3_gas", .function = "runaway", .kind = SimScriptKind::creature_heartbeat},
        SimScriptCall{.module = "test.m3_gas", .function = "good_actor", .kind = SimScriptKind::creature_heartbeat},
    }};
    std::array<SimScriptStatus, 5> statuses{};
    SimScriptTickStats stats{};
    ASSERT_TRUE(dispatch_sim_scripts(smalls_rt, budget, calls, statuses, stats));

    EXPECT_EQ(statuses[0], SimScriptStatus::ok);
    EXPECT_EQ(statuses[1], SimScriptStatus::gas_exhausted);
    EXPECT_EQ(statuses[2], SimScriptStatus::ok);
    EXPECT_EQ(statuses[3], SimScriptStatus::gas_exhausted);
    EXPECT_EQ(statuses[4], SimScriptStatus::ok);

    EXPECT_EQ(stats.dispatched, 5u);
    EXPECT_EQ(stats.succeeded, 3u);
    EXPECT_EQ(stats.gas_exhausted, 2u);
    EXPECT_EQ(stats.errors, 0u);
    EXPECT_EQ(stats.skipped_budget, 0u);
    EXPECT_LE(stats.total_gas_used, budget.per_tick_gas_budget);

    auto r = smalls_rt.execute_script("test.m3_gas", "get_good_runs", {});
    ASSERT_TRUE(r.ok()) << r.error_message;
    EXPECT_EQ(r.value.data.ival, 3);

    // Tight per-tick budget: runaway exhausts tick budget and skips tail calls cleanly.
    SimScriptBudget tight_budget;
    tight_budget.per_call_gas_limit = 2000;
    tight_budget.per_tick_gas_budget = 1500;
    std::array<SimScriptStatus, 2> tight_statuses{};
    const std::array<SimScriptCall, 2> tight_calls = {{
        SimScriptCall{.module = "test.m3_gas", .function = "runaway"},
        SimScriptCall{.module = "test.m3_gas", .function = "good_actor"},
    }};
    SimScriptTickStats tight_stats{};
    ASSERT_TRUE(dispatch_sim_scripts(smalls_rt, tight_budget, tight_calls, tight_statuses, tight_stats));
    EXPECT_EQ(tight_statuses[0], SimScriptStatus::gas_exhausted);
    EXPECT_EQ(tight_statuses[1], SimScriptStatus::tick_budget_exhausted);
    EXPECT_EQ(tight_stats.skipped_budget, 1u);
}

TEST(SimScripts, StaggeredHeartbeatsSpreadAcrossIntervalAndMeasureDispatchOverhead)
{
    reset_kernel();

    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.m3_hb", R"(
var area_beats: int = 0;
var creature_beats: int = 0;
var trigger_beats: int = 0;
var rule_sum: int = 0;

fn on_area_hb(self: object) {
    area_beats += 1;
}

fn on_creature_hb(self: object) {
    creature_beats += 1;
}

fn on_trigger_hb(self: object) {
    trigger_beats += 1;
}

fn on_rule_work(self: object) {
    var s = 0;
    for (var i = 0; i < 64; i += 1) {
        s += (i * 3) % 17;
    }
    rule_sum += s;
}

fn get_area_beats(): int { return area_beats; }
fn get_creature_beats(): int { return creature_beats; }
fn get_trigger_beats(): int { return trigger_beats; }
)"),
        nullptr);

    auto& objects = nw::kernel::objects();
    auto& components = objects.components();
    auto* area = objects.make<nw::Area>();
    ASSERT_NE(area, nullptr);

    auto* trig = objects.make<nw::Trigger>();
    ASSERT_NE(trig, nullptr);
    area->triggers.push_back(trig);
    components.set_area(trig->handle(), area->handle().id);
    components.set_position(trig->handle(), {0.0f, 0.0f, 0.0f});
    const std::array<glm::vec3, 3> tri = {{{0.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f}}};
    ASSERT_TRUE(components.set_geometry(trig->handle(), tri));

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 202, 4));
    SimRuntime sim;
    ASSERT_TRUE(initialize_sim_runtime(sim, world_meta, RunMode::live_game, 0x3002ULL, 0));
    sim.script_budget.heartbeat_interval_ticks = 36;

    const SimAreaRegistration area_reg{.area_handle = area->handle(), .template_resref = nw::Resref{"hb_area"}};
    AreaInstanceId area_id{};
    Status reg_status{};
    ASSERT_TRUE(register_sim_areas(sim.world, {&area_reg, 1}, {&area_id, 1}, {&reg_status, 1}));
    ASSERT_EQ(reg_status, Status::ok);
    ASSERT_EQ(sync_sim_area_triggers(sim, {&area_id, 1}), 1u);

    sim.script_overrides[area->handle().to_ull()] = SimObjectScripts{.on_heartbeat = "test.m3_hb:on_area_hb"};
    sim.script_overrides[trig->handle().to_ull()] = SimObjectScripts{.on_heartbeat = "test.m3_hb:on_trigger_hb"};

    constexpr size_t creature_count = 72; // Exactly 2 per tick across 36-tick interval
    std::vector<SimActorSpawn> spawns(creature_count);
    std::vector<uint32_t> indices(creature_count);
    std::vector<Status> statuses(creature_count);
    for (size_t i = 0; i < creature_count; ++i) {
        auto* c = objects.make<nw::Creature>();
        ASSERT_NE(c, nullptr);
        components.set_area(c->handle(), area->handle().id);
        components.set_position(c->handle(), {20.0f + static_cast<float>(i), 20.0f, 0.0f});
        spawns[i] = SimActorSpawn{.area = area_id, .actor = c->handle(), .position = {20.0f + static_cast<float>(i), 20.0f, 0.0f}};
        sim.script_overrides[c->handle().to_ull()] = SimObjectScripts{.on_heartbeat = "test.m3_hb:on_creature_hb"};
    }
    ASSERT_TRUE(spawn_sim_actors(sim.world, spawns, indices, statuses));

    size_t max_hb_in_one_tick = 0;
    size_t min_hb_in_one_tick = std::numeric_limits<size_t>::max();
    for (uint32_t t = 0; t < 36; ++t) {
        SimTickStats stats{};
        advance_one_tick(sim, stats);
        max_hb_in_one_tick = std::max(max_hb_in_one_tick, stats.heartbeats_scheduled);
        min_hb_in_one_tick = std::min(min_hb_in_one_tick, stats.heartbeats_scheduled);
    }

    // Tick 0 runs area(1) + trigger(1) + 2 creatures = 4; all other ticks run strictly 2 creatures.
    EXPECT_EQ(min_hb_in_one_tick, 2u);
    EXPECT_EQ(max_hb_in_one_tick, 4u);

    auto read_int = [&](nw::StringView fn_name) -> int32_t {
        auto r = smalls_rt.execute_script("test.m3_hb", fn_name, {});
        EXPECT_TRUE(r.ok()) << r.error_message;
        return r.value.data.ival;
    };
    EXPECT_EQ(read_int("get_area_beats"), 1);
    EXPECT_EQ(read_int("get_trigger_beats"), 1);
    EXPECT_EQ(read_int("get_creature_beats"), 72);

    // Measure script dispatch overhead vs VM execution time over 1000 calls.
    constexpr size_t bench_n = 1000;
    std::vector<SimScriptCall> light_calls(bench_n, SimScriptCall{.module = "test.m3_hb", .function = "on_creature_hb"});
    std::vector<SimScriptCall> rule_calls(bench_n, SimScriptCall{.module = "test.m3_hb", .function = "on_rule_work"});
    std::vector<SimScriptStatus> bench_statuses(bench_n);
    SimScriptBudget bench_budget;
    bench_budget.per_call_gas_limit = 50'000;
    bench_budget.per_tick_gas_budget = 50'000'000;

    SimScriptTickStats light_stats{};
    SimScriptTickStats rule_stats{};
    ASSERT_TRUE(dispatch_sim_scripts(smalls_rt, bench_budget, light_calls, bench_statuses, light_stats));
    ASSERT_TRUE(dispatch_sim_scripts(smalls_rt, bench_budget, rule_calls, bench_statuses, rule_stats));
    EXPECT_EQ(light_stats.succeeded, bench_n);
    EXPECT_EQ(rule_stats.succeeded, bench_n);

    std::cout << "[SimScripts] 1000x lightweight script: dispatch_overhead="
              << (static_cast<double>(light_stats.dispatch_overhead_ns) / static_cast<double>(bench_n))
              << " ns/call, vm_exec="
              << (static_cast<double>(light_stats.vm_exec_ns) / static_cast<double>(bench_n))
              << " ns/call\n";
    std::cout << "[SimScripts] 1000x rule-loop script:   dispatch_overhead="
              << (static_cast<double>(rule_stats.dispatch_overhead_ns) / static_cast<double>(bench_n))
              << " ns/call, vm_exec="
              << (static_cast<double>(rule_stats.vm_exec_ns) / static_cast<double>(bench_n))
              << " ns/call\n";
}

TEST(SimEffects, RepeatingWoundingPoisonDiseaseTickDeterministicallyAndStopOnExpiryOrRemoval)
{
    reset_kernel();

    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.m3_effects", R"(
import core.array as arr;
import core.object as O;
import core.effects as eff;
import nwn1.constants as Const;
import nwn1.creature as NCre;
import nwn1.effects as NEff;
import nwn1.hitpoints as HP;
from nwn1.propsets import { CreatureHealth, CreatureStats };

fn validate_registry_problems(): int {
    return arr.len(NEff.validate());
}

fn setup_creature(cre: Creature, hp: int, str_score: int, con_score: int) {
    var health = get_propset!(CreatureHealth)(cre);
    health.hp_base_for_max = hp;
    health.hp_max = hp;
    health.hp_current = hp;
    var stats = get_propset!(CreatureStats)(cre);
    stats.abilities[0] = str_score;
    stats.abilities[2] = con_score;
    HP.initialize_creature_health(cre);
}

fn apply_wounding(cre: Creature, dmg: int, duration: float, interval: float): eff.Effect {
    var e = NEff.wounding(dmg, duration, interval);
    O.apply_effect(cre, e);
    return e;
}

fn apply_poison(cre: Creature, abil_dmg: int, hp_dmg: int, duration: float, interval: float): eff.Effect {
    var e = NEff.poison(Const.ability_constitution, abil_dmg, hp_dmg, duration, interval);
    O.apply_effect(cre, e);
    return e;
}

fn apply_disease(cre: Creature, abil_dmg: int, hp_dmg: int, duration: float, interval: float): eff.Effect {
    var e = NEff.disease(Const.ability_strength, abil_dmg, hp_dmg, duration, interval);
    O.apply_effect(cre, e);
    return e;
}

fn get_hp(cre: Creature): int {
    return HP.get_current_hitpoints(cre);
}

fn get_str(cre: Creature): int {
    return NCre.get_ability_score(cre, Const.ability_strength, false);
}

fn get_con(cre: Creature): int {
    return NCre.get_ability_score(cre, Const.ability_constitution, false);
}
)"),
        nullptr);

    auto val_res = smalls_rt.execute_script("test.m3_effects", "validate_registry_problems", {});
    ASSERT_TRUE(val_res.ok()) << val_res.error_message;
    EXPECT_EQ(val_res.value.data.ival, 0);

    auto& objects = nw::kernel::objects();
    auto* area = objects.make<nw::Area>();
    auto* cre_wound = objects.make<nw::Creature>();
    auto* cre_poison = objects.make<nw::Creature>();
    auto* cre_disease = objects.make<nw::Creature>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(cre_wound, nullptr);
    ASSERT_NE(cre_poison, nullptr);
    ASSERT_NE(cre_disease, nullptr);

    auto make_cre_arg = [&](nw::Creature* c) {
        auto v = nw::smalls::Value::make_object(c->handle());
        v.type_id = smalls_rt.object_subtype_for_tag(nw::ObjectType::creature);
        return v;
    };

    for (auto* c : {cre_wound, cre_poison, cre_disease}) {
        auto r = smalls_rt.execute_script("test.m3_effects", "setup_creature",
            {make_cre_arg(c), nw::smalls::Value::make_int(50), nw::smalls::Value::make_int(14), nw::smalls::Value::make_int(14)});
        ASSERT_TRUE(r.ok()) << r.error_message;
    }

    auto get_int_for = [&](nw::StringView fn, nw::Creature* c) -> int32_t {
        auto r = smalls_rt.execute_script("test.m3_effects", fn, {make_cre_arg(c)});
        EXPECT_TRUE(r.ok()) << r.error_message;
        return r.value.data.ival;
    };

    const int32_t wound_hp0 = get_int_for("get_hp", cre_wound);
    const int32_t poison_hp0 = get_int_for("get_hp", cre_poison);
    const int32_t poison_con0 = get_int_for("get_con", cre_poison);
    const int32_t disease_hp0 = get_int_for("get_hp", cre_disease);
    const int32_t disease_str0 = get_int_for("get_str", cre_disease);
    ASSERT_GT(wound_hp0, 20);
    ASSERT_GE(poison_con0, 14);
    ASSERT_GE(disease_str0, 14);

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 303, 4));
    SimRuntime sim;
    ASSERT_TRUE(initialize_sim_runtime(sim, world_meta, RunMode::live_game, 0x3003ULL, 0));

    const SimAreaRegistration area_reg{.area_handle = area->handle(), .template_resref = nw::Resref{"eff_area"}};
    AreaInstanceId area_id{};
    Status reg_status{};
    ASSERT_TRUE(register_sim_areas(sim.world, {&area_reg, 1}, {&area_id, 1}, {&reg_status, 1}));
    ASSERT_EQ(reg_status, Status::ok);

    // Apply Wounding (4 dmg/sec for 3.0s = 3 ticks -> -12 HP),
    // Poison (-2 CON + 3 HP/sec for 2.0s = 2 ticks -> -4 CON, -6 HP),
    // Disease (-1 STR + 5 HP/sec for 5.0s, removed early at tick 70 -> 1 tick -> -1 STR, -5 HP).
    auto w_res = smalls_rt.execute_script("test.m3_effects", "apply_wounding",
        {make_cre_arg(cre_wound), nw::smalls::Value::make_int(4), nw::smalls::Value::make_float(3.0f), nw::smalls::Value::make_float(1.0f)});
    ASSERT_TRUE(w_res.ok()) << w_res.error_message;

    auto p_res = smalls_rt.execute_script("test.m3_effects", "apply_poison",
        {make_cre_arg(cre_poison), nw::smalls::Value::make_int(2), nw::smalls::Value::make_int(3),
            nw::smalls::Value::make_float(2.0f), nw::smalls::Value::make_float(1.0f)});
    ASSERT_TRUE(p_res.ok()) << p_res.error_message;

    auto d_res = smalls_rt.execute_script("test.m3_effects", "apply_disease",
        {make_cre_arg(cre_disease), nw::smalls::Value::make_int(1), nw::smalls::Value::make_int(5),
            nw::smalls::Value::make_float(5.0f), nw::smalls::Value::make_float(1.0f)});
    ASSERT_TRUE(d_res.ok()) << d_res.error_message;
    const nw::TypedHandle* disease_handle = smalls_rt.get_handle(d_res.value.data.hptr);
    ASSERT_NE(disease_handle, nullptr);
    nw::Effect* disease_eff = nw::kernel::effects().get(*disease_handle);
    ASSERT_NE(disease_eff, nullptr);

    SimTickStats stats{};
    // Step ticks 1..60 (1.0s): first tick fires for all three.
    for (int t = 0; t < 60; ++t) {
        advance_one_tick(sim, stats);
    }
    EXPECT_EQ(get_int_for("get_hp", cre_wound), wound_hp0 - 4);
    EXPECT_EQ(get_int_for("get_hp", cre_poison), poison_hp0 - 3);
    EXPECT_EQ(get_int_for("get_con", cre_poison), poison_con0 - 2);
    EXPECT_EQ(get_int_for("get_hp", cre_disease), disease_hp0 - 5);
    EXPECT_EQ(get_int_for("get_str", cre_disease), disease_str0 - 1);

    // Step 10 ticks, then explicitly remove disease before its 2nd tick at tick 120.
    for (int t = 0; t < 10; ++t) {
        advance_one_tick(sim, stats);
    }
    ASSERT_TRUE(nw::kernel::effects().remove_from(cre_disease, disease_eff));
    nw::kernel::effects().destroy(disease_eff);

    // Step to tick 120 (2.0s): wounding 2nd tick, poison 2nd tick + expiry, disease does NOT tick!
    for (int t = 0; t < 50; ++t) {
        advance_one_tick(sim, stats);
    }
    EXPECT_EQ(get_int_for("get_hp", cre_wound), wound_hp0 - 8);
    EXPECT_EQ(get_int_for("get_hp", cre_poison), poison_hp0 - 6);
    EXPECT_EQ(get_int_for("get_con", cre_poison), poison_con0 - 4);
    EXPECT_EQ(get_int_for("get_hp", cre_disease), disease_hp0 - 5);
    EXPECT_EQ(get_int_for("get_str", cre_disease), disease_str0 - 1);

    // Step to tick 180 (3.0s): wounding 3rd tick + expiry, poison stays frozen!
    for (int t = 0; t < 60; ++t) {
        advance_one_tick(sim, stats);
    }
    EXPECT_EQ(get_int_for("get_hp", cre_wound), wound_hp0 - 12);
    EXPECT_EQ(get_int_for("get_hp", cre_poison), poison_hp0 - 6);
    EXPECT_EQ(get_int_for("get_con", cre_poison), poison_con0 - 4);

    // Step another 120 ticks (to 5.0s): all expired/removed, zero further ticks!
    for (int t = 0; t < 120; ++t) {
        advance_one_tick(sim, stats);
    }
    EXPECT_EQ(get_int_for("get_hp", cre_wound), wound_hp0 - 12);
    EXPECT_EQ(get_int_for("get_hp", cre_poison), poison_hp0 - 6);
    EXPECT_EQ(get_int_for("get_con", cre_poison), poison_con0 - 4);
    EXPECT_EQ(get_int_for("get_hp", cre_disease), disease_hp0 - 5);
    EXPECT_EQ(get_int_for("get_str", cre_disease), disease_str0 - 1);
}

TEST(SimMultiInstance, TwoInstancesOfSameTemplateIsolateActorsDoorsTriggersSpatialAndTags)
{
    reset_kernel();

    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.m3_multi", R"(
import core.area as Area;
import core.array as arr;

fn find_tag(a: Area, tag: string): object {
    return Area.find_by_tag(a, tag, 0);
}

fn count_tag(a: Area, tag: string): int {
    return arr.len(Area.objects_by_tag(a, tag));
}

fn count_creatures_near(a: Area, x: float, y: float, r: float): int {
    return arr.len(Area.creatures_within(a, x, y, 0.0, r));
}
)"),
        nullptr);

    auto& objects = nw::kernel::objects();
    auto& components = objects.components();

    auto* area_a = objects.make<nw::Area>();
    auto* area_b = objects.make<nw::Area>();
    ASSERT_NE(area_a, nullptr);
    ASSERT_NE(area_b, nullptr);
    ASSERT_NE(area_a->handle().id, area_b->handle().id);

    // Identical tags and coordinates inside both instances of template "dungeon_01".
    auto* mob_a = objects.make<nw::Creature>();
    auto* mob_b = objects.make<nw::Creature>();
    auto* door_a = objects.make<nw::Door>();
    auto* door_b = objects.make<nw::Door>();
    auto* trig_a = objects.make<nw::Trigger>();
    auto* trig_b = objects.make<nw::Trigger>();
    assign_object_tag(mob_a, "boss_mob");
    assign_object_tag(mob_b, "boss_mob");
    assign_object_tag(door_a, "secret_door");
    assign_object_tag(door_b, "secret_door");
    assign_object_tag(trig_a, "trap_zone");
    assign_object_tag(trig_b, "trap_zone");

    const std::array<glm::vec3, 4> box = {{
        {0.0f, 0.0f, 0.0f},
        {4.0f, 0.0f, 0.0f},
        {4.0f, 4.0f, 0.0f},
        {0.0f, 4.0f, 0.0f},
    }};

    auto populate_area = [&](nw::Area* area, nw::Creature* mob, nw::Door* door, nw::Trigger* trig) {
        area->triggers.push_back(trig);
        components.set_area(mob->handle(), area->handle().id);
        components.set_position(mob->handle(), {13.5f, 10.0f, 0.0f});
        components.set_area(door->handle(), area->handle().id);
        components.set_position(door->handle(), {15.0f, 10.0f, 0.0f});
        components.set_area(trig->handle(), area->handle().id);
        components.set_position(trig->handle(), {12.0f, 9.0f, 0.0f});
        ASSERT_TRUE(components.set_geometry(trig->handle(), box));
    };
    populate_area(area_a, mob_a, door_a, trig_a);
    populate_area(area_b, mob_b, door_b, trig_b);

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 404, 4));
    SimRuntime sim;
    ASSERT_TRUE(initialize_sim_runtime(sim, world_meta, RunMode::live_game, 0x3004ULL, 0));

    const std::array<SimAreaRegistration, 2> regs = {{
        SimAreaRegistration{.area_handle = area_a->handle(), .template_resref = nw::Resref{"dungeon_01"}},
        SimAreaRegistration{.area_handle = area_b->handle(), .template_resref = nw::Resref{"dungeon_01"}},
    }};
    std::array<AreaInstanceId, 2> ids{};
    std::array<Status, 2> reg_statuses{};
    ASSERT_TRUE(register_sim_areas(sim.world, regs, ids, reg_statuses));
    ASSERT_EQ(reg_statuses[0], Status::ok);
    ASSERT_EQ(reg_statuses[1], Status::ok);
    ASSERT_NE(ids[0], ids[1]);

    // Initialize independent navigation + door state for each instance.
    auto setup_nav = [&](AreaInstanceId id, nw::Door* door) {
        auto source = make_two_room_source();
        nw::Vector<uint8_t> active(source.obstacle_state_count, 1u);
        const std::array<AreaNavDoorSpec, 1> door_specs = {{
            AreaNavDoorSpec{
                .door = door->handle(),
                .position = {15.0f, 10.0f, 0.0f},
                .normal = {1.0f, 0.0f, 0.0f},
                .bounds_min = {14.5f, 8.0f, 0.0f},
                .bounds_max = {15.5f, 12.0f, 2.0f},
                .approach_positions = {{{13.5f, 10.0f, 0.0f}, {16.5f, 10.0f, 0.0f}}},
                .approach_valid = {{1u, 1u}},
                .closed_obstacle_state = 1u,
                .initial_state = nw::nav::NavDoorState::closed,
            },
        }};
        nw::nav::NavTileBuildConfig nav_cfg{};
        ASSERT_TRUE(initialize_area_navigation(sim.area_nav[id.slot],
            std::move(source), std::move(active), nav_cfg, door_specs, 0.4f));
    };
    setup_nav(ids[0], door_a);
    setup_nav(ids[1], door_b);

    ASSERT_EQ(sync_sim_area_triggers(sim, ids), 2u);

    // Spawn mob_a inside Instance A's trigger footprint and within reach of door_a (13.5,10);
    // spawn mob_b OUTSIDE Instance B's trigger (25,10).
    components.set_position(mob_b->handle(), {25.0f, 10.0f, 0.0f});
    const std::array<SimActorSpawn, 2> spawns = {{
        SimActorSpawn{.area = ids[0], .actor = mob_a->handle(), .position = {13.5f, 10.0f, 0.0f}},
        SimActorSpawn{.area = ids[1], .actor = mob_b->handle(), .position = {25.0f, 10.0f, 0.0f}},
    }};
    std::array<uint32_t, 2> actor_indices{};
    std::array<Status, 2> spawn_statuses{};
    ASSERT_TRUE(spawn_sim_actors(sim.world, spawns, actor_indices, spawn_statuses));
    ASSERT_EQ(spawn_statuses[0], Status::ok);
    ASSERT_EQ(spawn_statuses[1], Status::ok);

    // Bind session 0 to mob_a in Instance A and open Instance A's secret_door via command.
    const SimSessionControlRequest bind_req{.session_index = 0, .area = ids[0], .actor = mob_a->handle()};
    Status bind_status{};
    ASSERT_TRUE(bind_sim_sessions(sim.world, {&bind_req, 1}, {&bind_status, 1}));
    ASSERT_EQ(bind_status, Status::ok);

    const SimCommand open_door_cmd{
        .sequence = 1,
        .actor = mob_a->handle(),
        .param0 = 0, // door index 0
        .param1 = static_cast<int32_t>(nw::nav::NavDoorState::open1),
        .param2 = 0,
        .kind = SimCommandKind::interact_door,
    };
    Status cmd_status{};
    ASSERT_TRUE(enqueue_sim_commands(sim, 0, {&open_door_cmd, 1}, {&cmd_status, 1}));
    ASSERT_EQ(cmd_status, Status::ok);

    SimTickStats stats{};
    advance_one_tick(sim, stats);

    // 1. Door isolation: Instance A door opened, Instance B door remains closed.
    EXPECT_EQ(sim.area_nav[ids[0].slot].doors[0].state, nw::nav::NavDoorState::open1);
    EXPECT_EQ(sim.area_nav[ids[1].slot].doors[0].state, nw::nav::NavDoorState::closed);

    // 2. Trigger isolation: Instance A trigger fired enter for mob_a; Instance B has 0 occupants.
    ASSERT_EQ(sim.last_tick_trigger_crossings.size(), 1u);
    EXPECT_EQ(sim.last_tick_trigger_crossings[0].area, ids[0]);
    EXPECT_EQ(sim.last_tick_trigger_crossings[0].trigger, trig_a->handle());
    EXPECT_EQ(sim.last_tick_trigger_crossings[0].actor, mob_a->handle());
    EXPECT_EQ(sim.area_triggers[ids[0].slot].triggers[0].occupants.size(), 1u);
    EXPECT_EQ(sim.area_triggers[ids[1].slot].triggers[0].occupants.size(), 0u);

    // 3. C++ batch tag lookup isolation across identical template_resref.
    const std::array<nw::StringView, 3> tags = {{"boss_mob", "secret_door", "trap_zone"}};
    std::array<nw::ObjectHandle, 3> found_a{};
    std::array<nw::ObjectHandle, 3> found_b{};
    ASSERT_TRUE(find_sim_area_objects_by_tag(sim.world, ids[0], tags, found_a));
    ASSERT_TRUE(find_sim_area_objects_by_tag(sim.world, ids[1], tags, found_b));
    EXPECT_EQ(found_a[0], mob_a->handle());
    EXPECT_EQ(found_a[1], door_a->handle());
    EXPECT_EQ(found_a[2], trig_a->handle());
    EXPECT_EQ(found_b[0], mob_b->handle());
    EXPECT_EQ(found_b[1], door_b->handle());
    EXPECT_EQ(found_b[2], trig_b->handle());

    // 4. Smalls area-scoped tag + spatial isolation (even if mob_b moves to identical (13.5,10) coords!).
    components.set_position(mob_b->handle(), {13.5f, 10.0f, 0.0f});
    advance_one_tick(sim, stats);

    auto make_area_arg = [&](nw::Area* a) {
        auto v = nw::smalls::Value::make_object(a->handle());
        v.type_id = smalls_rt.object_subtype_for_tag(nw::ObjectType::area);
        return v;
    };
    auto make_str_arg = [&](nw::StringView s) {
        return nw::smalls::Value::make_string(smalls_rt.alloc_string(s));
    };

    auto tag_a = smalls_rt.execute_script("test.m3_multi", "find_tag", {make_area_arg(area_a), make_str_arg("boss_mob")});
    auto tag_b = smalls_rt.execute_script("test.m3_multi", "find_tag", {make_area_arg(area_b), make_str_arg("boss_mob")});
    ASSERT_TRUE(tag_a.ok()) << tag_a.error_message;
    ASSERT_TRUE(tag_b.ok()) << tag_b.error_message;
    EXPECT_EQ(tag_a.value.data.oval, mob_a->handle());
    EXPECT_EQ(tag_b.value.data.oval, mob_b->handle());

    auto cnt_a = smalls_rt.execute_script("test.m3_multi", "count_tag", {make_area_arg(area_a), make_str_arg("boss_mob")});
    auto cnt_b = smalls_rt.execute_script("test.m3_multi", "count_tag", {make_area_arg(area_b), make_str_arg("boss_mob")});
    ASSERT_TRUE(cnt_a.ok());
    ASSERT_TRUE(cnt_b.ok());
    EXPECT_EQ(cnt_a.value.data.ival, 1);
    EXPECT_EQ(cnt_b.value.data.ival, 1);

    auto near_a = smalls_rt.execute_script("test.m3_multi", "count_creatures_near",
        {make_area_arg(area_a), nw::smalls::Value::make_float(13.5f), nw::smalls::Value::make_float(10.0f), nw::smalls::Value::make_float(2.0f)});
    auto near_b = smalls_rt.execute_script("test.m3_multi", "count_creatures_near",
        {make_area_arg(area_b), nw::smalls::Value::make_float(13.5f), nw::smalls::Value::make_float(10.0f), nw::smalls::Value::make_float(2.0f)});
    ASSERT_TRUE(near_a.ok());
    ASSERT_TRUE(near_b.ok());
    EXPECT_EQ(near_a.value.data.ival, 1);
    EXPECT_EQ(near_b.value.data.ival, 1);
}

TEST(SimGc, IncrementalGcPausesStayUnderTwoMsP99UnderSustainedChurn)
{
    reset_kernel();

    auto& smalls_rt = nw::kernel::runtime();
    ASSERT_NE(smalls_rt.load_module_from_source("test.m3_churn", R"(
import core.array as arr;

type ScratchRow {
    id: int;
    label: string;
};

var churn_ticks: int = 0;

fn churn_tick(self: object) {
    var items: array!(ScratchRow) = {};
    for (var i = 0; i < 24; i += 1) {
        var row = ScratchRow { id = churn_ticks * 32 + i, label = f"row_{churn_ticks}_{i}" };
        arr.push(items, row);
    }
    churn_ticks += 1;
}
)"),
        nullptr);

    auto& objects = nw::kernel::objects();
    auto* area = objects.make<nw::Area>();
    ASSERT_NE(area, nullptr);

    World world_meta;
    ASSERT_TRUE(initialize_world(world_meta, 505, 4));
    SimRuntime sim;
    ASSERT_TRUE(initialize_sim_runtime(sim, world_meta, RunMode::live_game, 0x3005ULL, 0));

    // Configure aggressive incremental minor GC stepping to exercise S8 continuously under churn.
    sim.script_budget.heartbeat_interval_ticks = 1;
    sim.script_budget.gc_step_time_budget_us = 500;
    sim.script_budget.gc_work_budget = 256;
    sim.script_budget.gc_minor_trigger_bytes = 64 * 1024;
    sim.script_budget.gc_minor_trigger_allocs = 512;

    const SimAreaRegistration area_reg{.area_handle = area->handle(), .template_resref = nw::Resref{"gc_area"}};
    AreaInstanceId area_id{};
    Status reg_status{};
    ASSERT_TRUE(register_sim_areas(sim.world, {&area_reg, 1}, {&area_id, 1}, {&reg_status, 1}));
    ASSERT_EQ(reg_status, Status::ok);

    sim.script_overrides[area->handle().to_ull()] = SimObjectScripts{
        .on_heartbeat = "test.m3_churn:churn_tick",
    };

    constexpr uint32_t total_ticks = 600;
    for (uint32_t t = 0; t < total_ticks; ++t) {
        SimTickStats stats{};
        advance_one_tick(sim, stats);
    }

    const SimGcSummary summary = summarize_sim_gc_histogram(sim.gc_histogram);
    const double p50_us = static_cast<double>(summary.p50_ns) / 1000.0;
    const double p95_us = static_cast<double>(summary.p95_ns) / 1000.0;
    const double p99_us = static_cast<double>(summary.p99_ns) / 1000.0;
    const double max_us = static_cast<double>(summary.max_ns) / 1000.0;

    std::cout << "[SimGc] 600 ticks churn: steps=" << summary.total_steps
              << " (minor=" << summary.minor_steps << ", major=" << summary.major_steps << ")"
              << " p50=" << p50_us << " us"
              << " p95=" << p95_us << " us"
              << " p99=" << p99_us << " us"
              << " max=" << max_us << " us\n";

    EXPECT_GT(summary.total_steps, 0u);
    // Falsification criterion from issues/server-simulation-plan.md: p99 GC pause <= 2 ms.
    EXPECT_LT(summary.p99_ns, 2'000'000ULL);
}

TEST(SimTimings, StageTimingsPopulateWithoutAlteringDeterministicWorldHash)
{
    auto run_once = [](bool collect_timings, SimTickTimings& last_timings) -> uint64_t {
        reset_kernel();
        auto& objects = nw::kernel::objects();
        auto& components = objects.components();
        auto* area = objects.make<nw::Area>();
        auto* cre = objects.make<nw::Creature>();
        EXPECT_NE(area, nullptr);
        EXPECT_NE(cre, nullptr);
        components.set_area(cre->handle(), area->handle().id);
        components.set_position(cre->handle(), {4.0f, 4.0f, 0.0f});

        World world_meta;
        EXPECT_TRUE(initialize_world(world_meta, 606, 2));
        SimRuntime sim;
        EXPECT_TRUE(initialize_sim_runtime(sim, world_meta, RunMode::live_game, 0x4444ULL, 0));

        const SimAreaRegistration reg{.area_handle = area->handle(), .template_resref = nw::Resref{"t_area"}};
        AreaInstanceId area_id{};
        Status reg_st{};
        EXPECT_TRUE(register_sim_areas(sim.world, {&reg, 1}, {&area_id, 1}, {&reg_st, 1}));

        const SimActorSpawn sp{.area = area_id, .actor = cre->handle(), .position = {4.0f, 4.0f, 0.0f}};
        uint32_t idx = sim_invalid_slot;
        Status sp_st{};
        EXPECT_TRUE(spawn_sim_actors(sim.world, {&sp, 1}, {&idx, 1}, {&sp_st, 1}));

        for (int t = 0; t < 10; ++t) {
            SimTickStats stats{};
            EXPECT_TRUE(step_sim_world(sim, stats, collect_timings ? &last_timings : nullptr));
            ++sim.world.clock.current_tick;
        }
        return compute_sim_world_hash(sim.world);
    };

    SimTickTimings unused{};
    SimTickTimings measured{};
    const uint64_t hash_no_timings = run_once(false, unused);
    const uint64_t hash_with_timings = run_once(true, measured);

    EXPECT_EQ(hash_no_timings, hash_with_timings);
    EXPECT_GT(measured.total_step_ns, 0u);
    const uint64_t stage_sum = measured.s1_admission_ns + measured.s2_action_prepare_ns
        + measured.s3_navigation_ns + measured.s4_spatial_reindex_ns + measured.s4b_triggers_ns
        + measured.s5_action_complete_ns + measured.s6_events_combat_ns
        + measured.s6b_scripts_heartbeats_ns + measured.s7_vitals_propsets_ns + measured.s8_gc_ns;
    EXPECT_LE(stage_sum, measured.total_step_ns + 50'000ULL);
}

TEST(SimCombat, MovementLeavingThreatZoneProvokesAoOInLiveSim)
{
    auto run_sim = [](uint64_t seed, bool lethal) {
        reset_kernel();
        auto& smalls_rt = nw::kernel::runtime();
        EXPECT_NE(smalls_rt.load_module_from_source("test.m3_aoo_move", R"(
import nwn1.init as Init;
from nwn1.propsets import { CreatureHealth, CreatureStats };

fn setup_fighter(cre: Creature, faction: int, hp: int, str_score: int) {
    Init.init();
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = faction;
    h.hp_max = hp;
    h.hp_current = hp;
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[0] = str_score;
}

fn get_hp(cre: Creature): int {
    return get_propset!(CreatureHealth)(cre).hp_current;
}
)"),
            nullptr);

        auto& objects = nw::kernel::objects();
        auto& components = objects.components();
        auto* area = objects.make<nw::Area>();
        auto* runner = objects.load_file<nw::Creature>("test_data/user/development/nw_chicken.utc");
        auto* sentinel = objects.load_file<nw::Creature>("test_data/user/development/drorry.utc");
        EXPECT_NE(area, nullptr);
        EXPECT_NE(runner, nullptr);
        EXPECT_NE(sentinel, nullptr);

        auto make_cre_arg = [&](nw::Creature* c) {
            auto v = nw::smalls::Value::make_object(c->handle());
            v.type_id = smalls_rt.object_subtype_for_tag(nw::ObjectType::creature);
            return v;
        };
        EXPECT_TRUE(smalls_rt.execute_script("test.m3_aoo_move", "setup_fighter",
                                 {make_cre_arg(runner), nw::smalls::Value::make_int(0), nw::smalls::Value::make_int(200), nw::smalls::Value::make_int(10)})
                .ok());
        EXPECT_TRUE(smalls_rt.execute_script("test.m3_aoo_move", "setup_fighter",
                                 {make_cre_arg(sentinel), nw::smalls::Value::make_int(1), nw::smalls::Value::make_int(200), nw::smalls::Value::make_int(30)})
                .ok());
        components.set_vitals(runner->handle(), 200, 200);
        components.set_vitals(sentinel->handle(), 200, 200);

        // Place runner at (5.0, 10.0) and sentinel at (5.0, 10.9) (0.9m apart: no body overlap, inside 2.0m reach).
        components.set_area(runner->handle(), area->handle().id);
        components.set_position(runner->handle(), {5.0f, 10.0f, 0.0f});
        components.set_area(sentinel->handle(), area->handle().id);
        components.set_position(sentinel->handle(), {5.0f, 10.9f, 0.0f});

        World world_meta;
        EXPECT_TRUE(initialize_world(world_meta, 707, 4));
        SimRuntime sim;
        EXPECT_TRUE(initialize_sim_runtime(sim, world_meta, RunMode::live_game, seed, 0));

        const SimAreaRegistration area_reg{.area_handle = area->handle(), .template_resref = nw::Resref{"aoo_area"}};
        AreaInstanceId area_id{};
        Status reg_st{};
        EXPECT_TRUE(register_sim_areas(sim.world, {&area_reg, 1}, {&area_id, 1}, {&reg_st, 1}));

        auto source = make_two_room_source();
        nw::Vector<uint8_t> active(source.obstacle_state_count, 0u); // open door so room is walkable
        nw::nav::NavTileBuildConfig nav_cfg{};
        EXPECT_TRUE(initialize_area_navigation(sim.area_nav[area_id.slot],
            std::move(source), std::move(active), nav_cfg, {}, 0.4f));

        const std::array<SimActorSpawn, 2> spawns = {{
            SimActorSpawn{.area = area_id, .actor = runner->handle(), .position = {5.0f, 10.0f, 0.0f}},
            SimActorSpawn{.area = area_id, .actor = sentinel->handle(), .position = {5.0f, 10.9f, 0.0f}},
        }};
        std::array<uint32_t, 2> actor_indices{};
        std::array<Status, 2> sp_st{};
        EXPECT_TRUE(spawn_sim_actors(sim.world, spawns, actor_indices, sp_st));

        auto* sim_area = find_sim_area(sim.world, area_id);
        EXPECT_NE(sim_area, nullptr);
        std::array<nw::nav::NavStatus, 2> nav_reg{};
        EXPECT_TRUE(register_area_nav_actors(*sim_area, sim.area_nav[area_id.slot], actor_indices, nav_reg));

        const SimSessionControlRequest bind_req{.session_index = 0, .area = area_id, .actor = runner->handle()};
        Status bind_st{};
        EXPECT_TRUE(bind_sim_sessions(sim.world, {&bind_req, 1}, {&bind_st, 1}));

        // Command runner to move far away (from x=5.0 to x=12.0, leaving sentinel's 2m threat zone).
        const SimCommand move_cmd{
            .sequence = 1,
            .actor = runner->handle(),
            .point = {12.0f, 10.0f, 0.0f},
            .kind = SimCommandKind::move_to,
        };
        Status cmd_st{};
        EXPECT_TRUE(enqueue_sim_commands(sim, 0, {&move_cmd, 1}, {&cmd_st, 1}));

        const auto& pose = sim_area->poses[actor_indices[0]];
        for (int t = 0; t < 180; ++t) {
            SimTickStats stats{};
            advance_one_tick(sim, stats);
            if (pose.flags & pose_flag_dead) { break; }
        }

        const auto hp = smalls_rt.execute_script("test.m3_aoo_move", "get_hp", {make_cre_arg(runner)});
        EXPECT_TRUE(hp.ok()) << hp.error_message;
        EXPECT_LT(hp.value.data.ival, 200);
        if (lethal) {
            EXPECT_EQ(hp.value.data.ival, 0);
            EXPECT_NE(pose.flags & pose_flag_dead, 0u);
            EXPECT_EQ(pose.flags & pose_flag_moving, 0u);
            EXPECT_EQ(pose.speed, 0.0f);
            EXPECT_EQ(pose.locomotion, locomotion_idle);
            EXPECT_EQ(sim_area->routes[actor_indices[0]].flags, route_flag_none);
            const auto stopped = pose.position;
            SimTickStats stats{};
            advance_one_tick(sim, stats);
            EXPECT_EQ(pose.position, stopped);
            const std::array inputs{
                SimCommand{.sequence = 2, .actor = runner->handle(), .point = {0, 1, 0}, .kind = SimCommandKind::move_axis},
                SimCommand{.sequence = 3, .actor = runner->handle(), .point = {12, 10, 0}, .kind = SimCommandKind::move_to},
            };
            std::array<Status, 2> statuses{};
            EXPECT_TRUE(enqueue_sim_commands(sim, 0, inputs, statuses));
            advance_one_tick(sim, stats);
            EXPECT_EQ(pose.position, stopped);
            EXPECT_FALSE(sim.sessions[0].has_coalesced_move_axis);
            EXPECT_TRUE(smalls_rt.execute_script("test.m3_aoo_move", "setup_fighter",
                                     {make_cre_arg(runner), nw::smalls::Value::make_int(0), nw::smalls::Value::make_int(200), nw::smalls::Value::make_int(10)})
                    .ok());
            EXPECT_TRUE(components.set_vitals(runner->handle(), 200, 200));
            advance_one_tick(sim, stats);
            EXPECT_EQ(pose.flags & pose_flag_dead, 0u);
            EXPECT_EQ(pose.position, stopped);
            auto resume = move_cmd;
            resume.sequence = 4;
            EXPECT_TRUE(enqueue_sim_commands(sim, 0, {&resume, 1}, {&cmd_st, 1}));
            advance_one_tick(sim, stats);
            EXPECT_GT(pose.position.x, stopped.x);
        } else {
            EXPECT_GT(hp.value.data.ival, 0);
            EXPECT_GT(pose.position.x, 9.0f) << "Runner must have walked past sentinel's threat zone";
        }

        return std::pair{compute_sim_world_hash(sim.world), hp.value.data.ival};
    };

    // Check both outcomes. The original seed kills the runner on leaving reach.
    const auto a = run_sim(0xA007778ULL, false);
    const auto b = run_sim(0xA007778ULL, false);
    EXPECT_EQ(a, b) << "Movement and damage must be identical across deterministic runs";
    run_sim(0xA007777ULL, true);
}

} // namespace
