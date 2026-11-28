#pragma once

#include "broker_protocol.hpp"

#include <absl/container/flat_hash_map.h>
#include <steam/steamnetworkingsockets.h>

namespace nw::server {

struct BrokerConnection {
    HSteamNetConnection handle = k_HSteamNetConnection_Invalid;
    uint32_t instance = UINT32_MAX;
    uint64_t world = 0;
    uint64_t opened = 0;
    bool closed = false;
};

struct BrokerTransport {
    Broker* broker = nullptr; // owner-thread borrow, outlives open transport
    ISteamNetworkingSockets* sockets = nullptr;
    HSteamListenSocket listener = k_HSteamListenSocket_Invalid;
    HSteamNetPollGroup poll_group = k_HSteamNetPollGroup_Invalid;
    std::vector<BrokerConnection> connections;
    absl::flat_hash_map<HSteamNetConnection, uint32_t> connection_indices;
    uint16_t port = 0;
};

// One broker role per process, loopback-only. Member registration is bound to
// its authenticated connection. An unauthenticated/client admission connection
// lasts at most five seconds. No ordinary editing/gameplay packets are relayed.
bool open_broker_transport(BrokerTransport& transport, Broker& broker,
    uint16_t port, std::string& diagnostic);
bool pump_broker_transport(BrokerTransport& transport, uint32_t& received);
void close_broker_transport(BrokerTransport& transport);

} // namespace nw::server
