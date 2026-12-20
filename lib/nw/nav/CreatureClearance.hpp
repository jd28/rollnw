#pragma once

#include "../objects/scale.hpp"
#include "../rules/attributes.hpp"
#include "NavTileBuild.hpp"

namespace nw::nav {

inline float creature_clearance(const AppearanceInfo& info, glm::vec3 scale) noexcept
{
    if (info.navigation_radius < 0 || !is_valid_scale(scale)) { return -1.0f; }
    const float distance = info.navigation_radius * horizontal_scale(scale) + info.navigation_margin;
    return std::isfinite(distance) ? distance : -1.0f;
}

// The first enclosing profile row wins. Never clamp an oversized actor down.
inline uint16_t clearance_surface(std::span<const NavigationClearance> limits, float radius, float height) noexcept
{
    if (radius >= 0 && height > 0) {
        for (size_t i = 0; i < limits.size(); ++i) {
            if (radius <= limits[i].radius && height <= limits[i].height) { return static_cast<uint16_t>(i); }
        }
    }
    return UINT16_MAX;
}

// Recast compares a byte distance field against twice the erosion radius.
// Compact spans store available headroom in an unsigned byte.
inline bool configure_clearance(NavTileBuildConfig& config, NavigationClearance limit)
{
    const float radius = std::ceil(limit.radius / config.cell_size);
    const float cells = std::ceil(limit.height / config.cell_height);
    if (!(radius >= 0 && radius <= 127 && cells > 0 && cells <= 255)) { return false; }
    config.erosion_cells = static_cast<uint16_t>(radius);
    config.agent_height = limit.height;
    return true;
}

// Cold build or activation. The owner retains the immutable source and ordered limits
// for the lifetime of these worlds. Publish all rows together or none.
inline bool build_clearance_surfaces(const NavAreaBuildSource& source, std::span<const uint8_t> active,
    NavTileBuildConfig config, std::span<const NavigationClearance> limits,
    Vector<NavWorldState>& worlds, NavTiledWorldBuildStats* first_stats = nullptr,
    std::string_view* baked = nullptr)
{
    if (limits.empty() || limits.size() > UINT16_MAX) { return false; }
    if (baked) {
        Vector<NavTileBuildConfig> configs(limits.size(), config);
        for (size_t i = 0; i < limits.size(); ++i) {
            if (!configure_clearance(configs[i], limits[i])) { return false; }
        }
        return load_tiled_nav_worlds(source, active, configs, *baked, worlds, first_stats) == NavStatus::ok;
    }
    Vector<NavWorldState> staged(limits.size());
    for (size_t i = 0; i < limits.size(); ++i) {
        if (!configure_clearance(config, limits[i])) { return false; }
        NavTiledWorldBuildStats stats;
        const auto status = build_tiled_nav_world(source, active, config, staged[i], stats);
        if (i == 0 && first_stats) { *first_stats = stats; }
        if (status != NavStatus::ok) { return false; }
    }
    worlds = std::move(staged);
    return true;
}

} // namespace nw::nav
