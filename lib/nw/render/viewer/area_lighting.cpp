#include "area_lighting.hpp"

#include "scene_lights.hpp"

#include <nw/log.hpp>
#include <nw/objects/Area.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string_view>

#include <glm/gtc/constants.hpp>

namespace nw::render::viewer {
namespace {

glm::vec3 srgb8_to_linear(uint32_t packed)
{
    const auto decode = [](uint8_t channel) {
        return std::pow(static_cast<float>(channel) / 255.0f, 2.2f);
    };
    return glm::vec3{
        decode(static_cast<uint8_t>(packed & 0xffu)),
        decode(static_cast<uint8_t>((packed >> 8u) & 0xffu)),
        decode(static_cast<uint8_t>((packed >> 16u) & 0xffu)),
    };
}

glm::vec3 authored_light_color(uint32_t packed, const glm::vec3& fallback)
{
    if ((packed & 0x00ffffffu) == 0u) {
        return fallback;
    }

    const auto decoded = srgb8_to_linear(packed);
    if (std::max(decoded.x, std::max(decoded.y, decoded.z)) <= 1.0e-4f) {
        return fallback;
    }
    return decoded;
}

float saturate(float value)
{
    return std::clamp(value, 0.0f, 1.0f);
}

float smooth_blend(float edge0, float edge1, float value)
{
    if (edge0 == edge1) {
        return value >= edge1 ? 1.0f : 0.0f;
    }
    const float t = saturate((value - edge0) / (edge1 - edge0));
    return t * t * (3.0f - 2.0f * t);
}

glm::vec3 mix_vec3(const glm::vec3& a, const glm::vec3& b, float t)
{
    return a + (b - a) * t;
}

glm::vec2 direction_from_angle(float angle) noexcept
{
    return glm::vec2{std::cos(angle), std::sin(angle)};
}

glm::vec3 celestial_direction(float azimuth, float height)
{
    const glm::vec3 dir{
        std::cos(azimuth),
        std::sin(azimuth),
        std::max(height, 0.08f),
    };
    return glm::normalize(dir);
}

float area_cycle_time(const PreviewScene& scene, float elapsed_seconds)
{
    if (!scene.is_area || scene.area_weather.day_night_cycle == 0) {
        return scene.area_weather.is_night ? 0.75f : 0.25f;
    }
    return normalize_area_day_night_elapsed_seconds(elapsed_seconds) / kAreaDayNightCycleSeconds;
}

float twilight_weighted_cycle_time(float cycle_t)
{
    return cycle_t;
}

struct AreaCycleWeights {
    float cycle_t = 0.25f;
    float orbit_angle = glm::half_pi<float>();
    float sun_height = 1.0f;
    float sun_weight = 1.0f;
    float moon_weight = 0.0f;
    float azimuth = 0.0f;
    float dusk_strength = 0.0f;
};

AreaCycleWeights resolve_area_cycle_weights(const PreviewScene& scene, float elapsed_seconds)
{
    AreaCycleWeights result{};
    result.cycle_t = twilight_weighted_cycle_time(area_cycle_time(scene, elapsed_seconds));
    result.orbit_angle = result.cycle_t * glm::two_pi<float>();
    result.sun_height = std::sin(result.orbit_angle);
    result.sun_weight = smooth_blend(-0.38f, 0.34f, result.sun_height);
    result.moon_weight = 1.0f - result.sun_weight;
    result.azimuth = result.orbit_angle - glm::half_pi<float>();
    const float twilight = 1.0f - std::abs(result.sun_weight * 2.0f - 1.0f);
    result.dusk_strength = twilight * twilight;
    return result;
}

Lighting unlit_preview_lighting()
{
    Lighting result{};
    result.key_intensity = 0.0f;
    result.fill_intensity = 0.0f;
    result.rim_intensity = 0.0f;
    result.ambient = glm::vec3{0.0f};
    return result;
}

// glTF previews carry their own authored lighting and render unlit.
Lighting gltf_preview_lighting()
{
    return unlit_preview_lighting();
}

Lighting area_inspection_daylight_lighting(const PreviewScene& scene)
{
    constexpr float key_azimuth = -0.65f;
    constexpr float key_height = 0.72f;

    Lighting result{};
    result.key_direction = celestial_direction(key_azimuth, key_height);
    result.key_color = authored_light_color(scene.area_weather.color_sun_diffuse, glm::vec3{1.0f, 0.96f, 0.86f});
    result.key_intensity = 1.10f;
    result.fill_direction = celestial_direction(key_azimuth + 1.8f, 0.22f);
    result.fill_color = glm::vec3{0.42f, 0.48f, 0.58f};
    result.fill_intensity = 0.22f;
    result.rim_direction = celestial_direction(key_azimuth + glm::pi<float>(), 0.16f);
    result.rim_color = result.key_color;
    result.rim_intensity = 0.08f;
    result.ambient = authored_light_color(scene.area_weather.color_sun_ambient, glm::vec3{0.25f, 0.26f, 0.27f})
        * 0.38f;
    return result;
}

Lighting area_authored_celestial_lighting(const PreviewScene& scene, float elapsed_seconds)
{
    const bool interior = (scene.area_flags & nw::AreaFlags::interior) != nw::AreaFlags::none;
    const bool underground = (scene.area_flags & nw::AreaFlags::underground) != nw::AreaFlags::none;
    const bool camera_relative = interior || underground;

    // NWN:EE-style steady celestial angles: keep sun and moon directions fixed
    // across day and night so fast module-time clocks (e.g. 2 min/hour = 30x
    // real time) do not cause shadows to visibly creep across the ground.
    // Smoothly dip directional key intensity across twilight crossover so sun
    // shadows fade out cleanly before moon shadows fade in.
    constexpr float kSunAzimuth = -0.65f;
    constexpr float kSunHeight = 0.72f;
    constexpr float kMoonAzimuth = 2.15f;
    constexpr float kMoonHeight = 0.52f;

    float night_weight = 0.0f;
    float key_azimuth = kSunAzimuth;
    float key_height = kSunHeight;
    float twilight_fade = 1.0f;
    if (scene.area_weather.day_night_cycle != 0) {
        const auto cycle = resolve_area_cycle_weights(scene, elapsed_seconds);
        night_weight = cycle.moon_weight;
        const bool moon_dominant = night_weight > 0.5f;
        key_azimuth = moon_dominant ? kMoonAzimuth : kSunAzimuth;
        key_height = moon_dominant ? kMoonHeight : kSunHeight;
        const float distance_from_crossover = std::abs(night_weight * 2.0f - 1.0f);
        twilight_fade = smooth_blend(0.0f, 0.55f, distance_from_crossover);
    } else {
        night_weight = scene.area_weather.is_night != 0 ? 1.0f : 0.0f;
        key_azimuth = night_weight > 0.5f ? kMoonAzimuth : kSunAzimuth;
        key_height = night_weight > 0.5f ? kMoonHeight : kSunHeight;
    }

    const glm::vec3 sun_key_color = authored_light_color(
        scene.area_weather.color_sun_diffuse, glm::vec3{1.0f, 0.96f, 0.86f});
    const glm::vec3 moon_key_color = authored_light_color(
        scene.area_weather.color_moon_diffuse, glm::vec3{0.78f, 0.82f, 1.0f});
    const glm::vec3 sun_ambient = authored_light_color(
        scene.area_weather.color_sun_ambient, glm::vec3{0.25f, 0.26f, 0.27f});
    const glm::vec3 moon_ambient = authored_light_color(
        scene.area_weather.color_moon_ambient, glm::vec3{0.10f, 0.12f, 0.16f});

    Lighting result{};
    if (!camera_relative) {
        result.key_direction = celestial_direction(key_azimuth, key_height);
        result.fill_direction = celestial_direction(key_azimuth + 1.8f, 0.18f);
        result.rim_direction = celestial_direction(key_azimuth + glm::pi<float>(), 0.12f);
    }

    result.key_color = mix_vec3(sun_key_color, moon_key_color, night_weight);
    result.key_intensity = glm::mix(1.00f, 0.80f, night_weight) * twilight_fade;
    result.fill_color = mix_vec3(glm::vec3{0.34f, 0.39f, 0.48f},
        glm::vec3{0.20f, 0.24f, 0.34f}, night_weight);
    result.fill_intensity = glm::mix(0.14f, 0.055f, night_weight);
    result.rim_color = result.key_color;
    result.rim_intensity = glm::mix(0.05f, 0.030f, night_weight) * twilight_fade;

    const float ambient_scale = glm::mix(0.75f, 1.10f, night_weight);
    result.ambient = mix_vec3(sun_ambient, moon_ambient, night_weight) * ambient_scale;
    result.ambient = glm::max(result.ambient, result.key_color * result.key_intensity * 0.04f);
    return result;
}

} // namespace

AreaWeather with_area_frame_inputs(AreaWeather weather, const AreaWeather& inputs) noexcept
{
    weather.color_sun_ambient = inputs.color_sun_ambient;
    weather.color_sun_diffuse = inputs.color_sun_diffuse;
    weather.color_sun_fog = inputs.color_sun_fog;
    weather.color_moon_ambient = inputs.color_moon_ambient;
    weather.color_moon_diffuse = inputs.color_moon_diffuse;
    weather.color_moon_fog = inputs.color_moon_fog;
    weather.chance_rain = inputs.chance_rain;
    weather.chance_snow = inputs.chance_snow;
    weather.chance_lightning = inputs.chance_lightning;
    weather.wind_power = inputs.wind_power;
    weather.fog_sun_amount = inputs.fog_sun_amount;
    weather.fog_moon_amount = inputs.fog_moon_amount;
    weather.fog_clip_distance = inputs.fog_clip_distance;
    return weather;
}

bool supports_area_day_night_cycle(const PreviewScene& scene) noexcept
{
    return scene.is_area
        && (scene.area_flags & nw::AreaFlags::interior) == nw::AreaFlags::none
        && scene.area_weather.day_night_cycle != 0;
}

bool area_directional_shadows_enabled(const PreviewScene& scene) noexcept
{
    if (!scene.is_area) {
        return true;
    }
    return scene.area_weather.is_night != 0
        ? scene.area_weather.moon_shadows != 0
        : scene.area_weather.sun_shadows != 0;
}

float normalize_area_day_night_elapsed_seconds(float elapsed_seconds) noexcept
{
    float result = std::fmod(elapsed_seconds, kAreaDayNightCycleSeconds);
    if (result < 0.0f) {
        result += kAreaDayNightCycleSeconds;
    }
    return result;
}

float initial_area_day_night_elapsed_seconds(const PreviewScene& scene) noexcept
{
    return scene.area_weather.is_night
        ? kAreaDayNightCycleSeconds * 0.75f
        : kAreaDayNightCycleSeconds * 0.25f;
}

bool sync_area_day_night_state(PreviewScene& scene, float elapsed_seconds, bool log_transition)
{
    if (!supports_area_day_night_cycle(scene)) {
        return false;
    }

    const float cycle_t = twilight_weighted_cycle_time(area_cycle_time(scene, elapsed_seconds));
    const bool is_night = std::sin(cycle_t * glm::two_pi<float>()) < 0.0f;
    if (scene.area_weather.is_night != static_cast<uint8_t>(is_night)) {
        scene.area_weather.is_night = static_cast<uint8_t>(is_night);
        refresh_scene_local_light_render_data(scene);
        if (log_transition) {
            LOG_F(INFO, "Area viewer lighting crossed into {}", is_night ? "night" : "day");
        }
        return true;
    }
    return false;
}

Lighting resolve_preview_scene_lighting(
    const PreviewScene& scene,
    float area_day_night_elapsed_seconds,
    AreaLightingMode mode)
{
    if (scene.is_area) {
        if (mode == AreaLightingMode::inspection_daylight) {
            return area_inspection_daylight_lighting(scene);
        }
        return area_authored_celestial_lighting(scene, area_day_night_elapsed_seconds);
    }

    if (scene.has_gltf_models) {
        return gltf_preview_lighting();
    }

    return studio_preview_lighting();
}

LightingSpace resolve_preview_scene_lighting_space(const PreviewScene& scene, AreaLightingMode mode) noexcept
{
    if (mode == AreaLightingMode::inspection_daylight && scene.is_area) {
        return LightingSpace::world_space;
    }
    if (scene.is_area && (scene.area_flags & nw::AreaFlags::interior) == nw::AreaFlags::none) {
        return LightingSpace::world_space;
    }
    return LightingSpace::camera_relative;
}

SceneFog resolve_preview_scene_fog(
    const PreviewScene& scene, float area_day_night_elapsed_seconds, bool authored_area_fog_enabled)
{
    if (!authored_area_fog_enabled) {
        return {};
    }

    if (!scene.is_area || (scene.area_flags & nw::AreaFlags::interior) != nw::AreaFlags::none) {
        return {};
    }

    const auto& weather = scene.area_weather;
    const bool has_sun_color = (weather.color_sun_fog & 0x00ffffffu) != 0u;
    const bool has_moon_color = (weather.color_moon_fog & 0x00ffffffu) != 0u;
    if ((!has_sun_color && !has_moon_color) || weather.fog_clip_distance <= 0.0f) {
        return {};
    }

    const auto cycle = resolve_area_cycle_weights(scene, area_day_night_elapsed_seconds);
    const glm::vec3 sun_color = has_sun_color
        ? srgb8_to_linear(weather.color_sun_fog)
        : srgb8_to_linear(weather.color_moon_fog);
    const glm::vec3 moon_color = has_moon_color
        ? srgb8_to_linear(weather.color_moon_fog)
        : srgb8_to_linear(weather.color_sun_fog);

    const float moon_amount = std::clamp(static_cast<float>(weather.fog_moon_amount) / 15.0f, 0.0f, 1.0f);
    const float sun_amount = std::clamp(static_cast<float>(weather.fog_sun_amount) / 15.0f, 0.0f, 1.0f);
    const float authored_amount = moon_amount + (sun_amount - moon_amount) * cycle.sun_weight;
    const float preview_amount = authored_amount > 0.0f ? authored_amount : 0.18f;

    SceneFog result{};
    result.enabled = true;
    result.color = mix_vec3(moon_color, sun_color, cycle.sun_weight);
    result.amount = preview_amount;
    result.end_distance = weather.fog_clip_distance;
    result.start_distance = result.end_distance * glm::mix(0.76f, 0.50f, preview_amount);
    return result;
}

namespace {

// Stable per-period samples. Looking up an instant never consumes game RNG.
float weather_sample(uint32_t n) noexcept
{
    n ^= n >> 16;
    n *= 0x7feb352du;
    n ^= n >> 15;
    n *= 0x846ca68bu;
    n ^= n >> 16;
    return static_cast<float>(n >> 8) * (1.0f / 16777216.0f);
}

WeatherState storm(float rain, float snow, glm::vec2 velocity) noexcept
{
    const float strength = std::max(rain, snow);
    return {rain, snow, velocity.x, velocity.y, std::sqrt(strength),
        saturate(rain * 0.68f + snow), 0.0f, rain};
}

float lightning_flash(double seconds, float activity) noexcept
{
    if (activity <= 0) { return 0; }
    if (!std::isfinite(seconds) || seconds <= 0) { return 0; }
    const auto interval = static_cast<uint32_t>(std::fmod(seconds / 12.0, 4294967296.0));
    if (weather_sample(interval + 37) >= activity) { return 0; }
    const float t = static_cast<float>(std::fmod(seconds, 12.0)) - 2.0f - weather_sample(interval + 17) * 7.0f;
    return smooth_blend(0, 0.12f, t) * (1 - smooth_blend(0.12f, 0.85f, t));
}

} // namespace

WeatherState resolve_area_weather(const PreviewScene& scene, double seconds) noexcept
{
    if (!scene.is_area) { return {}; }
    if (!scene.weather_track.empty()) { return sample_weather_keys(scene.weather_track, seconds); }
    if ((scene.area_flags & AreaFlags::interior) != AreaFlags::none) { return {}; }

    const auto& w = scene.area_weather;
    const auto probability = [](int32_t x) { return static_cast<float>(std::clamp(x, 0, 100)) * 0.01f; };
    const float wind = static_cast<float>(std::clamp(w.wind_power, 0, 2)) * 0.5f;
    if (!wind && w.chance_rain <= 0 && w.chance_snow <= 0 && w.chance_lightning <= 0) { return {}; }
    const uint32_t seed = uint32_t(scene.area_width) * 37u + uint32_t(scene.area_height) * 17u;
    const glm::vec2 direction = direction_from_angle(weather_sample(seed) * glm::two_pi<float>());
    if (w.chance_rain <= 0 && w.chance_snow <= 0) {
        return {.wind_x = wind * direction.x, .wind_y = wind * direction.y, .lightning = probability(w.chance_lightning)};
    }

    // Two-minute forecasts. Cloud arrives first, moisture recedes last.
    // Only wrap the integer hash input, never the day/night preview clock.
    const double time = std::isfinite(seconds) && seconds > 0 ? std::fmod(seconds, 120.0 * 0x100000000ULL) : 0;
    const auto period = static_cast<uint32_t>(time / 120.0);
    const auto forecast = [&](uint32_t index) {
        const uint32_t id = seed + index * 3u;
        const float intensity = 0.10f + 0.90f * weather_sample(id + 3);
        return storm(weather_sample(id + 1) < probability(w.chance_rain) ? intensity : 0,
            weather_sample(id + 2) < probability(w.chance_snow) ? intensity : 0, {});
    };
    const auto a = forecast(period);
    const auto b = forecast(period + 1);
    const float t = static_cast<float>(std::fmod(time, 120.0));
    const float blend = smooth_blend(80, 105, t);
    const float rain = glm::mix(a.rain, b.rain, blend);
    const float snow = glm::mix(a.snow, b.snow, blend);
    const float strength = std::max(rain, snow);
    auto result = storm(rain, snow, direction * glm::mix(wind, 1.0f, strength * strength));
    const float cloud_blend = b.cloud_cover > a.cloud_cover ? smooth_blend(55, 95, t) : smooth_blend(85, 120, t);
    result.cloud_cover = glm::mix(a.cloud_cover, b.cloud_cover, cloud_blend);
    result.wetness = glm::mix(a.wetness, b.wetness, b.wetness > a.wetness ? blend : smooth_blend(95, 120, t));
    result.lightning = probability(w.chance_lightning);
    return result;
}

std::optional<WeatherState> precipitation_preset(SceneWeatherType type, float amount) noexcept
{
    if (!(amount >= 0 && amount <= 1) || (type != SceneWeatherType::rain && type != SceneWeatherType::snow)) { return {}; }
    const bool rain = type == SceneWeatherType::rain;
    return storm(rain ? amount : 0, rain ? 0 : amount, glm::vec2{0.8f, 0.6f} * amount);
}

std::optional<WeatherState> parse_weather_preset(std::string_view arg) noexcept
{
    if (arg == "clear") { return WeatherState{}; }
    if (!arg.starts_with("rain:") && !arg.starts_with("snow:")) { return {}; }
    const auto end = arg.data() + arg.size();
    float amount = 0;
    const auto parsed = std::from_chars(arg.data() + 5, end, amount);
    if (parsed.ec != std::errc{} || parsed.ptr != end) { return {}; }
    return precipitation_preset(arg.front() == 'r' ? SceneWeatherType::rain : SceneWeatherType::snow, amount);
}

static std::optional<WeatherState> preview_weather_override() noexcept
{
    static const auto value = []() -> std::optional<WeatherState> {
        const char* env = std::getenv("ROLLNW_VIEWER_WEATHER");
        if (!env) { return {}; }
        const auto parsed = parse_weather_preset(env);
        if (!parsed) { LOG_F(WARNING, "Ignoring invalid ROLLNW_VIEWER_WEATHER (expected clear, rain:0..1 or snow:0..1)"); }
        return parsed;
    }();
    return value;
}

void apply_scene_weather(RenderContext& frame, const PreviewScene& scene, double seconds,
    const std::optional<WeatherState>& weather_override) noexcept
{
    if (!scene.is_area) { return; }
    const auto manual = weather_override ? weather_override : preview_weather_override();
    WeatherState state;
    if (manual && valid_weather_keys(std::array{WeatherKey{1, *manual}})) {
        state = *manual;
    } else {
        state = resolve_area_weather(scene, seconds);
    }
    auto& result = frame.environment;
    result.area_flags = static_cast<uint32_t>(scene.area_flags);
    result.rain = state.rain;
    result.snow = state.snow;
    result.cloud_cover = state.cloud_cover;
    result.wetness = state.wetness;
    result.weather_density = std::max(state.rain, state.snow);
    result.weather_type = result.weather_density == 0 ? SceneWeatherType::clear
        : state.snow > state.rain                     ? SceneWeatherType::snow
                                                      : SceneWeatherType::rain;
    const glm::vec2 wind{state.wind_x, state.wind_y};
    const float speed = glm::length(wind);
    if (speed > 1.0e-6f) { result.wind_direction = wind / speed; }
    result.wind_strength = saturate(speed);
    result.wind_speed = 0.72f + result.wind_strength * 1.45f;
    static const float water_quality = [] {
        const char* env = std::getenv("ROLLNW_VIEWER_WATER_QUALITY");
        if (!env) { return 1.0f; }
        const float value = std::strtof(env, nullptr);
        return std::isfinite(value) ? std::clamp(value, 0.0f, 3.0f) : 1.0f;
    }();
    result.water_quality = water_quality;

    if (state.cloud_cover == 0 && state.haze == 0 && state.lightning == 0) { return; }
    auto& light = frame.lighting;
    const float flash = lightning_flash(seconds, state.lightning);
    const float daylight = saturate(light.key_intensity * light.key_color.r + light.ambient.r);
    light.key_intensity *= 1.0f - 0.72f * state.cloud_cover;
    light.ambient *= glm::mix(glm::vec3{1}, glm::vec3{0.76f, 0.86f, 0.98f}, state.cloud_cover);
    light.ambient += flash * glm::vec3{0.38f, 0.45f, 0.58f};
    light.fill_intensity += flash * 0.80f;

    // Weather haze exists even when authored distance fog is disabled.
    if (state.haze > 0) {
        auto& fog = frame.fog;
        const float h = state.haze;
        const float end = 62.0f / std::max(h, 1.0e-5f);
        const float start = 7.0f / std::max(h, 1.0e-5f);
        const glm::vec3 sky = mix_vec3({0.042f, 0.062f, 0.105f}, mix_vec3({0.22f, 0.29f, 0.36f}, {0.52f, 0.60f, 0.69f}, state.snow), daylight)
            + flash * glm::vec3{0.52f, 0.60f, 0.75f};
        fog.color = fog.enabled ? mix_vec3(fog.color, sky, h) : sky;
        fog.start_distance = fog.enabled ? std::min(fog.start_distance, start) : start;
        fog.end_distance = fog.enabled ? std::min(fog.end_distance, end) : end;
        fog.amount = std::max(fog.amount, h * 0.72f);
        fog.enabled = true;
    }
}

} // namespace nw::render::viewer
