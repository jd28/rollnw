#pragma once

#include "../objects/AreaMembership.hpp"
#include "admission.hpp"
#include "object_history.hpp"
#include "workspace_checkpoints.hpp"
#include "workspace_files.hpp"

#include <nlohmann/json.hpp>

namespace nw::server {
// Cold, already-durable membership replay; no live grants/history/clients.
// <=128 rows in one direction, <=4 MiB record. Prepares native memberships,
// optional tile fields and source/UUID replacements before publication. Removed
// subtrees are destroyed; restored subtrees transfer to Area ownership, or are
// destroyed if preparation fails. Mixed directions reject before mutation.
// Publication failure requires discarding the fenced host, never retrying it.
bool replay_workspace_memberships(uint64_t world, const PropsetBindings&, const TextBindings&,
    const TileBindings&, PropsetVersions&, ObjectFieldVersions&,
    std::span<WorkspaceDocumentIdentities>, const WorkspaceObjectOperations&,
    std::span<const std::string> paths, WorkspaceCheckpointSources&, std::string& error);

struct WorkspaceRetainedSubtree {
    ObjectHandle root{};
    uint32_t objects = 0;
    size_t bytes = 0; // Admission-measured native/archive charge, not an estimate here.
    bool attached = false;
    bool operator==(const WorkspaceRetainedSubtree&) const = default;
};
struct WorkspaceSubtreeChargeSource {
    ObjectHandle root{};
    size_t archive_bytes = 0;
    bool attached = false; // Planned state after commit, not an assertion of current membership.
};
// Cold owner-thread measurement of <=128 disjoint roots. Atomic sorted charges
// and complete unique descendants, <=100000 objects / <=512 MiB root storage.
// Counts fixed native/VM layouts, owned buffers and supplied archive capacities;
// excludes shared service pools and allocator overhead. No ownership or mutation.
bool measure_workspace_subtrees(ObjectManager&, uint64_t world, std::span<const WorkspaceSubtreeChargeSource>,
    std::vector<WorkspaceRetainedSubtree>& roots, std::vector<ObjectHandle>& descendants, std::string& error);

struct WorkspaceSubtreeReference {
    ObjectHistoryReference history;
    ObjectHandle root{};
    auto operator<=>(const WorkspaceSubtreeReference&) const = default;
};
struct WorkspaceMembershipRetentionPlan {
    std::vector<WorkspaceRetainedSubtree> roots;       // Sorted full handles.
    std::vector<WorkspaceSubtreeReference> references; // Sorted (history,root).
    std::vector<ObjectHandle> release;                 // Last dependency retired, detached only.
    size_t bytes = 0, objects = 0;                     // Root charges plus owned vector capacities.
};
// Pure history-retention planning. Existing roots/references are sorted unique;
// <=100000 native objects and reference rows. Changes/additions/retired history
// entries each <=128. Updates supply exact post-publication attachment and
// admission-measured charges. Every changed root needs a surviving dependency.
// Retired references absent from this table are inert (ordinary field history).
// Combined charged roots and other history storage must fit the 512 MiB history
// budget. Does not own/destroy objects; coordinator publishes only after durable
// acceptance, then destroys release roots exactly once. Atomic owned output.
bool plan_workspace_membership_retention(std::span<const WorkspaceRetainedSubtree>,
    std::span<const WorkspaceSubtreeReference>, std::span<const WorkspaceRetainedSubtree> changes,
    std::span<const WorkspaceSubtreeReference> additions, std::span<const ObjectHistoryReference> retired,
    size_t other_history_bytes, WorkspaceMembershipRetentionPlan&, std::string& error);

class PreparedWorkspaceMembershipRetention;
// Host-owned native retention. ObjectManager outlives this table; close explicitly
// releases detached roots. Fenced failure requires whole-world teardown.
class WorkspaceMembershipRetention {
public:
    WorkspaceMembershipRetention() = default;
    WorkspaceMembershipRetention(const WorkspaceMembershipRetention&) = delete;
    WorkspaceMembershipRetention& operator=(const WorkspaceMembershipRetention&) = delete;
    std::span<const WorkspaceRetainedSubtree> roots() const noexcept { return data_.roots; }
    std::span<const WorkspaceSubtreeReference> references() const noexcept { return data_.references; }
    size_t bytes() const noexcept { return data_.bytes; }

private:
    friend bool prepare_workspace_membership_retentions(ObjectManager&, const WorkspaceMembershipRetention&,
        std::span<const WorkspaceRetainedSubtree>, std::span<const WorkspaceSubtreeReference>,
        std::span<const ObjectHistoryReference>, size_t, PreparedWorkspaceMembershipRetention&, std::string&);
    friend bool publish_workspace_membership_retentions(WorkspaceMembershipRetention&, PreparedWorkspaceMembershipRetention&&, std::string&);
    friend bool release_workspace_membership_retentions(ObjectManager&, WorkspaceMembershipRetention&, std::string&);
    ObjectManager* objects_ = nullptr;
    uint64_t serial_ = 0;
    WorkspaceMembershipRetentionPlan data_;
};

class PreparedWorkspaceMembershipRetention {
public:
    PreparedWorkspaceMembershipRetention() = default;
    PreparedWorkspaceMembershipRetention(const PreparedWorkspaceMembershipRetention&) = delete;
    PreparedWorkspaceMembershipRetention& operator=(const PreparedWorkspaceMembershipRetention&) = delete;
    PreparedWorkspaceMembershipRetention(PreparedWorkspaceMembershipRetention&&) noexcept;
    PreparedWorkspaceMembershipRetention& operator=(PreparedWorkspaceMembershipRetention&&) noexcept;
    bool ready() const noexcept { return owner_ != nullptr; }

private:
    friend bool prepare_workspace_membership_retentions(ObjectManager&, const WorkspaceMembershipRetention&,
        std::span<const WorkspaceRetainedSubtree>, std::span<const WorkspaceSubtreeReference>,
        std::span<const ObjectHistoryReference>, size_t, PreparedWorkspaceMembershipRetention&, std::string&);
    friend bool publish_workspace_membership_retentions(WorkspaceMembershipRetention&, PreparedWorkspaceMembershipRetention&&, std::string&);
    const WorkspaceMembershipRetention* owner_ = nullptr;
    ObjectManager* objects_ = nullptr;
    uint64_t serial_ = 0;
    WorkspaceMembershipRetentionPlan next_;
};

// Same bounded planner inputs; stages metadata only. Call after native membership
// preparation and publish after durable acceptance/native membership publication.
// Changes describe post-publication attachment; callers keep all roots live and
// prevent competing edits across the exclusive prepare/publish interval.
bool prepare_workspace_membership_retentions(ObjectManager&, const WorkspaceMembershipRetention&,
    std::span<const WorkspaceRetainedSubtree> changes, std::span<const WorkspaceSubtreeReference> additions,
    std::span<const ObjectHistoryReference> retired, size_t other_history_bytes,
    PreparedWorkspaceMembershipRetention&, std::string& error);
// Stale tokens reject before mutation. Destruction failure after exchange requires
// host fencing; do not retry. Attached roots are never destroyed by this owner.
bool publish_workspace_membership_retentions(WorkspaceMembershipRetention&, PreparedWorkspaceMembershipRetention&&, std::string& error);
bool release_workspace_membership_retentions(ObjectManager&, WorkspaceMembershipRetention&, std::string& error);

// Owner-thread staging, not a durable receipt or a live permission grant.
// Archives own latest accepted values; native batches borrow pinned roots until
// the exclusive prepare/accept/publish interval ends. Discard never detaches.
// The coordinator must journal complete coupled effects before publishing ANY
// native batch; ordinary tile admission must not use these as door exclusions.
struct PreparedWorkspaceAreaRemovals {
    std::vector<WorkspaceAreaMemberArchive> archives;
    std::vector<PreparedAreaMemberships> memberships; // One per Area, handle order.
    std::vector<WorkspaceRetainedSubtree> retained;   // Sorted roots, post-removal state.
    std::vector<ObjectHandle> detached;               // Sorted complete subtrees for grant revocation, <=100000.
};

// <=128 unique captured direct members, <=16 Areas, <=4 MiB archive payload.
// Trusted grants are sorted/unique (area,object) pairs from the current session.
// Expected archives are server capture results, not client-supplied JSON.
// Revalidates exact accepted subtree bytes and native membership; it does not
// derive profile dependencies, admit tile geometry, persist or publish changes.
// Retained charges include archives, fixed layouts and owned native/VM buffers;
// shared service pools and allocator overhead are excluded. <=100000 total
// objects and <=512 MiB root charges; the coordinator must additionally budget
// history entries and retention-table metadata before durable acceptance.
// Failure preserves prior output and all membership values.
bool prepare_workspace_area_removals(ObjectManager&, uint64_t world,
    const WorkspaceCheckpointSources&, std::span<const WorkspaceAreaMemberGrant> grants,
    std::span<const WorkspaceAreaMemberArchive> expected,
    PreparedWorkspaceAreaRemovals& output, std::string& error, AdmissionFailure* failure = nullptr);
// Copies admitted removals into one bounded durable operation. `tiles` is either
// a validated tile-only record or profile metadata with all other tables empty.
// Existing tile owner indices stay unchanged; missing Area roots are appended.
// Requires a ready trusted preparation in the same exclusive owner interval.
// Does not accept/publish anything. Failure preserves inputs and prior output.
bool build_workspace_removal_operations(const PreparedWorkspaceAreaRemovals&,
    const WorkspaceObjectOperations& tiles, WorkspaceObjectOperations& output, std::string& error);
// Bounded JSON parsing plus native ownership/UUID validation for RNOP membership
// archives. Checks root UUID and per-document descendant collisions before any
// native construction. Scalar/profile field deserialization remains separate.
// Output preserves unknown properties and is unchanged on any failure.
bool decode_workspace_membership_archives(const WorkspaceObjectOperations&,
    std::vector<nlohmann::json>& output, std::string& error);
// Reconstructs restoration rows (before_attached=false) as detached native roots.
// Active kernel owner thread only, nonzero world, output aligned with membership
// rows. Reuses native JSON loading/instantiation; verifies topology and UUIDs.
// Success transfers ownership of roots and descendants to caller, which must
// destroy them on cancellation or transfer them to Area/history ownership.
// Keep input archives for source-preserving checkpoints. No grants, destination
// collision checking, Area insertion or durable acceptance occurs here.
// Failure destroys all newly allocated roots and leaves output untouched.
bool reconstruct_workspace_memberships(ObjectManager&, uint64_t world,
    const WorkspaceObjectOperations&, std::span<ObjectHandle> output, std::string& error);
struct WorkspaceMembershipCollectionSource {
    uint32_t owner = 0;
    WorkspaceCollection collection = WorkspaceCollection::root;
    const nlohmann::json* values = nullptr;
};
struct WorkspaceMembershipCollectionUpdate {
    uint32_t owner = 0;
    WorkspaceCollection collection = WorkspaceCollection::root;
    nlohmann::json values;
    detail::WorkspaceJsonMetrics before, after;
};
// Exact affected collections, sorted by (owner,collection), borrowed from the
// checkpoint cache. <=128 collections; source/replacement columns each <=64 MiB
// and <=1,048,576 JSON events, measured at Area child depth 1. Removes compare
// complete archived subtrees at original indices; inserts use final indices.
// Only affected collections are copied. Unknown fields/order are preserved.
// No native/cache mutation; atomic owned output. Caller must stage new graph/UUID
// indexes and enforce complete-document budgets before publishing these values.
bool prepare_workspace_membership_collections(const WorkspaceObjectOperations&,
    std::span<const WorkspaceMembershipCollectionSource>,
    std::vector<WorkspaceMembershipCollectionUpdate>& output, std::string& error);

// Prepares restoration insertion from caller-owned detached roots aligned with
// membership rows, freshly reconstructed or retained without authored edits since
// removal. Resolves trusted document roots, checks current destination
// ownership/UUID collisions and exact archived topology/UUIDs, then reserves
// insertion capacity. Output aligns with input.owners; unused owners have empty
// tokens. No root ownership transfer, attachment, grants or durable acceptance.
// Caller retains roots and pins all graphs across exclusive prepare/publish.
// Optional identity output aligns with owners and receives complete UUID-sorted
// candidate descendants from the same traversal; empty skips this output.
// Selected-profile insertion policy sees prepared candidate tiles before either
// family publishes. Policy rejection/conflict is classified separately from
// unavailable/internal failure. Cold replay fails closed without dropping records.
// Any failure preserves previous outputs and native membership values.
bool prepare_workspace_area_restorations(ObjectManager&, uint64_t world,
    std::span<const WorkspaceDocumentIdentities>, const WorkspaceObjectOperations&,
    std::span<const ObjectHandle> roots, std::vector<PreparedAreaMemberships>& output,
    std::string& error, std::span<std::vector<WorkspaceObjectIdentity>> bindings = {},
    std::span<const AreaTileFieldRow> tiles = {}, AdmissionFailure* failure = nullptr);
} // namespace nw::server
