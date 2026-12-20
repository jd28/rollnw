#pragma once

#include "../nav/NavTileBuild.hpp"
#include "../util/content_receipt.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace nw {
struct Area;
struct Module;
}

namespace nw::server {
struct AreaNavigationState;

// Normalized bake inputs. Door indices refer to authored area order.
struct AreaNavigationInputs {
    struct Door {
        glm::vec3 position;
        glm::vec3 normal;
        float depth;
        float width;
        uint32_t area_index;
        uint32_t closed;

        bool operator==(const Door&) const = default;
    };

    nav::NavAreaBuildSource source;
    Vector<uint8_t> active;
    Vector<Door> doors;
};

// Placement requires complete geometry, even for edits which have not been saved.
// A cache miss never invokes Recast or writes files. Worlds borrow inputs.source.
bool gather_placement_inputs(const Area& area, AreaNavigationInputs& inputs);
bool load_placement_surfaces(const Area& area, const std::filesystem::path& project,
    AreaNavigationInputs& inputs, Vector<nav::NavWorldState>& surfaces);

// One row per module area in authored order. Empty rows have no geometry.
// Project rows pin a file revision. Unpackaged inputs own the same bytes in memory.
struct AreaNavAsset {
    std::filesystem::path path;
    ContentReceipt receipt;
    std::string bytes;
};

struct NavigationBakeStats {
    size_t baked = 0;
    size_t reused = 0;
    size_t without_geometry = 0;
    uint64_t bytes = 0;
    uint64_t gather_ns = 0;
    uint64_t total_ns = 0;
};

// Inputs and outputs are parallel. A nonempty project root enables persistent
// per-area reuse. No handles or actor state are part of a navigation asset.
// A local child can publish a separate, temporary progress file containing
// completed, total and newly baked area counts. Reporting is best effort.
bool bake_area_navigation(std::span<Area* const> areas,
    const std::filesystem::path& project, std::span<AreaNavAsset> assets,
    NavigationBakeStats& stats, std::string& diagnostic,
    const std::filesystem::path& progress_file = {});

bool build_module_navigation(Module& module, const std::filesystem::path& project,
    std::vector<AreaNavAsset>& assets, NavigationBakeStats& stats, std::string& diagnostic,
    const std::filesystem::path& progress_file = {});

// One area owns a single immutable source for the entire batch of profile
// surfaces. A rejected load publishes none and never invokes Recast.
bool load_area_navigation(const Area& area, const AreaNavAsset& asset,
    AreaNavigationState& output, nav::NavTiledWorldBuildStats* first_stats = nullptr);

} // namespace nw::server
