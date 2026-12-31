#pragma once

#include "protocol.hpp"
#include "sim_protocol.hpp"
#include "view_protocol.hpp"

#include <absl/container/flat_hash_map.h>
#include <array>

namespace nw::server {
struct SimRuntime;

inline constexpr uint8_t inventory_stack_limits_flag = 0x80;
inline constexpr uint8_t inventory_abilities_flag = 0x40;
inline constexpr uint8_t inventory_ground_radii_flag = 0x20;
constexpr uint8_t inventory_update_version(uint8_t header) noexcept
{
    return header & ~(inventory_stack_limits_flag | inventory_abilities_flag | inventory_ground_radii_flag);
}

// RNIV v6/v7 answers one right-click. Version 7 adds the profile's Use action.
// An empty row list means the item is no longer available. A zero request id
// identifies ordinary grid packets.
inline constexpr uint32_t item_equip_mask = (1u << 14) - 1;
inline constexpr uint32_t item_action_use = 1u << 14;
inline constexpr uint32_t item_action_stow = 1u << 15;
struct ItemInspection {
    int32_t request = 0;
    uint32_t actions = 0; // Wearable slots in bits 0..13, Use in bit 14.
    NamedInspection details;
};

// The admitted source is -2 for open loot, -1 for the pack, or an equipped slot.
inline constexpr int32_t inspect_loot = -2;
bool inspect_inventory_item(ObjectHandle actor, ObjectHandle item, int32_t source, ItemInspection& out);

// RNIV v8 only adds private rows after a shortcut request. The actor's
// equipment array determines whether to equip or unequip a bound item.
struct QuickItem {
    ObjectHandle item{};
    uint32_t actions = 0;
    int32_t stack = 0;
    int32_t worn_slot = -1;
    bool operator==(const QuickItem&) const = default;
};
using QuickItems = std::array<QuickItem, quickbar_capacity>;

// Private, profile-projected shortcuts. A row is not
// authorization to cast. The action pipeline checks ownership at cast time.
struct QuickAbility {
    int32_t domain = -1;
    int32_t ability = -1;
    int32_t source = -1;
    int32_t uses = 0;
    bool hostile = false;
    std::string name;
    float ground_radius = 0.f; // Metres, zero for a creature target.
    bool operator==(const QuickAbility&) const = default;
};
std::vector<QuickAbility> project_quick_abilities(ObjectHandle actor);

// Recheck membership across the whole pack and its worn slots. Empty or
// expired handles produce empty rows. No inventory mutation or use occurs.
void project_quick_items(ObjectHandle actor, const std::array<ObjectHandle, quickbar_capacity>& items, QuickItems& out);

// In grid order, excluding equipment. Empty means no stackable items.
std::vector<uint16_t> project_stack_limits(std::span<const ObjectHandle> items);

// RNIV v1/v2/v3, reliable and private to the controlled actor. One selected grid,
// its equipped items and game-facing display data, plus a replacement actor
// visual on equipment changes. All storage is owned through the next update.
struct SimInventorySnapshot {
    // v4 is a chest and v5 is a filtered NPC inventory. Both bind to the viewer and area.
    // Empty page lists close the view. Neither version carries equipment.
    ObjectHandle viewer{}, area{};
    ItemInspection inspection;
    int32_t quickbar_request = 0;
    QuickItems quick_items{};
    std::vector<QuickAbility> quick_abilities;
    InventoryPageSnapshot grid;
    ItemIconViewSnapshot icons;
    std::vector<NamedInspection> summaries;
    ObjectVisualSnapshot appearance;
    std::vector<uint16_t> stack_limits; // RNIV grid flag 0x80, u16 per grid item.
    // v2 follows the page with two bytes per occupied slot, in slot order.
    // A v1 packet has no equipment dimensions and still supports clicks.
    struct Footprint {
        uint8_t width = 0;
        uint8_t height = 0;
    };
    std::array<Footprint, 18> equipment_sizes{};
    uint32_t hidden_slots = 0; // v3, before footprints. Does not remove equipment rows.
};

inline constexpr size_t sim_inventory_bytes_limit = max_message_bytes;

// Capture only dirty sessions. Invalid/unbound sessions emit nothing. Capture
// errors are logged per peer and never authorize reads of another actor.
void collect_sim_inventory_updates(SimRuntime& runtime, std::span<const uint32_t> sessions,
    std::vector<uint32_t>& recipients, std::vector<std::string>& wires);

// Drain after inventory collection. One area-scoped RNWV kind 19 per actor,
// shared across observers for this publication. No private inventory data.
struct SimEquipmentVisual {
    std::string wire;
    std::vector<uint32_t> recipients;
};
void collect_sim_equipment_visuals(SimRuntime& runtime, std::span<const uint32_t> sessions,
    absl::flat_hash_map<uint64_t, SimEquipmentVisual>& visuals);

bool decode_sim_inventory_updates(std::span<const std::string_view> wires,
    std::span<SimInventorySnapshot> snapshots, std::string& error);

} // namespace nw::server
