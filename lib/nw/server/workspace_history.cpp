#include "workspace_history.hpp"

#include "../kernel/Config.hpp"
#include "../kernel/Kernel.hpp"
#include "../objects/ObjectManager.hpp"
#include "../util/error_context.hpp"
#include "workspace_memberships.hpp"

#include <algorithm>
#include <tuple>
#include <utility>

namespace nw::server {
namespace {
constexpr size_t metadata_limit = 1024 * 1024;
constexpr size_t inverse_limit = 32 * 1024 * 1024;
constexpr size_t state_header_bytes = 116;
constexpr size_t inverse_header_bytes = 64;

// The shared view codec's writer is private to its translation unit. These two
// fixed stored envelopes need only bounded little-endian unsigned integers.
void put(std::string& bytes, size_t offset, uint64_t value, size_t width)
{
    for (size_t i = 0; i < width; ++i) {
        bytes[offset + i] = static_cast<char>(value >> (8 * i));
    }
}

void append(std::string& bytes, uint64_t value, size_t width)
{
    const auto offset = bytes.size();
    bytes.resize(offset + width);
    put(bytes, offset, value, width);
}

void charge(size_t& bytes, size_t added)
{
    require_with_context(bytes <= workspace_commit_limit && added <= workspace_commit_limit - bytes,
        "Workspace prepared history exceeds 64 MiB");
    bytes += added;
}

struct Guards {
    std::span<const uint64_t> primitives, localized, strrefs, strings, spatial, spawns, variables, placements, tiles;
    std::span<const uint32_t> order;
    std::span<const uint64_t> memberships, arrays, dependencies, records;
};

Guards guards(const ObjectHistoryEntry& entry)
{
    return {entry.primitive_guards, entry.localized_guards, entry.strref_guards, entry.string_guards, entry.spatial_guards, entry.spawn_guards, entry.variable_guards, entry.placement_guards, entry.tile_guards, entry.primitive_order, entry.membership_guards, entry.array_guards, entry.effects.dependencies.versions, entry.record_guards};
}

size_t count(const Guards& rows)
{
    require_with_context(rows.primitives.size() <= propset_assignment_elements_limit
            && rows.localized.size() <= object_locstring_batch_limit
            && rows.strrefs.size() <= object_locstring_batch_limit - rows.localized.size()
            && rows.strings.size() <= object_locstring_batch_limit - rows.localized.size() - rows.strrefs.size()
            && rows.spatial.size() <= object_spatial_slots_limit
            && rows.spawns.size() <= object_spawn_owners_limit
            && rows.records.size() <= smalls::record_snapshot_batch_limit
            && rows.variables.size() <= scalar_variable_page_limit
            && rows.placements.size() <= inventory_placement_rows_limit
            && rows.tiles.size() <= tile_assignment_fields_limit
            && rows.memberships.size() <= 128
            && rows.arrays.size() <= 128
            && rows.dependencies.size() <= propset_assignment_elements_limit - rows.primitives.size()
            && rows.order.size() == rows.primitives.size(),
        "Workspace history version columns exceed bounds or disagree");
    return rows.primitives.size() + rows.localized.size() + rows.strrefs.size() + rows.strings.size() + rows.spatial.size() + rows.spawns.size() + rows.variables.size() + rows.placements.size() + rows.tiles.size() + rows.memberships.size() + rows.arrays.size() + rows.dependencies.size() + rows.records.size();
}

std::string metadata(uint64_t world, uint64_t generation, uint64_t runtime_generation,
    int64_t stream, int64_t operation, int64_t transition, ObjectHistoryPhase phase, Guards rows)
{
    require_with_context(world && generation && runtime_generation && stream > 0 && operation > 0 && transition >= operation
            && (phase == ObjectHistoryPhase::applied || phase == ObjectHistoryPhase::undone),
        "Workspace history lifetime or logical reference is invalid");
    const size_t size = state_header_bytes + count(rows) * sizeof(uint64_t);
    require_with_context(size <= metadata_limit, "Workspace history metadata exceeds 1 MiB");
    std::string result;
    result.reserve(size);
    result = "RNHS";
    append(result, 1, 2);
    append(result, 0, 2);
    for (const auto value : {world, generation, runtime_generation, static_cast<uint64_t>(stream),
             static_cast<uint64_t>(operation), static_cast<uint64_t>(transition)}) {
        append(result, value, 8);
    }
    append(result, static_cast<uint8_t>(phase), 1);
    append(result, 0, 7);
    for (const auto n : {rows.primitives.size(), rows.localized.size(), rows.strrefs.size(), rows.strings.size(),
             rows.spatial.size(), rows.spawns.size(), rows.variables.size(), rows.placements.size(),
             rows.tiles.size(), rows.memberships.size(), rows.arrays.size(), rows.dependencies.size(),
             rows.records.size()}) {
        append(result, n, 4);
    }
    const auto version = [&](uint64_t value) {
        require_with_context(value >= 2 && value <= INT64_MAX, "Workspace history active guard is invalid");
        append(result, value, 8);
    };
    for (const auto index : rows.order) {
        require_with_context(index < rows.primitives.size(), "Workspace history primitive order is invalid");
        version(rows.primitives[index]);
    }
    for (const auto value : rows.localized) {
        version(value);
    }
    for (const auto value : rows.strrefs) {
        version(value);
    }
    for (const auto value : rows.strings) {
        version(value);
    }
    for (const auto value : rows.spatial) {
        version(value);
    }
    for (const auto value : rows.spawns) {
        version(value);
    }
    for (const auto value : rows.variables) {
        version(value);
    }
    for (const auto value : rows.placements) {
        version(value);
    }
    for (const auto value : rows.tiles) {
        version(value);
    }
    for (const auto value : rows.memberships) {
        require_with_context(value >= 2, "Workspace history membership guard is invalid");
        append(result, value, 8);
    }
    for (const auto value : rows.arrays) {
        version(value);
    }
    for (const auto value : rows.dependencies) {
        require_with_context(value && value <= INT64_MAX, "Workspace history dependency revision is invalid");
        append(result, value, 8);
    }
    for (const auto value : rows.records) {
        version(value);
    }
    return result;
}

std::string metadata(const ObjectHistory& history, int64_t stream, const ObjectHistoryEntry& entry)
{
    return metadata(history.world(), history.generation(), history.runtime_generation(), stream,
        entry.operation, entry.transition, entry.phase, guards(entry));
}

std::string inverse(const ObjectHistoryChanges& changes, std::string_view encoded)
{
    const auto& effects = *changes.effects;
    const Guards rows{changes.primitive_guards, changes.localized_guards, changes.strref_guards, changes.string_guards, changes.spatial_guards, changes.spawn_guards, changes.variable_guards, changes.placement_guards, changes.tile_guards, changes.primitive_order, changes.membership_guards, changes.array_guards, changes.effects->dependencies.versions, changes.record_guards};
    require_with_context(encoded.size() <= workspace_operation_limit
            && effects.records.fields.size() == rows.records.size()
            && effects.arrays.fields.size() == rows.arrays.size()
            && effects.propsets.fields.size() == rows.primitives.size()
            && effects.localized.size() == rows.localized.size() && effects.strrefs.size() == rows.strrefs.size()
            && effects.strings.size() == rows.strings.size() && effects.spatial.size() == rows.spatial.size() && effects.spawns.size() == rows.spawns.size() && effects.variables.size() == rows.variables.size() && effects.placements.size() == rows.placements.size() && effects.tiles.fields.size() == rows.tiles.size()
            && changes.memberships && changes.memberships->collections.size() == rows.memberships.size(),
        "Workspace history inverse does not match prepared effects");
    const auto size = inverse_header_bytes + encoded.size() + count(rows) * sizeof(uint64_t);
    require_with_context(size <= inverse_limit, "Workspace history inverse exceeds 32 MiB");
    std::string result;
    result.reserve(size);
    result = "RNHI";
    append(result, 1, 2);
    append(result, 0, 2);
    append(result, encoded.size(), 4);
    for (const auto n : {rows.primitives.size(), rows.localized.size(), rows.strrefs.size(), rows.strings.size(),
             rows.spatial.size(), rows.spawns.size(), rows.variables.size(), rows.placements.size(),
             rows.tiles.size(), rows.memberships.size(), rows.arrays.size(), rows.dependencies.size(),
             rows.records.size()}) {
        append(result, n, 4);
    }
    result.append(encoded);
    const auto version = [&](const auto& effect) {
        require_with_context(effect.before_version > 0 && effect.before_version < INT64_MAX
                && effect.after_version == effect.before_version + 1,
            "Workspace history inverse has invalid version transitions");
        append(result, effect.before_version, 8);
    };
    for (const auto index : rows.order) {
        require_with_context(index < effects.propsets.fields.size(), "Workspace inverse primitive order is invalid");
        version(effects.propsets.fields[index]);
    }
    for (const auto& row : effects.localized) {
        version(row);
    }
    for (const auto& row : effects.strrefs) {
        version(row);
    }
    for (const auto& row : effects.strings) {
        version(row);
    }
    for (const auto& row : effects.spatial) {
        version(row);
    }
    for (const auto& row : effects.spawns) {
        version(row);
    }
    for (const auto& row : effects.variables) {
        version(row);
    }
    for (const auto& row : effects.placements) {
        version(row);
    }
    for (const auto& row : effects.tiles.fields) {
        version(row);
    }
    for (const auto& row : changes.memberships->collections) {
        require_with_context(row.before_version && row.before_version < UINT64_MAX && row.after_version == row.before_version + 1,
            "Workspace history membership transition is invalid");
        append(result, row.before_version, 8);
    }
    for (const auto& row : effects.arrays.fields) {
        require_with_context(row.version > 0 && row.version < INT64_MAX, "Workspace history array transition is invalid");
        append(result, row.version, 8);
    }
    for (const auto value : rows.dependencies) {
        require_with_context(value && value <= INT64_MAX, "Workspace history dependency revision is invalid");
        append(result, value, 8);
    }
    for (const auto& row : effects.records.fields) {
        require_with_context(row.version > 0 && row.version < INT64_MAX, "Workspace history record transition is invalid");
        append(result, row.version, 8);
    }
    return result;
}
bool capture_memberships(smalls::Runtime& runtime, const PropsetBindings& propsets, const TextBindings& texts,
    const ObjectHistoryChanges& changes, std::span<const WorkspaceDocumentIdentities> identities,
    WorkspaceObjectOperations& output, std::string& error, const TileBindings* tiles)
{
    const auto& input = *changes.memberships;
    require_with_context(!input.members.empty() && input.members.size() <= 128 && input.collections.size() == changes.membership_guards.size(),
        "Invalid prepared membership history layout");
    require_with_context(changes.record_guards.empty() && changes.array_guards.empty() && changes.primitive_guards.empty() && changes.localized_guards.empty() && changes.strref_guards.empty()
            && changes.string_guards.empty() && changes.spatial_guards.empty() && changes.spawn_guards.empty()
            && changes.variable_guards.empty() && changes.placement_guards.empty(),
        "Membership history permits only coordinated tile fields");
    require_with_context(kernel::config().profile().has_value(), "Membership history profile is unavailable");
    WorkspaceObjectOperations staged;
    staged.profile = *kernel::config().profile();
    const bool container_mode = input.members.front().collection >= WorkspaceCollection::inventory
        && input.members.front().collection <= WorkspaceCollection::store_weapons;
    std::vector<ObjectHandle> owner_handles;
    for (const auto& row : input.members) {
        uint32_t owner_index = UINT32_MAX;
        for (size_t k = 0; k < owner_handles.size(); ++k) {
            if (owner_handles[k] == row.area) {
                owner_index = static_cast<uint32_t>(k);
                break;
            }
        }
        if (owner_index == UINT32_MAX) {
            if (container_mode) {
                WorkspaceObjectTarget target;
                const bool resolved = identify_workspace_objects(kernel::objects(), changes.world, identities,
                    {&row.area, 1}, {&target, 1}, error);
                require_with_context(resolved, error);
                owner_index = static_cast<uint32_t>(staged.owners.size());
                staged.owners.push_back(std::move(target));
                owner_handles.push_back(row.area);
            } else {
                const auto found = std::ranges::find(identities, row.area, &WorkspaceDocumentIdentities::root);
                require_with_context(found != identities.end() && found->world() == changes.world
                        && found->service_generation() == kernel::services().generation() && kernel::objects().valid(row.area),
                    "Membership history Area identity is unavailable or stale");
                owner_index = static_cast<uint32_t>(staged.owners.size());
                staged.owners.push_back({std::string{found->path()}, {}, ObjectType::area});
                owner_handles.push_back(row.area);
            }
        }
        const auto* object = kernel::objects().get_object_base(row.object);
        require_with_context(object && object->handle() == row.object,
            "Membership history child identity is unavailable");
        if (container_mode) {
            const bool blueprint_ref = !row.ref_resref.empty();
            require_with_context(blueprint_ref ? row.archive.empty() : (!object->uuid.is_nil() && !row.archive.empty()),
                "Container membership history child UUID/archive mismatch");
            staged.memberships.push_back({owner_index, blueprint_ref ? uuids::uuid{} : object->uuid, ObjectType::item,
                row.collection, row.index, row.before_attached, row.archive,
                row.x, row.y, row.equip_slot, row.infinite, row.ref_resref});
        } else {
            require_with_context(!object->uuid.is_nil(), "Membership history child identity is unavailable");
            const auto collection = area_membership_index(row.object.type);
            require_with_context(collection < area_membership_types.size(), "Unsupported membership history collection");
            staged.memberships.push_back({owner_index, object->uuid, row.object.type,
                static_cast<WorkspaceCollection>(static_cast<size_t>(WorkspaceCollection::creatures) + collection),
                row.index, row.before_attached, row.archive});
        }
    }
    std::ranges::sort(staged.memberships, {}, [](const auto& row) { return std::tuple{row.owner, row.collection, row.index}; });
    if (!changes.effects->tiles.fields.empty()) {
        WorkspaceObjectOperations fields;
        if (!capture_workspace_operations(runtime, propsets, texts, identities, *changes.effects, fields, error, tiles)) { return false; }
        for (auto& grid : fields.tile_grids) {
            require_with_context(grid.owner < fields.owners.size(), "Combined history tile owner index is invalid");
            const auto found = std::ranges::find(staged.owners, fields.owners[grid.owner]);
            require_with_context(found != staged.owners.end(), "Combined history tile Area has no membership owner");
            grid.owner = static_cast<uint32_t>(found - staged.owners.begin());
        }
        staged.tile_fields = std::move(fields.tile_fields);
        staged.tile_grids = std::move(fields.tile_grids);
        staged.tiles = std::move(fields.tiles);
    }
    if (!container_mode || !staged.memberships.front().archive.empty()) {
        std::vector<nlohmann::json> archives;
        if (!decode_workspace_membership_archives(staged, archives, error)) { return false; }
    }
    output = std::move(staged);
    return true;
}
} // namespace

bool prepare_workspace_history(smalls::Runtime& runtime, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const WorkspaceDocumentIdentities> identities,
    const ObjectHistory& history, const PreparedObjectHistory& prepared,
    WorkspaceHistoryChanges& output, std::string& error, const TileBindings* tiles)
{
    ERRARE("[server/workspace-history] prepare world={} generation={}", history.world(), history.generation());
    try {
        ObjectHistoryChanges changes;
        const bool described = describe_object_history_edits(history, prepared, changes, error);
        require_with_context(described, error);
        require_with_context(changes.memberships, "Prepared history membership view is missing");
        require_with_context(tiles || (changes.effects->tiles.fields.empty() && changes.tile_guards.empty()),
            "Durable tile history format requires explicit tile bindings");
        const bool current = current_text_bindings(runtime, texts, error);
        require_with_context(current, error);
        require_with_context(propsets.manifest().world == changes.world && texts.world() == changes.world
                && propsets.manifest().generation == changes.generation && texts.generation() == changes.generation
                && propsets.runtime_generation() == changes.runtime_generation && texts.runtime_generation() == changes.runtime_generation,
            "Workspace history declaration epochs changed");
        WorkspaceHistoryChanges staged;
        if (!changes.receipt->changed) {
            output = std::move(staged);
            error.clear();
            return true;
        }
        const bool captured = changes.memberships->members.empty()
            ? capture_workspace_operations(runtime, propsets, texts, identities, *changes.effects, staged.operations, error, tiles)
            : capture_memberships(runtime, propsets, texts, changes, identities, staged.operations, error, tiles);
        require_with_context(captured, error);
        const bool encoded = encode_workspace_operations(std::span{&staged.operations, 1}, std::span{&staged.encoded_operations, 1}, error);
        require_with_context(encoded, error);
        staged.history.reserve(changes.entries.size() + 1);
        WorkspaceHistoryMutation selected;
        selected.kind = changes.replacement == UINT32_MAX ? WorkspaceHistoryMutationKind::insert : WorkspaceHistoryMutationKind::replace;
        selected.operation = changes.receipt->reference.operation;
        if (changes.replacement != UINT32_MAX) {
            require_with_context(changes.replacement < changes.entries.size(), "Workspace history replacement index is invalid");
            selected.expected_events = metadata(history, changes.request.stream, changes.entries[changes.replacement]);
        }
        selected.events = metadata(changes.world, changes.generation, changes.runtime_generation, changes.request.stream,
            selected.operation, changes.receipt->transition, changes.receipt->phase,
            {changes.primitive_guards, changes.localized_guards, changes.strref_guards, changes.string_guards, changes.spatial_guards, changes.spawn_guards, changes.variable_guards, changes.placement_guards, changes.tile_guards, changes.primitive_order, changes.membership_guards, changes.array_guards, changes.effects->dependencies.versions, changes.record_guards});
        selected.inverse = inverse(changes, staged.encoded_operations);
        size_t bytes = 0;
        charge(bytes, selected.expected_events.size() + selected.events.size() + selected.inverse.size());
        staged.history.push_back(std::move(selected));

        // Patch rows are grouped by original entry index by native preparation.
        // Encode only affected entries; a reusable inverse-order scratch maps
        // original primitive slots into their existing canonical guard columns.
        std::vector<uint16_t> positions;
        size_t first = 0;
        while (first < changes.rebases.size()) {
            const auto index = changes.rebases[first].entry;
            require_with_context(index < changes.entries.size() && index != changes.replacement,
                "Workspace history rebase index is invalid");
            const auto& entry = changes.entries[index];
            WorkspaceHistoryMutation row{WorkspaceHistoryMutationKind::metadata, entry.operation};
            row.expected_events = metadata(history, changes.request.stream, entry);
            charge(bytes, row.expected_events.size() * 2);
            row.events = row.expected_events;
            positions.resize(entry.primitive_order.size());
            for (size_t i = 0; i < entry.primitive_order.size(); ++i) {
                const auto slot = entry.primitive_order[i];
                require_with_context(slot < positions.size(), "Workspace history rebase primitive order is invalid");
                positions[slot] = static_cast<uint16_t>(i);
            }
            size_t next = first;
            while (next < changes.rebases.size() && changes.rebases[next].entry == index) {
                const auto& patch = changes.rebases[next++];
                size_t offset = state_header_bytes;
                switch (patch.partition) {
                case ObjectHistoryPartition::record:
                    require_with_context(patch.slot < entry.record_guards.size(), "Workspace history record rebase slot is invalid");
                    offset += (count(guards(entry)) - entry.record_guards.size() + patch.slot) * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::dependency:
                    require_with_context(patch.slot < entry.effects.dependencies.versions.size(), "Workspace history dependency rebase slot is invalid");
                    offset += (count(guards(entry)) - entry.record_guards.size() - entry.effects.dependencies.versions.size() + patch.slot) * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::array:
                    require_with_context(patch.slot < entry.array_guards.size(), "Workspace history array rebase slot is invalid");
                    offset += (count(guards(entry)) - entry.record_guards.size() - entry.effects.dependencies.versions.size() - entry.array_guards.size() + patch.slot) * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::membership:
                    require_with_context(patch.slot < entry.membership_guards.size(), "Workspace history membership rebase slot is invalid");
                    offset += (entry.primitive_guards.size() + entry.localized_guards.size() + entry.strref_guards.size()
                                  + entry.string_guards.size() + entry.spatial_guards.size() + entry.spawn_guards.size()
                                  + entry.variable_guards.size() + entry.placement_guards.size() + entry.tile_guards.size() + patch.slot)
                        * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::tile:
                    require_with_context(patch.slot < entry.tile_guards.size(), "Workspace history tile rebase slot is invalid");
                    offset += (entry.primitive_guards.size() + entry.localized_guards.size() + entry.strref_guards.size()
                                  + entry.string_guards.size() + entry.spatial_guards.size() + entry.spawn_guards.size()
                                  + entry.variable_guards.size() + entry.placement_guards.size() + patch.slot)
                        * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::primitive:
                    require_with_context(patch.slot < positions.size(), "Workspace history primitive rebase slot is invalid");
                    offset += positions[patch.slot] * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::localized:
                    require_with_context(patch.slot < entry.localized_guards.size(), "Workspace history localized rebase slot is invalid");
                    offset += (entry.primitive_guards.size() + patch.slot) * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::string:
                    require_with_context(patch.slot < entry.string_guards.size(), "Workspace history plain-string rebase slot is invalid");
                    offset += (entry.primitive_guards.size() + entry.localized_guards.size() + entry.strref_guards.size() + patch.slot) * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::strref:
                    require_with_context(patch.slot < entry.strref_guards.size(), "Workspace history StrRef rebase slot is invalid");
                    offset += (entry.primitive_guards.size() + entry.localized_guards.size() + patch.slot) * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::placement:
                    require_with_context(patch.slot < entry.placement_guards.size(), "Workspace history placement rebase slot is invalid");
                    offset += (entry.primitive_guards.size() + entry.localized_guards.size() + entry.strref_guards.size()
                                  + entry.string_guards.size() + entry.spatial_guards.size() + entry.spawn_guards.size() + entry.variable_guards.size() + patch.slot)
                        * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::variable:
                    require_with_context(patch.slot < entry.variable_guards.size(), "Workspace history variable rebase slot is invalid");
                    offset += (entry.primitive_guards.size() + entry.localized_guards.size() + entry.strref_guards.size()
                                  + entry.string_guards.size() + entry.spatial_guards.size() + entry.spawn_guards.size() + patch.slot)
                        * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::spawn:
                    require_with_context(patch.slot < entry.spawn_guards.size(), "Workspace history spawn rebase slot is invalid");
                    offset += (entry.primitive_guards.size() + entry.localized_guards.size() + entry.strref_guards.size() + entry.string_guards.size() + entry.spatial_guards.size() + patch.slot) * sizeof(uint64_t);
                    break;
                case ObjectHistoryPartition::spatial:
                    require_with_context(patch.slot < entry.spatial_guards.size(), "Workspace history spatial rebase slot is invalid");
                    offset += (entry.primitive_guards.size() + entry.localized_guards.size() + entry.strref_guards.size() + entry.string_guards.size() + patch.slot) * sizeof(uint64_t);
                    break;
                default:
                    require_with_context(false, "Workspace history rebase partition is invalid");
                }
                require_with_context(patch.version >= 2 && (patch.partition == ObjectHistoryPartition::membership || patch.version <= INT64_MAX), "Workspace history rebase version is invalid");
                put(row.events, offset, patch.version, sizeof(uint64_t));
            }
            staged.history.push_back(std::move(row));
            first = next;
        }
        for (const auto& expired : changes.receipt->expired) {
            const auto found = std::ranges::find(changes.entries, expired.operation, &ObjectHistoryEntry::operation);
            require_with_context(expired.stream == changes.request.stream && found != changes.entries.end(), "Workspace history expiry reference is missing");
            WorkspaceHistoryMutation row{WorkspaceHistoryMutationKind::erase, expired.operation};
            row.expected_events = metadata(history, changes.request.stream, *found);
            charge(bytes, row.expected_events.size());
            staged.history.push_back(std::move(row));
        }
        require_with_context(staged.history.size() <= 129, "Workspace history mutation count exceeds limit");
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_history_retirements(const ObjectHistory& history,
    std::span<const ObjectHistoryReference> input, std::vector<WorkspaceHistoryRetirement>& output,
    std::string& error)
{
    ERRARE("[server/workspace-history] retire world={} references={}", history.world(), input.size());
    try {
        require_with_context(history.world() && history.generation() && history.runtime_generation(), "Workspace history is not bound");
        require_with_context(input.size() <= object_history_entries_limit, "Workspace history retirement exceeds 128 references");
        std::vector<WorkspaceHistoryRetirement> staged;
        staged.reserve(input.size());
        size_t bytes = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& reference = input[i];
            ERRARE("[server/workspace-history] retirement stream={} operation={}", reference.stream, reference.operation);
            require_with_context(reference.stream > 0 && reference.operation > 0
                    && std::ranges::find(input.first(i), reference) == input.first(i).end(),
                "Workspace history retirement reference is invalid or repeated");
            const auto* entry = history.find(reference);
            require_with_context(entry != nullptr, "Workspace history retirement reference has expired");
            WorkspaceHistoryRetirement row{reference.stream, reference.operation, metadata(history, reference.stream, *entry)};
            charge(bytes, row.expected_events.size());
            staged.push_back(std::move(row));
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server
