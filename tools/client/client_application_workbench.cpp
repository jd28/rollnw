#include "client_application_workbench.hpp"
#include "appearance_view.hpp"
#include "browser_record_candidates.hpp"
#include "client_application_commands.hpp"
#include "client_application_shell.hpp"
#include "creature_workbench_view.hpp"
#include "inventory_workbench_view.hpp"
#include "workbench_choices.hpp"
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
void hide_object_variable_warning_tooltip(
    Rml::ElementDocument* doc, ClientApplicationState& state)
{
    nw::toolset::hide_object_variable_warning_tooltip(doc, state.workbench);
}

void sync_object_variable_warning_tooltip(Rml::ElementDocument* doc,
    ClientApplicationState& state,
    Rml::Element* hit,
    Rml::Vector2f point,
    int viewport_width,
    int viewport_height)
{
    nw::toolset::sync_object_variable_warning_tooltip(doc, state.workbench, state.shell.command_palette_visible, hit, point, viewport_width, viewport_height);
}

void dispatch_managed_list_events(ClientApplicationState& state)
{
    nw::toolset::dispatch_smalls_list_events(state.smalls, state.shell);
}

bool synchronize_smalls_runtime(ClientApplicationState& state)
{
    return nw::toolset::synchronize_smalls_view(state.smalls, state.rml_smalls_binding.get(), state.rml_smalls_data_model.get());
}

void refresh_smalls_elements(Rml::ElementDocument* document, ClientApplicationState& state)
{
    nw::toolset::refresh_smalls_view(document, state.smalls, state.rml_smalls_binding.get(), state.rml_smalls_data_model.get());
}

nw::toolset::SmallsListActivation activate_managed_list(Rml::ElementDocument* document, ClientApplicationState& state, Rml::Element* hit)
{
    if (const auto result = nw::toolset::activate_received_body_part_lists(hit, state.workbench.appearance_view,
            object_workbench_target(state.workbench, state.workspace), state.backend, state.shell, command_context(state, nw::toolset::CommandSource::widget))) {
        const auto focus = nw::toolset::managed_list_focus_target(hit);
        nw::toolset::sync_managed_lists(document, nw::toolset::ui_v1_host(), state.workbench.managed_lists, true);
        return {.focus_target = focus, .activated = true};
    }
    return nw::toolset::activate_smalls_list(document, hit, state.smalls, state.rml_smalls_binding.get(), state.rml_smalls_data_model.get(), state.shell, state.workbench.managed_lists);
}

bool cycle_managed_list(Rml::ElementDocument* document, ClientApplicationState& state, Rml::Element* element, int delta)
{
    if (const auto result = nw::toolset::cycle_received_body_part_lists(element, delta, state.workbench.appearance_view,
            object_workbench_target(state.workbench, state.workspace), state.backend, state.shell, command_context(state, nw::toolset::CommandSource::widget))) {
        nw::toolset::sync_managed_lists(document, nw::toolset::ui_v1_host(), state.workbench.managed_lists, true);
        return *result;
    }
    return nw::toolset::cycle_smalls_list(document, element, delta, state.smalls, state.rml_smalls_binding.get(), state.rml_smalls_data_model.get(), state.shell, state.workbench.managed_lists);
}

void ensure_active_dialog_document(ClientApplicationState& state)
{
    nw::toolset::ensure_active_dialog_document(state.dialog_view, state.backend.current_project_dir(), state.workspace.active_tab());
}

bool active_object_details_matches_tab(const ClientApplicationState& state)
{
    return nw::toolset::active_object_details_matches_tab(state.workbench, state.workspace);
}

bool active_object_matches_tab(const ClientApplicationState& state)
{
    return nw::toolset::active_object_matches_tab(state.workbench, state.workspace);
}

void configure_details_list(ClientApplicationState& state)
{
    nw::toolset::configure_details_list(state.workbench);
}

void close_object_details_combobox(
    Rml::ElementDocument* doc, ClientApplicationState& state)
{
    nw::toolset::close_object_details_combobox(doc, state.workbench);
}

void rebuild_active_object_details(ClientApplicationState& state, nw::ObjectHandle object)
{
    nw::toolset::rebuild_object_workbench_snapshots(state.workbench, object);
}

void clear_active_object_details(ClientApplicationState& state)
{
    nw::toolset::clear_object_workbench_snapshots(state.workbench);
    state.managed_list_reorder = {};
    nw::toolset::clear_object_workbench_children(state.workbench);
}

bool sync_active_module_object(ClientApplicationState& state)
{
    const auto* active_tab = state.workspace.active_tab();
    if (!active_tab || active_tab->kind != nw::toolset::WorkspaceTabKind::home) {
        return false;
    }

    if (state.backend.server_workspace()) {
        state.smalls.clear_active_object();
        state.smalls.clear_active_area();
        return state.workbench.object_details.external
            && state.workbench.object_details.object.type == ObjectType::module
            && state.workbench.active_object_tab_id == active_tab->id;
    }

    const nw::ObjectHandle object = state.backend.module_object();
    if (object.type != nw::ObjectType::module) {
        if (state.workbench.active_object_tab_id == active_tab->id) {
            state.smalls.clear_active_object();
            state.workbench.active_object_tab_id.clear();
            clear_active_object_details(state);
        }
        return false;
    }

    const bool changed = state.workbench.object_details.object != object
        || state.workbench.active_object_tab_id != active_tab->id
        || state.workbench.object_details.status != nw::toolset::ObjectDetailsStatus::ready;
    state.smalls.publish_active_object(object);
    state.smalls.clear_active_area();
    state.workbench.active_object_tab_id = active_tab->id;
    if (!changed) {
        return true;
    }

    clear_active_object_details(state);
    configure_details_list(state);
    state.workbench.details_list.set_scroll_top(0);
    rebuild_active_object_details(state, object);
    state.observed_object_mutation_epoch = nw::toolset::object_mutation_state().epoch;
    return true;
}

bool sync_object_details_window(Rml::ElementDocument* doc, ClientApplicationState& state, bool force)
{
#ifdef ROLLNW_WITH_SERVER
    if (auto* authoring = state.backend.server_authoring()) {
        const auto now = server::detail::network_time_ms();
        const auto& metadata = state.backend.server_metadata();
        if ((state.workbench.creature_view.creature_spells.known_editable || state.workbench.creature_view.creature_spells.prepared_editable || state.workbench.creature_view.creature_feat_baseline || authoring->record_edit || authoring->array_edit || selected_object_workbench_assignment(state.workbench) || authoring->integer_edit || authoring->string_edit || authoring->variable_edit || authoring->placement_edit) && metadata.phase == BrowserMetadataPhase::ready
            && (authoring->phase == BrowserAuthoringPhase::disabled || authoring->phase == BrowserAuthoringPhase::disconnected)) {
            std::string error;
            if (!begin_browser_authoring(*authoring, metadata.world, metadata.generations[0], now, error)) {
                state.workbench.locstring_diagnostic = std::move(error);
            }
        }
        if (authoring->record_edit) {
            const auto& widget = state.workbench;
            const auto& spells = widget.creature_view;
            bool current = false;
            if (authoring->record_edit->origin == BrowserRecordOrigin::lists) {
                if (const auto* views = state.backend.server_views()) {
                    current = authoring->record_edit->publication_generation == state.browser_workbench.lists.host_generation
                        && current_browser_list_edits(state.backend.server_session(), *views, ui_v1_host(), widget,
                            state.workspace, state.browser_workbench.lists, authoring->record_edit->publication)
                        && current_browser_record_edits(*authoring->record_edit, state.browser_workbench.lists.object,
                            state.browser_workbench.lists.publication);
                }
            } else if (authoring->record_edit->origin == BrowserRecordOrigin::spells) {
                current = state.workspace.read_only && spells.creature_spells.read_only
                    && (spells.creature_spells.known_editable || spells.creature_spells.prepared_editable)
                    && !spells.creature_spell_selection
                    && active_creature_spells_match_tab(spells, object_workbench_target(widget, state.workspace))
                    && current_browser_record_edits(*authoring->record_edit, spells.creature_spells.object, spells.creature_spell_generation);
            } else {
                current = state.workspace.read_only && widget.object_details.external && active_object_details_matches_tab(widget, state.workspace)
                    && current_browser_record_edits(*authoring->record_edit, widget.object_details.object, widget.object_details_publication);
            }
            std::string error;
            if (auto* views = state.backend.server_views()) {
                if (!advance_browser_record_candidates(state.backend.server_session(), *views, *authoring, current, now, error)) {
                    append_output(state, "error", error);
                }
            }
            if (!advance_browser_record_edits(*authoring, current, now, error)) { append_output(state, "error", error); }
        } else if (authoring->array_edit) {
            const auto& widget = state.workbench.creature_view;
            const auto& edit = *authoring->array_edit;
            bool current = state.workspace.read_only && widget.creature_feat_baseline
                && widget.creature_feat_generation == edit.publication
                && active_creature_feats_match_tab(widget, object_workbench_target(state.workbench, state.workspace));
            if (edit.element_edit) {
                const auto& details = state.workbench;
                const auto& elem = *edit.element_edit;
                current = state.workspace.read_only && details.object_details.external
                    && details.object_details_publication == edit.publication
                    && active_object_details_matches_tab(details, state.workspace)
                    && details.object_details.object == elem.target.owner
                    && std::ranges::any_of(details.object_details.rows, [&](const auto& row) {
                           return row.authored_dynamic_array
                               && row.authored_schema == elem.target.schema
                               && row.authored_member == elem.target.field
                               && row.element_index >= 0
                               && static_cast<uint32_t>(row.element_index) == elem.element
                               && row.edit_value == elem.expected;
                       });
            } else if (edit.list_generation) {
                const auto* views = state.backend.server_views();
                current = views && edit.list_generation == state.browser_workbench.lists.host_generation
                    && current_browser_list_edits(state.backend.server_session(), *views, ui_v1_host(), state.workbench,
                        state.workspace, state.browser_workbench.lists, edit.publication)
                    && std::ranges::all_of(edit.values.fields, [&](const auto& row) {
                           return row.target.owner == state.browser_workbench.lists.object;
                       });
            }
            std::string error;
            if (!advance_browser_array_edits(*authoring, current, now, error)) { append_output(state, "error", error); }
        } else if (authoring->placement_edit) {
            const auto& edit = *authoring->placement_edit;
            const auto& inventory = state.workbench.inventory_view;
            const auto target = object_workbench_target(state.workbench, state.workspace);
            const bool current = edit.store_list
                ? (state.workspace.read_only
                      && state.workbench.object_workbench_surface == ObjectWorkbenchSurface::store_inventory
                      && state.browser_workbench.lists.publication == edit.publication
                      && state.backend.server_views()
                      && current_browser_list_edits(state.backend.server_session(), *state.backend.server_views(),
                          ui_v1_host(), state.workbench, state.workspace, state.browser_workbench.lists, edit.publication))
                : (state.workspace.read_only && inventory.creature_inventory.read_only
                      && active_creature_inventory_matches_tab(inventory, target)
                      && inventory.creature_inventory.status == InventoryViewStatus::ready
                      && inventory.creature_inventory.selected_page == inventory.creature_inventory_page
                      && inventory.presentation_generation == edit.publication);
            std::string error;
            if (!advance_browser_placement_edits(*authoring, current, now, error)) { append_output(state, "error", error); }
        } else if (authoring->variable_edit) {
            const auto& edit = *authoring->variable_edit;
            const auto& widget = state.workbench;
            const bool current = state.workspace.read_only && active_object_variables_match_tab(widget, state.workspace)
                && widget.object_variables.object == edit.owner && widget.object_variables_publication == edit.publication;
            std::string error;
            if (!advance_browser_variable_edits(*authoring, current, now, error)) { append_output(state, "error", error); }
        } else if (authoring->string_edit) {
            const auto& edit = *authoring->string_edit;
            const auto& widget = state.workbench;
            const auto& comment = widget.object_details.comment;
            const bool matches_comment = comment.present && comment.editable
                && widget.object_details.text_view(comment.authored_assignment) == edit.field
                && widget.object_details.text_view(comment.value) == edit.expected;
            const bool current = active_object_details_matches_tab(widget, state.workspace)
                && widget.object_details.external && widget.object_details.object == edit.owner
                && widget.object_details_publication == edit.publication
                && (matches_comment
                    || std::ranges::any_of(widget.object_details.rows, [&](const auto& row) {
                           return row.editor == ObjectDetailsEditorKind::plain_string
                               && widget.object_details.text_view(row.authored_assignment) == edit.field
                               && widget.object_details.text_view(row.value) == edit.expected;
                       }));
            std::string error;
            if (!advance_browser_string_edit(*authoring, current, now, error)) { append_output(state, "error", error); }
        } else if (authoring->integer_edit) {
            const auto& edit = *authoring->integer_edit;
            const auto& widget = state.workbench;
            const bool current = current_browser_appearance_edits(edit, state.browser_workbench.appearances, widget, state.workspace)
                || current_creature_class_edits(edit, widget.creature_view, object_workbench_target(widget, state.workspace))
                || (edit.dependencies.empty() && active_object_details_matches_tab(widget, state.workspace)
                    && current_workbench_integer_edits(edit, widget.object_details, widget.object_details_publication));
            // Keep the submitted color visible through capture, commit and the
            // replacement Area receipt. The scene still owns the server value.
            if (current && edit.rows.size() == 1 && widget.object_details.object.type == ObjectType::area) {
                const auto& assignment = edit.rows.front();
                for (const auto& row : widget.object_details.rows) {
                    if (row.editor == ObjectDetailsEditorKind::area_color
                        && row.authored_schema == assignment.target.schema && row.authored_member == assignment.target.field) {
                        state.browser_color_preview = {assignment.target.owner, row.field_index, uint32_t(assignment.desired)};
                        break;
                    }
                }
            }
            std::string error;
            if (auto* views = state.backend.server_views()) {
                if (!advance_browser_integer_candidates(state.backend.server_session(), *views, *authoring, current, now, error)) { append_output(state, "error", error); }
            }
            if (!advance_browser_integer_edits(*authoring, current, now, error)) { append_output(state, "error", error); }
            if (!authoring->integer_edit && !authoring->pending) { state.browser_color_preview = {}; }
        } else if (!authoring->member_edit && !authoring->tile_edit && !authoring->spatial_edit && !state.area_object_drag.active && !state.area_object_drag.awaiting_authority) {
            advance_object_workbench_authoring(state.workbench, state.workspace, *authoring, now);
        }
        const auto notice = browser_authoring_notice(*authoring);
        if (notice != state.rendered_authoring_notice) {
            state.rendered_authoring_notice = notice;
            if (authoring->phase == BrowserAuthoringPhase::failed) {
                append_output(state, "error", state.rendered_authoring_notice);
            } else if (authoring->phase == BrowserAuthoringPhase::disconnected) {
                append_output(state, "warn", state.rendered_authoring_notice);
            }
        }
    }
    const bool workbench_reacquiring = state.browser_workbench.details.phase == BrowserDetailsPhase::suspended
        || (state.browser_workbench.details.phase == BrowserDetailsPhase::loading
            && state.workbench.object_details.status == ObjectDetailsStatus::ready)
        || (state.workbench.object_workbench_surface == ObjectWorkbenchSurface::variables
            && state.browser_workbench.details.phase == BrowserDetailsPhase::installed
            && state.browser_workbench.variables.phase == BrowserVariablesPhase::loading);
    const bool home_reacquiring = state.browser_home.phase == BrowserHomePhase::loading
        || state.browser_home.details.phase == BrowserDetailsPhase::suspended
        || state.browser_home.details.phase == BrowserDetailsPhase::loading
        || (state.workbench.object_workbench_surface == ObjectWorkbenchSurface::variables
            && state.browser_home.details.phase == BrowserDetailsPhase::installed
            && state.browser_home.variables.phase == BrowserVariablesPhase::loading);
    if (!force && state.backend.server_workspace() && (workbench_reacquiring || home_reacquiring)) {
        if (state.workbench.object_workbench_surface == ObjectWorkbenchSurface::comments) {
            if (doc && doc->GetElementById("object_comments_input")) {
                return false;
            }
        } else if (state.workbench.object_workbench_surface == ObjectWorkbenchSurface::locstring) {
            if (doc && doc->GetElementById("object_surface_locstring")) {
                return false;
            }
        } else if (auto* rows = doc ? doc->GetElementById(
                       state.workbench.object_workbench_surface == ObjectWorkbenchSurface::variables
                           ? "object_variable_rows"
                           : "property_tree_rows")
                                    : nullptr;
                   rows && rows->GetNumChildren() > 0) {
            return false;
        }
    }
#endif
    return nw::toolset::sync_object_details_window(doc, state.workbench, state.workspace, force);
}

bool sync_creature_feat_window(Rml::ElementDocument* doc, ClientApplicationState& state, bool force)
{
    return nw::toolset::sync_creature_feat_window(doc, state.workbench.creature_view, nw::toolset::object_workbench_target(state.workbench, state.workspace), force);
}

void clear_creature_spell_filter(ClientApplicationState& state)
{
    nw::toolset::clear_creature_spell_filter(state.workbench.creature_view);
}

bool sync_creature_spell_window(Rml::ElementDocument* doc, ClientApplicationState& state, bool force)
{
#ifdef ROLLNW_WITH_SERVER
    // Releasing the old spell records clears the backing list. Keep the
    // existing rows on screen until the same selection has replacements.
    const auto& wb = state.browser_workbench;
    if (!force && state.workbench.object_workbench_surface == ObjectWorkbenchSurface::spells
        && state.workbench.object_details.external
        && (wb.details.phase == BrowserDetailsPhase::suspended || wb.details.phase == BrowserDetailsPhase::loading
            || wb.spells.phase == BrowserSpellsPhase::loading)) {
        return false;
    }
#endif
    return nw::toolset::sync_creature_spell_window(doc, state.workbench.creature_view, nw::toolset::object_workbench_target(state.workbench, state.workspace), force);
}

bool sync_creature_spell_filter_window(
    Rml::ElementDocument* doc, ClientApplicationState& state, bool force)
{
    return nw::toolset::sync_creature_spell_filter_window(doc, state.workbench.creature_view, nw::toolset::object_workbench_target(state.workbench, state.workspace), force);
}

bool active_creature_inventory_matches_tab(const ClientApplicationState& state)
{
    return nw::toolset::active_creature_inventory_matches_tab(state.workbench.inventory_view, nw::toolset::object_workbench_target(state.workbench, state.workspace));
}

bool sync_creature_inventory_window(Rml::ElementDocument* doc, ClientApplicationState& state, bool force)
{
    return nw::toolset::sync_creature_inventory_window(doc, state.workbench.inventory_view, nw::toolset::object_workbench_target(state.workbench, state.workspace), force);
}

void close_appearance_selector(ClientApplicationState& state)
{
    nw::toolset::close_appearance_selector(state.workbench.appearance_view);
}

void rebuild_active_appearances(ClientApplicationState& state, nw::ObjectHandle object)
{
    nw::toolset::rebuild_active_appearances(state.workbench.appearance_view, state.backend.module_generation(), object);
}

bool active_appearances_match_tab(const ClientApplicationState& state)
{
    return nw::toolset::active_appearances_match_tab(state.workbench.appearance_view, nw::toolset::object_workbench_target(state.workbench, state.workspace));
}

bool sync_appearance_window(Rml::ElementDocument* doc, ClientApplicationState& state, bool force)
{
    return nw::toolset::sync_appearance_window(doc, state.workbench.appearance_view, nw::toolset::object_workbench_target(state.workbench, state.workspace), force);
}

void close_sound_resource_selector(ClientApplicationState& state)
{
    nw::toolset::close_sound_resource_selector(state.workbench.appearance_view);
}

bool sync_sound_catalog_window(
    Rml::ElementDocument* doc, ClientApplicationState& state, bool force)
{
    return nw::toolset::sync_sound_catalog_window(doc, state.workbench.appearance_view, nw::toolset::object_workbench_target(state.workbench, state.workspace), state.backend_ready ? nw::kernel::resman().generation() : 0, force);
}

bool sync_appearance_body_preview(ClientRenderer& renderer, ClientApplicationState& state)
{
    if (state.workbench.object_details.external) { return true; }
    return nw::toolset::sync_appearance_body_preview(renderer, state.workbench.appearance_view, nw::toolset::object_workbench_target(state.workbench, state.workspace));
}

ObjectWorkbenchChangeListener::ObjectWorkbenchChangeListener(ClientApplicationState& state)
    : state_(state)
{
}
void ObjectWorkbenchChangeListener::ProcessEvent(Rml::Event& event)
{
    if (std::ranges::find(inventory_workbench_drag_events, event.GetType()) != std::end(inventory_workbench_drag_events)) {
        process_inventory_workbench_drag(event, state_.workbench.inventory_view,
            object_workbench_target(state_.workbench, state_.workspace), state_.workspace, state_.backend.module_generation());
        return;
    }
    if (process_area_weather_control(event, state_.backend, state_.shell)) { return; }
    nw::toolset::process_object_workbench_change(event, state_.workbench, state_.workspace,
        state_.backend, state_.shell, command_context(state_, nw::toolset::CommandSource::widget));
}
bool ObjectWorkbenchChangeListener::commit_sound_volume()
{
    return nw::toolset::commit_object_workbench_sound_volume(state_.workbench, state_.workspace,
        state_.backend, state_.shell, command_context(state_, nw::toolset::CommandSource::widget));
}
} // namespace nw::toolset::client_application_detail
