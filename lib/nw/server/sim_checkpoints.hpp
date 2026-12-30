#pragma once

#include "../nav/NavGeometry.hpp"
#include "sim_runtime.hpp"

#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace nw::server {

constexpr uint16_t live_checkpoint_format_version = 3;
constexpr uint32_t live_checkpoint_max_areas = sim_max_areas;
constexpr uint32_t live_checkpoint_max_actors_per_area = sim_max_actors_per_area;
constexpr uint32_t live_checkpoint_max_doors_per_area = 1024;
constexpr uint32_t live_checkpoint_max_locals_per_actor = 256;
constexpr uint32_t live_checkpoint_max_journal_rows = 16384;
constexpr uint32_t live_checkpoint_max_name_bytes = 256;
constexpr uint32_t live_checkpoint_max_string_bytes = 4096;
constexpr size_t live_checkpoint_max_payload_bytes = 32u * 1024u * 1024u;
constexpr uint32_t live_checkpoint_default_interval_sec = 60;
constexpr uint32_t live_checkpoint_max_interval_sec = 86400;

enum class LiveCheckpointLocalType : uint8_t {
    integer = 1,
    floating = 2,
    string = 3,
};

struct LiveCheckpointLocalVar {
    std::string name;
    LiveCheckpointLocalType type = LiveCheckpointLocalType::integer;
    int32_t integer = 0;
    float floating = 0.0f;
    std::string string;

    bool operator==(const LiveCheckpointLocalVar&) const = default;
};

struct LiveCheckpointDoorRow {
    uint32_t door_index = 0;
    nav::NavDoorState state = nav::NavDoorState::closed;
    uint8_t side = 0;

    bool operator==(const LiveCheckpointDoorRow&) const = default;
};

struct LiveCheckpointActorRow {
    uint32_t authored_slot = 0;
    std::string resref;
    std::string tag;
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
    uint16_t pose_flags = pose_flag_none;
    bool has_vitals = false;
    int32_t hp_current = 0;
    int32_t hp_max = 0;
    std::vector<LiveCheckpointLocalVar> locals;
    glm::vec3 scale{1.0f};

    bool operator==(const LiveCheckpointActorRow&) const = default;
};

struct LiveCheckpointAreaRow {
    std::string template_resref;
    uint32_t occurrence = 0;
    std::array<uint64_t, 4> area_rng_state{};
    std::vector<LiveCheckpointDoorRow> doors;
    std::vector<LiveCheckpointActorRow> actors;

    bool operator==(const LiveCheckpointAreaRow&) const = default;
};

struct LiveCheckpointJournalRow {
    std::string area_template_resref;
    uint32_t area_occurrence = 0;
    uint32_t actor_slot = 0;
    std::string actor_resref;
    std::string actor_tag;
    std::string quest_tag;
    uint32_t entry_id = 0;
    uint32_t xp_awarded = 0;
    uint64_t updated_tick = 0;
    bool completed = false;

    gameplay::JournalObjective objective;

    bool operator==(const LiveCheckpointJournalRow&) const = default;
};

// Self-contained owned frozen-cut snapshot of portable live simulation state
// (RNLC v1/v2/v3). Completely separate from authoring WorkspaceStore. Contains ZERO
// ObjectHandles, ZERO VM stacks/closures/pointers, and ZERO live native borrows,
// so handing it off to the background writer thread requires no locking against
// the 60 Hz simulation loop.
//
// Transient runtime state intentionally NOT persisted (resets cleanly on restart):
//   - Active navigation routes & pending pathfind FIFOs
//   - In-flight combat swings & CombatSchedulerState auto-attack rows
//   - Pending Smalls callbacks and their captured variables
//   - Active NPC/player conversations
//   - Transient client network sessions & join-spawned player actors
//   - Per-tick event/trigger-crossing staging buffers
struct LiveCheckpointSnapshot {
    uint64_t seed = 0;
    uint64_t current_tick = 0;
    uint64_t ticks_per_second = sim_default_ticks_per_second;
    std::array<uint64_t, 4> world_rng_state{};
    std::vector<LiveCheckpointAreaRow> areas;
    std::vector<LiveCheckpointJournalRow> journal_rows;

    bool operator==(const LiveCheckpointSnapshot&) const = default;
};

// Batch RNLC v1/v2/v3 binary codec with XXH3-64 payload integrity check and explicit
// count/size/range bounds. Both transforms are atomic: on any failure, `outputs`
// is left completely untouched and `error` describes the rejection.
// Singular callers pass span{&item, 1}.
bool encode_live_checkpoints(std::span<const LiveCheckpointSnapshot> inputs,
    std::span<std::string> outputs, std::string& error);

bool decode_live_checkpoints(std::span<const std::string_view> inputs,
    std::span<LiveCheckpointSnapshot> outputs, std::string& error);

// Owner-thread frozen-cut capture (zero disk I/O). Copies portable live mutable
// state from `runtime` into `out_snapshot`. Returns false without mutating
// `out_snapshot` if `runtime` is uninitialized or exceeds checkpoint caps.
bool capture_live_checkpoint(const SimRuntime& runtime,
    LiveCheckpointSnapshot& out_snapshot,
    uint64_t* out_capture_ns = nullptr);

// Validates and restores a frozen-cut `snapshot` into an initialized `runtime`.
// Performs full structural/identity validation before mutating `runtime`; any
// area/door/actor/journal mismatch fails loudly with `diagnostic`.
// Restores tick/seed/PRNG state, door states (syncing nav door obstacles),
// actor poses/scales/vitals/dead flags/scalar locals, journal rows, and reindexes
// spatial buckets in one batch.
bool restore_live_checkpoint(SimRuntime& runtime,
    const LiveCheckpointSnapshot& snapshot,
    std::string& diagnostic);

// Synchronous cold disk helpers (used for startup resume and clean-shutdown flush).
bool write_live_checkpoint_file_sync(const LiveCheckpointSnapshot& snapshot,
    const std::filesystem::path& target_path,
    std::string& error,
    uint64_t* out_bytes_written = nullptr,
    uint64_t* out_write_ns = nullptr);

bool read_live_checkpoint_file(const std::filesystem::path& path,
    LiveCheckpointSnapshot& out_snapshot,
    std::string& error);

struct LiveCheckpointWriterStats {
    uint64_t submitted_count = 0;
    uint64_t completed_count = 0;
    uint64_t failed_count = 0;
    uint64_t busy_rejected_count = 0;
    uint64_t last_completed_tick = 0;
    uint64_t last_bytes_written = 0;
    uint64_t last_write_ns = 0;
    bool in_flight = false;
    bool running = false;
    std::string last_error;
};

// Documented singleton per live simulation host: one process owns one persistent
// background checkpoint writer thread with a bounded 1-slot handoff. Never
// overlaps two disk writers and never queues unbounded snapshots.
struct LiveCheckpointWriter {
    LiveCheckpointWriter() = default;
    ~LiveCheckpointWriter();
    LiveCheckpointWriter(const LiveCheckpointWriter&) = delete;
    LiveCheckpointWriter& operator=(const LiveCheckpointWriter&) = delete;

    mutable std::mutex mutex;
    std::condition_variable cv;
    std::thread worker;
    bool running = false;
    bool stop_requested = false;
    bool has_pending = false;
    bool working = false;
    uint64_t temp_seq = 0;
    LiveCheckpointSnapshot pending_snapshot;
    std::filesystem::path pending_target;
    LiveCheckpointWriterStats stats;
};

bool start_live_checkpoint_writer(LiveCheckpointWriter& writer);
void stop_live_checkpoint_writer(LiveCheckpointWriter& writer) noexcept;

// Non-blocking 1-slot handoff from owner thread to background writer.
// Returns false (incrementing `busy_rejected_count` when busy) if the writer is
// not running, stopping, target_path is empty, or a write is already in flight.
bool try_submit_live_checkpoint(LiveCheckpointWriter& writer,
    LiveCheckpointSnapshot&& snapshot,
    std::filesystem::path target_path);

// Non-blocking owner-thread status poll.
void poll_live_checkpoint_writer(const LiveCheckpointWriter& writer,
    LiveCheckpointWriterStats& out_stats);

enum class LiveCheckpointTickStatus : uint8_t {
    disabled = 0,
    idle = 1,
    submitted = 2,
    deferred_busy = 3,
    capture_failed = 4,
};

// Documented singleton per live simulation host: tracks periodic cadence,
// manual requests, and dirty state strictly for RunMode::live_game.
struct LiveCheckpointScheduler {
    std::filesystem::path target_path;
    uint64_t interval_ticks = 0;
    uint64_t last_checkpoint_tick = 0;
    uint64_t last_capture_ns = 0;
    bool has_checkpointed = false;
    bool manual_requested = false;
    bool dirty = false;
    bool enabled = false;
};

void configure_live_checkpoint_scheduler(LiveCheckpointScheduler& scheduler,
    std::filesystem::path target_path,
    uint64_t interval_ticks,
    uint64_t current_tick = 0);

void request_live_checkpoint(LiveCheckpointScheduler& scheduler) noexcept;
void mark_live_checkpoint_dirty(LiveCheckpointScheduler& scheduler) noexcept;

// Owner-thread non-blocking scheduler tick. Strictly gated to RunMode::live_game
// (returns disabled in preview_game / edit_workspace). Checks writer availability
// before paying capture cost so busy ticks perform zero capture allocations.
LiveCheckpointTickStatus tick_live_checkpoint_scheduler(LiveCheckpointScheduler& scheduler,
    const SimRuntime& runtime,
    LiveCheckpointWriter& writer,
    std::string& diagnostic);

// Clean-shutdown flush: drains and stops the background writer so two writers
// never overlap, then captures and synchronously writes one final checkpoint.
bool flush_live_checkpoint_shutdown(LiveCheckpointScheduler& scheduler,
    const SimRuntime& runtime,
    LiveCheckpointWriter& writer,
    std::string& diagnostic,
    uint64_t* out_bytes_written = nullptr,
    uint64_t* out_write_ns = nullptr);

} // namespace nw::server
