#pragma once

#include "../objects/ObjectText.hpp"
#include "admission.hpp"
#include "propset_assignments.hpp"
#include "text_assignments.hpp"
#include "tile_assignments.hpp"

namespace nw::server {

// Text, spatial, spawn, variable, placement and tile slots share this bound; primitive counters retain their
// separate 100000-counter budget (200000 aggregate).
constexpr size_t object_field_versions_limit = 100000;

struct LocalizedTextAssignment {
    TextFieldSelection target;
    uint64_t version = 0;
    bool expected_present = false, desired_present = false;
    std::string expected, desired;
    bool operator==(const LocalizedTextAssignment&) const = default;
};
struct StrrefAssignment {
    TextFieldTarget target;
    uint64_t version = 0;
    uint32_t expected = UINT32_MAX, desired = UINT32_MAX;
    bool operator==(const StrrefAssignment&) const = default;
};
struct StringAssignment {
    TextFieldTarget target;
    uint64_t version = 0;
    std::string expected, desired;
    bool operator==(const StringAssignment&) const = default;
};
struct StringAssignmentEffect {
    TextFieldTarget target;
    uint64_t before_version = 0, after_version = 0;
    std::string expected, desired;
    bool operator==(const StringAssignmentEffect&) const = default;
};
struct SpatialAssignment {
    ObjectSpatialTarget target;
    uint64_t version = 0;
    glm::vec3 expected{0.0f}, desired{0.0f};
    bool operator==(const SpatialAssignment&) const = default;
};
struct SpatialAssignmentEffect {
    ObjectSpatialTarget target;
    uint64_t before_version = 0, after_version = 0;
    glm::vec3 expected{0.0f}, desired{0.0f};
    bool operator==(const SpatialAssignmentEffect&) const = default;
};
struct SpatialSlotVersion {
    ObjectSpatialTarget target;
    uint64_t version = 0;
    bool operator==(const SpatialSlotVersion&) const = default;
};

struct SpawnAssignment {
    ObjectHandle target{};
    uint64_t version = 0;
    std::vector<ObjectSpawnPoint> expected, desired;
    bool operator==(const SpawnAssignment&) const = default;
};
struct SpawnAssignmentEffect {
    ObjectHandle target{};
    uint64_t before_version = 0, after_version = 0;
    std::vector<ObjectSpawnPoint> expected, desired;
    bool operator==(const SpawnAssignmentEffect&) const = default;
};
struct SpawnSlotVersion {
    ObjectHandle target{};
    uint64_t version = 0;
    bool operator==(const SpawnSlotVersion&) const = default;
};
struct PlacementAssignment {
    InventoryPlacementTarget target;
    uint64_t version = 0;
    InventoryPosition expected, desired;
    bool operator==(const PlacementAssignment&) const = default;
};
struct PlacementAssignmentEffect {
    InventoryPlacementTarget target;
    uint64_t before_version = 0, after_version = 0;
    InventoryPosition expected, desired;
    bool operator==(const PlacementAssignmentEffect&) const = default;
};
struct PlacementSlotVersion {
    InventoryPlacementTarget target;
    uint64_t version = 0;
    bool operator==(const PlacementSlotVersion&) const = default;
};

struct VariableAssignment {
    ObjectHandle owner{};
    uint64_t version = 0;
    ScalarVariableAssignment values;
    bool operator==(const VariableAssignment&) const = default;
};
struct VariableAssignmentEffect {
    ObjectHandle owner{};
    uint64_t before_version = 0, after_version = 0;
    ScalarVariableAssignment values;
    bool operator==(const VariableAssignmentEffect&) const = default;
};
struct VariableSlotVersion {
    ScalarVariableTarget target;
    uint64_t version = 0;
    bool operator==(const VariableSlotVersion&) const = default;
};
constexpr size_t variable_version_names_limit = 8 * 1024 * 1024;

struct ObjectAssignmentBatch {
    PropsetAssignmentBatch propsets;    // World/generation required even when empty.
    PropsetArrayAssignmentBatch arrays; // Optional whole-field partition; explicit grants required.
    std::vector<LocalizedTextAssignment> localized;
    std::vector<StrrefAssignment> strrefs;
    std::vector<StringAssignment> strings;
    std::vector<SpatialAssignment> spatial;
    std::vector<SpawnAssignment> spawns;
    std::vector<VariableAssignment> variables;
    std::vector<PlacementAssignment> placements;
    TileAssignmentBatch tiles;            // Exclusive mutation family; zero metadata means absent.
    PropsetReadDependencies dependencies; // Persistent primitive read guards; not write effects.
    PropsetRecordAssignmentBatch records; // Whole record fields; explicit host grants required.
    bool operator==(const ObjectAssignmentBatch&) const = default;
};
struct TextSlotVersion {
    TextFieldSelection target; // Translation ID; UINT32_MAX selects StrRef.
    uint64_t version = 0;
    bool operator==(const TextSlotVersion&) const = default;
};
struct LocalizedTextAssignmentEffect {
    TextFieldSelection target;
    uint64_t before_version = 0, after_version = 0;
    bool expected_present = false, desired_present = false;
    std::string expected, desired;
    bool operator==(const LocalizedTextAssignmentEffect&) const = default;
};
struct StrrefAssignmentEffect {
    TextFieldTarget target;
    uint64_t before_version = 0, after_version = 0;
    uint32_t expected = UINT32_MAX, desired = UINT32_MAX;
    bool operator==(const StrrefAssignmentEffect&) const = default;
};
struct ObjectAssignmentEffects {
    PropsetAssignmentEffects propsets;  // Epoch and changed primitive slots.
    PropsetArrayAssignmentBatch arrays; // Changed whole fields, with pre-publication revisions.
    std::vector<LocalizedTextAssignmentEffect> localized;
    std::vector<StrrefAssignmentEffect> strrefs;
    std::vector<StringAssignmentEffect> strings;
    std::vector<SpatialAssignmentEffect> spatial;
    std::vector<SpawnAssignmentEffect> spawns;
    std::vector<VariableAssignmentEffect> variables;
    std::vector<PlacementAssignmentEffect> placements;
    TileAssignmentEffects tiles;
    PropsetReadDependencies dependencies;
    PropsetRecordAssignmentBatch records;
    bool operator==(const ObjectAssignmentEffects&) const = default;
};

// Metadata-only reversal of one accepted transition. Owns reversed values and
// packed primitive indices; guards use the recorded after-versions. No live
// capture, permission or history rebasing. The normal mixed prepare path checks
// current grants, values and versions. Failure preserves the complete output.
bool reverse_object_assignments(const PropsetBindings& propsets, const TextBindings& texts,
    const ObjectAssignmentEffects& input, ObjectAssignmentBatch& output, std::string& error, const TileBindings* tiles = nullptr);

// Same checked sparse packing in the accepted direction, with recorded before
// guards. Owns all values and performs no native capture or mutation.
bool forward_object_assignments(const PropsetBindings& propsets, const TextBindings& texts,
    const ObjectAssignmentEffects& input, ObjectAssignmentBatch& output, std::string& error, const TileBindings* tiles = nullptr);

class ObjectFieldVersions {
public:
    uint64_t world() const noexcept { return world_; }
    uint64_t generation() const noexcept { return generation_; }
    uint64_t runtime_generation() const noexcept { return runtime_generation_; }
    std::span<const TextSlotVersion> rows() const noexcept { return rows_; } // Text partition.
    std::span<const SpatialSlotVersion> spatial_rows() const noexcept { return spatial_rows_; }
    std::span<const SpawnSlotVersion> spawn_rows() const noexcept { return spawn_rows_; }
    std::span<const PlacementSlotVersion> placement_rows() const noexcept { return placement_rows_; }
    std::span<const VariableSlotVersion> variable_rows() const noexcept { return variable_rows_; }
    std::span<const TileSlotVersion> tile_rows() const noexcept { return tile_rows_; }
    size_t size() const noexcept
    {
        return rows_.size() + spatial_rows_.size() + spawn_rows_.size()
            + variable_rows_.size() + placement_rows_.size() + tile_rows_.size();
    }

private:
    friend class PreparedObjectAssignments;
    friend class PreparedTileAssignments;
    friend bool bind_object_field_versions(smalls::Runtime&, const TextBindings&, std::span<const TextSlotVersion>, ObjectFieldVersions&, std::string&, std::span<const SpatialSlotVersion>, std::span<const SpawnSlotVersion>, std::span<const PlacementSlotVersion>, std::span<const TileSlotVersion>);
    friend bool prune_object_field_versions(smalls::Runtime&, const TextBindings&, ObjectFieldVersions&, std::string&);
    uint64_t world_ = 0, generation_ = 0, runtime_generation_ = 0;
    std::vector<TextSlotVersion> rows_;
    std::vector<SpatialSlotVersion> spatial_rows_;
    std::vector<SpawnSlotVersion> spawn_rows_;
    std::vector<VariableSlotVersion> variable_rows_;
    std::vector<PlacementSlotVersion> placement_rows_;
    std::vector<TileSlotVersion> tile_rows_;
    size_t variable_name_bytes_ = 0;
};

// Owns one mixed native token, exact effects and both counter partitions. The
// exclusive owner-thread interval forbids other writers/preparations, scripts,
// GC, mutation of native field storage/configuration/services/bindings/grants/
// ledgers or an event-loop turn. Durable SQLite acceptance may occur before
// publication; profile configuration changes require service/binding replacement.
// Same-output replacement is atomic; moves/discard never dereference borrows.
// Server-internal provenance, never supplied by wire requests. Retained history
// restores exact recorded effects while rechecking current grants and CAS guards.
enum class ObjectAssignmentOrigin { edit,
    retained_history,
    durable_replay };

class PreparedObjectAssignments {
public:
    PreparedObjectAssignments() = default;
    PreparedObjectAssignments(const PreparedObjectAssignments&) = delete;
    PreparedObjectAssignments& operator=(const PreparedObjectAssignments&) = delete;
    PreparedObjectAssignments(PreparedObjectAssignments&&) noexcept = default;
    PreparedObjectAssignments& operator=(PreparedObjectAssignments&& other) noexcept;
    bool ready() const noexcept { return native_.ready() || tiles_.ready(); }
    const ObjectAssignmentEffects& effects() const noexcept { return effects_; }
    // Borrowed complete candidates; valid only until publication or discard.
    std::span<const AreaTileFieldRow> tile_rows() const noexcept { return tiles_.tile_rows(); }

private:
    friend bool capture_object_assignments(smalls::Runtime&, kernel::Strings&, const PropsetBindings&, const TextBindings&,
        std::span<const PropsetRequestedField>, std::span<const TextFieldSelection>, const PropsetVersions&, const ObjectFieldVersions&,
        std::span<const PropsetRequestedField>, std::span<const TextFieldSelection>, ObjectAssignmentBatch&, std::string&,
        std::span<const ObjectSpatialTarget>, std::span<const ObjectSpatialTarget>, std::span<const ObjectHandle>, std::span<const ObjectHandle>, std::span<const ScalarVariableTarget>, std::span<const ScalarVariableTarget>);
    friend bool prepare_object_assignments(smalls::Runtime&, kernel::Strings&, const PropsetBindings&, const TextBindings&,
        std::span<const PropsetRequestedField>, std::span<const TextFieldSelection>, PropsetVersions&, ObjectFieldVersions&,
        const ObjectAssignmentBatch&, PreparedObjectAssignments&, std::string&, AdmissionFailure*, std::span<const ObjectSpatialTarget>, std::span<const ObjectHandle>, std::span<const ScalarVariableTarget>, std::span<const InventoryPlacementTarget>, const TileBindings*, std::span<const TileFieldTarget>, std::span<const ObjectHandle>, std::span<const PropsetGrantedField>, ObjectAssignmentOrigin, std::span<const PropsetGrantedField>);
    friend bool publish_object_assignments(smalls::Runtime&, kernel::Strings&, PropsetVersions&, ObjectFieldVersions&,
        PreparedObjectAssignments&&, ObjectAssignmentEffects&) noexcept;
    static void capture(smalls::Runtime&, kernel::Strings&, const PropsetBindings&, const TextBindings&,
        std::span<const PropsetRequestedField>, std::span<const TextFieldSelection>, const PropsetVersions&, const ObjectFieldVersions&,
        std::span<const PropsetRequestedField>, std::span<const TextFieldSelection>, ObjectAssignmentBatch&, std::string&,
        std::span<const ObjectSpatialTarget>, std::span<const ObjectSpatialTarget>, std::span<const ObjectHandle>, std::span<const ObjectHandle>, std::span<const ScalarVariableTarget>, std::span<const ScalarVariableTarget>);
    void prepare(smalls::Runtime&, kernel::Strings&, const PropsetBindings&, const TextBindings&,
        std::span<const PropsetRequestedField>, std::span<const TextFieldSelection>, PropsetVersions&, ObjectFieldVersions&,
        const ObjectAssignmentBatch&, std::string&, AdmissionFailure&, std::span<const ObjectSpatialTarget>, std::span<const ObjectHandle>, std::span<const ScalarVariableTarget>, std::span<const InventoryPlacementTarget>, const TileBindings*, std::span<const TileFieldTarget>, std::span<const ObjectHandle>, std::span<const PropsetGrantedField>, ObjectAssignmentOrigin, std::span<const PropsetGrantedField>);
    bool can_publish(smalls::Runtime&, kernel::Strings&, const PropsetVersions&, const ObjectFieldVersions&) const noexcept;
    void publish_counters(PropsetVersions&, ObjectFieldVersions&, ObjectAssignmentEffects&) noexcept;
    struct Update {
        size_t index = 0;
        uint64_t version = 0;
    };
    bool publish_tiles(smalls::Runtime&, ObjectFieldVersions&, ObjectAssignmentEffects&) noexcept;
    PreparedTileAssignments tiles_;
    PreparedObjectFields native_;
    detail::PropsetAssignmentChanges primitives_;
    ObjectAssignmentEffects effects_;
    std::vector<Update> updates_;
    std::vector<TextSlotVersion> inserted_;
    std::vector<Update> spatial_updates_;
    std::vector<SpatialSlotVersion> spatial_inserted_;
    size_t previous_spatial_size_ = 0, final_spatial_size_ = 0;
    std::vector<Update> placement_updates_;
    std::vector<PlacementSlotVersion> placement_inserted_;
    size_t previous_placement_size_ = 0, final_placement_size_ = 0;
    std::vector<Update> spawn_updates_;
    std::vector<SpawnSlotVersion> spawn_inserted_;
    size_t previous_spawn_size_ = 0, final_spawn_size_ = 0;
    std::vector<Update> variable_updates_;
    std::vector<VariableSlotVersion> variable_inserted_;
    size_t previous_variable_size_ = 0, final_variable_size_ = 0, final_variable_name_bytes_ = 0;
    const smalls::Runtime* runtime_ = nullptr;
    const kernel::Strings* strings_ = nullptr;
    const ObjectFieldVersions* versions_ = nullptr;
    uint64_t runtime_generation_ = 0;
    size_t previous_size_ = 0, final_size_ = 0;
};

// Cold trusted seeds: unique eligible existing selectors, versions 2..INT64_MAX.
// Same-world rebind requires greater schema generation. Prune only dead full
// owners (or dead placement items), never absent components/translations, detached
// live inventory members or closed/revoked views/grants.
bool bind_object_field_versions(smalls::Runtime& runtime, const TextBindings& bindings,
    std::span<const TextSlotVersion> input, ObjectFieldVersions& output, std::string& error,
    std::span<const SpatialSlotVersion> spatial = {}, std::span<const SpawnSlotVersion> spawns = {},
    std::span<const PlacementSlotVersion> placements = {}, std::span<const TileSlotVersion> tiles = {});
bool prune_object_field_versions(smalls::Runtime& runtime, const TextBindings& bindings, ObjectFieldVersions& versions, std::string& error);

// Placement partition capture: sorted unique exact grants (<=4096), <=128
// requested owner/item pairs across <=16 grid owners, matching output size.
// Grants are checked before native reads. Unretained slots start at version 1.
// Failure preserves output; this does not authorize topology or equipment changes.
bool capture_inventory_assignment_rows(smalls::Runtime& runtime, const TextBindings& bindings,
    const ObjectFieldVersions& versions, std::span<const InventoryPlacementTarget> grants,
    std::span<const InventoryPlacementTarget> requests, std::span<PlacementAssignment> output, std::string& error);

// Exact sorted unique host text grants (<=4096); no wildcard or implied read
// permission. Both partitions admitted before native/counter reads. Text requests
// use UINT32_MAX for StrRef; output partitions preserve their relative order.
// Capture retains <=128 primitive ranges of <=128 elements. Prepared batches
// may instead use <=128 indexed groups with <=16384 elements. Both share <=128
// text selectors and <=16 combined owners. Text values/effects retain independent
// 1 MiB-per-side bounds. Spawn requests require explicit sorted owner grants;
// each owner selects its complete array of at most 1024 points.
bool capture_object_assignments(smalls::Runtime& runtime, kernel::Strings& strings, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants, std::span<const TextFieldSelection> text_grants,
    const PropsetVersions& primitive_versions, const ObjectFieldVersions& text_versions, std::span<const PropsetRequestedField> primitive_requests,
    std::span<const TextFieldSelection> text_requests, ObjectAssignmentBatch& output, std::string& error,
    std::span<const ObjectSpatialTarget> spatial_grants = {}, std::span<const ObjectSpatialTarget> spatial_requests = {},
    std::span<const ObjectHandle> spawn_grants = {}, std::span<const ObjectHandle> spawn_requests = {},
    std::span<const ScalarVariableTarget> variable_grants = {}, std::span<const ScalarVariableTarget> variable_requests = {});
bool prepare_object_assignments(smalls::Runtime& runtime, kernel::Strings& strings, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants, std::span<const TextFieldSelection> text_grants,
    PropsetVersions& primitive_versions, ObjectFieldVersions& text_versions, const ObjectAssignmentBatch& input,
    PreparedObjectAssignments& output, std::string& error, AdmissionFailure* failure = nullptr,
    std::span<const ObjectSpatialTarget> spatial_grants = {}, std::span<const ObjectHandle> spawn_grants = {}, std::span<const ScalarVariableTarget> variable_grants = {}, std::span<const InventoryPlacementTarget> placement_grants = {}, const TileBindings* tiles = nullptr, std::span<const TileFieldTarget> tile_grants = {}, std::span<const ObjectHandle> removed_objects = {}, std::span<const PropsetGrantedField> array_grants = {}, ObjectAssignmentOrigin origin = ObjectAssignmentOrigin::edit, std::span<const PropsetGrantedField> record_grants = {});
// Checks every ledger and native receiver before mutation. After native success,
// only reserved counter updates/merges and noexcept effect moves remain.
bool publish_object_assignments(smalls::Runtime& runtime, kernel::Strings& strings, PropsetVersions& primitives,
    ObjectFieldVersions& texts, PreparedObjectAssignments&& prepared, ObjectAssignmentEffects& output) noexcept;
bool apply_object_assignments(smalls::Runtime& runtime, kernel::Strings& strings, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants, std::span<const TextFieldSelection> text_grants,
    PropsetVersions& primitive_versions, ObjectFieldVersions& text_versions, const ObjectAssignmentBatch& input,
    ObjectAssignmentEffects& output, std::string& error, std::span<const ObjectSpatialTarget> spatial_grants = {}, std::span<const ObjectHandle> spawn_grants = {}, std::span<const ScalarVariableTarget> variable_grants = {}, std::span<const InventoryPlacementTarget> placement_grants = {}, const TileBindings* tiles = nullptr, std::span<const TileFieldTarget> tile_grants = {});

} // namespace nw::server
