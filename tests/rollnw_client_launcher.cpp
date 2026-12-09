#include "launcher_state.hpp"

#include <gtest/gtest.h>

#ifdef ROLLNW_TEST_HAS_RMLUI
#include "launcher_view.hpp"
#include <RmlUi/Core.h>
#endif

#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace nw::toolset {
namespace {

namespace fs = std::filesystem;

struct ScopedTempDir {
    fs::path path;
    explicit ScopedTempDir(std::string_view name)
        : path(fs::temp_directory_path() / ("rollnw_launcher_test_" + std::string{name}))
    {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }
    ~ScopedTempDir()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

TEST(ClientLauncherTest, ResolveLauncherTargetsHandlesEndpointsModulesProjectsAndRejections)
{
    ScopedTempDir tmp{"targets"};
    const fs::path mod_path = tmp.path / "demo_module.mod";
    {
        std::ofstream out(mod_path, std::ios::binary);
        out << "MOD ";
    }
    const fs::path txt_path = tmp.path / "notes.txt";
    {
        std::ofstream out(txt_path);
        out << "not a module";
    }
    const fs::path project_dir = tmp.path / "my_project";
    ASSERT_TRUE(initialize_project(project_dir, "My Campaign").ok);
    const fs::path plain_dir = tmp.path / "not_a_project";
    fs::create_directories(plain_dir);
    const fs::path missing_path = tmp.path / "does_not_exist.mod";

    const std::string mod_str = mod_path.string();
    const std::string txt_str = txt_path.string();
    const std::string proj_str = project_dir.string();
    const std::string plain_str = plain_dir.string();
    const std::string missing_str = missing_path.string();

    const std::array<std::string_view, 9> inputs{
        "  localhost:5121  ",
        "192.168.1.42:7777",
        "localhost:0",
        "",
        mod_str,
        proj_str,
        plain_str,
        txt_str,
        missing_str,
    };
    std::array<LauncherTargetResolution, 9> results{};
    ASSERT_TRUE(resolve_launcher_targets(inputs, results));

    EXPECT_EQ(results[0].kind, LauncherTargetKind::endpoint);
    EXPECT_EQ(results[0].normalized_target, "localhost:5121");
    EXPECT_TRUE(results[0].error.empty());

    EXPECT_EQ(results[1].kind, LauncherTargetKind::endpoint);
    EXPECT_EQ(results[1].normalized_target, "192.168.1.42:7777");

    EXPECT_EQ(results[2].kind, LauncherTargetKind::invalid);
    EXPECT_FALSE(results[2].error.empty());

    EXPECT_EQ(results[3].kind, LauncherTargetKind::invalid);
    EXPECT_FALSE(results[3].error.empty());

    EXPECT_EQ(results[4].kind, LauncherTargetKind::module_file);
    EXPECT_EQ(results[4].display_name, "demo_module");

    EXPECT_EQ(results[5].kind, LauncherTargetKind::project_dir);
    EXPECT_FALSE(results[5].display_name.empty());

    EXPECT_EQ(results[6].kind, LauncherTargetKind::invalid);
    EXPECT_NE(results[6].error.find("rollnw.json"), std::string::npos);

    EXPECT_EQ(results[7].kind, LauncherTargetKind::invalid);
    EXPECT_FALSE(results[7].error.empty());

    EXPECT_EQ(results[8].kind, LauncherTargetKind::invalid);
    EXPECT_NE(results[8].error.find("not found"), std::string::npos);

    // Mismatched batch spans reject cleanly and clear outputs.
    std::array<LauncherTargetResolution, 2> short_out{};
    short_out[0].kind = LauncherTargetKind::endpoint;
    EXPECT_FALSE(resolve_launcher_targets(inputs, short_out));
    EXPECT_EQ(short_out[0].kind, LauncherTargetKind::invalid);

    // Singular wrapper matches batch result.
    const auto single = resolve_launcher_target("127.0.0.1:5121");
    EXPECT_EQ(single.kind, LauncherTargetKind::endpoint);
    EXPECT_EQ(single.normalized_target, "127.0.0.1:5121");
}

TEST(ClientLauncherTest, DiscoverInstalledModulesFiltersAndSortsCaseInsensitively)
{
    ScopedTempDir tmp{"installed_modules"};
    const fs::path modules_dir = tmp.path / "modules";
    fs::create_directories(modules_dir);
    fs::create_directories(modules_dir / "nested_folder");
    {
        std::ofstream(modules_dir / "zebra.mod", std::ios::binary) << "MOD ";
        std::ofstream(modules_dir / "Alpha.MOD", std::ios::binary) << "MOD ";
        std::ofstream(modules_dir / "beta.mod", std::ios::binary) << "MOD ";
        std::ofstream(modules_dir / "readme.txt") << "ignored";
        std::ofstream(modules_dir / "nested_folder" / "hidden.mod", std::ios::binary) << "MOD ";
    }

    const auto modules = discover_installed_modules(modules_dir);
    ASSERT_EQ(modules.size(), 3u);
    EXPECT_EQ(modules[0].name, "Alpha");
    EXPECT_EQ(modules[1].name, "beta");
    EXPECT_EQ(modules[2].name, "zebra");
    EXPECT_EQ(fs::path{modules[0].path}.filename(), "Alpha.MOD");

    const auto missing = discover_installed_modules(tmp.path / "does_not_exist");
    EXPECT_TRUE(missing.empty());
}

TEST(ClientLauncherTest, LauncherStateTransitionsSeedTargetsAndBuildMarkup)
{
    LauncherState state;
    EXPECT_EQ(state.active_pane, LauncherPane::play);
    const uint64_t initial_rev = state.revision;

    set_launcher_installed_modules(state, {
                                              {.name = "Alpha <1>", .path = "/home/modules/alpha.mod"},
                                              {.name = "Beta", .path = "/home/modules/beta.mod"},
                                          });
    EXPECT_GT(state.revision, initial_rev);

    const std::vector<RecentProjectEntry> recents{
        {.name = "Broken", .path = "/missing/dir", .error = "Missing folder", .kind = RecentProjectKind::project},
        {.name = "Campaign <1>", .path = "/mods/campaign.mod", .error = "", .kind = RecentProjectKind::project},
        {.name = "Local Server", .path = "127.0.0.1:5121", .error = "", .kind = RecentProjectKind::server},
    };
    seed_launcher_default_targets(state, recents);
    EXPECT_EQ(state.play_target, "/mods/campaign.mod");
    EXPECT_EQ(state.build_target, "/mods/campaign.mod");
    EXPECT_EQ(state.direct_target, "/mods/campaign.mod");
    EXPECT_EQ(state.server_target, "127.0.0.1:5121");
    EXPECT_EQ(launcher_selected_module_label(state), "campaign");

    // Without recent local modules, seeding falls back to the first installed module.
    LauncherState installed_only;
    set_launcher_installed_modules(installed_only, state.installed_modules);
    seed_launcher_default_targets(installed_only, {});
    EXPECT_EQ(installed_only.play_target, "/home/modules/alpha.mod");
    EXPECT_EQ(installed_only.build_target, "/home/modules/alpha.mod");
    EXPECT_EQ(installed_only.direct_target, "/home/modules/alpha.mod");
    EXPECT_EQ(launcher_selected_module_label(installed_only), "Alpha <1>");
    EXPECT_TRUE(installed_only.server_target.empty());

    const std::string menu_markup = build_launcher_module_menu_markup(installed_only);
    EXPECT_NE(menu_markup.find("Alpha &lt;1&gt;"), std::string::npos);
    EXPECT_NE(menu_markup.find("launcher_select_option selected"), std::string::npos);
    EXPECT_NE(menu_markup.find("Beta"), std::string::npos);

    LauncherState empty_modules;
    EXPECT_NE(build_launcher_module_menu_markup(empty_modules).find("No .mod files"), std::string::npos);

    set_launcher_status(state, "Bad target", true);
    EXPECT_TRUE(state.status_is_error);
    set_launcher_module_dropdown_open(state, true);
    EXPECT_TRUE(state.module_dropdown_open);
    select_launcher_pane(state, LauncherPane::direct);
    EXPECT_EQ(state.active_pane, LauncherPane::direct);
    EXPECT_TRUE(state.status_message.empty());
    EXPECT_FALSE(state.status_is_error);
    EXPECT_FALSE(state.module_dropdown_open);

    set_launcher_target(state, "/home/modules/beta.mod");
    EXPECT_EQ(active_launcher_target(state), "/home/modules/beta.mod");
    EXPECT_EQ(state.play_target, "/mods/campaign.mod");
    set_launcher_server_target(state, "192.168.1.9:5121");
    EXPECT_EQ(state.server_target, "192.168.1.9:5121");

    const std::string play_local_markup = build_launcher_recent_markup(
        recents, LauncherPane::play, LauncherSessionSource::local);
    EXPECT_NE(play_local_markup.find("Campaign &lt;1&gt;"), std::string::npos);
    EXPECT_NE(play_local_markup.find("MODULE"), std::string::npos);
    EXPECT_EQ(play_local_markup.find("SERVER"), std::string::npos);
    EXPECT_NE(play_local_markup.find(">Play<"), std::string::npos);

    const std::string play_server_markup = build_launcher_recent_markup(
        recents, LauncherPane::play, LauncherSessionSource::server);
    EXPECT_EQ(play_server_markup.find("Campaign &lt;1&gt;"), std::string::npos);
    EXPECT_NE(play_server_markup.find("SERVER"), std::string::npos);
    EXPECT_NE(play_server_markup.find("data-key=\"2\""), std::string::npos);
    EXPECT_NE(play_server_markup.find(">Connect<"), std::string::npos);

    const std::string build_markup = build_launcher_recent_markup(
        recents, LauncherPane::build, LauncherSessionSource::local);
    EXPECT_NE(build_markup.find(">Build<"), std::string::npos);
    EXPECT_EQ(build_markup.find("SERVER"), std::string::npos);

    const std::string direct_local_markup = build_launcher_recent_markup(
        recents, LauncherPane::direct, LauncherSessionSource::local);
    EXPECT_NE(direct_local_markup.find(">Direct<"), std::string::npos);
    EXPECT_EQ(direct_local_markup.find("SERVER"), std::string::npos);

    const std::string empty_markup = build_launcher_recent_markup(
        {}, LauncherPane::play, LauncherSessionSource::local);
    EXPECT_NE(empty_markup.find("launcher_empty"), std::string::npos);
}

#ifdef ROLLNW_TEST_HAS_RMLUI

namespace {

class NullLauncherRenderInterface final : public Rml::RenderInterface {
public:
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>, Rml::Span<const int>) override
    {
        return 1;
    }
    void RenderGeometry(Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override { }
    void ReleaseGeometry(Rml::CompiledGeometryHandle) override { }
    Rml::TextureHandle LoadTexture(Rml::Vector2i&, const Rml::String&) override { return 0; }
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte>, Rml::Vector2i) override { return 0; }
    void ReleaseTexture(Rml::TextureHandle) override { }
    void EnableScissorRegion(bool) override { }
    void SetScissorRegion(Rml::Rectanglei) override { }
};

} // namespace

TEST(ClientLauncherTest, SyncLauncherDocumentAndCaptureClicksAcrossPlayBuildDirect)
{
    NullLauncherRenderInterface render_iface;
    Rml::SetRenderInterface(&render_iface);
    ASSERT_TRUE(Rml::Initialise());
    struct RmlCleanup {
        ~RmlCleanup()
        {
            Rml::Shutdown();
            Rml::SetRenderInterface(nullptr);
        }
    } cleanup;

    Rml::Context* context = Rml::CreateContext("launcher_test", Rml::Vector2i{1280, 720});
    ASSERT_NE(context, nullptr);

    const fs::path rml_path = fs::path{__FILE__}.parent_path().parent_path() / "tools/client/ui/launcher.rml";
    Rml::ElementDocument* doc = context->LoadDocument(rml_path.string());
    ASSERT_NE(doc, nullptr) << "Failed to load " << rml_path.string();

    LauncherView view{.document = doc};
    LauncherState state;
    state.installed_modules = {
        {.name = "Prelude", .path = "/home/modules/prelude.mod"},
        {.name = "Arena", .path = "/home/modules/arena.mod"},
    };
    state.play_target = "/home/modules/prelude.mod";
    state.build_target = "/home/modules/prelude.mod";
    state.direct_target = "/home/modules/arena.mod";
    state.server_target = "localhost:5121";
    const std::vector<RecentProjectEntry> recents{
        {.name = "Prelude", .path = "/home/modules/prelude.mod", .kind = RecentProjectKind::project},
        {.name = "Demo Server", .path = "localhost:5121", .kind = RecentProjectKind::server},
    };

    sync_launcher_document(view, state, recents, "rollnw-client 0.5.0-test", true);
    context->Update();
    EXPECT_TRUE(view.visible);
    EXPECT_TRUE(doc->IsVisible());

    auto* mode_grid = doc->GetElementById("launcher_mode_grid");
    auto* panel = doc->GetElementById("launcher_panel");
    auto* recent_section = doc->GetElementById("launcher_recent_section");
    auto* recent_list = doc->GetElementById("launcher_recent_list");
    auto* card_play = doc->GetElementById("launcher_card_play");
    auto* card_build = doc->GetElementById("launcher_card_build");
    auto* card_direct = doc->GetElementById("launcher_card_direct");
    auto* source_tabs = doc->GetElementById("launcher_source_tabs");
    auto* tab_local = doc->GetElementById("launcher_tab_local");
    auto* tab_server = doc->GetElementById("launcher_tab_server");
    auto* local_controls = doc->GetElementById("launcher_local_controls");
    auto* server_controls = doc->GetElementById("launcher_server_controls");
    auto* live_secondary = doc->GetElementById("launcher_live_secondary");
    auto* build_secondary = doc->GetElementById("launcher_build_secondary");
    auto* module_dropdown = doc->GetElementById("launcher_module_dropdown");
    auto* module_label = doc->GetElementById("launcher_module_label");
    auto* module_menu = doc->GetElementById("launcher_module_menu");
    ASSERT_NE(mode_grid, nullptr);
    ASSERT_NE(panel, nullptr);
    ASSERT_NE(recent_section, nullptr);
    ASSERT_NE(recent_list, nullptr);
    ASSERT_NE(card_play, nullptr);
    ASSERT_NE(card_build, nullptr);
    ASSERT_NE(card_direct, nullptr);
    ASSERT_NE(source_tabs, nullptr);
    ASSERT_NE(tab_local, nullptr);
    ASSERT_NE(tab_server, nullptr);
    ASSERT_NE(local_controls, nullptr);
    ASSERT_NE(server_controls, nullptr);
    ASSERT_NE(live_secondary, nullptr);
    ASSERT_NE(build_secondary, nullptr);
    ASSERT_NE(module_dropdown, nullptr);
    ASSERT_NE(module_label, nullptr);
    ASSERT_NE(module_menu, nullptr);

    // Record baseline vertical positions & panel height — switching modes/tabs or opening
    // the module dropdown must not shift the launcher up or down.
    const float base_grid_top = mode_grid->GetAbsoluteTop();
    const float base_panel_top = panel->GetAbsoluteTop();
    const float base_panel_height = panel->GetOffsetHeight();
    const float base_recent_top = recent_section->GetAbsoluteTop();
    EXPECT_GT(base_panel_height, 300.0f);
    EXPECT_GT(recent_list->GetOffsetHeight(), 100.0f);

    auto expect_steady_layout = [&]() {
        EXPECT_FLOAT_EQ(mode_grid->GetAbsoluteTop(), base_grid_top);
        EXPECT_FLOAT_EQ(panel->GetAbsoluteTop(), base_panel_top);
        EXPECT_FLOAT_EQ(panel->GetOffsetHeight(), base_panel_height);
        EXPECT_FLOAT_EQ(recent_section->GetAbsoluteTop(), base_recent_top);
        EXPECT_GT(recent_list->GetOffsetHeight(), 100.0f);
    };

    EXPECT_TRUE(card_play->IsClassSet("active"));
    EXPECT_TRUE(source_tabs->IsClassSet("visible"));
    EXPECT_TRUE(tab_local->IsClassSet("active"));
    EXPECT_FALSE(tab_server->IsClassSet("active"));
    EXPECT_TRUE(local_controls->IsClassSet("visible"));
    EXPECT_FALSE(server_controls->IsClassSet("visible"));
    EXPECT_TRUE(live_secondary->IsClassSet("visible"));
    EXPECT_FALSE(build_secondary->IsClassSet("visible"));
    EXPECT_EQ(doc->GetElementById("launcher_launch_button")->GetInnerRML(), "Play");
    EXPECT_EQ(module_label->GetInnerRML(), "Prelude");
    EXPECT_FALSE(module_dropdown->IsClassSet("open"));
    EXPECT_FALSE(module_menu->IsClassSet("visible"));

    // Clicking the module dropdown toggles it; opening floats without shifting layout.
    EXPECT_EQ(capture_launcher_click(module_dropdown, state, recents).kind,
        LauncherActionKind::toggle_module_dropdown);
    set_launcher_module_dropdown_open(state, true);
    sync_launcher_document(view, state, recents, "rollnw-client 0.5.0-test", true);
    context->Update();
    EXPECT_TRUE(module_dropdown->IsClassSet("open"));
    EXPECT_TRUE(module_menu->IsClassSet("visible"));
    expect_steady_layout();
    Rml::ElementList module_options;
    doc->GetElementsByClassName(module_options, "launcher_select_option");
    ASSERT_EQ(module_options.size(), 2u);
    const auto pick_arena = capture_launcher_click(module_options[1], state, recents);
    EXPECT_EQ(pick_arena.kind, LauncherActionKind::select_installed_module);
    EXPECT_EQ(pick_arena.index, 1u);
    EXPECT_EQ(pick_arena.target, "/home/modules/arena.mod");
    // Clicking outside closes the open module dropdown.
    EXPECT_EQ(capture_launcher_click(doc->GetElementById("launcher_panel_title"), state, recents).kind,
        LauncherActionKind::close_module_dropdown);
    set_launcher_module_dropdown_open(state, false);
    sync_launcher_document(view, state, recents, "rollnw-client 0.5.0-test", true);
    context->Update();
    expect_steady_layout();

    // Clicking mode cards, source tabs, buttons, and recent items maps to exact LauncherActions.
    const auto click_build = capture_launcher_click(card_build, state, recents);
    EXPECT_EQ(click_build.kind, LauncherActionKind::select_pane);
    EXPECT_EQ(click_build.pane, LauncherPane::build);

    const auto click_tab_server = capture_launcher_click(tab_server, state, recents);
    EXPECT_EQ(click_tab_server.kind, LauncherActionKind::select_source);
    EXPECT_EQ(click_tab_server.source, LauncherSessionSource::server);

    const auto click_launch_play = capture_launcher_click(
        doc->GetElementById("launcher_launch_button"), state, recents);
    EXPECT_EQ(click_launch_play.kind, LauncherActionKind::launch_play);
    EXPECT_EQ(click_launch_play.target, "/home/modules/prelude.mod");

    const auto click_browse_mod = capture_launcher_click(
        doc->GetElementById("launcher_browse_module"), state, recents);
    EXPECT_EQ(click_browse_mod.kind, LauncherActionKind::browse_module);

    const auto click_browse_proj = capture_launcher_click(
        doc->GetElementById("launcher_browse_project"), state, recents);
    EXPECT_EQ(click_browse_proj.kind, LauncherActionKind::browse_project);

    // Switch to Join Server tab -> server input & Connect CTA show, Recent filters to servers, layout stays steady.
    select_launcher_source(state, LauncherSessionSource::server);
    sync_launcher_document(view, state, recents, "rollnw-client 0.5.0-test", true);
    context->Update();
    expect_steady_layout();
    EXPECT_TRUE(tab_server->IsClassSet("active"));
    EXPECT_FALSE(local_controls->IsClassSet("visible"));
    EXPECT_TRUE(server_controls->IsClassSet("visible"));
    EXPECT_EQ(read_launcher_server_input(view), "localhost:5121");
    const auto click_connect = capture_launcher_click(
        doc->GetElementById("launcher_connect_button"), state, recents);
    EXPECT_EQ(click_connect.kind, LauncherActionKind::connect_server);
    EXPECT_EQ(click_connect.target, "localhost:5121");

    // Recent server item preserves its original index (1) in recents.
    Rml::ElementList server_recents;
    doc->GetElementsByClassName(server_recents, "launcher_recent_item");
    ASSERT_EQ(server_recents.size(), 1u);
    const auto open_server_recent = capture_launcher_click(server_recents[0], state, recents);
    EXPECT_EQ(open_server_recent.kind, LauncherActionKind::open_recent);
    EXPECT_EQ(open_server_recent.index, 1u);
    EXPECT_EQ(open_server_recent.target, "localhost:5121");

    // Switch to Direct pane -> stays steady across both Join Server and Local tabs.
    select_launcher_pane(state, LauncherPane::direct);
    sync_launcher_document(view, state, recents, "rollnw-client 0.5.0-test", true);
    context->Update();
    expect_steady_layout();
    EXPECT_TRUE(card_direct->IsClassSet("active"));
    EXPECT_FALSE(card_play->IsClassSet("active"));
    EXPECT_EQ(doc->GetElementById("launcher_connect_button")->GetInnerRML(), "Connect as DM");

    select_launcher_source(state, LauncherSessionSource::local);
    sync_launcher_document(view, state, recents, "rollnw-client 0.5.0-test", true);
    context->Update();
    expect_steady_layout();
    EXPECT_EQ(module_label->GetInnerRML(), "Arena");
    EXPECT_EQ(doc->GetElementById("launcher_launch_button")->GetInnerRML(), "Direct");
    const auto click_launch_direct = capture_launcher_click(
        doc->GetElementById("launcher_launch_button"), state, recents);
    EXPECT_EQ(click_launch_direct.kind, LauncherActionKind::launch_direct);
    EXPECT_EQ(click_launch_direct.target, "/home/modules/arena.mod");

    // Switch to Build pane -> module dropdown stays visible with Build CTA and Build secondary buttons.
    select_launcher_pane(state, LauncherPane::build);
    sync_launcher_document(view, state, recents, "rollnw-client 0.5.0-test", true);
    context->Update();
    expect_steady_layout();
    EXPECT_TRUE(card_build->IsClassSet("active"));
    EXPECT_FALSE(source_tabs->IsClassSet("visible"));
    EXPECT_TRUE(local_controls->IsClassSet("visible"));
    EXPECT_FALSE(server_controls->IsClassSet("visible"));
    EXPECT_FALSE(live_secondary->IsClassSet("visible"));
    EXPECT_TRUE(build_secondary->IsClassSet("visible"));
    EXPECT_EQ(module_label->GetInnerRML(), "Prelude");
    EXPECT_EQ(doc->GetElementById("launcher_launch_button")->GetInnerRML(), "Build");
    const auto click_launch_build = capture_launcher_click(
        doc->GetElementById("launcher_launch_button"), state, recents);
    EXPECT_EQ(click_launch_build.kind, LauncherActionKind::launch_build);
    EXPECT_EQ(click_launch_build.target, "/home/modules/prelude.mod");
    EXPECT_EQ(doc->GetElementById("launcher_enter_build"), nullptr);
    EXPECT_EQ(capture_launcher_click(doc->GetElementById("launcher_build_open_project"), state, recents).kind,
        LauncherActionKind::open_build_project);
    EXPECT_EQ(capture_launcher_click(doc->GetElementById("launcher_build_import_module"), state, recents).kind,
        LauncherActionKind::open_build_import);

    // Opening Import Module modal pre-fills source from build_target, blocks background clicks,
    // enables Import once destination is chosen, and keeps underlying layout steady.
    open_launcher_import_modal(state);
    sync_launcher_document(view, state, recents, "rollnw-client 0.5.0-test", true);
    context->Update();
    expect_steady_layout();
    auto* import_overlay = doc->GetElementById("launcher_import_overlay");
    auto* import_source_value = doc->GetElementById("launcher_import_source_value");
    auto* import_dest_value = doc->GetElementById("launcher_import_dest_value");
    auto* import_start = doc->GetElementById("launcher_import_start");
    ASSERT_NE(import_overlay, nullptr);
    ASSERT_NE(import_source_value, nullptr);
    ASSERT_NE(import_dest_value, nullptr);
    ASSERT_NE(import_start, nullptr);
    EXPECT_TRUE(import_overlay->IsClassSet("visible"));
    EXPECT_FLOAT_EQ(doc->GetElementById("launcher_import_close")->GetOffsetHeight(),
        import_start->GetOffsetHeight());
    EXPECT_EQ(import_source_value->GetInnerRML(), "/home/modules/prelude.mod");
    // Background cards are blocked while modal is open; Import is blocked until destination is set.
    EXPECT_EQ(capture_launcher_click(card_play, state, recents).kind, LauncherActionKind::none);
    EXPECT_EQ(capture_launcher_click(import_start, state, recents).kind, LauncherActionKind::none);
    EXPECT_EQ(capture_launcher_click(doc->GetElementById("launcher_import_browse_source"), state, recents).kind,
        LauncherActionKind::import_browse_source);
    EXPECT_EQ(capture_launcher_click(doc->GetElementById("launcher_import_browse_dest"), state, recents).kind,
        LauncherActionKind::import_browse_destination);

    set_launcher_import_destination(state, "/projects");
    sync_launcher_document(view, state, recents, "rollnw-client 0.5.0-test", true);
    context->Update();
    EXPECT_NE(import_dest_value->GetInnerRML().find("prelude"), std::string::npos);
    EXPECT_EQ(capture_launcher_click(import_start, state, recents).kind, LauncherActionKind::import_start);
    EXPECT_EQ(capture_launcher_click(doc->GetElementById("launcher_import_close"), state, recents).kind,
        LauncherActionKind::import_close);
    EXPECT_EQ(capture_launcher_click(import_overlay, state, recents).kind,
        LauncherActionKind::import_close);

    close_launcher_import_modal(state);
    sync_launcher_document(view, state, recents, "rollnw-client 0.5.0-test", true);
    context->Update();
    EXPECT_FALSE(import_overlay->IsClassSet("visible"));
    expect_steady_layout();

    // Recent project item and remove button clicks resolve cleanly with index 0.
    Rml::ElementList recent_items;
    doc->GetElementsByClassName(recent_items, "launcher_recent_item");
    ASSERT_EQ(recent_items.size(), 1u);
    const auto open_recent = capture_launcher_click(recent_items[0], state, recents);
    EXPECT_EQ(open_recent.kind, LauncherActionKind::open_recent);
    EXPECT_EQ(open_recent.index, 0u);
    EXPECT_EQ(open_recent.target, "/home/modules/prelude.mod");

    Rml::ElementList remove_btns;
    doc->GetElementsByClassName(remove_btns, "launcher_recent_remove");
    ASSERT_EQ(remove_btns.size(), 1u);
    const auto remove_recent = capture_launcher_click(remove_btns[0], state, recents);
    EXPECT_EQ(remove_recent.kind, LauncherActionKind::remove_recent);
    EXPECT_EQ(remove_recent.index, 0u);

    // Hiding deactivates the document cleanly.
    sync_launcher_document(view, state, recents, "rollnw-client 0.5.0-test", false);
    EXPECT_FALSE(view.visible);
    EXPECT_FALSE(doc->IsVisible());
}

#endif // ROLLNW_TEST_HAS_RMLUI

} // namespace
} // namespace nw::toolset
