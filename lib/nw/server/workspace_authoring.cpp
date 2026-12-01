#include "workspace_authoring.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/Creature.hpp"
#include "../objects/Item.hpp"
#include "../objects/Module.hpp"
#include "../objects/ObjectManager.hpp"
#include "../objects/Store.hpp"
#include "../objects/equipment_changes.hpp"
#include "../resources/ResourceManager.hpp"
#include "../resources/StaticDirectory.hpp"
#include "../serialization/component_propset_json.hpp"
#include "../smalls/Array.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/platform.hpp"
#include "../util/scope_exit.hpp"
#include "../util/utf8.hpp"
#include "transport_gns.hpp"
#include "view_membership_updates.hpp"
#include "workspace_checkpoints.hpp"
#include "workspace_duplicates.hpp"
#include "workspace_files.hpp"
#include "workspace_history.hpp"
#include "workspace_memberships.hpp"

#include <algorithm>
#include <chrono>
#include <numeric>
#include <optional>
#include <tuple>
#include <type_traits>

namespace nw::server {
namespace {
namespace fs = std::filesystem;

int64_t now_seconds()
{
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

bool prepare_resource_archives(WorkspaceAuthoring& owner, uint64_t world, uint64_t generation,
    std::span<const Resource> input, std::span<nlohmann::json> output, std::span<ObjectType> types,
    WorkspacePlacementSourceCuts& comparison, std::string& error);

bool can_equip_item_policy(ObjectHandle item, EquipIndex slot)
{
    auto& rt = kernel::runtime();
    if (!rt.get_module("nwn1.item")) { return true; }
    auto obj = smalls::Value::make_object(item);
    obj.type_id = rt.object_subtype_for_tag(item.type);
    Vector<smalls::Value> args;
    args.push_back(obj);
    args.push_back(smalls::Value::make_int(static_cast<int32_t>(slot)));
    const auto result = rt.execute_script("nwn1.item", "can_equip_item_for_authoring", args);
    return result.ok() && result.value.type_id == rt.bool_type() && result.value.data.bval;
}

bool publish_equipment_policy_effects(std::span<const PlacementAssignmentEffect> placements, std::string& error)
{
    auto& rt = kernel::runtime();
    if (!rt.get_module("nwn1.item")) { return true; }
    std::vector<ObjectHandle> creatures;
    for (const auto& row : placements) {
        if ((row.expected.equipped() || row.desired.equipped())
            && std::ranges::find(creatures, row.target.owner) == creatures.end()) {
            creatures.push_back(row.target.owner);
        }
    }
    if (creatures.empty()) { return true; }
    const auto type = rt.type_id("core.item.EquipmentChange");
    if (type == smalls::invalid_type_id) {
        error = "Equipment policy publication missing core.item.EquipmentChange type";
        return false;
    }
    for (const auto creature : creatures) {
        std::array<EquipmentChange, 18> slot_changes{};
        std::array<bool, 18> slot_used{};
        for (const auto& row : placements) {
            if (row.target.owner != creature) { continue; }
            if (row.expected.equipped()) {
                const auto s = row.expected.equip_slot;
                slot_changes[s].slot = static_cast<int32_t>(s);
                slot_changes[s].before = row.target.item;
                slot_used[s] = true;
            }
            if (row.desired.equipped()) {
                const auto s = row.desired.equip_slot;
                slot_changes[s].slot = static_cast<int32_t>(s);
                slot_changes[s].after = row.target.item;
                slot_used[s] = true;
            }
        }
        std::vector<EquipmentChange> changes;
        for (size_t s = 0; s < 18; ++s) {
            if (slot_used[s] && slot_changes[s].before != slot_changes[s].after) {
                changes.push_back(slot_changes[s]);
            }
        }
        if (changes.empty()) { continue; }
        const auto array_ptr = rt.create_array_typed(type, changes.size());
        auto* array = rt.get_array_typed(array_ptr);
        if (!array) {
            error = "Equipment policy publication failed to allocate EquipmentChange array";
            return false;
        }
        const auto array_val = smalls::Value::make_heap(array_ptr, rt.heap_.get_header(array_ptr)->type_id);
        smalls::Runtime::ScopedRoots roots{rt, 1};
        roots.add(array_val);
        for (const auto& change : changes) {
            array->append_value(smalls::detail::make_value(&rt, change), rt);
        }
        auto actor = smalls::Value::make_object(creature);
        actor.type_id = rt.object_subtype_for_tag(creature.type);
        Vector<smalls::Value> args;
        args.push_back(actor);
        args.push_back(array_val);
        args.push_back(smalls::Value::make_bool(true));
        const auto result = rt.execute_script("nwn1.item", "publish_equipment_changes", args);
        if (!result.ok()) {
            error = "Equipment policy publication script failed";
            if (!result.error_message.empty()) {
                error += ": ";
                error += result.error_message;
            }
            return false;
        }
    }
    return true;
}

std::vector<ObjectHandle> changed_owners(const ObjectAssignmentEffects& effects)
{
    std::vector<ObjectHandle> result;
    for (const auto& row : effects.records.fields) {
        result.push_back(row.target.owner);
    }
    for (const auto& row : effects.arrays.fields) {
        result.push_back(row.target.owner);
    }
    for (const auto& row : effects.propsets.fields) {
        result.push_back(row.target.owner);
    }
    for (const auto& row : effects.localized) {
        result.push_back(row.target.owner);
    }
    for (const auto& row : effects.strrefs) {
        result.push_back(row.target.owner);
    }
    for (const auto& row : effects.strings) {
        result.push_back(row.target.owner);
    }
    for (const auto& row : effects.spatial) {
        result.push_back(row.target.owner);
    }
    for (const auto& row : effects.spawns) {
        result.push_back(row.target);
    }
    for (const auto& row : effects.variables) {
        result.push_back(row.owner);
    }
    for (const auto& row : effects.placements) {
        result.push_back(row.target.owner);
    }
    for (const auto& row : effects.tiles.fields) {
        result.push_back(row.target.owner);
    }
    std::ranges::sort(result);
    result.erase(std::unique(result.begin(), result.end()), result.end());
    require_with_context(result.size() <= 16, "Workspace edit affects more than 16 owners");
    return result;
}

bool includes(const WorkspaceDocumentIdentities& document, ObjectHandle object)
{
    if (document.root() == object) { return true; }
    const auto found = std::ranges::lower_bound(document.live_order(), object.to_ull(), {},
        [&](uint32_t i) { return document.objects()[i].object.to_ull(); });
    return found != document.live_order().end() && document.objects()[*found].object == object;
}

std::string area_label(ObjectHandle root, std::string_view fallback)
{
    const auto* area = kernel::objects().get<Area>(root);
    require_with_context(area, "Workspace area label owner is stale");
    auto result = kernel::strings().get_authored(area->name, kernel::strings().global_language());
    if (result.empty()) { result = area->resref.view(); }
    if (result.empty()) { result = fallback; }
    std::replace_if(result.begin(), result.end(), [](unsigned char c) { return c < 32 || c == 127; }, ' ');
    if (result.size() > 512) {
        size_t end = 512;
        while (end && (static_cast<unsigned char>(result[end]) & 0xc0) == 0x80) {
            --end;
        }
        result.resize(end);
    }
    return result;
}
} // namespace

struct WorkspaceAuthoring::State {
    struct Document {
        ObjectHandle root{};
        uint32_t slot = 0, id = 0;
        std::string path;
        bool dirty = false;
        bool tiles_dirty = false;
    };
    WorkspaceStore* store = nullptr;
    CatalogViews* views = nullptr;
    BrowserCatalog* catalog = nullptr;
    Transport* transport = nullptr;
    fs::path project;
    uint64_t world = 0, generation = 0, services = 0, runtime = 0, catalog_generation = 0;
    std::string profile;
    bool fenced = false;
    std::optional<uint64_t> checkpoint_poll;
    std::optional<uint64_t> tile_summary_since;
    struct CheckpointSchedule {
        uint64_t first_dirty = 0, last_change = 0;
        int64_t cut = 0;
    };
    std::optional<CheckpointSchedule> checkpoint_schedule;
    WorkspaceStream bootstrap_stream;
    int64_t bootstrap_sequence = 0;
    PropsetVersions primitives;
    ObjectFieldVersions texts;
    ObjectHistory history;
    WorkspaceMembershipRetention membership_retention;
    WorkspaceCheckpointSources sources;
    std::vector<Document> documents;
    std::vector<WorkspaceDocumentIdentities> identities;

    ViewAuthority& authority() const { return views->authority; }
    void check() const
    {
        require_with_context(!fenced && store->ready() && !store->fenced(), "Workspace authoring requires recovery");
        require_with_context(services == kernel::services().generation() && runtime == kernel::runtime().propset_generation()
                && kernel::config().profile() && profile == *kernel::config().profile()
                && authority().world == world && authority().service_generation == services
                && authority().propset_bindings.manifest().generation == generation
                && authority().text_bindings.generation() == generation
                && catalog->world == world && catalog->generation == catalog_generation && views->generation == catalog_generation
                && authority().sequence == static_cast<uint64_t>(store->commit_sequence()),
            "Workspace authoring owner epoch changed");
        require_with_context(!transport->sockets || (transport->browser == catalog && transport->catalog_views == views && transport->workspace == store && transport->view_authority == &authority()),
            "Workspace authoring transport bindings changed");
    }
    bool barrier() const { return transport->sockets && browser_publication_pending(*transport); }
    bool fail_after_acceptance(std::string& error, std::string_view diagnostic)
    {
        fenced = true;
        if (error.empty()) { error = error_with_context(diagnostic); }
        return false;
    }
    void preflight_cut(std::span<const uint32_t> changed) const
    {
        require_with_context(store->commit_sequence() >= 0 && store->commit_sequence() < INT64_MAX,
            "Workspace authoring commit sequence exhausted");
        for (const auto slot : changed) {
            require_with_context(slot < authority().roots.size() && authority().roots[slot].source.document
                    && authority().roots[slot].source.revision != UINT64_MAX,
                "Workspace authoring root revision exhausted or stale");
        }
    }
    bool prepare_spatial_cuts(const ObjectAssignmentEffects& effects, std::span<const uint32_t> changed,
        std::span<ViewAreaCut> output, std::string& error)
    {
        require_with_context(changed.size() == output.size(), "Spatial publication root count mismatch");
        // Other fields can affect visuals; preserve the full-snapshot boundary.
        if (!effects.records.fields.empty() || !effects.arrays.fields.empty() || !effects.propsets.fields.empty() || !effects.localized.empty() || !effects.strrefs.empty()
            || !effects.strings.empty() || !effects.spawns.empty() || !effects.variables.empty() || !effects.placements.empty() || effects.spatial.empty()) { return true; }
        for (size_t i = 0; i < changed.size(); ++i) {
            auto& root = authority().roots[changed[i]];
            ERRARE("[server/authoring] spatial publication root={} document={} effects={}",
                root.source.object.to_ull(), root.source.document, effects.spatial.size());
            if (root.source.object.type != ObjectType::area) { continue; }
            auto& cut = output[i];
            cut.baseline = root.changed_sequence;
            bool supported = true;
            for (const auto& effect : effects.spatial) {
                const auto object = effect.target.owner;
                const auto binding = std::ranges::lower_bound(root.bindings.objects, object.to_ull(), {},
                    [](const auto& row) { return row.object.to_ull(); });
                if (binding == root.bindings.objects.end() || binding->object != object) { continue; }
                const auto* geometry = kernel::objects().components().find_geometry(object);
                // Object-local polygon points survive translation unchanged;
                // clients translate their existing overlay and picking data.
                // Other transforms and spawn geometry still need recapture.
                if (object == root.source.object || (geometry && (!geometry->spawn_points.empty() || (!geometry->points.empty() && effect.target.field != ObjectSpatialField::position)))) {
                    supported = false;
                    break;
                }
                auto rows = std::span{cut.objects}.first(cut.count);
                if (std::ranges::find(rows, object, &AreaSpatialRow::object) != rows.end()) { continue; }
                require_with_context(cut.count < cut.objects.size(), "Spatial publication exceeds owner limit");
                cut.objects[cut.count++].object = object;
            }
            if (!supported) { cut = {}; }
            if (!cut.count) { continue; }
            std::array<ObjectSpatialTarget, object_spatial_slots_limit> targets;
            std::array<ObjectSpatialAssignment, object_spatial_slots_limit> values;
            for (size_t j = 0; j < cut.count; ++j) {
                targets[j * 3] = {cut.objects[j].object, ObjectSpatialField::position};
                targets[j * 3 + 1] = {cut.objects[j].object, ObjectSpatialField::orientation};
                targets[j * 3 + 2] = {cut.objects[j].object, ObjectSpatialField::scale};
            }
            if (!capture_object_spatial_fields(std::span{targets}.first(cut.count * 3),
                    std::span{values}.first(cut.count * 3), error)) { return false; }
            for (auto& value : std::span{values}.first(cut.count * 3)) {
                const auto found = std::ranges::find(effects.spatial, value.target, &SpatialAssignmentEffect::target);
                if (found != effects.spatial.end()) { value.desired = found->desired; }
            }
            for (size_t j = 0; j < cut.count; ++j) {
                cut.objects[j].position = values[j * 3].desired;
                cut.objects[j].orientation = values[j * 3 + 1].desired;
                cut.objects[j].scale = values[j * 3 + 2].desired;
            }
            root.area_changes.reserve(view_area_cuts_limit);
        }
        return true;
    }
    bool prepare_tile_cuts(std::span<const AreaTileFieldRow> tiles, std::span<const uint32_t> changed,
        std::span<ViewAreaCut> output)
    {
        require_with_context(changed.size() == output.size(), "Tile publication root count mismatch");
        require_with_context(tiles.size() <= area_tile_delta_rows_limit, "Tile publication exceeds cell limit");
        for (size_t i = 0; i < changed.size(); ++i) {
            auto& root = authority().roots[changed[i]];
            auto& cut = output[i];
            const auto count = std::ranges::count_if(tiles, [&](const auto& row) {
                return row.owner == root.source.object && row.before != row.after;
            });
            if (!count) { continue; }
            require_with_context(!cut.count && root.source.object.type == ObjectType::area, "Mixed or invalid tile publication root");
            cut.baseline = root.changed_sequence;
            cut.tiles.reserve(static_cast<size_t>(count));
            for (const auto& row : tiles) {
                if (row.owner != root.source.object || row.before == row.after) { continue; }
                require_with_context(cut.tiles.empty() || cut.tiles.back().index < row.tile, "Tile publication rows are not ordered");
                cut.tiles.push_back({row.tile, row.after});
            }
            root.area_changes.reserve(view_area_cuts_limit);
        }
        return true;
    }
    void publish_cut(std::span<const uint32_t> changed, std::span<ViewAreaCut> spatial = {}) noexcept
    {
        const auto cut = static_cast<uint64_t>(store->commit_sequence());
        authority().sequence = cut;
        for (auto& root : authority().roots) {
            if (root.source.document) { root.sequence = cut; }
        }
        if (authority().module.object != ObjectHandle{}) { authority().module.sequence = cut; }
        for (size_t i = 0; i < changed.size(); ++i) {
            auto& root = authority().roots[changed[i]];
            if (spatial.empty() || (!spatial[i].count && spatial[i].tiles.empty() && spatial[i].removed.empty() && spatial[i].inserted.objects.empty())) {
                root.area_changes.clear();
            } else {
                if (root.area_changes.size() == view_area_cuts_limit) {
                    root.area_changes.erase(root.area_changes.begin());
                }
                root.area_changes.push_back(std::move(spatial[i])); // Capacity reserved before acceptance.
                root.area_changes.back().sequence = cut;
            }
            ++root.source.revision;
            root.changed_sequence = cut;
            if (root.source.object == authority().module.object) { authority().module.changed_sequence = cut; }
        }
    }
    std::vector<ResourcePatchRow> patches(std::span<const WorkspaceChange> changes,
        std::span<const Document> owners) const
    {
        std::vector<ResourcePatchRow> result;
        result.reserve(changes.size() * 2);
        for (const auto& change : changes) {
            const auto found = std::ranges::find(owners, change.path, &Document::path);
            require_with_context(found != owners.end(), "Workspace publication path is not adopted");
            const auto& resource = catalog->resources[found->id - 1];
            auto name = found->root.type == ObjectType::area ? area_label(found->root, resource.name) : resource.name;
            result.push_back({found->id, static_cast<uint32_t>(change.bytes.size()), name, true});
            const auto map_path = resource.path + ".tiles";
            const auto map = std::ranges::find(catalog->resources, map_path, &CatalogResource::path);
            if (map != catalog->resources.end()) {
                require_with_context(map->format == "tiles", "Workspace derived area label has unexpected format");
                result.push_back({map->id, map->size, std::move(name), false});
            }
        }
        return result;
    }
    bool prepare_updates(std::vector<ResourcePatchRow> updates, std::span<const Document> owners,
        PreparedCatalogUpdates& metadata, PreparedBrowserPublication& publication, std::string& error)
    {
        std::vector<std::string> summaries;
        std::vector<CatalogDerivedUpdate> derived;
        summaries.reserve(updates.size());
        derived.reserve(updates.size());
        size_t summary_bytes = 0;
        for (auto& update : updates) {
            const auto& resource = catalog->resources[update.id - 1];
            if (resource.format != "tiles") { continue; }
            const auto path = std::string_view{resource.path}.substr(0, resource.path.size() - 6);
            const auto document = std::ranges::find_if(owners, [&](const auto& row) { return catalog->resources[row.id - 1].path == path; });
            require_with_context(document != owners.end(), "Workspace tile summary owner is not adopted");
            const auto* area = kernel::objects().get<Area>(document->root);
            ERRARE("[server/authoring] summarize area='{}' resource={}", path, update.id);
            require_with_context(area && area->width > 0 && area->height > 0
                    && uint64_t(area->width) * uint64_t(area->height) == area->tiles.size()
                    && area->tiles.size() <= view_cells_limit,
                "Workspace tile summary has invalid grid dimensions");
            nlohmann::json summary = {{"width", area->width}, {"height", area->height},
                {"tileset", area->tileset_resref.view()}, {"tiles", nlohmann::json::array()}};
            for (const auto& tile : area->tiles) {
                summary["tiles"].push_back(tile.to_json());
            }
            auto bytes = summary.dump();
            if (bytes == catalog->sources[update.id - 1].derived) { continue; }
            require_with_context(bytes.size() <= catalog_read_bytes_limit - summary_bytes,
                "Workspace tile summaries exceed publication byte limit");
            summary_bytes += bytes.size();
            update.size = static_cast<uint32_t>(bytes.size());
            update.content_changed = true;
            summaries.push_back(std::move(bytes));
            derived.push_back({update.id, summaries.back()});
        }
        if (!prepare_catalog_updates(*catalog, updates, metadata, error, derived)) { return false; }
        return !transport->sockets || prepare_browser_publication(*transport, metadata, publication, error);
    }
    bool prepare_publication(std::span<const WorkspaceChange> changes, std::span<const Document> owners,
        PreparedCatalogUpdates& metadata, PreparedBrowserPublication& publication, std::string& error)
    {
        return prepare_updates(patches(changes, owners), owners, metadata, publication, error);
    }
    bool publish(PreparedCatalogUpdates&& metadata, PreparedBrowserPublication&& publication, std::string& error)
    {
        return transport->sockets
            ? publish_browser_publication(*transport, *catalog, std::move(metadata), std::move(publication), error)
            : publish_catalog_updates(*catalog, std::move(metadata), error);
    }
    bool publish_tile_summaries(uint64_t now, std::string& error)
    {
        if (std::ranges::none_of(documents, &Document::tiles_dirty)) {
            tile_summary_since.reset();
            return true;
        }
        if (!tile_summary_since) { tile_summary_since = now; }
        if (now - *tile_summary_since < workspace_tile_summary_interval_ms || barrier()) { return true; }
        std::vector<ResourcePatchRow> updates;
        for (const auto& document : documents) {
            if (!document.tiles_dirty) { continue; }
            const auto& source = catalog->resources[document.id - 1];
            const auto map = std::ranges::find(catalog->resources, source.path + ".tiles", &CatalogResource::path);
            if (map != catalog->resources.end()) { updates.push_back({map->id, map->size, area_label(document.root, source.name), false}); }
        }
        if (!updates.empty()) {
            PreparedCatalogUpdates metadata;
            PreparedBrowserPublication publication;
            if (!prepare_updates(std::move(updates), documents, metadata, publication, error)) { return false; }
            if (std::ranges::any_of(metadata.patch().patches, &ResourcePatchRow::content_changed)
                && !publish(std::move(metadata), std::move(publication), error)) { return false; }
        }
        for (auto& document : documents) {
            document.tiles_dirty = false;
        }
        tile_summary_since.reset();
        return true;
    }
    bool release_clean(std::string& error)
    {
        std::vector<std::string_view> paths;
        std::vector<CatalogAreaRetention> releases;
        for (const auto& row : documents) {
            if (!row.dirty) {
                paths.push_back(row.path);
                releases.push_back({row.root, views->allocations[row.slot].bytes, false});
            }
        }
        if (paths.empty()) { return true; }
        PreparedCatalogAreaRetentions prepared;
        if (!prepare_catalog_area_retentions(*views, releases, prepared, error)
            || !discard_workspace_checkpoint_sources(sources, paths, error)) { return false; }
        if (!publish_catalog_area_retentions(*views, std::move(prepared))) {
            return fail_after_acceptance(error, "Workspace clean retention release became stale");
        }
        for (size_t i = documents.size(); i-- > 0;) {
            if (!documents[i].dirty) {
                documents.erase(documents.begin() + i);
                identities.erase(identities.begin() + i);
            }
        }
        return true;
    }
    bool retire_histories(std::span<const ObjectHistoryReference> entries, std::string& error)
    {
        std::vector<WorkspaceHistoryRetirement> rows;
        PreparedWorkspaceMembershipRetention retained;
        if (!prepare_workspace_history_retirements(history, entries, rows, error)) { return false; }
        if (!membership_retention.roots().empty()
            && !prepare_workspace_membership_retentions(kernel::objects(), membership_retention, {}, {}, entries,
                history.bytes(), retained, error)) { return false; }
        if (!store->retire_history_entries(rows, error)) { return false; }
        if (retained.ready() && !publish_workspace_membership_retentions(membership_retention, std::move(retained), error)) {
            return fail_after_acceptance(error, "Workspace subtree release failed after durable history retirement");
        }
        return true;
    }
    bool maintain(std::string& error)
    {
        check();
        if (!release_clean(error)) { return false; }
        std::vector<int64_t> active;
        if (!store->read_active_streams(active, error)) { return false; }
        std::vector<int64_t> retired_streams;
        for (const auto& stream : history.streams()) {
            if (std::ranges::binary_search(active, stream.stream)) { continue; }
            std::vector<ObjectHistoryReference> entries;
            for (const auto& entry : stream.entries) {
                entries.push_back({stream.stream, entry.operation});
            }
            if (!entries.empty()) {
                if (!retire_histories(entries, error)) {
                    fenced |= store->fenced() || !retired_streams.empty();
                    return false;
                }
            }
            retired_streams.push_back(stream.stream);
        }
        if (!retired_streams.empty()) {
            std::vector<ObjectHistoryReference> ignored;
            if (!retire_object_history_streams(history, retired_streams, ignored, error)) {
                return fail_after_acceptance(error, "Workspace retired stream cleanup failed after durable retirement");
            }
        }
        std::vector<ObjectHandle> dead;
        std::vector<ObjectHistoryReference> expired;
        for (const auto& stream : history.streams()) {
            for (const auto& entry : stream.entries) {
                bool invalid = false;
                for (const auto object : entry.owners) {
                    if (!kernel::objects().valid(object)) {
                        dead.push_back(object);
                        invalid = true;
                    }
                }
                if (invalid) { expired.push_back({stream.stream, entry.operation}); }
            }
        }
        if (expired.empty()) { return true; }
        std::ranges::sort(dead);
        dead.erase(std::unique(dead.begin(), dead.end()), dead.end());
        bool retired = false;
        for (size_t begin = 0; begin < expired.size(); begin += 128) {
            const auto count = std::min<size_t>(128, expired.size() - begin);
            if (!retire_histories(std::span{expired}.subspan(begin, count), error)) {
                if (retired || store->fenced()) { fenced = true; }
                return false;
            }
            retired = true;
        }
        std::vector<ObjectHistoryReference> removed;
        if (!expire_object_history_owners(history, dead, removed, error)
            || !prune_propset_versions(kernel::runtime(), authority().propset_bindings, primitives, error)
            || !prune_object_field_versions(kernel::runtime(), authority().text_bindings, texts, error)) {
            return fail_after_acceptance(error, "Workspace history retirement could not publish native expiry");
        }
        return release_clean(error);
    }
    std::vector<uint32_t> needed_sources(std::span<const ObjectHandle> owners)
    {
        std::vector<ObjectHandle> unknown;
        for (auto object : owners) {
            if (std::ranges::none_of(identities, [&](const auto& row) { return includes(row, object); })) { unknown.push_back(object); }
        }
        if (unknown.empty()) { return {}; }
        std::vector<WorkspaceGraphRoot> roots;
        std::vector<uint32_t> slots;
        for (size_t i = 0; i < authority().roots.size(); ++i) {
            const auto& root = authority().roots[i];
            if (root.source.document && views->allocations[i].objects
                && (root.source.object.type == ObjectType::area || root.source.object.type == ObjectType::module || standalone_view_scope(root.source.object))
                && std::ranges::none_of(documents, [&](const auto& row) { return row.root == root.source.object; })) {
                roots.push_back({root.source.object, root.source.document, (root.source.object.type == ObjectType::area || root.source.object.type == ObjectType::module) ? SerializationProfile::instance : SerializationProfile::blueprint});
                slots.push_back(static_cast<uint32_t>(i));
            }
        }
        std::vector<WorkspaceGraph> graphs;
        std::string error;
        require_with_context(collect_workspace_graphs(kernel::objects(), world, roots, graphs, error), error);
        std::vector<uint32_t> result;
        for (const auto object : unknown) {
            bool found = false;
            for (size_t i = 0; i < graphs.size(); ++i) {
                const auto nodes = std::span{graphs[i].nodes}.first(graphs[i].profile == SerializationProfile::blueprint ? 1 : graphs[i].nodes.size());
                if (std::ranges::find(nodes, object, &WorkspaceGraphNode::object) == nodes.end()) { continue; }
                require_with_context(!found, "Workspace edit owner belongs to multiple documents");
                found = true;
                if (std::ranges::find(result, slots[i]) == result.end()) { result.push_back(slots[i]); }
            }
            require_with_context(found, "Workspace edit owner is not in an owned native document");
        }
        require_with_context(result.size() <= workspace_file_limit - documents.size(), "Workspace adopted document capacity exhausted");
        return result;
    }
    bool checkpoint(std::string& error)
    {
        const auto began = std::chrono::steady_clock::now();
        check();
        std::vector<WorkspaceDirtyDocument> dirty;
        if (!store->read_dirty_documents(dirty, error)) { return false; }
        if (dirty.empty()) {
            checkpoint_schedule.reset();
            return release_clean(error);
        }
        require_with_context(!barrier(), "Workspace checkpoint waits for the previous catalog acknowledgment");
        require_with_context(!store->pending_sequence(), "Workspace checkpoint already has pending files");
        std::vector<WorkspaceChange> changes;
        PreparedWorkspaceCheckpointBatch baseline;
        if (!prepare_workspace_checkpoint_batch(dirty, sources, changes, baseline, error)) { return false; }
        const auto encoded_at = std::chrono::steady_clock::now();
        PreparedCatalogUpdates metadata;
        PreparedBrowserPublication publication;
        if (!prepare_publication(changes, documents, metadata, publication, error)) { return false; }
        std::vector<std::string> proofs;
        proofs.reserve(changes.size());
        uint64_t encoded_bytes = 0;
        for (const auto& change : changes) {
            encoded_bytes += change.bytes.size();
            proofs.push_back(detail::workspace_digest(change.bytes));
        }
        const auto prepared_at = std::chrono::steady_clock::now();
        const auto cut = store->commit_sequence();
        if (!store->stage_checkpoint(cut, changes, error)) {
            fenced |= store->fenced();
            return false;
        }
        const auto staged_at = std::chrono::steady_clock::now();
        if (!store->drain_pending_files(error)) {
            return fail_after_acceptance(error, "Workspace checkpoint publication failed after durable staging");
        }
        const auto drained_at = std::chrono::steady_clock::now();
        if (!publish(std::move(metadata), std::move(publication), error)
            || !publish_workspace_checkpoint_batch(sources, std::move(baseline))) {
            return fail_after_acceptance(error, "Workspace checkpoint publication failed after durable staging");
        }
        for (size_t i = 0; i < changes.size(); ++i) {
            auto found = std::ranges::find(documents, changes[i].path, &Document::path);
            views->area_source_digests[found->slot].swap(proofs[i]);
            found->dirty = false;
            found->tiles_dirty = false;
        }
        if (store->files_sequence() != cut || store->commit_sequence() != cut || store->pending_sequence()) {
            return fail_after_acceptance(error, "Workspace checkpoint did not reach the frozen committed cut");
        }
        checkpoint_schedule.reset();
        try {
            if (!release_clean(error)) { return fail_after_acceptance(error, "Workspace checkpoint could not release clean sources"); }
        } catch (...) {
            fenced = true;
            throw;
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count();
        const auto micros = [](auto end, auto begin) {
            return std::chrono::duration_cast<std::chrono::microseconds>(end - begin).count();
        };
        LOG_F(INFO, "[server/authoring] checkpoint cut={} documents={} bytes={} elapsed_us={} encode_us={} prepare_us={} stage_us={} drain_us={} publish_us={}",
            cut, changes.size(), encoded_bytes, elapsed, micros(encoded_at, began), micros(prepared_at, encoded_at),
            micros(staged_at, prepared_at), micros(drained_at, staged_at), elapsed - micros(drained_at, began));
        return true;
    }
    bool adopt(std::span<const uint32_t> slots, std::string& error);
    bool capture_removals(const WorkspaceAuthoringGrant&, std::span<const WorkspaceAreaMemberGrant>,
        std::vector<WorkspaceAreaMemberArchive>&, std::string&);
    bool validate_placement_sources(const WorkspacePlacementSourceCuts&, std::string&) const;
    bool accept_memberships(const WorkspaceAuthoringGrant&, const WorkspaceIntent&, const WorkspaceRequest&,
        WorkspaceAuthoringResult&, std::string&);
    bool accept_container_memberships(WorkspaceAuthoring&, const WorkspaceAuthoringGrant&, const WorkspaceIntent&, const WorkspaceRequest&,
        WorkspaceAuthoringResult&, std::string&);
    bool accept(WorkspaceAuthoring&, const WorkspaceAuthoringGrant&, const WorkspaceIntent&, const WorkspaceRequest&, WorkspaceAuthoringResult&, std::string&);
};

bool WorkspaceAuthoring::State::adopt(std::span<const uint32_t> slots, std::string& error)
{
    if (slots.empty()) { return true; }
    require_with_context(dynamic_cast<const StaticDirectory*>(catalog->container)
            && catalog->sources.size() == catalog->resources.size(),
        "Workspace authoring requires directory-backed native sources");
    std::vector<Document> added;
    std::vector<uint32_t> ids;
    added.reserve(slots.size());
    ids.reserve(slots.size());
    for (const auto slot : slots) {
        const auto& root = authority().roots[slot];
        const auto id = root.source.document;
        require_with_context(id && id <= catalog->resources.size() && !views->area_source_digests[slot].empty(),
            "Workspace source has no exact resident baseline proof");
        const auto& row = catalog->resources[id - 1];
        const auto& source = catalog->sources[id - 1];
        require_with_context(row.id == id && row.format == "json"
                && (root.source.object.type == ObjectType::module     ? row.type == ResourceType::ifo
                        : root.source.object.type == ObjectType::area ? row.type == ResourceType::caf
                                                                      : serial_id_to_obj_type(ResourceType::to_string(static_cast<ResourceType::type>(row.type))) == root.source.object.type)
                && row.size && row.size <= workspace_document_limit && !source.path.empty() && source.derived.empty(),
            "Workspace source is not a bounded native document");
        auto relative = path_to_string(fs::relative(fs::canonical(source.path), project));
#ifdef _WIN32
        std::replace(relative.begin(), relative.end(), '\\', '/');
#endif
        require_with_context(fs::canonical(detail::workspace_path(project, relative)) == fs::canonical(source.path),
            "Workspace source is outside the storage project");
        added.push_back({root.source.object, slot, id, std::move(relative), false});
        ids.push_back(id);
    }
    std::vector<std::string> bytes(added.size());
    for (size_t start = 0; start < ids.size();) {
        size_t count = 0, size = 0;
        while (start + count < ids.size() && count < browser_request_limit) {
            const auto length = catalog->resources[ids[start + count] - 1].size;
            if (length > catalog_read_bytes_limit - size) { break; }
            size += length;
            ++count;
        }
        require_with_context(count, "Workspace source exceeds catalog acquisition budget");
        if (!read_catalog_resources(*catalog, std::span{ids}.subspan(start, count), std::span{bytes}.subspan(start, count), error)) { return false; }
        start += count;
    }
    std::vector<WorkspaceIdentitySource> input;
    input.reserve(added.size());
    for (size_t i = 0; i < added.size(); ++i) {
        ERRARE("[server/authoring] adopt path='{}' root={}", std::string_view{added[i].path}, added[i].root.to_ull());
        require_with_context(detail::workspace_digest(bytes[i]) == views->area_source_digests[added[i].slot],
            "Workspace source no longer matches the resident native document");
        input.push_back({{added[i].root, added[i].id, (added[i].root.type == ObjectType::area || added[i].root.type == ObjectType::module) ? SerializationProfile::instance : SerializationProfile::blueprint}, added[i].path, bytes[i]});
    }
    PreparedWorkspaceIdentities identity;
    if (!prepare_workspace_identities(kernel::objects(), world, input, identity, error)) { return false; }
    std::vector<WorkspaceDocumentIdentities> published(added.size());
    if (!identity.changes().empty()) {
        require_with_context(!barrier(), "Workspace UUID bootstrap waits for the previous catalog acknowledgment");
        if (store->commit_sequence() != store->files_sequence()) {
            // No native prepared edit survives this cold checkpoint. A connected
            // publication may itself install an ACK barrier; retry the original
            // untouched request after it clears, never pump with UUID borrows.
            identity = {};
            if (!checkpoint(error)) { return false; }
            require_with_context(!barrier(), "Workspace UUID bootstrap waits for its prerequisite checkpoint acknowledgment");
            if (!prepare_workspace_identities(kernel::objects(), world, input, identity, error)) { return false; }
        }
        std::vector<int64_t> active;
        if (!store->read_active_streams(active, error)) { return false; }
        if (bootstrap_stream.number && !std::ranges::binary_search(active, bootstrap_stream.number)) {
            bootstrap_stream = {};
            bootstrap_sequence = 0;
        }
        if (!bootstrap_stream.number) {
            const WorkspaceStreamGrant grant{"server-uuid-bootstrap", now_seconds()};
            if (!store->create_streams({&grant, 1}, {&bootstrap_stream, 1}, error)) { return false; }
            if (!maintain(error)) { return false; }
        }
        preflight_cut(slots);
        WorkspaceCommit bootstrap;
        bootstrap.changes.assign(identity.changes().begin(), identity.changes().end());
        std::vector<std::string> proofs;
        std::vector<CatalogAreaRetention> reservations;
        std::string digest = "workspace_uuid_bootstrap_v1:";
        for (const auto& change : bootstrap.changes) {
            const auto found = std::ranges::find(added, change.path, &Document::path);
            require_with_context(found != added.end(), "UUID bootstrap changed an unselected source");
            proofs.push_back(detail::workspace_digest(change.bytes));
            digest += std::to_string(change.path.size()) + ":" + change.path + change.expected_digest + proofs.back();
            reservations.push_back({found->root,
                std::max(views->allocations[found->slot].bytes, static_cast<uint32_t>(change.bytes.size())), false});
        }
        PreparedCatalogAreaRetentions retained;
        PreparedCatalogUpdates metadata;
        PreparedBrowserPublication publication;
        if (!prepare_catalog_area_retentions(*views, reservations, retained, error)
            || !prepare_publication(bootstrap.changes, added, metadata, publication, error)) { return false; }
        bootstrap.request = {store->token(), bootstrap_stream.number, bootstrap_sequence + 1, detail::workspace_digest(digest)};
        WorkspaceOutcome outcome;
        if (!store->commit_changes({&bootstrap, 1}, {&outcome, 1}, error)) {
            fenced |= store->fenced();
            return false;
        }
        ++bootstrap_sequence;
        const WorkspaceAcknowledgment ack{bootstrap_stream.number, bootstrap_sequence};
        if (outcome.status != WorkspaceOutcomeStatus::committed) {
            std::string ack_error;
            if (!store->acknowledge_outcomes({&ack, 1}, ack_error)) {
                fenced |= store->fenced();
            }
            error = outcome.diagnostic.empty() ? "Workspace UUID bootstrap was not accepted" : outcome.diagnostic;
            return false;
        }
        if (!publish_workspace_identities(kernel::objects(), world, std::move(identity), published)
            || !publish_catalog_area_retentions(*views, std::move(retained))) {
            return fail_after_acceptance(error, "Workspace UUID publication failed after durable acceptance");
        }
        publish_cut(slots);
        if (!store->drain_pending_files(error) || !publish(std::move(metadata), std::move(publication), error)) {
            return fail_after_acceptance(error, "Workspace UUID files failed after durable acceptance");
        }
        if (!store->acknowledge_outcomes({&ack, 1}, error)) {
            return fail_after_acceptance(error, "Workspace UUID outcome acknowledgment failed after publication");
        }
        for (size_t i = 0; i < bootstrap.changes.size(); ++i) {
            const auto found = std::ranges::find(added, bootstrap.changes[i].path, &Document::path);
            const auto index = static_cast<size_t>(found - added.begin());
            views->area_source_digests[found->slot].swap(proofs[i]);
            bytes[index] = std::move(bootstrap.changes[i].bytes);
        }
        for (size_t i = 0; i < input.size(); ++i) {
            input[i].bytes = bytes[i];
        }
    } else if (!publish_workspace_identities(kernel::objects(), world, std::move(identity), published)) {
        error = error_with_context("Workspace existing identity binding became stale");
        return false;
    }
    WorkspaceCheckpointSources prepared;
    if (!prepare_workspace_checkpoint_sources(kernel::objects(), world, input, published, prepared, error)) { return false; }
    std::vector<CatalogAreaRetention> reservations;
    for (size_t i = 0; i < added.size(); ++i) {
        reservations.push_back({added[i].root,
            std::max(views->allocations[added[i].slot].bytes, static_cast<uint32_t>(bytes[i].size())), true});
    }
    PreparedCatalogAreaRetentions retained;
    if (!prepare_catalog_area_retentions(*views, reservations, retained, error)
        || !adopt_workspace_checkpoint_sources(sources, std::move(prepared), error)) { return false; }
    if (!publish_catalog_area_retentions(*views, std::move(retained))) {
        return fail_after_acceptance(error, "Workspace source retention became stale");
    }
    for (size_t i = 0; i < added.size(); ++i) {
        documents.push_back(std::move(added[i]));
        identities.push_back(std::move(published[i]));
    }
    return true;
}

bool WorkspaceAuthoring::State::accept_memberships(const WorkspaceAuthoringGrant& grant, const WorkspaceIntent& input,
    const WorkspaceRequest& request, WorkspaceAuthoringResult& output, std::string& error)
{
    ERRARE("[server/authoring] accept memberships stream={} sequence={} members={}", request.stream, request.sequence, input.members.size());
    const auto reject = [&](std::string_view message) {
        WorkspaceOperationCommit rejection;
        rejection.request = request;
        rejection.rejection = message;
        const bool accepted = store->commit_operations({&rejection, 1}, {&output.outcome, 1}, error);
        fenced |= store->fenced();
        return accepted && release_clean(error);
    };
    require_with_context(grant.removals.size() <= 128 && std::ranges::is_sorted(grant.removals)
            && std::adjacent_find(grant.removals.begin(), grant.removals.end()) == grant.removals.end(),
        "Invalid trusted removal grant layout");
    const bool duplicating = input.kind == WorkspaceIntentKind::duplicate_members;
    const bool placing = input.kind == WorkspaceIntentKind::place_members;
    const bool creating = duplicating || placing;
    const bool compensating = input.kind == WorkspaceIntentKind::compensate;
    const auto* entry = compensating ? history.find(input.compensation.reference) : nullptr;
    if (compensating && (!entry || entry->transition != input.compensation.transition || entry->phase != input.compensation.phase)) {
        return reject("Membership history transition or phase changed");
    }
    const bool restoring = creating || (entry && entry->memberships.members.front().before_attached);
    std::vector<WorkspaceAreaMemberGrant> selected;
    if (entry) {
        for (const auto& row : entry->memberships.members) {
            selected.push_back({row.area, row.object});
        }
        std::ranges::sort(selected);
        for (size_t i = 0; i < entry->memberships.collections.size(); ++i) {
            const auto& row = entry->memberships.collections[i];
            const auto* area = kernel::objects().get<Area>(row.area);
            if (!area || area->membership_revisions[area_membership_index(row.type)] != entry->membership_guards[i]) {
                return reject("Membership collection changed after history operation");
            }
        }
    } else {
        for (const auto& row : input.members) {
            selected.push_back({row.area, row.object});
        }
        std::ranges::sort(selected);
    }
    for (const auto& target : selected) {
        if (!std::ranges::binary_search(grant.removals, target)) { return reject("Membership target is not granted"); }
        if (!kernel::objects().valid(target.area) || !kernel::objects().valid(target.object)) { return reject("Membership target is stale"); }
    }
    PreparedWorkspaceAreaRemovals removal;
    ObjectMembershipEffects effects;
    PreparedWorkspaceInsertions insertions;
    std::vector<ObjectHandle> created;
    if (placing) {
        if (!grant.preview || grant.preview->request != input.drop.preview || grant.preview->area != input.drop.area
            || grant.preview->objects.selection().size() != input.drop.poses.size() || !kernel::objects().valid(input.drop.area)) {
            return reject("Placement preview or destination is not granted");
        }
        if (!validate_placement_sources(grant.preview->sources, error)) { return reject(error); }
        auto needed = needed_sources({&input.drop.area, 1});
        while (!needed.empty()) {
            if (!adopt(needed, error)) { return false; }
            needed = needed_sources({&input.drop.area, 1});
        }
        const auto document = std::ranges::find(documents, input.drop.area, &Document::root);
        require_with_context(document != documents.end(), "Placement destination was not adopted");
        std::array<ObjectSpatialState, 4> poses;
        std::array<std::span<const glm::vec3>, 4> points;
        for (size_t i = 0; i < input.drop.poses.size(); ++i) {
            const auto& row = input.drop.poses[i];
            poses[i] = {.owner = grant.preview->objects.selection()[i], .area = input.drop.area.id, .position = row.position, .orientation = row.orientation, .scale = row.scale};
            points[i] = row.points;
        }
        AdmissionFailure failure;
        if (!prepare_workspace_placement_drops(kernel::objects(), world, input.drop.area, document->path,
                std::span{poses}.first(input.drop.poses.size()), std::move(grant.preview->objects), insertions, error, &failure,
                std::span{points}.first(input.drop.poses.size()))) {
            return failure == AdmissionFailure::rejected || failure == AdmissionFailure::conflict ? reject(error) : false;
        }
    } else if (restoring && !duplicating) {
        std::vector<ObjectHandle> areas;
        for (const auto& row : selected) {
            if (areas.empty() || areas.back() != row.area) { areas.push_back(row.area); }
            const auto retained = std::ranges::find(membership_retention.roots(), row.object, &WorkspaceRetainedSubtree::root);
            require_with_context(retained != membership_retention.roots().end() && !retained->attached,
                "Restoration requires an immutable retained subtree");
            removal.retained.push_back(*retained);
            removal.retained.back().attached = true;
        }
        std::ranges::sort(removal.retained, {}, &WorkspaceRetainedSubtree::root);
        auto needed = needed_sources(areas);
        while (!needed.empty()) {
            if (!adopt(needed, error)) { return false; }
            needed = needed_sources(areas);
        }
    } else {
        std::vector<WorkspaceAreaMemberArchive> archives;
        if (!capture_removals(grant, selected, archives, error)) { return false; }
        for (size_t i = 0; i < archives.size(); ++i) {
            const auto& captured = archives[i];
            if (entry) {
                const auto prior = std::ranges::find(entry->memberships.members, captured.object, &ObjectMembershipEffect::object);
                if (prior == entry->memberships.members.end() || prior->area != captured.area
                    || prior->index != captured.index || prior->archive != captured.bytes) {
                    return reject("Restored subtree changed before redo");
                }
            } else {
                const auto found = std::ranges::find(input.members, captured.object, &WorkspaceMemberComparison::object);
                require_with_context(found != input.members.end(), "Captured membership is not in the request");
                const auto& expected = *found;
                if (captured.area != expected.area || captured.object != expected.object || captured.index != expected.index
                    || captured.membership_revision != expected.version || detail::workspace_digest(captured.bytes) != expected.digest) {
                    return reject("Removal membership or authored subtree changed after capture");
                }
                if (!duplicating) { effects.members.push_back({captured.area, captured.object, captured.index, true, captured.bytes}); }
            }
        }
        AdmissionFailure failure;
        if (duplicating) {
            std::vector<WorkspaceAreaMemberArchive> ordered;
            ordered.reserve(archives.size());
            for (const auto& row : input.members) {
                const auto found = std::ranges::find(archives, row.object, &WorkspaceAreaMemberArchive::object);
                require_with_context(found != archives.end(), "Duplicate source capture is missing");
                ordered.push_back(std::move(*found));
            }
            if (!prepare_workspace_area_duplicates(kernel::objects(), world, sources, ordered, insertions, error, &failure)) {
                return failure == AdmissionFailure::rejected || failure == AdmissionFailure::conflict ? reject(error) : false;
            }
        } else if (!prepare_workspace_area_removals(kernel::objects(), world, sources, grant.removals, archives, removal, error, &failure)) {
            return failure == AdmissionFailure::rejected || failure == AdmissionFailure::conflict ? reject(error) : false;
        }
    }
    if (creating) {
        created.assign(insertions.selection().begin(), insertions.selection().end());
        selected.clear();
        std::vector<WorkspaceSubtreeChargeSource> charges;
        for (size_t i = 0; i < insertions.roots().size(); ++i) {
            const auto root = insertions.roots()[i];
            const auto& row = insertions.operations().memberships[i];
            const auto area = placing ? input.drop.area : input.members.front().area;
            selected.push_back({area, root});
            effects.members.push_back({area, root, row.index, false, row.archive});
            charges.push_back({root, row.archive.capacity() + 1, true});
        }
        std::ranges::sort(selected);
        std::vector<ObjectHandle> descendants;
        if (!measure_workspace_subtrees(kernel::objects(), world, charges, removal.retained, descendants, error)) { return false; }
    }
    std::ranges::sort(effects.members, {}, [](const auto& row) { return std::tuple{row.area, row.object.type, row.index}; });
    for (const auto& row : effects.members) {
        if (!effects.collections.empty() && effects.collections.back().area == row.area && effects.collections.back().type == row.object.type) { continue; }
        const auto version = kernel::objects().get<Area>(row.area)->membership_revisions[area_membership_index(row.object.type)];
        require_with_context(version < UINT64_MAX, "Removal collection revision exhausted");
        effects.collections.push_back({row.area, row.object.type, version, version + 1});
    }
    ObjectAssignmentBatch tile_input = input.assignments;
    const auto& tile_bindings = authority().tile_bindings;
    if (entry && !entry->effects.tiles.fields.empty()) {
        if (!reverse_object_assignments(authority().propset_bindings, authority().text_bindings,
                entry->effects, tile_input, error, &tile_bindings)) { return false; }
        require_with_context(tile_input.tiles.fields.size() == entry->tile_guards.size(), "Membership tile inverse guard layout changed");
        for (size_t i = 0; i < tile_input.tiles.fields.size(); ++i) {
            tile_input.tiles.fields[i].version = entry->tile_guards[i];
        }
    }
    for (const auto& grid : tile_input.tiles.grids) {
        if (std::ranges::none_of(selected, [&](const auto& row) { return row.area == grid.owner; })) {
            return reject("Combined tile Area has no admitted membership change");
        }
    }
    PreparedObjectAssignments native_tiles;
    if (!tile_input.tiles.fields.empty()) {
        std::vector<ObjectHandle> removed_objects;
        if (!restoring) {
            for (const auto& row : selected) {
                removed_objects.push_back(row.object);
            }
            std::sort(removed_objects.begin(), removed_objects.end());
        }
        AdmissionFailure failure;
        if (!prepare_object_assignments(kernel::runtime(), kernel::strings(), authority().propset_bindings,
                authority().text_bindings, {}, {}, primitives, texts, tile_input, native_tiles, error, &failure,
                {}, {}, {}, {}, &tile_bindings, grant.tiles, removed_objects)) {
            return failure == AdmissionFailure::rejected || failure == AdmissionFailure::conflict ? reject(error) : false;
        }
        if (native_tiles.effects().tiles.fields.empty()) { native_tiles = {}; }
    }
    PreparedObjectHistory native;
    if (!prepare_object_history_memberships(authority().propset_bindings, authority().text_bindings, history,
            {request.stream, request.sequence}, effects, input.discards, native, error, compensating ? &input.compensation : nullptr, std::move(native_tiles))) { return false; }
    // Common history owns the prepared native publication; release redundant reservations.
    removal.memberships.clear();
    WorkspaceHistoryChanges durable;
    if (!prepare_workspace_history(kernel::runtime(), authority().propset_bindings, authority().text_bindings,
            identities, history, native, durable, error, &tile_bindings)) { return false; }
    std::vector<std::vector<WorkspaceObjectIdentity>> restored_identities;
    std::vector<ObjectHandle> restored_roots;
    if (restoring) {
        for (const auto& row : durable.operations.memberships) {
            require_with_context(row.owner < durable.operations.owners.size(), "Restoration owner index is invalid");
            const auto identity = std::ranges::find(identities,
                std::string_view{durable.operations.owners[row.owner].path}, &WorkspaceDocumentIdentities::path);
            require_with_context(identity != identities.end(), "Restoration identity source is missing");
            const auto& members = creating ? effects.members : entry->memberships.members;
            const auto member = std::ranges::find_if(members, [&](const auto& value) {
                const auto* object = kernel::objects().get_object_base(value.object);
                return value.area == identity->root() && object && object->uuid == row.uuid;
            });
            require_with_context(member != members.end(), "Insertion archive has no prepared or retained root");
            restored_roots.push_back(member->object);
        }
        restored_identities.resize(durable.operations.owners.size());
        std::vector<PreparedAreaMemberships> validated;
        AdmissionFailure failure;
        if (!prepare_workspace_area_restorations(kernel::objects(), world, identities, durable.operations,
                restored_roots, validated, error, restored_identities, native.tile_rows(), &failure)) {
            return failure == AdmissionFailure::rejected || failure == AdmissionFailure::conflict ? reject(error) : false;
        }
    }
    std::vector<WorkspaceMembershipCheckpointBindings> bindings;
    std::vector<uint32_t> changed;
    std::vector<WorkspaceBindings> next_bindings;
    const auto detached = [&](ObjectHandle object) { return std::ranges::binary_search(removal.detached, object); };
    for (const auto& row : durable.operations.owners) {
        const auto identity = std::ranges::find(identities, std::string_view{row.path}, &WorkspaceDocumentIdentities::path);
        require_with_context(identity != identities.end(), "Removal identity source is missing");
        bindings.push_back({restoring ? std::span<const WorkspaceObjectIdentity>{restored_identities[bindings.size()]} : identity->objects()});
        const auto document = std::ranges::find(documents, row.path, &Document::path);
        require_with_context(document != documents.end(), "Removal document is not adopted");
        changed.push_back(document->slot);
        auto& next = next_bindings.emplace_back(authority().roots[document->slot].bindings);
        std::erase_if(next.objects, [&](const auto& binding) { return detached(binding.object); });
        if (restoring) {
            for (size_t i = 0; i < durable.operations.memberships.size(); ++i) {
                if (durable.operations.memberships[i].owner == changed.size() - 1) { next.objects.push_back({restored_roots[i], document->id}); }
            }
            std::ranges::sort(next.objects, {}, [](const auto& value) { return value.object.to_ull(); });
        }
    }
    PreparedWorkspaceCheckpointUpdates updated;
    if (!prepare_workspace_membership_checkpoints(kernel::runtime(), kernel::strings(), identities,
            durable.operations, bindings, sources, updated, error)) { return false; }
    WorkspaceOperationCommit commit;
    commit.request = request;
    commit.operations = std::move(durable.encoded_operations);
    commit.history = std::move(durable.history);
    commit.documents.assign(updated.documents().begin(), updated.documents().end());
    std::vector<CatalogAreaRetention> reservations;
    for (const auto& row : commit.documents) {
        const auto document = std::ranges::find(documents, row.path, &Document::path);
        require_with_context(document != documents.end(), "Removal checkpoint document is missing");
        reservations.push_back({document->root, std::max(views->allocations[document->slot].bytes, static_cast<uint32_t>(row.checkpoint_bytes)), true});
    }
    std::vector<ViewAreaCut> membership_cuts;
    std::string display_error;
    if (!prepare_view_membership_updates(authority(), changed, selected, restoring, membership_cuts, display_error, native.tile_rows())) {
        LOG_F(WARNING, "[server/authoring] membership display resync: {}", display_error);
    }
    preflight_cut(changed);
    PreparedCatalogAreaRetentions retained;
    if (!prepare_catalog_area_retentions(*views, reservations, retained, error)) { return false; }
    ObjectHistoryChanges proposed;
    if (!describe_object_history_edits(history, native, proposed, error)) { return false; }
    std::vector<WorkspaceSubtreeReference> references;
    for (const auto& row : removal.retained) {
        if (!compensating) { references.push_back({proposed.receipt->reference, row.root}); }
    }
    PreparedWorkspaceMembershipRetention next_retention;
    if (!prepare_workspace_membership_retentions(kernel::objects(), membership_retention, removal.retained,
            references, proposed.receipt->expired, native.history_bytes_after(), next_retention, error)) { return false; }
    if (!store->commit_operations({&commit, 1}, {&output.outcome, 1}, error)) {
        fenced |= store->fenced();
        return false;
    }
    if (output.outcome.status != WorkspaceOutcomeStatus::committed) { return release_clean(error); }
    // Durable acceptance owns these roots now. Any publication failure fences
    // the entire world; the temporary must not destroy already attached copies.
    insertions.release_roots();
    if (!publish_object_history_edits(kernel::runtime(), kernel::strings(), primitives, texts, history, std::move(native), output.history)
        || !publish_workspace_checkpoint_updates(sources, std::move(updated))
        || !publish_catalog_area_retentions(*views, std::move(retained))) {
        return fail_after_acceptance(error, "Removal publication failed after durable acceptance");
    }
    for (size_t i = 0; i < changed.size(); ++i) {
        authority().roots[changed[i]].bindings.objects.swap(next_bindings[i].objects);
        std::ranges::find(documents, changed[i], &Document::slot)->dirty = true;
    }
    // Detached objects stay live for history, but are no longer valid peer edit targets.
    for (auto& connection : transport->connections) {
        auto& fields = connection.authoring_fields;
        std::erase_if(fields.primitives, [&](const auto& row) { return detached(row.target.owner); });
        std::erase_if(fields.texts, [&](const auto& row) { return detached(row.owner); });
        std::erase_if(fields.spatial, [&](const auto& row) { return detached(row.owner); });
        std::erase_if(fields.spawns, detached);
        std::erase_if(fields.variables, [&](const auto& row) { return detached(row.owner); });
        std::erase_if(fields.placements, [&](const auto& row) { return detached(row.owner) || detached(row.item); });
    }
    publish_cut(changed, membership_cuts);
    if (!publish_workspace_membership_retentions(membership_retention, std::move(next_retention), error)) {
        return fail_after_acceptance(error, "Removal retention publication failed after durable acceptance");
    }
    output.created = std::move(created);
    return release_clean(error);
}

bool WorkspaceAuthoring::State::accept_container_memberships(WorkspaceAuthoring& host, const WorkspaceAuthoringGrant& grant,
    const WorkspaceIntent& input, const WorkspaceRequest& request, WorkspaceAuthoringResult& output, std::string& error)
{
    ERRARE("[server/authoring] accept container memberships stream={} sequence={} kind={}",
        request.stream, request.sequence, static_cast<uint32_t>(input.kind));
    const auto reject = [&](std::string_view message) {
        WorkspaceOperationCommit rejection;
        rejection.request = request;
        rejection.rejection = message;
        const bool accepted = store->commit_operations({&rejection, 1}, {&output.outcome, 1}, error);
        fenced |= store->fenced();
        return accepted && release_clean(error);
    };
    const auto to_container_kind = [](WorkspaceCollection coll) {
        return static_cast<ContainerCollectionKind>(static_cast<uint8_t>(coll) - static_cast<uint8_t>(WorkspaceCollection::inventory));
    };
    const bool placing = input.kind == WorkspaceIntentKind::place_container_items;
    const bool removing_intent = input.kind == WorkspaceIntentKind::remove_container_items;
    const bool compensating = input.kind == WorkspaceIntentKind::compensate;
    const auto* entry = compensating ? history.find(input.compensation.reference) : nullptr;
    if (compensating && (!entry || entry->transition != input.compensation.transition || entry->phase != input.compensation.phase || entry->memberships.members.empty())) {
        return reject("Container membership history transition or phase changed");
    }
    const bool restoring = placing || (entry && entry->memberships.members.front().before_attached);
    std::vector<ObjectHandle> container_owners;
    const auto add_owner = [&](ObjectHandle h) {
        if (std::ranges::find(container_owners, h) == container_owners.end()) {
            container_owners.push_back(h);
        }
    };
    if (entry) {
        for (size_t i = 0; i < entry->memberships.collections.size(); ++i) {
            const auto& col = entry->memberships.collections[i];
            if (container_collection_version(col.area, to_container_kind(col.collection)) != entry->membership_guards[i]) {
                return reject("Container membership changed after history operation");
            }
        }
        for (const auto& row : entry->memberships.members) {
            const WorkspaceAreaMemberGrant target{row.area, row.object};
            if (!std::ranges::binary_search(grant.removals, target)) {
                return reject("Container compensation target is not granted");
            }
            if (!kernel::objects().valid(row.area) || !kernel::objects().valid(row.object)) {
                return reject("Container compensation target is stale");
            }
            add_owner(row.area);
        }
    } else if (removing_intent) {
        for (const auto& row : input.container_removals) {
            const WorkspaceAreaMemberGrant target{row.owner, row.item};
            if (!std::ranges::binary_search(grant.removals, target)) {
                return reject("Container removal target is not granted");
            }
            if (!kernel::objects().valid(row.owner) || !kernel::objects().valid(row.item)) {
                return reject("Container removal target is stale");
            }
            add_owner(row.owner);
        }
    } else {
        for (const auto& row : input.container_placements) {
            const InventoryPlacementTarget target{row.owner, ObjectHandle{}};
            if (!std::ranges::binary_search(grant.placements, target)) {
                return reject("Container placement target is not granted");
            }
            if (!kernel::objects().valid(row.owner)) {
                return reject("Container placement owner is stale");
            }
            add_owner(row.owner);
        }
    }

    auto needed = needed_sources(container_owners);
    while (!needed.empty()) {
        if (!adopt(needed, error)) { return false; }
        needed = needed_sources(container_owners);
    }

    // Locate adopted document slot for each container owner.
    const auto owner_document = [&](ObjectHandle owner) -> const Document* {
        for (const auto& doc : documents) {
            if (doc.root == owner) { return &doc; }
            const auto& bindings = authority().roots[doc.slot].bindings.objects;
            const auto found = std::ranges::lower_bound(bindings, owner.to_ull(), {},
                [](const auto& b) { return b.object.to_ull(); });
            if (found != bindings.end() && found->object == owner) { return &doc; }
        }
        return nullptr;
    };

    std::vector<ObjectHandle> created_items;
    auto destroy_created = create_scope_exit([&] {
        for (const auto h : created_items) {
            if (kernel::objects().valid(h)) { kernel::objects().destroy(h); }
        }
    });

    ObjectMembershipEffects effects;
    std::vector<WorkspaceRetainedSubtree> retained_updates;
    std::vector<ObjectHandle> detached_handles;
    std::vector<ObjectHandle> restored_handles;
    std::vector<ObjectHandle> equipment_creatures;

    if (removing_intent) {
        std::vector<WorkspaceCollection> resolved_collections;
        resolved_collections.reserve(input.container_removals.size());
        std::vector<ContainerMembershipChange> probe_changes;
        probe_changes.reserve(input.container_removals.size());
        for (const auto& row : input.container_removals) {
            auto coll = row.collection;
            if (row.owner.type == ObjectType::store && coll == WorkspaceCollection::root) {
                const auto* store_obj = kernel::objects().get<Store>(row.owner);
                const auto* store_inv = store_obj ? kernel::objects().components().find_store_inventory(*store_obj) : nullptr;
                if (!store_inv) { return reject("Store inventory is unavailable"); }
                const std::array cats{&store_inv->armor, &store_inv->miscellaneous,
                    &store_inv->potions, &store_inv->rings, &store_inv->weapons};
                size_t found_cat = cats.size();
                for (size_t c = 0; c < cats.size(); ++c) {
                    for (const auto& inv_entry : cats[c]->items) {
                        const auto* ptr = inventory_item_ptr(inv_entry);
                        if (ptr && ptr->handle() == row.item) {
                            if (found_cat != cats.size()) { return reject("Duplicate Store inventory item"); }
                            found_cat = c;
                        }
                    }
                }
                if (found_cat == cats.size()) { return reject("Store inventory item is no longer present"); }
                coll = static_cast<WorkspaceCollection>(static_cast<size_t>(WorkspaceCollection::store_armor) + found_cat);
            }
            resolved_collections.push_back(coll);
            probe_changes.push_back({row.owner, row.item, to_container_kind(coll),
                UINT32_MAX, row.x, row.y, row.equip_slot, false, false});
        }
        PreparedContainerMemberships probe_prepared;
        std::vector<ContainerMembershipChange> resolved;
        FieldEditFailure failure = FieldEditFailure::none;
        if (!prepare_container_memberships(probe_changes, kernel::services().generation(),
                probe_prepared, resolved, error, &failure)) {
            return failure == FieldEditFailure::value_changed || failure == FieldEditFailure::target_changed || failure == FieldEditFailure::capacity ? reject(error) : false;
        }
        // Re-verify expected coordinates when client specified grid coordinates.
        for (size_t i = 0; i < input.container_removals.size(); ++i) {
            const auto& req_row = input.container_removals[i];
            if (resolved_collections[i] == WorkspaceCollection::inventory
                && (resolved[i].x != req_row.x || resolved[i].y != req_row.y)) {
                return reject("Container item position changed before removal");
            }
        }
        // Capture exact archives for CAF instances or canonical ResRef for standalone blueprints.
        std::vector<ObjectHandle> caf_items;
        std::vector<size_t> caf_indices;
        for (size_t i = 0; i < input.container_removals.size(); ++i) {
            const auto* doc = owner_document(input.container_removals[i].owner);
            require_with_context(doc != nullptr, "Container removal owner document is not adopted");
            const bool blueprint = doc->root.type != ObjectType::area && doc->root.type != ObjectType::module;
            if (!blueprint) {
                caf_items.push_back(input.container_removals[i].item);
                caf_indices.push_back(i);
            }
        }
        std::vector<std::string> caf_archives;
        if (!caf_items.empty()) {
            if (!capture_workspace_container_item_archives(kernel::objects(), world, sources, caf_items, caf_archives, error)) {
                return reject(error);
            }
        }
        std::vector<std::string> archives(input.container_removals.size());
        for (size_t k = 0; k < caf_indices.size(); ++k) {
            archives[caf_indices[k]] = std::move(caf_archives[k]);
        }
        // For multiple removals from the same container, resolve original pre-removal indices.
        std::vector<ContainerMembershipChange> initial_probe;
        initial_probe.reserve(input.container_removals.size());
        for (size_t i = 0; i < input.container_removals.size(); ++i) {
            const auto& row = input.container_removals[i];
            const auto single = ContainerMembershipChange{row.owner, row.item, to_container_kind(resolved_collections[i]),
                UINT32_MAX, row.x, row.y, row.equip_slot, false, false};
            PreparedContainerMemberships one_prep;
            std::vector<ContainerMembershipChange> one_res;
            if (!prepare_container_memberships({&single, 1}, kernel::services().generation(), one_prep, one_res, error, &failure)) {
                return failure == FieldEditFailure::value_changed || failure == FieldEditFailure::target_changed || failure == FieldEditFailure::capacity ? reject(error) : false;
            }
            initial_probe.push_back(one_res[0]);
        }
        std::vector<WorkspaceSubtreeChargeSource> charges;
        for (size_t i = 0; i < input.container_removals.size(); ++i) {
            const auto& row = input.container_removals[i];
            const auto* doc = owner_document(row.owner);
            const bool blueprint = doc->root.type != ObjectType::area && doc->root.type != ObjectType::module;
            Resref ref;
            if (blueprint) {
                const auto* item = kernel::objects().get<Item>(row.item);
                if (!item || item->resref.empty()) { return reject("Blueprint container item has no canonical ResRef"); }
                ref = item->resref;
            }
            effects.members.push_back({row.owner, row.item, initial_probe[i].index, true,
                std::move(archives[i]), resolved_collections[i], initial_probe[i].x, initial_probe[i].y,
                initial_probe[i].equip_slot, initial_probe[i].infinite, ref});
            charges.push_back({row.item, effects.members.back().archive.capacity() + 1, false});
            if (resolved_collections[i] == WorkspaceCollection::equipment
                && std::ranges::find(equipment_creatures, row.owner) == equipment_creatures.end()) {
                equipment_creatures.push_back(row.owner);
            }
        }
        if (!measure_workspace_subtrees(kernel::objects(), world, charges, retained_updates, detached_handles, error)) {
            return false;
        }
    } else if (placing) {
        // Resolve unique .uti blueprints through server catalog + uncheckpointed overlays.
        std::vector<Resource> unique_res;
        for (const auto& row : input.container_placements) {
            const Resource res{row.resref, ResourceType::uti};
            if (std::ranges::find(unique_res, res) == unique_res.end()) {
                unique_res.push_back(res);
            }
        }
        std::vector<nlohmann::json> resolved_archives(unique_res.size());
        for (size_t first = 0; first < unique_res.size(); first += browser_request_limit) {
            const auto count = std::min<size_t>(browser_request_limit, unique_res.size() - first);
            std::array<nlohmann::json, browser_request_limit> batch_archives;
            std::array<ObjectType, browser_request_limit> batch_types{};
            WorkspacePlacementSourceCuts cuts;
            if (!prepare_resource_archives(host, world, catalog->generation, std::span{unique_res}.subspan(first, count),
                    std::span{batch_archives}.first(count), std::span{batch_types}.first(count), cuts, error)) {
                return reject(error);
            }
            if (!validate_placement_sources(cuts, error)) { return reject(error); }
            for (size_t k = 0; k < count; ++k) {
                if (batch_types[k] != ObjectType::item) { return reject("Container placement requires an Item blueprint"); }
                resolved_archives[first + k] = std::move(batch_archives[k]);
            }
        }
        std::vector<ContainerMembershipChange> attach_changes;
        attach_changes.reserve(input.container_placements.size());
        std::vector<std::string> item_archives(input.container_placements.size());
        std::vector<Resref> item_resrefs(input.container_placements.size());
        for (size_t i = 0; i < input.container_placements.size(); ++i) {
            const auto& row = input.container_placements[i];
            const auto* doc = owner_document(row.owner);
            require_with_context(doc != nullptr, "Container placement owner document is not adopted");
            const bool blueprint = doc->root.type != ObjectType::area && doc->root.type != ObjectType::module;
            const Resource res{row.resref, ResourceType::uti};
            const auto found_res = std::ranges::find(unique_res, res);
            const size_t res_idx = static_cast<size_t>(found_res - unique_res.begin());
            nlohmann::json instance_json;
            if (i == 0 && std::ranges::count_if(input.container_placements, [&](const auto& r) { return r.resref == row.resref; }) == 1) {
                instance_json = resolved_archives[res_idx];
            } else {
                // Re-compose when placing multiple copies of the same ResRef so each CAF copy gets distinct UUIDs.
                std::array<nlohmann::json, 1> single_archive;
                std::array<ObjectType, 1> single_type{};
                WorkspacePlacementSourceCuts cuts;
                if (!prepare_resource_archives(host, world, catalog->generation, {&res, 1}, single_archive, single_type, cuts, error)) {
                    return reject(error);
                }
                instance_json = std::move(single_archive[0]);
            }
            auto* created = kernel::objects().make<Item>();
            require_with_context(created != nullptr, "Failed to instantiate container placement item");
            created_items.push_back(created->handle());
            const auto loaded = object_from_component_propset_json(created, instance_json, &kernel::runtime(),
                blueprint ? SerializationProfile::blueprint : SerializationProfile::instance);
            if (!loaded) { return reject(loaded.error); }
            if (created->resref.empty()) { created->resref = Resref{row.resref}; }
            if (!created->instantiate()) { return reject("Failed to instantiate container placement item"); }
            if (row.collection == WorkspaceCollection::equipment) {
                if (!can_equip_item_policy(created->handle(), static_cast<EquipIndex>(row.equip_slot))) {
                    return reject("Item is incompatible with the selected equipment slot");
                }
                if (std::ranges::find(equipment_creatures, row.owner) == equipment_creatures.end()) {
                    equipment_creatures.push_back(row.owner);
                }
            }
            if (blueprint) {
                item_resrefs[i] = Resref{row.resref};
            } else {
                require_with_context(!created->uuid.is_nil(), "Composed CAF item has no UUID");
                item_archives[i] = instance_json.dump();
            }
            attach_changes.push_back({row.owner, created->handle(), to_container_kind(row.collection),
                UINT32_MAX, row.x, row.y, row.equip_slot, row.infinite, true});
        }
        PreparedContainerMemberships probe_prepared;
        std::vector<ContainerMembershipChange> resolved;
        FieldEditFailure failure = FieldEditFailure::none;
        if (!prepare_container_memberships(attach_changes, kernel::services().generation(),
                probe_prepared, resolved, error, &failure)) {
            return failure == FieldEditFailure::value_changed || failure == FieldEditFailure::target_changed || failure == FieldEditFailure::capacity ? reject(error) : false;
        }
        std::vector<WorkspaceSubtreeChargeSource> charges;
        for (size_t i = 0; i < input.container_placements.size(); ++i) {
            const auto& row = input.container_placements[i];
            effects.members.push_back({row.owner, created_items[i], resolved[i].index, false,
                std::move(item_archives[i]), row.collection, resolved[i].x, resolved[i].y,
                resolved[i].equip_slot, resolved[i].infinite, item_resrefs[i]});
            charges.push_back({created_items[i], effects.members.back().archive.capacity() + 1, true});
            restored_handles.push_back(created_items[i]);
        }
        std::vector<ObjectHandle> descendants;
        if (!measure_workspace_subtrees(kernel::objects(), world, charges, retained_updates, descendants, error)) {
            return false;
        }
    } else {
        // Compensation (undo or redo of an earlier container removal or placement).
        std::vector<WorkspaceSubtreeChargeSource> detach_charges;
        for (const auto& row : entry->memberships.members) {
            const auto found_ret = std::ranges::find(membership_retention.roots(), row.object, &WorkspaceRetainedSubtree::root);
            require_with_context(found_ret != membership_retention.roots().end() && found_ret->attached == !restoring,
                "Container compensation retained subtree state mismatch");
            if (restoring) {
                auto next = *found_ret;
                next.attached = true;
                retained_updates.push_back(next);
                restored_handles.push_back(row.object);
            } else {
                detach_charges.push_back({row.object, row.archive.capacity() + 1, false});
            }
            if (row.collection == WorkspaceCollection::equipment
                && std::ranges::find(equipment_creatures, row.area) == equipment_creatures.end()) {
                equipment_creatures.push_back(row.area);
            }
        }
        if (restoring) {
            std::ranges::sort(retained_updates, {}, &WorkspaceRetainedSubtree::root);
        } else {
            if (!measure_workspace_subtrees(kernel::objects(), world, detach_charges, retained_updates, detached_handles, error)) {
                return false;
            }
        }
    }

    if (!compensating) {
        std::ranges::sort(effects.members, {}, [](const auto& row) {
            return std::tuple{row.area, row.collection, static_cast<ObjectType>(row.object.type), row.index};
        });
        for (const auto& row : effects.members) {
            if (!effects.collections.empty() && effects.collections.back().area == row.area
                && effects.collections.back().collection == row.collection) { continue; }
            const auto version = container_collection_version(row.area, to_container_kind(row.collection));
            require_with_context(version && version < UINT64_MAX, "Container collection revision unavailable or exhausted");
            effects.collections.push_back({row.area, ObjectType::item, version, version + 1, row.collection});
        }
    }

    PreparedObjectHistory native;
    if (!prepare_object_history_memberships(authority().propset_bindings, authority().text_bindings, history,
            {request.stream, request.sequence}, effects, input.discards, native, error,
            compensating ? &input.compensation : nullptr)) {
        return reject(error);
    }
    WorkspaceHistoryChanges durable;
    if (!prepare_workspace_history(kernel::runtime(), authority().propset_bindings, authority().text_bindings,
            identities, history, native, durable, error)) { return false; }

    // Build post-edit bindings and candidate identities per owner/document.
    std::vector<uint32_t> changed;
    std::vector<WorkspaceBindings> next_bindings;
    std::vector<std::vector<WorkspaceObjectIdentity>> candidate_identities(durable.operations.owners.size());
    std::vector<WorkspaceMembershipCheckpointBindings> bindings;
    const auto detached = [&](ObjectHandle object) { return std::ranges::binary_search(detached_handles, object); };

    for (size_t o = 0; o < durable.operations.owners.size(); ++o) {
        const auto& owner_target = durable.operations.owners[o];
        const auto doc = std::ranges::find(documents, owner_target.path, &Document::path);
        require_with_context(doc != documents.end(), "Container membership document is not adopted");
        const auto id_it = std::ranges::find(identities, std::string_view{owner_target.path}, &WorkspaceDocumentIdentities::path);
        require_with_context(id_it != identities.end(), "Container membership identity source is missing");
        const bool blueprint = doc->root.type != ObjectType::area && doc->root.type != ObjectType::module;
        if (!blueprint) {
            candidate_identities[o].assign(id_it->objects().begin(), id_it->objects().end());
            if (!restoring) {
                std::erase_if(candidate_identities[o], [&](const auto& entry_id) { return detached(entry_id.object); });
            } else {
                const auto& members = compensating ? entry->memberships.members : effects.members;
                for (const auto& m : members) {
                    const auto* m_doc = owner_document(m.area);
                    if (!m_doc || m_doc->path != owner_target.path) { continue; }
                    const WorkspaceGraphRoot root_desc{m.object, 1, SerializationProfile::instance};
                    std::vector<WorkspaceGraph> graphs;
                    if (!collect_workspace_graphs(kernel::objects(), world, {&root_desc, 1}, graphs, error)) { return false; }
                    for (const auto& node : graphs[0].nodes) {
                        const auto* obj = kernel::objects().get_object_base(node.object);
                        require_with_context(obj && !obj->uuid.is_nil(), "Added container item descendant has no UUID");
                        candidate_identities[o].push_back({obj->uuid, node.object});
                    }
                }
                std::sort(candidate_identities[o].begin(), candidate_identities[o].end(),
                    [](const auto& a, const auto& b) { return a.uuid < b.uuid; });
                candidate_identities[o].erase(
                    std::unique(candidate_identities[o].begin(), candidate_identities[o].end(),
                        [](const auto& a, const auto& b) { return a.uuid == b.uuid; }),
                    candidate_identities[o].end());
            }
        }
        bindings.push_back({candidate_identities[o]});
        if (std::ranges::find(changed, doc->slot) == changed.end()) {
            changed.push_back(doc->slot);
            auto& next = next_bindings.emplace_back(authority().roots[doc->slot].bindings);
            if (!restoring) {
                std::erase_if(next.objects, [&](const auto& b) { return detached(b.object); });
            } else {
                const auto& members = compensating ? entry->memberships.members : effects.members;
                for (const auto& m : members) {
                    const auto* m_doc = owner_document(m.area);
                    if (!m_doc || m_doc->slot != doc->slot) { continue; }
                    const WorkspaceGraphRoot root_desc{m.object, 1,
                        blueprint ? SerializationProfile::blueprint : SerializationProfile::instance};
                    std::vector<WorkspaceGraph> graphs;
                    if (!collect_workspace_graphs(kernel::objects(), world, {&root_desc, 1}, graphs, error)) { return false; }
                    for (const auto& node : graphs[0].nodes) {
                        next.objects.push_back({node.object, doc->id});
                    }
                }
                std::ranges::sort(next.objects, {}, [](const auto& v) { return v.object.to_ull(); });
                next.objects.erase(std::unique(next.objects.begin(), next.objects.end(),
                                       [](const auto& a, const auto& b) { return a.object == b.object; }),
                    next.objects.end());
            }
        }
    }

    PreparedWorkspaceCheckpointUpdates updated;
    if (!prepare_workspace_membership_checkpoints(kernel::runtime(), kernel::strings(), identities,
            durable.operations, bindings, sources, updated, error)) { return false; }

    WorkspaceOperationCommit commit;
    commit.request = request;
    commit.operations = std::move(durable.encoded_operations);
    commit.history = std::move(durable.history);
    commit.documents.assign(updated.documents().begin(), updated.documents().end());
    std::vector<CatalogAreaRetention> reservations;
    for (const auto& row : commit.documents) {
        const auto doc = std::ranges::find(documents, row.path, &Document::path);
        require_with_context(doc != documents.end(), "Container checkpoint document is missing");
        reservations.push_back({doc->root, std::max(views->allocations[doc->slot].bytes, static_cast<uint32_t>(row.checkpoint_bytes)), true});
    }
    preflight_cut(changed);
    PreparedCatalogAreaRetentions retained;
    if (!prepare_catalog_area_retentions(*views, reservations, retained, error)) { return false; }
    ObjectHistoryChanges proposed;
    if (!describe_object_history_edits(history, native, proposed, error)) { return false; }
    std::vector<WorkspaceSubtreeReference> references;
    for (const auto& row : retained_updates) {
        if (!compensating) { references.push_back({proposed.receipt->reference, row.root}); }
    }
    PreparedWorkspaceMembershipRetention next_retention;
    if (!prepare_workspace_membership_retentions(kernel::objects(), membership_retention, retained_updates,
            references, proposed.receipt->expired, native.history_bytes_after(), next_retention, error)) { return false; }
    if (!store->commit_operations({&commit, 1}, {&output.outcome, 1}, error)) {
        fenced |= store->fenced();
        return false;
    }
    if (output.outcome.status != WorkspaceOutcomeStatus::committed) { return release_clean(error); }

    // Durable acceptance owns newly created items now.
    std::vector<ObjectHandle> placed_output = std::move(created_items);
    created_items.clear();
    if (!publish_object_history_edits(kernel::runtime(), kernel::strings(), primitives, texts, history, std::move(native), output.history)
        || !publish_workspace_checkpoint_updates(sources, std::move(updated))
        || !publish_catalog_area_retentions(*views, std::move(retained))) {
        return fail_after_acceptance(error, "Container membership publication failed after durable acceptance");
    }
    if (!equipment_creatures.empty()) {
        std::vector<PlacementAssignmentEffect> eq_effects;
        const auto& published_members = compensating ? entry->memberships.members : effects.members;
        for (const auto& m : published_members) {
            if (m.collection != WorkspaceCollection::equipment) { continue; }
            const InventoryPosition grid_pos{0, 0, inventory_slot_grid};
            const InventoryPosition slot_pos{0, 0, m.equip_slot};
            eq_effects.push_back({{m.area, m.object}, 0, 0,
                restoring ? grid_pos : slot_pos, restoring ? slot_pos : grid_pos});
        }
        if (!publish_equipment_policy_effects(eq_effects, error)) {
            return fail_after_acceptance(error, "Container equipment policy publication failed after durable acceptance");
        }
    }
    for (size_t i = 0; i < changed.size(); ++i) {
        authority().roots[changed[i]].bindings.objects.swap(next_bindings[i].objects);
        std::ranges::find(documents, changed[i], &Document::slot)->dirty = true;
    }
    if (!detached_handles.empty()) {
        for (auto& connection : transport->connections) {
            auto& fields = connection.authoring_fields;
            std::erase_if(fields.primitives, [&](const auto& row) { return detached(row.target.owner); });
            std::erase_if(fields.texts, [&](const auto& row) { return detached(row.owner); });
            std::erase_if(fields.spatial, [&](const auto& row) { return detached(row.owner); });
            std::erase_if(fields.spawns, detached);
            std::erase_if(fields.variables, [&](const auto& row) { return detached(row.owner); });
            std::erase_if(fields.placements, [&](const auto& row) { return detached(row.owner) || detached(row.item); });
        }
    }
    publish_cut(changed);
    if (!publish_workspace_membership_retentions(membership_retention, std::move(next_retention), error)) {
        return fail_after_acceptance(error, "Container retention publication failed after durable acceptance");
    }
    output.created = std::move(placed_output);
    return release_clean(error);
}

bool WorkspaceAuthoring::State::accept(WorkspaceAuthoring& host, const WorkspaceAuthoringGrant& grant, const WorkspaceIntent& submitted,
    const WorkspaceRequest& request, WorkspaceAuthoringResult& output, std::string& error)
{
    // Exact trusted stream admission precedes receipt lookup; epoch checks do
    // not, so a caller can recover its own accepted result after native eviction.
    require_with_context(grant.stream > 0 && grant.stream == submitted.stream && request.store_token == store->token(),
        "Workspace authoring request does not belong to the admitted stream/store");
    if (!store->query_outcomes({&request, 1}, {&output.outcome, 1}, error)) { return false; }
    if (output.outcome.status != WorkspaceOutcomeStatus::not_committed) { return true; }
    check();
    if (!maintain(error)) { return false; }
    if (grant.world != world || grant.generation != generation || submitted.assignments.propsets.world != world
        || submitted.assignments.propsets.generation != generation) {
        WorkspaceOperationCommit rejection;
        rejection.request = request;
        rejection.rejection = "Workspace authoring grant or request epoch is stale";
        const bool accepted = store->commit_operations({&rejection, 1}, {&output.outcome, 1}, error);
        fenced |= store->fenced();
        return accepted;
    }
    if (std::ranges::none_of(history.streams(), [&](const auto& row) { return row.stream == request.stream; })) {
        const ObjectHistoryStreamRegistration registration{request.stream, 0};
        if (!register_object_history_streams(history, {&registration, 1}, error)) { return false; }
    }
    const auto* compensation = submitted.kind == WorkspaceIntentKind::compensate ? history.find(submitted.compensation.reference) : nullptr;
    if (submitted.kind == WorkspaceIntentKind::remove_container_items || submitted.kind == WorkspaceIntentKind::place_container_items
        || (compensation && !compensation->memberships.members.empty()
            && compensation->memberships.members.front().collection >= WorkspaceCollection::inventory
            && compensation->memberships.members.front().collection <= WorkspaceCollection::store_weapons)) {
        return accept_container_memberships(host, grant, submitted, request, output, error);
    }
    if (submitted.kind == WorkspaceIntentKind::remove_members || submitted.kind == WorkspaceIntentKind::duplicate_members || submitted.kind == WorkspaceIntentKind::place_members || (compensation && !compensation->memberships.members.empty())) {
        return accept_memberships(grant, submitted, request, output, error);
    }
    AdmissionFailure failure = AdmissionFailure::unavailable;
    const auto reject_preparation = [&]() {
        if (failure != AdmissionFailure::rejected && failure != AdmissionFailure::conflict) { return false; }
        WorkspaceOperationCommit rejection;
        rejection.request = request;
        rejection.rejection = error;
        const bool accepted = store->commit_operations({&rejection, 1}, {&output.outcome, 1}, error);
        fenced |= store->fenced();
        return accepted;
    };
    const bool resource_prepared = submitted.kind == WorkspaceIntentKind::resource_records;
    const bool equipment_prepared = submitted.kind == WorkspaceIntentKind::equip_items;
    WorkspaceIntent derived;
    WorkspacePlacementSourceCuts resource_cuts;
    std::vector<InventoryPlacementTarget> derived_placement_grants;
    if (equipment_prepared) {
        failure = AdmissionFailure::rejected;
        std::vector<PlacementAssignment> resolved;
        for (const auto& action : submitted.equipment) {
            const InventoryPlacementTarget primary{action.creature, action.item};
            if (!std::ranges::binary_search(grant.placements, primary)) {
                error = "Equipment action requires explicit inventory scope";
                return reject_preparation();
            }
            if (action.expected_equipped != ObjectHandle{} && action.expected_equipped != action.item) {
                const InventoryPlacementTarget displaced{action.creature, action.expected_equipped};
                if (!std::ranges::binary_search(grant.placements, displaced)) {
                    error = "Equipment swap requires explicit scope for the equipped item";
                    return reject_preparation();
                }
            }
            const auto* creature = kernel::objects().get<Creature>(action.creature);
            if (!creature || creature->handle() != action.creature) {
                failure = AdmissionFailure::conflict;
                error = "Equipment Creature is stale";
                return reject_preparation();
            }
            const auto* current_equipped = get_equipped_item(creature, static_cast<EquipIndex>(action.slot));
            const ObjectHandle live_equipped = current_equipped ? current_equipped->handle() : ObjectHandle{};
            if (live_equipped != action.expected_equipped) {
                failure = AdmissionFailure::conflict;
                error = "Equipment slot changed on the server";
                return reject_preparation();
            }
            std::optional<EquipmentChangeBatch> batch;
            if (action.equip) {
                if (!can_equip_item_policy(action.item, static_cast<EquipIndex>(action.slot))) {
                    error = "Item is incompatible with the selected equipment slot";
                    return reject_preparation();
                }
                const auto& inv = creature->inventory();
                const auto inv_row = std::ranges::find_if(inv.items, [&](const InventoryItem& entry) {
                    return entry.item.is<ObjectHandle>() && entry.item.as<ObjectHandle>() == action.item;
                });
                if (inv_row == inv.items.end() || inv_row->pos_x != action.x || inv_row->pos_y != action.y) {
                    failure = AdmissionFailure::conflict;
                    error = "Inventory item moved or is unavailable for equipping";
                    return reject_preparation();
                }
                const std::array changes{EquipmentChange{static_cast<int32_t>(action.slot), live_equipped, action.item}};
                batch = prepare_equipment_changes(action.creature, changes);
                if (!batch) {
                    error = "Cannot equip item: incompatible layout or insufficient inventory space";
                    return reject_preparation();
                }
            } else {
                const std::array changes{EquipmentChange{static_cast<int32_t>(action.slot), action.item, ObjectHandle{}}};
                std::array<InventoryPlacement, 1> explicit_cell{};
                std::span<const InventoryPlacement> cells{};
                if (action.has_cell) {
                    explicit_cell[0] = {action.item, creature->inventory().xy_to_slot(action.x, action.y)};
                    cells = explicit_cell;
                }
                batch = prepare_equipment_changes(action.creature, changes, cells);
                if (!batch) {
                    error = "Cannot unequip item: inventory space is occupied or full";
                    return reject_preparation();
                }
            }
            const auto find_pos = [](const EquipmentState& st, ObjectHandle h) -> std::optional<InventoryPosition> {
                for (uint8_t s = 0; s < 18; ++s) {
                    if (st.equipment[s].is<ObjectHandle>() && st.equipment[s].as<ObjectHandle>() == h) {
                        return InventoryPosition{0, 0, s};
                    }
                }
                for (const auto& entry : st.inventory) {
                    if (entry.item.is<ObjectHandle>() && entry.item.as<ObjectHandle>() == h) {
                        return InventoryPosition{entry.pos_x, entry.pos_y, inventory_slot_grid};
                    }
                }
                return std::nullopt;
            };
            std::vector<ObjectHandle> participating{action.item};
            if (action.expected_equipped != ObjectHandle{} && action.expected_equipped != action.item) {
                participating.push_back(action.expected_equipped);
            }
            for (const auto item_handle : participating) {
                const auto before_pos = find_pos(batch->before, item_handle);
                const auto after_pos = find_pos(batch->after, item_handle);
                if (!before_pos || !after_pos) {
                    error = "Equipment transition produced invalid item location";
                    return reject_preparation();
                }
                if (*before_pos == *after_pos) { continue; }
                const InventoryPlacementTarget target{action.creature, item_handle};
                const auto versions = texts.placement_rows();
                const auto vfound = std::ranges::lower_bound(versions, target, {}, &PlacementSlotVersion::target);
                const uint64_t ver = vfound != versions.end() && vfound->target == target ? vfound->version : 1;
                resolved.push_back({target, ver, *before_pos, *after_pos});
                derived_placement_grants.push_back(target);
            }
        }
        std::ranges::sort(derived_placement_grants);
        derived_placement_grants.erase(std::unique(derived_placement_grants.begin(), derived_placement_grants.end()), derived_placement_grants.end());
        derived = submitted;
        derived.kind = WorkspaceIntentKind::assign;
        derived.equipment.clear();
        derived.assignments.placements = std::move(resolved);
    } else if (resource_prepared) {
        failure = AdmissionFailure::rejected;
        std::vector<PropsetGrantedField> targets;
        std::vector<ObjectHandle> destinations;
        for (const auto& row : submitted.resource_records) {
            targets.push_back(row.target);
            destinations.push_back(row.target.owner);
        }
        PropsetRecordAssignmentBatch captured;
        if (!capture_propset_record_assignments(kernel::runtime(), authority().propset_bindings,
                grant.records, primitives, targets, captured, error)) { return reject_preparation(); }
        const auto declarations = kernel::runtime().profile_resource_preparations();
        const auto& schemas = authority().propset_bindings.manifest().schemas;
        std::vector<smalls::ProfileResourceSelection> selections;
        for (size_t i = 0; i < submitted.resource_records.size(); ++i) {
            const auto& row = submitted.resource_records[i];
            const auto action = std::ranges::find(declarations, row.action, &smalls::ProfileResourcePreparation::name);
            const auto& schema = schemas[row.target.schema - 1]; // Capture validated these indices and grants.
            if (action == declarations.end() || action->schema_name != schema.name
                || action->field_name != schema.fields[row.target.field - 1].name) {
                error = "Resource preparation action does not match destination field";
                return reject_preparation();
            }
            if (captured.fields[i].version != row.version) {
                failure = AdmissionFailure::conflict;
                error = "Resource preparation destination revision changed";
                return reject_preparation();
            }
            selections.push_back({row.target.owner, uint32_t(action - declarations.begin()), row.first, row.count});
        }
        // Adopt destinations before freezing source cuts: identity bootstrap may
        // checkpoint shared files and must not invalidate an already prepared cut.
        auto needed = needed_sources(destinations);
        while (!needed.empty()) {
            if (!adopt(needed, error)) { return false; }
            needed = needed_sources(destinations);
        }
        std::vector<Resource> resources;
        for (const auto& source : submitted.resources) {
            resources.emplace_back(Resref{source.name}, static_cast<ResourceType::type>(source.type));
        }
        std::vector<smalls::ProfileRecordCandidate> candidates;
        if (!prepare_workspace_resource_records(host, selections, resources, candidates, resource_cuts, error)) { return reject_preparation(); }
        require_with_context(candidates.size() == captured.fields.size(), "Prepared resource candidate count differs");
        for (size_t i = 0; i < candidates.size(); ++i) {
            auto& candidate = candidates[i];
            const auto& declaration = declarations[selections[i].action];
            if (candidate.owner != targets[i].owner || candidate.schema != declaration.schema || candidate.field != declaration.field
                || candidate.generation != kernel::runtime().propset_generation() || candidate.expected != captured.fields[i].expected) {
                failure = AdmissionFailure::conflict;
                error = "Resource preparation destination changed during source resolution";
                return reject_preparation();
            }
            captured.fields[i].desired = std::move(candidate.desired);
        }
        derived = submitted;
        derived.kind = WorkspaceIntentKind::assign;
        derived.resources.clear();
        derived.resource_records.clear();
        derived.assignments.records = std::move(captured);
    }
    const auto& input = (resource_prepared || equipment_prepared) ? derived : submitted;
    const auto placement_grants = equipment_prepared ? std::span<const InventoryPlacementTarget>{derived_placement_grants} : grant.placements;
    const auto prepare = [&](PreparedObjectHistory& native) {
        PropsetArrayAssignmentBatch inverse_arrays;
        const auto* candidate_arrays = &input.assignments.arrays;
        if (compensation && !compensation->effects.arrays.fields.empty()) {
            if (!reverse_propset_array_assignments(authority().propset_bindings, compensation->effects.arrays, inverse_arrays, error)) { return false; }
            candidate_arrays = &inverse_arrays;
        }
        if (!candidate_arrays->fields.empty()
            && !validate_propset_array_assignments(kernel::runtime(), authority().propset_bindings,
                grant.arrays, primitives, *candidate_arrays, error, &failure)) { return false; }
        PropsetRecordAssignmentBatch inverse_records;
        const auto* candidate_records = &input.assignments.records;
        if (compensation && !compensation->effects.records.fields.empty()) {
            if (!reverse_propset_record_assignments(authority().propset_bindings, compensation->effects.records, inverse_records, error)) { return false; }
            candidate_records = &inverse_records;
        }
        if (!candidate_records->fields.empty()
            && !validate_propset_record_assignments(kernel::runtime(), authority().propset_bindings,
                grant.records, primitives, *candidate_records, error, &failure, input.kind == WorkspaceIntentKind::assign && !resource_prepared)) { return false; }
        const ObjectHistoryRequest identity{request.stream, request.sequence};

        // World-space spawn points are dependent on owner translation. Position
        // permission authorizes this transform, never arbitrary peer point edits.
        ObjectAssignmentBatch checked;
        if (!grant.spawns.empty() && !capture_object_assignments(kernel::runtime(), kernel::strings(), authority().propset_bindings, authority().text_bindings, {}, {}, primitives, texts, {}, {}, checked, error, {}, {}, grant.spawns, {})) { return false; }
        std::vector<ObjectHandle> spawn_grants(grant.spawns.begin(), grant.spawns.end());
        const auto* compensated = input.kind == WorkspaceIntentKind::compensate ? history.find(input.compensation.reference) : nullptr;
        for (const auto& target : grant.spatial) {
            if (target.field != ObjectSpatialField::position) { continue; }
            if (input.kind == WorkspaceIntentKind::assign || (compensated && std::ranges::any_of(compensated->effects.spatial, [&](const auto& row) { return row.target == target; }))) {
                spawn_grants.push_back(target.owner);
            }
        }
        for (const auto& row : input.assignments.spawns) {
            if (!std::ranges::binary_search(grant.spawns, row.target)) {
                failure = AdmissionFailure::rejected;
                error = "Spawn array assignment requires an explicit owner grant";
                return false;
            }
        }
        std::ranges::sort(spawn_grants);
        spawn_grants.erase(std::unique(spawn_grants.begin(), spawn_grants.end()), spawn_grants.end());
        ObjectAssignmentBatch expanded;
        const ObjectAssignmentBatch* assignments = &input.assignments;
        if (input.kind == WorkspaceIntentKind::assign) {
            std::vector<ObjectHandle> selected;
            std::vector<glm::vec3> deltas;
            for (const auto& row : input.assignments.spatial) {
                if (row.target.field != ObjectSpatialField::position
                    || !std::ranges::binary_search(spawn_grants, row.target.owner)) { continue; }
                if (std::ranges::any_of(input.assignments.spawns, [&](const auto& points) { return points.target == row.target.owner; })) {
                    failure = AdmissionFailure::rejected;
                    error = "Explicit spawn edits cannot overlap dependent position translation";
                    return false;
                }
                const auto delta = row.desired - row.expected;
                if (delta == glm::vec3{0}) { continue; }
                const auto* geometry = kernel::objects().components().find_geometry(row.target.owner);
                if (!geometry || geometry->spawn_points.empty()) { continue; }
                selected.push_back(row.target.owner);
                deltas.push_back(delta);
            }
            if (!selected.empty()) {
                ObjectAssignmentBatch captured;
                if (!capture_object_assignments(kernel::runtime(), kernel::strings(), authority().propset_bindings,
                        authority().text_bindings, {}, {}, primitives, texts, {}, {}, captured, error,
                        {}, {}, spawn_grants, selected)) { return false; }
                expanded = input.assignments;
                for (size_t i = 0; i < captured.spawns.size(); ++i) {
                    for (auto& point : captured.spawns[i].desired) {
                        point.position += deltas[i];
                    }
                }
                expanded.spawns.insert(expanded.spawns.end(), std::make_move_iterator(captured.spawns.begin()), std::make_move_iterator(captured.spawns.end()));
                assignments = &expanded;
            }
        }
        return input.kind == WorkspaceIntentKind::assign
            ? prepare_object_history_edits(kernel::runtime(), kernel::strings(), authority().propset_bindings,
                  authority().text_bindings, grant.primitives, grant.texts, primitives, texts, history,
                  identity, *assignments, input.discards, native, error, &failure, grant.spatial, spawn_grants, grant.variables, placement_grants, &authority().tile_bindings, grant.tiles, grant.arrays, grant.records)
            : prepare_object_history_compensations(kernel::runtime(), kernel::strings(), authority().propset_bindings,
                  authority().text_bindings, grant.primitives, grant.texts, primitives, texts, history,
                  identity, input.compensation, native, error, &failure, grant.spatial, spawn_grants, grant.variables, placement_grants, &authority().tile_bindings, grant.tiles, grant.arrays, grant.records);
    };
    PreparedObjectHistory native;
    if (!prepare(native)) { return reject_preparation(); }
    const auto owners = changed_owners(native.effects());
    auto source_owners = owners;
    for (const auto& row : native.effects().dependencies.fields) {
        source_owners.push_back(row.target.owner);
    }
    std::ranges::sort(source_owners);
    source_owners.erase(std::unique(source_owners.begin(), source_owners.end()), source_owners.end());
    auto needed = needed_sources(source_owners);
    if (!needed.empty()) {
        native = {}; // Bootstrap/checkpoint must never retain native edit borrows.
        do {
            if (!adopt(needed, error)) { return false; }
            // A prerequisite checkpoint may have released previously adopted
            // clean inputs. Re-adopt those exact refreshed files before capture.
            needed = needed_sources(source_owners);
        } while (!needed.empty());
        if (!prepare(native)) {
            const auto diagnostic = error;
            if (!release_clean(error)) { return false; }
            error = diagnostic;
            return reject_preparation();
        }
    }
    WorkspaceHistoryChanges durable;
    if (!prepare_workspace_history(kernel::runtime(), authority().propset_bindings, authority().text_bindings,
            identities, history, native, durable, error, &authority().tile_bindings)) { return false; }
    WorkspaceOperationCommit commit;
    commit.request = request;
    commit.operations = std::move(durable.encoded_operations);
    commit.history = std::move(durable.history);
    PreparedWorkspaceCheckpointUpdates updated;
    PreparedCatalogAreaRetentions retained;
    std::vector<uint32_t> changed;
    std::array<ViewAreaCut, 16> spatial;
    if (!owners.empty()) {
        if (!prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities,
                durable.operations, sources, updated, error)) { return false; }
        commit.documents.assign(updated.documents().begin(), updated.documents().end());
        std::vector<CatalogAreaRetention> reservations;
        for (const auto& row : commit.documents) {
            const auto found = std::ranges::find(documents, row.path, &Document::path);
            require_with_context(found != documents.end(), "Workspace changed document is not adopted");
            reservations.push_back({found->root, std::max(views->allocations[found->slot].bytes, static_cast<uint32_t>(row.checkpoint_bytes)), true});
            changed.push_back(found->slot);
        }
        preflight_cut(changed);
        if (!prepare_catalog_area_retentions(*views, reservations, retained, error)) { return false; }
        require_with_context(changed.size() <= spatial.size(), "Spatial publication exceeds root limit");
        if (!prepare_spatial_cuts(native.effects(), changed, std::span{spatial}.first(changed.size()), error)) { return false; }
        if (!prepare_tile_cuts(native.tile_rows(), changed, std::span{spatial}.first(changed.size()))) { return false; }
    }
    PreparedWorkspaceMembershipRetention membership_retained;
    if (!membership_retention.roots().empty()) {
        ObjectHistoryChanges proposed;
        if (!describe_object_history_edits(history, native, proposed, error)) { return false; }
        if (proposed.receipt->expired.empty()) {
            // Ordinary edits need a budget check, not a copy of unchanged retention tables.
            require_with_context(native.history_bytes_after() <= object_history_bytes_limit
                    && membership_retention.bytes() <= object_history_bytes_limit - native.history_bytes_after(),
                "Combined object history and retained subtrees exceed budget");
        } else if (!prepare_workspace_membership_retentions(kernel::objects(), membership_retention, {}, {},
                       proposed.receipt->expired, native.history_bytes_after(), membership_retained, error)) {
            return false;
        }
    }
    if (resource_prepared && !validate_placement_sources(resource_cuts, error)) {
        native = {};
        failure = AdmissionFailure::conflict;
        return reject_preparation();
    }
    if (!store->commit_operations({&commit, 1}, {&output.outcome, 1}, error)) {
        fenced |= store->fenced();
        return false;
    }
    if (output.outcome.status != WorkspaceOutcomeStatus::committed) { return release_clean(error); }
    const auto committed_placements = native.effects().placements;
    if (!publish_object_history_edits(kernel::runtime(), kernel::strings(), primitives, texts, history,
            std::move(native), output.history)) {
        return fail_after_acceptance(error, "Workspace native/history publication failed after durable acceptance");
    }
    if (!committed_placements.empty() && !publish_equipment_policy_effects(committed_placements, error)) {
        return fail_after_acceptance(error, "Workspace equipment policy publication failed after durable acceptance");
    }
    if (membership_retained.ready()
        && !publish_workspace_membership_retentions(membership_retention, std::move(membership_retained), error)) {
        return fail_after_acceptance(error, "Workspace subtree release failed after durable acceptance");
    }
    if (!owners.empty()) {
        if (!publish_workspace_checkpoint_updates(sources, std::move(updated))
            || !publish_catalog_area_retentions(*views, std::move(retained))) {
            return fail_after_acceptance(error, "Workspace source/retention publication failed after durable acceptance");
        }
        for (size_t i = 0; i < changed.size(); ++i) {
            const auto found = std::ranges::find(documents, changed[i], &Document::slot);
            found->dirty = true;
            found->tiles_dirty |= !spatial[i].tiles.empty();
        }
        publish_cut(changed, std::span{spatial}.first(changed.size()));
    }
    return release_clean(error);
}

WorkspaceAuthoring::WorkspaceAuthoring() = default;
WorkspaceAuthoring::~WorkspaceAuthoring() = default;
bool WorkspaceAuthoring::ready() const noexcept { return state_ && !state_->fenced && state_->store->ready() && !state_->store->fenced(); }
bool WorkspaceAuthoring::fenced() const noexcept { return state_ && (state_->fenced || state_->store->fenced()); }
const ObjectHistory* WorkspaceAuthoring::history() const noexcept { return state_ ? &state_->history : nullptr; }

bool initialize_workspace_authoring(WorkspaceStore& store, const fs::path& project, CatalogViews& views,
    BrowserCatalog& catalog, Transport& transport, WorkspaceAuthoring& output, std::string& error)
{
    ERRARE("[server/authoring] initialize world={} head={}", catalog.world, store.commit_sequence());
    error.clear();
    try {
        require_with_context(!output.state_ && store.ready() && !store.fenced() && !store.pending_sequence()
                && store.commit_sequence() == store.files_sequence(),
            "Workspace authoring requires an uninitialized owner and clean recovered store");
        auto state = std::make_unique<WorkspaceAuthoring::State>();
        state->project = fs::canonical(project);
        require_with_context(store.owns_project(state->project), "Workspace authoring project differs from storage owner");
        state->store = &store;
        state->views = &views;
        state->catalog = &catalog;
        state->transport = &transport;
        state->world = catalog.world;
        state->generation = views.authority.propset_bindings.manifest().generation;
        state->services = kernel::services().generation();
        state->runtime = kernel::runtime().propset_generation();
        state->catalog_generation = catalog.generation;
        require_with_context(kernel::config().profile() && state->world && state->generation, "Workspace authoring profile/schema is unavailable");
        state->profile = *kernel::config().profile();
        state->check();
        std::vector<ObjectHistoryReference> expired;
        if (!bind_propset_versions(kernel::runtime(), views.authority.propset_bindings, {}, state->primitives, error)
            || !bind_object_field_versions(kernel::runtime(), views.authority.text_bindings, {}, state->texts, error)
            || !bind_object_history(views.authority.propset_bindings, views.authority.text_bindings, state->history, expired, error)) { return false; }
        state->documents.reserve(workspace_file_limit);
        state->identities.reserve(workspace_file_limit);
        if (!store.retire_history(error)) { return false; }
        output.state_ = std::move(state);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool maintain_workspace_authoring(WorkspaceAuthoring& owner, std::string& error)
{
    ERRARE("[server/authoring] maintain native lifetime history");
    error.clear();
    try {
        require_with_context(owner.state_ != nullptr, "Workspace authoring is not initialized");
        return owner.state_->maintain(error);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool attach_workspace_authoring(Transport& transport, WorkspaceAuthoring& owner, std::string& error)
{
    ERRARE("[server/authoring] attach transport");
    error.clear();
    try {
        require_with_context(owner.state_ && transport.sockets && !transport.authoring
                && transport.run_mode == RunMode::edit_workspace
                && (transport.connections.empty() || transport.toolset_text_authoring)
                && std::ranges::none_of(transport.connections, [](const auto& peer) { return peer.workspace_stream != 0; }),
            "Workspace authoring attachment requires an edit host, initialized owner and no edit streams");
        const auto& state = *owner.state_;
        state.check();
        require_with_context(state.transport == &transport && state.store == transport.workspace
                && state.catalog == transport.browser && state.views == transport.catalog_views,
            "Workspace authoring attachment has different native owners");
        transport.authoring = &owner;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool resolve_workspace_variable_targets(std::span<const ScalarVariableTarget> input,
    std::span<ScalarVariableTarget> output, std::string& error)
{
    ERRARE("[server/authoring] resolve {} new variable names", input.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size() && input.size() <= scalar_variable_page_limit,
            "Invalid variable destination capacity");
        using Key = std::pair<std::string_view, ScalarVariableType>;
        struct OwnerKeys {
            ObjectHandle owner;
            std::vector<Key> keys;
        };
        std::vector<OwnerKeys> owners;
        owners.reserve(scalar_variable_batch_limit);
        std::vector<ScalarVariableTarget> staged;
        staged.reserve(input.size());
        size_t bytes = 0;
        for (const auto& row : input) {
            ERRARE("[server/authoring] variable destination owner={} name='{}'", row.owner.to_ull(), std::string_view{row.name});
            require_with_context(valid_scalar_variable_selection({row.owner})
                    && row.type >= ScalarVariableType::integer && row.type <= ScalarVariableType::string
                    && !row.name.empty() && row.name.size() <= scalar_variable_text_limit
                    && row.name.find('\0') == row.name.npos && string::valid_utf8(row.name),
                "Invalid new variable target");
            auto found = std::ranges::find(owners, row.owner, &OwnerKeys::owner);
            if (found == owners.end()) {
                require_with_context(owners.size() < scalar_variable_batch_limit, "New variable targets exceed 16 owners");
                const auto* object = kernel::objects().get_object_base(row.owner);
                require_with_context(object && object->handle() == row.owner, "New variable owner is stale");
                const auto* module = object->as_module();
                const auto* locals = module ? &module->locals : kernel::objects().components().find_locals(row.owner);
                auto& entry = owners.emplace_back(row.owner);
                if (locals) {
                    for (const auto& [name, value] : *locals) {
                        for (const auto type : {ScalarVariableType::integer, ScalarVariableType::floating, ScalarVariableType::string}) {
                            if (value.flags.test(static_cast<uint8_t>(type))) { entry.keys.emplace_back(std::string_view{name}, type); }
                        }
                    }
                    std::ranges::sort(entry.keys);
                }
                found = std::prev(owners.end());
            }
            auto resolved = row;
            const auto occupied = [&] {
                return std::ranges::binary_search(found->keys, Key{resolved.name, resolved.type})
                    || std::ranges::find(staged, resolved) != staged.end();
            };
            size_t suffix = 2;
            while (occupied()) {
                require_with_context(suffix - 2 <= found->keys.size() + staged.size(), "Variable suffix search exceeded occupied slots");
                resolved.name = row.name + "_" + std::to_string(suffix++);
                require_with_context(resolved.name.size() <= scalar_variable_text_limit, "Resolved variable name exceeds 16 KiB");
            }
            require_with_context(resolved.name.size() <= scalar_variable_bytes_limit - bytes, "Resolved variable names exceed 1 MiB");
            bytes += resolved.name.size();
            staged.push_back(std::move(resolved));
        }
        static_assert(std::is_nothrow_move_assignable_v<ScalarVariableTarget>);
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_workspace_assignments(WorkspaceAuthoring& owner, const WorkspaceAuthoringGrant& grant,
    std::span<const PropsetRequestedField> primitives, std::span<const TextFieldSelection> texts,
    ObjectAssignmentBatch& output, std::string& error, std::span<const ObjectSpatialTarget> spatial, std::span<const ObjectHandle> spawns, std::span<const ScalarVariableTarget> variables, std::span<const InventoryPlacementTarget> placements, std::span<const TileFieldTarget> tiles, std::span<const TileGridIdentity> tile_grids, std::span<const PropsetGrantedField> arrays, std::span<const PropsetRequestedField> dependencies, std::span<const PropsetGrantedField> records)
{
    ERRARE("[server/authoring] capture stream={} primitives={} texts={}", grant.stream, primitives.size(), texts.size());
    error.clear();
    try {
        require_with_context(owner.state_ != nullptr, "Workspace authoring is not initialized");
        auto& state = *owner.state_;
        state.check();
        require_with_context(grant.stream > 0 && grant.world == state.world && grant.generation == state.generation,
            "Workspace authoring capture grant epoch differs");
        require_with_context(placements.size() <= inventory_placement_rows_limit
                && (placements.empty() || (records.empty() && arrays.empty() && primitives.empty() && texts.empty() && spatial.empty() && spawns.empty() && variables.empty())),
            "Invalid or mixed placement capture request");
        require_with_context(tiles.empty() == tile_grids.empty()
                && (tiles.empty() || (records.empty() && arrays.empty() && primitives.empty() && texts.empty() && spatial.empty() && spawns.empty() && variables.empty() && placements.empty())),
            "Invalid or mixed tile capture request");
        require_with_context(primitives.size() <= smalls::propset_snapshot_fields_limit
                && arrays.size() <= smalls::propset_snapshot_fields_limit - primitives.size()
                && records.size() <= smalls::record_snapshot_batch_limit
                && records.size() <= smalls::propset_snapshot_fields_limit - primitives.size() - arrays.size(),
            "Combined capture fields exceed 128");
        for (const auto& array : arrays) {
            require_with_context(std::ranges::none_of(primitives, [&](const auto& field) { return field.target == array; }),
                "Whole-array capture overlaps an element selection");
        }
        require_with_context(dependencies.size() <= smalls::propset_snapshot_fields_limit - primitives.size() - arrays.size() - records.size()
                && (dependencies.empty() || (arrays.empty() && placements.empty() && tiles.empty())),
            "Invalid dependency capture count or mutation families");
        for (size_t i = 0; i < dependencies.size(); ++i) {
            require_with_context(std::ranges::none_of(primitives, [&](const auto& row) { return row.target == dependencies[i].target; }),
                "Dependency capture overlaps a written field");
            for (size_t j = 0; j < i; ++j) {
                require_with_context(dependencies[j].target != dependencies[i].target, "Repeated dependency capture field");
            }
        }
        for (const auto& record : records) {
            require_with_context(std::ranges::none_of(primitives, [&](const auto& row) { return row.target == record; })
                    && std::ranges::find(arrays, record) == arrays.end()
                    && std::ranges::none_of(dependencies, [&](const auto& row) { return row.target == record; }),
                "Record capture overlaps another field selection");
        }
        ObjectAssignmentBatch staged;
        if (!capture_object_assignments(kernel::runtime(), kernel::strings(), state.authority().propset_bindings,
                state.authority().text_bindings, grant.primitives, grant.texts, state.primitives, state.texts,
                primitives, texts, staged, error, grant.spatial, spatial, grant.spawns, spawns, grant.variables, variables)) { return false; }
        if (!dependencies.empty()) {
            if (!capture_propset_dependencies(kernel::runtime(), state.authority().propset_bindings,
                    grant.primitives, state.primitives, dependencies, staged.dependencies, error)) { return false; }
            require_with_context(staged.dependencies.versions.size() <= propset_assignment_elements_limit - staged.propsets.versions.size(),
                "Combined dependency capture exceeds element limit");
        }
        staged.placements.resize(placements.size());
        if (!placements.empty() && !capture_inventory_assignment_rows(kernel::runtime(), state.authority().text_bindings, state.texts, grant.placements, placements, staged.placements, error)) { return false; }
        if (!tiles.empty() && !capture_tile_assignments(kernel::runtime(), state.authority().tile_bindings, state.texts, grant.tiles, tile_grids, tiles, staged.tiles, error)) { return false; }
        if (!arrays.empty()) {
            if (!capture_propset_array_assignments(kernel::runtime(), state.authority().propset_bindings,
                    grant.arrays, state.primitives, arrays, staged.arrays, error)) { return false; }
        }
        if (!records.empty() && !capture_propset_record_assignments(kernel::runtime(), state.authority().propset_bindings, grant.records, state.primitives, records, staged.records, error)) { return false; }
        if (!records.empty() || !arrays.empty() || !dependencies.empty()) {
            std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> owners{};
            size_t count = 0;
            const auto add_owner = [&](ObjectHandle handle) {
                const auto used = std::span{owners}.first(count);
                if (std::ranges::find(used, handle) != used.end()) { return; }
                require_with_context(count < owners.size(), "Combined capture exceeds 16 owners");
                owners[count++] = handle;
            };
            for (const auto& row : primitives) {
                add_owner(row.target.owner);
            }
            for (const auto& row : texts) {
                add_owner(row.owner);
            }
            for (const auto& row : spatial) {
                add_owner(row.owner);
            }
            for (const auto row : spawns) {
                add_owner(row);
            }
            for (const auto& row : variables) {
                add_owner(row.owner);
            }
            for (const auto& row : records) {
                add_owner(row.owner);
            }
            for (const auto& row : arrays) {
                add_owner(row.owner);
            }
            for (const auto& row : dependencies) {
                add_owner(row.target.owner);
            }
        }
        if (!records.empty() || !arrays.empty()) {
            size_t values = 0;
            for (const auto* side : {&staged.propsets.expected, &staged.propsets.desired, &staged.arrays.expected, &staged.arrays.desired, &staged.dependencies.expected}) {
                const auto size = side->integers.size() + side->reals.size() + side->booleans.size() + side->resources.size();
                require_with_context(size <= propset_assignment_elements_limit - values, "Combined capture exceeds 16384 values");
                values += size;
            }
            for (const auto& row : staged.records.fields) {
                for (const auto* side : {&row.expected, &row.desired}) {
                    const auto size = side->integers.size() + side->reals.size() + side->booleans.size() + side->strings.size();
                    require_with_context(size <= propset_assignment_elements_limit - values, "Combined capture exceeds 16384 values");
                    values += size;
                }
            }
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceAuthoring::State::capture_removals(const WorkspaceAuthoringGrant& grant,
    std::span<const WorkspaceAreaMemberGrant> input, std::vector<WorkspaceAreaMemberArchive>& output, std::string& error)
{
    ERRARE("[server/authoring] capture removal stream={} count={}", grant.stream, input.size());
    error.clear();
    try {
        auto& state = *this;
        state.check();
        require_with_context(grant.stream > 0 && grant.world == state.world && grant.generation == state.generation,
            "Workspace removal grant epoch differs");
        require_with_context(!input.empty() && input.size() <= 128 && grant.removals.size() <= 128
                && std::ranges::is_sorted(grant.removals)
                && std::adjacent_find(grant.removals.begin(), grant.removals.end()) == grant.removals.end(),
            "Invalid removal capture or grant capacity/order");
        std::vector<ObjectHandle> roots, selected;
        std::vector<WorkspaceGraphRoot> graph_roots;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[server/authoring] removal area={} child={}", row.area.to_ull(), row.object.to_ull());
            require_with_context((!i || input[i - 1] < row) && std::ranges::binary_search(grant.removals, row),
                "Removal target is unordered, repeated or not granted");
            require_with_context(row.area.type == ObjectType::area && kernel::objects().valid(row.area)
                    && kernel::objects().valid(row.object)
                    && area_membership_index(row.object.type) < area_membership_types.size()
                    && std::ranges::find(selected, row.object) == selected.end(),
                "Removal target is stale, unsupported or repeated");
            if (roots.empty() || roots.back() != row.area) {
                require_with_context(roots.size() < 16, "Removal capture exceeds 16 Areas");
                roots.push_back(row.area);
                graph_roots.push_back({row.area, static_cast<uint32_t>(roots.size()), SerializationProfile::instance});
            }
            selected.push_back(row.object);
        }
        std::vector<WorkspaceGraph> graphs;
        if (!collect_workspace_graphs(kernel::objects(), state.world, graph_roots, graphs, error)) { return false; }
        for (const auto& row : input) {
            const auto root = std::ranges::lower_bound(roots, row.area) - roots.begin();
            const auto& graph = graphs[root];
            const auto node = std::ranges::find(graph.nodes, row.object, &WorkspaceGraphNode::object);
            require_with_context(node != graph.nodes.end() && node->parent == 0 && !node->reference,
                "Removal target is not a direct authored member of its granted Area");
        }
        auto needed = state.needed_sources(roots);
        while (!needed.empty()) {
            if (!state.adopt(needed, error)) { return false; }
            needed = state.needed_sources(roots);
        }
        std::vector<WorkspaceAreaMemberArchive> archives;
        if (!capture_workspace_area_members(kernel::objects(), state.world, state.sources, selected, archives, error)) { return false; }
        output = std::move(archives);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_workspace_removals(WorkspaceAuthoring& owner, const WorkspaceAuthoringGrant& grant,
    std::span<const WorkspaceAreaMemberGrant> input, std::vector<WorkspaceMemberComparison>& output, std::string& error)
{
    try {
        require_with_context(owner.state_ != nullptr, "Workspace authoring is not initialized");
        auto& state = *owner.state_;
        std::vector<WorkspaceAreaMemberArchive> archives;
        if (!state.capture_removals(grant, input, archives, error)) { return false; }
        std::vector<WorkspaceMemberComparison> staged;
        staged.reserve(archives.size());
        for (size_t i = 0; i < archives.size(); ++i) {
            const auto& row = archives[i];
            require_with_context(row.area == input[i].area && row.object == input[i].object
                    && row.membership_revision > 0 && row.membership_revision < UINT64_MAX,
                "Removal capture membership changed or collection revision exhausted");
            staged.push_back({row.area, row.object, row.membership_revision, row.index, detail::workspace_digest(row.bytes)});
        }
        if (!state.release_clean(error)) { return false; }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

namespace {
// Shared owner-thread acquisition/composition; callers supply validated context.
bool prepare_resource_archives(WorkspaceAuthoring& owner, uint64_t world, uint64_t generation,
    std::span<const Resource> input, std::span<nlohmann::json> output, std::span<ObjectType> types,
    WorkspacePlacementSourceCuts& comparison, std::string& error)
{
    std::array<BlueprintResourceRoot, browser_request_limit> requests;
    std::array<uint32_t, browser_request_limit> ids;
    for (size_t i = 0; i < input.size(); ++i) {
        ids[i] = static_cast<uint32_t>(i + 1);
        requests[i] = {ids[i], input[i]};
    }
    CatalogBlueprintSources sources;
    if (!read_resource_blueprints(world, generation, std::span{requests}.first(input.size()), sources, error)) { return false; }
    CatalogBlueprints templates;
    templates.world = sources.data().world;
    templates.generation = sources.data().generation;
    templates.service_generation = sources.data().service_generation;
    templates.resource_generation = sources.data().resource_generation;
    std::array<ObjectHandle, browser_request_limit> loaded;
    if (!load_catalog_blueprints(templates, sources, std::span{loaded}.first(input.size()), error)) { return false; }
    bool released = false;
    auto cleanup = scope_exit([&] {
        if (released) { return; }
        std::string diagnostic;
        if (!release_catalog_blueprints(templates, std::span{ids}.first(input.size()), diagnostic)) {
            LOG_F(ERROR, "[server/authoring] preview template cleanup: {}", diagnostic);
        }
    });
    std::array<nlohmann::json, browser_request_limit> archives;
    WorkspacePlacementSourceCuts cuts;
    if (!compose_workspace_placement_archives(owner, templates, sources, std::span{archives}.first(input.size()), cuts, error)) { return false; }
    if (!release_catalog_blueprints(templates, std::span{ids}.first(input.size()), error)) { return false; }
    released = true;
    for (size_t i = 0; i < input.size(); ++i) {
        output[i] = std::move(archives[i]);
        types[i] = loaded[i].type;
    }
    comparison = std::move(cuts);
    return true;
}
} // namespace

bool prepare_workspace_blueprint_previews(WorkspaceAuthoring& owner, ObjectHandle area,
    std::span<const Resource> input, PreparedWorkspaceInsertions& output,
    WorkspacePlacementSourceCuts& comparison, ViewObjectRows& visuals, std::string& error)
{
    ERRARE("[server/authoring] prepare blueprint previews area={} sources={}", area.to_ull(), input.size());
    error.clear();
    try {
        require_with_context(owner.state_ != nullptr, "Workspace authoring is not initialized");
        auto& state = *owner.state_;
        state.check();
        require_with_context(!state.barrier() && area.type == ObjectType::area && kernel::objects().valid(area)
                && !input.empty() && input.size() <= browser_request_limit,
            "Preview requires a current Area and bounded sources outside publication");
        const auto& roots = state.authority().roots;
        const auto found = std::ranges::find(roots, area, [](const auto& row) { return row.source.object; });
        require_with_context(found != roots.end() && found->sequence == state.authority().sequence,
            "Preview destination Area is not current");
        const auto id = found->source.document;
        require_with_context(dynamic_cast<const StaticDirectory*>(state.catalog->container)
                && state.catalog->sources.size() == state.catalog->resources.size()
                && id && id <= state.catalog->resources.size(),
            "Preview destination has no native project binding");
        const auto& row = state.catalog->resources[id - 1];
        const auto& source = state.catalog->sources[id - 1];
        require_with_context(row.id == id && row.format == "json" && row.type == ResourceType::caf
                && row.size && row.size <= workspace_document_limit && !source.path.empty() && source.derived.empty(),
            "Preview destination is not a bounded native Area document");
        const auto canonical = fs::canonical(source.path);
        auto path = path_to_string(fs::relative(canonical, state.project));
#ifdef _WIN32
        std::replace(path.begin(), path.end(), '\\', '/');
#endif
        require_with_context(fs::canonical(detail::workspace_path(state.project, path)) == canonical,
            "Preview destination is outside the storage project");
        std::array<nlohmann::json, browser_request_limit> archives;
        std::array<ObjectType, browser_request_limit> types;
        WorkspacePlacementSourceCuts cuts;
        if (!prepare_resource_archives(owner, state.world, state.catalog_generation, input,
                std::span{archives}.first(input.size()), std::span{types}.first(input.size()), cuts, error)) { return false; }
        std::array<WorkspaceInstanceSource, browser_request_limit> instances;
        for (size_t i = 0; i < input.size(); ++i) {
            instances[i] = {&archives[i], types[i]};
        }
        PreparedWorkspaceInsertions staged;
        ViewObjectRows projected;
        if (!prepare_workspace_placement_previews(kernel::objects(), state.world, area, path,
                std::span{instances}.first(input.size()), staged, projected, error)) { return false; }
        output = std::move(staged);
        comparison = std::move(cuts);
        visuals = std::move(projected);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_resource_records(WorkspaceAuthoring& owner,
    std::span<const smalls::ProfileResourceSelection> selections, std::span<const Resource> input,
    std::vector<smalls::ProfileRecordCandidate>& output, WorkspacePlacementSourceCuts& comparison, std::string& error)
{
    ERRARE("[server/authoring] prepare resource records targets={} sources={}", selections.size(), input.size());
    error.clear();
    try {
        require_with_context(owner.state_ != nullptr, "Workspace authoring is not initialized");
        auto& state = *owner.state_;
        state.check();
        require_with_context(!state.barrier() && !input.empty() && input.size() <= browser_request_limit
                && !selections.empty() && selections.size() <= browser_request_limit,
            "Resource records require bounded targets and sources outside publication");
        auto& runtime = kernel::runtime();
        uint32_t consumed = 0;
        for (size_t i = 0; i < selections.size(); ++i) {
            const auto& selected = selections[i];
            require_with_context(kernel::objects().valid(selected.owner) && selected.action < runtime.profile_resource_preparations().size()
                    && selected.first == consumed && selected.count && selected.count <= input.size() - consumed,
                "Resource record destination, action or source range is invalid");
            consumed += selected.count;
            require_with_context(std::ranges::none_of(selections.first(i), [&](const auto& prior) {
                return prior.owner == selected.owner && prior.action == selected.action;
            }),
                "Duplicate resource record destination");
        }
        require_with_context(consumed == input.size(), "Resource record source ranges are incomplete");
        std::array<nlohmann::json, browser_request_limit> archives;
        std::array<ObjectType, browser_request_limit> types;
        WorkspacePlacementSourceCuts cuts;
        if (!prepare_resource_archives(owner, state.world, state.catalog_generation, input,
                std::span{archives}.first(input.size()), std::span{types}.first(input.size()), cuts, error)) { return false; }
        std::array<WorkspaceInstanceSource, browser_request_limit> instances;
        std::array<std::vector<uuids::uuid>, browser_request_limit> identities;
        for (size_t i = 0; i < input.size(); ++i) {
            instances[i] = {&archives[i], types[i]};
        }
        if (!read_workspace_instance_identities(std::span{instances}.first(input.size()),
                std::span{identities}.first(input.size()), error)) { return false; }
        auto& objects = kernel::objects();
        std::vector<ObjectHandle> loaded;
        loaded.reserve(input.size());
        auto cleanup = scope_exit([&] {
            for (auto it = loaded.rbegin(); it != loaded.rend(); ++it) {
                objects.destroy(*it);
            }
        });
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[server/authoring] materialize resource source={} type={}", i, int(types[i]));
            // Track roots before initialization can throw; instance deserialization
            // owns descendants, as in catalog loading and membership restoration.
            auto* object = objects.objects_array_.alloc(types[i]);
            require_with_context(object, "Cannot allocate resource preparation source");
            loaded.push_back(object->handle());
            objects.initialize_new_object(object);
            const auto result = object_from_component_propset_json(object, archives[i], &runtime, SerializationProfile::instance);
            require_with_context(bool(result), result.error);
            require_with_context(object->instantiate(), "Resource preparation source instantiation failed");
            if (object->tag) { objects.object_tag_map_.insert({object->tag, object->handle()}); }
        }
        std::vector<smalls::ProfileRecordCandidate> staged;
        if (!runtime.prepare_profile_resource_records(selections, loaded, staged, error)
            || !validate_workspace_placement_sources(owner, cuts, error)) { return false; }
        for (auto it = loaded.rbegin(); it != loaded.rend(); ++it) {
            objects.destroy(*it);
        }
        loaded.clear();
        output = std::move(staged);
        comparison = std::move(cuts);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_workspace_placement_sources(WorkspaceAuthoring& owner, const CatalogBlueprintSources& input,
    WorkspacePlacementSourceCuts& output, std::string& error)
{
    ERRARE("[server/authoring] capture placement sources={}", input.data().sources.size());
    error.clear();
    try {
        require_with_context(owner.state_ != nullptr, "Workspace authoring is not initialized");
        auto& state = *owner.state_;
        state.check();
        std::vector<uint32_t> documents(input.data().sources.size());
        if (!resolve_catalog_blueprint_documents(*state.catalog, input, documents, error)) { return false; }
        WorkspacePlacementSourceCuts staged{state.world, state.catalog_generation, state.services,
            input.data().resource_generation, state.runtime, state.catalog->content_revision, state.catalog->lifetime.value, {}};
        staged.sources.resize(documents.size());
        for (size_t i = 0; i < documents.size(); ++i) {
            auto& row = staged.sources[i];
            row.document = documents[i];
            if (!row.document) { continue; }
            ERRARE("[server/authoring] placement source={} document={}", i, row.document);
            const auto document = std::ranges::find(state.documents, row.document, &WorkspaceAuthoring::State::Document::id);
            if (document == state.documents.end()) { continue; }
            require_with_context((state.project / path_from_string(document->path)).lexically_normal()
                    == state.catalog->sources[row.document - 1].path.lexically_normal(),
                "Placement source document binding changed");
            require_with_context(document->slot < state.authority().roots.size(), "Placement source view slot is invalid");
            const auto& root = state.authority().roots[document->slot];
            require_with_context(root.source.document == row.document && root.source.object == document->root
                    && kernel::objects().valid(document->root) && root.sequence == state.authority().sequence
                    && root.changed_sequence <= root.sequence,
                "Placement source view binding changed");
            row.root = document->root;
            row.changed_sequence = root.changed_sequence;
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool WorkspaceAuthoring::State::validate_placement_sources(const WorkspacePlacementSourceCuts& input, std::string& error) const
{
    ERRARE("[server/authoring] validate placement sources={}", input.sources.size());
    error.clear();
    try {
        check();
        require_with_context(input.world == world && input.catalog == catalog_generation
                && input.services == services && input.runtime == runtime
                && input.resources == kernel::resman().generation() && kernel::resman().is_frozen()
                && input.content_revision == catalog->content_revision
                && input.catalog_lifetime && input.catalog_lifetime == catalog->lifetime.value
                && !input.sources.empty() && input.sources.size() <= workspace_binding_limit,
            "Placement source epoch or catalog content changed");
        for (const auto& row : input.sources) {
            ERRARE("[server/authoring] validate placement document={} root={}", row.document, row.root.to_ull());
            if (!row.document) {
                require_with_context(row.root == ObjectHandle{} && !row.changed_sequence, "Invalid external placement source cut");
                continue;
            }
            require_with_context(row.document <= catalog->resources.size(), "Placement source document is unavailable");
            const auto document = std::ranges::find(documents, row.document, &Document::id);
            if (document == documents.end()) {
                require_with_context(row.root == ObjectHandle{} && !row.changed_sequence, "Placement source adoption changed");
                continue;
            }
            require_with_context(document->root == row.root && document->slot < authority().roots.size()
                    && kernel::objects().valid(row.root),
                "Placement source adoption changed");
            const auto& root = authority().roots[document->slot];
            require_with_context(root.source.object == row.root && root.source.document == row.document
                    && root.sequence == authority().sequence && root.changed_sequence == row.changed_sequence,
                "Placement source authored values changed");
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_workspace_placement_sources(WorkspaceAuthoring& owner, const WorkspacePlacementSourceCuts& input, std::string& error)
{
    if (!owner.state_) {
        error = error_with_context("Workspace authoring is not initialized");
        return false;
    }
    return owner.state_->validate_placement_sources(input, error);
}

bool compose_workspace_placement_archives(WorkspaceAuthoring& owner, const CatalogBlueprints& templates,
    const CatalogBlueprintSources& input, std::span<nlohmann::json> output, WorkspacePlacementSourceCuts& comparison, std::string& error)
{
    ERRARE("[server/authoring] compose placement roots={}", output.size());
    error.clear();
    try {
        WorkspacePlacementSourceCuts staged;
        if (!capture_workspace_placement_sources(owner, input, staged, error)) { return false; }
        auto& state = *owner.state_;
        struct Binding {
            uint32_t source, archive;
        };
        std::vector<Binding> bindings;
        std::vector<ObjectHandle> selected;
        for (size_t i = 0; i < staged.sources.size(); ++i) {
            const auto root = staged.sources[i].root;
            if (root == ObjectHandle{}) { continue; }
            auto found = std::ranges::find(selected, root);
            const auto index = static_cast<uint32_t>(found - selected.begin());
            if (found == selected.end()) { selected.push_back(root); }
            bindings.push_back({static_cast<uint32_t>(i), index});
        }
        std::vector<nlohmann::json> values;
        values.reserve(selected.size());
        size_t bytes = 0;
        for (size_t first = 0; first < selected.size(); first += browser_request_limit) {
            const auto batch = std::span{selected}.subspan(first, std::min<size_t>(browser_request_limit, selected.size() - first));
            std::vector<WorkspaceBlueprintArchive> captured;
            if (!capture_workspace_blueprint_sources(kernel::objects(), state.world, state.sources, batch, captured, error)) { return false; }
            for (const auto& archive : captured) {
                ERRARE("[server/authoring] placement source='{}' bytes={}", std::string_view{archive.path}, archive.bytes.size());
                require_with_context(archive.bytes.size() <= workspace_operation_limit - bytes,
                    "Accepted placement source overlays exceed operation limit");
                bytes += archive.bytes.size();
                // Trusted bounded checkpoint encoding, not peer JSON.
                values.push_back(nlohmann::json::parse(archive.bytes));
            }
        }
        std::vector<CatalogBlueprintSourceOverlay> overlays;
        overlays.reserve(bindings.size());
        for (const auto& binding : bindings) {
            overlays.push_back({binding.source, &values[binding.archive]});
        }
        if (!compose_catalog_blueprint_instances(templates, input, overlays, output, error)) { return false; }
        comparison = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool accept_workspace_intents(WorkspaceAuthoring& owner, std::span<const WorkspaceAuthoringGrant> grants,
    std::span<const WorkspaceIntent> input, std::span<WorkspaceAuthoringResult> output, std::string& error)
{
    ERRARE("[server/authoring] accept count={}", input.size());
    error.clear();
    size_t current = 0;
    try {
        require_with_context(owner.state_ && input.size() <= workspace_operations_batch_limit
                && grants.size() == input.size() && output.size() == input.size(),
            "Invalid workspace authoring batch capacity");
        std::fill(output.begin(), output.end(), WorkspaceAuthoringResult{});
        for (; current < input.size(); ++current) {
            ERRARE("[server/authoring] request index={} stream={} sequence={}", current, input[current].stream, input[current].sequence);
            WorkspaceRequest request;
            if (!identify_workspace_intents(input.subspan(current, 1), {&request, 1}, error)
                || !owner.state_->accept(owner, grants[current], input[current], request, output[current], error)) {
                return false;
            }
        }
        return true;
    } catch (const std::exception& ex) {
        if (owner.state_ && (owner.state_->store->fenced() || (current < output.size() && output[current].outcome.status == WorkspaceOutcomeStatus::committed))) {
            owner.state_->fenced = true;
        }
        error = error_with_context(ex.what());
        return false;
    }
}

bool checkpoint_workspace_authoring(WorkspaceAuthoring& owner, std::string& error)
{
    ERRARE("[server/authoring] checkpoint");
    error.clear();
    try {
        require_with_context(owner.state_ != nullptr, "Workspace authoring is not initialized");
        return owner.state_->checkpoint(error);
    } catch (const std::exception& ex) {
        if (owner.state_ && owner.state_->store->fenced()) { owner.state_->fenced = true; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool maintain_workspace_checkpoints(WorkspaceAuthoring& owner, uint64_t now_ms,
    WorkspaceCheckpointStatus& status, std::string& error)
{
    ERRARE("[server/authoring] scheduled checkpoint now={}", now_ms);
    error.clear();
    try {
        require_with_context(owner.state_ != nullptr, "Workspace authoring is not initialized");
        auto& state = *owner.state_;
        state.check();
        require_with_context(!state.checkpoint_poll || now_ms >= *state.checkpoint_poll,
            "Workspace checkpoint clock moved backwards");
        state.checkpoint_poll = now_ms;
        if (!state.publish_tile_summaries(now_ms, error)) { return false; }
        if (std::ranges::none_of(state.documents, &WorkspaceAuthoring::State::Document::dirty)) {
            state.checkpoint_schedule.reset();
            status = WorkspaceCheckpointStatus::clean;
            return true;
        }
        const auto cut = state.store->commit_sequence();
        if (!state.checkpoint_schedule) { state.checkpoint_schedule = {now_ms, now_ms, cut}; }
        auto& schedule = *state.checkpoint_schedule;
        if (schedule.cut != cut) {
            schedule.cut = cut;
            schedule.last_change = now_ms;
        }
        if (now_ms - schedule.last_change < workspace_checkpoint_quiet_ms
            && now_ms - schedule.first_dirty < workspace_checkpoint_age_ms) {
            status = WorkspaceCheckpointStatus::waiting;
            return true;
        }
        if (state.barrier()) {
            status = WorkspaceCheckpointStatus::deferred;
            return true;
        }
        if (!checkpoint_workspace_authoring(owner, error)) { return false; }
        status = WorkspaceCheckpointStatus::checkpointed;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool close_workspace_authoring(WorkspaceAuthoring& owner, std::string& error)
{
    if (!owner.state_) {
        error.clear();
        return true;
    }
    if (!checkpoint_workspace_authoring(owner, error)) { return false; }
    if (!release_workspace_membership_retentions(kernel::objects(), owner.state_->membership_retention, error)) {
        return owner.state_->fail_after_acceptance(error, "Workspace retained subtree release failed during close");
    }
    owner.state_.reset();
    return true;
}

bool workspace_authoring_lifecycle_bindings(WorkspaceAuthoring& owner,
    WorkspaceLifecycleBindings& output, std::string& error)
{
    error.clear();
    output = {};
    if (!owner.state_ || owner.state_->fenced) {
        error = "Workspace authoring is not ready for lifecycle operations";
        return false;
    }
    output.project = &owner.state_->project;
    output.views = owner.state_->views;
    output.catalog = owner.state_->catalog;
    output.transport = owner.state_->transport;
    return output.project && output.views && output.catalog && output.transport;
}

bool evict_workspace_authoring_documents(WorkspaceAuthoring& owner,
    std::span<const uint32_t> documents, std::string& error)
{
    error.clear();
    if (!owner.state_ || owner.state_->fenced) {
        error = "Workspace authoring is not ready for document eviction";
        return false;
    }
    auto& state = *owner.state_;
    std::erase_if(state.documents, [&](const WorkspaceAuthoring::State::Document& doc) {
        return std::ranges::find(documents, doc.id) != documents.end();
    });
    if (!evict_catalog_documents(*state.views, documents, error)) { return false; }
    return maintain_workspace_authoring(owner, error);
}

} // namespace nw::server
