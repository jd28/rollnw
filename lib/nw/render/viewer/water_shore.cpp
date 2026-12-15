#include "water_shore.hpp"

#include "preview_scene.hpp"

#include <nw/log.hpp>

#include <algorithm>
#include <cmath>
#include <optional>

namespace nw::render::viewer {
namespace {

// Horizontal water bounds are in model space, after the authored node
// transform. Tile instances add yaw and translation. Select the most common
// level by covered area so a fountain cannot move the shore of a lake.
std::optional<float> main_water_level(const PreviewScene& scene)
{
    const auto instances = scene.area_render_scene->surface_instances();
    std::vector<glm::vec2> levels;
    for (const auto i : scene.area_tile_model_indices) {
        if (i >= instances.size() || i >= scene.static_models.size() || !scene.static_models[i]) { continue; }
        const auto& model = *scene.static_models[i];
        for (const auto& primitive : model.primitives) {
            if (primitive.material >= model.materials.size()
                || model.materials[primitive.material].alpha_mode != MaterialMode::water) { continue; }
            const auto size = primitive.bounds.max - primitive.bounds.min;
            const float area = size.x * size.y;
            const float z = primitive.bounds.center().z + instances[i].root[3].z;
            if (size.z <= 0.08f && std::isfinite(z) && std::isfinite(area) && area > 0) {
                levels.emplace_back(z, area);
            }
        }
    }
    if (levels.empty()) { return {}; }
    std::sort(levels.begin(), levels.end(), [](const auto& a, const auto& b) { return a.x < b.x; });
    float best = 0, level = 0;
    for (size_t i = 0; i < levels.size();) {
        const float z = levels[i].x;
        float area = 0;
        do {
            area += levels[i++].y;
        } while (i < levels.size() && levels[i].x - z <= 0.08f);
        if (area > best) {
            level = z;
            best = area;
        }
    }
    return level;
}

// Project solid faces into a single atlas so the distance field crosses
// rotated tile boundaries. Empty cells and the water mesh itself stay wet.
void rasterize_banks(WaterShoreMap& map, std::span<const AreaSurfaceTriangle> triangles,
    const glm::mat4& root, float texels_per_metre, float water_z)
{
    const auto project = [&](glm::vec3 vertex) {
        const auto p = root * glm::vec4(vertex, 1.0f);
        return glm::vec3{glm::vec2(p) * texels_per_metre - 0.5f, p.z - water_z};
    };
    const glm::vec2 extent{map.width, map.height};
    for (const auto& triangle : triangles) {
        const auto a = project(triangle.v0), b = project(triangle.v1), c = project(triangle.v2);
        const auto hi = glm::max(a, glm::max(b, c));
        if (hi.z <= 0.05f) { continue; }
        const auto ab = b - a, ac = c - a;
        const float det = ab.x * ac.y - ab.y * ac.x;
        if (!std::isfinite(det) || std::abs(det) < 1.0e-6f) { continue; }
        const auto lo = glm::min(a, glm::min(b, c));
        const glm::ivec2 first{glm::clamp(glm::ceil(glm::vec2(lo)), glm::vec2(0), extent)};
        const glm::ivec2 end{glm::clamp(glm::floor(glm::vec2(hi)) + 1.0f, glm::vec2(0), extent)};
        const glm::vec2 du = glm::vec2(ac.y, -ac.x) / det;
        const glm::vec2 dv = glm::vec2(-ab.y, ab.x) / det;
        for (int y = first.y; y < end.y; ++y) {
            for (int x = first.x; x < end.x; ++x) {
                const auto p = glm::vec2(x, y) - glm::vec2(a);
                const float u = glm::dot(p, du), v = glm::dot(p, dv);
                if (u < -0.0001f || v < -0.0001f || u + v > 1.0001f) { continue; }
                const float height = a.z + u * ab.z + v * ac.z;
                if (!(height > 0.05f)) { continue; }
                auto& pixel = map.texels[static_cast<size_t>(y) * map.width + x];
                pixel.r = 0;
                pixel.g = std::max(pixel.g, static_cast<uint8_t>(std::min(height, 16.0f) * (255.0f / 16.0f) + 0.5f));
            }
        }
    }
}

} // namespace

WaterShoreMap build_water_shore_map(int tiles_x, int tiles_y, float water_z,
    std::span<const AreaSurfaceRange> ranges, std::span<const AreaSurfaceTriangle> triangles,
    std::span<const AreaSurfaceInstance> instances)
{
    if (!std::isfinite(water_z) || tiles_x <= 0 || tiles_y <= 0 || tiles_x > 1024 || tiles_y > 1024
        || triangles.empty() || ranges.empty() || instances.empty()) { return {}; }
    const int tile_size = std::min(64, 1024 / std::max(tiles_x, tiles_y));
    const float density = float(tile_size) * 0.1f;
    const int width = tiles_x * tile_size;
    const int height = tiles_y * tile_size;
    WaterShoreMap map{static_cast<uint32_t>(width), static_cast<uint32_t>(height), {}};
    map.texels.resize(static_cast<size_t>(width * height), {255, 0, 0, 255});
    for (const auto& instance : instances) {
        if (instance.geometry_index >= ranges.size()) { continue; }
        const auto& range = ranges[instance.geometry_index];
        if (range.first_triangle > triangles.size() || range.triangle_count > triangles.size() - range.first_triangle
            || range.fadeable_triangle_count >= range.triangle_count) { continue; }
        rasterize_banks(map, triangles.subspan(range.first_triangle, range.triangle_count - range.fadeable_triangle_count),
            instance.root, density, water_z);
    }
    if (std::none_of(map.texels.begin(), map.texels.end(), [](const auto& pixel) { return pixel.r == 0; })) { return {}; }

    // Two chamfer passes in place. Red saturates at eight metres. Never
    // pull a neighbour from across a row boundary or the far side of the map.
    const int axial = static_cast<int>(std::round(255.0f / (8.0f * density)));
    const int diagonal = static_cast<int>(std::round(1.41421356f * 255.0f / (8.0f * density)));
    for (int step : {1, -1}) {
        for (int y = step > 0 ? 0 : height - 1; y >= 0 && y < height; y += step) {
            for (int x = step > 0 ? 0 : width - 1; x >= 0 && x < width; x += step) {
                const int i = y * width + x;
                auto& pixel = map.texels[i];
                if (!pixel.r) { continue; }
                int distance = pixel.r;
                const bool side = x != (step > 0 ? 0 : width - 1);
                if (side) { distance = std::min(distance, map.texels[i - step].r + axial); }
                if (y != (step > 0 ? 0 : height - 1)) {
                    const int prev = i - step * width;
                    distance = std::min(distance, map.texels[prev].r + axial);
                    if (x > 0) { distance = std::min(distance, map.texels[prev - 1].r + diagonal); }
                    if (x + 1 < width) { distance = std::min(distance, map.texels[prev + 1].r + diagonal); }
                }
                pixel.r = static_cast<uint8_t>(distance);
            }
        }
    }
    return map;
}

WaterShore::~WaterShore()
{
    if (texture.valid()) { nw::gfx::destroy_texture(context, texture); }
}

void refresh_water_shore(PreviewScene& scene, nw::gfx::Context* context)
{
    auto& shore = scene.water_shore;
    if (shore.texture.valid()) {
        // The viewer has already drained frames before replacing tile resources.
        nw::gfx::destroy_texture(shore.context, shore.texture);
        shore.texture = {};
        shore.params = {};
    }
    if (!context || !scene.area_render_scene || !scene.area_render_scene->stats().water_record_count) { return; }
    const auto level = main_water_level(scene);
    if (!level) { return; }
    const auto& records = *scene.area_render_scene;
    const auto map = build_water_shore_map(scene.area_width, scene.area_height, *level,
        records.surface_ranges(), records.surface_triangles(), records.surface_instances());
    if (map.texels.empty()) { return; }

    const auto texture = nw::gfx::create_texture(context, {.width = map.width, .height = map.height, .format = nw::gfx::Fmt::RGBA8});
    if (!texture.valid()) {
        LOG_F(WARNING, "Cannot allocate shore map, using open water");
        return;
    }
    const auto index = nw::gfx::get_bindless_texture_index(context, texture);
    if (!nw::gfx::bindless_texture_index_valid(index)
        || !nw::gfx::upload_texture_rgba8(context, texture, map.texels.data(), map.texels.size() * sizeof(map.texels[0]))) {
        nw::gfx::destroy_texture(context, texture);
        LOG_F(WARNING, "Shore map unavailable, using open water");
        return;
    }
    shore.context = context;
    shore.texture = texture;
    shore.params = {0.1f / float(scene.area_width), 0.1f / float(scene.area_height), *level, float(index)};
}

} // namespace nw::render::viewer
