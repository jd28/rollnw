#include "rollnw_client_browser_workspace_fixtures.hpp"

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
