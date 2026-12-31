#include "client_application_pointer.hpp"
#include "client_application_commands.hpp"
#include "client_application_editor.hpp"
#include "client_application_input.hpp"
#include "client_application_preview.hpp"
#include "client_application_shell.hpp"
#include "client_application_workbench.hpp"
#include "client_application_workspace.hpp"
#include "editor_input.hpp"
#include "gameplay_input.hpp"
#include "play_preview_inventory.hpp"
#include "rml_managed_list.hpp"
#include "runtime_input.hpp"
#include "smalls_rmlui.hpp"
#include "virtual_combobox.hpp"
#include <RmlUi/Core.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/server/sim_world.hpp>
#include <utility>

namespace nw::toolset::client_application_detail {

ObjectHandle pick_live_ability_target(ClientRenderer& renderer, ClientApplicationState& state, Rml::Vector2f point, ClientViewportRect rect)
{
    auto& live = state.live_play;
    auto& candidates = live.interactive_handles_scratch;
    candidates.clear();
    for (const auto& actor : live.session.actors) {
        if (actor.actor.type == ObjectType::creature && !(actor.current.pose_flags & server::pose_flag_dead)) {
            candidates.push_back(actor.actor);
        }
    }
    return candidates.empty() ? ObjectHandle{} : renderer.pick_live_area_object(point.x, point.y, rect, candidates);
}

namespace {

int parse_sidebar_row_index(Rml::Element* item) noexcept
{
    if (!item) {
        return -1;
    }
    const auto key = item->GetAttribute<Rml::String>("data-key", "");
    if (key.empty()) {
        return -1;
    }
    int idx = -1;
    const auto [ptr, ec] = std::from_chars(key.data(), key.data() + key.size(), idx);
    return (ec == std::errc{} && ptr == key.data() + key.size() && idx >= 0) ? idx : -1;
}

void handle_live_play_world_click(ClientRenderer& renderer, ClientApplicationState& state,
    Rml::Vector2f point, ClientViewportRect rect, bool hostile_modifier, bool dm_teleport_modifier)
{
    auto& live = state.live_play;
    if (live.session.phase != nw::toolset::LiveSessionPhase::ready || !live.scene_installed) {
        return;
    }

    if (state.play_preview.quickbar.targeting) {
        live.lmb_ground_held = live.lmb_hold_steering = false;
        const auto radius = targeted_ground_radius(state.play_preview.quickbar);
        if (radius > 0.f) {
            const auto selected = renderer.viewer_area_surface_point(point.x, point.y, rect);
            const auto* caster = find_live_actor(live.session, live.session.controlled_actor);
            if (selected && caster && gameplay::prepare_ground_aim(live.ground_mesh(), *selected, caster->current.position, radius, state.ground_aim.patch)) {
                target_quickbar_ability(state.play_preview, nw::ObjectHandle{}, selected);
            }
        } else {
            target_quickbar_ability(state.play_preview, pick_live_ability_target(renderer, state, point, rect));
        }
        return;
    }
    const bool is_dm = live.session.role == nw::server::SimSessionRole::dm;
    nw::toolset::LiveWorldClickInput click{};
    if (is_dm && dm_teleport_modifier) {
        if (const auto surface = renderer.viewer_area_surface_point(point.x, point.y, rect)) {
            click.kind = nw::toolset::LiveWorldClickKind::ground;
            click.point = *surface;
            click.dm_teleport_modifier = true;
        }
        if (const auto action = nw::toolset::build_live_world_click_command(click)) {
            (void)nw::toolset::enqueue_live_actions(live.session, std::span{&*action, 1});
        }
        return;
    }

    nw::toolset::collect_live_interactive_pick_candidates(
        live.session, live.door_handles_scratch, live.door_indices_scratch,
        live.interactive_handles_scratch);

    if (!live.interactive_handles_scratch.empty()) {
        auto picked = renderer.pick_live_area_object(
            point.x, point.y, rect, live.interactive_handles_scratch);
        if (picked == nw::ObjectHandle{} && !live.overlay_anchors.empty()) {
            if (const auto ray = renderer.viewer_viewport_ray(point.x, point.y, rect)) {
                picked = nw::toolset::find_live_hovered_open_transition_door(
                    live.session, live.overlay_anchors, ray->origin, ray->displacement);
            }
        }
        if (picked != nw::ObjectHandle{} && (is_dm || picked != live.session.controlled_actor)) {
            switch (picked.type) {
            case nw::ObjectType::door: {
                for (size_t i = 0; i < live.door_handles_scratch.size(); ++i) {
                    if (live.door_handles_scratch[i] == picked && i < live.door_indices_scratch.size()) {
                        click.kind = nw::toolset::LiveWorldClickKind::door;
                        click.target = picked;
                        click.door_index = live.door_indices_scratch[i];
                        click.door_side = nw::toolset::k_live_door_side_auto;
                        break;
                    }
                }
                break;
            }
            case nw::ObjectType::item:
                click.kind = nw::toolset::LiveWorldClickKind::item;
                click.target = picked;
                break;
            case nw::ObjectType::placeable:
                if (nw::toolset::is_live_placeable_usable(live.session, picked)) {
                    click.kind = nw::toolset::LiveWorldClickKind::placeable;
                    click.target = picked;
                }
                break;
            case nw::ObjectType::creature:
                if (nw::toolset::is_live_lootable_remains(live.session, picked)) {
                    click.kind = nw::toolset::LiveWorldClickKind::remains;
                    click.target = picked;
                } else if (is_dm) {
                    live.selected_target = picked;
                    if (hostile_modifier && picked != live.session.controlled_actor) {
                        click.kind = nw::toolset::LiveWorldClickKind::creature;
                        click.target = picked;
                        click.hostile_modifier = true;
                    } else {
                        return;
                    }
                } else {
                    click.kind = nw::toolset::LiveWorldClickKind::creature;
                    click.target = picked;
                    click.hostile_modifier = nw::toolset::live_click_attacks(live.session, picked, hostile_modifier);
                }
                break;
            default:
                break;
            }
        }
    }

    if (click.kind == nw::toolset::LiveWorldClickKind::none) {
        if (const auto surface = renderer.viewer_area_surface_point(point.x, point.y, rect)) {
            click.kind = nw::toolset::LiveWorldClickKind::ground;
            click.point = *surface;
            live.lmb_ground_held = true;
            live.lmb_hold_steering = false;
            live.lmb_hold_start_s = std::chrono::duration<double>(
                std::chrono::steady_clock::now().time_since_epoch())
                                        .count();
            live.lmb_hold_start_point = glm::vec2{point.x, point.y};
            live.lmb_hold_cursor_point = live.lmb_hold_start_point;
        }
    }

    if (const auto action = nw::toolset::build_live_world_click_command(click)) {
        (void)nw::toolset::enqueue_live_actions(live.session, std::span{&*action, 1});
    }
}

} // namespace

ClientEventFlow process_client_pointer_down(SDL_Event& event, ClientInputDispatchState& dispatch, ClientApplicationSurfaces& surfaces, ClientRenderer& renderer, ClientApplicationState& state)
{
    if (event.button.button == SDL_BUTTON_RIGHT && cancel_ability_targeting(state.play_preview.quickbar)) {
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    auto* window = surfaces.window;
    auto* context = surfaces.context;
    auto* palette_context = surfaces.palette_context;
    auto* doc = surfaces.doc;
    auto* palette_doc = surfaces.palette_doc;
    auto& system_interface = *surfaces.system_interface;
    const int frame_width = surfaces.frame_width;
    const int frame_height = surfaces.frame_height;

    if (state.mode == ClientMode::launcher) {
        (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
            nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }

    if (state.mode == ClientMode::live_play) {
        const auto point = to_context_point(window, event.button.x, event.button.y);
        if (state.shell.command_palette_visible) {
            if (command_palette_contains_point(palette_doc, state, point)) {
                (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                    nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
            } else {
                toggle_live_command_palette(context, palette_context, doc, palette_doc, state, false);
                system_interface.SetMouseCursor(state.live_play.dm_jump_targeting ? "cross" : "arrow");
            }
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (state.shell.bottom_dock_visible()) {
            if (begin_bottom_dock_resize(context, window, doc, state, event.button)) {
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            if (point_within_element(doc, "bottom_dock", point)) {
                (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
                    nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
        }
        if (live_dm_left_dock_visible(state)) {
            if (begin_left_dock_resize(context, window, doc, state, event.button)) {
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            if (point_within_element(doc, "panel", point)) {
                if (event.button.button == SDL_BUTTON_LEFT) {
                    auto* row = nw::toolset::recent_item_at_point(doc, point);
                    state.browser.pressed_recent_index = parse_sidebar_row_index(row);
                    if (row) {
                        clear_rml_focus(context);
                    }
                }
                (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
                    nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
        }
        if (nw::toolset::focused_text_input(context)) {
            clear_rml_focus(context);
        }
        if (nw::toolset::live_play_hud_contains_point(state.live_play_hud, point)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        const ClientViewportRect live_rect = live_play_viewport_rect(surfaces, state);
        if (state.live_play.dm_jump_targeting) {
            if (event.button.button == SDL_BUTTON_RIGHT) {
                state.live_play.dm_jump_targeting = false;
                system_interface.SetMouseCursor("arrow");
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            if (event.button.button == SDL_BUTTON_LEFT) {
                if (const auto surface = renderer.viewer_area_surface_point(point.x, point.y, live_rect)) {
                    const nw::toolset::LiveWorldClickInput jump_click{
                        .kind = nw::toolset::LiveWorldClickKind::ground,
                        .point = *surface,
                        .dm_teleport_modifier = true,
                    };
                    if (const auto action = nw::toolset::build_live_world_click_command(jump_click)) {
                        (void)nw::toolset::enqueue_live_actions(state.live_play.session, std::span{&*action, 1});
                    }
                    state.live_play.dm_jump_targeting = false;
                    system_interface.SetMouseCursor("arrow");
                } else {
                    system_interface.SetMouseCursor("cross");
                }
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
        }
        const auto world_route = client_world_pointer_route(event, window, context, palette_context,
            palette_doc, state, WorkspaceViewerViewportKind::area);
        glm::vec2 last_point{state.viewer_viewport_last_point.x, state.viewer_viewport_last_point.y};
        const auto action = nw::toolset::handle_gameplay_pointer_down(
            state.runtime_input, state.viewer_viewport_pointer_owner, world_route,
            event.button.button, {point.x, point.y}, last_point);
        state.viewer_viewport_last_point = {last_point.x, last_point.y};
        if (action.kind == nw::toolset::GameplayPointerActionKind::world_click) {
            const SDL_Keymod mods = SDL_GetModState();
            const bool is_dm = state.live_play.session.role == nw::server::SimSessionRole::dm;
            const bool dm_teleport = is_dm && (mods & SDL_KMOD_CTRL) != 0;
            const bool hostile = is_dm
                ? (mods & SDL_KMOD_SHIFT) != 0
                : (mods & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL)) != 0;
            handle_live_play_world_click(renderer, state, point, live_rect, hostile, dm_teleport);
        } else if (action.kind == nw::toolset::GameplayPointerActionKind::look_drag_begin) {
            state.viewer_viewport_drag_mode = ClientViewportDragMode::look;
            (void)SDL_CaptureMouse(true);
            if (action.cursor) { system_interface.SetMouseCursor(action.cursor); }
        }
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }

    blur_focused_workbench_input(context,
        to_context_point(window, event.button.x, event.button.y));
    if (event.button.button == SDL_BUTTON_RIGHT
        && state.area_tile_editor.stroke.active) {
        cancel_area_tile_stroke(renderer, state);
        system_interface.SetMouseCursor("arrow");
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    if (event.button.button == SDL_BUTTON_RIGHT
        && state.managed_list_reorder.active()) {
        nw::toolset::clear_managed_list_reorder(
            state.managed_list_reorder, doc);
        system_interface.SetMouseCursor("arrow");
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    if (event.button.button == SDL_BUTTON_RIGHT
        && state.project_blueprint_drag.active()) {
        cancel_project_blueprint_drag(doc, state);
        state.browser.pressed_recent_index = -1;
        system_interface.SetMouseCursor("arrow");
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    if (state.project_blueprint_drag.active()
        && state.project_blueprint_drag.threshold_crossed) {
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    if (event.button.button == SDL_BUTTON_RIGHT
        && state.area_object_placement.active()) {
        cancel_area_object_placement(renderer, state);
        state.browser.pressed_recent_index = -1;
        system_interface.SetMouseCursor("arrow");
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    if (event.button.button == SDL_BUTTON_LEFT
        && state.area_object_placement.region_drawing) {
        const auto point = to_context_point(
            window, event.button.x, event.button.y);
        const auto viewport = active_workspace_viewer_viewport_request(
            doc, state, frame_width, frame_height);
        if (viewport
            && viewport->kind == WorkspaceViewerViewportKind::area
            && point_within_viewport(viewport->rect, point)) {
            if (event.button.clicks >= 2) {
                complete_area_region_placement(
                    renderer, state, point, *viewport);
            } else {
                accept_area_region_point(
                    renderer, state, point, *viewport);
            }
        }
        system_interface.SetMouseCursor(
            state.area_object_placement.region_drawing && !state.browser_placement_released
                ? "cross"
                : "arrow");
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    if (state.area_object_placement.active()
        && state.area_object_placement.threshold_crossed) {
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    if (event.button.button == SDL_BUTTON_LEFT
        || event.button.button == SDL_BUTTON_MIDDLE
        || event.button.button == SDL_BUTTON_RIGHT) {
        const auto point = to_context_point(window, event.button.x, event.button.y);
        if (command_palette_contains_point(
                palette_doc, state, point)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        auto* top_hit = context ? context->GetElementAtPoint(point) : nullptr;
        if (event.button.button == SDL_BUTTON_LEFT
            && !nw::toolset::combobox_contains_element(top_hit)) {
            const bool closed_smalls
                = close_active_smalls_selector(doc);
            const bool closed_details
                = state.workbench.object_details_combobox.is_active();
            if (closed_details) {
                close_object_details_combobox(doc, state);
            }
            const bool closed_spell
                = state.workbench.creature_view.creature_spell_combobox.is_active();
            if (closed_spell) {
                clear_creature_spell_filter(state);
                refresh_workspace_content(doc, state);
            }
            if (closed_smalls || closed_details || closed_spell) {
                context->Update();
                top_hit = context->GetElementAtPoint(point);
            }
        }
        if (!state.loading.module_dialog_open
            && top_hit && top_hit->GetId() == "item_preview_viewport"
            && state.workbench.item_preview.has_3d_preview()) {
            state.workbench.item_preview.dragging = true;
            state.viewer_viewport_last_point = point;
            system_interface.SetMouseCursor("grabbing");
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (auto viewer_viewport = active_workspace_viewer_viewport_request(doc, state, frame_width, frame_height);
            viewer_viewport
            && point_within_viewport(viewer_viewport->rect, point)
            && !viewport_mouse_hit_blocked(doc, top_hit, point, state)) {
            (void)close_active_smalls_selector(doc);
            if (state.workbench.appearance_view.appearance_selector_open) {
                close_appearance_selector(state);
                rebuild_active_appearances(
                    state, state.workbench.object_details.object);
                refresh_workspace_content(doc, state);
            }
            if (state.workbench.appearance_view.sound_resource_selector_open) {
                close_sound_resource_selector(state);
                refresh_workspace_content(doc, state);
            }
            state.viewer_viewport_focused = true;
            state.viewer_viewport_last_point = point;
            clear_rml_focus(context);
            if (viewer_viewport->kind
                    == WorkspaceViewerViewportKind::area
                && !synchronize_area_viewport_structure(
                    renderer, state, true)) {
                system_interface.SetMouseCursor("unavailable");
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            const auto world_route = client_world_pointer_route(event, window, context, palette_context,
                palette_doc, state, viewer_viewport->kind);
            if (world_route.native != nw::toolset::ClientNativeRecipient::editor
                && !(world_route.native == nw::toolset::ClientNativeRecipient::pc && world_route.sources.pointer)) {
                system_interface.SetMouseCursor("unavailable");
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            if (world_route.native == nw::toolset::ClientNativeRecipient::pc) {
                if (event.button.button == SDL_BUTTON_LEFT
                    && state.play_preview.placement_pending()) {
                    if (const auto ray
                        = nw::toolset::acquire_runtime_viewport_ray(renderer,
                            {point.x, point.y}, viewer_viewport->rect)) {
                        state.play_preview.pending_spawn_ray = *ray;
                    } else {
                        state.play_preview.placement_diagnostic
                            = "Navigation ray could not be constructed";
                        system_interface.SetMouseCursor("cross");
                        append_output(state, "warn",
                            state.play_preview.placement_diagnostic);
                    }
                } else {
                    glm::vec2 last_point{state.viewer_viewport_last_point.x, state.viewer_viewport_last_point.y};
                    const auto action = nw::toolset::handle_gameplay_pointer_down(
                        state.runtime_input, state.viewer_viewport_pointer_owner, world_route,
                        event.button.button, {point.x, point.y}, last_point);
                    state.viewer_viewport_last_point = {last_point.x, last_point.y};
                    if (action.kind == nw::toolset::GameplayPointerActionKind::world_click) {
                        nw::toolset::apply_play_preview_pointer_action(renderer, state.play_preview,
                            state.runtime_input, {point.x, point.y}, viewer_viewport->rect);
                    } else if (action.kind == nw::toolset::GameplayPointerActionKind::look_drag_begin) {
                        state.viewer_viewport_drag_mode = ClientViewportDragMode::look;
                        (void)SDL_CaptureMouse(true);
                        if (action.cursor) { system_interface.SetMouseCursor(action.cursor); }
                    }
                }
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            if (handle_area_tile_pointer_down(
                    renderer, system_interface, doc, state,
                    point, *viewer_viewport,
                    event.button.button)) {
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            const bool preview_orbit_drag = viewer_viewport->kind == WorkspaceViewerViewportKind::preview
                && event.button.button == SDL_BUTTON_LEFT;
            if (viewer_viewport->kind
                    == WorkspaceViewerViewportKind::area
                && event.button.button == SDL_BUTTON_LEFT
                && shift_only(SDL_GetModState())
                && add_encounter_spawn_point(
                    renderer, state, point, *viewer_viewport)) {
                system_interface.SetMouseCursor("arrow");
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            if (viewer_viewport->kind == WorkspaceViewerViewportKind::area
                && state.area_workspace_surface
                    == AreaWorkspaceSurface::objects
                && event.button.button == SDL_BUTTON_LEFT) {
                const bool control_pressed = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
                state.workbench.inventory_item_parents.clear();
                state.workbench.inventory_item_area = nw::ObjectHandle{};
                renderer.select_viewer_area_object(
                    point.x,
                    point.y,
                    viewer_viewport->rect,
                    control_pressed
                        ? ClientAreaSelectionTarget::tile
                        : ClientAreaSelectionTarget::object);
                if (begin_area_object_drag(renderer, state, point, *viewer_viewport)) {
                    system_interface.SetMouseCursor("arrow");
                }
            }
            if (preview_orbit_drag || event.button.button == SDL_BUTTON_RIGHT || event.button.button == SDL_BUTTON_MIDDLE) {
                if (!state.area_object_drag.awaiting_authority) { cancel_area_object_drag(renderer, state); }
                state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::editor;
                state.viewer_viewport_drag_mode = event.button.button == SDL_BUTTON_MIDDLE
                    ? ClientViewportDragMode::pan
                    : ClientViewportDragMode::look;
                system_interface.SetMouseCursor("grabbing");
            }
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (event.button.button == SDL_BUTTON_LEFT) {
            state.viewer_viewport_focused = false;
        }
    }
    if (event.button.button == SDL_BUTTON_LEFT) {
        if (begin_bottom_dock_resize(context, window, doc, state, event.button)) {
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (begin_left_dock_resize(context, window, doc, state, event.button)) {
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (begin_right_dock_resize(context, window, doc, state, event.button)) {
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }

        state.browser.pressed_recent_index = -1;
        const auto point = to_context_point(window, event.button.x, event.button.y);
        if (const auto offset = output_text_offset_at_point(
                context, doc, state, point)) {
            if (auto* output = find_el(doc, "output_list")) {
                output->Focus();
            }
            state.shell_view.output_selection.anchor = *offset;
            state.shell_view.output_selection.focus = *offset;
            state.shell_view.output_selection.dragging = true;
            state.shell.output_dirty = true;
            state.viewer_viewport_focused = false;
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (state.shell_view.output_selection.active()) {
            state.shell_view.output_selection.clear();
            state.shell.output_dirty = true;
        }
        auto* top_hit = context ? context->GetElementAtPoint(point) : nullptr;
        if (nw::toolset::begin_workspace_tab_drag(doc, state.workspace_view, top_hit, point)) {
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (!state.project_blueprint_drag.active()
            && nw::toolset::begin_managed_list_reorder(
                state.managed_list_reorder, top_hit,
                nw::toolset::ui_v1_host(), point.x, point.y)) {
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (!recent_list_hit_blocked(doc, top_hit, point, state)) {
            if (auto* recent_item = recent_item_at_point(doc, point)) {
                const auto key = nw::toolset::client_row_key(recent_item);
                state.browser.pressed_recent_index = key.value_or(-1);
                if (key) {
                    const size_t index = static_cast<size_t>(
                        std::max(state.browser.pressed_recent_index, 0));
                    if (state.shell.showing_project_tree
                        && !state.play_preview.selecting_actor
                        && state.browser.pressed_recent_index >= 0
                        && index < state.browser.project_rows.size()) {
                        const auto& row = state.browser.project_rows[index].node;
                        if (!row.is_container()) {
                            const auto resource = nw::Resource::from_path(
                                row.relative_path, false);
                            const bool armed = arm_project_blueprint_drag(
                                state, resource, row.path, point);
                            if (!armed) {
                                arm_area_object_placement(
                                    renderer, state, resource, point);
                            }
                        }
                    }
                }
            }
        }
    }
    return ClientEventFlow::finish;

    return ClientEventFlow::finish;
}

ClientEventFlow process_client_pointer_motion(SDL_Event& event, ClientInputDispatchState& dispatch, ClientApplicationSurfaces& surfaces, ClientRenderer& renderer, ClientApplicationState& state)
{
    auto* window = surfaces.window;
    auto* context = surfaces.context;
    auto* palette_context = surfaces.palette_context;
    auto* doc = surfaces.doc;
    auto* palette_doc = surfaces.palette_doc;
    auto& system_interface = *surfaces.system_interface;
    const int frame_width = surfaces.frame_width;
    const int frame_height = surfaces.frame_height;
    if (state.mode == ClientMode::launcher) {
        (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
            nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    if (state.mode == ClientMode::live_play) {
        if (update_bottom_dock_resize(doc, state, window, event.motion)
            || update_left_dock_resize(doc, state, window, event.motion)) {
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        const auto point = to_context_point(window, event.motion.x, event.motion.y);
        if (state.live_play.lmb_ground_held) {
            state.live_play.lmb_hold_cursor_point = glm::vec2{point.x, point.y};
        }
        if (command_palette_contains_point(palette_doc, state, point)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (state.viewer_viewport_pointer_owner == nw::toolset::ClientPointerOwner::pc) {
            const auto world_route = client_world_pointer_route(event, window, context, palette_context,
                palette_doc, state, WorkspaceViewerViewportKind::area);
            glm::vec2 last_point{state.viewer_viewport_last_point.x, state.viewer_viewport_last_point.y};
            const auto action = nw::toolset::handle_gameplay_pointer_motion(
                state.runtime_input, state.viewer_viewport_pointer_owner, world_route,
                {point.x, point.y}, last_point);
            state.viewer_viewport_last_point = {last_point.x, last_point.y};
            if (action.kind == nw::toolset::GameplayPointerActionKind::drag_cancelled) {
                (void)SDL_CaptureMouse(false);
            }
            if (action.cursor) { system_interface.SetMouseCursor(action.cursor); }
        } else if (state.shell.bottom_dock_visible() && point_within_element(doc, "bottom_dock", point)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
                nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
        } else if (live_dm_left_dock_visible(state) && point_within_element(doc, "panel", point)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
                nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
            set_recent_hover(doc, state, parse_sidebar_row_index(nw::toolset::recent_item_at_point(doc, point)));
        } else {
            if (live_dm_left_dock_visible(state)) {
                set_recent_hover(doc, state, -1);
            }
            if (nw::toolset::live_play_hud_contains_point(state.live_play_hud, point)) {
                (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                    nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
            }
        }
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    auto* focused = context ? context->GetFocusElement() : nullptr;
    if (state.workbench.inventory_view.drag_source
        || (focused && focused->IsPseudoClassSet("active") && focused->IsClassSet("inventory_draggable"))) {
        // Keep the source context's hover current even over a native viewport.
        // The active press covers the first movement before RmlUi emits dragstart.
        (void)forward_client_input(dispatch, ClientRmlRecipient::toolset,
            ClientRmlForwardPhase::after_native, context, window, event);
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    {
        if (update_bottom_dock_resize(doc, state, window, event.motion)) {
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (update_left_dock_resize(doc, state, window, event.motion)) {
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (update_right_dock_resize(doc, state, window, event.motion)) {
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }

        const auto point = to_context_point(window, event.motion.x, event.motion.y);
        if (state.workbench.item_preview.dragging) {
            const auto previous = state.viewer_viewport_last_point;
            state.viewer_viewport_last_point = point;
            if ((event.motion.state & (SDL_BUTTON_LMASK | SDL_BUTTON_MMASK | SDL_BUTTON_RMASK)) != 0) {
                renderer.drag_item_preview(point.x - previous.x, point.y - previous.y);
            } else {
                state.workbench.item_preview.dragging = false;
                system_interface.SetMouseCursor("arrow");
            }
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        auto* top_hit = context ? context->GetElementAtPoint(point) : nullptr;
        sync_object_variable_warning_tooltip(doc, state, top_hit, point,
            frame_width, frame_height);
        if (state.shell_view.output_selection.dragging) {
            if (const auto offset = output_text_offset_at_point(
                    context, doc, state, point);
                offset && state.shell_view.output_selection.focus != *offset) {
                state.shell_view.output_selection.focus = *offset;
                state.shell.output_dirty = true;
            }
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (command_palette_contains_point(
                palette_doc, state, point)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (nw::toolset::update_managed_list_reorder(
                state.managed_list_reorder, doc,
                nw::toolset::ui_v1_host(), state.workbench.managed_lists,
                point.x, point.y, kWorkspaceTabDragThresholdPx,
                kManagedListAutoScrollEdgePx,
                kManagedListAutoScrollStepPx)) {
            const auto& gesture = state.managed_list_reorder;
            const char* cursor = "arrow";
            if (gesture.dragging) {
                cursor = nw::toolset::managed_list_reorder_destination(
                             gesture)
                    ? "grabbing"
                    : "unavailable";
            }
            system_interface.SetMouseCursor(cursor);
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (state.project_blueprint_drag.active()) {
            if (update_project_blueprint_drag(context, doc, state, point)) {
                const char* cursor = state.project_blueprint_drag.phase
                        == ProjectBlueprintDragPhase::target_valid
                    ? "cross"
                    : "unavailable";
                system_interface.SetMouseCursor(cursor);
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
        }
        if (state.area_object_placement.active()) {
            const auto viewport = active_workspace_viewer_viewport_request(
                doc, state, frame_width, frame_height);
            if (update_area_object_placement(renderer, state, point, viewport)) {
                const char* cursor = "unavailable";
                if (!state.area_object_placement.active()) {
                    cursor = "arrow";
                } else if (state.area_object_placement.phase == AreaObjectPlacementPhase::ghost_valid) {
                    cursor = "cross";
                }
                system_interface.SetMouseCursor(cursor);
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
        }
        if (state.viewer_viewport_pointer_owner == nw::toolset::ClientPointerOwner::pc) {
            if (auto viewer_viewport = active_workspace_viewer_viewport_request(doc, state, frame_width, frame_height)) {
                const auto world_route = client_world_pointer_route(event, window, context, palette_context,
                    palette_doc, state, viewer_viewport->kind);
                glm::vec2 last_point{state.viewer_viewport_last_point.x, state.viewer_viewport_last_point.y};
                const auto action = nw::toolset::handle_gameplay_pointer_motion(
                    state.runtime_input, state.viewer_viewport_pointer_owner, world_route,
                    {point.x, point.y}, last_point);
                state.viewer_viewport_last_point = {last_point.x, last_point.y};
                if (action.kind == nw::toolset::GameplayPointerActionKind::drag_cancelled) {
                    (void)SDL_CaptureMouse(false);
                }
                if (action.cursor) { system_interface.SetMouseCursor(action.cursor); }
            } else {
                state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
                (void)SDL_CaptureMouse(false);
                nw::toolset::discard_runtime_pointer_input(state.runtime_input);
                system_interface.SetMouseCursor("arrow");
            }
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (state.viewer_viewport_pointer_owner != nw::toolset::ClientPointerOwner::none) {
            const float dx = point.x - state.viewer_viewport_last_point.x;
            const float dy = point.y - state.viewer_viewport_last_point.y;
            state.viewer_viewport_last_point = point;
            if (auto viewer_viewport = active_workspace_viewer_viewport_request(doc, state, frame_width, frame_height)) {
                const auto world_route = client_world_pointer_route(event, window, context, palette_context,
                    palette_doc, state, viewer_viewport->kind);
                if (world_route.native == nw::toolset::ClientNativeRecipient::editor) {
                    renderer.drag_viewer_viewport(
                        state.viewer_viewport_drag_mode, dx, dy,
                        viewer_viewport->rect);
                    if (state.area_workspace_surface
                        == AreaWorkspaceSurface::tiles) {
                        state.area_tile_editor.pending_cursor_point = point;
                        state.area_tile_editor.cursor_update_pending = true;
                    }
                } else {
                    state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
                }
                system_interface.SetMouseCursor(state.viewer_viewport_pointer_owner != nw::toolset::ClientPointerOwner::none ? "grabbing" : "arrow");
            } else {
                state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
                system_interface.SetMouseCursor("arrow");
            }
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (state.area_object_drag.active) {
            if (auto viewer_viewport = active_workspace_viewer_viewport_request(
                    doc, state, frame_width, frame_height)) {
                update_area_object_drag(renderer, state, point, *viewer_viewport);
                system_interface.SetMouseCursor(!state.area_object_drag.pointer.dragging ? "arrow"
                        : state.area_object_drag.valid                                   ? "grabbing"
                                                                                         : "unavailable");
            } else {
                cancel_area_object_drag(renderer, state);
                system_interface.SetMouseCursor("arrow");
            }
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }

        if (state.area_workspace_surface
            == AreaWorkspaceSurface::tiles) {
            if (state.browser_tile_preview) {
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            const auto viewer_viewport
                = active_workspace_viewer_viewport_request(
                    doc, state, frame_width, frame_height);
            if (viewer_viewport
                && viewer_viewport->kind
                    == WorkspaceViewerViewportKind::area
                && point_within_viewport(
                    viewer_viewport->rect, point)
                && !viewport_mouse_hit_blocked(
                    doc, top_hit, point, state)) {
                state.area_tile_editor.pending_cursor_point = point;
                const bool tile_shift
                    = area_tile_pointer_modifier(SDL_GetModState())
                    == nw::toolset::AreaTilePointerModifier::select;
                state.area_tile_editor.cursor_update_pending
                    = true;
                system_interface.SetMouseCursor(
                    tile_shift ? "pointer" : "cross");
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            state.area_tile_editor.cursor_update_pending = false;
            if (state.area_tile_editor.stroke.active) {
                state.area_tile_editor.stroke.has_last_target = false;
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            if (state.area_tile_editor.cursor_target_index != UINT32_MAX
                || !state.area_tile_editor.preview_rows.empty()) {
                state.area_tile_editor.cursor_target_index = UINT32_MAX;
                state.area_tile_editor.cursor_crosser_edge.reset();
                state.area_tile_editor.preview_rows.clear();
                (void)renderer.update_viewer_area_tile_preview(
                    active_workspace_area(state), {});
            }
        }

        if (state.play_preview.session.active()
            || state.play_preview.placement_pending()) {
            const auto viewer_viewport
                = active_workspace_viewer_viewport_request(
                    doc, state, frame_width, frame_height);
            if (viewer_viewport
                && viewer_viewport->kind
                    == WorkspaceViewerViewportKind::area
                && point_within_viewport(viewer_viewport->rect, point)
                && !viewport_mouse_hit_blocked(
                    doc, top_hit, point, state)) {
                // Active preview resolves hover/cursor once per frame after
                // camera movement, rather than once per raw mouse event.
                if (state.play_preview.placement_pending()) { system_interface.SetMouseCursor("cross"); }
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
        }

        auto tab_drag = nw::toolset::update_workspace_tab_drag(doc, state.workspace_view, state.workspace, point);
        if (tab_drag.handled) {
            system_interface.SetMouseCursor("grabbing");
            if (tab_drag.command) {
                const auto result = state.backend.execute_command(std::move(*tab_drag.command),
                    command_context(state, nw::toolset::CommandSource::widget));
                if (result.ok()) { refresh_workspace_view(doc, state); }
            }
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }

        auto* list = find_el(doc, "recent_list");
        auto* search = find_el(doc, "recent_search");
        int hovered = -1;
        if (!recent_list_hit_blocked(doc, top_hit, point, state)
            && list && list->IsVisible(true)
            && (!search || !search->IsVisible(true)
                || !search->IsPointWithinElement(point))
            && list->IsPointWithinElement(point)) {
            if (auto* recent_item = find_recent_item_at(list, point)) {
                hovered = nw::toolset::client_row_key(recent_item).value_or(-1);
            }
        }
        set_recent_hover(doc, state, hovered);
        return ClientEventFlow::finish;
    }

    return ClientEventFlow::finish;
}

ClientEventFlow process_client_pointer_wheel(SDL_Event& event, ClientInputDispatchState& dispatch, ClientApplicationSurfaces& surfaces, ClientRenderer& renderer, ClientApplicationState& state)
{
    auto* window = surfaces.window;
    auto* context = surfaces.context;
    auto* palette_context = surfaces.palette_context;
    auto* doc = surfaces.doc;
    auto* palette_doc = surfaces.palette_doc;
    const int frame_width = surfaces.frame_width;
    const int frame_height = surfaces.frame_height;
    if (state.mode == ClientMode::launcher) {
        (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
            nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    if (state.mode == ClientMode::live_play) {
        const auto point = to_context_point(window, event.wheel.mouse_x, event.wheel.mouse_y);
        if (command_palette_contains_point(palette_doc, state, point)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
        } else if (state.shell.bottom_dock_visible() && point_within_element(doc, "bottom_dock", point)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
                nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
            if (state.shell.output_panel_visible()) {
                observe_output_scroll(doc, state);
            }
        } else if (live_dm_left_dock_visible(state) && point_within_element(doc, "panel", point)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
                nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
            (void)render_sidebar_area_window(doc, state, false);
        } else if (nw::toolset::live_play_hud_contains_point(state.live_play_hud, point)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
        } else if (event.wheel.y != 0.0f) {
            const auto world_route = client_world_pointer_route(event, window, context, palette_context,
                palette_doc, state, WorkspaceViewerViewportKind::area);
            (void)nw::toolset::handle_gameplay_pointer_wheel(
                state.runtime_input, world_route, event.wheel.y);
        }
        dispatch.native_handled = true;
        return ClientEventFlow::finish;
    }
    {
        if (state.project_blueprint_drag.active()
            && state.project_blueprint_drag.threshold_crossed) {
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (state.area_object_placement.active()
            && state.area_object_placement.threshold_crossed) {
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        const auto point = to_context_point(window, event.wheel.mouse_x, event.wheel.mouse_y);
        if (command_palette_contains_point(
                palette_doc, state, point)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        auto* wheel_hit = context
            ? context->GetElementAtPoint(point)
            : nullptr;
        if (!state.loading.module_dialog_open
            && wheel_hit && wheel_hit->GetId() == "item_preview_viewport") {
            renderer.zoom_item_preview(event.wheel.y);
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (nw::toolset::combobox_popup_contains_element(
                wheel_hit)) {
            // RmlUi scrolls the open popup. Focused-field cycling is
            // only the closed combobox path.
            return ClientEventFlow::finish;
        }
        if (event.wheel.y != 0.0f) {
            const SDL_Keymod modifiers = SDL_GetModState();
            auto* focused_managed_list = find_ancestor_with_class(
                context->GetFocusElement(), "managed_list_cycle");
            const bool managed_list_cycle_focused
                = !state.shell.command_palette_visible
                && !state.loading.module_dialog_open
                && !state.viewer_viewport_focused
                && focused_managed_list
                && !(modifiers
                    & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI
                        | SDL_KMOD_SHIFT));
            if (managed_list_cycle_focused
                && cycle_managed_list(doc, state,
                    focused_managed_list,
                    event.wheel.y > 0.0f ? -1 : 1)) {
                state.viewer_viewport_focused = false;
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
            if (auto viewer_viewport = active_workspace_viewer_viewport_request(doc, state, frame_width, frame_height);
                viewer_viewport && point_within_viewport(viewer_viewport->rect, point)) {
                const auto world_route = client_world_pointer_route(event, window, context, palette_context,
                    palette_doc, state, viewer_viewport->kind);
                if (world_route.native == nw::toolset::ClientNativeRecipient::pc) {
                    if (state.play_preview.session.active()) {
                        (void)nw::toolset::handle_gameplay_pointer_wheel(
                            state.runtime_input, world_route, event.wheel.y);
                    }
                    dispatch.native_handled = true;
                    return ClientEventFlow::finish;
                }
                if (world_route.native != nw::toolset::ClientNativeRecipient::editor) {
                    dispatch.native_handled = true;
                    return ClientEventFlow::finish;
                }
                auto object = renderer.active_viewer_object();
#ifdef ROLLNW_WITH_SERVER
                if (state.backend.server_workspace()) {
                    if (auto* viewer = renderer.browser_viewer_session()) { object = viewer->active_object(); }
                }
#endif
                const auto debug_subindex = renderer.active_viewer_area_debug_subindex(object);
                const std::array wheel_inputs{nw::toolset::EditorWheelInput{
                    .recipient = world_route.native,
                    .viewport = viewer_viewport->kind == WorkspaceViewerViewportKind::area ? nw::toolset::EditorViewportKind::area : nw::toolset::EditorViewportKind::preview,
                    .object_type = object.type,
                    .modifiers = modifiers,
                    .amount = event.wheel.y,
                    .text_focused = focused_text_input(context),
                    .debug_subindex = debug_subindex}};
                std::array<nw::toolset::EditorWheelAction, 1> wheel_actions{};
                (void)nw::toolset::resolve_editor_wheel_actions(wheel_inputs, wheel_actions);
                if (state.area_object_drag.active) { cancel_area_object_drag(renderer, state); }
                const auto& action = wheel_actions[0];
                if (action.kind == nw::toolset::EditorWheelActionKind::camera_zoom) {
                    renderer.zoom_viewer_viewport(action.amount, viewer_viewport->rect);
                    if (state.area_workspace_surface == AreaWorkspaceSurface::tiles) {
                        state.area_tile_editor.pending_cursor_point = point;
                        state.area_tile_editor.cursor_update_pending = true;
                    }
                } else if (!apply_browser_object_wheel_action(renderer, state, action)) {
                    if (!state.workbench.inventory_item_parents.empty()) {
                        state.workbench.inventory_item_parents.clear();
                        state.workbench.inventory_item_area = nw::ObjectHandle{};
                        state.smalls.publish_active_object(object);
                    }
                    if (auto result = nw::toolset::apply_area_object_wheel_action(action, state.backend,
                            command_context(state, nw::toolset::CommandSource::renderer), object,
                            renderer.area_viewer_object(), debug_subindex)) {
                        if (action.kind == nw::toolset::EditorWheelActionKind::sound_radius
                            || object.type == nw::ObjectType::encounter) {
                            append_command_result(state, *result);
                        } else {
                            nw::toolset::sync_area_object_after_command(renderer, state.shell, *result, state.smalls.active_object());
                        }
                    }
                }
                dispatch.native_handled = true;
                return ClientEventFlow::finish;
            }
        }
        if (point_within_element(doc, "workspace_tabs", point)) {
            const float delta = event.wheel.x != 0.0f ? event.wheel.x : -event.wheel.y;
            if (auto* tabs = find_el(doc, "workspace_tabs")) {
                state.workspace_view.workspace_tab_scroll_x = tabs->GetScrollLeft();
            }
            state.workspace_view.workspace_tab_scroll_x += delta * kTabScrollStepPx;
            apply_workspace_tab_scroll(doc, state);
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        if (point_within_element(doc, "object_workbench_tabs", point)) {
            const float delta = event.wheel.x != 0.0f ? event.wheel.x : -event.wheel.y;
            if (auto* tabs = find_el(doc, "object_workbench_tabs")) {
                state.workbench.object_workbench_tab_scroll_x = tabs->GetScrollLeft();
            }
            state.workbench.object_workbench_tab_scroll_x += delta * kTabScrollStepPx;
            apply_object_workbench_tab_scroll(doc, state);
            dispatch.native_handled = true;
            return ClientEventFlow::finish;
        }
        return ClientEventFlow::finish;
    }

    return ClientEventFlow::finish;
}

} // namespace nw::toolset::client_application_detail
