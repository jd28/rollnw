#pragma once

#include "area_render_scene.hpp"

namespace nw::render::viewer {

struct PreviewScene;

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

void refresh_water_shore(PreviewScene& scene, nw::gfx::Context* context);

} // namespace nw::render::viewer
