#include "AreaTileValidation.hpp"

#include "../formats/Tileset.hpp"
#include "../util/error_context.hpp"
#include "AreaDoorHooks.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace nw {
namespace {
bool valid_tile_row(const Area& area, const AreaTile& tile) noexcept
{
    const float world_z = static_cast<float>(tile.height) * area.tileset->tile_height;
    if (!std::isfinite(world_z)) { return false; }
    if (area_tile_is_void(tile)) {
        return tile.orientation == 0 && tile.animloop1 == 0 && tile.animloop2 == 0
            && tile.animloop3 == 0 && tile.mainlight1 == 0 && tile.mainlight2 == 0
            && tile.srclight1 == 0 && tile.srclight2 == 0 && tile.liquid == 0;
    }
    return valid_liquid(tile.liquid) && tile.id >= 0 && static_cast<size_t>(tile.id) < area.tileset->tiles.size()
        && tile.orientation >= 0 && tile.orientation < 4;
}
bool spatial(const AreaTileFieldRow& row) noexcept
{
    return row.before.id != row.after.id || row.before.height != row.after.height
        || row.before.orientation != row.after.orientation;
}
void validate_hooks(const Area& area, std::span<const AreaTileFieldRow> rows,
    std::span<const ObjectHandle> removed_doors, AreaTileValidationStatus& status)
{
    const auto has_hooks = [&area](const AreaTile& tile) {
        return !area_tile_is_void(tile) && !area.tileset->tiles[size_t(tile.id)].door_slots.empty();
    };
    if (std::ranges::none_of(rows, [&](const auto& row) {
            return spatial(row) && (has_hooks(row.before) || has_hooks(row.after));
        })) { return; }
    status = AreaTileValidationStatus::failed;
    AreaDoorHookSnapshot current, candidate;
    std::string error;
    const bool current_built = build_area_door_hooks(area, area.tiles, current, error, removed_doors);
    require_with_context(current_built, error);
    require_with_context(current.tile_offsets.size() == area.tiles.size() + 1, "Area door hook offsets do not match the tile grid");
    Vector<AreaTile> tiles = area.tiles;
    for (const auto& row : rows) {
        tiles[row.tile] = row.after;
    }
    const bool candidate_built = build_area_door_hooks(area, tiles, candidate, error, removed_doors);
    require_with_context(candidate_built, error);
    require_with_context(candidate.tile_offsets.size() == area.tiles.size() + 1, "Candidate door hook offsets do not match the tile grid");
    const AreaDoorHookSnapshot* snapshots[]{&current, &candidate};
    for (const auto* hooks : snapshots) {
        for (const auto& row : rows) {
            if (!spatial(row)) { continue; }
            ERRARE("[area/tiles] occupied-hook check tile={} x={} y={}", row.tile, row.tile % area.width, row.tile / area.width);
            const auto first = hooks->tile_offsets[row.tile], last = hooks->tile_offsets[row.tile + 1];
            status = AreaTileValidationStatus::failed;
            require_with_context(first <= last && last <= hooks->hooks.size(), "Area door hook offsets are invalid");
            for (uint32_t i = first; i < last; ++i) {
                ERRARE("[area/tiles] hook={} occupant={}", i, hooks->hooks[i].occupant.to_ull());
                status = AreaTileValidationStatus::invalid;
                require_with_context(hooks->hooks[i].occupant.type == ObjectType::invalid, "Tile has an occupied door hook");
            }
        }
    }
}
} // namespace

AreaTileValidationStatus validate_area_tile_rows(const nw::Area& area,
    std::span<const nw::AreaTileFieldRow> rows, std::string& error,
    std::span<const nw::ObjectHandle> removed_doors)
{
    using namespace nw;
    using Status = AreaTileValidationStatus;
    ERRARE("[area/tiles] area={} resref='{}' rows={} width={} height={} actual_tiles={}",
        area.handle().to_ull(), area.resref.view(), rows.size(), area.width, area.height, area.tiles.size());
    auto status = Status::invalid;
    error.clear();
    try {
        require_with_context(area.width > 0 && area.height > 0
                && area.width <= std::numeric_limits<int16_t>::max() && area.height <= std::numeric_limits<int16_t>::max()
                && uint64_t(area.width) * uint64_t(area.height) == area.tiles.size(),
            "Area dimensions do not match its tile rows");
        status = Status::failed;
        require_with_context(area.tileset && std::isfinite(area.tileset->tile_height) && area.tileset->tile_height > 0,
            "Area tileset is unavailable or invalid");
        status = Status::invalid;
        require_with_context(rows.size() <= area.tiles.size(), "Area tile edit contains more rows than the area");
        for (size_t i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            ERRARE("[area/tiles] row={} owner={} tile={} x={} y={}", i, row.owner.to_ull(), row.tile, row.tile % area.width, row.tile / area.width);
            status = Status::invalid;
            require_with_context(row.owner == area.handle() && row.tile < area.tiles.size()
                    && (!i || rows[i - 1].tile < row.tile),
                "Area tile owners or sorted unique indices are invalid");
            status = Status::stale;
            require_with_context(area.tiles[row.tile] == row.before, "Area tile changed before the edit was applied");
            status = Status::invalid;
            ERRARE("[area/tiles] before=({},{},{}) after=({},{},{}) tileset_count={}", row.before.id, row.before.height, row.before.orientation,
                row.after.id, row.after.height, row.after.orientation, area.tileset->tiles.size());
            require_with_context(valid_tile_row(area, row.before) && valid_tile_row(area, row.after),
                "Area tile snapshot is outside the tileset or transform range");
        }
        validate_hooks(area, rows, removed_doors, status);
        return Status::valid;
    } catch (const std::bad_alloc& ex) {
        error = error_with_context(ex.what());
        return Status::failed;
    } catch (const std::length_error& ex) {
        error = error_with_context(ex.what());
        return Status::failed;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return status;
    }
}
} // namespace nw
