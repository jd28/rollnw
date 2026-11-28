#pragma once

#include "workspace_targets.hpp"

#include <nlohmann/json_fwd.hpp>
#include <stduuid/uuid.h>

namespace nw::server {

constexpr size_t workspace_graph_limit = 64;
constexpr uint32_t workspace_graph_depth_limit = 64;
constexpr uint32_t workspace_blueprint_bytes_limit = 64 * 1024 * 1024;
constexpr uint32_t workspace_blueprint_entries_limit = 1024 * 1024;

// <=128 placed-object types; aligned fixed-layout byte charges from native
// sizeof + ObjectArrayPayload + reflected aligned propset strides. Each distinct
// type is measured once per batch. Dynamic component/VM storage and allocator
// overhead are NOT included; this is not a complete retained-memory charge.
// Invalid types/layouts or >64 MiB per object reject without output changes.
bool measure_workspace_object_layouts(smalls::Runtime&, std::span<const ObjectType>,
    std::span<uint32_t>, std::string& error);

// <=128 live placed objects, aligned output, stable owner-thread interval.
// Native text capacities, effect slots/strings and present component rows plus
// their owned buffers. Repeated effect handles are conservatively charged each time.
// Excludes fixed object/propset layouts, component pool slack/indexes, shared
// TextRefs, VM references and allocator overhead: not a full charge.
// Invalid handles/spans or overflow reject the whole batch without publication.
bool measure_workspace_native_storage(ObjectManager&, std::span<const ObjectHandle>,
    std::span<size_t>, std::string& error);

enum class WorkspaceCollection : uint8_t {
    root,
    creatures,
    doors,
    encounters,
    items,
    placeables,
    sounds,
    stores,
    triggers,
    waypoints,
    inventory,
    equipment,
    store_armor,
    store_miscellaneous,
    store_potions,
    store_rings,
    store_weapons,
};

struct WorkspaceGraphRoot {
    ObjectHandle object{};
    uint32_t document = 0;
    SerializationProfile profile = SerializationProfile::instance;
};

// Breadth-first bootstrap coordinates, not persistent object identities. A
// reference row describes a materialized blueprint item, not an inline authored
// item. Its descendants retain that distinction. No native pointers are stored.
struct WorkspaceGraphNode {
    ObjectHandle object{};
    uint32_t parent = UINT32_MAX;
    WorkspaceCollection collection = WorkspaceCollection::root;
    uint32_t index = 0;
    uint16_t x = 0, y = 0;
    bool infinite = false;
    bool reference = false;
    Resref resref;
    bool operator==(const WorkspaceGraphNode&) const = default;
};

struct WorkspaceGraph {
    uint64_t world = 0;
    uint32_t document = 0;
    SerializationProfile profile = SerializationProfile::instance;
    std::vector<WorkspaceGraphNode> nodes;
};

struct WorkspaceReplicaBinding {
    ObjectHandle server{}, local{};
    uint32_t document = 0;
    bool operator==(const WorkspaceReplicaBinding&) const = default;
};
struct WorkspaceReplicaMap {
    uint64_t world = 0, service_generation = 0;
    std::vector<WorkspaceReplicaBinding> objects; // Sorted by packed server handle.
};

// Kernel-owner batch transforms. Roots/native graphs remain pinned and unchanged
// throughout each call. At most 64 roots, 100,000 total nodes, depth 64. Empty
// batches are valid. Area roots require instance profile; the nine placed-object
// types accept blueprint or instance profiles. Other roots/profiles, cycles,
// shared ownership, stale handles and unresolved items reject. Failure leaves
// published outputs untouched. This validates already materialized native graphs,
// not untrusted blueprint sources or their recursive resource references.
bool collect_workspace_graphs(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceGraphRoot> input, std::vector<WorkspaceGraph>& output, std::string& error);

// Preflight immutable native area INSTANCE ownership before allocating objects.
// Same child schema as fidelity checking; rejects reference items, unknown slots,
// malformed containers, >100,000 aggregate nodes or nesting >64. <=64 snapshots;
// atomic counts. Caller bounds JSON parsing, source bytes and display extents.
bool count_workspace_area_objects(std::span<const nlohmann::json> input,
    std::span<uint32_t> output, std::string& error);

struct WorkspaceInstanceSource {
    const nlohmann::json* value = nullptr;
    ObjectType type = ObjectType::invalid;
};
// <=128 placed-object INSTANCE roots, <=100000 total nodes, depth <=64.
// Traverses only authored ownership collections; root-first UUIDs are nonnil and
// unique within each root. Rejects references and legacy embedded documents.
// Caller bounds parsing and checks collisions between roots/documents. Atomic
// output, no native allocation; source pointers borrowed only during this call.
bool read_workspace_instance_identities(std::span<const WorkspaceInstanceSource>,
    std::span<std::vector<uuids::uuid>>, std::string& error);

// Same instance/type/node/depth contract as identity reading. Copies each DOM
// and replaces only owned object UUIDs with fresh, nonnil batch-unique UUIDs,
// disjoint from all source UUIDs. Repeated source roots are valid. Unknown data
// is preserved. Caller bounds source parsing/bytes before this cold transform.
// Atomic aligned output; no native allocation, authority, or filesystem writes.
bool copy_workspace_instance_archives(std::span<const WorkspaceInstanceSource>,
    std::span<nlohmann::json> output, std::string& error);

struct WorkspaceBlueprintSource {
    const nlohmann::json* value = nullptr;
    ObjectType type = ObjectType::invalid;
    std::string_view path;
};

struct WorkspaceBlueprintInstanceSource {
    const WorkspaceGraph* graph = nullptr;
    const nlohmann::json* instance = nullptr;
    // Breadth-first, aligned with graph.nodes. Path identifies the resolved
    // resource key; value is current authored JSON (canonical JSON for legacy assets).
    std::span<const WorkspaceBlueprintSource> sources;
};

// Cold source-preserving composition, <=4 roots/100000 aggregate nodes/depth 64.
// Graphs must describe blueprint ownership; instance snapshots match those
// graphs. Source reference keys/coordinates must match the resolved child rows.
// Source fields override native defaults; ownership references become embedded
// children and owned UUIDs become fresh, nonnil and batch-unique. Instance-only
// location/scale come from the native snapshot, not ignored blueprint fields.
// Native snapshots, expanded sources and final archives each <=4 MiB encoded.
// Borrows are pinned for this call; outputs own all data. Atomic rejection,
// no native allocation, resource lookup, IO, placement policy or area attachment.
bool compose_workspace_blueprint_instances(uint64_t world,
    std::span<const WorkspaceBlueprintInstanceSource>, std::span<nlohmann::json>, std::string& error);

// Immutable native blueprint DOMs, <=64 roots and <=100,000 total references.
// Extract item references in native ownership order, retaining duplicates. Empty
// equipment slots are absent; empty inventory references and embedded instances
// reject. No native allocation; atomic owned output. Caller bounds source parsing.
bool read_workspace_blueprint_references(std::span<const WorkspaceBlueprintSource> input,
    std::span<std::vector<Resref>> output, std::string& error);

// Admission units, not an RSS estimate. Fixed bytes exclude pool spare capacity,
// allocator metadata, dynamic components and trusted profile callback work.
struct WorkspaceBlueprintCost {
    uint32_t source_bytes = 0, payload_bytes = 0, entries = 0, fixed_bytes = 0;
    bool operator==(const WorkspaceBlueprintCost&) const = default;
};

struct WorkspaceBlueprintCount {
    uint32_t objects = 0, depth = 0; // Root contributes one object and depth zero.
    WorkspaceBlueprintCost cost;     // Expanded costs, including duplicate uses.
    bool operator==(const WorkspaceBlueprintCount&) const = default;
};

// Frozen source-index graph: <=100,000 sources/edges, <=64 distinct root indices.
// Duplicate edges are separate owned objects. Reject cycles, unknown indices,
// depth >64 and per-source/aggregate root counts >100,000. Atomic aligned output;
// no native allocation or source expansion. Costs align with sources; encoded
// bytes must be positive. Each byte column <=64 MiB, entries <=1,048,576, for
// unique sources, every expanded source and the aggregate root batch. Every
// source in the table is checked. Caller supplies measured source/layout costs.
bool count_workspace_blueprint_objects(std::span<const std::vector<uint32_t>> references,
    std::span<const WorkspaceBlueprintCost> costs, std::span<const uint32_t> roots,
    std::span<WorkspaceBlueprintCount> output, std::string& error);

// Check parsed, immutable native INSTANCE snapshots against complete graph rows.
// Includes expanded runtime reference items; this never changes authored files.
// This checks topology/ownership, not all property values or source fidelity.
// Caller owns parsing/byte limits and translates embedded object references
// before installing a replica. JSON pointers are borrows confined to this call.
bool check_workspace_snapshot_graphs(uint64_t world, std::span<const WorkspaceGraph> graphs,
    std::span<const nlohmann::json> snapshots, std::string& error);

struct WorkspaceObjectIdentity;
struct WorkspaceSnapshotCollection {
    WorkspaceCollection collection = WorkspaceCollection::root;
    nlohmann::json* values = nullptr;
};
struct WorkspaceSnapshotGraphSource {
    WorkspaceGraphRoot root;
    nlohmann::json* source = nullptr;
    std::span<const WorkspaceSnapshotCollection> replacements; // Sorted collections.
    std::span<const WorkspaceObjectIdentity> identities;       // Sorted UUIDs.
};
struct WorkspaceSnapshotGraph {
    WorkspaceGraph graph;
    std::vector<nlohmann::json*> nodes; // Aligned borrows into source/replacements.
};
// Candidate Area instance graphs before native membership publication. <=64
// roots/100000 aggregate nodes and supplied identity rows, depth <=64. Uses
// source collections except explicit replacement arrays; source strings/fields
// remain untouched. UUID bindings resolve live objects, not permission grants.
// Source/replacement storage and native objects stay pinned through consumption;
// swapping replacement JSON arrays into the source preserves child addresses.
// Rejects unknown/mismatched UUIDs, stale handles, duplicate ownership and limits.
// Caller bounds source DOM bytes/events and verifies removed-subtree comparisons.
// Atomic output; does not attach objects or validate native Area membership.
bool prepare_workspace_snapshot_graphs(ObjectManager&, uint64_t world,
    std::span<const WorkspaceSnapshotGraphSource>, std::span<WorkspaceSnapshotGraph>, std::string& error);

namespace detail {
// Shared topology walk for caller-private identity staging. Returns one mutable
// DOM borrow per native graph node, in graph order, after the same complete
// snapshot checks. Borrows never outlive this DOM. Identity staging changes only
// object.uuid; checkpoint staging may change primitive/LocString leaves outside
// ownership collections. Neither may replace/reorder ownership containers or
// their object nodes. Structural changes invalidate borrows. No pointers are
// retained by this module. Failure preserves output and leaves the DOM unchanged.
bool collect_workspace_snapshot_objects(uint64_t world, const WorkspaceGraph& graph,
    nlohmann::json& snapshot, std::vector<nlohmann::json*>& output, std::string& error);
} // namespace detail

// Match complete server manifests with already loaded local instance graphs.
// Allocates no native objects and mutates neither graph. The map is published
// only if every type, collection, position, reference and ResRef matches.
bool bind_workspace_replicas(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceGraph> server, std::span<const ObjectHandle> local_roots,
    WorkspaceReplicaMap& output, std::string& error);

// Map an ordered batch without interpreting server IDs as local IDs. The map
// must be an unmodified output of bind_workspace_replicas. Recheck full local
// handles and kernel generation; failure leaves the whole output untouched.
bool resolve_workspace_replicas(ObjectManager& objects, const WorkspaceReplicaMap& bindings, uint64_t world,
    std::span<const ObjectHandle> input, std::span<ObjectHandle> output, std::string& error);

} // namespace nw::server
