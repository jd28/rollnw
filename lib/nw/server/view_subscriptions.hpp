#pragma once

#include "../smalls/profile_previews.hpp"
#include "text_assignments.hpp"
#include "tile_bindings.hpp"
#include "view_interest.hpp"
#include "workspace_views.hpp"

namespace nw::server {

constexpr size_t view_root_limit = 64;
constexpr size_t view_interest_limit = 32;
enum class ViewInterestPhase : uint8_t { receiving,
    installing,
    live };

struct ViewRootSource {
    ObjectHandle object{};
    uint32_t document = 0;
    uint64_t revision = 0;
    bool toolset = false; // Area overlays only; standalone roots must leave false.
};
constexpr size_t view_area_cuts_limit = 8;
struct ViewAreaCut {
    uint64_t baseline = 0, sequence = 0;
    uint32_t count = 0;
    std::array<AreaSpatialRow, area_spatial_delta_rows_limit> objects;
    std::vector<ObjectHandle> removed; // Membership cut, optionally with tiles; <=128 total changed owners.
    ViewObjectRows inserted;
    size_t membership_bytes = 0;         // Conservative owned capacity, immutable after preparation.
    std::vector<AreaTileDeltaRow> tiles; // Exclusive with objects/count; <=2048 sorted changed cells.
};
struct ViewRoot {
    ViewRootSource source;      // document==0 marks a free, stable slot
    WorkspaceBindings bindings; // Area: root + directly placed objects; standalone: root only.
    uint32_t pins = 0;
    uint64_t sequence = 0;         // Carried-forward publication cut.
    uint64_t changed_sequence = 0; // Oldest snapshot cut still valid for this root.
    // Ordered committed Area cuts; allocated before acceptance, <=8.
    // Unsupported changes clear continuity. Never grants a peer a newer scope.
    std::vector<ViewAreaCut> area_changes;
};
struct ViewModule {
    ObjectHandle object{}; // Host-owned singleton; never an owned catalog Area.
    uint32_t pins = 0;
    uint64_t sequence = 0;
    uint64_t changed_sequence = 0;
};
struct ViewPreviewObjects {
    ObjectHandle parent{}; // Invalid marks unprepared; an empty prepared selection retains its parent.
    uint64_t sequence = 0, resource_generation = 0;
    uint32_t total = 0;
    std::vector<smalls::ProfilePreviewObject> rows;
    std::string diagnostic;
    bool operator==(const ViewPreviewObjects&) const = default;
};
struct ViewAuthority {
    uint64_t world = 0, service_generation = 0, sequence = 0;
    std::array<ViewRoot, view_root_limit> roots;
    // Host-owned metadata at the same stable indices; children gain no grants.
    std::array<ViewPreviewObjects, view_root_limit> previews;
    ViewModule module;
    PropsetBindings propset_bindings;
    TextBindings text_bindings;
    TileBindings tile_bindings;
    RuleCatalogues rule_catalogues;
};
struct ViewReadGrant {
    uint32_t capabilities = 0;
    std::vector<ObjectHandle> areas; // trusted, sorted full handles
    ObjectHandle module{};           // Explicit scope, no descendant grants.
    uint64_t propset_generation = 0;
    std::vector<PropsetGrantedField> propset_fields; // Trusted sorted exact fields, <=4096.
    // Optional HOST policy: named fields for these audiences within explicit
    // native scopes. 0=exact grants only, 1=game, 2=toolset, 3=both. Never decoded
    // from client input. No inventory/descendant grants or per-object tables.
    uint8_t propset_clients = 0;
    uint8_t presentation_clients = 0; // Separate trusted derived-row grant, 0..3.
    uint64_t catalogue_generation = 0;
    uint8_t catalogue_client = 0;      // One trusted audience: game=1 or toolset=2.
    std::vector<uint32_t> catalogues;  // <=16 sorted unique exact IDs in this generation.
    std::vector<ObjectHandle> objects; // Trusted sorted standalone roots; areas+objects <=64. No descendants.
};
struct ViewInventoryMember {
    ObjectHandle item{}, parent{};
    bool operator==(const ViewInventoryMember&) const = default;
};
struct ViewSubscription {
    ViewInterestMessage accepted;
    uint32_t root = 0; // Module: UINT32_MAX; connection manifest: UINT32_MAX-1; Area/standalone: index.
    ViewInterestPhase phase = ViewInterestPhase::receiving;
    uint64_t progress_ms = 0;
    uint64_t pending_area_sequence = 0;                  // Installed accepted.key remains unchanged until applied.
    ViewKind update_kind = ViewKind::area_spatial_delta; // Pending or last applied delta, for exact duplicate controls.
    bool spatial_updates = false;                        // Host enables only after negotiated delivery begins.
    std::vector<ObjectHandle> observed;                  // <=16 owners + 16*128 members, no native borrows.
    std::vector<ViewInventoryMember> inventory_members;  // Sorted by item; same-peer page supplies trusted parent context.
    std::vector<PropsetGrantedField> propset_fields;     // <=128 selected targets for revocation checks.
    uint8_t presentation_clients = 0;                    // Union of admitted named audiences for revocation.
    uint64_t inventory_parent = 0;                       // Earlier same-peer grid/Store-list interest; bounds the dependency chain.
    uint8_t catalogue_client = 0;
    std::vector<uint32_t> catalogues; // Grant snapshot; changes revoke connection-scoped rule interests.
};
struct ViewSubscriptions {
    ViewReadGrant grant;
    uint64_t last_request = 0, next_subscription = 1;
    std::vector<ViewSubscription> rows;
};

inline ViewTransferKey view_subscription_transfer_key(const ViewSubscription& row)
{
    auto key = row.accepted.key;
    if (row.pending_area_sequence) {
        key.kind = row.update_kind;
        key.context.sequence = row.pending_area_sequence;
    }
    return key;
}

// Native-owner registration only. Existing roots remain owned by the host and
// must stay pinned; content changes advance changed_sequence as well as sequence. Initial name
// field versions are 1 for this read-only gate; authoring needs version publication.
// At most 64 registered roots / 100,000 direct bindings; no native allocation/destruction.
// Initialize world/service_generation/sequence before registering. Batch <=16;
// atomic failure. Area or nine standalone document types; no inventory traversal
// or implicit read grants. Direct bindings cannot overlap across roots/documents.
// Unregister refuses pinned roots and stale services. Slots remain stable.
bool register_view_roots(ViewAuthority& authority, std::span<const ViewRootSource> input, std::string& error);
// Thin Area-source conversion over the same registration batch.
bool register_view_roots(ViewAuthority& authority, std::span<const WorkspaceAreaSource> input, std::string& error);
bool unregister_view_roots(ViewAuthority& authority, std::span<const ObjectHandle> input, std::string& error);
// One preloaded host Module is a true singleton. No native allocation/destruction
// or area instantiation. Register at current sequence; unregister refuses pins.
// Host/resources outlive registration and all subscriptions, before kernel shutdown.
bool register_view_module(ViewAuthority& authority, ObjectHandle module, std::string& error);
bool unregister_view_module(ViewAuthority& authority, std::string& error);
// One world's schema is a singleton configured by a batch of explicit exports.
// No native object lookup/allocation. Greater generations replace atomically and
// invalidate prior propset subscriptions/grants on reconciliation. Empty exports
// publish no fields. Caller must reconcile before sending further view data.
bool register_view_propsets(ViewAuthority& authority, uint64_t generation,
    std::span<const PropsetExportField> exports, std::string& error);
// Same atomic registration/generation contract, from profile-declared named
// information views. Publishes metadata only; host field grants stay explicit.
// Also merges the host-supplied, prevalidated optional typed record declarations
// without invoking their providers. Schema changes require a new generation.
// Optional assignment declarations add server-local eligibility for exported
// fields, never grants; changes require the same greater schema generation.
// Explicit text declarations compile separately from read records and publish
// atomically at that same epoch. Missing declarations clear text eligibility.
bool register_view_information(ViewAuthority& authority, uint64_t generation,
    std::span<const smalls::PropsetViewDefinition> views, std::string& error,
    std::span<const smalls::ProfileRecordView> records = {},
    std::span<const smalls::PropsetAssignmentDefinition> assignments = {},
    std::span<const smalls::TextAssignmentDefinition> text_assignments = {},
    std::span<const smalls::TileFieldDefinition> tile_assignments = {});
// Freeze the selected profile's shared records before catalogue admission. No
// object pins; current service/world and strictly newer rules generation required.
bool register_view_rule_catalogues(ViewAuthority& authority, uint64_t generation, std::string& error);
bool validate_view_grant(const ViewAuthority& authority, const ViewReadGrant& grant, std::string& error);

// <=16 parallel peer rows. Capacity mismatch changes nothing; other failures
// produce per-row rejection and preserve old output snapshots. Each capture is
// bounded to 16 MiB; a full 16-peer call may produce 256 MiB plus caller-owned
// old views. GNS uses size-one calls and its aggregate sender budget. Capture
// and registration occur at the same owner-thread boundary. The caller sends accepted before offering
// the resulting snapshot, and closes the interest if offering fails.
// Lists require an admitted unchanged source_sequence and admitted owners;
// returned Store members must belong to those native owners. Installed Store-list
// pages can supply the same selected Item membership as grid pages, never edit
// or field grants. Membership edits must advance the affected root change fence.
// Variables use that exact source sequence too. Module scope grants only its
// own locals; Area scope grants root/direct bound owners, never referenced
// object/location variable targets. Nested Items require a live same-peer page
// containing every unbound target; closing it invalidates Variables. No profile hooks.
// Selected Item lists and nested grid pages use the same installed-page boundary
// and lifetime. Each kind still requires its own host read capability. Grid owners
// are directly bound Creature/Item/Placeable objects or Items admitted by one live
// same-peer parent covering the entire batch. Descendants retain their ancestor
// interests; close/revocation invalidates the chain (<=32 total peer interests).
// Returned members are observed for invalidation, never added to field grants.
// Propsets: one connection manifest without a native pin, one baseline at a time.
// Baseline requires its live installed manifest, exact schema/source generations,
// and every owner/field in native scope and an exact or named-audience host grant. No implicit
// descendants, profile names, receiver bindings or rule-code matching.
// Named inspections reuse those manifest/sequence/scope checks and a separate
// trusted presentation audience mask. No raw field grant implies derived access;
// declaration and host audience must both permit every requested named row.
// Unbound Item information also requires one live same-peer inventory page
// interest covering all nested targets; closing it invalidates the information.
// Typed records use the same derived audience and scope admission, plus an exact
// nonzero rules generation. Validate the whole selection before running profile
// providers; capture complete results into <=1 MiB owned values, without VM roots.
// Optional producer parent context comes from that same installed inventory page;
// directly bound owners receive an invalid parent. Clients cannot choose context.
// Optional container-root context follows that page's older admitted membership
// chain to the directly bound owner. Missing/cyclic ancestry rejects the batch;
// no native inventory scan or client-supplied root is used.
// Record-only profiles require no presentation-string hook. Parent/grant/schema/
// rules/source changes invalidate their values through the same subscription.
// Shared catalogues: one connection manifest and one page batch, no native pins.
// Pages require a live installed manifest and exact generation/ID/audience grants.
// Object sequence advancement preserves these immutable records. Grant/service/
// generation changes or parent close require resync; normal transfer leases apply.
bool open_view_subscriptions(ViewAuthority& authority, std::span<ViewSubscriptions> peers,
    std::span<const ViewInterestMessage> input, std::span<ViewSnapshot> snapshots,
    std::span<ViewInterestMessage> replies, uint64_t now_ms);

// Receipt is reported only by the complete RNWT receiver acknowledgment. The
// client may apply only afterward, at the same sequence. Close frees one pin.
// During receipt, the transport copies actual sender progress_ms into the row;
// duplicate requests must not extend it. Receipt starts a separate install lease.
// Exact repeat applied/close is harmless; unknown identity never affects others.
bool receive_view_subscriptions(ViewAuthority& authority, std::span<ViewSubscriptions> peers,
    std::span<const ViewTransferKey> keys, uint64_t now_ms);
bool control_view_subscriptions(ViewAuthority& authority, std::span<ViewSubscriptions> peers,
    std::span<const ViewInterestMessage> input, std::span<ViewInterestMessage> replies, uint64_t now_ms);

enum class ViewSpatialUpdateStatus : uint8_t { ready,
    current,
    resync,
    busy,
    unavailable };
// Read-only selection for <=16 exact installed Area keys, one per peer. Requires
// an uninterrupted retained chain to the current root change cut. Copies only
// the next cut; no pin, phase, accepted key or authoring grant advances here.
// Only ready replaces the corresponding output. Invalid batch shapes preserve
// all outputs/statuses. Transport must negotiate support before using this path.
bool select_view_area_updates(const ViewAuthority& authority, std::span<const ViewSubscriptions> peers,
    std::span<const ViewTransferKey> installed, std::span<ViewSnapshot> output,
    std::span<ViewSpatialUpdateStatus> statuses, uint64_t now_ms);
// Spatial-only adapter over the common selector; a tile result requests resync.
bool select_view_spatial_updates(const ViewAuthority& authority, std::span<const ViewSubscriptions> peers,
    std::span<const ViewTransferKey> installed, std::span<AreaSpatialDelta> output,
    std::span<ViewSpatialUpdateStatus> statuses, uint64_t now_ms);

// Host-only: call after negotiated support and successful sender preparation in
// the same owner-thread interval. Exact next-cut keys only; <=16 peer rows. Ready
// starts receipt/lease without advancing the installed Area key. Shape failure
// preserves all peers/statuses; other failures are per-row and preserve that peer.
bool begin_view_area_updates(const ViewAuthority& authority, std::span<ViewSubscriptions> peers,
    std::span<const ViewTransferKey> installed, std::span<const ViewTransferKey> pending,
    std::span<ViewSpatialUpdateStatus> statuses, uint64_t now_ms);

// One peer's <=32 independent interests form this batch. Empty output slots are
// marked none. Native/service changes or a 120-second no-progress lease emit
// resync and unpin. Host-enabled spatial interests survive sequence changes only
// while their complete retained chain is available; other changes need snapshots.
// Caller closes any matching active sender before transmitting resync replies.
bool reconcile_view_subscriptions(ViewAuthority& authority, ViewSubscriptions& peer,
    std::span<ViewInterestMessage> replies, uint64_t now_ms);
void release_view_subscriptions(ViewAuthority& authority, std::span<ViewSubscriptions> peers);

} // namespace nw::server
