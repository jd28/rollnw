#pragma once

#include "preview_scene.hpp"

#include <optional>
#include <string_view>

namespace nw::render::viewer {

inline constexpr float kAreaDayNightCycleSeconds = 45.0f;

enum class AreaLightingMode {
    authored,
    inspection_daylight,
};

// Frame-only changes preserve the current day/night phase and light indices.
[[nodiscard]] AreaWeather with_area_frame_inputs(AreaWeather weather, const AreaWeather& inputs) noexcept;
[[nodiscard]] bool supports_area_day_night_cycle(const PreviewScene& scene) noexcept;
[[nodiscard]] bool area_directional_shadows_enabled(
    const PreviewScene& scene) noexcept;
[[nodiscard]] float normalize_area_day_night_elapsed_seconds(float elapsed_seconds) noexcept;
[[nodiscard]] float initial_area_day_night_elapsed_seconds(const PreviewScene& scene) noexcept;
bool sync_area_day_night_state(PreviewScene& scene, float elapsed_seconds, bool log_transition = false);

[[nodiscard]] Lighting resolve_preview_scene_lighting(
    const PreviewScene& scene,
    float area_day_night_elapsed_seconds,
    AreaLightingMode mode = AreaLightingMode::authored);
[[nodiscard]] LightingSpace resolve_preview_scene_lighting_space(
    const PreviewScene& scene,
    AreaLightingMode mode = AreaLightingMode::authored) noexcept;
[[nodiscard]] SceneFog resolve_preview_scene_fog(
    const PreviewScene& scene, float area_day_night_elapsed_seconds, bool authored_area_fog_enabled);
// Real elapsed seconds, independent of the optional accelerated day/night preview.
[[nodiscard]] WeatherState resolve_area_weather(const PreviewScene& scene, double seconds) noexcept;
// Presets use the same wind and cloud response for editor and command inputs.
// Reject non-precipitation types or intensities outside [0, 1].
[[nodiscard]] std::optional<WeatherState> precipitation_preset(SceneWeatherType type, float amount) noexcept;
[[nodiscard]] std::optional<WeatherState> parse_weather_preset(std::string_view arg) noexcept;
// One per viewport. Keep across in-place edits and clear with the scene clock.
// The forecast uses weather time. Visual drift follows local animation time.
struct AreaWeatherFrame {
    WeatherState forecast;
    WeatherState displayed;
    glm::dvec2 cloud_offset{0.0};
    float scene_seconds = 0;
    bool weather_overridden = false;
    bool wind_overridden = false;
};

void apply_scene_weather(RenderContext& frame, AreaWeatherFrame& weather, const PreviewScene& scene, double seconds,
    const std::optional<WeatherState>& weather_override = {},
    const std::optional<glm::vec2>& wind_override = {}) noexcept;

} // namespace nw::render::viewer
