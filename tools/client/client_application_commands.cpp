#include "client_application_commands.hpp"
#include "browser_view.hpp"
#include "client_application_input.hpp"
#include "client_application_shell.hpp"
#include "client_application_workspace.hpp"
#include "client_preferences.hpp"
#include "play_preview_inventory.hpp"
#include "rollnw_tool_version.hpp"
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
        (void)open_play_preview_inventory(state.play_preview);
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

void show_open_module_dialog(SDL_Window* window, ClientApplicationState& state, bool import,
    std::string_view command_override)
{
    const auto status = nw::toolset::show_loading_module_dialog(window, state.loading, import, command_override);
    if (status == nw::toolset::LoadingDialogStatus::unavailable) { append_output(state, "error", "Open module dialog unavailable"); }
    if (status == nw::toolset::LoadingDialogStatus::already_active) { append_output(state, "info", "Open module dialog already active"); }
}

void show_open_project_dialog(SDL_Window* window, ClientApplicationState& state, bool import,
    std::string_view command_override)
{
    const auto status = nw::toolset::show_loading_project_dialog(window, state.loading, import, command_override);
    if (status == nw::toolset::LoadingDialogStatus::unavailable) { append_output(state, "error", "Open project dialog unavailable"); }
    if (status == nw::toolset::LoadingDialogStatus::already_active) { append_output(state, "info", "Open dialog already active"); }
}

void enter_launcher_mode(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, nw::toolset::LauncherPane pane,
    std::string status, bool status_is_error)
{
    if (state.mode == ClientMode::editor_workspace) {
        if (state.loading.project_import.active()) {
            nw::toolset::show_command_message(state.command_view, "Import in progress",
                "Please wait for the module import to finish before returning to the launcher.");
            return;
        }
        if (state.backend.blueprint_operation_active() || state.backend.blueprint_publication_pending()) {
            nw::toolset::show_command_message(state.command_view, "Blueprint update in progress",
                "Finish or cancel the blueprint operation before returning to the launcher.");
            return;
        }
        state.backend.disconnect_workspace();
        renderer.release_viewer_resources();
    } else if (state.mode == ClientMode::live_play) {
        if (state.play_preview.live_inventory) {
            nw::toolset::toggle_live_inventory(state.play_preview, state.live_play.session);
        }
        reset_play_quickbar(state.play_preview);
#ifdef ROLLNW_WITH_SERVER
        nw::toolset::disconnect_live(state.live_play.connection, &state.live_play.session);
#endif
        state.live_local_server.stop();
        nw::toolset::reset_live_play_runtime(state.live_play);
        state.live_dm_sidebar_area_slots.clear();
        state.live_dm_sidebar_revision = UINT64_MAX;
        state.live_dm_sidebar_query.clear();
        state.live_play_hud.return_to_launcher_requested = false;
        nw::toolset::sync_live_play_hud_document(state.live_play_hud, state.live_play.hud, false);
        renderer.release_viewer_resources();
    }

    if (surfaces.doc) {
        surfaces.doc->SetClass("live_dm_dock_mode", false);
        surfaces.doc->Hide();
    }
    if (surfaces.palette_doc && surfaces.palette_doc->IsVisible()) {
        surfaces.palette_doc->Hide();
    }
    state.shell.set_command_palette_visible(false);
    state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
    nw::toolset::reset_runtime_pending_input(state.runtime_input);
    clear_rml_focus(surfaces.context);
    clear_rml_focus(surfaces.palette_context);
    if (surfaces.system_interface) {
        surfaces.system_interface->SetMouseCursor("arrow");
    }

    state.mode = ClientMode::launcher;
    nw::toolset::refresh_recent_projects(state.browser.recent_projects);
    const auto user_path = nw::kernel::config().user_path();
    nw::toolset::set_launcher_installed_modules(state.launcher,
        user_path.empty() ? std::vector<nw::toolset::LauncherModuleEntry>{}
                          : nw::toolset::discover_installed_modules(user_path / "modules"));
    nw::toolset::select_launcher_pane(state.launcher, pane);
    nw::toolset::seed_launcher_default_targets(state.launcher, state.browser.recent_projects);
    if (!status.empty()) {
        nw::toolset::set_launcher_status(state.launcher, std::move(status), status_is_error);
    }
    nw::toolset::sync_launcher_document(state.launcher_view, state.launcher,
        state.browser.recent_projects, ROLLNW_TOOL_NAME " " ROLLNW_TOOL_VERSION, true);
}

void enter_editor_mode(ClientApplicationSurfaces& surfaces, ClientApplicationState& state)
{
    nw::toolset::sync_launcher_document(state.launcher_view, state.launcher,
        state.browser.recent_projects, ROLLNW_TOOL_NAME " " ROLLNW_TOOL_VERSION, false);
    state.mode = ClientMode::editor_workspace;
    state.return_to_launcher_requested = false;
    if (surfaces.doc) {
        surfaces.doc->SetClass("live_dm_dock_mode", false);
        surfaces.doc->Show();
    }
    refresh_recent_list(surfaces.doc, state);
    refresh_workspace_view(surfaces.doc, state);
    refresh_bottom_dock_view(surfaces.doc, state);
}

bool start_live_play_session(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, std::string_view target,
    nw::server::RunMode run_mode, nw::server::SimSessionRole role,
    bool remember_recent)
{
#ifdef ROLLNW_WITH_SERVER
    nw::toolset::disconnect_live(state.live_play.connection, &state.live_play.session);
#endif
    state.live_local_server.stop();
    nw::toolset::reset_live_play_runtime(state.live_play);
    state.live_dm_sidebar_area_slots.clear();
    state.live_dm_sidebar_revision = UINT64_MAX;
    state.live_dm_sidebar_query.clear();
    state.live_play_hud.return_to_launcher_requested = false;
    renderer.release_viewer_resources();

    nw::toolset::sync_launcher_document(state.launcher_view, state.launcher,
        state.browser.recent_projects, ROLLNW_TOOL_NAME " " ROLLNW_TOOL_VERSION, false);

    state.mode = ClientMode::live_play;
    if (surfaces.doc) {
        surfaces.doc->Hide();
        surfaces.doc->SetClass("live_dm_dock_mode", true);
    }
    if (surfaces.palette_doc) {
        surfaces.palette_doc->Hide();
    }
    state.shell.set_command_palette_visible(false);
    state.shell.set_bottom_dock_visible(false);
    state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
    nw::toolset::reset_runtime_pending_input(state.runtime_input);
    clear_rml_focus(surfaces.context);
    clear_rml_focus(surfaces.palette_context);
    if (surfaces.system_interface) {
        surfaces.system_interface->SetMouseCursor("arrow");
    }

    if (role == nw::server::SimSessionRole::dm) {
        state.shell.showing_areas = true;
        state.shell.showing_project_tree = false;
        state.shell.set_left_dock_visible(true);
    } else {
        state.shell.set_left_dock_visible(false);
    }

    state.live_play.target = std::string{target};
    state.live_play.run_mode = run_mode;
    state.live_play.requested_role = role;
    state.live_play.target_kind = nw::toolset::classify_live_play_target(target);

    std::string live_error;
    bool ok = false;
    if (state.live_play.target_kind == nw::toolset::LivePlayTargetKind::endpoint) {
#ifdef ROLLNW_WITH_SERVER
        if (nw::toolset::connect_live_endpoint(state.live_play.connection, state.live_play.session,
                target, server::AccessToken{}, live_error, state.live_play.requested_role)) {
            ok = true;
            if (remember_recent) {
                nw::toolset::remember_recent_project(state.shell_view.preferences_path, state.shell.docks,
                    state.browser.recent_projects, std::filesystem::path{target},
                    nw::toolset::RecentProjectKind::server, target);
            }
        } else {
            LOG_F(ERROR, "Live play endpoint connection failed: {}", live_error);
            nw::toolset::fail_live_session(state.live_play.session, live_error);
        }
#else
        nw::toolset::fail_live_session(state.live_play.session,
            "Client was built without live server networking support");
#endif
    } else if (state.live_play.target_kind == nw::toolset::LivePlayTargetKind::module_path) {
        const auto module_path = std::filesystem::absolute(std::filesystem::path{target}).lexically_normal();
        state.live_play.connection.dependency_project_root = std::filesystem::is_directory(module_path)
            ? module_path
            : module_path.parent_path();
        if (nw::kernel::resman().load_module(module_path)) {
            nw::kernel::resman().initialize(nw::kernel::ServiceInitTime::module_post_load);
        } else {
            LOG_F(WARNING, "Live play: could not mount local module resources from '{}'",
                module_path.string());
        }
        const auto server_exe = nw::toolset::local_server_executable(state.client_executable);
        const auto sessions_root = state.shell_view.preferences_path.parent_path() / "live_sessions";
        const nw::toolset::LocalServerOptions server_options{
            .mode = run_mode,
        };
        if (state.live_local_server.start(server_exe, module_path, sessions_root,
                live_error, server_options)) {
            state.live_play.local_server_connecting = true;
            state.live_play.session.phase = nw::toolset::LiveSessionPhase::connecting;
            ok = true;
            if (remember_recent) {
                const std::string display_name = std::filesystem::is_directory(module_path)
                    ? nw::toolset::project_display_name(module_path)
                    : module_path.stem().string();
                nw::toolset::remember_recent_project(state.shell_view.preferences_path, state.shell.docks,
                    state.browser.recent_projects, module_path,
                    nw::toolset::RecentProjectKind::project, display_name);
            }
        } else {
            LOG_F(ERROR, "Live play local server start failed: {}", live_error);
            nw::toolset::fail_live_session(state.live_play.session, live_error);
        }
    } else {
        nw::toolset::fail_live_session(state.live_play.session,
            "Invalid play target: expected host:port or module path");
    }

    (void)nw::toolset::sync_live_play_hud_state(
        state.live_play.session, state.live_play.hud, state.live_play.selected_target);
    nw::toolset::sync_live_play_hud_document(state.live_play_hud, state.live_play.hud, true);
    return ok;
}

void handle_launcher_action(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, const nw::toolset::LauncherAction& action)
{
    auto try_launch_live = [&](std::string_view raw_target, nw::server::SimSessionRole role) {
        const auto resolved = nw::toolset::resolve_launcher_target(raw_target);
        if (!resolved.valid()) {
            nw::toolset::set_launcher_status(state.launcher, resolved.error, true);
            return;
        }
        nw::toolset::clear_launcher_status(state.launcher);
        (void)start_live_play_session(surfaces, renderer, state,
            resolved.normalized_target, nw::server::RunMode::live_game, role, true);
    };

    switch (action.kind) {
    case nw::toolset::LauncherActionKind::none:
        return;
    case nw::toolset::LauncherActionKind::select_pane:
        nw::toolset::select_launcher_pane(state.launcher, action.pane);
        break;
    case nw::toolset::LauncherActionKind::select_source:
        nw::toolset::select_launcher_source(state.launcher, action.source);
        break;
    case nw::toolset::LauncherActionKind::toggle_module_dropdown:
        nw::toolset::set_launcher_module_dropdown_open(state.launcher, !state.launcher.module_dropdown_open);
        break;
    case nw::toolset::LauncherActionKind::close_module_dropdown:
        nw::toolset::set_launcher_module_dropdown_open(state.launcher, false);
        break;
    case nw::toolset::LauncherActionKind::select_installed_module:
        nw::toolset::set_launcher_target(state.launcher, action.target);
        break;
    case nw::toolset::LauncherActionKind::launch_play:
        nw::toolset::set_launcher_module_dropdown_open(state.launcher, false);
        try_launch_live(action.target, nw::server::SimSessionRole::player);
        break;
    case nw::toolset::LauncherActionKind::launch_build: {
        nw::toolset::set_launcher_module_dropdown_open(state.launcher, false);
        const auto resolved = nw::toolset::resolve_launcher_target(action.target);
        if (!resolved.valid() || resolved.kind == nw::toolset::LauncherTargetKind::endpoint) {
            nw::toolset::set_launcher_status(state.launcher,
                resolved.valid() ? "Select a module (.mod) or project folder to build." : resolved.error,
                true);
            return;
        }
        nw::toolset::clear_launcher_status(state.launcher);
        enter_editor_mode(surfaces, state);
        if (!ensure_backend_ready(state)) {
            append_output(state, "error", "Backend initialization failed");
            return;
        }
        if (resolved.kind == nw::toolset::LauncherTargetKind::project_dir) {
            if (!queue_project_open(state, resolved.normalized_target, nw::toolset::CommandSource::widget)) {
                append_output(state, "warn", "A project is already opening");
            }
        } else {
            const nw::toolset::RecentProjectEntry entry{
                .name = resolved.display_name,
                .path = resolved.normalized_target,
                .kind = nw::toolset::RecentProjectKind::project,
            };
            const auto result = state.backend.open_recent_workspace(entry, state.client_executable,
                state.shell_view.preferences_path.parent_path() / "sessions");
            append_output(state, result.status == CommandStatus::rejected ? "warn" : "info", result.message);
            refresh_recent_list(surfaces.doc, state);
            refresh_workspace_view(surfaces.doc, state);
        }
        break;
    }
    case nw::toolset::LauncherActionKind::launch_direct:
        nw::toolset::set_launcher_module_dropdown_open(state.launcher, false);
        try_launch_live(action.target, nw::server::SimSessionRole::dm);
        break;
    case nw::toolset::LauncherActionKind::connect_server: {
        nw::toolset::set_launcher_module_dropdown_open(state.launcher, false);
        nw::toolset::set_launcher_server_target(state.launcher, action.target);
        const auto resolved = nw::toolset::resolve_launcher_target(action.target);
        if (!resolved.valid() || resolved.kind != nw::toolset::LauncherTargetKind::endpoint) {
            nw::toolset::set_launcher_status(state.launcher,
                resolved.valid() ? "Enter a server address (host:port) to connect." : resolved.error, true);
            return;
        }
        const auto role = (state.launcher.active_pane == nw::toolset::LauncherPane::direct)
            ? nw::server::SimSessionRole::dm
            : nw::server::SimSessionRole::player;
        nw::toolset::clear_launcher_status(state.launcher);
        (void)start_live_play_session(surfaces, renderer, state,
            resolved.normalized_target, nw::server::RunMode::live_game, role, true);
        break;
    }
    case nw::toolset::LauncherActionKind::browse_module:
        nw::toolset::set_launcher_module_dropdown_open(state.launcher, false);
        show_open_module_dialog(surfaces.window, state, false, "launcher.module");
        break;
    case nw::toolset::LauncherActionKind::browse_project:
        nw::toolset::set_launcher_module_dropdown_open(state.launcher, false);
        show_open_project_dialog(surfaces.window, state, false, "launcher.project");
        break;
    case nw::toolset::LauncherActionKind::open_build_project:
        show_open_project_dialog(surfaces.window, state, false, "launcher.build_open_project");
        break;
    case nw::toolset::LauncherActionKind::open_build_import:
        nw::toolset::open_launcher_import_modal(state.launcher);
        break;
    case nw::toolset::LauncherActionKind::import_browse_source:
        show_open_module_dialog(surfaces.window, state, true, "launcher.import_source");
        break;
    case nw::toolset::LauncherActionKind::import_browse_destination:
        show_open_project_dialog(surfaces.window, state, true, "launcher.import_destination");
        break;
    case nw::toolset::LauncherActionKind::import_close:
        nw::toolset::close_launcher_import_modal(state.launcher);
        break;
    case nw::toolset::LauncherActionKind::import_start: {
        if (state.loading.project_import.active() || state.loading.module_dialog_open) {
            break;
        }
        std::string error;
        if (state.loading.project_import.start(state.client_executable,
                state.launcher.import_modal.source_path,
                state.launcher.import_modal.destination_parent,
                error)) {
            const std::string stem = std::filesystem::path{state.launcher.import_modal.source_path}.stem().string();
            nw::toolset::set_launcher_import_status(state.launcher, "Importing " + stem + "...", false, true);
        } else {
            nw::toolset::set_launcher_import_status(state.launcher, error, true, false);
        }
        break;
    }
    case nw::toolset::LauncherActionKind::remove_recent: {
        if (action.index < state.browser.recent_projects.size()) {
            const std::array<size_t, 1> indices{action.index};
            (void)nw::toolset::forget_recent_project_preferences(
                state.shell_view.preferences_path, state.shell.docks,
                state.browser.recent_projects, indices);
            ++state.launcher.revision;
        }
        break;
    }
    case nw::toolset::LauncherActionKind::open_recent: {
        if (action.index >= state.browser.recent_projects.size()) {
            return;
        }
        nw::toolset::set_launcher_module_dropdown_open(state.launcher, false);
        nw::toolset::refresh_recent_projects(state.browser.recent_projects);
        const auto entry = state.browser.recent_projects[action.index];
        if (!entry.error.empty()) {
            nw::toolset::set_launcher_status(state.launcher, entry.error, true);
            return;
        }
        if (state.launcher.active_pane == nw::toolset::LauncherPane::play) {
            if (entry.kind == nw::toolset::RecentProjectKind::server) {
                nw::toolset::set_launcher_server_target(state.launcher, entry.path);
            } else {
                nw::toolset::set_launcher_target(state.launcher, entry.path);
            }
            try_launch_live(entry.path, nw::server::SimSessionRole::player);
        } else if (state.launcher.active_pane == nw::toolset::LauncherPane::direct) {
            if (entry.kind == nw::toolset::RecentProjectKind::server) {
                nw::toolset::set_launcher_server_target(state.launcher, entry.path);
            } else {
                nw::toolset::set_launcher_target(state.launcher, entry.path);
            }
            try_launch_live(entry.path, nw::server::SimSessionRole::dm);
        } else {
            enter_editor_mode(surfaces, state);
            if (!ensure_backend_ready(state)) {
                append_output(state, "error", "Backend initialization failed");
                return;
            }
            if (entry.kind == nw::toolset::RecentProjectKind::server) {
                const auto result = nw::toolset::loopback_server_port(entry.path)
                    ? state.backend.open_recent_workspace(entry, state.client_executable,
                          state.shell_view.preferences_path.parent_path() / "sessions")
                    : state.backend.connect_workspace(entry.path);
                append_output(state, result.status == CommandStatus::rejected ? "warn" : "info", result.message);
            } else {
                const auto result = state.backend.open_recent_workspace(entry, state.client_executable,
                    state.shell_view.preferences_path.parent_path() / "sessions");
                append_output(state, result.status == CommandStatus::rejected ? "warn" : "info", result.message);
            }
            refresh_recent_list(surfaces.doc, state);
            refresh_workspace_view(surfaces.doc, state);
        }
        break;
    }
    }
}

void execute_palette_command(ClientApplicationSurfaces& surfaces,
    ClientRenderer& renderer,
    ClientApplicationState& state,
    std::string_view command_id)
{
    auto* window = surfaces.window;
    auto* context = surfaces.context;
    auto* palette_context = surfaces.palette_context;
    auto* doc = surfaces.doc;
    auto* palette_doc = surfaces.palette_doc;
    if (command_id.empty() || !ensure_backend_ready(state)) {
        return;
    }

    if (command_id == "client.launcher") {
        toggle_command_palette(context, palette_context, doc, palette_doc, state, false);
        enter_launcher_mode(surfaces, renderer, state, nw::toolset::LauncherPane::build);
        return;
    }

    if (command_id == "object.inventory.open" || command_id == quickbar_auto_hide_command().id) {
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
    if (result.weather_preview_changed) {
        toggle_command_palette(context, palette_context, doc, palette_doc, state, false);
        return;
    }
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

void handle_open_module_dialog_result(ClientApplicationSurfaces& surfaces, ClientApplicationState& state, SDL_Event& event)
{
    auto* doc = surfaces.doc;
    const auto result = nw::toolset::take_loading_dialog_result(state.loading, event);
    if (!result) { return; }
    const auto& command = result->command;
    const auto& path = result->selection.path;
    if (command == "launcher.module" || command == "launcher.project") {
        if (!result->selection.error.empty()) {
            nw::toolset::set_launcher_status(state.launcher, "Dialog failed: " + result->selection.error, true);
        } else if (!result->selection.canceled && !path.empty()) {
            nw::toolset::set_launcher_target(state.launcher, path);
            const auto resolved = nw::toolset::resolve_launcher_target(path);
            if (!resolved.valid()) {
                nw::toolset::set_launcher_status(state.launcher, resolved.error, true);
            } else {
                nw::toolset::set_launcher_target(state.launcher, resolved.normalized_target);
                nw::toolset::clear_launcher_status(state.launcher);
            }
        }
        return;
    }
    if (command == "launcher.build_open_project") {
        if (!result->selection.error.empty()) {
            nw::toolset::set_launcher_status(state.launcher, "Dialog failed: " + result->selection.error, true);
        } else if (!result->selection.canceled && !path.empty()) {
            enter_editor_mode(surfaces, state);
            if (!ensure_backend_ready(state)) {
                append_output(state, "error", "Backend initialization failed");
                return;
            }
            if (!queue_project_open(state, path, nw::toolset::CommandSource::widget)) {
                append_output(state, "warn", "A project is already opening");
            }
        }
        return;
    }
    if (command == "launcher.import_source") {
        if (!result->selection.error.empty()) {
            nw::toolset::set_launcher_import_status(
                state.launcher, "Dialog failed: " + result->selection.error, true, false);
        } else if (!result->selection.canceled && !path.empty()) {
            nw::toolset::set_launcher_import_source(state.launcher, path);
        }
        return;
    }
    if (command == "launcher.import_destination") {
        if (!result->selection.error.empty()) {
            nw::toolset::set_launcher_import_status(
                state.launcher, "Dialog failed: " + result->selection.error, true, false);
        } else if (!result->selection.canceled && !path.empty()) {
            nw::toolset::set_launcher_import_destination(state.launcher, path);
        }
        return;
    }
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
    if (!result) {
        const auto& job = state.loading.project_import;
        if (job.active() && !job.navigation_status().empty() && state.loading.import_status != job.navigation_status()) {
            state.loading.import_status = job.navigation_status();
            // Import can run behind an active editor. Leave its controls and focus intact.
            if (auto* status = doc ? doc->QuerySelector(".home_import_status") : nullptr) {
                status->SetInnerRML(Rml::StringUtilities::EncodeRml(state.loading.import_status));
            }
        }
        return;
    }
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
            if (state_.backend.current_project_dir().empty()
                && !state_.backend.server_workspace()
                && state_.backend.module_object().type != nw::ObjectType::module) {
                state_.return_to_launcher_requested = true;
            }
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

void toggle_live_command_palette(Rml::Context* context,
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
        nw::toolset::refresh_live_command_palette(palette_doc, state.command_view, state.live_play.session.role);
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

bool execute_live_palette_command(Rml::Context* context,
    Rml::Context* palette_context,
    Rml::ElementDocument* doc,
    Rml::ElementDocument* palette_doc,
    ClientApplicationState& state,
    std::string_view command_id)
{
    toggle_live_command_palette(context, palette_context, doc, palette_doc, state, false);
    if (command_id == quickbar_auto_hide_command().id) {
        (void)dispatch_command_flow(state, command_id, {}, CommandSource::palette);
        return false;
    }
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
