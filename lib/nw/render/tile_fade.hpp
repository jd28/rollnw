#pragma once

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cstdint>

namespace nw::render {

inline constexpr uint8_t kTileFadeNone = 0u;
inline constexpr uint8_t kTileFadeFadeable = 1u;
inline constexpr uint8_t kTileFadeBase = 2u;
inline constexpr uint8_t kTileFadeNeighbor = 4u;

[[nodiscard]] inline constexpr bool tile_fade_is_fadeable(uint8_t tile_fade) noexcept
{
    return tile_fade == kTileFadeFadeable || tile_fade == kTileFadeNeighbor;
}

inline constexpr float kFullyFadedSkipThreshold = 0.99f;

// Direct hits dissolve authored 1 and 4 meshes. Adjacency dissolves only 4.
// Both channels are finite opacity reductions in [0, 1].
struct TileCutaway {
    float direct = 0.0f;
    float neighbor = 0.0f;

    [[nodiscard]] bool active(float threshold) const noexcept { return direct > threshold || neighbor > threshold; }

    [[nodiscard]] float amount(uint8_t tile_fade) const noexcept
    {
        if (tile_fade == kTileFadeNeighbor) { return std::max(direct, neighbor); }
        return tile_fade == kTileFadeFadeable ? direct : 0.0f;
    }
};

// Squared distance from the origin to the closest face or edge. Supply
// triangle positions relative to the camera or emitter in the same space.
[[nodiscard]] inline float tile_triangle_distance_sq(glm::vec3 a, glm::vec3 b, glm::vec3 c) noexcept
{
    const auto ab = b - a;
    const auto bc = c - b;
    const auto ca = a - c;
    const auto normal = glm::cross(ab, c - a);
    const float area_sq = glm::dot(normal, normal);
    if (area_sq > 1.0e-12f
        && glm::dot(glm::cross(ab, normal), a) >= 0.0f
        && glm::dot(glm::cross(bc, normal), b) >= 0.0f
        && glm::dot(glm::cross(ca, normal), c) >= 0.0f) {
        const float height = glm::dot(a, normal);
        return height * height / area_sq;
    }

    const auto edge_sq = [](glm::vec3 point, glm::vec3 edge) {
        const float length_sq = glm::dot(edge, edge);
        const float t = length_sq > 0.0f ? std::clamp(-glm::dot(point, edge) / length_sq, 0.0f, 1.0f) : 0.0f;
        const auto closest = point + edge * t;
        return glm::dot(closest, closest);
    };
    return std::min({edge_sq(a, ab), edge_sq(b, bc), edge_sq(c, ca)});
}

} // namespace nw::render
