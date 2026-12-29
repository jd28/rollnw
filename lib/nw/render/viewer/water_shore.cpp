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
            if (size.z <= kWaterLevelTolerance && std::isfinite(z) && std::isfinite(area) && area > 0) {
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
        } while (i < levels.size() && levels[i].x - z <= kWaterLevelTolerance);
        if (area > best) {
            level = z;
            best = area;
        }
    }
    return level;
}

// Slice before XY projection discards vertical walls. A crossing has one
// vertex on one side and two on the other, regardless of face winding.
void rasterize_waterline(WaterShoreMap& map, glm::vec3 a, glm::vec3 b, glm::vec3 c)
{
    if ((a.z > kShoreHeight) == (b.z > kShoreHeight)) {
        std::swap(a, c);
    } else if ((a.z > kShoreHeight) == (c.z > kShoreHeight)) {
        std::swap(a, b);
    }
    const auto intersect = [a](glm::vec3 v) {
        return glm::mix(glm::vec2(a), glm::vec2(v), (kShoreHeight - a.z) / (v.z - a.z));
    };
    auto p = intersect(b), q = intersect(c);
    // Step on the longer axis so a steep or edge-on face leaves no gaps.
    const bool steep = std::abs(q.y - p.y) > std::abs(q.x - p.x);
    if (steep) {
        std::swap(p.x, p.y);
        std::swap(q.x, q.y);
    }
    if (p.x > q.x) { std::swap(p, q); }
    const float width = float(steep ? map.height : map.width);
    const float height = float(steep ? map.width : map.height);
    const int first = int(std::clamp(std::floor(p.x + 0.5f), 0.0f, width));
    const int end = int(std::clamp(std::floor(q.x + 0.5f) + 1.0f, 0.0f, width));
    const float slope = q.x > p.x ? (q.y - p.y) / (q.x - p.x) : 0.0f;
    for (int x = first; x < end; ++x) {
        const float y = p.y + (std::clamp(float(x), p.x, q.x) - p.x) * slope + 0.5f;
        if (!(y >= 0 && y < height)) { continue; }
        const auto index = steep ? x * map.width + uint32_t(y) : uint32_t(y) * map.width + x;
        map.texels[index].r = 0;
    }
}

enum class SurfacePass {
    liquid,
    selection,
    shore,
};

template <SurfacePass pass>
void rasterize_banks(WaterShoreMap& map, std::span<const AreaSurfaceTriangle> triangles,
    const glm::mat4& root, float texels_per_metre, float water_z)
{
    const auto project = [&](glm::vec3 vertex) {
        const auto p = root * glm::vec4(vertex, 1.0f);
        return glm::vec3{glm::vec2(p) * texels_per_metre - 0.5f, p.z - water_z};
    };
    const auto finite = [](glm::vec3 p) {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    };
    const glm::vec2 extent{map.width, map.height};
    for (const auto& triangle : triangles) {
        const auto a = project(triangle.v0), b = project(triangle.v1), c = project(triangle.v2);
        if (!finite(a) || !finite(b) || !finite(c)) { continue; }
        const auto hi = glm::max(a, glm::max(b, c));
        const auto lo = glm::min(a, glm::min(b, c));
        if constexpr (pass == SurfacePass::liquid) {
            if (lo.z < -kWaterLevelTolerance || hi.z > kWaterLevelTolerance) { continue; }
        } else if (hi.z <= kShoreHeight) {
            continue;
        }
        if constexpr (pass == SurfacePass::shore) {
            if (lo.z <= kShoreHeight) { rasterize_waterline(map, a, b, c); }
        }
        const auto ab = b - a, ac = c - a;
        const float det = ab.x * ac.y - ab.y * ac.x;
        if (!std::isfinite(det) || det < 1.0e-6f) { continue; }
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
                auto& pixel = map.texels[static_cast<size_t>(y) * map.width + x];
                if constexpr (pass == SurfacePass::liquid) {
                    pixel.b = 1;
                    continue;
                }
                if (!(height > kShoreHeight)) { continue; }
                if constexpr (pass == SurfacePass::selection) {
                    pixel.r = 0;
                } else {
                    pixel.g = std::max(pixel.g, static_cast<uint8_t>(std::min(height, 16.0f) * (255.0f / 16.0f) + 0.5f));
                }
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
            || range.fadeable_triangle_count >= range.triangle_count
            || range.liquid_triangle_count > range.triangle_count - range.fadeable_triangle_count) { continue; }
        const auto solid = triangles.subspan(range.first_triangle, range.triangle_count - range.fadeable_triangle_count);
        rasterize_banks<SurfacePass::liquid>(map, solid.first(range.liquid_triangle_count), instance.root, density, water_z);
        rasterize_banks<SurfacePass::shore>(map, solid.subspan(range.liquid_triangle_count), instance.root, density, water_z);
    }
    // Over water, only actual intersections seed distance. Dry ground
    // still counts as land and elevated surfaces keep their reflection.
    bool has_bank = false;
    for (auto& pixel : map.texels) {
        if (!pixel.b && pixel.g) { pixel.r = 0; }
        pixel.b = 0;
        has_bank |= pixel.r == 0;
    }
    if (!has_bank) { return {}; }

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

std::vector<uint32_t> connected_liquid_tiles(int tiles_x, int tiles_y,
    glm::vec3 hit, std::span<const AreaSurfaceRange> ranges,
    std::span<const AreaSurfaceTriangle> triangles, std::span<const AreaSurfaceInstance> instances)
{
    if (tiles_x <= 0 || tiles_y <= 0 || tiles_x > 1024 || tiles_y > 1024
        || !std::isfinite(hit.z) || !(hit.x >= 0 && hit.y >= 0 && hit.x < float(tiles_x) * 10 && hit.y < float(tiles_y) * 10)) { return {}; }

    // On click only. Unlike the shore field, gaps in the terrain are dry.
    // A sample needs a horizontal liquid face and no land over it. Restrict
    // the fill to four neighbours so touching corners never join two lakes.
    const int cell = std::min(64, 1024 / std::max(tiles_x, tiles_y));
    const float density = float(cell) * 0.1f;
    const uint32_t width = uint32_t(cell * tiles_x), height = uint32_t(cell * tiles_y);
    WaterShoreMap map{width, height, {}};
    map.texels.resize(size_t(width) * height, {255, 0, 0, 0});
    for (const auto& instance : instances) {
        if (instance.geometry_index >= ranges.size()) { continue; }
        const auto& range = ranges[instance.geometry_index];
        if (range.first_triangle > triangles.size() || range.triangle_count > triangles.size() - range.first_triangle
            || range.fadeable_triangle_count > range.triangle_count
            || range.liquid_triangle_count > range.triangle_count - range.fadeable_triangle_count) { return {}; }
        const auto solid = triangles.subspan(range.first_triangle, range.triangle_count - range.fadeable_triangle_count);
        if (!range.liquid_triangle_count) { continue; }
        rasterize_banks<SurfacePass::liquid>(map, solid.first(range.liquid_triangle_count), instance.root, density, hit.z);
        rasterize_banks<SurfacePass::selection>(map, solid.subspan(range.liquid_triangle_count), instance.root, density, hit.z);
    }
    std::vector<uint8_t> selected(size_t(tiles_x) * tiles_y);
    std::vector<uint32_t> queue;
    auto visit = [&](uint32_t i) {
        auto& sample = map.texels[i];
        if (sample.b && sample.r) {
            sample.b = 0;
            queue.push_back(i);
        }
    };
    const auto start_x = std::min(uint32_t(hit.x * density), width - 1);
    const auto start_y = std::min(uint32_t(hit.y * density), height - 1);
    visit(start_y * width + start_x);
    for (size_t n = 0; n < queue.size(); ++n) {
        const uint32_t i = queue[n], x = i % width, y = i / width;
        selected[(y / cell) * tiles_x + x / cell] = 1;
        if (x) { visit(i - 1); }
        if (x + 1 < width) { visit(i + 1); }
        if (y) { visit(i - width); }
        if (y + 1 < height) { visit(i + width); }
    }
    std::vector<uint32_t> result;
    for (uint32_t i = 0; i < selected.size(); ++i) {
        if (selected[i]) { result.push_back(i); }
    }
    return result;
}

void apply_tile_liquid(PreviewScene& scene, uint32_t model_index, uint32_t liquid)
{
    auto* instance = scene.static_model_instance(model_index);
    if (!instance || model_index >= scene.static_models.size() || !scene.static_models[model_index]) { return; }
    const auto& materials = scene.static_models[model_index]->materials;
    auto& handles = instance->material_override_handles;
    for (size_t i = 0; i < materials.size(); ++i) {
        const auto& source = materials[i];
        if (source.alpha_mode != MaterialMode::water && !source.procedural_liquid) { continue; }
        if (i < handles.size()) {
            scene.material_overrides.destroy(handles[i]);
            handles[i] = {};
        }
        if (!liquid) { continue; }
        if (handles.size() < materials.size()) { handles.resize(materials.size()); }
        auto material = source;
        material.liquid = liquid;
        material.alpha_mode = MaterialMode::water;
        material.albedo.a = 1.0f;
        handles[i] = scene.material_overrides.create({material});
    }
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
