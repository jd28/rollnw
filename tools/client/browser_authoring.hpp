#pragma once

#include <nw/server/workspace_intents.hpp>
#include <nw/server/workspace_protocol.hpp>

#include <filesystem>
#include <optional>
#include <string_view>

namespace nw::toolset {

enum class BrowserAuthoringPhase : uint8_t { disabled,
    discovering,
    opening,
    resuming,
    ready,
    capturing,
    submitting,
    reconciling,
    disconnected,
    failed };

struct BrowserIntegerAssignment {
    server::PropsetGrantedField target;
    int32_t expected = 0, desired = 0;
    uint32_t element = 0;
    bool is_real = false;
    float expected_real = 0.0f, desired_real = 0.0f;
};
struct BrowserIntegerChoiceLease {
    uint32_t source = 0;
    int32_t property = 0, current = 0;
};
struct BrowserIntegerDependency {
    server::PropsetGrantedField target;
    int32_t expected = 0;
    uint32_t element = 0;
};
// Temporary profile record query shared by scalar and collection candidates.
struct BrowserRecordCandidate {
    std::filesystem::path directory;
    uint64_t catalog_generation = 0;
    uint64_t parent = 0, manifest = 0, rules = 0, request = 0, started_ms = 0;
    std::vector<server::InformationRecordSelection> selections;
    bool cancelled = false;
};
struct BrowserIntegerEdit {
    std::vector<BrowserIntegerAssignment> rows; // 1..128 scalar/element assignments.
    uint64_t publication = 0, request = 0;
    // Owned by the queued gesture, independent of the temporary popup data.
    std::optional<BrowserIntegerChoiceLease> choice;
    std::vector<BrowserIntegerDependency> dependencies;
    std::optional<BrowserRecordCandidate> candidate;
};

struct BrowserArrayElementEdit {
    server::PropsetGrantedField target;
    uint32_t element = 0;
    int32_t expected = 0, desired = 0;
};

struct BrowserArrayEdit {
    server::PropsetArrayAssignmentBatch values;
    uint64_t publication = 0, request = 0;
    // Nonzero for received list gestures; zero retains the creature-array owner.
    uint64_t list_generation = 0;
    std::optional<BrowserArrayElementEdit> element_edit;
};

// Owned complete record collections from the displayed publication. Revision
// authority is acquired by capture; the gesture's revisions are never trusted.
enum class BrowserRecordOrigin : uint8_t { details,
    spells,
    lists };
struct BrowserRecordResources {
    std::vector<server::WorkspaceResourceRecord> fields;   // 1..4 targets; versions replaced by capture.
    std::vector<server::WorkspacePreviewResource> sources; // Ordered keys, never local files/objects.
};
struct BrowserRecordEdit {
    server::PropsetRecordAssignmentBatch values;
    uint64_t publication = 0, request = 0;
    std::optional<BrowserRecordCandidate> candidate;
    BrowserRecordOrigin origin = BrowserRecordOrigin::details;
    uint64_t publication_generation = 0;             // Lists pair their publication with the host reset generation.
    std::optional<BrowserRecordResources> resources; // Exclusive with values.fields and candidate.
};

struct BrowserStringEdit {
    ObjectHandle owner{};
    std::string field, expected, desired;
    uint64_t publication = 0, request = 0;
};

struct BrowserSpatialEdit {
    ObjectHandle area{};
    uint64_t publication = 0, request = 0;
    std::vector<ObjectSpatialAssignment> rows;
    std::vector<ObjectSpawnAssignment> spawns;
};

struct BrowserVariableEdit {
    ObjectHandle owner{};
    uint64_t publication = 0, request = 0;
    std::vector<ScalarVariableAssignment> rows;
};

struct BrowserPlacementEdit {
    uint64_t publication = 0, request = 0;
    std::vector<InventoryPlacementAssignment> rows;
    std::vector<server::WorkspaceEquipmentAction> equipment;               // Exclusive with rows/container ops.
    std::vector<server::WorkspaceContainerRemoval> container_removals;     // Exclusive with rows/equipment/placements.
    std::vector<server::WorkspaceContainerPlacement> container_placements; // Exclusive with rows/equipment/removals.
    bool store_list = false;                                               // True when publication belongs to BrowserLists store_inventory rather than InventoryWorkbenchViewState.
};

struct BrowserTileAssignment {
    server::TileFieldTarget target;
    int32_t expected = 0, desired = 0;
};
struct BrowserTileEdit {
    uint64_t publication = 0, request = 0;
    std::vector<server::TileGridIdentity> grids;
    std::vector<BrowserTileAssignment> rows;
    std::vector<server::WorkspaceAreaMemberGrant> removals;
};

struct BrowserMemberEdit {
    uint64_t publication = 0, request = 0;
    std::vector<server::WorkspaceAreaMemberGrant> targets; // 1..128 unique placed members, selection order.
    bool duplicate = false;
};

// One UI-thread connection session, explicitly started by an authoring consumer.
// One control in flight; no native objects or shared writable cache. Closing the
// socket invalidates captures but retains an ambiguous intent and resume secret.
// This memory is not a client-process crash journal. Never log secret/payloads.
struct BrowserAuthoring {
    BrowserAuthoringPhase phase = BrowserAuthoringPhase::disabled;
    uint64_t world = 0, generation = 0, next_capture = 1, last_progress = 0;
    server::WorkspaceContext context;
    int64_t stream = 0, next_sequence = 1;
    std::string secret, outgoing, diagnostic;
    std::optional<BrowserArrayEdit> array_edit;
    std::optional<BrowserRecordEdit> record_edit;
    std::optional<BrowserStringEdit> string_edit;
    std::optional<BrowserIntegerEdit> integer_edit; // One unsent gesture, dropped on stale UI or disconnect.
    std::optional<BrowserSpatialEdit> spatial_edit;
    std::optional<BrowserVariableEdit> variable_edit;
    std::optional<BrowserPlacementEdit> placement_edit;
    std::optional<BrowserTileEdit> tile_edit;
    std::optional<BrowserMemberEdit> member_edit;
    std::optional<server::WorkspaceCaptureQuery> capture;
    std::optional<server::WorkspaceCaptureReply> captured;
    std::optional<server::WorkspaceIntent> pending;
    server::WorkspaceRequest pending_key;
    std::optional<server::WorkspaceOutcomeReply> outcome;
    std::optional<server::WorkspaceOutcomeAcknowledgment> acknowledgment;
    std::vector<server::ObjectHistorySelection> history; // <=128 metadata-only edit references.
    uint64_t next_lifecycle = 1;
    std::optional<server::WorkspaceLifecycleRequest> queued_lifecycle;
    std::optional<server::WorkspaceLifecycleRequest> pending_lifecycle;
    std::optional<server::WorkspaceLifecycleReply> lifecycle_reply;
};

// Borrowed session-level UI text; valid until the authoring state changes.
std::string_view browser_authoring_notice(const BrowserAuthoring& state) noexcept;

struct BrowserTextSelection {
    ObjectHandle owner{};
    std::string field;
    uint32_t translation = UINT32_MAX;
    uint64_t publication = 0;
    bool operator==(const BrowserTextSelection&) const = default;
};
// UI publication identity is local; never transmitted as authority. Payloads
// remain owned by BrowserAuthoring. A changed selection invalidates this lease.
struct BrowserTextEditor {
    std::optional<BrowserTextSelection> selection;
    uint64_t request = 0;
    bool editable = false;
};
bool advance_browser_text_editor(BrowserAuthoring& state, std::optional<BrowserTextSelection> selection,
    BrowserTextEditor& editor, uint64_t now, std::string& error);
bool submit_browser_text_editor(BrowserAuthoring& state, BrowserTextEditor& editor,
    const BrowserTextSelection& selection, std::string_view expected, std::string_view desired,
    uint64_t now, std::string& error);

// Session lifecycle is genuinely singular. No stream/database is opened until
// begin is called. Reconnect resumes/query-reconciles, never blindly resubmits.
bool begin_browser_authoring(BrowserAuthoring& state, uint64_t world, uint64_t generation, uint64_t now, std::string& error);
void suspend_browser_authoring(BrowserAuthoring& state) noexcept;
bool browser_authoring_waiting(const BrowserAuthoring& state) noexcept;
// Only unsent edits and writes awaiting an outcome block play preview.
// Capture queries and replies can outlive the gesture or be read-only.
bool browser_edits_pending(const BrowserAuthoring& state) noexcept;
// Workbench record gestures belong to the selected external object's root
// details publication. This checks selection identity, never server permission.
bool current_browser_record_edits(const BrowserRecordEdit& edit, ObjectHandle owner, uint64_t publication);
// Current is checked against the visible snapshot on every advance.
bool advance_browser_record_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error);
bool advance_browser_array_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error);
bool advance_browser_integer_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error);
bool advance_browser_string_edit(BrowserAuthoring& state, bool current, uint64_t now, std::string& error);
bool advance_browser_placement_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error);
bool advance_browser_tile_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error);
bool advance_browser_member_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error);
bool advance_browser_variable_edits(BrowserAuthoring& state, bool current, uint64_t now, std::string& error);
bool advance_browser_spatial_edit(BrowserAuthoring& state, bool current, uint64_t now, std::string& error);

// Queries/edits are already batch-shaped. The session supplies correlation and
// durable identity; callers supply only selections or desired batch/compensation.
// <=64 KiB, one pending operation; failure leaves the previous state intact.
bool request_browser_capture(BrowserAuthoring& state, server::WorkspaceCaptureQuery query, uint64_t now, std::string& error);
bool submit_browser_intent(BrowserAuthoring& state, server::WorkspaceIntent intent, uint64_t now, std::string& error);
bool submit_browser_history(BrowserAuthoring& state, bool redo, uint64_t now, std::string& error);
bool queue_browser_lifecycle(BrowserAuthoring& state, server::WorkspaceLifecycleRequest request,
    uint64_t world, uint64_t generation, uint64_t content_revision, uint64_t now, std::string& error);
bool advance_browser_lifecycle(BrowserAuthoring& state, uint64_t content_revision, uint64_t now, std::string& error);

// Inputs must first pass their protocol decoder. Each message publishes before
// the next (network order); malformed correlation stops authoring and retains
// any ambiguous intent. Confirmed outcomes are retained for the UI; only then
// is their acknowledgment queued. Failure never means an edit was rolled back.
bool accept_browser_authoring(BrowserAuthoring& state, std::span<const server::WorkspaceServerMessage> input, uint64_t now, std::string& error);
bool accept_browser_captures(BrowserAuthoring& state, std::span<const server::WorkspaceCaptureReply> input, uint64_t now, std::string& error);

} // namespace nw::toolset
