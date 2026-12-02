#include <gtest/gtest.h>

#include "../tools/client/browser_connection.hpp"

#include <nlohmann/json.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/transport_gns.hpp>

#include <thread>

namespace {
using namespace nw::server;
using Json = nlohmann::json;

class ServerTransport : public ::testing::Test {
protected:
    World world;
    Transport transport;
    BrowserCatalog catalog{.world = 456, .resources = {{1, 0, nw::ResourceType::ifo, "module.ifo", "Module", "gff", true}}};
    CatalogViews views;
    std::array<HSteamNetConnection, 2> clients{};
    std::array<AccessToken, 2> credentials{};

    void SetUp() override
    {
        nw::kernel::services().shutdown();
        nw::kernel::services().start();
        ASSERT_TRUE(initialize_world(world, 456, 2));
        credentials[0].fill(0x11);
        credentials[1].fill(0x22);
        std::string diagnostic;
        // GNS requires an explicit port. Stride across ports below Windows'
        // ephemeral range so excluded Hyper-V port blocks cannot trap retries.
        const auto seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        for (uint32_t i = 0; i < 64; ++i) {
            const auto port = static_cast<uint16_t>(20000 + (seed + uint64_t{i} * 1009) % 29000);
            if (open_transport(transport, world, credentials, port, diagnostic, {}, {})) { break; }
        }
        ASSERT_NE(transport.sockets, nullptr) << diagnostic;
        views.authority.world = world.incarnation;
        views.authority.service_generation = world.service_generation;
        views.generation = catalog.generation;
        ASSERT_TRUE(attach_catalog_views(transport, views, catalog, diagnostic)) << diagnostic;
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
    }

    void pump()
    {
        TransportStats stats;
        EXPECT_TRUE(pump_transport(transport, stats));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    Json receive(size_t client)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            SteamNetworkingMessage_t* message = nullptr;
            if (transport.sockets->ReceiveMessagesOnConnection(clients[client], &message, 1) == 1) {
                const std::string text(static_cast<const char*>(message->m_pData), static_cast<size_t>(message->m_cbSize));
                message->Release();
                return Json::parse(text, nullptr, false);
            }
        } while (std::chrono::steady_clock::now() < deadline);
        ADD_FAILURE() << "Timed out waiting for loopback response";
        return {};
    }

    void send(size_t client, const Json& message)
    {
        const auto text = message.dump();
        ASSERT_EQ(transport.sockets->SendMessageToConnection(clients[client], text.data(),
                      static_cast<uint32_t>(text.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
            k_EResultOK);
    }

    Json authenticate(size_t client)
    {
        SteamNetworkingIPAddr address;
        address.SetIPv4(0x7f000001, transport.port);
        clients[client] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
        EXPECT_NE(clients[client], k_HSteamNetConnection_Invalid);
        send(client, {{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, client == 0 ? '1' : '2')}});
        return receive(client);
    }

    Json connect(size_t client)
    {
        const auto dependencies = authenticate(client);
        EXPECT_EQ(dependencies["kind"], "module_dependencies");
        send(client, {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", dependencies["world"]}});
        return receive(client);
    }

    Json catalog_request()
    {
        const BrowserMessage request{.kind = BrowserMessageKind::catalog_request, .world = catalog.world, .generation = catalog.generation, .request = 1};
        std::string wire;
        EXPECT_TRUE(encode_browser_messages({&request, 1}, {&wire, 1}));
        return Json::parse(wire);
    }

    void standalone(bool bypass_authentication = false)
    {
        const auto port = transport.port;
        close_transport(transport);
        world.sessions.resize(1);
        std::string diagnostic;
        ASSERT_TRUE(open_browser_transport(transport, world, bypass_authentication ? AccessToken{} : credentials[0],
            catalog, port, diagnostic, {}, {}, bypass_authentication))
            << diagnostic;
    }
};

TEST_F(ServerTransport, LocalBypassStillRequiresHelloAndDependencyReadiness)
{
    standalone(true);
    SteamNetworkingIPAddr address;
    address.SetIPv4(0x7f000001, transport.port);
    clients[0] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
    ASSERT_NE(clients[0], k_HSteamNetConnection_Invalid);
    send(0, {{"version", protocol_version}, {"kind", "hello"}});
    const auto dependencies = receive(0);
    ASSERT_EQ(dependencies["kind"], "module_dependencies");
    send(0, catalog_request());
    EXPECT_EQ(receive(0)["status"], "invalid_input");
    send(0, {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", "456"}});
    const auto page = receive(0);
    EXPECT_EQ(page["kind"], "browse_ready");
    EXPECT_EQ(page["total"], 1);
    send(0, {{"version", protocol_version}, {"kind", "inspect"}, {"world", "456"}, {"actor", "1"}});
    const auto view = receive(0);
    EXPECT_EQ(view["status"], "invalid_input");
}

TEST_F(ServerTransport, DependencyGateRejectsEarlyWorldRequests)
{
    const auto dependencies = authenticate(0);
    ASSERT_EQ(dependencies["kind"], "module_dependencies");
    EXPECT_EQ(dependencies["haks"], Json::array());
    EXPECT_EQ(dependencies["tlk"], "");
    send(0, catalog_request());
    EXPECT_EQ(receive(0)["status"], "invalid_input");
    send(0, {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", "455"}});
    EXPECT_EQ(receive(0)["status"], "wrong_world");
    send(0, {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", dependencies["world"]}});
    EXPECT_EQ(receive(0)["kind"], "browse_ready");
    send(0, {{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", dependencies["world"]}});
    EXPECT_EQ(receive(0)["status"], "invalid_input");
}

TEST_F(ServerTransport, BrowserRejectsWrongCredentialAndReconnectsWithoutActorGrants)
{
    standalone();
    SteamNetworkingIPAddr address;
    address.SetIPv4(0x7f000001, transport.port);
    clients[0] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
    send(0, {{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, 'f')}});
    SteamNetConnectionInfo_t info{};
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        pump();
        ASSERT_TRUE(transport.sockets->GetConnectionInfo(clients[0], &info));
        if (info.m_eState == k_ESteamNetworkingConnectionState_ClosedByPeer) { break; }
    } while (std::chrono::steady_clock::now() < deadline);
    ASSERT_EQ(info.m_eState, k_ESteamNetworkingConnectionState_ClosedByPeer);
    transport.sockets->CloseConnection(clients[0], 0, "Wrong token rejected", false);

    const auto page = connect(0);
    ASSERT_EQ(page["kind"], "browse_ready");
    transport.sockets->CloseConnection(clients[0], 0, "Reconnect", false);
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!transport.connections.empty() && std::chrono::steady_clock::now() < deadline) {
        pump();
    }
    ASSERT_TRUE(transport.connections.empty());
    ASSERT_EQ(connect(0)["kind"], "browse_ready");
}

TEST_F(ServerTransport, IndependentCredentialsBrowseWithoutCreatingObjectsOrSubscriptions)
{
    const auto count = nw::kernel::objects().object_count();
    EXPECT_EQ(connect(0)["kind"], "browse_ready");
    EXPECT_EQ(connect(1)["kind"], "browse_ready");
    ASSERT_EQ(transport.connections.size(), 2u);
    EXPECT_NE(transport.connections[0].session_index, transport.connections[1].session_index);
    for (size_t i = 0; i < clients.size(); ++i) {
        send(i, catalog_request());
        const auto page = receive(i);
        EXPECT_EQ(page["kind"], "browse_catalog");
        EXPECT_EQ(page["rows"].size(), 1u);
        EXPECT_TRUE(transport.connections[i].subscriptions.rows.empty());
    }
    EXPECT_EQ(nw::kernel::objects().object_count(), count);
}

TEST_F(ServerTransport, RetiredEquipmentRequestsCannotReadOrMutateNativeObjects)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    item->name.add(nw::LanguageID::english, "Unchanged");
    const auto before = item->name;
    ASSERT_EQ(connect(0)["kind"], "browse_ready");
    for (const auto* kind : {"inspect", "subscribe", "equipment"}) {
        send(0, {{"version", protocol_version}, {"kind", kind}, {"world", "456"}, {"actor", std::to_string(item->handle().to_ull())}});
        const auto denied = receive(0);
        EXPECT_EQ(denied["status"], "invalid_input");
        EXPECT_FALSE(denied.contains("inventory"));
    }
    EXPECT_EQ(item->name, before);
    nw::kernel::objects().destroy(item->handle());
}

TEST_F(ServerTransport, RevocationDisconnectsEvenBeforeAnyViewAndReconnectAdvancesGeneration)
{
    ASSERT_EQ(connect(0)["kind"], "browse_ready");
    const auto old = world.sessions[0].generation;
    const uint32_t slot = 0;
    Status result;
    ASSERT_TRUE(advance_session_generations(world, {&slot, 1}, {&result, 1}));
    ASSERT_EQ(result, Status::ok);
    pump();
    EXPECT_TRUE(transport.connections.empty());
    transport.sockets->CloseConnection(clients[0], 0, "Revoked", false);
    ASSERT_EQ(connect(0)["kind"], "browse_ready");
    EXPECT_GT(world.sessions[0].generation, old);
}

TEST_F(ServerTransport, InvalidCredentialClosesConnectionWithoutGrant)
{
    SteamNetworkingIPAddr address;
    address.SetIPv4(0x7f000001, transport.port);
    clients[0] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
    ASSERT_NE(clients[0], k_HSteamNetConnection_Invalid);
    send(0, {{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, '3')}});
    SteamNetConnectionInfo_t info{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        pump();
        ASSERT_TRUE(transport.sockets->GetConnectionInfo(clients[0], &info));
        if (info.m_eState == k_ESteamNetworkingConnectionState_ClosedByPeer) { break; }
    } while (std::chrono::steady_clock::now() < deadline);
    EXPECT_EQ(info.m_eState, k_ESteamNetworkingConnectionState_ClosedByPeer);
}

TEST(ServerTransportRunMode, EnforcesSessionLimitsAndDecouplesWorkspaceAttachment)
{
    nw::kernel::services().shutdown();
    nw::kernel::services().start();

    World world;
    ASSERT_TRUE(initialize_world(world, 789, live_session_limit));

    BrowserCatalog catalog{.world = 789, .resources = {{1, 0, nw::ResourceType::ifo, "module.ifo", "Module", "gff", true}}};
    AccessToken token{};
    token.fill(0x55);
    Transport transport;
    std::string diagnostic;
    const auto seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    for (uint32_t i = 0; i < 64; ++i) {
        const auto port = static_cast<uint16_t>(20000 + (seed + uint64_t{i} * 1009) % 29000);
        if (open_browser_transport(transport, world, token, catalog, port, diagnostic, {}, {}, true)) { break; }
    }
    ASSERT_NE(transport.sockets, nullptr) << diagnostic;
    EXPECT_EQ(transport.connection_capacity, live_session_limit);

    // 256 sessions exceeds edit/preview limits, so only live_game is accepted.
    EXPECT_FALSE(configure_transport_run_mode(transport, RunMode::edit_workspace, diagnostic));
    EXPECT_FALSE(configure_transport_run_mode(transport, RunMode::preview_game, diagnostic));
    ASSERT_TRUE(configure_transport_run_mode(transport, RunMode::live_game, diagnostic)) << diagnostic;
    EXPECT_EQ(transport.run_mode, RunMode::live_game);
    EXPECT_EQ(transport.max_messages_per_pump, transport_live_messages_per_pump);
    EXPECT_EQ(transport.max_pump_ns, transport_live_pump_budget_ns);

    // Workspace store attachment is explicitly rejected in live_game mode.
    WorkspaceStore store;
    EXPECT_FALSE(attach_workspace_transport(transport, store, "rollnw.workspace/1;operations=0", diagnostic));

    TransportStats stats;
    EXPECT_TRUE(pump_transport(transport, stats));
    close_transport(transport);
}
} // namespace
