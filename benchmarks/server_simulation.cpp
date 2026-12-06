#include <nw/gameplay/actions.hpp>
#include <nw/kernel/Config.hpp>
#include <nw/kernel/EventSystem.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/log.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/profiles/nwn1/profile_support.hpp>
#include <nw/rules/Dice.hpp>
#include <nw/rules/combat_scheduler.hpp>
#include <nw/rules/effects.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/server/sim_scripts.hpp>
#include <nw/server/sim_triggers.hpp>
#include <nw/smalls/Bytecode.hpp>
#include <nw/smalls/GarbageCollector.hpp>
#include <nw/smalls/runtime.hpp>

#include "test_nwn_root.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#if defined(__APPLE__)
#include <mach/mach.h>
#endif

namespace {

using namespace nw::server;
namespace fs = std::filesystem;

constexpr double tick_budget_ms = 1000.0 / 60.0; // 16.6667 ms
constexpr double target_p99_ms = 12.0;

enum class WorkloadKind : uint8_t {
    idle = 0,
    patrol = 1,
    melee = 2,
    mixed = 3,
};

const char* workload_name(WorkloadKind kind) noexcept
{
    switch (kind) {
    case WorkloadKind::idle:
        return "idle";
    case WorkloadKind::patrol:
        return "patrol";
    case WorkloadKind::melee:
        return "melee";
    case WorkloadKind::mixed:
        return "mixed";
    }
    return "unknown";
}

struct ScenarioSpec {
    const char* name;
    uint32_t players;
    uint32_t areas;
    uint32_t npcs;
    WorkloadKind workload;
    bool single_area_hotspot;
};

constexpr std::array<ScenarioSpec, 10> k_sweep_scenarios = {{
    {"p1_a1_n0_solo", 1, 1, 0, WorkloadKind::mixed, false},
    {"p8_a1_n32_coop", 8, 1, 32, WorkloadKind::mixed, true},
    {"p64_a8_n256_spread", 64, 8, 256, WorkloadKind::mixed, false},
    {"p64_a1_n256_hotspot", 64, 1, 256, WorkloadKind::mixed, true},
    {"p128_a32_n1024_spread", 128, 32, 1024, WorkloadKind::mixed, false},
    {"p256_a64_n2048_idle", 256, 64, 2048, WorkloadKind::idle, false},
    {"p256_a64_n2048_patrol", 256, 64, 2048, WorkloadKind::patrol, false},
    {"p256_a64_n2048_melee", 256, 64, 2048, WorkloadKind::melee, false},
    {"p256_a64_n2048_mixed", 256, 64, 2048, WorkloadKind::mixed, false},
    {"p256_a1_n256_hotspot", 256, 1, 256, WorkloadKind::mixed, true},
}};

// Returns current process resident set size in KiB (0 if unavailable on platform).
uint64_t read_process_rss_kib()
{
#if defined(__linux__)
    std::ifstream status{"/proc/self/status"};
    std::string line;
    while (std::getline(status, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            const char* p = line.c_str() + 6;
            while (*p == ' ' || *p == '\t') {
                ++p;
            }
            return static_cast<uint64_t>(std::strtoull(p, nullptr, 10));
        }
    }
    return 0;
#elif defined(__APPLE__)
    mach_task_basic_info info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
            reinterpret_cast<task_info_t>(&info), &count)
        == KERN_SUCCESS) {
        return static_cast<uint64_t>(info.resident_size / 1024ULL);
    }
    return 0;
#else
    return 0;
#endif
}

struct DistSummary {
    double p50_us = 0.0;
    double p95_us = 0.0;
    double p99_us = 0.0;
    double max_us = 0.0;
    double mean_us = 0.0;
};

DistSummary summarize_ns(std::vector<uint64_t> samples)
{
    DistSummary out;
    if (samples.empty()) {
        return out;
    }
    uint64_t sum = 0;
    for (const uint64_t v : samples) {
        sum += v;
    }
    out.mean_us = (static_cast<double>(sum) / static_cast<double>(samples.size())) / 1000.0;
    std::sort(samples.begin(), samples.end());
    auto pct = [&](double p) -> double {
        const double idx_d = std::ceil(p * static_cast<double>(samples.size())) - 1.0;
        const size_t idx = static_cast<size_t>(std::clamp(idx_d, 0.0, static_cast<double>(samples.size() - 1)));
        return static_cast<double>(samples[idx]) / 1000.0;
    };
    out.p50_us = pct(0.50);
    out.p95_us = pct(0.95);
    out.p99_us = pct(0.99);
    out.max_us = static_cast<double>(samples.back()) / 1000.0;
    return out;
}

fs::path resolve_stdlib_module_path(const char* argv0, std::string_view module)
{
    std::error_code ec;
    if (argv0 && argv0[0] != '\0') {
        const fs::path exe_path = fs::absolute(fs::path(argv0), ec);
        if (!ec) {
            const fs::path exe_candidate = fs::weakly_canonical(exe_path, ec).parent_path() / "stdlib" / module;
            ec.clear();
            if (fs::exists(exe_candidate, ec) && fs::is_directory(exe_candidate, ec)) {
                return exe_candidate;
            }
        }
        ec.clear();
    }
    const fs::path cwd_candidate = fs::path{"stdlib"} / module;
    if (fs::exists(cwd_candidate, ec) && fs::is_directory(cwd_candidate, ec)) {
        return cwd_candidate;
    }
    return fs::path{ROLLNW_TEST_SOURCE_DIR} / "lib/nw/smalls/scripts" / module;
}

void boot_kernel(const char* argv0)
{
    nw::kernel::services().shutdown();
    if (!nw::test::configure_dedicated_server("test_data/user/")) {
        const fs::path fallback_user = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/";
        nw::test::configure_dedicated_server(fallback_user.string());
    }
    nwn1::register_profile_support();
    nw::ConfigOptions config_options;
    config_options.profile = "nwn1";
    nw::kernel::config().initialize(std::move(config_options));
    nw::kernel::services().create();
    nw::kernel::runtime().add_module_path(resolve_stdlib_module_path(argv0, "core"));
    nw::kernel::runtime().add_module_path(resolve_stdlib_module_path(argv0, "nwn1"));
    nw::kernel::services().start();
}

// 4x4 tile (40m x 40m) two-chamber arena divided at x=20 with a doorway at y in [18..22].
nw::nav::NavAreaBuildSource make_arena_nav_source()
{
    nw::nav::NavAreaBuildSource source;
    source.surface_walkable = {0u, 1u, 0u};
    source.width = 4;
    source.height = 4;
    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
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
    add_wall(20.0f, 0.0f, 18.0f, 0u);
    add_wall(20.0f, 22.0f, 40.0f, 0u);
    add_wall(20.0f, 18.0f, 22.0f, 1u);
    source.door_links = {
        nw::nav::NavDoorLink{.start = {18.5f, 20.0f, 0.0f}, .end = {21.5f, 20.0f, 0.0f}, .radius = 0.6f, .door_index = 0u, .side = 0u},
        nw::nav::NavDoorLink{.start = {21.5f, 20.0f, 0.0f}, .end = {18.5f, 20.0f, 0.0f}, .radius = 0.6f, .door_index = 0u, .side = 1u},
    };
    return source;
}

bool load_benchmark_smalls_module()
{
    auto& rt = nw::kernel::runtime();
    return rt.load_module_from_source("bench.sim_m4", R"(
import core.array as arr;
import core.object as O;
import core.effects as eff;
import nwn1.effects as NEff;
import nwn1.hitpoints as HP;
from nwn1.propsets import { CreatureHealth, CreatureStats, CreatureCombat };

type HeartbeatScratch {
    seq: int;
    tag: string;
};

var hb_counter: int = 0;
var trig_enter_counter: int = 0;
var trig_exit_counter: int = 0;

fn init_actor(cre: Creature, hp: int, str_score: int, dex_score: int, con_score: int) {
    var health = get_propset!(CreatureHealth)(cre);
    health.hp_base_for_max = hp;
    health.hp_max = hp;
    health.hp_current = hp;
    var stats = get_propset!(CreatureStats)(cre);
    stats.abilities[0] = str_score;
    stats.abilities[1] = dex_score;
    stats.abilities[2] = con_score;
    var combat = get_propset!(CreatureCombat)(cre);
    combat.attacks_onhand = 2;
    HP.initialize_creature_health(cre);
}

fn apply_wounding_dot(cre: Creature, dmg: int, duration: float, interval: float): bool {
    var e = NEff.wounding(dmg, duration, interval);
    if (!eff.is_valid(e)) { return false; }
    return O.apply_effect(cre, e);
}

fn on_heartbeat(self: object) {
    hb_counter += 1;
    var scratch: array!(HeartbeatScratch) = {};
    for (var i = 0; i < 4; i += 1) {
        var row = HeartbeatScratch { seq = hb_counter + i, tag = f"hb_{hb_counter}_{i}" };
        arr.push(scratch, row);
    }
}

fn on_trigger_enter(trig: object, actor: object) {
    trig_enter_counter += 1;
}

fn on_trigger_exit(trig: object, actor: object) {
    trig_exit_counter += 1;
}
)") != nullptr;
}

struct ActorRecord {
    nw::ObjectHandle handle{};
    AreaInstanceId area{};
    uint32_t area_slot = 0;
    uint32_t session_index = sim_invalid_slot; // valid for players
    uint32_t actor_index = sim_invalid_slot;
    uint64_t next_seq = 1;
    nw::ObjectHandle melee_target{};
    bool is_player = false;
    bool patrols = false;
    bool in_melee = false;
    bool casts_abilities = false;
};

struct ScenarioReport {
    ScenarioSpec spec;
    uint32_t warmup_ticks = 0;
    uint32_t measured_ticks = 0;
    double wall_seconds = 0.0;
    double achieved_tps = 0.0;

    DistSummary total_tick; // step_sim_world + S9 replication + S0 cmd encode/decode
    DistSummary s0_cmd_codec;
    DistSummary s1_admission;
    DistSummary s2_action_prepare;
    DistSummary s3_navigation;
    DistSummary s4_spatial;
    DistSummary s4b_triggers;
    DistSummary s5_action_complete;
    DistSummary s6_events_combat;
    DistSummary s6b_scripts_hb;
    DistSummary s7_vitals_propsets;
    DistSummary s8_gc;
    DistSummary s9_replication;

    uint64_t overruns_12ms = 0;
    uint64_t overruns_16ms = 0;
    uint64_t total_attacks = 0;
    uint64_t total_paths = 0;
    uint64_t total_moved = 0;
    uint64_t total_trigger_crossings = 0;
    uint64_t total_heartbeats = 0;
    uint64_t total_lane_a_bytes = 0;
    uint64_t total_lane_b_bytes = 0;
    double lane_a_kib_per_sec_per_peer = 0.0;
    double lane_b_kib_per_sec_per_peer = 0.0;
    SimGcSummary gc_summary{};
    uint64_t rss_before_kib = 0;
    uint64_t rss_after_kib = 0;
};

glm::vec3 sample_walkable_point(nw::DiceRng& rng, bool left_room)
{
    const float x_min = left_room ? 2.5f : 22.5f;
    const float x_span = 15.0f;
    const float x = x_min + static_cast<float>(rng.next_bounded(1500u)) * (x_span / 1500.0f);
    const float y = 2.5f + static_cast<float>(rng.next_bounded(3500u)) * (35.0f / 3500.0f);
    return {x, y, 0.0f};
}

ScenarioReport run_scenario(const char* argv0, const ScenarioSpec& spec,
    uint32_t warmup_ticks, uint32_t measured_ticks, uint64_t seed, bool soak_mode)
{
    boot_kernel(argv0);
    if (!load_benchmark_smalls_module()) {
        std::cerr << "ERROR: failed to load bench.sim_m4 module\n";
        std::exit(2);
    }

    auto& objects = nw::kernel::objects();
    auto& components = objects.components();
    auto& smalls_rt = nw::kernel::runtime();
    nw::DiceRng driver_rng = nw::DiceRng::from_seed(seed ^ (uint64_t{spec.players} << 32) ^ (uint64_t{spec.areas} << 16) ^ spec.npcs);

    World world_meta;
    const uint32_t session_cap = std::max<uint32_t>(spec.players, 4u);
    if (!initialize_world(world_meta, 9001, session_cap)) {
        std::cerr << "ERROR: initialize_world failed\n";
        std::exit(2);
    }

    SimRuntime sim;
    const uint32_t area_cap = std::max<uint32_t>(spec.areas, 1u);
    if (!initialize_sim_runtime(sim, world_meta, RunMode::live_game, seed, 0, area_cap)) {
        std::cerr << "ERROR: initialize_sim_runtime failed\n";
        std::exit(2);
    }
    sim.script_budget.per_call_gas_limit = 50'000;
    sim.script_budget.per_tick_gas_budget = 2'000'000;
    sim.script_budget.heartbeat_interval_ticks = 360;
    sim.script_budget.gc_step_time_budget_us = 500;
    sim.script_budget.gc_work_budget = 256;

    // 1. Register areas, build Detour navmeshes with doors, and sync concave triggers.
    std::vector<nw::Area*> area_objs(spec.areas, nullptr);
    std::vector<nw::Door*> area_doors(spec.areas, nullptr);
    std::vector<SimAreaRegistration> area_regs(spec.areas);
    std::vector<AreaInstanceId> area_ids(spec.areas);
    std::vector<Status> reg_statuses(spec.areas);

    const std::array<glm::vec3, 6> l_trigger_pts = {{
        {0.0f, 0.0f, 0.0f},
        {8.0f, 0.0f, 0.0f},
        {8.0f, 3.0f, 0.0f},
        {3.0f, 3.0f, 0.0f},
        {3.0f, 8.0f, 0.0f},
        {0.0f, 8.0f, 0.0f},
    }};

    for (uint32_t a = 0; a < spec.areas; ++a) {
        auto* area = objects.make<nw::Area>();
        auto* door = objects.make<nw::Door>();
        auto* trig = objects.make<nw::Trigger>();
        area_objs[a] = area;
        area_doors[a] = door;
        area->doors.push_back(door);
        area->triggers.push_back(trig);
        components.set_area(door->handle(), area->handle().id);
        components.set_position(door->handle(), {20.0f, 20.0f, 0.0f});
        components.set_area(trig->handle(), area->handle().id);
        components.set_position(trig->handle(), {10.0f, 16.0f, 0.0f});
        components.set_geometry(trig->handle(), l_trigger_pts);
        area_regs[a] = SimAreaRegistration{
            .area_handle = area->handle(),
            .template_resref = nw::Resref{"bench_arena"},
        };
        sim.script_overrides[area->handle().to_ull()] = SimObjectScripts{.on_heartbeat = "bench.sim_m4:on_heartbeat"};
        sim.script_overrides[trig->handle().to_ull()] = SimObjectScripts{
            .on_enter = "bench.sim_m4:on_trigger_enter",
            .on_exit = "bench.sim_m4:on_trigger_exit",
        };
    }

    if (!register_sim_areas(sim.world, area_regs, area_ids, reg_statuses)) {
        std::cerr << "ERROR: register_sim_areas failed\n";
        std::exit(2);
    }

    const nw::nav::NavTileBuildConfig nav_cfg{};
    for (uint32_t a = 0; a < spec.areas; ++a) {
        auto source = make_arena_nav_source();
        nw::Vector<uint8_t> active(source.obstacle_state_count, 1u);
        const std::array<AreaNavDoorSpec, 1> door_specs = {{
            AreaNavDoorSpec{
                .door = area_doors[a]->handle(),
                .position = {20.0f, 20.0f, 0.0f},
                .normal = {1.0f, 0.0f, 0.0f},
                .bounds_min = {19.5f, 18.0f, 0.0f},
                .bounds_max = {20.5f, 22.0f, 2.0f},
                .approach_positions = {{{18.5f, 20.0f, 0.0f}, {21.5f, 20.0f, 0.0f}}},
                .approach_valid = {{1u, 1u}},
                .closed_obstacle_state = 1u,
                .initial_state = nw::nav::NavDoorState::open1,
            },
        }};
        if (!initialize_area_navigation(sim.area_nav[area_ids[a].slot],
                std::move(source), std::move(active), nav_cfg, door_specs, 0.4f)) {
            std::cerr << "ERROR: initialize_area_navigation failed for area " << a << "\n";
            std::exit(2);
        }
    }
    sync_sim_area_triggers(sim, area_ids);

    // 2. Spawn players and NPCs across areas and initialize their NWN1 propsets.
    const auto init_actor_script = smalls_rt.get_module("bench.sim_m4");
    auto* init_bc = smalls_rt.get_or_compile_module(init_actor_script);
    const auto* init_fn = init_bc ? init_bc->get_function("init_actor") : nullptr;
    const auto* dot_fn = init_bc ? init_bc->get_function("apply_wounding_dot") : nullptr;
    if (!init_fn || !dot_fn) {
        std::cerr << "ERROR: bench.sim_m4 functions missing\n";
        std::exit(2);
    }

    auto init_creature = [&](nw::Creature* c) {
        nw::Vector<nw::smalls::Value> args;
        auto cv = nw::smalls::Value::make_object(c->handle());
        cv.type_id = smalls_rt.object_subtype_for_tag(nw::ObjectType::creature);
        args.push_back(cv);
        args.push_back(nw::smalls::Value::make_int(100000)); // High HP so sustained combat never stops mid-run
        args.push_back(nw::smalls::Value::make_int(16));
        args.push_back(nw::smalls::Value::make_int(14));
        args.push_back(nw::smalls::Value::make_int(14));
        smalls_rt.execute_compiled(init_bc, init_fn, args);
    };

    const uint32_t total_actors = spec.players + spec.npcs;
    std::vector<ActorRecord> actors;
    actors.reserve(total_actors);
    std::vector<SimActorSpawn> spawns;
    spawns.reserve(total_actors);

    for (uint32_t p = 0; p < spec.players; ++p) {
        const uint32_t a = spec.single_area_hotspot ? 0u : (p % spec.areas);
        auto* c = objects.make<nw::Creature>();
        area_objs[a]->creatures.push_back(c);
        const glm::vec3 pos = sample_walkable_point(driver_rng, (p % 2u) == 0u);
        components.set_area(c->handle(), area_objs[a]->handle().id);
        components.set_position(c->handle(), pos);
        init_creature(c);
        sim.script_overrides[c->handle().to_ull()] = SimObjectScripts{.on_heartbeat = "bench.sim_m4:on_heartbeat"};

        ActorRecord rec;
        rec.handle = c->handle();
        rec.area = area_ids[a];
        rec.area_slot = area_ids[a].slot;
        rec.session_index = p;
        rec.is_player = true;
        rec.patrols = (spec.workload == WorkloadKind::patrol)
            || (spec.workload == WorkloadKind::mixed && (p % 2u == 0u));
        rec.in_melee = (spec.workload == WorkloadKind::melee && (p % 2u == 0u))
            || (spec.workload == WorkloadKind::mixed && (p % 2u == 1u));
        rec.casts_abilities = (spec.workload == WorkloadKind::mixed && (p % 4u == 0u));
        actors.push_back(rec);
        spawns.push_back(SimActorSpawn{.area = area_ids[a], .actor = c->handle(), .position = pos});
    }

    for (uint32_t n = 0; n < spec.npcs; ++n) {
        const uint32_t a = spec.single_area_hotspot ? 0u : (n % spec.areas);
        auto* c = objects.make<nw::Creature>();
        area_objs[a]->creatures.push_back(c);
        const glm::vec3 pos = sample_walkable_point(driver_rng, (n % 2u) == 0u);
        components.set_area(c->handle(), area_objs[a]->handle().id);
        components.set_position(c->handle(), pos);
        init_creature(c);
        sim.script_overrides[c->handle().to_ull()] = SimObjectScripts{.on_heartbeat = "bench.sim_m4:on_heartbeat"};

        ActorRecord rec;
        rec.handle = c->handle();
        rec.area = area_ids[a];
        rec.area_slot = area_ids[a].slot;
        rec.is_player = false;
        rec.patrols = (spec.workload == WorkloadKind::patrol && (n % 2u == 0u))
            || (spec.workload == WorkloadKind::mixed && (n % 4u == 0u));
        rec.in_melee = (spec.workload == WorkloadKind::melee && (n % 4u == 0u))
            || (spec.workload == WorkloadKind::mixed && (n % 4u == 1u));
        actors.push_back(rec);
        spawns.push_back(SimActorSpawn{.area = area_ids[a], .actor = c->handle(), .position = pos});
    }

    std::vector<uint32_t> spawn_indices(total_actors, sim_invalid_slot);
    std::vector<Status> spawn_statuses(total_actors, Status::invalid_input);
    if (!spawn_sim_actors(sim.world, spawns, spawn_indices, spawn_statuses)) {
        std::cerr << "ERROR: spawn_sim_actors failed\n";
        std::exit(2);
    }
    for (uint32_t i = 0; i < total_actors; ++i) {
        actors[i].actor_index = spawn_indices[i];
    }

    // Bind player sessions and register all actors onto their area Detour navmesh.
    std::vector<SimSessionControlRequest> bind_reqs(spec.players);
    std::vector<Status> bind_statuses(spec.players);
    std::vector<uint32_t> player_sessions(spec.players);
    for (uint32_t p = 0; p < spec.players; ++p) {
        player_sessions[p] = p;
        bind_reqs[p] = SimSessionControlRequest{
            .session_index = p,
            .area = actors[p].area,
            .actor = actors[p].handle,
        };
    }
    bind_sim_sessions(sim.world, bind_reqs, bind_statuses);

    for (uint32_t a = 0; a < spec.areas; ++a) {
        auto& area = sim.world.areas[area_ids[a].slot];
        std::vector<uint32_t> idxs(area.actor_handles.size());
        for (size_t i = 0; i < idxs.size(); ++i) {
            idxs[i] = static_cast<uint32_t>(i);
        }
        std::vector<nw::nav::NavStatus> nav_res(idxs.size());
        register_area_nav_actors(area, sim.area_nav[area_ids[a].slot], idxs, nav_res);
    }

    // Pair melee combatants inside the same area and place pairs within melee reach (1.5m).
    std::vector<std::vector<uint32_t>> melee_by_area(spec.areas);
    for (uint32_t i = 0; i < total_actors; ++i) {
        if (actors[i].in_melee) {
            melee_by_area[actors[i].area_slot].push_back(i);
        }
    }
    std::vector<uint32_t> melee_starters;
    for (uint32_t a = 0; a < spec.areas; ++a) {
        const auto& list = melee_by_area[a];
        for (size_t k = 0; k + 1 < list.size(); k += 2) {
            auto& lhs = actors[list[k]];
            auto& rhs = actors[list[k + 1]];
            lhs.melee_target = rhs.handle;
            rhs.melee_target = lhs.handle;
            const glm::vec3 base_pos = sim.world.areas[a].poses[lhs.actor_index].position;
            const glm::vec3 partner_pos{std::min(base_pos.x + 1.2f, 38.0f), base_pos.y, 0.0f};
            sim.world.areas[a].poses[rhs.actor_index].position = partner_pos;
            components.set_position(rhs.handle, partner_pos);
            melee_starters.push_back(list[k]);
            melee_starters.push_back(list[k + 1]);
        }
    }

    // Apply repeating Wounding DoTs to a subset of combatants so EventType::tick_effect runs steadily.
    if (spec.workload == WorkloadKind::melee || spec.workload == WorkloadKind::mixed) {
        const float dot_duration = static_cast<float>(warmup_ticks + measured_ticks + 120) / 60.0f;
        for (size_t k = 0; k < melee_starters.size(); k += 8) {
            auto cv = nw::smalls::Value::make_object(actors[melee_starters[k]].handle);
            cv.type_id = smalls_rt.object_subtype_for_tag(nw::ObjectType::creature);
            nw::Vector<nw::smalls::Value> args = {
                cv,
                nw::smalls::Value::make_int(2),
                nw::smalls::Value::make_float(dot_duration),
                nw::smalls::Value::make_float(6.0f),
            };
            smalls_rt.execute_compiled(init_bc, dot_fn, args);
        }
    }

    // Reusable replication buffers (zero steady-state vector reallocation across ticks).
    std::vector<SimPoseFrame> pose_frames(spec.players);
    std::vector<uint8_t> has_pose_frame(spec.players, 0);
    std::vector<uint32_t> event_chunk_sessions;
    std::vector<SimEventBatch> event_chunks;
    std::vector<std::string> encoded_poses;
    std::vector<std::string> encoded_events;
    std::string codec_error;

    // Timing sample buffers for the measured window.
    ScenarioReport report;
    report.spec = spec;
    report.warmup_ticks = warmup_ticks;
    report.measured_ticks = measured_ticks;

    std::vector<uint64_t> total_ns;
    std::vector<uint64_t> s0_ns;
    std::vector<uint64_t> s1_ns;
    std::vector<uint64_t> s2_ns;
    std::vector<uint64_t> s3_ns;
    std::vector<uint64_t> s4_ns;
    std::vector<uint64_t> s4b_ns;
    std::vector<uint64_t> s5_ns;
    std::vector<uint64_t> s6_ns;
    std::vector<uint64_t> s6b_ns;
    std::vector<uint64_t> s7_ns;
    std::vector<uint64_t> s8_ns;
    std::vector<uint64_t> s9_ns;

    total_ns.reserve(measured_ticks);
    s0_ns.reserve(measured_ticks);
    s1_ns.reserve(measured_ticks);
    s2_ns.reserve(measured_ticks);
    s3_ns.reserve(measured_ticks);
    s4_ns.reserve(measured_ticks);
    s4b_ns.reserve(measured_ticks);
    s5_ns.reserve(measured_ticks);
    s6_ns.reserve(measured_ticks);
    s6b_ns.reserve(measured_ticks);
    s7_ns.reserve(measured_ticks);
    s8_ns.reserve(measured_ticks);
    s9_ns.reserve(measured_ticks);

    using SteadyClock = std::chrono::steady_clock;
    auto ns_between = [](SteadyClock::time_point a, SteadyClock::time_point b) noexcept -> uint64_t {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count());
    };

    const uint32_t total_run_ticks = warmup_ticks + measured_ticks;
    SteadyClock::time_point measured_wall_start{};

    if (soak_mode) {
        std::cout << "\n[Soak] Starting sustained churn soak: " << spec.name
                  << " (" << measured_ticks << " simulated ticks = "
                  << std::fixed << std::setprecision(1) << (static_cast<double>(measured_ticks) / 60.0)
                  << "s simulated, warmup=" << warmup_ticks << " ticks)\n";
    }

    for (uint32_t step = 0; step < total_run_ticks; ++step) {
        const bool measuring = step >= warmup_ticks;
        if (step == warmup_ticks) {
            sim.gc_histogram.reset();
            report.rss_before_kib = read_process_rss_kib();
            measured_wall_start = SteadyClock::now();
        }

        // Stagger melee auto-attack starts evenly across a 360-tick (6s) combat round on step 0.
        if (step == 0 && !melee_starters.empty()) {
            SimExecutionScope exec_scope{sim.world};
            const size_t total_starters = melee_starters.size();
            for (size_t m = 0; m < total_starters; ++m) {
                const auto& attacker = actors[melee_starters[m]];
                if (attacker.melee_target != nw::ObjectHandle{}) {
                    auto* atk_cre = objects.get<nw::Creature>(attacker.handle);
                    auto* tgt_obj = objects.get_object_base(attacker.melee_target);
                    if (atk_cre && tgt_obj) {
                        const uint64_t delay = (m * 360ULL) / total_starters;
                        nw::combat::start_auto_attack(atk_cre, tgt_obj, delay, 0);
                    }
                }
            }
        }

        // S0: Generate realistic wire-encoded player commands + staggered NPC patrol intents.
        const auto s0_start = SteadyClock::now();
        if (spec.workload != WorkloadKind::idle) {
            // Stagger player commands: ~1/12 of players send a move_to / move_axis / door / ability command per tick.
            const uint32_t stride = 12;
            const uint32_t phase = step % stride;
            for (uint32_t p = phase; p < spec.players; p += stride) {
                auto& actor = actors[p];
                SimCommandPacket pkt;
                pkt.world = sim.world.incarnation;
                if (actor.patrols) {
                    const bool target_left = ((step / 120u + p) % 2u) == 0u;
                    pkt.commands.push_back(SimCommand{
                        .sequence = actor.next_seq++,
                        .actor = actor.handle,
                        .point = sample_walkable_point(driver_rng, target_left),
                        .kind = SimCommandKind::move_to,
                    });
                } else if (actor.casts_abilities && ((step / stride) % 10u == 0u) && actor.melee_target != nw::ObjectHandle{}) {
                    pkt.commands.push_back(SimCommand{
                        .sequence = actor.next_seq++,
                        .actor = actor.handle,
                        .target = actor.melee_target,
                        .point = sim.world.areas[actor.area_slot].poses[actor.actor_index].position,
                        .param0 = 1, // spell domain
                        .param1 = 97,
                        .param2 = 10,
                        .kind = SimCommandKind::use_ability,
                        .flags = sim_command_flag_hostile,
                    });
                } else {
                    pkt.commands.push_back(SimCommand{
                        .sequence = actor.next_seq++,
                        .actor = actor.handle,
                        .point = {0.0f, 0.0f, 0.25f},
                        .kind = SimCommandKind::move_axis,
                    });
                }
                std::string wire;
                SimCommandPacket decoded;
                if (encode_sim_commands({&pkt, 1}, {&wire, 1}, codec_error)) {
                    const std::string_view wire_view{wire};
                    if (decode_sim_commands({&wire_view, 1}, {&decoded, 1}, codec_error)) {
                        std::vector<Status> st(decoded.commands.size());
                        enqueue_sim_commands(sim, p, decoded.commands, st);
                    }
                }
            }

            // Staggered NPC patrol repaths (~1/60 of patrolling NPCs pick a new destination each tick).
            const uint32_t npc_stride = 60;
            const uint32_t npc_phase = step % npc_stride;
            for (uint32_t i = spec.players + npc_phase; i < total_actors; i += npc_stride) {
                auto& npc = actors[i];
                if (!npc.patrols) {
                    continue;
                }
                auto& area = sim.world.areas[npc.area_slot];
                if (npc.actor_index < area.actions.size()
                    && area.actions[npc.actor_index].phase == nw::gameplay::ActionPhase::idle) {
                    const bool target_left = ((step / 180u + i) % 2u) == 0u;
                    const nw::gameplay::ActorActionRequest req{
                        .actor_index = npc.actor_index,
                        .kind = nw::gameplay::ActionKind::move_to,
                        .destination = sample_walkable_point(driver_rng, target_left),
                    };
                    nw::gameplay::ActorActionResult res{};
                    nw::gameplay::submit_actor_actions(area.actions, {&req, 1}, {&res, 1});
                }
            }

            // Periodic door toggle every 300 ticks (5s) in one area to exercise live nav tile rebuild + route invalidation.
            if (step > 0 && (step % 300u) == 0u && spec.players > 0) {
                const uint32_t door_player = (step / 300u) % spec.players;
                auto& actor = actors[door_player];
                const SimCommand door_cmd{
                    .sequence = actor.next_seq++,
                    .actor = actor.handle,
                    .param0 = 0,
                    .param1 = -1, // toggle
                    .param2 = 0,
                    .kind = SimCommandKind::interact_door,
                };
                Status door_st{};
                enqueue_sim_commands(sim, door_player, {&door_cmd, 1}, {&door_st, 1});
            }
        }
        const uint64_t tick_s0_ns = ns_between(s0_start, SteadyClock::now());

        // S1..S8: Authoritative simulation step.
        SimTickStats stats{};
        SimTickTimings timings{};
        step_sim_world(sim, stats, &timings);

        // S9: Lane A (20 Hz replaceable AOI pose frames) + Lane B (reliable event batches) wire encode.
        const auto s9_start = SteadyClock::now();
        uint64_t tick_lane_a_bytes = 0;
        uint64_t tick_lane_b_bytes = 0;

        if (spec.players > 0) {
            // Phase 1: recover any resync_required session cleanly (mirrors publish_sim_views).
            for (uint32_t p = 0; p < spec.players; ++p) {
                auto& session = sim.sessions[p];
                if (!session.resync_required) { continue; }
                std::vector<SimEventBatch> resync_batches;
                absl::flat_hash_set<uint64_t> snap_visible;
                if (build_sim_resync_event_batches(sim, p, resync_batches, snap_visible)) {
                    encoded_events.resize(resync_batches.size());
                    if (encode_sim_event_batches(resync_batches, encoded_events, codec_error)) {
                        for (const auto& s : encoded_events) {
                            tick_lane_b_bytes += s.size();
                        }
                    }
                    session.visible_actors = std::move(snap_visible);
                }
                session.resync_required = false;
                session.pending_reliable_events.clear();
                session.needs_pose_baseline = true;
            }

            collect_sim_pose_frames(sim, player_sessions, pose_frames, has_pose_frame, false);
            std::vector<SimPoseFrame> non_empty_poses;
            non_empty_poses.reserve(spec.players);
            for (uint32_t p = 0; p < spec.players; ++p) {
                if (has_pose_frame[p]) {
                    non_empty_poses.push_back(pose_frames[p]);
                }
            }
            if (!non_empty_poses.empty()) {
                encoded_poses.resize(non_empty_poses.size());
                if (encode_sim_pose_frames(non_empty_poses, encoded_poses, codec_error)) {
                    for (const auto& s : encoded_poses) {
                        tick_lane_a_bytes += s.size();
                    }
                }
            }

            collect_sim_event_batch_chunks(sim, player_sessions, event_chunk_sessions, event_chunks);
            if (!event_chunks.empty()) {
                encoded_events.resize(event_chunks.size());
                if (encode_sim_event_batches(event_chunks, encoded_events, codec_error)) {
                    for (const auto& s : encoded_events) {
                        tick_lane_b_bytes += s.size();
                    }
                }
            }
            clear_sim_tick_events(sim);
        }
        const uint64_t tick_s9_ns = ns_between(s9_start, SteadyClock::now());

        ++sim.world.clock.current_tick;

        // In soak mode, also exercise periodic spawn/despawn churn every 180 ticks to test memory stability.
        if (soak_mode && measuring && ((step - warmup_ticks) % 180u == 90u) && spec.areas > 0) {
            const uint32_t a = ((step - warmup_ticks) / 180u) % spec.areas;
            auto* transient = objects.make<nw::Creature>();
            if (transient) {
                const glm::vec3 pos = sample_walkable_point(driver_rng, true);
                components.set_area(transient->handle(), area_objs[a]->handle().id);
                components.set_position(transient->handle(), pos);
                init_creature(transient);
                const SimActorSpawn sp{.area = area_ids[a], .actor = transient->handle(), .position = pos};
                uint32_t idx = sim_invalid_slot;
                Status st{};
                if (spawn_sim_actors(sim.world, {&sp, 1}, {&idx, 1}, {&st, 1}) && st == Status::ok) {
                    const SimActorDespawn dsp{.area = area_ids[a], .actor = transient->handle()};
                    Status dst{};
                    despawn_sim_actors(sim.world, {&dsp, 1}, {&dst, 1});
                }
                objects.destroy(transient->handle());
            }
        }

        if (measuring) {
            const uint64_t tick_total = tick_s0_ns + timings.total_step_ns + tick_s9_ns;
            total_ns.push_back(tick_total);
            s0_ns.push_back(tick_s0_ns);
            s1_ns.push_back(timings.s1_admission_ns);
            s2_ns.push_back(timings.s2_action_prepare_ns);
            s3_ns.push_back(timings.s3_navigation_ns);
            s4_ns.push_back(timings.s4_spatial_reindex_ns);
            s4b_ns.push_back(timings.s4b_triggers_ns);
            s5_ns.push_back(timings.s5_action_complete_ns);
            s6_ns.push_back(timings.s6_events_combat_ns);
            s6b_ns.push_back(timings.s6b_scripts_heartbeats_ns);
            s7_ns.push_back(timings.s7_vitals_propsets_ns);
            s8_ns.push_back(timings.s8_gc_ns);
            s9_ns.push_back(tick_s9_ns);

            if (tick_total > 12'000'000ULL) {
                ++report.overruns_12ms;
            }
            if (tick_total > 16'666'667ULL) {
                ++report.overruns_16ms;
            }
            report.total_attacks += stats.attacks_resolved;
            report.total_paths += stats.nav.path_requests_run;
            report.total_moved += stats.nav.moved_actors;
            report.total_trigger_crossings += stats.triggers.enters + stats.triggers.exits;
            report.total_heartbeats += stats.heartbeats_scheduled;
            report.total_lane_a_bytes += tick_lane_a_bytes;
            report.total_lane_b_bytes += tick_lane_b_bytes;

            const uint32_t m_step = step - warmup_ticks + 1;
            if (soak_mode && (m_step == 1 || (m_step % 6000u) == 0u || m_step == measured_ticks)) {
                const uint64_t rss_kib = read_process_rss_kib();
                const double wall_s = static_cast<double>(ns_between(measured_wall_start, SteadyClock::now())) / 1e9;
                std::cout << "[Soak] sim_tick=" << m_step << "/" << measured_ticks
                          << " (" << std::fixed << std::setprecision(1) << (static_cast<double>(m_step) / 60.0) << "s sim, "
                          << wall_s << "s wall)"
                          << " VmRSS=" << std::setprecision(2) << (static_cast<double>(rss_kib) / 1024.0) << " MiB"
                          << " objects=" << objects.object_count()
                          << " heap_young=" << (smalls_rt.heap_.young_bytes() / 1024u) << " KiB"
                          << " heap_old=" << (smalls_rt.heap_.old_bytes() / 1024u) << " KiB"
                          << " gc_steps=" << sim.gc_histogram.total_steps
                          << "\n";
            }
        }
    }

    report.wall_seconds = static_cast<double>(ns_between(measured_wall_start, SteadyClock::now())) / 1e9;
    report.achieved_tps = report.wall_seconds > 0.0
        ? (static_cast<double>(measured_ticks) / report.wall_seconds)
        : 0.0;
    report.rss_after_kib = read_process_rss_kib();
    report.gc_summary = summarize_sim_gc_histogram(sim.gc_histogram);

    report.total_tick = summarize_ns(total_ns);
    report.s0_cmd_codec = summarize_ns(s0_ns);
    report.s1_admission = summarize_ns(s1_ns);
    report.s2_action_prepare = summarize_ns(s2_ns);
    report.s3_navigation = summarize_ns(s3_ns);
    report.s4_spatial = summarize_ns(s4_ns);
    report.s4b_triggers = summarize_ns(s4b_ns);
    report.s5_action_complete = summarize_ns(s5_ns);
    report.s6_events_combat = summarize_ns(s6_ns);
    report.s6b_scripts_hb = summarize_ns(s6b_ns);
    report.s7_vitals_propsets = summarize_ns(s7_ns);
    report.s8_gc = summarize_ns(s8_ns);
    report.s9_replication = summarize_ns(s9_ns);

    const double sim_seconds = static_cast<double>(measured_ticks) / 60.0;
    if (sim_seconds > 0.0 && spec.players > 0) {
        report.lane_a_kib_per_sec_per_peer = (static_cast<double>(report.total_lane_a_bytes) / 1024.0)
            / (sim_seconds * static_cast<double>(spec.players));
        report.lane_b_kib_per_sec_per_peer = (static_cast<double>(report.total_lane_b_bytes) / 1024.0)
            / (sim_seconds * static_cast<double>(spec.players));
    }

    return report;
}

void print_scenario_report(const ScenarioReport& r)
{
    const double p50_ms = r.total_tick.p50_us / 1000.0;
    const double p95_ms = r.total_tick.p95_us / 1000.0;
    const double p99_ms = r.total_tick.p99_us / 1000.0;
    const double max_ms = r.total_tick.max_us / 1000.0;
    const bool pass_12ms = p99_ms <= target_p99_ms;

    std::cout << "\n=== Scenario: " << r.spec.name
              << " (players=" << r.spec.players
              << ", areas=" << r.spec.areas
              << ", npcs=" << r.spec.npcs
              << ", workload=" << workload_name(r.spec.workload)
              << ", layout=" << (r.spec.single_area_hotspot ? "hotspot" : "spread")
              << ") ===\n";
    std::cout << std::fixed << std::setprecision(3)
              << "  Ticks: " << r.measured_ticks << " measured (" << std::setprecision(1)
              << (static_cast<double>(r.measured_ticks) / 60.0) << "s sim in "
              << std::setprecision(2) << r.wall_seconds << "s wall, "
              << std::setprecision(1) << r.achieved_tps << " ticks/s)\n"
              << std::setprecision(3)
              << "  Total Tick (ms): p50=" << p50_ms
              << " p95=" << p95_ms
              << " p99=" << p99_ms
              << " max=" << max_ms
              << " | >12ms=" << r.overruns_12ms
              << " >16.67ms=" << r.overruns_16ms
              << " | 12ms-gate=" << (pass_12ms ? "PASS" : "FAIL") << "\n";

    auto print_stage = [](const char* label, const DistSummary& d) {
        std::cout << "    " << std::left << std::setw(18) << label << std::right
                  << " p50=" << std::setw(8) << std::fixed << std::setprecision(1) << d.p50_us
                  << " p95=" << std::setw(8) << d.p95_us
                  << " p99=" << std::setw(8) << d.p99_us
                  << " max=" << std::setw(9) << d.max_us << " us\n";
    };
    print_stage("S0 cmd_codec", r.s0_cmd_codec);
    print_stage("S1 admission", r.s1_admission);
    print_stage("S2 act_prepare", r.s2_action_prepare);
    print_stage("S3 navigation", r.s3_navigation);
    print_stage("S4 spatial_idx", r.s4_spatial);
    print_stage("S4b triggers", r.s4b_triggers);
    print_stage("S5 act_complete", r.s5_action_complete);
    print_stage("S6 events_combat", r.s6_events_combat);
    print_stage("S6b scripts_hb", r.s6b_scripts_hb);
    print_stage("S7 vitals_props", r.s7_vitals_propsets);
    print_stage("S8 gc_step", r.s8_gc);
    print_stage("S9 replication", r.s9_replication);

    std::cout << std::fixed << std::setprecision(2)
              << "  Counters: attacks=" << r.total_attacks
              << " paths=" << r.total_paths
              << " moved=" << r.total_moved
              << " trig_cross=" << r.total_trigger_crossings
              << " hb=" << r.total_heartbeats << "\n"
              << "  Replication: LaneA=" << r.lane_a_kib_per_sec_per_peer << " KiB/s/peer"
              << " LaneB=" << r.lane_b_kib_per_sec_per_peer << " KiB/s/peer\n"
              << "  GC: steps=" << r.gc_summary.total_steps
              << " (minor=" << r.gc_summary.minor_steps << ", major=" << r.gc_summary.major_steps << ")"
              << " p50=" << (static_cast<double>(r.gc_summary.p50_ns) / 1000.0) << " us"
              << " p99=" << (static_cast<double>(r.gc_summary.p99_ns) / 1000.0) << " us"
              << " max=" << (static_cast<double>(r.gc_summary.max_ns) / 1000.0) << " us\n"
              << "  RSS: before=" << (static_cast<double>(r.rss_before_kib) / 1024.0) << " MiB"
              << " after=" << (static_cast<double>(r.rss_after_kib) / 1024.0) << " MiB\n";
}

} // namespace

int main(int argc, char** argv)
{
    nw::init_logger(argc, argv);
    loguru::g_stderr_verbosity = loguru::Verbosity_WARNING;

    std::string mode = "sweep";
    std::string scenario_filter;
    uint32_t warmup_ticks = 360;
    uint32_t measured_ticks = 360;
    uint32_t soak_ticks = 36000; // 10 simulated minutes at 60 Hz
    uint64_t seed = 0x5EED2026ULL;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        auto read_value = [&](std::string_view prefix, std::string_view& out) -> bool {
            if (arg.rfind(prefix, 0) == 0) {
                out = arg.substr(prefix.size());
                return true;
            }
            return false;
        };
        std::string_view val;
        if (read_value("--mode=", val)) {
            mode = std::string{val};
        } else if (read_value("--scenario=", val)) {
            scenario_filter = std::string{val};
        } else if (read_value("--warmup=", val)) {
            warmup_ticks = static_cast<uint32_t>(std::strtoul(std::string{val}.c_str(), nullptr, 10));
        } else if (read_value("--ticks=", val)) {
            measured_ticks = static_cast<uint32_t>(std::strtoul(std::string{val}.c_str(), nullptr, 10));
        } else if (read_value("--soak-ticks=", val)) {
            soak_ticks = static_cast<uint32_t>(std::strtoul(std::string{val}.c_str(), nullptr, 10));
        } else if (read_value("--seed=", val)) {
            seed = static_cast<uint64_t>(std::strtoull(std::string{val}.c_str(), nullptr, 0));
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: rollnw_server_simulation_benchmark [--mode=sweep|soak|smoke] "
                         "[--scenario=<name>] [--warmup=360] [--ticks=360] [--soak-ticks=36000] [--seed=0x5EED2026]\n";
            return 0;
        }
    }

    if (measured_ticks == 0 || soak_ticks == 0) {
        std::cerr << "ERROR: --ticks and --soak-ticks must be > 0\n";
        return 2;
    }

    std::cout << "rollnw_server_simulation_benchmark | mode=" << mode
              << " | seed=0x" << std::hex << seed << std::dec
              << " | budget=16.667ms (60Hz) | p99_gate=12.000ms\n";

    if (mode == "smoke") {
        const auto r0 = run_scenario(argv[0], k_sweep_scenarios[0], 30, 60, seed, false);
        print_scenario_report(r0);
        const auto r1 = run_scenario(argv[0], k_sweep_scenarios[1], 30, 60, seed, false);
        print_scenario_report(r1);
        nw::kernel::services().shutdown();
        return 0;
    }

    if (mode == "soak") {
        // Sustained churn soak on mid-size spread shard (64 players, 8 areas, 256 NPCs, mixed + periodic spawn/despawn).
        const ScenarioSpec& soak_spec = k_sweep_scenarios[2];
        const auto r = run_scenario(argv[0], soak_spec, warmup_ticks, soak_ticks, seed, true);
        print_scenario_report(r);
        nw::kernel::services().shutdown();
        return 0;
    }

    if (mode != "sweep") {
        std::cerr << "ERROR: unknown --mode=" << mode << " (expected sweep, soak, or smoke)\n";
        return 2;
    }

    std::vector<ScenarioReport> reports;
    for (const auto& spec : k_sweep_scenarios) {
        if (!scenario_filter.empty() && scenario_filter != spec.name) {
            continue;
        }
        auto r = run_scenario(argv[0], spec, warmup_ticks, measured_ticks, seed, false);
        print_scenario_report(r);
        reports.push_back(std::move(r));
    }

    if (reports.empty()) {
        std::cerr << "ERROR: no scenario matched --scenario=" << scenario_filter << "\n";
        return 2;
    }

    std::cout << "\n=== Summary Table (ms, 60 Hz budget = 16.667 ms, serial gate = 12.000 ms p99) ===\n";
    std::cout << std::left << std::setw(24) << "Scenario"
              << std::right << std::setw(8) << "p50"
              << std::setw(8) << "p95"
              << std::setw(8) << "p99"
              << std::setw(8) << "max"
              << std::setw(10) << "LaneA"
              << std::setw(10) << "GC_p99"
              << std::setw(8) << "Gate\n";
    for (const auto& r : reports) {
        const double p99_ms = r.total_tick.p99_us / 1000.0;
        std::cout << std::left << std::setw(24) << r.spec.name
                  << std::right << std::fixed << std::setprecision(2)
                  << std::setw(8) << (r.total_tick.p50_us / 1000.0)
                  << std::setw(8) << (r.total_tick.p95_us / 1000.0)
                  << std::setw(8) << p99_ms
                  << std::setw(8) << (r.total_tick.max_us / 1000.0)
                  << std::setw(8) << r.lane_a_kib_per_sec_per_peer << "K"
                  << std::setw(8) << (static_cast<double>(r.gc_summary.p99_ns) / 1000.0) << "u"
                  << std::setw(8) << (p99_ms <= target_p99_ms ? "PASS" : "FAIL") << "\n";
    }

    nw::kernel::services().shutdown();
    return 0;
}
