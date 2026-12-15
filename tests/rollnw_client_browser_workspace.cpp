#include "rollnw_client_browser_workspace_fixtures.hpp"

#include <nw/render/viewer/area_lighting.hpp>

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

TEST_F(ClientShellView, AreaTimeCommandsUseDawnAsThePreviewOrigin)
{
    ShellController shell;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    for (const auto& [hour, phase] : std::array{
             std::pair{"0", 0.75f}, std::pair{"6", 0.0f}, std::pair{"12", 0.25f},
             std::pair{"18", 0.5f}, std::pair{"24", 0.75f}}) {
        ASSERT_TRUE(backend.console_execute(std::string{"area.set_time "} + hour, {}).ok());
        EXPECT_DOUBLE_EQ(shell.viewer_module_time.phase_at_hour(shell.viewer_area_hour), phase);
        EXPECT_FALSE(shell.viewer_area_day_night_autoplay);
    }
    shell.advance_viewer_area_time(120);
    EXPECT_DOUBLE_EQ(shell.viewer_area_hour, 0);
    ASSERT_TRUE(backend.console_execute("area.toggle_time", {}).ok());
    EXPECT_TRUE(shell.viewer_area_day_night_autoplay);
    shell.advance_viewer_area_time(120);
    EXPECT_DOUBLE_EQ(shell.viewer_area_hour, 1);

    shell.set_viewer_module_time({.start_hour = 9, .dawn_hour = 5, .dusk_hour = 21, .minutes_per_hour = 4});
    ASSERT_TRUE(backend.console_execute("area.set_time 5", {}).ok());
    EXPECT_DOUBLE_EQ(shell.viewer_module_time.phase_at_hour(shell.viewer_area_hour), 0);
    ASSERT_TRUE(backend.console_execute("area.set_time 21", {}).ok());
    EXPECT_DOUBLE_EQ(shell.viewer_module_time.phase_at_hour(shell.viewer_area_hour), 0.5);
    ASSERT_TRUE(backend.console_execute("area.toggle_time", {}).ok());
    shell.advance_viewer_area_time(120);
    EXPECT_DOUBLE_EQ(shell.viewer_area_hour, 21.5);
}

TEST_F(ClientShellView, AreaTimeUsesModulePaceAndWrapsWithoutAnAcceleratedPreview)
{
    ShellController shell;
    shell.set_viewer_module_time({.start_hour = 13, .dawn_hour = 6, .dusk_hour = 18, .minutes_per_hour = 2});
    EXPECT_DOUBLE_EQ(shell.viewer_area_hour, 13);
    shell.advance_viewer_area_time(45);
    EXPECT_DOUBLE_EQ(shell.viewer_area_hour, 13.375);
    shell.advance_viewer_area_time(555);
    EXPECT_DOUBLE_EQ(shell.viewer_area_hour, 18);
    shell.advance_viewer_area_time(2280);
    EXPECT_DOUBLE_EQ(shell.viewer_area_hour, 13);
    shell.advance_viewer_area_time(-1);
    shell.advance_viewer_area_time(NAN);
    EXPECT_DOUBLE_EQ(shell.viewer_area_hour, 13);

    shell.set_viewer_module_time({.start_hour = 22, .dawn_hour = 20, .dusk_hour = 4, .minutes_per_hour = 1});
    EXPECT_DOUBLE_EQ(shell.viewer_module_time.phase_at_hour(shell.viewer_area_hour), 0.125);
    shell.advance_viewer_area_time(120);
    EXPECT_DOUBLE_EQ(shell.viewer_module_time.phase_at_hour(shell.viewer_area_hour), 0.25);
    shell.advance_viewer_area_time(240);
    EXPECT_DOUBLE_EQ(shell.viewer_module_time.phase_at_hour(shell.viewer_area_hour), 0.5);

    shell.set_viewer_module_time({.start_hour = 24, .dawn_hour = 4, .dusk_hour = 4, .minutes_per_hour = 0});
    EXPECT_EQ(shell.viewer_module_time, ModuleTimeConfig{});
    EXPECT_DOUBLE_EQ(shell.viewer_area_hour, 13);
}

TEST_F(ClientShellView, WeatherWindOverridesOnlyWindUntilReset)
{
    ShellController shell;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    ASSERT_TRUE(backend.console_execute("area.weather.wind -0.6 0.8", {}).ok());
    EXPECT_FALSE(shell.viewer_area_weather);
    ASSERT_TRUE(backend.live_console_execute("area.weather.snow 0.5").ok());
    for (auto line : {"area.weather.wind", "area.weather.wind 1", "area.weather.wind 1 1",
             "area.weather.wind 0 nan", "area.weather.wind 0 0.2x", "area.weather.wind 1 0 2"}) {
        EXPECT_FALSE(backend.live_console_execute(line).ok()) << line;
    }
    EXPECT_EQ(shell.viewer_area_wind, glm::vec2(-0.6f, 0.8f));
    ASSERT_TRUE(backend.live_console_execute("area.weather.wind auto").ok());
    EXPECT_FALSE(shell.viewer_area_wind);
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->snow, 0.5f);
    ASSERT_TRUE(backend.live_console_execute("area.weather.wind 0 0").ok());
    EXPECT_EQ(shell.viewer_area_wind, glm::vec2(0));
    ASSERT_TRUE(backend.live_console_execute("area.weather.auto").ok());
    EXPECT_FALSE(shell.viewer_area_wind);
    EXPECT_FALSE(shell.viewer_area_weather);
}

TEST_F(ClientShellView, WeatherTerminalPreviewsAreLocalAndRejectInvalidStrength)
{
    ShellController shell;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    CommandContext command{.source = CommandSource::terminal, .workspace = &workspace};
    ASSERT_TRUE(backend.console_execute("area.weather rain:0.15", command).ok());
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->rain, 0.15f);
    EXPECT_FALSE(backend.console_execute("area.weather snow:2", command).ok());
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->rain, 0.15f);
    ASSERT_TRUE(backend.console_execute("area.weather snow:1", command).ok());
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->snow, 1);
    ASSERT_TRUE(backend.console_execute("area.weather clear", command).ok());
    EXPECT_EQ(shell.viewer_area_weather, nw::WeatherState{});
    ASSERT_TRUE(backend.console_execute("area.weather auto", command).ok());
    EXPECT_FALSE(shell.viewer_area_weather);
    EXPECT_EQ(shell.viewer_area_reload_generation, 0u);
}

TEST_F(ClientShellView, LiveTerminalAcceptsOnlyLocalWeatherPreviewsFromTheEditor)
{
    ShellController shell;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });

    ASSERT_TRUE(backend.live_console_execute("area.weather rain:0.15").ok());
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->rain, 0.15f);
    for (const auto line : {"area.weather", "area.weather snow:2", "area.weather auto extra",
             "area.weather rain:nan", "area.weather \"snow:1"}) {
        EXPECT_EQ(backend.live_console_execute(line).status, CommandStatus::rejected) << line;
    }
    for (const auto line : {"area.weathered auto", "area.toggle_time", "toolset.open"}) {
        EXPECT_EQ(backend.live_console_execute(line).status, CommandStatus::unknown_command) << line;
    }
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->rain, 0.15f);
    ASSERT_TRUE(backend.live_console_execute(" area.weather  snow:1 ").ok());
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->snow, 1.0f);
    ASSERT_TRUE(backend.live_console_execute("area.weather clear").ok());
    EXPECT_EQ(shell.viewer_area_weather, nw::WeatherState{});
    ASSERT_TRUE(backend.live_console_execute("area.weather auto").ok());
    EXPECT_FALSE(shell.viewer_area_weather);
    EXPECT_EQ(shell.viewer_area_reload_generation, 0u);
}

TEST_F(ClientShellView, WeatherCommandsWorkWithoutPaletteArgumentsAndResumeExactly)
{
    ShellController shell;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    workspace.open_tab("editor", "Editor", WorkspaceTabKind::area);
    const auto commands = backend.list_commands("weather");
    for (const auto id : {"area.weather.auto", "area.weather.clear", "area.weather.rain",
             "area.weather.snow", "area.weather.toggle"}) {
        SCOPED_TRACE(id);
        ASSERT_NE(std::ranges::find(commands, id, &CommandSpec::id), commands.end());
        const auto result = backend.execute_command(id, {}, {.source = CommandSource::palette});
        ASSERT_TRUE(result.ok()) << result.message;
        EXPECT_TRUE(result.weather_preview_changed);
        EXPECT_FALSE(result.undo_action);
    }
    EXPECT_EQ(shell.viewer_area_weather, nw::WeatherState{});
    ASSERT_TRUE(backend.live_console_execute("area.weather.toggle").ok());
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->snow, 0.5f);
    ASSERT_TRUE(backend.live_console_execute("area.weather.rain 0.137").ok());
    const auto rain = shell.viewer_area_weather;
    ASSERT_TRUE(rain);
    EXPECT_FLOAT_EQ(rain->rain, 0.137f);
    EXPECT_FLOAT_EQ(rain->snow, 0);
    ASSERT_TRUE(backend.live_console_execute("area.weather.clear").ok());
    ASSERT_TRUE(backend.live_console_execute("area.weather clear").ok());
    for (const auto line : {"area.weather.rain nan", "area.weather.snow -1", "area.weather.rain 1.1",
             "area.weather.snow 0.2x", "area.weather.snow 0 1", "area.weather.auto now",
             "area.weather.toggle 1", "area.weather.clear 1", "area.weather toggle"}) {
        EXPECT_EQ(backend.live_console_execute(line).status, CommandStatus::rejected) << line;
    }
    for (const auto line : {"area.weather.rainfall", "area.weather.save", "area.weather.toggle.extra"}) {
        EXPECT_EQ(backend.live_console_execute(line).status, CommandStatus::unknown_command) << line;
    }
    EXPECT_EQ(shell.viewer_area_weather, nw::WeatherState{});
    ASSERT_TRUE(backend.console_execute("area.weather.toggle", {}).ok());
    EXPECT_EQ(shell.viewer_area_weather, rain);
    ASSERT_TRUE(backend.live_console_execute("area.weather.snow 1").ok());
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->snow, 1);
    ASSERT_TRUE(backend.live_console_execute("area.weather.rain 0").ok());
    EXPECT_EQ(shell.viewer_area_weather, nw::WeatherState{});
    ASSERT_TRUE(backend.live_console_execute("area.weather.auto").ok());
    EXPECT_FALSE(shell.viewer_area_weather);
    ASSERT_TRUE(backend.live_console_execute("area.weather.toggle").ok());
    EXPECT_EQ(shell.viewer_area_weather, nw::WeatherState{});
    ASSERT_TRUE(backend.live_console_execute("area.weather.toggle").ok());
    EXPECT_FALSE(shell.viewer_area_weather);
    EXPECT_FALSE(workspace.has_dirty_tabs());
    EXPECT_TRUE(workspace.active_tab()->undo_stack.empty());
    EXPECT_EQ(shell.viewer_area_reload_generation, 0u);
}

TEST_F(ClientShellView, WeatherReadoutSeparatesForecastFromLocalPreviews)
{
    std::string markup;
    append_area_weather_controls(markup);
    document->GetElementById("workspace_content")->SetInnerRML(markup);
    auto* label = document->GetElementById("area_weather_source");
    auto* current = document->GetElementById("area_weather_current");
    auto* forecast = document->GetElementById("area_weather_forecast");
    auto* slider = document->GetElementById("area_weather_slider");
    ASSERT_TRUE(label && current && forecast && slider);

    WeatherReadout previous;
    nw::render::viewer::AreaWeatherFrame weather;
    weather.forecast = {.rain = 0.41f, .snow = 0.1f, .wind_x = -0.3f, .wind_y = 0.4f};
    weather.displayed = weather.forecast;
    sync_area_weather_conditions(document, previous, &weather, false);
    EXPECT_EQ(label->GetInnerRML(), "Forecast now");
    EXPECT_EQ(current->GetInnerRML(), "Rain 41% · Snow 10% · Wind 50%");
    EXPECT_NE(forecast->GetInnerRML().find("intensity"), std::string::npos);
    const auto* unchanged = current->GetFirstChild();
    weather.forecast.rain = weather.displayed.rain = 0.411f;
    sync_area_weather_conditions(document, previous, &weather, false);
    EXPECT_EQ(current->GetFirstChild(), unchanged);

    weather.weather_overridden = true;
    weather.displayed = {};
    sync_area_weather_conditions(document, previous, &weather, false);
    EXPECT_EQ(label->GetInnerRML(), "Manual preview");
    EXPECT_EQ(current->GetInnerRML(), "Dry · Wind 0%");
    EXPECT_NE(forecast->GetInnerRML().find("Rain 41% · Snow 10% · Wind 50%"), std::string::npos);
    weather.displayed = {.snow = 0.75f, .wind_x = 0.75f};
    weather.forecast = {.cloud_cover = 0.45f};
    sync_area_weather_conditions(document, previous, &weather, true);
    EXPECT_EQ(label->GetInnerRML(), "Chance preview");
    EXPECT_EQ(current->GetInnerRML(), "Snow 75% · Wind 75%");
    EXPECT_NE(forecast->GetInnerRML().find("Clouds 45%"), std::string::npos);
    weather.weather_overridden = false;
    weather.wind_overridden = true;
    weather.displayed = {.wind_y = -1, .cloud_cover = 0.45f};
    sync_area_weather_conditions(document, previous, &weather, false);
    EXPECT_EQ(label->GetInnerRML(), "Wind preview");
    EXPECT_EQ(current->GetInnerRML(), "Clouds 45% · Wind 100%");
    weather.wind_overridden = false;
    weather.displayed = weather.forecast;
    sync_area_weather_conditions(document, previous, &weather, false);
    EXPECT_EQ(label->GetInnerRML(), "Forecast now");
    EXPECT_EQ(current->GetInnerRML(), "Clouds 45% · Wind 0%");
    sync_area_weather_conditions(document, previous, nullptr, false);
    EXPECT_EQ(current->GetInnerRML(), "Unavailable");
    EXPECT_EQ(document->GetElementById("area_weather_slider"), slider);
}

TEST_F(ClientShellView, WeatherTabChangesIntensityWithoutRebuildingTheArea)
{
    ShellController shell;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(nullptr, &shell, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    class Listener final : public Rml::EventListener {
    public:
        Listener(ToolsetBackend& backend, ShellController& shell)
            : backend_(backend)
            , shell_(shell)
        {
        }
        void ProcessEvent(Rml::Event& event) override
        {
            process_area_weather_control(event, backend_, shell_);
        }
        ToolsetBackend& backend_;
        ShellController& shell_;
    } listener{backend, shell};
    context->AddEventListener("click", &listener);
    context->AddEventListener("change", &listener);
    const auto remove = create_scope_exit([&] {
        context->RemoveEventListener("click", &listener);
        context->RemoveEventListener("change", &listener);
    });
    // No native fields are needed for local weather previews.
    ObjectWorkbenchViewState workbench;
    workspace.open_area_tab("areas/preview.caf.json", "Preview");
    workspace.read_only = true;
    workbench.object_details.object = nw::ObjectHandle{nw::ObjectID{7}, nw::ObjectType::area, 1};
    workbench.object_details.external = true;
    workbench.object_details.status = ObjectDetailsStatus::ready;
    workbench.active_object_tab_id = workspace.active_tab_id();
    workbench.object_resource = workspace.active_tab()->detail;
    const auto render = [&](AreaWorkspaceSurface surface) {
        std::string markup;
        append_workspace_document_markup(markup, *workspace.active_tab(), workspace, backend,
            workbench, surface, AreaTileEditorState{}, DialogViewState{}, workbench.object_details.object);
        document->GetElementById("workspace_content")->SetInnerRML(markup);
        sync_area_weather_controls(document, shell);
        apply_shell_layout(document, shell, {});
        context->Update();
        auto* bar = document->QuerySelector(".workspace_area_toolbar");
        ASSERT_NE(bar, nullptr);
        EXPECT_EQ(bar->QuerySelector(".area_weather_button"), nullptr);
        EXPECT_EQ(bar->QuerySelector("#area_weather_slider"), nullptr);
    };
    const auto select = [&](const char* selector) {
        auto click = capture_object_workbench_surface_click(document->QuerySelector(selector));
        ASSERT_TRUE(click);
        ASSERT_TRUE(apply_object_workbench_surface_click(*click, workbench, document, backend));
        render(AreaWorkspaceSurface::properties);
    };
    ASSERT_NO_FATAL_FAILURE(render(AreaWorkspaceSurface::properties));
    ASSERT_NE(document->GetElementById("property_tree_rows"), nullptr);
    EXPECT_EQ(document->GetElementById("area_weather_preview"), nullptr);
    ASSERT_NO_FATAL_FAILURE(select(".object_workbench_tab[data-surface='weather']"));
    ASSERT_EQ(workbench.object_workbench_surface, ObjectWorkbenchSurface::weather);
    auto* viewport = document->GetElementById("workspace_viewer_viewport");
    auto* panel = document->GetElementById("object_workbench");
    auto* slider = document->GetElementById("area_weather_slider");
    auto* rain = document->GetElementById("area.weather.rain");
    auto* clear = document->GetElementById("area.weather.toggle");
    ASSERT_TRUE(viewport && panel && slider && rain && clear);
    auto* preview = panel->QuerySelector("#area_weather_preview");
    ASSERT_NE(preview, nullptr);
    WeatherReadout previous;
    nw::render::viewer::AreaWeatherFrame weather;
    sync_area_weather_conditions(document, previous, &weather, false);
    context->Update();
    const auto height = preview->GetOffsetHeight();
    EXPECT_GT(document->GetElementById("area_weather_hint")->GetOffsetHeight(), 0);
    weather.weather_overridden = true;
    weather.displayed.snow = 0.75f;
    sync_area_weather_conditions(document, previous, &weather, true);
    context->Update();
    EXPECT_EQ(preview->GetOffsetHeight(), height);
    EXPECT_TRUE(document->GetElementById("area.weather.auto")->IsClassSet("active"));
    const auto clear_left = clear->GetAbsoluteLeft();
    EXPECT_FALSE(slider->IsVisible(true));
    rain->Click();
    context->Update();
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->rain, 0.5f);
    EXPECT_TRUE(rain->IsClassSet("active"));
    EXPECT_TRUE(slider->IsVisible(true));
    EXPECT_NEAR(clear->GetAbsoluteLeft(), clear_left, 1);
    Rml::Dictionary change;
    change["value"] = 15.0f;
    slider->DispatchEvent("change", change);
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->rain, 0.15f);
    EXPECT_EQ(document->GetElementById("area_weather_percent")->GetInnerRML(), "15%");
    clear->Click();
    EXPECT_EQ(shell.viewer_area_weather, nw::WeatherState{});
    clear->Click();
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->rain, 0.15f);
    ASSERT_TRUE(backend.console_execute("area.weather.snow 0.137", {}).ok());
    sync_area_weather_controls(document, shell);
    context->Update();
    EXPECT_EQ(slider->GetAttribute<int>("value", 0), 14);
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->snow, 0.137f);
    EXPECT_EQ(document->GetElementById("workspace_viewer_viewport"), viewport);
    EXPECT_EQ(document->GetElementById("object_workbench"), panel);
    EXPECT_EQ(document->GetElementById("area_weather_slider"), slider);
    EXPECT_EQ(shell.viewer_area_reload_generation, 0u);

    ASSERT_NO_FATAL_FAILURE(select(".object_workbench_tab[data-surface='details']"));
    EXPECT_EQ(document->GetElementById("area_weather_preview"), nullptr);
    ASSERT_NO_FATAL_FAILURE(render(AreaWorkspaceSurface::tiles));
    EXPECT_EQ(document->GetElementById("area_weather_preview"), nullptr);
    ASSERT_NO_FATAL_FAILURE(render(AreaWorkspaceSurface::properties));
    ASSERT_NO_FATAL_FAILURE(select(".object_workbench_tab[data-surface='weather']"));
    ASSERT_TRUE(shell.viewer_area_weather);
    EXPECT_FLOAT_EQ(shell.viewer_area_weather->snow, 0.137f);
    ASSERT_NE(document->GetElementById("area.weather.snow"), nullptr);
    EXPECT_TRUE(document->GetElementById("area.weather.snow")->IsClassSet("active"));
    document->GetElementById("area.weather.auto")->Click();
    EXPECT_FALSE(shell.viewer_area_weather);
    EXPECT_FALSE(workspace.has_dirty_tabs());
    EXPECT_TRUE(workspace.active_tab()->undo_stack.empty());

    show_editor(AreaWorkspaceSurface::objects, WorkspaceTabKind::preview, nw::ObjectType::sound);
    EXPECT_EQ(document->QuerySelector(".object_workbench_tab[data-surface='weather']"), nullptr);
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
