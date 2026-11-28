#include "transport_scopes.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/ObjectManager.hpp"
#include "transport_gns.hpp"

#include <algorithm>

namespace nw::server::detail {
bool toolset_authoring_scope(const Transport& transport, const Connection& connection, ObjectHandle object, bool placed)
{
    if (!transport.view_authority || connection.closed || !connection.dependencies_ready) { return false; }
    const auto& authority = *transport.view_authority;
    for (const auto& row : connection.subscriptions.rows) {
        if (!placed && object == authority.module.object && row.phase == ViewInterestPhase::live
            && row.accepted.key.kind == ViewKind::module && row.accepted.module == object
            && connection.subscriptions.grant.module == object
            && authority.module.sequence == authority.sequence
            && row.accepted.key.context.world == authority.world
            && row.accepted.key.context.sequence >= authority.module.changed_sequence
            && row.accepted.key.context.sequence <= authority.sequence) { return true; }
        if (row.phase != ViewInterestPhase::live || row.root >= authority.roots.size()) { continue; }
        const auto& root = authority.roots[row.root];
        if (root.sequence != authority.sequence || row.accepted.key.context.world != authority.world
            || row.accepted.key.context.sequence < root.changed_sequence
            || row.accepted.key.context.sequence > authority.sequence) { continue; }
        if (row.accepted.key.kind == ViewKind::object) {
            if (placed) { continue; }
            if (root.source.document && root.source.object == object && row.accepted.object == object
                && std::ranges::find(connection.subscriptions.grant.objects, object) != connection.subscriptions.grant.objects.end()) { return true; }
            continue;
        }
        if (row.accepted.key.kind != ViewKind::area
            || std::ranges::find(connection.subscriptions.grant.areas, row.accepted.area) == connection.subscriptions.grant.areas.end()) { continue; }
        if (root.source.object != row.accepted.area || !root.source.document) { continue; }
        if (placed) {
            const auto* spatial = kernel::objects().components().find_spatial(object);
            if (object == row.accepted.area || !spatial || spatial->area != row.accepted.area.id) { continue; }
        }
        if (std::ranges::find(root.bindings.objects, object, &WorkspaceObjectBinding::object) != root.bindings.objects.end()) { return true; }
    }
    return false;
}

} // namespace nw::server::detail
