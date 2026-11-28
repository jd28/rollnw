#include "client_null_render.hpp"

#include "browser_home.hpp"
#include "browser_view.hpp"
#include "loading_view.hpp"
#include "local_server.hpp"
#include "object_workbench_view.hpp"
#include "project_import.hpp"
#include "script_commands.hpp"
#include "shell_controller.hpp"
#include "shell_view.hpp"
#include "toolset_backend.hpp"
#include "workspace_view.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/server/protocol_json.hpp>
#include <nw/util/error_context.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>

#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <SDL3/SDL.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <memory>
#include <span>

namespace nw::test {
namespace {
using namespace toolset;
namespace fs = std::filesystem;
using Json = nlohmann::json;
constexpr size_t report_limit = 64 * 1024;

void write_report(const fs::path& directory, std::string_view name, const Json& value)
{
    const auto directory_text = path_to_string(directory);
    ERRARE("[test/panel] writing '{}' in '{}'", name, std::string_view{directory_text});
    const auto bytes = value.dump(2);
    require_with_context(bytes.size() <= report_limit, "Panel report exceeds its limit");
    const auto target = directory / path_from_string(std::string{name} + ".json");
    auto partial = target;
    partial += ".tmp";
    std::ofstream stream{partial, std::ios::binary};
    stream << bytes;
    stream.close();
    require_with_context(bool(stream), "Cannot write panel report");
    fs::rename(partial, target);
}
Json read_report(const fs::path& path)
{
    const auto path_text = path_to_string(path);
    ERRARE("[test/panel] reading '{}'", std::string_view{path_text});
    require_with_context(fs::file_size(path) <= report_limit, "Oversized panel report");
    std::ifstream stream{path, std::ios::binary};
    return Json::parse(stream);
}

// One actual client actor; its services, widget and cache are process-private.
// Rml owns DOM/context storage. No renderer/window/device is constructed.
struct PanelClient {
    NullRenderInterface renderer;
    Rml::Context* context = nullptr;
    Rml::ElementDocument* document = nullptr;
    std::vector<Rml::byte> font;
    RmlSmallsBridge bridge;
    WorkspaceState workspace;
    ShellController shell;
    ToolsetBackend backend;
    CommandContext command;
    ObjectWorkbenchViewState widget;
    BrowserHome home;
    std::vector<WorkbenchTitleBinding> titles;
    std::vector<WorkbenchTextBinding> texts;
    std::string error;
    bool initialized = false;

    void initialize()
    {
        Rml::SetRenderInterface(&renderer);
        initialized = Rml::Initialise();
        require_with_context(initialized, "Cannot initialize headless Rml");
        const fs::path source{ROLLNW_TEST_SOURCE_DIR};
        std::ifstream input{source / "tools/client/assets/fonts/inter/Inter-Medium.ttf", std::ios::binary};
        font = {std::istreambuf_iterator<char>{input}, {}};
        require_with_context(!font.empty() && Rml::LoadFontFace({font.data(), font.size()}, "RollnwSans", Rml::Style::FontStyle::Normal, static_cast<Rml::Style::FontWeight>(500)), "Cannot load panel font");
        context = Rml::CreateContext("independent-panel", {1200, 700});
        require_with_context(context, "Cannot create headless context");
        document = context->LoadDocument(path_to_string(source / "tools/client/ui/panel.rml"));
        require_with_context(document, "Cannot load normal panel document");
        document->Show();
        context->Update();
        backend.bind(&bridge, &shell, &workspace);
    }
    ~PanelClient()
    {
        if (auto* views = backend.server_views()) {
            (void)cancel_browser_home(backend.server_session(), *views, widget, workspace,
                server::detail::network_time_ms(), home, error);
        }
        backend.disconnect_workspace();
        script_command_host().bind(nullptr, nullptr);
        if (context) { Rml::RemoveContext("independent-panel"); }
        if (initialized) { Rml::Shutdown(); }
        Rml::SetRenderInterface(nullptr);
    }
    void poll()
    {
        backend.poll_server_workspace();
        auto* views = backend.server_views();
        require_with_context(views && backend.server_session().phase != BrowserPhase::failed,
            backend.server_session().diagnostic);
        if (!titles.empty()) {
            advance_browser_home(backend.server_session(), *views, backend.server_metadata(), widget, workspace,
                titles, texts, server::detail::network_time_ms(), home);
            require_with_context(home.phase != BrowserHomePhase::failed && home.phase != BrowserHomePhase::reset_required,
                home.diagnostic);
        }
    }
    template <typename Done>
    void wait(Done done)
    {
        const auto deadline = SDL_GetTicks() + 10000;
        do {
            poll();
            if (done()) { return; }
            SDL_Delay(5);
        } while (SDL_GetTicks() < deadline);
        throw std::runtime_error(error_with_context("Panel client progress timed out"));
    }
    void render()
    {
        std::string markup;
        BrowserViewState browser;
        require_with_context(append_workspace_home_start_markup(markup, browser, backend, {}, "test", std::string_view{widget.object_title}),
            "Server Home is unavailable");
        append_workspace_object_workbench_markup(markup, workspace, backend, widget, AreaWorkspaceSurface::properties, ObjectHandle{});
        markup += "</div>";
        document->GetElementById("workspace_content")->SetInnerRML(markup);
        apply_shell_layout(document, shell, {});
        hydrate_object_workbench(document, widget, workspace);
        context->Update();
        (void)sync_object_details_window(document, widget, workspace, true);
        context->Update();
    }
    void click(Rml::Element* element)
    {
        require_with_context(element, "Panel control is missing");
        auto click = capture_object_workbench_click(element, {}, widget, workspace,
            backend.module_generation(), kernel::resman().generation());
        require_with_context(click.has_value(), "Panel control is not actionable");
        auto effect = apply_object_workbench_click(*click, document, widget, workspace, backend, shell, command);
        finish_object_workbench_click(effect, *click, document, widget, workspace, kernel::resman().generation());
        context->Update();
    }
    void select_source(LanguageID language)
    {
        click(document->GetElementById("object_locstring_language"));
        Rml::ElementList options;
        document->GetElementsByClassName(options, "combobox_option");
        const auto found = std::ranges::find_if(options, [&](const auto* option) {
            return option->template GetAttribute<Rml::String>("data-key", "") == std::to_string(uint32_t(language));
        });
        require_with_context(found != options.end(), "Requested language is missing from the normal source selector");
        click(*found);
    }
    void connect(std::string_view endpoint, bool french)
    {
        ERRARE("[test/panel] connecting to '{}', French feminine {}", endpoint, french);
        titles.clear();
        texts.clear();
        const auto opened = backend.open_recent_workspace({std::string{endpoint}, std::string{endpoint}, {}, RecentProjectKind::server},
            ROLLNW_TEST_CLIENT_EXECUTABLE, {});
        require_with_context(opened.status == CommandStatus::pending, opened.message);
        wait([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; });
        require_with_context(backend.execute_command("toolset.module_properties", {}, {}).ok(), "Cannot open server Module Properties");
        command.source = CommandSource::widget;
        command.workspace = &workspace;
        command.active_tab_id = workspace.active_tab_id();
        require_with_context(bridge.active_object() == ObjectHandle{}, "Native Module was published into scripts");
        require_with_context(load_workbench_title_bindings(kernel::runtime(), "toolset.ui", titles, error), error);
        require_with_context(load_workbench_text_bindings(kernel::runtime(), "toolset.ui", texts, error), error);
        wait([&] { return home.details.phase == BrowserDetailsPhase::installed; });
        render();
        click(document->QuerySelector(".object_workbench_surface_button[data-surface='locstring']"));
        require_with_context(widget.object_workbench_surface == ObjectWorkbenchSurface::locstring, "Normal field click did not select text");
        render();
        select_source(french ? LanguageID::french : LanguageID::english);
        if (french) {
            struct Listener final : Rml::EventListener {
                PanelClient& client;
                explicit Listener(PanelClient& value)
                    : client{value}
                {
                }
                void ProcessEvent(Rml::Event& event) override
                {
                    process_object_workbench_change(event, client.widget, client.workspace, client.backend, client.shell, client.command);
                }
            } listener{*this};
            context->AddEventListener("click", &listener, false);
            const auto remove = scope_exit([&] { context->RemoveEventListener("click", &listener, false); });
            auto* gender = document->GetElementById("object_locstring_gender_toggle");
            require_with_context(gender, "Normal gender control is missing");
            gender->DispatchEvent("click", {});
        }
        wait([&] {
            const auto* views = backend.server_views();
            return home.details.text.phase == BrowserDetailsPhase::installed && !home.details.text.request
                && !home.details.request && views->outgoing.empty()
                && std::ranges::all_of(views->rows, [](const auto& row) {
                       return row.phase == BrowserViewPhase::empty || row.phase == BrowserViewPhase::live;
                   });
        });
        require_with_context(widget.locstring_received && widget.locstring_received->selection.language == (french ? LanguageID::french : LanguageID::english)
                && widget.locstring_received->selection.feminine == french,
            "Client received the wrong selected translation");
        (void)sync_object_details_window(document, widget, workspace, true);
        context->Update();
    }
    Json report()
    {
        const auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("object_locstring_text"));
        if (!input) { throw std::runtime_error(error_with_context("Normal panel text control is missing")); }
        require_with_context(input->HasAttribute("disabled") && workspace.read_only
                && workspace.undo_count() == 0 && widget.object_details.external && widget.locstring_received,
            "Normal panel lost its read-only received presentation");
        require_with_context(input->GetValue() == widget.locstring_received->text, "Displayed text differs from received text");
        const auto& session = backend.server_session();
        Json completed = Json::array();
        for (size_t i = 0; i < session.catalog.size(); ++i) {
            if (!session.complete[i]) { continue; }
            require_with_context(session.catalog[i].startup, "Text inspection downloaded a non-startup resource");
            completed.push_back(session.catalog[i].path);
        }
        return {{"version", 1}, {"world", session.dependencies.world}, {"owner", widget.object_details.object.to_ull()},
            {"publication", widget.object_details_publication}, {"request", home.presentation.request},
            {"sequence", session.sequence}, {"session", path_to_string(session.directory)}, {"completed", completed},
            {"field", widget.locstring_received->selection.field}, {"language", uint32_t(widget.locstring_received->selection.language)},
            {"feminine", widget.locstring_received->selection.feminine}, {"text", input->GetValue()},
            {"reference", widget.locstring_received->reference ? Json(*widget.locstring_received->reference) : Json(nullptr)},
            {"read_only", true}, {"undo", workspace.undo_count()}};
    }
    fs::path disconnect()
    {
        const auto path = backend.server_session().directory;
        require_with_context(cancel_browser_home(backend.server_session(), *backend.server_views(), widget, workspace,
                                 server::detail::network_time_ms(), home, error),
            error);
        titles.clear();
        texts.clear();
        backend.disconnect_workspace();
        require_with_context(!widget.locstring_received && !widget.object_details.external && !fs::exists(path),
            "Disconnected client retained its values or session files");
        return path;
    }
};
} // namespace

int run_client_panel_probe(int argc, char* argv[])
{
    fs::path directory;
    try {
        require_with_context(argc == 5, "Expected endpoint, report directory and client role");
        const std::string_view role = argv[4];
        require_with_context(role == "english" || role == "french", "Invalid panel client role");
        directory = path_from_string(argv[3]);
        require_with_context(directory.is_absolute() && fs::is_directory(directory), "Missing panel actor directory");
        PanelClient client;
        client.initialize();
        client.connect(argv[2], role == "french");
        write_report(directory, "initial", client.report());
        bool disconnected = false, reconnected = false, observed1 = false, observed2 = false;
        const auto deadline = SDL_GetTicks() + 30000;
        while (SDL_GetTicks() < deadline) {
            if (!disconnected) { client.poll(); }
            if (fs::exists(directory / "stop")) {
                const auto path = disconnected ? fs::path{} : client.disconnect();
                write_report(directory, "stopped", {{"version", 1}, {"released", true}, {"session", path_to_string(path)}});
                return 0;
            }
            if (role == "english" && !disconnected && !reconnected && fs::exists(directory / "disconnect")) {
                const auto path = client.disconnect();
                disconnected = true;
                write_report(directory, "disconnected", {{"version", 1}, {"session", path_to_string(path)}, {"released", true}});
            }
            if (role == "english" && disconnected && fs::exists(directory / "reconnect")) {
                client.connect(argv[2], false);
                disconnected = false;
                reconnected = true;
                write_report(directory, "reconnected", client.report());
            }
            if (role == "french" && !observed1 && fs::exists(directory / "observe1")) {
                observed1 = true;
                write_report(directory, "observed1", client.report());
            }
            if (role == "french" && !observed2 && fs::exists(directory / "observe2")) {
                observed2 = true;
                write_report(directory, "observed2", client.report());
            }
            SDL_Delay(5);
        }
        throw std::runtime_error("Independent panel scenario timed out");
    } catch (const std::exception& ex) {
        LOG_F(ERROR, "Independent panel client failed: {}", ex.what());
        try {
            if (!directory.empty()) { write_report(directory, "error", {{"error", error_with_context(ex.what())}}); }
        } catch (const std::exception& report_error) {
            LOG_F(ERROR, "Cannot retain panel error report: {}", report_error.what());
        }
        return 1;
    }
}

namespace {
struct ProcessDeleter {
    void operator()(SDL_Process* process) const noexcept
    {
        if (!process) { return; }
        int code = 0;
        if (!SDL_WaitProcess(process, false, &code)) {
            if (SDL_KillProcess(process, true)) {
                SDL_WaitProcess(process, true, &code);
            } else {
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Cannot terminate owned panel client: %s", SDL_GetError());
            }
        }
        SDL_DestroyProcess(process);
    }
};
struct PanelActor {
    fs::path directory;
    std::unique_ptr<SDL_Process, ProcessDeleter> process;
    Sint64 pid = 0;
    bool exited = false;
    int exit_code = -1;
};
void launch_panel_clients(std::span<PanelActor> actors, std::string_view endpoint)
{
    const std::array roles{"english", "french"};
    require_with_context(actors.size() == roles.size(), "Scenario requires two panel clients");
    for (size_t i = 0; i < actors.size(); ++i) {
        auto& actor = actors[i];
        const auto directory = path_to_string(actor.directory);
        ERRARE("[test/panel] launching client {} in '{}'", i, std::string_view{directory});
        fs::create_directories(actor.directory);
        const auto cache = path_to_string(actor.directory / "cache");
        const auto log_path = path_to_string(actor.directory / "client.log");
        const std::string address{endpoint};
        const char* args[]{ROLLNW_TEST_SELF_EXECUTABLE, "--client-panel-probe", address.c_str(), directory.c_str(), roles[i], nullptr};
        std::unique_ptr<SDL_Environment, decltype(&SDL_DestroyEnvironment)> environment{SDL_CreateEnvironment(true), SDL_DestroyEnvironment};
        std::unique_ptr<SDL_IOStream, decltype(&SDL_CloseIO)> log{SDL_IOFromFile(log_path.c_str(), "wb"), SDL_CloseIO};
        const auto properties = SDL_CreateProperties();
        const auto cleanup = scope_exit([&] { SDL_DestroyProperties(properties); });
#ifdef _WIN32
        constexpr auto cache_environment = "LOCALAPPDATA";
#else
        constexpr auto cache_environment = "XDG_CACHE_HOME";
#endif
        require_with_context(environment && log && properties
                && SDL_SetEnvironmentVariable(environment.get(), cache_environment, cache.c_str(), true)
                && SDL_SetEnvironmentVariable(environment.get(), "SDL_VIDEODRIVER", "panel-probe-invalid-driver", true)
                && SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, environment.get())
                && SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args)
                && SDL_SetNumberProperty(properties, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_REDIRECT)
                && SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_STDOUT_POINTER, log.get())
                && SDL_SetBooleanProperty(properties, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true),
            SDL_GetError());
        actor.process.reset(SDL_CreateProcessWithProperties(properties));
        require_with_context(bool(actor.process), SDL_GetError());
        actor.pid = SDL_GetNumberProperty(SDL_GetProcessProperties(actor.process.get()), SDL_PROP_PROCESS_PID_NUMBER, 0);
        require_with_context(actor.pid != 0, "Panel actor process has no identity");
    }
}
void poll_panel_clients(std::span<PanelActor> actors)
{
    for (auto& actor : actors) {
        const auto directory = path_to_string(actor.directory);
        ERRARE("[test/panel] polling client {} in '{}'", actor.pid, std::string_view{directory});
        if (!actor.exited) { actor.exited = SDL_WaitProcess(actor.process.get(), false, &actor.exit_code); }
        require_with_context(!actor.exited || actor.exit_code == 0, "Panel client exited with an error; inspect its retained log/report");
    }
}
void signal(PanelActor& actor, std::string_view command)
{
    std::ofstream stream{actor.directory / path_from_string(command)};
    stream.close();
    require_with_context(bool(stream), "Cannot signal panel actor");
}
std::map<std::string, std::string> authored_files(const fs::path& root)
{
    const auto root_text = path_to_string(root);
    ERRARE("[test/panel] reading authored files in '{}'", std::string_view{root_text});
    std::map<std::string, std::string> result;
    for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator{}; ++it) {
        // Project format's derived/private directory, not authored resources.
        if (it->path() == root / ".rollnw") {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file()) { continue; }
        std::ifstream stream{it->path(), std::ios::binary};
        require_with_context(bool(stream), "Cannot open authored fixture file");
        result.emplace(path_to_string(fs::relative(it->path(), root)), std::string{std::istreambuf_iterator<char>{stream}, {}});
        require_with_context(!stream.bad(), "Cannot read authored fixture file");
    }
    return result;
}

TEST(ClientPanelProcesses, IndependentTranslationsReconnectAndAttachedServerLifetime)
{
#ifdef __APPLE__
    GTEST_SKIP() << "This process fixture requires an isolated XDG_CACHE_HOME or LOCALAPPDATA";
#endif
    const auto scenario_deadline = SDL_GetTicks() + 45000;
    const auto root = fs::absolute("tmp/client_panel_processes");
    fs::remove_all(root);
    fs::create_directories(root);
    const auto project = root / "server-project";
    ASSERT_TRUE(import_module_project("test_data/user/modules/DockerDemo.mod", project).ok);
    const auto module_path = project / "shared/module.ifo.json";
    auto module = read_report(module_path);
    module["name"]["strings"] = Json::array({{{"lang", 0}, {"string", "Module <English>"}},
        {{"lang", uint32_t(LanguageID::french) * 2}, {"string", "Module français"}},
        {{"lang", uint32_t(LanguageID::french) * 2 + 1}, {"string", "Module français féminin"}}});
    {
        std::ofstream stream{module_path};
        stream << module.dump(2);
        ASSERT_TRUE(stream.good());
    }
    const auto before = authored_files(project);
    LocalServer server;
    std::string error;
    ASSERT_TRUE(server.start(local_server_executable(ROLLNW_TEST_CLIENT_EXECUTABLE), project, root / "server", error)) << error;
    std::optional<LocalServerEvent> event;
    const auto ready_by = SDL_GetTicks() + 10000;
    while (!event && SDL_GetTicks() < ready_by) {
        event = server.poll();
        SDL_Delay(5);
    }
    ASSERT_TRUE(event);
    ASSERT_NE(event->port, 0u) << event->message;
    const auto endpoint = "127.0.0.1:" + std::to_string(event->port);
    std::array<PanelActor, 2> actors;
    actors[0].directory = root / "client-a";
    actors[1].directory = root / "client-b";
    launch_panel_clients(actors, endpoint);
    ASSERT_NE(actors[0].pid, actors[1].pid);
    const auto wait = [&](auto done) {
        const auto deadline = std::min(SDL_GetTicks() + 15000, scenario_deadline);
        do {
            poll_panel_clients(actors);
            if (done()) { return true; }
            if (auto stopped = server.poll()) {
                ADD_FAILURE() << stopped->message;
                return false;
            }
            SDL_Delay(5);
        } while (SDL_GetTicks() < deadline);
        return false;
    };
    const auto reported = [&](size_t index, std::string_view name) { return fs::exists(actors[index].directory / path_from_string(std::string{name} + ".json")); };
    ASSERT_TRUE(wait([&] { return reported(0, "initial") && reported(1, "initial"); }));
    ASSERT_FALSE(actors[0].exited);
    ASSERT_FALSE(actors[1].exited);
    std::array<Json, 2> initial;
    for (size_t i = 0; i < actors.size(); ++i) {
        initial[i] = read_report(actors[i].directory / "initial.json");
        const auto session = path_from_string(initial[i]["session"].get<std::string>());
        const auto relative = session.lexically_relative(actors[i].directory / "cache");
        ASSERT_FALSE(relative.empty());
        EXPECT_NE(*relative.begin(), "..");
        EXPECT_TRUE(fs::is_directory(session));
    }
    EXPECT_EQ(initial[0]["world"], initial[1]["world"]);
    EXPECT_EQ(initial[0]["owner"], initial[1]["owner"]);
    EXPECT_NE(initial[0]["session"], initial[1]["session"]);
    EXPECT_EQ(initial[0]["text"], "Module <English>");
    EXPECT_EQ(initial[1]["text"], "Module français féminin");
    EXPECT_EQ(initial[0]["field"], initial[1]["field"]);
    for (const auto& report : initial) {
        EXPECT_TRUE(report["read_only"].get<bool>());
        EXPECT_EQ(report["undo"], 0);
    }
    signal(actors[0], "disconnect");
    ASSERT_TRUE(wait([&] { return reported(0, "disconnected"); }));
    EXPECT_FALSE(fs::exists(path_from_string(initial[0]["session"].get<std::string>())));
    signal(actors[1], "observe1");
    ASSERT_TRUE(wait([&] { return reported(1, "observed1"); }));
    EXPECT_EQ(read_report(actors[1].directory / "observed1.json"), initial[1]);
    signal(actors[0], "reconnect");
    ASSERT_TRUE(wait([&] { return reported(0, "reconnected"); }));
    const auto reconnected = read_report(actors[0].directory / "reconnected.json");
    EXPECT_EQ(reconnected["world"], initial[0]["world"]);
    EXPECT_EQ(reconnected["owner"], initial[0]["owner"]);
    EXPECT_EQ(reconnected["text"], initial[0]["text"]);
    EXPECT_NE(reconnected["session"], initial[0]["session"]);
    signal(actors[1], "observe2");
    ASSERT_TRUE(wait([&] { return reported(1, "observed2"); }));
    EXPECT_EQ(read_report(actors[1].directory / "observed2.json"), initial[1]);
    for (auto& actor : actors) {
        signal(actor, "stop");
    }
    ASSERT_TRUE(wait([&] { return actors[0].exited && actors[1].exited; }));
    for (const auto& actor : actors) {
        EXPECT_TRUE(read_report(actor.directory / "stopped.json")["released"].get<bool>());
    }
    EXPECT_FALSE(fs::exists(path_from_string(initial[1]["session"].get<std::string>())));
    EXPECT_FALSE(fs::exists(path_from_string(reconnected["session"].get<std::string>())));
    SDL_Delay(100); // LocalServer polls its process at 100 ms intervals.
    ASSERT_FALSE(server.poll());
    ASSERT_TRUE(server.active());
    ASSERT_EQ(server.port(), event->port);
    ASSERT_EQ(authored_files(project), before);
    server.stop();
    ASSERT_FALSE(server.active());
    ASSERT_EQ(authored_files(project), before);
    write_report(root, "processes", {{"version", 1}, {"pids", {actors[0].pid, actors[1].pid}}, {"exits", {actors[0].exit_code, actors[1].exit_code}}, {"server_survived", true}, {"authored_unchanged", true}, {"owner_stopped_server", true}});
}
} // namespace
} // namespace nw::test
