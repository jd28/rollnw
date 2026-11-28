#pragma once

#include "object_history.hpp"
#include "workspace_store.hpp"
#include "workspace_targets.hpp"

namespace nw::server {

enum class WorkspaceIntentKind : uint8_t { assign,
    compensate,
    remove_members,
    duplicate_members,
    place_members,
    resource_records,
    equip_items,
    remove_container_items,
    place_container_items };

struct WorkspaceEquipmentAction {
    ObjectHandle creature{};
    ObjectHandle item{};
    uint8_t slot = 0; // 0..17 EquipIndex.
    bool equip = true;
    bool has_cell = false;
    uint16_t x = 0, y = 0;            // Expected grid pos when equip; explicit dest grid pos when !equip && has_cell.
    ObjectHandle expected_equipped{}; // Expected live handle in slot (empty when expecting empty slot).
    bool operator==(const WorkspaceEquipmentAction&) const = default;
};

struct WorkspaceContainerRemoval {
    ObjectHandle owner{};
    ObjectHandle item{};
    WorkspaceCollection collection = WorkspaceCollection::inventory;
    uint16_t x = 0, y = 0;
    uint8_t equip_slot = inventory_slot_grid;
    bool operator==(const WorkspaceContainerRemoval&) const = default;
};

struct WorkspaceContainerPlacement {
    ObjectHandle owner{};
    WorkspaceCollection collection = WorkspaceCollection::inventory;
    uint16_t x = UINT16_MAX, y = UINT16_MAX; // UINT16_MAX = server auto find_slot.
    uint8_t equip_slot = inventory_slot_grid;
    bool infinite = false;
    std::string resref; // Canonical .uti ResRef (1..16 chars).
    bool operator==(const WorkspaceContainerPlacement&) const = default;
};

struct WorkspacePreviewResource {
    std::string name;
    uint32_t type = 0;
    bool operator==(const WorkspacePreviewResource&) const = default;
};
struct WorkspaceResourceRecord {
    PropsetGrantedField target;
    uint64_t version = 0;
    std::string action; // Stable selected-profile declaration name.
    uint32_t first = 0, count = 0;
    bool operator==(const WorkspaceResourceRecord&) const = default;
};

// Server-captured comparison, never authority or an archive supplied by a peer.
struct WorkspaceMemberComparison {
    ObjectHandle area{}, object{};
    uint64_t version = 0;
    uint32_t index = 0;
    std::string digest; // SHA-256 of the exact source-preserving subtree bytes.
    bool operator==(const WorkspaceMemberComparison&) const = default;
};

struct WorkspacePlacementPose {
    glm::vec3 position{0.0f}, orientation{0.0f}, scale{1.0f};
    std::vector<glm::vec3> points; // Empty retains geometry; otherwise 3..1024 local points.
    bool operator==(const WorkspacePlacementPose&) const = default;
};
struct WorkspacePlacementDrop {
    uint64_t preview = 0;
    ObjectHandle area{};
    std::vector<WorkspacePlacementPose> poses; // Source order, 1..4; host supplies handles.
    bool operator==(const WorkspacePlacementDrop&) const = default;
};

// One owned request for both receipt identity and subsequent native preparation.
// Compensation keeps only assignments.propsets.world/generation; all assignment
// columns and discards must be empty. Assignment leaves compensation defaulted.
// The trusted host binds stream/principal/grants separately; this is not authority.
struct WorkspaceIntent {
    std::string store_token;
    int64_t stream = 0, sequence = 0;
    WorkspaceIntentKind kind = WorkspaceIntentKind::assign;
    ObjectAssignmentBatch assignments;
    ObjectHistorySelection compensation;
    std::vector<ObjectHistoryReference> discards;
    std::vector<WorkspaceMemberComparison> members;
    WorkspacePlacementDrop drop;
    std::vector<WorkspaceResourceRecord> resource_records;
    std::vector<WorkspacePreviewResource> resources;
    std::vector<WorkspaceEquipmentAction> equipment;
    std::vector<WorkspaceContainerRemoval> container_removals;
    std::vector<WorkspaceContainerPlacement> container_placements;
};

struct WorkspaceTextCapture {
    ObjectHandle owner{};
    std::string field;                 // Profile declaration name, not a native field or UI label.
    uint32_t translation = UINT32_MAX; // StrRef, plain_text_selector, or canonical LocString translation.
    bool operator==(const WorkspaceTextCapture&) const = default;
};
struct WorkspaceCaptureQuery {
    uint64_t request = 0, world = 0, generation = 0;
    std::vector<PropsetRequestedField> primitives;
    std::vector<WorkspaceTextCapture> texts;
    std::vector<ObjectSpatialTarget> spatial;
    std::vector<ObjectHandle> spawns;
    std::vector<ScalarVariableTarget> variables;
    // Empty means exact slots; otherwise one 0/1 flag per variable.
    // Flagged destinations request a free typed name, never a reservation.
    std::vector<uint8_t> variable_new_names;
    std::vector<InventoryPlacementTarget> placements;
    std::vector<TileGridIdentity> tile_grids;
    std::vector<TileFieldTarget> tiles;
    std::vector<WorkspaceAreaMemberGrant> removals;
    ObjectHandle preview_area{};
    std::vector<WorkspacePreviewResource> preview_sources;
    std::vector<PropsetGrantedField> arrays; // Whole dynamic fields, not element ranges.
    std::vector<PropsetRequestedField> dependencies;
    std::vector<PropsetGrantedField> records; // Complete reflected record collections, <=16.
    bool operator==(const WorkspaceCaptureQuery&) const = default;
};
enum class WorkspaceCaptureStatus : uint8_t { ready,
    denied,
    unavailable };
struct WorkspaceCaptureReply {
    uint64_t request = 0;
    WorkspaceCaptureStatus status = WorkspaceCaptureStatus::unavailable;
    ObjectAssignmentBatch assignments; // Epoch always; equal before/after only on ready.
    std::vector<WorkspaceMemberComparison> removals;
    ObjectHandle preview_area{};
    uint64_t preview_sequence = 0;
    bool operator==(const WorkspaceCaptureReply&) const = default;
};

// RNWQ / RNWC v1: <=8 messages and matching output spans, <=64 KiB each.
// Every section is always encoded in fixed order with explicit counts (0 when
// empty); any version != 1 rejects without mutating outputs.
// Queries select bounded propsets, texts, spatial/spawn/variable/placement/
// tile/array/dependency/record targets, removals, or an exclusive placement
// preview. Replies carry request/status/epoch, preview metadata, removal
// comparisons, and the full RNWI v1 assignment sections with equal before/after
// baselines (including float bits). Failed replies carry empty value sections.
// No durable sequence or authority is granted.
bool encode_workspace_capture_queries(std::span<const WorkspaceCaptureQuery> input,
    std::span<std::string> output, std::string& error);
bool decode_workspace_capture_queries(std::span<const std::string_view> input,
    std::span<WorkspaceCaptureQuery> output, std::string& error);
bool encode_workspace_capture_replies(std::span<const WorkspaceCaptureReply> input,
    std::span<std::string> output, std::string& error);
bool decode_workspace_capture_replies(std::span<const std::string_view> input,
    std::span<WorkspaceCaptureReply> output, std::string& error);

// <=8 requests, matching output span. Pure bounded shape/UTF-8/value validation
// followed by canonical RNWI v1 little-endian encoding and SHA-256.
// No native handles, current schemas, files or history are looked up: an accepted
// request remains identifiable after eviction or schema/lifetime replacement.
// Handles must have valid shape; schema/field IDs need only be nonzero here.
// <=128 primitive groups/16384 elements, <=128 text selectors/16 combined owners,
// <=16 KiB/text and <=1 MiB text bytes per side, <=128 distinct earlier discards.
// Uses at most one 4 MiB temporary encoding; stages only <=8 receipt identities.
// Exact order/packing is part of the intent: retries preserve it. IEEE float bits
// (including signed zero) survive; this does not sort semantic equivalents.
// No-op/empty assignments require a nonzero world/schema epoch. Malformed input
// or allocation/hash failure preserves the entire output. Native admission and
// its additional grant/storage/capacity checks follow receipt lookup separately.
bool identify_workspace_intents(std::span<const WorkspaceIntent> input,
    std::span<WorkspaceRequest> output, std::string& error);

// RNWI v1: <=8 messages, matching output spans, <=64 KiB per message.
// Header: "RNWI" + u32 version(1) + u8 kind + store_token + stream/sequence/
// world/generation. Body switches on kind:
// - assign: all assignment sections in fixed order (primitives, localized,
//   strrefs, strings, spatial, spawns, variables, placements, tiles, arrays +
//   resource columns, dependencies, records) + history discards.
// - compensate: target stream/operation/transition/phase.
// - remove_members: tile grids/fields (0 when absent) + removals + discards.
// - duplicate_members: removals + discards.
// - place_members: preview/area + poses (each with position/orientation/scale +
//   point count/points) + discards.
// - resource_records: destinations + resource keys + discards.
// Oversized atomic requests reject; they are never silently split. Counts are
// checked against both column limits and remaining bytes before allocation.
// Any version != 1 or malformed input preserves the entire output batch.
bool encode_workspace_intents(std::span<const WorkspaceIntent> input,
    std::span<std::string> output, std::string& error);
bool decode_workspace_intents(std::span<const std::string_view> input,
    std::span<WorkspaceIntent> output, std::string& error);

} // namespace nw::server
