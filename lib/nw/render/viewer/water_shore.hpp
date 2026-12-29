#pragma once

#include "area_render_scene.hpp"

namespace nw::render::viewer {

struct PreviewScene;

inline constexpr float kWaterLevelTolerance = 0.08f;
inline constexpr float kShoreHeight = 0.05f;

// Row zero starts at world y=0. RG store bank distance (0..8 m) and
// relief above water (0..16 m). Empty for dry or unsupported geometry.
struct WaterShoreMap {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<glm::u8vec4> texels;
};

[[nodiscard]] WaterShoreMap build_water_shore_map(int tiles_x, int tiles_y, float water_z,
    std::span<const AreaSurfaceRange> ranges, std::span<const AreaSurfaceTriangle> triangles,
    std::span<const AreaSurfaceInstance> instances);

struct WaterShore {
    WaterShore() = default;
    ~WaterShore();
    WaterShore(const WaterShore&) = delete;
    WaterShore& operator=(const WaterShore&) = delete;

    nw::gfx::Context* context = nullptr;
    nw::gfx::Handle<nw::gfx::Texture> texture;
    glm::vec4 params{0.0f};
};

// Select a connected liquid footprint at the picked height. Output is sorted,
// unique row-major tile indices. A dry hit or invalid geometry returns no rows.
[[nodiscard]] std::vector<uint32_t> connected_liquid_tiles(int tiles_x, int tiles_y,
    glm::vec3 hit, std::span<const AreaSurfaceRange> ranges,
    std::span<const AreaSurfaceTriangle> triangles, std::span<const AreaSurfaceInstance> instances);

// Tile instances own override handles. Never change shared model materials.
void apply_tile_liquid(PreviewScene& scene, uint32_t model_index, uint32_t liquid);

void refresh_water_shore(PreviewScene& scene, nw::gfx::Context* context);

} // namespace nw::render::viewer
