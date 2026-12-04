#include "rollnw_client_browser_workspace_fixtures.hpp"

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
