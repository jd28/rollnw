#include <gtest/gtest.h>

#include <nw/render/render_service.hpp>
#include <nw/render/viewer/area_lighting.hpp>
#include <nw/render/viewer/area_render_scene.hpp>
#include <nw/render/viewer/camera.hpp>
#include <nw/render/viewer/preview_model_draws.hpp>
#include <nw/render/viewer/preview_scene.hpp>
#include <nw/render/viewer/scene_lights.hpp>
#include <nw/render/viewer/scene_particles.hpp>
#include <nw/render/viewer/scene_shadow.hpp>
#include <nw/render/viewer/session.hpp>
#include <nw/render/viewer/tile_light.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <limits>
#include <memory>
#include <span>
#include <vector>

namespace {

std::unique_ptr<nw::render::RenderModel> make_area_mesh_model(
    nw::render::MaterialMode material_mode = nw::render::MaterialMode::opaque);

void add_grid_area_tiles(nw::render::viewer::PreviewScene& scene, int width, int height)
{
    namespace viewer = nw::render::viewer;

    scene.is_area = true;
    scene.area_width = static_cast<uint32_t>(std::max(width, 0));
    scene.area_height = static_cast<uint32_t>(std::max(height, 0));

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            auto tile = make_area_mesh_model();
            const float min_x = static_cast<float>(x) * viewer::kAreaRenderTileSize;
            const float min_y = static_cast<float>(y) * viewer::kAreaRenderTileSize;
            tile->bounds = nw::render::Bounds{
                .min = {min_x, min_y, 0.0f},
                .max = {min_x + viewer::kAreaRenderTileSize, min_y + viewer::kAreaRenderTileSize, 1.0f},
            };
            tile->primitives.front().bounds = tile->bounds;
            scene.add(std::move(tile));
            scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
                .kind = nw::ObjectType::tile,
                .tile_x = static_cast<int16_t>(x),
                .tile_y = static_cast<int16_t>(y),
                .static_candidate = true,
            };
        }
    }
}

size_t chunk_index(uint32_t width, uint32_t x, uint32_t y)
{
    return static_cast<size_t>(y) * width + x;
}

nw::gfx::Handle<nw::gfx::Buffer> dummy_buffer_handle()
{
    static nw::gfx::Pool<nw::gfx::Buffer, int> buffers;
    return buffers.insert(1);
}

void expect_prepared_surface_stream_maps_to_draws(
    const nw::render::viewer::AreaRenderScene& area_scene)
{
    const auto& surfaces = area_scene.prepared_model_surface_draws().draws;
    const auto& draws = area_scene.prepared_model_draw_list().draws;
    const auto surface_indices = area_scene.prepared_surface_indices();

    for (size_t i = 0; i < surface_indices.size(); ++i) {
        const uint32_t surface_index = surface_indices[i];
        ASSERT_LT(surface_index, surfaces.size());
        const auto& surface = surfaces[surface_index];
        ASSERT_LT(surface.draw_index, draws.size());
        EXPECT_EQ(draws[surface.draw_index].material_mode, surface.material_mode);
    }
}

std::unique_ptr<nw::render::RenderModel> make_area_mesh_model(
    nw::render::MaterialMode material_mode)
{
    auto model = std::make_unique<nw::render::RenderModel>();
    model->bounds = nw::render::Bounds{
        .min = {0.0f, 0.0f, 0.0f},
        .max = {2.0f, 3.0f, 4.0f},
    };
    model->materials.push_back(nw::render::Material{
        .alpha_mode = material_mode,
    });
    model->primitives.push_back(nw::render::Primitive{
        .vertices = dummy_buffer_handle(),
        .indices = dummy_buffer_handle(),
        .vertex_count = 3,
        .index_count = 3,
        .material = 0,
        .casts_shadow = false,
        .bounds = model->bounds,
    });

    return model;
}

void add_static_area_mesh_model(
    nw::render::viewer::PreviewScene& scene,
    nw::render::MaterialMode material_mode,
    uint32_t tile_x,
    bool render_enabled = true)
{
    namespace viewer = nw::render::viewer;

    auto model = make_area_mesh_model(material_mode);
    scene.add(std::move(model));
    auto* instance = scene.static_model_instance(scene.static_models.size() - 1u);
    ASSERT_NE(instance, nullptr);
    instance->visible = render_enabled;
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .tile_x = static_cast<int16_t>(
            std::min<uint32_t>(tile_x, static_cast<uint32_t>(std::numeric_limits<int16_t>::max()))),
        .tile_y = 0,
        .static_candidate = true,
    };
}

void add_static_transparent_area_mesh_model(nw::render::viewer::PreviewScene& scene, uint32_t tile_x)
{
    add_static_area_mesh_model(scene, nw::render::MaterialMode::transparent, tile_x);
}

std::unique_ptr<nw::render::RenderModel> make_shadow_render_model(
    nw::render::MaterialMode material_mode = nw::render::MaterialMode::opaque)
{
    auto model = std::make_unique<nw::render::RenderModel>();
    model->materials.push_back(nw::render::Material{
        .alpha_mode = material_mode,
    });
    model->primitives.push_back(nw::render::Primitive{
        .vertices = {},
        .indices = {},
        .vertex_count = 3,
        .index_count = 3,
        .material = 0,
        .bounds = {
            .min = {0.0f, 0.0f, 0.0f},
            .max = {2.0f, 3.0f, 4.0f},
        },
    });
    model->bounds = nw::render::Bounds{
        .min = {0.0f, 0.0f, 0.0f},
        .max = {2.0f, 3.0f, 4.0f},
    };
    return model;
}

} // namespace

TEST(RenderViewerLighting, NativeWeatherInterpolatesIndependentChannelsAcrossTheLoop)
{
    namespace viewer = nw::render::viewer;
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_weather.chance_rain = 100;
    scene.weather_track = {{10, {.wind_x = -1, .cloud_cover = 0.75f}},
        {20, {1, 0.5f, 1, 0, 1, 0.8f, 0, 1}}, {10, {.wetness = 1}}};
    ASSERT_TRUE(nw::valid_weather_keys(scene.weather_track));
    EXPECT_EQ(viewer::resolve_area_weather(scene, -1), scene.weather_track[0].state);
    EXPECT_EQ(viewer::resolve_area_weather(scene, INFINITY), scene.weather_track[0].state);
    EXPECT_EQ(viewer::resolve_area_weather(scene, 10), scene.weather_track[1].state);
    EXPECT_EQ(viewer::resolve_area_weather(scene, 40000010), scene.weather_track[1].state);
    const auto middle = viewer::resolve_area_weather(scene, 5);
    EXPECT_FLOAT_EQ(middle.rain, 0.5f);
    EXPECT_FLOAT_EQ(middle.snow, 0.25f);
    EXPECT_FLOAT_EQ(middle.wind_x, 0);
    EXPECT_FLOAT_EQ(middle.cloud_cover, 0.875f);
    EXPECT_FLOAT_EQ(viewer::resolve_area_weather(scene, 30).rain, 0);
    EXPECT_FLOAT_EQ(viewer::resolve_area_weather(scene, 35).wetness, 0.5f);
    EXPECT_EQ(viewer::resolve_area_weather(scene, 40), scene.weather_track[0].state);
    scene.weather_track[1].state.wind_y = 1;
    EXPECT_FALSE(nw::valid_weather_keys(scene.weather_track));
    scene.weather_track[1].state = {.rain = NAN};
    EXPECT_FALSE(nw::valid_weather_keys(scene.weather_track));
    scene.weather_track[1] = {0, {}};
    EXPECT_FALSE(nw::valid_weather_keys(scene.weather_track));
}

TEST(RenderViewerLighting, LegacyForecastUsesChanceIndependentlyOfIntensityAndDaylight)
{
    namespace viewer = nw::render::viewer;
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 12;
    scene.area_height = 8;
    EXPECT_EQ(viewer::resolve_area_weather(scene, 75), nw::WeatherState{});
    scene.area_weather.wind_power = 1;
    auto w = viewer::resolve_area_weather(scene, 0);
    EXPECT_NEAR(std::hypot(w.wind_x, w.wind_y), 0.5f, 1.0e-5f);
    scene.area_weather.chance_rain = 20;
    scene.area_weather.chance_snow = -1;
    int wet = 0;
    float peak = 0;
    for (int i = 0; i < 1000; ++i) {
        const auto sample = viewer::resolve_area_weather(scene, i * 120.0);
        EXPECT_EQ(sample.snow, 0);
        EXPECT_NEAR(std::hypot(sample.wind_x, sample.wind_y), 0.5f + 0.5f * sample.rain * sample.rain, 1.0e-5f);
        wet += sample.rain > 0;
        peak = std::max(peak, sample.rain);
    }
    EXPECT_GT(wet, 150);
    EXPECT_LT(wet, 250);
    EXPECT_GT(peak, 0.9f);
    const auto initial = viewer::resolve_area_weather(scene, 92);
    scene.area_weather.is_night = 1;
    scene.area_weather.day_night_cycle = 1;
    EXPECT_EQ(viewer::resolve_area_weather(scene, 92), initial);
    scene.area_flags = nw::AreaFlags::interior;
    EXPECT_EQ(viewer::resolve_area_weather(scene, 0), nw::WeatherState{});
    scene.area_flags = nw::AreaFlags::underground;
    scene.area_weather.chance_snow = 101;
    for (int i = 1; i <= 16; ++i) {
        const auto next = viewer::resolve_area_weather(scene, 120 * i);
        EXPECT_GT(next.snow, 0);
        EXPECT_EQ(viewer::resolve_area_weather(scene, 120 * i - 0.001).snow, next.snow);
    }
}

TEST(RenderViewerLighting, LiquidSelectionStopsAtBanksStepsAndCorners)
{
    using namespace nw::render::viewer;
    const std::array<AreaSurfaceTriangle, 4> triangles{{
        {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}},
        {{10, 0, 0}, {10, 10, 0}, {0, 10, 0}},
        {{9, 0, 1}, {10, 0, 1}, {9, 10, 1}},
        {{10, 0, 1}, {10, 10, 1}, {9, 10, 1}},
    }};
    std::array ranges{AreaSurfaceRange{.triangle_count = 2, .liquid_triangle_count = 2},
        AreaSurfaceRange{.triangle_count = 4, .liquid_triangle_count = 2}};
    std::array<AreaSurfaceInstance, 3> instances{};
    for (auto& instance : instances) {
        instance.geometry_index = 0;
    }
    instances[0].root = glm::mat4(1);
    instances[1].root = glm::translate(glm::mat4(1), {10, 0, 0});
    instances[2].root = glm::translate(glm::mat4(1), {20, 10, 0});
    const auto pick = [&](glm::vec3 hit) { return connected_liquid_tiles(3, 2, hit, ranges, triangles, instances); };
    EXPECT_EQ(pick({15, 5, 0}), (std::vector<uint32_t>{0, 1}));
    EXPECT_EQ(pick({25, 15, 0}), (std::vector<uint32_t>{5}));
    EXPECT_TRUE(pick({25, 5, 0}).empty());
    EXPECT_TRUE(pick({30, 0, 0}).empty());
    EXPECT_TRUE(pick({5, 5, 1}).empty());
    EXPECT_TRUE(pick({5, 5, std::numeric_limits<float>::quiet_NaN()}).empty());
    instances[0].geometry_index = 1;
    EXPECT_TRUE(pick({9.5f, 5, 0}).empty());
    EXPECT_EQ(pick({5, 5, 0}), (std::vector<uint32_t>{0}));
    ranges[1].fadeable_triangle_count = 2;
    EXPECT_EQ(pick({5, 5, 0}), (std::vector<uint32_t>{0, 1}));
    instances[1].root[3].z = 1;
    EXPECT_EQ(pick({5, 5, 0}), (std::vector<uint32_t>{0}));
    ranges[1].liquid_triangle_count = 3;
    EXPECT_TRUE(pick({5, 5, 0}).empty());
}

TEST(RenderViewerLighting, WaterShoreCrossesRotatedTilesWithoutWrappingOrCountingRoofs)
{
    using namespace nw::render::viewer;
    // A bank on the west half of the first tile, placed on its east half
    // after a half turn. A cutaway roof spans the adjacent water.
    const std::array<AreaSurfaceTriangle, 4> triangles{{
        {{0, 0, 2}, {5, 0, 2}, {0, 10, 2}},
        {{5, 0, 2}, {5, 10, 2}, {0, 10, 2}},
        {{-10, 0, 1}, {0, 0, 1}, {-10, 10, 1}},
        {{-10, 0, 4}, {0, 0, 4}, {-10, 10, 4}},
    }};
    const std::array ranges{AreaSurfaceRange{.triangle_count = 4, .fadeable_triangle_count = 1}};
    std::array<AreaSurfaceInstance, 2> instances{};
    auto& tile = instances[0];
    tile.geometry_index = 0;
    tile.root = glm::scale(glm::translate(glm::mat4(1), {10, 10, 2}), {-1, -1, 1});
    const auto map = build_water_shore_map(2, 1, 3, ranges, triangles, instances);
    ASSERT_GT(map.height, 0u);
    ASSERT_EQ(map.width, 2 * map.height);
    ASSERT_EQ(map.texels.size(), map.width * map.height);
    const auto sample = [&](uint32_t x) { return map.texels[map.width * (map.height * 3 / 4) + x]; };
    const uint32_t edge = map.height;
    EXPECT_EQ(sample(edge - 1).r, 0);
    EXPECT_NEAR(sample(edge - 1).g * 16.0f / 255.0f, 1.0f, 0.04f);
    EXPECT_EQ(sample(edge).g, 0);
    EXPECT_GT(sample(edge).r, 0);
    EXPECT_LT(sample(edge).r, sample(edge + 1).r);
    EXPECT_NEAR(sample(edge + edge / 5).r * 8.0f / 255.0f, 2.0f, 0.25f);
    EXPECT_EQ(sample(map.width - 1).r, 255);
    EXPECT_NEAR(sample(0).r * 8.0f / 255.0f, 5.0f, 0.25f);
    EXPECT_TRUE(build_water_shore_map(2, 1, 4, ranges, triangles, instances).texels.empty());
    EXPECT_TRUE(build_water_shore_map(-1, 1, 3, ranges, triangles, instances).texels.empty());
    EXPECT_TRUE(build_water_shore_map(2, 1, std::numeric_limits<float>::quiet_NaN(), ranges, triangles, instances).texels.empty());
    tile.geometry_index = 2;
    EXPECT_TRUE(build_water_shore_map(2, 1, 3, ranges, triangles, instances).texels.empty());
}

TEST(RenderViewerLighting, WaterShoreFollowsPiersAndSlopingHullsUnderRaisedDecks)
{
    using namespace nw::render::viewer;
    const std::array<AreaSurfaceTriangle, 8> triangles{{
        {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}},
        {{10, 0, 0}, {10, 10, 0}, {0, 10, 0}},
        // A solid deck spanning the water, including a projecting bow.
        {{0, 4, 3}, {10, 4, 3}, {0, 6, 3}},
        {{10, 4, 3}, {10, 6, 3}, {0, 6, 3}},
        // Vertical pier. The two faces share a diagonal across the waterline.
        {{2, 0, -1}, {2, 10, -1}, {2, 0, 1}},
        {{2, 10, -1}, {2, 10, 1}, {2, 0, 1}},
        // Downward-facing hull starts 1 cm above the plane and flares out.
        {{8, 0, 0.01f}, {8, 10, 0.01f}, {10, 0, 2}},
        {{8, 10, 0.01f}, {10, 10, 2}, {10, 0, 2}},
    }};
    std::array ranges{AreaSurfaceRange{.triangle_count = 4, .liquid_triangle_count = 2}};
    const std::array instances{AreaSurfaceInstance{.geometry_index = 0}};
    EXPECT_TRUE(build_water_shore_map(1, 1, 0, ranges, triangles, instances).texels.empty());
    EXPECT_TRUE(connected_liquid_tiles(1, 1, {5, 5, 0}, ranges, triangles, instances).empty());

    ranges[0].triangle_count = triangles.size();
    const auto map = build_water_shore_map(1, 1, 0, ranges, triangles, instances);
    ASSERT_EQ(map.width, 64u);
    ASSERT_EQ(map.height, 64u);
    for (uint32_t y = 0; y < map.height; ++y) {
        const auto* row = map.texels.data() + y * map.width;
        EXPECT_EQ(row[12].r, 0) << y;
        EXPECT_EQ(row[51].r, 0) << y;
        EXPECT_NEAR(row[32].r * 8.0f / 255.0f, 3.0f, 0.20f) << y;
        EXPECT_GT(row[62].r, 0) << y;
    }
    EXPECT_NEAR(map.texels[32 * map.width + 32].g * 16.0f / 255.0f, 3.0f, 0.04f);
    EXPECT_EQ(connected_liquid_tiles(1, 1, {9, 2, 0}, ranges, triangles, instances), std::vector<uint32_t>{0});
    ranges[0].liquid_triangle_count = 9;
    EXPECT_TRUE(build_water_shore_map(1, 1, 0, ranges, triangles, instances).texels.empty());
}

TEST(RenderViewerLighting, WeatherPresetsCoverTheSpectrumAndRejectBadInputs)
{
    using nw::render::viewer::parse_weather_preset;
    EXPECT_EQ(parse_weather_preset("clear"), nw::WeatherState{});
    for (const auto bad : {"", "rain:", "snow", "snow:-1", "snow:nan", "rain:inf", "rain:1.1", "rain:0.5x"}) {
        EXPECT_FALSE(parse_weather_preset(bad).has_value()) << bad;
    }
    const auto drizzle = parse_weather_preset("rain:0.1");
    const auto rain = parse_weather_preset("rain:1");
    const auto snow = parse_weather_preset("snow:1");
    ASSERT_TRUE(drizzle && rain && snow);
    EXPECT_FLOAT_EQ(drizzle->rain, 0.1f);
    EXPECT_LT(drizzle->cloud_cover, rain->cloud_cover);
    EXPECT_NEAR(std::hypot(drizzle->wind_x, drizzle->wind_y), 0.1f, 1.0e-6f);
    EXPECT_NEAR(std::hypot(rain->wind_x, rain->wind_y), 1.0f, 1.0e-6f);
    const auto flurries = parse_weather_preset("snow:0.2");
    ASSERT_TRUE(flurries);
    EXPECT_NEAR(std::hypot(flurries->wind_x, flurries->wind_y), 0.2f, 1.0e-6f);
    EXPECT_EQ(snow->rain, 0);
    EXPECT_EQ(snow->haze, 1);
    EXPECT_EQ(snow->wetness, 0);
}

TEST(RenderViewerLighting, StormAffectsFrameAndWaterWithoutChangingAuthoredInputs)
{
    namespace viewer = nw::render::viewer;
    viewer::AreaWeatherFrame weather;
    viewer::PreviewScene scene;
    scene.is_area = true;
    const auto original = scene.area_weather;
    const nw::WeatherState storm{0.8f, 1, -0.6f, 0.8f, 0.9f, 1, 0, 0.65f};
    viewer::RenderContext frame{};
    const auto clear = frame;
    viewer::apply_scene_weather(frame, weather, scene, 0, storm);
    EXPECT_EQ(scene.area_weather, original);
    EXPECT_LT(frame.lighting.key_color.r, clear.lighting.key_color.r);
    EXPECT_FLOAT_EQ(frame.lighting.key_intensity, clear.lighting.key_intensity);
    EXPECT_TRUE(frame.fog.enabled);
    EXPECT_GE(frame.fog.start_distance, 5.0f);
    EXPECT_GT(frame.fog.end_distance, frame.fog.start_distance);
    const auto constants = nw::render::make_scene_constants(frame);
    EXPECT_EQ(constants.environment_atmosphere, glm::vec4(0.9f, 0.65f, 0.8f, 1));
    EXPECT_NEAR(constants.environment_wind.z, 1, 1.0e-6f);
    EXPECT_EQ(constants.environment_weather.y, 2);
    viewer::RenderContext invalid = clear;
    viewer::apply_scene_weather(invalid, weather, scene, 0, nw::WeatherState{.snow = NAN});
    EXPECT_FALSE(weather.weather_overridden);
    EXPECT_EQ(weather.forecast, weather.displayed);
    EXPECT_FALSE(invalid.fog.enabled);
    EXPECT_EQ(invalid.lighting.key_color, clear.lighting.key_color);
    EXPECT_EQ(invalid.lighting.key_intensity, clear.lighting.key_intensity);
    float peak = 0;
    for (int i = 0; i < 120; ++i) {
        auto flash = clear;
        viewer::apply_scene_weather(flash, weather, scene, i / 10.0, nw::WeatherState{.lightning = 1});
        peak = std::max(peak, flash.lighting.ambient.b);
    }
    EXPECT_GT(peak, clear.lighting.ambient.b + 0.4f);
}

TEST(RenderViewerLighting, DayNightTransitionRetunesAreaLocalLights)
{
    nw::render::viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_weather.day_night_cycle = 1;
    scene.area_weather.is_night = 0;
    scene.local_lights.push_back(nw::render::viewer::SceneLocalLight{
        .position = {1.0f, 2.0f, 3.0f},
        .radius = 6.0f,
        .color = {1.0f, 0.8f, 0.5f},
        .intensity = 0.86f,
        .base_radius = 6.0f,
        .base_intensity = 0.86f,
        .source = nw::render::viewer::SceneLocalLightSource::tile_model,
    });

    nw::render::viewer::refresh_scene_local_light_render_data(scene);
    ASSERT_EQ(scene.render_local_lights.size(), 1u);
    EXPECT_NEAR(scene.local_lights[0].radius, 6.0f * 0.75f, 1.0e-5f);
    EXPECT_NEAR(scene.local_lights[0].intensity, 0.86f * 0.42f, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].radius, scene.local_lights[0].radius, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].intensity, scene.local_lights[0].intensity, 1.0e-5f);

    const bool changed = nw::render::viewer::sync_area_day_night_state(
        scene, nw::render::viewer::kAreaDayNightCycleSeconds * 0.75f, false);

    ASSERT_TRUE(changed);
    ASSERT_EQ(scene.render_local_lights.size(), 1u);
    EXPECT_EQ(scene.area_weather.is_night, 1u);
    EXPECT_NEAR(scene.local_lights[0].radius, 6.0f * 0.80f, 1.0e-5f);
    EXPECT_NEAR(scene.local_lights[0].intensity, 0.86f * 0.50f, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].radius, scene.local_lights[0].radius, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].intensity, scene.local_lights[0].intensity, 1.0e-5f);
}

TEST(RenderViewerLighting, ModernAreaModelsUseAuthoredCelestialLighting)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_weather.day_night_cycle = 1;
    add_static_area_mesh_model(scene, nw::render::MaterialMode::opaque, 0u);

    const auto day = viewer::resolve_preview_scene_lighting(
        scene, viewer::kAreaDayNightCycleSeconds * 0.25f, viewer::AreaLightingMode::authored);
    const auto night = viewer::resolve_preview_scene_lighting(
        scene, viewer::kAreaDayNightCycleSeconds * 0.75f, viewer::AreaLightingMode::authored);

    EXPECT_GT(day.key_intensity, 0.0f);
    EXPECT_GT(glm::length(day.ambient), 0.0f);
    EXPECT_GT(night.key_intensity, 0.0f);
    EXPECT_GT(glm::length(night.ambient), 0.0f);
    EXPECT_GT(glm::length(day.key_direction - night.key_direction), 0.1f);

    EXPECT_GT(day.key_direction.z, 0.0f);
    EXPECT_GT(night.key_direction.z, 0.0f);
}

TEST(RenderViewerLighting, OutdoorCycleMovesContinuouslyThroughDuskAndDawn)
{
    namespace viewer = nw::render::viewer;
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_weather.day_night_cycle = 1;
    const auto sample = [&](float phase) {
        return viewer::resolve_preview_scene_lighting(scene, phase * viewer::kAreaDayNightCycleSeconds);
    };

    auto previous = sample(0);
    for (int i = 1; i <= 360; ++i) {
        const auto light = sample(float(i) / 360);
        const float motion = glm::length(light.key_direction - previous.key_direction);
        EXPECT_GT(motion, 0.01f) << i;
        EXPECT_LT(motion, 0.025f) << i;
        EXPECT_LT(std::abs(light.key_intensity - previous.key_intensity), 0.07f) << i;
        EXPECT_GT(light.key_direction.z, 0.0f);
        previous = light;
    }
    for (float phase : {0.0f, 0.5f}) {
        EXPECT_LT(sample(phase).key_intensity, 1.0e-4f);
        EXPECT_GT(sample(phase + 0.25f).key_direction.z, sample(phase + 0.1f).key_direction.z);
        EXPECT_GT(glm::length(sample(phase + 0.1f).key_direction - sample(phase + 0.4f).key_direction), 1.0f);
    }
    EXPECT_EQ(sample(0).key_direction, sample(1).key_direction);
    EXPECT_EQ(sample(-0.25f).key_direction, sample(0.75f).key_direction);
    EXPECT_EQ(sample(NAN).key_direction, sample(0).key_direction);
    const auto inspection = viewer::AreaLightingMode::inspection_daylight;
    EXPECT_EQ(viewer::resolve_preview_scene_lighting(scene, 1, inspection).key_direction,
        viewer::resolve_preview_scene_lighting(scene, 12, inspection).key_direction);
    scene.area_weather.day_night_cycle = 0;
    EXPECT_EQ(sample(0.1f).key_direction, sample(0.7f).key_direction);
}

TEST(RenderViewerLighting, CloudMotionFollowsWindWithoutRepositioningOnEdits)
{
    namespace viewer = nw::render::viewer;
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.weather_track = {{10, {.wind_y = 0.5f, .cloud_cover = 1}}, {10, {.wind_y = -0.5f, .cloud_cover = 1}}};
    viewer::AreaWeatherFrame weather;
    const auto sample = [&](float time, double forecast_time, std::optional<glm::vec2> wind = {}) {
        viewer::RenderContext frame{};
        frame.time_seconds = time;
        viewer::apply_scene_weather(frame, weather, scene, forecast_time, {}, wind);
        const auto constants = nw::render::make_scene_constants(frame);
        EXPECT_EQ(constants.scene_motion.z, frame.environment.cloud_offset.x);
        EXPECT_EQ(constants.scene_motion.w, frame.environment.cloud_offset.y);
        return frame.environment.cloud_offset;
    };
    // The live forecast clock can jump or reverse while local playback is paused.
    EXPECT_EQ(sample(2, 0), glm::vec2(0, 0.05f));
    EXPECT_EQ(sample(2, 10), glm::vec2(0, 0.05f));
    EXPECT_EQ(sample(4, 10), glm::vec2(0));
    EXPECT_EQ(sample(3600, 0, glm::vec2{0}), glm::vec2(0));
    EXPECT_EQ(sample(3600, 0, glm::vec2{-1, 0}), glm::vec2(0));
    const auto west = sample(3601, 0, glm::vec2{-1, 0});
    EXPECT_EQ(west, glm::vec2(-0.05f, 0));
    EXPECT_EQ(sample(3601, 0, glm::vec2{1, 0}), west);
    EXPECT_EQ(sample(3602, 0, glm::vec2{0}), west);
    EXPECT_EQ(sample(NAN, 0), west);
    EXPECT_EQ(sample(-1, 0), west);
    EXPECT_EQ(sample(3603, 0, glm::vec2{1, 0}), glm::vec2(0));
    EXPECT_EQ(sample(0, 0), glm::vec2(0));
    EXPECT_EQ(sample(1, 0), glm::vec2(0, 0.025f));
    EXPECT_EQ(sample(0, 0), glm::vec2(0));
}

TEST(RenderViewerLighting, WindOverrideLeavesTheNativeTrackAndPrecipitationIndependent)
{
    namespace viewer = nw::render::viewer;
    viewer::AreaWeatherFrame weather;
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.weather_track = {{5, {.snow = 0.75f, .wind_y = 0.5f}}, {5, {.rain = 0.5f, .wind_y = -0.5f}}};
    nw::render::RenderContext frame;
    viewer::apply_scene_weather(frame, weather, scene, 0, {}, glm::vec2{-0.25f, 0.0f});
    EXPECT_FLOAT_EQ(frame.environment.snow, 0.75f);
    EXPECT_FALSE(weather.weather_overridden);
    EXPECT_TRUE(weather.wind_overridden);
    EXPECT_FLOAT_EQ(weather.forecast.wind_y, 0.5f);
    EXPECT_FLOAT_EQ(weather.displayed.wind_x, -0.25f);
    EXPECT_EQ(frame.environment.wind_direction, glm::vec2(-1, 0));
    EXPECT_FLOAT_EQ(frame.environment.wind_strength, 0.25f);
    viewer::apply_scene_weather(frame, weather, scene, 5, {}, glm::vec2{0.0f});
    EXPECT_FLOAT_EQ(frame.environment.rain, 0.5f);
    EXPECT_FLOAT_EQ(frame.environment.wind_strength, 0);
    viewer::apply_scene_weather(frame, weather, scene, 5, {}, glm::vec2{1, 1});
    EXPECT_FALSE(weather.wind_overridden);
    EXPECT_EQ(weather.forecast, weather.displayed);
    EXPECT_EQ(frame.environment.wind_direction, glm::vec2(0, -1));
    EXPECT_FLOAT_EQ(frame.environment.wind_strength, 0.5f);
    viewer::apply_scene_weather(frame, weather, scene, 5, viewer::parse_weather_preset("snow:1"), glm::vec2{0, 0.125f});
    EXPECT_FLOAT_EQ(frame.environment.snow, 1.0f);
    EXPECT_FLOAT_EQ(frame.environment.wind_strength, 0.125f);
    EXPECT_TRUE(weather.weather_overridden);
    EXPECT_TRUE(weather.wind_overridden);
    EXPECT_FLOAT_EQ(weather.forecast.rain, 0.5f);
    EXPECT_FLOAT_EQ(weather.forecast.wind_y, -0.5f);
    EXPECT_FLOAT_EQ(weather.displayed.wind_y, 0.125f);
    EXPECT_FLOAT_EQ(weather.displayed.snow, frame.environment.snow);
}

TEST(RenderViewerLighting, DirectionalShadowsFollowAuthoredDayNightFlags)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_weather.sun_shadows = 1;
    scene.area_weather.moon_shadows = 0;

    scene.area_weather.is_night = 0;
    EXPECT_TRUE(viewer::area_directional_shadows_enabled(scene));

    scene.area_weather.is_night = 1;
    EXPECT_FALSE(viewer::area_directional_shadows_enabled(scene));

    scene.area_weather.moon_shadows = 1;
    EXPECT_TRUE(viewer::area_directional_shadows_enabled(scene));
}

// Cascade shadows hang off the resolved key light: resolve_scene_shadow bails
// when key_intensity is ~0. A lighting resolver that returns unlit for an area
// therefore silently disables the whole directional shadow pass, which is how
// this regression shipped unnoticed. Guard the link, not just the resolver.
TEST(RenderViewerLighting, AreaAuthoredLightingEnablesCascadeShadows)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_weather.day_night_cycle = 1;
    add_static_area_mesh_model(scene, nw::render::MaterialMode::opaque, 0u);

    nw::render::RenderContext ctx{};
    ctx.camera_position = {0.0f, -20.0f, 15.0f};
    ctx.camera_target = {0.0f, 0.0f, 0.0f};
    ctx.camera_near_plane = 0.1f;
    ctx.camera_far_plane = 200.0f;
    ctx.view = glm::lookAt(ctx.camera_position, ctx.camera_target, glm::vec3{0.0f, 0.0f, 1.0f});
    ctx.projection = glm::perspective(glm::radians(60.0f), 1.0f, ctx.camera_near_plane, ctx.camera_far_plane);
    ctx.lighting = viewer::resolve_preview_scene_lighting(
        scene, viewer::kAreaDayNightCycleSeconds * 0.25f, viewer::AreaLightingMode::authored);
    ctx.lighting_space = viewer::resolve_preview_scene_lighting_space(
        scene, viewer::AreaLightingMode::authored);

    ASSERT_EQ(ctx.lighting_space, nw::render::LightingSpace::world_space);

    const auto shadow = viewer::resolve_scene_shadow(
        ctx, scene.bounds, viewer::kSceneShadowMapResolution, nw::render::kShadowCascadeCount);

    EXPECT_TRUE(shadow.enabled);
    EXPECT_EQ(shadow.cascade_count, nw::render::kShadowCascadeCount);
    EXPECT_GT(shadow.strength, 0.0f);

    // Cloud cover dims the light reaching the ground. At a fixed hour the
    // cascades must keep their contrast and projection through a storm.
    for (const auto preset : {"rain:0.5", "rain:1", "snow:1"}) {
        SCOPED_TRACE(preset);
        auto overcast = ctx;
        viewer::AreaWeatherFrame weather;
        viewer::apply_scene_weather(overcast, weather, scene, 0, viewer::parse_weather_preset(preset));
        ASSERT_TRUE(weather.weather_overridden);
        EXPECT_LT(overcast.lighting.key_color.r, ctx.lighting.key_color.r);
        EXPECT_GT(overcast.lighting.key_color.r, 0.5f * ctx.lighting.key_color.r);
        const auto storm = viewer::resolve_scene_shadow(
            overcast, scene.bounds, viewer::kSceneShadowMapResolution, nw::render::kShadowCascadeCount);
        ASSERT_TRUE(storm.enabled);
        EXPECT_EQ(storm.cascade_count, shadow.cascade_count);
        EXPECT_EQ(storm.world_to_shadow, shadow.world_to_shadow);
        EXPECT_FLOAT_EQ(storm.strength, shadow.strength);
    }

    // The camera is stationary. Advancing the sun alone must move the shadow map.
    ctx.lighting = viewer::resolve_preview_scene_lighting(scene, viewer::kAreaDayNightCycleSeconds * 0.34f);
    const auto afternoon = viewer::resolve_scene_shadow(
        ctx, scene.bounds, viewer::kSceneShadowMapResolution, nw::render::kShadowCascadeCount);
    ASSERT_TRUE(afternoon.enabled);
    for (uint32_t i = 0; i < shadow.cascade_count; ++i) {
        EXPECT_NE(shadow.world_to_shadow[i], afternoon.world_to_shadow[i]);
    }
}

TEST(RenderViewerLighting, CascadeShadowProjectionRejectsSubTexelCameraMotion)
{
    namespace viewer = nw::render::viewer;

    const auto make_context = [](glm::vec3 offset) {
        nw::render::RenderContext ctx{};
        ctx.camera_position = glm::vec3{0.0f, -20.0f, 15.0f} + offset;
        ctx.camera_target = offset;
        ctx.camera_near_plane = 0.1f;
        ctx.camera_far_plane = 200.0f;
        ctx.view = glm::lookAt(
            ctx.camera_position, ctx.camera_target, glm::vec3{0.0f, 0.0f, 1.0f});
        ctx.projection = glm::perspective(
            glm::radians(60.0f), 1.0f, ctx.camera_near_plane, ctx.camera_far_plane);
        ctx.lighting_space = nw::render::LightingSpace::world_space;
        ctx.lighting.key_direction = glm::normalize(glm::vec3{0.4f, 0.6f, -1.0f});
        ctx.lighting.key_intensity = 1.0f;
        return ctx;
    };

    const nw::render::Bounds bounds{
        .min = {-50.0f, -50.0f, -10.0f},
        .max = {50.0f, 50.0f, 20.0f},
    };
    const auto first = viewer::resolve_scene_shadow(
        make_context({0.0f, 0.0f, 0.0f}), bounds);
    const auto moved = viewer::resolve_scene_shadow(
        make_context({0.001f, -0.001f, 0.0f}), bounds);
    ASSERT_TRUE(first.enabled);
    ASSERT_TRUE(moved.enabled);

    constexpr float kMaxProjectionDrift = 2.0f
        / static_cast<float>(viewer::kSceneShadowMapResolution)
        / 64.0f;
    const glm::vec4 world_point{4.0f, 5.0f, 1.0f, 1.0f};
    for (uint32_t cascade = 0; cascade < first.cascade_count; ++cascade) {
        const glm::vec4 first_shadow = first.world_to_shadow[cascade] * world_point;
        const glm::vec4 moved_shadow = moved.world_to_shadow[cascade] * world_point;
        EXPECT_NEAR(first_shadow.x, moved_shadow.x, kMaxProjectionDrift);
        EXPECT_NEAR(first_shadow.y, moved_shadow.y, kMaxProjectionDrift);
    }
}

TEST(RenderViewerLighting, CascadeShadowProjectionStableUnderCameraRotationAndIncludesUpwindCasters)
{
    namespace viewer = nw::render::viewer;

    const glm::vec3 light_dir = glm::normalize(glm::vec3{0.4f, 0.6f, 0.7f});
    const auto make_context = [&](float yaw_radians) {
        nw::render::RenderContext ctx{};
        ctx.camera_target = glm::vec3{0.0f, 0.0f, 1.0f};
        ctx.camera_position = ctx.camera_target
            + glm::vec3{std::sin(yaw_radians) * 16.0f, -std::cos(yaw_radians) * 16.0f, 12.0f};
        ctx.camera_near_plane = 0.1f;
        ctx.camera_far_plane = 200.0f;
        ctx.view = glm::lookAt(
            ctx.camera_position, ctx.camera_target, glm::vec3{0.0f, 0.0f, 1.0f});
        ctx.projection = glm::perspective(
            glm::radians(60.0f), 1.5f, ctx.camera_near_plane, ctx.camera_far_plane);
        ctx.lighting_space = nw::render::LightingSpace::world_space;
        ctx.lighting.key_direction = light_dir;
        ctx.lighting.key_intensity = 1.0f;
        return ctx;
    };

    const nw::render::Bounds area_bounds{
        .min = {-100.0f, -100.0f, -5.0f},
        .max = {100.0f, 100.0f, 45.0f},
    };
    const auto base = viewer::resolve_scene_shadow(make_context(0.0f), area_bounds);
    const auto rotated = viewer::resolve_scene_shadow(make_context(0.61f), area_bounds);
    ASSERT_TRUE(base.enabled);
    ASSERT_TRUE(rotated.enabled);

    const float half_res = static_cast<float>(viewer::kSceneShadowMapResolution) * 0.5f;
    const glm::vec4 world_point{3.0f, 4.0f, 1.0f, 1.0f};
    for (uint32_t cascade = 0; cascade < base.cascade_count; ++cascade) {
        // World-space texel scale must be invariant to camera yaw rotation.
        for (int col = 0; col < 3; ++col) {
            EXPECT_NEAR(base.world_to_shadow[cascade][col].x,
                rotated.world_to_shadow[cascade][col].x, 1.0e-5f);
            EXPECT_NEAR(base.world_to_shadow[cascade][col].y,
                rotated.world_to_shadow[cascade][col].y, 1.0e-5f);
        }
        // Stationary world points shift only in whole shadow texels under rotation.
        const glm::vec2 base_tex = glm::vec2{base.world_to_shadow[cascade] * world_point} * half_res;
        const glm::vec2 rot_tex = glm::vec2{rotated.world_to_shadow[cascade] * world_point} * half_res;
        const glm::vec2 delta_tex = rot_tex - base_tex;
        EXPECT_NEAR(delta_tex.x, std::round(delta_tex.x), 1.0e-3f);
        EXPECT_NEAR(delta_tex.y, std::round(delta_tex.y), 1.0e-3f);
    }

    // A tall caster 35m upwind along light_dir must stay inside cascade 0 depth [0, 1].
    const glm::vec4 upwind_caster{glm::vec3{0.0f, 0.0f, 1.0f} + light_dir * 35.0f, 1.0f};
    const glm::vec4 upwind_clip = base.world_to_shadow[0] * upwind_caster;
    const glm::vec3 upwind_ndc = glm::vec3{upwind_clip} / upwind_clip.w;
    EXPECT_GE(upwind_ndc.z, 0.0f);
    EXPECT_LE(upwind_ndc.z, 1.0f);
}

TEST(RenderViewerLighting, NwnRenderModelsUseStudioLighting)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    auto model = make_area_mesh_model();
    model->source_kind = nw::render::ModelAssetSourceKind::nwn;
    scene.add(std::move(model));

    const auto lighting = viewer::resolve_preview_scene_lighting(
        scene, 0.0f, viewer::AreaLightingMode::authored);

    EXPECT_GT(lighting.key_intensity, 0.0f);
    EXPECT_GT(glm::length(lighting.ambient), 0.0f);
}

TEST(RenderViewerLighting, GltfRenderModelsRemainUnlit)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    auto model = make_area_mesh_model();
    model->source_kind = nw::render::ModelAssetSourceKind::gltf;
    scene.add(std::move(model));

    const auto lighting = viewer::resolve_preview_scene_lighting(
        scene, 0.0f, viewer::AreaLightingMode::authored);

    EXPECT_FLOAT_EQ(lighting.key_intensity, 0.0f);
    EXPECT_FLOAT_EQ(glm::length(lighting.ambient), 0.0f);
}

TEST(RenderViewerLighting, DynamicLocalLightFollowsTrackedModelNode)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    auto model = std::make_unique<nw::render::RenderModel>();
    model->nodes.push_back(nw::render::Node{
        .parent = -1,
        .world_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{1.0f, 2.0f, 3.0f}),
    });
    scene.add(std::move(model));
    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->root_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{10.0f, 20.0f, 30.0f});
    viewer::sync_model_instance_runtime_state(scene);

    scene.local_lights.push_back(viewer::SceneLocalLight{
        .position = {0.0f, 0.0f, 0.0f},
        .radius = 4.0f,
        .color = {1.0f, 0.8f, 0.5f},
        .intensity = 1.0f,
        .base_radius = 4.0f,
        .base_intensity = 1.0f,
        .source = viewer::SceneLocalLightSource::authored_model,
        .model_index = 0,
        .model_source_node_index = 0,
    });
    viewer::refresh_scene_local_light_render_data(scene);
    scene.invalidate_runtime_update_indices();

    constexpr std::array<uint32_t, 1> changed_models{0u};
    const bool changed = viewer::refresh_scene_dynamic_local_light_render_data(
        scene, changed_models);

    ASSERT_TRUE(changed);
    ASSERT_EQ(scene.render_local_lights.size(), 1u);
    EXPECT_NEAR(scene.local_lights[0].position.x, 11.0f, 1.0e-5f);
    EXPECT_NEAR(scene.local_lights[0].position.y, 22.0f, 1.0e-5f);
    EXPECT_NEAR(scene.local_lights[0].position.z, 33.0f, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].position.x, scene.local_lights[0].position.x, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].position.y, scene.local_lights[0].position.y, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].position.z, scene.local_lights[0].position.z, 1.0e-5f);
}

TEST(RenderViewerLighting, IncrementalDynamicLocalLightRefreshMatchesFullRefresh)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    for (uint32_t model_index = 0; model_index < 2u; ++model_index) {
        auto model = std::make_unique<nw::render::RenderModel>();
        model->nodes.push_back(nw::render::Node{
            .parent = -1,
            .world_transform = glm::translate(
                glm::mat4{1.0f}, glm::vec3{1.0f + static_cast<float>(model_index), 2.0f, 3.0f}),
        });
        scene.add(std::move(model));

        scene.local_lights.push_back(viewer::SceneLocalLight{
            .position = {0.0f, 0.0f, 0.0f},
            .radius = 4.0f + static_cast<float>(model_index),
            .color = {1.0f, 0.8f, 0.5f},
            .intensity = 1.0f,
            .base_radius = 4.0f + static_cast<float>(model_index),
            .base_intensity = 1.0f,
            .source = viewer::SceneLocalLightSource::authored_model,
            .model_index = model_index,
            .model_source_node_index = 0,
        });
    }
    scene.local_lights.push_back(viewer::SceneLocalLight{
        .position = {7.0f, 8.0f, 9.0f},
        .radius = 6.0f,
        .color = {0.25f, 0.5f, 0.75f},
        .intensity = 0.5f,
        .base_radius = 6.0f,
        .base_intensity = 0.5f,
        .source = viewer::SceneLocalLightSource::placeable_table,
    });

    viewer::sync_model_instance_runtime_state(scene);
    viewer::refresh_scene_local_light_render_data(scene);
    ASSERT_TRUE(viewer::refresh_scene_dynamic_local_light_render_data(scene));

    auto* moved_instance = scene.static_model_instance(0);
    ASSERT_NE(moved_instance, nullptr);
    moved_instance->root_transform = glm::translate(
        glm::mat4{1.0f}, glm::vec3{10.0f, 20.0f, 30.0f});
    constexpr std::array<uint32_t, 1> changed_models{0u};
    viewer::sync_model_instance_runtime_state(scene, changed_models);

    const auto stale_local_lights = scene.local_lights;
    const auto stale_render_lights = scene.render_local_lights;
    ASSERT_TRUE(viewer::refresh_scene_dynamic_local_light_render_data(scene, changed_models));
    const auto incremental_local_lights = scene.local_lights;
    const auto incremental_render_lights = scene.render_local_lights;

    scene.local_lights = stale_local_lights;
    scene.render_local_lights = stale_render_lights;
    ASSERT_TRUE(viewer::refresh_scene_dynamic_local_light_render_data(scene));

    ASSERT_EQ(scene.local_lights.size(), incremental_local_lights.size());
    for (size_t i = 0; i < scene.local_lights.size(); ++i) {
        const auto& actual = scene.local_lights[i];
        const auto& expected = incremental_local_lights[i];
        EXPECT_EQ(actual.position, expected.position);
        EXPECT_EQ(actual.radius, expected.radius);
        EXPECT_EQ(actual.color, expected.color);
        EXPECT_EQ(actual.intensity, expected.intensity);
        EXPECT_EQ(actual.base_radius, expected.base_radius);
        EXPECT_EQ(actual.base_intensity, expected.base_intensity);
        EXPECT_EQ(actual.source, expected.source);
        EXPECT_EQ(actual.model_index, expected.model_index);
        EXPECT_EQ(actual.model_source_node_index, expected.model_source_node_index);
        EXPECT_EQ(actual.tile_x, expected.tile_x);
        EXPECT_EQ(actual.tile_y, expected.tile_y);
        EXPECT_EQ(actual.tile_orientation, expected.tile_orientation);
        EXPECT_EQ(actual.dynamic, expected.dynamic);
        EXPECT_EQ(actual.affect_dynamic, expected.affect_dynamic);
        EXPECT_EQ(actual.ambient_contribution, expected.ambient_contribution);
        EXPECT_EQ(actual.casts_shadow, expected.casts_shadow);
        EXPECT_EQ(actual.fading, expected.fading);
    }

    ASSERT_EQ(scene.render_local_lights.size(), incremental_render_lights.size());
    for (size_t i = 0; i < scene.render_local_lights.size(); ++i) {
        const auto& actual = scene.render_local_lights[i];
        const auto& expected = incremental_render_lights[i];
        EXPECT_EQ(actual.position, expected.position);
        EXPECT_EQ(actual.radius, expected.radius);
        EXPECT_EQ(actual.color, expected.color);
        EXPECT_EQ(actual.intensity, expected.intensity);
        EXPECT_EQ(actual.contribution, expected.contribution);
        EXPECT_EQ(actual.vertical_scale, expected.vertical_scale);
        EXPECT_EQ(actual.casts_shadow, expected.casts_shadow);
        EXPECT_EQ(actual.shadow_slot, expected.shadow_slot);
    }
}

TEST(RenderViewerLighting, DynamicLocalLightUsesCommonInstanceRoot)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    auto model = std::make_unique<nw::render::RenderModel>();
    model->nodes.push_back(nw::render::Node{
        .parent = -1,
        .world_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{1.0f, 2.0f, 3.0f}),
    });
    scene.add(std::move(model));

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->root_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{100.0f, 200.0f, 300.0f});
    viewer::sync_model_instance_runtime_state(scene);

    scene.local_lights.push_back(viewer::SceneLocalLight{
        .position = {0.0f, 0.0f, 0.0f},
        .radius = 4.0f,
        .color = {1.0f, 0.8f, 0.5f},
        .intensity = 1.0f,
        .base_radius = 4.0f,
        .base_intensity = 1.0f,
        .source = viewer::SceneLocalLightSource::authored_model,
        .model_index = 0,
        .model_source_node_index = 0,
    });
    viewer::refresh_scene_local_light_render_data(scene);

    const bool changed = viewer::refresh_scene_dynamic_local_light_render_data(scene);

    ASSERT_TRUE(changed);
    ASSERT_EQ(scene.render_local_lights.size(), 1u);
    EXPECT_NEAR(scene.local_lights[0].position.x, 101.0f, 1.0e-5f);
    EXPECT_NEAR(scene.local_lights[0].position.y, 202.0f, 1.0e-5f);
    EXPECT_NEAR(scene.local_lights[0].position.z, 303.0f, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].position.x, scene.local_lights[0].position.x, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].position.y, scene.local_lights[0].position.y, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].position.z, scene.local_lights[0].position.z, 1.0e-5f);
}

TEST(RenderViewerLighting, DynamicLocalLightRejectsStaleCommonInstance)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    auto model = std::make_unique<nw::render::RenderModel>();
    model->nodes.push_back(nw::render::Node{
        .parent = -1,
        .world_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{1.0f, 2.0f, 3.0f}),
    });
    scene.add(std::move(model));
    ASSERT_EQ(scene.static_model_instance_handles.size(), 1u);

    scene.local_lights.push_back(viewer::SceneLocalLight{
        .position = {0.0f, 0.0f, 0.0f},
        .radius = 4.0f,
        .color = {1.0f, 0.8f, 0.5f},
        .intensity = 1.0f,
        .base_radius = 4.0f,
        .base_intensity = 1.0f,
        .source = viewer::SceneLocalLightSource::authored_model,
        .model_index = 0,
        .model_source_node_index = 0,
    });
    viewer::refresh_scene_local_light_render_data(scene);
    scene.model_instances.destroy(scene.static_model_instance_handles[0]);

    const bool changed = viewer::refresh_scene_dynamic_local_light_render_data(scene);

    EXPECT_TRUE(changed);
    ASSERT_EQ(scene.render_local_lights.size(), 1u);
    EXPECT_NEAR(scene.local_lights[0].position.x, 0.0f, 1.0e-5f);
    EXPECT_NEAR(scene.local_lights[0].position.y, 0.0f, 1.0e-5f);
    EXPECT_NEAR(scene.local_lights[0].position.z, 0.0f, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].position.x, 0.0f, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].position.y, 0.0f, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].position.z, 0.0f, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].radius, 0.0f, 1.0e-5f);
    EXPECT_NEAR(scene.render_local_lights[0].intensity, 0.0f, 1.0e-5f);
}

TEST(RenderViewerCamera, AreaGameplayViewUsesLowPerspectiveCamera)
{
    nw::render::viewer::Camera camera;
    camera.set_area_gameplay_view(nw::render::Bounds{
        .min = {0.0f, 0.0f, 0.0f},
        .max = {100.0f, 80.0f, 10.0f},
    });

    const glm::vec3 position = camera.get_position();
    const glm::vec3 target = camera.get_target();
    const glm::vec3 delta = target - position;

    EXPECT_FALSE(camera.is_orthographic());
    EXPECT_NEAR(camera.fov_degrees(), 65.0f, 1.0e-5f);
    EXPECT_NEAR(position.x, 18.0f, 1.0e-5f);
    EXPECT_NEAR(position.y, 14.4f, 1.0e-5f);
    EXPECT_NEAR(position.z, 7.0f, 1.0e-5f);
    EXPECT_GT(target.x, position.x);
    EXPECT_GT(target.y, position.y);
    EXPECT_LT(target.z, position.z);
    EXPECT_NEAR(glm::length(glm::vec2{delta.x, delta.y}), 35.0f, 1.0e-4f);
}

TEST(RenderViewerCamera, AreaEditorMovesCameraWithoutPlanarBounds)
{
    nw::render::viewer::Camera camera;
    camera.set_area_overview(nw::render::Bounds{
        .min = {0.0f, 0.0f, 0.0f},
        .max = {100.0f, 80.0f, 10.0f},
    });
    const glm::vec3 initial_target = camera.get_target();
    const float distance
        = glm::length(camera.get_position() - initial_target);
    const glm::mat4 initial_view = camera.get_view_matrix();

    ASSERT_TRUE(camera.orbit_around_target(90.0f, 0.0f, 5.0f, 90.0f));
    EXPECT_EQ(camera.get_target(), initial_target);
    EXPECT_NE(camera.get_view_matrix(), initial_view);

    ASSERT_TRUE(camera.translate_planar(10000.0f, 0.0f));
    const glm::vec3 translated_target = camera.get_target();
    const glm::vec2 translation{translated_target - initial_target};
    EXPECT_NEAR(glm::length(translation), 10000.0f, 1.0e-3f);
    EXPECT_NEAR(translated_target.z, initial_target.z, 1.0e-5f);
    EXPECT_NEAR(glm::length(
                    camera.get_position() - translated_target),
        distance,
        1.0e-3f);

    ASSERT_TRUE(camera.orbit_around_target(0.0f, -5.0f, 5.0f, 90.0f));
    EXPECT_FALSE(camera.is_orthographic());
    EXPECT_EQ(camera.get_target(), translated_target);
    EXPECT_GT(camera.get_position().z, translated_target.z);

    ASSERT_TRUE(camera.orbit_around_target(0.0f, -1000.0f, 5.0f, 90.0f));
    EXPECT_GT(camera.get_position().z, translated_target.z);
    EXPECT_NEAR(glm::length(
                    camera.get_position() - translated_target),
        distance,
        1.0e-3f);

    const glm::vec3 position = camera.get_position();
    EXPECT_FALSE(camera.translate_planar(
        std::numeric_limits<float>::infinity(), 0.0f));
    EXPECT_FALSE(camera.orbit_around_target(
        0.0f, 0.0f, 90.0f, 5.0f));
    EXPECT_EQ(camera.get_position(), position);
    EXPECT_EQ(camera.get_target(), translated_target);
}

TEST(RenderViewerCamera, AreaOverviewPanIsFiniteAtVerticalPole)
{
    nw::render::viewer::Camera camera;
    camera.set_area_overview(nw::render::Bounds{
        .min = {0.0f, 0.0f, 0.0f},
        .max = {100.0f, 80.0f, 10.0f},
    });

    camera.pan(8.0f, -6.0f);
    const glm::vec3 position = camera.get_position();
    const glm::vec3 target = camera.get_target();
    EXPECT_TRUE(std::isfinite(position.x));
    EXPECT_TRUE(std::isfinite(position.y));
    EXPECT_TRUE(std::isfinite(position.z));
    EXPECT_TRUE(std::isfinite(target.x));
    EXPECT_TRUE(std::isfinite(target.y));
    EXPECT_TRUE(std::isfinite(target.z));
}

TEST(RenderViewerCamera, FocusOnFramesBoundsFromCurrentSide)
{
    nw::render::viewer::Camera camera;
    camera.set_area_overview(nw::render::Bounds{
        .min = {0.0f, 0.0f, 0.0f},
        .max = {100.0f, 80.0f, 10.0f},
    });

    const glm::vec3 overview_offset = camera.get_position() - camera.get_target();
    const nw::render::Bounds overview_bounds{
        .min = {23.0f, 28.0f, 2.0f},
        .max = {27.0f, 32.0f, 6.0f},
    };
    const glm::vec3 overview_target = overview_bounds.center();
    ASSERT_TRUE(camera.focus_on(overview_bounds));

    EXPECT_TRUE(camera.is_orthographic());
    EXPECT_EQ(camera.get_target(), overview_target);
    EXPECT_NEAR(glm::length(
                    (camera.get_position() - camera.get_target()) - overview_offset),
        0.0f,
        1.0e-5f);

    camera.set_area_gameplay_view(nw::render::Bounds{
        .min = {0.0f, 0.0f, 0.0f},
        .max = {100.0f, 80.0f, 10.0f},
    });
    camera.move_forward(4.0f);
    camera.yaw(15.0f);
    ASSERT_NEAR(glm::length(camera.get_position() - camera.get_target()), 1.0f, 1.0e-5f);

    const nw::render::Bounds gameplay_bounds{
        .min = {68.0f, 63.0f, 1.0f},
        .max = {72.0f, 67.0f, 5.0f},
    };
    const glm::vec3 gameplay_target = gameplay_bounds.center();
    const glm::vec2 gameplay_approach = glm::normalize(
        glm::vec2{camera.get_position() - gameplay_target});
    ASSERT_TRUE(camera.focus_on(gameplay_bounds));
    const glm::vec4 gameplay_clip = camera.get_projection_matrix()
        * camera.get_view_matrix()
        * glm::vec4{gameplay_target, 1.0f};

    EXPECT_EQ(camera.get_target(), gameplay_target);
    EXPECT_NEAR(
        glm::length(camera.get_position() - camera.get_target()),
        gameplay_bounds.radius() * 2.5f,
        1.0e-5f);
    EXPECT_NEAR(
        glm::dot(
            glm::normalize(glm::vec2{camera.get_position() - camera.get_target()}),
            gameplay_approach),
        1.0f,
        1.0e-5f);
    ASSERT_GT(std::abs(gameplay_clip.w), 1.0e-5f);
    EXPECT_NEAR(gameplay_clip.x / gameplay_clip.w, 0.0f, 1.0e-5f);
    EXPECT_NEAR(gameplay_clip.y / gameplay_clip.w, 0.0f, 1.0e-5f);

    camera.set_orbit_view({1.0f, 2.0f, 3.0f}, 12.0f, 35.0f, 20.0f);
    const nw::render::Bounds orbit_bounds{
        .min = {38.0f, 48.0f, 4.0f},
        .max = {42.0f, 52.0f, 8.0f},
    };
    const glm::vec3 orbit_target = orbit_bounds.center();
    const glm::vec2 orbit_approach = glm::normalize(
        glm::vec2{camera.get_position() - orbit_target});
    ASSERT_TRUE(camera.focus_on(orbit_bounds));

    EXPECT_FALSE(camera.is_orthographic());
    EXPECT_EQ(camera.get_target(), orbit_target);
    EXPECT_NEAR(
        glm::length(camera.get_position() - camera.get_target()),
        orbit_bounds.radius() * 2.5f,
        1.0e-5f);
    EXPECT_NEAR(
        glm::dot(
            glm::normalize(glm::vec2{camera.get_position() - camera.get_target()}),
            orbit_approach),
        1.0f,
        1.0e-5f);

    const glm::vec3 position_before_invalid_target = camera.get_position();
    EXPECT_FALSE(camera.focus_on(nw::render::Bounds{
        .min = {std::numeric_limits<float>::infinity(), 0.0f, 0.0f},
        .max = {1.0f, 1.0f, 1.0f},
    }));
    EXPECT_EQ(camera.get_target(), orbit_target);
    EXPECT_EQ(camera.get_position(), position_before_invalid_target);
}

TEST(RenderViewerLighting, FilteredAreaFrameKeepsModelBoundDynamicLights)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 1;

    auto first = make_area_mesh_model();
    first->bounds = nw::render::Bounds{.min = {0.0f, 0.0f, 0.0f}, .max = {1.0f, 1.0f, 1.0f}};
    first->primitives.front().bounds = first->bounds;
    scene.add(std::move(first));
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .tile_x = 0,
        .tile_y = 0,
        .static_candidate = true,
    };

    auto second = make_area_mesh_model();
    second->bounds = nw::render::Bounds{.min = {10.0f, 0.0f, 0.0f}, .max = {11.0f, 1.0f, 1.0f}};
    second->primitives.front().bounds = second->bounds;
    scene.add(std::move(second));
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .tile_x = 1,
        .tile_y = 0,
        .static_candidate = true,
    };

    scene.local_lights.push_back(viewer::SceneLocalLight{
        .position = {0.5f, 0.5f, 0.5f},
        .radius = 1.0f,
        .color = {1.0f, 1.0f, 1.0f},
        .intensity = 1.0f,
        .base_radius = 1.0f,
        .base_intensity = 1.0f,
        .source = viewer::SceneLocalLightSource::tile_model,
    });
    scene.local_lights.push_back(viewer::SceneLocalLight{
        .position = {0.5f, 0.5f, 0.5f},
        .radius = 1.0f,
        .color = {1.0f, 0.6f, 0.3f},
        .intensity = 1.0f,
        .base_radius = 1.0f,
        .base_intensity = 1.0f,
        .source = viewer::SceneLocalLightSource::authored_model,
        .model_index = 0,
        .model_source_node_index = 0,
    });
    viewer::refresh_scene_local_light_render_data(scene);

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);
    ASSERT_EQ(area_scene.dynamic_light_indices().size(), 1u);
    EXPECT_EQ(area_scene.dynamic_light_indices()[0], 1u);

    viewer::AreaRenderFrame frame;
    const uint8_t visible_chunks[] = {0u, 1u};
    viewer::AreaRenderCullContext cull{};
    cull.enabled = true;
    cull.chunk_visibility_enabled = true;
    cull.visible_chunk_mask = std::span<const uint8_t>{visible_chunks};
    cull.view_projection = glm::ortho(-100.0f, 100.0f, -100.0f, 100.0f, -100.0f, 100.0f);
    prepare_area_frame(area_scene, frame, cull);

    ASSERT_TRUE(frame.uses_filtered_light_indices());
    ASSERT_EQ(frame.visible_light_indices().size(), 1u);
    EXPECT_EQ(frame.visible_light_indices()[0], 1u);
}

TEST(RenderViewerLighting, SelectedLightRecordTotalsMatchVisibleSurfaces)
{
    namespace viewer = nw::render::viewer;
    viewer::PreviewScene scene;
    add_grid_area_tiles(scene, 8, 1);
    for (auto& model : scene.static_models) {
        for (const auto mode : {nw::render::MaterialMode::cutout,
                 nw::render::MaterialMode::water,
                 nw::render::MaterialMode::transparent}) {
            auto primitive = model->primitives.front();
            primitive.material = static_cast<uint32_t>(model->materials.size());
            model->materials.push_back(nw::render::Material{.alpha_mode = mode});
            model->primitives.push_back(primitive);
        }
    }
    scene.render_local_lights = {
        {.position = {20.0f, 0.0f, 1.0f}, .radius = 1000.0f, .color = {0.0f, 0.0f, 0.0f}, .intensity = 4.0f},
        {.position = {20.0f, 0.0f, 1.0f}, .radius = 1000.0f, .color = {0.5f, 0.75f, 0.25f}, .intensity = 2.0f},
    };
    viewer::AreaRenderScene records;
    records.rebuild(scene);
    viewer::AreaRenderFrame frame;
    viewer::prepare_area_frame(records, frame);
    ASSERT_TRUE(frame.uses_cached_draw_lists());

    // Reference the original four renderer-facing streams, independently of
    // record range sizes. This also exercises the cached visibility filter.
    const auto check = [&](std::span<const nw::render::LocalLight> lights,
                           uint32_t initial_total = 0u) {
        viewer::ViewerFrameStats actual{};
        actual.local_light_selected_draw_count = initial_total;
        actual.local_light_selected_total = initial_total;
        actual.local_light_selected_colored_total = initial_total;
        viewer::accumulate_area_selected_light_stats(actual, records, frame, lights);
        uint64_t draws = initial_total;
        uint64_t total = initial_total;
        uint64_t colored = initial_total;
        uint32_t max_count = 0u;
        float max_color = 0.0f;
        float max_intensity = 0.0f;
        const auto& surfaces = records.prepared_model_surface_draws().draws;
        for (const auto indices : {frame.visible_opaque_prepared_surface_indices(),
                 frame.visible_cutout_prepared_surface_indices(),
                 frame.visible_water_prepared_surface_indices(),
                 frame.visible_transparent_prepared_surface_indices()}) {
            for (const auto index : indices) {
                ASSERT_LT(index, surfaces.size());
                const auto record = surfaces[index].handle_index;
                if (frame.filters_cached_draw_records() && !frame.record_visible(record)) {
                    continue;
                }
                uint32_t selected = 0u;
                for (const auto light_index : records.light_indices_for_record(record)) {
                    if (light_index >= lights.size()) {
                        continue;
                    }
                    const auto& light = lights[light_index];
                    const float color = std::max(light.color.x, std::max(light.color.y, light.color.z));
                    ++selected;
                    colored += color > 1.0e-4f;
                    max_color = std::max(max_color, color);
                    max_intensity = std::max(max_intensity, light.intensity);
                }
                draws += selected != 0u;
                total += selected;
                max_count = std::max(max_count, selected);
            }
        }
        const auto limit = std::numeric_limits<uint32_t>::max();
        EXPECT_EQ(actual.local_light_selected_draw_count, std::min<uint64_t>(draws, limit));
        EXPECT_EQ(actual.local_light_selected_total, std::min<uint64_t>(total, limit));
        EXPECT_EQ(actual.local_light_selected_colored_total, std::min<uint64_t>(colored, limit));
        EXPECT_EQ(actual.local_light_selected_max, max_count);
        EXPECT_EQ(actual.local_light_selected_color_max, max_color);
        EXPECT_EQ(actual.local_light_selected_intensity_max, max_intensity);
    };
    check(scene.render_local_lights);
    check(scene.render_local_lights, std::numeric_limits<uint32_t>::max() - 1u);
    check(std::span{scene.render_local_lights}.first(1u)); // Stale light indices.
    check({});

    scene.render_local_lights[0].color = {0.0f, 2.0f, 0.0f};
    scene.render_local_lights[1].intensity = 8.0f;
    check(scene.render_local_lights); // Current values without rebuilding rows.

    scene.static_model_instance(6u)->visible = false;
    scene.static_model_instance(7u)->scene_animation_enabled = true;
    records.rebuild(scene);
    const std::array suppressed{2u};
    ASSERT_TRUE(records.set_tile_preview_suppressed_models(suppressed));
    const uint8_t chunks[] = {1u, 0u, 1u, 0u, 0u, 0u, 1u, 1u};
    viewer::AreaRenderCullContext cull{};
    cull.enabled = true;
    cull.chunk_visibility_enabled = true;
    cull.visible_chunk_mask = chunks;
    cull.view_projection = glm::ortho(-100.0f, 100.0f, -100.0f, 100.0f, -100.0f, 100.0f);
    viewer::prepare_area_frame(records, frame, cull);
    EXPECT_FALSE(frame.uses_cached_draw_lists());
    EXPECT_EQ(frame.stats().visible_static_record_count, 1u);
    EXPECT_EQ(frame.stats().visible_dynamic_record_count, 1u);
    check(scene.render_local_lights);

    // High coverage uses the scene's full sorted streams with a record filter.
    for (auto& model : scene.static_models) {
        model->primitives.resize(1024u, model->primitives.front());
    }
    records.rebuild(scene);
    ASSERT_TRUE(records.set_tile_preview_suppressed_models(suppressed));
    viewer::prepare_area_frame(records, frame);
    ASSERT_TRUE(frame.filters_cached_draw_records());
    check(scene.render_local_lights);

    frame.clear();
    check(scene.render_local_lights);
}

TEST(RenderViewerLighting, LocalShadowSelectionIsStableAcrossCandidateOrder)
{
    std::vector<nw::render::LocalLight> lights{
        nw::render::LocalLight{.position = {100.0f, 0.0f, 4.0f}, .radius = 80.0f, .intensity = 1.0f},
        nw::render::LocalLight{.position = {150.0f, 0.0f, 4.0f}, .radius = 80.0f, .intensity = 1.0f},
        nw::render::LocalLight{.position = {200.0f, 0.0f, 4.0f}, .radius = 80.0f, .intensity = 1.0f},
        nw::render::LocalLight{.position = {250.0f, 0.0f, 4.0f}, .radius = 80.0f, .intensity = 1.0f},
        nw::render::LocalLight{.position = {400.0f, 0.0f, 4.0f}, .radius = 80.0f, .intensity = 1.0f},
    };

    constexpr std::array<uint32_t, 5> forward_candidates{0u, 1u, 2u, 3u, 4u};
    constexpr std::array<uint32_t, 5> reverse_candidates{4u, 3u, 2u, 1u, 0u};
    auto shadows = nw::render::viewer::resolve_local_shadows(
        lights, std::span<const uint32_t>{forward_candidates});
    ASSERT_EQ(shadows.count, nw::render::kLocalShadowCount);
    EXPECT_EQ(lights[0].shadow_slot, 0);
    EXPECT_EQ(lights[1].shadow_slot, 1);
    EXPECT_EQ(lights[2].shadow_slot, 2);
    EXPECT_EQ(lights[3].shadow_slot, 3);
    EXPECT_EQ(lights[4].shadow_slot, -1);

    shadows = nw::render::viewer::resolve_local_shadows(
        lights, std::span<const uint32_t>{reverse_candidates});
    ASSERT_EQ(shadows.count, nw::render::kLocalShadowCount);
    EXPECT_EQ(lights[0].shadow_slot, 0);
    EXPECT_EQ(lights[1].shadow_slot, 1);
    EXPECT_EQ(lights[2].shadow_slot, 2);
    EXPECT_EQ(lights[3].shadow_slot, 3);
    EXPECT_EQ(lights[4].shadow_slot, -1);
}

TEST(RenderViewerLighting, LocalShadowSelectionPrefersLightsNearFocusOverDistantLights)
{
    std::vector<nw::render::LocalLight> lights{
        // Far bright light (would win without distance weighting)
        nw::render::LocalLight{.position = {120.0f, 0.0f, 4.0f}, .radius = 20.0f, .intensity = 2.0f},
        // Four torches right around the player focus at (0, 0, 1)
        nw::render::LocalLight{.position = {2.0f, 0.0f, 3.0f}, .radius = 10.0f, .intensity = 1.0f},
        nw::render::LocalLight{.position = {-3.0f, 2.0f, 3.0f}, .radius = 10.0f, .intensity = 1.0f},
        nw::render::LocalLight{.position = {0.0f, -4.0f, 3.0f}, .radius = 10.0f, .intensity = 1.0f},
        nw::render::LocalLight{.position = {4.0f, 3.0f, 3.0f}, .radius = 10.0f, .intensity = 1.0f},
    };

    const auto shadows = nw::render::viewer::resolve_local_shadows(
        lights, std::nullopt, glm::vec3{0.0f, 0.0f, 1.0f});
    ASSERT_EQ(shadows.count, nw::render::kLocalShadowCount);
    EXPECT_EQ(lights[0].shadow_slot, -1);
    EXPECT_GE(lights[1].shadow_slot, 0);
    EXPECT_GE(lights[2].shadow_slot, 0);
    EXPECT_GE(lights[3].shadow_slot, 0);
    EXPECT_GE(lights[4].shadow_slot, 0);
}

TEST(RenderViewerShadow, RejectsOutOfRangePassCountsBeforeRendering)
{
    namespace viewer = nw::render::viewer;
    nw::render::RenderService service{nullptr};
    viewer::PreviewScene scene;
    for (const uint32_t count : {0u, nw::render::kShadowCascadeCount + 1u,
             std::numeric_limits<uint32_t>::max()}) {
        nw::render::SceneShadow shadow{};
        shadow.enabled = true;
        shadow.cascade_count = count;
        viewer::ShadowRenderStats stats{.submitted_model_count = 7u};
        EXPECT_FALSE(viewer::render_scene_shadow_maps(service, {}, nullptr, scene,
            shadow, viewer::kSceneShadowMapResolution, &stats));
        EXPECT_FALSE(shadow.enabled);
        EXPECT_EQ(stats.submitted_model_count, 0u);
    }
    for (const uint32_t count : {nw::render::kLocalShadowCount + 1u,
             std::numeric_limits<uint32_t>::max()}) {
        nw::render::SceneLocalShadows shadows{};
        shadows.count = count;
        viewer::LocalShadowRenderStats stats{.submitted_model_count = 7u};
        EXPECT_FALSE(viewer::render_local_shadow_maps(service, {}, nullptr, scene,
            shadows, viewer::kLocalShadowMapResolution, &stats));
        EXPECT_EQ(shadows.count, 0u);
        EXPECT_EQ(stats.submitted_model_count, 0u);
    }
}

TEST(RenderViewerShadow, PreparedSurfaceDropsWaterShadowCaster)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    auto model = make_area_mesh_model(nw::render::MaterialMode::water);
    ASSERT_FALSE(model->primitives.empty());
    model->primitives[0].casts_shadow = true;
    model->shadow = nw::render::summarize_render_model_shadows(*model);
    scene.add(std::move(model));

    const auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_FALSE(instance->shadow.casts_shadow);

    viewer::PreviewPreparedModelDraws prepared;
    viewer::collect_prepared_model_draws(prepared, scene);

    nw::render::PreparedModelSurfaceDrawList surfaces;
    nw::render::collect_prepared_model_surface_draws(
        surfaces,
        prepared.common,
        prepared.ranges);

    EXPECT_TRUE(surfaces.stats.valid());
    EXPECT_EQ(surfaces.stats.draw_count, 1u);
    EXPECT_EQ(surfaces.stats.shadow_caster_draw_count, 0u);
    ASSERT_EQ(surfaces.draws.size(), 1u);
    EXPECT_EQ(surfaces.draws[0].material_mode, nw::render::MaterialMode::water);
    EXPECT_FALSE(surfaces.draws[0].casts_shadow);
}

TEST(RenderViewerLighting, SceneConstantsCarryWaterAnimationTime)
{
    nw::render::RenderContext context;
    context.time_seconds = 12.5f;

    const auto constants = nw::render::make_scene_constants(context);

    EXPECT_FLOAT_EQ(constants.scene_motion.y, 12.5f);
}

TEST(RenderViewerShadow, PreparedSurfacesUseCommonInstanceShadowSummary)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.add(make_area_mesh_model(nw::render::MaterialMode::opaque));
    scene.add(make_shadow_render_model());
    auto* first_instance = scene.static_model_instance(0);
    ASSERT_NE(first_instance, nullptr);
    first_instance->shadow.casts_shadow = false;

    viewer::PreviewPreparedModelDraws prepared;
    nw::render::PreparedModelSurfaceDrawList surfaces;
    viewer::collect_prepared_model_surface_draws(prepared, surfaces, scene);

    ASSERT_EQ(surfaces.draws.size(), 2u);
    EXPECT_EQ(surfaces.stats.shadow_caster_draw_count, 1u);
    EXPECT_FALSE(surfaces.draws[0].casts_shadow);
    EXPECT_TRUE(surfaces.draws[1].casts_shadow);

    auto* second_instance = scene.static_model_instance(1);
    ASSERT_NE(second_instance, nullptr);
    second_instance->shadow.casts_shadow = false;
    viewer::collect_prepared_model_surface_draws(prepared, surfaces, scene);

    EXPECT_EQ(surfaces.stats.shadow_caster_draw_count, 0u);
    ASSERT_EQ(surfaces.draws.size(), 2u);
    EXPECT_FALSE(surfaces.draws[0].casts_shadow);
    EXPECT_FALSE(surfaces.draws[1].casts_shadow);
}

TEST(RenderViewerShadow, RenderModelPrimitiveShadowFlagSuppressesPreparedSurface)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    auto model = make_shadow_render_model();
    ASSERT_FALSE(model->primitives.empty());
    model->primitives[0].casts_shadow = false;
    model->shadow = nw::render::summarize_render_model_shadows(*model);
    scene.add(std::move(model));

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->shadow.casts_shadow = true;
    instance->shadow.caster_count = 1u;

    viewer::PreviewPreparedModelDraws prepared;
    nw::render::PreparedModelSurfaceDrawList surfaces;
    viewer::collect_prepared_model_surface_draws(prepared, surfaces, scene);

    ASSERT_EQ(prepared.common.draws.size(), 1u);
    EXPECT_TRUE(prepared.common.draws[0].instance_casts_shadow);
    EXPECT_FALSE(prepared.common.draws[0].primitive_casts_shadow);
    ASSERT_EQ(surfaces.draws.size(), 1u);
    EXPECT_FALSE(surfaces.draws[0].casts_shadow);
    EXPECT_EQ(surfaces.stats.shadow_caster_draw_count, 0u);
}

TEST(RenderViewerShadow, RenderModelRuntimeSyncTracksWorldBoundsAndShadowSummary)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.add(make_shadow_render_model());
    ASSERT_EQ(scene.static_model_instance_handles.size(), 1u);

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->visible = false;
    instance->root_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{10.0f, 20.0f, 3.0f});

    viewer::sync_model_instance_runtime_state(scene);

    instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_FALSE(instance->visible);
    EXPECT_NEAR(instance->current_bounds.min.x, 10.0f, 1.0e-5f);
    EXPECT_NEAR(instance->current_bounds.min.y, 20.0f, 1.0e-5f);
    EXPECT_NEAR(instance->current_bounds.min.z, 3.0f, 1.0e-5f);
    EXPECT_NEAR(instance->current_bounds.max.x, 12.0f, 1.0e-5f);
    EXPECT_NEAR(instance->current_bounds.max.y, 23.0f, 1.0e-5f);
    EXPECT_NEAR(instance->current_bounds.max.z, 7.0f, 1.0e-5f);
    EXPECT_TRUE(instance->shadow.casts_shadow);
    EXPECT_EQ(instance->shadow.caster_count, 1u);
    EXPECT_NEAR(instance->shadow.bounds.min.x, instance->current_bounds.min.x, 1.0e-5f);
    EXPECT_NEAR(instance->shadow.bounds.max.z, instance->current_bounds.max.z, 1.0e-5f);

    const auto scene_bounds = scene.current_bounds();
    EXPECT_NEAR(scene_bounds.min.x, 10.0f, 1.0e-5f);
    EXPECT_NEAR(scene_bounds.max.z, 7.0f, 1.0e-5f);
}

TEST(RenderAreaVisibility, RadiusMaskKeepsSquareAroundCamera)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    add_grid_area_tiles(scene, 5, 5);
    for (const size_t model_index : {chunk_index(5u, 2u, 2u), chunk_index(5u, 4u, 4u)}) {
        auto& model = *scene.static_models[model_index];
        model.primitives.front().casts_shadow = true;
        model.shadow = nw::render::summarize_render_model_shadows(model);
    }
    viewer::sync_model_instance_runtime_state(scene);

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);
    ASSERT_EQ(area_scene.stats().chunk_width, 5u);
    ASSERT_EQ(area_scene.stats().chunk_height, 5u);
    const uint32_t center_record = area_scene.record_index_for_render_model(
        static_cast<uint32_t>(chunk_index(5u, 2u, 2u)));
    const uint32_t far_record = area_scene.record_index_for_render_model(
        static_cast<uint32_t>(chunk_index(5u, 4u, 4u)));
    ASSERT_NE(center_record, viewer::kInvalidAreaRenderRecordIndex);
    ASSERT_NE(far_record, viewer::kInvalidAreaRenderRecordIndex);

    std::vector<uint8_t> mask;
    const size_t visible = viewer::rebuild_area_visibility_mask(
        area_scene,
        viewer::AreaVisibilityMaskOptions{
            .camera_position = {25.0f, 25.0f, 1.0f},
            .camera_target = {35.0f, 25.0f, 1.0f},
            .radius_tiles = 1,
            .mode = viewer::AreaVisibilityMaskMode::radius,
        },
        mask);

    ASSERT_EQ(mask.size(), 25u);
    EXPECT_EQ(visible, 9u);
    EXPECT_EQ(std::count(mask.begin(), mask.end(), uint8_t{1u}), 9);
    EXPECT_EQ(mask[chunk_index(5u, 2u, 2u)], 1u);
    EXPECT_EQ(mask[chunk_index(5u, 0u, 2u)], 0u);
    EXPECT_EQ(mask[chunk_index(5u, 4u, 4u)], 0u);

    viewer::AreaRenderFrame frame;
    viewer::AreaRenderCullContext cull{};
    cull.enabled = true;
    cull.chunk_visibility_enabled = true;
    cull.visible_chunk_mask = mask;
    cull.view_projection = glm::ortho(-100.0f, 100.0f, -100.0f, 100.0f, -100.0f, 100.0f);
    prepare_area_frame(area_scene, frame, cull);
    EXPECT_TRUE(frame.record_visible(center_record));
    EXPECT_FALSE(frame.record_visible(far_record));
    ASSERT_TRUE(frame.has_visible_bounds());
    EXPECT_NEAR(frame.visible_bounds().min.x, 10.0f, 1.0e-5f);
    EXPECT_NEAR(frame.visible_bounds().min.y, 10.0f, 1.0e-5f);
    EXPECT_NEAR(frame.visible_bounds().max.x, 40.0f, 1.0e-5f);
    EXPECT_NEAR(frame.visible_bounds().max.y, 40.0f, 1.0e-5f);
    ASSERT_TRUE(frame.has_shadow_caster_bounds());
    EXPECT_NEAR(frame.shadow_caster_bounds().min.x, 20.0f, 1.0e-5f);
    EXPECT_NEAR(frame.shadow_caster_bounds().min.y, 20.0f, 1.0e-5f);
    EXPECT_NEAR(frame.shadow_caster_bounds().max.x, 30.0f, 1.0e-5f);
    EXPECT_NEAR(frame.shadow_caster_bounds().max.y, 30.0f, 1.0e-5f);
}

TEST(RenderAreaVisibility, DynamicRecordRefreshUsesCommonInstanceRuntimeState)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 5;
    scene.area_height = 1;

    auto model = make_shadow_render_model();
    model->bounds = nw::render::Bounds{.min = {0.0f, 0.0f, 0.0f}, .max = {1.0f, 1.0f, 1.0f}};
    model->primitives.front().bounds = model->bounds;
    scene.add(std::move(model));
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::creature,
    };

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);
    ASSERT_EQ(area_scene.stats().dynamic_record_count, 1u);
    ASSERT_EQ(area_scene.model_instance_handles().size(), 1u);

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->root_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{20.0f, 2.0f, 0.0f});
    instance->current_bounds = nw::render::Bounds{
        .min = {20.0f, 2.0f, 0.0f},
        .max = {21.0f, 3.0f, 1.0f},
    };
    instance->shadow.bounds = instance->current_bounds;
    instance->shadow.casts_shadow = true;
    instance->shadow.caster_count = 1u;

    area_scene.refresh_runtime_records(scene);

    ASSERT_EQ(area_scene.bounds().size(), 1u);
    EXPECT_NEAR(area_scene.bounds()[0].min.x, 20.0f, 1.0e-5f);
    ASSERT_EQ(area_scene.root_transforms().size(), 1u);
    EXPECT_NEAR(area_scene.root_transforms()[0][3].x, 20.0f, 1.0e-5f);

    viewer::AreaRenderFrame frame;
    viewer::AreaRenderCullContext cull{};
    prepare_area_frame(area_scene, frame, cull);

    EXPECT_TRUE(frame.record_visible(0u));
    ASSERT_TRUE(frame.has_visible_bounds());
    EXPECT_NEAR(frame.visible_bounds().min.x, 20.0f, 1.0e-5f);
    ASSERT_TRUE(frame.has_shadow_caster_bounds());
    EXPECT_NEAR(frame.shadow_caster_bounds().max.x, 21.0f, 1.0e-5f);
}

TEST(RenderAreaVisibility, RenderModelAreaRecordUsesCommonInstanceState)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 1;

    scene.add(make_shadow_render_model());
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::creature,
        .tile_x = 1,
        .tile_y = 0,
    };

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);

    const uint32_t record = area_scene.record_index_for_render_model(0u);
    ASSERT_NE(record, viewer::kInvalidAreaRenderRecordIndex);
    ASSERT_EQ(area_scene.model_indices().size(), 1u);
    EXPECT_EQ(area_scene.model_indices()[record], 0u);
    EXPECT_EQ(area_scene.stats().record_count, 1u);
    EXPECT_EQ(area_scene.stats().dynamic_record_count, 1u);
    EXPECT_EQ(area_scene.stats().creature_record_count, 1u);
    EXPECT_EQ(area_scene.stats().opaque_cutout_record_count, 1u);
    EXPECT_EQ(area_scene.stats().shadow_caster_record_count, 1u);

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->root_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{10.0f, 0.0f, 0.0f});
    instance->current_bounds = nw::render::Bounds{
        .min = {10.0f, 0.0f, 0.0f},
        .max = {12.0f, 3.0f, 4.0f},
    };
    instance->shadow.bounds = instance->current_bounds;
    instance->shadow.casts_shadow = true;
    instance->shadow.caster_count = 1u;
    area_scene.refresh_runtime_records(scene);

    ASSERT_EQ(area_scene.bounds().size(), 1u);
    EXPECT_NEAR(area_scene.bounds()[record].min.x, 10.0f, 1.0e-5f);
    ASSERT_EQ(area_scene.root_transforms().size(), 1u);
    EXPECT_NEAR(area_scene.root_transforms()[record][3].x, 10.0f, 1.0e-5f);

    viewer::AreaRenderFrame frame;
    const uint8_t visible_chunks[] = {0u, 1u};
    viewer::AreaRenderCullContext cull{};
    cull.enabled = true;
    cull.chunk_visibility_enabled = true;
    cull.visible_chunk_mask = std::span<const uint8_t>{visible_chunks};
    cull.view_projection = glm::ortho(-100.0f, 100.0f, -100.0f, 100.0f, -100.0f, 100.0f);
    prepare_area_frame(area_scene, frame, cull);

    EXPECT_TRUE(frame.record_visible(record));
    EXPECT_EQ(frame.stats().visible_dynamic_record_count, 1u);
    ASSERT_TRUE(frame.has_visible_bounds());
    EXPECT_NEAR(frame.visible_bounds().min.x, 10.0f, 1.0e-5f);
    ASSERT_TRUE(frame.has_shadow_caster_bounds());
    EXPECT_NEAR(frame.shadow_caster_bounds().max.x, 12.0f, 1.0e-5f);
}

TEST(RenderAreaVisibility, VisibleDynamicRenderModelHandlesExcludeCachedStaticRecords)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 1;

    add_static_area_mesh_model(scene, nw::render::MaterialMode::opaque, 0u);
    scene.add(make_shadow_render_model());
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::creature,
        .tile_x = 0,
        .tile_y = 0,
    };
    scene.add(make_shadow_render_model());
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::creature,
        .tile_x = 1,
        .tile_y = 0,
    };

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);
    const uint32_t tile_record = area_scene.record_index_for_render_model(0u);
    const uint32_t visible_render_model_record = area_scene.record_index_for_render_model(1u);
    const uint32_t hidden_render_model_record = area_scene.record_index_for_render_model(2u);
    ASSERT_NE(tile_record, viewer::kInvalidAreaRenderRecordIndex);
    ASSERT_NE(visible_render_model_record, viewer::kInvalidAreaRenderRecordIndex);
    ASSERT_NE(hidden_render_model_record, viewer::kInvalidAreaRenderRecordIndex);

    viewer::AreaRenderFrame frame;
    const uint8_t visible_chunks[] = {1u, 0u};
    viewer::AreaRenderCullContext cull{};
    cull.enabled = true;
    cull.chunk_visibility_enabled = true;
    cull.visible_chunk_mask = std::span<const uint8_t>{visible_chunks};
    cull.view_projection = glm::ortho(-100.0f, 100.0f, -100.0f, 100.0f, -100.0f, 100.0f);
    prepare_area_frame(area_scene, frame, cull);

    ASSERT_TRUE(frame.record_visible(tile_record));
    ASSERT_TRUE(frame.record_visible(visible_render_model_record));
    ASSERT_FALSE(frame.record_visible(hidden_render_model_record));

    const auto frame_handles
        = frame.visible_dynamic_render_model_instance_handles();
    ASSERT_EQ(frame_handles.size(), 1u);
    EXPECT_TRUE(frame_handles[0]
        == scene.static_model_instance_handles[1]);
}

TEST(RenderAreaVisibility, AreaStaticRecordsExposeCommonPreparedDraws)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 1;
    scene.area_height = 1;

    auto model = make_area_mesh_model(nw::render::MaterialMode::cutout);
    model->materials.front().material_uses_fallback = true;
    scene.add(std::move(model));
    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->root_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{5.0f, 6.0f, 0.0f});
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .tile_x = 0,
        .tile_y = 0,
        .static_candidate = true,
    };

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);

    ASSERT_EQ(area_scene.stats().static_record_count, 1u);
    const auto common_draws = area_scene.prepared_model_draws_for_record(0u);
    const auto surfaces = area_scene.prepared_model_surface_draws_for_record(0u);
    ASSERT_EQ(common_draws.size(), 1u);
    ASSERT_EQ(surfaces.size(), 1u);

    const auto& draw = common_draws[0];
    EXPECT_TRUE(draw.instance == scene.static_model_instance_handles[0]);
    EXPECT_EQ(draw.instance_source_index, 0u);
    EXPECT_EQ(draw.source_draw_index, 0u);
    EXPECT_EQ(draw.material_mode, nw::render::MaterialMode::cutout);
    EXPECT_TRUE(draw.material_uses_fallback);
    EXPECT_EQ(draw.material_payload, nw::render::PreparedModelMaterialPayloadKind::fallback);
    EXPECT_FALSE(draw.skinned);
    EXPECT_NEAR(draw.world[3].x, 5.0f, 1.0e-5f);
    EXPECT_NEAR(draw.world[3].y, 6.0f, 1.0e-5f);
    const auto& surface = surfaces[0];
    EXPECT_EQ(surface.handle_index, 0u);
    EXPECT_EQ(surface.draw_index, 0u);
    EXPECT_EQ(surface.source_draw_index, draw.source_draw_index);
    EXPECT_EQ(surface.material_mode, draw.material_mode);
    EXPECT_TRUE(surface.material_uses_fallback);
    EXPECT_EQ(surface.material_payload, draw.material_payload);
    EXPECT_EQ(area_scene.prepared_model_surface_draws().stats.render_model_draw_count, 1u);
    EXPECT_TRUE(area_scene.prepared_model_draws_for_record(1u).empty());
    EXPECT_TRUE(area_scene.prepared_model_surface_draws_for_record(1u).empty());
    const auto& list = area_scene.prepared_model_draw_list();
    ASSERT_EQ(list.instance_offsets.size(), 2u);
    EXPECT_EQ(list.stats.handle_count, 1u);
    EXPECT_EQ(list.stats.render_model_instance_count, 1u);
    EXPECT_EQ(list.stats.render_model_draw_count, 1u);
    EXPECT_EQ(list.stats.material_fallback_draw_count, 1u);
    EXPECT_EQ(list.stats.render_model_material_fallback_draw_count, 1u);
    const auto& materials = area_scene.prepared_surface_materials();
    EXPECT_EQ(materials.cutout_count, 1u);
    EXPECT_EQ(materials.total(), 1u);
    const auto& bindings
        = area_scene.prepared_surface_material_bindings();
    EXPECT_EQ(bindings.surface_count, 1u);
    EXPECT_EQ(bindings.bound_surface_count, 1u);
    EXPECT_EQ(bindings.material_fallback_count, 1u);

    const auto& ranges = area_scene.prepared_model_draw_ranges();
    ASSERT_EQ(ranges.ranges.size(), 1u);
    EXPECT_EQ(ranges.stats.handle_count, 1u);
    EXPECT_EQ(ranges.stats.render_model_range_count, 1u);
    const auto range_draws = nw::render::prepared_model_draws_for_range(list, ranges.ranges[0]);
    ASSERT_EQ(range_draws.size(), 1u);
    EXPECT_EQ(range_draws[0].source_draw_index, draw.source_draw_index);
}

TEST(RenderAreaVisibility, OnlyFullySubmergedTileDetailsBlendBeforeWater)
{
    namespace viewer = nw::render::viewer;
    using nw::render::MaterialMode;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 1;
    add_static_transparent_area_mesh_model(scene, 0u);
    auto basin = make_area_mesh_model(MaterialMode::water);
    basin->materials.push_back(nw::render::Material{.alpha_mode = MaterialMode::transparent});
    basin->primitives[0].bounds = {{0, 0, 1}, {2, 2, 1}};
    for (const auto& bounds : {
             nw::render::Bounds{{0, 0, 2}, {1, 1, 2}},         // above
             nw::render::Bounds{{0, 0, 0.71f}, {1, 1, 0.71f}}, // basin floor
             nw::render::Bounds{{0, 0, 0}, {1, 1, 1}},         // touching
             nw::render::Bounds{{0, 0, 0}, {1, 1, 2}},         // crossing
             nw::render::Bounds{{0, 2, 0}, {1, 3, 0}},         // outside the pool
         }) {
        auto detail = basin->primitives.front();
        detail.material = 1;
        detail.bounds = bounds;
        basin->primitives.push_back(detail);
    }
    // Imported tile bounds already include the decal's mesh offset.
    auto& decal = basin->primitives[2];
    decal.transform = glm::translate(glm::mat4{1.0f}, glm::vec3{0.5f, 0.5f, 0.71f});
    decal.inverse_mesh_transform = glm::inverse(decal.transform);
    scene.add(std::move(basin));
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile, .tile_x = 1, .tile_y = 0, .static_candidate = true};

    viewer::AreaRenderScene area;
    area.rebuild(scene);
    const auto all = area.transparent_prepared_surface_indices();
    const auto before = area.submerged_surface_indices();
    const auto after = area.remaining_transparent_surface_indices();
    ASSERT_EQ(all.size(), 6u);
    ASSERT_EQ(before.size(), 1u);
    ASSERT_EQ(after.size(), 5u);
    const auto& floor = area.prepared_model_surface_draws().draws[before.front()];
    EXPECT_EQ(floor.instance_source_index, 1u);
    EXPECT_EQ(floor.source_draw_index, 2u);
    std::vector<uint32_t> expected(all.begin(), all.end());
    std::erase(expected, before.front());
    EXPECT_EQ(expected, std::vector<uint32_t>(after.begin(), after.end()));

    scene.static_models[1]->primitives[0].bounds = {{0, 0, 0}, {2, 2, 0}};
    area.rebuild(scene);
    EXPECT_TRUE(area.submerged_surface_indices().empty());
    EXPECT_TRUE(area.remaining_transparent_surface_indices().empty());
    EXPECT_EQ(area.transparent_prepared_surface_indices().size(), 6u);
}

TEST(RenderAreaVisibility, CachedAreaVisibleSurfaceIndicesUseScenePassOrder)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 4;
    scene.area_height = 1;

    add_static_transparent_area_mesh_model(scene, 0u);
    add_static_area_mesh_model(scene, nw::render::MaterialMode::water, 1u);
    add_static_area_mesh_model(scene, nw::render::MaterialMode::cutout, 2u);
    add_static_area_mesh_model(scene, nw::render::MaterialMode::opaque, 3u);

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);
    expect_prepared_surface_stream_maps_to_draws(area_scene);

    viewer::AreaRenderFrame frame;
    viewer::AreaRenderCullContext cull{};
    prepare_area_frame(area_scene, frame, cull);

    ASSERT_TRUE(frame.uses_cached_draw_lists());
    const auto& surfaces = area_scene.prepared_model_surface_draws().draws;
    const auto scene_indices = area_scene.prepared_surface_indices();
    const auto visible_indices = frame.visible_prepared_surface_indices();
    ASSERT_EQ(scene_indices.size(), 4u);
    ASSERT_EQ(visible_indices.size(), 4u);
    EXPECT_EQ(visible_indices.data(), scene_indices.data());
    for (const uint32_t surface_index : visible_indices) {
        ASSERT_LT(surface_index, surfaces.size());
    }
    EXPECT_EQ(surfaces[visible_indices[0]].material_mode, nw::render::MaterialMode::opaque);
    EXPECT_EQ(surfaces[visible_indices[1]].material_mode, nw::render::MaterialMode::cutout);
    EXPECT_EQ(surfaces[visible_indices[2]].material_mode, nw::render::MaterialMode::water);
    EXPECT_EQ(surfaces[visible_indices[3]].material_mode, nw::render::MaterialMode::transparent);

    const auto opaque_cutout = frame.visible_opaque_cutout_prepared_surface_indices();
    ASSERT_EQ(opaque_cutout.size(), 2u);
    EXPECT_EQ(surfaces[opaque_cutout[0]].material_mode, nw::render::MaterialMode::opaque);
    EXPECT_EQ(surfaces[opaque_cutout[1]].material_mode, nw::render::MaterialMode::cutout);
    const auto water = frame.visible_water_prepared_surface_indices();
    ASSERT_EQ(water.size(), 1u);
    EXPECT_EQ(surfaces[water[0]].material_mode, nw::render::MaterialMode::water);
    const auto transparent = frame.visible_transparent_prepared_surface_indices();
    ASSERT_EQ(transparent.size(), 1u);
    EXPECT_EQ(surfaces[transparent[0]].material_mode, nw::render::MaterialMode::transparent);
}

TEST(RenderAreaVisibility, FilteredAreaVisibleSurfaceIndicesUseCommonPassOrder)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 5;
    scene.area_height = 1;

    add_static_area_mesh_model(scene, nw::render::MaterialMode::water, 0u);
    add_static_transparent_area_mesh_model(scene, 1u);
    add_static_area_mesh_model(scene, nw::render::MaterialMode::cutout, 2u);
    add_static_area_mesh_model(scene, nw::render::MaterialMode::opaque, 3u);
    add_static_area_mesh_model(scene, nw::render::MaterialMode::opaque, 4u, false);

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);
    expect_prepared_surface_stream_maps_to_draws(area_scene);

    viewer::AreaRenderFrame frame;
    viewer::AreaRenderCullContext cull{};
    prepare_area_frame(area_scene, frame, cull);

    ASSERT_FALSE(frame.uses_cached_draw_lists());
    EXPECT_EQ(frame.stats().visible_prepared_surface_count, 4u);
    const auto& surfaces = area_scene.prepared_model_surface_draws().draws;
    const auto visible_indices = frame.visible_prepared_surface_indices();
    ASSERT_EQ(visible_indices.size(), 4u);
    for (const uint32_t surface_index : visible_indices) {
        ASSERT_LT(surface_index, surfaces.size());
    }
    EXPECT_EQ(surfaces[visible_indices[0]].material_mode, nw::render::MaterialMode::opaque);
    EXPECT_EQ(surfaces[visible_indices[1]].material_mode, nw::render::MaterialMode::cutout);
    EXPECT_EQ(surfaces[visible_indices[2]].material_mode, nw::render::MaterialMode::water);
    EXPECT_EQ(surfaces[visible_indices[3]].material_mode, nw::render::MaterialMode::transparent);

    EXPECT_EQ(frame.visible_opaque_cutout_prepared_surface_indices().size(), 2u);
    EXPECT_EQ(frame.visible_water_prepared_surface_indices().size(), 1u);
    EXPECT_EQ(frame.visible_transparent_prepared_surface_indices().size(), 1u);
}

TEST(RenderAreaVisibility, NonCachedAreaVisibleMaterialListsUseCommonRecords)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 1;

    scene.add(make_area_mesh_model(nw::render::MaterialMode::cutout));
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .tile_x = 0,
        .tile_y = 0,
        .static_candidate = true,
    };

    auto disabled = make_area_mesh_model(nw::render::MaterialMode::opaque);
    scene.add(std::move(disabled));
    auto* disabled_instance = scene.static_model_instance(1u);
    ASSERT_NE(disabled_instance, nullptr);
    disabled_instance->visible = false;
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .tile_x = 1,
        .tile_y = 0,
        .static_candidate = true,
    };

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);

    viewer::AreaRenderFrame frame;
    viewer::AreaRenderCullContext cull{};
    prepare_area_frame(area_scene, frame, cull);

    ASSERT_FALSE(frame.uses_cached_draw_lists());
    EXPECT_EQ(frame.stats().visible_prepared_surface_count, 1u);
    const auto cutout_surface_indices = frame.visible_cutout_prepared_surface_indices();
    ASSERT_EQ(cutout_surface_indices.size(), 1u);
    const auto& surfaces = area_scene.prepared_model_surface_draws().draws;
    ASSERT_LT(cutout_surface_indices[0], surfaces.size());
    EXPECT_EQ(surfaces[cutout_surface_indices[0]].source_draw_index, 0u);
    EXPECT_TRUE(frame.visible_opaque_prepared_surface_indices().empty());
}

TEST(RenderAreaVisibility, AreaPreparedSurfacesUseCommonShadowSummary)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 1;

    scene.add(make_area_mesh_model(nw::render::MaterialMode::opaque));
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .tile_x = 0,
        .tile_y = 0,
        .static_candidate = true,
    };

    auto caster = make_area_mesh_model(nw::render::MaterialMode::opaque);
    caster->primitives.front().casts_shadow = true;
    caster->shadow = nw::render::summarize_render_model_shadows(*caster);
    scene.add(std::move(caster));
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .tile_x = 1,
        .tile_y = 0,
        .static_candidate = true,
    };

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);

    const auto first_draws = area_scene.prepared_model_draws_for_record(0u);
    const auto first_surfaces = area_scene.prepared_model_surface_draws_for_record(0u);
    ASSERT_EQ(first_draws.size(), 1u);
    ASSERT_EQ(first_surfaces.size(), 1u);
    EXPECT_FALSE(first_draws[0].instance_casts_shadow);
    EXPECT_FALSE(first_surfaces[0].casts_shadow);

    const auto second_draws = area_scene.prepared_model_draws_for_record(1u);
    const auto second_surfaces = area_scene.prepared_model_surface_draws_for_record(1u);
    ASSERT_EQ(second_draws.size(), 1u);
    ASSERT_EQ(second_surfaces.size(), 1u);
    EXPECT_TRUE(second_draws[0].instance_casts_shadow);
    EXPECT_TRUE(second_surfaces[0].casts_shadow);
    EXPECT_EQ(area_scene.prepared_model_surface_draws().stats.shadow_caster_draw_count, 1u);
    ASSERT_EQ(area_scene.prepared_shadow_ranges().size(), 2u);
    EXPECT_EQ(area_scene.prepared_shadow_ranges()[0], 0u);
    EXPECT_EQ(area_scene.prepared_shadow_ranges()[1], 1u);
    EXPECT_EQ(area_scene.prepared_shadow_range_stats().shadow_range_count, 1u);
    EXPECT_EQ(area_scene.prepared_shadow_range_stats().shadow_surface_count, 1u);
    EXPECT_TRUE(area_scene.prepared_shadow_range_stats().valid());

    scene.static_model_instance(1u)->visible = false;
    area_scene.rebuild(scene);
    ASSERT_EQ(area_scene.prepared_shadow_ranges().size(), 1u);
    EXPECT_EQ(area_scene.prepared_shadow_ranges()[0], 0u);
    EXPECT_EQ(area_scene.prepared_shadow_range_stats().shadow_range_count, 0u);

    area_scene.clear();
    EXPECT_TRUE(area_scene.prepared_shadow_ranges().empty());
    EXPECT_EQ(area_scene.prepared_shadow_range_stats().range_count, 0u);
    EXPECT_EQ(area_scene.prepared_shadow_range_stats().surface_count, 0u);

    scene.static_model_instance(1u)->visible = true;
    area_scene.rebuild(scene);
    EXPECT_EQ(area_scene.prepared_shadow_range_stats().shadow_range_count, 1u);
}

TEST(RenderAreaVisibility, AreaDynamicRecordsHaveEmptyCommonPreparedDrawSpans)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 1;
    scene.area_height = 1;

    auto model = make_area_mesh_model();
    scene.add(std::move(model));
    auto* instance = scene.static_model_instance(0u);
    ASSERT_NE(instance, nullptr);
    instance->scene_animation_enabled = true;
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::creature,
        .static_candidate = true,
    };

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);

    ASSERT_EQ(area_scene.stats().dynamic_record_count, 1u);
    EXPECT_TRUE(area_scene.prepared_model_draws_for_record(0u).empty());
    EXPECT_EQ(area_scene.prepared_model_draw_list().stats.handle_count, 1u);
}

TEST(RenderAreaVisibility, NonCachedAreaVisibleMaterialListsDropStaleCommonRecords)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 1;

    scene.add(make_area_mesh_model(nw::render::MaterialMode::cutout));
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .tile_x = 0,
        .tile_y = 0,
        .static_candidate = true,
    };
    ASSERT_EQ(scene.static_model_instance_handles.size(), 1u);
    scene.model_instances.destroy(scene.static_model_instance_handles[0]);

    auto disabled = make_area_mesh_model(nw::render::MaterialMode::opaque);
    scene.add(std::move(disabled));
    auto* disabled_instance = scene.static_model_instance(1u);
    ASSERT_NE(disabled_instance, nullptr);
    disabled_instance->visible = false;
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .tile_x = 1,
        .tile_y = 0,
        .static_candidate = true,
    };

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);

    ASSERT_TRUE(area_scene.prepared_model_draws_for_record(0u).empty());

    viewer::AreaRenderFrame frame;
    viewer::AreaRenderCullContext cull{};
    prepare_area_frame(area_scene, frame, cull);

    ASSERT_FALSE(frame.uses_cached_draw_lists());
    EXPECT_EQ(frame.stats().visible_prepared_surface_count, 0u);
    EXPECT_TRUE(frame.visible_cutout_prepared_surface_indices().empty());
    EXPECT_TRUE(frame.visible_opaque_prepared_surface_indices().empty());
}

TEST(RenderAreaVisibility, AreaCommonPreparedDrawsDropStaleHandles)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 1;
    scene.area_height = 1;

    scene.add(make_area_mesh_model());
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .static_candidate = true,
    };
    ASSERT_EQ(scene.static_model_instance_handles.size(), 1u);
    scene.model_instances.destroy(scene.static_model_instance_handles[0]);

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);

    ASSERT_EQ(area_scene.stats().static_record_count, 0u);
    ASSERT_EQ(area_scene.stats().dynamic_record_count, 1u);
    EXPECT_TRUE(area_scene.prepared_model_draws_for_record(0u).empty());
    EXPECT_TRUE(area_scene.opaque_prepared_surface_indices().empty());
    EXPECT_EQ(area_scene.prepared_model_draw_list().stats.stale_handle_count, 1u);
    EXPECT_TRUE(area_scene.prepared_model_draw_ranges().ranges.empty());
    EXPECT_EQ(area_scene.prepared_model_draw_ranges().stats.empty_range_count, 1u);
}

TEST(RenderAreaVisibility, StaleCommonInstanceHandleDropsAreaRecord)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 1;
    scene.area_height = 1;

    auto model = make_shadow_render_model();
    model->bounds = nw::render::Bounds{.min = {0.0f, 0.0f, 0.0f}, .max = {1.0f, 1.0f, 1.0f}};
    model->primitives.front().bounds = model->bounds;
    scene.add(std::move(model));

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);
    ASSERT_EQ(area_scene.model_instance_handles().size(), 1u);

    scene.model_instances.destroy(scene.static_model_instance_handles[0]);
    area_scene.refresh_runtime_records(scene);

    viewer::AreaRenderFrame frame;
    viewer::AreaRenderCullContext cull{};
    prepare_area_frame(area_scene, frame, cull);

    EXPECT_FALSE(frame.record_visible(0u));
    EXPECT_EQ(frame.stats().visible_record_count, 0u);
    EXPECT_FALSE(frame.has_shadow_caster_bounds());
}

TEST(RenderAreaVisibility, ParticleOwnerRecordCullingIsOptIn)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    add_grid_area_tiles(scene, 5, 5);

    const size_t far_model_index = chunk_index(5u, 4u, 4u);
    auto& particle_system = scene.particles.emplace_back(std::make_shared<const viewer::SceneParticleDefinition>());
    particle_system.owner_model_index = static_cast<uint32_t>(far_model_index);
    particle_system.owner_instance_handle = scene.static_model_instance_handles[far_model_index];

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);

    std::vector<uint8_t> mask;
    viewer::rebuild_area_visibility_mask(
        area_scene,
        viewer::AreaVisibilityMaskOptions{
            .camera_position = {25.0f, 25.0f, 1.0f},
            .camera_target = {35.0f, 25.0f, 1.0f},
            .radius_tiles = 1,
            .mode = viewer::AreaVisibilityMaskMode::radius,
        },
        mask);

    viewer::AreaRenderFrame frame;
    viewer::AreaRenderCullContext cull{};
    cull.enabled = true;
    cull.chunk_visibility_enabled = true;
    cull.visible_chunk_mask = mask;
    cull.view_projection = glm::ortho(-100.0f, 100.0f, -100.0f, 100.0f, -100.0f, 100.0f);
    prepare_area_frame(area_scene, frame, cull);

    EXPECT_TRUE(viewer::particle_system_visible_for_render_filter(
        particle_system,
        viewer::ParticleRenderFilter{
            .area_scene = &area_scene,
            .area_frame = &frame,
        }));
    EXPECT_FALSE(viewer::particle_system_visible_for_render_filter(
        particle_system,
        viewer::ParticleRenderFilter{
            .area_scene = &area_scene,
            .area_frame = &frame,
            .cull_by_owner_area_record = true,
        }));
}

TEST(RenderAreaVisibility, RenderModelParticleOwnerUsesRenderModelAreaRecord)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 1;

    add_static_area_mesh_model(scene, nw::render::MaterialMode::opaque, 0u);
    scene.add(make_shadow_render_model());
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::creature,
        .tile_x = 1,
        .tile_y = 0,
    };

    auto& particle_system = scene.particles.emplace_back(std::make_shared<const viewer::SceneParticleDefinition>());
    particle_system.owner_model_index = 1u;
    particle_system.owner_instance_handle = scene.static_model_instance_handles[1];

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);
    const uint32_t tile_record = area_scene.record_index_for_render_model(0u);
    const uint32_t render_model_record = area_scene.record_index_for_render_model(1u);
    ASSERT_NE(tile_record, viewer::kInvalidAreaRenderRecordIndex);
    ASSERT_NE(render_model_record, viewer::kInvalidAreaRenderRecordIndex);

    viewer::AreaRenderFrame frame;
    const uint8_t visible_chunks[] = {1u, 0u};
    viewer::AreaRenderCullContext cull{};
    cull.enabled = true;
    cull.chunk_visibility_enabled = true;
    cull.visible_chunk_mask = std::span<const uint8_t>{visible_chunks};
    cull.view_projection = glm::ortho(-100.0f, 100.0f, -100.0f, 100.0f, -100.0f, 100.0f);
    prepare_area_frame(area_scene, frame, cull);

    ASSERT_TRUE(frame.record_visible(tile_record));
    ASSERT_FALSE(frame.record_visible(render_model_record));
    EXPECT_FALSE(viewer::particle_system_visible_for_render_filter(
        particle_system,
        viewer::ParticleRenderFilter{
            .area_scene = &area_scene,
            .area_frame = &frame,
            .cull_by_owner_area_record = true,
        }));
}

TEST(RenderAreaVisibility, ViewConeMaskDropsFarChunksBehindCamera)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    add_grid_area_tiles(scene, 5, 5);

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);

    std::vector<uint8_t> mask;
    const size_t visible = viewer::rebuild_area_visibility_mask(
        area_scene,
        viewer::AreaVisibilityMaskOptions{
            .camera_position = {25.0f, 25.0f, 1.0f},
            .camera_target = {35.0f, 25.0f, 1.0f},
            .radius_tiles = 2,
            .half_angle_degrees = 45.0f,
            .mode = viewer::AreaVisibilityMaskMode::view_cone,
        },
        mask);

    ASSERT_EQ(mask.size(), 25u);
    EXPECT_GT(visible, 9u);
    EXPECT_LT(visible, 25u);
    EXPECT_EQ(mask[chunk_index(5u, 4u, 2u)], 1u);
    EXPECT_EQ(mask[chunk_index(5u, 1u, 2u)], 1u);
    EXPECT_EQ(mask[chunk_index(5u, 0u, 2u)], 0u);
}

TEST(RenderAreaVisibility, SortedStaticSurfaceListHeuristicAvoidsMostlyOccludedScenes)
{
    namespace viewer = nw::render::viewer;

    EXPECT_FALSE(viewer::should_use_sorted_area_static_surface_lists(0u, 0u));
    EXPECT_FALSE(viewer::should_use_sorted_area_static_surface_lists(4095u, 4095u));
    EXPECT_FALSE(viewer::should_use_sorted_area_static_surface_lists(4096u, 20000u));
    EXPECT_TRUE(viewer::should_use_sorted_area_static_surface_lists(5000u, 10000u));
    EXPECT_TRUE(viewer::should_use_sorted_area_static_surface_lists(6000u, 10000u));
    EXPECT_TRUE(viewer::should_use_sorted_area_static_surface_lists(4096u, 4096u));
}

TEST(RenderAreaVisibility, TilePreviewSuppressionRetainsLargeCachedSurfaceStream)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.area_width = 2;
    scene.area_height = 1;

    auto common = make_area_mesh_model();
    common->primitives.resize(4096u, common->primitives.front());
    scene.add(std::move(common));
    scene.static_area_model_info.back() = viewer::AreaRenderSourceInfo{
        .kind = nw::ObjectType::tile,
        .tile_x = 0,
        .tile_y = 0,
        .static_candidate = true,
    };
    add_static_area_mesh_model(
        scene, nw::render::MaterialMode::opaque, 1u);

    viewer::AreaRenderScene area_scene;
    area_scene.rebuild(scene);
    ASSERT_EQ(
        area_scene.prepared_model_surface_draws().draws.size(), 4097u);
    const std::array<uint32_t, 1> suppressed_models{1u};
    ASSERT_TRUE(area_scene.set_tile_preview_suppressed_models(
        suppressed_models));
    ASSERT_TRUE(scene.static_model_instance(1u)->visible);

    viewer::AreaRenderFrame frame;
    prepare_area_frame(area_scene, frame, {});
    EXPECT_TRUE(frame.uses_cached_draw_lists());
    EXPECT_TRUE(frame.filters_cached_draw_records());
    EXPECT_EQ(frame.stats().visible_prepared_surface_count, 4096u);
    EXPECT_EQ(frame.visible_prepared_surface_indices().size(), 4097u);
    EXPECT_FALSE(frame.record_visible(
        area_scene.record_index_for_render_model(1u)));

    ASSERT_TRUE(area_scene.set_tile_preview_suppressed_models({}));
    prepare_area_frame(area_scene, frame, {});
    EXPECT_TRUE(frame.uses_cached_draw_lists());
    EXPECT_FALSE(frame.filters_cached_draw_records());
    EXPECT_EQ(frame.stats().visible_prepared_surface_count, 4097u);
}

TEST(RenderViewerTileLight, ParsesSlotSuffixes)
{
    namespace viewer = nw::render::viewer;

    const auto ml1 = viewer::parse_tile_light_slot("t01ml1");
    EXPECT_TRUE(ml1.valid);
    EXPECT_TRUE(ml1.is_main);
    EXPECT_FALSE(ml1.second);

    const auto ml2 = viewer::parse_tile_light_slot("TileMainLight_ml2");
    EXPECT_TRUE(ml2.valid);
    EXPECT_TRUE(ml2.is_main);
    EXPECT_TRUE(ml2.second);

    const auto sl1 = viewer::parse_tile_light_slot("sl1");
    EXPECT_TRUE(sl1.valid);
    EXPECT_FALSE(sl1.is_main);
    EXPECT_FALSE(sl1.second);

    const auto sl2 = viewer::parse_tile_light_slot("t01sl2");
    EXPECT_TRUE(sl2.valid);
    EXPECT_FALSE(sl2.is_main);
    EXPECT_TRUE(sl2.second);

    EXPECT_FALSE(viewer::parse_tile_light_slot("t01ml3").valid);
    EXPECT_FALSE(viewer::parse_tile_light_slot("t01xx1").valid);
    EXPECT_FALSE(viewer::parse_tile_light_slot("").valid);
    EXPECT_FALSE(viewer::parse_tile_light_slot("ml").valid);
}

TEST(RenderViewerTileLight, SelectsSlotColorIndex)
{
    namespace viewer = nw::render::viewer;

    const viewer::SceneTileLightSlots slots{
        .main1 = 3,
        .main2 = 4,
        .source1 = 5,
        .source2 = 6,
    };

    EXPECT_EQ(viewer::tile_slot_color_index(slots, viewer::TileLightSlot{true, true, false}), 3u);
    EXPECT_EQ(viewer::tile_slot_color_index(slots, viewer::TileLightSlot{true, true, true}), 4u);
    EXPECT_EQ(viewer::tile_slot_color_index(slots, viewer::TileLightSlot{true, false, false}), 5u);
    EXPECT_EQ(viewer::tile_slot_color_index(slots, viewer::TileLightSlot{true, false, true}), 6u);
}

TEST(RenderViewerTileLight, LooksUpTileColor)
{
    namespace viewer = nw::render::viewer;

    // Row 3: (0.49, 0.29, 0.07).
    const glm::vec3 row3 = viewer::tile_color_from_index(3);
    EXPECT_NEAR(row3.r, 0.49f, 1.0e-5f);
    EXPECT_NEAR(row3.g, 0.29f, 1.0e-5f);
    EXPECT_NEAR(row3.b, 0.07f, 1.0e-5f);

    // Row 2: (0.43, 0.06, 0.06).
    const glm::vec3 row2 = viewer::tile_color_from_index(2);
    EXPECT_NEAR(row2.r, 0.43f, 1.0e-5f);
    EXPECT_NEAR(row2.g, 0.06f, 1.0e-5f);
    EXPECT_NEAR(row2.b, 0.06f, 1.0e-5f);

    // Out-of-range indices clamp to the last row (15: white).
    const glm::vec3 clamped = viewer::tile_color_from_index(200);
    EXPECT_NEAR(clamped.r, 1.0f, 1.0e-5f);
    EXPECT_NEAR(clamped.g, 1.0f, 1.0e-5f);
    EXPECT_NEAR(clamped.b, 1.0f, 1.0e-5f);
}

TEST(RenderViewerTileLight, ResolvesNwnMainAndSourcePalettes)
{
    namespace viewer = nw::render::viewer;

    EXPECT_EQ(viewer::tile_main_light_color(0), glm::vec3(0.0f));
    EXPECT_EQ(viewer::tile_main_light_color(3), glm::vec3(1.0f));
    EXPECT_EQ(viewer::tile_main_light_color(32), glm::vec3(0.0f));
    EXPECT_EQ(viewer::tile_source_light_color(0), glm::vec3(0.0f));
    EXPECT_EQ(viewer::tile_source_light_color(1),
        viewer::tile_main_light_color(2));
    EXPECT_EQ(viewer::tile_source_light_color(6),
        viewer::tile_main_light_color(12));
    EXPECT_EQ(viewer::tile_source_light_color(15),
        viewer::tile_main_light_color(30));
    EXPECT_EQ(viewer::tile_source_light_color(16), glm::vec3(0.0f));
}

TEST(RenderViewerTileLight, ResolvesModelLightNodeSlotColor)
{
    namespace viewer = nw::render::viewer;

    const viewer::SceneTileLightSlots slots{
        .main1 = 3,
        .main2 = 4,
        .source1 = 5,
        .source2 = 6,
    };

    // The suffix is authoritative: ml1 reads main1.
    nw::model::LightNode main_light{"t01ml1"};
    main_light.flareradius = 5.0f;
    const glm::vec3 main_color = viewer::tile_slot_color_for_model_light(main_light, slots);
    EXPECT_EQ(main_color, viewer::tile_main_light_color(slots.main1));

    // ml2 reads main2 even when its authored radius is small.
    nw::model::LightNode second_main_light{"t01ml2"};
    second_main_light.flareradius = 5.0f;
    const glm::vec3 second_main_color
        = viewer::tile_slot_color_for_model_light(second_main_light, slots);
    EXPECT_EQ(second_main_color,
        viewer::tile_main_light_color(slots.main2));

    // Explicit sl node -> source slot regardless of radius.
    nw::model::LightNode explicit_source_light{"t01sl1"};
    explicit_source_light.flareradius = 14.0f;
    const glm::vec3 explicit_source_color = viewer::tile_slot_color_for_model_light(explicit_source_light, slots);
    EXPECT_EQ(explicit_source_color,
        viewer::tile_source_light_color(slots.source1));

    nw::model::LightNode unknown_light{"random_node"};
    const glm::vec3 unknown = viewer::tile_slot_color_for_model_light(unknown_light, slots);
    EXPECT_NEAR(unknown.r, 0.0f, 1.0e-5f);
    EXPECT_NEAR(unknown.g, 0.0f, 1.0e-5f);
    EXPECT_NEAR(unknown.b, 0.0f, 1.0e-5f);
}
