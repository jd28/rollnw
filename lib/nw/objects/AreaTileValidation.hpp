#pragma once

#include "AreaTileFields.hpp"

namespace nw {

enum class AreaTileValidationStatus { valid,
    invalid,
    stale,
    failed };

// Shared by captured, replicated and rendered rows. The tileset owner
// separately checks the upper bound on non-void IDs.
[[nodiscard]] constexpr bool valid_area_tile_view(const AreaTile& tile) noexcept
{
    return tile.id >= kAreaTileVoidId && tile.orientation >= 0 && tile.orientation <= 3
        && (!tile.liquid || (!area_tile_is_void(tile) && valid_liquid(tile.liquid)));
}

// One borrowed Area supplies grid/tileset context for sorted unique candidate
// rows. Checks native source equality and NWN geometry/hook policy; no writes,
// permission grants or lifetime retention. Rows must all name this Area.
// Excluded doors are for a coordinator that already stages their atomic removal;
// ordinary server tile admission must leave this empty. Light control domains
// are not a substitute for this geometry validation and remain separate policy.
AreaTileValidationStatus validate_area_tile_rows(const nw::Area& area,
    std::span<const nw::AreaTileFieldRow> rows, std::string& error,
    std::span<const nw::ObjectHandle> removed_doors = {});

} // namespace nw
