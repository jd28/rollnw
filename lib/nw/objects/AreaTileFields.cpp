#include "AreaTileFields.hpp"

#include "../kernel/Kernel.hpp"
#include "../util/error_context.hpp"
#include "ObjectManager.hpp"

#include <algorithm>
#include <type_traits>
#include <utility>

namespace nw {
namespace {
bool shape(const Area& area) noexcept
{
    return area.width > 0 && area.height > 0
        && uint64_t(area.width) * uint64_t(area.height) == area.tiles.size();
}

// The tag was validated before entering this native storage transform.
template <typename Tile, typename F>
void visit(Tile& tile, AreaTileField field, F&& fn)
{
    switch (field) {
    case AreaTileField::id:
        fn(tile.id);
        break;
    case AreaTileField::height:
        fn(tile.height);
        break;
    case AreaTileField::orientation:
        fn(tile.orientation);
        break;
    case AreaTileField::animloop1:
        fn(tile.animloop1);
        break;
    case AreaTileField::animloop2:
        fn(tile.animloop2);
        break;
    case AreaTileField::animloop3:
        fn(tile.animloop3);
        break;
    case AreaTileField::mainlight1:
        fn(tile.mainlight1);
        break;
    case AreaTileField::mainlight2:
        fn(tile.mainlight2);
        break;
    case AreaTileField::srclight1:
        fn(tile.srclight1);
        break;
    case AreaTileField::srclight2:
        fn(tile.srclight2);
        break;
    case AreaTileField::liquid:
        fn(tile.liquid);
        break;
    case AreaTileField::invalid:
        break;
    }
}
int32_t read(const AreaTile& tile, AreaTileField field)
{
    int32_t result = 0;
    visit(tile, field, [&](auto value) { result = static_cast<int32_t>(value); });
    return result;
}
bool range(AreaTileField field, int32_t value) noexcept
{
    if (field == AreaTileField::liquid) { return valid_liquid(static_cast<uint32_t>(value)); }
    return !area_tile_byte_field(field) || (value >= 0 && value <= UINT8_MAX);
}

// Sorted input makes owner lookup and duplicate validation linear; no hash table.
const Area& target_area(const AreaTileFieldTarget& target)
{
    require_with_context(target.owner.type == ObjectType::area, "Tile field owner is not an Area");
    const auto* area = kernel::objects().get<Area>(target.owner);
    require_with_context(area && area->handle() == target.owner && shape(*area), "Tile field owner is stale or grid shape is invalid");
    return *area;
}
void check_target(const AreaTileFieldTarget& target, const Area& area,
    const AreaTileFieldTarget* previous)
{
    require_with_context(!previous || *previous < target, "Tile field targets must be sorted and unique");
    require_with_context(target.field < AreaTileField::invalid && target.tile < area.tiles.size(), "Tile field selector or index is invalid");
}
}

bool capture_area_tile_fields(std::span<const AreaTileFieldTarget> input,
    std::span<AreaTileFieldAssignment> output, std::string& error)
{
    ERRARE("[objects/tiles] capture {} fields", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= area_tile_fields_limit && output.size() == input.size(), "Invalid tile field capture capacity");
        std::vector<AreaTileFieldAssignment> staged;
        staged.reserve(input.size());
        const Area* area = nullptr;
        size_t owners = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& target = input[i];
            ERRARE("[objects/tiles] row={} owner={} tile={} field={}", i, target.owner.to_ull(), target.tile, int(target.field));
            if (!i || target.owner != input[i - 1].owner) {
                require_with_context(++owners <= area_tile_field_owners_limit, "Tile fields exceed 16 owners");
                area = &target_area(target);
            }
            check_target(target, *area, i ? &input[i - 1] : nullptr);
            const auto value = read(area->tiles[target.tile], target.field);
            staged.push_back({target, value, value});
        }
        std::ranges::copy(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

PreparedAreaTileFields::PreparedAreaTileFields(PreparedAreaTileFields&& other) noexcept { *this = std::move(other); }
PreparedAreaTileFields& PreparedAreaTileFields::operator=(PreparedAreaTileFields&& other) noexcept
{
    if (this != &other) {
        owners_ = std::move(other.owners_);
        rows_ = std::move(other.rows_);
        generation_ = std::exchange(other.generation_, 0);
    }
    return *this;
}

bool prepare_area_tile_fields(std::span<const AreaTileFieldAssignment> input,
    uint64_t service_generation, PreparedAreaTileFields& output, std::string& error, FieldEditFailure* failure)
{
    ERRARE("[objects/tiles] prepare {} fields", input.size());
    auto reason = FieldEditFailure::capacity;
    error.clear();
    try {
        require_with_context(input.size() <= area_tile_fields_limit, "Tile fields exceed 16384 slots");
        reason = FieldEditFailure::target_changed;
        require_with_context(service_generation && service_generation == kernel::services().generation(), "Tile field service generation changed");
        reason = FieldEditFailure::unavailable;
        PreparedAreaTileFields staged;
        staged.rows_.reserve(input.size());
        staged.owners_.reserve(std::min(input.size(), area_tile_field_owners_limit));
        const Area* area = nullptr;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            const auto& target = row.target;
            ERRARE("[objects/tiles] row={} owner={} tile={} field={} expected={} desired={}", i, target.owner.to_ull(), target.tile, int(target.field), row.expected, row.desired);
            reason = FieldEditFailure::target_changed;
            if (!i || target.owner != input[i - 1].target.owner) {
                reason = FieldEditFailure::capacity;
                require_with_context(staged.owners_.size() < area_tile_field_owners_limit, "Tile fields exceed 16 owners");
                reason = FieldEditFailure::target_changed;
                area = &target_area(target);
                staged.owners_.push_back({target.owner, area->width, area->height, area->tileset_resref, staged.rows_.size(), 0});
            }
            check_target(target, *area, i ? &input[i - 1].target : nullptr);
            reason = FieldEditFailure::unavailable;
            require_with_context(range(target.field, row.expected) && range(target.field, row.desired), "Tile field value exceeds native storage range");
            const auto& tile = area->tiles[target.tile];
            const auto current = read(tile, target.field);
            ERRARE("[objects/tiles] current={}", current);
            reason = FieldEditFailure::value_changed;
            require_with_context(current == row.expected, "Tile field value changed before preparation");
            if (staged.rows_.empty() || staged.rows_.back().owner != target.owner || staged.rows_.back().tile != target.tile) {
                staged.rows_.push_back({target.owner, target.tile, tile, tile});
                ++staged.owners_.back().count;
            }
            visit(staged.rows_.back().after, target.field, [&](auto& value) {
                value = static_cast<std::remove_reference_t<decltype(value)>>(row.desired);
            });
        }
        staged.generation_ = service_generation;
        output = std::move(staged);
        if (failure) { *failure = FieldEditFailure::none; }
        return true;
    } catch (const std::bad_alloc& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = FieldEditFailure::unavailable; }
        return false;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = reason; }
        return false;
    }
}

bool publish_area_tile_fields(PreparedAreaTileFields&& prepared) noexcept
{
    if (!prepared.ready() || prepared.generation_ != kernel::services().generation()) { return false; }
    // Complete validation precedes every write. The owner thread cannot mutate
    // between these passes; no pointers are retained in the prepared token.
    for (const auto& owner : prepared.owners_) {
        const auto* area = kernel::objects().get<Area>(owner.handle);
        if (!area || area->handle() != owner.handle || !shape(*area) || area->width != owner.width
            || area->height != owner.height || area->tileset_resref != owner.tileset) { return false; }
        for (const auto& row : std::span{prepared.rows_}.subspan(owner.first, owner.count)) {
            if (area->tiles[row.tile] != row.before) { return false; }
        }
    }
    for (const auto& owner : prepared.owners_) {
        auto* area = kernel::objects().get<Area>(owner.handle);
        for (const auto& row : std::span{prepared.rows_}.subspan(owner.first, owner.count)) {
            area->tiles[row.tile] = row.after;
        }
    }
    prepared.generation_ = 0;
    prepared.rows_.clear();
    prepared.owners_.clear();
    return true;
}
} // namespace nw
