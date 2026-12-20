#include "area_map.hpp"
#include "dialog_document.hpp"
#include "local_server.hpp"
#include "toolset_backend.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/Erf.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <thread>

namespace nw::toolset {
namespace {
TEST(ClientLocalServerProgress, OnlyNewValidCountsExtendStartup)
{
    const auto directory = nw::create_unique_tmp_path();
    SCOPE_EXIT([&] { std::filesystem::remove_all(directory); });
    const auto file = directory / "ready.json.nav";
    NavigationProgress progress;
    uint64_t now = 0;
    auto report = [&](const char* row) {
        std::ofstream{file} << row;
        now += 500;
        return progress.poll(file, now);
    };
    EXPECT_FALSE(report("1 0 0"));
    EXPECT_FALSE(report("2 604 3"));
    EXPECT_FALSE(report("2 604 1 junk"));
    EXPECT_TRUE(report("0 604 0"));
    EXPECT_FALSE(report("0 604 0"));
    EXPECT_TRUE(report("120 604 56"));
    EXPECT_FALSE(report("119 604 55"));
    EXPECT_FALSE(report("121 605 57"));
    EXPECT_FALSE(report("605 604 541"));
    EXPECT_NE(progress.message.find("120 / 604"), std::string::npos);
    now += 120000;
    EXPECT_FALSE(report("120 604 56"));
    EXPECT_TRUE(report("604 604 540"));
    EXPECT_EQ(progress.message, "Navigation ready.");
    EXPECT_FALSE(report("604 604 540"));
}

class ClientLocalServer : public ::testing::Test {
protected:
    void SetUp() override
    {
        kernel::services().shutdown();
        kernel::services().start();
        root = std::filesystem::absolute(std::filesystem::path{"tmp/client_local_server"}
            / ::testing::UnitTest::GetInstance()->current_test_info()->name());
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        archive = root / "module with spaces ; $.mod";
        Erf source{"test_data/user/modules/DockerDemo.mod"};
        ASSERT_TRUE(source.valid());
        for (const auto* name : {"nw_chicken.utc", "cloth028.uti", "alue_ranger.dlg"}) {
            ASSERT_TRUE(source.add(std::filesystem::path{"test_data/user/development"} / name));
        }
        ASSERT_TRUE(source.save_as(archive));
        module = root / "native module ; $";
        const auto imported = import_module_project(archive, module);
        ASSERT_TRUE(imported.ok) << imported.message;
    }

    std::optional<LocalServerEvent> wait(LocalServer& server)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        while (std::chrono::steady_clock::now() < deadline) {
            if (auto event = server.poll()) { return event; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        return std::nullopt;
    }

    std::optional<RecentProjectEntry> connect(ToolsetBackend& backend)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (auto recent = backend.take_recent_workspace()) {
                EXPECT_EQ(backend.server_metadata().phase, BrowserMetadataPhase::ready);
                EXPECT_NE(backend.server_metadata().requests[0], 0);
                EXPECT_NE(backend.server_metadata().requests[1], 0);
                EXPECT_FALSE(backend.workspace_loading());
                return recent;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        return std::nullopt;
    }

    const std::filesystem::path executable{ROLLNW_TEST_SERVER_EXECUTABLE};
    std::filesystem::path root, module, archive;
};

TEST_F(ClientLocalServer, EndpointConnectsWithoutOwningTheServer)
{
    LocalServer server;
    std::string error;
    ASSERT_TRUE(server.start(executable, module, root / "sessions", error)) << error;
    const auto ready = wait(server);
    ASSERT_TRUE(ready);
    ASSERT_NE(ready->port, 0u) << ready->message;
    const auto endpoint = "127.0.0.1:" + std::to_string(ready->port);
    WorkspaceState workspace;
    ShellController shell;
    {
        ToolsetBackend backend;
        backend.bind(nullptr, &shell, &workspace);
        EXPECT_EQ(backend.open_recent_workspace({endpoint, endpoint, {}, RecentProjectKind::server}, {}, {}).status,
            CommandStatus::pending);
        EXPECT_TRUE(backend.workspace_loading());
        const auto recent = connect(backend);
        ASSERT_TRUE(recent);
        EXPECT_FALSE(backend.workspace_loading());
        EXPECT_EQ(recent->kind, RecentProjectKind::server);
        EXPECT_EQ(recent->path, endpoint);
        EXPECT_EQ(recent->name, "demo");
        EXPECT_EQ(backend.console_execute("toolset.open_resource areas/start.caf.json", {}).status, CommandStatus::success);
        const auto opened_by = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        while (workspace.active_tab()->kind != WorkspaceTabKind::area && std::chrono::steady_clock::now() < opened_by) {
            backend.poll_server_workspace();
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        EXPECT_EQ(workspace.active_tab()->kind, WorkspaceTabKind::area);
        EXPECT_EQ(backend.console_execute("workspace.save_tab", {}).status, CommandStatus::rejected);
        EXPECT_FALSE(workspace.has_dirty_tabs());
        const auto quit = backend.console_execute("workspace.quit", {});
        EXPECT_TRUE(quit.ok());
        EXPECT_TRUE(quit.quit_requested);
        EXPECT_FALSE(backend.console_execute("workspace.quit --save", {}).quit_requested);
        EXPECT_NE(recent->activity.find("read-only"), std::string::npos);
        backend.disconnect_workspace();
        EXPECT_FALSE(backend.workspace_loading());
    }
    EXPECT_TRUE(server.active());
    EXPECT_FALSE(server.poll());
    // A second client can still connect after the first client goes away.
    ToolsetBackend second;
    second.bind(nullptr, &shell, &workspace);
    ASSERT_EQ(second.open_recent_workspace({endpoint, endpoint, {}, RecentProjectKind::server}, {}, {}).status,
        CommandStatus::pending);
    ASSERT_TRUE(connect(second));
    server.stop();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{20};
    while (second.workspace_target().activity.find("closed") == std::string::npos && std::chrono::steady_clock::now() < deadline) {
        second.poll_server_workspace();
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    EXPECT_NE(second.workspace_target().activity.find("closed"), std::string::npos);
    EXPECT_EQ(second.server_metadata().phase, BrowserMetadataPhase::failed);
    EXPECT_FALSE(second.workspace_loading());
    second.disconnect_workspace();
    EXPECT_EQ(second.server_metadata().phase, BrowserMetadataPhase::idle);
}

TEST_F(ClientLocalServer, MetadataCancellationReconnectAndFailureUseTheNormalStartupLifecycle)
{
    LocalServer server;
    std::string error;
    ASSERT_TRUE(server.start(executable, module, root / "sessions", error)) << error;
    const auto ready = wait(server);
    ASSERT_TRUE(ready);
    ASSERT_NE(ready->port, 0);
    const auto endpoint = "127.0.0.1:" + std::to_string(ready->port);
    WorkspaceState workspace;
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
    const auto begin = [&] {
        EXPECT_EQ(backend.open_recent_workspace({endpoint, endpoint, {}, RecentProjectKind::server}, {}, {}).status, CommandStatus::pending);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        while (backend.server_metadata().phase == BrowserMetadataPhase::idle && std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        EXPECT_EQ(backend.server_metadata().phase, BrowserMetadataPhase::discovering);
        EXPECT_TRUE(backend.workspace_loading());
        EXPECT_FALSE(backend.take_recent_workspace());
    };
    begin();
    const auto old_directory = backend.server_metadata().session_directory;
    backend.disconnect_workspace();
    EXPECT_EQ(backend.server_metadata().phase, BrowserMetadataPhase::idle);
    EXPECT_FALSE(backend.workspace_loading());
    EXPECT_TRUE(server.active());
    begin();
    EXPECT_NE(backend.server_metadata().session_directory, old_directory);
    ASSERT_TRUE(connect(backend));
    EXPECT_EQ(workspace.active_tab()->kind, WorkspaceTabKind::home);
    EXPECT_FALSE(std::filesystem::exists(backend.current_project_dir() / "areas/start.caf.json"));
    EXPECT_FALSE(std::filesystem::exists(backend.current_project_dir() / "blueprints/creatures/nw_chicken.utc.json"));
    backend.disconnect_workspace();
    begin();
    server.stop();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{20};
    while (backend.workspace_loading() && std::chrono::steady_clock::now() < deadline) {
        backend.poll_server_workspace();
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    EXPECT_EQ(backend.server_metadata().phase, BrowserMetadataPhase::failed);
    EXPECT_FALSE(backend.workspace_loading());
    EXPECT_FALSE(backend.server_metadata().diagnostic.empty());
    EXPECT_FALSE(backend.take_recent_workspace());
}

TEST_F(ClientLocalServer, FilesystemConnectionOwnsAndStopsItsServer)
{
    WorkspaceState workspace;
    ShellController shell;
    {
        ToolsetBackend backend;
        backend.bind(nullptr, &shell, &workspace);
        ASSERT_EQ(backend.open_recent_workspace({"Module", module.string()}, ROLLNW_TEST_CLIENT_EXECUTABLE,
                             root / "sessions")
                      .status,
            CommandStatus::pending);
        const auto recent = connect(backend);
        ASSERT_TRUE(recent);
        EXPECT_EQ(recent->kind, RecentProjectKind::project);
        EXPECT_EQ(recent->path, module.string());
        EXPECT_NE(recent->activity.find("read-only"), std::string::npos);
        backend.disconnect_workspace();
    }
    // Browsing startup does not create an edit database.
    EXPECT_FALSE(std::filesystem::exists(module.string() + ".edit.sqlite"));
    LocalServer replacement;
    std::string error;
    ASSERT_TRUE(replacement.start(executable, module, root / "sessions", error)) << error;
    const auto ready = wait(replacement);
    ASSERT_TRUE(ready);
    EXPECT_NE(ready->port, 0u) << ready->message;
    replacement.stop();
    EXPECT_FALSE(replacement.active());
}

TEST_F(ClientLocalServer, FailedStartupReportsExitWithoutReadiness)
{
    const auto invalid = root / "invalid.mod";
    {
        std::ofstream output{invalid};
        output << "invalid module";
    }
    LocalServer server;
    std::string error;
    ASSERT_TRUE(server.start(executable, invalid, root / "sessions", error)) << error;
    const auto event = wait(server);
    ASSERT_TRUE(event);
    EXPECT_EQ(event->port, 0u);
    EXPECT_FALSE(server.active());
    EXPECT_FALSE(event->message.empty());
    EXPECT_TRUE(std::filesystem::is_regular_file(server.log_path()));
}

TEST_F(ClientLocalServer, ConnectionFilesPreserveWorkspacePreconditions)
{
    const auto settings = root / "connection.json";
    std::ofstream{settings} << R"({"port":27881})";
    const std::array targets{settings, std::filesystem::path{"127.0.0.1:27881"}};
    ToolsetBackend backend;
    for (const auto& target : targets) {
        const auto rejected = backend.connect_workspace(target);
        EXPECT_EQ(rejected.status, CommandStatus::rejected);
        EXPECT_EQ(rejected.message, "Workspace unavailable");
    }

    WorkspaceState workspace;
    ShellController shell;
    backend.bind(nullptr, &shell, &workspace);
    workspace.open_tab("resource:unsaved", "Unsaved", WorkspaceTabKind::resource);
    ASSERT_TRUE(workspace.set_tab_dirty("resource:unsaved", true));
    for (const auto& target : targets) {
        const auto rejected = backend.connect_workspace(target);
        EXPECT_EQ(rejected.status, CommandStatus::rejected);
        EXPECT_EQ(rejected.message, "Save or discard local documents before connecting");
        EXPECT_EQ(workspace.active_tab_id(), "resource:unsaved");
        EXPECT_TRUE(workspace.has_dirty_tabs());
        EXPECT_FALSE(workspace.read_only);
    }

    ASSERT_TRUE(workspace.set_tab_dirty("resource:unsaved", false));
    std::ofstream{settings} << R"({"port":65536})";
    EXPECT_EQ(backend.connect_workspace(settings).status, CommandStatus::rejected);
    EXPECT_EQ(workspace.active_tab_id(), "resource:unsaved");
    EXPECT_FALSE(workspace.read_only);
}

TEST_F(ClientLocalServer, DisconnectDropsUnconsumedConnectionNotification)
{
    WorkspaceState workspace;
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"Module", module.string()}, ROLLNW_TEST_CLIENT_EXECUTABLE, {}).status,
        CommandStatus::pending);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    while (backend.workspace_target().activity.find("Connected") == std::string::npos
        && std::chrono::steady_clock::now() < deadline) {
        backend.poll_server_workspace();
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    ASSERT_NE(backend.workspace_target().activity.find("Connected"), std::string::npos);
    backend.disconnect_workspace();
    EXPECT_FALSE(backend.take_recent_workspace());
}

TEST_F(ClientLocalServer, FailedResourceRefreshWaitsForExplicitRetry)
{
    {
        const auto project = root / "native";
        const auto imported = import_module_project(archive, project);
        ASSERT_TRUE(imported.ok) << imported.message;
        std::filesystem::copy_file(project / "shared/conversations/alue_ranger.dlg.json", project / "shared/test_dialog.dlg.json");
        WorkspaceState workspace;
        ShellController shell;
        ToolsetBackend backend;
        backend.bind(nullptr, &shell, &workspace);
        const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
        ASSERT_EQ(backend.open_recent_workspace({"Module", project.string()}, ROLLNW_TEST_CLIENT_EXECUTABLE, {}).status,
            CommandStatus::pending);
        ASSERT_TRUE(connect(backend));
        const auto expected_format = ModuleResourceFormat::native_json;
        ASSERT_EQ(kernel::resman().module_format(), expected_format);
        auto& session = backend.server_session();
        const auto published = session.published;
        const auto* mounted = kernel::resman().module_container();
        constexpr auto command = "toolset.open_resource test_dialog.dlg.json";
        const auto requested = backend.console_execute(command, {});
        ASSERT_EQ(requested.status, CommandStatus::pending) << requested.message;
        // Force the registry refresh contract to fail after the download completes.
        kernel::resman().unfreeze();
        const auto generation = kernel::resman().generation();
        // Optional startup-model warnings may arrive while the download is pending.
        // Only the resource-open error marks completion of the failed refresh.
        const auto is_error = [](const auto& line) { return line.first == "error"; };
        const auto error_count = [&] { return std::ranges::count_if(shell.output_lines, is_error); };
        const auto errors_before = error_count();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        while (!session.open_path.empty() && std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ASSERT_TRUE(session.open_path.empty());
        ASSERT_EQ(error_count(), errors_before + 1);
        EXPECT_EQ(session.published, published);
        EXPECT_EQ(kernel::resman().generation(), generation);
        EXPECT_EQ(kernel::resman().module_container(), mounted);
        const auto failed = std::find_if(shell.output_lines.rbegin(), shell.output_lines.rend(), is_error);
        ASSERT_NE(failed, shell.output_lines.rend());
        EXPECT_NE(failed->second.find("Resource publication requires the active session module registry"), std::string::npos)
            << failed->second;
        for (int frame = 0; frame < 10; ++frame) {
            backend.poll_server_workspace();
        }
        EXPECT_EQ(error_count(), errors_before + 1);
        EXPECT_NE(workspace.active_tab()->kind, WorkspaceTabKind::dialog);

        kernel::resman().build_registry();
        const auto retried = backend.console_execute(command, {});
        EXPECT_EQ(retried.status, CommandStatus::success) << retried.message;
        EXPECT_EQ(workspace.active_tab()->kind, WorkspaceTabKind::dialog);
        EXPECT_EQ(kernel::resman().module_format(), expected_format);
        EXPECT_EQ(session.published, session.complete);
        const auto retried_generation = kernel::resman().generation();
        EXPECT_EQ(backend.console_execute(command, {}).status, CommandStatus::success);
        EXPECT_EQ(kernel::resman().generation(), retried_generation);
    }
}

TEST_F(ClientLocalServer, NativeBlueprintTabsAvoidDocumentsWhileDialogsUseExistingLoader)
{
    const auto project = root / "native";
    ASSERT_TRUE(import_module_project(archive, project).ok);
    // A reimport may preserve stale source files. Native metadata must win in
    // the client catalog even when the old module.ifo sorts before the JSON.
    Erf legacy_source{archive};
    const auto legacy_module = legacy_source.demand({Resref{"module"}, ResourceType::ifo});
    ASSERT_GT(legacy_module.bytes.size(), 0u);
    ASSERT_TRUE(legacy_module.bytes.write_to(project / "shared/module.ifo"));
    struct Selected {
        const char* fixture;
        const char* path;
        WorkspaceTabKind kind;
    };
    constexpr std::array selected{
        Selected{"blueprints/creatures/nw_chicken.utc.json", "selected_creature.utc.json", WorkspaceTabKind::preview},
        Selected{"blueprints/items/cloth028.uti.json", "selected_item.uti.json", WorkspaceTabKind::preview},
        Selected{"conversations/alue_ranger.dlg.json", "selected_dialog.dlg.json", WorkspaceTabKind::dialog},
    };
    for (const auto& row : selected) {
        std::filesystem::copy_file(project / "shared" / row.fixture,
            project / "shared" / row.path);
    }
    std::vector<std::pair<std::filesystem::path, ByteArray>> source;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(project)) {
        if (entry.is_regular_file()) { source.emplace_back(entry.path(), ByteArray::from_file(entry.path())); }
    }
    WorkspaceState workspace;
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"Module", std::string{path_to_string(project)}}, ROLLNW_TEST_CLIENT_EXECUTABLE, {}).status,
        CommandStatus::pending);
    ASSERT_TRUE(connect(backend));
    auto& session = backend.server_session();
    const auto legacy_metadata = std::ranges::find(session.catalog, "module.ifo", &server::CatalogResource::path);
    ASSERT_NE(legacy_metadata, session.catalog.end());
    EXPECT_FALSE(session.complete[legacy_metadata->id - 1]);
    EXPECT_FALSE(std::filesystem::exists(session.resources_path / "module.ifo"));
    const auto cache = session.directory;
    for (size_t index = 0; index < selected.size(); ++index) {
        const auto& row = selected[index];
        SCOPED_TRACE(row.path);
        const auto catalog = std::ranges::find(session.catalog, row.path, &server::CatalogResource::path);
        ASSERT_NE(catalog, session.catalog.end());
        ASSERT_FALSE(session.complete[catalog->id - 1]);
        const auto generation = kernel::resman().generation();
        const auto command = "toolset.open_resource " + std::string{row.path};
        const auto native_count = kernel::objects().object_count();
        const auto received_before = session.received;
        ASSERT_EQ(backend.console_execute(command, {}).status, index < 2 ? CommandStatus::success : CommandStatus::pending);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        while (!session.open_path.empty() && std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ASSERT_TRUE(session.open_path.empty());
        ASSERT_EQ(workspace.active_tab()->kind, row.kind);
        ASSERT_EQ(workspace.active_tab()->detail, row.path);
        EXPECT_TRUE(kernel::resman().is_frozen());
        EXPECT_EQ(kernel::resman().module_format(), ModuleResourceFormat::native_json);
        const auto cached = session.resources_path / row.path;
        const auto original = project / "shared" / row.path;
        if (index < 2) {
            EXPECT_FALSE(session.complete[catalog->id - 1]);
            EXPECT_FALSE(session.published[catalog->id - 1]);
            EXPECT_FALSE(std::filesystem::exists(cached));
            EXPECT_EQ(kernel::resman().generation(), generation);
            EXPECT_EQ(session.received, received_before);
            EXPECT_EQ(kernel::objects().object_count(), native_count);
            EXPECT_EQ(workspace.active_tab()->document.object(), ObjectHandle{});
        } else {
            EXPECT_TRUE(session.published[catalog->id - 1]);
            EXPECT_GT(kernel::resman().generation(), generation);
            EXPECT_EQ(ByteArray::from_file(cached), ByteArray::from_file(original));
            EXPECT_EQ(kernel::resman().demand(Resource::from_path(row.path)).bytes, ByteArray::from_file(original));
            DialogDocumentSnapshot baseline, received;
            load_dialog_document(original, baseline);
            load_dialog_document(cached, received);
            ASSERT_EQ(baseline.status, DialogDocumentStatus::ready);
            ASSERT_EQ(received.status, DialogDocumentStatus::ready) << received.diagnostic;
            EXPECT_EQ(received.rows.size(), baseline.rows.size());
            EXPECT_EQ(received.text, baseline.text);
            EXPECT_GT(received.entry_count, 0u);
            EXPECT_EQ(received.entry_count, baseline.entry_count);
            EXPECT_EQ(received.reply_count, baseline.reply_count);
        }
        EXPECT_EQ(backend.console_execute("workspace.save_tab", {}).status, CommandStatus::rejected);
        EXPECT_FALSE(workspace.has_dirty_tabs());
        const auto published_generation = kernel::resman().generation();
        const auto received_bytes = session.received;
        const auto object = workspace.active_tab()->document.object();
        ASSERT_EQ(backend.console_execute(command, {}).status, CommandStatus::success);
        EXPECT_EQ(kernel::resman().generation(), published_generation);
        EXPECT_EQ(session.received, received_bytes);
        EXPECT_EQ(workspace.active_tab()->document.object(), object);
        for (size_t unopened = index + 1; unopened < selected.size(); ++unopened) {
            EXPECT_FALSE(std::filesystem::exists(session.resources_path / selected[unopened].path));
        }
    }
    backend.disconnect_workspace();
    EXPECT_FALSE(std::filesystem::exists(cache));
    for (const auto& [path, bytes] : source) {
        EXPECT_EQ(ByteArray::from_file(path), bytes) << path;
    }
}

TEST_F(ClientLocalServer, AreaTabOpensWithoutDownloadingOrDeserializingItsAuthoredDocument)
{
    const auto project = root / "native";
    ASSERT_TRUE(import_module_project(archive, project).ok);
    WorkspaceState workspace;
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"Module", project.string()}, ROLLNW_TEST_CLIENT_EXECUTABLE, {}).status,
        CommandStatus::pending);
    ASSERT_TRUE(connect(backend));
    auto& session = backend.server_session();
    const auto row = std::ranges::find(session.catalog, "areas/start.caf.json", &server::CatalogResource::path);
    ASSERT_NE(row, session.catalog.end());
    ASSERT_EQ(session.complete[row->id - 1], 0);
    const auto received = session.received;
    const auto queued = session.queued;
    const auto result = backend.console_execute("toolset.open_resource areas/start.caf.json", {});
    ASSERT_EQ(result.status, CommandStatus::success) << result.message;
    ASSERT_EQ(workspace.active_tab()->kind, WorkspaceTabKind::area);
    EXPECT_EQ(workspace.active_tab()->detail, row->path);
    EXPECT_EQ(workspace.active_tab()->document.object(), ObjectHandle{});
    EXPECT_TRUE(session.open_path.empty());
    for (int frame = 0; frame < 10; ++frame) {
        backend.poll_server_workspace();
    }
    EXPECT_EQ(session.complete[row->id - 1], 0);
    EXPECT_EQ(session.queued, queued);
    EXPECT_EQ(session.received, received);
    EXPECT_FALSE(std::filesystem::exists(session.resources_path / row->path));
    const auto opened = backend.server_area_open();
    ASSERT_EQ(backend.console_execute("toolset.open_resource areas/start.caf.json", {}).status, CommandStatus::success);
    EXPECT_EQ(backend.server_area_open(), opened + 1);
    EXPECT_EQ(session.complete[row->id - 1], 0);
}

TEST_F(ClientLocalServer, LegacyModuleIsRejectedBeforeReadiness)
{
    LocalServer server;
    std::string error;
    ASSERT_TRUE(server.start(executable, archive, root / "sessions", error)) << error;
    const auto event = wait(server);
    ASSERT_TRUE(event);
    EXPECT_EQ(event->port, 0u);
    EXPECT_FALSE(server.active());
    const auto log = ByteArray::from_file(server.log_path());
    EXPECT_NE(log.string_view().find("native JSON module required"), std::string_view::npos);
}

TEST_F(ClientLocalServer, CompletedMinimapsDoNotInvalidateTheWorkspaceOrRegenerate)
{
    const auto project = root / "native";
    const auto imported = import_module_project(archive, project);
    ASSERT_TRUE(imported.ok) << imported.message;
    WorkspaceState workspace;
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"Module", project.string()}, ROLLNW_TEST_CLIENT_EXECUTABLE, {}).status,
        CommandStatus::pending);
    ASSERT_TRUE(connect(backend));
    const std::array areas{LoadedAreaEntry{"Start", "start", "areas/start.caf.json", {}}};
    const auto map = project_area_map_path(backend.server_session().directory / "minimaps"
            / std::to_string(backend.server_session().content_revision),
        "start");
    ASSERT_FALSE(std::filesystem::exists(map));
    backend.request_area_maps(areas);
    backend.request_area_maps({}); // Scroll away while the compact source is downloading.
    const auto hidden_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    while (backend.server_session().completed_maps.empty() && std::chrono::steady_clock::now() < hidden_deadline) {
        EXPECT_TRUE(backend.poll_server_workspace().area_maps.empty());
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    ASSERT_FALSE(backend.server_session().completed_maps.empty());
    EXPECT_FALSE(std::filesystem::exists(map));
    backend.request_area_maps(areas); // Returning to the row composes the retained complete source.
    size_t workspace_updates = 0;
    std::vector<std::filesystem::path> completed;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    while (!std::filesystem::exists(map) && std::chrono::steady_clock::now() < deadline) {
        const auto updates = backend.poll_server_workspace();
        workspace_updates += updates.workspace_changed;
        for (const auto& update : updates.area_maps) {
            EXPECT_EQ(update.resref, "start");
            completed.push_back(update.map_path);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    ASSERT_TRUE(std::filesystem::is_regular_file(map));
    ASSERT_EQ(completed, std::vector{map});
    const auto generated = std::filesystem::last_write_time(map);
    for (int frame = 0; frame < 60; ++frame) {
        backend.request_area_maps(areas);
        const auto updates = backend.poll_server_workspace();
        workspace_updates += updates.workspace_changed;
        EXPECT_TRUE(updates.area_maps.empty());
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    EXPECT_EQ(std::filesystem::last_write_time(map), generated);
    RecordProperty("workspace_invalidations", static_cast<int>(workspace_updates));
    EXPECT_EQ(workspace_updates, 0u);
    auto& session = backend.server_session();
    const auto summary = std::ranges::find_if(session.catalog, [](const auto& row) {
        return row.format == "tiles" && row.path == "areas/start.caf.json.tiles";
    });
    ASSERT_NE(summary, session.catalog.end());
    // A failed replacement must not blank the last complete image.
    std::ofstream{session.directory / "minimaps" / (std::to_string(summary->id) + ".json")} << "invalid";
    session.completed_maps.push_back(summary->id);
    const auto failed = backend.poll_server_workspace();
    ASSERT_EQ(failed.area_maps.size(), 1u);
    EXPECT_EQ(failed.area_maps[0].map_path, map);
    EXPECT_EQ(std::filesystem::last_write_time(map), generated);
    ASSERT_FALSE(shell.output_lines.empty());
    EXPECT_EQ(shell.output_lines.back().first, "warn");
}

TEST_F(ClientLocalServer, AreaSelectionOpensBeforeQueuedMinimapsFinish)
{
    const auto project = root / "native";
    const auto imported = import_module_project(archive, project);
    ASSERT_TRUE(imported.ok) << imported.message;
    std::vector<LoadedAreaEntry> areas;
    for (int i = 0; i < 8; ++i) {
        const auto resref = "preview" + std::to_string(i);
        const auto resource = "areas/" + resref + ".caf.json";
        std::filesystem::copy_file(project / "shared/areas/start.caf.json", project / "shared" / resource);
        areas.push_back({resref, resref, resource});
    }
    WorkspaceState workspace;
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"Module", project.string()}, ROLLNW_TEST_CLIENT_EXECUTABLE, {}).status,
        CommandStatus::pending);
    ASSERT_TRUE(backend.workspace_loading());
    ASSERT_TRUE(connect(backend));
    ASSERT_FALSE(backend.workspace_loading());
    backend.request_area_maps(areas);
    backend.poll_server_workspace(); // A thumbnail batch may already be in flight.
    ASSERT_EQ(backend.console_execute("toolset.open_resource areas/start.caf.json", {}).status, CommandStatus::success);
    size_t completed = 0;
    double max_poll_ms = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    while (workspace.active_tab()->kind != WorkspaceTabKind::area && std::chrono::steady_clock::now() < deadline) {
        const auto updates = backend.poll_server_workspace();
        EXPECT_FALSE(backend.workspace_loading());
        EXPECT_TRUE(updates.area_maps.empty());
        completed += updates.area_maps.size();
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    ASSERT_EQ(workspace.active_tab()->kind, WorkspaceTabKind::area);
    RecordProperty("minimaps_completed_before_area_open", static_cast<int>(completed));
    EXPECT_EQ(completed, 0u);
    while (completed < areas.size() && std::chrono::steady_clock::now() < deadline) {
        const auto start = std::chrono::steady_clock::now();
        const auto updates = backend.poll_server_workspace();
        const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        max_poll_ms = std::max(max_poll_ms, elapsed);
        EXPECT_LE(updates.area_maps.size(), 1u);
        completed += updates.area_maps.size();
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    EXPECT_EQ(completed, areas.size());
    RecordProperty("maximum_thumbnail_poll_ms", std::to_string(max_poll_ms));
}

TEST_F(ClientLocalServer, TileEditRefreshesBrowsingPeerThumbnailBeforeCheckpoint)
{
    using namespace nw::server;
    auto* area = kernel::objects().make<Area>();
    ASSERT_NE(area, nullptr);
    area->uuid = *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc");
    area->name.add(LanguageID::english, "Thumbnail acceptance");
    area->tileset_resref = Resref{"tcn01"};
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->tiles[0].id = 0;
    nlohmann::json original;
    serialize(area, original);
    kernel::objects().destroy(area->handle());
    const auto authored = module / "shared/areas/thumbnail.caf.json";
    std::ofstream{authored} << original.dump();
    LocalServer server;
    std::string error;
    ASSERT_TRUE(server.start(executable, module, root / "sessions", error)) << error;
    const auto ready = wait(server);
    ASSERT_TRUE(ready && ready->port) << (ready ? ready->message : "No readiness");
    const auto endpoint = "127.0.0.1:" + std::to_string(ready->port);
    WorkspaceState editor_workspace, reader_workspace;
    ShellController editor_shell, reader_shell;
    ToolsetBackend editor, reader;
    editor.bind(nullptr, &editor_shell, &editor_workspace);
    reader.bind(nullptr, &reader_shell, &reader_workspace);
    const auto cleanup = create_scope_exit([&] { reader.disconnect_workspace(); editor.disconnect_workspace(); });
    for (auto* backend : {&editor, &reader}) {
        ASSERT_EQ(backend->open_recent_workspace({endpoint, endpoint, {}, RecentProjectKind::server}, {}, {}).status, CommandStatus::pending);
        ASSERT_TRUE(connect(*backend));
    }
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    auto& session = editor.server_session();
    auto* views = editor.server_views();
    auto* authoring = editor.server_authoring();
    ASSERT_TRUE(views && authoring);
    const auto* manifest = browser_information(*views, editor.server_metadata().requests[0]);
    ASSERT_NE(manifest, nullptr);
    ASSERT_TRUE(begin_browser_authoring(*authoring, editor.server_metadata().world, manifest->generation, now(), error)) << error;
    std::filesystem::path image;
    bool poll_reader = true;
    const auto await = [&](auto done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            editor.poll_server_workspace();
            if (poll_reader) {
                for (const auto& update : reader.poll_server_workspace().area_maps) {
                    if (update.resref == "thumbnail") { image = update.map_path; }
                }
            }
            if (session.phase == BrowserPhase::failed || reader.server_session().phase == BrowserPhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        return done();
    };
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; })) << authoring->diagnostic;
    const auto resource = std::ranges::find(session.catalog, "areas/thumbnail.caf.json", &CatalogResource::path);
    ASSERT_NE(resource, session.catalog.end());
    const auto resource_id = resource->id;
    uint64_t request = 0;
    ASSERT_TRUE(open_browser_area(session, *views, resource_id, true, now(), request, error, true, true)) << error;
    const auto row = [&]() -> BrowserView* {
        const auto found = std::ranges::find(views->rows, request, &BrowserView::request);
        return found == views->rows.end() ? nullptr : &*found;
    };
    ASSERT_TRUE(await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::ready; })) << views->diagnostic;
    const auto* ready_row = row();
    ASSERT_NE(ready_row, nullptr);
    const auto snapshot = std::get<AreaViewSnapshot>(ready_row->snapshot);
    ASSERT_TRUE(install_browser_views(*views, {&request, 1}, now(), error)) << error;
    ASSERT_TRUE(await([&] { const auto* current = row(); return current && current->phase == BrowserViewPhase::live; }));
    const std::array visible{LoadedAreaEntry{"Thumbnail", "thumbnail", "areas/thumbnail.caf.json", {}}};
    reader.request_area_maps(visible);
    ASSERT_TRUE(await([&] { return !image.empty(); }));
    ASSERT_TRUE(std::filesystem::is_regular_file(image));
    const auto prior_image = image;
    const auto prior_revision = session.content_revision;
    const auto field = std::ranges::find(snapshot.tile_fields, "height", &TileFieldDescription::field);
    ASSERT_NE(field, snapshot.tile_fields.end());
    WorkspaceCaptureQuery query;
    query.tile_grids = {{snapshot.view.area, snapshot.view.width, snapshot.view.height, Resref{snapshot.view.tileset}}};
    query.tiles = {{snapshot.view.area, 0, static_cast<uint32_t>(field - snapshot.tile_fields.begin() + 1)}};
    ASSERT_TRUE(request_browser_capture(*authoring, query, now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->captured.has_value(); }));
    ASSERT_EQ(authoring->captured->status, WorkspaceCaptureStatus::ready);
    WorkspaceIntent intent;
    intent.assignments = authoring->captured->assignments;
    ASSERT_EQ(intent.assignments.tiles.fields.size(), 1u);
    ++intent.assignments.tiles.fields[0].desired;
    const auto expected_height = intent.assignments.tiles.fields[0].desired;
    poll_reader = false; // Leave the reader's revision acknowledgment outstanding.
    ASSERT_TRUE(submit_browser_intent(*authoring, intent, now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->outcome.has_value() && session.content_revision > prior_revision; })) << authoring->diagnostic;
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->outcome->outcome.diagnostic;
    EXPECT_EQ(image, prior_image);
    EXPECT_EQ(reader.server_session().content_revision, prior_revision);
    poll_reader = true;
    // Visibility demand is refreshed each frame by the shell after invalidation.
    ASSERT_TRUE(await([&] { reader.request_area_maps(visible); return image != prior_image; }));
    ASSERT_TRUE(std::filesystem::is_regular_file(image));
    EXPECT_TRUE(std::filesystem::is_regular_file(prior_image));
    const auto& browsing = reader.server_session();
    const auto summary = std::ranges::find(browsing.catalog, "areas/thumbnail.caf.json.tiles", &CatalogResource::path);
    ASSERT_NE(summary, browsing.catalog.end());
    std::ifstream summary_file{browsing.directory / "minimaps" / (std::to_string(summary->id) + ".json")};
    const auto received = nlohmann::json::parse(summary_file);
    EXPECT_EQ(received.at("tiles")[0].at("height"), expected_height);
    EXPECT_EQ(received.size(), 4u);
    EXPECT_FALSE(browsing.complete[resource_id - 1]);
    EXPECT_EQ(reader.server_authoring()->phase, BrowserAuthoringPhase::disabled);
    for (const auto& view : reader.server_views()->rows) {
        if (view.phase != BrowserViewPhase::empty) { EXPECT_NE(view.accepted.key.kind, ViewKind::area); }
    }
    std::ifstream unchanged{authored};
    EXPECT_EQ(nlohmann::json::parse(unchanged), original);
}

TEST_F(ClientLocalServer, FailedMinimapsFinishWithUnavailableResults)
{
    const auto project = root / "native";
    const auto imported = import_module_project(archive, project);
    ASSERT_TRUE(imported.ok) << imported.message;
    WorkspaceState workspace;
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"Module", project.string()}, ROLLNW_TEST_CLIENT_EXECUTABLE, {}).status,
        CommandStatus::pending);
    ASSERT_TRUE(connect(backend));
    // Prevent the compositor from creating its output directory.
    const auto output = backend.server_session().directory / "minimaps" / std::to_string(backend.server_session().content_revision);
    std::filesystem::create_directories(output);
    std::ofstream{output / ".rollnw"} << "occupied";
    const std::array areas{LoadedAreaEntry{"Start", "start", "areas/start.caf.json", {}}};
    backend.request_area_maps(areas);
    std::vector<AreaMapUpdate> completed;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    while (completed.empty() && std::chrono::steady_clock::now() < deadline) {
        auto updates = backend.poll_server_workspace();
        EXPECT_FALSE(updates.workspace_changed);
        completed = std::move(updates.area_maps);
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    ASSERT_EQ(completed.size(), 1u);
    EXPECT_EQ(completed[0].resref, "start");
    EXPECT_TRUE(completed[0].map_path.empty());
    ASSERT_FALSE(shell.output_lines.empty());
    EXPECT_NE(shell.output_lines.back().second.find("failed to create area map directory"), std::string::npos);
    backend.request_area_maps(areas);
    EXPECT_TRUE(backend.poll_server_workspace().area_maps.empty());
}
} // namespace
} // namespace nw::toolset
