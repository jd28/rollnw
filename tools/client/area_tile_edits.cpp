#include "area_tile_edits.hpp"

#include "area_tile_brush.hpp"
#include "workspace.hpp"

#include <nw/formats/Tileset.hpp>
#include <nw/objects/AreaTileValidation.hpp>
#include <nw/objects/Liquid.hpp>
#include <nw/objects/ObjectManager.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

namespace nw::toolset {
namespace {

ObjectEditApplyResult tile_result(
    ObjectEditStatus status, std::string diagnostic = {})
{
    return {
        .status = status,
        .diagnostic = std::move(diagnostic),
    };
}

CommandResult tile_command_result(
    CommandStatus status,
    std::string message,
    CommandOutputChannel channel)
{
    return {
        .status = status,
        .message = std::move(message),
        .output_channel = channel,
    };
}

struct DirectedAreaTileRow {
    const AreaTile* expected = nullptr;
    const AreaTile* replacement = nullptr;
};

DirectedAreaTileRow directed_row(
    const AreaTileEditRow& row, ObjectEditDirection direction) noexcept
{
    return direction == ObjectEditDirection::forward
        ? DirectedAreaTileRow{
              .expected = &row.before,
              .replacement = &row.after,
          }
        : DirectedAreaTileRow{
              .expected = &row.after,
              .replacement = &row.before,
          };
}

bool valid_area_shape(const AreaTileGridSource& area, uint32_t& tile_count) noexcept
{
    if (area.width <= 0 || area.height <= 0
        || area.width > std::numeric_limits<int16_t>::max()
        || area.height > std::numeric_limits<int16_t>::max()) {
        return false;
    }
    const uint64_t count = static_cast<uint64_t>(area.width)
        * static_cast<uint64_t>(area.height);
    if (count > std::numeric_limits<uint32_t>::max()
        || count != area.tiles.size()) {
        return false;
    }
    tile_count = static_cast<uint32_t>(count);
    return true;
}

bool valid_tile_light_value(AreaTileLightSlot slot, uint8_t value) noexcept
{
    switch (slot) {
    case AreaTileLightSlot::main1:
    case AreaTileLightSlot::main2:
        return value <= 31;
    case AreaTileLightSlot::source1:
    case AreaTileLightSlot::source2:
        return value <= 15;
    case AreaTileLightSlot::invalid:
        return false;
    }
    return false;
}

void set_tile_light_value(
    AreaTile& tile, AreaTileLightSlot slot, uint8_t value) noexcept
{
    switch (slot) {
    case AreaTileLightSlot::main1:
        tile.mainlight1 = value;
        break;
    case AreaTileLightSlot::main2:
        tile.mainlight2 = value;
        break;
    case AreaTileLightSlot::source1:
        tile.srclight1 = value;
        break;
    case AreaTileLightSlot::source2:
        tile.srclight2 = value;
        break;
    case AreaTileLightSlot::invalid:
        break;
    }
}

} // namespace

ObjectEditApplyResult area_tile_edit_detail::validate_area_tile_edits(
    const AreaTileEditBatch& batch, ObjectEditDirection direction,
    std::span<const ObjectHandle> removed_doors)
{
    if (batch.rows.empty()) {
        return tile_result(ObjectEditStatus::empty,
            "Area tile edit batch is empty");
    }
    if (batch.area.type != ObjectType::area) {
        return tile_result(ObjectEditStatus::invalid_batch,
            "Area tile edit target is invalid");
    }
    const auto* area = kernel::objects().get<Area>(batch.area);
    if (!area || batch.rows.size() > area->tiles.size()) {
        return tile_result(ObjectEditStatus::invalid_batch, "Area tile target or row count is invalid");
    }
    try {
        std::vector<AreaTileFieldRow> rows;
        rows.reserve(batch.rows.size());
        for (const auto& edit : batch.rows) {
            const auto directed = directed_row(edit, direction);
            rows.push_back({batch.area, edit.tile_index, *directed.expected, *directed.replacement});
        }
        std::string error;
        const auto status = nw::validate_area_tile_rows(*area, rows, error, removed_doors);
        switch (status) {
        case nw::AreaTileValidationStatus::valid:
            return tile_result(ObjectEditStatus::success);
        case nw::AreaTileValidationStatus::stale:
            return tile_result(ObjectEditStatus::stale_value, std::move(error));
        case nw::AreaTileValidationStatus::failed:
            return tile_result(ObjectEditStatus::failed, std::move(error));
        case nw::AreaTileValidationStatus::invalid:
            return tile_result(ObjectEditStatus::invalid_batch, std::move(error));
        }
    } catch (const std::exception& ex) {
        return tile_result(ObjectEditStatus::failed, ex.what());
    }
    return tile_result(ObjectEditStatus::failed, "Unknown tile validation result");
}

namespace {

void mark_context_dirty(CommandContext& context)
{
    if (context.workspace && !context.active_tab_id.empty()) {
        (void)context.workspace->set_tab_dirty(context.active_tab_id, true);
    }
}

CommandResult replay_area_tile_edits(
    const AreaTileEditBatch& batch,
    ObjectEditDirection direction,
    std::string label,
    CommandContext& context)
{
    const auto applied = apply_area_tile_edits(batch, direction);
    if (!applied.ok()) {
        return tile_command_result(CommandStatus::failed,
            applied.diagnostic.empty()
                ? "Area tile edit replay failed"
                : applied.diagnostic,
            CommandOutputChannel::error);
    }
    mark_context_dirty(context);
    return tile_command_result(CommandStatus::success,
        std::move(label), CommandOutputChannel::none);
}

} // namespace

bool area_tile_rows_equal(
    const AreaTile& lhs, const AreaTile& rhs) noexcept
{
    return lhs == rhs;
}

ObjectEditApplyResult build_area_tile_light_edits(
    ObjectHandle area_handle,
    std::span<const uint32_t> tile_indices,
    AreaTileLightSlot slot,
    uint8_t value,
    AreaTileEditBatch& output)
{
    const auto* native = kernel::objects().get<Area>(area_handle);
    const auto result = build_area_tile_light_edits(native
            ? AreaTileGridSource{native->handle(), native->width, native->height, native->tiles}
            : AreaTileGridSource{},
        tile_indices, slot, value, output);
    if (!result.ok()) { return result; }
    const auto validated = area_tile_edit_detail::validate_area_tile_edits(
        output, ObjectEditDirection::forward);
    if (!validated.ok()) { output = {}; }
    return validated.ok() ? result : validated;
}

template <typename Replace>
static ObjectEditApplyResult build_tile_edits(const AreaTileGridSource& source,
    std::span<const uint32_t> tile_indices, AreaTileEditBatch& output, Replace replace)
{
    output = {};
    const auto* area = &source;
    const auto area_handle = source.area;
    uint32_t tile_count = 0;
    if (area_handle.type != ObjectType::area || !valid_area_shape(source, tile_count)
        || tile_indices.empty()) {
        return tile_result(ObjectEditStatus::invalid_batch,
            "Area tile input is unavailable or out of range");
    }

    try {
        AreaTileEditBatch candidate;
        candidate.area = area_handle;
        candidate.rows.reserve(tile_indices.size());
        for (size_t index = 0; index < tile_indices.size(); ++index) {
            const uint32_t tile_index = tile_indices[index];
            if (tile_index >= tile_count
                || (index > 0 && tile_indices[index - 1] >= tile_index)) {
                return tile_result(ObjectEditStatus::invalid_batch,
                    "Area tile indices must be sorted, unique, and in range");
            }
            AreaTile replacement = area->tiles[tile_index];
            if (!replace(replacement)) {
                return tile_result(ObjectEditStatus::invalid_batch, "Cannot style an empty tile");
            }
            if (!area_tile_rows_equal(area->tiles[tile_index], replacement)) {
                candidate.rows.push_back({
                    .tile_index = tile_index,
                    .before = area->tiles[tile_index],
                    .after = replacement,
                });
            }
        }
        if (candidate.rows.empty()) {
            return tile_result(ObjectEditStatus::empty,
                "Selected tiles already use that value");
        }
        output = std::move(candidate);
        return {
            .status = ObjectEditStatus::success,
            .applied_count = static_cast<uint32_t>(output.rows.size()),
        };
    } catch (const std::bad_alloc&) {
        return tile_result(ObjectEditStatus::failed,
            "Area tile allocation failed");
    } catch (const std::length_error&) {
        return tile_result(ObjectEditStatus::failed,
            "Area tile batch exceeds container capacity");
    }
}

ObjectEditApplyResult build_area_tile_light_edits(
    const AreaTileGridSource& source,
    std::span<const uint32_t> tile_indices,
    AreaTileLightSlot slot,
    uint8_t value,
    AreaTileEditBatch& output)
{
    if (!valid_tile_light_value(slot, value)) {
        output = {};
        return tile_result(ObjectEditStatus::invalid_batch, "Area tile light is out of range");
    }
    return build_tile_edits(source, tile_indices, output, [&](AreaTile& tile) {
        set_tile_light_value(tile, slot, value);
        return true;
    });
}

ObjectEditApplyResult build_area_liquid_edits(const AreaTileGridSource& source,
    std::span<const uint32_t> tile_indices, uint32_t liquid, AreaTileEditBatch& output)
{
    if (!valid_liquid(liquid)) {
        output = {};
        return tile_result(ObjectEditStatus::invalid_batch, "Liquid material is out of range");
    }
    return build_tile_edits(source, tile_indices, output, [&](AreaTile& tile) {
        tile.liquid = liquid;
        return !area_tile_is_void(tile);
    });
}

ObjectEditApplyResult apply_area_tile_edits(
    const AreaTileEditBatch& batch, ObjectEditDirection direction)
{
    auto validation = area_tile_edit_detail::validate_area_tile_edits(batch, direction);
    if (!validation.ok()) {
        return validation;
    }

    const uint32_t changed_count = area_tile_edit_detail::write_area_tile_edits(batch, direction);
    if (changed_count == 0) {
        return tile_result(ObjectEditStatus::empty,
            "Area tile edit contains no changes");
    }

    publish_area_tile_changes(batch.area, batch.rows);
    return {
        .status = ObjectEditStatus::success,
        .applied_count = changed_count,
    };
}

uint32_t area_tile_edit_detail::write_area_tile_edits(
    const AreaTileEditBatch& batch, ObjectEditDirection direction)
{
    auto* area = kernel::objects().get<Area>(batch.area);
    uint32_t changed_count = 0;
    for (const auto& edit : batch.rows) {
        const auto directed = directed_row(edit, direction);
        if (!area_tile_rows_equal(*directed.expected, *directed.replacement)) {
            area->tiles[edit.tile_index] = *directed.replacement;
            ++changed_count;
        }
    }
    return changed_count;
}

CommandResult commit_area_tile_edits(
    AreaTileEditBatch batch, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (context.workspace) {
        const auto* tab = context.workspace->active_tab();
        if (!tab || tab->kind != WorkspaceTabKind::area
            || tab->document.object() != batch.area) {
            return tile_command_result(CommandStatus::rejected,
                "Tile editing is only available for the displayed area",
                CommandOutputChannel::warn);
        }
    }

    std::shared_ptr<AreaTileEditBatch> shared_batch;
    std::shared_ptr<CommandUndoAction> action;
    try {
        shared_batch = std::make_shared<AreaTileEditBatch>(std::move(batch));
        action = std::make_shared<CommandUndoAction>();
        action->label = label;
        const std::string undo_label = "Undo " + label;
        const std::string redo_label = "Redo " + label;
        action->undo = [shared_batch, undo_label](CommandContext& undo_context) {
            return replay_area_tile_edits(*shared_batch,
                ObjectEditDirection::inverse,
                undo_label,
                undo_context);
        };
        action->redo = [shared_batch, redo_label](CommandContext& redo_context) {
            return replay_area_tile_edits(*shared_batch,
                ObjectEditDirection::forward,
                redo_label,
                redo_context);
        };
    } catch (const std::bad_alloc&) {
        return tile_command_result(CommandStatus::failed,
            "Area tile undo allocation failed",
            CommandOutputChannel::error);
    } catch (const std::length_error&) {
        return tile_command_result(CommandStatus::failed,
            "Area tile undo exceeds container capacity",
            CommandOutputChannel::error);
    }

    const auto applied = apply_area_tile_edits(
        *shared_batch, ObjectEditDirection::forward);
    if (!applied.ok()) {
        const bool failed = applied.status == ObjectEditStatus::failed;
        const bool empty = applied.status == ObjectEditStatus::empty;
        return tile_command_result(
            empty        ? CommandStatus::noop
                : failed ? CommandStatus::failed
                         : CommandStatus::rejected,
            applied.diagnostic.empty()
                ? "Area tile edit was rejected"
                : applied.diagnostic,
            empty        ? CommandOutputChannel::none
                : failed ? CommandOutputChannel::error
                         : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    auto result = tile_command_result(CommandStatus::success,
        std::move(label), CommandOutputChannel::none);
    result.undo_action = std::move(action);
    return result;
}

} // namespace nw::toolset
