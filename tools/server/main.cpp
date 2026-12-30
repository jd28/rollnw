#include "rollnw_tool_version.hpp"

#include "identity.hpp"

#include <nw/compat/nwn1/profile_support.hpp>
#include <nw/kernel/EventSystem.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Module.hpp>
#include <nw/server/broker_gns.hpp>
#include <nw/server/crypto_primitives.hpp>
#include <nw/server/network_gns.hpp>
#include <nw/server/protocol_json.hpp>
#include <nw/server/sim_checkpoints.hpp>
#include <nw/server/sim_runtime.hpp>
#include <nw/server/transport_gns.hpp>
#include <nw/server/workspace_authoring.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_recovery.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>

#include <fmt/core.h>
#include <nlohmann/json.hpp>
#include <nowide/args.hpp>
#include <nowide/convert.hpp>
#include <nowide/cstdlib.hpp>

#include <algorithm>
#include <charconv>
#include <csignal>
#include <fstream>
#include <thread>

namespace {

using namespace nw::server;
using Json = nlohmann::json;
volatile std::sig_atomic_t stopping = 0;

void stop(int) { stopping = 1; }

// argv is UTF-8 after nowide::args. This is the path conversion within the
// singleton CLI configuration parse, matching the workspace filesystem boundary.
std::filesystem::path argument_path(std::string_view value)
{
#ifdef _WIN32
    return nowide::widen(std::string{value});
#else
    return value;
#endif
}

void usage()
{
    fmt::print("Usage: rollnw-server --module PATH [--mode edit|live|preview] [--config PATH] [--port 5121]\n"
               "       rollnw-server --broker --config PATH [--port 5120]\n"
               "       rollnw-server --generate-identity PATH\n"
               "  --build          Incrementally bake module navigation and exit before networking\n"
               "  --mode MODE      Host run mode: edit (default), live, or preview\n"
               "  --max-players N  Standalone session cap (1..8 edit/preview, 1..256 live)\n"
               "  --seed UINT64    Deterministic simulation PRNG seed (live/preview only)\n"
               "  --checkpoint-dir PATH         Directory for periodic live-world checkpoints (live only)\n"
               "  --checkpoint-interval-sec N   Checkpoint cadence in seconds (1..86400, default 60, live only)\n"
               "  --resume-checkpoint PATH      Resume live simulation from an RNLC checkpoint file (live only)\n"
               "  --install PATH   NWN resource installation (otherwise auto-detect)\n"
               "  --user PATH      NWN user resource directory (otherwise auto-detect)\n"
               "  --stdlib PATH    Smalls packages (default: beside the executable)\n"
               "  --profile ROOT   Selected rule profile (default: nwn1)\n"
               "  --bypass-authentication  Local standalone host without a client credential\n"
               "  --identity PATH  Existing server private key; print its stable public fingerprint\n"
               "  --port auto      Choose an available local standalone port\n"
               "  --ready-file PATH  Publish versioned local startup readiness JSON\n"
               "  --version | --build-info | --help\n"
               "Development workspace / simulation host & admission broker; binds 127.0.0.1 only.\n"
               "Without --config: edit mode admits up to 8 local editors with authoring enabled for native JSON directories.\n");
}

uint64_t monotonic_wall_ns() noexcept
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto count = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
    return count > 0 ? static_cast<uint64_t>(count) : 0;
}

// Cold singleton startup: resolve packaged scripts without depending on cwd.
// Renderer tools use SDL_GetBasePath; the headless host must not link SDL.
std::filesystem::path packaged_stdlib(const std::filesystem::path& executable)
{
    if (executable.has_parent_path()) {
        return std::filesystem::canonical(executable).parent_path() / "stdlib";
    }
    if (const auto* search = nowide::getenv("PATH")) {
#ifdef _WIN32
        constexpr char separator = ';';
#else
        constexpr char separator = ':';
#endif
        std::string_view remaining{search};
        do {
            const auto end = remaining.find(separator);
            auto candidate = std::filesystem::path{remaining.substr(0, end)} / executable;
#ifdef _WIN32
            if (!candidate.has_extension()) { candidate += ".exe"; }
#endif
            if (std::filesystem::is_regular_file(candidate)) {
                return std::filesystem::canonical(candidate).parent_path() / "stdlib";
            }
            if (end == std::string_view::npos) { break; }
            remaining.remove_prefix(end + 1);
        } while (true);
    }
    throw std::runtime_error("Cannot locate packaged scripts; set --stdlib PATH");
}

bool initialize_host_world(World& world, uint32_t capacity)
{
    uint64_t incarnation = 0;
    return detail::fill_random_bytes({reinterpret_cast<uint8_t*>(&incarnation), sizeof(incarnation)})
        && incarnation != 0 && initialize_world(world, incarnation, capacity);
}

bool read_token(const Json& value, AccessToken& token)
{
    if (!value.is_string()) { return false; }
    const std::array<std::string_view, 1> input{value.get_ref<const std::string&>()};
    return decode_access_tokens(input, std::span{&token, 1}) && token != AccessToken{};
}

bool provision_broker(const Json& config, Broker& broker)
{
    if (!detail::fields(config, {"version", "players", "instances", "grants"})
        || !config["version"].is_number_unsigned() || config["version"] != 2
        || !config["players"].is_array() || !config["instances"].is_array() || !config["grants"].is_array()
        || config["players"].size() > max_broker_players || config["instances"].size() > max_broker_instances
        || config["grants"].size() > max_broker_grants) { return false; }
    std::vector<BrokerPlayer> players;
    std::vector<BrokerInstance> instances;
    std::vector<BrokerGrant> grants;
    for (const auto& row : config["players"]) {
        BrokerPlayer value;
        if (!detail::fields(row, {"id", "token"}) || !detail::identity(row["id"], value.id)
            || !read_token(row["token"], value.credential)) { return false; }
        players.push_back(value);
    }
    for (const auto& row : config["instances"]) {
        BrokerInstance value;
        if (!detail::fields(row, {"id", "token"}) || !detail::identity(row["id"], value.id)
            || !read_token(row["token"], value.credential)) { return false; }
        instances.push_back(value);
    }
    for (const auto& row : config["grants"]) {
        BrokerGrant value;
        if (!detail::fields(row, {"player", "instance"})
            || !detail::number(row["player"], value.player) || !detail::number(row["instance"], value.instance)) { return false; }
        grants.push_back(value);
    }
    return initialize_broker(broker, players, instances, grants);
}

bool provision(const Json& config, RunMode mode, World& world, std::vector<AccessToken>& credentials, BrokerLink& broker)
{
    if (!config.is_object() || !config.contains("version") || !config["version"].is_number_unsigned()
        || config["version"] != 3) { return false; }
    const uint32_t session_limit = run_mode_session_limit(mode);
    if (session_limit == 0) { return false; }
    uint32_t capacity = 0;
    if (config.contains("broker")) {
        uint32_t broker_port = 0;
        if (!detail::fields(config, {"version", "broker", "session_capacity"})
            || !detail::number(config["session_capacity"], capacity)
            || !detail::fields(config["broker"], {"port", "token"})
            || !detail::number(config["broker"]["port"], broker_port) || !broker_port || broker_port > UINT16_MAX
            || !read_token(config["broker"]["token"], broker.credential)) { return false; }
        broker.port = static_cast<uint16_t>(broker_port);
    } else {
        if (!detail::fields(config, {"version", "tokens"}) || !config["tokens"].is_array()
            || config["tokens"].empty() || config["tokens"].size() > session_limit) { return false; }
        for (const auto& encoded : config["tokens"]) {
            AccessToken token;
            if (!read_token(encoded, token)) { return false; }
            credentials.push_back(token);
        }
        capacity = static_cast<uint32_t>(credentials.size());
    }
    return capacity && capacity <= session_limit && initialize_host_world(world, capacity);
}

} // namespace

int main(int argc, char** argv)
{
    nowide::args arguments(argc, argv);
    if (argc == 2 && std::string_view{argv[1]} == "--version") {
        fmt::print(ROLLNW_TOOL_NAME " " ROLLNW_TOOL_VERSION "\n");
        return 0;
    }
    if (argc == 2 && std::string_view{argv[1]} == "--build-info") {
        fmt::print("{}\n", ROLLNW_TOOL_BUILD_INFO);
        return 0;
    }
    if (argc == 3 && std::string_view{argv[1]} == "--generate-identity") {
        std::string fingerprint, diagnostic;
        const std::string_view path{argv[2]};
        if (!create_identity_file(argument_path(path), fingerprint, diagnostic)) {
            fmt::print(stderr, "{}\n", diagnostic);
            return 1;
        }
        fmt::print("Server identity: {}\n", fingerprint);
        return 0;
    }
    std::filesystem::path module_path, config_path, install_path, user_path, identity_path, ready_path;
    std::filesystem::path checkpoint_dir, resume_checkpoint_path;
    nw::ConfigOptions options;
    options.profile = "nwn1";
    RunMode run_mode = RunMode::edit_workspace;
    bool mode_set = false;
    uint32_t max_players = 0;
    bool max_players_set = false;
    uint64_t sim_seed = 0;
    bool seed_set = false;
    uint32_t checkpoint_interval_sec = live_checkpoint_default_interval_sec;
    bool checkpoint_interval_set = false;
    uint16_t port = 5121;
    bool build_only = false;
    bool broker_mode = false;
    bool bypass_authentication = false;
    bool port_set = false;
    bool auto_port = false;
    bool stdlib_set = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            usage();
            return 0;
        }
        if (arg == "--build") {
            build_only = true;
            continue;
        }
        if (arg == "--broker") {
            broker_mode = true;
            continue;
        }
        if (arg == "--bypass-authentication") {
            bypass_authentication = true;
            continue;
        }
        if (i + 1 == argc) {
            usage();
            return 1;
        }
        const std::string_view value = argv[++i];
        if (value.empty()) {
            usage();
            return 1;
        }
        if (arg == "--module") {
            module_path = argument_path(value);
        } else if (arg == "--mode") {
            mode_set = true;
            if (value == "edit") {
                run_mode = RunMode::edit_workspace;
            } else if (value == "live") {
                run_mode = RunMode::live_game;
            } else if (value == "preview") {
                run_mode = RunMode::preview_game;
            } else {
                usage();
                return 1;
            }
        } else if (arg == "--max-players") {
            max_players_set = true;
            const auto [end, code] = std::from_chars(value.data(), value.data() + value.size(), max_players);
            if (code != std::errc{} || end != value.data() + value.size() || max_players == 0) {
                usage();
                return 1;
            }
        } else if (arg == "--seed") {
            seed_set = true;
            const auto [end, code] = std::from_chars(value.data(), value.data() + value.size(), sim_seed);
            if (code != std::errc{} || end != value.data() + value.size()) {
                usage();
                return 1;
            }
        } else if (arg == "--checkpoint-dir") {
            checkpoint_dir = argument_path(value);
        } else if (arg == "--checkpoint-interval-sec") {
            checkpoint_interval_set = true;
            const auto [end, code] = std::from_chars(value.data(), value.data() + value.size(), checkpoint_interval_sec);
            if (code != std::errc{} || end != value.data() + value.size()
                || checkpoint_interval_sec == 0 || checkpoint_interval_sec > live_checkpoint_max_interval_sec) {
                fmt::print(stderr, "--checkpoint-interval-sec must be in 1..{}\n", live_checkpoint_max_interval_sec);
                return 1;
            }
        } else if (arg == "--resume-checkpoint") {
            resume_checkpoint_path = argument_path(value);
        } else if (arg == "--config") {
            config_path = argument_path(value);
        } else if (arg == "--identity") {
            identity_path = argument_path(value);
        } else if (arg == "--ready-file") {
            ready_path = argument_path(value);
        } else if (arg == "--install") {
            install_path = argument_path(value);
        } else if (arg == "--user") {
            user_path = argument_path(value);
        } else if (arg == "--stdlib") {
            options.stdlib_path = argument_path(value);
            stdlib_set = true;
        } else if (arg == "--profile") {
            options.profile = std::string{value};
        } else if (arg == "--port") {
            port_set = true;
            auto_port = value == "auto";
            if (auto_port) { continue; }
            const auto [end, code] = std::from_chars(value.data(), value.data() + value.size(), port);
            if (code != std::errc{} || end != value.data() + value.size() || port == 0) {
                usage();
                return 1;
            }
        } else {
            usage();
            return 1;
        }
    }
    if ((!broker_mode && module_path.empty()) || (broker_mode && (config_path.empty() || !module_path.empty()))) {
        usage();
        return 1;
    }
    if (build_only && (broker_mode || mode_set || !config_path.empty() || !ready_path.empty())) {
        fmt::print(stderr, "--build requires a standalone module without --mode, --config or --ready-file\n");
        return 1;
    }
    if (broker_mode && (mode_set || max_players_set || seed_set || !checkpoint_dir.empty() || checkpoint_interval_set || !resume_checkpoint_path.empty())) {
        fmt::print(stderr, "--mode, --max-players, --seed, and checkpoint flags cannot be used with --broker\n");
        return 1;
    }
    if ((!checkpoint_dir.empty() || checkpoint_interval_set || !resume_checkpoint_path.empty())
        && run_mode != RunMode::live_game) {
        fmt::print(stderr, "--checkpoint-dir, --checkpoint-interval-sec, and --resume-checkpoint require --mode live\n");
        return 1;
    }
    if (checkpoint_interval_set && checkpoint_dir.empty()) {
        fmt::print(stderr, "--checkpoint-interval-sec requires --checkpoint-dir\n");
        return 1;
    }
    if (seed_set && run_mode == RunMode::edit_workspace) {
        fmt::print(stderr, "--seed requires --mode live or --mode preview\n");
        return 1;
    }
    if (max_players_set && (!config_path.empty() || max_players > run_mode_session_limit(run_mode))) {
        fmt::print(stderr, "--max-players requires standalone mode and must not exceed mode session limit ({})\n",
            run_mode_session_limit(run_mode));
        return 1;
    }
    if (broker_mode && !port_set) { port = 5120; }
    if (bypass_authentication && (broker_mode || !config_path.empty())) {
        fmt::print(stderr, "--bypass-authentication requires a standalone module without --config or --broker\n");
        return 1;
    }
    if (auto_port && broker_mode) {
        fmt::print(stderr, "--port auto requires a module host\n");
        return 1;
    }
    World world;
    SimRuntime sim_runtime;
    LiveCheckpointWriter checkpoint_writer;
    LiveCheckpointScheduler checkpoint_scheduler;
    WorkspaceStore workspace;
    Transport transport;
    BrowserCatalog catalog;
    CatalogViews catalog_views;
    WorkspaceAuthoring authoring;
    Broker group;
    BrokerTransport group_transport;
    const bool simulation_mode = !broker_mode && run_mode != RunMode::edit_workspace;
    int result = 1;
    try {
        if (!ready_path.empty() && std::filesystem::exists(ready_path)) {
            throw std::runtime_error("Readiness file already exists");
        }
        if (!identity_path.empty()) {
            std::string fingerprint, diagnostic;
            if (!read_identity_fingerprint(identity_path, fingerprint, diagnostic)) { throw std::runtime_error(diagnostic); }
            fmt::print("Server identity: {}\n", fingerprint);
        }
        Json config;
        if (!config_path.empty()) {
            // Operator-owned file. Never echo its contents or credentials.
            const auto size = std::filesystem::file_size(config_path);
            if (size == 0 || size > 1024 * 1024) { throw std::runtime_error("Config must be 1 byte..1 MiB"); }
            std::ifstream stream(config_path, std::ios::binary);
            std::string text(static_cast<size_t>(size), '\0');
            if (!stream.read(text.data(), static_cast<std::streamsize>(text.size()))) { throw std::runtime_error("Cannot read host config"); }
            config = Json::parse(text, nullptr, false);
            if (config.is_discarded()) { throw std::runtime_error("Invalid host config JSON"); }
        }
        nw::init_logger(argc, argv);
        std::string diagnostic;
        if (broker_mode) {
            if (!provision_broker(config, group)) { throw std::runtime_error("Invalid broker config; version 2 requires player/member memberships without actor grants"); }
            if (!open_broker_transport(group_transport, group, port, diagnostic)) { throw std::runtime_error(diagnostic); }
            fmt::print("Broker listening on 127.0.0.1:{}; {} players; {} instances\n",
                port, group.players.size(), group.instances.size());
        } else {
            if (!std::filesystem::exists(module_path)) { throw std::runtime_error("Module path does not exist"); }
            if (!build_only && !simulation_mode && std::filesystem::is_directory(module_path)
                && !workspace.open_if_present_for_recovery(module_path, diagnostic)) {
                throw std::runtime_error("Workspace recovery failed: " + diagnostic);
            }
            if (!stdlib_set) { options.stdlib_path = packaged_stdlib(argument_path(argv[0])); }
            if (!std::filesystem::is_directory(options.stdlib_path / "core")) {
                throw std::runtime_error("Smalls packages missing; install bundled stdlib or set --stdlib PATH");
            }
            nwn1::register_profile_support();
            nw::kernel::config().set_paths(install_path, user_path);
            nw::kernel::config().initialize(std::move(options));
            auto dependency_options = nw::kernel::module_load_options_for_project(
                std::filesystem::is_directory(module_path) ? module_path : module_path.parent_path());
            dependency_options.require_dependencies = true;
            dependency_options.require_native_module = true;
            auto* module = nw::kernel::load_module(module_path, false, dependency_options);
            if (!module) { throw std::runtime_error("Module load failed"); }
            std::vector<AreaNavAsset> nav_assets;
            if (build_only || simulation_mode) {
                NavigationBakeStats stats;
                std::filesystem::path progress;
                if (!ready_path.empty()) {
                    progress = ready_path;
                    progress += ".nav";
                }
                if (!build_module_navigation(*module, module_path, nav_assets, stats, diagnostic, progress)) {
                    throw std::runtime_error(diagnostic);
                }
                fmt::print("Module navigation: {} baked, {} reused, {} without geometry, {} bytes, {:.2f} ms gathering, {:.2f} ms total\n",
                    stats.baked, stats.reused, stats.without_geometry, stats.bytes, static_cast<double>(stats.gather_ns) / 1e6, static_cast<double>(stats.total_ns) / 1e6);
                if (build_only) {
                    nw::kernel::services().shutdown();
                    return 0;
                }
            }
            AccessToken token{};
            std::vector<AccessToken> credentials;
            BrokerLink broker;
            if (config_path.empty()) {
                const uint32_t standalone_capacity = max_players_set ? max_players : run_mode_session_limit(run_mode);
                if (!initialize_host_world(world, standalone_capacity)) { throw std::runtime_error("Cannot initialize module host"); }
                if (!bypass_authentication && (!detail::fill_random_bytes(token) || token == AccessToken{})) {
                    throw std::runtime_error("Cannot generate local client credential");
                }
            } else if (!provision(config, run_mode, world, credentials, broker)) {
                throw std::runtime_error("Invalid read-only host config; version 3 requires tokens or a broker/session capacity within mode limits");
            }
            if (!build_browser_catalog(catalog, world.incarnation, diagnostic)) { throw std::runtime_error(diagnostic); }
            catalog_views.authority.world = world.incarnation;
            catalog_views.authority.service_generation = world.service_generation;
            catalog_views.authority.sequence = (!simulation_mode && workspace.ready()) ? static_cast<uint64_t>(workspace.commit_sequence()) : 0;
            catalog_views.generation = catalog.generation;
            if (!register_view_module(catalog_views.authority, module->handle(), diagnostic)) { throw std::runtime_error(diagnostic); }
            std::vector<nw::smalls::PropsetViewDefinition> information;
            std::vector<nw::smalls::ProfileRecordView> records;
            std::vector<nw::smalls::PropsetAssignmentDefinition> assignments;
            std::vector<nw::smalls::TextAssignmentDefinition> text_assignments;
            std::vector<nw::smalls::TileFieldDefinition> tile_assignments;
            if (!nw::kernel::runtime().profile_replication_views(information, diagnostic)
                || !nw::kernel::runtime().profile_record_views(records, diagnostic)
                || !nw::kernel::runtime().profile_propset_assignments(assignments, diagnostic)
                || !nw::kernel::runtime().profile_text_assignments(text_assignments, diagnostic)
                || !nw::kernel::runtime().profile_tile_assignments(tile_assignments, diagnostic)
                || !register_view_information(catalog_views.authority, 1, information, diagnostic, records, assignments, text_assignments, tile_assignments)) { throw std::runtime_error(diagnostic); }
            if (!simulation_mode && workspace.ready() && workspace.fenced()
                && !recover_workspace_operations(workspace, module_path, catalog_views, catalog, diagnostic)) {
                throw std::runtime_error("Workspace recovery failed: " + diagnostic);
            }
            {
                const std::string_view expected_format = nw::kernel::resman().module_format() == nw::ModuleResourceFormat::native_json
                    ? "json"
                    : "gff";
                uint32_t module_document = 0;
                for (const auto& row : catalog.resources) {
                    if (row.type != nw::ResourceType::ifo || row.format != expected_format) { continue; }
                    if (module_document) { throw std::runtime_error("Multiple Module sources in workspace catalog"); }
                    module_document = row.id;
                }
                if (!register_catalog_module(catalog_views, catalog, module_document, diagnostic)) { throw std::runtime_error(diagnostic); }
            }
            if (!register_view_rule_catalogues(catalog_views.authority, 1, diagnostic)) { throw std::runtime_error(diagnostic); }
            if (!simulation_mode && workspace.ready() && !initialize_workspace_authoring(workspace, module_path, catalog_views, catalog, transport, authoring, diagnostic)) {
                throw std::runtime_error("Workspace authoring initialization failed: " + diagnostic);
            }
            bool opened = false;
            for (uint32_t attempt = 0; attempt < (auto_port ? 32u : 1u); ++attempt) {
                if (auto_port) {
                    uint32_t random = 0;
                    if (!detail::fill_random_bytes({reinterpret_cast<uint8_t*>(&random), sizeof(random)})) { throw std::runtime_error("Cannot choose local server port"); }
                    port = static_cast<uint16_t>(20000 + random % 40000);
                }
                opened = broker.port       ? open_brokered_transport(transport, world, broker, port, diagnostic, module->haks, module->tlk)
                    : !credentials.empty() ? open_transport(transport, world, credentials, port, diagnostic, module->haks, module->tlk)
                                           : open_browser_transport(transport, world, token, catalog, port, diagnostic, module->haks, module->tlk, bypass_authentication);
                if (opened) { break; }
            }
            if (!opened) { throw std::runtime_error(diagnostic); }
            if (!configure_transport_run_mode(transport, run_mode, diagnostic)) { throw std::runtime_error(diagnostic); }
            if (!attach_catalog_views(transport, catalog_views, catalog, diagnostic)) { throw std::runtime_error(diagnostic); }
            if (simulation_mode) {
                if (!seed_set && !detail::fill_random_bytes({reinterpret_cast<uint8_t*>(&sim_seed), sizeof(sim_seed)})) {
                    throw std::runtime_error("Cannot generate simulation seed");
                }
                const size_t module_areas = module->areas.is<nw::Vector<nw::Resref>>()
                    ? module->areas.as<nw::Vector<nw::Resref>>().size()
                    : module->area_count();
                const uint32_t area_capacity = std::clamp<uint32_t>(
                    static_cast<uint32_t>(std::min<size_t>(module_areas, sim_max_areas)),
                    64u, sim_max_areas);
                SimModuleBootstrapStats bootstrap_stats{};
                if (!initialize_sim_runtime(sim_runtime, world, run_mode, sim_seed, monotonic_wall_ns(), area_capacity)
                    || !populate_sim_runtime_from_module(sim_runtime, *module, diagnostic, &bootstrap_stats, nav_assets)) {
                    throw std::runtime_error("Cannot initialize server simulation runtime: " + diagnostic);
                }
                if (!resume_checkpoint_path.empty()) {
                    LiveCheckpointSnapshot resumed_snapshot;
                    if (!read_live_checkpoint_file(resume_checkpoint_path, resumed_snapshot, diagnostic)
                        || !restore_live_checkpoint(sim_runtime, resumed_snapshot, diagnostic)) {
                        throw std::runtime_error("Cannot resume live checkpoint: " + diagnostic);
                    }
                    fmt::print("Resumed live checkpoint '{}'; tick {}; seed {}; {} areas; {} journal rows\n",
                        nw::path_to_string(resume_checkpoint_path),
                        sim_runtime.world.clock.current_tick,
                        sim_runtime.world.seed,
                        resumed_snapshot.areas.size(),
                        resumed_snapshot.journal_rows.size());
                }
                if (!bind_live_sim_areas(catalog_views, catalog, sim_runtime, diagnostic)
                    || !attach_sim_runtime(transport, sim_runtime, diagnostic)) {
                    throw std::runtime_error("Cannot initialize server simulation runtime: " + diagnostic);
                }
                if (run_mode == RunMode::live_game && !checkpoint_dir.empty()) {
                    std::error_code dir_ec;
                    const auto dir_status = std::filesystem::status(checkpoint_dir, dir_ec);
                    if (!dir_ec && std::filesystem::exists(dir_status) && !std::filesystem::is_directory(dir_status)) {
                        throw std::runtime_error("Checkpoint directory path is not a directory");
                    }
                    if (dir_ec || !std::filesystem::exists(dir_status)) {
                        std::filesystem::create_directories(checkpoint_dir, dir_ec);
                        if (dir_ec) {
                            throw std::runtime_error("Cannot create checkpoint directory: " + dir_ec.message());
                        }
                    }
                    const std::filesystem::path target_file = checkpoint_dir / "live_checkpoint.rnlc";
                    const uint64_t interval_ticks = static_cast<uint64_t>(checkpoint_interval_sec)
                        * sim_runtime.world.clock.ticks_per_second;
                    configure_live_checkpoint_scheduler(checkpoint_scheduler, target_file,
                        interval_ticks, sim_runtime.world.clock.current_tick);
                    if (!start_live_checkpoint_writer(checkpoint_writer)) {
                        throw std::runtime_error("Cannot start live checkpoint background writer");
                    }
                    fmt::print("Live checkpoints enabled: '{}' (interval {}s / {} ticks)\n",
                        nw::path_to_string(target_file), checkpoint_interval_sec, interval_ticks);
                }
                fmt::print("Simulation host ({}); seed {}; {} Hz; {} areas ({} nav, {} deferred, {} doors, {} triggers); {} actors; up to {} clients\n",
                    run_mode_name(run_mode), sim_runtime.world.seed, sim_runtime.world.clock.ticks_per_second,
                    bootstrap_stats.areas_registered, bootstrap_stats.areas_with_nav,
                    bootstrap_stats.areas_nav_deferred,
                    bootstrap_stats.doors_registered, bootstrap_stats.triggers_synced,
                    bootstrap_stats.actors_spawned, transport.connection_capacity);
            } else {
                if (workspace.ready()) {
                    const auto schema = detail::workspace_digest("rollnw.workspace/1;operations=0");
                    if (!attach_workspace_transport(transport, workspace, schema, diagnostic)) { throw std::runtime_error(diagnostic); }
                }
                transport.toolset_text_authoring = config_path.empty() && std::filesystem::is_directory(module_path);
                if (transport.toolset_text_authoring && authoring.ready()
                    && !attach_workspace_authoring(transport, authoring, diagnostic)) { throw std::runtime_error(diagnostic); }
                fmt::print("Browsing host; {} catalog resources; {} shared rule catalogues; up to {} clients\n",
                    catalog.resources.size(), catalog_views.authority.rule_catalogues.catalogues().size(), transport.connection_capacity);
            }
            if (config_path.empty()) {
                if (bypass_authentication) {
                    fmt::print("Local client authentication bypass enabled\n");
                } else {
                    // Generated process-lifetime credential for the local operator.
                    std::array<std::string, 1> encoded;
                    encode_access_tokens(std::span{&token, 1}, encoded);
                    fmt::print("Local client token: {}\n", encoded[0]);
                }
            }
            fmt::print("Listening on 127.0.0.1:{}; world {}; {} sessions\n",
                transport.port, world.incarnation, transport.connection_capacity);
            if (broker.port) {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while (!transport.broker_ready && std::chrono::steady_clock::now() < deadline) {
                    TransportStats stats;
                    if (!pump_transport(transport, stats)) { throw std::runtime_error("Broker startup admission failed"); }
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                if (!transport.broker_ready) { throw std::runtime_error("Broker startup admission timed out"); }
            }
        }
        std::signal(SIGINT, stop);
        std::signal(SIGTERM, stop);
        if (!ready_path.empty()) {
            auto temporary = ready_path;
            temporary += ".tmp";
            std::ofstream output{temporary, std::ios::binary};
            output << Json{{"version", 1}, {"port", port}}.dump() << '\n';
            output.close();
            if (!output) { throw std::runtime_error("Cannot write local server readiness"); }
            std::filesystem::rename(temporary, ready_path);
        }
        std::fflush(stdout);
        bool announced_admission = false;
        uint64_t last_activity_ms = 0;
        uint64_t last_checkpoint_failures = 0;
        while (!stopping) {
            uint32_t received = 0;
            uint32_t ticks_ran = 0;
            if (broker_mode) {
                if (!pump_broker_transport(group_transport, received)) { throw std::runtime_error("Broker receive failed"); }
            } else {
                TransportStats stats;
                if (!pump_transport(transport, stats)) { throw std::runtime_error("Network or broker link failed"); }
                received = stats.received;
                if (simulation_mode) {
                    SimTickPlan plan;
                    if (!advance_sim_clock(sim_runtime.world.clock, monotonic_wall_ns(), plan)) {
                        throw std::runtime_error("Simulation clock advance failed");
                    }
                    ticks_ran = plan.tick_count;
                    for (uint32_t step = 0; step < plan.tick_count; ++step) {
                        // advance_sim_clock has already counted the whole catch-up batch.
                        sim_runtime.world.clock.current_tick = plan.first_tick + step;
                        SimTickStats sim_stats{};
                        step_sim_world(sim_runtime, sim_stats);
                        SimPublishStats pub_stats{};
                        publish_sim_views(transport, sim_runtime, pub_stats);
                    }
                    if (plan.paused) {
                        SimPublishStats pub_stats{};
                        publish_sim_views(transport, sim_runtime, pub_stats);
                    }
                    if (checkpoint_scheduler.enabled) {
                        if (ticks_ran > 0) {
                            mark_live_checkpoint_dirty(checkpoint_scheduler);
                        }
                        LiveCheckpointWriterStats ckpt_stats{};
                        poll_live_checkpoint_writer(checkpoint_writer, ckpt_stats);
                        if (ckpt_stats.failed_count > last_checkpoint_failures) {
                            last_checkpoint_failures = ckpt_stats.failed_count;
                            fmt::print(stderr, "Live checkpoint write failed: {}\n", ckpt_stats.last_error);
                            std::fflush(stderr);
                        }
                        std::string ckpt_diag;
                        const auto ckpt_status = tick_live_checkpoint_scheduler(
                            checkpoint_scheduler, sim_runtime, checkpoint_writer, ckpt_diag);
                        if (ckpt_status == LiveCheckpointTickStatus::capture_failed) {
                            fmt::print(stderr, "Live checkpoint capture failed: {}\n", ckpt_diag);
                            std::fflush(stderr);
                        }
                    }
                } else {
                    if (transport.toolset_text_authoring && !transport.workspace
                        && std::ranges::any_of(transport.connections, [](const auto& peer) { return !peer.closed && peer.workspace_discover_pending; })) {
                        // Explicit field editing, never ordinary browsing, creates
                        // the journal. No pump/native operation interleaves attachment.
                        const auto schema = detail::workspace_digest("rollnw.workspace/1;operations=0");
                        if (!workspace.create(module_path, diagnostic)
                            || !attach_workspace_transport(transport, workspace, schema, diagnostic)
                            || !initialize_workspace_authoring(workspace, module_path, catalog_views, catalog, transport, authoring, diagnostic)
                            || !attach_workspace_authoring(transport, authoring, diagnostic)) {
                            throw std::runtime_error("Cannot start workspace editing: " + diagnostic);
                        }
                    }
                    if (authoring.fenced()) {
                        throw std::runtime_error("Workspace authoring requires recovery: " + diagnostic);
                    }
                    if (authoring.ready()) {
                        WorkspaceCheckpointStatus checkpoint_status;
                        if (!maintain_workspace_checkpoints(authoring, detail::network_time_ms(), checkpoint_status, diagnostic)) {
                            throw std::runtime_error("Workspace checkpoint failed: " + diagnostic);
                        }
                    }
                }
                if (transport.broker_ready && !announced_admission) {
                    fmt::print("Broker admission ready; world {}\n", world.incarnation);
                    std::fflush(stdout);
                    announced_admission = true;
                }
            }
            if (received > 0 || ticks_ran > 0) {
                last_activity_ms = detail::network_time_ms();
            }
            if (simulation_mode) {
                if (received == 0 && ticks_ran == 0) {
                    const uint64_t wait_ns = ns_until_next_sim_tick(sim_runtime.world.clock);
                    const uint64_t capped_ns = wait_ns == 0 ? 2000000ULL : std::min<uint64_t>(wait_ns, 2000000ULL);
                    std::this_thread::sleep_for(std::chrono::nanoseconds(capped_ns));
                }
            } else if (received == 0) {
                if (detail::network_time_ms() - last_activity_ms < 20) {
                    std::this_thread::sleep_for(std::chrono::microseconds(100));
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
            }
        }
        result = 0;
    } catch (const Json::exception&) {
        fmt::print(stderr, "Server startup failed: invalid host config field types\n");
    } catch (const std::exception& error) {
        fmt::print(stderr, "Server failed: {}\n", error.what());
    }
    close_transport(transport);
    close_broker_transport(group_transport);
    if (checkpoint_scheduler.enabled && result == 0) {
        std::string ckpt_diag;
        uint64_t final_bytes = 0;
        uint64_t final_write_ns = 0;
        if (!flush_live_checkpoint_shutdown(checkpoint_scheduler, sim_runtime, checkpoint_writer,
                ckpt_diag, &final_bytes, &final_write_ns)) {
            fmt::print(stderr, "Final live checkpoint flush failed: {}\n", ckpt_diag);
            result = 1;
        } else {
            fmt::print("Final live checkpoint flushed: '{}' (tick {}; {} bytes)\n",
                nw::path_to_string(checkpoint_scheduler.target_path),
                sim_runtime.world.clock.current_tick, final_bytes);
            std::fflush(stdout);
        }
    } else {
        stop_live_checkpoint_writer(checkpoint_writer);
    }
    if (authoring.ready() || authoring.fenced()) {
        std::string diagnostic;
        if (!close_workspace_authoring(authoring, diagnostic)) {
            fmt::print(stderr, "Accepted workspace edits remain pending: {}\n", diagnostic);
            result = 1;
        }
    }
    if (workspace.ready()) {
        std::string diagnostic;
        const bool flushed = !workspace.fenced() && workspace.drain_pending_files(diagnostic)
            && workspace.files_sequence() == workspace.commit_sequence();
        if (!flushed) {
            fmt::print(stderr, "Accepted workspace changes remain pending: {}\n",
                diagnostic.empty() ? "recovery or the authoritative file barrier is incomplete" : diagnostic);
            result = 1;
        }
    }
    if (catalog_views.authority.service_generation) {
        std::string diagnostic;
        if (!release_catalog_views(catalog_views, diagnostic) || !unregister_view_module(catalog_views.authority, diagnostic)) {
            fmt::print(stderr, "View cleanup failed: {}\n", diagnostic);
            result = 1;
        }
    }
    if (!broker_mode) { nw::kernel::services().shutdown(); }
    workspace.close();
    return result;
}
