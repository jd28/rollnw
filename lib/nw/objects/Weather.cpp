#include "Weather.hpp"

#include <algorithm>
#include <cmath>

namespace nw {

bool valid_weather_keys(std::span<const WeatherKey> keys) noexcept
{
    const auto unit = [](float x) { return x >= 0 && x <= 1; };
    if (keys.size() > max_weather_keys) { return false; }
    for (const auto& [seconds, s] : keys) {
        if (!(seconds >= 0.1f && seconds <= 86400.0f)
            || !unit(s.rain) || !unit(s.snow) || !unit(s.cloud_cover)
            || !unit(s.haze) || !unit(s.lightning) || !unit(s.wetness)
            || !(s.wind_x * s.wind_x + s.wind_y * s.wind_y <= 1.000001f)) {
            return false;
        }
    }
    return true;
}

WeatherState sample_weather_keys(std::span<const WeatherKey> keys, double seconds) noexcept
{
    if (keys.empty()) { return {}; }
    if (keys.size() == 1 || !std::isfinite(seconds) || seconds <= 0) { return keys.front().state; }
    double period = 0;
    for (const auto& key : keys) {
        period += key.seconds;
    }
    if (!(period > 0)) { return {}; }
    seconds = std::fmod(seconds, period);
    for (size_t i = 0; i < keys.size(); ++i) {
        if (seconds < keys[i].seconds) {
            const auto& a = keys[i].state;
            const auto& b = keys[(i + 1) % keys.size()].state;
            const float t = static_cast<float>(seconds / keys[i].seconds);
            const float w = t * t * (3 - 2 * t);
            return {std::lerp(a.rain, b.rain, w), std::lerp(a.snow, b.snow, w),
                std::lerp(a.wind_x, b.wind_x, w), std::lerp(a.wind_y, b.wind_y, w),
                std::lerp(a.cloud_cover, b.cloud_cover, w), std::lerp(a.haze, b.haze, w),
                std::lerp(a.lightning, b.lightning, w), std::lerp(a.wetness, b.wetness, w)};
        }
        seconds -= keys[i].seconds;
    }
    return keys.front().state;
}

} // namespace nw
