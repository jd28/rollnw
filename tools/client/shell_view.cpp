#include "shell_view.hpp"
#include "client_input.hpp"
#include "client_runtime.hpp"
#include "shell_controller.hpp"
#include "toolset_backend.hpp"

#include <nw/log.hpp>

#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include <cctype>
#include <charconv>
#include <cmath>
#include <limits>
#include <vector>

namespace nw::toolset {
namespace {

constexpr int kBottomDockViewportReserveDp = 96;
constexpr const char* kLogCallbackId = "rollnw.client.output_log";
constexpr size_t kMaxPendingLogLines = 512;

std::string log_channel_for(loguru::Verbosity verbosity)
{
    if (verbosity <= loguru::Verbosity_ERROR) { return "error"; }
    if (verbosity == loguru::Verbosity_WARNING) { return "warn"; }
    return "info";
}

std::string format_captured_log_message(const loguru::Message& message)
{
    std::string out;
    if (message.indentation && message.indentation[0] != '\0') { out += message.indentation; }
    if (message.prefix && message.prefix[0] != '\0') { out += message.prefix; }
    if (message.message && message.message[0] != '\0') { out += message.message; }
    if (out.empty() && message.preamble) { out = message.preamble; }
    return out;
}

Rml::Element* find_ancestor_with_id(Rml::Element* element, std::string_view id)
{
    for (; element; element = element->GetParentNode()) {
        if (element->GetId() == id) { return element; }
    }
    return nullptr;
}
Rml::Element* find_ancestor_with_class(Rml::Element* element, const char* name)
{
    for (; element; element = element->GetParentNode()) {
        if (element->IsClassSet(name)) { return element; }
    }
    return nullptr;
}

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

std::optional<size_t> parse_size(std::string_view value)
{
    if (value.empty()) {
        return std::nullopt;
    }

    size_t result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) {
        return std::nullopt;
    }
    return result;
}

void set_input_value_and_cursor(Rml::ElementDocument* doc, const char* id, std::string_view value, size_t cursor_byte_position)
{
    if (!doc) {
        return;
    }
    if (auto* input = doc->GetElementById(id)) {
        if (auto* control = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(input)) {
            const Rml::String rml_value(value);
            control->SetValue(rml_value);
            const int cursor = Rml::StringUtilities::ConvertByteOffsetToCharacterOffset(
                rml_value,
                static_cast<int>(std::min(cursor_byte_position, rml_value.size())));
            control->SetSelectionRange(cursor, cursor);
            return;
        }
        input->SetAttribute("value", Rml::String(value));
    }
}

bool get_input_cursor_byte_position(Rml::ElementDocument* doc, const char* id, std::string_view value, size_t& cursor_byte_position)
{
    if (!doc) {
        return false;
    }
    if (auto* input = doc->GetElementById(id)) {
        if (auto* control = rmlui_dynamic_cast<Rml::ElementFormControlInput*>(input)) {
            int selection_start = 0;
            int selection_end = 0;
            Rml::String selected_text;
            control->GetSelection(&selection_start, &selection_end, &selected_text);
            if (selection_start != selection_end) {
                return false;
            }

            const Rml::String rml_value(value);
            const int byte_offset = Rml::StringUtilities::ConvertCharacterOffsetToByteOffset(rml_value, selection_start);
            cursor_byte_position = byte_offset < 0
                ? 0
                : std::min(static_cast<size_t>(byte_offset), rml_value.size());
            return true;
        }
    }
    return false;
}

int bottom_dock_available_height_px(SDL_Window* window)
{
    const auto window_size = query_window_pixels(window);
    const int window_height = window_size.second > 0 ? static_cast<int>(std::lround(static_cast<float>(window_size.second) / client_ui_scale(window))) : 720;
    return std::max(1, window_height - kBottomDockViewportReserveDp);
}

int left_dock_available_width_px(SDL_Window* window)
{
    const auto window_size = query_window_pixels(window);
    const int window_width = window_size.first > 0 ? static_cast<int>(std::lround(static_cast<float>(window_size.first) / client_ui_scale(window))) : 1280;
    return std::max(1, window_width - kBottomDockViewportReserveDp);
}

int clamp_left_dock_width_px(const ShellController& shell, int width_px, SDL_Window* window)
{
    const auto& left = shell.docks.pane(nw::toolset::DockRegion::left);
    const int available_width = left_dock_available_width_px(window);
    const int min_width = std::min(left.min_size_px, available_width);
    const int max_width = std::max(min_width, std::min(left.max_size_px, available_width));
    return std::clamp(width_px, min_width, max_width);
}

int clamp_bottom_dock_height_px(const ShellController& shell, int height_px, SDL_Window* window)
{
    const auto& bottom = shell.docks.pane(nw::toolset::DockRegion::bottom);
    const int available_height = bottom_dock_available_height_px(window);
    const int min_height = std::min(bottom.min_size_px, available_height);
    const int max_height = std::max(min_height, std::min(bottom.max_size_px, available_height));
    return std::clamp(height_px, min_height, max_height);
}

// Round the delta before adding the integer start size, retaining negative
// half-pixel behavior. Positive requests are bounded before conversion; zero
// keeps apply_*'s existing nonpositive-request no-op policy.
int bounded_dock_resize_request(double requested)
{
    return static_cast<int>(std::clamp(requested, 0.0, static_cast<double>(std::numeric_limits<int>::max())));
}

bool left_dock_visible_for_active_tab(const ShellController& shell)
{
    return shell.left_dock_visible();
}

Rml::Element* right_dock_panel(Rml::ElementDocument* doc)
{
    auto* divider = doc ? doc->GetElementById("right_dock_resize_grabber") : nullptr;
    auto* panel = divider ? divider->GetNextSibling() : nullptr;
    return panel && panel->IsClassSet("object_workbench") ? panel : nullptr;
}

int right_dock_available_width_px(Rml::ElementDocument* doc, const ShellController& shell)
{
    const float scale = Rml::ElementUtilities::GetDensityIndependentPixelRatio(doc);
    const int width = static_cast<int>(static_cast<float>(doc->GetContext()->GetDimensions().x) / scale);
    const int left = left_dock_visible_for_active_tab(shell) ? shell.docks.pane(DockRegion::left).size_px : 0;
    // Reserve a usable viewport, its margins, and the six-dp divider.
    return std::max(1, width - left - 240 - 26);
}

int clamp_right_dock_width_px(Rml::ElementDocument* doc, const ShellController& shell, int requested)
{
    const auto& right = shell.docks.pane(DockRegion::right);
    const int available = right_dock_available_width_px(doc, shell);
    return std::clamp(requested, std::min(right.min_size_px, available), std::min(right.max_size_px, available));
}

} // namespace

LoguruOutputCapture::LoguruOutputCapture()
{
    loguru::add_callback(kLogCallbackId, &LoguruOutputCapture::handle_log, this, loguru::Verbosity_INFO);
}

LoguruOutputCapture::~LoguruOutputCapture()
{
    loguru::remove_callback(kLogCallbackId);
}

std::vector<CapturedLogLine> LoguruOutputCapture::drain()
{
    std::lock_guard lock{mutex_};
    std::vector<CapturedLogLine> out;
    out.reserve(lines_.size());
    while (!lines_.empty()) {
        out.push_back(std::move(lines_.front()));
        lines_.pop_front();
    }
    return out;
}

void LoguruOutputCapture::push(const loguru::Message& message)
{
    CapturedLogLine line;
    line.channel = log_channel_for(message.verbosity);
    line.message = format_captured_log_message(message);
    if (line.message.empty()) { return; }
    std::lock_guard lock{mutex_};
    while (lines_.size() >= kMaxPendingLogLines) {
        lines_.pop_front();
    }
    lines_.push_back(std::move(line));
}

void LoguruOutputCapture::handle_log(void* user_data, const loguru::Message& message) noexcept
{
    auto* capture = static_cast<LoguruOutputCapture*>(user_data);
    if (!capture) { return; }
    try {
        capture->push(message);
    } catch (...) {
    }
}

void flush_shell_log_capture(LoguruOutputCapture& capture, ShellController& shell)
{
    for (const auto& line : capture.drain()) {
        shell.append_output(line.channel, line.message);
    }
}

void apply_shell_layout(Rml::ElementDocument* doc, const ShellController& shell, ShellPreviewLayout preview)
{
    if (!doc) {
        return;
    }

    const bool play_preview_active = preview.active;
    doc->SetClass("play_preview_active", play_preview_active);
    doc->SetClass("play_preview_placement_pending",
        preview.placement_pending);
    const auto& left = shell.docks.pane(nw::toolset::DockRegion::left);
    const auto& bottom = shell.docks.pane(nw::toolset::DockRegion::bottom);
    const int panel_bottom_px = bottom.visible ? bottom.size_px : 0;
    const bool show_left_dock = !play_preview_active
        && left_dock_visible_for_active_tab(shell);
    if (auto* panel = doc->GetElementById("panel")) {
        if (!show_left_dock) {
            auto* focus = doc->GetContext() ? doc->GetContext()->GetFocusElement() : nullptr;
            for (auto* ancestor = focus; ancestor; ancestor = ancestor->GetParentNode()) {
                if (ancestor == panel) {
                    focus->Blur();
                    break;
                }
            }
        }
        panel->SetProperty("display", show_left_dock ? "flex" : "none");
        panel->SetProperty("width", std::to_string(left.size_px) + "dp");
        panel->SetProperty("bottom", std::to_string(panel_bottom_px) + "dp");
    }
    if (auto* workspace = doc->GetElementById("workspace_shell")) {
        workspace->SetProperty("left", std::to_string(show_left_dock ? left.size_px : 0) + "dp");
        workspace->SetProperty("bottom", std::to_string(play_preview_active ? 0 : panel_bottom_px) + "dp");
    }
    if (auto* panel = right_dock_panel(doc)) {
        const auto& right = shell.docks.pane(DockRegion::right);
        panel->GetParentNode()->SetClass("editor_hidden", !object_editor_visible(doc, shell));
        const int available = right_dock_available_width_px(doc, shell);
        panel->SetProperty("min-width", std::to_string(std::min(right.min_size_px, available)) + "dp");
        panel->SetProperty("max-width", std::to_string(available) + "dp");
        if (right.size_px > 0) {
            const auto width = std::to_string(clamp_right_dock_width_px(doc, shell, right.size_px)) + "dp";
            panel->SetProperty("width", width);
            panel->SetProperty("flex-basis", width);
        }
    }
}

void apply_right_dock_width(Rml::ElementDocument* doc, ShellController& shell, int requested_width_px, ShellPreviewLayout preview)
{
    if (!right_dock_panel(doc) || requested_width_px <= 0) { return; }
    shell.docks.set_size_px(DockRegion::right, clamp_right_dock_width_px(doc, shell, requested_width_px));
    apply_shell_layout(doc, shell, preview);
}

bool object_editor_visible(Rml::ElementDocument* doc, const ShellController& shell)
{
    const auto* panel = right_dock_panel(doc);
    if (!panel) { return false; }
    return panel->GetParentNode()->IsClassSet("workspace_home_surface")
        ? shell.docks.module_properties_visible
        : shell.docks.pane(DockRegion::right).visible;
}

bool sync_object_editor_visibility(Rml::ElementDocument* doc, ShellController& shell, ShellPreviewLayout preview)
{
    if (!doc || !shell.object_editor_visibility_dirty) { return false; }
    shell.object_editor_visibility_dirty = false;
    auto* panel = right_dock_panel(doc);
    if (panel && !object_editor_visible(doc, shell)) {
        auto* focus = doc->GetContext()->GetFocusElement();
        for (auto* ancestor = focus; ancestor; ancestor = ancestor->GetParentNode()) {
            if (ancestor == panel) {
                focus->Blur();
                break;
            }
        }
    }
    apply_shell_layout(doc, shell, preview);
    return true;
}

void apply_left_dock_width(Rml::ElementDocument* doc, ShellController& shell, SDL_Window* window, int requested_width_px, ShellPreviewLayout preview)
{
    if (!doc || requested_width_px <= 0) {
        return;
    }

    const int width_px = clamp_left_dock_width_px(shell, requested_width_px, window);
    shell.docks.set_size_px(nw::toolset::DockRegion::left, width_px);
    apply_shell_layout(doc, shell, preview);
}

void apply_bottom_dock_height(Rml::ElementDocument* doc, ShellController& shell, SDL_Window* window, int requested_height_px, ShellPreviewLayout preview)
{
    if (!doc || requested_height_px <= 0) {
        return;
    }

    const int height_px = clamp_bottom_dock_height_px(shell, requested_height_px, window);
    shell.set_bottom_dock_size_px(height_px);

    if (auto* dock = doc->GetElementById("bottom_dock")) {
        dock->SetProperty("height", std::to_string(height_px) + "dp");
    }
    apply_shell_layout(doc, shell, preview);
}

bool begin_bottom_dock_resize(Rml::Context* context,
    SDL_Window* window,
    Rml::ElementDocument* doc,
    ShellViewState& state, ShellController& shell,
    const SDL_MouseButtonEvent& mouse)
{
    if (!shell.bottom_dock_visible() || mouse.button != SDL_BUTTON_LEFT || !context || !doc) {
        return false;
    }

    const auto point = to_context_point(window, mouse.x, mouse.y);
    auto* hit = context->GetElementAtPoint(point);
    if (!find_ancestor_with_id(hit, "bottom_dock_resize_grabber")) {
        return false;
    }

    auto* dock = doc->GetElementById("bottom_dock");
    if (!dock) {
        return false;
    }

    const auto& bottom = shell.docks.pane(nw::toolset::DockRegion::bottom);
    const double measured = std::round(static_cast<double>(dock->GetOffsetHeight() / Rml::ElementUtilities::GetDensityIndependentPixelRatio(doc)));
    const int measured_height = std::isfinite(measured) && measured > 0.0
        ? bounded_dock_resize_request(measured)
        : 0;
    state.bottom_dock_resizing = true;
    state.bottom_dock_resize_start_y = point.y;
    state.bottom_dock_resize_start_height_px = measured_height > 0
        ? measured_height
        : clamp_bottom_dock_height_px(shell, bottom.size_px, window);
    shell.set_bottom_dock_size_px(state.bottom_dock_resize_start_height_px);
    SDL_CaptureMouse(true);
    return true;
}

bool update_bottom_dock_resize(Rml::ElementDocument* doc, ShellViewState& state, ShellController& shell, SDL_Window* window, const SDL_MouseMotionEvent& motion, ShellPreviewLayout preview)
{
    if (!state.bottom_dock_resizing) {
        return false;
    }

    const auto point = to_context_point(window, motion.x, motion.y);
    if (!std::isfinite(point.y) || !std::isfinite(state.bottom_dock_resize_start_y)) {
        (void)end_bottom_dock_resize(state);
        return false;
    }
    const double requested = static_cast<double>(state.bottom_dock_resize_start_height_px)
        - std::round((static_cast<double>(point.y) - static_cast<double>(state.bottom_dock_resize_start_y)) / static_cast<double>(Rml::ElementUtilities::GetDensityIndependentPixelRatio(doc)));
    const int requested_height = bounded_dock_resize_request(requested);
    apply_bottom_dock_height(doc, shell, window, requested_height, preview);
    return true;
}

bool end_bottom_dock_resize(ShellViewState& state)
{
    if (!state.bottom_dock_resizing) {
        return false;
    }

    state.bottom_dock_resizing = false;
    SDL_CaptureMouse(false);
    return true;
}

bool begin_left_dock_resize(Rml::Context* context,
    SDL_Window* window,
    Rml::ElementDocument* doc,
    ShellViewState& state, ShellController& shell,
    const SDL_MouseButtonEvent& mouse)
{
    if (mouse.button != SDL_BUTTON_LEFT || !context || !doc) {
        return false;
    }

    const auto point = to_context_point(window, mouse.x, mouse.y);
    auto* hit = context->GetElementAtPoint(point);
    if (!find_ancestor_with_id(hit, "left_dock_resize_grabber")) {
        return false;
    }

    auto* panel = doc->GetElementById("panel");
    if (!panel) {
        return false;
    }

    const auto& left = shell.docks.pane(nw::toolset::DockRegion::left);
    const double measured = std::round(static_cast<double>(panel->GetOffsetWidth() / Rml::ElementUtilities::GetDensityIndependentPixelRatio(doc)));
    const int measured_width = std::isfinite(measured) && measured > 0.0
        ? bounded_dock_resize_request(measured)
        : 0;
    state.left_dock_resizing = true;
    state.left_dock_resize_start_x = point.x;
    state.left_dock_resize_start_width_px = measured_width > 0
        ? measured_width
        : clamp_left_dock_width_px(shell, left.size_px, window);
    shell.docks.set_size_px(nw::toolset::DockRegion::left, state.left_dock_resize_start_width_px);
    SDL_CaptureMouse(true);
    return true;
}

bool update_left_dock_resize(Rml::ElementDocument* doc, ShellViewState& state, ShellController& shell, SDL_Window* window, const SDL_MouseMotionEvent& motion, ShellPreviewLayout preview)
{
    if (!state.left_dock_resizing) {
        return false;
    }

    const auto point = to_context_point(window, motion.x, motion.y);
    if (!std::isfinite(point.x) || !std::isfinite(state.left_dock_resize_start_x)) {
        (void)end_left_dock_resize(state);
        return false;
    }
    const double requested = static_cast<double>(state.left_dock_resize_start_width_px)
        + std::round((static_cast<double>(point.x) - static_cast<double>(state.left_dock_resize_start_x)) / static_cast<double>(Rml::ElementUtilities::GetDensityIndependentPixelRatio(doc)));
    const int requested_width = bounded_dock_resize_request(requested);
    apply_left_dock_width(doc, shell, window, requested_width, preview);
    return true;
}

bool end_left_dock_resize(ShellViewState& state)
{
    if (!state.left_dock_resizing) {
        return false;
    }

    state.left_dock_resizing = false;
    SDL_CaptureMouse(false);
    return true;
}

bool begin_right_dock_resize(Rml::Context* context, SDL_Window* window,
    Rml::ElementDocument* doc, ShellViewState& state, ShellController& shell,
    const SDL_MouseButtonEvent& mouse)
{
    if (mouse.button != SDL_BUTTON_LEFT || !context || !doc || !object_editor_visible(doc, shell)) { return false; }
    const auto point = to_context_point(window, mouse.x, mouse.y);
    if (!std::isfinite(point.x) || !std::isfinite(point.y)) { return false; }
    auto* hit = context->GetElementAtPoint(point);
    if (!find_ancestor_with_id(hit, "right_dock_resize_grabber")) { return false; }
    auto* panel = right_dock_panel(doc);
    if (!panel) { return false; }
    const double width = std::round(static_cast<double>(panel->GetOffsetWidth() / Rml::ElementUtilities::GetDensityIndependentPixelRatio(doc)));
    if (!std::isfinite(width) || width <= 0) { return false; }
    state.right_dock_resizing = true;
    state.right_dock_resize_start_x = point.x;
    state.right_dock_resize_start_width_px = bounded_dock_resize_request(width);
    SDL_CaptureMouse(true);
    return true;
}

bool update_right_dock_resize(Rml::ElementDocument* doc, ShellViewState& state,
    ShellController& shell, SDL_Window* window, const SDL_MouseMotionEvent& motion, ShellPreviewLayout preview)
{
    if (!state.right_dock_resizing) { return false; }
    const auto point = to_context_point(window, motion.x, motion.y);
    if (!object_editor_visible(doc, shell) || preview.active
        || !std::isfinite(point.x) || !std::isfinite(state.right_dock_resize_start_x)) {
        (void)end_right_dock_resize(state);
        return true;
    }
    const double requested = static_cast<double>(state.right_dock_resize_start_width_px)
        - std::round((static_cast<double>(point.x) - static_cast<double>(state.right_dock_resize_start_x)) / static_cast<double>(Rml::ElementUtilities::GetDensityIndependentPixelRatio(doc)));
    apply_right_dock_width(doc, shell, std::max(1, bounded_dock_resize_request(requested)), preview);
    return true;
}

bool end_right_dock_resize(ShellViewState& state)
{
    if (!state.right_dock_resizing) { return false; }
    state.right_dock_resizing = false;
    SDL_CaptureMouse(false);
    return true;
}

bool consume_terminal_toggle_text_input(ShellViewState& state, const SDL_Event& event)
{
    if (!state.suppress_terminal_toggle_text_input) {
        return false;
    }

    if (event.type == SDL_EVENT_TEXT_INPUT) {
        state.suppress_terminal_toggle_text_input = false;
        const std::string_view text = event.text.text;
        return text == "`" || text == "~";
    }

    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key != SDLK_GRAVE) {
        state.suppress_terminal_toggle_text_input = false;
    }

    return false;
}

bool output_scroll_input(Rml::ElementDocument* doc, Rml::Context* context,
    SDL_Window* window, const SDL_Event& event)
{
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
        return focused_element_has_id(context, "output_list");
    case SDL_EVENT_MOUSE_WHEEL:
        return point_within_element(doc, "output_list",
            to_context_point(window, event.wheel.mouse_x, event.wheel.mouse_y));
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        return point_within_element(doc, "output_list",
            to_context_point(window, event.button.x, event.button.y));
    case SDL_EVENT_MOUSE_BUTTON_UP:
        return focused_element_has_id(context, "output_list")
            || point_within_element(doc, "output_list",
                to_context_point(window, event.button.x, event.button.y));
    case SDL_EVENT_MOUSE_MOTION:
        return (event.motion.state & SDL_BUTTON_LMASK) != 0
            && (focused_element_has_id(context, "output_list")
                || point_within_element(doc, "output_list",
                    to_context_point(window, event.motion.x, event.motion.y)));
    default:
        return false;
    }
}

void observe_output_scroll(Rml::ElementDocument* doc, ShellController& shell)
{
    if (auto* output = doc ? doc->GetElementById("output_list") : nullptr) {
        shell.observe_output_scroll(
            output->GetScrollTop(), output->GetScrollHeight(), output->GetClientHeight());
    }
}

bool apply_output_scroll_after_layout(Rml::ElementDocument* doc, ShellViewState& state, ShellController& shell)
{
    if (state.output_scroll_after_layout == OutputScrollAfterLayout::none
        || !shell.output_panel_visible()) {
        return false;
    }

    auto* output = doc ? doc->GetElementById("output_list") : nullptr;
    if (!output || !output->IsVisible(true)) {
        return false;
    }

    const float previous_scroll_top = output->GetScrollTop();
    if (state.output_scroll_after_layout == OutputScrollAfterLayout::follow_tail) {
        output->SetScrollTop(output->GetScrollHeight());
    }
    observe_output_scroll(doc, shell);
    state.output_scroll_after_layout = OutputScrollAfterLayout::none;
    return output->GetScrollTop() != previous_scroll_top;
}

namespace {

size_t output_byte_offset_at_x(Rml::Element* row, std::string_view text, float x)
{
    if (!row || text.empty() || x <= 0.0f) {
        return 0;
    }

    size_t previous_byte = 0;
    float width = 0.0f;
    while (previous_byte < text.size()) {
        const char* next = Rml::StringUtilities::SeekForwardUTF8(
            text.data() + previous_byte + 1, text.data() + text.size());
        const size_t current_byte = static_cast<size_t>(next - text.data());
        const float glyph_width = static_cast<float>(Rml::ElementUtilities::GetStringWidth(
            row, Rml::StringView{text.data() + previous_byte, next}));
        if (x < width + glyph_width * 0.5f) {
            return previous_byte;
        }
        previous_byte = current_byte;
        width += glyph_width;
    }
    return text.size();
}

} // namespace

std::optional<size_t> output_text_offset_at_point(
    Rml::Context* context, Rml::ElementDocument* doc,
    const ShellViewState& state, Rml::Vector2f point)
{
    if (!context || !point_within_element(doc, "output_list", point)) {
        return std::nullopt;
    }

    auto* row = find_ancestor_with_class(
        context->GetElementAtPoint(point), "output_line");
    if (!row) {
        return std::nullopt;
    }

    const auto start = parse_size(
        row->GetAttribute<Rml::String>("data-output-start", ""));
    const auto length = parse_size(
        row->GetAttribute<Rml::String>("data-output-length", ""));
    if (!start || !length || *start > state.output_selection.text.size()) {
        return std::nullopt;
    }

    const size_t clamped_length = std::min(
        *length, state.output_selection.text.size() - *start);
    const std::string_view row_text{state.output_selection.text.data() + *start,
        clamped_length};
    const float local_x = point.x - row->GetAbsoluteOffset(Rml::BoxArea::Content).x;
    return *start + output_byte_offset_at_x(row, row_text, local_x);
}

void refresh_terminal_view(Rml::ElementDocument* doc, const ShellController& shell)
{
    if (!doc) {
        return;
    }

    std::string markup;
    for (const auto& [style, line] : shell.terminal_lines) {
        markup += "<div class=\"terminal_line ";
        markup += escape_html(style);
        markup += "\">";
        markup += escape_html(line);
        markup += "</div>";
    }

    if (auto* lines = doc->GetElementById("terminal_output_lines")) {
        lines->SetInnerRML(markup);
    } else if (auto* output = doc->GetElementById("terminal_output")) {
        output->SetInnerRML(markup);
    }

    if (auto* output = doc->GetElementById("terminal_output")) {
        output->SetScrollTop(output->GetScrollHeight());
    }
}

void refresh_bottom_dock_view(Rml::ElementDocument* doc, const ShellController& shell, ShellPreviewLayout preview)
{
    if (!doc) {
        return;
    }

    const auto& bottom = shell.docks.pane(nw::toolset::DockRegion::bottom);
    const bool terminal_active = shell.terminal_visible();
    const bool output_active = shell.output_panel_visible();

    if (auto* dock = doc->GetElementById("bottom_dock")) {
        dock->SetClass("visible", bottom.visible);
        dock->SetClass("output_active", output_active);
        dock->SetClass("terminal_active", terminal_active);
    }
    if (auto* output = doc->GetElementById("output_panel")) {
        output->SetClass("visible", output_active);
    }
    if (auto* terminal = doc->GetElementById("terminal_panel")) {
        terminal->SetClass("visible", terminal_active);
    }
    if (auto* tab = doc->GetElementById("bottom_tab_output")) {
        tab->SetClass("active", output_active);
    }
    if (auto* tab = doc->GetElementById("bottom_tab_terminal")) {
        tab->SetClass("active", terminal_active);
    }

    apply_shell_layout(doc, shell, preview);

    if (terminal_active) {
        refresh_terminal_view(doc, shell);
        if (auto* input = doc->GetElementById("terminal_input")) {
            input->Focus();
        }
    }
}

void refresh_output_filter(Rml::ElementDocument* doc, ShellViewState& state, ShellController& shell)
{
    const auto filter = get_input_value(doc, "output_filter");
    if (filter != state.last_output_filter) {
        state.last_output_filter = filter;
        shell.output_dirty = true;
    }
}

void refresh_output_view(Rml::ElementDocument* doc, ShellViewState& state, const ShellController& shell)
{
    if (!doc) {
        return;
    }

    const std::string filter = get_input_value(doc, "output_filter");
    const std::string lowered_filter = [&]() {
        std::string v = filter;
        std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return v;
    }();

    struct OutputViewRow {
        std::string_view channel;
        std::string_view text;
        size_t start = 0;
    };

    std::vector<OutputViewRow> rows;
    std::string text;
    bool has_rows = false;
    for (const auto& [channel, line] : shell.output_lines) {
        if (!shell.output_channel_visible(channel)) {
            continue;
        }

        std::string lowered_line = line;
        std::transform(lowered_line.begin(), lowered_line.end(), lowered_line.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!lowered_filter.empty() && lowered_line.find(lowered_filter) == std::string::npos) {
            continue;
        }

        size_t segment_start = 0;
        while (true) {
            const size_t segment_end = line.find('\n', segment_start);
            const size_t segment_size = segment_end == std::string::npos
                ? line.size() - segment_start
                : segment_end - segment_start;
            const std::string_view segment{line.data() + segment_start, segment_size};
            if (has_rows) {
                text.push_back('\n');
            }
            const size_t row_start = text.size();
            text.append(segment);
            rows.push_back(OutputViewRow{channel, segment, row_start});
            has_rows = true;

            if (segment_end == std::string::npos) {
                break;
            }
            segment_start = segment_end + 1;
        }
    }

    const bool preserves_offsets = text.size() >= state.output_selection.text.size()
        && text.compare(0, state.output_selection.text.size(), state.output_selection.text) == 0;
    if (!preserves_offsets) {
        state.output_selection.clear();
    }
    state.output_selection.text = std::move(text);
    state.output_selection.anchor = std::min(
        state.output_selection.anchor, state.output_selection.text.size());
    state.output_selection.focus = std::min(
        state.output_selection.focus, state.output_selection.text.size());

    const auto [selection_start, selection_end] = state.output_selection.range();
    std::string markup;
    for (const auto& row : rows) {
        markup += "<div class=\"output_line ";
        markup += escape_html(row.channel);
        markup += "\" data-output-start=\"";
        markup += std::to_string(row.start);
        markup += "\" data-output-length=\"";
        markup += std::to_string(row.text.size());
        markup += "\">";

        const size_t row_end = row.start + row.text.size();
        const size_t selected_start = std::clamp(selection_start, row.start, row_end);
        const size_t selected_end = std::clamp(selection_end, row.start, row_end);
        const size_t local_start = selected_start - row.start;
        const size_t local_end = selected_end - row.start;
        markup += escape_html(row.text.substr(0, local_start));
        if (local_start < local_end) {
            markup += "<span class=\"output_text_selection\">";
            markup += escape_html(row.text.substr(local_start, local_end - local_start));
            markup += "</span>";
        }
        markup += escape_html(row.text.substr(local_end));
        markup += "</div>";
    }

    if (auto* output = doc->GetElementById("output_list")) {
        const float scroll_top = output->GetScrollTop();
        const bool follow_tail = shell.output_follows_tail();

        if (auto* lines = doc->GetElementById("output_list_lines")) {
            lines->SetInnerRML(markup);
        }
        if (!follow_tail) {
            output->SetScrollTop(scroll_top);
        }
        state.output_scroll_after_layout = follow_tail
            ? OutputScrollAfterLayout::follow_tail
            : OutputScrollAfterLayout::observe;
    }

    const char* ids[] = {"output_info", "output_warn", "output_error", "output_script"};
    const char* values[] = {"info", "warn", "error", "script"};
    for (size_t i = 0; i < 4; ++i) {
        if (auto* btn = doc->GetElementById(ids[i])) {
            btn->SetClass("active", shell.output_channel_visible(values[i]));
        }
    }
}

namespace {

std::string format_command_candidates(const std::vector<nw::toolset::CommandSpec>& candidates)
{
    constexpr size_t max_listed = 8;
    std::string line = "Matches:";
    const size_t count = std::min(candidates.size(), max_listed);
    for (size_t i = 0; i < count; ++i) {
        line += (i == 0) ? " " : ", ";
        line += candidates[i].id;
    }
    if (candidates.size() > max_listed) {
        line += ", ...";
    }
    return line;
}

} // namespace

bool complete_terminal_command(Rml::ElementDocument* doc, ShellController& shell, const ToolsetBackend& backend)
{
    if (!doc) {
        return false;
    }

    const std::string line = get_input_value(doc, "terminal_input");
    size_t cursor_byte_position = 0;
    if (!get_input_cursor_byte_position(doc, "terminal_input", line, cursor_byte_position)) {
        return false;
    }

    const auto completion = backend.complete_console_command(line, cursor_byte_position);
    if (completion.completed) {
        set_input_value_and_cursor(doc, "terminal_input", completion.replacement, completion.cursor_byte_position);
    }
    if (completion.ambiguous && !completion.candidates.empty()) {
        shell.append_terminal("info", format_command_candidates(completion.candidates));
    }
    return completion.completed || !completion.candidates.empty();
}

std::optional<ShellUiClick> capture_shell_ui_click(Rml::Element* hit)
{
    if (auto* action = find_ancestor_with_class(hit,
            "project_new_resource_action")) {
        return ShellUiClick{ShellUiClickKind::new_resource_action,
            action->GetAttribute<Rml::String>("data-index", "")};
    }
    if (find_ancestor_with_id(hit, "project_new_resource")) {
        return ShellUiClick{ShellUiClickKind::new_resource, {}};
    }
    if (auto* dock = find_ancestor_with_class(hit, "dock_tab")) {
        return ShellUiClick{ShellUiClickKind::dock, dock->GetAttribute<Rml::String>("data-widget", "")};
    }
    auto* output = find_ancestor_with_class(hit, "output_toggle");
    if (!output) { return std::nullopt; }
    ShellUiClick click;
    const auto& id = output->GetId();
    if (id == "output_info") {
        click.value = "info";
    } else if (id == "output_warn") {
        click.value = "warn";
    } else if (id == "output_error") {
        click.value = "error";
    } else if (id == "output_script") {
        click.value = "script";
    }
    if (!click.value.empty()) { click.kind = ShellUiClickKind::output_channel; }
    return click;
}

std::optional<CommandInvocation> take_shell_ui_click_command(ShellUiClick& click)
{
    const auto kind = std::exchange(click.kind, ShellUiClickKind::none);
    if (click.value.empty()) { return std::nullopt; }
    CommandInvocation command;
    if (kind == ShellUiClickKind::dock) {
        command.command_id = "rollnw.client.dock.activate";
        command.args.push_back(CommandArg::positional_string("bottom"));
    } else if (kind == ShellUiClickKind::output_channel) {
        command.command_id = "rollnw.client.output.channel";
    } else {
        return std::nullopt;
    }
    command.args.push_back(CommandArg::positional_string(std::move(click.value)));
    return command;
}

bool open_project_new_resource_menu(Rml::ElementDocument* doc,
    ShellViewState& state, const CommandPrompt& prompt)
{
    auto* menu = doc ? doc->GetElementById("project_new_resource_menu")
                     : nullptr;
    auto* button = doc ? doc->GetElementById("project_new_resource")
                       : nullptr;
    if (!menu || !button || !prompt.action_list) { return false; }

    std::vector<CommandPromptAction> actions;
    actions.reserve(prompt.actions.size());
    for (const auto& action : prompt.actions) {
        if (action.id != "cancel" && !action.command_id.empty()) {
            actions.push_back(action);
        }
    }
    if (actions.empty()) { return false; }

    std::string markup;
    for (size_t index = 0; index < actions.size(); ++index) {
        markup += "<button type=\"button\" class=\"project_new_resource_action\" data-index=\"";
        markup += std::to_string(index);
        markup += "\">";
        markup += escape_html(actions[index].label);
        markup += "</button>";
    }
    state.new_resource_actions = std::move(actions);
    menu->SetInnerRML(markup);
    menu->SetClass("active", true);
    button->SetClass("active", true);
    if (auto* first = menu->GetFirstChild()) { first->Focus(); }
    return true;
}

bool close_project_new_resource_menu(Rml::ElementDocument* doc,
    ShellViewState& state)
{
    if (state.new_resource_actions.empty()) { return false; }
    state.new_resource_actions.clear();
    if (auto* menu = doc ? doc->GetElementById("project_new_resource_menu")
                         : nullptr) {
        menu->SetClass("active", false);
        menu->SetInnerRML("");
    }
    if (auto* button = doc ? doc->GetElementById("project_new_resource")
                           : nullptr) {
        button->SetClass("active", false);
    }
    return true;
}

bool project_new_resource_menu_contains(Rml::Element* hit)
{
    return find_ancestor_with_id(hit, "project_new_resource")
        || find_ancestor_with_id(hit, "project_new_resource_menu");
}

std::optional<CommandPromptAction> take_project_new_resource_action(
    ShellUiClick& click, const ShellViewState& state)
{
    const auto kind = std::exchange(click.kind, ShellUiClickKind::none);
    if (kind != ShellUiClickKind::new_resource_action
        || state.new_resource_actions.empty()) {
        return std::nullopt;
    }
    const auto index = parse_size(click.value);
    if (!index || *index >= state.new_resource_actions.size()) {
        return std::nullopt;
    }
    return state.new_resource_actions[*index];
}

ShellOutputKeyResult handle_shell_output_key(const SDL_KeyboardEvent& key,
    Rml::Context* context, ShellViewState& state, ShellController& shell)
{
    if (key.repeat || !focused_element_has_id(context, "output_list")
        || !(key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) || (key.mod & SDL_KMOD_ALT)) { return {}; }
    if (key.key == SDLK_A) {
        state.output_selection.anchor = 0;
        state.output_selection.focus = state.output_selection.text.size();
        shell.output_dirty = true;
        return {.handled = true};
    }
    if (key.key != SDLK_C) { return {}; }
    const auto [start, end] = state.output_selection.range();
    const auto first = std::min(start, state.output_selection.text.size());
    const auto last = std::min(end, state.output_selection.text.size());
    ShellOutputKeyResult result{.handled = true};
    if (first < last) { result.clipboard = state.output_selection.text.substr(first, last - first); }
    return result;
}

} // namespace nw::toolset
