#pragma once

#include "../objects/AreaMembership.hpp"
#include "admission.hpp"
#include "object_assignments.hpp"
#include "workspace_graphs.hpp"

namespace nw::server {

constexpr size_t object_history_streams_limit = 256;
constexpr size_t object_history_entries_limit = 128;
constexpr size_t object_history_stream_bytes_limit = 32 * 1024 * 1024;
constexpr size_t object_history_bytes_limit = 512 * 1024 * 1024;
constexpr size_t object_history_owners_limit = 100000;

struct ObjectHistoryReference {
    int64_t stream = 0, operation = 0;
    auto operator<=>(const ObjectHistoryReference&) const = default;
};
struct ObjectHistoryRequest {
    int64_t stream = 0, sequence = 0;
    bool operator==(const ObjectHistoryRequest&) const = default;
};
enum class ObjectHistoryPhase : uint8_t { applied,
    undone };
struct ObjectHistorySelection {
    ObjectHistoryReference reference;
    int64_t transition = 0;
    ObjectHistoryPhase phase = ObjectHistoryPhase::applied;
};
struct ObjectHistoryReceipt {
    ObjectHistoryReference reference; // Empty for an accepted no-op.
    int64_t transition = 0;           // Accepted request sequence, including no-ops.
    ObjectHistoryPhase phase = ObjectHistoryPhase::applied;
    bool changed = false;
    std::vector<ObjectHistoryReference> expired;
    bool operator==(const ObjectHistoryReceipt&) const = default;
};
struct ObjectHistoryStreamRegistration {
    int64_t stream = 0, accepted_floor = 0;
};

struct ObjectMembershipEffect {
    ObjectHandle area{}, object{}; // Area root (Area memberships) or container owner (container memberships).
    uint32_t index = 0;
    bool before_attached = true;
    std::string archive;                                        // Trusted, source-preserving native subtree (empty for blueprint reference container items).
    WorkspaceCollection collection = WorkspaceCollection::root; // root = Area membership; >= inventory = container membership.
    uint16_t x = 0, y = 0;
    uint8_t equip_slot = inventory_slot_grid;
    bool infinite = false;
    Resref ref_resref;
    bool operator==(const ObjectMembershipEffect&) const = default;
};
struct ObjectMembershipVersion {
    ObjectHandle area{};
    ObjectType type = ObjectType::invalid;
    uint64_t before_version = 0, after_version = 0;
    WorkspaceCollection collection = WorkspaceCollection::root; // root = Area membership; >= inventory = container membership.
    bool operator==(const ObjectMembershipVersion&) const = default;
};
struct ObjectMembershipEffects {
    std::vector<ObjectMembershipEffect> members;      // Sorted (area,type,index), <=128.
    std::vector<ObjectMembershipVersion> collections; // Sorted (area,type), all used.
    bool operator==(const ObjectMembershipEffects&) const = default;
};

// Public rows are exposed only through const history borrows. Active guards and
// sorted indices use the corresponding effects partition's original row order.
// Accounted bytes exclude this row's header (charged by its stream capacity).
struct ObjectHistoryEntry {
    int64_t operation = 0, transition = 0;
    ObjectHistoryPhase phase = ObjectHistoryPhase::applied;
    ObjectAssignmentEffects effects;
    ObjectMembershipEffects memberships;
    std::vector<uint64_t> membership_guards;
    std::vector<uint64_t> primitive_guards, localized_guards, strref_guards, string_guards, spatial_guards, spawn_guards, variable_guards, placement_guards, tile_guards, array_guards, record_guards;
    std::vector<uint32_t> primitive_order, localized_order, strref_order, string_order, spatial_order, spawn_order, variable_order, placement_order, tile_order, array_order, record_order;
    std::vector<ObjectHandle> owners; // Sorted dependencies: <=16 grid/field owners plus <=128 placement items.
    size_t bytes = 0;
};
struct ObjectHistoryStream {
    int64_t stream = 0, accepted_sequence = 0;
    std::vector<ObjectHistoryEntry> entries; // Original creation order, <=128.
    size_t bytes = 0;                        // Reserved entry headers plus entry-owned payloads.
};

enum class ObjectHistoryPartition : uint8_t { primitive,
    localized,
    strref,
    string,
    spatial,
    spawn,
    variable,
    placement,
    tile,
    membership,
    array,
    dependency,
    record };
struct ObjectHistoryGuardPatch {
    uint16_t slot = 0; // Original effect-row index in the selected partition.
    uint8_t entry = 0; // Index in the requesting stream before publication.
    ObjectHistoryPartition partition = ObjectHistoryPartition::primitive;
    uint64_t version = 0;
};
static_assert(propset_assignment_elements_limit <= UINT16_MAX + 1u);
static_assert(object_history_entries_limit <= UINT8_MAX + 1u);
static_assert(sizeof(ObjectHistoryGuardPatch) <= 16);

// Borrowed complete prepared history plan for synchronous durable encoding.
// No values/guard arrays are copied. All indices address the before-publication
// entries/effects; replacement preserves that entry's original operation/age.
// Effects and receipt are nonnull on success, including an accepted no-op.
struct ObjectHistoryChanges {
    ObjectHistoryRequest request;
    uint64_t world = 0, generation = 0, runtime_generation = 0;
    uint32_t replacement = UINT32_MAX; // Append if changed; no entry for a no-op.
    std::span<const ObjectHistoryEntry> entries;
    const ObjectAssignmentEffects* effects = nullptr;
    const ObjectHistoryReceipt* receipt = nullptr;
    std::span<const uint64_t> primitive_guards, localized_guards, strref_guards, string_guards, spatial_guards, spawn_guards, variable_guards, placement_guards, tile_guards, array_guards, record_guards;
    // Primitive RNOP packing uses this sorted effect-row order. Text packing
    // preserves the original localized/strref row order instead.
    std::span<const uint32_t> primitive_order;
    std::span<const ObjectHistoryGuardPatch> rebases;
    const ObjectMembershipEffects* memberships = nullptr;
    std::span<const uint64_t> membership_guards;
};

namespace detail {
struct ObjectHistoryRetention {
    std::vector<uint32_t> expired; // Sorted indices into the original entry rows.
    size_t entry_count = 0, payload_bytes = 0, stream_bytes = 0, total_bytes = 0;
};
// Fixed production retention policy, shared with boundary tests. Header/other
// bytes are already-accounted owned storage, not configurable limits. A changed
// operation contributes exactly one candidate; UINT32_MAX means append. The
// selected replacement is protected. Failure preserves the prior plan.
bool plan_object_history_retention(std::span<const size_t> entry_bytes, std::span<const uint32_t> discarded,
    uint32_t replacement, size_t candidate_bytes, size_t stream_header_bytes, size_t other_bytes,
    ObjectHistoryRetention& output, std::string& error);
} // namespace detail

class PreparedObjectHistory;

class ObjectHistory {
public:
    ObjectHistory() = default;
    ObjectHistory(const ObjectHistory&) = delete;
    ObjectHistory& operator=(const ObjectHistory&) = delete;
    ObjectHistory(ObjectHistory&& other) noexcept;
    ObjectHistory& operator=(ObjectHistory&& other) noexcept;

    uint64_t world() const noexcept { return world_; }
    uint64_t generation() const noexcept { return generation_; }
    uint64_t runtime_generation() const noexcept { return runtime_generation_; }
    uint64_t mutation_serial() const noexcept { return mutation_serial_; }
    size_t bytes() const noexcept { return bytes_; }
    std::span<const ObjectHistoryStream> streams() const noexcept { return streams_; }
    const ObjectHistoryEntry* find(ObjectHistoryReference reference) const noexcept;

private:
    friend class PreparedObjectHistory;
    friend bool bind_object_history(const PropsetBindings&, const TextBindings&, ObjectHistory&, std::vector<ObjectHistoryReference>&, std::string&);
    friend bool register_object_history_streams(ObjectHistory&, std::span<const ObjectHistoryStreamRegistration>, std::string&);
    friend bool retire_object_history_streams(ObjectHistory&, std::span<const int64_t>, std::vector<ObjectHistoryReference>&, std::string&);
    friend bool expire_object_history_owners(ObjectHistory&, std::span<const ObjectHandle>, std::vector<ObjectHistoryReference>&, std::string&);
    friend bool publish_object_history_edits(smalls::Runtime&, kernel::Strings&, PropsetVersions&, ObjectFieldVersions&, ObjectHistory&, PreparedObjectHistory&&, ObjectHistoryReceipt&) noexcept;
    uint64_t world_ = 0, generation_ = 0, runtime_generation_ = 0, mutation_serial_ = 0;
    size_t bytes_ = 0;
    std::vector<ObjectHistoryStream> streams_;
};

// Owns one native preparation and only the history metadata needed to publish
// it. Exact effects move directly from native preparation into the retained row.
// The existing exclusive owner-thread prepare/publish interval applies to the
// complete history table as well. Discard/moves are inert; failed replacement
// preparation preserves a previous ready token. Borrow effects only while ready.
class PreparedObjectHistory {
public:
    PreparedObjectHistory() = default;
    PreparedObjectHistory(const PreparedObjectHistory&) = delete;
    PreparedObjectHistory& operator=(const PreparedObjectHistory&) = delete;
    PreparedObjectHistory(PreparedObjectHistory&& other) noexcept { *this = std::move(other); }
    PreparedObjectHistory& operator=(PreparedObjectHistory&& other) noexcept;
    bool ready() const noexcept { return history_ && (native_.ready() || (!membership_native_.empty() && membership_native_.front().ready()) || container_native_.ready()); }
    size_t history_bytes_after() const noexcept { return next_total_bytes_; }
    const ObjectAssignmentEffects& effects() const noexcept { return native_.effects(); }
    // Borrowed complete candidates; valid only until publication or discard.
    std::span<const AreaTileFieldRow> tile_rows() const noexcept { return native_.tile_rows(); }

private:
    friend bool prepare_object_history_memberships(const PropsetBindings&, const TextBindings&, ObjectHistory&,
        ObjectHistoryRequest, const ObjectMembershipEffects&, std::span<const ObjectHistoryReference>,
        PreparedObjectHistory&, std::string&, const ObjectHistorySelection*, PreparedObjectAssignments);
    friend bool describe_object_history_edits(const ObjectHistory&, const PreparedObjectHistory&, ObjectHistoryChanges&, std::string&);
    friend bool prepare_object_history_edits(smalls::Runtime&, kernel::Strings&, const PropsetBindings&, const TextBindings&,
        std::span<const PropsetRequestedField>, std::span<const TextFieldSelection>, PropsetVersions&, ObjectFieldVersions&,
        ObjectHistory&, ObjectHistoryRequest, const ObjectAssignmentBatch&, std::span<const ObjectHistoryReference>, PreparedObjectHistory&, std::string&, AdmissionFailure*, std::span<const ObjectSpatialTarget>, std::span<const ObjectHandle>, std::span<const ScalarVariableTarget>, std::span<const InventoryPlacementTarget>, const TileBindings*, std::span<const TileFieldTarget>, std::span<const PropsetGrantedField>, std::span<const PropsetGrantedField>);
    friend bool prepare_object_history_compensations(smalls::Runtime&, kernel::Strings&, const PropsetBindings&, const TextBindings&,
        std::span<const PropsetRequestedField>, std::span<const TextFieldSelection>, PropsetVersions&, ObjectFieldVersions&,
        ObjectHistory&, ObjectHistoryRequest, ObjectHistorySelection, PreparedObjectHistory&, std::string&, AdmissionFailure*, std::span<const ObjectSpatialTarget>, std::span<const ObjectHandle>, std::span<const ScalarVariableTarget>, std::span<const InventoryPlacementTarget>, const TileBindings*, std::span<const TileFieldTarget>, std::span<const PropsetGrantedField>, std::span<const PropsetGrantedField>);
    friend bool publish_object_history_edits(smalls::Runtime&, kernel::Strings&, PropsetVersions&, ObjectFieldVersions&,
        ObjectHistory&, PreparedObjectHistory&&, ObjectHistoryReceipt&) noexcept;
    void begin(const PropsetBindings&, const TextBindings&, ObjectHistory&, ObjectHistoryRequest);
    void stage_entry(int64_t operation, ObjectHistoryPhase phase);
    void stage_retention(ObjectHistory&, std::span<const uint32_t> discards);
    void stage_rebases(const ObjectHistoryStream&, const ObjectHistoryEntry& selected);
    bool can_publish(const ObjectHistory&) const noexcept;
    void publish(ObjectHistory&, ObjectHistoryReceipt&) noexcept;

    PreparedObjectAssignments native_;
    std::vector<PreparedAreaMemberships> membership_native_;
    PreparedContainerMemberships container_native_;
    ObjectHistoryEntry entry_;
    ObjectHistoryReceipt receipt_;
    std::vector<ObjectHistoryGuardPatch> patches_;
    std::vector<uint32_t> removed_;
    const ObjectHistory* history_ = nullptr;
    ObjectHistoryRequest request_;
    uint64_t world_ = 0, generation_ = 0, runtime_generation_ = 0, mutation_serial_ = 0;
    size_t stream_index_ = 0, stream_count_ = 0, entry_count_ = 0, entry_capacity_ = 0;
    size_t next_stream_bytes_ = 0, next_total_bytes_ = 0;
    uint32_t selected_ = UINT32_MAX; // A replacement preserves its original age.
};

// Internal lifecycle partition, not peer admission: caller has authorized and
// compared the complete archives and profile dependencies. <=128 children,
// <=16 Areas, <=4 MiB archives, uniform direction. Initial edits insert or remove.
// Compensation supplies empty input/discards and an exact same-stream selection;
// it derives inverse members and active collection guards from retained history.
// Native storage is prepared here; detached-object ownership remains external.
// Optional moved tile preparation must already have passed profile/dependency
// admission; only tiles in membership Areas are accepted. Compensation requires
// exact inverse values and retained personal guards. The tile token is consumed
// even on failure; discarding it never changes native values.
// No persistence/publication. Failure preserves output; discard is inert.
bool prepare_object_history_memberships(const PropsetBindings&, const TextBindings&, ObjectHistory&,
    ObjectHistoryRequest, const ObjectMembershipEffects&, std::span<const ObjectHistoryReference>,
    PreparedObjectHistory&, std::string&, const ObjectHistorySelection* selection = nullptr,
    PreparedObjectAssignments tiles = {});

// Describes one atomic prepared edit batch, not a persistent identity or a wire
// format. Borrows expire on any history mutation or prepared-token move, discard
// or publication. The existing exclusive owner-thread interval remains required;
// serialize before SQLite acceptance, never retain this view across an event loop.
// Checks history owner/epoch/serial/capacities without copying or changing state.
// Empty/stale/moved/consumed tokens fail and preserve output.
bool describe_object_history_edits(const ObjectHistory& history, const PreparedObjectHistory& prepared,
    ObjectHistoryChanges& output, std::string& error);

// Singleton epoch replacement. Same-world replacement requires a greater schema
// generation, even after Runtime replacement. Reports all retired references.
bool bind_object_history(const PropsetBindings& propsets, const TextBindings& texts, ObjectHistory& output,
    std::vector<ObjectHistoryReference>& expired, std::string& error);

// Trusted host lifecycle, not authentication or request deduplication. Floors
// come from outer receipt admission. Registration rejects existing stream IDs;
// retirement requires the host to revoke attachment first. All batch failures
// preserve the complete history and prior expiry output.
bool register_object_history_streams(ObjectHistory& history, std::span<const ObjectHistoryStreamRegistration> input, std::string& error);
bool retire_object_history_streams(ObjectHistory& history, std::span<const int64_t> input,
    std::vector<ObjectHistoryReference>& expired, std::string& error);
bool expire_object_history_owners(ObjectHistory& history, std::span<const ObjectHandle> input,
    std::vector<ObjectHistoryReference>& expired, std::string& error);

bool prepare_object_history_edits(smalls::Runtime& runtime, kernel::Strings& strings, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants, std::span<const TextFieldSelection> text_grants,
    PropsetVersions& primitive_versions, ObjectFieldVersions& text_versions, ObjectHistory& history, ObjectHistoryRequest request,
    const ObjectAssignmentBatch& input, std::span<const ObjectHistoryReference> discards,
    PreparedObjectHistory& output, std::string& error, AdmissionFailure* failure = nullptr,
    std::span<const ObjectSpatialTarget> spatial_grants = {}, std::span<const ObjectHandle> spawn_grants = {}, std::span<const ScalarVariableTarget> variable_grants = {}, std::span<const InventoryPlacementTarget> placement_grants = {}, const TileBindings* tiles = nullptr, std::span<const TileFieldTarget> tile_grants = {}, std::span<const PropsetGrantedField> array_grants = {}, std::span<const PropsetGrantedField> record_grants = {});
bool prepare_object_history_compensations(smalls::Runtime& runtime, kernel::Strings& strings, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants, std::span<const TextFieldSelection> text_grants,
    PropsetVersions& primitive_versions, ObjectFieldVersions& text_versions, ObjectHistory& history, ObjectHistoryRequest request,
    ObjectHistorySelection selection, PreparedObjectHistory& output, std::string& error, AdmissionFailure* failure = nullptr,
    std::span<const ObjectSpatialTarget> spatial_grants = {}, std::span<const ObjectHandle> spawn_grants = {}, std::span<const ScalarVariableTarget> variable_grants = {}, std::span<const InventoryPlacementTarget> placement_grants = {}, const TileBindings* tiles = nullptr, std::span<const TileFieldTarget> tile_grants = {}, std::span<const PropsetGrantedField> array_grants = {}, std::span<const PropsetGrantedField> record_grants = {});

// Checks history identity/epoch/serial/capacities before native publication.
// After the first native store only prepared indexed writes and noexcept moves
// remain. Receipt carries references; borrow retained effects via history.find()
// only until the next mutation, or serialize prepared.effects() before acceptance.
bool publish_object_history_edits(smalls::Runtime& runtime, kernel::Strings& strings, PropsetVersions& primitives,
    ObjectFieldVersions& texts, ObjectHistory& history, PreparedObjectHistory&& prepared, ObjectHistoryReceipt& output) noexcept;

} // namespace nw::server
