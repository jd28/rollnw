#include "workspace_targets.hpp"

#include "../objects/ObjectManager.hpp"
#include "../util/error_context.hpp"
#include "browser_protocol.hpp"

#include <algorithm>
#include <stdexcept>

namespace nw::server {

bool bind_workspace_objects(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceObjectBinding> input, WorkspaceBindings& output, std::string& error)
{
    ERRARE("[server/targets] bind world={} count={}", world, input.size());
    error.clear();
    try {
        require_with_context(world && input.size() <= workspace_binding_limit, "Invalid workspace binding capacity/incarnation");
        WorkspaceBindings next{world, {input.begin(), input.end()}};
        for (const auto& row : next.objects) {
            ERRARE("[server/targets] object={} document={}", row.object.to_ull(), row.document);
            require_with_context(row.document && row.document <= browser_catalog_limit, "Invalid workspace document binding");
            const auto* native = objects.get_object_base(row.object);
            require_with_context(native && native->handle() == row.object && row.object.id != object_invalid
                    && row.object.version != ObjectHandle::max_version,
                "Stale or mismatched native workspace handle");
            require_with_context(std::ranges::all_of(row.field_versions, [](auto version) { return version && version <= INT64_MAX; }), "Invalid workspace field version");
        }
        std::ranges::sort(next.objects, {}, [](const auto& row) { return row.object.to_ull(); });
        for (size_t i = 1; i < next.objects.size(); ++i) {
            require_with_context(next.objects[i - 1].object != next.objects[i].object, "Duplicate workspace object ownership");
        }
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool resolve_workspace_targets(ObjectManager& objects, const WorkspaceBindings& bindings,
    const WorkspaceEditGrant& grant, const WorkspaceEditRequest& request, WorkspaceAdmission& output, std::string& error)
{
    ERRARE("[server/targets] resolve world={} stream={} operation={}", bindings.world, request.stream, static_cast<int>(request.operation));
    output = {};
    error.clear();
    try {
        // Permission/context precede object lookup. The client supplies no role.
        require_with_context(grant.can_edit && request.context == grant.context && request.context.world == bindings.world
                && request.stream == grant.stream,
            "Workspace permission, stream or incarnation changed");
        const auto operation = static_cast<uint32_t>(request.operation);
        require_with_context(operation >= 1 && operation <= 2 && (grant.operations & (1u << (operation - 1))), "Workspace operation family is not enabled");
        require_with_context(std::ranges::is_sorted(grant.documents) && std::ranges::adjacent_find(grant.documents) == grant.documents.end(), "Invalid trusted document grant");
        WorkspaceAdmission result;
        require_with_context(identify_workspace_requests(std::span{&request, 1}, std::span{&result.request, 1}), "Malformed workspace operation");
        const auto resolve = [&](ObjectHandle object, WorkspaceTextField field, uint64_t expected) {
            ERRARE("[server/targets] object={} field={} expected_version={}", object.to_ull(), static_cast<int>(field), expected);
            const auto packed = object.to_ull();
            const auto found = std::ranges::lower_bound(bindings.objects, packed, {}, [](const auto& row) { return row.object.to_ull(); });
            require_with_context(found != bindings.objects.end() && found->object == object, "Unknown workspace object");
            require_with_context(std::ranges::binary_search(grant.documents, found->document), "Workspace document is not writable by this session");
            const auto* native = objects.get_object_base(object);
            require_with_context(native && native->handle() == object && valid_workspace_field(object, field), "Stale or mismatched native workspace handle");
            const auto field_index = static_cast<size_t>(field) - 1;
            ERRARE("[server/targets] actual_version={}", found->field_versions[field_index]);
            require_with_context(found->field_versions[field_index] == expected, "Workspace field version conflict");
            require_with_context(expected < INT64_MAX, "Workspace field version exhausted");
            result.bindings.push_back(static_cast<uint32_t>(found - bindings.objects.begin()));
        };
        for (const auto& row : request.texts) {
            resolve(row.object, row.field, row.version);
        }
        for (const auto& row : request.strrefs) {
            resolve(row.object, row.field, row.version);
        }
        output = std::move(result);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::server
