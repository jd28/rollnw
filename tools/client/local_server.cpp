#include "local_server.hpp"

#include <nw/kernel/Kernel.hpp>

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <fstream>
#include <vector>

namespace nw::toolset {
namespace {
constexpr uint64_t startup_timeout_ms = 120000;
}

void LocalServer::ProcessDeleter::operator()(SDL_Process* process) const noexcept { SDL_DestroyProcess(process); }
LocalServer::~LocalServer() { stop(); }

std::filesystem::path local_server_executable(const std::filesystem::path& client_executable)
{
    const auto base = std::filesystem::canonical(client_executable).parent_path();
#ifdef _WIN32
    constexpr auto filename = "rollnw-server.exe";
#else
    constexpr auto filename = "rollnw-server";
#endif
    const auto installed = base / filename;
    if (std::filesystem::is_regular_file(installed)) { return installed; }
    return base.parent_path() / "server" / filename; // CMake build-tree layout
}

bool LocalServer::start(const std::filesystem::path& executable, const std::filesystem::path& module,
    const std::filesystem::path& session_root, std::string& error,
    const LocalServerOptions& options)
{
    error.clear();
    if (active()) {
        error = "A local server is already running";
        return false;
    }
    const uint32_t session_limit = server::run_mode_session_limit(options.mode);
    if (session_limit == 0) {
        error = "Invalid local server run mode";
        return false;
    }
    if (options.seed.has_value() && options.mode == server::RunMode::edit_workspace) {
        error = "Simulation seed requires live or preview run mode";
        return false;
    }
    if (options.max_players > session_limit) {
        error = "Local server max players exceeds run mode session limit";
        return false;
    }
    try {
        if (session_root.empty() || !std::filesystem::is_regular_file(executable)
            || !std::filesystem::exists(module)) {
            error = "Local server executable or module is missing";
            return false;
        }
        const auto server = std::filesystem::canonical(executable);
        const auto source = std::filesystem::canonical(module);
        std::filesystem::create_directories(session_root);
        std::filesystem::path directory;
        for (int attempt = 0; attempt < 8; ++attempt) {
            const auto candidate = session_root / std::to_string(SDL_rand_bits());
            if (std::filesystem::create_directory(candidate)) {
                directory = candidate;
                break;
            }
        }
        if (directory.empty()) {
            error = "Cannot create local server session directory";
            return false;
        }
        ready_path_ = std::filesystem::absolute(directory / "ready.json");
        progress_ = {};
        progress_path_ = ready_path_;
        progress_path_ += ".nav";
        log_path_ = std::filesystem::absolute(directory / "server.log");
        std::unique_ptr<SDL_IOStream, decltype(&SDL_CloseIO)> log{SDL_IOFromFile(log_path_.string().c_str(), "wb"), SDL_CloseIO};
        if (!log) {
            error = SDL_GetError();
            return false;
        }
        std::vector<std::string> arg_storage;
        arg_storage.reserve(18);
        arg_storage.push_back(server.string());
        arg_storage.push_back("--module");
        arg_storage.push_back(source.string());
        arg_storage.push_back("--mode");
        arg_storage.push_back(server::run_mode_name(options.mode));
        if (options.seed.has_value()) {
            arg_storage.push_back("--seed");
            arg_storage.push_back(std::to_string(*options.seed));
        }
        if (options.max_players > 0) {
            arg_storage.push_back("--max-players");
            arg_storage.push_back(std::to_string(options.max_players));
        }
        arg_storage.push_back("--install");
        arg_storage.push_back(std::filesystem::absolute(kernel::config().install_path()).string());
        arg_storage.push_back("--user");
        arg_storage.push_back(std::filesystem::absolute(kernel::config().user_path()).string());
        arg_storage.push_back("--bypass-authentication");
        arg_storage.push_back("--port");
        arg_storage.push_back("auto");
        arg_storage.push_back("--ready-file");
        arg_storage.push_back(ready_path_.string());

        std::vector<const char*> args;
        args.reserve(arg_storage.size() + 1);
        for (const auto& entry : arg_storage) {
            args.push_back(entry.c_str());
        }
        args.push_back(nullptr);

        const auto props = SDL_CreateProperties();
        const bool configured = props
            && SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args.data())
            && SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, server.parent_path().string().c_str())
            && SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_REDIRECT)
            && SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_POINTER, log.get())
            && SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
        if (configured) { process_.reset(SDL_CreateProcessWithProperties(props)); }
        SDL_DestroyProperties(props);
        if (!process_) {
            error = "Cannot start local server: " + std::string{SDL_GetError()};
            return false;
        }
        port_ = 0;
        next_poll_ = 0;
        deadline_ = SDL_GetTicks() + startup_timeout_ms;
        return true;
    } catch (const std::exception& ex) {
        error = "Cannot start local server: " + std::string{ex.what()};
        return false;
    }
}

std::optional<LocalServerEvent> LocalServer::poll()
{
    const auto now = SDL_GetTicks();
    if (!process_ || now < next_poll_) { return std::nullopt; }
    next_poll_ = now + 100;
    int exit_code = 0;
    if (SDL_WaitProcess(process_.get(), false, &exit_code)) {
        process_.reset();
        port_ = 0;
        return LocalServerEvent{0, "Local server exited (" + std::to_string(exit_code) + "). Log: " + log_path_.string()};
    }
    if (port_) { return std::nullopt; }
    std::error_code error;
    const auto size = std::filesystem::file_size(ready_path_, error);
    if (!error) {
        if (size > 0 && size <= 512) {
            std::ifstream input{ready_path_, std::ios::binary};
            std::string bytes(static_cast<size_t>(size), '\0');
            if (input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) {
                const auto value = nlohmann::json::parse(bytes, nullptr, false);
                if (value.is_object() && value.size() == 2 && value.contains("version") && value["version"] == 1
                    && value.contains("port") && value["port"].is_number_unsigned()) {
                    const auto port = value["port"].get<uint64_t>();
                    if (port > 0 && port <= UINT16_MAX) {
                        port_ = static_cast<uint16_t>(port);
                        return LocalServerEvent{port_, {}};
                    }
                }
            }
        }
        stop();
        return LocalServerEvent{0, "Invalid local server readiness. Log: " + log_path_.string()};
    }
    if (progress_.poll(progress_path_, now)) { deadline_ = now + startup_timeout_ms; }
    if (now >= deadline_) {
        stop();
        return LocalServerEvent{0, "Local server startup timed out. Log: " + log_path_.string()};
    }
    return std::nullopt;
}

void LocalServer::stop()
{
    if (!process_) { return; }
    int exit_code = 0;
    if (!SDL_WaitProcess(process_.get(), false, &exit_code)) {
        SDL_KillProcess(process_.get(), false);
        const auto deadline = SDL_GetTicks() + 1000;
        while (!SDL_WaitProcess(process_.get(), false, &exit_code) && SDL_GetTicks() < deadline) {
            SDL_Delay(5);
        }
        if (!SDL_WaitProcess(process_.get(), false, &exit_code)) {
            if (SDL_KillProcess(process_.get(), true)) {
                SDL_WaitProcess(process_.get(), true, &exit_code);
            } else {
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Cannot terminate owned local server: %s", SDL_GetError());
            }
        }
    }
    process_.reset();
    port_ = 0;
}

} // namespace nw::toolset
