#pragma once

#include "../../objects/AreaTileFields.hpp"

namespace nwn1 {

enum class AreaTileValidationStatus { valid,
    invalid,
    stale,
    failed };

// One borrowed Area supplies grid/tileset context for sorted unique candidate
// rows. Checks native source equality and NWN geometry/hook policy; no writes,
// permission grants or lifetime retention. Rows must all name this Area.
// Excluded doors are for a coordinator that already stages their atomic removal;
// ordinary server tile admission must leave this empty. Light control domains
// are not a substitute for this geometry validation and remain separate policy.
AreaTileValidationStatus validate_area_tile_rows(const nw::Area& area,
    std::span<const nw::AreaTileFieldRow> rows, std::string& error,
    std::span<const nw::ObjectHandle> removed_doors = {});

} // namespace nwn1
