#include "network_gns.hpp"

#include "../log.hpp"

#include <steam/isteamnetworkingutils.h>

#include <chrono>

namespace nw::server::detail {
namespace {
uint32_t owners = 0;

void network_diagnostic(ESteamNetworkingSocketsDebugOutputType, const char* message)
{
    LOG_F(WARNING, "[server/network] {}", message);
}
} // namespace

ReceivedMessages::~ReceivedMessages()
{
    for (auto* message : rows) {
        if (message) { message->Release(); }
    }
}

ISteamNetworkingSockets* acquire_network(std::string& diagnostic)
{
    diagnostic.clear();
    if (owners == UINT32_MAX) {
        diagnostic = "Too many network owners";
        return nullptr;
    }
    if (owners == 0) {
        SteamDatagramErrMsg error{};
        if (!GameNetworkingSockets_Init(nullptr, error)) {
            diagnostic = error;
            return nullptr;
        }
        SteamNetworkingUtils()->SetDebugOutputFunction(k_ESteamNetworkingSocketsDebugOutputType_Warning, network_diagnostic);
    }
    ++owners;
    return SteamNetworkingSockets();
}

void release_network()
{
    if (owners == 0) { return; }
    if (--owners == 0) { GameNetworkingSockets_Kill(); }
}

HSteamListenSocket open_loopback_listener(ISteamNetworkingSockets& sockets, uint16_t port,
    void (*callback)(SteamNetConnectionStatusChangedCallback_t*))
{
    if (port == 0) { return k_HSteamListenSocket_Invalid; }
    SteamNetworkingIPAddr address;
    address.SetIPv4(0x7f000001, port);
    std::array<SteamNetworkingConfigValue_t, 6> options;
    options[0].SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged, reinterpret_cast<void*>(callback));
    options[1].SetInt32(k_ESteamNetworkingConfig_SendBufferSize, network_queue_bytes);
    options[2].SetInt32(k_ESteamNetworkingConfig_RecvBufferSize, network_queue_bytes);
    options[3].SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32_t>(max_message_bytes));
    options[4].SetInt32(k_ESteamNetworkingConfig_SendRateMin, 256 * 1024);
    options[5].SetInt32(k_ESteamNetworkingConfig_SendRateMax, 16 * 1024 * 1024);
    return sockets.CreateListenSocketIP(address, static_cast<int>(options.size()), options.data());
}

bool connection_has_capacity(ISteamNetworkingSockets& sockets, HSteamNetConnection connection)
{
    return connection_has_reliable_capacity(sockets, connection,
        network_queue_bytes - static_cast<int64_t>(max_message_bytes));
}

bool connection_has_reliable_capacity(ISteamNetworkingSockets& sockets, HSteamNetConnection connection,
    int64_t max_pending_bytes)
{
    if (max_pending_bytes < 0) { return false; }
    SteamNetConnectionRealTimeStatus_t status{};
    if (sockets.GetConnectionRealTimeStatus(connection, &status, 0, nullptr) != k_EResultOK) { return false; }
    const int64_t pending = int64_t{status.m_cbPendingReliable} + status.m_cbPendingUnreliable + status.m_cbSentUnackedReliable;
    return pending >= 0 && pending <= max_pending_bytes;
}

bool connection_has_unreliable_capacity(ISteamNetworkingSockets& sockets, HSteamNetConnection connection,
    int64_t max_pending_bytes)
{
    if (max_pending_bytes < 0) { return false; }
    SteamNetConnectionRealTimeStatus_t status{};
    if (sockets.GetConnectionRealTimeStatus(connection, &status, 0, nullptr) != k_EResultOK) { return false; }
    return status.m_cbPendingUnreliable >= 0 && status.m_cbPendingUnreliable <= max_pending_bytes;
}

bool send_network_messages(ISteamNetworkingSockets& sockets,
    std::span<const NetworkSend> input, std::span<bool> output)
{
    if (input.size() != output.size()) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& row = input[i];
        output[i] = !row.bytes.empty() && row.bytes.size() <= max_message_bytes
            && connection_has_capacity(sockets, row.connection)
            && sockets.SendMessageToConnection(row.connection, row.bytes.data(),
                   static_cast<uint32_t>(row.bytes.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr)
                == k_EResultOK;
    }
    return true;
}

bool send_unreliable_messages(ISteamNetworkingSockets& sockets,
    std::span<const NetworkSend> input, std::span<bool> output,
    int64_t max_pending_bytes)
{
    if (input.size() != output.size()) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& row = input[i];
        output[i] = !row.bytes.empty() && row.bytes.size() <= max_message_bytes
            && connection_has_unreliable_capacity(sockets, row.connection, max_pending_bytes)
            && sockets.SendMessageToConnection(row.connection, row.bytes.data(),
                   static_cast<uint32_t>(row.bytes.size()), k_nSteamNetworkingSend_UnreliableNoNagle, nullptr)
                == k_EResultOK;
    }
    return true;
}
} // namespace nw::server::detail
