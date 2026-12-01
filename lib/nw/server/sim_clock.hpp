#pragma once

#include "../kernel/EventSystem.hpp"

#include <cstdint>

namespace nw::server {

constexpr uint64_t sim_default_ticks_per_second = kernel::ticks_per_second;
constexpr uint64_t sim_min_ticks_per_second = 1;
constexpr uint64_t sim_max_ticks_per_second = 1000;
constexpr uint32_t sim_default_max_catchup_ticks = 4;
constexpr uint32_t sim_max_catchup_ticks_limit = 60;

// True singleton per module instance (one authoritative gameplay clock owns all
// areas in the instance; batch semantics do not apply to the clock itself).
// Exact integer rational accumulator in units of 1 / (ticks_per_second * 1e9) s
// avoids floating-point drift across multi-day server uptimes.
struct SimClock {
    uint64_t ticks_per_second = sim_default_ticks_per_second;
    uint64_t current_tick = 0;
    uint64_t last_wall_ns = 0;
    uint64_t accumulator = 0;
    uint64_t total_overrun_ticks = 0;
    uint64_t total_backwards_clamps = 0;
    uint32_t max_catchup_ticks = sim_default_max_catchup_ticks;
    bool initialized = false;
    bool paused = false;
};

struct SimTickPlan {
    uint64_t first_tick = 0;
    uint32_t tick_count = 0;
    uint32_t dropped_overrun_ticks = 0;
    bool paused = false;
    bool wall_time_reversed = false;
};

// Rejects ticks_per_second outside 1..1000 or max_catchup_ticks outside 1..60,
// or an already initialized clock. Failure leaves clock unchanged.
bool initialize_sim_clock(SimClock& clock, uint64_t initial_wall_ns,
    uint32_t max_catchup_ticks = sim_default_max_catchup_ticks,
    uint64_t ticks_per_second = sim_default_ticks_per_second) noexcept;

// Advances the authoritative fixed-step clock to monotonic wall_ns.
// Out-of-range policies:
// - Uninitialized clock: returns false, clears plan.
// - Reversed wall_ns (< last_wall_ns): clamps delta to 0, emits 0 ticks, sets
//   plan.wall_time_reversed = true and increments total_backwards_clamps.
// - Paused clock: updates last_wall_ns, clears accumulator, emits 0 ticks
//   (never accumulates elapsed wall time while paused).
// - Overrun (> max_catchup_ticks due): emits max_catchup_ticks, clears
//   accumulator to prevent spiral-of-death backlog, records dropped_overrun_ticks.
bool advance_sim_clock(SimClock& clock, uint64_t wall_ns, SimTickPlan& plan) noexcept;

// Pauses or resumes gameplay time at a completed tick boundary. Resets residual
// sub-tick accumulator and advances last_wall_ns to at least wall_ns so resume
// never bursts elapsed wall time.
bool set_sim_clock_paused(SimClock& clock, bool paused, uint64_t wall_ns) noexcept;

// Returns exact ceiling nanoseconds remaining until the next logical tick,
// or 0 if uninitialized or paused.
[[nodiscard]] uint64_t ns_until_next_sim_tick(const SimClock& clock) noexcept;

} // namespace nw::server
