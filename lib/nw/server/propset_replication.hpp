#pragma once

#include "admission.hpp"

#include "../objects/ObjectInspection.hpp"
#include "../smalls/propset_snapshot.hpp"
#include "../smalls/propset_views.hpp"
#include "../smalls/record_snapshot.hpp"

namespace nw::smalls {
struct Runtime;
struct ProfileRecordView;
}

namespace nw::server {

constexpr size_t propset_manifest_bytes_limit = 256 * 1024;
constexpr size_t propset_manifest_owned_limit = 1024 * 1024;
constexpr size_t propset_schemas_limit = 256;
constexpr size_t propset_fields_limit = smalls::propset_bindings_fields_limit;
constexpr size_t propset_grants_limit = 4096;
constexpr size_t propset_baseline_batch_limit = 16;

enum class PropsetTypeKind : uint8_t {
    primitive = 0,
    newtype = 1,
    alias = 2,
};
struct PropsetSchemaType {
    PropsetTypeKind kind = PropsetTypeKind::primitive;
    std::string name;
    bool operator==(const PropsetSchemaType&) const = default;
};
struct PropsetSchemaField {
    std::string name;
    smalls::PropsetPrimitive primitive = smalls::PropsetPrimitive::integer;
    smalls::PropsetFieldShape shape = smalls::PropsetFieldShape::scalar;
    uint32_t extent = 1, total_limit = 1;
    std::vector<PropsetSchemaType> types; // Declared element type through primitive.
    uint32_t record = 0;                  // Record-array schema table position + 1; otherwise zero.
    bool operator==(const PropsetSchemaField&) const = default;
};
struct PropsetSchema {
    std::string name;
    ObjectType object_type = ObjectType::invalid; // Unrestricted when invalid.
    std::vector<PropsetSchemaField> fields;
    bool operator==(const PropsetSchema&) const = default;
};
struct PropsetViewMember {
    uint32_t schema = 0, field = 0;
    smalls::PropsetClient clients = smalls::PropsetClient::shared;
    bool operator==(const PropsetViewMember&) const = default;
};
struct InformationRecordSchema {
    uint8_t clients = 0; // 0 absent; otherwise game/toolset/shared, never permission.
    std::string schema;
    std::vector<smalls::RecordColumn> columns; // Metadata only; zero offsets.
    std::vector<std::string> parameters;       // Ordered integer selection arguments.
    bool operator==(const InformationRecordSchema&) const = default;
};
struct PropsetInformationView {
    std::string name;
    std::vector<PropsetViewMember> fields;
    uint8_t presentation_clients = 0; // 0 none, 1 game, 2 toolset, 3 both; not permission.
    InformationRecordSchema records;
    bool operator==(const PropsetInformationView&) const = default;
};
struct PropsetManifest {
    uint64_t world = 0, generation = 0;
    std::vector<PropsetSchema> schemas;
    std::vector<PropsetInformationView> views;
    struct RecordSchema {
        std::string name;
        std::vector<smalls::RecordColumn> columns;
        bool operator==(const RecordSchema&) const = default;
    };
    std::vector<RecordSchema> record_schemas;
    struct ResourcePreparation {
        std::string name;
        uint32_t schema = 0, field = 0; // Generation-local target IDs, never a grant.
        bool operator==(const ResourcePreparation&) const = default;
    };
    std::vector<ResourcePreparation> resource_preparations;
    bool operator==(const PropsetManifest&) const = default;
};
struct InformationRecordSelection {
    ObjectHandle owner{};
    uint32_t view = 0;  // Sorted manifest view position + 1.
    uint8_t client = 1; // One audience; never a permission grant.
    std::vector<int32_t> arguments;
    bool operator==(const InformationRecordSelection&) const = default;
};

// Whole-batch metadata preflight, without native lookup or provider execution.
// 1..16 distinct live-handle-shaped selections, declared audience and exact
// argument counts. Host must separately check scope, grants and generations.
bool validate_record_selections(const PropsetManifest& manifest,
    std::span<const InformationRecordSelection> selections, std::string& error);
bool valid_record_selection(const InformationRecordSelection& selection) noexcept;

// Canonical, bounded RNPS structural metadata only. No TypeIDs, offsets, values
// or executable code. Sorted schema/field positions + 1 are the negotiated IDs.
// RNPS v1 only. Tables contain record schemas, propset schemas, named views,
// and resource preparations, including empty tables. Each field includes its
// record schema ID (zero for primitive fields). Each view includes explicit
// presentation and record audiences; enabled records carry schema/columns and
// ordered parameters. <=256 views, <=4096 raw members, <=64 record columns and
// <=3 integer parameters. Selected record requests remain bounded to 16.
// Providers, field indices and TypeIDs stay server-local. View positions + 1
// are generation-scoped IDs. Audience masks describe needs, not permissions.
// Resource preparations name record-array targets, never grant write access.
// Primitive tag 3 represents dynamic core.types.ResRef arrays.
// <=16 rows, <=256 KiB wire/1 MiB owned per manifest, atomic batch failure.
// Exact layout and semantic compatibility limitations: issues/server-client-plan.md.
bool validate_propset_manifests(std::span<const PropsetManifest> input, std::string& error);
bool encode_propset_manifests(std::span<const PropsetManifest> input, std::span<std::string> output, std::string& error);
bool decode_propset_manifests(std::span<const std::string_view> input, std::span<PropsetManifest> output, std::string& error);

// Bounded named selections against validated immutable metadata. Syntax and
// advertised audience only; host separately checks grants, scope and sequence.
bool validate_information_selections(const PropsetManifest& manifest,
    std::span<const NamedInspectionSelection> selections, std::string& error);

struct PropsetExportField {
    std::string_view schema, field;
    uint32_t total_limit = smalls::propset_snapshot_array_limit; // Dynamic arrays; fixed/scalar use extent.
};
struct PropsetGrantedField {
    ObjectHandle owner;
    uint32_t schema = 0, field = 0;
    auto operator<=>(const PropsetGrantedField&) const = default;
};
struct PropsetRequestedField {
    PropsetGrantedField target;
    uint32_t first = 0, count = 1;
    bool operator==(const PropsetRequestedField&) const = default;
};
struct PropsetCaptureRequest {
    uint64_t world = 0, generation = 0, source_sequence = 0;
    std::vector<PropsetRequestedField> fields;
    bool operator==(const PropsetCaptureRequest&) const = default;
};

struct PropsetBaselineField {
    PropsetGrantedField target;
    smalls::PropsetPrimitive primitive = smalls::PropsetPrimitive::integer;
    bool present = false;
    uint32_t total = 0, first = 0, offset = 0, count = 0;
    bool operator==(const PropsetBaselineField&) const = default;
};
// Server-described, owned selected state. Offsets address the primitive buffers;
// advertised schema/field IDs are never local Runtime binding indices.
struct PropsetBaseline {
    uint64_t world = 0, generation = 0, source_sequence = 0;
    std::vector<PropsetBaselineField> fields;
    std::vector<int32_t> integers;
    std::vector<float> reals;
    std::vector<uint8_t> booleans;
    uint64_t catalogue_generation = 0; // Server capture stamp; zero cannot join shared rules.
    std::vector<std::string> resources;
    bool operator==(const PropsetBaseline&) const = default;
};

// RNPB v1 only: catalogue_generation:u64 follows source_sequence.
// Primitive tag 3 carries length-prefixed resource-reference values.
// <=16 groups, <=128 rows/16 owners/128 values per page and <=1 MiB
// wire/owned per group. Structural codecs need no Runtime or local objects.
// Decode alone does not authorize installation: validate against the server's
// immutable manifest and exact pending request batch before exposing values.
// All outputs are owned; any failure preserves the complete prior output batch.
bool encode_propset_baselines(std::span<const PropsetBaseline> input, std::span<std::string> output, std::string& error);
bool decode_propset_baselines(std::span<const std::string_view> input, std::span<PropsetBaseline> output, std::string& error);
bool validate_propset_baselines(const PropsetManifest& manifest, std::span<const PropsetCaptureRequest> requests,
    std::span<const PropsetBaseline> input, std::string& error);

class PropsetReadGrant;
class PropsetViewBindings;
class PropsetVersions;
class PreparedPropsetAssignments;
class PreparedObjectAssignments;
struct PropsetSlotVersion;
struct PropsetAssignmentBatch;
struct PropsetArrayAssignmentBatch;
class PreparedPropsetArrayAssignments;
struct PropsetAssignmentEffects;
namespace detail {
class PropsetAssignmentChanges;
}
class PropsetBindings {
public:
    const PropsetManifest& manifest() const noexcept { return manifest_; }
    uint64_t runtime_generation() const noexcept { return local_.generation(); }
    // Cold-compiled union of named-view audiences. Unknown/unlisted IDs return
    // zero; this is membership metadata, not an object read grant.
    uint8_t view_clients(uint32_t schema, uint32_t field) const noexcept;
    // Selected-profile assignment eligibility, not a grant or executable route.
    // Unknown/unlisted IDs return false; received read metadata never opts in.
    bool assignment_allowed(uint32_t schema, uint32_t field) const noexcept;

private:
    friend class detail::PropsetAssignmentChanges;
    friend class PreparedObjectAssignments;
    friend bool declare_propset_fields(smalls::Runtime&, uint64_t, uint64_t, std::span<const PropsetExportField>, PropsetBindings&, std::string&);
    friend bool declare_propset_views(smalls::Runtime&, uint64_t, uint64_t, std::span<const smalls::PropsetViewDefinition>, PropsetViewBindings&, std::string&, std::span<const smalls::ProfileRecordView>, std::span<const smalls::PropsetAssignmentDefinition>);
    friend bool bind_propset_schemas(smalls::Runtime&, const PropsetManifest&, PropsetBindings&, std::string&);
    friend bool grant_propset_fields(const PropsetBindings&, uint64_t, std::span<const PropsetGrantedField>, PropsetReadGrant&, std::string&);
    friend bool capture_granted_propsets(smalls::Runtime&, const PropsetBindings&, const PropsetReadGrant&, const PropsetCaptureRequest&, uint64_t, smalls::PropsetSnapshot&, std::string&);
    friend bool bind_propset_versions(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetSlotVersion>, PropsetVersions&, std::string&);
    friend bool capture_propset_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, const PropsetVersions&, std::span<const PropsetRequestedField>, PropsetAssignmentBatch&, std::string&);
    friend bool capture_propset_array_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, const PropsetVersions&, std::span<const PropsetGrantedField>, PropsetArrayAssignmentBatch&, std::string&);
    friend bool prepare_propset_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetRequestedField>, PropsetVersions&, const PropsetAssignmentBatch&, PreparedPropsetAssignments&, std::string&, AdmissionFailure*);
    friend bool prepare_propset_array_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, PropsetVersions&, const PropsetArrayAssignmentBatch&, PreparedPropsetArrayAssignments&, std::string&, AdmissionFailure*);
    friend bool validate_propset_array_assignments(smalls::Runtime&, const PropsetBindings&, std::span<const PropsetGrantedField>, const PropsetVersions&, const PropsetArrayAssignmentBatch&, std::string&, AdmissionFailure*);
    PropsetManifest manifest_;
    smalls::PropsetFieldBindings local_;
    std::vector<uint32_t> first_fields_; // Schema index -> first local binding.
    std::vector<uint8_t> view_clients_;  // Same flat field order; <=4096 bytes.
    struct AssignmentRule {
        int32_t minimum = INT32_MIN, maximum = INT32_MAX;
        bool allowed = false;
    };
    std::vector<AssignmentRule> assignments_; // Same flat field order; <=4096 server-local rules.
    std::string digest_;                      // Exact canonical manifest, not a profile/rules proof.
};
class PropsetReadGrant {
private:
    friend bool grant_propset_fields(const PropsetBindings&, uint64_t, std::span<const PropsetGrantedField>, PropsetReadGrant&, std::string&);
    friend bool capture_granted_propsets(smalls::Runtime&, const PropsetBindings&, const PropsetReadGrant&, const PropsetCaptureRequest&, uint64_t, smalls::PropsetSnapshot&, std::string&);
    uint64_t sequence_ = 0, runtime_generation_ = 0;
    std::string digest_;
    std::vector<PropsetGrantedField> fields_;
};

// Owner-thread configuration batches, borrowing declarations/Runtime for the
// call only. Output owns its metadata and local bindings, which expire with the
// Runtime generation. World/generation must not be reused for changed metadata.
// Empty exports declare nothing; fields are never inferred from UI/profile names.
bool declare_propset_fields(smalls::Runtime& runtime, uint64_t world, uint64_t generation,
    std::span<const PropsetExportField> input, PropsetBindings& output, std::string& error);
// Optional local structural binding, not a receiver requirement. Does NOT prove
// compatible executable code/rules. Baseline receivers use the server manifest.
bool bind_propset_schemas(smalls::Runtime& runtime, const PropsetManifest& manifest,
    PropsetBindings& output, std::string& error);

// Trusted host policy only, never a decoded client command. <=4096 exact native
// owner/field grants, no descendants; caller already checked session/object scope.
// Empty input revokes all. Grants bind the entire manifest and source sequence.
bool grant_propset_fields(const PropsetBindings& bindings, uint64_t source_sequence,
    std::span<const PropsetGrantedField> input, PropsetReadGrant& output, std::string& error);
// Checks ALL permissions before capture. <=128 selections/16 owners/128 values per
// page. Host supplies current sequence. No pins/subscriptions or rule consumers.
// Output binding indices refer to canonical schema-major field order, not wire IDs.
// All four transforms preserve their complete prior output on any failure.
bool capture_granted_propsets(smalls::Runtime& runtime, const PropsetBindings& bindings,
    const PropsetReadGrant& grant, const PropsetCaptureRequest& request, uint64_t current_sequence,
    smalls::PropsetSnapshot& output, std::string& error);

// Server owner-thread batch: reuse admitted capture, map local bindings to the
// requested advertised IDs and move owned values. <=16 groups; atomic output.
bool capture_propset_baselines(smalls::Runtime& runtime, const PropsetBindings& bindings,
    const PropsetReadGrant& grant, std::span<const PropsetCaptureRequest> requests, uint64_t current_sequence,
    std::span<PropsetBaseline> output, std::string& error);

struct PropsetViewSelection {
    ObjectHandle owner;
    uint32_t view = 0;                                               // Sorted view position + 1 in the current manifest.
    smalls::PropsetClient client = smalls::PropsetClient::game;      // Exactly one audience.
    uint32_t first = 0, count = smalls::propset_snapshot_page_limit; // Array pages only.
};
class PropsetViewBindings {
public:
    const PropsetBindings& fields() const noexcept { return fields_; }
    std::span<const PropsetInformationView> views() const noexcept { return fields_.manifest().views; }

private:
    friend bool declare_propset_views(smalls::Runtime&, uint64_t, uint64_t,
        std::span<const smalls::PropsetViewDefinition>, PropsetViewBindings&, std::string&, std::span<const smalls::ProfileRecordView>, std::span<const smalls::PropsetAssignmentDefinition>);
    PropsetBindings fields_;
};

// Trusted declaration batch -> one world's compiled view/field tables. No
// permissions, native lookups or capture. Reuse existing schema, names and bounds;
// repeated cross-view fields must agree on maximum. Atomic owned output.
// Host must advance schema generation for changed view membership as well as
// changed field schemas; view IDs are not independently persistent identities.
// Optional prevalidated profile record declarations merge by view name; only
// schema, columns, audience and parameter names enter the manifest. No provider
// executes here. Record metadata changes also invalidate the canonical digest.
// Assignment declarations must name already exported fields. They compile only
// server-local eligibility; changed eligibility also requires a new generation.
bool declare_propset_views(smalls::Runtime& runtime, uint64_t world, uint64_t generation,
    std::span<const smalls::PropsetViewDefinition> input, PropsetViewBindings& output, std::string& error,
    std::span<const smalls::ProfileRecordView> records = {},
    std::span<const smalls::PropsetAssignmentDefinition> assignments = {});
// <=16 owner/view selections -> <=128 exact field pages in one capture request.
// Scalar fields select one value; first/count apply to arrays. Unknown views,
// invalid audience/owner syntax, empty audience result, overlaps and limits reject
// atomically. This expands information needs only: capture still requires every
// host field grant, live owner and current sequence. No Runtime/client rule code.
bool select_propset_views(const PropsetViewBindings& bindings, uint64_t source_sequence,
    std::span<const PropsetViewSelection> input, PropsetCaptureRequest& output, std::string& error);
// Same expansion for server-described metadata, without a Runtime or local
// bindings. Validates the bounded manifest before indexing; outputs carry its
// world/generation. Callers use the currently installed manifest, not cached IDs.
bool select_propset_views(const PropsetManifest& manifest, uint64_t source_sequence,
    std::span<const PropsetViewSelection> input, PropsetCaptureRequest& output, std::string& error);

} // namespace nw::server
