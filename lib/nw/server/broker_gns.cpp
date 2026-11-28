#include "broker_gns.hpp"

#include "network_gns.hpp"

namespace nw::server {
namespace {
BrokerTransport* active_broker = nullptr;

void disconnect(BrokerTransport& transport, BrokerConnection& connection, const char* reason)
{
    if (connection.closed) { return; }
    transport.sockets->CloseConnection(connection.handle, k_ESteamNetConnectionEnd_App_Generic, reason, false);
    connection.closed = true;
}

void connection_changed(SteamNetConnectionStatusChangedCallback_t* event)
{
    if (!active_broker) { return; }
    auto& transport = *active_broker;
    const auto found = transport.connection_indices.find(event->m_hConn);
    if (event->m_info.m_eState == k_ESteamNetworkingConnectionState_Connecting
        && event->m_info.m_hListenSocket == transport.listener) {
        if (found != transport.connection_indices.end()) { return; }
        const auto capacity = transport.broker->players.size() + transport.broker->instances.size();
        if (transport.connections.size() >= capacity) {
            transport.sockets->CloseConnection(event->m_hConn, k_ESteamNetConnectionEnd_App_Generic, "Broker connection capacity reached", false);
            return;
        }
        const auto index = static_cast<uint32_t>(transport.connections.size());
        transport.connections.push_back({event->m_hConn, UINT32_MAX, 0, detail::network_time_ms()});
        transport.connection_indices.emplace(event->m_hConn, index);
        if (transport.sockets->AcceptConnection(event->m_hConn) != k_EResultOK
            || !transport.sockets->SetConnectionPollGroup(event->m_hConn, transport.poll_group)) {
            disconnect(transport, transport.connections[index], "Broker connection setup failed");
        }
    } else if (found != transport.connection_indices.end()
        && (event->m_info.m_eState == k_ESteamNetworkingConnectionState_ClosedByPeer
            || event->m_info.m_eState == k_ESteamNetworkingConnectionState_ProblemDetectedLocally)) {
        disconnect(transport, transport.connections[found->second], "Broker peer disconnected");
    }
}

void remove_closed_connections(BrokerTransport& transport)
{
    for (size_t i = 0; i < transport.connections.size();) {
        auto& connection = transport.connections[i];
        if (!connection.closed) {
            ++i;
            continue;
        }
        const std::array rows{MemberDisconnect{connection.instance, connection.world}};
        unregister_members(*transport.broker, rows);
        transport.connection_indices.erase(connection.handle);
        if (i + 1 != transport.connections.size()) {
            connection = transport.connections.back();
            transport.connection_indices[connection.handle] = static_cast<uint32_t>(i);
        }
        transport.connections.pop_back();
    }
}

void process(BrokerTransport& transport, BrokerConnection& connection, const BrokerMessage& message, BrokerReply& reply)
{
    auto& broker = *transport.broker;
    if (message.kind == BrokerMessageKind::register_member) {
        reply.kind = BrokerReplyKind::registered;
        if (connection.instance != UINT32_MAX) {
            reply.status = Status::invalid_session;
            return;
        }
        const std::array input{MemberRegistration{message.token, message.world, message.port}};
        std::array<MemberResult, 1> output;
        register_members(broker, input, output);
        reply.status = output[0].status;
        if (reply.status == Status::ok) {
            connection.instance = output[0].instance;
            connection.world = message.world;
            reply.instance = broker.instances[connection.instance].id;
            reply.world = message.world;
        }
    } else if (message.kind == BrokerMessageKind::admit) {
        reply.kind = BrokerReplyKind::admission;
        if (connection.instance != UINT32_MAX) {
            reply.status = Status::forbidden;
            return;
        }
        const std::array input{AdmissionRequest{message.token, message.instance}};
        std::array<AdmissionResult, 1> output;
        issue_admissions(broker, input, detail::network_time_ms(), output);
        reply.status = output[0].status;
        reply.ticket = output[0].ticket;
        reply.instance = output[0].instance;
        reply.world = output[0].world;
        reply.port = output[0].port;
    } else {
        reply.kind = BrokerReplyKind::redeemed;
        reply.attempt = message.attempt;
        if (connection.instance == UINT32_MAX) {
            reply.status = Status::forbidden;
            return;
        }
        const std::array input{RedemptionRequest{connection.instance, message.token, message.attempt}};
        std::array<RedemptionResult, 1> output;
        redeem_admissions(broker, input, detail::network_time_ms(), output);
        reply.status = output[0].status;
        reply.player = output[0].player;
        reply.world = output[0].world;
    }
}
} // namespace

bool open_broker_transport(BrokerTransport& transport, Broker& broker, uint16_t port, std::string& diagnostic)
{
    diagnostic.clear();
    if (active_broker || transport.sockets || broker.players.empty() || broker.instances.empty() || port == 0) {
        diagnostic = "Invalid broker lifecycle or port";
        return false;
    }
    transport.connections.reserve(broker.players.size() + broker.instances.size());
    transport.connection_indices.reserve(broker.players.size() + broker.instances.size());
    transport.sockets = detail::acquire_network(diagnostic);
    if (!transport.sockets) { return false; }
    transport.broker = &broker;
    transport.port = port;
    active_broker = &transport;
    transport.poll_group = transport.sockets->CreatePollGroup();
    transport.listener = detail::open_loopback_listener(*transport.sockets, port, connection_changed);
    if (transport.poll_group == k_HSteamNetPollGroup_Invalid || transport.listener == k_HSteamListenSocket_Invalid) {
        diagnostic = "Could not open loopback broker listener";
        close_broker_transport(transport);
        return false;
    }
    return true;
}

bool pump_broker_transport(BrokerTransport& transport, uint32_t& received)
{
    received = 0;
    if (active_broker != &transport || !transport.sockets) { return false; }
    transport.sockets->RunCallbacks();
    const auto now = detail::network_time_ms();
    for (auto& connection : transport.connections) {
        if (connection.instance == UINT32_MAX && now - connection.opened >= 5000) {
            disconnect(transport, connection, "Admission connection expired");
        }
    }
    remove_closed_connections(transport);
    detail::ReceivedMessages messages;
    const int count = transport.sockets->ReceiveMessagesOnPollGroup(transport.poll_group, messages.rows.data(), static_cast<int>(messages.rows.size()));
    if (count < 0) { return false; }
    for (int i = 0; i < count; ++i) {
        auto*& message = messages.rows[static_cast<size_t>(i)];
        const auto handle = message->m_conn;
        std::array<BrokerMessage, 1> decoded;
        std::array<Status, 1> status{Status::invalid_input};
        if (message->m_cbSize > 0 && message->m_cbSize <= static_cast<int>(max_message_bytes)) {
            const std::array input{std::string_view{static_cast<const char*>(message->m_pData), static_cast<size_t>(message->m_cbSize)}};
            decode_broker_messages(input, decoded, status);
        }
        message->Release();
        message = nullptr;
        ++received;
        const auto found = transport.connection_indices.find(handle);
        if (found == transport.connection_indices.end()) { continue; }
        auto& connection = transport.connections[found->second];
        if (connection.closed) { continue; }
        if (!detail::connection_has_capacity(*transport.sockets, handle)) {
            disconnect(transport, connection, "Broker response queue unavailable");
            continue;
        }
        std::array<BrokerReply, 1> replies;
        replies[0].status = status[0];
        if (status[0] == Status::ok) { process(transport, connection, decoded[0], replies[0]); }
        std::array<std::string, 1> output;
        encode_broker_replies(replies, output);
        const std::array writes{detail::NetworkSend{handle, output[0]}};
        std::array<bool, 1> sent{};
        detail::send_network_messages(*transport.sockets, writes, sent);
        if (!sent[0]) { disconnect(transport, connection, "Broker send failed"); }
    }
    remove_closed_connections(transport);
    return true;
}

void close_broker_transport(BrokerTransport& transport)
{
    if (active_broker != &transport) { return; }
    for (auto& connection : transport.connections) {
        disconnect(transport, connection, "Broker shutdown");
    }
    remove_closed_connections(transport);
    // Closing the listener first destroys accepted connections ungracefully,
    // preventing the edit host from observing the explicit broker shutdown.
    if (transport.listener != k_HSteamListenSocket_Invalid) { transport.sockets->CloseListenSocket(transport.listener); }
    if (transport.poll_group != k_HSteamNetPollGroup_Invalid) { transport.sockets->DestroyPollGroup(transport.poll_group); }
    active_broker = nullptr;
    detail::release_network();
    transport = {};
}

} // namespace nw::server
