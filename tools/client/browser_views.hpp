#pragma once

#include "browser_session.hpp"

#include <nw/server/rule_catalogue_cache.hpp>
#include <nw/server/view_interest.hpp>

#include <array>
#include <deque>

namespace nw::toolset {

struct ObjectDetailsSnapshot;
struct ObjectListPresentation;
struct ObjectVariablePagePresentation;

enum class BrowserViewPhase : uint8_t { empty,
    opening,
    receiving,
    ready,
    applying,
    live,
    closing,
    invalid };

struct BrowserView {
    BrowserViewPhase phase = BrowserViewPhase::empty;
    server::ViewKind kind = server::ViewKind::area;
    uint32_t resource = 0;
    uint64_t request = 0, progress_ms = 0;
    bool toolset = false, cancelled = false;
    uint64_t parent = 0; // Live Area/Module/standalone request; never a client object.
    ObjectHandle requested_scope{};
    std::vector<ObjectInspectionSelection> selections;
    std::vector<ObjectListSelection> list_selections;
    std::vector<server::WorkspaceInventorySelection> inventory_selections;
    std::vector<ObjectHandle> icon_items;
    uint8_t icon_variant = 0;
    std::vector<ScalarVariableSelection> variable_selections;
    uint64_t manifest_request = 0;  // Raw or named selection's second parent.
    uint64_t inventory_request = 0; // Earlier installed grid/Store page request; client-local.
    uint64_t rules_request = 0;     // Selected records' installed rule manifest parent.
    std::vector<NamedInspectionSelection> information_selections;
    std::vector<server::InformationRecordSelection> record_selections;
    server::PropsetCaptureRequest propset_selection;
    std::vector<server::RuleCatalogueRequest> catalogue_selections;
    LanguageID language = LanguageID::english;      // Module only; identity arrives on acceptance.
    ObjectType expected_type = ObjectType::invalid; // Catalog standalone type, before handle acceptance.
    server::ViewInterestMessage accepted;
    server::ViewReceiveState receiver;
    server::ViewSnapshot snapshot;
    bool resync_requested = false; // Explicit server resync only; rejection/closure never retry.
};

// Area-only staging. The installed row remains live while its receiver stages
// a newer cut here; ready means the final receipt was emitted, not installed.
struct BrowserAreaUpdate {
    server::ViewTransferKey key;
    BrowserViewPhase phase = BrowserViewPhase::empty;
    uint64_t progress_ms = 0;
    server::ViewSnapshot snapshot;
};

// One Area, inspection batch, list batch, Module, Variables, inventory
// page batch, selected Item icon batch and information records, each with one replacement;
// one information manifest/propset batch and one rule manifest/page batch
// (close before reopening). Owner-thread
// staging only; scenes/presentation remain caller-owned. Twelve shared rows
// retain standalone roots and grid/Store ancestors, bounded by the server's
// 32-interest limit. Standalone roots persist until explicitly closed.
// Borrow in ready/applying/live and
// only until the next mutation. No native objects or filesystem access.
struct BrowserViews {
    uint64_t world = 0, generation = 0;
    uint64_t discovery_request = 0, discovery_ms = 0;
    uint64_t last_request = 0, last_subscription = 0;
    uint32_t capabilities = 0;
    uint32_t interest_revision = 0;         // Discovered support, independent of read grants.
    uint32_t requested_transfer_window = 0; // Opt-in RNWT streaming window requested on discovery.
    uint32_t transfer_window = 0;           // Negotiated RNWT streaming window (0 = pull-only).
    bool discovered = false;
    std::array<BrowserView, 32> rows; // Area [0,2), inspection [2,4), lists [4,6), module [6,8), variables [8,10), records [10,12), manifest 12, baseline 13, inventory [14,16), icons [16,18), rule manifest 18, rule pages 19, roots/grid/list overflow [20,32).
    std::array<BrowserAreaUpdate, 2> area_updates;
    server::RuleCatalogueCache rule_catalogues;
    std::deque<std::string> outgoing; // <=32 small controls; never bulk data.
    std::string diagnostic;
};

// Explicit singleton transitions: one connection and one pinned Area tab.
// Only ready sessions may opt in. Discovery never opens a document. Selection
// rejects unsupported area type/format pairs and a second pending replacement.
// Spatial opt-in requires advertised RNVI support and a consumer that installs
// pending Area updates; discovery alone never opts a direct caller in.
bool enable_browser_views(BrowserSession& session, BrowserViews& views,
    uint64_t now_ms, std::string& error);
// Explicit renewal after server policy/generation changes. Existing views keep
// their lifecycle; new opens wait for the refreshed capability/grant reply.
bool refresh_browser_views(BrowserSession& session, BrowserViews& views,
    uint64_t now_ms, std::string& error);
bool open_browser_area(BrowserSession& session, BrowserViews& views,
    uint32_t resource, bool toolset, uint64_t now_ms, uint64_t& request, std::string& error,
    bool spatial_updates = false, bool tile_updates = false, bool membership_updates = false);
// One connection's explicit open gesture over the existing batch codec/transfer.
// Multiple roots remain installed; no implicit replacement or authored-file IO.
// Reject unavailable catalog types/formats/capacity without changing output/state.
bool open_browser_object(BrowserSession& session, BrowserViews& views,
    uint32_t resource, uint64_t now_ms, uint64_t& request, std::string& error);
// Complete identity in ready/applying/live only; cold borrow until next mutation.
const server::ObjectViewSnapshot* browser_object(const BrowserViews& views, uint64_t request);
// One host Module, independent of area selection. Explicit language; the server
// supplies its full handle on acceptance. Discovery never requests it implicitly.
bool open_browser_module(BrowserSession& session, BrowserViews& views, LanguageID language,
    uint64_t now_ms, uint64_t& request, std::string& error);
// One active inspector, 1..16 ordered unique selections per request. Requires a
// live parent area and no pending transfer. No native lookup or implicit opening.
bool open_browser_inspections(BrowserSession& session, BrowserViews& views,
    uint64_t area_request, std::span<const ObjectInspectionSelection> selections,
    uint64_t now_ms, uint64_t& request, std::string& error);

// One active collection batch, 1..16 ordered unique page selections. Sends the
// live parent's exact sequence; no implicit item grants or local native lookup.
// Parent may also be an installed grid/Store page containing every selected Item;
// the resulting value lists depend on that exact page as well as its Area.
bool open_browser_lists(BrowserSession& session, BrowserViews& views,
    uint64_t area_request, std::span<const ObjectListSelection> selections,
    uint64_t now_ms, uint64_t& request, std::string& error);

// Selected native grid pages only; no Item summaries or local object lookup.
// Requires a live Area/standalone root or installed grid/Store parent and the advertised inventory
// capability. A page parent must contain every selected Item owner. Its ancestry
// remains live during child installation; unrelated old pages are replaced.
bool open_browser_inventory_pages(BrowserSession& session, BrowserViews& views,
    uint64_t area_request, std::span<const server::WorkspaceInventorySelection> selections,
    uint64_t now_ms, uint64_t& request, std::string& error);

// One selected batch of 1..128 Item handles from a live installed page.
// A standalone Item root can request its own icon without a page.
// The variant is materialized by the consumer; no local Item lookup.
bool open_browser_item_icons(BrowserSession& session, BrowserViews& views,
    uint64_t inventory_request, uint8_t variant, std::span<const ObjectHandle> items,
    uint64_t now_ms, uint64_t& request, std::string& error);

// One selected Variables batch, 1..16 unique pages. Parent is a live Module,
// Area/standalone root or installed page containing every selected Item. Send the
// root scope and exact sequence; retain page dependency for nested selections.
// No local lookup, implicit opening or access to object-variable targets.
bool open_browser_variables(BrowserSession& session, BrowserViews& views,
    uint64_t parent_request, std::span<const ScalarVariableSelection> selections,
    uint64_t now_ms, uint64_t& request, std::string& error);

// Explicit connection singleton; metadata only, no implicit object opening.
bool open_browser_information(BrowserSession& session, BrowserViews& views,
    uint64_t now_ms, uint64_t& request, std::string& error);
// Cold singleton borrow of installed/live metadata, until the next view mutation.
// Unknown/non-live requests return nullptr. No native lookup or local profile.
const server::PropsetManifest* browser_information(const BrowserViews& views, uint64_t request);

// Explicit connection singleton; discovery alone acquires no catalogue records.
bool open_browser_rule_catalogues(BrowserSession& session, BrowserViews& views,
    uint64_t now_ms, uint64_t& request, std::string& error);
// <=16 unique ordered canonical pages; exact world/generation and a live
// installed manifest required. No object scope, implicit retry or local rules.
bool open_browser_rule_catalogue_pages(BrowserSession& session, BrowserViews& views,
    uint64_t manifest_request, std::span<const server::RuleCatalogueRequest> selections,
    uint64_t now_ms, uint64_t& request, std::string& error);
// Cold borrow until next controller mutation. Returns nullptr unless the exact
// manifest is live. Use read_cached_rule_catalogue_pages for owned batch reads.
// Pages publish only during install_browser_views and survive page close;
// manifest close/resync or connection reset releases all acquired records.
const server::RuleCatalogueCache* browser_rule_catalogues(const BrowserViews& views, uint64_t manifest_request);
// <=16 owner/view/audience/page selections, expanded through the installed
// manifest into <=128 exact pages. Both the root and manifest must be live.
// Optional catalogue generation requests an exact rules version; zero accepts
// the server's current version. Every received baseline retains its capture stamp.
bool open_browser_propsets(BrowserSession& session, BrowserViews& views,
    uint64_t parent_request, uint64_t manifest_request, std::span<const server::PropsetViewSelection> selections,
    uint64_t now_ms, uint64_t& request, std::string& error, uint64_t catalogue_generation = 0);
// One complete selected batch, owned primitive values. Ready/applying/live only,
// correlated to both live parents; failure preserves output. No applied ack or
// rule interpretation. Call at publication, not every frame.
bool build_browser_propset_values(const BrowserViews& views, uint64_t request,
    server::PropsetBaseline& output, std::string& error);

// Existing transfer/control capacity only; opening still validates admission.
bool browser_views_waiting(const BrowserViews& views, server::ViewKind kind);
bool browser_records_waiting(const BrowserViews& views);

// Resolve 1..128 Items from one live installed grid/Store page through its
// complete retained ancestry to their placed owners. Exact output capacity;
// invalid membership/context/ancestry preserves the whole output. No native
// lookup, network request or authority grant. Callers still fence Area selection.
bool build_browser_inventory_owners(const BrowserViews& views, uint64_t page_request,
    std::span<const ObjectHandle> items, std::span<ObjectHandle> owners, std::string& error);

// 1..16 ordered owner/view/audience/argument selections. Requires live information
// and rules manifests plus a root or grid/Store page parent. Page demand
// is limited to its Items. Exact generations come from the installed parents.
// One current batch and one replacement; invalid demand preserves all state.
bool open_browser_records(BrowserSession& session, BrowserViews& views,
    uint64_t parent_request, uint64_t manifest_request, uint64_t rules_request,
    std::span<const server::InformationRecordSelection> selections,
    uint64_t now_ms, uint64_t& request, std::string& error);
// One complete owned batch at publication, never per frame. Ready/applying/live
// only; revalidates all parents and exact demand. Failure preserves output.
// No applied acknowledgement, native lookup, profile execution or rule join.
bool build_browser_record_values(const BrowserViews& views, uint64_t request,
    server::InformationRecordsView& output, std::string& error);

// Named presentation shares inspection slots. Both parents must be live; host
// permissions remain separate from advertised audiences. No local rules/native
// lookup. Complete owned batches only; failure preserves output. Build raw and
// presentation outputs at the same sequence, then install together if both are
// used by one consumer. Receipt is never an installation acknowledgement.
bool open_browser_presentations(BrowserSession& session, BrowserViews& views,
    uint64_t parent_request, uint64_t manifest_request, std::span<const NamedInspectionSelection> selections,
    uint64_t now_ms, uint64_t& request, std::string& error);
// Same named information path, scoped to one live selected inventory page.
// Every Item must occur in that page; closing it releases the presentation.
bool open_browser_inventory_presentations(BrowserSession& session, BrowserViews& views,
    uint64_t inventory_request, uint64_t manifest_request, std::span<const NamedInspectionSelection> selections,
    uint64_t now_ms, uint64_t& request, std::string& error);
bool build_browser_presentations(const BrowserViews& views, uint64_t request,
    std::vector<NamedInspection>& output, std::string& error);

// <=16 unique request IDs, atomic validation. Install <=1 per kind per batch.
// Installation asserts the new scene/presentation is installed and any previous
// same-kind/dependent presentation released. Standalone roots do not replace
// each other. Closing a parent closes its dependent views.
// Selected grid/Store ancestors are retained automatically until explicitly
// closed or replaced by an unrelated source. Request IDs strictly decrease up
// the ancestry; cleanup covers every descendant regardless of row allocation order.
// Receipt alone never sends applied. Close-before-acceptance waits for identity
// then closes it; invalid rows are released locally. No hidden retries.
// Optional retention keeps one other live information-record batch for a
// simultaneous consumer. It must have current parents/values; other view kinds
// and all default calls keep the existing replacement behavior.
bool install_browser_views(BrowserViews& views, std::span<const uint64_t> requests,
    uint64_t now_ms, std::string& error, std::span<const uint64_t> retained_records = {});
// After scene installation, publish the pending CPU delta and queue applied.
// 0..1 requests: the shell has one installed Area (plus a replacement slot).
// Failure preserves installed snapshots/controls; success closes obsolete children.
bool install_browser_area_updates(BrowserViews& views, std::span<const uint64_t> requests,
    uint64_t now_ms, std::string& error);
bool close_browser_views(BrowserViews& views, std::span<const uint64_t> requests,
    uint64_t now_ms, std::string& error);
// One inspection request contains a batch; output exactly matches its selections.
// Ready/applying/live only. Reuses the existing read-only Details presentation;
// invalid requests/capacity preserve output. Does not acknowledge installation.
bool build_browser_inspection_details(const BrowserViews& views, uint64_t request,
    std::span<ObjectDetailsSnapshot> output, std::string& error);

// Complete pages only, with exact area/selection/context and live parent checks.
// Output matches the requested page batch and owns existing list rows. No applied
// acknowledgment, native lookup, script callbacks or page merging.
bool build_browser_list_presentations(const BrowserViews& views, uint64_t request,
    std::span<ObjectListPresentation> output, std::string& error);
// Complete selected pages, copied into caller-owned rows after exact Area,
// sequence and selection checks. Does not acknowledge installation.
bool build_browser_inventory_pages(const BrowserViews& views, uint64_t request,
    std::vector<server::WorkspaceInventoryPage>& output, std::string& error);
// Complete ordered layers only, with exact page, Area and variant correlation.
// Copies into caller-owned rows; no installation acknowledgement or image work.
bool build_browser_item_icons(const BrowserViews& views, uint64_t request,
    server::WorkspaceItemIcons& output, std::string& error);
// Same complete/correlated/live-parent contract for typed Variables pages, using
// the existing read-only adapter. Does not send an installation acknowledgement.
bool build_browser_variable_presentations(const BrowserViews& views, uint64_t request,
    std::span<ObjectVariablePagePresentation> output, std::string& error);

// <=64 ordered messages, each <=64 KiB. Decode common RNVI/RNWT or the catalog
// extension. False requires connection closure and state reset; a batch may
// have made progress before failure. Stale/duplicate replies do not renew leases.
bool receive_browser_view_messages(BrowserViews& views, std::span<const std::string_view> input,
    uint64_t now_ms, std::string& error);
// <=4 owned messages; empty rows mean no output. Send every nonempty row once,
// in order, or close/reset. Receipt precedes ready and therefore applied. The
// install/open/close lease is 120 seconds; stalled peers fail explicitly.
bool next_browser_view_messages(BrowserViews& views, std::span<std::string> output,
    uint64_t now_ms, std::string& error);

} // namespace nw::toolset
