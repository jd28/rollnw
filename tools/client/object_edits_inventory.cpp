#include "object_edits.hpp"

#include "../ui/object_details_protocol.hpp"
#include "area_door_hooks.hpp"
#include "area_navigation.hpp"
#include "area_regions.hpp"
#include "area_tile_edits.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaTransforms.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/string.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>

#include <fmt/format.h>

#include "object_edits_internal.hpp"

namespace nw::toolset {
using namespace object_edit_detail;

namespace {
struct ItemPlacementRow {
    ItemPlacement placement;
    bool attached = false;
};

struct ItemPlacementState {
    ObjectHandle owner{};
    std::vector<ItemPlacementRow> rows;

    ~ItemPlacementState()
    {
        auto* objects = kernel::services().get_mut<ObjectManager>();
        if (!objects) {
            return;
        }
        for (const auto& row : rows) {
            if (!row.attached && objects->valid(row.placement.item)) {
                objects->destroy(row.placement.item);
            }
        }
    }
};

struct StoreItemPlacementRow {
    StoreItemPlacement placement;
    uint16_t pos_x = 0;
    uint16_t pos_y = 0;
    bool position_captured = false;
    bool page_added = false;
    bool attached = false;
};

struct StoreItemPlacementState {
    ObjectHandle store{};
    std::vector<StoreItemPlacementRow> rows;

    ~StoreItemPlacementState()
    {
        auto* objects = kernel::services().get_mut<ObjectManager>();
        if (!objects) {
            return;
        }
        for (const auto& row : rows) {
            if (!row.attached && objects->valid(row.placement.item)) {
                objects->destroy(row.placement.item);
            }
        }
    }
};

bool valid_equip_index(EquipIndex slot) noexcept
{
    return static_cast<uint32_t>(slot) < 18;
}

smalls::Value make_client_object_arg(smalls::Runtime& rt, ObjectHandle handle)
{
    auto value = smalls::Value::make_object(handle);
    value.type_id = rt.object_subtype_for_tag(handle.type);
    return value;
}

bool call_client_bool_script(StringView module, StringView fn, const Vector<smalls::Value>& args)
{
    auto& rt = kernel::runtime();
    const auto result = rt.execute_script(module, fn, args);
    return result.ok() && result.value.type_id == rt.bool_type() && result.value.data.bval;
}

bool apply_authoring_equip(Creature& creature, Item& item, EquipIndex slot)
{
    if (!valid_equip_index(slot)) { return false; }

    auto& rt = kernel::runtime();
    Vector<smalls::Value> args;
    args.push_back(make_client_object_arg(rt, creature.handle()));
    args.push_back(make_client_object_arg(rt, item.handle()));
    args.push_back(smalls::Value::make_int(static_cast<int32_t>(slot)));
    return call_client_bool_script("nwn1.item", "equip_item_for_authoring", args);
}

bool apply_authoring_unequip(Creature& creature, Item& item, EquipIndex slot)
{
    if (!valid_equip_index(slot)) { return false; }

    auto& rt = kernel::runtime();
    Vector<smalls::Value> args;
    args.push_back(make_client_object_arg(rt, creature.handle()));
    args.push_back(make_client_object_arg(rt, item.handle()));
    args.push_back(smalls::Value::make_int(static_cast<int32_t>(slot)));
    return call_client_bool_script("nwn1.item", "unequip_item_for_authoring", args);
}

InventoryItem* find_inventory_item(Inventory& inventory, ObjectHandle item)
{
    const auto found = std::find_if(inventory.items.begin(), inventory.items.end(), [item](auto& entry) {
        return entry.item.template is<ObjectHandle>()
            && entry.item.template as<ObjectHandle>() == item;
    });
    return found == inventory.items.end() ? nullptr : &*found;
}

ObjectHandle equipped_item_handle(const Creature& creature, EquipIndex slot)
{
    auto* item = get_equipped_item(&creature, slot);
    return item ? item->handle() : ObjectHandle{};
}

CommandResult replay_creature_inventory_edits(std::shared_ptr<CreatureInventoryEditBatch> batch,
    ObjectEditDirection direction,
    std::string_view label,
    CommandContext& context)
{
    auto applied = apply_creature_inventory_edits(*batch, direction);
    if (!applied.ok()) {
        return command_edit_result(CommandStatus::failed,
            applied.diagnostic.empty() ? "Creature inventory edit failed" : std::move(applied.diagnostic),
            CommandOutputChannel::error);
    }
    mark_context_dirty(context);
    const bool warning = !applied.diagnostic.empty();
    return command_edit_result(CommandStatus::success,
        warning ? std::move(applied.diagnostic) : std::string{label},
        warning ? CommandOutputChannel::warn : CommandOutputChannel::none);
}
} // namespace

bool can_place_creature_item_in_slot(ObjectHandle item, EquipIndex slot)
{
    if (item.type != ObjectType::item || !valid_equip_index(slot)
        || !kernel::objects().valid(item)) {
        return false;
    }

    const int32_t slot_value = static_cast<int32_t>(slot);
    uint8_t allowed = 0;
    return kernel::runtime().profile_can_equip_items_for_authoring(
               std::span{&item, 1}, std::span{&slot_value, 1}, std::span{&allowed, 1})
        && allowed != 0;
}

std::optional<CreatureInventoryEditBatch> make_creature_inventory_equip_edit(
    ObjectHandle creature_handle, uint32_t inventory_index, EquipIndex slot)
{
    auto* creature = kernel::objects().get<Creature>(creature_handle);
    if (!creature || !valid_equip_index(slot) || inventory_index >= creature->inventory().items.size()) { return std::nullopt; }
    auto* item = inventory_item_ptr(creature->inventory().items[inventory_index]);
    if (!item || !can_place_creature_item_in_slot(item->handle(), slot)) { return std::nullopt; }
    const std::array changes{EquipmentChange{static_cast<int32_t>(slot), equipped_item_handle(*creature, slot), item->handle()}};
    return prepare_equipment_changes(creature_handle, changes);
}

std::optional<CreatureInventoryEditBatch> make_creature_inventory_unequip_edit(
    ObjectHandle creature_handle, EquipIndex slot, InventorySlot cell)
{
    auto* creature = kernel::objects().get<Creature>(creature_handle);
    if (!creature || !valid_equip_index(slot)) { return std::nullopt; }
    const auto item = equipped_item_handle(*creature, slot);
    if (item.type != ObjectType::item) { return std::nullopt; }
    const std::array changes{EquipmentChange{static_cast<int32_t>(slot), item, ObjectHandle{}}};
    const std::array placements{InventoryPlacement{item, cell}};
    return prepare_equipment_changes(creature_handle, changes,
        cell.page == -1 && cell.row == -1 && cell.col == -1 ? std::span<const InventoryPlacement>{} : placements);
}

ObjectEditApplyResult apply_creature_inventory_edits(
    CreatureInventoryEditBatch& batch, ObjectEditDirection direction)
{
    if (batch.changes.empty() && batch.before.inventory == batch.after.inventory) {
        return edit_result(ObjectEditStatus::empty, "Inventory is unchanged");
    }
    const bool reverse = direction == ObjectEditDirection::inverse;
    for (const auto& change : batch.changes) {
        const auto incoming = reverse ? change.before : change.after;
        if (incoming.type != ObjectType::invalid
            && !can_place_creature_item_in_slot(incoming, static_cast<EquipIndex>(change.slot))) {
            return edit_result(ObjectEditStatus::invalid_batch, "Item is incompatible with the equipment slot");
        }
    }
    if (!nw::apply_equipment_changes(batch, reverse)) {
        return edit_result(ObjectEditStatus::stale_value, "Inventory, equipment, or item dimensions changed before the edit was applied");
    }
    const bool notified = batch.changes.empty()
        || kernel::runtime().profile_publish_equipment_changes(batch.creature, batch.changes, reverse);
    ++g_mutation_state.epoch;
    g_mutation_state.kind = batch.changes.empty() ? ObjectMutationKind::properties : ObjectMutationKind::visual;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::detail;
    g_mutation_state.object = batch.creature;
    return {ObjectEditStatus::success, static_cast<uint32_t>(batch.changes.size() + batch.placements.size()),
        notified ? std::string{} : "Equipment committed, but a profile callback failed; see Output"};
}

CommandResult commit_creature_inventory_edits(
    CreatureInventoryEditBatch batch, std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (active_tab
            && active_tab->kind != WorkspaceTabKind::preview
            && active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Creature inventory editing is only available in blueprint preview and area tabs",
                CommandOutputChannel::warn);
        }
    }

    auto state = std::make_shared<CreatureInventoryEditBatch>(std::move(batch));
    auto applied = apply_creature_inventory_edits(*state, ObjectEditDirection::forward);
    if (applied.status == ObjectEditStatus::empty) {
        return command_edit_result(CommandStatus::noop, std::move(applied.diagnostic), CommandOutputChannel::none);
    }
    if (!applied.ok()) {
        const bool internal_failure = applied.status == ObjectEditStatus::failed;
        return command_edit_result(internal_failure ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty() ? "Creature inventory edit rejected" : std::move(applied.diagnostic),
            internal_failure ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(CommandStatus::success, label, CommandOutputChannel::none);
    if (!applied.diagnostic.empty()) {
        result.message = std::move(applied.diagnostic);
        result.output_channel = CommandOutputChannel::warn;
    }
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [state, label](CommandContext& undo_context) {
        return replay_creature_inventory_edits(
            state, ObjectEditDirection::inverse, "Undo " + label, undo_context);
    };
    action->redo = [state = std::move(state), label](CommandContext& redo_context) {
        return replay_creature_inventory_edits(
            state, ObjectEditDirection::forward, "Redo " + label, redo_context);
    };
    result.undo_action = std::move(action);
    return result;
}

namespace {
bool creature_equipment_contains(const Creature& creature, ObjectHandle item) noexcept
{
    return std::any_of(creature.equipment.equips.begin(), creature.equipment.equips.end(),
        [item](const auto& entry) {
            auto* equipped = equip_item_ptr(entry);
            return equipped && equipped->handle() == item;
        });
}

bool item_owner_accepts_inventory(ObjectHandle owner)
{
    if (owner.type != ObjectType::item || !kernel::objects().valid(owner)) {
        return false;
    }
    auto& rt = kernel::runtime();
    Vector<smalls::Value> args;
    args.push_back(make_client_object_arg(rt, owner));
    return call_client_bool_script("nwn1.item", "item_editor_has_inventory", args);
}

Inventory* store_inventory_for(Store& store, StoreInventoryCategory category) noexcept
{
    switch (category) {
    case StoreInventoryCategory::armor:
        return &store.inventory().armor;
    case StoreInventoryCategory::miscellaneous:
        return &store.inventory().miscellaneous;
    case StoreInventoryCategory::potions:
        return &store.inventory().potions;
    case StoreInventoryCategory::rings:
        return &store.inventory().rings;
    case StoreInventoryCategory::weapons:
        return &store.inventory().weapons;
    }
    return nullptr;
}

bool store_contains_item(Store& store, ObjectHandle item) noexcept
{
    const std::array inventories{
        &store.inventory().armor,
        &store.inventory().miscellaneous,
        &store.inventory().potions,
        &store.inventory().rings,
        &store.inventory().weapons,
    };
    return std::ranges::any_of(inventories,
        [item](Inventory* inventory) {
            return find_inventory_item(*inventory, item) != nullptr;
        });
}

ObjectEditApplyResult validate_store_item_placements(
    const StoreItemPlacementState& state, ObjectEditDirection direction)
{
    auto* store = kernel::objects().get<Store>(state.store);
    if (!store || state.rows.empty() || state.rows.size() > 1024) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Store item placement target or batch size is invalid");
    }

    std::array<size_t, 5> additions{};
    for (size_t index = 0; index < state.rows.size(); ++index) {
        const auto& row = state.rows[index];
        auto* inventory = store_inventory_for(*store, row.placement.category);
        auto* item = kernel::objects().get<Item>(row.placement.item);
        const auto* layout = item
            ? kernel::objects().components().find_item_layout(row.placement.item)
            : nullptr;
        if (!inventory || !item || !layout
            || layout->inventory_width <= 0
            || layout->inventory_height <= 0
            || layout->inventory_width > inventory->columns()
            || layout->inventory_height > inventory->rows()
            || row.attached != (direction == ObjectEditDirection::inverse)) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Store item placement row is invalid or stale");
        }
        for (size_t prior = 0; prior < index; ++prior) {
            if (state.rows[prior].placement.item == row.placement.item) {
                return edit_result(ObjectEditStatus::invalid_batch,
                    "Store item placement handles must be unique");
            }
        }

        if (direction == ObjectEditDirection::forward) {
            if (store_contains_item(*store, row.placement.item)) {
                return edit_result(ObjectEditStatus::stale_value,
                    "Store placement requires detached items");
            }
            const size_t category = static_cast<size_t>(row.placement.category);
            ++additions[category];
            if (additions[category]
                > inventory->items.capacity() - inventory->items.size()) {
                return edit_result(ObjectEditStatus::invalid_batch,
                    "Store inventory item capacity would be exceeded");
            }
            continue;
        }

        const auto* entry = find_inventory_item(*inventory, row.placement.item);
        if (!row.position_captured || !entry
            || entry->pos_x != row.pos_x || entry->pos_y != row.pos_y) {
            return edit_result(ObjectEditStatus::stale_value,
                "Placed Store item moved before the edit was applied");
        }
    }
    return edit_result(ObjectEditStatus::success);
}

bool apply_store_item_placement(Store& store,
    StoreItemPlacementRow& row,
    ObjectEditDirection direction)
{
    auto* inventory = store_inventory_for(store, row.placement.category);
    auto* item = kernel::objects().get<Item>(row.placement.item);
    const auto* layout = item
        ? kernel::objects().components().find_item_layout(row.placement.item)
        : nullptr;
    if (!inventory || !item || !layout) {
        return false;
    }

    if (direction == ObjectEditDirection::inverse) {
        if (!inventory->remove_item(item)) {
            return false;
        }
        if (row.page_added && !inventory->remove_empty_trailing_page()) {
            const auto slot = inventory->xy_to_slot(row.pos_x, row.pos_y);
            if (inventory->insert_item(slot.page, slot.row, slot.col,
                    layout->inventory_width, layout->inventory_height)) {
                InventoryItem entry{};
                entry.item = item->handle();
                entry.pos_x = row.pos_x;
                entry.pos_y = row.pos_y;
                inventory->items.emplace_back(std::move(entry));
            }
            return false;
        }
        row.attached = false;
        return true;
    }

    InventorySlot slot;
    bool added_page = false;
    if (row.position_captured) {
        slot = inventory->xy_to_slot(row.pos_x, row.pos_y);
        if (row.page_added) {
            if (slot.page != inventory->pages() || !inventory->add_page()) {
                return false;
            }
            added_page = true;
        }
    } else {
        slot = inventory->find_slot(
            layout->inventory_width, layout->inventory_height);
        if (slot.page < 0) {
            if (!inventory->add_page()) {
                return false;
            }
            added_page = true;
            slot = inventory->find_slot(
                layout->inventory_width, layout->inventory_height);
        }
    }

    if (slot.page < 0 || !inventory->insert_item(slot.page, slot.row, slot.col, layout->inventory_width, layout->inventory_height)) {
        if (added_page) {
            (void)inventory->remove_empty_trailing_page();
        }
        return false;
    }

    const auto [x, y] = inventory->slot_to_xy(slot);
    InventoryItem entry{};
    entry.item = item->handle();
    entry.pos_x = x;
    entry.pos_y = y;
    inventory->items.emplace_back(std::move(entry));
    row.pos_x = x;
    row.pos_y = y;
    row.position_captured = true;
    row.page_added = added_page;
    row.attached = true;
    return true;
}

ObjectEditApplyResult apply_store_item_placements(
    StoreItemPlacementState& state, ObjectEditDirection direction)
{
    auto validation = validate_store_item_placements(state, direction);
    if (!validation.ok()) {
        return validation;
    }

    auto* store = kernel::objects().get<Store>(state.store);
    uint32_t applied_count = 0;
    try {
        for (; applied_count < state.rows.size(); ++applied_count) {
            const size_t index = direction == ObjectEditDirection::forward
                ? applied_count
                : state.rows.size() - 1 - applied_count;
            if (apply_store_item_placement(*store, state.rows[index], direction)) {
                continue;
            }

            const auto rollback_direction = direction == ObjectEditDirection::forward
                ? ObjectEditDirection::inverse
                : ObjectEditDirection::forward;
            bool rollback_ok = true;
            while (applied_count > 0) {
                --applied_count;
                const size_t rollback_index = direction == ObjectEditDirection::forward
                    ? applied_count
                    : state.rows.size() - 1 - applied_count;
                rollback_ok = apply_store_item_placement(
                                  *store, state.rows[rollback_index], rollback_direction)
                    && rollback_ok;
            }
            return edit_result(ObjectEditStatus::failed,
                rollback_ok
                    ? "Store item placement failed; applied rows were rolled back"
                    : "Store item placement and rollback both failed");
        }
    } catch (const std::bad_alloc&) {
        bool rollback_ok = true;
        while (applied_count > 0) {
            --applied_count;
            const size_t rollback_index = direction == ObjectEditDirection::forward
                ? applied_count
                : state.rows.size() - 1 - applied_count;
            const auto rollback_direction = direction == ObjectEditDirection::forward
                ? ObjectEditDirection::inverse
                : ObjectEditDirection::forward;
            rollback_ok = apply_store_item_placement(
                              *store, state.rows[rollback_index], rollback_direction)
                && rollback_ok;
        }
        return edit_result(ObjectEditStatus::failed,
            rollback_ok
                ? "Store item placement allocation failed; applied rows were rolled back"
                : "Store item placement allocation and rollback both failed");
    }

    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::structure;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
    g_mutation_state.object = state.store;
    return {ObjectEditStatus::success, applied_count, {}};
}

ObjectEditApplyResult validate_item_placements(
    const ItemPlacementState& state, ObjectEditDirection direction)
{
    if (state.rows.empty()) {
        return edit_result(ObjectEditStatus::empty, "Item placement batch is empty");
    }
    auto* creature = state.owner.type == ObjectType::creature
        ? kernel::objects().get<Creature>(state.owner)
        : nullptr;
    auto* item_owner = state.owner.type == ObjectType::item
        ? kernel::objects().get<Item>(state.owner)
        : nullptr;
    auto* placeable = state.owner.type == ObjectType::placeable
        ? kernel::objects().get<Placeable>(state.owner)
        : nullptr;
    Inventory* owner_inventory = nullptr;
    if (state.owner.type == ObjectType::creature && creature) {
        owner_inventory = &creature->inventory();
    } else if (state.owner.type == ObjectType::item && item_owner) {
        owner_inventory = &item_owner->inventory();
    } else if (state.owner.type == ObjectType::placeable && placeable) {
        owner_inventory = &placeable->inventory();
    }
    if (!owner_inventory) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Item placement owner is invalid or stale");
    }
    if (direction == ObjectEditDirection::forward && item_owner
        && !item_owner_accepts_inventory(state.owner)) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Item placement owner does not expose an inventory through Smalls policy");
    }

    auto& inventory = *owner_inventory;
    size_t inventory_additions = 0;
    auto occupancy = inventory.inventory_bitset;
    std::array<bool, 18> equipment_targets{};

    for (size_t index = 0; index < state.rows.size(); ++index) {
        const auto& row = state.rows[index];
        const auto& placement = row.placement;
        auto* item = kernel::objects().get<Item>(placement.item);
        const auto* layout = item
            ? kernel::objects().components().find_item_layout(placement.item)
            : nullptr;
        if (!item || placement.item.type != ObjectType::item || !layout
            || layout->inventory_width <= 0 || layout->inventory_height <= 0
            || row.attached != (direction == ObjectEditDirection::inverse)) {
            return edit_result(ObjectEditStatus::invalid_batch,
                "Item placement row is invalid or stale");
        }
        for (size_t prior = 0; prior < index; ++prior) {
            if (state.rows[prior].placement.item == placement.item) {
                return edit_result(ObjectEditStatus::invalid_batch,
                    "Item placement handles must be unique");
            }
        }

        auto* inventory_entry = find_inventory_item(inventory, placement.item);
        const bool equipped = creature && creature_equipment_contains(*creature, placement.item);
        if (direction == ObjectEditDirection::forward) {
            if (inventory_entry || equipped) {
                return edit_result(ObjectEditStatus::stale_value,
                    "Item placement requires detached items");
            }
        }

        switch (placement.target) {
        case ItemPlacementTarget::inventory: {
            if (placement.page < 0 || placement.page >= inventory.pages()
                || placement.row < layout->inventory_height - 1
                || placement.row >= inventory.rows()
                || placement.column < 0
                || placement.column + layout->inventory_width > inventory.columns()) {
                return edit_result(ObjectEditStatus::invalid_batch,
                    "Inventory placement is outside the live grid");
            }
            const auto [x, y] = inventory.slot_to_xy(
                {placement.page, placement.row, placement.column});
            if (direction == ObjectEditDirection::inverse) {
                if (!inventory_entry || inventory_entry->pos_x != x
                    || inventory_entry->pos_y != y) {
                    return edit_result(ObjectEditStatus::stale_value,
                        "Placed inventory item moved before the edit was applied");
                }
                break;
            }

            for (int r = placement.row;
                r > placement.row - layout->inventory_height; --r) {
                for (int c = placement.column;
                    c < placement.column + layout->inventory_width; ++c) {
                    const size_t slot = static_cast<size_t>(r * inventory.columns() + c);
                    if (occupancy[static_cast<size_t>(placement.page)].test(slot)) {
                        return edit_result(ObjectEditStatus::stale_value,
                            "Inventory placement overlaps an occupied cell");
                    }
                    occupancy[static_cast<size_t>(placement.page)].set(slot);
                }
            }
            ++inventory_additions;
        } break;
        case ItemPlacementTarget::equipment: {
            if (!creature || !valid_equip_index(placement.slot)) {
                return edit_result(ObjectEditStatus::invalid_batch,
                    "Equipment placement requires a Creature owner and valid slot");
            }
            const size_t slot = static_cast<size_t>(placement.slot);
            if (equipment_targets[slot]) {
                return edit_result(ObjectEditStatus::invalid_batch,
                    "Creature equipment placement slots must be unique");
            }
            equipment_targets[slot] = true;
            if (direction == ObjectEditDirection::inverse) {
                if (equipped_item_handle(*creature, placement.slot) != placement.item) {
                    return edit_result(ObjectEditStatus::stale_value,
                        "Placed Creature equipment changed before the edit was applied");
                }
                break;
            }
            if (get_equipped_item(creature, placement.slot)
                || !can_place_creature_item_in_slot(placement.item, placement.slot)) {
                return edit_result(ObjectEditStatus::stale_value,
                    "Creature equipment placement is occupied or incompatible");
            }
        } break;
        default:
            return edit_result(ObjectEditStatus::invalid_batch,
                "Item placement target is invalid");
        }
    }

    if (direction == ObjectEditDirection::forward
        && inventory_additions > inventory.items.capacity() - inventory.items.size()) {
        return edit_result(ObjectEditStatus::invalid_batch,
            "Inventory item capacity would be exceeded");
    }
    if (direction == ObjectEditDirection::forward) {
        const auto has_available_slot = [&](int width, int height) {
            for (int page = 0; page < inventory.pages(); ++page) {
                for (int row = inventory.rows() - 1; row >= height - 1; --row) {
                    for (int column = 0; column + width <= inventory.columns(); ++column) {
                        bool available = true;
                        for (int r = row; available && r > row - height; --r) {
                            for (int c = column; c < column + width; ++c) {
                                const size_t slot = static_cast<size_t>(
                                    r * inventory.columns() + c);
                                if (occupancy[static_cast<size_t>(page)].test(slot)) {
                                    available = false;
                                    break;
                                }
                            }
                        }
                        if (available) {
                            return true;
                        }
                    }
                }
            }
            return false;
        };
        for (const auto& row : state.rows) {
            if (row.placement.target != ItemPlacementTarget::equipment) {
                continue;
            }
            const auto* layout = kernel::objects().components().find_item_layout(
                row.placement.item);
            if (!layout
                || !has_available_slot(
                    layout->inventory_width, layout->inventory_height)) {
                return edit_result(ObjectEditStatus::stale_value,
                    "Creature equipment placement cannot be undone with the final inventory occupancy");
            }
        }
    }
    return edit_result(ObjectEditStatus::success);
}

bool apply_item_placement(ObjectHandle owner,
    ItemPlacementRow& row,
    ObjectEditDirection direction)
{
    auto* creature = owner.type == ObjectType::creature
        ? kernel::objects().get<Creature>(owner)
        : nullptr;
    auto* item_owner = owner.type == ObjectType::item
        ? kernel::objects().get<Item>(owner)
        : nullptr;
    auto* placeable = owner.type == ObjectType::placeable
        ? kernel::objects().get<Placeable>(owner)
        : nullptr;
    Inventory* owner_inventory = nullptr;
    if (owner.type == ObjectType::creature && creature) {
        owner_inventory = &creature->inventory();
    } else if (owner.type == ObjectType::item && item_owner) {
        owner_inventory = &item_owner->inventory();
    } else if (owner.type == ObjectType::placeable && placeable) {
        owner_inventory = &placeable->inventory();
    }
    auto* item = kernel::objects().get<Item>(row.placement.item);
    const auto* layout = item
        ? kernel::objects().components().find_item_layout(row.placement.item)
        : nullptr;
    if (!owner_inventory || !item || !layout) {
        return false;
    }

    const bool attach = direction == ObjectEditDirection::forward;
    if (row.placement.target == ItemPlacementTarget::inventory) {
        auto& inventory = *owner_inventory;
        if (attach) {
            if (!inventory.insert_item(row.placement.page,
                    row.placement.row,
                    row.placement.column,
                    layout->inventory_width,
                    layout->inventory_height)) {
                return false;
            }
            const auto [x, y] = inventory.slot_to_xy(
                {row.placement.page, row.placement.row, row.placement.column});
            InventoryItem entry{};
            entry.item = item->handle();
            entry.pos_x = x;
            entry.pos_y = y;
            inventory.items.emplace_back(std::move(entry));
            row.attached = true;
            return true;
        }
        if (!inventory.remove_item(item)) {
            return false;
        }
        row.attached = false;
        return true;
    }

    if (!creature) {
        return false;
    }
    if (attach) {
        if (!apply_authoring_equip(*creature, *item, row.placement.slot)) {
            return false;
        }
        row.attached = true;
        return true;
    }

    if (!apply_authoring_unequip(*creature, *item, row.placement.slot)) {
        return false;
    }
    if (!creature->inventory().remove_item(item)) {
        (void)apply_authoring_equip(*creature, *item, row.placement.slot);
        return false;
    }
    row.attached = false;
    return true;
}

ObjectEditApplyResult apply_item_placements(
    ItemPlacementState& state, ObjectEditDirection direction)
{
    auto validation = validate_item_placements(state, direction);
    if (!validation.ok()) {
        return validation;
    }

    uint32_t applied_count = 0;
    for (; applied_count < state.rows.size(); ++applied_count) {
        const size_t index = direction == ObjectEditDirection::forward
            ? applied_count
            : state.rows.size() - 1 - applied_count;
        if (apply_item_placement(state.owner, state.rows[index], direction)) {
            continue;
        }

        const auto rollback_direction = direction == ObjectEditDirection::forward
            ? ObjectEditDirection::inverse
            : ObjectEditDirection::forward;
        bool rollback_ok = true;
        while (applied_count > 0) {
            --applied_count;
            const size_t rollback_index = direction == ObjectEditDirection::forward
                ? applied_count
                : state.rows.size() - 1 - applied_count;
            rollback_ok = apply_item_placement(
                              state.owner, state.rows[rollback_index], rollback_direction)
                && rollback_ok;
        }
        return edit_result(ObjectEditStatus::failed,
            rollback_ok
                ? "Item placement failed; applied rows were rolled back"
                : "Item placement and rollback both failed");
    }

    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::visual;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::detail;
    g_mutation_state.object = state.owner;
    return {ObjectEditStatus::success, applied_count, {}};
}

CommandResult replay_item_placements(
    const std::shared_ptr<ItemPlacementState>& state,
    ObjectEditDirection direction,
    std::string_view label,
    CommandContext& context)
{
    auto applied = apply_item_placements(*state, direction);
    if (!applied.ok()) {
        return command_edit_result(CommandStatus::failed,
            applied.diagnostic.empty()
                ? "Item placement failed"
                : std::move(applied.diagnostic),
            CommandOutputChannel::error);
    }
    mark_context_dirty(context);
    return command_edit_result(
        CommandStatus::success, std::string{label}, CommandOutputChannel::none);
}

CommandResult replay_store_item_placements(
    const std::shared_ptr<StoreItemPlacementState>& state,
    ObjectEditDirection direction,
    std::string_view label,
    CommandContext& context)
{
    auto applied = apply_store_item_placements(*state, direction);
    if (!applied.ok()) {
        return command_edit_result(CommandStatus::failed,
            applied.diagnostic.empty()
                ? "Store item placement failed"
                : std::move(applied.diagnostic),
            CommandOutputChannel::error);
    }
    mark_context_dirty(context);
    return command_edit_result(
        CommandStatus::success, std::string{label}, CommandOutputChannel::none);
}
} // namespace

CommandResult place_items(ObjectHandle owner,
    std::span<const ItemPlacement> placements,
    std::string label,
    CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    auto state = std::make_shared<ItemPlacementState>();
    state->owner = owner;
    state->rows.reserve(placements.size());
    for (const auto& placement : placements) {
        state->rows.push_back({placement, false});
    }

    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (active_tab
            && active_tab->kind != WorkspaceTabKind::preview
            && active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Item placement is only available in blueprint preview and area tabs",
                CommandOutputChannel::warn);
        }
    }

    auto applied = apply_item_placements(*state, ObjectEditDirection::forward);
    if (applied.status == ObjectEditStatus::empty) {
        return command_edit_result(
            CommandStatus::noop, std::move(applied.diagnostic), CommandOutputChannel::none);
    }
    if (!applied.ok()) {
        const bool internal_failure = applied.status == ObjectEditStatus::failed;
        return command_edit_result(
            internal_failure ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty()
                ? "Item placement rejected"
                : std::move(applied.diagnostic),
            internal_failure ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(
        CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [state, label](CommandContext& undo_context) {
        return replay_item_placements(
            state, ObjectEditDirection::inverse, "Undo " + label, undo_context);
    };
    action->redo = [state = std::move(state), label](CommandContext& redo_context) {
        return replay_item_placements(
            state, ObjectEditDirection::forward, "Redo " + label, redo_context);
    };
    result.undo_action = std::move(action);
    return result;
}

CommandResult place_store_items(ObjectHandle store,
    std::span<const StoreItemPlacement> placements,
    std::string label,
    CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    auto state = std::make_shared<StoreItemPlacementState>();
    state->store = store;
    state->rows.reserve(placements.size());
    for (const auto& placement : placements) {
        state->rows.push_back({.placement = placement});
    }

    if (context.workspace) {
        const auto* active_tab = context.workspace->active_tab();
        if (active_tab
            && active_tab->kind != WorkspaceTabKind::preview
            && active_tab->kind != WorkspaceTabKind::area) {
            return command_edit_result(CommandStatus::rejected,
                "Store item placement is only available in blueprint preview and area tabs",
                CommandOutputChannel::warn);
        }
    }

    auto applied = apply_store_item_placements(
        *state, ObjectEditDirection::forward);
    if (applied.status == ObjectEditStatus::empty) {
        return command_edit_result(
            CommandStatus::noop, std::move(applied.diagnostic), CommandOutputChannel::none);
    }
    if (!applied.ok()) {
        const bool internal_failure = applied.status == ObjectEditStatus::failed;
        return command_edit_result(
            internal_failure ? CommandStatus::failed : CommandStatus::rejected,
            applied.diagnostic.empty()
                ? "Store item placement rejected"
                : std::move(applied.diagnostic),
            internal_failure ? CommandOutputChannel::error : CommandOutputChannel::warn);
    }

    mark_context_dirty(context);
    CommandResult result = command_edit_result(
        CommandStatus::success, label, CommandOutputChannel::none);
    auto action = std::make_shared<CommandUndoAction>();
    action->label = label;
    action->undo = [state, label](CommandContext& undo_context) {
        return replay_store_item_placements(
            state, ObjectEditDirection::inverse, "Undo " + label, undo_context);
    };
    action->redo = [state = std::move(state), label](CommandContext& redo_context) {
        return replay_store_item_placements(
            state, ObjectEditDirection::forward, "Redo " + label, redo_context);
    };
    result.undo_action = std::move(action);
    return result;
}

CommandResult place_creature_items(ObjectHandle creature,
    std::span<const CreatureItemPlacement> placements,
    std::string label,
    CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    return place_items(creature, placements, std::move(label), context);
}

namespace {
std::array<Inventory*, 5> removal_inventories(ObjectHandle owner)
{
    switch (owner.type) {
    case ObjectType::creature:
        if (auto* object = kernel::objects().get<Creature>(owner)) { return {&object->inventory()}; }
        break;
    case ObjectType::item:
        if (auto* object = kernel::objects().get<Item>(owner)) { return {&object->inventory()}; }
        break;
    case ObjectType::placeable:
        if (auto* object = kernel::objects().get<Placeable>(owner)) { return {&object->inventory()}; }
        break;
    case ObjectType::store:
        if (auto* object = kernel::objects().get<Store>(owner)) {
            auto& inventories = object->inventory();
            return {&inventories.armor, &inventories.miscellaneous, &inventories.potions,
                &inventories.rings, &inventories.weapons};
        }
        break;
    default:
        break;
    }
    return {};
}

struct InventoryRemovalSnapshot {
    size_t category = 0;
    int rows = 0;
    int columns = 0;
    std::vector<InventoryItem> before;
    std::vector<InventoryItem> after;
    std::vector<std::pair<int32_t, int32_t>> footprints;
    std::vector<Inventory::Storage> before_occupancy;
    std::vector<Inventory::Storage> after_occupancy;
};

struct InventoryRemovalState {
    ObjectHandle owner{};
    uint64_t generation = 0;
    std::vector<ObjectHandle> items;
    std::vector<InventoryRemovalSnapshot> inventories;
    bool detached = false;

    ~InventoryRemovalState()
    {
        if (!detached || kernel::services().generation() != generation) { return; }
        auto* objects = kernel::services().get_mut<ObjectManager>();
        if (!objects) { return; }
        for (const auto item : items) {
            if (objects->valid(item)) { objects->destroy(item); }
        }
    }
};

bool same_inventory_entry(const InventoryItem& lhs, const InventoryItem& rhs)
{
    return lhs.item == rhs.item && lhs.pos_x == rhs.pos_x
        && lhs.pos_y == rhs.pos_y && lhs.infinite == rhs.infinite;
}

// Imported inventories may overlap footprints. Clear removed footprints first,
// then retain every surviving footprint, including cells shared with a removal.
bool update_removal_occupancy(const Inventory& inventory, const InventoryItem& entry,
    std::vector<Inventory::Storage>& occupancy, bool occupied)
{
    const auto* item = inventory_item_ptr(entry);
    const auto* layout = item
        ? kernel::objects().components().find_item_layout(item->handle())
        : nullptr;
    const auto slot = inventory.xy_to_slot(entry.pos_x, entry.pos_y);
    if (!layout || layout->inventory_width <= 0 || layout->inventory_height <= 0
        || slot.page < 0 || static_cast<size_t>(slot.page) >= occupancy.size()
        || slot.row < layout->inventory_height - 1 || slot.row >= inventory.rows()
        || slot.col < 0 || layout->inventory_width > inventory.columns()
        || slot.col > inventory.columns() - layout->inventory_width) { return false; }
    for (int row = slot.row; row > slot.row - layout->inventory_height; --row) {
        for (int column = slot.col; column < slot.col + layout->inventory_width; ++column) {
            occupancy[slot.page].set(static_cast<size_t>(row * inventory.columns() + column), occupied);
        }
    }
    return true;
}

ObjectEditApplyResult prepare_inventory_removals(InventoryRemovalState& state)
{
    const auto inventories = removal_inventories(state.owner);
    if (!inventories[0]) {
        return edit_result(ObjectEditStatus::invalid_batch, "Inventory removal owner is invalid");
    }
    std::ranges::sort(state.items);
    if (std::adjacent_find(state.items.begin(), state.items.end()) != state.items.end()) {
        return edit_result(ObjectEditStatus::invalid_batch, "Inventory removal Items must be unique");
    }
    std::vector<uint32_t> memberships(state.items.size(), 0);
    for (size_t category = 0; category < inventories.size(); ++category) {
        const auto* inventory = inventories[category];
        if (!inventory) { continue; }
        std::vector<size_t> removed;
        for (size_t index = 0; index < inventory->items.size(); ++index) {
            const auto* item = inventory_item_ptr(inventory->items[index]);
            if (!item) { continue; }
            const auto found = std::lower_bound(state.items.begin(), state.items.end(), item->handle());
            if (found != state.items.end() && *found == item->handle()) {
                ++memberships[static_cast<size_t>(found - state.items.begin())];
                removed.push_back(index);
            }
        }
        if (removed.empty()) { continue; }
        if (inventory->rows() <= 0 || inventory->rows() > Inventory::max_rows
            || inventory->columns() <= 0 || inventory->columns() > Inventory::max_columns
            || inventory->pages() <= 0 || inventory->pages() > UINT8_MAX
            || inventory->inventory_bitset.size() != static_cast<size_t>(inventory->pages())) {
            return edit_result(ObjectEditStatus::invalid_batch, "Inventory removal grid is invalid");
        }
        InventoryRemovalSnapshot snapshot;
        snapshot.category = category;
        snapshot.rows = inventory->rows();
        snapshot.columns = inventory->columns();
        snapshot.before.assign(inventory->items.begin(), inventory->items.end());
        snapshot.footprints.reserve(snapshot.before.size());
        for (const auto& entry : snapshot.before) {
            const auto* item = inventory_item_ptr(entry);
            const auto* layout = item ? kernel::objects().components().find_item_layout(item->handle()) : nullptr;
            if (!layout) {
                return edit_result(ObjectEditStatus::invalid_batch, "Inventory contains an unavailable Item or footprint");
            }
            snapshot.footprints.emplace_back(layout->inventory_width, layout->inventory_height);
        }
        snapshot.before_occupancy = inventory->inventory_bitset;
        snapshot.after_occupancy = snapshot.before_occupancy;
        snapshot.after.reserve(snapshot.before.size() - removed.size());
        for (const auto index : removed) {
            if (!update_removal_occupancy(*inventory, snapshot.before[index], snapshot.after_occupancy, false)) {
                return edit_result(ObjectEditStatus::invalid_batch, "Removed Item has an invalid inventory footprint");
            }
        }
        size_t removed_index = 0;
        for (size_t index = 0; index < snapshot.before.size(); ++index) {
            if (removed_index < removed.size() && removed[removed_index] == index) {
                ++removed_index;
                continue;
            }
            const auto& entry = snapshot.before[index];
            if (!update_removal_occupancy(*inventory, entry, snapshot.after_occupancy, true)) {
                return edit_result(ObjectEditStatus::invalid_batch, "Surviving Item has an invalid inventory footprint");
            }
            snapshot.after.push_back(entry);
        }
        state.inventories.push_back(std::move(snapshot));
    }
    if (std::ranges::any_of(memberships, [](uint32_t count) { return count != 1; })) {
        return edit_result(ObjectEditStatus::stale_value, "Inventory removal requires unique live membership in the selected owner");
    }
    return edit_result(ObjectEditStatus::success);
}

CommandResult replay_inventory_removals(InventoryRemovalState& state,
    bool remove, std::string_view label, CommandContext& context)
{
    auto result = command_edit_result(CommandStatus::success, std::string{label}, CommandOutputChannel::none);
    const auto reject = [] {
        return command_edit_result(CommandStatus::rejected,
            "Inventory removal is stale; owner, Items or inventory changed", CommandOutputChannel::warn);
    };
    if (state.generation != kernel::services().generation() || state.detached == remove) { return reject(); }
    const auto inventories = removal_inventories(state.owner);
    if (!inventories[0]) { return reject(); }
    for (const auto item : state.items) {
        if (!kernel::objects().valid(item)) { return reject(); }
    }
    for (const auto& snapshot : state.inventories) {
        const auto* inventory = inventories[snapshot.category];
        const auto& expected = remove ? snapshot.before : snapshot.after;
        const auto& occupancy = remove ? snapshot.before_occupancy : snapshot.after_occupancy;
        if (!inventory || inventory->rows() != snapshot.rows || inventory->columns() != snapshot.columns
            || inventory->pages() != static_cast<int>(occupancy.size())
            || inventory->inventory_bitset != occupancy
            || snapshot.before.size() > inventory->items.capacity()
            || !std::ranges::equal(inventory->items, expected, same_inventory_entry)) { return reject(); }
        for (size_t index = 0; index < snapshot.before.size(); ++index) {
            const auto* item = inventory_item_ptr(snapshot.before[index]);
            const auto* layout = item ? kernel::objects().components().find_item_layout(item->handle()) : nullptr;
            if (!layout || snapshot.footprints[index] != std::pair{layout->inventory_width, layout->inventory_height}) { return reject(); }
        }
    }
    // All allocation and validation precedes publication. FixedVector capacity and
    // occupancy sizes are unchanged; these entry copies cannot throw.
    static_assert(std::is_nothrow_copy_constructible_v<InventoryItem>);
    for (const auto& snapshot : state.inventories) {
        auto& inventory = *inventories[snapshot.category];
        const auto& replacement = remove ? snapshot.after : snapshot.before;
        const auto& occupancy = remove ? snapshot.after_occupancy : snapshot.before_occupancy;
        inventory.items.clear();
        for (const auto& entry : replacement) {
            inventory.items.push_back(entry);
        }
        std::copy(occupancy.begin(), occupancy.end(), inventory.inventory_bitset.begin());
    }
    state.detached = remove;
    ++g_mutation_state.epoch;
    g_mutation_state.kind = ObjectMutationKind::properties;
    g_mutation_state.visual_kind = ObjectVisualMutationKind::none;
    g_mutation_state.object = state.owner;
    mark_context_dirty(context);
    return result;
}
} // namespace

CommandResult remove_inventory_items(ObjectHandle owner, std::span<const ObjectHandle> items,
    std::string label, CommandContext& context)
{
    if (context.workspace && context.workspace->read_only) { return {CommandStatus::rejected, "Read only — authoring is not available in this milestone", CommandOutputChannel::warn}; }
    if (items.empty()) {
        return command_edit_result(CommandStatus::noop, "No inventory Items selected", CommandOutputChannel::none);
    }
    if (items.size() > 1024) {
        return command_edit_result(CommandStatus::rejected, "Inventory removal batch exceeds 1,024 Items", CommandOutputChannel::warn);
    }
    if (context.workspace) {
        const auto* tab = context.workspace->active_tab();
        if (!tab || (tab->kind != WorkspaceTabKind::preview && tab->kind != WorkspaceTabKind::area)) {
            return command_edit_result(CommandStatus::rejected,
                "Inventory removal requires a blueprint preview or area tab", CommandOutputChannel::warn);
        }
    }
    try {
        auto state = std::make_shared<InventoryRemovalState>();
        state->owner = owner;
        state->generation = kernel::services().generation();
        state->items.assign(items.begin(), items.end());
        const auto prepared = prepare_inventory_removals(*state);
        if (!prepared.ok()) {
            return command_edit_result(CommandStatus::rejected, prepared.diagnostic, CommandOutputChannel::warn);
        }
        auto action = std::make_shared<CommandUndoAction>();
        action->label = label;
        action->undo = [state, label](CommandContext& undo_context) {
            return replay_inventory_removals(*state, false, "Undo " + label, undo_context);
        };
        action->redo = [state, label](CommandContext& redo_context) {
            return replay_inventory_removals(*state, true, "Redo " + label, redo_context);
        };
        auto result = replay_inventory_removals(*state, true, label, context);
        if (result.ok()) { result.undo_action = std::move(action); }
        return result;
    } catch (const std::bad_alloc&) {
        return command_edit_result(CommandStatus::failed, "Inventory removal allocation failed", CommandOutputChannel::error);
    } catch (const std::length_error&) {
        return command_edit_result(CommandStatus::failed, "Inventory removal exceeds container capacity", CommandOutputChannel::error);
    }
}

} // namespace nw::toolset
