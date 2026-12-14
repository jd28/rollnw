#pragma once

#include <cstddef>
#include <span>

namespace nw {

// Dimensionless channels in [0,1]. Wind is a horizontal velocity fraction
// in the unit disk. Haze controls extinction, wetness controls surfaces.
struct WeatherState {
    float rain = 0, snow = 0;
    float wind_x = 0, wind_y = 0;
    float cloud_cover = 0, haze = 0, lightning = 0, wetness = 0;
    bool operator==(const WeatherState&) const = default;
};

// A key owns the time to the following key, including the last-to-first leg.
struct WeatherKey {
    float seconds = 1;
    WeatherState state;
    bool operator==(const WeatherKey&) const = default;
};

inline constexpr size_t max_weather_keys = 64;

[[nodiscard]] bool valid_weather_keys(std::span<const WeatherKey> keys) noexcept;
// Sample a validated, looping track. An empty track supplies clear weather.
[[nodiscard]] WeatherState sample_weather_keys(std::span<const WeatherKey> keys, double seconds) noexcept;

} // namespace nw
