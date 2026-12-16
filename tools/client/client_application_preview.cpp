#include "client_application_preview.hpp"
#include "client_application_editor.hpp"
#include "client_application_input.hpp"
#include "client_application_shell.hpp"
#include "client_application_workspace.hpp"
#include <RmlUi/Core.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/viewer/session.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <utility>

namespace nw::toolset::client_application_detail {
namespace {
bool edits_pending(const BrowserAuthoring& state)
{
    return state.pending || state.capture || state.captured
        || state.tile_edit || state.member_edit || state.placement_edit
        || state.spatial_edit || state.integer_edit || state.string_edit
        || state.variable_edit || state.array_edit || state.record_edit;
}

void preview_warning(Rml::ElementDocument* doc, ClientApplicationState& state, std::string_view message)
{
    append_output(state, "warn", message);
    state.shell.set_output_panel_visible(true);
    refresh_bottom_dock_view(doc, state);
}

void enter_preview_placement(ClientRenderer& renderer, SystemInterface_SDL& system_interface,
    Rml::ElementDocument* doc, ClientApplicationState& state, Resource actor)
{
    arm_play_preview(state.play_preview, state.runtime_input, actor,
        renderer.area_viewer_object(), state.backend.module_generation(), state.workspace.active_tab_id());
    state.viewer_viewport_pointer_owner = ClientPointerOwner::none;
    restore_play_preview_picker_shell(doc, state);
    focus_workspace_viewport(doc, state);
    apply_shell_layout(doc, state);
    system_interface.SetMouseCursor("cross");
    append_output(state, "info", "Click a walkable area surface to start play preview");
}
} // namespace

void restore_play_preview_picker_shell(Rml::ElementDocument* doc, ClientApplicationState& state)
{
    if (!nw::toolset::restore_play_preview_picker_shell(doc, state.play_preview, state.shell)) { return; }
    refresh_recent_list(doc, state);
    focus_workspace_viewport(doc, state);
}

void stop_play_preview(ClientRenderer& renderer, SystemInterface_SDL& system_interface,
    Rml::ElementDocument* doc, ClientApplicationState& state)
{
    nw::toolset::stop_play_preview(renderer, state.play_preview, state.runtime_input, state.shell);
    state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
    apply_shell_layout(doc, state);
    system_interface.SetMouseCursor("arrow");
}

void request_play_preview_actor(Rml::ElementDocument* doc, ClientApplicationState& state, std::string_view reason)
{
    nw::toolset::request_play_preview_actor(doc, state.play_preview, state.shell, reason);
    refresh_recent_list(doc, state);
    state.viewer_viewport_focused = false;
    if (auto* search = find_el(doc, "recent_search")) { search->Focus(); }
}

bool start_play_preview_from_ray(ClientRenderer& renderer, SystemInterface_SDL& system_interface,
    Rml::ElementDocument* doc, ClientApplicationState& state, const ClientViewportRay& ray)
{
    const auto result = nw::toolset::start_play_preview_from_ray(renderer, state.play_preview,
        state.runtime_input, state.shell, ray);
    using nw::toolset::PlayPreviewStartStatus;
    if (result.status == PlayPreviewStartStatus::unavailable) { return false; }
    if (result.status == PlayPreviewStartStatus::spawn_failed) {
        system_interface.SetMouseCursor("cross");
        append_output(state, "error", result.message);
        return false;
    }
    apply_shell_layout(doc, state);
    system_interface.SetMouseCursor("arrow");
    const bool started = result.status == PlayPreviewStartStatus::started;
    if (!started) { state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none; }
    append_output(state, started ? "info" : "error", result.message);
    return started;
}

bool prepare_play_preview(ClientRenderer& renderer,
    SystemInterface_SDL& system_interface,
    Rml::ElementDocument* doc,
    ClientApplicationState& state,
    const std::filesystem::path& selected_actor)
{
    if (state.play_preview.browser || state.play_preview.session.active()
        || state.play_preview.placement_pending()) {
        return true;
    }
    const auto warn = [&](std::string_view message) {
        preview_warning(doc, state, message);
    };
    // Startup needs the active document, not a laid-out viewport rectangle.
    // The DOM may have just been rebuilt; geometry is only needed on placement.
    const auto* tab = state.workspace.active_tab();
    const auto project_dir = state.backend.current_project_dir();
    if (!tab || tab->kind != nw::toolset::WorkspaceTabKind::area
        || tab->detail.empty() || project_dir.empty()) {
        warn("F9 play preview requires an open project area");
        return false;
    }
    if (state.backend.server_workspace()) {
        const auto& browser = state.backend.server_session();
        auto* viewer = renderer.browser_viewer_session();
        if (browser.phase != BrowserPhase::ready || browser.revision_update
            || state.browser_area_loading.phase != BrowserAreaLoadingPhase::installed
            || state.browser_area_path != tab->detail || !state.browser_area.area_request
            || !viewer || viewer->scene_generation() != state.browser_area.scene_generation
            || !renderer.area_viewer_matches_resource(tab->detail)) {
            warn("Wait for the area to finish loading before starting play preview.");
            return false;
        }
        auto* authoring = state.backend.server_authoring();
        if (authoring && edits_pending(*authoring)) {
            warn("Wait for the server to save your edit, then press F9 again.");
            return false;
        }
        BrowserPlayPreview load{.area_path = tab->detail, .revision = browser.content_revision, .area_open = state.backend.server_area_open()};
        if (selected_actor.empty() && authoring && authoring->phase == BrowserAuthoringPhase::failed) {
            request_play_preview_actor(doc, state, "Choose a Creature blueprint for this preview");
            return true;
        }
        if (selected_actor.empty()) {
            const auto lookup = state.backend.request_server_preview_test_actor();
            if (lookup.status != CommandStatus::pending) {
                warn(lookup.message);
                return false;
            }
        } else {
            load.actor_path = selected_actor.generic_string();
            restore_play_preview_picker_shell(doc, state);
        }
        state.play_preview.browser = std::move(load);
        return true;
    }
    if (!synchronize_area_viewport_structure(renderer, state, true)) {
        warn("F9 play preview is blocked until the area viewport rebuilds");
        return false;
    }

    const auto resolved = nw::toolset::resolve_play_preview_actor(project_dir, selected_actor);
    if (!resolved.actor.valid()) {
        request_play_preview_actor(doc, state, resolved.diagnostic);
        return false;
    }
    if (!renderer.area_viewer_matches_resource(tab->detail)) {
        warn("Area viewport is still loading; press F9 again when it is visible");
        return false;
    }
    const nw::ObjectHandle area = renderer.area_viewer_object();
    if (area.type != nw::ObjectType::area) {
        warn("Area viewport is not ready for play preview");
        return false;
    }

    enter_preview_placement(renderer, system_interface, doc, state, resolved.actor);
    return true;
}

void advance_browser_play_preview(ClientRenderer& renderer, SystemInterface_SDL& system_interface,
    Rml::ElementDocument* doc, ClientApplicationState& state)
{
    auto& preview = state.play_preview;
    auto& browser = state.backend.server_session();
    if (preview.browser) {
        const auto* tab = state.workspace.active_tab();
        if (browser.phase != BrowserPhase::ready || browser.revision_update
            || browser.content_revision != preview.browser->revision
            || state.backend.server_area_open() != preview.browser->area_open
            || !tab || tab->kind != WorkspaceTabKind::area || tab->detail != preview.browser->area_path) {
            stop_play_preview(renderer, system_interface, doc, state);
            append_output(state, "info", "Workspace changed. Play preview ended.");
        }
    }
    if (browser.revision_update) {
        std::string error;
        if (!sync_browser_preview_documents(browser, state.browser_area, error)) {
            fail_browser_session(browser, error);
        }
        return;
    }
    if (!preview.browser || preview.placement_pending() || preview.session.active()) { return; }

    auto& load = *preview.browser;
    if (!load.actor_path) {
        const auto* authoring = state.backend.server_authoring();
        if (authoring && authoring->phase != BrowserAuthoringPhase::failed
            && (authoring->queued_lifecycle || authoring->pending_lifecycle)) { return; }
        load.actor_path.emplace();
    }
    if (!load.documents[0]) {
        const auto actor = std::ranges::find(browser.catalog, *load.actor_path, &server::CatalogResource::path);
        if (actor == browser.catalog.end() || actor->format != "json" || actor->type != ResourceType::utc) {
            preview.browser.reset();
            request_play_preview_actor(doc, state, "Choose a Creature blueprint for play preview");
            return;
        }
        load.documents = {state.browser_area_loading.resource, actor->id};
        if (!request_browser_resources(browser, load.documents)) {
            preview.browser.reset();
            preview_warning(doc, state, "Cannot request the area and preview creature.");
            return;
        }
    }
    if (!browser.complete[load.documents[0] - 1] || !browser.complete[load.documents[1] - 1]) { return; }
    std::string error;
    if (!prepare_browser_resources(browser, load.documents, error)) {
        if (error.empty()) { return; }
    } else if (sync_browser_preview_documents(browser, state.browser_area, error)) {
        const auto actor = Resource::from_path(*load.actor_path, false);
        if (actor.valid() && renderer.begin_browser_play_preview(load.area_path)) {
            enter_preview_placement(renderer, system_interface, doc, state, actor);
            return;
        }
        error = "Unable to open the play preview area.";
    }
    preview.browser.reset();
    preview_warning(doc, state, error);
}

void sync_viewer_render_options(ClientRenderer& renderer, const ClientApplicationState& state)
{
    auto preview = state.browser_color_preview;
    if (const auto& picker = state.workbench.color_picker; picker && !picker->liquid) {
        preview = {picker->area, picker->field, static_cast<uint32_t>(picker->draft.value)};
    }
    renderer.set_area_viewer_options(ClientAreaViewerOptions{
        .color_preview = preview,
        .lights_enabled = state.shell.viewer_area_lights_enabled,
        .debug_enabled = state.shell.viewer_area_debug_enabled,
        .triggers_enabled = state.shell.viewer_area_triggers_enabled,
        .encounters_enabled = state.shell.viewer_area_encounters_enabled,
        .tile_grid_enabled = !state.play_preview.session.active()
            && !state.play_preview.placement_pending()
            && !state.play_preview.selecting_actor,
        .forward_plus_enabled = state.shell.viewer_forward_plus_enabled,
        .forward_plus_auto_configure_area = state.shell.viewer_forward_plus_auto_configure_area,
        .forward_plus_tile_size = state.shell.viewer_forward_plus_tile_size,
        .forward_plus_depth_slices = state.shell.viewer_forward_plus_depth_slices,
        .forward_plus_max_lights_per_cluster = state.shell.viewer_forward_plus_max_lights_per_cluster,
        .forward_plus_debug_mode = state.shell.viewer_forward_plus_debug_mode,
        .weather_override = state.workbench.precipitation_preview && !state.play_preview.session.active()
            ? state.workbench.precipitation_preview
            : state.shell.viewer_area_weather,
        .wind_override = state.shell.viewer_area_wind,
        .fog_enabled = state.shell.viewer_area_fog_enabled,
        .shadows_enabled = state.shell.viewer_area_shadows_enabled,
        .day_night_phase = static_cast<float>(state.shell.viewer_module_time.phase_at_hour(state.shell.viewer_area_hour)),
        .reload_generation = state.shell.viewer_area_reload_generation,
    });
}

} // namespace nw::toolset::client_application_detail
