#pragma once

#include "navigation_progress.hpp"

#include <nw/server/world.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

struct SDL_Process;

namespace nw::toolset {

struct LocalServerOptions {
    server::RunMode mode = server::RunMode::edit_workspace;
    std::optional<uint64_t> seed;
    uint32_t max_players = 0; // 0 uses the server's default session cap for the run mode.
};

struct LocalServerEvent {
    uint16_t port = 0; // nonzero: listening; zero: stopped/failed
    std::string message;
};

// One UI-owned child. Endpoint connections never instantiate this owner.
// Startup polls a <=512-byte {version:1,port} file at most every 100 ms; only
// readiness and exit produce events. Shutdown affects this child alone.
class LocalServer {
public:
    ~LocalServer();
    bool start(const std::filesystem::path& executable, const std::filesystem::path& module,
        const std::filesystem::path& session_root, std::string& error,
        const LocalServerOptions& options = {});
    std::optional<LocalServerEvent> poll();
    void stop();
    bool active() const noexcept { return bool(process_); }
    uint16_t port() const noexcept { return port_; }
    const std::filesystem::path& log_path() const noexcept { return log_path_; }

    const std::string& navigation_status() const noexcept { return progress_.message; }

private:
    NavigationProgress progress_;
    std::filesystem::path progress_path_;
    struct ProcessDeleter {
        void operator()(SDL_Process* process) const noexcept;
    };
    std::unique_ptr<SDL_Process, ProcessDeleter> process_;
    std::filesystem::path ready_path_, log_path_;
    uint64_t deadline_ = 0, next_poll_ = 0;
    uint16_t port_ = 0;
};

std::filesystem::path local_server_executable(const std::filesystem::path& client_executable);

} // namespace nw::toolset
