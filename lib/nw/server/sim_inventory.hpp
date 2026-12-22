#pragma once

#include "protocol.hpp"
#include "view_protocol.hpp"

#include <array>

namespace nw::server {
struct SimRuntime;

// RNIV v1/v2, reliable and private to the controlled actor. One selected grid,
// its equipped items and game-facing display data, plus a replacement actor
// visual on equipment changes. All storage is owned through the next update.
struct SimInventorySnapshot {
    InventoryPageSnapshot grid;
    ItemIconViewSnapshot icons;
    std::vector<NamedInspection> summaries;
    ObjectVisualSnapshot appearance;
    // v2 follows the page with two bytes per occupied slot, in slot order.
    // A v1 packet has no equipment dimensions and still supports clicks.
    struct Footprint {
        uint8_t width = 0;
        uint8_t height = 0;
    };
    std::array<Footprint, 18> equipment_sizes{};
};

inline constexpr size_t sim_inventory_bytes_limit = max_message_bytes;

// Capture only dirty sessions. Invalid/unbound sessions emit nothing. Capture
// errors are logged per peer and never authorize reads of another actor.
void collect_sim_inventory_updates(SimRuntime& runtime, std::span<const uint32_t> sessions,
    std::vector<uint32_t>& recipients, std::vector<std::string>& wires);

bool decode_sim_inventory_updates(std::span<const std::string_view> wires,
    std::span<SimInventorySnapshot> snapshots, std::string& error);

} // namespace nw::server
