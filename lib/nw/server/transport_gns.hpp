#pragma once

#include "browser_catalog.hpp"
#include "catalog_views.hpp"
#include "protocol.hpp"
#include "sim_runtime.hpp"
#include "view_subscriptions.hpp"
#include "view_transfer.hpp"
#include "workspace_authoring.hpp"
#include "workspace_insertions.hpp"
#include "workspace_protocol.hpp"

#include <absl/container/flat_hash_map.h>
#include <steam/steamnetworkingsockets.h>

#include <chrono>
#include <deque>

namespace nw::server {

constexpr size_t transport_native_controls_limit = 128;
constexpr size_t transport_native_control_bytes_limit = 256 * 1024;
constexpr size_t transport_view_send_slots = view_transfer_concurrent_limit; // Slot 0 = view_send; slots 1..7 = extra_view_sends for streaming peers.
constexpr uint32_t transport_edit_messages_per_pump = 64;
constexpr uint32_t transport_live_messages_per_pump = 2048;
constexpr uint64_t transport_live_pump_budget_ns = 1000000ULL;

// Rare queue-pressure staging only: validated owned wire, decoded again on
// drain. This avoids retaining the large selection union in every queued row.
struct DeferredNativeControl {
    std::string wire;
    uint64_t queued_ms = 0;
};

struct WorkspacePeerFields {
    uint64_t world = 0, generation = 0;
    std::vector<PropsetRequestedField> primitives;
    std::vector<TextFieldSelection> texts;
    std::vector<ObjectSpatialTarget> spatial;
    std::vector<ObjectHandle> spawns;
    std::vector<ScalarVariableTarget> variables;
    std::vector<InventoryPlacementTarget> placements;
    std::vector<TileFieldTarget> tiles;
    std::vector<WorkspaceAreaMemberGrant> removals;
    std::vector<PropsetGrantedField> arrays;
    std::vector<PropsetGrantedField> records;
};

// Private host preparation, never decoded from peer bytes. Source acquisitions
// can be released after this independent instance and comparison are captured.
struct WorkspacePlacementPreview {
    uint64_t request = 0;
    ObjectHandle area{};
    WorkspacePlacementSourceCuts sources;
    PreparedWorkspaceInsertions objects;
};
struct RetainedPlacementPreview {
    WorkspacePlacementPreview value;
    uint64_t subscription = 0, started_ms = 0;
    size_t bytes = 0, objects = 0;
};

struct Connection {
    HSteamNetConnection handle = k_HSteamNetConnection_Invalid;
    uint32_t session_index = UINT32_MAX;
    bool closed = false;
    std::chrono::steady_clock::time_point opened;
    uint64_t admission_attempt = 0;
    uint64_t player = 0;
    SimSessionRole role = SimSessionRole::player;
    bool dependencies_ready = false;
    uint64_t grant_generation = 0;
    int64_t workspace_stream = 0;
    bool workspace_discover_pending = false;
    WorkspacePeerFields authoring_fields; // Explicit host grants, never inferred from views.
    uint64_t last_view_subscription = 0;
    uint32_t spatial_cursor = 0; // Round-robin over this peer's bounded interests.
    ViewSendState view_send;
    std::array<ViewSendState, transport_view_send_slots - 1> extra_view_sends;
    uint32_t view_transfer_window = 0; // Negotiated RNWT streaming window; 0 = pull-only (slot 0 only).
    ViewSubscriptions subscriptions;
    bool catalog_views_ready = false;
    uint64_t browser_sent_revision = 0, browser_acked_revision = 0;
    uint64_t browser_progress_ms = 0;
    uint64_t browser_retry_request = 0, browser_retry_revision = 0;
    // Native catalog/interest/pull/cancel order survives an unsolicited patch.
    // <=128 rows / 256 KiB owned string capacity; oldest row has a 120s lease.
    std::deque<DeferredNativeControl> native_controls;
    size_t native_control_bytes = 0;
    uint64_t last_placement_request = 0;
    std::unique_ptr<RetainedPlacementPreview> placement_preview;
};

[[nodiscard]] inline size_t connection_view_send_capacity(const Connection& peer) noexcept
{
    return peer.view_transfer_window > 0 ? transport_view_send_slots : 1;
}

[[nodiscard]] inline ViewSendState& connection_view_send_slot(Connection& peer, size_t slot) noexcept
{
    return slot == 0 ? peer.view_send : peer.extra_view_sends[slot - 1];
}

[[nodiscard]] inline const ViewSendState& connection_view_send_slot(const Connection& peer, size_t slot) noexcept
{
    return slot == 0 ? peer.view_send : peer.extra_view_sends[slot - 1];
}

[[nodiscard]] inline ViewSendState* vacant_view_send(Connection& peer) noexcept
{
    const size_t limit = connection_view_send_capacity(peer);
    for (size_t i = 0; i < limit; ++i) {
        auto& slot = connection_view_send_slot(peer, i);
        if (slot.phase != ViewTransferPhase::active) { return &slot; }
    }
    return nullptr;
}

[[nodiscard]] inline const ViewSendState* vacant_view_send(const Connection& peer) noexcept
{
    const size_t limit = connection_view_send_capacity(peer);
    for (size_t i = 0; i < limit; ++i) {
        const auto& slot = connection_view_send_slot(peer, i);
        if (slot.phase != ViewTransferPhase::active) { return &slot; }
    }
    return nullptr;
}

[[nodiscard]] inline bool has_active_view_send(const Connection& peer) noexcept
{
    for (size_t i = 0; i < transport_view_send_slots; ++i) {
        if (connection_view_send_slot(peer, i).phase == ViewTransferPhase::active) { return true; }
    }
    return false;
}

[[nodiscard]] inline ViewSendState* find_view_send(Connection& peer, const ViewTransferKey& key) noexcept
{
    for (size_t i = 0; i < transport_view_send_slots; ++i) {
        auto& slot = connection_view_send_slot(peer, i);
        if ((slot.phase == ViewTransferPhase::active || slot.phase == ViewTransferPhase::complete)
            && slot.begin.key == key) { return &slot; }
    }
    return nullptr;
}

inline void clear_view_send_slots(Connection& peer) noexcept
{
    for (size_t i = 0; i < transport_view_send_slots; ++i) {
        ViewSendState released;
        std::swap(connection_view_send_slot(peer, i), released);
    }
}

[[nodiscard]] inline size_t peer_view_send_bytes(const Connection& peer) noexcept
{
    size_t total = 0;
    for (size_t i = 0; i < transport_view_send_slots; ++i) {
        const auto& slot = connection_view_send_slot(peer, i);
        if (!slot.bytes.empty()) { total += slot.bytes.capacity() + 1; }
    }
    return total;
}

struct BrokerLink {
    uint16_t port = 0;
    AccessToken credential{};
};

struct TransportStats {
    uint32_t received = 0;
    uint32_t rejected = 0;
    uint32_t disconnected = 0;
};

struct SimPublishStats {
    size_t lane_a_frames_sent = 0;
    size_t lane_a_frames_dropped = 0;
    size_t lane_a_bytes_sent = 0;
    size_t lane_b_batches_sent = 0;
    size_t lane_b_conversations_sent = 0;
    size_t lane_b_journals_sent = 0;
    size_t lane_b_resync_marked = 0;
    size_t lane_b_resync_sent = 0;
    size_t lane_b_bytes_sent = 0;
};

// Process singleton, same owner thread as World. GNS's internal workers retain
// only GNS-owned buffers; callbacks update connection rows, never kernel state.
// The World borrow must outlive this transport. GNS requires its own opaque
// connection/poll-group handles and API pointer at this cold boundary.
struct Transport {
    World* world = nullptr;
    const BrowserCatalog* browser = nullptr; // namespace owner outlives transport
    ViewAuthority* view_authority = nullptr; // native owner outlives transport
    CatalogViews* catalog_views = nullptr;   // optional catalog native owner
    WorkspaceStore* workspace = nullptr;     // recovered store owner outlives transport
    WorkspaceAuthoring* authoring = nullptr; // optional typed owner, explicit attachment
    SimRuntime* sim_runtime = nullptr;       // optional live/preview simulation owner
    RunMode run_mode = RunMode::edit_workspace;
    uint32_t max_messages_per_pump = transport_edit_messages_per_pump;
    uint64_t max_pump_ns = 0; // 0 = unbounded single-batch drain (edit mode)
    int64_t sim_lane_a_pending_limit = 64 * 1024;
    int64_t sim_lane_b_pending_limit = 192 * 1024;
    bool toolset_text_authoring = false; // Explicit local-owner host policy, never a client flag.
    WorkspaceContext workspace_context;  // grant is supplied by each admitted connection
    ISteamNetworkingSockets* sockets = nullptr;
    HSteamListenSocket listener = k_HSteamListenSocket_Invalid;
    HSteamNetPollGroup poll_group = k_HSteamNetPollGroup_Invalid;
    std::vector<AccessToken> credentials;
    AccessToken owner_token{};
    bool bypass_authentication = false;
    std::vector<Connection> connections;
    absl::flat_hash_map<HSteamNetConnection, uint32_t> connection_indices;
    std::vector<uint8_t> connected_sessions;
    uint16_t port = 0;
    uint32_t connection_capacity = 0;
    HSteamNetConnection broker_connection = k_HSteamNetConnection_Invalid;
    BrokerLink broker;
    uint64_t next_admission_attempt = 1;
    bool broker_connected = false;
    bool broker_registered = false;
    bool broker_ready = false;
    bool broker_failed = false;
    std::chrono::steady_clock::time_point broker_opened;
    std::string dependency_message;  // immutable declaration, encoded once per host
    std::string browser_publication; // one immutable <=64 KiB patch shared by peers
    uint64_t browser_publication_revision = 0;
};

// Cold singleton reservation across the host's exclusive prepare/drain/publish
// interval. No pump, competing writer or transport move may interleave. The
// catalog token supplies already validated wire bytes; preparation copies them
// before disk publication. Receiver/catalog borrows must outlive the token.
class PreparedBrowserPublication {
public:
    PreparedBrowserPublication() = default;
    PreparedBrowserPublication(const PreparedBrowserPublication&) = delete;
    PreparedBrowserPublication& operator=(const PreparedBrowserPublication&) = delete;
    PreparedBrowserPublication(PreparedBrowserPublication&&) noexcept;
    PreparedBrowserPublication& operator=(PreparedBrowserPublication&&) noexcept;
    bool ready() const noexcept { return owner_ != nullptr; }

private:
    friend bool prepare_browser_publication(Transport&, const PreparedCatalogUpdates&, PreparedBrowserPublication&, std::string&);
    friend bool publish_browser_publication(Transport&, BrowserCatalog&, PreparedCatalogUpdates&&, PreparedBrowserPublication&&, std::string&);
    Transport* owner_ = nullptr;
    const BrowserCatalog* catalog_ = nullptr;
    uint64_t world_ = 0, generation_ = 0, epoch_ = 0, previous_ = 0, revision_ = 0;
    std::string wire_;
};

// Rejects an outstanding ACK barrier before any new file drain; failure leaves
// output unchanged. Publication validates the exact paired tokens before calling
// publish_catalog_updates, then installs owned wire/connection rows without any
// further allocation or failure. Post-drain failure requires host fencing.
bool prepare_browser_publication(Transport& transport, const PreparedCatalogUpdates& catalog,
    PreparedBrowserPublication& output, std::string& error);
bool publish_browser_publication(Transport& transport, BrowserCatalog& catalog,
    PreparedCatalogUpdates&& metadata, PreparedBrowserPublication&& prepared, std::string& error);
bool broadcast_browser_publication(Transport& transport, uint64_t revision, std::string wire, std::string& error);
bool browser_publication_pending(const Transport& transport) noexcept;

// Development host binds IPv4 loopback only, ports 1..65535. GNS does not accept
// an ephemeral listener port. Credentials are host-provisioned; no public deployment policy is
// implied. Reject zero/duplicate tokens and a second GNS owner.
// The host must have loaded dependencies before opening. Hello sends their
// declaration; world data waits for dependencies_ready for this incarnation.
bool open_transport(Transport& transport, World& world,
    std::span<const AccessToken> credentials, uint16_t port, std::string& diagnostic,
    const std::vector<std::string>& haks, std::string_view tlk);

// Local browsing uses a catalog and no actor or equipment grants. The catalog
// borrow must outlive transport. Optional local bypass still requires readiness.
bool open_browser_transport(Transport& transport, World& world,
    const AccessToken& owner_token, const BrowserCatalog& catalog,
    uint16_t port, std::string& diagnostic, const std::vector<std::string>& haks, std::string_view tlk,
    bool bypass_authentication = false);

// Cold singleton configuration before peers connect. Enforces per-mode session
// capacity limits (<=8 for edit/preview, <=256 for live) and rejects live/preview
// mode when a WorkspaceStore or WorkspaceAuthoring owner is already attached.
bool configure_transport_run_mode(Transport& transport, RunMode mode, std::string& diagnostic);

// Cold singleton attachment before peers connect. Attaches an initialized
// SimRuntime in live_game or preview_game mode for RNSC gameplay command
// ingestion and Lane A (RNSP unreliable) / Lane B (RNSE/RNCV/RNJV reliable) publication.
bool attach_sim_runtime(Transport& transport, SimRuntime& runtime, std::string& diagnostic);

// Simulation-mode startup: matches occupied SimRuntime areas against BrowserCatalog
// area documents and records area_document_ids on SimRuntime. Live Area handles
// are registered into CatalogViews on demand when clients open an area view
// (and unregistered when unpinned) so modules with >view_root_limit areas scale
// cleanly while preserving identical ObjectHandles across AreaViewSnapshot and RNSP/RNSE.
bool bind_live_sim_areas(CatalogViews& owner, const BrowserCatalog& catalog,
    SimRuntime& runtime, std::string& diagnostic);

// Publishes Lane A (20 Hz unreliable AOI-filtered RNSP pose frames) and Lane B
// (reliable RNSE gameplay event batches) to all bound authenticated peers.
// Lane A drops stale frames for congested peers without stalling or disconnecting
// others; Lane B marks congested slow consumers resync_required without stalling peers.
bool publish_sim_views(Transport& transport, SimRuntime& runtime,
    SimPublishStats& out_stats, bool force_pose_baseline = false);

// Cold singleton attachment before any connections. Enables explicit stream
// discovery/reconciliation on a recovered browsing host, never property writes.
// The caller supplies its schema digest (currently an empty operation set).
// No database is created here.
bool attach_workspace_transport(Transport& transport, WorkspaceStore& store,
    std::string_view schema_digest, std::string& diagnostic);

// Cold attachment before connections; exact store/catalog/views/transport must
// match the author's initialized borrows. Neither attachment nor stream opening
// grants a field. Owner must outlive transport and close after it.
bool attach_workspace_authoring(Transport& transport, WorkspaceAuthoring& owner, std::string& diagnostic);

// Trusted host only: <=8 distinct authenticated, dependency-ready peers with
// opened streams. Grant stream must equal that connection's stream. Validates
// native fields before copying all rows; failure preserves all grants. Empty
// selections revoke. Connections own copies, not caller spans.
bool grant_transport_authoring(Transport& transport, std::span<const uint32_t> connections,
    std::span<const WorkspaceAuthoringGrant> grants, std::string& diagnostic);

// Host-only batch publication after preview preparation, <=8 distinct peers.
// Requires current installed Area scope and explicit toolset authoring policy.
// <=64 MiB / 100000 measured native nodes across existing AND candidate previews.
// Atomic: failure keeps every input/peer unchanged; success consumes candidates.
// Captured request IDs increase per peer, including after cancellation. No commit.
bool retain_transport_placement_previews(Transport&, std::span<const uint32_t> peers,
    std::span<WorkspacePlacementPreview>, uint64_t now_ms, std::string& error);
// <=8 distinct peer indices, aligned request IDs. Stale cancels are inert.
// Invalid batches reject before releasing anything. No wire send or durable edit.
bool release_transport_placement_previews(Transport&, std::span<const uint32_t> peers,
    std::span<const uint64_t> requests, std::string& error);
// Singleton transport pump maintenance: scope closure/revocation and 120s lease.
// Pending deltas on the SAME Area subscription do not revoke a preview by themselves.
void expire_transport_placement_previews(Transport&, uint64_t now_ms);

// Sessions redeem short-lived tickets through the configured loopback
// broker. Current player identities come only from that broker connection.
// A lost broker link closes these sessions; restart/re-admission is explicit.
bool open_brokered_transport(Transport& transport, World& world,
    const BrokerLink& broker, uint16_t port, std::string& diagnostic,
    const std::vector<std::string>& haks, std::string_view tlk);

// Optional native-owner attachment before peers connect. No objects are loaded,
// no subscriptions opened and no capabilities granted by attachment itself.
bool attach_view_authority(Transport& transport, ViewAuthority& authority, std::string& diagnostic);
// Explicit read-only module policy: every admitted peer may browse this catalog
// and open selected roots through common handle-scoped interests. Attach before
// connections; catalog/owner must share the current World and outlive transport.
bool attach_catalog_views(Transport& transport, CatalogViews& owner,
    const BrowserCatalog& catalog, std::string& diagnostic);
// Trusted grants for <=16 distinct authenticated peers with no data interests
// or active transfers. A connection manifest may remain; changed
// capabilities/generation invalidate it on the next pump.
// Full-area visibility only; hosts needing per-object visibility must not grant
// this scope. Generation revocation disconnects and drops every interest.
bool grant_transport_views(Transport& transport, std::span<const uint32_t> connections,
    std::span<const ViewReadGrant> grants, std::string& diagnostic);

constexpr size_t transport_view_bytes_limit = 64 * 1024 * 1024;

// Trusted owner-thread entry point after subscription admission and capture at S.
// Indices borrow the current connection table until the next pump (which may
// compact it). <=16 distinct, authenticated/dependency-ready peers; one active
// transfer each, increasing subscription IDs, <=16 MiB per batch / 64 MiB allocated
// across the host. Validation/capacity failure leaves all transfers unchanged.
// Per-peer send failure closes that peer and reports false in sent; earlier sends
// cannot be rolled back. No application calls this before it has a view consumer.
bool offer_transport_views(Transport& transport, std::span<const uint32_t> connections,
    std::span<const ViewSnapshot> snapshots, std::span<bool> sent, std::string& diagnostic);

// Drain at most 64 messages, release every received GNS buffer, and process
// owned decoded values on the owner. Incoming messages are at most 64 KiB;
// per-peer send/receive queues are bounded at 256 KiB. Browser publications retain
// one paced shared patch, one raw retry and a bounded native-control FIFO per peer;
// the 120s ACK lease bounds waiting. Other response paths close slow peers before
// further mutations; reconnect requires inspection, not blind replay.
bool pump_transport(Transport& transport, TransportStats& stats);
void close_transport(Transport& transport);

} // namespace nw::server
