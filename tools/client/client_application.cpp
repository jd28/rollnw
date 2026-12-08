#include "client_application.hpp"
#include "client_application_browser.hpp"
#include "client_application_commands.hpp"
#include "client_application_editor.hpp"
#include "client_application_frame.hpp"
#include "client_application_input.hpp"
#include "client_application_preview.hpp"
#include "client_application_shell.hpp"
#include "client_application_workbench.hpp"
#include "client_application_workspace.hpp"
#include "client_preferences.hpp"
#include "client_rml_runtime.hpp"
#include "client_runtime.hpp"
#include "play_preview_inventory.hpp"
#include "rollnw_tool_version.hpp"
#include <RmlUi/Core.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/server/protocol.hpp>
#include <nw/util/game_install.hpp>
#include <nw/util/scope_exit.hpp>
#include <utility>

#ifndef ROLLNW_CLIENT_APP_ID
#define ROLLNW_CLIENT_APP_ID "org.rollnw.client"
#endif

namespace nw::toolset {
using namespace client_application_detail;

int run_client_application(const char* executable, const ClientApplicationOptions& options)
{
    LoguruOutputCapture log_capture;
    LOG_F(INFO, "{} {}", ROLLNW_TOOL_NAME, ROLLNW_TOOL_VERSION);

    const auto install = nw::probe_nwn_install(nw::GameVersion::vEE);
    if (install.install.empty()) {
        LOG_F(ERROR, "rollnw-client: failed to find NWN install; set NWN_ROOT and NWN_HOME");
        return 1;
    }
    nw::toolset::ClientSdlRuntime desktop;
    nw::toolset::ClientKernelRuntime kernel{install.install, install.user};
    if (!desktop.initialize_video(ROLLNW_TOOL_VERSION, ROLLNW_CLIENT_APP_ID)) {
        return 1;
    }
    if (!desktop.create_window()) {
        return 1;
    }
    auto* window = desktop.window();
    int width = 1280;
    int height = 720;
    int frame_width = 1280;
    int frame_height = 720;

    {
        const auto window_size = query_window_size(window);
        width = window_size.first;
        height = window_size.second;
        const auto pixel_size = query_window_pixels(window);
        frame_width = pixel_size.first;
        frame_height = pixel_size.second;
    }
    log_window_metrics(window, "startup");

    ClientRenderer renderer;
    if (!renderer.initialize(window)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Renderer init failed");
        return 1;
    }
    const auto renderer_cleanup = create_scope_exit([&] { renderer.shutdown(); });

    uint32_t width_u32 = static_cast<uint32_t>(frame_width);
    uint32_t height_u32 = static_cast<uint32_t>(frame_height);
    renderer.bootstrap_swapchain(width_u32, height_u32);
    frame_width = static_cast<int>(width_u32);
    frame_height = static_cast<int>(height_u32);
    if (!renderer.is_swapchain_valid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to create swapchain after bootstrap — cannot continue");
        return 1;
    }

    // -- RmlUI SDL system interface --
    SystemInterface_SDL system_interface;
    system_interface.SetWindow(window);

    auto* rml_renderer = renderer.render_interface();
    if (!rml_renderer) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "Selected renderer backend does not provide Rml render interface yet");
        return 1;
    }

    const std::filesystem::path ui_dir = resolve_client_ui_dir();
    if (ui_dir.empty()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to find rollnw client UI assets");
        return 1;
    }

    nw::toolset::ClientRmlRuntime rml_runtime{ui_dir, nw::kernel::resman()};
    if (!rml_runtime.initialize(system_interface, *rml_renderer, client_base_path(), {frame_width, frame_height})) {
        return 1;
    }
    auto* context = rml_runtime.contexts().toolset;
    renderer.on_resize(static_cast<uint32_t>(frame_width), static_cast<uint32_t>(frame_height), context);
    if (!rml_runtime.create_overlay_contexts({frame_width, frame_height})) {
        return 1;
    }
    auto* fps_context = rml_runtime.contexts().fps;
    auto* palette_context = rml_runtime.contexts().palette;
    const nw::Resource panel_rml{nw::Resref{"ui/panel"}, nw::ResourceType::rml};
    const nw::Resource command_modals_rml{nw::Resref{"ui/command_modals"}, nw::ResourceType::rml};

    {
        const float dp_ratio = client_ui_scale(window);
        for (auto* ui_context : {context, fps_context, palette_context}) {
            ui_context->SetDensityIndependentPixelRatio(dp_ratio);
        }
    }

    ClientApplicationState state;
    // Failed startup unwinds listener guards first, then feature bindings while
    // their storage is still live. Normal shutdown resets the context borrows.
    const auto feature_cleanup = create_scope_exit([&] {
        if (!rml_runtime.contexts().toolset) { return; }
#ifdef ROLLNW_WITH_SERVER
        nw::toolset::disconnect_live(state.live_play.connection, &state.live_play.session);
#endif
        state.live_local_server.stop();
        nw::toolset::reset_live_play_runtime(state.live_play);
        (void)nw::toolset::close_loading_dialog_delivery(state.loading);
        nw::toolset::close_runtime_gamepad(state.runtime_input);
        renderer.wait_idle();
        state.smalls.clear_active_object();
        state.workbench.active_object_tab_id.clear();
        rml_runtime.release_render_resources();
        state.backend.shutdown_item_editor_data_model();
        if (state.rml_smalls_data_model) { state.rml_smalls_data_model->shutdown(); }
        rml_runtime.shutdown();
        renderer.set_rml_generated_textures(nullptr, nullptr);
        renderer.shutdown();
        state.workspace.clear();
    });
    {
        int gamepad_count = 0;
        if (SDL_JoystickID* gamepads = SDL_GetGamepads(&gamepad_count)) {
            if (gamepad_count > 0) {
                nw::toolset::open_runtime_gamepad(state.runtime_input, gamepads[0]);
            }
            SDL_free(gamepads);
        }
    }
    ObjectWorkbenchChangeListener object_workbench_change_listener{state};
    context->AddEventListener(
        "change", &object_workbench_change_listener, false);
    context->AddEventListener(
        "blur", &object_workbench_change_listener, true);
    context->AddEventListener(
        "click", &object_workbench_change_listener, false);
    for (const auto* event : nw::toolset::inventory_workbench_drag_events) {
        context->AddEventListener(event, &object_workbench_change_listener);
    }
    const auto workbench_listener_cleanup = create_scope_exit([&] {
        if (!rml_runtime.contexts().toolset) { return; }
        context->RemoveEventListener("change", &object_workbench_change_listener, false);
        context->RemoveEventListener("blur", &object_workbench_change_listener, true);
        context->RemoveEventListener("click", &object_workbench_change_listener, false);
        for (const auto* event : nw::toolset::inventory_workbench_drag_events) {
            context->RemoveEventListener(event, &object_workbench_change_listener);
        }
    });
    renderer.set_rml_generated_textures(
        &state.workbench.inventory_view.item_icon_cache.textures,
        &state.area_tile_editor.palette.textures,
        &state.workbench.item_preview.icons.textures);
    state.play_preview.inventory_icons = &state.workbench.inventory_view.item_icon_cache;
    state.backend.bind(&state.smalls, &state.shell, &state.workspace);
    state.backend.bind_server_spells([&](const CommandInvocation& invocation, CommandContext& command_context) {
        return submit_browser_spell_commands(state.browser_workbench.spells, state.workbench.creature_view,
            object_workbench_target(state.workbench, state.workspace), state.workspace, state.backend, invocation, command_context);
    });
    state.backend.bind_server_inventory([&](const CommandInvocation& invocation, CommandContext& command_context) {
        return submit_inventory_workbench_commands(state.workbench.inventory_view,
            object_workbench_target(state.workbench, state.workspace), state.workspace, state.backend, invocation, command_context);
    });
    state.backend.bind_server_lists([&](const CommandInvocation& invocation, CommandContext& command_context) {
        return submit_browser_list_commands(state.browser_workbench.lists, state.browser_bindings.lists,
            ui_v1_host(), state.workbench, state.workspace, state.backend, invocation, command_context);
    });
    state.backend.bind_server_appearances([&](const CommandInvocation& invocation, CommandContext& command_context) {
        return submit_browser_appearance_commands(state.browser_workbench.appearances, state.workbench,
            state.workspace, state.backend, invocation, command_context, server::detail::network_time_ms());
    });
    state.backend.bind_server_feats([&](const CommandInvocation& invocation, CommandContext& command_context) {
        return submit_creature_feat_commands(state.workbench.creature_view, object_workbench_target(state.workbench, state.workspace),
            state.workspace, state.backend, state.shell, invocation, command_context);
    });
    state.backend.bind_server_transforms([&](const CommandInvocation& invocation, CommandContext& command_context) {
        return submit_browser_transform_command(renderer, state, invocation, command_context);
    });
    state.backend.bind_server_member_edits([&](const CommandInvocation& invocation, CommandContext& command_context) {
        return submit_browser_member_command(renderer, state, command_context, invocation.command_id == "area.object.duplicate");
    });
    state.backend.bind_server_variables([&](const CommandInvocation& invocation, CommandContext& command_context) {
        return submit_workbench_variable_commands(state.workbench, state.workspace, state.backend, invocation, command_context);
    });
    state.backend_ready = state.backend.initialize();
    if (!state.backend_ready) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to initialize rollnw client backend");
        return 1;
    }

    if (!state.smalls.initialize()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to initialize the Smalls UI bridge");
        return 1;
    }

    state.rml_smalls_binding = std::make_unique<nw::toolset::RmlSmallsLanguageBinding>();
    if (!state.rml_smalls_binding->initialize(nw::kernel::runtime())) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to initialize the RmlUi Smalls language binding");
        return 1;
    }

    state.rml_smalls_data_model = std::make_unique<nw::toolset::RmlSmallsDataModel>();
    const std::array presentation_bindings{
        nw::toolset::RmlSmallsGlobalBinding{
            .variable = "toolset",
            .module = "toolset.ui",
            .global = "rml_model",
        },
    };
    if (!state.rml_smalls_data_model->initialize(*context,
            nw::kernel::runtime(), "toolset_presentation", presentation_bindings)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "Failed to initialize the RmlUi Smalls presentation model");
        return 1;
    }
    if (!state.backend.initialize_item_editor_data_model(*context)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
            "Failed to initialize the Item editor presentation model");
        return 1;
    }

    auto* doc = rml_runtime.load_document(*context, panel_rml);
    if (!doc) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "LoadDocument failed: ui/panel.rml");
        return 1;
    }
    doc->Show();
    state.backend.bind_server_class_commands([&](const CommandInvocation& invocation, CommandContext& command_context) {
        return submit_workbench_class_commands(doc, state.workbench, state.workspace, state.backend, state.shell, invocation, command_context);
    });
    HomeProjectActionListener home_project_action_listener{window, doc, state};
    context->AddEventListener("click", &home_project_action_listener);
    const auto home_listener_cleanup = create_scope_exit([&] {
        if (rml_runtime.contexts().toolset) {
            context->RemoveEventListener("click", &home_project_action_listener);
        }
    });
    BlueprintActionListener blueprint_action_listener{window, doc, state};
    palette_context->AddEventListener("click", &blueprint_action_listener);
    const auto blueprint_listener_cleanup = create_scope_exit([&] {
        if (rml_runtime.contexts().palette) {
            palette_context->RemoveEventListener("click", &blueprint_action_listener);
        }
    });
    state.play_preview.inventory_document = rml_runtime.load_document(*palette_context,
        nw::Resource{nw::Resref{"ui/preview_inventory"}, nw::ResourceType::rml});
    if (!state.play_preview.inventory_document) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "LoadDocument failed: ui/preview_inventory.rml");
        return 1;
    }
    nw::toolset::PlayPreviewInventoryListener inventory_listener{state.play_preview};
    for (const auto* event : nw::toolset::play_inventory_events) {
        palette_context->AddEventListener(event, &inventory_listener);
    }
    const auto inventory_listener_cleanup = create_scope_exit([&] {
        if (rml_runtime.contexts().palette) {
            for (const auto* event : nw::toolset::play_inventory_events) {
                palette_context->RemoveEventListener(event, &inventory_listener);
            }
        }
        state.play_preview.inventory_document = nullptr;
    });
    state.live_play_hud.document = rml_runtime.load_document(*palette_context,
        nw::Resource{nw::Resref{"ui/live_play_hud"}, nw::ResourceType::rml});
    if (!state.live_play_hud.document) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "LoadDocument failed: ui/live_play_hud.rml");
        return 1;
    }
    nw::toolset::LivePlayHudListener live_hud_listener{
        state.live_play.session, state.live_play.hud, state.live_play_hud};
    palette_context->AddEventListener("click", &live_hud_listener);
    const auto live_hud_listener_cleanup = create_scope_exit([&] {
        if (rml_runtime.contexts().palette) {
            palette_context->RemoveEventListener("click", &live_hud_listener);
        }
        state.live_play_hud.document = nullptr;
        state.live_play_hud.visible = false;
    });
    const std::filesystem::path executable_arg{executable};
    state.client_executable = executable_arg.has_parent_path()
        ? std::filesystem::absolute(executable_arg)
        : client_base_path() / executable_arg;
    auto* palette_doc = nw::toolset::load_command_palette_document(*palette_context);
    if (!palette_doc) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "LoadDocument failed: command_palette.rml");
        return 1;
    }
    palette_doc->Show();
    // The command context renders after the native viewport. Modal UI belongs
    // here; z-index in the main document cannot cover a later native draw.
    state.command_view.command_overlay_document = rml_runtime.load_document(*palette_context, command_modals_rml);
    if (!state.command_view.command_overlay_document) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "LoadDocument failed: ui/command_modals.rml");
        return 1;
    }
    auto* fps_doc = nw::toolset::load_viewer_fps_document(*fps_context);
    if (!fps_doc) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "LoadDocument failed: viewer_fps_overlay.rml");
        return 1;
    }
    fps_doc->Show();

    ClientApplicationSurfaces surfaces{window, &system_interface, context, fps_context, palette_context, doc, fps_doc, palette_doc, width, height, frame_width, frame_height};
    state.shell_view.preferences_path = nw::toolset::client_preferences_path();
    nw::toolset::load_ui_preferences(state.shell_view.preferences_path,
        state.shell.docks, state.browser.recent_projects,
        &state.workbench.toolset_language);
    state.workspace.ensure_default_tabs("Home", true);
    apply_bottom_dock_height(doc, state, window, state.shell.docks.pane(nw::toolset::DockRegion::bottom).size_px);
    apply_left_dock_width(doc, state, window, state.shell.docks.pane(nw::toolset::DockRegion::left).size_px);
    state.loading.open_module_dialog_event = SDL_RegisterEvents(1);
    flush_log_capture(log_capture, state);
    append_output(state, "info", "rollnw client shell started");
    if (state.loading.open_module_dialog_event == 0) {
        append_output(state, "warn", "Native file dialog events unavailable");
    }
    append_output(state, "info",
        "Ctrl+Shift+P: command palette, Ctrl+S: save tab, Ctrl+W: close tab, Ctrl+Z/Y: undo/redo, `: terminal tab, Ctrl+J: output tab");

    refresh_recent_list(doc, state);
    refresh_workspace_view(doc, state);
    nw::toolset::refresh_command_palette(palette_doc, state.command_view, state.backend);
    refresh_bottom_dock_view(doc, state);
    refresh_output_view(doc, state);
    state.shell.output_dirty = false;
    refresh_terminal_view(doc, state);
    state.shell.terminal_dirty = false;
    toggle_command_palette(context, palette_context, doc, palette_doc, state, false);

    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "rollnw client running");

    state.backend.set_resource_release([&] {
        release_client_browser_area(renderer, state);
        state.browser_bindings = {};
        state.browser_bindings_generation = 0;
        cancel_project_blueprint_drag(doc, state);
        cancel_area_object_placement(renderer, state);
        cancel_area_object_drag(renderer, state);
        stop_play_preview(renderer, system_interface, doc, state);
        renderer.release_viewer_resources();
        Rml::ReleaseTextures();
        state.dialog_view = {};
        state.smalls.clear_active_object();
        state.smalls.clear_active_area();
        state.workbench.active_object_tab_id.clear();
        close_object_details_combobox(doc, state);
        clear_active_object_details(state);
        state.workbench.appearance_view.appearance_body_preview_object = nw::ObjectHandle{};
    });
    if (options.play_target && options.play_target[0] != '\0') {
        state.mode = ClientMode::live_play;
        doc->Hide();
        palette_doc->Hide();
        if (options.play_dm) {
            state.shell.set_bottom_dock_visible(false);
            state.shell.showing_areas = true;
            state.shell.showing_project_tree = false;
            state.shell.set_left_dock_visible(true);
            doc->SetClass("live_dm_dock_mode", true);
        }
        state.live_play.target = options.play_target;
        state.live_play.run_mode = options.play_mode;
        state.live_play.requested_role = options.play_dm
            ? server::SimSessionRole::dm
            : server::SimSessionRole::player;
        state.live_play.target_kind = nw::toolset::classify_live_play_target(options.play_target);
        std::string live_error;
        if (state.live_play.target_kind == nw::toolset::LivePlayTargetKind::endpoint) {
#ifdef ROLLNW_WITH_SERVER
            if (!nw::toolset::connect_live_endpoint(state.live_play.connection, state.live_play.session,
                    options.play_target, server::AccessToken{}, live_error, state.live_play.requested_role)) {
                LOG_F(ERROR, "Live play endpoint connection failed: {}", live_error);
                nw::toolset::fail_live_session(state.live_play.session, live_error);
            }
#else
            nw::toolset::fail_live_session(state.live_play.session,
                "Client was built without live server networking support");
#endif
        } else if (state.live_play.target_kind == nw::toolset::LivePlayTargetKind::module_path) {
            const auto module_path = std::filesystem::absolute(options.play_target).lexically_normal();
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
                .mode = options.play_mode,
            };
            if (state.live_local_server.start(server_exe, module_path, sessions_root,
                    live_error, server_options)) {
                state.live_play.local_server_connecting = true;
                state.live_play.session.phase = nw::toolset::LiveSessionPhase::connecting;
            } else {
                LOG_F(ERROR, "Live play local server start failed: {}", live_error);
                nw::toolset::fail_live_session(state.live_play.session, live_error);
            }
        } else {
            nw::toolset::fail_live_session(state.live_play.session,
                "Invalid --play target: expected host:port or module path");
        }
        (void)nw::toolset::sync_live_play_hud_state(
            state.live_play.session, state.live_play.hud, state.live_play.selected_target);
        nw::toolset::sync_live_play_hud_document(state.live_play_hud, state.live_play.hud, true);
    } else {
        if (options.server_connection) {
            const auto connected = loopback_server_port(options.server_connection)
                ? state.backend.open_recent_workspace({options.server_connection, options.server_connection, {}, RecentProjectKind::server},
                      state.client_executable, state.shell_view.preferences_path.parent_path() / "sessions")
                : state.backend.connect_workspace(options.server_connection);
            append_output(state, connected.status == CommandStatus::rejected ? "warn" : "info", connected.message);
        }
        if (options.server_module) {
            const auto path = std::filesystem::absolute(options.server_module).lexically_normal();
            const auto result = state.backend.open_recent_workspace({project_display_name(path), path.string()},
                state.client_executable, state.shell_view.preferences_path.parent_path() / "sessions");
            append_output(state, result.status == CommandStatus::rejected ? "warn" : "info", result.message);
        }
    }
    const int exit_code = run_client_frames(surfaces, renderer, state, object_workbench_change_listener, log_capture);

#ifdef ROLLNW_WITH_SERVER
    nw::toolset::disconnect_live(state.live_play.connection, &state.live_play.session);
#endif
    state.live_local_server.stop();
    nw::toolset::reset_live_play_runtime(state.live_play);
    state.backend.disconnect_workspace();

    (void)nw::toolset::close_loading_dialog_delivery(state.loading);
    cancel_project_blueprint_drag(doc, state);
    cancel_area_object_placement(renderer, state);
    stop_play_preview(renderer, system_interface, doc, state);
    nw::toolset::close_runtime_gamepad(state.runtime_input);
    if (state.workbench.appearance_view.appearance_body_preview_object.type != nw::ObjectType::invalid
        && nw::kernel::objects().valid(state.workbench.appearance_view.appearance_body_preview_object)) {
        (void)update_appearance_preview_rows(state.workbench.appearance_view.appearance_body_preview_object, true);
    }
    state.workbench.appearance_view.appearance_body_preview_object = nw::ObjectHandle{};
    renderer.wait_idle();
    state.smalls.clear_active_object();
    state.workbench.active_object_tab_id.clear();
    rml_runtime.release_render_resources();
    context->RemoveEventListener(
        "change", &object_workbench_change_listener, false);
    context->RemoveEventListener(
        "blur", &object_workbench_change_listener, true);
    context->RemoveEventListener("click", &home_project_action_listener);
    palette_context->RemoveEventListener("click", &blueprint_action_listener);
    state.backend.shutdown_item_editor_data_model();
    state.rml_smalls_data_model->shutdown();
    rml_runtime.shutdown();
    renderer.shutdown();
    state.workspace.clear();
    state.backend.set_resource_release({});

    return exit_code;
}

} // namespace nw::toolset
