#include "browser_connection.hpp"

#include <nlohmann/json.hpp>
#include <nw/server/protocol_json.hpp>

namespace nw::toolset {
namespace {
bool send(BrowserConnection& c, std::string_view bytes)
{
    const std::array input{server::detail::NetworkSend{c.connection, bytes}};
    std::array<bool, 1> output{};
    return server::detail::send_network_messages(*c.sockets, input, output) && output[0];
}
}
BrowserConnection::~BrowserConnection() { close_browser_connection(*this); }
void close_browser_connection(BrowserConnection& c)
{
    suspend_browser_authoring(c.authoring);
    c.preview = {};
    BrowserViews released;
    std::swap(c.views, released);
    if (!c.sockets) { return; }
    if (c.connection != k_HSteamNetConnection_Invalid) { c.sockets->CloseConnection(c.connection, 0, "Client disconnected", false); }
    server::detail::release_network();
    c.sockets = nullptr;
    c.connection = k_HSteamNetConnection_Invalid;
    c.greeted = false;
    c.token = {};
}

bool connect_browser(BrowserConnection& c, BrowserSession& s, uint16_t port,
    const server::AccessToken& token, std::string& error)
{
    if (c.sockets || !port || s.phase != BrowserPhase::connecting) {
        error = "Invalid browser connection";
        return false;
    }
    c.sockets = server::detail::acquire_network(error);
    if (!c.sockets) { return false; }
    SteamNetworkingIPAddr address;
    address.SetIPv4(0x7f000001, port);
    std::array<SteamNetworkingConfigValue_t, 7> options;
    options[0].SetInt32(k_ESteamNetworkingConfig_SendBufferSize, server::detail::network_queue_bytes);
    options[1].SetInt32(k_ESteamNetworkingConfig_RecvBufferSize, server::detail::network_queue_bytes);
    options[2].SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32_t>(server::max_message_bytes));
    options[3].SetInt32(k_ESteamNetworkingConfig_TimeoutInitial, 5000);
    options[4].SetInt32(k_ESteamNetworkingConfig_TimeoutConnected, 15000);
    options[5].SetInt32(k_ESteamNetworkingConfig_SendRateMin, 256 * 1024);
    options[6].SetInt32(k_ESteamNetworkingConfig_SendRateMax, 16 * 1024 * 1024);
    c.connection = c.sockets->ConnectByIPAddress(address, static_cast<int>(options.size()), options.data());
    if (c.connection == k_HSteamNetConnection_Invalid) {
        close_browser_connection(c);
        error = "Cannot connect to server";
        return false;
    }
    c.token = token;
    c.last_progress = server::detail::network_time_ms();
    return true;
}

bool browser_connection_low_rtt(const BrowserConnection& c) noexcept
{
    if (!c.sockets || c.connection == k_HSteamNetConnection_Invalid || !c.greeted) { return false; }
    SteamNetConnectionRealTimeStatus_t status{};
    if (c.sockets->GetConnectionRealTimeStatus(c.connection, &status, 0, nullptr) != k_EResultOK) {
        return false;
    }
    // m_nPing is -1 before RTT is measured, or >= 0 ms once sampled.
    // Only allow sub-frame spin-waiting on loopback / LAN (<= 5 ms RTT).
    return status.m_nPing >= 0 && status.m_nPing <= 5;
}

bool pump_browser_connection(BrowserConnection& c, BrowserSession& s)
{
    if (!c.sockets) { return false; }
    auto fail = [&](std::string error) {
        fail_browser_session(s, std::move(error));
        close_browser_connection(c);
        return false;
    };
    if (c.views.world && (s.phase != BrowserPhase::ready || c.views.world != s.dependencies.world || c.views.generation != s.generation)) {
        return fail("View session changed; reconnect to browse again");
    }
    c.sockets->RunCallbacks();
    SteamNetConnectionInfo_t info{};
    if (!c.sockets->GetConnectionInfo(c.connection, &info)
        || info.m_eState == k_ESteamNetworkingConnectionState_ClosedByPeer
        || info.m_eState == k_ESteamNetworkingConnectionState_ProblemDetectedLocally) { return fail("Server connection closed; reconnect to browse again"); }
    const auto now = server::detail::network_time_ms();
    if (now - c.last_progress > 30000 && (s.pending || s.retired || s.phase != BrowserPhase::ready)) { return fail("Server startup or transfer timed out"); }
    if (browser_authoring_waiting(c.authoring) && now - c.authoring.last_progress > 30000) { return fail("Authoring response timed out; reconnect to reconcile the outcome"); }
    if (info.m_eState != k_ESteamNetworkingConnectionState_Connected) { return true; }
    if (!c.greeted) {
        nlohmann::json hello{{"version", server::protocol_version}, {"kind", "hello"}};
        if (c.token != server::AccessToken{}) {
            std::array<std::string, 1> tokens;
            server::encode_access_tokens(std::span{&c.token, 1}, tokens);
            hello["token"] = tokens[0];
        }
        if (!send(c, hello.dump())) { return fail("Cannot send server greeting"); }
        c.greeted = true;
        c.token = {};
    }
    server::detail::ReceivedMessages messages;
    const int count = c.sockets->ReceiveMessagesOnConnection(c.connection, messages.rows.data(), static_cast<int>(messages.rows.size()));
    if (count < 0) { return fail("Cannot receive server messages"); }
    for (int i = 0; i < count; ++i) {
        auto*& received = messages.rows[static_cast<size_t>(i)];
        if (received->m_cbSize <= 0 || received->m_cbSize > static_cast<int>(server::max_message_bytes)) { return fail("Invalid server message size"); }
        const std::string bytes{static_cast<const char*>(received->m_pData), static_cast<size_t>(received->m_cbSize)};
        received->Release();
        received = nullptr;
        const std::array<std::string_view, 1> input{bytes};
        if (s.phase == BrowserPhase::connecting) {
            std::array<server::ModuleDependencyMessage, 1> dependency;
            std::string error;
            if (!server::decode_module_dependencies(input, dependency)) { return fail("Invalid dependency declaration or authentication rejected"); }
            if (!validate_browser_dependencies(dependency[0], error)) { return fail(std::move(error)); }
            s.dependencies = std::move(dependency[0]);
            s.phase = BrowserPhase::dependencies;
            s.changed = true;
            const nlohmann::json ready{{"version", server::protocol_version}, {"kind", "dependencies_ready"}, {"world", std::to_string(s.dependencies.world)}};
            if (!send(c, ready.dump())) { return fail("Cannot acknowledge module dependencies"); }
        } else if (bytes.starts_with("RNWC")) {
            server::WorkspaceCaptureReply reply;
            std::string error;
            if (!server::decode_workspace_capture_replies(input, {&reply, 1}, error)
                || !accept_browser_captures(c.authoring, {&reply, 1}, now, error)) { return fail(std::move(error)); }
            if (reply.status == server::WorkspaceCaptureStatus::ready && reply.preview_area != ObjectHandle{}) {
                const server::ViewTransferKey key{server::ViewKind::object_visuals,
                    {reply.assignments.propsets.world, reply.request, reply.preview_sequence}};
                if (!expect_browser_preview(c.preview, c.views, key, reply.preview_area,
                        c.authoring.capture->preview_sources.size(), now, error)) { return fail(std::move(error)); }
            }
        } else if (bytes.starts_with("RNWT") && bytes.size() >= 8
            && static_cast<uint8_t>(bytes[7]) == static_cast<uint8_t>(server::ViewKind::object_visuals)) {
            // RNWT kind byte dispatch only; full header and payload validation follows.
            server::ViewTransferMessage message;
            std::string error;
            if (!server::decode_view_transfers(input, {&message, 1}, error)
                || !receive_browser_preview(c.preview, message, now, error)) { return fail(std::move(error)); }
        } else if (bytes.starts_with("RNVI") || bytes.starts_with("RNWT")) {
            std::string error;
            if (!receive_browser_view_messages(c.views, input, now, error)) { return fail(std::move(error)); }
        } else {
            nlohmann::json document;
            if (!server::detail::read_json(bytes, document)) { return fail("Invalid server control JSON"); }
            if (c.authoring.phase == BrowserAuthoringPhase::discovering && document.contains("kind") && document["kind"] == "error"
                && document.contains("version") && document["version"] == server::protocol_version
                && document.contains("status") && document["status"] == "unavailable") {
                c.authoring.phase = BrowserAuthoringPhase::failed;
                c.authoring.diagnostic = "This server has not enabled editing";
                continue;
            }
            const auto protocol = document.find("protocol");
            if (protocol != document.end() && *protocol == "workspace") {
                server::WorkspaceServerMessage message;
                std::string error;
                if (!server::decode_workspace_server_documents({&document, 1}, {&message, 1})
                    || !accept_browser_authoring(c.authoring, {&message, 1}, now, error)) {
                    return fail(error.empty() ? "Invalid authoring control message" : std::move(error));
                }
                c.last_progress = now;
                continue;
            }
            std::array<server::BrowserMessage, 1> replies;
            if (!server::decode_browser_documents({&document, 1}, replies)) { return fail("Server browser protocol is invalid or incompatible (client requires version " + std::to_string(server::browser_version) + ")"); }
            switch (replies[0].kind) {
            case server::BrowserMessageKind::view_capabilities:
            case server::BrowserMessageKind::area_failed:
            case server::BrowserMessageKind::module_failed:
            case server::BrowserMessageKind::object_failed: {
                std::string error;
                if (!receive_browser_view_messages(c.views, input, now, error)) { return fail(std::move(error)); }
                break;
            }
            case server::BrowserMessageKind::ready:
            case server::BrowserMessageKind::catalog:
            case server::BrowserMessageKind::chunks:
            case server::BrowserMessageKind::resource_patch:
            case server::BrowserMessageKind::resource_retry:
                if (!accept_browser_messages(s, replies)) {
                    close_browser_connection(c);
                    return false;
                }
                break;
            default:
                return fail("Unexpected server browser message kind");
            }
        }
        c.last_progress = now;
    }
    if (auto request = next_browser_request(s)) {
        std::array<std::string, 1> encoded;
        if (!server::encode_browser_messages(std::span{&*request, 1}, encoded) || !send(c, encoded[0])) { return fail("Cannot request server resources"); }
        c.last_progress = now;
    }
    // Drain queued parallel view controls & receipts in the same pump pass
    // (bounded by 4 batches of 4 = 16 messages per pump).
    std::string error;
    for (int batch = 0; batch < 4; ++batch) {
        std::array<std::string, 4> view_messages;
        if (!next_browser_view_messages(c.views, view_messages, now, error)) { return fail(std::move(error)); }
        bool any = false;
        for (const auto& bytes : view_messages) {
            if (!bytes.empty()) {
                any = true;
                if (!send(c, bytes)) { return fail("Cannot send view control"); }
            }
        }
        if (!any) { break; }
    }
    std::string preview_message;
    if (!next_browser_preview_message(c.preview, c.views, preview_message, now, error)) { return fail(std::move(error)); }
    if (!preview_message.empty() && !send(c, preview_message)) { return fail("Cannot send preview control"); }
    if (!c.authoring.outgoing.empty()) {
        if (s.phase != BrowserPhase::ready || c.authoring.world != s.dependencies.world) { return fail("Authoring session differs from the ready browser"); }
        if (!send(c, c.authoring.outgoing)) { return fail("Cannot send authoring control; reconnect to reconcile the outcome"); }
        c.authoring.outgoing.clear();
    }
    return true;
}
} // namespace nw::toolset
