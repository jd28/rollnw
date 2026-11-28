#pragma once

#include "object_assignments.hpp"
#include "workspace_identities.hpp"

namespace nw::server {

constexpr size_t workspace_operations_batch_limit = 8;

struct WorkspacePrimitiveDescriptor {
    std::string schema;
    ObjectType object_type = ObjectType::invalid;
    PropsetSchemaField field;
    bool operator==(const WorkspacePrimitiveDescriptor&) const = default;
};
struct WorkspaceTextDescriptor {
    smalls::TextAssignmentDefinition declaration;
    ObjectType object_type = ObjectType::invalid;
    bool operator==(const WorkspaceTextDescriptor&) const = default;
};
struct WorkspacePrimitiveGroup {
    uint32_t owner = 0, field = 0, count = 0; // Zero-based record-local table indices.
    bool operator==(const WorkspacePrimitiveGroup&) const = default;
};
struct WorkspaceArrayGroup {
    uint32_t owner = 0, field = 0, before_count = 0, after_count = 0;
    bool operator==(const WorkspaceArrayGroup&) const = default;
};
struct WorkspaceLocalizedOperation {
    uint32_t owner = 0, field = 0, translation = 0;
    bool expected_present = false, desired_present = false;
    std::string expected, desired;
    bool operator==(const WorkspaceLocalizedOperation&) const = default;
};
struct WorkspaceStrrefOperation {
    uint32_t owner = 0, field = 0;
    uint32_t expected = UINT32_MAX, desired = UINT32_MAX;
    bool operator==(const WorkspaceStrrefOperation&) const = default;
};
struct WorkspaceStringOperation {
    uint32_t owner = 0, field = 0;
    std::string expected, desired;
    bool operator==(const WorkspaceStringOperation&) const = default;
};
struct WorkspaceSpatialOperation {
    uint32_t owner = 0; // Zero-based index into the durable owner table.
    ObjectSpatialField field = ObjectSpatialField::position;
    glm::vec3 expected{0.0f}, desired{0.0f};
    bool operator==(const WorkspaceSpatialOperation&) const = default;
};
struct WorkspaceSpawnOperation {
    uint32_t owner = 0;
    std::vector<ObjectSpawnPoint> expected, desired;
    bool operator==(const WorkspaceSpawnOperation&) const = default;
};
struct WorkspaceRecordDescriptor {
    std::string schema, field, record_schema;
    ObjectType object_type = ObjectType::invalid;
    uint32_t total_limit = smalls::record_snapshot_rows_limit;
    std::vector<smalls::RecordColumn> columns;
    bool operator==(const WorkspaceRecordDescriptor&) const = default;
};
struct WorkspaceRecordValues {
    uint32_t count = 0;
    std::vector<int32_t> integers;
    std::vector<float> reals;
    std::vector<uint8_t> booleans;
    std::vector<std::string> strings; // Canonical ResRefs only.
    bool operator==(const WorkspaceRecordValues&) const = default;
};
struct WorkspaceRecordOperation {
    uint32_t owner = 0, field = 0;
    WorkspaceRecordValues expected, desired;
    bool operator==(const WorkspaceRecordOperation&) const = default;
};
struct WorkspaceVariableOperation {
    uint32_t owner = 0;
    ScalarVariableAssignment values;
    bool operator==(const WorkspaceVariableOperation&) const = default;
};
struct WorkspacePlacementOperation {
    uint32_t owner = 0, item = 0; // Indices into owners and placement_items (UINT32_MAX = blueprint reference).
    InventoryPosition expected, desired;
    uint32_t ref_index = UINT32_MAX; // Blueprint inventory index when item == UINT32_MAX and !expected.equipped().
    Resref ref_resref;               // Blueprint item ResRef when item == UINT32_MAX.
    bool operator==(const WorkspacePlacementOperation&) const = default;
};
struct WorkspaceTileDescriptor {
    TileFieldDescription field;
    AreaTileField storage = AreaTileField::invalid;
    bool operator==(const WorkspaceTileDescriptor&) const = default;
};
struct WorkspaceTileGrid {
    uint32_t owner = 0;
    int32_t width = 0, height = 0;
    Resref tileset;
    bool operator==(const WorkspaceTileGrid&) const = default;
};
struct WorkspaceTileOperation {
    uint32_t grid = 0, cell = 0, field = 0;
    int32_t expected = 0, desired = 0;
    bool operator==(const WorkspaceTileOperation&) const = default;
};
struct WorkspaceMembershipOperation {
    uint32_t owner = 0; // Area root index or container owner index into owners.
    uuids::uuid uuid;   // Member UUID; nil only for standalone blueprint container reference.
    ObjectType type = ObjectType::invalid;
    WorkspaceCollection collection = WorkspaceCollection::root;
    uint32_t index = 0;
    bool before_attached = true; // Desired membership is the opposite.
    std::string archive;         // Bounded UTF-8 native JSON (empty for standalone blueprint container reference).
    uint16_t x = 0, y = 0;
    uint8_t equip_slot = inventory_slot_grid;
    bool infinite = false;
    Resref ref_resref; // Canonical item ResRef when container membership has nil uuid.
    bool operator==(const WorkspaceMembershipOperation&) const = default;
};
struct WorkspaceReadDependencies {
    std::vector<WorkspacePrimitiveGroup> fields;
    std::vector<uint32_t> elements;
    PropsetAssignmentValues expected;
    bool operator==(const WorkspaceReadDependencies&) const = default;
};
struct WorkspaceObjectOperations {
    std::string profile;
    std::vector<WorkspaceObjectTarget> owners;
    std::vector<WorkspacePrimitiveDescriptor> primitive_fields;
    std::vector<WorkspaceTextDescriptor> text_fields;
    std::vector<WorkspacePrimitiveGroup> primitives;
    std::vector<uint32_t> elements;        // Packed in group order, increasing within each group.
    PropsetAssignmentValues before, after; // Packed per primitive column in group order.
    std::vector<WorkspaceLocalizedOperation> localized;
    std::vector<WorkspaceStrrefOperation> strrefs;
    std::vector<WorkspaceStringOperation> strings;
    std::vector<WorkspaceSpatialOperation> spatial;
    std::vector<WorkspaceSpawnOperation> spawns;
    std::vector<WorkspaceVariableOperation> variables;
    std::vector<WorkspaceObjectTarget> placement_items;
    std::vector<WorkspacePlacementOperation> placements;
    std::vector<WorkspaceTileDescriptor> tile_fields;
    std::vector<WorkspaceTileGrid> tile_grids;
    std::vector<WorkspaceTileOperation> tiles;
    std::vector<WorkspaceMembershipOperation> memberships;
    std::vector<WorkspaceArrayGroup> arrays;
    PropsetAssignmentValues array_before, array_after; // Packed per column in array row order.
    WorkspaceReadDependencies dependencies;
    std::vector<WorkspaceRecordDescriptor> record_fields;
    std::vector<WorkspaceRecordOperation> records;
    bool operator==(const WorkspaceObjectOperations&) const = default;
};

// RNOP v1: single canonical fixed-section journal record format (little endian).
// Carries owned stable targets, selected schema/destination descriptions and
// exact changed before/after values. No live handles, binding IDs or versions.
// Fixed section order (every section is u32-counted; unused sections write 0):
//   magic("RNOP")/u16 version(1)/u16 flags(0), profile, owners (1..16),
//   primitive_fields, text_fields, primitives/elements/before/after, localized,
//   strrefs, strings, spatial (<=48), spawns (<=16 owners, <=1024 pts),
//   variables (<=128), placement_items/placements (<=128, exclusive),
//   tile_fields/tile_grids/tiles (<=2048, exclusive except w/ memberships),
//   memberships (<=128, Area-root owners, UTF-8 archives), arrays/array_before/
//   array_after + before/after ResRef columns (<=1 MiB array values),
//   dependencies (primitive read guards), record_fields/records (<=16).
// <=8 records/batch, <=4 MiB wire/decoded owned per record, <=32 MiB aggregate.
// <=128 combined primitive/array groups, <=16384 combined elements/cells, <=128
// text selectors. Every table/value is used; no empty/no-op records; non-v1
// versions are rejected. Codecs/validation need no Runtime. Failure preserves output.
bool validate_workspace_operations(std::span<const WorkspaceObjectOperations> input, std::string& error);
bool encode_workspace_operations(std::span<const WorkspaceObjectOperations> input, std::span<std::string> output, std::string& error);
bool decode_workspace_operations(std::span<const std::string_view> input, std::span<WorkspaceObjectOperations> output, std::string& error);

// Capture one atomic mixed batch from prepared/accepted effects before its
// native publication. Sources may be released after success; no native writes.
// Existing path/UUID bindings and serializer-reachable declared fields required.
// Selected profile/configuration and current services/bindings stay frozen through
// capture and publication; profile configuration changes require their replacement.
bool capture_workspace_operations(smalls::Runtime& runtime, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const WorkspaceDocumentIdentities> identities,
    const ObjectAssignmentEffects& input, WorkspaceObjectOperations& output, std::string& error, const TileBindings* tiles = nullptr);

// Trusted recovery only, never peer command admission. Exact storage path set,
// profile/descriptor compatibility and UUIDs bind recorded expectations to current
// objects. Fresh ledger guards never replace recorded before-values. Derives
// selected recovery grants and reuses atomic mixed preparation/publication.
// Native borrows obey PreparedObjectAssignments' exclusive owner-thread lifetime.
// Selected profile/configuration must remain fixed with its services/bindings.
// Distinct journal commits must prepare/publish sequentially; later failure keeps
// readiness fenced and requires discarding the replayed world before retrying.
bool prepare_workspace_operations(smalls::Runtime& runtime, kernel::Strings& strings,
    const PropsetBindings& propsets, const TextBindings& texts,
    std::span<const WorkspaceDocumentIdentities> identities, PropsetVersions& primitives,
    ObjectFieldVersions& text_versions, const WorkspaceObjectOperations& input,
    std::span<const std::string> paths, PreparedObjectAssignments& output, std::string& error, const TileBindings* tiles = nullptr, std::span<const ObjectHandle> removed_objects = {});

} // namespace nw::server
