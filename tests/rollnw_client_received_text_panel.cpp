#include "rollnw_client_browser_workspace_fixtures.hpp"

#include <nw/objects/ObjectAreaModuleEdits.hpp>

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

TEST_F(ClientReceivedTextPanel, IntegerStepsKeepTheSameRowAcrossRepublishAndPanelReplacement)
{
    for (const bool standalone : {false, true}) {
        SCOPED_TRACE(standalone);
        if (standalone) {
            workspace.open_or_replace_tab("preview:remote.utc", "Remote creature", WorkspaceTabKind::preview, "remote.utc");
            command.active_tab_id = workspace.active_tab_id();
        }
        const auto publish_rows = [&](int value) {
            ASSERT_NO_FATAL_FAILURE(publish());
            auto row = view.object_details.rows[1];
            row.editor = ObjectDetailsEditorKind::integer;
            row.authored_field = 0;
            row.authored_schema = 3;
            row.authored_member = 7;
            row.edit_value = value;
            row.edit_min = -50;
            row.edit_max = 50;
            view.object_details.rows.assign(80, row);
            invalidate_details_render(view);
        };
        ASSERT_NO_FATAL_FAILURE(publish_rows(0));
        ASSERT_NO_FATAL_FAILURE(render());
        auto* list = document->GetElementById("property_tree_rows");
        ASSERT_NE(list, nullptr);
        EXPECT_EQ(list->GetScrollTop(), 0);
        list->SetScrollTop(600);
        context->Update();
        ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
        context->Update();
        const auto top = list->GetScrollTop();
        ASSERT_GT(top, 0);
        const auto start = view.rendered_details_range.start;
        ASSERT_GT(start, 0);
        auto* button = list->QuerySelector(".object_details_integer_step[data-delta='-1']");
        ASSERT_NE(button, nullptr);
        auto click = capture_object_workbench_command_click(button, view, workspace, backend.module_generation());
        ASSERT_TRUE(click);
        ASSERT_TRUE(execute_object_workbench_command_click(*click, view, workspace, backend, shell, command));
        auto* authoring = backend.server_authoring();
        ASSERT_TRUE(authoring && authoring->integer_edit);
        EXPECT_EQ(authoring->integer_edit->rows.at(0).desired, -1);
        authoring->integer_edit.reset();
        ASSERT_TRUE(retire_object_workbench_details(view, error)) << error;
        const auto stale = capture_object_workbench_command_click(button, view, workspace, backend.module_generation());
        EXPECT_TRUE(!stale || stale->kind == ObjectWorkbenchCommandKind::none);
        ASSERT_NO_FATAL_FAILURE(publish_rows(-1));
        ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
        context->Update();
        EXPECT_EQ(list->GetScrollTop(), top);
        ASSERT_NO_FATAL_FAILURE(render());
        list = document->GetElementById("property_tree_rows");
        ASSERT_NE(list, nullptr);
        EXPECT_EQ(list->GetScrollTop(), top);
        EXPECT_EQ(view.rendered_details_range.start, start);
        EXPECT_NE(list->QuerySelector(".object_details_integer[data-current='-1']"), nullptr);
    }
}

TEST_F(ClientReceivedTextPanel, WeatherChancePreviewsIntensityThenCommitsOnceOrCancels)
{
    inspection.selection.object.type = nw::ObjectType::area;
    ASSERT_NO_FATAL_FAILURE(publish());
    auto& row = view.object_details.rows[1];
    row.editor = ObjectDetailsEditorKind::integer;
    row.authored_field = 0;
    row.authored_schema = 3;
    row.authored_member = 7;
    row.field_index = uint32_t(nw::ObjectAreaField::chance_snow);
    row.edit_value = 98;
    row.edit_min = 0;
    row.edit_max = 100;
    shell.viewer_area_weather = nw::WeatherState{.rain = 0.5f};
    view.object_workbench_surface = ObjectWorkbenchSurface::weather;
    invalidate_details_render(view);
    std::string markup;
    append_workspace_document_markup(markup, *workspace.active_tab(), workspace, backend, view,
        AreaWorkspaceSurface::properties, AreaTileEditorState{}, DialogViewState{}, view.object_details.object);
    document->GetElementById("workspace_content")->SetInnerRML(markup);
    apply_shell_layout(document, shell, {});
    context->Update();
    ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
    context->Update();

    Listener listener{*this};
    context->AddEventListener("focus", &listener, true);
    context->AddEventListener("change", &listener, false);
    context->AddEventListener("blur", &listener, true);
    const auto cleanup = create_scope_exit([&] {
        context->RemoveEventListener("focus", &listener, true);
        context->RemoveEventListener("change", &listener, false);
        context->RemoveEventListener("blur", &listener, true);
    });
    auto* authoring = backend.server_authoring();
    ASSERT_TRUE(authoring);
    const auto field = [&] {
        return rmlui_dynamic_cast<Rml::ElementFormControl*>(document->QuerySelector(".object_details_integer"));
    };
    const auto type = [&](const char* value) {
        ASSERT_TRUE(field());
        ASSERT_TRUE(field()->Focus());
        field()->SetValue(value);
        field()->DispatchEvent("change", {});
    };
    const auto press = [&](SDL_Keycode code) {
        SDL_KeyboardEvent key{};
        key.key = code;
        EXPECT_EQ(handle_object_workbench_field_key(key, context, document, view, workspace, backend, shell, command),
            ObjectWorkbenchFieldKeyEffect::handled);
    };
    auto* note = document->GetElementById("precipitation_preview");
    ASSERT_TRUE(note);
    ASSERT_TRUE(field());
    ASSERT_TRUE(field()->Focus());
    EXPECT_FALSE(view.precipitation_preview);
    EXPECT_FALSE(note->GetParentNode()->IsClassSet("previewing"));
    ASSERT_NO_FATAL_FAILURE(type("98"));
    EXPECT_FALSE(view.precipitation_preview);
    ASSERT_NO_FATAL_FAILURE(type("45"));
    ASSERT_TRUE(view.precipitation_preview);
    ASSERT_NO_FATAL_FAILURE(type("98"));
    EXPECT_FALSE(view.precipitation_preview);
    EXPECT_FALSE(note->GetParentNode()->IsClassSet("previewing"));
    EXPECT_FALSE(authoring->integer_edit);
    ASSERT_NO_FATAL_FAILURE(type("45"));
    ASSERT_TRUE(view.precipitation_preview);
    EXPECT_FLOAT_EQ(view.precipitation_preview->snow, 0.45f);
    EXPECT_FLOAT_EQ(view.precipitation_preview->rain, 0);
    EXPECT_FALSE(authoring->integer_edit);
    EXPECT_TRUE(note->GetParentNode()->IsClassSet("previewing"));
    EXPECT_NE(note->GetInnerRML().find("45%"), std::string::npos);
    press(SDLK_UP);
    EXPECT_FLOAT_EQ(view.precipitation_preview->snow, 0.46f);
    field()->Blur();
    EXPECT_FALSE(view.precipitation_preview);
    EXPECT_FALSE(note->GetParentNode()->IsClassSet("previewing"));
    ASSERT_TRUE(authoring->integer_edit);
    ASSERT_EQ(authoring->integer_edit->rows.size(), 1u);
    EXPECT_EQ(authoring->integer_edit->rows.front().expected, 98);
    EXPECT_EQ(authoring->integer_edit->rows.front().desired, 46);
    authoring->integer_edit.reset();

    ASSERT_NO_FATAL_FAILURE(type("0"));
    EXPECT_EQ(view.precipitation_preview, nw::WeatherState{});
    press(SDLK_ESCAPE);
    EXPECT_FALSE(authoring->integer_edit);
    EXPECT_FALSE(view.precipitation_preview);
    EXPECT_EQ(field()->GetValue(), "98");

    row.field_index = uint32_t(nw::ObjectAreaField::chance_rain);
    ASSERT_TRUE(field()->Focus());
    EXPECT_FALSE(view.precipitation_preview);
    EXPECT_FALSE(note->GetParentNode()->IsClassSet("previewing"));
    ASSERT_NO_FATAL_FAILURE(type("100"));
    ASSERT_TRUE(view.precipitation_preview);
    EXPECT_FLOAT_EQ(view.precipitation_preview->rain, 1);
    press(SDLK_RETURN);
    EXPECT_FALSE(view.precipitation_preview);
    EXPECT_NE(context->GetFocusElement(), field());
    ASSERT_TRUE(authoring->integer_edit);
    EXPECT_EQ(authoring->integer_edit->rows.front().desired, 100);
    authoring->integer_edit.reset();

    ASSERT_NO_FATAL_FAILURE(type("101"));
    field()->Blur();
    EXPECT_EQ(field()->GetValue(), "98");
    EXPECT_FALSE(authoring->integer_edit);
    ASSERT_NO_FATAL_FAILURE(type("37"));
    ASSERT_TRUE(retire_object_workbench_details(view, error));
    EXPECT_FALSE(view.precipitation_preview);
    field()->Blur();
    EXPECT_FALSE(authoring->integer_edit);
    EXPECT_EQ(shell.viewer_area_weather, nw::WeatherState{.rain = 0.5f});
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
