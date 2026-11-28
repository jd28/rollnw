#pragma once

#include "protocol.hpp"

#include <steam/steamnetworkingsockets.h>

namespace nw::server::detail {

constexpr int network_queue_bytes = 256 * 1024;

struct ReceivedMessages {
    std::array<SteamNetworkingMessage_t*, 64> rows{};
    ~ReceivedMessages();
};

struct NetworkSend {
    HSteamNetConnection connection = k_HSteamNetConnection_Invalid;
    std::string_view bytes;
};

// Owner-thread process singleton. Broker and edit roles may coexist in a test
// or local host, sharing GNS lifetime; each retains its own listener/poll group.
// API/message pointers are required GNS borrows and never enter world records.
ISteamNetworkingSockets* acquire_network(std::string& diagnostic);
void release_network();
HSteamListenSocket open_loopback_listener(ISteamNetworkingSockets& sockets, uint16_t port,
    void (*callback)(SteamNetConnectionStatusChangedCallback_t*));
bool connection_has_capacity(ISteamNetworkingSockets& sockets, HSteamNetConnection connection);
bool send_network_messages(ISteamNetworkingSockets& sockets,
    std::span<const NetworkSend> input, std::span<bool> output);
uint64_t network_time_ms();

} // namespace nw::server::detail
