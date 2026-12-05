#include <nw/formats/Faction.hpp>
#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/profiles/nwn1/area_door_hooks.hpp>
#include <nw/profiles/nwn1/area_duplication.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/server/transport_gns.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_operations.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>

#include "../tools/client/area_tile_brush.hpp"
#include "../tools/client/browser_connection.hpp"
#include "../tools/client/browser_record_candidates.hpp"
#ifdef ROLLNW_TEST_CLIENT_SCENES
#include "../tools/client/browser_membership_assets.hpp"
#include "../tools/client/browser_preview_assets.hpp"
#endif
#include "../tools/client/browser_tile_edits.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <nowide/cstdlib.hpp>
#include <sqlite3.h>

#include <cstdlib>
#include <fstream>
#include <thread>

#ifndef _WIN32
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {
using namespace nw::server;
using Json = nlohmann::json;
namespace fs = std::filesystem;

nw::toolset::BrowserView& require_row(nw::toolset::BrowserView* value)
{
    if (!value) { throw std::runtime_error("Expected BrowserView row"); }
    return *value;
}

bool row_phase_is(const nw::toolset::BrowserView* value, nw::toolset::BrowserViewPhase phase) noexcept
{
    return value && value->phase == phase;
}

bool row_absent_or_phase(const nw::toolset::BrowserView* value, nw::toolset::BrowserViewPhase phase) noexcept
{
    return !value || value->phase == phase;
}

bool row_absent_or_closing_or_invalid(const nw::toolset::BrowserView* value) noexcept
{
    return !value || value->phase == nw::toolset::BrowserViewPhase::closing
        || value->phase == nw::toolset::BrowserViewPhase::invalid;
}

class WorkspaceTransport : public ::testing::Test {
protected:
    fs::path project;
    WorkspaceStore store;
    World world;
    Transport transport;
    BrowserCatalog catalog;
    AccessToken owner{};
    std::array<HSteamNetConnection, 2> clients{};
    std::array<WorkspaceReady, 2> ready;
    std::array<WorkspaceStreamMessage, 2> streams;
    std::string error;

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
        project = fs::temp_directory_path() / ("rollnw-streams-" + detail::workspace_random_token());
        write("rollnw.json", R"({"format":"rollnw.module","version":1,"module":"shared/module.ifo.json","roots":{"shared":"shared"}})");
        write("shared/module.ifo.json", "{}");
        write("shared/area.caf.json", "old area");
        ASSERT_TRUE(store.create(project, error)) << error;
        owner.fill(0x11);
        open_host(456);
    }
    void open_host(uint64_t incarnation, bool attach = true)
    {
        world = {};
        ASSERT_TRUE(initialize_world(world, incarnation, 2));
        catalog = {.world = incarnation, .resources = {{1, 2, nw::ResourceType::ifo, "module.ifo.json", "Module", "json", true}}};
        const auto seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        for (uint32_t i = 0; i < 64; ++i) {
            const auto port = static_cast<uint16_t>(20000 + (seed + uint64_t{i} * 1009) % 29000);
            if (open_browser_transport(transport, world, owner, catalog, port, error, {}, {})) { break; }
        }
        ASSERT_NE(transport.sockets, nullptr) << error;
        if (attach) { ASSERT_TRUE(attach_workspace_transport(transport, store, std::string(64, 'b'), error)) << error; }
    }
    void close_host()
    {
        if (transport.sockets) {
            for (auto& client : clients) {
                if (client != k_HSteamNetConnection_Invalid) { transport.sockets->CloseConnection(client, 0, "Test complete", false); }
                client = k_HSteamNetConnection_Invalid;
            }
        }
        close_transport(transport);
    }
    void TearDown() override
    {
        close_host();
        store.close();
        fs::remove_all(project);
    }
    void pump()
    {
        TransportStats stats;
        EXPECT_TRUE(pump_transport(transport, stats));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    void send(size_t client, std::string_view bytes)
    {
        ASSERT_EQ(transport.sockets->SendMessageToConnection(clients[client], bytes.data(), static_cast<uint32_t>(bytes.size()),
                      k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
            k_EResultOK);
    }
    void send_stream(size_t client, const WorkspaceStreamMessage& message)
    {
        std::string wire;
        ASSERT_TRUE(encode_workspace_streams(std::span{&message, 1}, std::span{&wire, 1}));
        send(client, wire);
    }
    std::string receive(size_t client)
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
        ADD_FAILURE() << "Timed out waiting for workspace response";
        return "{}";
    }
    Json response(size_t client) { return Json::parse(receive(client)); }
    void authenticate(size_t client)
    {
        SteamNetworkingIPAddr address;
        address.SetIPv4(0x7f000001, transport.port);
        clients[client] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
        ASSERT_NE(clients[client], k_HSteamNetConnection_Invalid);
        std::array<std::string, 1> token;
        ASSERT_TRUE(encode_access_tokens(std::span{&owner, 1}, token));
        send(client, Json{{"version", protocol_version}, {"kind", "hello"}, {"token", token[0]}}.dump());
        EXPECT_EQ(response(client)["kind"], "module_dependencies");
    }
    void dependencies(size_t client)
    {
        send(client, Json{{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", std::to_string(world.incarnation)}}.dump());
        EXPECT_EQ(response(client)["kind"], "browse_ready");
    }
    void connect(size_t client)
    {
        authenticate(client);
        dependencies(client);
        send_stream(client, {});
        const auto wire = receive(client);
        const std::string_view view{wire};
        ASSERT_TRUE(decode_workspace_readiness(std::span{&view, 1}, std::span{&ready[client], 1}));
        EXPECT_FALSE(ready[client].can_edit);
        EXPECT_EQ(ready[client].operations, 0u);
    }
    WorkspaceStreamMessage stream_reply(size_t client)
    {
        const auto wire = receive(client);
        const std::string_view view{wire};
        WorkspaceStreamMessage result;
        EXPECT_TRUE(decode_workspace_streams(std::span{&view, 1}, std::span{&result, 1}));
        return result;
    }
    void open_stream(size_t client)
    {
        send_stream(client, {WorkspaceStreamKind::open, ready[client].context});
        streams[client] = stream_reply(client);
        ASSERT_EQ(streams[client].status, WorkspaceStreamStatus::ok);
        ASSERT_GT(streams[client].stream, 0);
        ASSERT_EQ(streams[client].secret.size(), 64u);
    }
    void drop(size_t client)
    {
        const auto count = transport.connections.size();
        ASSERT_TRUE(transport.sockets->CloseConnection(clients[client], 0, "Reconnect test", false));
        clients[client] = k_HSteamNetConnection_Invalid;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (transport.connections.size() >= count && std::chrono::steady_clock::now() < deadline) {
            pump();
        }
        ASSERT_LT(transport.connections.size(), count);
    }
    WorkspaceEditRequest intent(size_t client)
    {
        WorkspaceEditRequest request;
        request.context = ready[client].context;
        request.stream = streams[client].stream;
        request.sequence = 1;
        nw::ObjectHandle object;
        object.id = nw::ObjectID{7};
        object.type = nw::ObjectType::area;
        object.version = 1;
        request.texts = {{object, WorkspaceTextField::area_name, 1, 0, false, true, "Changed"}};
        return request;
    }
    WorkspaceRequest identity(const WorkspaceEditRequest& request)
    {
        WorkspaceRequest result;
        EXPECT_TRUE(identify_workspace_requests(std::span{&request, 1}, std::span{&result, 1}));
        return result;
    }
    void save_receipt(const WorkspaceEditRequest& request)
    {
        // Simulate already-prepared bytes; no property authority is enabled here.
        WorkspaceCommit prepared;
        prepared.request = identity(request);
        prepared.changes = {{"shared/area.caf.json", detail::workspace_digest("old area"), "saved area"}};
        prepared.events = "test event";
        prepared.inverse = "test inverse";
        WorkspaceOutcome outcome;
        ASSERT_TRUE(store.commit_changes(std::span{&prepared, 1}, std::span{&outcome, 1}, error)) << error;
        ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
    }
    void query(size_t client, const WorkspaceRequest& key)
    {
        std::string wire;
        ASSERT_TRUE(encode_workspace_queries(std::span{&key, 1}, std::span{&wire, 1}));
        send(client, wire);
    }
    void acknowledge(size_t client, int64_t stream, int64_t sequence)
    {
        const WorkspaceOutcomeAcknowledgment ack{store.token(), {stream, sequence}};
        std::string wire;
        ASSERT_TRUE(encode_workspace_acknowledgments(std::span{&ack, 1}, std::span{&wire, 1}));
        send(client, wire);
    }
    int64_t sql(const char* query)
    {
        sqlite3* db = nullptr;
        EXPECT_EQ(sqlite3_open(nw::path_to_string(project / ".rollnw/workspace.sqlite3").c_str(), &db), SQLITE_OK);
        int64_t result = 0;
        const auto callback = [](void* output, int count, char** values, char**) {
            if (count && values[0]) { *static_cast<int64_t*>(output) = std::strtoll(values[0], nullptr, 10); }
            return 0;
        };
        EXPECT_EQ(sqlite3_exec(db, query, callback, &result, nullptr), SQLITE_OK);
        sqlite3_close(db);
        return result;
    }
};

TEST_F(WorkspaceTransport, DependenciesPrecedeDiscoveryAndLegacyBrowsingIsUnchanged)
{
    authenticate(0);
    send_stream(0, {});
    EXPECT_EQ(response(0)["status"], "unavailable");
    EXPECT_EQ(sql("SELECT count(*) FROM streams"), 0);
    dependencies(0);
    // A legacy client receives the catalog reply next, without workspace traffic.
    BrowserMessage request{.kind = BrowserMessageKind::catalog_request, .world = world.incarnation, .generation = 1, .request = 1};
    std::string wire;
    ASSERT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&wire, 1}));
    send(0, wire);
    EXPECT_EQ(response(0)["kind"], "browse_catalog");
    EXPECT_EQ(sql("SELECT count(*) FROM streams"), 0);
}

TEST_F(WorkspaceTransport, TwoClientsOwnIndependentStreamsAndForeignAccessRejects)
{
    connect(0);
    connect(1);
    open_stream(0);
    open_stream(1);
    ASSERT_NE(streams[0].stream, streams[1].stream);
    EXPECT_NE(streams[0].secret, streams[1].secret);
    const auto original = intent(0);
    save_receipt(original);
    const auto key = identity(original);
    query(1, key);
    EXPECT_EQ(response(1)["status"], "forbidden");
    acknowledge(1, streams[0].stream, 1);
    EXPECT_EQ(response(1)["status"], "forbidden");
    EXPECT_EQ(sql("SELECT sum(acknowledged) FROM streams"), 0);
    query(0, key);
    const auto receipt = response(0);
    EXPECT_EQ(receipt["result"]["status"], "committed");
    EXPECT_EQ(receipt["request"]["digest"].get<std::string>(), key.digest);
    acknowledge(0, streams[0].stream, 2);
    EXPECT_EQ(response(0)["status"], "rejected");
    EXPECT_EQ(sql("SELECT sum(acknowledged) FROM streams"), 0);
    acknowledge(0, streams[0].stream, 1);
    EXPECT_EQ(response(0)["kind"], "outcomes_applied");
    EXPECT_EQ(sql("SELECT sum(acknowledged) FROM streams"), 1);
}

TEST_F(WorkspaceTransport, ResumeRequiresSecretAndSingleLiveOwner)
{
    connect(0);
    connect(1);
    open_stream(0);
    WorkspaceStreamMessage resume{WorkspaceStreamKind::resume, ready[1].context, streams[0].stream, std::string(64, 'a')};
    send_stream(1, resume);
    EXPECT_EQ(stream_reply(1).status, WorkspaceStreamStatus::denied);
    resume.secret = streams[0].secret;
    send_stream(1, resume);
    auto reply = stream_reply(1);
    EXPECT_EQ(reply.status, WorkspaceStreamStatus::busy);
    EXPECT_TRUE(reply.secret.empty());
    drop(0);
    send_stream(1, resume);
    reply = stream_reply(1);
    EXPECT_EQ(reply.status, WorkspaceStreamStatus::ok);
    EXPECT_EQ(reply.stream, streams[0].stream);
    EXPECT_TRUE(reply.secret.empty());
    send_stream(1, {WorkspaceStreamKind::open, ready[1].context});
    EXPECT_EQ(stream_reply(1).status, WorkspaceStreamStatus::busy);
    EXPECT_EQ(sql("SELECT count(*) FROM streams"), 1);
}

TEST_F(WorkspaceTransport, RestartReconcilesOldIntentBeforeAnyNativeResolution)
{
    connect(0);
    open_stream(0);
    const auto original = intent(0);
    const auto secret = streams[0].secret;
    save_receipt(original);
    close_host();
    store.close();
    ASSERT_TRUE(store.open_if_present(project, error)) << error;
    ASSERT_EQ(store.pending_sequence(), 0);
    EXPECT_EQ(detail::read_workspace_file(project / "shared/area.caf.json", 1024), "saved area");
    owner.fill(0x22); // New local admission credential; stream proof is separate.
    open_host(999);
    connect(0);
    send_stream(0, {WorkspaceStreamKind::resume, ready[0].context, original.stream, secret});
    ASSERT_EQ(stream_reply(0).status, WorkspaceStreamStatus::ok);
    std::string wire;
    ASSERT_TRUE(encode_workspace_requests(std::span{&original, 1}, std::span{&wire, 1}));
    send(0, wire);
    auto reply = response(0);
    EXPECT_EQ(reply["result"]["status"], "committed");
    EXPECT_EQ(reply["result"]["commit"], "1");
    EXPECT_EQ(store.commit_sequence(), 1);
    auto changed = original;
    changed.context = ready[0].context;
    query(0, identity(changed));
    EXPECT_EQ(response(0)["status"], "rejected");
    changed.sequence = 2;
    query(0, identity(changed));
    EXPECT_EQ(response(0)["result"]["status"], "not_committed");
    ASSERT_TRUE(encode_workspace_requests(std::span{&changed, 1}, std::span{&wire, 1}));
    send(0, wire);
    EXPECT_EQ(response(0)["status"], "forbidden");
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_EQ(store.pending_sequence(), 0);
}

TEST_F(WorkspaceTransport, ContextMismatchAndWrongMessageDirectionDoNotCreateStreams)
{
    connect(0);
    for (int variation = 0; variation < 4; ++variation) {
        auto context = ready[0].context;
        if (variation == 0) { ++context.world; }
        if (variation == 1) { ++context.grant_generation; }
        if (variation == 2) { context.store_token[0] = context.store_token[0] == 'a' ? 'b' : 'a'; }
        if (variation == 3) { context.schema_digest[0] = 'c'; }
        send_stream(0, {WorkspaceStreamKind::open, context});
        EXPECT_EQ(response(0)["status"], "stale_grant");
    }
    send_stream(0, {WorkspaceStreamKind::resumed, ready[0].context, 1});
    EXPECT_EQ(response(0)["status"], "invalid_input");
    EXPECT_EQ(sql("SELECT count(*) FROM streams"), 0);
    open_stream(0);
}

TEST_F(WorkspaceTransport, ReconnectChangesGrantAndReleasesOnlyTheAttachment)
{
    connect(0);
    open_stream(0);
    const auto old = streams[0];
    drop(0);
    EXPECT_EQ(sql("SELECT count(*) FROM streams"), 1);
    connect(0);
    EXPECT_NE(old.context.grant_generation, ready[0].context.grant_generation);
    send_stream(0, {WorkspaceStreamKind::resume, old.context, old.stream, old.secret});
    EXPECT_EQ(response(0)["status"], "stale_grant");
    send_stream(0, {WorkspaceStreamKind::resume, ready[0].context, old.stream, old.secret});
    EXPECT_EQ(stream_reply(0).status, WorkspaceStreamStatus::ok);
}

TEST_F(WorkspaceTransport, GrantRevocationDisconnectsAndFreesTheStream)
{
    connect(0);
    open_stream(0);
    const auto old = streams[0];
    const auto slot = transport.connections[0].session_index;
    const uint32_t revoked = slot;
    Status result;
    ASSERT_TRUE(advance_session_generations(world, std::span{&revoked, 1}, std::span{&result, 1}));
    ASSERT_EQ(result, Status::ok);
    pump();
    EXPECT_TRUE(transport.connections.empty());
    EXPECT_EQ(sql("SELECT count(*) FROM streams"), 1);
    connect(1);
    send_stream(1, {WorkspaceStreamKind::resume, ready[1].context, old.stream, old.secret});
    EXPECT_EQ(stream_reply(1).status, WorkspaceStreamStatus::ok);
}

TEST_F(WorkspaceTransport, ServiceReplacementFencesTheTransport)
{
    connect(0);
    open_stream(0);
    nw::kernel::services().shutdown();
    nw::kernel::services().start();
    TransportStats stats;
    EXPECT_FALSE(pump_transport(transport, stats));
    EXPECT_TRUE(transport.connections.empty());
    EXPECT_EQ(sql("SELECT count(*) FROM streams"), 1);
}

TEST_F(WorkspaceTransport, HostsWithoutAttachedWorkspaceRemainReadOnly)
{
    close_host();
    open_host(789, false);
    authenticate(0);
    dependencies(0);
    send_stream(0, {});
    EXPECT_EQ(response(0)["status"], "unavailable");
    EXPECT_EQ(sql("SELECT count(*) FROM streams"), 0);
    EXPECT_FALSE(attach_workspace_transport(transport, store, std::string(64, 'b'), error));
}

TEST_F(WorkspaceTransport, ExpiredStreamCannotBeAcknowledgedOrResurrected)
{
    connect(0);
    open_stream(0);
    const auto saved = streams[0];
    const auto original = intent(0);
    save_receipt(original);
    ASSERT_TRUE(store.drain_pending_files(error));
    sql("UPDATE streams SET expires=1");
    acknowledge(0, saved.stream, 1);
    EXPECT_EQ(response(0)["status"], "rejected");
    EXPECT_EQ(sql("SELECT acknowledged FROM streams"), 0);
    query(0, identity(original));
    EXPECT_EQ(response(0)["result"]["status"], "expired");
    drop(0);
    connect(0);
    send_stream(0, {WorkspaceStreamKind::resume, ready[0].context, saved.stream, saved.secret});
    EXPECT_EQ(stream_reply(0).status, WorkspaceStreamStatus::denied);
    open_stream(0);
    EXPECT_GT(streams[0].stream, saved.stream);
    EXPECT_EQ(store.commit_sequence(), 1);
}

TEST_F(WorkspaceTransport, ForeignWorkspaceAndPendingFileReadsRejectWithoutExposure)
{
    connect(0);
    open_stream(0);
    const auto original = intent(0);
    save_receipt(original);
    auto foreign = identity(original);
    foreign.store_token[0] = foreign.store_token[0] == 'a' ? 'b' : 'a';
    query(0, foreign);
    const auto denied = response(0);
    EXPECT_EQ(denied["status"], "forbidden");
    EXPECT_FALSE(denied.contains("result"));
    BrowserMessage request{.kind = BrowserMessageKind::catalog_request, .world = world.incarnation, .generation = 1, .request = 1};
    std::string wire;
    ASSERT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&wire, 1}));
    send(0, wire);
    const auto retry_bytes = response(0).dump();
    const std::string_view retry_wire{retry_bytes};
    BrowserMessage retry;
    ASSERT_TRUE(decode_browser_messages(std::span{&retry_wire, 1}, std::span{&retry, 1}));
    EXPECT_EQ(retry.kind, BrowserMessageKind::resource_retry);
    EXPECT_EQ(retry.request, request.request);
    EXPECT_EQ(retry.previous_revision, request.content_revision);
    EXPECT_EQ(retry.content_revision, request.content_revision);
    EXPECT_EQ(detail::read_workspace_file(project / "shared/area.caf.json", 1024), "old area");
    ASSERT_TRUE(store.drain_pending_files(error));
    send(0, wire);
    EXPECT_EQ(response(0)["kind"], "browse_catalog");
}

TEST_F(WorkspaceTransport, MissingAdmissionAndClosedStorageCannotReleaseWorkspaceData)
{
    SteamNetworkingIPAddr address;
    address.SetIPv4(0x7f000001, transport.port);
    clients[0] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
    ASSERT_NE(clients[0], k_HSteamNetConnection_Invalid);
    send_stream(0, {});
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    SteamNetConnectionInfo_t info{};
    do {
        pump();
        ASSERT_TRUE(transport.sockets->GetConnectionInfo(clients[0], &info));
        if (info.m_eState == k_ESteamNetworkingConnectionState_ClosedByPeer) { break; }
    } while (std::chrono::steady_clock::now() < deadline);
    EXPECT_EQ(info.m_eState, k_ESteamNetworkingConnectionState_ClosedByPeer);
    EXPECT_EQ(sql("SELECT count(*) FROM streams"), 0);
    connect(1);
    open_stream(1);
    store.close();
    TransportStats stats;
    EXPECT_FALSE(pump_transport(transport, stats));
    EXPECT_TRUE(transport.connections.empty());
}

#ifndef _WIN32
// Process lifetime only; child execs the real headless host before doing work.
struct StartupChild {
    pid_t pid = -1;
    int status = 0;
    bool finished = false;
    bool running()
    {
        if (pid < 0 || finished) { return false; }
        finished = waitpid(pid, &status, WNOHANG) == pid;
        return !finished;
    }
    void stop()
    {
        if (!running()) { return; }
        kill(pid, SIGTERM);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (running() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (running()) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            finished = true;
        }
    }
    ~StartupChild() { stop(); }
};

class WorkspaceStartup : public WorkspaceTransport {
protected:
    nw::toolset::BrowserSession browser_session;
    nw::toolset::BrowserConnection browser_connection;
    fs::path cache;
    fs::path stdlib = fs::path{ROLLNW_TEST_SOURCE_DIR} / "lib/nw/smalls/scripts";
    std::string profile = "nwn1";
    void check_inventory_recovery(bool wait_for_checkpoint);
    enum class CreatureRecovery { feats,
        class_level,
        class_replacement };
    void check_creature_field_recovery(CreatureRecovery mode);
    void check_two_client_creature_edits(bool classes);
    void check_destructive_terrain(bool erase);
    void check_duplicate_placements(bool mixed);

    void SetUp() override
    {
        WorkspaceTransport::SetUp();
        close_host();
        store.close();
        fs::remove(project / "shared/area.caf.json");
        nw::Gff factions{fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/modules/module_as_dir/Repute.fac"};
        ASSERT_TRUE(factions.valid());
        write("shared/repute.fac.json", nw::Faction{factions}.to_json().dump());
    }
    void TearDown() override
    {
        nw::toolset::close_browser_connection(browser_connection);
        nw::toolset::close_browser_session(browser_session);
        if (!cache.empty()) { fs::remove_all(cache); }
        WorkspaceTransport::TearDown();
    }
    std::string module_bytes(bool missing_dependency)
    {
        nw::Gff archive{fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/scratch/module.ifo"};
        EXPECT_TRUE(archive.valid());
        nw::Module module;
        EXPECT_TRUE(nw::deserialize(&module, archive.toplevel()));
        module.areas = nw::Vector<nw::Resref>{};
        module.entry_area = {};
        module.haks.clear();
        if (missing_dependency) { module.haks.push_back("missing_startup"); }
        module.tlk.clear();
        Json native;
        EXPECT_TRUE(nw::Module::serialize(&module, native));
        return native.dump();
    }
    void start(StartupChild& child, const fs::path& config = {})
    {
        fs::create_directory(project / "user");
        fs::remove(project / "ready.json");
        std::vector<std::string> arguments{ROLLNW_SERVER_EXECUTABLE, "--module", nw::path_to_string(project),
            "--install", nw::path_to_string(nw::kernel::config().install_path()), "--user", nw::path_to_string(project / "user"),
            "--stdlib", nw::path_to_string(stdlib), "--profile", profile,
            "--port", "auto", "--ready-file", nw::path_to_string(project / "ready.json")};
        if (config.empty()) {
            arguments.push_back("--bypass-authentication");
        } else {
            arguments.insert(arguments.end(), {"--config", nw::path_to_string(config)});
        }
        std::vector<char*> argv;
        for (const auto& arg : arguments) {
            argv.push_back(const_cast<char*>(arg.c_str()));
        }
        argv.push_back(nullptr);
        const int log = ::open(nw::path_to_string(project / "host.log").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        ASSERT_GE(log, 0);
        child.pid = fork();
        if (child.pid == 0) {
            if (dup2(log, STDOUT_FILENO) < 0 || dup2(log, STDERR_FILENO) < 0) { _exit(126); }
            close(log);
            execv(argv[0], argv.data());
            _exit(127);
        }
        close(log);
        ASSERT_GT(child.pid, 0);
    }
    bool wait_ready(StartupChild& child)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (child.running() && !fs::exists(project / "ready.json") && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return child.running() && fs::exists(project / "ready.json");
    }
    void browse(const AccessToken& token = {})
    {
        cache = fs::temp_directory_path() / ("rollnw-stream-cache-" + detail::workspace_random_token());
        ASSERT_TRUE(nw::toolset::start_browser_session(browser_session, cache, error)) << error;
        const auto startup = Json::parse(detail::read_workspace_file(project / "ready.json", 1024));
        ASSERT_TRUE(nw::toolset::connect_browser(browser_connection, browser_session, startup.at("port").get<uint16_t>(), token, error)) << error;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (browser_session.phase != nw::toolset::BrowserPhase::finalize && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(nw::toolset::pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_EQ(browser_session.phase, nw::toolset::BrowserPhase::finalize);
        ASSERT_FALSE(browser_session.catalog.empty());
    }
    std::string exchange(std::string_view bytes)
    {
        if (!browser_connection.sockets) {
            ADD_FAILURE() << "Browser connection is unavailable";
            return "{}";
        }
        EXPECT_EQ(browser_connection.sockets->SendMessageToConnection(browser_connection.connection, bytes.data(),
                      static_cast<uint32_t>(bytes.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
            k_EResultOK);
        return receive();
    }
    std::string receive()
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            browser_connection.sockets->RunCallbacks();
            SteamNetworkingMessage_t* message = nullptr;
            if (browser_connection.sockets->ReceiveMessagesOnConnection(browser_connection.connection, &message, 1) == 1) {
                std::string result{static_cast<const char*>(message->m_pData), static_cast<size_t>(message->m_cbSize)};
                message->Release();
                return result;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while (std::chrono::steady_clock::now() < deadline);
        ADD_FAILURE() << "Timed out waiting for actual host";
        return "{}";
    }
};

TEST_F(WorkspaceStartup, ActualHostLazilyLoadsCatalogAreaThroughSharedViewProtocol)
{
    fs::remove_all(project / ".rollnw"); // Private fixture: prove browsing creates no database.
    write("shared/module.ifo.json", module_bytes(false));
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
    auto* root = nw::kernel::objects().make<nw::Area>();
    ASSERT_TRUE(nw::deserialize(root, are.toplevel(), git.toplevel(), gic.toplevel()));
    root->clear();
    root->width = root->height = 1;
    root->tiles.resize(1);
    Json native;
    nw::serialize(root, native);
    ASSERT_TRUE(native.is_object());
    nw::kernel::objects().destroy(root->handle());
    const auto bytes = native.dump();
    write("shared/selected.caf.json", bytes);
    native["tileset"] = "missing_tileset";
    write("shared/not_opened.caf.json", native.dump()); // Must not load at startup.
    StartupChild child;
    start(child);
    ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    browse();
    ASSERT_FALSE(HasFatalFailure());
    BrowserMessage request;
    request.world = browser_session.dependencies.world;
    request.generation = browser_session.generation;
    request.request = 1;
    request.kind = BrowserMessageKind::view_capabilities_request;
    std::string wire;
    ASSERT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&wire, 1}));
    // All supported families, including standalone roots; retired bits 2/128 stay absent.
    EXPECT_EQ(Json::parse(exchange(wire))["capabilities"], 16253);
    const auto found = std::ranges::find(browser_session.catalog, "selected.caf.json", &CatalogResource::path);
    ASSERT_NE(found, browser_session.catalog.end());
    for (const auto kind : {ViewKind::propset_manifest, ViewKind::module, ViewKind::area}) {
        if (kind == ViewKind::propset_manifest) {
            const ViewInterestMessage open{ViewInterestOp::open, {kind, {request.world, 0, 0}}, request.request};
            ASSERT_TRUE(encode_view_interests({&open, 1}, {&wire, 1}, error)) << error;
        } else {
            request.kind = kind == ViewKind::module ? BrowserMessageKind::module_open : BrowserMessageKind::area_open;
            request.resource = kind == ViewKind::area ? found->id : 0;
            ASSERT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&wire, 1}));
        }
        auto response = exchange(wire);
        std::string_view input = response;
        ViewInterestMessage accepted;
        ASSERT_TRUE(decode_view_interests(std::span{&input, 1}, std::span{&accepted, 1}, error)) << error;
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        EXPECT_EQ(accepted.request, request.request);
        ViewReceiveState receiver;
        ASSERT_TRUE(expect_view_receives(std::span{&accepted.key, 1}, std::span{&receiver, 1}, 100, error)) << error;
        ViewSnapshot snapshot;
        ViewTransferStatus status;
        response = receive();
        do {
            input = response;
            ViewTransferMessage part;
            ASSERT_TRUE(decode_view_transfers(std::span{&input, 1}, std::span{&part, 1}, error)) << error;
            ASSERT_TRUE(receive_view_parts(std::span{&receiver, 1}, std::span{&part, 1}, std::span{&snapshot, 1}, std::span{&status, 1}, 101));
            ViewTransferMessage next;
            ASSERT_TRUE(next_view_requests(std::span{&receiver, 1}, std::span{&next, 1}, std::span{&status, 1}, 102));
            ASSERT_TRUE(encode_view_transfers(std::span{&next, 1}, std::span{&wire, 1}, error));
            if (receiver.phase == ViewTransferPhase::complete) {
                ASSERT_EQ(browser_connection.sockets->SendMessageToConnection(browser_connection.connection, wire.data(),
                              static_cast<uint32_t>(wire.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
                    k_EResultOK);
                break;
            }
            response = exchange(wire);
        } while (receiver.phase == ViewTransferPhase::active);
        ASSERT_EQ(receiver.phase, ViewTransferPhase::complete);
        if (kind == ViewKind::propset_manifest) {
            ASSERT_TRUE(std::holds_alternative<PropsetManifestView>(snapshot));
            const auto& metadata = std::get<PropsetManifestView>(snapshot).manifest;
            ASSERT_FALSE(metadata.views.empty());
            const auto view = [&](std::string_view name) -> const PropsetInformationView& {
                const auto named_view = std::ranges::find(metadata.views, name, &PropsetInformationView::name);
                EXPECT_NE(named_view, metadata.views.end()) << name;
                return named_view == metadata.views.end() ? metadata.views.front() : *named_view;
            };
            EXPECT_EQ(view("creature_health").fields.size(), 4);
            EXPECT_EQ(view("creature_spell_classes").records.clients, 3);
            EXPECT_EQ(view("creature_spell_classes").records.columns.size(), 3);
            EXPECT_TRUE(view("creature_spell_classes").fields.empty());
            EXPECT_EQ(view("creature_spell_rows").records.parameters, (std::vector<std::string>{"class", "modifier"}));
            EXPECT_EQ(view("inventory_item").presentation_clients, 3);
            EXPECT_EQ(view("object_titles").records.parameters, (std::vector<std::string>{"language"}));
            ASSERT_EQ(view("object_titles").records.columns.size(), 1);
            EXPECT_EQ(view("object_titles").records.columns[0].name, "title");
            EXPECT_EQ(view("object_titles").records.clients, 3);
            EXPECT_EQ(view("authored_object_titles").records.clients, 2);
            EXPECT_EQ(view("authored_object_titles").records.parameters, (std::vector<std::string>{"language"}));
            EXPECT_EQ(view("authored_object_titles").records.columns, view("object_titles").records.columns);
            EXPECT_EQ(view("object_appearance").records.clients, 3);
            EXPECT_EQ(view("object_appearance").records.parameters, (std::vector<std::string>{"language"}));
            EXPECT_EQ(view("object_appearance").records.columns.size(), 6);
            EXPECT_EQ(view("creature_colors").records.clients, 3);
            EXPECT_EQ(view("creature_colors").records.columns.size(), 4);
            EXPECT_EQ(view("creature_body_parts").records.clients, 3);
            EXPECT_EQ(view("creature_body_parts").records.columns.size(), 3);
            EXPECT_EQ(view("creature_body_setup").records.clients, 3);
            ASSERT_EQ(view("creature_body_setup").records.columns.size(), 10);
            EXPECT_EQ(view("creature_body_setup").records.columns[2].extent, 3);
            EXPECT_EQ(view("creature_body_models").records.clients, 3);
            EXPECT_EQ(view("creature_body_models").records.columns.size(), 10);
            std::string encoded_metadata;
            ASSERT_TRUE(encode_propset_manifests({&metadata, 1}, {&encoded_metadata, 1}, error)) << error;
            RecordProperty("information_manifest_bytes", int(encoded_metadata.size()));
            EXPECT_EQ(metadata.generation, accepted.propset_generation);
            EXPECT_EQ(accepted.area, nw::ObjectHandle{});
        } else if (kind == ViewKind::module) {
            ASSERT_TRUE(std::holds_alternative<ModuleViewSnapshot>(snapshot));
            const auto& view = std::get<ModuleViewSnapshot>(snapshot);
            EXPECT_EQ(view.view.selection.object, accepted.module);
            EXPECT_EQ(accepted.module.type, nw::ObjectType::module);
            EXPECT_EQ(accepted.area, nw::ObjectHandle{});
            EXPECT_FALSE(view.name.empty());
            EXPECT_FALSE(view.view.rows.empty());
        } else {
            ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(snapshot));
            EXPECT_EQ(std::get<AreaViewSnapshot>(snapshot).view.area, accepted.area);
            EXPECT_EQ(std::get<AreaViewSnapshot>(snapshot).view.tiles.size(), 1u);
        }
        for (auto op : {ViewInterestOp::applied, ViewInterestOp::close}) {
            auto control = accepted;
            control.op = op;
            ASSERT_TRUE(encode_view_interests(std::span{&control, 1}, std::span{&wire, 1}, error));
            response = exchange(wire);
            input = response;
            ViewInterestMessage reply;
            ASSERT_TRUE(decode_view_interests(std::span{&input, 1}, std::span{&reply, 1}, error));
            EXPECT_EQ(reply.op, op == ViewInterestOp::close ? ViewInterestOp::closed : op);
        }
        ++request.request;
    }
    EXPECT_EQ(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024), bytes);
    EXPECT_FALSE(fs::exists(project / ".rollnw" / "workspace.sqlite3"));
    child.stop();
    EXPECT_TRUE(WIFEXITED(child.status));
    EXPECT_EQ(WEXITSTATUS(child.status), 0);
}

class WorkspaceSpatialStartup : public WorkspaceStartup, public ::testing::WithParamInterface<int> { };

TEST_P(WorkspaceSpatialStartup, ActualHostMovesRecoverAfterCrashAndCleanShutdown)
{
    using namespace nw::toolset;
    const int mode = GetParam();
    const bool spatial_updates = mode >= 4;
    const bool polygon = mode == 5;
    const auto selected_kind = polygon ? nw::ObjectType::trigger : nw::ObjectType::waypoint;
    const char* selected_collection = polygon ? "triggers" : "waypoints";
    const bool direct_points = mode > 0 && mode < 4;
    fs::remove_all(project / ".rollnw");
    write("shared/module.ifo.json", module_bytes(false));
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
    area->clear();
    area->width = area->height = 1;
    area->tiles.resize(1);
    if (polygon) {
        auto* trigger = nw::kernel::objects().make<nw::Trigger>();
        trigger->resref = nw::Resref{"moving"};
        area->triggers.push_back(trigger);
        ASSERT_TRUE(nw::kernel::objects().components().set_area(trigger->handle(), area->handle().id));
        const std::array points{glm::vec3{0, 0, 0}, glm::vec3{2, 0, 0}, glm::vec3{0, 2, 0}};
        ASSERT_TRUE(nw::kernel::objects().components().set_geometry(trigger->handle(), points));
    } else {
        auto* waypoint = nw::kernel::objects().make<nw::Waypoint>();
        waypoint->resref = nw::Resref{"moving"};
        area->waypoints.push_back(waypoint);
        ASSERT_TRUE(nw::kernel::objects().components().set_area(waypoint->handle(), area->handle().id));
    }
    auto* encounter = nw::kernel::objects().make<nw::Encounter>();
    encounter->resref = nw::Resref{"dependent"};
    area->encounters.push_back(encounter);
    ASSERT_TRUE(nw::kernel::objects().components().set_area(encounter->handle(), area->handle().id));
    std::vector<nw::ObjectSpawnPoint> spawns{{{1, 2, 0}, 0.5f}};
    if (mode == 2) { spawns.clear(); }
    ASSERT_TRUE(nw::kernel::objects().components().set_spawn_points(encounter->handle(), spawns));
    Json native;
    nw::serialize(area, native);
    nw::kernel::objects().destroy(area->handle());
    write("shared/selected.caf.json", native.dump());
    const auto now = [] { return detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << browser_connection.authoring.diagnostic << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    glm::vec3 expected{0.0f};
    auto expected_points = spawns;
    const auto point_json = [](const auto& points) {
        auto result = Json::array();
        for (const auto& point : points) {
            result.push_back({{"position", Json::array({point.position.x, point.position.y, point.position.z})},
                {"orientation", point.orientation}});
        }
        return result;
    };
    for (int restart = 0; restart < 3; ++restart) {
        SCOPED_TRACE(restart);
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        browse();
        ASSERT_FALSE(HasFatalFailure());
        browser_session.phase = BrowserPhase::ready;
        auto& views = browser_connection.views;
        ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
        await([&] { return views.discovered; });
        ASSERT_FALSE(HasFatalFailure());
        const auto found = std::ranges::find(browser_session.catalog, "selected.caf.json", &CatalogResource::path);
        ASSERT_NE(found, browser_session.catalog.end());
        uint64_t request = 0;
        ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), request, error, spatial_updates)) << error;
        const auto row = [&]() -> BrowserView* {
            const auto it = std::ranges::find(views.rows, request, &BrowserView::request);
            return it == views.rows.end() ? nullptr : &*it;
        };
        await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        const auto* snapshot = std::get_if<AreaViewSnapshot>(&require_row(row()).snapshot);
        ASSERT_NE(snapshot, nullptr);
        ASSERT_EQ(snapshot->view.objects.size(), 2u);
        const auto selected = std::ranges::find_if(snapshot->view.objects, [&](const auto& value) { return value.object.type == selected_kind; });
        const auto dependent = std::ranges::find_if(snapshot->view.objects, [](const auto& value) { return value.object.type == nw::ObjectType::encounter; });
        ASSERT_NE(selected, snapshot->view.objects.end());
        ASSERT_NE(dependent, snapshot->view.objects.end());
        const auto target = selected->object;
        if (polygon) {
            const auto shape = std::ranges::find(snapshot->view.toolset.objects,
                static_cast<uint32_t>(selected - snapshot->view.objects.begin()), &ViewToolsetObject::object);
            ASSERT_NE(shape, snapshot->view.toolset.objects.end());
            ASSERT_EQ(shape->points.count, 3u);
        }
        const auto retained_polygon_points = snapshot->view.toolset.points;
        const auto encounter_target = dependent->object;
        EXPECT_EQ(selected->position, expected);
        EXPECT_EQ(dependent->position, spatial_updates ? glm::vec3{0.0f} : expected);
        const auto geometry = std::ranges::find(snapshot->view.toolset.objects,
            static_cast<uint32_t>(dependent - snapshot->view.objects.begin()), &ViewToolsetObject::object);
        if (geometry == snapshot->view.toolset.objects.end()) {
            ASSERT_TRUE(expected_points.empty());
        } else {
            ASSERT_EQ(geometry->spawns.count, expected_points.size());
            ASSERT_LE(geometry->spawns.first, snapshot->view.toolset.spawns.size());
            ASSERT_LE(geometry->spawns.count, snapshot->view.toolset.spawns.size() - geometry->spawns.first);
            for (size_t i = 0; i < expected_points.size(); ++i) {
                EXPECT_EQ(snapshot->view.toolset.spawns[geometry->spawns.first + i], expected_points[i]);
            }
        }
        ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
        await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::live; });
        ASSERT_FALSE(HasFatalFailure());
        auto& authoring = browser_connection.authoring;
        ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, 1, now(), error)) << error;
        await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        WorkspaceCaptureQuery query;
        if (direct_points) {
            query.spawns = {encounter_target};
        } else {
            query.spatial = {{target, nw::ObjectSpatialField::position}};
            if (!spatial_updates) { query.spatial.push_back({encounter_target, nw::ObjectSpatialField::position}); }
        }
        ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
        if (direct_points) {
            EXPECT_TRUE(authoring.captured->assignments.spatial.empty());
            ASSERT_EQ(authoring.captured->assignments.spawns.size(), 1u);
            EXPECT_EQ(authoring.captured->assignments.spawns[0].expected, expected_points);
        } else {
            ASSERT_EQ(authoring.captured->assignments.spatial.size(), spatial_updates ? 1u : 2u);
            EXPECT_EQ(authoring.captured->assignments.spatial[0].expected, expected);
            if (!spatial_updates) { EXPECT_EQ(authoring.captured->assignments.spatial[1].expected, expected); }
            EXPECT_TRUE(authoring.captured->assignments.spawns.empty());
        }
        if (restart < 2) {
            const auto before_points = expected_points;
            const auto before_position = expected;
            WorkspaceIntent intent;
            intent.assignments = authoring.captured->assignments;
            if (mode >= 2 && !spatial_updates) {
                if (expected_points.empty()) {
                    expected_points.push_back({{3, 5, 0}, 0.75f});
                } else {
                    expected_points.clear();
                }
            } else if (!spatial_updates) {
                expected_points[0].position += glm::vec3{2, 3, 0};
                if (direct_points) { expected_points[0].orientation += 0.25f; }
            }
            if (direct_points) {
                intent.assignments.spawns[0].desired = expected_points;
            } else {
                expected += glm::vec3{2, 3, 0};
                intent.assignments.spatial[0].desired = expected;
                if (!spatial_updates) { intent.assignments.spatial[1].desired = expected; }
            }
            ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
            await([&] { return authoring.outcome && !authoring.acknowledgment; });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
            if (spatial_updates) {
                const auto subscription = require_row(row()).accepted.key.context.subscription;
                const auto index = static_cast<size_t>(row() - views.rows.data());
                await([&] { return row_phase_is(row(), BrowserViewPhase::invalid) || views.area_updates[index].phase == BrowserViewPhase::ready; });
                ASSERT_FALSE(HasFatalFailure());
                if (!restart) {
                    // UUID bootstrap changes the source before the first native
                    // edit; continuity cannot bridge that publication boundary.
                    EXPECT_EQ(row()->phase, BrowserViewPhase::invalid);
                } else {
                    const auto install_delta = [&](glm::vec3 position) {
                        ASSERT_EQ(views.area_updates[index].phase, BrowserViewPhase::ready);
                        const auto* delta = std::get_if<AreaSpatialDelta>(&views.area_updates[index].snapshot);
                        ASSERT_NE(delta, nullptr);
                        ASSERT_EQ(delta->objects.size(), 1u);
                        EXPECT_EQ(delta->objects[0].object, target);
                        EXPECT_EQ(delta->objects[0].position, position);
                        ASSERT_TRUE(install_browser_area_updates(views, {&request, 1}, now(), error)) << error;
                        await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::live; });
                        ASSERT_FALSE(HasFatalFailure());
                        EXPECT_EQ(require_row(row()).accepted.key.context.subscription, subscription);
                        const auto& installed = std::get<AreaViewSnapshot>(require_row(row()).snapshot);
                        const auto moved = std::ranges::find(installed.view.objects, target, &ViewObject::object);
                        ASSERT_NE(moved, installed.view.objects.end());
                        EXPECT_EQ(moved->position, position);
                        EXPECT_EQ(installed.view.toolset.points, retained_polygon_points);
                    };
                    install_delta(expected);
                    ASSERT_FALSE(HasFatalFailure());
                    for (bool redo : {false, true}) {
                        ASSERT_TRUE(submit_browser_history(authoring, redo, now(), error)) << error;
                        await([&] { return authoring.outcome && !authoring.acknowledgment; });
                        ASSERT_FALSE(HasFatalFailure());
                        ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
                        await([&] { return views.area_updates[index].phase == BrowserViewPhase::ready; });
                        ASSERT_FALSE(HasFatalFailure());
                        install_delta(redo ? expected : before_position);
                        ASSERT_FALSE(HasFatalFailure());
                    }
                    EXPECT_FALSE(browser_session.complete[found->id - 1]);
                    EXPECT_FALSE(fs::exists(browser_session.resources_path / found->path));
                }
            }
            if (mode >= 2 && !spatial_updates) {
                // An accepted edit invalidates its area grant until a current view is installed.
                ASSERT_TRUE(submit_browser_history(authoring, false, now(), error)) << error;
                await([&] { return authoring.outcome && !authoring.acknowledgment; });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::rejected);
                ASSERT_EQ(authoring.history.size(), 1u);
                EXPECT_EQ(authoring.history.front().phase, ObjectHistoryPhase::applied);
                for (const bool redo : {false, true}) {
                    ASSERT_TRUE(close_browser_views(views, {&request, 1}, now(), error)) << error;
                    ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), request, error)) << error;
                    await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::ready; });
                    ASSERT_FALSE(HasFatalFailure());
                    ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
                    await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::live; });
                    ASSERT_FALSE(HasFatalFailure());
                    ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
                    await([&] { return authoring.captured.has_value(); });
                    ASSERT_FALSE(HasFatalFailure());
                    ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
                    ASSERT_EQ(authoring.captured->assignments.spawns.size(), 1u);
                    EXPECT_EQ(authoring.captured->assignments.spawns[0].expected, redo ? before_points : expected_points);
                    ASSERT_TRUE(submit_browser_history(authoring, redo, now(), error)) << error;
                    await([&] { return authoring.outcome && !authoring.acknowledgment; });
                    ASSERT_FALSE(HasFatalFailure());
                    ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
                    EXPECT_EQ(authoring.history.front().phase, redo ? ObjectHistoryPhase::applied : ObjectHistoryPhase::undone);
                }
            }
        }
        close_browser_connection(browser_connection);
        close_browser_session(browser_session);
        browser_connection.authoring = {};
        fs::remove_all(cache);
        if (!restart) {
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            ASSERT_TRUE(WIFSIGNALED(child.status));
            const auto disk = Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024));
            EXPECT_EQ(disk[selected_collection][0]["components"]["location"]["position"], (Json::array({0.0f, 0.0f, 0.0f})));
            EXPECT_EQ(disk["encounters"][0]["components"]["location"]["position"], (Json::array({0.0f, 0.0f, 0.0f})));
            EXPECT_EQ(disk["encounters"][0]["components"]["spawn_points"], point_json(spawns));
        } else {
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            ASSERT_EQ(WEXITSTATUS(child.status), 0);
            const auto disk = Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024));
            EXPECT_EQ(disk[selected_collection][0]["components"]["location"]["position"], (Json::array({expected.x, expected.y, expected.z})));
            EXPECT_EQ(disk["encounters"][0]["components"]["location"]["position"],
                spatial_updates ? Json::array({0.0f, 0.0f, 0.0f}) : Json::array({expected.x, expected.y, expected.z}));
            EXPECT_EQ(disk["encounters"][0]["components"]["spawn_points"], point_json(expected_points));
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Production, WorkspaceSpatialStartup, ::testing::Values(0, 1, 2, 3, 4, 5));

class WorkspaceEditingStartup : public WorkspaceStartup, public ::testing::WithParamInterface<int> { };

TEST_P(WorkspaceEditingStartup, ActualHostEditsAndRecovers)
{
    using namespace nw::toolset;
    const int mode = GetParam();
    {
        struct Control {
            const char* schema;
            const char* field;
            const char* fixture;
            int maximum;
        };
        const std::array extra_controls{
            Control{"nwn1.propsets.PlaceableState", "useable", "arrowcorpse001.utp", 1},
            Control{"nwn1.propsets.PlaceableState", "static", "arrowcorpse001.utp", 1},
            Control{"nwn1.propsets.PlaceableState", "has_inventory", "arrowcorpse001.utp", 1},
            Control{"nwn1.propsets.WaypointState", "map_note_enabled", "wp_behexit001.utw", 1},
            Control{"nwn1.propsets.WaypointState", "has_map_note", "wp_behexit001.utw", 1},
            Control{"nwn1.propsets.TriggerState", "is_trapped", "newtransition001.utt", 1},
            Control{"nwn1.propsets.TriggerState", "trap_detect_dc", "newtransition001.utt", 250},
            Control{"nwn1.propsets.TriggerState", "trap_disarm_dc", "newtransition001.utt", 250},
            Control{"nwn1.propsets.SoundState", "active", "blue_bell.uts", 1},
            Control{"nwn1.propsets.SoundState", "continuous", "blue_bell.uts", 1},
            Control{"nwn1.propsets.SoundState", "looping", "blue_bell.uts", 1},
            Control{"nwn1.propsets.SoundState", "random", "blue_bell.uts", 1},
            Control{"nwn1.propsets.SoundState", "volume", "blue_bell.uts", 127},
            Control{"nwn1.propsets.DoorState", "open_state", "door_ttr_002.utd", 2},
            Control{"nwn1.propsets.EncounterState", "active", "boundelementallo.ute", 1},
            Control{"nwn1.propsets.EncounterState", "player_only", "boundelementallo.ute", 1},
            Control{"nwn1.propsets.EncounterState", "reset", "boundelementallo.ute", 1},
            Control{"nwn1.propsets.EncounterState", "creatures_max", "boundelementallo.ute", INT32_MAX},
            Control{"nwn1.propsets.EncounterState", "creatures_recommended", "boundelementallo.ute", INT32_MAX},
            Control{"nwn1.propsets.EncounterState", "respawns", "boundelementallo.ute", INT32_MAX},
            Control{"nwn1.propsets.EncounterState", "reset_time", "boundelementallo.ute", INT32_MAX},
            Control{"nwn1.propsets.ItemStats", "cost_additional", "cloth028.uti", INT32_MAX},
            Control{"nwn1.propsets.CreatureStats", "save_fort", "pl_agent_001.utc", 32767},
            Control{"nwn1.propsets.CreatureStats", "save_reflex", "pl_agent_001.utc", 32767},
            Control{"nwn1.propsets.CreatureStats", "save_will", "pl_agent_001.utc", 32767},
            Control{"nwn1.propsets.CreatureStats", "disarmable", "pl_agent_001.utc", 1},
            Control{"nwn1.propsets.CreatureStats", "immortal", "pl_agent_001.utc", 1},
            Control{"nwn1.propsets.CreatureStats", "lootable", "pl_agent_001.utc", 1},
            Control{"nwn1.propsets.CreatureStats", "chunk_death", "pl_agent_001.utc", 1},
            Control{"nwn1.propsets.CreatureStats", "plot", "pl_agent_001.utc", 1},
            Control{"nwn1.propsets.SoundState", "priority", "blue_bell.uts", 255},
            Control{"nwn1.propsets.SoundState", "interval", "blue_bell.uts", INT32_MAX},
            Control{"nwn1.propsets.SoundState", "interval_variation", "blue_bell.uts", INT32_MAX},
            Control{"nwn1.propsets.StoreState", "blackmarket", "storethief002.utm", 1}};
        const bool plain = mode == 53 || mode == 54;
        const auto* extra = mode >= 32 && !plain ? &extra_controls.at(mode >= 55 ? mode - 34 : mode - 32) : nullptr;
        const bool standalone = mode != 0;
        const bool description = mode == 2;
        const bool scalar = mode >= 3 && !plain;
        const bool integer = mode == 4 || (mode >= 10 && mode < 18);
        const bool placeable = mode >= 18 && mode < 26;
        const bool creature = mode >= 26 && mode < 32;
        const uint32_t element = creature ? mode - 26 : 0;
        const auto scalar_schema = extra ? extra->schema : creature ? "nwn1.propsets.CreatureStats"
            : placeable                                             ? "nwn1.propsets.PlaceableState"
            : integer                                               ? "nwn1.propsets.DoorState"
                                                                    : "nwn1.propsets.ItemStats";
        const std::array lock_fields{"lockable", "locked", "key_required", "lock_dc", "unlock_dc", "is_trapped", "trap_detect_dc", "trap_disarm_dc"};
        const std::array scalar_fields{"plot", "save_fort", "stack_size", "charges", "identified", "cursed", "stolen"};
        const auto scalar_field = extra ? extra->field : creature ? "abilities"
            : mode >= 10                                          ? lock_fields[(mode - 10) % 8]
            : scalar                                              ? scalar_fields[mode - 3]
                                                                  : "plot";
        const int initial = mode == 51 ? -1 : mode == 5 ? 1
                                                        : 0;
        const bool dc = mode >= 10 && std::string_view{scalar_field}.ends_with("_dc");
        const int desired = extra ? extra->maximum : creature ? 42
            : mode == 4                                       ? 42
            : dc                                              ? 250
            : mode == 5                                       ? 65535
            : mode == 6                                       ? 255
                                                              : 1;
        const int invalid_value = mode >= 64 ? (mode == 64 ? 256 : mode == 67 ? 2
                                                                              : -1)
            : mode >= 56                     ? (mode <= 58 ? -32769 : 2)
            : mode >= 49                     ? (mode == 51 ? -2 : -1)
            : extra                          ? extra->maximum + 1
            : creature                       ? 256
            : mode == 4 || dc                ? 251
            : mode == 5                      ? 0
            : mode == 6                      ? 256
                                             : 2;
        fs::remove_all(project / ".rollnw");
        write("shared/module.ifo.json", module_bytes(false));
        const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
        nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
        auto* area = nw::kernel::objects().make<nw::Area>();
        ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
        area->clear();
        area->width = area->height = 1;
        area->tiles.resize(1);
        area->name = nw::LocString{};
        area->name.add(nw::LanguageID::english, "Before live edit");
        Json native;
        nw::serialize(area, native);
        nw::kernel::objects().destroy(area->handle());
        const auto untouched_source = native.dump();
        write("shared/untouched.caf.json", untouched_source);
        if (standalone && !integer && !placeable && !creature && !extra) {
            auto* item = nw::kernel::objects().load_file<nw::Item>(base / "cloth028.uti");
            ASSERT_NE(item, nullptr);
            item->resref = nw::Resref{"selected"};
            item->name = nw::LocString{};
            item->name.add(nw::LanguageID::english, "Before live edit");
            auto* contents = nw::kernel::objects().load_file<nw::Item>(base / "cloth028.uti");
            ASSERT_NE(contents, nullptr);
            contents->resref = nw::Resref{"contents"};
            Json referenced;
            ASSERT_TRUE(nw::object_to_component_propset_json(contents, referenced, &nw::kernel::runtime(), nw::SerializationProfile::blueprint));
            write("shared/contents.uti.json", referenced.dump());
            item->inventory().items.push_back({false, 0, 0, contents->handle()});
            ASSERT_TRUE(nw::object_to_component_propset_json(item, native, &nw::kernel::runtime(), nw::SerializationProfile::blueprint));
            nw::kernel::objects().destroy(item->handle());
        }
        if (integer) {
            auto* door = nw::kernel::objects().load_file<nw::Door>(base / "door_ttr_002.utd");
            ASSERT_NE(door, nullptr);
            door->resref = nw::Resref{"selected"};
            door->name = nw::LocString{};
            door->name.add(nw::LanguageID::english, "Before live edit");
            ASSERT_TRUE(nw::object_to_component_propset_json(door, native, &nw::kernel::runtime(), nw::SerializationProfile::blueprint));
            nw::kernel::objects().destroy(door->handle());
        }
        if (placeable) {
            auto* object = nw::kernel::objects().load_file<nw::Placeable>(base / "arrowcorpse001.utp");
            ASSERT_NE(object, nullptr);
            object->resref = nw::Resref{"selected"};
            object->name = nw::LocString{};
            object->name.add(nw::LanguageID::english, "Before live edit");
            ASSERT_TRUE(nw::object_to_component_propset_json(object, native, &nw::kernel::runtime(), nw::SerializationProfile::blueprint));
            nw::kernel::objects().destroy(object->handle());
        }
        if (creature) {
            auto* object = nw::kernel::objects().make<nw::Creature>();
            ASSERT_NE(object, nullptr);
            object->resref = nw::Resref{"selected"};
            object->name = nw::LocString{};
            object->name.add(nw::LanguageID::english, "Before live edit");
            ASSERT_TRUE(nw::object_to_component_propset_json(object, native, &nw::kernel::runtime(), nw::SerializationProfile::blueprint));
            nw::kernel::objects().destroy(object->handle());
        }
        if (extra) {
            nw::ObjectBase* object = nullptr;
            if (mode == 67) {
                object = nw::kernel::objects().make<nw::Store>();
            } else if (mode >= 64) {
                object = nw::kernel::objects().load_file<nw::Sound>(base / extra->fixture);
            } else if (mode >= 56) {
                // Match the ability fixture: scalar recovery needs no custom inventory resources.
                object = nw::kernel::objects().make<nw::Creature>();
            } else if (mode == 55) {
                object = nw::kernel::objects().load_file<nw::Item>(base / extra->fixture);
            } else if (mode >= 46) {
                object = nw::kernel::objects().load_file<nw::Encounter>(base / extra->fixture);
            } else if (mode == 45) {
                object = nw::kernel::objects().load_file<nw::Door>(base / extra->fixture);
            } else if (mode < 35) {
                object = nw::kernel::objects().load_file<nw::Placeable>(base / extra->fixture);
            } else if (mode < 37) {
                object = nw::kernel::objects().load_file<nw::Waypoint>(base / extra->fixture);
            } else if (mode < 40) {
                object = nw::kernel::objects().load_file<nw::Trigger>(base / extra->fixture);
            } else {
                object = nw::kernel::objects().load_file<nw::Sound>(base / extra->fixture);
            }
            ASSERT_NE(object, nullptr);
            object->resref = nw::Resref{"selected"};
            object->name = nw::LocString{};
            object->name.add(nw::LanguageID::english, "Before live edit");
            ASSERT_TRUE(nw::object_to_component_propset_json(object, native, &nw::kernel::runtime(), nw::SerializationProfile::blueprint));
            nw::kernel::objects().destroy(object->handle());
        }
        if (description) {
            native["nwn1.propsets.ItemDescriptor"]["description"] = native["object"]["name"];
        }
        if (creature) {
            native[scalar_schema][scalar_field][element] = initial;
        } else if (scalar) {
            native[scalar_schema][scalar_field] = initial;
        }
        if (plain) { native["object"][mode == 53 ? "tag" : "comment"] = "Before live edit"; }
        native["object"]["authoring_source_marker"] = "preserved";
        const std::string resource_path = extra ? "selected" + nw::path_to_string(fs::path{extra->fixture}.extension()) + ".json" : creature ? "selected.utc.json"
            : placeable                                                                                                                      ? "selected.utp.json"
            : integer                                                                                                                        ? "selected.utd.json"
            : standalone                                                                                                                     ? "selected.uti.json"
                                                                                                                                             : "selected.caf.json";
        write("shared/" + resource_path, native.dump());
        const auto now = [] { return nw::server::detail::network_time_ms(); };
        const auto await = [&](const auto& done) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!done() && std::chrono::steady_clock::now() < deadline) {
                ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            ASSERT_TRUE(done()) << browser_session.diagnostic << " " << browser_connection.authoring.diagnostic
                                << "\n"
                                << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        };
        for (int restart = 0; restart < 2; ++restart) {
            SCOPED_TRACE("mode=" + std::to_string(mode) + " restart=" + std::to_string(restart));
            StartupChild child;
            start(child);
            ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
            browse();
            ASSERT_FALSE(HasFatalFailure());
            // Headless consumer installs the received area data; no renderer/native
            // replica is constructed on the client.
            browser_session.phase = BrowserPhase::ready;
            auto& views = browser_connection.views;
            ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
            await([&] { return views.discovered; });
            ASSERT_FALSE(HasFatalFailure());
            const auto found = std::ranges::find(browser_session.catalog, resource_path, &CatalogResource::path);
            ASSERT_NE(found, browser_session.catalog.end());
            uint64_t request = 0;
            ASSERT_TRUE(standalone ? open_browser_object(browser_session, views, found->id, now(), request, error) : open_browser_area(browser_session, views, found->id, false, now(), request, error)) << error;
            const auto row = [&]() -> BrowserView* {
                const auto it = std::ranges::find(views.rows, request, &BrowserView::request);
                return it == views.rows.end() ? nullptr : &*it;
            };
            await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::ready; });
            ASSERT_FALSE(HasFatalFailure());
            const auto* received = row();
            ASSERT_NE(received, nullptr);
            const auto target = standalone ? received->accepted.object : received->accepted.area;
            ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
            await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::live; });
            ASSERT_FALSE(HasFatalFailure());
            const auto untouched = std::ranges::find(browser_session.catalog, "untouched.caf.json", &CatalogResource::path);
            ASSERT_NE(untouched, browser_session.catalog.end());
            uint64_t untouched_request = 0;

            const auto untouched_row = [&]() -> BrowserView* {
                const auto it = std::ranges::find(views.rows, untouched_request, &BrowserView::request);
                return it == views.rows.end() ? nullptr : &*it;
            };
            ViewContext untouched_context;
            nw::ObjectHandle untouched_owner;
            if (standalone) {
                ASSERT_TRUE(open_browser_area(browser_session, views, untouched->id, false, now(), untouched_request, error)) << error;
                await([&] { return row_phase_is(untouched_row(), BrowserViewPhase::ready); });
                ASSERT_FALSE(HasFatalFailure());
                const auto* installed = untouched_row();
                ASSERT_NE(installed, nullptr);
                untouched_context = installed->accepted.key.context;
                untouched_owner = installed->accepted.area;
                ASSERT_TRUE(install_browser_views(views, {&untouched_request, 1}, now(), error)) << error;
                await([&] { return row_phase_is(untouched_row(), BrowserViewPhase::live); });
                ASSERT_FALSE(HasFatalFailure());
            }
            if (!restart) { EXPECT_FALSE(fs::exists(project / ".rollnw/workspace.sqlite3")); }
            auto& authoring = browser_connection.authoring;
            ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, 1, now(), error)) << error;
            await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
            ASSERT_FALSE(HasFatalFailure());
            EXPECT_TRUE(fs::exists(project / ".rollnw/workspace.sqlite3"));
            WorkspaceCaptureQuery query{0, 0, 0, {}, {{target, description ? "nwn1.propsets.ItemDescriptor.description" : standalone ? "object_name"
                                                                                                                                     : "area_name",
                                                         0}}};
            if (plain) { query.texts = {{target, mode == 53 ? "object_tag" : "object_comment", plain_text_selector}}; }
            if (scalar) {
                auto& runtime = nw::kernel::runtime();
                std::vector<nw::smalls::PropsetViewDefinition> definitions;
                ASSERT_TRUE(runtime.profile_replication_views(definitions, error)) << error;
                std::vector<nw::smalls::PropsetAssignmentDefinition> assignments;
                ASSERT_TRUE(runtime.profile_propset_assignments(assignments, error)) << error;
                PropsetViewBindings compiled;
                ASSERT_TRUE(declare_propset_views(runtime, 1, 1, definitions, compiled, error, {}, assignments)) << error;
                const auto& schemas = compiled.fields().manifest().schemas;
                const auto schema = std::ranges::find(schemas, scalar_schema, &PropsetSchema::name);
                ASSERT_NE(schema, schemas.end());
                const auto field = std::ranges::find(schema->fields, scalar_field, &PropsetSchemaField::name);
                ASSERT_NE(field, schema->fields.end());
                query.texts.clear();
                query.primitives = {{{target, uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)}, element, 1}};
            }
            const auto captured_value = [&]() -> std::string {
                return plain ? authoring.captured->assignments.strings.at(0).expected : scalar ? std::to_string(authoring.captured->assignments.propsets.expected.integers.at(0))
                                                                                               : authoring.captured->assignments.localized.at(0).expected;
            };
            ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
            await([&] { return authoring.captured.has_value(); });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
            ASSERT_EQ(plain ? authoring.captured->assignments.strings.size() : scalar ? authoring.captured->assignments.propsets.fields.size()
                                                                                      : authoring.captured->assignments.localized.size(),
                1u);
            EXPECT_EQ(captured_value(), scalar ? std::to_string(restart ? desired : initial) : (restart ? "Saved by live client" : "Before live edit"));
            if (!restart && scalar) {
                WorkspaceIntent invalid;
                invalid.assignments = authoring.captured->assignments;
                invalid.assignments.propsets.desired.integers[0] = invalid_value;
                ASSERT_TRUE(submit_browser_intent(authoring, std::move(invalid), now(), error)) << error;
                await([&] { return authoring.outcome && !authoring.acknowledgment; });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::rejected);
                EXPECT_TRUE(authoring.history.empty());
                ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
                await([&] { return authoring.captured.has_value(); });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
                EXPECT_EQ(captured_value(), std::to_string(initial));
            }
            if (!restart) {
                WorkspaceIntent intent;
                intent.assignments = authoring.captured->assignments;
                if (plain) {
                    intent.assignments.strings[0].desired = "Saved by live client";
                } else if (scalar) {
                    intent.assignments.propsets.desired.integers[0] = desired;
                } else {
                    intent.assignments.localized[0].desired = "Saved by live client";
                }
                ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
                await([&] { return authoring.outcome && !authoring.acknowledgment; });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
            }
            if (!restart) {
                // A previous field capture must not bypass the invalidated Area scope.
                ASSERT_TRUE(submit_browser_history(authoring, false, now(), error)) << error;
                await([&] { return authoring.outcome && !authoring.acknowledgment; });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::rejected);
                ASSERT_EQ(authoring.history.size(), 1u);
                EXPECT_EQ(authoring.history.front().phase, ObjectHistoryPhase::applied);
                for (const bool redo : {false, true}) {
                    ASSERT_TRUE(close_browser_views(views, {&request, 1}, now(), error)) << error;
                    ASSERT_TRUE(standalone ? open_browser_object(browser_session, views, found->id, now(), request, error) : open_browser_area(browser_session, views, found->id, false, now(), request, error)) << error;
                    await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::ready; });
                    ASSERT_FALSE(HasFatalFailure());
                    ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
                    await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::live; });
                    ASSERT_FALSE(HasFatalFailure());
                    ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
                    await([&] { return authoring.captured.has_value(); });
                    ASSERT_FALSE(HasFatalFailure());
                    ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
                    ASSERT_EQ(plain ? authoring.captured->assignments.strings.size() : scalar ? authoring.captured->assignments.propsets.fields.size()
                                                                                              : authoring.captured->assignments.localized.size(),
                        1u);
                    EXPECT_EQ(captured_value(), scalar ? std::to_string(redo ? initial : desired) : (redo ? "Before live edit" : "Saved by live client"));
                    // The currently inspected slot is now StrRef, not the localized
                    // text slot in the recorded edit. History admission uses its
                    // server-owned effects, not the most recent capture grant.
                    auto reference_query = query;
                    reference_query.primitives.clear();
                    reference_query.texts = {{target, standalone ? "object_name" : "area_name", UINT32_MAX}};
                    ASSERT_TRUE(request_browser_capture(authoring, reference_query, now(), error)) << error;
                    await([&] { return authoring.captured.has_value(); });
                    ASSERT_FALSE(HasFatalFailure());
                    ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
                    ASSERT_EQ(authoring.captured->assignments.strrefs.size(), 1u);
                    EXPECT_TRUE(authoring.captured->assignments.localized.empty());
                    ASSERT_TRUE(submit_browser_history(authoring, redo, now(), error)) << error;
                    await([&] { return authoring.outcome && !authoring.acknowledgment; });
                    ASSERT_FALSE(HasFatalFailure());
                    ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
                    EXPECT_EQ(authoring.history.front().phase, redo ? ObjectHistoryPhase::applied : ObjectHistoryPhase::undone);
                }
            }
            if (standalone) {
                ASSERT_NE(untouched_row(), nullptr);
                EXPECT_EQ(untouched_row()->phase, BrowserViewPhase::live);
                EXPECT_EQ(untouched_row()->accepted.key.context, untouched_context);
                uint64_t inspect_request = 0;
                const nw::ObjectInspectionSelection inspect{untouched_owner};
                ASSERT_TRUE(open_browser_inspections(browser_session, views, untouched_request, {&inspect, 1}, now(), inspect_request, error)) << error;
                const auto inspection_row = [&]() -> BrowserView* {
                    const auto it = std::ranges::find(views.rows, inspect_request, &BrowserView::request);
                    return it == views.rows.end() ? nullptr : &*it;
                };
                await([&] { return row_phase_is(inspection_row(), BrowserViewPhase::ready); });
                ASSERT_FALSE(HasFatalFailure());
                EXPECT_EQ(inspection_row()->accepted.key.context.sequence, untouched_context.sequence);
                EXPECT_EQ(detail::read_workspace_file(project / "shared/untouched.caf.json", 1024 * 1024), untouched_source);
            }
            close_browser_connection(browser_connection);
            close_browser_session(browser_session);
            browser_connection.authoring = {};
            fs::remove_all(cache);
            if (standalone && !restart) {
                // Accepted compact edits must recover even without the clean-shutdown drain.
                ASSERT_EQ(kill(child.pid, SIGKILL), 0);
                ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
                child.finished = true;
                EXPECT_TRUE(WIFSIGNALED(child.status));
                EXPECT_NE(detail::read_workspace_file(project / "shared" / resource_path, 1024 * 1024).find("Before live edit"), std::string::npos);
            } else {
                child.stop();
                ASSERT_TRUE(WIFEXITED(child.status));
                ASSERT_EQ(WEXITSTATUS(child.status), 0) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
                const auto saved = detail::read_workspace_file(project / "shared" / resource_path, 1024 * 1024);
                if (!scalar) { EXPECT_NE(saved.find("Saved by live client"), std::string::npos); }
                EXPECT_NE(saved.find("authoring_source_marker"), std::string::npos);
                if (standalone) {
                    auto expected = native;
                    auto& text = description ? expected["nwn1.propsets.ItemDescriptor"]["description"] : expected["object"]["name"];
                    if (plain) {
                        expected["object"][mode == 53 ? "tag" : "comment"] = "Saved by live client";
                    } else if (creature) {
                        expected[scalar_schema][scalar_field][element] = desired;
                    } else if (scalar) {
                        expected[scalar_schema][scalar_field] = desired;
                    } else {
                        text["strings"][0]["string"] = "Saved by live client";
                    }
                    EXPECT_EQ(Json::parse(saved), expected); // Preserve references and every unrelated source field.
                }
            }
        }
        fs::remove(project / "shared" / resource_path);
    }
}

INSTANTIATE_TEST_SUITE_P(NativeFields, WorkspaceEditingStartup, ::testing::Range(0, 68));

TEST_F(WorkspaceStartup, ModuleTextBatchRecoversAfterHostCrashWithoutRewritingOtherFields)
{
    using namespace nw::toolset;
    auto native = Json::parse(module_bytes(false));
    native["name"] = {{"strref", UINT32_MAX}, {"strings", Json::array({{{"lang", 0}, {"string", "Before name"}}})}};
    native["description"] = {{"strref", UINT32_MAX}, {"strings", Json::array({{{"lang", 0}, {"string", "Before description"}}})}};
    native["authoring_source_marker"] = {{"preserve", Json::array({1, "two", nullptr})}};
    const auto before = native.dump();
    write("shared/module.ifo.json", before);
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << browser_session.diagnostic << " / " << browser_connection.authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    for (int restart = 0; restart < 2; ++restart) {
        SCOPED_TRACE(restart);
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        browse();
        ASSERT_FALSE(HasFatalFailure());
        browser_session.phase = BrowserPhase::ready;
        auto& views = browser_connection.views;
        ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
        await([&] { return views.discovered; });
        ASSERT_FALSE(HasFatalFailure());
        uint64_t request = 0;
        ASSERT_TRUE(open_browser_module(browser_session, views, nw::LanguageID::english, now(), request, error)) << error;
        const auto row = [&]() -> BrowserView* {
            const auto matched = std::ranges::find(views.rows, request, &BrowserView::request);
            return matched == views.rows.end() ? nullptr : &*matched;
        };
        await([&] { return row_phase_is(row(), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        const auto target = row()->accepted.module;
        ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
        await([&] { return row_phase_is(row(), BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());
        auto& authoring = browser_connection.authoring;
        ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, 1, now(), error)) << error;
        await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        WorkspaceCaptureQuery query;
        query.texts = {{target, "module_name", 0}, {target, "module_description", 0}};
        ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
        ASSERT_EQ(authoring.captured->assignments.localized.size(), 2u);
        EXPECT_EQ(authoring.captured->assignments.localized[0].expected, restart ? "Recovered name" : "Before name");
        EXPECT_EQ(authoring.captured->assignments.localized[1].expected, restart ? "Recovered description" : "Before description");
        if (!restart) {
            WorkspaceIntent intent;
            intent.assignments = authoring.captured->assignments;
            intent.assignments.localized[0].desired = "Recovered name";
            intent.assignments.localized[1].desired = "Recovered description";
            ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
            await([&] { return authoring.outcome && !authoring.acknowledgment; });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
        }
        close_browser_connection(browser_connection);
        close_browser_session(browser_session);
        browser_connection.authoring = {};
        fs::remove_all(cache);
        if (!restart) {
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            ASSERT_TRUE(WIFSIGNALED(child.status));
            EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", 1024 * 1024), before);
        } else {
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            ASSERT_EQ(WEXITSTATUS(child.status), 0);
            native["name"]["strings"][0]["string"] = "Recovered name";
            native["description"]["strings"][0]["string"] = "Recovered description";
            EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/module.ifo.json", 1024 * 1024)), native);
        }
    }
}

TEST_F(WorkspaceStartup, TwoModuleClientsKeepDisjointEditsAndPersonalUndoIndependent)
{
    using namespace nw::toolset;
    auto native = Json::parse(module_bytes(false));
    native["name"] = {{"strref", UINT32_MAX}, {"strings", Json::array({{{"lang", 0}, {"string", "Initial name"}}})}};
    native["description"] = {{"strref", UINT32_MAX}, {"strings", Json::array({{{"lang", 0}, {"string", "Initial description"}}})}};
    write("shared/module.ifo.json", native.dump());
    StartupChild child;
    start(child);
    ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    std::array<fs::path, 2> caches;
    const auto cleanup = create_scope_exit([&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
            if (!caches[i].empty()) { fs::remove_all(caches[i]); }
        }
    });
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            for (size_t i = 0; i < connections.size(); ++i) {
                ASSERT_TRUE(pump_browser_connection(connections[i], sessions[i])) << sessions[i].diagnostic;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << connections[0].authoring.diagnostic << " / " << connections[1].authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    const auto port = Json::parse(detail::read_workspace_file(project / "ready.json", 1024)).at("port").get<uint16_t>();
    for (size_t i = 0; i < connections.size(); ++i) {
        caches[i] = project / ("client-cache-" + std::to_string(i));
        ASSERT_TRUE(start_browser_session(sessions[i], caches[i], error)) << error;
        ASSERT_TRUE(connect_browser(connections[i], sessions[i], port, {}, error)) << error;
    }
    await([&] { return std::ranges::all_of(sessions, [](const auto& session) { return session.phase == BrowserPhase::finalize; }); });
    ASSERT_FALSE(HasFatalFailure());
    for (size_t i = 0; i < connections.size(); ++i) {
        sessions[i].phase = BrowserPhase::ready;
        ASSERT_TRUE(enable_browser_views(sessions[i], connections[i].views, now(), error)) << error;
    }
    await([&] { return connections[0].views.discovered && connections[1].views.discovered; });
    ASSERT_FALSE(HasFatalFailure());
    std::array<uint64_t, 2> requests{};
    const auto row = [&](size_t i) -> BrowserView* {
        auto& rows = connections[i].views.rows;
        const auto found = std::ranges::find(rows, requests[i], &BrowserView::request);
        return found == rows.end() ? nullptr : &*found;
    };
    const auto reopen = [&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            auto& views = connections[i].views;
            if (requests[i]) { ASSERT_TRUE(close_browser_views(views, {&requests[i], 1}, now(), error)) << error; }
            ASSERT_TRUE(open_browser_module(sessions[i], views, nw::LanguageID::english, now(), requests[i], error)) << error;
        }
        await([&] { return row_phase_is(row(0), BrowserViewPhase::ready) && row_phase_is(row(1), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        for (size_t i = 0; i < connections.size(); ++i) {
            ASSERT_TRUE(install_browser_views(connections[i].views, {&requests[i], 1}, now(), error)) << error;
        }
        await([&] { return row_phase_is(row(0), BrowserViewPhase::live) && row_phase_is(row(1), BrowserViewPhase::live); });
    };
    ASSERT_NO_FATAL_FAILURE(reopen());
    const auto target = require_row(row(0)).accepted.module;
    EXPECT_EQ(target, row(1)->accepted.module);
    for (size_t i = 0; i < connections.size(); ++i) {
        ASSERT_TRUE(begin_browser_authoring(connections[i].authoring, sessions[i].dependencies.world, 1, now(), error)) << error;
    }
    await([&] { return connections[0].authoring.phase == BrowserAuthoringPhase::ready && connections[1].authoring.phase == BrowserAuthoringPhase::ready; });
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_NE(connections[0].authoring.stream, connections[1].authoring.stream);
    WorkspaceCaptureQuery query;
    query.texts = {{target, "module_name", 0}, {target, "module_description", 0}};
    for (auto& connection : connections) {
        ASSERT_TRUE(request_browser_capture(connection.authoring, query, now(), error)) << error;
    }
    await([&] { return connections[0].authoring.captured && connections[1].authoring.captured; });
    ASSERT_FALSE(HasFatalFailure());
    for (const auto& connection : connections) {
        ASSERT_EQ(connection.authoring.captured->status, WorkspaceCaptureStatus::ready);
    }
    const auto baseline = connections[1].authoring.captured->assignments;
    const auto submit = [&](size_t peer, ObjectAssignmentBatch fields, WorkspaceOutcomeStatus expected) {
        WorkspaceIntent intent;
        intent.assignments = std::move(fields);
        auto& authoring = connections[peer].authoring;
        ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, expected) << authoring.diagnostic;
    };
    auto first = baseline;
    first.localized.resize(1);
    first.localized[0].desired = "First client's name";
    ASSERT_NO_FATAL_FAILURE(submit(0, first, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(reopen());
    auto second = baseline;
    second.localized.erase(second.localized.begin());
    second.localized[0].desired = "Second client's description";
    ASSERT_NO_FATAL_FAILURE(submit(1, second, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(reopen());
    for (bool redo : {false, true}) {
        auto& authoring = connections[0].authoring;
        ASSERT_TRUE(submit_browser_history(authoring, redo, now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
        ASSERT_NO_FATAL_FAILURE(reopen());
        ASSERT_TRUE(request_browser_capture(connections[1].authoring, query, now(), error)) << error;
        await([&] { return connections[1].authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        const auto& captured = *connections[1].authoring.captured;
        ASSERT_EQ(captured.status, WorkspaceCaptureStatus::ready);
        ASSERT_EQ(captured.assignments.localized.size(), 2u);
        EXPECT_EQ(captured.assignments.localized[0].expected, redo ? "First client's name" : "Initial name");
        EXPECT_EQ(captured.assignments.localized[1].expected, "Second client's description");
    }
    first.localized[0].desired = "Stale overwrite";
    ASSERT_NO_FATAL_FAILURE(submit(1, first, WorkspaceOutcomeStatus::rejected));
    for (auto& connection : connections) {
        close_browser_connection(connection);
    }
    child.stop();
    ASSERT_TRUE(WIFEXITED(child.status));
    ASSERT_EQ(WEXITSTATUS(child.status), 0);
    native["name"]["strings"][0]["string"] = "First client's name";
    native["description"]["strings"][0]["string"] = "Second client's description";
    EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/module.ifo.json", 1024 * 1024)), native);
}

TEST_F(WorkspaceStartup, TwoSoundClientsRejectPartialBatchesAndKeepPersonalUndoIndependent)
{
    using namespace nw::toolset;
    fs::remove_all(project / ".rollnw");
    write("shared/module.ifo.json", module_bytes(false));
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
    area->clear();
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->uuid = *uuids::uuid::from_string("11111111-1234-4234-8234-123456789abc");
    auto* sound = nw::kernel::objects().load_file<nw::Sound>(base / "blue_bell.uts");
    ASSERT_NE(sound, nullptr);
    sound->resref = nw::Resref{"selected"};
    sound->uuid = *uuids::uuid::from_string("22222222-1234-4234-8234-123456789abc");
    area->sounds.push_back(sound);
    ASSERT_TRUE(nw::kernel::objects().components().set_area(sound->handle(), area->handle().id));
    Json native;
    nw::serialize(area, native);
    nw::kernel::objects().destroy(area->handle());
    native["sounds"][0]["nwn1.propsets.SoundState"]["positional"] = 0;
    native["sounds"][0]["nwn1.propsets.SoundState"]["random_position"] = 0;
    native["sounds"][0]["nwn1.propsets.SoundState"]["volume"] = 0;
    write("shared/selected.caf.json", native.dump());
    StartupChild child;
    start(child);
    ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    std::array<fs::path, 2> caches;
    const auto cleanup = create_scope_exit([&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
            if (!caches[i].empty()) { fs::remove_all(caches[i]); }
        }
    });
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            for (size_t i = 0; i < connections.size(); ++i) {
                ASSERT_TRUE(pump_browser_connection(connections[i], sessions[i])) << sessions[i].diagnostic;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << connections[0].authoring.diagnostic << " / " << connections[1].authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    const auto port = Json::parse(detail::read_workspace_file(project / "ready.json", 1024)).at("port").get<uint16_t>();
    for (size_t i = 0; i < connections.size(); ++i) {
        caches[i] = project / ("client-cache-" + std::to_string(i));
        ASSERT_TRUE(start_browser_session(sessions[i], caches[i], error)) << error;
        ASSERT_TRUE(connect_browser(connections[i], sessions[i], port, {}, error)) << error;
    }
    await([&] { return std::ranges::all_of(sessions, [](const auto& session) { return session.phase == BrowserPhase::finalize; }); });
    ASSERT_FALSE(HasFatalFailure());
    for (size_t i = 0; i < connections.size(); ++i) {
        sessions[i].phase = BrowserPhase::ready;
        ASSERT_TRUE(enable_browser_views(sessions[i], connections[i].views, now(), error)) << error;
    }
    await([&] { return connections[0].views.discovered && connections[1].views.discovered; });
    ASSERT_FALSE(HasFatalFailure());
    std::array<uint64_t, 2> requests{};
    const auto row = [&](size_t i) -> BrowserView* {
        auto& rows = connections[i].views.rows;
        const auto found = std::ranges::find(rows, requests[i], &BrowserView::request);
        return found == rows.end() ? nullptr : &*found;
    };
    const auto roots_at_phase = [&](BrowserViewPhase phase) {
        for (size_t i = 0; i < connections.size(); ++i) {
            const auto* current = row(i);
            if (!current || current->phase != phase) { return false; }
        }
        return true;
    };
    const auto reopen = [&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            auto& views = connections[i].views;
            if (requests[i]) { ASSERT_TRUE(close_browser_views(views, {&requests[i], 1}, now(), error)) << error; }
            const auto resource = std::ranges::find(sessions[i].catalog, "selected.caf.json", &CatalogResource::path);
            ASSERT_NE(resource, sessions[i].catalog.end());
            ASSERT_TRUE(open_browser_area(sessions[i], views, resource->id, true, now(), requests[i], error)) << error;
        }
        await([&] { return roots_at_phase(BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        for (size_t i = 0; i < connections.size(); ++i) {
            ASSERT_TRUE(install_browser_views(connections[i].views, {&requests[i], 1}, now(), error)) << error;
        }
        await([&] { return roots_at_phase(BrowserViewPhase::live); });
    };
    ASSERT_NO_FATAL_FAILURE(reopen());
    const auto* first_row = row(0);
    const auto* second_row = row(1);
    ASSERT_NE(first_row, nullptr);
    ASSERT_NE(second_row, nullptr);
    const auto first_area = std::get<AreaViewSnapshot>(first_row->snapshot);
    const auto second_area = std::get<AreaViewSnapshot>(second_row->snapshot);
    ASSERT_EQ(first_area.view.objects.size(), 1u);
    ASSERT_EQ(second_area.view.objects.size(), 1u);
    const auto target = first_area.view.objects[0].object;
    EXPECT_EQ(target, second_area.view.objects[0].object);
    ASSERT_EQ(target.type, nw::ObjectType::sound);
    uint64_t manifest_request = 0;
    auto& metadata_views = connections[0].views;
    ASSERT_TRUE(open_browser_information(sessions[0], metadata_views, now(), manifest_request, error)) << error;
    const auto metadata_ready = [&](BrowserViewPhase phase) {
        const auto current = std::ranges::find(metadata_views.rows, manifest_request, &BrowserView::request);
        return current != metadata_views.rows.end() && current->phase == phase;
    };
    await([&] { return metadata_ready(BrowserViewPhase::ready); });
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(install_browser_views(metadata_views, {&manifest_request, 1}, now(), error)) << error;
    await([&] { return metadata_ready(BrowserViewPhase::live); });
    ASSERT_FALSE(HasFatalFailure());
    const auto* manifest = browser_information(metadata_views, manifest_request);
    ASSERT_NE(manifest, nullptr);
    const auto schema = std::ranges::find(manifest->schemas, "nwn1.propsets.SoundState", &PropsetSchema::name);
    ASSERT_NE(schema, manifest->schemas.end());
    WorkspaceCaptureQuery all;
    for (const auto name : {"positional", "random_position", "volume"}) {
        const auto field = std::ranges::find(schema->fields, name, &PropsetSchemaField::name);
        ASSERT_NE(field, schema->fields.end());
        all.primitives.push_back({{target, uint32_t(schema - manifest->schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)}, 0, 1});
    }
    WorkspaceCaptureQuery sound_resources;
    const auto resources_field = std::ranges::find(schema->fields, "sounds", &PropsetSchemaField::name);
    ASSERT_NE(resources_field, schema->fields.end());
    sound_resources.arrays.push_back({target, uint32_t(schema - manifest->schemas.begin() + 1),
        uint32_t(resources_field - schema->fields.begin() + 1)});
    for (size_t i = 0; i < connections.size(); ++i) {
        ASSERT_TRUE(begin_browser_authoring(connections[i].authoring, sessions[i].dependencies.world, manifest->generation, now(), error)) << error;
    }
    await([&] { return connections[0].authoring.phase == BrowserAuthoringPhase::ready && connections[1].authoring.phase == BrowserAuthoringPhase::ready; });
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_NE(connections[0].authoring.stream, connections[1].authoring.stream);
    WorkspaceCaptureQuery placement, volume;
    placement.primitives.assign(all.primitives.begin(), all.primitives.begin() + 2);
    volume.primitives.assign(all.primitives.begin() + 2, all.primitives.end());
    const auto capture = [&](size_t peer, const WorkspaceCaptureQuery& query, ObjectAssignmentBatch& output) {
        auto& authoring = connections[peer].authoring;
        ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
        output = authoring.captured->assignments;
    };
    const auto submit = [&](size_t peer, ObjectAssignmentBatch fields, WorkspaceOutcomeStatus expected) {
        WorkspaceIntent intent;
        intent.assignments = std::move(fields);
        auto& authoring = connections[peer].authoring;
        ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, expected) << authoring.diagnostic;
        ASSERT_NO_FATAL_FAILURE(reopen());
    };
    const auto history = [&](size_t peer, bool redo, WorkspaceOutcomeStatus expected) {
        auto& authoring = connections[peer].authoring;
        ASSERT_TRUE(submit_browser_history(authoring, redo, now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, expected) << authoring.diagnostic;
        ASSERT_NO_FATAL_FAILURE(reopen());
    };
    const auto check = [&](std::array<int32_t, 3> expected) {
        for (size_t peer = 0; peer < 2; ++peer) {
            ObjectAssignmentBatch result;
            ASSERT_NO_FATAL_FAILURE(capture(peer, all, result));
            ASSERT_EQ(result.propsets.expected.integers.size(), expected.size());
            for (size_t i = 0; i < expected.size(); ++i) {
                EXPECT_EQ(result.propsets.expected.integers[i], expected[i]) << "peer " << peer << " field " << i;
            }
        }
    };
    ObjectAssignmentBatch first, second;
    ASSERT_NO_FATAL_FAILURE(capture(0, placement, first));
    ASSERT_NO_FATAL_FAILURE(capture(1, volume, second));
    const auto baseline = first;
    first.propsets.desired.integers = {1, 0};
    ASSERT_NO_FATAL_FAILURE(submit(0, first, WorkspaceOutcomeStatus::committed));
    second.propsets.desired.integers = {64};
    ASSERT_NO_FATAL_FAILURE(submit(1, second, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(check({1, 0, 64}));
    ASSERT_NO_FATAL_FAILURE(history(0, false, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(check({0, 0, 64}));
    ASSERT_NO_FATAL_FAILURE(history(0, true, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(history(1, false, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(check({1, 0, 0}));
    ASSERT_NO_FATAL_FAILURE(history(1, true, WorkspaceOutcomeStatus::committed));
    auto stale = baseline;
    stale.propsets.desired.integers = {1, 1}; // Only positional is stale; random_position must not change.
    ASSERT_NO_FATAL_FAILURE(submit(1, stale, WorkspaceOutcomeStatus::rejected));
    ASSERT_NO_FATAL_FAILURE(check({1, 0, 64}));
    ObjectAssignmentBatch overlapping;
    ASSERT_NO_FATAL_FAILURE(capture(1, placement, overlapping));
    overlapping.propsets.desired.integers = {0, 0};
    ASSERT_NO_FATAL_FAILURE(submit(1, overlapping, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(history(0, false, WorkspaceOutcomeStatus::rejected));
    ASSERT_NO_FATAL_FAILURE(check({0, 0, 64}));
    ASSERT_NO_FATAL_FAILURE(history(1, false, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(check({1, 0, 64}));
    // A remote change-away-and-back does not refresh the first stream's guard.
    ASSERT_NO_FATAL_FAILURE(history(0, false, WorkspaceOutcomeStatus::rejected));
    ASSERT_NO_FATAL_FAILURE(check({1, 0, 64}));
    ObjectAssignmentBatch first_resources, stale_resources;
    ASSERT_NO_FATAL_FAILURE(capture(0, sound_resources, first_resources));
    ASSERT_NO_FATAL_FAILURE(capture(1, sound_resources, stale_resources));
    const auto original_resources = first_resources.arrays.expected.resources;
    const std::vector<std::string> appended{"as_cv_belltower1", "missing_audio", "as_cv_belltower1"};
    const auto check_resources = [&](const std::vector<std::string>& expected) {
        for (size_t peer = 0; peer < 2; ++peer) {
            ObjectAssignmentBatch result;
            ASSERT_NO_FATAL_FAILURE(capture(peer, sound_resources, result));
            EXPECT_EQ(result.arrays.expected.resources, expected) << "peer " << peer;
        }
    };
    first_resources.arrays.desired.resources = appended;
    first_resources.arrays.fields[0].after_count = uint32_t(appended.size());
    ASSERT_NO_FATAL_FAILURE(submit(0, first_resources, WorkspaceOutcomeStatus::committed));
    stale_resources.arrays.desired.resources = {"stale_audio"};
    stale_resources.arrays.fields[0].after_count = 1;
    ASSERT_NO_FATAL_FAILURE(submit(1, stale_resources, WorkspaceOutcomeStatus::rejected));
    ASSERT_NO_FATAL_FAILURE(check_resources(appended));
    ObjectAssignmentBatch independent_volume;
    ASSERT_NO_FATAL_FAILURE(capture(1, volume, independent_volume));
    independent_volume.propsets.desired.integers = {65};
    ASSERT_NO_FATAL_FAILURE(submit(1, independent_volume, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(history(0, false, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(check_resources(original_resources));
    ASSERT_NO_FATAL_FAILURE(check({1, 0, 65}));
    ASSERT_NO_FATAL_FAILURE(history(0, true, WorkspaceOutcomeStatus::committed));
    ObjectAssignmentBatch replacement;
    ASSERT_NO_FATAL_FAILURE(capture(1, sound_resources, replacement));
    replacement.arrays.desired.resources = {"other_audio"};
    replacement.arrays.fields[0].after_count = 1;
    ASSERT_NO_FATAL_FAILURE(submit(1, replacement, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(history(0, false, WorkspaceOutcomeStatus::rejected));
    ASSERT_NO_FATAL_FAILURE(check_resources({"other_audio"}));
    ASSERT_NO_FATAL_FAILURE(history(1, false, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(check_resources(appended));
    for (auto& connection : connections) {
        close_browser_connection(connection);
    }
    child.stop();
    ASSERT_TRUE(WIFEXITED(child.status));
    ASSERT_EQ(WEXITSTATUS(child.status), 0);
    native["sounds"][0]["nwn1.propsets.SoundState"]["positional"] = 1;
    native["sounds"][0]["nwn1.propsets.SoundState"]["volume"] = 65;
    native["sounds"][0]["nwn1.propsets.SoundState"]["sounds"] = appended;
    EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024)), native);
}

TEST_F(WorkspaceStartup, ActualHostRecoversBeforeDependencyLoadingAndReadiness)
{
    const auto before = module_bytes(true), after = module_bytes(false);
    write("shared/module.ifo.json", before);
    ASSERT_TRUE(store.open(project, error)) << error;
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const WorkspaceStreamGrant grant{"local-owner", now};
    WorkspaceStream stream;
    ASSERT_TRUE(store.create_streams(std::span{&grant, 1}, std::span{&stream, 1}, error));
    WorkspaceCommit prepared;
    prepared.request = {store.token(), stream.number, 1, detail::workspace_digest("startup recovery fixture")};
    prepared.changes = {{"shared/module.ifo.json", detail::workspace_digest(before), after}};
    prepared.events = "startup fixture event";
    prepared.inverse = "startup fixture inverse";
    WorkspaceOutcome saved;
    ASSERT_TRUE(store.commit_changes(std::span{&prepared, 1}, std::span{&saved, 1}, error)) << error;
    ASSERT_EQ(saved.status, WorkspaceOutcomeStatus::committed);
    store.close();
    StartupChild child;
    start(child);
    ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", 1024 * 1024), after);
    EXPECT_EQ(sql("SELECT count(*) FROM commits"), 0);   // Previous native lifetime's undo has expired.
    EXPECT_EQ(sql("SELECT count(*) FROM outcomes"), 1);  // Durable receipt remains queryable.
    EXPECT_FALSE(store.open_if_present(project, error)); // Child retains ownership.
    browse();
    ASSERT_FALSE(HasFatalFailure());
    const WorkspaceStreamMessage discover;
    std::string wire;
    ASSERT_TRUE(encode_workspace_streams(std::span{&discover, 1}, std::span{&wire, 1}));
    auto reply = exchange(wire);
    std::string_view view = reply;
    WorkspaceReady workspace_ready;
    ASSERT_TRUE(decode_workspace_readiness(std::span{&view, 1}, std::span{&workspace_ready, 1}));
    EXPECT_EQ(workspace_ready.context.store_token, prepared.request.store_token);
    EXPECT_EQ(workspace_ready.context.world, browser_session.dependencies.world);
    EXPECT_TRUE(workspace_ready.can_edit);
    EXPECT_EQ(workspace_ready.typed_version, 1u);
    EXPECT_EQ(workspace_ready.operations, 0u);
    EXPECT_EQ(workspace_ready.commit, saved.commit);
    EXPECT_EQ(workspace_ready.files_written, saved.commit);
    WorkspaceStreamMessage resume{WorkspaceStreamKind::resume, workspace_ready.context, stream.number, stream.secret};
    ASSERT_TRUE(encode_workspace_streams(std::span{&resume, 1}, std::span{&wire, 1}));
    reply = exchange(wire);
    view = reply;
    WorkspaceStreamMessage resumed;
    ASSERT_TRUE(decode_workspace_streams(std::span{&view, 1}, std::span{&resumed, 1}));
    EXPECT_EQ(resumed.status, WorkspaceStreamStatus::ok);
    EXPECT_TRUE(resumed.secret.empty());
    ASSERT_TRUE(encode_workspace_queries(std::span{&prepared.request, 1}, std::span{&wire, 1}));
    reply = exchange(wire);
    view = reply;
    WorkspaceOutcomeReply recovered;
    ASSERT_TRUE(decode_workspace_outcomes(std::span{&view, 1}, std::span{&recovered, 1}));
    EXPECT_EQ(recovered.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(recovered.outcome.commit, saved.commit);
    nw::toolset::close_browser_connection(browser_connection);
    child.stop();
    ASSERT_TRUE(WIFEXITED(child.status));
    EXPECT_EQ(WEXITSTATUS(child.status), 0);
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_EQ(store.files_sequence(), saved.commit);
    EXPECT_EQ(store.pending_sequence(), 0);
    WorkspaceOutcome outcome;
    ASSERT_TRUE(store.query_outcomes(std::span{&prepared.request, 1}, std::span{&outcome, 1}, error));
    EXPECT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
}

TEST_F(WorkspaceStartup, ActualBrowsingHostDoesNotCreateEditorMetadata)
{
    write("shared/module.ifo.json", module_bytes(false));
    fs::remove_all(project / ".rollnw"); // Private fixture only.
    StartupChild child;
    start(child);
    ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    EXPECT_FALSE(fs::exists(project / ".rollnw"));
    browse();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(fs::exists(project / ".rollnw"));
    // Explicit authoring discovery is covered by the live-edit/restart test;
    // ordinary startup/catalog browsing must still create no editor metadata.
    nw::toolset::close_browser_connection(browser_connection);
    child.stop();
    ASSERT_TRUE(WIFEXITED(child.status));
    EXPECT_EQ(WEXITSTATUS(child.status), 0);
    EXPECT_FALSE(fs::exists(project / ".rollnw"));
}

TEST_F(WorkspaceStartup, ConfiguredTokensBrowseWithoutActorsOrEditorMetadata)
{
    const auto bytes = module_bytes(false); // No area or entry creature exists.
    write("shared/module.ifo.json", bytes);
    fs::remove_all(project / ".rollnw");
    write("host.json", Json{{"version", 3}, {"tokens", Json::array({std::string(64, '1'), std::string(64, '2')})}}.dump());
    StartupChild child;
    start(child, project / "host.json");
    ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    AccessToken token;
    token.fill(0x11);
    browse(token);
    ASSERT_FALSE(HasFatalFailure());
    browser_session.phase = nw::toolset::BrowserPhase::ready;
    ASSERT_TRUE(nw::toolset::begin_browser_authoring(browser_connection.authoring, browser_session.dependencies.world, 1, detail::network_time_ms(), error));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (browser_connection.authoring.phase != nw::toolset::BrowserAuthoringPhase::failed && std::chrono::steady_clock::now() < deadline) {
        ASSERT_TRUE(nw::toolset::pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(browser_connection.authoring.phase, nw::toolset::BrowserAuthoringPhase::failed);
    EXPECT_EQ(browser_session.phase, nw::toolset::BrowserPhase::ready);
    EXPECT_NE(browser_connection.sockets, nullptr);
    EXPECT_FALSE(fs::exists(project / ".rollnw"));
    EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", 1024 * 1024), bytes);
    nw::toolset::close_browser_connection(browser_connection);
    child.stop();
    ASSERT_TRUE(WIFEXITED(child.status));
    EXPECT_EQ(WEXITSTATUS(child.status), 0);
}

TEST_F(WorkspaceStartup, OldActorConfigurationRejectsBeforeReadiness)
{
    const auto bytes = module_bytes(false);
    write("shared/module.ifo.json", bytes);
    fs::remove_all(project / ".rollnw");
    write("host.json", R"({"version":1,"actors":["pl_agent_001"],"sessions":[]})");
    StartupChild child;
    start(child, project / "host.json");
    EXPECT_FALSE(wait_ready(child));
    ASSERT_TRUE(child.finished);
    ASSERT_TRUE(WIFEXITED(child.status));
    EXPECT_EQ(WEXITSTATUS(child.status), 1);
    EXPECT_FALSE(fs::exists(project / "ready.json"));
    EXPECT_FALSE(fs::exists(project / ".rollnw"));
    EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", 1024 * 1024), bytes);
    EXPECT_NE(detail::read_workspace_file(project / "host.log", 1024 * 1024).find("Invalid read-only host config"), std::string::npos);
}

TEST_F(WorkspaceStartup, ActualHostRefusesUnknownStoreBeforeReadiness)
{
    write("shared/module.ifo.json", module_bytes(false));
    write(".rollnw/workspace.sqlite3", "not a workspace database");
    StartupChild child;
    start(child);
    EXPECT_FALSE(wait_ready(child));
    EXPECT_TRUE(child.finished);
    ASSERT_TRUE(WIFEXITED(child.status));
    EXPECT_EQ(WEXITSTATUS(child.status), 1);
    EXPECT_FALSE(fs::exists(project / "ready.json"));
    EXPECT_NE(detail::read_workspace_file(project / "host.log", 1024 * 1024).find("Workspace recovery failed"), std::string::npos);
    EXPECT_EQ(detail::read_workspace_file(project / ".rollnw/workspace.sqlite3", 1024), "not a workspace database");
}

TEST_F(WorkspaceStartup, ActualHostRefusesUnreplayedOperationsBeforeReadiness)
{
    const auto before = module_bytes(false);
    write("shared/module.ifo.json", before);
    ASSERT_TRUE(store.open(project, error)) << error;
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const WorkspaceStreamGrant grant{"local-owner", now};
    WorkspaceStream stream;
    ASSERT_TRUE(store.create_streams(std::span{&grant, 1}, std::span{&stream, 1}, error)) << error;
    WorkspaceOperationCommit prepared;
    prepared.request = {store.token(), stream.number, 1, detail::workspace_digest("unreplayed startup fixture")};
    prepared.documents = {{"shared/module.ifo.json", detail::workspace_digest(before), before.size() + 1024}};
    prepared.operations = "opaque storage fixture; no native replay route";
    WorkspaceOutcome saved;
    ASSERT_TRUE(store.commit_operations(std::span{&prepared, 1}, std::span{&saved, 1}, error)) << error;
    ASSERT_EQ(saved.status, WorkspaceOutcomeStatus::committed);
    ASSERT_EQ(saved.commit, 1);
    store.close();

    StartupChild child;
    start(child);
    EXPECT_FALSE(wait_ready(child));
    ASSERT_TRUE(child.finished);
    ASSERT_TRUE(WIFEXITED(child.status));
    EXPECT_EQ(WEXITSTATUS(child.status), 1);
    EXPECT_FALSE(fs::exists(project / "ready.json"));
    EXPECT_NE(detail::read_workspace_file(project / "host.log", 1024 * 1024).find("Workspace recovery failed"), std::string::npos);
    EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", 1024 * 1024), before);
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    EXPECT_TRUE(store.fenced());
    EXPECT_EQ(store.files_sequence(), 0);
    WorkspaceOutcome recovered;
    ASSERT_TRUE(store.query_outcomes(std::span{&prepared.request, 1}, std::span{&recovered, 1}, error)) << error;
    EXPECT_EQ(recovered.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(recovered.commit, saved.commit);
    std::vector<WorkspaceRecoveryRecord> records;
    ASSERT_TRUE(store.read_recovery_records(0, 1, records, error)) << error;
    ASSERT_EQ(records.size(), 1);
    EXPECT_EQ(records[0].commit, saved.commit);
    EXPECT_EQ(records[0].operations, prepared.operations);
}

class WorkspaceTypedStartup : public WorkspaceStartup {
protected:
    bool region_schema = false;
    static constexpr std::string_view schema_name = "startup_replay_test.propsets.State";
    static constexpr std::string_view document_path = "shared/areas/recovered.caf.json";
    static constexpr std::string_view item_uuid = "12345678-1234-4234-8234-123456789abc";
    nw::ConfigOptions prior_options;
    fs::path prior_install, prior_user;
    std::string source, module_source;
    Json expected;
    uint64_t checkpoint_bytes = 0;
    std::array<WorkspaceObjectOperations, 2> operations;
    std::array<WorkspaceOperationCommit, 2> requests;

    void SetUp() override
    {
        prior_options = nw::kernel::config().options();
        prior_install = nw::kernel::config().install_path();
        prior_user = nw::kernel::config().user_path();
        WorkspaceStartup::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        module_source = module_bytes(false);
        write("shared/module.ifo.json", module_source);

        const auto development = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
        nw::Gff are{development / "test_area.are"}, git{development / "test_area.git"}, gic{development / "test_area.gic"};
        auto* original = nw::kernel::objects().make<nw::Area>();
        ASSERT_NE(original, nullptr);
        ASSERT_TRUE(nw::deserialize(original, are.toplevel(), git.toplevel(), gic.toplevel()));
        original->clear();
        original->width = original->height = 1;
        original->tiles.resize(1);
        original->tiles[0] = {};
        original->tileset_resref = nw::Resref{"recovery_tiles"};
        write("shared/recovery_tiles.set", "[GENERAL]\nTransition=5\n[TILES]\nCount=1\n[TILE0]\nModel=\n");
        Json empty_area;
        nw::serialize(original, empty_area);
        nw::kernel::objects().destroy(original->handle());
        auto unopened = empty_area;
        unopened["tileset"] = "missing_tileset";
        write("shared/areas/not_replayed.caf.json", unopened.dump());
        nw::kernel::services().shutdown();

        profile = "startup_replay_test";
        stdlib = project / "stdlib";
        fs::create_directories(stdlib / profile / "data_specs");
        fs::create_directory_symlink(fs::path{ROLLNW_TEST_SOURCE_DIR} / "lib/nw/smalls/scripts/core", stdlib / "core");
        write("stdlib/startup_replay_test/package.json", R"({"name":"startup-replay-test","version":"1.0.0"})");
        write("stdlib/startup_replay_test/resources.json", "[]");
        write("stdlib/startup_replay_test/init.smalls", "fn init() {}\n");
        write("stdlib/startup_replay_test/propsets.smalls", std::string{"[[propset(Item)]] type State { charge: int; };\n"} + (region_schema ? "[[propset(Trigger)]] type ZRegion { marker: int; };\n" : ""));
        write("stdlib/startup_replay_test/combat.smalls", R"(
import core.effects as E;
[[value_type]] type Attack {
    attack_type: int; attack_result: int; attack_roll: int; attack_bonus: int;
    armor_class: int; nth_attack: int; damage_total: int; critical_multiplier: int;
    critical_threat: int; concealment: int; iteration_penalty: int;
    is_ranged: bool; target_is_creature: bool;
    effects_to_apply: array!(E.Effect); effects_to_remove: array!(E.Effect);
};
fn resolve_attack(_attacker: Creature, _target: object): Attack { var result: Attack; return result; }
fn resolve_attack_cooldown_ticks(_attacker: Creature, _ticks: int): int { return 1; }
)");
        write("stdlib/startup_replay_test/profile.smalls", R"(
import core.array as A;
import core.replication as R;
import core.visual as V;
from core.replication import { View };
fn init(): bool { return true; }
fn object_instantiated(obj: object) {
    if (obj is Item && !V.clear_visual(obj, -1)) { panic("Cannot prepare recovery fixture visual"); }
}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
fn project_item_displays(objects: array!(object)): array!(int) {
    var result: array!(int) = {};
    for (var i = 0; i < A.len(objects); i += 1) { A.push(result, 0); }
    return result;
}
fn replication_views(): array!(R.View) {
    return {View {name = "state", fields = {R.field("startup_replay_test.propsets.State", "charge", R.shared)}}};
}
fn propset_assignments(): array!(R.Assignment) {
    return {R.assignment("startup_replay_test.propsets.State", "charge")};
}
fn text_assignments(): array!(R.TextAssignment) {
    return {R.text_assignment("area_title", R.text_area_name)};
}
)");
        nw::ConfigOptions options;
        options.profile = profile;
        options.stdlib_path = stdlib;
        options.include_install = options.include_user = false;
        nw::kernel::config().set_paths(prior_install, project / "user");
        nw::kernel::config().initialize(std::move(options));
        ASSERT_NO_THROW(nw::kernel::services().start());
        auto& runtime = nw::kernel::runtime();
        ASSERT_EQ(runtime.type_id("nwn1.propsets.CreatureStats", false), nw::smalls::invalid_type_id);
        auto* area = nw::kernel::objects().make<nw::Area>();
        ASSERT_NE(area, nullptr);
        ASSERT_TRUE(nw::deserialize(area, empty_area));
        area->name.add(nw::LanguageID::english, "Before recovery");
        auto* item = nw::kernel::objects().make<nw::Item>();
        ASSERT_NE(item, nullptr);
        item->uuid = *uuids::uuid::from_string(item_uuid);
        item->resref = nw::Resref{"recovery_item"};
        area->items = {item};
        const auto type = runtime.type_id(schema_name, false);
        ASSERT_NE(type, nw::smalls::invalid_type_id);
        const auto* definition = runtime.get_struct_def(type);
        ASSERT_TRUE(runtime.write_struct_value_field(runtime.find_propset_ref(type, item->handle()), definition,
            definition->field_index("charge"), nw::smalls::Value::make_int(7)));

        Json native;
        nw::serialize(area, native);
        native["future_area_data"] = Json{{"keep", {1, "untouched", nullptr}}};
        native["items"][0]["object"]["future_item_data"] = Json{{"keep", true}};
        native["items"][0]["object"].erase("comment"); // Preserve omitted defaults too.
        source = native.dump();
        expected = native;
        const WorkspaceIdentitySource identity_source{{area->handle(), 1}, document_path, source};
        PreparedWorkspaceIdentities prepared_identities;
        ASSERT_TRUE(prepare_workspace_identities(nw::kernel::objects(), 41, {&identity_source, 1}, prepared_identities, error)) << error;
        ASSERT_TRUE(prepared_identities.changes().empty());
        std::array<WorkspaceDocumentIdentities, 1> identities;
        ASSERT_TRUE(publish_workspace_identities(nw::kernel::objects(), 41, std::move(prepared_identities), identities));

        std::vector<nw::smalls::PropsetViewDefinition> views;
        std::vector<nw::smalls::PropsetAssignmentDefinition> assignments;
        std::vector<nw::smalls::TextAssignmentDefinition> declarations;
        ASSERT_TRUE(runtime.profile_replication_views(views, error)) << error;
        ASSERT_TRUE(runtime.profile_propset_assignments(assignments, error)) << error;
        ASSERT_TRUE(runtime.profile_text_assignments(declarations, error)) << error;
        PropsetViewBindings compiled;
        ASSERT_TRUE(declare_propset_views(runtime, 41, 1, views, compiled, error, {}, assignments)) << error;
        const auto& propsets = compiled.fields();
        ASSERT_EQ(propsets.manifest().schemas.size(), region_schema ? 2u : 1u);
        ASSERT_EQ(propsets.manifest().schemas[0].fields.size(), 1u);
        TextBindings texts;
        ASSERT_TRUE(declare_text_assignments(runtime, 41, 1, declarations, texts, error)) << error;
        ASSERT_EQ(texts.fields().size(), 1u);
        PropsetVersions primitive_versions;
        ObjectFieldVersions text_versions;
        ASSERT_TRUE(bind_propset_versions(runtime, propsets, {}, primitive_versions, error)) << error;
        ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error)) << error;
        const PropsetRequestedField primitive{{item->handle(), 1, 1}, 0, 1};
        const TextFieldSelection text{area->handle(), 1, nw::Language::to_runtime_id(nw::LanguageID::english, false)};
        for (size_t i = 0; i < operations.size(); ++i) {
            ObjectAssignmentBatch batch;
            ASSERT_TRUE(capture_object_assignments(runtime, nw::kernel::strings(), propsets, texts, {&primitive, 1}, {&text, 1},
                primitive_versions, text_versions, {&primitive, 1}, {&text, 1}, batch, error))
                << error;
            ASSERT_EQ(batch.propsets.desired.integers.size(), 1u);
            ASSERT_EQ(batch.localized.size(), 1u);
            batch.propsets.desired.integers[0] = i ? 19 : 11;
            batch.localized[0].desired = i ? "Recovered final area" : "Recovered first area";
            PreparedObjectAssignments prepared;
            ASSERT_TRUE(prepare_object_assignments(runtime, nw::kernel::strings(), propsets, texts, {&primitive, 1}, {&text, 1},
                primitive_versions, text_versions, batch, prepared, error))
                << error;
            ASSERT_TRUE(capture_workspace_operations(runtime, propsets, texts, identities, prepared.effects(), operations[i], error)) << error;
            ObjectAssignmentEffects effects;
            ASSERT_TRUE(publish_object_assignments(runtime, nw::kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
        }
        expected["name"] = area->name;
        expected["items"][0][std::string{schema_name}]["charge"] = 19;
        checkpoint_bytes = detail::encode_workspace_json(expected, workspace_document_limit).size();
    }
    void TearDown() override
    {
        nw::toolset::close_browser_connection(browser_connection);
        nw::toolset::close_browser_session(browser_session);
        nw::kernel::services().shutdown();
        nw::kernel::config().set_paths(prior_install, prior_user);
        nw::kernel::config().initialize(prior_options);
        WorkspaceStartup::TearDown();
    }
    std::string dependency_source()
    {
        constexpr std::string_view dependency_path = "shared/areas/dependency.caf.json";
        // Same native profile data, independent document identity and read-only bytes.
        auto document = Json::parse(source);
        document["future_dependency_data"] = {{"preserve", "exact source formatting"}};
        const auto bytes = document.dump(2);
        write(dependency_path, bytes);
        for (auto& operation : operations) {
            operation.owners.push_back({std::string{dependency_path}, *uuids::uuid::from_string(item_uuid), nw::ObjectType::item});
            operation.dependencies.fields = {{uint32_t(operation.owners.size() - 1), 0, 1}};
            operation.dependencies.elements = {0};
            operation.dependencies.expected.integers = {7};
        }
        return bytes;
    }
    void journal()
    {
        write(document_path, source);
        ASSERT_TRUE(store.open(project, error)) << error;
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const WorkspaceStreamGrant grant{"recovery-author", now};
        WorkspaceStream stream;
        ASSERT_TRUE(store.create_streams({&grant, 1}, {&stream, 1}, error)) << error;
        for (size_t i = 0; i < operations.size(); ++i) {
            auto& request = requests[i];
            ASSERT_TRUE(encode_workspace_operations({&operations[i], 1}, {&request.operations, 1}, error)) << error;
            request.request = {store.token(), stream.number, static_cast<int64_t>(i + 1), detail::workspace_digest(request.operations)};
            request.documents = {{std::string{document_path}, detail::workspace_digest(source), checkpoint_bytes}};
            WorkspaceOutcome saved;
            ASSERT_TRUE(store.commit_operations({&request, 1}, {&saved, 1}, error)) << error;
            ASSERT_EQ(saved.status, WorkspaceOutcomeStatus::committed) << saved.diagnostic;
            ASSERT_EQ(saved.commit, static_cast<int64_t>(i + 1));
        }
        ASSERT_EQ(store.files_sequence(), 0);
        store.close();
    }
    void receipts()
    {
        for (size_t i = 0; i < requests.size(); ++i) {
            WorkspaceOutcome remembered;
            ASSERT_TRUE(store.query_outcomes({&requests[i].request, 1}, {&remembered, 1}, error)) << error;
            EXPECT_EQ(remembered.status, WorkspaceOutcomeStatus::committed);
            EXPECT_EQ(remembered.commit, static_cast<int64_t>(i + 1));
        }
    }
    void failed_start(std::string_view reason)
    {
        journal();
        ASSERT_FALSE(HasFatalFailure());
        StartupChild child;
        start(child);
        EXPECT_FALSE(wait_ready(child));
        ASSERT_TRUE(child.finished);
        ASSERT_TRUE(WIFEXITED(child.status));
        EXPECT_EQ(WEXITSTATUS(child.status), 1);
        EXPECT_FALSE(fs::exists(project / "ready.json"));
        const auto log = detail::read_workspace_file(project / "host.log", 1024 * 1024);
        EXPECT_NE(log.find("Workspace recovery failed"), std::string::npos) << log;
        EXPECT_NE(log.find(reason), std::string::npos) << log;
        EXPECT_EQ(detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit), source);
        EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", workspace_document_limit), module_source);
        ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
        EXPECT_TRUE(store.fenced());
        EXPECT_EQ(store.commit_sequence(), 2);
        EXPECT_EQ(store.files_sequence(), 0);
        EXPECT_EQ(store.pending_sequence(), 0);
        receipts();
        std::vector<WorkspaceRecoveryRecord> records;
        ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
        ASSERT_EQ(records.size(), requests.size());
        for (size_t i = 0; i < records.size(); ++i) {
            EXPECT_EQ(records[i].commit, static_cast<int64_t>(i + 1));
            EXPECT_EQ(records[i].operations, requests[i].operations);
            EXPECT_EQ(records[i].paths, (std::vector<std::string>{std::string{document_path}}));
        }
        std::vector<WorkspaceDirtyDocument> dirty;
        ASSERT_TRUE(store.read_dirty_documents(dirty, error)) << error;
        ASSERT_EQ(dirty.size(), 1u);
        EXPECT_EQ(dirty[0].base_digest, detail::workspace_digest(source));
        EXPECT_EQ(dirty[0].checkpoint_bytes, checkpoint_bytes);
    }
};

class WorkspaceMembershipStartup : public WorkspaceTypedStartup {
protected:
    void membership_records(bool restore_before_edit)
    {
        // This isolated profile permits restoring its item fixture, without NWN rules.
        auto script = detail::read_workspace_file(stdlib / profile / "profile.smalls", workspace_document_limit);
        script += R"(
fn validate_area_insertions(area: object, objects: array!(object),
    cells: array!(int), after: array!(int)): R.Validation {
    if (!(area is Area) || A.len(cells) != 0 || A.len(after) != 0) {
        return R.validation(R.validation_rejected, "Unexpected membership fixture terrain");
    }
    for (var i = 0; i < A.len(objects); i += 1) {
        if (!(objects[i] is Item)) {
            return R.validation(R.validation_rejected, "Unexpected membership fixture object");
        }
    }
    return R.validation();
}
)";
        write("stdlib/startup_replay_test/profile.smalls", script);
        const auto field_edit = operations[0];
        const auto native = Json::parse(source);
        WorkspaceObjectOperations membership;
        membership.profile = profile;
        membership.owners = {{std::string{document_path}, {}, nw::ObjectType::area}};
        membership.memberships = {{0, *uuids::uuid::from_string(item_uuid), nw::ObjectType::item,
            WorkspaceCollection::items, 0, !restore_before_edit, native["items"][0].dump()}};
        operations[0] = membership;
        expected = native;
        if (restore_before_edit) {
            auto empty = native;
            empty["items"] = Json::array();
            source = empty.dump();
            operations[1] = field_edit;
            expected["items"][0][std::string{schema_name}]["charge"] = field_edit.after.integers[0];
            for (auto& translation : expected["name"]["strings"]) {
                if (translation["lang"] == 0) { translation["string"] = field_edit.localized[0].desired; }
            }
        } else {
            membership.memberships[0].before_attached = false;
            operations[1] = std::move(membership);
        }
        checkpoint_bytes = detail::encode_workspace_json(expected, workspace_document_limit).size();
    }
    void recover_memberships()
    {
        journal();
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_EQ(detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit), source);
        std::string checkpoint;
        for (int boot = 0; boot < 2; ++boot) {
            StartupChild child;
            start(child);
            ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
            const auto bytes = detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit);
            EXPECT_EQ(Json::parse(bytes), expected);
            EXPECT_EQ(bytes.size(), detail::encode_workspace_json(expected, workspace_document_limit).size());
            if (!boot) { checkpoint = bytes; }
            EXPECT_EQ(bytes, checkpoint);
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            ASSERT_EQ(WEXITSTATUS(child.status), 0);
            ASSERT_TRUE(store.open(project, error)) << error;
            EXPECT_FALSE(store.fenced());
            EXPECT_EQ(store.commit_sequence(), 2);
            EXPECT_EQ(store.files_sequence(), 2);
            EXPECT_EQ(store.pending_sequence(), 0);
            receipts();
            std::vector<WorkspaceRecoveryRecord> records;
            ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
            EXPECT_TRUE(records.empty());
            std::vector<WorkspaceDirtyDocument> dirty;
            ASSERT_TRUE(store.read_dirty_documents(dirty, error)) << error;
            EXPECT_TRUE(dirty.empty());
            store.close();
        }
        EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", workspace_document_limit), module_source);
    }
};

TEST_F(WorkspaceMembershipStartup, ActualHostReplaysRemovalThenRestorationAndRestartsCleanly)
{
    membership_records(false);
    recover_memberships();
}

TEST_F(WorkspaceMembershipStartup, ActualHostResolvesRestoredUuidForFollowingFieldEdit)
{
    membership_records(true);
    recover_memberships();
}

TEST_F(WorkspaceMembershipStartup, ActualHostPersistsRemovalAfterEarlierFieldEdit)
{
    auto native = Json::parse(source);
    native["items"][0][std::string{schema_name}]["charge"] = operations[0].after.integers[0];
    for (auto& translation : native["name"]["strings"]) {
        if (translation["lang"] == 0) { translation["string"] = operations[0].localized[0].desired; }
    }
    operations[1] = {};
    operations[1].profile = profile;
    operations[1].owners = {{std::string{document_path}, {}, nw::ObjectType::area}};
    operations[1].memberships = {{0, *uuids::uuid::from_string(item_uuid), nw::ObjectType::item,
        WorkspaceCollection::items, 0, true, native["items"][0].dump()}};
    expected = native;
    expected["items"] = Json::array();
    checkpoint_bytes = std::max(source.size(), detail::encode_workspace_json(expected, workspace_document_limit).size());
    recover_memberships();
}

TEST_F(WorkspaceMembershipStartup, LateRestorationFailurePreservesCommittedTailAndOriginalFile)
{
    membership_records(false);
    operations[1].memberships[0].index = 1; // Empty collection after removal: only index zero is valid.
    failed_start("index");
}

void WorkspaceStartup::check_destructive_terrain(bool erase)
{
    using namespace nw::toolset;
    const auto module_source = module_bytes(false);
    write("shared/module.ifo.json", module_source);
    std::string set_source = "[GENERAL]\nTransition=5\nDefault=ground\n[Terrain Types]\nCount=1\n[Terrain0]\nName=ground\n"
                             "[Crosser Types]\nCount=0\n[TILES]\nCount=";
    set_source += erase ? "3\n" : "1\n";
    for (int tile = 0; tile < (erase ? 3 : 1); ++tile) {
        set_source += "[TILE" + std::to_string(tile) + "]\nModel=\nDoors=" + (tile == 0 ? "1\n" : "0\n");
        set_source += "TopLeft=ground\nTopRight=ground\nBottomLeft=ground\nBottomRight=ground\n"
                      "TopLeftHeight=0\nTopRightHeight=0\nBottomLeftHeight=0\nBottomRightHeight=0\n"
                      "Top=\nRight=\nBottom=\nLeft=\n";
    }
    set_source += "[TILE0DOOR0]\nType=1\nX=0\nY=0\nZ=0\nOrientation=0\n";
    if (erase) { set_source += "[Groups]\nCount=1\n[Group0]\nRows=1\nColumns=2\nTile0=0\nTile1=1\n"; }
    write("shared/door_tiles.set", set_source);
    auto set_data = nw::ResourceData::from_file(project / "shared/door_tiles.set");
    nw::Tileset tileset;
    ASSERT_TRUE(nw::decode_tilesets({&set_data, 1}, {&tileset, 1}, error)) << error;
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
    area->clear();
    const int width = erase ? 2 : 1;
    const int replacement = erase ? 2 : -1;
    area->width = width;
    area->height = 1;
    area->tiles = {nw::AreaTile{}};
    if (erase) { area->tiles.push_back(nw::AreaTile{.id = 1}); }
    area->tileset_resref = nw::Resref{"door_tiles"};
    nwn1::AreaDoorHookSnapshot hooks;
    ASSERT_TRUE(nwn1::build_area_door_hooks({area->handle(), width, 1, area->tiles, &tileset, {}}, hooks, error)) << error;
    ASSERT_EQ(hooks.hooks.size(), 1u);
    auto* door = nw::kernel::objects().load_file<nw::Door>(base / "door_ttr_002.utd");
    ASSERT_NE(door, nullptr);
    door->uuid = *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc");
    area->doors = {door};
    ASSERT_TRUE(nw::kernel::objects().components().set_area(door->handle(), area->handle().id));
    ASSERT_TRUE(nw::kernel::objects().components().set_position(door->handle(), hooks.hooks[0].position));
    ASSERT_TRUE(nw::kernel::objects().components().set_orientation(door->handle(), hooks.hooks[0].orientation));
    Json native;
    nw::serialize(area, native);
    nw::kernel::objects().destroy(area->handle());
    const auto source = native.dump();
    write("shared/selected.caf.json", source);
    auto expected = native;
    for (auto& tile : expected["tiles"]) {
        tile["id"] = replacement;
    }
    expected["doors"] = Json::array();
    std::vector<nw::smalls::TileFieldDefinition> fields;
    ASSERT_TRUE(nw::kernel::runtime().profile_tile_assignments(fields, error)) << error;
    const auto now = [] { return detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            ASSERT_TRUE(advance_browser_tile_edits(browser_connection.authoring, true, now(), error)) << error;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << browser_connection.authoring.diagnostic << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    for (int boot = 0; boot < 2; ++boot) {
        SCOPED_TRACE(boot);
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        browse();
        ASSERT_FALSE(HasFatalFailure());
        browser_session.phase = BrowserPhase::ready;
        auto& views = browser_connection.views;
        ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
        await([&] { return views.discovered; });
        ASSERT_FALSE(HasFatalFailure());
        const auto found = std::ranges::find(browser_session.catalog, "selected.caf.json", &CatalogResource::path);
        ASSERT_NE(found, browser_session.catalog.end());
        uint64_t request = 0;
        ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), request, error, true, true, true)) << error;
        const auto row = [&]() -> BrowserView* {
            const auto current = std::ranges::find(views.rows, request, &BrowserView::request);
            return current == views.rows.end() ? nullptr : &*current;
        };
        await([&] { return row_phase_is(row(), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        const auto* snapshot = std::get_if<AreaViewSnapshot>(&require_row(row()).snapshot);
        ASSERT_NE(snapshot, nullptr);
        ASSERT_EQ(snapshot->view.tiles.size(), static_cast<size_t>(width));
        ASSERT_EQ(snapshot->view.objects.size(), boot ? 0u : 1u);
        for (int tile = 0; tile < width; ++tile) {
            EXPECT_EQ(snapshot->view.tiles[tile].id, boot ? replacement : tile);
        }
        if (!boot) {
            const auto member = snapshot->view.objects[0].object;
            ASSERT_EQ(member.type, nw::ObjectType::door);
            const auto generation = snapshot->tile_generation;
            const auto subscription = require_row(row()).accepted.key.context.subscription;
            const auto index = static_cast<size_t>(row() - views.rows.data());
            ASSERT_LT(index, views.area_updates.size());
            const std::array<uint32_t, 1> cells{0};
            AreaTileEditBatch edits;
            const AreaTileGridSource grid{snapshot->view.area, width, 1, snapshot->view.tiles, &tileset, "door_tiles"};
            const auto built = erase
                ? build_area_tile_brush_edits(grid, cells, {.kind = AreaTileBrushKind::eraser, .value = 0}, 5, edits)
                : build_area_tile_void_edits(grid, cells, edits);
            ASSERT_TRUE(built.ok()) << built.diagnostic;
            ASSERT_EQ(edits.rows.size(), static_cast<size_t>(width));
            BrowserTileEdit draft;
            ASSERT_TRUE(build_browser_tile_edits(*snapshot, fields, edits, 1, draft, error)) << error;
            std::vector<uint32_t> targets;
            const auto expanded = resolve_area_tile_erase_cells(grid, cells, targets);
            ASSERT_TRUE(expanded.ok()) << expanded.diagnostic;
            ASSERT_EQ(targets.size(), static_cast<size_t>(width));
            ASSERT_TRUE(build_browser_tile_removals(*snapshot, tileset, targets, edits, draft.removals, error)) << error;
            ASSERT_EQ(draft.removals, (std::vector<WorkspaceAreaMemberGrant>{{snapshot->view.area, member}}));
            ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
            await([&] { return row_phase_is(row(), BrowserViewPhase::live); });
            ASSERT_FALSE(HasFatalFailure());
            auto& authoring = browser_connection.authoring;
            ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, generation, now(), error)) << error;
            await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
            ASSERT_FALSE(HasFatalFailure());
            authoring.tile_edit = std::move(draft);
            ASSERT_TRUE(advance_browser_tile_edits(authoring, true, now(), error)) << error;
            for (int step = 0; step < 3; ++step) {
                SCOPED_TRACE(step);
                const bool removed = step != 1;
                if (step) { ASSERT_TRUE(submit_browser_history(authoring, step == 2, now(), error)) << error; }
                await([&] { return authoring.outcome && !authoring.acknowledgment
                                && (authoring.outcome->outcome.status != WorkspaceOutcomeStatus::committed
                                    || views.area_updates[index].phase == BrowserViewPhase::ready); });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
                const auto* delta = std::get_if<AreaMembershipDelta>(&views.area_updates[index].snapshot);
                ASSERT_NE(delta, nullptr);
                EXPECT_EQ(delta->context.subscription, subscription);
                ASSERT_EQ(delta->tiles.size(), static_cast<size_t>(width));
                ASSERT_EQ(delta->removed.size(), removed ? 1u : 0u);
                ASSERT_EQ(delta->inserted.objects.size(), removed ? 0u : 1u);
                if (!removed) { EXPECT_EQ(delta->inserted.objects[0].object, member); }
                ASSERT_TRUE(install_browser_area_updates(views, {&request, 1}, now(), error)) << error;
                await([&] { return views.area_updates[index].phase == BrowserViewPhase::live; });
                ASSERT_FALSE(HasFatalFailure());
                const auto& installed = std::get<AreaViewSnapshot>(require_row(row()).snapshot);
                for (int tile = 0; tile < width; ++tile) {
                    EXPECT_EQ(installed.view.tiles[tile].id, removed ? replacement : tile);
                }
                EXPECT_EQ(installed.view.objects.size(), removed ? 0u : 1u);
            }
            EXPECT_FALSE(browser_session.complete[found->id - 1]);
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            EXPECT_EQ(detail::read_workspace_file(project / "shared/selected.caf.json", workspace_document_limit), source);
        } else {
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            EXPECT_EQ(WEXITSTATUS(child.status), 0);
            EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", workspace_document_limit)), expected);
        }
        close_browser_connection(browser_connection);
        close_browser_session(browser_session);
        browser_connection.authoring = {};
        fs::remove_all(cache);
        cache.clear();
    }
    EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", workspace_document_limit), module_source);
}

TEST_F(WorkspaceStartup, ReceivedVoidRemovesOccupiedDoorAndRecoversCombinedHistory)
{
    check_destructive_terrain(false);
}

TEST_F(WorkspaceStartup, ReceivedEraserFitsGroupRemovesDoorAndRecoversCombinedHistory)
{
    check_destructive_terrain(true);
}

void WorkspaceStartup::check_duplicate_placements(bool mixed)
{
    using namespace nw::toolset;
    const auto module_source = module_bytes(false);
    write("shared/module.ifo.json", module_source);
    write("shared/duplicate_tiles.set", "[GENERAL]\nTransition=5\n[TILES]\nCount=1\n[TILE0]\nModel=\nDoors=2\n"
                                        "[TILE0DOOR0]\nType=1\nX=-2\nY=0\nZ=0\nOrientation=0\n"
                                        "[TILE0DOOR1]\nType=1\nX=2\nY=0\nZ=0\nOrientation=90\n");
    auto set_data = nw::ResourceData::from_file(project / "shared/duplicate_tiles.set");
    nw::Tileset tileset;
    ASSERT_TRUE(nw::decode_tilesets({&set_data, 1}, {&tileset, 1}, error)) << error;
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
    area->clear();
    area->width = area->height = 1;
    area->tiles = {nw::AreaTile{}};
    area->tileset_resref = nw::Resref{"duplicate_tiles"};
    area->tileset = &tileset;
    nwn1::AreaDoorHookSnapshot hooks;
    ASSERT_TRUE(nwn1::build_area_door_hooks(*area, hooks, error)) << error;
    ASSERT_EQ(hooks.hooks.size(), 2u);
    auto* door = nw::kernel::objects().load_file<nw::Door>(base / "door_ttr_002.utd");
    ASSERT_NE(door, nullptr);
    door->uuid = *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc");
    area->doors = {door};
    auto& components = nw::kernel::objects().components();
    ASSERT_TRUE(components.set_area(door->handle(), area->handle().id));
    ASSERT_TRUE(components.set_position(door->handle(), hooks.hooks[0].position));
    ASSERT_TRUE(components.set_orientation(door->handle(), hooks.hooks[0].orientation));
    std::vector<nw::ObjectHandle> sources;
    if (mixed) {
        auto* waypoint = nw::kernel::objects().make<nw::Waypoint>();
        ASSERT_NE(waypoint, nullptr);
        waypoint->uuid = *uuids::uuid::from_string("22345678-1234-4234-8234-123456789abc");
        area->waypoints = {waypoint};
        ASSERT_TRUE(components.set_area(waypoint->handle(), area->handle().id));
        ASSERT_TRUE(components.set_position(waypoint->handle(), {4, 4, 0}));
        sources.push_back(waypoint->handle());
    }
    sources.push_back(door->handle());
    nwn1::AreaDuplicatePlan expected_poses;
    ASSERT_TRUE(nwn1::plan_area_duplicate_placements(*area, sources, expected_poses, error)) << error;
    Json native;
    nw::serialize(area, native);
    nw::kernel::objects().destroy(area->handle());
    native["doors"][0]["object"]["future_door_data"] = Json{{"keep", {1, "extension"}}};
    const auto source = native.dump();
    write("shared/selected.caf.json", source);
    const auto now = [] { return detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            ASSERT_TRUE(advance_browser_member_edits(browser_connection.authoring, true, now(), error)) << error;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << browser_connection.authoring.diagnostic << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    for (int boot = 0; boot < 2; ++boot) {
        SCOPED_TRACE(boot);
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        browse();
        ASSERT_FALSE(HasFatalFailure());
        browser_session.phase = BrowserPhase::ready;
        auto& views = browser_connection.views;
        ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
        await([&] { return views.discovered; });
        ASSERT_FALSE(HasFatalFailure());
        const auto found = std::ranges::find(browser_session.catalog, "selected.caf.json", &CatalogResource::path);
        ASSERT_NE(found, browser_session.catalog.end());
        uint64_t request = 0;
        ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), request, error, true, true, true)) << error;
        const auto row = [&]() -> BrowserView* {
            const auto current = std::ranges::find(views.rows, request, &BrowserView::request);
            return current == views.rows.end() ? nullptr : &*current;
        };
        await([&] { return row_phase_is(row(), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        const auto snapshot = std::get<AreaViewSnapshot>(require_row(row()).snapshot);
        ASSERT_EQ(snapshot.view.objects.size(), sources.size() * (boot ? 2 : 1));
        const auto subscription = require_row(row()).accepted.key.context.subscription;
        const auto index = static_cast<size_t>(&require_row(row()) - views.rows.data());
        ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
        await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::live; });
        ASSERT_FALSE(HasFatalFailure());
        if (!boot) {
            auto& authoring = browser_connection.authoring;
            ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, snapshot.tile_generation, now(), error)) << error;
            await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
            ASSERT_FALSE(HasFatalFailure());
            BrowserMemberEdit draft{1, 0, {}, true};
            for (auto selected : sources) {
                const auto member = std::ranges::find_if(snapshot.view.objects, [&](const auto& object) { return object.object.type == selected.type; });
                ASSERT_NE(member, snapshot.view.objects.end());
                draft.targets.push_back({snapshot.view.area, member->object});
            }
            authoring.member_edit = draft;
            std::vector<nw::ObjectHandle> copies;
            for (int step = 0; step < 3; ++step) {
                SCOPED_TRACE(step);
                if (step) { ASSERT_TRUE(submit_browser_history(authoring, step == 2, now(), error)) << error; }
                await([&] { return authoring.outcome && !authoring.acknowledgment
                                && (authoring.outcome->outcome.status != WorkspaceOutcomeStatus::committed
                                    || views.area_updates[index].phase == BrowserViewPhase::ready); });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
                if (!step) {
                    ASSERT_TRUE(authoring.outcome->created);
                    copies = authoring.outcome->created->objects;
                    ASSERT_EQ(copies.size(), sources.size());
                    for (size_t i = 0; i < copies.size(); ++i) {
                        EXPECT_EQ(copies[i].type, sources[i].type);
                    }
                }
                const auto& delta = std::get<AreaMembershipDelta>(views.area_updates[index].snapshot);
                EXPECT_EQ(delta.context.subscription, subscription);
                EXPECT_TRUE(delta.tiles.empty());
                EXPECT_EQ(delta.removed.size(), step == 1 ? copies.size() : 0);
                EXPECT_EQ(delta.inserted.objects.size(), step == 1 ? 0 : copies.size());
                if (step != 1) {
                    for (size_t i = 0; i < copies.size(); ++i) {
                        const auto inserted = std::ranges::find(delta.inserted.objects, copies[i], &ViewObject::object);
                        ASSERT_NE(inserted, delta.inserted.objects.end());
                        EXPECT_EQ(inserted->position, expected_poses.poses[i].position);
                        EXPECT_EQ(inserted->orientation, expected_poses.poses[i].orientation);
                    }
                }
                ASSERT_TRUE(install_browser_area_updates(views, {&request, 1}, now(), error)) << error;
                await([&] { return views.area_updates[index].phase == BrowserViewPhase::live; });
                ASSERT_FALSE(HasFatalFailure());
                const auto& installed = std::get<AreaViewSnapshot>(require_row(row()).snapshot);
                EXPECT_EQ(installed.view.objects.size(), sources.size() * (step == 1 ? 1 : 2));
                for (const auto& original : snapshot.view.objects) {
                    const auto retained = std::ranges::find(installed.view.objects, original.object, &ViewObject::object);
                    ASSERT_NE(retained, installed.view.objects.end());
                    EXPECT_EQ(retained->position, original.position);
                    EXPECT_EQ(retained->orientation, original.orientation);
                }
            }
            authoring.outcome.reset();
            authoring.member_edit = draft; // Both hooks are occupied; reject the entire batch.
            await([&] { return authoring.outcome && !authoring.acknowledgment; });
            ASSERT_FALSE(HasFatalFailure());
            EXPECT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::rejected) << authoring.diagnostic;
            EXPECT_NE(authoring.diagnostic.find("unoccupied door hook"), std::string::npos);
            EXPECT_EQ(std::get<AreaViewSnapshot>(require_row(row()).snapshot).view.objects.size(), sources.size() * 2);
            EXPECT_FALSE(browser_session.complete[found->id - 1]);
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            EXPECT_EQ(detail::read_workspace_file(project / "shared/selected.caf.json", workspace_document_limit), source);
        } else {
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            EXPECT_EQ(WEXITSTATUS(child.status), 0);
            const auto saved = Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", workspace_document_limit));
            for (const auto* collection : {"doors", "waypoints"}) {
                if (native[collection].empty()) { continue; }
                ASSERT_EQ(saved[collection].size(), 2u);
                EXPECT_EQ(saved[collection][0], native[collection][0]);
                EXPECT_NE(saved[collection][1]["object"]["uuid"], native[collection][0]["object"]["uuid"]);
            }
            EXPECT_EQ(saved["doors"][1]["object"]["future_door_data"], native["doors"][0]["object"]["future_door_data"]);
        }
        close_browser_connection(browser_connection);
        close_browser_session(browser_session);
        browser_connection.authoring = {};
        fs::remove_all(cache);
        cache.clear();
    }
    EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", workspace_document_limit), module_source);
}

TEST_F(WorkspaceStartup, ReceivedDoorDuplicateUsesNwnHooksAndRecoversHistory)
{
    check_duplicate_placements(false);
}

TEST_F(WorkspaceStartup, ReceivedMixedDuplicatePreservesSelectionOrderAndNwnPlacement)
{
    check_duplicate_placements(true);
}

class WorkspaceTileStartup : public WorkspaceTypedStartup {
protected:
    void client_tile_recovery(bool remove_member);
    void client_creation_recovery(bool placement, bool two_clients = false, bool region = false);

    void SetUp() override
    {
        WorkspaceTypedStartup::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        auto script = detail::read_workspace_file(stdlib / profile / "profile.smalls", workspace_document_limit);
        script += R"(
import core.display as D;
import core.types as T;
fn project_marker_displays(objects: array!(object)): array!(D.MarkerDisplay) {
    if (A.len(objects) != 0) { panic("Tile fixture contains unexpected markers"); }
    return {};
}
fn project_sound_displays(objects: array!(object)): array!(D.SoundDisplay) {
    if (A.len(objects) != 0) { panic("Tile fixture contains unexpected sounds"); }
    return {};
}
fn project_creature_names(objects: array!(object), last: array!(bool)): array!(T.TextRef) {
    if (A.len(objects) != 0 || A.len(last) != 0) { panic("Tile fixture contains unexpected creatures"); }
    return {};
}
fn tile_assignments(): array!(R.TileAssignment) {
    return {R.tile_assignment("startup_replay_test.Terrain", "elevation", R.tile_height)};
}
fn validate_tile_rows(_owners: array!(object), _cells: array!(int),
    _before: array!(int), _after: array!(int), _removed: array!(object)): R.Validation {
    return R.validation();
}
fn validate_area_insertions(_area: object, _objects: array!(object),
    _cells: array!(int), _after: array!(int)): R.Validation {
    return R.validation();
}
)";
        write("stdlib/startup_replay_test/profile.smalls", script);
        expected = Json::parse(source);
        const auto baseline = expected["tiles"][0]["height"].get<int32_t>();
        for (size_t i = 0; i < operations.size(); ++i) {
            auto& operation = operations[i];
            operation = {};
            operation.profile = profile;
            operation.owners = {{std::string{document_path}, {}, nw::ObjectType::area}};
            operation.tile_fields = {{{"startup_replay_test.Terrain", "elevation", {INT32_MIN, INT32_MAX}}, nw::AreaTileField::height}};
            operation.tile_grids = {{0, 1, 1, nw::Resref{"recovery_tiles"}}};
            operation.tiles = {{0, 0, 0, baseline + static_cast<int32_t>(i), baseline + static_cast<int32_t>(i + 1)}};
        }
        expected["tiles"][0]["height"] = baseline + 2;
        checkpoint_bytes = detail::encode_workspace_json(expected, workspace_document_limit).size();
    }
};

void WorkspaceTileStartup::client_tile_recovery(bool remove_member)
{
    using namespace nw::toolset;
    write(document_path, source);
    auto expected_file = Json::parse(source);
    const auto now = [] { return detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            ASSERT_TRUE(advance_browser_tile_edits(browser_connection.authoring, true, now(), error)) << error;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << browser_connection.authoring.diagnostic << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    for (int boot = 0; boot < 3; ++boot) {
        SCOPED_TRACE(boot);
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        EXPECT_EQ(Json::parse(detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit)), expected_file);
        browse();
        ASSERT_FALSE(HasFatalFailure());
        browser_session.phase = BrowserPhase::ready;
        auto& views = browser_connection.views;
        ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
        await([&] { return views.discovered; });
        ASSERT_FALSE(HasFatalFailure());
        const auto found = std::ranges::find(browser_session.catalog, "areas/recovered.caf.json", &CatalogResource::path);
        ASSERT_NE(found, browser_session.catalog.end());
        uint64_t request = 0;
        ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), request, error,
            true, true, true))
            << error;
        const auto row = [&]() -> BrowserView* {
            const auto current = std::ranges::find(views.rows, request, &BrowserView::request);
            return current == views.rows.end() ? nullptr : &*current;
        };
        await([&] { return row_phase_is(row(), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        const auto* snapshot = std::get_if<AreaViewSnapshot>(&require_row(row()).snapshot);
        ASSERT_NE(snapshot, nullptr);
        ASSERT_EQ(snapshot->view.tiles.size(), 1u);
        ASSERT_NE(snapshot->tile_generation, 0u);
        ASSERT_EQ(snapshot->tile_fields.size(), 1u);
        EXPECT_EQ(snapshot->tile_fields[0].schema, "startup_replay_test.Terrain");
        EXPECT_EQ(snapshot->tile_fields[0].field, "elevation");
        EXPECT_EQ(snapshot->tile_fields[0].domain, (nw::smalls::TileIntegerDomain{INT32_MIN, INT32_MAX}));
        const auto tile_generation = snapshot->tile_generation;
        const auto height = expected_file["tiles"][0]["height"].get<int32_t>();
        EXPECT_EQ(snapshot->view.tiles[0].height, height);
        ASSERT_EQ(snapshot->view.objects.size(), expected_file["items"].size());
        WorkspaceCaptureQuery query;
        query.tile_grids = {{snapshot->view.area, snapshot->view.width, snapshot->view.height, nw::Resref{snapshot->view.tileset}}};
        query.tiles = {{snapshot->view.area, 0, 1}}; // Fixture declares one public tile field.
        ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
        await([&] { return row_phase_is(row(), BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());
        auto& authoring = browser_connection.authoring;
        ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, tile_generation, now(), error)) << error;
        await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
        ASSERT_EQ(authoring.captured->assignments.tiles.fields.size(), 1u);
        EXPECT_EQ(authoring.captured->assignments.tiles.fields[0].expected, height);
        if (boot < 2) {
            const std::array<nw::smalls::TileFieldDefinition, 1> declarations{{{"startup_replay_test.Terrain", "elevation", nw::AreaTileField::height, {}}}};
            auto changed = snapshot->view.tiles[0];
            ++changed.height;
            const AreaTileEditBatch rows{snapshot->view.area, {{0, snapshot->view.tiles[0], changed}}};
            BrowserTileEdit draft;
            // This transport fixture has no renderer. Its local presentation
            // generation is independent of the server cut (which may be zero).
            const auto publication = static_cast<uint64_t>(boot + 1);
            ASSERT_TRUE(build_browser_tile_edits(*snapshot, declarations, rows, publication, draft, error)) << error;
            if (remove_member && boot == 0) {
                ASSERT_EQ(snapshot->view.objects.size(), 1u);
                draft.removals = {{snapshot->view.area, snapshot->view.objects[0].object}};
            }
            authoring.tile_edit = std::move(draft);
            ASSERT_TRUE(advance_browser_tile_edits(authoring, true, now(), error)) << error;
            await([&] { return authoring.outcome && !authoring.acknowledgment; });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
            ASSERT_EQ(authoring.history.size(), 1u);
            expected_file["tiles"][0]["height"] = height + 1;
            if (remove_member && boot == 0) {
                const auto member = snapshot->view.objects[0].object;
                const auto subscription = require_row(row()).accepted.key.context.subscription;
                const auto index = static_cast<size_t>(row() - views.rows.data());
                ASSERT_LT(index, views.area_updates.size());
                const auto install_combined = [&](bool removed) {
                    await([&] { return views.area_updates[index].phase == BrowserViewPhase::ready; });
                    ASSERT_FALSE(HasFatalFailure());
                    const auto* delta = std::get_if<AreaMembershipDelta>(&views.area_updates[index].snapshot);
                    ASSERT_NE(delta, nullptr);
                    EXPECT_EQ(delta->context.subscription, subscription);
                    EXPECT_EQ(delta->baseline, row()->accepted.key.context.sequence);
                    ASSERT_EQ(delta->tiles.size(), 1u);
                    EXPECT_EQ(delta->removed.size(), removed ? 1u : 0u);
                    EXPECT_EQ(delta->inserted.objects.size(), removed ? 0u : 1u);
                    if (removed) {
                        EXPECT_EQ(delta->removed[0], member);
                    } else {
                        EXPECT_EQ(delta->inserted.objects[0].object, member);
                    }
                    ASSERT_TRUE(install_browser_area_updates(views, {&request, 1}, now(), error)) << error;
                    await([&] { return views.area_updates[index].phase == BrowserViewPhase::live; });
                    ASSERT_FALSE(HasFatalFailure());
                    const auto& installed = std::get<AreaViewSnapshot>(require_row(row()).snapshot);
                    EXPECT_EQ(installed.view.tiles[0].height, height + (removed ? 1 : 0));
                    ASSERT_EQ(installed.view.objects.size(), removed ? 0u : 1u);
                    if (!removed) { EXPECT_EQ(installed.view.objects[0].object, member); }
                    EXPECT_EQ(row()->request, request);
                };
                install_combined(true);
                ASSERT_FALSE(HasFatalFailure());
                for (const bool redo : {false, true}) {
                    ASSERT_TRUE(submit_browser_history(authoring, redo, now(), error)) << error;
                    await([&] { return authoring.outcome && !authoring.acknowledgment; });
                    ASSERT_FALSE(HasFatalFailure());
                    ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
                    ASSERT_EQ(authoring.history.size(), 1u);
                    EXPECT_EQ(authoring.history.front().phase, redo ? ObjectHistoryPhase::applied : ObjectHistoryPhase::undone);
                    install_combined(redo);
                    ASSERT_FALSE(HasFatalFailure());
                }
                EXPECT_FALSE(browser_session.complete[found->id - 1]);
                expected_file["items"] = Json::array();
                ASSERT_TRUE(close_browser_views(views, {&request, 1}, now(), error)) << error;
                await([&] { return row() == nullptr; });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_TRUE(submit_browser_history(authoring, false, now(), error)) << error;
                await([&] { return authoring.outcome && !authoring.acknowledgment; });
                ASSERT_FALSE(HasFatalFailure());
                EXPECT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::rejected);
                ASSERT_EQ(authoring.history.size(), 1u);
                EXPECT_EQ(authoring.history.front().phase, ObjectHistoryPhase::applied);
            }
        }
        if (boot == 0) {
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            ASSERT_TRUE(WIFSIGNALED(child.status));
            EXPECT_EQ(detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit), source);
        } else {
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            EXPECT_EQ(WEXITSTATUS(child.status), 0);
            EXPECT_EQ(Json::parse(detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit)), expected_file);
        }
        close_browser_connection(browser_connection);
        close_browser_session(browser_session);
        browser_connection.authoring = {};
        fs::remove_all(cache);
        cache.clear();
    }
    EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", workspace_document_limit), module_source);
}

TEST_F(WorkspaceTileStartup, RealClientTileCommitSurvivesServerKillAndCleanShutdown)
{
    client_tile_recovery(false);
}

void WorkspaceTileStartup::client_creation_recovery(bool placement, bool two_clients, bool region)
{
    using namespace nw::toolset;
#ifdef ROLLNW_TEST_CLIENT_SCENES
    BrowserConnection mirror;
    BrowserSession mirror_session;
    struct Presentation {
        nw::render::viewer::PreviewRenderResources resources{nullptr};
        nw::render::viewer::ViewerSession viewer{resources};
        BrowserAreaPresentation area;
        const nw::render::viewer::PreviewScene* scene = nullptr;
        uint64_t generation = 0, subscription = 0, request = 0;
        glm::vec3 position{}, target{};
    } presentations[2];
    const auto native_count = nw::kernel::objects().object_count();
    auto cleanup = create_scope_exit([&] {
        for (auto& presentation : presentations) {
            presentation.viewer.clear();
        }
        if (two_clients) { nw::kernel::resman().unload_module(); }
        close_browser_connection(mirror);
        close_browser_session(mirror_session);
    });
#else
    ASSERT_FALSE(two_clients);
#endif
    auto script = detail::read_workspace_file(stdlib / profile / "profile.smalls", workspace_document_limit);
    script += R"(
import core.object as O;
import core.math as M;
fn prepare_area_placements(_area: object, objects: array!(object), poses: array!(float)): R.Validation {
    for (var i = 0; i < A.len(objects); i += 1) {
        var p = i * 9;
        if (!O.set_position(objects[i], M.make_vec3(poses[p], poses[p + 1], poses[p + 2]))
            || !O.set_orientation(objects[i], M.make_vec3(poses[p + 3], poses[p + 4], poses[p + 5]))
            || !O.set_scale(objects[i], M.make_vec3(poses[p + 6], poses[p + 7], poses[p + 8]))) {
            return R.validation(R.validation_unavailable, "Placement fixture setter failed");
        }
    }
    return R.validation();
}
fn prepare_area_duplicates(_area: object, _sources: array!(object), _copies: array!(object)): R.Validation {
    return R.validation();
}
)";
    write("stdlib/startup_replay_test/profile.smalls", script);
    write(document_path, source);
    auto expected_file = Json::parse(source);
    auto blueprint = expected_file["items"][0].dump();
    const auto blueprint_path = region ? "shared/recovery_region.utt.json" : "shared/recovery_item.uti.json";
    const auto collection = region ? "triggers" : "items";
    const size_t inserted_index = region ? 0 : 1;
    if (region) {
        auto* trigger = nw::kernel::objects().make<nw::Trigger>();
        ASSERT_NE(trigger, nullptr);
        trigger->resref = nw::Resref{"recovery_region"};
        Json native;
        ASSERT_TRUE(nw::serialize(trigger, native, nw::SerializationProfile::instance));
        nw::kernel::objects().destroy(trigger->handle());
        native["object"]["future_region_data"] = Json{{"keep", true}};
        blueprint = native.dump();
    }
    if (placement) { write(blueprint_path, blueprint); }
    WorkspacePlacementPose dropped{{2, 3, 0}, {0, 1, 0}, {2, 2, 2}};
    // The custom profile permits geometry on an Item: transport and durable
    // recovery must not embed the NWN trigger/encounter policy.
    if (!two_clients || region) { dropped.points = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}; }
    const auto now = [] { return detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
#ifdef ROLLNW_TEST_CLIENT_SCENES
            if (mirror.sockets) { ASSERT_TRUE(pump_browser_connection(mirror, mirror_session)) << mirror_session.diagnostic; }
#endif
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << browser_connection.authoring.diagnostic << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    for (int boot = 0; boot < 3; ++boot) {
        SCOPED_TRACE(boot);
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        const auto recovered = Json::parse(detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit));
        if (boot == 1) {
            ASSERT_EQ(recovered[collection].size(), inserted_index + 1);
            const auto uuid = recovered[collection][inserted_index]["object"]["uuid"].get<std::string>();
            ASSERT_TRUE(uuids::uuid::from_string(uuid).has_value());
            EXPECT_NE(uuid, item_uuid);
            auto copy = region ? Json::parse(blueprint) : expected_file["items"][0];
            copy["object"]["uuid"] = uuid;
            if (placement) {
                // Blueprint fields overlay native instance defaults. Unlike a
                // duplicate, a newly composed instance supplies absent defaults.
                copy["object"]["comment"] = "";
                copy["components"]["location"]["position"] = {2, 3, 0};
                copy["components"]["location"]["orientation"] = {0, 1, 0};
                copy["components"]["scale"] = {2, 2, 2};
                if (!dropped.points.empty()) {
                    copy["components"]["geometry"] = Json::array({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}});
                }
            }
            expected_file[collection].push_back(std::move(copy));
        }
        EXPECT_EQ(recovered, expected_file);
        browse();
        ASSERT_FALSE(HasFatalFailure());
        browser_session.phase = BrowserPhase::ready;
        auto& views = browser_connection.views;
        ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
        await([&] { return views.discovered; });
        ASSERT_FALSE(HasFatalFailure());
        const auto found = std::ranges::find(browser_session.catalog, "areas/recovered.caf.json", &CatalogResource::path);
        ASSERT_NE(found, browser_session.catalog.end());
        uint64_t request = 0;
        ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), request, error,
            true, true, true))
            << error;
        const auto row = [&]() -> BrowserView* {
            const auto current = std::ranges::find(views.rows, request, &BrowserView::request);
            return current == views.rows.end() ? nullptr : &*current;
        };
        await([&] { return row_phase_is(row(), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        const auto* snapshot = std::get_if<AreaViewSnapshot>(&require_row(row()).snapshot);
        ASSERT_NE(snapshot, nullptr);
        ASSERT_EQ(snapshot->view.objects.size(), boot == 0 ? 1u : 2u);
        const auto generation = snapshot->tile_generation;
        WorkspaceCaptureQuery query;
        const auto area = snapshot->view.area;
        const auto original = snapshot->view.objects.front().object;
        if (placement) {
            query.preview_area = area;
            query.preview_sources = {{region ? "recovery_region" : "recovery_item",
                static_cast<uint32_t>(region ? nw::ResourceType::utt : nw::ResourceType::uti)}};
        } else {
            query.removals = {{area, original}};
        }
#ifdef ROLLNW_TEST_CLIENT_SCENES
        const auto mount = [&](BrowserSession& session) {
            nw::kernel::resman().unfreeze();
            ASSERT_TRUE(nw::kernel::resman().load_module(session.resources_path));
            nw::kernel::resman().build_registry();
            ASSERT_TRUE(publish_browser_resources(session, nw::kernel::resman(), error)) << error;
        };
        if (two_clients) {
            ASSERT_TRUE(start_browser_session(mirror_session, project / "mirror-cache", error)) << error;
            const auto startup = Json::parse(detail::read_workspace_file(project / "ready.json", 1024));
            ASSERT_TRUE(connect_browser(mirror, mirror_session, startup.at("port").get<uint16_t>(), {}, error)) << error;
            await([&] { return mirror_session.phase == BrowserPhase::finalize; });
            ASSERT_FALSE(HasFatalFailure());
            mirror_session.phase = BrowserPhase::ready;
            ASSERT_TRUE(enable_browser_views(mirror_session, mirror.views, now(), error)) << error;
            await([&] { return mirror.views.discovered; });
            ASSERT_FALSE(HasFatalFailure());
            uint64_t mirror_request = 0;
            ASSERT_TRUE(open_browser_area(mirror_session, mirror.views, found->id, true, now(), mirror_request, error, true, true, true)) << error;
            await([&] { return mirror.views.rows[0].phase == BrowserViewPhase::ready; });
            ASSERT_FALSE(HasFatalFailure());
            EXPECT_NE(browser_session.directory, mirror_session.directory);
            for (size_t peer = 0; peer < 2; ++peer) {
                auto& session = peer ? mirror_session : browser_session;
                auto& connection = peer ? mirror : browser_connection;
                auto& destination = presentations[peer];
                mount(session);
                ASSERT_FALSE(HasFatalFailure());
                const auto& baseline = std::get<AreaViewSnapshot>(connection.views.rows[0].snapshot);
                NwnAreaAssets assets;
                ASSERT_TRUE(begin_nwn_area_assets(session, nw::kernel::resman(), {&baseline, 1}, nw::ObjectVisualRenderMode::toolset, assets, error)) << error;
                await([&] {
                    const auto phase = advance_nwn_area_assets(session, nw::kernel::resman(), assets);
                    EXPECT_NE(phase, NwnTileAssetPhase::failed) << assets.tiles.diagnostic;
                    return phase == NwnTileAssetPhase::ready || phase == NwnTileAssetPhase::failed;
                });
                ASSERT_FALSE(HasFailure());
                ASSERT_TRUE(publish_nwn_area_assets(session, nw::kernel::resman(), assets, error)) << error;
                ASSERT_TRUE(install_browser_area_presentation(session, connection.views, connection.views.rows[0].request,
                    assets, destination.viewer, destination.area, now(), error))
                    << error;
                destination.scene = destination.viewer.scene();
                destination.generation = destination.viewer.scene_generation();
                destination.subscription = destination.area.context.subscription;
                destination.request = destination.area.area_request;
                destination.viewer.camera().set_free_view({5.0f + 3.0f * static_cast<float>(peer), -7.0f, 9.0f}, {1, 2, 0});
                destination.position = destination.viewer.camera().get_position();
                destination.target = destination.viewer.camera().get_target();
            }
        } else
#endif
        {
            ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
        }
        await([&] { return row_phase_is(row(), BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());
        if (boot == 0) {
            auto& authoring = browser_connection.authoring;
            ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, generation, now(), error)) << error;
            await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
            await([&] { return authoring.captured.has_value(); });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
            WorkspaceIntent intent;
            intent.kind = placement ? WorkspaceIntentKind::place_members : WorkspaceIntentKind::duplicate_members;
            intent.assignments = authoring.captured->assignments;
            intent.members = authoring.captured->removals;
            nw::ObjectHandle preview_object;
            if (placement) {
                auto& preview = browser_connection.preview;
                await([&] { return preview.snapshot && preview.receiver.phase == ViewTransferPhase::complete && preview.receiver.pending; });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_EQ(preview.snapshot->view.objects.size(), 1u);
                preview_object = preview.snapshot->view.objects.front().object;
                intent.drop = {authoring.captured->request, area, {dropped}};
#ifdef ROLLNW_TEST_CLIENT_SCENES
                if (two_clients && !region) {
                    mount(browser_session);
                    ASSERT_FALSE(HasFatalFailure());
                    auto& destination = presentations[0];
                    BrowserPreviewAssets ghost;
                    await([&] {
                        const bool preview_ready = advance_browser_preview_assets(browser_session, views, preview,
                            destination.viewer, destination.area, now(), ghost, error);
                        EXPECT_TRUE(error.empty()) << error;
                        return preview_ready || !error.empty();
                    });
                    ASSERT_FALSE(HasFailure());
                    ASSERT_TRUE(install_browser_preview_ghost(browser_session, views, preview,
                        destination.viewer, destination.area, now(), ghost, error))
                        << error;
                    const nw::ObjectSpatialState pose{preview_object, area.id, dropped.position, dropped.orientation, dropped.scale};
                    ASSERT_TRUE(move_browser_preview_ghosts(browser_session, views, preview,
                        destination.viewer, destination.area, now(), ghost, {&pose, 1}, error))
                        << error;
                    EXPECT_EQ(destination.viewer.scene()->area_objects.size(), 2u);
                    EXPECT_EQ(presentations[1].viewer.scene()->area_objects.size(), 1u);
                    EXPECT_EQ(std::get<AreaViewSnapshot>(views.rows[0].snapshot).view.objects.size(), 1u);
                    EXPECT_EQ(std::get<AreaViewSnapshot>(mirror.views.rows[0].snapshot).view.objects.size(), 1u);
                    EXPECT_EQ(nw::kernel::objects().object_count(), native_count);
                    ASSERT_TRUE(remove_browser_preview_ghost(destination.viewer, ghost, error)) << error;
                    EXPECT_EQ(destination.viewer.scene()->area_objects.size(), 1u);
                    EXPECT_EQ(destination.viewer.scene(), destination.scene);
                    EXPECT_EQ(destination.viewer.scene_generation(), destination.generation);
                    EXPECT_EQ(destination.viewer.camera().get_position(), destination.position);
                    EXPECT_EQ(destination.viewer.camera().get_target(), destination.target);
                }
#endif
            }
            ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
            await([&] { return authoring.outcome && !authoring.acknowledgment; });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
            EXPECT_EQ(authoring.outcome->outcome.commit, 1);
            ASSERT_TRUE(authoring.outcome->created) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
            EXPECT_EQ(authoring.outcome->created->world, browser_session.dependencies.world);
            EXPECT_EQ(authoring.outcome->created->generation, browser_session.generation);
            EXPECT_EQ(authoring.outcome->created->area, area);
            ASSERT_EQ(authoring.outcome->created->objects.size(), 1u);
            EXPECT_NE(authoring.outcome->created->objects.front(), original);
            if (placement) { EXPECT_EQ(authoring.outcome->created->objects.front(), preview_object); }
#ifdef ROLLNW_TEST_CLIENT_SCENES
            if (two_clients) {
                for (size_t change = 0; change < 3; ++change) {
                    if (change) { ASSERT_TRUE(submit_browser_history(authoring, change == 2, now(), error)) << error; }
                    await([&] { return authoring.outcome && !authoring.acknowledgment
                                    && views.area_updates[0].phase == BrowserViewPhase::ready
                                    && mirror.views.area_updates[0].phase == BrowserViewPhase::ready; });
                    ASSERT_FALSE(HasFatalFailure());
                    ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
                    for (size_t peer = 0; peer < 2; ++peer) {
                        auto& session = peer ? mirror_session : browser_session;
                        auto& connection = peer ? mirror : browser_connection;
                        auto& destination = presentations[peer];
                        mount(session);
                        ASSERT_FALSE(HasFatalFailure());
                        BrowserMembershipAssets assets;
                        await([&] {
                            const bool assets_ready = advance_browser_membership_assets(session, connection.views,
                                destination.viewer, destination.area, now(), assets, error);
                            EXPECT_TRUE(error.empty()) << error;
                            return assets_ready || !error.empty();
                        });
                        ASSERT_FALSE(HasFailure());
                        ASSERT_TRUE(install_browser_area_membership_presentation(session, connection.views, assets.key,
                            assets.resource_generation, assets.publication, assets.scenes, destination.viewer, destination.area, now(), error))
                            << error;
                        EXPECT_EQ(destination.viewer.scene(), destination.scene);
                        EXPECT_EQ(destination.viewer.scene_generation(), destination.generation);
                        EXPECT_EQ(destination.viewer.camera().get_position(), destination.position);
                        EXPECT_EQ(destination.viewer.camera().get_target(), destination.target);
                        EXPECT_EQ(destination.area.context.subscription, destination.subscription);
                        EXPECT_EQ(connection.views.rows[0].request, destination.request);
                        EXPECT_EQ(nw::kernel::objects().object_count(), native_count);
                        const auto& objects = destination.viewer.scene()->area_objects;
                        EXPECT_EQ(objects.size(), change == 1 ? 1u : 2u);
                        EXPECT_NE(std::ranges::find(objects, original), objects.end());
                        EXPECT_EQ(std::ranges::find(objects, preview_object) != objects.end(), change != 1);
                        const auto& installed = std::get<AreaViewSnapshot>(connection.views.rows[0].snapshot);
                        const auto inserted = std::ranges::find(installed.view.objects, preview_object, &ViewObject::object);
                        if (change != 1) {
                            ASSERT_NE(inserted, installed.view.objects.end());
                            EXPECT_EQ(inserted->position, dropped.position);
                            EXPECT_EQ(inserted->orientation, dropped.orientation);
                            EXPECT_EQ(inserted->scale, dropped.scale);
                            if (region) {
                                const auto shape = std::ranges::find(installed.view.toolset.objects,
                                    static_cast<uint32_t>(inserted - installed.view.objects.begin()), &ViewToolsetObject::object);
                                ASSERT_NE(shape, installed.view.toolset.objects.end());
                                ASSERT_EQ(shape->points.count, dropped.points.size());
                                ASSERT_LE(shape->points.first + shape->points.count, installed.view.toolset.points.size());
                                const auto points = std::span{installed.view.toolset.points}.subspan(shape->points.first, shape->points.count);
                                EXPECT_TRUE(std::ranges::equal(points, dropped.points));
                                const auto& ranges = destination.viewer.scene()->debug_shape_object_ranges;
                                const auto rendered = std::ranges::find(ranges, preview_object, &nw::render::viewer::DebugShapeObjectRange::object);
                                ASSERT_NE(rendered, ranges.end());
                                EXPECT_GT(rendered->vertex_count, 0u);
                                EXPECT_EQ(rendered->root_position, dropped.position);
                            }
                        } else if (region) {
                            EXPECT_TRUE(installed.view.toolset.points.empty());
                            const auto& ranges = destination.viewer.scene()->debug_shape_object_ranges;
                            EXPECT_EQ(std::ranges::find(ranges, preview_object, &nw::render::viewer::DebugShapeObjectRange::object), ranges.end());
                        }
                        EXPECT_FALSE(session.complete[found->id - 1]);
                    }
                    await([&] { return views.area_updates[0].phase == BrowserViewPhase::live
                                    && mirror.views.area_updates[0].phase == BrowserViewPhase::live; });
                    ASSERT_FALSE(HasFatalFailure());
                }
                child.stop();
                ASSERT_TRUE(WIFEXITED(child.status));
                EXPECT_EQ(WEXITSTATUS(child.status), 0);
                const auto saved = Json::parse(detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit));
                ASSERT_EQ(saved[collection].size(), inserted_index + 1);
                EXPECT_EQ(saved[collection][inserted_index]["components"]["location"]["position"], Json::array({2, 3, 0}));
                if (region) { EXPECT_EQ(saved[collection][inserted_index]["components"]["geometry"], Json::array({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}})); }
                EXPECT_EQ(detail::read_workspace_file(project / blueprint_path, workspace_document_limit), blueprint);
                EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", workspace_document_limit), module_source);
                return;
            }
#endif
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            ASSERT_TRUE(WIFSIGNALED(child.status));
            EXPECT_EQ(detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit), source);
        } else {
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            EXPECT_EQ(WEXITSTATUS(child.status), 0);
            EXPECT_EQ(Json::parse(detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit)), expected_file);
        }
        close_browser_connection(browser_connection);
        close_browser_session(browser_session);
        browser_connection.authoring = {};
        fs::remove_all(cache);
        cache.clear();
    }
    EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", workspace_document_limit), module_source);
    if (placement) { EXPECT_EQ(detail::read_workspace_file(project / blueprint_path, workspace_document_limit), blueprint); }
}

TEST_F(WorkspaceTileStartup, RealClientDuplicateSurvivesServerKillAndCleanShutdown)
{
    client_creation_recovery(false);
}

TEST_F(WorkspaceTileStartup, RealClientPlacementSurvivesServerKillAndCleanShutdown)
{
    client_creation_recovery(true);
}

class WorkspaceRegionStartup : public WorkspaceTileStartup {
protected:
    void SetUp() override
    {
        region_schema = true;
        WorkspaceTileStartup::SetUp();
    }
};

TEST_F(WorkspaceRegionStartup, RealClientRegionPlacementSurvivesServerKillAndCleanShutdown)
{
    client_creation_recovery(true, false, true);
}

#ifdef ROLLNW_TEST_CLIENT_SCENES
TEST_F(WorkspaceTileStartup, PlacementUndoRedoKeepsTwoIndependentClientScenes)
{
    client_creation_recovery(true, true);
}

TEST_F(WorkspaceRegionStartup, RegionPlacementUndoRedoKeepsTwoIndependentClientScenes)
{
    client_creation_recovery(true, true, true);
}
#endif

TEST_F(WorkspaceTileStartup, RealClientCombinedCommitSurvivesServerKillAndCleanShutdown)
{
    client_tile_recovery(true);
}

TEST_F(WorkspaceTileStartup, ActualHostReplaysTilesBeforeReadinessAndRestartsCleanly)
{
    journal();
    ASSERT_FALSE(HasFatalFailure());
    std::string checkpoint;
    for (size_t boot = 0; boot < 2; ++boot) {
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        const auto bytes = detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit);
        EXPECT_EQ(Json::parse(bytes), expected);
        if (!boot) { checkpoint = bytes; }
        EXPECT_EQ(bytes, checkpoint);
        child.stop();
        ASSERT_TRUE(WIFEXITED(child.status));
        EXPECT_EQ(WEXITSTATUS(child.status), 0);
        ASSERT_TRUE(store.open(project, error)) << error;
        EXPECT_FALSE(store.fenced());
        EXPECT_EQ(store.files_sequence(), 2);
        EXPECT_EQ(store.commit_sequence(), 2);
        receipts();
        std::vector<WorkspaceRecoveryRecord> records;
        ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
        EXPECT_TRUE(records.empty());
        store.close();
    }
    EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", workspace_document_limit), module_source);
}

TEST_F(WorkspaceTileStartup, LateTileConflictRetainsAcceptedTailAndOriginalSources)
{
    ++operations[1].tiles[0].expected;
    ++operations[1].tiles[0].desired;
    failed_start("Tile assignment source or version changed");
}

TEST_F(WorkspaceTileStartup, ProfileTileRejectionRetainsAcceptedTailAndOriginalSources)
{
    auto script = detail::read_workspace_file(stdlib / profile / "profile.smalls", workspace_document_limit);
    const auto accepted = script.find("return R.validation();");
    ASSERT_NE(accepted, std::string::npos);
    script.replace(accepted, std::string_view{"return R.validation();"}.size(),
        "return R.validation(R.validation_rejected, \"fixture terrain rejection\");");
    write("stdlib/startup_replay_test/profile.smalls", script);
    failed_start("fixture terrain rejection");
}

TEST_F(WorkspaceTypedStartup, ActualHostCheckpointsTypedTailBeforeReadinessAndRestartsCleanly)
{
    journal();
    ASSERT_FALSE(HasFatalFailure());
    std::string checkpoint;
    uint64_t previous_world = 0;
    for (size_t boot = 0; boot < 2; ++boot) {
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        const auto bytes = detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit);
        EXPECT_EQ(Json::parse(bytes), expected);
        EXPECT_EQ(bytes.size(), checkpoint_bytes);
        if (boot == 0) { checkpoint = bytes; }
        EXPECT_EQ(bytes, checkpoint);
        browse();
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_NE(browser_session.dependencies.world, previous_world);
        previous_world = browser_session.dependencies.world;
        const auto found = std::ranges::find(browser_session.catalog, "areas/recovered.caf.json", &CatalogResource::path);
        ASSERT_NE(found, browser_session.catalog.end());
        EXPECT_EQ(found->name, "Recovered final area");
        EXPECT_EQ(found->size, checkpoint.size());
        ASSERT_LT(checkpoint.size(), browser_chunk_size);
        BrowserMessage resource{.kind = BrowserMessageKind::resources_request, .world = browser_session.dependencies.world, .generation = browser_session.generation, .request = 1, .resources = {{found->id, 0}}};
        std::string wire;
        ASSERT_TRUE(encode_browser_messages({&resource, 1}, {&wire, 1}));
        auto reply = exchange(wire);
        std::string_view view = reply;
        BrowserMessage chunk;
        ASSERT_TRUE(decode_browser_messages({&view, 1}, {&chunk, 1}));
        ASSERT_EQ(chunk.kind, BrowserMessageKind::chunks);
        ASSERT_EQ(chunk.chunks.size(), 1u);
        EXPECT_EQ(chunk.chunks[0].bytes, checkpoint);
        const WorkspaceStreamMessage discover;
        ASSERT_TRUE(encode_workspace_streams({&discover, 1}, {&wire, 1}));
        reply = exchange(wire);
        view = reply;
        WorkspaceReady recovered;
        ASSERT_TRUE(decode_workspace_readiness({&view, 1}, {&recovered, 1}));
        EXPECT_EQ(recovered.commit, 2);
        EXPECT_EQ(recovered.files_written, 2);
        EXPECT_TRUE(recovered.can_edit);
        EXPECT_EQ(recovered.typed_version, 1u);
        EXPECT_EQ(recovered.operations, 0u);
        nw::toolset::close_browser_connection(browser_connection);
        nw::toolset::close_browser_session(browser_session);
        fs::remove_all(cache);
        cache.clear();
        child.stop();
        ASSERT_TRUE(WIFEXITED(child.status));
        EXPECT_EQ(WEXITSTATUS(child.status), 0);
        ASSERT_TRUE(store.open(project, error)) << error;
        EXPECT_FALSE(store.fenced());
        EXPECT_EQ(store.files_sequence(), 2);
        EXPECT_EQ(store.pending_sequence(), 0);
        receipts();
        std::vector<WorkspaceRecoveryRecord> records;
        ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
        EXPECT_TRUE(records.empty());
        std::vector<WorkspaceDirtyDocument> dirty;
        ASSERT_TRUE(store.read_dirty_documents(dirty, error)) << error;
        EXPECT_TRUE(dirty.empty());
        store.close();
    }
    EXPECT_EQ(Json::parse(checkpoint)["items"][0]["object"]["uuid"].get<std::string>(), item_uuid);
    EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", workspace_document_limit), module_source);
}

TEST_F(WorkspaceTypedStartup, DependencyOnlySourceLoadsBeforeReadinessAndRemainsUnwritten)
{
    const auto dependency = dependency_source();
    journal();
    ASSERT_FALSE(HasFatalFailure());
    for (size_t boot = 0; boot < 2; ++boot) {
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        EXPECT_EQ(Json::parse(detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit)), expected);
        EXPECT_EQ(detail::read_workspace_file(project / "shared/areas/dependency.caf.json", workspace_document_limit), dependency);
        child.stop();
        ASSERT_TRUE(WIFEXITED(child.status));
        EXPECT_EQ(WEXITSTATUS(child.status), 0);
        ASSERT_TRUE(store.open(project, error)) << error;
        EXPECT_EQ(store.files_sequence(), 2);
        EXPECT_EQ(store.commit_sequence(), 2);
        receipts();
        std::vector<WorkspaceDirtyDocument> dirty;
        ASSERT_TRUE(store.read_dirty_documents(dirty, error)) << error;
        EXPECT_TRUE(dirty.empty());
        store.close();
    }
}

TEST_F(WorkspaceTypedStartup, LateDependencyConflictRetainsJournalAndBothSources)
{
    const auto dependency = dependency_source();
    operations[1].dependencies.expected.integers[0] = 8;
    failed_start("expected value");
    EXPECT_EQ(detail::read_workspace_file(project / "shared/areas/dependency.caf.json", workspace_document_limit), dependency);
}

TEST_F(WorkspaceTypedStartup, ChangedProfileRejectsBeforeReadinessAndRetainsAcceptedTail)
{
    operations[0].profile = "different_profile";
    failed_start("Workspace operation profile differs");
}

TEST_F(WorkspaceTypedStartup, UnknownDescendantUuidRejectsBeforeReadinessAndRetainsAcceptedTail)
{
    auto found = std::ranges::find(operations[0].owners, nw::ObjectType::item, &WorkspaceObjectTarget::type);
    ASSERT_NE(found, operations[0].owners.end());
    found->uuid = *uuids::uuid::from_string("99999999-1234-4234-8234-123456789abc");
    failed_start("Unknown workspace descendant UUID");
}

TEST_F(WorkspaceTypedStartup, LateBeforeValueMismatchNeverCheckpointsPartiallyReplayedWorld)
{
    ASSERT_EQ(operations[1].before.integers.size(), 1u);
    operations[1].before.integers[0] = 12; // First accepted record produces 11.
    failed_start("expected value");
}

TEST_F(WorkspaceTypedStartup, MissingDescendantUuidNeverBootstrapsDuringRecovery)
{
    auto native = Json::parse(source);
    native["items"][0]["object"].erase("uuid");
    source = native.dump();
    failed_start("existing nonnil descendant UUIDs");
}

TEST_F(WorkspaceTypedStartup, InsufficientCheckpointReservationRetainsSourceAndAcceptedTail)
{
    ASSERT_GT(checkpoint_bytes, source.size());
    --checkpoint_bytes;
    failed_start("Workspace JSON exceeds byte limit");
}

TEST_F(WorkspaceStartup, ModuleVariableBatchRecoversAfterHostCrashWithoutRewritingOtherFields)
{
    using namespace nw::toolset;
    auto native = Json::parse(module_bytes(false));
    native["locals"] = {{"score", {{"integer", 7}, {"string", "preserved sibling"}}},
        {"drop", {{"integer", 9}}}};
    native["authoring_source_marker"] = {{"preserve", Json::array({1, "two", nullptr})}};
    const auto before = native.dump();
    write("shared/module.ifo.json", before);
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << browser_session.diagnostic << " / " << browser_connection.authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    for (int restart = 0; restart < 2; ++restart) {
        SCOPED_TRACE(restart);
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        browse();
        ASSERT_FALSE(HasFatalFailure());
        browser_session.phase = BrowserPhase::ready;
        auto& views = browser_connection.views;
        ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
        await([&] { return views.discovered; });
        ASSERT_FALSE(HasFatalFailure());
        uint64_t request = 0;
        ASSERT_TRUE(open_browser_module(browser_session, views, nw::LanguageID::english, now(), request, error)) << error;
        const auto row = [&]() -> BrowserView* {
            const auto matched = std::ranges::find(views.rows, request, &BrowserView::request);
            return matched == views.rows.end() ? nullptr : &*matched;
        };
        await([&] { return row_phase_is(row(), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        const auto target = row()->accepted.module;
        ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
        await([&] { return row_phase_is(row(), BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());
        auto& authoring = browser_connection.authoring;
        ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, 1, now(), error)) << error;
        await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        WorkspaceCaptureQuery query;
        query.variables = {{target, "score", nw::ScalarVariableType::integer},
            {target, "renamed", nw::ScalarVariableType::integer},
            {target, "drop", nw::ScalarVariableType::integer},
            {target, "added", nw::ScalarVariableType::string}};
        ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
        const auto& rows = authoring.captured->assignments.variables;
        ASSERT_EQ(rows.size(), 4u);
        EXPECT_EQ(rows[0].values.expected_present, !restart);
        EXPECT_EQ(rows[1].values.expected_present, bool(restart));
        EXPECT_EQ(rows[2].values.expected_present, !restart);
        EXPECT_EQ(rows[3].values.expected_present, bool(restart));
        if (restart) {
            EXPECT_EQ(rows[1].values.expected.integer, 33);
            EXPECT_EQ(rows[3].values.expected.string, "recovered text");
        } else {
            EXPECT_EQ(rows[0].values.expected.integer, 7);
            EXPECT_EQ(rows[2].values.expected.integer, 9);
        }
        if (!restart) {
            WorkspaceIntent intent;
            intent.assignments = authoring.captured->assignments;
            auto& changes = intent.assignments.variables;
            changes[0].values.desired_present = false;
            changes[0].values.desired.integer = 0;
            changes[1].values.desired_present = true;
            changes[1].values.desired.integer = 33;
            changes[2].values.desired_present = false;
            changes[2].values.desired.integer = 0;
            changes[3].values.desired_present = true;
            changes[3].values.desired.string = "recovered text";
            ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
            await([&] { return authoring.outcome && !authoring.acknowledgment; });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
        }
        close_browser_connection(browser_connection);
        close_browser_session(browser_session);
        browser_connection.authoring = {};
        fs::remove_all(cache);
        if (!restart) {
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            ASSERT_TRUE(WIFSIGNALED(child.status));
            EXPECT_EQ(detail::read_workspace_file(project / "shared/module.ifo.json", 1024 * 1024), before);
        } else {
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            ASSERT_EQ(WEXITSTATUS(child.status), 0);
            native["locals"]["score"].erase("integer");
            native["locals"].erase("drop");
            native["locals"]["renamed"]["integer"] = 33;
            native["locals"]["added"]["string"] = "recovered text";
            EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/module.ifo.json", 1024 * 1024)), native);
        }
    }
}

TEST_F(WorkspaceStartup, TwoClientsObserveEncounterRowsAndRejectStaleCollections)
{
    using namespace nw::toolset;
    write("shared/module.ifo.json", module_bytes(false));
    auto* source = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(source, nullptr);
    source->resref = nw::Resref{"zz_peer_spawn"};
    Json source_json;
    ASSERT_TRUE(nw::serialize(source, source_json, nw::SerializationProfile::blueprint));
    nw::kernel::objects().destroy(source->handle());
    source_json["nwn1.propsets.CreatureAppearance"]["appearance"] = 23;
    source_json["nwn1.propsets.CreatureStats"]["cr"] = 12.5;
    const auto source_bytes = source_json.dump();
    write("shared/zz_peer_spawn.utc.json", source_bytes);
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->tileset_resref = nw::Resref{"tcn01"};
    area->uuid = *uuids::uuid::from_string("11111111-1234-4234-8234-123456789abc");
    auto* encounter = nw::kernel::objects().load_file<nw::Encounter>("test_data/renderer/equipped_bow/pause_test_enc.ute.json");
    ASSERT_NE(encounter, nullptr);
    encounter->uuid = *uuids::uuid::from_string("22222222-1234-4234-8234-123456789abc");
    area->encounters.push_back(encounter);
    Json native;
    nw::serialize(area, native);
    nw::kernel::objects().destroy(area->handle());
    write("shared/selected.caf.json", native.dump());
    StartupChild child;
    start(child);
    ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    std::array<fs::path, 2> caches;
    const auto cleanup = create_scope_exit([&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
            if (!caches[i].empty()) { fs::remove_all(caches[i]); }
        }
    });
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            for (size_t i = 0; i < connections.size(); ++i) {
                ASSERT_TRUE(pump_browser_connection(connections[i], sessions[i])) << sessions[i].diagnostic;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << connections[0].authoring.diagnostic << " / " << connections[1].authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    const auto port = Json::parse(detail::read_workspace_file(project / "ready.json", 1024)).at("port").get<uint16_t>();
    for (size_t i = 0; i < connections.size(); ++i) {
        caches[i] = project / ("client-cache-" + std::to_string(i));
        ASSERT_TRUE(start_browser_session(sessions[i], caches[i], error)) << error;
        ASSERT_TRUE(connect_browser(connections[i], sessions[i], port, {}, error)) << error;
    }
    await([&] { return std::ranges::all_of(sessions, [](const auto& session) { return session.phase == BrowserPhase::finalize; }); });
    ASSERT_FALSE(HasFatalFailure());
    for (size_t i = 0; i < connections.size(); ++i) {
        sessions[i].phase = BrowserPhase::ready;
        ASSERT_TRUE(enable_browser_views(sessions[i], connections[i].views, now(), error)) << error;
    }
    await([&] { return connections[0].views.discovered && connections[1].views.discovered; });
    ASSERT_FALSE(HasFatalFailure());
    std::array<uint64_t, 2> requests{}, manifests{}, lists{};
    std::array<nw::ObjectHandle, 1> targets{};
    const auto row = [&](size_t peer, uint64_t id) -> BrowserView* {
        auto& rows = connections[peer].views.rows;
        const auto found = std::ranges::find(rows, id, &BrowserView::request);
        return found == rows.end() ? nullptr : &*found;
    };
    const auto reopen = [&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            auto& views = connections[i].views;
            if (lists[i] && row(i, lists[i])) { ASSERT_TRUE(close_browser_views(views, {&lists[i], 1}, now(), error)) << error; }
            if (requests[i]) { ASSERT_TRUE(close_browser_views(views, {&requests[i], 1}, now(), error)) << error; }
            const auto entry = std::ranges::find(sessions[i].catalog, "selected.caf.json", &CatalogResource::path);
            ASSERT_NE(entry, sessions[i].catalog.end());
            ASSERT_TRUE(open_browser_area(sessions[i], views, entry->id, true, now(), requests[i], error)) << error;
        }
        await([&] { return row_phase_is(row(0, requests[0]), BrowserViewPhase::ready) && row_phase_is(row(1, requests[1]), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        for (size_t i = 0; i < connections.size(); ++i) {
            const auto& snapshot = std::get<AreaViewSnapshot>(require_row(row(i, requests[i])).snapshot);
            ASSERT_EQ(snapshot.view.objects.size(), 1u);
            for (size_t j = 0; j < targets.size(); ++j) {
                if (targets[j] != nw::ObjectHandle{}) { EXPECT_EQ(targets[j], snapshot.view.objects[j].object); }
                targets[j] = snapshot.view.objects[j].object;
            }
            ASSERT_TRUE(install_browser_views(connections[i].views, {&requests[i], 1}, now(), error)) << error;
        }
        await([&] { return row_phase_is(row(0, requests[0]), BrowserViewPhase::live) && row_phase_is(row(1, requests[1]), BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());
        for (size_t i = 0; i < connections.size(); ++i) {
            const nw::ObjectListSelection selection{targets[0], nw::ObjectListSurface::encounter_spawns, nw::LanguageID::english, 0, 16};
            ASSERT_TRUE(open_browser_lists(sessions[i], connections[i].views, requests[i], {&selection, 1}, now(), lists[i], error)) << error;
        }
        await([&] { return row_phase_is(row(0, lists[0]), BrowserViewPhase::ready) && row_phase_is(row(1, lists[1]), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        for (size_t i = 0; i < connections.size(); ++i) {
            ASSERT_TRUE(install_browser_views(connections[i].views, {&lists[i], 1}, now(), error)) << error;
        }
        await([&] { return row_phase_is(row(0, lists[0]), BrowserViewPhase::live) && row_phase_is(row(1, lists[1]), BrowserViewPhase::live); });
    };
    ASSERT_NO_FATAL_FAILURE(reopen());
    for (size_t i = 0; i < connections.size(); ++i) {
        ASSERT_TRUE(open_browser_information(sessions[i], connections[i].views, now(), manifests[i], error)) << error;
    }
    await([&] { return row_phase_is(row(0, manifests[0]), BrowserViewPhase::ready) && row_phase_is(row(1, manifests[1]), BrowserViewPhase::ready); });
    ASSERT_FALSE(HasFatalFailure());
    for (size_t i = 0; i < connections.size(); ++i) {
        ASSERT_TRUE(install_browser_views(connections[i].views, {&manifests[i], 1}, now(), error)) << error;
    }
    await([&] { return row_phase_is(row(0, manifests[0]), BrowserViewPhase::live) && row_phase_is(row(1, manifests[1]), BrowserViewPhase::live); });
    ASSERT_FALSE(HasFatalFailure());
    std::array<WorkspaceCaptureQuery, 2> queries;
    for (size_t i = 0; i < connections.size(); ++i) {
        const auto* manifest = browser_information(connections[i].views, manifests[i]);
        ASSERT_NE(manifest, nullptr);
        const auto schema = std::ranges::find(manifest->schemas, "nwn1.propsets.EncounterState", &PropsetSchema::name);
        ASSERT_NE(schema, manifest->schemas.end());
        const auto field = std::ranges::find(schema->fields, "creatures", &PropsetSchemaField::name);
        ASSERT_NE(field, schema->fields.end());
        queries[i].records.push_back({targets[0], uint32_t(schema - manifest->schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)});
        ASSERT_TRUE(begin_browser_authoring(connections[i].authoring, sessions[i].dependencies.world, manifest->generation, now(), error)) << error;
    }
    await([&] { return connections[0].authoring.phase == BrowserAuthoringPhase::ready && connections[1].authoring.phase == BrowserAuthoringPhase::ready; });
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_NE(connections[0].authoring.stream, connections[1].authoring.stream);
    EXPECT_NE(sessions[0].directory, sessions[1].directory);
    const auto capture = [&](size_t count = 2) {
        for (size_t i = 0; i < connections.size(); ++i) {
            ASSERT_TRUE(request_browser_capture(connections[i].authoring, queries[i], now(), error)) << error;
        }
        await([&] { return connections[0].authoring.captured && connections[1].authoring.captured; });
        ASSERT_FALSE(HasFatalFailure());
        for (auto& connection : connections) {
            ASSERT_EQ(connection.authoring.captured->status, WorkspaceCaptureStatus::ready);
            ASSERT_EQ(connection.authoring.captured->assignments.records.fields.size(), 1u);
            const auto& values = connection.authoring.captured->assignments.records.fields[0].expected;
            ASSERT_EQ(values.integers.size(), 2 * count); // appearance[count], single_spawn[count]
            ASSERT_EQ(values.reals.size(), count);
            ASSERT_EQ(values.strings.size(), count);
            EXPECT_EQ(values.integers[0], 23);
            EXPECT_EQ(values.integers[1], 23);
        }
    };
    const auto check_lists = [&](int first, int second, size_t count = 2) {
        for (size_t i = 0; i < connections.size(); ++i) {
            const auto* snapshot = std::get_if<ListViewSnapshot>(&require_row(row(i, lists[i])).snapshot);
            ASSERT_NE(snapshot, nullptr);
            ASSERT_EQ(snapshot->pages.size(), 1u);
            const auto& rows = snapshot->pages[0].rows;
            ASSERT_EQ(rows.size(), count);
            EXPECT_EQ(rows[0].cells[2], std::to_string(first));
            EXPECT_EQ(rows[1].cells[2], std::to_string(second));
        }
    };
    const auto submit = [&](size_t peer, ObjectAssignmentBatch assignment, WorkspaceOutcomeStatus expected) {
        WorkspaceIntent intent;
        intent.assignments = std::move(assignment);
        auto& authoring = connections[peer].authoring;
        ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, expected) << authoring.diagnostic;
    };
    const auto refresh = [&](int first, int second, size_t count = 2) {
        await([&] { return row_phase_is(row(0, requests[0]), BrowserViewPhase::invalid) && row_phase_is(row(1, requests[1]), BrowserViewPhase::invalid); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_NO_FATAL_FAILURE(reopen());
        ASSERT_NO_FATAL_FAILURE(check_lists(first, second, count));
        ASSERT_NO_FATAL_FAILURE(capture(count));
    };
    ASSERT_NO_FATAL_FAILURE(check_lists(0, 0));
    ASSERT_NO_FATAL_FAILURE(capture());
    auto first = connections[0].authoring.captured->assignments;
    auto stale = connections[1].authoring.captured->assignments;
    first.records.fields[0].desired.integers[2] = 1;
    stale.records.fields[0].desired.integers[3] = 1;
    ASSERT_NO_FATAL_FAILURE(submit(0, first, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(refresh(1, 0));
    // A different row still belongs to the same ordered collection revision.
    ASSERT_NO_FATAL_FAILURE(submit(1, stale, WorkspaceOutcomeStatus::rejected));
    ASSERT_NO_FATAL_FAILURE(check_lists(1, 0));
    for (bool redo : {false, true}) {
        auto& authoring = connections[0].authoring;
        ASSERT_TRUE(submit_browser_history(authoring, redo, now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
        ASSERT_NO_FATAL_FAILURE(refresh(redo ? 1 : 0, 0));
    }
    auto second = connections[1].authoring.captured->assignments;
    second.records.fields[0].desired.integers[3] = 1;
    ASSERT_NO_FATAL_FAILURE(submit(1, second, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(refresh(1, 1));
    auto& first_author = connections[0].authoring;
    ASSERT_TRUE(submit_browser_history(first_author, false, now(), error)) << error;
    await([&] { return first_author.outcome && !first_author.acknowledgment; });
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(first_author.outcome->outcome.status, WorkspaceOutcomeStatus::rejected);
    ASSERT_NO_FATAL_FAILURE(check_lists(1, 1));
    ASSERT_NO_FATAL_FAILURE(capture());
    std::array<WorkspaceIntent, 2> drops;
    for (size_t i = 0; i < connections.size(); ++i) {
        const auto* manifest = browser_information(connections[i].views, manifests[i]);
        ASSERT_NE(manifest, nullptr);
        ASSERT_TRUE(connections[i].authoring.captured);
        const auto& field = connections[i].authoring.captured->assignments.records.fields[0];
        const auto action = std::ranges::find_if(manifest->resource_preparations, [&](const auto& value) {
            return value.schema == field.target.schema && value.field == field.target.field;
        });
        ASSERT_NE(action, manifest->resource_preparations.end())
            << "peer=" << i << " target=" << field.target.schema << "." << field.target.field
            << " advertised=" << manifest->resource_preparations.size()
            << (manifest->resource_preparations.empty() ? "" : fmt::format(" first={}.{}", manifest->resource_preparations[0].schema, manifest->resource_preparations[0].field));
        drops[i].kind = WorkspaceIntentKind::resource_records;
        drops[i].assignments.propsets.world = connections[i].authoring.world;
        drops[i].assignments.propsets.generation = connections[i].authoring.generation;
        drops[i].resource_records = {{field.target, field.version, action->name, 0, 1}};
        drops[i].resources = {{"zz_peer_spawn", uint32_t(nw::ResourceType::utc)}};
    }
    for (size_t i = 0; i < connections.size(); ++i) {
        auto& authoring = connections[i].authoring;
        ASSERT_TRUE(submit_browser_intent(authoring, std::move(drops[i]), now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, i == 0 ? WorkspaceOutcomeStatus::committed : WorkspaceOutcomeStatus::rejected)
            << authoring.diagnostic;
        if (i == 0) { ASSERT_NO_FATAL_FAILURE(refresh(1, 1, 3)); }
        ASSERT_NO_FATAL_FAILURE(check_lists(1, 1, 3));
    }
    for (bool redo : {false, true}) {
        ASSERT_TRUE(submit_browser_history(first_author, redo, now(), error)) << error;
        await([&] { return first_author.outcome && !first_author.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(first_author.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << first_author.diagnostic;
        ASSERT_NO_FATAL_FAILURE(refresh(1, 1, redo ? 3 : 2));
    }
    for (const auto& connection : connections) {
        const auto& values = connection.authoring.captured->assignments.records.fields[0].expected;
        EXPECT_EQ(values.strings.back(), "zz_peer_spawn");
        EXPECT_EQ(values.reals.back(), 12.5);
        EXPECT_EQ(values.integers.back(), 0);
    }
    for (auto& connection : connections) {
        close_browser_connection(connection);
    }
    child.stop();
    ASSERT_TRUE(WIFEXITED(child.status));
    ASSERT_EQ(WEXITSTATUS(child.status), 0);
    for (auto& spawn : native["encounters"][0]["nwn1.propsets.EncounterState"]["creatures"]) {
        spawn["single_spawn"] = 1;
    }
    native["encounters"][0]["nwn1.propsets.EncounterState"]["creatures"].push_back(
        {{"appearance", 23}, {"cr", 12.5}, {"resref", "zz_peer_spawn"}, {"single_spawn", 0}});
    EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024)), native);
    EXPECT_EQ(detail::read_workspace_file(project / "shared/zz_peer_spawn.utc.json", 1024 * 1024), source_bytes);
}

void WorkspaceStartup::check_two_client_creature_edits(bool classes)
{
    using namespace nw::toolset;
    write("shared/module.ifo.json", module_bytes(false));
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->tileset_resref = nw::Resref{"tcn01"};
    area->uuid = *uuids::uuid::from_string("11111111-1234-4234-8234-123456789abc");
    for (const auto uuid : {"22222222-1234-4234-8234-123456789abc", "33333333-1234-4234-8234-123456789abc"}) {
        auto* creature = nw::kernel::objects().make<nw::Creature>();
        ASSERT_NE(creature, nullptr);
        creature->uuid = *uuids::uuid::from_string(uuid);
        area->creatures.push_back(creature);
    }
    Json native;
    nw::serialize(area, native);
    nw::kernel::objects().destroy(area->handle());
    for (auto& creature : native["creatures"]) {
        creature["nwn1.propsets.CreatureStats"]["feats"] = Json::array();
        if (classes) {
            creature["nwn1.propsets.CreatureLevels"]["classes"] = {4, -1, -1, 10, -1, -1, -1, -1};
            creature["nwn1.propsets.CreatureLevels"]["class_levels"] = {7, 0, 0, 20, 0, 0, 0, 0};
            creature["nwn1.propsets.CreatureSpellbook"]["entries"] = Json::array({{{"class_id", 2}, {"spell_level", 0}, {"slot", -1}, {"spell_id", 11}, {"metamagic", 0}, {"flags", 1}},
                {{"class_id", 4}, {"spell_level", 0}, {"slot", -1}, {"spell_id", 12}, {"metamagic", 0}, {"flags", 1}},
                {{"class_id", 10}, {"spell_level", 1}, {"slot", 0}, {"spell_id", 15}, {"metamagic", 2}, {"flags", 3}}});
        }
    }
    write("shared/selected.caf.json", native.dump());
    StartupChild child;
    start(child);
    ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    std::array<fs::path, 2> caches;
    const auto cleanup = create_scope_exit([&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
            if (!caches[i].empty()) { fs::remove_all(caches[i]); }
        }
    });
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            for (size_t i = 0; i < connections.size(); ++i) {
                ASSERT_TRUE(pump_browser_connection(connections[i], sessions[i])) << sessions[i].diagnostic;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << connections[0].authoring.diagnostic << " / " << connections[1].authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    const auto port = Json::parse(detail::read_workspace_file(project / "ready.json", 1024)).at("port").get<uint16_t>();
    for (size_t i = 0; i < connections.size(); ++i) {
        caches[i] = project / ("client-cache-" + std::to_string(i));
        ASSERT_TRUE(start_browser_session(sessions[i], caches[i], error)) << error;
        ASSERT_TRUE(connect_browser(connections[i], sessions[i], port, {}, error)) << error;
    }
    await([&] { return std::ranges::all_of(sessions, [](const auto& session) { return session.phase == BrowserPhase::finalize; }); });
    ASSERT_FALSE(HasFatalFailure());
    for (size_t i = 0; i < connections.size(); ++i) {
        sessions[i].phase = BrowserPhase::ready;
        ASSERT_TRUE(enable_browser_views(sessions[i], connections[i].views, now(), error)) << error;
    }
    await([&] { return connections[0].views.discovered && connections[1].views.discovered; });
    ASSERT_FALSE(HasFatalFailure());
    std::array<uint64_t, 2> requests{}, manifests{};
    std::array<nw::ObjectHandle, 2> targets{};
    const auto row = [&](size_t peer, uint64_t id) -> BrowserView* {
        auto& rows = connections[peer].views.rows;
        const auto found = std::ranges::find(rows, id, &BrowserView::request);
        return found == rows.end() ? nullptr : &*found;
    };
    const auto reopen = [&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            auto& views = connections[i].views;
            if (requests[i]) { ASSERT_TRUE(close_browser_views(views, {&requests[i], 1}, now(), error)) << error; }
            const auto entry = std::ranges::find(sessions[i].catalog, "selected.caf.json", &CatalogResource::path);
            ASSERT_NE(entry, sessions[i].catalog.end());
            ASSERT_TRUE(open_browser_area(sessions[i], views, entry->id, true, now(), requests[i], error)) << error;
        }
        await([&] { return row_phase_is(row(0, requests[0]), BrowserViewPhase::ready) && row_phase_is(row(1, requests[1]), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        for (size_t i = 0; i < connections.size(); ++i) {
            const auto& snapshot = std::get<AreaViewSnapshot>(require_row(row(i, requests[i])).snapshot);
            ASSERT_EQ(snapshot.view.objects.size(), 2u);
            for (size_t j = 0; j < targets.size(); ++j) {
                if (targets[j] != nw::ObjectHandle{}) { EXPECT_EQ(targets[j], snapshot.view.objects[j].object); }
                targets[j] = snapshot.view.objects[j].object;
            }
            ASSERT_TRUE(install_browser_views(connections[i].views, {&requests[i], 1}, now(), error)) << error;
        }
        await([&] { return row_phase_is(row(0, requests[0]), BrowserViewPhase::live) && row_phase_is(row(1, requests[1]), BrowserViewPhase::live); });
    };
    ASSERT_NO_FATAL_FAILURE(reopen());
    for (size_t i = 0; i < connections.size(); ++i) {
        ASSERT_TRUE(open_browser_information(sessions[i], connections[i].views, now(), manifests[i], error)) << error;
    }
    await([&] { return row_phase_is(row(0, manifests[0]), BrowserViewPhase::ready) && row_phase_is(row(1, manifests[1]), BrowserViewPhase::ready); });
    ASSERT_FALSE(HasFatalFailure());
    for (size_t i = 0; i < connections.size(); ++i) {
        ASSERT_TRUE(install_browser_views(connections[i].views, {&manifests[i], 1}, now(), error)) << error;
    }
    await([&] { return row_phase_is(row(0, manifests[0]), BrowserViewPhase::live) && row_phase_is(row(1, manifests[1]), BrowserViewPhase::live); });
    ASSERT_FALSE(HasFatalFailure());
    std::array<WorkspaceCaptureQuery, 2> queries;
    for (size_t i = 0; i < connections.size(); ++i) {
        const auto* manifest = browser_information(connections[i].views, manifests[i]);
        ASSERT_NE(manifest, nullptr);
        const auto schema = std::ranges::find(manifest->schemas, classes ? "nwn1.propsets.CreatureLevels" : "nwn1.propsets.CreatureStats", &PropsetSchema::name);
        ASSERT_NE(schema, manifest->schemas.end());
        const auto field = std::ranges::find(schema->fields, classes ? "classes" : "feats", &PropsetSchemaField::name);
        ASSERT_NE(field, schema->fields.end());
        for (auto target : targets) {
            const PropsetGrantedField identity{target, uint32_t(schema - manifest->schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
            if (classes) {
                const auto level = std::ranges::find(schema->fields, "class_levels", &PropsetSchemaField::name);
                ASSERT_NE(level, schema->fields.end());
                queries[i].primitives.push_back({identity, 3, 1});
                queries[i].dependencies.push_back({{target, identity.schema, uint32_t(level - schema->fields.begin() + 1)}, 3, 1});
            } else {
                queries[i].arrays.push_back(identity);
            }
        }
        ASSERT_TRUE(begin_browser_authoring(connections[i].authoring, sessions[i].dependencies.world, manifest->generation, now(), error)) << error;
    }
    await([&] { return connections[0].authoring.phase == BrowserAuthoringPhase::ready && connections[1].authoring.phase == BrowserAuthoringPhase::ready; });
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_NE(connections[0].authoring.stream, connections[1].authoring.stream);
    const auto capture = [&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            ASSERT_TRUE(request_browser_capture(connections[i].authoring, queries[i], now(), error)) << error;
        }
        await([&] { return connections[0].authoring.captured && connections[1].authoring.captured; });
        ASSERT_FALSE(HasFatalFailure());
        for (auto& connection : connections) {
            ASSERT_EQ(connection.authoring.captured->status, WorkspaceCaptureStatus::ready);
        }
    };
    ASSERT_NO_FATAL_FAILURE(capture());
    const auto baseline = connections[0].authoring.captured->assignments;
    ASSERT_EQ(classes ? baseline.propsets.fields.size() : baseline.arrays.fields.size(), 2u);
    const auto submit = [&](size_t peer, ObjectAssignmentBatch fields, WorkspaceOutcomeStatus expected) {
        WorkspaceIntent intent;
        intent.assignments = std::move(fields);
        auto& authoring = connections[peer].authoring;
        ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, expected) << authoring.diagnostic;
    };
    const auto refresh = [&](std::vector<int32_t> expected) {
        await([&] { return row_phase_is(row(0, requests[0]), BrowserViewPhase::invalid) && row_phase_is(row(1, requests[1]), BrowserViewPhase::invalid); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_NO_FATAL_FAILURE(reopen());
        ASSERT_NO_FATAL_FAILURE(capture());
        for (auto& connection : connections) {
            EXPECT_EQ(classes ? connection.authoring.captured->assignments.propsets.expected.integers : connection.authoring.captured->assignments.arrays.expected.integers, expected);
        }
    };
    const auto selected = [&](size_t owner_index, int32_t desired) {
        auto batch = baseline;
        if (classes) {
            batch.propsets.fields = {baseline.propsets.fields[owner_index]};
            batch.propsets.fields[0].offset = 0;
            batch.propsets.expected.integers = {baseline.propsets.expected.integers[owner_index]};
            batch.propsets.desired.integers = {desired};
            batch.propsets.versions = {baseline.propsets.versions[owner_index]};
            batch.dependencies.fields = {baseline.dependencies.fields[owner_index]};
            batch.dependencies.fields[0].offset = 0;
            batch.dependencies.expected.integers = {baseline.dependencies.expected.integers[owner_index]};
            batch.dependencies.versions = {baseline.dependencies.versions[owner_index]};
        } else {
            batch.arrays.fields = {baseline.arrays.fields[owner_index]};
            batch.arrays.fields[0].after_count = 1;
            batch.arrays.desired.integers = {desired};
        }
        return batch;
    };
    auto first = selected(0, classes ? 2 : 1);
    ASSERT_NO_FATAL_FAILURE(submit(0, first, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(refresh(classes ? std::vector<int32_t>{2, 10} : std::vector<int32_t>{1}));
    auto second = selected(1, classes ? 1 : 2);
    ASSERT_NO_FATAL_FAILURE(submit(1, second, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(refresh(classes ? std::vector<int32_t>{2, 1} : std::vector<int32_t>{1, 2}));
    for (bool redo : {false, true}) {
        auto& authoring = connections[0].authoring;
        ASSERT_TRUE(submit_browser_history(authoring, redo, now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
        ASSERT_NO_FATAL_FAILURE(refresh(classes ? (redo ? std::vector<int32_t>{2, 1} : std::vector<int32_t>{10, 1})
                                                : (redo ? std::vector<int32_t>{1, 2} : std::vector<int32_t>{2})));
    }
    first = selected(0, 3);
    ASSERT_NO_FATAL_FAILURE(submit(1, first, WorkspaceOutcomeStatus::rejected));
    if (classes) {
        std::array<uint64_t, 2> rules{}, spell_views{};
        for (size_t i = 0; i < connections.size(); ++i) {
            ASSERT_TRUE(open_browser_rule_catalogues(sessions[i], connections[i].views, now(), rules[i], error)) << error;
        }
        await([&] { return row_phase_is(row(0, rules[0]), BrowserViewPhase::ready) && row_phase_is(row(1, rules[1]), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        for (size_t i = 0; i < connections.size(); ++i) {
            ASSERT_TRUE(install_browser_views(connections[i].views, {&rules[i], 1}, now(), error)) << error;
        }
        await([&] { return browser_rule_catalogues(connections[0].views, rules[0]) && browser_rule_catalogues(connections[1].views, rules[1]); });
        ASSERT_FALSE(HasFatalFailure());
        const auto select_records = [&](size_t peer, std::string_view source, std::vector<int32_t> arguments,
                                        InformationRecordsView& values) {
            auto& views = connections[peer].views;
            if (spell_views[peer] && row(peer, spell_views[peer])) { ASSERT_TRUE(close_browser_views(views, {&spell_views[peer], 1}, now(), error)) << error; }
            const auto* manifest = browser_information(views, manifests[peer]);
            ASSERT_NE(manifest, nullptr);
            const auto found = std::ranges::find(manifest->views, source, &PropsetInformationView::name);
            ASSERT_NE(found, manifest->views.end());
            const InformationRecordSelection selection{targets[0], uint32_t(found - manifest->views.begin() + 1), 2, std::move(arguments)};
            ASSERT_TRUE(open_browser_records(sessions[peer], views, requests[peer], manifests[peer], rules[peer],
                {&selection, 1}, now(), spell_views[peer], error))
                << error;
            await([&] { return row_phase_is(row(peer, spell_views[peer]), BrowserViewPhase::ready); });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_TRUE(build_browser_record_values(views, spell_views[peer], values, error)) << error;
            ASSERT_TRUE(install_browser_views(views, {&spell_views[peer], 1}, now(), error)) << error;
            await([&] { return row_phase_is(row(peer, spell_views[peer]), BrowserViewPhase::live); });
        };
        int prepared_spell = -1;
        const auto check_uses = [&](int expected) {
            for (size_t peer = 0; peer < connections.size(); ++peer) {
                InformationRecordsView values;
                ASSERT_NO_FATAL_FAILURE(select_records(peer, "creature_spell_rows", {2, 0}, values));
                ASSERT_EQ(values.results.size(), 1u);
                const auto* metadata = browser_information(connections[peer].views, manifests[peer]);
                ASSERT_NE(metadata, nullptr);
                const auto& columns = metadata->views.at(values.results[0].selection.view - 1).records.columns;
                ASSERT_EQ(columns.size(), 4u);
                ASSERT_EQ(columns[0].name, "spell");
                ASSERT_EQ(columns[1].name, "level");
                ASSERT_EQ(columns[2].name, "uses");
                bool found = false;
                uint32_t first_row = 0;
                for (const auto& page : values.results[0].pages) {
                    const auto count = std::min(nw::smalls::record_snapshot_page_limit, values.results[0].total - first_row);
                    ASSERT_EQ(page.integers.size(), 3u * count);
                    for (uint32_t i = 0; i < count; ++i) {
                        if (prepared_spell < 0 && page.integers[count + i] == 0) { prepared_spell = page.integers[i]; }
                        if (page.integers[i] != prepared_spell) { continue; }
                        EXPECT_EQ(page.integers[2u * count + i], expected) << "peer=" << peer;
                        found = true;
                    }
                    first_row += count;
                }
                ASSERT_TRUE(found) << "peer=" << peer;
            }
        };
        ASSERT_NO_FATAL_FAILURE(check_uses(0));
        const auto* manifest = browser_information(connections[0].views, manifests[0]);
        ASSERT_NE(manifest, nullptr);
        const auto schema = std::ranges::find(manifest->schemas, "nwn1.propsets.CreatureSpellbook", &PropsetSchema::name);
        ASSERT_NE(schema, manifest->schemas.end());
        const auto field = std::ranges::find(schema->fields, "entries", &PropsetSchemaField::name);
        ASSERT_NE(field, schema->fields.end());
        WorkspaceCaptureQuery spell_query;
        spell_query.records.push_back({targets[0], uint32_t(schema - manifest->schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)});
        auto& authoring = connections[0].authoring;
        ASSERT_TRUE(request_browser_capture(authoring, spell_query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        InformationRecordsView candidate;
        ASSERT_NO_FATAL_FAILURE(select_records(0, "authored_prepared_spell_add_v1", {2, prepared_spell, 0}, candidate));
        BrowserRecordEdit edit;
        const auto* candidate_row = row(0, spell_views[0]);
        auto candidate_request = candidate_row->accepted;
        candidate_request.op = ViewInterestOp::open;
        candidate_request.source_sequence = candidate_request.key.context.sequence;
        candidate_request.key.context.subscription = candidate_request.key.context.sequence = 0;
        candidate_request.records = candidate_row->record_selections;
        ASSERT_TRUE(build_browser_record_candidates(*authoring.captured, *manifest,
            candidate_request, candidate, 1, edit, error))
            << error;
        auto assignment = authoring.captured->assignments;
        assignment.records = std::move(edit.values);
        ASSERT_NO_FATAL_FAILURE(submit(0, std::move(assignment), WorkspaceOutcomeStatus::committed));
        for (int step = 0; step < 4; ++step) {
            if (step) {
                ASSERT_TRUE(submit_browser_history(authoring, step == 2, now(), error)) << error;
                await([&] { return authoring.outcome && !authoring.acknowledgment; });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
            }
            await([&] {
                const auto* first_view = row(0, spell_views[0]);
                const auto* second_view = row(1, spell_views[1]);
                return (!first_view || first_view->phase == BrowserViewPhase::invalid)
                    && (!second_view || second_view->phase == BrowserViewPhase::invalid);
            });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_NO_FATAL_FAILURE(refresh({2, 1}));
            ASSERT_NO_FATAL_FAILURE(check_uses(step == 0 || step == 2 ? 1 : 0));
        }
    }
    for (auto& connection : connections) {
        close_browser_connection(connection);
    }
    child.stop();
    ASSERT_TRUE(WIFEXITED(child.status));
    ASSERT_EQ(WEXITSTATUS(child.status), 0) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    if (classes) {
        for (size_t i = 0; i < 2; ++i) {
            native["creatures"][i]["nwn1.propsets.CreatureLevels"]["classes"][3] = i == 0 ? 2 : 1;
            native["creatures"][i]["nwn1.propsets.CreatureSpellbook"]["entries"].erase(2);
        }
    } else {
        native["creatures"][0]["nwn1.propsets.CreatureStats"]["feats"] = {1};
        native["creatures"][1]["nwn1.propsets.CreatureStats"]["feats"] = {2};
    }
    EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024)), native);
}

TEST_F(WorkspaceStartup, TwoClientsEditDisjointFeatsAndPreservePersonalUndo)
{
    check_two_client_creature_edits(false);
}

TEST_F(WorkspaceStartup, TwoClientsReplaceDisjointClassesAndPreservePersonalUndo)
{
    check_two_client_creature_edits(true);
}

TEST_F(WorkspaceStartup, TwoVariableViewsInvalidateAndRefreshDisjointEditsAndPersonalUndo)
{
    using namespace nw::toolset;
    auto native = Json::parse(module_bytes(false));
    native["locals"] = {{"first", {{"integer", 1}}}, {"second", {{"integer", 2}}}};
    write("shared/module.ifo.json", native.dump());
    StartupChild child;
    start(child);
    ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    std::array<BrowserSession, 2> sessions;
    std::array<BrowserConnection, 2> connections;
    std::array<fs::path, 2> caches;
    const auto cleanup = create_scope_exit([&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            close_browser_connection(connections[i]);
            close_browser_session(sessions[i]);
            if (!caches[i].empty()) { fs::remove_all(caches[i]); }
        }
    });
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            for (size_t i = 0; i < connections.size(); ++i) {
                ASSERT_TRUE(pump_browser_connection(connections[i], sessions[i])) << sessions[i].diagnostic;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << connections[0].authoring.diagnostic << " / " << connections[1].authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    const auto port = Json::parse(detail::read_workspace_file(project / "ready.json", 1024)).at("port").get<uint16_t>();
    for (size_t i = 0; i < connections.size(); ++i) {
        caches[i] = project / ("client-cache-" + std::to_string(i));
        ASSERT_TRUE(start_browser_session(sessions[i], caches[i], error)) << error;
        ASSERT_TRUE(connect_browser(connections[i], sessions[i], port, {}, error)) << error;
    }
    await([&] { return std::ranges::all_of(sessions, [](const auto& session) { return session.phase == BrowserPhase::finalize; }); });
    ASSERT_FALSE(HasFatalFailure());
    for (size_t i = 0; i < connections.size(); ++i) {
        sessions[i].phase = BrowserPhase::ready;
        ASSERT_TRUE(enable_browser_views(sessions[i], connections[i].views, now(), error)) << error;
    }
    await([&] { return connections[0].views.discovered && connections[1].views.discovered; });
    ASSERT_FALSE(HasFatalFailure());
    std::array<uint64_t, 2> requests{};
    const auto row = [&](size_t i) -> BrowserView* {
        auto& rows = connections[i].views.rows;
        const auto found = std::ranges::find(rows, requests[i], &BrowserView::request);
        return found == rows.end() ? nullptr : &*found;
    };
    std::array<uint64_t, 2> variable_requests{};
    const auto variables = [&](size_t i) -> BrowserView* {
        auto& rows = connections[i].views.rows;
        const auto found = std::ranges::find(rows, variable_requests[i], &BrowserView::request);
        return found == rows.end() ? nullptr : &*found;
    };
    const auto reopen = [&] {
        for (size_t i = 0; i < connections.size(); ++i) {
            auto& views = connections[i].views;
            if (variable_requests[i] && variables(i)) { ASSERT_TRUE(close_browser_views(views, {&variable_requests[i], 1}, now(), error)) << error; }
            if (requests[i]) { ASSERT_TRUE(close_browser_views(views, {&requests[i], 1}, now(), error)) << error; }
            ASSERT_TRUE(open_browser_module(sessions[i], views, nw::LanguageID::english, now(), requests[i], error)) << error;
        }
        await([&] { return row_phase_is(row(0), BrowserViewPhase::ready) && row_phase_is(row(1), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        for (size_t i = 0; i < connections.size(); ++i) {
            ASSERT_TRUE(install_browser_views(connections[i].views, {&requests[i], 1}, now(), error)) << error;
        }
        await([&] { return row_phase_is(row(0), BrowserViewPhase::live) && row_phase_is(row(1), BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());
        for (size_t i = 0; i < connections.size(); ++i) {
            const nw::ScalarVariableSelection selection{row(i)->accepted.module, 0, 16};
            ASSERT_TRUE(open_browser_variables(sessions[i], connections[i].views, requests[i], {&selection, 1}, now(), variable_requests[i], error)) << error;
        }
        await([&] { return row_phase_is(variables(0), BrowserViewPhase::ready) && row_phase_is(variables(1), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        for (size_t i = 0; i < connections.size(); ++i) {
            ASSERT_TRUE(install_browser_views(connections[i].views, {&variable_requests[i], 1}, now(), error)) << error;
        }
        await([&] { return row_phase_is(variables(0), BrowserViewPhase::live) && row_phase_is(variables(1), BrowserViewPhase::live); });
    };
    const auto check_views = [&](int first, int second) {
        for (size_t i = 0; i < connections.size(); ++i) {
            ASSERT_NE(variables(i), nullptr);
            ASSERT_EQ(variables(i)->phase, BrowserViewPhase::live);
            const auto* snapshot = std::get_if<VariableViewSnapshot>(&require_row(variables(i)).snapshot);
            ASSERT_NE(snapshot, nullptr);
            ASSERT_EQ(snapshot->pages.size(), 1u);
            const auto& rows = snapshot->pages[0].rows;
            ASSERT_EQ(rows.size(), 2u);
            EXPECT_EQ(rows[0].value.name, "first");
            EXPECT_EQ(rows[0].value.integer, first);
            EXPECT_EQ(rows[1].value.name, "second");
            EXPECT_EQ(rows[1].value.integer, second);
        }
    };
    const auto invalidated = [&] {
        await([&] { return row_phase_is(row(0), BrowserViewPhase::invalid) && row_phase_is(row(1), BrowserViewPhase::invalid)
                        && row_absent_or_closing_or_invalid(variables(0))
                        && row_absent_or_closing_or_invalid(variables(1)); });
    };
    ASSERT_NO_FATAL_FAILURE(reopen());
    ASSERT_NO_FATAL_FAILURE(check_views(1, 2));
    const auto target = require_row(row(0)).accepted.module;
    EXPECT_EQ(target, row(1)->accepted.module);
    for (size_t i = 0; i < connections.size(); ++i) {
        ASSERT_TRUE(begin_browser_authoring(connections[i].authoring, sessions[i].dependencies.world, 1, now(), error)) << error;
    }
    await([&] { return connections[0].authoring.phase == BrowserAuthoringPhase::ready && connections[1].authoring.phase == BrowserAuthoringPhase::ready; });
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_NE(connections[0].authoring.stream, connections[1].authoring.stream);
    WorkspaceCaptureQuery query;
    query.variables = {{target, "first", nw::ScalarVariableType::integer}, {target, "second", nw::ScalarVariableType::integer}};
    for (auto& connection : connections) {
        ASSERT_TRUE(request_browser_capture(connection.authoring, query, now(), error)) << error;
    }
    await([&] { return connections[0].authoring.captured && connections[1].authoring.captured; });
    ASSERT_FALSE(HasFatalFailure());
    for (const auto& connection : connections) {
        ASSERT_EQ(connection.authoring.captured->status, WorkspaceCaptureStatus::ready);
    }
    const auto baseline = connections[1].authoring.captured->assignments;
    const auto submit = [&](size_t peer, ObjectAssignmentBatch fields, WorkspaceOutcomeStatus expected) {
        WorkspaceIntent intent;
        intent.assignments = std::move(fields);
        auto& authoring = connections[peer].authoring;
        ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, expected) << authoring.diagnostic;
    };
    auto first = baseline;
    first.variables.resize(1);
    first.variables[0].values.desired.integer = 10;
    ASSERT_NO_FATAL_FAILURE(submit(0, first, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(invalidated());
    ASSERT_NO_FATAL_FAILURE(reopen());
    ASSERT_NO_FATAL_FAILURE(check_views(10, 2));
    auto second = baseline;
    second.variables.erase(second.variables.begin());
    second.variables[0].values.desired.integer = 20;
    ASSERT_NO_FATAL_FAILURE(submit(1, second, WorkspaceOutcomeStatus::committed));
    ASSERT_NO_FATAL_FAILURE(invalidated());
    ASSERT_NO_FATAL_FAILURE(reopen());
    ASSERT_NO_FATAL_FAILURE(check_views(10, 20));
    for (bool redo : {false, true}) {
        auto& authoring = connections[0].authoring;
        ASSERT_TRUE(submit_browser_history(authoring, redo, now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
        ASSERT_NO_FATAL_FAILURE(invalidated());
        ASSERT_NO_FATAL_FAILURE(reopen());
        ASSERT_NO_FATAL_FAILURE(check_views(redo ? 10 : 1, 20));
        ASSERT_TRUE(request_browser_capture(connections[1].authoring, query, now(), error)) << error;
        await([&] { return connections[1].authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        const auto& captured = *connections[1].authoring.captured;
        ASSERT_EQ(captured.status, WorkspaceCaptureStatus::ready);
        ASSERT_EQ(captured.assignments.variables.size(), 2u);
        EXPECT_EQ(captured.assignments.variables[0].values.expected.integer, redo ? 10 : 1);
        EXPECT_EQ(captured.assignments.variables[1].values.expected.integer, 20);
    }
    first.variables[0].values.desired.integer = 99;
    ASSERT_NO_FATAL_FAILURE(submit(1, first, WorkspaceOutcomeStatus::rejected));
    for (auto& connection : connections) {
        close_browser_connection(connection);
    }
    child.stop();
    ASSERT_TRUE(WIFEXITED(child.status));
    ASSERT_EQ(WEXITSTATUS(child.status), 0);
    native["locals"]["first"]["integer"] = 10;
    native["locals"]["second"]["integer"] = 20;
    EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/module.ifo.json", 1024 * 1024)), native);
}

TEST_F(WorkspaceStartup, NestedVariableBatchRecoversByUuidAfterHostCrash)
{
    using namespace nw::toolset;
    fs::remove_all(project / ".rollnw");
    write("shared/module.ifo.json", module_bytes(false));
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
    area->clear();
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->uuid = *uuids::uuid::from_string("11111111-1234-4234-8234-123456789abc");
    auto* waypoint = nw::kernel::objects().make<nw::Waypoint>();
    waypoint->resref = nw::Resref{"selected"};
    waypoint->uuid = *uuids::uuid::from_string("22222222-1234-4234-8234-123456789abc");
    area->waypoints.push_back(waypoint);
    ASSERT_TRUE(nw::kernel::objects().components().set_area(waypoint->handle(), area->handle().id));
    auto* locals = nw::kernel::objects().components().get_or_create_locals(waypoint->handle());
    ASSERT_NE(locals, nullptr);
    locals->set_int("score", 7);
    locals->set_string("score", "preserved sibling");
    locals->set_int("drop", 9);
    Json native;
    nw::serialize(area, native);
    nw::kernel::objects().destroy(area->handle());
    native["authoring_source_marker"] = {{"preserve", Json::array({1, "two", nullptr})}};
    const auto before = native.dump();
    write("shared/selected.caf.json", before);
    auto decoy = native;
    decoy["object"]["uuid"] = "33333333-1234-4234-8234-123456789abc";
    decoy["waypoints"][0]["object"]["uuid"] = "44444444-1234-4234-8234-123456789abc";
    const auto decoy_bytes = decoy.dump();
    write("shared/decoy.caf.json", decoy_bytes);
    nw::ObjectHandle old_target;
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << browser_session.diagnostic << " / " << browser_connection.authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    for (int restart = 0; restart < 2; ++restart) {
        SCOPED_TRACE(restart);
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        browse();
        ASSERT_FALSE(HasFatalFailure());
        browser_session.phase = BrowserPhase::ready;
        auto& views = browser_connection.views;
        ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
        await([&] { return views.discovered; });
        ASSERT_FALSE(HasFatalFailure());
        if (!restart) {
            const auto found = std::ranges::find(browser_session.catalog, "decoy.caf.json", &CatalogResource::path);
            ASSERT_NE(found, browser_session.catalog.end());
            uint64_t decoy_request = 0;
            ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), decoy_request, error)) << error;
            await([&] {
                const auto row = std::ranges::find(views.rows, decoy_request, &BrowserView::request);
                return row != views.rows.end() && row->phase == BrowserViewPhase::ready;
            });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_TRUE(install_browser_views(views, {&decoy_request, 1}, now(), error)) << error;
            await([&] {
                const auto row = std::ranges::find(views.rows, decoy_request, &BrowserView::request);
                return row != views.rows.end() && row->phase == BrowserViewPhase::live;
            });
            ASSERT_FALSE(HasFatalFailure());
        }
        const auto found = std::ranges::find(browser_session.catalog, "selected.caf.json", &CatalogResource::path);
        ASSERT_NE(found, browser_session.catalog.end());
        uint64_t request = 0;
        ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), request, error)) << error;
        const auto row = [&]() -> BrowserView* {
            const auto matched = std::ranges::find(views.rows, request, &BrowserView::request);
            return matched == views.rows.end() ? nullptr : &*matched;
        };
        await([&] { return row_phase_is(row(), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        const auto* snapshot = std::get_if<AreaViewSnapshot>(&require_row(row()).snapshot);
        ASSERT_NE(snapshot, nullptr);
        ASSERT_EQ(snapshot->view.objects.size(), 1u);
        const auto target = snapshot->view.objects[0].object;
        ASSERT_EQ(target.type, nw::ObjectType::waypoint);
        if (restart) {
            EXPECT_NE(target, old_target);
        } else {
            old_target = target;
        }
        ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
        await([&] { return row_phase_is(row(), BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());
        auto& authoring = browser_connection.authoring;
        ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, 1, now(), error)) << error;
        await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        WorkspaceCaptureQuery query;
        query.variables = {{target, "score", nw::ScalarVariableType::integer},
            {target, "renamed", nw::ScalarVariableType::integer},
            {target, "drop", nw::ScalarVariableType::integer},
            {target, "added", nw::ScalarVariableType::string}};
        ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
        const auto& rows = authoring.captured->assignments.variables;
        ASSERT_EQ(rows.size(), 4u);
        EXPECT_EQ(rows[0].values.expected_present, !restart);
        EXPECT_EQ(rows[1].values.expected_present, bool(restart));
        EXPECT_EQ(rows[2].values.expected_present, !restart);
        EXPECT_EQ(rows[3].values.expected_present, bool(restart));
        if (restart) {
            EXPECT_EQ(rows[1].values.expected.integer, 33);
            EXPECT_EQ(rows[3].values.expected.string, "recovered text");
        } else {
            EXPECT_EQ(rows[0].values.expected.integer, 7);
            EXPECT_EQ(rows[2].values.expected.integer, 9);
        }
        if (!restart) {
            WorkspaceIntent intent;
            intent.assignments = authoring.captured->assignments;
            auto& changes = intent.assignments.variables;
            changes[0].values.desired_present = false;
            changes[0].values.desired.integer = 0;
            changes[1].values.desired_present = true;
            changes[1].values.desired.integer = 33;
            changes[2].values.desired_present = false;
            changes[2].values.desired.integer = 0;
            changes[3].values.desired_present = true;
            changes[3].values.desired.string = "recovered text";
            ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
            await([&] { return authoring.outcome && !authoring.acknowledgment; });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
        }
        close_browser_connection(browser_connection);
        close_browser_session(browser_session);
        browser_connection.authoring = {};
        fs::remove_all(cache);
        if (!restart) {
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            ASSERT_TRUE(WIFSIGNALED(child.status));
            EXPECT_EQ(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024), before);
        } else {
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            ASSERT_EQ(WEXITSTATUS(child.status), 0);
            native["waypoints"][0]["components"]["locals"]["score"].erase("integer");
            native["waypoints"][0]["components"]["locals"].erase("drop");
            native["waypoints"][0]["components"]["locals"]["renamed"]["integer"] = 33;
            native["waypoints"][0]["components"]["locals"]["added"]["string"] = "recovered text";
            EXPECT_EQ(detail::read_workspace_file(project / "shared/decoy.caf.json", 1024 * 1024), decoy_bytes);
            EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024)), native);
        }
    }
}

TEST_F(WorkspaceStartup, SoundPlacementBatchRecoversByUuidAfterHostCrash)
{
    using namespace nw::toolset;
    fs::remove_all(project / ".rollnw");
    write("shared/module.ifo.json", module_bytes(false));
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
    area->clear();
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->uuid = *uuids::uuid::from_string("11111111-1234-4234-8234-123456789abc");
    auto* sound = nw::kernel::objects().load_file<nw::Sound>(base / "blue_bell.uts");
    ASSERT_NE(sound, nullptr);
    sound->resref = nw::Resref{"selected"};
    sound->uuid = *uuids::uuid::from_string("22222222-1234-4234-8234-123456789abc");
    area->sounds.push_back(sound);
    ASSERT_TRUE(nw::kernel::objects().components().set_area(sound->handle(), area->handle().id));
    auto* encounter = nw::kernel::objects().load_file<nw::Encounter>(
        fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/renderer/equipped_bow/pause_test_enc.ute.json");
    ASSERT_NE(encounter, nullptr);
    encounter->uuid = *uuids::uuid::from_string("55555555-1234-4234-8234-123456789abc");
    area->encounters.push_back(encounter);
    ASSERT_TRUE(nw::kernel::objects().components().set_area(encounter->handle(), area->handle().id));
    Json native;
    nw::serialize(area, native);
    nw::kernel::objects().destroy(area->handle());
    native["sounds"][0]["nwn1.propsets.SoundState"]["positional"] = 0;
    native["sounds"][0]["nwn1.propsets.SoundState"]["random_position"] = 0;
    native["authoring_source_marker"] = {{"preserve", Json::array({1, "two", nullptr})}};
    const auto before = native.dump();
    write("shared/selected.caf.json", before);
    auto decoy = native;
    decoy["object"]["uuid"] = "33333333-1234-4234-8234-123456789abc";
    decoy["sounds"][0]["object"]["uuid"] = "44444444-1234-4234-8234-123456789abc";
    decoy["encounters"][0]["object"]["uuid"] = "66666666-1234-4234-8234-123456789abc";
    const auto decoy_bytes = decoy.dump();
    write("shared/decoy.caf.json", decoy_bytes);
    auto* source = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(source, nullptr);
    source->resref = nw::Resref{"spawn_source"};
    Json source_native;
    ASSERT_TRUE(nw::serialize(source, source_native, nw::SerializationProfile::blueprint));
    nw::kernel::objects().destroy(source->handle());
    source_native["nwn1.propsets.CreatureAppearance"]["appearance"] = 23;
    source_native["nwn1.propsets.CreatureStats"]["cr"] = 12.5;
    const auto source_bytes = source_native.dump();
    write("shared/spawn_source.utc.json", source_bytes);
    nw::ObjectHandle old_target, old_encounter;
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << browser_session.diagnostic << " / " << browser_connection.authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    for (int restart = 0; restart < 2; ++restart) {
        SCOPED_TRACE(restart);
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        browse();
        ASSERT_FALSE(HasFatalFailure());
        browser_session.phase = BrowserPhase::ready;
        auto& views = browser_connection.views;
        ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
        await([&] { return views.discovered; });
        ASSERT_FALSE(HasFatalFailure());
        if (!restart) {
            const auto found = std::ranges::find(browser_session.catalog, "decoy.caf.json", &CatalogResource::path);
            ASSERT_NE(found, browser_session.catalog.end());
            uint64_t decoy_request = 0;
            ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), decoy_request, error)) << error;
            await([&] {
                const auto row = std::ranges::find(views.rows, decoy_request, &BrowserView::request);
                return row != views.rows.end() && row->phase == BrowserViewPhase::ready;
            });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_TRUE(install_browser_views(views, {&decoy_request, 1}, now(), error)) << error;
            await([&] {
                const auto row = std::ranges::find(views.rows, decoy_request, &BrowserView::request);
                return row != views.rows.end() && row->phase == BrowserViewPhase::live;
            });
            ASSERT_FALSE(HasFatalFailure());
        }
        const auto found = std::ranges::find(browser_session.catalog, "selected.caf.json", &CatalogResource::path);
        ASSERT_NE(found, browser_session.catalog.end());
        uint64_t request = 0;
        ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), request, error)) << error;
        const auto row = [&]() -> BrowserView* {
            const auto current = std::ranges::find(views.rows, request, &BrowserView::request);
            return current == views.rows.end() ? nullptr : &*current;
        };
        await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        const auto* received = row();
        ASSERT_NE(received, nullptr);
        const auto* snapshot = std::get_if<AreaViewSnapshot>(&received->snapshot);
        ASSERT_NE(snapshot, nullptr);
        ASSERT_EQ(snapshot->view.objects.size(), 2u);
        const auto sound_row = std::ranges::find_if(snapshot->view.objects, [](const auto& object) { return object.object.type == nw::ObjectType::sound; });
        const auto encounter_row = std::ranges::find_if(snapshot->view.objects, [](const auto& object) { return object.object.type == nw::ObjectType::encounter; });
        ASSERT_NE(sound_row, snapshot->view.objects.end());
        ASSERT_NE(encounter_row, snapshot->view.objects.end());
        const auto target = sound_row->object;
        const auto encounter_target = encounter_row->object;
        if (restart) {
            EXPECT_NE(encounter_target, old_encounter);
        } else {
            old_encounter = encounter_target;
        }
        ASSERT_EQ(target.type, nw::ObjectType::sound);
        if (restart) {
            EXPECT_NE(target, old_target);
        } else {
            old_target = target;
        }
        ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
        await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::live; });
        ASSERT_FALSE(HasFatalFailure());
        uint64_t manifest_request = 0;
        ASSERT_TRUE(open_browser_information(browser_session, views, now(), manifest_request, error)) << error;
        const auto manifest_row = [&]() -> BrowserView* {
            const auto current = std::ranges::find(views.rows, manifest_request, &BrowserView::request);
            return current == views.rows.end() ? nullptr : &*current;
        };
        await([&] { const auto* current = manifest_row(); return current && current->phase == BrowserViewPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_TRUE(install_browser_views(views, {&manifest_request, 1}, now(), error)) << error;
        await([&] { const auto* current = manifest_row(); return current && current->phase == BrowserViewPhase::live; });
        ASSERT_FALSE(HasFatalFailure());
        const auto* manifest = browser_information(views, manifest_request);
        ASSERT_NE(manifest, nullptr);
        const auto schema = std::ranges::find(manifest->schemas, "nwn1.propsets.SoundState", &PropsetSchema::name);
        ASSERT_NE(schema, manifest->schemas.end());
        WorkspaceCaptureQuery query;
        for (const auto name : {"positional", "random_position"}) {
            const auto field = std::ranges::find(schema->fields, name, &PropsetSchemaField::name);
            ASSERT_NE(field, schema->fields.end());
            query.primitives.push_back({{target, uint32_t(schema - manifest->schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)}, 0, 1});
        }
        const auto resources_field = std::ranges::find(schema->fields, "sounds", &PropsetSchemaField::name);
        ASSERT_NE(resources_field, schema->fields.end());
        query.arrays.push_back({target, uint32_t(schema - manifest->schemas.begin() + 1),
            uint32_t(resources_field - schema->fields.begin() + 1)});
        const auto encounter_schema = std::ranges::find(manifest->schemas, "nwn1.propsets.EncounterState", &PropsetSchema::name);
        ASSERT_NE(encounter_schema, manifest->schemas.end());
        const auto encounter_field = std::ranges::find(encounter_schema->fields, "creatures", &PropsetSchemaField::name);
        ASSERT_NE(encounter_field, encounter_schema->fields.end());
        query.records.push_back({encounter_target, uint32_t(encounter_schema - manifest->schemas.begin() + 1),
            uint32_t(encounter_field - encounter_schema->fields.begin() + 1)});
        auto& authoring = browser_connection.authoring;
        ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, manifest->generation, now(), error)) << error;
        await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
        const auto& captured = authoring.captured->assignments.propsets;
        ASSERT_EQ(captured.fields.size(), 2u);
        ASSERT_EQ(captured.expected.integers.size(), 2u);
        EXPECT_EQ(captured.expected.integers[0], restart ? 1 : 0);
        EXPECT_EQ(captured.expected.integers[1], restart ? 1 : 0);
        ASSERT_EQ(authoring.captured->assignments.arrays.fields.size(), 1u);
        const std::vector<std::string> appended{"missing_audio", "as_cv_belltower1", "missing_audio"};
        EXPECT_EQ(authoring.captured->assignments.arrays.expected.resources,
            restart ? appended : native["sounds"][0]["nwn1.propsets.SoundState"]["sounds"].get<std::vector<std::string>>());
        const auto& records = authoring.captured->assignments.records;
        ASSERT_EQ(records.fields.size(), 1u);
        const auto& spawn_rows = records.fields[0].expected;
        EXPECT_EQ(spawn_rows.integers, restart ? (std::vector<int32_t>{23, 23, 23, 23, 1, 0, 0, 0}) : (std::vector<int32_t>{23, 23, 0, 0}));
        EXPECT_EQ(spawn_rows.reals, restart ? (std::vector<float>{399, 399, 12.5, 12.5}) : (std::vector<float>{399, 399}));
        EXPECT_EQ(spawn_rows.strings, restart ? (std::vector<std::string>{"pause_test_arch", "pause_test_arch", "spawn_source", "spawn_source"}) : (std::vector<std::string>{"pause_test_arch", "pause_test_arch"}));
        if (!restart) {
            WorkspaceIntent intent;
            intent.assignments = authoring.captured->assignments;
            intent.assignments.propsets.desired.integers = {1, 1};
            intent.assignments.arrays.desired.resources = appended;
            intent.assignments.arrays.fields[0].after_count = uint32_t(appended.size());
            intent.assignments.records.fields[0].desired.integers[2] = 1;
            ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
            await([&] { return authoring.outcome && !authoring.acknowledgment; });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
            // Reacquire the current scope before the independent blueprint-derived edit.
            ASSERT_TRUE(close_browser_views(views, {&request, 1}, now(), error)) << error;
            await([&] { return row_absent_or_phase(row(), BrowserViewPhase::empty); });
            ASSERT_FALSE(HasFatalFailure());
            const auto refreshed = std::ranges::find(browser_session.catalog, "selected.caf.json", &CatalogResource::path);
            ASSERT_NE(refreshed, browser_session.catalog.end());
            ASSERT_TRUE(open_browser_area(browser_session, views, refreshed->id, true, now(), request, error)) << error;
            await([&] { return row_phase_is(row(), BrowserViewPhase::ready); });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
            await([&] { return row_phase_is(row(), BrowserViewPhase::live); });
            ASSERT_FALSE(HasFatalFailure());
            query.primitives.clear();
            query.arrays.clear();
            ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
            await([&] { return authoring.captured.has_value(); });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
            ASSERT_EQ(authoring.captured->assignments.records.fields.size(), 1u);
            const auto& field = authoring.captured->assignments.records.fields[0];
            WorkspaceIntent drop;
            drop.kind = WorkspaceIntentKind::resource_records;
            drop.assignments.propsets = {authoring.world, authoring.generation};
            drop.resource_records = {{field.target, field.version, "encounter_spawn_insert_v1", 0, 2}};
            drop.resources = {{"spawn_source", uint32_t(nw::ResourceType::utc)}, {"spawn_source", uint32_t(nw::ResourceType::utc)}};
            ASSERT_TRUE(submit_browser_intent(authoring, std::move(drop), now(), error)) << error;
            await([&] { return authoring.outcome && !authoring.acknowledgment; });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
            ASSERT_EQ(authoring.history.size(), 2u);
        }
        close_browser_connection(browser_connection);
        close_browser_session(browser_session);
        browser_connection.authoring = {};
        fs::remove_all(cache);
        if (!restart) {
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            ASSERT_TRUE(WIFSIGNALED(child.status));
            EXPECT_EQ(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024), before);
        } else {
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            ASSERT_EQ(WEXITSTATUS(child.status), 0);
            native["encounters"][0]["nwn1.propsets.EncounterState"]["creatures"][0]["single_spawn"] = 1;
            const Json appended_creature{{"appearance", 23}, {"cr", 12.5}, {"resref", "spawn_source"}, {"single_spawn", 0}};
            native["encounters"][0]["nwn1.propsets.EncounterState"]["creatures"].push_back(appended_creature);
            native["encounters"][0]["nwn1.propsets.EncounterState"]["creatures"].push_back(appended_creature);
            EXPECT_EQ(detail::read_workspace_file(project / "shared/spawn_source.utc.json", 1024 * 1024), source_bytes);
            native["sounds"][0]["nwn1.propsets.SoundState"]["positional"] = 1;
            native["sounds"][0]["nwn1.propsets.SoundState"]["random_position"] = 1;
            native["sounds"][0]["nwn1.propsets.SoundState"]["sounds"] = std::vector<std::string>{"missing_audio", "as_cv_belltower1", "missing_audio"};
            EXPECT_EQ(detail::read_workspace_file(project / "shared/decoy.caf.json", 1024 * 1024), decoy_bytes);
            EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024)), native);
        }
    }
}

void WorkspaceStartup::check_creature_field_recovery(CreatureRecovery mode)
{
    const bool class_levels = mode != CreatureRecovery::feats;
    const bool replacement = mode == CreatureRecovery::class_replacement;
    using namespace nw::toolset;
    fs::remove_all(project / ".rollnw");
    write("shared/module.ifo.json", module_bytes(false));
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
    area->clear();
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->uuid = *uuids::uuid::from_string("11111111-1234-4234-8234-123456789abc");
    auto* creature = nw::kernel::objects().load_file<nw::Creature>(base / "pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    creature->resref = nw::Resref{"selected"};
    creature->uuid = *uuids::uuid::from_string("22222222-1234-4234-8234-123456789abc");
    area->creatures.push_back(creature);
    ASSERT_TRUE(nw::kernel::objects().components().set_area(creature->handle(), area->handle().id));
    Json native;
    nw::serialize(area, native);
    nw::kernel::objects().destroy(area->handle());
    native["creatures"][0]["nwn1.propsets.CreatureStats"]["feats"] = Json::array();
    if (class_levels) {
        native["creatures"][0]["nwn1.propsets.CreatureLevels"]["classes"] = {4, -1, -1, 10, -1, -1, -1, -1};
        native["creatures"][0]["nwn1.propsets.CreatureLevels"]["class_levels"] = {7, 0, 0, 20, 0, 0, 0, 0};
    }
    if (replacement) {
        // Exercise legacy JSON loading and compact record recovery together.
        // The untouched decoy must retain these exact old bytes after restart.
        auto& source = native["creatures"][0];
        source.erase("nwn1.propsets.CreatureSpellbook");
        source["components"]["ability_loadout"] = Json::array({{{"source", 2}, {"tier", 0}, {"slot", -1}, {"ability", 11}, {"modifier", 0}, {"flags", 1}},
            {{"source", 4}, {"tier", 0}, {"slot", -1}, {"ability", 12}, {"modifier", 0}, {"flags", 1}},
            {{"source", 10}, {"tier", 1}, {"slot", 0}, {"ability", 15}, {"modifier", 2}, {"flags", 3}}});
    }
    native["creatures"][0]["components"]["equipment"] = Json::object();
    native["authoring_source_marker"] = {{"preserve", Json::array({1, "two", nullptr})}};
    auto before = native.dump();
    write("shared/selected.caf.json", before);
    auto decoy = native;
    decoy["object"]["uuid"] = "33333333-1234-4234-8234-123456789abc";
    decoy["creatures"][0]["object"]["uuid"] = "44444444-1234-4234-8234-123456789abc";
    const auto decoy_bytes = decoy.dump();
    write("shared/decoy.caf.json", decoy_bytes);
    auto recovered = native;
    WorkspaceOperationCommit legacy_request;
    if (replacement) {
        auto& source = recovered["creatures"][0];
        source["components"].erase("ability_loadout");
        source["nwn1.propsets.CreatureSpellbook"]["entries"] = Json::array({{{"class_id", 2}, {"spell_level", 0}, {"slot", -1}, {"spell_id", 11}, {"metamagic", 0}, {"flags", 1}},
            {{"class_id", 4}, {"spell_level", 0}, {"slot", -1}, {"spell_id", 13}, {"metamagic", 0}, {"flags", 1}},
            {{"class_id", 10}, {"spell_level", 1}, {"slot", 0}, {"spell_id", 15}, {"metamagic", 2}, {"flags", 3}}});
        WorkspaceObjectOperations legacy;
        legacy.profile = "nwn1";
        legacy.owners.push_back({"shared/selected.caf.json",
            *uuids::uuid::from_string("22222222-1234-4234-8234-123456789abc"), nw::ObjectType::creature});
        WorkspaceRecordDescriptor descriptor;
        descriptor.schema = "nwn1.propsets.CreatureSpellbook";
        descriptor.field = "entries";
        descriptor.record_schema = "nwn1.propsets.SpellEntry";
        descriptor.object_type = nw::ObjectType::creature;
        descriptor.total_limit = nw::smalls::propset_snapshot_array_limit;
        descriptor.columns = {
            {"class_id", "int", "int", nw::smalls::DataValueType::integer},
            {"spell_level", "int", "int", nw::smalls::DataValueType::integer},
            {"slot", "int", "int", nw::smalls::DataValueType::integer},
            {"spell_id", "int", "int", nw::smalls::DataValueType::integer},
            {"metamagic", "int", "int", nw::smalls::DataValueType::integer},
            {"flags", "int", "int", nw::smalls::DataValueType::integer}};
        legacy.record_fields.push_back(std::move(descriptor));
        WorkspaceRecordOperation spellbook;
        spellbook.owner = 0;
        spellbook.field = 0;
        spellbook.expected = {3, {2, 4, 10, 0, 0, 1, -1, -1, 0, 11, 12, 15, 0, 0, 2, 1, 1, 3}, {}, {}, {}};
        spellbook.desired = {3, {2, 4, 10, 0, 0, 1, -1, -1, 0, 11, 13, 15, 0, 0, 2, 1, 1, 3}, {}, {}, {}};
        legacy.records.push_back(std::move(spellbook));
        ASSERT_TRUE(encode_workspace_operations({&legacy, 1}, {&legacy_request.operations, 1}, error)) << error;
        ASSERT_EQ(legacy_request.operations[4], 1);
        ASSERT_TRUE(store.create(project, error)) << error;
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const WorkspaceStreamGrant grant{"legacy-author", seconds};
        WorkspaceStream stream;
        ASSERT_TRUE(store.create_streams({&grant, 1}, {&stream, 1}, error)) << error;
        legacy_request.request = {store.token(), stream.number, 1, detail::workspace_digest(legacy_request.operations)};
        legacy_request.documents = {{"shared/selected.caf.json", detail::workspace_digest(before), detail::encode_workspace_json(recovered, workspace_document_limit).size()}};
        WorkspaceOutcome outcome;
        ASSERT_TRUE(store.commit_operations({&legacy_request, 1}, {&outcome, 1}, error)) << error;
        ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed) << outcome.diagnostic;
        ASSERT_EQ(store.files_sequence(), 0);
        std::vector<WorkspaceRecoveryRecord> journal;
        ASSERT_TRUE(store.read_recovery_records(0, 1, journal, error)) << error;
        ASSERT_EQ(journal.size(), 1u);
        EXPECT_EQ(journal[0].operations, legacy_request.operations);
        EXPECT_EQ(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024), before);
        store.close();
    }
    nw::ObjectHandle old_target;
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << browser_session.diagnostic << " / " << browser_connection.authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    for (int restart = 0; restart < 2; ++restart) {
        SCOPED_TRACE(restart);
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        if (replacement && !restart) {
            native = recovered;
            before = detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024);
            ASSERT_EQ(Json::parse(before), native); // Readiness follows legacy replay and checkpoint.
            EXPECT_EQ(detail::read_workspace_file(project / "shared/decoy.caf.json", 1024 * 1024), decoy_bytes);
        }
        browse();
        ASSERT_FALSE(HasFatalFailure());
        browser_session.phase = BrowserPhase::ready;
        auto& views = browser_connection.views;
        ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
        await([&] { return views.discovered; });
        ASSERT_FALSE(HasFatalFailure());
        if (!restart) {
            const auto found = std::ranges::find(browser_session.catalog, "decoy.caf.json", &CatalogResource::path);
            ASSERT_NE(found, browser_session.catalog.end());
            uint64_t decoy_request = 0;
            ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), decoy_request, error)) << error;
            await([&] {
                const auto row = std::ranges::find(views.rows, decoy_request, &BrowserView::request);
                return row != views.rows.end() && row->phase == BrowserViewPhase::ready;
            });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_TRUE(install_browser_views(views, {&decoy_request, 1}, now(), error)) << error;
            await([&] {
                const auto row = std::ranges::find(views.rows, decoy_request, &BrowserView::request);
                return row != views.rows.end() && row->phase == BrowserViewPhase::live;
            });
            ASSERT_FALSE(HasFatalFailure());
        }
        const auto found = std::ranges::find(browser_session.catalog, "selected.caf.json", &CatalogResource::path);
        ASSERT_NE(found, browser_session.catalog.end());
        uint64_t request = 0;
        ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), request, error)) << error;
        const auto row = [&]() -> BrowserView* {
            const auto current = std::ranges::find(views.rows, request, &BrowserView::request);
            return current == views.rows.end() ? nullptr : &*current;
        };
        await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        const auto* received = row();
        ASSERT_NE(received, nullptr);
        const auto* snapshot = std::get_if<AreaViewSnapshot>(&received->snapshot);
        ASSERT_NE(snapshot, nullptr);
        ASSERT_EQ(snapshot->view.objects.size(), 1u);
        const auto target = snapshot->view.objects[0].object;
        ASSERT_EQ(target.type, nw::ObjectType::creature);
        if (restart) {
            EXPECT_NE(target, old_target);
        } else {
            old_target = target;
        }
        ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
        await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::live; });
        ASSERT_FALSE(HasFatalFailure());
        uint64_t manifest_request = 0;
        ASSERT_TRUE(open_browser_information(browser_session, views, now(), manifest_request, error)) << error;
        const auto manifest_row = [&]() -> BrowserView* {
            const auto current = std::ranges::find(views.rows, manifest_request, &BrowserView::request);
            return current == views.rows.end() ? nullptr : &*current;
        };
        await([&] { const auto* current = manifest_row(); return current && current->phase == BrowserViewPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_TRUE(install_browser_views(views, {&manifest_request, 1}, now(), error)) << error;
        await([&] { const auto* current = manifest_row(); return current && current->phase == BrowserViewPhase::live; });
        ASSERT_FALSE(HasFatalFailure());
        const auto* manifest = browser_information(views, manifest_request);
        ASSERT_NE(manifest, nullptr);
        const auto schema = std::ranges::find(manifest->schemas, class_levels ? "nwn1.propsets.CreatureLevels" : "nwn1.propsets.CreatureStats", &PropsetSchema::name);
        ASSERT_NE(schema, manifest->schemas.end());
        WorkspaceCaptureQuery query;
        const auto field = std::ranges::find(schema->fields, class_levels ? (replacement ? "classes" : "class_levels") : "feats", &PropsetSchemaField::name);
        ASSERT_NE(field, schema->fields.end());
        const PropsetGrantedField destination{target, uint32_t(schema - manifest->schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
        if (class_levels) {
            const auto identity = std::ranges::find(schema->fields, replacement ? "class_levels" : "classes", &PropsetSchemaField::name);
            ASSERT_NE(identity, schema->fields.end());
            query.primitives.push_back({destination, 3, 1});
            query.dependencies.push_back({{target, destination.schema, uint32_t(identity - schema->fields.begin() + 1)}, 3, 1});
        } else {
            query.arrays.push_back(destination);
        }
        auto& authoring = browser_connection.authoring;
        ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, manifest->generation, now(), error)) << error;
        await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
        const auto& captured = authoring.captured->assignments;
        if (class_levels) {
            ASSERT_EQ(captured.propsets.fields.size(), 1u);
            EXPECT_EQ(captured.propsets.expected.integers, std::vector<int32_t>{replacement ? (restart ? 2 : 10) : (restart ? 21 : 20)});
            ASSERT_EQ(captured.dependencies.fields.size(), 1u);
            EXPECT_EQ(captured.dependencies.expected.integers, std::vector<int32_t>{replacement ? 20 : 10});
        } else {
            ASSERT_EQ(captured.arrays.fields.size(), 1u);
            EXPECT_EQ(captured.arrays.expected.integers, (restart ? std::vector<int32_t>{1, 2} : std::vector<int32_t>{}));
        }
        if (!restart) {
            WorkspaceIntent intent;
            intent.assignments = authoring.captured->assignments;
            if (class_levels) {
                intent.assignments.propsets.desired.integers = {replacement ? 2 : 21};
            } else {
                intent.assignments.arrays.desired.integers = {1, 2};
                intent.assignments.arrays.fields[0].after_count = 2;
            }
            ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
            await([&] { return authoring.outcome && !authoring.acknowledgment; });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
        }
        close_browser_connection(browser_connection);
        close_browser_session(browser_session);
        browser_connection.authoring = {};
        fs::remove_all(cache);
        if (!restart) {
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            ASSERT_TRUE(WIFSIGNALED(child.status));
            EXPECT_EQ(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024), before);
        } else {
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            ASSERT_EQ(WEXITSTATUS(child.status), 0);
            if (class_levels) {
                if (replacement) {
                    native["creatures"][0]["nwn1.propsets.CreatureLevels"]["classes"][3] = 2;
                    auto& source = native["creatures"][0];
                    source["components"].erase("ability_loadout");
                    source["nwn1.propsets.CreatureSpellbook"]["entries"] = Json::array({{{"class_id", 2}, {"spell_level", 0}, {"slot", -1}, {"spell_id", 11}, {"metamagic", 0}, {"flags", 1}},
                        {{"class_id", 4}, {"spell_level", 0}, {"slot", -1}, {"spell_id", 13}, {"metamagic", 0}, {"flags", 1}},
                        {{"class_id", 10}, {"spell_level", 1}, {"slot", 0}, {"spell_id", 15}, {"metamagic", 2}, {"flags", 3}}});
                    source["nwn1.propsets.CreatureSpellbook"]["entries"].erase(2);
                } else {
                    native["creatures"][0]["nwn1.propsets.CreatureLevels"]["class_levels"][3] = 21;
                }
            } else {
                native["creatures"][0]["nwn1.propsets.CreatureStats"]["feats"] = {1, 2};
            }
            EXPECT_EQ(detail::read_workspace_file(project / "shared/decoy.caf.json", 1024 * 1024), decoy_bytes);
            EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024)), native);
        }
    }
    if (replacement) {
        ASSERT_TRUE(store.open(project, error)) << error;
        WorkspaceOutcome remembered;
        ASSERT_TRUE(store.query_outcomes({&legacy_request.request, 1}, {&remembered, 1}, error)) << error;
        EXPECT_EQ(remembered.status, WorkspaceOutcomeStatus::committed);
        EXPECT_EQ(remembered.commit, 1);
        EXPECT_EQ(store.files_sequence(), store.commit_sequence());
        store.close();
    }
}

TEST_F(WorkspaceStartup, FeatsArrayRecoversByUuidAfterHostCrash)
{
    check_creature_field_recovery(CreatureRecovery::feats);
}

TEST_F(WorkspaceStartup, ClassLevelAndIdentityDependencyRecoverByUuidAfterHostCrash)
{
    check_creature_field_recovery(CreatureRecovery::class_level);
}

TEST_F(WorkspaceStartup, ClassReplacementAndLoadoutCleanupRecoverByUuidAfterHostCrash)
{
    check_creature_field_recovery(CreatureRecovery::class_replacement);
}

void WorkspaceStartup::check_inventory_recovery(bool wait_for_checkpoint)
{
    using namespace nw::toolset;
    fs::remove_all(project / ".rollnw");
    write("shared/module.ifo.json", module_bytes(false));
    const auto base = fs::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development";
    nw::Gff are{base / "test_area.are"}, git{base / "test_area.git"}, gic{base / "test_area.gic"};
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_TRUE(nw::deserialize(area, are.toplevel(), git.toplevel(), gic.toplevel()));
    area->clear();
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->uuid = *uuids::uuid::from_string("11111111-1234-4234-8234-123456789abc");
    auto* container = nw::kernel::objects().make<nw::Item>();
    auto* member = nw::kernel::objects().make<nw::Item>();
    container->resref = nw::Resref{"container"};
    member->resref = nw::Resref{"member"};
    container->uuid = *uuids::uuid::from_string("22222222-1234-4234-8234-123456789abc");
    member->uuid = *uuids::uuid::from_string("55555555-1234-4234-8234-123456789abc");
    auto& runtime = nw::kernel::runtime();
    const auto type = runtime.type_id("nwn1.propsets.ItemStats", false);
    const auto* definition = runtime.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    const auto field = definition->field_index("base_item");
    ASSERT_NE(field, UINT32_MAX);
    ASSERT_TRUE(runtime.write_value_field_at_offset(runtime.find_propset_ref(type, container->handle()),
        definition->fields[field].offset, runtime.int_type(), nw::smalls::Value::make_int(66)));
    ASSERT_TRUE(runtime.write_value_field_at_offset(runtime.find_propset_ref(type, member->handle()),
        definition->fields[field].offset, runtime.int_type(), nw::smalls::Value::make_int(21)));
    ASSERT_TRUE(member->instantiate());
    ASSERT_TRUE(container->instantiate());
    ASSERT_TRUE(container->inventory().add_item(member));
    area->items.push_back(container);
    ASSERT_TRUE(nw::kernel::objects().components().set_area(container->handle(), area->handle().id));
    Json native;
    nw::serialize(area, native);
    nw::kernel::objects().destroy(area->handle());
    native["authoring_source_marker"] = {{"preserve", Json::array({1, "two", nullptr})}};
    const auto before = native.dump();
    write("shared/selected.caf.json", before);
    auto decoy = native;
    decoy["object"]["uuid"] = "33333333-1234-4234-8234-123456789abc";
    decoy["items"][0]["object"]["uuid"] = "44444444-1234-4234-8234-123456789abc";
    const auto decoy_bytes = decoy.dump();
    write("shared/decoy.caf.json", decoy_bytes);
    nw::ObjectHandle old_target;
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ASSERT_TRUE(done()) << browser_session.diagnostic << " / " << browser_connection.authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    for (int restart = 0; restart < 2; ++restart) {
        SCOPED_TRACE(restart);
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        browse();
        ASSERT_FALSE(HasFatalFailure());
        browser_session.phase = BrowserPhase::ready;
        auto& views = browser_connection.views;
        ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
        await([&] { return views.discovered; });
        ASSERT_FALSE(HasFatalFailure());
        if (!restart) {
            const auto found = std::ranges::find(browser_session.catalog, "decoy.caf.json", &CatalogResource::path);
            ASSERT_NE(found, browser_session.catalog.end());
            uint64_t decoy_request = 0;
            ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), decoy_request, error)) << error;
            await([&] {
                const auto row = std::ranges::find(views.rows, decoy_request, &BrowserView::request);
                return row != views.rows.end() && row->phase == BrowserViewPhase::ready;
            });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_TRUE(install_browser_views(views, {&decoy_request, 1}, now(), error)) << error;
            await([&] {
                const auto row = std::ranges::find(views.rows, decoy_request, &BrowserView::request);
                return row != views.rows.end() && row->phase == BrowserViewPhase::live;
            });
            ASSERT_FALSE(HasFatalFailure());
        }
        const auto found = std::ranges::find(browser_session.catalog, "selected.caf.json", &CatalogResource::path);
        ASSERT_NE(found, browser_session.catalog.end());
        uint64_t request = 0;
        ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), request, error)) << error;
        const auto row = [&]() -> BrowserView* {
            const auto matched = std::ranges::find(views.rows, request, &BrowserView::request);
            return matched == views.rows.end() ? nullptr : &*matched;
        };
        await([&] { return row_phase_is(row(), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        const auto* snapshot = std::get_if<AreaViewSnapshot>(&require_row(row()).snapshot);
        ASSERT_NE(snapshot, nullptr);
        ASSERT_EQ(snapshot->view.objects.size(), 1u);
        const auto target = snapshot->view.objects[0].object;
        ASSERT_EQ(target.type, nw::ObjectType::item);
        if (restart) {
            EXPECT_NE(target, old_target);
        } else {
            old_target = target;
        }
        ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
        await([&] { return row_phase_is(row(), BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());
        auto& authoring = browser_connection.authoring;
        ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, 1, now(), error)) << error;
        await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
        ASSERT_FALSE(HasFatalFailure());
        const WorkspaceInventorySelection selection{target, 0};
        uint64_t page_request = 0;
        ASSERT_TRUE(open_browser_inventory_pages(browser_session, views, request, {&selection, 1}, now(), page_request, error)) << error;
        const auto page_row = [&]() -> BrowserView* {
            const auto matched = std::ranges::find(views.rows, page_request, &BrowserView::request);
            return matched == views.rows.end() ? nullptr : &*matched;
        };
        await([&] { return row_phase_is(page_row(), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        const auto pages = std::get<InventoryPageSnapshot>(require_row(page_row()).snapshot);
        ASSERT_EQ(pages.pages.size(), 1u);
        ASSERT_EQ(pages.pages[0].items.size(), 1u);
        const auto child_handle = pages.pages[0].items[0].item;
        ASSERT_TRUE(install_browser_views(views, {&page_request, 1}, now(), error)) << error;
        await([&] { return row_phase_is(page_row(), BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());
        WorkspaceCaptureQuery query;
        query.placements = {{target, child_handle}};
        ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
        ASSERT_EQ(authoring.captured->assignments.placements.size(), 1u);
        const auto baseline = authoring.captured->assignments.placements[0].expected;
        if (restart) {
            EXPECT_EQ(baseline.x, wait_for_checkpoint ? 3 : 2);
        } else {
            EXPECT_NE(baseline.x, 2);
            WorkspaceIntent intent;
            intent.assignments = authoring.captured->assignments;
            intent.assignments.placements[0].desired.x = 2;
            ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
            await([&] { return authoring.outcome && !authoring.acknowledgment; });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
            if (wait_for_checkpoint) {
                auto expected = native;
                expected["items"][0]["components"]["inventory"][0]["position"][0] = 2;
                std::string observation_error;
                const auto wait_checkpoint_json = [&](const Json& expected_json) {
                    observation_error.clear();
                    await([&] {
                        std::string bytes;
                        try {
                            // The host atomically replaces this file while we observe it.
                            // A stable-read rejection during replacement is retryable here.
                            bytes = detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024);
                        } catch (const std::runtime_error& ex) {
                            observation_error = ex.what();
                            return false;
                        }
                        observation_error.clear();
                        return Json::parse(bytes) == expected_json;
                    });
                };
                const auto began = std::chrono::steady_clock::now();
                wait_checkpoint_json(expected);
                ASSERT_FALSE(HasFatalFailure()) << observation_error;
                ASSERT_TRUE(child.running());
                RecordProperty("live_checkpoint_wait_ms", std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count()));
                RecordProperty("checkpoint_file_bytes", std::to_string(fs::file_size(project / "shared/selected.caf.json")));
                // Reacquire the current root and page; the first edit invalidated
                // the old grant, and file publication refreshed the catalog.
                ASSERT_TRUE(close_browser_views(views, {&request, 1}, now(), error)) << error;
                await([&] { return row_absent_or_phase(row(), BrowserViewPhase::empty); });
                ASSERT_FALSE(HasFatalFailure());
                const auto refreshed = std::ranges::find(browser_session.catalog, "selected.caf.json", &CatalogResource::path);
                ASSERT_NE(refreshed, browser_session.catalog.end());
                ASSERT_TRUE(open_browser_area(browser_session, views, refreshed->id, true, now(), request, error)) << error;
                await([&] { return row_phase_is(row(), BrowserViewPhase::ready); });
                ASSERT_FALSE(HasFatalFailure());
                const auto refreshed_area = std::get<AreaViewSnapshot>(require_row(row()).snapshot);
                ASSERT_EQ(refreshed_area.view.objects.size(), 1u);
                const auto refreshed_owner = refreshed_area.view.objects[0].object;
                ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
                await([&] { return row_phase_is(row(), BrowserViewPhase::live); });
                ASSERT_FALSE(HasFatalFailure());
                const WorkspaceInventorySelection refreshed_selection{refreshed_owner, 0};
                ASSERT_TRUE(open_browser_inventory_pages(browser_session, views, request, {&refreshed_selection, 1}, now(), page_request, error)) << error;
                await([&] { return row_phase_is(page_row(), BrowserViewPhase::ready); });
                ASSERT_FALSE(HasFatalFailure());
                const auto refreshed_pages = std::get<InventoryPageSnapshot>(require_row(page_row()).snapshot);
                ASSERT_EQ(refreshed_pages.pages.size(), 1u);
                ASSERT_EQ(refreshed_pages.pages[0].items.size(), 1u);
                ASSERT_TRUE(install_browser_views(views, {&page_request, 1}, now(), error)) << error;
                await([&] { return row_phase_is(page_row(), BrowserViewPhase::live); });
                ASSERT_FALSE(HasFatalFailure());
                query.placements = {{refreshed_owner, refreshed_pages.pages[0].items[0].item}};
                ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
                await([&] { return authoring.captured.has_value(); });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
                ASSERT_EQ(authoring.captured->assignments.placements.size(), 1u);
                EXPECT_EQ(authoring.captured->assignments.placements[0].expected.x, 2);
                WorkspaceIntent continued;
                continued.assignments = authoring.captured->assignments;
                continued.assignments.placements[0].desired.x = 3;
                ASSERT_TRUE(submit_browser_intent(authoring, std::move(continued), now(), error)) << error;
                await([&] { return authoring.outcome && !authoring.acknowledgment; });
                ASSERT_FALSE(HasFatalFailure());
                ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
                expected["items"][0]["components"]["inventory"][0]["position"][0] = 3;
                wait_checkpoint_json(expected);
                ASSERT_FALSE(HasFatalFailure()) << observation_error;
                ASSERT_TRUE(child.running());
                std::ifstream log_stream{project / "host.log", std::ios::binary};
                const std::string log{std::istreambuf_iterator<char>{log_stream}, {}};
                std::string timings;
                constexpr std::string_view marker = "[server/authoring] checkpoint cut=";
                size_t offset = 0;
                while ((offset = log.find(marker, offset)) != std::string::npos) {
                    const auto end = log.find('\n', offset);
                    timings.append(log, offset, end == std::string::npos ? end : end - offset);
                    timings += '\n';
                    if (end == std::string::npos) { break; }
                    offset = end + 1;
                }
                EXPECT_FALSE(timings.empty());
                RecordProperty("checkpoint_execution_log", timings);
            }
        }
        close_browser_connection(browser_connection);
        close_browser_session(browser_session);
        browser_connection.authoring = {};
        fs::remove_all(cache);
        if (!restart) {
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            ASSERT_TRUE(WIFSIGNALED(child.status));
            if (wait_for_checkpoint) {
                auto expected = native;
                expected["items"][0]["components"]["inventory"][0]["position"][0] = 3;
                EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024)), expected);
            } else {
                EXPECT_EQ(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024), before);
            }
        } else {
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            ASSERT_EQ(WEXITSTATUS(child.status), 0);
            native["items"][0]["components"]["inventory"][0]["position"][0] = wait_for_checkpoint ? 3 : 2;
            EXPECT_EQ(detail::read_workspace_file(project / "shared/decoy.caf.json", 1024 * 1024), decoy_bytes);
            EXPECT_EQ(Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024)), native);
        }
    }
}

TEST_F(WorkspaceStartup, InventoryPlacementRecoversByUuidAfterHostCrash)
{
    check_inventory_recovery(false);
}

TEST_F(WorkspaceStartup, ScheduledInventoryCheckpointPublishesWhileHostRuns)
{
    check_inventory_recovery(true);
}

TEST_F(WorkspaceStartup, OptionalLargeAreaScheduledCheckpointMeasurement)
{
    using namespace nw::toolset;
    const auto* corpus = nowide::getenv("ROLLNW_WORKSPACE_CORPUS");
    if (!corpus || !*corpus) { GTEST_SKIP() << "Set ROLLNW_WORKSPACE_CORPUS for isolated real-area measurement"; }
    const auto original_path = fs::path{corpus} / "shared/areas/z_loot_gen.caf.json";
    const auto original = detail::read_workspace_file(original_path, workspace_document_limit);
    fs::remove_all(project / ".rollnw");
    write("shared/module.ifo.json", module_bytes(false));
    write("shared/measured.caf.json", original);
    StartupChild child;
    start(child);
    ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    browse();
    ASSERT_FALSE(HasFatalFailure());
    browser_session.phase = BrowserPhase::ready;
    const auto now = [] { return detail::network_time_ms(); };
    auto& views = browser_connection.views;
    auto& authoring = browser_connection.authoring;
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(browser_connection, browser_session)) << browser_session.diagnostic;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        ASSERT_TRUE(done()) << browser_session.diagnostic << " / " << views.diagnostic << " / " << authoring.diagnostic
                            << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    ASSERT_TRUE(enable_browser_views(browser_session, views, now(), error)) << error;
    await([&] { return views.discovered; });
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(begin_browser_authoring(authoring, browser_session.dependencies.world, 1, now(), error)) << error;
    await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
    ASSERT_FALSE(HasFatalFailure());
    uint64_t request = 0;
    const auto row = [&]() -> BrowserView* {
        const auto found = std::ranges::find(views.rows, request, &BrowserView::request);
        return found == views.rows.end() ? nullptr : &*found;
    };
    for (int value = 1; value <= 2; ++value) {
        if (request) {
            ASSERT_TRUE(close_browser_views(views, {&request, 1}, now(), error)) << error;
            await([&] { return row_absent_or_phase(row(), BrowserViewPhase::empty); });
            ASSERT_FALSE(HasFatalFailure());
        }
        const auto found = std::ranges::find(browser_session.catalog, "measured.caf.json", &CatalogResource::path);
        ASSERT_NE(found, browser_session.catalog.end());
        ASSERT_TRUE(open_browser_area(browser_session, views, found->id, true, now(), request, error)) << error;
        await([&] { return row_phase_is(row(), BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        const auto target = std::get<AreaViewSnapshot>(require_row(row()).snapshot).view.area;
        ASSERT_TRUE(install_browser_views(views, {&request, 1}, now(), error)) << error;
        await([&] { return row_phase_is(row(), BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());
        WorkspaceCaptureQuery query;
        query.variables = {{target, "checkpoint_probe", nw::ScalarVariableType::integer}};
        ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
        ASSERT_EQ(authoring.captured->assignments.variables.size(), 1u);
        WorkspaceIntent intent;
        intent.assignments = authoring.captured->assignments;
        auto& variable = intent.assignments.variables[0].values;
        variable.desired_present = true;
        variable.desired.integer = value;
        ASSERT_TRUE(submit_browser_intent(authoring, std::move(intent), now(), error)) << error;
        await([&] { return authoring.outcome && !authoring.acknowledgment; });
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.diagnostic;
        auto expected = Json::parse(detail::read_workspace_file(project / "shared/measured.caf.json", workspace_document_limit));
        expected["components"]["locals"]["checkpoint_probe"]["integer"] = value;
        std::string observation_error;
        await([&] {
            std::string bytes;
            try {
                // The host atomically replaces this file while we observe it.
                // A stable-read rejection during replacement is retryable here.
                bytes = detail::read_workspace_file(project / "shared/measured.caf.json", workspace_document_limit);
            } catch (const std::runtime_error& ex) {
                observation_error = ex.what();
                return false;
            }
            observation_error.clear();
            return Json::parse(bytes) == expected;
        });
        ASSERT_FALSE(HasFatalFailure()) << observation_error;
        ASSERT_TRUE(child.running());
    }
    RecordProperty("original_file_bytes", std::to_string(original.size()));
    RecordProperty("checkpoint_file_bytes", std::to_string(fs::file_size(project / "shared/measured.caf.json")));
    close_browser_connection(browser_connection);
    child.stop();
    ASSERT_TRUE(WIFEXITED(child.status));
    ASSERT_EQ(WEXITSTATUS(child.status), 0);
    const auto log = detail::read_workspace_file(project / "host.log", 1024 * 1024);
    std::string timings;
    size_t offset = 0;
    while ((offset = log.find("[server/authoring] checkpoint cut=", offset)) != std::string::npos) {
        const auto end = log.find('\n', offset);
        timings.append(log, offset, end == std::string::npos ? end : end - offset);
        timings += '\n';
        if (end == std::string::npos) { break; }
        offset = end + 1;
    }
    EXPECT_FALSE(timings.empty());
    RecordProperty("checkpoint_execution_log", timings);
    EXPECT_EQ(detail::read_workspace_file(original_path, workspace_document_limit), original);
}

TEST_F(WorkspaceStartup, TwoClientsEditItemVisualsAndPropertiesAndRecoverAfterHostCrash)
{
    using namespace nw::toolset;
    write("shared/module.ifo.json", module_bytes(false));
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->tileset_resref = nw::Resref{"tcn01"};
    area->uuid = *uuids::uuid::from_string("a1111111-1234-4234-8234-123456789abc");
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    item->resref = nw::Resref{"peer_armor"};
    item->uuid = *uuids::uuid::from_string("a2222222-1234-4234-8234-123456789abc");
    auto& runtime = nw::kernel::runtime();
    const auto stats_type = runtime.type_id("nwn1.propsets.ItemStats", false);
    const auto* stats_def = runtime.get_struct_def(stats_type);
    ASSERT_NE(stats_def, nullptr);
    ASSERT_TRUE(runtime.write_struct_value_field(runtime.find_propset_ref(stats_type, item->handle()),
        stats_def, stats_def->field_index("base_item"), nw::smalls::Value::make_int(16)));
    auto* visuals = nw::kernel::objects().components().get_or_create_item_visuals(item->handle());
    ASSERT_NE(visuals, nullptr);
    visuals->model_colors[0] = 5;
    auto* props = nw::kernel::objects().components().get_or_create_item_properties(item->handle());
    ASSERT_NE(props, nullptr);
    props->entries = {
        nw::ItemProperty{.type = 6, .subtype = 0, .cost_table = 2, .cost_value = 1, .param_table = 255, .param_value = 0, .tag = "peer_legacy"},
    };
    ASSERT_TRUE(nw::kernel::objects().components().set_area(item->handle(), area->handle().id));
    ASSERT_TRUE(nw::kernel::objects().components().set_position(item->handle(), glm::vec3{1.0f, 1.0f, 0.0f}));
    area->items.push_back(item);
    Json native;
    nw::serialize(area, native);
    nw::kernel::objects().destroy(area->handle());
    const std::string before_bytes = native.dump();
    write("shared/selected.caf.json", before_bytes);

    nw::ObjectHandle first_live_handle{};
    for (int incarnation = 0; incarnation < 2; ++incarnation) {
        StartupChild child;
        start(child);
        ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        const size_t peer_count = incarnation == 0 ? 2 : 1;
        std::array<BrowserSession, 2> sessions;
        std::array<BrowserConnection, 2> connections;
        std::array<fs::path, 2> caches;
        const auto cleanup = create_scope_exit([&] {
            for (size_t i = 0; i < peer_count; ++i) {
                close_browser_connection(connections[i]);
                close_browser_session(sessions[i]);
                if (!caches[i].empty()) { fs::remove_all(caches[i]); }
            }
        });
        const auto now = [] { return nw::server::detail::network_time_ms(); };
        const auto await = [&](const auto& done) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            while (!done() && std::chrono::steady_clock::now() < deadline) {
                for (size_t i = 0; i < peer_count; ++i) {
                    ASSERT_TRUE(pump_browser_connection(connections[i], sessions[i])) << sessions[i].diagnostic;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            ASSERT_TRUE(done()) << connections[0].authoring.diagnostic << " / " << connections[1].authoring.diagnostic
                                << "\n"
                                << detail::read_workspace_file(project / "host.log", 1024 * 1024);
        };
        const auto port = Json::parse(detail::read_workspace_file(project / "ready.json", 1024)).at("port").get<uint16_t>();
        for (size_t i = 0; i < peer_count; ++i) {
            caches[i] = project / ("item-peer-cache-" + std::to_string(incarnation) + "-" + std::to_string(i));
            ASSERT_TRUE(start_browser_session(sessions[i], caches[i], error)) << error;
            ASSERT_TRUE(connect_browser(connections[i], sessions[i], port, {}, error)) << error;
        }
        await([&] {
            for (size_t i = 0; i < peer_count; ++i) {
                if (sessions[i].phase != BrowserPhase::finalize) { return false; }
            }
            return true;
        });
        ASSERT_FALSE(HasFatalFailure());
        for (size_t i = 0; i < peer_count; ++i) {
            sessions[i].phase = BrowserPhase::ready;
            ASSERT_TRUE(enable_browser_views(sessions[i], connections[i].views, now(), error)) << error;
        }
        await([&] {
            for (size_t i = 0; i < peer_count; ++i) {
                if (!connections[i].views.discovered) { return false; }
            }
            return true;
        });
        ASSERT_FALSE(HasFatalFailure());

        // Open manifest & area on each peer.
        std::array<uint64_t, 2> manifest_req{}, area_req{};
        std::array<nw::ObjectHandle, 2> item_handles{};
        uint32_t visuals_schema = 0, visuals_color_field = 0;
        uint32_t props_schema = 0, props_entries_field = 0;
        for (size_t i = 0; i < peer_count; ++i) {
            auto& views = connections[i].views;
            ASSERT_TRUE(open_browser_information(sessions[i], views, now(), manifest_req[i], error)) << error;
            await([&] {
                const auto it = std::ranges::find(views.rows, manifest_req[i], &BrowserView::request);
                return it != views.rows.end() && it->phase == BrowserViewPhase::ready;
            });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_TRUE(install_browser_views(views, {&manifest_req[i], 1}, now(), error)) << error;
            await([&] {
                const auto it = std::ranges::find(views.rows, manifest_req[i], &BrowserView::request);
                return it != views.rows.end() && it->phase == BrowserViewPhase::live;
            });
            ASSERT_FALSE(HasFatalFailure());
            const auto* manifest = browser_information(views, manifest_req[i]);
            ASSERT_NE(manifest, nullptr);
            if (i == 0) {
                for (size_t s = 0; s < manifest->schemas.size(); ++s) {
                    if (manifest->schemas[s].name == nw::smalls::item_visuals_schema_name) {
                        visuals_schema = uint32_t(s + 1);
                        for (size_t f = 0; f < manifest->schemas[s].fields.size(); ++f) {
                            if (manifest->schemas[s].fields[f].name == "model_colors") { visuals_color_field = uint32_t(f + 1); }
                        }
                    } else if (manifest->schemas[s].name == nw::smalls::item_properties_schema_name) {
                        props_schema = uint32_t(s + 1);
                        for (size_t f = 0; f < manifest->schemas[s].fields.size(); ++f) {
                            if (manifest->schemas[s].fields[f].name == "entries") { props_entries_field = uint32_t(f + 1); }
                        }
                    }
                }
                ASSERT_NE(visuals_schema, 0u);
                ASSERT_NE(visuals_color_field, 0u);
                ASSERT_NE(props_schema, 0u);
                ASSERT_NE(props_entries_field, 0u);
            }
            const auto found = std::ranges::find(sessions[i].catalog, "selected.caf.json", &CatalogResource::path);
            ASSERT_NE(found, sessions[i].catalog.end());
            ASSERT_TRUE(open_browser_area(sessions[i], views, found->id, true, now(), area_req[i], error)) << error;
            await([&] {
                const auto it = std::ranges::find(views.rows, area_req[i], &BrowserView::request);
                return it != views.rows.end() && it->phase == BrowserViewPhase::ready;
            });
            ASSERT_FALSE(HasFatalFailure());
            const auto it = std::ranges::find(views.rows, area_req[i], &BrowserView::request);
            const auto snap = std::get<AreaViewSnapshot>(it->snapshot);
            ASSERT_EQ(snap.view.objects.size(), 1u);
            item_handles[i] = snap.view.objects[0].object;
            ASSERT_TRUE(install_browser_views(views, {&area_req[i], 1}, now(), error)) << error;
            await([&] {
                const auto live_it = std::ranges::find(views.rows, area_req[i], &BrowserView::request);
                return live_it != views.rows.end() && live_it->phase == BrowserViewPhase::live;
            });
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_TRUE(begin_browser_authoring(connections[i].authoring, manifest->world, manifest->generation, now(), error)) << error;
            await([&] { return connections[i].authoring.phase == BrowserAuthoringPhase::ready; });
            ASSERT_FALSE(HasFatalFailure());
        }

        const auto reopen_area = [&](size_t peer) {
            auto& views = connections[peer].views;
            if (area_req[peer]) {
                ASSERT_TRUE(close_browser_views(views, {&area_req[peer], 1}, now(), error)) << error;
                await([&] {
                    const auto it = std::ranges::find(views.rows, area_req[peer], &BrowserView::request);
                    return it == views.rows.end() || it->phase == BrowserViewPhase::empty;
                });
                ASSERT_FALSE(HasFatalFailure());
            }
            const auto found = std::ranges::find(sessions[peer].catalog, "selected.caf.json", &CatalogResource::path);
            ASSERT_NE(found, sessions[peer].catalog.end());
            ASSERT_TRUE(open_browser_area(sessions[peer], views, found->id, true, now(), area_req[peer], error)) << error;
            await([&] {
                const auto it = std::ranges::find(views.rows, area_req[peer], &BrowserView::request);
                return it != views.rows.end() && it->phase == BrowserViewPhase::ready;
            });
            ASSERT_FALSE(HasFatalFailure());
            const auto it = std::ranges::find(views.rows, area_req[peer], &BrowserView::request);
            const auto snap = std::get<AreaViewSnapshot>(it->snapshot);
            ASSERT_EQ(snap.view.objects.size(), 1u);
            item_handles[peer] = snap.view.objects[0].object;
            ASSERT_TRUE(install_browser_views(views, {&area_req[peer], 1}, now(), error)) << error;
            await([&] {
                const auto live_it = std::ranges::find(views.rows, area_req[peer], &BrowserView::request);
                return live_it != views.rows.end() && live_it->phase == BrowserViewPhase::live;
            });
            ASSERT_FALSE(HasFatalFailure());
        };
        const auto capture_visual_and_props = [&](size_t peer) {
            WorkspaceCaptureQuery q;
            q.primitives = {{{item_handles[peer], visuals_schema, visuals_color_field}, 0, 1}};
            q.records = {{item_handles[peer], props_schema, props_entries_field}};
            EXPECT_TRUE(request_browser_capture(connections[peer].authoring, q, now(), error)) << error;
            await([&] { return connections[peer].authoring.captured.has_value(); });
        };

        if (incarnation == 0) {
            first_live_handle = item_handles[0];
            ASSERT_EQ(item_handles[0], item_handles[1]);

            // Both peers capture initial state simultaneously.
            capture_visual_and_props(0);
            capture_visual_and_props(1);
            ASSERT_EQ(connections[0].authoring.captured->status, WorkspaceCaptureStatus::ready);
            ASSERT_EQ(connections[1].authoring.captured->status, WorkspaceCaptureStatus::ready);
            const auto peer0_initial = connections[0].authoring.captured->assignments;
            const auto peer1_initial = connections[1].authoring.captured->assignments;
            EXPECT_EQ(peer0_initial.propsets.expected.integers, (std::vector<int32_t>{5}));
            EXPECT_EQ(peer0_initial.records.fields[0].expected.count, 1u);

            // Peer 0 edits model_colors[0] = 77 -> commits.
            WorkspaceIntent p0_visual;
            p0_visual.assignments = peer0_initial;
            p0_visual.assignments.records = {};
            p0_visual.assignments.propsets.desired.integers = {77};
            ASSERT_TRUE(submit_browser_intent(connections[0].authoring, std::move(p0_visual), now(), error)) << error;
            await([&] { return connections[0].authoring.outcome && !connections[0].authoring.acknowledgment; });
            ASSERT_EQ(connections[0].authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << connections[0].authoring.diagnostic;

            // Peer 1 attempts stale write to model_colors[0] = 33 using pre-edit capture -> MUST conflict!
            reopen_area(1);
            ASSERT_FALSE(HasFatalFailure());
            WorkspaceIntent p1_stale;
            p1_stale.assignments = peer1_initial;
            p1_stale.assignments.records = {};
            p1_stale.assignments.propsets.desired.integers = {33};
            ASSERT_TRUE(submit_browser_intent(connections[1].authoring, std::move(p1_stale), now(), error)) << error;
            await([&] { return connections[1].authoring.outcome && !connections[1].authoring.acknowledgment; });
            EXPECT_EQ(connections[1].authoring.outcome->outcome.status, WorkspaceOutcomeStatus::rejected);

            // Peer 1 edits disjoint core.item.ItemProperties (removes legacy row) -> commits!
            WorkspaceIntent p1_props;
            p1_props.assignments = peer1_initial;
            p1_props.assignments.propsets.fields.clear();
            p1_props.assignments.propsets.elements.clear();
            p1_props.assignments.propsets.versions.clear();
            p1_props.assignments.propsets.expected.integers.clear();
            p1_props.assignments.propsets.desired.integers.clear();
            auto& desired = p1_props.assignments.records.fields[0].desired;
            desired.count = desired.total = 0;
            desired.integers.clear();
            desired.strings.clear();
            for (auto& col : desired.columns) {
                col.offset = 0;
            }
            ASSERT_TRUE(submit_browser_intent(connections[1].authoring, std::move(p1_props), now(), error)) << error;
            await([&] { return connections[1].authoring.outcome && !connections[1].authoring.acknowledgment; });
            ASSERT_EQ(connections[1].authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << connections[1].authoring.diagnostic;

            // Peer 0 personal undo restores model_colors[0] = 5 WITHOUT undoing Peer 1's property removal!
            reopen_area(0);
            ASSERT_FALSE(HasFatalFailure());
            ASSERT_TRUE(submit_browser_history(connections[0].authoring, false, now(), error)) << error;
            await([&] { return connections[0].authoring.outcome && !connections[0].authoring.acknowledgment; });
            ASSERT_EQ(connections[0].authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << connections[0].authoring.diagnostic;
            reopen_area(0);
            ASSERT_FALSE(HasFatalFailure());
            capture_visual_and_props(0);
            EXPECT_EQ(connections[0].authoring.captured->assignments.propsets.expected.integers, (std::vector<int32_t>{5}));
            EXPECT_EQ(connections[0].authoring.captured->assignments.records.fields[0].expected.count, 0u);

            // Peer 0 redoes (model_colors[0] = 77) while Peer 1's property removal remains committed.
            ASSERT_TRUE(submit_browser_history(connections[0].authoring, true, now(), error)) << error;
            await([&] { return connections[0].authoring.outcome && !connections[0].authoring.acknowledgment; });
            ASSERT_EQ(connections[0].authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << connections[0].authoring.diagnostic;

            // SIGKILL before checkpoint! Verify on-disk .caf.json is still untouched pre-edit bytes.
            ASSERT_EQ(kill(child.pid, SIGKILL), 0);
            ASSERT_EQ(waitpid(child.pid, &child.status, 0), child.pid);
            child.finished = true;
            ASSERT_TRUE(WIFSIGNALED(child.status));
            EXPECT_EQ(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024), before_bytes);
        } else {
            // Incarnation 1: recovered by UUID from WAL! Verify BOTH visual and property edits survived SIGKILL.
            capture_visual_and_props(0);
            ASSERT_EQ(connections[0].authoring.captured->status, WorkspaceCaptureStatus::ready);
            EXPECT_EQ(connections[0].authoring.captured->assignments.propsets.expected.integers, (std::vector<int32_t>{77}));
            EXPECT_EQ(connections[0].authoring.captured->assignments.records.fields[0].expected.count, 0u);
            child.stop();
            ASSERT_TRUE(WIFEXITED(child.status));
            ASSERT_EQ(WEXITSTATUS(child.status), 0);
            const auto saved = Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024));
            ASSERT_EQ(saved["items"].size(), 1u);
            EXPECT_EQ(saved["items"][0]["components"]["item_visuals"]["model_colors"][0], 77);
            EXPECT_TRUE(saved["items"][0]["components"]["item_properties"].empty());
        }
    }
    (void)first_live_handle;
}

TEST_F(WorkspaceStartup, ConnectedEditableFieldsCommitUndoRedoRejectAndCheckpointAcrossObjects)
{
    using namespace nw::toolset;
    write("shared/module.ifo.json", module_bytes(false));

    // Create standalone Creature blueprint JSON.
    auto* bp_creature = nw::kernel::objects().load<nw::Creature>("wizard_pm");
    ASSERT_NE(bp_creature, nullptr);
    bp_creature->resref = nw::Resref{"edit_bp_cr"};
    bp_creature->uuid = *uuids::uuid::from_string("b1111111-1234-4234-8234-123456789abc");
    Json bp_json;
    ASSERT_TRUE(nw::serialize(bp_creature, bp_json, nw::SerializationProfile::blueprint));
    nw::kernel::objects().destroy(bp_creature->handle());
    write("shared/edit_bp_cr.utc.json", bp_json.dump());

    // Create Area with placed Door and Sound.
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->tileset_resref = nw::Resref{"tcn01"};
    area->flags = nw::AreaFlags::interior;
    area->weather.chance_rain = 15;
    area->weather.fog_clip_distance = 50.0f;
    area->weather.color_sun_ambient = 0x102030u;
    area->weather.color_sun_diffuse = 0x203040u;
    area->weather.color_sun_fog = 0x304050u;
    area->weather.color_moon_ambient = 0x405060u;
    area->weather.color_moon_diffuse = 0x506070u;
    area->weather.color_moon_fog = 0x607080u;
    area->scripts.on_enter = nw::Resref{"old_a_enter"};
    area->uuid = *uuids::uuid::from_string("b2222222-1234-4234-8234-123456789abc");

    auto* door = nw::kernel::objects().load<nw::Door>("door_ttr_002");
    ASSERT_NE(door, nullptr);
    door->uuid = *uuids::uuid::from_string("b3333333-1234-4234-8234-123456789abc");
    ASSERT_TRUE(nw::kernel::objects().components().set_area(door->handle(), area->handle().id));
    ASSERT_TRUE(nw::kernel::objects().components().set_position(door->handle(), glm::vec3{2.0f, 2.0f, 0.0f}));
    area->doors.push_back(door);

    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    sound->resref = nw::Resref{"placed_snd"};
    sound->uuid = *uuids::uuid::from_string("b4444444-1234-4234-8234-123456789abc");
    ASSERT_TRUE(nw::kernel::objects().components().set_area(sound->handle(), area->handle().id));
    ASSERT_TRUE(nw::kernel::objects().components().set_position(sound->handle(), glm::vec3{3.0f, 3.0f, 0.0f}));
    area->sounds.push_back(sound);

    Json area_json;
    nw::serialize(area, area_json);
    nw::kernel::objects().destroy(area->handle());
    write("shared/selected.caf.json", area_json.dump());

    StartupChild child;
    start(child);
    ASSERT_TRUE(wait_ready(child)) << detail::read_workspace_file(project / "host.log", 1024 * 1024);

    BrowserSession session;
    BrowserConnection conn;
    const fs::path editable_cache = project / "editable-fields-cache";
    const auto cleanup = create_scope_exit([&] {
        close_browser_connection(conn);
        close_browser_session(session);
        fs::remove_all(editable_cache);
    });
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            ASSERT_TRUE(pump_browser_connection(conn, session)) << session.diagnostic;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        ASSERT_TRUE(done()) << conn.authoring.diagnostic << "\n"
                            << detail::read_workspace_file(project / "host.log", 1024 * 1024);
    };
    const auto view_phase_is = [&](uint64_t req, BrowserViewPhase expected_phase) {
        const auto it = std::ranges::find(conn.views.rows, req, &BrowserView::request);
        return it != conn.views.rows.end() && it->phase == expected_phase;
    };

    const auto port = Json::parse(detail::read_workspace_file(project / "ready.json", 1024)).at("port").get<uint16_t>();
    ASSERT_TRUE(start_browser_session(session, editable_cache, error)) << error;
    ASSERT_TRUE(connect_browser(conn, session, port, {}, error)) << error;
    await([&] { return session.phase == BrowserPhase::finalize; });
    ASSERT_FALSE(HasFatalFailure());
    session.phase = BrowserPhase::ready;
    ASSERT_TRUE(enable_browser_views(session, conn.views, now(), error)) << error;
    await([&] { return conn.views.discovered; });
    ASSERT_FALSE(HasFatalFailure());

    // Open information manifest, rules manifest, and authoring stream.
    uint64_t manifest_req = 0, rules_req = 0;
    ASSERT_TRUE(open_browser_information(session, conn.views, now(), manifest_req, error)) << error;
    await([&] { return view_phase_is(manifest_req, BrowserViewPhase::ready); });
    ASSERT_TRUE(install_browser_views(conn.views, {&manifest_req, 1}, now(), error)) << error;
    await([&] { return view_phase_is(manifest_req, BrowserViewPhase::live); });
    ASSERT_TRUE(open_browser_rule_catalogues(session, conn.views, now(), rules_req, error)) << error;
    await([&] { return view_phase_is(rules_req, BrowserViewPhase::ready); });
    ASSERT_TRUE(install_browser_views(conn.views, {&rules_req, 1}, now(), error)) << error;
    await([&] { return view_phase_is(rules_req, BrowserViewPhase::live); });
    const auto* manifest = browser_information(conn.views, manifest_req);
    ASSERT_NE(manifest, nullptr);
    ASSERT_TRUE(begin_browser_authoring(conn.authoring, manifest->world, manifest->generation, now(), error)) << error;
    await([&] { return conn.authoring.phase == BrowserAuthoringPhase::ready; });
    ASSERT_FALSE(HasFatalFailure());

    const auto schema_field = [&](std::string_view schema, std::string_view field) -> std::pair<uint32_t, uint32_t> {
        for (size_t s = 0; s < manifest->schemas.size(); ++s) {
            if (manifest->schemas[s].name != schema) { continue; }
            for (size_t f = 0; f < manifest->schemas[s].fields.size(); ++f) {
                if (manifest->schemas[s].fields[f].name == field) {
                    return {uint32_t(s + 1), uint32_t(f + 1)};
                }
            }
        }
        ADD_FAILURE() << "Missing manifest field: " << schema << "." << field;
        return {0, 0};
    };
    const auto find_cat = [&](std::string_view path) -> uint32_t {
        const auto it = std::ranges::find(session.catalog, path, &CatalogResource::path);
        EXPECT_NE(it, session.catalog.end()) << path;
        return it == session.catalog.end() ? 0 : it->id;
    };

    // Open Module, Area, and standalone Creature blueprint sequentially.
    uint64_t mod_req = 0, area_req = 0, bp_req = 0;
    const auto open_all = [&] {
        for (uint64_t* req : {&mod_req, &area_req, &bp_req}) {
            if (*req) {
                ASSERT_TRUE(close_browser_views(conn.views, {req, 1}, now(), error)) << error;
                await([&] {
                    const auto it = std::ranges::find(conn.views.rows, *req, &BrowserView::request);
                    return it == conn.views.rows.end() || it->phase == BrowserViewPhase::empty;
                });
                ASSERT_FALSE(HasFatalFailure());
                *req = 0;
            }
        }
        ASSERT_TRUE(open_browser_module(session, conn.views, nw::LanguageID::english, now(), mod_req, error)) << error;
        await([&] { return view_phase_is(mod_req, BrowserViewPhase::ready); });
        ASSERT_TRUE(install_browser_views(conn.views, {&mod_req, 1}, now(), error)) << error;
        await([&] { return view_phase_is(mod_req, BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());

        ASSERT_TRUE(open_browser_area(session, conn.views, find_cat("selected.caf.json"), true, now(), area_req, error)) << error;
        await([&] { return view_phase_is(area_req, BrowserViewPhase::ready); });
        ASSERT_TRUE(install_browser_views(conn.views, {&area_req, 1}, now(), error)) << error;
        await([&] { return view_phase_is(area_req, BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());

        ASSERT_TRUE(open_browser_object(session, conn.views, find_cat("edit_bp_cr.utc.json"), now(), bp_req, error)) << error;
        await([&] { return view_phase_is(bp_req, BrowserViewPhase::ready); });
        ASSERT_TRUE(install_browser_views(conn.views, {&bp_req, 1}, now(), error)) << error;
        await([&] { return view_phase_is(bp_req, BrowserViewPhase::live); });
        ASSERT_FALSE(HasFatalFailure());
    };
    open_all();
    ASSERT_FALSE(HasFatalFailure());

    const auto mod_it = std::ranges::find(conn.views.rows, mod_req, &BrowserView::request);
    const auto area_it = std::ranges::find(conn.views.rows, area_req, &BrowserView::request);
    ASSERT_NE(mod_it, conn.views.rows.end());
    ASSERT_NE(area_it, conn.views.rows.end());
    const auto* bp_snap = browser_object(conn.views, bp_req);
    ASSERT_NE(bp_snap, nullptr);
    const auto mod_handle = mod_it->accepted.module;
    const auto& area_snap = std::get<AreaViewSnapshot>(area_it->snapshot);
    const auto area_handle = area_it->accepted.area;
    const auto bp_handle = bp_snap->object;
    nw::ObjectHandle door_handle{}, sound_handle{};
    for (const auto& obj : area_snap.view.objects) {
        if (obj.object.type == nw::ObjectType::door) { door_handle = obj.object; }
        if (obj.object.type == nw::ObjectType::sound) { sound_handle = obj.object; }
    }
    ASSERT_NE(mod_handle, nw::ObjectHandle{});
    ASSERT_NE(area_handle, nw::ObjectHandle{});
    ASSERT_NE(bp_handle, nw::ObjectHandle{});
    ASSERT_NE(door_handle, nw::ObjectHandle{});
    ASSERT_NE(sound_handle, nw::ObjectHandle{});

    const auto [area_s, area_f_int] = schema_field("core.area.AreaFields", "flag_interior");
    const auto [area_s2, area_f_ug] = schema_field("core.area.AreaFields", "flag_underground");
    const auto [area_s3, area_f_fog] = schema_field("core.area.AreaFields", "fog_clip_distance");
    const auto [area_sc1, area_f_csa] = schema_field("core.area.AreaFields", "color_sun_ambient");
    const auto [area_sc2, area_f_csd] = schema_field("core.area.AreaFields", "color_sun_diffuse");
    const auto [area_sc3, area_f_csf] = schema_field("core.area.AreaFields", "color_sun_fog");
    const auto [area_sc4, area_f_cma] = schema_field("core.area.AreaFields", "color_moon_ambient");
    const auto [area_sc5, area_f_cmd] = schema_field("core.area.AreaFields", "color_moon_diffuse");
    const auto [area_sc6, area_f_cmf] = schema_field("core.area.AreaFields", "color_moon_fog");
    const auto [mod_s, mod_f_xp] = schema_field("core.module.ModuleFields", "xpscale");
    const auto [mod_s2, mod_f_mph] = schema_field("core.module.ModuleFields", "minutes_per_hour");
    const auto [mod_s3, mod_f_pos] = schema_field("core.module.ModuleFields", "entry_position");
    const auto [cr_s, cr_f_cr] = schema_field("nwn1.propsets.CreatureStats", "cr");
    const auto [cr_s2, cr_f_skills] = schema_field("nwn1.propsets.CreatureStats", "skills");
    const auto [snd_s, snd_f_dmin] = schema_field("nwn1.propsets.SoundState", "distance_min");
    const auto [snd_s2, snd_f_dmax] = schema_field("nwn1.propsets.SoundState", "distance_max");
    const auto [snd_s3, snd_f_times] = schema_field("nwn1.propsets.SoundState", "times");
    ASSERT_EQ(area_s, area_s2);
    ASSERT_EQ(area_s, area_s3);
    ASSERT_EQ(area_s, area_sc1);
    ASSERT_EQ(area_s, area_sc2);
    ASSERT_EQ(area_s, area_sc3);
    ASSERT_EQ(area_s, area_sc4);
    ASSERT_EQ(area_s, area_sc5);
    ASSERT_EQ(area_s, area_sc6);
    ASSERT_EQ(mod_s, mod_s2);
    ASSERT_EQ(mod_s, mod_s3);
    ASSERT_EQ(cr_s, cr_s2);
    ASSERT_EQ(snd_s, snd_s2);
    ASSERT_EQ(snd_s, snd_s3);

    // 0. Verify all 6 Area RGB color fields arrive in connected authored_object_details_v3.
    {
        const auto details_it = std::ranges::find(manifest->views, "authored_object_details_v3", &PropsetInformationView::name);
        ASSERT_NE(details_it, manifest->views.end());
        const uint32_t details_view = static_cast<uint32_t>(details_it - manifest->views.begin() + 1);
        const InformationRecordSelection area_sel{area_handle, details_view, uint8_t(nw::smalls::PropsetClient::toolset), {0}};
        uint64_t rec_req = 0;
        ASSERT_TRUE(open_browser_records(session, conn.views, area_req, manifest_req, rules_req, {&area_sel, 1}, now(), rec_req, error)) << error;
        await([&] { return view_phase_is(rec_req, BrowserViewPhase::ready); });
        ASSERT_FALSE(HasFatalFailure());
        InformationRecordsView received_details;
        ASSERT_TRUE(build_browser_record_values(conn.views, rec_req, received_details, error)) << error;
        ASSERT_EQ(received_details.results.size(), 1u);
        const uint32_t row_count = received_details.results[0].total;
        ASSERT_EQ(received_details.results[0].pages.size(), 1u);
        const auto& dpage = received_details.results[0].pages[0];
        for (const std::string_view expected_field : {"color_sun_ambient", "color_sun_diffuse", "color_sun_fog",
                 "color_moon_ambient", "color_moon_diffuse", "color_moon_fog"}) {
            bool found = false;
            for (uint32_t r = 0; r < row_count; ++r) {
                if (dpage.strings[4 * row_count + r] == "core.area.AreaFields"
                    && dpage.strings[5 * row_count + r] == expected_field) {
                    found = true;
                }
            }
            EXPECT_TRUE(found) << "Missing connected Details row for " << expected_field;
        }
        ASSERT_TRUE(close_browser_views(conn.views, {&rec_req, 1}, now(), error)) << error;
        await([&] {
            const auto it = std::ranges::find(conn.views.rows, rec_req, &BrowserView::request);
            return it == conn.views.rows.end() || it->phase == BrowserViewPhase::empty;
        });
    }

    // 1. Capture & commit batch across Area (flags, fog, all 6 RGB colors), placed Door/Sound (incl. times 0->3), Module, and standalone Creature blueprint!
    WorkspaceCaptureQuery q;
    q.primitives = {
        {{area_handle, area_s, area_f_int}, 0, 1},
        {{area_handle, area_s, area_f_ug}, 0, 1},
        {{area_handle, area_s, area_f_fog}, 0, 1},
        {{area_handle, area_s, area_f_csa}, 0, 1},
        {{area_handle, area_s, area_f_csd}, 0, 1},
        {{area_handle, area_s, area_f_csf}, 0, 1},
        {{area_handle, area_s, area_f_cma}, 0, 1},
        {{area_handle, area_s, area_f_cmd}, 0, 1},
        {{area_handle, area_s, area_f_cmf}, 0, 1},
        {{mod_handle, mod_s, mod_f_xp}, 0, 1},
        {{mod_handle, mod_s, mod_f_pos}, 0, 3},
        {{bp_handle, cr_s, cr_f_cr}, 0, 1},
        {{sound_handle, snd_s, snd_f_dmin}, 0, 1},
        {{sound_handle, snd_s, snd_f_dmax}, 0, 1},
        {{sound_handle, snd_s, snd_f_times}, 0, 1},
    };
    q.arrays = {{bp_handle, cr_s, cr_f_skills}};
    q.texts = {
        {area_handle, "area.on_enter", plain_text_selector},
        {mod_handle, "object_tag", plain_text_selector},
        {mod_handle, "module.min_game_version", plain_text_selector},
        {mod_handle, "module.on_load", plain_text_selector},
        {bp_handle, "nwn1.propsets.CreatureDescriptor.subrace", plain_text_selector},
        {bp_handle, "nwn1.propsets.CreatureDescriptor.on_spawn", plain_text_selector},
        {door_handle, "nwn1.propsets.DoorState.key_name", plain_text_selector},
        {door_handle, "nwn1.propsets.DoorState.on_open", plain_text_selector},
    };
    ASSERT_TRUE(request_browser_capture(conn.authoring, q, now(), error)) << error;
    await([&] { return conn.authoring.captured.has_value(); });
    ASSERT_EQ(conn.authoring.captured->status, WorkspaceCaptureStatus::ready) << conn.authoring.diagnostic;
    const auto initial = conn.authoring.captured->assignments;

    WorkspaceIntent edit;
    edit.assignments = initial;
    edit.assignments.propsets.desired.integers[0] = 0;        // clear interior
    edit.assignments.propsets.desired.integers[1] = 1;        // set underground
    edit.assignments.propsets.desired.integers[2] = 0x112233; // color_sun_ambient
    edit.assignments.propsets.desired.integers[3] = 0x223344; // color_sun_diffuse
    edit.assignments.propsets.desired.integers[4] = 0x334455; // color_sun_fog
    edit.assignments.propsets.desired.integers[5] = 0x445566; // color_moon_ambient
    edit.assignments.propsets.desired.integers[6] = 0x556677; // color_moon_diffuse
    edit.assignments.propsets.desired.integers[7] = 0x667788; // color_moon_fog
    edit.assignments.propsets.desired.integers[8] = 65;       // mod xpscale
    edit.assignments.propsets.desired.integers[9] = 3;        // sound times: Specific Hours (0) -> Always (3)
    edit.assignments.propsets.desired.reals[0] = 88.5f;       // area fog_clip_distance
    edit.assignments.propsets.desired.reals[2] = 9.5f;        // mod entry_position[1]
    edit.assignments.propsets.desired.reals[4] = 7.25f;       // bp creature cr
    edit.assignments.propsets.desired.reals[5] = 4.5f;        // placed sound distance_min
    edit.assignments.propsets.desired.reals[6] = 20.0f;       // placed sound distance_max (>= distance_min)
    ASSERT_GT(edit.assignments.arrays.expected.integers.size(), 0u);
    edit.assignments.arrays.desired.integers = edit.assignments.arrays.expected.integers;
    edit.assignments.arrays.desired.integers[0] = 19;
    edit.assignments.arrays.fields[0].after_offset = edit.assignments.arrays.fields[0].before_offset;
    edit.assignments.arrays.fields[0].after_count = edit.assignments.arrays.fields[0].before_count;
    edit.assignments.strings[0].desired = "new_a_enter";
    edit.assignments.strings[1].desired = "CONNECTED_MOD";
    edit.assignments.strings[2].desired = "1.89";
    edit.assignments.strings[3].desired = "connected_load";
    edit.assignments.strings[4].desired = "Drow";
    edit.assignments.strings[5].desired = "nw_c2_default9";
    edit.assignments.strings[6].desired = "MASTER_KEY";
    edit.assignments.strings[7].desired = "door_on_open";

    ASSERT_TRUE(submit_browser_intent(conn.authoring, std::move(edit), now(), error)) << error;
    await([&] { return conn.authoring.outcome && !conn.authoring.acknowledgment; });
    ASSERT_EQ(conn.authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << conn.authoring.diagnostic;

    // 2. Stale submission with pre-edit capture must reject!
    WorkspaceIntent stale;
    stale.assignments = initial;
    stale.assignments.propsets.desired.integers[2] = 99;
    ASSERT_TRUE(submit_browser_intent(conn.authoring, std::move(stale), now(), error)) << error;
    await([&] { return conn.authoring.outcome && !conn.authoring.acknowledgment; });
    EXPECT_EQ(conn.authoring.outcome->outcome.status, WorkspaceOutcomeStatus::rejected);

    // 3. Refresh views after commit and verify out-of-range rejection (Module minutes_per_hour = 0, Sound distance_min > distance_max, Area color > 0xFFFFFF).
    open_all();
    ASSERT_FALSE(HasFatalFailure());
    WorkspaceCaptureQuery bad_q;
    bad_q.primitives = {
        {{mod_handle, mod_s, mod_f_mph}, 0, 1},
        {{area_handle, area_s, area_f_csa}, 0, 1},
        {{sound_handle, snd_s, snd_f_dmin}, 0, 1},
    };
    ASSERT_TRUE(request_browser_capture(conn.authoring, bad_q, now(), error)) << error;
    await([&] { return conn.authoring.captured.has_value(); });
    ASSERT_EQ(conn.authoring.captured->status, WorkspaceCaptureStatus::ready);
    const auto bad_base = conn.authoring.captured->assignments;
    WorkspaceIntent bad_mph;
    bad_mph.assignments = bad_base;
    bad_mph.assignments.propsets.desired.integers[0] = 0;
    ASSERT_TRUE(submit_browser_intent(conn.authoring, std::move(bad_mph), now(), error)) << error;
    await([&] { return conn.authoring.outcome && !conn.authoring.acknowledgment; });
    EXPECT_EQ(conn.authoring.outcome->outcome.status, WorkspaceOutcomeStatus::rejected);

    WorkspaceIntent bad_color;
    bad_color.assignments = bad_base;
    bad_color.assignments.propsets.desired.integers[1] = 0x1000000;
    ASSERT_TRUE(submit_browser_intent(conn.authoring, std::move(bad_color), now(), error)) << error;
    await([&] { return conn.authoring.outcome && !conn.authoring.acknowledgment; });
    EXPECT_EQ(conn.authoring.outcome->outcome.status, WorkspaceOutcomeStatus::rejected);

    WorkspaceIntent bad_snd;
    bad_snd.assignments = bad_base;
    bad_snd.assignments.propsets.desired.reals[0] = 25.0f; // > distance_max (20.0)
    ASSERT_TRUE(submit_browser_intent(conn.authoring, std::move(bad_snd), now(), error)) << error;
    await([&] { return conn.authoring.outcome && !conn.authoring.acknowledgment; });
    EXPECT_EQ(conn.authoring.outcome->outcome.status, WorkspaceOutcomeStatus::rejected);

    // 4. Personal undo restores ALL edited fields, then personal redo re-applies them!
    ASSERT_TRUE(submit_browser_history(conn.authoring, false, now(), error)) << error;
    await([&] { return conn.authoring.outcome && !conn.authoring.acknowledgment; });
    ASSERT_EQ(conn.authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << conn.authoring.diagnostic;

    open_all();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(request_browser_capture(conn.authoring, q, now(), error)) << error;
    await([&] { return conn.authoring.captured.has_value(); });
    EXPECT_EQ(conn.authoring.captured->assignments.propsets.expected.integers[0], 1);
    EXPECT_EQ(conn.authoring.captured->assignments.propsets.expected.integers[1], 0);
    EXPECT_EQ(conn.authoring.captured->assignments.propsets.expected.integers[2], 0x102030);
    EXPECT_EQ(conn.authoring.captured->assignments.propsets.expected.integers[9], 0);
    EXPECT_EQ(conn.authoring.captured->assignments.strings[0].expected, "old_a_enter");
    EXPECT_EQ(conn.authoring.captured->assignments.strings[4].expected, initial.strings[4].expected);

    ASSERT_TRUE(submit_browser_history(conn.authoring, true, now(), error)) << error;
    await([&] { return conn.authoring.outcome && !conn.authoring.acknowledgment; });
    ASSERT_EQ(conn.authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << conn.authoring.diagnostic;

    // 5. Stop owned server cleanly (writes checkpoints) and verify exact persisted JSON on disk!
    child.stop();
    ASSERT_TRUE(WIFEXITED(child.status));
    ASSERT_EQ(WEXITSTATUS(child.status), 0);

    const auto saved_mod = Json::parse(detail::read_workspace_file(project / "shared/module.ifo.json", 1024 * 1024));
    EXPECT_EQ(saved_mod.at("tag").get_ref<const std::string&>(), "CONNECTED_MOD");
    EXPECT_EQ(saved_mod.at("min_game_version").get_ref<const std::string&>(), "1.89");
    EXPECT_EQ(saved_mod.at("scripts").at("on_load").get_ref<const std::string&>(), "connected_load");
    EXPECT_EQ(saved_mod.at("xpscale").get<int32_t>(), 65);
    EXPECT_FLOAT_EQ(saved_mod.at("entry_position")[1].get<float>(), 9.5f);

    const auto saved_area = Json::parse(detail::read_workspace_file(project / "shared/selected.caf.json", 1024 * 1024));
    EXPECT_EQ(saved_area.at("flags").get<uint32_t>(), static_cast<uint32_t>(nw::AreaFlags::underground));
    EXPECT_FLOAT_EQ(saved_area.at("weather").at("fog_clip_distance").get<float>(), 88.5f);
    EXPECT_EQ(saved_area.at("weather").at("color_sun_ambient").get<uint32_t>(), 0x112233u);
    EXPECT_EQ(saved_area.at("weather").at("color_sun_diffuse").get<uint32_t>(), 0x223344u);
    EXPECT_EQ(saved_area.at("weather").at("color_sun_fog").get<uint32_t>(), 0x334455u);
    EXPECT_EQ(saved_area.at("weather").at("color_moon_ambient").get<uint32_t>(), 0x445566u);
    EXPECT_EQ(saved_area.at("weather").at("color_moon_diffuse").get<uint32_t>(), 0x556677u);
    EXPECT_EQ(saved_area.at("weather").at("color_moon_fog").get<uint32_t>(), 0x667788u);
    EXPECT_EQ(saved_area.at("scripts").at("on_enter").get_ref<const std::string&>(), "new_a_enter");
    EXPECT_EQ(saved_area.at("doors")[0].at("nwn1.propsets.DoorState").at("key_name").get_ref<const std::string&>(), "MASTER_KEY");
    EXPECT_EQ(saved_area.at("doors")[0].at("nwn1.propsets.DoorState").at("on_open").get_ref<const std::string&>(), "door_on_open");
    EXPECT_FLOAT_EQ(saved_area.at("sounds")[0].at("nwn1.propsets.SoundState").at("distance_min").get<float>(), 4.5f);
    EXPECT_EQ(saved_area.at("sounds")[0].at("nwn1.propsets.SoundState").at("times").get<int32_t>(), 3);

    const auto saved_bp = Json::parse(detail::read_workspace_file(project / "shared/edit_bp_cr.utc.json", 1024 * 1024));
    EXPECT_EQ(saved_bp.at("nwn1.propsets.CreatureDescriptor").at("subrace").get_ref<const std::string&>(), "Drow");
    EXPECT_EQ(saved_bp.at("nwn1.propsets.CreatureDescriptor").at("on_spawn").get_ref<const std::string&>(), "nw_c2_default9");
    EXPECT_FLOAT_EQ(saved_bp.at("nwn1.propsets.CreatureStats").at("cr").get<float>(), 7.25f);
    EXPECT_EQ(saved_bp.at("nwn1.propsets.CreatureStats").at("skills")[0].get<int32_t>(), 19);
}
#endif
} // namespace
