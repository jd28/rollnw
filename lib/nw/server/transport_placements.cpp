#include "transport_gns.hpp"

#include "../kernel/Kernel.hpp"
#include "../util/error_context.hpp"
#include "transport_scopes.hpp"

#include <algorithm>
#include <type_traits>

namespace nw::server {
namespace {
// A connection owns one preview and one sender; cleanup is a singleton operation.
void release_preview(Connection& peer)
{
    if (!peer.placement_preview) { return; }
    const auto& preview = peer.placement_preview->value;
    for (size_t i = 0; i < transport_view_send_slots; ++i) {
        auto& slot = connection_view_send_slot(peer, i);
        const auto& key = slot.begin.key;
        if (key.kind == ViewKind::object_visuals && key.context.world == preview.sources.world
            && key.context.subscription == preview.request) {
            ViewSendState released;
            std::swap(slot, released);
        }
    }
    peer.placement_preview.reset();
}
} // namespace
bool retain_transport_placement_previews(Transport& transport, std::span<const uint32_t> peers,
    std::span<WorkspacePlacementPreview> input, uint64_t now_ms, std::string& error)
{
    ERRARE("[server/placement] retain previews peers={}", peers.size());
    error.clear();
    try {
        require_with_context(transport.world && transport.authoring && transport.view_authority
                && transport.world->incarnation == transport.view_authority->world
                && transport.toolset_text_authoring && peers.size() == input.size() && input.size() <= 8,
            "Invalid placement retention owner or batch");
        size_t bytes = 0, objects = 0;
        const auto charge = [&](size_t added_bytes, size_t added_objects) {
            require_with_context(added_bytes <= catalog_area_bytes_limit - bytes
                    && added_objects <= workspace_binding_limit - objects,
                "Placement preview retention budget exceeded");
            bytes += added_bytes;
            objects += added_objects;
        };
        for (const auto& peer : transport.connections) {
            if (peer.placement_preview) { charge(peer.placement_preview->bytes, peer.placement_preview->objects); }
        }
        std::array<std::unique_ptr<RetainedPlacementPreview>, 8> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            require_with_context(peers[i] < transport.connections.size()
                    && std::ranges::find(peers.first(i), peers[i]) == peers.first(i).end(),
                "Invalid or repeated placement peer");
            const auto& peer = transport.connections[peers[i]];
            const auto& source = input[i];
            require_with_context(!peer.closed && peer.dependencies_ready && peer.workspace_stream > 0
                    && peer.session_index < transport.world->sessions.size()
                    && peer.grant_generation && peer.grant_generation == transport.world->sessions[peer.session_index].generation
                    && source.request > peer.last_placement_request && source.area.type == ObjectType::area
                    && detail::toolset_authoring_scope(transport, peer, source.area)
                    && (peer.subscriptions.grant.capabilities & (read_area_views | read_toolset_views)) == (read_area_views | read_toolset_views)
                    && !source.objects.roots().empty() && source.objects.roots().size() <= browser_request_limit,
                "Placement preview requires an admitted Area scope and a new request");
            if (!validate_workspace_placement_sources(*transport.authoring, source.sources, error)) { return false; }
            auto& retained = staged[i];
            retained = std::make_unique<RetainedPlacementPreview>();
            for (const auto& row : peer.subscriptions.rows) {
                if (row.phase == ViewInterestPhase::live && row.accepted.key.kind == ViewKind::area
                    && row.accepted.area == source.area && row.root < transport.view_authority->roots.size()
                    && row.accepted.key.context.world == source.sources.world
                    && row.accepted.key.context.sequence >= transport.view_authority->roots[row.root].changed_sequence
                    && row.accepted.key.context.sequence <= transport.view_authority->sequence) {
                    retained->subscription = row.accepted.key.context.subscription;
                    break;
                }
            }
            require_with_context(retained->subscription, "Placement preview Area subscription is missing");
            retained->started_ms = now_ms;
            retained->bytes = sizeof(RetainedPlacementPreview) - sizeof(PreparedWorkspaceInsertions)
                + source.objects.storage_bytes() + source.sources.sources.capacity() * sizeof(WorkspacePlacementSourceCut);
            std::vector<WorkspaceSubtreeChargeSource> charges;
            for (const auto root : source.objects.roots()) {
                charges.push_back({root, 0, false});
            }
            std::vector<WorkspaceRetainedSubtree> measured;
            std::vector<ObjectHandle> descendants;
            if (!measure_workspace_subtrees(kernel::objects(), source.sources.world,
                    charges, measured, descendants, error)) { return false; }
            for (const auto& root : measured) {
                retained->bytes += root.bytes;
                retained->objects += root.objects;
            }
            charge(retained->bytes, retained->objects);
        }
        static_assert(std::is_nothrow_move_assignable_v<WorkspacePlacementPreview>);
        for (size_t i = 0; i < input.size(); ++i) {
            staged[i]->value = std::move(input[i]);
            auto& peer = transport.connections[peers[i]];
            peer.last_placement_request = staged[i]->value.request;
            release_preview(peer);
            peer.placement_preview = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool release_transport_placement_previews(Transport& transport, std::span<const uint32_t> peers,
    std::span<const uint64_t> requests, std::string& error)
{
    error.clear();
    try {
        require_with_context(peers.size() == requests.size() && peers.size() <= 8, "Invalid placement cancellation batch");
        for (size_t i = 0; i < peers.size(); ++i) {
            require_with_context(peers[i] < transport.connections.size() && requests[i]
                    && std::ranges::find(peers.first(i), peers[i]) == peers.first(i).end(),
                "Invalid or repeated placement cancellation peer");
        }
        for (size_t i = 0; i < peers.size(); ++i) {
            auto& peer = transport.connections[peers[i]];
            if (peer.placement_preview && peer.placement_preview->value.request == requests[i]) { release_preview(peer); }
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

void expire_transport_placement_previews(Transport& transport, uint64_t now_ms)
{
    for (auto& peer : transport.connections) {
        auto& preview = peer.placement_preview;
        if (!preview) { continue; }
        const auto area = preview->value.area;
        const bool admitted = transport.toolset_text_authoring && transport.world && !peer.closed
            && transport.world->incarnation == preview->value.sources.world
            && peer.dependencies_ready && peer.workspace_stream > 0
            && peer.session_index < transport.world->sessions.size()
            && peer.grant_generation && peer.grant_generation == transport.world->sessions[peer.session_index].generation
            && (peer.subscriptions.grant.capabilities & (read_area_views | read_toolset_views)) == (read_area_views | read_toolset_views)
            && std::ranges::find(peer.subscriptions.grant.areas, area) != peer.subscriptions.grant.areas.end()
            && std::ranges::any_of(peer.subscriptions.rows, [&](const auto& row) { return row.accepted.key.kind == ViewKind::area && row.accepted.area == area
                                                                                       && row.accepted.key.context.world == preview->value.sources.world
                                                                                       && row.accepted.key.context.subscription == preview->subscription; });
        if (!admitted || now_ms < preview->started_ms || now_ms - preview->started_ms >= view_transfer_lease_ms) { release_preview(peer); }
    }
}

} // namespace nw::server
