#include "client_application_frame.hpp"
#include "client_application_browser.hpp"
#include "client_application_commands.hpp"
#include "client_application_editor.hpp"
#include "client_application_input.hpp"
#include "client_application_pointer.hpp"
#include "client_application_preview.hpp"
#include "client_application_shell.hpp"
#include "client_application_workbench.hpp"
#include "client_application_workspace.hpp"
#include "client_edit_trace.hpp"
#include "client_frame.hpp"
#include "client_preferences.hpp"
#include "client_runtime.hpp"
#include "client_ui_action.hpp"
#include "gameplay_input.hpp"
#include "play_audio.hpp"
#include "play_preview_inventory.hpp"
#include "rml_managed_list.hpp"
#include "rollnw_tool_version.hpp"
#include "runtime_input.hpp"
#include "smalls_rmlui.hpp"
#include <RmlUi/Core.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/viewer/session.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/util/profile.hpp>
#include <optional>
#include <thread>
#include <utility>

namespace nw::toolset::client_application_detail {
namespace {
void update_ground_aim(ClientApplicationState& state, render::viewer::ViewerSession& viewer, std::optional<glm::vec3> point, bool live)
{
    auto& aim = state.ground_aim;
    auto& preview = state.play_preview;
    const auto radius = targeted_ground_radius(preview.quickbar);
    if (point && radius > 0.f) {
        gameplay::GroundMesh mesh;
        glm::vec3 caster{};
        if (live) {
            auto& play = state.live_play;
            const auto* actor = find_live_actor(play.session, play.session.controlled_actor);
            if (actor) {
                mesh = play.ground_mesh();
                caster = actor->current.position;
            }
            aim.enemies.clear();
            for (const auto& candidate : play.session.actors) {
                if (is_live_hostile(play.session, candidate.actor)) { aim.enemies.push_back(candidate.current.position); }
            }
        } else {
            mesh = preview.session.ground_mesh();
            caster = preview.spatial_rows.front().position;
            preview.session.collect_ground_enemies(aim.enemies);
        }
        if (build_ground_indicator(aim, mesh, *point, caster, radius)
            && viewer.set_transient_debug_geometry(aim.vertices, aim.indices, true)) {
            aim.visible = true;
            return;
        }
    }
    if (aim.visible) {
        viewer.clear_transient_debug_geometry();
        if (live) { state.live_play.overlays_dirty = true; }
        aim.visible = false;
    }
}

void update_quickbar(ClientApplicationSurfaces& surfaces, ClientApplicationState& state, LivePlaySession* live)
{
    Rml::Vector2f point{-1, -1};
    if (state.play_preview.quickbar.settings.auto_hide && SDL_GetMouseFocus() == surfaces.window) {
        float x, y;
        SDL_GetMouseState(&x, &y);
        point = to_context_point(surfaces.window, x, y);
    }
    const bool blocked = state.shell.command_palette_visible || state.command_view.command_form
        || (live && (!state.live_play.scene_installed || state.live_play.hud.defeated || state.live_play.hud.journal_open || !state.live_play.hud.history.empty()));
    sync_play_quickbar(state.play_preview, live, point, SDL_GetModState(), SDL_GetTicks(), blocked);
}

float seconds_between_performance_counters(Uint64 start, Uint64 end)
{
    if (end <= start) {
        return 0.0f;
    }

    const double frequency = static_cast<double>(SDL_GetPerformanceFrequency());
    return static_cast<float>(static_cast<double>(end - start) / frequency);
}

double monotonic_steady_seconds() noexcept
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration<double>(now).count();
}

void pump_live_play_frame(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, const ClientViewportRect& live_rect,
    float raw_frame_delta_seconds, double now_seconds)
{
    if (state.live_local_server.active()) {
        if (const auto ev = state.live_local_server.poll()) {
            if (ev->port != 0 && state.live_play.local_server_connecting) {
                state.live_play.local_server_connecting = false;
#ifdef ROLLNW_WITH_SERVER
                std::string connect_error;
                if (!nw::toolset::connect_live(state.live_play.connection, state.live_play.session,
                        ev->port, server::AccessToken{}, connect_error, state.live_play.requested_role)) {
                    LOG_F(ERROR, "Live play local server connect failed: {}", connect_error);
                    nw::toolset::fail_live_session(state.live_play.session, connect_error);
                }
#else
                nw::toolset::fail_live_session(state.live_play.session,
                    "Client was built without live server networking support");
#endif
            } else if (ev->port == 0) {
                state.live_play.local_server_connecting = false;
                const std::string message = ev->message.empty()
                    ? std::string{"Local live server exited unexpectedly"}
                    : ev->message;
                LOG_F(ERROR, "{}", message);
                nw::toolset::fail_live_session(state.live_play.session, message);
            }
        }
    }

    state.live_play.locate_items = false;
    if (state.live_play.session.phase == nw::toolset::LiveSessionPhase::ready && !state.live_play.hud.defeated) {
        const std::array facts{nw::toolset::capture_client_held_input_facts(
            surfaces.context, surfaces.palette_context, surfaces.palette_doc,
            state.command_view.command_overlay_document, client_input_ownership(state))};
        std::array<nw::toolset::ClientInputRoute, 1> routes{};
        (void)nw::toolset::resolve_client_input_routes(facts, routes);
        const auto eligibility = routes.front().sources;

        nw::toolset::PreviewInputSample frame_sample{};
        const double frame_seconds = static_cast<double>(raw_frame_delta_seconds);
        if (nw::toolset::acquire_gameplay_frame_sample(
                state.runtime_input, frame_seconds, eligibility, frame_sample)
            == nw::toolset::PreviewStatus::ok) {
            state.live_play.locate_items = frame_sample.locate_items;
            bool hold_steer_active = false;
            glm::vec2 hold_world_axis{0.0f};
            const bool manual_move_active = std::abs(frame_sample.move_axis.x) > 1e-4f
                || std::abs(frame_sample.move_axis.y) > 1e-4f;
            if (state.live_play.lmb_ground_held && !manual_move_active
                && state.live_play.scene_installed && !state.shell.command_palette_visible) {
                if (!state.live_play.lmb_hold_steering
                    && (now_seconds - state.live_play.lmb_hold_start_s) >= nw::toolset::k_live_hold_steer_delay_s) {
                    state.live_play.lmb_hold_steering = true;
                }
                if (state.live_play.lmb_hold_steering) {
                    if (const auto* actor = nw::toolset::find_live_actor(
                            state.live_play.session, state.live_play.session.controlled_actor)) {
                        if (const auto surface = renderer.viewer_area_surface_point(
                                state.live_play.lmb_hold_cursor_point.x,
                                state.live_play.lmb_hold_cursor_point.y,
                                live_rect)) {
                            hold_steer_active = nw::toolset::compute_live_hold_steer_axis(
                                actor->current.position, *surface, hold_world_axis);
                        }
                    }
                }
            }
            const auto fixed_stats = nw::toolset::build_gameplay_tick_batch(
                state.runtime_input, state.live_play.fixed_step,
                frame_seconds, frame_sample, state.live_play.tick_inputs);
            if (fixed_stats.status == nw::toolset::PreviewStatus::ok && fixed_stats.tick_count > 0) {
                const auto ticks = std::span{state.live_play.tick_inputs}.first(fixed_stats.tick_count);
                for (auto& tick : ticks) {
                    (void)nw::toolset::step_pc_follow_camera(
                        state.live_play.camera, tick, nw::toolset::pc_fixed_step_seconds);
                    if (hold_steer_active) {
                        tick.move_axis = hold_world_axis;
                        tick.flags |= nw::toolset::preview_input_camera_relative_move;
                    } else if ((tick.flags & nw::toolset::preview_input_camera_relative_move) != 0) {
                        tick.move_axis = nw::toolset::project_camera_relative_move(
                            tick.move_axis, state.live_play.camera.yaw);
                    }
                }
                (void)nw::toolset::enqueue_live_preview_inputs(state.live_play.session, ticks);
            }
        }
    }

#ifdef ROLLNW_WITH_SERVER
    (void)nw::toolset::pump_live_connection(state.live_play.connection, state.live_play.session, now_seconds);
#else
    (void)now_seconds;
#endif
}

glm::vec2 update_live_play_hover_cursor(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, const ClientViewportRect& live_rect, const char*& play_cursor)
{
    auto& live = state.live_play;
    live.hovered_overlay_target = nw::ObjectHandle{};
    if (!surfaces.window
        || SDL_GetMouseFocus() != surfaces.window
        || state.shell.command_palette_visible
        || live.hud.defeated
        || state.viewer_viewport_pointer_owner != nw::toolset::ClientPointerOwner::none
        || live.session.phase != nw::toolset::LiveSessionPhase::ready
        || !live.scene_installed) {
        return {};
    }

    float mx = 0.0f;
    float my = 0.0f;
    (void)SDL_GetMouseState(&mx, &my);
    const auto point = nw::toolset::to_context_point(surfaces.window, mx, my);

    if (!live.lmb_hold_steering) {
        play_cursor = play_inventory_cursor(state.play_preview, point);
        if (play_cursor) { return {}; }
    }
    const bool over_ui = !point_within_viewport(live_rect, point)
        || (state.shell.bottom_dock_visible() && point_within_element(surfaces.doc, "bottom_dock", point))
        || (live_dm_left_dock_visible(state) && point_within_element(surfaces.doc, "panel", point))
        || nw::toolset::live_play_hud_contains_point(state.live_play_hud, point);
    if (over_ui && !live.lmb_hold_steering) {
        return {};
    }

    if (live.dm_jump_targeting) {
        play_cursor = "cross";
        return {};
    }

    play_cursor = ability_target_cursor(state.play_preview.quickbar);
    if (play_cursor) {
        if (targeted_ground_radius(state.play_preview.quickbar) == 0.f) {
            live.hovered_overlay_target = pick_live_ability_target(renderer, state, point, live_rect);
        }
        return {point.x, point.y};
    }

    if (live.lmb_hold_steering) {
        const glm::vec2 center{
            static_cast<float>(live_rect.x) + static_cast<float>(live_rect.width) * 0.5f,
            static_cast<float>(live_rect.y) + static_cast<float>(live_rect.height) * 0.5f,
        };
        play_cursor = nw::toolset::select_live_hold_cursor_name(center, glm::vec2{point.x, point.y});
        return {};
    }

    nw::toolset::collect_live_interactive_pick_candidates(
        live.session, live.door_handles_scratch, live.door_indices_scratch,
        live.interactive_handles_scratch);

    // Allow self hover without changing the click candidates used for movement.
    if (live.session.role != nw::server::SimSessionRole::dm
        && live.session.controlled_actor.type == nw::ObjectType::creature) {
        live.interactive_handles_scratch.push_back(live.session.controlled_actor);
    }
    nw::ObjectHandle hovered_door{};
    nw::ObjectHandle hovered_obj{};
    if (!live.interactive_handles_scratch.empty()) {
        auto picked = renderer.pick_live_area_object(point.x, point.y, live_rect, live.interactive_handles_scratch);
        if (picked.type == nw::ObjectType::door) {
            hovered_door = picked;
        } else {
            hovered_obj = picked;
        }
    }
    if (hovered_door == nw::ObjectHandle{} && hovered_obj == nw::ObjectHandle{} && !live.overlay_anchors.empty()) {
        if (const auto ray = renderer.viewer_viewport_ray(point.x, point.y, live_rect)) {
            hovered_door = nw::toolset::find_live_hovered_open_transition_door(
                live.session, live.overlay_anchors, ray->origin, ray->displacement);
        }
    }

    const bool object_claims_cursor = hovered_door != nw::ObjectHandle{} || hovered_obj != nw::ObjectHandle{};

    const std::optional<glm::vec3> ground_hit = object_claims_cursor
        ? std::nullopt
        : renderer.viewer_area_surface_point(point.x, point.y, live_rect);
    const nw::ObjectHandle hovered_trigger = ground_hit.has_value()
        ? nw::toolset::find_live_hovered_trigger(live.trigger_overlay_anchors, *ground_hit)
        : nw::ObjectHandle{};
    const auto mods = SDL_GetModState();
    const bool hostile_modifier = live.session.role == nw::server::SimSessionRole::dm
        ? (mods & SDL_KMOD_SHIFT) != 0
        : (mods & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL)) != 0;

    live.hovered_overlay_target = (hovered_door != nw::ObjectHandle{}) ? hovered_door
                                                                       : (object_claims_cursor ? hovered_obj : hovered_trigger);
    play_cursor = nw::toolset::resolve_live_hover_cursor_name(
        live.session, hovered_door, hovered_obj, ground_hit.has_value(), hostile_modifier, hovered_trigger);
    return {point.x, point.y};
}

void poll_server_workspace_updates(ClientApplicationSurfaces& surfaces, ClientApplicationState& state)
{
    auto* doc = surfaces.doc;
    const auto server_updates = state.backend.poll_server_workspace();
    if (server_updates.preview_actor && state.play_preview.browser && !state.play_preview.browser->actor_path) {
        state.play_preview.browser->actor_path = *server_updates.preview_actor;
    }
    if (server_updates.workspace_changed) {
        if (const auto recent = state.backend.take_recent_workspace()) {
            nw::toolset::remember_recent_project(state.shell_view.preferences_path, state.shell.docks,
                state.browser.recent_projects, recent->path, recent->kind, recent->name);
        }
        const auto& target = state.backend.workspace_target();
        for (auto& row : state.browser.recent_projects) {
            if (row.kind == target.kind && row.path == target.path) { row.activity = target.activity; }
        }
        refresh_recent_list(doc, state);
        nw::toolset::refresh_home_area_catalog(state.browser, state.backend, true);
        // Asynchronous server metadata must preserve controls for the active
        // object. Navigation keeps its separate full-refresh path.
        refresh_workspace_tabs(doc, state);
        refresh_workspace_content(doc, state);
    } else if (!server_updates.area_maps.empty()) {
        nw::toolset::update_home_area_maps(doc, state.browser, server_updates.area_maps);
    }
}

void poll_client_jobs(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer, ClientApplicationState& state)
{
    auto* window = surfaces.window;
    auto* context = surfaces.context;
    auto* palette_context = surfaces.palette_context;
    auto* doc = surfaces.doc;
    auto* palette_doc = surfaces.palette_doc;
    state.backend.request_area_maps(workspace_home_active(state) ? visible_home_areas(doc, state.browser) : std::span<const LoadedAreaEntry>{});
    poll_server_workspace_updates(surfaces, state);
    advance_browser_play_preview(renderer, *surfaces.system_interface, doc, state);
    if (renderer.is_swapchain_valid()) {
        std::filesystem::path warm_path;
        uint64_t warm_generation = 0;
        if (state.backend.server_workspace()) {
            const auto& session = state.backend.server_session();
            if (session.phase == BrowserPhase::ready) {
                warm_path = session.resources_path;
                warm_generation = session.generation;
            }
        } else if (!state.backend.current_project_dir().empty() && state.backend.module_generation() != 0) {
            warm_path = state.backend.current_project_dir();
            warm_generation = state.backend.module_generation();
        }
        if (!warm_path.empty() && warm_generation != 0
            && (state.warmed_viewer_project_dir != warm_path
                || state.warmed_viewer_generation != warm_generation)) {
            state.warmed_viewer_project_dir = warm_path;
            state.warmed_viewer_generation = warm_generation;
            (void)renderer.warm_viewer_runtime(warm_path, warm_generation);
        }
    }
    if (const auto result = state.backend.poll_blueprint_updates(state.client_executable)) {
        if (!result->message.empty()) { append_output(state, result->ok() ? "info" : "error", result->message); }
        refresh_workspace_view(doc, state);
    }
    sync_blueprint_operation(state);
    poll_project_import(doc, state);
    poll_project_open(window, context, palette_context,
        doc, palette_doc, renderer, state);
    sync_command_form(state);
    sync_project_load_overlay(state);
    synchronize_smalls_runtime(state);
}

void refresh_client_queries(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer, ClientApplicationState& state, LoguruOutputCapture& log_capture)
{
    const ScopedClientEditPhase trace{ClientEditPhase::queries};
    auto* context = surfaces.context;
    auto* doc = surfaces.doc;
    auto* palette_doc = surfaces.palette_doc;
    clear_inactive_object(state);
    if (state.workbench.appearance_view.appearance_body_preview_object.type != nw::ObjectType::invalid
        && state.workbench.active_object_tab_id.empty()
        && !sync_appearance_body_preview(renderer, state)) {
        append_output(state, "error", "Failed to restore the creature Appearance preview");
    }

    synchronize_client_mutations(renderer, state, context, doc);
    sync_object_editor_visibility(doc, state);
    nw::toolset::refresh_object_workbench_queries(doc, state.workbench,
        state.workspace, state.backend, state.backend_ready ? nw::kernel::resman().generation() : 0);
    if (state.area_tile_editor.stroke.active
        && !area_tile_stroke_context_valid(state)) {
        cancel_area_tile_stroke(renderer, state);
    }
    refresh_area_tile_palette_query(doc, state);
    nw::toolset::refresh_home_area_query(doc, state.browser, state.backend, workspace_home_active(state));
    sync_home_area_window(doc, state, false);

    const std::string recent_query = get_input_value(doc, "recent_search");
    sync_command_form(state);
    if (recent_query != state.browser.last_recent_query
        || (state.backend_ready && state.browser.project_resource_generation != nw::kernel::resman().generation())) {
        refresh_recent_list(doc, state);
    } else if (state.shell.showing_project_tree) {
        render_project_tree_window(doc, state, false);
    } else if (state.shell.showing_areas) {
        render_sidebar_area_window(doc, state, false);
    }

    nw::toolset::refresh_command_palette_query(palette_doc, state.command_view,
        state.backend, state.shell.command_palette_visible);

    nw::toolset::refresh_output_filter(doc, state.shell_view, state.shell);

    flush_log_capture(log_capture, state);

    if (state.shell.output_dirty) {
        refresh_output_view(doc, state);
        state.shell.output_dirty = false;
    }

    if (state.shell.terminal_dirty) {
        refresh_terminal_view(doc, state);
        state.shell.terminal_dirty = false;
    }
}

bool prepare_client_surface(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer, ClientApplicationState& state, Uint64 frame_start_ms)
{
    auto* window = surfaces.window;
    auto* context = surfaces.context;
    auto* palette_context = surfaces.palette_context;
    auto* fps_context = surfaces.fps_context;
    auto* doc = surfaces.doc;
    const auto window_size = query_window_size(window);
    surfaces.width = window_size.first;
    surfaces.height = window_size.second;
    const auto pixel_size = query_window_pixels(window);
    surfaces.frame_width = pixel_size.first;
    surfaces.frame_height = pixel_size.second;

    const SDL_WindowFlags window_flags = SDL_GetWindowFlags(window);
    if ((window_flags & SDL_WINDOW_MINIMIZED) || surfaces.frame_width <= 0 || surfaces.frame_height <= 0) {
        SDL_Delay(50);
        return false;
    }

    uint32_t swapchain_width = static_cast<uint32_t>(surfaces.frame_width);
    uint32_t swapchain_height = static_cast<uint32_t>(surfaces.frame_height);
    if (!renderer.ensure_swapchain(window, swapchain_width, swapchain_height, context)) {
        surfaces.frame_width = static_cast<int>(swapchain_width);
        surfaces.frame_height = static_cast<int>(swapchain_height);
        const Uint64 frame_elapsed_ms = SDL_GetTicks() - frame_start_ms;
        if (frame_elapsed_ms < 16) {
            SDL_Delay(static_cast<Uint32>(16 - frame_elapsed_ms));
        }
        return false; // Wayland surface not ready yet — wait for next frame
    }
    surfaces.frame_width = static_cast<int>(swapchain_width);
    surfaces.frame_height = static_cast<int>(swapchain_height);
    fps_context->SetDimensions(Rml::Vector2i(surfaces.frame_width, surfaces.frame_height));
    palette_context->SetDimensions(Rml::Vector2i(surfaces.frame_width, surfaces.frame_height));
    if (state.mode == ClientMode::editor_workspace) {
        flush_area_tile_cursor_update(
            renderer, window, context, doc, state, surfaces.frame_width, surfaces.frame_height);
    }

    return true;
}

void render_client_layout(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer, ClientApplicationState& state)
{
    const ScopedClientEditPhase layout_trace{ClientEditPhase::layout};
    auto* context = surfaces.context;
    auto* doc = surfaces.doc;
    const auto target = nw::toolset::object_workbench_target(state.workbench, state.workspace);
    state.backend.set_server_selected_object(
        target.external && target.matches_active_tab ? target.object : nw::ObjectHandle{});
    state.backend.sync_external_item_appearance(target.external && target.matches_active_tab
                && target.details_ready && target.object.type == nw::ObjectType::item
                && target.surface == nw::toolset::ObjectWorkbenchSurface::appearance
            ? &state.workbench.appearance_view
            : nullptr);
    nw::ObjectHandle item{};
    nw::ObjectHandle source{};
    if (!state.workbench.object_details.external
        && nw::toolset::active_object_matches_tab(state.workbench, state.workspace)
        && state.workbench.object_details.object.type == nw::ObjectType::item) {
        item = state.workbench.object_details.object;
        for (auto it = state.workbench.inventory_item_parents.rbegin();
            it != state.workbench.inventory_item_parents.rend(); ++it) {
            if (it->object.type == nw::ObjectType::creature) {
                source = it->object;
                break;
            }
        }
    }
    if (!state.workbench.object_details.external || !state.workbench.item_preview.external
        || state.workbench.item_preview.item != state.workbench.object_details.object
        || !nw::toolset::active_object_matches_tab(state.workbench, state.workspace)) {
        (void)nw::toolset::refresh_item_preview(state.workbench.item_preview, item, source,
            nw::toolset::object_mutation_state().epoch);
    }
    nw::toolset::hydrate_item_preview(doc, state.workbench.item_preview);
    const auto update_layout = [&] {
        const ScopedClientEditPhase trace{ClientEditPhase::rml_update};
        context->Update();
    };
    update_layout();
    bool tab_scroll_layout_changed = false;
    if (state.workspace_view.workspace_tab_scroll_pending) {
        state.workspace_view.workspace_tab_scroll_pending = false;
        apply_workspace_tab_scroll(doc, state);
        tab_scroll_layout_changed = true;
    }
    if (state.workbench.object_workbench_tab_scroll_pending) {
        state.workbench.object_workbench_tab_scroll_pending = false;
        apply_object_workbench_tab_scroll(doc, state);
        tab_scroll_layout_changed = true;
    }
    if (tab_scroll_layout_changed) {
        update_layout();
    }
    if (state.workspace_hover_refresh_pending) {
        state.workspace_hover_refresh_pending = false;
        context->ProcessMouseMove(static_cast<int>(std::lround(state.workspace_hover_refresh_point.x)),
            static_cast<int>(std::lround(state.workspace_hover_refresh_point.y)),
            RmlSDL::GetKeyModifierState());
        update_layout();
    }
    bool panel_layout_dirty = false;
    panel_layout_dirty |= sync_home_area_window(doc, state, false);
    if (state.shell.showing_project_tree) {
        panel_layout_dirty |= render_project_tree_window(doc, state, false);
    } else if (state.shell.showing_areas) {
        panel_layout_dirty |= render_sidebar_area_window(doc, state, false);
    }
    panel_layout_dirty |= sync_object_details_window(doc, state, false);
    sync_area_color_picker(doc, state.workbench, state.workspace);
    sync_liquid_picker(renderer, doc, state);
    panel_layout_dirty |= sync_area_tile_palette_window(doc, state, false);
    panel_layout_dirty |= nw::toolset::sync_dialog_view(doc, state.dialog_view, false);
    panel_layout_dirty |= sync_creature_feat_window(doc, state, false);
    panel_layout_dirty |= sync_creature_spell_window(doc, state, false);
    panel_layout_dirty |= sync_creature_spell_filter_window(doc, state, false);
    panel_layout_dirty |= sync_creature_inventory_window(doc, state, false);
    panel_layout_dirty |= sync_appearance_window(doc, state, false);
    panel_layout_dirty |= sync_sound_catalog_window(doc, state, false);
    panel_layout_dirty |= nw::toolset::sync_managed_lists(doc,
        nw::toolset::ui_v1_host(), state.workbench.managed_lists, false);
    if (panel_layout_dirty) {
        update_layout();
    }
    state.backend.apply_item_editor_pending_focus(doc);
    if (apply_output_scroll_after_layout(doc, state)) {
        update_layout();
    }
    {
        const ScopedClientEditPhase trace{ClientEditPhase::ui_render};
        const ScopedClientGpuTimer gpu_timer{renderer, kClientGpuTimerUi};
        context->Render();
    }
}

std::optional<WorkspaceViewerViewportRequest> render_client_workspace(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer, ClientApplicationState& state, float raw_frame_delta_seconds, int32_t frame_delta_ms, const char*& play_cursor)
{
    const ScopedClientEditPhase trace{ClientEditPhase::viewport};
    auto* context = surfaces.context;
    auto* palette_context = surfaces.palette_context;
    auto* doc = surfaces.doc;
    auto* palette_doc = surfaces.palette_doc;
    auto& system_interface = *surfaces.system_interface;
    const auto viewer_viewport = active_workspace_viewer_viewport_request(doc, state, surfaces.frame_width, surfaces.frame_height);
    if ((state.play_preview.session.active()
            || state.play_preview.placement_pending())
        && (!viewer_viewport
            || viewer_viewport->kind != WorkspaceViewerViewportKind::area
            || viewer_viewport->module_generation
                != state.play_preview.module_generation
            || state.workspace.active_tab_id() != state.play_preview.tab_id)) {
        stop_play_preview(renderer, system_interface, doc, state);
    }
    if (state.play_preview.session.active()) {
        // Capture ownership after UI callbacks/layout, rather than physical
        // key-down disposition: SDL held keys can outlive a claimed event.
        const std::array facts{nw::toolset::capture_client_held_input_facts(context, palette_context, palette_doc,
            state.command_view.command_overlay_document, client_input_ownership(state))};
        std::array<nw::toolset::ClientInputRoute, 1> routes{};
        (void)nw::toolset::resolve_client_input_routes(facts, routes);
        const auto eligibility = routes.front().sources;
        if (nw::toolset::update_play_preview_frame(renderer, state.play_preview,
                state.runtime_input, state.shell, static_cast<double>(raw_frame_delta_seconds), eligibility)
            == nw::toolset::PreviewStatus::invalid_input) {
            state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
            apply_shell_layout(doc, state);
            system_interface.SetMouseCursor("arrow");
        }
    }
    nw::toolset::sync_play_preview_inventory(state.play_preview);
    if (state.play_preview.session.active()) { update_quickbar(surfaces, state, nullptr); }
    if (state.play_preview.session.active() && viewer_viewport) {
        std::optional<glm::vec2> hover_pixel;
        if (SDL_GetMouseFocus() == surfaces.window && SDL_GetKeyboardFocus() == surfaces.window
            && state.viewer_viewport_pointer_owner == nw::toolset::ClientPointerOwner::none) {
            // Poll the current pointer after simulation/camera updates. A still
            // mouse must lose its old target when the camera or world moves.
            SDL_Event pointer{};
            pointer.type = SDL_EVENT_MOUSE_MOTION;
            SDL_GetMouseState(&pointer.motion.x, &pointer.motion.y);
            const auto point = nw::toolset::to_context_point(surfaces.window, pointer.motion.x, pointer.motion.y);
            const auto route = client_world_pointer_route(pointer, surfaces.window,
                context, palette_context, palette_doc, state, viewer_viewport->kind);
            play_cursor = play_inventory_cursor(state.play_preview, point);
            if (!play_cursor && route.sources.pointer && point_within_viewport(viewer_viewport->rect, point)
                && !viewport_mouse_hit_blocked(doc, context->GetElementAtPoint(point), point, state)) {
                hover_pixel = glm::vec2{point.x, point.y};
            }
        }
        auto& preview = state.play_preview;
        const bool ground = targeted_ground_radius(preview.quickbar) > 0.f;
        if (ground || state.ground_aim.visible) {
            if (auto* viewer = renderer.play_preview_session()) {
                update_ground_aim(state, *viewer, ground && hover_pixel ? renderer.viewer_area_surface_point(hover_pixel->x, hover_pixel->y, viewer_viewport->rect) : std::nullopt, false);
            }
        }
        auto hovered = renderer.update_viewer_area_hover(ground ? std::nullopt : hover_pixel, viewer_viewport->rect);
        if (auto* viewer = renderer.play_preview_session()) {
            bool hostile = false;
            if (hovered.type == ObjectType::creature && !viewer->area_container(hovered)) {
                const auto disposition = preview.session.hover_hostile(hovered);
                if (!disposition) { hovered = nw::ObjectHandle{}; }
                hostile = disposition.value_or(false);
            }
            viewer->set_area_hover_outline(hovered, preview.locate_items, hostile);
        }
        if (hovered != preview.hovered_item) {
            preview.hovered_item = hovered;
            preview.hovered_item_name.clear();
            if (hovered.type == nw::ObjectType::placeable) { preview.hovered_item_name = "Container"; }
            if (hovered.type == nw::ObjectType::item
                && !server::capture_game_item_names({&hovered, 1}, {&preview.hovered_item_name, 1})) {
                preview.hovered_item_name = "Item";
            }
        }
        sync_item_tooltip(surfaces.fps_doc, viewer_viewport->rect, hover_pixel.value_or(glm::vec2{}), preview.hovered_item_name);
        if (hover_pixel) {
            play_cursor = ability_target_cursor(preview.quickbar);
            if (!play_cursor) { play_cursor = nw::toolset::play_preview_pointer_cursor(renderer, preview, *hover_pixel, viewer_viewport->rect); }
        }
    } else {
        sync_item_tooltip(surfaces.fps_doc, {}, {}, {});
    }
    if (const auto* tab = state.workspace.active_tab(); tab && tab->kind == nw::toolset::WorkspaceTabKind::area) {
        state.shell.advance_viewer_area_time(raw_frame_delta_seconds);
    }
    sync_viewer_render_options(renderer, state);
    if (render_client_browser_area(surfaces, renderer, state, viewer_viewport, frame_delta_ms)) {
        auto& preview = state.workbench.item_preview;
        const auto rect = nw::toolset::element_viewport_rect(doc, "item_preview_viewport",
            surfaces.frame_width, surfaces.frame_height);
        if (preview.external && preview.received_scene && rect
            && preview.item == state.workbench.object_details.object) {
            (void)renderer.render_prepared_item(preview.item, preview.received_scene, preview.armor, *rect, frame_delta_ms);
        }
        return viewer_viewport;
    }
    auto* viewer_tab = state.workspace.active_tab();
    const auto viewer_project_dir = state.backend.current_project_dir();
    const bool data_workbench_preview = !viewer_viewport
        && viewer_tab
        && viewer_tab->kind == nw::toolset::WorkspaceTabKind::preview
        && !viewer_tab->detail.empty()
        && !viewer_project_dir.empty()
        && data_workbench_only(state.workbench.object_details.object.type,
            state.workbench.object_workbench_surface);
    const bool retained_item_area = !viewer_viewport && viewer_tab
        && viewer_tab->kind == nw::toolset::WorkspaceTabKind::area
        && nw::toolset::active_object_matches_tab(state.workbench, state.workspace)
        && state.workbench.object_details.object.type == nw::ObjectType::item
        && renderer.area_viewer_object() == viewer_tab->document.object();
    const bool viewer_requested = viewer_viewport.has_value()
        || data_workbench_preview || retained_item_area;
    if (viewer_requested) {
        bool viewer_ready = false;
        WorkspaceViewerViewportKind viewer_kind = WorkspaceViewerViewportKind::preview;
        {
            const ScopedClientGpuTimer gpu_timer{renderer, kClientGpuTimerViewport};
            if (retained_item_area) {
                viewer_kind = WorkspaceViewerViewportKind::area;
                viewer_ready = true;
            } else if (viewer_viewport) {
                viewer_kind = viewer_viewport->kind;
                viewer_ready = viewer_viewport->kind == WorkspaceViewerViewportKind::area
                    ? renderer.render_area_viewport(
                          viewer_viewport->project_dir,
                          viewer_viewport->module_generation,
                          viewer_viewport->resource_path,
                          viewer_tab->document,
                          viewer_viewport->rect,
                          frame_delta_ms)
                    : renderer.render_preview_viewport(
                          viewer_viewport->project_dir,
                          viewer_viewport->module_generation,
                          viewer_viewport->resource_path,
                          viewer_tab->document,
                          viewer_viewport->rect,
                          frame_delta_ms);
            } else {
                const bool current_preview_is_ready
                    = state.workbench.active_object_tab_id == viewer_tab->id
                    && state.workbench.object_details.status
                        == nw::toolset::ObjectDetailsStatus::ready
                    && renderer.active_viewer_object()
                        == state.workbench.object_details.object;
                viewer_ready = current_preview_is_ready
                    || renderer.prepare_preview_object(
                        viewer_project_dir,
                        state.backend.module_generation(),
                        viewer_tab->detail, viewer_tab->document);
            }
        }

        if (viewer_ready) {
            if (viewer_kind == WorkspaceViewerViewportKind::area) {
                const auto area = renderer.area_viewer_object();
                const bool area_changed = state.smalls.active_area() != area;
                state.smalls.publish_active_area(area);
                if (area_changed) {
                    refresh_workspace_content(doc, state);
                }
            } else {
                state.smalls.clear_active_area();
            }
            const nw::ObjectHandle object
                = viewer_kind == WorkspaceViewerViewportKind::area
                    && state.area_workspace_surface
                        == AreaWorkspaceSurface::properties
                ? renderer.area_viewer_object()
                : viewer_kind == WorkspaceViewerViewportKind::area
                ? nw::toolset::displayed_area_workbench_object(state.workbench, state.workspace,
                      renderer.active_viewer_object())
                : renderer.active_viewer_object();
            if (object.type != nw::ObjectType::invalid) {
                state.smalls.publish_active_object(object);
                const std::string active_tab_id = state.workspace.active_tab_id();
                const bool object_changed = state.workbench.object_details.object != object
                    || state.workbench.active_object_tab_id != active_tab_id
                    || state.workbench.object_details.status != nw::toolset::ObjectDetailsStatus::ready;
                state.workbench.active_object_tab_id = active_tab_id;
                if (object_changed) {
                    state.managed_list_reorder = {};
                    nw::toolset::activate_object_workbench(state.workbench, object, state.workspace.active_tab_id());
                    state.observed_object_mutation_epoch = nw::toolset::object_mutation_state().epoch;
                    refresh_workspace_content(doc, state);
                    sync_object_details_window(doc, state, true);
                    sync_creature_feat_window(doc, state, true);
                    sync_creature_spell_window(doc, state, true);
                    sync_creature_inventory_window(doc, state, true);
                    sync_appearance_window(doc, state, true);
                }
            } else {
                const bool had_active_object = state.workbench.object_details.object.type != nw::ObjectType::invalid;
                state.smalls.clear_active_object();
                state.workbench.active_object_tab_id.clear();
                if (state.workbench.object_details.status != nw::toolset::ObjectDetailsStatus::empty) {
                    clear_active_object_details(state);
                    if (had_active_object) {
                        refresh_workspace_content(doc, state);
                    }
                    sync_object_details_window(doc, state, true);
                }
            }
        } else {
            state.smalls.clear_active_object();
            state.smalls.clear_active_area();
            state.workbench.active_object_tab_id.clear();
            if (state.workbench.object_details.status != nw::toolset::ObjectDetailsStatus::empty) {
                clear_active_object_details(state);
                sync_object_details_window(doc, state, true);
            }
        }
    } else {
        renderer.clear_viewer_viewport();
        if (sync_active_module_object(state)) {
            sync_object_details_window(doc, state, false);
        } else {
            state.smalls.clear_active_object();
            state.smalls.clear_active_area();
            state.workbench.active_object_tab_id.clear();
            if (state.workbench.object_details.status != nw::toolset::ObjectDetailsStatus::empty) {
                clear_active_object_details(state);
                sync_object_details_window(doc, state, true);
            }
        }
    }
    if (!sync_appearance_body_preview(renderer, state)) {
        append_output(state, "error", "Failed to synchronize the active creature Appearance preview");
    }

    auto& preview = state.workbench.item_preview;
    const auto rect = nw::toolset::element_viewport_rect(doc, "item_preview_viewport",
        surfaces.frame_width, surfaces.frame_height);
    const auto object = rect && preview.item == state.workbench.object_details.object
        ? preview.preview_object()
        : nw::ObjectHandle{};
    if (!renderer.render_item_preview(object, preview.item, preview.revision,
            rect.value_or(ClientViewportRect{}), frame_delta_ms)
        && object.type != nw::ObjectType::invalid) {
        preview.diagnostic = "3D preview unavailable. Check the loaded model resources.";
    }
    return viewer_viewport;
}

} // namespace

int run_client_frames(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer, ClientApplicationState& state, ObjectWorkbenchChangeListener& object_workbench_change_listener, LoguruOutputCapture& log_capture)
{
    auto* palette_context = surfaces.palette_context;
    auto* fps_context = surfaces.fps_context;
    auto* fps_doc = surfaces.fps_doc;
    std::optional<PlayAudio> audio;
    const bool frame_pacing_enabled = nw::toolset::client_frame_pacing_enabled();
    ClientEditTrace edit_trace{SDL_getenv("ROLLNW_CLIENT_EDIT_TRACE")};
    if (!edit_trace.valid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Cannot open ROLLNW_CLIENT_EDIT_TRACE output");
        return 1;
    }
    if (!frame_pacing_enabled) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "frame pacing disabled by ROLLNW_CLIENT_UNCAPPED");
    }

    bool running = true;
    std::array<nw::toolset::ClientFrameClock, 1> frame_clocks{{{SDL_GetTicks(), 0}}};
    int exit_code = 0;
    while (running) {
#if defined(ROLLNW_ENABLE_TRACY)
        FrameMark;
#endif
        if (state.mode == ClientMode::editor_workspace) {
            if (state.return_to_launcher_requested) {
                state.return_to_launcher_requested = false;
                enter_launcher_mode(surfaces, renderer, state, nw::toolset::LauncherPane::build);
            } else {
                poll_client_jobs(surfaces, renderer, state);
            }
        }
        const Uint64 frame_start_counter = SDL_GetPerformanceCounter();
        const Uint64 frame_start_ms = SDL_GetTicks();
        const std::array frame_samples{nw::toolset::ClientFrameSample{
            frame_start_ms, frame_start_counter, SDL_GetPerformanceFrequency()}};
        std::array<nw::toolset::ClientFrameDelta, 1> frame_deltas{};
        if (!nw::toolset::advance_client_frames(frame_clocks, frame_samples, frame_deltas)) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Invalid client frame timing sample");
            exit_code = 1;
            break;
        }
        const float raw_frame_delta_seconds = frame_deltas.front().raw_seconds;
        const int32_t frame_delta_ms = frame_deltas.front().camera_milliseconds;
        update_viewer_frame_metrics(state.metrics, raw_frame_delta_seconds);

        edit_trace.begin_frame(object_mutation_state().epoch);
        {
            const ScopedClientEditPhase trace{ClientEditPhase::input};
            poll_client_input(surfaces, renderer, state, object_workbench_change_listener, running);
        }
        if (!running || state.quit_requested) { break; }
        // Close any active streams on leaving the game or ending F9.
        if (state.mode == ClientMode::live_play || state.play_preview.session.active()) {
            if (!audio) { audio.emplace(); }
        } else {
            audio.reset();
        }
        if (state.mode == ClientMode::editor_workspace) {
            refresh_client_queries(surfaces, renderer, state, log_capture);
        }
        if (!prepare_client_surface(surfaces, renderer, state, frame_start_ms)) {
            if (!edit_trace.end_frame(object_mutation_state().epoch, false, surfaces.frame_width, surfaces.frame_height)) { return 1; }
            continue;
        }
        const char* play_cursor = nullptr;
        if (state.mode == ClientMode::launcher) {
            if (const auto import_result = state.loading.project_import.poll()) {
                if (import_result->ok) {
                    nw::toolset::set_launcher_import_status(state.launcher, {}, false, false);
                    nw::toolset::close_launcher_import_modal(state.launcher);
                    nw::toolset::remember_recent_project(state.shell_view.preferences_path, state.shell.docks,
                        state.browser.recent_projects, import_result->project_dir);
                    enter_editor_mode(surfaces, state);
                    if (ensure_backend_ready(state)) {
                        (void)queue_project_open(state, import_result->project_dir.string(),
                            nw::toolset::CommandSource::widget);
                    }
                    continue;
                }
                nw::toolset::set_launcher_import_status(state.launcher, import_result->message, true, false);
            } else if (state.loading.project_import.active() && !state.loading.project_import.navigation_status().empty()) {
                const auto& status = state.loading.project_import.navigation_status();
                if (state.launcher.import_modal.status_message != status) {
                    nw::toolset::set_launcher_import_status(state.launcher, status, false, true);
                }
            }
            nw::toolset::sync_launcher_document(state.launcher_view, state.launcher,
                state.browser.recent_projects, ROLLNW_TOOL_NAME " " ROLLNW_TOOL_VERSION, true);
            renderer.begin_frame();
            renderer.ensure_frame_color_initialized();
            if (surfaces.context) {
                const ScopedClientGpuTimer gpu_timer{renderer, kClientGpuTimerUi};
                surfaces.context->Update();
                surfaces.context->Render();
            }
            {
                const ScopedClientEditPhase trace{ClientEditPhase::present};
                surfaces.system_interface->apply_mouse_cursor(play_cursor);
                renderer.end_frame();
            }
            update_client_gpu_metrics(state.metrics, renderer.last_gpu_frame_stats());
            if (!edit_trace.end_frame(object_mutation_state().epoch, true, surfaces.frame_width, surfaces.frame_height)) {
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to write ROLLNW_CLIENT_EDIT_TRACE output");
                return 1;
            }
            const Uint64 frame_elapsed_ms = SDL_GetTicks() - frame_start_ms;
            if (frame_pacing_enabled && frame_elapsed_ms < 16) {
                SDL_Delay(static_cast<Uint32>(16 - frame_elapsed_ms));
            }
            continue;
        }
        if (state.mode == ClientMode::live_play) {
            if (state.live_play_hud.return_to_launcher_requested) {
                state.live_play_hud.return_to_launcher_requested = false;
                const auto pane = (state.live_play.requested_role == nw::server::SimSessionRole::dm)
                    ? nw::toolset::LauncherPane::direct
                    : nw::toolset::LauncherPane::play;
                enter_launcher_mode(surfaces, renderer, state, pane);
                continue;
            }
            const double now_seconds = monotonic_steady_seconds();
            const ClientViewportRect live_rect = live_play_viewport_rect(surfaces, state);
            pump_live_play_frame(surfaces, renderer, state, live_rect, raw_frame_delta_seconds, now_seconds);
            const bool was_defeated = state.live_play.hud.defeated;
            (void)nw::toolset::sync_live_play_hud_state(
                state.live_play.session, state.live_play.hud, state.live_play.selected_target,
                state.live_play.local_server_connecting ? std::string_view{state.live_local_server.navigation_status()} : std::string_view{});
            if (!was_defeated && state.live_play.hud.defeated) {
                if (state.play_preview.live_inventory) {
                    nw::toolset::toggle_live_inventory(state.play_preview, state.live_play.session);
                }
                state.live_play.lmb_ground_held = state.live_play.lmb_hold_steering = false;
                state.live_play.dm_jump_targeting = false;
                state.live_play.selected_target = nw::ObjectHandle{};
                if (state.viewer_viewport_pointer_owner == nw::toolset::ClientPointerOwner::pc) {
                    state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
                    (void)SDL_CaptureMouse(false);
                }
                nw::toolset::reset_runtime_pending_input(state.runtime_input);
            } else if (!state.play_preview.live_inventory && state.live_play.session.loot) {
                nw::toolset::toggle_live_inventory(state.play_preview, state.live_play.session);
            } else if (state.play_preview.live_inventory) {
                nw::toolset::sync_play_preview_inventory(state.play_preview);
            }
            update_quickbar(surfaces, state, &state.live_play.session);
            if (!state.live_play.diagnostic.empty() && state.live_play.hud.diagnostic.empty()) {
                state.live_play.hud.diagnostic = state.live_play.diagnostic;
                ++state.live_play.hud.revision;
            }
#ifdef ROLLNW_WITH_SERVER
            if (!state.live_play.connection.diagnostic.empty() && state.live_play.hud.diagnostic.empty()) {
                state.live_play.hud.diagnostic = state.live_play.connection.diagnostic;
                ++state.live_play.hud.revision;
            }
#endif
            sync_live_dm_left_dock(surfaces.doc, state, false);
            nw::toolset::refresh_output_filter(surfaces.doc, state.shell_view, state.shell);
            flush_log_capture(log_capture, state);
            if (state.shell.output_dirty) {
                refresh_output_view(surfaces.doc, state);
                state.shell.output_dirty = false;
            }
            if (state.shell.terminal_dirty) {
                refresh_terminal_view(surfaces.doc, state);
                state.shell.terminal_dirty = false;
            }
            const bool dm_dock_open = live_dm_left_dock_visible(state);
            const bool bottom_dock_open = state.shell.bottom_dock_visible();

            const Uint64 begin_frame_start_counter = SDL_GetPerformanceCounter();
            renderer.begin_frame();
            renderer.ensure_frame_color_initialized();
            const Uint64 draw_start_counter = SDL_GetPerformanceCounter();
            if ((dm_dock_open || bottom_dock_open) && surfaces.context) {
                const ScopedClientGpuTimer gpu_timer{renderer, kClientGpuTimerUi};
                surfaces.context->Update();
                surfaces.context->Render();
            }
            const Uint64 ui_end_counter = SDL_GetPerformanceCounter();
            {
                const ScopedClientGpuTimer gpu_timer{renderer, kClientGpuTimerViewport};
                auto& live = state.live_play;
                live.damage_numbers.clear();
                std::string_view item_name;
                glm::vec2 pointer{};
                if (auto* viewer = renderer.prepare_live_area_viewport(live_rect)) {
                    const double live_render_time_s = now_seconds - nw::toolset::live_interpolation_delay_s;
                    if (nw::toolset::sync_live_play_scene(state.live_play, *viewer, live_render_time_s)) {
                        play_sounds(*audio, live.pending_sounds);
                        if (live.session.pending_heal > 0) {
                            const auto* actor = find_live_actor(live.session, live.session.controlled_actor);
                            if (actor && viewer->scene()) { emit_potion_healing(*viewer->scene(), actor->current.position); }
                            play_potion_feedback(*audio, live.session.pending_heal);
                        }
                        viewer->set_weather_override(state.shell.viewer_area_weather, state.shell.viewer_area_wind);
                        pointer = update_live_play_hover_cursor(surfaces, renderer, state, live_rect, play_cursor);
                        const bool ground = targeted_ground_radius(state.play_preview.quickbar) > 0.f;
                        if (ground || state.ground_aim.visible) {
                            update_ground_aim(state, *viewer, ground && pointer != glm::vec2{} ? renderer.viewer_area_surface_point(pointer.x, pointer.y, live_rect) : std::nullopt, true);
                        }
                        const auto hovered = live.hovered_overlay_target;
                        const bool item = hovered.type == nw::ObjectType::item;
                        if (!item) { viewer->clear_area_item_hover(); }
                        const bool container = viewer->area_container(hovered);
                        viewer->set_area_hover_outline(hovered, live.locate_items, is_live_hostile(live.session, hovered));
                        if (renderer.draw_live_area_viewport(live.installed_scene_generation, live_rect, frame_delta_ms)) {
                            if (container) { item_name = hovered.type == nw::ObjectType::creature ? "Remains" : "Container"; }
                            if (item && live.session.area_view) {
                                const auto& transfers = live.session.item_transfers;
                                const auto entry = transfers.find(hovered.to_ull());
                                if (entry != transfers.end() && entry->second && !entry->second->name.empty()) {
                                    item_name = entry->second->name;
                                } else {
                                    const auto& names = live.session.area_view->view.item_names;
                                    const auto index = size_t(std::ranges::find(live.ground_items, hovered) - live.ground_items.begin());
                                    item_name = index < names.size() ? std::string_view{names[index]} : "Item";
                                }
                            }
                            nw::toolset::project_live_damage_numbers(live.frame_updates, live.session.controlled_actor, *viewer,
                                {live_rect.x, live_rect.y, live_rect.width, live_rect.height}, live.damage_numbers);
                        }
                    }
                }
                sync_item_tooltip(fps_doc, live_rect, pointer, item_name);
            }
            const Uint64 view_end_counter = SDL_GetPerformanceCounter();
            update_viewer_internal_metrics(state.metrics, renderer.last_viewer_frame_stats());
            const Uint64 overlay_start_counter = view_end_counter;
            sync_viewer_fps_overlay(fps_doc, live_rect, state.metrics,
                state.shell.viewer_forward_plus_enabled, state.shell.viewer_forward_plus_debug_mode);
            {
                const ScopedClientGpuTimer gpu_timer{renderer, kClientGpuTimerOverlay};
                fps_context->Update();
                fps_context->Render();
            }
            const Uint64 overlay_end_counter = SDL_GetPerformanceCounter();
            nw::toolset::sync_live_play_hud_document(state.live_play_hud, state.live_play.hud, true,
                live_rect.x, surfaces.frame_height - static_cast<int>(live_rect.height),
                state.live_play.damage_numbers);
            if (state.shell.command_palette_visible
                && state.live_play.session.phase != nw::toolset::LiveSessionPhase::ready) {
                toggle_live_command_palette(surfaces.context, palette_context, surfaces.doc,
                    surfaces.palette_doc, state, false);
            } else {
                nw::toolset::refresh_live_command_palette_query(
                    surfaces.palette_doc, state.command_view, state.live_play.session.role, state.shell.command_palette_visible);
            }
            {
                const ScopedClientGpuTimer gpu_timer{renderer, kClientGpuTimerPalette};
                palette_context->Update();
                palette_context->Render();
            }
            const Uint64 palette_end_counter = SDL_GetPerformanceCounter();
            const Uint64 present_start_counter = palette_end_counter;
            {
                const ScopedClientEditPhase trace{ClientEditPhase::present};
                surfaces.system_interface->apply_mouse_cursor(play_cursor);
                renderer.end_frame();
            }
            update_client_gpu_metrics(state.metrics, renderer.last_gpu_frame_stats());
            const Uint64 present_end_counter = SDL_GetPerformanceCounter();
            if (!edit_trace.end_frame(object_mutation_state().epoch, true, surfaces.frame_width, surfaces.frame_height)) {
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to write ROLLNW_CLIENT_EDIT_TRACE output");
                return 1;
            }
            update_viewer_render_metrics(state.metrics,
                seconds_between_performance_counters(frame_start_counter, present_end_counter),
                seconds_between_performance_counters(begin_frame_start_counter, draw_start_counter),
                seconds_between_performance_counters(draw_start_counter, present_start_counter),
                seconds_between_performance_counters(draw_start_counter, ui_end_counter),
                seconds_between_performance_counters(ui_end_counter, view_end_counter),
                seconds_between_performance_counters(view_end_counter, present_start_counter),
                seconds_between_performance_counters(overlay_start_counter, overlay_end_counter),
                seconds_between_performance_counters(overlay_end_counter, palette_end_counter),
                seconds_between_performance_counters(present_start_counter, present_end_counter));

            const Uint64 frame_elapsed_ms = SDL_GetTicks() - frame_start_ms;
            if (frame_pacing_enabled && frame_elapsed_ms < 16) {
                SDL_Delay(static_cast<Uint32>(16 - frame_elapsed_ms));
            }
            continue;
        }
        if (state.backend.server_workspace() && browser_server_roundtrip_needed(state, renderer)) {
            auto pre_viewport = active_workspace_viewer_viewport_request(
                surfaces.doc, state, surfaces.frame_width, surfaces.frame_height);
            if (!pre_viewport && !state.browser_viewport_rect.valid() && surfaces.context) {
                if (const auto* tab = state.workspace.active_tab();
                    tab && (tab->kind == WorkspaceTabKind::area || tab->kind == WorkspaceTabKind::preview)
                    && !tab->detail.empty()) {
                    surfaces.context->Update();
                    pre_viewport = active_workspace_viewer_viewport_request(
                        surfaces.doc, state, surfaces.frame_width, surfaces.frame_height);
                }
            }
            (void)sync_object_details_window(surfaces.doc, state, false);
            (void)advance_client_browser_area(surfaces, renderer, state, pre_viewport);
            if (browser_server_outgoing_pending(state)) {
                poll_server_workspace_updates(surfaces, state);
            }
            // Non-blocking flush runs on all links (0 ms stall). Only spin-wait
            // within the frame on low-RTT loopback/LAN links and never during gameplay.
            if (state.backend.server_low_rtt() && !state.play_preview.session.active()) {
                const Uint64 roundtrip_deadline_ms = SDL_GetTicks() + 10;
                for (int iter = 0; iter < 64 && browser_server_roundtrip_active(state); ++iter) {
                    if (!browser_server_outgoing_pending(state)) {
                        if (SDL_GetTicks() >= roundtrip_deadline_ms) { break; }
                        std::this_thread::sleep_for(std::chrono::microseconds(250));
                    }
                    poll_server_workspace_updates(surfaces, state);
                    (void)sync_object_details_window(surfaces.doc, state, false);
                    (void)advance_client_browser_area(surfaces, renderer, state, pre_viewport);
                    if (SDL_GetTicks() >= roundtrip_deadline_ms) { break; }
                }
                if (browser_server_outgoing_pending(state)) {
                    poll_server_workspace_updates(surfaces, state);
                }
            }
        }
        const Uint64 begin_frame_start_counter = SDL_GetPerformanceCounter();
        renderer.begin_frame();
        const Uint64 draw_start_counter = SDL_GetPerformanceCounter();
        render_client_layout(surfaces, renderer, state);
        const Uint64 ui_end_counter = SDL_GetPerformanceCounter();
        const auto viewer_viewport = render_client_workspace(surfaces, renderer, state, raw_frame_delta_seconds, frame_delta_ms, play_cursor);
        if (audio) {
            play_sounds(*audio, state.play_preview.pending_sounds);
            play_potion_feedback(*audio, state.play_preview.pending_heal);
        }
        const Uint64 view_end_counter = SDL_GetPerformanceCounter();
        update_viewer_internal_metrics(state.metrics, renderer.last_viewer_frame_stats());
        const Uint64 overlay_start_counter = view_end_counter;
        sync_viewer_fps_overlay(fps_doc,
            viewer_viewport ? viewer_viewport->rect : ClientViewportRect{}, state.metrics,
            state.shell.viewer_forward_plus_enabled, state.shell.viewer_forward_plus_debug_mode);
        nw::toolset::sync_play_preview_viewport_overlay(fps_doc,
            viewer_viewport ? std::optional{viewer_viewport->rect} : std::nullopt, state.play_preview);
        {
            const ScopedClientGpuTimer gpu_timer{renderer, kClientGpuTimerOverlay};
            fps_context->Update();
            fps_context->Render();
        }
        const Uint64 overlay_end_counter = SDL_GetPerformanceCounter();
        Uint64 palette_end_counter = overlay_end_counter;
        if (state.shell.command_palette_visible || state.command_view.command_form
            || state.play_preview.inventory_visible || state.play_preview.quickbar.visible
            || !state.play_preview.quickbar.displayed_spells.empty()
            || project_load_overlay_active(state)
            || state.backend.blueprint_operation_active() || state.backend.blueprint_publication_pending()) {
            const ScopedClientGpuTimer gpu_timer{renderer, kClientGpuTimerPalette};
            palette_context->Update();
            palette_context->Render();
            if (state.loading.project_load.active()) {
                state.loading.project_load.presented = true;
            }
            palette_end_counter = SDL_GetPerformanceCounter();
        }
        const Uint64 present_start_counter = palette_end_counter;
        {
            const ScopedClientEditPhase trace{ClientEditPhase::present};
            surfaces.system_interface->apply_mouse_cursor(play_cursor);
            renderer.end_frame();
        }
        update_client_gpu_metrics(state.metrics, renderer.last_gpu_frame_stats());
        const Uint64 present_end_counter = SDL_GetPerformanceCounter();
        if (!edit_trace.end_frame(object_mutation_state().epoch, true, surfaces.frame_width, surfaces.frame_height)) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Failed to write ROLLNW_CLIENT_EDIT_TRACE output");
            return 1;
        }
        update_viewer_render_metrics(state.metrics,
            seconds_between_performance_counters(frame_start_counter, present_end_counter),
            seconds_between_performance_counters(begin_frame_start_counter, draw_start_counter),
            seconds_between_performance_counters(draw_start_counter, present_start_counter),
            seconds_between_performance_counters(draw_start_counter, ui_end_counter),
            seconds_between_performance_counters(ui_end_counter, view_end_counter),
            seconds_between_performance_counters(view_end_counter, present_start_counter),
            seconds_between_performance_counters(overlay_start_counter, overlay_end_counter),
            seconds_between_performance_counters(overlay_end_counter, palette_end_counter),
            seconds_between_performance_counters(present_start_counter, present_end_counter));

        // Present the overlay before the synchronous single-area F9 bake.
        // Closing the tab or cancelling placement clears the pending ray.
        if (const auto ray = std::exchange(state.play_preview.pending_spawn_ray, std::nullopt)) {
            (void)start_play_preview_from_ray(renderer, *surfaces.system_interface, surfaces.doc, state, *ray);
        }
        const Uint64 frame_elapsed_ms = SDL_GetTicks() - frame_start_ms;
        if (frame_pacing_enabled && frame_elapsed_ms < 16) {
            SDL_Delay(static_cast<Uint32>(16 - frame_elapsed_ms));
        }
    }
    return exit_code;
}

} // namespace nw::toolset::client_application_detail
