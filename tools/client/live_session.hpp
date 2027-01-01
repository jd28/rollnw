#pragma once

#include "module_time.hpp"
#include "preview_session.hpp"

#include <nw/nav/NavGeometry.hpp>
#include <nw/objects/ObjectHandle.hpp>
#include <nw/server/dependency_protocol.hpp>
#include <nw/server/sim_inventory.hpp>
#include <nw/server/sim_protocol.hpp>
#include <nw/server/view_protocol.hpp>
#include <nw/server/world.hpp>

#include <absl/container/flat_hash_map.h>
#include <glm/vec3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::toolset {

inline constexpr float live_teleport_distance_squared = 64.0f;

constexpr size_t live_max_replicated_actors = 4096;
constexpr size_t live_max_replicated_doors = 1024;
constexpr size_t live_max_dm_areas = 4096;
constexpr size_t live_recent_event_limit = 256;
constexpr size_t live_dialogue_history_limit = 48;
constexpr size_t live_pending_command_limit = 64;
constexpr size_t live_pose_history_capacity = 6;
constexpr double live_interpolation_delay_s = 0.075;

enum class LiveSessionPhase : uint8_t {
    disconnected = 0,
    connecting = 1,
    dependencies = 2,
    ready = 3,
    failed = 4,
};

struct LiveActorPoseSample {
    server::SimPoseWireRow pose{};
    uint64_t tick = 0;
    double time_s = 0.0;
};

struct LiveDamageCue {
    uint64_t tick = UINT64_MAX;
    int32_t amount = 0;
    bool critical = false;
    bool lethal = false;
    bool at_contact = false;
};

// Replicated per-actor inline snapshot ring for jitter-free 20 Hz -> render-rate interpolation.
struct LiveActorState {
    ObjectHandle actor{};
    server::SimPoseWireRow previous{};
    server::SimPoseWireRow current{};
    uint64_t previous_tick = 0;
    uint64_t current_tick = 0;
    double previous_time_s = 0.0;
    double current_time_s = 0.0;
    bool has_previous = false;
    bool has_pose_sample = false;
    std::array<LiveActorPoseSample, live_pose_history_capacity> history{};
    uint8_t history_count = 0;
    // Transient presentation only. Newer results replace the same actor's cue.
    uint64_t windup_tick = UINT64_MAX; // Unconfirmed, never changes the guard.
    uint64_t cast_tick = UINT64_MAX;
    bool cast_applied = false;
    uint64_t swing_tick = UINT64_MAX;
    uint64_t reaction_tick = UINT64_MAX;
    uint64_t death_tick = UINT64_MAX; // Only a witnessed living -> dead transition.
    bool alternate_guard = false;     // Guard after the last distinct swing tick.
    bool lethal = false;
    bool dodged = false;
    bool reaction_at_contact = false;
    // Newest first. Rapid hits can overlap while the previous number rises.
    std::array<LiveDamageCue, 3> damage{};
};

// Interpolated render-ready actor pose produced by sample_interpolated_live_poses.
struct LiveActorRenderPose {
    glm::vec3 scale{1.0f};
    ObjectHandle actor{};
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
    float speed = 0.0f;
    uint16_t locomotion = 0;
    uint16_t pose_flags = 0;
    uint8_t action_kind = 0;
    uint8_t action_phase = 0;
    uint16_t item_pose = 0;
    int32_t hp_current = 0;
    int32_t hp_max = 0;
};

// Replicated door visual/navigation state updated from SimEventKind::door_state_changed.
struct LiveDoorState {
    ObjectHandle door{};
    uint32_t door_index = UINT32_MAX;
    nav::NavDoorState state = nav::NavDoorState::closed;
    uint8_t side = 0;
    glm::vec3 position{0.0f};
};

// Area catalog entry advertised to DM sessions in `session_ready` / `dm_areas_chunk`.
struct LiveDmAreaEntry {
    uint32_t area_slot = UINT32_MAX;
    ObjectHandle area_handle{};
    std::string area_resref;
    std::string area_name;
    uint32_t area_document_id = 0;

    bool operator==(const LiveDmAreaEntry&) const = default;
};

// Only spoken text is retained, never the turn's unchosen alternatives.
struct LiveDialogueLine {
    std::string speaker;
    std::string text;
    bool reply = false;
};

// Bounded reliable event record retained for HUD / gameplay listeners.
struct LiveRecordedEvent {
    uint64_t tick = 0;
    ObjectHandle area{};
    server::SimEventRow event{};
};

// Explicit discrete client gameplay action request translated into SimCommand rows.
struct LiveActionRequest {
    server::SimCommandKind kind = server::SimCommandKind::none;
    ObjectHandle target{};
    glm::vec3 point{0.0f};
    int32_t param0 = -1;
    int32_t param1 = -1;
    int32_t param2 = -1;
    uint8_t flags = 0;
    server::StackTransfer stack{};
};

struct LiveIngestStats {
    size_t applied = 0;
    size_t dropped_stale = 0;
    size_t dropped_invalid = 0;
};

struct LiveCommandBuildStats {
    size_t enqueued = 0;
    size_t coalesced_moves = 0;
    size_t rejected_invalid = 0;
    size_t rejected_overflow = 0;
};

// UI request state for a single controlled avatar. Life is always read from its pose.
enum class LiveRespawnState : uint8_t {
    ready,
    waiting,
    pending,
    rejected,
};

// Pure headless owner of replicated live-play client state.
// No SDL, GPU, RmlUi, or transport handles. All tables and queues are strictly
// bounded and maintained on a single owner thread.
struct LivePlaySession {
    LiveSessionPhase phase = LiveSessionPhase::disconnected;
    std::string diagnostic;

    // Session metadata populated from module_dependencies + session_ready.
    server::ModuleDependencyMessage dependencies;
    uint64_t world = 0;
    ObjectHandle controlled_actor{};
    ObjectHandle attack_target{};
    LiveRespawnState respawn = LiveRespawnState::ready;
    ObjectHandle area_handle{};
    server::RunMode run_mode = server::RunMode::live_game;
    server::SimSessionRole role = server::SimSessionRole::player;
    ModuleTimeConfig module_time{};
    std::vector<LiveDmAreaEntry> dm_areas;
    bool possessing = false;
    std::string area_resref;
    uint32_t area_document_id = 0;
    uint32_t current_area_slot = UINT32_MAX;
    uint64_t catalog_generation = 0;
    uint64_t area_switch_generation = 0;
    bool pending_area_view_reload = false;
    bool paused = false;

    // Dense replicated actor table + handle -> dense index lookup (O(1) swap-remove).
    std::vector<LiveActorState> actors;
    absl::flat_hash_map<uint64_t, uint32_t> actor_index_by_handle;
    uint64_t last_pose_tick = 0;
    bool has_pose_tick = false;
    double pose_clock_origin_s = 0.0;
    bool has_pose_clock_origin = false;

    // Replicated door states + door_index -> dense slot lookup.
    std::vector<LiveDoorState> doors;
    std::vector<ObjectHandle> open_containers;
    absl::flat_hash_map<uint32_t, uint32_t> door_slot_by_index;

    // Bounded reliable event history + resync tracking.
    std::deque<LiveRecordedEvent> recent_events;
    std::vector<VisualCue> pending_visuals;
    std::vector<EffectVisual> effect_visuals;
    std::vector<ActiveSpell> active_spells;
    int32_t pending_heal = 0; // Controlled actor, consumed once by the next presentation frame.
    // Last three local outcomes, newest first.
    std::array<LiveRecordedEvent, 3> outcomes{};
    // A missing entry uses the area baseline. An empty optional hides a
    // collected item. Only dropped items own display rows, until picked up.
    struct GroundItem {
        glm::vec3 position{};
        server::ViewObjectRows visual;
        std::string name;
    };
    absl::flat_hash_map<uint64_t, std::optional<GroundItem>> item_transfers;
    uint64_t last_event_tick = 0;
    bool has_event_tick = false;
    bool resync_in_progress = false;

    // Latest authoritative rich conversation & journal snapshots (RNCV / RNJV).
    std::optional<server::SimConversationSnapshot> active_conversation;
    std::string observed_reply;
    std::deque<LiveDialogueLine> dialogue_history;
    uint64_t last_conversation_tick = 0;
    bool has_conversation_tick = false;

    std::optional<server::SimInventorySnapshot> inventory;
    std::optional<server::SimInventorySnapshot> loot;
    server::ItemInspection item_inspection;
    uint64_t loot_sequence = 0;
    absl::flat_hash_map<uint64_t, server::ObjectVisualSnapshot> pending_equipment_visuals;
    std::optional<server::SimJournalSnapshot> active_journal;
    uint64_t last_journal_tick = 0;
    bool has_journal_tick = false;

    // Live AreaViewSnapshot fetched over RNVI/RNWT (ObjectHandles match RNSP/RNSE).
    std::optional<server::AreaViewSnapshot> area_view;
    bool area_view_ready = false;

    // Outbound command sequencer + coalesced move_axis slot.
    uint64_t next_command_sequence = 1;
    std::deque<server::SimCommand> pending_commands;
    std::optional<server::SimCommand> pending_move_axis;
    bool last_move_axis_nonzero = false;
};

// Resets all session state to disconnected/empty without releasing allocations needlessly.
void reset_live_session(LivePlaySession& session) noexcept;

// Marks the session failed with an explicit diagnostic message.
void fail_live_session(LivePlaySession& session, std::string diagnostic);

// Parses an enriched server `session_ready` JSON payload into session metadata.
// Rejects malformed JSON, non-matching protocol version or world, or edit_workspace mode.
bool apply_live_session_ready_json(LivePlaySession& session, std::string_view json_bytes, std::string& error);

// Parses a paginated `dm_areas_chunk` JSON message emitted after `session_ready`
// for DM sessions on modules with >128 areas. Appends bounded area entries into
// session.dm_areas and resolves session.current_area_slot if not yet matched.
bool apply_live_dm_areas_chunk_json(LivePlaySession& session, std::string_view json_bytes, std::string& error);

[[nodiscard]] bool live_controlled_actor_dead(const LivePlaySession& session) noexcept;
[[nodiscard]] bool live_conversation_active(const LivePlaySession& session) noexcept;

// Dense read helpers (return nullptr if not present).
[[nodiscard]] const LiveActorState* find_live_actor(const LivePlaySession& session, ObjectHandle actor) noexcept;
[[nodiscard]] const LiveDoorState* find_live_door(const LivePlaySession& session, uint32_t door_index) noexcept;

// Batch Lane A pose frame ingestion (RNSP v1).
// Rejects non-finite receive_time_s, mismatched world, or stale/out-of-order ticks.
// Baseline frames clear existing actors and clear resync_in_progress; removed handles
// are pruned via O(1) swap-remove.
LiveIngestStats apply_live_pose_frames(LivePlaySession& session,
    std::span<const server::SimPoseFrame> frames,
    double receive_time_s);

// Batch Lane B reliable gameplay event ingestion (RNSE v1).
// Updates replicated doors, records bounded recent events, handles actor_entered,
// actor_left, and resync_required explicitly.
LiveIngestStats apply_live_event_batches(LivePlaySession& session,
    std::span<const server::SimEventBatch> batches);

// Batch Lane B rich conversation snapshot ingestion (RNCV v1).
// Drops mismatched world or stale ticks.
LiveIngestStats apply_live_conversation_snapshots(LivePlaySession& session,
    std::span<const server::SimConversationSnapshot> snapshots);

LiveIngestStats apply_live_equipment_visuals(LivePlaySession& session,
    std::span<server::ObjectVisualSnapshot> snapshots);
LiveIngestStats apply_live_inventory_snapshots(LivePlaySession& session,
    std::span<server::SimInventorySnapshot> snapshots);

// Batch Lane B actor journal snapshot ingestion (RNJV v1).
// Drops mismatched world or stale ticks.
LiveIngestStats apply_live_journal_snapshots(LivePlaySession& session,
    std::span<const server::SimJournalSnapshot> snapshots);

// Linearly interpolates actor positions & speeds and shortest-angle wraps yaw across
// each actor's previous -> current snapshot (t clamped to [0, 1]).
// Returns the number of poses written to output (0 when render_time_s is non-finite).
[[nodiscard]] size_t sample_interpolated_live_poses(const LivePlaySession& session,
    double render_time_s,
    std::span<LiveActorRenderPose> output) noexcept;

// Translates a batch of PreviewInputSample rows into queued SimCommands with
// latest-wins move_axis coalescing. Non-finite samples or unbound sessions are
// rejected explicitly without mutating queued commands.
LiveCommandBuildStats enqueue_live_preview_inputs(LivePlaySession& session,
    std::span<const PreviewInputSample> samples);

// Translates a batch of discrete gameplay action requests into queued SimCommands.
// Rejects invalid kinds, non-finite coordinates, unauthorized DM kinds, unbound
// sessions, or queue overflow.
LiveCommandBuildStats enqueue_live_actions(LivePlaySession& session,
    std::span<const LiveActionRequest> actions);

// Explicit singular (count = 1) DM command wrappers over enqueue_live_actions.
// Reject cleanly if session.role != dm, session is unbound, or parameters are out of range.
LiveCommandBuildStats enqueue_live_dm_jump_area(LivePlaySession& session,
    ObjectHandle target_actor, int32_t target_area_slot, glm::vec3 position,
    int32_t yaw_mrad = 0, bool auto_position = false);
LiveCommandBuildStats enqueue_live_dm_set_paused(LivePlaySession& session, bool paused);
LiveCommandBuildStats enqueue_live_dm_possess(LivePlaySession& session,
    ObjectHandle target_creature);
LiveCommandBuildStats enqueue_live_dm_set_vitals(LivePlaySession& session,
    ObjectHandle target_actor, int32_t hp_current);

// Packs queued move_axis and discrete commands into bounded RNSC v1 SimCommandPackets
// (<= sim_command_batch_limit commands per packet) with monotonic sequence numbers.
// Returns the number of packets written to output.
[[nodiscard]] size_t drain_live_command_packets(LivePlaySession& session,
    std::span<server::SimCommandPacket> output);

} // namespace nw::toolset
