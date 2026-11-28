#pragma once

#include "workspace_graphs.hpp"

#include <stduuid/uuid.h>

namespace nw {
struct ObjectBase;
}

namespace nw::server {

constexpr size_t workspace_identity_requests_limit = 128;

struct WorkspaceIdentitySource {
    WorkspaceGraphRoot root;
    std::string_view path;  // Trusted project-relative path, not browser hierarchy.
    std::string_view bytes; // Exact clean native JSON source, borrowed only during prepare.
};

struct WorkspaceObjectIdentity {
    uuids::uuid uuid;
    ObjectHandle object;
    bool operator==(const WorkspaceObjectIdentity&) const = default;
};

struct WorkspaceObjectTarget {
    std::string path;
    uuids::uuid uuid;                      // Nil selects the document root.
    ObjectType type = ObjectType::invalid; // Expected type, not part of identity.
    bool operator==(const WorkspaceObjectTarget&) const = default;
};

class PreparedWorkspaceIdentities;
struct WorkspaceSnapshotIdentitySource;

// Retain beside the pinned native owner. Identity only: no permission or pin is
// granted. Rebuild after graph/lifetime changes; no positional repair is allowed.
class WorkspaceDocumentIdentities {
public:
    WorkspaceDocumentIdentities() = default;
    WorkspaceDocumentIdentities(const WorkspaceDocumentIdentities&) = delete;
    WorkspaceDocumentIdentities& operator=(const WorkspaceDocumentIdentities&) = delete;
    WorkspaceDocumentIdentities(WorkspaceDocumentIdentities&& other) noexcept;
    WorkspaceDocumentIdentities& operator=(WorkspaceDocumentIdentities&& other) noexcept;

    uint64_t world() const noexcept { return world_; }
    uint64_t service_generation() const noexcept { return service_generation_; }
    std::string_view path() const noexcept { return path_; }
    ObjectHandle root() const noexcept { return root_; }
    std::span<const WorkspaceObjectIdentity> objects() const noexcept { return objects_; }
    std::span<const uint32_t> live_order() const noexcept { return live_order_; }

private:
    friend class PreparedWorkspaceIdentities;
    friend bool prepare_workspace_snapshot_identities(ObjectManager&, uint64_t,
        std::span<const WorkspaceSnapshotIdentitySource>, std::span<WorkspaceDocumentIdentities>, std::string&);
    friend bool prepare_workspace_identities(ObjectManager&, uint64_t, std::span<const WorkspaceIdentitySource>, PreparedWorkspaceIdentities&, std::string&);
    uint64_t world_ = 0, service_generation_ = 0;
    std::string path_;
    ObjectHandle root_;
    std::vector<WorkspaceObjectIdentity> objects_; // UUID-sorted descendants.
    std::vector<uint32_t> live_order_;             // Indices sorted by full packed handle.
};

// Owns all source-independent staging. Native destination borrows last only for
// the exclusive owner-thread prepare/durable-accept/publish interval. No edits,
// lifetime/service changes, GC or event-loop work may intervene. Moves/discard
// never dereference borrows; failed preparation preserves a prior ready token.
class PreparedWorkspaceIdentities {
public:
    PreparedWorkspaceIdentities() = default;
    PreparedWorkspaceIdentities(const PreparedWorkspaceIdentities&) = delete;
    PreparedWorkspaceIdentities& operator=(const PreparedWorkspaceIdentities&) = delete;
    PreparedWorkspaceIdentities(PreparedWorkspaceIdentities&& other) noexcept;
    PreparedWorkspaceIdentities& operator=(PreparedWorkspaceIdentities&& other) noexcept;

    bool ready() const noexcept { return objects_ != nullptr; }
    std::span<const WorkspaceChange> changes() const noexcept { return changes_; }
    std::span<const WorkspaceDocumentIdentities> identities() const noexcept { return identities_; }

private:
    friend bool prepare_workspace_identities(ObjectManager&, uint64_t, std::span<const WorkspaceIdentitySource>, PreparedWorkspaceIdentities&, std::string&);
    friend bool bind_existing_workspace_identities(ObjectManager&, uint64_t, std::span<const WorkspaceIdentitySource>, std::span<WorkspaceDocumentIdentities>, std::string&);
    friend bool publish_workspace_identities(ObjectManager&, uint64_t, PreparedWorkspaceIdentities&&, std::span<WorkspaceDocumentIdentities>) noexcept;
    static bool prepare(ObjectManager&, uint64_t, std::span<const WorkspaceIdentitySource>, bool initialize,
        PreparedWorkspaceIdentities&, std::string&);
    struct NativeUuid {
        ObjectBase* destination = nullptr;
        ObjectHandle object;
        uuids::uuid expected, desired;
    };
    ObjectManager* objects_ = nullptr;
    uint64_t world_ = 0, service_generation_ = 0;
    std::vector<NativeUuid> native_;
    std::vector<WorkspaceChange> changes_;
    std::vector<WorkspaceDocumentIdentities> identities_;
};

// <=16 Area/instance sources, <=16 MiB/source and <=64 MiB aggregate before and
// after encoding; <=100000 total nodes/depth64. Atomic output; no filesystem or
// native mutation. All input strings can be released after success. Only missing
// or nil descendant UUIDs initialize; supplied nonnil spellings are preserved.
bool prepare_workspace_identities(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceIdentitySource> input, PreparedWorkspaceIdentities& output, std::string& error);

struct WorkspaceSnapshotIdentitySource {
    std::string_view path;
    const WorkspaceSnapshotGraph* candidate = nullptr;
};
// Prepares replacement tables from unmodified prepare_workspace_snapshot_graphs
// outputs. <=16 Area documents/100000 nodes; paths and live UUID/handle bindings
// are rechecked. No new UUIDs, native stores or source serialization. Output owns
// all strings/indexes, but its native objects must remain pinned until publication.
// Keep tables private until the complete structural transaction publishes: these
// describe candidate membership, not current Area membership or access grants.
// Failure preserves all previous output tables.
bool prepare_workspace_snapshot_identities(ObjectManager&, uint64_t world,
    std::span<const WorkspaceSnapshotIdentitySource>, std::span<WorkspaceDocumentIdentities>, std::string& error);

// Cold recovery binding over the same bounded source/graph validation. Every
// descendant must already have a nonnil UUID matching its exact source. Never
// generates UUIDs, changes native values or stages source replacements. Aligned
// output tables publish atomically and retain no source-string borrows.
bool bind_existing_workspace_identities(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceIdentitySource> input, std::span<WorkspaceDocumentIdentities> output, std::string& error);

// Caller durably accepts changes() first, unless empty. Checks receiver, epoch,
// every full handle/expected descendant UUID and output capacity before stores.
// Then only UUID assignments and noexcept moves remain. Failure after durable
// acceptance requires host fencing/recovery, never regeneration or rejection.
bool publish_workspace_identities(ObjectManager& objects, uint64_t world,
    PreparedWorkspaceIdentities&& prepared, std::span<WorkspaceDocumentIdentities> output) noexcept;

// <=64 retained documents/100000 total nodes and <=128 requests. Tables are
// trusted unmodified outputs from publication. Current epoch/live handles/UUIDs
// are rechecked; unknown/stale/type-mismatched targets reject the complete batch.
// Aligned outputs remain unchanged on failure. Empty request batches are valid.
bool identify_workspace_objects(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceDocumentIdentities> identities, std::span<const ObjectHandle> input,
    std::span<WorkspaceObjectTarget> output, std::string& error);
bool resolve_workspace_objects(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceDocumentIdentities> identities, std::span<const WorkspaceObjectTarget> input,
    std::span<ObjectHandle> output, std::string& error);

} // namespace nw::server
