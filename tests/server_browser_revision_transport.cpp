#include "server_view_fixtures.hpp"

#include "../tools/client/browser_connection.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/server/network_gns.hpp>
#include <nw/server/transport_gns.hpp>
#include <nw/server/workspace_files.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <steam/isteamnetworkingutils.h>

#include <fstream>
#include <thread>

namespace {
using namespace nw::server;
using Json = nlohmann::json;
namespace fs = std::filesystem;

class BrowserRevisionTransport : public ::testing::Test {
protected:
    fs::path project;
    WorkspaceStore store;
    WorkspaceStream stream;
    World world;
    Transport transport;
    BrowserCatalog catalog;
    AccessToken owner{};
    std::array<HSteamNetConnection, 3> clients{};
    std::string error;
    std::string area = R"({"name":"Original area","unknown":{"retained":true}})";
    const std::string unchanged = "unchanged content";

    void write(std::string_view path, std::string_view bytes)
    {
        const auto target = project / fs::path{path};
        fs::create_directories(target.parent_path());
        std::ofstream output{target, std::ios::binary};
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(output.good());
    }
    void SetUp() override
    {
        project = fs::temp_directory_path() / ("rollnw-browser-revisions-" + detail::workspace_random_token());
        write("rollnw.json", R"({"format":"rollnw.module","version":1,"module":"shared/module.ifo.json","roots":{"shared":"shared"}})");
        write("shared/module.ifo.json", "{}");
        write("shared/area.caf.json", area);
        write("shared/unchanged.bin", unchanged);
        ASSERT_TRUE(store.create(project, error)) << error;
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const WorkspaceStreamGrant grant{"owner", now};
        ASSERT_TRUE(store.create_streams(std::span{&grant, 1}, std::span{&stream, 1}, error)) << error;
        ASSERT_TRUE(initialize_world(world, 456, 3));
        catalog.world = world.incarnation;
        catalog.resources = {{1, static_cast<uint32_t>(area.size()), nw::ResourceType::caf, "shared/area.caf.json", "Original area", "json", false},
            {2, static_cast<uint32_t>(unchanged.size()), nw::ResourceType::txt, "shared/unchanged.bin", "Unchanged", "binary", false},
            {3, 5, nw::ResourceType::caf, "shared/area.tiles", "Original area", "tiles", false}};
        catalog.sources = {{project / "shared/area.caf.json", fs::last_write_time(project / "shared/area.caf.json")},
            {project / "shared/unchanged.bin", fs::last_write_time(project / "shared/unchanged.bin")},
            {{}, {}, nullptr, "tiles"}};
        owner.fill(0x11);
        const auto seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        for (uint32_t i = 0; i < 64; ++i) {
            const auto port = static_cast<uint16_t>(20000 + (seed + uint64_t{i} * 1009) % 29000);
            if (open_browser_transport(transport, world, owner, catalog, port, error, {}, {})) { break; }
        }
        ASSERT_NE(transport.sockets, nullptr) << error;
        ASSERT_TRUE(attach_workspace_transport(transport, store, std::string(64, 'b'), error)) << error;
    }
    void TearDown() override
    {
        if (transport.sockets) {
            for (auto client : clients) {
                if (client != k_HSteamNetConnection_Invalid) { transport.sockets->CloseConnection(client, 0, "Test complete", false); }
            }
        }
        close_transport(transport);
        store.close();
        fs::remove_all(project);
    }
    void pump()
    {
        TransportStats stats;
        EXPECT_TRUE(pump_transport(transport, stats));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    void send_wire(size_t client, std::string_view bytes)
    {
        ASSERT_EQ(transport.sockets->SendMessageToConnection(clients[client], bytes.data(), static_cast<uint32_t>(bytes.size()),
                      k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
            k_EResultOK);
    }
    void send(size_t client, const BrowserMessage& request)
    {
        std::string wire;
        ASSERT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&wire, 1}));
        send_wire(client, wire);
    }
    std::string receive_wire(size_t client)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            SteamNetworkingMessage_t* message = nullptr;
            if (transport.sockets->ReceiveMessagesOnConnection(clients[client], &message, 1) == 1) {
                std::string bytes{static_cast<const char*>(message->m_pData), static_cast<size_t>(message->m_cbSize)};
                message->Release();
                return bytes;
            }
        } while (std::chrono::steady_clock::now() < deadline);
        ADD_FAILURE() << "Timed out waiting for browser response";
        return {};
    }
    BrowserMessage receive(size_t client)
    {
        const auto wire = receive_wire(client);
        const std::string_view input{wire};
        BrowserMessage result;
        EXPECT_TRUE(decode_browser_messages(std::span{&input, 1}, std::span{&result, 1})) << wire;
        return result;
    }
    BrowserMessage connect(size_t client)
    {
        SteamNetworkingIPAddr address;
        address.SetIPv4(0x7f000001, transport.port);
        clients[client] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
        EXPECT_NE(clients[client], k_HSteamNetConnection_Invalid);
        send_wire(client, Json{{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, '1')}}.dump());
        EXPECT_EQ(Json::parse(receive_wire(client))["kind"], "module_dependencies");
        send_wire(client, Json{{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", "456"}}.dump());
        const auto result = receive(client);
        EXPECT_EQ(result.kind, BrowserMessageKind::ready);
        return result;
    }
    BrowserMessage resources(uint64_t request, uint64_t revision, uint32_t offset = 0)
    {
        return {.kind = BrowserMessageKind::resources_request, .world = catalog.world, .generation = catalog.generation, .request = request, .resources = {{1, offset}}, .content_revision = revision};
    }
    void ack(size_t client, uint64_t revision)
    {
        send(client, {.kind = BrowserMessageKind::revision_ack, .world = catalog.world, .generation = catalog.generation, .content_revision = revision});
    }
    void await_barrier()
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (browser_publication_pending(transport) && std::chrono::steady_clock::now() < deadline) {
            pump();
        }
        ASSERT_FALSE(browser_publication_pending(transport));
    }
    void fill_output(Connection& peer)
    {
        ASSERT_TRUE(SteamNetworkingUtils()->SetConnectionConfigValueInt32(peer.handle, k_ESteamNetworkingConfig_SendRateMin, 1024));
        ASSERT_TRUE(SteamNetworkingUtils()->SetConnectionConfigValueInt32(peer.handle, k_ESteamNetworkingConfig_SendRateMax, 1024));
        const std::string filler(60 * 1024, 'x');
        for (int i = 0; i < 4; ++i) {
            ASSERT_EQ(transport.sockets->SendMessageToConnection(peer.handle, filler.data(), static_cast<uint32_t>(filler.size()),
                          k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
                k_EResultOK);
        }
        ASSERT_FALSE(detail::connection_has_capacity(*transport.sockets, peer.handle));
    }
    void prepare(std::string_view bytes, PreparedCatalogUpdates& metadata, PreparedBrowserPublication& notification)
    {
        const std::array patches{ResourcePatchRow{1, static_cast<uint32_t>(bytes.size()), "Updated area", true},
            ResourcePatchRow{3, 5, "Updated area", false}};
        ASSERT_TRUE(prepare_catalog_updates(catalog, patches, metadata, error)) << error;
        ASSERT_TRUE(prepare_browser_publication(transport, metadata, notification, error)) << error;
    }
    void stage(std::string_view bytes)
    {
        const auto sequence = store.commit_sequence() + 1;
        WorkspaceOperationCommit operation;
        operation.request = {store.token(), stream.number, sequence, detail::workspace_digest(std::string{bytes} + std::to_string(sequence))};
        operation.documents = {{"shared/area.caf.json", detail::workspace_digest(area), 1024}};
        operation.operations = "synthetic typed operation";
        operation.history = {{WorkspaceHistoryMutationKind::insert, sequence, {}, "synthetic forward history", "synthetic inverse history"}};
        WorkspaceOutcome outcome;
        ASSERT_TRUE(store.commit_operations(std::span{&operation, 1}, std::span{&outcome, 1}, error)) << error;
        ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
        const WorkspaceChange change{"shared/area.caf.json", detail::workspace_digest(area), std::string{bytes}};
        ASSERT_TRUE(store.stage_checkpoint(sequence, std::span{&change, 1}, error)) << error;
    }
    void publish(std::string bytes)
    {
        PreparedCatalogUpdates metadata;
        PreparedBrowserPublication notification;
        prepare(bytes, metadata, notification);
        ASSERT_TRUE(notification.ready());
        stage(bytes);
        ASSERT_TRUE(store.drain_pending_files(error)) << error;
        ASSERT_TRUE(publish_browser_publication(transport, catalog, std::move(metadata), std::move(notification), error)) << error;
        EXPECT_FALSE(notification.ready());
        area = std::move(bytes);
    }
};

TEST_F(BrowserRevisionTransport, TwoPeersCheckpointShrinkingFilesThenReadAfterAcknowledgment)
{
    EXPECT_EQ(connect(0).content_revision, 1u);
    EXPECT_EQ(connect(1).content_revision, 1u);
    const auto old_size = static_cast<uint32_t>(area.size());
    publish(R"({"name":"New"})");
    ASSERT_TRUE(browser_publication_pending(transport));
    send(0, resources(1, 1, old_size - 1)); // Old offset is now outside the file.
    const auto first = receive(0);
    EXPECT_EQ(first.kind, BrowserMessageKind::resource_patch);
    EXPECT_EQ(first.previous_revision, 1u);
    EXPECT_EQ(first.content_revision, 2u);
    ASSERT_EQ(first.patches.size(), 2u);
    EXPECT_TRUE(first.patches[0].content_changed);
    EXPECT_FALSE(first.patches[1].content_changed);
    EXPECT_EQ(receive(1).kind, BrowserMessageKind::resource_patch);
    const auto stale = receive(0);
    EXPECT_EQ(stale.kind, BrowserMessageKind::resource_retry);
    EXPECT_EQ(stale.request, 1u);
    EXPECT_EQ(stale.previous_revision, 1u);
    EXPECT_EQ(stale.content_revision, 2u);
    send(1, resources(2, 2)); // Current requests also wait for the ACK.
    EXPECT_EQ(receive(1).kind, BrowserMessageKind::resource_retry);
    ack(0, 2);
    pump();
    ASSERT_TRUE(browser_publication_pending(transport));
    ack(1, 2);
    await_barrier();
    auto mixed = resources(3, 2);
    mixed.resources.push_back({2, 4});
    send(0, mixed);
    const auto chunks = receive(0);
    EXPECT_EQ(chunks.kind, BrowserMessageKind::chunks);
    ASSERT_EQ(chunks.chunks.size(), 2u);
    EXPECT_EQ(chunks.chunks[0].bytes, area);
    EXPECT_EQ(chunks.chunks[1].bytes, unchanged.substr(4));
    EXPECT_EQ(transport.connections.size(), 2u);
    EXPECT_EQ(catalog.generation, 1u);
    EXPECT_EQ(store.files_sequence(), 1);
}

TEST_F(BrowserRevisionTransport, OlderQueuedReplyPrecedesPatchAndLaterCheckpointKeepsConnection)
{
    connect(0);
    send(0, resources(7, 1));
    // Process the request, retaining its already queued old reply on the client.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool handled = false;
    do {
        TransportStats stats;
        ASSERT_TRUE(pump_transport(transport, stats));
        handled = stats.received != 0;
        if (!handled) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    } while (!handled && std::chrono::steady_clock::now() < deadline);
    ASSERT_TRUE(handled);
    const auto original = area;
    auto same_size = area;
    same_size[10] = 'X';
    publish(same_size);
    const auto old = receive(0);
    ASSERT_EQ(old.kind, BrowserMessageKind::chunks);
    EXPECT_EQ(old.content_revision, 1u);
    EXPECT_EQ(old.chunks[0].bytes, original);
    EXPECT_EQ(receive(0).kind, BrowserMessageKind::resource_patch);
    ack(0, 2);
    await_barrier();
    publish(R"({"name":"Third"})");
    EXPECT_EQ(receive(0).content_revision, 3u);
    ack(0, 3);
    await_barrier();
    send(0, resources(8, 3));
    EXPECT_EQ(receive(0).chunks[0].bytes, area);
    EXPECT_EQ(transport.connections.size(), 1u);
}

TEST_F(BrowserRevisionTransport, NewPeerGetsCurrentBaselineAndDoesNotExtendOlderBarrier)
{
    connect(0);
    connect(1);
    publish("{}");
    EXPECT_EQ(receive(0).content_revision, 2u);
    EXPECT_EQ(receive(1).content_revision, 2u);
    const auto newest = connect(2);
    EXPECT_EQ(newest.kind, BrowserMessageKind::ready);
    EXPECT_EQ(newest.content_revision, 2u);
    send(2, resources(9, 2));
    EXPECT_EQ(receive(2).kind, BrowserMessageKind::chunks);
    PreparedCatalogUpdates next;
    const ResourcePatchRow row{1, 2, "Later", true};
    ASSERT_TRUE(prepare_catalog_updates(catalog, std::span{&row, 1}, next, error)) << error;
    PreparedBrowserPublication blocked;
    EXPECT_FALSE(prepare_browser_publication(transport, next, blocked, error));
    EXPECT_FALSE(blocked.ready());
    ack(0, 2);
    ack(1, 2);
    await_barrier();
    EXPECT_TRUE(prepare_browser_publication(transport, next, blocked, error)) << error;
}

TEST_F(BrowserRevisionTransport, PaginationRetainsPrefixAndRetriesLaterPagesAtCurrentRevision)
{
    for (uint32_t id = 4; id <= 30; ++id) {
        catalog.resources.push_back({id, static_cast<uint32_t>(unchanged.size()), nw::ResourceType::txt,
            "shared/extra" + std::to_string(id) + ".txt", "Original label", "binary", false});
        catalog.sources.push_back(catalog.sources[1]);
    }
    EXPECT_EQ(connect(0).total, 30u);
    BrowserMessage page{.kind = BrowserMessageKind::catalog_request, .world = catalog.world, .generation = catalog.generation, .request = 20};
    send(0, page);
    const auto first = receive(0);
    ASSERT_EQ(first.catalog.size(), browser_page_size);
    EXPECT_EQ(first.catalog.front().name, "Original area");
    PreparedCatalogUpdates metadata;
    PreparedBrowserPublication notification;
    const std::array patches{ResourcePatchRow{1, 2, "Updated area", true},
        ResourcePatchRow{26, static_cast<uint32_t>(unchanged.size()), "Later page label", false}};
    ASSERT_TRUE(prepare_catalog_updates(catalog, patches, metadata, error)) << error;
    ASSERT_TRUE(prepare_browser_publication(transport, metadata, notification, error)) << error;
    stage("{}");
    ASSERT_TRUE(store.drain_pending_files(error)) << error;
    ASSERT_TRUE(publish_browser_publication(transport, catalog, std::move(metadata), std::move(notification), error)) << error;
    page.offset = browser_page_size;
    page.request = 21;
    send(0, page);
    const auto patch = receive(0);
    EXPECT_EQ(patch.kind, BrowserMessageKind::resource_patch);
    EXPECT_EQ(patch.patches[0].id, 1u);
    EXPECT_EQ(patch.patches[1].id, 26u);
    const auto retry = receive(0);
    EXPECT_EQ(retry.kind, BrowserMessageKind::resource_retry);
    EXPECT_EQ(retry.request, 21u);
    ack(0, 2);
    await_barrier();
    page.request = 22;
    page.content_revision = 2;
    send(0, page);
    const auto last = receive(0);
    ASSERT_EQ(last.kind, BrowserMessageKind::catalog);
    EXPECT_EQ(last.offset, browser_page_size);
    ASSERT_EQ(last.catalog.size(), 6u);
    EXPECT_EQ(last.catalog[1].id, 26u);
    EXPECT_EQ(last.catalog[1].name, "Later page label");
}

TEST_F(BrowserRevisionTransport, PendingAndFailedFileDrainsReturnCorrelatedRetry)
{
    connect(0);
    PreparedCatalogUpdates metadata;
    PreparedBrowserPublication notification;
    prepare("{}", metadata, notification);
    stage("{}");
    send(0, resources(10, 1));
    const auto pending = receive(0);
    EXPECT_EQ(pending.kind, BrowserMessageKind::resource_retry);
    EXPECT_EQ(pending.request, 10u);
    EXPECT_EQ(pending.previous_revision, 1u);
    EXPECT_EQ(pending.content_revision, 1u);
    write("shared/area.caf.json", "external conflicting writer");
    EXPECT_FALSE(store.drain_pending_files(error));
    EXPECT_GT(store.pending_sequence(), 0);
    send(0, resources(11, 1));
    EXPECT_EQ(receive(0).kind, BrowserMessageKind::resource_retry);
    EXPECT_EQ(catalog.content_revision, 1u);
    EXPECT_FALSE(browser_publication_pending(transport));
    write("shared/area.caf.json", area);
    ASSERT_TRUE(store.drain_pending_files(error)) << error;
    ASSERT_TRUE(publish_browser_publication(transport, catalog, std::move(metadata), std::move(notification), error)) << error;
    EXPECT_EQ(receive(0).kind, BrowserMessageKind::resource_patch);
    ack(0, 2);
    await_barrier();
}

TEST_F(BrowserRevisionTransport, PublicationRequiresMatchingTokensAndMovedTokenCannotPublishTwice)
{
    connect(0);
    PreparedCatalogUpdates metadata;
    PreparedBrowserPublication notification;
    prepare("{}", metadata, notification);
    PreparedCatalogUpdates alternative;
    const ResourcePatchRow row{1, 2, "Wrong patch", true};
    ASSERT_TRUE(prepare_catalog_updates(catalog, std::span{&row, 1}, alternative, error)) << error;
    EXPECT_FALSE(publish_browser_publication(transport, catalog, std::move(alternative), std::move(notification), error));
    EXPECT_TRUE(notification.ready());
    EXPECT_TRUE(alternative.ready());
    EXPECT_EQ(catalog.content_revision, 1u);
    auto moved = std::move(notification);
    EXPECT_FALSE(notification.ready());
    stage("{}");
    ASSERT_TRUE(store.drain_pending_files(error)) << error;
    ASSERT_TRUE(publish_browser_publication(transport, catalog, std::move(metadata), std::move(moved), error)) << error;
    EXPECT_FALSE(publish_browser_publication(transport, catalog, std::move(metadata), std::move(moved), error));
    EXPECT_EQ(receive(0).kind, BrowserMessageKind::resource_patch);
}

TEST_F(BrowserRevisionTransport, AckLeaseExpiresOnlyTheUnresponsivePeer)
{
    connect(0);
    connect(1);
    publish("{}");
    receive(0);
    receive(1);
    ack(0, 2);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (transport.connections[0].browser_acked_revision != 2 && std::chrono::steady_clock::now() < deadline) {
        pump();
    }
    ASSERT_EQ(transport.connections[0].browser_acked_revision, 2u);
    // Time reversal is the same explicit invalid lease boundary used by views.
    transport.connections[1].browser_progress_ms = UINT64_MAX;
    pump();
    EXPECT_EQ(transport.connections.size(), 1u);
    EXPECT_FALSE(browser_publication_pending(transport));
    send(0, resources(12, 2));
    EXPECT_EQ(receive(0).kind, BrowserMessageKind::chunks);
}

TEST_F(BrowserRevisionTransport, NativeControlAndDuplicateAckDoNotRequireTheRawResourceBarrier)
{
    connect(0);
    publish("{}");
    EXPECT_EQ(receive(0).kind, BrowserMessageKind::resource_patch);
    send(0, {.kind = BrowserMessageKind::view_capabilities_request, .world = catalog.world, .generation = catalog.generation, .request = 30});
    const auto capabilities = receive(0);
    EXPECT_EQ(capabilities.kind, BrowserMessageKind::view_capabilities);
    EXPECT_TRUE(browser_publication_pending(transport));
    ack(0, 1); // Duplicate old baseline must not disconnect or advance the ACK.
    pump();
    EXPECT_TRUE(browser_publication_pending(transport));
    ack(0, 2);
    await_barrier();
    EXPECT_EQ(transport.connections.size(), 1u);
}

TEST_F(BrowserRevisionTransport, CheckpointWithoutPeersNeedsNoBarrierAndNextReadyUsesCurrentRevision)
{
    publish("{}");
    EXPECT_FALSE(browser_publication_pending(transport));
    EXPECT_EQ(connect(0).content_revision, 2u);
    send(0, resources(31, 2));
    EXPECT_EQ(receive(0).chunks[0].bytes, "{}");
}

TEST_F(BrowserRevisionTransport, RealBrowserClientsRetirePendingRequestsAndContinueAcrossTwoCheckpoints)
{
    using namespace nw::toolset;
    struct Clients {
        std::array<BrowserConnection, 2> connections;
        std::array<BrowserSession, 2> sessions;
        ~Clients()
        {
            for (auto& connection : connections) {
                close_browser_connection(connection);
            }
            for (auto& session : sessions) {
                close_browser_session(session);
            }
        }
    } browsers;
    catalog.resources.push_back({4, 2, nw::ResourceType::ifo, "shared/module.ifo.json", "Module", "json", true});
    catalog.sources.push_back({project / "shared/module.ifo.json", fs::last_write_time(project / "shared/module.ifo.json")});
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(start_browser_session(browsers.sessions[i], project / "client-cache", error)) << error;
        ASSERT_TRUE(connect_browser(browsers.connections[i], browsers.sessions[i], transport.port, owner, error)) << error;
    }
    const auto step = [&] {
        pump();
        for (size_t i = 0; i < 2; ++i) {
            EXPECT_TRUE(pump_browser_connection(browsers.connections[i], browsers.sessions[i])) << browsers.sessions[i].diagnostic;
        }
    };
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while ((browsers.sessions[0].phase != BrowserPhase::finalize || browsers.sessions[1].phase != BrowserPhase::finalize)
        && std::chrono::steady_clock::now() < deadline) {
        step();
    }
    for (auto& session : browsers.sessions) {
        ASSERT_EQ(session.phase, BrowserPhase::finalize) << session.diagnostic;
        // The fixture exercises the network/cache lifecycle without mounting its
        // deliberately minimal module metadata or creating render consumers.
        session.phase = BrowserPhase::ready;
        const std::array<uint32_t, 2> ids{1, 2};
        ASSERT_TRUE(request_browser_resources(session, ids));
    }
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(pump_browser_connection(browsers.connections[i], browsers.sessions[i]));
        ASSERT_TRUE(browsers.sessions[i].pending);
        ASSERT_EQ(browsers.sessions[i].pending->resources.size(), 2u);
    }
    // Both real clients have sent their old requests; no server handler runs
    // between them and the durable file/catalog publication.
    publish(R"({"name":"Connected edit"})");
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    const auto complete = [&] {
        return !browser_publication_pending(transport)
            && browsers.sessions[0].complete[0] && browsers.sessions[0].complete[1]
            && browsers.sessions[1].complete[0] && browsers.sessions[1].complete[1];
    };
    while (!complete() && std::chrono::steady_clock::now() < deadline) {
        step();
    }
    ASSERT_TRUE(complete());
    const auto read = [](const fs::path& path) {
        std::ifstream input{path, std::ios::binary};
        return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    };
    for (auto& session : browsers.sessions) {
        EXPECT_EQ(session.phase, BrowserPhase::ready);
        EXPECT_EQ(session.content_revision, 2u);
        EXPECT_EQ(session.generation, 1u);
        EXPECT_FALSE(session.retired);
        EXPECT_EQ(read(session.resources_path / catalog.resources[0].path), area);
        EXPECT_EQ(read(session.resources_path / catalog.resources[1].path), unchanged);
    }
    publish(R"({"name":"Immediate next edit"})");
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (browser_publication_pending(transport) && std::chrono::steady_clock::now() < deadline) {
        step();
    }
    ASSERT_FALSE(browser_publication_pending(transport));
    for (auto& session : browsers.sessions) {
        ASSERT_EQ(session.content_revision, 3u);
        EXPECT_FALSE(session.complete[0]); // A patch itself does not acquire CAFs.
        EXPECT_TRUE(session.complete[1]);
        const uint32_t id = 1;
        ASSERT_TRUE(request_browser_resources(session, std::span{&id, 1}));
    }
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!complete() && std::chrono::steady_clock::now() < deadline) {
        step();
    }
    ASSERT_TRUE(complete());
    ASSERT_EQ(transport.connections.size(), 2u);
    for (size_t i = 0; i < 2; ++i) {
        const auto& session = browsers.sessions[i];
        EXPECT_EQ(session.phase, BrowserPhase::ready);
        EXPECT_NE(browsers.connections[i].sockets, nullptr);
        EXPECT_EQ(session.generation, 1u);
        EXPECT_EQ(read(session.resources_path / catalog.resources[0].path), area);
        EXPECT_EQ(read(session.resources_path / catalog.resources[1].path), unchanged);
    }
}

TEST_F(BrowserRevisionTransport, FullQueuePreservesNativeControlsReceiptAndCancellationOrder)
{
    connect(0);
    ASSERT_EQ(transport.connections.size(), 1u);
    auto& peer = transport.connections[0];
    const ViewSnapshot snapshot = view_test::area();
    ASSERT_TRUE(prepare_view_sends(std::span{&snapshot, 1}, std::span{&peer.view_send, 1}, detail::network_time_ms(), error)) << error;
    const auto original_key = peer.view_send.begin.key;
    const auto original_bytes = peer.view_send.bytes;
    fill_output(peer);
    const std::string filler(60 * 1024, 'x');
    publish("{}");
    const ViewTransferMessage request{ViewTransferOp::request, original_key, peer.view_send.begin.total};
    std::string request_wire;
    ASSERT_TRUE(encode_view_transfers(std::span{&request, 1}, std::span{&request_wire, 1}, error));
    send_wire(0, request_wire);
    auto receipt = request;
    receipt.offset = receipt.total;
    std::string wire;
    ASSERT_TRUE(encode_view_transfers(std::span{&receipt, 1}, std::span{&wire, 1}, error));
    send_wire(0, wire);
    send(0, {.kind = BrowserMessageKind::view_capabilities_request, .world = catalog.world, .generation = catalog.generation, .request = 40});
    send(0, {.kind = BrowserMessageKind::area_open, .world = catalog.world, .generation = catalog.generation, .request = 41, .resource = 1});
    ViewInterestMessage control{ViewInterestOp::applied, original_key, 42, view_test::area().view.area};
    ASSERT_TRUE(encode_view_interests(std::span{&control, 1}, std::span{&wire, 1}, error));
    send_wire(0, wire);
    control.op = ViewInterestOp::close;
    control.request = 43;
    ASSERT_TRUE(encode_view_interests(std::span{&control, 1}, std::span{&wire, 1}, error));
    send_wire(0, wire);
    auto cancel = request;
    cancel.op = ViewTransferOp::cancel;
    ASSERT_TRUE(encode_view_transfers(std::span{&cancel, 1}, std::span{&wire, 1}, error));
    send_wire(0, wire);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (peer.native_controls.size() != 7 && std::chrono::steady_clock::now() < deadline) {
        pump();
        ASSERT_EQ(transport.connections.size(), 1u);
    }
    ASSERT_EQ(peer.native_controls.size(), 7u);
    ASSERT_FALSE(peer.closed);
    EXPECT_EQ(peer.browser_sent_revision, 1u);
    EXPECT_TRUE(browser_publication_pending(transport));
    EXPECT_EQ(peer.native_controls.front().wire, request_wire);
    EXPECT_EQ(peer.view_send.bytes, original_bytes);
    ASSERT_TRUE(SteamNetworkingUtils()->SetConnectionConfigValueInt32(peer.handle, k_ESteamNetworkingConfig_SendRateMax, 10 * 1024 * 1024));
    ASSERT_TRUE(SteamNetworkingUtils()->SetConnectionConfigValueInt32(peer.handle, k_ESteamNetworkingConfig_SendRateMin, 10 * 1024 * 1024));
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(receive_wire(0), filler);
    }
    EXPECT_EQ(receive(0).kind, BrowserMessageKind::resource_patch);
    const auto part_wire = receive_wire(0);
    const std::string_view input{part_wire};
    ViewTransferMessage part;
    ASSERT_TRUE(decode_view_transfers(std::span{&input, 1}, std::span{&part, 1}, error)) << error;
    EXPECT_EQ(part.op, ViewTransferOp::part);
    EXPECT_EQ(part.key, original_key);
    const auto capabilities = receive(0);
    EXPECT_EQ(capabilities.kind, BrowserMessageKind::view_capabilities);
    EXPECT_EQ(capabilities.request, 40u);
    const auto area_open = receive(0);
    EXPECT_EQ(area_open.kind, BrowserMessageKind::area_failed);
    EXPECT_EQ(area_open.request, 41u);
    for (const uint64_t id : {42u, 43u}) {
        const auto response = receive_wire(0);
        const std::string_view bytes{response};
        ViewInterestMessage reply;
        ASSERT_TRUE(decode_view_interests(std::span{&bytes, 1}, std::span{&reply, 1}, error)) << error;
        EXPECT_EQ(reply.request, id);
        // No native authority is attached to this fixture; actual admission
        // rejects both controls, but their correlated replies retain FIFO order.
        EXPECT_EQ(reply.op, ViewInterestOp::rejected);
    }
    EXPECT_EQ(peer.view_send.phase, ViewTransferPhase::failed);
    EXPECT_TRUE(peer.view_send.bytes.empty());
    EXPECT_TRUE(peer.native_controls.empty());
    EXPECT_EQ(peer.native_control_bytes, 0u);
    ack(0, 2);
    await_barrier();
    EXPECT_EQ(transport.connections.size(), 1u);
}
TEST_F(BrowserRevisionTransport, DeferredNativeControlOldestLeaseDisconnectsWithoutRenewal)
{
    connect(0);
    auto& peer = transport.connections[0];
    fill_output(peer);
    send(0, {.kind = BrowserMessageKind::view_capabilities_request, .world = catalog.world, .generation = catalog.generation, .request = 50});
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (peer.native_controls.empty() && std::chrono::steady_clock::now() < deadline) {
        pump();
        ASSERT_EQ(transport.connections.size(), 1u);
    }
    ASSERT_EQ(peer.native_controls.size(), 1u);
    peer.native_controls.front().queued_ms = UINT64_MAX; // Explicit clock-reversal expiry boundary.
    pump();
    EXPECT_TRUE(transport.connections.empty());
}

TEST_F(BrowserRevisionTransport, DeferredNativeControlEntryLimitRejectsExcessWithoutUnboundedStorage)
{
    connect(0);
    fill_output(transport.connections[0]);
    for (uint64_t i = 0; i <= transport_native_controls_limit; ++i) {
        send(0, {.kind = BrowserMessageKind::view_capabilities_request, .world = catalog.world, .generation = catalog.generation, .request = 100 + i});
        pump();
        if (transport.connections.empty()) { break; }
        EXPECT_LE(transport.connections[0].native_controls.size(), transport_native_controls_limit);
        EXPECT_LE(transport.connections[0].native_control_bytes, transport_native_control_bytes_limit);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!transport.connections.empty() && std::chrono::steady_clock::now() < deadline) {
        pump();
    }
    EXPECT_TRUE(transport.connections.empty());
}

TEST_F(BrowserRevisionTransport, DeferredNativeControlByteLimitRejectsBeforeTheEntryLimit)
{
    connect(0);
    fill_output(transport.connections[0]);
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::inspections, {456, 0, 0}}, 5, view_test::area().view.area};
    request.propset_generation = 9;
    request.manifest_subscription = 3;
    request.source_sequence = 12;
    for (uint32_t i = 0; i < 16; ++i) {
        auto name = std::string(256, 'x');
        name.back() = static_cast<char>('a' + i);
        request.information.push_back({view_test::inspections().views[0].selection.object, std::move(name), uint8_t(i % 2 + 1)});
    }
    std::string wire;
    ASSERT_TRUE(encode_view_interests(std::span{&request, 1}, std::span{&wire, 1}, error)) << error;
    ASSERT_EQ(wire.size(), view_interest_message_limit);
    const auto count = transport_native_control_bytes_limit / (wire.size() + 1) + 1;
    ASSERT_LT(count, transport_native_controls_limit);
    for (size_t i = 0; i < count; ++i) {
        send_wire(0, wire);
        pump();
        if (transport.connections.empty()) { break; }
        EXPECT_LE(transport.connections[0].native_control_bytes, transport_native_control_bytes_limit);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!transport.connections.empty() && std::chrono::steady_clock::now() < deadline) {
        pump();
    }
    EXPECT_TRUE(transport.connections.empty());
}
} // namespace
