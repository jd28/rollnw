#include "InventoryPlacements.hpp"

#include "../kernel/Kernel.hpp"
#include "../util/error_context.hpp"
#include "Creature.hpp"
#include "Item.hpp"
#include "ObjectManager.hpp"
#include "Placeable.hpp"
#include "Store.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace nw {
namespace {
const Inventory& inventory(ObjectHandle owner)
{
    require_with_context(owner.type == ObjectType::creature || owner.type == ObjectType::item || owner.type == ObjectType::placeable,
        "Unsupported inventory grid owner type");
    const auto* object = kernel::objects().get_object_base(owner);
    require_with_context(object && object->handle() == owner, "Inventory owner is stale");
    const auto* grid = kernel::objects().components().find_inventory(*object);
    require_with_context(grid && grid->rows() > 0 && grid->rows() <= Inventory::max_rows
            && grid->columns() > 0 && grid->columns() <= Inventory::max_columns
            && grid->pages() > 0
            && grid->inventory_bitset.size() == static_cast<size_t>(grid->pages()),
        "Inventory grid dimensions or occupancy capacity is invalid");
    return *grid;
}

const Equips* creature_equips(ObjectHandle owner)
{
    if (owner.type != ObjectType::creature) { return nullptr; }
    const auto* creature = kernel::objects().get<Creature>(owner);
    require_with_context(creature && creature->handle() == owner, "Inventory owner is stale");
    return &creature->equipment;
}
}

bool capture_inventory_placements(std::span<const InventoryPlacementTarget> input,
    std::span<InventoryPlacementAssignment> output, std::string& error)
{
    ERRARE("[objects/inventory] capture {} placements", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= inventory_placement_rows_limit && output.size() == input.size(),
            "Invalid inventory placement capture capacity");
        std::array<InventoryPlacementAssignment, inventory_placement_rows_limit> staged;
        std::array<ObjectHandle, inventory_placement_owners_limit> owners;
        size_t owner_count = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& target = input[i];
            ERRARE("[objects/inventory] row={} owner={} item={}", i, target.owner.to_ull(), target.item.to_ull());
            require_with_context(std::ranges::none_of(input.first(i), [&](const auto& prior) { return prior.item == target.item; }),
                "Repeated inventory placement item");
            auto used = std::span{owners}.first(owner_count);
            if (std::ranges::find(used, target.owner) == used.end()) {
                require_with_context(owner_count < owners.size(), "Inventory placement owner count exceeds 16");
                owners[owner_count++] = target.owner;
            }
            const auto& grid = inventory(target.owner);
            const auto* equips = creature_equips(target.owner);
            require_with_context(target.item.type == ObjectType::item && kernel::objects().valid(target.item),
                "Inventory item is stale or has the wrong type");
            const InventoryItem* found = nullptr;
            for (const auto& row : grid.items) {
                if (!row.item.is<ObjectHandle>() || row.item.as<ObjectHandle>() != target.item) { continue; }
                require_with_context(!found, "Inventory item has duplicate membership");
                found = &row;
            }
            uint8_t equip_slot = inventory_slot_grid;
            if (equips) {
                for (size_t s = 0; s < equips->equips.size(); ++s) {
                    const auto& eq = equips->equips[s];
                    if (!eq.is<ObjectHandle>() || eq.as<ObjectHandle>() != target.item) { continue; }
                    require_with_context(!found && equip_slot == inventory_slot_grid, "Inventory item has duplicate membership");
                    equip_slot = static_cast<uint8_t>(s);
                }
            }
            require_with_context(found || equip_slot < 18, "Item is not a member of the requested inventory");
            const auto* layout = kernel::objects().components().find_item_layout(target.item);
            require_with_context(layout && layout->inventory_width > 0 && layout->inventory_width <= grid.columns()
                    && layout->inventory_height > 0 && layout->inventory_height <= grid.rows(),
                "Inventory profile footprint is outside the grid");
            InventoryPosition position{};
            if (found) {
                const auto slot = grid.xy_to_slot(found->pos_x, found->pos_y);
                require_with_context(slot.page >= 0 && slot.page < grid.pages()
                        && slot.row >= layout->inventory_height - 1 && slot.row < grid.rows()
                        && slot.col >= 0 && slot.col <= grid.columns() - layout->inventory_width,
                    "Inventory placement or profile footprint is outside the grid");
                position = {found->pos_x, found->pos_y, inventory_slot_grid};
            } else {
                position = {0, 0, equip_slot};
            }
            staged[i] = {target, position, position};
        }
        std::ranges::copy(std::span{staged}.first(input.size()), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

PreparedInventoryPlacements::Owner::Owner(ObjectHandle owner, const Inventory& source, const Equips* equips)
    : handle{owner}
    , after{source.pages(), source.rows(), source.columns()}
    , before{source.items.begin(), source.items.end()}
    , occupancy{source.inventory_bitset}
    , has_equips{equips != nullptr}
    , growable{source.growable_}
{
    footprints.reserve(before.size() + (equips ? 18 : 0));
    for (const auto& row : before) {
        after.items.push_back(row);
    }
    if (equips) {
        before_equips = equips->equips;
        after_equips = equips->equips;
        before_equip_version = equips->equip_version;
    }
}

PreparedInventoryPlacements::PreparedInventoryPlacements(PreparedInventoryPlacements&& other) noexcept
    : owners_{std::move(other.owners_)}
    , generation_{std::exchange(other.generation_, 0)}
{
}
PreparedInventoryPlacements& PreparedInventoryPlacements::operator=(PreparedInventoryPlacements&& other) noexcept
{
    if (this != &other) {
        owners_ = std::move(other.owners_);
        generation_ = std::exchange(other.generation_, 0);
    }
    return *this;
}

bool prepare_inventory_placements(std::span<const InventoryPlacementAssignment> input,
    uint64_t service_generation, PreparedInventoryPlacements& output, std::string& error, FieldEditFailure* failure)
{
    ERRARE("[objects/inventory] prepare {} placements", input.size());
    error.clear();
    auto reason = FieldEditFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        reason = FieldEditFailure::capacity;
        require_with_context(input.size() <= inventory_placement_rows_limit, "Inventory placement batch exceeds 128 rows");
        reason = FieldEditFailure::target_changed;
        require_with_context(service_generation && service_generation == kernel::services().generation(), "Inventory service generation changed");
        std::array<InventoryPlacementTarget, inventory_placement_rows_limit> targets;
        std::array<InventoryPlacementAssignment, inventory_placement_rows_limit> captured;
        for (size_t i = 0; i < input.size(); ++i) {
            require_with_context(input[i].expected.valid() && input[i].desired.valid(), "Inventory position is invalid");
            if (input[i].expected.equipped() || input[i].desired.equipped()) {
                require_with_context(input[i].target.owner.type == ObjectType::creature, "Equipment slots require a Creature owner");
            }
            targets[i] = input[i].target;
        }
        require_with_context(capture_inventory_placements(std::span{targets}.first(input.size()), std::span{captured}.first(input.size()), error), error);
        PreparedInventoryPlacements staged;
        staged.owners_.reserve(std::min(input.size(), inventory_placement_owners_limit));
        struct Index {
            size_t owner, footprint;
            size_t inventory_index; // SIZE_MAX if expected.equipped()
        };
        std::array<Index, inventory_placement_rows_limit> indices;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[objects/inventory] prepare row={} owner={} item={}", i, row.target.owner.to_ull(), row.target.item.to_ull());
            reason = FieldEditFailure::value_changed;
            require_with_context(row.expected == captured[i].expected, "Inventory source position changed");
            reason = FieldEditFailure::target_changed;
            auto owner = std::ranges::find(staged.owners_, row.target.owner, &PreparedInventoryPlacements::Owner::handle);
            if (owner == staged.owners_.end()) {
                const auto& source = inventory(row.target.owner);
                const auto* equips = creature_equips(row.target.owner);
                auto& added = staged.owners_.emplace_back(row.target.owner, source, equips);
                std::vector<ObjectHandle> items;
                items.reserve(added.before.size() + 18);
                for (const auto& member : added.before) {
                    require_with_context(member.item.is<ObjectHandle>(), "Inventory contains unresolved blueprint items");
                    const auto handle = member.item.as<ObjectHandle>();
                    require_with_context(handle != row.target.owner && handle.type == ObjectType::item && kernel::objects().valid(handle), "Inventory contains a stale or self-owned item");
                    const auto* layout = kernel::objects().components().find_item_layout(handle);
                    const auto slot = added.after.xy_to_slot(member.pos_x, member.pos_y);
                    require_with_context(layout && layout->inventory_width > 0 && layout->inventory_width <= source.columns()
                            && layout->inventory_height > 0 && layout->inventory_height <= source.rows()
                            && slot.page >= 0 && slot.page < source.pages() && slot.row >= layout->inventory_height - 1
                            && slot.row < source.rows() && slot.col >= 0 && slot.col <= source.columns() - layout->inventory_width,
                        "Inventory member footprint or position is invalid");
                    require_with_context(added.after.insert_item(slot.page, slot.row, slot.col, layout->inventory_width, layout->inventory_height), "Existing inventory items overlap");
                    added.footprints.push_back({handle, layout->inventory_width, layout->inventory_height});
                    items.push_back(handle);
                }
                if (equips) {
                    for (const auto& eq : added.before_equips) {
                        if (eq.empty()) { continue; }
                        require_with_context(eq.is<ObjectHandle>(), "Equipment contains unresolved blueprint items");
                        const auto handle = eq.as<ObjectHandle>();
                        require_with_context(handle != row.target.owner && handle.type == ObjectType::item && kernel::objects().valid(handle), "Equipment contains a stale or self-owned item");
                        const auto* layout = kernel::objects().components().find_item_layout(handle);
                        require_with_context(layout && layout->inventory_width > 0 && layout->inventory_width <= source.columns()
                                && layout->inventory_height > 0 && layout->inventory_height <= source.rows(),
                            "Equipped item footprint is invalid");
                        added.footprints.push_back({handle, layout->inventory_width, layout->inventory_height});
                        items.push_back(handle);
                    }
                }
                std::ranges::sort(items);
                require_with_context(std::adjacent_find(items.begin(), items.end()) == items.end(), "Inventory contains duplicate item membership");
                require_with_context(added.after.inventory_bitset == added.occupancy, "Inventory occupancy differs from its item rows");
                owner = std::prev(staged.owners_.end());
            }
            const auto member = std::ranges::find(owner->footprints, row.target.item, &PreparedInventoryPlacements::Footprint::item);
            require_with_context(member != owner->footprints.end(), "Inventory item membership changed");
            const size_t fp_index = static_cast<size_t>(member - owner->footprints.begin());
            const size_t inv_index = row.expected.equipped() ? SIZE_MAX : fp_index;
            indices[i] = {static_cast<size_t>(owner - staged.owners_.begin()), fp_index, inv_index};
            if (!row.expected.equipped() && !row.desired.equipped()) {
                owner->changed.push_back(static_cast<uint16_t>(inv_index));
            } else {
                owner->equipment_changed = true;
            }
        }
        std::vector<ObjectHandle> membership;
        for (const auto& owner : staged.owners_) {
            for (const auto& shape : owner.footprints) {
                membership.push_back(shape.item);
            }
        }
        std::ranges::sort(membership);
        require_with_context(std::adjacent_find(membership.begin(), membership.end()) == membership.end(),
            "Item belongs to multiple participating inventories");

        // Clear every source before placing any destination, so swaps are atomic.
        std::vector<std::vector<size_t>> removed_inventory(staged.owners_.size());
        for (size_t i = 0; i < input.size(); ++i) {
            auto& owner = staged.owners_[indices[i].owner];
            const auto& shape = owner.footprints[indices[i].footprint];
            if (input[i].expected.equipped()) {
                const auto slot = input[i].expected.equip_slot;
                require_with_context(owner.has_equips && owner.after_equips[slot].is<ObjectHandle>()
                        && owner.after_equips[slot].as<ObjectHandle>() == input[i].target.item,
                    "Cannot clear equipment source");
                owner.after_equips[slot] = EquipItem{};
            } else {
                const auto slot = owner.after.xy_to_slot(input[i].expected.x, input[i].expected.y);
                require_with_context(owner.after.clear_item(slot.page, slot.row, slot.col, shape.width, shape.height), "Cannot clear inventory source");
                if (input[i].desired.equipped()) {
                    removed_inventory[indices[i].owner].push_back(indices[i].inventory_index);
                }
            }
        }
        for (size_t o = 0; o < staged.owners_.size(); ++o) {
            if (removed_inventory[o].empty()) { continue; }
            std::ranges::sort(removed_inventory[o], std::greater<>{});
            for (const auto idx : removed_inventory[o]) {
                staged.owners_[o].after.items.erase(staged.owners_[o].after.items.begin() + idx);
            }
        }

        reason = FieldEditFailure::value_changed;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[objects/inventory] destination row={} item={} x={} y={} equip={}",
                i, input[i].target.item.to_ull(), input[i].desired.x, input[i].desired.y, uint32_t(input[i].desired.equip_slot));
            auto& owner = staged.owners_[indices[i].owner];
            const auto& shape = owner.footprints[indices[i].footprint];
            if (input[i].desired.equipped()) {
                const auto slot = input[i].desired.equip_slot;
                require_with_context(owner.has_equips && owner.after_equips[slot].empty(), "Equipment destination slot is occupied");
                owner.after_equips[slot] = input[i].target.item;
            } else {
                const auto slot = owner.after.xy_to_slot(input[i].desired.x, input[i].desired.y);
                require_with_context(slot.page >= 0 && slot.page < owner.after.pages() && slot.row >= shape.height - 1
                        && slot.row < owner.after.rows() && slot.col >= 0 && slot.col <= owner.after.columns() - shape.width,
                    "Inventory destination is outside the grid");
                require_with_context(owner.after.insert_item(slot.page, slot.row, slot.col, shape.width, shape.height), "Inventory destination is occupied");
                if (input[i].expected.equipped()) {
                    reason = FieldEditFailure::capacity;
                    require_with_context(owner.after.items.size() < owner.after.items.capacity(), "Inventory capacity exceeded");
                    reason = FieldEditFailure::value_changed;
                    owner.after.items.push_back(InventoryItem{false, input[i].desired.x, input[i].desired.y, input[i].target.item});
                } else {
                    auto found = std::ranges::find_if(owner.after.items, [&](const InventoryItem& entry) {
                        return entry.item.is<ObjectHandle>() && entry.item.as<ObjectHandle>() == input[i].target.item;
                    });
                    require_with_context(found != owner.after.items.end(), "Inventory destination row is missing");
                    found->pos_x = input[i].desired.x;
                    found->pos_y = input[i].desired.y;
                }
            }
        }
        staged.generation_ = service_generation;
        output = std::move(staged);
        error.clear();
        if (failure) { *failure = FieldEditFailure::none; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = reason; }
        return false;
    }
}

bool PreparedInventoryPlacements::can_publish() const noexcept
{
    if (!ready() || generation_ != kernel::services().generation()) { return false; }
    auto& objects = kernel::objects();
    for (const auto& owner : owners_) {
        const auto* object = objects.get_object_base(owner.handle);
        if (!object || object->handle() != owner.handle) { return false; }
        const auto* source = objects.components().find_inventory(*object);
        if (!source || source->rows() != owner.after.rows() || source->columns() != owner.after.columns()
            || source->pages() != owner.after.pages() || source->growable_ != owner.growable
            || source->inventory_bitset != owner.occupancy || !std::ranges::equal(source->items, owner.before)
            || owner.after.items.size() > source->items.capacity()) { return false; }
        if (owner.has_equips) {
            const auto* creature = object->as_creature();
            if (!creature || creature->equipment.equips != owner.before_equips
                || creature->equipment.equip_version != owner.before_equip_version) { return false; }
        }
        for (const auto& footprint : owner.footprints) {
            const auto* layout = objects.components().find_item_layout(footprint.item);
            if (!objects.valid(footprint.item) || !layout || layout->inventory_width != footprint.width || layout->inventory_height != footprint.height) { return false; }
        }
    }
    return true;
}
void PreparedInventoryPlacements::publish_unchecked() noexcept
{
    for (auto& owner : owners_) {
        auto* object = kernel::objects().get_object_base(owner.handle);
        auto* source = kernel::objects().components().find_inventory(*object);
        if (owner.equipment_changed) {
            source->items.clear();
            for (const auto& entry : owner.after.items) {
                source->items.push_back(entry);
            }
            if (owner.has_equips) {
                if (auto* creature = object->as_creature()) {
                    creature->equipment.equips = owner.after_equips;
                    if (owner.after_equips != owner.before_equips) {
                        ++creature->equipment.equip_version;
                    }
                }
            }
        } else {
            for (const auto i : owner.changed) {
                source->items[i].pos_x = owner.after.items[i].pos_x;
                source->items[i].pos_y = owner.after.items[i].pos_y;
            }
        }
        source->inventory_bitset.swap(owner.after.inventory_bitset);
        ++source->version;
    }
    generation_ = 0;
}
bool publish_inventory_placements(PreparedInventoryPlacements&& prepared) noexcept
{
    if (!prepared.can_publish()) { return false; }
    prepared.publish_unchecked();
    return true;
}

namespace {
Inventory* container_inventory_ptr(ObjectBase* object, ContainerCollectionKind collection) noexcept
{
    if (!object) { return nullptr; }
    auto& components = kernel::objects().components();
    if (collection == ContainerCollectionKind::inventory) {
        if (object->handle().type != ObjectType::creature && object->handle().type != ObjectType::item
            && object->handle().type != ObjectType::placeable) { return nullptr; }
        return components.find_inventory(*object);
    }
    if (collection >= ContainerCollectionKind::store_armor && collection <= ContainerCollectionKind::store_weapons) {
        if (object->handle().type != ObjectType::store) { return nullptr; }
        auto* store = object->as_store();
        auto* store_inv = store ? components.find_store_inventory(*store) : nullptr;
        if (!store_inv) { return nullptr; }
        switch (collection) {
        case ContainerCollectionKind::store_armor:
            return &store_inv->armor;
        case ContainerCollectionKind::store_miscellaneous:
            return &store_inv->miscellaneous;
        case ContainerCollectionKind::store_potions:
            return &store_inv->potions;
        case ContainerCollectionKind::store_rings:
            return &store_inv->rings;
        case ContainerCollectionKind::store_weapons:
            return &store_inv->weapons;
        default:
            return nullptr;
        }
    }
    return nullptr;
}
} // namespace

uint64_t container_collection_version(ObjectHandle owner, ContainerCollectionKind collection) noexcept
{
    auto* object = kernel::objects().get_object_base(owner);
    if (!object || object->handle() != owner) { return 0; }
    if (collection == ContainerCollectionKind::equipment) {
        const auto* creature = object->as_creature();
        return creature ? static_cast<uint64_t>(creature->equipment.equip_version) + 1 : 0;
    }
    const auto* inv = container_inventory_ptr(object, collection);
    return inv ? inv->version : 0;
}

PreparedContainerMemberships::Target::Target(ObjectHandle owner, ContainerCollectionKind coll,
    const Inventory* source, const Equips* equips)
    : handle{owner}
    , collection{coll}
    , after{source ? source->pages() : 1, source ? source->rows() : 1, source ? source->columns() : 1, source ? source->owner : nullptr}
    , before_version{source ? source->version : 0}
    , before_pages{source ? source->pages() : 0}
    , growable{source ? source->growable_ : false}
    , before_equip_version{equips ? equips->equip_version : 0}
    , is_equipment{coll == ContainerCollectionKind::equipment}
{
    if (source) {
        after.growable_ = source->growable_;
        after.inventory_bitset = source->inventory_bitset;
        before.assign(source->items.begin(), source->items.end());
        for (const auto& entry : source->items) {
            after.items.push_back(entry);
        }
        occupancy = source->inventory_bitset;
    }
    if (equips) {
        before_equips = equips->equips;
        after_equips = equips->equips;
    }
}

PreparedContainerMemberships::PreparedContainerMemberships(PreparedContainerMemberships&& other) noexcept
{
    *this = std::move(other);
}

PreparedContainerMemberships& PreparedContainerMemberships::operator=(PreparedContainerMemberships&& other) noexcept
{
    if (this != &other) {
        targets_ = std::move(other.targets_);
        items_ = std::move(other.items_);
        generation_ = std::exchange(other.generation_, 0);
    }
    return *this;
}

bool prepare_container_memberships(std::span<const ContainerMembershipChange> input,
    uint64_t service_generation, PreparedContainerMemberships& output,
    std::vector<ContainerMembershipChange>& resolved, std::string& error, FieldEditFailure* failure)
{
    ERRARE("[objects/inventory] prepare {} container memberships", input.size());
    error.clear();
    FieldEditFailure reason = FieldEditFailure::unavailable;
    try {
        require_with_context(service_generation && service_generation == kernel::services().generation(),
            "Container membership service generation is stale");
        require_with_context(!input.empty() && input.size() <= inventory_placement_rows_limit,
            "Invalid container membership batch size");
        auto& objects = kernel::objects();
        PreparedContainerMemberships staged;
        std::vector<ContainerMembershipChange> staged_resolved(input.begin(), input.end());
        std::vector<ObjectHandle> owners;
        std::vector<ObjectHandle> seen_items;
        seen_items.reserve(input.size());
        const bool direction = input.front().attach;

        const auto find_or_stage_target = [&](ObjectHandle owner, ContainerCollectionKind coll) -> PreparedContainerMemberships::Target& {
            for (auto& target : staged.targets_) {
                if (target.handle == owner && target.collection == coll) { return target; }
            }
            if (std::ranges::find(owners, owner) == owners.end()) {
                require_with_context(owners.size() < inventory_placement_owners_limit,
                    "Container membership owners exceed 16");
                owners.push_back(owner);
            }
            auto* object = objects.get_object_base(owner);
            require_with_context(object && object->handle() == owner, "Container membership owner is stale");
            if (coll == ContainerCollectionKind::equipment) {
                const auto* creature = object->as_creature();
                require_with_context(creature != nullptr, "Equipment container requires a Creature owner");
                staged.targets_.emplace_back(owner, coll, nullptr, &creature->equipment);
                return staged.targets_.back();
            }
            const auto* grid = container_inventory_ptr(object, coll);
            require_with_context(grid && grid->rows() > 0 && grid->rows() <= Inventory::max_rows
                    && grid->columns() > 0 && grid->columns() <= Inventory::max_columns
                    && grid->pages() > 0
                    && grid->inventory_bitset.size() == static_cast<size_t>(grid->pages()),
                "Container inventory grid is unavailable or malformed");
            staged.targets_.emplace_back(owner, coll, grid, nullptr);
            return staged.targets_.back();
        };

        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            auto& out = staged_resolved[i];
            require_with_context(row.attach == direction, "Mixed container attach/detach directions are unsupported");
            require_with_context(row.collection <= ContainerCollectionKind::store_weapons,
                "Unknown container collection kind");
            require_with_context(row.item.type == ObjectType::item && objects.valid(row.item),
                "Container membership item is invalid or stale");
            require_with_context(std::ranges::find(seen_items, row.item) == seen_items.end(),
                "Duplicate item in container membership batch");
            seen_items.push_back(row.item);

            auto& target = find_or_stage_target(row.owner, row.collection);
            const auto* layout = objects.components().find_item_layout(row.item);
            const int width = layout ? layout->inventory_width : 0;
            const int height = layout ? layout->inventory_height : 0;

            if (row.collection == ContainerCollectionKind::equipment) {
                require_with_context(row.equip_slot < 18, "Invalid equipment slot index");
                auto& slot = target.after_equips[row.equip_slot];
                if (row.attach) {
                    reason = FieldEditFailure::value_changed;
                    require_with_context(slot.empty(), "Target equipment slot is occupied");
                    slot = row.item;
                    out.index = row.equip_slot;
                    out.x = 0;
                    out.y = 0;
                    out.infinite = false;
                } else {
                    reason = FieldEditFailure::value_changed;
                    const auto* existing = equip_item_ptr(slot);
                    require_with_context(existing && existing->handle() == row.item,
                        "Expected item is not equipped in target slot");
                    slot = EquipItem{};
                    out.index = row.equip_slot;
                    out.x = 0;
                    out.y = 0;
                    out.infinite = false;
                }
            } else {
                require_with_context(row.equip_slot == inventory_slot_grid,
                    "Grid or Store container membership cannot specify an equipment slot");
                if (row.attach) {
                    require_with_context(layout && width > 0 && height > 0
                            && width <= target.after.columns() && height <= target.after.rows(),
                        "Attached item has invalid inventory footprint");
                    require_with_context(target.after.items.size() < target.after.items.capacity(),
                        "Container inventory is full");
                    for (const auto& existing : target.after.items) {
                        const auto* ptr = inventory_item_ptr(existing);
                        require_with_context(!ptr || ptr->handle() != row.item, "Item is already in container");
                    }
                    InventorySlot slot{};
                    if (row.x == UINT16_MAX && row.y == UINT16_MAX) {
                        slot = target.after.find_slot(width, height);
                        if (slot.page < 0 && target.after.growable_) {
                            reason = FieldEditFailure::value_changed;
                            require_with_context(target.after.add_page(), "Store inventory could not grow page");
                            slot = target.after.find_slot(width, height);
                        }
                        reason = FieldEditFailure::value_changed;
                        require_with_context(slot.page >= 0, "No free inventory space for item");
                        const auto [px, py] = target.after.slot_to_xy(slot);
                        out.x = px;
                        out.y = py;
                    } else {
                        slot = target.after.xy_to_slot(row.x, row.y);
                        if (slot.page >= target.after.pages() && target.after.growable_) {
                            while (slot.page >= target.after.pages()) {
                                require_with_context(target.after.add_page(), "Store inventory could not grow page");
                            }
                        }
                        reason = FieldEditFailure::value_changed;
                        require_with_context(slot.page >= 0 && slot.page < target.after.pages()
                                && target.after.check_available(slot.page, slot.row, slot.col, width, height),
                            "Requested inventory cell is occupied or out of bounds");
                        out.x = row.x;
                        out.y = row.y;
                    }
                    require_with_context(target.after.insert_item(slot.page, slot.row, slot.col, width, height),
                        "Failed to mark inventory occupancy");
                    InventoryItem added{row.collection >= ContainerCollectionKind::store_armor ? row.infinite : false,
                        out.x, out.y, row.item};
                    const size_t pos = row.index == UINT32_MAX || row.index >= target.after.items.size()
                        ? target.after.items.size()
                        : static_cast<size_t>(row.index);
                    target.after.items.push_back(added);
                    for (size_t k = target.after.items.size() - 1; k > pos; --k) {
                        target.after.items[k] = target.after.items[k - 1];
                    }
                    target.after.items[pos] = added;
                    out.index = static_cast<uint32_t>(pos);
                    out.infinite = added.infinite;
                } else {
                    size_t found = target.after.items.size();
                    for (size_t k = 0; k < target.after.items.size(); ++k) {
                        const auto* ptr = inventory_item_ptr(target.after.items[k]);
                        if (ptr && ptr->handle() == row.item) {
                            require_with_context(found == target.after.items.size(), "Duplicate item in container");
                            found = k;
                        }
                    }
                    reason = FieldEditFailure::value_changed;
                    require_with_context(found < target.after.items.size(), "Item is not present in container");
                    if (row.index != UINT32_MAX) {
                        require_with_context(found == row.index, "Container item index changed");
                    }
                    const auto existing = target.after.items[found];
                    out.index = static_cast<uint32_t>(found);
                    out.x = existing.pos_x;
                    out.y = existing.pos_y;
                    out.infinite = existing.infinite;
                    if (layout && width > 0 && height > 0) {
                        const auto slot = target.after.xy_to_slot(existing.pos_x, existing.pos_y);
                        if (slot.page >= 0 && slot.page < target.after.pages()) {
                            (void)target.after.clear_item(slot.page, slot.row, slot.col, width, height);
                        }
                    }
                    for (size_t k = found + 1; k < target.after.items.size(); ++k) {
                        target.after.items[k - 1] = target.after.items[k];
                    }
                    target.after.items.pop_back();
                    if (target.after.growable_) {
                        while (target.after.remove_empty_trailing_page()) { }
                    }
                }
            }
        }
        staged.items_ = std::move(seen_items);
        staged.generation_ = service_generation;
        output = std::move(staged);
        resolved = std::move(staged_resolved);
        error.clear();
        if (failure) { *failure = FieldEditFailure::none; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = reason; }
        return false;
    }
}

bool PreparedContainerMemberships::can_publish() const noexcept
{
    if (!ready() || generation_ != kernel::services().generation()) { return false; }
    auto& objects = kernel::objects();
    for (const auto item : items_) {
        if (!objects.valid(item)) { return false; }
    }
    for (const auto& target : targets_) {
        auto* object = objects.get_object_base(target.handle);
        if (!object || object->handle() != target.handle) { return false; }
        if (target.is_equipment) {
            const auto* creature = object->as_creature();
            if (!creature || creature->equipment.equips != target.before_equips
                || creature->equipment.equip_version != target.before_equip_version) { return false; }
        } else {
            const auto* source = container_inventory_ptr(object, target.collection);
            if (!source || source->version != target.before_version
                || source->pages() != target.before_pages
                || source->rows() != target.after.rows()
                || source->columns() != target.after.columns()
                || source->growable_ != target.growable
                || source->inventory_bitset != target.occupancy
                || !std::ranges::equal(source->items, target.before)
                || target.after.items.size() > source->items.capacity()) { return false; }
        }
    }
    return true;
}

void PreparedContainerMemberships::publish_unchecked() noexcept
{
    auto& objects = kernel::objects();
    for (auto& target : targets_) {
        auto* object = objects.get_object_base(target.handle);
        if (target.is_equipment) {
            if (auto* creature = object->as_creature()) {
                creature->equipment.equips = target.after_equips;
                ++creature->equipment.equip_version;
            }
        } else {
            auto* source = container_inventory_ptr(object, target.collection);
            source->items.clear();
            for (const auto& entry : target.after.items) {
                source->items.push_back(entry);
            }
            source->inventory_bitset.swap(target.after.inventory_bitset);
            source->pages_ = target.after.pages_;
            ++source->version;
        }
    }
    generation_ = 0;
}

bool publish_container_memberships(PreparedContainerMemberships&& prepared) noexcept
{
    if (!prepared.can_publish()) { return false; }
    prepared.publish_unchecked();
    return true;
}
} // namespace nw
