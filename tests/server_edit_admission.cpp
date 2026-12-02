#include <gtest/gtest.h>

#include <nlohmann/json.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/broker_gns.hpp>
#include <nw/server/transport_gns.hpp>

#include <algorithm>
#include <thread>

namespace {
using namespace nw::server;
using Json = nlohmann::json;

class ServerAdmission : public ::testing::Test {
protected:
    Broker broker;
    BrokerTransport broker_transport;
    World world;
    Transport transport;
    BrowserCatalog catalog{.world = 789, .resources = {{1, 0, nw::ResourceType::ifo, "module.ifo", "Module", "gff", true}}};
    CatalogViews views;
    std::array<HSteamNetConnection, 4> clients{};
    std::array<BrokerPlayer, 3> players{};
    BrokerInstance instance{};

    void SetUp() override
    {
        ASSERT_TRUE(initialize_world(world, 789, 4));
        for (size_t i = 0; i < players.size(); ++i) {
            players[i].id = i + 10;
            players[i].credential.fill(static_cast<uint8_t>((i + 1) * 0x11));
        }
        instance.id = 1;
        instance.credential.fill(0xaa);
        const std::array grants{
            BrokerGrant{0, 0},
            BrokerGrant{1, 0},
            BrokerGrant{2, 0},
        };
        ASSERT_TRUE(initialize_broker(broker, players, std::span{&instance, 1}, grants));
        std::string diagnostic;
        const auto seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        for (uint32_t i = 0; i < 64; ++i) {
            const auto port = static_cast<uint16_t>(20000 + (seed + uint64_t{i} * 1009) % 29000);
            if (open_broker_transport(broker_transport, broker, port, diagnostic)) { break; }
        }
        ASSERT_NE(broker_transport.sockets, nullptr) << diagnostic;
        for (uint32_t i = 0; i < 64; ++i) {
            const auto port = static_cast<uint16_t>(20000 + (seed + 503 + uint64_t{i} * 1009) % 29000);
            if (open_brokered_transport(transport, world, {broker_transport.port, instance.credential}, port, diagnostic, {}, {})) { break; }
        }
        ASSERT_NE(transport.sockets, nullptr) << diagnostic;
        views.authority.world = world.incarnation;
        views.authority.service_generation = world.service_generation;
        views.generation = catalog.generation;
        ASSERT_TRUE(attach_catalog_views(transport, views, catalog, diagnostic)) << diagnostic;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!transport.broker_ready && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump());
        }
        ASSERT_TRUE(transport.broker_ready);
    }

    void TearDown() override
    {
        if (transport.sockets) {
            for (auto connection : clients) {
                if (connection != k_HSteamNetConnection_Invalid) {
                    transport.sockets->CloseConnection(connection, 0, "Test complete", false);
                }
            }
        }
        close_transport(transport);
        close_broker_transport(broker_transport);
    }

    bool pump()
    {
        uint32_t received = 0;
        if (broker_transport.sockets) { EXPECT_TRUE(pump_broker_transport(broker_transport, received)); }
        TransportStats stats;
        const bool alive = pump_transport(transport, stats);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return alive;
    }

    HSteamNetConnection connect_port(uint16_t port)
    {
        SteamNetworkingIPAddr address;
        address.SetIPv4(0x7f000001, port);
        const auto connection = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
        EXPECT_NE(connection, k_HSteamNetConnection_Invalid);
        return connection;
    }

    void send_connection(HSteamNetConnection connection, const Json& value)
    {
        const auto text = value.dump();
        ASSERT_EQ(transport.sockets->SendMessageToConnection(connection, text.data(),
                      static_cast<uint32_t>(text.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
            k_EResultOK);
    }

    Json receive_connection(HSteamNetConnection connection)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            if (!pump()) { break; }
            SteamNetworkingMessage_t* message = nullptr;
            if (transport.sockets->ReceiveMessagesOnConnection(connection, &message, 1) == 1) {
                const std::string text(static_cast<const char*>(message->m_pData), static_cast<size_t>(message->m_cbSize));
                message->Release();
                return Json::parse(text, nullptr, false);
            }
        } while (std::chrono::steady_clock::now() < deadline);
        ADD_FAILURE() << "Timed out waiting for broker admission response";
        return {};
    }

    Json admission(size_t player)
    {
        const auto connection = connect_port(broker_transport.port);
        send_connection(connection, {{"version", broker_protocol_version}, {"kind", "admit"}, {"instance", "1"}, {"token", std::string(64, static_cast<char>('1' + player))}});
        const auto result = receive_connection(connection);
        transport.sockets->CloseConnection(connection, 0, "Admission obtained", false);
        EXPECT_TRUE(pump());
        return result;
    }

    Json connect(size_t client, size_t player)
    {
        const auto admitted = admission(player);
        EXPECT_EQ(admitted["status"], "ok");
        clients[client] = connect_port(transport.port);
        send_connection(clients[client], {{"version", protocol_version}, {"kind", "hello"}, {"token", admitted["ticket"]}});
        const auto dependencies = receive_connection(clients[client]);
        if (dependencies["kind"] == "error") { return dependencies; }
        EXPECT_EQ(dependencies["kind"], "module_dependencies");
        send_connection(clients[client], {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", dependencies["world"]}});
        return receive_connection(clients[client]);
    }

    void send(size_t client, const Json& value) { send_connection(clients[client], value); }
    Json receive(size_t client) { return receive_connection(clients[client]); }
};

TEST_F(ServerAdmission, IndependentPlayersReceiveOnlyReadOnlyCatalogReadiness)
{
    const auto before = nw::kernel::objects().object_count();
    for (size_t i = 0; i < 3; ++i) {
        const auto ready = connect(i, i);
        EXPECT_EQ(ready["kind"], "browse_ready");
        EXPECT_FALSE(ready.contains("actor"));
        EXPECT_FALSE(ready.contains("equipment"));
        EXPECT_TRUE(transport.connections[i].subscriptions.rows.empty());
    }
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
}

TEST_F(ServerAdmission, ConsumedTicketAndDuplicatePlayerCannotCreateAnotherSession)
{
    const auto admitted = admission(0);
    clients[0] = connect_port(transport.port);
    send(0, {{"version", protocol_version}, {"kind", "hello"}, {"token", admitted["ticket"]}});
    const auto dependencies = receive(0);
    ASSERT_EQ(dependencies["kind"], "module_dependencies");
    send(0, {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", dependencies["world"]}});
    ASSERT_EQ(receive(0)["kind"], "browse_ready");
    clients[1] = connect_port(transport.port);
    send(1, {{"version", protocol_version}, {"kind", "hello"}, {"token", admitted["ticket"]}});
    EXPECT_EQ(receive(1)["status"], "used_admission");
    const auto duplicate = connect(2, 0);
    EXPECT_EQ(duplicate["status"], "invalid_session");
    EXPECT_EQ(std::count(transport.connected_sessions.begin(), transport.connected_sessions.end(), uint8_t{1}), 1);
}

TEST_F(ServerAdmission, ReconnectRequiresFreshAdmissionAndAdvancesSessionGeneration)
{
    const auto original = connect(0, 0);
    ASSERT_EQ(original["kind"], "browse_ready");
    const auto old = world.sessions[transport.connections[0].session_index].generation;
    const auto session = transport.connections[0].session_index;
    transport.sockets->CloseConnection(clients[0], 0, "Reconnect", false);
    clients[0] = k_HSteamNetConnection_Invalid;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (transport.connected_sessions[session] && std::chrono::steady_clock::now() < deadline) {
        ASSERT_TRUE(pump());
    }
    ASSERT_FALSE(transport.connected_sessions[session]);
    const auto fresh = connect(0, 0);
    ASSERT_EQ(fresh["kind"], "browse_ready");
    EXPECT_GT(world.sessions[session].generation, old);
}

TEST_F(ServerAdmission, ClientCannotForgeBrokerGrantAndBrokerLossRevokesSessions)
{
    ASSERT_EQ(connect(0, 0)["kind"], "browse_ready");
    send(0, {{"version", broker_protocol_version}, {"kind", "redeemed"}, {"status", "ok"}, {"attempt", "1"}, {"player", "999"}, {"world", "789"}});
    EXPECT_EQ(receive(0)["status"], "invalid_input");
    close_broker_transport(broker_transport);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool alive = true;
    while (alive && std::chrono::steady_clock::now() < deadline) {
        alive = pump();
    }
    EXPECT_FALSE(alive);
    EXPECT_TRUE(transport.connections.empty());
    EXPECT_EQ(std::count(transport.connected_sessions.begin(), transport.connected_sessions.end(), uint8_t{1}), 0);
}
} // namespace
