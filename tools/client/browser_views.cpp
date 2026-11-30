#include "browser_views.hpp"
#include "../ui/object_list_presentation.hpp"
#include "../ui/smalls_object_properties.hpp"
#include "object_edits.hpp"

#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/assets.hpp>
#include <nw/server/protocol.hpp>
#include <nw/server/view_subscriptions.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <stdexcept>

namespace nw::toolset {
namespace {
using namespace server;
static_assert(std::is_nothrow_move_assignable_v<BrowserView>);
static_assert(std::tuple_size_v<decltype(BrowserViews::rows)> == view_interest_limit);
void require(bool value, const std::string& error)
{
    require_with_context(value, error);
}
bool expired(uint64_t progress, uint64_t now) { return now < progress || now - progress >= view_transfer_lease_ms; }
bool pending(BrowserViewPhase phase)
{
    return phase == BrowserViewPhase::opening || phase == BrowserViewPhase::receiving
        || phase == BrowserViewPhase::ready || phase == BrowserViewPhase::applying;
}
auto find(BrowserViews& views, uint64_t request)
{
    return std::ranges::find(views.rows, request, &BrowserView::request);
}
auto slots(auto& views, ViewKind kind)
{
    const auto rows = std::span{views.rows};
    if (kind == ViewKind::propset_manifest) { return rows.subspan(12, 1); }
    if (kind == ViewKind::propset_baseline) { return rows.subspan(13, 1); }
    if (kind == ViewKind::rule_catalogue_manifest) { return rows.subspan(18, 1); }
    if (kind == ViewKind::rule_catalogue_pages) { return rows.subspan(19, 1); }
    if (kind == ViewKind::inventory_pages) { return rows.subspan(14, 2); }
    if (kind == ViewKind::item_icons) { return rows.subspan(16, 2); }
    if (kind == ViewKind::information_records) { return rows.subspan(10, 2); }
    if (kind == ViewKind::area) { return rows.subspan(0, 2); }
    if (kind == ViewKind::inspections) { return rows.subspan(2, 2); }
    if (kind == ViewKind::lists) { return rows.subspan(4, 2); }
    if (kind == ViewKind::module) { return rows.subspan(6, 2); }
    if (kind == ViewKind::variables) { return rows.subspan(8, 2); }
    if (kind == ViewKind::object) { return rows.subspan(20); }
    return rows.first(0);
}

bool root_kind(ViewKind kind) { return kind == ViewKind::area || kind == ViewKind::module || kind == ViewKind::object; }

bool inventory_kind(ViewKind kind) { return kind == ViewKind::inventory_pages || kind == ViewKind::lists; }

size_t vacant_slot(const BrowserViews& views, ViewKind kind)
{
    const auto partition = slots(views, kind);
    const auto free = std::ranges::find(partition, BrowserViewPhase::empty, &BrowserView::phase);
    if (free != partition.end()) { return static_cast<size_t>(&*free - views.rows.data()); }
    if (inventory_kind(kind)) {
        for (size_t i = 20; i < views.rows.size(); ++i) {
            if (views.rows[i].phase == BrowserViewPhase::empty) { return i; }
        }
    }
    return views.rows.size();
}

bool has_parent(ViewKind kind)
{
    return kind == ViewKind::inspections || kind == ViewKind::lists || kind == ViewKind::variables
        || kind == ViewKind::inventory_pages || kind == ViewKind::item_icons || kind == ViewKind::propset_baseline
        || kind == ViewKind::rule_catalogue_pages || kind == ViewKind::information_records;
}
bool depends_on(const BrowserView& row, uint64_t request)
{
    return has_parent(row.kind) && (row.parent == request || row.manifest_request == request || row.inventory_request == request || row.rules_request == request);
}
bool matches_lists(const BrowserView& row, const ListViewSnapshot* snapshot);
bool matches_inventory(const BrowserView& row, const InventoryPageSnapshot* snapshot);

bool inventory_snapshot(const BrowserView& row)
{
    return row.kind == ViewKind::inventory_pages
        ? matches_inventory(row, std::get_if<InventoryPageSnapshot>(&row.snapshot))
        : row.kind == ViewKind::lists && matches_lists(row, std::get_if<ListViewSnapshot>(&row.snapshot));
}

ObjectHandle inventory_owner(const BrowserView& row, ObjectHandle item)
{
    if (item.type != ObjectType::item) { return ObjectHandle{}; }
    ObjectHandle owner{};
    if (const auto* snapshot = std::get_if<InventoryPageSnapshot>(&row.snapshot)) {
        for (const auto& page : snapshot->pages) {
            if (std::ranges::find(page.items, item, &WorkspaceInventoryCell::item) != page.items.end()
                || std::ranges::find(page.equipment, item) != page.equipment.end()) {
                if (owner != ObjectHandle{} && owner != page.selection.owner) { return ObjectHandle{}; }
                owner = page.selection.owner;
            }
        }
    } else if (const auto* lists = std::get_if<ListViewSnapshot>(&row.snapshot)) {
        for (const auto& page : lists->pages) {
            if (page.selection.surface == ObjectListSurface::store_inventory
                && std::ranges::find(page.rows, item, &ObjectListRow::member) != page.rows.end()) {
                if (owner != ObjectHandle{} && owner != page.selection.owner) { return ObjectHandle{}; }
                owner = page.selection.owner;
            }
        }
    }
    return owner;
}
bool inventory_member(const BrowserView& row, ObjectHandle item) { return inventory_owner(row, item) != ObjectHandle{}; }
bool live_parent(const BrowserViews& views, const BrowserView& row, const ViewContext& context)
{
    if (row.kind == ViewKind::rule_catalogue_pages) {
        const auto* cache = browser_rule_catalogues(views, row.manifest_request);
        return cache && cache->manifest().context.world == context.world
            && cache->manifest().context.sequence <= context.sequence
            && cache->manifest().context.subscription == row.accepted.manifest_subscription
            && cache->manifest().generation == row.accepted.catalogue_generation;
    }
    const auto parent = std::ranges::find(views.rows, row.parent, &BrowserView::request);
    const bool live = row.parent && parent != views.rows.end()
        && root_kind(parent->kind)
        && parent->phase == BrowserViewPhase::live && !parent->cancelled
        && view_scope(parent->accepted) == row.requested_scope
        && parent->accepted.key.context.world == context.world
        && parent->accepted.key.context.sequence == context.sequence;
    if (!live) { return false; }
    if (row.inventory_request) {
        const auto page = std::ranges::find(views.rows, row.inventory_request, &BrowserView::request);
        if (page == views.rows.end() || !inventory_kind(page->kind) || page->phase != BrowserViewPhase::live || page->cancelled
            || page->request >= row.request || page->parent != row.parent
            || page->requested_scope != row.requested_scope
            || page->accepted.key.context.world != context.world || page->accepted.key.context.sequence != context.sequence
            || !live_parent(views, *page, context) || !inventory_snapshot(*page)) { return false; }
        if (!std::ranges::all_of(row.inventory_selections, [&](const auto& selected) {
                return inventory_member(*page, selected.owner);
            })
            || !std::ranges::all_of(row.information_selections, [&](const auto& selected) {
                   return inventory_member(*page, selected.object);
               })
            || !std::ranges::all_of(row.icon_items, [&](const auto item) {
                   return inventory_member(*page, item);
               })
            || !std::ranges::all_of(row.record_selections, [&](const auto& selected) {
                   return inventory_member(*page, selected.owner);
               })
            || !std::ranges::all_of(row.variable_selections, [&](const auto& selected) {
                   return inventory_member(*page, selected.owner);
               })
            || !std::ranges::all_of(row.list_selections, [&](const auto& selected) {
                   return inventory_member(*page, selected.owner);
               })) { return false; }
    }
    if (row.kind == ViewKind::information_records) {
        const auto* rules = browser_rule_catalogues(views, row.rules_request);
        if (!rules || rules->manifest().context.world != context.world
            || rules->manifest().generation != row.accepted.catalogue_generation) { return false; }
    }
    if (!row.manifest_request) { return true; }
    const auto* manifest = browser_information(views, row.manifest_request);
    const auto metadata = std::ranges::find(views.rows, row.manifest_request, &BrowserView::request);
    return manifest && metadata->accepted.key.context.subscription == row.accepted.manifest_subscription
        && manifest->world == context.world
        && manifest->generation == (row.kind == ViewKind::propset_baseline ? row.propset_selection.generation : row.accepted.propset_generation)
        && (row.kind != ViewKind::propset_baseline || row.propset_selection.source_sequence == context.sequence);
}

void require_inventory_parent(const BrowserViews& views, const BrowserView& page)
{
    ERRARE("[client/views] inventory source request {} kind {} root {} sequence {}", page.request,
        int(page.kind), page.parent, page.accepted.key.context.sequence);
    require(inventory_kind(page.kind) && page.phase == BrowserViewPhase::live && !page.cancelled
            && live_parent(views, page, page.accepted.key.context) && inventory_snapshot(page),
        "Selected Item source requires a complete installed grid or Store page at its live root sequence");
}
bool matches_information(const BrowserView& row, const InspectionViewSnapshot* snapshot)
{
    return snapshot && snapshot->context == row.accepted.key.context && snapshot->scope == row.requested_scope
        && snapshot->generation == row.accepted.propset_generation && snapshot->manifest_subscription == row.accepted.manifest_subscription
        && snapshot->views.empty() && std::ranges::equal(snapshot->information, row.information_selections, {}, &NamedInspection::selection);
}
const InformationRecordsView& validated_records(const BrowserViews& views, const BrowserView& row)
{
    ERRARE("[client/records] validate request {} schema {} rules {} selections {}", row.request,
        row.accepted.propset_generation, row.accepted.catalogue_generation, row.record_selections.size());
    require(live_parent(views, row, row.accepted.key.context), "Record parents are no longer live at their sequence/generations");
    const auto* manifest = browser_information(views, row.manifest_request);
    const auto* snapshot = std::get_if<InformationRecordsView>(&row.snapshot);
    require(manifest && snapshot && snapshot->context == row.accepted.key.context, "Record snapshot context differs from acceptance");
    auto open = row.accepted;
    open.op = ViewInterestOp::open;
    open.source_sequence = open.key.context.sequence;
    open.key.context.subscription = open.key.context.sequence = 0;
    open.records = row.record_selections;
    std::string error;
    require(validate_information_records(*manifest, open, *snapshot, error), error);
    return *snapshot;
}
bool matches_lists(const BrowserView& row, const ListViewSnapshot* snapshot)
{
    return snapshot && snapshot->context == row.accepted.key.context && snapshot->scope == row.requested_scope
        && std::ranges::equal(snapshot->pages, row.list_selections, {}, &ObjectListPage::selection);
}
bool matches_inventory(const BrowserView& row, const InventoryPageSnapshot* snapshot)
{
    return snapshot && snapshot->context == row.accepted.key.context && snapshot->scope == row.requested_scope
        && std::ranges::equal(snapshot->pages, row.inventory_selections, {}, &WorkspaceInventoryPage::selection);
}
bool matches_icons(const BrowserView& row, const ItemIconViewSnapshot* snapshot)
{
    return snapshot && snapshot->context == row.accepted.key.context && snapshot->scope == row.requested_scope
        && snapshot->icons.variant == row.icon_variant
        && std::ranges::equal(snapshot->icons.items, row.icon_items, {}, &WorkspaceItemIcon::item);
}
bool matches_variables(const BrowserView& row, const VariableViewSnapshot* snapshot)
{
    return snapshot && snapshot->context == row.accepted.key.context && snapshot->scope == row.requested_scope
        && std::ranges::equal(snapshot->pages, row.variable_selections, {}, &ScalarVariablePage::selection);
}
bool matches_object(const BrowserView& row, const ObjectViewSnapshot* snapshot)
{
    return snapshot && snapshot->context == row.accepted.key.context && snapshot->object == row.accepted.object
        && snapshot->object.type == row.expected_type && snapshot->document == row.resource;
}
void available(const BrowserSession& session, BrowserViews& views, ViewKind kind)
{
    require(session.sequence < INT64_MAX && views.outgoing.size() < views.rows.size(), "View control capacity or request limit reached");
    const size_t in_flight = static_cast<size_t>(std::ranges::count_if(views.rows, [](const auto& row) {
        return row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::receiving;
    }));
    const size_t limit = views.transfer_window > 0 ? view_transfer_concurrent_limit : size_t{1};
    require(in_flight < limit, "A view transfer is already pending");
    require(!std::ranges::any_of(views.rows, [&](const auto& row) { return row.kind == kind && pending(row.phase); }), "View replacement is already pending");
}
std::string encode(const BrowserMessage& message)
{
    std::string bytes;
    require(encode_browser_messages(std::span{&message, 1}, std::span{&bytes, 1}), "Invalid catalog view request");
    return bytes;
}
std::string encode(ViewInterestMessage message, ViewInterestOp op)
{
    message.op = op;
    std::string bytes, error;
    require(encode_view_interests(std::span{&message, 1}, std::span{&bytes, 1}, error), error);
    return bytes;
}
void release_staging(BrowserViews& views, BrowserView& row)
{
    const auto index = static_cast<size_t>(&row - views.rows.data());
    if (index < views.area_updates.size()) { views.area_updates[index] = {}; }
    ViewReceiveState released;
    std::swap(row.receiver, released);
    row.snapshot = {};
}
void current(const BrowserSession& session, const BrowserViews& views)
{
    require(session.phase == BrowserPhase::ready && session.dependencies.world == views.world
            && session.generation == views.generation,
        "View session is not ready or its catalog changed");
}
std::vector<size_t> selected(BrowserViews& views, std::span<const uint64_t> requests)
{
    require(requests.size() <= view_batch_limit, "Too many view transitions");
    std::vector<size_t> indices;
    for (auto request : requests) {
        const auto row = find(views, request);
        require(request && row != views.rows.end(), "Unknown view request");
        const auto index = static_cast<size_t>(row - views.rows.begin());
        require(std::ranges::find(indices, index) == indices.end(), "Repeated view request");
        indices.push_back(index);
    }
    return indices;
}
void dependents(const BrowserViews& views, std::vector<size_t>& indices)
{
    for (size_t parent = 0; parent < indices.size(); ++parent) {
        const auto request = views.rows[indices[parent]].request;
        for (size_t i = 0; i < views.rows.size(); ++i) {
            const auto& row = views.rows[i];
            if (row.phase != BrowserViewPhase::empty && depends_on(row, request)
                && std::ranges::find(indices, i) == indices.end()) { indices.push_back(i); }
        }
    }
}
void queue_closes(const BrowserViews& views, std::span<const size_t> indices, std::deque<std::string>& outgoing)
{
    for (auto index : indices) {
        const auto& row = views.rows[index];
        if (row.phase != BrowserViewPhase::opening && row.phase != BrowserViewPhase::closing && row.phase != BrowserViewPhase::invalid) {
            outgoing.push_back(encode(row.accepted, ViewInterestOp::close));
        }
    }
    require(outgoing.size() <= views.rows.size(), "View control queue is full");
}
void close_rows(BrowserViews& views, std::span<const size_t> indices, uint64_t now)
{
    for (auto index : indices) {
        auto& row = views.rows[index];
        if (row.kind == ViewKind::rule_catalogue_manifest) { reset_rule_catalogue_caches({&views.rule_catalogues, 1}); }
        release_staging(views, row);
        if (row.phase == BrowserViewPhase::invalid) {
            row = {};
        } else if (row.phase == BrowserViewPhase::opening) {
            row.cancelled = true;
        } else if (row.phase != BrowserViewPhase::closing) {
            row.phase = BrowserViewPhase::closing;
            row.progress_ms = now;
        }
    }
}
void invalidate(BrowserViews& views, BrowserView& row, uint64_t now, std::string diagnostic, bool resync = false)
{
    std::vector<size_t> closing;
    for (size_t i = 2; i < views.rows.size(); ++i) {
        if (depends_on(views.rows[i], row.request) && views.rows[i].phase != BrowserViewPhase::empty) { closing.push_back(i); }
    }
    dependents(views, closing);
    auto outgoing = views.outgoing;
    queue_closes(views, closing, outgoing);
    views.outgoing.swap(outgoing);
    close_rows(views, closing, now);
    if (row.kind == ViewKind::rule_catalogue_manifest) { reset_rule_catalogue_caches({&views.rule_catalogues, 1}); }
    release_staging(views, row);
    row.phase = BrowserViewPhase::invalid;
    row.resync_requested = resync;
    views.diagnostic = std::move(diagnostic);
}
void area_update_interest(BrowserViews& views, BrowserView& row, const ViewInterestMessage& reply, uint64_t now)
{
    const auto index = static_cast<size_t>(&row - views.rows.data());
    require(index < views.area_updates.size() && row.kind == ViewKind::area && row.accepted.spatial_updates
            && (reply.key.kind != ViewKind::area_tile_delta || row.accepted.tile_updates)
            && (reply.key.kind != ViewKind::area_membership_delta || row.accepted.membership_updates)
            && reply.toolset == row.toolset && reply.area == row.accepted.area
            && reply.key.context.subscription == row.accepted.key.context.subscription,
        "Area update interest identity/mode mismatch");
    auto& update = views.area_updates[index];
    if (row.phase == BrowserViewPhase::closing || row.phase == BrowserViewPhase::invalid) { return; }
    require((row.phase == BrowserViewPhase::live
                || (row.phase == BrowserViewPhase::applying && update.phase == BrowserViewPhase::applying))
            && !row.cancelled,
        "Area update requires an installed Area");
    const bool begin = reply.op == ViewInterestOp::accepted
        && (update.phase == BrowserViewPhase::empty || update.phase == BrowserViewPhase::live)
        && reply.key.context.sequence > row.accepted.key.context.sequence;
    require(begin || (update.phase != BrowserViewPhase::empty && reply.key == update.key),
        "Area update interest sequence mismatch");
    if (reply.op == ViewInterestOp::accepted) {
        if (!begin) { return; } // Duplicate, no renewed lease.
        std::string error;
        require(expect_view_receives({&reply.key, 1}, {&row.receiver, 1}, now, error), error);
        row.receiver.window_bytes = views.transfer_window;
        update = {reply.key, BrowserViewPhase::receiving, now, {}};
    } else if (reply.op == ViewInterestOp::applied) {
        require(update.phase == BrowserViewPhase::applying || update.phase == BrowserViewPhase::live,
            "Area update applied before installation");
        update.phase = BrowserViewPhase::live;
        update.snapshot = {};
        row.phase = BrowserViewPhase::live;
    } else if (reply.op == ViewInterestOp::resync || reply.op == ViewInterestOp::rejected || reply.op == ViewInterestOp::closed) {
        invalidate(views, row, now, "Area update requires reopening: " + std::to_string(static_cast<int>(reply.status)), reply.op == ViewInterestOp::resync);
    } else {
        require(false, "Area update applied before installation");
    }
}
void interest(BrowserViews& views, const ViewInterestMessage& reply, uint64_t now)
{
    ERRARE("[client/views] interest request {} kind {} subscription {} propset generation {} catalogue generation {} manifest {}", reply.request,
        uint32_t(reply.key.kind), reply.key.context.subscription, reply.propset_generation, reply.catalogue_generation, reply.manifest_subscription);
    if (reply.key.context.world != views.world) { return; }
    require(root_kind(reply.key.kind) || has_parent(reply.key.kind)
            || reply.key.kind == ViewKind::propset_manifest || reply.key.kind == ViewKind::rule_catalogue_manifest
            || reply.key.kind == ViewKind::area_spatial_delta || reply.key.kind == ViewKind::area_tile_delta || reply.key.kind == ViewKind::area_membership_delta,
        "Unexpected view kind");
    const auto found = find(views, reply.request);
    if (found == views.rows.end()) {
        require(reply.request <= views.last_request, "Unrequested view interest");
        return;
    }
    auto& row = *found;
    if (reply.key.kind == ViewKind::area_spatial_delta || reply.key.kind == ViewKind::area_tile_delta || reply.key.kind == ViewKind::area_membership_delta) {
        area_update_interest(views, row, reply, now);
        return;
    }
    if (row.kind == ViewKind::area && reply.op == ViewInterestOp::applied) {
        require(views.area_updates[static_cast<size_t>(found - views.rows.begin())].phase != BrowserViewPhase::applying,
            "Area update requires its delta acknowledgement");
    }
    require(reply.key.kind == row.kind && reply.toolset == row.toolset
            && reply.spatial_updates == row.accepted.spatial_updates && reply.tile_updates == row.accepted.tile_updates
            && reply.membership_updates == row.accepted.membership_updates,
        "View interest kind/mode mismatch");
    if (row.kind == ViewKind::object) {
        require(reply.object.type == row.expected_type, "Catalog object acceptance type mismatch");
    }
    if (has_parent(row.kind)) {
        require(view_scope(reply) == row.requested_scope, "Selected view interest scope mismatch");
    }
    if (row.kind == ViewKind::rule_catalogue_pages) {
        require(reply.catalogue_generation == row.accepted.catalogue_generation
                && reply.manifest_subscription == row.accepted.manifest_subscription,
            "Catalogue interest generation/manifest mismatch");
    } else if (row.manifest_request) {
        if ((row.kind == ViewKind::propset_baseline || row.kind == ViewKind::information_records)
            && row.phase == BrowserViewPhase::opening && row.accepted.catalogue_generation) {
            ERRARE("[client/information] requested catalogue generation {} received {}", row.accepted.catalogue_generation, reply.catalogue_generation);
            require(reply.catalogue_generation == row.accepted.catalogue_generation, "Information acceptance differs from requested catalogue generation");
        }
        require(reply.propset_generation == (row.kind == ViewKind::propset_baseline ? row.propset_selection.generation : row.accepted.propset_generation)
                && reply.manifest_subscription == row.accepted.manifest_subscription,
            "Propset interest generation/manifest mismatch");
    } else if (row.kind == ViewKind::inspections) {
        require(!reply.propset_generation && !reply.manifest_subscription, "Unexpected named metadata for fixed inspection");
    }
    if (row.kind == ViewKind::item_icons) {
        require(reply.icon_variant == row.icon_variant, "Selected icon variant mismatch");
    }
    if (row.phase == BrowserViewPhase::opening) {
        if (reply.op == ViewInterestOp::rejected) {
            row.accepted = reply;
            invalidate(views, row, now, "Server rejected view interest: " + std::to_string(static_cast<int>(reply.status)));
            if (row.cancelled) { row = {}; }
            return;
        }
        require(reply.op == ViewInterestOp::accepted && reply.key.context.subscription > views.last_subscription,
            "Invalid view acceptance or repeated subscription");
        std::string error;
        if (row.cancelled) {
            require(views.outgoing.size() < views.rows.size(), "View control queue is full");
            views.outgoing.push_back(encode(reply, ViewInterestOp::close));
            row.phase = BrowserViewPhase::closing;
        } else {
            if (has_parent(row.kind)) {
                require(live_parent(views, row, reply.key.context), "Selected view acceptance does not match the live parent sequence");
            }
            require(expect_view_receives(std::span{&reply.key, 1}, std::span{&row.receiver, 1}, now, error), error);
            row.receiver.window_bytes = views.transfer_window;
            row.phase = BrowserViewPhase::receiving;
        }
        row.accepted = reply;
        row.progress_ms = now;
        views.last_subscription = reply.key.context.subscription;
        return;
    }
    require(reply.key == row.accepted.key && reply.area == row.accepted.area && reply.module == row.accepted.module && reply.object == row.accepted.object
            && reply.propset_generation == row.accepted.propset_generation && reply.manifest_subscription == row.accepted.manifest_subscription
            && reply.catalogue_generation == row.accepted.catalogue_generation
            && reply.icon_variant == row.accepted.icon_variant,
        "View interest identity mismatch");
    switch (reply.op) {
    case ViewInterestOp::accepted: // Exact duplicate, no renewed lease.
        break;
    case ViewInterestOp::applied:
        require(row.phase == BrowserViewPhase::applying || row.phase == BrowserViewPhase::live || row.phase == BrowserViewPhase::closing,
            "View applied before installation");
        if (row.phase == BrowserViewPhase::applying) { row.phase = BrowserViewPhase::live; }
        break;
    case ViewInterestOp::closed:
        if (row.phase == BrowserViewPhase::closing) {
            row = {};
        } else {
            invalidate(views, row, now, "Server closed the view");
        }
        break;
    case ViewInterestOp::resync:
    case ViewInterestOp::rejected:
        if (row.phase == BrowserViewPhase::closing) {
            row = {};
        } else {
            invalidate(views, row, now, "View requires reopening: " + std::to_string(static_cast<int>(reply.status)), reply.op == ViewInterestOp::resync);
        }
        break;
    default:
        throw std::runtime_error("Unexpected view interest direction");
    }
}
void part(BrowserViews& views, const ViewTransferMessage& reply, uint64_t now)
{
    ERRARE("[client/views] transfer kind {} world {} subscription {} sequence {}", uint32_t(reply.key.kind),
        reply.key.context.world, reply.key.context.subscription, reply.key.context.sequence);
    if (reply.key.context.world != views.world) { return; }
    require(root_kind(reply.key.kind) || has_parent(reply.key.kind)
            || reply.key.kind == ViewKind::propset_manifest || reply.key.kind == ViewKind::rule_catalogue_manifest
            || reply.key.kind == ViewKind::area_spatial_delta || reply.key.kind == ViewKind::area_tile_delta || reply.key.kind == ViewKind::area_membership_delta,
        "Unexpected view transfer kind");
    const auto found = std::ranges::find_if(views.rows, [&](const auto& row) {
        return row.accepted.op == ViewInterestOp::accepted
            && row.accepted.key.context.subscription == reply.key.context.subscription;
    });
    if (found == views.rows.end()) {
        require(reply.key.context.subscription <= views.last_subscription, "Unrequested view transfer");
        return;
    }
    auto& row = *found;
    if (reply.key.kind == ViewKind::area_spatial_delta || reply.key.kind == ViewKind::area_tile_delta || reply.key.kind == ViewKind::area_membership_delta) {
        const auto index = static_cast<size_t>(found - views.rows.begin());
        require(index < views.area_updates.size() && row.accepted.spatial_updates
                && (reply.key.kind != ViewKind::area_tile_delta || row.accepted.tile_updates)
                && (reply.key.kind != ViewKind::area_membership_delta || row.accepted.membership_updates),
            "Unrequested Area update transfer");
        if (row.phase == BrowserViewPhase::closing || row.phase == BrowserViewPhase::invalid) { return; }
        auto& update = views.area_updates[index];
        require((row.phase == BrowserViewPhase::live || row.phase == BrowserViewPhase::applying)
                && update.phase != BrowserViewPhase::empty
                && update.phase != BrowserViewPhase::invalid && reply.key == update.key,
            "Area update transfer identity mismatch");
        ViewTransferStatus status;
        require(receive_view_parts({&row.receiver, 1}, {&reply, 1}, {&update.snapshot, 1}, {&status, 1}, now),
            "Invalid Area update receiver capacity");
        require(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete, "Area update transfer failed");
        if (!std::holds_alternative<std::monostate>(update.snapshot)) {
            const auto* spatial = std::get_if<AreaSpatialDelta>(&update.snapshot);
            const auto* tiles = std::get_if<AreaTileDelta>(&update.snapshot);
            const auto* membership = std::get_if<AreaMembershipDelta>(&update.snapshot);
            const auto context = spatial ? spatial->context : tiles ? tiles->context
                : membership                                        ? membership->context
                                                                    : ViewContext{};
            const auto area = spatial ? spatial->area : tiles ? tiles->area
                : membership                                  ? membership->area
                                                              : ObjectHandle{};
            const auto baseline = spatial ? spatial->baseline : tiles ? tiles->baseline
                : membership                                          ? membership->baseline
                                                                      : 0;
            ERRARE("[client/views] Area update baseline {} installed {} area {}", baseline,
                row.accepted.key.context.sequence, row.accepted.area.to_ull());
            const bool installed = update.phase == BrowserViewPhase::applying || update.phase == BrowserViewPhase::live;
            if ((!spatial && !tiles && !membership) || context != update.key.context || area != row.accepted.area
                || (installed ? context != row.accepted.key.context : baseline != row.accepted.key.context.sequence)) {
                update.snapshot = {};
                update.phase = BrowserViewPhase::invalid;
                require(false, "Area update snapshot differs from installed baseline");
            }
        }
        return;
    }
    if (row.kind == ViewKind::area && row.phase == BrowserViewPhase::live) {
        require(views.area_updates[static_cast<size_t>(found - views.rows.begin())].phase == BrowserViewPhase::empty,
            "Full Area transfer while an update is pending");
    }
    require(row.accepted.key == reply.key, "View transfer identity mismatch");
    if (row.phase == BrowserViewPhase::closing || row.phase == BrowserViewPhase::invalid) { return; }
    ViewTransferStatus status;
    require(receive_view_parts(std::span{&row.receiver, 1}, std::span{&reply, 1}, std::span{&row.snapshot, 1}, std::span{&status, 1}, now),
        "Invalid receiver capacity");
    require(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete, "View transfer failed");
    if (row.receiver.phase == ViewTransferPhase::complete) {
        if (row.kind == ViewKind::object) {
            require(matches_object(row, std::get_if<ObjectViewSnapshot>(&row.snapshot)), "Object snapshot does not match accepted catalog identity");
        } else if (row.kind == ViewKind::area) {
            const auto* area = std::get_if<AreaViewSnapshot>(&row.snapshot);
            require(area && area->view.area == row.accepted.area, "Area snapshot does not match accepted identity");
            require(row.toolset || area->view.toolset.objects.empty(), "Unrequested toolset projection");
        } else if (row.kind == ViewKind::inspections) {
            const auto* inspection = std::get_if<InspectionViewSnapshot>(&row.snapshot);
            if (row.manifest_request) {
                require(live_parent(views, row, row.accepted.key.context) && matches_information(row, inspection), "Information snapshot does not match live parents/selections");
            } else {
                require(inspection && !inspection->generation && inspection->scope == row.requested_scope
                        && std::ranges::equal(inspection->views, row.selections, {}, &ObjectInspection::selection),
                    "Inspection snapshot does not match requested selections");
            }
        } else if (row.kind == ViewKind::module) {
            const auto* module = std::get_if<ModuleViewSnapshot>(&row.snapshot);
            require(module && module->view.selection.object == row.accepted.module
                    && module->view.selection.language == row.language,
                "Module snapshot does not match accepted identity/language");
        } else if (row.kind == ViewKind::rule_catalogue_manifest) {
            const auto* metadata = std::get_if<RuleCatalogueManifestView>(&row.snapshot);
            require(metadata && metadata->context == row.accepted.key.context
                    && metadata->generation == row.accepted.catalogue_generation,
                "Rule catalogue manifest does not match accepted generation");
        } else if (row.kind == ViewKind::rule_catalogue_pages) {
            const auto* cache = browser_rule_catalogues(views, row.manifest_request);
            const auto* pages = std::get_if<RuleCataloguePagesView>(&row.snapshot);
            require(cache && live_parent(views, row, row.accepted.key.context)
                    && pages && pages->context == row.accepted.key.context,
                "Rule catalogue pages require their live manifest and accepted context");
            std::string error;
            require(validate_rule_catalogue_pages(cache->manifest(), row.catalogue_selections, *pages, error), error);
        } else if (row.kind == ViewKind::propset_manifest) {
            const auto* metadata = std::get_if<PropsetManifestView>(&row.snapshot);
            require(metadata && metadata->context == row.accepted.key.context && metadata->manifest.world == views.world
                    && metadata->manifest.generation == row.accepted.propset_generation,
                "Information manifest does not match accepted generation");
        } else if (row.kind == ViewKind::propset_baseline) {
            require(live_parent(views, row, row.accepted.key.context), "Propset parents are no longer live");
            const auto* snapshot = std::get_if<PropsetBaselineView>(&row.snapshot);
            ERRARE("[client/information] baseline catalogue generation {} accepted {}", snapshot ? snapshot->baseline.catalogue_generation : 0, row.accepted.catalogue_generation);
            require(snapshot && snapshot->context == row.accepted.key.context
                    && snapshot->baseline.catalogue_generation == row.accepted.catalogue_generation,
                "Propset baseline context or catalogue generation mismatch");
            std::string error;
            require(validate_propset_baselines(*browser_information(views, row.manifest_request),
                        {&row.propset_selection, 1}, {&snapshot->baseline, 1}, error),
                error);
        } else if (row.kind == ViewKind::information_records) {
            (void)validated_records(views, row);
        } else if (row.kind == ViewKind::variables) {
            require(matches_variables(row, std::get_if<VariableViewSnapshot>(&row.snapshot)), "Variable snapshot does not match requested pages");
        } else if (row.kind == ViewKind::inventory_pages) {
            require(matches_inventory(row, std::get_if<InventoryPageSnapshot>(&row.snapshot)), "Inventory snapshot does not match requested pages");
        } else if (row.kind == ViewKind::item_icons) {
            require(live_parent(views, row, row.accepted.key.context)
                    && matches_icons(row, std::get_if<ItemIconViewSnapshot>(&row.snapshot)),
                "Selected icon snapshot does not match its live page, variant or Items");
        } else {
            require(matches_lists(row, std::get_if<ListViewSnapshot>(&row.snapshot)), "List snapshot does not match requested pages");
        }
    }
}
} // namespace

bool enable_browser_views(BrowserSession& session, BrowserViews& views, uint64_t now, std::string& error)
{
    error.clear();
    try {
        require(!views.world && session.phase == BrowserPhase::ready && session.dependencies.world && session.generation
                && session.sequence < INT64_MAX,
            "Cannot discover views before readiness, twice, or after request exhaustion");
        BrowserViews next;
        next.world = session.dependencies.world;
        next.generation = session.generation;
        next.discovery_request = session.sequence + 1;
        next.discovery_ms = now;
        next.requested_transfer_window = valid_view_transfer_window(views.requested_transfer_window)
            ? views.requested_transfer_window
            : 0;
        next.outgoing.push_back(encode({.kind = BrowserMessageKind::view_capabilities_request,
            .world = next.world,
            .generation = next.generation,
            .request = next.discovery_request,
            .transfer_window = next.requested_transfer_window}));
        views = std::move(next);
        ++session.sequence;
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool refresh_browser_views(BrowserSession& session, BrowserViews& views, uint64_t now, std::string& error)
{
    ERRARE("[client/views] refresh capabilities world {} prior request {}", views.world, views.discovery_request);
    try {
        current(session, views);
        require(views.discovered && session.sequence < INT64_MAX && views.outgoing.size() < views.rows.size(),
            "View discovery is pending or control/request capacity is exhausted");
        const auto id = session.sequence + 1;
        views.outgoing.push_back(encode({.kind = BrowserMessageKind::view_capabilities_request,
            .world = views.world,
            .generation = views.generation,
            .request = id,
            .transfer_window = views.requested_transfer_window}));
        views.discovery_request = id;
        views.discovery_ms = now;
        views.discovered = false;
        ++session.sequence;
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool open_browser_area(BrowserSession& session, BrowserViews& views, uint32_t resource,
    bool toolset, uint64_t now, uint64_t& request, std::string& error, bool spatial_updates, bool tile_updates, bool membership_updates)
{
    error.clear();
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & read_area_views) && (!toolset || (views.capabilities & read_toolset_views)), "Area projection capability unavailable");
        require(!membership_updates || (tile_updates && views.interest_revision >= view_interest_version),
            "Area membership updates are not supported by this server");
        require(!tile_updates || (spatial_updates && views.interest_revision >= view_interest_version),
            "Area tile updates are not supported by this server");
        require(!spatial_updates || views.interest_revision >= view_interest_version,
            "Area spatial updates are not supported by this server");
        require(resource && resource <= session.catalog.size() && session.catalog[resource - 1].id == resource
                && (session.catalog[resource - 1].type == ResourceType::caf && session.catalog[resource - 1].format == "json"),
            "Area projection requires a supported catalog Area");
        available(session, views, ViewKind::area);
        const auto available_rows = slots(views, ViewKind::area);
        auto row = std::ranges::find(available_rows, BrowserViewPhase::empty, &BrowserView::phase);
        require(row != available_rows.end(), "Area capacity reached");
        const auto id = session.sequence + 1;
        views.outgoing.push_back(encode({.kind = BrowserMessageKind::area_open, .world = views.world, .generation = views.generation, .request = id, .resource = resource, .toolset = toolset, .spatial_updates = spatial_updates, .tile_updates = tile_updates, .membership_updates = membership_updates}));
        *row = {.phase = BrowserViewPhase::opening, .resource = resource, .request = id, .progress_ms = now, .toolset = toolset};
        row->accepted.spatial_updates = spatial_updates;
        row->accepted.tile_updates = tile_updates;
        row->accepted.membership_updates = membership_updates;
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool open_browser_object(BrowserSession& session, BrowserViews& views, uint32_t resource,
    uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/views] open catalog object world={} generation={} resource={}", views.world, views.generation, resource);
    error.clear();
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & read_object_views), "Object projection capability unavailable");
        require(resource && resource <= session.catalog.size() && session.catalog[resource - 1].id == resource,
            "Unknown catalog object");
        const auto& source = session.catalog[resource - 1];
        const auto type = serial_id_to_obj_type(ResourceType::to_string(static_cast<ResourceType::type>(source.type)));
        require(type != ObjectType::invalid && type != ObjectType::player && source.format == "json",
            "Object projection requires a supported catalog blueprint");
        available(session, views, ViewKind::object);
        const auto index = vacant_slot(views, ViewKind::object);
        require(index != views.rows.size(), "Close another root or inventory page before opening an object");
        const auto id = session.sequence + 1;
        views.outgoing.push_back(encode({.kind = BrowserMessageKind::object_open, .world = views.world, .generation = views.generation, .request = id, .resource = resource}));
        views.rows[index] = {.phase = BrowserViewPhase::opening, .kind = ViewKind::object, .resource = resource, .request = id, .progress_ms = now, .expected_type = type};
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

const ObjectViewSnapshot* browser_object(const BrowserViews& views, uint64_t request)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    if (!request || row == views.rows.end() || row->kind != ViewKind::object || row->cancelled
        || (row->phase != BrowserViewPhase::ready && row->phase != BrowserViewPhase::applying && row->phase != BrowserViewPhase::live)) { return nullptr; }
    const auto* snapshot = std::get_if<ObjectViewSnapshot>(&row->snapshot);
    return matches_object(*row, snapshot) ? snapshot : nullptr;
}

bool open_browser_module(BrowserSession& session, BrowserViews& views, LanguageID language,
    uint64_t now, uint64_t& request, std::string& error)
{
    error.clear();
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & 32), "Module inspection capability unavailable");
        available(session, views, ViewKind::module);
        const auto available_rows = slots(views, ViewKind::module);
        const auto row = std::ranges::find(available_rows, BrowserViewPhase::empty, &BrowserView::phase);
        require(row != available_rows.end(), "Module inspection capacity reached");
        const auto id = session.sequence + 1;
        views.outgoing.push_back(encode({.kind = BrowserMessageKind::module_open,
            .world = views.world,
            .generation = views.generation,
            .request = id,
            .language = static_cast<uint32_t>(language)}));
        *row = {.phase = BrowserViewPhase::opening, .kind = ViewKind::module, .request = id, .progress_ms = now, .language = language};
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool open_browser_inspections(BrowserSession& session, BrowserViews& views,
    uint64_t area_request, std::span<const ObjectInspectionSelection> selections,
    uint64_t now, uint64_t& request, std::string& error)
{
    error.clear();
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & 8), "Inspection capability unavailable");
        available(session, views, ViewKind::inspections);
        const auto parent = find(views, area_request);
        require(area_request && parent != views.rows.end() && parent->kind == ViewKind::area
                && parent->phase == BrowserViewPhase::live,
            "Inspection requires a live area");
        require(!selections.empty() && selections.size() <= object_inspection_batch_limit, "Invalid inspection selection count");
        const auto available_rows = slots(views, ViewKind::inspections);
        const auto row = std::ranges::find(available_rows, BrowserViewPhase::empty, &BrowserView::phase);
        require(row != available_rows.end(), "Inspection capacity reached");
        const auto id = session.sequence + 1;
        ViewInterestMessage open{ViewInterestOp::open, {ViewKind::inspections, {views.world, 0, 0}}, id, parent->accepted.area};
        open.inspections.assign(selections.begin(), selections.end());
        auto bytes = encode(open, ViewInterestOp::open); // Common bounds, duplicates and tags.
        BrowserView next{.phase = BrowserViewPhase::opening, .kind = ViewKind::inspections, .request = id, .progress_ms = now, .parent = area_request, .requested_scope = open.area, .selections = std::move(open.inspections)};
        views.outgoing.push_back(std::move(bytes));
        *row = std::move(next);
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool open_browser_lists(BrowserSession& session, BrowserViews& views,
    uint64_t area_request, std::span<const ObjectListSelection> selections,
    uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/lists] open world {} parent {} selections {}", views.world, area_request, selections.size());
    error.clear();
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & 16), "List capability unavailable");
        available(session, views, ViewKind::lists);
        require(!selections.empty() && selections.size() <= object_list_batch_limit, "Invalid list selection count");
        auto parent = find(views, area_request);
        uint64_t inventory_request = 0;
        if (area_request && parent != views.rows.end() && inventory_kind(parent->kind)) {
            require_inventory_parent(views, *parent);
            require(std::ranges::all_of(selections, [&](const auto& selected) {
                return inventory_member(*parent, selected.owner);
            }),
                "Collection selection is outside the inventory page");
            inventory_request = area_request;
            area_request = parent->parent;
            parent = find(views, area_request);
        }
        require(area_request && parent != views.rows.end() && (parent->kind == ViewKind::area || parent->kind == ViewKind::object)
                && parent->phase == BrowserViewPhase::live,
            "Lists require a live Area or standalone root");
        const auto row = views.rows.begin() + vacant_slot(views, ViewKind::lists);
        require(row != views.rows.end(), "List capacity reached");
        const auto id = session.sequence + 1;
        ViewInterestMessage open{ViewInterestOp::open, {ViewKind::lists, {views.world, 0, 0}}, id, parent->accepted.area};
        open.object = parent->accepted.object;
        open.source_sequence = parent->accepted.key.context.sequence;
        open.lists.assign(selections.begin(), selections.end());
        auto bytes = encode(open, ViewInterestOp::open);
        BrowserView next{.phase = BrowserViewPhase::opening, .kind = ViewKind::lists, .request = id, .progress_ms = now, .parent = area_request, .requested_scope = view_scope(open), .list_selections = std::move(open.lists), .inventory_request = inventory_request};
        views.outgoing.push_back(std::move(bytes));
        *row = std::move(next);
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool open_browser_inventory_pages(BrowserSession& session, BrowserViews& views,
    uint64_t area_request, std::span<const WorkspaceInventorySelection> selections,
    uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/inventory] open world {} parent {} selections {}", views.world, area_request, selections.size());
    error.clear();
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & read_inventory_views), "Inventory page capability unavailable");
        available(session, views, ViewKind::inventory_pages);
        auto parent = find(views, area_request);
        uint64_t inventory_request = 0;
        if (area_request && parent != views.rows.end() && inventory_kind(parent->kind)) {
            require_inventory_parent(views, *parent);
            require(std::ranges::all_of(selections, [&](const auto& selected) {
                return inventory_member(*parent, selected.owner);
            }),
                "Inventory owner selection is outside the source page");
            inventory_request = area_request;
            area_request = parent->parent;
            parent = find(views, area_request);
        }
        require(area_request && parent != views.rows.end() && (parent->kind == ViewKind::area || parent->kind == ViewKind::object)
                && parent->phase == BrowserViewPhase::live,
            "Inventory pages require a live Area or standalone root");
        const auto row = views.rows.begin() + vacant_slot(views, ViewKind::inventory_pages);
        require(row != views.rows.end(), "Inventory page capacity reached");
        const auto id = session.sequence + 1;
        ViewInterestMessage open{ViewInterestOp::open, {ViewKind::inventory_pages, {views.world, 0, 0}}, id, parent->accepted.area};
        open.object = parent->accepted.object;
        open.source_sequence = parent->accepted.key.context.sequence;
        open.inventory_pages.assign(selections.begin(), selections.end());
        auto bytes = encode(open, ViewInterestOp::open);
        BrowserView next{.phase = BrowserViewPhase::opening, .kind = ViewKind::inventory_pages, .request = id, .progress_ms = now, .parent = area_request, .requested_scope = view_scope(open), .inventory_selections = std::move(open.inventory_pages), .inventory_request = inventory_request};
        views.outgoing.push_back(std::move(bytes));
        *row = std::move(next);
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool open_browser_item_icons(BrowserSession& session, BrowserViews& views,
    uint64_t inventory_request, uint8_t variant, std::span<const ObjectHandle> items,
    uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/icons] open page={} variant={} items={} world={}",
        inventory_request, uint32_t(variant), items.size(), views.world);
    error.clear();
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & read_item_icons), "Selected Item icon capability unavailable");
        const auto page = find(views, inventory_request);
        require(inventory_request && page != views.rows.end(), "Selected Item icon source page is unavailable");
        require(variant < ObjectItemIconState::variant_count && !items.empty() && items.size() <= object_list_page_limit,
            "Invalid selected Item icon variant or count");
        uint64_t root_request = inventory_request;
        if (page->kind == ViewKind::object) {
            require(page->phase == BrowserViewPhase::live && !page->cancelled && browser_object(views, root_request)
                    && items.size() == 1 && items.front().type == ObjectType::item && items.front() == page->accepted.object,
                "Standalone icon requires its installed Item identity");
            inventory_request = 0;
        } else {
            require_inventory_parent(views, *page);
            require(std::ranges::all_of(items, [&](const auto item) {
                return inventory_member(*page, item);
            }),
                "Selected Item icon is outside the page");
            root_request = page->parent;
        }
        available(session, views, ViewKind::item_icons);
        const auto available_rows = slots(views, ViewKind::item_icons);
        const auto row = std::ranges::find(available_rows, BrowserViewPhase::empty, &BrowserView::phase);
        require(row != available_rows.end(), "Selected Item icon capacity reached");
        const auto root = find(views, root_request);
        require(root != views.rows.end() && (root->kind == ViewKind::area || root->kind == ViewKind::object)
                && root->phase == BrowserViewPhase::live,
            "Selected Item icon root is unavailable");
        const auto id = session.sequence + 1;
        ViewInterestMessage open{ViewInterestOp::open, {ViewKind::item_icons, {views.world, 0, 0}}, id, root->accepted.area};
        open.object = root->accepted.object;
        open.source_sequence = root->accepted.key.context.sequence;
        open.icon_variant = variant;
        open.icon_items.assign(items.begin(), items.end());
        auto bytes = encode(open, ViewInterestOp::open);
        BrowserView next{.phase = BrowserViewPhase::opening, .kind = ViewKind::item_icons, .request = id, .progress_ms = now, .parent = root_request, .requested_scope = view_scope(open), .icon_items = std::move(open.icon_items), .icon_variant = variant, .inventory_request = inventory_request};
        views.outgoing.push_back(std::move(bytes));
        *row = std::move(next);
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool open_browser_variables(BrowserSession& session, BrowserViews& views,
    uint64_t parent_request, std::span<const ScalarVariableSelection> selections,
    uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/variables] open world {} parent {} selections {}", views.world, parent_request, selections.size());
    error.clear();
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & 64), "Variables capability unavailable");
        available(session, views, ViewKind::variables);
        require(!selections.empty() && selections.size() <= scalar_variable_batch_limit, "Invalid variable selection count");
        auto parent = find(views, parent_request);
        uint64_t inventory_request = 0;
        if (parent_request && parent != views.rows.end() && inventory_kind(parent->kind)) {
            require_inventory_parent(views, *parent);
            require(std::ranges::all_of(selections, [&](const auto& selected) {
                return inventory_member(*parent, selected.owner);
            }),
                "Variables selection is outside the inventory page");
            inventory_request = parent_request;
            parent_request = parent->parent;
            parent = find(views, parent_request);
        }
        require(parent_request && parent != views.rows.end()
                && root_kind(parent->kind)
                && parent->phase == BrowserViewPhase::live,
            "Variables require a live Module, Area or standalone root");
        const auto available_rows = slots(views, ViewKind::variables);
        const auto row = std::ranges::find(available_rows, BrowserViewPhase::empty, &BrowserView::phase);
        require(row != available_rows.end(), "Variables capacity reached");
        const auto id = session.sequence + 1;
        ViewInterestMessage open{ViewInterestOp::open, {ViewKind::variables, {views.world, 0, 0}}, id};
        open.area = parent->accepted.area;
        open.module = parent->accepted.module;
        open.object = parent->accepted.object;
        open.source_sequence = parent->accepted.key.context.sequence;
        open.variables.assign(selections.begin(), selections.end());
        auto bytes = encode(open, ViewInterestOp::open);
        BrowserView next{.phase = BrowserViewPhase::opening, .kind = ViewKind::variables, .request = id, .progress_ms = now, .parent = parent_request, .requested_scope = view_scope(open), .variable_selections = std::move(open.variables), .inventory_request = inventory_request};
        views.outgoing.push_back(std::move(bytes));
        *row = std::move(next);
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool open_browser_information(BrowserSession& session, BrowserViews& views, uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/information] open manifest world {}", views.world);
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & 256), "Information capability unavailable");
        available(session, views, ViewKind::propset_manifest);
        auto& row = slots(views, ViewKind::propset_manifest).front();
        require(row.phase == BrowserViewPhase::empty, "Close the previous information manifest before reopening");
        const auto id = session.sequence + 1;
        const ViewInterestMessage open{ViewInterestOp::open, {ViewKind::propset_manifest, {views.world, 0, 0}}, id};
        views.outgoing.push_back(encode(open, ViewInterestOp::open));
        row = {.phase = BrowserViewPhase::opening, .kind = ViewKind::propset_manifest, .request = id, .progress_ms = now};
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

const PropsetManifest* browser_information(const BrowserViews& views, uint64_t request)
{
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    if (!request || row == views.rows.end() || row->kind != ViewKind::propset_manifest || row->phase != BrowserViewPhase::live) { return nullptr; }
    const auto* snapshot = std::get_if<PropsetManifestView>(&row->snapshot);
    return snapshot && snapshot->context == row->accepted.key.context && snapshot->manifest.world == views.world
            && snapshot->manifest.generation == row->accepted.propset_generation
        ? &snapshot->manifest
        : nullptr;
}

bool open_browser_rule_catalogues(BrowserSession& session, BrowserViews& views, uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/rules] open catalogue manifest world {}", views.world);
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & read_rule_catalogues), "Rule catalogue capability unavailable");
        available(session, views, ViewKind::rule_catalogue_manifest);
        auto& row = slots(views, ViewKind::rule_catalogue_manifest).front();
        require(row.phase == BrowserViewPhase::empty, "Close the previous catalogue manifest before reopening");
        const auto id = session.sequence + 1;
        const ViewInterestMessage open{ViewInterestOp::open, {ViewKind::rule_catalogue_manifest, {views.world, 0, 0}}, id};
        views.outgoing.push_back(encode(open, ViewInterestOp::open));
        row = {.phase = BrowserViewPhase::opening, .kind = ViewKind::rule_catalogue_manifest, .request = id, .progress_ms = now};
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

const RuleCatalogueCache* browser_rule_catalogues(const BrowserViews& views, uint64_t manifest_request)
{
    const auto row = std::ranges::find(views.rows, manifest_request, &BrowserView::request);
    if (!manifest_request || row == views.rows.end() || row->kind != ViewKind::rule_catalogue_manifest
        || row->phase != BrowserViewPhase::live) { return nullptr; }
    const auto& manifest = views.rule_catalogues.manifest();
    return manifest.context == row->accepted.key.context && manifest.context.world == views.world
            && manifest.generation == row->accepted.catalogue_generation
        ? &views.rule_catalogues
        : nullptr;
}

bool open_browser_rule_catalogue_pages(BrowserSession& session, BrowserViews& views,
    uint64_t manifest_request, std::span<const RuleCatalogueRequest> selections,
    uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/rules] open pages world {} manifest {} selections {} limit {}", views.world, manifest_request, selections.size(), rule_catalogues_limit);
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & read_rule_catalogues), "Rule catalogue capability unavailable");
        available(session, views, ViewKind::rule_catalogue_pages);
        const auto* cache = browser_rule_catalogues(views, manifest_request);
        require(cache != nullptr, "Rule pages require a live installed catalogue manifest");
        auto& row = slots(views, ViewKind::rule_catalogue_pages).front();
        require(row.phase == BrowserViewPhase::empty, "Close the previous catalogue page batch before reopening");
        require(!selections.empty() && selections.size() <= rule_catalogues_limit, "Invalid catalogue page selection count");
        const auto& manifest = cache->manifest();
        for (size_t i = 0; i < selections.size(); ++i) {
            const auto& selected = selections[i];
            ERRARE("[client/rules] selection {} catalogue {} page {} total catalogues {}", i, selected.catalogue, selected.page, manifest.catalogues.size());
            require(selected.catalogue && selected.catalogue <= manifest.catalogues.size(), "Unknown rule catalogue ID");
            const auto& descriptor = manifest.catalogues[selected.catalogue - 1];
            const auto pages = std::max(1u, (descriptor.total + smalls::record_snapshot_page_limit - 1) / smalls::record_snapshot_page_limit);
            ERRARE("[client/rules] catalogue '{}' records {} pages {}", std::string_view{descriptor.name}, descriptor.total, pages);
            require(selected.page < pages, "Rule catalogue page exceeds declared bounds");
        }
        const auto id = session.sequence + 1;
        ViewInterestMessage open{ViewInterestOp::open, {ViewKind::rule_catalogue_pages, {views.world, 0, 0}}, id};
        open.catalogue_generation = manifest.generation;
        open.manifest_subscription = manifest.context.subscription;
        open.catalogue_pages.assign(selections.begin(), selections.end());
        BrowserView next{.phase = BrowserViewPhase::opening, .kind = ViewKind::rule_catalogue_pages, .request = id, .progress_ms = now, .manifest_request = manifest_request, .catalogue_selections = open.catalogue_pages};
        next.accepted.catalogue_generation = open.catalogue_generation;
        next.accepted.manifest_subscription = open.manifest_subscription;
        views.outgoing.push_back(encode(open, ViewInterestOp::open));
        row = std::move(next);
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool open_browser_propsets(BrowserSession& session, BrowserViews& views,
    uint64_t parent_request, uint64_t manifest_request, std::span<const PropsetViewSelection> selections,
    uint64_t now, uint64_t& request, std::string& error, uint64_t catalogue_generation)
{
    ERRARE("[client/information] open selected world {} parent {} manifest {} selections {}",
        views.world, parent_request, manifest_request, selections.size());
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & 256), "Information capability unavailable");
        available(session, views, ViewKind::propset_baseline);
        const auto parent = find(views, parent_request);
        require(parent_request && parent != views.rows.end()
                && root_kind(parent->kind) && parent->phase == BrowserViewPhase::live,
            "Propsets require a live Module, Area or standalone root");
        const auto* manifest = browser_information(views, manifest_request);
        require(manifest != nullptr, "Propsets require a live information manifest");
        const auto metadata = find(views, manifest_request);
        auto& row = slots(views, ViewKind::propset_baseline).front();
        require(row.phase == BrowserViewPhase::empty, "Close the previous propset batch before reopening");
        PropsetCaptureRequest selected;
        require(select_propset_views(*manifest, parent->accepted.key.context.sequence, selections, selected, error), error);
        const auto id = session.sequence + 1;
        ViewInterestMessage open{ViewInterestOp::open, {ViewKind::propset_baseline, {views.world, 0, 0}}, id};
        open.area = parent->accepted.area;
        open.module = parent->accepted.module;
        open.object = parent->accepted.object;
        open.source_sequence = selected.source_sequence;
        open.propset_generation = selected.generation;
        open.manifest_subscription = metadata->accepted.key.context.subscription;
        open.propset_fields = selected.fields;
        open.catalogue_generation = catalogue_generation;
        auto bytes = encode(open, ViewInterestOp::open);
        BrowserView next{.phase = BrowserViewPhase::opening, .kind = ViewKind::propset_baseline, .request = id, .progress_ms = now, .parent = parent_request, .requested_scope = view_scope(open), .manifest_request = manifest_request, .propset_selection = std::move(selected)};
        // Preserve expected wire identity even if the manifest closes before acceptance.
        next.accepted.manifest_subscription = open.manifest_subscription;
        next.accepted.catalogue_generation = catalogue_generation;
        views.outgoing.push_back(std::move(bytes));
        row = std::move(next);
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool browser_views_waiting(const BrowserViews& views, ViewKind kind)
{
    const bool pipelined = views.transfer_window > 0;
    size_t in_flight = 0;
    for (const auto& row : views.rows) {
        if (row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::receiving) {
            if (!pipelined) { return true; }
            ++in_flight;
        }
        if (row.kind == kind && pending(row.phase)) { return true; }
    }
    if (pipelined && in_flight >= view_transfer_concurrent_limit) { return true; }
    return !views.discovered
        || (pipelined ? views.outgoing.size() >= views.rows.size() : !views.outgoing.empty())
        || vacant_slot(views, kind) == views.rows.size();
}

bool browser_records_waiting(const BrowserViews& views) { return browser_views_waiting(views, ViewKind::information_records); }

bool build_browser_inventory_owners(const BrowserViews& views, uint64_t page_request,
    std::span<const ObjectHandle> items, std::span<ObjectHandle> owners, std::string& error)
{
    ERRARE("[client/inventory] resolve placed owners page {} items {}", page_request, items.size());
    try {
        require(!items.empty() && items.size() <= object_list_page_limit && owners.size() == items.size(),
            "Inventory owner batch has invalid count or output capacity");
        const auto first = std::ranges::find(views.rows, page_request, &BrowserView::request);
        require(page_request && first != views.rows.end(), "Inventory source page is absent");
        require_inventory_parent(views, *first);
        std::array<ObjectHandle, object_list_page_limit> staged{};
        for (size_t i = 0; i < items.size(); ++i) {
            auto item = items[i];
            size_t index = static_cast<size_t>(first - views.rows.begin());
            for (;;) {
                const auto& row = views.rows[index];
                ERRARE("[client/inventory] resolve Item {} through page {}", item.to_ull(), row.request);
                item = inventory_owner(row, item);
                require(item != ObjectHandle{}, "Item is absent from its source page or has conflicting parents");
                if (!row.inventory_request) { break; }
                const auto parent = std::ranges::find(views.rows, row.inventory_request, &BrowserView::request);
                // require_inventory_parent already validated every earlier link.
                index = static_cast<size_t>(parent - views.rows.begin());
            }
            staged[i] = item;
        }
        std::copy_n(staged.begin(), items.size(), owners.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool open_browser_records(BrowserSession& session, BrowserViews& views,
    uint64_t parent_request, uint64_t manifest_request, uint64_t rules_request,
    std::span<const InformationRecordSelection> selections,
    uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/records] open world {} parent {} manifest {} rules {} selections {}",
        views.world, parent_request, manifest_request, rules_request, selections.size());
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & read_information_views), "Record information capability unavailable");
        require(views.interest_revision >= view_interest_version
                || std::ranges::none_of(selections, [](const auto& selected) { return selected.arguments.size() > 2; }),
            "Server does not support three-parameter record queries");
        available(session, views, ViewKind::information_records);
        auto parent = find(views, parent_request);
        require(parent_request && parent != views.rows.end() && parent->phase == BrowserViewPhase::live,
            "Records require a live parent");
        uint64_t inventory_request = 0;
        if (inventory_kind(parent->kind)) {
            require_inventory_parent(views, *parent);
            require(std::ranges::all_of(selections, [&](const auto& selected) {
                return inventory_member(*parent, selected.owner);
            }),
                "Record selection is outside the inventory page");
            inventory_request = parent_request;
            parent_request = parent->parent;
            parent = find(views, parent_request);
        }
        require(parent != views.rows.end() && root_kind(parent->kind)
                && parent->phase == BrowserViewPhase::live,
            "Records require a live Module, Area or standalone root scope");
        const auto* manifest = browser_information(views, manifest_request);
        const auto* rules = browser_rule_catalogues(views, rules_request);
        require(manifest && rules, "Records require live information and rules manifests");
        const auto metadata = find(views, manifest_request);
        require(validate_record_selections(*manifest, selections, error), error);
        const auto available_rows = slots(views, ViewKind::information_records);
        const auto row = std::ranges::find(available_rows, BrowserViewPhase::empty, &BrowserView::phase);
        require(row != available_rows.end(), "Record batch capacity reached");
        const auto id = session.sequence + 1;
        ViewInterestMessage open{ViewInterestOp::open, {ViewKind::information_records, {views.world, 0, 0}}, id};
        open.area = parent->accepted.area;
        open.module = parent->accepted.module;
        open.object = parent->accepted.object;
        open.source_sequence = parent->accepted.key.context.sequence;
        open.propset_generation = manifest->generation;
        open.manifest_subscription = metadata->accepted.key.context.subscription;
        open.catalogue_generation = rules->manifest().generation;
        open.records.assign(selections.begin(), selections.end());
        auto bytes = encode(open, ViewInterestOp::open);
        BrowserView next{.phase = BrowserViewPhase::opening, .kind = ViewKind::information_records, .request = id, .progress_ms = now, .parent = parent_request, .requested_scope = view_scope(open), .manifest_request = manifest_request, .inventory_request = inventory_request, .rules_request = rules_request, .record_selections = std::move(open.records)};
        // Freeze expected identities even if cancellation releases parents before acceptance.
        next.accepted.propset_generation = open.propset_generation;
        next.accepted.manifest_subscription = open.manifest_subscription;
        next.accepted.catalogue_generation = open.catalogue_generation;
        require(live_parent(views, next, parent->accepted.key.context), "Record scope predates its metadata or rules");
        views.outgoing.push_back(std::move(bytes));
        *row = std::move(next);
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_browser_record_values(const BrowserViews& views, uint64_t request,
    InformationRecordsView& output, std::string& error)
{
    ERRARE("[client/records] build world {} request {}", views.world, request);
    try {
        const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
        require(request && row != views.rows.end() && row->kind == ViewKind::information_records
                && (row->phase == BrowserViewPhase::ready || row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live),
            "Record batch is not ready");
        auto staged = validated_records(views, *row);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool open_browser_presentations(BrowserSession& session, BrowserViews& views,
    uint64_t parent_request, uint64_t manifest_request, std::span<const NamedInspectionSelection> selections,
    uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/information] open presentations world {} parent {} manifest {} count {}", views.world, parent_request, manifest_request, selections.size());
    try {
        current(session, views);
        require(views.discovered && (views.capabilities & 512), "Presentation capability unavailable");
        available(session, views, ViewKind::inspections);
        const auto parent = find(views, parent_request);
        require(parent_request && parent != views.rows.end()
                && root_kind(parent->kind) && parent->phase == BrowserViewPhase::live,
            "Presentation requires a live Module, Area or standalone root");
        const auto* manifest = browser_information(views, manifest_request);
        require(manifest != nullptr, "Presentation requires a live information manifest");
        const auto metadata = find(views, manifest_request);
        require(validate_information_selections(*manifest, selections, error), error);
        const auto available_rows = slots(views, ViewKind::inspections);
        const auto row = std::ranges::find(available_rows, BrowserViewPhase::empty, &BrowserView::phase);
        require(row != available_rows.end(), "Inspection capacity reached");
        const auto id = session.sequence + 1;
        ViewInterestMessage open{ViewInterestOp::open, {ViewKind::inspections, {views.world, 0, 0}}, id};
        open.area = parent->accepted.area;
        open.module = parent->accepted.module;
        open.object = parent->accepted.object;
        open.source_sequence = parent->accepted.key.context.sequence;
        open.propset_generation = manifest->generation;
        open.manifest_subscription = metadata->accepted.key.context.subscription;
        open.information.assign(selections.begin(), selections.end());
        auto bytes = encode(open, ViewInterestOp::open);
        BrowserView next{.phase = BrowserViewPhase::opening, .kind = ViewKind::inspections, .request = id, .progress_ms = now, .parent = parent_request, .requested_scope = view_scope(open), .manifest_request = manifest_request, .information_selections = std::move(open.information)};
        next.accepted.propset_generation = open.propset_generation;
        next.accepted.manifest_subscription = open.manifest_subscription;
        views.outgoing.push_back(std::move(bytes));
        *row = std::move(next);
        views.last_request = request = ++session.sequence;
        views.diagnostic.clear();
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool open_browser_inventory_presentations(BrowserSession& session, BrowserViews& views,
    uint64_t inventory_request, uint64_t manifest_request, std::span<const NamedInspectionSelection> selections,
    uint64_t now, uint64_t& request, std::string& error)
{
    ERRARE("[client/information] open selected inventory world {} page {} manifest {} count {}", views.world, inventory_request, manifest_request, selections.size());
    error.clear();
    try {
        current(session, views);
        const auto page = find(views, inventory_request);
        require(inventory_request && page != views.rows.end(), "Selected Item presentation source page is unavailable");
        require_inventory_parent(views, *page);
        require(!selections.empty() && std::ranges::all_of(selections, [&](const auto& selected) {
            return inventory_member(*page, selected.object);
        }),
            "Item presentation selection is outside the page");
        uint64_t selected_request = 0;
        if (!open_browser_presentations(session, views, page->parent, manifest_request, selections,
                now, selected_request, error)) { return false; }
        find(views, selected_request)->inventory_request = inventory_request;
        request = selected_request;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_browser_presentations(const BrowserViews& views, uint64_t request,
    std::vector<NamedInspection>& output, std::string& error)
{
    ERRARE("[client/information] build presentations world {} request {}", views.world, request);
    try {
        const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
        require(request && row != views.rows.end() && row->kind == ViewKind::inspections && row->manifest_request
                && (row->phase == BrowserViewPhase::ready || row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live)
                && live_parent(views, *row, row->accepted.key.context),
            "Presentation is not ready at its live parents' sequence/generation");
        const auto* snapshot = std::get_if<InspectionViewSnapshot>(&row->snapshot);
        require(matches_information(*row, snapshot), "Presentation snapshot identity mismatch");
        require(validate_named_inspections(snapshot->information, error), error);
        auto staged = snapshot->information;
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_browser_propset_values(const BrowserViews& views, uint64_t request, PropsetBaseline& output, std::string& error)
{
    ERRARE("[client/information] build selected values world {} request {}", views.world, request);
    try {
        const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
        require(request && row != views.rows.end() && row->kind == ViewKind::propset_baseline
                && (row->phase == BrowserViewPhase::ready || row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live)
                && live_parent(views, *row, row->accepted.key.context),
            "Propset batch is not ready at its live parents' sequence/generation");
        const auto* snapshot = std::get_if<PropsetBaselineView>(&row->snapshot);
        ERRARE("[client/information] baseline catalogue generation {} accepted {}", snapshot ? snapshot->baseline.catalogue_generation : 0, row->accepted.catalogue_generation);
        require(snapshot && snapshot->context == row->accepted.key.context
                && snapshot->baseline.catalogue_generation == row->accepted.catalogue_generation,
            "Propset snapshot context or catalogue generation mismatch");
        require(validate_propset_baselines(*browser_information(views, row->manifest_request),
                    {&row->propset_selection, 1}, {&snapshot->baseline, 1}, error),
            error);
        auto staged = snapshot->baseline;
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool install_browser_area_updates(BrowserViews& views, std::span<const uint64_t> requests, uint64_t now, std::string& error)
{
    ERRARE("[client/views] install Area updates count={}", requests.size());
    try {
        require(requests.size() <= 1, "Only one Area can be installed");
        const auto indices = selected(views, requests);
        for (const auto index : indices) {
            auto& row = views.rows[index];
            require(index < views.area_updates.size() && row.kind == ViewKind::area
                    && row.phase == BrowserViewPhase::live && row.accepted.spatial_updates && !row.cancelled,
                "Area update requires an opted-in installed Area");
            auto& update = views.area_updates[index];
            require(update.phase == BrowserViewPhase::ready && !expired(update.progress_ms, now), "Area update is not ready for installation");
            const auto* delta = std::get_if<AreaSpatialDelta>(&update.snapshot);
            const auto* tiles = std::get_if<AreaTileDelta>(&update.snapshot);
            const auto* membership = std::get_if<AreaMembershipDelta>(&update.snapshot);
            const auto context = delta ? delta->context : tiles ? tiles->context
                : membership                                    ? membership->context
                                                                : ViewContext{};
            auto* installed = std::get_if<AreaViewSnapshot>(&row.snapshot);
            require((delta || (tiles && row.accepted.tile_updates) || (membership && row.accepted.membership_updates)) && installed && context == update.key.context && installed->context == row.accepted.key.context,
                "Area update snapshot identity mismatch");
            std::vector<size_t> closing;
            for (size_t i = 2; i < views.rows.size(); ++i) {
                if (views.rows[i].phase != BrowserViewPhase::empty && depends_on(views.rows[i], row.request)) { closing.push_back(i); }
            }
            dependents(views, closing);
            auto outgoing = views.outgoing;
            queue_closes(views, closing, outgoing);
            auto applied = row.accepted;
            applied.key = update.key;
            applied.spatial_updates = false;
            applied.tile_updates = false;
            applied.membership_updates = false;
            outgoing.push_back(encode(applied, ViewInterestOp::applied));
            require(outgoing.size() <= views.rows.size(), "View control queue is full");
            require(delta   ? apply_area_spatial_deltas({delta, 1}, {installed, 1}, error)
                    : tiles ? apply_area_tile_deltas({tiles, 1}, {installed, 1}, error)
                            : apply_area_membership_deltas({membership, 1}, {installed, 1}, error),
                error);
            // Publication below performs no allocation; the validated transform
            // above is atomic and all controls were staged before changing it.
            views.outgoing.swap(outgoing);
            close_rows(views, closing, now);
            row.accepted.key.context = context;
            row.phase = BrowserViewPhase::applying;
            row.progress_ms = now;
            update.phase = BrowserViewPhase::applying;
            update.progress_ms = now;
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool install_browser_views(BrowserViews& views, std::span<const uint64_t> requests, uint64_t now, std::string& error,
    std::span<const uint64_t> retained_records)
{
    error.clear();
    try {
        const auto indices = selected(views, requests);
        require(retained_records.size() <= 1, "Only one additional record batch can be retained");
        const auto retained = retained_records.empty() ? std::vector<size_t>{} : selected(views, retained_records);
        for (const auto index : retained) {
            const auto& row = views.rows[index];
            require(row.kind == ViewKind::information_records && row.phase == BrowserViewPhase::live && !row.cancelled
                    && std::ranges::find(indices, index) == indices.end(),
                "Retained record batch is not a distinct live interest");
            (void)validated_records(views, row);
        }
        std::vector<size_t> ancestors;
        for (auto index : indices) {
            while (views.rows[index].inventory_request) {
                const auto parent = find(views, views.rows[index].inventory_request);
                require(parent != views.rows.end() && parent->request < views.rows[index].request,
                    "Inventory ancestry must refer to earlier requests");
                index = static_cast<size_t>(parent - views.rows.begin());
                if (std::ranges::find(ancestors, index) == ancestors.end()) { ancestors.push_back(index); }
            }
        }
        std::vector<size_t> closing;
        auto outgoing = views.outgoing;
        for (auto index : indices) {
            const auto& next = views.rows[index];
            require(next.phase == BrowserViewPhase::ready && !expired(next.progress_ms, now), "View is not ready for installation");
            require(std::ranges::count_if(indices, [&](auto other) { return views.rows[other].kind == next.kind; }) == 1,
                "Only one view per kind can be installed");
            if (has_parent(next.kind)) {
                require(live_parent(views, next, next.accepted.key.context), "Selected view parent is no longer live at its sequence");
            }
            if (next.kind == ViewKind::information_records) { (void)validated_records(views, next); }
            if (next.kind == ViewKind::object) {
                require(browser_object(views, next.request), "Object identity is no longer valid for installation");
            }
            outgoing.push_back(encode(next.accepted, ViewInterestOp::applied));
            for (size_t i = 0; i < views.rows.size(); ++i) {
                const auto& row = views.rows[i];
                if (next.kind != ViewKind::object && row.kind == next.kind && row.phase == BrowserViewPhase::live
                    && std::ranges::find(retained, i) == retained.end()
                    && std::ranges::find(ancestors, i) == ancestors.end()) { closing.push_back(i); }
            }
        }
        dependents(views, closing);
        for (const auto index : retained) {
            require(std::ranges::find(closing, index) == closing.end(), "Cannot retain records while replacing their parent");
        }
        for (auto index : indices) {
            require(std::ranges::find(closing, index) == closing.end(), "Cannot install a selected view while replacing its parent");
        }
        queue_closes(views, closing, outgoing);
        require(std::ranges::count_if(indices, [&](auto index) { return rule_catalogue_kind(views.rows[index].kind); }) <= 1,
            "Only one catalogue payload can install in a transition");
        for (auto index : indices) {
            const auto& row = views.rows[index];
            if (row.kind == ViewKind::rule_catalogue_manifest) {
                const auto* manifest = std::get_if<RuleCatalogueManifestView>(&row.snapshot);
                require(manifest && manifest->context == row.accepted.key.context && manifest->generation == row.accepted.catalogue_generation,
                    "Catalogue manifest no longer matches acceptance");
                require(install_rule_catalogue_manifests({&row.accepted.key, 1}, {&row.snapshot, 1}, {&views.rule_catalogues, 1}, error), error);
            } else if (row.kind == ViewKind::rule_catalogue_pages) {
                require(install_rule_catalogue_pages(row.accepted.key, row.catalogue_selections, row.snapshot, views.rule_catalogues, error), error);
            }
        }
        // Cache publication above is atomic; only noexcept state changes follow.
        views.outgoing.swap(outgoing);
        close_rows(views, closing, now);
        for (auto index : indices) {
            views.rows[index].phase = BrowserViewPhase::applying;
            views.rows[index].progress_ms = now;
        }
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool close_browser_views(BrowserViews& views, std::span<const uint64_t> requests, uint64_t now, std::string& error)
{
    error.clear();
    try {
        auto indices = selected(views, requests);
        dependents(views, indices);
        auto outgoing = views.outgoing;
        queue_closes(views, indices, outgoing);
        views.outgoing.swap(outgoing);
        close_rows(views, indices, now);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool build_browser_inspection_details(const BrowserViews& views, uint64_t request,
    std::span<ObjectDetailsSnapshot> output, std::string& error)
{
    error.clear();
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    if (!request || row == views.rows.end() || row->kind != ViewKind::inspections || row->manifest_request
        || (row->phase != BrowserViewPhase::ready && row->phase != BrowserViewPhase::applying && row->phase != BrowserViewPhase::live)) {
        error = "Inspection is not ready for presentation";
        return false;
    }
    const auto* snapshot = std::get_if<InspectionViewSnapshot>(&row->snapshot);
    if (!snapshot) {
        error = "Inspection snapshot is unavailable";
        return false;
    }
    return build_inspection_details(snapshot->views, output, error);
}

bool build_browser_list_presentations(const BrowserViews& views, uint64_t request,
    std::span<ObjectListPresentation> output, std::string& error)
{
    error.clear();
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    if (!request || row == views.rows.end() || row->kind != ViewKind::lists
        || (row->phase != BrowserViewPhase::ready && row->phase != BrowserViewPhase::applying && row->phase != BrowserViewPhase::live)
        || !live_parent(views, *row, row->accepted.key.context)) {
        error = "List is not ready for presentation at its parent sequence";
        return false;
    }
    const auto* snapshot = std::get_if<ListViewSnapshot>(&row->snapshot);
    if (!matches_lists(*row, snapshot)) {
        error = "List snapshot does not match requested pages";
        return false;
    }
    return build_object_list_presentations(snapshot->pages, output, error);
}

bool build_browser_inventory_pages(const BrowserViews& views, uint64_t request,
    std::vector<WorkspaceInventoryPage>& output, std::string& error)
{
    error.clear();
    try {
        const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
        require(request && row != views.rows.end() && row->kind == ViewKind::inventory_pages
                && (row->phase == BrowserViewPhase::ready || row->phase == BrowserViewPhase::applying
                    || row->phase == BrowserViewPhase::live)
                && live_parent(views, *row, row->accepted.key.context),
            "Inventory page is not ready at its parent sequence");
        const auto* snapshot = std::get_if<InventoryPageSnapshot>(&row->snapshot);
        require(matches_inventory(*row, snapshot), "Inventory snapshot does not match requested pages");
        auto next = snapshot->pages;
        output.swap(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_browser_item_icons(const BrowserViews& views, uint64_t request,
    WorkspaceItemIcons& output, std::string& error)
{
    ERRARE("[client/icons] build request={} world={}", request, views.world);
    error.clear();
    try {
        const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
        require(request && row != views.rows.end() && row->kind == ViewKind::item_icons
                && (row->phase == BrowserViewPhase::ready || row->phase == BrowserViewPhase::applying
                    || row->phase == BrowserViewPhase::live)
                && live_parent(views, *row, row->accepted.key.context),
            "Selected Item icons are not ready at their page and Area sequence");
        const auto* snapshot = std::get_if<ItemIconViewSnapshot>(&row->snapshot);
        require(matches_icons(*row, snapshot), "Selected Item icon snapshot identity mismatch");
        auto next = snapshot->icons;
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_browser_variable_presentations(const BrowserViews& views, uint64_t request,
    std::span<ObjectVariablePagePresentation> output, std::string& error)
{
    error.clear();
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    if (!request || row == views.rows.end() || row->kind != ViewKind::variables
        || (row->phase != BrowserViewPhase::ready && row->phase != BrowserViewPhase::applying && row->phase != BrowserViewPhase::live)
        || !live_parent(views, *row, row->accepted.key.context)) {
        error = "Variables are not ready for presentation at their parent sequence";
        return false;
    }
    const auto* snapshot = std::get_if<VariableViewSnapshot>(&row->snapshot);
    if (!matches_variables(*row, snapshot)) {
        error = "Variable snapshot does not match requested pages";
        return false;
    }
    return build_object_variable_presentations(snapshot->pages, output, error);
}

bool receive_browser_view_messages(BrowserViews& views, std::span<const std::string_view> input, uint64_t now, std::string& error)
{
    error.clear();
    if (input.empty()) { return true; }
    try {
        require(views.world && input.size() <= 64, "View messages require opt-in and a bounded batch");
        for (const auto bytes : input) {
            require(!bytes.empty() && bytes.size() <= max_message_bytes, "Invalid view message size");
            if (bytes.starts_with("RNVI")) {
                ViewInterestMessage reply;
                require(decode_view_interests(std::span{&bytes, 1}, std::span{&reply, 1}, error), error);
                interest(views, reply, now);
            } else if (bytes.starts_with("RNWT")) {
                ViewTransferMessage reply;
                require(decode_view_transfers(std::span{&bytes, 1}, std::span{&reply, 1}, error), error);
                part(views, reply, now);
            } else {
                BrowserMessage reply;
                require(decode_browser_messages(std::span{&bytes, 1}, std::span{&reply, 1}), "Invalid catalog view response");
                if (reply.world != views.world || reply.generation != views.generation) { continue; }
                if (reply.kind == BrowserMessageKind::view_capabilities) {
                    if (reply.request < views.discovery_request) { continue; }
                    require(reply.request == views.discovery_request
                            && reply.transfer_window <= views.requested_transfer_window
                            && (!views.discovered
                                || (reply.capabilities == views.capabilities
                                    && reply.interest_revision == views.interest_revision
                                    && reply.transfer_window == views.transfer_window)),
                        "Uncorrelated view capabilities");
                    views.capabilities = reply.capabilities;
                    views.interest_revision = reply.interest_revision;
                    views.transfer_window = reply.transfer_window;
                    views.discovered = true;
                } else {
                    require(reply.kind == BrowserMessageKind::area_failed || reply.kind == BrowserMessageKind::module_failed || reply.kind == BrowserMessageKind::object_failed, "Unexpected catalog view direction");
                    const auto row = find(views, reply.request);
                    if (row == views.rows.end()) {
                        require(reply.request <= views.last_request, "Unrequested catalog view failure");
                        continue;
                    }
                    require(reply.kind == BrowserMessageKind::module_failed
                            ? row->kind == ViewKind::module
                            : row->kind == (reply.kind == BrowserMessageKind::object_failed ? ViewKind::object : ViewKind::area) && row->resource == reply.resource,
                        "Catalog view failure scope mismatch");
                    if (row->phase == BrowserViewPhase::invalid) { continue; }
                    require(row->phase == BrowserViewPhase::opening, "Catalog view failure after acceptance");
                    invalidate(views, *row, now, "Server cannot open view: " + std::to_string(reply.status));
                    if (row->cancelled) { *row = {}; }
                }
            }
        }
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool next_browser_view_messages(BrowserViews& views, std::span<std::string> output, uint64_t now, std::string& error)
{
    error.clear();
    try {
        require(output.size() <= 4, "View output capacity exceeds limit");
        for (auto& row : output) {
            row.clear();
        }
        if (!views.world) { return true; }
        require(views.discovered || !expired(views.discovery_ms, now), "View discovery timed out");
        for (const auto& row : views.rows) {
            if (row.phase == BrowserViewPhase::opening || row.phase == BrowserViewPhase::ready
                || row.phase == BrowserViewPhase::applying || row.phase == BrowserViewPhase::closing) {
                require(!expired(row.progress_ms, now), "View open, installation or close timed out");
            }
        }
        for (const auto& update : views.area_updates) {
            if (update.phase == BrowserViewPhase::ready || update.phase == BrowserViewPhase::applying) {
                require(!expired(update.progress_ms, now), "Area update installation timed out");
            }
            require(update.phase != BrowserViewPhase::invalid, "Area update requires reopening");
        }
        size_t count = 0;
        while (count < output.size() && !views.outgoing.empty()) {
            output[count++] = std::move(views.outgoing.front());
            views.outgoing.pop_front();
        }
        for (auto& row : views.rows) {
            if (count == output.size()) { break; }
            if (row.phase != BrowserViewPhase::receiving && row.phase != BrowserViewPhase::ready
                && row.phase != BrowserViewPhase::applying && row.phase != BrowserViewPhase::live) { continue; }
            ViewTransferMessage request;
            ViewTransferStatus status;
            require(next_view_requests(std::span{&row.receiver, 1}, std::span{&request, 1}, std::span{&status, 1}, now), "Invalid receiver capacity");
            require(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete, "View transfer timed out or failed");
            if (request.op == ViewTransferOp::none) { continue; }
            require(encode_view_transfers(std::span{&request, 1}, output.subspan(count++, 1), error), error);
            const auto index = static_cast<size_t>(&row - views.rows.data());
            if (index < views.area_updates.size()) {
                auto& update = views.area_updates[index];
                if (update.phase == BrowserViewPhase::receiving && row.receiver.phase == ViewTransferPhase::complete) {
                    require((update.key.kind == ViewKind::area_spatial_delta && std::holds_alternative<AreaSpatialDelta>(update.snapshot))
                            || (update.key.kind == ViewKind::area_tile_delta && row.accepted.tile_updates && std::holds_alternative<AreaTileDelta>(update.snapshot))
                            || (update.key.kind == ViewKind::area_membership_delta && row.accepted.membership_updates && std::holds_alternative<AreaMembershipDelta>(update.snapshot)),
                        "Area update completed without a matching snapshot");
                    update.phase = BrowserViewPhase::ready;
                    update.progress_ms = now;
                }
            }
            if (row.phase == BrowserViewPhase::receiving && row.receiver.phase == ViewTransferPhase::complete) {
                row.phase = BrowserViewPhase::ready;
                row.progress_ms = now;
            }
        }
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

} // namespace nw::toolset
