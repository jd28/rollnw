#include "workspace_memberships.hpp"

#include "../kernel/Config.hpp"
#include "../kernel/Kernel.hpp"
#include "../objects/Area.hpp"
#include "../objects/Creature.hpp"
#include "../objects/InventoryPlacements.hpp"
#include "../objects/Item.hpp"
#include "../objects/ObjectManager.hpp"
#include "../objects/Placeable.hpp"
#include "../objects/Store.hpp"
#include "../serialization/component_propset_json.hpp"
#include "../smalls/PropsetPool.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/scope_exit.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <numeric>
#include <tuple>
#include <utility>

namespace nw::server {
bool replay_workspace_memberships(uint64_t world, const PropsetBindings& propsets, const TextBindings& texts,
    const TileBindings& tiles, PropsetVersions& primitive_versions, ObjectFieldVersions& text_versions,
    std::span<WorkspaceDocumentIdentities> identities, const WorkspaceObjectOperations& input,
    std::span<const std::string> paths, WorkspaceCheckpointSources& sources, std::string& error)
{
    ERRARE("[server/membership] cold membership replay world={} rows={}", world, input.memberships.size());
    error.clear();
    try {
        auto& objects = kernel::objects();
        auto& runtime = kernel::runtime();
        auto& strings = kernel::strings();
        require_with_context(world && !input.memberships.empty() && kernel::config().profile() && input.profile == *kernel::config().profile(),
            "Membership replay profile/world mismatch");
        const bool container_mode = input.memberships.front().collection >= WorkspaceCollection::inventory
            && input.memberships.front().collection <= WorkspaceCollection::store_weapons;
        if (container_mode) {
            const bool valid = validate_workspace_operations({&input, 1}, error);
            require_with_context(valid && input.tiles.empty(), error.empty() ? "Invalid container membership replay record" : error);
            const bool removing = input.memberships.front().before_attached;
            require_with_context(std::ranges::all_of(input.memberships, [&](const auto& row) { return row.before_attached == removing; }),
                "Mixed container membership replay directions");
            std::vector<ObjectHandle> owners(input.owners.size());
            if (!resolve_workspace_objects(objects, world, identities, input.owners, owners, error)) { return false; }
            const auto to_container_kind = [](WorkspaceCollection coll) {
                return static_cast<ContainerCollectionKind>(static_cast<uint8_t>(coll) - static_cast<uint8_t>(WorkspaceCollection::inventory));
            };
            std::vector<ObjectHandle> roots(input.memberships.size());
            bool destroy_roots = false;
            const auto cleanup = create_scope_exit([&] {
                if (destroy_roots) {
                    for (const auto root : roots) {
                        if (objects.valid(root)) { objects.destroy(root); }
                    }
                }
            });
            std::vector<std::vector<WorkspaceObjectIdentity>> candidate_bindings(input.owners.size());
            for (size_t i = 0; i < input.owners.size(); ++i) {
                const auto found = std::ranges::find(identities, input.owners[i].path, &WorkspaceDocumentIdentities::path);
                require_with_context(found != identities.end(), "Container replay document identity missing");
                candidate_bindings[i].assign(found->objects().begin(), found->objects().end());
            }
            std::vector<ContainerMembershipChange> changes;
            changes.reserve(input.memberships.size());
            if (removing) {
                for (size_t i = 0; i < input.memberships.size(); ++i) {
                    const auto& row = input.memberships[i];
                    if (!row.uuid.is_nil()) {
                        const WorkspaceObjectTarget target{input.owners[row.owner].path, row.uuid, ObjectType::item};
                        if (!resolve_workspace_objects(objects, world, identities, {&target, 1}, {&roots[i], 1}, error)) { return false; }
                        const WorkspaceGraphRoot root_desc{roots[i], 1, SerializationProfile::instance};
                        std::vector<WorkspaceGraph> graphs;
                        if (!collect_workspace_graphs(objects, world, {&root_desc, 1}, graphs, error)) { return false; }
                        std::vector<uuids::uuid> removed_uuids;
                        for (const auto& node : graphs[0].nodes) {
                            if (const auto* obj = objects.get_object_base(node.object); obj && !obj->uuid.is_nil()) {
                                removed_uuids.push_back(obj->uuid);
                            }
                        }
                        std::erase_if(candidate_bindings[row.owner], [&](const auto& entry) {
                            return std::ranges::find(removed_uuids, entry.uuid) != removed_uuids.end();
                        });
                    } else {
                        auto* owner_obj = objects.get_object_base(owners[row.owner]);
                        require_with_context(owner_obj != nullptr, "Blueprint container replay owner missing");
                        Item* found_item = nullptr;
                        if (row.collection == WorkspaceCollection::equipment) {
                            auto* creature = owner_obj->as_creature();
                            require_with_context(creature && row.equip_slot < 18, "Blueprint equipment replay slot invalid");
                            found_item = equip_item_ptr(creature->equipment.equips[row.equip_slot]);
                        } else if (row.collection == WorkspaceCollection::inventory) {
                            auto* inv = objects.components().find_inventory(*owner_obj);
                            require_with_context(inv && row.index < inv->items.size(), "Blueprint inventory replay index invalid");
                            found_item = inventory_item_ptr(inv->items[row.index]);
                        } else {
                            auto* store = owner_obj->as_store();
                            auto* store_inv = store ? objects.components().find_store_inventory(*store) : nullptr;
                            require_with_context(store_inv != nullptr, "Blueprint store replay inventory missing");
                            Inventory* inv = row.collection == WorkspaceCollection::store_armor ? &store_inv->armor
                                : row.collection == WorkspaceCollection::store_miscellaneous    ? &store_inv->miscellaneous
                                : row.collection == WorkspaceCollection::store_potions          ? &store_inv->potions
                                : row.collection == WorkspaceCollection::store_rings            ? &store_inv->rings
                                                                                                : &store_inv->weapons;
                            require_with_context(row.index < inv->items.size(), "Blueprint store replay index invalid");
                            found_item = inventory_item_ptr(inv->items[row.index]);
                        }
                        require_with_context(found_item && found_item->resref == row.ref_resref,
                            "Blueprint container replay item differs from recorded resref");
                        roots[i] = found_item->handle();
                    }
                }
                for (size_t i = input.memberships.size(); i-- > 0;) {
                    const auto& row = input.memberships[i];
                    changes.push_back({owners[row.owner], roots[i], to_container_kind(row.collection),
                        row.index, row.x, row.y, row.equip_slot, row.infinite, false});
                }
            } else {
                destroy_roots = true;
                for (size_t i = 0; i < input.memberships.size(); ++i) {
                    const auto& row = input.memberships[i];
                    if (!row.uuid.is_nil()) {
                        auto archive = nlohmann::json::parse(row.archive);
                        auto* created = objects.make<Item>();
                        require_with_context(created != nullptr, "Failed to allocate item during container replay");
                        roots[i] = created->handle();
                        const auto loaded = object_from_component_propset_json(created, archive, &runtime, SerializationProfile::instance);
                        require_with_context(bool(loaded), loaded.error);
                        require_with_context(created->instantiate(), "Replayed container item instantiation failed");
                        require_with_context(created->uuid == row.uuid, "Replayed container item UUID mismatch");
                        const WorkspaceGraphRoot root_desc{roots[i], 1, SerializationProfile::instance};
                        std::vector<WorkspaceGraph> graphs;
                        if (!collect_workspace_graphs(objects, world, {&root_desc, 1}, graphs, error)) { return false; }
                        for (const auto& node : graphs[0].nodes) {
                            const auto* obj = objects.get_object_base(node.object);
                            require_with_context(obj && !obj->uuid.is_nil(), "Replayed container descendant lacks UUID");
                            candidate_bindings[row.owner].push_back({obj->uuid, node.object});
                        }
                    } else {
                        auto* created = objects.load<Item>(row.ref_resref);
                        require_with_context(created != nullptr, "Failed to load blueprint item during container replay");
                        roots[i] = created->handle();
                    }
                    changes.push_back({owners[row.owner], roots[i], to_container_kind(row.collection),
                        row.index, row.x, row.y, row.equip_slot, row.infinite, true});
                }
                for (auto& b : candidate_bindings) {
                    std::sort(b.begin(), b.end(), [](const auto& a, const auto& c) { return a.uuid < c.uuid; });
                }
            }
            PreparedContainerMemberships native_containers;
            std::vector<ContainerMembershipChange> resolved_changes;
            if (!prepare_container_memberships(changes, kernel::services().generation(),
                    native_containers, resolved_changes, error)) { return false; }
            std::vector<WorkspaceMembershipCheckpointBindings> bindings;
            for (const auto& candidate : candidate_bindings) {
                bindings.push_back({candidate});
            }
            PreparedWorkspaceCheckpointUpdates checkpoint;
            if (!prepare_workspace_membership_checkpoints(runtime, strings, identities,
                    input, bindings, sources, checkpoint, error)) { return false; }
            require_with_context(publish_container_memberships(std::move(native_containers)),
                "Container replay publication failed; discard host");
            destroy_roots = removing;
            require_with_context(publish_workspace_checkpoint_updates(sources, std::move(checkpoint)),
                "Container replay checkpoint publication failed; discard host");
            return true;
        }
        std::vector<nlohmann::json> archives;
        if (!decode_workspace_membership_archives(input, archives, error)) { return false; }
        const bool removing = input.memberships.front().before_attached;
        require_with_context(std::ranges::all_of(input.memberships, [&](const auto& row) { return row.before_attached == removing; }),
            "Mixed membership directions require a combined native collection transaction");
        require_with_context(paths.size() == input.owners.size(), "Membership replay document count mismatch");
        std::vector<std::string> keys;
        for (const auto& path : paths) {
            const auto key = detail::workspace_path_key(path);
            require_with_context(std::ranges::find(keys, key) == keys.end()
                    && std::ranges::any_of(input.owners, [&](const auto& owner) { return owner.path == path; }),
                "Membership replay document membership mismatch");
            keys.push_back(key);
        }
        std::vector<ObjectHandle> owners(input.owners.size());
        if (!resolve_workspace_objects(objects, world, identities, input.owners, owners, error)) { return false; }
        std::vector<std::vector<WorkspaceObjectIdentity>> candidate_bindings(input.owners.size());
        for (size_t i = 0; i < input.owners.size(); ++i) {
            const auto found = std::ranges::find(identities, input.owners[i].path, &WorkspaceDocumentIdentities::path);
            require_with_context(found != identities.end(), "Membership replay document identity missing");
            candidate_bindings[i].assign(found->objects().begin(), found->objects().end());
        }
        std::vector<ObjectHandle> roots(input.memberships.size());
        bool destroy_roots = false;
        const auto cleanup = create_scope_exit([&] {
            if (destroy_roots) {
                for (const auto root : roots) {
                    objects.destroy(root);
                }
            }
        });
        std::vector<PreparedAreaMemberships> memberships;
        if (removing) {
            std::vector<WorkspaceObjectTarget> targets;
            for (const auto& row : input.memberships) {
                targets.push_back({input.owners[row.owner].path, row.uuid, row.type});
            }
            if (!resolve_workspace_objects(objects, world, identities, targets, roots, error)) { return false; }
            std::vector<WorkspaceAreaMemberArchive> expected;
            std::vector<WorkspaceAreaMemberGrant> grants;
            size_t archive_bytes = 0;
            for (size_t i = 0; i < roots.size(); ++i) {
                const auto& row = input.memberships[i];
                const detail::WorkspaceJsonMeasure measure{&archives[i], 0};
                detail::WorkspaceJsonMetrics metrics;
                if (!detail::measure_workspace_json({&measure, 1}, {&metrics, 1}, error,
                        workspace_operation_limit - archive_bytes)) { return false; }
                archive_bytes += metrics.bytes;
                // Already-durable replay starts a new live lifetime; collection
                // revisions are never restored from journal bytes.
                const auto* area = objects.get<Area>(owners[row.owner]);
                const auto collection = area_membership_index(row.type);
                require_with_context(area && collection < area_membership_types.size(), "Replay membership collection is unavailable");
                expected.push_back({roots[i], owners[row.owner], targets[i], row.collection, row.index,
                    archives[i].dump(4), area->membership_revisions[collection]});
                grants.push_back({owners[row.owner], roots[i]});
            }
            std::sort(grants.begin(), grants.end());
            PreparedWorkspaceAreaRemovals removal;
            if (!prepare_workspace_area_removals(objects, world, sources, grants, expected, removal, error)) { return false; }
            memberships = std::move(removal.memberships);
        } else {
            if (!reconstruct_workspace_memberships(objects, world, input, roots, error)) { return false; }
            destroy_roots = true;
            for (size_t i = 0; i < roots.size(); ++i) {
                const WorkspaceGraphRoot root{roots[i], 1, SerializationProfile::instance};
                std::vector<WorkspaceGraph> graphs;
                if (!collect_workspace_graphs(objects, world, {&root, 1}, graphs, error)) { return false; }
                auto& bindings = candidate_bindings[input.memberships[i].owner];
                for (const auto& node : graphs[0].nodes) {
                    bindings.push_back({objects.get_object_base(node.object)->uuid, node.object});
                }
            }
            for (auto& bindings : candidate_bindings) {
                std::sort(bindings.begin(), bindings.end(), [](const auto& a, const auto& b) { return a.uuid < b.uuid; });
            }
        }
        std::vector<WorkspaceMembershipCheckpointBindings> bindings;
        for (const auto& candidate : candidate_bindings) {
            bindings.push_back({candidate});
        }
        PreparedObjectAssignments native_tiles;
        if (!input.tiles.empty()) {
            auto removed_objects = removing ? roots : std::vector<ObjectHandle>{};
            std::sort(removed_objects.begin(), removed_objects.end());
            auto tile_input = input;
            tile_input.memberships.clear();
            tile_input.owners.clear();
            std::vector<std::string> tile_paths;
            for (auto& grid : tile_input.tile_grids) {
                const auto& owner = input.owners[grid.owner];
                auto found = std::ranges::find(tile_input.owners, owner);
                if (found == tile_input.owners.end()) {
                    grid.owner = static_cast<uint32_t>(tile_input.owners.size());
                    tile_input.owners.push_back(owner);
                    tile_paths.push_back(owner.path);
                } else {
                    grid.owner = static_cast<uint32_t>(found - tile_input.owners.begin());
                }
            }
            if (!prepare_workspace_operations(runtime, strings, propsets, texts,
                    identities, primitive_versions, text_versions, tile_input, tile_paths, native_tiles, error, &tiles, removed_objects)) { return false; }
        }
        if (!removing && !prepare_workspace_area_restorations(objects, world, identities, input, roots, memberships, error, {}, native_tiles.tile_rows())) { return false; }
        PreparedWorkspaceCheckpointUpdates checkpoint;
        if (!prepare_workspace_membership_checkpoints(runtime, strings, identities,
                input, bindings, sources, checkpoint, error)) { return false; }
        if (!input.tiles.empty()) {
            ObjectAssignmentEffects effects;
            require_with_context(publish_object_assignments(runtime, strings, primitive_versions,
                                     text_versions, std::move(native_tiles), effects),
                "Membership replay tile publication failed; discard host");
        }
        for (auto& membership : memberships) {
            if (membership.ready()) { publish_area_memberships(std::move(membership)); }
        }
        // Attached roots belong to the Area; detached roots are destroyed after
        // cache publication (or on a fenced publication failure).
        destroy_roots = removing;
        require_with_context(publish_workspace_checkpoint_updates(sources, std::move(checkpoint)),
            "Membership replay checkpoint publication failed; discard host");
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool plan_workspace_membership_retention(std::span<const WorkspaceRetainedSubtree> roots,
    std::span<const WorkspaceSubtreeReference> references, std::span<const WorkspaceRetainedSubtree> changes,
    std::span<const WorkspaceSubtreeReference> additions, std::span<const ObjectHistoryReference> retired,
    size_t other_history_bytes, WorkspaceMembershipRetentionPlan& output, std::string& error)
{
    ERRARE("[server/membership] retention roots={} references={} changes={} additions={} retired={}",
        roots.size(), references.size(), changes.size(), additions.size(), retired.size());
    error.clear();
    try {
        require_with_context(roots.size() <= object_history_owners_limit && references.size() <= object_history_owners_limit
                && changes.size() <= 128 && additions.size() <= 128 && retired.size() <= 128
                && other_history_bytes <= object_history_bytes_limit,
            "Membership retention input exceeds capacity");
        const auto valid_root = [](const auto& row) {
            require_with_context(row.root != ObjectHandle{} && row.root.type != ObjectType::invalid
                    && row.objects && row.objects <= object_history_owners_limit && row.bytes,
                "Invalid membership retention root charge");
        };
        for (size_t i = 0; i < roots.size(); ++i) {
            valid_root(roots[i]);
            require_with_context(!i || roots[i - 1].root < roots[i].root, "Retention roots must be sorted unique");
        }
        const auto valid_reference = [](const auto& row) {
            require_with_context(row.history.stream > 0 && row.history.operation > 0 && row.root != ObjectHandle{},
                "Invalid membership history dependency");
        };
        for (size_t i = 0; i < references.size(); ++i) {
            valid_reference(references[i]);
            require_with_context(!i || references[i - 1] < references[i], "Retention references must be sorted unique");
            const auto root = std::ranges::lower_bound(roots, references[i].root, {}, &WorkspaceRetainedSubtree::root);
            require_with_context(root != roots.end() && root->root == references[i].root, "Retention reference has no root");
        }
        auto expired = std::vector<ObjectHistoryReference>{retired.begin(), retired.end()};
        std::sort(expired.begin(), expired.end());
        require_with_context(std::adjacent_find(expired.begin(), expired.end()) == expired.end(), "Duplicate retired history reference");
        for (const auto& row : expired) {
            require_with_context(row.stream > 0 && row.operation > 0, "Invalid retired history reference");
        }
        WorkspaceMembershipRetentionPlan staged;
        staged.roots.assign(roots.begin(), roots.end());
        std::vector<ObjectHandle> changed;
        for (const auto& row : changes) {
            valid_root(row);
            require_with_context(std::ranges::find(changed, row.root) == changed.end(), "Duplicate retention root update");
            changed.push_back(row.root);
            const auto found = std::ranges::lower_bound(staged.roots, row.root, {}, &WorkspaceRetainedSubtree::root);
            if (found != staged.roots.end() && found->root == row.root) {
                *found = row;
            } else {
                staged.roots.insert(found, row);
            }
        }
        for (const auto& row : references) {
            if (!std::ranges::binary_search(expired, row.history)) { staged.references.push_back(row); }
        }
        for (const auto& row : additions) {
            valid_reference(row);
            require_with_context(!std::ranges::binary_search(expired, row.history), "Cannot add retired history dependency");
            staged.references.push_back(row);
        }
        std::sort(staged.references.begin(), staged.references.end());
        require_with_context(staged.references.size() <= object_history_owners_limit
                && std::adjacent_find(staged.references.begin(), staged.references.end()) == staged.references.end(),
            "Duplicate or excess retention dependencies");
        std::vector<ObjectHandle> used;
        used.reserve(staged.references.size());
        for (const auto& row : staged.references) {
            const auto found = std::ranges::lower_bound(staged.roots, row.root, {}, &WorkspaceRetainedSubtree::root);
            require_with_context(found != staged.roots.end() && found->root == row.root, "New retention reference has no root");
            used.push_back(row.root);
        }
        std::sort(used.begin(), used.end());
        for (const auto root : changed) {
            require_with_context(std::ranges::binary_search(used, root), "Updated retention root has no history dependency");
        }
        size_t destination = 0;
        for (const auto& row : staged.roots) {
            if (!std::ranges::binary_search(used, row.root)) {
                if (!row.attached) { staged.release.push_back(row.root); }
                continue;
            }
            require_with_context(row.objects <= object_history_owners_limit - staged.objects
                    && row.bytes <= object_history_bytes_limit - other_history_bytes - staged.bytes,
                "Retained subtrees exceed object/history budget");
            staged.objects += row.objects;
            staged.bytes += row.bytes;
            staged.roots[destination++] = row;
        }
        staged.roots.resize(destination);
        const auto metadata = staged.roots.capacity() * sizeof(WorkspaceRetainedSubtree)
            + staged.references.capacity() * sizeof(WorkspaceSubtreeReference)
            + staged.release.capacity() * sizeof(ObjectHandle);
        require_with_context(metadata <= object_history_bytes_limit - other_history_bytes - staged.bytes,
            "Membership retention metadata exceeds history budget");
        staged.bytes += metadata;
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

PreparedWorkspaceMembershipRetention::PreparedWorkspaceMembershipRetention(PreparedWorkspaceMembershipRetention&& other) noexcept
{ *this = std::move(other); }

PreparedWorkspaceMembershipRetention& PreparedWorkspaceMembershipRetention::operator=(PreparedWorkspaceMembershipRetention&& other) noexcept
{
    if (this != &other) {
        owner_ = std::exchange(other.owner_, nullptr);
        objects_ = std::exchange(other.objects_, nullptr);
        serial_ = other.serial_;
        next_ = std::move(other.next_);
    }
    return *this;
}

bool prepare_workspace_membership_retentions(ObjectManager& objects, const WorkspaceMembershipRetention& owner,
    std::span<const WorkspaceRetainedSubtree> changes, std::span<const WorkspaceSubtreeReference> additions,
    std::span<const ObjectHistoryReference> retired, size_t other_history_bytes,
    PreparedWorkspaceMembershipRetention& output, std::string& error)
{
    ERRARE("[server/membership] prepare live retention serial={} changes={} retired={}", owner.serial_, changes.size(), retired.size());
    error.clear();
    try {
        require_with_context((!owner.objects_ || owner.objects_ == &objects) && owner.data_.release.empty()
                && owner.serial_ < UINT64_MAX,
            "Retention owner is stale or requires recovery");
        require_with_context(changes.size() <= 128 && additions.size() <= 128 && retired.size() <= 128,
            "Retention preparation exceeds batch capacity");
        for (const auto& row : changes) {
            require_with_context(objects.valid(row.root), "Retention change requires a live subtree root");
        }
        PreparedWorkspaceMembershipRetention staged;
        if (!plan_workspace_membership_retention(owner.data_.roots, owner.data_.references, changes,
                additions, retired, other_history_bytes, staged.next_, error)) { return false; }
        staged.owner_ = &owner;
        staged.objects_ = &objects;
        staged.serial_ = owner.serial_;
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_workspace_membership_retentions(WorkspaceMembershipRetention& owner,
    PreparedWorkspaceMembershipRetention&& prepared, std::string& error)
{
    ERRARE("[server/membership] publish live retention serial={}", owner.serial_);
    error.clear();
    try {
        require_with_context(prepared.owner_ == &owner && prepared.objects_ && prepared.serial_ == owner.serial_,
            "Retention publication is stale or consumed");
        owner.objects_ = prepared.objects_;
        owner.data_ = std::move(prepared.next_);
        ++owner.serial_;
        prepared.owner_ = nullptr;
        prepared.objects_ = nullptr;
        for (const auto root : owner.data_.release) {
            owner.objects_->destroy(root);
        }
        owner.data_.release.clear();
        if (owner.data_.roots.empty()) { owner.data_ = {}; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool release_workspace_membership_retentions(ObjectManager& objects, WorkspaceMembershipRetention& owner, std::string& error)
{
    ERRARE("[server/membership] close live retention roots={}", owner.data_.roots.size());
    error.clear();
    try {
        require_with_context((!owner.objects_ || owner.objects_ == &objects) && owner.data_.release.empty()
                && owner.serial_ < UINT64_MAX,
            "Retention owner is stale or requires recovery");
        std::vector<ObjectHandle> detached;
        detached.reserve(owner.data_.roots.size());
        for (const auto& row : owner.data_.roots) {
            if (!row.attached) { detached.push_back(row.root); }
        }
        // Invalidate every outstanding preparation before invoking destruction callbacks.
        ++owner.serial_;
        owner.data_.release = std::move(detached);
        for (const auto root : owner.data_.release) {
            objects.destroy(root);
        }
        owner.data_ = {};
        owner.objects_ = nullptr;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool measure_workspace_subtrees(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceSubtreeChargeSource> input,
    std::vector<WorkspaceRetainedSubtree>& roots, std::vector<ObjectHandle>& descendants, std::string& error)
{
    ERRARE("[server/membership] measure world={} roots={}", world, input.size());
    error.clear();
    try {
        require_with_context(&objects == &kernel::objects() && world && input.size() <= 128,
            "Invalid subtree measurement context or batch");
        std::vector<WorkspaceRetainedSubtree> retained;
        auto& runtime = kernel::runtime();
        std::vector<ObjectHandle> all_handles;
        size_t retained_bytes = 0;
        std::array<ObjectHandle, 128> handles{};
        std::array<ObjectType, 128> types{};
        std::array<uint32_t, 128> layouts{};
        std::array<size_t, 128> native_bytes{};
        std::array<smalls::ObjectValueStorage, 128> vm_bytes{};
        for (const auto& archive : input) {
            const WorkspaceGraphRoot root{archive.root, 1, SerializationProfile::instance};
            std::vector<WorkspaceGraph> graphs;
            const bool collected = collect_workspace_graphs(objects, world, {&root, 1}, graphs, error);
            require_with_context(collected, error);
            const auto& nodes = graphs.front().nodes;
            require_with_context(nodes.size() <= workspace_binding_limit - all_handles.size(),
                "Retained subtree object limit exceeded");
            WorkspaceRetainedSubtree charge{archive.root, static_cast<uint32_t>(nodes.size()), 0, archive.attached};
            auto add = [&](size_t added_bytes) {
                require_with_context(added_bytes <= object_history_bytes_limit - retained_bytes,
                    "Retained subtree byte limit exceeded");
                retained_bytes += added_bytes;
                charge.bytes += added_bytes;
            };
            add(archive.archive_bytes);
            for (size_t first = 0; first < nodes.size(); first += handles.size()) {
                const auto count = std::min(handles.size(), nodes.size() - first);
                for (size_t i = 0; i < count; ++i) {
                    handles[i] = nodes[first + i].object;
                    types[i] = handles[i].type;
                    all_handles.push_back(handles[i]);
                }
                const bool measured_layouts = measure_workspace_object_layouts(runtime, std::span{types}.first(count),
                    std::span{layouts}.first(count), error);
                require_with_context(measured_layouts, error);
                const bool measured_native = measure_workspace_native_storage(objects, std::span{handles}.first(count),
                    std::span{native_bytes}.first(count), error);
                require_with_context(measured_native, error);
                require_with_context(runtime.propsets_ && runtime.propsets_->measure_object_storage(runtime, std::span{handles}.first(count), std::span{vm_bytes}.first(count)),
                    "Invalid retained propset storage");
                for (size_t i = 0; i < count; ++i) {
                    add(layouts[i]);
                    add(native_bytes[i]);
                    add(vm_bytes[i].bytes);
                }
            }
            retained.push_back(charge);
        }
        std::ranges::sort(all_handles);
        require_with_context(std::adjacent_find(all_handles.begin(), all_handles.end()) == all_handles.end(),
            "Retained subtrees overlap");

        std::ranges::sort(retained, {}, &WorkspaceRetainedSubtree::root);
        roots = std::move(retained);
        descendants = std::move(all_handles);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_area_removals(ObjectManager& objects, uint64_t world,
    const WorkspaceCheckpointSources& sources, std::span<const WorkspaceAreaMemberGrant> grants,
    std::span<const WorkspaceAreaMemberArchive> expected,
    PreparedWorkspaceAreaRemovals& output, std::string& error, AdmissionFailure* failure)
{
    ERRARE("[server/membership] remove world={} grants={} members={}", world, grants.size(), expected.size());
    auto reason = AdmissionFailure::unavailable;
    error.clear();
    try {
        require_with_context(grants.size() <= workspace_identity_requests_limit,
            "Membership grant table exceeds limit");
        for (size_t i = 0; i < grants.size(); ++i) {
            require_with_context(grants[i].area.type == ObjectType::area
                    && grants[i].object.type != ObjectType::invalid
                    && (!i || grants[i - 1] < grants[i]),
                "Membership grants must be sorted unique Area/child pairs");
        }
        reason = AdmissionFailure::rejected;
        require_with_context(!expected.empty() && expected.size() <= workspace_identity_requests_limit,
            "Membership removal requires 1..128 captured roots");
        size_t bytes = 0;
        std::vector<ObjectHandle> selected;
        selected.reserve(expected.size());
        for (const auto& row : expected) {
            ERRARE("[server/membership] area={} child={} index={}", row.area.to_ull(), row.object.to_ull(), row.index);
            reason = AdmissionFailure::rejected;
            require_with_context(std::ranges::binary_search(grants, WorkspaceAreaMemberGrant{row.area, row.object}),
                "Membership removal is not granted");
            require_with_context(!row.bytes.empty() && row.bytes.size() <= workspace_operation_limit - bytes,
                "Membership archives exceed operation payload limit");
            bytes += row.bytes.size();
            reason = AdmissionFailure::conflict;
            require_with_context(objects.valid(row.area) && objects.valid(row.object), "Membership target is stale");
            selected.push_back(row.object);
        }
        auto unique = selected;
        std::sort(unique.begin(), unique.end());
        reason = AdmissionFailure::rejected;
        require_with_context(std::adjacent_find(unique.begin(), unique.end()) == unique.end(), "Duplicate membership removal");
        PreparedWorkspaceAreaRemovals staged;
        reason = AdmissionFailure::unavailable;
        const bool captured = capture_workspace_area_members(objects, world, sources, selected, staged.archives, error);
        require_with_context(captured, error);
        reason = AdmissionFailure::conflict;
        require_with_context(std::ranges::equal(expected, staged.archives), "Captured membership or authored subtree changed");
        // Charge the exact live subtrees while the accepted archive and native
        // ownership are stable. Shared service pools are not root-owned storage.
        reason = AdmissionFailure::capacity;
        std::vector<WorkspaceSubtreeChargeSource> charges;
        for (const auto& archive : staged.archives) {
            charges.push_back({archive.object, archive.bytes.capacity() + 1, false});
        }
        const bool measured = measure_workspace_subtrees(objects, world, charges, staged.retained, staged.detached, error);
        require_with_context(measured, error);
        std::vector<uint32_t> order(expected.size());
        std::iota(order.begin(), order.end(), 0u);
        std::ranges::sort(order, {}, [&](uint32_t i) {
            const auto& row = expected[i];
            return std::tuple{row.area, row.object.type, row.index};
        });
        staged.memberships.reserve(std::min(expected.size(), workspace_file_limit));
        std::vector<AreaMembershipRow> rows;
        rows.reserve(expected.size());
        for (size_t first = 0; first < order.size();) {
            reason = AdmissionFailure::capacity;
            require_with_context(staged.memberships.size() < workspace_file_limit, "Membership removal exceeds 16 Areas");
            const auto owner = expected[order[first]].area;
            size_t last = first;
            rows.clear();
            while (last < order.size() && expected[order[last]].area == owner) {
                const auto& row = expected[order[last++]];
                rows.push_back({row.object, row.index});
            }
            auto* area = objects.get<Area>(owner);
            reason = AdmissionFailure::conflict;
            require_with_context(area, "Membership Area disappeared");
            PreparedAreaMemberships native;
            FieldEditFailure native_failure = FieldEditFailure::unavailable;
            const bool prepared = prepare_area_memberships(objects, *area, rows, false, native, error, &native_failure);
            reason = classify_field_edit_failure(native_failure);
            require_with_context(prepared, error);
            staged.memberships.push_back(std::move(native));
            first = last;
        }
        output = std::move(staged);
        if (failure) { *failure = AdmissionFailure::none; }
        return true;
    } catch (const std::bad_alloc& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = AdmissionFailure::unavailable; }
        return false;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = reason; }
        return false;
    }
}
bool build_workspace_removal_operations(const PreparedWorkspaceAreaRemovals& prepared,
    const WorkspaceObjectOperations& tiles, WorkspaceObjectOperations& output, std::string& error)
{
    ERRARE("[server/membership] record archives={} Areas={} tiles={}",
        prepared.archives.size(), prepared.memberships.size(), tiles.tiles.size());
    error.clear();
    try {
        const auto& profile = kernel::config().profile();
        require_with_context(profile && tiles.profile == *profile, "Removal record profile differs from the active profile");
        require_with_context(!prepared.archives.empty() && prepared.archives.size() <= workspace_identity_requests_limit
                && !prepared.memberships.empty() && prepared.memberships.size() <= workspace_file_limit
                && std::ranges::all_of(prepared.memberships, [](const auto& native) { return native.ready(); }),
            "Removal record requires a ready membership preparation");
        require_with_context(tiles.memberships.empty() && tiles.primitives.empty() && tiles.primitive_fields.empty()
                && tiles.text_fields.empty() && tiles.localized.empty() && tiles.strrefs.empty() && tiles.strings.empty()
                && tiles.spatial.empty() && tiles.spawns.empty() && tiles.variables.empty() && tiles.placements.empty()
                && tiles.placement_items.empty() && tiles.elements.empty() && tiles.before.integers.empty()
                && tiles.before.reals.empty() && tiles.before.booleans.empty() && tiles.after.integers.empty()
                && tiles.after.reals.empty() && tiles.after.booleans.empty(),
            "Removal record can only combine with tile operations");
        if (tiles.tiles.empty()) {
            require_with_context(tiles.owners.empty() && tiles.tile_fields.empty() && tiles.tile_grids.empty(),
                "Removal-only record requires profile metadata without unused tables");
        } else {
            const bool valid = validate_workspace_operations({&tiles, 1}, error);
            require_with_context(valid, error);
        }
        WorkspaceObjectOperations staged = tiles;
        staged.memberships.reserve(prepared.archives.size());
        for (const auto& archive : prepared.archives) {
            ERRARE("[server/membership] record child={} path='{}' index={}",
                archive.object.to_ull(), std::string_view{archive.target.path}, archive.index);
            const WorkspaceObjectTarget parent{archive.target.path, {}, ObjectType::area};
            auto owner = std::ranges::find(staged.owners, parent);
            uint32_t index = static_cast<uint32_t>(owner - staged.owners.begin());
            if (owner == staged.owners.end()) {
                require_with_context(staged.owners.size() < workspace_file_limit, "Removal record exceeds 16 Area roots");
                staged.owners.push_back(parent);
            }
            staged.memberships.push_back({index, archive.target.uuid, archive.target.type,
                archive.collection, archive.index, true, archive.bytes});
        }
        std::ranges::sort(staged.memberships, {}, [](const auto& row) {
            return std::tie(row.owner, row.collection, row.index);
        });
        const bool valid = validate_workspace_operations({&staged, 1}, error);
        require_with_context(valid, error);
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool decode_workspace_membership_archives(const WorkspaceObjectOperations& input,
    std::vector<nlohmann::json>& output, std::string& error)
{
    ERRARE("[server/membership] decode archives={}", input.memberships.size());
    error.clear();
    try {
        const bool valid = validate_workspace_operations({&input, 1}, error);
        require_with_context(valid, error);
        require_with_context(!input.memberships.empty(), "Missing membership archives");
        using Json = nlohmann::json;
        size_t events = 0;
        std::vector<Json> staged;
        staged.reserve(input.memberships.size());
        for (size_t i = 0; i < input.memberships.size(); ++i) {
            ERRARE("[server/membership] archive row={} bytes={}", i, input.memberships[i].archive.size());
            staged.push_back(Json::parse(input.memberships[i].archive, [&](int depth, Json::parse_event_t, Json&) {
                require_with_context(depth <= 256 && events < workspace_blueprint_entries_limit,
                    "Membership archive JSON complexity exceeded");
                ++events;
                return true;
            }));
        }
        std::vector<WorkspaceInstanceSource> sources;
        sources.reserve(staged.size());
        for (size_t i = 0; i < staged.size(); ++i) {
            sources.push_back({&staged[i], input.memberships[i].type});
        }
        std::vector<std::vector<uuids::uuid>> identities(staged.size());
        const bool checked = read_workspace_instance_identities(sources, identities, error);
        require_with_context(checked, error);
        std::vector<std::pair<uint32_t, uuids::uuid>> unique;
        for (size_t i = 0; i < identities.size(); ++i) {
            const auto& row = input.memberships[i];
            require_with_context(!identities[i].empty() && identities[i].front() == row.uuid,
                "Membership archive root UUID differs from durable target");
            for (const auto uuid : identities[i]) {
                unique.emplace_back(row.owner, uuid);
            }
        }
        std::sort(unique.begin(), unique.end());
        require_with_context(std::adjacent_find(unique.begin(), unique.end()) == unique.end(),
            "Membership archives share a descendant UUID in one document");
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool reconstruct_workspace_memberships(ObjectManager& objects, uint64_t world,
    const WorkspaceObjectOperations& input, std::span<ObjectHandle> output, std::string& error)
{
    ERRARE("[server/membership] reconstruct world={} roots={}", world, input.memberships.size());
    error.clear();
    std::vector<ObjectHandle> staged;
    const auto rollback = create_scope_exit([&] {
        for (auto it = staged.rbegin(); it != staged.rend(); ++it) {
            objects.destroy(*it);
        }
    });
    try {
        require_with_context(world && &objects == &kernel::objects()
                && input.profile == *kernel::config().profile()
                && output.size() == input.memberships.size(),
            "Invalid membership reconstruction context");
        require_with_context(std::ranges::all_of(input.memberships, [](const auto& row) { return !row.before_attached; }),
            "Reconstruction requires restoration rows");
        std::vector<nlohmann::json> archives;
        const bool decoded = decode_workspace_membership_archives(input, archives, error);
        require_with_context(decoded, error);
        staged.reserve(archives.size());
        for (size_t i = 0; i < archives.size(); ++i) {
            ERRARE("[server/membership] reconstruct row={} owner={} collection={} index={}",
                i, input.memberships[i].owner, int(input.memberships[i].collection), input.memberships[i].index);
            // Track allocation before propset initialization can throw, matching
            // catalog blueprint staging. Nested instance loading owns descendants.
            auto* object = objects.objects_array_.alloc(input.memberships[i].type);
            require_with_context(object, "Cannot allocate restored object");
            staged.push_back(object->handle());
            objects.initialize_new_object(object);
            const auto loaded = object_from_component_propset_json(object, archives[i],
                &kernel::runtime(), SerializationProfile::instance);
            require_with_context(bool(loaded), loaded.error);
            require_with_context(object->instantiate(), "Restored object instantiation failed");
            if (object->tag) { objects.object_tag_map_.insert({object->tag, object->handle()}); }
            const WorkspaceGraphRoot root{object->handle(), 1, SerializationProfile::instance};
            std::vector<WorkspaceGraph> graphs;
            const bool collected = collect_workspace_graphs(objects, world, {&root, 1}, graphs, error);
            require_with_context(collected, error);
            std::vector<nlohmann::json*> values;
            const bool matched = detail::collect_workspace_snapshot_objects(world, graphs[0], archives[i], values, error);
            require_with_context(matched, error);
            for (size_t n = 0; n < values.size(); ++n) {
                const auto uuid = uuids::uuid::from_string(values[n]->at("object").at("uuid").get_ref<const std::string&>());
                const auto* native = objects.get_object_base(graphs[0].nodes[n].object);
                require_with_context(uuid && native && native->uuid == *uuid,
                    "Restored object UUID differs from archive");
            }
        }
        std::copy(staged.begin(), staged.end(), output.begin());
        staged.clear(); // Ownership transferred only after the entire batch passed.
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_area_restorations(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceDocumentIdentities> identities, const WorkspaceObjectOperations& input,
    std::span<const ObjectHandle> roots, std::vector<PreparedAreaMemberships>& output,
    std::string& error, std::span<std::vector<WorkspaceObjectIdentity>> bindings,
    std::span<const AreaTileFieldRow> tiles, AdmissionFailure* failure)
{
    ERRARE("[server/membership] prepare restorations world={} roots={}", world, roots.size());
    error.clear();
    if (failure) { *failure = AdmissionFailure::unavailable; }
    try {
        require_with_context(&objects == &kernel::objects() && input.profile == *kernel::config().profile()
                && roots.size() == input.memberships.size()
                && std::ranges::all_of(input.memberships, [](const auto& row) { return !row.before_attached; }),
            "Restoration roots must align with restoration-only rows");
        require_with_context(bindings.empty() || bindings.size() == input.owners.size(), "Restoration binding output size mismatch");
        std::vector<std::vector<WorkspaceObjectIdentity>> candidate(bindings.size());
        std::vector<nlohmann::json> archives;
        const bool decoded = decode_workspace_membership_archives(input, archives, error);
        require_with_context(decoded, error);
        std::vector<ObjectHandle> areas(input.owners.size());
        const bool resolved = resolve_workspace_objects(objects, world, identities, input.owners, areas, error);
        require_with_context(resolved, error);
        std::vector<WorkspaceGraphRoot> area_roots;
        for (size_t i = 0; i < areas.size(); ++i) {
            area_roots.push_back({areas[i], static_cast<uint32_t>(i + 1), SerializationProfile::instance});
        }
        std::vector<WorkspaceGraph> destinations;
        const bool collected = collect_workspace_graphs(objects, world, area_roots, destinations, error);
        require_with_context(collected, error);
        std::vector<std::pair<uint32_t, uuids::uuid>> occupied;
        size_t nodes = 0;
        std::vector<ObjectHandle> handles;
        for (size_t i = 0; i < destinations.size(); ++i) {
            nodes += destinations[i].nodes.size();
            for (const auto& row : destinations[i].nodes) {
                handles.push_back(row.object);
            }
            for (size_t n = 1; n < destinations[i].nodes.size(); ++n) {
                const auto* native = objects.get_object_base(destinations[i].nodes[n].object);
                require_with_context(native && !native->uuid.is_nil(), "Destination descendant has no persistent UUID");
                occupied.emplace_back(static_cast<uint32_t>(i), native->uuid);
                if (!bindings.empty()) { candidate[i].push_back({native->uuid, native->handle()}); }
            }
        }
        std::vector<std::vector<AreaMembershipRow>> rows(areas.size());
        for (size_t i = 0; i < roots.size(); ++i) {
            const auto& member = input.memberships[i];
            ERRARE("[server/membership] restoration row={} owner={} root={}", i, member.owner, roots[i].to_ull());
            require_with_context(roots[i].type == member.type, "Restored root type mismatch");
            const WorkspaceGraphRoot root{roots[i], 1, SerializationProfile::instance};
            std::vector<WorkspaceGraph> graph;
            const bool collected_root = collect_workspace_graphs(objects, world, {&root, 1}, graph, error);
            require_with_context(collected_root, error);
            require_with_context(graph[0].nodes.size() <= workspace_binding_limit - nodes,
                "Restored Area ownership exceeds object capacity");
            nodes += graph[0].nodes.size();
            for (const auto& row : graph[0].nodes) {
                handles.push_back(row.object);
            }
            std::vector<nlohmann::json*> values;
            const bool matched = detail::collect_workspace_snapshot_objects(world, graph[0], archives[i], values, error);
            require_with_context(matched, error);
            for (size_t n = 0; n < values.size(); ++n) {
                const auto uuid = uuids::uuid::from_string(values[n]->at("object").at("uuid").get_ref<const std::string&>());
                const auto* native = objects.get_object_base(graph[0].nodes[n].object);
                require_with_context(uuid && native && native->uuid == *uuid, "Restored descendant UUID changed");
                occupied.emplace_back(member.owner, *uuid);
                if (!bindings.empty()) { candidate[member.owner].push_back({*uuid, native->handle()}); }
            }
            rows[member.owner].push_back({roots[i], member.index});
        }
        std::sort(handles.begin(), handles.end());
        require_with_context(std::adjacent_find(handles.begin(), handles.end()) == handles.end(),
            "Restoration shares live ownership with another root");
        std::sort(occupied.begin(), occupied.end());
        require_with_context(std::adjacent_find(occupied.begin(), occupied.end()) == occupied.end(),
            "Restoration UUID collides within destination document");
        require_with_context(tiles.size() <= area_tile_fields_limit, "Restoration tile rows exceed capacity");
        for (const auto& tile : tiles) {
            require_with_context(std::ranges::find(areas, tile.owner) != areas.end(), "Restoration tile owner is not affected");
        }
        std::vector<PreparedAreaMemberships> staged(areas.size());
        for (size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].empty()) { continue; }
            std::ranges::sort(rows[i], {}, [](const auto& row) { return std::tuple{row.object.type, row.index}; });
            auto* area = objects.get<Area>(areas[i]);
            require_with_context(area, "Restoration destination is not a live Area");
            const bool prepared = prepare_area_memberships(objects, *area, rows[i], true, staged[i], error);
            require_with_context(prepared, error);
            std::vector<ObjectHandle> inserted;
            for (const auto& row : rows[i]) {
                inserted.push_back(row.object);
            }
            std::vector<AreaTileFieldRow> candidate_tiles;
            for (const auto& tile : tiles) {
                if (tile.owner == areas[i]) { candidate_tiles.push_back(tile); }
            }
            smalls::ProfileValidationStatus status;
            if (!kernel::runtime().profile_validate_area_insertions(areas[i], inserted, candidate_tiles, error, &status)) {
                if (failure) {
                    *failure = status == smalls::ProfileValidationStatus::rejected ? AdmissionFailure::rejected
                        : status == smalls::ProfileValidationStatus::conflict      ? AdmissionFailure::conflict
                                                                                   : AdmissionFailure::unavailable;
                }
                return false;
            }
        }
        for (auto& candidate_rows : candidate) {
            std::ranges::sort(candidate_rows, [](const auto& a, const auto& b) { return a.uuid < b.uuid; });
        }
        for (size_t i = 0; i < bindings.size(); ++i) {
            bindings[i] = std::move(candidate[i]);
        }
        output = std::move(staged);
        if (failure) { *failure = AdmissionFailure::none; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_membership_collections(const WorkspaceObjectOperations& input,
    std::span<const WorkspaceMembershipCollectionSource> sources,
    std::vector<WorkspaceMembershipCollectionUpdate>& output, std::string& error)
{
    ERRARE("[server/membership] prepare collections={}", sources.size());
    error.clear();
    try {
        std::vector<nlohmann::json> archives;
        const bool decoded = decode_workspace_membership_archives(input, archives, error);
        require_with_context(decoded, error);
        require_with_context(!sources.empty() && sources.size() <= input.memberships.size(),
            "Invalid affected membership collection count");
        std::vector<detail::WorkspaceJsonMeasure> measures;
        measures.reserve(sources.size());
        for (size_t i = 0; i < sources.size(); ++i) {
            const auto& source = sources[i];
            require_with_context(source.values && source.values->is_array()
                    && (!i || std::tuple{sources[i - 1].owner, sources[i - 1].collection} < std::tuple{source.owner, source.collection}),
                "Membership sources must be sorted unique arrays");
            measures.push_back({source.values, 1});
        }
        std::vector<detail::WorkspaceJsonMetrics> before(sources.size()), after(sources.size());
        const bool measured = detail::measure_workspace_json(measures, before, error);
        require_with_context(measured, error);
        std::vector<WorkspaceMembershipCollectionUpdate> staged;
        staged.reserve(sources.size());
        size_t first = 0;
        for (size_t c = 0; c < sources.size(); ++c) {
            const auto& source = sources[c];
            ERRARE("[server/membership] collection owner={} kind={}", source.owner, int(source.collection));
            require_with_context(first < input.memberships.size()
                    && input.memberships[first].owner == source.owner
                    && input.memberships[first].collection == source.collection,
                "Membership source does not match affected collection");
            size_t last = first;
            while (last < input.memberships.size() && input.memberships[last].owner == source.owner
                && input.memberships[last].collection == source.collection) {
                ++last;
            }
            auto& update = staged.emplace_back();
            update.owner = source.owner;
            update.collection = source.collection;
            update.before = before[c];
            update.values = *source.values;
            // Original removal indices remain valid when processed backwards.
            for (size_t i = last; i-- > first;) {
                const auto& row = input.memberships[i];
                if (!row.before_attached) { continue; }
                require_with_context(row.index < update.values.size() && update.values[row.index] == archives[i],
                    "Removed authored subtree differs from captured archive");
                update.values.erase(update.values.begin() + row.index);
            }
            for (size_t i = first; i < last; ++i) {
                const auto& row = input.memberships[i];
                if (row.before_attached) { continue; }
                require_with_context(row.index <= update.values.size(), "Restoration source index is out of range");
                update.values.insert(update.values.begin() + row.index, std::move(archives[i]));
            }
            measures[c] = {&update.values, 1};
            first = last;
        }
        require_with_context(first == input.memberships.size(), "Missing affected membership collection source");
        const bool measured_after = detail::measure_workspace_json(measures, after, error);
        require_with_context(measured_after, error);
        for (size_t i = 0; i < staged.size(); ++i) {
            staged[i].after = after[i];
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server
