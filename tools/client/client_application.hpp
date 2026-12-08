#pragma once

#include <nw/server/world.hpp>

namespace nw::toolset {

struct ClientApplicationOptions {
    const char* server_connection = nullptr;
    const char* server_module = nullptr;
    const char* play_target = nullptr;
    server::RunMode play_mode = server::RunMode::live_game;
    bool play_dm = false;
};

// Desktop singleton. Returns the existing startup/frame exit status; all SDL,
// kernel, renderer and Rml ownership lives for this call in declaration order.
int run_client_application(const char* executable, const ClientApplicationOptions& options = {});

} // namespace nw::toolset
