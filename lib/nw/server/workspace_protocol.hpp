#pragma once

#include "object_properties.hpp"
#include "workspace_store.hpp"

#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace nw::server {

constexpr uint32_t workspace_protocol_version = 1;
constexpr size_t workspace_edit_rows_limit = object_text_fields_limit;
constexpr size_t workspace_text_limit = object_text_limit;
constexpr size_t workspace_change_rows_limit = object_text_rows_limit;
constexpr size_t workspace_change_bytes_limit = object_text_bytes_limit;
using WorkspaceTextField = ObjectTextField;
using WorkspaceTextRow = ObjectTextRow;
using WorkspaceStrrefRow = ObjectStrrefRow;

enum class WorkspaceOperation : uint8_t { localized_texts = 1,
    text_strrefs = 2,
    undo = 3,
    redo = 4 };

struct WorkspaceContext {
    std::string store_token;
    uint64_t world = 0;
    uint64_t grant_generation = 0;
    std::string schema_digest;
    bool operator==(const WorkspaceContext&) const = default;
};

struct WorkspaceEditRequest {
    WorkspaceContext context;
    int64_t stream = 0;
    int64_t sequence = 0;
    WorkspaceOperation operation = WorkspaceOperation::localized_texts;
    std::vector<WorkspaceTextRow> texts;
    std::vector<WorkspaceStrrefRow> strrefs;
    int64_t history = 0; // One existing history step for undo/redo; not an inverse.
    bool operator==(const WorkspaceEditRequest&) const = default;
};
// Ephemeral presentation only, never a durable recovery identity or authority.
// Outcome v2 carries 1..128 unique source-order handles in one live Area.
struct WorkspaceCreationHint {
    uint64_t world = 0, generation = 0;
    ObjectHandle area;
    std::vector<ObjectHandle> objects;
    bool operator==(const WorkspaceCreationHint&) const = default;
};
struct WorkspaceOutcomeReply {
    WorkspaceRequest request;
    WorkspaceOutcome outcome;
    std::optional<WorkspaceCreationHint> created;
};
struct WorkspaceReady {
    WorkspaceContext context;
    bool can_edit = false;
    uint32_t operations = 0;
    int64_t commit = 0, files_written = 0;
    uint32_t typed_version = 0; // 1: RNWI/RNWQ/RNWC. Availability, never a field grant.
    bool operator==(const WorkspaceReady&) const = default;
};
struct WorkspaceOutcomeAcknowledgment {
    std::string store_token;
    WorkspaceAcknowledgment applied;
};
enum class WorkspaceStreamKind : uint8_t { discover,
    open,
    resume,
    opened,
    resumed };
enum class WorkspaceStreamStatus : uint8_t { ok,
    busy,
    denied,
    unavailable };
struct WorkspaceStreamMessage {
    WorkspaceStreamKind kind = WorkspaceStreamKind::discover;
    WorkspaceContext context;
    int64_t stream = 0;
    std::string secret;                                       // Resume request/open success only; never log this payload.
    WorkspaceStreamStatus status = WorkspaceStreamStatus::ok; // Replies only.
    bool operator==(const WorkspaceStreamMessage&) const = default;
};
enum class WorkspaceLifecycleKind : uint8_t {
    create_areas = 1,
    delete_areas = 2,
    create_blueprints = 3,
    save_as_blueprints = 4,
    update_blueprints = 5,
    scan_blueprint_references = 6,
    apply_blueprint_references = 7,
    cancel_blueprint_references = 8,
    restore_blueprint_references = 9,
    set_preview_test_actor = 10,
    get_preview_test_actor = 11,
};

struct WorkspaceAreaCreateRow {
    std::string directory;
    std::string resref;
    std::string name;
    std::string tileset;
    int32_t width = 4;
    int32_t height = 4;
    bool operator==(const WorkspaceAreaCreateRow&) const = default;
};

struct WorkspaceAreaDeleteRow {
    uint32_t resource_id = 0;
    std::string expected_path;
    bool operator==(const WorkspaceAreaDeleteRow&) const = default;
};

struct WorkspaceBlueprintCreateRow {
    uint32_t resource_type = 0;
    std::string directory;
    std::string resref;
    std::string name;
    std::string last_name;
    int32_t race = -1;
    int32_t class_id = -1;
    int32_t base_item = -1;
    bool operator==(const WorkspaceBlueprintCreateRow&) const = default;
};

struct WorkspaceBlueprintSaveAsRow {
    ObjectHandle source{};
    std::string directory;
    std::string resref;
    bool operator==(const WorkspaceBlueprintSaveAsRow&) const = default;
};

struct WorkspaceBlueprintUpdateRow {
    ObjectHandle source{};
    bool operator==(const WorkspaceBlueprintUpdateRow&) const = default;
};

struct WorkspaceBlueprintReferenceScan {
    std::string resref;
    uint32_t resource_type = 0;
    bool whole_module = false;
    uint32_t area_resource_id = 0;
    bool operator==(const WorkspaceBlueprintReferenceScan&) const = default;
};

constexpr size_t workspace_lifecycle_batch_limit = 4;

struct WorkspaceLifecycleRequest {
    uint64_t request = 0;
    uint64_t world = 0;
    uint64_t catalog_generation = 0;
    uint64_t content_revision = 0;
    WorkspaceLifecycleKind kind = WorkspaceLifecycleKind::create_areas;
    std::vector<WorkspaceAreaCreateRow> areas;
    std::vector<WorkspaceAreaDeleteRow> deletions;
    std::vector<WorkspaceBlueprintCreateRow> blueprints;
    std::vector<WorkspaceBlueprintSaveAsRow> save_as;
    std::vector<WorkspaceBlueprintUpdateRow> updates;
    WorkspaceBlueprintReferenceScan reference_scan;
    std::string operation_id;
    std::string actor_path;
    bool operator==(const WorkspaceLifecycleRequest&) const = default;
};

struct WorkspaceLifecycleReply {
    uint64_t request = 0;
    uint64_t world = 0;
    uint64_t catalog_generation = 0;
    uint64_t content_revision = 0;
    WorkspaceLifecycleKind kind = WorkspaceLifecycleKind::create_areas;
    bool ok = false;
    std::string diagnostic;
    std::vector<std::string> paths;
    std::string operation_id;
    std::string stage;
    uint64_t instances = 0;
    uint64_t covered = 0;
    uint64_t reference_uses = 0;
    std::string actor_path;
    bool operator==(const WorkspaceLifecycleReply&) const = default;
};

// Owned tagged wire alternatives. Server replies are not valid client messages.
using WorkspaceClientMessage = std::variant<WorkspaceStreamMessage, WorkspaceRequest,
    WorkspaceOutcomeAcknowledgment, WorkspaceEditRequest, WorkspaceLifecycleRequest>;
using WorkspaceServerMessage = std::variant<WorkspaceReady, WorkspaceStreamMessage, WorkspaceOutcomeReply,
    WorkspaceOutcomeAcknowledgment, WorkspaceLifecycleReply>;

// Documents already bounded/parsed by detail::read_json. Direction-checked
// replies only; shared with the client pump to avoid trial JSON decoders.
bool decode_workspace_server_documents(std::span<const nlohmann::json> input, std::span<WorkspaceServerMessage> output);
struct WorkspaceDocumentRevision {
    uint32_t id = 0;
    uint64_t before = 0;
    uint64_t after = 0;
    bool operator==(const WorkspaceDocumentRevision&) const = default;
};
struct WorkspaceChanges {
    uint64_t world = 0, subscription = 0, sequence = 0, commit = 0;
    std::vector<WorkspaceDocumentRevision> documents;
    std::vector<WorkspaceTextRow> texts;
    std::vector<WorkspaceStrrefRow> strrefs;
    bool operator==(const WorkspaceChanges&) const = default;
};
struct WorkspaceChangePart {
    uint64_t world = 0, subscription = 0, sequence = 0, commit = 0;
    uint32_t total = 0, offset = 0;
    std::string bytes;
    bool operator==(const WorkspaceChangePart&) const = default;
};

// All protocol arrays own their data. Capacity mismatch leaves output untouched;
// malformed input clears only its corresponding output and returns false.
// Request encoding is canonical and strict UTF-8; no replacement/truncation.
bool encode_workspace_requests(std::span<const WorkspaceEditRequest> input, std::span<std::string> output);
bool decode_workspace_requests(std::span<const std::string_view> input, std::span<WorkspaceEditRequest> output);
bool identify_workspace_requests(std::span<const WorkspaceEditRequest> input, std::span<WorkspaceRequest> output);
bool encode_workspace_outcomes(std::span<const WorkspaceOutcomeReply> input, std::span<std::string> output);
bool decode_workspace_outcomes(std::span<const std::string_view> input, std::span<WorkspaceOutcomeReply> output);
bool encode_workspace_queries(std::span<const WorkspaceRequest> input, std::span<std::string> output);
bool decode_workspace_queries(std::span<const std::string_view> input, std::span<WorkspaceRequest> output);
bool encode_workspace_readiness(std::span<const WorkspaceReady> input, std::span<std::string> output);
bool decode_workspace_readiness(std::span<const std::string_view> input, std::span<WorkspaceReady> output);
bool encode_workspace_acknowledgments(std::span<const WorkspaceOutcomeAcknowledgment> input, std::span<std::string> output);
bool decode_workspace_acknowledgments(std::span<const std::string_view> input, std::span<WorkspaceOutcomeAcknowledgment> output);
bool encode_workspace_streams(std::span<const WorkspaceStreamMessage> input, std::span<std::string> output);
bool decode_workspace_streams(std::span<const std::string_view> input, std::span<WorkspaceStreamMessage> output);
bool encode_workspace_lifecycle_requests(std::span<const WorkspaceLifecycleRequest> input, std::span<std::string> output);
bool decode_workspace_lifecycle_requests(std::span<const std::string_view> input, std::span<WorkspaceLifecycleRequest> output);
bool encode_workspace_lifecycle_replies(std::span<const WorkspaceLifecycleReply> input, std::span<std::string> output);
bool decode_workspace_lifecycle_replies(std::span<const std::string_view> input, std::span<WorkspaceLifecycleReply> output);
bool decode_workspace_client_messages(std::span<const std::string_view> input, std::span<WorkspaceClientMessage> output);

// Prepare all parts before durable acceptance. Caller queues one bounded part
// at a time through existing GNS scheduling; this is not an unbounded send queue.
bool split_workspace_changes(std::span<const WorkspaceChanges> input, std::span<std::vector<WorkspaceChangePart>> output);
bool encode_workspace_change_parts(std::span<const WorkspaceChangePart> input, std::span<std::string> output);
bool decode_workspace_change_parts(std::span<const std::string_view> input, std::span<WorkspaceChangePart> output);

enum class WorkspacePartStatus : uint8_t { incomplete,
    complete,
    duplicate,
    stale,
    invalid };
// One subscribed delivery stream. Snapshot installation establishes its initial
// world/subscription/next sequence/commit. A failed stream needs a new snapshot.
struct WorkspaceChangeBuffer {
    uint64_t world = 0, subscription = 0, next_sequence = 1, last_commit = 0;
    uint64_t active_sequence = 0, active_commit = 0;
    uint32_t total = 0;
    std::string bytes;
    std::string last_digest; // Detect changed retransmission of the last delivery.
    bool failed = false;
};
bool assemble_workspace_changes(WorkspaceChangeBuffer& buffer, std::span<const WorkspaceChangePart> input,
    std::span<WorkspaceChanges> output, std::span<WorkspacePartStatus> results);

// Syntactic type/field validation only. Admission must still resolve exact live
// handles against native objects, document membership and the trusted grant.
bool valid_workspace_field(ObjectHandle object, WorkspaceTextField field);

} // namespace nw::server
