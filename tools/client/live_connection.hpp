#pragma once

#include "live_session.hpp"

#include <nw/server/network_gns.hpp>
#include <nw/server/view_interest.hpp>
#include <nw/server/view_transfer.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace nw::toolset {

enum class LiveConnectionPhase : uint8_t {
    disconnected = 0,
    connecting = 1,
    awaiting_dependencies = 2,
    awaiting_session_ready = 3,
    ready = 4,
    failed = 5,
};

enum class LiveAreaViewPhase : uint8_t {
    idle = 0,
    requesting_capabilities = 1,
    opening_area = 2,
    receiving = 3,
    ready = 4,
    failed = 5,
};

// Headless GNS transport driver for one LivePlaySession.
// Owns its GNS connection handle and area-view transfer staging; zero SDL, GPU,
// or RmlUi dependencies. Always call disconnect_live() or let destructor close.
struct LiveConnection {
    ISteamNetworkingSockets* sockets = nullptr;
    HSteamNetConnection connection = k_HSteamNetConnection_Invalid;
    LiveConnectionPhase phase = LiveConnectionPhase::disconnected;
    LiveAreaViewPhase area_view_phase = LiveAreaViewPhase::idle;
    bool greeted = false;
    bool auto_fetch_area_view = true;
    server::SimSessionRole requested_role = server::SimSessionRole::player;
    server::AccessToken token{};
    uint64_t last_progress_ms = 0;
    uint64_t next_view_request_id = 1;
    uint64_t capabilities_request_id = 0;
    uint64_t area_open_request_id = 0;
    uint32_t view_capabilities = 0;
    server::ViewInterestMessage accepted_area_view;
    server::ViewReceiveState area_view_receiver;
    std::filesystem::path dependency_project_root;
    std::string diagnostic;

    LiveConnection() = default;
    ~LiveConnection();
    LiveConnection(const LiveConnection&) = delete;
    LiveConnection& operator=(const LiveConnection&) = delete;
};

// Connects to a loopback live/preview host on 127.0.0.1:port.
// Pass an all-zero token for servers launched with --bypass-authentication.
bool connect_live(LiveConnection& connection, LivePlaySession& session, uint16_t port,
    const server::AccessToken& token, std::string& error,
    server::SimSessionRole requested_role = server::SimSessionRole::player);

// Connects to an explicit "host:port" endpoint (accepts "localhost:PORT" or
// "a.b.c.d:PORT"). Rejects malformed endpoints or port 0 without touching GNS.
bool connect_live_endpoint(LiveConnection& connection, LivePlaySession& session,
    std::string_view endpoint, const server::AccessToken& token, std::string& error,
    server::SimSessionRole requested_role = server::SimSessionRole::player);

// Explicitly requests the live AreaViewSnapshot for session.area_document_id via
// browse_view_capabilities + area_open (RNVI / RNWT). Called automatically on
// session_ready when connection.auto_fetch_area_view is true.
bool request_live_area_view(LiveConnection& connection, const LivePlaySession& session,
    std::string& error);

// Pumps GNS callbacks, handshake messages, RNVI/RNWT area-view transfers, and
// RNSP/RNSE/RNCV/RNJV simulation packets into session, then encodes and sends
// any queued outbound RNSC SimCommandPackets.
// Returns false if the connection is inactive or transitioned to failed.
bool pump_live_connection(LiveConnection& connection, LivePlaySession& session,
    double now_seconds);

// Cleanly closes the GNS connection, releases network refcount, and resets
// connection state. When session is non-null and not failed, resets session
// phase to disconnected.
void disconnect_live(LiveConnection& connection, LivePlaySession* session = nullptr) noexcept;

} // namespace nw::toolset
