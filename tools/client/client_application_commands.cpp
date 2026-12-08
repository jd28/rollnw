#include "client_application_commands.hpp"
#include "browser_view.hpp"
#include "client_application_input.hpp"
#include "client_application_shell.hpp"
#include "client_application_workspace.hpp"
#include "play_preview_inventory.hpp"
#include "runtime_input.hpp"
#include <RmlUi/Core.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <utility>

namespace nw::toolset::client_application_detail {

bool project_load_overlay_active(const ClientApplicationState& state)
{
    return state.loading.project_load.active() || state.backend.workspace_loading();
}

void sync_command_overlay_visibility(ClientApplicationState& state)
{
    nw::toolset::sync_command_overlay_visibility(state.command_view,
        project_load_overlay_active(state), state.backend.blueprint_operation_active() || state.backend.blueprint_publication_pending());
}

void close_command_form_combobox(ClientApplicationState& state)
{
    nw::toolset::close_command_form_combobox(state.command_view);
}

void sync_command_form(ClientApplicationState& state, bool force)
{
    nw::toolset::sync_command_form(state.command_view, state.backend,
        project_load_overlay_active(state), force);
}

void sync_blueprint_operation(ClientApplicationState& state)
{
    nw::toolset::sync_blueprint_operation(state.command_view, state.backend,
        project_load_overlay_active(state));
}

void sync_project_load_overlay(ClientApplicationState& state)
{
    sync_command_overlay_visibility(state);
    if (!state.loading.project_load.active() && project_load_overlay_active(state)) {
        const auto& target = state.backend.workspace_target();
        nw::toolset::sync_loading_overlay(state.command_view.command_overlay_document,
            {.path = target.path, .stage = target.activity, .title = "Opening " + target.name, .cancelable = true});
    } else {
        nw::toolset::sync_loading_overlay(state.command_view.command_overlay_document, state.loading.project_load);
    }
}

bool queue_project_open(ClientApplicationState& state, std::string path,
    nw::toolset::CommandSource source, bool close_import_panel_on_success)
{
    if (!nw::toolset::queue_loading_project(state.loading, std::move(path), source, close_import_panel_on_success)) { return false; }
    sync_project_load_overlay(state);
    return true;
}

nw::toolset::CommandResult resolve_command_result(ClientApplicationState& state,
    nw::toolset::CommandResult result,
    bool terminal_output)
{
    if (nw::toolset::take_command_form_prompt(state.command_view, result)) { sync_command_form(state); }
    state.quit_requested |= result.ok() && result.quit_requested;
    if (result.ok() && result.inventory_open_requested) {
        (void)open_play_preview_inventory(state.play_preview, state.runtime_input);
    }

    nw::toolset::release_area_map_textures(
        result.refreshed_area_maps);
    const size_t updated_area_maps = state.backend.update_loaded_area_maps(
        result.refreshed_area_maps);
    if (updated_area_maps > 0) {
        refresh_home_area_catalog(state, true);
    }

    if (terminal_output) {
        append_terminal_result(state, result);
    } else {
        append_command_result(state, result);
    }
    return result;
}

nw::toolset::CommandResult dispatch_command_flow(ClientApplicationState& state,
    std::string_view command_id,
    std::vector<std::string_view> args,
    nw::toolset::CommandSource source)
{
    return resolve_command_result(state, dispatch_command(state, command_id, std::move(args), source));
}

void show_open_module_dialog(SDL_Window* window, ClientApplicationState& state, bool import)
{
    const auto status = nw::toolset::show_loading_module_dialog(window, state.loading, import);
    if (status == nw::toolset::LoadingDialogStatus::unavailable) { append_output(state, "error", "Open module dialog unavailable"); }
    if (status == nw::toolset::LoadingDialogStatus::already_active) { append_output(state, "info", "Open module dialog already active"); }
}

void show_open_project_dialog(SDL_Window* window, ClientApplicationState& state, bool import)
{
    const auto status = nw::toolset::show_loading_project_dialog(window, state.loading, import);
    if (status == nw::toolset::LoadingDialogStatus::unavailable) { append_output(state, "error", "Open project dialog unavailable"); }
    if (status == nw::toolset::LoadingDialogStatus::already_active) { append_output(state, "info", "Open dialog already active"); }
}

void execute_palette_command(SDL_Window* window,
    Rml::Context* context,
    Rml::Context* palette_context,
    Rml::ElementDocument* doc,
    Rml::ElementDocument* palette_doc,
    ClientApplicationState& state,
    std::string_view command_id)
{
    if (command_id.empty() || !ensure_backend_ready(state)) {
        return;
    }

    if (command_id == "object.inventory.open") {
        toggle_command_palette(context, palette_context, doc, palette_doc, state, false);
        (void)dispatch_command_flow(state, command_id, {}, nw::toolset::CommandSource::palette);
        return;
    }

    if (command_id == "toolset.open") {
        show_open_module_dialog(window, state);
        toggle_command_palette(context, palette_context, doc, palette_doc, state, false);
        sync_shell_visibility(context, palette_context, doc, palette_doc, state);
        return;
    }

    if (command_id == "toolset.open_project") {
        show_open_project_dialog(window, state);
        toggle_command_palette(context, palette_context, doc, palette_doc, state, false);
        sync_shell_visibility(context, palette_context, doc, palette_doc, state);
        return;
    }

    const bool was_showing_areas = state.shell.showing_areas;
    const bool was_showing_project = state.shell.showing_project_tree;
    const auto previous_tab_id = state.workspace.active_tab_id();
    const auto result = dispatch_command_flow(state, command_id, {}, nw::toolset::CommandSource::palette);
    const bool editor_visibility_changed = state.shell.object_editor_visibility_dirty;
    sync_shell_visibility(context, palette_context, doc, palette_doc, state);
    if (!editor_visibility_changed || state.workspace.active_tab_id() != previous_tab_id) { refresh_workspace_view(doc, state); }
    if (result.ok()
        && (state.shell.showing_areas
            || state.shell.showing_project_tree
            || state.shell.showing_areas != was_showing_areas
            || state.shell.showing_project_tree != was_showing_project)) {
        refresh_recent_list(doc, state);
    }
    toggle_command_palette(context, palette_context, doc, palette_doc, state, false);
}

void handle_open_module_dialog_result(Rml::ElementDocument* doc, ClientApplicationState& state, SDL_Event& event)
{
    const auto result = nw::toolset::take_loading_dialog_result(state.loading, event);
    if (!result) { return; }
    const auto& command = result->command;
    const auto& path = result->selection.path;
    if (command == "blueprint.directory") {
        if (nw::toolset::apply_command_form_directory_result(state.command_view, path,
                result->selection.error, result->selection.canceled)) { sync_command_form(state); }
        return;
    }
    const auto action = nw::toolset::apply_loading_dialog_selection(state.loading, *result, state.command_view, state.shell);
    if (action == nw::toolset::LoadingDialogAction::import_changed) {
        refresh_workspace_view(doc, state);
        return;
    }
    if (action == nw::toolset::LoadingDialogAction::none) { return; }
    if (!ensure_backend_ready(state)) {
        append_output(state, "error", "Backend initialization failed");
        return;
    }

    if (action == nw::toolset::LoadingDialogAction::open_project) {
        if (!queue_project_open(state, path,
                nw::toolset::CommandSource::palette)) {
            append_output(state, "warn", "A project is already opening");
        }
        return;
    }

    const bool was_showing_areas = state.shell.showing_areas;
    const bool was_showing_project = state.shell.showing_project_tree;
    const auto command_result = dispatch_command(state,
        command,
        {std::string_view{path}},
        nw::toolset::CommandSource::palette);
    append_command_result(state, command_result);
    refresh_bottom_dock_view(doc, state);
    if (command_result.ok()
        && (state.shell.showing_areas
            || state.shell.showing_project_tree
            || state.shell.showing_areas != was_showing_areas
            || state.shell.showing_project_tree != was_showing_project)) {
        state.browser.selected_recent_index = -1;
        set_input_value(doc, "recent_search", "");
        refresh_recent_list(doc, state);
    }
    if (command_result.ok()) {
        refresh_workspace_view(doc, state);
    }
}

void run_command_form_action(Rml::ElementDocument* doc, ClientApplicationState& state, size_t index)
{
    auto result = nw::toolset::execute_command_form_action(state.command_view, state.backend,
        command_context(state, nw::toolset::CommandSource::widget),
        state.loading.project_load.active(), state.loading.module_dialog_open, index);
    if (!result) { return; }
    (void)resolve_command_result(state, std::move(*result));
    if (state.quit_requested) { return; }
    refresh_recent_list(doc, state);
    refresh_workspace_view(doc, state);
    sync_command_form(state);
}

void poll_project_import(Rml::ElementDocument* doc, ClientApplicationState& state)
{
    const auto result = nw::toolset::poll_loading_import(state.loading, state.command_view, state.shell);
    if (!result) { return; }
    if (result->ok) {
        remember_recent_project(state, result->project_dir);
        if (nw::toolset::finish_loading_import(state.loading, *result,
                {.dirty_tabs = state.workspace.has_dirty_tabs(),
                    .module_generation = state.backend.module_generation(),
                    .preview_active = state.play_preview.session.active() || state.play_preview.placement_pending()},
                state.command_view)) {
            sync_project_load_overlay(state);
        }
    }
    refresh_recent_list(doc, state);
    refresh_workspace_view(doc, state);
}

void poll_project_open(SDL_Window* window,
    Rml::Context* context,
    Rml::Context* palette_context,
    Rml::ElementDocument* doc,
    Rml::ElementDocument* palette_doc,
    ClientRenderer& renderer,
    ClientApplicationState& state)
{
    if (!state.loading.project_load.active() || !state.loading.project_load.presented) {
        return;
    }

    const auto request = state.loading.project_load;
    auto pending_result = nw::toolset::poll_loading_project(state.loading, window, context,
        palette_context, state.command_view.command_overlay_document, renderer, state.backend);
    if (!pending_result) { return; }
    const auto result = resolve_command_result(state, std::move(*pending_result));
    state.loading.project_load = {};
    if (result.ok() || result.status == CommandStatus::pending) {
        if (result.ok()) { remember_recent_project(state, state.backend.current_project_dir()); }
        if (request.close_import_panel_on_success) {
            state.loading.import_panel_open = false;
        }
        state.browser.selected_recent_index = -1;
        set_input_value(doc, "recent_search", "");
    } else {
        nw::toolset::show_command_message(state.command_view, "Unable to open project", result.message);
    }

    sync_project_load_overlay(state);
    sync_shell_visibility(
        context, palette_context, doc, palette_doc, state);
    refresh_recent_list(doc, state);
    refresh_workspace_view(doc, state);
}

BlueprintActionListener::BlueprintActionListener(SDL_Window* window, Rml::ElementDocument* document, ClientApplicationState& state)
    : window_{window}
    , document_{document}
    , state_{state}
{
}

void BlueprintActionListener::ProcessEvent(Rml::Event& event)
{
    const bool cancel_loading = find_ancestor_with_id(event.GetTargetElement(), "workspace_load_cancel");
    if (cancel_loading) {
        if (state_.backend.workspace_loading() && project_load_overlay_active(state_)) {
            (void)dispatch_command_flow(state_, "workspace.disconnect", {}, nw::toolset::CommandSource::widget);
            refresh_recent_list(document_, state_);
            refresh_workspace_view(document_, state_);
            sync_project_load_overlay(state_);
        }
        return;
    }
    const auto action = nw::toolset::handle_command_overlay_target(
        state_.command_view, state_.backend, state_.loading.project_load.active(), event.GetTargetElement());
    switch (action.kind) {
    case nw::toolset::CommandOverlayActionKind::dispatch:
        (void)dispatch_command_flow(state_, action.command_id, {}, nw::toolset::CommandSource::widget);
        refresh_recent_list(document_, state_);
        refresh_workspace_view(document_, state_);
        sync_command_form(state_);
        sync_blueprint_operation(state_);
        break;
    case nw::toolset::CommandOverlayActionKind::submit:
        run_command_form_action(document_, state_, action.form_action_index);
        break;
    case nw::toolset::CommandOverlayActionKind::browse_directory: {
        if (!state_.command_view.command_form || state_.command_view.command_form->fields.size() < 2 || state_.loading.module_dialog_open || state_.loading.open_module_dialog_event == 0) { return; }
        close_command_form_combobox(state_);
        sync_command_form(state_);
        const auto chosen = std::filesystem::path{state_.command_view.command_form->fields[1].value};
        state_.command_view.command_form_browse_generation = state_.command_view.command_form_generation;
        nw::toolset::show_loading_blueprint_directory_dialog(window_, state_.loading,
            chosen.is_absolute() ? chosen : state_.backend.current_project_dir() / chosen);
        break;
    }
    case nw::toolset::CommandOverlayActionKind::handled:
        break;
    case nw::toolset::CommandOverlayActionKind::none:
        return;
    }
    event.StopPropagation();
}

HomeProjectActionListener::HomeProjectActionListener(SDL_Window* window, Rml::ElementDocument* document, ClientApplicationState& state)
    : window_{window}
    , document_{document}
    , state_{state}
{
}

void HomeProjectActionListener::ProcessEvent(Rml::Event& event)
{
    const auto action = nw::toolset::handle_loading_home_target(state_.loading, event.GetTargetElement(),
        state_.command_view, state_.shell, state_.client_executable, state_.backend.module_generation());
    switch (action) {
    case nw::toolset::LoadingHomeAction::browse_module:
        show_open_module_dialog(window_, state_, true);
        break;
    case nw::toolset::LoadingHomeAction::browse_destination:
        show_open_project_dialog(window_, state_, true);
        break;
    case nw::toolset::LoadingHomeAction::open_project:
        show_open_project_dialog(window_, state_);
        break;
    case nw::toolset::LoadingHomeAction::changed:
        break;
    case nw::toolset::LoadingHomeAction::none:
        return;
    }
    event.StopPropagation();
    refresh_workspace_view(document_, state_);
}

void toggle_command_palette(Rml::Context* context,
    Rml::Context* palette_context,
    Rml::ElementDocument* doc,
    Rml::ElementDocument* palette_doc,
    ClientApplicationState& state,
    bool visible)
{
    state.shell.set_command_palette_visible(visible);
    nw::toolset::set_command_palette_visibility(state.command_view, context,
        palette_context, doc, palette_doc, state.viewer_viewport_focused, visible);
    if (visible) {
        if (!ensure_backend_ready(state)) {
            append_output(state, "warn", "Command palette unavailable: backend init failed");
        }
        nw::toolset::refresh_command_palette(palette_doc, state.command_view, state.backend);
        if (auto* input = find_el(palette_doc, "command_input")) {
            input->Focus();
        }
    }
}

void toggle_live_dm_command_palette(Rml::Context* context,
    Rml::Context* palette_context,
    Rml::ElementDocument* doc,
    Rml::ElementDocument* palette_doc,
    ClientApplicationState& state,
    bool visible)
{
    if (!palette_doc) {
        state.shell.set_command_palette_visible(false);
        return;
    }
    const bool allow_open = visible
        && state.mode == ClientMode::live_play
        && state.live_play.session.role == nw::server::SimSessionRole::dm
        && state.live_play.session.phase == nw::toolset::LiveSessionPhase::ready;
    if (allow_open) {
        state.live_play.dm_jump_targeting = false;
        state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
        nw::toolset::reset_runtime_pending_input(state.runtime_input);
        set_input_value(palette_doc, "command_input", "");
        state.command_view.last_command_query.clear();
        palette_doc->Show();
        palette_doc->PullToFront();
        state.shell.set_command_palette_visible(true);
        nw::toolset::set_command_palette_visibility(state.command_view, context,
            palette_context, doc, palette_doc, state.viewer_viewport_focused, true);
        nw::toolset::refresh_live_dm_command_palette(palette_doc, state.command_view);
        if (auto* input = find_el(palette_doc, "command_input")) {
            input->Focus();
        }
    } else {
        state.shell.set_command_palette_visible(false);
        nw::toolset::set_command_palette_visibility(state.command_view, context,
            palette_context, doc, palette_doc, state.viewer_viewport_focused, false);
        if (palette_doc->IsVisible()) {
            palette_doc->Hide();
        }
    }
}

bool execute_live_dm_palette_command(Rml::Context* context,
    Rml::Context* palette_context,
    Rml::ElementDocument* doc,
    Rml::ElementDocument* palette_doc,
    ClientApplicationState& state,
    std::string_view command_id)
{
    toggle_live_dm_command_palette(context, palette_context, doc, palette_doc, state, false);
    if ((command_id == "dm.jump" || command_id == "dm_jump")
        && state.mode == ClientMode::live_play
        && state.live_play.session.role == nw::server::SimSessionRole::dm
        && state.live_play.session.phase == nw::toolset::LiveSessionPhase::ready
        && state.live_play.scene_installed) {
        state.live_play.dm_jump_targeting = true;
        return true;
    }
    return false;
}

nw::toolset::CommandContext command_context(ClientApplicationState& state, nw::toolset::CommandSource source)
{
    nw::toolset::CommandContext context;
    context.source = source;
    context.workspace = &state.workspace;
    context.active_tab_id = state.workspace.active_tab_id();
    context.area_object = state.smalls.active_area();
    context.play_preview_active = state.play_preview.session.active();
    return context;
}

void append_command_result(ClientApplicationState& state, const nw::toolset::CommandResult& result)
{
    nw::toolset::append_command_results(state.shell, {&result, 1});
}

void append_terminal_result(ClientApplicationState& state, const nw::toolset::CommandResult& result)
{
    nw::toolset::append_terminal_results(state.shell, {&result, 1});
}

nw::toolset::CommandResult dispatch_command(ClientApplicationState& state,
    std::string_view command_id,
    std::vector<std::string_view> args,
    nw::toolset::CommandSource source)
{
    return state.backend.execute_command(command_id, args, command_context(state, source));
}

bool ensure_backend_ready(ClientApplicationState& state)
{
    if (state.backend_ready) {
        return true;
    }

    state.backend_ready = state.backend.initialize();
    if (!state.backend_ready) {
        append_output(state, "error", "Failed to initialize backend");
        return false;
    }

    append_output(state, "info", "Backend initialized");
    return true;
}

} // namespace nw::toolset::client_application_detail
