#include "object_workbench_view.hpp"
#include "client_edit_trace.hpp"
#include "command_view.hpp"
#include "object_document.hpp"
#include "object_workbench_view_internal.hpp"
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
#include <bit>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <nlohmann/json.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/log.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectAreaModuleEdits.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Store.hpp>
#include <nw/render/viewer/area_lighting.hpp>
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
} // namespace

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

namespace {
bool precipitation_chance(const ObjectDetailsSnapshot& details, const ObjectDetailsRow& row)
{
    return details.object.type == ObjectType::area && row.editor == ObjectDetailsEditorKind::integer
        && (row.field_index == uint32_t(ObjectAreaField::chance_rain) || row.field_index == uint32_t(ObjectAreaField::chance_snow));
}

class ObjectDetailsListAdapter final : public nw::toolset::VirtualListAdapter {
public:
    explicit ObjectDetailsListAdapter(
        const ObjectDetailsSnapshot& snapshot, std::span<const int> rows, bool read_only, uint64_t publication)
        : snapshot_{snapshot}
        , rows_{rows}
        , read_only_{read_only}
        , publication_{publication}
    {
    }

    [[nodiscard]] int size() const override
    {
        return static_cast<int>(rows_.empty() ? snapshot_.rows.size() : rows_.size());
    }

    [[nodiscard]] int row_key(int i) const override
    {
        return rows_.empty() ? i : rows_[i];
    }

    [[nodiscard]] std::string_view row_extra_classes() const override
    {
        return "object_details_row";
    }

    [[nodiscard]] std::string render_row_inner(int visible, bool /*selected*/) const override
    {
        if (visible < 0 || visible >= size()) { return {}; }
        const auto index = row_key(visible);
        const auto& row = snapshot_.rows[index];
        const bool section = row.kind
            == nw::toolset::ObjectDetailsRowKind::section;
        std::string markup;
        markup.reserve(256);
        markup += "<div class=\"property_tree_cells";
        if (section) {
            markup += " section";
        } else if ((visible & 1) != 0) {
            markup += " alternate";
        }
        markup += "\"><div class=\"property_tree_name\" style=\"padding-left:";
        markup += section ? "8dp;\">" : "22dp;\">";
        markup += "<span class=\"tree_twisty leaf\"></span><span class=\"property_tree_label\">";
        markup += escape_html(snapshot_.text_view(row.label));
        if (precipitation_chance(snapshot_, row)
            || (snapshot_.object.type == ObjectType::area && row.field_index == uint32_t(ObjectAreaField::chance_lightning))) {
            markup += " (%)";
        }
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
                && !(snapshot_.external && row.authored_schema && row.authored_member && (row.editor == ObjectDetailsEditorKind::boolean || row.editor == ObjectDetailsEditorKind::integer || row.editor == ObjectDetailsEditorKind::area_color || row.editor == ObjectDetailsEditorKind::sound_volume || row.editor == ObjectDetailsEditorKind::door_state || row.editor == ObjectDetailsEditorKind::floating))) {
                markup += "<span title=\"Read only — this field cannot be edited\">" + escape_html(value) + "</span>";
            } else if (row.editor == ObjectDetailsEditorKind::plain_string && snapshot_.external) {
                markup += "<input class=\"object_details_plain_string\" type=\"text\" data-row=\"";
                markup += std::to_string(index);
                markup += "\" data-publication=\"" + std::to_string(publication_);
                markup += "\" value=\"";
                markup += escape_html(value);
                markup += "\" title=\"Autosaves on Enter or leaving the field. Escape cancels.\" />";
            } else if (row.editor == ObjectDetailsEditorKind::floating && snapshot_.external) {
                markup += "<input class=\"object_details_float\" type=\"text\" data-row=\"";
                markup += std::to_string(index);
                markup += "\" data-publication=\"" + std::to_string(publication_);
                markup += "\" value=\"";
                markup += escape_html(value);
                markup += "\" title=\"Finite number. Autosaves on Enter or leaving the field. Escape cancels.\" />";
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
            } else if (row.editor == ObjectDetailsEditorKind::area_color) {
                const auto hex = color_hex(row.edit_value);
                markup += "<button type=\"button\" class=\"object_details_color\" data-row=\"" + std::to_string(index)
                    + "\" data-publication=\"" + std::to_string(publication_) + "\" data-current=\"" + std::to_string(row.edit_value)
                    + "\" title=\"Edit color\"><span style=\"background-color:" + hex + ";\"></span><span>" + hex + "</span></button>";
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
                markup += precipitation_chance(snapshot_, row)
                    ? ". Preview intensity while editing. Enter saves the chance per two-minute forecast. Esc cancels."
                    : snapshot_.external ? ". Use Up/Down to adjust. Enter or leaving applies. Esc cancels."
                                         : ". Use Up/Down to adjust. Press Enter to apply.";
                markup += "\"/><button type=\"button\" "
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
    std::span<const int> rows_;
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

} // namespace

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

bool current_float_control(Rml::Element* control, const ObjectWorkbenchViewState& state)
{
    if (!control || !control->IsClassSet("object_details_float")
        || control->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_details_publication)) { return false; }
    const auto index = parse_decimal_int32(control->GetAttribute<Rml::String>("data-row", ""));
    if (!index || *index < 0 || static_cast<size_t>(*index) >= state.object_details.rows.size()) { return false; }
    const auto& row = state.object_details.rows[*index];
    return row.editor == ObjectDetailsEditorKind::floating && row.authored_schema && row.authored_member;
}

bool queue_received_float_edit(Rml::Element* control, const ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend)
{
    if (!state.object_details.external || !active_object_details_matches_tab(state, workspace)
        || !current_float_control(control, state)) { return false; }
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(control);
    if (!input) { return false; }
    const auto index = *parse_decimal_int32(control->GetAttribute<Rml::String>("data-row", ""));
    const auto& row = state.object_details.rows[index];
    const auto raw = input->GetValue();
    std::string_view trimmed{raw};
    while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t')) {
        trimmed.remove_prefix(1);
    }
    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) {
        trimmed.remove_suffix(1);
    }
    float desired = 0.0f;
    const auto parsed = absl::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), desired);
    if (trimmed.empty() || parsed.ec != std::errc{} || parsed.ptr != trimmed.data() + trimmed.size() || !std::isfinite(desired)) {
        return false;
    }
    if (std::bit_cast<uint32_t>(desired) == std::bit_cast<uint32_t>(row.edit_real)) { return true; }
    auto* authoring = backend.server_authoring();
    if (!authoring || authoring->integer_edit || authoring->array_edit || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit || authoring->spatial_edit || authoring->pending || !authoring->outgoing.empty()
        || (authoring->phase != BrowserAuthoringPhase::ready && authoring->phase != BrowserAuthoringPhase::disabled
            && authoring->phase != BrowserAuthoringPhase::disconnected)) { return false; }
    authoring->integer_edit = BrowserIntegerEdit{{{{state.object_details.object, row.authored_schema, row.authored_member},
                                                     0, 0, static_cast<uint32_t>(std::max(row.element_index, 0)), true, row.edit_real, desired}},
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

bool current_choice_control(Rml::Element* control, const ObjectWorkbenchViewState& state, bool option)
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

std::optional<uint32_t> current_integer_row(Rml::Element* control, const ObjectWorkbenchViewState& state)
{
    if (!control || (!control->IsClassSet("object_details_integer") && !control->IsClassSet("object_details_sound_volume"))
        || control->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_details_publication)) { return {}; }
    const auto index = parse_decimal_int32(control->GetAttribute<Rml::String>("data-row", ""));
    if (!index || *index < 0 || static_cast<size_t>(*index) >= state.object_details.rows.size()) { return {}; }
    const auto& row = state.object_details.rows[*index];
    const auto editor = control->IsClassSet("object_details_sound_volume") ? ObjectDetailsEditorKind::sound_volume : ObjectDetailsEditorKind::integer;
    if (!row.authored_schema || !row.authored_member || row.editor != editor
        || control->GetAttribute<Rml::String>("data-current", "") != std::to_string(row.edit_value)) { return {}; }
    return uint32_t(*index);
}

void preview_precipitation_input(Rml::Element* control, ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    if (!state.object_details.external || !active_object_details_matches_tab(state, workspace)) { return; }
    const auto index = current_integer_row(control, state);
    if (!index) { return; }
    const auto& row = state.object_details.rows[*index];
    if (!precipitation_chance(state.object_details, row)) { return; }
    const auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(control);
    if (!input) { return; }
    const auto value = parse_decimal_int32(input->GetValue());
    auto* note = find_el(control->GetOwnerDocument(), "precipitation_preview");
    if (value == row.edit_value) {
        state.precipitation_preview.reset();
        if (note) { note->GetParentNode()->SetClass("previewing", false); }
        return;
    }
    const bool snow = row.field_index == uint32_t(ObjectAreaField::chance_snow);
    const auto type = snow ? render::SceneWeatherType::snow : render::SceneWeatherType::rain;
    state.precipitation_preview = value ? render::viewer::precipitation_preset(type, float(*value) / 100.0f) : std::nullopt;
    if (note) {
        note->GetParentNode()->SetClass("previewing", true);
        note->SetInnerRML(state.precipitation_preview
                ? std::string{snow ? "Snow preview " : "Rain preview "} + std::to_string(*value) + "% intensity   ·   Enter applies chance   ·   Esc cancels"
                : "Enter a whole percentage from 0 to 100   ·   Esc cancels");
    }
}

bool commit_received_integer_input(Rml::Element* control, const ObjectWorkbenchViewState& state,
    const WorkspaceState& workspace, ToolsetBackend& backend, ShellController& shell)
{
    const auto index = current_integer_row(control, state);
    auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(control);
    if (!index || !input || !active_object_details_matches_tab(state, workspace)) { return false; }
    const auto& row = state.object_details.rows[*index];
    const auto desired = parse_decimal_int32(input->GetValue());
    if (desired && queue_received_integer_edit(state, workspace, backend, *index, row.edit_value, *desired)) { return true; }
    shell.append_output("warn", "Integer edit was not queued. Check its range and server status.");
    return false;
}

bool queue_received_integer_edit(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, uint32_t index, int32_t expected, int32_t desired)
{
    if (!state.object_details.external || !active_object_details_matches_tab(state, workspace)
        || index >= state.object_details.rows.size()) { return false; }
    const auto& row = state.object_details.rows[index];
    if (!row.authored_schema || !row.authored_member || row.edit_value != expected
        || (row.editor != ObjectDetailsEditorKind::boolean && row.editor != ObjectDetailsEditorKind::integer && row.editor != ObjectDetailsEditorKind::area_color && row.editor != ObjectDetailsEditorKind::sound_volume && row.editor != ObjectDetailsEditorKind::door_state)) { return false; }
    const auto minimum = row.editor == ObjectDetailsEditorKind::boolean ? 0 : row.edit_min;
    const auto maximum = row.editor == ObjectDetailsEditorKind::boolean ? 1 : row.edit_max;
    if (desired < minimum || desired > maximum) { return false; }
    if (desired == expected) { return true; }
    auto* authoring = backend.server_authoring();
    if (!authoring || authoring->integer_edit || authoring->array_edit || authoring->string_edit || authoring->member_edit || authoring->tile_edit || authoring->placement_edit || authoring->variable_edit || authoring->spatial_edit || authoring->pending || !authoring->outgoing.empty()
        || (authoring->phase != BrowserAuthoringPhase::ready && authoring->phase != BrowserAuthoringPhase::disabled
            && authoring->phase != BrowserAuthoringPhase::disconnected)) { return false; }
    if (row.authored_dynamic_array) {
        if (row.element_index < 0) { return false; }
        authoring->array_edit = BrowserArrayEdit{{}, state.object_details_publication, 0, 0,
            BrowserArrayElementEdit{{state.object_details.object, row.authored_schema, row.authored_member},
                static_cast<uint32_t>(row.element_index), expected, desired}};
        return true;
    }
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

namespace {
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
            if (target && target->IsClassSet("object_details_integer")) {
                if (event == Rml::EventId::Blur) {
                    state_.precipitation_preview.reset();
                    if (auto* note = find_el(target->GetOwnerDocument(), "precipitation_preview")) {
                        note->GetParentNode()->SetClass("previewing", false);
                    }
                    if (!state_.suppress_blur_commit && !commit_received_integer_input(target, state_, workspace_, backend_, shell_)) {
                        if (auto* input = rmlui_dynamic_cast<Rml::ElementFormControl*>(target)) {
                            input->SetValue(target->GetAttribute<Rml::String>("data-current", ""));
                        }
                    }
                } else if (event == Rml::EventId::Change && target->GetContext()->GetFocusElement() == target) {
                    preview_precipitation_input(target, state_, workspace_);
                }
                return;
            }
            if (target && target->IsClassSet("object_details_float")) {
                if (event == Rml::EventId::Blur && !state_.suppress_blur_commit) {
                    (void)queue_received_float_edit(target, state_, workspace_, backend_);
                } else if (event == Rml::EventId::Change && event.GetParameter<bool>("linebreak", false)) {
                    if (queue_received_float_edit(target, state_, workspace_, backend_)) {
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

static bool split_area_properties(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    return state.object_details.object.type == ObjectType::area && workspace.active_tab()
        && workspace.active_tab()->kind == WorkspaceTabKind::area;
}

static std::span<const int> area_property_rows(const ObjectWorkbenchViewState& state)
{
    return state.object_workbench_surface == ObjectWorkbenchSurface::weather
        ? state.area_weather_rows
        : state.area_detail_rows;
}

size_t active_details_row_count(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    if (!active_object_details_matches_tab(state, workspace)) { return 0; }
    return split_area_properties(state, workspace) ? area_property_rows(state).size() : state.object_details.rows.size();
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
    const auto& snapshot = state.object_details;
    state.area_detail_rows.clear();
    state.area_weather_rows.clear();
    if (snapshot.object.type == ObjectType::area && snapshot.status == ObjectDetailsStatus::ready) {
        // Keep each profile section together, including headings and choice rows
        // that have no scalar ID. Classify by native field metadata, never by label.
        const auto& rows = snapshot.rows;
        for (size_t first = 0; first < rows.size();) {
            size_t end = first;
            bool weather = false;
            do {
                const auto field = rows[end++].field_index;
                weather |= field < kObjectAreaFieldSpecs.size() && kObjectAreaFieldSpecs[field].in_weather_object;
            } while (end < rows.size() && rows[end].kind != ObjectDetailsRowKind::section);
            auto& indices = weather ? state.area_weather_rows : state.area_detail_rows;
            while (first < end) {
                indices.push_back(static_cast<int>(first++));
            }
        }
    }
    state.details_list.set_total_rows(snapshot.status == ObjectDetailsStatus::ready ? static_cast<int>(snapshot.rows.size()) : 0);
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
            && state.object_details.external && uses_property_rows(state.object_workbench_surface);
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
    if (!uses_property_rows(state.object_workbench_surface)) {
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
    // A replacement list starts empty at zero. The controller belongs to this
    // selection and is cleared on navigation, so use its last position until
    // the new rows have layout. A populated list always follows user scroll.
    const bool remount = !list->HasChildNodes() && state.details_list.scroll_top() > 0;
    const int row_count = static_cast<int>(active_details_row_count(state, workspace));
    state.details_list.set_total_rows(row_count);
    state.details_list.set_viewport_height(viewport_height);
    state.details_list.set_scroll_top(remount ? state.details_list.scroll_top()
                                              : static_cast<int>(std::lround(list->GetScrollTop() / scale)));
    const auto range = state.details_list.compute_range();

    if (!force && !remount && state.details_rendered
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
    } else if (!row_count) {
        markup = "<div class=\"property_tree_empty\">No properties available.</div>";
    } else {
        const auto rows = split_area_properties(state, workspace) ? area_property_rows(state) : std::span<const int>{};
        markup = nw::toolset::render_virtual_list(
            state.details_list,
            ObjectDetailsListAdapter{snapshot, rows, workspace.read_only, state.object_details_publication});
    }

    list->SetInnerRML(markup);
    if (remount) { doc->UpdateDocument(); }
    list->SetScrollTop(static_cast<float>(state.details_list.scroll_top()) * scale);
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
    state.precipitation_preview.reset();
    clear_object_details_combobox_state(state);
    state.object_details = {};
    state.area_detail_rows.clear();
    state.area_weather_rows.clear();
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
    if (state.color_picker || (event.GetId() == Rml::EventId::Click && find_ancestor_with_class(event.GetTargetElement(), "object_details_color"))) {
        process_area_color_event(event, state, workspace, backend, shell, context);
        return;
    }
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

} // namespace nw::toolset
