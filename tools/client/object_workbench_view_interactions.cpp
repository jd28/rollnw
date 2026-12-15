#include "client_edit_trace.hpp"
#include "command_view.hpp"
#include "object_document.hpp"
#include "object_workbench_view.hpp"
#include "object_workbench_view_internal.hpp"
#include "rml_action_line_edit.hpp"
#include "smalls_rmlui.hpp"
#include "smalls_ui_v1.hpp"
#include "toolset_backend.hpp"
#include "workspace.hpp"
#include "workspace_view.hpp"
#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <SDL3/SDL.h>
#include <absl/strings/charconv.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <nlohmann/json.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/log.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Store.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>
#include <nw/util/utf8.hpp>
#include <type_traits>
#include <utility>
namespace nw::toolset {

void append_placed_area_object_list_markup(std::string& content_markup,
    std::span<const PlacedAreaObjectRow> rows, bool area_available)
{
    content_markup += "<div id=\"object_workbench\" class=\"object_workbench area_object_list_workbench\">";
    content_markup += "<div class=\"object_workbench_header area_object_list_header\">";
    content_markup += "<div class=\"object_workbench_title\">Placed Objects</div>";
    content_markup += "<span class=\"area_object_list_count\">";
    if (area_available) { content_markup += std::to_string(rows.size()); }
    content_markup += "</span></div><div id=\"area_object_list\" class=\"area_object_list\">";
    if (!area_available) {
    } else if (rows.empty()) {
        content_markup += "<div class=\"property_tree_empty\">This area has no placed objects.</div>";
    } else {
        for (size_t i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            content_markup += "<button type=\"button\" id=\"area_object_row_" + std::to_string(i);
            content_markup += "\" class=\"area_object_row\" data-object=\"";
            content_markup += std::to_string(row.object.to_ull());
            content_markup += "\"><span class=\"area_object_row_name\">";
            content_markup += escape_html(row.name);
            content_markup += "</span><span class=\"area_object_row_type\">";
            content_markup += escape_html(
                nw::toolset::placed_area_object_type_label(row.object.type));
            content_markup += "</span></button>";
        }
    }
    content_markup += "</div></div>";
}

void sync_placed_area_object_names(Rml::ElementDocument* doc, std::span<const PlacedAreaObjectRow> rows, size_t first)
{
    auto* list = find_el(doc, "area_object_list");
    if (!list || first > size_t(list->GetNumChildren()) || rows.size() > size_t(list->GetNumChildren()) - first) { return; }
    for (size_t i = 0; i < rows.size(); ++i) {
        auto* row = list->GetChild(static_cast<int>(first + i));
        if (!row || row->GetAttribute<Rml::String>("data-object", "") != std::to_string(rows[i].object.to_ull())) { continue; }
        auto* name = row->GetChild(0);
        if (!name || !name->IsClassSet("area_object_row_name")) { continue; }
        const auto markup = escape_html(rows[i].name);
        if (name->GetInnerRML() != markup) { name->SetInnerRML(markup); }
    }
}

std::optional<PlacedAreaObjectClick> capture_placed_area_object_click(Rml::Element* hit, bool external)
{
    if (auto* row = find_ancestor_with_class(hit, "area_object_row")) {
        // Match Home cards: releasing a scrollbar drag over a row is not a click.
        // Capture runs before forwarding mouse-up, while pressed ancestry is active.
        if (!row->IsPseudoClassSet("active")) { return PlacedAreaObjectClick{}; }
        const auto value = row->GetAttribute<Rml::String>("data-object", "");
        uint64_t packed = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), packed);
        if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) {
            return PlacedAreaObjectClick{};
        }
        const auto object = ObjectHandle::from_ull(packed);
        if (external ? object.type == ObjectType::invalid || object.id == object_invalid : !kernel::objects().valid(object)) {
            return PlacedAreaObjectClick{};
        }
        return PlacedAreaObjectClick{object, PlacedAreaObjectClickKind::select};
    }
    if (find_ancestor_with_class(hit, "area_object_list_back")) {
        return PlacedAreaObjectClick{{}, PlacedAreaObjectClickKind::back};
    }
    return std::nullopt;
}

void append_object_workbench_markup(std::string& content_markup, const ObjectWorkbenchViewState& state, const WorkspaceState& workspace, const ToolsetBackend& backend)
{
    const auto* active_tab = workspace.active_tab();
    const bool area_tab = active_tab
        && active_tab->kind == nw::toolset::WorkspaceTabKind::area;
    if (state.object_details.object.type == nw::ObjectType::creature) {
        content_markup += "<template src=\"creature-workbench\"></template>";
        return;
    }
    if (state.object_details.object.type == nw::ObjectType::item) {
        content_markup += "<template src=\"item-workbench\"></template>";
        return;
    }
    if (state.object_details.object.type == nw::ObjectType::door) {
        content_markup += "<template src=\"door-workbench\"></template>";
        return;
    }
    if (state.object_details.object.type == nw::ObjectType::placeable) {
        content_markup += "<template src=\"placeable-workbench\"></template>";
        return;
    }
    const auto object_type = state.object_details.object.type;
    const bool project_module = object_type == nw::ObjectType::module
        && (state.object_details.external || !backend.current_project_dir().empty());
    content_markup += "<div id=\"object_workbench\" class=\"object_workbench\">";
    if (area_tab && active_object_matches_tab(state, workspace)
        && state.object_details.object.type != nw::ObjectType::area) {
        const std::string object_name = workbench_object_title(state);
        content_markup += "<div class=\"object_workbench_header area_object_header\">";
        content_markup += "<button type=\"button\" "
                          "class=\"area_object_list_back panel_back_button\" "
                          "title=\"Back to placed objects\">"
                          "<span class=\"panel_back_icon\"><span class=\"panel_back_head\"></span>"
                          "<span class=\"panel_back_shaft\"></span></span></button>";
        content_markup += "<div class=\"object_workbench_title\">";
        content_markup += escape_html(object_name);
        content_markup += "</div></div>";
    }
    content_markup += "<div id=\"object_workbench_tab_bar\" class=\"object_workbench_tab_bar\">"
                      "<div id=\"object_workbench_tabs\" class=\"object_workbench_tabs\">"
                      "<div id=\"object_workbench_tab_track\" class=\"object_workbench_tab_track\">";
    content_markup += "<button type=\"button\" class=\"object_workbench_tab";
    if (state.object_workbench_surface == ObjectWorkbenchSurface::details) {
        content_markup += " active";
    }
    content_markup += "\" data-surface=\"details\">Details</button>";
    const bool area_properties = area_tab && object_type == ObjectType::area;
    if (area_properties) {
        content_markup += "<button type=\"button\" class=\"object_workbench_tab";
        if (state.object_workbench_surface == ObjectWorkbenchSurface::weather) {
            content_markup += " active";
        }
        content_markup += "\" data-surface=\"weather\">Weather</button>";
    } else if (object_type == nw::ObjectType::encounter) {
        content_markup += "<button type=\"button\" class=\"object_workbench_tab";
        if (state.object_workbench_surface == ObjectWorkbenchSurface::spawns) {
            content_markup += " active";
        }
        content_markup += "\" data-surface=\"spawns\">Spawns</button>";
    } else if (object_type == nw::ObjectType::sound) {
        content_markup += "<button type=\"button\" class=\"object_workbench_tab";
        if (state.object_workbench_surface == ObjectWorkbenchSurface::sounds) {
            content_markup += " active";
        }
        content_markup += "\" data-surface=\"sounds\">Sounds</button>";
    }
    content_markup += "<button type=\"button\" class=\"object_workbench_tab";
    if (state.object_workbench_surface == ObjectWorkbenchSurface::variables) {
        content_markup += " active";
    }
    content_markup += "\" data-surface=\"variables\">Variables</button>";
    if (project_module) {
        content_markup += "<button type=\"button\" class=\"object_workbench_tab";
        if (state.object_workbench_surface == ObjectWorkbenchSurface::haks) {
            content_markup += " active";
        }
        content_markup += "\" data-surface=\"haks\">Haks</button>";
    }
    if (object_type == nw::ObjectType::store) {
        content_markup += "<button type=\"button\" class=\"object_workbench_tab";
        if (state.object_workbench_surface == ObjectWorkbenchSurface::store_inventory) {
            content_markup += " active";
        }
        content_markup += "\" data-surface=\"store-inventory\">Inventory</button>";
    }
    content_markup += "<button type=\"button\" class=\"object_workbench_tab";
    if (state.object_workbench_surface == ObjectWorkbenchSurface::comments) {
        content_markup += " active";
    }
    content_markup += "\" data-surface=\"comments\">Comments</button>";
    content_markup += "</div></div>"
                      "<button id=\"object_workbench_tabs_previous\" "
                      "class=\"object_workbench_tab_scroll_button disabled\" "
                      "type=\"button\" disabled title=\"Scroll editor tabs left\">&#x2039;</button>"
                      "<button id=\"object_workbench_tabs_next\" "
                      "class=\"object_workbench_tab_scroll_button disabled\" "
                      "type=\"button\" disabled title=\"Scroll editor tabs right\">&#x203a;</button>"
                      "</div>";

    if (state.object_workbench_surface == ObjectWorkbenchSurface::locstring) {
        content_markup += "<template src=\"object-locstring-editor\"></template>";
    } else if (state.object_workbench_surface == ObjectWorkbenchSurface::comments) {
        content_markup += "<div class=\"object_comments_panel\">"
                          "<textarea id=\"object_comments_input\" class=\"object_comments_input\" "
                          "placeholder=\"No comments\"></textarea></div>";
    } else if (state.object_workbench_surface == ObjectWorkbenchSurface::variables) {
        content_markup += "<div class=\"object_variable_toolbar\"><button id=\"object_variable_add\" type=\"button\"";
        if (workspace.read_only || state.object_variables.read_only) { content_markup += " disabled"; }
        content_markup += " title=\"Add integer variable\">Add Variable</button></div>"
                          "<div class=\"object_variable_header\"><span class=\"object_variable_header_name\">Name</span>"
                          "<span class=\"object_variable_header_type\">Type</span>"
                          "<span class=\"object_variable_header_value\">Value</span>"
                          "<span id=\"object_variable_count\" class=\"property_tree_count\">";
        if (active_object_variables_match_tab(state, workspace)) {
            content_markup += std::to_string(state.object_variables.rows.size());
        }
        content_markup += "</span></div><div id=\"object_variable_rows\" "
                          "class=\"object_variable_rows\"></div>";
    } else if (project_module && state.object_workbench_surface == ObjectWorkbenchSurface::haks) {
        const auto module_summary = backend.project_module_summary();
        content_markup += "<div class=\"module_hak_list\">";
        if (!module_summary.ok) {
            content_markup += "<div class=\"module_hak_empty\">";
            content_markup += escape_html(module_summary.message.empty()
                    ? std::string{"Module metadata unavailable."}
                    : module_summary.message);
            content_markup += "</div>";
        } else if (module_summary.haks.empty()) {
            content_markup += "<div class=\"module_hak_empty\">No module haks.</div>";
        } else {
            for (const auto& hak : module_summary.haks) {
                content_markup += "<div class=\"module_hak_item\"><span class=\"module_hak_name\">";
                content_markup += escape_html(hak);
                content_markup += "</span></div>";
            }
        }
        content_markup += "</div>";
    } else if (object_type == nw::ObjectType::encounter
        && state.object_workbench_surface == ObjectWorkbenchSurface::spawns) {
        content_markup += "<div id=\"encounter_spawn_collection\" "
                          "class=\"data_object_collection smalls_refresh\" "
                          "onrefresh=\"encounter_spawns_refresh()\">"
                          "<div class=\"data_collection_header encounter_spawn_header\">"
                          "<span>Creature</span><span>CR</span><span>Single</span>"
                          "</div><div class=\"data_collection_summary managed_list_title\" "
                          "data-list-id=\"data.encounter.spawns\"></div>"
                          "<div class=\"data_collection_rows encounter_spawn_rows managed_list_rows\" "
                          "tabindex=\"0\" data-checkbox-cell=\"2\" "
                          "data-list-id=\"data.encounter.spawns\" "
                          "data-empty-text=\"This encounter has no spawn entries.\"></div>"
                          "<div class=\"data_collection_action_bar\">"
                          "<button id=\"encounter_spawn_remove\" type=\"button\" "
                          "class=\"data_collection_action remove\" title=\"Remove selected spawn\" "
                          "onclick=\"remove_selected_encounter_spawn()\">"
                          "<span class=\"data_collection_action_mark horizontal\"></span>"
                          "</button></div></div>";
    } else if (object_type == nw::ObjectType::sound
        && state.object_workbench_surface == ObjectWorkbenchSurface::sounds) {
        if (state.appearance_view.sound_resource_selector_open) {
            append_sound_resource_selector_markup(content_markup, state.appearance_view);
        } else {
            content_markup += "<div id=\"sound_resource_collection\" "
                              "class=\"data_object_collection smalls_refresh\" "
                              "onrefresh=\"sound_resources_refresh()\">"
                              "<div class=\"data_collection_header sound_resource_header\">"
                              "<span>Resource</span></div>"
                              "<div class=\"data_collection_summary managed_list_title\" "
                              "data-list-id=\"data.sound.resources\"></div>"
                              "<div id=\"sound_resource_rows\" "
                              "class=\"data_collection_rows sound_resource_rows managed_list_rows\" "
                              "tabindex=\"0\" "
                              "data-list-id=\"data.sound.resources\" "
                              "data-empty-text=\"This sound object has no sound resources.\"></div>"
                              "<div class=\"data_collection_action_bar\">"
                              "<button id=\"sound_resource_remove\" type=\"button\" "
                              "class=\"data_collection_action remove\" title=\"Remove selected sound resource\" "
                              "onclick=\"remove_selected_sound_resource()\">"
                              "<span class=\"data_collection_action_mark horizontal\"></span></button>"
                              "<button id=\"sound_resource_add\" type=\"button\" "
                              "class=\"data_collection_action add\" title=\"Add sound resource\">"
                              "<span class=\"data_collection_action_mark horizontal\"></span>"
                              "<span class=\"data_collection_action_mark vertical\"></span>"
                              "</button></div></div>";
        }
    } else if (object_type == nw::ObjectType::store
        && state.object_workbench_surface == ObjectWorkbenchSurface::store_inventory) {
        content_markup += "<div id=\"store_inventory_collection\" "
                          "class=\"data_object_collection smalls_refresh\" "
                          "onrefresh=\"store_inventory_refresh()\">"
                          "<div class=\"store_inventory_drop_targets\">"
                          "<div id=\"store_inventory_drop_0\" class=\"store_inventory_drop_target\" "
                          "data-category=\"0\">Armor</div>"
                          "<div id=\"store_inventory_drop_1\" class=\"store_inventory_drop_target\" "
                          "data-category=\"1\">Misc</div>"
                          "<div id=\"store_inventory_drop_2\" class=\"store_inventory_drop_target\" "
                          "data-category=\"2\">Potions</div>"
                          "<div id=\"store_inventory_drop_3\" class=\"store_inventory_drop_target\" "
                          "data-category=\"3\">Rings</div>"
                          "<div id=\"store_inventory_drop_4\" class=\"store_inventory_drop_target\" "
                          "data-category=\"4\">Weapons</div>"
                          "</div>"
                          "<div class=\"data_collection_header store_inventory_header\">"
                          "<span>Category</span><span>Item</span><span>Resref</span><span>Stack</span>"
                          "</div><div class=\"data_collection_summary managed_list_title\" "
                          "data-list-id=\"data.store.inventory\"></div>"
                          "<div class=\"data_collection_rows store_inventory_rows managed_list_rows\" "
                          "tabindex=\"0\" "
                          "data-list-id=\"data.store.inventory\" "
                          "data-scroll-selected=\"true\" "
                          "data-empty-text=\"This store has no inventory items.\"></div>"
                          "<div class=\"data_collection_action_bar\">";
        const auto target = object_workbench_target(state, workspace);
        if (target.area_tab || (target.external && target.preview_tab)) {
            content_markup += "<button class=\"store_inventory_edit data_collection_action panel_edit_button\" "
                              "type=\"button\" title=\"";
            content_markup += workspace.read_only ? "Inspect selected item" : "Edit selected item";
            content_markup += "\"><span class=\"panel_edit_icon\"><span class=\"panel_edit_cap\"></span>"
                              "<span class=\"panel_edit_body\"></span><span class=\"panel_edit_tip\"></span></span></button>";
        }
        content_markup += "<button id=\"store_inventory_remove\" type=\"button\" class=\"data_collection_action remove\"";
        content_markup += workspace.read_only ? " disabled title=\"Read-only inspection\"" : " title=\"Remove selected inventory item\"";
        content_markup += " onclick=\"remove_selected_store_item()\">"
                          "<span class=\"data_collection_action_mark horizontal\"></span>"
                          "</button></div></div>";
    } else {
        const bool weather = area_properties && state.object_workbench_surface == ObjectWorkbenchSurface::weather;
        if (weather) { append_area_weather_controls(content_markup); }
        content_markup += "<div class=\"property_tree_header\">";
        if (weather) {
            content_markup += "<span id=\"precipitation_preview\"></span>";
        }
        content_markup += weather ? "<span class=\"property_tree_header_name\">Saved settings</span>"
                                  : "<span class=\"property_tree_header_name\">Field</span>";
        content_markup += "<span class=\"property_tree_header_value\">Value</span>";
        content_markup += "<span id=\"property_tree_count\" class=\"property_tree_count\">";
        if (active_object_details_matches_tab(state, workspace)) {
            content_markup += std::to_string(active_details_row_count(state, workspace));
        }
        content_markup += "</span></div><div id=\"property_tree_rows\" class=\"property_tree_rows\"></div>";
    }
    if (state.object_workbench_surface != ObjectWorkbenchSurface::locstring) {
        content_markup += "<div id=\"object_details_combobox_popup\" "
                          "class=\"combobox_options combobox_popup "
                          "object_details_combobox_popup\"></div>";
    }
    content_markup += "</div>";
}

void clear_object_workbench_children(ObjectWorkbenchViewState& state)
{
    state.creature_view.creature_class_presentation = {};
    clear_active_creature_feats(state.creature_view);
    clear_active_creature_spells(state.creature_view);
    clear_active_creature_inventory(state.inventory_view);
    clear_active_appearances(state.appearance_view);
    clear_active_sound_catalog(state.appearance_view);
}

void activate_object_workbench(ObjectWorkbenchViewState& state, ObjectHandle object, std::string_view tab_id)
{
    clear_object_workbench_snapshots(state);
    clear_object_workbench_children(state);
    state.active_object_tab_id = tab_id;
    state.object_workbench_surface = default_object_workbench_surface();
    rebuild_object_workbench_snapshots(state, object);
}

std::optional<WorkbenchTextSelection> selected_object_workbench_text(const ObjectWorkbenchViewState& state)
{
    if (!state.object_details.external || state.object_details.status != ObjectDetailsStatus::ready
        || !state.object_details_publication || state.object_workbench_surface != ObjectWorkbenchSurface::locstring
        || !state.locstring_row || *state.locstring_row >= state.object_details.rows.size()) { return std::nullopt; }
    const auto& row = state.object_details.rows[*state.locstring_row];
    const auto language = state.locstring_language.value_or(state.toolset_language);
    if (row.kind != ObjectDetailsRowKind::value || row.editor != ObjectDetailsEditorKind::locstring
        || row.authored_field <= 0 || Language::to_string(language).empty()) { return std::nullopt; }
    return WorkbenchTextSelection{state.object_details.object, row.authored_field, language, state.locstring_feminine};
}

std::optional<BrowserTextSelection> selected_object_workbench_assignment(const ObjectWorkbenchViewState& state)
{
    const auto selected = selected_object_workbench_text(state);
    if (!selected) { return std::nullopt; }
    const auto& row = state.object_details.rows[*state.locstring_row];
    const auto name = state.object_details.text_view(row.authored_assignment);
    if (name.empty()) { return std::nullopt; }
    return BrowserTextSelection{selected->owner, std::string{name},
        state.locstring_language ? Language::to_runtime_id(*state.locstring_language, state.locstring_feminine) : UINT32_MAX,
        state.object_details_publication};
}

bool restore_object_workbench_assignment(ObjectWorkbenchViewState& state, const BrowserTextSelection& selection)
{
    if (!state.object_details.external || state.object_details.status != ObjectDetailsStatus::ready
        || !state.object_details_publication || state.object_details.object != selection.owner
        || selection.field.empty()) { return false; }
    const auto [language, feminine] = Language::to_base_id(selection.translation);
    if (selection.translation != UINT32_MAX && Language::to_string(language).empty()) { return false; }
    for (size_t i = 0; i < state.object_details.rows.size(); ++i) {
        const auto& row = state.object_details.rows[i];
        if (row.kind != ObjectDetailsRowKind::value || row.editor != ObjectDetailsEditorKind::locstring
            || row.authored_field <= 0 || state.object_details.text_view(row.authored_assignment) != selection.field) { continue; }
        state.locstring_row = static_cast<uint32_t>(i);
        state.locstring_language = selection.translation == UINT32_MAX ? std::nullopt : std::optional{language};
        state.locstring_feminine = selection.translation != UINT32_MAX && feminine;
        state.locstring_received.reset();
        state.locstring_publication = 0;
        state.locstring_authoring = {};
        state.locstring_authoring_installed = 0;
        state.locstring_text_before.clear();
        state.locstring_diagnostic.clear();
        state.locstring_choose_source = false;
        state.object_workbench_surface = ObjectWorkbenchSurface::locstring;
        state.locstring_panel_rendered = false;
        return true;
    }
    return false;
}

void advance_object_workbench_authoring(ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    BrowserAuthoring& authoring, uint64_t now)
{
    const auto selected = active_object_details_matches_tab(state, workspace)
        ? selected_object_workbench_assignment(state)
        : std::nullopt;
    const bool was_editable = state.locstring_authoring.editable;
    const bool selection_changed = selected != state.locstring_authoring.selection;
    const auto previous_request = state.locstring_authoring.request;
    std::string error;
    if (!advance_browser_text_editor(authoring, selected, state.locstring_authoring, now, error)) {
        state.locstring_diagnostic = error;
    }
    if (was_editable != state.locstring_authoring.editable || previous_request != state.locstring_authoring.request) {
        state.locstring_panel_rendered = false;
    }
    if (selection_changed || previous_request != state.locstring_authoring.request) { state.locstring_authoring_installed = 0; }
    if (selected && authoring.phase != BrowserAuthoringPhase::disabled) {
        std::string_view diagnostic = error.empty() ? std::string_view{authoring.diagnostic} : std::string_view{error};
        if (authoring.pending && authoring.phase != BrowserAuthoringPhase::failed) {
            diagnostic = "Waiting for server confirmation...";
        } else if (authoring.outcome && authoring.outcome->outcome.status == server::WorkspaceOutcomeStatus::rejected) {
            // Recapture clears the session's transient diagnostic, not the
            // retained receipt. Keep rejection visible until the next attempt.
            diagnostic = authoring.outcome->outcome.diagnostic;
            if (diagnostic.empty()) { diagnostic = "The server rejected the last edit"; }
        } else if (authoring.outcome && authoring.outcome->outcome.status == server::WorkspaceOutcomeStatus::not_committed) {
            diagnostic = authoring.outcome->outcome.diagnostic;
            if (diagnostic.empty()) { diagnostic = "The last edit was not committed; review current values before retrying"; }
        }
        if (state.locstring_diagnostic != diagnostic) {
            state.locstring_diagnostic = diagnostic;
            state.locstring_panel_rendered = false;
        }
    }
    // Install captured values once; never overwrite a user's in-progress draft
    // every frame. Selecting another publication always acquired a new request.
    if (!state.locstring_authoring.editable || state.locstring_authoring_installed == state.locstring_authoring.request
        || !state.locstring_received || state.locstring_received->selection != selected_object_workbench_text(state)
        || state.locstring_publication != state.object_details_publication) { return; }
    const auto& captured = authoring.captured->assignments;
    auto& value = *state.locstring_received;
    if (selected->translation == UINT32_MAX) {
        const auto reference = captured.strrefs[0].expected;
        if (value.reference.value_or(UINT32_MAX) != reference) { value.resolved.clear(); }
        value.reference = reference == UINT32_MAX ? std::nullopt : std::optional{reference};
    } else {
        value.text = captured.localized[0].expected;
        value.present = captured.localized[0].expected_present;
    }
    state.locstring_authoring_installed = state.locstring_authoring.request;
    state.locstring_panel_rendered = false;
}

bool publish_object_workbench_inspections(std::span<const ObjectInspection> input,
    std::string_view title, ObjectWorkbenchViewState& output, const WorkspaceState& workspace, std::string& error)
{
    ERRARE("[client/workbench] publish inspection count {}", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= 1, "Only one displayed workbench inspection is supported");
        if (input.empty()) {
            if (output.object_details.external) {
                clear_object_workbench_snapshots(output);
                clear_object_workbench_children(output);
                output.active_object_tab_id.clear();
            }
            return true;
        }
        require_with_context(input[0].selection.surface == ObjectInspectionSurface::details,
            "External workbench requires the Details inspection");
        ObjectDetailsSnapshot next;
        if (!build_inspection_details(input, {&next, 1}, error)) { return false; }
        return publish_object_workbench_details(std::move(next), title, output, workspace, error);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool retire_object_workbench_details(ObjectWorkbenchViewState& output, std::string& error)
{
    ERRARE("[client/workbench] retire Details owner {} publication {}",
        output.object_details.object.to_ull(), output.object_details_publication);
    error.clear();
    try {
        require_with_context(output.object_details.external && output.object_details.status == ObjectDetailsStatus::ready,
            "Details retirement requires a ready external snapshot");
        require_with_context(output.object_details_publication && output.object_details_publication != UINT64_MAX,
            "Details retirement requires an available publication counter");
        for (auto& row : output.object_details.rows) {
            row.editor = ObjectDetailsEditorKind::read_only;
            row.authored_field = 0;
            row.authored_assignment = {};
            row.authored_schema = row.authored_member = 0;
            row.authored_choice_source = 0;
            row.authored_choice_property = 0;
        }
        output.object_details.comment.editable = false;
        output.object_details.comment.authored_assignment = {};
        output.precipitation_preview.reset();
        ++output.object_details_publication;
        clear_object_details_combobox_state(output);
        output.locstring_received.reset();
        output.locstring_publication = 0;
        output.locstring_diagnostic.clear();
        output.locstring_choose_source = false;
        output.locstring_row.reset();
        if (output.object_workbench_surface == ObjectWorkbenchSurface::locstring) { output.object_workbench_surface = ObjectWorkbenchSurface::details; }
        invalidate_details_render(output);
        output.locstring_panel_rendered = false;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_object_workbench_details(ObjectDetailsSnapshot next,
    std::string_view title, ObjectWorkbenchViewState& output, const WorkspaceState& workspace, std::string& error)
{
    const auto* tab = workspace.active_tab();
    ERRARE("[client/workbench] publish Details owner {} title bytes {} active tab '{}'",
        next.object.to_ull(), title.size(), tab ? std::string_view{tab->id} : std::string_view{});
    error.clear();
    try {
        require_with_context(next.external && next.status == ObjectDetailsStatus::ready,
            "Details publication requires a validated external snapshot");
        require_with_context(workspace.read_only && active_tab_has_object_workbench(tab) && !tab->id.empty(),
            "External workbench requires an active read-only workbench tab");
        require_with_context(title.size() <= object_inspection_text_limit && title.find('\0') == title.npos,
            "Invalid external workbench title size or NUL");
        require_with_context(output.object_details_publication != UINT64_MAX, "External workbench publication counter exhausted");
        std::string next_title{title}, next_tab{tab->id}, next_resource{tab->detail};
        (void)nlohmann::json(next_title).dump(); // Existing strict UTF-8 validation.
        const bool same_owner = output.object_details.external && output.object_details.object == next.object
            && output.active_object_tab_id == next_tab && output.object_resource == next_resource;
        if (!same_owner) {
            clear_object_workbench_snapshots(output);
            clear_object_workbench_children(output);
            // Empty child states cannot fall back to a colliding native owner
            // while their independently admitted server data is still pending.
            output.object_variables.object = next.object;
            output.object_variables.read_only = true;
            auto& creature = output.creature_view;
            creature.creature_class_presentation.object = next.object;
            creature.creature_class_presentation.read_only = true;
            creature.creature_feats.object = next.object;
            creature.creature_feats.read_only = true;
            creature.creature_spells.object = next.object;
            creature.creature_spells.read_only = true;
            output.inventory_view.creature_inventory.object = next.object;
            output.inventory_view.creature_inventory.read_only = true;
            output.appearance_view.appearance_object = next.object;
            output.appearance_view.external = true;
        }
        // A row index is meaningful only within its Details publication,
        // including while its choice request is still loading.
        clear_object_details_combobox_state(output);
        output.locstring_received.reset();
        output.locstring_publication = 0;
        output.locstring_diagnostic.clear();
        output.locstring_choose_source = false;
        output.locstring_row.reset();
        if (output.object_workbench_surface == ObjectWorkbenchSurface::locstring) { output.object_workbench_surface = ObjectWorkbenchSurface::details; }
        output.object_details = std::move(next);
        output.object_title = std::move(next_title);
        output.object_resource = std::move(next_resource);
        output.active_object_tab_id = std::move(next_tab);
        output.precipitation_preview.reset();
        ++output.object_details_publication;
        invalidate_details_render(output);
        output.locstring_panel_rendered = false;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

ObjectHandle displayed_area_workbench_object(const ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ObjectHandle placed_selection)
{
    const auto* tab = workspace.active_tab();
    if (tab && tab->kind == WorkspaceTabKind::area && state.active_object_tab_id == tab->id
        && state.inventory_item_area == tab->document.object() && !state.inventory_item_parents.empty()
        && state.inventory_item_parents.front().object == placed_selection
        && kernel::objects().valid(state.object_details.object)) {
        return state.object_details.object;
    }
    return placed_selection;
}

namespace {
auto placed_item_owner_row(std::span<const PlacedItemOwnerRow> rows, ObjectHandle object)
{
    return std::ranges::find_if(rows, [object](const auto& row) { return row.object == object; });
}

size_t attached_inventory_item_depth(const ObjectWorkbenchViewState& state,
    std::span<const PlacedItemOwnerRow> rows)
{
    size_t depth = 0;
    uint32_t parent = UINT32_MAX;
    // Snapshot parents precede children, so validate the path in one pass.
    for (uint32_t index = 0; index < rows.size(); ++index) {
        const auto object = depth < state.inventory_item_parents.size()
            ? state.inventory_item_parents[depth].object
            : state.object_details.object;
        if (rows[index].object != object) { continue; }
        if (rows[index].parent != parent) { return depth; }
        parent = index;
        if (++depth > state.inventory_item_parents.size()) { break; }
    }
    return depth;
}

void restore_inventory_item_parent(ObjectWorkbenchViewState& state, size_t index)
{
    auto parents = std::move(state.inventory_item_parents);
    const auto area = state.inventory_item_area;
    const auto parent = parents[index];
    parents.resize(index);
    // Copy the tab ID: activation writes its own string.
    const auto tab_id = state.active_object_tab_id;
    activate_object_workbench(state, parent.object, tab_id);
    state.inventory_item_parents = std::move(parents);
    state.inventory_item_area = state.inventory_item_parents.empty() ? ObjectHandle{} : area;
    state.object_workbench_surface = parent.surface;
    rebuild_workbench_surface(state, parent.object);
    const auto& inventory = state.inventory_view.creature_inventory;
    state.inventory_view.creature_inventory_page = parent.page >= 0 && parent.page < inventory.page_count ? parent.page : 0;
    // Returning after undo/removal must not select a different row at an old index.
    const auto selected = std::ranges::find_if(inventory.inventory,
        [&](const auto& row) { return row.item == parent.selected_item; });
    state.inventory_view.creature_inventory_selection = selected == inventory.inventory.end()
        ? -1
        : static_cast<int32_t>(selected->source_index);
}
} // namespace

bool reconcile_inventory_item_navigation(ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    std::span<const PlacedItemOwnerRow> rows)
{
    if (state.inventory_item_parents.empty()) { return false; }
    const auto* tab = workspace.active_tab();
    const auto depth = tab && tab->kind == WorkspaceTabKind::area
            && state.active_object_tab_id == tab->id && state.inventory_item_area == tab->document.object()
        ? attached_inventory_item_depth(state, rows)
        : 0;
    if (depth == state.inventory_item_parents.size() + 1) { return false; }
    if (depth != 0) {
        restore_inventory_item_parent(state, depth - 1);
    } else {
        const auto tab_id = state.active_object_tab_id;
        activate_object_workbench(state, ObjectHandle{}, tab_id);
    }
    return true;
}

bool refresh_object_workbench_snapshots(ObjectWorkbenchViewState& state, ObjectHandle object)
{
    if (state.object_details.external || object != state.object_details.object || state.object_details.status != ObjectDetailsStatus::ready) {
        return false;
    }
    rebuild_object_workbench_snapshots(state, object);
    return true;
}
std::optional<ObjectWorkbenchCommandClick> capture_object_workbench_command_click(
    Rml::Element* hit, const ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    uint64_t module_generation)
{
    ObjectWorkbenchCommandClick click;
    const auto finish = [&] {
        if (state.object_details.external && !(click.kind == ObjectWorkbenchCommandKind::encounter_spawn_single && click.list_publication)
            && !((click.kind == ObjectWorkbenchCommandKind::variable_remove || click.kind == ObjectWorkbenchCommandKind::variable_add || click.kind == ObjectWorkbenchCommandKind::variable_type) && click.variables_publication)
            && (!click.authored_schema || !click.authored_member || (click.kind != ObjectWorkbenchCommandKind::boolean && click.kind != ObjectWorkbenchCommandKind::integer_step && click.kind != ObjectWorkbenchCommandKind::door_state))) { click.kind = ObjectWorkbenchCommandKind::none; }
        if (click.kind != ObjectWorkbenchCommandKind::none) {
            click.object = state.object_details.object;
            click.module_generation = module_generation;
            click.tab_id = workspace.active_tab_id();
        }
        return std::move(click);
    };
    const auto args = [&](std::initializer_list<std::string> values) {
        click.args.reserve(values.size());
        for (const auto& value : values) {
            click.args.push_back(CommandArg::positional_string(value));
        }
    };
    if (auto* checkbox = find_ancestor_with_class(hit, "managed_list_checkbox")) {
        auto* row = find_ancestor_with_class(checkbox, "managed_list_row");
        if (!row || row->GetAttribute<Rml::String>("data-list-id", "") != "data.encounter.spawns") {
            return std::nullopt;
        }
        click.release_phase = ClientRmlForwardPhase::after_native;
        const auto current = parse_decimal_int32(checkbox->GetAttribute<Rml::String>("data-current", ""));
        if (current && (*current == 0 || *current == 1)) {
            click.kind = ObjectWorkbenchCommandKind::encounter_spawn_single;
            if (state.object_details.external) {
                click.list_generation = ui_v1_host().generation();
                click.list_publication = ui_v1_host().publication("data.encounter.spawns");
                if (row->GetAttribute<Rml::String>("data-list-generation", "") != std::to_string(click.list_generation)
                    || row->GetAttribute<Rml::String>("data-list-publication", "") != std::to_string(click.list_publication)) { return std::nullopt; }
            }
            args({row->GetAttribute<Rml::String>("data-key", ""),
                row->GetAttribute<Rml::String>("data-index", ""),
                std::to_string(*current), std::to_string(1 - *current)});
        }
        return finish();
    }
    Rml::Element* add = nullptr;
    for (auto* cursor = hit; cursor; cursor = cursor->GetParentNode()) {
        if (cursor->GetId() == "object_variable_add") {
            add = cursor;
            break;
        }
    }
    if (add) {
        if (state.object_details.external) {
            if (!workspace.read_only || !active_object_variables_match_tab(state, workspace)
                || !state.object_variables_publication
                || add->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_variables_publication)) { return std::nullopt; }
            click.variables_publication = state.object_variables_publication;
        } else if (workspace.read_only || state.object_variables.read_only) {
            return std::nullopt;
        }
        click.kind = ObjectWorkbenchCommandKind::variable_add;
        click.release_phase = ClientRmlForwardPhase::before_native;
        return finish();
    }
    if (auto* remove = find_ancestor_with_class(hit, "object_variable_remove")) {
        if (state.object_details.external) {
            if (!workspace.read_only || !active_object_variables_match_tab(state, workspace)
                || !state.object_variables_publication
                || remove->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_variables_publication)) { return std::nullopt; }
            click.variables_publication = state.object_variables_publication;
        } else if (workspace.read_only || state.object_variables.read_only) {
            return std::nullopt;
        }
        click.kind = ObjectWorkbenchCommandKind::variable_remove;
        click.release_phase = ClientRmlForwardPhase::before_native;
        args({remove->GetAttribute<Rml::String>("data-name", ""),
            remove->GetAttribute<Rml::String>("data-type", "")});
        return finish();
    }
    if (auto* type = find_ancestor_with_class(hit, "object_variable_type")) {
        if (state.object_details.external) {
            if (!workspace.read_only || !active_object_variables_match_tab(state, workspace)
                || !state.object_variables_publication
                || type->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_variables_publication)) { return std::nullopt; }
            click.variables_publication = state.object_variables_publication;
        } else if (workspace.read_only || state.object_variables.read_only) {
            return std::nullopt;
        }
        click.release_phase = ClientRmlForwardPhase::before_native;
        const auto current_text = type->GetAttribute<Rml::String>("data-type", "");
        const auto current = parse_decimal_int32(current_text);
        if (current && *current >= 1 && *current <= 3) {
            click.kind = ObjectWorkbenchCommandKind::variable_type;
            args({type->GetAttribute<Rml::String>("data-name", ""), current_text,
                std::to_string(*current == 3 ? 1 : *current + 1)});
        }
        return finish();
    }
    auto* control = find_ancestor_with_class(hit, "object_details_integer_step");
    auto kind = ObjectWorkbenchCommandKind::integer_step;
    if (!control) {
        control = find_ancestor_with_class(hit, "object_details_boolean");
        kind = ObjectWorkbenchCommandKind::boolean;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "object_details_cycle_state");
        kind = ObjectWorkbenchCommandKind::door_state;
    }
    if (!control) { return std::nullopt; }
    click.release_phase = kind == ObjectWorkbenchCommandKind::integer_step
        ? ClientRmlForwardPhase::before_native
        : ClientRmlForwardPhase::after_native;
    const auto row_index = parse_decimal_int32(control->GetAttribute<Rml::String>("data-row", ""));
    const auto current = parse_decimal_int32(control->GetAttribute<Rml::String>("data-current", ""));
    if (!row_index || *row_index < 0 || !current || !active_object_details_matches_tab(state, workspace)
        || static_cast<size_t>(*row_index) >= state.object_details.rows.size()) {
        return finish();
    }
    const auto& row = state.object_details.rows[static_cast<size_t>(*row_index)];
    if (row.kind != ObjectDetailsRowKind::value || row.edit_value != *current) { return finish(); }
    int32_t desired = 0;
    if (kind == ObjectWorkbenchCommandKind::integer_step) {
        const auto delta = parse_decimal_int32(control->GetAttribute<Rml::String>("data-delta", ""));
        if (!delta || (*delta != -1 && *delta != 1) || row.editor != ObjectDetailsEditorKind::integer
            || (*delta < 0 ? row.edit_value <= row.edit_min : row.edit_value >= row.edit_max)) {
            return finish();
        }
        desired = *current + *delta;
    } else if (kind == ObjectWorkbenchCommandKind::boolean) {
        if ((*current != 0 && *current != 1)
            || (row.editor != ObjectDetailsEditorKind::boolean
                && row.editor
                    != ObjectDetailsEditorKind::area_weather_boolean)) {
            return finish();
        }
        desired = 1 - *current;
    } else {
        if (*current < 0 || *current > 2 || row.editor != ObjectDetailsEditorKind::door_state) { return finish(); }
        desired = (*current + 1) % 3;
    }
    if (state.object_details.external) {
        if (control->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_details_publication)) { return finish(); }
        click.details_publication = state.object_details_publication;
        click.authored_schema = row.authored_schema;
        click.authored_member = row.authored_member;
    }
    click.kind = kind;
    click.property = ObjectWorkbenchCommandRow{
        .propset_type = row.propset_type,
        .field_index = row.field_index,
        .element_index = row.element_index,
        .row = static_cast<uint32_t>(*row_index),
        .current = *current,
        .editor = row.editor,
    };
    args({std::to_string(*row_index), std::to_string(*current), std::to_string(desired)});
    return finish();
}

bool close_active_smalls_selector(Rml::ElementDocument* document)
{
    if (!document) { return false; }
    Rml::ElementList selectors;
    document->GetElementsByClassName(selectors, "smalls_selector");
    for (auto* selector : selectors) {
        if (!selector->IsClassSet("active")) { continue; }
        Rml::ElementList close_buttons;
        selector->GetElementsByClassName(close_buttons, "smalls_selector_close");
        if (!close_buttons.empty()) { return close_buttons.front()->DispatchEvent("click", {}); }
    }
    return false;
}

std::optional<ObjectWorkbenchSurfaceClick> capture_object_workbench_surface_click(Rml::Element* hit)
{
    auto* control = find_ancestor_with_class(hit, "object_workbench_tab");
    if (!control) {
        control = find_ancestor_with_class(hit, "object_workbench_surface_button");
    }
    if (!control) { return std::nullopt; }
    const auto row_value = parse_decimal_int32(
        control->GetAttribute<Rml::String>("data-row", ""));
    return ObjectWorkbenchSurfaceClick{
        .surface = object_workbench_surface_from_name(control->GetAttribute<Rml::String>("data-surface", "")),
        .row = row_value && *row_value >= 0
            ? std::optional{static_cast<uint32_t>(*row_value)}
            : std::nullopt,
    };
}

bool apply_object_workbench_surface_click(ObjectWorkbenchSurfaceClick& click,
    ObjectWorkbenchViewState& state, Rml::ElementDocument* document, ToolsetBackend& backend)
{
    if (!std::exchange(click.pending, false)) { return false; }
    close_object_details_combobox(document, state);
    clear_creature_spell_filter(state.creature_view);
    clear_color_editor(state.appearance_view);
    (void)close_active_smalls_selector(document);
    close_appearance_selector(state.appearance_view);
    close_sound_resource_selector(state.appearance_view);
    if (click.surface == ObjectWorkbenchSurface::locstring && (click.details_publication || state.object_details.external)) {
        if (!state.object_details.external || click.owner != state.object_details.object
            || click.details_publication != state.object_details_publication || !click.row
            || *click.row >= state.object_details.rows.size() || click.authored_field <= 0
            || state.object_details.rows[*click.row].authored_field != click.authored_field) { return false; }
    }
    const auto type = state.object_details.object.type;
    bool allowed = false;
    if (click.surface) {
        switch (*click.surface) {
        case ObjectWorkbenchSurface::details:
            allowed = true;
            break;
        case ObjectWorkbenchSurface::locstring:
            allowed = click.row && *click.row < state.object_details.rows.size()
                && state.object_details.rows[*click.row].editor
                    == ObjectDetailsEditorKind::locstring;
            break;
        case ObjectWorkbenchSurface::sheet:
        case ObjectWorkbenchSurface::classes:
        case ObjectWorkbenchSurface::feats:
        case ObjectWorkbenchSurface::spells:
            allowed = type == ObjectType::creature;
            break;
        case ObjectWorkbenchSurface::variables:
            allowed = type != ObjectType::invalid;
            break;
        case ObjectWorkbenchSurface::haks:
            allowed = type == ObjectType::module && !backend.current_project_dir().empty();
            break;
        case ObjectWorkbenchSurface::appearance:
            allowed = appearance_catalog_kind(type).has_value() || type == ObjectType::door || type == ObjectType::item;
            break;
        case ObjectWorkbenchSurface::item_properties:
            allowed = type == ObjectType::item;
            break;
        case ObjectWorkbenchSurface::inventory:
            allowed = object_has_grid_inventory(type);
            break;
        case ObjectWorkbenchSurface::spawns:
            allowed = type == ObjectType::encounter;
            break;
        case ObjectWorkbenchSurface::sounds:
            allowed = type == ObjectType::sound;
            break;
        case ObjectWorkbenchSurface::store_inventory:
            allowed = type == ObjectType::store;
            break;
        case ObjectWorkbenchSurface::weather:
            allowed = type == ObjectType::area;
            break;
        case ObjectWorkbenchSurface::comments:
            allowed = type != ObjectType::invalid;
            break;
        default:
            break;
        }
    }
    if (allowed) {
        if (*click.surface == ObjectWorkbenchSurface::locstring) {
            const auto& row = state.object_details.rows[*click.row];
            if (state.object_details.external) {
                state.locstring_language = state.toolset_language;
                state.locstring_choose_source = true;
                state.locstring_received.reset();
                state.locstring_diagnostic = "Loading text...";
            } else {
                const auto current = read_object_locstring(kernel::runtime(),
                    {state.object_details.object, row.locstring_storage, row.propset_type, row.field_index});
                if (!current) { return false; }
                state.locstring_language = current->strref() != UINT32_MAX ? std::nullopt : std::optional<LanguageID>{state.toolset_language};
            }
            state.locstring_row = click.row;
            state.locstring_feminine = false;
        }
        if (state.object_workbench_surface != *click.surface && type == ObjectType::area) {
            state.details_list.set_scroll_top(0);
        }
        state.object_workbench_surface = *click.surface;
        state.locstring_panel_rendered = false;
        rebuild_workbench_surface(state, state.object_details.object);
        if (!state.object_details.external && *click.surface == ObjectWorkbenchSurface::appearance && appearance_catalog_kind(type)) {
            rebuild_active_appearances(state.appearance_view, backend.module_generation(), state.object_details.object);
        }
    }
    invalidate_details_render(state);
    return true;
}

namespace {
Rml::Element* combo_ancestor_with_id(Rml::Element* hit, const char* id)
{
    for (auto* element = hit; element; element = element->GetParentNode()) {
        if (element->GetId() == id) { return element; }
    }
    return nullptr;
}

bool current_command_property_matches(ObjectHandle object, const ObjectWorkbenchCommandRow& property)
{
    ObjectDetailsSnapshot current;
    build_object_details(kernel::runtime(), object, current);
    if (current.status != ObjectDetailsStatus::ready || property.row >= current.rows.size()) { return false; }
    const auto& row = current.rows[property.row];
    return row.kind == ObjectDetailsRowKind::value && row.editor == property.editor
        && row.propset_type == property.propset_type && row.field_index == property.field_index
        && row.element_index == property.element_index && row.edit_value == property.current;
}
} // namespace

CommandResult submit_workbench_class_commands(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    WorkspaceState& workspace, ToolsetBackend& backend, ShellController& shell,
    const CommandInvocation& invocation, CommandContext& context)
{
    if (invocation.command_id != "object.creature.add_class") {
        return submit_creature_class_level_commands(state.creature_view, object_workbench_target(state, workspace),
            workspace, backend, shell, invocation, context);
    }
    const auto reject = [] { return CommandResult{CommandStatus::rejected, "Load Classes with an available slot and finish any pending edit; usage: object.creature.add_class", CommandOutputChannel::warn}; };
    const auto& classes = state.creature_view.creature_class_presentation;
    auto* authoring = backend.server_authoring();
    if (!doc || !invocation.args.empty() || !classes.read_only || !state.object_details.external
        || classes.available_slots.empty() || !authoring || authoring->phase != BrowserAuthoringPhase::ready
        || authoring->pending || !authoring->outgoing.empty() || authoring->integer_edit || authoring->array_edit
        || authoring->string_edit || authoring->spatial_edit || authoring->variable_edit || authoring->tile_edit
        || authoring->placement_edit || authoring->member_edit) { return reject(); }
    auto* field = doc->GetElementById("creature_class_field_" + std::to_string(classes.available_slots.front().slot));
    if (!field) { return reject(); }
    auto click = capture_object_workbench_combo_click(field, state, workspace, backend.module_generation(), kernel::resman().generation());
    if (!click || apply_object_workbench_combo_click(*click, doc, state, workspace, backend, shell, context) != ObjectWorkbenchComboEffect::class_opened) { return reject(); }
    return {CommandStatus::success, "Choose a class from the open Classes menu", CommandOutputChannel::info};
}

std::optional<ObjectWorkbenchComboClick> capture_object_workbench_combo_click(Rml::Element* hit,
    const ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    uint64_t module_generation, uint64_t resource_generation)
{
    auto* control = find_ancestor_with_class(hit, "combobox_option");
    const bool option = control != nullptr;
    bool class_combo = option && state.creature_class_choice
        && combo_ancestor_with_id(control, "creature_class_options");
    bool details_combo = option && state.object_details_combobox.is_active()
        && combo_ancestor_with_id(control, "object_details_combobox_popup");
    if (!control) {
        control = find_ancestor_with_class(hit, "object_details_sound_position_field");
        details_combo = control != nullptr;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "object_locstring_source_field");
        details_combo = control != nullptr;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_class_select");
        class_combo = control != nullptr;
    }
    if (!control) { control = find_ancestor_with_class(hit, "creature_spell_filter_field"); }
    if (!control) { return std::nullopt; }
    ObjectWorkbenchComboClick click;
    const auto target = object_workbench_target(state, workspace);
    if (!active_object_matches_tab(state, workspace) || !workspace.active_tab()) { return click; }
    const bool remote_spell = !class_combo && !details_combo && state.creature_view.creature_spells.read_only;
    const bool remote_class = class_combo && state.creature_view.creature_class_presentation.read_only && state.object_details.external;
    const bool remote_text = details_combo && state.object_details.external && selected_object_workbench_text(state)
        && current_text_control(option ? combo_ancestor_with_id(control, "object_details_combobox_popup") : control, state);
    const bool remote_choice = details_combo && current_choice_control(option ? combo_ancestor_with_id(control, "object_details_combobox_popup") : control, state, option);
    if (!remote_spell && !remote_text && !remote_choice && !remote_class && (state.object_details.external || !kernel::objects().valid(target.object))) { return click; }
    if (option) {
        const auto value = parse_decimal_int32(control->GetAttribute<Rml::String>("data-key", ""));
        if (!value) { return click; }
        click.value = *value;
    }
    if (class_combo) {
        if (target.surface != ObjectWorkbenchSurface::classes
            || !active_creature_class_presentation_matches_tab(state.creature_view, target)) { return click; }
        if (option) {
            if (!current_creature_class_choice(state, workspace)) { return click; }
            if (remote_class) {
                const auto* popup = combo_ancestor_with_id(control, "creature_class_options");
                if (!popup || popup->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.creature_view.creature_class_publication)) { return click; }
            }
            click.class_choice = state.creature_class_choice;
        } else {
            const auto slot = parse_decimal_int32(control->GetAttribute<Rml::String>("data-slot", ""));
            if (!slot || *slot < 0) { return click; }
            if (remote_class) {
                const auto* row = find_creature_class_row(state.creature_view.creature_class_presentation, *slot);
                if (!row || !row->choice_source || row->choice_property <= 0) { return click; }
                click.class_choice = CreatureClassChoice{target.object, module_generation,
                    object_mutation_state().epoch, workspace.active_tab_id(), *slot, row->class_id, row->level, state.creature_view.creature_class_publication};
            } else {
                if (*slot >= 8) { return click; }
                const auto current = editable_creature_class_slots(kernel::runtime(), target.object);
                if (current.size() != 16 || current[2 * *slot] < 0 || current[2 * *slot + 1] <= 0) { return click; }
                click.class_choice = CreatureClassChoice{target.object, module_generation,
                    object_mutation_state().epoch, workspace.active_tab_id(), *slot, current[2 * *slot], current[2 * *slot + 1]};
            }
            click.field_id = control->GetId();
        }
        click.source_row = state.object_details_combobox_row;
        click.source_selection = state.object_details_combobox.selected_key();
        click.active = state.object_details_combobox.is_active();
        click.popup_visible = state.object_details_combobox.popup_visible();
        click.kind = option ? ObjectWorkbenchComboKind::class_select : ObjectWorkbenchComboKind::class_open;
    } else if (details_combo) {
        const auto row_index = option ? state.object_details_combobox_row
                                      : [&]() -> std::optional<uint32_t> {
            const auto row = parse_decimal_int32(control->GetAttribute<Rml::String>("data-row", ""));
            return row && *row >= 0 ? std::optional{static_cast<uint32_t>(*row)} : std::nullopt;
        }();
        if (!active_object_details_matches_tab(state, workspace)
            || !row_index || *row_index >= state.object_details.rows.size()) { return click; }
        const auto& row = state.object_details.rows[*row_index];
        const bool sound = row.editor == ObjectDetailsEditorKind::sound_position
            && state.object_workbench_surface == ObjectWorkbenchSurface::details
            && row.edit_value >= 0 && row.edit_value <= 2
            && (!option || (click.value >= 0 && click.value <= 2));
        std::optional<LanguageID> source_language;
        const bool locstring = row.editor == ObjectDetailsEditorKind::locstring
            && state.object_workbench_surface == ObjectWorkbenchSurface::locstring
            && state.locstring_row && *state.locstring_row == *row_index
            && (!option || locstring_source_language(click.value, source_language));
        if (row.kind != ObjectDetailsRowKind::value || (!sound && !locstring && !remote_choice)) { return click; }
        if (remote_choice) {
            click.choice_source = row.authored_choice_source;
            click.choice_property = row.authored_choice_property;
        }
        if (remote_text || remote_choice) {
            click.details_publication = state.object_details_publication;
            click.authored_field = row.authored_field;
            click.service_generation = kernel::services().generation();
        }
        click.property = ObjectWorkbenchCommandRow{.propset_type = row.propset_type, .field_index = row.field_index, .element_index = row.element_index, .row = *row_index, .current = row.edit_value, .editor = row.editor};
        click.source_row = state.object_details_combobox_row;
        click.source_selection = state.object_details_combobox.selected_key();
        click.active = state.object_details_combobox.is_active();
        click.popup_visible = state.object_details_combobox.popup_visible();
        click.kind = (sound || remote_choice)
            ? (option ? ObjectWorkbenchComboKind::sound_select : ObjectWorkbenchComboKind::sound_open)
            : (option ? ObjectWorkbenchComboKind::locstring_source_select
                      : ObjectWorkbenchComboKind::locstring_source_open);
        if (!option) { click.field_id = control->GetId(); }
    } else {
        const auto& creature = state.creature_view;
        if (option && !active_creature_spell_filter_matches_tab(creature, target)) { return click; }
        const auto field = option ? std::optional{creature.creature_spell_filter_field}
                                  : creature_spell_filter_field_from_name(control->GetAttribute<Rml::String>("data-filter", ""));
        if (!field || *field == CreatureSpellFilterField::none || !active_creature_spells_match_tab(creature, target)) { return click; }
        click.field = *field;
        click.source_field = creature.creature_spell_filter_field;
        click.selected_class = creature.creature_spells.selected_class;
        click.selected_metamagic = creature.creature_spells.selected_metamagic;
        click.level = creature.creature_spell_level;
        click.query = creature.creature_spell_query;
        click.source_selection = creature.creature_spell_combobox.selected_key();
        click.active = creature.creature_spell_combobox.is_active();
        click.popup_visible = creature.creature_spell_combobox.popup_visible();
        click.kind = option ? ObjectWorkbenchComboKind::spell_select : ObjectWorkbenchComboKind::spell_open;
        click.spell_generation = creature.creature_spell_generation;
        click.spell_read_only = creature.creature_spells.read_only;
        click.pending_spell_selection = creature.creature_spell_selection;
        click.service_generation = kernel::services().generation();
    }
    click.object = target.object;
    click.surface = target.surface;
    click.tab_id = workspace.active_tab_id();
    click.module_generation = module_generation;
    click.resource_generation = resource_generation;
    click.mutation_epoch = object_mutation_state().epoch;
    return click;
}

ObjectWorkbenchComboEffect apply_object_workbench_combo_click(ObjectWorkbenchComboClick& click,
    Rml::ElementDocument* doc, ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, ShellController& shell, const CommandContext& context)
{
    const auto kind = std::exchange(click.kind, ObjectWorkbenchComboKind::none);
    const auto target = object_workbench_target(state, workspace);
    const bool spell = kind == ObjectWorkbenchComboKind::spell_open || kind == ObjectWorkbenchComboKind::spell_select;
    const bool remote_spell = spell && click.spell_read_only;
    const bool remote_class = click.class_choice && click.class_choice->publication && state.object_details.external
        && state.creature_view.creature_class_presentation.read_only
        && (kind == ObjectWorkbenchComboKind::class_open || kind == ObjectWorkbenchComboKind::class_select);
    const bool remote_text = click.details_publication && (kind == ObjectWorkbenchComboKind::locstring_source_open || kind == ObjectWorkbenchComboKind::locstring_source_select);
    const bool remote_choice = click.details_publication && click.choice_source
        && (kind == ObjectWorkbenchComboKind::sound_open || kind == ObjectWorkbenchComboKind::sound_select);
    if (kind == ObjectWorkbenchComboKind::none || kind > ObjectWorkbenchComboKind::spell_select
        || click.surface > ObjectWorkbenchSurface::weather
        || click.field > CreatureSpellFilterField::metamagic || click.source_field > CreatureSpellFilterField::metamagic
        || !active_object_matches_tab(state, workspace) || target.object != click.object || target.surface != click.surface
        || workspace.active_tab_id() != click.tab_id || context.active_tab_id != click.tab_id || context.workspace != &workspace
        || backend.module_generation() != click.module_generation || kernel::resman().generation() != click.resource_generation) { return ObjectWorkbenchComboEffect::none; }
    if (remote_text) {
        const auto selected = selected_object_workbench_text(state);
        if (!workspace.read_only || !selected || selected->field != click.authored_field
            || state.object_details_publication != click.details_publication || !click.property
            || state.locstring_row != click.property->row || kernel::services().generation() != click.service_generation) { return ObjectWorkbenchComboEffect::none; }
    }
    if (remote_choice) {
        if (!workspace.read_only || !state.object_details.external || !click.property
            || state.object_details_publication != click.details_publication
            || !active_object_details_matches_tab(state, workspace) || click.property->row >= state.object_details.rows.size()
            || kernel::services().generation() != click.service_generation) { return ObjectWorkbenchComboEffect::none; }
        const auto& row = state.object_details.rows[click.property->row];
        if (row.editor != ObjectDetailsEditorKind::integer_choice || row.authored_choice_source != click.choice_source
            || row.authored_choice_property != click.choice_property || row.edit_value != click.property->current) { return ObjectWorkbenchComboEffect::none; }
    }
    if (!remote_spell && !remote_text && !remote_choice && !remote_class) {
        if (state.object_details.external || smalls_rmlui_host().active_object() != click.object || !kernel::objects().valid(click.object)) { return ObjectWorkbenchComboEffect::none; }
        if (kind != ObjectWorkbenchComboKind::locstring_source_open && kind != ObjectWorkbenchComboKind::locstring_source_select
            && object_mutation_state().epoch != click.mutation_epoch) { return ObjectWorkbenchComboEffect::none; }
    }
    if (spell) {
        const auto& creature = state.creature_view;
        if (creature.creature_spell_generation != click.spell_generation || creature.creature_spells.read_only != click.spell_read_only
            || creature.creature_spell_selection != click.pending_spell_selection
            || kernel::services().generation() != click.service_generation) { return ObjectWorkbenchComboEffect::none; }
    }
    if (kind == ObjectWorkbenchComboKind::class_open || kind == ObjectWorkbenchComboKind::class_select) {
        if (!click.class_choice || (remote_class && click.class_choice->publication != state.creature_view.creature_class_publication) || state.object_details_combobox_row != click.source_row
            || state.object_details_combobox.is_active() != click.active
            || state.object_details_combobox.popup_visible() != click.popup_visible
            || state.object_details_combobox.selected_key() != click.source_selection) { return ObjectWorkbenchComboEffect::none; }
        if (kind == ObjectWorkbenchComboKind::class_open) {
            return open_creature_class_combobox(doc, state, workspace, *click.class_choice, shell)
                ? ObjectWorkbenchComboEffect::class_opened
                : ObjectWorkbenchComboEffect::none;
        }
        if (state.creature_class_choice != click.class_choice) { return ObjectWorkbenchComboEffect::none; }
        return commit_creature_class_combobox(doc, state, workspace, backend, shell, context, click.value)
            ? ObjectWorkbenchComboEffect::class_selected
            : ObjectWorkbenchComboEffect::none;
    }
    if (kind == ObjectWorkbenchComboKind::sound_open || kind == ObjectWorkbenchComboKind::sound_select) {
        if (!click.property || (!remote_choice && click.property->editor != ObjectDetailsEditorKind::sound_position)
            || state.object_details_combobox_row != click.source_row || state.object_details_combobox.is_active() != click.active
            || state.object_details_combobox.popup_visible() != click.popup_visible
            || state.object_details_combobox.selected_key() != click.source_selection
            || (!remote_choice && !current_command_property_matches(click.object, *click.property))) { return ObjectWorkbenchComboEffect::none; }
        if (kind == ObjectWorkbenchComboKind::sound_open) {
            return open_object_details_sound_position_combobox(doc, state, workspace, click.property->row)
                ? ObjectWorkbenchComboEffect::sound_opened
                : ObjectWorkbenchComboEffect::none;
        }
        return click.active && commit_object_details_sound_position(doc, state, workspace, backend, shell, context, click.value)
            ? ObjectWorkbenchComboEffect::sound_selected
            : ObjectWorkbenchComboEffect::none;
    }
    if (kind == ObjectWorkbenchComboKind::locstring_source_open
        || kind == ObjectWorkbenchComboKind::locstring_source_select) {
        if (!click.property || click.property->editor != ObjectDetailsEditorKind::locstring
            || state.object_details_combobox_row != click.source_row
            || state.object_details_combobox.is_active() != click.active
            || state.object_details_combobox.popup_visible() != click.popup_visible
            || state.object_details_combobox.selected_key() != click.source_selection
            || (!remote_text && !current_command_property_matches(click.object, *click.property))) {
            return ObjectWorkbenchComboEffect::none;
        }
        if (kind == ObjectWorkbenchComboKind::locstring_source_open) {
            return open_object_details_locstring_source_combobox(doc, state, workspace,
                       click.property->row)
                ? ObjectWorkbenchComboEffect::locstring_source_opened
                : ObjectWorkbenchComboEffect::none;
        }
        return click.active && commit_object_details_locstring_source(doc, state, workspace, backend, shell, context, click.value)
            ? ObjectWorkbenchComboEffect::locstring_source_selected
            : ObjectWorkbenchComboEffect::none;
    }
    auto& creature = state.creature_view;
    if (click.field == CreatureSpellFilterField::none || click.field > CreatureSpellFilterField::metamagic
        || !active_creature_spells_match_tab(creature, target) || creature.creature_spell_filter_field != click.source_field
        || creature.creature_spells.selected_class != click.selected_class
        || creature.creature_spells.selected_metamagic != click.selected_metamagic || creature.creature_spell_level != click.level
        || creature.creature_spell_query != click.query || creature.creature_spell_combobox.is_active() != click.active
        || creature.creature_spell_combobox.popup_visible() != click.popup_visible
        || creature.creature_spell_combobox.selected_key() != click.source_selection) { return ObjectWorkbenchComboEffect::none; }
    if (kind == ObjectWorkbenchComboKind::spell_open) {
        if (creature.creature_spell_filter_field == click.field && creature.creature_spell_combobox.is_active()) {
            if (creature.creature_spell_combobox.popup_visible()) {
                creature.creature_spell_combobox.hide_popup();
            } else {
                (void)creature.creature_spell_combobox.show_popup();
            }
        } else {
            (void)open_creature_spell_filter(creature, target, click.field);
        }
        return ObjectWorkbenchComboEffect::spell_opened;
    }
    if (creature.creature_spell_filter_field != click.field) { return ObjectWorkbenchComboEffect::none; }
    return commit_creature_spell_filter(creature, target, click.value)
        ? ObjectWorkbenchComboEffect::spell_selected
        : ObjectWorkbenchComboEffect::none;
}

bool focus_object_workbench_combo_field(Rml::ElementDocument* doc, const ObjectWorkbenchComboClick& click,
    const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    if (click.class_choice) {
        if (!current_creature_class_choice(state, workspace) || state.creature_class_choice != click.class_choice) { return false; }
        auto* field = find_el(doc, ("creature_class_field_" + std::to_string(click.class_choice->slot)).c_str());
        return field && field->Focus();
    }
    if (!active_object_details_matches_tab(state, workspace) || state.object_details.object != click.object
        || workspace.active_tab_id() != click.tab_id || !click.property
        || click.property->row > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) { return false; }
    auto* field = doc && !click.field_id.empty() ? doc->GetElementById(click.field_id) : nullptr;
    if (!field || !click.property
        || parse_decimal_int32(field->GetAttribute<Rml::String>("data-row", "")) != std::optional{static_cast<int32_t>(click.property->row)}) { return false; }
    return field->Focus();
}

bool execute_object_workbench_command_click(ObjectWorkbenchCommandClick& click,
    const ObjectWorkbenchViewState& state, const WorkspaceState& workspace, ToolsetBackend& backend,
    ShellController& shell, const CommandContext& context)
{
    const auto kind = std::exchange(click.kind, ObjectWorkbenchCommandKind::none);
    const auto phase = kind <= ObjectWorkbenchCommandKind::integer_step
        ? ClientRmlForwardPhase::before_native
        : ClientRmlForwardPhase::after_native;
    if (state.object_details.external && (kind == ObjectWorkbenchCommandKind::variable_remove || kind == ObjectWorkbenchCommandKind::variable_add || kind == ObjectWorkbenchCommandKind::variable_type)) {
        if (!workspace.read_only || !active_object_variables_match_tab(state, workspace)
            || click.release_phase != ClientRmlForwardPhase::before_native
            || !click.variables_publication || click.variables_publication != state.object_variables_publication
            || state.object_variables.object != click.object || workspace.active_tab_id() != click.tab_id
            || context.active_tab_id != click.tab_id || context.workspace != &workspace
            || backend.module_generation() != click.module_generation || click.args.size() != (kind == ObjectWorkbenchCommandKind::variable_add ? 0u : kind == ObjectWorkbenchCommandKind::variable_type ? 3u
                                                                                                                                                                                                         : 2u)) { return false; }
        const auto result = backend.execute_command({kind == ObjectWorkbenchCommandKind::variable_add ? "object.variables.add" : kind == ObjectWorkbenchCommandKind::variable_type ? "object.variables.set_type"
                                                                                                                                                                                   : "object.variables.remove",
                                                        std::move(click.args)},
            context);
        append_command_results(shell, {&result, 1});
        return result.ok() || result.status == CommandStatus::pending;
    }
    if (state.object_details.external && kind == ObjectWorkbenchCommandKind::encounter_spawn_single) {
        if (!workspace.read_only || !active_object_details_matches_tab(state, workspace)
            || state.object_workbench_surface != ObjectWorkbenchSurface::spawns || click.object != state.object_details.object
            || click.tab_id != workspace.active_tab_id() || context.active_tab_id != click.tab_id || context.workspace != &workspace
            || backend.module_generation() != click.module_generation || click.release_phase != phase || click.args.size() != 4
            || !click.list_publication || click.list_generation != ui_v1_host().generation()
            || click.list_publication != ui_v1_host().publication("data.encounter.spawns")) { return false; }
        const auto result = backend.execute_command({"toolset.encounter.spawns.set_single", std::move(click.args)}, context);
        append_command_results(shell, {&result, 1});
        return result.ok() || result.status == CommandStatus::pending;
    }
    if (state.object_details.external) {
        if ((kind != ObjectWorkbenchCommandKind::boolean && kind != ObjectWorkbenchCommandKind::integer_step && kind != ObjectWorkbenchCommandKind::door_state) || click.release_phase != phase
            || !active_object_details_matches_tab(state, workspace) || state.object_details.object != click.object
            || workspace.active_tab_id() != click.tab_id || context.active_tab_id != click.tab_id
            || context.workspace != &workspace || backend.module_generation() != click.module_generation
            || click.details_publication != state.object_details_publication || !click.property
            || click.property->row >= state.object_details.rows.size()) { return false; }
        const auto& row = state.object_details.rows[click.property->row];
        if (row.authored_schema != click.authored_schema || row.authored_member != click.authored_member
            || row.editor != click.property->editor || click.args.size() != 3) { return false; }
        const auto* desired_text = std::get_if<std::string>(&click.args[2].value);
        const auto desired = desired_text ? parse_decimal_int32(*desired_text) : std::nullopt;
        return desired && queue_received_integer_edit(state, workspace, backend, click.property->row, click.property->current, *desired);
    }
    if (kind == ObjectWorkbenchCommandKind::none
        || kind > ObjectWorkbenchCommandKind::door_state || click.release_phase != phase
        || !active_object_matches_tab(state, workspace) || state.object_details.object != click.object
        || workspace.active_tab_id() != click.tab_id || context.active_tab_id != click.tab_id
        || context.workspace != &workspace || backend.module_generation() != click.module_generation
        || smalls_rmlui_host().active_object() != click.object) {
        return false;
    }
    const char* command = nullptr;
    size_t arg_count = 3;
    if ((kind == ObjectWorkbenchCommandKind::variable_add || kind == ObjectWorkbenchCommandKind::variable_remove
            || kind == ObjectWorkbenchCommandKind::variable_type)
        && (workspace.read_only || state.object_variables.read_only)) { return false; }
    switch (kind) {
    case ObjectWorkbenchCommandKind::encounter_spawn_single:
        command = "toolset.encounter.spawns.set_single";
        arg_count = 4;
        break;
    case ObjectWorkbenchCommandKind::variable_add:
        command = "object.variables.add";
        arg_count = 0;
        break;
    case ObjectWorkbenchCommandKind::variable_remove:
        command = "object.variables.remove";
        arg_count = 2;
        break;
    case ObjectWorkbenchCommandKind::variable_type:
        command = "object.variables.set_type";
        break;
    case ObjectWorkbenchCommandKind::integer_step:
    case ObjectWorkbenchCommandKind::door_state:
        command = "object.details.set_integer";
        break;
    case ObjectWorkbenchCommandKind::boolean:
        command = "object.details.set_boolean";
        break;
    default:
        return false;
    }
    if (click.args.size() != arg_count) { return false; }
    const bool details = kind == ObjectWorkbenchCommandKind::integer_step
        || kind == ObjectWorkbenchCommandKind::boolean || kind == ObjectWorkbenchCommandKind::door_state;
    if (details) {
        if (!click.property) { return false; }
        const auto& property = *click.property;
        if (!current_command_property_matches(click.object, property)) { return false; }
    }
    const auto result = backend.execute_command({command, std::move(click.args)}, context);
    append_command_results(shell, {&result, 1});
    return result.ok();
}

ObjectWorkbenchFieldKeyEffect handle_object_workbench_field_key(const SDL_KeyboardEvent& key,
    Rml::Context* context, Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend, ShellController& shell,
    const CommandContext& command)
{
    if (!context) { return ObjectWorkbenchFieldKeyEffect::none; }
    auto* focused = context->GetFocusElement();
    const bool remote_integer = current_integer_row(focused, state).has_value();
    const bool remote_plain = current_plain_control(focused, state);
    const bool remote_comment = current_comment_control(focused, state);
    const bool remote_variable = focused && (focused->IsClassSet("object_variable_value") || focused->IsClassSet("object_variable_name"))
        && active_object_variables_match_tab(state, workspace)
        && focused->GetAttribute<Rml::String>("data-publication", "") == std::to_string(state.object_variables_publication);
    const bool remote_input = state.locstring_authoring.editable
        && (find_ancestor_with_class(focused, "object_locstring_text_input") || find_ancestor_with_class(focused, "object_locstring_strref_input"))
        && current_text_control(focused, state);
    const bool remote_float = current_float_control(focused, state);
    const bool remote_choice = current_choice_control(find_ancestor_with_class(focused, "object_details_sound_position_field"), state);
    if (state.object_details.external
        && (!workspace.read_only || !active_object_details_matches_tab(state, workspace)
            || command.workspace != &workspace || command.active_tab_id != workspace.active_tab_id()
            || (!remote_input && !remote_integer && !remote_plain && !remote_float && !remote_comment && !remote_variable && !remote_choice && !current_text_control(find_ancestor_with_class(focused, "object_locstring_source_field"), state)))) {
        return ObjectWorkbenchFieldKeyEffect::none;
    }
    const auto blur_focus = [&] { if (auto* focus = context->GetFocusElement()) { focus->Blur(); } };
    if (remote_plain && !key.repeat && key.key == SDLK_ESCAPE) {
        state.suppress_blur_commit = true;
        blur_focus();
        state.suppress_blur_commit = false;
        sync_object_details_window(doc, state, workspace, true);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    if (remote_plain && !key.repeat && (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER)
        && (key.mod & SDL_KMOD_CTRL) && !(key.mod & (SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        (void)queue_received_string_edit(focused, state, workspace, backend);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    if (remote_float && !key.repeat && key.key == SDLK_ESCAPE) {
        state.suppress_blur_commit = true;
        blur_focus();
        state.suppress_blur_commit = false;
        sync_object_details_window(doc, state, workspace, true);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    if (remote_float && !key.repeat && (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER)
        && (key.mod & SDL_KMOD_CTRL) && !(key.mod & (SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        (void)queue_received_float_edit(focused, state, workspace, backend);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    if (remote_comment && !key.repeat && key.key == SDLK_ESCAPE) {
        state.suppress_blur_commit = true;
        blur_focus();
        state.suppress_blur_commit = false;
        sync_object_comments_panel(doc, state, workspace, true);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    if (remote_comment && !key.repeat && (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER)
        && (key.mod & SDL_KMOD_CTRL) && !(key.mod & (SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        (void)queue_received_comment_edit(focused, state, workspace, backend);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    auto* focused_variable_name = find_ancestor_with_class(
        context->GetFocusElement(), "object_variable_name");
    auto* focused_variable_value = find_ancestor_with_class(
        context->GetFocusElement(), "object_variable_value");
    if (!key.repeat && key.key == SDLK_ESCAPE
        && (focused_variable_name || focused_variable_value)) {
        state.suppress_blur_commit = true;
        blur_focus();
        state.suppress_blur_commit = false;
        sync_object_variable_window(doc, state, workspace, true);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }

    auto* focused_details_integer = find_ancestor_with_class(
        context->GetFocusElement(), "object_details_integer");
    auto* focused_volume = find_ancestor_with_class(context->GetFocusElement(), "object_details_sound_volume");
    if (!key.repeat && focused_volume && key.key == SDLK_ESCAPE) {
        state.pending_sound_volume.reset();
        state.suppress_blur_commit = true;
        blur_focus();
        state.suppress_blur_commit = false;
        sync_object_details_window(doc, state, workspace, true);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    if (!key.repeat && focused_volume && (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER)
        && !(key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        (void)commit_object_workbench_sound_volume(state, workspace, backend, shell, command);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    auto* focused_panel_text = find_ancestor_with_class(
        context->GetFocusElement(), "object_locstring_text_input");
    auto* focused_panel_strref = find_ancestor_with_class(
        context->GetFocusElement(), "object_locstring_strref_input");
    if (!key.repeat && key.key == SDLK_ESCAPE
        && (focused_panel_text || focused_panel_strref)) {
        state.suppress_blur_commit = true;
        blur_focus();
        state.suppress_blur_commit = false;
        sync_object_locstring_panel(doc, state, workspace, true);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    if (!key.repeat && key.key == SDLK_S
        && (key.mod & SDL_KMOD_CTRL)
        && !(key.mod & (SDL_KMOD_ALT | SDL_KMOD_GUI))
        && (focused_panel_text || focused_panel_strref || remote_plain || remote_float || remote_comment || (state.object_details.external && focused_details_integer))) {
        blur_focus();
        return ObjectWorkbenchFieldKeyEffect::none;
    }
    if (!key.repeat && key.key == SDLK_ESCAPE
        && focused_details_integer) {
        state.suppress_blur_commit = true;
        blur_focus();
        state.suppress_blur_commit = false;
        sync_object_details_window(doc, state, workspace, true);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }

    if ((key.key == SDLK_UP || key.key == SDLK_DOWN)
        && focused_details_integer
        && !(key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        const auto minimum = parse_decimal_int32(
            focused_details_integer->GetAttribute<Rml::String>("data-min", ""));
        const auto maximum = parse_decimal_int32(
            focused_details_integer->GetAttribute<Rml::String>("data-max", ""));
        auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(
            focused_details_integer);
        const auto value = input
            ? parse_decimal_int32(input->GetValue())
            : std::nullopt;
        if (input && value && minimum && maximum
            && *minimum <= *value && *value <= *maximum) {
            const bool can_decrement = key.key == SDLK_DOWN
                && *value > *minimum;
            const bool can_increment = key.key == SDLK_UP
                && *value < *maximum;
            if (can_decrement || can_increment) {
                const int32_t adjusted = *value
                    + (can_increment ? 1 : -1);
                const Rml::String adjusted_text = std::to_string(adjusted);
                input->SetValue(adjusted_text);
                preview_precipitation_input(input, state, workspace);
                const int cursor = static_cast<int>(adjusted_text.size());
                input->SetSelectionRange(cursor, cursor);
            }
        }
        return ObjectWorkbenchFieldKeyEffect::handled;
    }

    if (!key.repeat
        && (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER)
        && focused_details_integer
        && !(key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        if (state.object_details.external) {
            if (commit_received_integer_input(focused_details_integer, state, workspace, backend, shell)) {
                state.suppress_blur_commit = true;
                blur_focus();
                state.suppress_blur_commit = false;
            }
            return ObjectWorkbenchFieldKeyEffect::handled;
        }
        const std::string row = focused_details_integer->GetAttribute<Rml::String>(
            "data-row", "");
        const std::string current = focused_details_integer->GetAttribute<Rml::String>(
            "data-current", "");
        auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(
            focused_details_integer);
        const std::string desired = input ? input->GetValue() : std::string{};
        const auto result = backend.execute_command(
            "object.details.set_integer",
            {row, current, desired},
            command);
        append_command_results(shell, {&result, 1});
        if (result.ok()) {
            blur_focus();
        }
        return ObjectWorkbenchFieldKeyEffect::handled;
    }

    auto* class_field = find_ancestor_with_class(context->GetFocusElement(), "creature_class_select");
    if (class_field && !(key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) {
        const bool arrow = key.key == SDLK_UP || key.key == SDLK_DOWN;
        const bool enter = !key.repeat && (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER);
        if (arrow || enter) {
            const auto slot = parse_decimal_int32(class_field->GetAttribute<Rml::String>("data-slot", ""));
            const bool visible = state.creature_class_choice && state.creature_class_choice->slot == slot
                && state.object_details_combobox.popup_visible();
            if (!visible) {
                auto click = capture_object_workbench_combo_click(class_field, state, workspace,
                    backend.module_generation(), kernel::resman().generation());
                if (click) { (void)apply_object_workbench_combo_click(*click, doc, state, workspace, backend, shell, command); }
            } else if (enter) {
                if (const auto selected = state.object_details_combobox.selected_key();
                    selected && commit_creature_class_combobox(doc, state, workspace, backend, shell, command, *selected)) {
                    return ObjectWorkbenchFieldKeyEffect::content_changed;
                }
            }
            if (arrow) { (void)state.object_details_combobox.move_selection(key.key == SDLK_UP ? -1 : 1); }
            (void)sync_object_details_combobox(doc, state, workspace, true);
            return ObjectWorkbenchFieldKeyEffect::handled;
        }
    }

    auto* focused_sound_position = find_ancestor_with_class(
        context->GetFocusElement(),
        "object_details_sound_position_field");
    const auto focused_sound_position_row = focused_sound_position
        ? parse_decimal_int32(focused_sound_position->GetAttribute<Rml::String>(
              "data-row", ""))
        : std::nullopt;
    const bool sound_position_focused = focused_sound_position_row
        && *focused_sound_position_row >= 0
        && !(key.mod
            & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI));
    if (sound_position_focused && !key.repeat && key.key == SDLK_ESCAPE) {
        close_object_details_combobox(doc, state);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    if (sound_position_focused
        && (key.key == SDLK_UP || key.key == SDLK_DOWN)) {
        const auto row_index = static_cast<uint32_t>(
            *focused_sound_position_row);
        if (state.object_details_combobox_row != row_index
            || !state.object_details_combobox.is_active()) {
            (void)open_object_details_sound_position_combobox(
                doc, state, workspace, row_index);
        } else if (!state.object_details_combobox.popup_visible()) {
            (void)state.object_details_combobox.show_popup();
        }
        (void)state.object_details_combobox.move_selection(
            key.key == SDLK_UP ? -1 : 1);
        (void)sync_object_details_combobox(doc, state, workspace, true);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    if (!key.repeat && sound_position_focused
        && (key.key == SDLK_RETURN
            || key.key == SDLK_KP_ENTER)) {
        const auto row_index = static_cast<uint32_t>(
            *focused_sound_position_row);
        if (state.object_details_combobox_row != row_index
            || !state.object_details_combobox.is_active()) {
            if (open_object_details_sound_position_combobox(
                    doc, state, workspace, row_index)) {
                (void)sync_object_details_combobox(doc, state, workspace, true);
            }
        } else if (!state.object_details_combobox.popup_visible()) {
            (void)state.object_details_combobox.show_popup();
            (void)sync_object_details_combobox(doc, state, workspace, true);
        } else if (const auto selected
            = state.object_details_combobox.selected_key()) {
            if (commit_object_details_sound_position(
                    doc, state, workspace, backend, shell, command, *selected)) {
                return ObjectWorkbenchFieldKeyEffect::content_changed;
            }
        }
        return ObjectWorkbenchFieldKeyEffect::handled;
    }

    auto* focused_locstring_source = find_ancestor_with_class(
        context->GetFocusElement(), "object_locstring_source_field");
    const auto focused_locstring_source_row = focused_locstring_source
        ? parse_decimal_int32(focused_locstring_source->GetAttribute<Rml::String>(
              "data-row", ""))
        : std::nullopt;
    const bool locstring_source_focused = focused_locstring_source_row
        && *focused_locstring_source_row >= 0
        && !(key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI));
    if (locstring_source_focused && !key.repeat && key.key == SDLK_ESCAPE) {
        close_object_details_combobox(doc, state);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    if (locstring_source_focused && (key.key == SDLK_UP || key.key == SDLK_DOWN)) {
        const auto row_index = static_cast<uint32_t>(*focused_locstring_source_row);
        if (state.object_details_combobox_row != row_index
            || !state.object_details_combobox.is_active()) {
            (void)open_object_details_locstring_source_combobox(doc, state, workspace, row_index);
        } else if (!state.object_details_combobox.popup_visible()) {
            (void)state.object_details_combobox.show_popup();
        }
        (void)state.object_details_combobox.move_selection(key.key == SDLK_UP ? -1 : 1);
        (void)sync_object_details_combobox(doc, state, workspace, true);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }
    if (locstring_source_focused && !key.repeat
        && (key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER)) {
        const auto row_index = static_cast<uint32_t>(*focused_locstring_source_row);
        if (state.object_details_combobox_row != row_index
            || !state.object_details_combobox.is_active()) {
            (void)open_object_details_locstring_source_combobox(doc, state, workspace, row_index);
        } else if (!state.object_details_combobox.popup_visible()) {
            (void)state.object_details_combobox.show_popup();
        } else if (const auto selected = state.object_details_combobox.selected_key()) {
            if (commit_object_details_locstring_source(doc, state, workspace,
                    backend, shell, command, *selected)) {
                return ObjectWorkbenchFieldKeyEffect::content_changed;
            }
        }
        (void)sync_object_details_combobox(doc, state, workspace, true);
        return ObjectWorkbenchFieldKeyEffect::handled;
    }

    return ObjectWorkbenchFieldKeyEffect::none;
}

bool inventory_item_navigation_current(const InventoryItemNavigationClick& click,
    const ObjectWorkbenchViewState& state, const VirtualListHost& lists)
{
    if (!click.external || !state.object_details.external
        || click.kind == InventoryItemNavigationClick::Kind::none
        || click.kind > InventoryItemNavigationClick::Kind::back
        || click.owner != state.object_details.object || click.surface != state.object_workbench_surface
        || click.tab_id != state.active_object_tab_id
        || click.details_publication != state.object_details_publication) { return false; }
    if (click.kind == InventoryItemNavigationClick::Kind::edit && click.surface == ObjectWorkbenchSurface::store_inventory) {
        const auto selected = lists.get_selected("data.store.inventory");
        return click.list_publication && click.list_generation == lists.generation()
            && click.list_publication == lists.publication("data.store.inventory")
            && selected && selected->index == click.selection && selected->key == click.store_key
            && click.item.type == ObjectType::item && click.item.id != object_invalid
            && click.store_key == std::to_string(click.item.to_ull());
    }
    return click.inventory_publication == state.inventory_view.presentation_generation
        && click.selection == state.inventory_view.creature_inventory_selection
        && click.page == state.inventory_view.creature_inventory_page;
}

namespace {
std::optional<InventoryItemNavigationClick> capture_inventory_item_navigation(Rml::Element* hit,
    const ObjectWorkbenchViewState& state, const WorkspaceState& workspace, uint64_t module_generation)
{
    auto* back = find_ancestor_with_class(hit, "inventory_item_back");
    auto* equipment = find_ancestor_with_class(hit, "creature_equipment_edit");
    auto* inventory = find_ancestor_with_class(hit, "inventory_item_edit");
    auto* store_control = find_ancestor_with_class(hit, "store_inventory_edit");
    if (!back && !equipment && !inventory && !store_control) { return std::nullopt; }
    InventoryItemNavigationClick click;
    if (state.object_details.external) {
        click.external = true;
        const auto target = object_workbench_target(state, workspace);
        const auto* tab = workspace.active_tab();
        const auto* control = back ? back : equipment ? equipment
            : inventory                               ? inventory
                                                      : store_control;
        if (!workspace.read_only || !tab || (!target.area_tab && !target.preview_tab) || !target.matches_active_tab
            || !control->IsPseudoClassSet("active")) { return click; }
        click.owner = target.object;
        click.surface = target.surface;
        click.tab_id = tab->id;
        click.details_publication = state.object_details_publication;
        click.inventory_publication = state.inventory_view.presentation_generation;
        click.selection = state.inventory_view.creature_inventory_selection;
        click.page = state.inventory_view.creature_inventory_page;
        if (back) {
            if (!state.inventory_item_parents.empty()) {
                click.item = state.inventory_item_parents.back().object;
                click.kind = InventoryItemNavigationClick::Kind::back;
            }
            return click;
        }
        if (store_control) {
            const auto& host = ui_v1_host();
            const auto selected = host.get_selected("data.store.inventory");
            if (!target.details_ready || target.object.type != ObjectType::store
                || target.surface != ObjectWorkbenchSurface::store_inventory
                || !host.externally_owned("data.store.inventory") || !selected || selected->index < 0) { return click; }
            uint64_t packed = 0;
            const auto parsed = std::from_chars(selected->key.data(), selected->key.data() + selected->key.size(), packed);
            if (parsed.ec != std::errc{} || parsed.ptr != selected->key.data() + selected->key.size()) { return click; }
            click.item = ObjectHandle::from_ull(packed);
            click.store_key = selected->key;
            click.selection = selected->index;
            click.list_generation = host.generation();
            click.list_publication = host.publication("data.store.inventory");
            if (click.item.type == ObjectType::item && click.item.id != object_invalid) { click.kind = InventoryItemNavigationClick::Kind::edit; }
            return click;
        }
        const auto& source = state.inventory_view.creature_inventory;
        if (!target.details_ready
            || target.surface != ObjectWorkbenchSurface::inventory || !source.read_only
            || source.object != target.object || source.status != InventoryViewStatus::ready
            || click.page != source.selected_page) { return click; }
        if (equipment) {
            const auto slot = parse_decimal_int32(equipment->GetAttribute<Rml::String>("data-slot", ""));
            if (!slot || *slot < 0 || size_t(*slot) >= source.equipment.size()) { return click; }
            click.item = source.equipment[*slot].item;
        } else if (click.selection >= 0) {
            const auto row = std::ranges::find(source.inventory, uint32_t(click.selection), &InventoryRow::source_index);
            if (row != source.inventory.end() && row->page == click.page) { click.item = row->item; }
        }
        if (click.item.type == ObjectType::item) { click.kind = InventoryItemNavigationClick::Kind::edit; }
        return click;
    }
    if (state.inventory_view.creature_inventory.read_only) { return click; }
    const auto target = object_workbench_target(state, workspace);
    const auto* tab = workspace.active_tab();
    if (!tab || !target.area_tab || !target.matches_active_tab || !target.details_ready
        || tab->document.object().type != ObjectType::area) { return click; }
    click.owner = target.object;
    click.surface = target.surface;
    click.area = tab->document.object();
    click.tab_id = tab->id;
    click.module_generation = module_generation;
    click.mutation_epoch = object_mutation_state().epoch;
    click.selection = state.inventory_view.creature_inventory_selection;
    click.page = state.inventory_view.creature_inventory_page;
    if (back) {
        if (!state.inventory_item_parents.empty()) {
            click.item = state.inventory_item_parents.back().object;
            click.kind = InventoryItemNavigationClick::Kind::back;
        }
        return click;
    }
    if (store_control) {
        const auto selected = ui_v1_host().get_selected("data.store.inventory");
        const auto* store = kernel::objects().get<Store>(target.object);
        if (!store || target.surface != ObjectWorkbenchSurface::store_inventory
            || !selected || selected->index < 0 || selected->index >= 1024) { return click; }
        const auto& source = store->inventory();
        const std::array categories{&source.armor, &source.miscellaneous, &source.potions, &source.rings, &source.weapons};
        const auto prefix = fmt::format("{}:{}:{}:", kernel::services().generation(),
            target.object.to_ull(), click.mutation_epoch);
        int32_t index = 0;
        for (size_t category = 0; category < categories.size(); ++category) {
            for (const auto& entry : categories[category]->items) {
                const auto* item = inventory_item_ptr(entry);
                if (!item) { continue; }
                if (index++ != selected->index) { continue; }
                if (selected->key != prefix + std::to_string(category) + ":" + std::to_string(selected->index)) { return click; }
                click.item = item->handle();
                click.store_key = selected->key;
            }
        }
    } else {
        const auto& source = state.inventory_view.creature_inventory;
        if (target.surface != ObjectWorkbenchSurface::inventory || source.object != target.object
            || source.status != InventoryViewStatus::ready) { return click; }
        if (equipment) {
            const auto slot = parse_decimal_int32(equipment->GetAttribute<Rml::String>("data-slot", ""));
            if (!slot || *slot < 0 || static_cast<size_t>(*slot) >= source.equipment.size()) { return click; }
            click.item = source.equipment[*slot].item;
        } else {
            if (click.selection < 0 || static_cast<size_t>(click.selection) >= source.inventory.size()) { return click; }
            const auto& row = source.inventory[click.selection];
            if (row.source_index != static_cast<uint32_t>(click.selection)) { return click; }
            click.item = row.item;
        }
    }
    if (click.item.type == ObjectType::item) { click.kind = InventoryItemNavigationClick::Kind::edit; }
    return click;
}

bool apply_inventory_item_navigation(InventoryItemNavigationClick& click, ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend, const CommandContext& context)
{
    const auto kind = std::exchange(click.kind, InventoryItemNavigationClick::Kind::none);
    const auto* tab = workspace.active_tab();
    if (kind == InventoryItemNavigationClick::Kind::none || kind > InventoryItemNavigationClick::Kind::back
        || state.inventory_view.creature_inventory.read_only
        || !tab || tab->kind != WorkspaceTabKind::area || tab->document.object() != click.area
        || tab->id != click.tab_id || state.active_object_tab_id != click.tab_id
        || state.object_workbench_surface != click.surface
        || (!state.inventory_item_parents.empty() && state.inventory_item_area != click.area)
        || state.object_details.object != click.owner || smalls_rmlui_host().active_object() != click.owner
        || context.workspace != &workspace || context.active_tab_id != click.tab_id || context.area_object != click.area
        || backend.module_generation() != click.module_generation || object_mutation_state().epoch != click.mutation_epoch
        || state.inventory_view.creature_inventory_selection != click.selection
        || state.inventory_view.creature_inventory_page != click.page) { return false; }
    if (!click.store_key.empty()) {
        const auto selected = ui_v1_host().get_selected("data.store.inventory");
        if (!selected || selected->key != click.store_key) { return false; }
    }
    const auto owners = collect_placed_item_owners(click.area);
    if (!owners.error.empty()) {
        LOG_F(WARNING, "rollnw-client: %s", owners.error.c_str());
        return false;
    }
    if (attached_inventory_item_depth(state, owners.rows) != state.inventory_item_parents.size() + 1) { return false; }
    if (kind == InventoryItemNavigationClick::Kind::back) {
        if (state.inventory_item_parents.empty() || state.inventory_item_parents.back().object != click.item) { return false; }
        restore_inventory_item_parent(state, state.inventory_item_parents.size() - 1);
    } else {
        const std::span rows{owners.rows};
        const auto child = placed_item_owner_row(rows, click.item);
        if (child == rows.end() || child->parent == UINT32_MAX || rows[child->parent].object != click.owner) { return false; }
        auto parents = std::move(state.inventory_item_parents);
        const auto& inventory = state.inventory_view.creature_inventory.inventory;
        const auto selected = click.selection >= 0 && static_cast<size_t>(click.selection) < inventory.size()
            ? inventory[click.selection].item
            : ObjectHandle{};
        parents.push_back({click.owner, state.object_workbench_surface, click.page, selected});
        activate_object_workbench(state, click.item, click.tab_id);
        state.inventory_item_parents = std::move(parents);
        state.inventory_item_area = click.area;
    }
    smalls_rmlui_host().publish_active_object(state.object_details.object);
    return true;
}
} // namespace

std::optional<ObjectWorkbenchClick> capture_object_workbench_click(Rml::Element* hit, Rml::Vector2f point,
    const ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    uint64_t module_generation, uint64_t resource_generation)
{
    const auto target = object_workbench_target(state, workspace);
    if (auto* control = find_ancestor_with_class(hit, "item_preview_gender")) {
        const auto gender = parse_decimal_int32(control->GetAttribute<Rml::String>("data-gender", ""));
        return ObjectWorkbenchClick{ItemPreviewGenderClick{target.object, gender.value_or(-1)}};
    }
    if (auto click = capture_inventory_item_navigation(hit, state, workspace, module_generation)) {
        return ObjectWorkbenchClick{std::move(*click)};
    }
    if (auto click = capture_color_editor_click(hit, point, state.appearance_view, target, workspace, module_generation, resource_generation)) {
        const auto phase = click->release_phase;
        return ObjectWorkbenchClick{std::move(*click), phase};
    }
    if (auto click = capture_object_workbench_combo_click(hit, state, workspace, module_generation, resource_generation)) {
        return ObjectWorkbenchClick{std::move(*click)};
    }
    const auto* tab = workspace.active_tab();
    const bool external_area = workspace.read_only && tab && tab->kind == WorkspaceTabKind::area;
    if (auto click = capture_placed_area_object_click(hit, external_area)) {
        const auto phase = click->kind == PlacedAreaObjectClickKind::none ? ClientRmlForwardPhase::none : ClientRmlForwardPhase::before_native;
        return ObjectWorkbenchClick{std::move(*click), phase};
    }
    if (auto click = capture_object_workbench_command_click(hit, state, workspace, module_generation)) {
        const auto phase = click->release_phase;
        return ObjectWorkbenchClick{std::move(*click), phase};
    }
    if (auto click = capture_sound_resource_click(hit, state.appearance_view, target, workspace, module_generation, resource_generation)) {
        return ObjectWorkbenchClick{std::move(*click)};
    }
    if (auto click = capture_appearance_back_click(hit, state.appearance_view, target, workspace, module_generation, resource_generation)) {
        return ObjectWorkbenchClick{std::move(*click)};
    }
    if (auto click = capture_object_workbench_surface_click(hit)) {
        if (state.object_details.external && click->surface == ObjectWorkbenchSurface::locstring) {
            auto* control = find_ancestor_with_class(hit, "object_workbench_surface_button");
            if (!target.details_ready || !target.matches_active_tab || !click->row || *click->row >= state.object_details.rows.size()
                || !control || control->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_details_publication)
                || control->GetAttribute<Rml::String>("data-field", "") != std::to_string(state.object_details.rows[*click->row].authored_field)) {
                click->surface.reset();
            } else {
                click->owner = target.object;
                click->details_publication = state.object_details_publication;
                click->authored_field = state.object_details.rows[*click->row].authored_field;
            }
        }
        return ObjectWorkbenchClick{std::move(*click)};
    }
    if (auto click = capture_appearance_catalog_click(hit, state.appearance_view, target, workspace, module_generation, resource_generation)) {
        return ObjectWorkbenchClick{std::move(*click)};
    }
    if (auto click = capture_inventory_workbench_click(hit, state.inventory_view, target, workspace, module_generation)) {
        const auto phase = click->release_phase;
        return ObjectWorkbenchClick{std::move(*click), phase};
    }
    if (auto click = capture_creature_workbench_command_click(hit, state.creature_view, target, workspace, module_generation)) {
        const auto phase = click->release_phase;
        return ObjectWorkbenchClick{std::move(*click), phase};
    }
    return std::nullopt;
}

void prepare_object_workbench_click(const ObjectWorkbenchClick& click, Rml::ElementDocument* doc)
{
    if (!click.pending || click.payload.valueless_by_exception()
        || click.release_phase > ClientRmlForwardPhase::after_native) { return; }
    const bool close = std::visit([](const auto& payload) {
        using T = std::decay_t<decltype(payload)>;
        if constexpr (std::is_same_v<T, ColorEditorClick>) {
            return payload.kind == ColorEditorClickKind::field;
        } else if constexpr (std::is_same_v<T, SoundResourceClick>) {
            return payload.kind == SoundResourceClickKind::open;
        } else if constexpr (std::is_same_v<T, AppearanceCatalogClick>) {
            return payload.kind == AppearanceCatalogClickKind::open;
        }
        return false;
    },
        click.payload);
    if (close) { (void)close_active_smalls_selector(doc); }
}

ObjectWorkbenchClickEffect apply_object_workbench_click(ObjectWorkbenchClick& click, Rml::ElementDocument* doc,
    ObjectWorkbenchViewState& state, const WorkspaceState& workspace, ToolsetBackend& backend,
    ShellController& shell, const CommandContext& context)
{
    if (!std::exchange(click.pending, false) || click.payload.valueless_by_exception()
        || click.release_phase > ClientRmlForwardPhase::after_native) { return {}; }
    const auto target = [&] { return object_workbench_target(state, workspace); };
    return std::visit([&](auto& payload) -> ObjectWorkbenchClickEffect {
        using T = std::decay_t<decltype(payload)>;
        ObjectWorkbenchClickEffect effect;
        if constexpr (std::is_same_v<T, ColorEditorClick>) {
            effect.refresh_content = apply_color_editor_click(payload, state.appearance_view, target(), workspace, backend, shell, context);
        } else if constexpr (std::is_same_v<T, ObjectWorkbenchComboClick>) {
            switch (apply_object_workbench_combo_click(payload, doc, state, workspace, backend, shell, context)) {
            case ObjectWorkbenchComboEffect::class_opened:
            case ObjectWorkbenchComboEffect::sound_opened:
                effect.finish = ObjectWorkbenchClickFinish::sound_combo;
                break;
            case ObjectWorkbenchComboEffect::class_selected:
            case ObjectWorkbenchComboEffect::sound_selected:
                effect.refresh_content = true;
                break;
            case ObjectWorkbenchComboEffect::locstring_source_opened:
            case ObjectWorkbenchComboEffect::locstring_source_selected:
                effect.finish = ObjectWorkbenchClickFinish::locstring_source;
                break;
            case ObjectWorkbenchComboEffect::spell_opened:
                effect.refresh_content = true;
                effect.finish = ObjectWorkbenchClickFinish::spell_filter;
                break;
            case ObjectWorkbenchComboEffect::spell_selected:
                effect.refresh_content = true;
                effect.finish = ObjectWorkbenchClickFinish::spells;
                break;
            case ObjectWorkbenchComboEffect::none:
                break;
            }
        } else if constexpr (std::is_same_v<T, PlacedAreaObjectClick>) {
            effect.selection = payload;
        } else if constexpr (std::is_same_v<T, ObjectWorkbenchCommandClick>) {
            (void)execute_object_workbench_command_click(payload, state, workspace, backend, shell, context);
        } else if constexpr (std::is_same_v<T, SoundResourceClick>) {
            const auto changed = apply_sound_resource_click(payload, state.appearance_view, target(), workspace, backend, shell, context);
            effect.refresh_content = changed != SoundResourceClickEffect::none;
            if (changed == SoundResourceClickEffect::opened) { effect.finish = ObjectWorkbenchClickFinish::sound_catalog; }
        } else if constexpr (std::is_same_v<T, AppearanceCatalogClick>) {
            const auto changed = apply_appearance_catalog_click(payload, state.appearance_view, target(), workspace, backend, shell, context);
            effect.refresh_content = changed != AppearanceCatalogClickEffect::none;
            if (changed == AppearanceCatalogClickEffect::opened) { effect.finish = ObjectWorkbenchClickFinish::appearance_catalog; }
        } else if constexpr (std::is_same_v<T, ObjectWorkbenchSurfaceClick>) {
            (void)apply_object_workbench_surface_click(payload, state, doc, backend);
            effect.sync_body = true;
            effect.refresh_content = true;
            effect.finish = ObjectWorkbenchClickFinish::all_windows;
        } else if constexpr (std::is_same_v<T, InventoryWorkbenchClick>) {
            if (apply_inventory_workbench_click(payload, state.inventory_view, target(), workspace, backend, shell, context)) {
                effect.finish = ObjectWorkbenchClickFinish::inventory;
            }
        } else if constexpr (std::is_same_v<T, CreatureWorkbenchCommandClick>) {
            (void)execute_creature_workbench_command_click(payload, state.creature_view, target(), workspace, backend, shell, context);
        } else if constexpr (std::is_same_v<T, ItemPreviewGenderClick>) {
            if (target().matches_active_tab && state.object_details.object == payload.item) {
                (void)select_item_preview_gender(state.item_preview, payload.item, payload.gender);
            }
        } else if constexpr (std::is_same_v<T, InventoryItemNavigationClick>) {
            if (payload.external) {
                const auto current = target();
                if (workspace.read_only && current.matches_active_tab && (current.area_tab || current.preview_tab)
                    && inventory_item_navigation_current(payload, state, ui_v1_host())) {
                    state.inventory_navigation = std::move(payload);
                }
            } else if (apply_inventory_item_navigation(payload, state, workspace, backend, context)) {
                effect.refresh_content = true;
                effect.finish = ObjectWorkbenchClickFinish::all_windows;
            }
        }
        return effect;
    },
        click.payload);
}

void finish_object_workbench_click(ObjectWorkbenchClickEffect& effect, const ObjectWorkbenchClick& click,
    Rml::ElementDocument* doc, ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    uint64_t resource_generation)
{
    const auto finish = std::exchange(effect, {}).finish;
    const auto target = [&] { return object_workbench_target(state, workspace); };
    const auto focus = [&](const char* id) { if (auto* field = find_el(doc, id)) { field->Focus(); } };
    switch (finish) {
    case ObjectWorkbenchClickFinish::sound_combo:
        (void)sync_object_details_combobox(doc, state, workspace, true);
        if (const auto* payload = std::get_if<ObjectWorkbenchComboClick>(&click.payload)) {
            (void)focus_object_workbench_combo_field(doc, *payload, state, workspace);
        }
        break;
    case ObjectWorkbenchClickFinish::locstring_source:
        // Opening must not replace an unsaved textarea. Selection marks the
        // panel dirty, so the same non-forced sync renders the new source.
        (void)sync_object_details_window(doc, state, workspace, false);
        if (const auto* payload = std::get_if<ObjectWorkbenchComboClick>(&click.payload)) {
            (void)focus_object_workbench_combo_field(doc, *payload, state, workspace);
        }
        break;
    case ObjectWorkbenchClickFinish::spell_filter:
        (void)sync_creature_spell_filter_window(doc, state.creature_view, target(), true);
        focus("active_creature_spell_filter_field");
        break;
    case ObjectWorkbenchClickFinish::spells:
        (void)sync_creature_spell_window(doc, state.creature_view, target(), true);
        break;
    case ObjectWorkbenchClickFinish::sound_catalog:
        (void)sync_sound_catalog_window(doc, state.appearance_view, target(), resource_generation, true);
        focus("sound_catalog_search");
        break;
    case ObjectWorkbenchClickFinish::appearance_catalog:
        (void)sync_appearance_window(doc, state.appearance_view, target(), true);
        focus("appearance_search");
        break;
    case ObjectWorkbenchClickFinish::inventory:
        (void)sync_creature_inventory_window(doc, state.inventory_view, target(), true);
        break;
    case ObjectWorkbenchClickFinish::all_windows:
        (void)sync_object_details_window(doc, state, workspace, true);
        (void)sync_creature_feat_window(doc, state.creature_view, target(), true);
        (void)sync_creature_spell_window(doc, state.creature_view, target(), true);
        (void)sync_creature_inventory_window(doc, state.inventory_view, target(), true);
        (void)sync_appearance_window(doc, state.appearance_view, target(), true);
        (void)sync_managed_lists(doc, ui_v1_host(), state.managed_lists, true);
        break;
    case ObjectWorkbenchClickFinish::none:
    default:
        break;
    }
}

} // namespace nw::toolset
