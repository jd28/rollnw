#include "live_connection.hpp"

#include "browser_session.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/log.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/server/browser_protocol.hpp>
#include <nw/server/protocol_json.hpp>
#include <nw/util/string.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <vector>

namespace nw::toolset {
namespace {

constexpr uint64_t k_live_handshake_timeout_ms = 30000;
constexpr int k_max_receive_batches_per_pump = 8;
constexpr size_t k_max_command_packets_per_pump = 16;

bool send_raw(LiveConnection& conn, std::string_view bytes)
{
    if (!conn.sockets || conn.connection == k_HSteamNetConnection_Invalid || bytes.empty()) {
        return false;
    }
    const std::array input{server::detail::NetworkSend{conn.connection, bytes}};
    std::array<bool, 1> output{};
    return server::detail::send_network_messages(*conn.sockets, input, output) && output[0];
}

bool parse_endpoint_address(std::string_view endpoint, SteamNetworkingIPAddr& out_addr, std::string& error)
{
    error.clear();
    if (endpoint.empty() || endpoint.size() > 256) {
        error = "Invalid live server endpoint";
        return false;
    }
    const size_t colon = endpoint.rfind(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= endpoint.size()) {
        error = "Endpoint must include host:port";
        return false;
    }

    const std::string_view host = endpoint.substr(0, colon);
    const std::string_view port_text = endpoint.substr(colon + 1);

    uint16_t port = 0;
    const auto [port_end, port_ec] = std::from_chars(port_text.data(), port_text.data() + port_text.size(), port);
    if (port_ec != std::errc{} || port_end != port_text.data() + port_text.size() || port == 0) {
        error = "Invalid port in live server endpoint";
        return false;
    }

    uint32_t ipv4 = 0;
    if (host == "localhost") {
        ipv4 = 0x7f000001u;
    } else {
        std::string_view rem = host;
        for (int octet_index = 0; octet_index < 4; ++octet_index) {
            const size_t dot = rem.find('.');
            if (octet_index < 3 && dot == std::string_view::npos) {
                error = "Invalid IPv4 host in live server endpoint";
                return false;
            }
            if (octet_index == 3 && dot != std::string_view::npos) {
                error = "Invalid IPv4 host in live server endpoint";
                return false;
            }
            const std::string_view part = (dot == std::string_view::npos) ? rem : rem.substr(0, dot);
            if (part.empty() || part.size() > 3) {
                error = "Invalid IPv4 host in live server endpoint";
                return false;
            }
            uint32_t value = 0;
            const auto [end, ec] = std::from_chars(part.data(), part.data() + part.size(), value);
            if (ec != std::errc{} || end != part.data() + part.size() || value > 255u) {
                error = "Invalid IPv4 host in live server endpoint";
                return false;
            }
            ipv4 = (ipv4 << 8) | value;
            if (dot != std::string_view::npos) {
                rem.remove_prefix(dot + 1);
            }
        }
    }

    out_addr.Clear();
    out_addr.SetIPv4(ipv4, port);
    return true;
}

bool connect_with_address(LiveConnection& conn, LivePlaySession& session,
    const SteamNetworkingIPAddr& address, const server::AccessToken& token,
    server::SimSessionRole requested_role, std::string& error)
{
    error.clear();
    if (conn.sockets || conn.connection != k_HSteamNetConnection_Invalid) {
        error = "Live connection is already active";
        return false;
    }

    reset_live_session(session);
    session.phase = LiveSessionPhase::connecting;

    conn.sockets = server::detail::acquire_network(error);
    if (!conn.sockets) {
        fail_live_session(session, error);
        conn.phase = LiveConnectionPhase::failed;
        conn.diagnostic = error;
        return false;
    }

    std::array<SteamNetworkingConfigValue_t, 7> options;
    options[0].SetInt32(k_ESteamNetworkingConfig_SendBufferSize, server::detail::network_queue_bytes);
    options[1].SetInt32(k_ESteamNetworkingConfig_RecvBufferSize, server::detail::network_queue_bytes);
    options[2].SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32_t>(server::max_message_bytes));
    options[3].SetInt32(k_ESteamNetworkingConfig_TimeoutInitial, 5000);
    options[4].SetInt32(k_ESteamNetworkingConfig_TimeoutConnected, 15000);
    options[5].SetInt32(k_ESteamNetworkingConfig_SendRateMin, 256 * 1024);
    options[6].SetInt32(k_ESteamNetworkingConfig_SendRateMax, 16 * 1024 * 1024);

    conn.connection = conn.sockets->ConnectByIPAddress(address, static_cast<int>(options.size()), options.data());
    if (conn.connection == k_HSteamNetConnection_Invalid) {
        disconnect_live(conn, nullptr);
        error = "Cannot connect to live server";
        fail_live_session(session, error);
        conn.phase = LiveConnectionPhase::failed;
        conn.diagnostic = error;
        return false;
    }

    conn.phase = LiveConnectionPhase::connecting;
    conn.area_view_phase = LiveAreaViewPhase::idle;
    conn.greeted = false;
    conn.requested_role = requested_role;
    conn.token = token;
    conn.last_progress_ms = server::detail::network_time_ms();
    conn.next_view_request_id = 1;
    conn.capabilities_request_id = 0;
    conn.area_open_request_id = 0;
    conn.view_capabilities = 0;
    conn.accepted_area_view = {};
    conn.area_view_receiver = {};
    conn.diagnostic.clear();
    return true;
}

std::filesystem::path resolve_live_tlk_path(std::string_view tlk_name,
    const nw::Vector<std::filesystem::path>& roots)
{
    std::filesystem::path name{tlk_name};
    if (name.extension().empty()) {
        name += ".tlk";
    }
    for (const auto& root : roots) {
        if (root.empty()) {
            continue;
        }
        const auto direct = root / name;
        std::error_code ec;
        if (std::filesystem::is_regular_file(direct, ec)) {
            return direct;
        }
        for (std::filesystem::directory_iterator it{root, ec}, end; !ec && it != end; it.increment(ec)) {
            if (nw::string::icmp(it->path().filename().string(), name.string())) {
                return it->path();
            }
        }
    }
    return {};
}

bool mount_live_dependencies(const server::ModuleDependencyMessage& dep,
    const std::filesystem::path& project_root, std::string& error)
{
    error.clear();
    if (dep.haks.empty() && dep.tlk.empty()) {
        return true;
    }

    nw::kernel::ModuleLoadOptions opts = project_root.empty()
        ? nw::kernel::ModuleLoadOptions{}
        : nw::kernel::module_load_options_for_project(project_root);
    if (opts.hak_roots.empty()) {
        opts.hak_roots.push_back(nw::kernel::config().user_path() / "hak");
    }
    if (opts.tlk_roots.empty()) {
        opts.tlk_roots.push_back(nw::kernel::config().user_path() / "tlk");
    }

    try {
        // Preflight in isolated cold owners before mutating active kernel services.
        if (!dep.haks.empty()) {
            nw::ResourceManager probe{nw::kernel::global_allocator()};
            if (probe.load_module_haks(dep.haks, opts.hak_roots) != dep.haks.size()) {
                error = "Missing or invalid required module HAKs (see resource log)";
                return false;
            }
        }
        std::filesystem::path tlk_path;
        if (!dep.tlk.empty()) {
            tlk_path = resolve_live_tlk_path(dep.tlk, opts.tlk_roots);
            nw::kernel::Strings probe_strings{nw::kernel::global_allocator()};
            if (tlk_path.empty() || !probe_strings.load_custom_tlk(tlk_path)) {
                error = "Missing or invalid custom TLK: " + dep.tlk;
                return false;
            }
        }

        // Mount into the live client kernel so tilesets, 2DAs, models, textures,
        // and profile visual resolvers see module HAKs and custom TLK.
        auto& resman = nw::kernel::resman();
        if (!dep.haks.empty() && resman.module_hak_count() == 0) {
            if (resman.load_module_haks(dep.haks, opts.hak_roots) != dep.haks.size()) {
                error = "Failed to mount required module HAKs into client resource manager";
                return false;
            }
        }
        if (!tlk_path.empty()) {
            if (!nw::kernel::strings().load_custom_tlk(tlk_path)) {
                error = "Failed to load custom TLK into client strings service: " + dep.tlk;
                return false;
            }
        }
        nw::kernel::twodas().clear();
        nw::kernel::services().initialize(nw::kernel::ServiceInitTime::module_post_load);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool send_browser_control(LiveConnection& conn, const server::BrowserMessage& message, std::string& error)
{
    std::array<std::string, 1> encoded;
    if (!server::encode_browser_messages(std::span{&message, 1}, encoded)) {
        error = "Cannot encode browser view control message";
        return false;
    }
    if (!send_raw(conn, encoded[0])) {
        error = "Cannot send browser view control message";
        return false;
    }
    return true;
}

} // namespace

LiveConnection::~LiveConnection()
{
    disconnect_live(*this, nullptr);
}

void disconnect_live(LiveConnection& conn, LivePlaySession* session) noexcept
{
    if (conn.sockets) {
        if (conn.connection != k_HSteamNetConnection_Invalid) {
            conn.sockets->CloseConnection(conn.connection, 0, "Client disconnected", false);
        }
        server::detail::release_network();
    }
    conn.sockets = nullptr;
    conn.connection = k_HSteamNetConnection_Invalid;
    conn.greeted = false;
    conn.requested_role = server::SimSessionRole::player;
    conn.token = {};
    conn.last_progress_ms = 0;
    conn.capabilities_request_id = 0;
    conn.area_open_request_id = 0;
    conn.view_capabilities = 0;
    conn.accepted_area_view = {};
    conn.area_view_receiver = {};
    if (conn.phase != LiveConnectionPhase::failed) {
        conn.phase = LiveConnectionPhase::disconnected;
    }
    if (conn.area_view_phase != LiveAreaViewPhase::failed) {
        conn.area_view_phase = LiveAreaViewPhase::idle;
    }
    if (session && session->phase != LiveSessionPhase::failed) {
        session->phase = LiveSessionPhase::disconnected;
    }
}

bool connect_live(LiveConnection& conn, LivePlaySession& session, uint16_t port,
    const server::AccessToken& token, std::string& error,
    server::SimSessionRole requested_role)
{
    if (port == 0) {
        error = "Invalid live server port";
        return false;
    }
    SteamNetworkingIPAddr address;
    address.Clear();
    address.SetIPv4(0x7f000001, port);
    return connect_with_address(conn, session, address, token, requested_role, error);
}

bool connect_live_endpoint(LiveConnection& conn, LivePlaySession& session,
    std::string_view endpoint, const server::AccessToken& token, std::string& error,
    server::SimSessionRole requested_role)
{
    SteamNetworkingIPAddr address;
    if (!parse_endpoint_address(endpoint, address, error)) {
        return false;
    }
    return connect_with_address(conn, session, address, token, requested_role, error);
}

bool request_live_area_view(LiveConnection& conn, const LivePlaySession& session, std::string& error)
{
    error.clear();
    if (!conn.sockets || conn.phase != LiveConnectionPhase::ready) {
        error = "Live connection is not ready";
        return false;
    }
    if (session.world == 0 || session.catalog_generation == 0 || session.area_document_id == 0) {
        error = "Live session does not advertise an area view document";
        return false;
    }

    // Close any prior area view subscription before opening the new area so
    // server view_interest_limit and view_root_limit stay bounded across jumps.
    if (conn.accepted_area_view.key.context.world != 0
        && conn.accepted_area_view.key.context.subscription != 0) {
        auto close_msg = conn.accepted_area_view;
        close_msg.op = server::ViewInterestOp::close;
        close_msg.status = server::ViewInterestStatus::ok;
        std::string wire;
        std::string close_err;
        if (server::encode_view_interests(std::span{&close_msg, 1}, std::span{&wire, 1}, close_err)) {
            (void)send_raw(conn, wire);
        }
    }

    conn.accepted_area_view = {};
    conn.area_view_receiver = {};

    if ((conn.view_capabilities & server::read_area_views) != 0) {
        const uint64_t req_id = conn.next_view_request_id++;
        const server::BrowserMessage open_req{
            .kind = server::BrowserMessageKind::area_open,
            .world = session.world,
            .generation = session.catalog_generation,
            .request = req_id,
            .resource = session.area_document_id,
            .toolset = (conn.view_capabilities & server::read_toolset_views) != 0,
        };
        if (!send_browser_control(conn, open_req, error)) {
            conn.area_view_phase = LiveAreaViewPhase::failed;
            conn.diagnostic = error;
            return false;
        }
        conn.area_open_request_id = req_id;
        conn.area_view_phase = LiveAreaViewPhase::opening_area;
        return true;
    }

    const uint64_t req_id = conn.next_view_request_id++;
    const server::BrowserMessage cap_req{
        .kind = server::BrowserMessageKind::view_capabilities_request,
        .world = session.world,
        .generation = session.catalog_generation,
        .request = req_id,
    };
    if (!send_browser_control(conn, cap_req, error)) {
        conn.area_view_phase = LiveAreaViewPhase::failed;
        conn.diagnostic = error;
        return false;
    }
    conn.capabilities_request_id = req_id;
    conn.area_view_phase = LiveAreaViewPhase::requesting_capabilities;
    return true;
}

bool pump_live_connection(LiveConnection& conn, LivePlaySession& session, double now_seconds)
{
    if (!conn.sockets || conn.connection == k_HSteamNetConnection_Invalid) {
        return false;
    }
    if (!std::isfinite(now_seconds)) {
        return false;
    }

    auto fail = [&](std::string message) {
        LOG_F(ERROR, "Live connection failed: {}", message);
        conn.phase = LiveConnectionPhase::failed;
        conn.diagnostic = message;
        fail_live_session(session, std::move(message));
        disconnect_live(conn, nullptr);
        return false;
    };
    auto fail_area_view = [&](std::string message) {
        LOG_F(ERROR, "Live area view failed: {}", message);
        conn.area_view_phase = LiveAreaViewPhase::failed;
        conn.diagnostic = std::move(message);
    };

    conn.sockets->RunCallbacks();
    SteamNetConnectionInfo_t info{};
    if (!conn.sockets->GetConnectionInfo(conn.connection, &info)
        || info.m_eState == k_ESteamNetworkingConnectionState_ClosedByPeer
        || info.m_eState == k_ESteamNetworkingConnectionState_ProblemDetectedLocally) {
        return fail("Live server connection closed");
    }

    const uint64_t now_ms = server::detail::network_time_ms();
    if (conn.phase != LiveConnectionPhase::ready
        && now_ms - conn.last_progress_ms > k_live_handshake_timeout_ms) {
        return fail("Live server handshake timed out");
    }

    if (info.m_eState != k_ESteamNetworkingConnectionState_Connected) {
        return true;
    }

    if (!conn.greeted) {
        nlohmann::json hello{
            {"version", server::protocol_version},
            {"kind", "hello"},
        };
        if (conn.token != server::AccessToken{}) {
            std::array<std::string, 1> encoded_tokens;
            server::encode_access_tokens(std::span{&conn.token, 1}, encoded_tokens);
            hello["token"] = encoded_tokens[0];
        }
        if (conn.requested_role == server::SimSessionRole::dm) {
            hello["role"] = "dm";
        }
        if (!send_raw(conn, hello.dump())) {
            return fail("Cannot send live server greeting");
        }
        conn.greeted = true;
        conn.token = {};
        conn.phase = LiveConnectionPhase::awaiting_dependencies;
        conn.last_progress_ms = now_ms;
    }

    // Batch consecutive homogeneous simulation packets while preserving exact
    // causal arrival order across RNSP, RNSE, RNCV, and RNJV messages.
    std::vector<server::SimPoseFrame> pose_batch;
    std::vector<server::SimEventBatch> event_batch;
    std::vector<server::SimConversationSnapshot> conv_batch;
    std::vector<server::SimJournalSnapshot> journal_batch;

    auto flush_sim_batches = [&]() {
        if (!pose_batch.empty()) {
            apply_live_pose_frames(session, pose_batch, now_seconds);
            pose_batch.clear();
        }
        if (!event_batch.empty()) {
            apply_live_event_batches(session, event_batch);
            event_batch.clear();
        }
        if (!conv_batch.empty()) {
            apply_live_conversation_snapshots(session, conv_batch);
            conv_batch.clear();
        }
        if (!journal_batch.empty()) {
            apply_live_journal_snapshots(session, journal_batch);
            journal_batch.clear();
        }
    };

    for (int batch_iter = 0; batch_iter < k_max_receive_batches_per_pump; ++batch_iter) {
        server::detail::ReceivedMessages messages;
        const int count = conn.sockets->ReceiveMessagesOnConnection(
            conn.connection, messages.rows.data(), static_cast<int>(messages.rows.size()));
        if (count < 0) {
            return fail("Cannot receive live server messages");
        }
        if (count == 0) {
            break;
        }

        for (int i = 0; i < count; ++i) {
            auto*& received = messages.rows[static_cast<size_t>(i)];
            if (received->m_cbSize <= 0
                || received->m_cbSize > static_cast<int>(server::max_message_bytes)) {
                return fail("Invalid live server message size");
            }
            const std::string bytes{
                static_cast<const char*>(received->m_pData),
                static_cast<size_t>(received->m_cbSize),
            };
            received->Release();
            received = nullptr;
            conn.last_progress_ms = now_ms;

            const std::string_view sv = bytes;
            const std::array<std::string_view, 1> input{sv};

            if (conn.phase == LiveConnectionPhase::awaiting_dependencies) {
                std::array<server::ModuleDependencyMessage, 1> dependency;
                if (!server::decode_module_dependencies(input, dependency)) {
                    return fail("Invalid dependency declaration or authentication rejected");
                }
                if (!dependency[0].haks.empty() || !dependency[0].tlk.empty()) {
                    std::string dep_error;
                    if (!mount_live_dependencies(dependency[0], conn.dependency_project_root, dep_error)) {
                        return fail(std::move(dep_error));
                    }
                }
                session.dependencies = std::move(dependency[0]);
                session.phase = LiveSessionPhase::dependencies;
                const nlohmann::json ready{
                    {"version", server::protocol_version},
                    {"kind", "dependencies_ready"},
                    {"world", std::to_string(session.dependencies.world)},
                };
                if (!send_raw(conn, ready.dump())) {
                    return fail("Cannot acknowledge module dependencies");
                }
                conn.phase = LiveConnectionPhase::awaiting_session_ready;
                continue;
            }

            if (sv.starts_with("RNSP")) {
                if (!event_batch.empty() || !conv_batch.empty() || !journal_batch.empty()) {
                    flush_sim_batches();
                }
                server::SimPoseFrame frame;
                std::string dec_error;
                if (server::decode_sim_pose_frames(input, std::span{&frame, 1}, dec_error)) {
                    pose_batch.push_back(std::move(frame));
                }
                continue;
            }

            if (sv.starts_with("RNSE")) {
                if (!pose_batch.empty() || !conv_batch.empty() || !journal_batch.empty()) {
                    flush_sim_batches();
                }
                server::SimEventBatch batch;
                std::string dec_error;
                if (server::decode_sim_event_batches(input, std::span{&batch, 1}, dec_error)) {
                    event_batch.push_back(std::move(batch));
                }
                continue;
            }

            if (sv.starts_with("RNCV")) {
                if (!pose_batch.empty() || !event_batch.empty() || !journal_batch.empty()) {
                    flush_sim_batches();
                }
                server::SimConversationSnapshot snap;
                std::string dec_error;
                if (server::decode_sim_conversation_snapshots(input, std::span{&snap, 1}, dec_error)) {
                    conv_batch.push_back(std::move(snap));
                }
                continue;
            }

            if (sv.starts_with("RNJV")) {
                if (!pose_batch.empty() || !event_batch.empty() || !conv_batch.empty()) {
                    flush_sim_batches();
                }
                server::SimJournalSnapshot snap;
                std::string dec_error;
                if (server::decode_sim_journal_snapshots(input, std::span{&snap, 1}, dec_error)) {
                    journal_batch.push_back(std::move(snap));
                }
                continue;
            }

            // Control / view messages flush any pending sim batch first.
            flush_sim_batches();

            if (sv.starts_with("RNWV")) {
                server::ObjectVisualSnapshot visual;
                std::string err;
                if (sv.size() > server::max_message_bytes || !server::decode_object_visuals(input, {&visual, 1}, err)) {
                    return fail("Invalid equipment visual: " + err);
                }
                apply_live_equipment_visuals(session, {&visual, 1});
                continue;
            }

            if (sv.starts_with("RNIV")) {
                server::SimInventorySnapshot inventory;
                std::string err;
                if (!server::decode_sim_inventory_updates(input, {&inventory, 1}, err)) {
                    return fail("Invalid inventory update: " + err);
                }
                apply_live_inventory_snapshots(session, {&inventory, 1});
                continue;
            }

            if (sv.starts_with("RNVI")) {
                server::ViewInterestMessage interest;
                std::string err;
                if (!server::decode_view_interests(input, std::span{&interest, 1}, err)) {
                    return fail("Invalid RNVI message: " + err);
                }
                if (conn.area_view_phase == LiveAreaViewPhase::opening_area
                    && interest.request == conn.area_open_request_id) {
                    if (interest.op == server::ViewInterestOp::accepted) {
                        conn.accepted_area_view = interest;
                        if (!server::expect_view_receives(
                                std::span{&conn.accepted_area_view.key, 1},
                                std::span{&conn.area_view_receiver, 1}, now_ms, err)) {
                            fail_area_view(err);
                        } else {
                            conn.area_view_phase = LiveAreaViewPhase::receiving;
                        }
                    } else if (interest.op == server::ViewInterestOp::rejected
                        || interest.op == server::ViewInterestOp::closed) {
                        fail_area_view("Server rejected live area view interest");
                    }
                }
                continue;
            }

            if (sv.starts_with("RNWT")) {
                server::ViewTransferMessage part;
                std::string err;
                if (!server::decode_view_transfers(input, std::span{&part, 1}, err)) {
                    return fail("Invalid RNWT message: " + err);
                }
                if (conn.area_view_phase == LiveAreaViewPhase::receiving) {
                    server::ViewSnapshot snapshot;
                    server::ViewTransferStatus rx_status = server::ViewTransferStatus::invalid;
                    if (!server::receive_view_parts(
                            std::span{&conn.area_view_receiver, 1},
                            std::span{&part, 1},
                            std::span{&snapshot, 1},
                            std::span{&rx_status, 1},
                            now_ms)) {
                        fail_area_view("Area view transfer receive failed");
                        continue;
                    }
                    if (rx_status == server::ViewTransferStatus::invalid
                        || rx_status == server::ViewTransferStatus::codec_failure
                        || rx_status == server::ViewTransferStatus::expired
                        || rx_status == server::ViewTransferStatus::cancelled) {
                        fail_area_view("Area view transfer failed");
                        continue;
                    }
                    server::ViewTransferMessage next_req;
                    server::ViewTransferStatus req_status = server::ViewTransferStatus::ok;
                    if (server::next_view_requests(
                            std::span{&conn.area_view_receiver, 1},
                            std::span{&next_req, 1},
                            std::span{&req_status, 1},
                            now_ms)
                        && next_req.op != server::ViewTransferOp::none) {
                        std::string wire;
                        if (!server::encode_view_transfers(std::span{&next_req, 1}, std::span{&wire, 1}, err)
                            || !send_raw(conn, wire)) {
                            return fail("Cannot send RNWT view request");
                        }
                    }
                    if (conn.area_view_receiver.phase == server::ViewTransferPhase::complete) {
                        if (std::holds_alternative<server::AreaViewSnapshot>(snapshot)) {
                            session.area_view = std::move(std::get<server::AreaViewSnapshot>(snapshot));
                            session.area_view_ready = true;
                            auto applied = conn.accepted_area_view;
                            applied.op = server::ViewInterestOp::applied;
                            applied.status = server::ViewInterestStatus::ok;
                            std::string wire;
                            if (server::encode_view_interests(std::span{&applied, 1}, std::span{&wire, 1}, err)) {
                                (void)send_raw(conn, wire);
                            }
                            conn.area_view_phase = LiveAreaViewPhase::ready;
                            conn.diagnostic.clear();
                        } else {
                            fail_area_view("Unexpected snapshot payload for live area view");
                        }
                    }
                }
                continue;
            }

            nlohmann::json doc;
            if (!server::detail::read_json(sv, doc) || !doc.is_object()) {
                return fail("Invalid live server control JSON");
            }
            const std::string_view kind = doc.contains("kind") && doc["kind"].is_string()
                ? std::string_view{doc["kind"].get_ref<const std::string&>()}
                : std::string_view{};

            if (kind == "session_ready" && conn.phase == LiveConnectionPhase::awaiting_session_ready) {
                std::string ready_error;
                if (!apply_live_session_ready_json(session, sv, ready_error)) {
                    return fail(std::move(ready_error));
                }
                conn.phase = LiveConnectionPhase::ready;
                if (conn.auto_fetch_area_view) {
                    if (session.area_document_id > 0 && session.catalog_generation > 0) {
                        std::string view_err;
                        if (!request_live_area_view(conn, session, view_err)) {
                            fail_area_view(std::move(view_err));
                        }
                    } else {
                        fail_area_view("Server session_ready did not provide a live area document ID");
                    }
                }
                continue;
            }

            if (kind == "dm_areas_chunk" && conn.phase == LiveConnectionPhase::ready) {
                std::string chunk_error;
                if (!apply_live_dm_areas_chunk_json(session, sv, chunk_error)) {
                    return fail(std::move(chunk_error));
                }
                continue;
            }

            if (kind == "browse_view_capabilities"
                && conn.area_view_phase == LiveAreaViewPhase::requesting_capabilities) {
                std::array<server::BrowserMessage, 1> replies;
                if (!server::decode_browser_documents(std::span{&doc, 1}, replies)
                    || replies[0].kind != server::BrowserMessageKind::view_capabilities
                    || replies[0].request != conn.capabilities_request_id) {
                    fail_area_view("Invalid browse_view_capabilities reply");
                    continue;
                }
                conn.view_capabilities = replies[0].capabilities;
                if ((conn.view_capabilities & server::read_area_views) == 0) {
                    fail_area_view("Server does not grant read_area_views");
                    continue;
                }
                const uint64_t open_id = conn.next_view_request_id++;
                const server::BrowserMessage open_req{
                    .kind = server::BrowserMessageKind::area_open,
                    .world = session.world,
                    .generation = session.catalog_generation,
                    .request = open_id,
                    .resource = session.area_document_id,
                    .toolset = (conn.view_capabilities & server::read_toolset_views) != 0,
                };
                std::string open_err;
                if (!send_browser_control(conn, open_req, open_err)) {
                    return fail(std::move(open_err));
                }
                conn.area_open_request_id = open_id;
                conn.area_view_phase = LiveAreaViewPhase::opening_area;
                continue;
            }

            if (kind == "browse_area_failed"
                && conn.area_view_phase == LiveAreaViewPhase::opening_area) {
                std::string reason = "Server rejected live area_open request";
                if (doc.contains("status") && doc["status"].is_number_unsigned()) {
                    reason += " (status=" + std::to_string(doc["status"].get<uint64_t>()) + ")";
                }
                fail_area_view(std::move(reason));
                continue;
            }

            if (kind == "error" && conn.phase != LiveConnectionPhase::ready) {
                const std::string status = doc.contains("status") && doc["status"].is_string()
                    ? doc["status"].get<std::string>()
                    : std::string{"error"};
                return fail("Server rejected live session: " + status);
            }
        }
    }

    flush_sim_batches();

    if (conn.phase == LiveConnectionPhase::ready
        && session.pending_area_view_reload) {
        session.pending_area_view_reload = false;
        if (conn.accepted_area_view.key.context.subscription != 0) {
            auto close_msg = conn.accepted_area_view;
            close_msg.op = server::ViewInterestOp::close;
            close_msg.status = server::ViewInterestStatus::ok;
            std::string close_wire;
            std::string close_err;
            if (server::encode_view_interests(
                    std::span{&close_msg, 1}, std::span{&close_wire, 1}, close_err)) {
                (void)send_raw(conn, close_wire);
            }
            conn.accepted_area_view = {};
        }
        if (conn.auto_fetch_area_view) {
            if (session.area_document_id != 0 && session.catalog_generation > 0) {
                std::string view_err;
                if (!request_live_area_view(conn, session, view_err)) {
                    fail_area_view(std::move(view_err));
                }
            } else {
                fail_area_view("Area transition did not provide a live area document ID");
            }
        }
    }

    // Encode and transmit queued outbound RNSC SimCommandPackets in one batch.
    if (conn.phase == LiveConnectionPhase::ready) {
        std::array<server::SimCommandPacket, k_max_command_packets_per_pump> packets;
        const size_t packet_count = drain_live_command_packets(session, packets);
        if (packet_count > 0) {
            std::array<std::string, k_max_command_packets_per_pump> encoded;
            std::string enc_error;
            if (!server::encode_sim_commands(
                    std::span{packets.data(), packet_count},
                    std::span{encoded.data(), packet_count},
                    enc_error)) {
                return fail("Cannot encode RNSC command batch: " + enc_error);
            }
            std::array<server::detail::NetworkSend, k_max_command_packets_per_pump> sends;
            std::array<bool, k_max_command_packets_per_pump> send_results{};
            for (size_t i = 0; i < packet_count; ++i) {
                sends[i] = server::detail::NetworkSend{conn.connection, encoded[i]};
            }
            if (!server::detail::send_network_messages(
                    *conn.sockets,
                    std::span{sends.data(), packet_count},
                    std::span{send_results.data(), packet_count})) {
                return fail("Cannot send RNSC command batch");
            }
            for (size_t i = 0; i < packet_count; ++i) {
                if (!send_results[i]) {
                    return fail("Failed to send RNSC command packet");
                }
            }
        }
    }

    return true;
}

} // namespace nw::toolset
