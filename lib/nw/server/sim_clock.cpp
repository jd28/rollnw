#include "sim_clock.hpp"

#include <limits>

namespace nw::server {
namespace {

constexpr uint64_t ns_per_second = 1000000000ULL;
// Bounds delta_ns * ticks_per_second strictly below UINT64_MAX even at 1000 Hz.
constexpr uint64_t max_scaled_wall_delta_ns = 60ULL * ns_per_second;

} // namespace

bool initialize_sim_clock(SimClock& clock, uint64_t initial_wall_ns,
    uint32_t max_catchup_ticks, uint64_t ticks_per_second) noexcept
{
    if (clock.initialized
        || ticks_per_second < sim_min_ticks_per_second
        || ticks_per_second > sim_max_ticks_per_second
        || max_catchup_ticks == 0
        || max_catchup_ticks > sim_max_catchup_ticks_limit) {
        return false;
    }

    clock = SimClock{};
    clock.ticks_per_second = ticks_per_second;
    clock.last_wall_ns = initial_wall_ns;
    clock.max_catchup_ticks = max_catchup_ticks;
    clock.initialized = true;
    return true;
}

bool advance_sim_clock(SimClock& clock, uint64_t wall_ns, SimTickPlan& plan) noexcept
{
    plan = SimTickPlan{};
    if (!clock.initialized) {
        return false;
    }

    if (wall_ns < clock.last_wall_ns) {
        plan.paused = clock.paused;
        plan.wall_time_reversed = true;
        ++clock.total_backwards_clamps;
        return true;
    }

    const uint64_t delta_ns = wall_ns - clock.last_wall_ns;
    clock.last_wall_ns = wall_ns;

    if (clock.paused) {
        clock.accumulator = 0;
        plan.paused = true;
        return true;
    }

    uint64_t raw_ticks = 0;
    if (delta_ns > max_scaled_wall_delta_ns) {
        // Long stall (e.g. process suspend): compute exact whole-second ticks
        // safely without overflow, then apply the catchup cap below.
        const uint64_t whole_seconds = delta_ns / ns_per_second;
        const uint64_t rem_ns = delta_ns % ns_per_second;
        const uint64_t rem_scaled = clock.accumulator + rem_ns * clock.ticks_per_second;
        const uint64_t rem_ticks = rem_scaled / ns_per_second;
        const uint64_t max_u64 = std::numeric_limits<uint64_t>::max();
        if (whole_seconds > max_u64 / clock.ticks_per_second) {
            raw_ticks = max_u64;
        } else {
            const uint64_t sec_ticks = whole_seconds * clock.ticks_per_second;
            raw_ticks = sec_ticks > max_u64 - rem_ticks ? max_u64 : sec_ticks + rem_ticks;
        }
        clock.accumulator = rem_scaled % ns_per_second;
    } else {
        clock.accumulator += delta_ns * clock.ticks_per_second;
        raw_ticks = clock.accumulator / ns_per_second;
        clock.accumulator %= ns_per_second;
    }

    if (raw_ticks == 0) {
        return true;
    }

    plan.first_tick = clock.current_tick + 1;
    if (raw_ticks > clock.max_catchup_ticks) {
        plan.tick_count = clock.max_catchup_ticks;
        const uint64_t dropped = raw_ticks - clock.max_catchup_ticks;
        plan.dropped_overrun_ticks = dropped > std::numeric_limits<uint32_t>::max()
            ? std::numeric_limits<uint32_t>::max()
            : static_cast<uint32_t>(dropped);
        clock.total_overrun_ticks += dropped;
        // Spiral-of-death recovery: shed residual debt so subsequent frames
        // resume cleanly from wall_ns instead of permanently chasing catchup.
        clock.accumulator = 0;
    } else {
        plan.tick_count = static_cast<uint32_t>(raw_ticks);
    }

    clock.current_tick += plan.tick_count;
    return true;
}

bool set_sim_clock_paused(SimClock& clock, bool paused, uint64_t wall_ns) noexcept
{
    if (!clock.initialized) {
        return false;
    }
    clock.paused = paused;
    clock.accumulator = 0;
    if (wall_ns > clock.last_wall_ns) {
        clock.last_wall_ns = wall_ns;
    }
    return true;
}

uint64_t ns_until_next_sim_tick(const SimClock& clock) noexcept
{
    if (!clock.initialized || clock.paused || clock.ticks_per_second == 0) {
        return 0;
    }
    const uint64_t remaining_scaled = clock.accumulator < ns_per_second
        ? (ns_per_second - clock.accumulator)
        : 0;
    return (remaining_scaled + clock.ticks_per_second - 1) / clock.ticks_per_second;
}

} // namespace nw::server
