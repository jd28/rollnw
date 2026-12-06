#include "client_application.hpp"
#include "client_cli.hpp"
#include "nw/log.hpp"
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <nw/profiles/nwn1/profile_support.hpp>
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
    const char* server_connection = nullptr;
    const char* server_module = nullptr;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option{argv[i]};
        if (option != "--connect" && option != "--module") { continue; }
        if (server_connection || server_module || i + 1 == argc || argv[i + 1][0] == '\0') {
            LOG_F(ERROR, "Supply one --connect endpoint/config or --module module path");
            return 2;
        }
        if (option == "--module") {
            server_module = argv[++i];
        } else {
            server_connection = argv[++i];
        }
    }
    return nw::toolset::run_client_application(argv[0], server_connection, server_module);
}
