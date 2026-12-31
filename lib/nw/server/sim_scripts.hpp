#pragma once

#include "../objects/ObjectHandle.hpp"
#include "../smalls/runtime.hpp"
#include "sim_world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace nw::server {

constexpr uint64_t sim_default_per_call_gas_limit = 50'000;
constexpr uint64_t sim_default_per_tick_gas_budget = 500'000;
constexpr uint32_t sim_default_heartbeat_interval_ticks = 360; // 6.0s at 60 Hz
constexpr uint64_t sim_default_gc_step_time_budget_us = 500;   // 0.5 ms target budget per tick
constexpr size_t sim_default_gc_work_budget = 256;
constexpr size_t sim_default_gc_minor_trigger_bytes = 256 * 1024;
constexpr size_t sim_default_gc_minor_trigger_allocs = 65536;
constexpr size_t sim_default_gc_major_trigger_bytes = 8 * 1024 * 1024;
constexpr size_t sim_gc_histogram_capacity = 4096;

enum class SimScriptKind : uint8_t {
    none = 0,
    area_enter = 1,
    area_exit = 2,
    area_heartbeat = 3,
    creature_heartbeat = 4,
    trigger_enter = 5,
    trigger_exit = 6,
    trigger_heartbeat = 7,
    custom = 8,
    module_event = 9,
    creature_event = 10,
    door_event = 11,
    placeable_event = 12,
};

enum class SimScriptStatus : uint8_t {
    ok = 0,
    missing = 1,
    gas_exhausted = 2,
    runtime_error = 3,
    tick_budget_exhausted = 4,
};

struct SimScriptBudget {
    uint64_t per_call_gas_limit = sim_default_per_call_gas_limit;
    uint64_t per_tick_gas_budget = sim_default_per_tick_gas_budget;
    uint32_t heartbeat_interval_ticks = sim_default_heartbeat_interval_ticks;
    uint64_t gc_step_time_budget_us = sim_default_gc_step_time_budget_us;
    size_t gc_work_budget = sim_default_gc_work_budget;
    size_t gc_minor_trigger_bytes = sim_default_gc_minor_trigger_bytes;
    size_t gc_minor_trigger_allocs = sim_default_gc_minor_trigger_allocs;
    size_t gc_major_trigger_bytes = sim_default_gc_major_trigger_bytes;
};

// Flat descriptor for one bounded Smalls script invocation inside a tick batch.
// Module/function/params views must remain valid for the duration of dispatch_sim_scripts.
struct SimScriptCall {
    StringView module;
    StringView function;
    ObjectHandle self{};
    ObjectHandle other{};
    AreaInstanceId area{};
    SimScriptKind kind = SimScriptKind::custom;
    std::span<const std::pair<String, String>> params{};
};

// Owner-thread output of one script batch. Only successful creature handlers
// declaring core.combat.AttackTarget produce rows. Consume before the next tick.
struct SimScriptAttack {
    ObjectHandle actor{};
    ObjectHandle target{};
    AreaInstanceId area{};
};

struct SimScriptTickStats {
    size_t requested = 0;
    size_t dispatched = 0;
    size_t succeeded = 0;
    size_t missing = 0;
    size_t gas_exhausted = 0;
    size_t errors = 0;
    size_t skipped_budget = 0;
    uint64_t total_gas_used = 0;
    uint64_t dispatch_overhead_ns = 0;
    uint64_t vm_exec_ns = 0;
};

// Fixed-size ring buffer of incremental GC step pause durations (nanoseconds).
// Zero heap allocations on the hot tick path.
struct SimGcHistogram {
    std::array<uint64_t, sim_gc_histogram_capacity> samples_ns{};
    size_t count = 0;
    size_t write_index = 0;
    uint64_t total_steps = 0;
    uint64_t minor_steps = 0;
    uint64_t major_steps = 0;
    uint64_t total_pause_ns = 0;
    uint64_t max_pause_ns = 0;

    void reset() noexcept
    {
        count = 0;
        write_index = 0;
        total_steps = 0;
        minor_steps = 0;
        major_steps = 0;
        total_pause_ns = 0;
        max_pause_ns = 0;
    }

    void record(uint64_t pause_ns, bool is_major) noexcept
    {
        samples_ns[write_index] = pause_ns;
        write_index = (write_index + 1) % sim_gc_histogram_capacity;
        if (count < sim_gc_histogram_capacity) {
            ++count;
        }
        ++total_steps;
        if (is_major) {
            ++major_steps;
        } else {
            ++minor_steps;
        }
        total_pause_ns += pause_ns;
        if (pause_ns > max_pause_ns) {
            max_pause_ns = pause_ns;
        }
    }
};

struct SimGcSummary {
    uint64_t total_steps = 0;
    uint64_t minor_steps = 0;
    uint64_t major_steps = 0;
    uint64_t sample_count = 0;
    uint64_t p50_ns = 0;
    uint64_t p95_ns = 0;
    uint64_t p99_ns = 0;
    uint64_t max_ns = 0;
    uint64_t total_ns = 0;
};

// Accumulates into the current tick's stats, counting gas already used by
// delayed commands. Start each tick with zeroed stats.
// Executes a batch of Smalls script calls under strict per-call and per-tick gas
// limits. A runaway or failing script terminates at its gas/error boundary and
// never crashes or starves subsequent scripts in the batch (subject to the
// aggregate per_tick_gas_budget). Mismatched spans reject without mutating state.
bool dispatch_sim_scripts(nw::smalls::Runtime& rt, const SimScriptBudget& budget,
    std::span<const SimScriptCall> calls,
    std::span<SimScriptStatus> out_status,
    SimScriptTickStats& out_stats, std::vector<SimScriptAttack>* attacks = nullptr);

// Runs at most one bounded incremental GC step at the end of a simulation tick (S8).
// Advances major marking when active; otherwise steps an active or threshold-triggered
// minor cycle using budget.gc_step_time_budget_us and budget.gc_work_budget.
// Returns the measured pause duration in nanoseconds (0 if no GC work was needed).
uint64_t step_sim_gc(nw::smalls::Runtime& rt, const SimScriptBudget& budget,
    SimGcHistogram& histogram);

// Summarizes recorded pause samples into p50/p95/p99/max nanoseconds.
[[nodiscard]] SimGcSummary summarize_sim_gc_histogram(const SimGcHistogram& histogram);

} // namespace nw::server
