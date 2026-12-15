#include "rollnw_client_browser_workspace_fixtures.hpp"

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
    const auto radius = [&] { return nw::read_sound_display(sound->handle())->distance_max; };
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
    for (const char* name : {"classes", "inventory", "weather", "unknown", "", "Sounds"}) {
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

TEST(ClientColorPicker, HexUsesLowByteRedAndRejectsIncompleteOrExcessInput)
{
    EXPECT_EQ(color_hex(0x0000ff), "#FF0000");
    EXPECT_EQ(color_hex(0xff0000), "#0000FF");
    EXPECT_EQ(color_hex(0x917e68), "#687E91");
    EXPECT_EQ(parse_color_hex("687e91"), 0x917e68);
    for (const auto color : {0, 0xffffff, 0x643232, 0xc86464, 0x917e68, 0x010203}) {
        EXPECT_EQ(parse_color_hex(color_hex(color)), color);
    }
    for (const auto* invalid : {"", "#fff", "-12345", "#1234xy", "#1234567", "0x123456", "112233 "}) {
        EXPECT_FALSE(parse_color_hex(invalid)) << invalid;
    }
}

TEST_F(ClientObjectWorkbench, AreaPropertiesPartitionWeatherAndKeepSnapshotIndices)
{
    workspace.open_area_tab("areas/weather.caf.json", "Weather");
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    activate(area->handle());
    ASSERT_EQ(view.object_details.status, ObjectDetailsStatus::ready) << view.object_details.diagnostic;
    const auto show = [&](ObjectWorkbenchSurface surface) {
        select_surface(surface);
        std::string markup;
        append_object_workbench_markup(markup, view, workspace, backend);
        document->GetElementById("workspace_content")->SetInnerRML(markup);
        document->GetElementById("property_tree_rows")->SetProperty("min-height", "1100dp");
        context->Update();
        ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
        context->Update();
    };
    const auto properties = [&] { return document->GetElementById("property_tree_rows")->GetInnerRML(); };
    ASSERT_NO_FATAL_FAILURE(show(ObjectWorkbenchSurface::details));
    const auto details = properties();
    EXPECT_NE(details.find("Interior"), std::string::npos);
    EXPECT_EQ(details.find("Wind Power"), std::string::npos);
    EXPECT_EQ(details.find("Sun Shadows"), std::string::npos);
    const auto detail_rows = active_details_row_count(view, workspace);
    ASSERT_NO_FATAL_FAILURE(show(ObjectWorkbenchSurface::weather));
    EXPECT_EQ(detail_rows + active_details_row_count(view, workspace), view.object_details.rows.size());
    const auto weather = properties();
    for (const auto label : {"Wind Power", "Rain Chance", "Snow Chance", "Lightning Chance",
             "Day/Night Cycle", "Sun Shadows", "Moon Shadows", "Sun Fog Color", "Fog Clip Distance"}) {
        EXPECT_NE(weather.find(label), std::string::npos) << label;
    }
    EXPECT_EQ(weather.find("Interior"), std::string::npos);
    const auto* toggle = document->QuerySelector(".object_details_boolean");
    ASSERT_NE(toggle, nullptr);
    const int index = toggle->GetAttribute<int>("data-row", -1);
    ASSERT_GE(index, 0);
    ASSERT_LT(size_t(index), view.object_details.rows.size());
    EXPECT_EQ(view.object_details.text_view(view.object_details.rows[index].label), "Day/Night Cycle");
}

TEST_F(ClientObjectWorkbench, AreaColorPickerPreviewsCancelsAndAppliesOneUndo)
{
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(area, nullptr);
    area->weather.color_sun_fog = 0x917e68;
    area->weather.color_sun_diffuse = 0xffffff;
    workspace.open_area_tab("areas/colors.caf.json", "Colors");
    activate(area->handle());
    ASSERT_EQ(view.object_details.status, ObjectDetailsStatus::ready) << view.object_details.diagnostic;
    ASSERT_EQ(std::ranges::count(view.object_details.rows, ObjectDetailsEditorKind::area_color, &ObjectDetailsRow::editor), 6);
    select_surface(ObjectWorkbenchSurface::weather);
    auto* content = document->GetElementById("workspace_content");
    ASSERT_NE(content, nullptr);
    content->SetInnerRML("<div id='property_tree_rows' style='width:500px;height:1000px;overflow:auto;'></div>");
    context->Update();
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    context->Update();
    Listener listener{*this};
    const std::array events{"click", "change", "mousedown", "mousemove", "mouseup"};
    for (const auto* name : events) {
        context->AddEventListener(name, &listener);
    }
    const auto remove = create_scope_exit([&] {
        for (const auto* name : events) {
            context->RemoveEventListener(name, &listener);
        }
    });
    auto* swatch = document->QuerySelector(".object_details_color[data-current='9535080']");
    ASSERT_NE(swatch, nullptr);
    ASSERT_NE(swatch->GetChild(0), nullptr);
    EXPECT_GE(swatch->GetChild(0)->GetClientWidth(), 24);
    swatch->Click();
    context->Update();
    ASSERT_TRUE(view.color_picker);
    const auto get = [&](const char* id) { return document->GetElementById(id); };
    const auto field = [&](const char* id) { return rmlui_dynamic_cast<Rml::ElementFormControlInput*>(get(id)); };
    for (auto* name : {"color_hex", "color_r", "color_g", "color_b"}) {
        ASSERT_NE(field(name), nullptr);
    }
    EXPECT_EQ(field("color_hex")->GetValue(), "#687E91");
    EXPECT_EQ(field("color_r")->GetValue(), "104");
    EXPECT_EQ(field("color_g")->GetValue(), "126");
    EXPECT_EQ(field("color_b")->GetValue(), "145");
    const auto change = [&](const char* id, const char* text) {
        auto* control = field(id);
        ASSERT_NE(control, nullptr);
        control->SetValue(text);
        control->DispatchEvent("change", {});
    };
    change("color_hex", "1234");
    EXPECT_TRUE(get("color_apply")->HasAttribute("disabled"));
    EXPECT_EQ(view.color_picker->draft.value, 0x917e68);
    change("color_hex", "#ffffff");
    change("color_r", "256");
    EXPECT_FALSE(view.color_picker->draft.valid);
    change("color_r", "0");
    EXPECT_EQ(field("color_hex")->GetValue(), "#00FFFF");
    change("color_hex", "#ffffff");

    // Choosing a hue while white must still affect the next saturation drag.
    auto* hue = get("color_hue");
    auto* square = get("color_sv");
    ASSERT_TRUE(square->IsVisible());
    EXPECT_EQ(get("color_shade")->GetClientHeight(), square->GetClientHeight());
    EXPECT_EQ(hue->GetChild(0)->GetClientHeight() * 6, hue->GetClientHeight());
    EXPECT_GT(hue->GetChild(0)->GetClientWidth(), 0);
    const auto press = [&](Rml::Element* surface, int x, int y) {
        context->ProcessMouseMove(int(surface->GetAbsoluteLeft()) + x, int(surface->GetAbsoluteTop()) + y, 0);
        context->ProcessMouseButtonDown(0, 0);
    };
    press(hue, 5, 10);
    ASSERT_EQ(view.color_picker->draft.drag, ColorPicker::Drag::hue);
    context->ProcessMouseMove(int(hue->GetAbsoluteLeft()) + 5, int(hue->GetAbsoluteTop()) - 1, 0);
    context->ProcessMouseButtonUp(0, 0);
    EXPECT_FLOAT_EQ(view.color_picker->draft.hsv.x, 0);
    press(square, 20, 20);
    context->ProcessMouseMove(int(square->GetAbsoluteLeft() + square->GetClientWidth()) + 1, int(square->GetAbsoluteTop()) - 1, 0);
    context->ProcessMouseButtonUp(0, 0);
    ASSERT_TRUE(view.color_picker);
    EXPECT_EQ(view.color_picker->draft.value, 0x0000ff);
    EXPECT_EQ(field("color_hex")->GetValue(), "#FF0000");
    EXPECT_EQ(area->weather.color_sun_fog, 0x917e68u);
    EXPECT_EQ(workspace.undo_count(), 0);
    get("color_original")->Click();
    EXPECT_EQ(field("color_hex")->GetValue(), "#687E91");
    change("color_hex", "#abcdef");
    get("color_cancel")->Click();
    EXPECT_FALSE(view.color_picker);
    EXPECT_EQ(area->weather.color_sun_fog, 0x917e68u);
    EXPECT_EQ(workspace.undo_count(), 0);

    swatch->Click();
    change("color_hex", "123456");
    change("color_b", "255");
    get("color_apply")->Click();
    EXPECT_FALSE(view.color_picker);
    EXPECT_EQ(area->weather.color_sun_fog, 0xff3412u);
    EXPECT_EQ(object_mutation_state().kind, ObjectMutationKind::area_lighting);
    ASSERT_EQ(workspace.undo_count(), 1);
    ASSERT_TRUE(workspace.undo(command).ok());
    EXPECT_EQ(area->weather.color_sun_fog, 0x917e68u);
    ASSERT_TRUE(workspace.redo(command).ok());
    EXPECT_EQ(area->weather.color_sun_fog, 0xff3412u);
    ASSERT_TRUE(workspace.undo(command).ok());

    swatch->Click();
    ASSERT_TRUE(view.color_picker);
    change("color_hex", "abcdef");
    auto* other = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(other, nullptr);
    activate(other->handle());
    sync_area_color_picker(document, view, workspace);
    EXPECT_FALSE(view.color_picker);
    EXPECT_FALSE(get("color_picker_layer")->IsClassSet("open"));
    EXPECT_EQ(workspace.undo_count(), 0);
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
    ASSERT_EQ(fields.size(), 3u);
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
    ASSERT_EQ(fields.size(), 3u);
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
