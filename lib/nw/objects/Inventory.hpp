#pragma once

#include "../serialization/Serialization.hpp"
#include "../util/FixedVector.hpp"
#include "../util/Variant.hpp"
#include "ObjectBase.hpp"
#include "ObjectHandle.hpp"

#include <bitset>
#include <cstdint>
#include <span>

namespace nw {

struct Item;

struct InventoryItem {
    bool infinite = false;
    uint16_t pos_x;
    uint16_t pos_y;
    Variant<Resref, ObjectHandle> item;

    bool operator==(const InventoryItem&) const = default;
};

struct InventorySlot {
    int page = -1;
    int row = -1;
    int col = -1;
};

// <=128 slots; rows 1..10, page 0..254, row within grid, column 0..9.
// Matching spans; reject invalid input before writing any output. No native lookup.
bool inventory_slots_to_xy(int rows, std::span<const InventorySlot> slots,
    std::span<std::pair<uint16_t, uint16_t>> positions) noexcept;

struct Inventory {
    explicit Inventory(ObjectBase* owner_, nw::MemoryResource* allocator = nw::kernel::global_allocator());
    Inventory(int pages, int rows, int columns, nw::MemoryResource* allocator = nw::kernel::global_allocator());
    Inventory(int pages, int rows, int columns, ObjectBase* owner_, nw::MemoryResource* allocator = nw::kernel::global_allocator());

    static constexpr int default_pages = 6;
    // Note that this is just an upper bound of what is available in the game,
    // there is no other meaning to these values.
    static constexpr int max_columns = 10;
    static constexpr int max_rows = 10;
    static constexpr int total_slots_per_page = max_rows * max_columns;

    using Storage = std::bitset<total_slots_per_page>;

    Inventory(const Inventory&) = delete;
    Inventory(Inventory&&) = default;
    Inventory& operator=(const Inventory&) = delete;
    Inventory& operator=(Inventory&&) = default;
    ~Inventory() = default;

    void destroy();
    bool instantiate();

    /// Adds item to inventory
    bool add_item(nw::Item* item);

    /// Adds a page to the inventory
    bool add_page();

    /// Removes the final page when it is empty and the inventory is growable.
    /// The initial page is retained. Returns false when no page was removed.
    bool remove_empty_trailing_page();

    /// Determines if inventory can hold item
    bool can_add_item(nw::Item* item) const;

    /// Checks if slots for item of width x height is availble at a particular page, row, and column
    bool check_available(int page, int row, int col, int width, int height) const noexcept;

    /// Clears an item from the inventory grid
    bool clear_item(int page, int row, int col, int width, int height);

    /// Gets a string representation of the occupied inventory slots
    std::string debug() const;

    /// Finds first available slot for item of width x height
    InventorySlot find_slot(int width, int height) const noexcept;

    /// Determines if inventory contains an item
    bool has_item(nw::Item* item) const noexcept;

    /// Sets an item from the inventory grid
    bool insert_item(int page, int row, int col, int width, int height);

    /// Gets current number of pages
    int pages() const noexcept { return pages_; }

    /// Gets the number of rows per page.
    int rows() const noexcept { return rows_; }

    /// Gets the number of columns per page.
    int columns() const noexcept { return columns_; }

    /// Remove item from inventory
    bool remove_item(nw::Item* item);

    /// Sets the inventory to allow adding pages dynamically (for stores)
    void set_growable(bool value);

    /// Gets number of items in the inventory
    size_t size() const noexcept;

    /// Converts coordinates from our page, row, col to bioware x,y cooardinates
    std::pair<uint16_t, uint16_t> slot_to_xy(InventorySlot slot) const noexcept;

    /// Converts bioware x,y cooardinates to our page, row, col coordinates
    InventorySlot xy_to_slot(uint16_t x, uint16_t y) const noexcept;

    bool from_json(const nlohmann::json& archive, SerializationProfile profile);
    nlohmann::json to_json(SerializationProfile profile) const;

    ObjectBase* owner;
    FixedVector<InventoryItem> items;
    std::vector<Storage> inventory_bitset;
    int pages_ = default_pages;
    int rows_ = max_rows;
    int columns_ = max_columns;
    bool growable_ = false;
    uint64_t version = 1;
};

/// Store inventory component: five growable item lists plus store buy filters.
struct StoreInventory {
    StoreInventory(nw::MemoryResource* allocator = nw::kernel::global_allocator());
    StoreInventory(ObjectBase* owner, nw::MemoryResource* allocator);

    /// Sets inventory owner.
    void set_owner(ObjectBase* owner);

    Inventory armor;
    Inventory miscellaneous;
    Inventory potions;
    Inventory rings;
    Inventory weapons;
    Vector<int32_t> will_not_buy;
    Vector<int32_t> will_only_buy;
};

Item* inventory_item_ptr(const InventoryItem& item) noexcept;

} // namespace nw
