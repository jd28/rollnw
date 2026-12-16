#include "color_picker.hpp"

#include "command_view.hpp"
#include "object_workbench_view_internal.hpp"
#include "shell_controller.hpp"
#include "smalls_rmlui.hpp"
#include "toolset_backend.hpp"
#include "workspace.hpp"

#include <nw/objects/Liquid.hpp>
#include <nw/objects/ObjectAreaModuleEdits.hpp>

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <fmt/format.h>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/color_space.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>

namespace nw::toolset {
namespace {

// NWN stores red in the low byte. Swap only at the human-readable hex boundary.
int32_t swap_red_blue(int32_t color)
{
    return ((color & 0xff) << 16) | (color & 0xff00) | ((color >> 16) & 0xff);
}

int32_t pack_hsv(glm::vec3 hsv)
{
    if (hsv.x == 360.0f) { hsv.x = 0; }
    const auto rgb = glm::ivec3{glm::round(glm::rgbColor(hsv) * 255.0f)};
    return rgb.r | (rgb.g << 8) | (rgb.b << 16);
}

void set_color(ColorPicker& draft, int32_t color)
{
    draft.value = color;
    draft.valid = true;
    const auto rgb = glm::vec3{color & 255, (color >> 8) & 255, color >> 16} / 255.0f;
    if (rgb.r == rgb.g && rgb.g == rgb.b) {
        // Hue is undefined for gray, and black also has no defined saturation.
        if (color != 0) { draft.hsv.y = 0; }
        draft.hsv.z = rgb.r;
    } else {
        draft.hsv = glm::hsvColor(rgb);
    }
}

constexpr std::array channels{"color_r", "color_g", "color_b"};

Rml::ElementFormControlInput* input(Rml::ElementDocument* doc, const char* id)
{
    return rmlui_dynamic_cast<Rml::ElementFormControlInput*>(find_el(doc, id));
}

std::optional<int32_t> read_rgb(Rml::ElementDocument* doc)
{
    int32_t color = 0;
    for (size_t i = 0; i < channels.size(); ++i) {
        auto* field = input(doc, channels[i]);
        if (!field) { return std::nullopt; }
        const auto value = parse_decimal_int32(field->GetValue());
        if (!value || *value < 0 || *value > 255) { return std::nullopt; }
        color |= *value << (i * 8);
    }
    return color;
}

void hint(Rml::ElementDocument* doc, const char* text, bool error, bool disable = false)
{
    auto* label = find_el(doc, "color_hint");
    label->SetClass("error", error);
    if (label->GetInnerRML() != text) { label->SetInnerRML(text); }
    auto* apply = find_el(doc, "color_apply");
    if (disable) {
        apply->SetAttribute("disabled", true);
    } else {
        apply->RemoveAttribute("disabled");
    }
}

void update_controls(Rml::ElementDocument* doc, const ColorPicker& draft, const Rml::Element* editing = nullptr)
{
    const auto hex = color_hex(draft.value);
    find_el(doc, "color_new")->SetProperty("background-color", hex);
    auto* code = input(doc, "color_hex");
    if (code && editing != code) { code->SetValue(hex); }
    for (size_t i = 0; i < channels.size(); ++i) {
        auto* field = input(doc, channels[i]);
        if (field && field != editing) { field->SetValue(std::to_string((draft.value >> (8 * i)) & 255)); }
    }

    const float h = draft.hsv.x, s = draft.hsv.y, v = draft.hsv.z;
    find_el(doc, "color_sv")->SetProperty("background-color", color_hex(pack_hsv({h, 1, 1})));
    auto* cursor = find_el(doc, "color_cursor");
    cursor->SetProperty("left", fmt::format("{:.3f}%", s * 100));
    cursor->SetProperty("top", fmt::format("{:.3f}%", (1 - v) * 100));
    find_el(doc, "color_hue_cursor")->SetProperty("top", fmt::format("{:.3f}%", h / 3.6f));
    const bool fog_off = find_el(doc, "color_hint")->IsClassSet("fog_off");
    const bool liquid = find_el(doc, "color_hint")->IsClassSet("liquid");
    hint(doc, liquid ? "Apply to save this color on the selected tiles." : draft.value == 0 ? "Zero uses the viewer's fallback color."
            : fog_off                                                                       ? "Area fog is off in the viewport."
                                                                                            : "",
        false);
}

void sample_pointer(Rml::ElementDocument* doc, ColorPicker& draft, const Rml::Event& event)
{
    const bool hue = draft.drag == ColorPicker::Drag::hue;
    auto* surface = find_el(doc, hue ? "color_hue" : "color_sv");
    const auto width = surface->GetClientWidth();
    const auto height = surface->GetClientHeight();
    if (width <= 1 || height <= 1) { return; }
    const auto x = event.GetParameter<float>("mouse_x", 0) - surface->GetAbsoluteLeft();
    const auto y = event.GetParameter<float>("mouse_y", 0) - surface->GetAbsoluteTop();
    const auto fraction = std::clamp(y / (height - 1), 0.0f, 1.0f);
    if (hue) {
        draft.hsv.x = 360 * fraction;
    } else {
        draft.hsv.y = std::clamp(x / (width - 1), 0.0f, 1.0f);
        draft.hsv.z = 1 - fraction;
    }
    draft.valid = true;
    draft.value = pack_hsv(draft.hsv);
    update_controls(doc, draft);
}

bool current_picker(const AreaColorPicker& picker, const ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    if (picker.liquid) {
        const auto* tab = workspace.active_tab();
        return tab && tab->kind == WorkspaceTabKind::area && picker.area.type == ObjectType::area
            && (workspace.read_only || tab->document.object() == picker.area);
    }
    const auto& details = state.object_details;
    if (!uses_property_rows(state.object_workbench_surface)
        || !active_object_details_matches_tab(state, workspace) || workspace.read_only != details.external
        || details.object != picker.area || picker.area.type != ObjectType::area
        || (!details.external && smalls_rmlui_host().active_object() != picker.area)
        || picker.publication != state.object_details_publication || picker.row >= details.rows.size()) { return false; }
    const auto& row = details.rows[picker.row];
    return row.editor == ObjectDetailsEditorKind::area_color && row.field_index == picker.field
        && row.edit_value == picker.draft.original && (!details.external || (row.authored_schema && row.authored_member));
}

} // namespace

void close_area_color_picker(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state)
{
    state.color_picker.reset();
    if (auto* layer = find_el(doc, "color_picker_layer")) {
        layer->SetClass("open", false);
        if (auto* focus = layer->GetFocusLeafNode()) { focus->Blur(); }
    }
}

namespace {
void show_picker(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    AreaColorPicker picker, const std::string& title, bool fog_off)
{
    auto* layer = find_el(doc, "color_picker_layer");
    if (!layer) { return; }
    close_object_details_combobox(doc, state);
    set_color(picker.draft, picker.draft.original);
    state.color_picker = picker;
    layer->SetClass("open", true);
    find_el(doc, "color_title")->SetInnerRML(title);
    find_el(doc, "color_original")->SetProperty("background-color", color_hex(picker.draft.original));
    find_el(doc, "color_hint")->SetClass("fog_off", fog_off);
    find_el(doc, "color_hint")->SetClass("liquid", picker.liquid != 0);
    update_controls(doc, picker.draft);
    if (auto* code = input(doc, "color_hex")) {
        code->Focus();
        code->Select();
    }
}

void open_picker(Rml::ElementDocument* doc, Rml::Element* button, ObjectWorkbenchViewState& state, const WorkspaceState& workspace, const ShellController& shell)
{
    auto* layer = find_el(doc, "color_picker_layer");
    if (!layer || !button || button->GetAttribute<Rml::String>("data-publication", "") != std::to_string(state.object_details_publication)) { return; }
    const auto index = parse_decimal_int32(button->GetAttribute<Rml::String>("data-row", ""));
    if (!index || *index < 0 || size_t(*index) >= state.object_details.rows.size()) { return; }
    const auto& row = state.object_details.rows[*index];
    AreaColorPicker picker{state.object_details.object, state.object_details_publication, uint32_t(*index), row.field_index};
    picker.draft.original = row.edit_value;
    if (!current_picker(picker, state, workspace) || !object_area_color_member(row.field_index)
        || button->GetAttribute<Rml::String>("data-current", "") != std::to_string(row.edit_value)) { return; }
    const auto field = static_cast<ObjectAreaField>(row.field_index);
    show_picker(doc, state, picker, escape_html(state.object_details.text_view(row.label)),
        !shell.viewer_area_fog_enabled && (field == ObjectAreaField::color_sun_fog || field == ObjectAreaField::color_moon_fog));
}

} // namespace

void open_liquid_color_picker(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state,
    ObjectHandle area, uint32_t word, uint32_t rgb)
{
    if (!word || !valid_liquid(word) || rgb > 0xffffff) { return; }
    AreaColorPicker picker{area};
    picker.liquid = word;
    picker.draft.original = swap_red_blue(static_cast<int32_t>(rgb));
    show_picker(doc, state, picker, "Liquid color", false);
}

uint32_t liquid_picker_word(const AreaColorPicker& picker)
{
    return pack_liquid(static_cast<LiquidStyle>(picker.liquid & 7u), static_cast<uint32_t>(swap_red_blue(picker.draft.value)));
}

std::string color_hex(int32_t color)
{
    return fmt::format("#{:06X}", swap_red_blue(color));
}

std::optional<int32_t> parse_color_hex(std::string_view text)
{
    if (text.starts_with('#')) { text.remove_prefix(1); }
    if (text.size() != 6) { return std::nullopt; }
    uint32_t value = 0;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value, 16);
    if (result.ec != std::errc{} || result.ptr != end) { return std::nullopt; }
    return swap_red_blue(static_cast<int32_t>(value));
}

void sync_area_color_picker(Rml::ElementDocument* doc, ObjectWorkbenchViewState& state, const WorkspaceState& workspace)
{
    if (state.color_picker && !current_picker(*state.color_picker, state, workspace)) { close_area_color_picker(doc, state); }
}

void process_area_color_event(Rml::Event& event, ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, ShellController& shell, const CommandContext& context)
{
    auto* target = event.GetTargetElement();
    if (!target) { return; }
    auto* doc = target->GetOwnerDocument();
    if (!state.color_picker) {
        if (event != Rml::EventId::Click) { return; }
        open_picker(doc, find_ancestor_with_class(target, "object_details_color"), state, workspace, shell);
        return;
    }
    sync_area_color_picker(doc, state, workspace);
    if (!state.color_picker) { return; }

    const auto& id = target->GetId();
    auto& picker = *state.color_picker;
    auto& draft = picker.draft;
    if (event == Rml::EventId::Mousedown && event.GetParameter<int>("button", -1) == 0) {
        if (id == "color_sv") {
            draft.drag = ColorPicker::Drag::saturation_value;
        } else if (id == "color_hue") {
            draft.drag = ColorPicker::Drag::hue;
        } else {
            return;
        }
        sample_pointer(doc, draft, event);
    } else if (event == Rml::EventId::Mousemove && draft.drag != ColorPicker::Drag::none) {
        sample_pointer(doc, draft, event);
    } else if (event == Rml::EventId::Mouseup && event.GetParameter<int>("button", -1) == 0) {
        draft.drag = ColorPicker::Drag::none;
    } else if (event == Rml::EventId::Change && target->IsClassSet("color_input")) {
        const bool hex = id == "color_hex";
        auto* field = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(target);
        if (!field) { return; }
        const auto color = hex ? parse_color_hex(field->GetValue()) : read_rgb(doc);
        if (!color) {
            draft.valid = false;
            hint(doc, hex ? "Enter six hex digits, for example #687E91." : "Enter whole numbers from 0 to 255.", true, true);
            return;
        }
        set_color(draft, *color);
        update_controls(doc, draft, target);
    } else if (event == Rml::EventId::Click) {
        if (id == "color_picker_layer" || id == "color_cancel") {
            close_area_color_picker(doc, state);
        } else if (id == "color_original") {
            set_color(draft, draft.original);
            update_controls(doc, draft);
        } else if (id == "color_apply" && draft.valid && context.workspace == &workspace
            && context.active_tab_id == workspace.active_tab_id()) {
            if (picker.liquid) {
                picker.apply_liquid = true;
                return;
            }
            if (draft.value != draft.original) {
                if (state.object_details.external) {
                    if (!queue_received_integer_edit(state, workspace, backend, picker.row, draft.original, draft.value)) {
                        hint(doc, "Could not queue the edit. Try again.", true);
                        return;
                    }
                } else {
                    const auto result = backend.execute_command("object.details.set_integer",
                        {std::to_string(picker.row), std::to_string(draft.original), std::to_string(draft.value)}, context);
                    append_command_results(shell, {&result, 1});
                    if (!result.ok()) {
                        hint(doc, "Could not apply this color. See Output.", true);
                        return;
                    }
                }
            }
            close_area_color_picker(doc, state);
        }
    }
}

} // namespace nw::toolset
