#pragma once

#include "sim_navigation.hpp"
#include "sim_protocol.hpp"
#include "sim_scripts.hpp"
#include "sim_triggers.hpp"
#include "sim_world.hpp"

#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>

#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <vector>

namespace nw::server {

constexpr size_t sim_peer_command_queue_limit = 16;
constexpr size_t sim_tick_command_batch_limit = 2048;
constexpr uint32_t sim_pose_replication_stride = 3; // 60 Hz / 3 = 20 Hz Lane A pose cadence
constexpr float sim_default_aoi_radius = 60.0f;
constexpr float sim_default_pickup_reach = 1.5f;

struct SimSessionInputState {
    uint64_t last_sequence = 0;
    std::deque<SimCommand> pending_commands;
    SimCommand coalesced_move_axis{};
    bool has_coalesced_move_axis = false;
    bool needs_pose_baseline = true;
    bool resync_required = false;
    absl::flat_hash_set<uint64_t> visible_actors;
};

struct SimCommandAdmissionStats {
    size_t admitted = 0;
    size_t coalesced_moves = 0;
    size_t rejected_paused = 0;
    size_t rejected_unauthorized = 0;
    size_t rejected_stale = 0;
    size_t rejected_invalid = 0;
    size_t rejected_overflow = 0;
};

struct SimObjectScripts {
    std::string on_enter;
    std::string on_exit;
    std::string on_heartbeat;
};

struct SimAreaTransition {
    AreaInstanceId area{};
    ObjectHandle actor{};
    bool entering = true;
};

struct SimTickStats {
    uint64_t tick = 0;
    SimCommandAdmissionStats admission;
    AreaNavigationStepStats nav;
    AreaTriggerStepStats triggers;
    SimScriptTickStats scripts;
    size_t areas_stepped = 0;
    size_t spatial_areas_reindexed = 0;
    size_t actions_submitted = 0;
    size_t actions_completed = 0;
    size_t attacks_resolved = 0;
    size_t heartbeats_scheduled = 0;
    size_t dirty_propsets_drained = 0;
    size_t events_emitted = 0;
    uint64_t gc_pause_ns = 0;
};

// Optional per-stage monotonic wall-clock timings (nanoseconds) collected by
// step_sim_world when non-null. Production ticks pass nullptr and pay zero
// extra steady_clock calls.
struct SimTickTimings {
    uint64_t s1_admission_ns = 0;
    uint64_t s2_action_prepare_ns = 0;
    uint64_t s3_navigation_ns = 0;
    uint64_t s4_spatial_reindex_ns = 0;
    uint64_t s4b_triggers_ns = 0;
    uint64_t s5_action_complete_ns = 0;
    uint64_t s6_events_combat_ns = 0;
    uint64_t s6b_scripts_heartbeats_ns = 0;
    uint64_t s7_vitals_propsets_ns = 0;
    uint64_t s8_gc_ns = 0;
    uint64_t total_step_ns = 0;
};

// Authoritative live/preview simulation runtime pairing SimWorld with per-area
// navigation state, trigger polygons, bounded script/GC budgets, per-session
// bounded command queues, and per-tick event/dirty staging for Lane A and Lane B.
struct SimRuntime {
    SimWorld world;
    std::vector<AreaNavigationState> area_nav;   // Parallel to world.areas
    std::vector<AreaTriggerState> area_triggers; // Parallel to world.areas
    std::vector<SimSessionInputState> sessions;
    std::vector<std::vector<SimEventRow>> area_events; // Parallel to world.areas; cleared each tick
    std::vector<std::vector<SimEventRow>> peer_events; // Per-session targeted rejections; cleared after drain
    std::vector<SimTriggerCrossing> last_tick_trigger_crossings;
    absl::flat_hash_map<uint64_t, SimObjectScripts> script_overrides;
    SimScriptBudget script_budget;
    SimGcHistogram gc_histogram;
    std::string default_script_entrypoint = "main";
    float aoi_radius = sim_default_aoi_radius;
    float pickup_reach = sim_default_pickup_reach;
    uint32_t pose_publish_stride = sim_pose_replication_stride;
    bool initialized = false;
};

// Cold singleton initialization over an initialized World. Rejects edit_workspace.
bool initialize_sim_runtime(SimRuntime& runtime, const World& world, RunMode mode,
    uint64_t seed, uint64_t initial_wall_ns,
    uint32_t area_capacity = 64,
    uint32_t max_catchup_ticks = sim_default_max_catchup_ticks);

// Enqueues wire-decoded commands for one authenticated session into its bounded
// queue (<=16 non-coalescible commands + 1 latest-wins coalesced move_axis slot).
// Rejects out-of-range sessions, stale sequences, paused world, forged actors,
// or queue overflow without mutating simulation state; appends explicit
// command_rejected rows into runtime.peer_events[session_index].
bool enqueue_sim_commands(SimRuntime& runtime, uint32_t session_index,
    std::span<const SimCommand> commands, std::span<Status> results,
    SimCommandAdmissionStats* out_stats = nullptr);

// Resets a disconnected session's queued inputs, visibility set, and control binding.
void reset_sim_session_state(SimRuntime& runtime, uint32_t session_index) noexcept;

// Executes one authoritative 60 Hz simulation step (S1..S8):
//   S1: Admit queued per-session commands into per-area action/nav/door batches.
//   S2: Submit + prepare actor actions (nw::gameplay).
//   S3: Step batch area navigation (door toggles, bounded pathfind, locomotion, crossings).
//   S4: Reindex dirty areas in AreaSpatialIndex once per tick.
//   S5: Complete actor actions (pickup/drop/equip/unequip/move_inventory/attack/use_ability).
//   S6: Advance & process EventSystem (scheduled combat swings).
//   S7: Sync actor vitals/dead flags & drain PropsetPoolManager dirty entries.
//   S8: Stage per-area reliable events (SimEventRow) for Lane B publication.
// Returns false if runtime is uninitialized or paused (paused ticks do not mutate world).
bool step_sim_world(SimRuntime& runtime, SimTickStats& out_stats, SimTickTimings* out_timings = nullptr);

// Transport-agnostic Lane A (20 Hz replaceable) AOI-filtered pose collector.
// Emits one SimPoseFrame per requested session index (parallel to session_indices).
// When force_all is false, only emits frames on `tick % pose_publish_stride == 0`
// (or for sessions needing an initial baseline). Sets has_frame[i] accordingly.
bool collect_sim_pose_frames(SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::span<SimPoseFrame> out_frames,
    std::span<uint8_t> out_has_frame,
    bool force_all = false);

// Collects staged Lane B reliable gameplay event batches per requested session
// (combining targeted command rejections + area events for the session's bound area).
bool collect_sim_event_batches(const SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::span<SimEventBatch> out_batches,
    std::span<uint8_t> out_has_batch);

// Clears staged per-tick events and peer rejections after publication.
void clear_sim_tick_events(SimRuntime& runtime) noexcept;

// Batch trigger polygon sync for one or more registered live area instances.
// Returns count of areas successfully synced.
size_t sync_sim_area_triggers(SimRuntime& runtime, std::span<const AreaInstanceId> areas);

// Dispatches area on_enter / on_exit script hooks for a batch of actor area transitions
// under runtime.script_budget.
bool dispatch_sim_area_transitions(SimRuntime& runtime,
    std::span<const SimAreaTransition> transitions,
    SimScriptTickStats& out_stats);

} // namespace nw::server
