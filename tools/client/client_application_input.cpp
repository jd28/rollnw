#include "client_application_input.hpp"
#include "client_application_commands.hpp"
#include "client_application_editor.hpp"
#include "client_application_keys.hpp"
#include "client_application_pointer.hpp"
#include "client_application_release.hpp"
#include "client_application_shell.hpp"
#include "client_application_workbench.hpp"
#include "client_application_workspace.hpp"
#include "client_preferences.hpp"
#include "client_runtime.hpp"
#include "gameplay_input.hpp"
#include "play_preview_inventory.hpp"
#include "runtime_input.hpp"
#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <utility>

namespace nw::toolset::client_application_detail {
nw::toolset::ClientInputOwnership client_input_ownership(const ClientApplicationState& state)
{
    using namespace nw::toolset;
    if (state.mode == ClientMode::live_play) {
        const bool world_available = state.live_play.session.phase == LiveSessionPhase::ready
            && state.live_play.scene_installed;
        const bool conversation_blocking = !state.live_play.hud.history.empty()
            || (state.live_play.hud.conversation_visible && state.live_play.hud.can_select_reply);
        const ClientControlRole live_role = state.live_play.session.role == server::SimSessionRole::dm
            ? ClientControlRole::dm
            : ClientControlRole::player;
        return {
            .map = client_input_map(live_role, false),
            .pointer_owner = state.viewer_viewport_pointer_owner,
            .world_available = world_available,
            .command_modal = false,
            .world_input_blocked = conversation_blocking || state.live_play.hud.defeated,
        };
    }
    const bool preview = state.play_preview.session.active() || state.play_preview.placement_pending();
    const auto map = client_input_map(ClientControlRole::editor, preview);
    const bool ui_pointer_gesture = state.shell_view.bottom_dock_resizing || state.shell_view.left_dock_resizing || state.shell_view.right_dock_resizing
        || state.shell_view.output_selection.dragging || state.workspace_view.workspace_tab_dragging
        || state.managed_list_reorder.active() || state.project_blueprint_drag.active();
    return {
        .map = map,
        .pointer_owner = state.viewer_viewport_pointer_owner != ClientPointerOwner::none ? state.viewer_viewport_pointer_owner
            : ui_pointer_gesture                                                         ? ClientPointerOwner::toolset
                                                                                         : ClientPointerOwner::none,
        .world_available = preview && state.workspace.active_tab_id() == state.play_preview.tab_id
            && state.backend.module_generation() == state.play_preview.module_generation
            && nw::kernel::objects().valid(state.play_preview.area)
            && (state.play_preview.placement_pending() || nw::kernel::objects().valid(state.play_preview.session.actor())),
        .command_modal = project_load_overlay_active(state) || state.command_view.command_form.has_value() || state.backend.blueprint_operation_active()
            || state.backend.blueprint_publication_pending(),
        .world_input_blocked = state.loading.module_dialog_open || state.loading.project_load.active(),
    };
}

nw::toolset::ClientInputRoute client_world_pointer_route(const SDL_Event& event, SDL_Window* window,
    Rml::Context* context, Rml::Context* palette_context, Rml::ElementDocument* palette_doc,
    const ClientApplicationState& state, WorkspaceViewerViewportKind viewport)
{
    auto ownership = client_input_ownership(state);
    ownership.world_available = ownership.world_available && viewport == WorkspaceViewerViewportKind::area;
    return nw::toolset::resolve_client_event_input_route(event, window, context, palette_context, palette_doc,
        state.command_view.command_overlay_document, ownership);
}

nw::toolset::ClientUiActionOwner client_ui_action_owner(const ClientApplicationState& state)
{
    using namespace nw::toolset;
    const auto displayed = state.workbench.object_details.object;
    const auto script = state.smalls.active_object();
    const auto area = state.smalls.active_area();
    const bool running = state.play_preview.session.active();
    const bool placing = state.play_preview.placement_pending();
    return capture_client_ui_action_owner(state.workspace, {
                                                               .displayed_object = displayed,
                                                               .script_object = script,
                                                               .script_area = area,
                                                               .module_generation = state.backend.module_generation(),
                                                               .resource_generation = nw::kernel::resman().generation(),
                                                               .map = client_input_map(ClientControlRole::editor, running || placing),
                                                               .surface = state.workbench.object_workbench_surface,
                                                               .preview = running ? ClientPreviewPhase::running : placing ? ClientPreviewPhase::placing_actor
                                                                   : state.play_preview.selecting_actor                   ? ClientPreviewPhase::selecting_actor
                                                                                                                          : ClientPreviewPhase::inactive,
                                                               .area_surface = static_cast<uint8_t>(state.area_workspace_surface),
                                                               .live_objects = static_cast<uint8_t>((nw::kernel::objects().valid(displayed) ? 1 : 0) | (nw::kernel::objects().valid(script) ? 2 : 0) | (nw::kernel::objects().valid(area) ? 4 : 0)),
                                                               .command_modal = project_load_overlay_active(state) || state.command_view.command_form.has_value() || state.command_view.command_palette_ui_visible || state.backend.blueprint_operation_active() || state.backend.blueprint_publication_pending(),
                                                               .world_blocked = state.loading.module_dialog_open || state.loading.project_load.active(),
                                                           });
}

Rml::Element* find_el(Rml::ElementDocument* doc, const char* id)
{
    return doc ? doc->GetElementById(id) : nullptr;
}

Rml::Element* find_ancestor_with_class(Rml::Element* element, std::string_view class_name)
{
    for (auto* cursor = element; cursor; cursor = cursor->GetParentNode()) {
        if (cursor->IsClassSet(class_name.data())) {
            return cursor;
        }
    }
    return nullptr;
}

Rml::Element* find_ancestor_with_id(Rml::Element* element, std::string_view id)
{
    for (auto* cursor = element; cursor; cursor = cursor->GetParentNode()) {
        if (cursor->GetId() == id) {
            return cursor;
        }
    }
    return nullptr;
}

bool point_within_viewport(ClientViewportRect rect, Rml::Vector2f point)
{
    return rect.contains_point(point.x, point.y);
}

bool shift_only(SDL_Keymod modifiers) noexcept
{
    return (modifiers & SDL_KMOD_SHIFT) != 0
        && (modifiers & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) == 0;
}

nw::toolset::AreaTilePointerModifier area_tile_pointer_modifier(
    SDL_Keymod modifiers) noexcept
{
    if ((modifiers & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) != 0) {
        return nw::toolset::AreaTilePointerModifier::blocked;
    }
    return (modifiers & SDL_KMOD_SHIFT) != 0
        ? nw::toolset::AreaTilePointerModifier::select
        : nw::toolset::AreaTilePointerModifier::none;
}

nw::toolset::AreaTilePointerButton area_tile_pointer_button(
    uint8_t button) noexcept
{
    if (button == SDL_BUTTON_LEFT) {
        return nw::toolset::AreaTilePointerButton::primary;
    }
    if (button == SDL_BUTTON_RIGHT) {
        return nw::toolset::AreaTilePointerButton::secondary;
    }
    return nw::toolset::AreaTilePointerButton::other;
}

bool command_palette_contains_point(
    Rml::ElementDocument* palette_doc, const ClientApplicationState& state, Rml::Vector2f point)
{
    return state.shell.command_palette_visible
        && point_within_element(palette_doc, "command_palette", point);
}

void clear_rml_focus(Rml::Context* context)
{
    if (auto* focus = context ? context->GetFocusElement() : nullptr) {
        focus->Blur();
    }
}

void focus_workspace_viewport(Rml::ElementDocument* doc, ClientApplicationState& state)
{
    clear_rml_focus(doc ? doc->GetContext() : nullptr);
    state.viewer_viewport_focused = true;
    if (state.command_view.command_palette_restore_captured) {
        state.command_view.command_palette_restore_focus_id.clear();
        state.command_view.command_palette_restore_viewport_focus = true;
    }
}

bool viewport_mouse_hit_blocked(Rml::ElementDocument* doc, Rml::Element* top_hit, Rml::Vector2f point, const ClientApplicationState& state)
{
    if (state.shell.bottom_dock_visible() && point_within_element(doc, "bottom_dock", point)) {
        return true;
    }
    if (state.loading.module_dialog_open) {
        return true;
    }

    if (!top_hit) {
        return false;
    }

    return !find_ancestor_with_id(top_hit, "workspace_viewer_viewport");
}

bool recent_list_hit_blocked(Rml::ElementDocument* doc, Rml::Element* top_hit, Rml::Vector2f point, const ClientApplicationState& state)
{
    if (!doc) {
        return true;
    }

    if (find_ancestor_with_id(top_hit, "recent_list") || find_ancestor_with_id(top_hit, "panel")) {
        return false;
    }

    if (state.shell.bottom_dock_visible() && point_within_element(doc, "bottom_dock", point)) {
        return true;
    }

    return false;
}

std::string get_input_value(Rml::ElementDocument* doc, const char* id)
{
    if (!doc) {
        return {};
    }
    if (auto* input = doc->GetElementById(id)) {
        if (auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(input)) {
            return control->GetValue();
        }
        return input->GetAttribute<Rml::String>("value", "");
    }
    return {};
}

void set_input_value(Rml::ElementDocument* doc, const char* id, std::string_view value)
{
    if (!doc) {
        return;
    }
    if (auto* input = doc->GetElementById(id)) {
        if (auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(input)) {
            control->SetValue(Rml::String(value));
            return;
        }
        input->SetAttribute("value", Rml::String(value));
    }
}

bool live_dm_left_dock_visible(const ClientApplicationState& state) noexcept
{
    return state.mode == ClientMode::live_play
        && state.live_play.session.role == nw::server::SimSessionRole::dm
        && state.shell.left_dock_visible();
}

ClientViewportRect live_play_viewport_rect(
    const ClientApplicationSurfaces& surfaces, const ClientApplicationState& state)
{
    int left_px = 0;
    int bottom_px = 0;
    const float dp_ratio = surfaces.doc
        ? Rml::ElementUtilities::GetDensityIndependentPixelRatio(surfaces.doc)
        : 1.0f;
    if (live_dm_left_dock_visible(state) && surfaces.doc) {
        const int left_dp = state.shell.docks.pane(nw::toolset::DockRegion::left).size_px;
        left_px = std::clamp(
            static_cast<int>(std::lround(static_cast<float>(left_dp) * dp_ratio)),
            0, std::max(0, surfaces.frame_width - 1));
    }
    if (state.shell.bottom_dock_visible() && surfaces.doc) {
        const int bottom_dp = state.shell.docks.pane(nw::toolset::DockRegion::bottom).size_px;
        bottom_px = std::clamp(
            static_cast<int>(std::lround(static_cast<float>(bottom_dp) * dp_ratio)),
            0, std::max(0, surfaces.frame_height - 1));
    }
    return ClientViewportRect{
        left_px,
        0,
        static_cast<uint32_t>(std::max(1, surfaces.frame_width - left_px)),
        static_cast<uint32_t>(std::max(1, surfaces.frame_height - bottom_px)),
    };
}

void sync_live_dm_left_dock(Rml::ElementDocument* doc, ClientApplicationState& state, bool force)
{
    if (!doc || state.mode != ClientMode::live_play) {
        return;
    }
    doc->SetClass("live_dm_dock_mode", true);
    const bool show_left = live_dm_left_dock_visible(state);
    const bool show_bottom = state.shell.bottom_dock_visible();
    if (!show_left && !show_bottom) {
        if (auto* panel = doc->GetElementById("panel")) {
            panel->SetProperty("display", "none");
        }
        refresh_bottom_dock_view(doc, state);
        if (doc->IsVisible()) {
            clear_rml_focus(doc->GetContext());
            doc->Hide();
        }
        return;
    }

    const bool newly_shown = !doc->IsVisible();
    if (newly_shown) {
        doc->Show();
    }
    refresh_bottom_dock_view(doc, state);

    if (!show_left) {
        if (auto* panel = doc->GetElementById("panel")) {
            panel->SetProperty("display", "none");
        }
        return;
    }

    state.shell.showing_areas = true;
    state.shell.showing_project_tree = false;

    if (auto* panel = doc->GetElementById("panel")) {
        const auto& left = state.shell.docks.pane(nw::toolset::DockRegion::left);
        const int bottom_dp = show_bottom
            ? state.shell.docks.pane(nw::toolset::DockRegion::bottom).size_px
            : 0;
        panel->SetClass("area_mode", true);
        panel->SetClass("project_mode", false);
        panel->SetProperty("display", "flex");
        panel->SetProperty("width", std::to_string(left.size_px) + "dp");
        panel->SetProperty("bottom", std::to_string(bottom_dp) + "dp");
    }
    if (auto* areas_title = doc->GetElementById("title_areas")) {
        areas_title->SetClass("visible", true);
    }
    if (auto* project_title = doc->GetElementById("title_project")) {
        project_title->SetClass("visible", false);
    }

    const std::string query = get_input_value(doc, "recent_search");
    const bool data_changed = force || newly_shown
        || query != state.live_dm_sidebar_query
        || state.live_dm_sidebar_revision != state.live_play.hud.dm_areas_revision;

    if (data_changed) {
        state.live_dm_sidebar_query = query;
        state.live_dm_sidebar_revision = state.live_play.hud.dm_areas_revision;

        std::string lower_query;
        lower_query.reserve(query.size());
        for (const char ch : query) {
            lower_query.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
        const auto matches_query = [&](std::string_view haystack) -> bool {
            if (lower_query.empty()) {
                return true;
            }
            if (haystack.size() < lower_query.size()) {
                return false;
            }
            for (size_t i = 0; i + lower_query.size() <= haystack.size(); ++i) {
                bool eq = true;
                for (size_t j = 0; j < lower_query.size(); ++j) {
                    if (static_cast<char>(std::tolower(static_cast<unsigned char>(haystack[i + j]))) != lower_query[j]) {
                        eq = false;
                        break;
                    }
                }
                if (eq) {
                    return true;
                }
            }
            return false;
        };

        state.browser.sidebar_areas.clear();
        state.live_dm_sidebar_area_slots.clear();
        state.browser.sidebar_areas.reserve(state.live_play.hud.dm_areas.size());
        state.live_dm_sidebar_area_slots.reserve(state.live_play.hud.dm_areas.size());
        int current_row_index = -1;
        for (const auto& area : state.live_play.hud.dm_areas) {
            if (!matches_query(area.area_name) && !matches_query(area.area_resref)) {
                continue;
            }
            if (area.is_current) {
                current_row_index = static_cast<int>(state.browser.sidebar_areas.size());
            }
            LoadedAreaEntry row;
            row.name = area.area_name.empty() ? area.area_resref : area.area_name;
            row.resref = area.area_resref;
            state.browser.sidebar_areas.push_back(std::move(row));
            state.live_dm_sidebar_area_slots.push_back(area.area_slot);
        }
        state.browser.selected_recent_index = current_row_index;
        (void)render_sidebar_area_window(doc, state, true);
    } else {
        (void)render_sidebar_area_window(doc, state, false);
    }
}

static void release_inventory_drag(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer,
    ClientApplicationState& state, Rml::Vector2f point)
{
    const auto input = client_input_ownership(state);
    if (!input.world_available || input.world_input_blocked || input.command_modal
        || quickbar_owns_pointer(state.play_preview, point)
        || point_within_element(state.play_preview.inventory_document, "preview_inventory", point)
        || point_within_element(state.play_preview.inventory_document, "preview_loot", point)) { return; }

    ClientViewportRect rect;
    if (state.mode == ClientMode::live_play) {
        if (live_play_hud_contains_point(state.live_play_hud, point)) { return; }
        rect = live_play_viewport_rect(surfaces, state);
    } else {
        const auto viewport = active_workspace_viewer_viewport_request(
            surfaces.doc, state, surfaces.frame_width, surfaces.frame_height);
        if (!viewport || viewport->kind != WorkspaceViewerViewportKind::area
            || viewport_mouse_hit_blocked(surfaces.doc, surfaces.context->GetElementAtPoint(point), point, state)) { return; }
        rect = viewport->rect;
    }
    if (!point_within_viewport(rect, point)) { return; }
    release_play_inventory_on_map(state.play_preview, point, renderer.viewer_area_surface_point(point.x, point.y, rect));
}

void poll_client_input(ClientApplicationSurfaces& surfaces, ClientRenderer& renderer, ClientApplicationState& state, ObjectWorkbenchChangeListener& object_workbench_change_listener, bool& running)
{
    auto* window = surfaces.window;
    auto* context = surfaces.context;
    auto* palette_context = surfaces.palette_context;
    auto* fps_context = surfaces.fps_context;
    auto* doc = surfaces.doc;
    auto* palette_doc = surfaces.palette_doc;
    auto& system_interface = *surfaces.system_interface;
    SDL_Event event;
    while (running && !state.quit_requested && SDL_PollEvent(&event)) {
        nw::toolset::ClientInputDispatchState dispatch;
        clear_inactive_object(state);
        if (state.project_blueprint_drag.active()
            && !project_blueprint_drag_context_matches(state)) {
            cancel_project_blueprint_drag(doc, state);
        }
        if (state.area_object_placement.active()
            && (state.workspace.active_tab_id() != state.area_object_placement.tab_id
                || (state.area_object_placement.object.type != nw::ObjectType::invalid
                    && renderer.area_viewer_object() != state.area_object_placement.area))) {
            cancel_area_object_placement(renderer, state);
        }
        // Server drags validate their retained subscription/scene in
        // update_area_object_drag; external handles never become local script
        // selections. Comparing them here cancels every server drag on the
        // first motion event, before its own validation can run.
        if (state.area_object_drag.active && !state.browser_drag_selection
            && state.smalls.active_object() != state.area_object_drag.before.owner) {
            cancel_area_object_drag(renderer, state);
        }
        if (state.loading.open_module_dialog_event != 0 && event.type == state.loading.open_module_dialog_event) {
            handle_open_module_dialog_result(surfaces, state, event);
            continue;
        }
        if (consume_terminal_toggle_text_input(state, event)) {
            continue;
        }

        if (!nw::toolset::valid_client_pointer_event(event)) {
            cancel_area_tile_stroke(renderer, state);
            cancel_area_object_drag(renderer, state);
            cancel_area_object_placement(renderer, state);
            cancel_project_blueprint_drag(doc, state);
            nw::toolset::clear_managed_list_reorder(state.managed_list_reorder, doc);
            clear_workspace_tab_drag(state);
            (void)end_bottom_dock_resize(state);
            (void)end_left_dock_resize(state);
            (void)end_right_dock_resize(state);
            if (state.viewer_viewport_pointer_owner == nw::toolset::ClientPointerOwner::pc) {
                nw::toolset::discard_runtime_pointer_input(state.runtime_input);
                nw::toolset::discard_runtime_touch_input(state.runtime_input);
            }
            state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
            state.shell_view.output_selection.dragging = false;
            state.workbench.item_preview.dragging = false;
            state.browser.pressed_recent_index = -1;
            nw::toolset::discard_runtime_pointer_input(state.runtime_input);
            cancel_inventory_workbench_drag(doc, state.workbench.inventory_view);
            nw::toolset::cancel_client_pointer_interactions(context, palette_context, event);
            system_interface.SetMouseCursor("arrow");
            continue;
        }

        if (state.workbench.color_picker) {
            if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                state.workbench.color_picker->draft.drag = ColorPicker::Drag::none;
            }
            if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_TAB) {
                // Keep keyboard edits in the popup, including when Apply is disabled.
                constexpr std::array controls{"color_hex", "color_r", "color_g", "color_b", "color_cancel", "color_apply", "color_original"};
                const bool reverse = (event.key.mod & SDL_KMOD_SHIFT) != 0;
                const auto focus = std::ranges::find_if(controls, [&](auto id) { return focused_element_has_id(context, id); });
                size_t index = focus == controls.end() ? (reverse ? 0 : controls.size() - 1) : size_t(focus - controls.begin());
                for (size_t i = 0; i < controls.size(); ++i) {
                    index = (index + (reverse ? controls.size() - 1 : 1)) % controls.size();
                    if (auto* control = doc->GetElementById(controls[index]); control && !control->HasAttribute("disabled")) {
                        control->Focus(true);
                        break;
                    }
                }
                continue;
            }
            if (event.type == SDL_EVENT_KEY_DOWN && (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER)) {
                const auto* action = event.key.key == SDLK_ESCAPE || focused_element_has_id(context, "color_cancel")
                    ? "color_cancel"
                    : focused_element_has_id(context, "color_original") ? "color_original"
                                                                        : "color_apply";
                if (auto* button = doc->GetElementById(action); !event.key.repeat && button && !button->HasAttribute("disabled")) {
                    button->Click();
                }
                continue;
            }
            if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP
                || event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING
                || event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                || event.type == SDL_EVENT_MOUSE_BUTTON_UP || event.type == SDL_EVENT_MOUSE_WHEEL) {
                (void)forward_client_input(dispatch, ClientRmlRecipient::toolset,
                    ClientRmlForwardPhase::after_native, context, window, event);
                continue;
            }
        }

        if ((state.play_preview.inventory_visible || state.play_preview.quickbar.visible) && !state.shell.command_palette_visible && !state.command_view.command_form) {
            // A gesture stays with the surface where it started, even if the
            // pointer crosses the panel while steering, orbiting or dragging.
            const auto& preview = state.play_preview;
            const bool world_gesture = state.viewer_viewport_pointer_owner != ClientPointerOwner::none
                || (state.mode == ClientMode::live_play && state.live_play.lmb_ground_held);
            std::optional<Rml::Vector2f> point;
            if (event.type == SDL_EVENT_MOUSE_MOTION) {
                point = to_context_point(window, event.motion.x, event.motion.y);
            } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                point = to_context_point(window, event.button.x, event.button.y);
            } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
                point = to_context_point(window, event.wheel.mouse_x, event.wheel.mouse_y);
            }
            if (point && !world_gesture && event.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                && preview.item_menu.item != ObjectHandle{}
                && !point_within_element(preview.inventory_document, "preview_item_popup", *point)) {
                dismiss_play_item_menu(state.play_preview);
            }
            if (point && !world_gesture && play_inventory_owns_pointer(preview, *point)) {
                if (preview.inventory_dragging && event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
                    release_inventory_drag(surfaces, renderer, state, *point);
                }
                (void)forward_client_input(dispatch, ClientRmlRecipient::command,
                    ClientRmlForwardPhase::after_native, palette_context, window, event);
                continue;
            }
            if (event.type == SDL_EVENT_MOUSE_MOTION) {
                auto* hovered = palette_context->GetHoverElement();
                if (hovered && hovered->GetOwnerDocument() == preview.inventory_document) {
                    palette_context->ProcessMouseLeave();
                }
            }
        }

        if (state.command_view.command_form || project_load_overlay_active(state)) {
            const auto input = nw::toolset::handle_command_form_event(
                state.command_view, state.backend, state.loading.project_load.active(),
                palette_context, event);
            if (input.action_index) {
                run_command_form_action(doc, state, *input.action_index);
            }
            if (input.handled) { continue; }
            if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP
                || event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING
                || event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                || event.type == SDL_EVENT_MOUSE_BUTTON_UP || event.type == SDL_EVENT_MOUSE_WHEEL) {
                (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                    nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
                continue;
            }
        }

        if ((state.backend.blueprint_operation_active() || state.backend.blueprint_publication_pending())) {
            if (event.type == SDL_EVENT_QUIT) {
                if (state.backend.blueprint_progress().stage == "recovery" && !state.backend.blueprint_worker_active()
                    && !state.workspace.has_dirty_tabs()) {
                    running = false;
                    continue;
                }
                nw::toolset::show_command_message(state.command_view, "Blueprint update in progress",
                    "Finish or cancel the blueprint operation before quitting.");
                continue;
            }
            if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP
                || event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING
                || event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                || event.type == SDL_EVENT_MOUSE_BUTTON_UP || event.type == SDL_EVENT_MOUSE_WHEEL) {
                (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                    nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
                continue;
            }
        }

        if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) && event.key.key == SDLK_TAB) {
            const auto route = nw::toolset::resolve_client_event_input_route(event, window, context,
                palette_context, palette_doc, state.command_view.command_overlay_document, client_input_ownership(state));
            if (route.sources.keyboard && route.rml == nw::toolset::ClientRmlRecipient::none) { continue; }
        }

        switch (event.type) {
        case SDL_EVENT_QUIT: {
            if (state.mode == ClientMode::live_play || state.mode == ClientMode::launcher) {
                running = false;
                break;
            }
            if (state.loading.project_import.active()) {
                nw::toolset::show_command_message(state.command_view, "Import in progress",
                    "Please wait for the module import to finish before quitting.");
                break;
            }
            (void)dispatch_command_flow(state,
                "workspace.quit", {}, nw::toolset::CommandSource::shortcut);
            break;
        }
        case SDL_EVENT_KEY_DOWN:
            if (process_client_key_down(event, dispatch, surfaces, renderer, state) == ClientEventFlow::next) { continue; }
            break;
        case SDL_EVENT_KEY_UP:
            if (state.mode == ClientMode::launcher) {
                (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
                    nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
                dispatch.native_handled = true;
            } else if (state.mode == ClientMode::live_play) {
                if (state.shell.command_palette_visible) {
                    (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                        nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
                } else if (nw::toolset::focused_text_input(context)) {
                    (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
                        nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
                }
                dispatch.native_handled = true;
            } else if (state.play_preview.session.active() && !state.shell.command_palette_visible) {
                dispatch.native_handled = true;
            }
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
        case SDL_EVENT_GAMEPAD_REMOVED:
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
        case SDL_EVENT_JOYSTICK_ADDED:
        case SDL_EVENT_JOYSTICK_REMOVED:
        case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
        case SDL_EVENT_JOYSTICK_BUTTON_UP: {
            const auto ownership = client_input_ownership(state);
            const bool is_button = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN
                || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP
                || event.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN
                || event.type == SDL_EVENT_JOYSTICK_BUTTON_UP;
            const auto route = (ownership.map == nw::toolset::ClientInputMap::pc && is_button)
                ? nw::toolset::resolve_client_event_input_route(event, window, context,
                      palette_context, palette_doc, state.command_view.command_overlay_document, ownership)
                : nw::toolset::ClientInputRoute{};
            const auto action = nw::toolset::handle_gameplay_gamepad_event(
                state.runtime_input, event, route);
            if (action == nw::toolset::GameplayGamepadAction::disconnected
                && state.play_preview.session.active()) {
                append_output(state, "warn", "Play-preview controller disconnected");
            }
            break;
        }
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            const auto ownership = client_input_ownership(state);
            if (ownership.map == nw::toolset::ClientInputMap::pc) {
                const auto route = nw::toolset::resolve_client_event_input_route(event, window, context,
                    palette_context, palette_doc, state.command_view.command_overlay_document, ownership);
                if (nw::toolset::handle_gameplay_touch_event(state.runtime_input, event, route)) {
                    dispatch.native_handled = true;
                }
            }
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (process_client_pointer_down(event, dispatch, surfaces, renderer, state) == ClientEventFlow::next) { continue; }
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (process_client_pointer_motion(event, dispatch, surfaces, renderer, state) == ClientEventFlow::next) { continue; }
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            if (process_client_pointer_wheel(event, dispatch, surfaces, renderer, state) == ClientEventFlow::next) { continue; }
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (process_client_pointer_up(event, dispatch, surfaces, renderer, state) == ClientEventFlow::next) { continue; }
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                (void)end_right_dock_resize(state);
                state.live_play.lmb_ground_held = false;
                state.live_play.lmb_hold_steering = false;
            }
            if (state.project_blueprint_drag.active()) {
                cancel_project_blueprint_drag(doc, state);
                state.browser.pressed_recent_index = -1;
                system_interface.SetMouseCursor("arrow");
            }
            if (state.area_object_placement.active()) {
                cancel_area_object_placement(renderer, state);
                state.browser.pressed_recent_index = -1;
                system_interface.SetMouseCursor("arrow");
            }
            if (state.viewer_viewport_pointer_owner == nw::toolset::ClientPointerOwner::pc) {
                nw::toolset::discard_runtime_pointer_input(state.runtime_input);
                nw::toolset::discard_runtime_touch_input(state.runtime_input);
            }
            state.viewer_viewport_pointer_owner = nw::toolset::ClientPointerOwner::none;
            state.shell_view.output_selection.dragging = false;
            state.workbench.item_preview.dragging = false;
            hide_object_variable_warning_tooltip(doc, state);
            set_recent_hover(doc, state, -1);
            break;
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: {
            const float scale = client_ui_scale(window);
            for (auto* ui_context : {context, fps_context, palette_context}) {
                ui_context->SetDensityIndependentPixelRatio(scale);
            }
            apply_bottom_dock_height(doc, state, window, state.shell.docks.pane(nw::toolset::DockRegion::bottom).size_px);
            apply_left_dock_width(doc, state, window, state.shell.docks.pane(nw::toolset::DockRegion::left).size_px);
            // The SDL backend would otherwise overwrite the configured override.
            continue;
        }
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: {
            const auto pixels = query_window_pixels(window);
            surfaces.frame_width = pixels.first;
            surfaces.frame_height = pixels.second;
            state.workspace_view.workspace_tab_scroll_pending = true;
            state.workbench.object_workbench_tab_scroll_pending = true;
            log_window_metrics(window, "pixel-size-changed");
        } break;
        case SDL_EVENT_WINDOW_RESIZED: {
            const auto window_size = query_window_size(window);
            surfaces.width = window_size.first;
            surfaces.height = window_size.second;
            log_window_metrics(window, "resized");
            renderer.on_resize(static_cast<uint32_t>(surfaces.frame_width), static_cast<uint32_t>(surfaces.frame_height), context);
            fps_context->SetDimensions(Rml::Vector2i(surfaces.frame_width, surfaces.frame_height));
            palette_context->SetDimensions(Rml::Vector2i(surfaces.frame_width, surfaces.frame_height));
            apply_bottom_dock_height(doc, state, window, state.shell.docks.pane(nw::toolset::DockRegion::bottom).size_px);
            apply_left_dock_width(doc, state, window, state.shell.docks.pane(nw::toolset::DockRegion::left).size_px);
            state.workspace_view.workspace_tab_scroll_pending = true;
            state.workbench.object_workbench_tab_scroll_pending = true;
            break;
        }
        default:
            break;
        }
        if (state.mode == ClientMode::launcher
            && nw::toolset::client_input_forwarding_pending(dispatch)) {
            (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
                nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
        } else if (state.mode == ClientMode::live_play
            && (event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING)
            && nw::toolset::client_input_forwarding_pending(dispatch)) {
            if (state.shell.command_palette_visible) {
                (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::command,
                    nw::toolset::ClientRmlForwardPhase::after_native, palette_context, window, event);
            } else if (nw::toolset::focused_text_input(context)) {
                (void)nw::toolset::forward_client_input(dispatch, nw::toolset::ClientRmlRecipient::toolset,
                    nw::toolset::ClientRmlForwardPhase::after_native, context, window, event);
            }
        } else if (state.mode == ClientMode::editor_workspace
            && nw::toolset::client_input_forwarding_pending(dispatch)) {
            const auto route = nw::toolset::resolve_client_forward_route(event, window, palette_doc,
                nw::toolset::client_input_map(nw::toolset::ClientControlRole::editor,
                    state.play_preview.session.active() || state.play_preview.placement_pending()));
            const bool targets_palette = route.rml == nw::toolset::ClientRmlRecipient::command;
            (void)nw::toolset::forward_client_input(dispatch,
                route.rml, route.phase,
                targets_palette ? palette_context : context, window, event);
            const bool sound_volume_gesture_ended = !targets_palette
                && ((event.type == SDL_EVENT_MOUSE_BUTTON_UP
                        && event.button.button == SDL_BUTTON_LEFT)
                    || event.type == SDL_EVENT_KEY_DOWN);
            if (sound_volume_gesture_ended) {
                (void)object_workbench_change_listener.commit_sound_volume();
            }
            if (!targets_palette && state.shell.output_panel_visible()
                && output_scroll_input(doc, context, window, event)) {
                observe_output_scroll(doc, state);
            }
        }
    }
}

} // namespace nw::toolset::client_application_detail
