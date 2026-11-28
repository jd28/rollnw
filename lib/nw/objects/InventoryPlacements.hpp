#pragma once

#include "../util/field_edit_failure.hpp"
#include "Equips.hpp"
#include "Inventory.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace nw {

constexpr size_t inventory_placement_rows_limit = 128;
constexpr size_t inventory_placement_owners_limit = 16;
constexpr uint8_t inventory_slot_grid = UINT8_MAX; // Stored in Inventory grid at (x, y).

struct InventoryPlacementTarget {
    ObjectHandle owner{}, item{};
    auto operator<=>(const InventoryPlacementTarget&) const = default;
};
struct InventoryPosition {
    uint16_t x = 0, y = 0;                    // Native Inventory coordinates when !equipped(); 0 when equipped.
    uint8_t equip_slot = inventory_slot_grid; // 0..17 for Creature Equips slot; 255 for Inventory grid.
    bool equipped() const noexcept { return equip_slot < 18; }
    bool valid() const noexcept { return equip_slot == inventory_slot_grid || (equip_slot < 18 && x == 0 && y == 0); }
    bool operator==(const InventoryPosition&) const = default;
};
struct InventoryPlacementAssignment {
    InventoryPlacementTarget target;
    InventoryPosition expected, desired;
    bool operator==(const InventoryPlacementAssignment&) const = default;
};

// <=128 unique live Items across <=16 Creature/Item/Placeable owners (grid or Creature equipment).
// Same-size output in input order, expected == desired. No scope grant, object
// creation, reservation or mutation. Invalid membership, geometry, footprint,
// duplicate items or capacity rejects the whole batch and preserves output.
bool capture_inventory_placements(std::span<const InventoryPlacementTarget> input,
    std::span<InventoryPlacementAssignment> output, std::string& error);

// Exclusive owner-thread prepare/commit/publish interval. No object/component
// creation or other writes may intervene. Publication rechecks all captured grid
// rows, equipment slots, footprints, occupancy and service generation, then performs no allocation.
// Successful publication consumes the token. Failed preparation preserves output.
class PreparedInventoryPlacements {
public:
    PreparedInventoryPlacements() = default;
    PreparedInventoryPlacements(const PreparedInventoryPlacements&) = delete;
    PreparedInventoryPlacements& operator=(const PreparedInventoryPlacements&) = delete;
    PreparedInventoryPlacements(PreparedInventoryPlacements&& other) noexcept;
    PreparedInventoryPlacements& operator=(PreparedInventoryPlacements&& other) noexcept;
    bool ready() const noexcept { return generation_ != 0; }

private:
    struct Footprint {
        ObjectHandle item;
        int width, height;
    };
    struct Owner {
        Owner(ObjectHandle owner, const Inventory& source, const Equips* equips);
        ObjectHandle handle;
        Inventory after;
        std::vector<InventoryItem> before;
        std::vector<Inventory::Storage> occupancy;
        std::vector<Footprint> footprints;
        std::vector<uint16_t> changed;
        std::array<EquipItem, 18> before_equips{};
        std::array<EquipItem, 18> after_equips{};
        uint64_t before_equip_version = 0;
        bool has_equips = false;
        bool equipment_changed = false;
        bool growable;
    };
    friend class PreparedObjectFields;
    bool can_publish() const noexcept;
    void publish_unchecked() noexcept;
    friend bool prepare_inventory_placements(std::span<const InventoryPlacementAssignment>, uint64_t,
        PreparedInventoryPlacements&, std::string&, FieldEditFailure*);
    friend bool publish_inventory_placements(PreparedInventoryPlacements&&) noexcept;
    std::vector<Owner> owners_;
    uint64_t generation_ = 0;
};

bool prepare_inventory_placements(std::span<const InventoryPlacementAssignment> input,
    uint64_t service_generation, PreparedInventoryPlacements& output, std::string& error,
    FieldEditFailure* failure = nullptr);
bool publish_inventory_placements(PreparedInventoryPlacements&& prepared) noexcept;

enum class ContainerCollectionKind : uint8_t {
    inventory = 0,
    equipment = 1,
    store_armor = 2,
    store_miscellaneous = 3,
    store_potions = 4,
    store_rings = 5,
    store_weapons = 6,
};

struct ContainerMembershipChange {
    ObjectHandle owner{};
    ObjectHandle item{};
    ContainerCollectionKind collection = ContainerCollectionKind::inventory;
    uint32_t index = UINT32_MAX; // Expected index on detach (or UINT32_MAX to locate); insertion index on attach (or UINT32_MAX to append).
    uint16_t x = 0, y = 0;       // Native grid coordinates (or UINT16_MAX on attach to auto-find slot).
    uint8_t equip_slot = inventory_slot_grid;
    bool infinite = false;
    bool attach = false;
    bool operator==(const ContainerMembershipChange&) const = default;
};

// Returns current monotonic revision for a live container collection (0 if unavailable).
uint64_t container_collection_version(ObjectHandle owner, ContainerCollectionKind collection) noexcept;

// Exclusive owner-thread batch attach/detach for <=128 live Items across <=16
// Creature/Item/Placeable/Store containers. Detach never destroys Items; caller
// retains/destroys detached Items explicitly. Publication performs no allocation.
class PreparedContainerMemberships {
public:
    PreparedContainerMemberships() = default;
    PreparedContainerMemberships(const PreparedContainerMemberships&) = delete;
    PreparedContainerMemberships& operator=(const PreparedContainerMemberships&) = delete;
    PreparedContainerMemberships(PreparedContainerMemberships&& other) noexcept;
    PreparedContainerMemberships& operator=(PreparedContainerMemberships&& other) noexcept;
    bool ready() const noexcept { return generation_ != 0; }
    bool can_publish() const noexcept;
    void publish_unchecked() noexcept;

private:
    struct Target {
        Target(ObjectHandle owner, ContainerCollectionKind collection, const Inventory* source, const Equips* equips);
        ObjectHandle handle;
        ContainerCollectionKind collection = ContainerCollectionKind::inventory;
        Inventory after;
        std::vector<InventoryItem> before;
        std::vector<Inventory::Storage> occupancy;
        uint64_t before_version = 0;
        int before_pages = 0;
        bool growable = false;
        std::array<EquipItem, 18> before_equips{};
        std::array<EquipItem, 18> after_equips{};
        uint64_t before_equip_version = 0;
        bool is_equipment = false;
    };
    friend bool prepare_container_memberships(std::span<const ContainerMembershipChange>, uint64_t,
        PreparedContainerMemberships&, std::vector<ContainerMembershipChange>&, std::string&, FieldEditFailure*);
    friend bool publish_container_memberships(PreparedContainerMemberships&&) noexcept;
    std::vector<Target> targets_;
    std::vector<ObjectHandle> items_;
    uint64_t generation_ = 0;
};

bool prepare_container_memberships(std::span<const ContainerMembershipChange> input,
    uint64_t service_generation, PreparedContainerMemberships& output,
    std::vector<ContainerMembershipChange>& resolved, std::string& error,
    FieldEditFailure* failure = nullptr);
bool publish_container_memberships(PreparedContainerMemberships&& prepared) noexcept;

} // namespace nw
