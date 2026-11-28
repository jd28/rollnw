#pragma once

#include "workspace_memberships.hpp"
#include "workspace_views.hpp"

namespace nw::server {
// Cold owner-thread preparation. The ObjectManager must outlive this token.
// Owns detached insertion roots until explicit transfer; never attaches or accepts edits.
class PreparedWorkspaceInsertions {
public:
    PreparedWorkspaceInsertions() = default;
    ~PreparedWorkspaceInsertions();
    PreparedWorkspaceInsertions(const PreparedWorkspaceInsertions&) = delete;
    PreparedWorkspaceInsertions& operator=(const PreparedWorkspaceInsertions&) = delete;
    PreparedWorkspaceInsertions(PreparedWorkspaceInsertions&&) noexcept;
    PreparedWorkspaceInsertions& operator=(PreparedWorkspaceInsertions&&) noexcept;
    const WorkspaceObjectOperations& operations() const noexcept { return operations_; }
    std::span<const ObjectHandle> roots() const noexcept { return roots_; }         // RNOP row order.
    std::span<const ObjectHandle> selection() const noexcept { return selection_; } // Source order.
    // Cold singleton ownership query: token/vector/string capacities, excluding
    // native objects and allocator overhead (measured separately in batches).
    size_t storage_bytes() const noexcept;
    // Only after the coordinator transfers every root to Area/history ownership.
    void release_roots() noexcept;

private:
    friend bool prepare_workspace_placement_previews(ObjectManager&, uint64_t, ObjectHandle, std::string_view,
        std::span<const WorkspaceInstanceSource>, PreparedWorkspaceInsertions&, ViewObjectRows&, std::string&);
    friend bool prepare_workspace_area_duplicates(ObjectManager&, uint64_t,
        const WorkspaceCheckpointSources&, std::span<const WorkspaceAreaMemberArchive>,
        PreparedWorkspaceInsertions&, std::string&, AdmissionFailure*);
    friend bool prepare_workspace_placement_drops(ObjectManager&, uint64_t, ObjectHandle, std::string_view,
        std::span<const ObjectSpatialState>, PreparedWorkspaceInsertions&&,
        PreparedWorkspaceInsertions&, std::string&, AdmissionFailure*, std::span<const std::span<const glm::vec3>>);
    bool capture_poses(std::span<nlohmann::json>, std::string&);
    void clear() noexcept;
    ObjectManager* objects_ = nullptr;
    uint64_t service_generation_ = 0;
    WorkspaceObjectOperations operations_;
    std::vector<ObjectHandle> roots_, selection_;
};
// Trusted host preparation after source/destination scope admission. <=4 native
// instance archives, source order, <=4 MiB / 100000 nodes. The Area/path binding
// is supplied by the caller in one pinned owner interval. UUIDs must already be
// fresh; reusing a source archive for repeated placements requires fresh copies.
// Output owns detached graphs and provisional insertion rows at current tails;
// visuals own projected data in source order. Both outputs are atomic. Failure
// releases staged native allocations; existing outputs remain valid.
// No placement policy, attachment, permission, history or durable acceptance.
// Before drop, recheck source cuts/scope, resolve profile placement and rebuild
// current insertion indices; these preview rows are not an admitted operation.
bool prepare_workspace_placement_previews(ObjectManager&, uint64_t world, ObjectHandle area,
    std::string_view path, std::span<const WorkspaceInstanceSource>,
    PreparedWorkspaceInsertions&, ViewObjectRows&, std::string& error);
// Trusted pinned owner interval after scope/source-cut checks. Consumes preview
// even on failure; a separate output stays unchanged. 1..4 source-order poses,
// exact current Area/path binding. Profile preparation may mutate detached roots;
// failure destroys the entire consumed graph. Rebuilds current collection tails
// and source-preserving pose/spawn/scale archives. No attachment or durable edit.
// Optional point spans align with poses: empty keeps geometry, otherwise 3..1024
// finite local points. Profile preparation sees detached replacements; accepted
// geometry is archived with the pose before publication. Inputs are borrowed.
bool prepare_workspace_placement_drops(ObjectManager&, uint64_t world, ObjectHandle area,
    std::string_view path, std::span<const ObjectSpatialState>, PreparedWorkspaceInsertions&& preview,
    PreparedWorkspaceInsertions& output, std::string& error, AdmissionFailure* failure = nullptr,
    std::span<const std::span<const glm::vec3>> points = {});
} // namespace nw::server
