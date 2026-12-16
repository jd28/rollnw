#include "browser_tile_edits.hpp"

#include <nw/objects/AreaDoorHooks.hpp>
#include <nw/util/error_context.hpp>
#include <nw/util/utf8.hpp>

#include <algorithm>
#include <array>

namespace nw::toolset {
namespace {
constexpr size_t fields = static_cast<size_t>(AreaTileField::invalid);
static_assert(fields == 11);
std::array<int32_t, fields> values(const AreaTile& tile)
{
    return {tile.id, tile.height, tile.orientation, tile.animloop1, tile.animloop2,
        tile.animloop3, tile.mainlight1, tile.mainlight2, tile.srclight1, tile.srclight2, int32_t(tile.liquid)};
}
bool name(std::string_view value)
{
    return !value.empty() && value.size() <= 256 && value.find('\0') == value.npos && string::valid_utf8(value);
}
} // namespace

bool retain_browser_tile_preview(const BrowserAuthoring& authoring, BrowserTilePreview& preview)
{
    if (authoring.phase == BrowserAuthoringPhase::failed || authoring.phase == BrowserAuthoringPhase::disconnected) { return false; }
    if (authoring.tile_edit) {
        if (authoring.tile_edit->publication != preview.publication) { return false; }
        preview.capture = authoring.tile_edit->request;
        return true;
    }
    const auto same = [](const server::WorkspaceRequest& a, const server::WorkspaceRequest& b) {
        return a.store_token == b.store_token && a.stream == b.stream && a.sequence == b.sequence && a.digest == b.digest;
    };
    if (authoring.pending) {
        if (!preview.submitted) {
            if (!preview.capture || !authoring.capture || authoring.capture->request != preview.capture
                || authoring.pending->assignments.tiles.fields.empty()) { return false; }
            preview.submitted = authoring.pending_key;
        }
        return same(*preview.submitted, authoring.pending_key);
    }
    return preview.submitted && authoring.outcome && same(*preview.submitted, authoring.outcome->request)
        && authoring.outcome->outcome.status == server::WorkspaceOutcomeStatus::committed;
}

bool build_browser_tile_edits(const server::AreaViewSnapshot& source,
    std::span<const smalls::TileFieldDefinition> declarations, const AreaTileEditBatch& edits,
    uint64_t publication, BrowserTileEdit& output, std::string& error)
{
    ERRARE("[client/tile-edits] area={} rows={} publication={}", edits.area.to_ull(), edits.rows.size(), publication);
    error.clear();
    try {
        const auto& grid = source.view;
        require_with_context(source.context.world && source.tile_generation && publication
                && edits.area == grid.area && grid.area.type == ObjectType::area
                && grid.width > 0 && grid.height > 0
                && uint64_t(grid.width) * uint64_t(grid.height) == grid.tiles.size()
                && grid.tiles.size() <= server::view_cells_limit && !grid.tileset.empty(),
            "Tile gesture requires a current received grid");
        require_with_context(!source.tile_fields.empty() && source.tile_fields.size() <= fields
                && declarations.size() <= fields && !edits.rows.empty()
                && edits.rows.size() <= server::tile_assignment_fields_limit,
            "Tile gesture metadata or row count is unavailable or oversized");
        std::array<uint32_t, fields> public_ids{};
        std::array<smalls::TileIntegerDomain, fields> domains{};
        std::array<bool, fields> declared{};
        for (size_t i = 0; i < source.tile_fields.size(); ++i) {
            const auto& row = source.tile_fields[i];
            require_with_context(name(row.schema) && name(row.field) && row.domain.minimum <= row.domain.maximum,
                "Invalid received tile field declaration");
            if (i) {
                const auto& prior = source.tile_fields[i - 1];
                require_with_context(prior.schema < row.schema || (prior.schema == row.schema && prior.field < row.field),
                    "Received tile declarations must be sorted and unique");
            }
        }
        for (size_t i = 0; i < declarations.size(); ++i) {
            const auto& declaration = declarations[i];
            require_with_context(name(declaration.schema) && name(declaration.field) && declaration.storage < AreaTileField::invalid,
                "Invalid client profile tile declaration");
            const auto index = static_cast<size_t>(declaration.storage);
            require_with_context(!declared[index] && std::ranges::none_of(declarations.first(i), [&](const auto& prior) {
                return prior.schema == declaration.schema && prior.field == declaration.field;
            }),
                "Duplicate client profile tile declaration");
            declared[index] = true;
            const smalls::TileIntegerDomain native = !area_tile_byte_field(declaration.storage)
                ? smalls::TileIntegerDomain{}
                : smalls::TileIntegerDomain{0, UINT8_MAX};
            const auto local = declaration.domain.value_or(native);
            require_with_context(local.minimum >= native.minimum && local.maximum <= native.maximum && local.minimum <= local.maximum,
                "Client tile declaration exceeds storage bounds");
            const auto found = std::ranges::find_if(source.tile_fields, [&](const auto& row) {
                return row.schema == declaration.schema && row.field == declaration.field;
            });
            if (found == source.tile_fields.end()) { continue; }
            domains[index] = {std::max(local.minimum, found->domain.minimum), std::min(local.maximum, found->domain.maximum)};
            public_ids[index] = static_cast<uint32_t>(found - source.tile_fields.begin()) + 1;
        }
        BrowserTileEdit staged;
        staged.publication = publication;
        staged.grids = {{grid.area, grid.width, grid.height, Resref{grid.tileset}}};
        for (size_t i = 0; i < edits.rows.size(); ++i) {
            const auto& row = edits.rows[i];
            ERRARE("[client/tile-edits] row={} cell={}", i, row.tile_index);
            require_with_context(row.tile_index < grid.tiles.size() && (!i || edits.rows[i - 1].tile_index < row.tile_index),
                "Tile gesture rows must be sorted, unique and in range");
            const auto before = values(row.before), after = values(row.after);
            require_with_context(before == values(grid.tiles[row.tile_index]), "Tile gesture baseline differs from the displayed grid");
            const auto first = staged.rows.size();
            for (size_t field = 0; field < fields; ++field) {
                if (before[field] == after[field]) { continue; }
                require_with_context(public_ids[field], "Changed tile field is not declared by both server and client profile");
                const auto domain = domains[field];
                require_with_context(before[field] >= domain.minimum && before[field] <= domain.maximum
                        && after[field] >= domain.minimum && after[field] <= domain.maximum,
                    "Changed tile field exceeds the declared domain");
                require_with_context(staged.rows.size() < server::tile_assignment_fields_limit, "Tile gesture exceeds the atomic field limit");
                staged.rows.push_back({{grid.area, row.tile_index, public_ids[field]}, before[field], after[field]});
            }
            std::ranges::sort(std::span{staged.rows}.subspan(first), {}, [](const auto& field) { return field.target.field; });
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
bool build_browser_tile_removals(const server::AreaViewSnapshot& source,
    const Tileset& tileset, std::span<const uint32_t> targets, const AreaTileEditBatch& edits,
    std::vector<server::WorkspaceAreaMemberGrant>& output, std::string& error)
{
    ERRARE("[client/tile-removals] area={} targets={} rows={}", edits.area.to_ull(), targets.size(), edits.rows.size());
    error.clear();
    try {
        const auto& area = source.view;
        require_with_context(edits.area == area.area && area.area.type == ObjectType::area
                && !targets.empty() && targets.size() <= server::view_cells_limit
                && std::ranges::is_sorted(targets) && std::adjacent_find(targets.begin(), targets.end()) == targets.end()
                && targets.back() < area.tiles.size() && edits.rows.size() <= server::tile_assignment_fields_limit,
            "Invalid destructive tile targets");
        std::vector<nw::AreaDoorPosition> doors;
        for (const auto& row : area.objects) {
            if (row.object.type == ObjectType::door) { doors.push_back({row.object, row.position}); }
        }
        nw::AreaDoorHookSnapshot hooks;
        require_with_context(nw::build_area_door_hooks({area.area, area.width, area.height, area.tiles, &tileset, doors}, hooks, error), error);
        std::vector<server::WorkspaceAreaMemberGrant> staged;
        for (size_t i = 0; i < edits.rows.size(); ++i) {
            const auto& row = edits.rows[i];
            require_with_context(row.tile_index < area.tiles.size() && row.before == area.tiles[row.tile_index]
                    && (!i || edits.rows[i - 1].tile_index < row.tile_index),
                "Destructive tile rows differ from the displayed grid");
            if (row.before == row.after || !std::ranges::binary_search(targets, row.tile_index)) { continue; }
            for (uint32_t j = hooks.tile_offsets[row.tile_index]; j < hooks.tile_offsets[row.tile_index + 1]; ++j) {
                const auto owner = hooks.hooks[j].occupant;
                if (owner.type != ObjectType::door) { continue; }
                const server::WorkspaceAreaMemberGrant target{area.area, owner};
                if (std::ranges::find(staged, target) != staged.end()) { continue; }
                require_with_context(staged.size() < server::area_membership_delta_rows_limit, "Destructive tile gesture exceeds member limit");
                staged.push_back(target);
            }
        }
        std::ranges::sort(staged);
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
