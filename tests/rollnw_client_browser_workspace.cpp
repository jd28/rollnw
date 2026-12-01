#include "appearance_view.hpp"
#include "area_map.hpp"
#include "area_object_editor.hpp"
#include "area_tile_editor.hpp"
#include "blueprint_edits.hpp"
#include "browser_appearance.hpp"
#include "browser_area_loading.hpp"
#include "browser_classes.hpp"
#include "browser_home.hpp"
#include "browser_record_candidates.hpp"
#include "browser_view.hpp"
#include "browser_workbench.hpp"
#include "client_edit_trace.hpp"
#include "client_input.hpp"
#include "client_null_render.hpp"
#include "test_kernel_restore.hpp"
#include "client_preferences.hpp"
#include "creature_body_part_editor.hpp"
#include "creature_workbench_view.hpp"
#include "dialog_view.hpp"
#include "editor_input.hpp"
#include "inventory_workbench_view.hpp"
#include "loading_view.hpp"
#include "object_edits.hpp"
#include "object_list_presentation.hpp"
#include "object_workbench_view.hpp"
#include "rml_action_line_edit.hpp"
#include "script_commands.hpp"
#include "shell_view.hpp"
#include "smalls_rmlui.hpp"
#include "smalls_ui_v1.hpp"
#include "smalls_view.hpp"
#include "workbench_information.hpp"
#include "workbench_text.hpp"
#include "workspace_view.hpp"
#include <nw/server/network_gns.hpp>

#include <nw/kernel/Rules.hpp>
#include <nw/kernel/TilesetRegistry.hpp>
#include <nw/log.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/profiles/nwn1/toolset_visual.hpp>
#include <nw/resources/Erf.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/server/protocol_json.hpp>
#include <nw/server/view_protocol.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>

#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <thread>
#include <tuple>

using namespace nw::toolset;

namespace {

using nw::test::NullRenderInterface;

class KernelServiceScope {
public:
    KernelServiceScope() { nw::kernel::services().start(); }
    ~KernelServiceScope()
    {
        nw::kernel::services().shutdown();
        nw::kernel::services().start();
    }
};

} // namespace

class ClientBrowserWorkspace : public ::testing::Test {
protected:
    void SetUp() override
    {
        Rml::SetRenderInterface(&renderer);
        initialized = Rml::Initialise();
        ASSERT_TRUE(initialized);
        std::ifstream input{source / "tools/client/assets/fonts/inter/Inter-Medium.ttf", std::ios::binary};
        font = {std::istreambuf_iterator<char>{input}, {}};
        ASSERT_FALSE(font.empty());
        ASSERT_TRUE(Rml::LoadFontFace({font.data(), font.size()}, "RollnwSans", Rml::Style::FontStyle::Normal,
            static_cast<Rml::Style::FontWeight>(500)));
        ASSERT_TRUE(Rml::LoadFontFace({font.data(), font.size()}, "RollnwMono", Rml::Style::FontStyle::Normal,
            Rml::Style::FontWeight::Normal));
        context = Rml::CreateContext("browser-workspace", {1200, 700});
        ASSERT_NE(context, nullptr);
        document = context->LoadDocument((source / "tools/client/ui/panel.rml").string());
        ASSERT_NE(document, nullptr);
        document->GetElementById("panel")->SetProperty("display", "flex");
        document->GetElementById("panel")->SetProperty("width", "320px");
        document->Show();
        context->Update();
    }

    void TearDown() override
    {
        if (context) { Rml::RemoveContext("browser-workspace"); }
        if (initialized) { Rml::Shutdown(); }
        Rml::SetRenderInterface(nullptr);
    }

    bool wait_for_workspace(ToolsetBackend& backend)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (backend.take_recent_workspace()) { return true; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        return false;
    }

    std::filesystem::path source{ROLLNW_TEST_SOURCE_DIR};
    NullRenderInterface renderer;
    std::vector<Rml::byte> font;
    bool initialized = false;
    Rml::Context* context = nullptr;
    Rml::ElementDocument* document = nullptr;
};

TEST_F(ClientBrowserWorkspace, DisplayScaleKeepsShellGeometryAndTreeScrollAligned)
{
    ShellController shell;
    shell.set_showing_project_tree(true);
    BrowserViewState browser;
    // Deliberately long fixture exercises virtualization beyond the first page.
    for (int i = 0; i < 100; ++i) {
        browser.project_rows.push_back({ProjectTreeNode{.id = std::to_string(i), .label = "Tree row " + std::to_string(i)}});
    }
    for (const float scale : {1.0f, 1.5f, 1.844f, 2.0f, 1.0f}) {
        SCOPED_TRACE(scale);
        context->SetDensityIndependentPixelRatio(scale);
        context->SetDimensions({static_cast<int>(1200 * scale), static_cast<int>(700 * scale)});
        apply_left_dock_width(document, shell, nullptr, 320, {});
        context->Update();
        EXPECT_NEAR(document->GetElementById("panel")->GetOffsetWidth(), 320 * scale, 1.0f);
        EXPECT_NEAR(document->GetComputedValues().font_size(), 15 * scale, 1.0f);
        auto* list = document->GetElementById("recent_list");
        ASSERT_NE(list, nullptr);
        ASSERT_TRUE(render_project_tree_window(document, browser, true));
        context->Update();
        list->SetScrollTop(26 * 40 * scale);
        context->Update();
        (void)render_project_tree_window(document, browser, false);
        context->Update();
        EXPECT_LE(browser.rendered_project_row_start, 40u);
        EXPECT_GT(browser.rendered_project_row_end, 41u);
        Rml::ElementList rows;
        list->GetElementsByClassName(rows, "tree_item");
        const auto found = std::ranges::find_if(rows, [](auto* row) {
            return row->template GetAttribute<int>("data-key", -1) == 41;
        });
        ASSERT_NE(found, rows.end());
        auto* row = *found;
        EXPECT_NEAR(row->GetOffsetHeight(), 26 * scale, 1.0f);
        EXPECT_NEAR(row->GetAbsoluteTop() - list->GetAbsoluteOffset(Rml::BoxArea::Content).y, 26 * scale, 2.0f);
        const Rml::Vector2f point{row->GetAbsoluteLeft() + 20 * scale, row->GetAbsoluteTop() + 10 * scale};
        EXPECT_EQ(recent_item_at_point(document, point), row);
    }
}

TEST_F(ClientBrowserWorkspace, DisplayScaleKeepsAreaCardsAndManagedListsVirtualized)
{
    BrowserViewState browser;
    ToolsetBackend backend;
    refresh_home_area_catalog(browser, backend, true);
    VirtualListHost host;
    ASSERT_TRUE(host.create("scaled-rows", {.row_height = 34}));
    std::vector<UiListItem> items;
    for (int i = 0; i < 100; ++i) {
        browser.home_areas.push_back({.name = "Area " + std::to_string(i), .resref = "area" + std::to_string(i)});
        items.push_back({.key = std::to_string(i), .cells = {"Row " + std::to_string(i)}});
    }
    ASSERT_TRUE(host.set_items("scaled-rows", std::move(items)));
    document->SetInnerRML("<div id='home_area_list' class='home_area_list' style='width:520dp;height:380dp;'></div>"
                          "<div id='scaled_rows' class='managed_list_rows data_collection_rows' data-list-id='scaled-rows' style='width:520dp;height:340dp;overflow:auto;'></div>");
    ManagedListRenderState managed;
    for (const float scale : {1.0f, 1.5f, 1.844f, 2.0f, 1.0f}) {
        SCOPED_TRACE(scale);
        context->SetDensityIndependentPixelRatio(scale);
        context->SetDimensions({static_cast<int>(1200 * scale), static_cast<int>(900 * scale)});
        context->Update();
        ASSERT_TRUE(sync_home_area_window(document, browser, true, true));
        ASSERT_TRUE(sync_managed_lists(document, host, managed, true));
        context->Update();
        auto* areas = document->GetElementById("home_area_list");
        auto* rows = document->GetElementById("scaled_rows");
        areas->SetScrollTop(190 * 20 * scale);
        rows->SetScrollTop(34 * 40 * scale);
        context->Update();
        (void)sync_home_area_window(document, browser, true, false);
        (void)sync_managed_lists(document, host, managed, false);
        context->Update();
        EXPECT_EQ(browser.rendered_home_area_columns, 2);
        EXPECT_LE(browser.rendered_home_area_range.start, 20);
        EXPECT_GT(browser.rendered_home_area_range.end, 20);
        Rml::ElementList cards;
        areas->GetElementsByClassName(cards, "home_area_card");
        ASSERT_FALSE(cards.empty());
        EXPECT_NEAR(cards.front()->GetOffsetHeight(), 182 * scale, 1.0f);
        const auto& range = managed.lists.at("scaled-rows").range;
        EXPECT_LE(range.start, 40);
        EXPECT_GT(range.end, 41);
        Rml::ElementList managed_rows;
        rows->GetElementsByClassName(managed_rows, "managed_list_row");
        const auto found = std::ranges::find_if(managed_rows, [](auto* row) {
            return row->template GetAttribute<int>("data-index", -1) == 41;
        });
        ASSERT_NE(found, managed_rows.end());
        EXPECT_NEAR((*found)->GetOffsetHeight(), 34 * scale, 1.0f);
        EXPECT_NEAR((*found)->GetAbsoluteTop() - rows->GetAbsoluteTop(), 34 * scale, 2.0f);
    }
}

TEST_F(ClientBrowserWorkspace, ReplacedAreaMapTextureReloadsFromSameSource)
{
    const auto map_path = std::filesystem::absolute(
        "tmp/client_browser_workspace/reloaded_area_map.png");
    const auto source_name = rml_file_source(map_path);
    auto* content = document->GetElementById("workspace_content");
    ASSERT_NE(content, nullptr);
    content->SetInnerRML("<img src=\"" + source_name + "\"/>");
    context->Update();
    context->Render();

    ASSERT_FALSE(renderer.loaded_textures.empty());
    EXPECT_EQ(renderer.loaded_textures.back(), source_name);
    const size_t load_count = renderer.loaded_textures.size();
    const size_t release_count = renderer.released_textures.size();
    const std::array paths{map_path};
    release_area_map_textures(paths);
    ASSERT_EQ(renderer.released_textures.size(), release_count + 1);

    context->Render();
    ASSERT_EQ(renderer.loaded_textures.size(), load_count + 1);
    EXPECT_EQ(renderer.loaded_textures.back(), source_name);
}

TEST_F(ClientBrowserWorkspace, CompletedMapsPreserveCardsSearchFocusAndScroll)
{
    BrowserViewState browser;
    ToolsetBackend backend;
    refresh_home_area_catalog(browser, backend, true);
    for (int i = 0; i < 100; ++i) {
        browser.home_areas.push_back({.name = "Area " + std::to_string(i), .resref = "area" + std::to_string(i), .map_pending = true});
    }
    document->SetInnerRML("<input id='home_area_search' type='text' value='Keep this filter'/>"
                          "<div id='home_area_list' class='home_area_list' style='width:520dp;height:380dp;flex:none;'></div>");
    context->Update();
    ASSERT_TRUE(sync_home_area_window(document, browser, true, true));
    context->Update();
    auto* list = document->GetElementById("home_area_list");
    list->SetScrollTop(190 * 20);
    context->Update();
    ASSERT_TRUE(sync_home_area_window(document, browser, true, false));
    context->Update();
    const auto scroll = list->GetScrollTop();
    const auto range = browser.rendered_home_area_range;
    auto* search = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("home_area_search"));
    ASSERT_NE(search, nullptr);
    search->Focus();
    Rml::ElementList cards;
    list->GetElementsByClassName(cards, "home_area_card");
    auto card_for = [&](int index) -> Rml::Element* {
        const auto found = std::ranges::find_if(cards, [&](auto* card) { return client_row_key(card) == index; });
        return found == cards.end() ? nullptr : *found;
    };
    auto* changed_card = card_for(42);
    const auto visible = visible_home_areas(document, browser);
    ASSERT_EQ(visible.size(), 4u);
    EXPECT_EQ(visible.front().resref, "area40");
    EXPECT_EQ(visible.back().resref, "area43");
    EXPECT_TRUE(visible_home_areas(nullptr, browser).empty());
    auto* unchanged_card = card_for(43);
    auto* overscan_card = card_for(44);
    ASSERT_NE(changed_card, nullptr);
    ASSERT_NE(unchanged_card, nullptr);
    ASSERT_NE(overscan_card, nullptr);
    changed_card->SetAttribute("data-test-identity", "retained");
    auto* unchanged_map = unchanged_card->QuerySelector(".home_area_map_loading");
    auto* overscan_map = overscan_card->QuerySelector(".home_area_map_loading");
    ASSERT_NE(unchanged_map, nullptr);
    ASSERT_NE(overscan_map, nullptr);
    const auto root = std::filesystem::absolute("tmp/client_browser_workspace/streamed_maps");
    const std::array maps{AreaMapUpdate{"area42", root / "area42.png"}, AreaMapUpdate{"area44", root / "area44.png"},
        AreaMapUpdate{"area90", root / "area90.png"}, AreaMapUpdate{"unknown", root / "unknown.png"}, AreaMapUpdate{}};
    update_home_area_maps(document, browser, maps);
    context->Update();
    context->Render();
    EXPECT_EQ(document->GetElementById("home_area_list"), list);
    EXPECT_EQ(document->GetElementById("home_area_search"), search);
    EXPECT_EQ(context->GetFocusElement(), search);
    EXPECT_EQ(search->GetValue(), "Keep this filter");
    EXPECT_EQ(changed_card->GetAttribute<Rml::String>("data-test-identity", ""), "retained");
    EXPECT_EQ(unchanged_card->QuerySelector(".home_area_map_loading"), unchanged_map);
    EXPECT_EQ(overscan_card->QuerySelector(".home_area_map_loading"), overscan_map);
    EXPECT_EQ(overscan_card->QuerySelector("img"), nullptr);
    EXPECT_FLOAT_EQ(list->GetScrollTop(), scroll);
    EXPECT_EQ(browser.rendered_home_area_range.start, range.start);
    EXPECT_EQ(browser.rendered_home_area_range.end, range.end);
    EXPECT_EQ(browser.home_areas[42].map_path, maps[0].map_path);
    EXPECT_EQ(browser.home_areas[44].map_path, maps[1].map_path);
    EXPECT_EQ(browser.home_areas[90].map_path, maps[2].map_path);
    EXPECT_FALSE(browser.home_areas[42].map_pending);
    ASSERT_EQ(renderer.loaded_textures.size(), 1u);
    EXPECT_EQ(renderer.loaded_textures.back(), rml_file_source(maps[0].map_path));
    auto* image = changed_card->QuerySelector("img");
    ASSERT_NE(image, nullptr);
    update_home_area_maps(document, browser, maps);
    EXPECT_EQ(changed_card->QuerySelector("img"), image);
    for (int frame = 0; frame < 60; ++frame) {
        EXPECT_FALSE(sync_home_area_window(document, browser, true, false));
        context->Update();
    }
    // A few pixels reveal the overscan row without replacing the virtual window.
    list->SetScrollTop(scroll + 10);
    context->Update();
    EXPECT_TRUE(sync_home_area_window(document, browser, true, false));
    EXPECT_EQ(browser.rendered_home_area_range.start, range.start);
    EXPECT_EQ(browser.rendered_home_area_range.end, range.end);
    EXPECT_NE(overscan_card->QuerySelector("img"), nullptr);
    context->Update();
    context->Render();
    ASSERT_EQ(renderer.loaded_textures.size(), 2u);
    EXPECT_EQ(renderer.loaded_textures.back(), rml_file_source(maps[1].map_path));
    const std::array failed_maps{AreaMapUpdate{"area43", {}}};
    update_home_area_maps(document, browser, failed_maps);
    EXPECT_FALSE(browser.home_areas[43].map_pending);
    EXPECT_NE(unchanged_card->QuerySelector(".home_area_map_missing"), nullptr);
    list->SetScrollTop(190 * 45);
    context->Update();
    ASSERT_TRUE(sync_home_area_window(document, browser, true, false));
    context->Update();
    context->Render();
    ASSERT_EQ(renderer.loaded_textures.size(), 3u);
    EXPECT_EQ(renderer.loaded_textures.back(), rml_file_source(maps[2].map_path));

    // A hidden Home still retains acquired paths for its next display.
    document->SetInnerRML("<div>Another resource view</div>");
    const auto hidden_markup = document->GetInnerRML();
    const std::array hidden_maps{AreaMapUpdate{"area99", root / "area99.png"}};
    update_home_area_maps(document, browser, hidden_maps);
    EXPECT_EQ(browser.home_areas[99].map_path, hidden_maps[0].map_path);
    EXPECT_EQ(document->GetInnerRML(), hidden_markup);
}

TEST_F(ClientBrowserWorkspace, HomeAreaClicksRequirePressOnTheSameCard)
{
    KernelServiceScope services;
    BrowserViewState browser;
    ToolsetBackend backend;
    refresh_home_area_catalog(browser, backend, true);
    for (int i = 0; i < 100; ++i) {
        browser.home_areas.push_back({.name = "Area " + std::to_string(i), .resref = "area" + std::to_string(i), .map_pending = true});
    }
    document->SetInnerRML("<div id='home_area_list' class='home_area_list' style='width:520dp;height:380dp;flex:none;'></div>");
    context->Update();
    ASSERT_TRUE(sync_home_area_window(document, browser, true, true));
    context->Update();
    auto* list = document->GetElementById("home_area_list");
    const auto move = [&](Rml::Vector2f point) {
        context->ProcessMouseMove(static_cast<int>(point.x), static_cast<int>(point.y), 0);
    };
    const auto release_on = [&](Rml::Vector2f point) {
        move(point);
        auto click = capture_home_workspace_click(context->GetElementAtPoint(point), browser, backend);
        context->ProcessMouseButtonUp(0, 0);
        return click;
    };
    const Rml::Vector2f first_point{list->GetAbsoluteLeft() + 40, list->GetAbsoluteTop() + 40};
    const Rml::Vector2f second_point{first_point.x + 260, first_point.y};
    auto click = release_on(first_point);
    ASSERT_TRUE(click);
    EXPECT_EQ(consume_home_workspace_click(*click, browser, backend), HomeWorkspaceClickKind::none);

    // Hold the real SDK scrollbar thumb, then release over a visible map.
    const Rml::Vector2f scrollbar_point{list->GetAbsoluteLeft() + list->GetOffsetWidth() - 5,
        list->GetAbsoluteTop() + 3};
    move(scrollbar_point);
    auto* thumb = context->GetElementAtPoint(scrollbar_point);
    ASSERT_NE(thumb, nullptr);
    ASSERT_EQ(thumb->GetTagName(), "sliderbar");
    context->ProcessMouseButtonDown(0, 0);
    ASSERT_TRUE(thumb->IsPseudoClassSet("active"));
    click = release_on({first_point.x, scrollbar_point.y});
    ASSERT_TRUE(click);
    EXPECT_EQ(consume_home_workspace_click(*click, browser, backend), HomeWorkspaceClickKind::none);
    EXPECT_FALSE(thumb->IsPseudoClassSet("active"));

    move(first_point);
    context->ProcessMouseButtonDown(0, 0);
    click = release_on(second_point);
    ASSERT_TRUE(click);
    EXPECT_EQ(consume_home_workspace_click(*click, browser, backend), HomeWorkspaceClickKind::none);

    // Publishing a thumbnail replaces only the map's children, preserving the press.
    move(first_point);
    context->ProcessMouseButtonDown(0, 0);
    const std::array maps{AreaMapUpdate{"area0", std::filesystem::absolute("tmp/pressed_area.png")}};
    update_home_area_maps(document, browser, maps);
    context->Update();
    click = release_on(first_point);
    ASSERT_TRUE(click);
    EXPECT_EQ(click->area_resref, "area0");
    EXPECT_EQ(consume_home_workspace_click(*click, browser, backend), HomeWorkspaceClickKind::select_area);
    EXPECT_EQ(consume_home_workspace_click(*click, browser, backend), HomeWorkspaceClickKind::none);
    click = release_on(first_point);
    ASSERT_TRUE(click);
    EXPECT_EQ(consume_home_workspace_click(*click, browser, backend), HomeWorkspaceClickKind::none);

    // Rebuilding the virtual window during a press cannot activate its new card.
    move(first_point);
    context->ProcessMouseButtonDown(0, 0);
    list->SetScrollTop(190 * 20);
    context->Update();
    ASSERT_TRUE(sync_home_area_window(document, browser, true, false));
    context->Update();
    click = release_on(first_point);
    ASSERT_TRUE(click);
    EXPECT_EQ(consume_home_workspace_click(*click, browser, backend), HomeWorkspaceClickKind::none);
    move(first_point);
    context->ProcessMouseButtonDown(0, 0);
    click = release_on(first_point);
    ASSERT_TRUE(click);
    EXPECT_EQ(click->area_resref, "area40");
    EXPECT_EQ(consume_home_workspace_click(*click, browser, backend), HomeWorkspaceClickKind::select_area);
}

TEST_F(ClientBrowserWorkspace, ServerDeletionCommandsUseBoundHandlerWithoutNativeFallback)
{
    KernelServiceScope services;
    const auto root = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(root);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", root);
    ASSERT_TRUE(imported.ok) << imported.message;
    RmlSmallsBridge bridge;
    WorkspaceState workspace;
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(&bridge, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"demo", nw::path_to_string(std::filesystem::absolute(root))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_TRUE(backend.server_workspace());
    ASSERT_TRUE(backend.read_only());
    EXPECT_EQ(backend.execute_command("area.object.delete", {}, {}).status, CommandStatus::rejected);
    size_t calls = 0;
    backend.bind_server_member_edits([&](const CommandInvocation& invocation, CommandContext&) {
        ++calls;
        EXPECT_TRUE(invocation.command_id == "area.object.delete" || invocation.command_id == "area.object.duplicate");
        return CommandResult{.status = CommandStatus::pending, .message = "Captured by server membership route"};
    });
    for (const auto* command : {"area.object.delete", "delete", "area.object.duplicate", "duplicate"}) {
        const auto result = backend.execute_command(command, {}, {});
        EXPECT_EQ(result.status, CommandStatus::pending) << result.message;
        EXPECT_EQ(result.message, "Captured by server membership route");
    }
    EXPECT_EQ(calls, 4u);
    backend.bind_server_member_edits({});
    EXPECT_EQ(backend.execute_command("delete", {}, {}).status, CommandStatus::rejected);
    EXPECT_EQ(backend.execute_command("duplicate", {}, {}).status, CommandStatus::rejected);
}

TEST_F(ClientBrowserWorkspace, RealProjectFiltersAndHomeWindowsKeepTheirExistingContracts)
{
    KernelServiceScope services;
    const auto root = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(root);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", root);
    ASSERT_TRUE(imported.ok) << imported.message;
    const auto initially_missing_map = project_area_map_path(root, "start");
    ASSERT_TRUE(std::filesystem::remove(initially_missing_map));
    RmlSmallsBridge bridge;
    WorkspaceState workspace;
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(&bridge, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
    const auto opened = backend.open_recent_workspace({"demo", std::filesystem::absolute(root).string()}, ROLLNW_TEST_CLIENT_EXECUTABLE, {});
    ASSERT_EQ(opened.status, CommandStatus::pending) << opened.message;
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_EQ(backend.server_metadata().phase, BrowserMetadataPhase::ready);
    EXPECT_FALSE(backend.workspace_loading());
    EXPECT_NE(backend.server_metadata().requests[0], 0);
    EXPECT_NE(backend.server_metadata().requests[1], 0);
    EXPECT_NE(backend.server_metadata().generations[0], 0);
    EXPECT_NE(backend.server_metadata().generations[1], 0);
    // The actual Module Properties command must select server Home without
    // publishing the resource-bootstrap Module into the script host.
    bridge.publish_active_object(backend.module_object());
    ASSERT_TRUE(backend.execute_command("toolset.module_properties", {}, {}).ok());
    EXPECT_EQ(bridge.active_object(), nw::ObjectHandle{});
    EXPECT_TRUE(shell.docks.module_properties_visible);
    ObjectWorkbenchViewState module_widget;
    BrowserHome module_home;
    std::vector<WorkbenchTitleBinding> titles;
    std::vector<WorkbenchTextBinding> text_bindings;
    std::string module_error;
    ASSERT_TRUE(load_workbench_title_bindings(nw::kernel::runtime(), "toolset.ui", titles, module_error)) << module_error;
    ASSERT_TRUE(load_workbench_text_bindings(nw::kernel::runtime(), "toolset.ui", text_bindings, module_error)) << module_error;
    const auto advance_home = [&] {
        backend.poll_server_workspace();
        auto* views = backend.server_views();
        if (!views) { return false; }
        advance_browser_home(backend.server_session(), *views, backend.server_metadata(), module_widget, workspace,
            titles, text_bindings, nw::server::detail::network_time_ms(), module_home);
        return module_home.phase != BrowserHomePhase::failed && module_home.phase != BrowserHomePhase::reset_required;
    };
    const auto wait_home = [&](bool text) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        do {
            if (!advance_home()) { return false; }
            if (module_home.details.phase == BrowserDetailsPhase::installed
                && (!text || module_home.details.text.phase == BrowserDetailsPhase::installed)) { return true; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    };
    ASSERT_TRUE(wait_home(false)) << module_home.diagnostic;
    ASSERT_TRUE(module_widget.object_details.external);
    EXPECT_EQ(module_widget.object_details.object.type, nw::ObjectType::module);
    std::string module_markup;
    append_workspace_object_workbench_markup(module_markup, workspace, backend, module_widget, AreaWorkspaceSurface::properties, nw::ObjectHandle{});
    document->GetElementById("workspace_content")->SetInnerRML(module_markup);
    hydrate_object_workbench(document, module_widget, workspace);
    context->Update();
    ASSERT_TRUE(sync_object_details_window(document, module_widget, workspace, true));
    context->Update();
    auto* text_button = document->QuerySelector(".object_workbench_surface_button[data-surface='locstring']");
    ASSERT_NE(text_button, nullptr);
    auto selected = capture_object_workbench_click(text_button, {}, module_widget, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(selected);
    apply_object_workbench_click(*selected, document, module_widget, workspace, backend, shell, {});
    ASSERT_EQ(module_widget.object_workbench_surface, ObjectWorkbenchSurface::locstring);
    module_markup.clear();
    append_workspace_object_workbench_markup(module_markup, workspace, backend, module_widget, AreaWorkspaceSurface::properties, nw::ObjectHandle{});
    document->GetElementById("workspace_content")->SetInnerRML(module_markup);
    hydrate_object_workbench(document, module_widget, workspace);
    context->Update();
    ASSERT_TRUE(wait_home(true)) << module_home.diagnostic << module_widget.locstring_diagnostic;
    ASSERT_TRUE(module_widget.locstring_received);
    EXPECT_EQ(module_widget.locstring_received->selection.owner, module_widget.object_details.object);
    ASSERT_TRUE(sync_object_details_window(document, module_widget, workspace, true));
    context->Update();
    auto* text_input = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("object_locstring_text"));
    ASSERT_NE(text_input, nullptr);
    EXPECT_TRUE(text_input->HasAttribute("disabled"));
    EXPECT_EQ(text_input->GetValue(), module_widget.locstring_received->text);
    EXPECT_EQ(workspace.undo_count(), 0u);
    ASSERT_TRUE(cancel_browser_home(backend.server_session(), *backend.server_views(), module_widget, workspace,
        nw::server::detail::network_time_ms(), module_home, module_error))
        << module_error;
    backend.poll_server_workspace();
    const auto regenerated_map = project_area_map_path(
        backend.current_project_dir(), "start");
    shell.set_showing_project_tree(true);
    BrowserViewState browser;
    browser.selected_recent_index = std::numeric_limits<int>::max();
    refresh_browser_view(document, browser, backend, shell, true, false);
    ASSERT_FALSE(browser.project_rows.empty());
    EXPECT_EQ(browser.selected_recent_index, -1);
    auto* list = document->GetElementById("recent_list");
    ASSERT_NE(list, nullptr);
    auto* first = list->GetChild(0);
    EXPECT_FALSE(render_project_tree_window(document, browser, false));
    EXPECT_EQ(list->GetChild(0), first);
    const auto container = std::find_if(browser.project_rows.begin(), browser.project_rows.end(),
        [](const ProjectTreeRow& row) { return row.node.is_container(); });
    ASSERT_NE(container, browser.project_rows.end());
    browser.collapsed_project_nodes.insert(container->node.id);
    auto* search = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("recent_search"));
    ASSERT_NE(search, nullptr);
    search->SetValue("start");
    refresh_browser_view(document, browser, backend, shell, true, true);
    ASSERT_FALSE(browser.project_rows.empty());
    EXPECT_EQ(browser.last_recent_query, "start");
    EXPECT_TRUE(std::none_of(browser.project_rows.begin(), browser.project_rows.end(),
        [](const ProjectTreeRow& row) { return row.collapsed; }));
    EXPECT_EQ(document->GetElementById("title_project")->GetInnerRML(), "Choose Preview Creature");

    refresh_home_area_catalog(browser, backend, false);
    ASSERT_FALSE(browser.home_areas.empty());
    const auto missing_map = std::ranges::find(
        browser.home_areas, "start", &LoadedAreaEntry::resref);
    ASSERT_NE(missing_map, browser.home_areas.end());
    EXPECT_TRUE(missing_map->map_path.empty());
    std::filesystem::create_directories(regenerated_map.parent_path());
    std::ofstream{regenerated_map, std::ios::binary} << "regenerated map";
    const std::array regenerated_maps{regenerated_map};
    EXPECT_EQ(backend.update_loaded_area_maps(regenerated_maps), 1u);
    refresh_home_area_catalog(browser, backend, true);
    const auto refreshed_map = std::ranges::find(
        browser.home_areas, "start", &LoadedAreaEntry::resref);
    ASSERT_NE(refreshed_map, browser.home_areas.end());
    EXPECT_EQ(refreshed_map->map_path, regenerated_map);

    const auto renamed_area = browser.home_areas.front();
    ASSERT_TRUE(backend.update_loaded_area_label(
        renamed_area.resref, "Renamed live area"));
    EXPECT_FALSE(backend.update_loaded_area_label(
        renamed_area.resref, "Renamed live area"));
    refresh_home_area_catalog(browser, backend, true);
    const auto renamed_cached = std::ranges::find(
        browser.home_areas, renamed_area.resref, &LoadedAreaEntry::resref);
    ASSERT_NE(renamed_cached, browser.home_areas.end());
    EXPECT_EQ(renamed_cached->name, "Renamed live area");
    const auto generation = browser.home_area_generation;
    LoadingViewState loading;
    std::string markup;
    EXPECT_TRUE(append_workspace_home_start_markup(markup, browser, backend, loading, "test version"));
    apply_left_dock_width(document, shell, nullptr, 320, {});
    document->GetElementById("workspace_content")->SetInnerRML(markup + "</div>");
    context->Update();
    EXPECT_TRUE(sync_home_area_window(document, browser, true, true));
    auto* home_list = document->GetElementById("home_area_list");
    ASSERT_NE(home_list, nullptr);
    auto* home_first = home_list->GetChild(0);
    EXPECT_FALSE(sync_home_area_window(document, browser, true, false));
    EXPECT_EQ(home_list->GetChild(0), home_first);
    EXPECT_GE(browser.rendered_home_area_columns, 1);
    EXPECT_LE(browser.rendered_home_area_columns, 4);
    Rml::ElementList area_cards;
    home_list->GetElementsByClassName(area_cards, "home_area_card");
    ASSERT_FALSE(area_cards.empty());
    context->Update();
    context->ProcessMouseMove(static_cast<int>(area_cards.front()->GetAbsoluteLeft() + 12),
        static_cast<int>(area_cards.front()->GetAbsoluteTop() + 12), 0);
    context->ProcessMouseButtonDown(0, 0);
    auto area_click = capture_home_workspace_click(area_cards.front(), browser, backend);
    context->ProcessMouseButtonUp(0, 0);
    ASSERT_TRUE(area_click);
    ASSERT_EQ(area_click->kind, HomeWorkspaceClickKind::select_area);
    auto stale_area = *area_click;
    ++stale_area.area_generation;
    EXPECT_EQ(consume_home_workspace_click(stale_area, browser, backend), HomeWorkspaceClickKind::none);
    EXPECT_EQ(consume_home_workspace_click(*area_click, browser, backend), HomeWorkspaceClickKind::select_area);
    EXPECT_EQ(consume_home_workspace_click(*area_click, browser, backend), HomeWorkspaceClickKind::none);
    EXPECT_FALSE(sync_home_area_window(document, browser, false, true));
    auto* home_search = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("home_area_search"));
    ASSERT_NE(home_search, nullptr);
    home_search->SetValue("missing area query");
    refresh_home_area_query(document, browser, backend, false);
    EXPECT_TRUE(browser.home_area_query.empty());
    refresh_home_area_query(document, browser, backend, true);
    EXPECT_EQ(browser.home_area_generation, generation);
    EXPECT_EQ(browser.home_area_query, "missing area query");
    EXPECT_TRUE(browser.home_areas.empty());
    EXPECT_NE(home_list->GetInnerRML().find("No matching areas."), std::string::npos);
    const auto unchanged = home_list->GetInnerRML();
    refresh_home_area_query(document, browser, backend, true);
    EXPECT_EQ(home_list->GetInnerRML(), unchanged);
    ToolsetBackend empty_backend;
    refresh_home_area_catalog(browser, empty_backend, false);
    EXPECT_TRUE(browser.home_area_query.empty());

    workspace.open_area_tab("shared/areas/start.caf.json", "Start");
    document->SetInnerRML("<div id='workspace_viewer_viewport' style='position:absolute;left:-20px;top:-12px;width:200px;height:140px;'></div>");
    context->Update();
    auto request = active_workspace_viewer_viewport_request(document, workspace, backend, 160, 120);
    ASSERT_TRUE(request);
    EXPECT_EQ(request->resource_path, "shared/areas/start.caf.json");
    EXPECT_EQ(request->kind, WorkspaceViewerViewportKind::area);
    EXPECT_EQ(request->rect.x, 0);
    EXPECT_EQ(request->rect.y, 0);
    EXPECT_EQ(request->rect.width, 160u);
    EXPECT_EQ(request->rect.height, 120u);
    EXPECT_FALSE(active_workspace_viewer_viewport_request(document, workspace, backend, 0, 120));
    EXPECT_FALSE(active_workspace_viewer_viewport_request(document, workspace, empty_backend, 160, 120));
    document->GetElementById("workspace_viewer_viewport")->SetProperty("height", "7px");
    context->Update();
    EXPECT_FALSE(active_workspace_viewer_viewport_request(document, workspace, backend, 160, 120));
    backend.disconnect_workspace();
    EXPECT_EQ(backend.server_metadata().phase, BrowserMetadataPhase::idle);
    EXPECT_EQ(backend.server_metadata().requests, (std::array<uint64_t, 2>{}));
    EXPECT_FALSE(backend.workspace_loading());
}

TEST_F(ClientBrowserWorkspace, BrowserClicksKeepReleaseOrderAndOwnCurrentResourceIdentities)
{
    KernelServiceScope services;
    const auto root = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(root);
    ASSERT_TRUE(import_module_project("test_data/user/modules/DockerDemo.mod", root).ok);
    std::filesystem::create_directories(root / "shared/creatures");
    std::filesystem::copy_file("test_data/user/development/pl_agent_001.utc.json",
        root / "shared/creatures/pl_agent_001.utc.json");
    RmlSmallsBridge bridge;
    WorkspaceState workspace;
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(&bridge, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"demo", std::filesystem::absolute(root).string()}, ROLLNW_TEST_CLIENT_EXECUTABLE, {}).status, CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_EQ(backend.server_metadata().phase, BrowserMetadataPhase::ready);
    EXPECT_FALSE(backend.workspace_loading());
    EXPECT_NE(backend.server_metadata().requests[0], 0);
    EXPECT_NE(backend.server_metadata().requests[1], 0);
    EXPECT_NE(backend.server_metadata().generations[0], 0);
    EXPECT_NE(backend.server_metadata().generations[1], 0);
    shell.set_showing_project_tree(true);
    BrowserViewState browser;
    refresh_browser_view(document, browser, backend, shell, true, false);
    context->Update();
    auto* list = document->GetElementById("recent_list");
    ASSERT_NE(list, nullptr);
    const auto container = std::ranges::find_if(browser.project_rows,
        [](const ProjectTreeRow& row) { return row.node.is_container(); });
    ASSERT_NE(container, browser.project_rows.end());
    const auto container_index = static_cast<int32_t>(container - browser.project_rows.begin());
    const auto container_id = container->node.id;
    const auto materialize = [&](int32_t index) -> Rml::Element* {
        list->SetScrollTop(static_cast<float>(index) * 26);
        (void)render_project_tree_window(document, browser, true);
        context->Update();
        Rml::ElementList rows;
        list->GetElementsByClassName(rows, "recent_item");
        const auto found = std::ranges::find_if(rows, [&](Rml::Element* row) { return client_row_key(row) == index; });
        return found != rows.end() ? *found : nullptr;
    };
    const auto press = [&](Rml::Element* row) {
        context->ProcessMouseMove(static_cast<int>(row->GetAbsoluteLeft() + row->GetClientWidth() / 2),
            static_cast<int>(row->GetAbsoluteTop() + row->GetClientHeight() / 2), 0);
        context->ProcessMouseButtonDown(0, 0);
        browser.pressed_recent_index = client_row_key(row).value_or(-1);
    };
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    auto* row = materialize(container_index);
    ASSERT_NE(row, nullptr);
    press(row);
    auto folder = prepare_browser_row_click(document, row, browser, backend, shell, false);
    EXPECT_EQ(folder.kind, BrowserRowClickKind::none);
    EXPECT_TRUE(browser.collapsed_project_nodes.contains(container_id));
    EXPECT_EQ(browser.selected_recent_index, -1);
    EXPECT_EQ(browser.pressed_recent_index, -1);
    ClientInputDispatchState folder_dispatch;
    ASSERT_TRUE(forward_client_input(folder_dispatch, ClientRmlRecipient::toolset,
        ClientRmlForwardPhase::after_native, context, nullptr, event)
            .performed);

    browser.collapsed_project_nodes.clear();
    refresh_browser_view(document, browser, backend, shell, true, false);
    context->Update();
    const auto actor = std::ranges::find_if(browser.project_rows, [](const ProjectTreeRow& source_row) {
        return !source_row.node.is_container()
            && nw::Resource::from_path(source_row.node.relative_path, false).type == nw::ResourceType::utc;
    });
    ASSERT_NE(actor, browser.project_rows.end());
    const auto actor_index = static_cast<int32_t>(actor - browser.project_rows.begin());
    const auto actor_path = actor->node.relative_path;
    row = materialize(actor_index);
    ASSERT_NE(row, nullptr);
    press(row);
    row->SetAttribute("data-key", "0tail");
    EXPECT_EQ(prepare_browser_row_click(document, row, browser, backend, shell, false).kind, BrowserRowClickKind::none);
    row->SetAttribute("data-key", std::to_string(actor_index));
    auto click = prepare_browser_row_click(document, row, browser, backend, shell, false);
    ASSERT_EQ(click.kind, BrowserRowClickKind::open_resource);
    EXPECT_EQ(browser.selected_recent_index, actor_index);
    const auto check_stale = [&](auto change) {
        auto stale = click;
        change(stale);
        EXPECT_EQ(consume_browser_row_click(stale, browser, backend, shell, false), BrowserRowClickKind::none);
        EXPECT_EQ(stale.kind, BrowserRowClickKind::none);
    };
    check_stale([](BrowserRowClick& stale) { ++stale.module_generation; });
    check_stale([](BrowserRowClick& stale) { ++stale.resource_generation; });
    check_stale([](BrowserRowClick& stale) { stale.query += "changed"; });
    check_stale([](BrowserRowClick& stale) { stale.row_id += "changed"; });
    check_stale([](BrowserRowClick& stale) { stale.project_dir /= "changed"; });
    check_stale([](BrowserRowClick& stale) { stale.index = std::numeric_limits<int32_t>::max(); });
    class ReleaseRecorder final : public Rml::EventListener {
    public:
        explicit ReleaseRecorder(Rml::Element& source_list)
            : list{source_list}
        {
        }
        void ProcessEvent(Rml::Event&) override
        {
            ++calls;
            list.SetInnerRML("<p>Replacement during release</p>");
        }
        Rml::Element& list;
        int calls = 0;
    } recorder{*list};
    context->AddEventListener("mouseup", &recorder);
    ClientInputDispatchState dispatch;
    ASSERT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset,
        ClientRmlForwardPhase::before_native, context, nullptr, event)
            .performed);
    context->RemoveEventListener("mouseup", &recorder);
    EXPECT_EQ(recorder.calls, 1);
    EXPECT_EQ(consume_browser_row_click(click, browser, backend, shell, false), BrowserRowClickKind::open_resource);
    CommandContext command{.active_tab_id = workspace.active_tab_id(), .source = CommandSource::widget, .workspace = &workspace};
    const auto resource_argument = click.resource_path.generic_string();
    EXPECT_EQ(backend.execute_command("toolset.open_resource", {resource_argument}, command).status, CommandStatus::success);
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_EQ(workspace.active_tab()->detail, actor_path.generic_string());
    EXPECT_EQ(consume_browser_row_click(click, browser, backend, shell, false), BrowserRowClickKind::none);
    EXPECT_FALSE(forward_client_input(dispatch, ClientRmlRecipient::toolset,
        ClientRmlForwardPhase::after_native, context, nullptr, event)
            .performed);

    row = materialize(actor_index);
    ASSERT_NE(row, nullptr);
    press(row);
    auto preview = prepare_browser_row_click(document, row, browser, backend, shell, true);
    ASSERT_EQ(preview.kind, BrowserRowClickKind::preview_actor);
    const auto saved = load_project_preview_settings(backend.current_project_dir());
    ASSERT_TRUE(saved.ok) << saved.message;
    EXPECT_TRUE(saved.test_actor.empty());
    ClientInputDispatchState preview_dispatch;
    ASSERT_TRUE(forward_client_input(preview_dispatch, ClientRmlRecipient::toolset,
        ClientRmlForwardPhase::before_native, context, nullptr, event)
            .performed);
    EXPECT_EQ(consume_browser_row_click(preview, browser, backend, shell, true), BrowserRowClickKind::preview_actor);
    EXPECT_EQ(consume_browser_row_click(preview, browser, backend, shell, true), BrowserRowClickKind::none);

    shell.set_showing_areas(true);
    refresh_browser_view(document, browser, backend, shell, true, false);
    context->Update();
    Rml::ElementList area_rows;
    list->GetElementsByClassName(area_rows, "recent_item");
    ASSERT_FALSE(area_rows.empty());
    row = area_rows.front();
    press(row);
    auto area = prepare_browser_row_click(document, row, browser, backend, shell, false);
    ASSERT_EQ(area.kind, BrowserRowClickKind::select_area);
    ClientInputDispatchState area_dispatch;
    ASSERT_TRUE(forward_client_input(area_dispatch, ClientRmlRecipient::toolset,
        ClientRmlForwardPhase::before_native, context, nullptr, event)
            .performed);
    EXPECT_EQ(consume_browser_row_click(area, browser, backend, shell, false), BrowserRowClickKind::select_area);
    EXPECT_EQ(backend.execute_command("toolset.select_area", {area.area_resref}, command).status, CommandStatus::success);
    const auto area_deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    while (workspace.active_tab()->kind != WorkspaceTabKind::area && std::chrono::steady_clock::now() < area_deadline) {
        backend.poll_server_workspace();
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    EXPECT_EQ(workspace.active_tab()->kind, WorkspaceTabKind::area);
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_EQ(workspace.active_tab()->kind, WorkspaceTabKind::area);
}

TEST_F(ClientBrowserWorkspace, HomeProjectClicksOwnCurrentRowsAndPreferenceFailureRestoresHistory)
{
    KernelServiceScope services;
    const auto root = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(root);
    ASSERT_TRUE(initialize_project(root, "Home fixture").ok);
    BrowserViewState browser;
    browser.recent_projects = {{project_display_name(root), std::filesystem::absolute(root).string()},
        {"Missing fixture", std::filesystem::absolute(root / "missing").string()}};
    ToolsetBackend backend;
    auto* content = document->GetElementById("workspace_content");
    ASSERT_NE(content, nullptr);
    content->SetProperty("position", "absolute");
    content->SetProperty("left", "400px");
    content->SetProperty("top", "50px");
    content->SetProperty("width", "700px");
    content->SetProperty("height", "500px");
    const auto render = [&] {
        content->SetInnerRML(recent_projects_markup(browser.recent_projects));
        context->Update();
    };
    const auto control = [&](const char* class_name) {
        Rml::ElementList rows;
        content->GetElementsByClassName(rows, class_name);
        return rows.empty() ? nullptr : rows.front();
    };
    render();
    auto* row = control("home_project_item");
    ASSERT_NE(row, nullptr);
    context->ProcessMouseMove(static_cast<int>(row->GetAbsoluteLeft() + row->GetClientWidth() / 2),
        static_cast<int>(row->GetAbsoluteTop() + row->GetClientHeight() / 2), 0);
    context->ProcessMouseButtonDown(0, 0);
    auto open = capture_home_workspace_click(row, browser, backend);
    ASSERT_TRUE(open);
    ASSERT_EQ(open->kind, HomeWorkspaceClickKind::open_project);
    EXPECT_TRUE(open->project.error.empty());
    EXPECT_FALSE(browser.recent_projects[1].error.empty());
    auto changed_kind = *open;
    browser.recent_projects[0].kind = RecentProjectKind::server;
    EXPECT_EQ(consume_home_workspace_click(changed_kind, browser, backend), HomeWorkspaceClickKind::none);
    browser.recent_projects[0].kind = RecentProjectKind::project;
    class ReleaseRecorder final : public Rml::EventListener {
    public:
        explicit ReleaseRecorder(Rml::Element& source_content)
            : content{source_content}
        {
        }
        void ProcessEvent(Rml::Event&) override
        {
            ++calls;
            content.SetInnerRML("<p>Replacement during release</p>");
        }
        Rml::Element& content;
        int calls = 0;
    } recorder{*content};
    context->AddEventListener("mouseup", &recorder);
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    ClientInputDispatchState dispatch;
    ASSERT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset,
        ClientRmlForwardPhase::before_native, context, nullptr, event)
            .performed);
    context->RemoveEventListener("mouseup", &recorder);
    EXPECT_EQ(recorder.calls, 1);
    EXPECT_EQ(consume_home_workspace_click(*open, browser, backend), HomeWorkspaceClickKind::open_project);
    EXPECT_EQ(open->project.path, std::filesystem::absolute(root).string());
    EXPECT_EQ(consume_home_workspace_click(*open, browser, backend), HomeWorkspaceClickKind::none);

    render();
    row = control("home_project_remove");
    ASSERT_NE(row, nullptr);
    context->ProcessMouseMove(static_cast<int>(row->GetAbsoluteLeft() + row->GetClientWidth() / 2),
        static_cast<int>(row->GetAbsoluteTop() + row->GetClientHeight() / 2), 0);
    context->ProcessMouseButtonDown(0, 0);
    auto remove = capture_home_workspace_click(row, browser, backend);
    ASSERT_TRUE(remove);
    ASSERT_EQ(remove->kind, HomeWorkspaceClickKind::remove_project);
    std::swap(browser.recent_projects[0], browser.recent_projects[1]);
    EXPECT_EQ(consume_home_workspace_click(*remove, browser, backend), HomeWorkspaceClickKind::none);
    std::swap(browser.recent_projects[0], browser.recent_projects[1]);
    for (const char* key : {"0tail", "+0", "-1", "2147483648", "17"}) {
        row->SetAttribute("data-key", key);
        auto invalid = capture_home_workspace_click(row, browser, backend);
        ASSERT_TRUE(invalid);
        EXPECT_EQ(invalid->kind, HomeWorkspaceClickKind::none);
        EXPECT_EQ(consume_home_workspace_click(*invalid, browser, backend), HomeWorkspaceClickKind::none);
    }
    row->SetAttribute("data-key", "0");
    remove = capture_home_workspace_click(row, browser, backend);
    context->ProcessMouseButtonUp(0, 0);
    ASSERT_TRUE(remove);
    EXPECT_EQ(consume_home_workspace_click(*remove, browser, backend), HomeWorkspaceClickKind::remove_project);
    const auto before = browser.recent_projects;
    DockLayout docks;
    const std::array indices{size_t{0}};
    EXPECT_EQ(forget_recent_project_preferences(root / "rollnw.json/preferences.json", docks,
                  browser.recent_projects, indices),
        RecentProjectForgetStatus::save_failed);
    ASSERT_EQ(browser.recent_projects.size(), before.size());
    for (size_t index = 0; index < before.size(); ++index) {
        EXPECT_EQ(std::tie(browser.recent_projects[index].name, browser.recent_projects[index].path, browser.recent_projects[index].error),
            std::tie(before[index].name, before[index].path, before[index].error));
    }
    EXPECT_EQ(forget_recent_project_preferences(root / "preferences.json", docks,
                  browser.recent_projects, indices),
        RecentProjectForgetStatus::saved);
    ASSERT_EQ(browser.recent_projects.size(), 1u);
    EXPECT_EQ(browser.recent_projects.front().path, before[1].path);
    std::vector<RecentProjectEntry> restored;
    load_ui_preferences(root / "preferences.json", docks, restored);
    ASSERT_EQ(restored.size(), 1u);
    EXPECT_EQ(restored.front().path, before[1].path);
    const std::array invalid_indices{size_t{0}, size_t{2}};
    EXPECT_EQ(forget_recent_project_preferences(root / "preferences.json", docks,
                  browser.recent_projects, invalid_indices),
        RecentProjectForgetStatus::rejected);
    EXPECT_EQ(browser.recent_projects.size(), 1u);
    EXPECT_EQ(forget_recent_project_preferences(root / "unused.json", docks,
                  browser.recent_projects, {}),
        RecentProjectForgetStatus::saved);
    EXPECT_FALSE(std::filesystem::exists(root / "unused.json"));
    EXPECT_TRUE(is_project_directory(root));
}

TEST_F(ClientBrowserWorkspace, TabSynchronizationCloseAndReorderPreserveLockedPrefix)
{
    WorkspaceState workspace;
    workspace.ensure_default_tabs();
    workspace.open_tab("first", "First", WorkspaceTabKind::generic);
    workspace.open_tab("second", "Second", WorkspaceTabKind::generic);
    WorkspaceViewState view;
    refresh_workspace_tabs(document, view, workspace);
    context->Update();
    auto* track = document->GetElementById("workspace_tab_track");
    ASSERT_NE(track, nullptr);
    EXPECT_EQ(track->GetNumChildren(), workspace.tabs().size());
    EXPECT_TRUE(track->GetChild(0)->IsClassSet("locked"));
    EXPECT_TRUE(track->GetChild(1)->IsClassSet("locked"));
    EXPECT_EQ(workspace_tab_target_index_at_point(document, {-100, 0}, workspace.tabs(), "second", 3), 2u);
    EXPECT_EQ(workspace_tab_target_index_at_point(nullptr, {0, 0}, workspace.tabs(), "second", 3), 3u);
    view.workspace_tab_dragging = true;
    view.workspace_tab_drag_id = "second";
    EXPECT_TRUE(sync_workspace_tab_elements(document, view, workspace));
    EXPECT_TRUE(track->GetChild(3)->IsClassSet("dragging"));
    ASSERT_TRUE(workspace.move_tab("second", 2));
    EXPECT_FALSE(sync_workspace_tab_elements(document, view, workspace));
    refresh_workspace_tabs(document, view, workspace);
    context->Update();
    EXPECT_TRUE(sync_workspace_tab_elements(document, view, workspace));
    ASSERT_TRUE(workspace.close_tab("second"));
    EXPECT_TRUE(remove_workspace_tab_element(document, view, workspace, "second"));
    track = document->GetElementById("workspace_tab_track");
    ASSERT_NE(track, nullptr);
    EXPECT_EQ(track->GetNumChildren(), workspace.tabs().size());
    clear_workspace_tab_drag(view);
    EXPECT_FALSE(view.workspace_tab_dragging);
    EXPECT_TRUE(view.workspace_tab_drag_id.empty());
    float scroll = -100;
    apply_tab_scroll(document, kWorkspaceTabScrollStrip, scroll);
    EXPECT_EQ(scroll, 0);
    EXPECT_TRUE(document->GetElementById("workspace_tabs_previous")->IsClassSet("disabled"));
    scroll = 100;
    apply_tab_scroll(nullptr, kWorkspaceTabScrollStrip, scroll);
    EXPECT_EQ(scroll, 0);
}

TEST_F(ClientBrowserWorkspace, MalformedTabTargetIndicesCannotAliasMovableRows)
{
    WorkspaceState workspace;
    workspace.ensure_default_tabs();
    workspace.open_tab("first", "First", WorkspaceTabKind::generic);
    workspace.open_tab("second", "Second", WorkspaceTabKind::generic);
    WorkspaceViewState view;
    refresh_workspace_tabs(document, view, workspace);
    context->Update();
    auto* track = document->GetElementById("workspace_tab_track");
    ASSERT_NE(track, nullptr);
    Rml::Element* first = nullptr;
    for (int i = 0; i < track->GetNumChildren(); ++i) {
        auto* child = track->GetChild(i);
        if (child->GetAttribute<Rml::String>("data-tab", "") == "first") { first = child; }
    }
    ASSERT_NE(first, nullptr);
    const auto first_index = workspace_tab_current_index(workspace.tabs(), "first", 0);
    const auto second_index = workspace_tab_current_index(workspace.tabs(), "second", 0);
    ASSERT_LT(first_index, second_index);
    const auto valid = std::to_string(first_index);
    EXPECT_EQ(workspace_tab_target_index_at_point(document, {-100, 0}, workspace.tabs(), "second", second_index), first_index);
    for (const auto& key : {valid + "tail", "+" + valid, " " + valid, std::string{"-1"}, std::string{"184467440737095516160"}}) {
        SCOPED_TRACE(key);
        first->SetAttribute("data-index", key);
        EXPECT_EQ(workspace_tab_target_index_at_point(document, {-100, 0}, workspace.tabs(), "second", second_index), second_index);
    }
    first->SetAttribute("data-index", valid);
    EXPECT_EQ(workspace_tab_target_index_at_point(document, {-100, 0}, workspace.tabs(), "second", second_index), first_index);
}

TEST_F(ClientBrowserWorkspace, NativeTabCommandsOwnIdsAcrossReleaseAndKeepDirtyClosePrompt)
{
    WorkspaceState workspace;
    workspace.open_tab("first", "First", WorkspaceTabKind::generic);
    workspace.open_tab("second", "Second", WorkspaceTabKind::generic);
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto unbind = create_scope_exit([&] { script_command_host().bind(nullptr, nullptr); });
    WorkspaceViewState view;
    refresh_workspace_tabs(document, view, workspace);
    context->Update();
    Rml::ElementList tabs;
    document->GetElementsByClassName(tabs, "workspace_tab");
    auto target = std::ranges::find_if(tabs, [](Rml::Element* element) {
        return element->GetAttribute<Rml::String>("data-tab", "") == "first";
    });
    ASSERT_NE(target, tabs.end());
    context->ProcessMouseMove(static_cast<int>((*target)->GetAbsoluteLeft() + (*target)->GetClientWidth() / 2),
        static_cast<int>((*target)->GetAbsoluteTop() + (*target)->GetClientHeight() / 2), 0);
    context->ProcessMouseButtonDown(0, 0);
    auto click = capture_workspace_tab_click(document, *target, {-100, -100}, workspace);
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, WorkspaceTabClickKind::activate);
    class ReleaseRecorder final : public Rml::EventListener {
    public:
        ReleaseRecorder(WorkspaceState& source_workspace, Rml::ElementDocument& source_document)
            : workspace{source_workspace}
            , document{source_document}
        {
        }
        void ProcessEvent(Rml::Event&) override
        {
            ++calls;
            EXPECT_EQ(workspace.active_tab_id(), "second");
            document.SetInnerRML("<p>Replacement during release</p>");
        }
        WorkspaceState& workspace;
        Rml::ElementDocument& document;
        int calls = 0;
    } recorder{workspace, *document};
    context->AddEventListener("mouseup", &recorder);
    const auto remove = create_scope_exit([&] { context->RemoveEventListener("mouseup", &recorder); });
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    ClientInputDispatchState dispatch;
    ASSERT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset, ClientRmlForwardPhase::before_native,
        context, nullptr, event)
            .performed);
    EXPECT_EQ(recorder.calls, 1);
    auto invocation = take_workspace_tab_click_command(*click, workspace);
    ASSERT_TRUE(invocation);
    CommandContext command{.active_tab_id = workspace.active_tab_id(), .source = CommandSource::widget, .workspace = &workspace};
    ASSERT_TRUE(backend.execute_command(std::move(*invocation), command).ok());
    EXPECT_EQ(workspace.active_tab_id(), "first");
    EXPECT_FALSE(take_workspace_tab_click_command(*click, workspace));
    EXPECT_FALSE(forward_client_input(dispatch, ClientRmlRecipient::toolset, ClientRmlForwardPhase::before_native,
        context, nullptr, event)
            .performed);
    EXPECT_FALSE(sync_workspace_tab_click(document, view, workspace, WorkspaceTabClickKind::activate, "first"));
    document->SetInnerRML("<div id='workspace_tabs'><div id='workspace_tab_track'></div></div>");
    refresh_workspace_tabs(document, view, workspace);
    context->Update();
    Rml::ElementList closes;
    document->GetElementsByClassName(closes, "workspace_tab_close");
    target = std::ranges::find_if(closes, [](Rml::Element* element) {
        return element->GetAttribute<Rml::String>("data-tab", "") == "first";
    });
    ASSERT_NE(target, closes.end());
    click = capture_workspace_tab_click(document, *target, {-100, -100}, workspace);
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, WorkspaceTabClickKind::close);
    // Dirty state changes after capture and stays backend-owned.
    ASSERT_TRUE(workspace.set_tab_dirty("first", true));
    invocation = take_workspace_tab_click_command(*click, workspace);
    ASSERT_TRUE(invocation);
    auto result = backend.execute_command(std::move(*invocation), command);
    ASSERT_TRUE(result.prompt);
    EXPECT_EQ(result.prompt->id, "workspace.close_tab.save");
    ASSERT_EQ(result.prompt->actions.size(), 3);
    EXPECT_EQ(result.prompt->actions[0].id, "save");
    EXPECT_EQ(result.prompt->actions[1].id, "discard");
    EXPECT_EQ(result.prompt->actions[2].id, "cancel");
    EXPECT_NE(workspace.find_tab("first"), nullptr);
    ASSERT_TRUE(workspace.set_tab_dirty("first", false));
    click = capture_workspace_tab_click(document, *target, {-100, -100}, workspace);
    ASSERT_TRUE(click);
    invocation = take_workspace_tab_click_command(*click, workspace);
    ASSERT_TRUE(invocation);
    ASSERT_TRUE(backend.execute_command(std::move(*invocation), command).ok());
    EXPECT_EQ(workspace.find_tab("first"), nullptr);
    EXPECT_TRUE(sync_workspace_tab_click(document, view, workspace, WorkspaceTabClickKind::close, "first"));
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientBrowserWorkspace, TabDragArmsRealControlsAndReordersCurrentRowsOnce)
{
    KernelServiceScope kernel;
    WorkspaceState workspace;
    workspace.ensure_default_tabs();
    workspace.open_tab("first", "First", WorkspaceTabKind::generic);
    workspace.open_tab("second", "Second", WorkspaceTabKind::generic);
    WorkspaceViewState view;
    ToolsetBackend backend;
    RmlSmallsBridge bridge;
    ShellController shell;
    backend.bind(&bridge, &shell, &workspace);
    CommandContext command{.active_tab_id = workspace.active_tab_id(), .source = CommandSource::widget, .workspace = &workspace};
    refresh_workspace_tabs(document, view, workspace);
    context->Update();
    auto* track = document->GetElementById("workspace_tab_track");
    ASSERT_NE(track, nullptr);
    ASSERT_EQ(track->GetNumChildren(), 4);
    auto* second = track->GetChild(3);
    ASSERT_EQ(second->GetAttribute<Rml::String>("data-tab", ""), "second");
    const Rml::Vector2f start{second->GetAbsoluteLeft() + second->GetOffsetWidth() / 2,
        second->GetAbsoluteTop() + second->GetOffsetHeight() / 2};
    ASSERT_TRUE(begin_workspace_tab_drag(document, view, second, start));
    EXPECT_EQ(view.workspace_tab_drag_id, "second");
    EXPECT_FALSE(view.workspace_tab_dragging);
    auto update = update_workspace_tab_drag(document, view, workspace, {start.x + 4, start.y});
    EXPECT_FALSE(update.handled);
    EXPECT_FALSE(update.command);
    update = update_workspace_tab_drag(document, view, workspace, {-100, start.y});
    ASSERT_TRUE(update.handled);
    ASSERT_TRUE(update.command);
    ASSERT_TRUE(backend.execute_command(std::move(*update.command), command).ok());
    ASSERT_EQ(workspace.tabs().size(), 4);
    EXPECT_EQ(workspace.tabs()[2].id, "second");
    EXPECT_FALSE(workspace.tabs()[0].movable);
    EXPECT_FALSE(workspace.tabs()[1].movable);
    refresh_workspace_tabs(document, view, workspace);
    context->Update();
    update = update_workspace_tab_drag(document, view, workspace, {-100, start.y});
    EXPECT_TRUE(update.handled);
    EXPECT_FALSE(update.command);
    for (int index = 0; index < 8; ++index) {
        workspace.open_tab("extra" + std::to_string(index), "An additional preview with a long title", WorkspaceTabKind::generic);
    }
    refresh_workspace_tabs(document, view, workspace);
    context->Update();
    auto* strip = document->GetElementById("workspace_tabs");
    ASSERT_NE(strip, nullptr);
    ASSERT_GT(strip->GetScrollWidth(), strip->GetClientWidth());
    const auto before_scroll = strip->GetScrollLeft();
    update = update_workspace_tab_drag(document, view, workspace,
        {strip->GetAbsoluteLeft() + strip->GetClientWidth() - 1, start.y});
    EXPECT_TRUE(update.handled);
    EXPECT_GT(view.workspace_tab_scroll_x, before_scroll);
    EXPECT_LE(view.workspace_tab_scroll_x, strip->GetScrollWidth() - strip->GetClientWidth());
    ASSERT_TRUE(workspace.close_tab("second"));
    update = update_workspace_tab_drag(document, view, workspace, {-100, start.y});
    EXPECT_TRUE(update.handled);
    EXPECT_FALSE(update.command);
    Rml::ElementList closes;
    document->GetElementsByClassName(closes, "workspace_tab_close");
    ASSERT_FALSE(closes.empty());
    EXPECT_FALSE(begin_workspace_tab_drag(document, view, closes.front(), start));
    EXPECT_TRUE(view.workspace_tab_drag_id.empty());
    view.workspace_tab_drag_id = "first";
    view.workspace_tab_dragging = true;
    update = update_workspace_tab_drag(document, view, workspace, {std::numeric_limits<float>::quiet_NaN(), 0});
    EXPECT_FALSE(update.handled);
    EXPECT_FALSE(update.command);
    EXPECT_TRUE(view.workspace_tab_drag_id.empty());
    EXPECT_FALSE(view.workspace_tab_dragging);
    EXPECT_FALSE(begin_workspace_tab_drag(document, view, nullptr, {0, std::numeric_limits<float>::infinity()}));
}

TEST_F(ClientBrowserWorkspace, NativeSubtabsAndStaleTargetIdentityUseSemanticIds)
{
    WorkspaceState workspace;
    workspace.open_or_replace_tab("first", "First", WorkspaceTabKind::generic, "first-source");
    ASSERT_NE(workspace.open_subtab("first", "one", "One"), nullptr);
    ASSERT_NE(workspace.open_subtab("first", "two", "Two"), nullptr);
    ShellController shell;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto unbind = create_scope_exit([&] { script_command_host().bind(nullptr, nullptr); });
    std::string markup;
    append_workspace_subtabs_markup(markup, *workspace.active_tab());
    document->SetInnerRML(markup);
    Rml::ElementList tabs;
    document->GetElementsByClassName(tabs, "workspace_subtab");
    ASSERT_EQ(tabs.size(), 2);
    auto click = capture_workspace_tab_click(document, tabs.front(), {-100, -100}, workspace);
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, WorkspaceTabClickKind::activate_subtab);
    const auto captured = *click;
    workspace.find_tab("first")->detail = "changed-source";
    EXPECT_FALSE(take_workspace_tab_click_command(*click, workspace));
    workspace.find_tab("first")->detail = "first-source";
    click = captured;
    document->SetInnerRML("<p>Replacement</p>");
    auto invocation = take_workspace_tab_click_command(*click, workspace);
    ASSERT_TRUE(invocation);
    CommandContext command{.active_tab_id = workspace.active_tab_id(), .source = CommandSource::widget, .workspace = &workspace};
    ASSERT_TRUE(backend.execute_command(std::move(*invocation), command).ok());
    ASSERT_NE(workspace.active_subtab(), nullptr);
    EXPECT_EQ(workspace.active_subtab()->id, "one");
    markup.clear();
    append_workspace_subtabs_markup(markup, *workspace.active_tab());
    document->SetInnerRML(markup);
    Rml::ElementList closes;
    document->GetElementsByClassName(closes, "workspace_subtab_close");
    ASSERT_EQ(closes.size(), 2);
    context->Update();
    for (auto* close : closes) {
        auto* strip = close->GetParentNode()->GetParentNode();
        EXPECT_FLOAT_EQ(close->GetOffsetWidth(), 27.0f);
        EXPECT_FLOAT_EQ(close->GetOffsetHeight(), 25.0f);
        EXPECT_GE(close->GetAbsoluteTop(), strip->GetAbsoluteTop());
        EXPECT_LE(close->GetAbsoluteTop() + close->GetOffsetHeight(), strip->GetAbsoluteTop() + strip->GetClientHeight());
    }
    click = capture_workspace_tab_click(document, closes.front(), {-100, -100}, workspace);
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, WorkspaceTabClickKind::close_subtab);
    invocation = take_workspace_tab_click_command(*click, workspace);
    ASSERT_TRUE(invocation);
    ASSERT_TRUE(backend.execute_command(std::move(*invocation), command).ok());
    EXPECT_EQ(workspace.find_tab("first")->subtabs.size(), 1);
    EXPECT_EQ(workspace.find_tab("first")->subtabs.front().id, "two");
    click = captured;
    EXPECT_FALSE(take_workspace_tab_click_command(*click, workspace));
    // Capture a real existing subtab, then switch the displayed owner.
    markup.clear();
    append_workspace_subtabs_markup(markup, *workspace.active_tab());
    document->SetInnerRML(markup);
    tabs.clear();
    document->GetElementsByClassName(tabs, "workspace_subtab");
    ASSERT_EQ(tabs.size(), 1);
    click = capture_workspace_tab_click(document, tabs.front(), {-100, -100}, workspace);
    ASSERT_TRUE(click);
    workspace.open_tab("second", "Second", WorkspaceTabKind::generic);
    EXPECT_FALSE(take_workspace_tab_click_command(*click, workspace));
    document->SetInnerRML("<button id='target' class='workspace_subtab' data-tab='first' data-subtab='missing'>Missing</button>");
    click = capture_workspace_tab_click(document, document->GetElementById("target"), {-100, -100}, workspace);
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, WorkspaceTabClickKind::none);
    EXPECT_FALSE(take_workspace_tab_click_command(*click, workspace));
}

TEST_F(ClientBrowserWorkspace, NativeScrollCapturesDirectionAndUsesFreshLayoutForBothStrips)
{
    for (const auto& strip : {kWorkspaceTabScrollStrip, kObjectWorkbenchTabScrollStrip}) {
        SCOPED_TRACE(strip.viewport_id);
        const auto button_class = std::string{strip.viewport_id} == "workspace_tabs"
            ? "workspace_tab_scroll_button"
            : "object_workbench_tab_scroll_button";
        const auto render = [&](int width, bool disabled) {
            document->SetInnerRML("<button id='" + std::string{strip.next_id} + "' class='" + button_class
                + (disabled ? " disabled" : "") + "'>Next</button><div id='" + strip.viewport_id
                + "' class='" + strip.viewport_id + "' style='position:absolute;left:0px;top:60px;display:block;height:50px;width:" + std::to_string(width) + "px;overflow-x:auto;'><div id='" + strip.track_id
                + "' class='" + strip.track_id + "' style='width:600px;'><span class='" + strip.tab_class + "' style='display:inline-block;width:200px;'>One</span>"
                + "<span class='" + strip.tab_class + "' style='display:inline-block;width:200px;'>Two</span>"
                + "<span class='" + strip.tab_class + "' style='display:inline-block;width:200px;'>Three</span></div></div>");
            context->Update();
        };
        render(100, false);
        const auto old_target = tab_scroll_target(document, strip, true);
        auto click = capture_tab_scroll_click(document->GetElementById(strip.next_id), strip, button_class);
        ASSERT_TRUE(click);
        EXPECT_TRUE(click->enabled);
        EXPECT_TRUE(click->forward);
        render(250, false);
        const auto expected = tab_scroll_target(document, strip, true);
        EXPECT_NE(expected, old_target);
        float scroll = 0;
        EXPECT_TRUE(apply_tab_scroll_click(*click, document, strip, scroll));
        EXPECT_EQ(scroll, expected);
        EXPECT_GT(scroll, 0);
        EXPECT_FALSE(apply_tab_scroll_click(*click, document, strip, scroll));
        render(100, true);
        click = capture_tab_scroll_click(document->GetElementById(strip.next_id), strip, button_class);
        ASSERT_TRUE(click);
        EXPECT_FALSE(apply_tab_scroll_click(*click, document, strip, scroll));
        EXPECT_EQ(scroll, expected);
    }
}

TEST_F(ClientBrowserWorkspace, NativeDialogSelectionPrecedesReleaseAndMalformedControlsStillRelease)
{
    WorkspaceState workspace;
    workspace.open_or_replace_tab("dialog", "Dialog", WorkspaceTabKind::dialog, "test_data/user/development/alue_ranger.dlg");
    DialogViewState view;
    load_dialog_view(view, workspace.active_tab()->detail, workspace.active_tab_id());
    ASSERT_EQ(view.document.status, DialogDocumentStatus::ready);
    ASSERT_GT(view.document.rows.size(), 1);
    document->SetInnerRML(dialog_view_markup(view));
    context->Update();
    ASSERT_TRUE(sync_dialog_view(document, view, true));
    Rml::ElementList rows;
    document->GetElementsByClassName(rows, "dialog_row");
    ASSERT_GT(rows.size(), 1);
    context->Update();
    context->ProcessMouseMove(static_cast<int>(rows[1]->GetAbsoluteLeft() + rows[1]->GetClientWidth() / 2),
        static_cast<int>(rows[1]->GetAbsoluteTop() + rows[1]->GetClientHeight() / 2), 0);
    context->ProcessMouseButtonDown(0, 0);
    const auto selected = select_dialog_view_clicked_row(rows[1], view, workspace);
    ASSERT_TRUE(selected);
    ASSERT_TRUE(*selected);
    EXPECT_EQ(view.list.selected(), 1);
    class ReleaseRecorder final : public Rml::EventListener {
    public:
        ReleaseRecorder(DialogViewState& source, Rml::ElementDocument& target)
            : view{source}
            , document{target}
        {
        }
        void ProcessEvent(Rml::Event&) override
        {
            ++calls;
            EXPECT_EQ(view.list.selected(), 1);
            document.SetInnerRML("<p>Replacement during release</p>");
        }
        DialogViewState& view;
        Rml::ElementDocument& document;
        int calls = 0;
    } recorder{view, *document};
    context->AddEventListener("mouseup", &recorder);
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    ClientInputDispatchState dispatch;
    EXPECT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset, ClientRmlForwardPhase::after_native,
        context, nullptr, event)
            .performed);
    EXPECT_EQ(recorder.calls, 1);
    EXPECT_EQ(dispatch.forwarding_phase, ClientRmlForwardPhase::after_native);
    context->RemoveEventListener("mouseup", &recorder);
    for (const auto* key : {"", "-1", "1tail", "2147483648"}) {
        document->SetInnerRML("<button id='target' class='dialog_row' style='position:absolute;left:20px;top:20px;width:80px;height:40px;' data-key='"
            + std::string{key} + "'>Select</button>");
        context->Update();
        auto* target = document->GetElementById("target");
        context->ProcessMouseMove(40, 40, 0);
        context->ProcessMouseButtonDown(0, 0);
        EXPECT_TRUE(target->IsPseudoClassSet("active"));
        const auto result = select_dialog_view_clicked_row(target, view, workspace);
        ASSERT_TRUE(result);
        EXPECT_FALSE(*result);
        dispatch = {};
        EXPECT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset, ClientRmlForwardPhase::before_native,
            context, nullptr, event)
                .performed);
        EXPECT_FALSE(target->IsPseudoClassSet("active"));
        EXPECT_EQ(view.list.selected(), 1);
    }
    document->SetInnerRML("<button id='target' class='dialog_row' data-key='0'>Select</button><p id='other'>Other</p>");
    EXPECT_FALSE(select_dialog_view_clicked_row(document->GetElementById("other"), view, workspace));
    workspace.open_tab("other", "Other", WorkspaceTabKind::generic);
    const auto rejected = select_dialog_view_clicked_row(document->GetElementById("target"), view, workspace);
    ASSERT_TRUE(rejected);
    EXPECT_FALSE(*rejected);
    EXPECT_EQ(view.list.selected(), 1);
}

TEST_F(ClientBrowserWorkspace, OwnerQueriesFilterActualTileRowsAndTrackOutputDirtiness)
{
    KernelServiceScope kernel;
    auto* tileset = nw::kernel::tilesets().load("ttr01");
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(tileset, nullptr);
    ASSERT_NE(area, nullptr);
    area->tileset = tileset;
    area->tileset_resref = nw::Resref{"ttr01"};
    area->width = area->height = 1;
    area->tiles.resize(1);
    AreaTileEditorState editor;
    ASSERT_TRUE(reset_area_tile_editor(editor, area->handle()));
    std::string markup;
    append_area_tile_palette_markup(markup, editor);
    document->SetInnerRML("<div id='object_workbench' class='object_workbench' style='width:600px;height:600px;'>" + markup + "</div><input id='output_filter' type='text'/>");
    context->Update();
    auto* search = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("area_tile_palette_search"));
    ASSERT_NE(search, nullptr);
    search->SetValue("no matching tile query");
    refresh_area_tile_palette_query(document, editor, area->handle(), false, AreaTilePointerModifier::none);
    EXPECT_TRUE(editor.query.empty());
    refresh_area_tile_palette_query(document, editor, area->handle(), true, AreaTilePointerModifier::none);
    EXPECT_EQ(editor.query, "no matching tile query");
    EXPECT_TRUE(editor.palette.matches.empty());
    EXPECT_EQ(editor.list.selected(), -1);
    auto* rows = document->GetElementById("area_tile_palette_rows");
    ASSERT_NE(rows, nullptr);
    const auto unchanged = rows->GetInnerRML();
    refresh_area_tile_palette_query(document, editor, area->handle(), true, AreaTilePointerModifier::none);
    EXPECT_EQ(rows->GetInnerRML(), unchanged);
    search->SetValue("");
    refresh_area_tile_palette_query(document, editor, area->handle(), true, AreaTilePointerModifier::none);
    EXPECT_FALSE(editor.palette.matches.empty());
    ShellController shell;
    ShellViewState shell_view;
    shell.output_dirty = false;
    refresh_output_filter(document, shell_view, shell);
    EXPECT_FALSE(shell.output_dirty);
    auto* output = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("output_filter"));
    ASSERT_NE(output, nullptr);
    output->SetValue("warning β");
    refresh_output_filter(document, shell_view, shell);
    EXPECT_EQ(shell_view.last_output_filter, "warning β");
    EXPECT_TRUE(shell.output_dirty);
    shell.output_dirty = false;
    refresh_output_filter(document, shell_view, shell);
    EXPECT_FALSE(shell.output_dirty);
    refresh_output_filter(nullptr, shell_view, shell);
    EXPECT_TRUE(shell_view.last_output_filter.empty());
    EXPECT_TRUE(shell.output_dirty);
}

TEST_F(ClientBrowserWorkspace, ReceivedTilePanelRendersAndNavigatesWithoutNativeArea)
{
    KernelServiceScope kernel;
    auto* tileset = nw::kernel::tilesets().load("ttr01");
    ASSERT_NE(tileset, nullptr);
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    const auto handle = area->handle();
    nw::kernel::objects().destroy(handle);
    ASSERT_FALSE(nw::kernel::objects().valid(handle));
    const auto count = nw::kernel::objects().object_count();
    const std::array<nw::AreaTile, 1> cells{{{.id = 0, .height = 2, .mainlight1 = 3}}};
    const AreaTileGridSource source{handle, 1, 1, cells, tileset, "ttr01"};
    AreaTileEditorState editor;
    ASSERT_TRUE(rebuild_area_tile_palette(editor, source));
    editor.selection = {handle, {0}, 0, UINT32_MAX};
    std::string markup;
    append_area_tile_palette_markup(markup, editor);
    document->SetInnerRML("<div style='position:absolute;width:600px;height:600px;'>" + markup + "</div>");
    context->Update();
    ASSERT_TRUE(sync_area_tile_palette_window(document, editor, source, true, AreaTilePointerModifier::none, true));
    context->Update();
    auto* info = document->GetElementById("area_tile_selection_info");
    ASSERT_NE(info, nullptr);
    EXPECT_TRUE(info->IsClassSet("visible"));
    EXPECT_NE(info->GetInnerRML().find("Height 2"), Rml::String::npos);
    Rml::ElementList fields;
    document->GetElementsByClassName(fields, "area_tile_light_field");
    ASSERT_EQ(fields.size(), 4u);
    auto light = capture_area_tile_light_click(fields.front(), editor);
    ASSERT_TRUE(light);
    AreaTileEditBatch edits;
    EXPECT_EQ(prepare_area_tile_light_click(*light, editor, source, true, edits),
        AreaTileLightClickEffect::presentation_changed);
    EXPECT_TRUE(edits.rows.empty());
    EXPECT_EQ(editor.light_editor_slot, AreaTileLightSlot::main1);
    sync_area_tile_selection_info(document, editor, source);
    Rml::ElementList choices;
    document->GetElementsByClassName(choices, "area_tile_light_choice");
    ASSERT_EQ(choices.size(), 32u);
    auto color = capture_area_tile_light_click(choices.back(), editor);
    ASSERT_TRUE(color);
    auto disabled = *color;
    EXPECT_EQ(prepare_area_tile_light_click(disabled, editor, source, false, edits),
        AreaTileLightClickEffect::unavailable);
    EXPECT_TRUE(edits.rows.empty());
    auto stale_color = *color;
    ++stale_color.source_tile_index;
    EXPECT_EQ(prepare_area_tile_light_click(stale_color, editor, source, true, edits),
        AreaTileLightClickEffect::none);
    auto stale_epoch = *color;
    ++stale_epoch.mutation_epoch;
    EXPECT_EQ(prepare_area_tile_light_click(stale_epoch, editor, source, true, edits),
        AreaTileLightClickEffect::none);
    EXPECT_EQ(prepare_area_tile_light_click(*color, editor, source, true, edits),
        AreaTileLightClickEffect::value_changed);
    ASSERT_EQ(edits.rows.size(), 1u);
    EXPECT_EQ(edits.rows[0].before.mainlight1, 3u);
    EXPECT_EQ(edits.rows[0].after.mainlight1, 31u);
    EXPECT_EQ(edits.area, handle);
    EXPECT_EQ(cells[0].mainlight1, 3u);
    EXPECT_EQ(editor.selection.source_tile_index, 0u);
    EXPECT_EQ(editor.light_editor_slot, AreaTileLightSlot::main1);
    EXPECT_EQ(prepare_area_tile_light_click(*color, editor, source, true, edits),
        AreaTileLightClickEffect::none);
    EXPECT_TRUE(edits.rows.empty());
    Rml::ElementList rows;
    document->GetElementsByClassName(rows, "area_tile_palette_row");
    ASSERT_FALSE(rows.empty());
    auto click = capture_area_tile_palette_click(rows.front(), editor);
    ASSERT_TRUE(click);
    auto stale = *click;
    EXPECT_EQ(apply_area_tile_palette_click(stale, editor, handle, false), AreaTilePaletteClickEffect::none);
    auto native = *click;
    EXPECT_EQ(apply_area_tile_palette_click(native, editor, handle), AreaTilePaletteClickEffect::none);
    EXPECT_EQ(apply_area_tile_palette_click(*click, editor, handle, true), AreaTilePaletteClickEffect::folder_changed);
    EXPECT_EQ(nw::kernel::objects().object_count(), count);
}

TEST_F(ClientBrowserWorkspace, NativeTilePaletteUsesCurrentFolderAndRejectsStaleRowsAfterRelease)
{
    KernelServiceScope kernel;
    auto* tileset = nw::kernel::tilesets().load("ttr01");
    ASSERT_NE(tileset, nullptr);
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->tileset = tileset;
    area->tileset_resref = nw::Resref{"ttr01"};
    area->width = area->height = 1;
    area->tiles.resize(1);
    AreaTileEditorState editor;
    ASSERT_TRUE(reset_area_tile_editor(editor, area->handle()));
    const auto render = [&] {
        std::string markup;
        append_area_tile_palette_markup(markup, editor);
        document->SetInnerRML("<div id='object_workbench' class='object_workbench' style='position:absolute;width:600px;height:600px;'>" + markup + "</div>");
        context->Update();
        ASSERT_TRUE(sync_area_tile_palette_window(document, editor, area->handle(), true, AreaTilePointerModifier::none, true));
        context->Update();
    };
    render();
    Rml::ElementList rows;
    document->GetElementsByClassName(rows, "area_tile_palette_row");
    ASSERT_FALSE(rows.empty());
    auto click = capture_area_tile_palette_click(rows.front(), editor);
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, AreaTilePaletteClickKind::folder);
    const auto folder = click->row;
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    ClientInputDispatchState dispatch;
    ASSERT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset, ClientRmlForwardPhase::before_native, context, nullptr, event).performed);
    document->SetInnerRML("<p>Replacement</p>");
    ASSERT_EQ(apply_area_tile_palette_click(*click, editor, area->handle()), AreaTilePaletteClickEffect::folder_changed);
    EXPECT_EQ(editor.palette.current_folder, folder);
    EXPECT_EQ(apply_area_tile_palette_click(*click, editor, area->handle()), AreaTilePaletteClickEffect::none);
    reset_area_tile_palette_folder_view(editor);
    render();
    rows.clear();
    document->GetElementsByClassName(rows, "area_tile_palette_row");
    const auto action = std::ranges::find_if(rows, [&](Rml::Element* row) {
        const auto key = row->GetAttribute<int>("data-key", -1);
        return key >= 0 && static_cast<size_t>(key) < editor.palette.rows.size()
            && editor.palette.rows[static_cast<size_t>(key)].kind == AreaTilePaletteRowKind::action;
    });
    ASSERT_NE(action, rows.end());
    const auto captured = capture_area_tile_palette_click(*action, editor);
    ASSERT_TRUE(captured);
    ASSERT_EQ(captured->kind, AreaTilePaletteClickKind::action);
    for (const int partition : {0, 1, 2, 3, 4}) {
        auto input = *captured;
        if (partition == 0) { ++input.resource_generation; }
        if (partition == 1) { input.folder = editor.palette.root_folder; }
        if (partition == 2) { input.query = "changed"; }
        if (partition == 3) { ++input.brush.value; }
        if (partition == 4) { input.row = UINT32_MAX; }
        EXPECT_EQ(apply_area_tile_palette_click(input, editor, area->handle()), AreaTilePaletteClickEffect::none);
        EXPECT_EQ(editor.selected_row, -1);
    }
    click = *captured;
    document->SetInnerRML("<p>Replacement</p>");
    EXPECT_EQ(apply_area_tile_palette_click(*click, editor, area->handle()), AreaTilePaletteClickEffect::selected);
    EXPECT_EQ(editor.selected_row, static_cast<int32_t>(captured->row));
    EXPECT_EQ(editor.group_orientation, 0);
    EXPECT_FALSE(editor.cursor_update_pending);
    document->SetInnerRML("<button id='area_tile_editor_back'>Back</button>");
    click = capture_area_tile_palette_click(document->GetElementById("area_tile_editor_back"), editor);
    ASSERT_TRUE(click);
    EXPECT_EQ(apply_area_tile_palette_click(*click, editor, area->handle()), AreaTilePaletteClickEffect::folder_changed);
    click = capture_area_tile_palette_click(document->GetElementById("area_tile_editor_back"), editor);
    ASSERT_TRUE(click);
    EXPECT_EQ(apply_area_tile_palette_click(*click, editor, area->handle()), AreaTilePaletteClickEffect::unavailable);
    EXPECT_EQ(editor.feedback, "Tile palette navigation is unavailable");
    for (const char* key : {"", "-1", "0tail", "2147483648"}) {
        document->SetInnerRML("<button id='target' class='area_tile_palette_row' data-key='" + std::string{key} + "'>Select</button>");
        click = capture_area_tile_palette_click(document->GetElementById("target"), editor);
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, AreaTilePaletteClickKind::none);
        EXPECT_EQ(apply_area_tile_palette_click(*click, editor, area->handle()), AreaTilePaletteClickEffect::none);
    }
    for (const auto& [name, expected] : std::array{
             std::pair{"properties", AreaWorkspaceSurface::properties},
             std::pair{"objects", AreaWorkspaceSurface::objects},
             std::pair{"tiles", AreaWorkspaceSurface::tiles}}) {
        document->SetInnerRML("<button id='target' class='area_workspace_tab' data-area-surface='" + std::string{name} + "'>Surface</button>");
        const auto request = capture_area_workspace_surface_click(document->GetElementById("target"));
        ASSERT_TRUE(request);
        EXPECT_EQ(request->surface, expected);
    }
    document->SetInnerRML("<button id='target' class='area_workspace_tab' data-area-surface='unknown'>Surface</button>");
    const auto request = capture_area_workspace_surface_click(document->GetElementById("target"));
    ASSERT_TRUE(request);
    EXPECT_FALSE(request->surface);
    EXPECT_FALSE(capture_area_workspace_surface_click(nullptr));
}

TEST_F(ClientBrowserWorkspace, HiddenRowsDoNotClaimThePointer)
{
    auto* list = document->GetElementById("recent_list");
    ASSERT_NE(list, nullptr);
    list->SetInnerRML(area_rows_markup(std::array{LoadedAreaEntry{.name = "Start", .resref = "start"}}));
    context->Update();
    auto* item = list->GetChild(0)->GetChild(0);
    ASSERT_NE(item, nullptr);
    const Rml::Vector2f point{item->GetAbsoluteLeft() + 4, item->GetAbsoluteTop() + 4};
    EXPECT_EQ(find_recent_item_at(list, point), item);
    list->SetProperty("display", "none");
    context->Update();
    EXPECT_EQ(recent_item_at_point(document, point), nullptr);
    EXPECT_EQ(find_recent_item_at(list, point), nullptr);
}

TEST_F(ClientBrowserWorkspace, RebuildRetainsTheSelectedIndexAndItsHighlight)
{
    BrowserViewState browser;
    // Synthetic flat rows isolate the existing index/highlight state transition.
    browser.project_rows.push_back({ProjectTreeNode{.id = "selected", .label = "Selected"}});
    ASSERT_TRUE(render_project_tree_window(document, browser, true));
    set_recent_selected(document, browser, 0);
    auto* list = document->GetElementById("recent_list");
    ASSERT_NE(list, nullptr);
    ASSERT_TRUE(list->GetChild(0)->GetChild(0)->IsClassSet("selected"));
    ASSERT_TRUE(render_project_tree_window(document, browser, true));
    EXPECT_EQ(browser.selected_recent_index, 0);
    EXPECT_TRUE(list->GetChild(0)->GetChild(0)->IsClassSet("selected"));
}

TEST_F(ClientBrowserWorkspace, VisibleProjectResourceAndAreaRowsRelabelWithoutChangingIdentity)
{
    BrowserViewState browser;
    browser.project_rows.push_back({ProjectTreeNode{
        .id = "item:armor.uti", .label = "Old name", .relative_path = "armor.uti", .resource_type = "item", .kind = ProjectTreeNodeKind::resource}});
    browser.project_rows.push_back({ProjectTreeNode{
        .id = "area:shared/areas/start", .label = "Old area", .relative_path = "shared/areas/start.are.json", .resource_type = "area", .kind = ProjectTreeNodeKind::area}});
    ASSERT_TRUE(render_project_tree_window(document, browser, true));
    EXPECT_FALSE(update_visible_project_tree_label(browser, "other.uti", "Ignored"));
    EXPECT_TRUE(update_visible_project_tree_label(browser, "armor.uti", "New <name>"));
    EXPECT_FALSE(update_visible_project_tree_label(browser, "armor.uti", "New <name>"));
    EXPECT_TRUE(update_visible_project_tree_label(
        browser, "shared/areas/start.are.json", "New <area>"));
    EXPECT_FALSE(update_visible_project_tree_label(
        browser, "shared/areas/start.are.json", "New <area>"));
    EXPECT_EQ(browser.project_rows[0].node.id, "item:armor.uti");
    EXPECT_EQ(browser.project_rows[1].node.id, "area:shared/areas/start");
    ASSERT_TRUE(render_project_tree_window(document, browser, true));
    auto* list = document->GetElementById("recent_list");
    ASSERT_NE(list, nullptr);
    EXPECT_NE(list->GetInnerRML().find("New &lt;name&gt;"), std::string::npos);
    EXPECT_NE(list->GetInnerRML().find("New &lt;area&gt;"), std::string::npos);
}

TEST(ClientShellLogCapture, SdkMessagesOwnTextKeepBoundedOrderAndRemoveTheCallback)
{
    const auto previous_verbosity = loguru::g_stderr_verbosity;
    loguru::g_stderr_verbosity = loguru::Verbosity_ERROR;
    const auto restore = create_scope_exit([&] { loguru::g_stderr_verbosity = previous_verbosity; });
    {
        LoguruOutputCapture capture;
        std::string text = "owned β";
        LOG_F(INFO, "{}", text);
        text = "replacement";
        LOG_F(WARNING, "captured warning");
        LOG_F(ERROR, "captured error");
        LOG_F(1, "excluded verbose row");
        auto rows = capture.drain();
        ASSERT_EQ(rows.size(), 3u);
        EXPECT_EQ(rows[0].channel, "info");
        EXPECT_TRUE(rows[0].message.ends_with("owned β"));
        EXPECT_EQ(rows[1].channel, "warn");
        EXPECT_TRUE(rows[1].message.ends_with("captured warning"));
        EXPECT_EQ(rows[2].channel, "error");
        EXPECT_TRUE(rows[2].message.ends_with("captured error"));
        EXPECT_TRUE(capture.drain().empty());
        for (int i = 0; i < 520; ++i) {
            LOG_F(INFO, "capture-row-{}", i);
        }
        rows = capture.drain();
        ASSERT_EQ(rows.size(), 512u);
        for (size_t i = 0; i < rows.size(); ++i) {
            EXPECT_EQ(rows[i].channel, "info");
            EXPECT_TRUE(rows[i].message.ends_with("capture-row-" + std::to_string(i + 8)));
        }
        std::thread worker{[] {
            for (int i = 0; i < 32; ++i) {
                LOG_F(INFO, "worker-row-{}", i);
            }
        }};
        worker.join();
        rows = capture.drain();
        ASSERT_EQ(rows.size(), 32u);
        for (size_t i = 0; i < rows.size(); ++i) {
            EXPECT_TRUE(rows[i].message.ends_with("worker-row-" + std::to_string(i)));
        }
        ShellController shell;
        LOG_F(INFO, "shell transfer");
        flush_shell_log_capture(capture, shell);
        ASSERT_EQ(shell.output_lines.size(), 1u);
        EXPECT_EQ(shell.output_lines.front().first, "info");
        EXPECT_TRUE(shell.output_lines.front().second.ends_with("shell transfer"));
        EXPECT_TRUE(capture.drain().empty());
    }
    LOG_F(INFO, "after capture removal");
    LoguruOutputCapture fresh;
    EXPECT_TRUE(fresh.drain().empty());
    LOG_F(INFO, "fresh owner");
    const auto rows = fresh.drain();
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_TRUE(rows.front().message.ends_with("fresh owner"));
    RecordProperty("captured_log_row_bytes", sizeof(CapturedLogLine));
}

class ClientShellView : public ClientBrowserWorkspace {
protected:
    void show_editor(AreaWorkspaceSurface surface = AreaWorkspaceSurface::properties,
        WorkspaceTabKind kind = WorkspaceTabKind::area, nw::ObjectType type = nw::ObjectType::invalid)
    {
        WorkspaceState workspace;
        ToolsetBackend backend;
        ObjectWorkbenchViewState workbench;
        workbench.object_details.object.type = type;
        workspace.open_tab("editor", "Editor", kind);
        std::string markup;
        append_workspace_document_markup(markup, *workspace.active_tab(), workspace,
            backend, workbench, surface, AreaTileEditorState{}, DialogViewState{}, nw::ObjectHandle{});
        document->GetElementById("workspace_content")->SetInnerRML(markup);
    }
};

TEST_F(ClientShellView, EditorDividerResizesAtDisplayScaleAndHidePreservesControls)
{
    ShellController shell;
    shell.set_showing_areas(true);
    for (const float scale : {1.0f, 1.5f, 2.0f}) {
        SCOPED_TRACE(scale);
        shell.docks.set_size_px(DockRegion::right, 0);
        context->SetDensityIndependentPixelRatio(scale);
        context->SetDimensions({static_cast<int>(1600 * scale), static_cast<int>(900 * scale)});
        show_editor();
        apply_shell_layout(document, shell, {});
        context->Update();
        auto* panel = document->GetElementById("object_workbench");
        auto* divider = document->GetElementById("right_dock_resize_grabber");
        auto* viewport = document->GetElementById("workspace_viewer_viewport");
        ASSERT_NE(panel, nullptr);
        ASSERT_NE(divider, nullptr);
        ASSERT_NE(viewport, nullptr);
        EXPECT_NEAR(panel->GetOffsetWidth(), 440 * scale, 1.0f);
        panel->SetInnerRML("<input id='draft' type='text' value='Unsaved text' />");
        auto* draft = document->GetElementById("draft");
        ASSERT_NE(draft, nullptr);
        context->Update();

        ShellViewState view;
        SDL_MouseButtonEvent button{};
        button.button = SDL_BUTTON_LEFT;
        button.x = divider->GetAbsoluteLeft() + 3 * scale;
        button.y = divider->GetAbsoluteTop() + 20 * scale;
        ASSERT_TRUE(begin_right_dock_resize(context, nullptr, document, view, shell, button));
        SDL_MouseMotionEvent motion{};
        motion.x = button.x - 100 * scale;
        EXPECT_TRUE(update_right_dock_resize(document, view, shell, nullptr, motion, {}));
        context->Update();
        EXPECT_EQ(shell.docks.pane(DockRegion::right).size_px, 540);
        EXPECT_NEAR(panel->GetOffsetWidth(), 540 * scale, 1.0f);
        EXPECT_TRUE(end_right_dock_resize(view));
        EXPECT_FALSE(end_right_dock_resize(view));
        const auto viewport_width = viewport->GetOffsetWidth();

        draft->Focus();
        shell.set_object_editor_visible(false);
        EXPECT_TRUE(sync_object_editor_visibility(document, shell, {}));
        context->Update();
        EXPECT_FALSE(panel->IsVisible());
        EXPECT_FALSE(divider->IsVisible());
        EXPECT_NE(context->GetFocusElement(), draft);
        EXPECT_EQ(document->GetElementById("object_editor_toggle"), nullptr);
        EXPECT_GT(viewport->GetOffsetWidth(), viewport_width + 500 * scale);
        EXPECT_FALSE(begin_right_dock_resize(context, nullptr, document, view, shell, button));
        shell.set_object_editor_visible(true);
        EXPECT_TRUE(sync_object_editor_visibility(document, shell, {}));
        context->Update();
        EXPECT_EQ(document->GetElementById("draft"), draft);
        EXPECT_EQ(rmlui_dynamic_cast<Rml::ElementFormControl*>(draft)->GetValue(), "Unsaved text");
        EXPECT_NEAR(panel->GetOffsetWidth(), 540 * scale, 1.0f);
        EXPECT_NEAR(viewport->GetOffsetWidth(), viewport_width, 1.0f);
    }
}

TEST_F(ClientShellView, EditorLayoutSurvivesRefreshAndLeavesDataOnlyEditorsVisible)
{
    ShellController shell;
    context->SetDimensions({1600, 900});
    shell.docks.set_size_px(DockRegion::right, 580);
    shell.docks.set_visible(DockRegion::right, false);
    for (const auto surface : {AreaWorkspaceSurface::properties, AreaWorkspaceSurface::objects, AreaWorkspaceSurface::tiles}) {
        show_editor(surface);
        apply_shell_layout(document, shell, {});
        context->Update();
        auto* divider = document->GetElementById("right_dock_resize_grabber");
        ASSERT_NE(divider, nullptr);
        auto* panel = divider->GetNextSibling();
        ASSERT_NE(panel, nullptr);
        EXPECT_FALSE(panel->IsVisible());
        shell.set_object_editor_visible(true);
        EXPECT_TRUE(sync_object_editor_visibility(document, shell, {}));
        context->Update();
        EXPECT_NEAR(panel->GetOffsetWidth(), 580, 1.0f);
        apply_shell_layout(document, shell, {true, false});
        context->Update();
        EXPECT_FALSE(panel->IsVisible());
        EXPECT_FALSE(divider->IsVisible());
        apply_shell_layout(document, shell, {});
        context->Update();
        EXPECT_TRUE(panel->IsVisible());
        shell.set_object_editor_visible(false);
        EXPECT_TRUE(sync_object_editor_visibility(document, shell, {}));
    }
    for (const auto type : {nw::ObjectType::creature, nw::ObjectType::door, nw::ObjectType::placeable}) {
        SCOPED_TRACE(static_cast<int>(type));
        shell.docks.set_size_px(DockRegion::right, 0);
        shell.docks.set_visible(DockRegion::right, true);
        show_editor(AreaWorkspaceSurface::properties, WorkspaceTabKind::preview, type);
        apply_shell_layout(document, shell, {});
        context->Update();
        auto* panel = document->GetElementById("object_workbench");
        ASSERT_NE(panel, nullptr);
        EXPECT_NEAR(panel->GetOffsetWidth(), 440, 1.0f);
        apply_right_dock_width(document, shell, 580, {});
        context->Update();
        EXPECT_NEAR(panel->GetOffsetWidth(), 580, 1.0f);
        shell.set_object_editor_visible(false);
        EXPECT_TRUE(sync_object_editor_visibility(document, shell, {}));
        context->Update();
        EXPECT_FALSE(panel->IsVisible());
    }
    for (const auto type : {nw::ObjectType::sound, nw::ObjectType::item}) {
        show_editor(AreaWorkspaceSurface::properties, WorkspaceTabKind::preview, type);
        apply_shell_layout(document, shell, {});
        context->Update();
        EXPECT_EQ(document->GetElementById("object_editor_toggle"), nullptr);
        EXPECT_EQ(document->GetElementById("right_dock_resize_grabber"), nullptr);
        auto* panel = document->GetElementById("object_workbench");
        ASSERT_NE(panel, nullptr);
        EXPECT_TRUE(panel->IsVisible());
        EXPECT_GT(panel->GetOffsetWidth(), 1500);
        shell.set_object_editor_visible(false);
        EXPECT_FALSE(sync_object_editor_visibility(document, shell, {}));
        EXPECT_FALSE(shell.docks.pane(DockRegion::right).visible);
    }
}

TEST_F(ClientShellView, EditorResizeClampsAndCancelsInvalidOrStaleDrags)
{
    ShellController shell;
    shell.set_showing_areas(true);
    context->SetDimensions({1600, 900});
    show_editor();
    apply_shell_layout(document, shell, {});
    context->Update();
    ShellViewState view;
    view.right_dock_resizing = true;
    view.right_dock_resize_start_x = 500;
    view.right_dock_resize_start_width_px = 440;
    SDL_MouseMotionEvent motion{};
    motion.x = -2000000000.0f;
    EXPECT_TRUE(update_right_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_EQ(shell.docks.pane(DockRegion::right).size_px, 960);
    motion.x = 2000000000.0f;
    EXPECT_TRUE(update_right_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_EQ(shell.docks.pane(DockRegion::right).size_px, 320);
    motion.x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_TRUE(update_right_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_FALSE(view.right_dock_resizing);
    EXPECT_EQ(shell.docks.pane(DockRegion::right).size_px, 320);

    shell.docks.set_size_px(DockRegion::right, 580);
    context->SetDimensions({720, 700});
    apply_shell_layout(document, shell, {});
    context->Update();
    EXPECT_LE(document->GetElementById("object_workbench")->GetOffsetWidth(), 100);
    EXPECT_GE(document->GetElementById("workspace_viewer_viewport")->GetOffsetWidth(), 240);
    context->SetDimensions({1600, 900});
    apply_shell_layout(document, shell, {});
    context->Update();
    EXPECT_NEAR(document->GetElementById("object_workbench")->GetOffsetWidth(), 580, 1.0f);

    view.right_dock_resizing = true;
    document->GetElementById("workspace_content")->SetInnerRML("");
    motion.x = 400;
    EXPECT_TRUE(update_right_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_FALSE(view.right_dock_resizing);
    EXPECT_EQ(shell.docks.pane(DockRegion::right).size_px, 580);
}

TEST_F(ClientShellView, EditorCommandUsesSharedVisibilityForPaletteShortcutAndTerminal)
{
    ShellController shell;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    const auto commands = backend.list_commands("Toggle Object Editor");
    const auto spec = std::ranges::find(commands, "rollnw.client.object_editor.toggle", &CommandSpec::id);
    ASSERT_NE(spec, commands.end());
    EXPECT_EQ(spec->default_binding, "Ctrl+Shift+E");
    show_editor();
    apply_shell_layout(document, shell, {});
    context->Update();
    auto* panel = document->GetElementById("object_workbench");
    ASSERT_NE(panel, nullptr);
    panel->SetInnerRML("<input id='draft' type='text' value='Unsaved text' />");
    auto* draft = document->GetElementById("draft");
    ASSERT_NE(draft, nullptr);
    for (const auto command_source : {CommandSource::palette, CommandSource::shortcut, CommandSource::terminal}) {
        CommandContext command{.source = command_source, .workspace = &workspace};
        const auto execute = [&] {
            return command_source == CommandSource::terminal
                ? backend.console_execute("editor.toggle", command)
                : backend.execute_command("rollnw.client.object_editor.toggle", {}, command);
        };
        ASSERT_TRUE(execute().ok());
        EXPECT_FALSE(shell.docks.pane(DockRegion::right).visible);
        ASSERT_TRUE(sync_object_editor_visibility(document, shell, {}));
        EXPECT_FALSE(sync_object_editor_visibility(document, shell, {}));
        context->Update();
        EXPECT_FALSE(panel->IsVisible());
        ASSERT_TRUE(execute().ok());
        ASSERT_TRUE(sync_object_editor_visibility(document, shell, {}));
        context->Update();
        EXPECT_TRUE(panel->IsVisible());
        EXPECT_EQ(document->GetElementById("draft"), draft);
        EXPECT_EQ(rmlui_dynamic_cast<Rml::ElementFormControl*>(draft)->GetValue(), "Unsaved text");
        EXPECT_EQ(workspace.undo_count(), 0);
    }
    backend.bind(nullptr, nullptr, &workspace);
    EXPECT_EQ(backend.execute_command("rollnw.client.object_editor.toggle", {}, {}).status, CommandStatus::failed);
}

TEST_F(ClientShellView, LeftDockToggleHidesAndRestoresSidebarWithoutLosingState)
{
    ShellController shell;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });

    const std::array shortcut_in{EditorShortcutInput{SDLK_B, SDL_KMOD_CTRL, false}};
    std::array<EditorShortcutAction, 1> shortcut_out{};
    ASSERT_TRUE(resolve_editor_shortcut_actions(shortcut_in, shortcut_out));
    EXPECT_EQ(shortcut_out[0], EditorShortcutAction::left_dock_toggle);

    shell.set_showing_project_tree(true);
    apply_shell_layout(document, shell, {});
    context->Update();
    auto* panel = document->GetElementById("panel");
    auto* search = document->GetElementById("recent_search");
    ASSERT_NE(panel, nullptr);
    ASSERT_NE(search, nullptr);
    EXPECT_TRUE(panel->IsVisible());
    search->Focus();
    EXPECT_EQ(context->GetFocusElement(), search);

    CommandContext command{.source = CommandSource::shortcut, .workspace = &workspace};
    ASSERT_TRUE(backend.execute_command("rollnw.client.dock.toggle", {"left"}, command).ok());
    EXPECT_FALSE(shell.left_dock_visible());
    EXPECT_TRUE(shell.showing_project_tree);
    apply_shell_layout(document, shell, {});
    context->Update();
    EXPECT_FALSE(panel->IsVisible());
    EXPECT_NE(context->GetFocusElement(), search);

    ASSERT_TRUE(backend.console_execute("dock.toggle left", {.source = CommandSource::terminal, .workspace = &workspace}).ok());
    EXPECT_TRUE(shell.left_dock_visible());
    apply_shell_layout(document, shell, {});
    context->Update();
    EXPECT_TRUE(panel->IsVisible());
}

TEST_F(ClientShellView, ModulePropertiesDefaultHiddenAndShareResizeWithoutChangingAreaVisibility)
{
    KernelServiceScope services;
    ShellController shell;
    WorkspaceState workspace;
    RmlSmallsBridge bridge;
    ToolsetBackend backend;
    backend.bind(&bridge, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    EXPECT_EQ(backend.execute_command("toolset.module_properties", {}, {}).status, CommandStatus::rejected);
    const auto cleanup = create_scope_exit([&] { backend.disconnect_workspace(); });
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    ASSERT_TRUE(import_module_project("test_data/user/modules/DockerDemo.mod", project).ok);
    ASSERT_EQ(backend.open_recent_workspace({"demo", nw::path_to_string(std::filesystem::absolute(project))}, ROLLNW_TEST_CLIENT_EXECUTABLE, {}).status, CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_EQ(workspace.active_tab()->kind, WorkspaceTabKind::home);
    BrowserViewState browser;
    ObjectWorkbenchViewState workbench;
    // Layout fixture only; real server field/panel composition is checked above.
    workbench.object_details.object = nw::ObjectHandle{nw::ObjectID{40002}, nw::ObjectType::module, 3};
    workbench.object_details.external = true;
    const auto show_module = [&] {
        std::string markup;
        EXPECT_TRUE(append_workspace_home_start_markup(markup, browser, backend, {}, "test version"));
        append_workspace_object_workbench_markup(markup, workspace, backend, workbench,
            AreaWorkspaceSurface::properties, nw::ObjectHandle{});
        markup += "</div>";
        document->GetElementById("workspace_content")->SetInnerRML(markup);
        apply_shell_layout(document, shell, {});
        context->Update();
    };
    constexpr float scale = 1.5f;
    context->SetDensityIndependentPixelRatio(scale);
    context->SetDimensions({2400, 1350});
    show_module();
    auto* panel = document->GetElementById("object_workbench");
    auto* divider = document->GetElementById("right_dock_resize_grabber");
    auto* home = document->GetElementById("workspace_home");
    ASSERT_NE(panel, nullptr);
    ASSERT_NE(divider, nullptr);
    ASSERT_NE(home, nullptr);
    EXPECT_FALSE(panel->IsVisible());
    EXPECT_FALSE(divider->IsVisible());
    EXPECT_FALSE(shell.docks.module_properties_visible);
    EXPECT_TRUE(shell.docks.pane(DockRegion::right).visible);
    const float full_width = home->GetOffsetWidth();
    auto* search = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("home_area_search"));
    ASSERT_NE(search, nullptr);
    search->SetValue("Keep this filter");

    ASSERT_TRUE(backend.console_execute("editor.toggle", {}).ok());
    ASSERT_TRUE(sync_object_editor_visibility(document, shell, {}));
    context->Update();
    EXPECT_TRUE(panel->IsVisible());
    EXPECT_TRUE(divider->IsVisible());
    EXPECT_NEAR(panel->GetOffsetWidth(), 440 * scale, 1.0f);
    EXPECT_LT(home->GetOffsetWidth(), full_width - 400 * scale);
    shell.set_object_editor_visible(false);
    ASSERT_TRUE(sync_object_editor_visibility(document, shell, {}));
    context->Update();
    EXPECT_TRUE(panel->IsVisible());

    ShellViewState view;
    SDL_MouseButtonEvent button{};
    button.button = SDL_BUTTON_LEFT;
    button.x = divider->GetAbsoluteLeft() + 3 * scale;
    button.y = divider->GetAbsoluteTop() + 20 * scale;
    ASSERT_TRUE(begin_right_dock_resize(context, nullptr, document, view, shell, button));
    SDL_MouseMotionEvent motion{};
    motion.x = button.x - 140 * scale;
    ASSERT_TRUE(update_right_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_TRUE(end_right_dock_resize(view));
    context->Update();
    EXPECT_EQ(shell.docks.pane(DockRegion::right).size_px, 580);
    EXPECT_NEAR(panel->GetOffsetWidth(), 580 * scale, 1.0f);
    panel->SetInnerRML("<input id='module_draft' type='text' value='Unsaved module edit' />");
    auto* draft = document->GetElementById("module_draft");
    ASSERT_NE(draft, nullptr);
    context->Update();
    draft->Focus();
    ASSERT_TRUE(backend.execute_command("rollnw.client.object_editor.toggle", {}, {.source = CommandSource::shortcut}).ok());
    ASSERT_TRUE(sync_object_editor_visibility(document, shell, {}));
    context->Update();
    EXPECT_FALSE(panel->IsVisible());
    EXPECT_NE(context->GetFocusElement(), draft);
    EXPECT_NEAR(home->GetOffsetWidth(), full_width, 1.0f);
    EXPECT_EQ(document->GetElementById("home_area_search"), search);
    EXPECT_EQ(search->GetValue(), "Keep this filter");
    ASSERT_TRUE(backend.execute_command("rollnw.client.object_editor.toggle", {}, {.source = CommandSource::palette}).ok());
    ASSERT_TRUE(sync_object_editor_visibility(document, shell, {}));
    context->Update();
    EXPECT_EQ(document->GetElementById("module_draft"), draft);
    EXPECT_EQ(rmlui_dynamic_cast<Rml::ElementFormControl*>(draft)->GetValue(), "Unsaved module edit");
    EXPECT_NEAR(panel->GetOffsetWidth(), 580 * scale, 1.0f);

    ASSERT_TRUE(backend.console_execute("editor.toggle", {}).ok());
    ASSERT_TRUE(sync_object_editor_visibility(document, shell, {}));
    ASSERT_TRUE(workspace.set_active_tab("area"));
    show_editor();
    apply_shell_layout(document, shell, {});
    context->Update();
    EXPECT_FALSE(document->GetElementById("object_workbench")->IsVisible());
    ASSERT_TRUE(backend.console_execute("editor.toggle", {}).ok());
    ASSERT_TRUE(sync_object_editor_visibility(document, shell, {}));
    context->Update();
    EXPECT_TRUE(document->GetElementById("object_workbench")->IsVisible());
    EXPECT_FALSE(shell.docks.module_properties_visible);
    ASSERT_TRUE(workspace.set_active_tab("home"));
    show_module();
    EXPECT_FALSE(document->GetElementById("object_workbench")->IsVisible());
    ASSERT_TRUE(workspace.set_active_tab("area"));
    ASSERT_TRUE(backend.execute_command("toolset.module_properties", {}, {}).ok());
    EXPECT_EQ(workspace.active_tab()->kind, WorkspaceTabKind::home);
    show_module();
    EXPECT_TRUE(document->GetElementById("object_workbench")->IsVisible());
    EXPECT_NEAR(document->GetElementById("object_workbench")->GetOffsetWidth(), 580 * scale, 1.0f);
    EXPECT_TRUE(shell.docks.pane(DockRegion::right).visible);
    EXPECT_TRUE(shell.docks.module_properties_visible);
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientShellView, NativeShellClicksConsumeOnceAndOutputKeysUseOwnedUtf8Text)
{
    KernelServiceScope services;
    ShellController shell;
    ShellViewState view;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    shell.set_output_panel_visible(true);
    refresh_bottom_dock_view(document, shell, {});
    shell.append_output("info", "alpha β");
    refresh_output_view(document, view, shell);
    context->Update();
    auto* toggle = document->GetElementById("output_info");
    ASSERT_NE(toggle, nullptr);
    ASSERT_TRUE(toggle->IsVisible(true));
    context->ProcessMouseMove(static_cast<int>(toggle->GetAbsoluteLeft() + toggle->GetClientWidth() / 2),
        static_cast<int>(toggle->GetAbsoluteTop() + toggle->GetClientHeight() / 2), 0);
    context->ProcessMouseButtonDown(0, 0);
    ASSERT_TRUE(toggle->IsPseudoClassSet("active"));
    auto click = capture_shell_ui_click(toggle);
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, ShellUiClickKind::output_channel);
    const bool before = shell.output_channel_visible("info");
    auto command = take_shell_ui_click_command(*click);
    ASSERT_TRUE(command);
    CommandContext command_context{.active_tab_id = workspace.active_tab_id(), .source = CommandSource::widget, .workspace = &workspace};
    ASSERT_TRUE(backend.execute_command(std::move(*command), command_context).ok());
    EXPECT_NE(shell.output_channel_visible("info"), before);
    EXPECT_FALSE(take_shell_ui_click_command(*click));
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    ClientInputDispatchState dispatch{.native_handled = true};
    ASSERT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset,
        ClientRmlForwardPhase::after_native, context, nullptr, event)
            .performed);
    EXPECT_FALSE(toggle->IsPseudoClassSet("active"));
    EXPECT_FALSE(forward_client_input(dispatch, ClientRmlRecipient::toolset,
        ClientRmlForwardPhase::after_native, context, nullptr, event)
            .performed);
    EXPECT_NE(shell.output_channel_visible("info"), before);

    auto* dock = document->GetElementById("bottom_tab_terminal");
    ASSERT_NE(dock, nullptr);
    auto dock_click = capture_shell_ui_click(dock);
    ASSERT_TRUE(dock_click);
    ASSERT_EQ(dock_click->kind, ShellUiClickKind::dock);
    command = take_shell_ui_click_command(*dock_click);
    ASSERT_TRUE(command);
    ASSERT_TRUE(backend.execute_command(std::move(*command), command_context).ok());
    EXPECT_TRUE(shell.terminal_visible());
    EXPECT_FALSE(take_shell_ui_click_command(*dock_click));

    auto* new_resource = document->GetElementById("project_new_resource");
    ASSERT_NE(new_resource, nullptr);
    auto new_resource_click = capture_shell_ui_click(new_resource);
    ASSERT_TRUE(new_resource_click);
    EXPECT_EQ(new_resource_click->kind, ShellUiClickKind::new_resource);
    EXPECT_FALSE(take_shell_ui_click_command(*new_resource_click));
    EXPECT_FALSE(take_shell_ui_click_command(*new_resource_click));

    auto resource_result = backend.execute_command("resource.new", {}, command_context);
    ASSERT_TRUE(resource_result.prompt);
    ASSERT_TRUE(open_project_new_resource_menu(
        document, view, *resource_result.prompt));
    ASSERT_EQ(view.new_resource_actions.size(),
        blueprint_types().size() + 1);
    document->GetElementById("panel")->SetClass("project_mode", true);
    context->Update();
    auto* resource_menu = document->GetElementById(
        "project_new_resource_menu");
    ASSERT_NE(resource_menu, nullptr);
    EXPECT_TRUE(resource_menu->IsClassSet("active"));
    ASSERT_EQ(resource_menu->GetNumChildren(),
        blueprint_types().size() + 1);
    EXPECT_TRUE(project_new_resource_menu_contains(new_resource));
    EXPECT_TRUE(project_new_resource_menu_contains(
        resource_menu->GetChild(0)));
    EXPECT_FALSE(project_new_resource_menu_contains(nullptr));
    auto action_click = capture_shell_ui_click(resource_menu->GetChild(0));
    ASSERT_TRUE(action_click);
    EXPECT_EQ(action_click->kind,
        ShellUiClickKind::new_resource_action);
    auto action = take_project_new_resource_action(*action_click, view);
    ASSERT_TRUE(action);
    EXPECT_EQ(action->command_id, "area.new");
    EXPECT_TRUE(action->args.empty());
    EXPECT_FALSE(take_project_new_resource_action(*action_click, view));
    EXPECT_TRUE(close_project_new_resource_menu(document, view));
    EXPECT_TRUE(view.new_resource_actions.empty());
    EXPECT_FALSE(resource_menu->IsClassSet("active"));
    EXPECT_EQ(resource_menu->GetNumChildren(), 0u);
    EXPECT_FALSE(close_project_new_resource_menu(document, view));

    ASSERT_TRUE(open_project_new_resource_menu(
        document, view, *resource_result.prompt));
    resource_menu = document->GetElementById(
        "project_new_resource_menu");
    ASSERT_NE(resource_menu, nullptr);
    ASSERT_EQ(resource_menu->GetNumChildren(),
        blueprint_types().size() + 1);
    action_click = capture_shell_ui_click(resource_menu->GetChild(1));
    ASSERT_TRUE(action_click);
    action = take_project_new_resource_action(*action_click, view);
    ASSERT_TRUE(action);
    EXPECT_EQ(action->command_id, "blueprint.new");
    ASSERT_EQ(action->args.size(), 1u);
    EXPECT_EQ(action->args[0], nw::ResourceType::to_string(blueprint_types().front().resource_type));
    EXPECT_TRUE(close_project_new_resource_menu(document, view));

    ShellUiClick stale_action{ShellUiClickKind::new_resource_action, "0"};
    EXPECT_FALSE(take_project_new_resource_action(stale_action, view));
    CommandPrompt not_a_list;
    EXPECT_FALSE(open_project_new_resource_menu(
        document, view, not_a_list));

    dock->SetAttribute("data-widget", "");
    dock_click = capture_shell_ui_click(dock);
    ASSERT_TRUE(dock_click);
    EXPECT_FALSE(take_shell_ui_click_command(*dock_click));
    toggle->SetId("output_unknown");
    click = capture_shell_ui_click(toggle);
    ASSERT_TRUE(click);
    EXPECT_FALSE(take_shell_ui_click_command(*click));
    EXPECT_FALSE(capture_shell_ui_click(nullptr));

    shell.set_output_panel_visible(true);
    shell.toggle_output_channel("info");
    refresh_bottom_dock_view(document, shell, {});
    refresh_output_view(document, view, shell);
    context->Update();
    auto* output = document->GetElementById("output_list");
    ASSERT_NE(output, nullptr);
    ASSERT_TRUE(output->Focus());
    ASSERT_NE(view.output_selection.text.find("β"), std::string::npos);
    const auto full_text = view.output_selection.text;
    SDL_KeyboardEvent key{};
    key.key = SDLK_A;
    key.mod = SDL_KMOD_CTRL;
    auto result = handle_shell_output_key(key, context, view, shell);
    EXPECT_TRUE(result.handled);
    EXPECT_FALSE(result.clipboard);
    EXPECT_EQ(view.output_selection.anchor, 0u);
    EXPECT_EQ(view.output_selection.focus, full_text.size());
    key.key = SDLK_C;
    result = handle_shell_output_key(key, context, view, shell);
    ASSERT_TRUE(result.clipboard);
    EXPECT_EQ(*result.clipboard, full_text);
    view.output_selection.text = "replacement";
    EXPECT_EQ(*result.clipboard, full_text);
    key.repeat = true;
    EXPECT_FALSE(handle_shell_output_key(key, context, view, shell).handled);
    key.repeat = false;
    key.mod = SDL_KMOD_CTRL | SDL_KMOD_ALT;
    EXPECT_FALSE(handle_shell_output_key(key, context, view, shell).handled);
    key.mod = SDL_KMOD_GUI;
    view.output_selection.anchor = std::numeric_limits<size_t>::max();
    view.output_selection.focus = std::numeric_limits<size_t>::max();
    result = handle_shell_output_key(key, context, view, shell);
    EXPECT_TRUE(result.handled);
    EXPECT_FALSE(result.clipboard);
    output->SetProperty("display", "none");
    context->Update();
    EXPECT_FALSE(handle_shell_output_key(key, context, view, shell).handled);
    EXPECT_FALSE(handle_shell_output_key(key, nullptr, view, shell).handled);
}

TEST_F(ClientShellView, DockClampsAndPreviewLayoutRestoreTheEditor)
{
    ShellController shell;
    ShellViewState view;
    shell.set_showing_areas(true);
    shell.set_output_panel_visible(true);
    apply_left_dock_width(document, shell, nullptr, 100000, {});
    apply_bottom_dock_height(document, shell, nullptr, 100000, {});
    EXPECT_EQ(shell.docks.pane(DockRegion::left).size_px, 640);
    EXPECT_EQ(shell.docks.pane(DockRegion::bottom).size_px, 624);
    auto* workspace = document->GetElementById("workspace_shell");
    ASSERT_NE(workspace, nullptr);
    EXPECT_EQ(workspace->GetProperty("left")->ToString(), "640dp");
    EXPECT_EQ(workspace->GetProperty("bottom")->ToString(), "624dp");
    apply_shell_layout(document, shell, {true, true});
    EXPECT_TRUE(document->IsClassSet("play_preview_placement_pending"));
    EXPECT_EQ(workspace->GetProperty("left")->ToString(), "0dp");
    EXPECT_EQ(workspace->GetProperty("bottom")->ToString(), "0dp");
    apply_shell_layout(document, shell, {});
    EXPECT_FALSE(document->IsClassSet("play_preview_active"));
    EXPECT_EQ(workspace->GetProperty("left")->ToString(), "640dp");
    apply_left_dock_width(document, shell, nullptr, 1, {});
    apply_bottom_dock_height(document, shell, nullptr, 1, {});
    EXPECT_EQ(shell.docks.pane(DockRegion::left).size_px, 260);
    EXPECT_EQ(shell.docks.pane(DockRegion::bottom).size_px, 160);
    apply_left_dock_width(document, shell, nullptr, 0, {});
    apply_bottom_dock_height(nullptr, shell, nullptr, 500, {});
    EXPECT_EQ(shell.docks.pane(DockRegion::bottom).size_px, 160);

    // Captured scalar state is exercised without acquiring a desktop capture.
    view.bottom_dock_resizing = true;
    view.bottom_dock_resize_start_y = 100;
    view.bottom_dock_resize_start_height_px = 240;
    SDL_MouseMotionEvent motion{};
    motion.y = 110;
    EXPECT_TRUE(update_bottom_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_EQ(shell.docks.pane(DockRegion::bottom).size_px, 230);
    EXPECT_TRUE(end_bottom_dock_resize(view));
    EXPECT_FALSE(end_bottom_dock_resize(view));
    view.left_dock_resizing = true;
    view.left_dock_resize_start_x = 100;
    view.left_dock_resize_start_width_px = 360;
    motion.x = 80;
    EXPECT_TRUE(update_left_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_EQ(shell.docks.pane(DockRegion::left).size_px, 340);
    EXPECT_TRUE(end_left_dock_resize(view));
    EXPECT_FALSE(end_left_dock_resize(view));
}

TEST_F(ClientShellView, CapturedResizeRejectsUnsafeDeltasBeforeIntegerConversion)
{
    ShellController shell;
    ShellViewState view;
    shell.set_output_panel_visible(true);
    view.left_dock_resizing = true;
    view.left_dock_resize_start_x = -2000000000.0f;
    view.left_dock_resize_start_width_px = 360;
    SDL_MouseMotionEvent motion{};
    motion.x = 2000000000.0f;
    EXPECT_TRUE(update_left_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_EQ(shell.docks.pane(DockRegion::left).size_px, 640);
    view.bottom_dock_resizing = true;
    view.bottom_dock_resize_start_y = 2000000000.0f;
    view.bottom_dock_resize_start_height_px = 240;
    motion.y = -2000000000.0f;
    EXPECT_TRUE(update_bottom_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_EQ(shell.docks.pane(DockRegion::bottom).size_px, 624);
    view.left_dock_resize_start_x = 0;
    motion.x = 2147483520.0f;
    EXPECT_TRUE(update_left_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_EQ(shell.docks.pane(DockRegion::left).size_px, 640);
    view.left_dock_resize_start_x = 100;
    motion.x = 99.5f;
    EXPECT_TRUE(update_left_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_EQ(shell.docks.pane(DockRegion::left).size_px, 359);
    motion.x = -2000000000.0f;
    EXPECT_TRUE(update_left_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_EQ(shell.docks.pane(DockRegion::left).size_px, 359);
    const auto before = shell.docks.pane(DockRegion::left).size_px;
    motion.x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(update_left_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_FALSE(view.left_dock_resizing);
    EXPECT_EQ(shell.docks.pane(DockRegion::left).size_px, before);
    view.left_dock_resizing = true;
    view.left_dock_resize_start_x = std::numeric_limits<float>::infinity();
    motion.x = 50;
    EXPECT_FALSE(update_left_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_FALSE(view.left_dock_resizing);
    motion.y = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(update_bottom_dock_resize(document, view, shell, nullptr, motion, {}));
    EXPECT_FALSE(view.bottom_dock_resizing);
    EXPECT_EQ(shell.docks.pane(DockRegion::bottom).size_px, 624);
}

TEST_F(ClientShellView, OutputPreservesAppendOffsetsAndDefersHiddenScroll)
{
    ShellController shell;
    ShellViewState view;
    shell.append_output("info", "alpha\néclair");
    shell.append_output("error", "other <&>");
    refresh_output_view(document, view, shell);
    EXPECT_EQ(view.output_selection.text, "alpha\néclair\nother <&>");
    view.output_selection.anchor = 0;
    view.output_selection.focus = 5;
    shell.append_output("info", "next");
    refresh_output_view(document, view, shell);
    EXPECT_EQ(view.output_selection.range(), (std::pair<size_t, size_t>{0, 5}));
    auto* lines = document->GetElementById("output_list_lines");
    ASSERT_NE(lines, nullptr);
    EXPECT_NE(lines->GetInnerRML().find("output_text_selection"), std::string::npos);
    EXPECT_NE(lines->GetInnerRML().find("&lt;&amp;&gt;"), std::string::npos);
    EXPECT_EQ(view.output_scroll_after_layout, OutputScrollAfterLayout::follow_tail);
    EXPECT_FALSE(apply_output_scroll_after_layout(document, view, shell));
    EXPECT_EQ(view.output_scroll_after_layout, OutputScrollAfterLayout::follow_tail);
    shell.set_output_panel_visible(true);
    refresh_bottom_dock_view(document, shell, {});
    context->Update();
    (void)apply_output_scroll_after_layout(document, view, shell);
    EXPECT_EQ(view.output_scroll_after_layout, OutputScrollAfterLayout::none);
    auto* filter = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("output_filter"));
    ASSERT_NE(filter, nullptr);
    filter->SetValue("OTHER");
    refresh_output_view(document, view, shell);
    EXPECT_EQ(view.output_selection.text, "other <&>");
    EXPECT_FALSE(view.output_selection.active());
    view.output_selection.anchor = 1000;
    view.output_selection.focus = 1000;
    refresh_output_view(document, view, shell);
    EXPECT_EQ(view.output_selection.anchor, view.output_selection.text.size());
}

TEST_F(ClientShellView, TerminalCompletionPreservesUnicodeArgumentsAndRejectsSelection)
{
    ShellController shell;
    shell.set_terminal_visible(true);
    refresh_bottom_dock_view(document, shell, {});
    context->Update();
    WorkspaceState workspace;
    RmlSmallsBridge bridge;
    ToolsetBackend backend;
    backend.bind(&bridge, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById("terminal_input"));
    ASSERT_NE(input, nullptr);
    input->SetValue("command.und élève");
    context->Update();
    input->SetSelectionRange(11, 11);
    EXPECT_TRUE(complete_terminal_command(document, shell, backend));
    EXPECT_EQ(input->GetValue(), "command.undo élève");
    int start = 0, end = 0;
    Rml::String selected;
    input->GetSelection(&start, &end, &selected);
    EXPECT_EQ(start, 12);
    EXPECT_EQ(end, 12);
    input->SetSelectionRange(0, 7);
    EXPECT_FALSE(complete_terminal_command(document, shell, backend));
    EXPECT_EQ(input->GetValue(), "command.undo élève");
    EXPECT_FALSE(complete_terminal_command(nullptr, shell, backend));
    shell.append_terminal("info", "a <&> b");
    refresh_terminal_view(document, shell);
    EXPECT_NE(document->GetElementById("terminal_output_lines")->GetInnerRML().find("&lt;&amp;&gt;"), std::string::npos);
}

TEST_F(ClientShellView, OutputHitOffsetsAreUtf8BytesAndBadMetadataIsRejected)
{
    ShellController shell;
    ShellViewState view;
    shell.set_output_panel_visible(true);
    shell.append_output("info", "éclair");
    refresh_bottom_dock_view(document, shell, {});
    refresh_output_view(document, view, shell);
    context->Update();
    auto* lines = document->GetElementById("output_list_lines");
    ASSERT_NE(lines, nullptr);
    auto* row = lines->GetChild(0);
    ASSERT_NE(row, nullptr);
    const auto origin = row->GetAbsoluteOffset(Rml::BoxArea::Content);
    const float glyph_width = static_cast<float>(Rml::ElementUtilities::GetStringWidth(row, "é"));
    ASSERT_GT(glyph_width, 0);
    Rml::Vector2f point{origin.x + glyph_width * 0.75f, origin.y + 4};
    EXPECT_EQ(output_text_offset_at_point(context, document, view, point), 2u);
    point.x = origin.x + row->GetClientWidth() - 4;
    EXPECT_EQ(output_text_offset_at_point(context, document, view, point), view.output_selection.text.size());
    row->SetAttribute("data-output-start", "bad");
    EXPECT_FALSE(output_text_offset_at_point(context, document, view, point));
    row->SetAttribute("data-output-start", "1000");
    EXPECT_FALSE(output_text_offset_at_point(context, document, view, point));
    row->SetAttribute("data-output-start", "0");
    row->SetAttribute("data-output-length", "1000");
    EXPECT_EQ(output_text_offset_at_point(context, document, view, point), view.output_selection.text.size());
    document->GetElementById("output_list")->SetProperty("display", "none");
    context->Update();
    EXPECT_FALSE(output_text_offset_at_point(context, document, view, point));
}

TEST(ClientPreferenceHistory, RecentHistoryCanonicalizesDeduplicatesAndPersists)
{
    const auto root = std::filesystem::path{"tmp/client_preferences"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "one");
    std::filesystem::create_directories(root / "two");
    const auto prefs = root / "preferences.json";
    ShellController shell;
    std::vector<RecentProjectEntry> rows;
    remember_recent_project(prefs, shell.docks, rows, {});
    EXPECT_FALSE(std::filesystem::exists(prefs));
    remember_recent_project(prefs, shell.docks, rows, root / "one");
    remember_recent_project(prefs, shell.docks, rows, root / "two");
    remember_recent_project(prefs, shell.docks, rows, root / "one/../two");
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows[0].path, std::filesystem::weakly_canonical(root / "two").string());
    EXPECT_EQ(rows[1].path, std::filesystem::weakly_canonical(root / "one").string());
    DockLayout restored;
    std::vector<RecentProjectEntry> loaded;
    load_ui_preferences(prefs, restored, loaded);
    ASSERT_EQ(loaded.size(), 2);
    EXPECT_EQ(loaded[0].path, rows[0].path);
    EXPECT_EQ(restored.pane(DockRegion::left).size_px, shell.docks.pane(DockRegion::left).size_px);
    for (size_t i = 0; i < kMaxRecentProjects + 2; ++i) {
        remember_recent_project(prefs, shell.docks, rows, root / std::to_string(i));
    }
    EXPECT_EQ(rows.size(), kMaxRecentProjects);
    EXPECT_EQ(rows.front().name, std::to_string(kMaxRecentProjects + 1));
}

TEST(ClientPreferenceHistory, ServerEndpointsPersistAsConnectionsAndDeduplicate)
{
    const auto root = std::filesystem::path{"tmp/client_recent_servers"};
    std::filesystem::create_directories(root);
    const auto prefs = root / "preferences.json";
    DockLayout docks;
    std::vector<RecentProjectEntry> rows;
    remember_recent_project(prefs, docks, rows, root / "project");
    remember_recent_project(prefs, docks, rows, "localhost:5121", RecentProjectKind::server);
    remember_recent_project(prefs, docks, rows, "127.0.0.1:5121", RecentProjectKind::server);
    remember_recent_project(prefs, docks, rows, "example.org:5121", RecentProjectKind::server);
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows.front().path, "127.0.0.1:5121");
    EXPECT_EQ(rows.front().kind, RecentProjectKind::server);
    std::vector<RecentProjectEntry> restored;
    load_ui_preferences(prefs, docks, restored);
    ASSERT_EQ(restored.size(), 2u);
    EXPECT_EQ(restored.front().kind, RecentProjectKind::server);
    EXPECT_EQ(restored.front().path, rows.front().path);
    const std::array indices{size_t{0}};
    EXPECT_EQ(forget_recent_project_preferences(prefs, docks, rows, indices), RecentProjectForgetStatus::saved);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows.front().kind, RecentProjectKind::project);
}

TEST(ClientShellInput, GraveToggleSuppressesOnlyTheNextTextEvent)
{
    ShellViewState view;
    SDL_Event event{};
    view.suppress_terminal_toggle_text_input = true;
    event.type = SDL_EVENT_TEXT_INPUT;
    event.text.text = "`";
    EXPECT_TRUE(consume_terminal_toggle_text_input(view, event));
    EXPECT_FALSE(consume_terminal_toggle_text_input(view, event));
    view.suppress_terminal_toggle_text_input = true;
    event.text.text = "letter";
    EXPECT_FALSE(consume_terminal_toggle_text_input(view, event));
    EXPECT_FALSE(view.suppress_terminal_toggle_text_input);
    view.suppress_terminal_toggle_text_input = true;
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.key = SDLK_GRAVE;
    EXPECT_FALSE(consume_terminal_toggle_text_input(view, event));
    EXPECT_TRUE(view.suppress_terminal_toggle_text_input);
    event.key.key = SDLK_A;
    EXPECT_FALSE(consume_terminal_toggle_text_input(view, event));
    EXPECT_FALSE(view.suppress_terminal_toggle_text_input);
}

class ClientObjectWorkbench : public ClientBrowserWorkspace {
protected:
    virtual bool preload_runtime_modules() const { return true; }
    virtual bool restart_kernel_on_teardown() const { return true; }
    void SetUp() override
    {
        ClientBrowserWorkspace::SetUp();
        if (preload_runtime_modules()) {
            auto& runtime = nw::kernel::runtime();
            runtime.add_module_path("stdlib/core");
            runtime.add_module_path("stdlib/nwn1");
            runtime.add_module_path("stdlib/toolset");
            ASSERT_NE(runtime.load_module("core.creature"), nullptr);
            ASSERT_NE(runtime.load_module("core.item"), nullptr);
            ASSERT_NE(runtime.load_module("nwn1.propsets"), nullptr);
            ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);
        }
        workspace.open_tab("first", "First", WorkspaceTabKind::preview);
        backend.bind(&bridge, &shell, &workspace);
        command.source = CommandSource::widget;
        command.workspace = &workspace;
        command.active_tab_id = workspace.active_tab_id();
    }
    void TearDown() override
    {
        script_command_host().bind(nullptr, nullptr);
        smalls_rmlui_host().clear_active_object();
        ClientBrowserWorkspace::TearDown();
        nw::kernel::services().shutdown();
        if (restart_kernel_on_teardown()) {
            nw::kernel::services().start();
        }
    }
    class Listener final : public Rml::EventListener {
    public:
        explicit Listener(ClientObjectWorkbench& fixture)
            : owner{fixture}
        {
        }
        void ProcessEvent(Rml::Event& event) override
        {
            process_object_workbench_change(event, owner.view, owner.workspace,
                owner.backend, owner.shell, owner.command);
        }
        ClientObjectWorkbench& owner;
    };
    void activate(nw::ObjectHandle object)
    {
        smalls_rmlui_host().publish_active_object(object);
        view.active_object_tab_id = workspace.active_tab_id();
        command.active_tab_id = workspace.active_tab_id();
        rebuild_object_workbench_snapshots(view, object);
    }
    void select_surface(ObjectWorkbenchSurface surface)
    {
        ObjectWorkbenchSurfaceClick click{.surface = surface};
        ASSERT_TRUE(apply_object_workbench_surface_click(click, view, document, backend));
        ASSERT_EQ(view.object_workbench_surface, surface);
    }
    void show_locstring_panel()
    {
        if (!view.locstring_row) {
            const auto row = std::ranges::find_if(view.object_details.rows,
                [](const auto& value) {
                    return value.editor == ObjectDetailsEditorKind::locstring;
                });
            ASSERT_NE(row, view.object_details.rows.end());
            view.locstring_row = static_cast<uint32_t>(
                row - view.object_details.rows.begin());
        }
        document->SetInnerRML("<div id='object_workbench' class='object_workbench' "
                              "style='position:absolute;width:600px;height:600px;'>"
                              "<span id='object_locstring_title'></span>"
                              "<div id='object_locstring_rows' style='width:400px;height:400px;'>"
                              "<div id='object_locstring_unavailable' class='object_locstring_mode'></div>"
                              "<div id='object_locstring_editor' class='object_locstring_mode'>"
                              "<div class='object_locstring_section'>Text source</div>"
                              "<button id='object_locstring_language' class='combobox_field object_locstring_source_field'>"
                              "<span id='object_locstring_language_value' class='combobox_value'></span>"
                              "<span class='combobox_arrow'></span></button>"
                              "<div id='object_locstring_strref_editor' class='object_locstring_mode'>"
                              "<div class='object_locstring_section'>Strref</div>"
                              "<input id='object_locstring_strref' class='object_locstring_strref_input' type='text' />"
                              "<div class='object_locstring_section object_locstring_preview_label'>Resolved TLK text</div>"
                              "<div id='object_locstring_resolved' class='object_locstring_resolved'></div></div>"
                              "<div id='object_locstring_text_editor' class='object_locstring_mode'>"
                              "<div id='object_locstring_gender' class='object_locstring_language_controls'>"
                              "<span class='object_locstring_section'>Gender</span>"
                              "<button id='object_locstring_gender_toggle' class='object_locstring_gender_toggle'></button></div>"
                              "<div class='object_locstring_section'>Authored text</div>"
                              "<textarea id='object_locstring_text' class='object_locstring_text_input'></textarea>"
                              "</div></div></div>"
                              "<div id='object_details_combobox_popup' "
                              "class='combobox_options combobox_popup object_details_combobox_popup'></div></div>");
        context->Update();
        ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
        context->Update();
    }
    bool select_locstring_source(int32_t key)
    {
        auto* field = document->GetElementById("object_locstring_language");
        if (!field) { return false; }
        auto click = capture_object_workbench_click(field, {}, view, workspace,
            backend.module_generation(), nw::kernel::resman().generation());
        if (!click || !std::holds_alternative<ObjectWorkbenchComboClick>(click->payload)
            || std::get<ObjectWorkbenchComboClick>(click->payload).kind
                != ObjectWorkbenchComboKind::locstring_source_open) { return false; }
        auto effect = apply_object_workbench_click(*click, document, view, workspace,
            backend, shell, command);
        if (effect.finish != ObjectWorkbenchClickFinish::locstring_source) { return false; }
        finish_object_workbench_click(effect, *click, document, view, workspace,
            nw::kernel::resman().generation());
        context->Update();
        Rml::ElementList options;
        document->GetElementsByClassName(options, "combobox_option");
        const auto found = std::ranges::find_if(options, [&](Rml::Element* option) {
            return option->GetAttribute<Rml::String>("data-key", "") == std::to_string(key);
        });
        if (found == options.end()) { return false; }
        click = capture_object_workbench_click(*found, {}, view, workspace,
            backend.module_generation(), nw::kernel::resman().generation());
        if (!click || !std::holds_alternative<ObjectWorkbenchComboClick>(click->payload)
            || std::get<ObjectWorkbenchComboClick>(click->payload).kind
                != ObjectWorkbenchComboKind::locstring_source_select) { return false; }
        effect = apply_object_workbench_click(*click, document, view, workspace,
            backend, shell, command);
        if (effect.finish != ObjectWorkbenchClickFinish::locstring_source) { return false; }
        finish_object_workbench_click(effect, *click, document, view, workspace,
            nw::kernel::resman().generation());
        context->Update();
        return true;
    }
    ObjectWorkbenchViewState view;
    WorkspaceState workspace;
    RmlSmallsBridge bridge;
    ShellController shell;
    ToolsetBackend backend;
    CommandContext command;
};

TEST_F(ClientObjectWorkbench, EditorWheelObjectCommandsKeepOneUndoAndExistingNumericPolicy)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    nw::kernel::runtime().add_module_path("stdlib/toolset");
    workspace.open_tab("area:test", "Test Area", WorkspaceTabKind::area);
    nw::GffBuilder builder{nw::Sound::serial_id};
    builder.top.add_field("TemplateResRef", nw::Resref{"test_sound"});
    builder.top.add_field("MinDistance", 1.0f);
    builder.top.add_field("MaxDistance", 10.0f);
    builder.top.add_field("Elevation", 0.0f);
    builder.top.add_field("Positional", uint8_t{1});
    builder.build();
    nw::ResourceData data;
    data.bytes = builder.to_byte_array();
    nw::Gff gff{std::move(data)};
    ASSERT_TRUE(gff.valid());
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    ASSERT_TRUE(nw::deserialize(sound, gff.toplevel(), nw::SerializationProfile::blueprint));
    activate(sound->handle());
    command.source = CommandSource::renderer;
    const auto radius = [&] { return nwn1::sound_toolset_visual_state(sound->handle())->distance_max; };
    ASSERT_FLOAT_EQ(radius(), 10);
    auto result = apply_area_object_wheel_action({EditorWheelActionKind::sound_radius, 1}, backend, command, sound->handle());
    ASSERT_TRUE(result);
    ASSERT_TRUE(result->ok()) << result->message;
    EXPECT_FLOAT_EQ(radius(), 11);
    ASSERT_EQ(workspace.active_tab()->undo_stack.size(), 1);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_FLOAT_EQ(radius(), 10);
    result = apply_area_object_wheel_action({EditorWheelActionKind::sound_radius, -1e20f}, backend, command, sound->handle());
    ASSERT_TRUE(result);
    ASSERT_TRUE(result->ok()) << result->message;
    EXPECT_FLOAT_EQ(radius(), 1);
    ASSERT_EQ(workspace.active_tab()->undo_stack.size(), 1);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_FLOAT_EQ(radius(), 10);
    EXPECT_FALSE(apply_area_object_wheel_action({EditorWheelActionKind::sound_radius, 1e20f}, backend, command, sound->handle()));
    EXPECT_FLOAT_EQ(radius(), 10);
    EXPECT_TRUE(workspace.active_tab()->undo_stack.empty());

    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    ASSERT_NE(nw::kernel::objects().components().get_or_create_spatial(actor->handle()), nullptr);
    const auto* spatial = nw::kernel::objects().components().find_spatial(actor->handle());
    ASSERT_NE(spatial, nullptr);
    const auto before = *spatial;
    result = apply_area_object_wheel_action({EditorWheelActionKind::object_scale, 1}, backend, command, actor->handle());
    ASSERT_TRUE(result);
    ASSERT_TRUE(result->ok()) << result->message;
    EXPECT_EQ(nw::kernel::objects().components().find_spatial(actor->handle())->scale, before.scale * 1.1f);
    ASSERT_EQ(workspace.active_tab()->undo_stack.size(), 1);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(nw::kernel::objects().components().find_spatial(actor->handle())->scale, before.scale);
    result = apply_area_object_wheel_action({EditorWheelActionKind::object_rotate, 1}, backend, command, actor->handle());
    ASSERT_TRUE(result);
    ASSERT_TRUE(result->ok()) << result->message;
    EXPECT_NE(nw::kernel::objects().components().find_spatial(actor->handle())->orientation, before.orientation);
    ASSERT_EQ(workspace.active_tab()->undo_stack.size(), 1);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(nw::kernel::objects().components().find_spatial(actor->handle())->orientation, before.orientation);
    result = apply_area_object_wheel_action({EditorWheelActionKind::object_scale, std::numeric_limits<float>::max()}, backend, command, actor->handle());
    ASSERT_TRUE(result);
    EXPECT_EQ(result->status, CommandStatus::rejected);
    EXPECT_EQ(nw::kernel::objects().components().find_spatial(actor->handle())->scale, before.scale);
    EXPECT_TRUE(workspace.active_tab()->undo_stack.empty());
    EXPECT_FALSE(apply_area_object_wheel_action({EditorWheelActionKind::camera_zoom, 1}, backend, command, actor->handle()));
    EXPECT_FALSE(apply_area_object_wheel_action({EditorWheelActionKind::object_scale, std::numeric_limits<float>::quiet_NaN()}, backend, command, actor->handle()));
    EXPECT_TRUE(workspace.active_tab()->undo_stack.empty());
}

TEST_F(ClientObjectWorkbench, EncounterPointWheelRotatesOnlySelectedPointAndDeleteReplays)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto& objects = nw::kernel::objects();
    auto* area = objects.make<nw::Area>();
    auto* encounter = objects.make<nw::Encounter>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(encounter, nullptr);
    area->width = area->height = 2;
    area->encounters.push_back(encounter);
    ASSERT_TRUE(objects.components().set_area(encounter->handle(), area->handle().id));
    auto& tab = workspace.open_area_tab("point-controls.caf.json", "Point Controls");
    ASSERT_TRUE(tab.document.adopt(area->handle()));
    activate(encounter->handle());
    const std::vector<nw::ObjectSpawnPoint> before{
        {.position = {2, 3, 0}, .orientation = 0.25f},
        {.position = {7, 8, 0}, .orientation = 1.5f},
    };
    ASSERT_TRUE(objects.components().set_spawn_points(encounter->handle(), before));
    const auto spatial_before = *objects.components().find_spatial(encounter->handle());
    const auto snapshot = [&] {
        const auto& points = objects.components().find_geometry(encounter->handle())->spawn_points;
        return std::vector<nw::ObjectSpawnPoint>{points.begin(), points.end()};
    };
    for (const uint32_t invalid : {UINT32_MAX, 2u}) {
        auto rejected = apply_area_object_wheel_action({EditorWheelActionKind::object_rotate, 1},
            backend, command, encounter->handle(), area->handle(), invalid);
        ASSERT_TRUE(rejected);
        EXPECT_EQ(rejected->status, CommandStatus::rejected);
    }
    auto overflow = apply_area_object_wheel_action({EditorWheelActionKind::object_rotate, std::numeric_limits<float>::max()},
        backend, command, encounter->handle(), area->handle(), 1);
    ASSERT_TRUE(overflow);
    EXPECT_EQ(overflow->status, CommandStatus::rejected);
    EXPECT_EQ(snapshot(), before);
    EXPECT_EQ(workspace.undo_count(), 0u);
    auto after = before;
    for (int step = 1; step <= 2; ++step) {
        const auto result = apply_area_object_wheel_action({EditorWheelActionKind::object_rotate, 1},
            backend, command, encounter->handle(), area->handle(), 1);
        ASSERT_TRUE(result);
        ASSERT_TRUE(result->ok()) << result->message;
        after[1].orientation += glm::radians(15.0f);
        EXPECT_EQ(snapshot(), after);
        EXPECT_EQ(workspace.undo_count(), step);
        EXPECT_EQ(objects.components().find_spatial(encounter->handle())->orientation, spatial_before.orientation);
    }
    EXPECT_TRUE(workspace.active_tab()->dirty);
    ASSERT_TRUE(workspace.undo(command).ok());
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(snapshot(), before);
    ASSERT_TRUE(workspace.redo(command).ok());
    ASSERT_TRUE(workspace.redo(command).ok());
    EXPECT_EQ(snapshot(), after);
    auto deleted = after;
    deleted.erase(deleted.begin());
    const auto removed = backend.replace_encounter_spawn_points(
        {.area = area->handle(), .encounter = encounter->handle(), .before = after, .after = deleted}, command);
    ASSERT_TRUE(removed.ok()) << removed.message;
    EXPECT_EQ(snapshot(), deleted);
    EXPECT_TRUE(objects.valid(encounter->handle()));
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(snapshot(), after);
    ASSERT_TRUE(workspace.redo(command).ok());
    EXPECT_EQ(snapshot(), deleted);
    nlohmann::json saved;
    nw::serialize(area, saved);
    auto* reloaded = objects.make<nw::Area>();
    ASSERT_NE(reloaded, nullptr);
    ASSERT_TRUE(nw::deserialize(reloaded, saved));
    ASSERT_EQ(reloaded->encounters.size(), 1u);
    const auto& restored = objects.components().find_geometry(reloaded->encounters[0]->handle())->spawn_points;
    EXPECT_EQ(std::vector<nw::ObjectSpawnPoint>(restored.begin(), restored.end()), deleted);
    reloaded->clear();
    objects.destroy(reloaded->handle());
}

TEST_F(ClientObjectWorkbench, NativeSurfaceCaptureOwnsItsEnumAcrossSelectorDomReplacement)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.creature_view.creature_spell_filter_field = CreatureSpellFilterField::class_;
    view.appearance_view.color_editor_object = actor->handle();
    view.appearance_view.color_editor_channel = 0;
    view.appearance_view.appearance_selector_open = true;
    view.appearance_view.sound_resource_selector_open = true;
    view.details_rendered = true;
    document->SetInnerRML("<button class='object_workbench_tab' data-surface='inventory'><span id='target'>Inventory</span></button>");
    auto click = capture_object_workbench_surface_click(document->GetElementById("target"));
    ASSERT_TRUE(click);
    ASSERT_EQ(click->surface, ObjectWorkbenchSurface::inventory);
    document->SetInnerRML("<div class='smalls_selector active'><button class='smalls_selector_close'>Close</button></div>");
    class CloseListener final : public Rml::EventListener {
    public:
        CloseListener(ObjectWorkbenchViewState& view_state, Rml::ElementDocument& source_document)
            : state{view_state}
            , document{source_document}
        {
        }
        void ProcessEvent(Rml::Event&) override
        {
            ++calls;
            EXPECT_EQ(state.creature_view.creature_spell_filter_field, CreatureSpellFilterField::none);
            EXPECT_EQ(state.appearance_view.color_editor_channel, -1);
            EXPECT_TRUE(state.appearance_view.appearance_selector_open);
            EXPECT_TRUE(state.appearance_view.sound_resource_selector_open);
            EXPECT_FALSE(click->pending);
            document.SetInnerRML("<div id='replacement'>Replacement during close</div>");
        }
        ObjectWorkbenchViewState& state;
        Rml::ElementDocument& document;
        ObjectWorkbenchSurfaceClick* click = nullptr;
        int calls = 0;
    } listener{view, *document};
    listener.click = &*click;
    context->AddEventListener("click", &listener);
    const auto remove_listener = create_scope_exit([&] { context->RemoveEventListener("click", &listener); });
    ASSERT_TRUE(apply_object_workbench_surface_click(*click, view, document, backend));
    EXPECT_EQ(listener.calls, 1);
    EXPECT_NE(document->GetElementById("replacement"), nullptr);
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::inventory);
    EXPECT_FALSE(view.appearance_view.appearance_selector_open);
    EXPECT_FALSE(view.appearance_view.sound_resource_selector_open);
    EXPECT_FALSE(view.details_rendered);
    EXPECT_FALSE(apply_object_workbench_surface_click(*click, view, document, backend));
    EXPECT_EQ(listener.calls, 1);
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientObjectWorkbench, NativeSurfaceRejectsUnsupportedAndUnknownNamesWithExistingCleanup)
{
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    nw::kernel::runtime().init_object_propsets(sound->handle());
    activate(sound->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::sounds;
    for (const char* name : {"classes", "inventory", "unknown", "", "Sounds"}) {
        SCOPED_TRACE(name);
        view.appearance_view.appearance_selector_open = true;
        view.appearance_view.sound_resource_selector_open = true;
        view.details_rendered = true;
        document->SetInnerRML(std::string{"<button id='target' class='object_workbench_tab' data-surface='"} + name + "'>Surface</button>");
        auto click = capture_object_workbench_surface_click(document->GetElementById("target"));
        ASSERT_TRUE(click);
        EXPECT_TRUE(apply_object_workbench_surface_click(*click, view, document, backend));
        EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::sounds);
        EXPECT_FALSE(view.appearance_view.appearance_selector_open);
        EXPECT_FALSE(view.appearance_view.sound_resource_selector_open);
        EXPECT_FALSE(view.details_rendered);
    }
    document->SetInnerRML("<button id='other'>Other</button>");
    EXPECT_FALSE(capture_object_workbench_surface_click(document->GetElementById("other")));
    auto* module = nw::kernel::objects().make<nw::Module>();
    ASSERT_NE(module, nullptr);
    activate(module->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::variables;
    ObjectWorkbenchSurfaceClick haks{.surface = ObjectWorkbenchSurface::haks};
    ASSERT_TRUE(backend.current_project_dir().empty());
    EXPECT_TRUE(apply_object_workbench_surface_click(haks, view, document, backend));
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::variables);
    ObjectWorkbenchSurfaceClick malformed{.surface = static_cast<ObjectWorkbenchSurface>(255)};
    EXPECT_TRUE(apply_object_workbench_surface_click(malformed, view, document, backend));
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::variables);
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientObjectWorkbench, NativeSurfaceAppliesTheExistingLiveTypeCapabilities)
{
    // Actual live objects give the supported singleton surfaces their own owners.
    auto* item = nw::kernel::objects().make<nw::Item>();
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    auto* encounter = nw::kernel::objects().make<nw::Encounter>();
    auto* store = nw::kernel::objects().make<nw::Store>();
    ASSERT_NE(item, nullptr);
    ASSERT_NE(sound, nullptr);
    ASSERT_NE(encounter, nullptr);
    ASSERT_NE(store, nullptr);
    for (const auto& [object, name, expected] : {
             std::tuple{item->handle(), "item-properties", ObjectWorkbenchSurface::item_properties},
             std::tuple{item->handle(), "inventory", ObjectWorkbenchSurface::inventory},
             std::tuple{sound->handle(), "sounds", ObjectWorkbenchSurface::sounds},
             std::tuple{encounter->handle(), "spawns", ObjectWorkbenchSurface::spawns},
             std::tuple{store->handle(), "store-inventory", ObjectWorkbenchSurface::store_inventory}}) {
        SCOPED_TRACE(name);
        nw::kernel::runtime().init_object_propsets(object);
        activate(object);
        document->SetInnerRML(std::string{"<button id='target' class='object_workbench_tab' data-surface='"} + name + "'>Surface</button>");
        auto click = capture_object_workbench_surface_click(document->GetElementById("target"));
        ASSERT_TRUE(click);
        EXPECT_TRUE(apply_object_workbench_surface_click(*click, view, document, backend));
        EXPECT_EQ(view.object_workbench_surface, expected);
        EXPECT_EQ(workspace.undo_count(), 0);
    }
}

TEST_F(ClientObjectWorkbench, NativeVariableClickOwnsArgumentsAndCommitsOneUndo)
{
    auto* module = nw::kernel::objects().make<nw::Module>();
    ASSERT_NE(module, nullptr);
    module->locals.set_int("label", 5);
    activate(module->handle());
    document->SetInnerRML("<button class='object_variable_remove' data-name='label' data-type='1'><span id='target'>Remove</span></button>");
    auto click = capture_object_workbench_command_click(document->GetElementById("target"), view, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, ObjectWorkbenchCommandKind::variable_remove);
    EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
    document->SetInnerRML("<button class='object_variable_remove' data-name='replacement' data-type='1'>New</button>");
    EXPECT_TRUE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
    EXPECT_EQ(module->locals.get_int("label"), 0);
    EXPECT_EQ(workspace.undo_count(), 1);
    const auto logs = shell.output_lines.size();
    EXPECT_FALSE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(shell.output_lines.size(), logs);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(module->locals.get_int("label"), 5);
}

TEST_F(ClientObjectWorkbench, ComposedWorkbenchClicksOwnArgumentsAcrossSdkReleaseAndConsumeOnce)
{
    auto* module = nw::kernel::objects().make<nw::Module>();
    ASSERT_NE(module, nullptr);
    module->locals.set_int("label", 5);
    activate(module->handle());
    document->SetInnerRML("<button class='object_variable_remove' data-name='label' data-type='1'><span id='target'>Remove</span></button>");
    auto click = capture_object_workbench_click(document->GetElementById("target"), {}, view, workspace,
        backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_TRUE(std::holds_alternative<ObjectWorkbenchCommandClick>(click->payload));
    EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    ClientInputDispatchState dispatch;
    ASSERT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset, click->release_phase, context, nullptr, event).performed);
    document->SetInnerRML("<button class='object_variable_remove' data-name='replacement' data-type='1'>Replacement</button>");
    auto effect = apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
    EXPECT_FALSE(effect.refresh_content);
    EXPECT_FALSE(effect.sync_body);
    EXPECT_EQ(effect.finish, ObjectWorkbenchClickFinish::none);
    EXPECT_EQ(module->locals.get_int("label"), 0);
    EXPECT_EQ(workspace.undo_count(), 1);
    finish_object_workbench_click(effect, *click, document, view, workspace, nw::kernel::resman().generation());
    const auto logs = shell.output_lines.size();
    EXPECT_EQ(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).finish, ObjectWorkbenchClickFinish::none);
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(shell.output_lines.size(), logs);
    EXPECT_FALSE(forward_client_input(dispatch, ClientRmlRecipient::toolset, click->release_phase, context, nullptr, event).performed);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(module->locals.get_int("label"), 5);
    RecordProperty("composed_click_bytes", sizeof(ObjectWorkbenchClick));
    RecordProperty("composed_effect_bytes", sizeof(ObjectWorkbenchClickEffect));
}

TEST_F(ClientObjectWorkbench, SmallsViewDrainsCallbacksAndRestoresCurrentListFocus)
{
    ASSERT_TRUE(bridge.initialize());
    EXPECT_FALSE(synchronize_smalls_view(bridge, nullptr, nullptr));
    refresh_smalls_view(nullptr, bridge, nullptr, nullptr);
    auto& host = ui_v1_host();
    ASSERT_TRUE(host.create("client-smalls-view", {}));
    const auto cleanup = create_scope_exit([&] { host.destroy("client-smalls-view"); });
    ASSERT_TRUE(host.set_items("client-smalls-view", {
                                                         {.key = "first", .cells = {"First", "", "", ""}},
                                                         {.key = "second", .cells = {"Second", "", "", ""}},
                                                     }));
    ASSERT_TRUE(host.set_callback("client-smalls-view", UiListEventType::activate, "missing.module.callback"));
    document->SetInnerRML("<div id='rows' class='managed_list_rows' data-list-id='client-smalls-view' data-focus-after-activate='focus' style='height:100px;width:200px;'></div>"
                          "<button id='focus' class='managed_list_cycle' data-list-id='client-smalls-view' data-focus-after-activate='focus'>Cycle</button><button id='other'>Other</button>");
    context->Update();
    ManagedListRenderState lists;
    ASSERT_TRUE(sync_managed_lists(document, host, lists, true));
    Rml::ElementList rows;
    document->GetElementsByClassName(rows, "managed_list_row");
    ASSERT_EQ(rows.size(), 2u);
    const auto errors = shell.output_lines.size();
    auto activation = activate_smalls_list(document, rows.front(), bridge, nullptr, nullptr, shell, lists);
    ASSERT_TRUE(activation.activated);
    ASSERT_TRUE(activation.focus_target);
    ASSERT_TRUE(host.get_selected("client-smalls-view"));
    EXPECT_EQ(host.get_selected("client-smalls-view")->index, 0);
    ASSERT_EQ(shell.output_lines.size(), errors + 1);
    EXPECT_EQ(shell.output_lines.back().first, "error");
    dispatch_smalls_list_events(bridge, shell);
    EXPECT_EQ(shell.output_lines.size(), errors + 1);
    ASSERT_TRUE(focus_managed_list_target(document, *activation.focus_target));
    EXPECT_EQ(context->GetFocusElement(), document->GetElementById("focus"));
    ASSERT_TRUE(cycle_smalls_list(document, document->GetElementById("focus"), 1, bridge, nullptr, nullptr, shell, lists));
    EXPECT_EQ(host.get_selected("client-smalls-view")->index, 1);
    EXPECT_EQ(context->GetFocusElement(), document->GetElementById("focus"));
    EXPECT_EQ(shell.output_lines.size(), errors + 2);
    EXPECT_FALSE(activate_smalls_list(document, document->GetElementById("other"), bridge, nullptr, nullptr, shell, lists).activated);
    EXPECT_FALSE(cycle_smalls_list(document, document->GetElementById("other"), 1, bridge, nullptr, nullptr, shell, lists));
    ASSERT_TRUE(host.set_callback("client-smalls-view", UiListEventType::activate, ""));
    ASSERT_TRUE(host.push_activate("client-smalls-view", 0));
    dispatch_smalls_list_events(bridge, shell);
    EXPECT_EQ(shell.output_lines.size(), errors + 2);
}

TEST_F(ClientObjectWorkbench, ComposedWorkbenchClicksPreservePriorityMalformedPhasesAndSurfaceEffects)
{
    document->SetInnerRML("<button id='priority' class='area_object_row object_variable_remove' data-object='bad' data-name='label' data-type='1'>Both</button>"
                          "<button id='boolean' class='object_details_boolean' data-row='-1' data-current='0'>Invalid</button>"
                          "<button id='surface' class='object_workbench_tab' data-surface='invalid'>Surface</button><button id='other'>Other</button>");
    const auto capture = [&](const char* id) {
        return capture_object_workbench_click(document->GetElementById(id), {}, view, workspace,
            backend.module_generation(), nw::kernel::resman().generation());
    };
    auto click = capture("priority");
    ASSERT_TRUE(click);
    ASSERT_TRUE(std::holds_alternative<PlacedAreaObjectClick>(click->payload));
    EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::none);
    auto effect = apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
    EXPECT_EQ(effect.selection.kind, PlacedAreaObjectClickKind::none);
    click = capture("boolean");
    ASSERT_TRUE(click);
    EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::after_native);
    EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    click = capture("surface");
    ASSERT_TRUE(click);
    EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
    effect = apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
    EXPECT_TRUE(effect.sync_body);
    EXPECT_TRUE(effect.refresh_content);
    EXPECT_EQ(effect.finish, ObjectWorkbenchClickFinish::all_windows);
    document->SetInnerRML("<p>Fresh markup</p>");
    finish_object_workbench_click(effect, *click, document, view, workspace, nw::kernel::resman().generation());
    EXPECT_FALSE(effect.refresh_content);
    EXPECT_FALSE(effect.sync_body);
    EXPECT_EQ(effect.finish, ObjectWorkbenchClickFinish::none);
    effect.finish = static_cast<ObjectWorkbenchClickFinish>(255);
    finish_object_workbench_click(effect, *click, document, view, workspace, nw::kernel::resman().generation());
    EXPECT_EQ(effect.finish, ObjectWorkbenchClickFinish::none);
    click->pending = true;
    click->release_phase = static_cast<ClientRmlForwardPhase>(255);
    EXPECT_EQ(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).finish, ObjectWorkbenchClickFinish::none);
    EXPECT_FALSE(click->pending);
    EXPECT_FALSE(capture("other"));
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientObjectWorkbench, ServerPlacedRowsPreserveScrollFocusAndCaptureExternalIdentity)
{
    for (const auto path : {"selected.caf.json", "selected.are"}) {
        SCOPED_TRACE(path);
        workspace.open_area_tab(path, "Selected");
        workspace.read_only = true;
        view.placed_objects_resource = path;
        view.placed_objects.clear();
        for (uint32_t i = 0; i < 40; ++i) {
            view.placed_objects.push_back({nw::ObjectHandle{nw::ObjectID{500 + i}, nw::ObjectType::creature, 1}, ""});
        }
        std::string markup;
        append_workspace_object_workbench_markup(markup, workspace, backend, view, AreaWorkspaceSurface::objects, nw::ObjectHandle{});
        document->SetInnerRML(markup);
        Rml::ElementList lists;
        document->GetElementsByClassName(lists, "area_object_list");
        ASSERT_EQ(lists.size(), 1u);
        auto* list = lists.front();
        list->SetProperty("height", "120px");
        list->SetProperty("width", "300px");
        list->SetProperty("overflow-y", "auto");
        for (int i = 0; i < list->GetNumChildren(); ++i) {
            list->GetChild(i)->SetProperty("height", "30px");
            list->GetChild(i)->SetProperty("flex-shrink", "0");
        }
        context->Update();
        auto* row = document->GetElementById("area_object_row_5");
        ASSERT_NE(row, nullptr);
        row->Focus();
        list->SetScrollTop(140);
        context->Update();
        const auto scroll = list->GetScrollTop();
        ASSERT_GT(scroll, 0);
        for (auto& member : view.placed_objects) {
            member.name = "Server <&> name";
        }
        sync_placed_area_object_names(document, std::span{view.placed_objects}.first(16));
        EXPECT_TRUE(list->GetChild(20)->GetChild(0)->GetInnerRML().empty());
        sync_placed_area_object_names(document, std::span{view.placed_objects}.subspan(16), 16);
        context->Update();
        EXPECT_EQ(document->GetElementById("area_object_row_5"), row);
        EXPECT_FLOAT_EQ(list->GetScrollTop(), scroll);
        EXPECT_EQ(context->GetFocusElement(), row);
        EXPECT_NE(row->GetChild(0)->GetInnerRML().find("Server &lt;&amp;&gt; name"), std::string::npos);
        const auto released_over_row = capture_placed_area_object_click(row, true);
        ASSERT_TRUE(released_over_row);
        EXPECT_EQ(released_over_row->kind, PlacedAreaObjectClickKind::none);
        row->SetPseudoClass("active", true);
        auto click = capture_object_workbench_click(row->GetChild(0), {}, view, workspace,
            backend.module_generation(), nw::kernel::resman().generation());
        ASSERT_TRUE(click);
        ASSERT_TRUE(std::holds_alternative<PlacedAreaObjectClick>(click->payload));
        const auto& selected = std::get<PlacedAreaObjectClick>(click->payload);
        EXPECT_EQ(selected.kind, PlacedAreaObjectClickKind::select);
        EXPECT_EQ(selected.object, view.placed_objects[5].object);
        EXPECT_FALSE(nw::kernel::objects().valid(selected.object));
        const auto native = capture_placed_area_object_click(row);
        ASSERT_TRUE(native);
        EXPECT_EQ(native->kind, PlacedAreaObjectClickKind::none);
        // A stale source cannot leak rows or fall back to a colliding local Area.
        auto* area = nw::kernel::objects().make<nw::Area>();
        ASSERT_NE(area, nullptr);
        view.placed_objects_resource = "old.caf.json";
        markup.clear();
        append_workspace_object_workbench_markup(markup, workspace, backend, view, AreaWorkspaceSurface::objects, area->handle());
        EXPECT_NE(markup.find("<div id=\"area_object_list\" class=\"area_object_list\"></div>"), std::string::npos);
        EXPECT_EQ(markup.find("This area has no placed objects."), std::string::npos);
        EXPECT_EQ(markup.find("Server"), std::string::npos);
        nw::kernel::objects().destroy(area->handle());
    }
}

TEST_F(ClientObjectWorkbench, NativeDetailsClickUsesLiveMetadataAndRejectsReplacementOwner)
{
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    nw::kernel::runtime().init_object_propsets(sound->handle());
    activate(sound->handle());
    ASSERT_TRUE(active_object_details_matches_tab(view, workspace));
    const auto row = std::ranges::find(view.object_details.rows, ObjectDetailsEditorKind::boolean, &ObjectDetailsRow::editor);
    ASSERT_NE(row, view.object_details.rows.end());
    const auto index = static_cast<uint32_t>(std::distance(view.object_details.rows.begin(), row));
    const auto before = row->edit_value;
    document->SetInnerRML("<span id='target' class='object_details_boolean' data-row='" + std::to_string(index)
        + "' data-current='" + std::to_string(before) + "'>Toggle</span>");
    auto click = capture_object_workbench_command_click(document->GetElementById("target"), view, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, ObjectWorkbenchCommandKind::boolean);
    EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::after_native);
    EXPECT_TRUE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 1);
    ObjectDetailsSnapshot current;
    build_object_details(nw::kernel::runtime(), sound->handle(), current);
    ASSERT_LT(index, current.rows.size());
    EXPECT_EQ(current.rows[index].edit_value, 1 - before);
    EXPECT_FALSE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
    ASSERT_TRUE(workspace.undo(command).ok());
    rebuild_object_workbench_snapshots(view, sound->handle());
    click = capture_object_workbench_command_click(document->GetElementById("target"), view, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    auto* replacement = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(replacement, nullptr);
    nw::kernel::runtime().init_object_propsets(replacement->handle());
    activate(replacement->handle());
    const auto logs = shell.output_lines.size();
    EXPECT_FALSE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_EQ(shell.output_lines.size(), logs);
    build_object_details(nw::kernel::runtime(), sound->handle(), current);
    ASSERT_LT(index, current.rows.size());
    EXPECT_EQ(current.rows[index].edit_value, before);
}

TEST_F(ClientObjectWorkbench, NativeAreaLightingClickUsesTheBooleanControlAndUndo)
{
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->weather.day_night_cycle = 0;
    activate(area->handle());

    const auto row = std::ranges::find(view.object_details.rows,
        ObjectDetailsEditorKind::area_weather_boolean,
        &ObjectDetailsRow::editor);
    ASSERT_NE(row, view.object_details.rows.end());
    const auto index = static_cast<uint32_t>(
        std::distance(view.object_details.rows.begin(), row));
    document->SetInnerRML(
        "<span id='target' class='object_details_boolean' data-row='"
        + std::to_string(index)
        + "' data-current='0'>Toggle</span>");

    auto click = capture_object_workbench_command_click(
        document->GetElementById("target"), view, workspace,
        backend.module_generation());
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, ObjectWorkbenchCommandKind::boolean);
    EXPECT_TRUE(execute_object_workbench_command_click(
        *click, view, workspace, backend, shell, command));
    EXPECT_EQ(area->weather.day_night_cycle, 1);
    EXPECT_EQ(object_mutation_state().kind,
        ObjectMutationKind::area_lighting);
    ASSERT_EQ(workspace.undo_count(), 1);

    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(area->weather.day_night_cycle, 0);

    area->clear();
    nw::kernel::objects().destroy(area->handle());
}

TEST_F(ClientObjectWorkbench, NativeIntegerAndDoorClicksPreservePhasesAndUndo)
{
    auto* door = nw::kernel::objects().make<nw::Door>();
    ASSERT_NE(door, nullptr);
    for (const auto [object, editor] : {std::pair{door->handle(), ObjectDetailsEditorKind::integer},
             std::pair{door->handle(), ObjectDetailsEditorKind::door_state}}) {
        SCOPED_TRACE(object.to_ull());
        nw::kernel::runtime().init_object_propsets(object);
        activate(object);
        ASSERT_TRUE(active_object_details_matches_tab(view, workspace));
        const auto row = std::ranges::find_if(view.object_details.rows, [&](const ObjectDetailsRow& candidate) {
            return candidate.editor == editor && candidate.kind == ObjectDetailsRowKind::value
                && (editor != ObjectDetailsEditorKind::integer || candidate.edit_value < candidate.edit_max);
        });
        ASSERT_NE(row, view.object_details.rows.end());
        const auto index = static_cast<uint32_t>(std::distance(view.object_details.rows.begin(), row));
        const auto before = row->edit_value;
        const bool integer = editor == ObjectDetailsEditorKind::integer;
        document->SetInnerRML("<button id='target' class='"
            + std::string{integer ? "object_details_integer_step" : "object_details_cycle_state"}
            + "' data-row='" + std::to_string(index) + "' data-current='" + std::to_string(before)
            + "' data-delta='1'>Next</button>");
        auto click = capture_object_workbench_command_click(document->GetElementById("target"), view, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, integer ? ObjectWorkbenchCommandKind::integer_step : ObjectWorkbenchCommandKind::door_state);
        EXPECT_EQ(click->release_phase, integer ? ClientRmlForwardPhase::before_native : ClientRmlForwardPhase::after_native);
        EXPECT_TRUE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
        EXPECT_EQ(workspace.undo_count(), 1);
        ObjectDetailsSnapshot current;
        build_object_details(nw::kernel::runtime(), object, current);
        ASSERT_LT(index, current.rows.size());
        EXPECT_EQ(current.rows[index].edit_value, integer ? before + 1 : (before + 1) % 3);
        ASSERT_TRUE(workspace.undo(command).ok());
        build_object_details(nw::kernel::runtime(), object, current);
        ASSERT_LT(index, current.rows.size());
        EXPECT_EQ(current.rows[index].edit_value, before);
    }
}

TEST_F(ClientObjectWorkbench, NativeDetailsRejectsAnOldDenseTokenForAnotherProperty)
{
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    nw::kernel::runtime().init_object_propsets(sound->handle());
    activate(sound->handle());
    ASSERT_TRUE(active_object_details_matches_tab(view, workspace));
    const auto& rows = view.object_details.rows;
    size_t first = rows.size();
    size_t second = rows.size();
    for (size_t i = 0; i < rows.size() && second == rows.size(); ++i) {
        if (rows[i].kind != ObjectDetailsRowKind::value || rows[i].editor != ObjectDetailsEditorKind::boolean) { continue; }
        for (size_t j = i + 1; j < rows.size(); ++j) {
            if (rows[j].kind == ObjectDetailsRowKind::value && rows[j].editor == rows[i].editor
                && rows[j].edit_value == rows[i].edit_value
                && (rows[j].field_index != rows[i].field_index || rows[j].propset_type != rows[i].propset_type
                    || rows[j].element_index != rows[i].element_index)) {
                first = i;
                second = j;
                break;
            }
        }
    }
    ASSERT_LT(second, rows.size());
    const auto original = rows[first];
    // Simulate stale UI metadata: this dense slot displays a different property
    // with the same value, while the live SmallS provider still owns its meaning.
    view.object_details.rows[first] = rows[second];
    document->SetInnerRML("<span id='target' class='object_details_boolean' data-row='" + std::to_string(first)
        + "' data-current='" + std::to_string(rows[first].edit_value) + "'>Toggle</span>");
    auto click = capture_object_workbench_command_click(document->GetElementById("target"), view, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, ObjectWorkbenchCommandKind::boolean);
    const auto logs = shell.output_lines.size();
    EXPECT_FALSE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_EQ(shell.output_lines.size(), logs);
    ObjectDetailsSnapshot current;
    build_object_details(nw::kernel::runtime(), sound->handle(), current);
    ASSERT_LT(first, current.rows.size());
    EXPECT_EQ(current.rows[first].field_index, original.field_index);
    EXPECT_EQ(current.rows[first].edit_value, original.edit_value);
}

TEST_F(ClientObjectWorkbench, InvalidNativeControlsReleaseWithoutAnEdit)
{
    document->SetInnerRML("<button id='integer' class='object_details_integer_step' data-row='2147483648' data-current='0' data-delta='1'>+</button>"
                          "<span id='boolean' class='object_details_boolean' data-row='-1' data-current='0'>Toggle</span>"
                          "<button id='type' class='object_variable_type' data-name='label' data-type='4'>Type</button><button id='other'>Other</button>");
    for (const auto [id, phase] : {std::pair{"integer", ClientRmlForwardPhase::before_native},
             std::pair{"boolean", ClientRmlForwardPhase::after_native},
             std::pair{"type", ClientRmlForwardPhase::before_native}}) {
        SCOPED_TRACE(id);
        auto click = capture_object_workbench_command_click(document->GetElementById(id), view, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, ObjectWorkbenchCommandKind::none);
        EXPECT_EQ(click->release_phase, phase);
        EXPECT_FALSE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
    }
    EXPECT_FALSE(capture_object_workbench_command_click(document->GetElementById("other"), view, workspace, backend.module_generation()));
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientObjectWorkbench, FocusedIntegerKeysAdjustBoundedTextAndCommitOneUndo)
{
    auto* door = nw::kernel::objects().make<nw::Door>();
    ASSERT_NE(door, nullptr);
    nw::kernel::runtime().init_object_propsets(door->handle());
    activate(door->handle());
    const auto row = std::ranges::find_if(view.object_details.rows, [](const ObjectDetailsRow& candidate) {
        return candidate.kind == ObjectDetailsRowKind::value && candidate.editor == ObjectDetailsEditorKind::integer
            && candidate.edit_value < candidate.edit_max;
    });
    ASSERT_NE(row, view.object_details.rows.end());
    const auto index = static_cast<uint32_t>(row - view.object_details.rows.begin());
    const auto before = row->edit_value;
    document->SetInnerRML("<input id='target' class='object_details_integer' type='text' data-row='" + std::to_string(index)
        + "' data-current='" + std::to_string(before) + "' data-min='" + std::to_string(row->edit_min)
        + "' data-max='" + std::to_string(row->edit_max) + "' value='" + std::to_string(before) + "'/>");
    context->Update();
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById("target"));
    ASSERT_NE(input, nullptr);
    ASSERT_TRUE(input->Focus());
    SDL_KeyboardEvent key{};
    key.key = SDLK_UP;
    key.repeat = true;
    const auto handle = [&] { return handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command); };
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_EQ(input->GetValue(), std::to_string(before + 1));
    EXPECT_EQ(workspace.undo_count(), 0);
    key.mod = SDL_KMOD_CTRL;
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::none);
    EXPECT_EQ(input->GetValue(), std::to_string(before + 1));
    key.mod = SDL_KMOD_NONE;
    key.key = SDLK_RETURN;
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::none);
    EXPECT_EQ(workspace.undo_count(), 0);
    key.repeat = false;
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_NE(context->GetFocusElement(), input);
    ObjectDetailsSnapshot current;
    build_object_details(nw::kernel::runtime(), door->handle(), current);
    ASSERT_LT(index, current.rows.size());
    EXPECT_EQ(current.rows[index].edit_value, before + 1);
    ASSERT_TRUE(workspace.undo(command).ok());
    build_object_details(nw::kernel::runtime(), door->handle(), current);
    EXPECT_EQ(current.rows[index].edit_value, before);
    ASSERT_TRUE(input->Focus());
    key.key = SDLK_UP;
    input->SetValue(std::to_string(row->edit_max));
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_EQ(input->GetValue(), std::to_string(row->edit_max));
    for (const char* invalid : {"2147483648", "0tail", ""}) {
        input->SetValue(invalid);
        EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
        EXPECT_EQ(input->GetValue(), invalid);
    }
    EXPECT_EQ(workspace.undo_count(), 0);
    key.key = SDLK_ESCAPE;
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_NE(context->GetFocusElement(), input);
    EXPECT_EQ(handle_object_workbench_field_key(key, nullptr, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::none);
}

TEST_F(ClientObjectWorkbench, FocusedSoundKeysUseExistingOptionsAndOneUndo)
{
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    nw::kernel::runtime().init_object_propsets(sound->handle());
    activate(sound->handle());
    const auto row = std::ranges::find(view.object_details.rows, ObjectDetailsEditorKind::sound_position, &ObjectDetailsRow::editor);
    ASSERT_NE(row, view.object_details.rows.end());
    const auto index = static_cast<uint32_t>(row - view.object_details.rows.begin());
    const auto before = row->edit_value;
    document->SetInnerRML("<div id='object_workbench' class='object_workbench' style='position:absolute;width:600px;height:600px;'>"
                          "<button id='object_details_sound_position_field_"
        + std::to_string(index) + "' class='object_details_sound_position_field' data-row='" + std::to_string(index)
        + "'>Position</button><div id='object_details_combobox_popup' class='combobox_options combobox_popup object_details_combobox_popup'></div></div>");
    context->Update();
    auto* field = document->GetElementById("object_details_sound_position_field_" + std::to_string(index));
    ASSERT_NE(field, nullptr);
    ASSERT_TRUE(field->Focus());
    SDL_KeyboardEvent key{};
    key.key = SDLK_RETURN;
    const auto handle = [&] { return handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command); };
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    ASSERT_TRUE(view.object_details_combobox.is_active());
    EXPECT_EQ(view.object_details_combobox.selected_key(), before);
    EXPECT_EQ(workspace.undo_count(), 0);
    key.key = before == 2 ? SDLK_UP : SDLK_DOWN;
    key.repeat = true;
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    const auto desired = before == 2 ? before - 1 : before + 1;
    EXPECT_EQ(view.object_details_combobox.selected_key(), desired);
    key.key = SDLK_RETURN;
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::none);
    key.repeat = false;
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::content_changed);
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_FALSE(view.object_details_combobox.is_active());
    ObjectDetailsSnapshot current;
    build_object_details(nw::kernel::runtime(), sound->handle(), current);
    ASSERT_LT(index, current.rows.size());
    EXPECT_EQ(current.rows[index].edit_value, desired);
    ASSERT_TRUE(workspace.undo(command).ok());
    build_object_details(nw::kernel::runtime(), sound->handle(), current);
    EXPECT_EQ(current.rows[index].edit_value, before);
    field->SetAttribute("data-row", "0tail");
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::none);
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientObjectWorkbench, NativeSoundComboOwnsPropertyAndOptionsAndCommitsOnce)
{
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    auto& runtime = nw::kernel::runtime();
    runtime.init_object_propsets(sound->handle());
    activate(sound->handle());
    const auto row = std::ranges::find(view.object_details.rows, ObjectDetailsEditorKind::sound_position, &ObjectDetailsRow::editor);
    ASSERT_NE(row, view.object_details.rows.end());
    const auto index = static_cast<uint32_t>(row - view.object_details.rows.begin());
    const auto before = row->edit_value;
    const auto field_id = "object_details_sound_position_field_" + std::to_string(index);
    document->SetInnerRML("<div id='object_workbench' class='object_workbench' style='position:absolute;left:0px;top:0px;width:600px;height:600px;'>"
                          "<div id='property_tree_rows' style='height:500px;width:600px;overflow:auto;'></div>"
                          "<div id='property_tree_count'></div><div id='object_details_combobox_popup' class='combobox_options combobox_popup object_details_combobox_popup'></div></div>");
    context->Update();
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    context->Update();
    auto* field = document->GetElementById(field_id);
    ASSERT_NE(field, nullptr);
    auto click = capture_object_workbench_click(field, {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(std::get<ObjectWorkbenchComboClick>(click->payload).kind, ObjectWorkbenchComboKind::sound_open);
    EXPECT_EQ(std::get<ObjectWorkbenchComboClick>(click->payload).property->current, before);
    const auto apply = [&](ObjectWorkbenchClick& input) {
        return apply_object_workbench_click(input, document, view, workspace, backend, shell, command);
    };
    document->SetInnerRML("<div id='object_workbench' class='object_workbench' style='position:absolute;left:0px;top:0px;width:600px;height:600px;'>"
                          "<button id='"
        + field_id + "' class='object_details_sound_position_field' data-row='" + std::to_string(index)
        + "' style='width:200px;height:40px;'>Placement</button><div id='object_details_combobox_popup' class='combobox_options combobox_popup object_details_combobox_popup'></div></div>");
    context->Update();
    auto effect = apply(*click);
    ASSERT_EQ(effect.finish, ObjectWorkbenchClickFinish::sound_combo);
    EXPECT_FALSE(effect.refresh_content);
    EXPECT_EQ(apply(*click).finish, ObjectWorkbenchClickFinish::none);
    finish_object_workbench_click(effect, *click, document, view, workspace, nw::kernel::resman().generation());
    EXPECT_EQ(context->GetFocusElement(), document->GetElementById(field_id));
    EXPECT_EQ(effect.finish, ObjectWorkbenchClickFinish::none);
    context->Update();
    ASSERT_TRUE(sync_object_details_combobox(document, view, workspace, true));
    context->Update();
    EXPECT_EQ(view.object_details_combobox.size(), 3);
    Rml::ElementList options;
    document->GetElementsByClassName(options, "combobox_option");
    ASSERT_EQ(options.size(), 3);
    const auto desired = (before + 1) % 3;
    const auto target = std::ranges::find_if(options, [&](Rml::Element* option) {
        return option->GetAttribute<Rml::String>("data-key", "") == std::to_string(desired);
    });
    ASSERT_NE(target, options.end());
    context->ProcessMouseMove(static_cast<int>((*target)->GetAbsoluteLeft() + (*target)->GetClientWidth() / 2),
        static_cast<int>((*target)->GetAbsoluteTop() + (*target)->GetClientHeight() / 2), 0);
    context->ProcessMouseButtonDown(0, 0);
    click = capture_object_workbench_click(*target, {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(std::get<ObjectWorkbenchComboClick>(click->payload).kind, ObjectWorkbenchComboKind::sound_select);
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    ClientInputDispatchState dispatch;
    ASSERT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset, ClientRmlForwardPhase::before_native, context, nullptr, event).performed);
    document->SetInnerRML("<p>Replacement after release</p>");
    effect = apply(*click);
    ASSERT_TRUE(effect.refresh_content);
    EXPECT_EQ(effect.finish, ObjectWorkbenchClickFinish::none);
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_FALSE(view.object_details_combobox.is_active());
    EXPECT_EQ(apply(*click).finish, ObjectWorkbenchClickFinish::none);
    EXPECT_FALSE(forward_client_input(dispatch, ClientRmlRecipient::toolset, ClientRmlForwardPhase::before_native, context, nullptr, event).performed);
    ObjectDetailsSnapshot current;
    build_object_details(runtime, sound->handle(), current);
    ASSERT_LT(index, current.rows.size());
    EXPECT_EQ(current.rows[index].edit_value, desired);
    ASSERT_TRUE(workspace.undo(command).ok());
    build_object_details(runtime, sound->handle(), current);
    EXPECT_EQ(current.rows[index].edit_value, before);
    ASSERT_TRUE(open_object_details_sound_position_combobox(document, view, workspace, index));
    document->SetInnerRML("<div id='object_details_combobox_popup'><button id='target' class='combobox_option' data-key='"
        + std::to_string(desired) + "'>Select</button></div>");
    click = capture_object_workbench_click(document->GetElementById("target"), {}, view, workspace,
        backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(std::get<ObjectWorkbenchComboClick>(click->payload).kind, ObjectWorkbenchComboKind::sound_select);
    const auto propset = runtime.find_propset_ref(row->propset_type, sound->handle());
    const auto* definition = runtime.get_struct_def(row->propset_type);
    ASSERT_NE(definition, nullptr);
    ASSERT_TRUE(runtime.write_struct_value_field(propset, definition, definition->field_index("positional"),
        nw::smalls::Value::make_int(desired == 0 ? 0 : 1)));
    ASSERT_TRUE(runtime.write_struct_value_field(propset, definition, definition->field_index("random_position"),
        nw::smalls::Value::make_int(desired == 2 ? 1 : 0)));
    EXPECT_EQ(object_mutation_state().epoch, std::get<ObjectWorkbenchComboClick>(click->payload).mutation_epoch);
    const auto logs = shell.output_lines.size();
    EXPECT_EQ(apply(*click).finish, ObjectWorkbenchClickFinish::none);
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_EQ(shell.output_lines.size(), logs);
}

TEST_F(ClientObjectWorkbench, NativeSpellComboKeepsFilterToggleAndRejectsChangedSourceFacts)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto& runtime = nw::kernel::runtime();
    runtime.add_module_path("stdlib/core");
    runtime.add_module_path("stdlib/nwn1");
    runtime.add_module_path("stdlib/toolset");
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/wizard_pm.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::spells;
    auto& creature = view.creature_view;
    rebuild_active_creature_spells(creature, actor->handle());
    ASSERT_EQ(creature.creature_spells.status, CreatureSpellViewStatus::ready);
    const auto target = object_workbench_target(view, workspace);
    const auto render = [&] {
        std::string markup;
        append_creature_spell_markup(markup, creature, target);
        append_creature_workbench_overlay_markup(markup, creature, target);
        document->SetInnerRML("<div id='object_workbench' class='object_workbench' style='position:absolute;left:0px;top:0px;height:500px;width:600px;'>" + markup + "</div>");
        context->Update();
    };
    const auto apply = [&](ObjectWorkbenchComboClick& click) {
        return apply_object_workbench_combo_click(click, document, view, workspace, backend, shell, command);
    };
    render();
    Rml::ElementList fields;
    document->GetElementsByClassName(fields, "creature_spell_filter_field");
    const auto field = std::ranges::find_if(fields, [](Rml::Element* element) {
        return element->GetAttribute<Rml::String>("data-filter", "") == "level";
    });
    ASSERT_NE(field, fields.end());
    auto click = capture_object_workbench_combo_click(*field, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, ObjectWorkbenchComboKind::spell_open);
    document->SetInnerRML("<p>Replacement</p>");
    ASSERT_EQ(apply(*click), ObjectWorkbenchComboEffect::spell_opened);
    EXPECT_TRUE(creature.creature_spell_combobox.popup_visible());
    render();
    ASSERT_TRUE(sync_creature_spell_filter_window(document, creature, target, true));
    context->Update();
    ASSERT_TRUE(sync_creature_spell_filter_window(document, creature, target, true));
    context->Update();
    EXPECT_EQ(creature.creature_spell_combobox.size(), 11);
    Rml::ElementList options;
    document->GetElementsByClassName(options, "combobox_option");
    ASSERT_FALSE(options.empty());
    auto option = std::ranges::find_if(options, [](Rml::Element* element) {
        return element->GetAttribute<Rml::String>("data-key", "") == "2";
    });
    ASSERT_NE(option, options.end());
    const auto captured = capture_object_workbench_combo_click(*option, view, workspace,
        backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(captured);
    ASSERT_EQ(captured->kind, ObjectWorkbenchComboKind::spell_select);
    for (const int partition : {0, 1, 2, 3, 4, 5}) {
        auto input = *captured;
        if (partition == 0) { ++input.module_generation; }
        if (partition == 1) { ++input.resource_generation; }
        if (partition == 2) { ++input.mutation_epoch; }
        if (partition == 3) { ++input.selected_class; }
        if (partition == 4) { creature.creature_spell_query = "changed"; }
        if (partition == 5) { creature.creature_spell_combobox.hide_popup(); }
        EXPECT_EQ(apply(input), ObjectWorkbenchComboEffect::none);
        creature.creature_spell_query.clear();
        (void)creature.creature_spell_combobox.show_popup();
    }
    click = *captured;
    document->SetInnerRML("<p>Replacement</p>");
    ASSERT_EQ(apply(*click), ObjectWorkbenchComboEffect::spell_selected);
    EXPECT_EQ(creature.creature_spell_level, 2);
    EXPECT_EQ(creature.creature_spell_filter_field, CreatureSpellFilterField::none);
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_TRUE(shell.output_lines.empty());
    render();
    fields.clear();
    document->GetElementsByClassName(fields, "creature_spell_filter_field");
    auto level_field = std::ranges::find_if(fields, [](Rml::Element* element) {
        return element->GetAttribute<Rml::String>("data-filter", "") == "level";
    });
    ASSERT_NE(level_field, fields.end());
    for (const bool visible : {true, false, true}) {
        click = capture_object_workbench_combo_click(*level_field, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
        ASSERT_TRUE(click);
        ASSERT_EQ(apply(*click), ObjectWorkbenchComboEffect::spell_opened);
        EXPECT_EQ(creature.creature_spell_combobox.popup_visible(), visible);
    }
    click = capture_object_workbench_combo_click(*level_field, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    workspace.open_tab("other", "Other", WorkspaceTabKind::preview);
    EXPECT_EQ(apply(*click), ObjectWorkbenchComboEffect::none);
}

TEST_F(ClientObjectWorkbench, NativeComboRejectsMalformedPressedControlsAndChangedOwner)
{
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    nw::kernel::runtime().init_object_propsets(sound->handle());
    activate(sound->handle());
    for (const auto* key : {"", "-1", "0tail", "2147483648"}) {
        document->SetInnerRML("<button id='target' class='object_details_sound_position_field' style='position:absolute;left:20px;top:20px;width:80px;height:40px;' data-row='"
            + std::string{key} + "'>Placement</button>");
        context->Update();
        auto* target = document->GetElementById("target");
        context->ProcessMouseMove(40, 40, 0);
        context->ProcessMouseButtonDown(0, 0);
        EXPECT_TRUE(target->IsPseudoClassSet("active"));
        auto click = capture_object_workbench_combo_click(target, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, ObjectWorkbenchComboKind::none);
        SDL_Event event{};
        event.type = SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.button = SDL_BUTTON_LEFT;
        ClientInputDispatchState dispatch;
        EXPECT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset, ClientRmlForwardPhase::before_native, context, nullptr, event).performed);
        EXPECT_FALSE(target->IsPseudoClassSet("active"));
        EXPECT_EQ(apply_object_workbench_combo_click(*click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::none);
    }
    const auto row = std::ranges::find(view.object_details.rows, ObjectDetailsEditorKind::sound_position, &ObjectDetailsRow::editor);
    ASSERT_NE(row, view.object_details.rows.end());
    const auto index = static_cast<uint32_t>(row - view.object_details.rows.begin());
    document->SetInnerRML("<button id='target' class='object_details_sound_position_field' data-row='" + std::to_string(index) + "'>Placement</button>");
    auto click = capture_object_workbench_combo_click(document->GetElementById("target"), view, workspace,
        backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, ObjectWorkbenchComboKind::sound_open);
    auto* other = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(other, nullptr);
    nw::kernel::runtime().init_object_propsets(other->handle());
    activate(other->handle());
    EXPECT_EQ(apply_object_workbench_combo_click(*click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::none);
    EXPECT_FALSE(focus_object_workbench_combo_field(document, *click, view, workspace));
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_TRUE(shell.output_lines.empty());
}

TEST_F(ClientObjectWorkbench, DetailsWindowsCacheAndRejectStaleActiveTabs)
{
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    nw::kernel::runtime().init_object_propsets(sound->handle());
    activate(sound->handle());
    ASSERT_TRUE(active_object_details_matches_tab(view, workspace));
    document->SetInnerRML("<div id='property_tree_rows' style='height:400px;width:600px;overflow:auto;'></div>"
                          "<div id='property_tree_count'></div><div id='object_details_combobox_popup'></div>");
    context->Update();
    EXPECT_TRUE(sync_object_details_window(document, view, workspace, true));
    context->Update();
    auto* list = document->GetElementById("property_tree_rows");
    ASSERT_NE(list, nullptr);
    auto* first = list->GetChild(0);
    EXPECT_FALSE(sync_object_details_window(document, view, workspace, false));
    EXPECT_EQ(first, list->GetChild(0));
    EXPECT_EQ(active_details_row_count(view, workspace), view.object_details.rows.size());
    EXPECT_FALSE(open_object_details_sound_position_combobox(document, view, workspace, UINT32_MAX));
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    EXPECT_FALSE(active_object_details_matches_tab(view, workspace));
    EXPECT_TRUE(sync_object_details_window(document, view, workspace, true));
    EXPECT_TRUE(list->GetInnerRML().empty());
    clear_object_workbench_snapshots(view);
    EXPECT_TRUE(view.object_details.rows.empty());
    EXPECT_EQ(view.details_list.total_rows(), 0);
}

TEST_F(ClientObjectWorkbench, EnterRenameCommitsOnceDespiteSynchronousBlur)
{
    auto* module = nw::kernel::objects().make<nw::Module>();
    ASSERT_NE(module, nullptr);
    module->locals.set_int("old", 5);
    activate(module->handle());
    document->SetInnerRML("<input id='variable' class='object_variable_name' type='text' data-name='old' data-type='1' value='new'/>");
    context->Update();
    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    context->AddEventListener("blur", &listener, true);
    const auto remove = create_scope_exit([&] {
        context->RemoveEventListener("change", &listener, false);
        context->RemoveEventListener("blur", &listener, true);
    });
    auto* input = document->GetElementById("variable");
    ASSERT_NE(input, nullptr);
    input->Focus();
    Rml::Dictionary params{{Rml::String{"linebreak"}, Rml::Variant{true}}};
    input->DispatchEvent("change", params);
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_FALSE(view.suppress_blur_commit);
    EXPECT_EQ(module->locals.get_int("old"), 0);
    EXPECT_EQ(module->locals.get_int("new"), 5);
    EXPECT_TRUE(std::none_of(shell.output_lines.begin(), shell.output_lines.end(),
        [](const auto& row) { return row.first == "error" || row.first == "warn"; }));
}

TEST_F(ClientObjectWorkbench, ActionLineEditEscapesAnyPreviewAndKeepsItsAction)
{
    document->SetInnerRML(render_rml_action_line_edit("A \"<&'", "Not set",
        "<button class='action_line_edit_action test_action' type='button'>Action</button>"));
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(
        document->GetFirstChild()->GetFirstChild());
    ASSERT_NE(input, nullptr);
    EXPECT_EQ(input->GetValue(), "A \"<&'");
    EXPECT_TRUE(input->IsDisabled());
    Rml::ElementList actions;
    document->GetElementsByClassName(actions, "test_action");
    ASSERT_EQ(actions.size(), 1u);
    EXPECT_EQ(actions.front()->GetInnerRML(), "Action");
}

TEST_F(ClientObjectWorkbench, ItemNamePreviewOpensLocalizedEditor)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    // Raw propset allocation is zeroed; authoring defaults belong to the profile.
    {
        const std::array item_initializations{nw::smalls::ProfileBlueprintInitialization{
            .object = item->handle(), .base_item = 0}};
        nw::String item_initialization_error;
        ASSERT_TRUE(nw::kernel::runtime().profile_initialize_blueprints(
            item_initializations, item_initialization_error))
            << item_initialization_error;
    }
    item->name.set_strref(1000);
    ASSERT_TRUE(item->name.add(nw::LanguageID::english, "Old <&>"));
    activate(item->handle());
    ASSERT_EQ(view.object_details.status, ObjectDetailsStatus::ready)
        << view.object_details.diagnostic;
    document->SetInnerRML("<div id='property_tree_rows' style='height:400px;width:600px;overflow:auto;'></div>"
                          "<div id='property_tree_count'></div>");
    context->Update();
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    context->Update();
    Rml::ElementList fields;
    document->GetElementsByClassName(fields, "action_line_edit_input");
    ASSERT_EQ(fields.size(), 2u);
    const auto name_field = std::ranges::find_if(fields, [](Rml::Element* field) {
        const auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(field);
        return input && input->GetValue() == "Old <&>";
    });
    ASSERT_NE(name_field, fields.end());
    auto* preview = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(*name_field);
    ASSERT_NE(preview, nullptr);
    EXPECT_EQ(preview->GetValue(), "Old <&>");
    EXPECT_TRUE(preview->IsDisabled());
    EXPECT_FLOAT_EQ(preview->GetLineHeight(), 17.0f);
    EXPECT_FLOAT_EQ(preview->GetBox().GetEdge(Rml::BoxArea::Padding, Rml::BoxEdge::Top), 2.0f);
    auto* inset = preview->GetParentNode();
    ASSERT_NE(inset, nullptr);
    EXPECT_NEAR(inset->GetAbsoluteTop() + inset->GetOffsetHeight() / 2.0f,
        preview->GetAbsoluteTop() + preview->GetOffsetHeight() / 2.0f, 1.0f);
    fields.clear();
    document->GetElementsByClassName(fields, "action_line_edit_action");
    ASSERT_EQ(fields.size(), 2u);
    const auto name_action = std::ranges::find_if(fields, [&](Rml::Element* field) {
        return field->GetParentNode() == preview->GetParentNode();
    });
    ASSERT_NE(name_action, fields.end());
    EXPECT_EQ((*name_action)->GetInnerRML(), "…");
    EXPECT_GT((*name_action)->GetOffsetWidth(), 0);
    EXPECT_LE((*name_action)->GetAbsoluteLeft() + (*name_action)->GetOffsetWidth(),
        preview->GetParentNode()->GetAbsoluteLeft()
            + preview->GetParentNode()->GetOffsetWidth() + 1);
    auto click = capture_object_workbench_surface_click(*name_action);
    ASSERT_TRUE(click);
    EXPECT_TRUE(apply_object_workbench_surface_click(*click, view, document, backend));
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::locstring);
    ASSERT_TRUE(view.locstring_row);
    EXPECT_EQ(view.object_details.rows[*view.locstring_row].editor,
        ObjectDetailsEditorKind::locstring);
    EXPECT_FALSE(view.locstring_language);
}

TEST_F(ClientObjectWorkbench, GenericObjectLocStringUsesSharedEditorTemplate)
{
    auto* waypoint = nw::kernel::objects().make<nw::Waypoint>();
    ASSERT_NE(waypoint, nullptr);
    nw::kernel::runtime().init_object_propsets(waypoint->handle());
    waypoint->name.set_strref(2);
    activate(waypoint->handle());
    ASSERT_EQ(view.object_details.status, ObjectDetailsStatus::ready)
        << view.object_details.diagnostic;

    std::string markup;
    append_object_workbench_markup(markup, view, workspace, backend);
    document->SetInnerRML(markup);
    context->Update();
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    context->Update();
    Rml::ElementList actions;
    document->GetElementsByClassName(actions, "action_line_edit_action");
    ASSERT_FALSE(actions.empty());
    const auto name_action = std::ranges::find_if(actions, [](Rml::Element* action) {
        auto* parent = action->GetParentNode();
        auto* input = parent
            ? rmlui_dynamic_cast<Rml::ElementFormControlInput*>(
                  parent->QuerySelector(".action_line_edit_input"))
            : nullptr;
        return input && input->GetValue() == "Bard";
    });
    ASSERT_NE(name_action, actions.end());
    auto click = capture_object_workbench_surface_click(*name_action);
    ASSERT_TRUE(click);
    ASSERT_TRUE(apply_object_workbench_surface_click(
        *click, view, document, backend));

    markup.clear();
    append_object_workbench_markup(markup, view, workspace, backend);
    EXPECT_NE(markup.find("<template src=\"object-locstring-editor\"></template>"),
        std::string::npos);
    EXPECT_EQ(markup.find("object_workbench_tab<template"), std::string::npos);
    document->SetInnerRML(markup);
    context->Update();
    hydrate_object_workbench(document, view, workspace);
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    context->Update();
    EXPECT_NE(document->GetElementById("object_locstring_rows"), nullptr);
    EXPECT_NE(document->GetElementById("object_locstring_language"), nullptr);
    EXPECT_EQ(document->GetElementById("object_locstring_resolved")
                  ->GetInnerRML(),
        "Bard");
}

TEST_F(ClientObjectWorkbench, ItemNameRefreshesWorkspaceTabTitle)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    item->name.set_strref(2);
    auto* tab = workspace.active_tab();
    ASSERT_NE(tab, nullptr);
    tab->detail = "blueprints/items/helmet.uti.json";
    ASSERT_TRUE(tab->document.adopt(item->handle()));
    WorkspaceViewState tabs;
    EXPECT_EQ(refresh_active_object_tab_title(workspace, nw::LanguageID::english), "Bard");
    EXPECT_EQ(tab->title, "Bard");
    refresh_workspace_tabs(document, tabs, workspace);
    context->Update();
    auto* track = document->GetElementById("workspace_tab_track");
    ASSERT_NE(track, nullptr);
    EXPECT_NE(track->GetInnerRML().find("Bard"), std::string::npos);

    item->name.set_strref(UINT32_MAX);
    ASSERT_TRUE(item->name.add(nw::LanguageID::english, "Renamed Item"));
    EXPECT_EQ(refresh_active_object_tab_title(workspace, nw::LanguageID::english), "Renamed Item");
    refresh_workspace_tabs(document, tabs, workspace);
    context->Update();
    track = document->GetElementById("workspace_tab_track");
    ASSERT_NE(track, nullptr);
    EXPECT_NE(track->GetInnerRML().find("Renamed Item"), std::string::npos);

    item->name.remove(nw::LanguageID::english);
    EXPECT_EQ(refresh_active_object_tab_title(workspace, nw::LanguageID::english), "helmet.uti.json");
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->name = nw::LocString{};
    ASSERT_TRUE(area->name.add(nw::LanguageID::english, "Renamed Area"));
    auto& area_tab = workspace.open_area_tab(
        "shared/areas/renamed.caf.json", "Area");
    ASSERT_TRUE(area_tab.document.adopt(area->handle()));
    EXPECT_EQ(refresh_active_object_tab_title(workspace,
                  nw::LanguageID::english),
        "Renamed Area");
    EXPECT_EQ(workspace.active_tab()->title, "Renamed Area");
    workspace.clear();
}

TEST_F(ClientObjectWorkbench, ModuleVariableValueControlCommitsRefreshesUndoesAndSaves)
{
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    const auto imported = import_module_project(
        "test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;
    nlohmann::json original;
    const auto module_path = project / "shared/module.ifo.json";
    {
        std::ifstream file{module_path};
        file >> original;
    }
    original["locals"]["score"]["integer"] = 7;
    original["locals"]["score"]["string"] = "preserved sibling";
    {
        std::ofstream file{module_path};
        file << original.dump();
    }
    const auto disconnect = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"demo", nw::path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_EQ(workspace.active_tab_id(), "home");
    command.active_tab_id = workspace.active_tab_id();
    auto* views = backend.server_views();
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(views && authoring);
    backend.bind_server_variables([&](const CommandInvocation& invocation, CommandContext& ctx) {
        return submit_workbench_variable_commands(view, workspace, backend, invocation, ctx);
    });
    const auto unbind_variables = create_scope_exit([&] { backend.bind_server_variables({}); });
    BrowserWorkbenchBindings bindings;
    std::string error;
    ASSERT_TRUE(load_browser_workbench_bindings(nw::kernel::runtime(), "toolset.ui", bindings, error)) << error;
    BrowserHome home;
    const auto release_home = create_scope_exit([&] {
        (void)cancel_browser_home(backend.server_session(), *views, view, workspace,
            nw::server::detail::network_time_ms(), home, error);
    });
    const auto pump_until = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            const auto now = nw::server::detail::network_time_ms();
            view.object_workbench_surface = ObjectWorkbenchSurface::variables;
            advance_browser_home(backend.server_session(), *views, backend.server_metadata(), view,
                workspace, bindings.titles, bindings.text, now, home);
            const auto& metadata = backend.server_metadata();
            if (authoring->variable_edit && metadata.phase == BrowserMetadataPhase::ready
                && (authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected)) {
                if (!begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], now, error)) {
                    ADD_FAILURE() << error;
                    return false;
                }
            }
            if (authoring->variable_edit) {
                const auto& edit = *authoring->variable_edit;
                const bool current = active_object_variables_match_tab(view, workspace)
                    && view.object_variables.object == edit.owner && view.object_variables_publication == edit.publication;
                if (!advance_browser_variable_edits(*authoring, current, now, error)) {
                    ADD_FAILURE() << error;
                    return false;
                }
            }
            if (ready()) { return true; }
            if (backend.server_session().phase == BrowserPhase::failed
                || home.phase == BrowserHomePhase::reset_required || home.phase == BrowserHomePhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ADD_FAILURE() << backend.server_session().diagnostic << " / " << home.diagnostic
                      << " / " << home.variables.diagnostic << " / " << authoring->diagnostic;
        return false;
    };
    const auto displayed = [&](int value) {
        return home.variables.phase == BrowserVariablesPhase::installed
            && std::ranges::any_of(view.object_variables.rows, [&](const auto& row) {
                   return row.variable.name == "score" && row.variable.type == ObjectVariableType::integer
                       && row.variable.integer == value;
               });
    };
    ASSERT_TRUE(pump_until([&] { return displayed(7); }));
    std::string markup;
    append_object_workbench_markup(markup, view, workspace, backend);
    document->GetElementById("workspace_content")->SetInnerRML(markup);
    context->Update();
    ASSERT_TRUE(sync_object_variable_window(document, view, workspace, true));
    Listener listener{*this};
    context->AddEventListener("blur", &listener, true);
    context->AddEventListener("change", &listener, true);
    const auto remove_listener = create_scope_exit([&] {
        context->RemoveEventListener("blur", &listener, true);
        context->RemoveEventListener("change", &listener, true);
    });
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(document->QuerySelector(".object_variable_value[data-name='score'][data-type='1']"));
    ASSERT_NE(input, nullptr);
    ASSERT_FALSE(input->HasAttribute("disabled"));
    const auto epoch = object_mutation_state().epoch;
    auto stale_remove = capture_object_workbench_command_click(document->QuerySelector(".object_variable_remove[data-name='score'][data-type='1']"), view, workspace, backend.module_generation());
    ASSERT_TRUE(stale_remove);
    input->SetValue("19");
    input->DispatchEvent(Rml::EventId::Blur, {});
    ASSERT_TRUE(authoring->variable_edit);
    ASSERT_TRUE(pump_until([&] { return !authoring->variable_edit && !authoring->pending
                                     && authoring->outcome && displayed(19); }));
    EXPECT_EQ(authoring->outcome->outcome.status, nw::server::WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    ASSERT_TRUE(backend.execute_command("command.undo", {}, command).ok());
    ASSERT_TRUE(pump_until([&] { return !authoring->pending && displayed(7); }));
    ASSERT_TRUE(backend.execute_command("command.redo", {}, command).ok());
    ASSERT_TRUE(pump_until([&] { return !authoring->pending && displayed(19); }));
    EXPECT_FALSE(execute_object_workbench_command_click(*stale_remove, view, workspace, backend, shell, command));
    EXPECT_FALSE(authoring->variable_edit);
    ASSERT_TRUE(sync_object_variable_window(document, view, workspace, true));
    auto* remove_button = document->QuerySelector(".object_variable_remove[data-name='score'][data-type='1']");
    ASSERT_NE(remove_button, nullptr);
    ASSERT_FALSE(remove_button->HasAttribute("disabled"));
    auto remove_click = capture_object_workbench_command_click(remove_button, view, workspace, backend.module_generation());
    ASSERT_TRUE(remove_click);
    ASSERT_TRUE(execute_object_workbench_command_click(*remove_click, view, workspace, backend, shell, command));
    ASSERT_TRUE(authoring->variable_edit);
    ASSERT_TRUE(pump_until([&] {
        return !authoring->variable_edit && !authoring->pending && home.variables.phase == BrowserVariablesPhase::installed
            && std::ranges::none_of(view.object_variables.rows, [](const auto& row) {
                   return row.variable.name == "score" && row.variable.type == ObjectVariableType::integer;
               });
    }));
    ASSERT_TRUE(backend.execute_command("command.undo", {}, command).ok());
    ASSERT_TRUE(pump_until([&] { return !authoring->pending && displayed(19); }));
    const auto assigned = backend.execute_command("object.variables.set_value", {"score", "integer", "31"}, command);
    ASSERT_EQ(assigned.status, CommandStatus::pending) << assigned.message;
    ASSERT_TRUE(pump_until([&] { return !authoring->variable_edit && !authoring->pending && displayed(31); }));
    const auto has_variable = [&](std::string_view name) {
        return std::ranges::any_of(view.object_variables.rows, [&](const auto& row) {
            return row.variable.name == name && row.variable.type == ObjectVariableType::integer && row.variable.integer == 0;
        });
    };
    for (const auto name : {"variable", "variable_2"}) {
        ASSERT_TRUE(sync_object_variable_window(document, view, workspace, true));
        auto* button = document->GetElementById("object_variable_add");
        ASSERT_NE(button, nullptr);
        ASSERT_FALSE(button->HasAttribute("disabled"));
        auto click = capture_object_workbench_command_click(button, view, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        ASSERT_TRUE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
        ASSERT_TRUE(pump_until([&] { return !authoring->variable_edit && !authoring->pending && has_variable(name); }));
    }
    ASSERT_TRUE(backend.execute_command("command.undo", {}, command).ok());
    ASSERT_TRUE(pump_until([&] { return !authoring->pending && !has_variable("variable_2") && has_variable("variable"); }));
    ASSERT_TRUE(sync_object_variable_window(document, view, workspace, true));
    auto* name_input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(document->QuerySelector(".object_variable_name[data-name='variable'][data-type='1']"));
    ASSERT_NE(name_input, nullptr);
    ASSERT_FALSE(name_input->HasAttribute("disabled"));
    name_input->SetValue("score");
    name_input->DispatchEvent(Rml::EventId::Change, {{"linebreak", Rml::Variant{true}}});
    ASSERT_TRUE(authoring->variable_edit);
    ASSERT_EQ(authoring->variable_edit->rows.size(), 2u);
    ASSERT_TRUE(pump_until([&] { return !authoring->variable_edit && !authoring->pending && has_variable("score_2") && !has_variable("variable"); }));
    ASSERT_TRUE(backend.execute_command("command.undo", {}, command).ok());
    ASSERT_TRUE(pump_until([&] { return !authoring->pending && !has_variable("score_2") && has_variable("variable"); }));
    ASSERT_TRUE(backend.execute_command("command.redo", {}, command).ok());
    ASSERT_TRUE(pump_until([&] { return !authoring->pending && has_variable("score_2") && !has_variable("variable"); }));
    const auto has_type = [&](std::string_view name, ObjectVariableType type) {
        return std::ranges::any_of(view.object_variables.rows, [&](const auto& row) {
            return row.variable.name == name && row.variable.type == type;
        });
    };
    const auto change_type = [&](int type) {
        EXPECT_TRUE(sync_object_variable_window(document, view, workspace, true));
        auto* button = document->QuerySelector(".object_variable_type[data-name='score'][data-type='" + std::to_string(type) + "']");
        EXPECT_NE(button, nullptr);
        if (!button) { return; }
        EXPECT_FALSE(button->HasAttribute("disabled"));
        auto click = capture_object_workbench_command_click(button, view, workspace, backend.module_generation());
        EXPECT_TRUE(click);
        if (click) { EXPECT_TRUE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command)); }
    };
    change_type(1);
    ASSERT_TRUE(pump_until([&] { return !authoring->variable_edit && !authoring->pending && has_type("score", ObjectVariableType::floating) && !displayed(31); }));
    ASSERT_TRUE(backend.execute_command("command.undo", {}, command).ok());
    ASSERT_TRUE(pump_until([&] { return !authoring->pending && displayed(31) && !has_type("score", ObjectVariableType::floating); }));
    ASSERT_TRUE(backend.execute_command("command.redo", {}, command).ok());
    ASSERT_TRUE(pump_until([&] { return !authoring->pending && has_type("score", ObjectVariableType::floating) && !displayed(31); }));
    change_type(2);
    ASSERT_TRUE(pump_until([&] { return !authoring->variable_edit && !authoring->pending && has_type("score_2", ObjectVariableType::string) && !has_type("score", ObjectVariableType::floating); }));
    EXPECT_TRUE(has_variable("score_2"));
    backend.bind_server_variables({});
    EXPECT_EQ(backend.execute_command("object.variables.remove", {"score", "integer"}, command).status, CommandStatus::rejected);
    EXPECT_FALSE(authoring->variable_edit);
    ASSERT_TRUE(cancel_browser_home(backend.server_session(), *views, view, workspace,
        nw::server::detail::network_time_ms(), home, error))
        << error;
    backend.disconnect_workspace();
    nlohmann::json saved;
    {
        std::ifstream file{module_path};
        file >> saved;
    }
    original["locals"]["score"].erase("integer");
    original["locals"]["score_2"]["integer"] = 0;
    original["locals"]["score_2"]["string"] = "";
    EXPECT_EQ(saved, original);
}

TEST_F(ClientObjectWorkbench, ModuleNameRefreshesHomeDetailsAndSaves)
{
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    const auto imported = import_module_project(
        "test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;
    const auto disconnect = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"demo", nw::path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_EQ(workspace.active_tab_id(), "home");
    command.active_tab_id = workspace.active_tab_id();
    auto* views = backend.server_views();
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(views && authoring);
    BrowserWorkbenchBindings bindings;
    std::string error;
    ASSERT_TRUE(load_browser_workbench_bindings(nw::kernel::runtime(), "toolset.ui", bindings, error)) << error;
    BrowserHome home;
    const auto release_home = create_scope_exit([&] {
        (void)cancel_browser_home(backend.server_session(), *views, view, workspace,
            nw::server::detail::network_time_ms(), home, error);
    });
    const auto pump_until = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            const auto now = nw::server::detail::network_time_ms();
            advance_browser_home(backend.server_session(), *views, backend.server_metadata(), view,
                workspace, bindings.titles, bindings.text, now, home);
            const auto& metadata = backend.server_metadata();
            if (selected_object_workbench_assignment(view) && metadata.phase == BrowserMetadataPhase::ready
                && (authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected)) {
                if (!begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], now, error)) {
                    ADD_FAILURE() << error;
                    return false;
                }
            }
            advance_object_workbench_authoring(view, workspace, *authoring, now);
            if (ready()) { return true; }
            if (backend.server_session().phase == BrowserPhase::failed
                || home.phase == BrowserHomePhase::reset_required
                || home.phase == BrowserHomePhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ADD_FAILURE() << backend.server_session().diagnostic << " / " << home.diagnostic
                      << " / " << authoring->diagnostic << " / text: " << view.locstring_diagnostic
                      << " received=" << view.locstring_received.has_value()
                      << " editable=" << view.locstring_authoring.editable
                      << " capture=" << (authoring->captured ? int(authoring->captured->status) : -1);
        return false;
    };
    ASSERT_TRUE(pump_until([&] { return view.object_details.external
                                     && view.object_details.status == ObjectDetailsStatus::ready; }));
    const std::string original_name = view.object_title;
    ASSERT_FALSE(original_name.empty());
    const auto name_row = std::ranges::find_if(view.object_details.rows, [&](const auto& row) {
        return view.object_details.text_view(row.authored_assignment) == "module_name";
    });
    ASSERT_NE(name_row, view.object_details.rows.end())
        << "Connected Home does not publish an authored module_name assignment";
    view.locstring_row = static_cast<uint32_t>(name_row - view.object_details.rows.begin());
    view.locstring_language = nw::LanguageID::english;
    view.object_workbench_surface = ObjectWorkbenchSurface::locstring;
    ASSERT_TRUE(pump_until([&] { return view.locstring_received.has_value() && view.locstring_authoring.editable; }));
    ASSERT_NO_FATAL_FAILURE(show_locstring_panel());
    Listener listener{*this};
    context->AddEventListener("blur", &listener, true);
    const auto remove_listener = create_scope_exit([&] { context->RemoveEventListener("blur", &listener, true); });
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("object_locstring_text"));
    ASSERT_NE(input, nullptr);
    ASSERT_FALSE(input->HasAttribute("disabled"));
    EXPECT_EQ(input->GetValue(), original_name);
    input->SetValue("New module");
    input->DispatchEvent(Rml::EventId::Blur, {});
    ASSERT_TRUE(authoring->pending);
    ASSERT_TRUE(pump_until([&] { return !authoring->pending && authoring->outcome
                                     && view.object_title == "New module"; }));
    EXPECT_EQ(authoring->outcome->outcome.status, nw::server::WorkspaceOutcomeStatus::committed);
    EXPECT_FALSE(workspace.active_tab()->dirty);
    EXPECT_EQ(workspace.undo_count(), 0u);
    BrowserViewState home_browser;
    std::string markup;
    ASSERT_TRUE(append_workspace_home_start_markup(markup, home_browser, backend, {}, "test", std::string_view{view.object_title}));
    EXPECT_NE(markup.find("New module"), std::string::npos);
    ASSERT_TRUE(backend.execute_command("command.undo", {}, command).ok());
    ASSERT_TRUE(pump_until([&] { return !authoring->pending && view.object_title == original_name; }));
    ASSERT_TRUE(backend.execute_command("command.redo", {}, command).ok());
    ASSERT_TRUE(pump_until([&] { return !authoring->pending && view.object_title == "New module"; }));
    ASSERT_TRUE(cancel_browser_home(backend.server_session(), *views, view, workspace,
        nw::server::detail::network_time_ms(), home, error))
        << error;
    backend.disconnect_workspace();
    std::ifstream saved_file{project / "shared/module.ifo.json"};
    nlohmann::json saved;
    saved_file >> saved;
    const auto& names = saved.at("name").at("strings");
    EXPECT_TRUE(std::ranges::any_of(names, [](const auto& row) {
        return row.at("lang") == 0 && row.at("string") == "New module";
    }));
}

TEST_F(ClientObjectWorkbench, StandaloneModuleNameRejectsWithoutJsonProject)
{
    workspace.open_tab("home", "Home", WorkspaceTabKind::home,
        false, false);
    command.active_tab_id = workspace.active_tab_id();
    auto* module = nw::kernel::objects().make<nw::Module>();
    ASSERT_NE(module, nullptr);
    module->name = nw::LocString{};
    ASSERT_TRUE(module->name.add(
        nw::LanguageID::english, "Standalone module"));
    activate(module->handle());
    const auto name_row = std::ranges::find_if(view.object_details.rows,
        [](const auto& row) {
            return row.locstring_storage
                == ObjectTextStorage::module_name;
        });
    ASSERT_NE(name_row, view.object_details.rows.end());
    const std::string row = std::to_string(
        name_row - view.object_details.rows.begin());
    const std::string language = std::to_string(
        nw::Language::to_runtime_id(nw::LanguageID::english, false));
    const auto rejected = backend.execute_command(
        "object.details.set_locstring_text",
        {row, language, "Standalone module", "Unsaved module"}, command);
    EXPECT_EQ(rejected.status, CommandStatus::rejected);
    EXPECT_NE(rejected.message.find("JSON module resource"),
        std::string::npos);
    EXPECT_EQ(module->name.get(nw::LanguageID::english),
        "Standalone module");
    ASSERT_NE(workspace.active_tab(), nullptr);
    EXPECT_FALSE(workspace.active_tab()->dirty);
}

TEST_F(ClientObjectWorkbench, ItemNamePanelEditsStrrefAndMultilineGenderVariants)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    // Raw propset allocation is zeroed; authoring defaults belong to the profile.
    {
        const std::array item_initializations{nw::smalls::ProfileBlueprintInitialization{
            .object = item->handle(), .base_item = 0}};
        nw::String item_initialization_error;
        ASSERT_TRUE(nw::kernel::runtime().profile_initialize_blueprints(
            item_initializations, item_initialization_error))
            << item_initialization_error;
    }
    item->name.set_strref(1000);
    ASSERT_TRUE(item->name.add(nw::LanguageID::english, "English name"));
    ASSERT_TRUE(item->name.add(nw::LanguageID::french, "French name"));
    activate(item->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::locstring;
    show_locstring_panel();

    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    context->AddEventListener("blur", &listener, true);
    context->AddEventListener("click", &listener, false);
    const auto remove = create_scope_exit([&] {
        context->RemoveEventListener("change", &listener, false);
        context->RemoveEventListener("blur", &listener, true);
        context->RemoveEventListener("click", &listener, false);
    });
    auto* selector = document->GetElementById("object_locstring_language");
    ASSERT_NE(selector, nullptr);
    EXPECT_NE(selector->GetInnerRML().find("String Reference"), std::string::npos);
    EXPECT_EQ(document->GetElementById("object_locstring_rows")
                  ->GetInnerRML()
                  .find("Default"),
        std::string::npos);
    Rml::ElementList fields;
    document->GetElementsByClassName(fields, "object_locstring_strref_input");
    ASSERT_EQ(fields.size(), 1u);
    auto* strref = rmlui_dynamic_cast<Rml::ElementFormControl*>(fields.front());
    ASSERT_NE(strref, nullptr);
    EXPECT_EQ(strref->GetValue(), "1000");
    EXPECT_NE(document->GetElementById("object_locstring_rows")->GetInnerRML().find("Silence"), std::string::npos);
    ASSERT_NE(document->GetElementById("object_locstring_text"), nullptr);
    EXPECT_TRUE(document->GetElementById("object_locstring_strref_editor")
            ->IsClassSet("active"));
    EXPECT_FALSE(document->GetElementById("object_locstring_text_editor")
            ->IsClassSet("active"));

    ASSERT_TRUE(select_locstring_source(1));
    EXPECT_EQ(view.locstring_language, nw::LanguageID::french);
    selector = document->GetElementById("object_locstring_language");
    ASSERT_NE(selector, nullptr);
    fields.clear();
    document->GetElementsByClassName(fields, "object_locstring_gender_toggle");
    ASSERT_EQ(fields.size(), 1u);
    auto* gender_button = fields.front();
    auto* gender_label = gender_button->GetPreviousSibling();
    auto* source_label = selector->GetPreviousSibling();
    ASSERT_NE(gender_label, nullptr);
    ASSERT_NE(source_label, nullptr);
    EXPECT_TRUE(gender_label->IsClassSet("object_locstring_section"));
    EXPECT_EQ(gender_label->GetComputedValues().font_family(), source_label->GetComputedValues().font_family());
    EXPECT_FLOAT_EQ(gender_label->GetComputedValues().font_size(), source_label->GetComputedValues().font_size());
    EXPECT_EQ(gender_label->GetComputedValues().color(), source_label->GetComputedValues().color());
    EXPECT_FLOAT_EQ(gender_button->GetComputedValues().font_size(), 12.0f);
    EXPECT_FLOAT_EQ(gender_button->GetLineHeight(), 28.0f);
    EXPECT_EQ(gender_button->GetInnerRML(), "Masculine");
    auto* button_text = gender_button->GetFirstChild();
    ASSERT_NE(button_text, nullptr);
    // Rml::ElementText places its offset at the text baseline (offset height 0);
    // recover the glyph vertical center from the active font metrics.
    const auto& metrics = Rml::GetFontEngineInterface()->GetFontMetrics(gender_button->GetFontFaceHandle());
    const float glyph_center = button_text->GetAbsoluteTop() - 0.5f * (metrics.ascent - metrics.descent);
    EXPECT_NEAR(glyph_center,
        gender_button->GetAbsoluteTop() + gender_button->GetOffsetHeight() / 2.0f, 1.0f);
    EXPECT_NEAR(fields.front()->GetAbsoluteLeft() + fields.front()->GetOffsetWidth(),
        selector->GetAbsoluteLeft() + selector->GetOffsetWidth(), 1.0f);
    auto* text = rmlui_dynamic_cast<Rml::ElementFormControl*>(
        document->GetElementById("object_locstring_text"));
    ASSERT_NE(text, nullptr);
    auto* authored_label = text->GetPreviousSibling();
    ASSERT_NE(authored_label, nullptr);
    EXPECT_EQ(authored_label->GetComputedValues().font_family(), source_label->GetComputedValues().font_family());
    EXPECT_FLOAT_EQ(authored_label->GetComputedValues().font_size(), source_label->GetComputedValues().font_size());
    EXPECT_EQ(authored_label->GetComputedValues().color(), source_label->GetComputedValues().color());
    EXPECT_EQ(text->GetValue(), "French name");
    ASSERT_TRUE(text->Focus());
    text->SetValue("Premiere ligne\nDeuxieme ligne");
    Rml::Dictionary params{{Rml::String{"linebreak"}, Rml::Variant{true}}};
    text->DispatchEvent("change", params);
    EXPECT_EQ(item->name.get(nw::LanguageID::french), "French name");
    fields.clear();
    document->GetElementsByClassName(fields, "object_locstring_apply_text");
    EXPECT_TRUE(fields.empty());
    EXPECT_EQ(document->GetElementById("object_locstring_rows")
                  ->GetInnerRML()
                  .find("Enter inserts a new line"),
        std::string::npos);
    text->Blur();
    EXPECT_EQ(item->name.get(nw::LanguageID::french), "Premiere ligne\nDeuxieme ligne");
    EXPECT_EQ(item->name.strref(), 1000u);
    EXPECT_EQ(workspace.undo_count(), 1);

    rebuild_object_workbench_snapshots(view, item->handle());
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    context->Update();
    fields.clear();
    document->GetElementsByClassName(fields, "object_locstring_gender_toggle");
    ASSERT_EQ(fields.size(), 1u);
    fields.front()->DispatchEvent("click", {});
    EXPECT_TRUE(view.locstring_feminine);
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    context->Update();
    text = rmlui_dynamic_cast<Rml::ElementFormControl*>(
        document->GetElementById("object_locstring_text"));
    ASSERT_NE(text, nullptr);
    EXPECT_TRUE(text->GetValue().empty());
    ASSERT_TRUE(text->Focus());
    text->SetValue("Nom feminin\nLigne deux");
    text->Blur();
    EXPECT_EQ(item->name.get(nw::LanguageID::french, true), "Nom feminin\nLigne deux");
    EXPECT_EQ(item->name.get(nw::LanguageID::french), "Premiere ligne\nDeuxieme ligne");

    rebuild_object_workbench_snapshots(view, item->handle());
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    context->Update();
    ASSERT_TRUE(select_locstring_source(-1));
    EXPECT_FALSE(view.locstring_language);
    fields.clear();
    document->GetElementsByClassName(fields, "object_locstring_strref_input");
    ASSERT_EQ(fields.size(), 1u);
    strref = rmlui_dynamic_cast<Rml::ElementFormControl*>(fields.front());
    ASSERT_NE(strref, nullptr);
    strref->SetValue("");
    fields.clear();
    document->GetElementsByClassName(fields, "object_locstring_apply_strref");
    EXPECT_TRUE(fields.empty());
    strref->DispatchEvent("change", params);
    EXPECT_EQ(item->name.strref(), UINT32_MAX);
    EXPECT_EQ(locstring_resting_value(item->name, nw::LanguageID::french),
        "Premiere ligne\nDeuxieme ligne");
    EXPECT_EQ(workspace.undo_count(), 3);
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, false));
    context->Update();
    fields.clear();
    document->GetElementsByClassName(fields, "object_locstring_strref_input");
    ASSERT_EQ(fields.size(), 1u);
    strref = rmlui_dynamic_cast<Rml::ElementFormControl*>(fields.front());
    ASSERT_NE(strref, nullptr);
    EXPECT_TRUE(strref->GetValue().empty());
    strref->SetValue("-2");
    selector = document->GetElementById("object_locstring_language");
    ASSERT_NE(selector, nullptr);
    EXPECT_FALSE(select_locstring_source(0));
    EXPECT_FALSE(view.locstring_language);
    EXPECT_NE(selector->GetInnerRML().find("String Reference"), std::string::npos);
    EXPECT_EQ(item->name.strref(), UINT32_MAX);

    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(item->name.strref(), 1000u);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_TRUE(item->name.get(nw::LanguageID::french, true).empty());
    ASSERT_TRUE(workspace.redo(command).ok());
    EXPECT_EQ(item->name.get(nw::LanguageID::french, true), "Nom feminin\nLigne deux");
    ASSERT_TRUE(workspace.redo(command).ok());
    EXPECT_EQ(item->name.strref(), UINT32_MAX);
}

TEST_F(ClientObjectWorkbench, ItemNameSourceChangeCommitsCurrentMultilineDraft)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    // Raw propset allocation is zeroed; authoring defaults belong to the profile.
    {
        const std::array item_initializations{nw::smalls::ProfileBlueprintInitialization{
            .object = item->handle(), .base_item = 0}};
        nw::String item_initialization_error;
        ASSERT_TRUE(nw::kernel::runtime().profile_initialize_blueprints(
            item_initializations, item_initialization_error))
            << item_initialization_error;
    }
    ASSERT_TRUE(item->name.add(nw::LanguageID::english, "English name"));
    ASSERT_TRUE(item->name.add(nw::LanguageID::french, "Nom francais"));
    activate(item->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::locstring;
    view.locstring_language = nw::LanguageID::english;
    show_locstring_panel();
    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    const auto remove = create_scope_exit([&] {
        context->RemoveEventListener("change", &listener, false);
    });
    auto* text = rmlui_dynamic_cast<Rml::ElementFormControl*>(
        document->GetElementById("object_locstring_text"));
    ASSERT_NE(text, nullptr);
    text->SetValue("English draft\nSecond line");
    ASSERT_TRUE(select_locstring_source(1));
    EXPECT_EQ(item->name.get(nw::LanguageID::english),
        "English draft\nSecond line");
    EXPECT_EQ(view.locstring_language, nw::LanguageID::french);
    EXPECT_EQ(workspace.undo_count(), 1);
    text = rmlui_dynamic_cast<Rml::ElementFormControl*>(
        document->GetElementById("object_locstring_text"));
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->GetValue(), "Nom francais");
}

TEST_F(ClientObjectWorkbench, ItemNameEscapeDiscardsMultilineDraft)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    // Raw propset allocation is zeroed; authoring defaults belong to the profile.
    {
        const std::array item_initializations{nw::smalls::ProfileBlueprintInitialization{
            .object = item->handle(), .base_item = 0}};
        nw::String item_initialization_error;
        ASSERT_TRUE(nw::kernel::runtime().profile_initialize_blueprints(
            item_initializations, item_initialization_error))
            << item_initialization_error;
    }
    ASSERT_TRUE(item->name.add(nw::LanguageID::english, "Original"));
    activate(item->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::locstring;
    view.locstring_language = nw::LanguageID::english;
    show_locstring_panel();
    Listener listener{*this};
    context->AddEventListener("blur", &listener, true);
    const auto remove = create_scope_exit([&] {
        context->RemoveEventListener("blur", &listener, true);
    });
    auto* text = rmlui_dynamic_cast<Rml::ElementFormControl*>(
        document->GetElementById("object_locstring_text"));
    ASSERT_NE(text, nullptr);
    ASSERT_TRUE(text->Focus());
    text->SetValue("Draft\nsecond line");
    SDL_KeyboardEvent key{};
    key.key = SDLK_ESCAPE;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document,
                  view, workspace, backend, shell, command),
        ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_EQ(item->name.get(nw::LanguageID::english), "Original");
    EXPECT_EQ(workspace.undo_count(), 0);
    text = rmlui_dynamic_cast<Rml::ElementFormControl*>(
        document->GetElementById("object_locstring_text"));
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->GetValue(), "Original");
}

TEST_F(ClientObjectWorkbench, ItemNameEscapeRestoresStrrefPreview)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    // Raw propset allocation is zeroed; authoring defaults belong to the profile.
    {
        const std::array item_initializations{nw::smalls::ProfileBlueprintInitialization{
            .object = item->handle(), .base_item = 0}};
        nw::String item_initialization_error;
        ASSERT_TRUE(nw::kernel::runtime().profile_initialize_blueprints(
            item_initializations, item_initialization_error))
            << item_initialization_error;
    }
    item->name.set_strref(2);
    activate(item->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::locstring;
    show_locstring_panel();
    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    context->AddEventListener("blur", &listener, true);
    const auto remove = create_scope_exit([&] {
        context->RemoveEventListener("change", &listener, false);
        context->RemoveEventListener("blur", &listener, true);
    });
    Rml::ElementList fields;
    document->GetElementsByClassName(fields, "object_locstring_strref_input");
    ASSERT_EQ(fields.size(), 1u);
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(fields.front());
    ASSERT_NE(input, nullptr);
    ASSERT_TRUE(input->Focus());
    input->SetValue("1000");
    input->DispatchEvent("change", {});
    auto* preview = document->GetElementById("object_locstring_resolved");
    ASSERT_NE(preview, nullptr);
    EXPECT_EQ(preview->GetInnerRML(), "Silence");
    SDL_KeyboardEvent key{};
    key.key = SDLK_ESCAPE;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document,
                  view, workspace, backend, shell, command),
        ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_EQ(item->name.strref(), 2u);
    EXPECT_EQ(workspace.undo_count(), 0);
    preview = document->GetElementById("object_locstring_resolved");
    ASSERT_NE(preview, nullptr);
    EXPECT_EQ(preview->GetInnerRML(), "Bard");
}

TEST_F(ClientObjectWorkbench, ItemNameSaveShortcutCommitsFocusedDraft)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    // Raw propset allocation is zeroed; authoring defaults belong to the profile.
    {
        const std::array item_initializations{nw::smalls::ProfileBlueprintInitialization{
            .object = item->handle(), .base_item = 0}};
        nw::String item_initialization_error;
        ASSERT_TRUE(nw::kernel::runtime().profile_initialize_blueprints(
            item_initializations, item_initialization_error))
            << item_initialization_error;
    }
    ASSERT_TRUE(item->name.add(nw::LanguageID::english, "Original"));
    activate(item->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::locstring;
    view.locstring_language = nw::LanguageID::english;
    show_locstring_panel();
    Listener listener{*this};
    context->AddEventListener("blur", &listener, true);
    const auto remove = create_scope_exit([&] {
        context->RemoveEventListener("blur", &listener, true);
    });
    auto* text = rmlui_dynamic_cast<Rml::ElementFormControl*>(
        document->GetElementById("object_locstring_text"));
    ASSERT_NE(text, nullptr);
    ASSERT_TRUE(text->Focus());
    text->SetValue("Saved\nsecond line");
    SDL_KeyboardEvent key{};
    key.key = SDLK_S;
    key.mod = SDL_KMOD_CTRL;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document,
                  view, workspace, backend, shell, command),
        ObjectWorkbenchFieldKeyEffect::none);
    EXPECT_EQ(item->name.get(nw::LanguageID::english), "Saved\nsecond line");
    EXPECT_EQ(workspace.undo_count(), 1);

    view.locstring_language.reset();
    view.locstring_panel_rendered = false;
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, false));
    context->Update();
    Rml::ElementList fields;
    document->GetElementsByClassName(fields, "object_locstring_strref_input");
    ASSERT_EQ(fields.size(), 1u);
    auto* strref = rmlui_dynamic_cast<Rml::ElementFormControl*>(fields.front());
    ASSERT_NE(strref, nullptr);
    ASSERT_TRUE(strref->Focus());
    strref->SetValue("2");
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document,
                  view, workspace, backend, shell, command),
        ObjectWorkbenchFieldKeyEffect::none);
    EXPECT_EQ(item->name.strref(), 2u);
    EXPECT_EQ(workspace.undo_count(), 2);
}

TEST_F(ClientObjectWorkbench, ItemNameStrrefCommitsOnBlurAndPreviewFillsRow)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    // Raw propset allocation is zeroed; authoring defaults belong to the profile.
    {
        const std::array item_initializations{nw::smalls::ProfileBlueprintInitialization{
            .object = item->handle(), .base_item = 0}};
        nw::String item_initialization_error;
        ASSERT_TRUE(nw::kernel::runtime().profile_initialize_blueprints(
            item_initializations, item_initialization_error))
            << item_initialization_error;
    }
    item->name.set_strref(1000);
    activate(item->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::locstring;
    show_locstring_panel();
    Listener listener{*this};
    context->AddEventListener("blur", &listener, true);
    const auto remove = create_scope_exit([&] {
        context->RemoveEventListener("blur", &listener, true);
    });
    Rml::ElementList fields;
    document->GetElementsByClassName(fields, "object_locstring_strref_input");
    ASSERT_EQ(fields.size(), 1u);
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(fields.front());
    ASSERT_NE(input, nullptr);
    EXPECT_GT(input->GetOffsetWidth(), 300);
    EXPECT_EQ(document->GetElementById("object_locstring_rows")
                  ->GetInnerRML()
                  .find("Apply strref"),
        std::string::npos);
    input->SetValue("2");
    input->DispatchEvent("blur", {});
    EXPECT_EQ(item->name.strref(), 2u);
    EXPECT_EQ(workspace.undo_count(), 1);
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, false));
    context->Update();
    fields.clear();
    document->GetElementsByClassName(fields, "object_locstring_preview_label");
    ASSERT_EQ(fields.size(), 1u);
    auto* label = fields.front();
    fields.clear();
    document->GetElementsByClassName(fields, "object_locstring_resolved");
    ASSERT_EQ(fields.size(), 1u);
    auto* preview = fields.front();
    EXPECT_EQ(preview->GetInnerRML(), "Bard");
    EXPECT_GT(preview->GetOffsetWidth(), 300);
    EXPECT_GE(preview->GetAbsoluteTop(), label->GetAbsoluteTop() + label->GetOffsetHeight());
    fields.clear();
    document->GetElementsByClassName(fields, "object_locstring_strref_input");
    ASSERT_EQ(fields.size(), 1u);
    input = rmlui_dynamic_cast<Rml::ElementFormControl*>(fields.front());
    ASSERT_NE(input, nullptr);
    input->SetValue("4294967296");
    input->DispatchEvent("blur", {});
    EXPECT_EQ(item->name.strref(), 2u);
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(input->GetValue(), "2");
}

TEST_F(ClientObjectWorkbench, ItemNameStrrefInputEnforcesNumericBounds)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    // Raw propset allocation is zeroed; authoring defaults belong to the profile.
    {
        const std::array item_initializations{nw::smalls::ProfileBlueprintInitialization{
            .object = item->handle(), .base_item = 0}};
        nw::String item_initialization_error;
        ASSERT_TRUE(nw::kernel::runtime().profile_initialize_blueprints(
            item_initializations, item_initialization_error))
            << item_initialization_error;
    }
    item->name.set_strref(2);
    activate(item->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::locstring;
    show_locstring_panel();
    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    context->AddEventListener("blur", &listener, true);
    const auto remove = create_scope_exit([&] {
        context->RemoveEventListener("change", &listener, false);
        context->RemoveEventListener("blur", &listener, true);
    });
    Rml::ElementList fields;
    document->GetElementsByClassName(fields, "object_locstring_strref_input");
    ASSERT_EQ(fields.size(), 1u);
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(fields.front());
    ASSERT_NE(input, nullptr);
    const auto row = input->GetAttribute<Rml::String>("data-row", "");
    auto* preview = document->GetElementById("object_locstring_resolved");
    ASSERT_NE(preview, nullptr);
    EXPECT_GE(preview->GetOffsetHeight(), 180);
    EXPECT_EQ(preview->GetInnerRML(), "Bard");
    input->SetValue("1000");
    input->DispatchEvent("change", {});
    EXPECT_EQ(preview->GetInnerRML(), "Silence");
    EXPECT_EQ(item->name.strref(), 2u);
    EXPECT_EQ(workspace.undo_count(), 0);
    input->SetValue("2");
    input->DispatchEvent("change", {});
    EXPECT_EQ(preview->GetInnerRML(), "Bard");
    input->SetValue("4294967295");
    input->DispatchEvent("change", {});
    EXPECT_EQ(input->GetValue(), "2");
    EXPECT_EQ(preview->GetInnerRML(), "Bard");
    input->SetValue("-2");
    input->DispatchEvent("change", {});
    EXPECT_EQ(input->GetValue(), "2");
    input->SetValue("-");
    input->DispatchEvent("change", {});
    EXPECT_EQ(input->GetValue(), "2");
    EXPECT_EQ(preview->GetInnerRML(), "Bard");
    input->DispatchEvent("blur", {});
    EXPECT_EQ(input->GetValue(), "2");
    EXPECT_EQ(preview->GetInnerRML(), "Bard");
    EXPECT_EQ(workspace.undo_count(), 0);

    input->SetValue("4294967294");
    input->DispatchEvent("change", {});
    input->DispatchEvent("blur", {});
    EXPECT_EQ(item->name.strref(), UINT32_MAX - 1u);
    EXPECT_EQ(workspace.undo_count(), 1);
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, false));
    context->Update();
    fields.clear();
    document->GetElementsByClassName(fields, "object_locstring_strref_input");
    ASSERT_EQ(fields.size(), 1u);
    input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(fields.front());
    ASSERT_NE(input, nullptr);
    preview = document->GetElementById("object_locstring_resolved");
    ASSERT_NE(preview, nullptr);
    input->SetValue("");
    input->DispatchEvent("change", {});
    EXPECT_EQ(preview->GetInnerRML(), "No TLK text to preview.");
    EXPECT_EQ(item->name.strref(), UINT32_MAX - 1u);
    input->DispatchEvent("blur", {});
    EXPECT_EQ(item->name.strref(), UINT32_MAX);
    EXPECT_EQ(workspace.undo_count(), 2);
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, false));
    context->Update();
    fields.clear();
    document->GetElementsByClassName(fields, "object_locstring_strref_input");
    ASSERT_EQ(fields.size(), 1u);
    input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(fields.front());
    ASSERT_NE(input, nullptr);
    EXPECT_TRUE(input->GetValue().empty());
    const auto invalid = backend.execute_command("object.details.set_locstring_strref",
        {row, std::to_string(UINT32_MAX), "4294967295"}, command);
    EXPECT_EQ(invalid.status, CommandStatus::rejected);
    const auto negative = backend.execute_command("object.details.set_locstring_strref",
        {row, std::to_string(UINT32_MAX), "-1"}, command);
    EXPECT_EQ(negative.status, CommandStatus::rejected);
    EXPECT_EQ(item->name.strref(), UINT32_MAX);
    EXPECT_EQ(workspace.undo_count(), 2);
}

TEST_F(ClientObjectWorkbench, ItemNameSourceUsesStyledComboboxKeyboardPath)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    // Raw propset allocation is zeroed; authoring defaults belong to the profile.
    {
        const std::array item_initializations{nw::smalls::ProfileBlueprintInitialization{
            .object = item->handle(), .base_item = 0}};
        nw::String item_initialization_error;
        ASSERT_TRUE(nw::kernel::runtime().profile_initialize_blueprints(
            item_initializations, item_initialization_error))
            << item_initialization_error;
    }
    item->name.set_strref(1000);
    activate(item->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::locstring;
    show_locstring_panel();
    auto* field = document->GetElementById("object_locstring_language");
    ASSERT_NE(field, nullptr);
    ASSERT_TRUE(field->Focus());
    SDL_KeyboardEvent key{};
    key.key = SDLK_RETURN;
    const auto handle = [&] {
        return handle_object_workbench_field_key(key, context, document,
            view, workspace, backend, shell, command);
    };
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    ASSERT_TRUE(view.object_details_combobox.is_active());
    EXPECT_EQ(view.object_details_combobox.size(), 11u);
    EXPECT_EQ(view.object_details_combobox.selected_key(), -1);
    auto* popup = document->GetElementById("object_details_combobox_popup");
    ASSERT_NE(popup, nullptr);
    EXPECT_TRUE(popup->IsClassSet("active"));
    EXPECT_NE(popup->GetInnerRML().find("String Reference"), std::string::npos);
    context->Update();
    EXPECT_GT(popup->GetOffsetHeight(), 0);
    EXPECT_GE(popup->GetAbsoluteTop(),
        field->GetAbsoluteTop() + field->GetOffsetHeight());
    key.key = SDLK_DOWN;
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_EQ(view.object_details_combobox.selected_key(), 0);
    key.key = SDLK_RETURN;
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::content_changed);
    EXPECT_EQ(view.locstring_language, nw::LanguageID::english);
    EXPECT_FALSE(view.object_details_combobox.is_active());
    EXPECT_EQ(workspace.undo_count(), 0);
    (void)sync_object_details_window(document, view, workspace, false);
    EXPECT_NE(document->GetElementById("object_locstring_language")
                  ->GetInnerRML()
                  .find("English"),
        std::string::npos);
}

TEST_F(ClientObjectWorkbench, VariableWindowsPreserveUtf8RowsAndSkipInactiveSurfaces)
{
    auto* module = nw::kernel::objects().make<nw::Module>();
    ASSERT_NE(module, nullptr);
    nw::kernel::runtime().init_object_propsets(module->handle());
    module->locals.set_string("label", "café <&>");
    module->locals.set_int("count", 2);
    activate(module->handle());
    ASSERT_FALSE(active_object_variables_match_tab(view, workspace));
    document->SetInnerRML("<div id='object_variable_rows' style='height:200px;width:600px;overflow:auto;'></div>"
                          "<div id='object_variable_count'></div>");
    context->Update();
    EXPECT_FALSE(sync_object_variable_window(document, view, workspace, true));
    select_surface(ObjectWorkbenchSurface::variables);
    ASSERT_TRUE(active_object_variables_match_tab(view, workspace));
    EXPECT_TRUE(sync_object_variable_window(document, view, workspace, true));
    context->Update();
    auto* list = document->GetElementById("object_variable_rows");
    ASSERT_NE(list, nullptr);
    Rml::ElementList values;
    list->GetElementsByClassName(values, "object_variable_value");
    EXPECT_TRUE(std::any_of(values.begin(), values.end(), [](Rml::Element* element) {
        auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(element);
        return input && input->GetValue() == "café <&>";
    }));
    EXPECT_EQ(document->GetElementById("object_variable_count")->GetInnerRML(), "2");
    auto* first = list->GetChild(0);
    EXPECT_FALSE(sync_object_variable_window(document, view, workspace, false));
    EXPECT_EQ(list->GetChild(0), first);
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    EXPECT_FALSE(active_object_variables_match_tab(view, workspace));
    EXPECT_TRUE(sync_object_variable_window(document, view, workspace, true));
    EXPECT_TRUE(list->GetInnerRML().empty());
}

TEST_F(ClientObjectWorkbench, TypedVariableInspectionDisablesMutationsAndKeepsValuesVisible)
{
    auto* module = nw::kernel::objects().make<nw::Module>();
    ASSERT_NE(module, nullptr);
    module->locals.set_string("label", "café <&>");
    activate(module->handle());
    select_surface(ObjectWorkbenchSurface::variables);
    std::string markup;
    append_object_workbench_markup(markup, view, workspace, backend);
    document->SetInnerRML(markup);
    context->Update();
    ASSERT_TRUE(sync_object_variable_window(document, view, workspace, true));
    auto* add = document->GetElementById("object_variable_add");
    ASSERT_NE(add, nullptr);
    auto pending = capture_object_workbench_command_click(add, view, workspace, backend.module_generation());
    ASSERT_TRUE(pending);
    EXPECT_FALSE(add->HasAttribute("disabled"));
    const nw::ScalarVariableSelection selection{module->handle()};
    nw::ScalarVariablePage page;
    std::string error;
    ASSERT_TRUE(nw::capture_scalar_variables(nw::kernel::objects(), {&selection, 1}, {&page, 1}, error)) << error;
    ObjectVariablePagePresentation presentation;
    ASSERT_TRUE(build_object_variable_presentations({&page, 1}, {&presentation, 1}, error)) << error;
    view.object_variables = std::move(presentation.snapshot);
    // The number of rows and viewport did not change; read-only is part of the render key.
    ASSERT_TRUE(sync_object_variable_window(document, view, workspace, false));
    EXPECT_TRUE(add->HasAttribute("disabled"));
    EXPECT_FALSE(capture_object_workbench_command_click(add, view, workspace, backend.module_generation()));
    EXPECT_FALSE(execute_object_workbench_command_click(*pending, view, workspace, backend, shell, command));
    for (const auto* name : {"object_variable_name", "object_variable_value", "object_variable_type", "object_variable_remove"}) {
        Rml::ElementList controls;
        document->GetElementsByClassName(controls, name);
        ASSERT_EQ(controls.size(), 1u) << name;
        EXPECT_TRUE(controls[0]->HasAttribute("disabled")) << name;
        EXPECT_FALSE(capture_object_workbench_command_click(controls[0], view, workspace, backend.module_generation())) << name;
    }
    Rml::ElementList values;
    document->GetElementsByClassName(values, "object_variable_value");
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(values.front());
    ASSERT_NE(input, nullptr);
    EXPECT_EQ(input->GetValue(), "café <&>");
    EXPECT_EQ(input->GetAttribute<Rml::String>("title", ""), "Read-only inspection");
    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    const auto remove = create_scope_exit([&] { context->RemoveEventListener("change", &listener, false); });
    // A synthetic event cannot bypass the snapshot's read-only state.
    input->RemoveAttribute("disabled");
    input->SetValue("changed");
    input->DispatchEvent("change", {{Rml::String{"linebreak"}, Rml::Variant{true}}});
    EXPECT_EQ(module->locals.get_string("label"), "café <&>");
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_FALSE(workspace.active_tab()->dirty);

    select_surface(ObjectWorkbenchSurface::details);
    select_surface(ObjectWorkbenchSurface::variables);
    ASSERT_TRUE(refresh_object_workbench_snapshots(view, module->handle()));
    EXPECT_TRUE(view.object_variables.read_only);
    ASSERT_EQ(view.object_variables.rows.size(), 1u);
    EXPECT_EQ(view.object_variables.rows.front().variable.string, "café <&>");

    snapshot_object_variables(module->handle(), view.object_variables);
    ASSERT_TRUE(sync_object_variable_window(document, view, workspace, false));
    EXPECT_FALSE(add->HasAttribute("disabled"));
    workspace.read_only = true;
    ASSERT_TRUE(sync_object_variable_window(document, view, workspace, false));
    EXPECT_TRUE(add->HasAttribute("disabled"));
    EXPECT_FALSE(capture_object_workbench_command_click(add, view, workspace, backend.module_generation()));
}

TEST_F(ClientObjectWorkbench, NumericPrefixRejectsInvalidInsertedText)
{
    document->SetInnerRML("<input id='variable' class='object_variable_value' type='text' data-type='1' data-last-valid='12' value='12'/>");
    context->Update();
    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    const auto remove = create_scope_exit([&] { context->RemoveEventListener("change", &listener, false); });
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById("variable"));
    ASSERT_NE(input, nullptr);
    input->Focus();
    input->SetValue("12x");
    context->Update();
    input->SetSelectionRange(3, 3);
    input->DispatchEvent("change", {});
    EXPECT_EQ(input->GetValue(), "12");
    int cursor = 0;
    input->GetSelection(&cursor, nullptr, nullptr);
    EXPECT_EQ(cursor, 2);
    input->SetValue("-");
    context->Update();
    input->DispatchEvent("change", {});
    EXPECT_EQ(input->GetAttribute<Rml::String>("data-last-valid", ""), "-");
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientObjectWorkbench, SoundGestureCannotCommitAgainstTheReplacementObject)
{
    auto* first = nw::kernel::objects().make<nw::Sound>();
    auto* second = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    auto& runtime = nw::kernel::runtime();
    runtime.init_object_propsets(first->handle());
    runtime.init_object_propsets(second->handle());
    activate(first->handle());
    ASSERT_EQ(view.object_details.status, ObjectDetailsStatus::ready) << view.object_details.diagnostic;
    const auto volume = std::find_if(view.object_details.rows.begin(), view.object_details.rows.end(),
        [](const auto& row) { return row.editor == ObjectDetailsEditorKind::sound_volume; });
    ASSERT_NE(volume, view.object_details.rows.end());
    const auto row = static_cast<uint32_t>(volume - view.object_details.rows.begin());
    const auto before = volume->edit_value;
    document->SetInnerRML("<input id='volume' class='object_details_sound_volume' type='range' min='0' max='10' data-row='"
        + std::to_string(row) + "' data-current='" + std::to_string(before) + "'/>");
    context->Update();
    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    const auto remove = create_scope_exit([&] { context->RemoveEventListener("change", &listener, false); });
    Rml::Dictionary params{{Rml::String{"value"}, Rml::Variant{7.0f}}};
    document->GetElementById("volume")->DispatchEvent("change", params);
    ASSERT_TRUE(view.pending_sound_volume);
    EXPECT_EQ(workspace.undo_count(), 0);
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    activate(second->handle());
    ASSERT_EQ(view.object_details.rows[row].edit_value, before);
    EXPECT_FALSE(commit_object_workbench_sound_volume(view, workspace, backend, shell, command));
    EXPECT_FALSE(view.pending_sound_volume);
    ObjectDetailsSnapshot snapshot;
    build_object_details(runtime, second->handle(), snapshot);
    EXPECT_EQ(snapshot.rows[row].edit_value, before);
    build_object_details(runtime, first->handle(), snapshot);
    EXPECT_EQ(snapshot.rows[row].edit_value, before);
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientObjectWorkbench, SoundGestureCoalescesAndRejectsStaleOrInvalidInputs)
{
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    auto& runtime = nw::kernel::runtime();
    runtime.init_object_propsets(sound->handle());
    activate(sound->handle());
    const auto volume = std::find_if(view.object_details.rows.begin(), view.object_details.rows.end(),
        [](const auto& row) { return row.editor == ObjectDetailsEditorKind::sound_volume; });
    ASSERT_NE(volume, view.object_details.rows.end());
    const auto row = static_cast<uint32_t>(volume - view.object_details.rows.begin());
    const auto before = volume->edit_value;
    document->SetInnerRML("<input id='volume' class='object_details_sound_volume' type='range' min='0' max='10' data-row='"
        + std::to_string(row) + "' data-current='" + std::to_string(before) + "'/>");
    context->Update();
    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    const auto remove = create_scope_exit([&] { context->RemoveEventListener("change", &listener, false); });
    auto* input = document->GetElementById("volume");
    ASSERT_NE(input, nullptr);
    const auto stage = [&](float value) {
        Rml::Dictionary params{{Rml::String{"value"}, Rml::Variant{value}}};
        input->DispatchEvent("change", params);
    };
    stage(3);
    stage(7);
    ASSERT_TRUE(view.pending_sound_volume);
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_TRUE(commit_object_workbench_sound_volume(view, workspace, backend, shell, command));
    EXPECT_FALSE(commit_object_workbench_sound_volume(view, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 1);
    rebuild_object_workbench_snapshots(view, sound->handle());
    EXPECT_EQ(view.object_details.rows[row].edit_value, *sound_volume_storage_value(7));
    EXPECT_TRUE(workspace.undo(command).ok());
    rebuild_object_workbench_snapshots(view, sound->handle());
    EXPECT_EQ(view.object_details.rows[row].edit_value, before);
    stage(7);
    view.object_details.rows[row].edit_value = before + 1;
    EXPECT_FALSE(commit_object_workbench_sound_volume(view, workspace, backend, shell, command));
    rebuild_object_workbench_snapshots(view, sound->handle());

    auto* replacement = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(replacement, nullptr);
    runtime.init_object_propsets(replacement->handle());
    stage(7);
    smalls_rmlui_host().publish_active_object(replacement->handle());
    const auto log_rows = shell.output_lines.size();
    EXPECT_FALSE(commit_object_workbench_sound_volume(view, workspace, backend, shell, command));
    EXPECT_EQ(shell.output_lines.size(), log_rows);
    ObjectDetailsSnapshot replacement_snapshot;
    build_object_details(runtime, replacement->handle(), replacement_snapshot);
    EXPECT_EQ(replacement_snapshot.rows[row].edit_value, before);
    smalls_rmlui_host().publish_active_object(sound->handle());

    for (float invalid : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
             std::numeric_limits<float>::max(), -1.0f, 11.0f, 3.5f}) {
        stage(7);
        ASSERT_TRUE(view.pending_sound_volume);
        stage(invalid);
        EXPECT_FALSE(view.pending_sound_volume);
        EXPECT_FALSE(commit_object_workbench_sound_volume(view, workspace, backend, shell, command));
    }
    stage(7);
    clear_object_workbench_snapshots(view);
    EXPECT_FALSE(view.pending_sound_volume);
    EXPECT_FALSE(commit_object_workbench_sound_volume(view, workspace, backend, shell, command));
    activate(sound->handle());
    stage(7);
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    command.active_tab_id = workspace.active_tab_id();
    EXPECT_FALSE(commit_object_workbench_sound_volume(view, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 0);
    ObjectDetailsSnapshot snapshot;
    build_object_details(runtime, sound->handle(), snapshot);
    EXPECT_EQ(snapshot.rows[row].edit_value, before);
}

class ClientCreatureWorkbench : public ClientObjectWorkbench { };

TEST_F(ClientCreatureWorkbench, NamedClassesRenderReadOnlyAndRejectPreviouslyCapturedCommands)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    nw::kernel::runtime().add_module_path("stdlib/toolset");
    ASSERT_NE(nw::kernel::runtime().load_module("toolset.ui"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    select_surface(ObjectWorkbenchSurface::classes);
    const auto target = object_workbench_target(view, workspace);
    const auto render = [&] {
        std::string markup;
        append_creature_classes_markup(markup, view.creature_view, target);
        document->SetInnerRML("<div style='width:320px;'>" + markup + "</div>");
        context->Update();
    };
    render();
    auto* remove = document->QuerySelector(".creature_class_remove[data-slot='0']");
    auto* field = document->GetElementById("creature_class_field_0");
    ASSERT_NE(remove, nullptr);
    ASSERT_NE(field, nullptr);
    auto command_click = capture_creature_workbench_command_click(remove, view.creature_view, target, workspace, backend.module_generation());
    ASSERT_TRUE(command_click);
    ASSERT_EQ(command_click->kind, CreatureWorkbenchCommandKind::remove_class);
    auto combo_click = capture_object_workbench_combo_click(field, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(combo_click);
    ASSERT_EQ(combo_click->kind, ObjectWorkbenchComboKind::class_open);
    const auto before = editable_creature_class_slots(nw::kernel::runtime(), actor->handle());
    const auto epoch = object_mutation_state().epoch;
    const auto undo = workspace.undo_count();
    const nw::NamedInspectionSelection selected{actor->handle(), "creature_progression", 2};
    nw::NamedInspection projected;
    std::string error;
    ASSERT_TRUE(nw::kernel::runtime().profile_information({&selected, 1}, {&projected, 1}, error)) << error;
    ASSERT_TRUE(build_readonly_class_presentations({&projected, 1}, {&view.creature_view.creature_class_presentation, 1}, error)) << error;
    EXPECT_FALSE(execute_creature_workbench_command_click(*command_click, view.creature_view, target, workspace, backend, shell, command));
    EXPECT_EQ(apply_object_workbench_combo_click(*combo_click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::none);
    // Verbatim server text must be escaped, not interpreted as markup or numbers.
    projected.rows[0].label = "Scholar <A>";
    projected.rows[0].value = "rank <ninety>";
    ASSERT_TRUE(build_readonly_class_presentations({&projected, 1}, {&view.creature_view.creature_class_presentation, 1}, error)) << error;
    select_surface(ObjectWorkbenchSurface::details);
    select_surface(ObjectWorkbenchSurface::classes);
    ASSERT_TRUE(refresh_object_workbench_snapshots(view, actor->handle()));
    EXPECT_TRUE(view.creature_view.creature_class_presentation.read_only);
    render();
    EXPECT_NE(document->GetInnerRML().find("rank &lt;ninety&gt;"), std::string::npos);
    EXPECT_NE(document->GetInnerRML().find("Scholar &lt;A&gt;"), std::string::npos);
    for (const char* css : {"creature_class_add", "creature_class_select", "creature_class_level_adjust", "creature_class_remove"}) {
        Rml::ElementList controls;
        document->GetElementsByClassName(controls, css);
        ASSERT_FALSE(controls.empty());
        for (auto* control : controls) {
            EXPECT_TRUE(control->HasAttribute("disabled")) << css;
            if (std::string_view{css} == "creature_class_select") {
                const auto click = capture_object_workbench_combo_click(control, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
                EXPECT_TRUE(!click || click->kind == ObjectWorkbenchComboKind::none);
            } else {
                const auto click = capture_creature_workbench_command_click(control, view.creature_view, target, workspace, backend.module_generation());
                EXPECT_TRUE(!click || click->kind == CreatureWorkbenchCommandKind::none);
            }
        }
    }
    EXPECT_EQ(editable_creature_class_slots(nw::kernel::runtime(), actor->handle()), before);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), undo);
}

TEST_F(ClientCreatureWorkbench, OwnedServerClassesRenderWithoutALocalObjectOrWorkbenchState)
{
    const auto owner = nw::ObjectHandle::from_ull((uint64_t(nw::ObjectType::creature) << 56) | (uint64_t{17} << 32) | 0x00ffffff);
    const auto area = nw::ObjectHandle::from_ull((uint64_t(nw::ObjectType::area) << 56) | (uint64_t{17} << 32) | 0x00fffffe);
    ASSERT_FALSE(nw::kernel::objects().valid(owner));
    const auto count = nw::kernel::objects().object_count();
    const auto epoch = object_mutation_state().epoch;
    const auto undo = workspace.undo_count();
    std::vector<WorkbenchInformationBinding> bindings;
    std::string error;
    ASSERT_TRUE(load_workbench_information_bindings(nw::kernel::runtime(), "toolset.ui", bindings, error)) << error;
    ASSERT_EQ(bindings.size(), 4);
    EXPECT_EQ(bindings[0].view, "authored_creature_classes_v2");
    EXPECT_EQ(bindings[2], (WorkbenchInformationBinding{ObjectWorkbenchSurface::details, "object_details"}));
    nw::NamedInspectionSelection selected;
    ASSERT_TRUE(select_workbench_information(bindings, ObjectWorkbenchSurface::classes,
        {&owner, 1}, nw::LanguageID::english, {&selected, 1}, error))
        << error;
    nw::server::InspectionViewSnapshot wire_source{{9, 2, 3}, area, {}, 4, 1,
        {{selected, {{"Progression", "Rank <A>", "tier & β"}}}}};
    std::string bytes;
    ASSERT_TRUE(nw::server::encode_inspection_views({&wire_source, 1}, {&bytes, 1}, error)) << error;
    const std::string_view wire = bytes;
    nw::server::InspectionViewSnapshot received;
    ASSERT_TRUE(nw::server::decode_inspection_views({&wire, 1}, {&received, 1}, error)) << error;
    CreatureClassPresentationSnapshot snapshot;
    ASSERT_TRUE(build_readonly_class_presentations(received.information, {&snapshot, 1}, error)) << error;
    received = {};
    wire_source = {};
    bytes.clear();
    const ObjectWorkbenchTarget target{.object = owner, .surface = ObjectWorkbenchSurface::classes, .matches_active_tab = true, .area_tab = true};
    std::string markup;
    append_creature_classes_markup(markup, snapshot, target);
    document->SetInnerRML("<div style='width:320px;'>" + markup + "</div>");
    context->Update();
    EXPECT_NE(document->GetInnerRML().find("Rank &lt;A&gt;"), std::string::npos);
    EXPECT_NE(document->GetInnerRML().find("tier &amp; β"), std::string::npos);
    EXPECT_NE(document->GetInnerRML().find("Read-only inspection"), std::string::npos);
    for (const char* css : {"creature_class_add", "creature_class_select", "creature_class_level_adjust", "creature_class_remove"}) {
        Rml::ElementList controls;
        document->GetElementsByClassName(controls, css);
        ASSERT_FALSE(controls.empty());
        for (auto* control : controls) {
            EXPECT_TRUE(control->HasAttribute("disabled")) << css;
        }
    }
    EXPECT_EQ(view.object_details.object, nw::ObjectHandle{});
    EXPECT_TRUE(view.creature_view.creature_class_presentation.rows.empty());
    auto stale = target;
    ++stale.object.version;
    markup.clear();
    append_creature_classes_markup(markup, snapshot, stale);
    EXPECT_EQ(markup.find("Rank &lt;A&gt;"), std::string::npos);
    EXPECT_NE(markup.find("Waiting for a live Creature"), std::string::npos);
    EXPECT_EQ(nw::kernel::objects().object_count(), count);
    EXPECT_FALSE(nw::kernel::objects().valid(owner));
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), undo);
}

TEST_F(ClientCreatureWorkbench, ClassesAddRemoveAndChooseUnassignedClassesWithUndo)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    auto& runtime = nw::kernel::runtime();
    const auto before = editable_creature_class_slots(runtime, actor->handle());
    ASSERT_EQ(before.size(), 16);
    auto& creature = view.creature_view;
    const auto target = object_workbench_target(view, workspace);
    const auto click_button = [&](std::string_view css, CreatureWorkbenchCommandKind kind, int slot = -1) {
        rebuild_creature_class_presentation(creature, actor->handle());
        std::string markup;
        append_creature_classes_markup(markup, creature, target);
        document->SetInnerRML("<div style='display:block;width:320px;'>" + markup + "</div>");
        context->Update();
        Rml::ElementList buttons;
        document->GetElementsByClassName(buttons, std::string{css});
        auto control = std::ranges::find_if(buttons, [slot](auto* button) {
            return slot < 0 || button->template GetAttribute<int>("data-slot", -1) == slot;
        });
        EXPECT_NE(control, buttons.end());
        if (control == buttons.end()) { return false; }
        EXPECT_GT((*control)->GetOffsetWidth(), 0);
        EXPECT_GT((*control)->GetOffsetHeight(), 0);
        EXPECT_LE((*control)->GetAbsoluteLeft() + (*control)->GetOffsetWidth(), 321);
        auto click = capture_object_workbench_click(*control, {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
        EXPECT_TRUE(click);
        if (!click) { return false; }
        EXPECT_EQ(std::get<CreatureWorkbenchCommandClick>(click->payload).kind, kind);
        document->SetInnerRML("<div>Rebuilt</div>");
        const auto before_epoch = object_mutation_state().epoch;
        (void)apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
        const auto after_epoch = object_mutation_state().epoch;
        (void)apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
        EXPECT_EQ(object_mutation_state().epoch, after_epoch);
        return after_epoch != before_epoch;
    };
    ASSERT_TRUE(click_button("creature_class_add", CreatureWorkbenchCommandKind::add_class));
    const auto added = editable_creature_class_slots(runtime, actor->handle());
    EXPECT_EQ(added[0], before[0]);
    EXPECT_EQ(added[2], before[2]);
    EXPECT_GE(added[4], 0);
    EXPECT_NE(added[4], before[0]);
    EXPECT_NE(added[4], before[2]);
    EXPECT_EQ(added[5], 1);
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_TRUE(workspace.active_tab()->dirty);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle()), before);
    ASSERT_TRUE(workspace.redo(command).ok());
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle()), added); // Redo does not reroll.

    ASSERT_TRUE(click_button("creature_class_remove", CreatureWorkbenchCommandKind::remove_class, 0));
    auto removed = editable_creature_class_slots(runtime, actor->handle());
    EXPECT_EQ(removed[0], -1);
    EXPECT_EQ(removed[1], 0);
    EXPECT_EQ(removed[2], added[2]);
    EXPECT_EQ(removed[4], added[4]);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle()), added);
    ASSERT_TRUE(workspace.redo(command).ok());
    ASSERT_TRUE(click_button("creature_class_add", CreatureWorkbenchCommandKind::add_class));
    const auto filled = editable_creature_class_slots(runtime, actor->handle());
    EXPECT_GE(filled[0], 0); // Reuse the hole.
    EXPECT_EQ(filled[1], 1);
    EXPECT_EQ(filled[2], added[2]);
    EXPECT_EQ(filled[4], added[4]);

    view.object_workbench_surface = ObjectWorkbenchSurface::classes;
    rebuild_creature_class_presentation(creature, actor->handle());
    std::string class_markup;
    append_creature_classes_markup(class_markup, creature, object_workbench_target(view, workspace));
    document->SetInnerRML("<div id='object_workbench' style='position:relative;display:block;width:320px;height:450px;'>"
        + class_markup + "<div id='creature_class_options' class='combobox_options combobox_popup object_details_combobox_popup'></div></div>");
    context->Update();
    auto* field = document->GetElementById("creature_class_field_1");
    ASSERT_NE(field, nullptr);
    auto open = capture_object_workbench_click(field, {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(open);
    const auto undo_count = workspace.undo_count();
    auto opened = apply_object_workbench_click(*open, document, view, workspace, backend, shell, command);
    ASSERT_EQ(opened.finish, ObjectWorkbenchClickFinish::sound_combo);
    finish_object_workbench_click(opened, *open, document, view, workspace, nw::kernel::resman().generation());
    context->Update();
    EXPECT_EQ(context->GetFocusElement(), field);
    EXPECT_EQ(workspace.undo_count(), undo_count);
    ASSERT_TRUE(view.creature_class_choice);
    ASSERT_TRUE(view.object_details_combobox.popup_visible());
    std::vector<CommandPromptChoice> choices;
    std::string error;
    ASSERT_TRUE(ToolsetBackend::load_creature_class_choices(actor->handle(), choices, error)) << error;
    for (const auto& choice : choices) {
        for (size_t field_index = 0; field_index < 16; field_index += 2) {
            EXPECT_NE(choice.value, std::to_string(filled[field_index]));
        }
    }
    auto* popup = document->GetElementById("creature_class_options");
    ASSERT_NE(popup, nullptr);
    EXPECT_TRUE(popup->IsVisible(true));
    EXPECT_NEAR(popup->GetAbsoluteLeft(), field->GetAbsoluteLeft(), 1.0f);
    EXPECT_NEAR(popup->GetOffsetWidth(), field->GetOffsetWidth(), 1.0f);
    EXPECT_GE(popup->GetAbsoluteTop(), field->GetAbsoluteTop() + field->GetOffsetHeight());
    const auto selection = choices.front().value;
    auto* option = popup->QuerySelector(".combobox_option[data-key='" + selection + "']");
    ASSERT_NE(option, nullptr);
    auto select = capture_object_workbench_click(option, {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(select);
    auto changed = apply_object_workbench_click(*select, document, view, workspace, backend, shell, command);
    EXPECT_TRUE(changed.refresh_content);
    EXPECT_FALSE(view.object_details_combobox.is_active());
    const auto replaced = editable_creature_class_slots(runtime, actor->handle());
    EXPECT_EQ(replaced[2], std::stoi(selection));
    EXPECT_EQ(replaced[3], filled[3]);
    EXPECT_EQ(workspace.undo_count(), undo_count + 1);
    EXPECT_FALSE(apply_object_workbench_click(*select, document, view, workspace, backend, shell, command).refresh_content);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle()), filled);
    EXPECT_FALSE(backend.execute_command("object.creature.set_class", {"1", std::to_string(filled[0])}, command).ok());
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle()), filled);

    for (size_t count = 3; count < 8; ++count) {
        const auto result = backend.execute_command("object.creature.add_class", {}, command);
        ASSERT_TRUE(result.ok()) << result.message;
    }
    const auto full = editable_creature_class_slots(runtime, actor->handle());
    EXPECT_FALSE(backend.execute_command("object.creature.add_class", {}, command).ok());
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle()), full);
    rebuild_creature_class_presentation(creature, actor->handle());
    std::string markup;
    append_creature_classes_markup(markup, creature, target);
    document->SetInnerRML(markup);
    Rml::ElementList add_buttons;
    document->GetElementsByClassName(add_buttons, "creature_class_add");
    ASSERT_EQ(add_buttons.size(), 1);
    EXPECT_TRUE(add_buttons[0]->HasAttribute("disabled"));

    for (int slot = 0; slot < 8; ++slot) {
        ASSERT_TRUE(backend.execute_command("object.creature.remove_class", {std::to_string(slot)}, command).ok());
    }
    rebuild_creature_class_presentation(creature, actor->handle());
    EXPECT_TRUE(creature.creature_class_presentation.rows.empty());
    ASSERT_TRUE(click_button("creature_class_add", CreatureWorkbenchCommandKind::add_class));
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle())[1], 1);
}

TEST_F(ClientCreatureWorkbench, ClassesControlsUseMouseAndKeyboardAndRejectStaleEdits)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    nw::kernel::runtime().add_module_path("stdlib/toolset");
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    ASSERT_EQ(view.object_details.status, ObjectDetailsStatus::ready) << view.object_details.diagnostic;
    select_surface(ObjectWorkbenchSurface::classes);
    auto& runtime = nw::kernel::runtime();
    const auto before = editable_creature_class_slots(runtime, actor->handle());
    const auto render = [&] {
        std::string markup;
        append_workspace_document_markup(markup, *workspace.active_tab(), workspace,
            backend, view, AreaWorkspaceSurface::properties, AreaTileEditorState{}, DialogViewState{}, nw::ObjectHandle{});
        document->GetElementById("workspace_content")->SetInnerRML(markup);
        apply_shell_layout(document, shell, {});
        hydrate_object_workbench(document, view, workspace);
        context->Update();
        (void)sync_object_details_window(document, view, workspace, true);
        context->Update();
    };
    render();
    auto* field = document->GetElementById("creature_class_field_0");
    ASSERT_NE(field, nullptr);
    for (const char* selector : {"#creature_class_field_0", ".creature_class_level_adjust[data-slot='0'][data-delta='1']", ".creature_class_remove[data-slot='0']"}) {
        auto* control = document->QuerySelector(selector);
        ASSERT_NE(control, nullptr);
        const Rml::Vector2f point{control->GetAbsoluteLeft() + control->GetOffsetWidth() / 2,
            control->GetAbsoluteTop() + control->GetOffsetHeight() / 2};
        auto* hit = context->GetElementAtPoint(point);
        ASSERT_NE(hit, nullptr);
        EXPECT_EQ(hit, control) << selector << " hit " << hit->GetTagName() << "#" << hit->GetId()
                                << " classes=" << hit->GetClassNames() << " point=" << point.x << "," << point.y;
        const auto captured = capture_object_workbench_click(hit, point, view, workspace,
            backend.module_generation(), nw::kernel::resman().generation());
        EXPECT_TRUE(captured) << selector;
    }
    auto* remove = document->QuerySelector(".creature_class_remove[data-slot='0']");
    auto* glyph = remove->GetChild(0);
    ASSERT_NE(glyph, nullptr);
    EXPECT_GT(glyph->GetOffsetWidth(), 0.0f);
    EXPECT_GT(glyph->GetOffsetHeight(), 0.0f);
    const auto press = [&](const char* selector) {
        auto* control = document->QuerySelector(selector);
        EXPECT_NE(control, nullptr);
        if (!control) { return; }
        const Rml::Vector2f point{control->GetAbsoluteLeft() + control->GetOffsetWidth() / 2,
            control->GetAbsoluteTop() + control->GetOffsetHeight() / 2};
        context->ProcessMouseMove(static_cast<int>(point.x), static_cast<int>(point.y), 0);
        context->ProcessMouseButtonDown(0, 0);
        auto* hit = context->GetElementAtPoint(point);
        SDL_Event release{};
        release.type = SDL_EVENT_MOUSE_BUTTON_UP;
        release.button.button = SDL_BUTTON_LEFT;
        release.button.x = point.x;
        release.button.y = point.y;
        EXPECT_EQ(resolve_client_event_input_route(release, nullptr, context, nullptr, nullptr, nullptr,
                      {.map = ClientInputMap::editor, .world_available = true})
                      .native,
            ClientNativeRecipient::ui);
        auto click = capture_object_workbench_click(hit, point, view, workspace,
            backend.module_generation(), nw::kernel::resman().generation());
        EXPECT_TRUE(click);
        if (!click) { return; }
        ClientInputDispatchState dispatch;
        EXPECT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset,
            click->release_phase, context, nullptr, release)
                .performed);
        auto effect = apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
        finish_object_workbench_click(effect, *click, document, view, workspace, nw::kernel::resman().generation());
        context->Update();
    };
    const auto refresh_classes = [&] {
        ASSERT_TRUE(refresh_object_workbench_snapshots(view, actor->handle()));
        render();
    };
    press(".creature_class_add");
    const auto added = editable_creature_class_slots(runtime, actor->handle());
    EXPECT_GE(added[4], 0);
    EXPECT_EQ(added[5], 1);
    refresh_classes();
    EXPECT_NE(document->GetElementById("creature_class_field_2"), nullptr);
    ASSERT_TRUE(workspace.undo(command).ok());
    refresh_classes();
    press(".creature_class_level_adjust[data-slot='0'][data-delta='1']");
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle())[1], before[1] + 1);
    refresh_classes();
    EXPECT_EQ(document->QuerySelector(".creature_class_level_controls > span")->GetInnerRML(), std::to_string(before[1] + 1));
    press(".creature_class_level_adjust[data-slot='0'][data-delta='-1']");
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle()), before);
    ASSERT_TRUE(workspace.undo(command).ok());
    ASSERT_TRUE(workspace.undo(command).ok());
    refresh_classes();
    press(".creature_class_remove[data-slot='0']");
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle())[0], -1);
    refresh_classes();
    EXPECT_EQ(document->GetElementById("creature_class_field_0"), nullptr);
    ASSERT_TRUE(workspace.undo(command).ok());
    refresh_classes();
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle()), before);
    press("#creature_class_field_0");
    ASSERT_TRUE(view.object_details_combobox.popup_visible());
    auto* mouse_popup = document->GetElementById("creature_class_options");
    ASSERT_NE(mouse_popup, nullptr);
    EXPECT_TRUE(mouse_popup->IsVisible(true));
    EXPECT_GT(mouse_popup->GetOffsetHeight(), 0.0f);
    auto* mouse_option = mouse_popup->QuerySelector(".combobox_option");
    ASSERT_NE(mouse_option, nullptr);
    const auto mouse_selected = mouse_option->GetAttribute<int>("data-key", -1);
    ASSERT_GE(mouse_selected, 0);
    press("#creature_class_options .combobox_option");
    EXPECT_FALSE(view.object_details_combobox.is_active());
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle())[0], mouse_selected);
    ASSERT_TRUE(workspace.undo(command).ok());
    refresh_classes();
    field = document->GetElementById("creature_class_field_0");
    ASSERT_TRUE(field->Focus());
    SDL_KeyboardEvent key{};
    key.key = SDLK_RETURN;
    const auto handle = [&] { return handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command); };
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    ASSERT_TRUE(view.object_details_combobox.popup_visible());
    EXPECT_EQ(workspace.undo_count(), 0);
    (void)sync_object_details_window(document, view, workspace, false);
    context->Update();
    ASSERT_TRUE(view.object_details_combobox.popup_visible());
    // Rebuilding the real template must restore both geometry and option rows.
    render();
    ASSERT_TRUE(view.object_details_combobox.popup_visible());
    field = document->GetElementById("creature_class_field_0");
    auto* popup = document->GetElementById("creature_class_options");
    ASSERT_TRUE(field && popup);
    EXPECT_TRUE(popup->IsVisible(true));
    EXPECT_GT(popup->GetNumChildren(), 0);
    EXPECT_NEAR(popup->GetAbsoluteLeft(), field->GetAbsoluteLeft(), 1.0f);
    EXPECT_NEAR(popup->GetOffsetWidth(), field->GetOffsetWidth(), 1.0f);
    EXPECT_GE(popup->GetAbsoluteTop(), field->GetAbsoluteTop() + field->GetOffsetHeight());
    ASSERT_TRUE(field->Focus());
    const auto initial = view.object_details_combobox.selected_key();
    key.key = SDLK_DOWN;
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    const auto selected = view.object_details_combobox.selected_key();
    ASSERT_TRUE(selected);
    EXPECT_NE(selected, initial);
    key.key = SDLK_RETURN;
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::content_changed);
    EXPECT_FALSE(view.object_details_combobox.is_active());
    EXPECT_EQ(workspace.undo_count(), 1);
    const auto changed = editable_creature_class_slots(runtime, actor->handle());
    EXPECT_EQ(changed[0], *selected);
    EXPECT_EQ(changed[1], before[1]);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle()), before);

    rebuild_object_workbench_snapshots(view, actor->handle());
    render();
    field = document->GetElementById("creature_class_field_0");
    ASSERT_TRUE(field->Focus());
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    popup = document->GetElementById("creature_class_options");
    auto* option = popup->QuerySelector(".combobox_option");
    ASSERT_NE(option, nullptr);
    auto stale = capture_object_workbench_combo_click(option, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(stale);
    ASSERT_TRUE(backend.execute_command("object.creature.adjust_class_level", {"0", "1"}, command).ok());
    EXPECT_EQ(apply_object_workbench_combo_click(*stale, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::none);
    (void)sync_object_details_window(document, view, workspace, false);
    EXPECT_FALSE(view.object_details_combobox.is_active());
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(editable_creature_class_slots(runtime, actor->handle())[0], before[0]);

    rebuild_object_workbench_snapshots(view, actor->handle());
    render();
    ASSERT_TRUE(document->GetElementById("creature_class_field_0")->Focus());
    EXPECT_EQ(handle(), ObjectWorkbenchFieldKeyEffect::handled);
    ASSERT_TRUE(view.object_details_combobox.popup_visible());
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    (void)sync_object_details_window(document, view, workspace, false);
    EXPECT_FALSE(view.object_details_combobox.is_active());
    EXPECT_FALSE(view.creature_class_choice);
}

TEST_F(ClientCreatureWorkbench, NativeClassAndFeatCommandsUseLiveRowsAndOneUndo)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    CreatureWorkbenchViewState creature;
    rebuild_creature_class_presentation(creature, actor->handle());
    rebuild_active_creature_feats(creature, actor->handle());
    const auto target = object_workbench_target(view, workspace);
    const auto row = std::find_if(creature.creature_class_presentation.rows.begin(), creature.creature_class_presentation.rows.end(),
        [](const auto& value) { return value.level < value.maximum_level; });
    ASSERT_NE(row, creature.creature_class_presentation.rows.end());
    const auto slot = row->slot;
    const auto level = row->level;
    document->SetInnerRML("<button class='creature_class_level_adjust' data-slot='" + std::to_string(slot)
        + "' data-delta='1'><span id='target'>+</span></button>");
    auto click = capture_creature_workbench_command_click(document->GetElementById("target"), creature, target, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, CreatureWorkbenchCommandKind::class_level);
    EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
    document->SetInnerRML("<div>Replacement</div>");
    ASSERT_TRUE(execute_creature_workbench_command_click(*click, creature, target, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(editable_creature_class_levels(nw::kernel::runtime(), actor->handle())[static_cast<size_t>(slot)], level + 1);
    const auto log_count = shell.output_lines.size();
    EXPECT_FALSE(execute_creature_workbench_command_click(*click, creature, target, workspace, backend, shell, command));
    EXPECT_EQ(shell.output_lines.size(), log_count);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(editable_creature_class_levels(nw::kernel::runtime(), actor->handle())[static_cast<size_t>(slot)], level);

    ASSERT_FALSE(creature.creature_feats.rows.empty());
    const auto feat = creature.creature_feats.rows.front();
    document->SetInnerRML("<div class='creature_feat_row' data-key='" + std::to_string(feat.feat_id) + "'><span id='target'>Feat</span></div>");
    click = capture_creature_workbench_command_click(document->GetElementById("target"), creature, target, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, CreatureWorkbenchCommandKind::feat);
    ASSERT_TRUE(execute_creature_workbench_command_click(*click, creature, target, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 1);
    rebuild_active_creature_feats(creature, actor->handle());
    const auto changed = std::ranges::find(creature.creature_feats.rows, feat.feat_id, &CreatureFeatRow::feat_id);
    ASSERT_NE(changed, creature.creature_feats.rows.end());
    EXPECT_EQ(changed->assigned, !feat.assigned);
    ASSERT_TRUE(workspace.undo(command).ok());
    rebuild_active_creature_feats(creature, actor->handle());
    const auto restored = std::ranges::find(creature.creature_feats.rows, feat.feat_id, &CreatureFeatRow::feat_id);
    ASSERT_NE(restored, creature.creature_feats.rows.end());
    EXPECT_EQ(restored->assigned, feat.assigned);
}

TEST_F(ClientCreatureWorkbench, NativeKnownAndMemorizedCommandsPreserveSelectedMeaningAndUndo)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    for (const bool memorized : {false, true}) {
        SCOPED_TRACE(memorized);
        auto* actor = nw::kernel::objects().load_file<nw::Creature>(memorized
                ? "test_data/user/development/wizard_pm.utc"
                : "test_data/user/development/sorcrdd.utc");
        ASSERT_NE(actor, nullptr);
        activate(actor->handle());
        view.object_workbench_surface = ObjectWorkbenchSurface::spells;
        CreatureWorkbenchViewState creature;
        rebuild_active_creature_spells(creature, actor->handle(), memorized ? 10 : 9, 0);
        ASSERT_EQ(creature.creature_spells.status, CreatureSpellViewStatus::ready);
        ASSERT_EQ(creature.creature_spells.memorizes, memorized);
        const auto row = std::ranges::find(creature.creature_spells.rows, 100, &CreatureSpellRow::spell_id);
        ASSERT_NE(row, creature.creature_spells.rows.end());
        const auto before = *row;
        if (memorized) {
            ASSERT_GT(before.uses, 0);
        } else {
            ASSERT_TRUE(before.known);
        }
        document->SetInnerRML(memorized
                ? "<div class='creature_spell_row' data-key='100'><button class='creature_spell_decrement' data-spell='100'><span id='target'>-</span></button></div>"
                : "<div class='creature_spell_row' data-key='100'><span id='target'>Spell</span></div>");
        const auto target = object_workbench_target(view, workspace);
        auto click = capture_creature_workbench_command_click(document->GetElementById("target"), creature, target, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, memorized ? CreatureWorkbenchCommandKind::memorized_spell : CreatureWorkbenchCommandKind::known_spell);
        EXPECT_EQ(click->class_id, memorized ? 10 : 9);
        EXPECT_EQ(click->metamagic, 0);
        document->SetInnerRML("<div>Replacement</div>");
        ASSERT_TRUE(execute_creature_workbench_command_click(*click, creature, target, workspace, backend, shell, command));
        EXPECT_EQ(workspace.undo_count(), 1);
        CreatureSpellViewSnapshot current;
        build_creature_spell_rows(nw::kernel::runtime(), actor->handle(), memorized ? 10 : 9, 0, current);
        const auto changed = std::ranges::find(current.rows, 100, &CreatureSpellRow::spell_id);
        ASSERT_NE(changed, current.rows.end());
        if (memorized) {
            EXPECT_EQ(changed->uses, before.uses - 1);
        } else {
            EXPECT_FALSE(changed->known);
        }
        EXPECT_FALSE(execute_creature_workbench_command_click(*click, creature, target, workspace, backend, shell, command));
        if (memorized) {
            // Removing a use made an actual slot available for the increment.
            rebuild_active_creature_spells(creature, actor->handle(), 10, 0);
            document->SetInnerRML("<button id='target' class='creature_spell_increment' data-spell='100'>+</button>");
            auto increment = capture_creature_workbench_command_click(document->GetElementById("target"), creature, target, workspace, backend.module_generation());
            ASSERT_TRUE(increment);
            ASSERT_EQ(increment->kind, CreatureWorkbenchCommandKind::memorized_spell);
            ASSERT_TRUE(execute_creature_workbench_command_click(*increment, creature, target, workspace, backend, shell, command));
            EXPECT_EQ(workspace.undo_count(), 2);
            build_creature_spell_rows(nw::kernel::runtime(), actor->handle(), 10, 0, current);
            const auto added = std::ranges::find(current.rows, 100, &CreatureSpellRow::spell_id);
            ASSERT_NE(added, current.rows.end());
            EXPECT_EQ(added->uses, before.uses);
            ASSERT_TRUE(workspace.undo(command).ok());
        }
        ASSERT_TRUE(workspace.undo(command).ok());
        build_creature_spell_rows(nw::kernel::runtime(), actor->handle(), memorized ? 10 : 9, 0, current);
        const auto restored = std::ranges::find(current.rows, 100, &CreatureSpellRow::spell_id);
        ASSERT_NE(restored, current.rows.end());
        EXPECT_EQ(restored->uses, before.uses);
        EXPECT_EQ(restored->known, before.known);
    }
}

TEST_F(ClientCreatureWorkbench, NativeCommandRejectsChangedFiltersOwnersAndMutations)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/wizard_pm.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::spells;
    CreatureWorkbenchViewState creature;
    rebuild_active_creature_spells(creature, actor->handle(), 10, 0);
    document->SetInnerRML("<button id='target' class='creature_spell_decrement' data-spell='100'>-</button>");
    const auto target = object_workbench_target(view, workspace);
    const auto original = capture_creature_workbench_command_click(document->GetElementById("target"), creature, target, workspace, backend.module_generation());
    ASSERT_TRUE(original);
    ASSERT_EQ(original->kind, CreatureWorkbenchCommandKind::memorized_spell);
    const auto log_count = shell.output_lines.size();
    auto click = *original;
    creature.creature_spells.selected_class = 9;
    EXPECT_FALSE(execute_creature_workbench_command_click(click, creature, target, workspace, backend, shell, command));
    creature.creature_spells.selected_class = 10;
    click = *original;
    creature.creature_spells.selected_metamagic = 1;
    EXPECT_FALSE(execute_creature_workbench_command_click(click, creature, target, workspace, backend, shell, command));
    creature.creature_spells.selected_metamagic = 0;
    click = *original;
    ++click.module_generation;
    EXPECT_FALSE(execute_creature_workbench_command_click(click, creature, target, workspace, backend, shell, command));
    click = *original;
    ++click.current;
    EXPECT_FALSE(execute_creature_workbench_command_click(click, creature, target, workspace, backend, shell, command));
    click = *original;
    auto replacement_target = target;
    auto* replacement = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(replacement, nullptr);
    replacement_target.object = replacement->handle();
    EXPECT_FALSE(execute_creature_workbench_command_click(click, creature, replacement_target, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_EQ(shell.output_lines.size(), log_count);

    CommandArgs args;
    for (const char* value : {"10", "100", "0", "-1"}) {
        args.push_back(CommandArg::positional_string(value));
    }
    ASSERT_TRUE(backend.execute_command({"object.creature.adjust_memorized_spell", std::move(args)}, command).ok());
    EXPECT_EQ(workspace.undo_count(), 1);
    click = *original;
    EXPECT_FALSE(execute_creature_workbench_command_click(click, creature, target, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(shell.output_lines.size(), log_count);
}

TEST_F(ClientCreatureWorkbench, NativeCommandCaptureRejectsMalformedAndUnavailableControls)
{
    CreatureWorkbenchViewState creature;
    document->SetInnerRML("<button id='slot' class='creature_class_level_adjust' data-slot='2147483648' data-delta='1'>+</button>"
                          "<button id='spell' class='creature_spell_increment' data-spell='-1'>+</button>"
                          "<div id='feat' class='creature_feat_row' data-key='7suffix'>Feat</div><div id='other'>Other</div>");
    for (const char* id : {"slot", "spell", "feat"}) {
        const auto click = capture_creature_workbench_command_click(document->GetElementById(id), creature,
            object_workbench_target(view, workspace), workspace, backend.module_generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, CreatureWorkbenchCommandKind::none);
        EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
        EXPECT_TRUE(click->tab_id.empty());
    }
    EXPECT_FALSE(capture_creature_workbench_command_click(document->GetElementById("other"), creature,
        object_workbench_target(view, workspace), workspace, backend.module_generation()));
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientCreatureWorkbench, RealCreatureClassesAndFeatWindowsKeepTheirContracts)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/wizard_pm.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    CreatureWorkbenchViewState creature;
    rebuild_creature_class_presentation(creature, actor->handle());
    rebuild_active_creature_feats(creature, actor->handle());
    auto target = object_workbench_target(view, workspace);
    EXPECT_TRUE(active_creature_class_presentation_matches_tab(creature, target));
    ASSERT_FALSE(creature.creature_class_presentation.rows.empty());
    std::string markup;
    append_creature_classes_markup(markup, creature, target);
    EXPECT_NE(markup.find("creature_class_level_adjust"), std::string::npos);
    ASSERT_EQ(creature.creature_feats.status, CreatureFeatViewStatus::ready) << creature.creature_feats.diagnostic;
    ASSERT_FALSE(creature.creature_feats.rows.empty());
    document->SetInnerRML("<div id='creature_feat_rows' style='height:240px;width:600px;overflow:auto;'></div>"
                          "<div id='creature_feat_count'></div>");
    context->Update();
    EXPECT_TRUE(sync_creature_feat_window(document, creature, target, true));
    context->Update();
    auto* list = document->GetElementById("creature_feat_rows");
    ASSERT_NE(list, nullptr);
    auto* first = list->GetChild(0);
    EXPECT_FALSE(sync_creature_feat_window(document, creature, target, false));
    EXPECT_EQ(list->GetChild(0), first);
    const auto feat_id = creature.creature_feats.rows.front().feat_id;
    creature.creature_feat_query = creature.creature_feats.text_view(creature.creature_feats.rows.front().name);
    rebuild_active_creature_feats(creature, actor->handle());
    EXPECT_TRUE(std::any_of(creature.creature_feats.rows.begin(), creature.creature_feats.rows.end(),
        [&](const auto& row) { return row.feat_id == feat_id; }));
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    target = object_workbench_target(view, workspace);
    EXPECT_FALSE(target.matches_active_tab);
    EXPECT_TRUE(sync_creature_feat_window(document, creature, target, true));
    EXPECT_NE(list->GetInnerRML().find("Waiting for a live Creature."), std::string::npos);
    clear_active_creature_feats(creature);
    EXPECT_TRUE(creature.creature_feats.rows.empty());
    EXPECT_EQ(creature.creature_feat_list.total_rows(), 0);
}

TEST_F(ClientCreatureWorkbench, FilterKeysFinishOnceAfterGeneratedPopupRefresh)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/wizard_pm.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::spells;
    CreatureWorkbenchViewState creature;
    rebuild_active_creature_spells(creature, actor->handle());
    ASSERT_EQ(creature.creature_spells.status, CreatureSpellViewStatus::ready);
    const auto target = [&] { return object_workbench_target(view, workspace); };
    const auto render = [&] {
        std::string markup;
        append_creature_spell_markup(markup, creature, target());
        append_creature_workbench_overlay_markup(markup, creature, target());
        document->SetInnerRML("<div id='object_workbench' style='height:500px;width:600px;overflow:auto;'>" + markup + "</div>");
        context->Update();
    };
    ASSERT_TRUE(open_creature_spell_filter(creature, target(), CreatureSpellFilterField::level));
    creature.creature_spell_combobox.hide_popup();
    render();
    auto* field = document->GetElementById("active_creature_spell_filter_field");
    ASSERT_NE(field, nullptr);
    ASSERT_TRUE(field->Focus());
    SDL_KeyboardEvent key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key = SDLK_DOWN;
    key.mod = SDL_KMOD_CTRL;
    EXPECT_EQ(begin_creature_spell_filter_key(key, context, creature, target(), false).kind, CreatureSpellFilterKeyKind::none);
    key.mod = SDL_KMOD_NONE;
    EXPECT_EQ(begin_creature_spell_filter_key(key, context, creature, target(), true).kind, CreatureSpellFilterKeyKind::none);
    key.type = SDL_EVENT_KEY_UP;
    EXPECT_EQ(begin_creature_spell_filter_key(key, context, creature, target(), false).kind, CreatureSpellFilterKeyKind::none);
    key.type = SDL_EVENT_KEY_DOWN;
    key.mod = SDL_KMOD_SHIFT;
    key.repeat = true;
    const auto initial = creature.creature_spell_combobox.selected_key();
    auto step = begin_creature_spell_filter_key(key, context, creature, target(), false);
    EXPECT_EQ(step.kind, CreatureSpellFilterKeyKind::move_down);
    EXPECT_TRUE(step.refresh_content);
    EXPECT_TRUE(creature.creature_spell_combobox.popup_visible());
    EXPECT_EQ(creature.creature_spell_combobox.selected_key(), initial);
    render();
    finish_creature_spell_filter_key(step, document, creature, target());
    EXPECT_EQ(step.kind, CreatureSpellFilterKeyKind::none);
    EXPECT_FALSE(step.refresh_content);
    EXPECT_EQ(creature.creature_spell_combobox.selected_key(), 0);
    finish_creature_spell_filter_key(step, document, creature, target());
    EXPECT_EQ(creature.creature_spell_combobox.selected_key(), 0);
    field = document->GetElementById("active_creature_spell_filter_field");
    ASSERT_NE(field, nullptr);
    ASSERT_TRUE(field->Focus());
    key.mod = SDL_KMOD_NONE;
    key.key = SDLK_KP_ENTER;
    EXPECT_EQ(begin_creature_spell_filter_key(key, context, creature, target(), false).kind, CreatureSpellFilterKeyKind::none);
    key.repeat = false;
    step = begin_creature_spell_filter_key(key, context, creature, target(), false);
    EXPECT_EQ(step.kind, CreatureSpellFilterKeyKind::sync_spells);
    EXPECT_TRUE(step.refresh_content);
    EXPECT_EQ(creature.creature_spell_level, 0);
    EXPECT_FALSE(creature.creature_spell_combobox.is_active());
    render();
    finish_creature_spell_filter_key(step, document, creature, target());
    EXPECT_EQ(document->GetElementById("creature_spell_count")->GetInnerRML(), std::to_string(creature.creature_spell_matches.size()));
    ASSERT_TRUE(open_creature_spell_filter(creature, target(), CreatureSpellFilterField::level));
    creature.creature_spell_combobox.hide_popup();
    render();
    field = document->GetElementById("active_creature_spell_filter_field");
    ASSERT_NE(field, nullptr);
    ASSERT_TRUE(field->Focus());
    key.key = SDLK_RETURN;
    step = begin_creature_spell_filter_key(key, context, creature, target(), false);
    EXPECT_EQ(step.kind, CreatureSpellFilterKeyKind::sync_filter);
    EXPECT_TRUE(step.refresh_content);
    render();
    finish_creature_spell_filter_key(step, document, creature, target());
    EXPECT_TRUE(creature.creature_spell_combobox.popup_visible());
    step.kind = static_cast<CreatureSpellFilterKeyKind>(255);
    finish_creature_spell_filter_key(step, document, creature, target());
    EXPECT_EQ(step.kind, CreatureSpellFilterKeyKind::none);
    EXPECT_EQ(creature.creature_spell_combobox.selected_key(), 0);
    field = document->GetElementById("active_creature_spell_filter_field");
    ASSERT_NE(field, nullptr);
    ASSERT_TRUE(field->Focus());
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    key.key = SDLK_UP;
    EXPECT_EQ(begin_creature_spell_filter_key(key, context, creature, target(), false).kind, CreatureSpellFilterKeyKind::none);
    EXPECT_EQ(creature.creature_spell_combobox.selected_key(), 0);
}

TEST_F(ClientCreatureWorkbench, RealSpellFiltersRejectStaleAndInvalidChoices)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/wizard_pm.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::spells;
    CreatureWorkbenchViewState creature;
    rebuild_active_creature_spells(creature, actor->handle());
    ASSERT_EQ(creature.creature_spells.status, CreatureSpellViewStatus::ready) << creature.creature_spells.diagnostic;
    ASSERT_FALSE(creature.creature_spells.rows.empty());
    const auto target = object_workbench_target(view, workspace);
    const auto spell = std::find_if(creature.creature_spells.rows.begin(), creature.creature_spells.rows.end(),
        [](const auto& row) { return row.level >= 0 && row.level <= 9; });
    ASSERT_NE(spell, creature.creature_spells.rows.end());
    const auto level = spell->level;
    creature.creature_spell_query = creature.creature_spells.text_view(spell->name);
    EXPECT_TRUE(open_creature_spell_filter(creature, target, CreatureSpellFilterField::level));
    EXPECT_FALSE(commit_creature_spell_filter(creature, target, 10));
    EXPECT_TRUE(commit_creature_spell_filter(creature, target, level));
    ASSERT_FALSE(creature.creature_spell_matches.empty());
    EXPECT_TRUE(std::all_of(creature.creature_spell_matches.begin(), creature.creature_spell_matches.end(),
        [&](uint32_t index) { return index < creature.creature_spells.rows.size() && creature.creature_spells.rows[index].level == level; }));
    std::string markup;
    append_creature_spell_markup(markup, creature, target);
    document->SetInnerRML("<div id='object_workbench' style='height:500px;width:600px;overflow:auto;'>" + markup + "</div>");
    context->Update();
    EXPECT_TRUE(sync_creature_spell_window(document, creature, target, true));
    context->Update();
    auto* rows = document->GetElementById("creature_spell_rows");
    ASSERT_NE(rows, nullptr);
    auto* first = rows->GetChild(0);
    EXPECT_FALSE(sync_creature_spell_window(document, creature, target, false));
    EXPECT_EQ(rows->GetChild(0), first);
    EXPECT_EQ(document->GetElementById("creature_spell_value_header")->GetInnerRML(), "Uses");
    EXPECT_TRUE(open_creature_spell_filter(creature, target, CreatureSpellFilterField::class_));
    markup.clear();
    append_creature_spell_markup(markup, creature, target);
    append_creature_workbench_overlay_markup(markup, creature, target);
    document->SetInnerRML("<div id='object_workbench' style='height:500px;width:600px;overflow:auto;'>" + markup + "</div>");
    context->Update();
    EXPECT_TRUE(sync_creature_spell_filter_window(document, creature, target, true));
    context->Update();
    EXPECT_FALSE(sync_creature_spell_filter_window(document, creature, target, false));
    EXPECT_FALSE(commit_creature_spell_filter(creature, target, std::numeric_limits<int32_t>::max()));
    rows = document->GetElementById("creature_spell_rows");
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    const auto stale = object_workbench_target(view, workspace);
    EXPECT_FALSE(commit_creature_spell_filter(creature, stale, creature.creature_spells.selected_class));
    EXPECT_TRUE(sync_creature_spell_window(document, creature, stale, true));
    EXPECT_NE(rows->GetInnerRML().find("Waiting for a live Creature."), std::string::npos);
    clear_active_creature_spells(creature);
    EXPECT_TRUE(creature.creature_spell_matches.empty());
    EXPECT_FALSE(creature.creature_spell_combobox.is_active());
}

class ClientInventoryWorkbench : public ClientObjectWorkbench {
protected:
    void check_connected_inventory_drag(bool nested, bool standalone = false, bool composed = false);
    std::optional<InventoryWorkbenchClick> capture_drop(InventoryWorkbenchViewState& inventory,
        Rml::Element* source_element, Rml::Element* destination)
    {
        if (!source_element || !destination) { return std::nullopt; }
        const auto target = object_workbench_target(view, workspace);
        Rml::Event start{source_element, Rml::EventId::Dragstart, "dragstart", {}, true};
        process_inventory_workbench_drag(start, inventory, target, workspace, backend.module_generation());
        Rml::Dictionary parameters;
        parameters["mouse_x"] = destination->GetAbsoluteLeft() + 160.0f;
        parameters["mouse_y"] = destination->GetAbsoluteTop() + 96.0f;
        Rml::Event drop{destination, Rml::EventId::Dragdrop, "dragdrop", parameters, true};
        process_inventory_workbench_drag(drop, inventory, target, workspace, backend.module_generation());
        Rml::Event end{source_element, Rml::EventId::Dragend, "dragend", {}, true};
        process_inventory_workbench_drag(end, inventory, target, workspace, backend.module_generation());
        return std::exchange(inventory.pending_drop, std::nullopt);
    }

    class DragListener final : public Rml::EventListener {
    public:
        explicit DragListener(ClientInventoryWorkbench& fixture)
            : owner{fixture}
        {
        }
        void ProcessEvent(Rml::Event& event) override
        {
            process_inventory_workbench_drag(event, owner.view.inventory_view,
                object_workbench_target(owner.view, owner.workspace), owner.workspace, owner.backend.module_generation());
        }
        ClientInventoryWorkbench& owner;
    };

    bool load_placed_item_fixture()
    {
        if (!nw::kernel::load_module("test_data/user/modules/DockerDemo.mod")) { return false; }
        return backend.initialize();
    }

    bool make_container(nw::Item& item)
    {
        auto& runtime = nw::kernel::runtime();
        const auto type = runtime.type_id("nwn1.propsets.ItemStats", false);
        const auto* definition = runtime.get_struct_def(type);
        if (!definition) { return false; }
        const auto field = definition->field_index("base_item");
        return field != UINT32_MAX && runtime.write_value_field_at_offset(runtime.find_propset_ref(type, item.handle()), definition->fields[field].offset, runtime.int_type(), nw::smalls::Value::make_int(66));
    }

    int instance_value(nw::ObjectHandle item)
    {
        const auto* locals = nw::kernel::objects().components().find_locals(item);
        return locals ? locals->get_int("instance_value") : 0;
    }

    void show_inventory(nw::ObjectHandle owner)
    {
        smalls_rmlui_host().publish_active_object(owner);
        activate_object_workbench(view, owner, workspace.active_tab_id());
        command.active_tab_id = workspace.active_tab_id();
        select_surface(ObjectWorkbenchSurface::inventory);
        view.inventory_view.creature_inventory_selection = 0;
        std::string markup;
        append_creature_inventory_markup(markup, view.inventory_view, object_workbench_target(view, workspace));
        document->SetInnerRML(markup);
    }

    std::optional<ObjectWorkbenchClick> capture_action(const char* class_name)
    {
        Rml::ElementList controls;
        document->GetElementsByClassName(controls, class_name);
        return controls.empty() ? std::nullopt
                                : capture_object_workbench_click(controls.front(), {}, view, workspace,
                                      backend.module_generation(), nw::kernel::resman().generation());
    }

    void use_icon_fixture(nw::ObjectHandle item)
    {
        auto& components = nw::kernel::objects().components();
        ASSERT_TRUE(components.clear_item_icons(item));
        for (uint8_t variant = 0; variant < nw::ObjectItemIconState::variant_count; ++variant) {
            ASSERT_TRUE(components.add_item_icon_layer(item, variant,
                nw::ObjectItemIconLayer{.resource = nw::Resref{"bioRGBA"}}));
        }
    }
};

TEST_F(ClientInventoryWorkbench, ServerPagesRenderAndNavigateWithoutNativeObjects)
{
    using namespace nw;
    using namespace nw::server;
    ASSERT_TRUE(kernel::load_module("test_data/user/modules/DockerDemo.mod"));
    smalls_rmlui_host().clear_active_object();
    const ObjectHandle area{ObjectID{900001}, ObjectType::area, 1};
    const ObjectHandle item{ObjectID{900002}, ObjectType::item, 2};
    for (const auto type : {ObjectType::creature, ObjectType::item, ObjectType::placeable}) {
        const ObjectHandle owner{ObjectID{900003}, type, 3};
        const ObjectWorkbenchTarget target{owner, ObjectWorkbenchSurface::inventory, true, true};
        InventoryPageSnapshot pages{{7, 1, 8}, area, {}};
        WorkspaceInventoryPage page;
        page.world = 7;
        page.selection = {owner, 1};
        page.page_count = 3;
        page.row_count = page.column_count = 10;
        page.items = {{item, 97, 2, 3, 1, 1, false}};
        ItemIconViewSnapshot icons{{7, 2, 8}, area,
            {7, 0, {{item, {0, 1}}}, {{"biorgba", "", {}, 0, 0}}}};
        std::vector<NamedInspection> summaries{{{item, "pack_cell", 2},
            {{"Pack", "Name", "Server & item"}, {"Pack", "Resource", "asset"}, {"Pack", "Stack", "42"}}}};
        if (type == ObjectType::creature) {
            const ObjectHandle equipped{ObjectID{900004}, ObjectType::item, 4};
            page.equipment[10] = equipped;
            icons.icons.items.push_back({equipped, {1, 1}});
            icons.icons.layers.push_back({"biorgba", "", {}, 0, 0});
            summaries.push_back({{equipped, "pack_cell", 2},
                {{"Pack", "Name", "Server equipment"}, {"Pack", "Resource", "belt"}, {"Pack", "Stack", "1"}}});
        }
        pages.pages = {page};
        InventoryWorkbenchViewState inventory;
        std::string error;
        const auto count = kernel::objects().object_count();
        ASSERT_TRUE(publish_selected_inventory_page(pages, summaries, icons, inventory, error)) << error;
        ASSERT_TRUE(inventory.creature_inventory.read_only);
        EXPECT_EQ(inventory.creature_inventory_page, 1);
        EXPECT_FALSE(kernel::objects().valid(owner));
        EXPECT_FALSE(kernel::objects().valid(item));
        const auto render = [&] {
            std::string markup;
            append_creature_inventory_markup(markup, inventory, target);
            document->SetInnerRML(markup);
            context->Update();
            return markup;
        };
        auto markup = render();
        EXPECT_NE(markup.find("Drag items to move within this inventory"), markup.npos);
        EXPECT_NE(markup.find("Server &amp; item"), markup.npos);
        EXPECT_NE(markup.find("inventory_draggable"), markup.npos);
        ASSERT_NE(document->GetElementById("creature_inventory_remove"), nullptr);
        EXPECT_TRUE(document->GetElementById("creature_inventory_remove")->HasAttribute("disabled"));
        EXPECT_FALSE(document->QuerySelector(".inventory_item_edit")->HasAttribute("disabled"));
        if (type == ObjectType::creature) {
            ASSERT_NE(document->QuerySelector(".creature_equipment_edit"), nullptr);
            EXPECT_FALSE(document->QuerySelector(".creature_equipment_edit")->HasAttribute("disabled"));
        }
        auto* cell = document->QuerySelector(".creature_inventory_item[data-key='97']");
        ASSERT_NE(cell, nullptr);
        auto click = capture_inventory_workbench_click(cell, inventory, target, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->inventory_item, item);
        Rml::Event drag{cell, Rml::EventId::Dragstart, "dragstart", {}, true};
        process_inventory_workbench_drag(drag, inventory, target, workspace, backend.module_generation());
        ASSERT_TRUE(inventory.drag_source);
        EXPECT_EQ(inventory.drag_geometry.width, 1);
        cancel_inventory_workbench_drag(document, inventory);
        // Drag selection is visible; recapture the click against that selection.
        click = capture_inventory_workbench_click(cell, inventory, target, workspace, backend.module_generation());
        auto stale = *click;
        ASSERT_TRUE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        EXPECT_EQ(inventory.creature_inventory_selection, 97);
        EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        auto wrong = target;
        ++wrong.object.version;
        EXPECT_FALSE(active_creature_inventory_matches_tab(inventory, wrong));
        std::string foreign;
        append_creature_inventory_markup(foreign, inventory, wrong);
        EXPECT_EQ(foreign.find("Server &amp; item"), foreign.npos);

        click = capture_inventory_workbench_click(document->QuerySelector(".creature_inventory_page[data-page='2']"),
            inventory, target, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        ASSERT_TRUE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        EXPECT_EQ(inventory.creature_inventory_page, 2);
        EXPECT_EQ(inventory.creature_inventory_selection, -1);
        // The old DOM cannot select a row from the now hidden page.
        click = capture_inventory_workbench_click(cell, inventory, target, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, InventoryWorkbenchClickKind::none);
        markup = render();
        EXPECT_NE(markup.find("Loading inventory page..."), markup.npos);
        EXPECT_NE(document->QuerySelector(".creature_inventory_page[data-page='1']"), nullptr);
        EXPECT_EQ(document->QuerySelector(".creature_inventory_item"), nullptr);
        ASSERT_TRUE(publish_selected_inventory_page(pages, summaries, icons, inventory, error)) << error;
        EXPECT_FALSE(apply_inventory_workbench_click(stale, inventory, target, workspace, backend, shell, command));
        const auto generation = inventory.presentation_generation;
        const auto text = inventory.creature_inventory.text;
        pages.pages.push_back(page);
        EXPECT_FALSE(publish_selected_inventory_page(pages, summaries, icons, inventory, error));
        EXPECT_EQ(inventory.presentation_generation, generation);
        EXPECT_EQ(inventory.creature_inventory.text, text);
        rebuild_active_creature_inventory(inventory, owner);
        EXPECT_EQ(inventory.presentation_generation, generation);
        EXPECT_EQ(inventory.creature_inventory.text, text);
        clear_active_creature_inventory(inventory);
        EXPECT_FALSE(active_creature_inventory_matches_tab(inventory, target));
        EXPECT_FALSE(inventory.creature_inventory.read_only);
        EXPECT_EQ(kernel::objects().object_count(), count);
        EXPECT_EQ(workspace.undo_count(), 0u);
    }
}

TEST_F(ClientInventoryWorkbench, AbsentServerGridsKeepEmptyStateAndEquippedControls)
{
    using namespace nw;
    using namespace nw::server;
    ASSERT_TRUE(kernel::load_module("test_data/user/modules/DockerDemo.mod"));
    smalls_rmlui_host().clear_active_object();
    const ObjectHandle area{ObjectID{900001}, ObjectType::area, 1};
    const ObjectHandle item{ObjectID{900002}, ObjectType::item, 2};
    const auto count = kernel::objects().object_count();
    for (const auto type : {ObjectType::creature, ObjectType::item, ObjectType::placeable}) {
        const ObjectHandle owner{ObjectID{900003}, type, 3};
        const ObjectWorkbenchTarget target{owner, ObjectWorkbenchSurface::inventory, true, true};
        InventoryPageSnapshot pages{{7, 1, 8}, area, {{.world = 7, .selection = {owner, 0}}}};
        ItemIconViewSnapshot icons;
        std::vector<NamedInspection> summaries;
        if (type == ObjectType::creature) {
            pages.pages[0].equipment[0] = item;
            icons = {{7, 2, 8}, area, {7, 0, {{item, {0, 0}}}, {}}};
            summaries = {{{item, "pack_cell", 2}, {{"Pack", "Name", "Equipped item"}, {"Pack", "Resource", "asset"}, {"Pack", "Stack", "1"}}}};
        }
        InventoryWorkbenchViewState inventory;
        std::string error, markup;
        ASSERT_TRUE(publish_selected_inventory_page(pages, summaries, icons, inventory, error)) << error;
        append_creature_inventory_markup(markup, inventory, target);
        document->SetInnerRML(markup);
        context->Update();
        EXPECT_NE(markup.find("No inventory items."), markup.npos);
        EXPECT_EQ(document->GetElementById("creature_inventory_board"), nullptr);
        EXPECT_EQ(document->QuerySelector(".creature_inventory_page"), nullptr);
        EXPECT_EQ(document->QuerySelector(".inventory_draggable"), nullptr);
        EXPECT_TRUE(active_creature_inventory_matches_tab(inventory, target));
        if (type == ObjectType::creature) {
            auto* edit = document->QuerySelector(".creature_equipment_edit");
            ASSERT_NE(edit, nullptr);
            EXPECT_FALSE(edit->HasAttribute("disabled"));
            const auto click = capture_inventory_workbench_click(edit, inventory, target, workspace, backend.module_generation());
            ASSERT_TRUE(click);
            EXPECT_EQ(click->kind, InventoryWorkbenchClickKind::none); // The mutation handler remains blocked; inspection has its own route.
            EXPECT_EQ(inventory.creature_inventory.equipment[0].item, item);
        }
        EXPECT_EQ(kernel::objects().object_count(), count);
    }
}

TEST_F(ClientInventoryWorkbench, ServerRowsNeverMutateCollidingLocalInventory)
{
    using namespace nw;
    using namespace nw::server;
    ASSERT_TRUE(load_placed_item_fixture());
    auto* actor = kernel::objects().load_file<Creature>("test_data/user/development/pl_agent_001.utc");
    auto* item = kernel::objects().load<Item>("x2_it_mbelt001");
    ASSERT_TRUE(actor && item);
    ASSERT_TRUE(actor->inventory().add_item(item));
    auto* area = kernel::objects().make<Area>();
    ASSERT_NE(area, nullptr);
    area->creatures.push_back(actor);
    auto& tab = workspace.open_area_tab("remote_inventory.caf.json", "Inventory");
    ASSERT_TRUE(tab.document.adopt(area->handle()));
    command.area_object = area->handle();
    show_inventory(actor->handle());
    auto& inventory = view.inventory_view;
    rebuild_active_creature_inventory(inventory, actor->handle());
    const auto target = object_workbench_target(view, workspace);
    const auto source_index = inventory.creature_inventory.inventory.back().source_index;
    inventory.creature_inventory_selection = source_index;
    std::string markup;
    append_creature_inventory_markup(markup, inventory, target);
    document->SetInnerRML(markup);
    auto pending = capture_inventory_workbench_click(document->GetElementById("creature_inventory_remove"),
        inventory, target, workspace, backend.module_generation());
    ASSERT_TRUE(pending);
    ASSERT_EQ(pending->kind, InventoryWorkbenchClickKind::remove);
    auto navigation = capture_action("inventory_item_edit");
    ASSERT_TRUE(navigation);
    ASSERT_EQ(std::get<InventoryItemNavigationClick>(navigation->payload).kind, InventoryItemNavigationClick::Kind::edit);
    InventoryPageSnapshot pages{{7, 1, 8}, {ObjectID{900001}, ObjectType::area, 1}, {}};
    WorkspaceInventoryPage page;
    page.world = 7;
    page.selection = {actor->handle(), 0};
    page.page_count = 1;
    page.row_count = page.column_count = 10;
    page.items = {{item->handle(), source_index, 2, 3, 1, 1, false}};
    pages.pages = {page};
    const ItemIconViewSnapshot icons{{7, 2, 8}, pages.scope,
        {7, 0, {{item->handle(), {0, 1}}}, {{"biorgba", "", {}, 0, 0}}}};
    const std::vector<NamedInspection> summaries{{{item->handle(), "pack_cell", 2},
        {{"Pack", "Name", "Server copy"}, {"Pack", "Resource", "asset"}, {"Pack", "Stack", "1"}}}};
    std::string error;
    ASSERT_TRUE(publish_selected_inventory_page(pages, summaries, icons, inventory, error)) << error;
    inventory.creature_inventory_selection = source_index;
    const auto epoch = object_mutation_state().epoch;
    EXPECT_FALSE(apply_inventory_workbench_click(*pending, inventory, target, workspace, backend, shell, command));
    EXPECT_FALSE(apply_object_workbench_click(*navigation, document, view, workspace, backend, shell, command).refresh_content);
    EXPECT_EQ(view.object_details.object, actor->handle());
    rebuild_active_creature_inventory(inventory, actor->handle());
    EXPECT_EQ(inventory.creature_inventory.text_view(inventory.creature_inventory.inventory[0].name), "Server copy");
    markup.clear();
    append_creature_inventory_markup(markup, inventory, target);
    document->SetInnerRML(markup);
    navigation = capture_action("inventory_item_edit");
    ASSERT_TRUE(navigation);
    EXPECT_EQ(std::get<InventoryItemNavigationClick>(navigation->payload).kind, InventoryItemNavigationClick::Kind::none);
    auto* cell = document->QuerySelector(".creature_inventory_item");
    ASSERT_NE(cell, nullptr);
    const auto captured = capture_inventory_workbench_click(cell, inventory, target, workspace, backend.module_generation());
    ASSERT_TRUE(captured);
    ASSERT_EQ(captured->kind, InventoryWorkbenchClickKind::item);
    for (const auto kind : {InventoryWorkbenchClickKind::remove, InventoryWorkbenchClickKind::equipment, InventoryWorkbenchClickKind::placement}) {
        auto injected = *captured;
        injected.kind = kind;
        EXPECT_FALSE(apply_inventory_workbench_click(injected, inventory, target, workspace, backend, shell, command));
    }
    auto blocked = capture_inventory_workbench_click(document->GetElementById("creature_inventory_remove"),
        inventory, target, workspace, backend.module_generation());
    ASSERT_TRUE(blocked);
    EXPECT_EQ(blocked->kind, InventoryWorkbenchClickKind::none);
    EXPECT_FALSE(capture_drop(inventory, cell, document->QuerySelector(".creature_equipment_slot[data-slot='10']")));
    EXPECT_FALSE(inventory.drag_source);
    EXPECT_TRUE(actor->inventory().has_item(item));
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    // The same received rows now queue a server move, never a local inventory edit.
    workspace.read_only = true;
    auto* authoring = backend.server_authoring();
    ASSERT_NE(authoring, nullptr);
    authoring->phase = BrowserAuthoringPhase::ready;
    const auto native_rows = actor->inventory().items;
    auto drop = capture_drop(inventory, cell, document->QuerySelector(".creature_inventory_board"));
    ASSERT_TRUE(drop);
    ASSERT_EQ(drop->kind, InventoryWorkbenchClickKind::placement);
    auto stale_drop = *drop;
    --stale_drop.presentation_generation;
    EXPECT_FALSE(apply_inventory_workbench_click(stale_drop, inventory, target, workspace, backend, shell, command));
    ASSERT_TRUE(apply_inventory_workbench_click(*drop, inventory, target, workspace, backend, shell, command));
    ASSERT_TRUE(authoring->placement_edit);
    ASSERT_EQ(authoring->placement_edit->rows.size(), 1u);
    const auto& move = authoring->placement_edit->rows[0];
    EXPECT_EQ(move.target.owner, actor->handle());
    EXPECT_EQ(move.target.item, item->handle());
    EXPECT_EQ(move.expected, (InventoryPosition{3, 7}));
    EXPECT_NE(move.expected, move.desired);
    EXPECT_TRUE(std::ranges::equal(actor->inventory().items, native_rows));
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    authoring->placement_edit.reset();
    workspace.read_only = false;
    // Explicit native activation clears the source barrier and restores local rows.
    activate_object_workbench(view, actor->handle(), workspace.active_tab_id());
    EXPECT_EQ(inventory.creature_inventory.status, InventoryViewStatus::empty);
    select_surface(ObjectWorkbenchSurface::inventory);
    EXPECT_FALSE(inventory.creature_inventory.read_only);
    EXPECT_EQ(inventory.creature_inventory.status, InventoryViewStatus::ready);
    auto stale = *captured;
    EXPECT_FALSE(apply_inventory_workbench_click(stale, inventory, target, workspace, backend, shell, command));
    workspace.clear();
}

TEST_F(ClientInventoryWorkbench, ItemPreviewOwnsArmorCopyAndGenderNeverMutatesSource)
{
    ASSERT_TRUE(load_placed_item_fixture());
    auto& objects = nw::kernel::objects();
    auto& runtime = nw::kernel::runtime();
    auto* actor = objects.load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* item = objects.load<nw::Item>("x2_it_mbelt001");
    ASSERT_TRUE(actor && item);
    const auto type = runtime.type_id("nwn1.propsets.ItemStats", false);
    const auto* definition = runtime.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    const auto field = definition->field_index("base_item");
    ASSERT_NE(field, UINT32_MAX);
    ASSERT_TRUE(runtime.write_value_field_at_offset(runtime.find_propset_ref(type, item->handle()),
        definition->fields[field].offset, runtime.int_type(), nw::smalls::Value::make_int(16)));
    nlohmann::json before_actor, before_item;
    ASSERT_TRUE(nw::serialize(actor, before_actor, nw::SerializationProfile::instance));
    ASSERT_TRUE(nw::serialize(item, before_item, nw::SerializationProfile::instance));
    ItemPreviewState preview;
    const auto epoch = object_mutation_state().epoch;
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), actor->handle(), epoch));
    ASSERT_TRUE(preview.armor);
    ASSERT_NE(preview.mannequin.object().type, nw::ObjectType::invalid) << preview.diagnostic;
    EXPECT_EQ(preview.preview_object(), preview.mannequin.object());
    const auto original_mannequin = preview.mannequin.object();
    auto* mannequin = objects.get<nw::Creature>(original_mannequin);
    ASSERT_NE(mannequin, nullptr);
    const auto copy = nw::get_equipped_item(mannequin, nw::EquipIndex::chest);
    ASSERT_NE(copy, nullptr);
    const auto copy_handle = copy->handle();
    EXPECT_NE(copy_handle, item->handle());
    nlohmann::json copied;
    ASSERT_TRUE(nw::serialize(copy, copied, nw::SerializationProfile::instance));
    EXPECT_EQ(copied, before_item);
    const auto revision = preview.revision;
    EXPECT_FALSE(refresh_item_preview(preview, item->handle(), actor->handle(), epoch));
    EXPECT_EQ(preview.revision, revision);
    EXPECT_FALSE(select_item_preview_gender(preview, actor->handle(), 1));
    EXPECT_FALSE(select_item_preview_gender(preview, item->handle(), 2));
    for (int gender : {1, 0}) {
        ASSERT_TRUE(select_item_preview_gender(preview, item->handle(), gender));
        ASSERT_TRUE(refresh_item_preview(preview, item->handle(), actor->handle(), epoch));
        ASSERT_NE(preview.mannequin.object().type, nw::ObjectType::invalid) << preview.diagnostic;
        EXPECT_EQ(preview.displayed_gender, gender);
        auto value = nw::smalls::Value::make_object(preview.mannequin.object());
        value.type_id = runtime.object_subtype_for_tag(nw::ObjectType::creature);
        const auto result = runtime.execute_script("nwn1.creature_state", "get_gender", {value});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_EQ(result.value.data.ival, gender);
    }
    EXPECT_FALSE(objects.valid(original_mannequin));
    EXPECT_FALSE(objects.valid(copy_handle));
    nlohmann::json after_actor, after_item;
    ASSERT_TRUE(nw::serialize(actor, after_actor, nw::SerializationProfile::instance));
    ASSERT_TRUE(nw::serialize(item, after_item, nw::SerializationProfile::instance));
    EXPECT_EQ(after_actor, before_actor);
    EXPECT_EQ(after_item, before_item);
    EXPECT_EQ(object_mutation_state().epoch, epoch);

    // Store/standalone armor has the same preview with the human fallback.
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), nw::ObjectHandle{}, epoch));
    ASSERT_NE(preview.mannequin.object().type, nw::ObjectType::invalid) << preview.diagnostic;
    EXPECT_EQ(object_appearance(runtime, preview.mannequin.object()), *nw::Appearance::make(6));
    const auto last_mannequin = preview.mannequin.object();
    ASSERT_TRUE(refresh_item_preview(preview, nw::ObjectHandle{}, nw::ObjectHandle{}, epoch));
    EXPECT_FALSE(objects.valid(last_mannequin));
    EXPECT_TRUE(objects.valid(item->handle()));
    EXPECT_TRUE(objects.valid(actor->handle()));
    objects.destroy(item->handle());
    objects.destroy(actor->handle());
}

TEST_F(ClientInventoryWorkbench, ItemPreviewRetainsPaletteCopiesAndRebuildsChangedInputs)
{
    ASSERT_TRUE(load_placed_item_fixture());
    auto& objects = nw::kernel::objects();
    auto& runtime = nw::kernel::runtime();
    ObjectDocument item_owner, source_owner;
    auto* item = objects.load_file<nw::Item>("test_data/user/development/cloth028.uti");
    auto* wearer = objects.load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_TRUE(item && wearer);
    ASSERT_TRUE(item_owner.adopt(item->handle()));
    ASSERT_TRUE(source_owner.adopt(wearer->handle()));
    nlohmann::json before_source, before_item;
    ASSERT_TRUE(nw::serialize(wearer, before_source, nw::SerializationProfile::instance));
    ASSERT_TRUE(nw::serialize(item, before_item, nw::SerializationProfile::instance));
    ItemPreviewState preview;
    uint64_t epoch = 1;
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), wearer->handle(), epoch));
    const auto mannequin = preview.preview_object();
    auto* actor = objects.get<nw::Creature>(mannequin);
    ASSERT_NE(actor, nullptr) << preview.diagnostic;
    const auto copy = nw::get_equipped_item(actor, nw::EquipIndex::chest)->handle();
    const auto colors = make_item_color_edits(runtime, item->handle(),
        std::array{-1, 18}, std::array{0, 0}, std::array{14, 33});
    ASSERT_TRUE(colors);
    for (const auto direction : {ObjectEditDirection::forward, ObjectEditDirection::inverse}) {
        ASSERT_TRUE(apply_object_edits(runtime, *colors, direction).ok());
        ASSERT_TRUE(refresh_item_preview(preview, item->handle(), wearer->handle(), ++epoch));
        EXPECT_EQ(preview.preview_object(), mannequin);
        EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::chest)->handle(), copy);
        const auto* original = objects.components().find_item_visuals(item->handle());
        const auto* copied = objects.components().find_item_visuals(copy);
        ASSERT_TRUE(original && copied);
        EXPECT_EQ(copied->model_colors, original->model_colors);
        EXPECT_EQ(copied->part_colors, original->part_colors);
        nlohmann::json after_source;
        ASSERT_TRUE(nw::serialize(wearer, after_source, nw::SerializationProfile::instance));
        EXPECT_EQ(after_source, before_source);
    }
    nlohmann::json after_item;
    ASSERT_TRUE(nw::serialize(item, after_item, nw::SerializationProfile::instance));
    EXPECT_EQ(after_item, before_item);
    // An unrelated mutation epoch keeps the same private objects.
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), wearer->handle(), ++epoch));
    EXPECT_EQ(preview.preview_object(), mannequin);

    // Reconfiguration of a reused actor must match a fresh fallback actor,
    // including fields that were previously copied from a humanoid source.
    const auto appearance_type = runtime.type_id("nwn1.propsets.CreatureAppearance", false);
    const auto* appearance = runtime.get_struct_def(appearance_type);
    ASSERT_NE(appearance, nullptr);
    const auto write_appearance = [&](nw::ObjectHandle object, const char* name, int value) {
        const auto field = appearance->field_index(name);
        return field != UINT32_MAX && runtime.write_value_field_at_offset(runtime.find_propset_ref(appearance_type, object), appearance->fields[field].offset, runtime.int_type(), nw::smalls::Value::make_int(value));
    };
    ASSERT_TRUE(write_appearance(mannequin, "tail", 5));
    ASSERT_TRUE(write_appearance(mannequin, "wings", 3));
    ASSERT_TRUE(write_appearance(mannequin, "color_skin", 51));
    ASSERT_TRUE(write_appearance(wearer->handle(), "appearance", -1));
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), wearer->handle(), ++epoch));
    EXPECT_EQ(preview.preview_object(), mannequin);
    EXPECT_EQ(object_appearance(runtime, mannequin), *nw::Appearance::make(6));
    for (const auto* name : {"tail", "wings", "color_skin"}) {
        const auto field = appearance->field_index(name);
        const auto value = runtime.read_value_field_at_offset(runtime.find_propset_ref(appearance_type, mannequin),
            appearance->fields[field].offset, runtime.int_type());
        EXPECT_EQ(value.data.ival, 0);
    }

    auto visual = *objects.components().find_item_visuals(item->handle());
    visual.model_parts[6] = visual.model_parts[6] == 0 ? 1 : 0;
    ASSERT_TRUE(objects.components().set_item_visuals(item->handle(),
        visual.model_colors, visual.model_parts, visual.part_colors));
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), wearer->handle(), ++epoch));
    EXPECT_NE(preview.preview_object(), mannequin);
    EXPECT_FALSE(objects.valid(mannequin));
    EXPECT_FALSE(objects.valid(copy));
    auto previous = preview.preview_object();
    ASSERT_TRUE(select_item_preview_gender(preview, item->handle(), 1));
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), wearer->handle(), ++epoch));
    EXPECT_NE(preview.preview_object(), previous);
    previous = preview.preview_object();
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), nw::ObjectHandle{}, ++epoch));
    EXPECT_NE(preview.preview_object(), previous);
    previous = preview.preview_object();
    --preview.resource_generation; // Simulate a stale resource snapshot.
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), nw::ObjectHandle{}, ++epoch));
    EXPECT_NE(preview.preview_object(), previous);
    previous = preview.preview_object();
    objects.components().remove_item_visuals(item->handle());
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), nw::ObjectHandle{}, ++epoch));
    EXPECT_NE(preview.preview_object(), previous);
    previous = preview.preview_object();
    const auto type = runtime.type_id("nwn1.propsets.ItemStats", false);
    const auto* definition = runtime.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    const auto field = definition->field_index("base_item");
    ASSERT_NE(field, UINT32_MAX);
    ASSERT_TRUE(runtime.write_value_field_at_offset(runtime.find_propset_ref(type, item->handle()),
        definition->fields[field].offset, runtime.int_type(), nw::smalls::Value::make_int(66)));
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), nw::ObjectHandle{}, ++epoch));
    EXPECT_FALSE(preview.armor);
    EXPECT_FALSE(objects.valid(previous));
}

TEST_F(ClientInventoryWorkbench, ArmorEquipCyclesPreserveBodyRowsInEitherCallbackOrder)
{
    ASSERT_TRUE(load_placed_item_fixture());
    auto& objects = nw::kernel::objects();
    auto& runtime = nw::kernel::runtime();
    auto* armor = objects.load_file<nw::Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(armor, nullptr);
    ObjectDocument armor_owner;
    ASSERT_TRUE(armor_owner.adopt(armor->handle()));
    ItemPreviewState preview;
    ASSERT_TRUE(refresh_item_preview(preview, armor->handle(), nw::ObjectHandle{}, 1));
    auto* actor = objects.get<nw::Creature>(preview.mannequin.object());
    ASSERT_NE(actor, nullptr) << preview.diagnostic;
    const auto* equipped = nw::get_equipped_item(actor, nw::EquipIndex::chest);
    ASSERT_NE(equipped, nullptr);
    const auto item = equipped->handle();
    const auto body_rows = [&] {
        const auto* visual = objects.components().find_visual(actor->handle());
        EXPECT_NE(visual, nullptr);
        return visual ? std::ranges::count_if(visual->models, [](const auto& row) {
            return row.kind == nw::ObjectVisualModelKind::creature_model_part;
        })
                      : 0;
    };
    const auto armored_rows = body_rows();
    ASSERT_GT(armored_rows, 1);
    auto actor_value = nw::smalls::Value::make_object(actor->handle());
    actor_value.type_id = runtime.object_subtype_for_tag(nw::ObjectType::creature);
    auto item_value = nw::smalls::Value::make_object(item);
    item_value.type_id = runtime.object_subtype_for_tag(nw::ObjectType::item);
    const auto slot = nw::smalls::Value::make_int(static_cast<int32_t>(nw::EquipIndex::chest));
    for (bool creature_first : {true, false}) {
        SCOPED_TRACE(creature_first);
        auto edit = make_creature_inventory_unequip_edit(actor->handle(), nw::EquipIndex::chest);
        ASSERT_TRUE(edit);
        ASSERT_TRUE(apply_creature_inventory_edits(*edit, ObjectEditDirection::forward).ok());
        EXPECT_GT(body_rows(), 1);
        ASSERT_TRUE(apply_creature_inventory_edits(*edit, ObjectEditDirection::inverse).ok());
        EXPECT_EQ(body_rows(), armored_rows);
        // Callback registration order depends on which object types were loaded
        // first. Both legal orders must leave the complete equipped body intact.
        const std::array modules = creature_first
            ? std::array{"nwn1.creature", "nwn1.item"}
            : std::array{"nwn1.item", "nwn1.creature"};
        for (const auto* module : modules) {
            const auto* function = std::string_view{module} == "nwn1.creature"
                ? "_on_item_equipped_update_creature_visual"
                : "_on_item_equipped_update_visual";
            const auto result = runtime.execute_script(module, function, {actor_value, item_value, slot});
            ASSERT_TRUE(result.ok()) << result.error_message;
        }
        EXPECT_EQ(body_rows(), armored_rows);
        EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::chest)->handle(), item);
    }
}

TEST_F(ClientInventoryWorkbench, ItemPreviewDoesNotCreateMannequinsForOrdinaryItems)
{
    ASSERT_TRUE(load_placed_item_fixture());
    auto& objects = nw::kernel::objects();
    auto* item = objects.load<nw::Item>("nw_wswss001");
    ASSERT_NE(item, nullptr);
    nlohmann::json before, after;
    ASSERT_TRUE(nw::serialize(item, before, nw::SerializationProfile::instance));
    ItemPreviewState preview;
    ASSERT_TRUE(refresh_item_preview(preview, item->handle(), nw::ObjectHandle{}, 1));
    EXPECT_FALSE(preview.armor);
    EXPECT_EQ(preview.preview_object(), item->handle());
    EXPECT_EQ(preview.mannequin.object().type, nw::ObjectType::invalid);
    EXPECT_FALSE(select_item_preview_gender(preview, item->handle(), 1));
    EXPECT_FALSE(refresh_item_preview(preview, item->handle(), nw::ObjectHandle{}, 1));
    const auto handle = item->handle();
    auto* armor = objects.load_file<nw::Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(armor, nullptr);
    ASSERT_TRUE(refresh_item_preview(preview, armor->handle(), nw::ObjectHandle{}, 1));
    const auto mannequin = preview.preview_object();
    ASSERT_EQ(mannequin.type, nw::ObjectType::creature);
    ASSERT_TRUE(refresh_item_preview(preview, handle, nw::ObjectHandle{}, 1));
    EXPECT_EQ(preview.preview_object(), handle);
    EXPECT_FALSE(objects.valid(mannequin));
    EXPECT_TRUE(objects.valid(armor->handle()));
    ASSERT_TRUE(nw::serialize(item, after, nw::SerializationProfile::instance));
    EXPECT_EQ(after, before);
    ASSERT_TRUE(refresh_item_preview(preview, nw::ObjectHandle{}, nw::ObjectHandle{}, 1));
    EXPECT_EQ(preview.preview_object().type, nw::ObjectType::invalid);
    EXPECT_TRUE(objects.valid(handle));
    ASSERT_TRUE(refresh_item_preview(preview, handle, nw::ObjectHandle{}, 1));
    objects.destroy(handle);
    EXPECT_TRUE(refresh_item_preview(preview, handle, nw::ObjectHandle{}, 1));
    EXPECT_EQ(preview.item.type, nw::ObjectType::invalid);
    EXPECT_EQ(preview.preview_object().type, nw::ObjectType::invalid);
    objects.destroy(armor->handle());
}

TEST_F(ClientInventoryWorkbench, PlacedInventoryItemsNavigateBackAndUseAreaHistoryAndSave)
{
    ASSERT_TRUE(load_placed_item_fixture());
    auto& objects = nw::kernel::objects();
    auto* area = objects.make_area(nw::Resref{"start"});
    auto* actor = objects.load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* container = objects.load<nw::Item>("x2_it_mbelt001");
    auto* placeable = objects.make<nw::Placeable>();
    ASSERT_TRUE(area && actor && container && placeable);
    ASSERT_TRUE(make_container(*container));
    area->creatures.push_back(actor);
    area->items.push_back(container);
    area->placeables.push_back(placeable);
    const auto project = std::filesystem::path{"tmp/client_placed_item_editing"};
    std::filesystem::create_directories(project);
    std::ofstream{project / "inventory.caf.json"} << "{}\n";
    auto& tab = workspace.open_area_tab("inventory.caf.json", "Inventory");
    ASSERT_TRUE(tab.document.adopt(area->handle()));
    command.area_object = area->handle();
    const auto area_tab_id = tab.id;
    const auto initial_tabs = workspace.tabs().size();

    for (const auto owner : {actor->handle(), container->handle(), placeable->handle()}) {
        SCOPED_TRACE(owner.to_ull());
        auto* item = objects.load<nw::Item>("nw_wswss001");
        ASSERT_NE(item, nullptr);
        auto& inventory = owner == actor->handle() ? actor->inventory()
            : owner == container->handle()         ? container->inventory()
                                                   : placeable->inventory();
        ASSERT_TRUE(inventory.add_item(item));
        show_inventory(owner);
        auto click = capture_action("inventory_item_edit");
        ASSERT_TRUE(click);
        document->SetInnerRML("<div>DOM replaced before release</div>");
        auto effect = apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
        ASSERT_TRUE(effect.refresh_content);
        EXPECT_EQ(view.object_details.object, item->handle());
        EXPECT_EQ(smalls_rmlui_host().active_object(), item->handle());
        EXPECT_EQ(view.inventory_item_parents.size(), 1u);
        EXPECT_EQ(displayed_area_workbench_object(view, workspace, owner), item->handle());
        EXPECT_EQ(workspace.active_tab()->document.object(), area->handle());
        EXPECT_EQ(workspace.tabs().size(), initial_tabs);
        EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);

        const auto before = instance_value(item->handle());
        objects.components().get_or_create_locals(item->handle())->set_int("instance_value", before); // The field already exists for the ordinary editor command.
        const auto undo_count = workspace.undo_count();
        auto edited = backend.execute_command("object.variables.set_value", {"instance_value", "1", "37"}, command);
        ASSERT_TRUE(edited.ok()) << edited.message;
        EXPECT_EQ(instance_value(item->handle()), 37);
        EXPECT_EQ(workspace.undo_count(), undo_count + 1);
        EXPECT_TRUE(workspace.active_tab()->dirty);

        document->SetInnerRML("<div id='item_surface_details'></div><div id='item_object_header'>"
                              "<button id='item_object_back' class='area_object_list_back'>Back</button></div>");
        hydrate_object_workbench(document, view, workspace);
        auto back = capture_action("inventory_item_back");
        ASSERT_TRUE(back);
        ASSERT_TRUE(apply_object_workbench_click(*back, document, view, workspace, backend, shell, command).refresh_content);
        EXPECT_EQ(view.object_details.object, owner);
        EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::inventory);
        EXPECT_EQ(view.inventory_view.creature_inventory_selection, 0);
        EXPECT_TRUE(view.inventory_item_parents.empty());
        ASSERT_TRUE(workspace.undo(command).ok());
        EXPECT_EQ(instance_value(item->handle()), before);
        ASSERT_TRUE(workspace.redo(command).ok());
        EXPECT_EQ(instance_value(item->handle()), 37);
    }
    const std::array<std::string_view, 1> tabs{area_tab_id};
    auto saved = save_workspace_documents(workspace, project, tabs);
    ASSERT_TRUE(saved.ok()) << saved.message;
    EXPECT_FALSE(workspace.active_tab()->dirty);
    std::ifstream input{project / "inventory.caf.json"};
    const auto json = nlohmann::json::parse(input);
    auto* loaded = objects.make<nw::Area>();
    ASSERT_TRUE(deserialize(loaded, json));
    EXPECT_EQ(instance_value(nw::inventory_item_ptr(loaded->creatures.back()->inventory().items.front())->handle()), 37);
    EXPECT_EQ(instance_value(nw::inventory_item_ptr(loaded->items.back()->inventory().items.front())->handle()), 37);
    EXPECT_EQ(instance_value(nw::inventory_item_ptr(loaded->placeables.back()->inventory().items.front())->handle()), 37);
    loaded->clear();
    objects.destroy(loaded->handle());
    workspace.clear();
}

TEST_F(ClientInventoryWorkbench, NestedNavigationRejectsStaleClicksAndUnwindsDetachedItems)
{
    ASSERT_TRUE(load_placed_item_fixture());
    auto& objects = nw::kernel::objects();
    auto* area = objects.make<nw::Area>();
    auto* owner = objects.make<nw::Placeable>();
    auto* bag = objects.load<nw::Item>("x2_it_mbelt001");
    auto* item = objects.load<nw::Item>("nw_wswss001");
    ASSERT_TRUE(area && owner && bag && item);
    ASSERT_TRUE(make_container(*bag));
    area->placeables.push_back(owner);
    ASSERT_TRUE(owner->inventory().add_item(bag));
    ASSERT_TRUE(bag->inventory().add_item(item));
    show_inventory(owner->handle());
    EXPECT_FALSE(capture_action("inventory_item_edit")); // Blueprint tab has no control.
    document->SetInnerRML("<button class='inventory_item_edit'>Forged blueprint action</button>");
    auto click = capture_action("inventory_item_edit");
    ASSERT_TRUE(click);
    EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    auto& tab = workspace.open_area_tab("nested.caf.json", "Nested");
    ASSERT_TRUE(tab.document.adopt(area->handle()));
    command.area_object = area->handle();
    show_inventory(owner->handle());
    click = capture_action("inventory_item_edit");
    ASSERT_TRUE(click);
    const auto captured = *click;
    ++std::get<InventoryItemNavigationClick>(click->payload).module_generation;
    EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    click = captured;
    ++std::get<InventoryItemNavigationClick>(click->payload).mutation_epoch;
    EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    const auto area_tab_id = workspace.active_tab_id();
    ASSERT_TRUE(workspace.set_active_tab("first"));
    click = captured;
    EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    ASSERT_TRUE(workspace.set_active_tab(area_tab_id));
    click = captured;
    view.inventory_view.creature_inventory_selection = -1;
    EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    view.inventory_view.creature_inventory_selection = 0;
    click = captured;
    ASSERT_TRUE(owner->inventory().remove_item(bag));
    EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    ASSERT_TRUE(owner->inventory().add_item(bag));
    click = captured;
    ASSERT_TRUE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    select_surface(ObjectWorkbenchSurface::inventory);
    view.inventory_view.creature_inventory_selection = 0;
    document->SetInnerRML("<div id='item_surface_details'></div><div id='item_surface_inventory'></div>");
    hydrate_object_workbench(document, view, workspace);
    click = capture_action("inventory_item_edit");
    ASSERT_TRUE(click);
    ASSERT_TRUE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    EXPECT_EQ(view.inventory_item_parents.size(), 2u);
    EXPECT_EQ(displayed_area_workbench_object(view, workspace, owner->handle()), item->handle());
    EXPECT_EQ(displayed_area_workbench_object(view, workspace, bag->handle()), bag->handle());
    auto removed = remove_inventory_items(bag->handle(), std::array{item->handle()}, "Remove nested item", command);
    ASSERT_TRUE(removed.ok()) << removed.message;
    ASSERT_TRUE(removed.undo_action);
    workspace.push_undo(std::move(*removed.undo_action));
    removed.undo_action.reset();
    auto rows = collect_placed_item_owners(area->handle());
    ASSERT_TRUE(rows.error.empty()) << rows.error;
    EXPECT_TRUE(reconcile_inventory_item_navigation(view, workspace, rows.rows));
    EXPECT_EQ(view.object_details.object, bag->handle());
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::inventory);
    EXPECT_EQ(view.inventory_item_parents.size(), 1u);
    EXPECT_EQ(view.inventory_view.creature_inventory_selection, -1);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_TRUE(bag->inventory().has_item(item));
    EXPECT_EQ(view.object_details.object, bag->handle());
    ASSERT_TRUE(workspace.redo(command).ok());
    EXPECT_FALSE(bag->inventory().has_item(item));
    ASSERT_TRUE(owner->inventory().remove_item(bag));
    rows = collect_placed_item_owners(area->handle());
    EXPECT_TRUE(reconcile_inventory_item_navigation(view, workspace, rows.rows));
    EXPECT_EQ(view.object_details.object, owner->handle());
    EXPECT_TRUE(view.inventory_item_parents.empty());
    EXPECT_EQ(workspace.undo_count(), 1u);
    objects.destroy(bag->handle());
    workspace.clear();
}

TEST_F(ClientInventoryWorkbench, EquippedItemEditPreservesSlotAndResolvesCreatureVisualOwner)
{
    ASSERT_TRUE(load_placed_item_fixture());
    auto& objects = nw::kernel::objects();
    auto* area = objects.make<nw::Area>();
    auto* actor = objects.load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* item = objects.load<nw::Item>("x2_it_mbelt001");
    ASSERT_TRUE(area && actor && item);
    area->creatures.push_back(actor);
    actor->equipment.equips[static_cast<size_t>(nw::EquipIndex::belt)] = item->handle();
    auto& tab = workspace.open_area_tab("equipped.caf.json", "Equipped");
    ASSERT_TRUE(tab.document.adopt(area->handle()));
    command.area_object = area->handle();
    show_inventory(actor->handle());
    auto* edit_button = document->QuerySelector(".creature_equipment_edit[data-slot='10']");
    ASSERT_NE(edit_button, nullptr);
    context->Update();
    EXPECT_GT(edit_button->GetOffsetWidth(), 0);
    EXPECT_GT(edit_button->GetOffsetHeight(), 0);
    const auto point = edit_button->GetAbsoluteOffset() + Rml::Vector2f{edit_button->GetOffsetWidth() / 2, edit_button->GetOffsetHeight() / 2};
    EXPECT_EQ(context->GetElementAtPoint(point), edit_button);
    auto click = capture_object_workbench_click(edit_button, {}, view, workspace,
        backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_TRUE(std::holds_alternative<InventoryItemNavigationClick>(click->payload));
    ASSERT_TRUE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    EXPECT_EQ(view.object_details.object, item->handle());
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), item);
    EXPECT_EQ(workspace.undo_count(), 0u);
    auto rows = collect_placed_item_owners(area->handle());
    ASSERT_TRUE(rows.error.empty()) << rows.error;
    const auto equipped = std::ranges::find_if(rows.rows, [&](const auto& row) { return row.object == item->handle(); });
    ASSERT_NE(equipped, rows.rows.end());
    EXPECT_EQ(equipped->visual_object, actor->handle());
    EXPECT_EQ(rows.rows[equipped->parent].object, actor->handle());
    EXPECT_EQ(rows.rows[equipped->root].object, actor->handle());
    nlohmann::json instance;
    ASSERT_TRUE(nw::serialize(actor, instance, nw::SerializationProfile::instance));
    auto* reloaded = objects.make<nw::Creature>();
    ASSERT_TRUE(nw::deserialize(reloaded, instance, nw::SerializationProfile::instance));
    EXPECT_EQ(nw::get_equipped_item(reloaded, nw::EquipIndex::belt)->resref, item->resref);
    objects.destroy(reloaded->handle());
    ASSERT_TRUE(actor->inventory().add_item(item)); // Deliberate duplicate ownership is rejected as a batch.
    rows = collect_placed_item_owners(area->handle());
    EXPECT_FALSE(rows.error.empty());
    EXPECT_TRUE(rows.rows.empty());
    ASSERT_TRUE(actor->inventory().remove_item(item));
    workspace.clear();
}

TEST_F(ClientInventoryWorkbench, PlacedStoreItemEditingUsesManagedSelectionAndSavesTheInstance)
{
    ASSERT_TRUE(load_placed_item_fixture());
    auto& objects = nw::kernel::objects();
    auto* area = objects.make_area(nw::Resref{"start"});
    auto* store = objects.load_file<nw::Store>("test_data/user/development/storethief002.utm");
    ASSERT_TRUE(area && store);
    area->stores.push_back(store);
    auto& tab = workspace.open_area_tab("store.caf.json", "Store");
    ASSERT_TRUE(tab.document.adopt(area->handle()));
    command.area_object = area->handle();
    command.active_tab_id = tab.id;
    smalls_rmlui_host().publish_active_object(store->handle());
    activate_object_workbench(view, store->handle(), tab.id);
    view.object_workbench_surface = ObjectWorkbenchSurface::store_inventory;
    const auto refresh = [&] {
        std::string markup;
        append_object_workbench_markup(markup, view, workspace, backend);
        document->SetInnerRML(markup);
        return nw::kernel::runtime().execute_script("toolset.data_object_editor", "store_inventory_refresh", {}).ok();
    };
    ASSERT_TRUE(refresh());
    auto& host = ui_v1_host();
    auto click = capture_action("store_inventory_edit");
    ASSERT_TRUE(click);
    EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    ASSERT_TRUE(host.set_selected("data.store.inventory", UiListSelection{.index = 57}, false));
    click = capture_action("store_inventory_edit");
    ASSERT_TRUE(click);
    const auto captured = *click;
    ASSERT_TRUE(host.set_selected("data.store.inventory", UiListSelection{.index = 0}, false));
    EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    ASSERT_TRUE(host.set_selected("data.store.inventory", UiListSelection{.index = 57}, false));
    click = captured;
    document->SetInnerRML("<div>New DOM</div>");
    ASSERT_TRUE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    auto* item = nw::inventory_item_ptr(store->inventory().weapons.items.back());
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(view.object_details.object, item->handle());
    EXPECT_EQ(displayed_area_workbench_object(view, workspace, store->handle()), item->handle());
    objects.components().get_or_create_locals(item->handle())->set_int("instance_value", 0);
    const auto edited = backend.execute_command("object.variables.set_value", {"instance_value", "1", "23"}, command);
    ASSERT_TRUE(edited.ok()) << edited.message;
    EXPECT_EQ(workspace.undo_count(), 1u);
    document->SetInnerRML("<button class='inventory_item_back'>Back</button>");
    auto back = capture_action("inventory_item_back");
    ASSERT_TRUE(back);
    ASSERT_TRUE(apply_object_workbench_click(*back, document, view, workspace, backend, shell, command).refresh_content);
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::store_inventory);
    EXPECT_EQ(view.object_details.object, store->handle());
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(instance_value(item->handle()), 0);
    ASSERT_TRUE(workspace.redo(command).ok());
    EXPECT_EQ(instance_value(item->handle()), 23);
    const auto project = std::filesystem::path{"tmp/client_placed_item_editing"};
    std::filesystem::create_directories(project);
    std::ofstream{project / "store.caf.json"} << "{}\n";
    const std::array<std::string_view, 1> tabs{command.active_tab_id};
    auto saved = save_workspace_documents(workspace, project, tabs);
    ASSERT_TRUE(saved.ok()) << saved.message;
    std::ifstream input{project / "store.caf.json"};
    auto* loaded = objects.make<nw::Area>();
    ASSERT_TRUE(deserialize(loaded, nlohmann::json::parse(input)));
    EXPECT_EQ(instance_value(nw::inventory_item_ptr(loaded->stores.back()->inventory().weapons.items.back())->handle()), 23);
    loaded->clear();
    objects.destroy(loaded->handle());
    workspace.clear();
}

TEST_F(ClientInventoryWorkbench, MouseDragsEquipAndUnequipWithoutClickEditsAndCancelCleanly)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* item = nw::kernel::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_TRUE(actor && item);
    ASSERT_TRUE(actor->inventory().add_item(item));
    activate(actor->handle());
    auto& inventory = view.inventory_view;
    const auto target = object_workbench_target(view, workspace);
    const auto render = [&] {
        rebuild_active_creature_inventory(inventory, actor->handle());
        std::string markup{"<div style='display:flex;flex-direction:column;width:440px;height:680px;'>"};
        append_creature_inventory_markup(markup, inventory, target);
        document->SetInnerRML(markup + "</div>");
        context->Update();
    };
    render();
    DragListener listener{*this};
    for (const auto* event : inventory_workbench_drag_events) {
        context->AddEventListener(event, &listener);
    }
    const auto detach = create_scope_exit([&] {
        for (const auto* event : inventory_workbench_drag_events) {
            context->RemoveEventListener(event, &listener);
        }
    });
    const auto move_to = [&](Rml::Element& element) {
        context->ProcessMouseMove(static_cast<int>(element.GetAbsoluteLeft() + element.GetOffsetWidth() / 2),
            static_cast<int>(element.GetAbsoluteTop() + element.GetOffsetHeight() / 2), 0);
    };
    for (const bool equip : {true, false}) {
        auto* slot = document->QuerySelector(".creature_equipment_slot[data-slot='10']");
        auto* board = document->GetElementById("creature_inventory_board");
        ASSERT_TRUE(slot && board);
        auto click = capture_inventory_workbench_click(slot, inventory, target, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, InventoryWorkbenchClickKind::none);
        EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        auto* source_element = equip ? document->QuerySelector(".creature_inventory_item") : slot;
        auto* destination = equip ? slot : board;
        ASSERT_NE(source_element, nullptr);
        move_to(*source_element);
        context->ProcessMouseButtonDown(0, 0);
        move_to(*destination);
        context->Update();
        ASSERT_TRUE(inventory.drag_source);
        EXPECT_TRUE(source_element->IsClassSet("inventory_drag_source"));
        EXPECT_TRUE(destination->IsClassSet("inventory_drop_target"));
        EXPECT_FALSE(sync_creature_inventory_window(document, inventory, target, true));
        EXPECT_EQ(document->GetElementById("creature_inventory_board"), board);
        const auto history = workspace.undo_count();
        context->ProcessMouseButtonUp(0, 0);
        ASSERT_TRUE(inventory.pending_drop);
        EXPECT_FALSE(inventory.drag_source);
        EXPECT_FALSE(source_element->IsClassSet("inventory_drag_source"));
        EXPECT_FALSE(destination->IsClassSet("inventory_drop_target"));
        EXPECT_EQ(workspace.undo_count(), history);
        auto drop = std::exchange(inventory.pending_drop, std::nullopt);
        ASSERT_TRUE(apply_inventory_workbench_click(*drop, inventory, target, workspace, backend, shell, command));
        EXPECT_EQ(workspace.undo_count(), history + 1);
        EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), equip ? item : nullptr);
        EXPECT_EQ(actor->inventory().has_item(item), !equip);
        render();
    }
    // Rearrange the carried item in the same pack, with a cell-sized footprint
    // rather than a whole-board target. Undo/redo retain the exact coordinates.
    auto* carried = document->QuerySelector(".creature_inventory_item");
    auto* board = document->GetElementById("creature_inventory_board");
    ASSERT_TRUE(carried && board);
    const auto before_move = actor->inventory().items.back();
    move_to(*carried);
    context->ProcessMouseButtonDown(0, 0);
    context->ProcessMouseMove(static_cast<int>(board->GetAbsoluteLeft() + 8 * 32 + 8),
        static_cast<int>(board->GetAbsoluteTop() + 4 * 32 + 8), 0);
    context->Update();
    ASSERT_TRUE(inventory.drag_source);
    EXPECT_TRUE(board->IsClassSet("inventory_drop_target"));
    auto* outline = board->QuerySelector(".inventory_drop_outline");
    ASSERT_NE(outline, nullptr);
    EXPECT_EQ(outline->GetOffsetWidth(), 64.0f);
    EXPECT_EQ(outline->GetOffsetHeight(), 32.0f);
    context->ProcessMouseButtonUp(0, 0);
    ASSERT_TRUE(inventory.pending_drop);
    auto moved = std::exchange(inventory.pending_drop, std::nullopt);
    ASSERT_TRUE(apply_inventory_workbench_click(*moved, inventory, target, workspace, backend, shell, command));
    const auto after_move = actor->inventory().items.back();
    EXPECT_EQ(std::pair(after_move.pos_x, after_move.pos_y), actor->inventory().slot_to_xy({0, 4, 7}));
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(actor->inventory().items.back(), before_move);
    ASSERT_TRUE(workspace.redo(command).ok());
    EXPECT_EQ(actor->inventory().items.back(), after_move);
    ASSERT_TRUE(workspace.undo(command).ok());
    render();
    auto* source_element = document->QuerySelector(".creature_inventory_item");
    auto* slot = document->QuerySelector(".creature_equipment_slot[data-slot='10']");
    ASSERT_TRUE(source_element && slot);
    move_to(*source_element);
    context->ProcessMouseButtonDown(0, 0);
    move_to(*slot);
    ASSERT_TRUE(inventory.drag_source);
    cancel_inventory_workbench_drag(document, inventory);
    EXPECT_FALSE(inventory.drag_source);
    EXPECT_FALSE(inventory.pending_drop);
    EXPECT_FALSE(slot->IsClassSet("inventory_drop_target"));
    EXPECT_FALSE(source_element->IsClassSet("inventory_drag_source"));
    EXPECT_EQ(workspace.undo_count(), 2);
    EXPECT_TRUE(actor->inventory().has_item(item));
    // A tab switch after drag start invalidates the source context before drop.
    const auto original_tab = workspace.active_tab_id();
    move_to(*source_element);
    context->ProcessMouseButtonDown(0, 0);
    move_to(*slot);
    ASSERT_TRUE(inventory.drag_source);
    workspace.open_tab("other-inventory", "Other", WorkspaceTabKind::preview);
    context->ProcessMouseButtonUp(0, 0);
    EXPECT_FALSE(inventory.pending_drop);
    EXPECT_EQ(workspace.undo_count(), 0); // the newly selected tab has no edits
    ASSERT_TRUE(workspace.set_active_tab(original_tab));
    EXPECT_EQ(workspace.undo_count(), 2);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), item);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_TRUE(actor->inventory().has_item(item));
}

TEST_F(ClientInventoryWorkbench, NativeSelectionEquipmentAndUndoPreserveLiveItemIdentity)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* item = nw::kernel::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(actor, nullptr);
    ASSERT_NE(item, nullptr);
    ASSERT_TRUE(actor->inventory().add_item(item));
    ASSERT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), nullptr);
    const auto before = actor->inventory().items.back();
    activate(actor->handle());
    InventoryWorkbenchViewState inventory;
    rebuild_active_creature_inventory(inventory, actor->handle());
    ASSERT_EQ(inventory.creature_inventory.status, InventoryViewStatus::ready);
    const auto source_index = static_cast<int32_t>(inventory.creature_inventory.inventory.back().source_index);
    const auto target = object_workbench_target(view, workspace);
    document->SetInnerRML("<div class='creature_inventory_item' data-key='" + std::to_string(source_index) + "'><span id='target'>Item</span></div>");
    auto click = capture_inventory_workbench_click(document->GetElementById("target"), inventory, target, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    EXPECT_EQ(click->inventory_item, item->handle());
    EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
    document->SetInnerRML("<div>Replacement</div>");
    ASSERT_TRUE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
    EXPECT_EQ(inventory.creature_inventory_selection, source_index);
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));

    document->SetInnerRML("<div id='source' class='creature_inventory_item' data-key='"
        + std::to_string(inventory.creature_inventory_selection)
        + "'>Item</div><div id='target' class='creature_equipment_slot' data-slot='10'>Belt</div>"
          "<div id='pack' class='creature_inventory_board'></div>");
    click = capture_drop(inventory, document->GetElementById("source"), document->GetElementById("target"));
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, InventoryWorkbenchClickKind::equipment);
    EXPECT_EQ(click->inventory_item, item->handle());
    EXPECT_EQ(click->selection, source_index);
    ASSERT_TRUE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), item);
    EXPECT_FALSE(actor->inventory().has_item(item));
    EXPECT_EQ(inventory.creature_inventory_selection, -1);
    const auto log_count = shell.output_lines.size();
    EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
    EXPECT_EQ(shell.output_lines.size(), log_count);

    rebuild_active_creature_inventory(inventory, actor->handle());
    click = capture_drop(inventory, document->GetElementById("target"), document->GetElementById("pack"));
    ASSERT_TRUE(click);
    EXPECT_EQ(click->equipped_item, item->handle());
    ASSERT_TRUE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 2);
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), nullptr);
    EXPECT_TRUE(actor->inventory().has_item(item));
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), item);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), nullptr);
    const auto restored = std::find_if(actor->inventory().items.begin(), actor->inventory().items.end(),
        [&](const auto& entry) { return nw::inventory_item_ptr(entry) == item; });
    ASSERT_NE(restored, actor->inventory().items.end());
    EXPECT_EQ(restored->pos_x, before.pos_x);
    EXPECT_EQ(restored->pos_y, before.pos_y);
    EXPECT_EQ(restored->infinite, before.infinite);
}

TEST_F(ClientInventoryWorkbench, SelectedInventoryItemReplacesOccupiedSlotInOneAction)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto& objects = nw::kernel::objects();
    auto* actor = objects.load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* old = objects.load<nw::Item>("x2_it_mbelt001");
    auto* incoming = objects.load<nw::Item>("x2_it_mbelt001");
    ASSERT_TRUE(actor && old && incoming);
    ASSERT_TRUE(nw::equip_item_in_slot(actor, old, nw::EquipIndex::belt));
    ASSERT_TRUE(actor->inventory().add_item(incoming));
    activate(actor->handle());
    InventoryWorkbenchViewState inventory;
    rebuild_active_creature_inventory(inventory, actor->handle());
    inventory.creature_inventory_selection = 0;
    const auto target = object_workbench_target(view, workspace);
    document->SetInnerRML("<div id='source' class='creature_inventory_item' data-key='"
        + std::to_string(inventory.creature_inventory_selection)
        + "'>Item</div><div id='target' class='creature_equipment_slot' data-slot='10'>Belt</div>"
          "<div id='pack' class='creature_inventory_board'></div>");
    auto click = capture_drop(inventory, document->GetElementById("source"), document->GetElementById("target"));
    ASSERT_TRUE(click);
    EXPECT_EQ(click->equipped_item, old->handle());
    EXPECT_EQ(click->inventory_item, incoming->handle());
    document->SetInnerRML("<div>Replaced DOM</div>");
    ASSERT_TRUE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), incoming);
    EXPECT_TRUE(actor->inventory().has_item(old));
    EXPECT_EQ(workspace.undo_count(), 1u);
    EXPECT_EQ(inventory.creature_inventory_selection, -1);
    EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), old);
    EXPECT_TRUE(actor->inventory().has_item(incoming));
    ASSERT_TRUE(workspace.redo(command).ok());
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), incoming);
}

TEST_F(ClientInventoryWorkbench, NativePagesAndSelectionShareTheThreeLiveGridOwnerTypes)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* item_owner = nw::kernel::objects().load<nw::Item>("x2_it_mbelt001");
    auto* placeable = nw::kernel::objects().make<nw::Placeable>();
    ASSERT_NE(actor, nullptr);
    ASSERT_NE(item_owner, nullptr);
    ASSERT_NE(placeable, nullptr);
    for (const auto object : {actor->handle(), item_owner->handle(), placeable->handle()}) {
        SCOPED_TRACE(object.to_ull());
        auto* item = nw::kernel::objects().load<nw::Item>("nw_wswss001");
        ASSERT_NE(item, nullptr);
        auto& grid = object == actor->handle() ? actor->inventory()
            : object == item_owner->handle()   ? item_owner->inventory()
                                               : placeable->inventory();
        ASSERT_TRUE(grid.add_item(item));
        activate(object);
        InventoryWorkbenchViewState inventory;
        rebuild_active_creature_inventory(inventory, object);
        ASSERT_EQ(inventory.creature_inventory.status, InventoryViewStatus::ready);
        const auto index = inventory.creature_inventory.inventory.back().source_index;
        const auto desired_page = grid.pages() > 1 ? 1 : 0;
        const auto target = object_workbench_target(view, workspace);
        document->SetInnerRML("<div id='item' class='creature_inventory_item' data-key='" + std::to_string(index)
            + "'>Item</div><button id='page' class='creature_inventory_page' data-page='" + std::to_string(desired_page) + "'>Page</button>");
        auto click = capture_inventory_workbench_click(document->GetElementById("item"), inventory, target, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        ASSERT_TRUE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        EXPECT_EQ(inventory.creature_inventory_selection, static_cast<int32_t>(index));
        click = capture_inventory_workbench_click(document->GetElementById("page"), inventory, target, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        ASSERT_TRUE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        EXPECT_EQ(inventory.creature_inventory_page, desired_page);
        EXPECT_EQ(inventory.creature_inventory_selection, -1);
        EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        EXPECT_EQ(workspace.undo_count(), 0);
    }
}

TEST_F(ClientInventoryWorkbench, NativeRemovalUsesCapturedSelectionAcrossGridOwners)
{
    ASSERT_TRUE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* item_owner = nw::kernel::objects().load<nw::Item>("x2_it_mbelt001");
    auto* placeable = nw::kernel::objects().make<nw::Placeable>();
    ASSERT_NE(actor, nullptr);
    ASSERT_NE(item_owner, nullptr);
    ASSERT_NE(placeable, nullptr);
    for (const auto object : {actor->handle(), item_owner->handle(), placeable->handle()}) {
        SCOPED_TRACE(object.to_ull());
        auto* item = nw::kernel::objects().load<nw::Item>("x2_it_mbelt001");
        ASSERT_NE(item, nullptr);
        auto& grid = object == actor->handle() ? actor->inventory()
            : object == item_owner->handle()   ? item_owner->inventory()
                                               : placeable->inventory();
        ASSERT_TRUE(grid.add_item(item));
        activate(object);
        InventoryWorkbenchViewState inventory;
        rebuild_active_creature_inventory(inventory, object);
        ASSERT_EQ(inventory.creature_inventory.status, InventoryViewStatus::ready);
        const auto target = object_workbench_target(view, workspace);
        std::string markup;
        append_creature_inventory_markup(markup, inventory, target);
        document->SetInnerRML(markup);
        auto* button = document->GetElementById("creature_inventory_remove");
        ASSERT_NE(button, nullptr);
        auto click = capture_inventory_workbench_click(button, inventory, target, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, InventoryWorkbenchClickKind::none);
        EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        inventory.creature_inventory_selection = static_cast<int32_t>(inventory.creature_inventory.inventory.back().source_index);
        click = capture_inventory_workbench_click(button, inventory, target, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        ASSERT_EQ(click->kind, InventoryWorkbenchClickKind::remove);
        EXPECT_EQ(click->inventory_item, item->handle());
        const auto captured = *click;
        auto wrong_owner = target;
        wrong_owner.object = nw::ObjectHandle{};
        EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, wrong_owner, workspace, backend, shell, command));
        click = captured;
        inventory.creature_inventory_selection = -1;
        EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        inventory.creature_inventory_selection = captured.selection;
        click = captured;
        // DOM replacement cannot invalidate the owning native command values.
        document->SetInnerRML("<div>Refreshed</div>");
        const auto undo_count = workspace.undo_count();
        ASSERT_TRUE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        EXPECT_FALSE(grid.has_item(item));
        EXPECT_TRUE(nw::kernel::objects().valid(item->handle()));
        EXPECT_EQ(inventory.creature_inventory_selection, -1);
        EXPECT_EQ(workspace.undo_count(), undo_count + 1);
        EXPECT_TRUE(workspace.active_tab()->dirty);
        EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        ASSERT_TRUE(workspace.undo(command).ok());
        EXPECT_TRUE(grid.has_item(item));
        rebuild_active_creature_inventory(inventory, object);
        inventory.creature_inventory_selection = captured.selection;
        click = captured;
        EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
        ASSERT_TRUE(workspace.redo(command).ok());
        EXPECT_FALSE(grid.has_item(item));
    }
}

TEST_F(ClientInventoryWorkbench, NativeDenseSourceAndSlotChangesRejectBeforeAnEdit)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* first = nw::kernel::objects().load<nw::Item>("x2_it_mbelt001");
    auto* second = nw::kernel::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(actor, nullptr);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_TRUE(actor->inventory().add_item(first));
    ASSERT_TRUE(actor->inventory().add_item(second));
    activate(actor->handle());
    InventoryWorkbenchViewState inventory;
    rebuild_active_creature_inventory(inventory, actor->handle());
    const auto index = static_cast<int32_t>(inventory.creature_inventory.inventory.size() - 2);
    const auto target = object_workbench_target(view, workspace);
    document->SetInnerRML("<div id='item' class='creature_inventory_item' data-key='" + std::to_string(index)
        + "'>Item</div><div id='slot' class='creature_equipment_slot' data-slot='10'>Belt</div>");
    auto click = capture_inventory_workbench_click(document->GetElementById("item"), inventory, target, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(click->inventory_item, first->handle());
    // Simulate an unsignaled live source reorder with two identical blueprints.
    const auto epoch = object_mutation_state().epoch;
    std::swap(actor->inventory().items[static_cast<size_t>(index)], actor->inventory().items[static_cast<size_t>(index + 1)]);
    EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
    EXPECT_EQ(inventory.creature_inventory_selection, -1);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    std::swap(actor->inventory().items[static_cast<size_t>(index)], actor->inventory().items[static_cast<size_t>(index + 1)]);

    inventory.creature_inventory_selection = index;
    const auto original = capture_drop(inventory, document->GetElementById("item"), document->GetElementById("slot"));
    ASSERT_TRUE(original);
    ASSERT_EQ(original->kind, InventoryWorkbenchClickKind::equipment);
    const auto log_count = shell.output_lines.size();
    click = original;
    inventory.creature_inventory_selection = index + 1;
    EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
    inventory.creature_inventory_selection = index;
    click = original;
    ++click->module_generation;
    EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
    click = original;
    auto other = target;
    other.object = first->handle();
    EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, other, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_EQ(shell.output_lines.size(), log_count);

    CommandArgs args{CommandArg::positional_string(std::to_string(index + 1)), CommandArg::positional_string("10")};
    ASSERT_TRUE(backend.execute_command({"object.creature.equip_inventory_item", std::move(args)}, command).ok());
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), second);
    click = original;
    // Keep the fixture's epoch current to isolate live slot identity validation.
    click->mutation_epoch = object_mutation_state().epoch;
    EXPECT_FALSE(apply_inventory_workbench_click(*click, inventory, target, workspace, backend, shell, command));
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::belt), second);
    EXPECT_TRUE(actor->inventory().has_item(first));
    EXPECT_EQ(shell.output_lines.size(), log_count);
}

TEST_F(ClientInventoryWorkbench, NativeCaptureRejectsMalformedAndUnavailableControls)
{
    InventoryWorkbenchViewState inventory;
    document->SetInnerRML("<div id='slot' class='creature_equipment_slot' data-slot='18'>Slot</div>"
                          "<div id='item' class='creature_inventory_item' data-key='2147483648'>Item</div>"
                          "<button id='page' class='creature_inventory_page' data-page='-1'>Page</button><div id='other'>Other</div>");
    for (const char* id : {"slot", "item", "page"}) {
        const auto click = capture_inventory_workbench_click(document->GetElementById(id), inventory,
            object_workbench_target(view, workspace), workspace, backend.module_generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, InventoryWorkbenchClickKind::none);
        EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
        EXPECT_TRUE(click->tab_id.empty());
    }
    EXPECT_FALSE(capture_inventory_workbench_click(document->GetElementById("other"), inventory,
        object_workbench_target(view, workspace), workspace, backend.module_generation()));
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientInventoryWorkbench, RealEquipmentGridSelectionAndIconsKeepTheirOwner)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* item = nw::kernel::objects().load<nw::Item>("x2_it_mbelt001");
    ASSERT_NE(actor, nullptr);
    ASSERT_NE(item, nullptr);
    use_icon_fixture(item->handle());
    ASSERT_TRUE(actor->inventory().add_item(item));
    activate(actor->handle());
    InventoryWorkbenchViewState inventory;
    auto* const bound_textures = &inventory.item_icon_cache.textures;
    inventory.creature_inventory_page = std::numeric_limits<int32_t>::max();
    inventory.creature_inventory_selection = std::numeric_limits<int32_t>::max();
    rebuild_active_creature_inventory(inventory, actor->handle());
    ASSERT_EQ(inventory.creature_inventory.status, InventoryViewStatus::ready) << inventory.creature_inventory.diagnostic;
    EXPECT_EQ(inventory.creature_inventory_page, 0);
    EXPECT_EQ(inventory.creature_inventory_selection, -1);
    ASSERT_FALSE(inventory.creature_inventory.inventory.empty());
    const auto row = inventory.creature_inventory.inventory.back();
    ASSERT_EQ(row.item, item->handle());
    inventory.creature_inventory_page = row.page;
    inventory.creature_inventory_selection = static_cast<int32_t>(row.source_index);
    const std::string icon_source{inventory.creature_inventory.text_view(row.icon_source)};
    ASSERT_FALSE(icon_source.empty());
    ASSERT_NE(find_generated_texture(*bound_textures, icon_source), nullptr);
    const auto texture_count = bound_textures->size();
    ASSERT_GT(texture_count, 0);
    const auto target = object_workbench_target(view, workspace);
    std::string markup;
    append_creature_inventory_markup(markup, inventory, target);
    document->SetInnerRML(markup);
    context->Update();
    Rml::ElementList slots;
    document->GetElementsByClassName(slots, "creature_equipment_slot");
    EXPECT_EQ(slots.size(), 18);
    auto* board = document->GetElementById("creature_inventory_board");
    ASSERT_NE(board, nullptr);
    Rml::ElementList selected;
    board->GetElementsByClassName(selected, "selected");
    ASSERT_EQ(selected.size(), 1);
    EXPECT_EQ(selected.front()->GetAttribute<int>("data-key", -1), static_cast<int>(row.source_index));
    EXPECT_EQ(document->GetElementById("creature_inventory_count")->GetInnerRML(),
        std::to_string(inventory.creature_inventory.inventory.size()));
    EXPECT_TRUE(sync_creature_inventory_window(document, inventory, target, true));
    board = document->GetElementById("creature_inventory_board");
    EXPECT_FALSE(sync_creature_inventory_window(document, inventory, target, false));
    EXPECT_EQ(document->GetElementById("creature_inventory_board"), board);
    rebuild_active_creature_inventory(inventory, actor->handle());
    EXPECT_EQ(inventory.creature_inventory_selection, static_cast<int32_t>(row.source_index));
    EXPECT_EQ(inventory.creature_inventory_page, row.page);
    EXPECT_EQ(&inventory.item_icon_cache.textures, bound_textures);
    EXPECT_EQ(bound_textures->size(), texture_count);
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    EXPECT_TRUE(sync_creature_inventory_window(document, inventory, object_workbench_target(view, workspace), true));
    EXPECT_NE(document->GetElementById("creature_inventory_page_surface")->GetInnerRML().find("Waiting for a live object inventory."), std::string::npos);
    clear_active_creature_inventory(inventory);
    EXPECT_EQ(inventory.creature_inventory_page, 0);
    EXPECT_EQ(inventory.creature_inventory_selection, -1);
    EXPECT_TRUE(inventory.creature_inventory.inventory.empty());
    EXPECT_EQ(bound_textures->size(), texture_count);
}

TEST_F(ClientInventoryWorkbench, SharedItemAndPlaceableGridsReportInvalidFootprints)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* item_owner = nw::kernel::objects().load<nw::Item>("x2_it_mbelt001");
    auto* placeable = nw::kernel::objects().make<nw::Placeable>();
    ASSERT_NE(item_owner, nullptr);
    ASSERT_NE(placeable, nullptr);
    InventoryWorkbenchViewState inventory;
    for (auto object : std::array{item_owner->handle(), placeable->handle()}) {
        auto* item = nw::kernel::objects().load<nw::Item>("nw_wswss001");
        ASSERT_NE(item, nullptr);
        use_icon_fixture(item->handle());
        ASSERT_TRUE(object.type == nw::ObjectType::item
                ? item_owner->inventory().add_item(item)
                : placeable->inventory().add_item(item));
        activate(object);
        rebuild_active_creature_inventory(inventory, object);
        ASSERT_EQ(inventory.creature_inventory.status, InventoryViewStatus::ready) << inventory.creature_inventory.diagnostic;
        ASSERT_EQ(inventory.creature_inventory.inventory.size(), 1);
        std::string markup;
        append_creature_inventory_markup(markup, inventory, object_workbench_target(view, workspace));
        EXPECT_NE(markup.find("item_inventory_editor"), std::string::npos);
        EXPECT_EQ(markup.find("creature_equipment_slot"), std::string::npos);
        document->SetInnerRML(markup);
        context->Update();
        ASSERT_NE(document->GetElementById("creature_inventory_board"), nullptr);
        ASSERT_TRUE(nw::kernel::objects().components().set_item_layout(item->handle(), 11, 1));
        rebuild_active_creature_inventory(inventory, object);
        EXPECT_EQ(inventory.creature_inventory.status, InventoryViewStatus::invalid_data);
        EXPECT_FALSE(inventory.creature_inventory.diagnostic.empty());
        EXPECT_TRUE(sync_creature_inventory_window(document, inventory, object_workbench_target(view, workspace), true));
        EXPECT_NE(document->GetElementById("creature_inventory_page_surface")->GetInnerRML().find("error"), std::string::npos);
        EXPECT_EQ(document->GetElementById("creature_inventory_count")->GetInnerRML(), "0");
    }
    rebuild_active_creature_inventory(inventory, nw::ObjectHandle{});
    EXPECT_EQ(inventory.creature_inventory.status, InventoryViewStatus::invalid_object);
    EXPECT_EQ(inventory.creature_inventory_page, 0);
    EXPECT_EQ(inventory.creature_inventory_selection, -1);
}

class ClientAppearanceView : public ClientObjectWorkbench {
protected:
    bool preload_runtime_modules() const override { return false; }
    bool restart_kernel_on_teardown() const override { return false; }
    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        ClientObjectWorkbench::SetUp();
    }
    void load_fixture()
    {
        ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
        auto& runtime = nw::kernel::runtime();
        runtime.add_module_path("stdlib/core");
        runtime.add_module_path("stdlib/nwn1");
        runtime.add_module_path("stdlib/toolset");
        ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);
    }
};

TEST_F(ClientAppearanceView, WorkbenchDemandBuildsOnlyVisibleCollections)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/wizard_pm.utc");
    ASSERT_NE(actor, nullptr);
    auto* locals = nw::kernel::objects().components().get_or_create_locals(actor->handle());
    ASSERT_NE(locals, nullptr);
    locals->set_int("visible_value", 1);
    smalls_rmlui_host().publish_active_object(actor->handle());
    std::filesystem::create_directories("tmp/client_workbench_demand");
    const std::string trace_path = "tmp/client_workbench_demand/activation.jsonl";
    ClientEditTrace trace{trace_path.c_str()};
    ASSERT_TRUE(trace.valid());
    trace.begin_frame(0);
    activate_object_workbench(view, actor->handle(), workspace.active_tab_id());
    ASSERT_TRUE(trace.end_frame(1, false, 0, 0));
    ASSERT_EQ(view.object_details.status, ObjectDetailsStatus::ready);
    EXPECT_EQ(view.object_variables.object, nw::ObjectHandle{});
    EXPECT_TRUE(view.object_variables.rows.empty());
    EXPECT_EQ(view.creature_view.creature_class_presentation.status, ObjectDetailsStatus::empty);
    EXPECT_EQ(view.creature_view.creature_feats.status, CreatureFeatViewStatus::empty);
    EXPECT_EQ(view.creature_view.creature_spells.status, CreatureSpellViewStatus::empty);
    EXPECT_EQ(view.inventory_view.creature_inventory.status, InventoryViewStatus::empty);
    std::ifstream input{trace_path};
    const auto measured = nlohmann::json::parse(input);
    EXPECT_EQ(measured["calls"]["details"], 1);
    for (const auto* phase : {"variables", "classes", "feats", "spells", "inventory"}) {
        EXPECT_EQ(measured["calls"][phase], 0) << phase;
    }

    select_surface(ObjectWorkbenchSurface::variables);
    ASSERT_EQ(view.object_variables.status, ObjectVariableSnapshotStatus::ready);
    const auto value = [&] {
        const auto row = std::ranges::find(view.object_variables.rows, "visible_value",
            [](const auto& entry) { return entry.variable.name; });
        EXPECT_NE(row, view.object_variables.rows.end());
        return row == view.object_variables.rows.end() ? -1 : row->variable.integer;
    };
    EXPECT_EQ(value(), 1);
    select_surface(ObjectWorkbenchSurface::details);
    locals->set_int("visible_value", 42);
    ASSERT_TRUE(refresh_object_workbench_snapshots(view, actor->handle()));
    EXPECT_EQ(value(), 1); // Hidden rows were not rebuilt.
    select_surface(ObjectWorkbenchSurface::variables);
    EXPECT_EQ(value(), 42); // Entry refreshes changed values.
    select_surface(ObjectWorkbenchSurface::classes);
    EXPECT_EQ(view.creature_view.creature_class_presentation.status, ObjectDetailsStatus::ready);
    select_surface(ObjectWorkbenchSurface::feats);
    EXPECT_EQ(view.creature_view.creature_feats.status, CreatureFeatViewStatus::ready);
    select_surface(ObjectWorkbenchSurface::spells);
    EXPECT_EQ(view.creature_view.creature_spells.status, CreatureSpellViewStatus::ready);
    select_surface(ObjectWorkbenchSurface::inventory);
    EXPECT_EQ(view.inventory_view.creature_inventory.status, InventoryViewStatus::ready);
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientAppearanceView, WorkbenchActivationAndMutationRetainTheirDifferentState)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/wizard_pm.utc");
    auto* other = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    ASSERT_NE(other, nullptr);
    smalls_rmlui_host().publish_active_object(actor->handle());
    activate_object_workbench(view, actor->handle(), workspace.active_tab_id());
    ASSERT_EQ(view.object_details.status, ObjectDetailsStatus::ready);
    ASSERT_EQ(view.creature_view.creature_spells.status, CreatureSpellViewStatus::empty);
    select_surface(ObjectWorkbenchSurface::spells);
    ASSERT_EQ(view.creature_view.creature_spells.status, CreatureSpellViewStatus::ready);
    view.creature_view.creature_feat_query = "retained feat query";
    view.creature_view.creature_spell_query = "retained spell query";
    view.object_workbench_surface = ObjectWorkbenchSurface::spells;
    view.inventory_view.creature_inventory_selection = -1;
    const auto selected_class = view.creature_view.creature_spells.selected_class;
    const auto selected_metamagic = view.creature_view.creature_spells.selected_metamagic;
    EXPECT_TRUE(refresh_object_workbench_snapshots(view, actor->handle()));
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::spells);
    EXPECT_EQ(view.creature_view.creature_feat_query, "retained feat query");
    EXPECT_EQ(view.creature_view.creature_spell_query, "retained spell query");
    EXPECT_EQ(view.creature_view.creature_spells.selected_class, selected_class);
    EXPECT_EQ(view.creature_view.creature_spells.selected_metamagic, selected_metamagic);
    EXPECT_FALSE(refresh_object_workbench_snapshots(view, other->handle()));
    EXPECT_EQ(view.object_details.object, actor->handle());

    view.inventory_view.creature_inventory_page = 7;
    view.inventory_view.creature_inventory_selection = 8;
    view.appearance_view.appearance_selector_open = true;
    view.appearance_view.sound_resource_selector_open = true;
    smalls_rmlui_host().publish_active_object(other->handle());
    activate_object_workbench(view, other->handle(), workspace.active_tab_id());
    EXPECT_EQ(view.object_details.object, other->handle());
    EXPECT_EQ(view.object_workbench_surface, default_object_workbench_surface());
    EXPECT_EQ(view.inventory_view.creature_inventory_page, 0);
    EXPECT_EQ(view.inventory_view.creature_inventory_selection, -1);
    EXPECT_FALSE(view.appearance_view.appearance_selector_open);
    EXPECT_FALSE(view.appearance_view.sound_resource_selector_open);
    EXPECT_EQ(view.creature_view.creature_feat_query, "retained feat query");
    EXPECT_EQ(view.creature_view.creature_spell_query, "retained spell query");
    clear_object_workbench_snapshots(view);
    clear_object_workbench_children(view);
    EXPECT_TRUE(view.creature_view.creature_feats.rows.empty());
    EXPECT_TRUE(view.creature_view.creature_spells.rows.empty());
    EXPECT_EQ(view.inventory_view.creature_inventory.inventory.size(), 0);
    EXPECT_FALSE(refresh_object_workbench_snapshots(view, other->handle()));
}

TEST_F(ClientAppearanceView, WorkspaceDocumentMarkupDelegatesLiveSurfacesAndPreservesFallbacks)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/wizard_pm.utc");
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(actor, nullptr);
    ASSERT_NE(area, nullptr);
    area->creatures.push_back(actor);
    const auto cleanup = create_scope_exit([&] {
        area->creatures.clear();
        nw::kernel::objects().destroy(area->handle());
    });
    smalls_rmlui_host().publish_active_object(actor->handle());
    activate_object_workbench(view, actor->handle(), workspace.active_tab_id());
    AreaTileEditorState tiles;
    DialogViewState dialog;
    workspace.open_tab("area", "Area <&\" β", WorkspaceTabKind::area);
    const auto append = [&](AreaWorkspaceSurface surface) {
        std::string markup;
        append_workspace_document_markup(markup, *workspace.active_tab(), workspace,
            backend, view, surface, tiles, dialog, area->handle());
        document->SetInnerRML(markup);
        context->Update();
        return markup;
    };
    for (const auto surface : {AreaWorkspaceSurface::properties, AreaWorkspaceSurface::objects, AreaWorkspaceSurface::tiles}) {
        const auto markup = append(surface);
        EXPECT_NE(markup.find("Area &lt;&amp;&quot; β"), std::string::npos);
        ASSERT_NE(document->GetElementById("workspace_viewer_viewport"), nullptr);
        Rml::ElementList tabs;
        document->GetElementsByClassName(tabs, "area_workspace_tab");
        ASSERT_EQ(tabs.size(), 3u);
        size_t active = 0;
        for (auto* tab : tabs) {
            active += tab->IsClassSet("active");
            const auto captured = capture_area_workspace_surface_click(tab);
            ASSERT_TRUE(captured);
            ASSERT_TRUE(captured->surface);
            if (tab->IsClassSet("active")) { EXPECT_EQ(*captured->surface, surface); }
        }
        EXPECT_EQ(active, 1u);
        if (surface == AreaWorkspaceSurface::objects) {
            Rml::ElementList rows;
            document->GetElementsByClassName(rows, "area_object_row");
            ASSERT_EQ(rows.size(), 1u);
            rows.front()->SetPseudoClass("active", true);
            const auto captured = capture_placed_area_object_click(rows.front()->GetChild(0));
            ASSERT_TRUE(captured);
            EXPECT_EQ(captured->object, actor->handle());
        } else if (surface == AreaWorkspaceSurface::tiles) {
            EXPECT_NE(document->GetElementById("area_tile_palette"), nullptr);
        }
    }
    workspace.open_tab("first", "First", WorkspaceTabKind::preview);
    view.object_workbench_surface = ObjectWorkbenchSurface::spells;
    const auto preview = append(AreaWorkspaceSurface::properties);
    EXPECT_EQ(preview.find("data_workbench_only"), std::string::npos);
    EXPECT_NE(document->GetElementById("workspace_viewer_viewport"), nullptr);
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    smalls_rmlui_host().publish_active_object(sound->handle());
    activate_object_workbench(view, sound->handle(), workspace.active_tab_id());
    EXPECT_NE(append(AreaWorkspaceSurface::properties).find("data_workbench_only"), std::string::npos);
    workspace.open_tab("dialog", "Dialog", WorkspaceTabKind::dialog);
    EXPECT_EQ(append(AreaWorkspaceSurface::properties), dialog_view_markup(dialog));
    workspace.open_tab("resource", "Resource", WorkspaceTabKind::resource);
    EXPECT_NE(append(AreaWorkspaceSurface::properties).find("No project resource selected"), std::string::npos);
    workspace.open_tab("generic", "Generic <&>", WorkspaceTabKind::generic);
    EXPECT_NE(append(AreaWorkspaceSurface::properties).find("Generic &lt;&amp;&gt;"), std::string::npos);
}

TEST_F(ClientAppearanceView, WorkbenchQueriesReadLiveFieldsAndKeepUnchangedAndStaleRows)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/wizard_pm.utc");
    ASSERT_NE(actor, nullptr);
    smalls_rmlui_host().publish_active_object(actor->handle());
    activate_object_workbench(view, actor->handle(), workspace.active_tab_id());
    select_surface(ObjectWorkbenchSurface::spells);
    ASSERT_EQ(view.creature_view.creature_spells.status, CreatureSpellViewStatus::ready);
    ASSERT_FALSE(view.creature_view.creature_spells.rows.empty());
    const std::string name{view.creature_view.creature_spells.text_view(view.creature_view.creature_spells.rows.front().name)};
    std::string markup;
    append_creature_spell_markup(markup, view.creature_view, object_workbench_target(view, workspace));
    document->SetInnerRML("<div id='object_workbench' style='height:500px;width:600px;overflow:auto;'>" + markup
        + "<input id='creature_feat_search' value='no-such-feat-12345'/>"
          "<input id='appearance_search' value='closed appearance'/><input id='sound_catalog_search' value='closed sound'/></div>");
    context->Update();
    ASSERT_TRUE(sync_creature_spell_window(document, view.creature_view, object_workbench_target(view, workspace), true));
    auto* rows = document->GetElementById("creature_spell_rows");
    ASSERT_NE(rows, nullptr);
    auto* first = rows->GetChild(0);
    const auto refresh = [&] {
        refresh_object_workbench_queries(document, view, workspace, backend, nw::kernel::resman().generation());
    };
    refresh();
    EXPECT_EQ(rows->GetChild(0), first);
    EXPECT_TRUE(view.creature_view.creature_feat_query.empty());
    EXPECT_TRUE(view.appearance_view.appearance_query.empty());
    EXPECT_TRUE(view.appearance_view.sound_catalog_query.empty());
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("creature_spell_search"));
    ASSERT_NE(input, nullptr);
    input->SetValue(name);
    refresh();
    EXPECT_EQ(view.creature_view.creature_spell_query, name);
    EXPECT_FALSE(view.creature_view.creature_spell_matches.empty());
    EXPECT_DOUBLE_EQ(view.creature_view.creature_spell_list.scroll_top(), 0);
    EXPECT_EQ(document->GetElementById("creature_spell_count")->GetInnerRML(), std::to_string(view.creature_view.creature_spell_matches.size()));
    first = rows->GetChild(0);
    refresh();
    EXPECT_EQ(rows->GetChild(0), first);
    const auto matches = view.creature_view.creature_spell_matches;
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    input->SetValue("stale query β");
    refresh();
    EXPECT_EQ(view.creature_view.creature_spell_query, "stale query β");
    EXPECT_EQ(view.creature_view.creature_spell_matches, matches);
    EXPECT_EQ(rows->GetChild(0), first);
    workspace.open_tab("first", "First", WorkspaceTabKind::preview);
    view.object_workbench_surface = ObjectWorkbenchSurface::feats;
    refresh();
    EXPECT_EQ(view.creature_view.creature_feat_query, "no-such-feat-12345");
    EXPECT_TRUE(view.creature_view.creature_feats.rows.empty());
    EXPECT_DOUBLE_EQ(view.creature_view.creature_feat_list.scroll_top(), 0);
}

TEST_F(ClientAppearanceView, WorkbenchCompositionHydratesOnlyTheDisplayedCreatureSurface)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/wizard_pm.utc");
    ASSERT_NE(actor, nullptr);
    smalls_rmlui_host().publish_active_object(actor->handle());
    activate_object_workbench(view, actor->handle(), workspace.active_tab_id());
    select_surface(ObjectWorkbenchSurface::classes);
    document->SetInnerRML("<div id='creature_surface_details'></div><div id='creature_tab_classes'></div>"
                          "<div id='creature_surface_classes'></div><div id='creature_classes_dynamic'></div>"
                          "<div id='creature_workbench_dynamic_overlays'></div>"
                          "<div id='item_surface_details'>unrelated surface</div>");
    hydrate_object_workbench(document, view, workspace);
    context->Update();
    EXPECT_TRUE(document->GetElementById("creature_tab_classes")->IsClassSet("active"));
    EXPECT_TRUE(document->GetElementById("creature_surface_classes")->IsClassSet("active"));
    EXPECT_NE(document->GetElementById("creature_classes_dynamic")->GetInnerRML().find("creature_class_level_adjust"), std::string::npos);
    EXPECT_EQ(document->GetElementById("item_surface_details")->GetInnerRML(), "unrelated surface");
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    activate_object_workbench(view, sound->handle(), workspace.active_tab_id());
    view.object_workbench_surface = ObjectWorkbenchSurface::sounds;
    std::string markup;
    append_object_workbench_markup(markup, view, workspace, backend);
    EXPECT_NE(markup.find("data.sound.resources"), std::string::npos);
    view.appearance_view.sound_resource_selector_open = true;
    markup.clear();
    append_object_workbench_markup(markup, view, workspace, backend);
    EXPECT_NE(markup.find("sound_catalog_search"), std::string::npos);
}

TEST_F(ClientAppearanceView, CatalogQueriesWindowsAndModuleInvalidationKeepTheirContracts)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    AppearanceViewState appearance;
    const auto generation = backend.module_generation();
    rebuild_active_appearances(appearance, generation, actor->handle());
    ASSERT_EQ(appearance.creature_appearance_catalog.status, AppearanceCatalogStatus::ready);
    ASSERT_FALSE(appearance.creature_appearance_catalog.rows.empty());
    appearance.appearance_query = "Bodak";
    appearance.appearance_selector_open = true;
    rebuild_active_appearances(appearance, generation, actor->handle());
    ASSERT_FALSE(appearance.appearance_matches.empty());
    EXPECT_EQ(appearance.appearance_query, "Bodak");
    auto target = object_workbench_target(view, workspace);
    EXPECT_TRUE(active_appearances_match_tab(appearance, target));
    std::string markup;
    append_appearance_selector_markup(markup, appearance);
    document->SetInnerRML(markup);
    context->Update();
    EXPECT_TRUE(sync_appearance_window(document, appearance, target, true));
    context->Update();
    auto* rows = document->GetElementById("appearance_rows");
    ASSERT_NE(rows, nullptr);
    auto* first = rows->GetChild(0);
    EXPECT_FALSE(sync_appearance_window(document, appearance, target, false));
    EXPECT_EQ(rows->GetChild(0), first);
    EXPECT_EQ(appearance_editor_field_from_name("wings"), AppearanceEditorField::wings);
    EXPECT_EQ(appearance_editor_field_from_name("tail"), AppearanceEditorField::tail);
    EXPECT_FALSE(appearance_editor_field_from_name("unknown"));
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    target = object_workbench_target(view, workspace);
    EXPECT_FALSE(active_appearances_match_tab(appearance, target));
    EXPECT_TRUE(sync_appearance_window(document, appearance, target, true));
    EXPECT_NE(rows->GetInnerRML().find("Waiting for a live Creature or Placeable."), std::string::npos);
    // Inject the next valid generation fact without performing a desktop project reload.
    appearance.color_editor_object = actor->handle();
    appearance.color_editor_channel = 0;
    rebuild_active_appearances(appearance, generation + 1, actor->handle());
    EXPECT_EQ(appearance.appearance_catalog_generation, generation + 1);
    EXPECT_TRUE(appearance.appearance_query.empty());
    EXPECT_FALSE(appearance.appearance_selector_open);
    EXPECT_EQ(appearance.color_editor_channel, -1);
    clear_active_appearances(appearance);
    EXPECT_TRUE(appearance.appearance_matches.empty());
    EXPECT_EQ(appearance.appearance_list.total_rows(), 0);
}

TEST_F(ClientAppearanceView, ColorSelectorsCommitAndUndoAndRejectMissingChannelsOrTabs)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    AppearanceViewState appearance;
    rebuild_active_appearances(appearance, backend.module_generation(), actor->handle());
    auto target = object_workbench_target(view, workspace);
    auto& runtime = nw::kernel::runtime();
    const auto rows = creature_color_editor_rows(runtime, actor->handle());
    ASSERT_FALSE(rows.empty());
    const auto row = rows.front();
    ASSERT_TRUE(open_color_editor(appearance, actor->handle(), row.color));
    EXPECT_TRUE(active_color_editor_matches_tab(appearance, target));
    std::string markup;
    append_creature_colors_markup(markup, appearance, target);
    append_creature_color_selector_markup(markup, appearance, target);
    EXPECT_NE(markup.find("creature_color_palette"), std::string::npos);
    document->SetInnerRML(markup);
    context->Update();
    EXPECT_NE(document->GetElementById("creature_color_palette"), nullptr);
    const auto before = editable_creature_colors(runtime, actor->handle());
    const auto desired = (row.value + 1) % (kPltPaletteColumns * kPltPaletteRows);
    ASSERT_TRUE(commit_active_color_selection(appearance, target, backend, shell, command, desired));
    EXPECT_EQ(workspace.undo_count(), 1);
    const auto after = editable_creature_colors(runtime, actor->handle());
    ASSERT_LT(row.color, after.size());
    EXPECT_EQ(after[row.color], desired);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(editable_creature_colors(runtime, actor->handle()), before);
    EXPECT_FALSE(open_color_editor(appearance, actor->handle(), std::numeric_limits<uint32_t>::max()));
    EXPECT_FALSE(active_color_editor_matches_tab(appearance, target));
    ASSERT_TRUE(open_color_editor(appearance, actor->handle(), row.color));
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    target = object_workbench_target(view, workspace);
    EXPECT_FALSE(commit_active_color_selection(appearance, target, backend, shell, command, desired));
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientAppearanceView, CatalogKeysCommitRealChoicesOnceAndEscapeKeepsPriority)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(actor, nullptr);
    ASSERT_NE(sound, nullptr);
    nw::kernel::runtime().init_object_propsets(sound->handle());
    const auto generation = nw::kernel::resman().generation();
    for (const bool sound_choice : {false, true}) {
        SCOPED_TRACE(sound_choice);
        const auto object = sound_choice ? sound->handle() : actor->handle();
        activate(object);
        view.object_workbench_surface = sound_choice ? ObjectWorkbenchSurface::sounds : ObjectWorkbenchSurface::appearance;
        auto& appearance = view.appearance_view;
        std::string markup;
        if (sound_choice) {
            appearance.sound_resource_selector_open = true;
            rebuild_sound_catalog(appearance, generation, true);
            appearance.sound_catalog_query = "al_pl_whispersm";
            rebuild_sound_catalog(appearance, generation, true);
            ASSERT_EQ(appearance.sound_catalog_matches.size(), 1);
            append_sound_resource_selector_markup(markup, appearance);
        } else {
            rebuild_active_appearances(appearance, backend.module_generation(), object);
            appearance.appearance_selector_open = true;
            appearance.appearance_query = "Bodak";
            rebuild_active_appearances(appearance, backend.module_generation(), object);
            ASSERT_FALSE(appearance.appearance_matches.empty());
            append_appearance_selector_markup(markup, appearance);
        }
        const auto before_appearance = object_appearance(nw::kernel::runtime(), actor->handle());
        int32_t desired_appearance = -1;
        const auto before_sound = snapshot_sound_resources(nw::kernel::runtime(), sound->handle());
        ASSERT_TRUE(before_sound);
        document->SetInnerRML("<div id='object_workbench' class='object_workbench' style='position:absolute;width:600px;height:600px;'>" + markup + "</div>");
        context->Update();
        auto* search = document->GetElementById(sound_choice ? "sound_catalog_search" : "appearance_search");
        ASSERT_NE(search, nullptr);
        ASSERT_TRUE(search->Focus());
        SDL_KeyboardEvent key{};
        key.key = SDLK_DOWN;
        key.repeat = true;
        const auto handle = [&] {
            return handle_appearance_selector_key(key, context, document, appearance, object_workbench_target(view, workspace), generation, backend, shell, command);
        };
        EXPECT_EQ(handle(), AppearanceSelectorKeyEffect::handled);
        if (sound_choice) {
            EXPECT_EQ(appearance.sound_catalog_list.selected(), 0);
        } else {
            const auto selected = appearance.appearance_list.selected();
            ASSERT_GE(selected, 0);
            ASSERT_LT(static_cast<size_t>(selected), appearance.appearance_matches.size());
            desired_appearance = active_appearance_catalog(appearance).rows[appearance.appearance_matches[static_cast<size_t>(selected)]].id;
        }
        EXPECT_EQ(workspace.undo_count(), 0);
        key.mod = SDL_KMOD_CTRL;
        EXPECT_EQ(handle(), AppearanceSelectorKeyEffect::none);
        key.mod = SDL_KMOD_NONE;
        key.key = SDLK_RETURN;
        EXPECT_EQ(handle(), AppearanceSelectorKeyEffect::none);
        key.repeat = false;
        EXPECT_EQ(handle(), AppearanceSelectorKeyEffect::content_changed);
        EXPECT_EQ(workspace.undo_count(), 1);
        if (sound_choice) {
            const auto after = snapshot_sound_resources(nw::kernel::runtime(), sound->handle());
            ASSERT_TRUE(after);
            ASSERT_EQ(after->size(), before_sound->size() + 1);
            EXPECT_EQ(after->back().view(), "al_pl_whispersm");
            EXPECT_FALSE(appearance.sound_resource_selector_open);
        } else {
            EXPECT_EQ(object_appearance(nw::kernel::runtime(), actor->handle()), desired_appearance);
            EXPECT_FALSE(appearance.appearance_selector_open);
        }
        EXPECT_EQ(handle(), AppearanceSelectorKeyEffect::none);
        EXPECT_EQ(workspace.undo_count(), 1);
        ASSERT_TRUE(workspace.undo(command).ok());
        EXPECT_EQ(object_appearance(nw::kernel::runtime(), actor->handle()), before_appearance);
        EXPECT_EQ(snapshot_sound_resources(nw::kernel::runtime(), sound->handle()), before_sound);
    }
    auto& appearance = view.appearance_view;
    appearance.color_editor_channel = 0;
    appearance.appearance_selector_open = true;
    appearance.sound_resource_selector_open = true;
    const auto close = [&] { return close_appearance_selector_for_escape(appearance, object_workbench_target(view, workspace), backend.module_generation()); };
    EXPECT_TRUE(close());
    EXPECT_EQ(appearance.color_editor_channel, -1);
    EXPECT_TRUE(appearance.appearance_selector_open);
    EXPECT_TRUE(appearance.sound_resource_selector_open);
    EXPECT_TRUE(close());
    EXPECT_FALSE(appearance.appearance_selector_open);
    EXPECT_TRUE(appearance.sound_resource_selector_open);
    EXPECT_TRUE(close());
    EXPECT_FALSE(appearance.sound_resource_selector_open);
    EXPECT_FALSE(close());
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientAppearanceView, NativeCatalogControlsOwnSemanticSelectionThroughDomReplacement)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    auto& appearance = view.appearance_view;
    rebuild_active_appearances(appearance, backend.module_generation(), actor->handle());
    const auto apply = [&](AppearanceCatalogClick& click) {
        return apply_appearance_catalog_click(click, appearance, object_workbench_target(view, workspace), workspace, backend, shell, command);
    };
    std::string markup;
    append_appearance_catalog_field_markup(markup, appearance, AppearanceEditorField::appearance,
        object_appearance(nw::kernel::runtime(), actor->handle()));
    document->SetInnerRML(markup);
    Rml::ElementList fields;
    document->GetElementsByClassName(fields, "appearance_catalog_field");
    ASSERT_FALSE(fields.empty());
    auto click = capture_appearance_catalog_click(fields.front(), appearance, object_workbench_target(view, workspace),
        workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, AppearanceCatalogClickKind::open);
    document->SetInnerRML("<p>Replacement during shared selector close</p>");
    ASSERT_EQ(apply(*click), AppearanceCatalogClickEffect::opened);
    EXPECT_EQ(apply(*click), AppearanceCatalogClickEffect::none);
    appearance.appearance_query = "Bodak";
    rebuild_active_appearances(appearance, backend.module_generation(), actor->handle());
    ASSERT_FALSE(appearance.appearance_matches.empty());
    const auto before = object_appearance(nw::kernel::runtime(), actor->handle());
    const auto desired = active_appearance_catalog(appearance).rows[appearance.appearance_matches.front()].id;
    ASSERT_NE(before, std::optional{desired});
    markup.clear();
    append_appearance_selector_markup(markup, appearance);
    document->SetInnerRML(markup);
    context->Update();
    ASSERT_TRUE(sync_appearance_window(document, appearance, object_workbench_target(view, workspace), true));
    auto* rows = document->GetElementById("appearance_rows");
    ASSERT_NE(rows, nullptr);
    ASSERT_GT(rows->GetNumChildren(), 0);
    click = capture_appearance_catalog_click(rows->GetChild(0), appearance, object_workbench_target(view, workspace),
        workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, AppearanceCatalogClickKind::select);
    EXPECT_EQ(click->selected, desired);
    EXPECT_EQ(click->query, "Bodak");
    document->SetInnerRML("<p>Replacement during SDK release</p>");
    ASSERT_EQ(apply(*click), AppearanceCatalogClickEffect::refresh);
    EXPECT_EQ(object_appearance(nw::kernel::runtime(), actor->handle()), desired);
    EXPECT_FALSE(appearance.appearance_selector_open);
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(apply(*click), AppearanceCatalogClickEffect::none);
    EXPECT_EQ(workspace.undo_count(), 1);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(object_appearance(nw::kernel::runtime(), actor->handle()), before);
    appearance.appearance_selector_open = true;
    rebuild_active_appearances(appearance, backend.module_generation(), actor->handle());
    markup.clear();
    append_appearance_selector_markup(markup, appearance);
    document->SetInnerRML(markup);
    auto* back = document->GetElementById("appearance_selector_back");
    ASSERT_NE(back, nullptr);
    EXPECT_FALSE(capture_appearance_catalog_click(back, appearance, object_workbench_target(view, workspace),
        workspace, backend.module_generation(), nw::kernel::resman().generation()));
    click = capture_appearance_back_click(back, appearance, object_workbench_target(view, workspace),
        workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(apply(*click), AppearanceCatalogClickEffect::refresh);
    EXPECT_FALSE(appearance.appearance_selector_open);
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientAppearanceView, NativeCatalogCyclesWrapAndRejectChangedNonGenericDoorStyles)
{
    load_fixture();
    auto* placeable = nw::kernel::objects().make<nw::Placeable>();
    auto* door = nw::kernel::objects().make<nw::Door>();
    ASSERT_NE(placeable, nullptr);
    ASSERT_NE(door, nullptr);
    auto& runtime = nw::kernel::runtime();
    for (const auto object : {placeable->handle(), door->handle()}) {
        SCOPED_TRACE(object.to_ull());
        runtime.init_object_propsets(object);
        activate(object);
        view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
        auto& appearance = view.appearance_view;
        rebuild_active_appearances(appearance, backend.module_generation(), object);
        const auto& catalog = active_appearance_catalog(appearance);
        ASSERT_EQ(catalog.status, AppearanceCatalogStatus::ready);
        ASSERT_GE(catalog.rows.size(), 2);
        // Use real catalog IDs to establish the first-row boundary.
        ASSERT_TRUE(commit_active_appearance_selection(appearance, backend, shell, command, catalog.rows.front().id));
        rebuild_active_appearances(appearance, backend.module_generation(), object);
        std::string markup;
        if (object.type == nw::ObjectType::door) {
            append_door_appearance_markup(markup, appearance);
        } else {
            append_placeable_appearance_markup(markup, appearance);
        }
        document->SetInnerRML(markup);
        const auto prefix = object.type == nw::ObjectType::door ? "door" : "placeable";
        const auto capture = [&](const char* direction) {
            return capture_appearance_catalog_click(document->GetElementById(std::string{prefix} + "_appearance_" + direction),
                appearance, object_workbench_target(view, workspace), workspace, backend.module_generation(), nw::kernel::resman().generation());
        };
        const auto apply = [&](AppearanceCatalogClick& click) {
            return apply_appearance_catalog_click(click, appearance, object_workbench_target(view, workspace), workspace, backend, shell, command);
        };
        auto click = capture("previous");
        ASSERT_TRUE(click);
        EXPECT_EQ(click->selected, catalog.rows.back().id);
        const auto count = workspace.undo_count();
        ASSERT_EQ(apply(*click), AppearanceCatalogClickEffect::refresh);
        EXPECT_EQ(workspace.undo_count(), count + 1);
        click = capture("next");
        ASSERT_TRUE(click);
        EXPECT_EQ(click->selected, catalog.rows.front().id);
        ASSERT_EQ(apply(*click), AppearanceCatalogClickEffect::refresh);
        if (object.type != nw::ObjectType::door) { continue; }
        auto value = nw::smalls::Value::make_object(object);
        value.type_id = runtime.object_subtype_for_tag(object.type);
        const auto types = runtime.execute_script("nwn1.doors", "count_doortypes", {});
        ASSERT_TRUE(types.ok());
        std::vector<int32_t> styles;
        for (int32_t row = 1; row < types.value.data.ival && styles.size() < 2; ++row) {
            const auto exists = runtime.execute_script("nwn1.doors", "appearance_exists",
                {nw::smalls::Value::make_int(row), nw::smalls::Value::make_int(0)});
            if (exists.ok() && exists.value.data.bval) { styles.push_back(row); }
        }
        ASSERT_EQ(styles.size(), 2);
        for (const auto style : styles) {
            const auto write = runtime.execute_script("nwn1.doors", "set_appearance",
                {value, nw::smalls::Value::make_int(style), nw::smalls::Value::make_int(0)});
            ASSERT_TRUE(write.ok());
            ASSERT_TRUE(write.value.data.bval);
            if (style == styles.front()) {
                click = capture("next");
                ASSERT_TRUE(click);
                EXPECT_EQ(click->selected, catalog.rows.front().id);
            }
        }
        EXPECT_EQ(object_mutation_state().epoch, click->mutation_epoch);
        const auto undo_count = workspace.undo_count();
        EXPECT_EQ(apply(*click), AppearanceCatalogClickEffect::none);
        EXPECT_EQ(workspace.undo_count(), undo_count);
        click = capture("previous");
        ASSERT_TRUE(click);
        EXPECT_EQ(click->selected, catalog.rows.back().id);
        ASSERT_EQ(apply(*click), AppearanceCatalogClickEffect::refresh);
        EXPECT_EQ(door_appearance(runtime, object), (ObjectAppearanceSelectors{0, catalog.rows.back().id}));
    }
}

TEST_F(ClientAppearanceView, NativeCatalogSelectionRejectsChangedFactsAndMalformedPresses)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    auto& appearance = view.appearance_view;
    rebuild_active_appearances(appearance, backend.module_generation(), actor->handle());
    appearance.appearance_selector_open = true;
    const auto desired = active_appearance_catalog(appearance).rows.front().id;
    document->SetInnerRML("<button id='target' class='appearance_row' data-key='" + std::to_string(desired) + "'>Select</button>");
    const auto captured = capture_appearance_catalog_click(document->GetElementById("target"), appearance,
        object_workbench_target(view, workspace), workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(captured);
    ASSERT_EQ(captured->kind, AppearanceCatalogClickKind::select);
    const auto apply = [&](AppearanceCatalogClick& click) {
        return apply_appearance_catalog_click(click, appearance, object_workbench_target(view, workspace), workspace, backend, shell, command);
    };
    for (const int partition : {0, 1, 2, 3, 4, 5, 6}) {
        SCOPED_TRACE(partition);
        auto click = *captured;
        if (partition == 0) { ++click.module_generation; }
        if (partition == 1) { ++click.resource_generation; }
        if (partition == 2) { ++click.mutation_epoch; }
        if (partition == 3) { click.source_values->front() += 1; }
        if (partition == 4) { appearance.appearance_query = "changed"; }
        if (partition == 5) { appearance.appearance_editor_field = AppearanceEditorField::wings; }
        if (partition == 6) { appearance.appearance_selector_open = false; }
        EXPECT_EQ(apply(click), AppearanceCatalogClickEffect::none);
        appearance.appearance_query.clear();
        appearance.appearance_editor_field = AppearanceEditorField::appearance;
        appearance.appearance_selector_open = true;
    }
    for (const auto* key : {"", "-1", "0tail", "2147483648"}) {
        document->SetInnerRML("<button id='target' class='appearance_row' style='position:absolute;left:20px;top:20px;width:80px;height:40px;' data-key='"
            + std::string{key} + "'>Select</button>");
        context->Update();
        auto* target = document->GetElementById("target");
        context->ProcessMouseMove(40, 40, 0);
        context->ProcessMouseButtonDown(0, 0);
        EXPECT_TRUE(target->IsPseudoClassSet("active"));
        auto click = capture_appearance_catalog_click(target, appearance, object_workbench_target(view, workspace),
            workspace, backend.module_generation(), nw::kernel::resman().generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, AppearanceCatalogClickKind::none);
        SDL_Event event{};
        event.type = SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.button = SDL_BUTTON_LEFT;
        ClientInputDispatchState dispatch;
        EXPECT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset, click->release_phase, context, nullptr, event).performed);
        EXPECT_FALSE(target->IsPseudoClassSet("active"));
        EXPECT_EQ(apply(*click), AppearanceCatalogClickEffect::none);
    }
    auto* replacement = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(replacement, nullptr);
    activate(replacement->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    rebuild_active_appearances(appearance, backend.module_generation(), replacement->handle());
    auto click = *captured;
    EXPECT_EQ(apply(click), AppearanceCatalogClickEffect::none);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    rebuild_active_appearances(appearance, backend.module_generation(), actor->handle());
    appearance.appearance_selector_open = true;
    click = *captured;
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    EXPECT_EQ(apply(click), AppearanceCatalogClickEffect::none);
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_TRUE(shell.output_lines.empty());
}

TEST_F(ClientAppearanceView, NativeColorChannelPrecedesSdkReleaseAndOwnedPaletteSelectionCommitsOnce)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    auto& appearance = view.appearance_view;
    rebuild_active_appearances(appearance, backend.module_generation(), actor->handle());
    const auto rows = creature_color_editor_rows(nw::kernel::runtime(), actor->handle());
    ASSERT_EQ(rows.size(), 4);
    ASSERT_TRUE(open_color_editor(appearance, actor->handle(), rows[0].color));
    std::string markup;
    append_creature_color_selector_markup(markup, appearance, object_workbench_target(view, workspace));
    document->SetInnerRML(markup);
    context->Update();
    Rml::ElementList channels;
    document->GetElementsByClassName(channels, "creature_color_channel");
    ASSERT_EQ(channels.size(), rows.size());
    auto* channel = channels[1];
    const Rml::Vector2f channel_point{channel->GetAbsoluteLeft() + channel->GetClientWidth() / 2,
        channel->GetAbsoluteTop() + channel->GetClientHeight() / 2};
    context->ProcessMouseMove(static_cast<int>(channel_point.x), static_cast<int>(channel_point.y), 0);
    context->ProcessMouseButtonDown(0, 0);
    auto click = capture_color_editor_click(channel, channel_point, appearance, object_workbench_target(view, workspace),
        workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, ColorEditorClickKind::channel);
    ASSERT_EQ(click->release_phase, ClientRmlForwardPhase::after_native);
    EXPECT_EQ(appearance.color_editor_channel, rows[0].color);
    const auto apply = [&](ColorEditorClick& input) {
        return apply_color_editor_click(input, appearance, object_workbench_target(view, workspace), workspace, backend, shell, command);
    };
    ASSERT_TRUE(apply(*click));
    EXPECT_EQ(appearance.color_editor_channel, rows[1].color);
    class ReleaseRecorder final : public Rml::EventListener {
    public:
        ReleaseRecorder(AppearanceViewState& input_state, Rml::ElementDocument& input_doc)
            : state{input_state}
            , doc{input_doc}
        {
        }
        void ProcessEvent(Rml::Event&) override
        {
            ++releases;
            channel = state.color_editor_channel;
            doc.SetInnerRML("<p>Replacement during SDK release</p>");
        }
        AppearanceViewState& state;
        Rml::ElementDocument& doc;
        int releases = 0;
        int channel = -1;
    } recorder{appearance, *document};
    context->AddEventListener("mouseup", &recorder);
    const auto remove = create_scope_exit([&] { context->RemoveEventListener("mouseup", &recorder); });
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    ClientInputDispatchState dispatch;
    EXPECT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset, click->release_phase, context, nullptr, event).performed);
    EXPECT_EQ(recorder.releases, 1);
    EXPECT_EQ(recorder.channel, rows[1].color);
    EXPECT_EQ(dispatch.forwarding_phase, ClientRmlForwardPhase::after_native);
    EXPECT_FALSE(forward_client_input(dispatch, ClientRmlRecipient::toolset, click->release_phase, context, nullptr, event).performed);
    EXPECT_FALSE(apply(*click));
    markup.clear();
    append_creature_color_selector_markup(markup, appearance, object_workbench_target(view, workspace));
    document->SetInnerRML(markup);
    context->Update();
    auto* palette = document->GetElementById("creature_color_palette");
    ASSERT_NE(palette, nullptr);
    ASSERT_GT(palette->GetClientWidth(), 0);
    ASSERT_GT(palette->GetClientHeight(), 0);
    const int desired = (rows[1].value + 17) % (kPltPaletteColumns * kPltPaletteRows);
    const Rml::Vector2f point{palette->GetAbsoluteLeft() + palette->GetClientLeft()
            + palette->GetClientWidth() * ((static_cast<float>(desired % kPltPaletteColumns) + 0.5f) / kPltPaletteColumns),
        palette->GetAbsoluteTop() + palette->GetClientTop()
            + palette->GetClientHeight() * ((static_cast<float>(desired / kPltPaletteColumns) + 0.5f) / kPltPaletteRows)};
    click = capture_color_editor_click(palette, point, appearance, object_workbench_target(view, workspace),
        workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, ColorEditorClickKind::select);
    EXPECT_EQ(click->selected, desired);
    EXPECT_EQ(click->channel, rows[1].color);
    EXPECT_EQ(click->source_value, rows[1].value);
    EXPECT_EQ(click->palette, rows[1].palette);
    EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
    const auto before = editable_creature_colors(nw::kernel::runtime(), actor->handle());
    document->SetInnerRML("<p>Palette DOM replaced before native application</p>");
    ASSERT_TRUE(apply(*click));
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(editable_creature_colors(nw::kernel::runtime(), actor->handle())[rows[1].color], desired);
    EXPECT_FALSE(apply(*click));
    EXPECT_EQ(workspace.undo_count(), 1);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(editable_creature_colors(nw::kernel::runtime(), actor->handle()), before);
}

TEST_F(ClientAppearanceView, NativeColorFieldClosesSharedSelectorBeforeOpeningAfterDomReplacement)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    auto& appearance = view.appearance_view;
    rebuild_active_appearances(appearance, backend.module_generation(), actor->handle());
    const auto rows = creature_color_editor_rows(nw::kernel::runtime(), actor->handle());
    ASSERT_GE(rows.size(), 2);
    ASSERT_TRUE(open_color_editor(appearance, actor->handle(), rows[1].color));
    appearance.appearance_selector_open = true;
    document->SetInnerRML("<div class='smalls_selector active'><button class='smalls_selector_close'>Close</button></div>"
                          "<button id='target' class='creature_color_field' data-color='"
        + std::to_string(rows[0].color) + "'>Color</button>");
    auto click = capture_object_workbench_click(document->GetElementById("target"), {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(std::get<ColorEditorClick>(click->payload).kind, ColorEditorClickKind::field);
    EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
    class CloseRecorder final : public Rml::EventListener {
    public:
        CloseRecorder(AppearanceViewState& input_state, Rml::ElementDocument& input_doc)
            : state{input_state}
            , doc{input_doc}
        {
        }
        void ProcessEvent(Rml::Event&) override
        {
            ++closes;
            old_channel = state.color_editor_channel;
            old_selector = state.appearance_selector_open;
            doc.SetInnerRML("<p>Replacement during shared selector close</p>");
        }
        AppearanceViewState& state;
        Rml::ElementDocument& doc;
        int closes = 0;
        int old_channel = -1;
        bool old_selector = false;
    } recorder{appearance, *document};
    context->AddEventListener("click", &recorder);
    const auto remove = create_scope_exit([&] { context->RemoveEventListener("click", &recorder); });
    prepare_object_workbench_click(*click, document);
    EXPECT_EQ(recorder.closes, 1);
    EXPECT_EQ(recorder.old_channel, rows[1].color);
    EXPECT_TRUE(recorder.old_selector);
    ASSERT_TRUE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    EXPECT_EQ(appearance.color_editor_channel, rows[0].color);
    EXPECT_FALSE(appearance.appearance_selector_open);
    EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientAppearanceView, NativeColorSelectionRejectsIndependentSemanticAndOwnerChanges)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    auto& appearance = view.appearance_view;
    rebuild_active_appearances(appearance, backend.module_generation(), actor->handle());
    const auto rows = creature_color_editor_rows(nw::kernel::runtime(), actor->handle());
    ASSERT_GE(rows.size(), 2);
    ASSERT_TRUE(open_color_editor(appearance, actor->handle(), rows[0].color));
    std::string markup;
    append_creature_color_selector_markup(markup, appearance, object_workbench_target(view, workspace));
    document->SetInnerRML(markup);
    context->Update();
    auto* palette = document->GetElementById("creature_color_palette");
    ASSERT_NE(palette, nullptr);
    const Rml::Vector2f point{palette->GetAbsoluteLeft() + palette->GetClientLeft() + 1,
        palette->GetAbsoluteTop() + palette->GetClientTop() + 1};
    const auto captured = capture_color_editor_click(palette, point, appearance, object_workbench_target(view, workspace),
        workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(captured);
    ASSERT_EQ(captured->kind, ColorEditorClickKind::select);
    const auto apply = [&](ColorEditorClick& input) {
        return apply_color_editor_click(input, appearance, object_workbench_target(view, workspace), workspace, backend, shell, command);
    };
    const auto before = editable_creature_colors(nw::kernel::runtime(), actor->handle());
    const auto output_count = shell.output_lines.size();
    auto click = *captured;
    ASSERT_TRUE(open_color_editor(appearance, actor->handle(), rows[1].color));
    EXPECT_FALSE(apply(click));
    ASSERT_TRUE(open_color_editor(appearance, actor->handle(), rows[0].color));
    for (const int partition : {0, 1, 2, 3, 4, 5}) {
        SCOPED_TRACE(partition);
        click = *captured;
        if (partition == 0) { ++click.module_generation; }
        if (partition == 1) { ++click.resource_generation; }
        if (partition == 2) { ++click.mutation_epoch; }
        if (partition == 3) { ++click.source_value; }
        if (partition == 4) { ++click.palette; }
        if (partition == 5) { click.selected = kPltPaletteColumns * kPltPaletteRows; }
        EXPECT_FALSE(apply(click));
    }
    EXPECT_EQ(editable_creature_colors(nw::kernel::runtime(), actor->handle()), before);
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_EQ(shell.output_lines.size(), output_count);
    // A real script write bypasses the toolset epoch; the fresh provider-value
    // comparison must reject the old palette request independently of that stamp.
    auto object = nw::smalls::Value::make_object(actor->handle());
    object.type_id = nw::kernel::runtime().object_subtype_for_tag(actor->handle().type);
    const auto changed = (rows[0].value + 1) % (kPltPaletteColumns * kPltPaletteRows);
    const auto write = nw::kernel::runtime().execute_script("nwn1.creature", "set_color",
        {object, nw::smalls::Value::make_int(static_cast<int32_t>(rows[0].color)), nw::smalls::Value::make_int(changed)});
    ASSERT_TRUE(write.ok());
    ASSERT_TRUE(write.value.data.bval);
    EXPECT_EQ(object_mutation_state().epoch, captured->mutation_epoch);
    click = *captured;
    EXPECT_FALSE(apply(click));
    EXPECT_EQ(editable_creature_colors(nw::kernel::runtime(), actor->handle())[rows[0].color], changed);
    EXPECT_EQ(workspace.undo_count(), 0);
    const int desired = (changed + 1) % (kPltPaletteColumns * kPltPaletteRows);
    const Rml::Vector2f fresh_point{palette->GetAbsoluteLeft() + palette->GetClientLeft()
            + palette->GetClientWidth() * ((static_cast<float>(desired % kPltPaletteColumns) + 0.5f) / kPltPaletteColumns),
        palette->GetAbsoluteTop() + palette->GetClientTop()
            + palette->GetClientHeight() * ((static_cast<float>(desired / kPltPaletteColumns) + 0.5f) / kPltPaletteRows)};
    const auto fresh_capture = capture_color_editor_click(palette, fresh_point, appearance, object_workbench_target(view, workspace),
        workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(fresh_capture);
    ASSERT_EQ(fresh_capture->kind, ColorEditorClickKind::select);
    auto* replacement = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(replacement, nullptr);
    ASSERT_NE(replacement->handle(), actor->handle());
    activate(replacement->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    rebuild_active_appearances(appearance, backend.module_generation(), replacement->handle());
    ASSERT_TRUE(open_color_editor(appearance, replacement->handle(), rows[0].color));
    const auto replacement_before = editable_creature_colors(nw::kernel::runtime(), replacement->handle());
    click = *fresh_capture;
    click.mutation_epoch = object_mutation_state().epoch;
    EXPECT_FALSE(apply(click));
    EXPECT_EQ(editable_creature_colors(nw::kernel::runtime(), replacement->handle()), replacement_before);
    EXPECT_EQ(editable_creature_colors(nw::kernel::runtime(), actor->handle())[rows[0].color], changed);
    EXPECT_EQ(workspace.undo_count(), 0);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    rebuild_active_appearances(appearance, backend.module_generation(), actor->handle());
    ASSERT_TRUE(open_color_editor(appearance, actor->handle(), rows[0].color));
    click = *fresh_capture;
    click.mutation_epoch = object_mutation_state().epoch;
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    command.active_tab_id = workspace.active_tab_id();
    EXPECT_FALSE(apply(click));
    EXPECT_EQ(shell.output_lines.size(), output_count);
}

TEST_F(ClientAppearanceView, RejectedColorControlsKeepSdkReleaseAndCannotIssueCommands)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    auto& appearance = view.appearance_view;
    rebuild_active_appearances(appearance, backend.module_generation(), actor->handle());
    for (const auto* key : {"", "-1", "0tail", "2147483648"}) {
        SCOPED_TRACE(key);
        document->SetInnerRML("<button id='target' class='creature_color_field' style='position:absolute;left:20px;top:20px;width:80px;height:40px;' data-color='"
            + std::string{key} + "'>Color</button>");
        context->Update();
        auto* target = document->GetElementById("target");
        ASSERT_NE(target, nullptr);
        context->ProcessMouseMove(40, 40, 0);
        context->ProcessMouseButtonDown(0, 0);
        EXPECT_TRUE(target->IsPseudoClassSet("active"));
        auto click = capture_color_editor_click(target, {40, 40}, appearance, object_workbench_target(view, workspace),
            workspace, backend.module_generation(), nw::kernel::resman().generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, ColorEditorClickKind::none);
        EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
        SDL_Event event{};
        event.type = SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.button = SDL_BUTTON_LEFT;
        ClientInputDispatchState dispatch;
        EXPECT_TRUE(forward_client_input(dispatch, ClientRmlRecipient::toolset, click->release_phase, context, nullptr, event).performed);
        EXPECT_FALSE(target->IsPseudoClassSet("active"));
        EXPECT_FALSE(apply_color_editor_click(*click, appearance, object_workbench_target(view, workspace), workspace, backend, shell, command));
    }
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_TRUE(shell.output_lines.empty());
    document->SetInnerRML("<button id='unmatched'>Other</button>");
    EXPECT_FALSE(capture_color_editor_click(document->GetElementById("unmatched"), {}, appearance, object_workbench_target(view, workspace),
        workspace, backend.module_generation(), nw::kernel::resman().generation()));
}

TEST_F(ClientAppearanceView, NativeSoundSelectorOwnsSelectionThroughDomReplacementAndUndo)
{
    load_fixture();
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    auto& runtime = nw::kernel::runtime();
    runtime.init_object_propsets(sound->handle());
    activate(sound->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::sounds;
    auto& appearance = view.appearance_view;
    appearance.appearance_selector_open = true;
    appearance.sound_catalog_query = "previous query";
    const auto generation = nw::kernel::resman().generation();
    const auto capture = [&](Rml::Element* hit) {
        return capture_sound_resource_click(hit, appearance, object_workbench_target(view, workspace),
            workspace, backend.module_generation(), generation);
    };
    const auto apply = [&](SoundResourceClick& click) {
        return apply_sound_resource_click(click, appearance, object_workbench_target(view, workspace),
            workspace, backend, shell, command);
    };
    document->SetInnerRML("<button id='sound_resource_add'><span id='target'>Add</span></button>");
    auto click = capture(document->GetElementById("target"));
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, SoundResourceClickKind::open);
    EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
    ASSERT_EQ(apply(*click), SoundResourceClickEffect::opened);
    EXPECT_FALSE(appearance.appearance_selector_open);
    EXPECT_TRUE(appearance.sound_resource_selector_open);
    EXPECT_TRUE(appearance.sound_catalog_query.empty());
    EXPECT_EQ(appearance.sound_catalog_list.scroll_top(), 0);
    EXPECT_EQ(apply(*click), SoundResourceClickEffect::none);

    appearance.sound_catalog_query = "al_pl_whispersm";
    rebuild_sound_catalog(appearance, generation, true);
    ASSERT_EQ(appearance.sound_catalog.status, SoundCatalogStatus::ready);
    ASSERT_EQ(appearance.sound_catalog_matches.size(), 1);
    std::string markup;
    append_sound_resource_selector_markup(markup, appearance);
    document->SetInnerRML(markup);
    context->Update();
    ASSERT_TRUE(sync_sound_catalog_window(document, appearance, object_workbench_target(view, workspace), generation, true));
    Rml::ElementList rows;
    document->GetElementsByClassName(rows, "sound_catalog_row");
    ASSERT_EQ(rows.size(), 1);
    click = capture(rows.front());
    ASSERT_TRUE(click);
    EXPECT_EQ(click->resource.view(), "al_pl_whispersm");
    EXPECT_EQ(click->query, appearance.sound_catalog_query);
    const auto before = snapshot_sound_resources(runtime, sound->handle());
    ASSERT_TRUE(before);
    document->SetInnerRML("<div>Replacement after release</div>");
    ASSERT_EQ(apply(*click), SoundResourceClickEffect::closed);
    EXPECT_FALSE(appearance.sound_resource_selector_open);
    EXPECT_TRUE(appearance.sound_catalog_query.empty());
    const auto after = snapshot_sound_resources(runtime, sound->handle());
    ASSERT_TRUE(after);
    ASSERT_EQ(after->size(), before->size() + 1);
    EXPECT_EQ(after->back().view(), "al_pl_whispersm");
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(apply(*click), SoundResourceClickEffect::none);
    EXPECT_EQ(workspace.undo_count(), 1);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(snapshot_sound_resources(runtime, sound->handle()), before);

    appearance.sound_resource_selector_open = true;
    appearance.sound_catalog_query = "al_pl_whispersm";
    document->SetInnerRML("<button id='sound_resource_selector_back'><span id='target'>Back</span></button>");
    click = capture(document->GetElementById("target"));
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, SoundResourceClickKind::close);
    ASSERT_EQ(apply(*click), SoundResourceClickEffect::closed);
    EXPECT_FALSE(appearance.sound_resource_selector_open);
    EXPECT_TRUE(appearance.sound_catalog_query.empty());
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientAppearanceView, NativeSoundSelectionRejectsChangedMeaningAndOwners)
{
    load_fixture();
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    auto& runtime = nw::kernel::runtime();
    runtime.init_object_propsets(sound->handle());
    activate(sound->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::sounds;
    auto& appearance = view.appearance_view;
    const auto generation = nw::kernel::resman().generation();
    appearance.sound_resource_selector_open = true;
    rebuild_sound_catalog(appearance, generation, true);
    ASSERT_EQ(appearance.sound_catalog.status, SoundCatalogStatus::ready);
    ASSERT_GT(appearance.sound_catalog.rows.size(), 1);
    ASSERT_NE(appearance.sound_catalog.rows[0].resource, appearance.sound_catalog.rows[1].resource);
    document->SetInnerRML("<div id='target' class='sound_catalog_row' data-key='0'>Sound</div>");
    const auto captured = capture_sound_resource_click(document->GetElementById("target"), appearance,
        object_workbench_target(view, workspace), workspace, backend.module_generation(), generation);
    ASSERT_TRUE(captured);
    ASSERT_EQ(captured->kind, SoundResourceClickKind::select);
    const auto apply = [&](SoundResourceClick& click) {
        return apply_sound_resource_click(click, appearance, object_workbench_target(view, workspace),
            workspace, backend, shell, command);
    };
    const auto before = snapshot_sound_resources(runtime, sound->handle());
    ASSERT_TRUE(before);
    const auto output_count = shell.output_lines.size();
    auto click = *captured;
    std::swap(appearance.sound_catalog.rows[0].resource, appearance.sound_catalog.rows[1].resource);
    EXPECT_EQ(apply(click), SoundResourceClickEffect::none);
    std::swap(appearance.sound_catalog.rows[0].resource, appearance.sound_catalog.rows[1].resource);
    click = *captured;
    appearance.sound_catalog_query = "changed during release";
    EXPECT_EQ(apply(click), SoundResourceClickEffect::none);
    appearance.sound_catalog_query.clear();
    click = *captured;
    ++appearance.sound_catalog_generation;
    EXPECT_EQ(apply(click), SoundResourceClickEffect::none);
    appearance.sound_catalog_generation = generation;
    click = *captured;
    ++click.resource_generation;
    EXPECT_EQ(apply(click), SoundResourceClickEffect::none);
    click = *captured;
    ++click.module_generation;
    EXPECT_EQ(apply(click), SoundResourceClickEffect::none);
    click = *captured;
    appearance.sound_catalog_matches.erase(appearance.sound_catalog_matches.begin());
    EXPECT_EQ(apply(click), SoundResourceClickEffect::none);
    rebuild_sound_catalog(appearance, generation, true);
    EXPECT_EQ(snapshot_sound_resources(runtime, sound->handle()), before);
    EXPECT_EQ(workspace.undo_count(), 0);
    EXPECT_EQ(shell.output_lines.size(), output_count);

    // A real intervening edit changes the existing mutation epoch. The old
    // request cannot append another resource or create another undo/log entry.
    ASSERT_TRUE(commit_sound_catalog_selection(appearance, object_workbench_target(view, workspace), backend, shell, command, 1));
    click = *captured;
    const auto edited = snapshot_sound_resources(runtime, sound->handle());
    const auto edited_output_count = shell.output_lines.size();
    EXPECT_EQ(apply(click), SoundResourceClickEffect::none);
    EXPECT_EQ(snapshot_sound_resources(runtime, sound->handle()), edited);
    EXPECT_EQ(workspace.undo_count(), 1);
    EXPECT_EQ(shell.output_lines.size(), edited_output_count);

    auto* replacement = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(replacement, nullptr);
    runtime.init_object_propsets(replacement->handle());
    activate(replacement->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::sounds;
    appearance.sound_resource_selector_open = true;
    click = *captured;
    click.mutation_epoch = object_mutation_state().epoch;
    EXPECT_EQ(apply(click), SoundResourceClickEffect::none);
    EXPECT_EQ(snapshot_sound_resources(runtime, sound->handle()), edited);
    EXPECT_EQ(workspace.undo_count(), 1);
    activate(sound->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::sounds;
    appearance.sound_resource_selector_open = true;
    rebuild_sound_catalog(appearance, generation, true);
    click = *captured;
    click.mutation_epoch = object_mutation_state().epoch;
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    command.active_tab_id = workspace.active_tab_id();
    EXPECT_EQ(apply(click), SoundResourceClickEffect::none);
    EXPECT_EQ(workspace.undo_count(), 0);
    ASSERT_NE(workspace.find_tab("first"), nullptr);
    EXPECT_EQ(workspace.find_tab("first")->undo_stack.size(), 1);
    EXPECT_EQ(shell.output_lines.size(), edited_output_count);
}

TEST_F(ClientAppearanceView, NativeSoundCaptureRejectsMalformedAndUnavailableControls)
{
    load_fixture();
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    nw::kernel::runtime().init_object_propsets(sound->handle());
    activate(sound->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::sounds;
    auto& appearance = view.appearance_view;
    const auto generation = nw::kernel::resman().generation();
    appearance.sound_resource_selector_open = true;
    rebuild_sound_catalog(appearance, generation, true);
    for (const auto* key : {"-1", "2147483648", "0suffix", "", "2147483647"}) {
        SCOPED_TRACE(key);
        document->SetInnerRML("<button id='target' class='sound_catalog_row' data-key='" + std::string{key} + "'>Sound</button>");
        auto click = capture_sound_resource_click(document->GetElementById("target"), appearance,
            object_workbench_target(view, workspace), workspace, backend.module_generation(), generation);
        ASSERT_TRUE(click);
        EXPECT_EQ(click->kind, SoundResourceClickKind::none);
        EXPECT_EQ(click->release_phase, ClientRmlForwardPhase::before_native);
        EXPECT_EQ(apply_sound_resource_click(*click, appearance, object_workbench_target(view, workspace),
                      workspace, backend, shell, command),
            SoundResourceClickEffect::none);
    }
    document->SetInnerRML("<button id='target'>Unrelated</button>");
    EXPECT_FALSE(capture_sound_resource_click(document->GetElementById("target"), appearance,
        object_workbench_target(view, workspace), workspace, backend.module_generation(), generation));
    appearance.sound_resource_selector_open = false;
    document->SetInnerRML("<button id='sound_resource_selector_back'>Back</button>");
    auto click = capture_sound_resource_click(document->GetElementById("sound_resource_selector_back"), appearance,
        object_workbench_target(view, workspace), workspace, backend.module_generation(), generation);
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, SoundResourceClickKind::none);
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientAppearanceView, SoundWindowSelectionAndUndoRejectStaleTabsAndIndices)
{
    load_fixture();
    auto* sound = nw::kernel::objects().make<nw::Sound>();
    ASSERT_NE(sound, nullptr);
    auto& runtime = nw::kernel::runtime();
    runtime.init_object_propsets(sound->handle());
    activate(sound->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::sounds;
    AppearanceViewState appearance;
    const auto generation = nw::kernel::resman().generation();
    rebuild_sound_catalog(appearance, generation, true);
    ASSERT_EQ(appearance.sound_catalog.status, SoundCatalogStatus::ready);
    appearance.sound_catalog_query = "al_pl_whispersm";
    appearance.sound_resource_selector_open = true;
    rebuild_sound_catalog(appearance, generation, true);
    ASSERT_EQ(appearance.sound_catalog_matches.size(), 1);
    auto target = object_workbench_target(view, workspace);
    std::string markup;
    append_sound_resource_selector_markup(markup, appearance);
    document->SetInnerRML(markup);
    context->Update();
    EXPECT_TRUE(sync_sound_catalog_window(document, appearance, target, generation, true));
    context->Update();
    EXPECT_FALSE(sync_sound_catalog_window(document, appearance, target, generation, false));
    EXPECT_FALSE(commit_sound_catalog_selection(appearance, target, backend, shell, command, std::numeric_limits<uint32_t>::max()));
    const auto before = snapshot_sound_resources(runtime, sound->handle());
    ASSERT_TRUE(before);
    ASSERT_TRUE(commit_sound_catalog_selection(appearance, target, backend, shell, command, appearance.sound_catalog_matches.front()));
    const auto after = snapshot_sound_resources(runtime, sound->handle());
    ASSERT_TRUE(after);
    EXPECT_EQ(after->size(), before->size() + 1);
    EXPECT_EQ(after->back().view(), "al_pl_whispersm");
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(snapshot_sound_resources(runtime, sound->handle()), before);
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    target = object_workbench_target(view, workspace);
    EXPECT_FALSE(commit_sound_catalog_selection(appearance, target, backend, shell, command, appearance.sound_catalog_matches.front()));
    EXPECT_FALSE(sync_sound_catalog_window(document, appearance, target, generation, true));
    clear_active_sound_catalog(appearance);
    EXPECT_FALSE(appearance.sound_resource_selector_open);
    EXPECT_TRUE(appearance.sound_catalog_matches.empty());
}

TEST_F(ClientAppearanceView, BodyPreviewProviderRestoresEquipmentAndColors)
{
    load_fixture();
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    ASSERT_TRUE(update_appearance_preview_rows(actor->handle(), true));
    auto& components = nw::kernel::objects().components();
    const auto* visual = components.find_visual(actor->handle());
    ASSERT_NE(visual, nullptr);
    const auto models = visual->models;
    const auto colors = visual->base_plt_colors.data;
    ASSERT_FALSE(models.empty());
    ASSERT_TRUE(update_appearance_preview_rows(actor->handle(), false));
    visual = components.find_visual(actor->handle());
    ASSERT_NE(visual, nullptr);
    EXPECT_FALSE(std::equal(models.begin(), models.end(), visual->models.begin(), visual->models.end(),
        [](const auto& left, const auto& right) {
            return left.model == right.model && left.slot == right.slot
                && left.plt_colors.data == right.plt_colors.data;
        }));
    ASSERT_TRUE(update_appearance_preview_rows(actor->handle(), true));
    visual = components.find_visual(actor->handle());
    ASSERT_NE(visual, nullptr);
    EXPECT_EQ(visual->base_plt_colors.data, colors);
    ASSERT_EQ(visual->models.size(), models.size());
    for (size_t index = 0; index < models.size(); ++index) {
        const auto& actual = visual->models[index];
        const auto& expected = models[index];
        EXPECT_EQ(actual.model, expected.model);
        EXPECT_EQ(actual.plt_texture, expected.plt_texture);
        EXPECT_EQ(actual.attach_to, expected.attach_to);
        EXPECT_EQ(actual.attach_from, expected.attach_from);
        EXPECT_EQ(actual.kind, expected.kind);
        EXPECT_EQ(actual.slot, expected.slot);
        EXPECT_EQ(actual.part, expected.part);
        EXPECT_EQ(actual.source_part, expected.source_part);
        EXPECT_EQ(actual.model_part, expected.model_part);
        EXPECT_EQ(actual.plt_color_mask, expected.plt_color_mask);
        EXPECT_EQ(actual.flags, expected.flags);
        EXPECT_EQ(actual.plt_colors.data, expected.plt_colors.data);
    }
    EXPECT_FALSE(update_appearance_preview_rows(nw::ObjectHandle{}, false));
}

class ClientWorkspaceContent : public ClientBrowserWorkspace { };

TEST_F(ClientWorkspaceContent, ResourceInspectorAndDialogAcquisitionUseCurrentProjectAndTab)
{
    KernelServiceScope services;
    const std::filesystem::path task_root{"tmp/client_workspace_content"};
    const auto root = task_root / "project";
    std::filesystem::remove_all(task_root);
    ASSERT_TRUE(initialize_project(root, "Fixture").ok);
    const std::filesystem::path relative{"shared/blueprints/creatures/pl_agent_001.utc.json"};
    std::filesystem::create_directories((root / relative).parent_path());
    std::filesystem::copy_file("test_data/user/development/pl_agent_001.utc.json", root / relative);
    WorkspaceTab tab;
    tab.id = "resource:fixture";
    tab.kind = WorkspaceTabKind::resource;
    tab.detail = relative.generic_string();
    const auto resource = resource_document_for_tab(root, tab);
    ASSERT_TRUE(resource);
    ASSERT_TRUE(resource->ok) << resource->message;
    EXPECT_EQ(resource->title, "Agent");
    std::string markup;
    append_resource_document_inspector(markup, *resource);
    EXPECT_NE(markup.find("Agent"), std::string::npos);
    document->SetInnerRML(markup);
    context->Update();
    Rml::ElementList titles;
    document->GetElementsByClassName(titles, "resource_inspector_title");
    ASSERT_EQ(titles.size(), 1);
    EXPECT_EQ(titles.front()->GetInnerRML(), "Agent");
    EXPECT_FALSE(resource_document_for_tab({}, tab));
    {
        std::ofstream outside_file{task_root / "outside.txt"};
        ASSERT_TRUE(outside_file);
        outside_file << "outside\n";
    }
    tab.detail = "../outside.txt";
    const auto outside = resource_document_for_tab(root, tab);
    ASSERT_TRUE(outside);
    EXPECT_FALSE(outside->ok);
    EXPECT_NE(outside->message.find("outside the current project"), std::string::npos);
    tab.kind = WorkspaceTabKind::home;
    EXPECT_FALSE(resource_document_for_tab(root, tab));
    markup.clear();
    append_missing_resource_document(markup);
    EXPECT_NE(markup.find("No project resource selected"), std::string::npos);

    std::filesystem::create_directories(root / "dialogs");
    std::filesystem::copy_file("test_data/user/development/alue_ranger.dlg", root / "dialogs/alue_ranger.dlg");
    tab.kind = WorkspaceTabKind::dialog;
    tab.id = "dialog:fixture";
    tab.detail = "dialogs/alue_ranger.dlg";
    DialogViewState dialog;
    ensure_active_dialog_document(dialog, root, &tab);
    ASSERT_EQ(dialog.document.status, DialogDocumentStatus::ready) << dialog.document.diagnostic;
    ASSERT_GT(dialog.document.rows.size(), 1);
    ASSERT_TRUE(select_dialog_view_row(dialog, 1));
    const auto* rows = dialog.document.rows.data();
    ensure_active_dialog_document(dialog, root, &tab);
    EXPECT_EQ(dialog.document.rows.data(), rows);
    EXPECT_EQ(dialog.list.selected(), 1);
    document->SetInnerRML(dialog_view_markup(dialog));
    context->Update();
    EXPECT_TRUE(sync_dialog_view(document, dialog, true));
    context->Update();
    EXPECT_FALSE(sync_dialog_view(document, dialog, false));
    tab.detail = "dialogs/missing.dlg";
    ensure_active_dialog_document(dialog, root, &tab);
    EXPECT_NE(dialog.document.status, DialogDocumentStatus::ready);
    EXPECT_NE(dialog.document.status, DialogDocumentStatus::empty);
    EXPECT_FALSE(dialog.document.diagnostic.empty());
    tab.kind = WorkspaceTabKind::home;
    ensure_active_dialog_document(dialog, root, &tab);
    EXPECT_TRUE(dialog.tab_id.empty());
    EXPECT_TRUE(dialog.document.rows.empty());
    EXPECT_EQ(dialog.document.status, DialogDocumentStatus::empty);
}

TEST_F(ClientCreatureWorkbench, ReceivedFeatsKeepRowsReadOnlyAcrossNativeRefreshAndStaleClicks)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* actor = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    activate(actor->handle());
    select_surface(ObjectWorkbenchSurface::feats);
    const auto target = object_workbench_target(view, workspace);
    document->SetInnerRML("<div id='creature_feat_rows' style='height:240px;width:600px;overflow:auto;'></div>"
                          "<span id='creature_feat_count'></span>");
    context->Update();
    ASSERT_TRUE(sync_creature_feat_window(document, view.creature_view, target, true));
    auto* row = document->QuerySelector(".creature_feat_row");
    ASSERT_NE(row, nullptr);
    auto captured = capture_creature_workbench_command_click(row, view.creature_view, target, workspace, backend.module_generation());
    ASSERT_TRUE(captured);
    ASSERT_EQ(captured->kind, CreatureWorkbenchCommandKind::feat);
    const auto epoch = object_mutation_state().epoch;
    const auto undo = workspace.undo_count();
    const std::array definitions{CreatureFeatDefinition{2, INT32_MAX}};
    const std::array assigned{2u};
    std::string error;
    CreatureFeatViewSnapshot received;
    ASSERT_TRUE(build_creature_feat_rows(definitions, assigned, actor->handle(), {}, true, received, error)) << error;
    publish_creature_feats(view.creature_view, std::move(received));
    rebuild_active_creature_feats(view.creature_view, actor->handle());
    ASSERT_EQ(view.creature_view.creature_feats.rows.size(), 1u);
    ASSERT_TRUE(sync_creature_feat_window(document, view.creature_view, target, true));
    row = document->QuerySelector(".creature_feat_row");
    ASSERT_NE(row, nullptr);
    const auto blocked = capture_creature_workbench_command_click(row, view.creature_view, target, workspace, backend.module_generation());
    ASSERT_TRUE(blocked);
    EXPECT_EQ(blocked->kind, CreatureWorkbenchCommandKind::none);
    EXPECT_FALSE(execute_creature_workbench_command_click(*captured, view.creature_view, target, workspace, backend, shell, command));
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), undo);
    const auto external = actor->handle();
    nw::kernel::objects().destroy(external);
    ASSERT_TRUE(sync_creature_feat_window(document, view.creature_view, target, true));
    EXPECT_NE(document->GetInnerRML().find("Feat 2"), std::string::npos);
    const auto revision = view.creature_view.creature_feat_generation;
    const std::array replacement{CreatureFeatDefinition{5, INT32_MAX}};
    ASSERT_TRUE(build_creature_feat_rows(replacement, {}, external, {}, true, received, error)) << error;
    publish_creature_feats(view.creature_view, std::move(received));
    EXPECT_GT(view.creature_view.creature_feat_generation, revision);
    ASSERT_TRUE(sync_creature_feat_window(document, view.creature_view, target, false));
    EXPECT_EQ(document->GetInnerRML().find("Feat 2"), std::string::npos);
    EXPECT_NE(document->GetInnerRML().find("Feat 5"), std::string::npos);
    auto stale = target;
    ++stale.object.version;
    EXPECT_FALSE(active_creature_feats_match_tab(view.creature_view, stale));
    ASSERT_TRUE(sync_creature_feat_window(document, view.creature_view, stale, true));
    EXPECT_EQ(document->GetInnerRML().find("Feat 5"), std::string::npos);
    clear_active_creature_feats(view.creature_view);
    EXPECT_FALSE(view.creature_view.creature_feats.read_only);
}

TEST_F(ClientCreatureWorkbench, ReceivedSpellsKeepNavigationLocalAndBlockNewAndCapturedEdits)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    for (const bool memorized : {false, true}) {
        SCOPED_TRACE(memorized);
        auto* actor = nw::kernel::objects().load_file<nw::Creature>(memorized
                ? "test_data/user/development/wizard_pm.utc"
                : "test_data/user/development/sorcrdd.utc");
        ASSERT_NE(actor, nullptr);
        activate(actor->handle());
        select_surface(ObjectWorkbenchSurface::spells);
        auto& widget = view.creature_view;
        clear_active_creature_spells(widget);
        widget.creature_spell_query.clear();
        widget.creature_spell_level = -1;
        rebuild_active_creature_spells(widget, actor->handle(), memorized ? 10 : 9, 0);
        const auto target = object_workbench_target(view, workspace);
        document->SetInnerRML(memorized
                ? "<button id='target' class='creature_spell_decrement' data-spell='100'>-</button>"
                : "<div id='target' class='creature_spell_row' data-key='100'>Spell</div>");
        auto captured = capture_creature_workbench_command_click(document->GetElementById("target"), widget,
            target, workspace, backend.module_generation());
        ASSERT_TRUE(captured);
        ASSERT_EQ(captured->kind, memorized ? CreatureWorkbenchCommandKind::memorized_spell : CreatureWorkbenchCommandKind::known_spell);
        const auto epoch = object_mutation_state().epoch;
        const auto undo = workspace.undo_count();
        const std::array classes{CreatureSpellChoiceData{10, INT32_MAX, true}, CreatureSpellChoiceData{9, INT32_MAX, false}};
        const std::array modifiers{CreatureSpellChoiceData{0, INT32_MAX}, CreatureSpellChoiceData{1, INT32_MAX}};
        const std::array rows{CreatureSpellRowData{100, INT32_MAX, 0, 3, true}, CreatureSpellRowData{101, INT32_MAX, 1, 2, false}};
        CreatureSpellViewSnapshot choices, received;
        std::string error;
        ASSERT_TRUE(build_creature_spell_choices(classes, modifiers, actor->handle(), memorized ? 10 : 9, 0, true, choices, error)) << error;
        ASSERT_TRUE(build_creature_spell_rows(rows, choices, received, error)) << error;
        publish_creature_spells(widget, std::move(received));
        const auto revision = widget.creature_spell_generation;
        rebuild_active_creature_spells(widget, actor->handle());
        EXPECT_EQ(widget.creature_spell_generation, revision);
        EXPECT_FALSE(execute_creature_workbench_command_click(*captured, widget, target, workspace, backend, shell, command));
        document->SetInnerRML("<div id='creature_spell_rows' style='height:240px;width:600px;overflow:auto;'></div>"
                              "<span id='creature_spell_count'></span><span id='creature_spell_value_header'></span>");
        context->Update();
        ASSERT_TRUE(sync_creature_spell_window(document, widget, target, true));
        auto* control = document->QuerySelector(memorized ? ".creature_spell_decrement" : ".creature_spell_row");
        ASSERT_NE(control, nullptr);
        const auto blocked = capture_creature_workbench_command_click(control, widget, target, workspace, backend.module_generation());
        ASSERT_TRUE(blocked);
        EXPECT_EQ(blocked->kind, CreatureWorkbenchCommandKind::none);
        if (memorized) {
            EXPECT_TRUE(control->HasAttribute("disabled"));
            auto* increment = document->QuerySelector(".creature_spell_increment");
            ASSERT_NE(increment, nullptr);
            EXPECT_TRUE(increment->HasAttribute("disabled"));
        }
        EXPECT_EQ(document->GetElementById("creature_spell_rows")->GetAttribute<Rml::String>("title", ""), "Read-only inspection");
        EXPECT_EQ(object_mutation_state().epoch, epoch);
        EXPECT_EQ(workspace.undo_count(), undo);
        const auto external = actor->handle();
        nw::kernel::objects().destroy(external);
        ASSERT_TRUE(sync_creature_spell_window(document, widget, target, true));
        EXPECT_NE(document->GetInnerRML().find("Spell 100"), std::string::npos);
        ASSERT_TRUE(open_creature_spell_filter(widget, target, CreatureSpellFilterField::class_));
        EXPECT_FALSE(commit_creature_spell_filter(widget, target, 999));
        ASSERT_TRUE(commit_creature_spell_filter(widget, target, memorized ? 9 : 10));
        ASSERT_TRUE(open_creature_spell_filter(widget, target, CreatureSpellFilterField::metamagic));
        ASSERT_TRUE(commit_creature_spell_filter(widget, target, 1));
        EXPECT_EQ(widget.creature_spell_selection, (CreatureSpellSelection{memorized ? 9 : 10, 1}));
        EXPECT_EQ(widget.creature_spells.selected_class, memorized ? 10 : 9);
        EXPECT_EQ(widget.creature_spells.selected_metamagic, 0);
        ASSERT_TRUE(open_creature_spell_filter(widget, target, CreatureSpellFilterField::level));
        EXPECT_FALSE(commit_creature_spell_filter(widget, target, 10));
        ASSERT_TRUE(commit_creature_spell_filter(widget, target, 0));
        widget.creature_spell_query = "Spell 100";
        filter_active_creature_spells(widget);
        EXPECT_EQ(widget.creature_spell_matches.size(), 1u);
        EXPECT_EQ(widget.creature_spell_generation, revision);
        EXPECT_EQ(widget.creature_spell_selection, (CreatureSpellSelection{memorized ? 9 : 10, 1}));
        std::string markup;
        append_creature_spell_markup(markup, widget, target);
        EXPECT_NE(markup.find("Loading spells..."), std::string::npos);
        widget.creature_spell_query.clear();
        widget.creature_spell_level = -1;
        const std::array replacement{CreatureSpellRowData{102, INT32_MAX, 0, 4, true}, CreatureSpellRowData{103, INT32_MAX, 1, 1, false}};
        ASSERT_TRUE(build_creature_spell_choices(classes, modifiers, external, memorized ? 9 : 10, 1, true, choices, error)) << error;
        ASSERT_TRUE(build_creature_spell_rows(replacement, choices, received, error)) << error;
        publish_creature_spells(widget, std::move(received));
        EXPECT_GT(widget.creature_spell_generation, revision);
        EXPECT_FALSE(widget.creature_spell_selection);
        ASSERT_TRUE(sync_creature_spell_window(document, widget, target, false));
        EXPECT_NE(document->GetInnerRML().find("Spell 102"), std::string::npos);
        EXPECT_EQ(document->GetInnerRML().find("Spell 100"), std::string::npos);
        auto stale = target;
        ++stale.object.version;
        EXPECT_FALSE(active_creature_spells_match_tab(widget, stale));
        EXPECT_FALSE(open_creature_spell_filter(widget, stale, CreatureSpellFilterField::class_));
        ASSERT_TRUE(sync_creature_spell_window(document, widget, stale, true));
        EXPECT_EQ(document->GetInnerRML().find("Spell 102"), std::string::npos);
        clear_active_creature_spells(widget);
        EXPECT_GT(widget.creature_spell_generation, revision);
        EXPECT_FALSE(widget.creature_spell_selection);
        EXPECT_FALSE(widget.creature_spells.read_only);
    }
}

class ClientRemoteSpellInput : public ClientObjectWorkbench {
protected:
    void publish(nw::ObjectHandle owner)
    {
        const std::array classes{CreatureSpellChoiceData{43, INT32_MAX, true}, CreatureSpellChoiceData{71, INT32_MAX, false}};
        const std::array modifiers{CreatureSpellChoiceData{0, INT32_MAX}, CreatureSpellChoiceData{5, INT32_MAX}};
        const std::array rows{CreatureSpellRowData{100, INT32_MAX, 0, 3, true}, CreatureSpellRowData{101, INT32_MAX, 1, 2, false}};
        CreatureSpellViewSnapshot choices, received;
        std::string error;
        ASSERT_TRUE(build_creature_spell_choices(classes, modifiers, owner, 43, 0, true, choices, error)) << error;
        ASSERT_TRUE(build_creature_spell_rows(rows, choices, received, error)) << error;
        publish_creature_spells(view.creature_view, std::move(received));
        view.object_details = {.object = owner, .status = ObjectDetailsStatus::ready};
        view.active_object_tab_id = workspace.active_tab_id();
        view.object_workbench_surface = ObjectWorkbenchSurface::spells;
        workspace.read_only = true;
        render();
    }

    void render()
    {
        std::string markup;
        const auto target = object_workbench_target(view, workspace);
        append_creature_spell_markup(markup, view.creature_view, target);
        append_creature_workbench_overlay_markup(markup, view.creature_view, target);
        document->SetInnerRML("<div id='object_workbench' class='object_workbench' style='position:absolute;left:0px;top:0px;height:500px;width:600px;'>" + markup + "</div>");
        context->Update();
        (void)sync_creature_spell_window(document, view.creature_view, target, true);
        (void)sync_creature_spell_filter_window(document, view.creature_view, target, true);
        context->Update();
    }

    std::optional<ObjectWorkbenchClick> capture(const Rml::String& selector)
    {
        auto* hit = document->QuerySelector(selector);
        EXPECT_NE(hit, nullptr) << selector;
        return capture_object_workbench_click(hit, {}, view, workspace,
            backend.module_generation(), nw::kernel::resman().generation());
    }

    ObjectWorkbenchClickEffect apply(ObjectWorkbenchClick& click)
    {
        prepare_object_workbench_click(click, document);
        return apply_object_workbench_click(click, document, view, workspace, backend, shell, command);
    }

    void dispatch(const Rml::String& selector, ObjectWorkbenchComboKind kind, ObjectWorkbenchClickFinish finish)
    {
        auto click = capture(selector);
        ASSERT_TRUE(click);
        ASSERT_TRUE(std::holds_alternative<ObjectWorkbenchComboClick>(click->payload));
        ASSERT_EQ(std::get<ObjectWorkbenchComboClick>(click->payload).kind, kind);
        // SDK release may replace all elements. Only the owned descriptor survives.
        document->SetInnerRML("<p>Replacement</p>");
        auto effect = apply(*click);
        ASSERT_TRUE(effect.refresh_content);
        ASSERT_EQ(effect.finish, finish);
        render();
        finish_object_workbench_click(effect, *click, document, view, workspace, nw::kernel::resman().generation());
        EXPECT_EQ(effect.finish, ObjectWorkbenchClickFinish::none);
        EXPECT_FALSE(apply(*click).refresh_content);
        context->Update();
    }

    void open(const Rml::String& field)
    {
        dispatch(".creature_spell_filter_field[data-filter='" + field + "']",
            ObjectWorkbenchComboKind::spell_open, ObjectWorkbenchClickFinish::spell_filter);
    }

    void choose(int32_t value)
    {
        dispatch(".combobox_option[data-key='" + std::to_string(value) + "']",
            ObjectWorkbenchComboKind::spell_select, ObjectWorkbenchClickFinish::spells);
    }

    const nw::ObjectHandle external{nw::ObjectID{40001}, nw::ObjectType::creature, 7};
};

TEST_F(ClientRemoteSpellInput, AllMouseFiltersWorkWithoutNativeOwnershipOrThroughHandleCollision)
{
    auto* local = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(local, nullptr);
    ASSERT_FALSE(nw::kernel::objects().valid(external));
    for (const auto owner : {external, local->handle()}) {
        SCOPED_TRACE(owner.to_ull());
        smalls_rmlui_host().clear_active_object();
        ASSERT_NO_FATAL_FAILURE(publish(owner));
        const auto epoch = object_mutation_state().epoch;
        const auto count = nw::kernel::objects().object_count();
        const auto script_owner = smalls_rmlui_host().active_object();
        ASSERT_NO_FATAL_FAILURE(open("class"));
        ASSERT_NO_FATAL_FAILURE(choose(71));
        ASSERT_NO_FATAL_FAILURE(open("metamagic"));
        ASSERT_NO_FATAL_FAILURE(choose(5));
        ASSERT_NO_FATAL_FAILURE(open("level"));
        ASSERT_NO_FATAL_FAILURE(choose(0));
        auto& widget = view.creature_view;
        EXPECT_EQ(widget.creature_spell_selection, (CreatureSpellSelection{71, 5}));
        EXPECT_EQ(widget.creature_spells.selected_class, 43);
        EXPECT_EQ(widget.creature_spells.selected_metamagic, 0);
        EXPECT_EQ(widget.creature_spell_level, 0);
        EXPECT_EQ(widget.creature_spell_matches.size(), 1u);
        EXPECT_NE(document->GetInnerRML().find("Loading spells..."), std::string::npos);
        EXPECT_EQ(smalls_rmlui_host().active_object(), script_owner);
        EXPECT_EQ(object_mutation_state().epoch, epoch);
        EXPECT_EQ(nw::kernel::objects().object_count(), count);
        EXPECT_EQ(workspace.undo_count(), 0u);
        EXPECT_FALSE(workspace.active_tab()->dirty);
        EXPECT_TRUE(shell.output_lines.empty());
        widget.creature_spell_level = -1;
    }
}

TEST_F(ClientRemoteSpellInput, DropsSameValueRepublicationAndChangedPendingIntent)
{
    ASSERT_NO_FATAL_FAILURE(publish(external));
    auto click = capture(".creature_spell_filter_field[data-filter='class']");
    ASSERT_TRUE(click);
    const auto generation = view.creature_view.creature_spell_generation;
    ASSERT_NO_FATAL_FAILURE(publish(external));
    ASSERT_GT(view.creature_view.creature_spell_generation, generation);
    EXPECT_FALSE(apply(*click).refresh_content);
    EXPECT_FALSE(view.creature_view.creature_spell_combobox.is_active());
    ASSERT_NO_FATAL_FAILURE(open("class"));
    click = capture(".combobox_option[data-key='71']");
    ASSERT_TRUE(click);
    view.creature_view.creature_spell_selection = CreatureSpellSelection{43, 5};
    EXPECT_FALSE(apply(*click).refresh_content);
    EXPECT_EQ(view.creature_view.creature_spell_selection, (CreatureSpellSelection{43, 5}));
    EXPECT_TRUE(view.creature_view.creature_spell_combobox.is_active());
}

TEST_F(ClientRemoteSpellInput, SourceChangesRejectEvenWhenNativeOwnerAndValuesMatch)
{
    auto* local = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(local, nullptr);
    smalls_rmlui_host().publish_active_object(local->handle());
    ASSERT_NO_FATAL_FAILURE(publish(local->handle()));
    for (const bool read_only : {true, false}) {
        auto& widget = view.creature_view;
        widget.creature_spells.read_only = read_only;
        auto click = capture(".creature_spell_filter_field[data-filter='class']");
        ASSERT_TRUE(click);
        ASSERT_EQ(std::get<ObjectWorkbenchComboClick>(click->payload).kind, ObjectWorkbenchComboKind::spell_open);
        // Isolate the source check from the revision check; publications normally change both.
        widget.creature_spells.read_only = !read_only;
        EXPECT_FALSE(apply(*click).refresh_content);
        EXPECT_FALSE(widget.creature_spell_combobox.is_active());
    }
}

TEST_F(ClientRemoteSpellInput, RejectsStaleScopeServicesAndInvalidChoices)
{
    ASSERT_NO_FATAL_FAILURE(publish(external));
    const auto captured = capture(".creature_spell_filter_field[data-filter='class']");
    ASSERT_TRUE(captured);
    for (const int partition : {0, 1, 2, 3, 4}) {
        SCOPED_TRACE(partition);
        auto click = *captured;
        auto& facts = std::get<ObjectWorkbenchComboClick>(click.payload);
        if (partition == 0) { ++facts.module_generation; }
        if (partition == 1) { ++facts.resource_generation; }
        if (partition == 2) { ++facts.service_generation; }
        if (partition == 3) { ++view.object_details.object.version; }
        if (partition == 4) { view.object_workbench_surface = ObjectWorkbenchSurface::details; }
        EXPECT_FALSE(apply(click).refresh_content);
        view.object_details.object = external;
        view.object_workbench_surface = ObjectWorkbenchSurface::spells;
    }
    ASSERT_NO_FATAL_FAILURE(open("class"));
    auto* option = document->QuerySelector(".combobox_option[data-key='71']");
    ASSERT_NE(option, nullptr);
    for (const Rml::String value : {"999", "bad"}) {
        option->SetAttribute("data-key", value);
        auto click = capture(".combobox_option[data-key='" + value + "']");
        ASSERT_TRUE(click);
        EXPECT_FALSE(apply(*click).refresh_content);
        EXPECT_FALSE(view.creature_view.creature_spell_selection);
    }
    auto click = capture(".creature_spell_filter_field[data-filter='class']");
    ASSERT_TRUE(click);
    ASSERT_EQ(std::get<ObjectWorkbenchComboClick>(click->payload).kind, ObjectWorkbenchComboKind::spell_open);
    workspace.open_tab("second", "Second", WorkspaceTabKind::preview);
    EXPECT_FALSE(apply(*click).refresh_content);
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientRemoteSpellInput, UnrelatedNativeMutationDoesNotInvalidateRemoteNavigation)
{
    auto* area = nw::kernel::objects().make<nw::Area>();
    auto* local = nw::kernel::objects().make<nw::Creature>();
    ASSERT_TRUE(area && local);
    smalls_rmlui_host().publish_active_object(local->handle());
    ASSERT_NO_FATAL_FAILURE(publish(external));
    auto click = capture(".creature_spell_filter_field[data-filter='class']");
    ASSERT_TRUE(click);
    const auto epoch = object_mutation_state().epoch;
    publish_area_structure_changes(area->handle(), local->handle());
    ASSERT_GT(object_mutation_state().epoch, epoch);
    auto effect = apply(*click);
    ASSERT_TRUE(effect.refresh_content);
    ASSERT_EQ(effect.finish, ObjectWorkbenchClickFinish::spell_filter);
    render();
    finish_object_workbench_click(effect, *click, document, view, workspace, nw::kernel::resman().generation());
    ASSERT_NO_FATAL_FAILURE(choose(71));
    EXPECT_EQ(view.creature_view.creature_spell_selection, (CreatureSpellSelection{71, 0}));
    EXPECT_EQ(smalls_rmlui_host().active_object(), local->handle());
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientRemoteSpellInput, KeyboardUsesPublishedChoicesWithoutNativeObject)
{
    ASSERT_NO_FATAL_FAILURE(publish(external));
    ASSERT_NO_FATAL_FAILURE(open("class"));
    auto* field = document->GetElementById("active_creature_spell_filter_field");
    ASSERT_NE(field, nullptr);
    ASSERT_TRUE(field->Focus());
    auto& widget = view.creature_view;
    const auto target = object_workbench_target(view, workspace);
    SDL_KeyboardEvent key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key = SDLK_DOWN;
    auto step = begin_creature_spell_filter_key(key, context, widget, target, false);
    ASSERT_EQ(step.kind, CreatureSpellFilterKeyKind::move_down);
    finish_creature_spell_filter_key(step, document, widget, target);
    ASSERT_EQ(widget.creature_spell_combobox.selected_key(), 71);
    key.key = SDLK_RETURN;
    step = begin_creature_spell_filter_key(key, context, widget, target, false);
    ASSERT_EQ(step.kind, CreatureSpellFilterKeyKind::sync_spells);
    ASSERT_TRUE(step.refresh_content);
    render();
    finish_creature_spell_filter_key(step, document, widget, target);
    EXPECT_EQ(widget.creature_spell_selection, (CreatureSpellSelection{71, 0}));
    EXPECT_EQ(widget.creature_spells.selected_class, 43);
    EXPECT_FALSE(nw::kernel::objects().valid(external));
    EXPECT_EQ(workspace.undo_count(), 0u);
}

class ClientExternalWorkbench : public ClientObjectWorkbench {
protected:
    void check_connected_feats(bool placed);
    void check_connected_classes(bool placed);
    void check_connected_encounters(bool placed);
    void SetUp() override
    {
        ClientObjectWorkbench::SetUp();
        workspace.open_area_tab("remote.caf.json", "Remote area");
        workspace.read_only = true;
        command.active_tab_id = workspace.active_tab_id();
    }

    void render()
    {
        std::string markup;
        if (workspace.active_tab()->kind == WorkspaceTabKind::home) {
            append_workspace_object_workbench_markup(markup, workspace, backend, view, AreaWorkspaceSurface::properties, nw::ObjectHandle{});
        } else {
            append_workspace_document_markup(markup, *workspace.active_tab(), workspace, backend, view,
                AreaWorkspaceSurface::objects, AreaTileEditorState{}, DialogViewState{}, nw::ObjectHandle{});
        }
        document->GetElementById("workspace_content")->SetInnerRML(markup);
        apply_shell_layout(document, shell, {});
        hydrate_object_workbench(document, view, workspace);
        context->Update();
        const auto synced = sync_object_details_window(document, view, workspace, true);
        if (view.object_workbench_surface == ObjectWorkbenchSurface::details) { ASSERT_TRUE(synced); }
        context->Update();
    }

    nw::ObjectInspection inspection{{{nw::ObjectID{40002}, nw::ObjectType::creature, 3}}, {{"Server group", "Property", "Server value"}}};
    std::string error;
};

TEST_F(ClientExternalWorkbench, ReceivedTitlesAndDetailsSurviveRefreshWithoutNativeOwnership)
{
    const std::array locals{
        nw::kernel::objects().make<nw::Creature>()->handle(), nw::kernel::objects().make<nw::Item>()->handle(),
        nw::kernel::objects().make<nw::Door>()->handle(), nw::kernel::objects().make<nw::Placeable>()->handle(),
        nw::kernel::objects().make<nw::Sound>()->handle()};
    const std::array title_ids{"creature_object_title", "item_object_title", "door_object_title", "placeable_object_title", ""};
    for (size_t i = 0; i < locals.size(); ++i) {
        for (const bool collision : {false, true}) {
            inspection.selection.object = collision ? locals[i] : nw::ObjectHandle{nw::ObjectID{40002}, locals[i].type, 3};
            SCOPED_TRACE(inspection.selection.object.to_ull());
            EXPECT_EQ(nw::kernel::objects().valid(inspection.selection.object), collision);
            const auto count = nw::kernel::objects().object_count();
            const auto epoch = object_mutation_state().epoch;
            smalls_rmlui_host().publish_active_object(locals[i]);
            ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote <Thing>", view, workspace, error)) << error;
            ASSERT_TRUE(view.object_details.external);
            const auto text = view.object_details.text;
            rebuild_object_workbench_snapshots(view, inspection.selection.object);
            EXPECT_FALSE(refresh_object_workbench_snapshots(view, inspection.selection.object));
            EXPECT_EQ(view.object_details.text, text);
            EXPECT_EQ(view.object_title, "Remote <Thing>");
            ASSERT_NO_FATAL_FAILURE(render());
            auto* title = *title_ids[i] ? document->GetElementById(title_ids[i]) : document->QuerySelector(".object_workbench_title");
            ASSERT_NE(title, nullptr);
            EXPECT_EQ(title->GetInnerRML(), "Remote &lt;Thing&gt;");
            EXPECT_NE(document->GetInnerRML().find("Server value"), std::string::npos);
            EXPECT_EQ(smalls_rmlui_host().active_object(), locals[i]);
            EXPECT_EQ(nw::kernel::objects().object_count(), count);
            EXPECT_EQ(object_mutation_state().epoch, epoch);
            EXPECT_EQ(workspace.undo_count(), 0u);
            EXPECT_FALSE(workspace.active_tab()->dirty);
        }
    }
}

class ClientExternalInventoryNavigation : public ClientExternalWorkbench, public ::testing::WithParamInterface<bool> {
protected:
    void SetUp() override
    {
        ClientExternalWorkbench::SetUp();
        if (GetParam()) {
            workspace.open_or_replace_tab("preview:remote.utc", "Remote creature", WorkspaceTabKind::preview, "remote.utc");
            command.active_tab_id = workspace.active_tab_id();
        }
    }
};

INSTANTIATE_TEST_SUITE_P(AreaAndStandalone, ClientExternalInventoryNavigation, ::testing::Bool());

TEST_P(ClientExternalInventoryNavigation, InventoryInspectionCapturesSparseAndEquippedServerItemsWithoutNativeDispatch)
{
    using namespace nw;
    auto* local = kernel::objects().make<Creature>();
    auto* local_item = kernel::objects().make<Item>();
    ASSERT_TRUE(local && local_item);
    smalls_rmlui_host().publish_active_object(local->handle());
    const auto count = kernel::objects().object_count();
    const auto epoch = object_mutation_state().epoch;
    for (const bool collision : {false, true}) {
        const auto owner = collision ? local->handle() : ObjectHandle{ObjectID{900003}, ObjectType::creature, 3};
        const auto item = collision ? local_item->handle() : ObjectHandle{ObjectID{900004}, ObjectType::item, 3};
        inspection.selection.object = owner;
        ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote owner", view, workspace, error)) << error;
        view.object_workbench_surface = ObjectWorkbenchSurface::inventory;
        auto& inventory = view.inventory_view;
        inventory.creature_inventory = {.object = owner, .status = InventoryViewStatus::ready, .read_only = true, .selected_page = 1, .page_count = 2, .row_count = 10, .column_count = 6};
        inventory.creature_inventory.inventory.push_back({.item = item, .source_index = 97, .page = 1, .width = 1, .height = 1});
        inventory.creature_inventory.equipment[10].item = item;
        ++inventory.presentation_generation;
        inventory.creature_inventory_page = 1;
        inventory.creature_inventory_selection = 97;
        ASSERT_NO_FATAL_FAILURE(render());
        for (const char* selector : {".inventory_item_edit", ".creature_equipment_edit[data-slot='10']"}) {
            auto* button = document->QuerySelector(selector);
            ASSERT_NE(button, nullptr);
            EXPECT_FALSE(button->HasAttribute("disabled"));
            const auto capture = [&] {
                return capture_object_workbench_click(button, {}, view, workspace, backend.module_generation(), kernel::resman().generation());
            };
            auto click = capture(); // A scrollbar release over this control is not a press.
            ASSERT_TRUE(click);
            EXPECT_EQ(std::get<InventoryItemNavigationClick>(click->payload).kind, InventoryItemNavigationClick::Kind::none);
            button->SetPseudoClass("active", true);
            click = capture();
            button->SetPseudoClass("active", false);
            ASSERT_TRUE(click);
            const auto& edge = std::get<InventoryItemNavigationClick>(click->payload);
            EXPECT_TRUE(edge.external);
            EXPECT_EQ(edge.kind, InventoryItemNavigationClick::Kind::edit);
            EXPECT_EQ(edge.item, item);
            EXPECT_EQ(edge.selection, 97);
            EXPECT_EQ(edge.page, 1);
            auto stale = *click;
            ++inventory.presentation_generation;
            (void)apply_object_workbench_click(stale, document, view, workspace, backend, shell, command);
            EXPECT_FALSE(view.inventory_navigation);
            --inventory.presentation_generation;
            (void)apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
            ASSERT_TRUE(view.inventory_navigation);
            EXPECT_EQ(view.inventory_navigation->item, item);
            view.inventory_navigation.reset();
            (void)apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
            EXPECT_FALSE(view.inventory_navigation); // Consumed once.
        }
        EXPECT_TRUE(document->GetElementById("creature_inventory_remove")->HasAttribute("disabled"));
        EXPECT_NE(document->GetInnerRML().find("inventory_draggable"), std::string::npos);
        EXPECT_EQ(view.object_details.object, owner); // Only the frame coordinator changes roots.
        EXPECT_EQ(smalls_rmlui_host().active_object(), local->handle());
        EXPECT_EQ(kernel::objects().object_count(), count);
        EXPECT_EQ(object_mutation_state().epoch, epoch);
        EXPECT_EQ(workspace.undo_count(), 0u);
        EXPECT_FALSE(workspace.active_tab()->dirty);
    }
}

TEST_P(ClientExternalInventoryNavigation, StoreInspectionCapturesPublishedRowAndRejectsStaleOrUnpressedControls)
{
    using namespace nw;
    ASSERT_TRUE(backend.initialize());
    auto& host = ui_v1_host();
    const std::string id = "data.store.inventory";
    const auto store = kernel::objects().make<Store>()->handle();
    const auto item = kernel::objects().make<Item>()->handle();
    const auto count = kernel::objects().object_count();
    const auto epoch = object_mutation_state().epoch;
    bridge.publish_active_object(store); // Deliberate native identity collision.
    inspection.selection.object = store;
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote Store", view, workspace, error));
    view.object_workbench_surface = ObjectWorkbenchSurface::store_inventory;
    const std::array rows{UiListItem{.key = std::to_string(item.to_ull()), .cells = {"Stock", "Received Item", "item", "1"}}};
    const UiListPublication publication{id, "Remote stock", rows};
    ASSERT_TRUE(host.publish_lists({&publication, 1}, error)) << error;
    ASSERT_TRUE(host.push_activate(id, 0));
    ASSERT_NO_FATAL_FAILURE(render());
    auto* button = document->QuerySelector(".store_inventory_edit");
    ASSERT_NE(button, nullptr);
    EXPECT_FALSE(button->HasAttribute("disabled"));
    EXPECT_TRUE(document->GetElementById("store_inventory_remove")->HasAttribute("disabled"));
    const auto capture = [&] {
        return capture_object_workbench_click(button, {}, view, workspace, backend.module_generation(), kernel::resman().generation());
    };
    auto click = capture();
    ASSERT_TRUE(click);
    EXPECT_EQ(std::get<InventoryItemNavigationClick>(click->payload).kind, InventoryItemNavigationClick::Kind::none);
    button->SetPseudoClass("active", true);
    click = capture();
    button->SetPseudoClass("active", false);
    ASSERT_TRUE(click);
    const auto edge = std::get<InventoryItemNavigationClick>(click->payload);
    EXPECT_EQ(edge.kind, InventoryItemNavigationClick::Kind::edit);
    EXPECT_TRUE(edge.external);
    EXPECT_EQ(edge.item, item);
    EXPECT_EQ(edge.list_generation, host.generation());
    EXPECT_EQ(edge.list_publication, host.publication(id));
    for (int mode = 0; mode < 5; ++mode) {
        auto stale = *click;
        auto& value = std::get<InventoryItemNavigationClick>(stale.payload);
        if (mode == 0) { ++value.list_generation; }
        if (mode == 1) { ++value.list_publication; }
        if (mode == 2) { ++value.selection; }
        if (mode == 3) { ++value.item.version; }
        if (mode == 4) { value.store_key = "wrong"; }
        (void)apply_object_workbench_click(stale, document, view, workspace, backend, shell, command);
        EXPECT_FALSE(view.inventory_navigation);
    }
    (void)apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
    ASSERT_TRUE(view.inventory_navigation);
    EXPECT_EQ(view.inventory_navigation->item, item);
    view.inventory_navigation.reset();
    button->SetPseudoClass("active", true);
    click = capture();
    ASSERT_TRUE(host.publish_lists({&publication, 1}, error));
    (void)apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
    EXPECT_FALSE(view.inventory_navigation);
    EXPECT_EQ(view.object_details.object, store);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    EXPECT_FALSE(workspace.active_tab()->dirty);
}

TEST_F(ClientExternalWorkbench, StoreNoticeLayoutKeepsInspectionFooterInsideTheViewport)
{
    ASSERT_TRUE(backend.initialize());
    inspection.selection.object.type = nw::ObjectType::store;
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Store", view, workspace, error));
    view.object_workbench_surface = ObjectWorkbenchSurface::store_inventory;
    std::vector<UiListItem> rows(156);
    for (size_t i = 0; i < rows.size(); ++i) {
        rows[i] = {.key = std::to_string(i), .cells = {"Stock", "Item", "item", "1"}, .cell_count = 4};
    }
    const UiListPublication publication{"data.store.inventory", "156 entries", rows};
    ASSERT_TRUE(ui_v1_host().publish_lists({&publication, 1}, error));
    ASSERT_NO_FATAL_FAILURE(render());
    auto* content = document->GetElementById("workspace_content");
    const auto body = content->GetInnerRML();
    for (const auto size : {Rml::Vector2i{1200, 700}, Rml::Vector2i{1280, 800}}) {
        context->SetDimensions(size);
        for (int count = 1; count <= 2; ++count) {
            std::string markup = "<div class='workspace_notice_layout'>";
            if (count == 2) {
                markup += "<div class='workspace_read_only'>A diagnostic with enough text to wrap at the available width: ";
                for (int i = 0; i < 12; ++i) {
                    markup += "The selected source is no longer available. ";
                }
                markup += "</div>";
            }
            markup += "<div class='workspace_read_only'>Read only — authoring is not available in this milestone</div>"
                      "<div class='workspace_notice_content'>"
                + body + "</div></div>";
            content->SetInnerRML(markup);
            context->Update();
            ASSERT_TRUE(sync_managed_lists(document, ui_v1_host(), view.managed_lists, true));
            context->Update();
            auto* button = document->QuerySelector(".store_inventory_edit");
            ASSERT_NE(button, nullptr);
            const auto origin = button->GetAbsoluteOffset();
            EXPECT_GT(button->GetOffsetHeight(), 0);
            EXPECT_LE(origin.y + button->GetOffsetHeight(), float(size.y));
            const auto point = origin + Rml::Vector2f{button->GetOffsetWidth() / 2, button->GetOffsetHeight() / 2};
            auto* hit = context->GetElementAtPoint(point);
            for (; hit && hit != button; hit = hit->GetParentNode()) { }
            EXPECT_EQ(hit, button);
            EXPECT_TRUE(document->GetElementById("store_inventory_remove")->HasAttribute("disabled"));
        }
    }
}

TEST_F(ClientExternalWorkbench, RecreatedStoreListRevealsSelectionOnceAndAllowsManualScroll)
{
    ASSERT_TRUE(backend.initialize());
    inspection.selection.object.type = nw::ObjectType::store;
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Store", view, workspace, error));
    view.object_workbench_surface = ObjectWorkbenchSurface::store_inventory;
    std::vector<UiListItem> rows(156);
    for (size_t i = 0; i < rows.size(); ++i) {
        rows[i] = {.key = std::to_string(i), .cells = {"Stock", "Item", "item", "1"}, .cell_count = 4};
    }
    auto& host = ui_v1_host();
    const UiListPublication publication{"data.store.inventory", "156 entries", rows};
    ASSERT_TRUE(host.publish_lists({&publication, 1}, error));
    ASSERT_TRUE(host.push_activate(publication.list_id, 131));
    const auto version = host.publication(publication.list_id);
    for (int replacement = 0; replacement < 2; ++replacement) {
        ASSERT_NO_FATAL_FAILURE(render()); // Returning from Item inspection rebuilds this DOM.
        for (int i = 0; i < 3; ++i) {
            (void)sync_managed_lists(document, host, view.managed_lists, i == 0);
            context->Update();
        }
        auto* list = document->QuerySelector(".store_inventory_rows");
        auto* selected = list->QuerySelector(".managed_list_row[data-index='131']");
        ASSERT_NE(selected, nullptr);
        EXPECT_GT(list->GetScrollTop(), 0);
        EXPECT_TRUE(selected->IsClassSet("selected"));
        EXPECT_GE(selected->GetAbsoluteTop(), list->GetAbsoluteTop());
        EXPECT_LE(selected->GetAbsoluteTop() + selected->GetOffsetHeight(), list->GetAbsoluteTop() + list->GetClientHeight());
        list->SetScrollTop(0);
        context->Update();
        (void)sync_managed_lists(document, host, view.managed_lists, false);
        context->Update();
        EXPECT_EQ(list->GetScrollTop(), 0); // Stable-frame polling must not pin scrolling.
        EXPECT_EQ(host.get_selected(publication.list_id)->index, 131);
        EXPECT_EQ(host.publication(publication.list_id), version);
    }
}

TEST_P(ClientExternalInventoryNavigation, NestedItemBackUsesOwnedServerTitleAndRetainsReadOnlyBoundary)
{
    using namespace nw;
    const ObjectHandle parent{ObjectID{900003}, ObjectType::creature, 3};
    inspection.selection.object = ObjectHandle{ObjectID{900004}, ObjectType::item, 3};
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote Item", view, workspace, error)) << error;
    view.inventory_item_parents = {{parent, ObjectWorkbenchSurface::inventory, 1, ObjectHandle{}, "Remote <Owner>"}};
    ASSERT_NO_FATAL_FAILURE(render());
    auto* back = document->GetElementById("item_object_back");
    ASSERT_NE(back, nullptr);
    EXPECT_EQ(back->GetAttribute<Rml::String>("title", ""), "Back to Remote <Owner>");
    EXPECT_TRUE(back->IsClassSet("inventory_item_back"));
    EXPECT_FALSE(back->IsClassSet("area_object_list_back"));
    back->SetPseudoClass("active", true);
    auto click = capture_object_workbench_click(back, {}, view, workspace, backend.module_generation(), kernel::resman().generation());
    ASSERT_TRUE(click);
    (void)apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
    ASSERT_TRUE(view.inventory_navigation);
    EXPECT_EQ(view.inventory_navigation->kind, InventoryItemNavigationClick::Kind::back);
    EXPECT_EQ(view.inventory_navigation->item, parent);
    EXPECT_EQ(view.item_preview.preview_object(), ObjectHandle{});
}

TEST_P(ClientExternalInventoryNavigation, DeepItemInventoryUsesExistingInspectionAndImmediateParentBackControls)
{
    using namespace nw;
    const ObjectHandle root{ObjectID{900003}, ObjectType::creature, 3};
    const ObjectHandle parent{ObjectID{900004}, ObjectType::item, 3};
    const ObjectHandle container{ObjectID{900005}, ObjectType::item, 3};
    const ObjectHandle item{ObjectID{900006}, ObjectType::item, 3};
    inspection.selection.object = container;
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Inner container", view, workspace, error)) << error;
    // Details is visible before Appearance is selected or its model is bound.
    backend.sync_external_item_appearance(nullptr);
    const auto details = backend.execute_command("toolset.item.details", {}, command);
    ASSERT_TRUE(details.ok()) << details.message;
    EXPECT_EQ(details.message, "1"); // The existing script must keep the received Item's Inventory tab available.
    view.inventory_item_parents = {{root, ObjectWorkbenchSurface::inventory, 0, ObjectHandle{}, "Root"},
        {parent, ObjectWorkbenchSurface::inventory, 1, ObjectHandle{}, "Outer container"}};
    view.object_workbench_surface = ObjectWorkbenchSurface::inventory;
    auto& inventory = view.inventory_view;
    inventory.creature_inventory = {.object = container, .status = InventoryViewStatus::ready, .read_only = true, .page_count = 1, .row_count = 2, .column_count = 2};
    inventory.creature_inventory.inventory.push_back({.item = item, .source_index = 19, .width = 1, .height = 1});
    ++inventory.presentation_generation;
    inventory.creature_inventory_selection = 19;
    ASSERT_NO_FATAL_FAILURE(render());
    auto* edit = document->QuerySelector(".inventory_item_edit");
    ASSERT_NE(edit, nullptr);
    edit->SetPseudoClass("active", true);
    auto click = capture_object_workbench_click(edit, {}, view, workspace, backend.module_generation(), kernel::resman().generation());
    ASSERT_TRUE(click);
    (void)apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
    ASSERT_TRUE(view.inventory_navigation);
    EXPECT_EQ(view.inventory_navigation->item, item);
    EXPECT_EQ(view.inventory_navigation->kind, InventoryItemNavigationClick::Kind::edit);
    for (const bool lost : {false, true}) {
        view.inventory_navigation.reset();
        if (lost) {
            view.object_details.rows.clear();
            view.object_details.status = ObjectDetailsStatus::invalid_data;
            view.object_details.diagnostic = "Source page was invalidated";
            ++view.object_details_publication;
            ASSERT_NO_FATAL_FAILURE(render());
        }
        auto* back = document->GetElementById("item_object_back");
        ASSERT_NE(back, nullptr);
        EXPECT_EQ(back->GetAttribute<Rml::String>("title", ""), "Back to Outer container");
        back->SetPseudoClass("active", true);
        click = capture_object_workbench_click(back, {}, view, workspace, backend.module_generation(), kernel::resman().generation());
        ASSERT_TRUE(click);
        (void)apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
        ASSERT_TRUE(view.inventory_navigation);
        EXPECT_EQ(view.inventory_navigation->item, parent);
        EXPECT_EQ(view.inventory_navigation->kind, InventoryItemNavigationClick::Kind::back);
        EXPECT_TRUE(document->GetElementById("creature_inventory_remove")->HasAttribute("disabled"));
    }
    EXPECT_EQ(workspace.undo_count(), 0u);
    EXPECT_FALSE(workspace.active_tab()->dirty);
}

TEST_F(ClientExternalWorkbench, InventoryIconUsesExistingPanelWithoutNativeModelOrGenderAccess)
{
    using namespace nw;
    auto* local = kernel::objects().make<Item>();
    ASSERT_NE(local, nullptr);
    const ObjectHandle parent{ObjectID{900003}, ObjectType::creature, 3};
    const std::string icon_source = "rollnw-item-icon://v1/fixture";
    auto& cache = view.inventory_view.item_icon_cache;
    cache.resource_generation = kernel::resman().generation();
    cache.textures = {{.source = icon_source, .width = 1, .height = 1, .rgba = {1, 2, 3, 255}}};
    for (const bool collision : {false, true}) {
        const auto item = collision ? local->handle() : ObjectHandle{ObjectID{900004}, ObjectType::item, 3};
        inspection.selection.object = item;
        ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote Item", view, workspace, error)) << error;
        InventoryViewSnapshot inventory{.object = parent, .status = InventoryViewStatus::ready, .read_only = true};
        inventory.text = icon_source;
        inventory.equipment[0] = {.item = item, .icon_source = {0, static_cast<uint32_t>(icon_source.size())}};
        const auto count = kernel::objects().object_count();
        const auto epoch = object_mutation_state().epoch;
        ASSERT_TRUE(refresh_inventory_item_preview(view.item_preview, item, inventory, cache, 1));
        ASSERT_NO_FATAL_FAILURE(render());
        hydrate_item_preview(document, view.item_preview);
        context->Update();
        const auto* panel = document->GetElementById("item_preview");
        const auto* image = document->GetElementById("item_preview_icon_image");
        ASSERT_TRUE(panel && image);
        EXPECT_EQ(image->GetAttribute<Rml::String>("src", ""), icon_source);
        EXPECT_FALSE(panel->IsClassSet("preview_3d"));
        EXPECT_FALSE(panel->IsClassSet("armor"));
        EXPECT_EQ(view.item_preview.preview_object(), ObjectHandle{});
        EXPECT_FALSE(select_item_preview_gender(view.item_preview, item, 1));
        EXPECT_EQ(kernel::objects().object_count(), count);
        EXPECT_EQ(object_mutation_state().epoch, epoch);
        EXPECT_EQ(workspace.undo_count(), 0u);
        EXPECT_FALSE(workspace.active_tab()->dirty);
        ASSERT_TRUE(publish_object_workbench_inspections({}, {}, view, workspace, error));
        hydrate_item_preview(document, view.item_preview);
        EXPECT_EQ(image->GetAttribute<Rml::String>("src", "old"), "");
        EXPECT_TRUE(kernel::objects().valid(local->handle()));
    }
}

TEST_F(ClientExternalWorkbench, SameOwnerReplacementPreservesReceivedChildrenAndSectionNavigation)
{
    auto* local = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(local, nullptr);
    nw::kernel::runtime().init_object_propsets(local->handle());
    inspection.selection.object = local->handle();
    activate(local->handle());
    ASSERT_FALSE(view.object_details.external);
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Server title", view, workspace, error)) << error;
    ASSERT_TRUE(view.object_variables.read_only);
    ASSERT_TRUE(view.creature_view.creature_feats.read_only);
    ASSERT_TRUE(view.creature_view.creature_spells.read_only);
    ASSERT_TRUE(view.inventory_view.creature_inventory.read_only);
    const auto spell_revision = view.creature_view.creature_spell_generation;
    const nw::NamedInspection classes{{local->handle(), "progression", 2}, {{"Ranks", "Scholar", "Ninety"}}};
    ASSERT_TRUE(build_readonly_class_presentations({&classes, 1}, {&view.creature_view.creature_class_presentation, 1}, error)) << error;
    const auto class_text = view.creature_view.creature_class_presentation.text;
    for (const auto surface : {ObjectWorkbenchSurface::variables, ObjectWorkbenchSurface::feats,
             ObjectWorkbenchSurface::spells, ObjectWorkbenchSurface::inventory, ObjectWorkbenchSurface::classes}) {
        ASSERT_NO_FATAL_FAILURE(select_surface(surface));
        EXPECT_EQ(view.object_details.text_view(view.object_details.rows.back().value), "Server value");
        EXPECT_EQ(view.creature_view.creature_spell_generation, spell_revision);
        EXPECT_EQ(view.creature_view.creature_class_presentation.text, class_text);
    }
    view.creature_view.creature_spell_query = "retained query";
    inspection.rows[0].value = "Replacement value";
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Updated title", view, workspace, error)) << error;
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::classes);
    EXPECT_EQ(view.creature_view.creature_class_presentation.text, class_text);
    EXPECT_EQ(view.creature_view.creature_spell_query, "retained query");
    EXPECT_EQ(view.creature_view.creature_spell_generation, spell_revision);
    ASSERT_NO_FATAL_FAILURE(render());
    EXPECT_NE(document->GetInnerRML().find("Ninety"), std::string::npos);
    ASSERT_NO_FATAL_FAILURE(select_surface(ObjectWorkbenchSurface::details));
    ASSERT_NO_FATAL_FAILURE(render());
    EXPECT_NE(document->GetInnerRML().find("Replacement value"), std::string::npos);
    EXPECT_EQ(document->GetInnerRML().find("Server value"), std::string::npos);
    EXPECT_EQ(view.object_title, "Updated title");
}

TEST_F(ClientExternalWorkbench, InvalidPublicationPreservesTheCompleteCurrentWorkbench)
{
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Valid title", view, workspace, error)) << error;
    ASSERT_NO_FATAL_FAILURE(select_surface(ObjectWorkbenchSurface::spells));
    const auto original = inspection;
    const auto text = view.object_details.text;
    const auto revision = view.creature_view.creature_spell_generation;
    const auto rejected = [&](std::span<const nw::ObjectInspection> input, std::string_view title) {
        EXPECT_FALSE(publish_object_workbench_inspections(input, title, view, workspace, error));
        EXPECT_FALSE(error.empty());
        EXPECT_TRUE(view.object_details.external);
        EXPECT_EQ(view.object_details.object, original.selection.object);
        EXPECT_EQ(view.object_details.text, text);
        EXPECT_EQ(view.object_title, "Valid title");
        EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::spells);
        EXPECT_EQ(view.creature_view.creature_spell_generation, revision);
    };
    const std::array too_many{inspection, inspection};
    rejected(too_many, "Other title");
    rejected({&inspection, 1}, std::string(1, char(0xff)));
    rejected({&inspection, 1}, std::string("A\0B", 3));
    rejected({&inspection, 1}, std::string(nw::object_inspection_text_limit + 1, 'x'));
    inspection.selection.surface = nw::ObjectInspectionSurface::creature_sheet;
    rejected({&inspection, 1}, "Other title");
    inspection = original;
    inspection.rows[0].group.clear();
    rejected({&inspection, 1}, "Other title");
    inspection = original;
    inspection.selection.object = nw::ObjectHandle{};
    rejected({&inspection, 1}, "Other title");
    inspection = original;
    workspace.read_only = false;
    rejected({&inspection, 1}, "Other title");
    workspace.read_only = true;
    workspace.open_tab("source", "Source", WorkspaceTabKind::resource);
    rejected({&inspection, 1}, "Other title");
}

TEST_F(ClientExternalWorkbench, ChangedOwnerTabAndExplicitReleaseResetOnlyOwnedPresentation)
{
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "First", view, workspace, error)) << error;
    ASSERT_NO_FATAL_FAILURE(select_surface(ObjectWorkbenchSurface::spells));
    view.creature_view.creature_spell_selection = CreatureSpellSelection{43, 5};
    auto revision = view.creature_view.creature_spell_generation;
    workspace.open_area_tab("second.caf.json", "Second");
    EXPECT_FALSE(active_object_matches_tab(view, workspace));
    EXPECT_FALSE(active_object_details_matches_tab(view, workspace));
    EXPECT_FALSE(object_workbench_target(view, workspace).matches_active_tab);
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Second", view, workspace, error)) << error;
    EXPECT_EQ(view.active_object_tab_id, workspace.active_tab_id());
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::details);
    EXPECT_FALSE(view.creature_view.creature_spell_selection);
    EXPECT_GT(view.creature_view.creature_spell_generation, revision);
    revision = view.creature_view.creature_spell_generation;
    ++inspection.selection.object.version;
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Third", view, workspace, error)) << error;
    EXPECT_GT(view.creature_view.creature_spell_generation, revision);
    EXPECT_EQ(view.creature_view.creature_spells.object, inspection.selection.object);
    workspace.read_only = false; // Disconnect may have already reset workspace policy.
    ASSERT_TRUE(publish_object_workbench_inspections({}, {}, view, workspace, error)) << error;
    EXPECT_FALSE(view.object_details.external);
    EXPECT_EQ(view.object_details.object, nw::ObjectHandle{});
    EXPECT_TRUE(view.object_title.empty());
    EXPECT_TRUE(view.object_resource.empty());
    EXPECT_TRUE(view.active_object_tab_id.empty());
    EXPECT_FALSE(view.creature_view.creature_spells.read_only);
    EXPECT_FALSE(view.inventory_view.creature_inventory.read_only);
    auto* local = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(local, nullptr);
    nw::kernel::runtime().init_object_propsets(local->handle());
    activate(local->handle());
    const auto native_text = view.object_details.text;
    ASSERT_TRUE(publish_object_workbench_inspections({}, {}, view, workspace, error)) << error;
    EXPECT_EQ(view.object_details.object, local->handle());
    EXPECT_EQ(view.object_details.text, native_text);
    workspace.read_only = true;
    inspection.selection.object = local->handle();
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "External", view, workspace, error)) << error;
    activate_object_workbench(view, local->handle(), workspace.active_tab_id());
    EXPECT_FALSE(view.object_details.external);
    EXPECT_TRUE(view.object_title.empty());
    EXPECT_EQ(view.object_details.text, native_text);
    EXPECT_FALSE(view.creature_view.creature_class_presentation.read_only);
    EXPECT_TRUE(refresh_object_workbench_snapshots(view, local->handle()));
}

TEST_F(ClientExternalWorkbench, ReceivedSourceRejectsCapturedNativeEditsAndOldDomEvents)
{
    auto* local = nw::kernel::objects().make<nw::Door>();
    ASSERT_NE(local, nullptr);
    nw::kernel::runtime().init_object_propsets(local->handle());
    workspace.read_only = false;
    activate(local->handle());
    const auto row = std::ranges::find_if(view.object_details.rows, [](const ObjectDetailsRow& candidate) {
        return candidate.kind == ObjectDetailsRowKind::value && candidate.editor == ObjectDetailsEditorKind::integer
            && candidate.edit_value < candidate.edit_max;
    });
    ASSERT_NE(row, view.object_details.rows.end());
    const auto index = static_cast<uint32_t>(row - view.object_details.rows.begin());
    const auto before = row->edit_value;
    document->SetInnerRML("<button id='step' class='object_details_integer_step' data-row='" + std::to_string(index)
        + "' data-current='" + std::to_string(before) + "' data-delta='1'>+</button>"
                                                        "<input id='field' class='object_details_integer' type='text' data-row='"
        + std::to_string(index) + "' data-current='" + std::to_string(before) + "' value='" + std::to_string(before + 1) + "'/>");
    auto click = capture_object_workbench_command_click(document->GetElementById("step"), view, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, ObjectWorkbenchCommandKind::integer_step);
    workspace.read_only = true;
    inspection.selection.object = local->handle();
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Server door", view, workspace, error)) << error;
    workspace.read_only = false; // Prove source protection independently of workspace policy.
    const auto epoch = object_mutation_state().epoch;
    EXPECT_FALSE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
    auto* field = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById("field"));
    ASSERT_NE(field, nullptr);
    context->Update();
    ASSERT_TRUE(field->Focus());
    SDL_KeyboardEvent key{};
    key.key = SDLK_RETURN;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::none);
    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    const auto remove = create_scope_exit([&] { context->RemoveEventListener("change", &listener, false); });
    field->DispatchEvent("change", {{Rml::String{"linebreak"}, Rml::Variant{true}}});
    ObjectDetailsSnapshot current;
    build_object_details(nw::kernel::runtime(), local->handle(), current);
    ASSERT_LT(index, current.rows.size());
    EXPECT_EQ(current.rows[index].edit_value, before);
    EXPECT_FALSE(current.external);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    EXPECT_FALSE(workspace.active_tab()->dirty);
    EXPECT_TRUE(shell.output_lines.empty());
}

TEST_F(ClientExternalWorkbench, ReceivedManagedListsSurviveNativeProducersAndUseExistingWidgets)
{
    ASSERT_TRUE(backend.initialize());
    auto& host = ui_v1_host();
    const std::array owners{nw::kernel::objects().make<nw::Store>()->handle(),
        nw::kernel::objects().make<nw::Encounter>()->handle(),
        nw::kernel::objects().make<nw::Sound>()->handle(), nw::kernel::objects().make<nw::Item>()->handle()};
    const std::array ids{"data.store.inventory", "data.encounter.spawns", "data.sound.resources", "item.properties.applied"};
    const std::array surfaces{ObjectWorkbenchSurface::store_inventory, ObjectWorkbenchSurface::spawns,
        ObjectWorkbenchSurface::sounds, ObjectWorkbenchSurface::item_properties};
    const std::array refreshers{"store_inventory_refresh", "encounter_spawns_refresh", "sound_resources_refresh", "refresh"};
    std::array<nw::ObjectListPage, 4> pages;
    for (size_t i = 0; i < pages.size(); ++i) {
        nw::kernel::runtime().init_object_propsets(owners[i]);
        ASSERT_TRUE(host.contains(ids[i])) << ids[i];
        auto& page = pages[i];
        page.selection = {.owner = owners[i], .surface = static_cast<nw::ObjectListSurface>(i + 1), .count = 2};
        page.total = 2;
        page.rows.resize(2);
        for (size_t j = 0; j < page.rows.size(); ++j) {
            auto& row = page.rows[j];
            row.cells[0] = "Received <row> " + std::to_string(j);
            if (i == 0) { row.member = nw::ObjectHandle{nw::ObjectID(40010 + j), nw::ObjectType::item, 3}; }
            if (i == 1) {
                row.cells[1] = "2.5";
                row.cells[2] = "1";
            }
            if (i == 3) { row.enabled_mask = 1; }
        }
    }
    std::array<ObjectListPresentation, 4> rows;
    ASSERT_TRUE(build_object_list_presentations(pages, rows, error)) << error;
    std::array<UiListPublication, 4> publications;
    for (size_t i = 0; i < rows.size(); ++i) {
        publications[i] = {ids[i], "Server entries", rows[i].items};
    }
    ASSERT_TRUE(host.publish_lists(publications, error)) << error;
    const auto object_count = nw::kernel::objects().object_count();
    const auto epoch = object_mutation_state().epoch;
    for (size_t i = 0; i < rows.size(); ++i) {
        SCOPED_TRACE(ids[i]);
        // Deliberately retain a colliding native script owner: native refresh
        // must not replace rows even before root script composition is migrated.
        bridge.publish_active_object(owners[i]);
        inspection.selection.object = owners[i];
        ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Server object", view, workspace, error)) << error;
        ASSERT_NO_FATAL_FAILURE(select_surface(surfaces[i]));
        ASSERT_NO_FATAL_FAILURE(render());
        const auto revision = host.window(ids[i], 200, 0)->revision;
        const auto refresh = bridge.invoke(i == 3 ? "toolset.item_editor" : "toolset.data_object_editor", refreshers[i], {});
        ASSERT_TRUE(refresh.ok) << refresh.message;
        EXPECT_EQ(host.window(ids[i], 200, 0)->revision, revision);
        ASSERT_TRUE(sync_managed_lists(document, host, view.managed_lists, true));
        context->Update();
        EXPECT_NE(document->GetInnerRML().find("Received &lt;row&gt; 0"), std::string::npos);
        if (surfaces[i] == ObjectWorkbenchSurface::item_properties) {
            for (const auto* id : {"item_property_add", "item_property_remove"}) {
                auto* button = document->GetElementById(id);
                ASSERT_NE(button, nullptr);
                EXPECT_TRUE(button->HasAttribute("disabled"));
                EXPECT_EQ(button->GetAttribute<Rml::String>("title", ""), "Read-only inspection");
            }
            EXPECT_EQ(document->QuerySelector(".item_property_edit_hint")->GetInnerRML(), "Read-only inspection");
            EXPECT_EQ(document->GetElementById("item_available_property_rows")->GetAttribute<Rml::String>("data-empty-text", ""),
                "Property assignment is unavailable in read-only inspection.");
        }
        Rml::ElementList elements;
        document->GetElementsByClassName(elements, "managed_list_row");
        const auto hit = std::ranges::find_if(elements, [&](const auto* element) {
            return element->template GetAttribute<Rml::String>("data-list-id", "") == ids[i];
        });
        ASSERT_NE(hit, elements.end());
        EXPECT_EQ((*hit)->GetAttribute<Rml::String>("data-list-generation", ""), std::to_string(host.generation()));
        EXPECT_EQ((*hit)->GetAttribute<Rml::String>("data-list-publication", ""), std::to_string(host.publication(ids[i])));
        if (surfaces[i] == ObjectWorkbenchSurface::spawns) {
            auto* checkbox = (*hit)->QuerySelector(".managed_list_checkbox");
            ASSERT_NE(checkbox, nullptr);
            const auto click = capture_object_workbench_click(checkbox, {}, view, workspace,
                backend.module_generation(), nw::kernel::resman().generation());
            ASSERT_TRUE(click);
            const auto* command_click = std::get_if<ObjectWorkbenchCommandClick>(&click->payload);
            ASSERT_NE(command_click, nullptr);
            EXPECT_EQ(command_click->list_generation, host.generation());
            EXPECT_EQ(command_click->list_publication, host.publication(ids[i]));
            ASSERT_TRUE(host.publish_lists({&publications[i], 1}, error)) << error;
            EXPECT_FALSE(capture_object_workbench_click(checkbox, {}, view, workspace,
                backend.module_generation(), nw::kernel::resman().generation()));
        }
        const auto activation = activate_smalls_list(document, *hit, bridge, nullptr, nullptr, shell, view.managed_lists);
        ASSERT_TRUE(activation.activated);
        ASSERT_TRUE(host.get_selected(ids[i]));
        EXPECT_EQ(host.get_selected(ids[i])->key, rows[i].items[0].key);
        EXPECT_FALSE(host.reorder_snapshot(ids[i]));
        EXPECT_TRUE(host.externally_owned(ids[i]));
        EXPECT_EQ(host.window(ids[i], 200, 0)->items[0].cells[0], "Received <row> 0");
        EXPECT_EQ(nw::kernel::objects().object_count(), object_count);
        EXPECT_EQ(object_mutation_state().epoch, epoch);
        EXPECT_EQ(workspace.undo_count(), 0u);
        EXPECT_FALSE(workspace.active_tab()->dirty);
    }
    EXPECT_TRUE(shell.output_lines.empty());
    const UiListEvent stale{.type = UiListEventType::activate,
        .selection = {.list_id = ids[3], .key = rows[3].items[0].key, .index = 0}};
    // Even a name retained before publication cannot bypass host dispatch.
    const auto blocked = bridge.call_ui_list_callback("missing_native.callback", stale);
    EXPECT_TRUE(blocked.ok);
    EXPECT_TRUE(blocked.message.empty());
    std::array<std::string_view, 4> release;
    std::ranges::copy(ids, release.begin());
    host.release_lists(release);
    const auto native = bridge.call_ui_list_callback("missing_native.callback", stale);
    EXPECT_FALSE(native.ok); // Proves the same call was actually suppressed above.
}

TEST_F(ClientExternalWorkbench, ReceivedAppearanceUsesExistingWidgetsWithoutNativeLookupOrMutation)
{
    ASSERT_TRUE(backend.initialize());
    auto& host = ui_v1_host();
    const std::array locals{nw::kernel::objects().make<nw::Creature>()->handle(),
        nw::kernel::objects().make<nw::Placeable>()->handle(), nw::kernel::objects().make<nw::Door>()->handle()};
    for (const auto local : locals) {
        for (const bool collision : {false, true}) {
            const auto owner = collision ? local : nw::ObjectHandle{nw::ObjectID{40002}, local.type, 7};
            SCOPED_TRACE(owner.to_ull());
            nw::kernel::runtime().init_object_propsets(local);
            bridge.publish_active_object(local);
            inspection.selection.object = owner;
            ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote object", view, workspace, error)) << error;
            ASSERT_NO_FATAL_FAILURE(select_surface(ObjectWorkbenchSurface::appearance));
            ASSERT_TRUE(view.appearance_view.external);
            ASSERT_NO_FATAL_FAILURE(render());
            EXPECT_EQ(document->GetInnerRML().find("Remote &lt;Shape&gt;"), std::string::npos);
            WorkbenchAppearance received{.object = owner};
            received.fields[0] = AppearanceFieldValue{17, "Remote <Shape>", "remote_model", "Server source", true};
            if (owner.type == nw::ObjectType::creature) {
                received.fields[1] = AppearanceFieldValue{21, "Remote wing", "wing_model", "", true};
                received.fields[2] = AppearanceFieldValue{22, "Remote tail", "tail_model", "", true};
                received.colors = {{0, 175, 0, "Remote skin"}, {3, 0, 1, "Remote hair"}};
                received.parts = {{1, 7, "Remote <Head>"}, {2, 9, "Remote Foot"}};
            }
            const auto count = nw::kernel::objects().object_count();
            const auto epoch = object_mutation_state().epoch;
            const auto target = object_workbench_target(view, workspace);
            ASSERT_TRUE(target.external);
            ASSERT_TRUE(publish_appearance_presentations({&received, 1}, view.appearance_view, target, error)) << error;
            const auto before = *view.appearance_view.received;
            received.fields[0]->name = "Caller replacement";
            rebuild_active_appearances(view.appearance_view, backend.module_generation() + 1, local);
            EXPECT_EQ(*view.appearance_view.received, before);
            ASSERT_NO_FATAL_FAILURE(render());
            EXPECT_NE(document->GetInnerRML().find("Remote &lt;Shape&gt;"), std::string::npos);
            EXPECT_NE(document->GetInnerRML().find("Server appearance is read-only"), std::string::npos);
            if (owner.type == nw::ObjectType::creature) {
                ASSERT_TRUE(sync_managed_lists(document, host, view.managed_lists, true));
                context->Update();
                EXPECT_TRUE(document->GetElementById("body_part_editor")->IsClassSet("active"));
                EXPECT_NE(document->GetInnerRML().find("Remote &lt;Head&gt;"), std::string::npos);
                EXPECT_NE(document->GetInnerRML().find("Remote skin"), std::string::npos);
                EXPECT_NE(document->GetInnerRML().find("mvpal_skin.png"), std::string::npos);
                EXPECT_NE(document->GetInnerRML().find("480 320 32 32"), std::string::npos);
                Rml::ElementList rows;
                document->GetElementsByClassName(rows, "managed_list_row");
                const auto part = std::ranges::find_if(rows, [](const auto* element) {
                    return element->template GetAttribute<Rml::String>("data-list-id", "") == "creature.appearance.body_parts";
                });
                ASSERT_NE(part, rows.end());
                EXPECT_TRUE(activate_smalls_list(document, *part, bridge, nullptr, nullptr, shell, view.managed_lists).activated);
                ASSERT_TRUE(host.get_selected("creature.appearance.body_parts"));
                EXPECT_EQ(host.get_selected("creature.appearance.body_parts")->key, "1");
                EXPECT_FALSE(cycle_managed_list_element(*part, host, 1));
                const auto publication = host.publication("creature.appearance.body_parts");
                ASSERT_TRUE(ensure_creature_body_part_lists(host));
                EXPECT_EQ(std::ranges::count(host.refresh_callbacks(), "toolset.creature_editor.refresh"), 1);
                EXPECT_TRUE(backend.execute_command("toolset.creature.body_parts.refresh", {}, command).ok());
                EXPECT_EQ(host.publication("creature.appearance.body_parts"), publication);
                EXPECT_FALSE(host.window("creature.appearance.body_part_options", 200, 0)->visible);
                EXPECT_FALSE(host.reorder_snapshot("creature.appearance.body_parts"));
            } else {
                EXPECT_NE(document->GetInnerRML().find("remote_model"), std::string::npos);
                const auto id = owner.type == nw::ObjectType::door ? "door_appearance_next" : "placeable_appearance_next";
                ASSERT_NE(document->GetElementById(id), nullptr);
                EXPECT_TRUE(document->GetElementById(id)->HasAttribute("disabled"));
            }
            auto* field = document->QuerySelector(".appearance_catalog_field");
            ASSERT_NE(field, nullptr);
            auto click = capture_object_workbench_click(field, {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
            ASSERT_TRUE(click);
            EXPECT_FALSE(apply_object_workbench_click(*click, document, view, workspace, backend, shell, command).refresh_content);
            EXPECT_FALSE(open_color_editor(view.appearance_view, owner, 0));
            EXPECT_FALSE(commit_active_appearance_selection(view.appearance_view, backend, shell, command, 18));
            SDL_KeyboardEvent key{};
            key.key = SDLK_RETURN;
            EXPECT_EQ(handle_appearance_selector_key(key, context, document, view.appearance_view, target,
                          nw::kernel::resman().generation(), backend, shell, command),
                AppearanceSelectorKeyEffect::none);
            EXPECT_EQ(nw::kernel::objects().object_count(), count);
            EXPECT_EQ(object_mutation_state().epoch, epoch);
            EXPECT_EQ(workspace.undo_count(), 0u);
            EXPECT_FALSE(workspace.active_tab()->dirty);
            EXPECT_TRUE(shell.output_lines.empty());
            ASSERT_TRUE(publish_object_workbench_inspections({}, "", view, workspace, error)) << error;
            EXPECT_FALSE(view.appearance_view.external);
            EXPECT_FALSE(view.appearance_view.received);
            EXPECT_FALSE(host.externally_owned("creature.appearance.body_parts"));
        }
    }
}

TEST_F(ClientExternalWorkbench, AppearanceFailureIsVisibleEscapedAndClearsOnSuccessfulReplacement)
{
    ASSERT_TRUE(backend.initialize());
    const auto count = nw::kernel::objects().object_count();
    const auto epoch = object_mutation_state().epoch;
    for (const auto type : {nw::ObjectType::creature, nw::ObjectType::door, nw::ObjectType::placeable}) {
        inspection.selection.object = nw::ObjectHandle{nw::ObjectID{40002}, type, 3};
        ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote", view, workspace, error)) << error;
        ASSERT_NO_FATAL_FAILURE(select_surface(ObjectWorkbenchSurface::appearance));
        const auto target = object_workbench_target(view, workspace);
        ASSERT_TRUE(publish_appearance_presentations({}, view.appearance_view, target, error)) << error;
        ASSERT_NO_FATAL_FAILURE(render());
        EXPECT_NE(document->GetInnerRML().find("Loading appearance..."), std::string::npos);
        release_appearance_presentations(view.appearance_view);
        view.appearance_view.appearance_diagnostic = "Rejected <appearance> & unavailable";
        ASSERT_NO_FATAL_FAILURE(render());
        EXPECT_EQ(document->GetInnerRML().find("Loading appearance..."), std::string::npos);
        EXPECT_NE(document->GetInnerRML().find("Rejected &lt;appearance&gt; &amp; unavailable"), std::string::npos);
        EXPECT_NE(document->GetInnerRML().find("Server appearance is read-only"), std::string::npos);
        EXPECT_TRUE(view.appearance_view.external);
        WorkbenchAppearance received{.object = target.object};
        received.fields[0] = AppearanceFieldValue{17, "Restored appearance", "model", "", true};
        ASSERT_TRUE(publish_appearance_presentations({&received, 1}, view.appearance_view, target, error)) << error;
        ASSERT_NO_FATAL_FAILURE(render());
        EXPECT_TRUE(view.appearance_view.appearance_diagnostic.empty());
        EXPECT_EQ(document->GetInnerRML().find("Rejected"), std::string::npos);
        EXPECT_NE(document->GetInnerRML().find("Restored appearance"), std::string::npos);
    }
    EXPECT_EQ(nw::kernel::objects().object_count(), count);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    EXPECT_FALSE(workspace.active_tab()->dirty);
}

TEST_F(ClientExternalWorkbench, AppearancePublicationRejectsStaleOrInvalidDataAndProtectsNewerLists)
{
    ASSERT_TRUE(backend.initialize());
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote", view, workspace, error)) << error;
    ASSERT_NO_FATAL_FAILURE(select_surface(ObjectWorkbenchSurface::appearance));
    auto target = object_workbench_target(view, workspace);
    WorkbenchAppearance received{.object = target.object};
    received.fields[0] = AppearanceFieldValue{17, "Retained", "model", "", true};
    received.parts = {{1, 7, "Head"}};
    ASSERT_TRUE(publish_appearance_presentations({&received, 1}, view.appearance_view, target, error)) << error;
    const auto original = received;
    const auto publication = view.appearance_view.parts_publication;
    auto& host = ui_v1_host();
    for (int i = 0; i < 5; ++i) {
        auto stale = target;
        received = original;
        if (i == 0) { received.parts[0].value = 256; }
        if (i == 1) { received.fields[0].reset(); }
        if (i == 2) { stale.external = false; }
        if (i == 3) { stale.matches_active_tab = false; }
        if (i == 4) { stale.object = nw::ObjectHandle{nw::ObjectID{40003}, nw::ObjectType::creature, 7}; }
        EXPECT_FALSE(publish_appearance_presentations({&received, 1}, view.appearance_view, stale, error));
        EXPECT_EQ(*view.appearance_view.received, original);
        EXPECT_EQ(host.publication("creature.appearance.body_parts"), publication);
    }
    const std::array rows{UiListItem{.key = "new", .cells = {"New publisher"}}};
    const UiListPublication replacement{"creature.appearance.body_parts", "Newer", rows, true};
    ASSERT_TRUE(host.publish_lists({&replacement, 1}, error)) << error;
    EXPECT_FALSE(publish_appearance_presentations({&original, 1}, view.appearance_view, target, error));
    clear_active_appearances(view.appearance_view);
    EXPECT_TRUE(host.externally_owned("creature.appearance.body_parts"));
    EXPECT_EQ(host.window("creature.appearance.body_parts", 200, 0)->items[0].cells[0], "New publisher");
    EXPECT_TRUE(host.window("creature.appearance.body_parts", 200, 0)->visible);
    const std::string_view release = "creature.appearance.body_parts";
    host.release_lists({&release, 1});
}

TEST_F(ClientExternalWorkbench, AppearanceBodyListsClearOnOwnerReplacementAndFixedModelsHideThem)
{
    ASSERT_TRUE(backend.initialize());
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote", view, workspace, error)) << error;
    ASSERT_NO_FATAL_FAILURE(select_surface(ObjectWorkbenchSurface::appearance));
    const auto target = object_workbench_target(view, workspace);
    WorkbenchAppearance received{.object = target.object};
    received.fields[0] = AppearanceFieldValue{17, "Body", "model", "", true};
    received.parts = {{1, 2, "Head"}};
    ASSERT_TRUE(publish_appearance_presentations({&received, 1}, view.appearance_view, target, error)) << error;
    auto& host = ui_v1_host();
    ASSERT_TRUE(host.window("creature.appearance.body_parts", 200, 0)->visible);
    received.parts.clear();
    ASSERT_TRUE(publish_appearance_presentations({&received, 1}, view.appearance_view, target, error)) << error;
    EXPECT_FALSE(host.window("creature.appearance.body_parts", 200, 0)->visible);
    EXPECT_TRUE(host.window("creature.appearance.body_parts", 200, 0)->items.empty());
    inspection.selection.object = nw::ObjectHandle{nw::ObjectID{40009}, nw::ObjectType::creature, 7};
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Replacement", view, workspace, error)) << error;
    EXPECT_FALSE(view.appearance_view.received);
    EXPECT_TRUE(view.appearance_view.external);
    EXPECT_EQ(view.appearance_view.appearance_object, inspection.selection.object);
    EXPECT_FALSE(host.externally_owned("creature.appearance.body_parts"));
    EXPECT_FALSE(host.window("creature.appearance.body_parts", 200, 0)->visible);
}

TEST_F(ClientExternalWorkbench, ExternalAppearanceRejectsCapturedNativeActionsEvenWithoutWorkspaceReadOnly)
{
    ASSERT_NE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
    auto* creature = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    workspace.read_only = false;
    activate(creature->handle());
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    rebuild_active_appearances(view.appearance_view, backend.module_generation(), creature->handle());
    const auto native_target = object_workbench_target(view, workspace);
    const auto colors = creature_color_editor_rows(nw::kernel::runtime(), creature->handle());
    ASSERT_FALSE(colors.empty());
    document->SetInnerRML("<div id='appearance' class='appearance_catalog_field' data-field='appearance'></div>"
                          "<div id='color' class='creature_color_field' data-color='"
        + std::to_string(colors[0].color) + "'></div>");
    auto appearance = capture_appearance_catalog_click(document->GetElementById("appearance"), view.appearance_view,
        native_target, workspace, backend.module_generation(), nw::kernel::resman().generation());
    auto color = capture_color_editor_click(document->GetElementById("color"), {}, view.appearance_view,
        native_target, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(appearance);
    ASSERT_TRUE(color);
    ASSERT_EQ(appearance->kind, AppearanceCatalogClickKind::open);
    ASSERT_EQ(color->kind, ColorEditorClickKind::field);
    workspace.read_only = true;
    inspection.selection.object = creature->handle();
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote", view, workspace, error)) << error;
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    workspace.read_only = false;
    const auto target = object_workbench_target(view, workspace);
    const auto epoch = object_mutation_state().epoch;
    EXPECT_FALSE(apply_color_editor_click(*color, view.appearance_view, target, workspace, backend, shell, command));
    EXPECT_EQ(apply_appearance_catalog_click(*appearance, view.appearance_view, target, workspace, backend, shell, command), AppearanceCatalogClickEffect::none);
    EXPECT_FALSE(view.appearance_view.appearance_selector_open);
    EXPECT_EQ(view.appearance_view.color_editor_channel, -1);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    EXPECT_TRUE(shell.output_lines.empty());
}

class ClientReceivedTextPanel : public ClientExternalWorkbench {
protected:
    void check_connected_sound_choice(bool placed);
    void check_connected_appearance(nw::ObjectType type);
    void publish()
    {
        ObjectDetailsSnapshot snapshot;
        ASSERT_TRUE(build_inspection_details({&inspection, 1}, {&snapshot, 1}, error)) << error;
        snapshot.rows[1].authored_field = 700;
        snapshot.rows[1].editor = ObjectDetailsEditorKind::locstring;
        ASSERT_TRUE(publish_object_workbench_details(std::move(snapshot), "Server title", view, workspace, error)) << error;
    }
    void publish_choices()
    {
        ASSERT_NO_FATAL_FAILURE(publish());
        auto& row = view.object_details.rows[1];
        row.editor = ObjectDetailsEditorKind::integer_choice;
        row.authored_field = 0;
        row.authored_choice_source = 9;
        row.authored_choice_property = 3;
        row.edit_value = 0;
        ASSERT_NO_FATAL_FAILURE(render());
    }
    void receive_choices()
    {
        WorkbenchIntegerChoices choices;
        choices.selection = {view.object_details.object, 9, 3};
        choices.options = {{0, "First option", 0, 2}, {1, "Second <option>", 2, 2}};
        choices.rows = {{{view.object_details.object, 4, 2}, 0, 0},
            {{view.object_details.object, 4, 3}, 0, 0},
            {{view.object_details.object, 4, 2}, 0, 1},
            {{view.object_details.object, 4, 3}, 0, 1}};
        view.object_details_choices = std::move(choices);
        view.object_details_choices_publication = view.object_details_publication;
        view.object_details_choices_diagnostic.clear();
        ASSERT_TRUE(sync_object_details_combobox(document, view, workspace, true));
        context->Update();
    }
    void open()
    {
        ASSERT_NO_FATAL_FAILURE(render());
        auto* button = document->QuerySelector(".object_workbench_surface_button[data-surface='locstring']");
        ASSERT_NE(button, nullptr);
        auto click = capture_object_workbench_click(button, {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
        ASSERT_TRUE(click);
        auto effect = apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
        ASSERT_TRUE(effect.refresh_content);
        ASSERT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::locstring);
        ASSERT_NO_FATAL_FAILURE(render());
    }
    void receive(std::string text = "Remote <inline>", bool present = true)
    {
        const auto selected = selected_object_workbench_text(view);
        ASSERT_TRUE(selected);
        view.locstring_received = WorkbenchTextValue{*selected, 2, std::move(text), "Remote <resolved>", present};
        view.locstring_publication = view.object_details_publication;
        view.locstring_choose_source = false;
        view.locstring_diagnostic.clear();
        view.locstring_panel_rendered = false;
        ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
        context->Update();
    }
    Rml::ElementFormControl* field(const char* name)
    {
        return rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById(name));
    }
};

void ClientReceivedTextPanel::check_connected_appearance(nw::ObjectType type)
{
    using namespace nw;
    using namespace nw::server;
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;
    ObjectBase* fixture = type == ObjectType::creature ? static_cast<ObjectBase*>(kernel::objects().load_file<Creature>("test_data/user/development/test_creature.utc"))
        : type == ObjectType::door                     ? static_cast<ObjectBase*>(kernel::objects().load_file<Door>("test_data/user/development/door_ttr_002.utd"))
                                                       : static_cast<ObjectBase*>(kernel::objects().load_file<Placeable>("test_data/user/development/arrowcorpse001.utp"));
    ASSERT_NE(fixture, nullptr);
    nlohmann::json original;
    ASSERT_TRUE(object_to_component_propset_json(fixture, original, &kernel::runtime(), SerializationProfile::blueprint));
    const auto schema = type == ObjectType::creature ? "nwn1.propsets.CreatureAppearance"
        : type == ObjectType::door                   ? "nwn1.propsets.DoorState"
                                                     : "nwn1.propsets.PlaceableState";
    auto& appearance = original[schema];
    if (type == ObjectType::creature) {
        appearance["appearance"] = 23;
        for (auto& [name, value] : appearance.items()) {
            if (name.starts_with("body_part_")) { value = 0; }
        }
        ASSERT_TRUE(object_from_component_propset_json(fixture, original, &kernel::runtime(), SerializationProfile::blueprint));
    }
    const int32_t initial = type == ObjectType::door && appearance["appearance"] == 0
        ? int32_t(appearance["generic_type"])
        : int32_t(appearance["appearance"]);
    const int32_t desired_id = type == ObjectType::creature ? 6 : initial == 1 ? 2
                                                                               : 1;
    auto object = smalls::Value::make_object(fixture->handle());
    object.type_id = kernel::runtime().object_subtype_for_tag(type);
    const auto native = type == ObjectType::door
        ? kernel::runtime().execute_script("nwn1.doors", "set_appearance", {object, smalls::Value::make_int(0), smalls::Value::make_int(desired_id)})
        : kernel::runtime().execute_script(type == ObjectType::creature ? "nwn1.creature" : "nwn1.placeables", "set_appearance", {object, smalls::Value::make_int(desired_id)});
    ASSERT_TRUE(native.ok()) << native.error_message;
    ASSERT_TRUE(native.value.data.bval);
    nlohmann::json desired;
    ASSERT_TRUE(object_to_component_propset_json(fixture, desired, &kernel::runtime(), SerializationProfile::blueprint));
    kernel::objects().destroy(fixture->handle());
    const auto suffix = type == ObjectType::creature ? "appearance_choice.utc.json" : type == ObjectType::door ? "appearance_choice.utd.json"
                                                                                                               : "appearance_choice.utp.json";
    const auto path = project / "shared" / suffix;
    {
        std::ofstream file{path};
        file << original.dump();
    }
    const auto disconnect = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"appearance", path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_TRUE(backend.initialize());
    auto& session = backend.server_session();
    auto* views = backend.server_views();
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(views && authoring);
    BrowserAppearances demand;
    BrowserAreaPresentation presentation;
    render::viewer::PreviewRenderResources cpu{nullptr};
    render::viewer::ViewerSession viewport{cpu};
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (authoring->integer_edit) {
                const bool current = current_browser_appearance_edits(*authoring->integer_edit, demand, view, workspace);
                if (!advance_browser_integer_candidates(session, *views, *authoring, current, now(), error)
                    || !advance_browser_integer_edits(*authoring, current, now(), error)) {
                    ADD_FAILURE() << error;
                    return false;
                }
            }
            if (ready()) { return true; }
            if (session.phase == BrowserPhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ADD_FAILURE() << session.diagnostic << " / " << views->diagnostic << " / " << authoring->diagnostic << " / " << demand.diagnostic;
        return false;
    };
    const auto row = [&](uint64_t request) -> BrowserView* {
        const auto found = std::ranges::find(views->rows, request, &BrowserView::request);
        return found == views->rows.end() ? nullptr : &*found;
    };
    ASSERT_TRUE(await([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; }));
    const auto manifest_request = backend.server_metadata().requests[0];
    const auto rules_request = backend.server_metadata().requests[1];
    const auto* manifest = browser_information(*views, manifest_request);
    ASSERT_NE(manifest, nullptr);
    ASSERT_TRUE(begin_browser_authoring(*authoring, manifest->world, manifest->generation, now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; }));
    const auto entry = std::ranges::find_if(session.catalog, [&](const auto& value) { return value.path.ends_with(suffix); });
    ASSERT_NE(entry, session.catalog.end());
    workspace.open_or_replace_tab("appearance_choice", "Appearance", WorkspaceTabKind::preview, entry->path);
    command.active_tab_id = workspace.active_tab_id();
    std::vector<WorkbenchAppearanceBinding> bindings;
    ASSERT_TRUE(load_workbench_appearance_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    uint64_t root = 0;
    ObjectHandle owner{};
    const auto show = [&] {
        if (!cancel_browser_appearances(session, *views, view, now(), demand, error)) { return false; }
        if (root) {
            if (!close_browser_views(*views, {&root, 1}, now(), error)
                || !await([&] { return !row(root) || row(root)->phase == BrowserViewPhase::empty; })) { return false; }
        }
        presentation = {};
        if (!open_browser_object(session, *views, entry->id, now(), root, error)
            || !await([&] { return row(root) && row(root)->phase == BrowserViewPhase::ready; })
            || !install_browser_views(*views, {&root, 1}, now(), error)
            || !await([&] { return row(root) && row(root)->phase == BrowserViewPhase::live; })
            || !install_browser_object_presentation(session, *views, root, presentation, now(), error)) { return false; }
        const auto selected = std::get<ObjectViewSnapshot>(row(root)->snapshot).object;
        if (owner != ObjectHandle{} && owner != selected) { return false; }
        owner = selected;
        const ObjectInspection details{{owner}, {{"Identity", "Name", "Appearance fixture"}}};
        if (!publish_object_workbench_inspections({&details, 1}, "Appearance", view, workspace, error)) { return false; }
        view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
        if (!begin_browser_appearances(session, *views, viewport, presentation, view, workspace,
                manifest_request, rules_request, bindings, now(), demand, error)) { return false; }
        return await([&] {
            return advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand)
                == BrowserAppearancesPhase::installed;
        });
    };
    ASSERT_TRUE(show()) << error;
    ASSERT_TRUE(view.appearance_view.received);
    ASSERT_TRUE(view.appearance_view.received->fields[0]);
    EXPECT_EQ(view.appearance_view.received->fields[0]->value, initial);
    backend.bind_server_appearances([&](const CommandInvocation& invocation, CommandContext& edit_context) {
        return submit_browser_appearance_commands(demand, view, workspace, backend, invocation, edit_context, now());
    });
    const auto unbind = create_scope_exit([&] { backend.bind_server_appearances({}); });
    const auto epoch = object_mutation_state().epoch;
    ASSERT_NO_FATAL_FAILURE(render());
    auto& appearance_view = view.appearance_view;
    const auto target = [&] { return object_workbench_target(view, workspace); };
    if (type != ObjectType::creature) {
        ASSERT_TRUE(await([&] {
            advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand);
            return active_appearance_catalog(appearance_view).status == AppearanceCatalogStatus::ready;
        }));
        EXPECT_FALSE(appearance_view.appearance_selector_open);
        if (type == ObjectType::placeable) {
            EXPECT_GT(active_appearance_catalog(appearance_view).rows.size(), 16384u);
            EXPECT_GT(demand.options_after, 16384);
        }
        ASSERT_NO_FATAL_FAILURE(render());
        const auto prefix = type == ObjectType::door ? "door" : "placeable";
        auto* next = document->GetElementById(std::string{prefix} + "_appearance_next");
        ASSERT_NE(next, nullptr);
        EXPECT_FALSE(next->HasAttribute("disabled"));
        const auto cycle = capture_appearance_catalog_click(next, appearance_view, target(), workspace,
            backend.module_generation(), kernel::resman().generation());
        ASSERT_TRUE(cycle);
        EXPECT_EQ(cycle->kind, AppearanceCatalogClickKind::next);
    }
    auto* field = document->QuerySelector(".appearance_catalog_field[data-field='appearance']");
    ASSERT_NE(field, nullptr);
    EXPECT_FALSE(field->HasAttribute("disabled"));
    auto click = capture_appearance_catalog_click(field, appearance_view, target(), workspace,
        backend.module_generation(), kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(apply_appearance_catalog_click(*click, appearance_view, target(), workspace, backend, shell, command), AppearanceCatalogClickEffect::opened);
    if (type == ObjectType::creature) {
        ASSERT_TRUE(await([&] {
            advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand);
            return demand.options_request != 0;
        }));
        const auto cancelled = demand.options_request;
        ASSERT_TRUE(close_appearance_selector_for_escape(appearance_view, target(), backend.module_generation()));
        advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand);
        ASSERT_TRUE(await([&] { return !row(cancelled) || row(cancelled)->phase == BrowserViewPhase::empty; }));
        EXPECT_EQ(demand.options_request, 0u);
        EXPECT_EQ(active_appearance_catalog(appearance_view).status, AppearanceCatalogStatus::empty);
        EXPECT_FALSE(authoring->integer_edit);
        click = capture_appearance_catalog_click(field, appearance_view, target(), workspace,
            backend.module_generation(), kernel::resman().generation());
        ASSERT_TRUE(click);
        ASSERT_EQ(apply_appearance_catalog_click(*click, appearance_view, target(), workspace, backend, shell, command), AppearanceCatalogClickEffect::opened);
    }
    ASSERT_TRUE(await([&] {
        advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand);
        return active_appearance_catalog(appearance_view).status == AppearanceCatalogStatus::ready;
    }));
    const auto* option = find_appearance_catalog_row(active_appearance_catalog(appearance_view), desired_id);
    ASSERT_NE(option, nullptr);
    appearance_view.appearance_query = option->name;
    rebuild_active_appearances(appearance_view, backend.module_generation(), owner);
    ASSERT_NO_FATAL_FAILURE(render());
    ASSERT_TRUE(sync_appearance_window(document, appearance_view, target(), true));
    auto* selected_option = document->QuerySelector("#appearance_rows [data-key='" + std::to_string(desired_id) + "']");
    ASSERT_NE(selected_option, nullptr);
    click = capture_appearance_catalog_click(selected_option, appearance_view, target(), workspace,
        backend.module_generation(), kernel::resman().generation());
    ASSERT_TRUE(click);
    auto stale = *click;
    --stale.publication;
    EXPECT_EQ(apply_appearance_catalog_click(stale, appearance_view, target(), workspace, backend, shell, command), AppearanceCatalogClickEffect::none);
    EXPECT_FALSE(authoring->integer_edit);
    if (type == ObjectType::creature) {
        ASSERT_EQ(apply_appearance_catalog_click(*click, appearance_view, target(), workspace, backend, shell, command), AppearanceCatalogClickEffect::refresh);
    } else {
        const auto& catalog = active_appearance_catalog(appearance_view);
        const auto matched = std::ranges::find_if(appearance_view.appearance_matches, [&](uint32_t index) { return catalog.rows[index].id == desired_id; });
        ASSERT_NE(matched, appearance_view.appearance_matches.end());
        appearance_view.appearance_list.set_selected(int(matched - appearance_view.appearance_matches.begin()));
        auto* search = document->GetElementById("appearance_search");
        ASSERT_NE(search, nullptr);
        search->Focus();
        SDL_KeyboardEvent key{};
        key.key = SDLK_RETURN;
        EXPECT_EQ(handle_appearance_selector_key(key, context, document, appearance_view, target(),
                      kernel::resman().generation(), backend, shell, command),
            AppearanceSelectorKeyEffect::content_changed);
    }
    EXPECT_FALSE(appearance_view.appearance_selector_open);
    ASSERT_TRUE(authoring->integer_edit && authoring->integer_edit->candidate);
    EXPECT_TRUE(authoring->integer_edit->rows.empty());
    EXPECT_TRUE(demand.subscription_released);
    const auto committed = [&] { return !authoring->integer_edit && authoring->outcome && !authoring->pending && !authoring->acknowledgment; };
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(show()) << error;
    EXPECT_EQ(view.appearance_view.received->fields[0]->value, desired_id);
    for (const bool redo : {false, true}) {
        ASSERT_TRUE(submit_browser_history(*authoring, redo, now(), error)) << error;
        ASSERT_TRUE(await(committed));
        ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        ASSERT_TRUE(show()) << error;
        EXPECT_EQ(view.appearance_view.received->fields[0]->value, redo ? desired_id : initial);
    }
    if (type != ObjectType::creature) {
        ASSERT_TRUE(await([&] {
            advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand);
            return active_appearance_catalog(appearance_view).status == AppearanceCatalogStatus::ready;
        }));
        ASSERT_NO_FATAL_FAILURE(render());
        const auto prefix = type == ObjectType::door ? "door" : "placeable";
        auto* next = document->GetElementById(std::string{prefix} + "_appearance_next");
        ASSERT_NE(next, nullptr);
        click = capture_appearance_catalog_click(next, appearance_view, target(), workspace,
            backend.module_generation(), kernel::resman().generation());
        ASSERT_TRUE(click);
        ASSERT_EQ(click->kind, AppearanceCatalogClickKind::next);
        const auto adjacent = click->selected;
        EXPECT_NE(adjacent, desired_id);
        ASSERT_EQ(apply_appearance_catalog_click(*click, appearance_view, target(), workspace, backend, shell, command), AppearanceCatalogClickEffect::refresh);
        ASSERT_TRUE(await(committed));
        ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        ASSERT_TRUE(show()) << error;
        EXPECT_EQ(view.appearance_view.received->fields[0]->value, adjacent);
        ASSERT_TRUE(submit_browser_history(*authoring, false, now(), error)) << error;
        ASSERT_TRUE(await(committed));
        ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        ASSERT_TRUE(show()) << error;
        EXPECT_EQ(view.appearance_view.received->fields[0]->value, desired_id);
    }
    if (type == ObjectType::creature) {
        ASSERT_TRUE(appearance_view.received);
        ASSERT_EQ(appearance_view.received->colors.size(), 4u);
        const auto before_color = appearance_view.received->colors[0].value;
        const int32_t after_color = (before_color + 17) % (kPltPaletteColumns * kPltPaletteRows);
        ASSERT_NO_FATAL_FAILURE(render());
        auto* color_field = document->QuerySelector(".creature_color_field[data-color='0']");
        ASSERT_NE(color_field, nullptr);
        EXPECT_FALSE(color_field->HasAttribute("disabled"));
        auto color_click = capture_color_editor_click(color_field, {}, appearance_view, target(), workspace,
            backend.module_generation(), kernel::resman().generation());
        ASSERT_TRUE(color_click);
        ASSERT_TRUE(apply_color_editor_click(*color_click, appearance_view, target(), workspace, backend, shell, command));
        ASSERT_NO_FATAL_FAILURE(render());
        auto* palette = document->GetElementById("creature_color_palette");
        ASSERT_NE(palette, nullptr);
        ASSERT_GT(palette->GetClientWidth(), 0);
        ASSERT_GT(palette->GetClientHeight(), 0);
        const Rml::Vector2f point{
            palette->GetAbsoluteLeft() + palette->GetClientLeft() + palette->GetClientWidth() * ((static_cast<float>(after_color % kPltPaletteColumns) + 0.5f) / kPltPaletteColumns),
            palette->GetAbsoluteTop() + palette->GetClientTop() + palette->GetClientHeight() * ((static_cast<float>(after_color / kPltPaletteColumns) + 0.5f) / kPltPaletteRows)};
        color_click = capture_color_editor_click(palette, point, appearance_view, target(), workspace,
            backend.module_generation(), kernel::resman().generation());
        ASSERT_TRUE(color_click);
        ASSERT_EQ(color_click->kind, ColorEditorClickKind::select);
        auto stale_color = *color_click;
        --stale_color.publication;
        EXPECT_FALSE(apply_color_editor_click(stale_color, appearance_view, target(), workspace, backend, shell, command));
        EXPECT_FALSE(authoring->integer_edit);
        ASSERT_TRUE(apply_color_editor_click(*color_click, appearance_view, target(), workspace, backend, shell, command));
        ASSERT_TRUE(authoring->integer_edit && authoring->integer_edit->candidate);
        ASSERT_TRUE(await(committed));
        ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        ASSERT_TRUE(show()) << error;
        EXPECT_EQ(appearance_view.received->colors[0].value, after_color);
        for (const bool redo : {false, true}) {
            ASSERT_TRUE(submit_browser_history(*authoring, redo, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
            ASSERT_TRUE(show()) << error;
            EXPECT_EQ(appearance_view.received->colors[0].value, redo ? after_color : before_color);
        }
        desired[schema]["color_hair"] = after_color;
        // Switch from an in-flight wing page to tails, without publishing the
        // old reply into the newly selected field.
        ASSERT_NO_FATAL_FAILURE(render());
        auto* wings_field = document->QuerySelector(".appearance_catalog_field[data-field='wings']");
        ASSERT_NE(wings_field, nullptr);
        click = capture_appearance_catalog_click(wings_field, appearance_view, target(), workspace,
            backend.module_generation(), kernel::resman().generation());
        ASSERT_TRUE(click);
        ASSERT_EQ(apply_appearance_catalog_click(*click, appearance_view, target(), workspace, backend, shell, command), AppearanceCatalogClickEffect::opened);
        ASSERT_TRUE(await([&] {
            advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand);
            return demand.options_request != 0;
        }));
        const auto cancelled_wings = demand.options_request;
        ASSERT_TRUE(close_appearance_selector_for_escape(appearance_view, target(), backend.module_generation()));
        ASSERT_NO_FATAL_FAILURE(render());
        auto* tail_field = document->QuerySelector(".appearance_catalog_field[data-field='tail']");
        ASSERT_NE(tail_field, nullptr);
        click = capture_appearance_catalog_click(tail_field, appearance_view, target(), workspace,
            backend.module_generation(), kernel::resman().generation());
        ASSERT_TRUE(click);
        ASSERT_EQ(apply_appearance_catalog_click(*click, appearance_view, target(), workspace, backend, shell, command), AppearanceCatalogClickEffect::opened);
        ASSERT_TRUE(await([&] {
            advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand);
            return demand.phase == BrowserAppearancesPhase::failed || demand.phase == BrowserAppearancesPhase::reset_required
                || (active_appearance_catalog(appearance_view).status == AppearanceCatalogStatus::ready
                    && (!row(cancelled_wings) || row(cancelled_wings)->phase == BrowserViewPhase::empty));
        }));
        ASSERT_EQ(demand.phase, BrowserAppearancesPhase::installed) << demand.diagnostic;
        EXPECT_EQ(active_appearance_catalog(appearance_view).kind, AppearanceCatalogKind::tail);
        EXPECT_EQ(appearance_view.wing_appearance_catalog.status, AppearanceCatalogStatus::empty);
        ASSERT_TRUE(close_appearance_selector_for_escape(appearance_view, target(), backend.module_generation()));
        for (const auto accessory : {AppearanceEditorField::wings, AppearanceEditorField::tail}) {
            const auto name = accessory == AppearanceEditorField::wings ? "wings" : "tail";
            ASSERT_TRUE(appearance_view.received->fields[size_t(accessory)]);
            const auto before_accessory = appearance_view.received->fields[size_t(accessory)]->value;
            int32_t desired_accessory = -1;
            for (const bool none : {false, true}) {
                ASSERT_NO_FATAL_FAILURE(render());
                auto* accessory_field = document->QuerySelector(std::string{".appearance_catalog_field[data-field='"} + name + "']");
                ASSERT_NE(accessory_field, nullptr);
                EXPECT_FALSE(accessory_field->HasAttribute("disabled"));
                click = capture_appearance_catalog_click(accessory_field, appearance_view, target(), workspace,
                    backend.module_generation(), kernel::resman().generation());
                ASSERT_TRUE(click);
                ASSERT_EQ(apply_appearance_catalog_click(*click, appearance_view, target(), workspace, backend, shell, command), AppearanceCatalogClickEffect::opened);
                ASSERT_TRUE(await([&] {
                    advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand);
                    return demand.phase == BrowserAppearancesPhase::failed || demand.phase == BrowserAppearancesPhase::reset_required
                        || active_appearance_catalog(appearance_view).status == AppearanceCatalogStatus::ready;
                }));
                ASSERT_EQ(demand.phase, BrowserAppearancesPhase::installed) << demand.diagnostic;
                const auto& options = active_appearance_catalog(appearance_view);
                EXPECT_EQ(options.kind, accessory == AppearanceEditorField::wings ? AppearanceCatalogKind::wing : AppearanceCatalogKind::tail);
                ASSERT_NE(find_appearance_catalog_row(options, 0), nullptr);
                if (!none) {
                    const auto alternative = std::ranges::find_if(options.rows, [&](const auto& option_row) { return option_row.id != 0 && option_row.id != before_accessory; });
                    ASSERT_NE(alternative, options.rows.end());
                    desired_accessory = alternative->id;
                }
                const int32_t selected_id = none ? 0 : desired_accessory;
                appearance_view.appearance_query = find_appearance_catalog_row(options, selected_id)->name;
                rebuild_active_appearances(appearance_view, backend.module_generation(), owner);
                ASSERT_NO_FATAL_FAILURE(render());
                ASSERT_TRUE(sync_appearance_window(document, appearance_view, target(), true));
                auto* option_element = document->QuerySelector("#appearance_rows [data-key='" + std::to_string(selected_id) + "']");
                ASSERT_NE(option_element, nullptr);
                click = capture_appearance_catalog_click(option_element, appearance_view, target(), workspace,
                    backend.module_generation(), kernel::resman().generation());
                ASSERT_TRUE(click);
                auto stale_accessory = *click;
                --stale_accessory.publication;
                EXPECT_EQ(apply_appearance_catalog_click(stale_accessory, appearance_view, target(), workspace, backend, shell, command), AppearanceCatalogClickEffect::none);
                ASSERT_EQ(apply_appearance_catalog_click(*click, appearance_view, target(), workspace, backend, shell, command), AppearanceCatalogClickEffect::refresh);
                ASSERT_TRUE(await(committed));
                ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
                ASSERT_TRUE(show()) << error;
                EXPECT_EQ(appearance_view.received->fields[size_t(accessory)]->value, selected_id);
                for (const bool redo : {false, true}) {
                    ASSERT_TRUE(submit_browser_history(*authoring, redo, now(), error)) << error;
                    ASSERT_TRUE(await(committed));
                    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
                    ASSERT_TRUE(show()) << error;
                    EXPECT_EQ(appearance_view.received->fields[size_t(accessory)]->value, redo ? selected_id : none ? desired_accessory
                                                                                                                    : before_accessory);
                }
            }
            desired[schema][name] = 0;
        }
        const auto body_row = std::ranges::find(appearance_view.received->parts, 9, &AppearancePartValue::part);
        ASSERT_NE(body_row, appearance_view.received->parts.end());
        const int32_t original_head = body_row->value;
        const auto open_body = [&]() -> bool {
            render();
            sync_managed_lists(document, ui_v1_host(), view.managed_lists, true);
            auto* part = document->QuerySelector("#body_part_rows [data-key='9']");
            if (!part) {
                ADD_FAILURE() << "Missing received head row";
                return false;
            }
            auto activated = activate_received_body_part_lists(part, appearance_view, target(), backend, shell, command);
            if (!activated || !*activated) { return false; }
            // The first activation republishes the lists. The old DOM row is stale.
            const auto stale_body = activate_received_body_part_lists(part, appearance_view, target(), backend, shell, command);
            EXPECT_TRUE(stale_body.has_value());
            EXPECT_FALSE(stale_body.value_or(true));
            return await([&] {
                advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand);
                return appearance_view.body_options_ready || demand.phase == BrowserAppearancesPhase::failed || demand.phase == BrowserAppearancesPhase::reset_required;
            }) && demand.phase == BrowserAppearancesPhase::installed;
        };
        ASSERT_TRUE(open_body()) << demand.diagnostic;
        ASSERT_EQ(appearance_view.body_part, 9);
        const auto model_option = std::ranges::find_if(appearance_view.body_options, [&](const auto& option_row) { return option_row.id != original_head; });
        ASSERT_NE(model_option, appearance_view.body_options.end());
        const auto head = model_option->id;
        ASSERT_NO_FATAL_FAILURE(render());
        ASSERT_TRUE(sync_managed_lists(document, ui_v1_host(), view.managed_lists, true));
        auto* model_row = document->QuerySelector("#body_part_option_rows [data-key='" + std::to_string(head) + "']");
        ASSERT_NE(model_row, nullptr);
        const auto activated_body = activate_received_body_part_lists(model_row, appearance_view, target(), backend, shell, command);
        ASSERT_TRUE(activated_body && *activated_body);
        ASSERT_TRUE(authoring->integer_edit && authoring->integer_edit->candidate);
        EXPECT_EQ(appearance_view.body_part, -1);
        ASSERT_TRUE(await(committed));
        ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        ASSERT_TRUE(show()) << error;
        EXPECT_EQ(std::ranges::find(appearance_view.received->parts, 9, &AppearancePartValue::part)->value, head);
        for (const bool redo : {false, true}) {
            ASSERT_TRUE(submit_browser_history(*authoring, redo, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
            ASSERT_TRUE(show()) << error;
            EXPECT_EQ(std::ranges::find(appearance_view.received->parts, 9, &AppearancePartValue::part)->value, redo ? head : original_head);
        }
        ASSERT_TRUE(open_body()) << demand.diagnostic;
        const auto selected_body = ui_v1_host().get_selected("creature.appearance.body_part_options");
        ASSERT_TRUE(selected_body);
        const int direction = size_t(selected_body->index + 1) < appearance_view.body_options.size() ? 1 : -1;
        const auto cycled_head = appearance_view.body_options[size_t(selected_body->index + direction)].id;
        ASSERT_NO_FATAL_FAILURE(render());
        ASSERT_TRUE(sync_managed_lists(document, ui_v1_host(), view.managed_lists, true));
        const auto cycled = cycle_received_body_part_lists(document->GetElementById("body_part_rows"), direction, appearance_view, target(), backend, shell, command);
        ASSERT_TRUE(cycled && *cycled);
        ASSERT_TRUE(await(committed));
        ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        ASSERT_TRUE(show()) << error;
        EXPECT_EQ(std::ranges::find(appearance_view.received->parts, 9, &AppearancePartValue::part)->value, cycled_head);
        ASSERT_TRUE(open_body()) << demand.diagnostic;
        EXPECT_EQ(backend.execute_command("toolset.creature.body_parts.close", {}, command).status, CommandStatus::success);
        EXPECT_EQ(appearance_view.body_part, -1);
        EXPECT_FALSE(authoring->integer_edit);
        desired[schema]["body_part_head"] = cycled_head;
    }
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    backend.disconnect_workspace();
    nlohmann::json saved;
    std::ifstream file{path};
    file >> saved;
    EXPECT_EQ(saved, desired);
}

TEST_F(ClientReceivedTextPanel, AppearanceCommandAcquiresCandidateCommitsAndRestoresExactHistory)
{
    check_connected_appearance(nw::ObjectType::creature);
}
TEST_F(ClientReceivedTextPanel, DoorAppearanceOptionsAndKeyboardCommitThroughOwnedServer)
{
    check_connected_appearance(nw::ObjectType::door);
}
TEST_F(ClientReceivedTextPanel, PlaceableAppearanceOptionsAndKeyboardCommitThroughOwnedServer)
{
    check_connected_appearance(nw::ObjectType::placeable);
}

TEST_F(ClientReceivedTextPanel, ItemAppearanceModelsColorsAndResetsCommitThroughOwnedServer)
{
    using namespace nw;
    using namespace nw::server;
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;
    auto* fixture = kernel::objects().load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(fixture, nullptr);
    nlohmann::json original;
    ASSERT_TRUE(object_to_component_propset_json(fixture, original, &kernel::runtime(), SerializationProfile::blueprint));
    kernel::objects().destroy(fixture->handle());
    const auto path = project / "shared" / "appearance_choice.uti.json";
    {
        std::ofstream file{path};
        file << original.dump();
    }
    const auto disconnect = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"appearance", path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_TRUE(backend.initialize());
    auto& session = backend.server_session();
    auto* views = backend.server_views();
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(views && authoring);
    BrowserAppearances demand;
    BrowserAreaPresentation presentation;
    render::viewer::PreviewRenderResources cpu{nullptr};
    render::viewer::ViewerSession viewport{cpu};
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (authoring->integer_edit) {
                const bool current = current_browser_appearance_edits(*authoring->integer_edit, demand, view, workspace);
                if (!advance_browser_integer_candidates(session, *views, *authoring, current, now(), error)
                    || !advance_browser_integer_edits(*authoring, current, now(), error)) {
                    ADD_FAILURE() << error;
                    return false;
                }
            }
            if (ready()) { return true; }
            if (session.phase == BrowserPhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ADD_FAILURE() << session.diagnostic << " / " << views->diagnostic << " / " << authoring->diagnostic << " / " << demand.diagnostic;
        return false;
    };
    const auto row = [&](uint64_t request) -> BrowserView* {
        const auto found = std::ranges::find(views->rows, request, &BrowserView::request);
        return found == views->rows.end() ? nullptr : &*found;
    };
    ASSERT_TRUE(await([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; }));
    const auto manifest_request = backend.server_metadata().requests[0];
    const auto rules_request = backend.server_metadata().requests[1];
    const auto* manifest = browser_information(*views, manifest_request);
    ASSERT_NE(manifest, nullptr);
    ASSERT_TRUE(begin_browser_authoring(*authoring, manifest->world, manifest->generation, now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; }));
    const auto entry = std::ranges::find_if(session.catalog, [](const auto& value) { return value.path.ends_with("appearance_choice.uti.json"); });
    ASSERT_NE(entry, session.catalog.end());
    workspace.open_or_replace_tab("appearance_item", "Item Appearance", WorkspaceTabKind::preview, entry->path);
    command.active_tab_id = workspace.active_tab_id();
    std::vector<WorkbenchAppearanceBinding> bindings;
    ASSERT_TRUE(load_workbench_appearance_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    uint64_t root = 0;
    ObjectHandle owner{};
    const auto show = [&] {
        if (!cancel_browser_appearances(session, *views, view, now(), demand, error)) { return false; }
        if (root) {
            if (!close_browser_views(*views, {&root, 1}, now(), error)
                || !await([&] { return !row(root) || row(root)->phase == BrowserViewPhase::empty; })) { return false; }
        }
        presentation = {};
        if (!open_browser_object(session, *views, entry->id, now(), root, error)
            || !await([&] { return row(root) && row(root)->phase == BrowserViewPhase::ready; })
            || !install_browser_views(*views, {&root, 1}, now(), error)
            || !await([&] { return row(root) && row(root)->phase == BrowserViewPhase::live; })
            || !install_browser_object_presentation(session, *views, root, presentation, now(), error)) { return false; }
        const auto selected = std::get<ObjectViewSnapshot>(row(root)->snapshot).object;
        if (owner != ObjectHandle{} && owner != selected) { return false; }
        owner = selected;
        const ObjectInspection details{{owner}, {{"Identity", "Name", "Item fixture"}}};
        if (!publish_object_workbench_inspections({&details, 1}, "Item Appearance", view, workspace, error)) { return false; }
        view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
        if (!begin_browser_appearances(session, *views, viewport, presentation, view, workspace,
                manifest_request, rules_request, bindings, now(), demand, error)) { return false; }
        return await([&] {
            return advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand)
                == BrowserAppearancesPhase::installed;
        });
    };
    ASSERT_TRUE(show()) << error;
    auto& appearance_view = view.appearance_view;
    ASSERT_TRUE(appearance_view.received);
    ASSERT_FALSE(appearance_view.received->item_parts.empty());
    ASSERT_FALSE(appearance_view.received->item_colors.empty());
    EXPECT_NE(appearance_view.received->item_model_options_source, 0u);
    EXPECT_NE(appearance_view.received->item_model_candidate_source, 0u);
    EXPECT_NE(appearance_view.received->item_reset_candidate_source, 0u);
    EXPECT_NE(appearance_view.received->item_color_candidate_source, 0u);
    backend.bind_server_appearances([&](const CommandInvocation& invocation, CommandContext& edit_context) {
        return submit_browser_appearance_commands(demand, view, workspace, backend, invocation, edit_context, now());
    });
    const auto unbind = create_scope_exit([&] { backend.bind_server_appearances({}); });
    const auto epoch = object_mutation_state().epoch;
    const auto committed = [&] { return !authoring->integer_edit && authoring->outcome && !authoring->pending && !authoring->acknowledgment; };

    // 1. Open Item model options for a non-split part, activate a new model, undo/redo.
    const auto part_it = std::ranges::find_if(appearance_view.received->item_parts,
        [](const auto& part) { return !part.split_model_variation && part.per_part_colors; });
    ASSERT_NE(part_it, appearance_view.received->item_parts.end());
    const int32_t target_part = part_it->part;
    const int32_t original_part_value = part_it->value;
    const int32_t part_reset_value = part_it->reset_value;
    const auto open_model_res = backend.execute_command("toolset.item.appearance.open_model",
        {std::to_string(target_part), "0"}, command);
    ASSERT_EQ(open_model_res.status, CommandStatus::success) << open_model_res.message;
    ASSERT_TRUE(await([&] {
        advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), demand);
        return appearance_view.item_model_options_ready || demand.phase == BrowserAppearancesPhase::failed || demand.phase == BrowserAppearancesPhase::reset_required;
    })) << demand.diagnostic;
    ASSERT_EQ(demand.phase, BrowserAppearancesPhase::installed);
    ASSERT_GT(appearance_view.item_model_options.size(), 1u);
    const auto opt_it = std::ranges::find_if(appearance_view.item_model_options,
        [&](const auto& opt) { return opt.packed_value != original_part_value && opt.packed_value != part_reset_value; });
    ASSERT_NE(opt_it, appearance_view.item_model_options.end());
    const int32_t chosen_opt_index = int32_t(opt_it - appearance_view.item_model_options.begin());
    const int32_t chosen_opt_key = opt_it->value;
    const int32_t chosen_packed = opt_it->packed_value;

    // Stale key rejected before activating valid row.
    EXPECT_EQ(backend.execute_command("toolset.item.appearance.model.activate",
                         {"item.appearance.models", std::to_string(chosen_opt_key + 999), std::to_string(chosen_opt_index)}, command)
                  .status,
        CommandStatus::rejected);
    EXPECT_FALSE(authoring->integer_edit);

    const auto act_res = backend.execute_command("toolset.item.appearance.model.activate",
        {"item.appearance.models", std::to_string(chosen_opt_key), std::to_string(chosen_opt_index)}, command);
    ASSERT_EQ(act_res.status, CommandStatus::pending) << act_res.message;
    EXPECT_FALSE(appearance_view.item_model_popup_open);
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(show()) << error;
    EXPECT_EQ(std::ranges::find(appearance_view.received->item_parts, target_part, &ItemEditorPart::part)->value, chosen_packed);

    // Undo and redo restore exact model part value.
    for (const bool redo : {false, true}) {
        ASSERT_TRUE(submit_browser_history(*authoring, redo, now(), error)) << error;
        ASSERT_TRUE(await(committed));
        ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        ASSERT_TRUE(show()) << error;
        EXPECT_EQ(std::ranges::find(appearance_view.received->item_parts, target_part, &ItemEditorPart::part)->value,
            redo ? chosen_packed : original_part_value);
    }

    // 2. Global color edit, per-part color edit, and per-part inherit (255).
    const auto global_color_it = std::ranges::find_if(appearance_view.received->item_colors,
        [](const auto& row) { return row.part == -1; });
    ASSERT_NE(global_color_it, appearance_view.received->item_colors.end());
    const int32_t global_channel = global_color_it->color;
    const int32_t desired_global_color = (global_color_it->stored_value + 23) % item_editor_palette_cell_count;
    ASSERT_EQ(backend.execute_command("toolset.item.appearance.open_color",
                         {"-1", std::to_string(global_channel)}, command)
                  .status,
        CommandStatus::success);
    EXPECT_EQ(backend.execute_command("toolset.item.appearance.inherit_color", {}, command).status, CommandStatus::rejected);
    const auto global_color_res = backend.execute_command("toolset.item.appearance.apply_color",
        {std::to_string(desired_global_color)}, command);
    ASSERT_EQ(global_color_res.status, CommandStatus::pending) << global_color_res.message;
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(show()) << error;
    const auto updated_global = std::ranges::find_if(appearance_view.received->item_colors,
        [&](const auto& row) { return row.part == -1 && row.color == global_channel; });
    ASSERT_NE(updated_global, appearance_view.received->item_colors.end());
    EXPECT_EQ(updated_global->stored_value, desired_global_color);

    const auto part_color_it = std::ranges::find_if(appearance_view.received->item_colors,
        [&](const auto& row) { return row.part == target_part; });
    ASSERT_NE(part_color_it, appearance_view.received->item_colors.end());
    const int32_t part_channel = part_color_it->color;
    const int32_t desired_part_color = (desired_global_color + 11) % item_editor_palette_cell_count;
    ASSERT_EQ(backend.execute_command("toolset.item.appearance.open_color",
                         {std::to_string(target_part), std::to_string(part_channel)}, command)
                  .status,
        CommandStatus::success);
    ASSERT_EQ(backend.execute_command("toolset.item.appearance.apply_color",
                         {std::to_string(desired_part_color)}, command)
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(show()) << error;
    auto updated_part_color = std::ranges::find_if(appearance_view.received->item_colors,
        [&](const auto& row) { return row.part == target_part && row.color == part_channel; });
    ASSERT_NE(updated_part_color, appearance_view.received->item_colors.end());
    EXPECT_EQ(updated_part_color->stored_value, desired_part_color);
    EXPECT_FALSE(updated_part_color->inherited);

    // Inherit (255) on per-part color (re-open color selector after full show() cancel+reacquire).
    ASSERT_EQ(backend.execute_command("toolset.item.appearance.open_color",
                         {std::to_string(target_part), std::to_string(part_channel)}, command)
                  .status,
        CommandStatus::success);
    ASSERT_EQ(backend.execute_command("toolset.item.appearance.inherit_color", {}, command).status, CommandStatus::pending);
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(show()) << error;
    updated_part_color = std::ranges::find_if(appearance_view.received->item_colors,
        [&](const auto& row) { return row.part == target_part && row.color == part_channel; });
    ASSERT_NE(updated_part_color, appearance_view.received->item_colors.end());
    EXPECT_EQ(updated_part_color->stored_value, 255);
    EXPECT_TRUE(updated_part_color->inherited);
    ASSERT_EQ(backend.execute_command("toolset.item.appearance.close", {}, command).status, CommandStatus::success);
    EXPECT_EQ(appearance_view.item_color_part, -2);

    // 3. Reset single model part and then reset all model parts.
    ASSERT_EQ(backend.execute_command("toolset.item.appearance.reset_model",
                         {std::to_string(target_part)}, command)
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(show()) << error;
    EXPECT_EQ(std::ranges::find(appearance_view.received->item_parts, target_part, &ItemEditorPart::part)->value, part_reset_value);
    // Resetting an already-reset part is a clean no-op.
    EXPECT_EQ(backend.execute_command("toolset.item.appearance.reset_model",
                         {std::to_string(target_part)}, command)
                  .status,
        CommandStatus::noop);

    // Reset all remaining parts (if any differ from reset_value).
    const bool any_non_reset = std::ranges::any_of(appearance_view.received->item_parts,
        [](const auto& part) { return part.value != part.reset_value; });
    const auto reset_all_res = backend.execute_command("toolset.item.appearance.reset_models", {}, command);
    if (any_non_reset) {
        ASSERT_EQ(reset_all_res.status, CommandStatus::pending) << reset_all_res.message;
        ASSERT_TRUE(await(committed));
        ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        ASSERT_TRUE(show()) << error;
    } else {
        EXPECT_EQ(reset_all_res.status, CommandStatus::noop);
    }
    for (const auto& part : appearance_view.received->item_parts) {
        EXPECT_EQ(part.value, part.reset_value);
    }

    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    backend.disconnect_workspace();

    // Verify exact persisted JSON matches native component layout.
    nlohmann::json saved;
    {
        std::ifstream file{path};
        file >> saved;
    }
    nlohmann::json expected_json = original;
    expected_json["components"]["item_visuals"]["model_colors"][size_t(global_channel)] = desired_global_color;
    expected_json["components"]["item_visuals"]["part_colors"][size_t(target_part * 6 + part_channel)] = 255;
    for (const auto& part : appearance_view.received->item_parts) {
        expected_json["components"]["item_visuals"]["model_parts"][size_t(part.part)] = part.reset_value;
    }
    EXPECT_EQ(saved, expected_json);
}

TEST_F(ClientReceivedTextPanel, ItemPropertiesAddModifyRemoveAndUndoCommitThroughOwnedServer)
{
    using namespace nw;
    using namespace nw::server;
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;
    auto* fixture = kernel::objects().load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(fixture, nullptr);
    auto* props = kernel::objects().components().get_or_create_item_properties(fixture->handle());
    ASSERT_NE(props, nullptr);
    // Start with one legacy tagged property so we prove forward removal + undo tag restoration end-to-end.
    props->entries = {
        ItemProperty{.type = 6, .subtype = 0, .cost_table = 2, .cost_value = 1, .param_table = 255, .param_value = 0, .tag = "legacy_prop_tag"},
    };
    nlohmann::json original;
    ASSERT_TRUE(object_to_component_propset_json(fixture, original, &kernel::runtime(), SerializationProfile::blueprint));
    kernel::objects().destroy(fixture->handle());
    const auto path = project / "shared" / "prop_item.uti.json";
    {
        std::ofstream file{path};
        file << original.dump();
    }
    const auto disconnect = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"item_props", path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_TRUE(backend.initialize());
    auto& session = backend.server_session();
    auto* views = backend.server_views();
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(views && authoring);
    render::viewer::PreviewRenderResources cpu{nullptr};
    render::viewer::ViewerSession viewport{cpu};
    BrowserAreaPresentation presentation;
    BrowserLists demand;
    std::vector<WorkbenchListBinding> bindings;
    ASSERT_TRUE(load_workbench_list_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    auto& host = ui_v1_host();
    const auto await = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (authoring->record_edit) {
                const bool current = authoring->record_edit->origin == BrowserRecordOrigin::lists
                    && authoring->record_edit->publication_generation == demand.host_generation
                    && current_browser_list_edits(session, *views, host, view, workspace, demand, authoring->record_edit->publication)
                    && current_browser_record_edits(*authoring->record_edit, demand.object, demand.publication);
                if (!advance_browser_record_candidates(session, *views, *authoring, current, now(), error)
                    || !advance_browser_record_edits(*authoring, current, now(), error)) {
                    ADD_FAILURE() << error;
                    return false;
                }
            }
            if (ready()) { return true; }
            if (session.phase == BrowserPhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ADD_FAILURE() << session.diagnostic << " / " << views->diagnostic << " / " << authoring->diagnostic << " / " << demand.diagnostic;
        return false;
    };
    const auto row = [&](uint64_t request) -> BrowserView* {
        const auto found = std::ranges::find(views->rows, request, &BrowserView::request);
        return found == views->rows.end() ? nullptr : &*found;
    };
    ASSERT_TRUE(await([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; }));
    const auto manifest_request = backend.server_metadata().requests[0];
    const auto rules_request = backend.server_metadata().requests[1];
    const auto* manifest = browser_information(*views, manifest_request);
    ASSERT_NE(manifest, nullptr);
    ASSERT_TRUE(begin_browser_authoring(*authoring, manifest->world, manifest->generation, now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; }));
    const auto entry = std::ranges::find_if(session.catalog, [](const auto& value) { return value.path.ends_with("prop_item.uti.json"); });
    ASSERT_NE(entry, session.catalog.end());
    workspace.open_or_replace_tab("item_props", "Item Properties", WorkspaceTabKind::preview, entry->path);
    command.active_tab_id = workspace.active_tab_id();
    uint64_t root = 0;
    ObjectHandle owner{};
    const auto cleanup = create_scope_exit([&] {
        (void)cancel_browser_lists(session, *views, host, now(), demand, error);
        backend.bind_server_lists({});
    });
    const auto show = [&] {
        if (!cancel_browser_lists(session, *views, host, now(), demand, error)) { return false; }
        view.item_properties_editable = false;
        if (root) {
            if (!close_browser_views(*views, {&root, 1}, now(), error)
                || !await([&] { return !row(root) || row(root)->phase == BrowserViewPhase::empty; })) { return false; }
        }
        presentation = {};
        if (!open_browser_object(session, *views, entry->id, now(), root, error)
            || !await([&] { return row(root) && row(root)->phase == BrowserViewPhase::ready; })
            || !install_browser_views(*views, {&root, 1}, now(), error)
            || !await([&] { return row(root) && row(root)->phase == BrowserViewPhase::live; })
            || !install_browser_object_presentation(session, *views, root, presentation, now(), error)) { return false; }
        const auto selected = std::get<ObjectViewSnapshot>(row(root)->snapshot).object;
        if (owner != ObjectHandle{} && owner != selected) { return false; }
        owner = selected;
        const ObjectInspection details{{owner}, {{"Identity", "Name", "Item Properties fixture"}}};
        if (!publish_object_workbench_inspections({&details, 1}, "Item Properties", view, workspace, error)) { return false; }
        view.object_workbench_surface = ObjectWorkbenchSurface::item_properties;
        if (!begin_browser_workbench_lists(session, *views, viewport, presentation, host, view, workspace,
                bindings, now(), demand, error, 0, manifest_request, rules_request)) { return false; }
        const bool ready = await([&] {
            advance_browser_workbench_lists(session, *views, viewport, presentation, host, view, workspace, bindings, now(), demand);
            return (demand.phase == BrowserListsPhase::installed && demand.item_properties.available_ready)
                || demand.phase == BrowserListsPhase::failed || demand.phase == BrowserListsPhase::reset_required;
        });
        view.item_properties_editable = demand.phase == BrowserListsPhase::installed && demand.item_properties.available_ready;
        return ready && demand.phase == BrowserListsPhase::installed && demand.item_properties.available_ready;
    };
    backend.bind_server_lists([&](const CommandInvocation& invocation, CommandContext& edit_context) {
        return submit_browser_list_commands(demand, bindings, host, view, workspace, backend, invocation, edit_context);
    });
    ASSERT_TRUE(show()) << error << " / " << demand.diagnostic;
    ASSERT_EQ(host.rows("item.properties.applied").size(), 1u);
    ASSERT_FALSE(demand.item_properties.available.empty());
    ASSERT_EQ(host.rows("item.properties.available").size(), demand.item_properties.available.size());

    // Verify editable external Item enables Item Properties buttons in RML.
    ASSERT_NO_FATAL_FAILURE(render());
    for (const auto* id : {"item_property_add", "item_property_remove"}) {
        auto* button = document->GetElementById(id);
        ASSERT_NE(button, nullptr);
        EXPECT_FALSE(button->HasAttribute("disabled"));
    }
    EXPECT_EQ(document->QuerySelector(".item_property_edit_hint")->GetInnerRML(), "Click highlighted values to edit");

    const auto epoch = object_mutation_state().epoch;
    const auto committed = [&] { return !authoring->record_edit && authoring->outcome && !authoring->pending && !authoring->acknowledgment; };

    // 1. Select an available property (prop_type == 1 AC Bonus, which has cost options on armor) and add it.
    const auto avail_it = std::ranges::find_if(demand.item_properties.available,
        [](const auto& avail) { return avail.cost_table > 0; });
    ASSERT_NE(avail_it, demand.item_properties.available.end());
    const int32_t avail_idx = int32_t(avail_it - demand.item_properties.available.begin());
    const int32_t added_prop_type = avail_it->prop_type;
    const int32_t added_default_cost = avail_it->cost_value;
    ASSERT_TRUE(host.set_selected("item.properties.available",
        {"item.properties.available", std::to_string(added_prop_type), avail_idx, -1}, false));
    ASSERT_EQ(backend.execute_command("toolset.item.properties.add", {}, command).status, CommandStatus::pending);
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(show()) << error;
    ASSERT_EQ(host.rows("item.properties.applied").size(), 2u);

    // 2. Activate cost cell (cell 3) on the added row (index 1), verify options load, reject stale key, then activate a different value.
    const auto applied_rows = host.rows("item.properties.applied");
    ASSERT_TRUE((applied_rows[1].enabled_mask & (1u << 3)) != 0);
    ASSERT_EQ(backend.execute_command("toolset.item.properties.applied.activate",
                         {"item.properties.applied", applied_rows[1].key, "1", "3"}, command)
                  .status,
        CommandStatus::success);
    ASSERT_TRUE(await([&] {
        advance_browser_workbench_lists(session, *views, viewport, presentation, host, view, workspace, bindings, now(), demand);
        return demand.item_properties.options_ready || demand.phase == BrowserListsPhase::failed || demand.phase == BrowserListsPhase::reset_required;
    })) << demand.diagnostic;
    ASSERT_EQ(demand.phase, BrowserListsPhase::installed);
    ASSERT_GT(demand.item_properties.options.size(), 1u);
    const auto opt_it = std::ranges::find_if(demand.item_properties.options,
        [&](const auto& opt) { return opt.value != added_default_cost; });
    ASSERT_NE(opt_it, demand.item_properties.options.end());
    const int32_t chosen_opt_idx = int32_t(opt_it - demand.item_properties.options.begin());
    const int32_t chosen_cost_value = opt_it->value;
    const std::string chosen_cost_label = opt_it->label;

    EXPECT_EQ(backend.execute_command("toolset.item.properties.option.activate",
                         {"item.properties.options", std::to_string(chosen_cost_value + 999), std::to_string(chosen_opt_idx)}, command)
                  .status,
        CommandStatus::rejected);
    EXPECT_FALSE(authoring->record_edit);

    ASSERT_EQ(backend.execute_command("toolset.item.properties.option.activate",
                         {"item.properties.options", std::to_string(chosen_cost_value), std::to_string(chosen_opt_idx)}, command)
                  .status,
        CommandStatus::pending);
    EXPECT_FALSE(demand.item_properties.options_open);
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(show()) << error;
    ASSERT_EQ(host.rows("item.properties.applied").size(), 2u);
    EXPECT_EQ(host.rows("item.properties.applied")[1].cells[3], chosen_cost_label);

    // 3. Remove the legacy tagged property (row 0), then undo (restoring legacy tag!) and verify.
    ASSERT_TRUE(host.set_selected("item.properties.applied",
        {"item.properties.applied", host.rows("item.properties.applied")[0].key, 0, -1}, false));
    ASSERT_EQ(backend.execute_command("toolset.item.properties.remove", {}, command).status, CommandStatus::pending);
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(show()) << error;
    ASSERT_EQ(host.rows("item.properties.applied").size(), 1u);

    // Undo removal -> both rows back (including legacy tagged row 0)!
    ASSERT_TRUE(submit_browser_history(*authoring, false, now(), error)) << error;
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(show()) << error;
    ASSERT_EQ(host.rows("item.properties.applied").size(), 2u);

    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    backend.disconnect_workspace();

    // Verify exact persisted .uti.json retains row 0's legacy tag AND row 1's modified cost_value!
    nlohmann::json saved;
    {
        std::ifstream file{path};
        file >> saved;
    }
    ASSERT_EQ(saved["components"]["item_properties"].size(), 2u);
    EXPECT_EQ(saved["components"]["item_properties"][0], original["components"]["item_properties"][0]);
    EXPECT_EQ(saved["components"]["item_properties"][0]["tag"], "legacy_prop_tag");
    EXPECT_EQ(saved["components"]["item_properties"][1]["type"], added_prop_type);
    EXPECT_EQ(saved["components"]["item_properties"][1]["cost_value"], chosen_cost_value);
    EXPECT_EQ(saved["components"]["item_properties"][1]["tag"], "");
}

TEST_F(ClientReceivedTextPanel, PlacedItemAppearanceAndPropertiesKeepSceneLiveAndCommitByUuid)
{
    using namespace nw;
    using namespace nw::server;
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;
    auto* area = kernel::objects().make<Area>();
    ASSERT_NE(area, nullptr);
    area->resref = Resref{"placed_item_area"};
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->tileset_resref = Resref{"tcn01"};
    area->uuid = *uuids::uuid::from_string("91345678-1234-4234-8234-123456789abc");
    auto* item = kernel::objects().load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(item, nullptr);
    item->uuid = *uuids::uuid::from_string("92345678-1234-4234-8234-123456789abc");
    ASSERT_TRUE(kernel::objects().components().set_area(item->handle(), area->handle().id));
    ASSERT_TRUE(kernel::objects().components().set_position(item->handle(), glm::vec3{2.0f, 2.0f, 0.0f}));
    auto* props = kernel::objects().components().get_or_create_item_properties(item->handle());
    ASSERT_NE(props, nullptr);
    props->entries = {
        ItemProperty{.type = 6, .subtype = 0, .cost_table = 2, .cost_value = 1, .param_table = 255, .param_value = 0, .tag = "placed_legacy"},
    };
    area->items.push_back(item);
    nlohmann::json original;
    serialize(area, original);
    kernel::objects().destroy(area->handle());
    const auto path = project / "shared" / "placed_item_area.caf.json";
    {
        std::ofstream file{path};
        file << original.dump();
    }
    const auto disconnect = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"placed_item", path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_TRUE(backend.initialize());
    auto& session = backend.server_session();
    auto* views = backend.server_views();
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(views && authoring);
    render::viewer::PreviewRenderResources cpu{nullptr};
    render::viewer::ViewerSession viewport{cpu};
    BrowserAreaPresentation presentation;
    BrowserAppearances appearance_demand;
    BrowserLists list_demand;
    std::vector<WorkbenchAppearanceBinding> appearance_bindings;
    std::vector<WorkbenchListBinding> list_bindings;
    ASSERT_TRUE(load_workbench_appearance_bindings(kernel::runtime(), "toolset.ui", appearance_bindings, error)) << error;
    ASSERT_TRUE(load_workbench_list_bindings(kernel::runtime(), "toolset.ui", list_bindings, error)) << error;
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    auto& host = ui_v1_host();
    const auto cleanup = create_scope_exit([&] {
        (void)cancel_browser_appearances(session, *views, view, now(), appearance_demand, error);
        (void)cancel_browser_lists(session, *views, host, now(), list_demand, error);
        backend.bind_server_appearances({});
        backend.bind_server_lists({});
    });
    const auto await = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (authoring->integer_edit) {
                const bool current = current_browser_appearance_edits(*authoring->integer_edit, appearance_demand, view, workspace);
                if (!advance_browser_integer_candidates(session, *views, *authoring, current, now(), error)
                    || !advance_browser_integer_edits(*authoring, current, now(), error)) {
                    ADD_FAILURE() << error;
                    return false;
                }
            }
            if (authoring->record_edit) {
                const bool current = authoring->record_edit->origin == BrowserRecordOrigin::lists
                    && authoring->record_edit->publication_generation == list_demand.host_generation
                    && current_browser_list_edits(session, *views, host, view, workspace, list_demand, authoring->record_edit->publication)
                    && current_browser_record_edits(*authoring->record_edit, list_demand.object, list_demand.publication);
                if (!advance_browser_record_candidates(session, *views, *authoring, current, now(), error)
                    || !advance_browser_record_edits(*authoring, current, now(), error)) {
                    ADD_FAILURE() << error;
                    return false;
                }
            }
            if (ready()) { return true; }
            if (session.phase == BrowserPhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ADD_FAILURE() << session.diagnostic << " / " << views->diagnostic << " / " << authoring->diagnostic;
        return false;
    };
    const auto row = [&](uint64_t request) -> BrowserView* {
        const auto found = std::ranges::find(views->rows, request, &BrowserView::request);
        return found == views->rows.end() ? nullptr : &*found;
    };
    ASSERT_TRUE(await([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; }));
    const auto manifest_request = backend.server_metadata().requests[0];
    const auto rules_request = backend.server_metadata().requests[1];
    const auto* manifest = browser_information(*views, manifest_request);
    ASSERT_NE(manifest, nullptr);
    ASSERT_TRUE(begin_browser_authoring(*authoring, manifest->world, manifest->generation, now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; }));
    const auto entry = std::ranges::find_if(session.catalog, [](const auto& value) { return value.path.ends_with("placed_item_area.caf.json"); });
    ASSERT_NE(entry, session.catalog.end());
    workspace.open_area_tab(entry->path, "Placed Item Area");
    command.active_tab_id = workspace.active_tab_id();

    uint64_t area_request = 0;
    ASSERT_TRUE(open_browser_area(session, *views, entry->id, true, now(), area_request, error)) << error;
    ASSERT_TRUE(await([&] { return row(area_request) && row(area_request)->phase == BrowserViewPhase::ready; }));
    ASSERT_TRUE(install_browser_views(*views, {&area_request, 1}, now(), error)) << error;
    ASSERT_TRUE(await([&] { return row(area_request) && row(area_request)->phase == BrowserViewPhase::live; }));
    const auto& area_snapshot = std::get<AreaViewSnapshot>(row(area_request)->snapshot);
    ASSERT_EQ(area_snapshot.view.objects.size(), 1u);
    const ObjectHandle placed_item = area_snapshot.view.objects[0].object;
    ASSERT_EQ(placed_item.type, ObjectType::item);
    auto scene = std::make_unique<render::viewer::PreviewScene>();
    scene->is_area = true;
    scene->owns_root_object = false;
    scene->external_object_identities = true;
    scene->area_objects = {placed_item};
    scene->area_render_scene = std::make_unique<render::viewer::AreaRenderScene>();
    scene->area_render_scene->rebuild(*scene);
    ASSERT_TRUE(viewport.install_prepared_area(scene, entry->path));
    viewport.set_area_object_selection_enabled(true);
    ASSERT_TRUE(viewport.set_area_object_selection(placed_item));
    presentation = {.area_request = area_request, .context = area_snapshot.context, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = area_snapshot.view.area};
    const uint64_t initial_scene_generation = presentation.scene_generation;
    ASSERT_NE(initial_scene_generation, 0u);

    const ObjectInspection details{{placed_item}, {{"Identity", "Name", "Placed Armor"}}};
    ASSERT_TRUE(publish_object_workbench_inspections({&details, 1}, "Placed Armor", view, workspace, error)) << error;

    backend.bind_server_appearances([&](const CommandInvocation& invocation, CommandContext& edit_context) {
        return submit_browser_appearance_commands(appearance_demand, view, workspace, backend, invocation, edit_context, now());
    });
    backend.bind_server_lists([&](const CommandInvocation& invocation, CommandContext& edit_context) {
        return submit_browser_list_commands(list_demand, list_bindings, host, view, workspace, backend, invocation, edit_context);
    });

    // 1. Edit placed Item color on Appearance surface WITHOUT tearing down the Area scene!
    view.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    ASSERT_TRUE(begin_browser_appearances(session, *views, viewport, presentation, view, workspace,
        manifest_request, rules_request, appearance_bindings, now(), appearance_demand, error))
        << error;
    ASSERT_TRUE(await([&] {
        return advance_browser_appearances(session, *views, viewport, presentation, view, workspace, now(), appearance_demand)
            == BrowserAppearancesPhase::installed;
    })) << appearance_demand.diagnostic;
    ASSERT_EQ(backend.execute_command("toolset.item.appearance.open_color", {"-1", "0"}, command).status, CommandStatus::success);
    ASSERT_EQ(backend.execute_command("toolset.item.appearance.apply_color", {"42"}, command).status, CommandStatus::pending);
    ASSERT_TRUE(await([&] { return !authoring->integer_edit && authoring->outcome && !authoring->pending && !authoring->acknowledgment; }));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    EXPECT_EQ(viewport.scene_generation(), initial_scene_generation);

    // 2. Reacquire area view after invalidation WITHOUT replacing the PreviewScene, then remove & undo placed Item property!
    ASSERT_TRUE(cancel_browser_appearances(session, *views, view, now(), appearance_demand, error)) << error;
    ASSERT_TRUE(await([&] { return views->outgoing.empty(); }));
    ASSERT_TRUE(close_browser_views(*views, {&area_request, 1}, now(), error)) << error;
    ASSERT_TRUE(await([&] { return !row(area_request) || row(area_request)->phase == BrowserViewPhase::empty; }));
    ASSERT_TRUE(open_browser_area(session, *views, entry->id, true, now(), area_request, error)) << error;
    ASSERT_TRUE(await([&] { return row(area_request) && row(area_request)->phase == BrowserViewPhase::ready; }));
    ASSERT_TRUE(install_browser_views(*views, {&area_request, 1}, now(), error)) << error;
    ASSERT_TRUE(await([&] { return row(area_request) && row(area_request)->phase == BrowserViewPhase::live; }));
    const auto& refreshed_snapshot = std::get<AreaViewSnapshot>(row(area_request)->snapshot);
    ASSERT_EQ(refreshed_snapshot.view.objects.size(), 1u);
    ASSERT_EQ(refreshed_snapshot.view.objects[0].object, placed_item);
    presentation.area_request = area_request;
    presentation.context = refreshed_snapshot.context;
    EXPECT_EQ(viewport.scene_generation(), initial_scene_generation);

    view.object_workbench_surface = ObjectWorkbenchSurface::item_properties;
    ASSERT_TRUE(begin_browser_workbench_lists(session, *views, viewport, presentation, host, view, workspace,
        list_bindings, now(), list_demand, error, 0, manifest_request, rules_request))
        << error;
    ASSERT_TRUE(await([&] {
        advance_browser_workbench_lists(session, *views, viewport, presentation, host, view, workspace, list_bindings, now(), list_demand);
        return (list_demand.phase == BrowserListsPhase::installed && list_demand.item_properties.available_ready)
            || list_demand.phase == BrowserListsPhase::failed || list_demand.phase == BrowserListsPhase::reset_required;
    })) << list_demand.diagnostic;
    ASSERT_EQ(host.rows("item.properties.applied").size(), 1u);
    ASSERT_TRUE(host.set_selected("item.properties.applied",
        {"item.properties.applied", host.rows("item.properties.applied")[0].key, 0, -1}, false));
    ASSERT_EQ(backend.execute_command("toolset.item.properties.remove", {}, command).status, CommandStatus::pending);
    ASSERT_TRUE(await([&] { return !authoring->record_edit && authoring->outcome && !authoring->pending && !authoring->acknowledgment; }));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    EXPECT_EQ(viewport.scene_generation(), initial_scene_generation);

    // Reacquire area & list view after invalidation WITHOUT replacing PreviewScene, then undo!
    ASSERT_TRUE(cancel_browser_lists(session, *views, host, now(), list_demand, error)) << error;
    ASSERT_TRUE(await([&] { return views->outgoing.empty(); }));
    ASSERT_TRUE(close_browser_views(*views, {&area_request, 1}, now(), error)) << error;
    ASSERT_TRUE(await([&] { return !row(area_request) || row(area_request)->phase == BrowserViewPhase::empty; }));
    ASSERT_TRUE(open_browser_area(session, *views, entry->id, true, now(), area_request, error)) << error;
    ASSERT_TRUE(await([&] { return row(area_request) && row(area_request)->phase == BrowserViewPhase::ready; }));
    ASSERT_TRUE(install_browser_views(*views, {&area_request, 1}, now(), error)) << error;
    ASSERT_TRUE(await([&] { return row(area_request) && row(area_request)->phase == BrowserViewPhase::live; }));
    const auto& post_remove_snapshot = std::get<AreaViewSnapshot>(row(area_request)->snapshot);
    ASSERT_EQ(post_remove_snapshot.view.objects.size(), 1u);
    ASSERT_EQ(post_remove_snapshot.view.objects[0].object, placed_item);
    presentation.area_request = area_request;
    presentation.context = post_remove_snapshot.context;
    ASSERT_TRUE(begin_browser_workbench_lists(session, *views, viewport, presentation, host, view, workspace,
        list_bindings, now(), list_demand, error, 0, manifest_request, rules_request))
        << error;
    ASSERT_TRUE(await([&] {
        advance_browser_workbench_lists(session, *views, viewport, presentation, host, view, workspace, list_bindings, now(), list_demand);
        return (list_demand.phase == BrowserListsPhase::installed && list_demand.item_properties.available_ready)
            || list_demand.phase == BrowserListsPhase::failed || list_demand.phase == BrowserListsPhase::reset_required;
    })) << list_demand.diagnostic;
    ASSERT_EQ(host.rows("item.properties.applied").size(), 0u);
    EXPECT_EQ(viewport.scene_generation(), initial_scene_generation);

    // Undo restores the placed legacy property while keeping the Area scene live!
    ASSERT_TRUE(submit_browser_history(*authoring, false, now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->outcome && !authoring->pending && !authoring->acknowledgment; }));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    EXPECT_EQ(viewport.scene_generation(), initial_scene_generation);

    backend.disconnect_workspace();
    nlohmann::json saved;
    {
        std::ifstream file{path};
        file >> saved;
    }
    ASSERT_EQ(saved["items"].size(), 1u);
    EXPECT_EQ(saved["items"][0]["components"]["item_visuals"]["model_colors"][0], 42);
    ASSERT_EQ(saved["items"][0]["components"]["item_properties"].size(), 1u);
    EXPECT_EQ(saved["items"][0]["components"]["item_properties"][0]["tag"], "placed_legacy");
}

#ifdef ROLLNW_WITH_SERVER
TEST_F(ClientReceivedTextPanel, ReceivedChoicePointerQueuesWholeBatchAndRejectsStaleClicks)
{
    ASSERT_NO_FATAL_FAILURE(publish_choices());
    const auto epoch = object_mutation_state().epoch;
    auto* button = document->QuerySelector(".object_details_sound_position_field");
    ASSERT_NE(button, nullptr);
    auto click = capture_object_workbench_combo_click(button, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    EXPECT_EQ(apply_object_workbench_combo_click(*click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::sound_opened);
    ASSERT_TRUE(sync_object_details_combobox(document, view, workspace, true));
    auto* popup = document->GetElementById("object_details_combobox_popup");
    ASSERT_NE(popup, nullptr);
    EXPECT_NE(popup->GetInnerRML().find("Loading choices"), std::string::npos);
    EXPECT_EQ(popup->QuerySelector(".combobox_option"), nullptr);
    ASSERT_NO_FATAL_FAILURE(receive_choices());
    auto* option = popup->QuerySelector(".combobox_option[data-key='1']");
    ASSERT_NE(option, nullptr);
    EXPECT_NE(popup->GetInnerRML().find("Second &lt;option&gt;"), std::string::npos);
    click = capture_object_workbench_combo_click(option, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    auto stale = *click;
    ++view.object_details.rows[1].authored_choice_property;
    EXPECT_EQ(apply_object_workbench_combo_click(stale, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::none);
    --view.object_details.rows[1].authored_choice_property;
    ASSERT_EQ(apply_object_workbench_combo_click(*click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::sound_selected);
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(authoring && authoring->integer_edit);
    const auto& edit = *authoring->integer_edit;
    ASSERT_EQ(edit.rows.size(), 2u);
    EXPECT_EQ(edit.rows[0].desired, 1);
    EXPECT_EQ(edit.rows[1].desired, 1);
    ASSERT_TRUE(edit.choice);
    EXPECT_EQ(edit.choice->source, 9u);
    EXPECT_EQ(edit.choice->property, 3);
    EXPECT_FALSE(view.object_details_choices);
    EXPECT_FALSE(view.object_details_combobox.is_active());
    EXPECT_TRUE(current_workbench_integer_edits(edit, view.object_details, view.object_details_publication));
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientReceivedTextPanel, ReceivedChoicePublicationClosesReadyAndLoadingPopups)
{
    for (const bool loaded : {false, true}) {
        SCOPED_TRACE(loaded);
        ASSERT_NO_FATAL_FAILURE(publish_choices());
        auto* button = document->QuerySelector(".object_details_sound_position_field");
        ASSERT_NE(button, nullptr);
        auto click = capture_object_workbench_combo_click(button, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
        ASSERT_TRUE(click);
        ASSERT_EQ(apply_object_workbench_combo_click(*click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::sound_opened);
        ASSERT_TRUE(sync_object_details_combobox(document, view, workspace, true));
        if (loaded) { ASSERT_NO_FATAL_FAILURE(receive_choices()); }
        auto* popup = document->GetElementById("object_details_combobox_popup");
        ASSERT_TRUE(popup->IsClassSet("active"));
        auto old_click = capture_object_workbench_combo_click(button, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
        ASSERT_TRUE(old_click);
        auto replacement = view.object_details;
        replacement.rows[1].edit_value = 1;
        ASSERT_TRUE(publish_object_workbench_details(std::move(replacement), "Refreshed", view, workspace, error)) << error;
        EXPECT_FALSE(view.object_details_combobox_row);
        EXPECT_FALSE(view.object_details_combobox.is_active());
        EXPECT_FALSE(view.object_details_choices);
        EXPECT_EQ(view.object_details_choices_publication, 0u);
        EXPECT_EQ(apply_object_workbench_combo_click(*old_click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::none);
        ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
        context->Update();
        EXPECT_FALSE(popup->IsClassSet("active"));
        EXPECT_TRUE(popup->GetInnerRML().empty());
        button = document->QuerySelector(".object_details_sound_position_field");
        ASSERT_NE(button, nullptr);
        EXPECT_EQ(button->GetAttribute<Rml::String>("data-current", ""), "1");
        click = capture_object_workbench_combo_click(button, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
        ASSERT_TRUE(click);
        EXPECT_EQ(apply_object_workbench_combo_click(*click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::sound_opened);
        EXPECT_FALSE(view.object_details_choices); // A fresh open must acquire a fresh mapping.
        EXPECT_FALSE(backend.server_authoring()->integer_edit);
        close_object_details_combobox(document, view);
    }
}

TEST_F(ClientReceivedTextPanel, ReceivedChoiceKeyboardCancelsLoadingAndQueuesOnlyCurrentPublication)
{
    ASSERT_NO_FATAL_FAILURE(publish_choices());
    auto* button = document->QuerySelector(".object_details_sound_position_field");
    ASSERT_NE(button, nullptr);
    ASSERT_TRUE(button->Focus());
    SDL_KeyboardEvent key{};
    key.key = SDLK_RETURN;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    ASSERT_TRUE(view.object_details_combobox_row);
    auto* authoring = backend.server_authoring();
    ASSERT_NE(authoring, nullptr);
    EXPECT_FALSE(authoring->integer_edit);
    key.key = SDLK_ESCAPE;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_FALSE(view.object_details_combobox_row);
    key.key = SDLK_RETURN;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    view.object_details_choices_diagnostic = "Choices unavailable";
    (void)sync_object_details_combobox(document, view, workspace, true);
    EXPECT_NE(document->GetElementById("object_details_combobox_popup")->GetInnerRML().find("Choices unavailable"), std::string::npos);
    ASSERT_NO_FATAL_FAILURE(receive_choices());
    key.key = SDLK_DOWN;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_EQ(view.object_details_combobox.selected_key(), 1);
    key.key = SDLK_RETURN;
    button->SetAttribute("data-publication", "0");
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::none);
    EXPECT_FALSE(authoring->integer_edit);
    button->SetAttribute("data-publication", std::to_string(view.object_details_publication));
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::content_changed);
    ASSERT_TRUE(authoring->integer_edit);
    EXPECT_EQ(authoring->integer_edit->rows.size(), 2u);
}

void ClientReceivedTextPanel::check_connected_sound_choice(bool placed)
{
    using namespace nw;
    using namespace nw::server;
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;
    auto* sound = kernel::objects().load_file<Sound>("test_data/user/development/blue_bell.uts");
    ASSERT_NE(sound, nullptr);
    nlohmann::json original;
    if (placed) {
        auto* area = kernel::objects().make<Area>();
        ASSERT_NE(area, nullptr);
        area->uuid = *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc");
        sound->uuid = *uuids::uuid::from_string("22345678-1234-4234-8234-123456789abc");
        area->width = area->height = 1;
        area->tiles.resize(1);
        area->tileset_resref = Resref{"tcn01"};
        area->name.add(LanguageID::english, "Sound acceptance");
        area->sounds.push_back(sound);
        serialize(area, original);
        kernel::objects().destroy(area->handle());
    } else {
        ASSERT_TRUE(object_to_component_propset_json(sound, original, &kernel::runtime(), SerializationProfile::blueprint));
        kernel::objects().destroy(sound->handle());
    }
    auto& sound_json = placed ? original["sounds"][0] : original;
    sound_json["nwn1.propsets.SoundState"]["sounds"] = {"as_cv_belltower1", "missing_audio", "as_cv_belltower1"};
    sound_json["nwn1.propsets.SoundState"]["positional"] = 0;
    sound_json["nwn1.propsets.SoundState"]["random_position"] = 0;
    const auto suffix = placed ? "choice_sound.caf.json" : "choice_sound.uts.json";
    const auto path = project / "shared" / suffix;
    {
        std::ofstream file{path};
        file << original.dump();
    }
    {
        std::ofstream audio{project / "shared" / "missing_audio.wav"};
        audio << "catalog-only fixture";
    }
    const auto disconnect = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"sound", path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_TRUE(backend.initialize());
    auto& session = backend.server_session();
    auto* views = backend.server_views();
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(views && authoring);
    BrowserLists resource_lists;
    render::viewer::PreviewRenderResources cpu{nullptr};
    render::viewer::ViewerSession viewport{cpu};
    BrowserAreaPresentation presentation;
    auto& lists = ui_v1_host();
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (authoring->integer_edit && !advance_browser_integer_edits(*authoring, active_object_details_matches_tab(view, workspace) && current_workbench_integer_edits(*authoring->integer_edit, view.object_details, view.object_details_publication), now(), error)) {
                ADD_FAILURE() << error;
                return false;
            }
            if (authoring->array_edit) {
                const auto& edit = *authoring->array_edit;
                const bool current = edit.list_generation == resource_lists.host_generation
                    && current_browser_list_edits(session, *views, lists, view, workspace, resource_lists, edit.publication);
                if (!advance_browser_array_edits(*authoring, current, now(), error)) {
                    ADD_FAILURE() << error;
                    return false;
                }
            }
            if (ready()) { return true; }
            if (session.phase == BrowserPhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ADD_FAILURE() << session.diagnostic << " / " << views->diagnostic << " / " << authoring->diagnostic;
        return false;
    };
    const auto row = [&](uint64_t request) -> BrowserView* {
        const auto found = std::ranges::find(views->rows, request, &BrowserView::request);
        return found == views->rows.end() ? nullptr : &*found;
    };
    const auto ready = [&](uint64_t request, BrowserViewPhase phase) {
        const auto* value = row(request);
        return value && value->phase == phase;
    };
    const auto install = [&](uint64_t request) {
        return install_browser_views(*views, {&request, 1}, now(), error)
            && await([&] { return ready(request, BrowserViewPhase::live); });
    };
    ASSERT_TRUE(await([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; }));
    const auto manifest_request = backend.server_metadata().requests[0];
    const auto rules_request = backend.server_metadata().requests[1];
    ASSERT_NE(browser_information(*views, manifest_request), nullptr);
    const auto manifest = *browser_information(*views, manifest_request);
    ASSERT_TRUE(begin_browser_authoring(*authoring, backend.server_metadata().world, manifest.generation, now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; }));
    const auto entry = std::ranges::find_if(session.catalog, [&](const auto& value) { return value.path.ends_with(suffix); });
    ASSERT_NE(entry, session.catalog.end());
    const auto resource = entry->id;
    if (placed) {
        workspace.open_area_tab(entry->path, "Sound acceptance");
    } else {
        workspace.open_tab("choice_sound", "Sound", WorkspaceTabKind::preview).detail = entry->path;
    }
    command.active_tab_id = workspace.active_tab_id();
    std::vector<WorkbenchTextBinding> bindings;
    ASSERT_TRUE(load_workbench_text_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    uint64_t root = 0;
    ObjectHandle owner{};
    const auto records = [&](InformationRecordSelection selection, auto consume) {
        uint64_t request_id = 0;
        if (!open_browser_records(session, *views, root, manifest_request, rules_request, {&selection, 1}, now(), request_id, error)
            || !await([&] { return ready(request_id, BrowserViewPhase::ready); })) { return false; }
        InformationRecordsView value;
        if (!build_browser_record_values(*views, request_id, value, error)) { return false; }
        auto request = row(request_id)->accepted;
        request.op = ViewInterestOp::open;
        request.key.context = {manifest.world, 0, 0};
        request.source_sequence = row(root)->accepted.key.context.sequence;
        request.records = {selection};
        if (!consume(request, value) || !install(request_id)
            || !close_browser_views(*views, {&request_id, 1}, now(), error)) { return false; }
        return await([&] { const auto* current = row(request_id); return !current || current->phase == BrowserViewPhase::empty; });
    };
    const auto refresh = [&] {
        if (resource_lists.phase != BrowserListsPhase::idle) {
            const auto request = resource_lists.request;
            if (!cancel_browser_lists(session, *views, lists, now(), resource_lists, error)
                || !await([&] { return !row(request) || row(request)->phase == BrowserViewPhase::empty; })) { return false; }
        }
        if (root) {
            if (!close_browser_views(*views, {&root, 1}, now(), error)
                || !await([&] { const auto* current = row(root); return !current || current->phase == BrowserViewPhase::empty; })) { return false; }
        }
        presentation = {};
        const bool opened = placed ? open_browser_area(session, *views, resource, true, now(), root, error)
                                   : open_browser_object(session, *views, resource, now(), root, error);
        if (!opened || !await([&] { return ready(root, BrowserViewPhase::ready); }) || !install(root)) { return false; }
        if (placed) {
            const auto& objects = std::get<AreaViewSnapshot>(row(root)->snapshot).view.objects;
            const auto found = std::ranges::find_if(objects, [](const auto& object) { return object.object.type == ObjectType::sound; });
            if (found == objects.end()) {
                error = "Missing placed sound in received area";
                return false;
            }
            owner = found->object;
        } else {
            owner = std::get<ObjectViewSnapshot>(row(root)->snapshot).object;
        }
        InformationRecordSelection selection;
        if (!select_workbench_text_details(bindings, manifest, {&owner, 1}, LanguageID::english, {&selection, 1}, error)) { return false; }
        return records(selection, [&](const auto& request, const auto& value) {
            ObjectDetailsSnapshot details;
            return build_workbench_text_details(bindings, manifest, request, value, {&details, 1}, error)
                && publish_object_workbench_details(std::move(details), "Sound", view, workspace, error);
        });
    };
    const auto placement = [&]() -> const ObjectDetailsRow* {
        const auto found = std::ranges::find(view.object_details.rows, ObjectDetailsEditorKind::integer_choice, &ObjectDetailsRow::editor);
        return found == view.object_details.rows.end() ? nullptr : &*found;
    };
    ASSERT_TRUE(refresh()) << error;
    ASSERT_NE(placement(), nullptr);
    ASSERT_EQ(placement()->edit_value, 0);
    const auto epoch = object_mutation_state().epoch;
    ASSERT_NO_FATAL_FAILURE(render());
    auto* button = document->QuerySelector(".object_details_sound_position_field");
    ASSERT_NE(button, nullptr);
    auto click = capture_object_workbench_combo_click(button, view, workspace, backend.module_generation(), kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(apply_object_workbench_combo_click(*click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::sound_opened);
    const auto* choice_row = placement();
    ASSERT_NE(choice_row, nullptr);
    const WorkbenchChoiceSelection selected{owner, choice_row->authored_choice_source, choice_row->authored_choice_property};
    InformationRecordSelection selection;
    ASSERT_TRUE(select_workbench_choices(manifest, {&selected, 1}, {&selection, 1}, error)) << error;
    ASSERT_TRUE(records(selection, [&](const auto& request, const auto& value) {
        WorkbenchIntegerChoices choices;
        if (!build_workbench_choices(manifest, request, value, {&choices, 1}, error)) { return false; }
        view.object_details_choices = std::move(choices);
        view.object_details_choices_publication = view.object_details_publication;
        view.object_details_choices_diagnostic.clear();
        return true;
    })) << error;
    ASSERT_TRUE(sync_object_details_combobox(document, view, workspace, true));
    context->Update();
    auto* option = document->QuerySelector("#object_details_combobox_popup .combobox_option[data-key='2']");
    ASSERT_NE(option, nullptr);
    click = capture_object_workbench_combo_click(option, view, workspace, backend.module_generation(), kernel::resman().generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(apply_object_workbench_combo_click(*click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::sound_selected);
    ASSERT_TRUE(authoring->integer_edit);
    ASSERT_EQ(authoring->integer_edit->rows.size(), 2u);
    const auto committed = [&] { return authoring->outcome && !authoring->pending && !authoring->acknowledgment; };
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(refresh()) << error;
    ASSERT_NE(placement(), nullptr);
    EXPECT_EQ(placement()->edit_value, 2);
    ASSERT_TRUE(submit_browser_history(*authoring, false, now(), error)) << error;
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(refresh()) << error;
    ASSERT_NE(placement(), nullptr);
    EXPECT_EQ(placement()->edit_value, 0);
    ASSERT_TRUE(submit_browser_history(*authoring, true, now(), error)) << error;
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(refresh()) << error;
    ASSERT_NE(placement(), nullptr);
    EXPECT_EQ(placement()->edit_value, 2);
    std::vector<WorkbenchListBinding> list_bindings;
    ASSERT_TRUE(load_workbench_list_bindings(kernel::runtime(), "toolset.ui", list_bindings, error)) << error;
    const auto show_resources = [&] {
        if (placed) {
            const auto& snapshot = std::get<AreaViewSnapshot>(row(root)->snapshot);
            auto scene = std::make_unique<render::viewer::PreviewScene>();
            scene->is_area = true;
            scene->owns_root_object = false;
            scene->external_object_identities = true;
            scene->area_objects = {owner};
            scene->area_render_scene = std::make_unique<render::viewer::AreaRenderScene>();
            scene->area_render_scene->rebuild(*scene);
            if (!viewport.install_prepared_area(scene, entry->path)) { return false; }
            viewport.set_area_object_selection_enabled(true);
            if (!viewport.set_area_object_selection(owner)) { return false; }
            presentation = {.area_request = root, .context = snapshot.context, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = snapshot.view.area};
        } else if (!install_browser_object_presentation(session, *views, root, presentation, now(), error)) {
            return false;
        }
        view.object_workbench_surface = ObjectWorkbenchSurface::sounds;
        if (!begin_browser_workbench_lists(session, *views, viewport, presentation, lists, view, workspace,
                list_bindings, now(), resource_lists, error)) { return false; }
        return await([&] {
            advance_browser_workbench_lists(session, *views, viewport, presentation, lists, view, workspace,
                list_bindings, now(), resource_lists);
            return current_browser_list_edits(session, *views, lists, view, workspace, resource_lists, resource_lists.publication);
        });
    };
    ASSERT_TRUE(show_resources()) << error << resource_lists.diagnostic;
    backend.bind_server_lists([&](const CommandInvocation& invocation, CommandContext& edit_context) {
        return submit_browser_list_commands(resource_lists, list_bindings, lists, view, workspace, backend, invocation, edit_context);
    });
    auto unbind_lists = create_scope_exit([&] { backend.bind_server_lists({}); });
    const auto list_id = "data.sound.resources";
    ASSERT_EQ(lists.rows(list_id).size(), 3u);
    for (const std::vector<std::string_view>& invalid : {std::vector<std::string_view>{}, {""}}) {
        EXPECT_EQ(backend.execute_command("toolset.sound.resources.add", invalid, command).status, CommandStatus::rejected);
        EXPECT_FALSE(authoring->array_edit);
    }
    std::string malformed(1, char(0xff));
    EXPECT_EQ(backend.execute_command("toolset.sound.resources.add", {malformed}, command).status, CommandStatus::rejected);
    EXPECT_EQ(backend.execute_command("toolset.sound.resources.add", std::vector<std::string_view>(1025, "bell"), command).status,
        CommandStatus::rejected);
    EXPECT_FALSE(authoring->array_edit);
    auto& appearance = view.appearance_view;
    const auto capture_sound = [&](Rml::Element* hit) {
        return capture_sound_resource_click(hit, appearance, object_workbench_target(view, workspace),
            workspace, backend.module_generation(), kernel::resman().generation());
    };
    const auto apply_sound = [&](SoundResourceClick& selected_click) {
        return apply_sound_resource_click(selected_click, appearance, object_workbench_target(view, workspace),
            workspace, backend, shell, command);
    };
    document->SetInnerRML("<button id='sound_resource_add'>Add</button>");
    auto sound_click = capture_sound(document->GetElementById("sound_resource_add"));
    ASSERT_TRUE(sound_click);
    ASSERT_EQ(apply_sound(*sound_click), SoundResourceClickEffect::opened);
    appearance.sound_catalog_query = "missing_audio";
    rebuild_sound_catalog(appearance, kernel::resman().generation(), true);
    ASSERT_EQ(appearance.sound_catalog_matches.size(), 1u);
    std::string selector_markup;
    append_sound_resource_selector_markup(selector_markup, appearance);
    document->SetInnerRML(selector_markup);
    context->Update();
    ASSERT_TRUE(sync_sound_catalog_window(document, appearance, object_workbench_target(view, workspace),
        kernel::resman().generation(), true));
    auto* audio_row = document->QuerySelector(".sound_catalog_row");
    ASSERT_NE(audio_row, nullptr);
    sound_click = capture_sound(audio_row);
    ASSERT_TRUE(sound_click);
    EXPECT_EQ(sound_click->resource.view(), "missing_audio");
    ASSERT_EQ(apply_sound(*sound_click), SoundResourceClickEffect::closed);
    EXPECT_FALSE(appearance.sound_resource_selector_open);
    const auto audio = std::ranges::find(session.catalog, "missing_audio", &CatalogResource::name);
    ASSERT_NE(audio, session.catalog.end());
    ASSERT_GT(audio->id, 0u);
    ASSERT_LE(audio->id, session.complete.size());
    EXPECT_FALSE(session.complete[audio->id - 1]); // Selecting a name never fetches audio bytes.
    ASSERT_TRUE(authoring->array_edit);
    EXPECT_EQ(lists.rows(list_id).size(), 3u); // No optimistic mutation.
    EXPECT_EQ(authoring->array_edit->values.desired.resources,
        (std::vector<std::string>{"as_cv_belltower1", "missing_audio", "as_cv_belltower1", "missing_audio"}));
    ASSERT_TRUE(await([&] { return !authoring->array_edit && committed(); }));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    for (int step = 0; step < 4; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        ASSERT_TRUE(show_resources()) << error;
        ASSERT_EQ(lists.rows(list_id).size(), step % 2 == 0 ? 4u : 3u);
        if (step % 2 == 0) { EXPECT_EQ(lists.rows(list_id).back().cells[0], "missing_audio"); }
    }
    close_sound_resource_selector(view.appearance_view);
    const auto drag = lists.reorder_snapshot(list_id);
    ASSERT_TRUE(drag);
    std::vector<std::string> reorder_args{"1", "0", std::to_string(drag->generation), std::to_string(drag->publication)};
    const auto reorder = [&](const std::vector<std::string>& values) {
        return backend.execute_command("toolset.sound.resources.reorder",
            std::vector<std::string_view>(values.begin(), values.end()), command);
    };
    for (int invalid = 0; invalid < 4; ++invalid) {
        auto args = reorder_args;
        if (invalid == 0) { args[0] = "99"; }
        if (invalid == 1) { args[1] = "-1"; }
        if (invalid == 2) { args[2] = std::to_string(drag->generation + 1); }
        if (invalid == 3) { args[3] = std::to_string(drag->publication + 1); }
        EXPECT_EQ(reorder(args).status, CommandStatus::rejected);
        EXPECT_FALSE(authoring->array_edit);
    }
    ASSERT_EQ(reorder(reorder_args).status, CommandStatus::pending);
    ASSERT_TRUE(authoring->array_edit);
    EXPECT_EQ(lists.rows(list_id)[0].cells[0], "as_cv_belltower1");
    EXPECT_EQ(authoring->array_edit->values.desired.resources,
        (std::vector<std::string>{"missing_audio", "as_cv_belltower1", "as_cv_belltower1"}));
    ASSERT_TRUE(await([&] { return !authoring->array_edit && committed(); }));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    for (int step = 0; step < 3; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        ASSERT_TRUE(show_resources()) << error << resource_lists.diagnostic;
        ASSERT_EQ(lists.rows(list_id).size(), 3u);
        EXPECT_EQ(lists.rows(list_id)[0].cells[0], step == 1 ? "as_cv_belltower1" : "missing_audio");
        EXPECT_EQ(lists.rows(list_id)[1].cells[0], step == 1 ? "missing_audio" : "as_cv_belltower1");
        EXPECT_EQ(lists.rows(list_id)[2].cells[0], "as_cv_belltower1");
    }
    EXPECT_EQ(reorder(reorder_args).status, CommandStatus::rejected);
    ASSERT_EQ(reorder({"0", "2", std::to_string(resource_lists.host_generation), std::to_string(resource_lists.publication)}).status,
        CommandStatus::pending);
    ASSERT_TRUE(await([&] { return !authoring->array_edit && committed(); }));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(refresh()) << error;
    ASSERT_TRUE(show_resources()) << error << resource_lists.diagnostic;
    ASSERT_EQ(lists.rows(list_id).size(), 3u);
    EXPECT_EQ(lists.rows(list_id)[0].cells[0], "as_cv_belltower1");
    EXPECT_EQ(lists.rows(list_id)[1].cells[0], "as_cv_belltower1");
    EXPECT_EQ(lists.rows(list_id)[2].cells[0], "missing_audio");
    const auto selected_resource = lists.rows(list_id)[2];
    ASSERT_TRUE(lists.set_selected(list_id, {.list_id = list_id, .key = selected_resource.key, .index = 2}, false));
    ASSERT_EQ(backend.console_execute("toolset.sound.resources.remove", command).status, CommandStatus::pending);
    ASSERT_TRUE(authoring->array_edit);
    EXPECT_EQ(authoring->array_edit->values.expected.resources,
        (std::vector<std::string>{"as_cv_belltower1", "as_cv_belltower1", "missing_audio"}));
    ASSERT_TRUE(await([&] { return !authoring->array_edit && committed(); }));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    for (int step = 0; step < 3; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        ASSERT_TRUE(show_resources()) << error << resource_lists.diagnostic;
        const auto values = lists.rows(list_id);
        ASSERT_EQ(values.size(), step == 1 ? 3u : 2u);
        EXPECT_EQ(values.front().cells[0], "as_cv_belltower1");
        EXPECT_EQ(values.back().cells[0], step == 1 ? "missing_audio" : "as_cv_belltower1");
    }
    sound_json["nwn1.propsets.SoundState"]["sounds"] = {"as_cv_belltower1", "as_cv_belltower1"};
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    backend.disconnect_workspace();
    nlohmann::json saved;
    {
        std::ifstream file{path};
        file >> saved;
    }
    sound_json["nwn1.propsets.SoundState"]["positional"] = 1;
    sound_json["nwn1.propsets.SoundState"]["random_position"] = 1;
    EXPECT_EQ(saved, original);
}

TEST_F(ClientReceivedTextPanel, SoundChoiceCommitsRefreshesUndoesAndSavesThroughOwnedServer)
{
    check_connected_sound_choice(false);
}

TEST_F(ClientReceivedTextPanel, PlacedSoundChoiceCommitsRefreshesUndoesAndSavesWholeArea)
{
    check_connected_sound_choice(true);
}

TEST_F(ClientReceivedTextPanel, IntegerControlsQueueStepsAndEnterWithinProfileBounds)
{
    ASSERT_NO_FATAL_FAILURE(publish());
    auto& row = view.object_details.rows[1];
    row.editor = ObjectDetailsEditorKind::integer;
    row.authored_field = 0;
    row.authored_schema = 3;
    row.authored_member = 7;
    row.edit_value = row.edit_min = 0;
    row.edit_max = 250;
    ASSERT_NO_FATAL_FAILURE(render());
    auto* increase = document->QuerySelector(".object_details_integer_step[data-delta='1']");
    auto* decrease = document->QuerySelector(".object_details_integer_step[data-delta='-1']");
    ASSERT_NE(increase, nullptr);
    ASSERT_NE(decrease, nullptr);
    EXPECT_TRUE(decrease->HasAttribute("disabled"));
    auto click = capture_object_workbench_command_click(increase, view, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, ObjectWorkbenchCommandKind::integer_step);
    const auto epoch = object_mutation_state().epoch;
    ASSERT_TRUE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(authoring && authoring->integer_edit);
    EXPECT_EQ(authoring->integer_edit->rows.at(0).desired, 1);
    authoring->integer_edit.reset();
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->QuerySelector(".object_details_integer"));
    ASSERT_NE(input, nullptr);
    ASSERT_TRUE(input->Focus());
    SDL_KeyboardEvent key{};
    key.key = SDLK_RETURN;
    input->SetValue("251");
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_FALSE(authoring->integer_edit);
    input->SetValue("42");
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    ASSERT_TRUE(authoring->integer_edit);
    EXPECT_EQ(authoring->integer_edit->rows.at(0).expected, 0);
    EXPECT_EQ(authoring->integer_edit->rows.at(0).desired, 42);
    authoring->integer_edit.reset();
    input->SetAttribute("data-publication", "0");
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::none);
    EXPECT_FALSE(authoring->integer_edit);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
}

TEST_F(ClientReceivedTextPanel, SoundSliderCoalescesAndQueuesServerEditsWithoutNativeWrites)
{
    ASSERT_NO_FATAL_FAILURE(publish());
    auto& row = view.object_details.rows[1];
    row.editor = ObjectDetailsEditorKind::sound_volume;
    row.authored_field = 0;
    row.authored_schema = 3;
    row.authored_member = 7;
    row.edit_value = row.edit_min = 0;
    row.edit_max = 127;
    ASSERT_NO_FATAL_FAILURE(render());
    auto* slider = document->QuerySelector(".object_details_sound_volume");
    ASSERT_NE(slider, nullptr);
    EXPECT_EQ(document->QuerySelector(".object_details_integer"), nullptr);
    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    const auto cleanup = create_scope_exit([&] { context->RemoveEventListener("change", &listener, false); });
    auto* authoring = backend.server_authoring();
    ASSERT_NE(authoring, nullptr);
    const auto epoch = object_mutation_state().epoch;
    const auto stage = [&](float value) {
        Rml::Dictionary params{{Rml::String{"value"}, Rml::Variant{value}}};
        slider->DispatchEvent("change", params);
    };
    stage(3);
    stage(7);
    ASSERT_TRUE(view.pending_sound_volume);
    EXPECT_FALSE(authoring->integer_edit);
    EXPECT_EQ(view.pending_sound_volume->desired, *sound_volume_storage_value(7));
    ASSERT_TRUE(commit_object_workbench_sound_volume(view, workspace, backend, shell, command));
    ASSERT_TRUE(authoring->integer_edit);
    EXPECT_EQ(authoring->integer_edit->rows.at(0).expected, 0);
    EXPECT_EQ(authoring->integer_edit->rows.at(0).desired, *sound_volume_storage_value(7));
    authoring->integer_edit.reset();
    stage(4);
    ++view.object_details_publication;
    EXPECT_FALSE(commit_object_workbench_sound_volume(view, workspace, backend, shell, command));
    stage(5); // Old DOM publication cannot stage a new drag.
    EXPECT_FALSE(view.pending_sound_volume);
    slider->SetAttribute("data-publication", std::to_string(view.object_details_publication));
    stage(5);
    ASSERT_TRUE(view.pending_sound_volume);
    ++view.object_details.rows[1].authored_member;
    EXPECT_FALSE(commit_object_workbench_sound_volume(view, workspace, backend, shell, command));
    stage(11);
    EXPECT_FALSE(view.pending_sound_volume);
    stage(3.5f);
    EXPECT_FALSE(view.pending_sound_volume);
    stage(6);
    ASSERT_TRUE(view.pending_sound_volume);
    ASSERT_TRUE(slider->Focus());
    SDL_KeyboardEvent escape{};
    escape.key = SDLK_ESCAPE;
    EXPECT_EQ(handle_object_workbench_field_key(escape, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_FALSE(view.pending_sound_volume);
    EXPECT_FALSE(authoring->integer_edit);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientReceivedTextPanel, DoorStateCyclesThroughServerAssignmentsAndRejectsStaleClicks)
{
    ASSERT_NO_FATAL_FAILURE(publish());
    auto& row = view.object_details.rows[1];
    row.editor = ObjectDetailsEditorKind::door_state;
    row.authored_field = 0;
    row.authored_schema = 3;
    row.authored_member = 7;
    row.edit_min = 0;
    row.edit_max = 2;
    auto* authoring = backend.server_authoring();
    ASSERT_NE(authoring, nullptr);
    const auto epoch = object_mutation_state().epoch;
    for (int state = 0; state < 3; ++state) {
        view.object_details.rows[1].edit_value = state;
        ASSERT_NO_FATAL_FAILURE(render());
        auto* button = document->QuerySelector(".object_details_cycle_state");
        ASSERT_NE(button, nullptr);
        auto click = capture_object_workbench_command_click(button, view, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        ASSERT_EQ(click->kind, ObjectWorkbenchCommandKind::door_state);
        auto stale = *click;
        --stale.details_publication;
        EXPECT_FALSE(execute_object_workbench_command_click(stale, view, workspace, backend, shell, command));
        EXPECT_TRUE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
        ASSERT_TRUE(authoring->integer_edit);
        EXPECT_EQ(authoring->integer_edit->rows.at(0).expected, state);
        EXPECT_EQ(authoring->integer_edit->rows.at(0).desired, (state + 1) % 3);
        authoring->integer_edit.reset();
    }
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientReceivedTextPanel, ScalarCheckboxCapturesBeforeSubmittingWithoutNativeWrites)
{
    ASSERT_NO_FATAL_FAILURE(publish());
    auto& row = view.object_details.rows[1];
    row.editor = ObjectDetailsEditorKind::boolean;
    row.authored_field = 0;
    row.authored_schema = 3;
    row.authored_member = 7;
    row.edit_value = 0;
    ASSERT_NO_FATAL_FAILURE(render());
    auto* checkbox = document->QuerySelector(".object_details_boolean");
    ASSERT_NE(checkbox, nullptr);
    auto click = capture_object_workbench_command_click(checkbox, view, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, ObjectWorkbenchCommandKind::boolean);
    auto stale = *click;
    --stale.details_publication;
    EXPECT_FALSE(execute_object_workbench_command_click(stale, view, workspace, backend, shell, command));
    const auto epoch = object_mutation_state().epoch;
    ASSERT_TRUE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
    auto* authoring = backend.server_authoring();
    ASSERT_NE(authoring, nullptr);
    ASSERT_TRUE(authoring->integer_edit);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_FALSE(authoring->pending);
    authoring->phase = BrowserAuthoringPhase::ready;
    authoring->world = 7;
    authoring->generation = 2;
    authoring->context.store_token = std::string(64, 'a');
    authoring->stream = 1;
    ASSERT_TRUE(advance_browser_integer_edits(*authoring, true, 1, error)) << error;
    ASSERT_TRUE(authoring->capture);
    ASSERT_EQ(authoring->capture->primitives.size(), 1u);
    const auto target = authoring->capture->primitives[0].target;
    EXPECT_EQ(target.owner, view.object_details.object);
    EXPECT_EQ(target.schema, 3u);
    EXPECT_EQ(target.field, 7u);
    authoring->outgoing.clear();
    nw::server::WorkspaceCaptureReply reply{authoring->capture->request, nw::server::WorkspaceCaptureStatus::ready, {}};
    auto& batch = reply.assignments.propsets;
    batch.world = 7;
    batch.generation = 2;
    batch.fields = {{target, nw::smalls::PropsetPrimitive::integer, true, 1, 0, 0, 1}};
    batch.expected.integers = batch.desired.integers = {0};
    batch.versions = {1};
    ASSERT_TRUE(accept_browser_captures(*authoring, {&reply, 1}, 2, error)) << error;
    ASSERT_TRUE(advance_browser_integer_edits(*authoring, true, 3, error)) << error;
    ASSERT_TRUE(authoring->pending);
    EXPECT_EQ(authoring->pending->assignments.propsets.desired.integers, std::vector<int32_t>{1});
    EXPECT_FALSE(authoring->integer_edit);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
}

TEST_F(ClientReceivedTextPanel, RefreshRestoresFieldNavigationWithoutValuesOrEditAuthority)
{
    ASSERT_NO_FATAL_FAILURE(publish());
    const std::string assignment = "profile_custom_label";
    const auto bind = [&] {
        view.object_details.rows[1].authored_assignment = {uint32_t(view.object_details.text.size()), uint32_t(assignment.size())};
        view.object_details.text += assignment;
    };
    bind();
    ASSERT_NO_FATAL_FAILURE(open());
    view.locstring_language = nw::LanguageID::french;
    view.locstring_feminine = true;
    const auto navigation = selected_object_workbench_assignment(view);
    ASSERT_TRUE(navigation);
    ASSERT_NO_FATAL_FAILURE(receive("Old value"));
    view.locstring_authoring.editable = true;
    view.locstring_authoring.request = 123;
    view.locstring_text_before = "Old value";
    clear_object_workbench_snapshots(view);
    ASSERT_NO_FATAL_FAILURE(publish());
    bind();
    // The selected field moved: navigation must use its declaration, not row 1.
    std::swap(view.object_details.rows[0], view.object_details.rows[1]);
    ASSERT_TRUE(restore_object_workbench_assignment(view, *navigation));
    EXPECT_EQ(view.locstring_row, 0u);
    EXPECT_EQ(view.locstring_language, nw::LanguageID::french);
    EXPECT_TRUE(view.locstring_feminine);
    EXPECT_FALSE(view.locstring_received);
    EXPECT_EQ(view.locstring_publication, 0u);
    EXPECT_FALSE(view.locstring_authoring.editable);
    EXPECT_EQ(view.locstring_authoring.request, 0u);
    EXPECT_TRUE(view.locstring_text_before.empty());
    const auto restored = selected_object_workbench_assignment(view);
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->field, navigation->field);
    EXPECT_GT(restored->publication, navigation->publication);
    auto* authoring = backend.server_authoring();
    ASSERT_NE(authoring, nullptr);
    authoring->phase = BrowserAuthoringPhase::ready;
    authoring->world = 7;
    authoring->generation = 2;
    authoring->context.store_token = std::string(64, 'a');
    authoring->stream = 1;
    advance_object_workbench_authoring(view, workspace, *authoring, 1);
    ASSERT_TRUE(authoring->capture);
    EXPECT_EQ(authoring->capture->texts[0].field, assignment);
    EXPECT_EQ(authoring->capture->texts[0].translation, nw::Language::to_runtime_id(nw::LanguageID::french, true));
    EXPECT_FALSE(view.locstring_authoring.editable);
    auto reference = *navigation;
    reference.translation = UINT32_MAX;
    ASSERT_TRUE(restore_object_workbench_assignment(view, reference));
    EXPECT_FALSE(view.locstring_language);
    EXPECT_FALSE(view.locstring_feminine);
    for (int invalid = 0; invalid < 3; ++invalid) {
        auto stale = *navigation;
        if (invalid == 0) { ++stale.owner.version; }
        if (invalid == 1) { stale.field = "removed_field"; }
        if (invalid == 2) { stale.translation = 1000; }
        EXPECT_FALSE(restore_object_workbench_assignment(view, stale));
        EXPECT_FALSE(view.locstring_language);
    }
}

TEST_F(ClientReceivedTextPanel, TypedCaptureEnablesExistingInputAndBlurQueuesOnlyServerIntent)
{
    Listener listener{*this};
    context->AddEventListener("blur", &listener, true);
    const auto cleanup = create_scope_exit([&] { context->RemoveEventListener("blur", &listener, true); });
    ASSERT_NO_FATAL_FAILURE(publish());
    const std::string assignment = "profile_custom_label";
    view.object_details.rows[1].authored_assignment = {uint32_t(view.object_details.text.size()), uint32_t(assignment.size())};
    view.object_details.text += assignment;
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_NO_FATAL_FAILURE(receive());
    auto* authoring = backend.server_authoring();
    ASSERT_NE(authoring, nullptr);
    authoring->phase = BrowserAuthoringPhase::ready;
    authoring->world = 7;
    authoring->generation = 2;
    authoring->context.store_token = std::string(64, 'a');
    authoring->stream = 1;
    advance_object_workbench_authoring(view, workspace, *authoring, 1);
    EXPECT_FALSE(view.locstring_authoring.editable);
    ASSERT_TRUE(authoring->capture);
    EXPECT_EQ(authoring->capture->texts[0].field, assignment);
    authoring->outgoing.clear();
    nw::server::WorkspaceCaptureReply reply{authoring->capture->request, nw::server::WorkspaceCaptureStatus::ready, {}};
    reply.assignments.propsets.world = 7;
    reply.assignments.propsets.generation = 2;
    reply.assignments.localized = {{{inspection.selection.object, 9, 0}, 3, true, true, "Captured", "Captured"}};
    ASSERT_TRUE(accept_browser_captures(*authoring, {&reply, 1}, 2, error)) << error;
    advance_object_workbench_authoring(view, workspace, *authoring, 3);
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, false));
    auto* input = field("object_locstring_text");
    ASSERT_NE(input, nullptr);
    EXPECT_FALSE(input->HasAttribute("disabled"));
    EXPECT_EQ(input->GetValue(), "Captured");
    const auto epoch = object_mutation_state().epoch;
    view.locstring_text_before = "Stale input";
    input->SetValue("Server edit");
    input->DispatchEvent(Rml::EventId::Blur, {});
    EXPECT_FALSE(authoring->pending);
    advance_object_workbench_authoring(view, workspace, *authoring, 3);
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, false));
    EXPECT_NE(document->GetElementById("object_locstring_unavailable")->GetInnerRML().find("captured value"), std::string::npos);
    input->SetValue("Server edit");
    input->DispatchEvent(Rml::EventId::Blur, {});
    ASSERT_TRUE(authoring->pending);
    EXPECT_EQ(authoring->pending->assignments.localized[0].desired, "Server edit");
    EXPECT_EQ(authoring->pending->assignments.localized[0].version, 3);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    EXPECT_TRUE(workspace.read_only);
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, false));
    EXPECT_TRUE(input->HasAttribute("disabled"));

    nw::server::WorkspaceOutcomeReply rejected;
    rejected.request = authoring->pending_key;
    rejected.outcome.status = nw::server::WorkspaceOutcomeStatus::rejected;
    rejected.outcome.diagnostic = "Another editor changed this field";
    authoring->outgoing.clear();
    const nw::server::WorkspaceServerMessage message = rejected;
    ASSERT_TRUE(accept_browser_authoring(*authoring, {&message, 1}, 4, error)) << error;
    authoring->outgoing.clear(); // The pump would send the acknowledgment first.
    advance_object_workbench_authoring(view, workspace, *authoring, 5);
    EXPECT_EQ(authoring->phase, BrowserAuthoringPhase::capturing);
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, false));
    EXPECT_NE(document->GetElementById("object_locstring_unavailable")->GetInnerRML().find("Another editor"), std::string::npos);
    reply.request = authoring->capture->request;
    authoring->outgoing.clear();
    ASSERT_TRUE(accept_browser_captures(*authoring, {&reply, 1}, 6, error)) << error;
    advance_object_workbench_authoring(view, workspace, *authoring, 7);
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, false));
    EXPECT_FALSE(input->HasAttribute("disabled"));
    EXPECT_NE(document->GetElementById("object_locstring_unavailable")->GetInnerRML().find("Another editor"), std::string::npos);
}
#endif

TEST_F(ClientReceivedTextPanel, HomeModuleUsesTheSamePanelWithoutNativeAuthority)
{
    auto* module = nw::kernel::objects().make<nw::Module>();
    ASSERT_NE(module, nullptr);
    module->name.add(nw::LanguageID::english, "Local module name");
    inspection.selection.object = module->handle();
    workspace.open_or_replace_tab("home", "Home", WorkspaceTabKind::home, "");
    command.active_tab_id = workspace.active_tab_id();
    const auto epoch = object_mutation_state().epoch;
    ASSERT_NO_FATAL_FAILURE(publish());
    BrowserViewState home_browser;
    std::string home_markup;
    ASSERT_TRUE(append_workspace_home_start_markup(home_markup, home_browser, backend, {}, "test", std::string_view{view.object_title}));
    EXPECT_NE(home_markup.find("Server title"), home_markup.npos);
    EXPECT_EQ(home_markup.find("Local module name"), home_markup.npos);
    home_markup.clear();
    ASSERT_TRUE(append_workspace_home_start_markup(home_markup, home_browser, backend, {}, "test", std::string_view{}));
    EXPECT_NE(home_markup.find("id=\"workspace_home_title\"></div>"), home_markup.npos);
    ASSERT_NO_FATAL_FAILURE(render());
    EXPECT_NE(document->QuerySelector(".object_workbench_tab[data-surface='haks']"), nullptr);
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_NO_FATAL_FAILURE(receive("Server Module name"));
    ASSERT_NE(field("object_locstring_text"), nullptr);
    EXPECT_EQ(field("object_locstring_text")->GetValue(), "Server Module name");
    EXPECT_TRUE(field("object_locstring_text")->HasAttribute("disabled"));
    ASSERT_TRUE(select_locstring_source(-1));
    EXPECT_EQ(field("object_locstring_strref")->GetValue(), "2");
    field("object_locstring_strref")->SetValue("42");
    field("object_locstring_strref")->DispatchEvent(Rml::EventId::Change, {});
    field("object_locstring_strref")->DispatchEvent(Rml::EventId::Blur, {});
    EXPECT_EQ(module->name.get(nw::LanguageID::english), "Local module name");
    EXPECT_EQ(module->name.strref(), UINT32_MAX);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    auto* back = document->QuerySelector(".object_workbench_surface_button[data-surface='details']");
    ASSERT_NE(back, nullptr);
    auto click = capture_object_workbench_click(back, {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::details);
}

TEST_F(ClientReceivedTextPanel, ExistingTemplateDisplaysLoadingAndOwnedValuesWithMutationsDisabled)
{
    const auto objects = nw::kernel::objects().object_count();
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_NO_FATAL_FAILURE(open());
    EXPECT_TRUE(document->GetElementById("object_locstring_unavailable")->IsClassSet("active"));
    EXPECT_NE(document->GetElementById("object_locstring_unavailable")->GetInnerRML().find("Loading text"), std::string::npos);
    EXPECT_FALSE(document->GetElementById("object_locstring_language")->HasAttribute("disabled"));
    ASSERT_NE(field("object_locstring_text"), nullptr);
    EXPECT_TRUE(field("object_locstring_text")->HasAttribute("disabled"));
    EXPECT_TRUE(field("object_locstring_strref")->HasAttribute("disabled"));
    ASSERT_NO_FATAL_FAILURE(receive());
    EXPECT_EQ(field("object_locstring_text")->GetValue(), "Remote <inline>");
    ASSERT_TRUE(select_locstring_source(-1));
    EXPECT_EQ(field("object_locstring_strref")->GetValue(), "2");
    EXPECT_EQ(document->GetElementById("object_locstring_resolved")->GetInnerRML(), "Remote &lt;resolved&gt;");
    EXPECT_NE(document->GetElementById("object_locstring_resolved")->GetInnerRML(), "Bard");
    EXPECT_EQ(nw::kernel::objects().object_count(), objects);
    EXPECT_EQ(workspace.undo_count(), 0u);
    auto* back = document->QuerySelector(".object_workbench_surface_button[data-surface='details']");
    ASSERT_NE(back, nullptr);
    auto click = capture_object_workbench_click(back, {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(click);
    apply_object_workbench_click(*click, document, view, workspace, backend, shell, command);
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::details);
    EXPECT_FALSE(selected_object_workbench_text(view));
}

TEST_F(ClientReceivedTextPanel, SourceGenderAndKeyboardChangeOnlySelectedDemand)
{
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_TRUE(select_locstring_source(int32_t(nw::LanguageID::french)));
    EXPECT_FALSE(view.locstring_choose_source);
    ASSERT_NO_FATAL_FAILURE(receive("Texte"));
    Listener listener{*this};
    context->AddEventListener("click", &listener, false);
    const auto cleanup = create_scope_exit([&] { context->RemoveEventListener("click", &listener, false); });
    auto* gender = document->GetElementById("object_locstring_gender_toggle");
    ASSERT_NE(gender, nullptr);
    gender->DispatchEvent("click", {});
    EXPECT_TRUE(view.locstring_feminine);
    EXPECT_EQ(selected_object_workbench_text(view), (WorkbenchTextSelection{inspection.selection.object, 700, nw::LanguageID::french, true}));
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    EXPECT_TRUE(field("object_locstring_text")->GetValue().empty()); // Previous masculine value is stale.
    ASSERT_NO_FATAL_FAILURE(receive("Texte féminin"));
    EXPECT_EQ(field("object_locstring_text")->GetValue(), "Texte féminin");
    auto* source_field = document->GetElementById("object_locstring_language");
    ASSERT_TRUE(source_field->Focus());
    SDL_KeyboardEvent key{};
    key.key = SDLK_DOWN;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_TRUE(view.object_details_combobox.is_active());
    key.key = SDLK_RETURN;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::content_changed);
    EXPECT_EQ(view.locstring_language, nw::LanguageID::german);
    EXPECT_FALSE(view.locstring_feminine);
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientReceivedTextPanel, OldFieldAndSourceCapturesRejectReplacedPublicationAndOldDom)
{
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_NO_FATAL_FAILURE(render());
    auto* button = document->QuerySelector(".object_workbench_surface_button[data-surface='locstring']");
    ASSERT_NE(button, nullptr);
    auto old = capture_object_workbench_click(button, {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(old);
    ASSERT_NO_FATAL_FAILURE(publish());
    apply_object_workbench_click(*old, document, view, workspace, backend, shell, command);
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::details);
    auto stale_dom = capture_object_workbench_click(button, {}, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(stale_dom);
    apply_object_workbench_click(*stale_dom, document, view, workspace, backend, shell, command);
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::details);
    ASSERT_NO_FATAL_FAILURE(open());
    auto* source_field = document->GetElementById("object_locstring_language");
    const auto captured = capture_object_workbench_combo_click(source_field, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
    ASSERT_TRUE(captured);
    ASSERT_EQ(captured->kind, ObjectWorkbenchComboKind::locstring_source_open);
    for (int invalid = 0; invalid < 5; ++invalid) {
        auto click = *captured;
        if (invalid == 0) { ++click.details_publication; }
        if (invalid == 1) { ++click.authored_field; }
        if (invalid == 2) { ++click.object.version; }
        if (invalid == 3) { ++click.service_generation; }
        if (invalid == 4) { ++click.property->row; }
        EXPECT_EQ(apply_object_workbench_combo_click(click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::none);
    }
    const auto publication = view.object_details_publication;
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_NO_FATAL_FAILURE(open());
    auto click = *captured;
    EXPECT_EQ(apply_object_workbench_combo_click(click, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::none);
    ASSERT_TRUE(select_locstring_source(int32_t(nw::LanguageID::french)));
    Listener listener{*this};
    context->AddEventListener("click", &listener, false);
    const auto cleanup = create_scope_exit([&] { context->RemoveEventListener("click", &listener, false); });
    auto* gender = document->GetElementById("object_locstring_gender_toggle");
    gender->SetAttribute("data-publication", std::to_string(publication));
    gender->DispatchEvent("click", {});
    EXPECT_FALSE(view.locstring_feminine);
}

TEST_F(ClientReceivedTextPanel, CollidingNativeItemAndForcedInputEventsCannotReadOrWriteLocalText)
{
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    item->name.set_strref(1000);
    item->name.add(nw::LanguageID::english, "Local authored name");
    inspection.selection.object = item->handle();
    smalls_rmlui_host().publish_active_object(item->handle());
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_NO_FATAL_FAILURE(open());
    EXPECT_TRUE(field("object_locstring_text")->GetValue().empty());
    ASSERT_NO_FATAL_FAILURE(receive("Only server text"));
    EXPECT_EQ(field("object_locstring_text")->GetValue(), "Only server text");
    Listener listener{*this};
    context->AddEventListener("change", &listener, false);
    context->AddEventListener("blur", &listener, true);
    const auto cleanup = create_scope_exit([&] {
        context->RemoveEventListener("change", &listener, false);
        context->RemoveEventListener("blur", &listener, true);
    });
    const auto epoch = object_mutation_state().epoch;
    const Rml::Dictionary params{{Rml::String{"linebreak"}, Rml::Variant{true}}};
    field("object_locstring_text")->SetValue("Must not write");
    field("object_locstring_text")->DispatchEvent("change", params);
    field("object_locstring_text")->DispatchEvent("blur", {});
    ASSERT_TRUE(select_locstring_source(-1)); // Ignores a fabricated draft in a disabled field.
    field("object_locstring_strref")->SetValue("99");
    field("object_locstring_strref")->DispatchEvent("change", params);
    field("object_locstring_strref")->DispatchEvent("blur", {});
    EXPECT_EQ(item->name.get(nw::LanguageID::english), "Local authored name");
    EXPECT_EQ(item->name.strref(), 1000u);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    EXPECT_TRUE(shell.output_lines.empty());
}

TEST_F(ClientReceivedTextPanel, AbsentEmptyAndErrorStatesStayDistinctAndEscaped)
{
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_NO_FATAL_FAILURE(open());
    ASSERT_NO_FATAL_FAILURE(receive("", false));
    EXPECT_EQ(field("object_locstring_text")->GetAttribute<Rml::String>("placeholder", ""), "No authored text for this language");
    ASSERT_NO_FATAL_FAILURE(receive("", true));
    EXPECT_EQ(field("object_locstring_text")->GetAttribute<Rml::String>("placeholder", ""), "Empty authored text");
    view.locstring_received.reset();
    view.locstring_diagnostic = "Failed <unexpected> & invalid";
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    EXPECT_EQ(document->GetElementById("object_locstring_unavailable")->GetInnerRML(), "Failed &lt;unexpected&gt; &amp; invalid");
    EXPECT_EQ(document->QuerySelector("unexpected"), nullptr);
    EXPECT_FALSE(document->GetElementById("object_locstring_language")->HasAttribute("disabled"));
    ASSERT_TRUE(select_locstring_source(int32_t(nw::LanguageID::french)));
    EXPECT_EQ(view.locstring_language, nw::LanguageID::french);
}

#ifdef ROLLNW_WITH_SERVER
TEST_F(ClientReceivedTextPanel, PlainStringControlQueuesInlineDraftAndRejectsStalePublication)
{
    Listener listener{*this};
    context->AddEventListener("blur", &listener, true);
    context->AddEventListener("change", &listener, true);
    const auto cleanup = create_scope_exit([&] {
        context->RemoveEventListener("blur", &listener, true);
        context->RemoveEventListener("change", &listener, true);
    });
    ASSERT_NO_FATAL_FAILURE(publish());
    auto& row = view.object_details.rows[1];
    row.editor = ObjectDetailsEditorKind::plain_string;
    row.authored_field = 0;
    const std::string assignment = "custom_tag";
    row.authored_assignment = {uint32_t(view.object_details.text.size()), uint32_t(assignment.size())};
    view.object_details.text += assignment;
    const std::string expected{view.object_details.text_view(row.value)};
    ASSERT_NO_FATAL_FAILURE(render());
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->QuerySelector(".object_details_plain_string"));
    ASSERT_NE(input, nullptr);
    EXPECT_EQ(input->GetTagName(), "input");
    ASSERT_TRUE(input->Focus());
    input->SetValue("inline_tag");
    const auto epoch = object_mutation_state().epoch;
    Rml::Dictionary change_params;
    change_params["linebreak"] = true;
    input->DispatchEvent("change", change_params);
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(authoring && authoring->string_edit);
    EXPECT_EQ(authoring->string_edit->field, assignment);
    EXPECT_EQ(authoring->string_edit->expected, expected);
    EXPECT_EQ(authoring->string_edit->desired, "inline_tag");
    authoring->string_edit.reset();
    ASSERT_TRUE(input->Focus());
    input->SetAttribute("data-publication", "0");
    SDL_KeyboardEvent key{};
    key.key = SDLK_RETURN;
    key.mod = SDL_KMOD_CTRL;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::none);
    EXPECT_FALSE(authoring->string_edit);
    input->SetAttribute("data-publication", std::to_string(view.object_details_publication));
    input->SetValue("Blur draft");
    input->DispatchEvent("blur", {});
    ASSERT_TRUE(authoring->string_edit);
    EXPECT_EQ(authoring->string_edit->desired, "Blur draft");
    authoring->string_edit.reset();
    ASSERT_TRUE(input->Focus());
    input->SetValue("Cancel this draft");
    key.key = SDLK_ESCAPE;
    key.mod = 0;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_FALSE(authoring->string_edit);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientReceivedTextPanel, CommentsTabQueuesMultilineDraftAndRejectsStalePublication)
{
    Listener listener{*this};
    context->AddEventListener("blur", &listener, true);
    const auto cleanup = create_scope_exit([&] { context->RemoveEventListener("blur", &listener, true); });
    ASSERT_NO_FATAL_FAILURE(publish());
    auto& details = view.object_details;
    const auto append_slice = [&](std::string_view text) {
        PropertyTextSlice slice{uint32_t(details.text.size()), uint32_t(text.size())};
        details.text += text;
        return slice;
    };
    details.comment.present = true;
    details.comment.editable = true;
    details.comment.label = append_slice("Comments");
    details.comment.value = append_slice("Initial comment");
    details.comment.authored_assignment = append_slice("object_comment");
    ASSERT_NO_FATAL_FAILURE(select_surface(ObjectWorkbenchSurface::comments));
    ASSERT_NO_FATAL_FAILURE(render());
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(document->GetElementById("object_comments_input"));
    ASSERT_NE(input, nullptr);
    EXPECT_EQ(input->GetTagName(), "textarea");
    EXPECT_FALSE(input->HasAttribute("disabled"));
    EXPECT_EQ(input->GetValue(), "Initial comment");
    ASSERT_TRUE(input->Focus());
    input->SetValue("Notes\n日本語");
    SDL_KeyboardEvent key{};
    key.key = SDLK_RETURN;
    key.mod = SDL_KMOD_CTRL;
    const auto epoch = object_mutation_state().epoch;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(authoring && authoring->string_edit);
    EXPECT_EQ(authoring->string_edit->field, "object_comment");
    EXPECT_EQ(authoring->string_edit->expected, "Initial comment");
    EXPECT_EQ(authoring->string_edit->desired, "Notes\n日本語");
    authoring->string_edit.reset();
    input->SetAttribute("data-publication", "0");
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::none);
    EXPECT_FALSE(authoring->string_edit);
    input->SetAttribute("data-publication", std::to_string(view.object_details_publication));
    input->SetValue("Blur comment\nLine 2");
    input->DispatchEvent("blur", {});
    ASSERT_TRUE(authoring->string_edit);
    EXPECT_EQ(authoring->string_edit->desired, "Blur comment\nLine 2");
    authoring->string_edit.reset();
    ASSERT_TRUE(input->Focus());
    input->SetValue("Cancel comment");
    key.key = SDLK_ESCAPE;
    key.mod = 0;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_FALSE(authoring->string_edit);
    EXPECT_EQ(input->GetValue(), "Initial comment");
    std::string error;
    ASSERT_TRUE(retire_object_workbench_details(view, error)) << error;
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    EXPECT_TRUE(input->HasAttribute("disabled"));
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
}
#endif

#ifdef ROLLNW_WITH_SERVER
TEST_F(ClientReceivedTextPanel, VariableValuesQueueServerDraftAndRejectStaleDomWithoutNativeWrites)
{
    ASSERT_NO_FATAL_FAILURE(publish());
    ASSERT_NO_FATAL_FAILURE(select_surface(ObjectWorkbenchSurface::variables));
    view.object_variables.object = inspection.selection.object;
    view.object_variables.status = ObjectVariableSnapshotStatus::ready;
    view.object_variables.read_only = true;
    view.object_variables.rows = {{{"score", ObjectVariableType::integer, 7}}};
    view.object_variables_publication = 23;
    invalidate_object_variable_render(view);
    ASSERT_NO_FATAL_FAILURE(render());
    Listener listener{*this};
    context->AddEventListener("blur", &listener, true);
    const auto cleanup = create_scope_exit([&] { context->RemoveEventListener("blur", &listener, true); });
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(document->QuerySelector(".object_variable_value"));
    ASSERT_NE(input, nullptr) << document->GetInnerRML();
    EXPECT_FALSE(input->HasAttribute("disabled"));
    EXPECT_FALSE(document->QuerySelector(".object_variable_name")->HasAttribute("disabled"));
    EXPECT_FALSE(document->GetElementById("object_variable_add")->HasAttribute("disabled"));
    const auto epoch = object_mutation_state().epoch;
    input->SetValue("8");
    input->DispatchEvent("blur", {});
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(authoring && authoring->variable_edit);
    EXPECT_EQ(authoring->variable_edit->owner, inspection.selection.object);
    EXPECT_EQ(authoring->variable_edit->publication, 23u);
    ASSERT_EQ(authoring->variable_edit->rows.size(), 1u);
    EXPECT_EQ(authoring->variable_edit->rows[0].expected.integer, 7);
    EXPECT_EQ(authoring->variable_edit->rows[0].desired.integer, 8);
    authoring->variable_edit.reset();
    input->SetAttribute("data-publication", "22");
    input->DispatchEvent("blur", {});
    EXPECT_FALSE(authoring->variable_edit);
    input->SetAttribute("data-publication", "23");
    input->SetValue("2147483648");
    input->DispatchEvent("blur", {});
    EXPECT_FALSE(authoring->variable_edit);
    input->SetValue("9");
    ASSERT_TRUE(input->Focus());
    SDL_KeyboardEvent key{};
    key.key = SDLK_ESCAPE;
    EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command), ObjectWorkbenchFieldKeyEffect::handled);
    EXPECT_FALSE(authoring->variable_edit);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
}
#endif

void ClientInventoryWorkbench::check_connected_inventory_drag(bool nested, bool standalone, bool composed)
{
    using namespace nw;
    using namespace nw::server;
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;
    ASSERT_TRUE(kernel::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* area = kernel::objects().make<Area>();
    auto* container = kernel::objects().load<Item>("x2_it_mbelt001");
    auto* child = kernel::objects().load<Item>("x2_it_mbelt001");
    ASSERT_TRUE(area && container && child);
    ASSERT_TRUE(make_container(*container));
    area->uuid = *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc");
    container->uuid = *uuids::uuid::from_string("22345678-1234-4234-8234-123456789abc");
    child->uuid = *uuids::uuid::from_string("32345678-1234-4234-8234-123456789abc");
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->tileset_resref = Resref{"tcn01"};
    area->name.add(LanguageID::english, "Inventory acceptance");
    if (nested) {
        ASSERT_TRUE(make_container(*child));
        auto* descendant = kernel::objects().load<Item>("x2_it_mbelt001");
        ASSERT_NE(descendant, nullptr);
        descendant->uuid = *uuids::uuid::from_string("42345678-1234-4234-8234-123456789abc");
        ASSERT_TRUE(child->inventory().add_item(descendant));
    }
    ASSERT_TRUE(container->inventory().add_item(child));
    area->items.push_back(container);
    nlohmann::json original;
    if (standalone) {
        ASSERT_TRUE(serialize(container, original, SerializationProfile::blueprint));
    } else {
        serialize(area, original);
    }
    kernel::objects().destroy(area->handle());
    const auto suffix = standalone ? "inventory_acceptance.uti.json" : "inventory_acceptance.caf.json";
    const auto path = project / "shared" / (standalone ? "blueprints" : "areas") / suffix;
    std::filesystem::create_directories(path.parent_path());
    {
        std::ofstream file{path};
        file << original.dump();
    }
    const auto disconnect = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"inventory", path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    auto& session = backend.server_session();
    auto* views = backend.server_views();
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(views && authoring);
    std::string error;
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (authoring->placement_edit && !advance_browser_placement_edits(*authoring, true, now(), error)) {
                ADD_FAILURE() << error;
                return false;
            }
            if (ready()) { return true; }
            if (session.phase == BrowserPhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        ADD_FAILURE() << session.diagnostic << " / " << views->diagnostic << " / " << authoring->diagnostic;
        return false;
    };
    const auto row = [&](uint64_t request) -> BrowserView* {
        const auto found = std::ranges::find(views->rows, request, &BrowserView::request);
        return found == views->rows.end() ? nullptr : &*found;
    };
    const auto install = [&](uint64_t request) {
        if (!await([&] { return row(request) && row(request)->phase == BrowserViewPhase::ready; })) { return false; }
        if (!install_browser_views(*views, {&request, 1}, now(), error)) {
            ADD_FAILURE() << error;
            return false;
        }
        return await([&] { return row(request) && row(request)->phase == BrowserViewPhase::live; });
    };
    const auto entry = std::ranges::find_if(session.catalog, [&](const auto& value) { return value.path.ends_with(suffix); });
    ASSERT_NE(entry, session.catalog.end());
    const auto resource = entry->id;
    const auto resource_path = entry->path;
    if (standalone) {
        workspace.open_tab("inventory", "Inventory acceptance", WorkspaceTabKind::preview).detail = resource_path;
    } else {
        workspace.open_area_tab(resource_path, "Inventory acceptance");
    }
    command.active_tab_id = workspace.active_tab_id();
    ASSERT_TRUE(await([&] { return views->discovered; }));
    ASSERT_TRUE(await([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; }));
    const auto manifest = backend.server_metadata().requests[0];
    ASSERT_NE(manifest, 0u);
    ASSERT_TRUE(begin_browser_authoring(*authoring, backend.server_metadata().world, backend.server_metadata().generations[0], now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; }));
    ObjectHandle owner{};
    uint64_t displayed_root = 0;
    render::viewer::PreviewRenderResources cpu_resources{nullptr};
    render::viewer::ViewerSession viewport{cpu_resources};
    BrowserAreaPresentation presentation;
    BrowserWorkbench composition;
    BrowserWorkbenchBindings ui;
    VirtualListHost lists;
    ObjectHandle placed{};
    std::optional<BrowserWorkbenchRestore> restoration;
    if (composed) {
        ASSERT_TRUE(nested && !standalone);
        ASSERT_TRUE(backend.read_only());
        workspace.read_only = true; // The shell disables native writes for server-backed tabs.
        ASSERT_TRUE(load_browser_workbench_bindings(kernel::runtime(), "toolset.ui", ui, error)) << error;
    }
    const auto release_composition = create_scope_exit([&] {
        if (!composed) { return; }
        if (backend.server_views() == views) {
            (void)cancel_browser_workbench(session, *views, viewport, presentation, view, workspace,
                bridge, lists, now(), composition, error);
        }
        viewport.clear();
    });
    const auto tick_composition = [&] {
        advance_browser_workbench_restore(restoration, composition, view, workspace);
        (void)advance_browser_workbench(session, *views, backend.server_metadata(), viewport, presentation,
            view, workspace, bridge, lists, ui, placed, now(), composition, nullptr,
            restoration ? &*restoration : nullptr);
        if (composition.reset_required || !composition.diagnostic.empty()) {
            ADD_FAILURE() << composition.diagnostic;
            return false;
        }
        return true;
    };
    const auto load_composed_page = [&] {
        const bool refreshing = displayed_root != 0;
        const auto selected_owner = composition.details.object;
        const auto displayed_text = view.object_details.text;
        if (refreshing) {
            if (!await([&] { return row(displayed_root) && row(displayed_root)->phase == BrowserViewPhase::invalid; })) { return false; }
            if (!row(displayed_root)->resync_requested) {
                ADD_FAILURE() << "Expected server resync after placement edit";
                return false;
            }
            restoration = capture_browser_workbench_restore(composition, view, workspace);
            if (!restoration) {
                ADD_FAILURE() << "Missing nested restoration intent";
                return false;
            }
            if (!cancel_browser_workbench(session, *views, viewport, presentation, view, workspace,
                    bridge, lists, now(), composition, error, nullptr, true)) { return false; }
            if (!close_browser_views(*views, {&displayed_root, 1}, now(), error)) { return false; }
        }
        if (!await([&] { return views->outgoing.empty(); })) { return false; }
        if (!open_browser_area(session, *views, resource, true, now(), displayed_root, error) || !install(displayed_root)) { return false; }
        const auto& snapshot = std::get<AreaViewSnapshot>(row(displayed_root)->snapshot);
        const auto member = std::ranges::find_if(snapshot.view.objects, [](const auto& value) { return value.object.type == ObjectType::item; });
        if (member == snapshot.view.objects.end()) { return false; }
        placed = member->object;
        auto scene = std::make_unique<render::viewer::PreviewScene>();
        scene->is_area = true;
        scene->owns_root_object = false;
        scene->external_object_identities = true;
        scene->area_objects = {placed};
        scene->area_render_scene = std::make_unique<render::viewer::AreaRenderScene>();
        scene->area_render_scene->rebuild(*scene);
        if (!viewport.install_prepared_area(scene, resource_path)) {
            ADD_FAILURE() << "CPU area scene installation failed";
            return false;
        }
        viewport.set_area_object_selection_enabled(true);
        if (!viewport.set_area_object_selection(placed)) {
            ADD_FAILURE() << "Server container could not be selected";
            return false;
        }
        presentation = {.area_request = displayed_root, .context = snapshot.context, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = snapshot.view.area};
        if (!capture_browser_area_selection(session, *views, viewport, presentation, resource_path, placed)) {
            ADD_FAILURE() << "Connected fixture root/scene binding is not current";
            return false;
        }
        if (refreshing) {
            if (!await([&] {
                    if (!tick_composition()) { return true; }
                    EXPECT_EQ(view.object_details.object, selected_owner);
                    EXPECT_EQ(view.object_details.text, displayed_text);
                    return !restoration && composition.inventory.phase == BrowserInventoryPhase::installed;
                })) { return false; }
            if (composition.reset_required || !composition.diagnostic.empty()) { return false; }
            EXPECT_EQ(composition.parents.size(), 1u);
            EXPECT_EQ(composition.details.object, selected_owner);
        } else {
            if (!await([&] { return tick_composition() && composition.details.phase == BrowserDetailsPhase::installed; })) { return false; }
            view.object_workbench_surface = ObjectWorkbenchSurface::inventory;
            if (!await([&] { return tick_composition() && composition.inventory.phase == BrowserInventoryPhase::installed; })) { return false; }
            const auto& rows = view.inventory_view.creature_inventory.inventory;
            if (rows.size() != 1) { return false; }
            view.inventory_view.creature_inventory_selection = int32_t(rows[0].source_index);
            owner = rows[0].item;
            view.inventory_navigation = InventoryItemNavigationClick{.kind = InventoryItemNavigationClick::Kind::edit,
                .surface = ObjectWorkbenchSurface::inventory,
                .owner = placed,
                .item = owner,
                .tab_id = workspace.active_tab_id(),
                .selection = view.inventory_view.creature_inventory_selection,
                .page = view.inventory_view.creature_inventory_page,
                .external = true,
                .details_publication = view.object_details_publication,
                .inventory_publication = view.inventory_view.presentation_generation};
            if (!await([&] { return tick_composition() && composition.details.phase == BrowserDetailsPhase::installed && composition.details.object == owner; })) { return false; }
            view.object_workbench_surface = ObjectWorkbenchSurface::inventory;
            if (!await([&] { return tick_composition() && composition.inventory.phase == BrowserInventoryPhase::installed; })) { return false; }
        }
        return view.inventory_view.creature_inventory.inventory.size() == 1;
    };
    const auto load_page = [&] {
        if (composed) { return load_composed_page(); }
        if (displayed_root) {
            if (!close_browser_views(*views, {&displayed_root, 1}, now(), error)) { return false; }
            if (!await([&] { return !row(displayed_root) || row(displayed_root)->phase == BrowserViewPhase::empty; })) { return false; }
        }
        uint64_t root_request = 0, page_request = 0, summary_request = 0, icon_request = 0;
        const bool opened = standalone
            ? open_browser_object(session, *views, resource, now(), root_request, error)
            : open_browser_area(session, *views, resource, true, now(), root_request, error);
        if (!opened || !install(root_request)) { return false; }
        displayed_root = root_request;
        if (standalone) {
            owner = std::get<ObjectViewSnapshot>(row(root_request)->snapshot).object;
        } else {
            const auto& snapshot = std::get<AreaViewSnapshot>(row(root_request)->snapshot);
            const auto selected = std::ranges::find_if(snapshot.view.objects, [](const auto& value) { return value.object.type == ObjectType::item; });
            if (selected == snapshot.view.objects.end()) {
                ADD_FAILURE() << "Missing container";
                return false;
            }
            owner = selected->object;
        }
        const WorkspaceInventorySelection selection{owner, 0};
        if (!open_browser_inventory_pages(session, *views, root_request, {&selection, 1}, now(), page_request, error) || !install(page_request)) { return false; }
        if (nested) {
            const auto parent_pages = std::get<InventoryPageSnapshot>(row(page_request)->snapshot);
            if (parent_pages.pages.size() != 1 || parent_pages.pages[0].items.size() != 1) { return false; }
            owner = parent_pages.pages[0].items[0].item;
            const WorkspaceInventorySelection nested_selection{owner, 0};
            const auto parent_request = page_request;
            if (!open_browser_inventory_pages(session, *views, parent_request, {&nested_selection, 1}, now(), page_request, error) || !install(page_request)) { return false; }
        }
        const auto pages = std::get<InventoryPageSnapshot>(row(page_request)->snapshot);
        if (pages.pages.size() != 1 || pages.pages[0].items.size() != 1) {
            ADD_FAILURE() << "Expected one carried item";
            return false;
        }
        const auto item = pages.pages[0].items[0].item;
        const NamedInspectionSelection summary{item, "inventory_item", 2};
        if (!open_browser_inventory_presentations(session, *views, page_request, manifest, {&summary, 1}, now(), summary_request, error) || !install(summary_request)) { return false; }
        std::vector<NamedInspection> summaries;
        if (!build_browser_presentations(*views, summary_request, summaries, error)) { return false; }
        if (!open_browser_item_icons(session, *views, page_request, 0, {&item, 1}, now(), icon_request, error) || !install(icon_request)) { return false; }
        const auto icons = std::get<ItemIconViewSnapshot>(row(icon_request)->snapshot);
        view.active_object_tab_id = workspace.active_tab_id();
        view.object_details.object = owner;
        view.object_details.external = true;
        view.object_details.status = ObjectDetailsStatus::ready;
        view.object_resource = resource_path;
        view.object_workbench_surface = ObjectWorkbenchSurface::inventory;
        return publish_selected_inventory_page(pages, summaries, icons, view.inventory_view, error);
    };
    ASSERT_TRUE(load_page()) << error << " details=" << int(composition.details.phase)
                             << " inventory=" << int(composition.inventory.phase)
                             << " root=" << displayed_root << " diagnostic=" << composition.diagnostic;
    auto& inventory = view.inventory_view;
    const auto initial = inventory.creature_inventory.inventory[0];
    const auto epoch = object_mutation_state().epoch;
    std::string markup;
    append_creature_inventory_markup(markup, inventory, object_workbench_target(view, workspace));
    document->SetInnerRML(markup);
    context->Update();
    auto drop = capture_drop(inventory, document->QuerySelector(".creature_inventory_item"), document->QuerySelector(".creature_inventory_board"));
    ASSERT_TRUE(drop);
    ASSERT_TRUE(apply_inventory_workbench_click(*drop, inventory, object_workbench_target(view, workspace), workspace, backend, shell, command));
    ASSERT_TRUE(authoring->placement_edit);
    const auto desired = authoring->placement_edit->rows[0].desired;
    ASSERT_TRUE(await([&] { return authoring->outcome && !authoring->pending && !authoring->acknowledgment; }));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(load_page()) << error;
    const auto moved = inventory.creature_inventory.inventory[0];
    const std::array slots{InventorySlot{moved.page, moved.row, moved.column}};
    std::array<std::pair<uint16_t, uint16_t>, 1> positions;
    ASSERT_TRUE(inventory_slots_to_xy(inventory.creature_inventory.row_count, slots, positions));
    EXPECT_EQ((InventoryPosition{positions[0].first, positions[0].second}), desired);
    ASSERT_TRUE(submit_browser_history(*authoring, false, now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->outcome && !authoring->pending && !authoring->acknowledgment; }));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(load_page()) << error;
    EXPECT_EQ(inventory.creature_inventory.inventory[0].row, initial.row);
    EXPECT_EQ(inventory.creature_inventory.inventory[0].column, initial.column);
    ASSERT_TRUE(submit_browser_history(*authoring, true, now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->outcome && !authoring->pending && !authoring->acknowledgment; }));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(load_page()) << error;
    EXPECT_EQ(inventory.creature_inventory.inventory[0].row, moved.row);
    EXPECT_EQ(inventory.creature_inventory.inventory[0].column, moved.column);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    backend.disconnect_workspace();
    nlohmann::json saved;
    {
        std::ifstream file{path};
        file >> saved;
    }
    auto& root = standalone ? original : original["items"][0];
    auto& first = root["components"]["inventory"][0];
    auto& destination = nested ? first["item"]["components"]["inventory"][0] : first;
    destination["position"] = {desired.x, desired.y};
    EXPECT_EQ(saved, original);
}

TEST_F(ClientInventoryWorkbench, ReceivedDragCommitsRefreshesUndoesAndSavesThroughOwnedServer)
{
    check_connected_inventory_drag(false);
}

TEST_F(ClientInventoryWorkbench, NestedReceivedDragUsesInstalledAncestorPagesAndPersistsByUuid)
{
    check_connected_inventory_drag(true);
}

TEST_F(ClientInventoryWorkbench, ConnectedWorkbenchRestoresNestedSelectionAfterMoveUndoAndRedo)
{
    check_connected_inventory_drag(true, false, true);
}

TEST_F(ClientInventoryWorkbench, StandaloneReceivedDragPersistsNativeBlueprintInventory)
{
    check_connected_inventory_drag(false, true);
}

TEST_F(ClientInventoryWorkbench, RefreshRestoresNestedGridUsingFreshNavigationPublications)
{
    using namespace nw;
    const ObjectHandle root{ObjectID{100}, ObjectType::item, 1};
    const ObjectHandle inner{ObjectID{101}, ObjectType::item, 1};
    const ObjectHandle leaf{ObjectID{102}, ObjectType::item, 1};
    workspace.read_only = true;
    workspace.active_tab()->detail = "areas/restore.caf.json";
    BrowserWorkbench current;
    current.target.object = root;
    current.target.area_request = 1;
    current.target.context.world = 7;
    current.target.catalog_generation = current.target.service_generation = 1;
    current.target.session_directory = "session-a";
    current.details.phase = BrowserDetailsPhase::installed;
    current.details.object = inner;
    current.parents.emplace_back();
    current.parents.back().inventory.object = root;
    current.parents.back().inventory.phase = BrowserInventoryPhase::installed;
    view.active_object_tab_id = workspace.active_tab_id();
    view.object_resource = workspace.active_tab()->detail;
    view.object_details.external = true;
    view.object_details.object = inner;
    view.object_details.status = ObjectDetailsStatus::ready;
    view.object_workbench_surface = ObjectWorkbenchSurface::inventory;
    view.inventory_view.creature_inventory_page = 1;
    view.inventory_view.creature_inventory_selection = 17;
    view.inventory_view.creature_inventory.inventory = {{.item = leaf, .source_index = 17, .page = 1}};
    auto restore = capture_browser_workbench_restore(current, view, workspace);
    ASSERT_TRUE(restore);
    ASSERT_EQ(restore->count, 1u);
    EXPECT_EQ(restore->edges[0].item, inner);
    current.parents.clear();
    current.details.object = root;
    view.object_details.object = root;
    view.object_details_publication = 30;
    view.object_workbench_surface = ObjectWorkbenchSurface::details;
    ASSERT_TRUE(advance_browser_workbench_restore(restore, current, view, workspace));
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::inventory);
    auto& inventory = view.inventory_view;
    inventory.presentation_generation = 40;
    inventory.creature_inventory = {};
    auto& grid = inventory.creature_inventory;
    grid.object = root;
    grid.read_only = true;
    grid.status = InventoryViewStatus::ready;
    grid.page_count = 2;
    grid.inventory = {{.item = inner, .source_index = 9}};
    current.inventory.phase = BrowserInventoryPhase::installed;
    current.inventory.presentation_generation = inventory.presentation_generation;
    ASSERT_TRUE(advance_browser_workbench_restore(restore, current, view, workspace));
    ASSERT_TRUE(view.inventory_navigation);
    EXPECT_EQ(view.inventory_navigation->item, inner);
    EXPECT_EQ(view.inventory_navigation->details_publication, 30u);
    EXPECT_EQ(view.inventory_navigation->inventory_publication, 40u);
    EXPECT_TRUE(inventory_item_navigation_current(*view.inventory_navigation, view, ui_v1_host()));
    // Normal workbench advancement consumes the edge and publishes the inner owner.
    view.inventory_navigation.reset();
    current.details.object = inner;
    view.object_details.object = inner;
    view.object_workbench_surface = ObjectWorkbenchSurface::details;
    ASSERT_TRUE(advance_browser_workbench_restore(restore, current, view, workspace));
    grid.object = inner;
    grid.selected_page = 0;
    grid.inventory.clear();
    ASSERT_TRUE(advance_browser_workbench_restore(restore, current, view, workspace));
    EXPECT_EQ(inventory.creature_inventory_page, 1);
    grid.selected_page = 1;
    grid.inventory = {{.item = leaf, .source_index = 17, .page = 1}};
    ASSERT_TRUE(advance_browser_workbench_restore(restore, current, view, workspace));
    EXPECT_FALSE(restore);
    EXPECT_EQ(inventory.creature_inventory_selection, 17);
    EXPECT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::inventory);
}

TEST_F(ClientInventoryWorkbench, RefreshRestorationYieldsToUserChangesAndMissingMembership)
{
    using namespace nw;
    const ObjectHandle root{ObjectID{100}, ObjectType::item, 1};
    const ObjectHandle inner{ObjectID{101}, ObjectType::item, 1};
    workspace.read_only = true;
    workspace.active_tab()->detail = "areas/restore.caf.json";
    for (int mode = 0; mode < 7; ++mode) {
        BrowserWorkbench current;
        current.target.object = root;
        current.target.area_request = 1;
        current.target.context.world = 7;
        current.details.phase = BrowserDetailsPhase::installed;
        current.details.object = inner;
        current.parents.emplace_back();
        current.parents.back().inventory.object = root;
        current.parents.back().inventory.phase = BrowserInventoryPhase::installed;
        view.active_object_tab_id = workspace.active_tab_id();
        view.object_resource = workspace.active_tab()->detail;
        view.object_details.external = true;
        view.object_details.object = inner;
        view.object_workbench_surface = ObjectWorkbenchSurface::inventory;
        view.inventory_view = {};
        view.inventory_navigation.reset();
        auto restore = capture_browser_workbench_restore(current, view, workspace);
        ASSERT_TRUE(restore);
        current.parents.clear();
        current.details.object = root;
        view.object_details.object = root;
        view.object_workbench_surface = ObjectWorkbenchSurface::details;
        ASSERT_TRUE(advance_browser_workbench_restore(restore, current, view, workspace));
        current.inventory.phase = BrowserInventoryPhase::installed;
        auto& grid = view.inventory_view.creature_inventory;
        grid.object = root;
        grid.read_only = true;
        grid.status = InventoryViewStatus::ready;
        grid.page_count = 2;
        if (mode == 0) { view.object_workbench_surface = ObjectWorkbenchSurface::appearance; }
        if (mode == 1) { view.inventory_navigation.emplace(); }
        if (mode == 2) { ++current.target.context.world; }
        if (mode == 3) { view.inventory_view.creature_inventory_page = 1; }
        if (mode == 5) { restore->count = restore->edges.size() + 1; }
        if (mode == 6) { restore->next = restore->count + 1; }
        // mode 4: the reacquired page no longer contains the selected child.
        EXPECT_FALSE(advance_browser_workbench_restore(restore, current, view, workspace));
        EXPECT_FALSE(restore);
        EXPECT_EQ(view.inventory_navigation.has_value(), mode == 1);
    }
    for (int mode = 0; mode < 5; ++mode) {
        SCOPED_TRACE(mode);
        const ObjectHandle owner{ObjectID{103}, ObjectType::creature, 1};
        BrowserWorkbench current;
        current.target.object = current.details.object = owner;
        current.target.area_request = 1;
        current.details.phase = BrowserDetailsPhase::installed;
        current.spells.phase = BrowserSpellsPhase::installed;
        view.inventory_navigation.reset();
        view.inventory_view = {};
        view.object_details.object = owner;
        view.object_workbench_surface = ObjectWorkbenchSurface::spells;
        auto& widget = view.creature_view;
        widget.creature_spell_selection.reset();
        widget.creature_spells = {};
        auto& spells = widget.creature_spells;
        spells.object = owner;
        spells.read_only = true;
        spells.status = CreatureSpellViewStatus::ready;
        spells.classes = {{1, {}, false}, {9, {}, false}};
        spells.metamagic = {{0, {}, false}, {2, {}, false}};
        spells.selected_class = 9;
        spells.selected_metamagic = 2;
        current.spells.presentation_generation = widget.creature_spell_generation;
        auto restore = capture_browser_workbench_restore(current, view, workspace);
        ASSERT_TRUE(restore && restore->spells);
        view.object_workbench_surface = ObjectWorkbenchSurface::details;
        spells.selected_class = 1;
        spells.selected_metamagic = 0;
        ASSERT_TRUE(advance_browser_workbench_restore(restore, current, view, workspace));
        ASSERT_TRUE(restore);
        if (mode == 1) { widget.creature_spell_selection = CreatureSpellSelection{1, 0}; }
        if (mode == 2) { spells.classes.pop_back(); }
        if (mode == 3) { spells.metamagic.pop_back(); }
        if (mode == 4) { view.object_workbench_surface = ObjectWorkbenchSurface::appearance; }
        EXPECT_EQ(advance_browser_workbench_restore(restore, current, view, workspace), mode == 0);
        if (mode == 0) {
            ASSERT_TRUE(widget.creature_spell_selection);
            EXPECT_EQ(*widget.creature_spell_selection, (CreatureSpellSelection{9, 2}));
            spells.selected_class = 9;
            spells.selected_metamagic = 2;
            widget.creature_spell_selection.reset();
            EXPECT_TRUE(advance_browser_workbench_restore(restore, current, view, workspace));
        }
        EXPECT_FALSE(restore);
    }
}

TEST_F(ClientExternalWorkbench, ReceivedClassLevelClickQueuesGuardedEditWithoutNativeCreature)
{
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote creature", view, workspace, error)) << error;
    view.object_workbench_surface = ObjectWorkbenchSurface::classes;
    const auto remote = inspection.selection.object;
    ASSERT_FALSE(nw::kernel::objects().valid(remote));
    auto& widget = view.creature_view;
    auto& snapshot = widget.creature_class_presentation;
    snapshot = {.object = remote, .status = ObjectDetailsStatus::ready, .read_only = true};
    CreatureClassPresentationRow row;
    row.slot = 3;
    row.level = 20;
    row.minimum_level = 1;
    row.maximum_level = 60;
    row.class_id = 10;
    row.authored_schema = 2;
    row.authored_level_field = 3;
    row.authored_identity_field = 4;
    row.level_editable = true;
    snapshot.rows = {row};
    widget.creature_class_publication = 5;
    auto* authoring = backend.server_authoring();
    ASSERT_NE(authoring, nullptr);
    authoring->phase = BrowserAuthoringPhase::ready;
    document->SetInnerRML("<button class='creature_class_level_adjust' data-slot='3' data-delta='1' id='level'>+</button>");
    const auto target = object_workbench_target(view, workspace);
    auto click = capture_creature_workbench_command_click(document->GetElementById("level"), widget, target, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, CreatureWorkbenchCommandKind::class_level);
    ASSERT_TRUE(execute_creature_workbench_command_click(*click, widget, target, workspace, backend, shell, command));
    ASSERT_TRUE(authoring->integer_edit);
    const auto& edit = *authoring->integer_edit;
    ASSERT_EQ(edit.rows.size(), 1u);
    EXPECT_EQ(edit.rows[0].expected, 20);
    EXPECT_EQ(edit.rows[0].desired, 21);
    EXPECT_EQ(edit.rows[0].element, 3u);
    ASSERT_EQ(edit.dependencies.size(), 1u);
    EXPECT_EQ(edit.dependencies[0].expected, 10);
    EXPECT_EQ(edit.dependencies[0].target.field, 4u);
    EXPECT_TRUE(current_creature_class_edits(edit, widget, target));
    snapshot.rows[0].class_id = 4;
    EXPECT_FALSE(current_creature_class_edits(edit, widget, target));
    snapshot.rows[0].class_id = 10;
    authoring->integer_edit.reset();
    const CommandInvocation invocation{"object.creature.adjust_class_level", {CommandArg::positional_string("3"), CommandArg::positional_string("-1")}};
    EXPECT_EQ(submit_creature_class_level_commands(widget, target, workspace, backend, shell, invocation, command).status, CommandStatus::pending);
    ASSERT_TRUE(authoring->integer_edit);
    EXPECT_EQ(authoring->integer_edit->rows[0].desired, 19);
    EXPECT_EQ(submit_creature_class_level_commands(widget, target, workspace, backend, shell, invocation, command).status, CommandStatus::rejected);
    authoring->integer_edit.reset();
    backend.bind_server_class_commands([&](const CommandInvocation& invocation, CommandContext& context) {
        return submit_creature_class_level_commands(widget, target, workspace, backend, shell, invocation, context);
    });
    // This synthetic widget has no attached server. Console routing must deny it
    // rather than falling through to the local Creature edit implementation.
    EXPECT_EQ(backend.console_execute("object.creature.adjust_class_level 3 1", command).status, CommandStatus::rejected);
    EXPECT_FALSE(authoring->integer_edit);
    click = capture_creature_workbench_command_click(document->GetElementById("level"), widget, target, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ++widget.creature_class_publication;
    EXPECT_FALSE(execute_creature_workbench_command_click(*click, widget, target, workspace, backend, shell, command));
    EXPECT_FALSE(authoring->integer_edit);
    document->SetInnerRML("<button class='creature_class_remove' data-slot='3' id='remove'>Remove</button>");
    snapshot.rows[0].removable = true;
    click = capture_creature_workbench_command_click(document->GetElementById("remove"), widget, target, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, CreatureWorkbenchCommandKind::remove_class);
    ASSERT_TRUE(execute_creature_workbench_command_click(*click, widget, target, workspace, backend, shell, command));
    ASSERT_TRUE(authoring->integer_edit);
    const auto removal = *authoring->integer_edit;
    ASSERT_EQ(removal.rows.size(), 2u);
    EXPECT_TRUE(removal.dependencies.empty());
    EXPECT_EQ(removal.rows[0].expected, 20);
    EXPECT_EQ(removal.rows[0].desired, 0);
    EXPECT_EQ(removal.rows[1].expected, 10);
    EXPECT_EQ(removal.rows[1].desired, -1);
    EXPECT_TRUE(current_creature_class_edits(removal, widget, target));
    snapshot.rows[0].removable = false;
    EXPECT_FALSE(current_creature_class_edits(removal, widget, target));
    authoring->integer_edit.reset();
    EXPECT_FALSE(execute_creature_workbench_command_click(*click, widget, target, workspace, backend, shell, command));
    snapshot.rows[0].removable = true;
    ++widget.creature_class_publication;
    EXPECT_FALSE(current_creature_class_edits(removal, widget, target));
    EXPECT_FALSE(execute_creature_workbench_command_click(*click, widget, target, workspace, backend, shell, command));
    const CommandInvocation remove{"object.creature.remove_class", {CommandArg::positional_string("3")}};
    EXPECT_EQ(submit_creature_class_level_commands(widget, target, workspace, backend, shell, remove, command).status, CommandStatus::pending);
    ASSERT_TRUE(authoring->integer_edit);
    EXPECT_EQ(authoring->integer_edit->rows.size(), 2u);
    authoring->integer_edit.reset();
    for (const auto& invalid : std::vector<CommandInvocation>{
             {"unknown", remove.args},
             {"object.creature.remove_class", {}},
             {"object.creature.remove_class", {CommandArg::positional_string("3"), CommandArg::positional_string("1")}},
             {"object.creature.remove_class", {CommandArg::positional_string("-1")}},
             {"object.creature.remove_class", {CommandArg::positional_string("3x")}},
             {"object.creature.remove_class", {CommandArg::positional_string("0")}}}) {
        EXPECT_EQ(submit_creature_class_level_commands(widget, target, workspace, backend, shell, invalid, command).status, CommandStatus::rejected);
        EXPECT_FALSE(authoring->integer_edit);
    }
    EXPECT_EQ(backend.console_execute("object.creature.remove_class 3", command).status, CommandStatus::rejected);
    snapshot.rows[0].choice_source = 7;
    snapshot.rows[0].choice_property = 4;
    const CommandInvocation replace{"object.creature.set_class", {CommandArg::positional_string("3"), CommandArg::positional_string("2")}};
    ASSERT_EQ(submit_creature_class_level_commands(widget, target, workspace, backend, shell, replace, command).status, CommandStatus::pending);
    ASSERT_TRUE(authoring->integer_edit);
    const auto replacement = *authoring->integer_edit;
    ASSERT_EQ(replacement.rows.size(), 1u);
    EXPECT_EQ(replacement.rows[0].target.field, 4u);
    EXPECT_EQ(replacement.rows[0].expected, 10);
    EXPECT_EQ(replacement.rows[0].desired, 2);
    ASSERT_EQ(replacement.dependencies.size(), 1u);
    EXPECT_EQ(replacement.dependencies[0].expected, 20);
    EXPECT_TRUE(current_creature_class_edits(replacement, widget, target));
    EXPECT_EQ(submit_creature_class_level_commands(widget, target, workspace, backend, shell, replace, command).status, CommandStatus::rejected);
    authoring->integer_edit.reset();
    ++snapshot.rows[0].level;
    EXPECT_FALSE(current_creature_class_edits(replacement, widget, target));
    --snapshot.rows[0].level;
    for (const auto& invalid : {"-1", "2x", "2147483648", ""}) {
        const CommandInvocation bad{"object.creature.set_class", {CommandArg::positional_string("3"), CommandArg::positional_string(invalid)}};
        EXPECT_EQ(submit_creature_class_level_commands(widget, target, workspace, backend, shell, bad, command).status, CommandStatus::rejected);
        EXPECT_FALSE(authoring->integer_edit);
    }
    EXPECT_EQ(backend.console_execute("object.creature.set_class 3 2", command).status, CommandStatus::rejected);
    auto empty = snapshot.rows[0];
    empty.slot = 1;
    empty.class_id = -1;
    empty.level = 0;
    empty.level_editable = empty.removable = false;
    empty.choice_property = 2;
    snapshot.available_slots = {empty};
    for (const bool adding : {false, true}) {
        const auto& chosen = adding ? snapshot.available_slots[0] : snapshot.rows[0];
        std::string markup;
        append_creature_classes_markup(markup, widget, target);
        document->SetInnerRML("<div id='object_workbench' style='position:relative;display:block;width:600px;height:400px;'>" + markup
            + "<div id='creature_class_options' class='combobox_options combobox_popup'></div></div>");
        context->Update();
        auto* field = document->GetElementById("creature_class_field_" + std::to_string(chosen.slot));
        ASSERT_NE(field, nullptr);
        EXPECT_FALSE(field->HasAttribute("disabled"));
        field->SetProperty("width", "200px");
        field->SetProperty("height", "30px");
        context->Update();
        auto combo = capture_object_workbench_combo_click(field, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
        ASSERT_TRUE(combo);
        if (adding) {
            const CommandInvocation add{"object.creature.add_class", {}};
            authoring->phase = BrowserAuthoringPhase::disabled;
            EXPECT_EQ(submit_workbench_class_commands(document, view, workspace, backend, shell, add, command).status, CommandStatus::rejected);
            authoring->phase = BrowserAuthoringPhase::ready;
            const CommandInvocation invalid_add{"object.creature.add_class", {CommandArg::positional_string("2")}};
            EXPECT_EQ(submit_workbench_class_commands(document, view, workspace, backend, shell, invalid_add, command).status, CommandStatus::rejected);
            ASSERT_EQ(submit_workbench_class_commands(document, view, workspace, backend, shell, add, command).status, CommandStatus::success);
            EXPECT_FALSE(authoring->integer_edit);
        } else {
            ASSERT_EQ(apply_object_workbench_combo_click(*combo, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::class_opened);
        }
        ASSERT_TRUE(sync_object_details_combobox(document, view, workspace, true));
        auto* popup = document->GetElementById("creature_class_options");
        EXPECT_NE(popup->GetInnerRML().find("Loading choices"), std::string::npos);
        EXPECT_EQ(popup->QuerySelector(".combobox_option"), nullptr);
        WorkbenchIntegerChoices choices;
        choices.selection = {remote, chosen.choice_source, chosen.choice_property};
        choices.current = 0;
        choices.options = {{0, "Unchanged", 0, 2}, {5, "New class", 2, 2}};
        const BrowserIntegerAssignment identity{{remote, chosen.authored_schema, chosen.authored_identity_field}, chosen.class_id, chosen.class_id, uint32_t(chosen.slot)};
        const BrowserIntegerAssignment level{{remote, chosen.authored_schema, chosen.authored_level_field}, chosen.level, chosen.level, uint32_t(chosen.slot)};
        choices.rows = {identity, level, identity, level};
        choices.rows[2].desired = 4;
        choices.rows[3].desired = adding ? 1 : chosen.level;
        view.object_details_choices = std::move(choices);
        view.object_details_choices_publication = widget.creature_class_publication;
        ASSERT_TRUE(sync_object_details_combobox(document, view, workspace, true));
        context->Update();
        auto* option = popup->QuerySelector(".combobox_option[data-key='5']");
        ASSERT_NE(option, nullptr);
        combo = capture_object_workbench_combo_click(option, view, workspace, backend.module_generation(), nw::kernel::resman().generation());
        ASSERT_TRUE(combo);
        auto stale = *combo;
        ++widget.creature_class_publication;
        EXPECT_EQ(apply_object_workbench_combo_click(stale, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::none);
        --widget.creature_class_publication;
        ASSERT_EQ(apply_object_workbench_combo_click(*combo, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::class_selected);
        ASSERT_TRUE(authoring->integer_edit);
        EXPECT_TRUE(current_creature_class_edits(*authoring->integer_edit, widget, target));
        EXPECT_EQ(authoring->integer_edit->rows[0].desired, 4);
        EXPECT_EQ(authoring->integer_edit->rows[1].desired, adding ? 1 : 20);
        EXPECT_FALSE(view.creature_class_choice);
        authoring->integer_edit.reset();
    }
    EXPECT_FALSE(nw::kernel::objects().valid(remote));
}

TEST_F(ClientExternalWorkbench, ReceivedFeatClickQueuesArrayWithoutNativeCreature)
{
    ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Remote creature", view, workspace, error)) << error;
    const auto remote = inspection.selection.object;
    ASSERT_FALSE(nw::kernel::objects().valid(remote));
    auto& widget = view.creature_view;
    CreatureFeatViewSnapshot snapshot;
    snapshot.object = remote;
    snapshot.status = CreatureFeatViewStatus::ready;
    snapshot.read_only = true;
    snapshot.rows = {{5, {}, false}};
    publish_creature_feats(widget, std::move(snapshot));
    nw::server::PropsetArrayAssignmentBatch baseline;
    baseline.world = 11;
    baseline.generation = 13;
    baseline.fields = {{{remote, 2, 3}, nw::smalls::PropsetPrimitive::integer, 0, 2, 0, 2, 0}};
    baseline.expected.integers = baseline.desired.integers = {2, 9};
    widget.creature_feat_baseline = baseline;
    auto* authoring = backend.server_authoring();
    ASSERT_NE(authoring, nullptr);
    authoring->phase = BrowserAuthoringPhase::ready;
    document->SetInnerRML("<div class='creature_feat_row' data-key='5'><span id='feat'>Feat</span></div>");
    const auto target = object_workbench_target(view, workspace);
    auto click = capture_creature_workbench_command_click(document->GetElementById("feat"), widget, target, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ASSERT_EQ(click->kind, CreatureWorkbenchCommandKind::feat);
    ASSERT_TRUE(execute_creature_workbench_command_click(*click, widget, target, workspace, backend, shell, command));
    ASSERT_TRUE(authoring->array_edit);
    EXPECT_EQ(authoring->array_edit->values.expected.integers, (std::vector<int32_t>{2, 9}));
    EXPECT_EQ(authoring->array_edit->values.desired.integers, (std::vector<int32_t>{2, 5, 9}));
    EXPECT_FALSE(nw::kernel::objects().valid(remote));
    authoring->array_edit.reset();
    const auto command_feat = [&](std::string id, std::string assigned) {
        const CommandInvocation invocation{"object.creature.set_feat", {CommandArg::positional_string(std::move(id)), CommandArg::positional_string(std::move(assigned))}};
        return submit_creature_feat_commands(widget, target, workspace, backend, shell, invocation, command);
    };
    EXPECT_EQ(command_feat("5", "1").status, CommandStatus::pending);
    ASSERT_TRUE(authoring->array_edit);
    EXPECT_EQ(authoring->array_edit->values.desired.integers, (std::vector<int32_t>{2, 5, 9}));
    EXPECT_EQ(command_feat("5", "1").status, CommandStatus::rejected);
    authoring->array_edit.reset();
    EXPECT_EQ(command_feat("5", "0").status, CommandStatus::noop);
    EXPECT_EQ(command_feat("-1", "1").status, CommandStatus::rejected);
    EXPECT_EQ(command_feat("5", "2").status, CommandStatus::rejected);
    EXPECT_EQ(command_feat("999", "1").status, CommandStatus::rejected);
    EXPECT_FALSE(nw::kernel::objects().valid(remote));
    click = capture_creature_workbench_command_click(document->GetElementById("feat"), widget, target, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ++widget.creature_feat_generation;
    EXPECT_FALSE(execute_creature_workbench_command_click(*click, widget, target, workspace, backend, shell, command));
    EXPECT_FALSE(authoring->array_edit);

    // The same remote owner can queue a profile-described record candidate
    // without a native Creature or client spell policy.
    view.object_workbench_surface = ObjectWorkbenchSurface::spells;
    CreatureSpellViewSnapshot spells;
    spells.object = remote;
    spells.status = CreatureSpellViewStatus::ready;
    spells.read_only = spells.known_editable = true;
    spells.selected_class = 71;
    spells.rows = {{17, 0, 0, {}, false}};
    publish_creature_spells(widget, std::move(spells));
    auto& session = backend.server_session();
    auto* views = backend.server_views();
    ASSERT_NE(views, nullptr);
    session.dependencies.world = views->world = 11;
    session.generation = views->generation = 13;
    session.directory = "remote-spell-session";
    BrowserSpells demand;
    demand.phase = BrowserSpellsPhase::installed;
    demand.selection.object = remote;
    demand.selection.context.world = 11;
    demand.selection.catalog_generation = 13;
    demand.selection.session_directory = session.directory;
    demand.selection.area_request = 21;
    demand.manifest_request = 22;
    demand.manifest_generation = 23;
    demand.catalogues.manifest_request = 24;
    demand.presentation_generation = widget.creature_spell_generation;
    demand.selected.edits = {WorkbenchSpellAction{31, 4, 2, {1, 0}}, WorkbenchSpellAction{32, 4, 2, {0, 1}}};
    const auto spell_target = object_workbench_target(view, workspace);
    const auto submit = [&](std::string cls, std::string key, std::string known) {
        CommandInvocation invocation{"object.creature.set_known_spell", {CommandArg::positional_string(std::move(cls)), CommandArg::positional_string(std::move(key)), CommandArg::positional_string(std::move(known))}};
        return submit_browser_spell_commands(demand, widget, spell_target, workspace, backend, invocation, command);
    };
    EXPECT_EQ(submit("71", "17", "1").status, CommandStatus::pending);
    ASSERT_TRUE(authoring->record_edit);
    EXPECT_EQ(authoring->record_edit->origin, BrowserRecordOrigin::spells);
    ASSERT_TRUE(authoring->record_edit->candidate);
    EXPECT_EQ(authoring->record_edit->candidate->selections[0].arguments, (std::vector<int32_t>{17, 71}));
    EXPECT_EQ(authoring->record_edit->values.fields[0].target, (nw::server::PropsetGrantedField{remote, 4, 2}));
    EXPECT_EQ(submit("71", "17", "1").status, CommandStatus::rejected);
    authoring->record_edit.reset();
    EXPECT_EQ(submit("71", "17", "0").status, CommandStatus::noop);
    EXPECT_EQ(submit("70", "17", "1").status, CommandStatus::rejected);
    EXPECT_EQ(submit("71", "999", "1").status, CommandStatus::rejected);
    EXPECT_EQ(submit("71", "17", "2").status, CommandStatus::rejected);
    document->SetInnerRML("<div class='creature_spell_row' data-key='17'><span id='spell'>Spell</span></div>");
    click = capture_creature_workbench_command_click(document->GetElementById("spell"), widget, spell_target, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    EXPECT_EQ(click->kind, CreatureWorkbenchCommandKind::known_spell);
    EXPECT_EQ(click->publication, widget.creature_spell_generation);
    ++widget.creature_spell_generation;
    EXPECT_EQ(submit("71", "17", "1").status, CommandStatus::rejected);
    EXPECT_FALSE(execute_creature_workbench_command_click(*click, widget, spell_target, workspace, backend, shell, command));
    EXPECT_FALSE(authoring->record_edit);
    EXPECT_FALSE(nw::kernel::objects().valid(remote));
}

void ClientExternalWorkbench::check_connected_feats(bool placed)
{
    using namespace nw;
    using namespace nw::server;
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;
    auto* actor = kernel::objects().load_file<Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    nlohmann::json original;
    if (placed) {
        auto* area = kernel::objects().make<Area>();
        ASSERT_NE(area, nullptr);
        area->uuid = *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc");
        actor->uuid = *uuids::uuid::from_string("22345678-1234-4234-8234-123456789abc");
        area->width = area->height = 1;
        area->tiles.resize(1);
        area->tileset_resref = Resref{"tcn01"};
        area->name.add(LanguageID::english, "Feats acceptance");
        area->creatures.push_back(actor);
        serialize(area, original);
        kernel::objects().destroy(area->handle());
    } else {
        ASSERT_TRUE(object_to_component_propset_json(actor, original, &kernel::runtime(), SerializationProfile::blueprint));
        kernel::objects().destroy(actor->handle());
    }
    auto& creature_json = placed ? original["creatures"][0] : original;
    creature_json["nwn1.propsets.CreatureStats"]["feats"] = nlohmann::json::array();
    creature_json["components"]["equipment"] = nlohmann::json::object(); // No legacy development blueprint dependencies.
    const auto suffix = placed ? "feats_acceptance.caf.json" : "feats_acceptance.utc.json";
    const auto path = project / "shared" / suffix;
    {
        std::ofstream file{path};
        file << original.dump();
    }
    const auto disconnect = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"feats", path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    auto& session = backend.server_session();
    auto* views = backend.server_views();
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(views && authoring);
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (authoring->array_edit && !advance_browser_array_edits(*authoring, authoring->array_edit->publication == view.creature_view.creature_feat_generation, now(), error)) {
                break; // Preserve the owned-server diagnostic before session cleanup.
            }
            if (ready()) { return true; }
            if (session.phase == BrowserPhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        const auto logs = session.directory / "server";
        if (std::filesystem::exists(logs)) {
            for (const auto& file : std::filesystem::recursive_directory_iterator(logs)) {
                if (file.path().filename() != "server.log") { continue; }
                std::ifstream log{file.path()};
                std::string line;
                while (std::getline(log, line)) {
                    if (line.find("refused") != std::string::npos || line.find("[ec]") != std::string::npos) {
                        error += "\n" + line;
                    }
                }
            }
        }
        ADD_FAILURE() << session.diagnostic << " / " << views->diagnostic << " / " << authoring->diagnostic << " / " << error;
        return false;
    };
    ASSERT_TRUE(await([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; }));
    const auto metadata = backend.server_metadata();
    ASSERT_TRUE(begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; }));
    const auto entry = std::ranges::find_if(session.catalog, [&](const auto& value) { return value.path.ends_with(suffix); });
    ASSERT_NE(entry, session.catalog.end());
    const auto resource = entry->id;
    const auto resource_path = entry->path;
    if (placed) {
        workspace.open_area_tab(resource_path, "Feats");
    } else {
        workspace.open_tab("feats", "Feats", WorkspaceTabKind::preview).detail = resource_path;
    }
    workspace.read_only = true;
    command.active_tab_id = workspace.active_tab_id();
    std::vector<WorkbenchCatalogueBinding> bindings;
    ASSERT_TRUE(load_workbench_catalogue_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    ASSERT_EQ(bindings.size(), 1u);
    render::viewer::PreviewRenderResources cpu{nullptr};
    render::viewer::ViewerSession viewport{cpu};
    BrowserAreaPresentation presentation;
    BrowserFeats demand;
    uint64_t root = 0;
    ObjectHandle retained_owner{};
    const auto row = [&](uint64_t id) -> BrowserView* {
        const auto found = std::ranges::find(views->rows, id, &BrowserView::request);
        return found == views->rows.end() ? nullptr : &*found;
    };
    const auto refresh = [&] {
        if (root) {
            if (!await([&] { return row(root) && row(root)->phase == BrowserViewPhase::invalid && row(root)->resync_requested; })) { return false; }
            if (browser_selected_object(viewport, presentation) != retained_owner) {
                ADD_FAILURE() << "Feats edit changed the selected creature before refresh";
                return false;
            }
            if (!cancel_browser_feats(session, *views, view.creature_view, now(), demand, error)) { return false; }
            if (!await([&] { return views->outgoing.empty(); })) { return false; }
            if (!close_browser_views(*views, {&root, 1}, now(), error)) { return false; }
            if (!await([&] { return !row(root) || row(root)->phase == BrowserViewPhase::empty; })) { return false; }
            presentation = {};
        }
        const bool opened = placed ? open_browser_area(session, *views, resource, true, now(), root, error)
                                   : open_browser_object(session, *views, resource, now(), root, error);
        if (!opened
            || !await([&] { return row(root) && row(root)->phase == BrowserViewPhase::ready; })
            || !install_browser_views(*views, {&root, 1}, now(), error)
            || !await([&] { return row(root) && row(root)->phase == BrowserViewPhase::live; })) { return false; }
        ObjectHandle owner{};
        if (placed) {
            const auto& snapshot = std::get<AreaViewSnapshot>(row(root)->snapshot);
            const auto member = std::ranges::find_if(snapshot.view.objects, [](const auto& value) { return value.object.type == ObjectType::creature; });
            if (member == snapshot.view.objects.end()) { return false; }
            owner = member->object;
            auto scene = std::make_unique<render::viewer::PreviewScene>();
            scene->is_area = true;
            scene->owns_root_object = false;
            scene->external_object_identities = true;
            scene->area_objects = {owner};
            scene->area_render_scene = std::make_unique<render::viewer::AreaRenderScene>();
            scene->area_render_scene->rebuild(*scene);
            if (!viewport.install_prepared_area(scene, resource_path)) { return false; }
            viewport.set_area_object_selection_enabled(true);
            if (!viewport.set_area_object_selection(owner)) { return false; }
            presentation = {.area_request = root, .context = snapshot.context, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = snapshot.view.area};
        } else {
            if (!install_browser_object_presentation(session, *views, root, presentation, now(), error)) { return false; }
            owner = std::get<ObjectViewSnapshot>(row(root)->snapshot).object;
        }
        if (retained_owner != ObjectHandle{} && owner != retained_owner) {
            ADD_FAILURE() << "Feats refresh replaced the live creature handle";
            return false;
        }
        retained_owner = owner;
        ObjectInspection received{{owner}, {{"Identity", "Name", "Received creature"}}};
        if (!publish_object_workbench_inspections({&received, 1}, "Feats", view, workspace, error)) { return false; }
        const auto selected = capture_browser_area_selection(session, *views, viewport, presentation, resource_path, owner);
        if (!selected || !begin_browser_feats(session, *views, viewport, presentation, view.creature_view, *selected, metadata.requests[0], metadata.requests[1], bindings[0], resource_path, now(), demand, error)) { return false; }
        return await([&] {
            const auto phase = advance_browser_feats(session, *views, viewport, presentation, view.creature_view, resource_path, now(), demand);
            if (phase == BrowserFeatsPhase::failed || phase == BrowserFeatsPhase::reset_required) { error = demand.diagnostic; }
            return phase == BrowserFeatsPhase::installed;
        });
    };
    ASSERT_TRUE(refresh()) << error;
    ASSERT_TRUE(view.creature_view.creature_feat_baseline);
    ASSERT_FALSE(view.creature_view.creature_feats.rows.empty());
    const auto feat = view.creature_view.creature_feats.rows.front().feat_id;
    EXPECT_FALSE(view.creature_view.creature_feats.rows.front().assigned);
    const auto epoch = object_mutation_state().epoch;
    document->SetInnerRML("<div class='creature_feat_row' data-key='" + std::to_string(feat) + "'><span id='feat'>Feat</span></div>");
    auto click = capture_creature_workbench_command_click(document->GetElementById("feat"), view.creature_view,
        object_workbench_target(view, workspace), workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ASSERT_TRUE(execute_creature_workbench_command_click(*click, view.creature_view, object_workbench_target(view, workspace), workspace, backend, shell, command));
    const auto committed = [&] { return authoring->outcome && !authoring->array_edit && !authoring->pending && !authoring->acknowledgment; };
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    for (int step = 0; step < 3; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        const auto selected = std::ranges::find(view.creature_view.creature_feats.rows, feat, &CreatureFeatRow::feat_id);
        ASSERT_NE(selected, view.creature_view.creature_feats.rows.end());
        EXPECT_EQ(selected->assigned, step != 1);
    }
    // Exercise the console route for placed creatures and the pointer route for blueprints.
    if (placed) {
        backend.bind_server_feats([&](const CommandInvocation& invocation, CommandContext& context) {
            return submit_creature_feat_commands(view.creature_view, object_workbench_target(view, workspace), workspace, backend, shell, invocation, context);
        });
        ASSERT_EQ(backend.console_execute("object.creature.set_feat " + std::to_string(feat) + " 0", command).status, CommandStatus::pending);
    } else {
        click = capture_creature_workbench_command_click(document->GetElementById("feat"), view.creature_view,
            object_workbench_target(view, workspace), workspace, backend.module_generation());
        ASSERT_TRUE(click);
        ASSERT_TRUE(execute_creature_workbench_command_click(*click, view.creature_view, object_workbench_target(view, workspace), workspace, backend, shell, command));
    }
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    for (int step = 0; step < 3; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        const auto selected = std::ranges::find(view.creature_view.creature_feats.rows, feat, &CreatureFeatRow::feat_id);
        ASSERT_NE(selected, view.creature_view.creature_feats.rows.end());
        EXPECT_EQ(selected->assigned, step == 1);
    }
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    backend.disconnect_workspace();
    nlohmann::json saved;
    {
        std::ifstream file{path};
        file >> saved;
    }
    EXPECT_EQ(saved, original);
}

TEST_F(ClientExternalWorkbench, ReceivedFeatsCommitUndoRedoAndSaveThroughOwnedServer)
{
    check_connected_feats(false);
}

TEST_F(ClientExternalWorkbench, PlacedFeatsCommitUndoRedoAndSaveByChildIdentity)
{
    check_connected_feats(true);
}

void ClientExternalWorkbench::check_connected_encounters(bool placed)
{
    using namespace nw;
    using namespace nw::server;
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;
    auto* actor = kernel::objects().load_file<Encounter>("test_data/renderer/equipped_bow/pause_test_enc.ute.json");
    ASSERT_NE(actor, nullptr);

    nlohmann::json original;
    if (placed) {
        auto* area = kernel::objects().make<Area>();
        ASSERT_NE(area, nullptr);
        area->uuid = *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc");
        actor->uuid = *uuids::uuid::from_string("22345678-1234-4234-8234-123456789abc");
        area->width = area->height = 1;
        area->tiles.resize(1);
        area->tileset_resref = Resref{"zz_enc_tiles"};
        {
            std::ofstream tileset{project / "shared" / "zz_enc_tiles.set"};
            tileset << "[GENERAL]\nTransition=5\n[TILES]\nCount=1\n[TILE0]\nModel=zz_enc_tile\n";
        }
        {
            // A real MDL resource with no GPU mesh upload, matching the CPU
            // area-loader fixtures; this case verifies scene ownership.
            std::ofstream model{project / "shared" / "zz_enc_tile.mdl"};
            model << "newmodel zz_enc_tile\nsetsupermodel zz_enc_tile NULL\n"
                     "beginmodelgeom zz_enc_tile\nnode dummy root\nparent NULL\n"
                     "endnode\nendmodelgeom zz_enc_tile\ndonemodel zz_enc_tile\n";
        }
        area->name.add(LanguageID::english, "Encounter acceptance");
        area->encounters.push_back(actor);
        serialize(area, original);
        kernel::objects().destroy(area->handle());
    } else {
        ASSERT_TRUE(object_to_component_propset_json(actor, original, &kernel::runtime(), SerializationProfile::blueprint));
        kernel::objects().destroy(actor->handle());
    }
    auto& encounter_json = placed ? original["encounters"][0] : original;
    const auto suffix = placed ? "encounter_acceptance.caf.json" : "encounter_acceptance.ute.json";
    const auto path = project / "shared" / suffix;
    {
        std::ofstream file{path};
        file << original.dump();
    }
    auto* source = kernel::objects().make<Creature>();
    ASSERT_NE(source, nullptr);
    source->resref = Resref{"zz_spawn_source"};
    nlohmann::json source_json;
    ASSERT_TRUE(serialize(source, source_json, SerializationProfile::blueprint));
    source_json["nwn1.propsets.CreatureAppearance"]["appearance"] = 23;
    source_json["nwn1.propsets.CreatureStats"]["cr"] = 12.5;
    const auto source_bytes = source_json.dump();
    const auto source_path = project / "shared/zz_spawn_source.utc.json";
    std::ofstream{source_path} << source_bytes;
    source_json["nwn1.propsets.CreatureStats"]["cr"] = 7.25;
    ASSERT_TRUE(deserialize(source, source_json, SerializationProfile::blueprint));
    source->resref = Resref{"zz_spawn_legacy"};
    const auto legacy = serialize(source, SerializationProfile::blueprint);
    kernel::objects().destroy(source->handle());
    const std::string hak_name = placed ? "zz_enc_drop_area" : "zz_enc_drop_bp";
    const auto hak_path = std::filesystem::path{"test_data/user/hak"} / (hak_name + ".hak");
    ASSERT_FALSE(std::filesystem::exists(hak_path));
    auto release_hak = create_scope_exit([&] { std::filesystem::remove(hak_path); });
    // Erf::demand requires a loaded archive, including for newly added entries.
    // Create and reopen an empty archive before populating the fixture.
    {
        Erf empty;
        empty.type = ErfType::hak;
        ASSERT_TRUE(empty.save_as(hak_path));
    }
    Erf hak{hak_path};
    hak.type = ErfType::hak;
    ASSERT_TRUE(hak.add(Resource{std::string_view{"zz_spawn_legacy"}, ResourceType::utc}, legacy.to_byte_array()));
    ASSERT_TRUE(hak.save_as(hak_path));
    {
        Erf checked{hak_path};
        ASSERT_EQ(checked.demand(Resource{std::string_view{"zz_spawn_legacy"}, ResourceType::utc}).bytes, legacy.to_byte_array());
    }
    const auto hak_bytes = ByteArray::from_file(hak_path, 1024 * 1024);
    const auto module_path = project / "shared/module.ifo.json";
    nlohmann::json module_json;
    std::ifstream{module_path} >> module_json;
    module_json["haks"].push_back(hak_name);
    std::ofstream{module_path} << module_json.dump();
    const auto disconnect = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"encounter", path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_TRUE(backend.initialize());
    auto& session = backend.server_session();
    auto* views = backend.server_views();
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(views && authoring);
    BrowserWorkbench composition;
    auto& lists = ui_v1_host();
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (authoring->record_edit) {
                const bool current = authoring->record_edit->publication_generation == composition.lists.host_generation
                    && current_browser_list_edits(session, *views, lists, view, workspace, composition.lists, authoring->record_edit->publication)
                    && current_browser_record_edits(*authoring->record_edit, composition.lists.object, composition.lists.publication);
                if (!advance_browser_record_candidates(session, *views, *authoring, current, now(), error)
                    || !advance_browser_record_edits(*authoring, current, now(), error)) { break; }
            }
            if (ready()) { return true; }
            if (session.phase == BrowserPhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        const auto logs = session.directory / "server";
        if (std::filesystem::exists(logs)) {
            for (const auto& file : std::filesystem::recursive_directory_iterator(logs)) {
                if (file.path().filename() != "server.log") { continue; }
                std::ifstream log{file.path()};
                std::string line;
                while (std::getline(log, line)) {
                    if (line.find("refused") != std::string::npos || line.find("[ec]") != std::string::npos) {
                        error += "\n" + line;
                    }
                }
            }
        }
        ADD_FAILURE() << session.diagnostic << " / " << views->diagnostic << " / " << authoring->diagnostic << " / " << error;
        return false;
    };
    ASSERT_TRUE(await([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; }));
    auto metadata = backend.server_metadata();
    ASSERT_TRUE(begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; }));
    const auto entry = std::ranges::find_if(session.catalog, [&](const auto& value) { return value.path.ends_with(suffix); });
    ASSERT_NE(entry, session.catalog.end());
    auto resource = entry->id;
    const auto resource_path = entry->path;
    if (placed) {
        workspace.open_area_tab(resource_path, "Encounter");
    } else {
        workspace.open_tab("encounter", "Encounter", WorkspaceTabKind::preview).detail = resource_path;
    }
    workspace.read_only = true;
    command.active_tab_id = workspace.active_tab_id();
    BrowserWorkbenchBindings bindings;
    ASSERT_TRUE(load_browser_workbench_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    render::viewer::PreviewRenderResources cpu{nullptr};
    render::viewer::ViewerSession viewport{cpu};
    BrowserAreaPresentation presentation;
    std::optional<BrowserWorkbenchRestore> restoration;
    uint64_t root = 0;
    ObjectHandle retained_owner{};
    const auto row = [&](uint64_t id) -> BrowserView* {
        const auto found = std::ranges::find(views->rows, id, &BrowserView::request);
        return found == views->rows.end() ? nullptr : &*found;
    };
    auto desired_surface = ObjectWorkbenchSurface::spawns;
    const auto refresh = [&] {
        const bool refreshing = root != 0;
        const auto scene_generation = viewport.scene_generation();
        std::optional<BrowserAreaSceneReuse> retained_scene;
        if (root) {
            if (placed) { retained_scene = std::move(presentation.scene_source); }

            if (!await([&] { return row(root) && row(root)->phase == BrowserViewPhase::invalid && row(root)->resync_requested; })) { return false; }
            if (browser_selected_object(viewport, presentation) != retained_owner) {
                ADD_FAILURE() << "Encounter edit changed the selected encounter before refresh";
                return false;
            }
            restoration = capture_browser_workbench_restore(composition, view, workspace);
            if (!restoration || restoration->surface != desired_surface) {
                ADD_FAILURE() << "Missing Encounter restoration intent";
                return false;
            }
            if (!cancel_browser_workbench(session, *views, viewport, presentation, view, workspace,
                    bridge, lists, now(), composition, error, nullptr, true)) { return false; }
            if (!await([&] { return views->outgoing.empty(); })) { return false; }
            if (!close_browser_views(*views, {&root, 1}, now(), error)) { return false; }
            if (!await([&] { return !row(root) || row(root)->phase == BrowserViewPhase::empty; })) { return false; }
            presentation = {};
        }
        if (placed) {
            BrowserAreaLoading loading;
            if (!begin_browser_area_loading(session, *views, resource, true, now(), loading, error)) { return false; }
            loading.retained_scene = std::move(retained_scene);
            if (!await([&] {
                    const auto phase = advance_browser_area_loading(session, *views, loading, viewport, presentation, now());
                    if (phase == BrowserAreaLoadingPhase::failed || phase == BrowserAreaLoadingPhase::reset_required) {
                        error = loading.diagnostic;
                    }
                    return phase == BrowserAreaLoadingPhase::installed;
                })) { return false; }
            root = loading.request;
            if (refreshing) { EXPECT_EQ(viewport.scene_generation(), scene_generation); }
        } else {
            if (!open_browser_object(session, *views, resource, now(), root, error)
                || !await([&] { return row(root) && row(root)->phase == BrowserViewPhase::ready; })
                || !install_browser_views(*views, {&root, 1}, now(), error)) { return false; }
        }
        if (!await([&] { return row(root) && row(root)->phase == BrowserViewPhase::live; })) { return false; }
        ObjectHandle owner{};
        if (placed) {
            const auto& snapshot = std::get<AreaViewSnapshot>(row(root)->snapshot);
            const auto member = std::ranges::find_if(snapshot.view.objects, [](const auto& value) { return value.object.type == ObjectType::encounter; });
            if (member == snapshot.view.objects.end()) { return false; }
            owner = member->object;
            viewport.set_area_object_selection_enabled(true);
            if (!viewport.set_area_object_selection(owner)) { return false; }
        } else {
            if (!install_browser_object_presentation(session, *views, root, presentation, now(), error)) { return false; }
            owner = std::get<ObjectViewSnapshot>(row(root)->snapshot).object;
        }
        if (retained_owner != ObjectHandle{} && owner != retained_owner) {
            ADD_FAILURE() << "Encounter refresh replaced the live encounter handle";
            return false;
        }
        retained_owner = owner;
        const auto tick = [&] {
            advance_browser_workbench_restore(restoration, composition, view, workspace);
            (void)advance_browser_workbench(session, *views, metadata, viewport, presentation,
                view, workspace, bridge, lists, bindings, owner, now(), composition, nullptr,
                restoration ? &*restoration : nullptr);
            if (composition.reset_required || !composition.diagnostic.empty()) {
                error = composition.diagnostic;
                return false;
            }
            return true;
        };
        if (!restoration) {
            if (!await([&] { return tick() && composition.details.phase == BrowserDetailsPhase::installed; })) { return false; }
            view.object_workbench_surface = desired_surface;
        }
        if (!await([&] { return tick() && !restoration && current_browser_list_edits(session, *views, lists, view, workspace, composition.lists, composition.lists.publication); })) { return false; }
        EXPECT_EQ(view.object_workbench_surface, desired_surface);
        EXPECT_EQ(view.object_details.object, owner);
        return true;
    };
    ASSERT_TRUE(refresh()) << error;
    backend.bind_server_lists([&](const CommandInvocation& invocation, CommandContext& context) {
        return submit_browser_list_commands(composition.lists, bindings.lists, lists, view, workspace, backend, invocation, context);
    });
    const auto list_id = "data.encounter.spawns";
    const auto check_rows = [&](size_t count, std::string_view single) {
        const auto rows = lists.rows(list_id);
        ASSERT_EQ(rows.size(), count);
        if (count) { EXPECT_EQ(rows[0].cells[2], single); }
        if (count == 2) { EXPECT_EQ(rows[1].cells[2], "0"); }
    };
    check_rows(2, "0");
    const auto epoch = object_mutation_state().epoch;
    ASSERT_NO_FATAL_FAILURE(render());
    ASSERT_TRUE(sync_managed_lists(document, lists, view.managed_lists, true));
    context->Update();
    auto* checkbox = document->QuerySelector(".managed_list_checkbox");
    ASSERT_NE(checkbox, nullptr);
    auto click = capture_object_workbench_command_click(checkbox, view, workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ASSERT_TRUE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command))
        << (shell.output_lines.empty() ? "No command diagnostic" : shell.output_lines.back().second);
    ASSERT_TRUE(authoring->record_edit);
    const auto committed = [&] { return authoring->outcome && !authoring->record_edit && !authoring->pending && !authoring->acknowledgment; };
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    for (int step = 0; step < 3; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        check_rows(2, step == 1 ? "0" : "1");
    }
    const auto first = lists.rows(list_id)[0];
    ASSERT_TRUE(lists.set_selected(list_id, {.list_id = list_id, .key = first.key, .index = 0}, false));
    ASSERT_EQ(backend.console_execute("toolset.encounter.spawns.remove", command).status, CommandStatus::pending);
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(refresh()) << error;
    check_rows(1, "0");
    ASSERT_TRUE(lists.get_selected(list_id));
    EXPECT_EQ(lists.get_selected(list_id)->index, -1);
    EXPECT_TRUE(lists.get_selected(list_id)->key.empty());
    ASSERT_TRUE(submit_browser_history(*authoring, false, now(), error)) << error;
    ASSERT_TRUE(await(committed));
    ASSERT_TRUE(refresh()) << error;
    check_rows(2, "1");
    ASSERT_TRUE(submit_browser_history(*authoring, true, now(), error)) << error;
    ASSERT_TRUE(await(committed));
    ASSERT_TRUE(refresh()) << error;
    check_rows(1, "0");
    const auto native_count = kernel::objects().object_count();
    const std::array sources{Resource{std::string_view{"zz_spawn_source"}, ResourceType::utc}, Resource{std::string_view{"zz_spawn_legacy"}, ResourceType::utc}};
    BrowserRecordEdit drop;
    ASSERT_TRUE(prepare_browser_list_resources(composition.lists, bindings.lists, lists, view, workspace,
        backend, sources, drop, error))
        << error;
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    auto stale = drop;
    ++stale.publication;
    EXPECT_FALSE(submit_browser_list_resources(std::move(stale), composition.lists, bindings.lists, lists, view, workspace, backend, error));
    EXPECT_FALSE(authoring->record_edit);
    auto changed = drop;
    changed.resources->fields[0].action = "unknown_action";
    EXPECT_FALSE(submit_browser_list_resources(std::move(changed), composition.lists, bindings.lists, lists, view, workspace, backend, error));
    EXPECT_FALSE(authoring->record_edit);
    ASSERT_TRUE(submit_browser_list_resources(std::move(drop), composition.lists, bindings.lists, lists, view, workspace, backend, error)) << error;
    ASSERT_TRUE(await(committed));
    if (authoring->outcome->outcome.status != WorkspaceOutcomeStatus::committed) {
        for (const auto& file : std::filesystem::recursive_directory_iterator(session.directory / "server")) {
            if (file.path().filename() != "server.log") { continue; }
            std::ifstream log{file.path()};
            std::string line;
            while (std::getline(log, line)) {
                if (line.find("[ec]") != std::string::npos || line.find("failed") != std::string::npos) {
                    error += "\n" + line;
                }
            }
        }
    }
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic << error;
    ASSERT_TRUE(refresh()) << error;
    check_rows(3, "0");
    ASSERT_TRUE(submit_browser_history(*authoring, false, now(), error)) << error;
    ASSERT_TRUE(await(committed));
    ASSERT_TRUE(refresh()) << error;
    check_rows(1, "0");
    ASSERT_TRUE(submit_browser_history(*authoring, true, now(), error)) << error;
    ASSERT_TRUE(await(committed));
    ASSERT_TRUE(refresh()) << error;
    check_rows(3, "0");
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    backend.disconnect_workspace();
    nlohmann::json saved;
    {
        std::ifstream file{path};
        file >> saved;
    }
    auto& expected = encounter_json["nwn1.propsets.EncounterState"]["creatures"];
    expected.erase(expected.begin());
    expected.push_back({{"appearance", 23}, {"cr", 12.5}, {"resref", "zz_spawn_source"}, {"single_spawn", 0}});
    expected.push_back({{"appearance", 23}, {"cr", 7.25}, {"resref", "zz_spawn_legacy"}, {"single_spawn", 0}});
    EXPECT_EQ(saved, original);
    EXPECT_EQ(ByteArray::from_file(source_path, 1024 * 1024).string_view(), source_bytes);
    EXPECT_EQ(ByteArray::from_file(hak_path, 1024 * 1024), hak_bytes);

    // Reacquire live identity in a fresh server incarnation from the document
    // path and, for the placed Encounter, its persistent child UUID.
    root = 0;
    retained_owner = ObjectHandle{};
    composition = {};
    restoration.reset();
    presentation = {};
    ASSERT_EQ(backend.open_recent_workspace({"encounter", path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_TRUE(backend.initialize());
    ASSERT_TRUE(await([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; }));
    const auto previous_world = metadata.world;
    metadata = backend.server_metadata();
    EXPECT_NE(metadata.world, previous_world);
    ASSERT_TRUE(begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; }));
    const auto restarted_entry = std::ranges::find(session.catalog, resource_path, &CatalogResource::path);
    ASSERT_NE(restarted_entry, session.catalog.end());
    resource = restarted_entry->id;
    if (placed) {
        workspace.open_area_tab(resource_path, "Encounter");
    } else {
        workspace.open_tab("encounter", "Encounter", WorkspaceTabKind::preview).detail = resource_path;
    }
    workspace.read_only = true;
    command.active_tab_id = workspace.active_tab_id();
    ASSERT_TRUE(refresh()) << error;
    check_rows(3, "0");
    ASSERT_TRUE(lists.get_selected(list_id));
    EXPECT_EQ(lists.get_selected(list_id)->index, -1);
    EXPECT_TRUE(lists.get_selected(list_id)->key.empty());
    backend.disconnect_workspace();
    {
        std::ifstream file{path};
        file >> saved;
    }
    EXPECT_EQ(saved, original);
}

TEST_F(ClientExternalWorkbench, EncounterSpawnControlsCommitUndoAndCheckpointBlueprint)
{
    check_connected_encounters(false);
}

TEST_F(ClientExternalWorkbench, EncounterSpawnControlsCommitUndoAndCheckpointPlaced)
{
    check_connected_encounters(true);
}

void ClientExternalWorkbench::check_connected_classes(bool placed)
{
    using namespace nw;
    using namespace nw::server;
    const auto project = std::filesystem::path{"tmp/client_browser_workspace"}
        / ::testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(project);
    const auto imported = import_module_project("test_data/user/modules/DockerDemo.mod", project);
    ASSERT_TRUE(imported.ok) << imported.message;
    auto* actor = kernel::objects().load_file<Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);

    nlohmann::json original;
    if (placed) {
        auto* area = kernel::objects().make<Area>();
        ASSERT_NE(area, nullptr);
        area->uuid = *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc");
        actor->uuid = *uuids::uuid::from_string("22345678-1234-4234-8234-123456789abc");
        area->width = area->height = 1;
        area->tiles.resize(1);
        area->tileset_resref = Resref{"tcn01"};
        area->name.add(LanguageID::english, "Classes acceptance");
        area->creatures.push_back(actor);
        serialize(area, original);
        kernel::objects().destroy(area->handle());
    } else {
        ASSERT_TRUE(object_to_component_propset_json(actor, original, &kernel::runtime(), SerializationProfile::blueprint));
        kernel::objects().destroy(actor->handle());
    }
    auto& creature_json = placed ? original["creatures"][0] : original;
    creature_json["nwn1.propsets.CreatureSpellbook"]["entries"] = nlohmann::json::array({{{"class_id", 2}, {"spell_level", 0}, {"slot", -1}, {"spell_id", 11}, {"metamagic", 0}, {"flags", 1}},
        {{"class_id", 4}, {"spell_level", 0}, {"slot", -1}, {"spell_id", 12}, {"metamagic", 0}, {"flags", 1}},
        {{"class_id", 10}, {"spell_level", 1}, {"slot", 0}, {"spell_id", 15}, {"metamagic", 2}, {"flags", 3}}});
    creature_json["nwn1.propsets.CreatureLevels"]["classes"] = {4, -1, -1, 10, -1, -1, -1, -1};
    creature_json["nwn1.propsets.CreatureLevels"]["class_levels"] = {7, 0, 0, 20, 0, 0, 0, 0};
    creature_json["components"]["equipment"] = nlohmann::json::object(); // No legacy development blueprint dependencies.
    const auto suffix = placed ? "classes_acceptance.caf.json" : "classes_acceptance.utc.json";
    const auto path = project / "shared" / suffix;
    {
        std::ofstream file{path};
        file << original.dump();
    }
    const auto disconnect = create_scope_exit([&] { backend.disconnect_workspace(); });
    ASSERT_EQ(backend.open_recent_workspace({"classes", path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    auto& session = backend.server_session();
    auto* views = backend.server_views();
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(views && authoring);
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](auto ready) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{15};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (authoring->integer_edit && !advance_browser_integer_edits(*authoring, current_creature_class_edits(*authoring->integer_edit, view.creature_view, object_workbench_target(view, workspace)), now(), error)) {
                break; // Preserve the owned-server diagnostic before session cleanup.
            }
            if (authoring->record_edit) {
                const auto& spells = view.creature_view;
                const bool current = current_browser_record_edits(*authoring->record_edit, spells.creature_spells.object, spells.creature_spell_generation);
                if (!advance_browser_record_candidates(session, *views, *authoring, current, now(), error)
                    || !advance_browser_record_edits(*authoring, current, now(), error)) { break; }
            }
            if (ready()) { return true; }
            if (session.phase == BrowserPhase::failed) { break; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        const auto logs = session.directory / "server";
        if (std::filesystem::exists(logs)) {
            for (const auto& file : std::filesystem::recursive_directory_iterator(logs)) {
                if (file.path().filename() != "server.log") { continue; }
                std::ifstream log{file.path()};
                std::string line;
                while (std::getline(log, line)) {
                    if (line.find("refused") != std::string::npos || line.find("[ec]") != std::string::npos) {
                        error += "\n" + line;
                    }
                }
            }
        }
        ADD_FAILURE() << session.diagnostic << " / " << views->diagnostic << " / " << authoring->diagnostic << " / " << error;
        return false;
    };
    ASSERT_TRUE(await([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; }));
    auto metadata = backend.server_metadata();
    ASSERT_TRUE(begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; }));
    const auto entry = std::ranges::find_if(session.catalog, [&](const auto& value) { return value.path.ends_with(suffix); });
    ASSERT_NE(entry, session.catalog.end());
    auto resource = entry->id;
    const auto resource_path = entry->path;
    if (placed) {
        workspace.open_area_tab(resource_path, "Classes");
    } else {
        workspace.open_tab("classes", "Classes", WorkspaceTabKind::preview).detail = resource_path;
    }
    workspace.read_only = true;
    command.active_tab_id = workspace.active_tab_id();
    BrowserWorkbenchBindings bindings;
    ASSERT_TRUE(load_browser_workbench_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    render::viewer::PreviewRenderResources cpu{nullptr};
    render::viewer::ViewerSession viewport{cpu};
    BrowserAreaPresentation presentation;
    BrowserWorkbench composition;
    VirtualListHost lists;
    std::optional<BrowserWorkbenchRestore> restoration;
    uint64_t root = 0;
    ObjectHandle retained_owner{};
    const auto row = [&](uint64_t id) -> BrowserView* {
        const auto found = std::ranges::find(views->rows, id, &BrowserView::request);
        return found == views->rows.end() ? nullptr : &*found;
    };
    auto desired_surface = ObjectWorkbenchSurface::classes;
    const auto refresh = [&] {
        if (root) {
            if (!await([&] { return row(root) && row(root)->phase == BrowserViewPhase::invalid && row(root)->resync_requested; })) { return false; }
            if (browser_selected_object(viewport, presentation) != retained_owner) {
                ADD_FAILURE() << "Classes edit changed the selected creature before refresh";
                return false;
            }
            restoration = capture_browser_workbench_restore(composition, view, workspace);
            if (!restoration || restoration->surface != desired_surface) {
                ADD_FAILURE() << "Missing Classes restoration intent";
                return false;
            }
            if (!cancel_browser_workbench(session, *views, viewport, presentation, view, workspace,
                    bridge, lists, now(), composition, error, nullptr, true)) { return false; }
            if (!await([&] { return views->outgoing.empty(); })) { return false; }
            if (!close_browser_views(*views, {&root, 1}, now(), error)) { return false; }
            if (!await([&] { return !row(root) || row(root)->phase == BrowserViewPhase::empty; })) { return false; }
            presentation = {};
        }
        const bool opened = placed ? open_browser_area(session, *views, resource, true, now(), root, error)
                                   : open_browser_object(session, *views, resource, now(), root, error);
        if (!opened
            || !await([&] { return row(root) && row(root)->phase == BrowserViewPhase::ready; })
            || !install_browser_views(*views, {&root, 1}, now(), error)
            || !await([&] { return row(root) && row(root)->phase == BrowserViewPhase::live; })) { return false; }
        ObjectHandle owner{};
        if (placed) {
            const auto& snapshot = std::get<AreaViewSnapshot>(row(root)->snapshot);
            const auto member = std::ranges::find_if(snapshot.view.objects, [](const auto& value) { return value.object.type == ObjectType::creature; });
            if (member == snapshot.view.objects.end()) { return false; }
            owner = member->object;
            auto scene = std::make_unique<render::viewer::PreviewScene>();
            scene->is_area = true;
            scene->owns_root_object = false;
            scene->external_object_identities = true;
            scene->area_objects = {owner};
            scene->area_render_scene = std::make_unique<render::viewer::AreaRenderScene>();
            scene->area_render_scene->rebuild(*scene);
            if (!viewport.install_prepared_area(scene, resource_path)) { return false; }
            viewport.set_area_object_selection_enabled(true);
            if (!viewport.set_area_object_selection(owner)) { return false; }
            presentation = {.area_request = root, .context = snapshot.context, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = snapshot.view.area};
        } else {
            if (!install_browser_object_presentation(session, *views, root, presentation, now(), error)) { return false; }
            owner = std::get<ObjectViewSnapshot>(row(root)->snapshot).object;
        }
        if (retained_owner != ObjectHandle{} && owner != retained_owner) {
            ADD_FAILURE() << "Classes refresh replaced the live creature handle";
            return false;
        }
        retained_owner = owner;
        const auto tick = [&] {
            advance_browser_workbench_restore(restoration, composition, view, workspace);
            (void)advance_browser_workbench(session, *views, metadata, viewport, presentation,
                view, workspace, bridge, lists, bindings, owner, now(), composition, nullptr,
                restoration ? &*restoration : nullptr);
            if (composition.reset_required || !composition.diagnostic.empty()) {
                error = composition.diagnostic;
                return false;
            }
            return true;
        };
        if (!restoration) {
            if (!await([&] { return tick() && composition.details.phase == BrowserDetailsPhase::installed; })) { return false; }
            view.object_workbench_surface = desired_surface;
        }
        if (!await([&] { return tick() && !restoration && (desired_surface == ObjectWorkbenchSurface::spells ? composition.spells.phase == BrowserSpellsPhase::installed : composition.classes.phase == BrowserClassesPhase::installed); })) { return false; }
        EXPECT_EQ(view.object_workbench_surface, desired_surface);
        EXPECT_EQ(view.object_details.object, owner);
        return true;
    };
    ASSERT_TRUE(refresh()) << error;
    int expected_class = 10;
    const auto check_level = [&](int expected) {
        const auto& rows = view.creature_view.creature_class_presentation.rows;
        const auto found = std::ranges::find(rows, 3, &CreatureClassPresentationRow::slot);
        ASSERT_NE(found, rows.end());
        EXPECT_EQ(found->class_id, expected_class);
        EXPECT_EQ(found->level, expected);
        EXPECT_TRUE(found->level_editable);
    };
    check_level(20);
    const auto epoch = object_mutation_state().epoch;
    document->SetInnerRML("<button class='creature_class_level_adjust' data-slot='3' data-delta='1' id='level'>+</button>");
    auto click = capture_creature_workbench_command_click(document->GetElementById("level"), view.creature_view,
        object_workbench_target(view, workspace), workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ASSERT_TRUE(execute_creature_workbench_command_click(*click, view.creature_view, object_workbench_target(view, workspace), workspace, backend, shell, command));
    const auto committed = [&] { return authoring->outcome && !authoring->record_edit && !authoring->integer_edit && !authoring->pending && !authoring->acknowledgment; };
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    for (int step = 0; step < 3; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        check_level(step == 1 ? 20 : 21);
    }
    // Exercise the console route for placed creatures and the pointer route for blueprints.
    if (placed) {
        backend.bind_server_class_commands([&](const CommandInvocation& invocation, CommandContext& context) {
            return submit_workbench_class_commands(document, view, workspace, backend, shell, invocation, context);
        });
        ASSERT_EQ(backend.console_execute("object.creature.adjust_class_level 3 -1", command).status, CommandStatus::pending);
    } else {
        document->GetElementById("level")->SetAttribute("data-delta", "-1");
        click = capture_creature_workbench_command_click(document->GetElementById("level"), view.creature_view,
            object_workbench_target(view, workspace), workspace, backend.module_generation());
        ASSERT_TRUE(click);
        ASSERT_TRUE(execute_creature_workbench_command_click(*click, view.creature_view, object_workbench_target(view, workspace), workspace, backend, shell, command));
    }
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    for (int step = 0; step < 3; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        check_level(step == 1 ? 21 : 20);
    }
    ASSERT_TRUE(submit_browser_history(*authoring, false, now(), error)) << error;
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_TRUE(refresh()) << error;
    check_level(21);
    const auto choose = [&](int slot, int option_key) {
        std::string markup;
        append_creature_classes_markup(markup, view.creature_view, object_workbench_target(view, workspace));
        document->SetInnerRML("<div id='object_workbench' style='position:relative;display:block;width:600px;height:400px;'>" + markup
            + "<div id='creature_class_options' class='combobox_options combobox_popup'></div></div>");
        auto* field = document->GetElementById("creature_class_field_" + std::to_string(slot));
        ASSERT_NE(field, nullptr);
        EXPECT_FALSE(field->HasAttribute("disabled"));
        field->SetProperty("width", "200px");
        field->SetProperty("height", "30px");
        context->Update();
        auto combo = capture_object_workbench_combo_click(field, view, workspace, backend.module_generation(), kernel::resman().generation());
        ASSERT_TRUE(combo);
        if (placed && slot == 1) {
            ASSERT_EQ(backend.console_execute("object.creature.add_class", command).status, CommandStatus::success);
            EXPECT_FALSE(authoring->integer_edit);
        } else {
            ASSERT_EQ(apply_object_workbench_combo_click(*combo, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::class_opened);
        }
        ASSERT_TRUE(await([&] {
            (void)advance_browser_workbench(session, *views, metadata, viewport, presentation,
                view, workspace, bridge, lists, bindings, retained_owner, now(), composition);
            return view.object_details_choices.has_value();
        })) << view.object_details_choices_diagnostic
            << error;
        ASSERT_EQ(composition.classes.phase, BrowserClassesPhase::installed) << composition.classes.diagnostic << " root=" << composition.diagnostic;
        ASSERT_TRUE(view.creature_class_choice);
        ASSERT_EQ(view.creature_class_choice->publication, view.creature_view.creature_class_publication);
        ASSERT_EQ(view.object_details_choices_publication, view.creature_view.creature_class_publication);
        ASSERT_TRUE(active_object_matches_tab(view, workspace));
        ASSERT_EQ(view.object_workbench_surface, ObjectWorkbenchSurface::classes);
        ASSERT_EQ(view.object_details.object, view.creature_class_choice->object);
        ASSERT_EQ(workspace.active_tab_id(), view.creature_class_choice->tab_id);
        const auto* selected_row = find_creature_class_row(view.creature_view.creature_class_presentation, slot);
        ASSERT_NE(selected_row, nullptr);
        ASSERT_EQ(selected_row->class_id, view.creature_class_choice->class_id);
        ASSERT_EQ(selected_row->level, view.creature_class_choice->level);
        ASSERT_EQ(view.object_details_choices->selection, (WorkbenchChoiceSelection{view.object_details.object, selected_row->choice_source, selected_row->choice_property}));
        ASSERT_EQ(view.object_details_choices->current, selected_row->choice_current);
        ASSERT_EQ(view.object_details_combobox_row, uint32_t(slot));
        ASSERT_NE(document->GetElementById("creature_class_field_" + std::to_string(slot)), nullptr);
        ASSERT_NE(document->GetElementById("creature_class_options"), nullptr);
        ASSERT_NE(document->GetElementById("object_workbench"), nullptr);
        ASSERT_TRUE(sync_object_details_combobox(document, view, workspace, true));
        ASSERT_TRUE(view.creature_class_choice) << "popup closed during sync";
        ASSERT_TRUE(view.object_details_choices) << "choices cleared during sync";
        ASSERT_TRUE(view.object_details_combobox.popup_visible());
        context->Update();
        auto* option = document->QuerySelector("#creature_class_options .combobox_option[data-key='" + std::to_string(option_key) + "']");
        ASSERT_NE(option, nullptr) << "options=" << view.object_details_choices->options.size()
                                   << " popup=" << document->GetElementById("creature_class_options")->GetInnerRML();
        combo = capture_object_workbench_combo_click(option, view, workspace, backend.module_generation(), kernel::resman().generation());
        ASSERT_TRUE(combo);
        ASSERT_EQ(apply_object_workbench_combo_click(*combo, document, view, workspace, backend, shell, command), ObjectWorkbenchComboEffect::class_selected);
        ASSERT_TRUE(await(committed));
        ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    };
    // Reuse this host to prove the received spell command/candidate path.
    ASSERT_NO_FATAL_FAILURE(choose(3, 2)); // Bard (1), with known-row controls.
    ASSERT_TRUE(refresh()) << error;
    desired_surface = ObjectWorkbenchSurface::spells;
    view.object_workbench_surface = desired_surface;
    ASSERT_TRUE(await([&] {
        (void)advance_browser_workbench(session, *views, metadata, viewport, presentation,
            view, workspace, bridge, lists, bindings, retained_owner, now(), composition);
        return composition.spells.phase == BrowserSpellsPhase::installed;
    })) << composition.diagnostic;
    auto& spells = view.creature_view;
    ASSERT_TRUE(spells.creature_spells.known_editable);
    ASSERT_FALSE(spells.creature_spells.memorizes);
    ASSERT_EQ(spells.creature_spells.selected_class, 1);
    const auto available = std::ranges::find(spells.creature_spells.rows, false, &CreatureSpellRow::known);
    ASSERT_NE(available, spells.creature_spells.rows.end());
    const int spell_key = available->spell_id;
    backend.bind_server_spells([&](const CommandInvocation& invocation, CommandContext& context) {
        return submit_browser_spell_commands(composition.spells, spells, object_workbench_target(view, workspace),
            workspace, backend, invocation, context);
    });
    document->SetInnerRML("<div class='creature_spell_row' data-key='" + std::to_string(spell_key) + "'><span id='known'>Spell</span></div>");
    auto spell_click = capture_creature_workbench_command_click(document->GetElementById("known"), spells,
        object_workbench_target(view, workspace), workspace, backend.module_generation());
    ASSERT_TRUE(spell_click);
    ASSERT_EQ(spell_click->kind, CreatureWorkbenchCommandKind::known_spell);
    ASSERT_TRUE(execute_creature_workbench_command_click(*spell_click, spells, object_workbench_target(view, workspace), workspace, backend, shell, command));
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    for (int step = 0; step < 4; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        ASSERT_EQ(spells.creature_spells.selected_class, 1);
        const auto changed = std::ranges::find(spells.creature_spells.rows, spell_key, &CreatureSpellRow::spell_id);
        ASSERT_NE(changed, spells.creature_spells.rows.end());
        EXPECT_EQ(changed->known, step == 0 || step == 2);
    }
    // Undo the temporary class replacement; subsequent original checks and the
    // exact saved-file comparison still cover the original lifecycle.
    ASSERT_TRUE(submit_browser_history(*authoring, false, now(), error)) << error;
    ASSERT_TRUE(await(committed));
    desired_surface = ObjectWorkbenchSurface::classes;
    view.object_workbench_surface = desired_surface;
    ASSERT_TRUE(refresh()) << error;
    check_level(21);
    if (placed) {
        ASSERT_EQ(backend.console_execute("object.creature.set_class 3 2", command).status, CommandStatus::pending);
        ASSERT_TRUE(await(committed));
        ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    } else {
        ASSERT_NO_FATAL_FAILURE(choose(3, 3)); // Class 2 replaces class 10, preserving level.
    }
    for (int step = 0; step < 3; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        expected_class = step == 1 ? 10 : 2;
        ASSERT_TRUE(refresh()) << error;
        check_level(21);
    }
    // Cleric supplies prepared spells through the same generic candidate path.
    desired_surface = ObjectWorkbenchSurface::spells;
    view.object_workbench_surface = desired_surface;
    ASSERT_TRUE(await([&] {
        (void)advance_browser_workbench(session, *views, metadata, viewport, presentation,
            view, workspace, bridge, lists, bindings, retained_owner, now(), composition);
        return composition.spells.phase == BrowserSpellsPhase::installed;
    })) << composition.diagnostic;
    ASSERT_TRUE(spells.creature_spells.prepared_editable);
    ASSERT_TRUE(spells.creature_spells.memorizes);
    ASSERT_EQ(spells.creature_spells.selected_class, 2);
    const auto cantrip = std::ranges::find(spells.creature_spells.rows, 0, &CreatureSpellRow::level);
    ASSERT_NE(cantrip, spells.creature_spells.rows.end());
    const int prepared_key = cantrip->spell_id;
    const int prior_uses = cantrip->uses;
    document->SetInnerRML("<button class='creature_spell_increment' data-spell='" + std::to_string(prepared_key) + "' id='prepare'>+</button>");
    auto prepare_click = capture_creature_workbench_command_click(document->GetElementById("prepare"), spells,
        object_workbench_target(view, workspace), workspace, backend.module_generation());
    ASSERT_TRUE(prepare_click);
    ASSERT_EQ(prepare_click->kind, CreatureWorkbenchCommandKind::memorized_spell);
    ASSERT_TRUE(execute_creature_workbench_command_click(*prepare_click, spells,
        object_workbench_target(view, workspace), workspace, backend, shell, command));
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    for (int step = 0; step < 4; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        ASSERT_EQ(spells.creature_spells.selected_class, 2);
        const auto changed = std::ranges::find(spells.creature_spells.rows, prepared_key, &CreatureSpellRow::spell_id);
        ASSERT_NE(changed, spells.creature_spells.rows.end());
        EXPECT_EQ(changed->uses, prior_uses + (step == 0 || step == 2 ? 1 : 0));
    }
    const auto prepare_command = "object.creature.adjust_memorized_spell 2 " + std::to_string(prepared_key)
        + " " + std::to_string(spells.creature_spells.selected_metamagic) + " 1";
    ASSERT_EQ(backend.console_execute(prepare_command, command).status, CommandStatus::pending);
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(refresh()) << error;
    document->SetInnerRML("<button class='creature_spell_decrement' data-spell='" + std::to_string(prepared_key) + "' id='unprepare'>-</button>");
    prepare_click = capture_creature_workbench_command_click(document->GetElementById("unprepare"), spells,
        object_workbench_target(view, workspace), workspace, backend.module_generation());
    ASSERT_TRUE(prepare_click);
    ASSERT_EQ(prepare_click->delta, -1);
    ASSERT_TRUE(execute_creature_workbench_command_click(*prepare_click, spells,
        object_workbench_target(view, workspace), workspace, backend, shell, command));
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(refresh()) << error;
    const auto unprepared = std::ranges::find(spells.creature_spells.rows, prepared_key, &CreatureSpellRow::spell_id);
    ASSERT_NE(unprepared, spells.creature_spells.rows.end());
    EXPECT_EQ(unprepared->uses, prior_uses);
    // Keep the restored use through shutdown and verify the received view on restart.
    ASSERT_TRUE(submit_browser_history(*authoring, false, now(), error)) << error;
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(refresh()) << error;
    desired_surface = ObjectWorkbenchSurface::classes;
    view.object_workbench_surface = desired_surface;
    ASSERT_TRUE(await([&] {
        (void)advance_browser_workbench(session, *views, metadata, viewport, presentation,
            view, workspace, bridge, lists, bindings, retained_owner, now(), composition);
        return composition.classes.phase == BrowserClassesPhase::installed;
    })) << composition.diagnostic;
    ASSERT_NO_FATAL_FAILURE(choose(1, 2)); // Add class 1 in the first explicit available slot.
    for (int step = 0; step < 3; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        const auto& rows = view.creature_view.creature_class_presentation.rows;
        const auto added = std::ranges::find(rows, 1, &CreatureClassPresentationRow::slot);
        if (step == 1) {
            EXPECT_EQ(added, rows.end());
        } else {
            ASSERT_NE(added, rows.end());
            EXPECT_EQ(added->class_id, 1);
            EXPECT_EQ(added->level, 1);
        }
    }
    creature_json["nwn1.propsets.CreatureLevels"]["classes"][3] = 2;
    creature_json["nwn1.propsets.CreatureLevels"]["classes"][1] = 1;
    creature_json["nwn1.propsets.CreatureLevels"]["class_levels"][1] = 1;
    creature_json["nwn1.propsets.CreatureSpellbook"]["entries"].erase(2); // Replaced class 10 only.
    // Undoing unprepare restores the authored slot and its readied use.
    auto& expected_spells = creature_json["nwn1.propsets.CreatureSpellbook"]["entries"];
    expected_spells.insert(expected_spells.begin() + 1,
        nlohmann::json{{"class_id", 2}, {"spell_level", 0}, {"slot", 0},
            {"spell_id", prepared_key}, {"metamagic", 0}, {"flags", 1}});
    creature_json["nwn1.propsets.CreatureLevels"]["class_levels"][3] = 21;
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    backend.disconnect_workspace();
    nlohmann::json saved;
    {
        std::ifstream file{path};
        file >> saved;
    }
    EXPECT_EQ(saved, original);

    // Reconnect to a fresh process: live handles are reacquired, while the native
    // path/child UUID identifies the authored creature across server lifetimes.
    root = 0;
    retained_owner = ObjectHandle{};
    composition = {};
    restoration.reset();
    presentation = {};
    ASSERT_EQ(backend.open_recent_workspace({"classes", path_to_string(std::filesystem::absolute(project))},
                         ROLLNW_TEST_CLIENT_EXECUTABLE, {})
                  .status,
        CommandStatus::pending);
    ASSERT_TRUE(wait_for_workspace(backend)) << backend.workspace_target().activity;
    ASSERT_TRUE(await([&] { return backend.server_metadata().phase == BrowserMetadataPhase::ready; }));
    const auto previous_world = metadata.world;
    metadata = backend.server_metadata();
    EXPECT_NE(metadata.world, previous_world);
    ASSERT_TRUE(begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], now(), error)) << error;
    ASSERT_TRUE(await([&] { return authoring->phase == BrowserAuthoringPhase::ready; }));
    const auto restarted_entry = std::ranges::find(session.catalog, resource_path, &CatalogResource::path);
    ASSERT_NE(restarted_entry, session.catalog.end());
    resource = restarted_entry->id;
    if (placed) {
        workspace.open_area_tab(resource_path, "Classes");
    } else {
        workspace.open_tab("classes", "Classes", WorkspaceTabKind::preview).detail = resource_path;
    }
    workspace.read_only = true;
    command.active_tab_id = workspace.active_tab_id();
    ASSERT_TRUE(refresh()) << error;
    check_level(21);
    const auto& restarted_rows = view.creature_view.creature_class_presentation.rows;
    const auto added = std::ranges::find(restarted_rows, 1, &CreatureClassPresentationRow::slot);
    ASSERT_NE(added, restarted_rows.end());
    EXPECT_EQ(added->class_id, 1);
    EXPECT_EQ(added->level, 1);
    desired_surface = ObjectWorkbenchSurface::spells;
    view.object_workbench_surface = desired_surface;
    ASSERT_TRUE(await([&] {
        (void)advance_browser_workbench(session, *views, metadata, viewport, presentation,
            view, workspace, bridge, lists, bindings, retained_owner, now(), composition);
        return composition.spells.phase == BrowserSpellsPhase::installed;
    })) << composition.diagnostic;
    spells.creature_spell_selection = CreatureSpellSelection{2, 0};
    ASSERT_TRUE(await([&] {
        (void)advance_browser_workbench(session, *views, metadata, viewport, presentation,
            view, workspace, bridge, lists, bindings, retained_owner, now(), composition);
        return composition.spells.phase == BrowserSpellsPhase::installed
            && !spells.creature_spell_selection && spells.creature_spells.selected_class == 2;
    })) << composition.diagnostic;
    const auto recovered_spell = std::ranges::find(spells.creature_spells.rows, prepared_key, &CreatureSpellRow::spell_id);
    ASSERT_NE(recovered_spell, spells.creature_spells.rows.end());
    EXPECT_EQ(recovered_spell->uses, prior_uses + 1);
    EXPECT_TRUE(spells.creature_spells.prepared_editable);
    desired_surface = ObjectWorkbenchSurface::classes;
    view.object_workbench_surface = desired_surface;
    ASSERT_TRUE(await([&] {
        (void)advance_browser_workbench(session, *views, metadata, viewport, presentation,
            view, workspace, bridge, lists, bindings, retained_owner, now(), composition);
        return composition.classes.phase == BrowserClassesPhase::installed;
    })) << composition.diagnostic;
    document->SetInnerRML("<button class='creature_class_level_adjust' data-slot='3' data-delta='1' id='level'>+</button>");
    click = capture_creature_workbench_command_click(document->GetElementById("level"), view.creature_view,
        object_workbench_target(view, workspace), workspace, backend.module_generation());
    ASSERT_TRUE(click);
    ASSERT_TRUE(execute_creature_workbench_command_click(*click, view.creature_view,
        object_workbench_target(view, workspace), workspace, backend, shell, command));
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    ASSERT_TRUE(refresh()) << error;
    check_level(22);
    if (placed) {
        backend.bind_server_class_commands([&](const CommandInvocation& invocation, CommandContext& context) {
            return submit_workbench_class_commands(document, view, workspace, backend, shell, invocation, context);
        });
        ASSERT_EQ(backend.console_execute("object.creature.remove_class 3", command).status, CommandStatus::pending);
    } else {
        document->SetInnerRML("<button class='creature_class_remove' data-slot='3' id='remove'>Remove</button>");
        click = capture_creature_workbench_command_click(document->GetElementById("remove"), view.creature_view,
            object_workbench_target(view, workspace), workspace, backend.module_generation());
        ASSERT_TRUE(click);
        ASSERT_EQ(click->kind, CreatureWorkbenchCommandKind::remove_class);
        ASSERT_TRUE(execute_creature_workbench_command_click(*click, view.creature_view,
            object_workbench_target(view, workspace), workspace, backend, shell, command));
    }
    ASSERT_TRUE(await(committed));
    ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
    for (int step = 0; step < 3; ++step) {
        if (step) {
            ASSERT_TRUE(submit_browser_history(*authoring, step == 2, now(), error)) << error;
            ASSERT_TRUE(await(committed));
            ASSERT_EQ(authoring->outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring->diagnostic;
        }
        ASSERT_TRUE(refresh()) << error;
        if (step == 1) {
            check_level(22);
        } else {
            const auto& rows = view.creature_view.creature_class_presentation.rows;
            ASSERT_EQ(rows.size(), 2u);
            EXPECT_EQ(rows[0].slot, 0);
            EXPECT_EQ(rows[0].class_id, 4);
            EXPECT_EQ(rows[0].level, 7);
            EXPECT_EQ(rows[1].slot, 1);
            EXPECT_EQ(rows[1].class_id, 1);
            EXPECT_EQ(rows[1].level, 1);
        }
    }
    backend.disconnect_workspace();
    {
        std::ifstream file{path};
        file >> saved;
    }
    creature_json["nwn1.propsets.CreatureLevels"]["classes"][3] = -1;
    creature_json["nwn1.propsets.CreatureLevels"]["class_levels"][3] = 0;
    creature_json["nwn1.propsets.CreatureSpellbook"]["entries"].erase(1); // Prepared slot belongs to removed class 2.
    creature_json["nwn1.propsets.CreatureSpellbook"]["entries"].erase(0);
    EXPECT_EQ(saved, original);
}

TEST_F(ClientExternalWorkbench, ReceivedClassesCommitUndoRedoAndSaveThroughOwnedServer)
{
    check_connected_classes(false);
}

TEST_F(ClientExternalWorkbench, PlacedClassesCommitUndoRedoAndSaveByChildIdentity)
{
    check_connected_classes(true);
}

TEST(ClientLifecycleCommandBus, ServerAuthoringFlagAllowsLifecycleCommandsUnderReadOnly)
{
    CommandBus bus;
    int server_calls = 0;
    int local_only_calls = 0;
    ASSERT_TRUE(bus.register_command(
        CommandSpec{.id = "area.new", .title = "New Area", .flags = CommandFlags::authoring | CommandFlags::server_authoring},
        [&](const CommandInvocation&, CommandContext&) {
            ++server_calls;
            return CommandResult{CommandStatus::pending};
        }));
    ASSERT_TRUE(bus.register_command(
        CommandSpec{.id = "local.only", .title = "Local Only", .flags = CommandFlags::authoring},
        [&](const CommandInvocation&, CommandContext&) {
            ++local_only_calls;
            return CommandResult{CommandStatus::success};
        }));
    bus.set_read_only(true);
    EXPECT_EQ(bus.execute("area.new", {}, {}).status, CommandStatus::pending);
    EXPECT_EQ(bus.execute("local.only", {}, {}).status, CommandStatus::rejected);
    EXPECT_EQ(server_calls, 1);
    EXPECT_EQ(local_only_calls, 0);
}
