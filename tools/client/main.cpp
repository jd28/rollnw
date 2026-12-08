#include "client_application.hpp"
#include "client_cli.hpp"
#include "nw/log.hpp"
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <nw/compat/nwn1/profile_support.hpp>
#include <string_view>

int main(int argc, char* argv[])
{
    if (nw::toolset::print_client_build_info_if_requested(argc, argv)) { return 0; }
    loguru::g_stderr_verbosity = loguru::Verbosity_WARNING;
    nw::init_logger(argc, argv);
    nwn1::register_profile_support();
    // The logger compacts argv but its wrapper takes argc by value.
    argc = static_cast<int>(std::find(argv, argv + argc, nullptr) - argv);
    if (const int cli_result = nw::toolset::run_project_cli_if_requested(argc, argv); cli_result >= 0) { return cli_result; }

    nw::toolset::ClientApplicationOptions options{};
    bool play_flag = false;
    bool play_mode_set = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option{argv[i]};
        if (option == "--connect" || option == "--module") {
            if (options.server_connection || options.server_module || i + 1 == argc || argv[i + 1][0] == '\0') {
                LOG_F(ERROR, "Supply one --connect endpoint/config or --module module path");
                return 2;
            }
            if (option == "--module") {
                options.server_module = argv[++i];
            } else {
                options.server_connection = argv[++i];
            }
        } else if (option == "--play") {
            if (play_flag) {
                LOG_F(ERROR, "Supply at most one --play target");
                return 2;
            }
            play_flag = true;
            if (i + 1 < argc && argv[i + 1][0] != '\0' && std::string_view{argv[i + 1]}.substr(0, 2) != "--") {
                options.play_target = argv[++i];
            }
        } else if (option == "--play-mode") {
            if (play_mode_set || i + 1 == argc || argv[i + 1][0] == '\0') {
                LOG_F(ERROR, "Supply --play-mode live|preview");
                return 2;
            }
            const std::string_view mode{argv[++i]};
            if (mode == "live") {
                options.play_mode = nw::server::RunMode::live_game;
            } else if (mode == "preview") {
                options.play_mode = nw::server::RunMode::preview_game;
            } else {
                LOG_F(ERROR, "Invalid --play-mode '{}'; expected 'live' or 'preview'", mode);
                return 2;
            }
            play_mode_set = true;
        } else if (option == "--dm") {
            options.play_dm = true;
        }
    }

    if (options.play_dm && !play_flag) {
        LOG_F(ERROR, "--dm requires --play <endpoint|module>");
        return 2;
    }

    if (play_flag) {
        if (options.server_module) {
            LOG_F(ERROR, "Cannot combine --play with --module; pass the module path directly to --play");
            return 2;
        }
        if (!options.play_target) {
            options.play_target = options.server_connection;
        }
        if (!options.play_target || options.play_target[0] == '\0') {
            LOG_F(ERROR, "Supply --play <endpoint|module> or combine --connect <endpoint> --play");
            return 2;
        }
        options.server_connection = nullptr;
    }

    return nw::toolset::run_client_application(argv[0], options);
}
