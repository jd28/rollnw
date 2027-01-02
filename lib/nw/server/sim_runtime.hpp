#pragma once

#include "../gameplay/conversation.hpp"
#include "../gameplay/events.hpp"
#include "../gameplay/journal.hpp"
#include "navigation_bake.hpp"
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

namespace nw {
struct Module;
}

namespace nw::server {

constexpr size_t sim_peer_command_queue_limit = 16;
constexpr size_t sim_peer_reliable_event_queue_limit = 1024;
constexpr size_t sim_peer_conversation_snapshot_queue_limit = 16;
constexpr size_t sim_tick_command_batch_limit = 2048;
constexpr uint32_t sim_pose_replication_stride = 3; // 60 Hz / 3 = 20 Hz Lane A pose cadence
constexpr uint32_t sim_default_pose_keyframe_slice = 8;
constexpr size_t sim_eager_nav_area_threshold = 16;
constexpr uint8_t sim_move_axis_hold_ticks = 6;
constexpr float sim_default_aoi_radius = 60.0f;
constexpr float sim_default_pickup_reach = gameplay::default_pickup_reach;

// Translate one actor's ability commands into simulation requests. Reject
// the batch on malformed commands or a failed profile policy lookup.
Status resolve_ability_requests(ObjectHandle actor, uint32_t actor_index,
    std::span<const SimCommand> commands, std::span<gameplay::ActorActionRequest> requests);

struct SimLootState {
    ObjectHandle actor{}, chest{};
    uint64_t version = 0;
    uint8_t page = 0;
    bool dirty = false;
};

struct SimSessionInputState {
    SimLootState loot;
    // One context menu per viewer. A newer right-click replaces a pending read.
    SimCommand inspection{};
    std::array<ObjectHandle, quickbar_capacity> quick_items{};
    int32_t quickbar_request = 0;
    bool inspection_dirty = false;
    std::vector<ObjectHandle> visible_open_containers; // Last reliable area state, independent of private inventory.
    uint64_t last_sequence = 0;
    std::deque<SimCommand> pending_commands;
    SimCommand coalesced_move_axis{};
    SimCommand approaching_speaker{}; // Original talk request until arrival or replacement.
    SimSessionRole role = SimSessionRole::player;
    ObjectHandle own_avatar{};
    AreaInstanceId own_avatar_area{};
    bool has_coalesced_move_axis = false;
    uint8_t move_axis_hold_ticks = 0;
    bool needs_pose_baseline = true;
    bool resync_required = false;
    bool owns_spawned_actor = false;
    uint64_t inventory_sequence = 0; // Private views can change while the simulation clock is paused.
    uint8_t inventory_page = 0;
    bool inventory_dirty = false;
    bool equipment_visual_dirty = false;
    bool published_effect_visuals = false;
    // Other visible actors whose public appearance must be refreshed reliably.
    absl::flat_hash_set<uint64_t> pending_equipment_visuals;
    bool journal_snapshot_dirty = false;
    bool journal_snapshot_baseline = true;
    uint32_t pose_keyframe_cursor = 0;
    uint32_t pose_overflow_cursor = 0;
    ObjectHandle published_attack_target{};
    absl::flat_hash_set<uint64_t> visible_actors;
    std::deque<SimEventRow> pending_reliable_events;
    std::deque<SimConversationSnapshot> pending_conversation_snapshots;
};

struct SimModuleBootstrapStats {
    size_t areas_registered = 0;
    size_t areas_with_nav = 0;
    size_t areas_without_nav = 0;
    size_t areas_nav_deferred = 0;
    size_t doors_registered = 0;
    size_t triggers_synced = 0;
    size_t actors_spawned = 0;
    size_t nav_actors_registered = 0;
    size_t spatial_areas_reindexed = 0;
};

struct SimAreaNavInitStats {
    size_t areas_initialized = 0;
    size_t areas_without_nav = 0;
    size_t doors_registered = 0;
    size_t nav_actors_registered = 0;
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

struct SimActorAreaTransfer {
    ObjectHandle actor{};
    AreaInstanceId target_area{};
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
    bool search_area = false;
    bool respawn = false; // Admit a dead avatar at living clearance and restore its health.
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

struct SimModuleTimeConfig {
    uint8_t start_hour = 13;
    uint8_t dawn_hour = 6;
    uint8_t dusk_hour = 18;
    uint8_t minutes_per_hour = 2;
};

struct SimPendingDoorInteract {
    ObjectHandle actor{};
    uint32_t door_index = sim_invalid_slot;
    nav::NavDoorState target_state = nav::NavDoorState::closed;
    uint8_t side = 0;
};

struct SimPendingPlaceableInteract {
    ObjectHandle actor{};
    ObjectHandle placeable{};
    uint32_t session_index = UINT32_MAX;
    glm::vec3 approach_position{0.0f};
};

constexpr float sim_default_door_interact_reach = 2.25f;
constexpr float sim_default_placeable_interact_reach = 2.25f;

// Shared by server sessions and detached preview. One open grid per actor.
// The owner thread supplies the current pose and area. Every move rechecks
// membership and reach before publishing both inventories together.
glm::vec3 resolve_placeable_approach_position(AreaNavigationState& nav, uint16_t surface,
    glm::vec3 plc_pos, glm::vec3 actor_pos) noexcept;
void update_area_remains(AreaSimState& area, std::span<const ObjectHandle> deaths, uint64_t tick, uint32_t ticks_per_second);
bool can_loot(ObjectHandle chest, ObjectHandle area, glm::vec3 position, const AreaSimState* simulation = nullptr);
void close_loot(SimLootState& loot, gameplay::GameEventQueue& events);
bool apply_loot_commands(SimLootState& loot, ObjectHandle actor, ObjectHandle area, glm::vec3 position,
    std::span<const SimCommand> commands, gameplay::GameEventQueue& events, const AreaSimState* simulation = nullptr);
constexpr float sim_default_conversation_reach = 2.25f;

// Authoritative live/preview simulation runtime pairing SimWorld with per-area
// navigation state, trigger polygons, bounded script/GC budgets, per-session
// bounded command queues, and per-tick event/dirty staging for Lane A and Lane B.
struct SimRuntime {
    SimWorld world;
    std::vector<AreaNavigationState> area_nav;   // Parallel to world.areas
    std::vector<uint8_t> area_nav_attempted;     // Parallel to world.areas; 1 once loaded or absent
    std::vector<AreaNavAsset> area_nav_assets;   // Pending deferred area loads by slot
    std::vector<AreaTriggerState> area_triggers; // Parallel to world.areas
    std::vector<uint32_t> area_document_ids;     // Parallel to world.areas; CatalogViews document ID or 0
    std::vector<SimSessionInputState> sessions;
    std::vector<std::vector<SimEventRow>> area_events;                             // Parallel to world.areas; cleared each tick
    std::vector<std::vector<SimPendingDoorInteract>> area_pending_doors;           // Parallel to world.areas; approach-then-toggle requests
    std::vector<std::vector<SimPendingPlaceableInteract>> area_pending_placeables; // Parallel to world.areas; approach-then-use requests
    std::vector<std::vector<SimEventRow>> peer_events;                             // Per-session targeted rejections; cleared after drain
    std::vector<SimTriggerCrossing> last_tick_trigger_crossings;
    gameplay::GameEventQueue game_events;
    gameplay::JournalState journal;
    gameplay::ConversationSystem conversations;
    absl::flat_hash_map<uint64_t, SimObjectScripts> script_overrides;
    SimScriptBudget script_budget;
    SimGcHistogram gc_histogram;
    std::string default_script_entrypoint = "main";
    float aoi_radius = sim_default_aoi_radius;
    float pickup_reach = sim_default_pickup_reach;
    uint32_t pose_publish_stride = sim_pose_replication_stride;
    uint32_t pose_keyframe_slice = sim_default_pose_keyframe_slice;
    SimModuleTimeConfig module_time{};
    ObjectHandle module_handle{};
    AreaInstanceId entry_area{};
    glm::vec3 entry_position{0.0f};
    float entry_yaw = 0.0f;
    Resref player_template_resref{}; // Optional creature blueprint ResRef for bind_sim_session_on_join.
    bool initialized = false;
};

// Cold singleton initialization over an initialized World. Rejects edit_workspace.
bool initialize_sim_runtime(SimRuntime& runtime, const World& world, RunMode mode,
    uint64_t seed, uint64_t initial_wall_ns,
    uint32_t area_capacity = 64,
    uint32_t max_catchup_ticks = sim_default_max_catchup_ticks);

// Explicit batch bootstrap transform from a loaded Module into an initialized
// SimRuntime. Instantiates module areas if needed, registers all areas into
// SimWorld in deterministic order, initializes spatial indices, loads baked Detour
// navigation + door states when area tiles/walkmeshes are available (gracefully
// marking areas without tiles as nav-uninitialized), syncs trigger polygons,
// spawns authored area creatures, and records the module entry location.
bool populate_sim_runtime_from_module(SimRuntime& runtime, nw::Module& module,
    std::string& diagnostic, SimModuleBootstrapStats* out_stats = nullptr,
    std::span<AreaNavAsset> assets = {});

// Batch lazy navigation initializer for occupied areas whose Detour navmesh was
// deferred at module startup. Attempts each requested area at most once; when
// tile geometry yields a navmesh, registers all currently spawned actors in
// that area into the newly loaded AreaNavigationState.
bool ensure_sim_areas_nav_initialized(SimRuntime& runtime,
    std::span<const AreaInstanceId> areas,
    SimAreaNavInitStats* out_stats = nullptr);

// Binds an admitted session to a playable actor when completing dependencies_ready
// in live/preview mode. Preserves an existing pre-bound actor if already bound;
// otherwise spawns and binds a player-controllable actor at runtime.entry_area /
// runtime.entry_position and marks needs_pose_baseline = true.
bool bind_sim_session_on_join(SimRuntime& runtime, uint32_t session_index,
    ObjectHandle& out_actor, AreaInstanceId& out_area, std::string& diagnostic);

// Cleanly releases a disconnected session: despawns/destroys its join-spawned
// own_avatar (if owned by the session, never a possessed NPC), releases its nav
// agent, and resets session state.
void release_sim_session_on_disconnect(SimRuntime& runtime, uint32_t session_index) noexcept;

// Batch cross-area actor transfer and same-area teleport transform.
// Validates finite position/yaw, live actor, occupied target_area, and current
// source area; invalid rows reject with explicit Status without mutating them.
// Same-area teleports cancel active routes/actions, sync pose/spatial/nav, and
// mark pose & spatial dirty. Cross-area transfers abort active conversations,
// release/register nav agents, update Area::creatures and ObjectComponentSystem,
// rebind SessionControlBindings, emit reliable SimEventKind::area_changed peer
// events, enqueue area_exit/area_enter GameEvents, and reindex touched areas.
bool transfer_sim_actors_between_areas(SimRuntime& runtime,
    std::span<const SimActorAreaTransfer> transfers,
    std::span<Status> out_status);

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

// Stages pending per-tick peer/area events into each active session's bounded
// pending_reliable_events FIFO (marking resync_required on overflow rather than
// silently dropping) and drains up to sim_event_batch_limit (64) events per
// requested session. Any overflow rows remain queued in pending_reliable_events.
// Skips sessions currently marked resync_required.
bool collect_sim_event_batches(SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::span<SimEventBatch> out_batches,
    std::span<uint8_t> out_has_batch);

// Multi-chunk Lane B event drain: stages pending per-tick peer/area events into
// each active session's bounded pending_reliable_events FIFO (marking
// resync_required on overflow rather than silently dropping) and drains all
// queued events for each requested non-resyncing session into one or more
// <=64-row SimEventBatch chunks. Parallel output vectors carry the owning
// session index and chunk batch.
bool collect_sim_event_batch_chunks(SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::vector<uint32_t>& out_session_indices,
    std::vector<SimEventBatch>& out_batches);

// Batch Lane B drain for staged rich conversation snapshots (RNCV v1/v2).
// Skips sessions currently marked resync_required.
bool collect_sim_conversation_snapshots(SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::vector<uint32_t>& out_session_indices,
    std::vector<SimConversationSnapshot>& out_snapshots);

// Batch Lane B collector for dirty actor journal snapshots (RNJV v1/v2).
// Drains runtime.journal dirty actors first, then emits one full bounded
// SimJournalSnapshot for each requested non-resyncing session marked dirty.
bool collect_sim_journal_snapshots(SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::vector<uint32_t>& out_session_indices,
    std::vector<SimJournalSnapshot>& out_snapshots);

// Stages authoritative journal + active conversation snapshots for a session
// that just completed Lane B resync recovery.
bool stage_sim_resync_snapshots(SimRuntime& runtime, uint32_t session_index);

// Builds an authoritative reliable RNSE v1 recovery snapshot for a resync_required
// session: begins with SimEventKind::resync_required followed by actor_entered rows
// for the controlled actor FIRST and all remaining actors in AOI (unbounded via
// 64-row chunking), current area door states, controlled actor inventory & AOI
// ground items (item_transferred), and visible actor equipped items (equipment_changed).
// Caller must clear resync_required and commit out_visible_actors only after every
// chunk sends reliably.
bool build_sim_resync_event_batches(const SimRuntime& runtime,
    uint32_t session_index,
    std::vector<SimEventBatch>& out_batches,
    absl::flat_hash_set<uint64_t>& out_visible_actors);

// Clears unconsumed per-tick area/peer staging buffers without dropping events
// already retained in per-session pending_reliable_events FIFOs.
void clear_sim_tick_events(SimRuntime& runtime) noexcept;

// Batch trigger polygon sync for one or more registered live area instances.
// Returns count of areas successfully synced.
size_t sync_sim_area_triggers(SimRuntime& runtime, std::span<const AreaInstanceId> areas);

// Dispatches area on_enter / on_exit script hooks for a batch of actor area transitions
// under runtime.script_budget.
bool dispatch_sim_area_transitions(SimRuntime& runtime,
    std::span<const SimAreaTransition> transitions,
    SimScriptTickStats& out_stats);

// Enqueues gameplay lifecycle events into runtime.game_events for deterministic
// gas-bounded dispatch in the next tick's S6b pass (or explicit flush_sim_events).
size_t enqueue_sim_events(SimRuntime& runtime, std::span<const gameplay::GameEvent> events);

// Immediately drains and dispatches all queued runtime.game_events under
// the remaining script budget in out_stats without advancing the clock.
bool flush_sim_events(SimRuntime& runtime, SimScriptTickStats& out_stats);

// Run arrivals before damage/death processing, sharing the tick's script budget.
// A separate event flush never advances timers.
void dispatch_delayed_commands(SimRuntime& runtime, SimScriptTickStats& stats);

} // namespace nw::server
