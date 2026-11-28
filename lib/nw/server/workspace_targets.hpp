#pragma once

#include "workspace_protocol.hpp"

#include <array>

namespace nw {
struct ObjectManager;
}

namespace nw::server {

constexpr size_t workspace_binding_limit = 100000;

// Data pair only: authority comes from the trusted host grant, never peer rows.
struct WorkspaceAreaMemberGrant {
    ObjectHandle area{}, object{};
    auto operator<=>(const WorkspaceAreaMemberGrant&) const = default;
};

// Populated by the server's native document traversal, never by client rows.
// These are bindings for existing ObjectHandles, not another identity allocator.
struct WorkspaceObjectBinding {
    ObjectHandle object{};
    uint32_t document = 0;
    std::array<uint64_t, 3> field_versions{1, 1, 1};
};
struct WorkspaceBindings {
    uint64_t world = 0;
    std::vector<WorkspaceObjectBinding> objects; // Sorted by packed native handle.
};
struct WorkspaceEditGrant {
    WorkspaceContext context; // Trusted current session values.
    int64_t stream = 0;
    bool can_edit = false;
    uint32_t operations = 0;         // Bit (operation-1); only explicitly migrated families.
    std::vector<uint32_t> documents; // Sorted unique writable catalog IDs.
};
struct WorkspaceAdmission {
    WorkspaceRequest request;       // Canonical identity for durable deduplication.
    std::vector<uint32_t> bindings; // Request-row order; indices into bindings.objects.
};

// Owner-thread batch publication. Invalid input leaves the old table untouched.
// Caller supplies membership from trusted native traversal and updates/drops the
// table on document lifecycle/service-generation changes. No pointer is retained.
bool bind_workspace_objects(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceObjectBinding> input, WorkspaceBindings& output, std::string& error);

// Validates the complete property batch without mutation. Failure clears output.
// Output indices are borrows valid only until the binding table changes. Native
// pointers are resolved/compared once per row and never cross this boundary.
// Retained duplicate outcomes must be checked BEFORE this current-incarnation
// validation; this function cannot authorize replay of an old request on restart.
bool resolve_workspace_targets(ObjectManager& objects, const WorkspaceBindings& bindings,
    const WorkspaceEditGrant& grant, const WorkspaceEditRequest& request, WorkspaceAdmission& output, std::string& error);

} // namespace nw::server
