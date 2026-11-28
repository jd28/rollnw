#pragma once

#include "admission.hpp"

#include "../smalls/propset_records.hpp"
#include "propset_replication.hpp"

namespace nw {
}

namespace nw::smalls {
struct ProfileRecordCandidate;
}

namespace nw::server {

constexpr size_t propset_versions_limit = 100000;
constexpr size_t propset_assignment_elements_limit = smalls::propset_edit_elements_limit;
constexpr uint32_t propset_array_version_element = UINT32_MAX;

struct PropsetAssignmentValues {
    std::vector<int32_t> integers;
    std::vector<float> reals;
    std::vector<uint8_t> booleans;
    std::vector<std::string> resources;
    bool operator==(const PropsetAssignmentValues&) const = default;
};

struct PropsetArrayAssignmentField {
    PropsetGrantedField target;
    smalls::PropsetPrimitive primitive = smalls::PropsetPrimitive::integer;
    uint32_t before_offset = 0, before_count = 0, after_offset = 0, after_count = 0;
    uint64_t version = 0;
    bool operator==(const PropsetArrayAssignmentField&) const = default;
};
struct PropsetArrayAssignmentBatch {
    uint64_t world = 0, generation = 0;
    std::vector<PropsetArrayAssignmentField> fields;
    PropsetAssignmentValues expected, desired;
    bool operator==(const PropsetArrayAssignmentBatch&) const = default;
};
struct PropsetRecordAssignmentField {
    PropsetGrantedField target;
    smalls::RecordPage expected, desired;
    uint64_t version = 0;
    bool operator==(const PropsetRecordAssignmentField&) const = default;
};
struct PropsetRecordAssignmentBatch {
    uint64_t world = 0, generation = 0;
    std::vector<PropsetRecordAssignmentField> fields;
    bool operator==(const PropsetRecordAssignmentBatch&) const = default;
};
class PreparedPropsetRecordAssignments;
bool forward_propset_record_assignments(const PropsetBindings&, const PropsetRecordAssignmentBatch&, PropsetRecordAssignmentBatch&, std::string&);
bool reverse_propset_record_assignments(const PropsetBindings&, const PropsetRecordAssignmentBatch&, PropsetRecordAssignmentBatch&, std::string&);
// Read-granted complete collections with current field revisions, <=16 targets.
// Does not grant writes, create storage or counters, or run profile code.
bool capture_propset_record_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, const PropsetVersions&, std::span<const PropsetGrantedField>, PropsetRecordAssignmentBatch&, std::string&);
bool prepare_propset_record_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, PropsetVersions&, const PropsetRecordAssignmentBatch&, PreparedPropsetRecordAssignments&, std::string&, AdmissionFailure* = nullptr);
bool publish_propset_record_assignments(smalls::Runtime&, PropsetVersions&, PreparedPropsetRecordAssignments&&, PropsetRecordAssignmentBatch&) noexcept;

struct PropsetAssignmentBatch {
    uint64_t world = 0, generation = 0;
    std::vector<PropsetBaselineField> fields;
    PropsetAssignmentValues expected, desired;
    std::vector<uint64_t> versions; // Selected elements packed in row order.
    // Empty selects the existing contiguous rows. Otherwise each unique
    // owner/field row has first=0 and count=cardinality, with strictly increasing
    // indices packed here in row order independently of primitive columns.
    std::vector<uint32_t> elements;
    bool operator==(const PropsetAssignmentBatch&) const = default;
};
// Persistent primitive read dependencies. Values and versions are packed in the
// same row order as assignments, but carry no desired values or write effects.
struct PropsetReadDependencies {
    uint64_t world = 0, generation = 0;
    std::vector<PropsetBaselineField> fields;
    PropsetAssignmentValues expected;
    std::vector<uint64_t> versions;
    std::vector<uint32_t> elements;
    bool operator==(const PropsetReadDependencies&) const = default;
};

struct PropsetSlotVersion {
    PropsetGrantedField target;
    uint32_t element = 0;
    uint64_t version = 0;
    bool operator==(const PropsetSlotVersion&) const = default;
};
struct PropsetAssignmentEffect {
    PropsetGrantedField target;
    uint32_t element = 0;
    smalls::PropsetPrimitive primitive = smalls::PropsetPrimitive::integer;
    uint32_t offset = 0; // Index into both corresponding primitive columns.
    uint64_t before_version = 0, after_version = 0;
    bool operator==(const PropsetAssignmentEffect&) const = default;
};
struct PropsetAssignmentEffects {
    uint64_t world = 0, generation = 0;
    std::vector<PropsetAssignmentEffect> fields; // Actual changed slots only, <=16384.
    PropsetAssignmentValues before, after;
    bool operator==(const PropsetAssignmentEffects&) const = default;
};

// Runs trusted profile code; call before preparing any native transaction.
// Record policy requires explicit current whole-field grants; validation alone
// neither checks live expected values nor advances revisions.
bool validate_propset_record_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, const PropsetVersions&, const PropsetRecordAssignmentBatch&, std::string&, AdmissionFailure*, bool forward_edit = false);
bool validate_propset_array_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, const PropsetVersions&, const PropsetArrayAssignmentBatch&, std::string&, AdmissionFailure*);
class PreparedPropsetAssignments;
class PreparedPropsetArrayAssignments;
class PreparedObjectAssignments;
bool prepare_propset_array_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, PropsetVersions&, const PropsetArrayAssignmentBatch&, PreparedPropsetArrayAssignments&, std::string&, AdmissionFailure* = nullptr);
bool publish_propset_array_assignments(smalls::Runtime&, PropsetVersions&, PreparedPropsetArrayAssignments&&, PropsetArrayAssignmentBatch&) noexcept;
// Pure changed-effect transforms: preserve values/guards for forward packing;
// inverse swaps sides and guards against the accepted revision (before+1).
// No native lookup, permission grant or same-field conflict rebasing.
bool forward_propset_array_assignments(const PropsetBindings&, const PropsetArrayAssignmentBatch&, PropsetArrayAssignmentBatch&, std::string&);
bool reverse_propset_array_assignments(const PropsetBindings&, const PropsetArrayAssignmentBatch&, PropsetArrayAssignmentBatch&, std::string&);
bool capture_propset_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, const PropsetVersions&, std::span<const PropsetRequestedField>, PropsetAssignmentBatch&, std::string&);
bool prepare_propset_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, PropsetVersions&, const PropsetAssignmentBatch&, PreparedPropsetAssignments&, std::string&, AdmissionFailure*);
bool publish_propset_assignments(smalls::Runtime&, PropsetVersions&, PreparedPropsetAssignments&&, PropsetAssignmentEffects&) noexcept;

// Current scope: persistent fields declared by the assignment schema. The grants
// are explicit dependency-read selections; validating them grants no writes.
// Validation publishes no values, dirty bits or slot revisions. Call before any
// other native transaction is prepared. Outputs remain unchanged on failure.
bool capture_propset_dependencies(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, const PropsetVersions&, std::span<const PropsetRequestedField>, PropsetReadDependencies&, std::string&);
bool validate_propset_dependencies(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, PropsetVersions&, const PropsetReadDependencies&, std::string&, AdmissionFailure* = nullptr);

namespace detail {
// Concrete primitive staging shared by the primitive and mixed server paths.
// No native token and no independently callable counter publication interface.
class PropsetAssignmentChanges {
public:
    PropsetAssignmentChanges() = default;

private:
    friend bool nw::server::prepare_propset_record_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, PropsetVersions&, const PropsetRecordAssignmentBatch&, PreparedPropsetRecordAssignments&, std::string&, AdmissionFailure*);
    friend bool nw::server::publish_propset_record_assignments(smalls::Runtime&, PropsetVersions&, PreparedPropsetRecordAssignments&&, PropsetRecordAssignmentBatch&) noexcept;
    friend class nw::server::PreparedPropsetArrayAssignments;
    friend bool nw::server::prepare_propset_array_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, PropsetVersions&, const PropsetArrayAssignmentBatch&, PreparedPropsetArrayAssignments&, std::string&, AdmissionFailure*);
    friend bool nw::server::publish_propset_array_assignments(smalls::Runtime&, PropsetVersions&, PreparedPropsetArrayAssignments&&, PropsetArrayAssignmentBatch&) noexcept;
    friend class nw::server::PreparedPropsetAssignments;
    friend class nw::server::PreparedObjectAssignments;
    friend bool nw::server::capture_propset_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, const PropsetVersions&, std::span<const PropsetRequestedField>, PropsetAssignmentBatch&, std::string&);
    friend bool nw::server::prepare_propset_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, PropsetVersions&, const PropsetAssignmentBatch&, PreparedPropsetAssignments&, std::string&, AdmissionFailure*);
    friend bool nw::server::publish_propset_assignments(smalls::Runtime&, PropsetVersions&, PreparedPropsetAssignments&&, PropsetAssignmentEffects&) noexcept;
    friend bool nw::server::validate_propset_record_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, const PropsetVersions&, const PropsetRecordAssignmentBatch&, std::string&, AdmissionFailure*, bool);
    friend bool nw::server::validate_propset_array_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, const PropsetVersions&, const PropsetArrayAssignmentBatch&, std::string&, AdmissionFailure*);
    struct Metadata {
        smalls::PropsetSnapshot expected, desired;
        size_t elements = 0;
    };
    struct RecordMetadata {
        smalls::PropsetRecordBindings bindings;
        std::vector<smalls::PropsetRecordAssignment> rows;
    };
    static RecordMetadata admit_records(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>,
        const PropsetVersions&, const PropsetRecordAssignmentBatch&, std::string&, AdmissionFailure&);
    void prepare_records(const PropsetVersions&, const PropsetRecordAssignmentBatch&, PropsetRecordAssignmentBatch&, AdmissionFailure&);
    struct Update {
        size_t index = 0;
        uint64_t version = 0;
    };
    static std::array<smalls::PropsetFieldSelection, smalls::propset_snapshot_fields_limit> admit_requests(
        smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, const PropsetVersions&, std::span<const PropsetRequestedField>);
    static Metadata admit(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, const PropsetVersions&, const PropsetAssignmentBatch&, AdmissionFailure&);
    static void validate_policy(smalls::Runtime&, const PropsetBindings&, const PropsetAssignmentBatch&,
        const PropsetReadDependencies&, std::string&, AdmissionFailure&, std::vector<smalls::ProfileRecordCandidate>* = nullptr,
        bool forward_edit = true);
    static bool capture_admitted(smalls::Runtime&, const PropsetBindings&, const PropsetVersions&,
        std::span<const PropsetRequestedField>, std::span<const smalls::PropsetFieldSelection>, PropsetAssignmentBatch&, std::string&);
    void prepare(smalls::Runtime&, PropsetVersions&, const PropsetAssignmentBatch&, size_t elements, AdmissionFailure& failure);
    static Metadata admit_arrays(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, const PropsetVersions&, const PropsetArrayAssignmentBatch&, AdmissionFailure&);
    void prepare_arrays(const PropsetBindings&, const PropsetVersions&, const PropsetArrayAssignmentBatch&, PropsetArrayAssignmentBatch&, AdmissionFailure&);
    void stage_slot(const PropsetVersions&, PropsetGrantedField, uint32_t element, uint64_t expected, bool changed, AdmissionFailure&);
    void finish_preparation(smalls::Runtime&, PropsetVersions&, AdmissionFailure&);
    bool can_publish(smalls::Runtime&, const PropsetVersions&) const noexcept;
    void publish(PropsetVersions&) noexcept;

    PropsetAssignmentEffects effects_;
    std::vector<Update> updates_;
    std::vector<PropsetSlotVersion> inserted_;
    const smalls::Runtime* runtime_ = nullptr;
    const PropsetVersions* versions_ = nullptr;
    uint64_t world_ = 0, generation_ = 0, runtime_generation_ = 0;
    size_t previous_size_ = 0, final_size_ = 0;
};
} // namespace detail

// One owner-thread epoch's changed slots. Missing admitted slots have version 1;
// reads and no-ops never materialize them. No mutable borrows escape this table.
class PropsetVersions {
public:
    uint64_t world() const noexcept { return world_; }
    uint64_t generation() const noexcept { return generation_; }
    uint64_t runtime_generation() const noexcept { return runtime_generation_; }
    std::span<const PropsetSlotVersion> rows() const noexcept { return rows_; }

private:
    friend class detail::PropsetAssignmentChanges;
    friend bool bind_propset_versions(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetSlotVersion>, PropsetVersions&, std::string&);
    friend bool prune_propset_versions(smalls::Runtime&, const PropsetBindings&, PropsetVersions&, std::string&);
    friend bool prepare_propset_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, PropsetVersions&, const PropsetAssignmentBatch&, PreparedPropsetAssignments&, std::string&, AdmissionFailure*);
    friend bool publish_propset_assignments(smalls::Runtime&, PropsetVersions&, PreparedPropsetAssignments&&, PropsetAssignmentEffects&) noexcept;
    uint64_t world_ = 0, generation_ = 0, runtime_generation_ = 0;
    std::vector<PropsetSlotVersion> rows_;
};

// Owned native replacements/effects and counter staging. Runtime/table/storage
// borrows last only through one exclusive synchronous prepare/publish interval.
// No writers, GC, object or array lifetime changes, service replacement, authority
// grant/binding changes, table move/rebind/prune or independent preparation may
// interleave. Moving/discarding
// never dereferences borrows; moves leave the source not ready. A failed prepare
// into this same output preserves its previous ready state and effects.
class PreparedPropsetAssignments {
public:
    PreparedPropsetAssignments() = default;
    PreparedPropsetAssignments(const PreparedPropsetAssignments&) = delete;
    PreparedPropsetAssignments& operator=(const PreparedPropsetAssignments&) = delete;
    PreparedPropsetAssignments(PreparedPropsetAssignments&&) noexcept = default;
    PreparedPropsetAssignments& operator=(PreparedPropsetAssignments&& other) noexcept;
    bool ready() const noexcept { return native_.ready(); }
    const PropsetAssignmentEffects& effects() const noexcept { return changes_.effects_; }

private:
    friend bool prepare_propset_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, PropsetVersions&, const PropsetAssignmentBatch&, PreparedPropsetAssignments&, std::string&, AdmissionFailure*);
    friend bool publish_propset_assignments(smalls::Runtime&, PropsetVersions&, PreparedPropsetAssignments&&, PropsetAssignmentEffects&) noexcept;
    smalls::PreparedPropsetFields native_;
    detail::PropsetAssignmentChanges changes_;
};

// Same exclusive lifetime as PreparedPropsetAssignments. Changes contain only
// changed whole fields, with pre-commit revisions (publication increments each).
// No profile callback, persistence or client route is supplied by this primitive.
class PreparedPropsetArrayAssignments {
public:
    PreparedPropsetArrayAssignments() = default;
    PreparedPropsetArrayAssignments(const PreparedPropsetArrayAssignments&) = delete;
    PreparedPropsetArrayAssignments& operator=(const PreparedPropsetArrayAssignments&) = delete;
    PreparedPropsetArrayAssignments(PreparedPropsetArrayAssignments&&) noexcept = default;
    PreparedPropsetArrayAssignments& operator=(PreparedPropsetArrayAssignments&& other) noexcept;
    bool ready() const noexcept { return native_.ready(); }
    const PropsetArrayAssignmentBatch& changes() const noexcept { return changes_; }

private:
    friend bool prepare_propset_array_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, PropsetVersions&, const PropsetArrayAssignmentBatch&, PreparedPropsetArrayAssignments&, std::string&, AdmissionFailure*);
    friend bool publish_propset_array_assignments(smalls::Runtime&, PropsetVersions&, PreparedPropsetArrayAssignments&&, PropsetArrayAssignmentBatch&) noexcept;
    smalls::PreparedPropsetArrays native_;
    detail::PropsetAssignmentChanges counters_;
    PropsetArrayAssignmentBatch changes_;
};

// Same exclusive interval and publication contract as primitive array preparation.
// Host-only preparation: no policy callback, durability or client route.
class PreparedPropsetRecordAssignments {
public:
    PreparedPropsetRecordAssignments() = default;
    PreparedPropsetRecordAssignments(const PreparedPropsetRecordAssignments&) = delete;
    PreparedPropsetRecordAssignments& operator=(const PreparedPropsetRecordAssignments&) = delete;
    PreparedPropsetRecordAssignments(PreparedPropsetRecordAssignments&&) noexcept = default;
    PreparedPropsetRecordAssignments& operator=(PreparedPropsetRecordAssignments&&) noexcept = default;
    bool ready() const noexcept { return native_.ready(); }
    const PropsetRecordAssignmentBatch& changes() const noexcept { return changes_; }

private:
    friend bool prepare_propset_record_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, PropsetVersions&, const PropsetRecordAssignmentBatch&, PreparedPropsetRecordAssignments&, std::string&, AdmissionFailure*);
    friend bool publish_propset_record_assignments(smalls::Runtime&, PropsetVersions&, PreparedPropsetRecordAssignments&&, PropsetRecordAssignmentBatch&) noexcept;
    smalls::PreparedPropsetArrays native_;
    detail::PropsetAssignmentChanges counters_;
    PropsetRecordAssignmentBatch changes_;
};

// Cold trusted seed ingestion, <=100000 unique eligible slots with
// versions 2..INT64_MAX and existing live components. Sorted owned publication.
// Primitive and record arrays use propset_array_version_element for the whole field;
// scalar/fixed fields retain ordinary element indices.
// Same-world replacement requires a strictly greater schema generation, even
// after Runtime replacement. Failure preserves the complete prior table.
bool bind_propset_versions(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetSlotVersion> input, PropsetVersions& output, std::string& error);

// Cold current-epoch sweep removes only genuinely destroyed/replaced full owners.
// Live counters survive view closure, permission changes and document movement.
bool prune_propset_versions(smalls::Runtime& runtime, const PropsetBindings& bindings,
    PropsetVersions& versions, std::string& error);

// Current host grants are <=4096 sorted, unique, nonoverlapping exact ranges.
// Each request range must fit one grant. Host scope/role/revocation admission is
// separate; read audiences and field eligibility never grant object permission.
// Capture <=128 rows/16 owners/128 values per row; scalar/fixed storage only.
// Dynamic selection rejects until structural versions exist. No component or
// counter creation; output has current values on both sides and current guards.
bool capture_propset_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetRequestedField> grants, const PropsetVersions& versions,
    std::span<const PropsetRequestedField> requests, PropsetAssignmentBatch& output, std::string& error);

// Explicit sorted/unique whole-field grants (<=4096), not page-range grants.
// <=128 unique requests/16 owners, complete dynamic primitive arrays only;
// combined before+after elements <=16384. Empty arrays are valid. Reads do not
// materialize components/counters; failure preserves the complete output.
bool capture_propset_array_assignments(smalls::Runtime&, const PropsetBindings&,
    std::span<const PropsetGrantedField> grants, const PropsetVersions&,
    std::span<const PropsetGrantedField> requests, PropsetArrayAssignmentBatch&, std::string&);

// Completes admission, effects/counter staging, ledger capacity reservation and
// checked native preparation. No native values/dirty flags/logical counters
// change. Failure preserves the previous prepared output; capacity may grow.
// Caller inputs/bindings/grants need live only during this call. Prepared effects
// own <=16384 rows/1 MiB row/value payload and may be inspected before publication.
// Indexed batches admit <=128 unique owner/field groups/16384 selected elements;
// every index must fit an exact grant. Unselected gaps are never read or written.
bool prepare_propset_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetRequestedField> grants, PropsetVersions& versions,
    const PropsetAssignmentBatch& input, PreparedPropsetAssignments& output, std::string& error, AdmissionFailure* failure = nullptr);

// Exact live receivers/context must match preparation before any native store.
// Invalid/default/moved/consumed tokens reject without output changes; wrong
// receivers do not consume readiness. Valid publication consumes it once, even
// for empty/no-op batches. No allocation, capture, callback or fallible work
// follows native publication. Lifetime constraints above remain caller duties.
bool publish_propset_assignments(smalls::Runtime& runtime, PropsetVersions& versions,
    PreparedPropsetAssignments&& prepared, PropsetAssignmentEffects& output) noexcept;

// Same checked batch path as prepare/publish, with their failure guarantees.
// No durability, personal undo, transport route or profile callback.
bool apply_propset_assignments(smalls::Runtime& runtime, const PropsetBindings& bindings,
    std::span<const PropsetRequestedField> grants, PropsetVersions& versions,
    const PropsetAssignmentBatch& input, PropsetAssignmentEffects& output, std::string& error);

// Pure metadata transform of accepted changed slots into one indexed batch.
// Expected=after, desired=before, guard=recorded after-version. Does not inspect
// native values, grant permission or rebase personal-history guards. Output is
// owned and unchanged on malformed effects, stale declarations or budget failure.
bool reverse_propset_assignments(const PropsetBindings& bindings, const PropsetAssignmentEffects& input,
    PropsetAssignmentBatch& output, std::string& error);

// Same checked sparse packing, expected=before, desired=after and before-version
// guards. Used to capture accepted changes for durable recovery; no native reads.
bool forward_propset_assignments(const PropsetBindings& bindings, const PropsetAssignmentEffects& input,
    PropsetAssignmentBatch& output, std::string& error);

} // namespace nw::server
