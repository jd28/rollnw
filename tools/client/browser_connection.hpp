#pragma once

#include "browser_authoring.hpp"
#include "browser_preview.hpp"
#include "browser_views.hpp"
#include <nw/server/network_gns.hpp>

namespace nw::toolset {
struct BrowserConnection {
    ISteamNetworkingSockets* sockets = nullptr;
    HSteamNetConnection connection = k_HSteamNetConnection_Invalid;
    bool greeted = false;
    server::AccessToken token{};
    uint64_t last_progress = 0;
    BrowserPreview preview;
    BrowserViews views;         // Disabled until an explicit consumer opts in.
    BrowserAuthoring authoring; // Explicit consumer only; ambiguous edits survive reconnect.
    ~BrowserConnection();
    BrowserConnection() = default;
    BrowserConnection(const BrowserConnection&) = delete;
    BrowserConnection& operator=(const BrowserConnection&) = delete;
};
bool connect_browser(BrowserConnection& connection, BrowserSession& session, uint16_t port,
    const server::AccessToken& token, std::string& error);
bool browser_connection_low_rtt(const BrowserConnection& connection) noexcept;
bool pump_browser_connection(BrowserConnection& connection, BrowserSession& session);
void close_browser_connection(BrowserConnection& connection);
} // namespace nw::toolset
