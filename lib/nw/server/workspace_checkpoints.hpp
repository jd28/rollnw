#pragma once

#include "workspace_operations.hpp"

#include <memory>

namespace nw::server {

struct WorkspaceAreaMemberArchive {
    ObjectHandle object{}, area{};
    WorkspaceObjectTarget target; // Path selects the containing Area document.
    WorkspaceCollection collection = WorkspaceCollection::root;
    uint32_t index = 0;
    std::string bytes;                // Owned native instance subtree, including unknown fields.
    uint64_t membership_revision = 0; // Live capture guard; never persisted in RNOP.
    bool operator==(const WorkspaceAreaMemberArchive&) const = default;
};

struct WorkspaceMembershipCheckpointBindings {
    std::span<const WorkspaceObjectIdentity> objects; // Sorted candidate UUID bindings.
};

struct WorkspaceBlueprintArchive {
    ObjectHandle object{};
    std::string path, bytes;
    bool operator==(const WorkspaceBlueprintArchive&) const = default;
};

class PreparedWorkspaceCheckpointUpdates;
class PreparedWorkspaceCheckpointBatch;

// Private cold checkpoint staging. The DOM owns source values; graph rows and
// sorted indices address authored objects. Field updates preserve DOM borrows;
// structural publication replaces collections and their complete indexes together.
class WorkspaceCheckpointSources {
public:
    WorkspaceCheckpointSources();
    ~WorkspaceCheckpointSources();
    WorkspaceCheckpointSources(const WorkspaceCheckpointSources&) = delete;
    WorkspaceCheckpointSources& operator=(const WorkspaceCheckpointSources&) = delete;
    WorkspaceCheckpointSources(WorkspaceCheckpointSources&&) noexcept;
    WorkspaceCheckpointSources& operator=(WorkspaceCheckpointSources&&) noexcept;

    bool ready() const noexcept { return ready_; }
    size_t size() const noexcept { return documents_.size(); }

private:
    friend bool capture_workspace_blueprint_sources(ObjectManager&, uint64_t,
        const WorkspaceCheckpointSources&, std::span<const ObjectHandle>,
        std::vector<WorkspaceBlueprintArchive>&, std::string&);
    friend bool capture_workspace_area_members(ObjectManager&, uint64_t,
        const WorkspaceCheckpointSources&, std::span<const ObjectHandle>,
        std::vector<WorkspaceAreaMemberArchive>&, std::string&);
    friend bool capture_workspace_container_item_archives(ObjectManager&, uint64_t,
        const WorkspaceCheckpointSources&, std::span<const ObjectHandle>,
        std::vector<std::string>&, std::string&);
    friend class PreparedWorkspaceCheckpointUpdates;
    friend class PreparedWorkspaceCheckpointBatch;
    friend bool adopt_workspace_checkpoint_sources(WorkspaceCheckpointSources&, WorkspaceCheckpointSources&&, std::string&);
    friend bool discard_workspace_checkpoint_sources(WorkspaceCheckpointSources&, std::span<const std::string_view>, std::string&);
    friend bool prepare_workspace_checkpoint_batch(std::span<const WorkspaceDirtyDocument>, WorkspaceCheckpointSources&,
        std::vector<WorkspaceChange>&, PreparedWorkspaceCheckpointBatch&, std::string&);
    friend bool publish_workspace_checkpoint_batch(WorkspaceCheckpointSources&, PreparedWorkspaceCheckpointBatch&&) noexcept;
    friend bool publish_workspace_checkpoint_updates(WorkspaceCheckpointSources&, PreparedWorkspaceCheckpointUpdates&&) noexcept;
    friend bool prepare_workspace_checkpoint_sources(ObjectManager&, uint64_t,
        std::span<const WorkspaceIdentitySource>, std::span<const WorkspaceDocumentIdentities>, WorkspaceCheckpointSources&, std::string&);
    friend bool overlay_workspace_operations(smalls::Runtime&, kernel::Strings&,
        std::span<const WorkspaceDocumentIdentities>, const WorkspaceObjectOperations&, WorkspaceCheckpointSources&, std::string&);
    friend bool encode_workspace_checkpoint_sources(std::span<const WorkspaceDirtyDocument>,
        const WorkspaceCheckpointSources&, std::vector<WorkspaceChange>&, std::string&);
    struct Document {
        std::string path, digest;
        std::unique_ptr<nlohmann::json> source;
        WorkspaceGraph graph;
        std::vector<nlohmann::json*> nodes;
        std::vector<uint32_t> depths;
        std::vector<uint32_t> live_order;
        size_t raw_bytes = 0, encoded_bytes = 0, events = 0;
        uint64_t edited = 0;
        bool touched = false;
    };
    uint64_t world_ = 0, service_generation_ = 0, runtime_generation_ = 0, generation_ = 1;
    uint64_t baseline_generation_ = 1;
    size_t events_ = 0;
    bool ready_ = false;
    std::vector<Document> documents_;
};

// Owner-thread cold capture of <=4 distinct resident standalone blueprint roots.
// Returns current accepted source JSON, including uncheckpointed overlays and
// unknown fields; references remain references. <=4 MiB aggregate encoded bytes.
// Handles/source owner remain pinned during the call. Stale epochs/handles,
// unknown roots, Area/Module/member targets and oversized batches reject with
// output unchanged. No IO, native mutation, checkpoint publication or authority.
bool capture_workspace_blueprint_sources(ObjectManager&, uint64_t,
    const WorkspaceCheckpointSources&, std::span<const ObjectHandle>,
    std::vector<WorkspaceBlueprintArchive>&, std::string&);

// Cold adoption of already prepared, clean documents. All sources remain pinned
// and structurally unchanged through the call. Same world/service/runtime,
// <=16 documents, <=100,000 disjoint native nodes, <=64 MiB conservative source
// reservations and <=1,048,576 JSON events. DOMs move without reparsing; only the
// small document table may reallocate. Failure preserves both owners. Success
// consumes prepared and invalidates prepared field updates on either owner.
bool adopt_workspace_checkpoint_sources(WorkspaceCheckpointSources& sources,
    WorkspaceCheckpointSources&& prepared, std::string& error);

// <=16 distinct exact paths, all clean. Validates the complete batch before
// erasing; dirty/unknown/duplicate paths reject without changes. Empty is a no-op.
bool discard_workspace_checkpoint_sources(WorkspaceCheckpointSources& sources,
    std::span<const std::string_view> paths, std::string& error);

// Owns frozen baseline metadata, never native/DOM borrows. Later field updates
// and unrelated source adoption/removal may continue before a successful drain;
// moves, reset and another baseline publication invalidate this token.
class PreparedWorkspaceCheckpointBatch {
public:
    PreparedWorkspaceCheckpointBatch() = default;
    PreparedWorkspaceCheckpointBatch(const PreparedWorkspaceCheckpointBatch&) = delete;
    PreparedWorkspaceCheckpointBatch& operator=(const PreparedWorkspaceCheckpointBatch&) = delete;
    PreparedWorkspaceCheckpointBatch(PreparedWorkspaceCheckpointBatch&& other) noexcept;
    PreparedWorkspaceCheckpointBatch& operator=(PreparedWorkspaceCheckpointBatch&& other) noexcept;
    bool ready() const noexcept { return owner_ != nullptr; }

private:
    friend bool prepare_workspace_checkpoint_batch(std::span<const WorkspaceDirtyDocument>, WorkspaceCheckpointSources&,
        std::vector<WorkspaceChange>&, PreparedWorkspaceCheckpointBatch&, std::string&);
    friend bool publish_workspace_checkpoint_batch(WorkspaceCheckpointSources&, PreparedWorkspaceCheckpointBatch&&) noexcept;
    struct Document {
        std::string path, before, after;
        ObjectHandle root{};
        uint64_t edited = 0;
        size_t bytes = 0;
    };
    const WorkspaceCheckpointSources* owner_ = nullptr;
    uint64_t baseline_generation_ = 0, service_generation_ = 0, runtime_generation_ = 0;
    std::vector<Document> documents_;
};

// Encodes the exact touched set once and prepares post-drain baseline metadata.
// Same limits as encode_workspace_checkpoint_sources. Success raises each frozen
// document's conservative raw reservation floor to include the frozen image, so
// later shrinking edits cannot spend space needed by that pending baseline.
// Discard leaves that conservative floor until a successful checkpoint/removal.
// Failure preserves source accounting, previous token and output. Empty is inert.
bool prepare_workspace_checkpoint_batch(std::span<const WorkspaceDirtyDocument> dirty,
    WorkspaceCheckpointSources& sources, std::vector<WorkspaceChange>& output,
    PreparedWorkspaceCheckpointBatch& prepared, std::string& error);

// Only after the corresponding durable file drain succeeds. Validates all rows
// before allocation-free baseline swaps. Preserves later DOM edits and their
// touched state; a matching frozen cut becomes clean. Failure requires fencing
// after durable acceptance and never permits reporting the edit as rejected.
bool publish_workspace_checkpoint_batch(WorkspaceCheckpointSources& sources,
    PreparedWorkspaceCheckpointBatch&& prepared) noexcept;

// Owned selected-field replacements for one atomic RNOP batch. Preparation reads
// the exact native before-values; publication writes only private source DOMs.
// Keep the source owner, native fields, configuration/profile, services and graph
// fixed through prepare/publish/discard, except the matching prepared native
// publication and durable SQLite acceptance. No scripts/GC or other writers.
// Source moves, reinitialization, overlays and publications invalidate tokens.
class PreparedWorkspaceCheckpointUpdates {
public:
    PreparedWorkspaceCheckpointUpdates();
    ~PreparedWorkspaceCheckpointUpdates();
    PreparedWorkspaceCheckpointUpdates(const PreparedWorkspaceCheckpointUpdates&) = delete;
    PreparedWorkspaceCheckpointUpdates& operator=(const PreparedWorkspaceCheckpointUpdates&) = delete;
    PreparedWorkspaceCheckpointUpdates(PreparedWorkspaceCheckpointUpdates&&) noexcept;
    PreparedWorkspaceCheckpointUpdates& operator=(PreparedWorkspaceCheckpointUpdates&&) noexcept;

    bool ready() const noexcept;
    std::span<const WorkspaceOperationDocument> documents() const noexcept;

private:
    friend bool prepare_workspace_checkpoint_updates(smalls::Runtime&, kernel::Strings&,
        std::span<const WorkspaceDocumentIdentities>, const WorkspaceObjectOperations&, WorkspaceCheckpointSources&,
        PreparedWorkspaceCheckpointUpdates&, std::string&);
    friend bool publish_workspace_checkpoint_updates(WorkspaceCheckpointSources&, PreparedWorkspaceCheckpointUpdates&&) noexcept;
    friend bool overlay_workspace_operations(smalls::Runtime&, kernel::Strings&,
        std::span<const WorkspaceDocumentIdentities>, const WorkspaceObjectOperations&, WorkspaceCheckpointSources&, std::string&);
    friend bool prepare_workspace_membership_checkpoints(smalls::Runtime&, kernel::Strings&,
        std::span<WorkspaceDocumentIdentities>, const WorkspaceObjectOperations&,
        std::span<const WorkspaceMembershipCheckpointBindings>, WorkspaceCheckpointSources&,
        PreparedWorkspaceCheckpointUpdates&, std::string&);
    static bool prepare(smalls::Runtime&, kernel::Strings&, std::span<const WorkspaceDocumentIdentities>,
        const WorkspaceObjectOperations&, WorkspaceCheckpointSources&, bool, PreparedWorkspaceCheckpointUpdates&, std::string&,
        std::span<WorkspaceDocumentIdentities> = {}, std::span<const WorkspaceMembershipCheckpointBindings> = {});
    struct State;
    std::unique_ptr<State> state_;
};

// <=16 owners/128 primitive groups/16384 elements/128 text selectors, or a
// tile-only batch of <=2048 scalar members across <=16 grids, as RNOP.
// Clones whole selected array/LocString fields, not complete documents. Exact
// resulting encoding <=16 MiB/document, <=64 MiB aggregate; source JSON event/
// depth limits still apply. Reservations include the original raw baseline size.
// No native/source/file writes; failure preserves output and source staging.
bool prepare_workspace_checkpoint_updates(smalls::Runtime& runtime, kernel::Strings& strings,
    std::span<const WorkspaceDocumentIdentities> identities, const WorkspaceObjectOperations& input,
    WorkspaceCheckpointSources& sources, PreparedWorkspaceCheckpointUpdates& output, std::string& error);

// Structural checkpoint transaction, including optional coupled tile fields.
// Bindings align with operation owners and include all candidate descendants.
// Current identity table storage, sources, bindings' objects and staged native
// membership remain pinned through the exclusive prepare/accept/publish interval.
// Stages only affected collection values, candidate graphs/indexes and replacement
// identity tables; enforces complete source budgets. No native/source writes.
// publish_workspace_checkpoint_updates swaps collections, indexes and these exact
// identity destinations together. Caller must publish matching native memberships
// and tiles in the same exclusive durable transaction; this is not admission.
bool prepare_workspace_membership_checkpoints(smalls::Runtime&, kernel::Strings&,
    std::span<WorkspaceDocumentIdentities>, const WorkspaceObjectOperations&,
    std::span<const WorkspaceMembershipCheckpointBindings>, WorkspaceCheckpointSources&,
    PreparedWorkspaceCheckpointUpdates&, std::string&);

// Checks all guards before any store, then swaps prepared values/inserts prepared
// map nodes without allocation. Wrong/stale/consumed tokens return false without
// source writes. A post-durable failure requires host fencing/recovery; never
// report an accepted operation as rejected. Discarding an unused token is inert.
bool publish_workspace_checkpoint_updates(WorkspaceCheckpointSources& sources,
    PreparedWorkspaceCheckpointUpdates&& prepared) noexcept;

// <=16 exact CAF sources, <=16 MiB/source and <=64 MiB aggregate, existing JSON
// depth/event and graph bounds. The aggregate 1,048,576 JSON event budget also
// bounds subsequent inserted keys/rows/default gaps before allocation. No native
// or file writes. Source UUIDs must match every published native identity,
// including nested authored objects. Inputs may
// be released after success. Failure preserves prior output.
bool prepare_workspace_checkpoint_sources(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceIdentitySource> input, std::span<const WorkspaceDocumentIdentities> identities,
    WorkspaceCheckpointSources& output, std::string& error);

// Trusted post-publication transform for one atomic RNOP field batch. Call after
// publishing that record and before any subsequent writer/script/GC/service or
// graph change. Reads selected current authored values only; absent/null fields
// and short fixed arrays materialize necessary native default gaps. Unselected
// source content and text extensions survive. Failure invalidates private staging
// (discard it); it never changes native objects or files.
bool overlay_workspace_operations(smalls::Runtime& runtime, kernel::Strings& strings,
    std::span<const WorkspaceDocumentIdentities> identities, const WorkspaceObjectOperations& input,
    WorkspaceCheckpointSources& sources, std::string& error);

// Exactly the staged dirty path/digest set. Complete output is bounded by each
// reservation and 16 MiB/document, 64 MiB aggregate. Source formatting may
// normalize. No native reads or file writes; failure preserves output.
bool encode_workspace_checkpoint_sources(std::span<const WorkspaceDirtyDocument> dirty,
    const WorkspaceCheckpointSources& sources, std::vector<WorkspaceChange>& output, std::string& error);

} // namespace nw::server

namespace nw::server {
// Capture <=128 unique direct Area members from current pinned checkpoint DOMs.
// Includes accepted overlays, never a fresh whole-Area serialization. Graphs and
// native ownership must remain unchanged during the call. This grants no access.
// <=4 MiB aggregate archive bytes, measured before encoding. Output is unchanged
// on failure; nested members, roots, references, stale handles/epochs reject.
// Caller must also budget archive metadata and other fields in its final record.
bool capture_workspace_area_members(ObjectManager&, uint64_t world,
    const WorkspaceCheckpointSources&, std::span<const ObjectHandle>,
    std::vector<WorkspaceAreaMemberArchive>&, std::string& error);
bool capture_workspace_container_item_archives(ObjectManager&, uint64_t world,
    const WorkspaceCheckpointSources&, std::span<const ObjectHandle>,
    std::vector<std::string>&, std::string& error);
} // namespace nw::server
