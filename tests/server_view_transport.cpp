#include "../tools/client/browser_catalogues.hpp"
#include "../tools/client/browser_connection.hpp"
#include "../tools/client/browser_module_presentation.hpp"
#include "../tools/client/object_document.hpp"
#include "../tools/client/object_edits.hpp"
#include "../tools/client/workbench_object_preview.hpp"
#include "../tools/ui/object_list_presentation.hpp"
#include "../tools/ui/smalls_object_properties.hpp"
#include "server_propset_admission_fixtures.hpp"
#include "server_propset_fixtures.hpp"
#include "server_record_context_fixtures.hpp"
#include "server_rule_catalogue_admission_fixtures.hpp"
#include "server_view_fixtures.hpp"
#include "test_kernel_restore.hpp"

#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/network_gns.hpp>
#include <nw/server/rule_catalogue_cache.hpp>
#include <nw/server/transport_gns.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <fstream>
#include <thread>

namespace {
using namespace nw::server;
using Json = nlohmann::json;

class ViewTransport : public ::testing::Test {
protected:
    World world;
    Transport transport;
    BrowserCatalog catalog;
    AccessToken owner{};
    std::array<HSteamNetConnection, 2> clients{};
    std::string error;
    size_t downloaded_frames = 0, downloaded_bytes = 0;

    void SetUp() override
    {
        ASSERT_TRUE(initialize_world(world, 456, 2));
        owner.fill(0x11);
        catalog = {.world = 456, .resources = {{1, 2, nw::ResourceType::ifo, "module.ifo.json", "Module", "json", true}}};
        const auto seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        for (uint32_t i = 0; i < 64; ++i) {
            if (open_browser_transport(transport, world, owner, catalog, static_cast<uint16_t>(20000 + (seed + uint64_t{i} * 1009) % 29000), error, {}, {})) { break; }
        }
        ASSERT_NE(transport.sockets, nullptr) << error;
    }
    void TearDown() override
    {
        if (transport.sockets) {
            for (const auto client : clients) {
                if (client) { transport.sockets->CloseConnection(client, 0, "Test complete", false); }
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
    void send(size_t index, std::string_view bytes)
    {
        ASSERT_EQ(transport.sockets->SendMessageToConnection(clients[index], bytes.data(), static_cast<uint32_t>(bytes.size()),
                      k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
            k_EResultOK);
    }
    void send(size_t index, const ViewTransferMessage& message)
    {
        std::string bytes;
        ASSERT_TRUE(encode_view_transfers(std::span{&message, 1}, std::span{&bytes, 1}, error)) << error;
        send(index, bytes);
    }
    std::string poll(size_t index)
    {
        SteamNetworkingMessage_t* message = nullptr;
        if (transport.sockets->ReceiveMessagesOnConnection(clients[index], &message, 1) != 1) { return {}; }
        std::string bytes{static_cast<const char*>(message->m_pData), static_cast<size_t>(message->m_cbSize)};
        message->Release();
        return bytes;
    }
    std::string receive(size_t index)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            auto bytes = poll(index);
            if (!bytes.empty()) { return bytes; }
        } while (std::chrono::steady_clock::now() < deadline);
        ADD_FAILURE() << "Timed out waiting for view response";
        return "{}";
    }
    void authenticate(size_t index)
    {
        SteamNetworkingIPAddr address;
        address.SetIPv4(0x7f000001, transport.port);
        clients[index] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
        ASSERT_NE(clients[index], k_HSteamNetConnection_Invalid);
        std::string token;
        ASSERT_TRUE(encode_access_tokens(std::span{&owner, 1}, std::span{&token, 1}));
        send(index, Json{{"version", protocol_version}, {"kind", "hello"}, {"token", token}}.dump());
        EXPECT_EQ(Json::parse(receive(index))["kind"], "module_dependencies");
    }
    void dependencies(size_t index)
    {
        send(index, Json{{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", "456"}}.dump());
        EXPECT_EQ(Json::parse(receive(index))["kind"], "browse_ready");
    }
    bool offer(uint32_t index, const ViewSnapshot& snapshot)
    {
        bool sent = false;
        return offer_transport_views(transport, std::span{&index, 1}, std::span{&snapshot, 1}, std::span{&sent, 1}, error) && sent;
    }
    ViewTransferMessage announcement(size_t index)
    {
        const auto bytes = receive(index);
        const std::string_view input = bytes;
        ViewTransferMessage message;
        EXPECT_TRUE(decode_view_transfers(std::span{&input, 1}, std::span{&message, 1}, error)) << error;
        return message;
    }
    void send_interest(size_t index, const ViewInterestMessage& request)
    {
        std::string wire;
        ASSERT_TRUE(encode_view_interests(std::span{&request, 1}, std::span{&wire, 1}, error)) << error;
        send(index, wire);
    }
    ViewInterestMessage interest_reply(size_t index)
    {
        const auto bytes = receive(index);
        const std::string_view input = bytes;
        ViewInterestMessage reply;
        EXPECT_TRUE(decode_view_interests(std::span{&input, 1}, std::span{&reply, 1}, error)) << error;
        return reply;
    }
    ViewSnapshot download(size_t index, const ViewInterestMessage& accepted)
    {
        downloaded_frames = downloaded_bytes = 0;
        ViewReceiveState receiver;
        EXPECT_TRUE(expect_view_receives(std::span{&accepted.key, 1}, std::span{&receiver, 1}, detail::network_time_ms(), error));
        ViewSnapshot output;
        ViewTransferStatus status;
        auto begin = announcement(index);
        EXPECT_TRUE(receive_view_parts(std::span{&receiver, 1}, std::span{&begin, 1}, std::span{&output, 1}, std::span{&status, 1}, detail::network_time_ms()));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (receiver.phase == ViewTransferPhase::active && std::chrono::steady_clock::now() < deadline) {
            ViewTransferMessage request;
            EXPECT_TRUE(next_view_requests(std::span{&receiver, 1}, std::span{&request, 1}, std::span{&status, 1}, detail::network_time_ms()));
            send(index, request);
            const auto part = announcement(index);
            ++downloaded_frames;
            downloaded_bytes += part.payload.size();
            EXPECT_TRUE(receive_view_parts(std::span{&receiver, 1}, std::span{&part, 1}, std::span{&output, 1}, std::span{&status, 1}, detail::network_time_ms()));
        }
        EXPECT_EQ(receiver.phase, ViewTransferPhase::complete);
        ViewTransferMessage receipt;
        EXPECT_TRUE(next_view_requests(std::span{&receiver, 1}, std::span{&receipt, 1}, std::span{&status, 1}, detail::network_time_ms()));
        send(index, receipt);
        while (index < transport.connections.size() && std::chrono::steady_clock::now() < deadline) {
            const auto& rows = transport.connections[index].subscriptions.rows;
            const auto row = std::ranges::find_if(rows, [&](const auto& item) {
                return view_subscription_transfer_key(item) == accepted.key;
            });
            if (row == rows.end() || row->phase != ViewInterestPhase::receiving) {
                break;
            }
            pump();
        }
        return output;
    }
    void await_peers(size_t count)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (transport.connections.size() != count && std::chrono::steady_clock::now() < deadline) {
            pump();
        }
        ASSERT_EQ(transport.connections.size(), count);
    }
};

TEST_F(ViewTransport, TwoPeersAndCatalogProceedWhileLargeViewIsPulledWithinQueueBounds)
{
    authenticate(0);
    dependencies(0);
    authenticate(1);
    dependencies(1);
    const std::array<ViewSnapshot, 2> sources{view_test::area(true), view_test::object_root()};
    const std::array<uint32_t, 2> indices{0, 1};
    std::array<bool, 2> sent{};
    ASSERT_TRUE(offer_transport_views(transport, indices, sources, sent, error)) << error;
    ASSERT_TRUE(sent[0] && sent[1]);
    ASSERT_EQ(transport.workspace, nullptr);
    const auto raw_bytes = transport.connections[0].view_send.bytes.size();
    ASSERT_GT(raw_bytes, 4 * 1024 * 1024u);
    const std::array keys{transport.connections[0].view_send.begin.key, transport.connections[1].view_send.begin.key};
    std::array<ViewReceiveState, 2> receivers;
    ASSERT_TRUE(expect_view_receives(keys, receivers, detail::network_time_ms(), error));
    std::array<ViewSnapshot, 2> output;
    std::array<ViewTransferMessage, 2> requests;
    std::array<ViewTransferStatus, 2> results;
    BrowserMessage catalog_request{.kind = BrowserMessageKind::catalog_request, .world = 456, .generation = catalog.generation, .request = 1};
    std::string wire;
    ASSERT_TRUE(encode_browser_messages(std::span{&catalog_request, 1}, std::span{&wire, 1}));
    send(0, wire);

    bool catalog_done = false, small_before_large = false;
    int64_t peak_queue = 0;
    size_t compressed_bytes = 0, frames = 0;
    const auto started = std::chrono::steady_clock::now();
    const auto deadline = started + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < deadline) {
        pump();
        ASSERT_EQ(transport.connections.size(), 2u);
        for (size_t i = 0; i < clients.size(); ++i) {
            const auto bytes = poll(i);
            if (!bytes.empty()) {
                const std::string_view input = bytes;
                if (input.starts_with("RNWT")) {
                    ViewTransferMessage message;
                    ASSERT_TRUE(decode_view_transfers(std::span{&input, 1}, std::span{&message, 1}, error)) << error;
                    if (i == 0 && message.op == ViewTransferOp::part) {
                        compressed_bytes += message.payload.size();
                        ++frames;
                    }
                    ASSERT_TRUE(receive_view_parts(std::span{&receivers[i], 1}, std::span{&message, 1}, std::span{&output[i], 1}, std::span{&results[i], 1}, detail::network_time_ms()));
                    ASSERT_TRUE(results[i] == ViewTransferStatus::ok || results[i] == ViewTransferStatus::complete);
                } else {
                    BrowserMessage reply;
                    ASSERT_TRUE(decode_browser_messages(std::span{&input, 1}, std::span{&reply, 1}));
                    EXPECT_EQ(reply.kind, BrowserMessageKind::catalog);
                    EXPECT_EQ(i, 0u);
                    EXPECT_NE(receivers[0].phase, ViewTransferPhase::complete);
                    catalog_done = true;
                }
            }
            SteamNetConnectionRealTimeStatus_t status{};
            ASSERT_EQ(transport.sockets->GetConnectionRealTimeStatus(transport.connections[i].handle, &status, 0, nullptr), k_EResultOK);
            peak_queue = std::max(peak_queue, int64_t{status.m_cbPendingReliable} + status.m_cbPendingUnreliable + status.m_cbSentUnackedReliable);
        }
        if (receivers[1].phase == ViewTransferPhase::complete && receivers[0].phase == ViewTransferPhase::active) { small_before_large = true; }
        ASSERT_TRUE(next_view_requests(receivers, requests, results, detail::network_time_ms()));
        for (size_t i = 0; i < requests.size(); ++i) {
            if (requests[i].op != ViewTransferOp::none) { send(i, requests[i]); }
        }
        if (transport.connections[0].view_send.phase == ViewTransferPhase::complete
            && transport.connections[1].view_send.phase == ViewTransferPhase::complete) { break; }
    }
    ASSERT_EQ(receivers[0].phase, ViewTransferPhase::complete);
    ASSERT_EQ(receivers[1].phase, ViewTransferPhase::complete);
    EXPECT_TRUE(catalog_done);
    EXPECT_TRUE(small_before_large);
    EXPECT_LT(peak_queue, detail::network_queue_bytes);
    EXPECT_TRUE(transport.connections[0].view_send.bytes.empty());
    EXPECT_TRUE(transport.connections[1].view_send.bytes.empty());
    ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(output[0]));
    EXPECT_EQ(std::get<AreaViewSnapshot>(output[0]).view.models[3072].model, std::get<AreaViewSnapshot>(sources[0]).view.models[3072].model);
    EXPECT_TRUE(std::holds_alternative<ObjectViewSnapshot>(output[1]));
    const double elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    RecordProperty("raw_bytes", std::to_string(raw_bytes));
    RecordProperty("compressed_bytes", std::to_string(compressed_bytes));
    RecordProperty("frames", std::to_string(frames));
    RecordProperty("peak_queue_bytes", std::to_string(peak_queue));
    RecordProperty("loopback_ms", std::to_string(elapsed_ms));
}

TEST_F(ViewTransport, StreamingPeerReceivesConcurrentPriorityViewAheadOfBulkTransfer)
{
    authenticate(0);
    dependencies(0);
    transport.connections[0].view_transfer_window = view_transfer_stream_window_bytes;

    auto bulk = view_test::area(true);
    bulk.context.subscription = 1;
    auto small_view = view_test::object_root();
    small_view.context.subscription = 2;
    const ViewSnapshot bulk_source = bulk;
    const ViewSnapshot small_source = small_view;
    const uint32_t peer = 0;
    bool sent = false;
    ASSERT_TRUE(offer_transport_views(transport, {&peer, 1}, {&bulk_source, 1}, {&sent, 1}, error)) << error;
    ASSERT_TRUE(sent);
    // Second concurrent offer succeeds on the same streaming peer while bulk is still active.
    sent = false;
    ASSERT_TRUE(offer_transport_views(transport, {&peer, 1}, {&small_source, 1}, {&sent, 1}, error)) << error;
    ASSERT_TRUE(sent);

    std::array<ViewTransferKey, 2> keys{{{ViewKind::area, bulk.context}, {ViewKind::object, small_view.context}}};
    std::array<ViewReceiveState, 2> receivers;
    ASSERT_TRUE(expect_view_receives(keys, receivers, detail::network_time_ms(), error)) << error;
    for (auto& r : receivers) {
        r.window_bytes = view_transfer_stream_window_bytes;
    }

    std::array<ViewSnapshot, 2> output;
    std::array<ViewTransferMessage, 2> requests;
    std::array<ViewTransferStatus, 2> results;
    bool small_completed_before_bulk = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        pump();
        for (auto bytes = poll(0); !bytes.empty(); bytes = poll(0)) {
            const std::string_view input = bytes;
            ViewTransferMessage message;
            ASSERT_TRUE(decode_view_transfers({&input, 1}, {&message, 1}, error)) << error;
            const size_t slot = message.key == keys[0] ? 0 : 1;
            ASSERT_EQ(message.key, keys[slot]);
            ASSERT_TRUE(receive_view_parts({&receivers[slot], 1}, {&message, 1}, {&output[slot], 1}, {&results[slot], 1}, detail::network_time_ms()));
            ASSERT_TRUE(results[slot] == ViewTransferStatus::ok || results[slot] == ViewTransferStatus::complete);
            if (receivers[1].phase == ViewTransferPhase::complete && receivers[0].phase == ViewTransferPhase::active) {
                small_completed_before_bulk = true;
            }
        }
        ASSERT_TRUE(next_view_requests(receivers, requests, results, detail::network_time_ms()));
        for (const auto& req : requests) {
            if (req.op != ViewTransferOp::none) { send(0, req); }
        }
        if (!has_active_view_send(transport.connections[0])
            && receivers[0].phase == ViewTransferPhase::complete
            && receivers[1].phase == ViewTransferPhase::complete) { break; }
    }
    ASSERT_EQ(receivers[0].phase, ViewTransferPhase::complete);
    ASSERT_EQ(receivers[1].phase, ViewTransferPhase::complete);
    EXPECT_TRUE(small_completed_before_bulk);
    EXPECT_FALSE(has_active_view_send(transport.connections[0]));
    EXPECT_EQ(peer_view_send_bytes(transport.connections[0]), 0u);
    ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(output[0]));
    ASSERT_TRUE(std::holds_alternative<ObjectViewSnapshot>(output[1]));
}

TEST_F(ViewTransport, AdmissionDependencyAndSubscriptionFencesPreserveOtherPeers)
{
    authenticate(0);
    const ViewSnapshot source = view_test::area();
    EXPECT_FALSE(offer(0, source));
    dependencies(0);
    authenticate(1);
    dependencies(1);
    ASSERT_TRUE(offer(0, source)) << error;
    const auto begin = announcement(0);
    EXPECT_FALSE(offer(0, source)); // Active transfer cannot be replaced.
    auto cancel = begin;
    cancel.op = ViewTransferOp::cancel;
    send(0, cancel);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (transport.connections[0].view_send.phase == ViewTransferPhase::active && std::chrono::steady_clock::now() < deadline) {
        pump();
    }
    EXPECT_TRUE(transport.connections[0].view_send.bytes.empty());
    EXPECT_FALSE(offer(0, source)); // Same generation cannot restart.
    auto next = source;
    std::get<AreaViewSnapshot>(next).context.subscription = 3;
    ASSERT_TRUE(offer(0, next)) << error;
    const auto current = announcement(0);
    send(0, cancel); // Previous cancellation cannot cancel the current view.
    auto invalid = current;
    invalid.op = ViewTransferOp::request;
    invalid.offset = invalid.total; // No chunks received yet.
    send(0, invalid);
    await_peers(1);
    EXPECT_TRUE(offer(0, source)) << error; // Compacted peer 1 is unaffected.
    EXPECT_EQ(announcement(1).key.context.subscription, 1u);
}

TEST_F(ViewTransport, BatchValidationAndWorldReplacementCannotLeakAPartialOffer)
{
    authenticate(0);
    dependencies(0);
    authenticate(1);
    dependencies(1);
    std::array<ViewSnapshot, 2> source{view_test::area(), view_test::object_root()};
    std::array<bool, 2> sent{};
    std::array<uint32_t, 2> indices{0, 0};
    EXPECT_FALSE(offer_transport_views(transport, indices, source, sent, error));
    indices[1] = 1;
    std::get<ObjectViewSnapshot>(source[1]).context.world = 457;
    EXPECT_FALSE(offer_transport_views(transport, indices, source, sent, error));
    EXPECT_EQ(transport.connections[0].last_view_subscription, 0u);
    EXPECT_EQ(transport.connections[0].view_send.phase, ViewTransferPhase::idle);
    EXPECT_EQ(transport.connections[1].view_send.phase, ViewTransferPhase::idle);
    ASSERT_TRUE(offer(0, source[0]));
    announcement(0);
    ++world.incarnation;
    await_peers(1);
    EXPECT_EQ(transport.connections[0].view_send.phase, ViewTransferPhase::idle);
}

TEST_F(ViewTransport, DisconnectAndChangedGrantsReleasePendingViews)
{
    authenticate(0);
    dependencies(0);
    authenticate(1);
    dependencies(1);
    const ViewSnapshot source = view_test::area();
    ASSERT_TRUE(offer(0, source));
    ASSERT_TRUE(offer(1, source));
    announcement(0);
    announcement(1);
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[0], 0, "Interrupted snapshot", false));
    clients[0] = k_HSteamNetConnection_Invalid;
    await_peers(1);
    EXPECT_EQ(transport.connections[0].view_send.phase, ViewTransferPhase::active);
    const auto session = transport.connections[0].session_index;
    ++world.sessions[session].generation;
    await_peers(0);
}
class NativeViewTransport : public ViewTransport {
protected:
    ViewAuthority authority;
    nw::Tileset tileset;
    nw::ObjectHandle root;
    void SetUp() override
    {
        ViewTransport::SetUp();
        if (HasFatalFailure()) { return; }
        authority.world = world.incarnation;
        authority.service_generation = world.service_generation;
        authority.sequence = 7;
        auto* area = nw::kernel::objects().make<nw::Area>();
        root = area->handle();
        area->name.add(nw::LanguageID::english, "Shared native area");
        area->width = area->height = 1;
        area->tiles.resize(1);
        tileset.tiles.resize(1);
        area->tileset = &tileset;
        area->tileset_resref = nw::Resref{"test_tileset"};
        const WorkspaceAreaSource source{root, 1, 1};
        ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error)) << error;
        ASSERT_TRUE(attach_view_authority(transport, authority, error)) << error;
    }
    void TearDown() override
    {
        ViewTransport::TearDown();
        EXPECT_EQ(authority.roots[0].pins, 0u);
        if (nw::kernel::objects().get_object_base(root)) { nw::kernel::objects().destroy(root); }
    }
    void grant(uint32_t index, uint32_t capabilities = read_area_views | read_inspection_views)
    {
        const ViewReadGrant scope{capabilities, {root}};
        ASSERT_TRUE(grant_transport_views(transport, std::span{&index, 1}, std::span{&scope, 1}, error)) << error;
    }
    ViewInterestMessage interest(uint64_t id = 1, ViewKind kind = ViewKind::area)
    {
        ViewInterestMessage request{ViewInterestOp::open, {kind, {world.incarnation, 0, 0}}, id, root};
        if (kind == ViewKind::inspections) { request.inspections = {{root}}; }
        return request;
    }
    void add_spatial_member(nw::ObjectHandle& object)
    {
        const auto source = authority.roots[0].source;
        ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error)) << error;
        auto* waypoint = nw::kernel::objects().make<nw::Waypoint>();
        object = waypoint->handle();
        auto* area = nw::kernel::objects().get<nw::Area>(root);
        ASSERT_NE(area, nullptr);
        area->waypoints.push_back(waypoint);
        nw::kernel::objects().components().get_or_create_spatial(object)->area = root.id;
        ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    }
    void publish_spatial_cut(nw::ObjectHandle object, uint64_t sequence)
    {
        auto& row = authority.roots[0];
        ViewAreaCut cut;
        cut.baseline = row.changed_sequence;
        cut.sequence = sequence;
        cut.count = 1;
        cut.objects[0] = {object, {float(sequence), 0, 0}, {0, 0, 0}, {1, 1, 1}};
        ASSERT_TRUE(nw::kernel::objects().components().set_position(object, cut.objects[0].position));
        row.area_changes.push_back(cut);
        row.sequence = row.changed_sequence = authority.sequence = sequence;
    }
};

TEST_F(NativeViewTransport, NegotiatedSpatialUpdatesRepeatWithIndependentClientInstallations)
{
    nw::ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    std::array<ViewInterestMessage, 2> accepted;
    std::array<AreaViewSnapshot, 2> installed;
    for (size_t i = 0; i < clients.size(); ++i) {
        authenticate(i);
        dependencies(i);
        grant(static_cast<uint32_t>(i));
        auto request = interest();
        request.spatial_updates = true;
        send_interest(i, request);
        accepted[i] = interest_reply(i);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        ASSERT_TRUE(accepted[i].spatial_updates);
        auto snapshot = download(i, accepted[i]);
        ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(snapshot));
        installed[i] = std::move(std::get<AreaViewSnapshot>(snapshot));
        auto applied = accepted[i];
        applied.op = ViewInterestOp::applied;
        send_interest(i, applied);
        ASSERT_EQ(interest_reply(i).op, ViewInterestOp::applied);
    }
    publish_spatial_cut(object, 9);
    const auto first = interest_reply(0);
    const auto delayed = interest_reply(1);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    ASSERT_EQ(delayed.op, ViewInterestOp::accepted);
    EXPECT_EQ(first.key.kind, ViewKind::area_spatial_delta);
    EXPECT_EQ(first.key.context.subscription, accepted[0].key.context.subscription);
    const auto install = [&](size_t i, ViewInterestMessage update) {
        auto snapshot = download(i, update);
        ASSERT_TRUE(std::holds_alternative<AreaSpatialDelta>(snapshot));
        const auto& delta = std::get<AreaSpatialDelta>(snapshot);
        EXPECT_EQ(transport.connections[i].subscriptions.rows[0].accepted.key.context.sequence, installed[i].context.sequence);
        ASSERT_TRUE(apply_area_spatial_deltas({&delta, 1}, {&installed[i], 1}, error)) << error;
        update.op = ViewInterestOp::applied;
        send_interest(i, update);
        ASSERT_EQ(interest_reply(i).op, ViewInterestOp::applied);
        EXPECT_EQ(transport.connections[i].subscriptions.rows[0].accepted.key.context.sequence, installed[i].context.sequence);
    };
    install(0, first);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(installed[0].context.sequence, 9u);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].accepted.key.context.sequence, 7u);
    publish_spatial_cut(object, 11);
    const auto next = interest_reply(0);
    ASSERT_EQ(next.op, ViewInterestOp::accepted);
    EXPECT_EQ(next.key.context.sequence, 11u);
    install(0, next);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(installed[0].context.sequence, 11u);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].pending_area_sequence, 9u);
    install(1, delayed);
    ASSERT_FALSE(HasFatalFailure());
    const auto catching_up = interest_reply(1);
    ASSERT_EQ(catching_up.op, ViewInterestOp::accepted);
    EXPECT_EQ(catching_up.key.context.sequence, 11u);
    install(1, catching_up);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(installed[0].view.objects[0].position, installed[1].view.objects[0].position);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    for (size_t i = 0; i < clients.size(); ++i) {
        EXPECT_EQ(transport.connections[i].last_view_subscription, accepted[i].key.context.subscription);
        auto close = transport.connections[i].subscriptions.rows[0].accepted;
        close.op = ViewInterestOp::close;
        send_interest(i, close);
        EXPECT_EQ(interest_reply(i).op, ViewInterestOp::closed);
    }
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(NativeViewTransport, MixedAreaUpdatesDeliverInOrderAndResyncSpatialOnlyPeers)
{
    nw::ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    std::array<ViewInterestMessage, 2> accepted;
    AreaViewSnapshot installed;
    for (size_t i = 0; i < clients.size(); ++i) {
        authenticate(i);
        dependencies(i);
        grant(static_cast<uint32_t>(i));
        auto request = interest();
        request.spatial_updates = true;
        request.tile_updates = i == 0;
        send_interest(i, request);
        accepted[i] = interest_reply(i);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        EXPECT_EQ(accepted[i].tile_updates, request.tile_updates);
        auto snapshot = download(i, accepted[i]);
        ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(snapshot));
        if (i == 0) { installed = std::move(std::get<AreaViewSnapshot>(snapshot)); }
        auto applied = accepted[i];
        applied.op = ViewInterestOp::applied;
        send_interest(i, applied);
        ASSERT_EQ(interest_reply(i).op, ViewInterestOp::applied);
    }
    publish_spatial_cut(object, 9);
    auto& root_row = authority.roots[0];
    ViewAreaCut tiles;
    tiles.baseline = 9;
    tiles.sequence = 10;
    auto& native = nw::kernel::objects().get<nw::Area>(root)->tiles[0];
    native.height = 2;
    tiles.tiles.push_back({0, native});
    root_row.area_changes.push_back(tiles);
    root_row.changed_sequence = 10;
    publish_spatial_cut(object, 11);
    for (const uint64_t sequence : {9u, 10u, 11u}) {
        auto update = interest_reply(0);
        ASSERT_EQ(update.op, ViewInterestOp::accepted);
        EXPECT_EQ(update.key.context.subscription, accepted[0].key.context.subscription);
        EXPECT_EQ(update.key.context.sequence, sequence);
        EXPECT_EQ(update.key.kind, sequence == 10 ? ViewKind::area_tile_delta : ViewKind::area_spatial_delta);
        auto snapshot = download(0, update);
        EXPECT_EQ(transport.connections[0].subscriptions.rows[0].accepted.key.context.sequence, installed.context.sequence);
        if (sequence == 10) {
            ASSERT_TRUE(std::holds_alternative<AreaTileDelta>(snapshot));
            const auto& delta = std::get<AreaTileDelta>(snapshot);
            ASSERT_TRUE(apply_area_tile_deltas({&delta, 1}, {&installed, 1}, error)) << error;
        } else {
            ASSERT_TRUE(std::holds_alternative<AreaSpatialDelta>(snapshot));
            const auto& delta = std::get<AreaSpatialDelta>(snapshot);
            ASSERT_TRUE(apply_area_spatial_deltas({&delta, 1}, {&installed, 1}, error)) << error;
        }
        update.op = ViewInterestOp::applied;
        send_interest(0, update);
        ASSERT_EQ(interest_reply(0).op, ViewInterestOp::applied);
        EXPECT_EQ(transport.connections[0].subscriptions.rows[0].accepted.key.context.sequence, sequence);
    }
    EXPECT_EQ(installed.view.tiles[0], native);
    EXPECT_EQ(installed.view.objects[0].position.x, 11.0f);
    EXPECT_EQ(interest_reply(1).op, ViewInterestOp::resync);
    EXPECT_TRUE(transport.connections[1].subscriptions.rows.empty());
    EXPECT_EQ(authority.roots[0].pins, 1u);
    auto close = transport.connections[0].subscriptions.rows[0].accepted;
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(NativeViewTransport, SpatialOffersRequireOptInExactRowsAndReleasePendingCancellation)
{
    nw::ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    std::array<ViewInterestMessage, 2> accepted;
    for (size_t i = 0; i < clients.size(); ++i) {
        authenticate(i);
        dependencies(i);
        grant(static_cast<uint32_t>(i));
        auto request = interest();
        request.spatial_updates = i == 0;
        send_interest(i, request);
        accepted[i] = interest_reply(i);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        download(i, accepted[i]);
        auto applied = accepted[i];
        applied.op = ViewInterestOp::applied;
        send_interest(i, applied);
        ASSERT_EQ(interest_reply(i).op, ViewInterestOp::applied);
    }
    publish_spatial_cut(object, 9);
    for (uint32_t i = 0; i < 2; ++i) {
        AreaSpatialDelta delta;
        ViewSpatialUpdateStatus status;
        ASSERT_TRUE(select_view_spatial_updates(authority, {&transport.connections[i].subscriptions, 1}, {&accepted[i].key, 1}, {&delta, 1}, {&status, 1}, detail::network_time_ms()));
        ASSERT_EQ(status, ViewSpatialUpdateStatus::ready);
        if (i == 0) { delta.objects[0].position.y = -0.0f; } // Equal numerically, different authored bits.
        EXPECT_FALSE(offer(i, ViewSnapshot{delta}));
        EXPECT_EQ(transport.connections[i].subscriptions.rows[0].phase, ViewInterestPhase::live);
        EXPECT_EQ(transport.connections[i].subscriptions.rows[0].pending_area_sequence, 0u);
    }
    const auto update = interest_reply(0);
    ASSERT_EQ(update.op, ViewInterestOp::accepted);
    ASSERT_EQ(update.key.kind, ViewKind::area_spatial_delta);
    const auto begin = announcement(0);
    EXPECT_EQ(begin.key, update.key);
    EXPECT_EQ(interest_reply(1).op, ViewInterestOp::resync); // Legacy interest keeps its existing behavior.
    auto close = accepted[0];                                // Cancel through the still-installed Area key.
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_TRUE(transport.connections[0].view_send.bytes.empty());
    EXPECT_TRUE(transport.connections[0].subscriptions.rows.empty());
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(NativeViewTransport, StandaloneScopesDeliverThroughExistingTransfersWithIndependentPageGrants)
{
    using namespace nw;
    auto& objects = kernel::objects();
    auto* container = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(container, nullptr);
    const auto object = container->handle();
    auto* member = objects.make<Item>();
    const auto child = member->handle();
    ASSERT_TRUE(objects.components().set_item_layout(child, 1, 1));
    container->inventory().items.push_back({false, 0, 0, child});
    objects.components().get_or_create_locals(child)->set_int("value", 17);
    auto cleanup = scope_exit([&] {
        close_transport(transport);
        EXPECT_EQ(authority.roots[1].pins, 0u);
        objects.destroy(object);
    });
    const ViewRootSource source{object, 2, 1};
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    std::array<ViewInterestMessage, 2> pages;
    ViewReadGrant granted;
    granted.capabilities = read_inventory_views | read_variable_views | read_item_icons;
    granted.objects = {object};
    for (uint32_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        ViewInterestMessage request{ViewInterestOp::open, {ViewKind::inventory_pages, {world.incarnation, 0, 0}}, 1};
        request.object = object;
        request.source_sequence = authority.sequence;
        request.inventory_pages = {{object, 0}};
        send_interest(peer, request);
        const auto denied = interest_reply(peer);
        EXPECT_EQ(denied.status, ViewInterestStatus::denied);
        EXPECT_EQ(denied.object, object);
        ASSERT_TRUE(grant_transport_views(transport, {&peer, 1}, {&granted, 1}, error)) << error;
        request.request = 2;
        send_interest(peer, request);
        pages[peer] = interest_reply(peer);
        ASSERT_EQ(pages[peer].op, ViewInterestOp::accepted);
        EXPECT_EQ(pages[peer].object, object);
        const auto snapshot = download(peer, pages[peer]);
        ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(snapshot));
        const auto& page = std::get<InventoryPageSnapshot>(snapshot);
        EXPECT_EQ(page.scope, object);
        ASSERT_EQ(page.pages.size(), 1u);
        ASSERT_EQ(page.pages[0].items.size(), 1u);
        EXPECT_EQ(page.pages[0].items[0].item, child);
    }
    auto applied = pages[0];
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    ASSERT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].phase, ViewInterestPhase::installing);
    ViewInterestMessage selected{ViewInterestOp::open, {ViewKind::variables, {world.incarnation, 0, 0}}, 3};
    selected.object = object;
    selected.source_sequence = authority.sequence;
    selected.variables = {{child, 0, 1}};
    send_interest(1, selected);
    EXPECT_EQ(interest_reply(1).status, ViewInterestStatus::denied);
    send_interest(0, selected);
    const auto child_view = interest_reply(0);
    ASSERT_EQ(child_view.op, ViewInterestOp::accepted);
    const auto snapshot = download(0, child_view);
    ASSERT_TRUE(std::holds_alternative<VariableViewSnapshot>(snapshot));
    const auto& variables = std::get<VariableViewSnapshot>(snapshot);
    EXPECT_EQ(variables.scope, object);
    ASSERT_EQ(variables.pages[0].rows.size(), 1u);
    EXPECT_EQ(variables.pages[0].rows[0].value.integer, 17);
    // Peer 1 can inspect its directly granted root without installing a page.
    selected.request = 4;
    selected.key.kind = ViewKind::item_icons;
    selected.variables.clear();
    selected.icon_items = {object};
    send_interest(1, selected);
    const auto root_icon = interest_reply(1);
    ASSERT_EQ(root_icon.op, ViewInterestOp::accepted);
    const auto icons = download(1, root_icon);
    ASSERT_TRUE(std::holds_alternative<ItemIconViewSnapshot>(icons));
    EXPECT_EQ(std::get<ItemIconViewSnapshot>(icons).scope, object);
    EXPECT_EQ(authority.roots[1].pins, 4u);
    auto close = pages[0];
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    const auto resync = interest_reply(0);
    EXPECT_EQ(resync.op, ViewInterestOp::resync);
    EXPECT_EQ(resync.key, child_view.key);
    EXPECT_EQ(resync.object, object);
    EXPECT_EQ(authority.roots[1].pins, 2u);
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[1], 0, "Standalone reader disconnected", false));
    clients[1] = k_HSteamNetConnection_Invalid;
    await_peers(1);
    EXPECT_EQ(authority.roots[1].pins, 0u);
    ASSERT_TRUE(unregister_view_roots(authority, {&object, 1}, error)) << error;
}

TEST_F(NativeViewTransport, ClientsRequestNativeAreaAndInspectionsWithIndependentInstallBarriers)
{
    authenticate(0);
    dependencies(0);
    authenticate(1);
    dependencies(1);
    grant(0);
    grant(1);
    send_interest(0, interest());
    send_interest(1, interest());
    const auto first = interest_reply(0);
    const auto second = interest_reply(1);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    EXPECT_EQ(first.key.context.sequence, 7u);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    const auto one = download(0, first);
    const auto two = download(1, second);
    ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(one));
    EXPECT_EQ(std::get<AreaViewSnapshot>(one).view.area, root);
    EXPECT_EQ(std::get<AreaViewSnapshot>(two).view.area, root);
    auto applied = first;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    EXPECT_EQ(transport.connections[0].subscriptions.rows[0].phase, ViewInterestPhase::live);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].phase, ViewInterestPhase::installing);
    send_interest(0, interest(2, ViewKind::inspections));
    const auto inspection = interest_reply(0);
    ASSERT_EQ(inspection.op, ViewInterestOp::accepted);
    const auto inspected = download(0, inspection);
    ASSERT_TRUE(std::holds_alternative<InspectionViewSnapshot>(inspected));
    EXPECT_EQ(std::get<InspectionViewSnapshot>(inspected).views[0].rows[0].value, "Shared native area");
    auto close = inspection;
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    ++authority.sequence;
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::resync);
    EXPECT_EQ(interest_reply(1).op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_TRUE(transport.connections[0].subscriptions.rows.empty());
    EXPECT_TRUE(transport.connections[1].subscriptions.rows.empty());
}

TEST_F(NativeViewTransport, DefaultDenyPrematureAppliedCancelAndRevocationReleasePins)
{
    authenticate(0);
    dependencies(0);
    send_interest(0, interest());
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    grant(0);
    send_interest(0, interest(2));
    const auto accepted = interest_reply(0);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    auto begin = announcement(0);
    auto applied = accepted;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::busy);
    EXPECT_EQ(transport.connections[0].subscriptions.rows[0].phase, ViewInterestPhase::receiving);
    begin.op = ViewTransferOp::cancel;
    send(0, begin);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    send_interest(0, interest(3));
    const auto fresh = interest_reply(0);
    ASSERT_EQ(fresh.op, ViewInterestOp::accepted);
    download(0, fresh);
    applied = fresh;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    ++world.sessions[transport.connections[0].session_index].generation;
    await_peers(0);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(NativeViewTransport, DisconnectBeforeReceiptReleasesInterestPins)
{
    authenticate(0);
    dependencies(0);
    grant(0);
    send_interest(0, interest());
    const auto accepted = interest_reply(0);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    announcement(0);
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[0], 0, "Closed before receipt", false));
    clients[0] = k_HSteamNetConnection_Invalid;
    await_peers(0);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_TRUE(unregister_view_roots(authority, std::span{&root, 1}, error));
}

TEST_F(NativeViewTransport, TwoPeersDownloadSelectedInventoryPageWithoutDescendantGrants)
{
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, std::span{&root, 1}, error));
    auto& objects = nw::kernel::objects();
    auto* area = objects.get<nw::Area>(root);
    auto* placed = objects.load_file<nw::Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(placed, nullptr);
    const auto owner_handle = placed->handle();
    auto* member = objects.make<nw::Item>();
    const auto member_handle = member->handle();
    ASSERT_TRUE(objects.components().set_item_layout(member_handle, 1, 1));
    placed->inventory().items.push_back({false, 0, 0, member_handle});
    area->items.push_back(placed);
    objects.components().get_or_create_spatial(owner_handle)->area = root.id;
    ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error)) << error;
    auto cleanup = scope_exit([&] { area->items.clear(); objects.destroy(owner_handle); });

    authenticate(0);
    dependencies(0);
    authenticate(1);
    dependencies(1);
    auto request = interest(1, ViewKind::inventory_pages);
    request.source_sequence = authority.sequence;
    request.inventory_pages = {{owner_handle, 0}};
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    grant(0, read_inventory_views | read_inspection_views);
    grant(1, read_inventory_views | read_inspection_views);
    request.request = 2;
    send_interest(0, request);
    send_interest(1, request);
    const auto first = interest_reply(0);
    const auto second = interest_reply(1);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    const auto one = download(0, first);
    const auto two = download(1, second);
    for (const auto* snapshot : {&one, &two}) {
        ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(*snapshot));
        const auto& page = std::get<InventoryPageSnapshot>(*snapshot);
        ASSERT_EQ(page.pages.size(), 1u);
        ASSERT_EQ(page.pages[0].items.size(), 1u);
        EXPECT_EQ(page.pages[0].selection, request.inventory_pages[0]);
        EXPECT_EQ(page.pages[0].items[0].item, member_handle);
    }
    auto applied = first;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].phase, ViewInterestPhase::installing);
    auto inspection = interest(3, ViewKind::inspections);
    inspection.inspections = {{member_handle}};
    send_interest(0, inspection);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    auto close = first;
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    ++authority.sequence;
    EXPECT_EQ(interest_reply(1).op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    request.request = 4;
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::stale);
}

TEST_F(NativeViewTransport, TwoPeersReceiveEquipmentWithoutCreatingAnAbsentInventoryGrid)
{
    using namespace nw;
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error));
    auto& objects = kernel::objects();
    auto* area = objects.get<Area>(root);
    auto* creature = objects.load_file<Creature>("test_data/user/development/nw_chicken.utc");
    auto* item = objects.make<Item>();
    ASSERT_NE(creature, nullptr);
    ASSERT_NE(item, nullptr);
    ASSERT_EQ(objects.components().find_inventory(*creature), nullptr);
    creature->equipment.equips[0] = item->handle();
    area->creatures.push_back(creature);
    objects.components().get_or_create_spatial(creature->handle())->area = root.id;
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    const auto count = objects.object_count();
    std::array<ViewInterestMessage, 2> pages, icons;
    for (uint32_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        grant(peer, read_inventory_views | read_item_icons);
        auto selected = interest(1, ViewKind::inventory_pages);
        selected.source_sequence = authority.sequence;
        selected.inventory_pages = {{creature->handle(), 0}};
        send_interest(peer, selected);
        pages[peer] = interest_reply(peer);
        ASSERT_EQ(pages[peer].op, ViewInterestOp::accepted);
        const auto received = download(peer, pages[peer]);
        ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(received));
        const auto& page = std::get<InventoryPageSnapshot>(received).pages[0];
        EXPECT_EQ(page.page_count, 0);
        EXPECT_EQ(page.row_count, 0);
        EXPECT_EQ(page.column_count, 0);
        EXPECT_TRUE(page.items.empty());
        EXPECT_EQ(page.equipment[0], item->handle());
        auto applied = pages[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
        auto icon_request = interest(2, ViewKind::item_icons);
        icon_request.source_sequence = authority.sequence;
        icon_request.icon_items = {item->handle()};
        send_interest(peer, icon_request);
        icons[peer] = interest_reply(peer);
        ASSERT_EQ(icons[peer].op, ViewInterestOp::accepted);
        ASSERT_TRUE(std::holds_alternative<ItemIconViewSnapshot>(download(peer, icons[peer])));
        applied = icons[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
    }
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_EQ(objects.components().find_inventory(*creature), nullptr);
    EXPECT_EQ(authority.roots[0].pins, 4u);
    for (uint32_t peer = 0; peer < 2; ++peer) {
        auto close = pages[peer];
        close.op = ViewInterestOp::close;
        send_interest(peer, close);
        EXPECT_EQ(interest_reply(peer).op, ViewInterestOp::closed);
        const auto invalidated = interest_reply(peer);
        EXPECT_EQ(invalidated.op, ViewInterestOp::resync);
        EXPECT_EQ(invalidated.key, icons[peer].key);
        EXPECT_EQ(authority.roots[0].pins, peer ? 0u : 2u);
    }
}

TEST_F(NativeViewTransport, SelectedItemIconsRequireEachPeersLivePageAndResyncOnClose)
{
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, std::span{&root, 1}, error));
    auto& objects = nw::kernel::objects();
    auto* area = objects.get<nw::Area>(root);
    auto* placed = objects.load_file<nw::Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(placed, nullptr);
    const auto owner_handle = placed->handle();
    auto* member = objects.make<nw::Item>();
    const auto nested = member->handle();
    ASSERT_TRUE(objects.components().set_item_layout(nested, 1, 1));
    ASSERT_TRUE(objects.components().add_item_icon_layer(nested, 1, {.resource = nw::Resref{"biorgba"}}));
    placed->inventory().items.push_back({false, 0, 0, nested});
    area->items.push_back(placed);
    objects.components().get_or_create_spatial(owner_handle)->area = root.id;
    ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error)) << error;
    auto cleanup = scope_exit([&] { area->items.clear(); objects.destroy(owner_handle); });

    authenticate(0);
    dependencies(0);
    authenticate(1);
    dependencies(1);
    grant(0, read_inventory_views | read_item_icons);
    grant(1, read_inventory_views | read_item_icons);
    auto icons = interest(1, ViewKind::item_icons);
    icons.source_sequence = authority.sequence;
    icons.icon_variant = 1;
    icons.icon_items = {nested};
    send_interest(0, icons);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    auto page = interest(2, ViewKind::inventory_pages);
    page.source_sequence = authority.sequence;
    page.inventory_pages = {{owner_handle, 0}};
    send_interest(0, page);
    const auto accepted_page = interest_reply(0);
    ASSERT_EQ(accepted_page.op, ViewInterestOp::accepted);
    const auto page_snapshot = download(0, accepted_page);
    ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(page_snapshot));
    auto applied = accepted_page;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    ASSERT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    icons.request = 3;
    send_interest(1, icons);
    EXPECT_EQ(interest_reply(1).status, ViewInterestStatus::denied);
    send_interest(0, icons);
    const auto accepted_icons = interest_reply(0);
    ASSERT_EQ(accepted_icons.op, ViewInterestOp::accepted);
    const auto icon_snapshot = download(0, accepted_icons);
    ASSERT_TRUE(std::holds_alternative<ItemIconViewSnapshot>(icon_snapshot));
    const auto& materialized = std::get<ItemIconViewSnapshot>(icon_snapshot);
    ASSERT_EQ(materialized.icons.items.size(), 1u);
    EXPECT_EQ(materialized.icons.items[0].item, nested);
    EXPECT_EQ(materialized.icons.variant, 1u);
    ASSERT_EQ(materialized.icons.layers.size(), 1u);
    EXPECT_EQ(materialized.icons.layers[0].resource, "biorgba");
    applied = accepted_icons;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    ASSERT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    auto close = accepted_page;
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    const auto resync = interest_reply(0);
    EXPECT_EQ(resync.op, ViewInterestOp::resync);
    EXPECT_EQ(resync.key, accepted_icons.key);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(NativeViewTransport, NestedVariablesRequireEachPeersInstalledPageAndRetireWithIt)
{
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error));
    auto& objects = nw::kernel::objects();
    auto* area = objects.get<nw::Area>(root);
    auto* placed = objects.load_file<nw::Item>("test_data/user/development/cloth028.uti");
    auto* member = objects.make<nw::Item>();
    auto* foreign = objects.make<nw::Item>();
    ASSERT_TRUE(placed && member && foreign);
    const auto owner_handle = placed->handle();
    const auto nested = member->handle();
    const auto outside = foreign->handle();
    ASSERT_TRUE(objects.components().set_item_layout(nested, 1, 1));
    objects.components().get_or_create_locals(nested)->set_int("selected_value", 42);
    placed->inventory().items.push_back({false, 0, 0, nested});
    area->items.push_back(placed);
    objects.components().get_or_create_spatial(owner_handle)->area = root.id;
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    auto cleanup = scope_exit([&] { area->items.clear(); objects.destroy(owner_handle); objects.destroy(outside); });
    authenticate(0);
    dependencies(0);
    authenticate(1);
    dependencies(1);
    grant(0, read_inventory_views);
    grant(1, read_inventory_views | read_variable_views);
    auto variables = interest(1, ViewKind::variables);
    variables.source_sequence = authority.sequence;
    variables.variables = {{nested}};
    send_interest(0, variables);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    grant(0, read_inventory_views | read_variable_views);
    variables.request = 2;
    send_interest(0, variables);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied); // No page.
    auto page = interest(3, ViewKind::inventory_pages);
    page.source_sequence = authority.sequence;
    page.inventory_pages = {{owner_handle, 0}};
    send_interest(0, page);
    const auto accepted_page = interest_reply(0);
    ASSERT_EQ(accepted_page.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(download(0, accepted_page)));
    variables.request = 4;
    send_interest(0, variables);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied); // Received, not installed.
    auto applied = accepted_page;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    ASSERT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    variables.request = 5;
    send_interest(1, variables);
    EXPECT_EQ(interest_reply(1).status, ViewInterestStatus::denied); // Another peer's page.
    variables.variables.push_back({outside});
    send_interest(0, variables);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied); // Whole batch rejects.
    variables.variables.pop_back();
    ++variables.source_sequence;
    variables.request = 6;
    send_interest(0, variables);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::stale);
    --variables.source_sequence;
    variables.request = 7;
    send_interest(0, variables);
    const auto accepted = interest_reply(0);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    const auto snapshot = download(0, accepted);
    ASSERT_TRUE(std::holds_alternative<VariableViewSnapshot>(snapshot));
    const auto& values = std::get<VariableViewSnapshot>(snapshot);
    ASSERT_EQ(values.pages.size(), 1u);
    EXPECT_EQ(values.pages[0].selection.owner, nested);
    ASSERT_EQ(values.pages[0].rows.size(), 1u);
    EXPECT_EQ(values.pages[0].rows[0].value.name, "selected_value");
    EXPECT_EQ(values.pages[0].rows[0].value.integer, 42);
    applied = accepted;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    ASSERT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    auto close = accepted_page;
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    const auto resync = interest_reply(0);
    EXPECT_EQ(resync.op, ViewInterestOp::resync);
    EXPECT_EQ(resync.key, accepted.key);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(NativeViewTransport, NestedItemListsRequireInstalledPeerPagesAndRetireIndependently)
{
    using namespace nw;
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error));
    auto& objects = kernel::objects();
    auto* area = objects.get<Area>(root);
    auto* container = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    auto* item = objects.make<Item>();
    auto* foreign = objects.make<Item>();
    ASSERT_TRUE(container && item && foreign);
    const auto owner_handle = container->handle(), nested = item->handle(), outside = foreign->handle();
    ASSERT_TRUE(objects.components().set_item_layout(nested, 1, 1));
    const std::vector<ItemProperty> properties(130, {.type = 31, .tag = std::string(4096, 'x')});
    ASSERT_TRUE(objects.components().set_item_properties(nested, properties));
    container->inventory().items.push_back({false, 0, 0, nested});
    area->items.push_back(container);
    objects.components().get_or_create_spatial(owner_handle)->area = root.id;
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    auto cleanup = scope_exit([&] { area->items.clear(); objects.destroy(owner_handle); objects.destroy(outside); });
    for (uint32_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        grant(peer, read_inventory_views);
    }
    auto request = interest(1, ViewKind::lists);
    request.source_sequence = authority.sequence;
    request.lists = {{nested, ObjectListSurface::item_properties, LanguageID::english, 128, 2}};
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    grant(0, read_inventory_views | read_list_views);
    request.request = 2;
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied); // No page.
    auto page = interest(3, ViewKind::inventory_pages);
    page.source_sequence = authority.sequence;
    page.inventory_pages = {{owner_handle, 0}};
    send_interest(0, page);
    const auto parent = interest_reply(0);
    ASSERT_EQ(parent.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(download(0, parent)));
    request.request = 4;
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied); // Not installed.
    auto applied = parent;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    ASSERT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    grant(1, read_inventory_views | read_list_views);
    send_interest(1, request);
    EXPECT_EQ(interest_reply(1).status, ViewInterestStatus::denied); // Peer 0's page.
    request.request = 5;
    request.lists.push_back({outside, ObjectListSurface::item_properties});
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    request.lists.pop_back();
    ++request.source_sequence;
    request.request = 6;
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::stale);
    --request.source_sequence;
    page.request = 5;
    send_interest(1, page);
    const auto other_parent = interest_reply(1);
    ASSERT_EQ(other_parent.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(download(1, other_parent)));
    applied = other_parent;
    applied.op = ViewInterestOp::applied;
    send_interest(1, applied);
    ASSERT_EQ(interest_reply(1).op, ViewInterestOp::applied);
    std::array<ViewInterestMessage, 2> accepted;
    const auto object_count = objects.object_count();
    request.request = 7;
    for (uint32_t peer = 0; peer < 2; ++peer) {
        send_interest(peer, request);
        accepted[peer] = interest_reply(peer);
        ASSERT_EQ(accepted[peer].op, ViewInterestOp::accepted);
        const auto snapshot = download(peer, accepted[peer]);
        ASSERT_TRUE(std::holds_alternative<ListViewSnapshot>(snapshot));
        const auto& values = std::get<ListViewSnapshot>(snapshot);
        ASSERT_EQ(values.pages.size(), 1u);
        EXPECT_EQ(values.pages[0].selection.owner, nested);
        EXPECT_EQ(values.pages[0].total, 130u);
        ASSERT_EQ(values.pages[0].rows.size(), 2u);
        EXPECT_EQ(values.pages[0].rows[0].cells, (std::array<std::string, 4>{"Unknown item property (31)", "-", "-", "-"}));
        EXPECT_EQ(values.pages[0].rows[0].member, ObjectHandle{});
        applied = accepted[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
    }
    EXPECT_EQ(objects.object_count(), object_count);
    auto close = parent;
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 2u); // Peer 1 retains its page and list.
    close = other_parent;
    close.op = ViewInterestOp::close;
    send_interest(1, close);
    EXPECT_EQ(interest_reply(1).op, ViewInterestOp::closed);
    const auto resync = interest_reply(1);
    EXPECT_EQ(resync.op, ViewInterestOp::resync);
    EXPECT_EQ(resync.key, accepted[1].key);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

class CatalogViewTransport : public ViewTransport {
protected:
    static constexpr uint32_t expected_area_capabilities = read_area_views | read_toolset_views
        | read_inspection_views | read_list_views | read_variable_views | read_inventory_views | read_item_icons | read_object_views;
    CatalogViews areas;
    std::filesystem::path file, item_file;
    size_t before = 0;
    void SetUp() override
    {
        ViewTransport::SetUp();
        if (HasFatalFailure()) { return; }
        const auto base = std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
        nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
        auto* root = nw::kernel::objects().make<nw::Area>();
        ASSERT_TRUE(nw::deserialize(root, are.toplevel(), git.toplevel(), gic.toplevel()));
        root->clear();
        root->name = nw::LocString{};
        root->name.add(nw::LanguageID::english, "Inspection area");
        root->name.add(nw::LanguageID::french, "Zone française");
        root->width = root->height = 1;
        root->tiles.resize(1);
        Json native;
        nw::serialize(root, native);
        ASSERT_TRUE(native.is_object());
        nw::kernel::objects().destroy(root->handle());
        before = nw::kernel::objects().object_count();
        const auto bytes = native.dump();
        file = std::filesystem::temp_directory_path() / ("rollnw-view-" + detail::workspace_random_token() + ".caf.json");
        std::ofstream{file} << bytes;
        catalog.resources.push_back({2, static_cast<uint32_t>(bytes.size()), nw::ResourceType::caf, "selected.caf.json", "Selected", "json", false});
        catalog.sources.resize(2);
        catalog.sources[1] = {file, std::filesystem::last_write_time(file)};
        auto* item = nw::kernel::objects().load_file<nw::Item>(base / "cloth028.uti");
        ASSERT_NE(item, nullptr);
        Json item_document;
        ASSERT_TRUE(nw::serialize(item, item_document, nw::SerializationProfile::blueprint));
        nw::kernel::objects().destroy(item->handle());
        item_file = file;
        item_file.replace_extension(".uti.json");
        std::ofstream{item_file} << item_document.dump();
        areas.authority.world = world.incarnation;
        areas.authority.service_generation = world.service_generation;
        areas.generation = catalog.generation;
        ASSERT_TRUE(attach_catalog_views(transport, areas, catalog, error)) << error;
    }
    void TearDown() override
    {
        ViewTransport::TearDown();
        EXPECT_TRUE(release_catalog_views(areas, error)) << error;
        EXPECT_EQ(nw::kernel::objects().object_count(), before);
        std::filesystem::remove(file);
        std::filesystem::remove(item_file);
    }
    void catalog_request(size_t peer, BrowserMessageKind kind, uint64_t request = 1, uint32_t resource = 2, uint64_t generation = 1)
    {
        BrowserMessage message;
        message.kind = kind;
        message.world = world.incarnation;
        message.generation = generation;
        message.request = request;
        message.resource = resource;
        std::string wire;
        ASSERT_TRUE(encode_browser_messages(std::span{&message, 1}, std::span{&wire, 1}));
        send(peer, wire);
    }
    void imported_area_sources()
    {
        const auto base = std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
        nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
        auto* area = nw::kernel::objects().make<nw::Area>();
        ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
        Json document;
        nw::serialize(area, document);
        area->clear();
        nw::kernel::objects().destroy(area->handle());
        const auto bytes = document.dump();
        std::ofstream{file} << bytes;
        catalog.resources[1] = {2, static_cast<uint32_t>(bytes.size()), nw::ResourceType::caf,
            "imported/test_area.caf.json", "Imported area", "json", false};
        catalog.sources[1] = {file, std::filesystem::last_write_time(file)};
    }

    void discover(size_t peer)
    {
        catalog_request(peer, BrowserMessageKind::view_capabilities_request);
        const auto reply = Json::parse(receive(peer));
        EXPECT_EQ(reply["capabilities"], expected_area_capabilities);
        EXPECT_EQ(reply["interest_revision"], view_interest_version);
    }
};

class CatalogPreviewTransport : public CatalogViewTransport {
protected:
    std::filesystem::path preview_directory;

    void SetUp() override
    {
        ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
        preview_directory = std::filesystem::temp_directory_path() / ("rollnw-preview-transport-" + detail::workspace_random_token());
        std::filesystem::create_directories(preview_directory / "installed");
        std::filesystem::copy_file(std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/drorry.utc.json",
            preview_directory / "installed/cp_preview.utc.json");
        auto& resources = nw::kernel::resman();
        resources.unfreeze();
        ASSERT_TRUE(resources.add_base_container(preview_directory, "installed"));
        resources.build_registry();
        CatalogViewTransport::SetUp();
    }
    void encounter_source()
    {
        using namespace nw;
        auto* encounter = kernel::objects().load_file<Encounter>(std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/boundelementallo.ute");
        ASSERT_NE(encounter, nullptr);
        Json native;
        ASSERT_TRUE(serialize(encounter, native, SerializationProfile::blueprint));
        kernel::objects().destroy(encounter->handle());
        auto& spawns = native["nwn1.propsets.EncounterState"]["creatures"];
        auto row = spawns.at(0);
        row["resref"] = "cp_preview";
        spawns = Json::array({row, row});
        const auto bytes = native.dump();
        std::ofstream{file, std::ios::binary} << bytes;
        catalog.resources[1] = {2, static_cast<uint32_t>(bytes.size()), ResourceType::ute, "selected.ute.json", "Preview parent", "json", false};
        catalog.sources[1] = {file, std::filesystem::last_write_time(file)};
    }
    void TearDown() override
    {
        CatalogViewTransport::TearDown();
        nw::kernel::services().shutdown(); // Release container borrows before deleting fixture files.
        std::filesystem::remove_all(preview_directory);
    }
};

TEST_F(CatalogPreviewTransport, ObjectOpenRetainsPreviewGraphsForIndependentReadersWithoutChildGrants)
{
    using namespace nw;
    encounter_source();
    std::array<ViewInterestMessage, 2> accepted;
    std::array<ObjectHandle, 2> children;
    for (size_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        discover(peer);
        catalog_request(peer, BrowserMessageKind::object_open, 1, 2);
        accepted[peer] = interest_reply(peer);
        ASSERT_EQ(accepted[peer].op, ViewInterestOp::accepted);
        const auto snapshot = download(peer, accepted[peer]);
        ASSERT_TRUE(std::holds_alternative<ObjectViewSnapshot>(snapshot));
        EXPECT_EQ(downloaded_frames, 1u);
        ASSERT_EQ(areas.authority.previews[0].rows.size(), 2u);
        for (size_t i = 0; i < children.size(); ++i) {
            if (!peer) { children[i] = areas.authority.previews[0].rows[i].object; }
            EXPECT_EQ(areas.authority.previews[0].rows[i].object, children[i]);
            EXPECT_TRUE(kernel::objects().valid(children[i]));
            EXPECT_TRUE(std::ranges::none_of(transport.connections[peer].subscriptions.grant.objects,
                [&](auto object) { return object == children[i]; }));
        }
        EXPECT_EQ(kernel::objects().object_count(), before + 19);
        auto applied = accepted[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
    }
    EXPECT_EQ(accepted[0].object, accepted[1].object);
    EXPECT_NE(children[0], children[1]);
    EXPECT_EQ(areas.authority.roots[0].pins, 2u);
    ViewInterestMessage query{ViewInterestOp::open, {ViewKind::variables, {world.incarnation, 0, 0}}, 2};
    query.object = children[0];
    query.source_sequence = areas.authority.sequence;
    query.variables = {{children[0]}};
    send_interest(0, query);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    for (size_t peer = 0; peer < 2; ++peer) {
        auto close = accepted[peer];
        close.op = ViewInterestOp::close;
        send_interest(peer, close);
        EXPECT_EQ(interest_reply(peer).op, ViewInterestOp::closed);
        EXPECT_EQ(kernel::objects().valid(children[0]), peer == 0);
        EXPECT_EQ(kernel::objects().valid(children[1]), peer == 0);
    }
    EXPECT_EQ(kernel::objects().object_count(), before);
    EXPECT_EQ(areas.authority.previews[0], ViewPreviewObjects{});
}

TEST_F(CatalogPreviewTransport, SelectedGalleryRecordsUseRetainedContextsAndRejectChildrenAndStaleEpochs)
{
    using namespace nw;
    encounter_source();
    std::vector<smalls::ProfileRecordView> declarations;
    ASSERT_TRUE(kernel::runtime().profile_record_views(declarations, error)) << error;
    ASSERT_TRUE(register_view_information(areas.authority, 1, {}, error, declarations)) << error;
    ASSERT_TRUE(register_view_rule_catalogues(areas.authority, 1, error)) << error;
    const auto& manifest = areas.authority.propset_bindings.manifest();
    kernel::runtime().add_module_path("stdlib/toolset");
    std::vector<toolset::PreviewRecordBinding> bindings;
    ASSERT_TRUE(toolset::load_gallery_preview_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    std::array<ViewInterestMessage, 2> identities, requests;
    std::array<InformationRecordsView, 2> received;
    std::array<ObjectHandle, 2> children;
    for (size_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        catalog_request(peer, BrowserMessageKind::view_capabilities_request);
        EXPECT_TRUE(Json::parse(receive(peer))["capabilities"].get<uint32_t>() & read_information_views);
        catalog_request(peer, BrowserMessageKind::object_open, 1, 2);
        identities[peer] = interest_reply(peer);
        ASSERT_EQ(identities[peer].op, ViewInterestOp::accepted);
        ASSERT_TRUE(std::holds_alternative<ObjectViewSnapshot>(download(peer, identities[peer])));
        auto applied = identities[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
        ViewInterestMessage metadata{ViewInterestOp::open, {ViewKind::propset_manifest, {world.incarnation, 0, 0}}, 2};
        send_interest(peer, metadata);
        const auto accepted = interest_reply(peer);
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        ASSERT_TRUE(std::holds_alternative<PropsetManifestView>(download(peer, accepted)));
        applied = accepted;
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
        auto& request = requests[peer];
        request = {ViewInterestOp::open, {ViewKind::information_records, {world.incarnation, 0, 0}}, 3};
        request.object = identities[peer].object;
        request.source_sequence = areas.authority.sequence;
        request.propset_generation = request.catalogue_generation = 1;
        request.manifest_subscription = accepted.key.context.subscription;
        ASSERT_TRUE(toolset::select_workbench_gallery_previews(bindings, manifest, request.object, request.records, error)) << error;
        send_interest(peer, request);
        const auto records = interest_reply(peer);
        ASSERT_EQ(records.op, ViewInterestOp::accepted);
        const auto snapshot = download(peer, records);
        ASSERT_TRUE(std::holds_alternative<InformationRecordsView>(snapshot));
        received[peer] = std::get<InformationRecordsView>(snapshot);
        ASSERT_TRUE(validate_information_records(manifest, request, received[peer], error)) << error;
        ASSERT_EQ(received[peer].results.size(), 4u);
        const auto& page = received[peer].results[3].pages[0];
        EXPECT_EQ(page.integers, (std::vector<int32_t>{0, 1, 2, 2}));
        EXPECT_EQ(page.booleans, (std::vector<uint8_t>{1, 1, 1, 1}));
        EXPECT_EQ(page.strings, (std::vector<std::string>{"cp_preview", "cp_preview", "", ""}));
        RecordProperty(peer ? "second_client_gallery_transfer_bytes" : "first_client_gallery_transfer_bytes", int(downloaded_bytes));
        ASSERT_EQ(areas.authority.previews[0].rows.size(), 2u);
        for (size_t i = 0; i < children.size(); ++i) {
            if (!peer) { children[i] = areas.authority.previews[0].rows[i].object; }
            EXPECT_EQ(children[i], areas.authority.previews[0].rows[i].object);
        }
        EXPECT_EQ(page.objects, (std::vector<ObjectHandle>{children[0], children[1]}));
        toolset::WorkbenchGalleryPreviews gallery;
        const auto native_count = kernel::objects().object_count();
        ASSERT_TRUE(toolset::build_workbench_gallery_previews(bindings, manifest, request, received[peer], gallery, error)) << error;
        ASSERT_EQ(gallery.previews.objects.size(), 2u);
        EXPECT_EQ(gallery.owner, request.object);
        for (size_t i = 0; i < 2; ++i) {
            const auto* native = kernel::objects().components().find_visual(children[i]);
            ASSERT_NE(native, nullptr);
            const auto& visual = gallery.previews.objects[i].visual;
            EXPECT_EQ(visual.owner, children[i]);
            EXPECT_EQ(visual.appearance, native->appearance);
            ASSERT_EQ(visual.models.size(), native->models.size());
            for (size_t m = 0; m < visual.models.size(); ++m) {
                EXPECT_EQ(visual.models[m].model, native->models[m].model);
                EXPECT_EQ(visual.models[m].plt_colors.data, native->models[m].plt_colors.data);
            }
        }
        EXPECT_EQ(kernel::objects().object_count(), native_count);
        auto close = records;
        close.op = ViewInterestOp::close;
        send_interest(peer, close);
        EXPECT_EQ(interest_reply(peer).op, ViewInterestOp::closed);
    }
    EXPECT_EQ(received[0].results, received[1].results);
    EXPECT_EQ(kernel::objects().object_count(), before + 19);
    auto forged = requests[0];
    forged.request = 4;
    forged.records[0].owner = children[0];
    send_interest(0, forged);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    ViewInterestMessage direct{ViewInterestOp::open, {ViewKind::variables, {world.incarnation, 0, 0}}, 5};
    direct.object = children[0];
    direct.variables = {{children[0]}};
    direct.source_sequence = areas.authority.sequence;
    send_interest(0, direct);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    const auto saved = received;
    ++areas.authority.previews[0].resource_generation;
    auto stale = requests[0];
    stale.request = 6;
    // Check admission before the transport sweep can retire the stale context.
    auto peer = transport.connections[0].subscriptions;
    ViewSnapshot retained = received[0];
    ViewInterestMessage rejected;
    ASSERT_TRUE(open_view_subscriptions(areas.authority, {&peer, 1}, {&stale, 1},
        {&retained, 1}, {&rejected, 1}, server::detail::network_time_ms()));
    EXPECT_EQ(rejected.op, ViewInterestOp::rejected);
    EXPECT_EQ(rejected.status, ViewInterestStatus::unavailable);
    EXPECT_EQ(std::get<InformationRecordsView>(retained), received[0]);
    pump();
    EXPECT_EQ(received, saved);
    EXPECT_FALSE(kernel::objects().valid(children[0]));
    EXPECT_FALSE(kernel::objects().valid(children[1]));
    // Once swept, the normal wire path reports explicit absence, never old rows.
    send_interest(0, stale);
    const auto absent = interest_reply(0);
    ASSERT_EQ(absent.op, ViewInterestOp::accepted);
    const auto snapshot = download(0, absent);
    ASSERT_TRUE(std::holds_alternative<InformationRecordsView>(snapshot));
    const auto& absent_records = std::get<InformationRecordsView>(snapshot);
    ASSERT_EQ(absent_records.results.size(), 4u);
    for (size_t i = 0; i < 3; ++i) {
        EXPECT_EQ(absent_records.results[i].total, 0u);
    }
    const auto& page = absent_records.results[3].pages[0];
    EXPECT_EQ(page.integers, (std::vector<int32_t>{-1, 0}));
    EXPECT_EQ(page.booleans, (std::vector<uint8_t>{0, 0}));
    EXPECT_EQ(page.objects, (std::vector<ObjectHandle>{ObjectHandle{}}));
    EXPECT_EQ(page.strings, (std::vector<std::string>{"", "Preview gallery has not been prepared"}));
    for (size_t i = 0; i < 2; ++i) {
        auto close = identities[i];
        close.op = ViewInterestOp::close;
        send_interest(i, close);
        EXPECT_EQ(interest_reply(i).op, ViewInterestOp::closed);
    }
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogViewTransport, StandaloneCatalogRootsRetainIndependentPeerLifetimesAndSelectedQueries)
{
    using namespace nw;
    const auto path = file.parent_path() / ("rollnw-object-" + server::detail::workspace_random_token());
    const auto bytes = ResourceData::from_file(item_file);
    std::ofstream{path, std::ios::binary} << bytes.bytes.string_view();
    auto cleanup = scope_exit([&] { std::filesystem::remove(path); });
    catalog.resources.push_back({3, static_cast<uint32_t>(bytes.bytes.size()), ResourceType::uti, "selected.uti.json", "Selected Item", "json", false});
    catalog.sources.push_back({path, std::filesystem::last_write_time(path)});
    for (size_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        discover(peer);
    }
    EXPECT_EQ(kernel::objects().object_count(), before);
    std::array<ViewInterestMessage, 2> accepted;
    std::array<ObjectViewSnapshot, 2> identities;
    for (size_t peer = 0; peer < 2; ++peer) {
        catalog_request(peer, BrowserMessageKind::object_open, 1, 3);
        accepted[peer] = interest_reply(peer);
        ASSERT_EQ(accepted[peer].op, ViewInterestOp::accepted);
        ASSERT_EQ(accepted[peer].key.kind, ViewKind::object);
        const auto snapshot = download(peer, accepted[peer]);
        ASSERT_TRUE(std::holds_alternative<ObjectViewSnapshot>(snapshot));
        identities[peer] = std::get<ObjectViewSnapshot>(snapshot);
        EXPECT_EQ(identities[peer].document, 3u);
        EXPECT_EQ(identities[peer].revision, 1u);
        EXPECT_EQ(identities[peer].object, accepted[peer].object);
        EXPECT_EQ(downloaded_frames, 1u);
        // Later readers use the resident object, without reopening its source.
        if (!peer) { std::filesystem::remove(path); }
    }
    EXPECT_EQ(identities[0].object, identities[1].object);
    EXPECT_EQ(areas.authority.roots[0].pins, 2u);
    const auto object = identities[0].object;
    ViewInterestMessage values{ViewInterestOp::open, {ViewKind::variables, {world.incarnation, 0, 0}}, 2};
    values.object = object;
    values.source_sequence = areas.authority.sequence;
    values.variables = {{object}};
    send_interest(0, values);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied); // Receipt is not installation.
    auto applied = accepted[0];
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    ASSERT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    values.request = 3;
    send_interest(0, values);
    const auto selected = interest_reply(0);
    ASSERT_EQ(selected.op, ViewInterestOp::accepted);
    const auto received = download(0, selected);
    ASSERT_TRUE(std::holds_alternative<VariableViewSnapshot>(received));
    EXPECT_EQ(std::get<VariableViewSnapshot>(received).scope, object);
    EXPECT_EQ(areas.authority.roots[0].pins, 3u);
    auto close = accepted[0];
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    const auto invalidated = interest_reply(0);
    EXPECT_EQ(invalidated.op, ViewInterestOp::resync);
    EXPECT_EQ(invalidated.key, selected.key);
    EXPECT_TRUE(transport.connections[0].subscriptions.grant.objects.empty());
    EXPECT_EQ(areas.authority.roots[0].pins, 1u);
    EXPECT_TRUE(kernel::objects().valid(object));
    values.request = 4;
    send_interest(0, values);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    close = accepted[1];
    close.op = ViewInterestOp::close;
    send_interest(1, close);
    EXPECT_EQ(interest_reply(1).op, ViewInterestOp::closed);
    EXPECT_FALSE(kernel::objects().valid(object));
    EXPECT_EQ(kernel::objects().object_count(), before);
    EXPECT_TRUE(transport.connections[1].subscriptions.grant.objects.empty());
}

TEST_F(CatalogViewTransport, StandaloneCatalogFailuresCancelAndDisconnectLeaveNoNativeGraphs)
{
    using namespace nw;
    const auto path = item_file;
    catalog.resources.push_back({3, static_cast<uint32_t>(std::filesystem::file_size(path)), ResourceType::uti, "selected.uti.json", "Item", "json", false});
    catalog.sources.push_back({path, std::filesystem::last_write_time(path)});
    authenticate(0);
    dependencies(0);
    catalog_request(0, BrowserMessageKind::object_open, 1, 3);
    EXPECT_EQ(Json::parse(receive(0))["status"], uint32_t(ViewInterestStatus::denied));
    EXPECT_EQ(kernel::objects().object_count(), before);
    discover(0);
    for (uint32_t resource : {1u, 2u, 4u}) {
        catalog_request(0, BrowserMessageKind::object_open, resource + 2, resource);
        const auto failed = Json::parse(receive(0));
        EXPECT_EQ(failed["kind"], "browse_object_failed");
        EXPECT_EQ(failed["status"], uint32_t(ViewInterestStatus::unavailable));
        EXPECT_EQ(kernel::objects().object_count(), before);
    }
    catalog_request(0, BrowserMessageKind::object_open, 7, 3, 2);
    EXPECT_EQ(Json::parse(receive(0))["status"], uint32_t(ViewInterestStatus::stale));
    catalog_request(0, BrowserMessageKind::object_open, 8, 3);
    const auto first = interest_reply(0);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    auto begin = announcement(0);
    begin.op = ViewTransferOp::cancel;
    send(0, begin);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(kernel::objects().object_count(), before);
    EXPECT_TRUE(transport.connections[0].subscriptions.grant.objects.empty());
    catalog_request(0, BrowserMessageKind::object_open, 9, 3);
    const auto second = interest_reply(0);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    EXPECT_NE(second.object, first.object);
    announcement(0);
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[0], 0, "Standalone pending reader closed", false));
    clients[0] = k_HSteamNetConnection_Invalid;
    await_peers(0);
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogViewTransport, StandaloneDuplicateReadersKeepGrantUntilLastIdentityExpires)
{
    using namespace nw;
    const auto path = item_file;
    catalog.resources.push_back({3, static_cast<uint32_t>(std::filesystem::file_size(path)), ResourceType::uti, "selected.uti.json", "Item", "json", false});
    catalog.sources.push_back({path, std::filesystem::last_write_time(path)});
    authenticate(0);
    dependencies(0);
    discover(0);
    std::array<ViewInterestMessage, 2> identities;
    for (size_t i = 0; i < identities.size(); ++i) {
        catalog_request(0, BrowserMessageKind::object_open, i + 1, 3);
        identities[i] = interest_reply(0);
        ASSERT_EQ(identities[i].op, ViewInterestOp::accepted);
        download(0, identities[i]);
        if (!i) {
            auto applied = identities[i];
            applied.op = ViewInterestOp::applied;
            send_interest(0, applied);
            ASSERT_EQ(interest_reply(0).op, ViewInterestOp::applied);
        }
    }
    EXPECT_EQ(identities[0].object, identities[1].object);
    EXPECT_EQ(transport.connections[0].subscriptions.grant.objects.size(), 1u);
    ViewInterestMessage values{ViewInterestOp::open, {ViewKind::variables, {world.incarnation, 0, 0}}, 3};
    values.object = identities[0].object;
    values.source_sequence = areas.authority.sequence;
    values.variables = {{values.object}};
    send_interest(0, values);
    auto selected = interest_reply(0);
    ASSERT_EQ(selected.op, ViewInterestOp::accepted);
    download(0, selected);
    selected.op = ViewInterestOp::applied;
    send_interest(0, selected);
    ASSERT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    auto close = identities[0];
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    ASSERT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(areas.authority.roots[0].pins, 2u);
    EXPECT_EQ(transport.connections[0].subscriptions.grant.objects.size(), 1u);
    auto& rows = transport.connections[0].subscriptions.rows;
    const auto last = std::ranges::find_if(rows, [&](const auto& row) { return row.accepted.key == identities[1].key; });
    ASSERT_NE(last, rows.end());
    ASSERT_EQ(last->phase, ViewInterestPhase::installing);
    last->progress_ms = UINT64_MAX; // A regressed clock expires the lease without a wall-clock wait.
    const auto expired = interest_reply(0);
    EXPECT_EQ(expired.op, ViewInterestOp::resync);
    EXPECT_EQ(expired.key, identities[1].key);
    const auto revoked = interest_reply(0);
    EXPECT_EQ(revoked.op, ViewInterestOp::resync);
    EXPECT_EQ(revoked.key, selected.key);
    EXPECT_TRUE(rows.empty());
    EXPECT_TRUE(transport.connections[0].subscriptions.grant.objects.empty());
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogViewTransport, ExplicitOpensShareNativeHandlesAndLastCloseUnloads)
{
    for (size_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        discover(peer);
    }
    EXPECT_EQ(nw::kernel::objects().object_count(), before); // Discovery loads nothing.
    std::array<ViewInterestMessage, 2> accepted;
    for (size_t peer = 0; peer < 2; ++peer) {
        catalog_request(peer, BrowserMessageKind::area_open);
        accepted[peer] = interest_reply(peer);
        ASSERT_EQ(accepted[peer].op, ViewInterestOp::accepted);
        const auto snapshot = download(peer, accepted[peer]);
        ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(snapshot));
        EXPECT_TRUE(std::get<AreaViewSnapshot>(snapshot).view.objects.empty());
        auto applied = accepted[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        EXPECT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
    }
    EXPECT_EQ(accepted[0].area, accepted[1].area);
    EXPECT_EQ(nw::kernel::objects().object_count(), before + 1);
    for (size_t peer = 0; peer < 2; ++peer) {
        auto close = accepted[peer];
        close.op = ViewInterestOp::close;
        send_interest(peer, close);
        EXPECT_EQ(interest_reply(peer).op, ViewInterestOp::closed);
        EXPECT_EQ(nw::kernel::objects().object_count(), before + (peer == 0 ? 1 : 0));
    }
    EXPECT_TRUE(transport.connections[0].subscriptions.grant.areas.empty());
    EXPECT_TRUE(transport.connections[1].subscriptions.grant.areas.empty());
    catalog_request(0, BrowserMessageKind::area_open, 2);
    const auto reopened = interest_reply(0);
    ASSERT_EQ(reopened.op, ViewInterestOp::accepted);
    EXPECT_NE(reopened.area, accepted[0].area);
    auto cancel = announcement(0);
    cancel.op = ViewTransferOp::cancel;
    send(0, cancel);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
}

TEST_F(CatalogViewTransport, LegacyCatalogAreaFailsWithoutAllocatingOrGranting)
{
    catalog.resources[1].format = "gff";
    catalog.resources[1].type = nw::ResourceType::are;
    catalog.resources[1].path = "unsupported.are";
    authenticate(0);
    dependencies(0);
    discover(0);
    catalog_request(0, BrowserMessageKind::area_open);
    const auto reply = Json::parse(receive(0));
    EXPECT_EQ(reply["kind"], "browse_area_failed");
    EXPECT_EQ(reply["status"], uint32_t(ViewInterestStatus::unavailable));
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
    EXPECT_TRUE(transport.connections[0].subscriptions.grant.areas.empty());
}

TEST_F(CatalogViewTransport, ImportedAreaProjectsOnlyPlacedObjectsAndRetainsIndependentPeerPins)
{
    imported_area_sources();
    std::array<ViewInterestMessage, 2> accepted;
    for (size_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        discover(peer);
    }
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
    for (size_t peer = 0; peer < 2; ++peer) {
        // Exercise host admission directly; the BrowserConnection test below
        // separately checks the normal client request and receipt lifecycle.
        catalog_request(peer, BrowserMessageKind::area_open);
        accepted[peer] = interest_reply(peer);
        ASSERT_EQ(accepted[peer].op, ViewInterestOp::accepted);
        const auto snapshot = download(peer, accepted[peer]);
        RecordProperty(peer ? "second_client_snapshot_compressed_bytes" : "first_client_snapshot_compressed_bytes", downloaded_bytes);
        ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(snapshot));
        const auto& view = std::get<AreaViewSnapshot>(snapshot).view;
        EXPECT_EQ(view.area, accepted[peer].area);
        EXPECT_EQ(view.width, 16);
        EXPECT_EQ(view.height, 16);
        EXPECT_EQ(view.tiles.size(), 256u);
        EXPECT_EQ(view.objects.size(), 10u); // Inventory descendants stay server-side.
        EXPECT_EQ(nw::kernel::objects().object_count(), before + 102);
        auto applied = accepted[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        EXPECT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
    }
    EXPECT_EQ(accepted[0].area, accepted[1].area);
    for (size_t peer = 0; peer < 2; ++peer) {
        auto close = accepted[peer];
        close.op = ViewInterestOp::close;
        send_interest(peer, close);
        EXPECT_EQ(interest_reply(peer).op, ViewInterestOp::closed);
        EXPECT_EQ(nw::kernel::objects().object_count(), before + (peer == 0 ? 102 : 0));
    }
}

TEST_F(CatalogViewTransport, ImportedBrowserConnectionsReceiveSnapshotsAndDetailsWithoutAuthoredFiles)
{
    using namespace nw::toolset;
    imported_area_sources();
    const auto root = std::filesystem::temp_directory_path() / ("rollnw-imported-browser-" + detail::workspace_random_token());
    std::filesystem::create_directories(root);
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    auto cleanup = scope_exit([&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
        }
        std::filesystem::remove_all(root);
    });
    const auto module = root / "module.ifo.json";
    std::ofstream{module} << "{}";
    catalog.sources[0] = {module, std::filesystem::last_write_time(module)};
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(start_browser_session(sessions[i], root / std::to_string(i), error));
        ASSERT_TRUE(connect_browser(connections[i], sessions[i], transport.port, owner, error));
    }
    const auto wait_for = [&](auto done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            for (size_t i = 0; i < sessions.size(); ++i) {
                if (!connections[i].sockets) { continue; }
                if (!pump_browser_connection(connections[i], sessions[i])) {
                    ADD_FAILURE() << sessions[i].diagnostic;
                    return false;
                }
                // Transport admission only: no resource-manager or graphics mount.
                if (sessions[i].phase == BrowserPhase::finalize) { sessions[i].phase = BrowserPhase::ready; }
            }
            if (done()) { return true; }
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    };
    ASSERT_TRUE(wait_for([&] { return sessions[0].phase == BrowserPhase::ready && sessions[1].phase == BrowserPhase::ready; }));
    EXPECT_NE(sessions[0].directory, sessions[1].directory);
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(enable_browser_views(sessions[i], connections[i].views, detail::network_time_ms(), error));
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.discovered && connections[1].views.discovered; }));
    std::array<uint64_t, 2> requests{}, inspections{};
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(open_browser_area(sessions[i], connections[i].views, 2, true, detail::network_time_ms(), requests[i], error, true)) << error;
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[0].phase == BrowserViewPhase::ready && connections[1].views.rows[0].phase == BrowserViewPhase::ready; }));
    const auto handle = connections[0].views.rows[0].accepted.area;
    EXPECT_EQ(handle, connections[1].views.rows[0].accepted.area);
    for (size_t i = 0; i < sessions.size(); ++i) {
        const auto& view = std::get<AreaViewSnapshot>(connections[i].views.rows[0].snapshot).view;
        EXPECT_EQ(view.tiles.size(), 256);
        EXPECT_EQ(view.objects.size(), 10);
        EXPECT_EQ(nw::kernel::objects().object_count(), before + 102);
        ASSERT_TRUE(install_browser_views(connections[i].views, {&requests[i], 1}, detail::network_time_ms(), error));
        ASSERT_TRUE(wait_for([&] { return connections[i].views.rows[0].phase == BrowserViewPhase::live; }));
        if (i == 0) { EXPECT_EQ(connections[1].views.rows[0].phase, BrowserViewPhase::ready); }
    }
    // Publish native spatial cuts through the same catalog-owned authority;
    // this fixture exercises delivery/install barriers, not durable journaling.
    const auto& initial = std::get<AreaViewSnapshot>(connections[0].views.rows[0].snapshot);
    const auto placed = std::ranges::find_if(initial.view.objects, [](const auto& row) { return row.object.type == nw::ObjectType::waypoint; });
    ASSERT_NE(placed, initial.view.objects.end());
    auto spatial = AreaSpatialRow{placed->object, placed->position, placed->orientation, placed->scale};
    const auto native_root = std::ranges::find_if(areas.authority.roots, [&](const auto& row) { return row.source.object == handle; });
    ASSERT_NE(native_root, areas.authority.roots.end());
    for (int step = 0; step < 2; ++step) {
        const auto baseline = native_root->changed_sequence;
        const auto sequence = areas.authority.sequence + 1;
        spatial.position.x += 1.0f;
        ASSERT_TRUE(nw::kernel::objects().components().set_position(spatial.object, spatial.position));
        ViewAreaCut cut;
        cut.baseline = baseline;
        cut.sequence = sequence;
        cut.count = 1;
        cut.objects[0] = spatial;
        native_root->area_changes.push_back(cut);
        native_root->sequence = native_root->changed_sequence = areas.authority.sequence = sequence;
        ASSERT_TRUE(wait_for([&] { return connections[0].views.area_updates[0].phase == BrowserViewPhase::ready
                                       && connections[1].views.area_updates[0].phase == BrowserViewPhase::ready; }));
        for (size_t i = 0; i < sessions.size(); ++i) {
            auto& views = connections[i].views;
            EXPECT_TRUE(views.rows[0].accepted.spatial_updates);
            EXPECT_EQ(views.rows[0].accepted.key.context.sequence, baseline);
            ASSERT_TRUE(install_browser_area_updates(views, {&requests[i], 1}, detail::network_time_ms(), error)) << error;
            ASSERT_TRUE(wait_for([&] { return views.rows[0].phase == BrowserViewPhase::live; }));
            EXPECT_EQ(views.rows[0].accepted.key.context.sequence, sequence);
            const auto& installed = std::get<AreaViewSnapshot>(views.rows[0].snapshot);
            const auto changed = std::ranges::find(installed.view.objects, spatial.object, &ViewObject::object);
            ASSERT_NE(changed, installed.view.objects.end());
            EXPECT_EQ(changed->position, spatial.position);
            if (!i) {
                EXPECT_EQ(connections[1].views.rows[0].accepted.key.context.sequence, baseline);
                EXPECT_EQ(connections[1].views.area_updates[0].phase, BrowserViewPhase::ready);
            }
        }
    }
    for (size_t i = 0; i < sessions.size(); ++i) {
        const nw::ObjectInspectionSelection selected{handle};
        ASSERT_TRUE(open_browser_inspections(sessions[i], connections[i].views, requests[i], {&selected, 1}, detail::network_time_ms(), inspections[i], error));
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[2].phase == BrowserViewPhase::ready && connections[1].views.rows[2].phase == BrowserViewPhase::ready; }));
    for (size_t i = 0; i < sessions.size(); ++i) {
        ObjectDetailsSnapshot details;
        ASSERT_TRUE(build_browser_inspection_details(connections[i].views, inspections[i], {&details, 1}, error)) << error;
        EXPECT_EQ(details.status, ObjectDetailsStatus::ready);
        EXPECT_NE(details.text.find("test_area"), std::string::npos);
        EXPECT_TRUE(std::ranges::all_of(details.rows, [](const auto& row) { return row.editor == ObjectDetailsEditorKind::read_only; }));
        for (size_t j = 1; j < sessions[i].catalog.size(); ++j) {
            EXPECT_FALSE(sessions[i].complete[j]);
            EXPECT_EQ(sessions[i].received[j], 0);
            EXPECT_FALSE(std::filesystem::exists(sessions[i].resources_path / sessions[i].catalog[j].path));
        }
        ASSERT_TRUE(close_browser_views(connections[i].views, {&requests[i], 1}, detail::network_time_ms(), error));
        ASSERT_TRUE(wait_for([&] { return std::ranges::all_of(connections[i].views.rows, [](const auto& row) { return row.phase == BrowserViewPhase::empty; }); }));
        EXPECT_EQ(nw::kernel::objects().object_count(), before + (i == 0 ? 102 : 0));
    }
}

TEST_F(CatalogViewTransport, BrowserStandaloneTabsReadSelectedValuesWithoutAuthoredFilesAndReconnectIndependently)
{
    using namespace nw;
    using namespace nw::toolset;
    std::vector<smalls::PropsetViewDefinition> declarations;
    ASSERT_TRUE(kernel::runtime().profile_replication_views(declarations, error)) << error;
    ASSERT_TRUE(register_view_information(areas.authority, 1, declarations, error)) << error;
    const auto source = item_file;
    for (uint32_t id : {3u, 4u}) {
        catalog.resources.push_back({id, static_cast<uint32_t>(std::filesystem::file_size(source)), ResourceType::uti,
            id == 3 ? "selected.uti.json" : "other.uti.json", "Item", "json", false});
        catalog.sources.push_back({source, std::filesystem::last_write_time(source)});
    }
    const auto cache = std::filesystem::temp_directory_path() / ("rollnw-object-browser-" + server::detail::workspace_random_token());
    std::filesystem::create_directories(cache);
    const auto module = cache / "module.ifo.json";
    std::ofstream{module} << "{}";
    catalog.sources[0] = {module, std::filesystem::last_write_time(module)};
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    auto cleanup = scope_exit([&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
        }
        std::filesystem::remove_all(cache);
    });
    const auto wait_for = [&](auto done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            for (size_t i = 0; i < sessions.size(); ++i) {
                if (!connections[i].sockets) { continue; }
                if (!pump_browser_connection(connections[i], sessions[i])) {
                    ADD_FAILURE() << sessions[i].diagnostic;
                    return false;
                }
                if (sessions[i].phase == BrowserPhase::finalize) { sessions[i].phase = BrowserPhase::ready; }
            }
            if (done()) { return true; }
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    };
    const auto phase = [&](size_t peer, uint64_t request) {
        const auto& rows = connections[peer].views.rows;
        const auto found = std::ranges::find(rows, request, &BrowserView::request);
        return found == rows.end() ? BrowserViewPhase::empty : found->phase;
    };
    const auto install = [&](size_t peer, uint64_t request) {
        ASSERT_TRUE(wait_for([&] { return phase(peer, request) == BrowserViewPhase::ready; }));
        ASSERT_TRUE(install_browser_views(connections[peer].views, {&request, 1}, server::detail::network_time_ms(), error)) << error;
        ASSERT_TRUE(wait_for([&] { return phase(peer, request) == BrowserViewPhase::live; }));
    };
    std::array<uint64_t, 2> roots{}, metadata{}, named{}, variables{}, icons{};
    const auto connect = [&](size_t peer) {
        ASSERT_TRUE(start_browser_session(sessions[peer], cache / std::to_string(peer), error)) << error;
        ASSERT_TRUE(connect_browser(connections[peer], sessions[peer], transport.port, owner, error)) << error;
        ASSERT_TRUE(wait_for([&] { return sessions[peer].phase == BrowserPhase::ready; }));
        ASSERT_TRUE(enable_browser_views(sessions[peer], connections[peer].views, server::detail::network_time_ms(), error));
        ASSERT_TRUE(wait_for([&] { return connections[peer].views.discovered; }));
    };
    for (size_t peer = 0; peer < 2; ++peer) {
        connect(peer);
        auto& views = connections[peer].views;
        auto& session = sessions[peer];
        ASSERT_TRUE(open_browser_object(session, views, 3, server::detail::network_time_ms(), roots[peer], error)) << error;
        ASSERT_TRUE(wait_for([&] { return browser_object(views, roots[peer]); }));
        const auto object = browser_object(views, roots[peer])->object;
        const ScalarVariableSelection variable{object};
        uint64_t unused = 999;
        EXPECT_FALSE(open_browser_variables(session, views, roots[peer], {&variable, 1}, server::detail::network_time_ms(), unused, error));
        install(peer, roots[peer]);
        ASSERT_TRUE(open_browser_variables(session, views, roots[peer], {&variable, 1}, server::detail::network_time_ms(), variables[peer], error));
        install(peer, variables[peer]);
        ObjectVariablePagePresentation rows;
        ASSERT_TRUE(build_browser_variable_presentations(views, variables[peer], {&rows, 1}, error)) << error;
        ASSERT_TRUE(open_browser_item_icons(session, views, roots[peer], 0, {&object, 1}, server::detail::network_time_ms(), icons[peer], error));
        install(peer, icons[peer]);
        WorkspaceItemIcons layers;
        ASSERT_TRUE(build_browser_item_icons(views, icons[peer], layers, error)) << error;
        ASSERT_EQ(layers.items.size(), 1u);
        EXPECT_EQ(layers.items[0].item, object);
        ASSERT_TRUE(open_browser_information(session, views, server::detail::network_time_ms(), metadata[peer], error));
        install(peer, metadata[peer]);
        const NamedInspectionSelection selected{object, "object_details", 2};
        ASSERT_TRUE(open_browser_presentations(session, views, roots[peer], metadata[peer], {&selected, 1}, server::detail::network_time_ms(), named[peer], error));
        install(peer, named[peer]);
        std::vector<NamedInspection> details;
        ASSERT_TRUE(build_browser_presentations(views, named[peer], details, error)) << error;
        ASSERT_EQ(details.size(), 1u);
        EXPECT_FALSE(details[0].rows.empty());
        for (uint32_t id : {3u, 4u}) {
            EXPECT_FALSE(session.complete[id - 1]);
            EXPECT_EQ(session.received[id - 1], 0u);
            EXPECT_FALSE(std::filesystem::exists(session.resources_path / session.catalog[id - 1].path));
        }
    }
    const auto handle = browser_object(connections[0].views, roots[0])->object;
    EXPECT_EQ(handle, browser_object(connections[1].views, roots[1])->object);
    EXPECT_EQ(kernel::objects().object_count(), before + 1);
    uint64_t other = 0;
    ASSERT_TRUE(open_browser_object(sessions[0], connections[0].views, 4, server::detail::network_time_ms(), other, error));
    install(0, other);
    EXPECT_EQ(phase(0, roots[0]), BrowserViewPhase::live);
    EXPECT_EQ(phase(0, named[0]), BrowserViewPhase::live);
    EXPECT_EQ(kernel::objects().object_count(), before + 2);
    ASSERT_TRUE(close_browser_views(connections[0].views, {&roots[0], 1}, server::detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return phase(0, roots[0]) == BrowserViewPhase::empty && phase(0, named[0]) == BrowserViewPhase::empty; }));
    EXPECT_NE(browser_object(connections[0].views, other), nullptr);
    EXPECT_NE(browser_information(connections[0].views, metadata[0]), nullptr);
    EXPECT_NE(browser_object(connections[1].views, roots[1]), nullptr);
    close_browser_connection(connections[0]);
    close_browser_session(sessions[0]);
    ASSERT_TRUE(wait_for([&] { return transport.connections.size() == 1 && kernel::objects().object_count() == before + 1; }));
    connect(0);
    ASSERT_TRUE(open_browser_object(sessions[0], connections[0].views, 3, server::detail::network_time_ms(), roots[0], error));
    install(0, roots[0]);
    EXPECT_EQ(browser_object(connections[0].views, roots[0])->object, handle);
    EXPECT_FALSE(sessions[0].complete[2]);
    for (size_t peer = 0; peer < 2; ++peer) {
        close_browser_connection(connections[peer]);
        close_browser_session(sessions[peer]);
    }
    ASSERT_TRUE(wait_for([&] { return transport.connections.empty(); }));
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(CatalogViewTransport, RequiresOptInAndRejectsStaleUnknownAndChangedSourcesWithoutLoading)
{
    authenticate(0);
    dependencies(0);
    catalog_request(0, BrowserMessageKind::area_open);
    EXPECT_EQ(Json::parse(receive(0))["status"], static_cast<int>(ViewInterestStatus::denied));
    discover(0);
    catalog_request(0, BrowserMessageKind::area_open, 1, 2, 99);
    EXPECT_EQ(Json::parse(receive(0))["status"], static_cast<int>(ViewInterestStatus::stale));
    catalog_request(0, BrowserMessageKind::area_open, 1, 100);
    EXPECT_EQ(Json::parse(receive(0))["status"], static_cast<int>(ViewInterestStatus::unavailable));
    catalog_request(0, BrowserMessageKind::area_open, 1);
    EXPECT_EQ(Json::parse(receive(0))["status"], static_cast<int>(ViewInterestStatus::stale));
    std::ofstream{file, std::ios::app} << ' ';
    catalog_request(0, BrowserMessageKind::area_open, 2);
    EXPECT_EQ(Json::parse(receive(0))["status"], static_cast<int>(ViewInterestStatus::unavailable));
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
}

TEST_F(CatalogViewTransport, DiscoveryBeforeDependenciesClosesPeerAndDisconnectDropsNativeRoot)
{
    authenticate(0);
    catalog_request(0, BrowserMessageKind::view_capabilities_request);
    await_peers(0);
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
    authenticate(1);
    dependencies(1);
    discover(1);
    catalog_request(1, BrowserMessageKind::area_open);
    ASSERT_EQ(interest_reply(1).op, ViewInterestOp::accepted);
    ASSERT_EQ(announcement(1).op, ViewTransferOp::begin);
    transport.sockets->CloseConnection(clients[1], 0, "Leave before receipt", false);
    clients[1] = 0;
    await_peers(0);
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
}

TEST_F(CatalogViewTransport, BrowserConnectionsStageIndependentlyAndApplyOnlyAfterInstallation)
{
    using namespace nw::toolset;
    // Author stock on the server fixture before discovery; neither client receives the CAF.
    auto native = Json::parse(detail::read_workspace_file(file, 1024 * 1024));
    auto* store = nw::kernel::objects().make<nw::Store>();
    for (int i = 0; i < 2; ++i) {
        auto* item = nw::kernel::objects().make<nw::Item>();
        item->name.add(nw::LanguageID::english, std::string(16000, static_cast<char>('a' + i)));
        item->name.add(nw::LanguageID::french, "Stock français");
        store->inventory().miscellaneous.items.push_back({false, 0, 0, item->handle()});
    }
    Json stock;
    ASSERT_TRUE(nw::serialize(store, stock, nw::SerializationProfile::instance));
    nw::kernel::objects().destroy(store->handle());
    native["stores"].push_back(std::move(stock));
    const auto source = native.dump();
    std::ofstream{file} << source;
    catalog.resources[1].size = static_cast<uint32_t>(source.size());
    catalog.sources[1].modified = std::filesystem::last_write_time(file);
    const auto root = std::filesystem::temp_directory_path() / ("rollnw-browser-views-" + detail::workspace_random_token());
    std::filesystem::create_directories(root);
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    auto cleanup = scope_exit([&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
        }
        std::filesystem::remove_all(root);
    });
    const auto module = root / "module.ifo.json";
    const auto asset = root / "support.txt";
    std::ofstream{module} << "{}";
    std::ofstream{asset} << "support";
    catalog.sources[0] = {module, std::filesystem::last_write_time(module)};
    catalog.resources.push_back({3, 7, nw::ResourceType::txt, "support.txt", "Support", "binary", false});
    catalog.sources.push_back({asset, std::filesystem::last_write_time(asset)});
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(start_browser_session(sessions[i], root / std::to_string(i), error));
        ASSERT_TRUE(connect_browser(connections[i], sessions[i], transport.port, owner, error));
    }
    const auto wait_for = [&](auto done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            for (size_t i = 0; i < sessions.size(); ++i) {
                if (!connections[i].sockets) { continue; }
                if (!pump_browser_connection(connections[i], sessions[i])) {
                    ADD_FAILURE() << sessions[i].diagnostic;
                    return false;
                }
                // This transport fixture needs no graphical resource mounting.
                if (sessions[i].phase == BrowserPhase::finalize) { sessions[i].phase = BrowserPhase::ready; }
            }
            if (done()) { return true; }
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    };
    ASSERT_TRUE(wait_for([&] { return sessions[0].phase == BrowserPhase::ready && sessions[1].phase == BrowserPhase::ready; }));
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
    EXPECT_EQ(connections[0].views.world, 0u);
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(enable_browser_views(sessions[i], connections[i].views, detail::network_time_ms(), error));
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.discovered && connections[1].views.discovered; }));
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
    std::array<uint64_t, 2> requests{};
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(open_browser_area(sessions[i], connections[i].views, 2, true, detail::network_time_ms(), requests[i], error, true, true, true)) << error;
        const uint32_t asset_id = 3;
        ASSERT_TRUE(request_browser_resources(sessions[i], std::span{&asset_id, 1}));
    }
    ASSERT_TRUE(wait_for([&] {
        return connections[0].views.rows[0].phase == BrowserViewPhase::ready
            && connections[1].views.rows[0].phase == BrowserViewPhase::ready
            && sessions[0].complete[2] && sessions[1].complete[2]
            && std::ranges::all_of(transport.connections, [](const auto& c) { return c.view_send.phase == ViewTransferPhase::complete; });
    }));
    EXPECT_EQ(nw::kernel::objects().object_count(), before + 4); // One server area, Store and two stock items shared by both peers.
    EXPECT_EQ(connections[0].views.rows[0].accepted.area, connections[1].views.rows[0].accepted.area);
    for (size_t i = 0; i < sessions.size(); ++i) {
        EXPECT_FALSE(sessions[i].complete[1]); // No authored CAF downloaded.
        EXPECT_FALSE(std::filesystem::exists(sessions[i].resources_path / "selected.caf.json"));
        ASSERT_EQ(transport.connections[i].subscriptions.rows.size(), 1u);
        EXPECT_EQ(transport.connections[i].subscriptions.rows[0].phase, ViewInterestPhase::installing);
    }
    ASSERT_TRUE(install_browser_views(connections[0].views, std::span{&requests[0], 1}, detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[0].phase == BrowserViewPhase::live; }));
    EXPECT_EQ(connections[1].views.rows[0].phase, BrowserViewPhase::ready);
    ASSERT_TRUE(install_browser_views(connections[1].views, std::span{&requests[1], 1}, detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[1].views.rows[0].phase == BrowserViewPhase::live; }));
    std::array<uint64_t, 2> inspections{};
    for (size_t i = 0; i < sessions.size(); ++i) {
        EXPECT_EQ(connections[i].views.capabilities, expected_area_capabilities);
        EXPECT_EQ(connections[i].views.interest_revision, view_interest_version);
        EXPECT_TRUE(connections[i].views.rows[0].accepted.tile_updates);
        EXPECT_TRUE(connections[i].views.rows[0].accepted.membership_updates);
        EXPECT_TRUE(transport.connections[i].subscriptions.rows[0].accepted.membership_updates);
        const nw::ObjectInspectionSelection selected{connections[i].views.rows[0].accepted.area,
            nw::ObjectInspectionSurface::details, i ? nw::LanguageID::french : nw::LanguageID::english};
        ASSERT_TRUE(open_browser_inspections(sessions[i], connections[i].views, requests[i], std::span{&selected, 1},
            detail::network_time_ms(), inspections[i], error))
            << error;
    }
    ASSERT_TRUE(wait_for([&] {
        return connections[0].views.rows[2].phase == BrowserViewPhase::ready
            && connections[1].views.rows[2].phase == BrowserViewPhase::ready;
    }));
    for (size_t i = 0; i < sessions.size(); ++i) {
        ObjectDetailsSnapshot details;
        ASSERT_TRUE(build_browser_inspection_details(connections[i].views, inspections[i], std::span{&details, 1}, error)) << error;
        EXPECT_EQ(details.status, ObjectDetailsStatus::ready);
        EXPECT_NE(details.text.find(i ? "Zone française" : "Inspection area"), std::string::npos);
        EXPECT_TRUE(std::ranges::all_of(details.rows, [](const auto& row) { return row.editor == ObjectDetailsEditorKind::read_only; }));
        EXPECT_FALSE(sessions[i].complete[1]);
    }
    EXPECT_EQ(nw::kernel::objects().object_count(), before + 4);
    ASSERT_TRUE(install_browser_views(connections[0].views, std::span{&inspections[0], 1}, detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[2].phase == BrowserViewPhase::live; }));
    EXPECT_EQ(connections[1].views.rows[2].phase, BrowserViewPhase::ready);
    std::array<uint64_t, 2> lists{};
    for (size_t i = 0; i < sessions.size(); ++i) {
        const auto& area = std::get<AreaViewSnapshot>(connections[i].views.rows[0].snapshot).view;
        ASSERT_EQ(area.objects.size(), 1u); // Store stock does not enter the gameplay display rows.
        ASSERT_EQ(area.objects[0].object.type, nw::ObjectType::store);
        const nw::ObjectListSelection selected{.owner = area.objects[0].object,
            .language = i ? nw::LanguageID::french : nw::LanguageID::english,
            .first = static_cast<uint32_t>(i),
            .count = 1};
        ASSERT_TRUE(open_browser_lists(sessions[i], connections[i].views, requests[i], std::span{&selected, 1},
            detail::network_time_ms(), lists[i], error))
            << error;
    }
    ASSERT_TRUE(wait_for([&] {
        return connections[0].views.rows[4].phase == BrowserViewPhase::ready
            && connections[1].views.rows[4].phase == BrowserViewPhase::ready;
    }));
    std::array<ObjectListPresentation, 2> pages;
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(build_browser_list_presentations(connections[i].views, lists[i], std::span{&pages[i], 1}, error)) << error;
        EXPECT_EQ(pages[i].total, 2u);
        ASSERT_EQ(pages[i].items.size(), 1u);
        EXPECT_EQ(pages[i].selection.first, i);
        EXPECT_EQ(pages[i].items[0].cells[1], i ? "Stock français" : std::string(16000, 'a'));
        EXPECT_FALSE(sessions[i].complete[1]);
        EXPECT_FALSE(std::filesystem::exists(sessions[i].resources_path / "selected.caf.json"));
    }
    EXPECT_NE(pages[0].items[0].key, pages[1].items[0].key);
    EXPECT_EQ(nw::kernel::objects().object_count(), before + 4);
    ASSERT_TRUE(install_browser_views(connections[0].views, std::span{&lists[0], 1}, detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[4].phase == BrowserViewPhase::live; }));
    EXPECT_EQ(connections[1].views.rows[4].phase, BrowserViewPhase::ready);
    ASSERT_TRUE(close_browser_views(connections[0].views, std::span{&requests[0], 1}, detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[0].phase == BrowserViewPhase::empty && connections[0].views.rows[2].phase == BrowserViewPhase::empty && connections[0].views.rows[4].phase == BrowserViewPhase::empty; }));
    EXPECT_EQ(nw::kernel::objects().object_count(), before + 4);
    ASSERT_TRUE(close_browser_views(connections[1].views, std::span{&requests[1], 1}, detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[1].views.rows[0].phase == BrowserViewPhase::empty && connections[1].views.rows[2].phase == BrowserViewPhase::empty && connections[1].views.rows[4].phase == BrowserViewPhase::empty; }));
    EXPECT_EQ(nw::kernel::objects().object_count(), before);

    // Cancellation before the accepted identity arrives still releases its pin.
    ASSERT_TRUE(open_browser_area(sessions[0], connections[0].views, 2, true, detail::network_time_ms(), requests[0], error));
    ASSERT_TRUE(close_browser_views(connections[0].views, std::span{&requests[0], 1}, detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[0].phase == BrowserViewPhase::empty && connections[0].views.rows[2].phase == BrowserViewPhase::empty && connections[0].views.rows[4].phase == BrowserViewPhase::empty; }));
    EXPECT_EQ(nw::kernel::objects().object_count(), before);

    close_browser_connection(connections[0]);
    EXPECT_EQ(connections[0].views.world, 0u);
    close_browser_session(sessions[0]);
    ASSERT_TRUE(wait_for([&] { return transport.connections.size() == 1; }));
    ASSERT_TRUE(start_browser_session(sessions[0], root / "reconnect", error));
    ASSERT_TRUE(connect_browser(connections[0], sessions[0], transport.port, owner, error));
    ASSERT_TRUE(wait_for([&] { return sessions[0].phase == BrowserPhase::ready; }));
    EXPECT_EQ(connections[0].views.world, 0u); // Reconnect never silently resubscribes.
    EXPECT_EQ(nw::kernel::objects().object_count(), before);

    ASSERT_TRUE(enable_browser_views(sessions[0], connections[0].views, detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.discovered; }));
    ASSERT_TRUE(open_browser_area(sessions[0], connections[0].views, 2, true, detail::network_time_ms(), requests[0], error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[0].phase == BrowserViewPhase::ready; }));
    ASSERT_TRUE(install_browser_views(connections[0].views, std::span{&requests[0], 1}, detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[0].phase == BrowserViewPhase::live; }));
    const nw::ObjectInspectionSelection selected{connections[0].views.rows[0].accepted.area};
    ASSERT_TRUE(open_browser_inspections(sessions[0], connections[0].views, requests[0], std::span{&selected, 1},
        detail::network_time_ms(), inspections[0], error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[2].phase == BrowserViewPhase::ready; }));
    close_transport(transport); // A server loss must discard even complete inspection staging.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (connections[0].sockets && std::chrono::steady_clock::now() < deadline) {
        (void)pump_browser_connection(connections[0], sessions[0]);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(connections[0].sockets, nullptr);
    EXPECT_EQ(connections[0].views.world, 0u);
    EXPECT_EQ(sessions[0].phase, BrowserPhase::failed);
    EXPECT_FALSE(sessions[0].diagnostic.empty());
    ASSERT_TRUE(release_catalog_views(areas, error));
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
}

TEST_F(ViewTransport, PropsetMirrorsInstallIndependentlyAcrossCancellationAndCompressedDelivery)
{
    authenticate(0);
    dependencies(0);
    authenticate(1);
    dependencies(1);
    std::array<PropsetReplica, 2> mirrors;
    const auto await_transfer = [&](size_t peer, ViewTransferPhase phase) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (transport.connections[peer].view_send.phase != phase && std::chrono::steady_clock::now() < deadline) {
            pump();
        }
        EXPECT_EQ(transport.connections[peer].view_send.phase, phase);
    };
    for (uint32_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(offer(i, propset_test::manifest()));
        ViewInterestMessage accepted;
        accepted.key = propset_test::manifest_key(); // Trusted host-offer seam; no RNVI grant is invented.
        const ViewSnapshot received = download(i, accepted);
        ASSERT_TRUE(install_propset_manifests(std::span{&accepted.key, 1}, std::span{&received, 1}, std::span{&mirrors[i], 1}, error)) << error;
        await_transfer(i, ViewTransferPhase::complete);
    }
    const std::array<uint32_t, 2> peers{0, 1};
    const std::array<ViewSnapshot, 2> sources{propset_test::baseline(true), propset_test::baseline()};
    std::array<bool, 2> sent{};
    ASSERT_TRUE(offer_transport_views(transport, peers, sources, sent, error)) << error;
    ASSERT_TRUE(sent[0] && sent[1]);
    const auto paused = announcement(0); // Client zero never pulls the first frame.
    ViewInterestMessage accepted;
    accepted.key = propset_test::baseline_key();
    const auto small_request = propset_test::request();
    const ViewSnapshot received = download(1, accepted);
    ASSERT_EQ(transport.connections[0].view_send.phase, ViewTransferPhase::active);
    PropsetBaseline values;
    EXPECT_FALSE(read_propset_replicas(std::span{&mirrors[1], 1}, std::span{&small_request, 1}, std::span{&values, 1}, error));
    ASSERT_TRUE(install_propset_replicas(std::span{&accepted.key, 1}, std::span{&small_request, 1}, std::span{&received, 1}, std::span{&mirrors[1], 1}, error)) << error;
    ASSERT_TRUE(read_propset_replicas(std::span{&mirrors[1], 1}, std::span{&small_request, 1}, std::span{&values, 1}, error)) << error;
    EXPECT_EQ(values, propset_test::baseline().baseline);
    EXPECT_EQ(downloaded_frames, 1);
    await_transfer(1, ViewTransferPhase::complete);
    send(0, ViewTransferMessage{ViewTransferOp::cancel, paused.key, paused.total});
    await_transfer(0, ViewTransferPhase::failed);
    EXPECT_TRUE(transport.connections[0].view_send.bytes.empty());
    EXPECT_EQ(mirrors[0].key().context.world, 0);
    auto replacement = propset_test::baseline(true);
    replacement.context.subscription = 3;
    ASSERT_TRUE(offer(0, replacement));
    accepted.key.context = replacement.context;
    const auto large_request = propset_test::request(true);
    const ViewSnapshot large_received = download(0, accepted);
    EXPECT_EQ(downloaded_frames, 3);
    RecordProperty("baseline_frames", std::to_string(downloaded_frames));
    RecordProperty("baseline_compressed_bytes", std::to_string(downloaded_bytes));
    ASSERT_TRUE(install_propset_replicas(std::span{&accepted.key, 1}, std::span{&large_request, 1}, std::span{&large_received, 1}, std::span{&mirrors[0], 1}, error)) << error;
    ASSERT_TRUE(read_propset_replicas(std::span{&mirrors[0], 1}, std::span{&large_request, 1}, std::span{&values, 1}, error)) << error;
    EXPECT_EQ(values, replacement.baseline);
    await_transfer(0, ViewTransferPhase::complete);
    reset_propset_replicas(std::span{&mirrors[0], 1});
    EXPECT_FALSE(read_propset_replicas(std::span{&mirrors[0], 1}, std::span{&large_request, 1}, std::span{&values, 1}, error));
    ASSERT_TRUE(read_propset_replicas(std::span{&mirrors[1], 1}, std::span{&small_request, 1}, std::span{&values, 1}, error)) << error;
    EXPECT_EQ(values, propset_test::baseline().baseline);
}

} // namespace

TEST_F(NativeViewTransport, TwoPeersReceiveSelectedInspectionsWithIndependentGrantsAndInstallBarriers)
{
    auto* area = nw::kernel::objects().get<nw::Area>(root);
    ASSERT_NE(area, nullptr);
    area->name = nw::LocString{};
    area->name.add(nw::LanguageID::english, std::string(16000, 'a'));
    area->name.add(nw::LanguageID::french, "Zone française");
    area->comment = std::string(16000, 'b');
    authenticate(0);
    dependencies(0);
    authenticate(1);
    dependencies(1);
    auto request = interest(1, ViewKind::inspections);
    request.inspections = {{root}};
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    grant(0, read_inspection_views);
    grant(1, read_inspection_views);
    request.request = 2;
    send_interest(0, request);
    request.inspections[0].language = nw::LanguageID::french;
    send_interest(1, request);
    const auto first = interest_reply(0);
    const auto second = interest_reply(1);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    const auto one = download(0, first);
    const auto two = download(1, second);
    ASSERT_TRUE(std::holds_alternative<InspectionViewSnapshot>(one));
    ASSERT_TRUE(std::holds_alternative<InspectionViewSnapshot>(two));
    const auto& english = std::get<InspectionViewSnapshot>(one);
    const auto& french = std::get<InspectionViewSnapshot>(two);
    ASSERT_EQ(english.views.size(), 1u);
    ASSERT_EQ(french.views.size(), 1u);
    EXPECT_EQ(english.scope, root);
    EXPECT_EQ(french.views[0].selection, request.inspections[0]);
    EXPECT_EQ(english.context, first.key.context);
    EXPECT_EQ(french.context, second.key.context);
    EXPECT_EQ(english.views[0].rows[0].value, std::string(16000, 'a'));
    EXPECT_EQ(french.views[0].rows[0].value, "Zone française");
    auto applied = first;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    EXPECT_EQ(transport.connections[0].subscriptions.rows[0].phase, ViewInterestPhase::live);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].phase, ViewInterestPhase::installing);
    auto close = first;
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[1], 0, "Inspection complete", false));
    clients[1] = k_HSteamNetConnection_Invalid;
    await_peers(1);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    request.request = 3;
    send_interest(0, request);
    const auto pending = interest_reply(0);
    ASSERT_EQ(pending.op, ViewInterestOp::accepted);
    auto begin = announcement(0);
    begin.op = ViewTransferOp::cancel;
    send(0, begin);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    request.request = 4;
    send_interest(0, request);
    const auto live = interest_reply(0);
    ASSERT_EQ(live.op, ViewInterestOp::accepted);
    download(0, live);
    ++world.sessions[transport.connections[0].session_index].generation;
    await_peers(0);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(NativeViewTransport, TwoPeersReceiveDisjointListPagesWithoutImplicitMemberGrants)
{
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, std::span{&root, 1}, error));
    auto* area = nw::kernel::objects().get<nw::Area>(root);
    ASSERT_NE(area, nullptr);
    auto* store = nw::kernel::objects().make<nw::Store>();
    area->stores.push_back(store);
    nw::kernel::objects().components().get_or_create_spatial(store->handle())->area = root.id;
    std::array<nw::ObjectHandle, 3> members;
    for (size_t i = 0; i < members.size(); ++i) {
        auto* item = nw::kernel::objects().make<nw::Item>();
        members[i] = item->handle();
        item->name.add(nw::LanguageID::english, std::string(16000, static_cast<char>('a' + i)));
        item->name.add(nw::LanguageID::french, "Stock français");
        store->inventory().miscellaneous.items.push_back({false, 0, 0, members[i]});
    }
    ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error));
    authenticate(0);
    dependencies(0);
    authenticate(1);
    dependencies(1);
    grant(0, read_list_views | read_inspection_views);
    grant(1, read_list_views);
    auto request = interest(1, ViewKind::lists);
    request.source_sequence = authority.sequence;
    request.lists = {{.owner = store->handle(), .count = 2}};
    send_interest(0, request);
    request.lists[0].first = 2;
    request.lists[0].language = nw::LanguageID::french;
    send_interest(1, request);
    const auto first = interest_reply(0);
    const auto second = interest_reply(1);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    const auto count = nw::kernel::objects().object_count();
    const auto one = download(0, first);
    const auto two = download(1, second);
    ASSERT_TRUE(std::holds_alternative<ListViewSnapshot>(one));
    ASSERT_TRUE(std::holds_alternative<ListViewSnapshot>(two));
    const auto& a = std::get<ListViewSnapshot>(one);
    const auto& b = std::get<ListViewSnapshot>(two);
    ASSERT_EQ(a.pages[0].rows.size(), 2u);
    ASSERT_EQ(b.pages[0].rows.size(), 1u);
    EXPECT_EQ(a.pages[0].total, 3u);
    EXPECT_EQ(b.pages[0].selection, request.lists[0]);
    EXPECT_EQ(a.pages[0].rows[0].member, members[0]);
    EXPECT_EQ(b.pages[0].rows[0].member, members[2]);
    EXPECT_EQ(b.pages[0].rows[0].cells[1], "Stock français");
    nw::toolset::ObjectListPresentation presentation;
    ASSERT_TRUE(nw::toolset::build_object_list_presentations(b.pages, std::span{&presentation, 1}, error)) << error;
    EXPECT_EQ(presentation.items[0].key, std::to_string(members[2].to_ull()));
    EXPECT_EQ(nw::kernel::objects().object_count(), count);
    auto applied = first;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].phase, ViewInterestPhase::installing);
    auto inspection = interest(2, ViewKind::inspections);
    inspection.inspections = {{members[0]}};
    send_interest(0, inspection);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    auto close = first;
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    request.request = 3;
    --request.source_sequence;
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::stale);
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[1], 0, "List complete", false));
    clients[1] = k_HSteamNetConnection_Invalid;
    await_peers(1);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    request.request = 4;
    request.source_sequence = authority.sequence;
    send_interest(0, request);
    ASSERT_EQ(interest_reply(0).op, ViewInterestOp::accepted);
    auto begin = announcement(0);
    begin.op = ViewTransferOp::cancel;
    send(0, begin);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(CatalogViewTransport, TwoPeersInspectOneHostModuleWithoutOpeningAreas)
{
    auto* module = nw::kernel::objects().make<nw::Module>();
    const auto handle = module->handle();
    module->name.add(nw::LanguageID::english, "Host module");
    module->name.add(nw::LanguageID::french, "Module français");
    module->areas = nw::Vector<nw::Resref>{nw::Resref{"not_loaded"}};
    module->start_year = 1372;
    module->entry_position = module->entry_orientation = glm::vec3{0};
    auto cleanup = scope_exit([&] {
        close_transport(transport);
        EXPECT_TRUE(unregister_view_module(areas.authority, error)) << error;
        nw::kernel::objects().destroy(handle);
    });
    ASSERT_TRUE(register_view_module(areas.authority, handle, error)) << error;
    std::array<ViewInterestMessage, 2> accepted;
    size_t wire_bytes = 0;
    for (size_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        catalog_request(peer, BrowserMessageKind::module_open);
        auto failed = Json::parse(receive(peer));
        EXPECT_EQ(failed["kind"], "browse_module_failed");
        EXPECT_EQ(failed["status"], static_cast<int>(ViewInterestStatus::denied));
        catalog_request(peer, BrowserMessageKind::view_capabilities_request);
        EXPECT_EQ(Json::parse(receive(peer))["capabilities"], expected_area_capabilities | read_module_views);
        catalog_request(peer, BrowserMessageKind::module_open, 2, 0, 99);
        EXPECT_EQ(Json::parse(receive(peer))["status"], static_cast<int>(ViewInterestStatus::stale));
        BrowserMessage request;
        request.kind = BrowserMessageKind::module_open;
        request.world = world.incarnation;
        request.generation = catalog.generation;
        request.request = 3;
        request.language = static_cast<uint32_t>(peer == 0 ? nw::LanguageID::english : nw::LanguageID::french);
        std::string wire;
        ASSERT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&wire, 1}));
        send(peer, wire);
        accepted[peer] = interest_reply(peer);
        ASSERT_EQ(accepted[peer].op, ViewInterestOp::accepted);
        EXPECT_EQ(accepted[peer].module, handle);
        EXPECT_EQ(accepted[peer].area, nw::ObjectHandle{});
        auto snapshot = download(peer, accepted[peer]);
        ASSERT_TRUE(std::holds_alternative<ModuleViewSnapshot>(snapshot));
        const auto& view = std::get<ModuleViewSnapshot>(snapshot);
        EXPECT_EQ(view.name, peer == 0 ? "Host module" : "Module français");
        EXPECT_FALSE(view.view.rows.empty());
        EXPECT_EQ(view.view.selection.language, static_cast<nw::LanguageID>(request.language));
        ASSERT_TRUE(encode_module_views(std::span{&view, 1}, std::span{&wire, 1}, error)) << error;
        wire_bytes += wire.size();
        auto applied = accepted[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        EXPECT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
        EXPECT_TRUE(transport.connections[peer].subscriptions.grant.areas.empty());
    }
    EXPECT_EQ(areas.authority.module.pins, 2u);
    EXPECT_EQ(nw::kernel::objects().object_count(), before + 1);
    EXPECT_TRUE(module->areas.is<nw::Vector<nw::Resref>>());
    EXPECT_TRUE(std::ranges::all_of(areas.authority.roots, [](const auto& row) { return row.source.document == 0; }));
    RecordProperty("two_module_snapshot_bytes", static_cast<int>(wire_bytes));

    // Adding and closing an area must preserve the independent module grant/pin.
    catalog_request(0, BrowserMessageKind::area_open, 4);
    auto area = interest_reply(0);
    ASSERT_EQ(area.op, ViewInterestOp::accepted);
    auto cancel = announcement(0);
    cancel.op = ViewTransferOp::cancel;
    send(0, cancel);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(transport.connections[0].subscriptions.grant.module, handle);
    EXPECT_EQ(areas.authority.module.pins, 2u);
    EXPECT_EQ(nw::kernel::objects().object_count(), before + 1);

    accepted[0].op = ViewInterestOp::close;
    send_interest(0, accepted[0]);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(areas.authority.module.pins, 1u);
    catalog_request(0, BrowserMessageKind::module_open, 5);
    ASSERT_EQ(interest_reply(0).op, ViewInterestOp::accepted);
    cancel = announcement(0);
    cancel.op = ViewTransferOp::cancel;
    send(0, cancel);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(areas.authority.module.pins, 1u);
    transport.sockets->CloseConnection(clients[1], 0, "Module client left", false);
    clients[1] = 0;
    await_peers(1);
    EXPECT_EQ(areas.authority.module.pins, 0u);
    EXPECT_NE(nw::kernel::objects().get<nw::Module>(handle), nullptr);
}

TEST_F(CatalogViewTransport, ModuleOpenRequiresDependenciesAndAdvertisedRoot)
{
    authenticate(0);
    catalog_request(0, BrowserMessageKind::module_open);
    await_peers(0);
    authenticate(1);
    dependencies(1);
    discover(1); // No host Module registered in this fixture.
    catalog_request(1, BrowserMessageKind::module_open);
    const auto failed = Json::parse(receive(1));
    EXPECT_EQ(failed["kind"], "browse_module_failed");
    EXPECT_EQ(failed["status"], static_cast<int>(ViewInterestStatus::unavailable));
    EXPECT_EQ(nw::kernel::objects().object_count(), before);
}

TEST_F(CatalogViewTransport, BrowserModuleConsumersInstallIndependentlyAndDoNotFollowAreaLifetime)
{
    using namespace nw::toolset;
    auto* module = nw::kernel::objects().make<nw::Module>();
    const auto handle = module->handle();
    module->name.add(nw::LanguageID::english, "Host module");
    module->name.add(nw::LanguageID::french, "Module français");
    module->areas = nw::Vector<nw::Resref>{nw::Resref{"not_loaded"}};
    module->locals.set_int("dup", 7);
    module->locals.set_float("dup", 1.5f);
    module->locals.set_string("dup", "1.5");
    for (int i = 0; i < 16; ++i) {
        module->locals.set_string("payload" + std::to_string(100 + i), std::string(8192, 'x'));
    }
    module->start_year = 1372;
    module->entry_position = module->entry_orientation = glm::vec3{0};
    const auto root = std::filesystem::temp_directory_path() / ("rollnw-module-consumers-" + detail::workspace_random_token());
    std::filesystem::create_directories(root);
    const auto ifo = root / "module.ifo.json";
    std::ofstream{ifo} << "{}";
    catalog.sources[0] = {ifo, std::filesystem::last_write_time(ifo)};
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    std::array<BrowserModulePresentation, 2> presentations;
    std::array<ObjectVariablePagePresentation, 2> variable_presentations;
    auto cleanup = scope_exit([&] {
        for (size_t i = 0; i < sessions.size(); ++i) {
            variable_presentations[i] = {};
            presentations[i] = {};
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
        }
        close_transport(transport);
        EXPECT_TRUE(release_catalog_views(areas, error)) << error;
        EXPECT_TRUE(unregister_view_module(areas.authority, error)) << error;
        nw::kernel::objects().destroy(handle);
        std::filesystem::remove_all(root);
    });
    ASSERT_TRUE(register_view_module(areas.authority, handle, error)) << error;
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(start_browser_session(sessions[i], root / std::to_string(i), error));
        ASSERT_TRUE(connect_browser(connections[i], sessions[i], transport.port, owner, error));
    }
    const auto wait_for = [&](auto done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            for (size_t i = 0; i < sessions.size(); ++i) {
                if (!connections[i].sockets) { continue; }
                if (!pump_browser_connection(connections[i], sessions[i])) {
                    ADD_FAILURE() << sessions[i].diagnostic;
                    return false;
                }
                if (sessions[i].phase == BrowserPhase::finalize) { sessions[i].phase = BrowserPhase::ready; }
            }
            if (done()) { return true; }
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    };
    ASSERT_TRUE(wait_for([&] { return sessions[0].phase == BrowserPhase::ready && sessions[1].phase == BrowserPhase::ready; }));
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(enable_browser_views(sessions[i], connections[i].views, detail::network_time_ms(), error));
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.discovered && connections[1].views.discovered; }));
    EXPECT_EQ(areas.authority.module.pins, 0u);
    const std::array complete{sessions[0].complete, sessions[1].complete};
    std::array<uint64_t, 2> requests{};
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(open_browser_module(sessions[i], connections[i].views,
            i ? nw::LanguageID::french : nw::LanguageID::english, detail::network_time_ms(), requests[i], error))
            << error;
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[6].phase == BrowserViewPhase::ready && connections[1].views.rows[6].phase == BrowserViewPhase::ready; }));
    EXPECT_EQ(areas.authority.module.pins, 2u);
    EXPECT_EQ(nw::kernel::objects().object_count(), before + 1);
    for (size_t i = 0; i < sessions.size(); ++i) {
        EXPECT_EQ(sessions[i].complete, complete[i]);
        EXPECT_FALSE(std::filesystem::exists(sessions[i].resources_path / "selected.caf.json"));
        ASSERT_TRUE(build_browser_module_presentations(sessions[i], connections[i].views, std::span{&requests[i], 1}, std::span{&presentations[i], 1}, error));
        EXPECT_EQ(presentations[i].name, i ? "Module français" : "Host module");
        EXPECT_EQ(presentations[i].details.object, handle);
        EXPECT_TRUE(presentations[i].summary.haks.empty());
        EXPECT_TRUE(std::ranges::all_of(presentations[i].details.rows, [](const auto& row) { return row.editor == ObjectDetailsEditorKind::read_only; }));
    }
    ASSERT_TRUE(install_browser_module_presentation(sessions[0], connections[0].views, requests[0], presentations[0], detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[6].phase == BrowserViewPhase::live; }));
    EXPECT_EQ(connections[1].views.rows[6].phase, BrowserViewPhase::ready);
    ASSERT_TRUE(install_browser_module_presentation(sessions[1], connections[1].views, requests[1], presentations[1], detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[1].views.rows[6].phase == BrowserViewPhase::live; }));
    std::array<uint64_t, 2> variable_requests{};
    for (size_t i = 0; i < sessions.size(); ++i) {
        const nw::ScalarVariableSelection selection{handle, static_cast<uint32_t>(i), i ? 128u : 1u};
        ASSERT_TRUE(open_browser_variables(sessions[i], connections[i].views, requests[i], {&selection, 1},
            detail::network_time_ms(), variable_requests[i], error))
            << error;
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[8].phase == BrowserViewPhase::ready && connections[1].views.rows[8].phase == BrowserViewPhase::ready; }));
    EXPECT_EQ(areas.authority.module.pins, 4u);
    EXPECT_EQ(nw::kernel::objects().object_count(), before + 1);
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(build_browser_variable_presentations(connections[i].views, variable_requests[i], {&variable_presentations[i], 1}, error)) << error;
        const auto& value = variable_presentations[i];
        EXPECT_TRUE(value.snapshot.read_only);
        EXPECT_EQ(value.selection.owner, handle);
        EXPECT_EQ(value.total, 19u);
        ASSERT_EQ(value.snapshot.rows.size(), i ? 18u : 1u);
        EXPECT_EQ(value.snapshot.rows[0].variable.type, i ? ObjectVariableType::floating : ObjectVariableType::integer);
        EXPECT_TRUE(has_object_variable_warning(value.snapshot.rows[0].warnings, ObjectVariableWarning::duplicate_name));
        EXPECT_EQ(sessions[i].complete, complete[i]);
        EXPECT_FALSE(std::filesystem::exists(sessions[i].resources_path / "selected.caf.json"));
    }
    EXPECT_EQ(variable_presentations[0].snapshot.rows[0].variable.integer, 7);
    EXPECT_EQ(variable_presentations[1].snapshot.rows[0].variable.floating, 1.5f);
    for (size_t i = 0; i < sessions.size(); ++i) {
        ASSERT_TRUE(install_browser_views(connections[i].views, {&variable_requests[i], 1}, detail::network_time_ms(), error));
        ASSERT_TRUE(wait_for([&] { return connections[i].views.rows[8].phase == BrowserViewPhase::live; }));
        if (!i) { EXPECT_EQ(connections[1].views.rows[8].phase, BrowserViewPhase::ready); }
    }
    uint64_t area = 0;
    ASSERT_TRUE(open_browser_area(sessions[0], connections[0].views, 2, false, detail::network_time_ms(), area, error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[0].phase == BrowserViewPhase::ready; }));
    ASSERT_TRUE(close_browser_views(connections[0].views, std::span{&area, 1}, detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[0].phase == BrowserViewPhase::empty; }));
    EXPECT_FALSE(reconcile_browser_module_presentation(sessions[0], connections[0].views, presentations[0]));
    EXPECT_EQ(areas.authority.module.pins, 4u);
    EXPECT_EQ(nw::kernel::objects().object_count(), before + 1);
    variable_presentations[0] = {};
    ASSERT_TRUE(close_browser_module_presentation(connections[0].views, presentations[0], detail::network_time_ms(), error));
    EXPECT_EQ(presentations[0].request, 0u);
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[6].phase == BrowserViewPhase::empty && connections[0].views.rows[8].phase == BrowserViewPhase::empty; }));
    EXPECT_EQ(areas.authority.module.pins, 2u);
    // Cancel before acceptance; the eventual identity must still be closed.
    ASSERT_TRUE(open_browser_module(sessions[0], connections[0].views, nw::LanguageID::english, detail::network_time_ms(), requests[0], error));
    ASSERT_TRUE(close_browser_module_presentation(connections[0].views, presentations[0], detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[6].phase == BrowserViewPhase::empty && connections[0].views.rows[8].phase == BrowserViewPhase::empty; }));
    EXPECT_EQ(areas.authority.module.pins, 2u);
    variable_presentations[1] = {};
    close_browser_connection(connections[1]);
    EXPECT_TRUE(reconcile_browser_module_presentation(sessions[1], connections[1].views, presentations[1]));
    ASSERT_TRUE(wait_for([&] { return transport.connections.size() == 1; }));
    EXPECT_EQ(areas.authority.module.pins, 0u);
    close_browser_connection(connections[0]);
    close_browser_session(sessions[0]);
    ASSERT_TRUE(wait_for([&] { return transport.connections.empty(); }));
    ASSERT_TRUE(start_browser_session(sessions[0], root / "reconnect", error));
    ASSERT_TRUE(connect_browser(connections[0], sessions[0], transport.port, owner, error));
    ASSERT_TRUE(wait_for([&] { return sessions[0].phase == BrowserPhase::ready; }));
    EXPECT_EQ(connections[0].views.world, 0u);
    EXPECT_EQ(areas.authority.module.pins, 0u);
    EXPECT_EQ(nw::kernel::objects().object_count(), before + 1);
}

TEST_F(NativeViewTransport, TwoClientsReadIndependentVariablePagesWithScopedGrantsAndReceiptBarriers)
{
    auto* locals = nw::kernel::objects().components().get_or_create_locals(root);
    locals->set_int("first", 7);
    for (int i = 0; i < 32; ++i) {
        locals->set_string("payload" + std::to_string(100 + i), std::string(4096, 'x'));
    }
    for (size_t i = 0; i < clients.size(); ++i) {
        authenticate(i);
        dependencies(i);
    }
    auto request = interest(1, ViewKind::variables);
    request.source_sequence = authority.sequence;
    request.variables = {{root, 0, 1}};
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    grant(0, read_variable_views);
    grant(1, read_variable_views);
    request.request = 2;
    send_interest(0, request);
    request.variables[0].first = 1;
    request.variables[0].count = 128;
    send_interest(1, request);
    const auto first = interest_reply(0);
    const auto second = interest_reply(1);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    const auto count = nw::kernel::objects().object_count();
    const auto one = download(0, first);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].phase, ViewInterestPhase::receiving);
    const auto two = download(1, second);
    ASSERT_TRUE(std::holds_alternative<VariableViewSnapshot>(one));
    ASSERT_TRUE(std::holds_alternative<VariableViewSnapshot>(two));
    const auto& small = std::get<VariableViewSnapshot>(one);
    const auto& large = std::get<VariableViewSnapshot>(two);
    ASSERT_EQ(small.pages[0].rows.size(), 1u);
    ASSERT_EQ(large.pages[0].rows.size(), 32u);
    EXPECT_EQ(small.pages[0].total, 33u);
    EXPECT_EQ(small.pages[0].rows[0].value.integer, 7);
    EXPECT_EQ(large.pages[0].rows[31].value.string, std::string(4096, 'x'));
    EXPECT_EQ(large.pages[0].selection, request.variables[0]);
    EXPECT_EQ(nw::kernel::objects().object_count(), count);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    auto applied = first;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].phase, ViewInterestPhase::installing);
    request.request = 3;
    --request.source_sequence;
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::stale);
    auto close = second;
    close.op = ViewInterestOp::close;
    send_interest(1, close);
    EXPECT_EQ(interest_reply(1).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    request.request = 4;
    request.source_sequence = authority.sequence;
    send_interest(1, request);
    ASSERT_EQ(interest_reply(1).op, ViewInterestOp::accepted);
    auto begin = announcement(1);
    begin.op = ViewTransferOp::cancel;
    send(1, begin);
    EXPECT_EQ(interest_reply(1).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[0], 0, "Variables complete", false));
    clients[0] = k_HSteamNetConnection_Invalid;
    await_peers(1);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(NativeViewTransport, TwoClientsReceiveIndependentValuePagesWithoutReferencedObjects)
{
    using namespace nw;
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error));
    auto& objects = kernel::objects();
    auto* area = objects.get<Area>(root);
    auto* encounter = objects.load_file<Encounter>("test_data/user/development/boundelementallo.ute");
    auto* sound = objects.load_file<Sound>("test_data/user/development/blue_bell.uts");
    ASSERT_NE(encounter, nullptr);
    ASSERT_NE(sound, nullptr);
    area->encounters.push_back(encounter);
    area->sounds.push_back(sound);
    Json encounters, sounds;
    ASSERT_TRUE(serialize(encounter, encounters, SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(sound, sounds, SerializationProfile::blueprint));
    encounters["nwn1.propsets.EncounterState"]["creatures"] = std::vector<Json>(130,
        {{"appearance", 23}, {"cr", 1.5}, {"resref", "zz_missing_spawn"}, {"single_spawn", 1}});
    sounds["nwn1.propsets.SoundState"]["sounds"] = std::vector<std::string>(130, "zz_missing_audio");
    ASSERT_TRUE(deserialize(encounter, encounters, SerializationProfile::blueprint));
    ASSERT_TRUE(deserialize(sound, sounds, SerializationProfile::blueprint));
    for (auto handle : {encounter->handle(), sound->handle()}) {
        objects.components().get_or_create_spatial(handle)->area = root.id;
    }
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error));
    for (size_t i = 0; i < 2; ++i) {
        authenticate(i);
        dependencies(i);
    }
    auto request = interest(1, ViewKind::lists);
    request.source_sequence = authority.sequence;
    request.lists = {{encounter->handle(), ObjectListSurface::encounter_spawns, LanguageID::english, 0, 2},
        {sound->handle(), ObjectListSurface::sound_resources, LanguageID::english, 0, 2}};
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    grant(0, read_list_views);
    grant(1, read_list_views);
    ++request.request;
    const auto count = objects.object_count();
    send_interest(0, request);
    for (auto& selection : request.lists) {
        selection.first = 128;
    }
    send_interest(1, request);
    const auto first = interest_reply(0);
    const auto second = interest_reply(1);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    const auto one = download(0, first);
    const auto two = download(1, second);
    const auto& a = std::get<ListViewSnapshot>(one);
    const auto& b = std::get<ListViewSnapshot>(two);
    std::array<toolset::ObjectListPresentation, 2> output;
    ASSERT_TRUE(toolset::build_object_list_presentations(b.pages, output, error)) << error;
    for (size_t i = 0; i < 2; ++i) {
        EXPECT_EQ(a.pages[i].total, 130u);
        EXPECT_EQ(b.pages[i].total, 130u);
        ASSERT_EQ(b.pages[i].rows.size(), 2u);
        EXPECT_EQ(a.pages[i].selection.first, 0u);
        EXPECT_EQ(b.pages[i].selection.first, 128u);
        EXPECT_EQ(b.pages[i].rows[0], b.pages[i].rows[1]);
        EXPECT_EQ(b.pages[i].rows[0].member, ObjectHandle{});
        EXPECT_EQ(output[i].items[0].key, "128");
        EXPECT_EQ(output[i].items[1].key, "129");
    }
    EXPECT_EQ(output[0].items[0].cells[0], "zz_missing_spawn");
    EXPECT_EQ(output[1].items[0].cells[0], "zz_missing_audio");
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    EXPECT_EQ(transport.connections[0].subscriptions.rows[0].observed.size(), 2u);
    auto applied = first;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].phase, ViewInterestPhase::installing);
    ++request.request;
    --request.source_sequence;
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::stale);
    auto* foreign = objects.make<Sound>();
    auto cleanup = scope_exit([&] { objects.destroy(foreign->handle()); });
    ++request.request;
    request.source_sequence = authority.sequence;
    request.lists = {{foreign->handle(), ObjectListSurface::sound_resources}};
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    auto close = first;
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[1], 0, "Value lists complete", false));
    clients[1] = k_HSteamNetConnection_Invalid;
    await_peers(1);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(NativeViewTransport, TwoClientsReceiveOnlySelectedItemPropertiesWithIndependentInstallation)
{
    using namespace nw;
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error));
    auto& objects = kernel::objects();
    auto* area = objects.get<Area>(root);
    auto* item = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(item, nullptr);
    area->items.push_back(item);
    objects.components().get_or_create_spatial(item->handle())->area = root.id;
    const std::vector<ItemProperty> properties(130, {.type = 31, .tag = std::string(4096, 'x')});
    ASSERT_TRUE(objects.components().set_item_properties(item->handle(), properties));
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    for (size_t i = 0; i < 2; ++i) {
        authenticate(i);
        dependencies(i);
    }
    auto request = interest(1, ViewKind::lists);
    request.source_sequence = authority.sequence;
    request.lists = {{item->handle(), ObjectListSurface::item_properties, LanguageID::english, 0, 2}};
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    grant(0, read_list_views);
    grant(1, read_list_views);
    ++request.request;
    const auto count = objects.object_count();
    send_interest(0, request);
    request.lists[0].first = 128;
    send_interest(1, request);
    const auto first = interest_reply(0);
    const auto second = interest_reply(1);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    const auto one = download(0, first);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].phase, ViewInterestPhase::receiving);
    const auto two = download(1, second);
    const auto& a = std::get<ListViewSnapshot>(one);
    const auto& b = std::get<ListViewSnapshot>(two);
    EXPECT_EQ(a.pages[0].selection.first, 0u);
    EXPECT_EQ(b.pages[0].selection.first, 128u);
    EXPECT_EQ(b.pages[0].total, 130u);
    ASSERT_EQ(a.pages[0].rows.size(), 2u);
    ASSERT_EQ(b.pages[0].rows.size(), 2u);
    EXPECT_EQ(a.pages[0].rows, b.pages[0].rows);
    EXPECT_EQ(b.pages[0].rows[0].enabled_mask, 1);
    EXPECT_EQ(b.pages[0].rows[0].cells, (std::array<std::string, 4>{"Unknown item property (31)", "-", "-", "-"}));
    toolset::ObjectListPresentation output;
    ASSERT_TRUE(toolset::build_object_list_presentations(b.pages, {&output, 1}, error)) << error;
    EXPECT_EQ(output.items[0].key, "128");
    EXPECT_EQ(output.items[1].key, "129");
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    EXPECT_EQ(transport.connections[0].subscriptions.rows[0].observed, (std::vector{item->handle()}));
    auto applied = first;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    EXPECT_EQ(transport.connections[1].subscriptions.rows[0].phase, ViewInterestPhase::installing);
    ++request.request;
    --request.source_sequence;
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::stale);
    auto* foreign = objects.make<Item>();
    auto cleanup = scope_exit([&] { objects.destroy(foreign->handle()); });
    ++request.request;
    request.source_sequence = authority.sequence;
    request.lists = {{foreign->handle(), ObjectListSurface::item_properties}};
    send_interest(0, request);
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    auto close = first;
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[1], 0, "Item properties complete", false));
    clients[1] = k_HSteamNetConnection_Invalid;
    await_peers(1);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(NativeViewTransport, PropsetInterestsNegotiateServerSchemaAndEnforceIndependentFieldGrants)
{
    using namespace nw::server;
    ASSERT_TRUE(propset_admission_test::configure(authority, error)) << error;
    ASSERT_TRUE(propset_admission_test::populate(root, 16384));
    std::array<PropsetReplica, 2> mirrors;
    std::array<ViewInterestMessage, 2> parents;
    for (uint32_t i = 0; i < 2; ++i) {
        authenticate(i);
        dependencies(i);
        ViewReadGrant metadata;
        metadata.capabilities = read_propset_views;
        metadata.propset_generation = 1;
        ASSERT_TRUE(grant_transport_views(transport, std::span{&i, 1}, std::span{&metadata, 1}, error)) << error;
        send_interest(i, propset_admission_test::manifest(world.incarnation));
        parents[i] = interest_reply(i);
        ASSERT_EQ(parents[i].op, ViewInterestOp::accepted);
        auto installed = parents[i];
        installed.op = ViewInterestOp::applied;
        const auto received = download(i, parents[i]);
        ASSERT_TRUE(install_propset_manifests(std::span{&parents[i].key, 1}, std::span{&received, 1}, std::span{&mirrors[i], 1}, error)) << error;
        send_interest(i, installed);
        ASSERT_EQ(interest_reply(i).op, ViewInterestOp::applied);
        EXPECT_EQ(authority.roots[0].pins, 0);
        auto fields = propset_admission_test::grant(authority, root);
        if (i == 1) { fields.propset_fields.resize(1); }
        ASSERT_TRUE(grant_transport_views(transport, std::span{&i, 1}, std::span{&fields, 1}, error)) << error;
    }
    auto large = propset_admission_test::baseline(parents[0], root);
    large.propset_fields.clear();
    for (uint32_t i = 0; i < 128; ++i) {
        large.propset_fields.push_back({{root, 1, 2}, i * 128, 128});
    }
    send_interest(0, large);
    auto large_accepted = interest_reply(0);
    ASSERT_EQ(large_accepted.op, ViewInterestOp::accepted);
    const auto paused = announcement(0);
    auto small = propset_admission_test::baseline(parents[1], root);
    send_interest(1, small); // The second field is not granted to this peer.
    EXPECT_EQ(interest_reply(1).status, ViewInterestStatus::denied);
    ++small.request;
    small.propset_fields.resize(1);
    send_interest(1, small);
    const auto small_accepted = interest_reply(1);
    ASSERT_EQ(small_accepted.op, ViewInterestOp::accepted);
    const auto small_received = download(1, small_accepted);
    const PropsetCaptureRequest small_selection{world.incarnation, 1, authority.sequence, small.propset_fields};
    PropsetBaseline values;
    EXPECT_FALSE(read_propset_replicas(std::span{&mirrors[1], 1}, std::span{&small_selection, 1}, std::span{&values, 1}, error));
    ASSERT_TRUE(install_propset_replicas(std::span{&small_accepted.key, 1}, std::span{&small_selection, 1}, std::span{&small_received, 1}, std::span{&mirrors[1], 1}, error)) << error;
    auto applied = small_accepted;
    applied.op = ViewInterestOp::applied;
    send_interest(1, applied);
    EXPECT_EQ(interest_reply(1).op, ViewInterestOp::applied);
    ASSERT_TRUE(read_propset_replicas(std::span{&mirrors[1], 1}, std::span{&small_selection, 1}, std::span{&values, 1}, error)) << error;
    EXPECT_EQ(values.integers, (std::vector<int32_t>{17}));
    EXPECT_EQ(authority.roots[0].pins, 2);
    auto close = parents[0];
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    send(0, ViewTransferMessage{ViewTransferOp::request, large_accepted.key, paused.total});
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    const auto resync = interest_reply(0);
    EXPECT_EQ(resync.op, ViewInterestOp::resync);
    EXPECT_EQ(resync.key, large_accepted.key);
    EXPECT_TRUE(transport.connections[0].view_send.bytes.empty());
    EXPECT_EQ(authority.roots[0].pins, 1);
    for (int i = 0; i < 8; ++i) {
        pump();
    }
    EXPECT_TRUE(poll(0).empty()); // No child bytes after parent close, even for an already queued pull.
    send_interest(0, propset_admission_test::manifest(world.incarnation, 3));
    parents[0] = interest_reply(0);
    ASSERT_EQ(parents[0].op, ViewInterestOp::accepted);
    const auto manifest = download(0, parents[0]);
    ASSERT_TRUE(install_propset_manifests(std::span{&parents[0].key, 1}, std::span{&manifest, 1}, std::span{&mirrors[0], 1}, error)) << error;
    applied = parents[0];
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    large.request = 4;
    large.manifest_subscription = parents[0].key.context.subscription;
    send_interest(0, large);
    large_accepted = interest_reply(0);
    ASSERT_EQ(large_accepted.op, ViewInterestOp::accepted);
    const auto large_received = download(0, large_accepted);
    EXPECT_EQ(downloaded_frames, 3);
    RecordProperty("baseline_frames", std::to_string(downloaded_frames));
    RecordProperty("baseline_compressed_bytes", std::to_string(downloaded_bytes));
    const PropsetCaptureRequest large_selection{world.incarnation, 1, authority.sequence, large.propset_fields};
    ASSERT_TRUE(install_propset_replicas(std::span{&large_accepted.key, 1}, std::span{&large_selection, 1}, std::span{&large_received, 1}, std::span{&mirrors[0], 1}, error)) << error;
    ASSERT_TRUE(read_propset_replicas(std::span{&mirrors[0], 1}, std::span{&large_selection, 1}, std::span{&values, 1}, error)) << error;
    ASSERT_EQ(values.integers.size(), 16384);
    EXPECT_EQ(values.integers.back(), 16383);
    applied = large_accepted;
    applied.op = ViewInterestOp::applied;
    send_interest(0, applied);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::applied);
    ++world.sessions[transport.connections[0].session_index].generation;
    pump();
    EXPECT_EQ(authority.roots[0].pins, 1);
    reset_propset_replicas(std::span{&mirrors[0], 1});
    ASSERT_TRUE(read_propset_replicas(std::span{&mirrors[1], 1}, std::span{&small_selection, 1}, std::span{&values, 1}, error)) << error;
    EXPECT_EQ(values.integers, (std::vector<int32_t>{17}));
}

TEST_F(NativeViewTransport, StandaloneSheetUsesNamedInformationAndIndependentReaders)
{
    using namespace nw;
    auto* creature = kernel::objects().load<Creature>("drorry");
    ASSERT_NE(creature, nullptr);
    const auto object = creature->handle();
    auto cleanup = scope_exit([&] {
        close_transport(transport);
        kernel::objects().destroy(object);
    });
    const ViewRootSource source{object, 2, 1};
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    std::vector<smalls::PropsetViewDefinition> declarations;
    ASSERT_TRUE(kernel::runtime().profile_replication_views(declarations, error)) << error;
    ASSERT_TRUE(register_view_information(authority, 1, declarations, error)) << error;
    ViewReadGrant granted;
    granted.capabilities = read_propset_views | read_information_views;
    granted.propset_generation = 1;
    granted.presentation_clients = 2;
    granted.objects = {object};
    std::array<ViewInterestMessage, 2> sheets;
    std::array<NamedInspection, 2> received;
    for (uint32_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        ASSERT_TRUE(grant_transport_views(transport, {&peer, 1}, {&granted, 1}, error)) << error;
        ViewInterestMessage request{ViewInterestOp::open, {ViewKind::propset_manifest, {world.incarnation, 0, 0}}, 1};
        send_interest(peer, request);
        auto manifest = interest_reply(peer);
        ASSERT_EQ(manifest.op, ViewInterestOp::accepted);
        const auto schema = download(peer, manifest);
        ASSERT_TRUE(std::holds_alternative<PropsetManifestView>(schema));
        manifest.op = ViewInterestOp::applied;
        send_interest(peer, manifest);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
        request = {ViewInterestOp::open, {ViewKind::inspections, {world.incarnation, 0, 0}}, 2};
        request.object = object;
        request.source_sequence = authority.sequence;
        request.propset_generation = 1;
        request.manifest_subscription = manifest.key.context.subscription;
        request.information = {{object, "creature_sheet", 2, peer ? LanguageID::french : LanguageID::english}};
        send_interest(peer, request);
        sheets[peer] = interest_reply(peer);
        ASSERT_EQ(sheets[peer].op, ViewInterestOp::accepted);
        const auto bytes = download(peer, sheets[peer]);
        ASSERT_TRUE(std::holds_alternative<InspectionViewSnapshot>(bytes));
        const auto& snapshot = std::get<InspectionViewSnapshot>(bytes);
        EXPECT_EQ(snapshot.scope, object);
        EXPECT_TRUE(snapshot.views.empty());
        ASSERT_EQ(snapshot.information.size(), 1u);
        received[peer] = snapshot.information[0];
        EXPECT_EQ(received[peer].selection, request.information[0]);
        EXPECT_FALSE(received[peer].rows.empty());
        auto applied = sheets[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
    }
    const std::array selected{received[0].selection, received[1].selection};
    std::array<NamedInspection, 2> expected;
    ASSERT_TRUE(kernel::runtime().profile_information(selected, expected, error)) << error;
    EXPECT_EQ(received, expected);
    auto closed = sheets[0];
    closed.op = ViewInterestOp::close;
    send_interest(0, closed);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[1].pins, 1u);
    EXPECT_TRUE(kernel::objects().valid(object));
}

TEST_F(NativeViewTransport, NamedViewsDriveTwoClientSelectionsAndKeepToolsetValuesBehindHostGrants)
{
    using namespace nw;
    using namespace nw::server;
    ASSERT_TRUE(propset_admission_test::configure(authority, error)) << error;
    ASSERT_TRUE(register_view_information(authority, 2, propset_admission_test::information(), error)) << error;
    ASSERT_TRUE(propset_admission_test::populate(root));
    const auto object_count = kernel::objects().object_count();
    std::array<PropsetReplica, 2> mirrors;
    std::array<PropsetCaptureRequest, 2> selections;
    std::array<ViewInterestMessage, 2> parents;
    std::array<ViewReadGrant, 2> grants;
    for (uint32_t i = 0; i < 2; ++i) {
        authenticate(i);
        dependencies(i);
        ViewReadGrant metadata;
        metadata.capabilities = read_propset_views;
        metadata.propset_generation = 2;
        ASSERT_TRUE(grant_transport_views(transport, {&i, 1}, {&metadata, 1}, error)) << error;
        send_interest(i, propset_admission_test::manifest(world.incarnation));
        parents[i] = interest_reply(i);
        ASSERT_EQ(parents[i].op, ViewInterestOp::accepted);
        const auto received = download(i, parents[i]);
        ASSERT_TRUE(install_propset_manifests({&parents[i].key, 1}, {&received, 1}, {&mirrors[i], 1}, error)) << error;
        ASSERT_EQ(mirrors[i].manifest().views.size(), 1);
        EXPECT_EQ(mirrors[i].manifest().views[0].name, "status");
        auto installed = parents[i];
        installed.op = ViewInterestOp::applied;
        send_interest(i, installed);
        ASSERT_EQ(interest_reply(i).op, ViewInterestOp::applied);
        const PropsetViewSelection selected{root, 1, i == 0 ? smalls::PropsetClient::game : smalls::PropsetClient::toolset};
        ASSERT_TRUE(select_propset_views(mirrors[i].manifest(), parents[i].key.context.sequence,
            {&selected, 1}, selections[i], error))
            << error;
        grants[i] = propset_admission_test::grant(authority, root);
        if (i == 0) { grants[i].propset_fields.resize(1); }
        ASSERT_TRUE(grant_transport_views(transport, {&i, 1}, {&grants[i], 1}, error)) << error;
    }
    EXPECT_EQ(authority.roots[0].pins, 0); // Discovery contains no object values or native pins.
    ASSERT_EQ(selections[0].fields.size(), 1);
    ASSERT_EQ(selections[1].fields.size(), 2);
    auto forged = propset_admission_test::baseline(parents[0], root, 2);
    forged.propset_fields = selections[1].fields;
    send_interest(0, forged); // Claiming the toolset audience cannot change the host grant.
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    for (uint32_t i = 0; i < 2; ++i) {
        auto request = propset_admission_test::baseline(parents[i], root, 3);
        request.propset_fields = selections[i].fields;
        send_interest(i, request);
        const auto accepted = interest_reply(i);
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        const auto received = download(i, accepted);
        PropsetBaseline values;
        EXPECT_FALSE(read_propset_replicas({&mirrors[i], 1}, {&selections[i], 1}, {&values, 1}, error));
        ASSERT_TRUE(install_propset_replicas({&accepted.key, 1}, {&selections[i], 1}, {&received, 1}, {&mirrors[i], 1}, error)) << error;
        auto applied = accepted;
        applied.op = ViewInterestOp::applied;
        send_interest(i, applied);
        EXPECT_EQ(interest_reply(i).op, ViewInterestOp::applied);
        ASSERT_TRUE(read_propset_replicas({&mirrors[i], 1}, {&selections[i], 1}, {&values, 1}, error)) << error;
        EXPECT_EQ(values.integers, i == 0 ? (std::vector<int32_t>{17}) : (std::vector<int32_t>{17, 0, 1, 2}));
        RecordProperty(i == 0 ? "game_baseline_compressed_bytes" : "toolset_baseline_compressed_bytes", downloaded_bytes);
    }
    EXPECT_EQ(authority.roots[0].pins, 2);
    auto close = parents[0];
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::resync);
    reset_propset_replicas({&mirrors[0], 1});
    EXPECT_TRUE(mirrors[0].manifest().views.empty());
    EXPECT_EQ(authority.roots[0].pins, 1);
    PropsetBaseline other;
    ASSERT_TRUE(read_propset_replicas({&mirrors[1], 1}, {&selections[1], 1}, {&other, 1}, error)) << error;
    EXPECT_EQ(other.integers, (std::vector<int32_t>{17, 0, 1, 2}));
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[0], 0, "Reconnect named views", false));
    clients[0] = k_HSteamNetConnection_Invalid;
    await_peers(1);
    authenticate(0);
    dependencies(0);
    const uint32_t reconnected = 1; // Surviving peer was compacted to index zero.
    ASSERT_TRUE(grant_transport_views(transport, {&reconnected, 1}, {&grants[0], 1}, error)) << error;
    send_interest(0, propset_admission_test::manifest(world.incarnation));
    parents[0] = interest_reply(0);
    ASSERT_EQ(parents[0].op, ViewInterestOp::accepted);
    const auto received = download(0, parents[0]);
    ASSERT_TRUE(install_propset_manifests({&parents[0].key, 1}, {&received, 1}, {&mirrors[0], 1}, error)) << error;
    const PropsetViewSelection selected{root, 1, smalls::PropsetClient::game};
    PropsetCaptureRequest renewed;
    ASSERT_TRUE(select_propset_views(mirrors[0].manifest(), parents[0].key.context.sequence, {&selected, 1}, renewed, error)) << error;
    EXPECT_EQ(renewed, selections[0]);
    EXPECT_FALSE(read_propset_replicas({&mirrors[0], 1}, {&renewed, 1}, {&other, 1}, error));
    EXPECT_EQ(authority.roots[0].pins, 1);
    EXPECT_EQ(kernel::objects().object_count(), object_count);
    ASSERT_TRUE(read_propset_replicas({&mirrors[1], 1}, {&selections[1], 1}, {&other, 1}, error)) << error;
}

TEST_F(CatalogViewTransport, BrowserInformationUsesProfilePolicyAndCleansUpIndependentClients)
{
    using namespace nw;
    using namespace nw::toolset;
    std::vector<smalls::PropsetViewDefinition> declarations;
    ASSERT_TRUE(kernel::runtime().profile_replication_views(declarations, error)) << error;
    ASSERT_TRUE(register_view_information(areas.authority, 1, declarations, error)) << error;
    auto native = Json::parse(std::ifstream{file});
    auto* creature = kernel::objects().load_file<Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    Json actor;
    ASSERT_TRUE(serialize(creature, actor, SerializationProfile::instance));
    kernel::objects().destroy(creature->handle());
    native["creatures"].push_back(actor);
    const auto bytes = native.dump();
    std::ofstream{file} << bytes;
    catalog.resources[1].size = static_cast<uint32_t>(bytes.size());
    catalog.sources[1].modified = std::filesystem::last_write_time(file);
    const auto cache = std::filesystem::temp_directory_path() / ("rollnw-information-" + server::detail::workspace_random_token());
    std::filesystem::create_directories(cache);
    const auto module = cache / "module.ifo.json";
    std::ofstream{module} << "{}";
    catalog.sources[0] = {module, std::filesystem::last_write_time(module)};
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    auto cleanup = scope_exit([&] {
        for (size_t i = 0; i < 2; ++i) {
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
        }
        std::filesystem::remove_all(cache);
    });
    const auto wait_for = [&](auto done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            for (size_t i = 0; i < 2; ++i) {
                if (!connections[i].sockets) { continue; }
                if (!pump_browser_connection(connections[i], sessions[i])) {
                    ADD_FAILURE() << sessions[i].diagnostic;
                    return false;
                }
                if (sessions[i].phase == BrowserPhase::finalize) { sessions[i].phase = BrowserPhase::ready; }
            }
            if (done()) { return true; }
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    };
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(start_browser_session(sessions[i], cache / std::to_string(i), error));
        ASSERT_TRUE(connect_browser(connections[i], sessions[i], transport.port, owner, error));
    }
    ASSERT_TRUE(wait_for([&] { return sessions[0].phase == BrowserPhase::ready && sessions[1].phase == BrowserPhase::ready; }));
    std::array<uint64_t, 2> metadata{}, parents{}, selected{};
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(enable_browser_views(sessions[i], connections[i].views, server::detail::network_time_ms(), error));
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.discovered && connections[1].views.discovered; }));
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(connections[i].views.capabilities & read_propset_views);
        EXPECT_EQ(transport.connections[i].subscriptions.grant.propset_clients, 2);
        EXPECT_EQ(transport.connections[i].subscriptions.grant.presentation_clients, 2);
        EXPECT_TRUE(connections[i].views.capabilities & read_information_views);
        EXPECT_TRUE(transport.connections[i].subscriptions.grant.areas.empty());
        EXPECT_TRUE(transport.connections[i].subscriptions.grant.propset_fields.empty());
        ASSERT_TRUE(open_browser_information(sessions[i], connections[i].views, server::detail::network_time_ms(), metadata[i], error));
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[12].phase == BrowserViewPhase::ready
                                   && connections[1].views.rows[12].phase == BrowserViewPhase::ready; }));
    EXPECT_EQ(kernel::objects().object_count(), before);
    for (size_t i = 0; i < 2; ++i) {
        EXPECT_EQ(browser_information(connections[i].views, metadata[i]), nullptr);
        ASSERT_TRUE(install_browser_views(connections[i].views, {&metadata[i], 1}, server::detail::network_time_ms(), error));
    }
    ASSERT_TRUE(wait_for([&] { return browser_information(connections[0].views, metadata[0])
                                   && browser_information(connections[1].views, metadata[1]); }));
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(open_browser_area(sessions[i], connections[i].views, 2, false, server::detail::network_time_ms(), parents[i], error));
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[0].phase == BrowserViewPhase::ready
                                   && connections[1].views.rows[0].phase == BrowserViewPhase::ready; }));
    const auto native_count = kernel::objects().object_count();
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(install_browser_views(connections[i].views, {&parents[i], 1}, server::detail::network_time_ms(), error));
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[0].phase == BrowserViewPhase::live
                                   && connections[1].views.rows[0].phase == BrowserViewPhase::live; }));
    for (size_t i = 0; i < 2; ++i) {
        const auto& area = std::get<AreaViewSnapshot>(connections[i].views.rows[0].snapshot).view;
        ASSERT_EQ(area.objects.size(), 1);
        const auto* manifest = browser_information(connections[i].views, metadata[i]);
        ASSERT_NE(manifest, nullptr);
        ASSERT_EQ(manifest->views.size(), 6);
        EXPECT_NE(std::ranges::find(manifest->views, "inventory_item", &PropsetInformationView::name), manifest->views.end());
        const PropsetViewSelection selection{area.objects[0].object, 2, i == 0 ? smalls::PropsetClient::game : smalls::PropsetClient::toolset};
        ASSERT_TRUE(open_browser_propsets(sessions[i], connections[i].views, parents[i], metadata[i], {&selection, 1},
            server::detail::network_time_ms(), selected[i], error))
            << error;
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[13].phase == BrowserViewPhase::ready
                                   && connections[1].views.rows[13].phase == BrowserViewPhase::ready; }));
    std::array<PropsetBaseline, 2> values;
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(build_browser_propset_values(connections[i].views, selected[i], values[i], error)) << error;
        EXPECT_EQ(values[i].fields.size(), i == 0 ? 2 : 4);
        EXPECT_TRUE(transport.connections[i].subscriptions.grant.propset_fields.empty());
        EXPECT_FALSE(sessions[i].complete[1]);
        EXPECT_FALSE(std::filesystem::exists(sessions[i].resources_path / "selected.caf.json"));
    }
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    std::array<uint64_t, 2> presentations{};
    for (size_t i = 0; i < 2; ++i) {
        const auto& area = std::get<AreaViewSnapshot>(connections[i].views.rows[0].snapshot).view;
        const NamedInspectionSelection selection{area.objects[0].object, "creature_progression", 2};
        ASSERT_TRUE(open_browser_presentations(sessions[i], connections[i].views, parents[i], metadata[i], {&selection, 1},
            server::detail::network_time_ms(), presentations[i], error))
            << error;
    }
    ASSERT_TRUE(wait_for([&] {
        return connections[0].views.rows[2].phase == BrowserViewPhase::ready
            && connections[1].views.rows[2].phase == BrowserViewPhase::ready
            && std::ranges::all_of(transport.connections, [](const auto& peer) {
                   const auto named = std::ranges::find_if(peer.subscriptions.rows, [](const auto& row) { return named_information(row.accepted); });
                   return named != peer.subscriptions.rows.end() && named->phase == ViewInterestPhase::installing;
               });
    }));
    std::array<std::vector<NamedInspection>, 2> texts;
    std::array<CreatureClassPresentationSnapshot, 2> ui;
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(build_browser_presentations(connections[i].views, presentations[i], texts[i], error)) << error;
        ASSERT_EQ(texts[i].size(), 1);
        ASSERT_FALSE(texts[i][0].rows.empty());
        ASSERT_TRUE(build_readonly_class_presentations(texts[i], {&ui[i], 1}, error)) << error;
        EXPECT_TRUE(ui[i].read_only);
        EXPECT_EQ(connections[i].views.rows[2].accepted.key.context.sequence, values[i].source_sequence);
        const auto& subscriptions = transport.connections[i].subscriptions.rows;
        const auto named = std::ranges::find_if(subscriptions, [](const auto& row) { return named_information(row.accepted); });
        ASSERT_NE(named, subscriptions.end());
        EXPECT_EQ(named->phase, ViewInterestPhase::installing);
    }
    EXPECT_EQ(texts[0], texts[1]);
    const std::array installing{selected[0], presentations[0]};
    ASSERT_TRUE(install_browser_views(connections[0].views, installing, server::detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[13].phase == BrowserViewPhase::live
                                   && connections[0].views.rows[2].phase == BrowserViewPhase::live; }));
    EXPECT_EQ(connections[1].views.rows[13].phase, BrowserViewPhase::ready);
    ASSERT_TRUE(close_browser_views(connections[1].views, {&metadata[1], 1}, server::detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[1].views.rows[12].phase == BrowserViewPhase::empty
                                   && connections[1].views.rows[13].phase == BrowserViewPhase::empty
                                   && connections[1].views.rows[2].phase == BrowserViewPhase::empty; }));
    EXPECT_EQ(connections[1].views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_TRUE(build_browser_propset_values(connections[0].views, selected[0], values[0], error));
    EXPECT_FALSE(build_browser_propset_values(connections[1].views, selected[1], values[1], error));
    EXPECT_TRUE(build_browser_presentations(connections[0].views, presentations[0], texts[0], error));
    EXPECT_FALSE(build_browser_presentations(connections[1].views, presentations[1], texts[1], error));
    EXPECT_EQ(texts[0], texts[1]);
    close_browser_connection(connections[0]);
    close_browser_session(sessions[0]);
    EXPECT_EQ(connections[0].views.world, 0);
    ASSERT_TRUE(wait_for([&] { return transport.connections.size() == 1; }));
    ASSERT_TRUE(start_browser_session(sessions[0], cache / "0", error));
    ASSERT_TRUE(connect_browser(connections[0], sessions[0], transport.port, owner, error));
    ASSERT_TRUE(wait_for([&] { return sessions[0].phase == BrowserPhase::ready; }));
    ASSERT_TRUE(enable_browser_views(sessions[0], connections[0].views, server::detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.discovered; }));
    ASSERT_TRUE(open_browser_information(sessions[0], connections[0].views, server::detail::network_time_ms(), metadata[0], error));
    ASSERT_TRUE(wait_for([&] { return connections[0].views.rows[12].phase == BrowserViewPhase::ready; }));
    EXPECT_EQ(connections[0].views.rows[0].phase, BrowserViewPhase::empty);
    EXPECT_EQ(connections[0].views.rows[13].phase, BrowserViewPhase::empty);
    EXPECT_EQ(connections[0].views.rows[2].phase, BrowserViewPhase::empty);
    EXPECT_EQ(texts[0], texts[1]);
    EXPECT_EQ(connections[1].views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_EQ(kernel::objects().object_count(), native_count);
}

namespace {
namespace catalogue_fixture = catalogue_admission_test;
class RuleCatalogueTransport : public ViewTransport {
protected:
    CatalogViews areas;
    std::array<RuleCatalogueCache, 2> caches;
    void SetUp() override
    {
        ViewTransport::SetUp();
        if (HasFatalFailure()) { return; }
        areas.authority.world = world.incarnation;
        areas.authority.service_generation = world.service_generation;
        areas.generation = catalog.generation;
        ASSERT_TRUE(catalogue_fixture::configure(areas.authority, error)) << error;
        ASSERT_TRUE(attach_catalog_views(transport, areas, catalog, error)) << error;
    }
    void TearDown() override
    {
        ViewTransport::TearDown();
        EXPECT_TRUE(release_catalog_views(areas, error)) << error;
    }
    void discover(size_t peer)
    {
        BrowserMessage request{.kind = BrowserMessageKind::view_capabilities_request,
            .world = world.incarnation,
            .generation = catalog.generation,
            .request = 1};
        std::string bytes;
        ASSERT_TRUE(encode_browser_messages({&request, 1}, {&bytes, 1}));
        send(peer, bytes);
        const auto reply = Json::parse(receive(peer));
        EXPECT_NE(reply["capabilities"].get<uint32_t>() & read_rule_catalogues, 0u);
    }
    ViewInterestMessage install_manifest(size_t peer, uint64_t request = 2)
    {
        send_interest(peer, catalogue_fixture::manifest(world.incarnation, request));
        auto accepted = interest_reply(peer);
        if (accepted.op != ViewInterestOp::accepted) {
            ADD_FAILURE() << "Manifest rejected";
            return accepted;
        }
        const auto snapshot = download(peer, accepted);
        EXPECT_TRUE(install_rule_catalogue_manifests({&accepted.key, 1}, {&snapshot, 1}, {&caches[peer], 1}, error)) << error;
        auto applied = accepted;
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        EXPECT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
        return accepted;
    }
};

TEST_F(RuleCatalogueTransport, TwoClientsAcquireSharedPagesWithIndependentGrantsAndInstalledCaches)
{
    const auto objects = nw::kernel::objects().object_count();
    for (size_t i = 0; i < 2; ++i) {
        authenticate(i);
        dependencies(i);
        send_interest(i, catalogue_fixture::manifest(world.incarnation));
        EXPECT_EQ(interest_reply(i).status, ViewInterestStatus::denied);
        discover(i);
    }
    const uint32_t game_peer = 1;
    const auto game_grant = catalogue_fixture::grant(areas.authority, 1);
    ASSERT_TRUE(grant_transport_views(transport, {&game_peer, 1}, {&game_grant, 1}, error)) << error;
    std::array<ViewInterestMessage, 2> parents{install_manifest(0), install_manifest(1)};
    auto denied = catalogue_fixture::pages(parents[1], 3);
    ++areas.authority.sequence; // Object updates leave this immutable generation installed.
    denied.catalogue_pages[0].catalogue = 2;
    send_interest(1, denied);
    EXPECT_EQ(interest_reply(1).status, ViewInterestStatus::denied);
    std::array<ViewInterestMessage, 2> requests{catalogue_fixture::pages(parents[0], 4), catalogue_fixture::pages(parents[1], 4)};
    requests[0].catalogue_pages = {{world.incarnation, 1, 1, 0}, {world.incarnation, 1, 2, 2}};
    requests[1].catalogue_pages = {{world.incarnation, 1, 3, 1}};
    std::array<ViewInterestMessage, 2> accepted;
    for (size_t i = 0; i < 2; ++i) {
        send_interest(i, requests[i]);
        accepted[i] = interest_reply(i);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
    }
    size_t wire_bytes = 0;
    for (size_t i = 0; i < 2; ++i) {
        const auto snapshot = download(i, accepted[i]);
        wire_bytes += downloaded_bytes;
        ASSERT_TRUE(install_rule_catalogue_pages(accepted[i].key, requests[i].catalogue_pages, snapshot, caches[i], error)) << error;
        std::vector<nw::smalls::RecordPage> rows(requests[i].catalogue_pages.size());
        ASSERT_TRUE(read_cached_rule_catalogue_pages(caches[i], requests[i].catalogue_pages, rows, error)) << error;
        EXPECT_EQ(rows[0].integers.front(), i == 0 ? 0 : 384);
        auto applied = accepted[i];
        applied.op = ViewInterestOp::applied;
        send_interest(i, applied);
        EXPECT_EQ(interest_reply(i).op, ViewInterestOp::applied);
        if (i == 0) { EXPECT_EQ(transport.connections[1].view_send.phase, ViewTransferPhase::active); }
    }
    auto close = parents[0];
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(interest_reply(0).key, accepted[0].key);
    reset_rule_catalogue_caches({&caches[0], 1});
    nw::smalls::RecordPage unchanged;
    ASSERT_TRUE(read_cached_rule_catalogue_pages(caches[1], requests[1].catalogue_pages, {&unchanged, 1}, error)) << error;
    EXPECT_EQ(unchanged.strings.front(), "Choice 128");
    EXPECT_EQ(transport.connections[1].subscriptions.rows.size(), 2u);
    EXPECT_EQ(nw::kernel::objects().object_count(), objects);
    EXPECT_EQ(areas.authority.module.pins, 0u);
    RecordProperty("catalogue_page_wire_bytes", wire_bytes);
    RecordProperty("game_cache_retained_bytes", caches[1].retained_bytes());
}

TEST_F(RuleCatalogueTransport, CatalogueRequestsBeforeDependencyReadinessDisconnectWithoutObjectAccess)
{
    const auto objects = nw::kernel::objects().object_count();
    authenticate(0);
    send_interest(0, catalogue_fixture::manifest(world.incarnation));
    await_peers(0);
    EXPECT_EQ(nw::kernel::objects().object_count(), objects);
    EXPECT_EQ(areas.authority.module.pins, 0u);
}

TEST_F(RuleCatalogueTransport, GenerationReplacementCancelsTransfersAndReconnectRequiresFreshAdmission)
{
    for (size_t i = 0; i < 2; ++i) {
        authenticate(i);
        dependencies(i);
        discover(i);
    }
    std::array<ViewInterestMessage, 2> parents{install_manifest(0), install_manifest(1)};
    auto request = catalogue_fixture::pages(parents[0], 3);
    send_interest(0, request);
    const auto pending = interest_reply(0);
    ASSERT_EQ(pending.op, ViewInterestOp::accepted);
    EXPECT_EQ(announcement(0).op, ViewTransferOp::begin);
    ASSERT_TRUE(catalogue_fixture::configure(areas.authority, error, 2)) << error;
    const std::array changes{interest_reply(0), interest_reply(0)};
    EXPECT_TRUE(std::ranges::all_of(changes, [](const auto& row) { return row.op == ViewInterestOp::resync; }));
    EXPECT_EQ(interest_reply(1).op, ViewInterestOp::resync);
    EXPECT_EQ(transport.connections[0].view_send.phase, ViewTransferPhase::idle);
    reset_rule_catalogue_caches(caches);
    for (size_t i = 0; i < 2; ++i) {
        discover(i);
        parents[i] = install_manifest(i, 5);
        EXPECT_EQ(parents[i].catalogue_generation, 2u);
    }
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[0], 0, "Reconnect", false));
    clients[0] = k_HSteamNetConnection_Invalid;
    await_peers(1);
    reset_rule_catalogue_caches({&caches[0], 1});
    authenticate(0);
    dependencies(0);
    send_interest(0, catalogue_fixture::manifest(world.incarnation));
    EXPECT_EQ(interest_reply(0).status, ViewInterestStatus::denied);
    discover(0);
    const auto replacement = install_manifest(0);
    EXPECT_EQ(replacement.catalogue_generation, 2u);
    request = catalogue_fixture::pages(parents[1], 6);
    send_interest(1, request);
    const auto accepted = interest_reply(1);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    const auto snapshot = download(1, accepted);
    EXPECT_TRUE(install_rule_catalogue_pages(accepted.key, request.catalogue_pages, snapshot, caches[1], error)) << error;
    EXPECT_EQ(areas.authority.module.pins, 0u);
}
} // namespace

TEST_F(RuleCatalogueTransport, BrowserConnectionsAcquireReuseCancelAndRefreshTheirOwnCatalogueCaches)
{
    using namespace nw;
    using namespace nw::toolset;
    const auto objects = kernel::objects().object_count();
    const auto root = std::filesystem::temp_directory_path() / ("rollnw-browser-rules-" + nw::server::detail::workspace_random_token());
    std::filesystem::create_directories(root);
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    std::array<BrowserCatalogues, 2> demands;
    auto cleanup = scope_exit([&] {
        for (size_t i = 0; i < 2; ++i) {
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
        }
        std::filesystem::remove_all(root);
    });
    const auto module = root / "module.ifo.json";
    std::ofstream{module} << "{}";
    catalog.sources = {{module, std::filesystem::last_write_time(module)}};
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(start_browser_session(sessions[i], root / std::to_string(i), error));
        ASSERT_TRUE(connect_browser(connections[i], sessions[i], transport.port, owner, error));
    }
    const auto wait_for = [&](auto done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            for (size_t i = 0; i < 2; ++i) {
                if (!connections[i].sockets) { continue; }
                if (!pump_browser_connection(connections[i], sessions[i])) {
                    ADD_FAILURE() << sessions[i].diagnostic;
                    return false;
                }
                if (sessions[i].phase == BrowserPhase::finalize) { sessions[i].phase = BrowserPhase::ready; }
                const auto acquired = advance_browser_catalogues(sessions[i], connections[i].views,
                    nw::server::detail::network_time_ms(), demands[i]);
                if (acquired == BrowserCataloguesPhase::failed || acquired == BrowserCataloguesPhase::reset_required) {
                    ADD_FAILURE() << demands[i].diagnostic;
                    return false;
                }
            }
            if (done()) { return true; }
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    };
    const auto phase = [&](size_t i, uint64_t request) {
        const auto& rows = connections[i].views.rows;
        const auto row = std::ranges::find(rows, request, &BrowserView::request);
        return row == rows.end() ? BrowserViewPhase::empty : row->phase;
    };
    ASSERT_TRUE(wait_for([&] { return sessions[0].phase == BrowserPhase::ready && sessions[1].phase == BrowserPhase::ready; }));
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(enable_browser_views(sessions[i], connections[i].views, nw::server::detail::network_time_ms(), error));
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.discovered && connections[1].views.discovered; }));
    std::array<uint64_t, 2> metadata{}, pages{};
    for (size_t i = 0; i < 2; ++i) {
        EXPECT_EQ(connections[i].views.rule_catalogues.retained_bytes(), 0u);
        ASSERT_TRUE(open_browser_rule_catalogues(sessions[i], connections[i].views, nw::server::detail::network_time_ms(), metadata[i], error));
    }
    ASSERT_TRUE(wait_for([&] { return phase(0, metadata[0]) == BrowserViewPhase::ready && phase(1, metadata[1]) == BrowserViewPhase::ready; }));
    EXPECT_EQ(browser_rule_catalogues(connections[0].views, metadata[0]), nullptr);
    ASSERT_TRUE(install_browser_views(connections[0].views, {&metadata[0], 1}, nw::server::detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return phase(0, metadata[0]) == BrowserViewPhase::live; }));
    EXPECT_EQ(connections[1].views.rule_catalogues.retained_bytes(), 0u);
    ASSERT_TRUE(install_browser_views(connections[1].views, {&metadata[1], 1}, nw::server::detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return phase(1, metadata[1]) == BrowserViewPhase::live; }));
    ++areas.authority.sequence;
    const std::array selected{RuleCatalogueRequest{world.incarnation, 1, 1, 0}, RuleCatalogueRequest{world.incarnation, 1, 1, 1}};
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(open_browser_rule_catalogue_pages(sessions[i], connections[i].views, metadata[i], {&selected[i], 1}, nw::server::detail::network_time_ms(), pages[i], error)) << error;
    }
    ASSERT_TRUE(wait_for([&] { return phase(0, pages[0]) == BrowserViewPhase::ready && phase(1, pages[1]) == BrowserViewPhase::ready; }));
    ASSERT_TRUE(close_browser_views(connections[0].views, {&pages[0], 1}, nw::server::detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return phase(0, pages[0]) == BrowserViewPhase::empty; }));
    smalls::RecordPage values;
    EXPECT_FALSE(read_cached_rule_catalogue_pages(connections[0].views.rule_catalogues, {&selected[0], 1}, {&values, 1}, error));
    ASSERT_TRUE(install_browser_views(connections[1].views, {&pages[1], 1}, nw::server::detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return phase(1, pages[1]) == BrowserViewPhase::live; }));
    ASSERT_TRUE(close_browser_views(connections[1].views, {&pages[1], 1}, nw::server::detail::network_time_ms(), error));
    ASSERT_TRUE(wait_for([&] { return phase(1, pages[1]) == BrowserViewPhase::empty; }));
    const auto sequence = sessions[1].sequence;
    ASSERT_TRUE(read_cached_rule_catalogue_pages(*browser_rule_catalogues(connections[1].views, metadata[1]), {&selected[1], 1}, {&values, 1}, error));
    EXPECT_EQ(values.strings.front(), "Choice 128");
    EXPECT_EQ(sessions[1].sequence, sequence);
    EXPECT_TRUE(connections[1].views.outgoing.empty());
    ASSERT_TRUE(catalogue_fixture::configure(areas.authority, error, 2)) << error;
    ASSERT_TRUE(wait_for([&] { return phase(0, metadata[0]) == BrowserViewPhase::invalid && phase(1, metadata[1]) == BrowserViewPhase::invalid; }));
    for (size_t i = 0; i < 2; ++i) {
        EXPECT_EQ(connections[i].views.rule_catalogues.retained_bytes(), 0u);
        ASSERT_TRUE(close_browser_views(connections[i].views, {&metadata[i], 1}, nw::server::detail::network_time_ms(), error));
        ASSERT_TRUE(refresh_browser_views(sessions[i], connections[i].views, nw::server::detail::network_time_ms(), error));
    }
    ASSERT_TRUE(wait_for([&] { return connections[0].views.discovered && connections[1].views.discovered; }));
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(open_browser_rule_catalogues(sessions[i], connections[i].views, nw::server::detail::network_time_ms(), metadata[i], error));
    }
    ASSERT_TRUE(wait_for([&] { return phase(0, metadata[0]) == BrowserViewPhase::ready && phase(1, metadata[1]) == BrowserViewPhase::ready; }));
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(install_browser_views(connections[i].views, {&metadata[i], 1}, nw::server::detail::network_time_ms(), error));
    }
    ASSERT_TRUE(wait_for([&] { return phase(0, metadata[0]) == BrowserViewPhase::live && phase(1, metadata[1]) == BrowserViewPhase::live; }));
    EXPECT_EQ(browser_rule_catalogues(connections[1].views, metadata[1])->manifest().generation, 2u);
    const std::array ids{1u};
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_TRUE(begin_browser_catalogues(sessions[i], connections[i].views, metadata[i], ids,
            nw::server::detail::network_time_ms(), demands[i], error))
            << error;
    }
    ASSERT_TRUE(wait_for([&] { return demands[0].phase == BrowserCataloguesPhase::ready && demands[1].phase == BrowserCataloguesPhase::ready; }));
    for (size_t i = 0; i < 2; ++i) {
        const auto* acquired = browser_catalogues(sessions[i], connections[i].views, demands[i]);
        ASSERT_NE(acquired, nullptr);
        EXPECT_TRUE(acquired->complete(1));
        EXPECT_FALSE(acquired->complete(2)); // Only the demanded catalogue was acquired.
        const RuleCatalogueRequest last{world.incarnation, 2, 1, 2};
        smalls::RecordPage result;
        ASSERT_TRUE(read_cached_rule_catalogue_pages(*acquired, {&last, 1}, {&result, 1}, error)) << error;
        EXPECT_EQ(result.strings.front(), "Choice 256");
        EXPECT_EQ(result.strings.back(), "Choice 299");
        const auto prior_sequence = sessions[i].sequence;
        ASSERT_TRUE(begin_browser_catalogues(sessions[i], connections[i].views, metadata[i], ids,
            nw::server::detail::network_time_ms(), demands[i], error))
            << error;
        EXPECT_EQ(advance_browser_catalogues(sessions[i], connections[i].views,
                      nw::server::detail::network_time_ms(), demands[i]),
            BrowserCataloguesPhase::ready);
        EXPECT_EQ(sessions[i].sequence, prior_sequence);
    }
    close_browser_connection(connections[0]);
    EXPECT_EQ(browser_catalogues(sessions[0], connections[0].views, demands[0]), nullptr);
    EXPECT_EQ(connections[0].views.rule_catalogues.retained_bytes(), 0u);
    ASSERT_TRUE(wait_for([&] { return transport.connections.size() == 1; }));
    EXPECT_NE(browser_rule_catalogues(connections[1].views, metadata[1]), nullptr);
    EXPECT_EQ(kernel::objects().object_count(), objects);
    EXPECT_EQ(values.strings.front(), "Choice 128"); // Copied consumer values outlive the old generation.
}

TEST_F(NativeViewTransport, PropsetRulesReplacementCancelsReceivingAndLiveCapturesAndAllowsRefresh)
{
    ASSERT_TRUE(propset_admission_test::configure(authority, error)) << error;
    ASSERT_TRUE(propset_admission_test::populate(root));
    ASSERT_TRUE(catalogue_admission_test::configure(authority, error, 42)) << error;
    std::array<ViewInterestMessage, 2> parents, captures;
    PropsetBaseline retained;
    for (uint32_t i = 0; i < 2; ++i) {
        authenticate(i);
        dependencies(i);
        const auto fields = propset_admission_test::grant(authority, root);
        ASSERT_TRUE(grant_transport_views(transport, {&i, 1}, {&fields, 1}, error)) << error;
        send_interest(i, propset_admission_test::manifest(world.incarnation));
        parents[i] = interest_reply(i);
        ASSERT_EQ(parents[i].op, ViewInterestOp::accepted);
        EXPECT_TRUE(std::holds_alternative<PropsetManifestView>(download(i, parents[i])));
        auto applied = parents[i];
        applied.op = ViewInterestOp::applied;
        send_interest(i, applied);
        ASSERT_EQ(interest_reply(i).op, ViewInterestOp::applied);
        auto request = propset_admission_test::baseline(parents[i], root);
        request.catalogue_generation = i == 0 ? 42 : 0;
        send_interest(i, request);
        captures[i] = interest_reply(i);
        ASSERT_EQ(captures[i].op, ViewInterestOp::accepted);
        EXPECT_EQ(captures[i].catalogue_generation, 42u);
        if (i == 0) {
            const auto received = download(i, captures[i]);
            ASSERT_TRUE(std::holds_alternative<PropsetBaselineView>(received));
            retained = std::get<PropsetBaselineView>(received).baseline;
            EXPECT_EQ(retained.catalogue_generation, 42u);
            EXPECT_EQ(retained.generation, 1u);
            EXPECT_EQ(retained.integers, (std::vector<int32_t>{17, 0, 1, 2}));
            applied = captures[i];
            applied.op = ViewInterestOp::applied;
            send_interest(i, applied);
            ASSERT_EQ(interest_reply(i).op, ViewInterestOp::applied);
        } else {
            EXPECT_EQ(announcement(i).op, ViewTransferOp::begin);
        }
    }
    ASSERT_TRUE(catalogue_admission_test::configure(authority, error, 43)) << error;
    for (uint32_t i = 0; i < 2; ++i) {
        const auto stale = interest_reply(i);
        EXPECT_EQ(stale.op, ViewInterestOp::resync);
        EXPECT_EQ(stale.key, captures[i].key);
        EXPECT_EQ(stale.catalogue_generation, 42u);
        EXPECT_EQ(transport.connections[i].view_send.phase, ViewTransferPhase::idle);
        ASSERT_EQ(transport.connections[i].subscriptions.rows.size(), 1u);
        EXPECT_EQ(transport.connections[i].subscriptions.rows[0].accepted.key, parents[i].key);
        auto request = propset_admission_test::baseline(parents[i], root, 3);
        request.catalogue_generation = 42;
        send_interest(i, request);
        EXPECT_EQ(interest_reply(i).status, ViewInterestStatus::stale);
        request.request = 4;
        request.catalogue_generation = 43;
        send_interest(i, request);
        const auto renewed = interest_reply(i);
        ASSERT_EQ(renewed.op, ViewInterestOp::accepted);
        EXPECT_EQ(renewed.catalogue_generation, 43u);
        const auto received = download(i, renewed);
        ASSERT_TRUE(std::holds_alternative<PropsetBaselineView>(received));
        auto values = std::get<PropsetBaselineView>(received).baseline;
        EXPECT_EQ(values.catalogue_generation, 43u);
        values.catalogue_generation = 42;
        EXPECT_EQ(values, retained); // Rules identity changes, requested object values do not.
    }
}

namespace {
TEST_F(NativeViewTransport, NestedItemAppearanceRequiresEachInstalledPageAndRetiresIndependently)
{
    using namespace nw;
    std::vector<smalls::ProfileRecordView> declarations;
    ASSERT_TRUE(kernel::runtime().profile_record_views(declarations, error)) << error;
    ASSERT_TRUE(register_view_information(authority, 1, {}, error, declarations)) << error;
    ASSERT_TRUE(register_view_rule_catalogues(authority, 1, error)) << error;
    const auto& manifest = authority.propset_bindings.manifest();
    std::array<uint32_t, 4> view_ids{};
    const std::array names{"item_visual_parts", "item_visual_colors", "item_preview_setup", "item_preview_models"};
    for (size_t i = 0; i < names.size(); ++i) {
        const auto found = std::ranges::find(manifest.views, names[i], &PropsetInformationView::name);
        ASSERT_NE(found, manifest.views.end());
        view_ids[i] = uint32_t(found - manifest.views.begin() + 1);
    }
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error)) << error;
    auto& objects = kernel::objects();
    auto* area = objects.get<Area>(root);
    auto* container = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    auto* armor = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_TRUE(container && armor);
    const auto owner_handle = container->handle(), nested = armor->handle();
    ASSERT_TRUE(objects.components().set_item_layout(nested, 1, 1));
    container->inventory().items.push_back({false, 0, 0, nested});
    area->items.push_back(container);
    objects.components().get_or_create_spatial(owner_handle)->area = root.id;
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    const auto count = objects.object_count();
    std::array<ViewInterestMessage, 2> requests, pages, accepted;
    std::array<InformationRecordsView, 2> values;
    for (uint32_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        ViewReadGrant permissions;
        permissions.capabilities = read_propset_views | read_information_views | read_inventory_views;
        permissions.areas = {root};
        permissions.propset_generation = 1;
        permissions.presentation_clients = 2;
        ASSERT_TRUE(grant_transport_views(transport, {&peer, 1}, {&permissions, 1}, error)) << error;
        ViewInterestMessage metadata{ViewInterestOp::open, {ViewKind::propset_manifest, {world.incarnation, 0, 0}}, 1};
        send_interest(peer, metadata);
        const auto parent = interest_reply(peer);
        ASSERT_EQ(parent.op, ViewInterestOp::accepted);
        ASSERT_TRUE(std::holds_alternative<PropsetManifestView>(download(peer, parent)));
        auto applied = parent;
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
        auto& request = requests[peer];
        request = interest(2, ViewKind::information_records);
        request.source_sequence = authority.sequence;
        request.propset_generation = request.catalogue_generation = 1;
        request.manifest_subscription = parent.key.context.subscription;
        request.records = {{nested, view_ids[0], 2, {}}, {nested, view_ids[1], 2, {}},
            {nested, view_ids[2], 2, {-1}}, {nested, view_ids[3], 2, {-1}}};
        send_interest(peer, request);
        EXPECT_EQ(interest_reply(peer).status, ViewInterestStatus::denied); // Peer 0's installed page cannot admit peer 1.
        auto page = interest(3, ViewKind::inventory_pages);
        page.source_sequence = authority.sequence;
        page.inventory_pages = {{owner_handle, 0}};
        send_interest(peer, page);
        pages[peer] = interest_reply(peer);
        ASSERT_EQ(pages[peer].op, ViewInterestOp::accepted);
        ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(download(peer, pages[peer])));
        request.request = 4;
        send_interest(peer, request);
        EXPECT_EQ(interest_reply(peer).status, ViewInterestStatus::denied); // Receipt alone is insufficient.
        applied = pages[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
        request.request = 5;
        send_interest(peer, request);
        accepted[peer] = interest_reply(peer);
        ASSERT_EQ(accepted[peer].op, ViewInterestOp::accepted);
        const auto received = download(peer, accepted[peer]);
        ASSERT_TRUE(std::holds_alternative<InformationRecordsView>(received));
        values[peer] = std::get<InformationRecordsView>(received);
        ASSERT_TRUE(validate_information_records(manifest, request, values[peer], error)) << error;
        ASSERT_EQ(values[peer].results.size(), 4u);
        EXPECT_EQ(values[peer].results[0].total, 19u);
        EXPECT_EQ(values[peer].results[1].total, 120u);
        ASSERT_EQ(values[peer].results[2].total, 1u);
        const auto& setup = values[peer].results[2].pages[0];
        ASSERT_EQ(setup.integers.size(), 13u);
        EXPECT_EQ(setup.integers[0], 6); // Non-Creature page owner uses the profile's human mannequin.
        EXPECT_EQ(setup.integers[1], 0);
        EXPECT_EQ(setup.booleans.back(), 1);
        EXPECT_GT(values[peer].results[3].total, 0u);
        RecordProperty(peer ? "second_client_compressed_bytes" : "first_client_compressed_bytes", downloaded_bytes);
        applied = accepted[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
    }
    EXPECT_EQ(values[0].results, values[1].results);
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_EQ(authority.roots[0].pins, 4u);
    for (uint32_t peer = 0; peer < 2; ++peer) {
        auto close = pages[peer];
        close.op = ViewInterestOp::close;
        send_interest(peer, close);
        EXPECT_EQ(interest_reply(peer).op, ViewInterestOp::closed);
        const auto resync = interest_reply(peer);
        EXPECT_EQ(resync.op, ViewInterestOp::resync);
        EXPECT_EQ(resync.key, accepted[peer].key);
        EXPECT_EQ(authority.roots[0].pins, peer ? 0u : 2u);
    }
}

namespace {
class RecordContextTransport : public NativeViewTransport {
protected:
    nw::ConfigOptions original;
    const std::filesystem::path package = std::filesystem::path{"stdlib"} / "record_context_test";
    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        original = nw::kernel::config().options();
        nw::kernel::services().shutdown();
        std::filesystem::create_directories(package / "data_specs");
        std::ofstream{package / "resources.json"} << "[]";
        std::ofstream{package / "package.json"} << R"({"name":"record-context-test","version":"1.0.0"})";
        std::ofstream{package / "propsets.smalls"} << "const placeholder = 0;";
        std::ofstream{package / "combat.smalls"} << R"(
import core.effects as E;
[[value_type]]
type Attack {
    attack_type: int; attack_result: int; attack_roll: int; attack_bonus: int;
    armor_class: int; nth_attack: int; damage_total: int; critical_multiplier: int;
    critical_threat: int; concealment: int; iteration_penalty: int;
    is_ranged: bool; target_is_creature: bool;
    effects_to_apply: array!(E.Effect); effects_to_remove: array!(E.Effect);
};
fn resolve_attack(_attacker: Creature, _target: object): Attack { var result: Attack; return result; }
fn resolve_attack_cooldown_ticks(_attacker: Creature, _ticks: int): int { return 1; }
)";
        std::ofstream{package / "profile.smalls"} << R"(
fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)" << record_context_test::hooks;
        nw::ConfigOptions options;
        options.profile = "record_context_test";
        options.include_install = options.include_user = false;
        nw::kernel::config().initialize(std::move(options));
        nw::kernel::config().set_init_module("");
        nw::kernel::services().start();
        NativeViewTransport::SetUp();
    }
    void TearDown() override
    {
        if (!authority.roots.empty()) {
            NativeViewTransport::TearDown();
        } else {
            ViewTransport::TearDown();
        }
        nw::kernel::services().shutdown();
        std::filesystem::remove_all(package);
        nw::kernel::config().initialize(original);
    }
};

class RecordContextDepthTransport : public RecordContextTransport, public ::testing::WithParamInterface<bool> { };
TEST_P(RecordContextDepthTransport, TwoPeersReceiveHostParentRecordsWithoutSendingParentIds)
{
    using namespace nw;
    auto& rt = kernel::runtime();
    std::vector<smalls::ProfileRecordView> declarations;
    ASSERT_TRUE(rt.profile_record_views(declarations, error)) << error;
    ASSERT_TRUE(register_view_information(authority, 1, {}, error, declarations)) << error;
    ASSERT_TRUE(register_view_rule_catalogues(authority, 1, error)) << error;
    const auto& manifest = authority.propset_bindings.manifest();
    const auto view = std::ranges::find(manifest.views, "context", &PropsetInformationView::name);
    ASSERT_NE(view, manifest.views.end());
    const auto view_id = uint32_t(view - manifest.views.begin() + 1);
    const auto root_view = std::ranges::find(manifest.views, "root", &PropsetInformationView::name);
    ASSERT_NE(root_view, manifest.views.end());
    const auto root_view_id = uint32_t(root_view - manifest.views.begin() + 1);
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error)) << error;
    auto& objects = kernel::objects();
    auto* area = objects.get<Area>(root);
    auto* container = objects.make<Placeable>();
    auto* item = objects.make<Item>();
    container->tag = kernel::strings().intern("host-parent");
    item->tag = kernel::strings().intern("selected-item");
    auto* bag = GetParam() ? objects.make<Item>() : nullptr;
    if (bag) {
        bag->tag = kernel::strings().intern("host-bag");
        bag->inventory() = Inventory{1, 10, 10, bag};
        bag->inventory().items.push_back({false, 0, 0, item->handle()});
        ASSERT_TRUE(objects.components().set_item_layout(bag->handle(), 1, 1));
    }
    container->inventory() = Inventory{1, 10, 10, container};
    container->inventory().items.push_back({false, 0, 0, bag ? bag->handle() : item->handle()});
    ASSERT_TRUE(objects.components().set_item_layout(item->handle(), 1, 1));
    objects.components().get_or_create_visual(container->handle());
    objects.components().get_or_create_spatial(container->handle())->area = root.id;
    area->placeables.push_back(container);
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    const auto count = objects.object_count();
    std::array<ViewInterestMessage, 2> pages, children, records;
    std::array<InformationRecordsView, 2> values;
    for (uint32_t peer = 0; peer < 2; ++peer) {
        authenticate(peer);
        dependencies(peer);
        ViewReadGrant permissions;
        permissions.capabilities = read_propset_views | read_information_views | read_inventory_views;
        permissions.areas = {root};
        permissions.propset_generation = 1;
        permissions.presentation_clients = 2;
        ASSERT_TRUE(grant_transport_views(transport, {&peer, 1}, {&permissions, 1}, error)) << error;
        ViewInterestMessage metadata{ViewInterestOp::open, {ViewKind::propset_manifest, {world.incarnation, 0, 0}}, 1};
        send_interest(peer, metadata);
        auto accepted = interest_reply(peer);
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        ASSERT_TRUE(std::holds_alternative<PropsetManifestView>(download(peer, accepted)));
        auto applied = accepted;
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
        auto selected = interest(2, ViewKind::information_records);
        selected.source_sequence = authority.sequence;
        selected.propset_generation = selected.catalogue_generation = 1;
        selected.manifest_subscription = accepted.key.context.subscription;
        selected.records = {{item->handle(), view_id, 2, {int32_t(peer)}}, {container->handle(), view_id, 2, {10}},
            {item->handle(), root_view_id, 2, {int32_t(peer)}}, {container->handle(), root_view_id, 2, {10}}};
        send_interest(peer, selected);
        EXPECT_EQ(interest_reply(peer).status, ViewInterestStatus::denied);
        EXPECT_EQ(rt.execute_script("record_context_test.profile", "provider_calls").value.data.ival, int(peer));
        auto page = interest(3, ViewKind::inventory_pages);
        page.source_sequence = authority.sequence;
        page.inventory_pages = {{container->handle(), 0}};
        send_interest(peer, page);
        pages[peer] = interest_reply(peer);
        ASSERT_EQ(pages[peer].op, ViewInterestOp::accepted);
        ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(download(peer, pages[peer])));
        selected.request = 4;
        send_interest(peer, selected);
        EXPECT_EQ(interest_reply(peer).status, ViewInterestStatus::denied);
        applied = pages[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
        selected.request = 5;
        if (bag) {
            send_interest(peer, selected);
            EXPECT_EQ(interest_reply(peer).status, ViewInterestStatus::denied);
            auto nested = interest(6, ViewKind::inventory_pages);
            nested.source_sequence = authority.sequence;
            nested.inventory_pages = {{bag->handle(), 0}};
            send_interest(peer, nested);
            children[peer] = interest_reply(peer);
            ASSERT_EQ(children[peer].op, ViewInterestOp::accepted);
            const auto child = download(peer, children[peer]);
            ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(child));
            const auto& contents = std::get<InventoryPageSnapshot>(child).pages;
            ASSERT_EQ(contents.size(), 1u);
            ASSERT_EQ(contents[0].items.size(), 1u);
            EXPECT_EQ(contents[0].items[0].item, item->handle());
            selected.request = 7;
            send_interest(peer, selected);
            EXPECT_EQ(interest_reply(peer).status, ViewInterestStatus::denied);
            applied = children[peer];
            applied.op = ViewInterestOp::applied;
            send_interest(peer, applied);
            ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
            selected.request = 8;
        }
        send_interest(peer, selected);
        records[peer] = interest_reply(peer);
        ASSERT_EQ(records[peer].op, ViewInterestOp::accepted);
        const auto received = download(peer, records[peer]);
        ASSERT_TRUE(std::holds_alternative<InformationRecordsView>(received));
        values[peer] = std::get<InformationRecordsView>(received);
        ASSERT_TRUE(validate_information_records(manifest, selected, values[peer], error)) << error;
        EXPECT_EQ(values[peer].results[0].pages[0].integers, (std::vector<int32_t>{int32_t(peer)}));
        EXPECT_EQ(values[peer].results[0].pages[0].strings, (std::vector<std::string>{"selected-item", bag ? "host-bag" : "host-parent"}));
        EXPECT_EQ(values[peer].results[1].pages[0].strings, (std::vector<std::string>{"host-parent", "none"}));
        EXPECT_EQ(values[peer].results[2].pages[0].strings, (std::vector<std::string>{"selected-item", bag ? "host-bag" : "host-parent", "host-parent"}));
        EXPECT_EQ(values[peer].results[3].pages[0].strings, (std::vector<std::string>{"host-parent", "none", "none"}));
        EXPECT_EQ(rt.execute_script("record_context_test.profile", "provider_calls").value.data.ival, int(peer + 1));
        EXPECT_EQ(rt.execute_script("record_context_test.profile", "root_provider_calls").value.data.ival, int(peer + 1));
        applied = records[peer];
        applied.op = ViewInterestOp::applied;
        send_interest(peer, applied);
        ASSERT_EQ(interest_reply(peer).op, ViewInterestOp::applied);
    }
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_EQ(rt.type_id("nwn1.propsets.CreatureStats", false), smalls::invalid_type_id);
    EXPECT_EQ(authority.roots[0].pins, bag ? 6u : 4u);
    for (uint32_t peer = 0; peer < 2; ++peer) {
        auto close = pages[peer];
        close.op = ViewInterestOp::close;
        send_interest(peer, close);
        EXPECT_EQ(interest_reply(peer).op, ViewInterestOp::closed);
        if (bag) {
            const auto child = interest_reply(peer);
            EXPECT_EQ(child.op, ViewInterestOp::resync);
            EXPECT_EQ(child.key, children[peer].key);
        }
        const auto resync = interest_reply(peer);
        EXPECT_EQ(resync.op, ViewInterestOp::resync);
        EXPECT_EQ(resync.key, records[peer].key);
        EXPECT_EQ(authority.roots[0].pins, peer ? 0u : bag ? 3u
                                                           : 2u);
    }
}
INSTANTIATE_TEST_SUITE_P(InstalledInventoryDepth, RecordContextDepthTransport, ::testing::Bool());
} // namespace

TEST_F(NativeViewTransport, TwoClientsRequestSelectedAppearanceRecordsThroughTheCommonProtocol)
{
    using namespace nw;
    std::vector<smalls::ProfileRecordView> declarations;
    ASSERT_TRUE(kernel::runtime().profile_record_views(declarations, error)) << error;
    ASSERT_TRUE(register_view_information(authority, 1, {}, error, declarations)) << error;
    ASSERT_TRUE(register_view_rule_catalogues(authority, 1, error)) << error;
    const auto& manifest = authority.propset_bindings.manifest();
    const auto view_id = [&](std::string_view name) {
        const auto found = std::ranges::find(manifest.views, name, &PropsetInformationView::name);
        return found == manifest.views.end() ? 0u : uint32_t(found - manifest.views.begin() + 1);
    };
    const auto fields = view_id("object_appearance");
    const auto colors = view_id("creature_colors");
    const auto parts = view_id("creature_body_parts");
    const auto body_setup = view_id("creature_body_setup");
    const auto body_models = view_id("creature_body_models");
    const auto visual_setup = view_id("object_visual_setup");
    const auto visual_models = view_id("object_visual_models");
    const auto visual_lights = view_id("object_visual_lights");
    ASSERT_NE(fields, 0u);
    ASSERT_NE(colors, 0u);
    ASSERT_NE(parts, 0u);
    ASSERT_NE(body_setup, 0u);
    ASSERT_NE(body_models, 0u);
    ASSERT_NE(visual_setup, 0u);
    ASSERT_NE(visual_models, 0u);
    ASSERT_NE(visual_lights, 0u);
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error)) << error;
    auto* area = kernel::objects().get<Area>(root);
    auto* creature = kernel::objects().load_file<Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    const auto selected_owner = creature->handle();
    area->creatures.push_back(creature);
    kernel::objects().components().get_or_create_spatial(selected_owner)->area = root.id;
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    const auto count = kernel::objects().object_count();
    std::array<ViewInterestMessage, 2> parents, opens, accepted;
    std::array<InformationRecordsView, 2> values;
    for (uint32_t i = 0; i < 2; ++i) {
        authenticate(i);
        dependencies(i);
        ViewReadGrant grant;
        grant.capabilities = read_propset_views | read_information_views;
        grant.areas = {root};
        grant.propset_generation = 1;
        grant.presentation_clients = uint8_t(i + 1);
        ASSERT_TRUE(grant_transport_views(transport, {&i, 1}, {&grant, 1}, error)) << error;
        ViewInterestMessage metadata{ViewInterestOp::open, {ViewKind::propset_manifest, {world.incarnation, 0, 0}}, 1};
        send_interest(i, metadata);
        parents[i] = interest_reply(i);
        ASSERT_EQ(parents[i].op, ViewInterestOp::accepted);
        const auto downloaded = download(i, parents[i]);
        ASSERT_TRUE(std::holds_alternative<PropsetManifestView>(downloaded));
        EXPECT_EQ(std::get<PropsetManifestView>(downloaded).manifest, manifest);
        auto applied = parents[i];
        applied.op = ViewInterestOp::applied;
        send_interest(i, applied);
        ASSERT_EQ(interest_reply(i).op, ViewInterestOp::applied);
        auto& open = opens[i];
        open = interest(2, ViewKind::information_records);
        open.source_sequence = authority.sequence;
        open.propset_generation = open.catalogue_generation = 1;
        open.manifest_subscription = parents[i].key.context.subscription;
        open.records = {{selected_owner, fields, uint8_t(2 - i), {int32_t(LanguageID::english)}}};
        send_interest(i, open);
        EXPECT_EQ(interest_reply(i).op, ViewInterestOp::rejected); // The peer cannot choose an ungranted audience.
        open.request = 3;
        open.records = {{selected_owner, fields, uint8_t(i + 1), {int32_t(LanguageID::english)}},
            {selected_owner, colors, uint8_t(i + 1), {}}, {selected_owner, parts, uint8_t(i + 1), {}},
            {selected_owner, body_setup, uint8_t(i + 1), {}}, {selected_owner, body_models, uint8_t(i + 1), {}},
            {selected_owner, visual_setup, uint8_t(i + 1), {}}, {selected_owner, visual_models, uint8_t(i + 1), {}},
            {selected_owner, visual_lights, uint8_t(i + 1), {}}};
        send_interest(i, open);
        accepted[i] = interest_reply(i);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        const auto received = download(i, accepted[i]);
        ASSERT_TRUE(std::holds_alternative<InformationRecordsView>(received));
        values[i] = std::get<InformationRecordsView>(received);
        ASSERT_TRUE(validate_information_records(manifest, open, values[i], error)) << error;
        ASSERT_EQ(values[i].results.size(), 8);
        EXPECT_EQ(values[i].results[0].total, 3);
        EXPECT_EQ(values[i].results[1].total, 4);
        EXPECT_GT(values[i].results[2].total, 0);
        EXPECT_EQ(values[i].results[3].total, 1);
        EXPECT_GT(values[i].results[4].total, 0);
        const auto* resolved = kernel::objects().components().find_visual(selected_owner);
        ASSERT_NE(resolved, nullptr);
        EXPECT_EQ(values[i].results[5].total, 1u);
        EXPECT_EQ(values[i].results[6].total, resolved->models.size());
        EXPECT_EQ(values[i].results[7].total, resolved->lights.size());
        EXPECT_EQ(values[i].results[5].pages[0].integers[0], resolved->appearance);
        RecordProperty(i ? "second_client_compressed_bytes" : "first_client_compressed_bytes", downloaded_bytes);
        applied = accepted[i];
        applied.op = ViewInterestOp::applied;
        send_interest(i, applied);
        EXPECT_EQ(interest_reply(i).op, ViewInterestOp::applied);
    }
    for (size_t i = 0; i < values[0].results.size(); ++i) {
        EXPECT_EQ(values[0].results[i].pages, values[1].results[i].pages);
    }
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(authority.roots[0].pins, 2);
    auto close = parents[0];
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 1);
    ASSERT_TRUE(validate_information_records(manifest, opens[1], values[1], error)) << error;
}

TEST_F(NativeViewTransport, TwoClientsReceiveSelectedProfileRecordsAndReleaseIndependentSubscriptions)
{
    using namespace nw;
    std::vector<smalls::ProfileRecordView> declarations;
    ASSERT_TRUE(kernel::runtime().profile_record_views(declarations, error)) << error;
    ASSERT_TRUE(register_view_information(authority, 1, {}, error, declarations)) << error;
    ASSERT_TRUE(register_view_rule_catalogues(authority, 1, error)) << error;
    const auto& manifest = authority.propset_bindings.manifest();
    const auto view_id = [&](std::string_view name) {
        const auto found = std::ranges::find(manifest.views, name, &PropsetInformationView::name);
        return found == manifest.views.end() ? 0u : uint32_t(found - manifest.views.begin() + 1);
    };
    const auto classes = view_id("creature_spell_classes");
    const auto modifiers = view_id("creature_spell_modifiers");
    const auto states = view_id("creature_spell_rows");
    const auto titles = view_id("object_titles");
    const auto authored_titles = view_id("authored_object_titles");
    const auto authored_details = view_id("authored_object_details_v2");
    const auto authored_values = view_id("authored_text_values_v2");
    const auto text_sources = kernel::runtime().profile_text_sources();
    const auto first_name_source = std::ranges::find_if(text_sources, [](const auto& source) {
        return source.schema == "nwn1.propsets.CreatureDescriptor" && source.field == "name_first";
    });
    ASSERT_NE(first_name_source, text_sources.end());
    const auto first_name_key = int32_t(first_name_source - text_sources.begin() + 1);
    ASSERT_NE(classes, 0u);
    ASSERT_NE(modifiers, 0u);
    ASSERT_NE(states, 0u);
    ASSERT_NE(titles, 0u);
    ASSERT_NE(authored_titles, 0u);
    ASSERT_NE(authored_details, 0u);
    ASSERT_NE(authored_values, 0u);
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error)) << error;
    auto* area = kernel::objects().get<Area>(root);
    std::array<ObjectHandle, 2> owners;
    const std::array fixtures{"wizard_pm.utc", "sorcrdd.utc"};
    for (size_t i = 0; i < owners.size(); ++i) {
        auto* creature = kernel::objects().load_file<Creature>(std::string{"test_data/user/development/"} + fixtures[i]);
        ASSERT_NE(creature, nullptr);
        owners[i] = creature->handle();
        area->creatures.push_back(creature);
        kernel::objects().components().get_or_create_spatial(owners[i])->area = root.id;
    }
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    const auto count = kernel::objects().object_count();
    std::array<ViewInterestMessage, 2> parents, opens, accepted;
    std::array<InformationRecordsView, 2> choices, values;
    for (uint32_t i = 0; i < 2; ++i) {
        authenticate(i);
        dependencies(i);
        ViewReadGrant grant;
        grant.capabilities = read_propset_views | read_information_views;
        grant.areas = {root};
        grant.propset_generation = 1;
        grant.presentation_clients = uint8_t(i + 1);
        ASSERT_TRUE(grant_transport_views(transport, {&i, 1}, {&grant, 1}, error)) << error;
        ViewInterestMessage metadata{ViewInterestOp::open, {ViewKind::propset_manifest, {world.incarnation, 0, 0}}, 1};
        send_interest(i, metadata);
        parents[i] = interest_reply(i);
        ASSERT_EQ(parents[i].op, ViewInterestOp::accepted);
        const auto downloaded = download(i, parents[i]);
        ASSERT_TRUE(std::holds_alternative<PropsetManifestView>(downloaded));
        EXPECT_EQ(std::get<PropsetManifestView>(downloaded).manifest, manifest);
        auto applied = parents[i];
        applied.op = ViewInterestOp::applied;
        send_interest(i, applied);
        ASSERT_EQ(interest_reply(i).op, ViewInterestOp::applied);
        auto& open = opens[i];
        open = interest(2, ViewKind::information_records);
        open.source_sequence = authority.sequence;
        open.propset_generation = open.catalogue_generation = 1;
        open.manifest_subscription = parents[i].key.context.subscription;
        open.records = {{owners[i], classes, uint8_t(i + 1), {}}, {owners[i], modifiers, uint8_t(i + 1), {}},
            {owners[i], i ? authored_titles : titles, uint8_t(i + 1), {int32_t(LanguageID::english)}}};
        if (i == 0) {
            auto denied = open;
            denied.records.back().view = authored_titles;
            send_interest(i, denied);
            EXPECT_EQ(interest_reply(i).status, ViewInterestStatus::denied);
            denied.request = 3;
            denied.records.back() = {owners[i], authored_details, 1, {0}};
            send_interest(i, denied);
            EXPECT_EQ(interest_reply(i).status, ViewInterestStatus::denied);
            denied.request = 4;
            denied.records.back() = {owners[i], authored_values, 1, {first_name_key, 0}};
            send_interest(i, denied);
            EXPECT_EQ(interest_reply(i).status, ViewInterestStatus::denied);
        } else {
            open.records.push_back({owners[i], authored_details, 2, {0}});
            open.records.push_back({owners[i], authored_values, 2, {first_name_key, 0}});
        }
        open.request = 5;
        send_interest(i, open);
        accepted[i] = interest_reply(i);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        const auto received = download(i, accepted[i]);
        ASSERT_TRUE(std::holds_alternative<InformationRecordsView>(received));
        choices[i] = std::get<InformationRecordsView>(received);
        ASSERT_TRUE(validate_information_records(manifest, open, choices[i], error)) << error;
        ASSERT_GT(choices[i].results[0].total, 0u);
        ASSERT_GT(choices[i].results[1].total, 0u);
        ASSERT_EQ(choices[i].results.size(), i ? 5u : 3u);
        ASSERT_EQ(choices[i].results[2].total, 1u);
        EXPECT_EQ(choices[i].results[2].pages[0].strings,
            (std::vector<std::string>{toolset::live_object_display_name(owners[i])}));
        if (i) {
            EXPECT_GT(choices[i].results[3].total, 0u);
            EXPECT_EQ(choices[i].results[3].pages[0].integers[0], first_name_key);
            ASSERT_EQ(choices[i].results[4].total, 1u);
            const auto& text = choices[i].results[4].pages[0];
            ASSERT_EQ(text.strings.size(), 3u);
            EXPECT_EQ(choices[i].results[3].pages[0].strings[choices[i].results[3].total], "First Name");
            EXPECT_EQ(choices[i].results[3].pages[0].strings[2 * choices[i].results[3].total],
                !text.strings[1].empty() ? text.strings[1] : text.strings[2]);
        }
        applied = accepted[i];
        applied.op = ViewInterestOp::applied;
        send_interest(i, applied);
        EXPECT_EQ(interest_reply(i).op, ViewInterestOp::applied);
        open.request = 6;
        open.records = {{owners[i], states, uint8_t(i + 1),
            {choices[i].results[0].pages[0].integers[0], choices[i].results[1].pages[0].integers[0]}}};
        send_interest(i, open);
        accepted[i] = interest_reply(i);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        const auto selected = download(i, accepted[i]);
        ASSERT_TRUE(std::holds_alternative<InformationRecordsView>(selected));
        values[i] = std::get<InformationRecordsView>(selected);
        ASSERT_TRUE(validate_information_records(manifest, open, values[i], error)) << error;
        EXPECT_GT(values[i].results[0].total, 0u);
        RecordProperty(i == 0 ? "wizard_compressed_bytes" : "sorcerer_compressed_bytes", downloaded_bytes);
        RecordProperty(i == 0 ? "wizard_rows" : "sorcerer_rows", values[i].results[0].total);
        applied = accepted[i];
        applied.op = ViewInterestOp::applied;
        send_interest(i, applied);
        EXPECT_EQ(interest_reply(i).op, ViewInterestOp::applied);
    }
    EXPECT_EQ(authority.roots[0].pins, 4u);
    EXPECT_EQ(kernel::objects().object_count(), count);
    auto close = parents[0];
    close.op = ViewInterestOp::close;
    send_interest(0, close);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::closed);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::resync);
    EXPECT_EQ(interest_reply(0).op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    ASSERT_TRUE(validate_information_records(manifest, opens[1], values[1], error)) << error;
    ASSERT_TRUE(transport.sockets->CloseConnection(clients[1], 0, "Records complete", false));
    clients[1] = k_HSteamNetConnection_Invalid;
    await_peers(1);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}
} // namespace

TEST_F(CatalogViewTransport, BrowserRecordsReplaceChoicesAndKeepClientsIndependentAcrossReconnect)
{
    using namespace nw;
    using namespace nw::toolset;
    std::vector<smalls::ProfileRecordView> declarations;
    ASSERT_TRUE(kernel::runtime().profile_record_views(declarations, error)) << error;
    ASSERT_TRUE(register_view_information(areas.authority, 1, {}, error, declarations)) << error;
    ASSERT_TRUE(register_view_rule_catalogues(areas.authority, 1, error)) << error;
    auto native = Json::parse(std::ifstream{file});
    auto* creature = kernel::objects().load_file<Creature>("test_data/user/development/wizard_pm.utc");
    ASSERT_NE(creature, nullptr);
    Json actor;
    ASSERT_TRUE(serialize(creature, actor, SerializationProfile::instance));
    kernel::objects().destroy(creature->handle());
    native["creatures"].push_back(actor);
    const auto bytes = native.dump();
    std::ofstream{file} << bytes;
    catalog.resources[1].size = static_cast<uint32_t>(bytes.size());
    catalog.sources[1].modified = std::filesystem::last_write_time(file);
    const auto cache = std::filesystem::temp_directory_path() / ("rollnw-browser-records-" + server::detail::workspace_random_token());
    std::filesystem::create_directories(cache);
    const auto module = cache / "module.ifo.json";
    std::ofstream{module} << "{}";
    catalog.sources[0] = {module, std::filesystem::last_write_time(module)};
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    auto cleanup = scope_exit([&] {
        for (size_t i = 0; i < 2; ++i) {
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
        }
        std::filesystem::remove_all(cache);
    });
    const auto wait_for = [&](auto done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            for (size_t i = 0; i < 2; ++i) {
                if (!connections[i].sockets) { continue; }
                if (!pump_browser_connection(connections[i], sessions[i])) {
                    ADD_FAILURE() << sessions[i].diagnostic;
                    return false;
                }
                if (sessions[i].phase == BrowserPhase::finalize) { sessions[i].phase = BrowserPhase::ready; }
            }
            if (done()) { return true; }
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    };
    std::array<uint64_t, 2> metadata{}, rules{}, parents{}, selected{};
    std::array<ObjectHandle, 2> owners;
    const auto setup = [&](size_t i) {
        auto& session = sessions[i];
        auto& connection = connections[i];
        auto& views = connection.views;
        ASSERT_TRUE(start_browser_session(session, cache / std::to_string(i), error)) << error;
        ASSERT_TRUE(connect_browser(connection, session, transport.port, owner, error)) << error;
        ASSERT_TRUE(wait_for([&] { return session.phase == BrowserPhase::ready; }));
        ASSERT_TRUE(enable_browser_views(session, views, server::detail::network_time_ms(), error)) << error;
        ASSERT_TRUE(wait_for([&] { return views.discovered; }));
        ASSERT_TRUE(views.capabilities & read_information_views);
        ASSERT_TRUE(open_browser_information(session, views, server::detail::network_time_ms(), metadata[i], error)) << error;
        ASSERT_TRUE(wait_for([&] { return views.rows[12].phase == BrowserViewPhase::ready; }));
        ASSERT_TRUE(install_browser_views(views, {&metadata[i], 1}, server::detail::network_time_ms(), error)) << error;
        ASSERT_TRUE(wait_for([&] { return browser_information(views, metadata[i]); }));
        ASSERT_TRUE(open_browser_rule_catalogues(session, views, server::detail::network_time_ms(), rules[i], error)) << error;
        ASSERT_TRUE(wait_for([&] { return views.rows[18].phase == BrowserViewPhase::ready; }));
        ASSERT_TRUE(install_browser_views(views, {&rules[i], 1}, server::detail::network_time_ms(), error)) << error;
        ASSERT_TRUE(wait_for([&] { return browser_rule_catalogues(views, rules[i]); }));
        ASSERT_TRUE(open_browser_area(session, views, 2, false, server::detail::network_time_ms(), parents[i], error)) << error;
        ASSERT_TRUE(wait_for([&] { return views.rows[0].phase == BrowserViewPhase::ready; }));
        ASSERT_TRUE(install_browser_views(views, {&parents[i], 1}, server::detail::network_time_ms(), error)) << error;
        ASSERT_TRUE(wait_for([&] { return views.rows[0].phase == BrowserViewPhase::live; }));
        const auto& area = std::get<AreaViewSnapshot>(views.rows[0].snapshot).view;
        ASSERT_EQ(area.objects.size(), 1u);
        owners[i] = area.objects[0].object;
    };
    for (size_t i = 0; i < 2; ++i) {
        setup(i);
        ASSERT_FALSE(HasFatalFailure());
    }
    ASSERT_EQ(owners[0], owners[1]);
    const auto native_count = kernel::objects().object_count();
    const auto select = [&](size_t i, std::span<const InformationRecordSelection> selections) {
        auto& views = connections[i].views;
        ASSERT_TRUE(open_browser_records(sessions[i], views, parents[i], metadata[i], rules[i], selections,
            server::detail::network_time_ms(), selected[i], error))
            << error;
        ASSERT_TRUE(wait_for([&] {
            const auto row = std::ranges::find(views.rows, selected[i], &BrowserView::request);
            return row != views.rows.end() && row->phase == BrowserViewPhase::ready;
        }));
    };
    const auto install_records = [&](size_t i) {
        auto& views = connections[i].views;
        ASSERT_TRUE(install_browser_views(views, {&selected[i], 1}, server::detail::network_time_ms(), error)) << error;
        ASSERT_TRUE(wait_for([&] {
            const auto row = std::ranges::find(views.rows, selected[i], &BrowserView::request);
            return row != views.rows.end() && row->phase == BrowserViewPhase::live;
        }));
    };
    std::array<InformationRecordsView, 2> choices, values;
    for (size_t i = 0; i < 2; ++i) {
        auto& views = connections[i].views;
        const auto* manifest = browser_information(views, metadata[i]);
        ASSERT_NE(manifest, nullptr);
        const auto id = [&](std::string_view name) {
            const auto found = std::ranges::find(manifest->views, name, &PropsetInformationView::name);
            return found == manifest->views.end() ? 0u : uint32_t(found - manifest->views.begin() + 1);
        };
        const std::array requests{InformationRecordSelection{owners[i], id("creature_spell_classes"), 2, {}},
            InformationRecordSelection{owners[i], id("creature_spell_modifiers"), 2, {}}};
        select(i, requests);
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_TRUE(build_browser_record_values(views, selected[i], choices[i], error)) << error;
        ASSERT_EQ(choices[i].results.size(), 2u);
        ASSERT_GT(choices[i].results[0].total, 0u);
        ASSERT_GT(choices[i].results[1].total, 0u);
        install_records(i);
        ASSERT_FALSE(HasFatalFailure());
        const auto previous = selected[i];
        const InformationRecordSelection state{owners[i], id("creature_spell_rows"), 2,
            {choices[i].results[0].pages[0].integers[0], choices[i].results[1].pages[0].integers[0]}};
        select(i, {&state, 1});
        ASSERT_FALSE(HasFatalFailure());
        InformationRecordsView retained;
        ASSERT_TRUE(build_browser_record_values(views, previous, retained, error)) << error;
        EXPECT_EQ(retained, choices[i]);
        ASSERT_TRUE(build_browser_record_values(views, selected[i], values[i], error)) << error;
        EXPECT_EQ(values[i].catalogue_generation, 1u);
        EXPECT_GT(values[i].results[0].total, 128u);
        install_records(i);
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_EQ(kernel::objects().object_count(), native_count);
    }
    const auto former = selected[0];
    close_browser_connection(connections[0]);
    close_browser_session(sessions[0]);
    ASSERT_TRUE(wait_for([&] { return transport.connections.size() == 1; }));
    InformationRecordsView retained;
    EXPECT_FALSE(build_browser_record_values(connections[0].views, former, retained, error));
    ASSERT_TRUE(build_browser_record_values(connections[1].views, selected[1], retained, error)) << error;
    EXPECT_EQ(retained, values[1]);
    setup(0);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(owners[0], owners[1]);
    const auto selection = values[0].results[0].selection;
    select(0, {&selection, 1});
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(build_browser_record_values(connections[0].views, selected[0], retained, error)) << error;
    EXPECT_EQ(retained.results, values[0].results);
    install_records(0);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    ASSERT_TRUE(register_view_rule_catalogues(areas.authority, 2, error)) << error;
    ASSERT_TRUE(wait_for([&] {
        return connections[0].views.rows[18].phase == BrowserViewPhase::invalid
            && connections[1].views.rows[18].phase == BrowserViewPhase::invalid;
    }));
    for (size_t i = 0; i < 2; ++i) {
        const auto previous = retained;
        EXPECT_FALSE(build_browser_record_values(connections[i].views, selected[i], retained, error));
        EXPECT_EQ(retained, previous);
    }
}
