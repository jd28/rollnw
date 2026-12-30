#include "transport_gns.hpp"

#include "workspace_lifecycle.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/Strings.hpp"
#include "../objects/Area.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "broker_protocol.hpp"
#include "crypto_primitives.hpp"
#include "dependency_protocol.hpp"
#include "network_gns.hpp"
#include "protocol_json.hpp"
#include "sim_inventory.hpp"
#include "transport_scopes.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <utility>

namespace nw::server {
namespace {
Transport* active_transport = nullptr;
using detail::toolset_authoring_scope;

bool uses_owner_token(const Transport& transport)
{
    return transport.broker.port == 0 && transport.credentials.empty();
}

void disconnect(Transport& transport, Connection& connection, const char* reason, bool linger = false)
{
    if (connection.closed) { return; }
    transport.sockets->CloseConnection(connection.handle, k_ESteamNetConnectionEnd_App_Generic, reason, linger);
    connection.closed = true;
    connection.authoring_fields = {};
    connection.placement_preview.reset();
    connection.native_controls.clear();
    connection.native_control_bytes = 0;
    connection.browser_retry_request = 0;
    if (transport.view_authority) { release_view_subscriptions(*transport.view_authority, std::span{&connection.subscriptions, 1}); }
    clear_view_send_slots(connection);
}

void connection_changed(SteamNetConnectionStatusChangedCallback_t* event)
{
    if (!active_transport) { return; }
    auto& transport = *active_transport;
    if (event->m_hConn == transport.broker_connection) {
        if (event->m_info.m_eState == k_ESteamNetworkingConnectionState_Connected) {
            transport.broker_connected = true;
        } else if (event->m_info.m_eState == k_ESteamNetworkingConnectionState_ClosedByPeer
            || event->m_info.m_eState == k_ESteamNetworkingConnectionState_ProblemDetectedLocally) {
            transport.broker_failed = true;
        }
        return;
    }
    const auto found = transport.connection_indices.find(event->m_hConn);
    if (event->m_info.m_eState == k_ESteamNetworkingConnectionState_Connecting
        && event->m_info.m_hListenSocket == transport.listener) {
        if (found != transport.connection_indices.end()) { return; }
        if (transport.connections.size() >= transport.connection_capacity) {
            transport.sockets->CloseConnection(event->m_hConn, k_ESteamNetConnectionEnd_App_Generic, "Server connection capacity reached", false);
            return;
        }
        const auto index = static_cast<uint32_t>(transport.connections.size());
        transport.connections.push_back({event->m_hConn, UINT32_MAX, false, std::chrono::steady_clock::now()});
        transport.connection_indices.emplace(event->m_hConn, index);
        if (transport.sockets->AcceptConnection(event->m_hConn) != k_EResultOK
            || !transport.sockets->SetConnectionPollGroup(event->m_hConn, transport.poll_group)) {
            disconnect(transport, transport.connections[index], "Connection setup failed");
        }
    } else if (found != transport.connection_indices.end()
        && (event->m_info.m_eState == k_ESteamNetworkingConnectionState_ClosedByPeer
            || event->m_info.m_eState == k_ESteamNetworkingConnectionState_ProblemDetectedLocally)) {
        disconnect(transport, transport.connections[found->second], "Peer disconnected");
    }
}

void revoke_session(Transport& transport, uint32_t index)
{
    if (index == UINT32_MAX) { return; }
    const std::array sessions{index};
    std::array<Status, 1> output{};
    advance_session_generations(*transport.world, sessions, output);
    transport.connected_sessions[index] = false;
}

void remove_closed_connections(Transport& transport, TransportStats& stats)
{
    for (size_t index = 0; index < transport.connections.size();) {
        auto& connection = transport.connections[index];
        if (!connection.closed) {
            ++index;
            continue;
        }
        if (transport.sim_runtime && connection.session_index != UINT32_MAX) {
            release_sim_session_on_disconnect(*transport.sim_runtime, connection.session_index);
        }
        revoke_session(transport, connection.session_index);
        transport.connection_indices.erase(connection.handle);
        if (index + 1 != transport.connections.size()) {
            connection = std::move(transport.connections.back());
            transport.connection_indices[connection.handle] = static_cast<uint32_t>(index);
        }
        transport.connections.pop_back();
        ++stats.disconnected;
    }
}

bool send(Transport& transport, Connection& connection, const std::string& message)
{
    const std::array input{detail::NetworkSend{connection.handle, message}};
    std::array<bool, 1> output{};
    detail::send_network_messages(*transport.sockets, input, output);
    if (!output[0]) {
        disconnect(transport, connection, "Response queue unavailable; reconnect and inspect state");
    }
    return output[0];
}

// Unlike ordinary response admission, a full queue retains control publication.
bool try_send(Transport& transport, Connection& connection, std::string_view wire)
{
    const std::array input{detail::NetworkSend{connection.handle, wire}};
    std::array<bool, 1> sent{};
    detail::send_network_messages(*transport.sockets, input, sent);
    return sent[0];
}

bool native_browser_message(BrowserMessageKind kind)
{
    switch (kind) {
    case BrowserMessageKind::view_capabilities_request:
    case BrowserMessageKind::view_capabilities:
    case BrowserMessageKind::area_open:
    case BrowserMessageKind::area_failed:
    case BrowserMessageKind::module_open:
    case BrowserMessageKind::module_failed:
    case BrowserMessageKind::object_open:
    case BrowserMessageKind::object_failed:
        return true;
    default:
        return false;
    }
}

bool native_control_capacity(const Transport& transport, const Connection& peer)
{
    if (peer.closed || (transport.browser && peer.browser_sent_revision < transport.browser->content_revision)) { return false; }
    SteamNetConnectionRealTimeStatus_t status{};
    if (transport.sockets->GetConnectionRealTimeStatus(peer.handle, &status, 0, nullptr) != k_EResultOK) { return false; }
    const int64_t pending = int64_t{status.m_cbPendingReliable} + status.m_cbPendingUnreliable + status.m_cbSentUnackedReliable;
    // Reserve one frame for the existing send() guard, plus one for this native
    // operation's fixed control replies/announcement and <=32 dependent closes.
    return pending >= 0 && pending <= detail::network_queue_bytes - 2 * static_cast<int64_t>(max_message_bytes);
}

bool defer_native_control(Transport& transport, Connection& peer, std::string_view wire)
{
    if (peer.native_controls.size() >= transport_native_controls_limit
        || wire.size() >= transport_native_control_bytes_limit - peer.native_control_bytes) {
        disconnect(transport, peer, "Native control queue limit exceeded");
        return false;
    }
    try {
        DeferredNativeControl row{std::string{wire}, detail::network_time_ms()};
        const size_t owned = row.wire.capacity() + 1;
        if (owned > transport_native_control_bytes_limit - peer.native_control_bytes) {
            disconnect(transport, peer, "Native control byte limit exceeded");
            return false;
        }
        peer.native_controls.push_back(std::move(row));
        peer.native_control_bytes += owned;
    } catch (const std::exception& ex) {
        LOG_F(WARNING, "[server/transport] retaining native control ({} bytes, {} queued): {}", wire.size(), peer.native_controls.size(), ex.what());
        disconnect(transport, peer, "Unable to retain native control");
        return false;
    }
    return true;
}

void flush_browser_messages(Transport& transport, Connection& connection)
{
    if (connection.closed || !connection.dependencies_ready || !transport.browser) { return; }
    const auto revision = transport.browser->content_revision;
    if (connection.browser_sent_revision < revision) {
        if (transport.browser_publication.empty() || transport.browser_publication_revision != revision) {
            disconnect(transport, connection, "Catalog publication missing; reconnect required");
            return;
        }
        if (!try_send(transport, connection, transport.browser_publication)) { return; }
        connection.browser_sent_revision = revision;
        connection.browser_progress_ms = detail::network_time_ms();
    }
    if (connection.browser_retry_request && detail::connection_has_capacity(*transport.sockets, connection.handle)) {
        BrowserMessage reply{.kind = BrowserMessageKind::resource_retry,
            .world = transport.browser->world,
            .generation = transport.browser->generation,
            .request = connection.browser_retry_request,
            .content_revision = revision,
            .previous_revision = connection.browser_retry_revision};
        std::string wire;
        if (!encode_browser_messages(std::span{&reply, 1}, std::span{&wire, 1})) {
            disconnect(transport, connection, "Invalid browser retry");
        } else if (try_send(transport, connection, wire)) {
            connection.browser_retry_request = 0;
            connection.browser_retry_revision = 0;
        }
    }
}

void finish_browser_publication(Transport& transport)
{
    if (transport.browser_publication.empty()) { return; }
    const auto revision = transport.browser_publication_revision;
    for (const auto& peer : transport.connections) {
        if (!peer.closed && peer.dependencies_ready
            && (peer.browser_acked_revision < revision
                || (peer.browser_retry_request && peer.browser_retry_revision < revision))) { return; }
    }
    transport.browser_publication.clear();
    transport.browser_publication_revision = 0;
}

void process_browser_request(Transport& transport, Connection& connection,
    const BrowserMessage& request, TransportStats& stats)
{
    const auto* catalog = transport.browser;
    if (!catalog || !connection.dependencies_ready || connection.session_index == UINT32_MAX
        || request.world != catalog->world || request.generation != catalog->generation
        || request.content_revision > catalog->content_revision) {
        disconnect(transport, connection, "Invalid browser revision or admission");
        ++stats.rejected;
        return;
    }
    if (request.kind == BrowserMessageKind::revision_ack) {
        if (request.content_revision <= connection.browser_acked_revision) { return; }
        if (request.content_revision != connection.browser_sent_revision) {
            disconnect(transport, connection, "Browser acknowledgment precedes publication");
            ++stats.rejected;
        } else {
            connection.browser_acked_revision = request.content_revision;
            // A retired request still gets its correlated response, even if the
            // peer has already acknowledged the patch on the ordered channel.
            flush_browser_messages(transport, connection);
            finish_browser_publication(transport);
        }
        return;
    }
    if (request.kind != BrowserMessageKind::catalog_request && request.kind != BrowserMessageKind::resources_request) {
        disconnect(transport, connection, "Invalid browser request direction");
        ++stats.rejected;
        return;
    }
    flush_browser_messages(transport, connection);
    if (connection.closed) { return; }
    if (connection.browser_retry_request) {
        if (connection.browser_retry_request != request.request || connection.browser_retry_revision != request.content_revision) {
            disconnect(transport, connection, "Excess deferred browser requests");
            ++stats.rejected;
        }
        return;
    }
    // Revision and file-fence admission precede offset validation and file I/O.
    const bool retry = request.content_revision != catalog->content_revision
        || connection.browser_acked_revision != catalog->content_revision
        || (transport.workspace && (transport.workspace->fenced() || transport.workspace->pending_sequence()))
        || !detail::connection_has_capacity(*transport.sockets, connection.handle);
    if (!retry) {
        BrowserMessage reply;
        std::string wire, error;
        if (!serve_browser_requests(*catalog, std::span{&request, 1}, std::span{&reply, 1}, error)
            || !encode_browser_messages(std::span{&reply, 1}, std::span{&wire, 1})) {
            if (!error.empty()) { LOG_F(WARNING, "[server/transport] browser request failed: {}", error); }
            disconnect(transport, connection, "Invalid browser resource request");
            ++stats.rejected;
            return;
        }
        if (try_send(transport, connection, wire)) { return; }
    }
    connection.browser_retry_request = request.request;
    connection.browser_retry_revision = request.content_revision;
    flush_browser_messages(transport, connection);
}

bool send_interest(Transport& transport, Connection& connection, const ViewInterestMessage& reply)
{
    std::string wire, error;
    if (!encode_view_interests(std::span{&reply, 1}, std::span{&wire, 1}, error)) {
        disconnect(transport, connection, "Invalid interest response");
        return false;
    }
    return send(transport, connection, wire);
}
void reconcile_interests(Transport& transport, Connection& connection)
{
    if (transport.view_authority && native_control_capacity(transport, connection)) {
        const auto prune_objects = [&] {
            if (!transport.catalog_views) { return false; }
            return std::erase_if(connection.subscriptions.grant.objects, [&](ObjectHandle object) {
                return std::ranges::none_of(connection.subscriptions.rows, [&](const auto& row) {
                    return row.accepted.key.kind == ViewKind::object && row.accepted.object == object;
                });
            }) != 0;
        };
        prune_objects();
        // Expiring an identity can revoke dependent queries in this same pump.
        for (int pass = 0; pass < 2; ++pass) {
            std::array<ViewInterestMessage, view_interest_limit> replies;
            reconcile_view_subscriptions(*transport.view_authority, connection.subscriptions, replies, detail::network_time_ms());
            for (const auto& reply : replies) {
                if (reply.op == ViewInterestOp::none || connection.closed) { continue; }
                if (auto* slot = find_view_send(connection, reply.key)) {
                    ViewSendState released;
                    std::swap(*slot, released);
                }
                send_interest(transport, connection, reply);
            }
            if (!prune_objects()) { break; }
        }
    }
}
void close_interest(Transport& transport, Connection& connection, const ViewTransferKey& key)
{
    if (!transport.view_authority) { return; }
    const auto found = std::ranges::find_if(connection.subscriptions.rows, [&](const auto& row) { return row.accepted.key == key || view_subscription_transfer_key(row) == key; });
    if (found == connection.subscriptions.rows.end()) { return; }
    auto request = found->accepted;
    request.key = key;
    if (key.kind == ViewKind::area_spatial_delta || key.kind == ViewKind::area_tile_delta || key.kind == ViewKind::area_membership_delta) {
        request.spatial_updates = false;
        request.tile_updates = false;
        request.membership_updates = false;
    }
    request.op = ViewInterestOp::close;
    ViewInterestMessage reply;
    control_view_subscriptions(*transport.view_authority, std::span{&connection.subscriptions, 1}, std::span{&request, 1}, std::span{&reply, 1}, detail::network_time_ms());
    send_interest(transport, connection, reply);
    reconcile_interests(transport, connection);
}
void process_interest(Transport& transport, uint32_t index, const ViewInterestMessage& request)
{
    auto& connection = transport.connections[index];
    if (request.op != ViewInterestOp::open && request.op != ViewInterestOp::applied && request.op != ViewInterestOp::close) {
        disconnect(transport, connection, "Wrong view interest direction");
        return;
    }
    ViewInterestMessage reply{ViewInterestOp::rejected, request.key, request.request, request.area, request.toolset, ViewInterestStatus::unavailable, {}};
    reply.module = request.module;
    reply.object = request.object;
    reply.propset_generation = request.propset_generation;
    reply.catalogue_generation = request.catalogue_generation;
    reply.manifest_subscription = request.manifest_subscription;
    reply.spatial_updates = request.spatial_updates;
    reply.tile_updates = request.tile_updates;
    reply.membership_updates = request.membership_updates;
    auto* authority = transport.view_authority;
    if (!authority || (request.op == ViewInterestOp::open && transport.workspace && (transport.workspace->fenced() || transport.workspace->pending_sequence()))) {
        send_interest(transport, connection, reply);
        return;
    }
    if (transport.catalog_views && request.op == ViewInterestOp::open && request.object != ObjectHandle{}
        && request.key.kind != ViewKind::object
        && std::ranges::none_of(connection.subscriptions.rows, [&](const auto& row) {
               return row.accepted.key.kind == ViewKind::object && row.accepted.object == request.object
                   && row.phase == ViewInterestPhase::live;
           })) {
        reply.status = ViewInterestStatus::denied;
        send_interest(transport, connection, reply);
        return;
    }
    if (request.op == ViewInterestOp::open) {
        if (!vacant_view_send(connection)) {
            reply.status = ViewInterestStatus::busy;
            send_interest(transport, connection, reply);
            return;
        }
        ViewSnapshot snapshot;
        connection.subscriptions.next_subscription = std::max(connection.subscriptions.next_subscription, connection.last_view_subscription + 1);
        open_view_subscriptions(*authority, std::span{&connection.subscriptions, 1}, std::span{&request, 1}, std::span{&snapshot, 1}, std::span{&reply, 1}, detail::network_time_ms());
        if (!send_interest(transport, connection, reply) || reply.op != ViewInterestOp::accepted) { return; }
        bool sent = false;
        std::string error;
        if (!offer_transport_views(transport, std::span{&index, 1}, std::span{&snapshot, 1}, std::span{&sent, 1}, error) && !connection.closed) {
            auto cancel = reply;
            cancel.op = ViewInterestOp::close;
            ViewInterestMessage ignored;
            control_view_subscriptions(*authority, std::span{&connection.subscriptions, 1}, std::span{&cancel, 1}, std::span{&ignored, 1}, detail::network_time_ms());
            reply.op = ViewInterestOp::resync;
            reply.status = ViewInterestStatus::unavailable;
            send_interest(transport, connection, reply);
        }
    } else {
        control_view_subscriptions(*authority, std::span{&connection.subscriptions, 1}, std::span{&request, 1}, std::span{&reply, 1}, detail::network_time_ms());
        if (reply.op == ViewInterestOp::closed || reply.op == ViewInterestOp::resync) {
            for (size_t s = 0; s < transport_view_send_slots; ++s) {
                auto& slot = connection_view_send_slot(connection, s);
                if (slot.begin.key.context.world == reply.key.context.world
                    && slot.begin.key.context.subscription == reply.key.context.subscription) {
                    ViewSendState released;
                    std::swap(slot, released);
                }
            }
            if (transport.sim_runtime && reply.key.kind == ViewKind::area && reply.area != ObjectHandle{}) {
                const bool still_referenced = std::ranges::any_of(connection.subscriptions.rows,
                    [&](const ViewSubscription& row) { return row.accepted.area == reply.area; });
                if (!still_referenced) {
                    std::erase(connection.subscriptions.grant.areas, reply.area);
                }
            }
        }
        send_interest(transport, connection, reply);
        reconcile_interests(transport, connection);
    }
}

bool high_priority_view_send(const ViewSendState& slot) noexcept
{
    const auto kind = slot.begin.key.kind;
    return kind == ViewKind::area_spatial_delta
        || kind == ViewKind::area_tile_delta
        || kind == ViewKind::area_membership_delta
        || slot.begin.total <= workspace_frame_decoded_limit;
}

void pump_view_send(Transport& transport, Connection& connection)
{
    if (connection.closed || !connection.view_transfer_window || !transport.sockets) { return; }
    const auto now = detail::network_time_ms();
    const size_t limit = connection_view_send_capacity(connection);
    auto emit_one = [&](ViewSendState& slot) -> bool {
        if (connection.closed || slot.phase != ViewTransferPhase::active || !slot.window_bytes
            || !detail::connection_has_capacity(*transport.sockets, connection.handle)) {
            return false;
        }
        ViewTransferMessage part;
        ViewTransferStatus status;
        if (!advance_view_sends(std::span{&slot, 1}, std::span{&part, 1}, std::span{&status, 1}, now)) {
            disconnect(transport, connection, "View streaming capacity mismatch");
            return false;
        }
        if (status == ViewTransferStatus::invalid || status == ViewTransferStatus::codec_failure || status == ViewTransferStatus::expired) {
            disconnect(transport, connection, "Invalid or expired view transfer; resubscribe");
            return false;
        }
        if (part.op == ViewTransferOp::none) { return false; }
        if (transport.view_authority && slot.begin.key.kind != ViewKind::object_visuals) {
            for (auto& row : connection.subscriptions.rows) {
                if (view_subscription_transfer_key(row) == slot.begin.key && row.phase == ViewInterestPhase::receiving) {
                    row.progress_ms = slot.progress_ms;
                }
            }
        }
        std::string wire, error;
        if (!encode_view_transfers(std::span{&part, 1}, std::span{&wire, 1}, error)) {
            disconnect(transport, connection, "View encoding failed; resubscribe");
            return false;
        }
        return send(transport, connection, wire);
    };
    bool progressed = true;
    while (progressed && !connection.closed && detail::connection_has_capacity(*transport.sockets, connection.handle)) {
        progressed = false;
        for (size_t i = 0; i < limit; ++i) {
            auto& slot = connection_view_send_slot(connection, i);
            if (slot.phase == ViewTransferPhase::active && high_priority_view_send(slot) && emit_one(slot)) {
                progressed = true;
            }
        }
    }
    progressed = true;
    while (progressed && !connection.closed && detail::connection_has_capacity(*transport.sockets, connection.handle)) {
        progressed = false;
        for (size_t i = 0; i < limit; ++i) {
            auto& slot = connection_view_send_slot(connection, i);
            if (slot.phase == ViewTransferPhase::active && !high_priority_view_send(slot) && emit_one(slot)) {
                progressed = true;
            }
        }
    }
}

void process_view_request(Transport& transport, Connection& connection,
    const ViewTransferMessage& request, TransportStats& stats)
{
    if (request.key.kind == ViewKind::object_visuals && request.op == ViewTransferOp::cancel
        && connection.placement_preview
        && request.key.context.world == connection.placement_preview->value.sources.world
        && request.key.context.subscription == connection.placement_preview->value.request) {
        const auto peer = static_cast<uint32_t>(&connection - transport.connections.data());
        std::string error;
        if (!release_transport_placement_previews(transport, {&peer, 1}, {&request.key.context.subscription, 1}, error)) {
            disconnect(transport, connection, "Cannot release placement preview");
            ++stats.rejected;
        }
        return;
    }
    ViewSendState* slot = find_view_send(connection, request.key);
    if (!slot) { slot = &connection.view_send; }
    ViewTransferMessage reply;
    ViewTransferStatus status;
    handle_view_requests(std::span{slot, 1}, std::span{&request, 1}, std::span{&reply, 1}, std::span{&status, 1}, detail::network_time_ms());
    if (transport.view_authority && request.key.kind != ViewKind::object_visuals) {
        if (status == ViewTransferStatus::complete) {
            receive_view_subscriptions(*transport.view_authority, std::span{&connection.subscriptions, 1}, std::span{&request.key, 1}, detail::network_time_ms());
        } else if (status == ViewTransferStatus::cancelled) {
            close_interest(transport, connection, request.key);
        } else if (status == ViewTransferStatus::ok) {
            for (auto& row : connection.subscriptions.rows) {
                if (view_subscription_transfer_key(row) == slot->begin.key && row.phase == ViewInterestPhase::receiving) {
                    row.progress_ms = slot->progress_ms;
                }
            }
        }
    }
    if (status == ViewTransferStatus::invalid || status == ViewTransferStatus::codec_failure || status == ViewTransferStatus::expired) {
        disconnect(transport, connection, "Invalid or expired view transfer; resubscribe");
        ++stats.rejected;
    } else if (reply.op != ViewTransferOp::none) {
        std::string wire, error;
        if (!encode_view_transfers(std::span{&reply, 1}, std::span{&wire, 1}, error)) {
            disconnect(transport, connection, "View encoding failed; resubscribe");
        } else {
            send(transport, connection, wire);
        }
    } else if (status == ViewTransferStatus::ok && slot->window_bytes > 0) {
        pump_view_send(transport, connection);
    }
}

bool process_catalog_view(Transport& transport, uint32_t index, const BrowserMessage& request)
{
    if (!native_browser_message(request.kind)) { return false; }
    auto& peer = transport.connections[index];
    if (!transport.browser || peer.session_index == UINT32_MAX || !peer.dependencies_ready
        || (request.kind != BrowserMessageKind::view_capabilities_request && request.kind != BrowserMessageKind::area_open
            && request.kind != BrowserMessageKind::module_open && request.kind != BrowserMessageKind::object_open)) {
        disconnect(transport, peer, "Invalid catalog view direction or admission");
        return true;
    }
    BrowserMessage reply;
    reply.world = request.world;
    reply.generation = request.generation;
    reply.request = request.request;
    reply.resource = request.resource;
    const bool current = request.world == transport.browser->world && request.generation == transport.browser->generation;
    auto* owner = transport.catalog_views;
    if (request.kind == BrowserMessageKind::view_capabilities_request) {
        reply.kind = BrowserMessageKind::view_capabilities;
        reply.interest_revision = view_interest_version;
        peer.catalog_views_ready = current && owner;
        peer.view_transfer_window = peer.catalog_views_ready
            ? std::min(request.transfer_window, view_transfer_stream_window_bytes)
            : 0;
        reply.transfer_window = peer.view_transfer_window;
        reply.capabilities = peer.catalog_views_ready && kernel::runtime().profile_displays_available()
            ? read_area_views | read_toolset_views
            : 0;
        if (peer.catalog_views_ready) { reply.capabilities |= read_variable_views | read_object_views; }
        if (peer.catalog_views_ready && kernel::runtime().profile_inspections_available()) { reply.capabilities |= read_inspection_views; }
        if (peer.catalog_views_ready && kernel::runtime().profile_lists_available()) { reply.capabilities |= read_list_views; }
        if (peer.catalog_views_ready) { reply.capabilities |= read_inventory_views | read_item_icons; }
        if (peer.catalog_views_ready && owner->authority.module.object != ObjectHandle{}
            && owner->authority.module.sequence == owner->authority.sequence && kernel::runtime().profile_inspections_available()) {
            reply.capabilities |= read_module_views;
        }
        if (peer.catalog_views_ready) {
            auto grant = peer.subscriptions.grant;
            // This authenticated catalog endpoint is the browsing toolset host.
            // Native scopes are granted only by explicit catalog opens.
            if (!owner->authority.propset_bindings.manifest().views.empty()) {
                grant.capabilities |= read_propset_views;
                grant.propset_generation = owner->authority.propset_bindings.manifest().generation;
                grant.propset_clients = static_cast<uint8_t>(smalls::PropsetClient::toolset);
                const bool presentations = kernel::runtime().profile_information_available();
                if (std::ranges::any_of(owner->authority.propset_bindings.manifest().views, [&](const auto& view) {
                        return (view.records.clients & 2) != 0 || (presentations && (view.presentation_clients & 2) != 0);
                    })) {
                    grant.capabilities |= read_information_views;
                    grant.presentation_clients = static_cast<uint8_t>(smalls::PropsetClient::toolset);
                }
            }
            const auto& rules = owner->authority.rule_catalogues;
            if (rules.world() == owner->authority.world && rules.generation()) {
                grant.capabilities |= read_rule_catalogues;
                grant.catalogue_generation = rules.generation();
                grant.catalogue_client = static_cast<uint8_t>(smalls::PropsetClient::toolset);
                grant.catalogues.clear();
                for (uint32_t i = 0; i < rules.catalogues().size(); ++i) {
                    if ((uint8_t(rules.catalogues()[i].clients) & grant.catalogue_client) != 0) { grant.catalogues.push_back(i + 1); }
                }
            }
            std::string error;
            if (validate_view_grant(owner->authority, grant, error)) {
                peer.subscriptions.grant = std::move(grant);
                reply.capabilities |= peer.subscriptions.grant.capabilities & (read_propset_views | read_information_views | read_rule_catalogues);
            } else {
                LOG_F(WARNING, "Catalog information views unavailable: {}", error);
            }
        }
    } else if (request.kind == BrowserMessageKind::module_open) {
        reply.kind = BrowserMessageKind::module_failed;
        reply.status = static_cast<uint32_t>(ViewInterestStatus::unavailable);
        if (!current || request.request <= peer.subscriptions.last_request) {
            reply.status = static_cast<uint32_t>(ViewInterestStatus::stale);
        } else if (!peer.catalog_views_ready) {
            reply.status = static_cast<uint32_t>(ViewInterestStatus::denied);
        } else if (!vacant_view_send(peer) || peer.subscriptions.rows.size() >= view_interest_limit) {
            reply.status = static_cast<uint32_t>(ViewInterestStatus::busy);
        } else if (owner && owner->authority.module.object != ObjectHandle{}
            && kernel::runtime().profile_inspections_available()
            && !(transport.workspace && (transport.workspace->fenced() || transport.workspace->pending_sequence()))) {
            auto& grant = peer.subscriptions.grant;
            grant.capabilities |= read_module_views | read_variable_views;
            grant.module = owner->authority.module.object;
            ViewInterestMessage open{ViewInterestOp::open, {ViewKind::module, {request.world, 0, 0}}, request.request};
            open.module = grant.module;
            open.inspections = {{grant.module, ObjectInspectionSurface::details, static_cast<LanguageID>(request.language)}};
            process_interest(transport, index, open);
            return true;
        }
        peer.subscriptions.last_request = std::max(peer.subscriptions.last_request, request.request);
    } else {
        const bool object_request = request.kind == BrowserMessageKind::object_open;
        reply.kind = object_request ? BrowserMessageKind::object_failed : BrowserMessageKind::area_failed;
        reply.status = static_cast<uint32_t>(ViewInterestStatus::unavailable);
        if (!current || request.request <= peer.subscriptions.last_request) {
            reply.status = static_cast<uint32_t>(ViewInterestStatus::stale);
        } else if (!peer.catalog_views_ready) {
            reply.status = static_cast<uint32_t>(ViewInterestStatus::denied);
        } else if (!vacant_view_send(peer) || peer.subscriptions.rows.size() >= view_interest_limit) {
            reply.status = static_cast<uint32_t>(ViewInterestStatus::busy);
        } else if (owner && (object_request || kernel::runtime().profile_displays_available()) && !(transport.workspace && (transport.workspace->fenced() || transport.workspace->pending_sequence()))) {
            ObjectHandle object;
            std::string error;
            bool loaded = false;
            if (object_request) {
                loaded = load_catalog_objects(*owner, *transport.browser, {&request.resource, 1}, {&object, 1}, error);
            } else if (transport.sim_runtime) {
                ObjectHandle live_area{};
                const auto& doc_ids = transport.sim_runtime->area_document_ids;
                const auto& sim_areas = transport.sim_runtime->world.areas;
                for (size_t s = 0; s < doc_ids.size() && s < sim_areas.size(); ++s) {
                    if (doc_ids[s] == request.resource && sim_areas[s].occupied) {
                        live_area = sim_areas[s].area_handle;
                        break;
                    }
                }
                if (live_area != ObjectHandle{}) {
                    if (find_catalog_area_document(*owner, live_area) == request.resource) {
                        object = live_area;
                        loaded = true;
                    } else {
                        std::string sweep_error;
                        (void)release_catalog_views(*owner, sweep_error);
                        const LiveCatalogAreaBinding binding{.area = live_area, .document = request.resource};
                        if (register_live_catalog_areas(*owner, *transport.browser, {&binding, 1}, error)) {
                            object = live_area;
                            loaded = true;
                        }
                    }
                } else {
                    loaded = load_catalog_areas(*owner, *transport.browser, {&request.resource, 1}, {&object, 1}, error);
                }
            } else {
                loaded = load_catalog_areas(*owner, *transport.browser, {&request.resource, 1}, {&object, 1}, error);
            }
            if (loaded && object_request) { loaded = load_catalog_previews(*owner, {&object, 1}, error); }
            if (loaded) {
                auto& grant = peer.subscriptions.grant;
                grant.capabilities |= read_variable_views;
                grant.capabilities |= object_request ? read_object_views : read_area_views | read_toolset_views;
                if (kernel::runtime().profile_inspections_available()) { grant.capabilities |= read_inspection_views; }
                if (kernel::runtime().profile_lists_available()) { grant.capabilities |= read_list_views; }
                grant.capabilities |= read_inventory_views | read_item_icons;
                auto& scopes = object_request ? grant.objects : grant.areas;
                const auto position = std::ranges::lower_bound(scopes, object.to_ull(), {}, &ObjectHandle::to_ull);
                if (position == scopes.end() || *position != object) { scopes.insert(position, object); }
                ViewInterestMessage open{ViewInterestOp::open, {object_request ? ViewKind::object : ViewKind::area, {request.world, 0, 0}}, request.request};
                if (object_request) {
                    open.object = object;
                } else {
                    open.area = object;
                    open.toolset = request.toolset;
                    open.spatial_updates = request.spatial_updates;
                    open.tile_updates = request.tile_updates;
                    open.membership_updates = request.membership_updates;
                }
                process_interest(transport, index, open);
                if (object_request) { reconcile_interests(transport, peer); }
                return true;
            }
            peer.subscriptions.last_request = request.request;
            LOG_F(WARNING, "Catalog view {} refused: {}", request.resource, error);
        }
    }
    std::string wire;
    if (encode_browser_messages(std::span{&reply, 1}, std::span{&wire, 1})) {
        send(transport, peer, wire);
    } else {
        disconnect(transport, peer, "Invalid catalog view response");
    }
    return true;
}

void drain_native_controls(Transport& transport, uint32_t index, TransportStats& stats)
{
    auto& peer = transport.connections[index];
    if (!peer.native_controls.empty()) {
        const auto now = detail::network_time_ms();
        const auto first = peer.native_controls.front().queued_ms;
        if (now < first || now - first >= view_transfer_lease_ms) {
            disconnect(transport, peer, "Native control queue lease expired");
            return;
        }
    }
    for (unsigned count = 0; count < 4 && !peer.native_controls.empty() && native_control_capacity(transport, peer); ++count) {
        auto row = std::move(peer.native_controls.front());
        peer.native_controls.pop_front();
        peer.native_control_bytes -= row.wire.capacity() + 1;
        const std::string_view wire{row.wire};
        std::string error;
        bool valid = false;
        if (wire.starts_with("RNVI")) {
            ViewInterestMessage request;
            valid = decode_view_interests(std::span{&wire, 1}, std::span{&request, 1}, error);
            if (valid) { process_interest(transport, index, request); }
        } else if (wire.starts_with("RNWT")) {
            ViewTransferMessage request;
            valid = decode_view_transfers(std::span{&wire, 1}, std::span{&request, 1}, error);
            if (valid) { process_view_request(transport, peer, request, stats); }
        } else {
            BrowserMessage request;
            valid = decode_browser_messages(std::span{&wire, 1}, std::span{&request, 1});
            if (valid) { valid = process_catalog_view(transport, index, request); }
        }
        if (!valid) {
            disconnect(transport, peer, "Invalid deferred native control");
            ++stats.rejected;
        }
    }
}

void send_status(Transport& transport, Connection& connection, Status status)
{
    const std::array input{status};
    std::array<std::string, 1> output;
    encode_statuses(input, output);
    send(transport, connection, output[0]);
}

bool send_broker_messages(Transport& transport, std::span<const BrokerMessage> input)
{
    std::vector<std::string> encoded(input.size());
    if (!encode_broker_messages(input, encoded)) { return false; }
    for (const auto& message : encoded) {
        const std::array writes{detail::NetworkSend{transport.broker_connection, message}};
        std::array<bool, 1> sent{};
        detail::send_network_messages(*transport.sockets, writes, sent);
        if (!sent[0]) { return false; }
    }
    return true;
}

// Authentication cutout: call only after admission policy and the session grant are
// accepted. All admission mechanisms release the same dependency-first handshake.
// One completion belongs to one connection; broker reply batches reuse this path.
void complete_admission(Transport& transport, Connection& connection,
    uint32_t session)
{
    connection.session_index = session;
    connection.grant_generation = transport.world->sessions[session].generation;
    transport.connected_sessions[session] = true;
    if (transport.sim_runtime && session < transport.sim_runtime->sessions.size()) {
        transport.sim_runtime->sessions[session].role = connection.role;
    }
    send(transport, connection, transport.dependency_message);
}

void accept_redemptions(Transport& transport, std::span<const BrokerReply> replies)
{
    for (const auto& reply : replies) {
        if (reply.kind == BrokerReplyKind::registered) {
            if (transport.broker_ready || reply.status != Status::ok || reply.world != transport.world->incarnation) {
                transport.broker_failed = true;
            } else {
                transport.broker_ready = true;
            }
            continue;
        }
        if (reply.kind != BrokerReplyKind::redeemed || !transport.broker_ready) {
            transport.broker_failed = true;
            continue;
        }
        for (auto& connection : transport.connections) {
            if (connection.closed || connection.admission_attempt != reply.attempt || connection.session_index != UINT32_MAX) { continue; }
            Status status = reply.status;
            uint32_t session = UINT32_MAX;
            if (status == Status::ok && reply.world != transport.world->incarnation) { status = Status::wrong_world; }
            if (status == Status::ok) {
                for (const auto& peer : transport.connections) {
                    if (!peer.closed && peer.session_index != UINT32_MAX && peer.player == reply.player) {
                        status = Status::invalid_session;
                    }
                }
                for (uint32_t i = 0; i < transport.connected_sessions.size(); ++i) {
                    if (!transport.connected_sessions[i]) {
                        session = i;
                        break;
                    }
                }
                if (session == UINT32_MAX) { status = Status::capacity; }
            }
            if (status == Status::ok) {
                const std::array sessions{session};
                std::array<Status, 1> results{};
                advance_session_generations(*transport.world, sessions, results);
                status = results[0];
            }
            if (status == Status::ok) {
                connection.player = reply.player;
                complete_admission(transport, connection, session);
            } else {
                send_status(transport, connection, status);
                disconnect(transport, connection, "Admission rejected", true);
            }
            break;
        }
    }
}

// Current development admission uses local tokens or broker tickets. Future
// authentication can replace this stage without changing resource loading.
void begin_admission(Transport& transport, Connection& connection,
    const AccessToken& token, bool requested_dm_role, TransportStats& stats)
{
    auto& world = *transport.world;
    if (connection.session_index != UINT32_MAX || connection.admission_attempt != 0) {
        send_status(transport, connection, Status::invalid_input);
        ++stats.rejected;
        return;
    }
    if (requested_dm_role) {
        const bool dm_allowed = transport.run_mode != RunMode::edit_workspace
            && transport.sim_runtime != nullptr
            && transport.broker_connection == k_HSteamNetConnection_Invalid;
        if (!dm_allowed) {
            send_status(transport, connection, Status::forbidden);
            disconnect(transport, connection, "DM role requires local simulation mode", true);
            ++stats.rejected;
            return;
        }
        connection.role = SimSessionRole::dm;
    } else {
        connection.role = SimSessionRole::player;
    }
    if (transport.broker_connection != k_HSteamNetConnection_Invalid) {
        if (!transport.broker_ready || transport.next_admission_attempt == UINT64_MAX) {
            send_status(transport, connection, Status::unavailable);
            return;
        }
        connection.admission_attempt = transport.next_admission_attempt++;
        const std::array requests{BrokerMessage{.kind = BrokerMessageKind::redeem,
            .token = token,
            .attempt = connection.admission_attempt}};
        if (!send_broker_messages(transport, requests)) { transport.broker_failed = true; }
        return;
    }
    if (uses_owner_token(transport)) {
        const auto free = std::ranges::find(transport.connected_sessions, uint8_t{0});
        if (free == transport.connected_sessions.end()
            || (!transport.bypass_authentication && !detail::constant_time_equal(token, transport.owner_token))) {
            disconnect(transport, connection, "Access denied");
            ++stats.rejected;
            return;
        }
        const auto session = static_cast<uint32_t>(free - transport.connected_sessions.begin());
        const std::array sessions{session};
        std::array<Status, 1> results{};
        advance_session_generations(world, sessions, results);
        if (results[0] != Status::ok) {
            disconnect(transport, connection, "Session grant unavailable");
            ++stats.rejected;
            return;
        }
        complete_admission(transport, connection, session);
        return;
    }
    uint32_t granted = UINT32_MAX;
    for (uint32_t i = 0; i < transport.credentials.size(); ++i) {
        if (detail::constant_time_equal(token, transport.credentials[i])) { granted = i; }
    }
    if (granted == UINT32_MAX || transport.connected_sessions[granted]) {
        disconnect(transport, connection, "Access denied");
        ++stats.rejected;
        return;
    }
    const std::array sessions{granted};
    std::array<Status, 1> results{};
    if (!advance_session_generations(world, sessions, results) || results[0] != Status::ok) {
        disconnect(transport, connection, "Session grant unavailable");
        ++stats.rejected;
        return;
    }
    complete_admission(transport, connection, granted);
    return;
}

void process(Transport& transport, Connection& connection, const ClientMessage& message, TransportStats& stats)
{
    auto& world = *transport.world;
    if (message.kind == MessageKind::hello) {
        begin_admission(transport, connection, message.token, message.requested_dm_role, stats);
        return;
    }
    if (connection.session_index == UINT32_MAX) {
        disconnect(transport, connection, "Authentication required");
        ++stats.rejected;
        return;
    }
    if (message.kind == MessageKind::dependencies_ready) {
        if (message.world != world.incarnation || connection.dependencies_ready) {
            send_status(transport, connection,
                message.world != world.incarnation ? Status::wrong_world : Status::invalid_input);
            ++stats.rejected;
            return;
        }
        connection.dependencies_ready = true;
        if (transport.sim_runtime) {
            if (transport.browser) {
                connection.browser_sent_revision = transport.browser->content_revision;
                connection.browser_acked_revision = transport.browser->content_revision;
            }
            if (connection.session_index < transport.sim_runtime->sessions.size()) {
                transport.sim_runtime->sessions[connection.session_index].role = connection.role;
            }
            ObjectHandle bound_actor{};
            AreaInstanceId bound_area{};
            std::string join_error;
            const bool bound = bind_sim_session_on_join(
                *transport.sim_runtime, connection.session_index, bound_actor, bound_area, join_error);
            const SimSessionRole active_role = (connection.session_index < transport.sim_runtime->sessions.size())
                ? transport.sim_runtime->sessions[connection.session_index].role
                : connection.role;
            const auto& module_time = transport.sim_runtime->module_time;
            const uint64_t ticks_per_second = transport.sim_runtime->world.clock.ticks_per_second > 0
                ? transport.sim_runtime->world.clock.ticks_per_second
                : sim_default_ticks_per_second;
            nlohmann::json ready{
                {"version", protocol_version},
                {"kind", "session_ready"},
                {"world", std::to_string(world.incarnation)},
                {"run_mode", run_mode_name(transport.run_mode)},
                {"role", active_role == SimSessionRole::dm ? "dm" : "player"},
                {"module_time",
                    {
                        {"start_hour", module_time.start_hour},
                        {"dawn_hour", module_time.dawn_hour},
                        {"dusk_hour", module_time.dusk_hour},
                        {"minutes_per_hour", module_time.minutes_per_hour},
                        {"ticks_per_second", ticks_per_second},
                    }},
            };
            if (transport.catalog_views && transport.browser) {
                ready["catalog_generation"] = transport.browser->generation;
            }
            if (bound) {
                ready["actor"] = std::to_string(bound_actor.to_ull());
                if (const auto* area = find_sim_area(transport.sim_runtime->world, bound_area)) {
                    ready["area"] = std::to_string(area->area_handle.to_ull());
                    if (!area->template_resref.empty()) {
                        ready["area_resref"] = std::string{area->template_resref.view()};
                    }
                    uint32_t doc_id = 0u;
                    if (transport.catalog_views) {
                        doc_id = find_catalog_area_document(*transport.catalog_views, area->area_handle);
                    }
                    if (doc_id == 0u && area->instance_id.slot < transport.sim_runtime->area_document_ids.size()) {
                        doc_id = transport.sim_runtime->area_document_ids[area->instance_id.slot];
                    }
                    if (doc_id != 0u) {
                        ready["area_document_id"] = doc_id;
                    }
                }
            }
            constexpr size_t sim_dm_areas_chunk_limit = 64;
            std::vector<nlohmann::json> extra_dm_chunks;
            if (active_role == SimSessionRole::dm) {
                std::vector<nlohmann::json> all_areas;
                all_areas.reserve(transport.sim_runtime->world.areas.size());
                for (const auto& area : transport.sim_runtime->world.areas) {
                    if (!area.occupied) {
                        continue;
                    }
                    uint32_t doc_id = 0u;
                    if (transport.catalog_views) {
                        doc_id = find_catalog_area_document(*transport.catalog_views, area.area_handle);
                    }
                    if (doc_id == 0u && area.instance_id.slot < transport.sim_runtime->area_document_ids.size()) {
                        doc_id = transport.sim_runtime->area_document_ids[area.instance_id.slot];
                    }
                    std::string area_name;
                    if (const auto* area_obj = kernel::objects().get<nw::Area>(area.area_handle)) {
                        area_name = kernel::strings().get(area_obj->name);
                    }
                    if (area_name.empty() && transport.browser && doc_id > 0u
                        && doc_id <= transport.browser->resources.size()) {
                        area_name = transport.browser->resources[doc_id - 1u].name;
                    }
                    std::replace_if(area_name.begin(), area_name.end(), [](unsigned char c) { return c < 32 || c == 127; }, ' ');
                    if (area_name.size() > 128u) {
                        size_t end = 128u;
                        while (end > 0u && (static_cast<unsigned char>(area_name[end]) & 0xc0u) == 0x80u) {
                            --end;
                        }
                        area_name.resize(end);
                    }
                    nlohmann::json entry{
                        {"area_slot", static_cast<uint32_t>(area.instance_id.slot)},
                        {"area_handle", area.area_handle.to_ull()},
                        {"area_resref", std::string{area.template_resref.view()}},
                        {"area_document_id", doc_id},
                    };
                    if (!area_name.empty()) {
                        entry["area_name"] = std::move(area_name);
                    }
                    all_areas.push_back(std::move(entry));
                }
                const size_t total_areas = all_areas.size();
                const size_t first_count = std::min(total_areas, sim_dm_areas_chunk_limit);
                nlohmann::json first_areas = nlohmann::json::array();
                for (size_t i = 0; i < first_count; ++i) {
                    first_areas.push_back(std::move(all_areas[i]));
                }
                ready["areas"] = std::move(first_areas);

                for (size_t offset = first_count; offset < total_areas; offset += sim_dm_areas_chunk_limit) {
                    const size_t end = std::min(offset + sim_dm_areas_chunk_limit, total_areas);
                    nlohmann::json chunk_areas = nlohmann::json::array();
                    for (size_t i = offset; i < end; ++i) {
                        chunk_areas.push_back(std::move(all_areas[i]));
                    }
                    extra_dm_chunks.push_back(nlohmann::json{
                        {"version", protocol_version},
                        {"kind", "dm_areas_chunk"},
                        {"world", std::to_string(world.incarnation)},
                        {"offset", offset},
                        {"total", total_areas},
                        {"areas", std::move(chunk_areas)},
                    });
                }
            }
            std::string ready_wire;
            if (detail::write(ready, ready_wire)) {
                send(transport, connection, ready_wire);
            } else {
                LOG_F(ERROR, "Failed to encode live session_ready payload (exceeded message size limit)");
            }
            for (const auto& chunk : extra_dm_chunks) {
                std::string chunk_wire;
                if (detail::write(chunk, chunk_wire)) {
                    send(transport, connection, chunk_wire);
                } else {
                    LOG_F(ERROR, "Failed to encode dm_areas_chunk payload (exceeded message size limit)");
                }
            }
        } else if (transport.browser) {
            connection.browser_sent_revision = transport.browser->content_revision;
            connection.browser_acked_revision = transport.browser->content_revision;
            const std::array ready{BrowserMessage{.kind = BrowserMessageKind::ready,
                .world = world.incarnation,
                .generation = transport.browser->generation,
                .total = static_cast<uint32_t>(transport.browser->resources.size()),
                .content_revision = transport.browser->content_revision}};
            std::array<std::string, 1> encoded;
            if (encode_browser_messages(ready, encoded)) { send(transport, connection, encoded[0]); }
        }
        return;
    }
}

WorkspaceContext workspace_context(const Transport& transport, const Connection& connection)
{
    auto context = transport.workspace_context;
    context.grant_generation = connection.grant_generation;
    return context;
}

void process_workspace(Transport& transport, Connection& connection, const WorkspaceClientMessage& message, TransportStats& stats)
{
    const auto reject = [&](Status status) {
        send_status(transport, connection, status);
        ++stats.rejected;
    };
    if (connection.session_index == UINT32_MAX) {
        disconnect(transport, connection, "Authentication required");
        ++stats.rejected;
        return;
    }
    if (!connection.dependencies_ready) { return reject(Status::unavailable); }
    if (!transport.workspace) {
        const auto* request = std::get_if<WorkspaceStreamMessage>(&message);
        if (transport.toolset_text_authoring && request && request->kind == WorkspaceStreamKind::discover) {
            connection.workspace_discover_pending = true;
            return;
        }
        return reject(Status::unavailable);
    }
    auto& store = *transport.workspace;
    const auto context = workspace_context(transport, connection);
    std::array<std::string, 1> encoded;
    std::string diagnostic;
    if (const auto* request = std::get_if<WorkspaceStreamMessage>(&message)) {
        if (request->kind == WorkspaceStreamKind::discover) {
            const bool typed = transport.authoring && transport.authoring->ready() && !transport.authoring->fenced();
            const WorkspaceReady ready{context, typed, 0, store.commit_sequence(), store.files_sequence(), typed ? 1u : 0u};
            if (!encode_workspace_readiness(std::span{&ready, 1}, encoded)) { return reject(Status::unavailable); }
        } else {
            if (request->context != context) { return reject(Status::stale_grant); }
            WorkspaceStreamMessage reply;
            reply.context = context;
            reply.kind = request->kind == WorkspaceStreamKind::open ? WorkspaceStreamKind::opened : WorkspaceStreamKind::resumed;
            reply.stream = request->stream;
            if (connection.workspace_stream) {
                reply.status = WorkspaceStreamStatus::busy;
            } else {
                const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
                if (request->kind == WorkspaceStreamKind::open) {
                    const WorkspaceStreamGrant grant{"local-owner", now};
                    WorkspaceStream stream;
                    if (store.create_streams(std::span{&grant, 1}, std::span{&stream, 1}, diagnostic)) {
                        reply.stream = stream.number;
                        reply.secret = std::move(stream.secret);
                    } else {
                        reply.status = WorkspaceStreamStatus::unavailable;
                    }
                } else if (!store.resume_stream(request->stream, request->secret, "local-owner", now, diagnostic)) {
                    reply.status = store.fenced() ? WorkspaceStreamStatus::unavailable : WorkspaceStreamStatus::denied;
                } else if (std::ranges::any_of(transport.connections, [&](const auto& peer) { return !peer.closed && peer.workspace_stream == request->stream; })) {
                    reply.status = WorkspaceStreamStatus::busy;
                }
            }
            if (reply.status == WorkspaceStreamStatus::ok) {
                connection.workspace_stream = reply.stream;
            } else {
                ++stats.rejected;
            }
            if (!encode_workspace_streams(std::span{&reply, 1}, encoded)) { return reject(Status::unavailable); }
        }
    } else if (const auto* acknowledgment = std::get_if<WorkspaceOutcomeAcknowledgment>(&message)) {
        if (!connection.workspace_stream || acknowledgment->store_token != context.store_token
            || acknowledgment->applied.stream != connection.workspace_stream) { return reject(Status::forbidden); }
        if (!store.acknowledge_outcomes(std::span{&acknowledgment->applied, 1}, diagnostic)) { return reject(Status::rejected); }
        if (!encode_workspace_acknowledgments({acknowledgment, 1}, encoded)) { return reject(Status::unavailable); }
        send(transport, connection, encoded[0]);
        return;
    } else if (const auto* lifecycle = std::get_if<WorkspaceLifecycleRequest>(&message)) {
        if (!transport.toolset_text_authoring || !transport.authoring || !transport.authoring->ready()
            || transport.authoring->fenced() || !transport.browser) {
            return reject(Status::forbidden);
        }
        WorkspaceLifecycleReply reply;
        if (!execute_workspace_lifecycles(*transport.authoring, {lifecycle, 1}, {&reply, 1}, diagnostic)) {
            reply = {};
            reply.request = lifecycle->request;
            reply.world = transport.browser->world;
            reply.catalog_generation = transport.browser->generation;
            reply.content_revision = transport.browser->content_revision;
            reply.kind = lifecycle->kind;
            reply.ok = false;
            reply.diagnostic = diagnostic.empty() ? "Lifecycle execution failed" : diagnostic;
        }
        if (!encode_workspace_lifecycle_replies({&reply, 1}, encoded)) { return reject(Status::unavailable); }
        send(transport, connection, encoded[0]);
        return;
    } else {
        WorkspaceRequest key;
        if (const auto* query = std::get_if<WorkspaceRequest>(&message)) {
            key = *query;
        } else {
            const auto& edit = std::get<WorkspaceEditRequest>(message);
            if (!identify_workspace_requests(std::span{&edit, 1}, std::span{&key, 1})) { return reject(Status::invalid_input); }
        }
        if (!connection.workspace_stream || key.store_token != context.store_token
            || key.stream != connection.workspace_stream) { return reject(Status::forbidden); }
        WorkspaceOutcomeReply reply{key, {}};
        if (!store.query_outcomes(std::span{&key, 1}, std::span{&reply.outcome, 1}, diagnostic)) { return reject(Status::rejected); }
        // Exact retained outcomes precede origin-incarnation/native validation.
        // New operations are not enabled until the property authority gate.
        if (std::holds_alternative<WorkspaceEditRequest>(message) && reply.outcome.status == WorkspaceOutcomeStatus::not_committed) { return reject(Status::forbidden); }
        if (!encode_workspace_outcomes(std::span{&reply, 1}, encoded)) { return reject(Status::unavailable); }
    }
    send(transport, connection, encoded[0]);
}

// Placement authority follows installed inventory pages or store inventory lists, never guessed descendants.
bool toolset_placement_scope(const Transport& transport, const Connection& connection, InventoryPlacementTarget target, bool allow_owner_page = false)
{
    if (!transport.view_authority) { return false; }
    const auto caps = connection.subscriptions.grant.capabilities;
    const auto& authority = *transport.view_authority;
    const auto& rows = connection.subscriptions.rows;
    for (const auto& source : rows) {
        const auto* page = &source;
        auto item = target.item;
        for (size_t depth = 0; depth < view_interest_limit; ++depth) {
            const bool is_inv_page = page->accepted.key.kind == ViewKind::inventory_pages && (caps & read_inventory_views);
            const bool is_store_list = depth == 0 && page->accepted.key.kind == ViewKind::lists
                && (caps & read_list_views)
                && std::ranges::any_of(page->accepted.lists, [](const auto& sel) {
                       return sel.surface == ObjectListSurface::store_inventory;
                   });
            if (page->phase != ViewInterestPhase::live || (!is_inv_page && !is_store_list)
                || page->root >= authority.roots.size()) { break; }
            const auto& root = authority.roots[page->root];
            const auto& context = page->accepted.key.context;
            if (root.sequence != authority.sequence || context.world != authority.world
                || context.sequence < root.changed_sequence || context.sequence > authority.sequence
                || !toolset_authoring_scope(transport, connection, root.source.object)) { break; }
            const auto member = std::ranges::find(page->inventory_members, item, &ViewInventoryMember::item);
            if (member == page->inventory_members.end() || (depth == 0 && member->parent != target.owner)) {
                // Allow owner-level authorization when the client has a live inventory page or store list for target.owner
                // (e.g. placing a .uti resource or undoing a displacement/container change on the same owner).
                if (depth == 0 && allow_owner_page
                    && std::ranges::any_of(page->observed, [&](ObjectHandle observed) { return observed == target.owner; })
                    && toolset_authoring_scope(transport, connection, target.owner)) {
                    return true;
                }
                break;
            }
            if (toolset_authoring_scope(transport, connection, member->parent)) { return true; }
            if (!is_inv_page) { break; }
            item = member->parent;
            const auto parent = std::ranges::find_if(rows, [&](const auto& candidate) {
                return page->inventory_parent && page->inventory_parent < context.subscription
                    && candidate.accepted.key.context.subscription == page->inventory_parent
                    && candidate.root == page->root;
            });
            if (parent == rows.end()) { break; }
            page = &*parent;
        }
    }
    return false;
}

void process_capture(Transport& transport, Connection& connection, const WorkspaceCaptureQuery& query, TransportStats& stats)
{
    if (connection.session_index == UINT32_MAX) {
        disconnect(transport, connection, "Authentication required");
        ++stats.rejected;
        return;
    }
    WorkspaceCaptureReply reply;
    reply.request = query.request;
    const auto respond = [&](WorkspaceCaptureStatus status) {
        reply.status = status;
        if (status != WorkspaceCaptureStatus::ready) {
            reply.assignments = {};
            reply.removals.clear();
        }
        reply.assignments.propsets.world = query.world;
        reply.assignments.propsets.generation = query.generation;
        std::string encoded, error;
        if (!encode_workspace_capture_replies({&reply, 1}, {&encoded, 1}, error)) {
            reply.status = WorkspaceCaptureStatus::unavailable;
            reply.assignments = {};
            reply.removals.clear();
            reply.assignments.propsets.world = query.world;
            reply.assignments.propsets.generation = query.generation;
            if (!encode_workspace_capture_replies({&reply, 1}, {&encoded, 1}, error)) {
                disconnect(transport, connection, "Cannot encode capture response");
                ++stats.rejected;
                return;
            }
        }
        if (reply.status != WorkspaceCaptureStatus::ready) { ++stats.rejected; }
        send(transport, connection, encoded);
    };
    if (!connection.dependencies_ready || !transport.authoring || !transport.workspace) { return respond(WorkspaceCaptureStatus::unavailable); }
    const auto& granted = connection.authoring_fields;
    const bool local_text = transport.toolset_text_authoring;
    if (!connection.workspace_stream || (local_text ? query.world != transport.view_authority->world || query.generation != transport.view_authority->text_bindings.generation() : granted.world != query.world || granted.generation != query.generation)) {
        return respond(WorkspaceCaptureStatus::denied);
    }
    if (!query.preview_sources.empty()) {
        if (!local_text || !toolset_authoring_scope(transport, connection, query.preview_area)
            || (connection.subscriptions.grant.capabilities & (read_area_views | read_toolset_views)) != (read_area_views | read_toolset_views)
            || query.request <= connection.last_placement_request) {
            return respond(WorkspaceCaptureStatus::denied);
        }
        if (!vacant_view_send(connection) || browser_publication_pending(transport)) {
            return respond(WorkspaceCaptureStatus::unavailable);
        }
        std::string error;
        try {
            std::array<Resource, browser_request_limit> resources;
            for (size_t i = 0; i < query.preview_sources.size(); ++i) {
                resources[i] = {Resref{query.preview_sources[i].name}, static_cast<ResourceType::type>(query.preview_sources[i].type)};
            }
            WorkspacePlacementPreview preview;
            preview.request = query.request;
            preview.area = query.preview_area;
            ObjectVisualSnapshot projected;
            projected.context = {query.world, query.request, transport.view_authority->sequence};
            projected.scope = query.preview_area;
            if (!prepare_workspace_blueprint_previews(*transport.authoring, query.preview_area,
                    std::span{resources}.first(query.preview_sources.size()), preview.objects, preview.sources, projected.view, error)) {
                VLOG_F(1, "[server/placement] capture request={}: {}", query.request, error);
                return respond(WorkspaceCaptureStatus::unavailable);
            }
            ViewSnapshot snapshot = std::move(projected);
            ViewSendState staged;
            if (!prepare_view_sends({&snapshot, 1}, {&staged, 1}, detail::network_time_ms(), error)) { return respond(WorkspaceCaptureStatus::unavailable); }
            size_t bytes = staged.bytes.capacity() + 1;
            for (const auto& peer : transport.connections) {
                bytes += peer_view_send_bytes(peer);
            }
            if (bytes > transport_view_bytes_limit) { return respond(WorkspaceCaptureStatus::unavailable); }
            WorkspaceCaptureReply ready;
            ready.request = query.request;
            ready.status = WorkspaceCaptureStatus::ready;
            ready.assignments.propsets.world = query.world;
            ready.assignments.propsets.generation = query.generation;
            ready.preview_area = query.preview_area;
            ready.preview_sequence = staged.begin.key.context.sequence;
            std::string ready_wire, begin_wire;
            if (!encode_workspace_capture_replies({&ready, 1}, {&ready_wire, 1}, error)
                || !encode_view_transfers({&staged.begin, 1}, {&begin_wire, 1}, error)) { return respond(WorkspaceCaptureStatus::unavailable); }
            const auto peer = static_cast<uint32_t>(&connection - transport.connections.data());
            if (!retain_transport_placement_previews(transport, {&peer, 1}, {&preview, 1}, detail::network_time_ms(), error)) {
                VLOG_F(1, "[server/placement] retain request={}: {}", query.request, error);
                return respond(WorkspaceCaptureStatus::unavailable);
            }
            staged.window_bytes = connection.view_transfer_window;
            *vacant_view_send(connection) = std::move(staged);
            if (send(transport, connection, ready_wire) && send(transport, connection, begin_wire)) {
                pump_view_send(transport, connection);
            }
            return;
        } catch (const std::exception& ex) {
            VLOG_F(1, "[server/placement] capture request={}: {}", query.request, error_with_context(ex.what()));
            return respond(WorkspaceCaptureStatus::unavailable);
        }
    }
    if (!query.removals.empty()) {
        for (const auto& row : query.removals) {
            if (local_text ? !toolset_authoring_scope(transport, connection, row.area)
                        || !toolset_authoring_scope(transport, connection, row.object, true)
                           : !std::ranges::binary_search(granted.removals, row)) {
                return respond(WorkspaceCaptureStatus::denied);
            }
        }
        WorkspaceAuthoringGrant selected{connection.workspace_stream, query.world, query.generation};
        selected.removals = local_text ? std::span{query.removals} : std::span{granted.removals};
        std::string error;
        if (!capture_workspace_removals(*transport.authoring, selected, query.removals, reply.removals, error)) {
            VLOG_F(1, "[server/authoring] removal capture request={}: {}", query.request, error);
            return respond(WorkspaceCaptureStatus::unavailable);
        }
        if (local_text && query.tiles.empty()) {
            WorkspacePeerFields next;
            next.world = query.world;
            next.generation = query.generation;
            next.removals = query.removals;
            connection.authoring_fields = std::move(next);
        }
        if (query.tiles.empty()) { return respond(WorkspaceCaptureStatus::ready); }
    }
    for (const auto& row : query.arrays) {
        if (local_text ? !toolset_authoring_scope(transport, connection, row.owner)
                       : !std::ranges::binary_search(granted.arrays, row)) { return respond(WorkspaceCaptureStatus::denied); }
    }
    for (const auto& row : query.records) {
        if (local_text ? !toolset_authoring_scope(transport, connection, row.owner)
                       : !std::ranges::binary_search(granted.records, row)) { return respond(WorkspaceCaptureStatus::denied); }
    }
    for (const auto selections : {std::span{query.primitives}, std::span{query.dependencies}}) {
        for (const auto& row : selections) {
            const bool allowed = local_text ? toolset_authoring_scope(transport, connection, row.target.owner) : std::ranges::any_of(granted.primitives, [&](const auto& field) {
                return row.target == field.target && row.first >= field.first && row.first - field.first <= field.count
                    && row.count <= field.count - (row.first - field.first);
            });
            if (!allowed) { return respond(WorkspaceCaptureStatus::denied); }
        }
    }
    for (const auto& row : query.spatial) {
        if (local_text ? !toolset_authoring_scope(transport, connection, row.owner, true) : std::ranges::find(granted.spatial, row) == granted.spatial.end()) { return respond(WorkspaceCaptureStatus::denied); }
    }
    for (const auto owner : query.spawns) {
        if (local_text ? !toolset_authoring_scope(transport, connection, owner, true)
                       : std::ranges::find(granted.spawns, owner) == granted.spawns.end()) { return respond(WorkspaceCaptureStatus::denied); }
    }
    for (const auto& row : query.variables) {
        if (local_text ? !toolset_authoring_scope(transport, connection, row.owner)
                       : std::ranges::find(granted.variables, row) == granted.variables.end()) { return respond(WorkspaceCaptureStatus::denied); }
    }
    for (const auto& row : query.placements) {
        if (local_text ? !toolset_placement_scope(transport, connection, row)
                       : std::ranges::find(granted.placements, row) == granted.placements.end()) { return respond(WorkspaceCaptureStatus::denied); }
    }
    for (const auto& row : query.tiles) {
        if (local_text ? !toolset_authoring_scope(transport, connection, row.owner)
                       : !std::ranges::binary_search(granted.tiles, row)) { return respond(WorkspaceCaptureStatus::denied); }
    }
    std::array<TextFieldSelection, object_locstring_batch_limit> selections;
    const auto definitions = transport.view_authority->text_bindings.fields();
    for (size_t i = 0; i < query.texts.size(); ++i) {
        const auto& row = query.texts[i];
        const auto found = std::ranges::lower_bound(definitions, row.field, {}, &TextFieldDescription::name);
        if (found == definitions.end() || found->name != row.field) { return respond(WorkspaceCaptureStatus::denied); }
        selections[i] = {row.owner, uint32_t(found - definitions.begin() + 1), row.translation};
        if (local_text ? !toolset_authoring_scope(transport, connection, row.owner)
                       : std::ranges::find(granted.texts, selections[i]) == granted.texts.end()) { return respond(WorkspaceCaptureStatus::denied); }
    }
    auto variables = query.variables;
    if (!query.variable_new_names.empty()) {
        std::vector<ScalarVariableTarget> requested, resolved;
        requested.reserve(variables.size());
        for (size_t i = 0; i < variables.size(); ++i) {
            if (query.variable_new_names[i]) { requested.push_back(variables[i]); }
        }
        resolved.resize(requested.size());
        std::string error;
        if (!resolve_workspace_variable_targets(requested, resolved, error)) {
            VLOG_F(1, "[server/authoring] capture request={}: {}", query.request, error);
            return respond(WorkspaceCaptureStatus::unavailable);
        }
        size_t next = 0;
        for (size_t i = 0; i < variables.size(); ++i) {
            if (!query.variable_new_names[i]) { continue; }
            if (!local_text && std::ranges::find(granted.variables, resolved[next]) == granted.variables.end()) {
                return respond(WorkspaceCaptureStatus::denied);
            }
            variables[i] = std::move(resolved[next++]);
        }
    }
    if (local_text) {
        const auto index = static_cast<uint32_t>(&connection - transport.connections.data());
        std::array<ObjectSpatialTarget, object_spatial_slots_limit> spatial;
        std::ranges::copy(query.spatial, spatial.begin());
        auto spatial_grants = std::span{spatial}.first(query.spatial.size());
        std::ranges::sort(spatial_grants);
        std::array<ObjectHandle, object_spawn_owners_limit> spawns;
        std::ranges::copy(query.spawns, spawns.begin());
        auto spawn_grants = std::span{spawns}.first(query.spawns.size());
        std::ranges::sort(spawn_grants);
        auto sorted_texts = selections;
        auto text_grants = std::span{sorted_texts}.first(query.texts.size());
        std::ranges::sort(text_grants);
        auto variable_grants = variables;
        std::ranges::sort(variable_grants);
        auto placement_grants = query.placements;
        std::ranges::sort(placement_grants);
        auto record_grants = query.records;
        std::ranges::sort(record_grants);
        auto array_grants = query.arrays;
        std::ranges::sort(array_grants);
        auto primitive_grants = query.primitives;
        primitive_grants.insert(primitive_grants.end(), query.dependencies.begin(), query.dependencies.end());
        std::ranges::sort(primitive_grants, {}, [](const auto& row) { return std::tie(row.target, row.first); });
        WorkspaceAuthoringGrant selected{connection.workspace_stream, query.world, query.generation, primitive_grants, text_grants, spatial_grants, spawn_grants, variable_grants, placement_grants, query.tiles, query.removals};
        selected.arrays = array_grants;
        selected.records = record_grants;
        std::string error;
        if (!query.removals.empty() && !capture_workspace_assignments(*transport.authoring, selected, query.primitives, std::span{selections}.first(query.texts.size()), reply.assignments, error, query.spatial, query.spawns, variables, query.placements, query.tiles, query.tile_grids, query.arrays, query.dependencies, query.records)) {
            return respond(WorkspaceCaptureStatus::unavailable);
        }
        if (!grant_transport_authoring(transport, {&index, 1}, {&selected, 1}, error)) {
            LOG_F(WARNING, "[server/authoring] capture request={} grant failed: {}", query.request, error);
            return respond(WorkspaceCaptureStatus::denied);
        }
    }
    WorkspaceAuthoringGrant grant{connection.workspace_stream, granted.world, granted.generation, granted.primitives, granted.texts, granted.spatial, granted.spawns, granted.variables, granted.placements, granted.tiles};
    grant.arrays = granted.arrays;
    grant.records = granted.records;
    std::string error;
    if ((!local_text || query.removals.empty()) && !capture_workspace_assignments(*transport.authoring, grant, query.primitives, std::span{selections}.first(query.texts.size()), reply.assignments, error, query.spatial, query.spawns, variables, query.placements, query.tiles, query.tile_grids, query.arrays, query.dependencies, query.records)) {
        VLOG_F(1, "[server/authoring] capture request={}: {}", query.request, error);
        return respond(WorkspaceCaptureStatus::unavailable);
    }
    respond(WorkspaceCaptureStatus::ready);
}

void process_intent(Transport& transport, Connection& connection, const WorkspaceIntent& intent, TransportStats& stats)
{
    const auto reject = [&](Status status) {
        send_status(transport, connection, status);
        ++stats.rejected;
    };
    if (connection.session_index == UINT32_MAX) {
        disconnect(transport, connection, "Authentication required");
        ++stats.rejected;
        return;
    }
    if (!connection.dependencies_ready || !transport.workspace || !transport.authoring) { return reject(Status::unavailable); }
    if (!connection.workspace_stream || intent.stream != connection.workspace_stream
        || intent.store_token != transport.workspace_context.store_token) { return reject(Status::forbidden); }
    WorkspaceRequest key;
    std::string error;
    if (!identify_workspace_intents({&intent, 1}, {&key, 1}, error)) { return reject(Status::invalid_input); }
    const auto& fields = connection.authoring_fields;
    WorkspaceAuthoringGrant grant{connection.workspace_stream, fields.world, fields.generation, fields.primitives, fields.texts, fields.spatial, fields.spawns, fields.variables, fields.placements, fields.tiles, fields.removals};
    grant.arrays = fields.arrays;
    grant.records = fields.records;
    std::array<PropsetGrantedField, smalls::propset_snapshot_fields_limit> compensation_arrays;
    std::array<PropsetGrantedField, smalls::record_snapshot_batch_limit> compensation_records;
    std::array<ObjectSpatialTarget, object_spatial_slots_limit> compensation_spatial;
    std::array<ObjectHandle, object_spawn_owners_limit> compensation_spawns;
    std::vector<ScalarVariableTarget> compensation_variables;
    std::vector<TileFieldTarget> compensation_tiles;
    std::vector<WorkspaceAreaMemberGrant> compensation_members;
    std::array<InventoryPlacementTarget, inventory_placement_rows_limit> compensation_placements;
    std::array<TextFieldSelection, object_locstring_batch_limit> compensation_fields;
    std::array<PropsetRequestedField, smalls::propset_snapshot_fields_limit> compensation_primitives;
    if (transport.toolset_text_authoring && intent.kind == WorkspaceIntentKind::equip_items && transport.view_authority) {
        const auto& authority = *transport.view_authority;
        grant = {connection.workspace_stream, authority.world, authority.text_bindings.generation()};
        size_t count = 0;
        bool allowed = !intent.equipment.empty();
        for (const auto& action : intent.equipment) {
            const InventoryPlacementTarget primary{action.creature, action.item};
            if (!toolset_placement_scope(transport, connection, primary) || count >= compensation_placements.size()) {
                allowed = false;
                break;
            }
            compensation_placements[count++] = primary;
            if (action.expected_equipped != ObjectHandle{} && action.expected_equipped != action.item) {
                const InventoryPlacementTarget displaced{action.creature, action.expected_equipped};
                if (!toolset_placement_scope(transport, connection, displaced) || count >= compensation_placements.size()) {
                    allowed = false;
                    break;
                }
                compensation_placements[count++] = displaced;
            }
        }
        if (allowed) {
            auto selected = std::span{compensation_placements}.first(count);
            std::ranges::sort(selected);
            const auto end = std::unique(selected.begin(), selected.end());
            grant.placements = std::span{compensation_placements}.first(static_cast<size_t>(end - selected.begin()));
        }
    } else if (transport.toolset_text_authoring && intent.kind == WorkspaceIntentKind::remove_container_items && transport.view_authority) {
        const auto& authority = *transport.view_authority;
        grant = {connection.workspace_stream, authority.world, authority.text_bindings.generation()};
        bool allowed = !intent.container_removals.empty();
        for (const auto& row : intent.container_removals) {
            if (!toolset_placement_scope(transport, connection, {row.owner, row.item})) {
                allowed = false;
                break;
            }
            compensation_members.push_back({row.owner, row.item});
        }
        if (allowed) {
            std::ranges::sort(compensation_members);
            compensation_members.erase(std::unique(compensation_members.begin(), compensation_members.end()), compensation_members.end());
            grant.removals = compensation_members;
        }
    } else if (transport.toolset_text_authoring && intent.kind == WorkspaceIntentKind::place_container_items && transport.view_authority) {
        const auto& authority = *transport.view_authority;
        grant = {connection.workspace_stream, authority.world, authority.text_bindings.generation()};
        size_t count = 0;
        bool allowed = !intent.container_placements.empty();
        for (const auto& row : intent.container_placements) {
            if (!toolset_placement_scope(transport, connection, {row.owner, ObjectHandle{}}, true)
                || count >= compensation_placements.size()) {
                allowed = false;
                break;
            }
            compensation_placements[count++] = {row.owner, ObjectHandle{}};
        }
        if (allowed) {
            auto selected = std::span{compensation_placements}.first(count);
            std::ranges::sort(selected);
            const auto end = std::unique(selected.begin(), selected.end());
            grant.placements = std::span{compensation_placements}.first(static_cast<size_t>(end - selected.begin()));
        }
    } else if (transport.toolset_text_authoring && intent.kind == WorkspaceIntentKind::place_members && transport.view_authority) {
        const auto& authority = *transport.view_authority;
        grant = {connection.workspace_stream, authority.world, authority.text_bindings.generation()};
        auto* preview = connection.placement_preview.get();
        const auto now = detail::network_time_ms();
        if (preview && preview->value.request == intent.drop.preview && preview->value.area == intent.drop.area
            && now >= preview->started_ms && now - preview->started_ms < view_transfer_lease_ms
            && transport.world && connection.session_index < transport.world->sessions.size()
            && connection.grant_generation && connection.grant_generation == transport.world->sessions[connection.session_index].generation
            && (connection.subscriptions.grant.capabilities & (read_area_views | read_toolset_views)) == (read_area_views | read_toolset_views)
            && toolset_authoring_scope(transport, connection, intent.drop.area)
            && std::ranges::any_of(connection.subscriptions.rows, [&](const auto& row) { return row.phase == ViewInterestPhase::live && row.accepted.key.kind == ViewKind::area
                                                                                             && row.accepted.key.context.subscription == preview->subscription && row.accepted.area == intent.drop.area
                                                                                             && row.accepted.key.context.world == authority.world && row.root < authority.roots.size()
                                                                                             && row.accepted.key.context.sequence >= authority.roots[row.root].changed_sequence
                                                                                             && row.accepted.key.context.sequence <= authority.sequence; })) {
            grant.preview = &preview->value;
        }
    } else if (transport.toolset_text_authoring && intent.kind == WorkspaceIntentKind::compensate) {
        const auto& authority = *transport.view_authority;
        grant = {connection.workspace_stream, authority.world, authority.text_bindings.generation(), {}, {}};
        const auto* history = transport.authoring->history();
        const auto* entry = history && intent.compensation.reference.stream == connection.workspace_stream
            ? history->find(intent.compensation.reference)
            : nullptr;
        if (entry && !entry->memberships.members.empty()) {
            const bool container_mode = entry->memberships.members.front().collection >= WorkspaceCollection::inventory
                && entry->memberships.members.front().collection <= WorkspaceCollection::store_weapons;
            const bool scoped = container_mode
                ? std::ranges::all_of(entry->memberships.members, [&](const auto& row) {
                      return toolset_placement_scope(transport, connection, {row.area, row.object}, true);
                  })
                : std::ranges::all_of(entry->memberships.members, [&](const auto& row) {
                      return toolset_authoring_scope(transport, connection, row.area)
                          && (row.before_attached || toolset_authoring_scope(transport, connection, row.object, true));
                  });
            if (scoped) {
                for (const auto& row : entry->memberships.members) {
                    compensation_members.push_back({row.area, row.object});
                }
                std::ranges::sort(compensation_members);
                grant.removals = compensation_members;
            }
        }
        // Combined removals retain detached owners for history. Tile grants
        // depend on the current area scope, not visibility of those members.
        if (entry && entry->effects.tiles.fields.size() <= tile_assignment_fields_limit
            && std::ranges::all_of(entry->effects.tiles.fields, [&](const auto& row) {
                   return toolset_authoring_scope(transport, connection, row.target.owner);
               })) {
            compensation_tiles.reserve(entry->effects.tiles.fields.size());
            for (const auto& row : entry->effects.tiles.fields) {
                compensation_tiles.push_back(row.target);
            }
            std::ranges::sort(compensation_tiles);
            grant.tiles = compensation_tiles;
        }
        if (entry && entry->effects.records.fields.size() <= compensation_records.size()
            && entry->effects.arrays.fields.size() <= compensation_arrays.size()
            && entry->effects.propsets.fields.size() <= propset_assignment_elements_limit
            && entry->effects.localized.size() <= compensation_fields.size()
            && entry->effects.strrefs.size() <= compensation_fields.size() - entry->effects.localized.size()
            && entry->effects.strings.size() <= compensation_fields.size() - entry->effects.localized.size() - entry->effects.strrefs.size()
            && entry->effects.spatial.size() <= compensation_spatial.size()
            && entry->effects.spawns.size() <= compensation_spawns.size()
            && entry->effects.placements.size() <= compensation_placements.size()
            && entry->effects.variables.size() <= scalar_variable_page_limit
            && entry->effects.tiles.fields.size() <= tile_assignment_fields_limit
            && std::ranges::all_of(entry->effects.spawns, [&](const auto& row) { return toolset_authoring_scope(transport, connection, row.target, true); })
            && std::ranges::all_of(entry->effects.spatial, [&](const auto& row) { return toolset_authoring_scope(transport, connection, row.target.owner, true); })
            && (entry->effects.placements.empty()
                    ? std::ranges::all_of(entry->owners, [&](auto owner) { return toolset_authoring_scope(transport, connection, owner); })
                    : std::ranges::all_of(entry->effects.placements, [&](const auto& row) { return toolset_placement_scope(transport, connection, row.target, true); }))) {
            for (size_t i = 0; i < entry->effects.arrays.fields.size(); ++i) {
                compensation_arrays[i] = entry->effects.arrays.fields[i].target;
            }
            auto selected_arrays = std::span{compensation_arrays}.first(entry->effects.arrays.fields.size());
            std::ranges::sort(selected_arrays);
            grant.arrays = selected_arrays;
            for (size_t i = 0; i < entry->effects.records.fields.size(); ++i) {
                compensation_records[i] = entry->effects.records.fields[i].target;
            }
            auto selected_records = std::span{compensation_records}.first(entry->effects.records.fields.size());
            std::ranges::sort(selected_records);
            grant.records = selected_records;
            size_t count = 0;
            for (const auto& row : entry->effects.localized) {
                compensation_fields[count++] = row.target;
            }
            for (const auto& row : entry->effects.strrefs) {
                compensation_fields[count++] = {row.target.owner, row.target.field, UINT32_MAX};
            }
            for (const auto& row : entry->effects.strings) {
                compensation_fields[count++] = {row.target.owner, row.target.field, plain_text_selector};
            }
            auto selected_texts = std::span{compensation_fields}.first(count);
            std::ranges::sort(selected_texts);
            grant.texts = selected_texts;
            count = 0;
            for (const auto& row : entry->effects.propsets.fields) {
                if (count && compensation_primitives[count - 1].target == row.target) {
                    auto& range = compensation_primitives[count - 1];
                    range.count = row.element - range.first + 1;
                } else {
                    if (count == compensation_primitives.size()) {
                        count = 0;
                        break;
                    }
                    compensation_primitives[count++] = {row.target, row.element, 1};
                }
            }
            for (const auto& row : entry->effects.dependencies.fields) {
                if (count == compensation_primitives.size()) {
                    count = 0;
                    break;
                }
                compensation_primitives[count++] = {row.target, 0, row.total};
            }
            auto selected_primitives = std::span{compensation_primitives}.first(count);
            std::ranges::sort(selected_primitives, {}, [](const auto& row) { return std::tie(row.target, row.first); });
            grant.primitives = selected_primitives;
            for (size_t i = 0; i < entry->effects.spatial.size(); ++i) {
                compensation_spatial[i] = entry->effects.spatial[i].target;
            }
            auto selected_spatial = std::span{compensation_spatial}.first(entry->effects.spatial.size());
            std::ranges::sort(selected_spatial);
            grant.spatial = selected_spatial;
            for (size_t i = 0; i < entry->effects.spawns.size(); ++i) {
                compensation_spawns[i] = entry->effects.spawns[i].target;
            }
            auto selected_spawns = std::span{compensation_spawns}.first(entry->effects.spawns.size());
            std::ranges::sort(selected_spawns);
            grant.spawns = selected_spawns;
            compensation_variables.reserve(entry->effects.variables.size());
            for (const auto& row : entry->effects.variables) {
                compensation_variables.push_back({row.owner, row.values.expected.name, row.values.expected.type});
            }
            std::ranges::sort(compensation_variables);
            grant.variables = compensation_variables;
            for (size_t i = 0; i < entry->effects.placements.size(); ++i) {
                compensation_placements[i] = entry->effects.placements[i].target;
            }
            auto selected_placements = std::span{compensation_placements}.first(entry->effects.placements.size());
            std::ranges::sort(selected_placements);
            grant.placements = selected_placements;
        }
    } else if (transport.toolset_text_authoring
        && (std::ranges::any_of(fields.texts, [&](const auto& field) { return !toolset_authoring_scope(transport, connection, field.owner); })
            || std::ranges::any_of(fields.arrays, [&](const auto& field) { return !toolset_authoring_scope(transport, connection, field.owner); })
            || std::ranges::any_of(fields.records, [&](const auto& field) { return !toolset_authoring_scope(transport, connection, field.owner); })
            || std::ranges::any_of(fields.primitives, [&](const auto& field) { return !toolset_authoring_scope(transport, connection, field.target.owner); })
            || std::ranges::any_of(fields.placements, [&](const auto& field) { return !toolset_placement_scope(transport, connection, field); })
            || std::ranges::any_of(fields.removals, [&](const auto& row) { return !toolset_authoring_scope(transport, connection, row.area) || !toolset_authoring_scope(transport, connection, row.object, true); })
            || std::ranges::any_of(fields.tiles, [&](const auto& field) { return !toolset_authoring_scope(transport, connection, field.owner); })
            || std::ranges::any_of(fields.variables, [&](const auto& field) { return !toolset_authoring_scope(transport, connection, field.owner); })
            || std::ranges::any_of(fields.spawns, [&](const auto owner) { return !toolset_authoring_scope(transport, connection, owner, true); })
            || std::ranges::any_of(fields.spatial, [&](const auto& field) { return !toolset_authoring_scope(transport, connection, field.owner, true); }))) {
        grant.arrays = {};
        grant.records = {};
        grant.primitives = {};
        grant.texts = {};
        grant.spatial = {};
        grant.spawns = {};
        grant.variables = {};
        grant.placements = {};
        grant.tiles = {};
        grant.removals = {};
    }
    // Capture the installed recipient scope before insertion advances the Area
    // cut. Admission/publication runs in one owner-thread interval; no peer
    // grant or subscription can change before the reply. The old installed cut
    // cannot authorize a fresh edit until its insertion update is acknowledged.
    const auto creation_area = intent.kind == WorkspaceIntentKind::place_members ? intent.drop.area
        : !intent.members.empty()                                                ? intent.members.front().area
                                                                                 : ObjectHandle{};
    const bool creation_scope = transport.browser && transport.view_authority
        && ((intent.kind == WorkspaceIntentKind::place_members && grant.preview)
            || (intent.kind == WorkspaceIntentKind::duplicate_members && !intent.members.empty()
                && toolset_authoring_scope(transport, connection, creation_area)
                && std::ranges::all_of(intent.members, [&](const auto& row) {
                       return row.area == creation_area && toolset_authoring_scope(transport, connection, row.object, true);
                   })));
    WorkspaceAuthoringResult accepted;
    if (!accept_workspace_intents(*transport.authoring, {&grant, 1}, {&intent, 1}, {&accepted, 1}, error)) {
        LOG_F(WARNING, "[server/authoring] intent stream={} sequence={}: {}", intent.stream, intent.sequence, error);
        if (transport.authoring->fenced()) {
            disconnect(transport, connection, "Workspace authoring fenced; reconnect and inspect outcome");
            ++stats.rejected;
            return;
        }
        // Failure alone is not proof of non-commit. Reconcile the exact key
        // through storage before telling the client it can reuse this sequence.
        const auto reason = error.substr(0, error.find("\n[ec] "));
        if (!transport.workspace->query_outcomes({&key, 1}, {&accepted.outcome, 1}, error)) {
            disconnect(transport, connection, "Cannot establish edit outcome; reconnect to reconcile");
            ++stats.rejected;
            return;
        }
        if (accepted.outcome.status == WorkspaceOutcomeStatus::not_committed) {
            auto end = std::min<size_t>(reason.size(), 512);
            while (end && end < reason.size() && (static_cast<unsigned char>(reason[end]) & 0xc0) == 0x80) {
                --end;
            }
            accepted.outcome.diagnostic = reason.substr(0, end);
        }
        ++stats.rejected;
    }
    if (intent.kind == WorkspaceIntentKind::place_members && connection.placement_preview
        && connection.placement_preview->value.request == intent.drop.preview
        && (connection.placement_preview->value.objects.roots().empty()
            || accepted.outcome.status == WorkspaceOutcomeStatus::committed || accepted.outcome.status == WorkspaceOutcomeStatus::rejected
            || accepted.outcome.status == WorkspaceOutcomeStatus::expired)) {
        const auto index = static_cast<uint32_t>(&connection - transport.connections.data());
        if (!release_transport_placement_previews(transport, {&index, 1}, {&intent.drop.preview, 1}, error)) {
            disconnect(transport, connection, "Cannot retire consumed placement preview");
            ++stats.rejected;
            return;
        }
    }
    WorkspaceOutcomeReply reply{std::move(key), std::move(accepted.outcome)};
    if (creation_scope && reply.outcome.status == WorkspaceOutcomeStatus::committed && !accepted.created.empty()
        && std::ranges::all_of(accepted.created, [&](auto object) {
               const auto* spatial = kernel::objects().components().find_spatial(object);
               return kernel::objects().valid(object) && spatial && spatial->area == creation_area.id;
           })) {
        reply.created = WorkspaceCreationHint{transport.view_authority->world, transport.browser->generation,
            creation_area, std::move(accepted.created)};
    }
    std::string encoded;
    if (!encode_workspace_outcomes({&reply, 1}, {&encoded, 1})) { return reject(Status::unavailable); }
    send(transport, connection, encoded);
}

bool open(Transport& transport, World& world, std::span<const AccessToken> credentials,
    const BrokerLink& broker, const AccessToken& owner_token, const BrowserCatalog* browser,
    uint16_t port, std::string& diagnostic, const std::vector<std::string>& haks, std::string_view tlk,
    bool bypass_authentication)
{
    diagnostic.clear();
    const bool brokered = broker.port != 0;
    const bool standalone = browser != nullptr;
    if (active_transport || transport.sockets || port == 0 || world.incarnation == 0
        || world.sessions.empty() || world.sessions.size() > 1024
        || (brokered && (broker.credential == AccessToken{} || !credentials.empty() || standalone))
        || (standalone && !credentials.empty())
        || (standalone && browser->world != world.incarnation)
        || (!brokered && !standalone && (credentials.empty() || credentials.size() > world.sessions.size()))) {
        diagnostic = "Invalid transport lifecycle or session capacity";
        return false;
    }
    const std::array declarations{ModuleDependencyMessage{world.incarnation, haks, std::string{tlk}}};
    std::array<std::string, 1> encoded;
    if (!encode_module_dependencies(declarations, encoded)) {
        diagnostic = "Invalid module dependency declaration";
        return false;
    }
    for (uint32_t i = 0; i < credentials.size(); ++i) {
        if (credentials[i] == AccessToken{}
            || std::find(credentials.begin(), credentials.begin() + i, credentials[i]) != credentials.begin() + i) {
            diagnostic = "Credentials must be nonzero and unique";
            return false;
        }
    }
    transport.credentials.assign(credentials.begin(), credentials.end());
    transport.dependency_message = std::move(encoded[0]);
    transport.owner_token = owner_token;
    transport.bypass_authentication = bypass_authentication;
    transport.browser = browser;
    transport.connection_capacity = static_cast<uint32_t>(brokered || standalone ? world.sessions.size() : credentials.size());
    transport.connections.reserve(transport.connection_capacity);
    transport.connection_indices.reserve(transport.connection_capacity);
    transport.connected_sessions.assign(world.sessions.size(), false);
    transport.sockets = detail::acquire_network(diagnostic);
    if (!transport.sockets) { return false; }
    transport.world = &world;
    transport.broker = broker;
    transport.port = port;
    active_transport = &transport;
    transport.poll_group = transport.sockets->CreatePollGroup();
    transport.listener = detail::open_loopback_listener(*transport.sockets, port, connection_changed);
    if (transport.poll_group == k_HSteamNetPollGroup_Invalid || transport.listener == k_HSteamListenSocket_Invalid) {
        diagnostic = "Could not open loopback GNS listener";
        close_transport(transport);
        return false;
    }
    if (brokered) {
        SteamNetworkingIPAddr address;
        address.SetIPv4(0x7f000001, broker.port);
        std::array<SteamNetworkingConfigValue_t, 4> options;
        options[0].SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged, reinterpret_cast<void*>(connection_changed));
        options[1].SetInt32(k_ESteamNetworkingConfig_SendBufferSize, detail::network_queue_bytes);
        options[2].SetInt32(k_ESteamNetworkingConfig_RecvBufferSize, detail::network_queue_bytes);
        options[3].SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32_t>(max_message_bytes));
        transport.broker_connection = transport.sockets->ConnectByIPAddress(address, static_cast<int>(options.size()), options.data());
        transport.broker_opened = std::chrono::steady_clock::now();
        if (transport.broker_connection == k_HSteamNetConnection_Invalid
            || !transport.sockets->SetConnectionPollGroup(transport.broker_connection, transport.poll_group)) {
            diagnostic = "Could not connect to loopback broker";
            close_transport(transport);
            return false;
        }
    }
    return true;
}
bool same_spatial_delta(const AreaSpatialDelta& left, const AreaSpatialDelta& right)
{
    if (left.context != right.context || left.baseline != right.baseline || left.area != right.area
        || left.objects.size() != right.objects.size()) { return false; }
    for (size_t i = 0; i < left.objects.size(); ++i) {
        const auto& a = left.objects[i];
        const auto& b = right.objects[i];
        if (a.object != b.object) { return false; }
        for (int axis = 0; axis < 3; ++axis) {
            if (std::bit_cast<uint32_t>(a.position[axis]) != std::bit_cast<uint32_t>(b.position[axis])
                || std::bit_cast<uint32_t>(a.orientation[axis]) != std::bit_cast<uint32_t>(b.orientation[axis])
                || std::bit_cast<uint32_t>(a.scale[axis]) != std::bit_cast<uint32_t>(b.scale[axis])) { return false; }
        }
    }
    return true;
}

bool same_area_delta(const ViewSnapshot& left, const ViewSnapshot& right)
{
    if (const auto* membership = std::get_if<AreaMembershipDelta>(&left)) {
        const auto* other = std::get_if<AreaMembershipDelta>(&right);
        return other && *membership == *other;
    }
    if (const auto* spatial = std::get_if<AreaSpatialDelta>(&left)) {
        const auto* other = std::get_if<AreaSpatialDelta>(&right);
        return other && same_spatial_delta(*spatial, *other);
    }
    const auto* tiles = std::get_if<AreaTileDelta>(&left);
    const auto* other = std::get_if<AreaTileDelta>(&right);
    return tiles && other && *tiles == *other;
}

void schedule_spatial_updates(Transport& transport, uint32_t index)
{
    auto& peer = transport.connections[index];
    if (!transport.view_authority || !peer.dependencies_ready || peer.session_index == UINT32_MAX
        || !peer.native_controls.empty() || !vacant_view_send(peer)
        || !native_control_capacity(transport, peer)
        || (transport.workspace && (transport.workspace->fenced() || transport.workspace->pending_sequence()))) { return; }
    const auto count = peer.subscriptions.rows.size();
    for (size_t offset = 0; offset < count; ++offset) {
        const auto slot = (peer.spatial_cursor + offset) % count;
        const auto& row = peer.subscriptions.rows[slot];
        if (!row.accepted.spatial_updates || row.phase != ViewInterestPhase::live
            || row.root >= transport.view_authority->roots.size()
            || row.accepted.key.context.sequence >= transport.view_authority->roots[row.root].changed_sequence) { continue; }
        ViewSnapshot snapshot;
        ViewSpatialUpdateStatus status;
        const auto key = row.accepted.key;
        if (!select_view_area_updates(*transport.view_authority, {&peer.subscriptions, 1}, {&key, 1}, {&snapshot, 1}, {&status, 1}, detail::network_time_ms())
            || status != ViewSpatialUpdateStatus::ready) { continue; }
        peer.spatial_cursor = static_cast<uint32_t>((slot + 1) % count);
        bool sent = false;
        std::string diagnostic;
        offer_transport_views(transport, {&index, 1}, {&snapshot, 1}, {&sent, 1}, diagnostic);
        return; // At most one bounded offer per peer per pump, including backpressure.
    }
}
} // namespace

PreparedBrowserPublication::PreparedBrowserPublication(PreparedBrowserPublication&& other) noexcept
{
    *this = std::move(other);
}

PreparedBrowserPublication& PreparedBrowserPublication::operator=(PreparedBrowserPublication&& other) noexcept
{
    if (this != &other) {
        owner_ = std::exchange(other.owner_, nullptr);
        catalog_ = other.catalog_;
        world_ = other.world_;
        generation_ = other.generation_;
        epoch_ = other.epoch_;
        previous_ = other.previous_;
        revision_ = other.revision_;
        wire_ = std::move(other.wire_);
    }
    return *this;
}

bool browser_publication_pending(const Transport& transport) noexcept
{
    return !transport.browser_publication.empty();
}

bool prepare_browser_publication(Transport& transport, const PreparedCatalogUpdates& catalog,
    PreparedBrowserPublication& output, std::string& error)
{
    ERRARE("[server/transport] preparing catalog content publication");
    error.clear();
    try {
        const auto& patch = catalog.patch();
        require_with_context(active_transport == &transport && transport.sockets && transport.browser
                && catalog.belongs_to(*transport.browser) && !browser_publication_pending(transport),
            "Browser publication requires an active catalog without an outstanding acknowledgment barrier");
        require_with_context(patch.world == transport.browser->world && patch.generation == transport.browser->generation
                && patch.previous_revision == transport.browser->content_revision && patch.previous_revision != UINT64_MAX
                && patch.content_revision == patch.previous_revision + 1 && !catalog.wire().empty() && catalog.wire().size() <= max_message_bytes,
            "Prepared browser publication does not match the current catalog");
        PreparedBrowserPublication staged;
        staged.owner_ = &transport;
        staged.catalog_ = transport.browser;
        staged.world_ = patch.world;
        staged.generation_ = patch.generation;
        staged.epoch_ = transport.browser->lifetime.value;
        staged.previous_ = patch.previous_revision;
        staged.revision_ = patch.content_revision;
        staged.wire_ = catalog.wire();
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_browser_publication(Transport& transport, BrowserCatalog& catalog,
    PreparedCatalogUpdates&& metadata, PreparedBrowserPublication&& prepared, std::string& error)
{
    ERRARE("[server/transport] publishing catalog content revision {}", catalog.content_revision);
    error.clear();
    try {
        require_with_context(prepared.owner_ == &transport && active_transport == &transport && transport.sockets
                && transport.browser == &catalog && prepared.catalog_ == &catalog && !browser_publication_pending(transport)
                && catalog.world == prepared.world_ && catalog.generation == prepared.generation_
                && catalog.lifetime.value == prepared.epoch_ && catalog.content_revision == prepared.previous_
                && metadata.belongs_to(catalog) && !prepared.wire_.empty()
                && metadata.wire() == prepared.wire_,
            "Prepared catalog and transport publication receivers, epochs or exact wire differ");
        if (!publish_catalog_updates(catalog, std::move(metadata), error)) { return false; }
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
    // Catalog publication performed every fallible check before its metadata
    // stores. From here, all storage already exists and this cannot fail.
    transport.browser_publication.swap(prepared.wire_);
    transport.browser_publication_revision = prepared.revision_;
    prepared.owner_ = nullptr;
    const auto now = detail::network_time_ms();
    for (auto& peer : transport.connections) {
        if (!peer.closed && peer.dependencies_ready) { peer.browser_progress_ms = now; }
    }
    finish_browser_publication(transport);
    return true;
}

bool broadcast_browser_publication(Transport& transport, uint64_t revision, std::string wire, std::string& error)
{
    ERRARE("[server/transport] broadcast catalog revision={} bytes={}", revision, wire.size());
    error.clear();
    if (active_transport != &transport || !transport.sockets || !transport.browser
        || browser_publication_pending(transport) || !revision || wire.empty()
        || transport.browser->content_revision != revision) {
        error = error_with_context("Transport cannot broadcast catalog publication in current state");
        return false;
    }
    transport.browser_publication = std::move(wire);
    transport.browser_publication_revision = revision;
    const auto now = detail::network_time_ms();
    for (auto& peer : transport.connections) {
        if (!peer.closed && peer.dependencies_ready) { peer.browser_progress_ms = now; }
    }
    finish_browser_publication(transport);
    return true;
}

bool open_transport(Transport& transport, World& world,
    std::span<const AccessToken> credentials, uint16_t port, std::string& diagnostic,
    const std::vector<std::string>& haks, std::string_view tlk)
{
    return open(transport, world, credentials, {}, {}, {}, port, diagnostic, haks, tlk, false);
}

bool open_browser_transport(Transport& transport, World& world,
    const AccessToken& owner_token, const BrowserCatalog& catalog,
    uint16_t port, std::string& diagnostic, const std::vector<std::string>& haks, std::string_view tlk,
    bool bypass_authentication)
{
    if (!bypass_authentication && owner_token == AccessToken{}) {
        diagnostic = "Browser owner token must be nonzero";
        return false;
    }
    return open(transport, world, {}, {}, owner_token, &catalog, port, diagnostic, haks, tlk, bypass_authentication);
}

bool open_brokered_transport(Transport& transport, World& world,
    const BrokerLink& broker, uint16_t port, std::string& diagnostic,
    const std::vector<std::string>& haks, std::string_view tlk)
{
    if (broker.port == 0) {
        diagnostic = "Broker port must be nonzero";
        return false;
    }
    return open(transport, world, {}, broker, {}, {}, port, diagnostic, haks, tlk, false);
}

bool configure_transport_run_mode(Transport& transport, RunMode mode, std::string& diagnostic)
{
    diagnostic.clear();
    const uint32_t mode_limit = run_mode_session_limit(mode);
    if (active_transport != &transport || !transport.sockets || !transport.connections.empty()
        || mode_limit == 0 || transport.connection_capacity > mode_limit) {
        diagnostic = "Transport run mode requires an empty active host within mode session capacity";
        return false;
    }
    if (mode != RunMode::edit_workspace
        && (transport.workspace || transport.authoring || transport.toolset_text_authoring)) {
        diagnostic = "Live and preview run modes cannot attach workspace authoring state";
        return false;
    }
    transport.run_mode = mode;
    if (mode == RunMode::edit_workspace) {
        transport.max_messages_per_pump = transport_edit_messages_per_pump;
        transport.max_pump_ns = 0;
    } else {
        transport.max_messages_per_pump = transport_live_messages_per_pump;
        transport.max_pump_ns = transport_live_pump_budget_ns;
    }
    return true;
}

bool attach_sim_runtime(Transport& transport, SimRuntime& runtime, std::string& diagnostic)
{
    diagnostic.clear();
    if (active_transport != &transport || !transport.sockets || !transport.connections.empty()
        || transport.run_mode == RunMode::edit_workspace || transport.sim_runtime
        || !runtime.initialized || !transport.world
        || runtime.world.incarnation != transport.world->incarnation
        || runtime.world.service_generation != transport.world->service_generation) {
        diagnostic = "SimRuntime attachment requires an empty active live/preview host matching World";
        return false;
    }
    transport.sim_runtime = &runtime;
    return true;
}

bool bind_live_sim_areas(CatalogViews& owner, const BrowserCatalog& catalog,
    SimRuntime& runtime, std::string& diagnostic)
{
    diagnostic.clear();
    if (!runtime.initialized) {
        diagnostic = "SimRuntime must be initialized before binding live catalog areas";
        return false;
    }
    std::vector<uint16_t> slots;
    std::vector<ObjectHandle> handles;
    std::vector<Resref> resrefs;
    slots.reserve(runtime.world.areas.size());
    handles.reserve(runtime.world.areas.size());
    resrefs.reserve(runtime.world.areas.size());
    for (const auto& area : runtime.world.areas) {
        if (!area.occupied || area.area_handle.type != ObjectType::area || area.template_resref.empty()) {
            continue;
        }
        slots.push_back(area.instance_id.slot);
        handles.push_back(area.area_handle);
        resrefs.push_back(area.template_resref);
    }
    if (handles.empty()) {
        runtime.area_document_ids.assign(runtime.world.areas.size(), 0u);
        return true;
    }
    std::vector<uint32_t> documents(resrefs.size(), 0u);
    if (!match_catalog_area_documents(catalog, resrefs, documents, diagnostic)) {
        return false;
    }
    runtime.area_document_ids.assign(runtime.world.areas.size(), 0u);
    for (size_t i = 0; i < slots.size(); ++i) {
        if (slots[i] < runtime.area_document_ids.size()) {
            runtime.area_document_ids[slots[i]] = documents[i];
        }
    }
    // Validate owner/catalog alignment by registering at most the entry area
    // upfront when matched; all other live areas register on-demand during
    // BrowserMessageKind::area_open and release when unpinned so modules with
    // >view_root_limit areas scale cleanly.
    if (runtime.entry_area.valid()
        && runtime.entry_area.slot < runtime.area_document_ids.size()
        && runtime.area_document_ids[runtime.entry_area.slot] != 0u) {
        if (const auto* entry = find_sim_area(runtime.world, runtime.entry_area)) {
            const uint32_t entry_doc = runtime.area_document_ids[runtime.entry_area.slot];
            if (find_catalog_area_document(owner, entry->area_handle) != entry_doc) {
                const LiveCatalogAreaBinding binding{.area = entry->area_handle, .document = entry_doc};
                if (!register_live_catalog_areas(owner, catalog, {&binding, 1}, diagnostic)) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool publish_sim_views(Transport& transport, SimRuntime& runtime,
    SimPublishStats& out_stats, bool force_pose_baseline)
{
    out_stats = {};
    if (active_transport != &transport || !transport.sockets || !runtime.initialized
        || transport.sim_runtime != &runtime) {
        return false;
    }

    std::vector<uint32_t> conn_indices;
    std::vector<uint32_t> session_indices;
    conn_indices.reserve(transport.connections.size());
    session_indices.reserve(transport.connections.size());
    for (uint32_t i = 0; i < transport.connections.size(); ++i) {
        const auto& peer = transport.connections[i];
        if (!peer.closed && peer.session_index != UINT32_MAX && peer.dependencies_ready) {
            conn_indices.push_back(i);
            session_indices.push_back(peer.session_index);
        }
    }

    if (conn_indices.empty()) {
        clear_sim_tick_events(runtime);
        return true;
    }

    // Phase 1 (Lane B resync recovery): for any peer previously marked
    // resync_required, skip incremental Lane B delivery until its send queue
    // drains, then transmit an authoritative reliable RNSE resync-baseline
    // snapshot and clear resync_required ONLY after every chunk sends.
    std::vector<uint8_t> recovered_this_tick(session_indices.size(), 0);
    for (size_t i = 0; i < session_indices.size(); ++i) {
        const uint32_t s_idx = session_indices[i];
        if (s_idx >= runtime.sessions.size() || !runtime.sessions[s_idx].resync_required) {
            continue;
        }
        auto& session = runtime.sessions[s_idx];
        const auto& peer = transport.connections[conn_indices[i]];
        if (!detail::connection_has_reliable_capacity(
                *transport.sockets, peer.handle, transport.sim_lane_b_pending_limit)) {
            continue;
        }

        std::vector<SimEventBatch> resync_batches;
        absl::flat_hash_set<uint64_t> snapshot_visible;
        if (!build_sim_resync_event_batches(runtime, s_idx, resync_batches, snapshot_visible)) {
            session.resync_required = false;
            session.pending_reliable_events.clear();
            continue;
        }

        std::vector<std::string> wires(resync_batches.size());
        std::string error;
        if (!encode_sim_event_batches(resync_batches, wires, error)) {
            continue;
        }

        bool all_sent = true;
        size_t bytes_sent = 0;
        for (const auto& wire : wires) {
            if (!detail::connection_has_reliable_capacity(
                    *transport.sockets, peer.handle, transport.sim_lane_b_pending_limit)
                || transport.sockets->SendMessageToConnection(peer.handle, wire.data(),
                       static_cast<uint32_t>(wire.size()),
                       k_nSteamNetworkingSend_ReliableNoNagle, nullptr)
                    != k_EResultOK) {
                all_sent = false;
                break;
            }
            bytes_sent += wire.size();
        }

        if (all_sent) {
            session.resync_required = false;
            session.visible_actors = std::move(snapshot_visible);
            session.pending_reliable_events.clear();
            session.needs_pose_baseline = true;
            stage_sim_resync_snapshots(runtime, s_idx);
            recovered_this_tick[i] = 1;
            ++out_stats.lane_b_resync_sent;
            out_stats.lane_b_batches_sent += wires.size();
            out_stats.lane_b_bytes_sent += bytes_sent;
        } else {
            session.resync_required = true;
            session.needs_pose_baseline = true;
        }
    }

    // Phase 2 (Lane A 20 Hz replaceable): AOI-filtered RNSP v1/v2/v3 over UnreliableNoNagle.
    // Congested peers drop the stale pose frame without stalling or closing any peer.
    {
        std::vector<SimPoseFrame> frames(session_indices.size());
        std::vector<uint8_t> has_frame(session_indices.size(), 0);
        if (collect_sim_pose_frames(runtime, session_indices, frames, has_frame, force_pose_baseline)) {
            std::vector<SimPoseFrame> to_encode;
            std::vector<size_t> peer_slots;
            for (size_t i = 0; i < session_indices.size(); ++i) {
                if (has_frame[i]) {
                    to_encode.push_back(std::move(frames[i]));
                    peer_slots.push_back(i);
                }
            }
            if (!to_encode.empty()) {
                std::vector<std::string> wires(to_encode.size());
                std::string error;
                if (encode_sim_pose_frames(to_encode, wires, error)) {
                    std::vector<detail::NetworkSend> sends(wires.size());
                    auto sent = std::make_unique<bool[]>(wires.size());
                    for (size_t k = 0; k < wires.size(); ++k) {
                        const auto& peer = transport.connections[conn_indices[peer_slots[k]]];
                        sends[k] = detail::NetworkSend{peer.handle, wires[k]};
                    }
                    detail::send_unreliable_messages(
                        *transport.sockets, sends, std::span<bool>{sent.get(), wires.size()},
                        transport.sim_lane_a_pending_limit);
                    for (size_t k = 0; k < wires.size(); ++k) {
                        if (sent[k]) {
                            ++out_stats.lane_a_frames_sent;
                            out_stats.lane_a_bytes_sent += wires[k].size();
                        } else {
                            ++out_stats.lane_a_frames_dropped;
                        }
                    }
                }
            }
        }
    }

    // Phase 3 (Lane B reliable): multi-chunk RNSE v1/v2 event batches over ReliableNoNagle.
    // Drains all queued events per peer across <=64-row chunks so bursts never truncate
    // silently; queue overflow or socket congestion marks resync_required explicitly.
    {
        std::vector<uint32_t> slot_for_session(runtime.sessions.size(), UINT32_MAX);
        std::vector<uint8_t> was_resync(session_indices.size(), 0);
        std::vector<uint32_t> phase3_sessions;
        phase3_sessions.reserve(session_indices.size());
        for (size_t i = 0; i < session_indices.size(); ++i) {
            const uint32_t s_idx = session_indices[i];
            if (s_idx < slot_for_session.size()) {
                slot_for_session[s_idx] = static_cast<uint32_t>(i);
                was_resync[i] = runtime.sessions[s_idx].resync_required ? 1u : 0u;
                if (!recovered_this_tick[i]) {
                    phase3_sessions.push_back(s_idx);
                }
            }
        }

        std::vector<uint8_t> peer_failed(session_indices.size(), 0);
        std::vector<uint32_t> chunk_sessions;
        std::vector<SimEventBatch> chunk_batches;
        if (collect_sim_event_batch_chunks(runtime, phase3_sessions, chunk_sessions, chunk_batches)) {
            for (size_t i = 0; i < session_indices.size(); ++i) {
                const uint32_t s_idx = session_indices[i];
                if (s_idx >= runtime.sessions.size()) { continue; }
                if (recovered_this_tick[i]) {
                    // Snapshot in Phase 1 already captured authoritative post-tick state.
                    runtime.sessions[s_idx].pending_reliable_events.clear();
                } else if (!was_resync[i] && runtime.sessions[s_idx].resync_required) {
                    ++out_stats.lane_b_resync_marked;
                }
            }

            if (!chunk_batches.empty()) {
                std::vector<std::string> wires(chunk_batches.size());
                std::string error;
                if (encode_sim_event_batches(chunk_batches, wires, error)) {
                    for (size_t k = 0; k < wires.size(); ++k) {
                        const uint32_t s_idx = chunk_sessions[k];
                        if (s_idx >= slot_for_session.size()) { continue; }
                        const uint32_t slot = slot_for_session[s_idx];
                        if (slot == UINT32_MAX || peer_failed[slot]) { continue; }

                        const auto& peer = transport.connections[conn_indices[slot]];
                        if (!detail::connection_has_reliable_capacity(
                                *transport.sockets, peer.handle, transport.sim_lane_b_pending_limit)
                            || transport.sockets->SendMessageToConnection(peer.handle, wires[k].data(),
                                   static_cast<uint32_t>(wires[k].size()),
                                   k_nSteamNetworkingSend_ReliableNoNagle, nullptr)
                                != k_EResultOK) {
                            peer_failed[slot] = 1;
                            runtime.sessions[s_idx].resync_required = true;
                            runtime.sessions[s_idx].needs_pose_baseline = true;
                            runtime.sessions[s_idx].pending_reliable_events.clear();
                            runtime.sessions[s_idx].pending_conversation_snapshots.clear();
                            ++out_stats.lane_b_resync_marked;
                            continue;
                        }
                        ++out_stats.lane_b_batches_sent;
                        out_stats.lane_b_bytes_sent += wires[k].size();
                    }
                }
            }
        }

        // Phase 3b (Lane B reliable rich snapshots): RNCV v1 conversation snapshots
        // and RNJV v1 journal snapshots for all non-resyncing active sessions
        // (including sessions that just completed Phase 1 resync recovery).
        std::vector<uint32_t> snapshot_sessions;
        snapshot_sessions.reserve(session_indices.size());
        for (size_t i = 0; i < session_indices.size(); ++i) {
            const uint32_t s_idx = session_indices[i];
            if (s_idx < runtime.sessions.size() && !peer_failed[i] && !runtime.sessions[s_idx].resync_required) {
                snapshot_sessions.push_back(s_idx);
            }
        }

        if (!snapshot_sessions.empty()) {
            const auto send_inventory_wire = [&](uint32_t index, const std::string& wire) {
                const auto slot = slot_for_session[index];
                if (slot == UINT32_MAX || peer_failed[slot]) { return false; }
                const auto& peer = transport.connections[conn_indices[slot]];
                if (!detail::connection_has_reliable_capacity(*transport.sockets, peer.handle, transport.sim_lane_b_pending_limit)
                    || transport.sockets->SendMessageToConnection(peer.handle, wire.data(),
                           static_cast<uint32_t>(wire.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr)
                        != k_EResultOK) {
                    return false;
                }
                out_stats.lane_b_bytes_sent += wire.size();
                return true;
            };

            std::vector<uint32_t> inventory_sessions;
            std::vector<std::string> inventories;
            collect_sim_inventory_updates(runtime, snapshot_sessions, inventory_sessions, inventories);
            for (size_t k = 0; k < inventories.size(); ++k) {
                const auto index = inventory_sessions[k];
                if (!send_inventory_wire(index, inventories[k])) {
                    auto& session = runtime.sessions[index];
                    const auto version = inventory_update_version(static_cast<uint8_t>(inventories[k][4]));
                    if (version == 6 || version == 7) {
                        session.inspection_dirty = true;
                    } else if (version == 4 || version == 5) {
                        session.loot.dirty = true;
                    } else {
                        session.inventory_dirty = session.equipment_visual_dirty = true;
                    }
                }
            }

            absl::flat_hash_map<uint64_t, SimEquipmentVisual> equipment;
            collect_sim_equipment_visuals(runtime, snapshot_sessions, equipment);
            for (const auto& [actor, visual] : equipment) {
                for (const auto viewer : visual.recipients) {
                    if (!send_inventory_wire(viewer, visual.wire)) {
                        // Retry only the missing model from current authority.
                        runtime.sessions[viewer].pending_equipment_visuals.insert(actor);
                    }
                }
            }

            std::vector<uint32_t> conv_sessions;
            std::vector<SimConversationSnapshot> conv_snapshots;
            if (collect_sim_conversation_snapshots(runtime, snapshot_sessions, conv_sessions, conv_snapshots)
                && !conv_snapshots.empty()) {
                std::vector<std::string> wires(conv_snapshots.size());
                std::string error;
                if (encode_sim_conversation_snapshots(conv_snapshots, wires, error)) {
                    for (size_t k = 0; k < wires.size(); ++k) {
                        const uint32_t s_idx = conv_sessions[k];
                        if (s_idx >= slot_for_session.size()) { continue; }
                        const uint32_t slot = slot_for_session[s_idx];
                        if (slot == UINT32_MAX || peer_failed[slot]) { continue; }

                        const auto& peer = transport.connections[conn_indices[slot]];
                        if (!detail::connection_has_reliable_capacity(
                                *transport.sockets, peer.handle, transport.sim_lane_b_pending_limit)
                            || transport.sockets->SendMessageToConnection(peer.handle, wires[k].data(),
                                   static_cast<uint32_t>(wires[k].size()),
                                   k_nSteamNetworkingSend_ReliableNoNagle, nullptr)
                                != k_EResultOK) {
                            peer_failed[slot] = 1;
                            runtime.sessions[s_idx].resync_required = true;
                            runtime.sessions[s_idx].needs_pose_baseline = true;
                            runtime.sessions[s_idx].pending_reliable_events.clear();
                            runtime.sessions[s_idx].pending_conversation_snapshots.clear();
                            ++out_stats.lane_b_resync_marked;
                            continue;
                        }
                        ++out_stats.lane_b_conversations_sent;
                        out_stats.lane_b_bytes_sent += wires[k].size();
                    }
                }
            }

            std::vector<uint32_t> journal_sessions;
            std::vector<SimJournalSnapshot> journal_snapshots;
            if (collect_sim_journal_snapshots(runtime, snapshot_sessions, journal_sessions, journal_snapshots)
                && !journal_snapshots.empty()) {
                std::vector<std::string> wires(journal_snapshots.size());
                std::string error;
                if (encode_sim_journal_snapshots(journal_snapshots, wires, error)) {
                    for (size_t k = 0; k < wires.size(); ++k) {
                        const uint32_t s_idx = journal_sessions[k];
                        if (s_idx >= slot_for_session.size()) { continue; }
                        const uint32_t slot = slot_for_session[s_idx];
                        if (slot == UINT32_MAX || peer_failed[slot]) { continue; }

                        const auto& peer = transport.connections[conn_indices[slot]];
                        if (!detail::connection_has_reliable_capacity(
                                *transport.sockets, peer.handle, transport.sim_lane_b_pending_limit)
                            || transport.sockets->SendMessageToConnection(peer.handle, wires[k].data(),
                                   static_cast<uint32_t>(wires[k].size()),
                                   k_nSteamNetworkingSend_ReliableNoNagle, nullptr)
                                != k_EResultOK) {
                            peer_failed[slot] = 1;
                            runtime.sessions[s_idx].resync_required = true;
                            runtime.sessions[s_idx].needs_pose_baseline = true;
                            runtime.sessions[s_idx].journal_snapshot_dirty = true;
                            runtime.sessions[s_idx].journal_snapshot_baseline = true;
                            runtime.sessions[s_idx].pending_reliable_events.clear();
                            runtime.sessions[s_idx].pending_conversation_snapshots.clear();
                            ++out_stats.lane_b_resync_marked;
                            continue;
                        }
                        ++out_stats.lane_b_journals_sent;
                        out_stats.lane_b_bytes_sent += wires[k].size();
                    }
                }
            }
        }
    }

    clear_sim_tick_events(runtime);
    return true;
}

bool attach_workspace_transport(Transport& transport, WorkspaceStore& store,
    std::string_view schema_digest, std::string& diagnostic)
{
    diagnostic.clear();
    if (active_transport != &transport || !transport.sockets || !transport.browser || transport.workspace
        || transport.run_mode != RunMode::edit_workspace
        || (!transport.connections.empty() && !transport.toolset_text_authoring)
        || std::ranges::any_of(transport.connections, [](const auto& peer) { return peer.workspace_stream != 0; })
        || transport.connection_capacity > edit_session_limit || !store.ready() || store.fenced() || store.pending_sequence()) {
        diagnostic = "Workspace transport requires an edit host without edit streams and recovered store";
        return false;
    }
    WorkspaceReady ready{{store.token(), transport.world->incarnation, 1, std::string{schema_digest}}, false, 0, store.commit_sequence(), store.files_sequence()};
    std::array<std::string, 1> checked;
    if (!encode_workspace_readiness(std::span{&ready, 1}, checked)) {
        diagnostic = "Invalid workspace transport schema or counters";
        return false;
    }
    transport.workspace = &store;
    transport.workspace_context = std::move(ready.context);
    transport.workspace_context.grant_generation = 0;
    return true;
}

bool attach_view_authority(Transport& transport, ViewAuthority& authority, std::string& diagnostic)
{
    diagnostic.clear();
    if (active_transport != &transport || !transport.sockets || transport.view_authority || !transport.connections.empty()
        || authority.world != transport.world->incarnation || authority.service_generation != transport.world->service_generation
        || !validate_view_grant(authority, {}, diagnostic)
        || (transport.run_mode == RunMode::edit_workspace && transport.workspace
            && authority.sequence != static_cast<uint64_t>(transport.workspace->commit_sequence()))) {
        diagnostic = "View authority requires an empty, current host";
        return false;
    }
    transport.view_authority = &authority;
    return true;
}

bool grant_transport_authoring(Transport& transport, std::span<const uint32_t> connections,
    std::span<const WorkspaceAuthoringGrant> grants, std::string& diagnostic)
{
    ERRARE("[server/authoring] grant peers={} grants={}", connections.size(), grants.size());
    diagnostic.clear();
    try {
        require_with_context(active_transport == &transport && transport.authoring && connections.size() == grants.size()
                && grants.size() <= 8,
            "Invalid workspace authoring grant batch or lifecycle");
        std::array<WorkspacePeerFields, 8> staged;
        for (size_t i = 0; i < grants.size(); ++i) {
            ERRARE("[server/authoring] grant row={} peer={}", i, connections[i]);
            require_with_context(connections[i] < transport.connections.size()
                    && std::ranges::find(connections.first(i), connections[i]) == connections.first(i).end(),
                "Invalid or repeated authoring peer");
            const auto& peer = transport.connections[connections[i]];
            const auto& grant = grants[i];
            require_with_context(!peer.closed && peer.session_index < transport.world->sessions.size() && peer.dependencies_ready
                    && peer.workspace_stream > 0 && peer.workspace_stream == grant.stream
                    && peer.grant_generation == transport.world->sessions[peer.session_index].generation,
                "Authoring grants require a current admitted peer and matching stream");
            ObjectAssignmentBatch checked;
            if (!capture_workspace_assignments(*transport.authoring, grant, grant.primitives, grant.texts, checked, diagnostic, grant.spatial, grant.spawns, grant.variables, {}, {}, {}, grant.arrays, {}, grant.records)) { return false; }
            if (!grant.placements.empty()) {
                std::vector<InventoryPlacementTarget> item_placements;
                item_placements.reserve(grant.placements.size());
                for (size_t j = 0; j < grant.placements.size(); ++j) {
                    const auto& row = grant.placements[j];
                    require_with_context(!j || grant.placements[j - 1] < row, "Placement grants must be sorted and unique");
                    if (row.item == ObjectHandle{}) {
                        require_with_context(kernel::objects().valid(row.owner)
                                && (row.owner.type == ObjectType::creature || row.owner.type == ObjectType::item
                                    || row.owner.type == ObjectType::placeable || row.owner.type == ObjectType::store),
                            "Container placement grant requires a live container owner");
                    } else {
                        item_placements.push_back(row);
                    }
                }
                if (!item_placements.empty()) {
                    WorkspaceAuthoringGrant placement_grant = grant;
                    placement_grant.placements = item_placements;
                    if (!capture_workspace_assignments(*transport.authoring, placement_grant, {}, {}, checked, diagnostic, {}, {}, {}, item_placements)) { return false; }
                }
            }
            if (!grant.tiles.empty()) {
                require_with_context(grant.tiles.size() <= tile_assignment_fields_limit, "Tile grant exceeds capture field limit");
                std::vector<TileGridIdentity> grids;
                for (const auto& field : grant.tiles) {
                    if (!grids.empty() && grids.back().owner == field.owner) { continue; }
                    require_with_context(grids.size() < area_tile_field_owners_limit, "Tile grant exceeds area limit");
                    const auto* area = kernel::objects().get<Area>(field.owner);
                    require_with_context(area, "Tile grant area is unavailable");
                    grids.push_back({field.owner, area->width, area->height, area->tileset_resref});
                }
                if (!capture_workspace_assignments(*transport.authoring, grant, {}, {}, checked, diagnostic,
                        {}, {}, {}, {}, grant.tiles, grids)) { return false; }
            }
            if (!grant.removals.empty()) {
                std::vector<WorkspaceAreaMemberGrant> area_removals;
                area_removals.reserve(grant.removals.size());
                for (size_t j = 0; j < grant.removals.size(); ++j) {
                    const auto& row = grant.removals[j];
                    require_with_context(!j || grant.removals[j - 1] < row, "Removal grants must be sorted and unique");
                    if (row.area.type == ObjectType::area) {
                        area_removals.push_back(row);
                    } else {
                        require_with_context(kernel::objects().valid(row.area) && kernel::objects().valid(row.object)
                                && row.object.type == ObjectType::item
                                && (row.area.type == ObjectType::creature || row.area.type == ObjectType::item
                                    || row.area.type == ObjectType::placeable || row.area.type == ObjectType::store),
                            "Container removal grant requires a live container owner and item");
                    }
                }
                if (!area_removals.empty()) {
                    WorkspaceAuthoringGrant area_grant = grant;
                    area_grant.removals = area_removals;
                    std::vector<WorkspaceMemberComparison> checked_removals;
                    if (!capture_workspace_removals(*transport.authoring, area_grant, area_removals, checked_removals, diagnostic)) { return false; }
                }
            }
            staged[i] = {grant.world, grant.generation, {grant.primitives.begin(), grant.primitives.end()}, {grant.texts.begin(), grant.texts.end()}, {grant.spatial.begin(), grant.spatial.end()}, {grant.spawns.begin(), grant.spawns.end()}, {grant.variables.begin(), grant.variables.end()}, {grant.placements.begin(), grant.placements.end()}, {grant.tiles.begin(), grant.tiles.end()}, {grant.removals.begin(), grant.removals.end()}, {grant.arrays.begin(), grant.arrays.end()}, {grant.records.begin(), grant.records.end()}};
        }
        for (size_t i = 0; i < grants.size(); ++i) {
            transport.connections[connections[i]].authoring_fields = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        diagnostic = error_with_context(ex.what());
        return false;
    }
}

bool attach_catalog_views(Transport& transport, CatalogViews& owner,
    const BrowserCatalog& catalog, std::string& diagnostic)
{
    if (!transport.world || transport.catalog_views || (transport.browser && transport.browser != &catalog)
        || catalog.world != transport.world->incarnation || owner.generation != catalog.generation) {
        diagnostic = "Catalog native owner requires the current host catalog";
        return false;
    }
    if (!attach_view_authority(transport, owner.authority, diagnostic)) { return false; }
    transport.browser = &catalog;
    transport.catalog_views = &owner;
    return true;
}

bool grant_transport_views(Transport& transport, std::span<const uint32_t> connections,
    std::span<const ViewReadGrant> grants, std::string& diagnostic)
{
    ERRARE("[server/transport] grant peers {} grants {} limit {}", connections.size(), grants.size(), view_batch_limit);
    diagnostic.clear();
    if (active_transport != &transport || !transport.view_authority || connections.size() != grants.size() || grants.size() > view_batch_limit) {
        diagnostic = "Invalid view grant batch/lifecycle";
        return false;
    }
    for (size_t i = 0; i < connections.size(); ++i) {
        if (connections[i] >= transport.connections.size() || std::find(connections.begin(), connections.begin() + i, connections[i]) != connections.begin() + i) {
            diagnostic = "Invalid or duplicate view grant peer";
            return false;
        }
        const auto& peer = transport.connections[connections[i]];
        ERRARE("[server/transport] grant row {} peer {} session {} capabilities {}", i, connections[i], peer.session_index, grants[i].capabilities);
        if (peer.closed || peer.session_index == UINT32_MAX
            || std::ranges::any_of(peer.subscriptions.rows, [](const auto& row) {
                   return row.accepted.key.kind != ViewKind::propset_manifest && row.accepted.key.kind != ViewKind::rule_catalogue_manifest;
               })
            || has_active_view_send(peer) || peer.grant_generation != transport.world->sessions[peer.session_index].generation) {
            diagnostic = error_with_context("View grant requires a current peer with no data interests");
            return false;
        }
        if (!validate_view_grant(*transport.view_authority, grants[i], diagnostic)) { return false; }
    }
    try {
        std::vector<ViewReadGrant> staged{grants.begin(), grants.end()};
        for (size_t i = 0; i < connections.size(); ++i) {
            transport.connections[connections[i]].subscriptions.grant = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        diagnostic = error_with_context(ex.what());
        return false;
    }
}

bool offer_transport_views(Transport& transport, std::span<const uint32_t> connections,
    std::span<const ViewSnapshot> snapshots, std::span<bool> sent, std::string& diagnostic)
{
    diagnostic.clear();
    if (active_transport != &transport || !transport.sockets || snapshots.size() > view_batch_limit
        || connections.size() != snapshots.size() || sent.size() != snapshots.size()
        || transport.world->service_generation != kernel::services().generation()
        || (transport.workspace && (!transport.workspace->ready() || transport.workspace->fenced() || transport.workspace->pending_sequence() || transport.workspace->token() != transport.workspace_context.store_token || transport.world->incarnation != transport.workspace_context.world))) {
        diagnostic = "Invalid view offer lifecycle/capacity";
        return false;
    }
    for (size_t i = 0; i < connections.size(); ++i) {
        if (connections[i] >= transport.connections.size()
            || std::find(connections.begin(), connections.begin() + i, connections[i]) != connections.begin() + i) {
            diagnostic = "Invalid/duplicate view peer index";
            return false;
        }
        const auto& peer = transport.connections[connections[i]];
        if (peer.closed || peer.session_index == UINT32_MAX || !peer.dependencies_ready
            || peer.grant_generation != transport.world->sessions[peer.session_index].generation
            || !vacant_view_send(peer)) {
            diagnostic = "View peer is not ready or already transferring";
            return false;
        }
    }
    std::array<ViewSendState, view_batch_limit> staged;
    const auto count = snapshots.size();
    if (!prepare_view_sends(snapshots, std::span{staged}.first(count), detail::network_time_ms(), diagnostic)) { return false; }
    size_t bytes = 0;
    for (const auto& peer : transport.connections) {
        bytes += peer_view_send_bytes(peer);
    }
    std::array<std::string, view_batch_limit> announcements;
    std::array<std::string, view_batch_limit> update_controls;
    std::array<ViewTransferKey, view_batch_limit> installed;
    for (size_t i = 0; i < count; ++i) {
        const auto& peer = transport.connections[connections[i]];
        const auto& state = staged[i];
        const bool delta = std::holds_alternative<AreaSpatialDelta>(snapshots[i]) || std::holds_alternative<AreaTileDelta>(snapshots[i]) || std::holds_alternative<AreaMembershipDelta>(snapshots[i]);
        if (state.begin.key.context.world != transport.world->incarnation
            || (!delta && state.begin.key.context.subscription <= peer.last_view_subscription)
            || bytes > transport_view_bytes_limit || state.bytes.capacity() + 1 > transport_view_bytes_limit - bytes) {
            diagnostic = "Stale view offer or host view storage limit exceeded";
            return false;
        }
        bytes += state.bytes.capacity() + 1;
        if (!encode_view_transfers(std::span{&state.begin, 1}, std::span{&announcements[i], 1}, diagnostic)) { return false; }
        if (delta) {
            const auto found = std::ranges::find_if(peer.subscriptions.rows, [&](const auto& row) {
                return row.accepted.key.kind == ViewKind::area && row.accepted.spatial_updates
                    && row.accepted.key.context.world == state.begin.key.context.world
                    && row.accepted.key.context.subscription == state.begin.key.context.subscription;
            });
            ViewSnapshot expected;
            ViewSpatialUpdateStatus status;
            if (!transport.view_authority || found == peer.subscriptions.rows.end()
                || !select_view_area_updates(*transport.view_authority, {&peer.subscriptions, 1}, {&found->accepted.key, 1}, {&expected, 1}, {&status, 1}, detail::network_time_ms())
                || status != ViewSpatialUpdateStatus::ready || !same_area_delta(expected, snapshots[i])) {
                diagnostic = "Spatial offer does not match a negotiated current subscription update";
                return false;
            }
            installed[i] = found->accepted.key;
            auto control = found->accepted;
            control.key = state.begin.key;
            control.spatial_updates = false;
            control.tile_updates = false;
            control.membership_updates = false;
            control.op = ViewInterestOp::accepted;
            if (!encode_view_interests({&control, 1}, {&update_controls[i], 1}, diagnostic)) { return false; }
        }
    }
    bool ok = true;
    for (size_t i = 0; i < count; ++i) {
        auto& peer = transport.connections[connections[i]];
        if (!update_controls[i].empty()) {
            ViewSpatialUpdateStatus status;
            if (!begin_view_area_updates(*transport.view_authority, {&peer.subscriptions, 1}, {&installed[i], 1}, {&staged[i].begin.key, 1}, {&status, 1}, detail::network_time_ms())
                || status != ViewSpatialUpdateStatus::ready) {
                sent[i] = false;
                ok = false;
                disconnect(transport, peer, "Spatial offer changed during publication");
                continue;
            }
        } else {
            peer.last_view_subscription = staged[i].begin.key.context.subscription;
        }
        staged[i].window_bytes = peer.view_transfer_window;
        auto* target_slot = vacant_view_send(peer);
        if (!target_slot) {
            sent[i] = false;
            ok = false;
            disconnect(transport, peer, "View send slot exhausted during publication");
            continue;
        }
        *target_slot = std::move(staged[i]);
        sent[i] = (update_controls[i].empty() || send(transport, peer, update_controls[i])) && send(transport, peer, announcements[i]);
        if (sent[i]) {
            pump_view_send(transport, peer);
            sent[i] = !peer.closed;
        }
        ok = ok && sent[i];
    }
    if (!ok) { diagnostic = "View announcement send failed; affected peers closed"; }
    return ok;
}

bool pump_transport(Transport& transport, TransportStats& stats)
{
    stats = {};
    if (active_transport != &transport || !transport.sockets) { return false; }
    const bool edit_workspace_attached = transport.run_mode == RunMode::edit_workspace && transport.workspace != nullptr;
    if ((transport.authoring && transport.authoring->fenced())
        || transport.world->service_generation != kernel::services().generation()
        || (transport.view_authority && (transport.view_authority->world != transport.world->incarnation || transport.view_authority->service_generation != transport.world->service_generation || (edit_workspace_attached && transport.view_authority->sequence != static_cast<uint64_t>(transport.workspace->commit_sequence()))))
        || (edit_workspace_attached && (!transport.workspace->ready() || transport.workspace->token() != transport.workspace_context.store_token || transport.world->incarnation != transport.workspace_context.world))) {
        for (auto& connection : transport.connections) {
            disconnect(transport, connection, "Workspace or services replaced; reconnect required");
        }
        remove_closed_connections(transport, stats);
        return false;
    }
    transport.sockets->RunCallbacks();
    expire_transport_placement_previews(transport, detail::network_time_ms());
    const auto now = std::chrono::steady_clock::now();
    if (transport.broker_connected && !transport.broker_registered) {
        const std::array input{BrokerMessage{.kind = BrokerMessageKind::register_member,
            .token = transport.broker.credential,
            .world = transport.world->incarnation,
            .port = transport.port}};
        transport.broker_registered = true;
        if (!send_broker_messages(transport, input)) { transport.broker_failed = true; }
    }
    if (transport.broker_connection != k_HSteamNetConnection_Invalid && !transport.broker_ready
        && now - transport.broker_opened >= std::chrono::seconds(5)) {
        transport.broker_failed = true;
    }
    for (uint32_t index = 0; index < transport.connections.size(); ++index) {
        auto& connection = transport.connections[index];
        if (!connection.closed && connection.workspace_discover_pending && transport.workspace && transport.authoring) {
            connection.workspace_discover_pending = false;
            process_workspace(transport, connection, WorkspaceStreamMessage{}, stats);
        }
        if (connection.session_index != UINT32_MAX
            && connection.grant_generation != transport.world->sessions[connection.session_index].generation) {
            disconnect(transport, connection, "Grant changed; re-admission required");
        }
        for (size_t s = 0; s < transport_view_send_slots; ++s) {
            const auto& slot = connection_view_send_slot(connection, s);
            if (slot.phase == ViewTransferPhase::active && slot.begin.key.context.world != transport.world->incarnation) {
                disconnect(transport, connection, "World replaced; reconnect required");
                break;
            }
        }
        if (!connection.closed && !transport.browser_publication.empty() && connection.dependencies_ready
            && (connection.browser_acked_revision < transport.browser_publication_revision
                || (connection.browser_retry_request && connection.browser_retry_revision < transport.browser_publication_revision))) {
            const auto elapsed = detail::network_time_ms();
            if (elapsed < connection.browser_progress_ms || elapsed - connection.browser_progress_ms >= view_transfer_lease_ms) {
                disconnect(transport, connection, "Browser publication acknowledgment timed out");
            }
        }
        flush_browser_messages(transport, connection);
        drain_native_controls(transport, index, stats);
        schedule_spatial_updates(transport, index);
        reconcile_interests(transport, connection);
        pump_view_send(transport, connection);
        const auto expire_now = detail::network_time_ms();
        for (size_t s = 0; s < transport_view_send_slots; ++s) {
            auto& slot = connection_view_send_slot(connection, s);
            if (slot.phase != ViewTransferPhase::active) { continue; }
            ViewTransferStatus view_status;
            expire_view_sends(std::span{&slot, 1}, std::span{&view_status, 1}, expire_now);
            if (view_status == ViewTransferStatus::expired) {
                disconnect(transport, connection, "View transfer timed out; resubscribe");
                break;
            }
        }
        if (transport.broker_failed || (connection.session_index == UINT32_MAX && now - connection.opened > std::chrono::seconds(5))) {
            disconnect(transport, connection, transport.broker_failed ? "Broker link lost; re-admission required" : "Authentication timeout");
        }
    }
    remove_closed_connections(transport, stats);
    finish_browser_publication(transport);
    if (transport.broker_failed) { return false; }
    const auto pump_start = std::chrono::steady_clock::now();
    const uint32_t drain_limit = transport.max_messages_per_pump ? transport.max_messages_per_pump : transport_edit_messages_per_pump;
    uint32_t drained = 0;
    while (drained < drain_limit && !transport.broker_failed) {
        detail::ReceivedMessages messages;
        const int batch_cap = static_cast<int>(std::min<size_t>(messages.rows.size(), drain_limit - drained));
        const int count = transport.sockets->ReceiveMessagesOnPollGroup(transport.poll_group, messages.rows.data(), batch_cap);
        if (count < 0) { return false; }
        if (count == 0) { break; }
        drained += static_cast<uint32_t>(count);
        for (int i = 0; i < count; ++i) {
            auto*& received = messages.rows[static_cast<size_t>(i)];
            const auto handle = received->m_conn;
            std::array<Status, 1> result{Status::invalid_input};
            const bool from_broker = handle == transport.broker_connection;
            std::array<BrowserMessage, 1> browser_requests;
            bool browser_request = false;
            bool workspace_request = false;
            bool view_request = false;
            bool interest_request = false;
            bool intent_request = false;
            bool capture_request = false;
            bool sim_command_request = false;
            SimCommandPacket sim_commands;
            WorkspaceCaptureQuery capture;
            WorkspaceIntent intent;
            std::array<ViewInterestMessage, 1> interest_requests;
            std::array<ViewTransferMessage, 1> view_requests;
            std::array<WorkspaceClientMessage, 1> workspace_requests;
            std::array<ClientMessage, 1> decoded;
            std::array<BrokerReply, 1> replies;
            if (received->m_cbSize > 0 && received->m_cbSize <= static_cast<int>(max_message_bytes)) {
                const std::array input{std::string_view{static_cast<const char*>(received->m_pData), static_cast<size_t>(received->m_cbSize)}};
                if (from_broker) {
                    decode_broker_replies(input, replies, result);
                } else if (input[0].starts_with("RNSC")) {
                    sim_command_request = true;
                    std::string error;
                    if (decode_sim_commands(input, std::span{&sim_commands, 1}, error)) {
                        result[0] = Status::ok;
                    } else {
                        VLOG_F(1, "[server/transport] invalid RNSC command packet: {}", error);
                    }
                } else if (input[0].starts_with("RNWQ")) {
                    capture_request = true;
                    std::string error;
                    if (decode_workspace_capture_queries(input, {&capture, 1}, error)) {
                        result[0] = Status::ok;
                    } else {
                        VLOG_F(1, "[server/transport] invalid workspace capture query: {}", error);
                    }
                } else if (input[0].starts_with("RNWI")) {
                    intent_request = true;
                    std::string error;
                    if (decode_workspace_intents(input, {&intent, 1}, error)) {
                        result[0] = Status::ok;
                    } else {
                        VLOG_F(1, "[server/transport] invalid workspace intent: {}", error);
                    }
                } else if (input[0].starts_with("RNVI")) {
                    interest_request = true;
                    std::string error;
                    if (decode_view_interests(input, interest_requests, error)) {
                        result[0] = Status::ok;
                    } else {
                        VLOG_F(1, "[server/transport] invalid view interest: {}", error);
                    }
                } else if (input[0].starts_with("RNWT")) {
                    view_request = true;
                    std::string error;
                    if (decode_view_transfers(input, view_requests, error)) {
                        result[0] = Status::ok;
                    } else {
                        VLOG_F(1, "[server/transport] invalid view transfer: {}", error);
                    }
                } else {
                    browser_request = decode_browser_messages(input, browser_requests);
                    if (browser_request) {
                        result[0] = Status::ok;
                    } else if (decode_workspace_client_messages(input, workspace_requests)) {
                        workspace_request = true;
                        result[0] = Status::ok;
                    } else {
                        decode_client_messages(input, decoded, result);
                    }
                }
            }
            bool deferred_native = false;
            if (!from_broker && result[0] == Status::ok
                && (interest_request || view_request || (browser_request && native_browser_message(browser_requests[0].kind)))) {
                const auto peer_index = transport.connection_indices.find(handle);
                if (peer_index != transport.connection_indices.end()) {
                    auto& peer = transport.connections[peer_index->second];
                    if (!peer.closed && peer.session_index != UINT32_MAX && peer.dependencies_ready
                        && (!peer.native_controls.empty() || !native_control_capacity(transport, peer))) {
                        deferred_native = true;
                        const std::string_view wire{static_cast<const char*>(received->m_pData), static_cast<size_t>(received->m_cbSize)};
                        if (!defer_native_control(transport, peer, wire)) { ++stats.rejected; }
                    }
                }
            }
            received->Release();
            received = nullptr;
            ++stats.received;
            if (from_broker) {
                if (result[0] == Status::ok) {
                    accept_redemptions(transport, replies);
                } else {
                    transport.broker_failed = true;
                }
                continue;
            }
            if (transport.broker_failed || deferred_native) { continue; }
            const auto found = transport.connection_indices.find(handle);
            if (found == transport.connection_indices.end()) { continue; }
            auto& connection = transport.connections[found->second];
            if (connection.closed) { continue; }
            if (!browser_request && !view_request && !interest_request && !sim_command_request && !detail::connection_has_capacity(*transport.sockets, connection.handle)) {
                disconnect(transport, connection, "Slow consumer; reconnect and inspect state");
                ++stats.rejected;
            } else if (sim_command_request) {
                if (result[0] != Status::ok
                    || !transport.sim_runtime
                    || transport.run_mode == RunMode::edit_workspace
                    || connection.session_index == UINT32_MAX
                    || !connection.dependencies_ready
                    || sim_commands.world != transport.world->incarnation) {
                    ++stats.rejected;
                } else {
                    std::vector<Status> cmd_statuses(sim_commands.commands.size(), Status::invalid_input);
                    SimCommandAdmissionStats admit_stats{};
                    enqueue_sim_commands(*transport.sim_runtime, connection.session_index,
                        sim_commands.commands, cmd_statuses, &admit_stats);
                    stats.rejected += static_cast<uint32_t>(
                        admit_stats.rejected_paused + admit_stats.rejected_unauthorized
                        + admit_stats.rejected_stale + admit_stats.rejected_invalid
                        + admit_stats.rejected_overflow);
                }
            } else if (interest_request) {
                if (result[0] != Status::ok || connection.session_index == UINT32_MAX || !connection.dependencies_ready) {
                    disconnect(transport, connection, "Invalid or unadmitted view interest");
                    ++stats.rejected;
                } else {
                    process_interest(transport, found->second, interest_requests[0]);
                }
            } else if (view_request) {
                if (result[0] != Status::ok || connection.session_index == UINT32_MAX || !connection.dependencies_ready) {
                    disconnect(transport, connection, "Invalid or unadmitted view request");
                    ++stats.rejected;
                    continue;
                }
                process_view_request(transport, connection, view_requests[0], stats);
            } else if (result[0] != Status::ok) {
                send_status(transport, connection, result[0]);
                ++stats.rejected;
            } else if (capture_request) {
                process_capture(transport, connection, capture, stats);
            } else if (intent_request) {
                process_intent(transport, connection, intent, stats);
            } else if (workspace_request) {
                process_workspace(transport, connection, workspace_requests[0], stats);
            } else if (browser_request) {
                if (process_catalog_view(transport, found->second, browser_requests[0])) { continue; }
                if (!transport.browser || !connection.dependencies_ready || connection.session_index == UINT32_MAX) {
                    send_status(transport, connection, Status::invalid_input);
                    ++stats.rejected;
                } else {
                    process_browser_request(transport, connection, browser_requests[0], stats);
                }
            } else {
                process(transport, connection, decoded[0], stats);
            }
        }
        if (count < batch_cap) { break; }
        if (transport.max_pump_ns != 0) {
            const auto elapsed_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - pump_start)
                                        .count();
            if (elapsed_ns >= 0 && static_cast<uint64_t>(elapsed_ns) >= transport.max_pump_ns) {
                break;
            }
        }
    }
    if (transport.broker_failed) {
        for (auto& connection : transport.connections) {
            disconnect(transport, connection, "Invalid broker link; re-admission required");
        }
    }
    remove_closed_connections(transport, stats);
    finish_browser_publication(transport);
    if (transport.catalog_views) {
        std::string error;
        if (!release_catalog_views(*transport.catalog_views, error)) { return false; }
        for (auto& peer : transport.connections) {
            std::erase_if(peer.subscriptions.grant.areas, [&](ObjectHandle area) {
                return std::ranges::none_of(transport.view_authority->roots, [&](const auto& root) {
                    return root.source.document && root.source.object == area;
                });
            });
        }
    }
    return !transport.broker_failed;
}

void close_transport(Transport& transport)
{
    if (active_transport != &transport) { return; }
    for (auto& connection : transport.connections) {
        disconnect(transport, connection, "Server shutdown");
        if (transport.sim_runtime && connection.session_index != UINT32_MAX) {
            release_sim_session_on_disconnect(*transport.sim_runtime, connection.session_index);
        }
        revoke_session(transport, connection.session_index);
    }
    if (transport.listener != k_HSteamListenSocket_Invalid) { transport.sockets->CloseListenSocket(transport.listener); }
    if (transport.broker_connection != k_HSteamNetConnection_Invalid) {
        transport.sockets->CloseConnection(transport.broker_connection, 0, "Host shutdown", false);
    }
    if (transport.poll_group != k_HSteamNetPollGroup_Invalid) { transport.sockets->DestroyPollGroup(transport.poll_group); }
    active_transport = nullptr;
    detail::release_network();
    transport = {};
}

} // namespace nw::server
