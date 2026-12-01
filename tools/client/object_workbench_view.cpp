#include "object_workbench_view.hpp"
#include "client_edit_trace.hpp"
#include "command_view.hpp"
#include "object_document.hpp"
#include "rml_action_line_edit.hpp"
#include "smalls_rmlui.hpp"
#include "smalls_ui_v1.hpp"
#include "toolset_backend.hpp"
#include "workspace.hpp"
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
namespace {
constexpr int kObjectDetailsRowHeightDp = 30;
constexpr int kObjectDetailsOverscanRows = 8;
constexpr int kObjectVariableRowHeightDp = 34;
constexpr int kObjectVariableOverscanRows = 8;
std::string escape_html(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 16);
    for (const char ch : text) {
        switch (ch) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out.push_back(ch);
            break;
        }
    }
    return out;
}

std::string workbench_object_title(const ObjectWorkbenchViewState& state)
{
    return state.object_details.external ? state.object_title : live_object_display_name(state.object_details.object);
}

std::string locstring_strref_preview_markup(std::optional<uint32_t> strref)
{
    if (!strref || *strref == UINT32_MAX) { return "No TLK text to preview."; }
    const auto resolved = kernel::strings().get(*strref);
    return resolved.empty() ? "No TLK text to preview." : escape_html(resolved);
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

std::optional<int32_t> parse_decimal_int32(std::string_view value)
{
    if (value.empty()) {
        return std::nullopt;
    }

    int32_t result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) {
        return std::nullopt;
    }
    return result;
}

constexpr std::array kLocStringLanguages{
    LanguageID::english,
    LanguageID::french,
    LanguageID::german,
    LanguageID::italian,
    LanguageID::spanish,
    LanguageID::polish,
    LanguageID::korean,
    LanguageID::chinese_traditional,
    LanguageID::chinese_simplified,
    LanguageID::japanese,
};

int32_t locstring_source_key(std::optional<LanguageID> language)
{
    return language ? static_cast<int32_t>(*language) : -1;
}

bool locstring_source_language(int32_t key, std::optional<LanguageID>& language)
{
    if (key == -1) {
        language.reset();
        return true;
    }
    const auto found = std::ranges::find(kLocStringLanguages, static_cast<LanguageID>(key));
    if (found == kLocStringLanguages.end()) { return false; }
    language = *found;
    return true;
}

std::vector<VirtualComboBoxItem> locstring_source_options()
{
    std::vector<VirtualComboBoxItem> options;
    options.reserve(kLocStringLanguages.size() + 1);
    options.push_back({.key = -1, .label = "String Reference"});
    for (const auto language : kLocStringLanguages) {
        options.push_back({.key = static_cast<int32_t>(language),
            .label = std::string{Language::to_string(language, true)}});
    }
    return options;
}

class ObjectDetailsListAdapter final : public nw::toolset::VirtualListAdapter {
public:
    explicit ObjectDetailsListAdapter(
        const nw::toolset::ObjectDetailsSnapshot& snapshot, bool read_only = false, uint64_t publication = 0)
        : snapshot_{snapshot}
        , read_only_{read_only}
        , publication_{publication}
    {
    }

    [[nodiscard]] int size() const override
    {
        return static_cast<int>(snapshot_.rows.size());
    }

    [[nodiscard]] std::string_view row_extra_classes() const override
    {
        return "object_details_row";
    }

    [[nodiscard]] std::string render_row_inner(int index, bool /*selected*/) const override
    {
        if (index < 0 || static_cast<size_t>(index) >= snapshot_.rows.size()) {
            return {};
        }

        const auto& row = snapshot_.rows[static_cast<size_t>(index)];
        const bool section = row.kind
            == nw::toolset::ObjectDetailsRowKind::section;
        std::string markup;
        markup.reserve(256);
        markup += "<div class=\"property_tree_cells";
        if (section) {
            markup += " section";
        } else if ((index & 1) != 0) {
            markup += " alternate";
        }
        markup += "\"><div class=\"property_tree_name\" style=\"padding-left:";
        markup += section ? "8dp;\">" : "22dp;\">";
        markup += "<span class=\"tree_twisty leaf\"></span><span class=\"property_tree_label\">";
        markup += escape_html(snapshot_.text_view(row.label));
        markup += "</span></div><div class=\"property_tree_value";
        const auto value = snapshot_.text_view(row.value);
        if (!section && value.empty()) {
            markup += " empty";
        }
        markup += "\">";
        if (!section) {
            if (read_only_ && row.editor != nw::toolset::ObjectDetailsEditorKind::locstring
                && !(snapshot_.external && row.editor == ObjectDetailsEditorKind::integer_choice && row.authored_choice_source && row.authored_choice_property > 0)
                && !(snapshot_.external && row.editor == ObjectDetailsEditorKind::plain_string && !snapshot_.text_view(row.authored_assignment).empty())
                && !(snapshot_.external && row.authored_schema && row.authored_member && (row.editor == ObjectDetailsEditorKind::boolean || row.editor == ObjectDetailsEditorKind::integer || row.editor == ObjectDetailsEditorKind::sound_volume || row.editor == ObjectDetailsEditorKind::door_state))) {
                markup += "<span title=\"Read only — this field cannot be edited\">" + escape_html(value) + "</span>";
            } else if (row.editor == ObjectDetailsEditorKind::plain_string && snapshot_.external) {
                markup += "<input class=\"object_details_plain_string\" type=\"text\" data-row=\"";
                markup += std::to_string(index);
                markup += "\" data-publication=\"" + std::to_string(publication_);
                markup += "\" value=\"";
                markup += escape_html(value);
                markup += "\" title=\"Autosaves on Enter or leaving the field. Escape cancels.\" />";
            } else if (row.editor == nw::toolset::ObjectDetailsEditorKind::boolean
                || row.editor
                    == nw::toolset::ObjectDetailsEditorKind::area_weather_boolean) {
                markup += "<span class=\"object_details_boolean\" data-row=\"";
                markup += std::to_string(index);
                markup += "\" data-current=\"";
                markup += std::to_string(row.edit_value);
                markup += "\" data-publication=\"" + std::to_string(publication_) + "\"><span class=\"object_details_boolean_box";
                if (row.edit_value != 0) {
                    markup += " checked";
                }
                markup += "\">";
                if (row.edit_value != 0) {
                    markup += "&#10003;";
                }
                markup += "</span><span class=\"object_details_boolean_text\">";
                markup += escape_html(value);
                markup += "</span></span>";
            } else if (row.editor == nw::toolset::ObjectDetailsEditorKind::integer) {
                markup += "<span class=\"object_details_integer_spinner\"><button type=\"button\" "
                          "class=\"object_details_integer_step\" data-row=\"";
                markup += std::to_string(index);
                markup += "\" data-current=\"";
                markup += std::to_string(row.edit_value);
                markup += "\" data-publication=\"" + std::to_string(publication_);
                markup += "\" data-delta=\"-1\" title=\"Decrease; minimum ";
                markup += std::to_string(row.edit_min);
                markup += "\"";
                if (row.edit_value <= row.edit_min) {
                    markup += " disabled";
                }
                markup += ">-</button><input class=\"object_details_integer\" type=\"text\" maxlength=\"11\" data-row=\"";
                markup += std::to_string(index);
                markup += "\" data-current=\"";
                markup += std::to_string(row.edit_value);
                markup += "\" data-publication=\"" + std::to_string(publication_);
                markup += "\" data-min=\"";
                markup += std::to_string(row.edit_min);
                markup += "\" data-max=\"";
                markup += std::to_string(row.edit_max);
                markup += "\" value=\"";
                markup += std::to_string(row.edit_value);
                markup += "\" title=\"Valid range: ";
                markup += std::to_string(row.edit_min);
                markup += " to ";
                markup += std::to_string(row.edit_max);
                markup += ". Use Up/Down to adjust; press Enter to apply.\"/><button type=\"button\" "
                          "class=\"object_details_integer_step\" data-row=\"";
                markup += std::to_string(index);
                markup += "\" data-current=\"";
                markup += std::to_string(row.edit_value);
                markup += "\" data-publication=\"" + std::to_string(publication_);
                markup += "\" data-delta=\"1\" title=\"Increase; maximum ";
                markup += std::to_string(row.edit_max);
                markup += "\"";
                if (row.edit_value >= row.edit_max) {
                    markup += " disabled";
                }
                markup += ">+</button></span>";
            } else if (row.editor == nw::toolset::ObjectDetailsEditorKind::door_state) {
                markup += "<button type=\"button\" class=\"object_details_cycle_state\" data-row=\"";
                markup += std::to_string(index);
                markup += "\" data-current=\"";
                markup += std::to_string(row.edit_value);
                markup += "\" data-publication=\"" + std::to_string(publication_);
                markup += "\" title=\"Cycle authored state: Closed, Open 1, Open 2\">";
                markup += escape_html(value);
                markup += "</button>";
            } else if (row.editor == ObjectDetailsEditorKind::sound_position
                || row.editor == ObjectDetailsEditorKind::integer_choice) {
                markup += "<button id=\"object_details_sound_position_field_";
                markup += std::to_string(index);
                markup += "\" type=\"button\" class=\"combobox_field "
                          "object_details_sound_position_field\" data-row=\"";
                markup += std::to_string(index);
                markup += "\" data-current=\"";
                markup += std::to_string(row.edit_value);
                markup += "\" data-publication=\"" + std::to_string(publication_);
                markup += "\" title=\"Choose value\">"
                          "<span class=\"combobox_value\">";
                markup += escape_html(value);
                markup += "</span><span class=\"combobox_arrow\">"
                          "<span class=\"combobox_arrow_indicator\"></span>"
                          "</span></button>";
            } else if (row.editor
                == nw::toolset::ObjectDetailsEditorKind::sound_volume) {
                const auto volume = nw::toolset::sound_volume_editor_value(
                    row.edit_value);
                if (!volume) {
                    markup += "Invalid";
                } else {
                    markup += "<span class=\"object_details_sound_volume_control\">"
                              "<input class=\"object_details_sound_volume\" type=\"range\" "
                              "min=\"0\" max=\"10\" step=\"1\" data-row=\"";
                    markup += std::to_string(index);
                    markup += "\" data-current=\"";
                    markup += std::to_string(row.edit_value);
                    markup += "\" value=\"";
                    markup += std::to_string(*volume);
                    markup += "\" data-publication=\"" + std::to_string(publication_) + "\" title=\"Volume: 0 to 10\"/>"
                                                                                        "<span class=\"object_details_sound_volume_value\">";
                    markup += std::to_string(*volume);
                    markup += "</span></span>";
                }
            } else if (row.editor
                == nw::toolset::ObjectDetailsEditorKind::locstring) {
                std::string action
                    = "<button class=\"action_line_edit_action object_workbench_surface_button\" "
                      "data-surface=\"locstring\" data-row=\"";
                action += std::to_string(index);
                action += "\" data-publication=\"" + std::to_string(publication_) + "\" data-field=\"" + std::to_string(row.authored_field);
                const auto label = snapshot_.external && !snapshot_.text_view(row.authored_assignment).empty() ? "Edit localized string"
                    : read_only_ || snapshot_.external                                                         ? "Inspect localized string"
                                                                                                               : "Edit localized string";
                action += "\" type=\"button\" title=\"" + std::string{label} + "\" aria-label=\"" + label + "\">&#8230;</button>";
                markup += render_rml_action_line_edit(
                    value, "Not set", action);
            } else {
                markup += escape_html(value.empty() ? std::string_view{"Not set"} : value);
            }
        }
        markup += "</div></div>";
        return markup;
    }

private:
    const nw::toolset::ObjectDetailsSnapshot& snapshot_;
    bool read_only_ = false;
    uint64_t publication_ = 0;
};

class ObjectVariableListAdapter final : public nw::toolset::VirtualListAdapter {
public:
    explicit ObjectVariableListAdapter(
        const nw::toolset::ObjectVariableSnapshot& snapshot, bool read_only = false, uint64_t publication = 0)
        : snapshot_{snapshot}
        , read_only_{read_only || snapshot.read_only}
        , publication_{publication}
    {
    }

    [[nodiscard]] int size() const override
    {
        return static_cast<int>(snapshot_.rows.size());
    }

    [[nodiscard]] std::string_view row_extra_classes() const override
    {
        return "object_variable_row";
    }

    [[nodiscard]] std::string render_row_inner(int index, bool /*selected*/) const override
    {
        if (index < 0 || static_cast<size_t>(index) >= snapshot_.rows.size()) {
            return {};
        }

        const auto& snapshot_row = snapshot_.rows[static_cast<size_t>(index)];
        const auto& row = snapshot_row.variable;
        const std::string type = std::to_string(static_cast<uint32_t>(row.type));
        const bool duplicate = nw::toolset::has_object_variable_warning(
            snapshot_row.warnings, nw::toolset::ObjectVariableWarning::duplicate_name);
        const bool looks_integer = nw::toolset::has_object_variable_warning(
            snapshot_row.warnings, nw::toolset::ObjectVariableWarning::string_looks_integer);
        const bool looks_floating = nw::toolset::has_object_variable_warning(
            snapshot_row.warnings, nw::toolset::ObjectVariableWarning::string_looks_floating);
        const std::string value = nw::toolset::format_object_variable_value(row);
        std::string markup;
        markup.reserve(512 + row.name.size() + row.string.size()
            + (row.type == nw::toolset::ObjectVariableType::string ? 0 : value.size()));
        markup += "<div class=\"object_variable_cells\"><div class=\"object_variable_field object_variable_name_field";
        if (duplicate) {
            markup += " warning_duplicate";
        }
        markup += "\">";
        if (duplicate) {
            const auto warning = nw::toolset::object_variable_warning_description(
                nw::toolset::ObjectVariableWarning::duplicate_name);
            markup += "<span class=\"object_variable_field_warning\" title=\"";
            markup += escape_html(warning);
            markup += "\" data-tooltip=\"";
            markup += escape_html(warning);
            markup += "\">!</span>";
        }
        markup += "<input class=\"object_variable_name\" type=\"text\" data-publication=\"" + std::to_string(publication_) + "\"";
        if (read_only_ && !publication_) { markup += " disabled"; }
        markup += " data-name=\"";
        markup += escape_html(row.name);
        markup += "\" data-type=\"";
        markup += type;
        markup += "\" value=\"";
        markup += escape_html(row.name);
        markup += (read_only_ && !publication_) ? "\" title=\"Read-only inspection\"/>" : "\" title=\"Press Enter to rename\"/>";
        markup += "</div><button type=\"button\" class=\"object_variable_type\" data-publication=\"" + std::to_string(publication_) + "\"";
        if (read_only_ && !publication_) { markup += " disabled"; }
        markup += " data-name=\"";
        markup += escape_html(row.name);
        markup += "\" data-type=\"";
        markup += type;
        markup += (read_only_ && !publication_) ? "\" title=\"Read-only inspection\">" : "\" title=\"Click to change type\">";
        markup += nw::toolset::object_variable_type_name(row.type);
        markup += "</button><div class=\"object_variable_field object_variable_value_field";
        if (looks_integer || looks_floating) {
            markup += " warning_type";
        }
        markup += "\">";
        if (looks_integer || looks_floating) {
            const auto warning = looks_integer
                ? nw::toolset::ObjectVariableWarning::string_looks_integer
                : nw::toolset::ObjectVariableWarning::string_looks_floating;
            markup += "<span class=\"object_variable_field_warning\" title=\"";
            const auto description = nw::toolset::object_variable_warning_description(warning);
            markup += escape_html(description);
            markup += "\" data-tooltip=\"";
            markup += escape_html(description);
            markup += "\">!</span>";
        }
        markup += "<input class=\"object_variable_value\" type=\"text\" data-publication=\"";
        markup += std::to_string(publication_);
        markup += "\"";
        if (read_only_ && !publication_) { markup += " disabled"; }
        markup += " data-name=\"";
        markup += escape_html(row.name);
        markup += "\" data-type=\"";
        markup += type;
        if (row.type != nw::toolset::ObjectVariableType::string) {
            markup += "\" data-last-valid=\"";
            markup += escape_html(value);
        }
        markup += "\" value=\"";
        markup += escape_html(value);
        markup += (read_only_ && !publication_) ? "\" title=\"Read-only inspection\"/>" : "\" title=\"Press Enter to apply\"/>";
        markup += "</div><button type=\"button\" class=\"object_variable_remove icon_button_x\" data-publication=\"";
        markup += std::to_string(publication_);
        markup += "\"";
        if (read_only_ && !publication_) { markup += " disabled"; }
        markup += " data-name=\"";
        markup += escape_html(row.name);
        markup += "\" data-type=\"";
        markup += type;
        markup += "\" title=\"Remove variable\"><span>&#215;</span></button></div>";
        return markup;
    }

private:
    const nw::toolset::ObjectVariableSnapshot& snapshot_;
    bool read_only_ = false;
    uint64_t publication_ = 0;
};

bool current_plain_control(Rml::Element* control, const ObjectWorkbenchViewState& state)
{
    if (!control || !control->IsClassSet("object_details_plain_string")
        || control->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_details_publication)) { return false; }
    const auto index = parse_decimal_int32(control->GetAttribute<Rml::String>("data-row", ""));
    if (!index || *index < 0 || static_cast<size_t>(*index) >= state.object_details.rows.size()) { return false; }
    const auto& row = state.object_details.rows[*index];
    return row.editor == ObjectDetailsEditorKind::plain_string && !state.object_details.text_view(row.authored_assignment).empty();
}

bool queue_received_string_edit(Rml::Element* control, const ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend)
{
    if (!state.object_details.external || !active_object_details_matches_tab(state, workspace)
        || !current_plain_control(control, state)) { return false; }
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(control);
    if (!input) { return false; }
    const auto index = *parse_decimal_int32(control->GetAttribute<Rml::String>("data-row", ""));
    const auto& row = state.object_details.rows[index];
    const auto expected = state.object_details.text_view(row.value);
    const auto desired = input->GetValue();
    if (expected == desired) { return true; }
    auto* authoring = backend.server_authoring();
    if (!authoring || authoring->integer_edit || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit || authoring->spatial_edit || authoring->pending || !authoring->outgoing.empty()
        || (authoring->phase != BrowserAuthoringPhase::ready && authoring->phase != BrowserAuthoringPhase::disabled
            && authoring->phase != BrowserAuthoringPhase::disconnected)) { return false; }
    if (desired.size() > object_locstring_text_limit) {
        authoring->diagnostic = "Text exceeds the 16 KiB field limit";
        return false;
    }
    authoring->string_edit = BrowserStringEdit{state.object_details.object,
        std::string{state.object_details.text_view(row.authored_assignment)}, std::string{expected}, desired,
        state.object_details_publication, 0};
    return true;
}

bool current_comment_control(Rml::Element* control, const ObjectWorkbenchViewState& state)
{
    if (!control || !control->IsClassSet("object_comments_input")
        || state.object_workbench_surface != ObjectWorkbenchSurface::comments
        || control->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_details_publication)) { return false; }
    const auto& comment = state.object_details.comment;
    return comment.present && comment.editable
        && !state.object_details.text_view(comment.authored_assignment).empty();
}

bool queue_received_comment_edit(Rml::Element* control, const ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend)
{
    if (!state.object_details.external || !active_object_details_matches_tab(state, workspace)
        || !current_comment_control(control, state)) { return false; }
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(control);
    if (!input) { return false; }
    const auto& comment = state.object_details.comment;
    const auto expected = state.object_details.text_view(comment.value);
    const auto desired = input->GetValue();
    if (expected == desired) { return true; }
    auto* authoring = backend.server_authoring();
    if (!authoring || authoring->integer_edit || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit || authoring->spatial_edit || authoring->pending || !authoring->outgoing.empty()
        || (authoring->phase != BrowserAuthoringPhase::ready && authoring->phase != BrowserAuthoringPhase::disabled
            && authoring->phase != BrowserAuthoringPhase::disconnected)) { return false; }
    if (desired.size() > object_locstring_text_limit) {
        authoring->diagnostic = "Text exceeds the 16 KiB field limit";
        return false;
    }
    authoring->string_edit = BrowserStringEdit{state.object_details.object,
        std::string{state.object_details.text_view(comment.authored_assignment)}, std::string{expected}, desired,
        state.object_details_publication, 0};
    return true;
}

enum class VariableDraftKind { value,
    remove,
    add,
    rename,
    type };

bool queue_received_variable_edits(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, std::string_view name, int32_t type, std::string_view value, VariableDraftKind kind)
{
    const bool add = kind == VariableDraftKind::add;
    const bool remove = kind == VariableDraftKind::remove;
    if (!workspace.read_only || !active_object_variables_match_tab(state, workspace)
        || !state.object_details.external || !state.object_variables_publication) { return false; }
    const auto found = std::ranges::find_if(state.object_variables.rows, [&](const auto& row) {
        return row.variable.name == name && static_cast<int32_t>(row.variable.type) == type;
    });
    if (!add && found == state.object_variables.rows.end()) { return false; }
    auto* authoring = backend.server_authoring();
    if (!authoring || authoring->integer_edit || authoring->string_edit || authoring->spatial_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit
        || authoring->pending || !authoring->outgoing.empty()
        || (authoring->phase != BrowserAuthoringPhase::ready && authoring->phase != BrowserAuthoringPhase::disabled
            && authoring->phase != BrowserAuthoringPhase::disconnected)) { return false; }
    ScalarVariableAssignment row;
    if (add) {
        row.expected = {"variable", ScalarVariableType::integer};
    } else {
        const auto& displayed = found->variable;
        row.expected = {displayed.name, static_cast<ScalarVariableType>(displayed.type), displayed.integer, displayed.floating, displayed.string};
    }
    row.desired = row.expected;
    row.expected_present = !add;
    row.desired_present = true;
    if (kind == VariableDraftKind::rename || kind == VariableDraftKind::type) {
        ScalarVariableAssignment inserted;
        if (kind == VariableDraftKind::rename) {
            if (value.empty() || value.size() > scalar_variable_text_limit || value.find('\0') != value.npos || !nw::string::valid_utf8(value)) {
                authoring->diagnostic = "Variable name requires 1..16384 UTF-8 bytes without NUL";
                return false;
            }
            if (value == row.expected.name) { return true; }
            inserted.expected = {std::string{value}, row.expected.type};
            inserted.desired = row.expected;
            inserted.desired.name = value;
        } else {
            const auto desired = value == "integer" ? std::optional<int32_t>{1}
                : value == "float"                  ? std::optional<int32_t>{2}
                : value == "string"                 ? std::optional<int32_t>{3}
                                                    : parse_decimal_int32(value);
            if (!desired || *desired < 1 || *desired > 3) {
                authoring->diagnostic = "Variable type must be integer, float or string";
                return false;
            }
            if (*desired == type) { return true; }
            inserted.expected = {row.expected.name, static_cast<ScalarVariableType>(*desired)};
            inserted.desired = inserted.expected;
        }
        inserted.desired_present = true;
        row.desired = {row.expected.name, row.expected.type};
        row.desired_present = false;
        authoring->variable_edit = BrowserVariableEdit{state.object_variables.object, state.object_variables_publication, 0, {std::move(row), std::move(inserted)}};
        return true;
    }
    if (remove) {
        row.desired = {row.expected.name, row.expected.type};
        row.desired_present = false;
    } else
        switch (row.desired.type) {
        case ScalarVariableType::integer: {
            const auto parsed = parse_decimal_int32(value);
            if (!parsed) {
                authoring->diagnostic = "Variable requires a signed 32-bit integer";
                return false;
            }
            row.desired.integer = *parsed;
            break;
        }
        case ScalarVariableType::floating: {
            float parsed = 0;
            const auto converted = absl::from_chars(value.data(), value.data() + value.size(), parsed);
            if (converted.ec != std::errc{} || converted.ptr != value.data() + value.size() || !std::isfinite(parsed)) {
                authoring->diagnostic = "Variable requires a finite float32 value";
                return false;
            }
            row.desired.floating = parsed;
            break;
        }
        case ScalarVariableType::string:
            if (value.size() > scalar_variable_text_limit) {
                authoring->diagnostic = "Variable text exceeds 16 KiB";
                return false;
            }
            row.desired.string = value;
            break;
        }
    if (!add && !remove && row.expected == row.desired) { return true; }
    authoring->variable_edit = BrowserVariableEdit{state.object_variables.object, state.object_variables_publication, 0, {std::move(row)}};
    return true;
}

bool queue_received_variable_values(Rml::Element* control, const ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend)
{
    if (!control || (!control->IsClassSet("object_variable_value") && !control->IsClassSet("object_variable_name"))
        || control->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_variables_publication)) { return false; }
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(control);
    if (!input) { return false; }
    const auto type = parse_decimal_int32(input->GetAttribute<Rml::String>("data-type", ""));
    return type && queue_received_variable_edits(state, workspace, backend, input->GetAttribute<Rml::String>("data-name", ""), *type, input->GetValue(), control->IsClassSet("object_variable_name") ? VariableDraftKind::rename : VariableDraftKind::value);
}

bool current_choice_control(Rml::Element* control, const ObjectWorkbenchViewState& state, bool option = false)
{
    if (!control || !state.object_details.external
        || control->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_details_publication)) { return false; }
    const auto parsed = parse_decimal_int32(control->GetAttribute<Rml::String>("data-row", ""));
    const auto index = option ? state.object_details_combobox_row
                              : (parsed && *parsed >= 0 ? std::optional{static_cast<uint32_t>(*parsed)} : std::nullopt);
    if (!index || *index >= state.object_details.rows.size()) { return false; }
    const auto& row = state.object_details.rows[*index];
    return row.editor == ObjectDetailsEditorKind::integer_choice && row.authored_choice_source && row.authored_choice_property > 0
        && (option || control->GetAttribute<Rml::String>("data-current", "") == std::to_string(row.edit_value));
}

bool current_integer_control(Rml::Element* control, const ObjectWorkbenchViewState& state)
{
    if (!control || (!control->IsClassSet("object_details_integer") && !control->IsClassSet("object_details_sound_volume"))
        || control->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_details_publication)) { return false; }
    const auto index = parse_decimal_int32(control->GetAttribute<Rml::String>("data-row", ""));
    if (!index || *index < 0 || static_cast<size_t>(*index) >= state.object_details.rows.size()) { return false; }
    const auto& row = state.object_details.rows[*index];
    return row.authored_schema && row.authored_member && row.editor == (control->IsClassSet("object_details_sound_volume") ? ObjectDetailsEditorKind::sound_volume : ObjectDetailsEditorKind::integer)
        && control->GetAttribute<Rml::String>("data-current", "") == std::to_string(row.edit_value);
}

bool queue_received_integer_edit(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, uint32_t index, int32_t expected, int32_t desired)
{
    if (!state.object_details.external || !active_object_details_matches_tab(state, workspace)
        || index >= state.object_details.rows.size()) { return false; }
    const auto& row = state.object_details.rows[index];
    if (!row.authored_schema || !row.authored_member || row.edit_value != expected
        || (row.editor != ObjectDetailsEditorKind::boolean && row.editor != ObjectDetailsEditorKind::integer && row.editor != ObjectDetailsEditorKind::sound_volume && row.editor != ObjectDetailsEditorKind::door_state)) { return false; }
    const auto minimum = row.editor == ObjectDetailsEditorKind::boolean ? 0 : row.edit_min;
    const auto maximum = row.editor == ObjectDetailsEditorKind::boolean ? 1 : row.edit_max;
    if (desired < minimum || desired > maximum) { return false; }
    if (desired == expected) { return true; }
    auto* authoring = backend.server_authoring();
    if (!authoring || authoring->integer_edit || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit || authoring->spatial_edit || authoring->pending || !authoring->outgoing.empty()
        || (authoring->phase != BrowserAuthoringPhase::ready && authoring->phase != BrowserAuthoringPhase::disabled
            && authoring->phase != BrowserAuthoringPhase::disconnected)) { return false; }
    authoring->integer_edit = BrowserIntegerEdit{{{{state.object_details.object, row.authored_schema, row.authored_member},
                                                     expected, desired, static_cast<uint32_t>(std::max(row.element_index, 0))}},
        state.object_details_publication, 0};
    return true;
}

bool current_text_control(Rml::Element* control, const ObjectWorkbenchViewState& state)
{
    const auto selected = selected_object_workbench_text(state);
    return selected && control
        && control->GetAttribute<Rml::String>("data-publication", "") == std::to_string(state.object_details_publication)
        && control->GetAttribute<Rml::String>("data-field", "") == std::to_string(selected->field);
}

// Object variable text inputs commit on Enter or blur. RmlUi emits Sound
// volume changes throughout a drag, so retain only the newest slider value and
// commit it when that input gesture ends.
class ObjectWorkbenchChangeHandler {
public:
    ObjectWorkbenchChangeHandler(ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
        ToolsetBackend& backend, ShellController& shell, const CommandContext& context)
        : state_{state}
        , workspace_{workspace}
        , backend_{backend}
        , shell_{shell}
        , context_{context}
    {
    }

    void process_event(Rml::Event& event)
    {
        auto* target = event.GetTargetElement();
        if (state_.object_details.external) {
            if (target && (target->IsClassSet("object_variable_value") || target->IsClassSet("object_variable_name"))) {
                if (event == Rml::EventId::Blur && target->IsClassSet("object_variable_value") && !state_.suppress_blur_commit) {
                    (void)queue_received_variable_values(target, state_, workspace_, backend_);
                } else if (event == Rml::EventId::Change) {
                    if (event.GetParameter<bool>("linebreak", false)) {
                        if (queue_received_variable_values(target, state_, workspace_, backend_)) {
                            state_.suppress_blur_commit = true;
                            target->Blur();
                            state_.suppress_blur_commit = false;
                        }
                    } else {
                        reject_invalid_numeric_input(target);
                    }
                }
                return;
            }
            if (target && target->IsClassSet("object_details_plain_string")) {
                if (event == Rml::EventId::Blur && !state_.suppress_blur_commit) {
                    (void)queue_received_string_edit(target, state_, workspace_, backend_);
                } else if (event == Rml::EventId::Change && event.GetParameter<bool>("linebreak", false)) {
                    if (queue_received_string_edit(target, state_, workspace_, backend_)) {
                        state_.suppress_blur_commit = true;
                        target->Blur();
                        state_.suppress_blur_commit = false;
                    }
                }
                return;
            }
            if (target && target->IsClassSet("object_comments_input")) {
                if (event == Rml::EventId::Blur && !state_.suppress_blur_commit) {
                    (void)queue_received_comment_edit(target, state_, workspace_, backend_);
                }
                return;
            }
            if (event == Rml::EventId::Click && workspace_.read_only && locstring_panel_active()
                && state_.locstring_language && Language::has_feminine(*state_.locstring_language)
                && current_text_control(find_ancestor_with_class(target, "object_locstring_gender_toggle"), state_)) {
                if (state_.locstring_authoring.editable && !commit_visible_locstring_draft(target)) { return; }
                state_.locstring_feminine = !state_.locstring_feminine;
                state_.locstring_choose_source = false;
                state_.locstring_panel_rendered = false;
                return;
            }
            if (target && target->IsClassSet("object_details_sound_volume")) {
                if (event == Rml::EventId::Change) {
                    (void)stage_sound_volume(event);
                } else if (event == Rml::EventId::Blur && !state_.suppress_blur_commit) {
                    (void)commit_sound_volume();
                }
                return;
            }
            const bool text_input = target && (target->IsClassSet("object_locstring_text_input") || target->IsClassSet("object_locstring_strref_input"));
            if (!text_input || !state_.locstring_authoring.editable || !current_text_control(target, state_)) { return; }
        }
        if (event == Rml::EventId::Click && target) {
            if (find_ancestor_with_class(target, "object_locstring_gender_toggle")) {
                if (!locstring_panel_active()
                    || !state_.locstring_language
                    || !Language::has_feminine(*state_.locstring_language)
                    || !commit_visible_locstring_draft(target)) { return; }
                state_.locstring_feminine = !state_.locstring_feminine;
                state_.locstring_panel_rendered = false;
                return;
            }
        }
        if (event == Rml::EventId::Change
            && stage_sound_volume(event)) {
            return;
        }
        if (event == Rml::EventId::Blur
            && event.GetTargetElement()
            && event.GetTargetElement()->IsClassSet(
                "object_details_sound_volume")) {
            (void)commit_sound_volume();
            return;
        }
        if (event == Rml::EventId::Change) {
            if (target && (target->IsClassSet("object_locstring_text_input") || target->IsClassSet("object_comments_input"))) { return; }
            if (!event.GetParameter<bool>("linebreak", false)) {
                reject_invalid_numeric_input(target);
                preview_locstring_strref(target);
                return;
            }

            if (commit_input(target)) {
                state_.suppress_blur_commit = true;
                target->Blur();
                state_.suppress_blur_commit = false;
            }
            return;
        }

        if (event != Rml::EventId::Blur || state_.suppress_blur_commit) {
            return;
        }

        (void)commit_input(target);
    }

    bool commit_sound_volume()
    {
        if (!state_.pending_sound_volume) {
            return false;
        }
        const auto pending = std::move(*state_.pending_sound_volume);
        state_.pending_sound_volume.reset();
        if (!active_object_details_matches_tab(state_, workspace_)
            || state_.object_details.object != pending.object
            || workspace_.active_tab_id() != pending.tab_id
            || context_.active_tab_id != pending.tab_id
            || backend_.module_generation() != pending.module_generation
            || (!state_.object_details.external && smalls_rmlui_host().active_object() != pending.object)
            || pending.row >= state_.object_details.rows.size()) {
            return false;
        }
        const auto& row = state_.object_details.rows[pending.row];
        if (row.kind != ObjectDetailsRowKind::value
            || row.editor != ObjectDetailsEditorKind::sound_volume
            || row.edit_value != pending.current) {
            return false;
        }
        if (state_.object_details.external) {
            if (!workspace_.read_only || context_.workspace != &workspace_
                || pending.publication != state_.object_details_publication
                || row.authored_schema != pending.schema || row.authored_member != pending.member) { return false; }
            return queue_received_integer_edit(state_, workspace_, backend_, pending.row, pending.current, pending.desired);
        }
        if (pending.current == pending.desired) {
            return true;
        }
        const std::string row_text = std::to_string(pending.row);
        const std::string current = std::to_string(pending.current);
        const std::string desired = std::to_string(pending.desired);
        const auto result = backend_.execute_command(
            "object.details.set_integer",
            {row_text, current, desired},
            context_);
        append_command_results(shell_, {&result, 1});
        return result.ok();
    }

    bool select_locstring_source(Rml::Element* source, int32_t key)
    {
        std::optional<LanguageID> language;
        if (!locstring_panel_active()
            || !locstring_source_language(key, language)) { return false; }
        if (state_.object_details.external) {
            if (!workspace_.read_only || !current_text_control(source, state_)) { return false; }
            if (state_.locstring_authoring.editable && !commit_visible_locstring_draft(source)) { return false; }
        } else if (!commit_visible_locstring_draft(source)) {
            return false;
        }
        state_.locstring_choose_source = false;
        state_.locstring_language = language;
        state_.locstring_feminine = false;
        state_.locstring_panel_rendered = false;
        return true;
    }

private:
    void preview_locstring_strref(Rml::Element* target) const
    {
        if (!target || !target->IsClassSet("object_locstring_strref_input")
            || !locstring_panel_active() || state_.locstring_language
            || !state_.locstring_panel_rendered) { return; }
        auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(target);
        auto* preview = find_el(target->GetOwnerDocument(), "object_locstring_resolved");
        if (!input || !preview) { return; }
        preview->SetInnerRML(locstring_strref_preview_markup(
            nw::toolset::parse_locstring_strref(input->GetValue())));
    }

    bool locstring_panel_active() const
    {
        return state_.object_workbench_surface == ObjectWorkbenchSurface::locstring
            && state_.locstring_row
            && *state_.locstring_row < state_.object_details.rows.size()
            && state_.object_details.rows[*state_.locstring_row].editor
            == ObjectDetailsEditorKind::locstring
            && active_object_details_matches_tab(state_, workspace_)
            && context_.active_tab_id == workspace_.active_tab_id()
            && (state_.object_details.external ? selected_object_workbench_text(state_).has_value()
                                               : smalls_rmlui_host().active_object() == state_.object_details.object);
    }

    bool commit_visible_locstring_draft(Rml::Element* source)
    {
        auto* doc = source ? source->GetOwnerDocument() : nullptr;
        if (!doc) { return false; }
        if (state_.locstring_language) {
            auto* text = find_el(doc, "object_locstring_text");
            auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(text);
            return input && (input->GetValue() == state_.locstring_text_before || commit_input(text));
        }
        Rml::ElementList fields;
        doc->GetElementsByClassName(fields, "object_locstring_strref_input");
        if (fields.empty()) { return false; }
        auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(fields.front());
        if (!input) { return false; }
        const std::string current = fields.front()->GetAttribute<Rml::String>(
            "data-current", "");
        const std::string displayed = current == std::to_string(UINT32_MAX)
            ? std::string{}
            : current;
        return input->GetValue() == displayed || commit_input(fields.front());
    }

    bool stage_sound_volume(Rml::Event& event)
    {
        auto* target = event.GetTargetElement();
        if (!target
            || !target->IsClassSet("object_details_sound_volume")) {
            return false;
        }
        auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(target);
        if (!input) {
            state_.pending_sound_volume.reset();
            return true;
        }
        const float event_value = event.GetParameter<float>("value", -1.0f);
        if (!std::isfinite(event_value) || event_value < 0.0f || event_value > 10.0f) {
            state_.pending_sound_volume.reset();
            return true;
        }
        const int32_t editor_value = static_cast<int32_t>(std::lround(event_value));
        const auto stored_value = std::abs(
                                      event_value - static_cast<float>(editor_value))
                < 0.001f
            ? nw::toolset::sound_volume_storage_value(editor_value)
            : std::nullopt;
        const auto row = parse_decimal_int32(input->GetAttribute<Rml::String>(
            "data-row", ""));
        const auto current = parse_decimal_int32(
            input->GetAttribute<Rml::String>("data-current", ""));
        if (!stored_value || !row || *row < 0 || !current
            || !active_object_details_matches_tab(state_, workspace_)
            || context_.active_tab_id != workspace_.active_tab_id()
            || (!state_.object_details.external && smalls_rmlui_host().active_object() != state_.object_details.object)
            || static_cast<size_t>(*row) >= state_.object_details.rows.size()) {
            state_.pending_sound_volume.reset();
            return true;
        }
        const auto& details_row = state_.object_details.rows[static_cast<size_t>(*row)];
        if (details_row.kind != ObjectDetailsRowKind::value
            || details_row.editor
                != nw::toolset::ObjectDetailsEditorKind::sound_volume
            || details_row.edit_value != *current) {
            state_.pending_sound_volume.reset();
            return true;
        }
        if (state_.object_details.external && (!workspace_.read_only || context_.workspace != &workspace_ || !details_row.authored_schema || !details_row.authored_member || input->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state_.object_details_publication))) {
            state_.pending_sound_volume.reset();
            return true;
        }
        state_.pending_sound_volume = PendingSoundVolume{
            .publication = state_.object_details_publication,
            .schema = details_row.authored_schema,
            .member = details_row.authored_member,
            .object = state_.object_details.object,
            .tab_id = workspace_.active_tab_id(),
            .module_generation = backend_.module_generation(),
            .row = static_cast<uint32_t>(*row),
            .current = *current,
            .desired = *stored_value,
        };
        if (auto* value = input->GetNextSibling(); value
            && value->IsClassSet("object_details_sound_volume_value")) {
            value->SetInnerRML(std::to_string(editor_value));
        }
        return true;
    }

    static void reject_invalid_numeric_input(Rml::Element* target)
    {
        const bool strref = target && target->IsClassSet("object_locstring_strref_input");
        if (!strref && (!target || !target->IsClassSet("object_variable_value"))) {
            return;
        }

        auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(target);
        if (!input) {
            return;
        }

        const Rml::String value = input->GetValue();
        bool valid = false;
        if (strref) {
            valid = nw::toolset::valid_locstring_strref_input_prefix(value);
        } else {
            const auto type_value = parse_decimal_int32(
                input->GetAttribute<Rml::String>("data-type", ""));
            if (!type_value) { return; }
            const auto type = static_cast<nw::toolset::ObjectVariableType>(*type_value);
            if (type == nw::toolset::ObjectVariableType::string) { return; }
            valid = nw::toolset::valid_object_variable_input_prefix(type, value);
        }
        if (valid) {
            input->SetAttribute("data-last-valid", value);
            return;
        }

        int selection_start = 0;
        input->GetSelection(&selection_start, nullptr, nullptr);
        const Rml::String previous = input->GetAttribute<Rml::String>(
            "data-last-valid", "");
        const auto rml_character_count = [](const Rml::String& text) {
            return static_cast<int>(std::min(
                Rml::StringUtilities::LengthUTF8(text),
                static_cast<size_t>(std::numeric_limits<int>::max())));
        };
        const int value_characters = rml_character_count(value);
        const int previous_characters = rml_character_count(previous);
        const int inserted_characters = std::max(
            value_characters - previous_characters, 0);
        const int cursor = std::clamp(
            selection_start - inserted_characters, 0, previous_characters);
        input->SetValue(previous);
        input->SetSelectionRange(cursor, cursor);
    }

    bool commit_input(Rml::Element* target)
    {
        const bool panel_text = target && target->IsClassSet("object_locstring_text_input");
        const bool panel_strref = target && target->IsClassSet("object_locstring_strref_input");
        if (panel_text || panel_strref) {
            auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(target);
            const auto row_index = parse_decimal_int32(target->GetAttribute<Rml::String>("data-row", ""));
            if (!input || !row_index || *row_index < 0
                || !locstring_panel_active() || !state_.locstring_panel_rendered
                || !state_.locstring_row
                || static_cast<uint32_t>(*row_index) != *state_.locstring_row
                || static_cast<size_t>(*row_index) >= state_.object_details.rows.size()
                || state_.object_details.rows[static_cast<size_t>(*row_index)].editor
                    != ObjectDetailsEditorKind::locstring) {
                return false;
            }
            const std::string row_text = std::to_string(*row_index);
            std::string desired = input->GetValue();
            CommandResult result;
            if (state_.object_details.external) {
#ifdef ROLLNW_WITH_SERVER
                auto* authoring = backend_.server_authoring();
                const auto selection = selected_object_workbench_assignment(state_);
                if (!authoring || !selection || !current_text_control(target, state_)
                    || panel_strref != (selection->translation == UINT32_MAX)) { return false; }
                const auto expected = panel_text ? state_.locstring_text_before : target->GetAttribute<Rml::String>("data-current", "");
                if (desired == expected || (panel_strref && desired.empty() && expected == std::to_string(UINT32_MAX))) { return true; }
                std::string error;
                if (!submit_browser_text_editor(*authoring, state_.locstring_authoring, *selection,
                        expected, desired, server::detail::network_time_ms(), error)) {
                    authoring->diagnostic = error;
                    state_.locstring_diagnostic = std::move(error);
                    state_.locstring_panel_rendered = false;
                    return false;
                }
                state_.locstring_diagnostic = "Waiting for server confirmation...";
                state_.locstring_panel_rendered = false;
                return true;
#else
                return false;
#endif
            }
            if (panel_text) {
                if (!state_.locstring_language) { return false; }
                const auto runtime_id = Language::to_runtime_id(*state_.locstring_language,
                    state_.locstring_feminine);
                if (target->GetAttribute<Rml::String>("data-runtime", "")
                    != std::to_string(runtime_id)) { return false; }
                if (desired == state_.locstring_text_before) { return true; }
                const std::string language_text = std::to_string(runtime_id);
                result = backend_.execute_command("object.details.set_locstring_text",
                    {row_text, language_text, state_.locstring_text_before, desired}, context_);
            } else {
                if (state_.locstring_language) { return false; }
                const std::string expected = target->GetAttribute<Rml::String>("data-current", "");
                const auto parsed = nw::toolset::parse_locstring_strref(desired);
                const std::string displayed = expected == std::to_string(UINT32_MAX)
                    ? std::string{}
                    : expected;
                if (!parsed) {
                    input->SetValue(displayed);
                    target->SetAttribute("data-last-valid", displayed);
                    preview_locstring_strref(target);
                    return false;
                }
                desired = *parsed == UINT32_MAX ? "" : std::to_string(*parsed);
                input->SetValue(desired);
                target->SetAttribute("data-last-valid", desired);
                preview_locstring_strref(target);
                if (desired == displayed) { return true; }
                result = backend_.execute_command("object.details.set_locstring_strref",
                    {row_text, expected, desired}, context_);
            }
            append_command_results(shell_, {&result, 1});
            if (result.ok()) {
                if (panel_text) {
                    state_.locstring_text_before = desired;
                } else {
                    target->SetAttribute("data-current",
                        desired.empty() ? std::to_string(UINT32_MAX) : desired);
                    state_.locstring_panel_rendered = false;
                }
            }
            return result.ok();
        }
        const bool rename = target && target->IsClassSet("object_variable_name");
        const bool set_value = target && target->IsClassSet("object_variable_value");
        if (set_value && workspace_.read_only) { return queue_received_variable_values(target, state_, workspace_, backend_); }
        if ((!rename && !set_value) || workspace_.read_only || state_.object_variables.read_only) {
            return false;
        }

        auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(target);
        if (!input) {
            return false;
        }

        const std::string name = input->GetAttribute<Rml::String>("data-name", "");
        const std::string type = input->GetAttribute<Rml::String>("data-type", "");
        const std::string desired = input->GetValue();
        const auto result = backend_.execute_command(
            rename ? "object.variables.rename" : "object.variables.set_value",
            {name, type, desired},
            context_);
        append_command_results(shell_, {&result, 1});
        return result.ok();
    }

    ObjectWorkbenchViewState& state_;
    const WorkspaceState& workspace_;
    ToolsetBackend& backend_;
    ShellController& shell_;
    const CommandContext& context_;
};

void hydrate_creature_workbench(Rml::ElementDocument* doc, const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    if (!find_el(doc, "creature_surface_details")) {
        return;
    }

    struct CreatureSurfaceElements {
        const char* tab_id;
        const char* surface_id;
        ObjectWorkbenchSurface surface;
    };
    static constexpr std::array surfaces{
        CreatureSurfaceElements{"creature_tab_details", "creature_surface_details",
            ObjectWorkbenchSurface::details},
        CreatureSurfaceElements{"", "object_surface_locstring",
            ObjectWorkbenchSurface::locstring},
        CreatureSurfaceElements{"creature_tab_sheet", "creature_surface_sheet",
            ObjectWorkbenchSurface::sheet},
        CreatureSurfaceElements{"creature_tab_variables", "creature_surface_variables",
            ObjectWorkbenchSurface::variables},
        CreatureSurfaceElements{"creature_tab_classes", "creature_surface_classes",
            ObjectWorkbenchSurface::classes},
        CreatureSurfaceElements{"creature_tab_appearance", "creature_surface_appearance",
            ObjectWorkbenchSurface::appearance},
        CreatureSurfaceElements{"creature_tab_feats", "creature_surface_feats",
            ObjectWorkbenchSurface::feats},
        CreatureSurfaceElements{"creature_tab_spells", "creature_surface_spells",
            ObjectWorkbenchSurface::spells},
        CreatureSurfaceElements{"creature_tab_inventory", "creature_surface_inventory",
            ObjectWorkbenchSurface::inventory},
        CreatureSurfaceElements{"creature_tab_comments", "creature_surface_comments",
            ObjectWorkbenchSurface::comments},
    };
    for (const auto& elements : surfaces) {
        if (elements.tab_id[0] != '\0') {
            if (auto* tab = find_el(doc, elements.tab_id)) {
                tab->SetClass("active", state.object_workbench_surface == elements.surface);
            }
        }
        if (auto* surface = find_el(doc, elements.surface_id)) {
            surface->SetClass("active", state.object_workbench_surface == elements.surface);
        }
    }

    const auto* active_tab = workspace.active_tab();
    const bool show_header = active_tab
        && active_tab->kind == nw::toolset::WorkspaceTabKind::area
        && active_object_matches_tab(state, workspace)
        && state.object_details.object.type == nw::ObjectType::creature;
    if (auto* header = find_el(doc, "creature_object_header")) {
        header->SetClass("visible", show_header);
    }
    if (show_header) {
        if (auto* title = find_el(doc, "creature_object_title")) {
            title->SetInnerRML(escape_html(
                workbench_object_title(state)));
        }
    }

    std::string markup;
    switch (state.object_workbench_surface) {
    case ObjectWorkbenchSurface::classes:
        append_creature_classes_markup(markup, state.creature_view, object_workbench_target(state, workspace));
        if (auto* target = find_el(doc, "creature_classes_dynamic")) {
            target->SetInnerRML(markup);
        }
        break;
    case ObjectWorkbenchSurface::appearance:
        markup.clear();
        // Native managed-list refresh may run before the selected server data
        // arrives. Never expose those retained rows as this external owner.
        if (auto* body = find_el(doc, "body_part_editor")) {
            if (state.appearance_view.external && !state.appearance_view.received) {
                body->SetProperty("display", "none");
            } else {
                body->RemoveProperty("display");
            }
        }
        if (active_color_editor_matches_tab(state.appearance_view, object_workbench_target(state, workspace))) {
            append_creature_color_selector_markup(markup, state.appearance_view, object_workbench_target(state, workspace));
        } else if (state.appearance_view.appearance_selector_open) {
            append_appearance_selector_markup(markup, state.appearance_view);
        } else {
            if (auto* main = find_el(doc, "creature_appearance_main")) {
                main->SetClass("active", true);
            }
            if (auto* modal = find_el(doc, "creature_appearance_modal_dynamic")) {
                modal->SetClass("active", false);
                modal->SetInnerRML("");
            }
            std::string primary_markup;
            append_appearance_catalog_field_markup(
                primary_markup, state.appearance_view, AppearanceEditorField::appearance);
            if (auto* primary = find_el(
                    doc, "creature_appearance_primary_dynamic")) {
                primary->SetInnerRML(primary_markup);
            }
            std::string secondary_markup;
            append_creature_accessories_markup(secondary_markup, state.appearance_view, object_workbench_target(state, workspace));
            append_creature_colors_markup(secondary_markup, state.appearance_view, object_workbench_target(state, workspace));
            if (auto* secondary = find_el(
                    doc, "creature_appearance_secondary_dynamic")) {
                secondary->SetInnerRML(secondary_markup);
            }
            break;
        }
        if (auto* main = find_el(doc, "creature_appearance_main")) {
            main->SetClass("active", false);
        }
        if (auto* modal = find_el(doc, "creature_appearance_modal_dynamic")) {
            modal->SetClass("active", true);
            modal->SetInnerRML(markup);
        }
        break;
    case ObjectWorkbenchSurface::feats:
        if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(find_el(doc, "creature_feat_search"))) {
            input->SetValue(state.creature_view.creature_feat_query);
        }
        break;
    case ObjectWorkbenchSurface::spells:
        append_creature_spell_markup(markup, state.creature_view, object_workbench_target(state, workspace));
        if (auto* target = find_el(doc, "creature_spells_dynamic")) {
            target->SetInnerRML(markup);
        }
        break;
    case ObjectWorkbenchSurface::inventory:
        append_creature_inventory_markup(markup, state.inventory_view, object_workbench_target(state, workspace));
        if (auto* target = find_el(doc, "creature_inventory_dynamic")) {
            target->SetInnerRML(markup);
        }
        break;
    default:
        break;
    }

    markup.clear();
    append_creature_workbench_overlay_markup(markup, state.creature_view, object_workbench_target(state, workspace));
    if (auto* overlays = find_el(doc, "creature_workbench_dynamic_overlays")) {
        overlays->SetInnerRML(markup);
    }
}

void hydrate_item_workbench(Rml::ElementDocument* doc, const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    if (!find_el(doc, "item_surface_details")) { return; }
    const bool read_only = (workspace.read_only || state.object_details.external) && !state.item_properties_editable;
    for (const auto& [id, title] : {std::pair{"item_property_add", "Add selected property"},
             std::pair{"item_property_remove", "Remove selected property"}}) {
        if (auto* button = find_el(doc, id)) {
            if (read_only) {
                button->SetAttribute("disabled", true);
            } else {
                button->RemoveAttribute("disabled");
            }
            button->SetAttribute("title", read_only ? "Read-only inspection" : title);
        }
    }
    if (auto* hint = doc->QuerySelector(".item_property_edit_hint")) {
        hint->SetInnerRML(read_only ? "Read-only inspection" : "Click highlighted values to edit");
    }
    if (auto* available = find_el(doc, "item_available_property_rows")) {
        available->SetAttribute("data-empty-text", (state.object_details.external && !state.item_properties_editable) ? "Property assignment is unavailable in read-only inspection." : "No properties are available for this item type.");
    }
    if (auto* inventory = find_el(doc, "item_surface_inventory")) {
        std::string markup;
        append_creature_inventory_markup(markup, state.inventory_view, object_workbench_target(state, workspace));
        inventory->SetInnerRML(markup);
    }
    const auto surface = state.object_workbench_surface;
    struct ItemSurfaceElements {
        const char* tab_id;
        const char* surface_id;
        ObjectWorkbenchSurface surface;
    };
    static constexpr std::array surfaces{
        ItemSurfaceElements{"item_tab_details", "item_surface_details",
            ObjectWorkbenchSurface::details},
        ItemSurfaceElements{"", "object_surface_locstring",
            ObjectWorkbenchSurface::locstring},
        ItemSurfaceElements{"item_tab_variables", "item_surface_variables",
            ObjectWorkbenchSurface::variables},
        ItemSurfaceElements{"item_tab_appearance", "item_surface_appearance",
            ObjectWorkbenchSurface::appearance},
        ItemSurfaceElements{"item_tab_item_properties", "item_surface_item_properties",
            ObjectWorkbenchSurface::item_properties},
        ItemSurfaceElements{"item_tab_inventory", "item_surface_inventory",
            ObjectWorkbenchSurface::inventory},
        ItemSurfaceElements{"item_tab_comments", "item_surface_comments",
            ObjectWorkbenchSurface::comments},
    };
    for (const auto& elements : surfaces) {
        if (elements.tab_id[0] != '\0') {
            if (auto* tab = find_el(doc, elements.tab_id)) {
                tab->SetClass("active", surface == elements.surface);
            }
        }
        if (auto* element = find_el(doc, elements.surface_id)) {
            element->SetClass("active", surface == elements.surface);
        }
    }

    const auto* active_tab = workspace.active_tab();
    const bool show_header = active_tab
        && (active_tab->kind == nw::toolset::WorkspaceTabKind::area
            || (active_tab->kind == WorkspaceTabKind::preview && state.object_details.external && !state.inventory_item_parents.empty()))
        && active_object_matches_tab(state, workspace)
        && state.object_details.object.type == nw::ObjectType::item;
    if (auto* header = find_el(doc, "item_object_header")) {
        header->SetClass("visible", show_header);
    }
    if (auto* back = find_el(doc, "item_object_back")) {
        const bool nested = show_header && !state.inventory_item_parents.empty();
        back->SetClass("inventory_item_back", nested);
        back->SetClass("area_object_list_back", !nested);
        back->SetAttribute("title", nested ? "Back to " + (state.object_details.external ? state.inventory_item_parents.back().title : live_object_display_name(state.inventory_item_parents.back().object)) : std::string{"Back to placed objects"});
    }
    if (show_header) {
        if (auto* title = find_el(doc, "item_object_title")) {
            title->SetInnerRML(escape_html(
                workbench_object_title(state)));
        }
    }
}

void hydrate_door_workbench(Rml::ElementDocument* doc, const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    if (!find_el(doc, "door_surface_details")) {
        return;
    }

    struct DoorSurfaceElements {
        const char* tab_id;
        const char* surface_id;
        ObjectWorkbenchSurface surface;
    };
    static constexpr std::array surfaces{
        DoorSurfaceElements{"door_tab_details", "door_surface_details",
            ObjectWorkbenchSurface::details},
        DoorSurfaceElements{"", "object_surface_locstring",
            ObjectWorkbenchSurface::locstring},
        DoorSurfaceElements{"door_tab_variables", "door_surface_variables",
            ObjectWorkbenchSurface::variables},
        DoorSurfaceElements{"door_tab_appearance", "door_surface_appearance",
            ObjectWorkbenchSurface::appearance},
        DoorSurfaceElements{"door_tab_comments", "door_surface_comments",
            ObjectWorkbenchSurface::comments},
    };
    for (const auto& elements : surfaces) {
        if (elements.tab_id[0] != '\0') {
            if (auto* tab = find_el(doc, elements.tab_id)) {
                tab->SetClass("active", state.object_workbench_surface == elements.surface);
            }
        }
        if (auto* surface = find_el(doc, elements.surface_id)) {
            surface->SetClass("active", state.object_workbench_surface == elements.surface);
        }
    }

    const auto* active_tab = workspace.active_tab();
    const bool show_header = active_tab
        && active_tab->kind == nw::toolset::WorkspaceTabKind::area
        && active_object_matches_tab(state, workspace)
        && state.object_details.object.type == nw::ObjectType::door;
    if (auto* header = find_el(doc, "door_object_header")) {
        header->SetClass("visible", show_header);
    }
    if (show_header) {
        if (auto* title = find_el(doc, "door_object_title")) {
            title->SetInnerRML(escape_html(
                workbench_object_title(state)));
        }
    }

    if (state.object_workbench_surface == ObjectWorkbenchSurface::appearance) {
        std::string markup;
        if (state.appearance_view.appearance_selector_open) {
            append_appearance_selector_markup(markup, state.appearance_view);
        } else {
            append_door_appearance_markup(markup, state.appearance_view);
        }
        if (auto* target = find_el(doc, "door_appearance_dynamic")) {
            target->SetInnerRML(markup);
        }
    }
}

void hydrate_placeable_workbench(Rml::ElementDocument* doc, const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    if (!find_el(doc, "placeable_surface_details")) {
        return;
    }

    struct PlaceableSurfaceElements {
        const char* tab_id;
        const char* surface_id;
        ObjectWorkbenchSurface surface;
    };
    static constexpr std::array surfaces{
        PlaceableSurfaceElements{"placeable_tab_details", "placeable_surface_details",
            ObjectWorkbenchSurface::details},
        PlaceableSurfaceElements{"", "object_surface_locstring",
            ObjectWorkbenchSurface::locstring},
        PlaceableSurfaceElements{"placeable_tab_variables", "placeable_surface_variables",
            ObjectWorkbenchSurface::variables},
        PlaceableSurfaceElements{"placeable_tab_appearance", "placeable_surface_appearance",
            ObjectWorkbenchSurface::appearance},
        PlaceableSurfaceElements{"placeable_tab_inventory", "placeable_surface_inventory",
            ObjectWorkbenchSurface::inventory},
        PlaceableSurfaceElements{"placeable_tab_comments", "placeable_surface_comments",
            ObjectWorkbenchSurface::comments},
    };
    for (const auto& elements : surfaces) {
        if (elements.tab_id[0] != '\0') {
            if (auto* tab = find_el(doc, elements.tab_id)) {
                tab->SetClass("active", state.object_workbench_surface == elements.surface);
            }
        }
        if (auto* surface = find_el(doc, elements.surface_id)) {
            surface->SetClass("active", state.object_workbench_surface == elements.surface);
        }
    }

    const auto* active_tab = workspace.active_tab();
    const bool show_header = active_tab
        && active_tab->kind == nw::toolset::WorkspaceTabKind::area
        && active_object_matches_tab(state, workspace)
        && state.object_details.object.type == nw::ObjectType::placeable;
    if (auto* header = find_el(doc, "placeable_object_header")) {
        header->SetClass("visible", show_header);
    }
    if (show_header) {
        if (auto* title = find_el(doc, "placeable_object_title")) {
            title->SetInnerRML(escape_html(
                workbench_object_title(state)));
        }
    }

    if (state.object_workbench_surface == ObjectWorkbenchSurface::appearance) {
        std::string markup;
        if (state.appearance_view.appearance_selector_open) {
            append_appearance_selector_markup(markup, state.appearance_view);
        } else {
            append_placeable_appearance_markup(markup, state.appearance_view);
        }
        if (auto* target = find_el(doc, "placeable_appearance_dynamic")) {
            target->SetInnerRML(markup);
        }
    } else if (state.object_workbench_surface == ObjectWorkbenchSurface::inventory) {
        std::string markup;
        append_creature_inventory_markup(markup, state.inventory_view, object_workbench_target(state, workspace));
        if (auto* target = find_el(doc, "placeable_inventory_dynamic")) {
            target->SetInnerRML(markup);
        }
    }
}

} // namespace

CommandResult submit_workbench_variable_commands(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, const CommandInvocation& invocation, const CommandContext& context)
{
    if (invocation.command_id == "object.variables.add" && invocation.args.empty()
        && context.workspace == &workspace && context.active_tab_id == workspace.active_tab_id()) {
        if (queue_received_variable_edits(state, workspace, backend, "variable", 1, "0", VariableDraftKind::add)) {
            return {CommandStatus::pending, "", CommandOutputChannel::none};
        }
        return {CommandStatus::rejected, "Variable creation is unavailable or another edit is pending", CommandOutputChannel::warn};
    }
    const bool remove = invocation.command_id == "object.variables.remove";
    const bool rename = invocation.command_id == "object.variables.rename";
    const bool set_type = invocation.command_id == "object.variables.set_type";
    if ((!remove && !rename && !set_type && invocation.command_id != "object.variables.set_value")
        || context.workspace != &workspace || context.active_tab_id != workspace.active_tab_id()
        || invocation.args.size() != (remove ? 2u : 3u)) {
        return {CommandStatus::rejected, "Variable command or active selection is unavailable", CommandOutputChannel::warn};
    }
    const auto type_text = command_arg_string(invocation.args, 1);
    const auto type = type_text == "integer" ? std::optional<int32_t>{1}
        : type_text == "float"               ? std::optional<int32_t>{2}
        : type_text == "string"              ? std::optional<int32_t>{3}
                                             : parse_decimal_int32(type_text);
    const auto kind = remove ? VariableDraftKind::remove
        : rename             ? VariableDraftKind::rename
        : set_type           ? VariableDraftKind::type
                             : VariableDraftKind::value;
    const auto value = remove ? std::string{} : command_arg_string(invocation.args, 2);
    if (!type || !queue_received_variable_edits(state, workspace, backend, command_arg_string(invocation.args, 0), *type, value, kind)) {
        const auto* authoring = backend.server_authoring();
        return {CommandStatus::rejected, authoring && !authoring->diagnostic.empty() ? authoring->diagnostic : "Variable is unavailable, stale, or another edit is pending", CommandOutputChannel::warn};
    }
    return {backend.server_authoring()->variable_edit ? CommandStatus::pending : CommandStatus::noop,
        "", CommandOutputChannel::none};
}

void hide_object_variable_warning_tooltip(
    Rml::ElementDocument* doc, ObjectWorkbenchViewState& state)
{
    if (state.active_object_variable_warning.empty()) {
        return;
    }
    state.active_object_variable_warning.clear();
    if (auto* tooltip = find_el(doc, "object_variable_warning_tooltip")) {
        tooltip->SetProperty("display", "none");
    }
}

// One window has one pointer and one transient warning tooltip. This is a true
// UI singleton; there is no batch of simultaneous hover targets to process.
void sync_object_variable_warning_tooltip(Rml::ElementDocument* doc,
    ObjectWorkbenchViewState& state, bool palette_visible,
    Rml::Element* hit,
    Rml::Vector2f point,
    int viewport_width,
    int viewport_height)
{
    auto* warning = state.object_workbench_surface == ObjectWorkbenchSurface::variables
            && !palette_visible
        ? find_ancestor_with_class(hit, "object_variable_field_warning")
        : nullptr;
    const std::string description = warning
        ? warning->GetAttribute<Rml::String>("data-tooltip", "")
        : std::string{};
    if (description.empty() || viewport_width <= 16 || viewport_height <= 16) {
        hide_object_variable_warning_tooltip(doc, state);
        return;
    }

    auto* tooltip = find_el(doc, "object_variable_warning_tooltip");
    if (!tooltip) {
        state.active_object_variable_warning.clear();
        return;
    }
    if (description != state.active_object_variable_warning) {
        state.active_object_variable_warning = description;
        tooltip->SetInnerRML(escape_html(description));
    }

    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(tooltip);
    const int margin = static_cast<int>(std::lround(8 * scale));
    if (viewport_width <= 2 * margin || viewport_height <= 2 * margin) {
        hide_object_variable_warning_tooltip(doc, state);
        return;
    }
    const int pointer_offset = static_cast<int>(std::lround(14 * scale));
    const int preferred_width = static_cast<int>(std::lround(280 * scale));
    const int estimated_height = static_cast<int>(std::lround(54 * scale));
    const int width = std::min(preferred_width, viewport_width - 2 * margin);
    const int max_left = std::max(margin, viewport_width - width - margin);
    const int left = std::clamp(
        static_cast<int>(std::lround(point.x)) + pointer_offset,
        margin,
        max_left);
    int top = static_cast<int>(std::lround(point.y)) + pointer_offset;
    if (top + estimated_height > viewport_height - margin) {
        top = static_cast<int>(std::lround(point.y))
            - estimated_height - pointer_offset;
    }
    top = std::clamp(top, margin,
        std::max(margin, viewport_height - estimated_height - margin));

    tooltip->SetProperty("display", "block");
    tooltip->SetProperty("width", std::to_string(width) + "px");
    tooltip->SetProperty("left", std::to_string(left) + "px");
    tooltip->SetProperty("top", std::to_string(top) + "px");
}

bool active_tab_has_object_workbench(const nw::toolset::WorkspaceTab* active_tab)
{
    return active_tab
        && (active_tab->kind == nw::toolset::WorkspaceTabKind::preview
            || active_tab->kind == nw::toolset::WorkspaceTabKind::area
            || active_tab->kind == nw::toolset::WorkspaceTabKind::home);
}

ObjectWorkbenchTarget object_workbench_target(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    const auto* tab = workspace.active_tab();
    return {.object = state.object_details.object,
        .surface = state.object_workbench_surface,
        .matches_active_tab = active_tab_has_object_workbench(tab) && state.active_object_tab_id == tab->id
            && (!state.object_details.external || state.object_resource == tab->detail),
        .area_tab = tab && tab->kind == WorkspaceTabKind::area,
        .details_ready = state.object_details.status == ObjectDetailsStatus::ready,
        .external = state.object_details.external,
        .preview_tab = tab && tab->kind == WorkspaceTabKind::preview};
}

bool active_object_details_matches_tab(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    const auto* active_tab = workspace.active_tab();
    return active_tab_has_object_workbench(active_tab)
        && state.active_object_tab_id == active_tab->id
        && (!state.object_details.external || state.object_resource == active_tab->detail)
        && state.object_details.status == nw::toolset::ObjectDetailsStatus::ready;
}

void refresh_object_workbench_queries(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, const ToolsetBackend& backend, uint64_t resource_generation)
{
    const auto query_value = [&](const char* id) {
        auto* input = find_el(doc, id);
        if (auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(input)) {
            return control->GetValue();
        }
        return input ? input->GetAttribute<Rml::String>("value", "") : Rml::String{};
    };
    if (state.object_workbench_surface == ObjectWorkbenchSurface::feats) {
        const auto query = query_value("creature_feat_search");
        if (query != state.creature_view.creature_feat_query) {
            state.creature_view.creature_feat_query = query;
            if (state.object_details.object.type == ObjectType::creature
                && active_object_details_matches_tab(state, workspace)) {
                rebuild_active_creature_feats(state.creature_view, state.object_details.object);
                state.creature_view.creature_feat_list.set_scroll_top(0);
                (void)sync_creature_feat_window(doc, state.creature_view, object_workbench_target(state, workspace), true);
            }
        }
    }
    if (state.object_workbench_surface == ObjectWorkbenchSurface::spells) {
        const auto query = query_value("creature_spell_search");
        if (query != state.creature_view.creature_spell_query) {
            state.creature_view.creature_spell_query = query;
            if (state.object_details.object.type == ObjectType::creature
                && active_object_details_matches_tab(state, workspace)) {
                filter_active_creature_spells(state.creature_view);
                state.creature_view.creature_spell_list.set_scroll_top(0);
                (void)sync_creature_spell_window(doc, state.creature_view, object_workbench_target(state, workspace), true);
            }
        }
    }
    if (state.object_workbench_surface == ObjectWorkbenchSurface::appearance
        && state.appearance_view.appearance_selector_open) {
        const auto query = query_value("appearance_search");
        if (query != state.appearance_view.appearance_query) {
            state.appearance_view.appearance_query = query;
            if (appearance_catalog_kind(state.object_details.object.type)
                && active_object_details_matches_tab(state, workspace)) {
                rebuild_active_appearances(state.appearance_view, backend.module_generation(), state.object_details.object);
                state.appearance_view.appearance_list.set_scroll_top(0);
                (void)sync_appearance_window(doc, state.appearance_view, object_workbench_target(state, workspace), true);
            }
        }
    }
    if (active_sound_resource_selector_matches_tab(state.appearance_view, object_workbench_target(state, workspace))) {
        const auto query = query_value("sound_catalog_search");
        if (query != state.appearance_view.sound_catalog_query) {
            state.appearance_view.sound_catalog_query = query;
            rebuild_sound_catalog(state.appearance_view, resource_generation, true);
            state.appearance_view.sound_catalog_list.set_scroll_top(0);
            (void)sync_sound_catalog_window(doc, state.appearance_view, object_workbench_target(state, workspace), resource_generation, true);
        }
    }
}

bool active_object_matches_tab(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    const auto* active_tab = workspace.active_tab();
    return active_tab_has_object_workbench(active_tab)
        && state.active_object_tab_id == active_tab->id
        && (!state.object_details.external || state.object_resource == active_tab->detail)
        && state.object_details.object.type != nw::ObjectType::invalid;
}

size_t active_details_row_count(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    return active_object_details_matches_tab(state, workspace) ? state.object_details.rows.size() : 0;
}

bool active_object_variables_match_tab(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    return active_object_matches_tab(state, workspace)
        && state.object_variables.object == state.object_details.object
        && state.object_variables.status
        == nw::toolset::ObjectVariableSnapshotStatus::ready;
}

void configure_object_variable_list(ObjectWorkbenchViewState& state)
{
    if (state.object_variable_list_configured) {
        return;
    }
    state.object_variable_list.set_row_height(kObjectVariableRowHeightDp);
    state.object_variable_list.set_overscan(kObjectVariableOverscanRows);
    state.object_variable_list_configured = true;
}

void invalidate_object_variable_render(ObjectWorkbenchViewState& state)
{
    configure_object_variable_list(state);
    const size_t row_count = state.object_variables.status
            == nw::toolset::ObjectVariableSnapshotStatus::ready
        ? state.object_variables.rows.size()
        : 0;
    state.object_variable_list.set_total_rows(static_cast<int>(row_count));
    state.object_variables_rendered = false;
}

void configure_details_list(ObjectWorkbenchViewState& state)
{
    if (state.details_list_configured) {
        return;
    }
    state.details_list.set_row_height(kObjectDetailsRowHeightDp);
    state.details_list.set_overscan(kObjectDetailsOverscanRows);
    state.details_list_configured = true;
}

void invalidate_details_render(ObjectWorkbenchViewState& state)
{
    configure_details_list(state);
    const auto* snapshot = &state.object_details;
    const size_t row_count = snapshot->status == nw::toolset::ObjectDetailsStatus::ready
        ? snapshot->rows.size()
        : 0;
    state.details_list.set_total_rows(static_cast<int>(row_count));
    state.details_rendered = false;
    state.comments_panel_rendered = false;
}

void clear_object_details_combobox_state(ObjectWorkbenchViewState& state)
{
    state.object_details_combobox.close();
    state.object_details_choices.reset();
    state.object_details_choices_publication = 0;
    state.object_details_choices_diagnostic.clear();
    state.creature_class_choice.reset();
    state.object_details_combobox_row.reset();
    state.object_details_combobox_placement.reset();
}

void close_object_details_combobox(
    Rml::ElementDocument* doc, ObjectWorkbenchViewState& state)
{
    if (state.object_details_combobox_row) {
        const auto row_index = *state.object_details_combobox_row;
        const bool locstring = row_index < state.object_details.rows.size()
            && state.object_details.rows[row_index].editor == ObjectDetailsEditorKind::locstring;
        const auto field_id = state.creature_class_choice ? "creature_class_field_" + std::to_string(row_index)
            : locstring                                   ? std::string{"object_locstring_language"}
                                                          : "object_details_sound_position_field_" + std::to_string(row_index);
        if (auto* field = find_el(doc, field_id.c_str())) {
            field->SetClass("open", false);
        }
    }
    const auto* popup_id = state.creature_class_choice ? "creature_class_options" : "object_details_combobox_popup";
    clear_object_details_combobox_state(state);
    if (auto* popup = find_el(doc, popup_id)) {
        popup->SetClass("active", false);
        popup->SetInnerRML("");
    }
}

bool current_creature_class_choice(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    if (!state.creature_class_choice) { return false; }
    const auto& choice = *state.creature_class_choice;
    if (state.object_workbench_surface != ObjectWorkbenchSurface::classes || !active_object_matches_tab(state, workspace)
        || state.object_details.object != choice.object || workspace.active_tab_id() != choice.tab_id) { return false; }
    if (state.creature_view.creature_class_presentation.read_only) {
        const auto* row = find_creature_class_row(state.creature_view.creature_class_presentation, choice.slot);
        return state.object_details.external && row && row->choice_source && row->choice_property > 0
            && choice.publication == state.creature_view.creature_class_publication
            && row->class_id == choice.class_id && row->level == choice.level;
    }
    return choice.slot >= 0 && choice.slot < 8 && object_mutation_state().epoch == choice.mutation_epoch;
}

bool open_creature_class_combobox(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, const CreatureClassChoice& choice, ShellController& shell)
{
    if (state.creature_view.creature_class_presentation.read_only) {
        const auto* row = find_creature_class_row(state.creature_view.creature_class_presentation, choice.slot);
        if (!state.object_details.external || !active_object_matches_tab(state, workspace)
            || state.object_workbench_surface != ObjectWorkbenchSurface::classes || state.object_details.object != choice.object
            || workspace.active_tab_id() != choice.tab_id || choice.publication != state.creature_view.creature_class_publication
            || !row || !row->choice_source || row->choice_property <= 0 || row->class_id != choice.class_id || row->level != choice.level) { return false; }
        if (state.creature_class_choice == choice && state.object_details_combobox.is_active()) {
            if (state.object_details_combobox.popup_visible()) {
                state.object_details_combobox.hide_popup();
            } else {
                (void)state.object_details_combobox.show_popup();
            }
            return true;
        }
        close_object_details_combobox(doc, state);
        state.object_details_combobox = VirtualComboBox{VirtualComboBoxConfig{.row_height = 30, .visible_rows = 8, .overscan = 0}};
        (void)state.object_details_combobox.open({{.key = -1, .label = "Loading choices..."}}, -1);
        state.object_details_choices_diagnostic = "Loading choices...";
        state.object_details_combobox_row = uint32_t(choice.slot);
        state.creature_class_choice = choice;
        return true;
    }
    if (state.creature_view.creature_class_presentation.read_only || state.object_workbench_surface != ObjectWorkbenchSurface::classes
        || !active_object_matches_tab(state, workspace)
        || state.object_details.object != choice.object || workspace.active_tab_id() != choice.tab_id
        || choice.slot < 0 || choice.slot >= 8
        || object_mutation_state().epoch != choice.mutation_epoch) { return false; }
    const auto current = editable_creature_class_slots(kernel::runtime(), choice.object);
    if (current.size() != 16 || choice.class_id < 0 || choice.level <= 0
        || current[2 * choice.slot] != choice.class_id
        || current[2 * choice.slot + 1] != choice.level) { return false; }
    if (state.creature_class_choice == choice && state.object_details_combobox.is_active()) {
        if (state.object_details_combobox.popup_visible()) {
            state.object_details_combobox.hide_popup();
        } else {
            (void)state.object_details_combobox.show_popup();
        }
        return true;
    }
    close_object_details_combobox(doc, state);
    std::vector<CommandPromptChoice> choices;
    std::string error;
    if (!ToolsetBackend::load_creature_class_choices(choice.object, choices, error)) {
        shell.append_output("warn", error);
        return false;
    }
    std::vector<VirtualComboBoxItem> rows;
    rows.reserve(choices.size());
    for (auto& row : choices) {
        const auto id = parse_decimal_int32(row.value);
        if (!id) { return false; }
        rows.push_back({.key = *id, .label = std::move(row.label)});
    }
    state.object_details_combobox = VirtualComboBox{};
    if (!state.object_details_combobox.open(std::move(rows), -1)) { return false; }
    state.object_details_combobox_row = static_cast<uint32_t>(choice.slot);
    state.creature_class_choice = choice;
    return true;
}

bool commit_creature_class_combobox(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend, ShellController& shell,
    const CommandContext& context, int32_t value)
{
    if (state.creature_view.creature_class_presentation.read_only) {
        if (!current_creature_class_choice(state, workspace)
            || state.creature_class_choice->module_generation != backend.module_generation()
            || context.workspace != &workspace || context.active_tab_id != workspace.active_tab_id()
            || !state.object_details_choices || state.object_details_choices_publication != state.creature_view.creature_class_publication) { return false; }
        const auto* row = find_creature_class_row(state.creature_view.creature_class_presentation, state.creature_class_choice->slot);
        const auto& received = *state.object_details_choices;
        if (!row || received.selection != WorkbenchChoiceSelection{state.object_details.object, row->choice_source, row->choice_property}
            || received.current != row->choice_current) { return false; }
        const auto option = std::ranges::find(received.options, value, &WorkbenchIntegerOption::key);
        if (option == received.options.end() || !option->count || option->first > received.rows.size()
            || option->count > received.rows.size() - option->first) { return false; }
        if (value == received.current) {
            close_object_details_combobox(doc, state);
            return true;
        }
        auto* authoring = backend.server_authoring();
        if (!authoring || authoring->phase != BrowserAuthoringPhase::ready || authoring->pending || !authoring->outgoing.empty()
            || authoring->integer_edit || authoring->record_edit || authoring->array_edit || authoring->string_edit || authoring->spatial_edit
            || authoring->variable_edit || authoring->tile_edit || authoring->placement_edit || authoring->member_edit) { return false; }
        BrowserIntegerEdit edit;
        const auto rows = std::span{received.rows}.subspan(option->first, option->count);
        edit.rows.assign(rows.begin(), rows.end());
        edit.publication = state.creature_view.creature_class_publication;
        edit.choice = BrowserIntegerChoiceLease{received.selection.source, received.selection.property, received.current};
        if (!current_creature_class_edits(edit, state.creature_view, object_workbench_target(state, workspace))) { return false; }
        authoring->integer_edit = std::move(edit);
        close_object_details_combobox(doc, state);
        return true;
    }
    if (!current_creature_class_choice(state, workspace)
        || state.creature_class_choice->module_generation != backend.module_generation()
        || context.workspace != &workspace || context.active_tab_id != workspace.active_tab_id()
        || smalls_rmlui_host().active_object() != state.creature_class_choice->object) {
        close_object_details_combobox(doc, state);
        return false;
    }
    const auto choice = *state.creature_class_choice;
    const auto current = editable_creature_class_slots(kernel::runtime(), choice.object);
    if (current.size() != 16 || current[2 * choice.slot] != choice.class_id
        || current[2 * choice.slot + 1] != choice.level
        || !state.object_details_combobox.select_key(value)) { return false; }
    close_object_details_combobox(doc, state);
    const auto result = backend.execute_command("object.creature.set_class",
        {std::to_string(choice.slot), std::to_string(value)}, context);
    append_command_results(shell, {&result, 1});
    return result.ok();
}

bool open_object_details_sound_position_combobox(
    Rml::ElementDocument* doc, ObjectWorkbenchViewState& state, const WorkspaceState& workspace, uint32_t row_index)
{
    if (!active_object_details_matches_tab(state, workspace)
        || row_index >= state.object_details.rows.size()) {
        return false;
    }
    const auto& row = state.object_details.rows[row_index];
    if (row.kind != nw::toolset::ObjectDetailsRowKind::value
        || (row.editor != ObjectDetailsEditorKind::sound_position && row.editor != ObjectDetailsEditorKind::integer_choice)
        || (row.editor == ObjectDetailsEditorKind::sound_position && (row.edit_value < 0 || row.edit_value > 2))
        || (row.editor == ObjectDetailsEditorKind::integer_choice && (!state.object_details.external || !row.authored_choice_source || row.authored_choice_property <= 0))) {
        return false;
    }
    if (state.object_details_combobox_row == row_index
        && state.object_details_combobox.is_active()) {
        if (state.object_details_combobox.popup_visible()) {
            state.object_details_combobox.hide_popup();
        } else {
            (void)state.object_details_combobox.show_popup();
        }
        state.object_details_combobox_placement.reset();
        return true;
    }

    if (row.editor == ObjectDetailsEditorKind::integer_choice) {
        close_object_details_combobox(doc, state);
        state.object_details_combobox = VirtualComboBox{VirtualComboBoxConfig{.row_height = 30, .visible_rows = 8, .overscan = 0}};
        (void)state.object_details_combobox.open({{.key = -1, .label = "Loading choices..."}}, -1);
        state.object_details_choices_diagnostic = "Loading choices...";
        state.object_details_combobox_row = row_index;
        return true;
    }

    std::vector<nw::toolset::VirtualComboBoxItem> options{
        {.key = 0, .label = "Everywhere"},
        {.key = 1, .label = "Positional"},
        {.key = 2, .label = "Random Position"},
    };
    close_object_details_combobox(doc, state);
    state.object_details_combobox = VirtualComboBox{VirtualComboBoxConfig{.row_height = 30, .visible_rows = 3, .overscan = 0}};
    if (!state.object_details_combobox.open(
            std::move(options), row.edit_value)) {
        return false;
    }
    state.object_details_combobox_row = row_index;
    return true;
}

bool open_object_details_locstring_source_combobox(
    Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, uint32_t row_index)
{
    if (state.object_workbench_surface != ObjectWorkbenchSurface::locstring
        || !active_object_details_matches_tab(state, workspace)
        || !state.locstring_row || *state.locstring_row != row_index
        || row_index >= state.object_details.rows.size()
        || state.object_details.rows[row_index].editor != ObjectDetailsEditorKind::locstring) {
        return false;
    }
    if (state.object_details_combobox_row == row_index
        && state.object_details_combobox.is_active()) {
        if (state.object_details_combobox.popup_visible()) {
            state.object_details_combobox.hide_popup();
        } else {
            (void)state.object_details_combobox.show_popup();
        }
        state.object_details_combobox_placement.reset();
        return true;
    }

    close_object_details_combobox(doc, state);
    state.object_details_combobox = VirtualComboBox{VirtualComboBoxConfig{.row_height = 30, .visible_rows = 3, .overscan = 0}};
    if (!state.object_details_combobox.open(locstring_source_options(),
            locstring_source_key(state.locstring_language))) { return false; }
    state.object_details_combobox_row = row_index;
    return true;
}

bool sync_object_details_combobox(
    Rml::ElementDocument* doc, ObjectWorkbenchViewState& state, const WorkspaceState& workspace, bool force)
{
    if (!state.object_details_combobox.is_active()
        || !state.object_details_combobox_row) {
        // Publication can clear owned state without a document. Retire any
        // previously visible popup when this document next synchronizes.
        bool changed = false;
        for (const auto* id : {"object_details_combobox_popup", "creature_class_options"}) {
            if (auto* popup = find_el(doc, id); popup && popup->IsClassSet("active")) {
                popup->SetClass("active", false);
                popup->SetInnerRML("");
                changed = true;
            }
        }
        return changed;
    }
    const auto row_index = *state.object_details_combobox_row;
    std::string field_id;
    const char* popup_id = "object_details_combobox_popup";
    if (state.creature_class_choice) {
        if (!current_creature_class_choice(state, workspace)) {
            close_object_details_combobox(doc, state);
            return true;
        }
        if (state.creature_view.creature_class_presentation.read_only && state.object_details_choices) {
            const auto* row = find_creature_class_row(state.creature_view.creature_class_presentation, state.creature_class_choice->slot);
            const auto& received = *state.object_details_choices;
            if (!row || state.object_details_choices_publication != state.creature_view.creature_class_publication
                || received.selection != WorkbenchChoiceSelection{state.object_details.object, row->choice_source, row->choice_property}
                || received.current != row->choice_current) {
                close_object_details_combobox(doc, state);
                return true;
            }
            if (state.object_details_combobox.selected_key() == -1) {
                std::vector<VirtualComboBoxItem> options;
                options.reserve(received.options.size());
                for (const auto& option : received.options) {
                    options.push_back({.key = option.key, .label = option.label});
                }
                const bool visible = state.object_details_combobox.popup_visible();
                if (!state.object_details_combobox.open(std::move(options), received.current)) {
                    close_object_details_combobox(doc, state);
                    return true;
                }
                if (!visible) { state.object_details_combobox.hide_popup(); }
                state.object_details_combobox_placement.reset();
                force = true;
            }
        }
        field_id = "creature_class_field_" + std::to_string(row_index);
        popup_id = "creature_class_options";
    } else {
        if (!active_object_details_matches_tab(state, workspace)
            || row_index >= state.object_details.rows.size()) {
            close_object_details_combobox(doc, state);
            return true;
        }
        const auto& row = state.object_details.rows[row_index];
        const bool choice = row.editor == ObjectDetailsEditorKind::integer_choice
            && state.object_details.external && state.object_workbench_surface == ObjectWorkbenchSurface::details;
        if (choice && state.object_details_choices) {
            const auto& received = *state.object_details_choices;
            if (state.object_details_choices_publication != state.object_details_publication
                || received.selection != WorkbenchChoiceSelection{state.object_details.object, row.authored_choice_source, row.authored_choice_property}
                || received.current != row.edit_value) {
                close_object_details_combobox(doc, state);
                return true;
            }
            if (state.object_details_combobox.selected_key() == -1) {
                std::vector<VirtualComboBoxItem> options;
                options.reserve(received.options.size());
                for (const auto& option : received.options) {
                    options.push_back({.key = option.key, .label = option.label});
                }
                const bool visible = state.object_details_combobox.popup_visible();
                if (!state.object_details_combobox.open(std::move(options), received.current)) {
                    close_object_details_combobox(doc, state);
                    return true;
                }
                if (!visible) { state.object_details_combobox.hide_popup(); }
                state.object_details_combobox_placement.reset();
                force = true;
            }
        }
        const auto selected = state.object_details_combobox.selected_key();
        std::optional<LanguageID> source_language;
        const bool sound = row.editor == ObjectDetailsEditorKind::sound_position
            && state.object_workbench_surface == ObjectWorkbenchSurface::details
            && selected && *selected >= 0 && *selected <= 2;
        const bool locstring = row.editor == ObjectDetailsEditorKind::locstring
            && state.object_workbench_surface == ObjectWorkbenchSurface::locstring
            && state.locstring_row && *state.locstring_row == row_index
            && selected && locstring_source_language(*selected, source_language);
        if (!sound && !locstring && !choice) {
            close_object_details_combobox(doc, state);
            return true;
        }
        field_id = locstring ? std::string{"object_locstring_language"}
                             : "object_details_sound_position_field_" + std::to_string(row_index);
    }
    auto* field = find_el(doc, field_id.c_str());
    auto* popup = find_el(doc, popup_id);
    auto* workbench = find_el(doc, "object_workbench");
    if (!field || !popup || !workbench) {
        close_object_details_combobox(doc, state);
        return true;
    }

    const bool received_class = state.creature_class_choice && state.creature_view.creature_class_presentation.read_only;
    const bool received_choice = received_class || (!state.creature_class_choice && row_index < state.object_details.rows.size() && state.object_details.rows[row_index].editor == ObjectDetailsEditorKind::integer_choice);
    if (received_choice) { popup->SetAttribute("data-publication", std::to_string(received_class ? state.creature_view.creature_class_publication : state.object_details_publication)); }
    const bool visible = state.object_details_combobox.popup_visible();
    field->SetClass("open", visible);
    popup->SetClass("active", visible);
    if (!visible) {
        return false;
    }

    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(field);
    const nw::toolset::VirtualComboBoxRect anchor{
        .x = static_cast<int>(std::lround(
            (field->GetAbsoluteLeft() - workbench->GetAbsoluteLeft()) / scale)),
        .y = static_cast<int>(std::lround(
            (field->GetAbsoluteTop() - workbench->GetAbsoluteTop()) / scale)),
        .width = static_cast<int>(std::lround(field->GetOffsetWidth() / scale)),
        .height = static_cast<int>(std::lround(field->GetOffsetHeight() / scale)),
    };
    const nw::toolset::VirtualComboBoxRect bounds{
        .width = static_cast<int>(std::lround(workbench->GetClientWidth() / scale)),
        .height = static_cast<int>(std::lround(workbench->GetClientHeight() / scale)),
    };
    const auto placement = state.object_details_combobox.place_popup(
        anchor, bounds);
    if (placement.width <= 0 || placement.height <= 0) {
        return false;
    }

    bool changed = false;
    if (force || !state.object_details_combobox_placement
        || *state.object_details_combobox_placement != placement) {
        popup->SetProperty("left", std::to_string(placement.left) + "dp");
        popup->SetProperty("top", std::to_string(placement.top) + "dp");
        popup->SetProperty("width", std::to_string(placement.width) + "dp");
        popup->SetProperty("height", std::to_string(placement.height) + "dp");
        state.object_details_combobox_placement = placement;
        changed = true;
    }

    const int observed_scroll_top = std::max(0,
        static_cast<int>(std::lround(popup->GetScrollTop() / scale)));
    auto update = state.object_details_combobox.update(
        placement.height, observed_scroll_top, force);
    if (received_choice && !state.object_details_choices) {
        // A status row is not an option and cannot queue an edit.
        const auto markup = "<div class=\"property_tree_empty\">" + escape_html(state.object_details_choices_diagnostic) + "</div>";
        if (popup->GetInnerRML() != markup) {
            popup->SetInnerRML(markup);
            changed = true;
        }
    } else if (update.replace_markup) {
        popup->SetInnerRML(update.markup);
    }
    if (update.set_scroll) {
        popup->SetScrollTop(static_cast<float>(update.scroll_top) * scale);
    }
    return changed || update.replace_markup || update.set_scroll;
}

bool sync_object_variable_window(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state, const WorkspaceState& workspace, bool force)
{
    if (state.object_workbench_surface != ObjectWorkbenchSurface::variables) {
        return false;
    }
    auto* list = find_el(doc, "object_variable_rows");
    if (!list) {
        return false;
    }

    configure_object_variable_list(state);
    const int viewport_height = std::max(1,
        static_cast<int>(std::lround(
            std::max(list->GetClientHeight(), list->GetOffsetHeight()))));
    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(list);
    const int scroll_top = std::max(
        0, static_cast<int>(std::lround(list->GetScrollTop() / scale)));
    state.object_variable_list.set_viewport_height(viewport_height);
    state.object_variable_list.set_scroll_top(scroll_top);
    const auto range = state.object_variable_list.compute_range();
    const int row_count = active_object_variables_match_tab(state, workspace)
        ? static_cast<int>(state.object_variables.rows.size())
        : 0;
    const bool read_only = workspace.read_only || state.object_variables.read_only;
    if (!force && state.object_variables_rendered
        && read_only == state.rendered_object_variables_read_only
        && row_count == state.rendered_object_variable_row_count
        && range.start == state.rendered_object_variable_range.start
        && range.end == state.rendered_object_variable_range.end) {
        return false;
    }

    std::string markup;
    if (active_object_matches_tab(state, workspace)
        && state.object_variables.status
            != nw::toolset::ObjectVariableSnapshotStatus::ready) {
        markup = "<div class=\"property_tree_empty error\">";
        markup += escape_html(state.object_variables.diagnostic.empty()
                ? std::string_view{"Object variable data is unavailable."}
                : std::string_view{state.object_variables.diagnostic});
        markup += "</div>";
    } else if (!active_object_variables_match_tab(state, workspace)) {
        markup.clear();
    } else if (state.object_variables.rows.empty()) {
        markup = "<div class=\"property_tree_empty\">No variables.</div>";
    } else {
        markup = nw::toolset::render_virtual_list(
            state.object_variable_list,
            ObjectVariableListAdapter{state.object_variables, workspace.read_only, workspace.read_only ? state.object_variables_publication : 0});
    }

    list->SetInnerRML(markup);
    if (auto* add = find_el(doc, "object_variable_add")) {
        const bool server_add = workspace.read_only && state.object_details.external
            && active_object_variables_match_tab(state, workspace) && state.object_variables_publication;
        add->SetAttribute("data-publication", std::to_string(server_add ? state.object_variables_publication : 0));
        if (read_only && !server_add) {
            add->SetAttribute("disabled", true);
        } else {
            add->RemoveAttribute("disabled");
        }
        add->SetAttribute("title", read_only && !server_add ? "Read-only inspection" : "Add integer variable");
    }
    list->SetScrollTop(static_cast<float>(scroll_top) * scale);
    if (auto* count = find_el(doc, "object_variable_count")) {
        count->SetInnerRML(active_object_variables_match_tab(state, workspace) ? std::to_string(row_count) : "");
    }
    state.rendered_object_variable_range = range;
    state.rendered_object_variable_row_count = row_count;
    state.rendered_object_variables_read_only = read_only;
    state.object_variables_rendered = true;
    return true;
}

bool sync_object_locstring_panel(Rml::ElementDocument* doc,
    ObjectWorkbenchViewState& state, const WorkspaceState& workspace, bool force)
{
    auto* rows = find_el(doc, "object_locstring_rows");
    if (!rows || state.object_workbench_surface != ObjectWorkbenchSurface::locstring) { return false; }
    if (!force && state.locstring_panel_rendered) { return false; }
    const auto row_index = state.locstring_row;
    const bool external = state.object_details.external;
    const auto selected = selected_object_workbench_text(state);
    const auto* received = external && selected && state.locstring_publication == state.object_details_publication
            && state.locstring_received && state.locstring_received->selection == selected
        ? &*state.locstring_received
        : nullptr;
    std::optional<LocString> current;
    bool valid = false;
    if (active_object_details_matches_tab(state, workspace) && row_index && *row_index < state.object_details.rows.size()) {
        const auto& row = state.object_details.rows[*row_index];
        if (row.editor == ObjectDetailsEditorKind::locstring) {
            if (!external) {
                current = read_object_locstring(kernel::runtime(),
                    {state.object_details.object, row.locstring_storage, row.propset_type, row.field_index});
            }
            valid = external ? selected.has_value() : current.has_value();
            if (auto* title = find_el(doc, "object_locstring_title")) {
                title->SetInnerRML(escape_html(state.object_details.text_view(row.label)));
            }
        }
    }
    const bool ready = valid && (external ? received != nullptr : current.has_value());
    if (auto* unavailable = find_el(doc, "object_locstring_unavailable")) {
        unavailable->SetClass("active", !ready || (external && !state.locstring_diagnostic.empty()));
        unavailable->SetInnerRML(escape_html(!valid  ? "Localized string is unavailable."
                : state.locstring_diagnostic.empty() ? "Loading text..."
                                                     : state.locstring_diagnostic));
    }
    if (auto* editor = find_el(doc, "object_locstring_editor")) { editor->SetClass("active", valid); }
    if (!valid) {
        state.locstring_text_before.clear();
        state.locstring_panel_rendered = true;
        return true;
    }
    const auto row_value = std::to_string(*row_index);
    for (const auto id : {"object_locstring_language", "object_locstring_gender_toggle", "object_details_combobox_popup"}) {
        if (auto* control = find_el(doc, id)) {
            control->SetAttribute("data-publication", std::to_string(state.object_details_publication));
            control->SetAttribute("data-field", std::to_string(selected ? selected->field : 0));
        }
    }
    if (auto* source = find_el(doc, "object_locstring_language")) { source->SetAttribute("data-row", row_value); }
    if (auto* value = find_el(doc, "object_locstring_language_value")) {
        value->SetInnerRML(state.locstring_language ? escape_html(Language::to_string(*state.locstring_language, true)) : "String Reference");
    }
    const bool editing_strref = !state.locstring_language;
    if (auto* editor = find_el(doc, "object_locstring_strref_editor")) { editor->SetClass("active", editing_strref); }
    if (auto* editor = find_el(doc, "object_locstring_text_editor")) { editor->SetClass("active", !editing_strref); }
    for (const auto id : {"object_locstring_strref", "object_locstring_text"}) {
        if (auto* control = find_el(doc, id)) {
            const bool remote_edit = external && ready && state.locstring_authoring.editable
                && state.locstring_authoring.selection == selected_object_workbench_assignment(state)
                && state.locstring_authoring_installed == state.locstring_authoring.request;
            if (external ? !remote_edit : workspace.read_only) {
                control->SetAttribute("disabled", true);
                control->SetAttribute("title", state.locstring_diagnostic.empty() ? "Read-only inspection" : state.locstring_diagnostic);
            } else {
                control->RemoveAttribute("disabled");
                if (std::string_view{id} == "object_locstring_strref") {
                    control->SetAttribute("title", "Decimal strref (0 to 4294967294); clear to unset");
                } else {
                    control->RemoveAttribute("title");
                }
            }
        }
    }
    if (editing_strref) {
        const auto strref = !ready ? UINT32_MAX : external ? received->reference.value_or(UINT32_MAX)
                                                           : current->strref();
        if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(find_el(doc, "object_locstring_strref"))) {
            const auto displayed = strref == UINT32_MAX ? std::string{} : std::to_string(strref);
            input->SetAttribute("data-row", row_value);
            input->SetAttribute("data-current", std::to_string(strref));
            input->SetAttribute("data-publication", std::to_string(state.object_details_publication));
            input->SetAttribute("data-field", std::to_string(selected ? selected->field : 0));
            input->SetAttribute("data-last-valid", displayed);
            input->SetValue(displayed);
        }
        if (auto* preview = find_el(doc, "object_locstring_resolved")) {
            preview->SetInnerRML(!ready ? "" : external ? (received->resolved.empty() ? "No TLK text to preview." : escape_html(received->resolved))
                                                        : locstring_strref_preview_markup(strref));
        }
    } else {
        const auto language = *state.locstring_language;
        if (auto* gender = find_el(doc, "object_locstring_gender")) { gender->SetClass("hidden", !Language::has_feminine(language)); }
        if (auto* toggle = find_el(doc, "object_locstring_gender_toggle")) {
            toggle->SetClass("active", state.locstring_feminine);
            toggle->SetInnerRML(state.locstring_feminine ? "Feminine" : "Masculine");
        }
        state.locstring_text_before = !ready ? "" : external ? received->text
                                                             : current->get(language, state.locstring_feminine);
        if (auto* text = rmlui_dynamic_cast<Rml::ElementFormControl*>(find_el(doc, "object_locstring_text"))) {
            text->SetAttribute("data-row", row_value);
            text->SetAttribute("data-publication", std::to_string(state.object_details_publication));
            text->SetAttribute("data-field", std::to_string(selected ? selected->field : 0));
            text->SetAttribute("data-runtime", std::to_string(Language::to_runtime_id(language, state.locstring_feminine)));
            text->SetAttribute("placeholder", external && ready && received->present ? "Empty authored text" : "No authored text for this language");
            text->SetValue(state.locstring_text_before);
        }
    }
    state.locstring_panel_rendered = true;
    return true;
}

bool sync_object_comments_panel(Rml::ElementDocument* doc,
    ObjectWorkbenchViewState& state, const WorkspaceState& workspace, bool force)
{
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(find_el(doc, "object_comments_input"));
    if (!input || state.object_workbench_surface != ObjectWorkbenchSurface::comments) { return false; }
    if (!force && state.comments_panel_rendered) { return false; }
    const bool ready = active_object_details_matches_tab(state, workspace)
        && state.object_details.comment.present;
    const bool editable = ready && state.object_details.external && state.object_details.comment.editable
        && !state.object_details.text_view(state.object_details.comment.authored_assignment).empty();
    if (ready) {
        input->SetAttribute("data-publication", std::to_string(state.object_details_publication));
        input->SetValue(std::string{state.object_details.text_view(state.object_details.comment.value)});
    } else {
        input->RemoveAttribute("data-publication");
        input->SetValue("");
    }
    if (editable) {
        input->RemoveAttribute("disabled");
        input->SetAttribute("title", "Autosaves on leaving the field or Ctrl+Enter. Escape cancels.");
    } else {
        input->SetAttribute("disabled", true);
        input->SetAttribute("title", "Read-only inspection");
    }
    state.comments_panel_rendered = true;
    return true;
}

bool sync_object_details_window(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state, const WorkspaceState& workspace, bool force)
{
    const bool variable_changed = sync_object_variable_window(doc, state, workspace, force);
    if (state.object_workbench_surface == ObjectWorkbenchSurface::classes) {
        return sync_object_details_combobox(doc, state, workspace, force);
    }
    if (state.object_workbench_surface == ObjectWorkbenchSurface::locstring) {
        const bool panel_changed = sync_object_locstring_panel(doc, state, workspace, force);
        const bool combobox_changed = sync_object_details_combobox(doc, state, workspace, force);
        return variable_changed || panel_changed || combobox_changed;
    }
    if (state.object_workbench_surface == ObjectWorkbenchSurface::comments) {
        const bool panel_changed = sync_object_comments_panel(doc, state, workspace, force);
        const bool combobox_changed = state.object_details_combobox.is_active();
        if (combobox_changed) {
            close_object_details_combobox(doc, state);
        }
        return variable_changed || panel_changed || combobox_changed;
    }
    if (state.object_workbench_surface != ObjectWorkbenchSurface::details) {
        const bool combobox_changed = state.object_details_combobox.is_active();
        if (combobox_changed) {
            close_object_details_combobox(doc, state);
        }
        return variable_changed || combobox_changed;
    }
    auto* list = find_el(doc, "property_tree_rows");
    if (!list) {
        return false;
    }

    configure_details_list(state);
    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(list);
    const int viewport_height = std::max(1,
        static_cast<int>(std::lround(std::max(list->GetClientHeight(), list->GetOffsetHeight()) / scale)));
    const int scroll_top = std::max(0, static_cast<int>(std::lround(list->GetScrollTop() / scale)));
    state.details_list.set_viewport_height(viewport_height);
    state.details_list.set_scroll_top(scroll_top);
    const auto range = state.details_list.compute_range();
    const int row_count = static_cast<int>(active_details_row_count(state, workspace));

    if (!force && state.details_rendered
        && row_count == state.rendered_details_row_count
        && range.start == state.rendered_details_range.start
        && range.end == state.rendered_details_range.end) {
        return variable_changed
            || sync_object_details_combobox(doc, state, workspace, false);
    }

    const auto& snapshot = state.object_details;
    std::string markup;
    if (active_object_matches_tab(state, workspace)
        && snapshot.status != nw::toolset::ObjectDetailsStatus::ready) {
        markup = "<div class=\"property_tree_empty error\">";
        markup += escape_html(snapshot.diagnostic.empty()
                ? std::string_view{"Live object Details are unavailable."}
                : std::string_view{snapshot.diagnostic});
        markup += "</div>";
    } else if (!active_object_details_matches_tab(state, workspace)) {
        markup.clear();
    } else if (snapshot.rows.empty()) {
        markup = "<div class=\"property_tree_empty\">No Details available.</div>";
    } else {
        markup = nw::toolset::render_virtual_list(
            state.details_list,
            ObjectDetailsListAdapter{snapshot, workspace.read_only, state.object_details_publication});
    }

    list->SetInnerRML(markup);
    list->SetScrollTop(static_cast<float>(scroll_top) * scale);
    if (auto* count = find_el(doc, "property_tree_count")) {
        count->SetInnerRML(active_object_details_matches_tab(state, workspace)
                ? std::to_string(active_details_row_count(state, workspace))
                : "");
    }
    state.rendered_details_range = range;
    state.rendered_details_row_count = row_count;
    state.details_rendered = true;
    (void)sync_object_details_combobox(doc, state, workspace, true);
    return true;
}

namespace {
// One displayed section is a singleton. Hidden snapshots may retain their owned
// rows, but entry always rebuilds them before display; no validity cache is needed.
void rebuild_workbench_surface(ObjectWorkbenchViewState& state, ObjectHandle object)
{
    if (state.object_details.external) { return; }
    switch (state.object_workbench_surface) {
    case ObjectWorkbenchSurface::variables: {
        if (state.object_variables.read_only) { break; }
        const ScopedClientEditPhase trace{ClientEditPhase::variables};
        snapshot_object_variables(object, state.object_variables);
        if (state.object_variables.status == ObjectVariableSnapshotStatus::invalid_data) {
            LOG_F(WARNING, "rollnw-client: %s", state.object_variables.diagnostic.c_str());
        }
        invalidate_object_variable_render(state);
        break;
    }
    case ObjectWorkbenchSurface::classes:
        if (!state.creature_view.creature_class_presentation.read_only) {
            rebuild_creature_class_presentation(state.creature_view, object);
        }
        break;
    case ObjectWorkbenchSurface::feats:
        rebuild_active_creature_feats(state.creature_view, object);
        break;
    case ObjectWorkbenchSurface::spells:
        rebuild_active_creature_spells(state.creature_view, object,
            state.creature_view.creature_spells.selected_class,
            state.creature_view.creature_spells.selected_metamagic);
        break;
    case ObjectWorkbenchSurface::inventory:
        rebuild_active_creature_inventory(state.inventory_view, object);
        break;
    default:
        break;
    }
}
} // namespace

void rebuild_object_workbench_snapshots(ObjectWorkbenchViewState& state, nw::ObjectHandle object)
{
    if (state.object_details.external) { return; }
    const ScopedClientEditPhase snapshot_trace{ClientEditPhase::snapshots};
    if (state.pending_sound_volume
        && (state.pending_sound_volume->object != object
            || state.pending_sound_volume->tab_id != state.active_object_tab_id)) {
        state.pending_sound_volume.reset();
    }
    auto& runtime = nw::kernel::runtime();
    {
        const ScopedClientEditPhase trace{ClientEditPhase::details};
        nw::toolset::build_object_details(runtime, object, state.object_details,
            state.toolset_language);
    }
    if (state.object_details.status == nw::toolset::ObjectDetailsStatus::invalid_data) {
        LOG_F(WARNING, "rollnw-client: %s", state.object_details.diagnostic.c_str());
    }
    invalidate_details_render(state);
    state.locstring_panel_rendered = false;
    rebuild_workbench_surface(state, object);
}

void clear_object_workbench_snapshots(ObjectWorkbenchViewState& state)
{
    if (state.item_preview.external) { state.item_preview = {}; }
    state.inventory_navigation.reset();
    state.inventory_item_parents.clear();
    state.inventory_item_area = ObjectHandle{};
    state.pending_sound_volume.reset();
    clear_object_details_combobox_state(state);
    state.object_details = {};
    state.object_title.clear();
    state.object_resource.clear();
    state.object_variables = {};
    configure_details_list(state);
    state.details_list.set_total_rows(0);
    state.details_list.set_scroll_top(0);
    state.details_rendered = false;
    state.locstring_panel_rendered = false;
    state.comments_panel_rendered = false;
    state.locstring_row.reset();
    state.locstring_received.reset();
    state.locstring_publication = 0;
    state.locstring_diagnostic.clear();
    state.locstring_choose_source = false;
    configure_object_variable_list(state);
    state.object_variable_list.set_total_rows(0);
    state.object_variable_list.set_scroll_top(0);
    state.object_variables_rendered = false;
    state.object_workbench_surface = ObjectWorkbenchSurface::details;
}

bool commit_object_details_sound_position(
    Rml::ElementDocument* doc, ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, ShellController& shell, const CommandContext& context, int32_t desired)
{
    if (!state.object_details_combobox_row
        || !state.object_details_combobox.select_key(desired)) {
        return false;
    }
    const auto row_index = *state.object_details_combobox_row;
    if (!active_object_details_matches_tab(state, workspace)
        || row_index >= state.object_details.rows.size()) {
        close_object_details_combobox(doc, state);
        return false;
    }
    const auto& row = state.object_details.rows[row_index];
    if (row.editor == ObjectDetailsEditorKind::integer_choice) {
        if (!state.object_details.external || !state.object_details_choices
            || state.object_details_choices_publication != state.object_details_publication) { return false; }
        const auto& received = *state.object_details_choices;
        if (received.selection != WorkbenchChoiceSelection{state.object_details.object, row.authored_choice_source, row.authored_choice_property}
            || received.current != row.edit_value) { return false; }
        const auto option = std::ranges::find(received.options, desired, &WorkbenchIntegerOption::key);
        if (option == received.options.end() || !option->count
            || option->first > received.rows.size() || option->count > received.rows.size() - option->first) { return false; }
        if (desired == received.current) {
            close_object_details_combobox(doc, state);
            return true;
        }
        auto* authoring = backend.server_authoring();
        if (!authoring || authoring->integer_edit || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit || authoring->spatial_edit || authoring->pending || !authoring->outgoing.empty()
            || (authoring->phase != BrowserAuthoringPhase::ready && authoring->phase != BrowserAuthoringPhase::disabled
                && authoring->phase != BrowserAuthoringPhase::disconnected)) { return false; }
        BrowserIntegerEdit edit;
        const auto rows = std::span{received.rows}.subspan(option->first, option->count);
        edit.rows.assign(rows.begin(), rows.end());
        edit.publication = state.object_details_publication;
        edit.choice = BrowserIntegerChoiceLease{received.selection.source, received.selection.property, received.current};
        if (!current_workbench_integer_edits(edit, state.object_details, state.object_details_publication)) { return false; }
        authoring->integer_edit = std::move(edit);
        close_object_details_combobox(doc, state);
        return true;
    }
    if (row.editor != nw::toolset::ObjectDetailsEditorKind::sound_position
        || row.edit_value < 0 || row.edit_value > 2
        || desired < 0 || desired > 2) {
        close_object_details_combobox(doc, state);
        return false;
    }
    if (desired == row.edit_value) {
        close_object_details_combobox(doc, state);
        return true;
    }

    const auto result = backend.execute_command(
        "object.details.set_sound_position",
        {std::to_string(row_index), std::to_string(row.edit_value),
            std::to_string(desired)},
        context);
    append_command_results(shell, {&result, 1});
    close_object_details_combobox(doc, state);
    return result.ok();
}

bool commit_object_details_locstring_source(Rml::ElementDocument* doc,
    ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, ShellController& shell, const CommandContext& context,
    int32_t desired)
{
    if (!state.object_details_combobox_row
        || !state.object_details_combobox.is_active()
        || !active_object_details_matches_tab(state, workspace)
        || *state.object_details_combobox_row >= state.object_details.rows.size()
        || state.object_details.rows[*state.object_details_combobox_row].editor
            != ObjectDetailsEditorKind::locstring) { return false; }
    auto* field = find_el(doc, "object_locstring_language");
    if (!field || !ObjectWorkbenchChangeHandler{state, workspace, backend, shell, context}.select_locstring_source(field, desired)) { return false; }
    close_object_details_combobox(doc, state);
    return true;
}

void process_object_workbench_change(Rml::Event& event, ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, ShellController& shell, const CommandContext& context)
{
    ObjectWorkbenchChangeHandler{state, workspace, backend, shell, context}.process_event(event);
}
bool commit_object_workbench_sound_volume(ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, ShellController& shell, const CommandContext& context)
{
    return ObjectWorkbenchChangeHandler{state, workspace, backend, shell, context}.commit_sound_volume();
}

void hydrate_object_workbench(Rml::ElementDocument* doc, const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    switch (state.object_details.object.type) {
    case ObjectType::creature:
        hydrate_creature_workbench(doc, state, workspace);
        break;
    case ObjectType::item:
        hydrate_item_workbench(doc, state, workspace);
        break;
    case ObjectType::door:
        hydrate_door_workbench(doc, state, workspace);
        break;
    case ObjectType::placeable:
        hydrate_placeable_workbench(doc, state, workspace);
        break;
    default:
        break;
    }
    if (auto* surface = find_el(doc, "object_surface_locstring")) {
        surface->SetClass("active",
            state.object_workbench_surface == ObjectWorkbenchSurface::locstring);
    }
}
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
    if (object_type == nw::ObjectType::encounter) {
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
        content_markup += "<div class=\"property_tree_header\"><span class=\"property_tree_header_name\">Field</span>";
        content_markup += "<span class=\"property_tree_header_value\">Value</span>";
        content_markup += "<span id=\"property_tree_count\" class=\"property_tree_count\">";
        if (active_object_details_matches_tab(state, workspace)) {
            content_markup += std::to_string(active_details_row_count(state, workspace));
        }
        content_markup += "</span></div><div id=\"property_tree_rows\" class=\"property_tree_rows\"></div>";
    }
    if (object_type == nw::ObjectType::sound
        && state.object_workbench_surface != ObjectWorkbenchSurface::locstring) {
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
        || click.surface > ObjectWorkbenchSurface::comments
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
    const bool remote_integer = current_integer_control(focused, state);
    const bool remote_plain = current_plain_control(focused, state);
    const bool remote_comment = current_comment_control(focused, state);
    const bool remote_variable = focused && (focused->IsClassSet("object_variable_value") || focused->IsClassSet("object_variable_name"))
        && active_object_variables_match_tab(state, workspace)
        && focused->GetAttribute<Rml::String>("data-publication", "") == std::to_string(state.object_variables_publication);
    const bool remote_input = state.locstring_authoring.editable
        && (find_ancestor_with_class(focused, "object_locstring_text_input") || find_ancestor_with_class(focused, "object_locstring_strref_input"))
        && current_text_control(focused, state);
    const bool remote_choice = current_choice_control(find_ancestor_with_class(focused, "object_details_sound_position_field"), state);
    if (state.object_details.external
        && (!workspace.read_only || !active_object_details_matches_tab(state, workspace)
            || command.workspace != &workspace || command.active_tab_id != workspace.active_tab_id()
            || (!remote_input && !remote_integer && !remote_plain && !remote_comment && !remote_variable && !remote_choice && !current_text_control(find_ancestor_with_class(focused, "object_locstring_source_field"), state)))) {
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
        && (focused_panel_text || focused_panel_strref || remote_plain || remote_comment)) {
        blur_focus();
        return ObjectWorkbenchFieldKeyEffect::none;
    }
    if (!key.repeat && key.key == SDLK_ESCAPE
        && focused_details_integer) {
        blur_focus();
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
        const std::string row = focused_details_integer->GetAttribute<Rml::String>(
            "data-row", "");
        const std::string current = focused_details_integer->GetAttribute<Rml::String>(
            "data-current", "");
        auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(
            focused_details_integer);
        const std::string desired = input ? input->GetValue() : std::string{};
        if (state.object_details.external) {
            const auto index = parse_decimal_int32(row);
            const auto before = parse_decimal_int32(current);
            const auto after = parse_decimal_int32(desired);
            const bool queued = remote_integer && index && *index >= 0 && before && after
                && queue_received_integer_edit(state, workspace, backend, uint32_t(*index), *before, *after);
            if (!queued) {
                const CommandResult rejected{CommandStatus::rejected, "Integer edit was not queued; check its range and server status", CommandOutputChannel::warn};
                append_command_results(shell, {&rejected, 1});
            }
            return ObjectWorkbenchFieldKeyEffect::handled;
        }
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
