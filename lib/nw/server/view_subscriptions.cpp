#include "view_subscriptions.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/Strings.hpp"
#include "../log.hpp"
#include "../objects/Module.hpp"
#include "../objects/ObjectManager.hpp"
#include "../objects/Store.hpp"
#include "../resources/ResourceManager.hpp"
#include "../smalls/PropsetPool.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/scope_exit.hpp"
#include "browser_protocol.hpp"

#include <algorithm>
#include <stdexcept>

namespace nw::server {
namespace {
static_assert(std::is_nothrow_move_assignable_v<ViewSnapshot>);
static_assert(std::is_nothrow_move_assignable_v<ViewInterestMessage>);
static_assert(std::is_nothrow_move_assignable_v<ViewRoot>);
constexpr uint32_t connection_root = UINT32_MAX - 1;

bool propset_kind(ViewKind kind)
{
    return kind == ViewKind::propset_manifest || kind == ViewKind::propset_baseline;
}

uint32_t read_capability(const ViewInterestMessage& request)
{
    if (request.key.kind == ViewKind::object) { return read_object_views; }
    return derived_information(request)                 ? read_information_views
        : request.key.kind == ViewKind::area            ? read_area_views
        : request.key.kind == ViewKind::inspections     ? read_inspection_views
        : request.key.kind == ViewKind::lists           ? read_list_views
        : request.key.kind == ViewKind::inventory_pages ? read_inventory_views
        : request.key.kind == ViewKind::item_icons      ? read_item_icons
        : request.key.kind == ViewKind::variables       ? read_variable_views
        : propset_kind(request.key.kind)                ? read_propset_views
        : rule_catalogue_kind(request.key.kind)         ? read_rule_catalogues
                                                        : read_module_views;
}

uint64_t catalogue_generation(const ViewAuthority& authority)
{
    return authority.rule_catalogues.world() == authority.world ? authority.rule_catalogues.generation() : 0;
}

bool live(ObjectHandle handle)
{
    const auto* object = kernel::objects().get_object_base(handle);
    return object && object->handle() == handle;
}
uint64_t inventory_member_key(const ViewInventoryMember& member)
{
    return member.item.to_ull();
}
// Validate native ownership only; display order/labels remain profile policy.
// A sorted page bounds scratch to 128 handles, independent of store size.
bool list_members(const ObjectListPage& page)
{
    const auto* object = kernel::objects().get_object_base(page.selection.owner);
    if (!object || object->handle() != page.selection.owner) { return false; }
    // Validated positional pages have no object members or referenced grants.
    if (page.selection.surface != ObjectListSurface::store_inventory) { return true; }
    const auto* store = object->as_store();
    if (!store) { return false; }
    std::array<uint64_t, object_list_page_limit> keys{};
    for (size_t i = 0; i < page.rows.size(); ++i) {
        if (!live(page.rows[i].member)) { return false; }
        keys[i] = page.rows[i].member.to_ull();
    }
    auto selected = std::span{keys}.first(page.rows.size());
    std::ranges::sort(selected);
    std::array<bool, object_list_page_limit> found{};
    size_t matched = 0;
    if (selected.empty()) { return true; }
    const auto& inventory = store->inventory();
    for (const auto* column : {&inventory.armor, &inventory.miscellaneous, &inventory.potions, &inventory.rings, &inventory.weapons}) {
        if (column->owner != store) { return false; }
        for (const auto& entry : column->items) {
            if (!entry.item.is<ObjectHandle>()) { continue; }
            const auto key = entry.item.as<ObjectHandle>().to_ull();
            const auto position = std::ranges::lower_bound(selected, key);
            if (position == selected.end() || *position != key) { continue; }
            const auto index = static_cast<size_t>(position - selected.begin());
            if (found[index]) { return false; }
            found[index] = true;
            ++matched;
        }
    }
    return matched == selected.size();
}
bool current(const ViewAuthority& authority)
{
    return authority.world && authority.service_generation && authority.sequence <= INT64_MAX
        && authority.service_generation == kernel::services().generation()
        && kernel::services().get<ObjectManager>(); // Shutdown retains the generation; never restart through a lazy accessor.
}
bool current_propsets(const ViewAuthority& authority)
{
    return current(authority) && authority.propset_bindings.manifest().world == authority.world
        && kernel::runtime().propsets_
        && authority.propset_bindings.runtime_generation() == kernel::runtime().propsets_->generation();
}
bool valid_catalogue_grant(const ViewAuthority& authority, const ViewReadGrant& grant)
{
    if (!(grant.capabilities & read_rule_catalogues)) {
        return grant.catalogue_generation == 0 && grant.catalogue_client == 0 && grant.catalogues.empty();
    }
    const auto& store = authority.rule_catalogues;
    if (!current(authority) || store.world() != authority.world || !store.generation()
        || grant.catalogue_generation != store.generation()
        || (grant.catalogue_client != 1 && grant.catalogue_client != 2)
        || grant.catalogues.size() > rule_catalogues_limit
        || !std::ranges::is_sorted(grant.catalogues)
        || std::ranges::adjacent_find(grant.catalogues) != grant.catalogues.end()) { return false; }
    return std::ranges::all_of(grant.catalogues, [&](uint32_t id) {
        return id && id <= store.catalogues().size()
            && (uint8_t(store.catalogues()[id - 1].clients) & grant.catalogue_client) != 0;
    });
}
bool bound(const ViewRoot& root, ObjectHandle object)
{
    const auto found = std::ranges::lower_bound(root.bindings.objects, object.to_ull(), {}, [](const auto& row) { return row.object.to_ull(); });
    return found != root.bindings.objects.end() && found->object == object;
}
uint32_t root_index(const ViewAuthority& authority, ObjectHandle object)
{
    for (uint32_t i = 0; i < authority.roots.size(); ++i) {
        if (authority.roots[i].source.document && authority.roots[i].source.object == object) { return i; }
    }
    return UINT32_MAX;
}
bool granted_scope(const ViewReadGrant& grant, const ViewInterestMessage& request)
{
    if (request.module != ObjectHandle{}) { return grant.module == request.module; }
    const auto& roots = request.object != ObjectHandle{} ? grant.objects : grant.areas;
    return std::ranges::binary_search(roots, view_scope(request).to_ull(), {}, &ObjectHandle::to_ull);
}
ViewInterestMessage response(const ViewInterestMessage& input, ViewInterestOp op, ViewInterestStatus status = ViewInterestStatus::ok)
{
    ViewInterestMessage result{op, input.key, input.request, input.area, input.toolset, status, {}};
    result.module = input.module;
    result.object = input.object;
    result.propset_generation = input.propset_generation;
    result.manifest_subscription = input.manifest_subscription;
    result.icon_variant = input.icon_variant;
    result.catalogue_generation = input.catalogue_generation;
    result.spatial_updates = input.spatial_updates;
    result.tile_updates = input.tile_updates;
    result.membership_updates = input.membership_updates;
    return result;
}
uint32_t& pins(ViewAuthority& authority, const ViewSubscription& row)
{
    return row.root == UINT32_MAX ? authority.module.pins : authority.roots[row.root].pins;
}
void erase(ViewAuthority& authority, ViewSubscriptions& peer, size_t index)
{
    if (peer.rows[index].root != connection_root) { --pins(authority, peer.rows[index]); }
    peer.rows.erase(peer.rows.begin() + static_cast<ptrdiff_t>(index));
}
const ViewSubscription* manifest_parent(const ViewSubscriptions& peer, uint64_t subscription, ViewKind kind = ViewKind::propset_manifest)
{
    const auto found = std::ranges::find_if(peer.rows, [&](const auto& row) {
        return row.accepted.key.kind == kind && row.accepted.key.context.subscription == subscription;
    });
    return found == peer.rows.end() ? nullptr : &*found;
}
bool granted_propset(const ViewAuthority& authority, const ViewReadGrant& grant, const PropsetGrantedField& target)
{
    return (authority.propset_bindings.view_clients(target.schema, target.field) & grant.propset_clients)
        || std::ranges::binary_search(grant.propset_fields, target);
}
std::span<const ViewAreaCut> retained_area_cuts(const ViewRoot& root, uint64_t sequence, bool tiles = false, bool memberships = false)
{
    if (root.changed_sequence > root.sequence || root.area_changes.empty()
        || root.area_changes.size() > view_area_cuts_limit) { return {}; }
    const auto cuts = std::span{root.area_changes};
    size_t first = 0;
    while (first < cuts.size() && cuts[first].sequence <= sequence) {
        ++first;
    }
    if (first == cuts.size() || cuts[first].baseline > sequence) { return {}; }
    const auto remaining = cuts.subspan(first);
    auto previous = remaining.front().baseline;
    for (const auto& cut : remaining) {
        const bool membership = !cut.removed.empty() || !cut.inserted.objects.empty();
        if ((membership ? (!memberships || cut.count || (!cut.tiles.empty() && (!tiles || cut.tiles.size() > area_tile_delta_rows_limit))
                              || cut.removed.size() > area_membership_delta_rows_limit
                              || cut.inserted.objects.size() > area_membership_delta_rows_limit - cut.removed.size())
                        : (cut.tiles.empty() ? (!cut.count || cut.count > cut.objects.size())
                                             : (!tiles || cut.count || cut.tiles.size() > area_tile_delta_rows_limit)))
            || cut.baseline != previous
            || cut.sequence <= cut.baseline || cut.sequence > root.changed_sequence) { return {}; }
        previous = cut.sequence;
    }
    return previous == root.changed_sequence ? remaining : std::span<const ViewAreaCut>{};
}

bool stale(const ViewAuthority& authority, const ViewSubscriptions& peer, const ViewSubscription& row, uint64_t now,
    bool select_spatial = false)
{
    const auto kind = row.accepted.key.kind;
    if (!current(authority) || row.accepted.key.context.world != authority.world) { return true; }
    if (!(peer.grant.capabilities & read_capability(row.accepted))
        || (row.accepted.toolset && !(peer.grant.capabilities & read_toolset_views))) { return true; }
    if (kind != ViewKind::propset_manifest && !rule_catalogue_kind(kind) && !granted_scope(peer.grant, row.accepted)) { return true; }
    const auto sequence = row.accepted.key.context.sequence;
    if (sequence > authority.sequence) { return true; }
    if (kind != ViewKind::propset_manifest && !rule_catalogue_kind(kind)) {
        if (row.root == UINT32_MAX) {
            if (authority.module.sequence != authority.sequence || sequence < authority.module.changed_sequence) { return true; }
        } else {
            if (row.root >= authority.roots.size()) { return true; }
            const auto& root = authority.roots[row.root];
            if (!root.source.document || root.sequence != authority.sequence) { return true; }
            if (sequence < root.changed_sequence
                && !((select_spatial || row.spatial_updates || row.accepted.spatial_updates) && kind == ViewKind::area
                    && (row.phase == ViewInterestPhase::live || row.pending_area_sequence)
                    && !retained_area_cuts(root, sequence, row.accepted.tile_updates, row.accepted.membership_updates).empty())) { return true; }
        }
    }
    if (row.phase != ViewInterestPhase::live && (now < row.progress_ms || now - row.progress_ms >= view_transfer_lease_ms)) { return true; }
    if (rule_catalogue_kind(kind)) {
        if (!valid_catalogue_grant(authority, peer.grant)
            || row.accepted.catalogue_generation != authority.rule_catalogues.generation()
            || row.catalogue_client != peer.grant.catalogue_client || row.catalogues != peer.grant.catalogues) { return true; }
        if (kind == ViewKind::rule_catalogue_manifest) { return false; }
        const auto* parent = manifest_parent(peer, row.accepted.manifest_subscription, ViewKind::rule_catalogue_manifest);
        return !parent || parent->phase != ViewInterestPhase::live || stale(authority, peer, *parent, now);
    }
    if ((kind == ViewKind::propset_baseline || kind == ViewKind::information_records) && row.accepted.catalogue_generation != catalogue_generation(authority)) { return true; }
    if (propset_kind(kind) || derived_information(row.accepted)) {
        if (!current_propsets(authority) || row.accepted.propset_generation != authority.propset_bindings.manifest().generation
            || peer.grant.propset_generation != row.accepted.propset_generation || !(peer.grant.capabilities & read_propset_views)) { return true; }
        if (derived_information(row.accepted)
            && (row.presentation_clients & peer.grant.presentation_clients) != row.presentation_clients) { return true; }
        if (kind == ViewKind::propset_manifest) { return false; }
        const auto* parent = manifest_parent(peer, row.accepted.manifest_subscription);
        if (!parent || parent->phase != ViewInterestPhase::live || parent->accepted.propset_generation != row.accepted.propset_generation) { return true; }
        if (std::ranges::any_of(row.propset_fields, [&](const auto& target) { return !granted_propset(authority, peer.grant, target); })) { return true; }
    }
    if (row.inventory_parent) {
        const auto parent = std::ranges::find_if(peer.rows, [&](const auto& other) {
            return (other.accepted.key.kind == ViewKind::inventory_pages || other.accepted.key.kind == ViewKind::lists)
                && other.accepted.key.context.subscription == row.inventory_parent;
        });
        if (parent == peer.rows.end() || parent->phase != ViewInterestPhase::live
            || parent->accepted.key.context.subscription >= row.accepted.key.context.subscription
            || stale(authority, peer, *parent, now)) { return true; }
    }
    return !live(view_scope(row.accepted))
        || std::ranges::any_of(row.observed, [](auto object) { return !live(object); });
}
size_t find(const ViewSubscriptions& peer, const ViewTransferKey& key)
{
    for (size_t i = 0; i < peer.rows.size(); ++i) {
        const auto& row = peer.rows[i];
        if (row.accepted.key == key || view_subscription_transfer_key(row) == key) { return i; }
        if (row.spatial_updates && !row.pending_area_sequence && key.kind == row.update_kind
            && row.accepted.key.kind == ViewKind::area && row.accepted.key.context == key.context) { return i; }
    }
    return peer.rows.size();
}

// Admission already fenced this same-peer installed source and its ancestors.
// Walk its immutable membership rows; never infer ownership from a client ID or
// search native inventories. Directly bound selections have no container context.
void record_container_contexts(const ViewRoot& root, const ViewSubscriptions& peer, size_t source_index,
    std::span<const InformationRecordSelection> selections,
    std::span<ObjectHandle> parents, std::span<ObjectHandle> container_roots)
{
    require_with_context(source_index < peer.rows.size() && peer.rows.size() <= view_interest_limit
            && selections.size() == parents.size() && selections.size() == container_roots.size(),
        "Invalid record container context batch/source");
    for (size_t i = 0; i < selections.size(); ++i) {
        const auto owner = selections[i].owner;
        parents[i] = container_roots[i] = ObjectHandle{};
        if (bound(root, owner)) { continue; }
        ERRARE("[server/records] resolve container context owner {} source {}", owner.to_ull(), peer.rows[source_index].accepted.key.context.subscription);
        auto index = source_index;
        auto object = owner;
        std::array<ObjectHandle, view_interest_limit> visited{};
        size_t count = 0;
        while (true) {
            require_with_context(count < visited.size()
                    && std::find(visited.begin(), visited.begin() + count, object) == visited.begin() + count,
                "Cyclic or over-depth record container context");
            visited[count++] = object;
            const auto& page = peer.rows[index];
            ERRARE("[server/records] ancestor depth {} member {} subscription {} parent subscription {}",
                count, object.to_ull(), page.accepted.key.context.subscription, page.inventory_parent);
            const auto member = std::ranges::lower_bound(page.inventory_members, object.to_ull(), {}, inventory_member_key);
            require_with_context(member != page.inventory_members.end() && member->item == object,
                "Record ancestor page does not contain the selected member");
            object = member->parent;
            if (count == 1) { parents[i] = object; }
            require_with_context(object != owner, "Record container context returns to its selected owner");
            if (bound(root, object)) {
                container_roots[i] = object;
                break;
            }
            const auto previous = std::ranges::find_if(peer.rows, [&](const auto& row) {
                return page.inventory_parent && row.accepted.key.context.subscription == page.inventory_parent;
            });
            require_with_context(previous != peer.rows.end() && previous->phase == ViewInterestPhase::live
                    && previous->accepted.key.context.subscription < page.accepted.key.context.subscription
                    && previous->root == page.root
                    && (previous->accepted.key.kind == ViewKind::inventory_pages || previous->accepted.key.kind == ViewKind::lists),
                "Record container context has no older installed ancestor source");
            index = static_cast<size_t>(previous - peer.rows.begin());
        }
    }
}
bool capacity(size_t peers, size_t input, size_t output)
{
    return peers <= view_batch_limit && peers == input && peers == output;
}
} // namespace

bool register_view_roots(ViewAuthority& authority, std::span<const ViewRootSource> input, std::string& error)
{
    ERRARE("[server/view_subscriptions] register_view_roots world={} sequence={} count={}", authority.world, authority.sequence, input.size());
    error.clear();
    try {
        require_with_context(current(authority) && input.size() <= view_batch_limit, "Invalid view authority or registration batch");
        if (input.empty()) { return true; }
        std::array<uint32_t, view_root_limit> free;
        size_t available = 0, bindings = 0;
        for (uint32_t i = 0; i < authority.roots.size(); ++i) {
            const auto& root = authority.roots[i];
            if (!root.source.document) {
                require_with_context(authority.previews[i].parent == ObjectHandle{}, "Free view slot still retains preview context");
                free[available++] = i;
            }
            ERRARE("[server/subscriptions] root={} bindings={} accumulated={} limit={}", i, root.bindings.objects.size(), bindings, workspace_binding_limit);
            require_with_context(root.bindings.objects.size() <= workspace_binding_limit - bindings, "Invalid resident view binding count");
            bindings += root.bindings.objects.size();
            for (const auto& source : input) {
                ERRARE("[server/subscriptions] registering object={} document={} existing object={} document={}",
                    source.object.to_ull(), source.document, root.source.object.to_ull(), root.source.document);
                require_with_context(!root.source.document || (root.source.document != source.document && root.source.object != source.object), "View object/document already registered");
            }
        }
        ERRARE("[server/subscriptions] requested roots={} available={} limit={}", input.size(), available, view_root_limit);
        require_with_context(input.size() <= available, "View root limit exceeded");
        std::array<WorkspaceAreaSource, view_batch_limit> areas;
        std::array<uint32_t, view_batch_limit> area_indices{};
        size_t area_count = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& source = input[i];
            ERRARE("[server/subscriptions] batch={} object={} document={} revision={}", i, source.object.to_ull(), source.document, source.revision);
            require_with_context(source.document && source.document <= browser_catalog_limit && source.revision && source.revision <= INT64_MAX,
                "Invalid view document/revision");
            require_with_context(std::ranges::none_of(input.first(i), [&](const auto& prior) {
                return prior.document == source.document || prior.object == source.object;
            }),
                "Repeated view object/document in registration batch");
            switch (source.object.type) {
            case ObjectType::area:
                area_indices[i] = static_cast<uint32_t>(area_count);
                areas[area_count++] = {source.object, source.document, source.revision, false};
                break;
            case ObjectType::creature:
            case ObjectType::door:
            case ObjectType::encounter:
            case ObjectType::item:
            case ObjectType::placeable:
            case ObjectType::sound:
            case ObjectType::store:
            case ObjectType::trigger:
            case ObjectType::waypoint:
            case ObjectType::module:
                require_with_context(!source.toolset, "Standalone view roots cannot select Area overlays");
                break;
            default:
                require_with_context(false, "Unsupported native view root type");
            }
        }
        std::vector<WorkspaceAreaView> captured;
        if (area_count && !capture_workspace_areas(kernel::objects(), authority.world, std::span{areas}.first(area_count), captured, error)) { return false; }
        std::array<ViewRoot, view_batch_limit> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& source = input[i];
            ERRARE("[server/subscriptions] batch={} object={} document={}", i, source.object.to_ull(), source.document);
            const auto* area = source.object.type == ObjectType::area ? &captured[area_indices[i]] : nullptr;
            const auto count = 1 + (area ? area->view.objects.size() : 0);
            ERRARE("[server/subscriptions] new bindings={} resident/staged={} limit={}", count, bindings, workspace_binding_limit);
            require_with_context(count <= workspace_binding_limit - bindings, "View binding limit exceeded");
            bindings += count;
            auto& row = staged[i];
            row.source = source;
            row.sequence = row.changed_sequence = authority.sequence;
            std::vector<WorkspaceObjectBinding> values;
            values.reserve(count);
            values.push_back({source.object, source.document});
            if (area) {
                for (const auto& object : area->view.objects) {
                    values.push_back({object.object, source.document});
                }
            }
            if (!bind_workspace_objects(kernel::objects(), authority.world, values, row.bindings, error)) { return false; }
        }
        // Check direct ownership once across the complete staged/resident batch.
        // Inventory descendants are not bindings and are never visited here.
        std::vector<uint64_t> handles;
        handles.reserve(bindings);
        for (const auto& root : authority.roots) {
            for (const auto& value : root.bindings.objects) {
                handles.push_back(value.object.to_ull());
            }
        }
        for (const auto& root : std::span{staged}.first(input.size())) {
            for (const auto& value : root.bindings.objects) {
                handles.push_back(value.object.to_ull());
            }
        }
        std::ranges::sort(handles);
        const auto duplicate = std::ranges::adjacent_find(handles);
        if (duplicate != handles.end()) {
            ERRARE("[server/subscriptions] duplicate direct object={}", *duplicate);
            require_with_context(false, "View object belongs to multiple roots");
        }
        for (size_t i = 0; i < input.size(); ++i) {
            authority.roots[free[i]] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool register_view_roots(ViewAuthority& authority, std::span<const WorkspaceAreaSource> input, std::string& error)
{
    ERRARE("[server/view_subscriptions] register Area sources count={} limit={}", input.size(), view_batch_limit);
    error.clear();
    if (input.size() > view_batch_limit) {
        error = error_with_context("Invalid Area registration batch");
        return false;
    }
    std::array<ViewRootSource, view_batch_limit> sources;
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i].area.type != ObjectType::area) {
            ERRARE("[server/subscriptions] batch={} Area source handle={}", i, input[i].area.to_ull());
            error = error_with_context("Area registration source is not an Area");
            return false;
        }
        sources[i] = {input[i].area, input[i].document, input[i].revision, input[i].toolset};
    }
    return register_view_roots(authority, std::span{sources}.first(input.size()), error);
}

bool unregister_view_roots(ViewAuthority& authority, std::span<const ObjectHandle> input, std::string& error)
{
    ERRARE("[server/view_subscriptions] unregister_view_roots world={} count={}", authority.world, input.size());
    error.clear();
    if (!current(authority) || input.size() > view_batch_limit) {
        error = error_with_context("Invalid view authority or unregister batch");
        return false;
    }
    std::array<uint32_t, view_batch_limit> indices;
    for (size_t i = 0; i < input.size(); ++i) {
        ERRARE("[server/subscriptions] batch={} object={}", i, input[i].to_ull());
        const auto index = root_index(authority, input[i]);
        if (index == UINT32_MAX || authority.roots[index].pins || authority.previews[index].parent != ObjectHandle{}
            || std::find(indices.begin(), indices.begin() + i, index) != indices.begin() + i) {
            error = error_with_context("Unknown, pinned, preview-retaining or duplicate view root");
            return false;
        }
        indices[i] = index;
    }
    for (size_t i = 0; i < input.size(); ++i) {
        authority.roots[indices[i]] = {};
    }
    return true;
}

bool register_view_module(ViewAuthority& authority, ObjectHandle module, std::string& error)
{
    ERRARE("[server/view_subscriptions] register_view_module world={} module={}", authority.world, module.to_ull());
    error.clear();
    if (!current(authority) || authority.module.object != ObjectHandle{}
        || module.type != ObjectType::module || !live(module)) {
        error = error_with_context("Module registration requires a current, unregistered host Module");
        return false;
    }
    authority.module = {module, 0, authority.sequence, authority.sequence};
    return true;
}
bool unregister_view_module(ViewAuthority& authority, std::string& error)
{
    ERRARE("[server/view_subscriptions] unregister_view_module world={} module={} pins={}", authority.world, authority.module.object.to_ull(), authority.module.pins);
    error.clear();
    if (!current(authority) || authority.module.pins) {
        error = error_with_context("Cannot unregister a pinned module or a different native generation");
        return false;
    }
    authority.module = {};
    return true;
}

bool register_view_propsets(ViewAuthority& authority, uint64_t generation,
    std::span<const PropsetExportField> exports, std::string& error)
{
    ERRARE("[server/subscriptions] propset registration world {} generation {} prior {} exports {}",
        authority.world, generation, authority.propset_bindings.manifest().generation, exports.size());
    if (!current(authority) || generation <= authority.propset_bindings.manifest().generation
        || generation <= authority.text_bindings.generation()
        || generation <= authority.tile_bindings.generation()) {
        error = error_with_context("Propset registration requires a current authority and a greater schema generation");
        return false;
    }
    PropsetBindings fields;
    TextBindings texts;
    TileBindings tiles;
    if (!declare_propset_fields(kernel::runtime(), authority.world, generation, exports, fields, error)
        || !declare_text_assignments(kernel::runtime(), authority.world, generation, {}, texts, error)
        || !declare_tile_fields(kernel::runtime(), authority.world, generation, {}, tiles, error)) { return false; }
    static_assert(std::is_nothrow_move_assignable_v<PropsetBindings> && std::is_nothrow_move_assignable_v<TextBindings> && std::is_nothrow_move_assignable_v<TileBindings>);
    authority.propset_bindings = std::move(fields);
    authority.text_bindings = std::move(texts);
    authority.tile_bindings = std::move(tiles);
    return true;
}

bool register_view_information(ViewAuthority& authority, uint64_t generation,
    std::span<const smalls::PropsetViewDefinition> views, std::string& error,
    std::span<const smalls::ProfileRecordView> records,
    std::span<const smalls::PropsetAssignmentDefinition> assignments,
    std::span<const smalls::TextAssignmentDefinition> text_assignments,
    std::span<const smalls::TileFieldDefinition> tile_assignments)
{
    ERRARE("[server/subscriptions] information registration world {} generation {} prior {} field views {} record views {} assignments {}",
        authority.world, generation, authority.propset_bindings.manifest().generation, views.size(), records.size(), assignments.size());
    if (!current(authority) || generation <= authority.propset_bindings.manifest().generation
        || generation <= authority.text_bindings.generation()
        || generation <= authority.tile_bindings.generation()) {
        error = error_with_context("Information registration requires a current authority and a greater schema generation");
        return false;
    }
    try {
        if (std::ranges::any_of(views, [](const auto& view) { return view.presentation_clients != 0; })
            && !kernel::runtime().profile_information_available()) {
            error = error_with_context("Advertised presentations require the profile project_information hook");
            return false;
        }
        PropsetViewBindings compiled;
        if (!declare_propset_views(kernel::runtime(), authority.world, generation, views, compiled, error, records, assignments)) { return false; }
        auto staged = compiled.fields();
        TextBindings texts;
        TileBindings tiles;
        if (!declare_text_assignments(kernel::runtime(), authority.world, generation, text_assignments, texts, error)
            || !declare_tile_fields(kernel::runtime(), authority.world, generation, tile_assignments, tiles, error)) { return false; }
        static_assert(std::is_nothrow_move_assignable_v<PropsetBindings> && std::is_nothrow_move_assignable_v<TextBindings> && std::is_nothrow_move_assignable_v<TileBindings>);
        authority.propset_bindings = std::move(staged);
        authority.text_bindings = std::move(texts);
        authority.tile_bindings = std::move(tiles);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool register_view_rule_catalogues(ViewAuthority& authority, uint64_t generation, std::string& error)
{
    ERRARE("[server/subscriptions] rule catalogue registration world {} generation {} previous {}",
        authority.world, generation, authority.rule_catalogues.generation());
    if (!current(authority) || generation <= authority.rule_catalogues.generation()) {
        error = error_with_context("Rule catalogue registration requires a current authority and a greater generation");
        return false;
    }
    return freeze_profile_rule_catalogues(kernel::runtime(), authority.world, generation, authority.rule_catalogues, error);
}

bool validate_view_grant(const ViewAuthority& authority, const ViewReadGrant& grant, std::string& error)
{
    ERRARE("[server/view_subscriptions] validate_view_grant world={} capabilities={} areas={} objects={} presentation clients={}", authority.world, grant.capabilities, grant.areas.size(), grant.objects.size(), uint32_t(grant.presentation_clients));
    error.clear();
    if (!valid_catalogue_grant(authority, grant)) {
        ERRARE("[server/subscriptions] catalogue grant generation {} expected {} audience {} ids {} limit {}",
            grant.catalogue_generation, authority.rule_catalogues.generation(), grant.catalogue_client, grant.catalogues.size(), rule_catalogues_limit);
        error = error_with_context("Invalid catalogue grant generation, audience, IDs or capability");
        return false;
    }
    if (!current(authority) || (grant.capabilities & ~view_read_capabilities_mask) || grant.areas.size() > view_root_limit
        || grant.objects.size() > view_root_limit - grant.areas.size()
        || !std::ranges::is_sorted(grant.areas, {}, &ObjectHandle::to_ull)
        || std::ranges::adjacent_find(grant.areas) != grant.areas.end()
        || !std::ranges::is_sorted(grant.objects, {}, &ObjectHandle::to_ull)
        || std::ranges::adjacent_find(grant.objects) != grant.objects.end()) {
        error = error_with_context("Invalid trusted view scope/capabilities");
        return false;
    }
    if (grant.module != ObjectHandle{} && (grant.module != authority.module.object || grant.module.type != ObjectType::module || authority.module.sequence != authority.sequence || authority.module.changed_sequence > authority.sequence)) {
        error = error_with_context("Unregistered or stale module scope");
        return false;
    }
    for (const auto area : grant.areas) {
        const auto index = root_index(authority, area);
        if (area.type != ObjectType::area || index == UINT32_MAX || authority.roots[index].sequence != authority.sequence || authority.roots[index].changed_sequence > authority.sequence) {
            error = error_with_context("Unregistered or stale view scope");
            return false;
        }
    }
    for (const auto object : grant.objects) {
        ERRARE("[server/subscriptions] standalone grant={} sequence={}", object.to_ull(), authority.sequence);
        const auto index = root_index(authority, object);
        if (!standalone_view_scope(object) || index == UINT32_MAX || authority.roots[index].sequence != authority.sequence || authority.roots[index].changed_sequence > authority.sequence || !live(object)) {
            error = error_with_context("Unregistered or stale standalone scope");
            return false;
        }
    }
    const bool records_available = std::ranges::any_of(authority.propset_bindings.manifest().views,
        [&](const auto& view) { return (view.records.clients & grant.presentation_clients) != 0; });
    if (grant.presentation_clients > 3
        || (grant.presentation_clients && !(grant.capabilities & read_information_views))
        || ((grant.capabilities & read_information_views)
            && (!(grant.capabilities & read_propset_views) || !grant.presentation_clients || (!kernel::runtime().profile_information_available() && !records_available)))) {
        error = error_with_context("Information grants require an explicit audience, metadata capability and declared provider");
        return false;
    }
    if ((grant.capabilities & read_item_icons) && !(grant.capabilities & read_inventory_views)) {
        error = error_with_context("Item icon grants require inventory page access");
        return false;
    }
    if (grant.capabilities & read_propset_views) {
        ERRARE("[server/subscriptions] propset grant generation {} expected {} fields {} limit {} clients {} named views {}",
            grant.propset_generation, authority.propset_bindings.manifest().generation, grant.propset_fields.size(), propset_grants_limit,
            uint32_t(grant.propset_clients), authority.propset_bindings.manifest().views.size());
        if (!current_propsets(authority) || grant.propset_generation != authority.propset_bindings.manifest().generation
            || grant.propset_fields.size() > propset_grants_limit || !std::ranges::is_sorted(grant.propset_fields)
            || grant.propset_clients > 3 || (grant.propset_clients && authority.propset_bindings.manifest().views.empty())) {
            error = error_with_context("Invalid propset grant generation/order/capacity or named-audience policy");
            return false;
        }
        for (const auto& field : grant.propset_fields) {
            const auto contains = [&](ObjectHandle root) { return bound(authority.roots[root_index(authority, root)], field.owner); };
            const bool allowed = field.owner == grant.module || std::ranges::any_of(grant.areas, contains) || std::ranges::any_of(grant.objects, contains);
            if (!allowed) {
                ERRARE("[server/subscriptions] propset grant owner {} schema {} field {}", field.owner.to_ull(), field.schema, field.field);
                error = error_with_context("Propset field grant is outside native scope");
                return false;
            }
        }
        PropsetReadGrant checked;
        if (!grant_propset_fields(authority.propset_bindings, authority.sequence, grant.propset_fields, checked, error)) { return false; }
    } else if (grant.propset_generation || !grant.propset_fields.empty() || grant.propset_clients) {
        error = error_with_context("Propset grants require the capability");
        return false;
    }
    return true;
}

bool open_view_subscriptions(ViewAuthority& authority, std::span<ViewSubscriptions> peers,
    std::span<const ViewInterestMessage> input, std::span<ViewSnapshot> snapshots,
    std::span<ViewInterestMessage> replies, uint64_t now)
{
    if (!capacity(peers.size(), input.size(), replies.size()) || snapshots.size() != peers.size()) { return false; }
    for (size_t i = 0; i < peers.size(); ++i) {
        auto& peer = peers[i];
        const auto& request = input[i];
        auto& reply = replies[i];
        reply = response(request, ViewInterestOp::rejected, ViewInterestStatus::invalid);
        ERRARE("[server/subscriptions] batch={} request={} kind={} world={} area={} module={} object={} sequence={}",
            i, request.request, static_cast<int>(request.key.kind), request.key.context.world,
            request.area.to_ull(), request.module.to_ull(), request.object.to_ull(), request.source_sequence);
        std::string error;
        auto report_failure = scope_exit([&] {
            if (reply.status == ViewInterestStatus::unavailable && !error.empty()) {
                LOG_F(WARNING, "[server/subscriptions] capture failed: {}", error_with_context(error));
            }
        });
        try {
            if (request.op != ViewInterestOp::open || !valid_view_interest(request, error)) { continue; }
            reply.status = ViewInterestStatus::stale;
            if (!current(authority) || request.key.context.world != authority.world || request.request <= peer.last_request) { continue; }
            peer.last_request = request.request;
            reply.status = ViewInterestStatus::denied;
            const bool module_request = request.module != ObjectHandle{};
            const bool manifest_request = request.key.kind == ViewKind::propset_manifest;
            const bool catalogue_request = rule_catalogue_kind(request.key.kind);
            const bool connection_request = manifest_request || catalogue_request;
            const auto scope = view_scope(request);
            if (!(peer.grant.capabilities & read_capability(request)) || (request.toolset && !(peer.grant.capabilities & read_toolset_views))
                || (!connection_request && !granted_scope(peer.grant, request))) { continue; }
            if (catalogue_request) {
                reply.status = ViewInterestStatus::stale;
                if (!valid_catalogue_grant(authority, peer.grant)) { continue; }
                if (request.key.kind == ViewKind::rule_catalogue_pages) {
                    const auto* parent = manifest_parent(peer, request.manifest_subscription, ViewKind::rule_catalogue_manifest);
                    if (request.catalogue_generation != authority.rule_catalogues.generation() || !parent
                        || stale(authority, peer, *parent, now)) { continue; }
                    reply.status = ViewInterestStatus::busy;
                    if (parent->phase != ViewInterestPhase::live) { continue; }
                    reply.status = ViewInterestStatus::denied;
                    if (!std::ranges::all_of(request.catalogue_pages, [&](const auto& page) {
                            return std::ranges::binary_search(peer.grant.catalogues, page.catalogue);
                        })) { continue; }
                }
            }
            if (propset_kind(request.key.kind) || derived_information(request)) {
                reply.status = ViewInterestStatus::stale;
                if (!current_propsets(authority) || !(peer.grant.capabilities & read_propset_views)
                    || peer.grant.propset_generation != authority.propset_bindings.manifest().generation) { continue; }
                if ((request.key.kind == ViewKind::propset_baseline || request.key.kind == ViewKind::information_records) && request.catalogue_generation
                    && request.catalogue_generation != catalogue_generation(authority)) { continue; }
                if (!manifest_request) {
                    const auto* parent = manifest_parent(peer, request.manifest_subscription);
                    if (request.propset_generation != authority.propset_bindings.manifest().generation || !parent
                        || stale(authority, peer, *parent, now)) { continue; }
                    reply.status = ViewInterestStatus::busy;
                    if (parent->phase != ViewInterestPhase::live) { continue; }
                    reply.status = ViewInterestStatus::denied;
                    if (named_information(request)
                        && (!validate_information_selections(authority.propset_bindings.manifest(), request.information, error)
                            || !std::ranges::all_of(request.information, [&](const auto& selected) {
                                   return (peer.grant.presentation_clients & selected.client) != 0;
                               }))) { continue; }
                    if (request.key.kind == ViewKind::information_records
                        && (!validate_record_selections(authority.propset_bindings.manifest(), request.records, error)
                            || !std::ranges::all_of(request.records, [&](const auto& selected) {
                                   return (peer.grant.presentation_clients & selected.client) != 0;
                               }))) { continue; }
                    if (!std::ranges::all_of(request.propset_fields, [&](const auto& field) {
                            return granted_propset(authority, peer.grant, field.target);
                        })) { continue; }
                }
            }
            reply.status = ViewInterestStatus::busy;
            if (peer.rows.size() >= view_interest_limit || peer.next_subscription > INT64_MAX || !peer.next_subscription
                || std::ranges::any_of(peer.rows, [&](const auto& row) {
                       return row.phase == ViewInterestPhase::receiving || ((propset_kind(request.key.kind) || catalogue_request) && row.accepted.key.kind == request.key.kind);
                   })) { continue; }
            const auto index = connection_request ? connection_root : module_request ? UINT32_MAX
                                                                                     : root_index(authority, scope);
            reply.status = ViewInterestStatus::stale;
            if (!connection_request && !module_request && index >= authority.roots.size()) { continue; }
            const uint64_t sequence = connection_request ? authority.sequence
                : module_request                         ? authority.module.changed_sequence
                                                         : authority.roots[index].changed_sequence;
            if (sequence > authority.sequence) { continue; }
            if ((request.key.kind == ViewKind::lists || request.key.kind == ViewKind::variables || request.key.kind == ViewKind::inventory_pages || request.key.kind == ViewKind::item_icons || request.key.kind == ViewKind::propset_baseline || derived_information(request))
                && request.source_sequence != sequence) { continue; }
            const ViewContext context{authority.world, peer.next_subscription, sequence};
            ViewSnapshot captured;
            std::vector<PropsetGrantedField> selected_propsets;
            uint64_t inventory_parent = 0;
            std::array<ObjectHandle, smalls::record_snapshot_batch_limit> record_parents{};
            std::array<ObjectHandle, smalls::record_snapshot_batch_limit> record_roots{};
            if (catalogue_request) {
                reply.status = ViewInterestStatus::unavailable;
                if (request.key.kind == ViewKind::rule_catalogue_manifest) {
                    RuleCatalogueManifestView manifest;
                    if (!describe_rule_catalogue_manifests({&authority.rule_catalogues, 1}, {&context, 1}, {&manifest, 1}, error)) { continue; }
                    captured = std::move(manifest);
                } else {
                    RuleCataloguePagesView pages;
                    if (!capture_rule_catalogue_pages(authority.rule_catalogues, static_cast<smalls::PropsetClient>(peer.grant.catalogue_client),
                            peer.grant.catalogues, request.catalogue_pages, context, request.manifest_subscription, pages, error)) { continue; }
                    captured = std::move(pages);
                }
            } else if (manifest_request) {
                captured = PropsetManifestView{context, authority.propset_bindings.manifest()};
            } else if (module_request) {
                if (authority.module.object != request.module || authority.module.sequence != authority.sequence || !live(request.module)) { continue; }
                if (authority.module.pins == UINT32_MAX) {
                    reply.status = ViewInterestStatus::busy;
                    continue;
                }
                if (request.key.kind == ViewKind::module) {
                    reply.status = ViewInterestStatus::unavailable;
                    ModuleViewSnapshot module{.context = context};
                    if (!kernel::runtime().profile_object_inspections(request.inspections, std::span{&module.view, 1}, error)) { continue; }
                    const auto* native = kernel::objects().get<Module>(request.module);
                    module.name = kernel::strings().get_authored(native->name, request.inspections[0].language);
                    if (!validate_module_views(std::span{&module, 1}, error)) { continue; }
                    captured = std::move(module);
                }
            } else {
                if (index == UINT32_MAX || authority.roots[index].sequence != authority.sequence || authority.roots[index].changed_sequence > authority.sequence) { continue; }
                auto& root = authority.roots[index];
                if (root.pins == UINT32_MAX) {
                    reply.status = ViewInterestStatus::busy;
                    continue;
                }
                if (!live(scope)) { continue; }
                reply.status = ViewInterestStatus::denied;
                const auto in_scope = [&](ObjectHandle object) { return bound(root, object); };
                const auto root_icon = [&](ObjectHandle object) { return request.object != ObjectHandle{} && object == request.object; };
                const bool needs_inventory = std::ranges::any_of(request.icon_items, [&](auto item) { return !root_icon(item); })
                    || std::ranges::any_of(request.inventory_pages, [&](const auto& selected) { return !in_scope(selected.owner); })
                    || std::ranges::any_of(request.variables, [&](const auto& selected) { return !in_scope(selected.owner); })
                    || std::ranges::any_of(request.lists, [&](const auto& selected) { return !in_scope(selected.owner); })
                    || (named_information(request)
                        && std::ranges::any_of(request.information, [&](const auto& selected) { return !in_scope(selected.object); }))
                    || std::ranges::any_of(request.records, [&](const auto& selected) { return !in_scope(selected.owner); });
                const ViewSubscription* page_parent = nullptr;
                if (needs_inventory) {
                    const auto found = std::ranges::find_if(peer.rows, [&](const auto& row) {
                        if ((row.accepted.key.kind != ViewKind::inventory_pages && row.accepted.key.kind != ViewKind::lists) || row.root != index
                            || row.phase != ViewInterestPhase::live || stale(authority, peer, row, now)) { return false; }
                        return std::ranges::all_of(request.information, [&](const auto& selected) {
                            return in_scope(selected.object)
                                || (selected.object.type == ObjectType::item
                                    && std::ranges::binary_search(row.inventory_members, selected.object.to_ull(), {}, inventory_member_key));
                        }) && std::ranges::all_of(request.records, [&](const auto& selected) {
                            return in_scope(selected.owner)
                                || (selected.owner.type == ObjectType::item
                                    && std::ranges::binary_search(row.inventory_members, selected.owner.to_ull(), {}, inventory_member_key));
                        }) && std::ranges::all_of(request.variables, [&](const auto& selected) {
                            return in_scope(selected.owner)
                                || (selected.owner.type == ObjectType::item
                                    && std::ranges::binary_search(row.inventory_members, selected.owner.to_ull(), {}, inventory_member_key));
                        }) && std::ranges::all_of(request.lists, [&](const auto& selected) {
                            return in_scope(selected.owner)
                                || (selected.owner.type == ObjectType::item
                                    && std::ranges::binary_search(row.inventory_members, selected.owner.to_ull(), {}, inventory_member_key));
                        }) && std::ranges::all_of(request.inventory_pages, [&](const auto& selected) {
                            return in_scope(selected.owner)
                                || (selected.owner.type == ObjectType::item
                                    && std::ranges::binary_search(row.inventory_members, selected.owner.to_ull(), {}, inventory_member_key));
                        }) && std::ranges::all_of(request.icon_items, [&](const auto item) {
                            return root_icon(item) || std::ranges::binary_search(row.inventory_members, item.to_ull(), {}, inventory_member_key);
                        });
                    });
                    if (found != peer.rows.end()) {
                        page_parent = &*found;
                        inventory_parent = found->accepted.key.context.subscription;
                    }
                }
                const bool allowed = std::ranges::all_of(request.inspections, [&](const auto& value) { return in_scope(value.object); })
                    && std::ranges::all_of(request.lists, [&](const auto& value) {
                           return in_scope(value.owner) || (page_parent && value.owner.type == ObjectType::item);
                       })
                    && std::ranges::all_of(request.variables, [&](const auto& value) {
                           return in_scope(value.owner) || (page_parent && value.owner.type == ObjectType::item);
                       })
                    && std::ranges::all_of(request.information, [&](const auto& value) {
                           return in_scope(value.object) || (page_parent && value.object.type == ObjectType::item);
                       })
                    && std::ranges::all_of(request.records, [&](const auto& value) {
                           return in_scope(value.owner) || (page_parent && value.owner.type == ObjectType::item);
                       })
                    && std::ranges::all_of(request.icon_items, [&](auto item) { return root_icon(item) || page_parent; }) && std::ranges::all_of(request.inventory_pages, [&](const auto& value) {
                           return in_scope(value.owner) || (page_parent && value.owner.type == ObjectType::item);
                       })
                    && std::ranges::all_of(request.propset_fields, [&](const auto& field) { return in_scope(field.target.owner); });
                if (!allowed) { continue; }
                if (page_parent) {
                    record_container_contexts(root, peer, static_cast<size_t>(page_parent - peer.rows.data()), request.records,
                        std::span{record_parents}.first(request.records.size()), std::span{record_roots}.first(request.records.size()));
                }
                reply.status = ViewInterestStatus::stale;
                if (std::ranges::any_of(request.inspections, [](const auto& selection) { return !live(selection.object); })
                    || std::ranges::any_of(request.lists, [](const auto& selection) { return !live(selection.owner); })
                    || std::ranges::any_of(request.variables, [](const auto& selection) { return !live(selection.owner); })
                    || std::ranges::any_of(request.information, [](const auto& selected) { return !live(selected.object); })
                    || std::ranges::any_of(request.records, [](const auto& selected) { return !live(selected.owner); })
                    || std::ranges::any_of(request.inventory_pages, [](const auto& value) { return !live(value.owner); })
                    || std::ranges::any_of(request.icon_items, [](auto item) { return !live(item); })
                    || std::ranges::any_of(request.propset_fields, [](const auto& field) { return !live(field.target.owner); })) { continue; }
                reply.status = ViewInterestStatus::unavailable;
                if (request.key.kind == ViewKind::object) {
                    captured = ObjectViewSnapshot{context, scope, root.source.document, root.source.revision};
                } else if (request.key.kind == ViewKind::area) {
                    std::vector<WorkspaceAreaView> areas;
                    const WorkspaceAreaSource source{root.source.object, root.source.document, root.source.revision, request.toolset};
                    if (!capture_workspace_areas(kernel::objects(), authority.world, std::span{&source, 1}, areas, error)) {
                        LOG_F(WARNING, "Area view capture failed (document={}, area={}): {}",
                            root.source.document, root.source.object.to_ull(), error);
                        continue;
                    }
                    AreaViewSnapshot snapshot{context, std::move(areas[0].view)};
                    if (request.toolset && !authority.tile_bindings.fields().empty()) {
                        if (!current_tile_bindings(kernel::runtime(), authority.tile_bindings, error)) { continue; }
                        snapshot.tile_generation = authority.tile_bindings.generation();
                        const auto fields = authority.tile_bindings.fields();
                        snapshot.tile_fields.assign(fields.begin(), fields.end());
                    }
                    captured = std::move(snapshot);
                } else if (request.key.kind == ViewKind::inspections && !named_information(request)) {
                    InspectionViewSnapshot inspections{context, scope, {}};
                    inspections.views.resize(request.inspections.size());
                    if (!kernel::runtime().profile_object_inspections(request.inspections, inspections.views, error)) { continue; }
                    captured = std::move(inspections);
                } else if (request.key.kind == ViewKind::lists) {
                    ListViewSnapshot lists{context, scope, {}};
                    lists.pages.resize(request.lists.size());
                    if (!kernel::runtime().profile_object_lists(request.lists, lists.pages, error)
                        || !std::ranges::all_of(lists.pages, list_members)) { continue; }
                    captured = std::move(lists);
                } else if (request.key.kind == ViewKind::inventory_pages) {
                    InventoryPageSnapshot inventory{context, scope, {}};
                    if (!capture_workspace_inventory_pages(kernel::objects(), authority.world,
                            request.inventory_pages, inventory.pages, error)
                        || !validate_inventory_views(std::span{&inventory, 1}, error)) { continue; }
                    captured = std::move(inventory);
                } else if (request.key.kind == ViewKind::item_icons) {
                    ItemIconViewSnapshot icons{.context = context, .scope = scope};
                    if (!capture_workspace_item_icons(kernel::objects(), authority.world,
                            request.icon_items, request.icon_variant, icons.icons, error)
                        || !validate_item_icon_views(std::span{&icons, 1}, error)) { continue; }
                    captured = std::move(icons);
                }
            }
            if (named_information(request)) {
                reply.status = ViewInterestStatus::unavailable;
                InspectionViewSnapshot information{context, scope, {}, request.propset_generation, request.manifest_subscription};
                information.information.resize(request.information.size());
                if (!kernel::runtime().profile_information(request.information, information.information, error)) { continue; }
                captured = std::move(information);
            }
            if (request.key.kind == ViewKind::information_records) {
                reply.status = ViewInterestStatus::unavailable;
                std::array<smalls::ProfilePreviewContext, smalls::record_snapshot_batch_limit> previews;
                if (request.object != ObjectHandle{} && index < authority.previews.size()
                    && std::ranges::any_of(request.records, [&](const auto& selected) { return selected.owner == scope; })) {
                    const auto& retained = authority.previews[index];
                    if (retained.parent != ObjectHandle{}) {
                        require_with_context(retained.parent == scope && retained.sequence >= authority.roots[index].changed_sequence && retained.sequence <= authority.sequence
                                && retained.resource_generation == kernel::resman().generation() && kernel::resman().is_frozen(),
                            "Stale preview record context");
                        for (size_t r = 0; r < request.records.size(); ++r) {
                            if (request.records[r].owner == scope) {
                                previews[r] = {true, retained.total, retained.rows, retained.diagnostic};
                            }
                        }
                    }
                }
                InformationRecordsView records;
                if (!capture_workspace_information_records(authority.propset_bindings.manifest(), request, context, records, error,
                        std::span{record_parents}.first(request.records.size()), std::span{record_roots}.first(request.records.size()),
                        std::span{previews}.first(request.records.size()))) { continue; }
                captured = std::move(records);
            }
            if (request.key.kind == ViewKind::variables) {
                reply.status = ViewInterestStatus::unavailable;
                VariableViewSnapshot variables{context, scope, {}};
                variables.pages.resize(request.variables.size());
                if (!capture_scalar_variables(kernel::objects(), request.variables, variables.pages, error)
                    || !validate_variable_views(std::span{&variables, 1}, error)) { continue; }
                captured = std::move(variables);
            }
            if (request.key.kind == ViewKind::propset_baseline) {
                reply.status = ViewInterestStatus::unavailable;
                selected_propsets.reserve(request.propset_fields.size());
                for (const auto& field : request.propset_fields) {
                    selected_propsets.push_back(field.target);
                }
                std::ranges::sort(selected_propsets);
                selected_propsets.erase(std::unique(selected_propsets.begin(), selected_propsets.end()), selected_propsets.end());
                PropsetReadGrant grant;
                if (!grant_propset_fields(authority.propset_bindings, context.sequence, selected_propsets, grant, error)) { continue; }
                const PropsetCaptureRequest selection{authority.world, request.propset_generation, request.source_sequence, request.propset_fields};
                PropsetBaselineView baseline{.context = context};
                if (!capture_propset_baselines(kernel::runtime(), authority.propset_bindings, grant, std::span{&selection, 1}, context.sequence,
                        std::span{&baseline.baseline, 1}, error)) { continue; }
                baseline.baseline.catalogue_generation = catalogue_generation(authority);
                captured = std::move(baseline);
            }
            auto accepted = response(request, ViewInterestOp::accepted);
            accepted.key.context = context;
            if (manifest_request) { accepted.propset_generation = authority.propset_bindings.manifest().generation; }
            if (catalogue_request || request.key.kind == ViewKind::propset_baseline) { accepted.catalogue_generation = catalogue_generation(authority); }
            // Allocate everything that may fail before publishing the pin/row.
            ViewSubscription row{accepted, index, ViewInterestPhase::receiving, now};
            if (catalogue_request) {
                row.catalogue_client = peer.grant.catalogue_client;
                row.catalogues = peer.grant.catalogues;
            }
            row.inventory_parent = inventory_parent;
            row.observed.reserve(request.inspections.size() + request.variables.size()
                + request.information.size() + request.records.size() + request.icon_items.size());
            for (const auto& selected : request.information) {
                row.observed.push_back(selected.object);
                row.presentation_clients |= selected.client;
            }
            for (const auto& selected : request.records) {
                row.observed.push_back(selected.owner);
                row.presentation_clients |= selected.client;
            }
            row.observed.insert(row.observed.end(), request.icon_items.begin(), request.icon_items.end());
            if (const auto* inventory = std::get_if<InventoryPageSnapshot>(&captured)) {
                size_t count = row.observed.size();
                for (const auto& page : inventory->pages) {
                    count += 1 + page.items.size() + page.equipment.size();
                }
                row.observed.reserve(count);
                row.inventory_members.reserve(count - row.observed.size() - inventory->pages.size());
                for (const auto& page : inventory->pages) {
                    row.observed.push_back(page.selection.owner);
                    for (const auto& cell : page.items) {
                        row.observed.push_back(cell.item);
                        row.inventory_members.push_back({cell.item, page.selection.owner});
                    }
                    for (const auto equipped : page.equipment) {
                        if (equipped != ObjectHandle{}) {
                            row.observed.push_back(equipped);
                            row.inventory_members.push_back({equipped, page.selection.owner});
                        }
                    }
                }
                std::ranges::sort(row.observed, {}, &ObjectHandle::to_ull);
                row.observed.erase(std::unique(row.observed.begin(), row.observed.end()), row.observed.end());
            }
            for (const auto& selection : request.inspections) {
                row.observed.push_back(selection.object);
            }
            for (const auto& selection : request.variables) {
                row.observed.push_back(selection.owner);
            }
            if (const auto* lists = std::get_if<ListViewSnapshot>(&captured)) {
                size_t count = lists->pages.size();
                for (const auto& page : lists->pages) {
                    if (page.selection.surface == ObjectListSurface::store_inventory) { count += page.rows.size(); }
                }
                row.observed.reserve(count);
                row.inventory_members.reserve(count - lists->pages.size());
                for (const auto& page : lists->pages) {
                    row.observed.push_back(page.selection.owner);
                    if (page.selection.surface == ObjectListSurface::store_inventory) {
                        for (const auto& member : page.rows) {
                            row.observed.push_back(member.member);
                            row.inventory_members.push_back({member.member, page.selection.owner});
                        }
                    }
                }
                std::ranges::sort(row.observed, {}, &ObjectHandle::to_ull);
                row.observed.erase(std::unique(row.observed.begin(), row.observed.end()), row.observed.end());
            }
            std::ranges::sort(row.inventory_members, {}, inventory_member_key);
            for (size_t m = 1; m < row.inventory_members.size(); ++m) {
                const auto& prior = row.inventory_members[m - 1];
                const auto& member = row.inventory_members[m];
                ERRARE("[server/views] inventory member {} parents {} and {}", member.item.to_ull(), prior.parent.to_ull(), member.parent.to_ull());
                require_with_context(prior.item != member.item || prior.parent == member.parent, "Inventory member has conflicting parents");
            }
            row.inventory_members.erase(std::unique(row.inventory_members.begin(), row.inventory_members.end()), row.inventory_members.end());
            if (request.key.kind == ViewKind::propset_baseline) {
                row.propset_fields = std::move(selected_propsets);
                row.observed.reserve(row.propset_fields.size());
                for (const auto& field : row.propset_fields) {
                    row.observed.push_back(field.owner);
                }
                std::ranges::sort(row.observed, {}, &ObjectHandle::to_ull);
                row.observed.erase(std::unique(row.observed.begin(), row.observed.end()), row.observed.end());
            }
            peer.rows.push_back(std::move(row));
            if (!connection_request) { ++pins(authority, peer.rows.back()); }
            ++peer.next_subscription;
            snapshots[i] = std::move(captured);
            reply = std::move(accepted);
        } catch (const std::exception& ex) {
            error = error_with_context(ex.what());
            reply.status = ViewInterestStatus::unavailable;
        }
    }
    return true;
}

bool receive_view_subscriptions(ViewAuthority& authority, std::span<ViewSubscriptions> peers, std::span<const ViewTransferKey> keys, uint64_t now)
{
    if (!capacity(peers.size(), keys.size(), peers.size())) { return false; }
    for (size_t i = 0; i < peers.size(); ++i) {
        auto& peer = peers[i];
        const auto index = find(peer, keys[i]);
        if (index == peer.rows.size()) { continue; }
        auto& row = peer.rows[index];
        if (row.phase == ViewInterestPhase::receiving && keys[i] == view_subscription_transfer_key(row)
            && !stale(authority, peer, row, now)) {
            row.phase = ViewInterestPhase::installing;
            row.progress_ms = now;
        }
    }
    return true;
}

bool control_view_subscriptions(ViewAuthority& authority, std::span<ViewSubscriptions> peers,
    std::span<const ViewInterestMessage> input, std::span<ViewInterestMessage> replies, uint64_t now)
{
    if (!capacity(peers.size(), input.size(), replies.size())) { return false; }
    for (size_t i = 0; i < peers.size(); ++i) {
        auto& peer = peers[i];
        const auto& request = input[i];
        auto& reply = replies[i];
        reply = response(request, ViewInterestOp::rejected, ViewInterestStatus::invalid);
        std::string error;
        if ((request.op != ViewInterestOp::applied && request.op != ViewInterestOp::close) || !valid_view_interest(request, error)) { continue; }
        const auto index = find(peer, request.key);
        reply.status = ViewInterestStatus::stale;
        if (index == peer.rows.size()) {
            if (request.op == ViewInterestOp::close && request.key.context.world == authority.world) { reply = response(request, ViewInterestOp::closed); }
            continue;
        }
        auto& row = peer.rows[index];
        if (request.request != row.accepted.request || request.area != row.accepted.area || request.module != row.accepted.module || request.object != row.accepted.object || request.toolset != row.accepted.toolset
            || (request.key.kind != ViewKind::area_spatial_delta && request.key.kind != ViewKind::area_tile_delta && request.key.kind != ViewKind::area_membership_delta
                && (request.spatial_updates != row.accepted.spatial_updates || request.tile_updates != row.accepted.tile_updates || request.membership_updates != row.accepted.membership_updates))
            || request.propset_generation != row.accepted.propset_generation
            || request.catalogue_generation != row.accepted.catalogue_generation
            || request.manifest_subscription != row.accepted.manifest_subscription
            || request.icon_variant != row.accepted.icon_variant) { continue; }
        if (request.op == ViewInterestOp::close) {
            reply = response(request, ViewInterestOp::closed);
            erase(authority, peer, index);
        } else if (row.pending_area_sequence && request.key != view_subscription_transfer_key(row)) {
            reply.status = ViewInterestStatus::busy;
        } else if (stale(authority, peer, row, now)) {
            reply = response(request, ViewInterestOp::resync, ViewInterestStatus::stale);
            erase(authority, peer, index);
        } else if (row.phase == ViewInterestPhase::receiving) {
            reply.status = ViewInterestStatus::busy;
        } else {
            if (row.pending_area_sequence) {
                row.accepted.key.context.sequence = row.pending_area_sequence;
                row.pending_area_sequence = 0;
            }
            row.phase = ViewInterestPhase::live;
            reply = response(request, ViewInterestOp::applied);
        }
    }
    return true;
}

bool select_view_area_updates(const ViewAuthority& authority, std::span<const ViewSubscriptions> peers,
    std::span<const ViewTransferKey> installed, std::span<ViewSnapshot> output,
    std::span<ViewSpatialUpdateStatus> statuses, uint64_t now)
{
    if (!capacity(peers.size(), installed.size(), output.size()) || statuses.size() != peers.size()) { return false; }
    for (size_t i = 0; i < peers.size(); ++i) {
        statuses[i] = ViewSpatialUpdateStatus::resync;
        const auto& peer = peers[i];
        const auto index = find(peer, installed[i]);
        if (index == peer.rows.size()) { continue; }
        const auto& row = peer.rows[index];
        if (installed[i] != row.accepted.key || row.accepted.key.kind != ViewKind::area || row.phase != ViewInterestPhase::live || row.root >= authority.roots.size()
            || stale(authority, peer, row, now, true)) { continue; }
        const auto& root = authority.roots[row.root];
        if (row.accepted.key.context.sequence >= root.changed_sequence) {
            statuses[i] = ViewSpatialUpdateStatus::current;
            continue;
        }
        const auto retained = retained_area_cuts(root, row.accepted.key.context.sequence, row.accepted.tile_updates, row.accepted.membership_updates);
        if (retained.empty()) { continue; }
        try {
            const auto& cut = retained.front();
            auto context = row.accepted.key.context;
            context.sequence = cut.sequence;
            if (!cut.removed.empty() || !cut.inserted.objects.empty()) {
                AreaMembershipDelta staged{context, row.accepted.key.context.sequence, row.accepted.area, cut.removed, cut.inserted, cut.tiles};
                if (!row.accepted.toolset) { staged.inserted.toolset = {}; }
                output[i] = std::move(staged);
            } else if (!cut.tiles.empty()) {
                output[i] = AreaTileDelta{context, row.accepted.key.context.sequence, row.accepted.area, cut.tiles};
            } else {
                AreaSpatialDelta staged;
                staged.context = context;
                staged.baseline = row.accepted.key.context.sequence;
                staged.area = row.accepted.area;
                staged.objects.assign(cut.objects.begin(), cut.objects.begin() + cut.count);
                output[i] = std::move(staged);
            }
            statuses[i] = ViewSpatialUpdateStatus::ready;
        } catch (const std::exception& ex) {
            statuses[i] = ViewSpatialUpdateStatus::unavailable;
            LOG_F(WARNING, "[server/subscriptions] spatial selection world={} subscription={}: {}",
                authority.world, installed[i].context.subscription, ex.what());
        }
    }
    return true;
}

bool select_view_spatial_updates(const ViewAuthority& authority, std::span<const ViewSubscriptions> peers,
    std::span<const ViewTransferKey> installed, std::span<AreaSpatialDelta> output,
    std::span<ViewSpatialUpdateStatus> statuses, uint64_t now)
{
    if (!capacity(peers.size(), installed.size(), output.size()) || statuses.size() != peers.size()) { return false; }
    std::array<ViewSnapshot, view_batch_limit> staged;
    if (!select_view_area_updates(authority, peers, installed, std::span{staged}.first(peers.size()), statuses, now)) { return false; }
    for (size_t i = 0; i < peers.size(); ++i) {
        if (statuses[i] != ViewSpatialUpdateStatus::ready) { continue; }
        if (auto* spatial = std::get_if<AreaSpatialDelta>(&staged[i])) {
            output[i] = std::move(*spatial);
        } else {
            statuses[i] = ViewSpatialUpdateStatus::resync;
        }
    }
    return true;
}

bool begin_view_area_updates(const ViewAuthority& authority, std::span<ViewSubscriptions> peers,
    std::span<const ViewTransferKey> installed, std::span<const ViewTransferKey> pending,
    std::span<ViewSpatialUpdateStatus> statuses, uint64_t now)
{
    if (!capacity(peers.size(), installed.size(), pending.size()) || statuses.size() != peers.size()) { return false; }
    for (size_t i = 0; i < peers.size(); ++i) {
        statuses[i] = ViewSpatialUpdateStatus::resync;
        auto& peer = peers[i];
        const auto index = find(peer, installed[i]);
        if (index == peer.rows.size()) { continue; }
        auto& row = peer.rows[index];
        if (installed[i] != row.accepted.key || row.accepted.key.kind != ViewKind::area || !row.accepted.spatial_updates || row.root >= authority.roots.size()) { continue; }
        if (row.phase != ViewInterestPhase::live || row.pending_area_sequence) {
            statuses[i] = ViewSpatialUpdateStatus::busy;
            continue;
        }
        if (stale(authority, peer, row, now, true)) { continue; }
        const auto retained = retained_area_cuts(authority.roots[row.root], installed[i].context.sequence, row.accepted.tile_updates, row.accepted.membership_updates);
        if (retained.empty()) { continue; }
        auto expected = installed[i];
        expected.kind = (!retained.front().removed.empty() || !retained.front().inserted.objects.empty()) ? ViewKind::area_membership_delta : retained.front().tiles.empty() ? ViewKind::area_spatial_delta
                                                                                                                                                                             : ViewKind::area_tile_delta;
        expected.context.sequence = retained.front().sequence;
        if (pending[i] != expected) { continue; }
        row.pending_area_sequence = expected.context.sequence;
        row.update_kind = expected.kind;
        row.spatial_updates = true;
        row.phase = ViewInterestPhase::receiving;
        row.progress_ms = now;
        statuses[i] = ViewSpatialUpdateStatus::ready;
    }
    return true;
}

bool reconcile_view_subscriptions(ViewAuthority& authority, ViewSubscriptions& peer, std::span<ViewInterestMessage> replies, uint64_t now)
{
    if (replies.size() < peer.rows.size() || replies.size() > view_interest_limit) { return false; }
    for (auto& reply : replies) {
        reply = {};
    }
    size_t output = 0;
    for (size_t i = 0; i < peer.rows.size();) {
        if (stale(authority, peer, peer.rows[i], now)) {
            replies[output++] = response(peer.rows[i].accepted, ViewInterestOp::resync, ViewInterestStatus::stale);
            replies[output - 1].key = view_subscription_transfer_key(peer.rows[i]);
            if (replies[output - 1].key.kind == ViewKind::area_spatial_delta || replies[output - 1].key.kind == ViewKind::area_tile_delta || replies[output - 1].key.kind == ViewKind::area_membership_delta) {
                replies[output - 1].spatial_updates = false;
                replies[output - 1].tile_updates = false;
                replies[output - 1].membership_updates = false;
            }
            erase(authority, peer, i);
        } else {
            ++i;
        }
    }
    return true;
}

void release_view_subscriptions(ViewAuthority& authority, std::span<ViewSubscriptions> peers)
{
    for (auto& peer : peers) {
        for (const auto& row : peer.rows) {
            if (row.root != connection_root) { --pins(authority, row); }
        }
        ViewSubscriptions released;
        std::swap(peer, released);
    }
}
} // namespace nw::server
