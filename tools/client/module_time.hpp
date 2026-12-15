#pragma once

#include <cmath>
#include <cstdint>

namespace nw::toolset {

// Imported from the mounted module in the editor or session_ready in play.
// Normalize at the boundary before advancing a clock.
struct ModuleTimeConfig {
    uint8_t start_hour = 13;
    uint8_t dawn_hour = 6;
    uint8_t dusk_hour = 18;
    uint8_t minutes_per_hour = 2;
    uint64_t ticks_per_second = 60;

    bool operator==(const ModuleTimeConfig&) const = default;

    [[nodiscard]] ModuleTimeConfig normalized() const noexcept
    {
        auto result = *this;
        if (start_hour >= 24) { result.start_hour = 13; }
        if (dawn_hour >= 24 || dusk_hour >= 24 || dawn_hour == dusk_hour) {
            result.dawn_hour = 6;
            result.dusk_hour = 18;
        }
        if (minutes_per_hour < 1 || minutes_per_hour > 60) { result.minutes_per_hour = 2; }
        if (ticks_per_second < 1 || ticks_per_second > 1000) { result.ticks_per_second = 60; }
        return result;
    }

    // The editor advances its current hour. Live play samples from start_hour.
    [[nodiscard]] double hour_after(double hour, double seconds) const noexcept
    {
        if (!(seconds > 0) || !std::isfinite(seconds)) { return hour; }
        return std::fmod(hour + seconds / (60.0 * minutes_per_hour), 24.0);
    }

    // A game hour in [0,24) maps to a renderer phase with dawn at 0 and
    // dusk at 0.5, including modules whose daylight crosses midnight.
    [[nodiscard]] double phase_at_hour(double hour) const noexcept
    {
        const double daylight = (dusk_hour - dawn_hour + 24) % 24;
        const double since_dawn = hour < dawn_hour ? hour + 24.0 - dawn_hour : hour - dawn_hour;
        return since_dawn < daylight
            ? 0.5 * since_dawn / daylight
            : 0.5 + 0.5 * (since_dawn - daylight) / (24.0 - daylight);
    }
};

} // namespace nw::toolset
