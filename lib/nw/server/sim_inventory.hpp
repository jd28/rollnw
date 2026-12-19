#pragma once

#include "protocol.hpp"
#include "view_protocol.hpp"

namespace nw::server {
struct SimRuntime;

// RNIV v1, reliable and private to the controlled actor. One selected grid,
// its equipped items and game-facing display data, plus a replacement actor
// visual on equipment changes. All storage is owned through the next update.
struct SimInventorySnapshot {
    InventoryPageSnapshot grid;
    ItemIconViewSnapshot icons;
    std::vector<NamedInspection> summaries;
    ObjectVisualSnapshot appearance;
};

inline constexpr size_t sim_inventory_bytes_limit = max_message_bytes;

// Capture only dirty sessions. Invalid/unbound sessions emit nothing. Capture
// errors are logged per peer and never authorize reads of another actor.
void collect_sim_inventory_updates(SimRuntime& runtime, std::span<const uint32_t> sessions,
    std::vector<uint32_t>& recipients, std::vector<std::string>& wires);

bool decode_sim_inventory_updates(std::span<const std::string_view> wires,
    std::span<SimInventorySnapshot> snapshots, std::string& error);

} // namespace nw::server
