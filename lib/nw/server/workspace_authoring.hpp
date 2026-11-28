#pragma once

#include "../smalls/profile_records.hpp"
#include "catalog_views.hpp"
#include "object_history.hpp"
#include "workspace_intents.hpp"

#include <memory>

namespace nw::server {

class WorkspaceAuthoring;
struct Transport;
struct WorkspacePlacementPreview;
class PreparedWorkspaceInsertions;
struct WorkspaceAreaMemberGrant;

enum class WorkspaceCheckpointStatus : uint8_t { clean,
    waiting,
    deferred,
    checkpointed };
constexpr uint64_t workspace_checkpoint_quiet_ms = 5000;
constexpr uint64_t workspace_checkpoint_age_ms = 60000;
constexpr uint64_t workspace_tile_summary_interval_ms = 250;

struct WorkspaceAuthoringGrant {
    int64_t stream = 0; // Already authenticated and bound by the host.
    uint64_t world = 0, generation = 0;
    std::span<const PropsetRequestedField> primitives;
    std::span<const TextFieldSelection> texts;
    std::span<const ObjectSpatialTarget> spatial;
    std::span<const ObjectHandle> spawns;
    std::span<const ScalarVariableTarget> variables;
    std::span<const InventoryPlacementTarget> placements;
    std::span<const TileFieldTarget> tiles;
    std::span<const WorkspaceAreaMemberGrant> removals;
    WorkspacePlacementPreview* preview = nullptr; // Trusted exact peer preview, borrowed for this acceptance only.
    std::span<const PropsetGrantedField> arrays;  // Explicit whole-field capture grants.
    std::span<const PropsetGrantedField> records;
};

struct WorkspaceAuthoringResult {
    WorkspaceOutcome outcome;
    ObjectHistoryReceipt history;      // Only a newly published request has this receipt.
    std::vector<ObjectHandle> created; // Source-order live hint; empty on receipt replay.
};

struct WorkspacePlacementSourceCut {
    uint32_t document = 0; // Zero for external resource winners.
    ObjectHandle root{};   // Zero until a module document is adopted.
    uint64_t changed_sequence = 0;
    bool operator==(const WorkspacePlacementSourceCut&) const = default;
};
struct WorkspacePlacementSourceCuts {
    uint64_t world = 0, catalog = 0, services = 0, resources = 0, runtime = 0, content_revision = 0;
    uint64_t catalog_lifetime = 0;
    std::vector<WorkspacePlacementSourceCut> sources; // Aligned with frozen source rows.
    bool operator==(const WorkspacePlacementSourceCuts&) const = default;
};

struct WorkspaceLifecycleBindings {
    const std::filesystem::path* project = nullptr;
    CatalogViews* views = nullptr;
    BrowserCatalog* catalog = nullptr;
    Transport* transport = nullptr;
};

bool workspace_authoring_lifecycle_bindings(WorkspaceAuthoring& owner,
    WorkspaceLifecycleBindings& output, std::string& error);
bool evict_workspace_authoring_documents(WorkspaceAuthoring& owner,
    std::span<const uint32_t> documents, std::string& error);

// One kernel/host owner thread. Borrowed store/catalog/views/transport outlive
// this object and explicit close. Destruction does not flush or release native
// holds: the host must close before catalog/kernel teardown, or discard a fenced
// world after reporting failure. No event loop, script/GC or competing writer may
// interleave any public operation. Transport may be closed for orderly shutdown.
class WorkspaceAuthoring {
public:
    WorkspaceAuthoring();
    ~WorkspaceAuthoring();
    WorkspaceAuthoring(const WorkspaceAuthoring&) = delete;
    WorkspaceAuthoring& operator=(const WorkspaceAuthoring&) = delete;
    WorkspaceAuthoring(WorkspaceAuthoring&&) = delete;
    WorkspaceAuthoring& operator=(WorkspaceAuthoring&&) = delete;

    bool ready() const noexcept;
    bool fenced() const noexcept;
    const ObjectHistory* history() const noexcept;

private:
    friend bool prepare_workspace_resource_records(WorkspaceAuthoring&, std::span<const smalls::ProfileResourceSelection>,
        std::span<const Resource>, std::vector<smalls::ProfileRecordCandidate>&, WorkspacePlacementSourceCuts&, std::string&);
    friend bool prepare_workspace_blueprint_previews(WorkspaceAuthoring&, ObjectHandle, std::span<const Resource>,
        PreparedWorkspaceInsertions&, WorkspacePlacementSourceCuts&, ViewObjectRows&, std::string&);
    friend bool validate_workspace_placement_sources(WorkspaceAuthoring&, const WorkspacePlacementSourceCuts&, std::string&);
    friend bool capture_workspace_placement_sources(WorkspaceAuthoring&, const CatalogBlueprintSources&,
        WorkspacePlacementSourceCuts&, std::string&);
    friend bool compose_workspace_placement_archives(WorkspaceAuthoring&, const CatalogBlueprints&,
        const CatalogBlueprintSources&, std::span<nlohmann::json>, WorkspacePlacementSourceCuts&, std::string&);
    friend bool attach_workspace_authoring(Transport&, WorkspaceAuthoring&, std::string&);
    friend bool initialize_workspace_authoring(WorkspaceStore&, const std::filesystem::path&, CatalogViews&,
        BrowserCatalog&, Transport&, WorkspaceAuthoring&, std::string&);
    friend bool capture_workspace_assignments(WorkspaceAuthoring&, const WorkspaceAuthoringGrant&,
        std::span<const PropsetRequestedField>, std::span<const TextFieldSelection>, ObjectAssignmentBatch&, std::string&, std::span<const ObjectSpatialTarget>, std::span<const ObjectHandle>, std::span<const ScalarVariableTarget>, std::span<const InventoryPlacementTarget>, std::span<const TileFieldTarget>, std::span<const TileGridIdentity>, std::span<const PropsetGrantedField>, std::span<const PropsetRequestedField>, std::span<const PropsetGrantedField>);
    friend bool accept_workspace_intents(WorkspaceAuthoring&, std::span<const WorkspaceAuthoringGrant>,
        std::span<const WorkspaceIntent>, std::span<WorkspaceAuthoringResult>, std::string&);
    friend bool capture_workspace_removals(WorkspaceAuthoring&, const WorkspaceAuthoringGrant&,
        std::span<const WorkspaceAreaMemberGrant>, std::vector<WorkspaceMemberComparison>&, std::string&);
    friend bool maintain_workspace_authoring(WorkspaceAuthoring&, std::string&);
    friend bool maintain_workspace_checkpoints(WorkspaceAuthoring&, uint64_t, WorkspaceCheckpointStatus&, std::string&);
    friend bool checkpoint_workspace_authoring(WorkspaceAuthoring&, std::string&);
    friend bool close_workspace_authoring(WorkspaceAuthoring&, std::string&);
    friend bool workspace_authoring_lifecycle_bindings(WorkspaceAuthoring&, WorkspaceLifecycleBindings&, std::string&);
    friend bool evict_workspace_authoring_documents(WorkspaceAuthoring&, std::span<const uint32_t>, std::string&);
    struct State;
    std::unique_ptr<State> state_;
};

// Internal owner-thread comparison for the SAME retained frozen acquisition.
// <=4 roots / <=100000 source rows. Accepted source edits, adoption/replacement
// and epoch/content publication changes invalidate a capture; unrelated compact
// commits do not. Acquisition and initial composition share one owner interval.
// Catalog publication conservatively invalidates even unrelated sources. Never compare
// across reacquisition, even for identical keys. No grants, IO or serialization.
// Atomic output; stale/missing source or owner bindings fail closed.
bool capture_workspace_placement_sources(WorkspaceAuthoring&, const CatalogBlueprintSources&,
    WorkspacePlacementSourceCuts& output, std::string& error);

// Rechecks PRIVATE captured stamps after acquisition storage has been released.
// No source IO, parsing or allocation of native objects. Not a wire capability.
// Any epoch, content publication, adoption or accepted source change rejects.
bool validate_workspace_placement_sources(WorkspaceAuthoring&, const WorkspacePlacementSourceCuts&, std::string& error);

// Trusted owner-thread batch after peer admission: 1..4 source-order resource
// keys, current resident Area. Resolves the exact project path internally, reads
// frozen winners and accepted overlays, then prepares detached previews. Releases
// all temporary templates before publishing token/cuts/visuals atomically. No
// document adoption, permission grant, attachment or durable edit.
bool prepare_workspace_blueprint_previews(WorkspaceAuthoring&, ObjectHandle area, std::span<const Resource>,
    PreparedWorkspaceInsertions&, WorkspacePlacementSourceCuts&, ViewObjectRows&, std::string& error);

// Trusted host preparation after peer admission, not a network capability.
// 1..4 destination selections and resource keys, using Runtime source ranges.
// Resolves winners and accepted overlays, projects typed record candidates and
// releases every temporary graph before publication. Atomic output/cuts; no
// destination write, receipt, durable commit, document adoption or viewport work.
bool prepare_workspace_resource_records(WorkspaceAuthoring&, std::span<const smalls::ProfileResourceSelection>,
    std::span<const Resource>, std::vector<smalls::ProfileRecordCandidate>&,
    WorkspacePlacementSourceCuts&, std::string& error);

// Internal host composition after source-scope admission; not a peer permission
// check. Uses exact winning catalog IDs to include all adopted accepted blueprint
// overlays (including referenced items), without adopting clean documents or
// checkpointing. <=4 resident template roots; output is atomic and obeys existing
// composition budgets. Comparison and archives publish together. No attachment,
// durable edit, source reread or file write.
bool compose_workspace_placement_archives(WorkspaceAuthoring&, const CatalogBlueprints&,
    const CatalogBlueprintSources&, std::span<nlohmann::json>, WorkspacePlacementSourceCuts&, std::string& error);

// Singleton initialization: recovered clean existing store, current immutable
// profile declarations and catalog. Never creates a database merely to browse.
// Retires prior-lifetime personal history, preserving receipts/recovery records.
bool initialize_workspace_authoring(WorkspaceStore& store, const std::filesystem::path& project,
    CatalogViews& views, BrowserCatalog& catalog, Transport& transport, WorkspaceAuthoring& output, std::string& error);

// After peer scope admission only: choose <=128 new typed names across <=16 live
// owners, preserving order. Same-name other types do not collide; suffixes start
// at _2. No reservation or mutation. Matching output size; failure is atomic.
// Names are nonempty UTF-8/no NUL, <=16 KiB each / <=1 MiB aggregate output.
bool resolve_workspace_variable_targets(std::span<const ScalarVariableTarget> input,
    std::span<ScalarVariableTarget> output, std::string& error);

// Uses the same exact host grants and native typed capture as acceptance; no
// implicit write permission follows from a read view or a catalog identifier.
bool capture_workspace_assignments(WorkspaceAuthoring& owner, const WorkspaceAuthoringGrant& grant,
    std::span<const PropsetRequestedField> primitives, std::span<const TextFieldSelection> texts,
    ObjectAssignmentBatch& output, std::string& error, std::span<const ObjectSpatialTarget> spatial = {}, std::span<const ObjectHandle> spawns = {}, std::span<const ScalarVariableTarget> variables = {}, std::span<const InventoryPlacementTarget> placements = {}, std::span<const TileFieldTarget> tiles = {}, std::span<const TileGridIdentity> tile_grids = {}, std::span<const PropsetGrantedField> arrays = {}, std::span<const PropsetRequestedField> dependencies = {}, std::span<const PropsetGrantedField> records = {});

// Exact trusted removal grants, sorted unique (Area,object); input is a sorted
// subset of 1..128 members across <=16 Areas. Captures latest accepted source
// values, including uncheckpointed edits. Adopts sources/bootstraps missing UUIDs
// through the existing durable path; does not delete or consume an edit sequence.
// Direct membership/liveness and grants are checked before source adoption.
// Returns owned comparison rows, never archives; failure preserves output.
bool capture_workspace_removals(WorkspaceAuthoring&, const WorkspaceAuthoringGrant&,
    std::span<const WorkspaceAreaMemberGrant>, std::vector<WorkspaceMemberComparison>&, std::string&);

// <=8 aligned requests, one complete prepare/commit/publish interval per row.
// Canonical identity and retained receipt lookup precede native/schema validity.
// Earlier terminal results survive later failure; remaining outputs are unknown.
// Ordinary compact acceptance does not wait for a resource-revision ACK. A new
// UUID bootstrap or file checkpoint may return unconsumed backpressure instead.
// Downstream unclassified preparation failures remain unconsumed diagnostics;
// typed semantic-rejection versus capacity classification is required before
// exposing peer writes. No error-message parsing determines admission policy.
bool accept_workspace_intents(WorkspaceAuthoring& owner, std::span<const WorkspaceAuthoringGrant> grants,
    std::span<const WorkspaceIntent> input, std::span<WorkspaceAuthoringResult> output, std::string& error);

// Retire history referring to dead native handles and prune only dead counters.
// Closing a view/checkpointing a live object never resets its field versions.
bool maintain_workspace_authoring(WorkspaceAuthoring& owner, std::string& error);

// Synchronous cold checkpoint at the current committed cut, while connected or
// after transport closes. One outstanding ACK barrier defers a new publication.
// Source-preserving native JSON remains the version-control-facing file format.
// Any failure after durable staging/publication fences the owner for recovery.
bool checkpoint_workspace_authoring(WorkspaceAuthoring& owner, std::string& error);
// Singleton host scheduler over the complete dirty-document batch. Monotonic
// milliseconds (zero valid); regression rejects, leaving status unchanged.
// Clean/waiting/deferred do no encoding or disk work. Checkpointed uses the
// synchronous cold path above; callers must not assume a bounded poll latency.
bool maintain_workspace_checkpoints(WorkspaceAuthoring& owner, uint64_t now_ms,
    WorkspaceCheckpointStatus& status, std::string& error);
bool close_workspace_authoring(WorkspaceAuthoring& owner, std::string& error);

} // namespace nw::server
