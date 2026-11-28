#include "rml_managed_list.hpp"

#include "virtual_combobox.hpp"

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementUtilities.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string_view>

namespace nw::toolset {
namespace {

std::string escape_markup(std::string_view input)
{
    std::string output;
    output.reserve(input.size());
    for (const char ch : input) {
        switch (ch) {
        case '&':
            output += "&amp;";
            break;
        case '<':
            output += "&lt;";
            break;
        case '>':
            output += "&gt;";
            break;
        case '"':
            output += "&quot;";
            break;
        case '\'':
            output += "&#39;";
            break;
        default:
            output += ch;
            break;
        }
    }
    return output;
}

std::optional<int> parse_int(std::string_view value)
{
    int result = 0;
    const auto [end, error] = std::from_chars(
        value.data(), value.data() + value.size(), result);
    if (error != std::errc{} || end != value.data() + value.size()) {
        return std::nullopt;
    }
    return result;
}

Rml::Element* ancestor_with_class(Rml::Element* element, std::string_view class_name)
{
    const Rml::String cls{class_name};
    for (auto* cursor = element; cursor; cursor = cursor->GetParentNode()) {
        if (cursor->IsClassSet(cls)) {
            return cursor;
        }
    }
    return nullptr;
}

Rml::Element* find_managed_list(
    Rml::ElementDocument* document, std::string_view list_id)
{
    if (!document || list_id.empty()) {
        return nullptr;
    }
    Rml::ElementList lists;
    document->GetElementsByClassName(lists, "managed_list_rows");
    const auto found = std::ranges::find_if(lists,
        [&](const Rml::Element* list) {
            return list->GetAttribute<Rml::String>("data-list-id", "")
                == list_id;
        });
    return found == lists.end() ? nullptr : *found;
}

void clear_reorder_classes(Rml::Element* list)
{
    if (!list) {
        return;
    }
    Rml::ElementList rows;
    list->GetElementsByClassName(rows, "managed_list_row");
    for (auto* row : rows) {
        row->SetClass("reorder_source", false);
        row->SetClass("reorder_before", false);
        row->SetClass("reorder_after", false);
    }
}

std::optional<int> row_index(
    Rml::Element* element, std::string_view list_id, int item_count)
{
    auto* list = ancestor_with_class(element, "managed_list_rows");
    auto* row = ancestor_with_class(element, "managed_list_row");
    if (!list || !row || item_count <= 0
        || list->GetAttribute<Rml::String>("data-list-id", "") != list_id
        || row->GetAttribute<Rml::String>("data-list-id", "") != list_id) {
        return std::nullopt;
    }
    const auto index = parse_int(
        row->GetAttribute<Rml::String>("data-index", ""));
    if (!index || *index < 0 || *index >= item_count) {
        return std::nullopt;
    }
    return index;
}

std::optional<int> insertion_index(
    Rml::Element* list,
    std::string_view list_id,
    float pointer_y,
    int item_count)
{
    if (!list || item_count <= 0 || !std::isfinite(pointer_y)
        || list->GetAttribute<Rml::String>("data-list-id", "") != list_id) {
        return std::nullopt;
    }

    Rml::ElementList rows;
    list->GetElementsByClassName(rows, "managed_list_row");
    int last_index = -1;
    for (auto* row : rows) {
        const auto index = parse_int(
            row->GetAttribute<Rml::String>("data-index", ""));
        if (!index || *index < 0 || *index >= item_count) {
            continue;
        }
        const float midpoint = row->GetAbsoluteTop()
            + 0.5f * row->GetOffsetHeight();
        if (pointer_y < midpoint) {
            return index;
        }
        last_index = *index;
    }
    return last_index >= 0
        ? std::optional<int>{std::min(item_count, last_index + 1)}
        : std::nullopt;
}

void set_reorder_classes(Rml::Element* list,
    int source_index,
    int insertion_index,
    int item_count)
{
    clear_reorder_classes(list);
    if (!list || source_index < 0 || source_index >= item_count) {
        return;
    }

    Rml::ElementList rows;
    list->GetElementsByClassName(rows, "managed_list_row");
    for (auto* row : rows) {
        const auto index = parse_int(
            row->GetAttribute<Rml::String>("data-index", ""));
        if (!index) {
            continue;
        }
        row->SetClass("reorder_source", *index == source_index);
        if (insertion_index >= 0 && insertion_index < item_count
            && *index == insertion_index) {
            row->SetClass("reorder_before", true);
        } else if (insertion_index == item_count
            && *index == item_count - 1) {
            row->SetClass("reorder_after", true);
        }
    }
}

bool update_reorder_target(ManagedListReorderState& state,
    Rml::Element* list,
    float pointer_x,
    float pointer_y,
    bool pointer_inside,
    float threshold)
{
    if (!state.active() || !list || !std::isfinite(pointer_x)
        || !std::isfinite(pointer_y) || !std::isfinite(threshold)
        || threshold < 0.0f) {
        return false;
    }
    if (!state.dragging
        && (std::abs(pointer_x - state.start_x) >= threshold
            || std::abs(pointer_y - state.start_y) >= threshold)) {
        state.dragging = true;
    }
    if (!state.dragging) {
        return true;
    }

    state.insertion_index = -1;
    if (pointer_inside) {
        if (const auto insertion = insertion_index(
                list, state.list_id, pointer_y, state.item_count)) {
            state.insertion_index = *insertion;
        }
    }
    const auto destination = managed_list_reorder_destination(state);
    set_reorder_classes(list, state.source_index,
        destination ? state.insertion_index : -1, state.item_count);
    return true;
}

bool auto_scroll_reorder(Rml::Element* list,
    float pointer_y,
    float edge,
    float step)
{
    if (!list || !std::isfinite(pointer_y) || !std::isfinite(edge)
        || !std::isfinite(step) || edge <= 0.0f || step <= 0.0f) {
        return false;
    }

    const float top = list->GetAbsoluteTop();
    const float height = list->GetClientHeight();
    const float scroll_height = list->GetScrollHeight();
    if (!std::isfinite(top) || !std::isfinite(height)
        || !std::isfinite(scroll_height) || height <= 0.0f
        || scroll_height <= height || pointer_y < top
        || pointer_y > top + height) {
        return false;
    }

    const float scroll_edge = std::min(edge, 0.5f * height);
    const float raw_scroll = list->GetScrollTop();
    if (!std::isfinite(raw_scroll)) {
        return false;
    }
    const float current = std::clamp(
        raw_scroll, 0.0f, scroll_height - height);
    float next = current;
    if (pointer_y < top + scroll_edge) {
        next -= step;
    } else if (pointer_y > top + height - scroll_edge) {
        next += step;
    }
    next = std::clamp(next, 0.0f, scroll_height - height);
    if (next == current) {
        return false;
    }
    list->SetScrollTop(next);
    return true;
}

void append_spacer(std::string& markup, int height)
{
    if (height <= 0) {
        return;
    }
    markup += "<div class=\"managed_list_spacer\" style=\"height:";
    markup += std::to_string(height);
    markup += "dp\"></div>";
}

std::string column_width(int columns)
{
    const int hundredths = 10'000 / columns;
    std::string result = std::to_string(hundredths / 100);
    const int fraction = hundredths % 100;
    if (fraction != 0) {
        result += '.';
        if (fraction < 10) {
            result += '0';
        }
        result += std::to_string(fraction);
    }
    return result;
}

void append_item(std::string& markup,
    std::string_view list_id,
    const UiListWindow& window,
    int index,
    std::string_view extra_class,
    std::string_view style,
    int checkbox_cell)
{
    const auto& item = window.items[static_cast<size_t>(index)];
    markup += "<div class=\"managed_list_row";
    if (!extra_class.empty()) {
        markup += ' ';
        markup += extra_class;
    }
    if (index == window.selected_index) {
        markup += " selected";
    }
    markup += "\"";
    if (!style.empty()) {
        markup += " style=\"";
        markup += style;
        markup += "\"";
    }
    markup += " data-list-id=\"";
    markup += escape_markup(list_id);
    markup += "\" data-index=\"";
    markup += std::to_string(index);
    markup += "\" data-key=\"";
    markup += escape_markup(item.key);
    if (window.external) {
        markup += "\" data-list-generation=\"";
        markup += std::to_string(window.generation);
        markup += "\" data-list-publication=\"";
        markup += std::to_string(window.publication);
    }
    markup += "\">";
    if (!item.icon_source.empty()) {
        markup += "<img class=\"managed_list_icon\" src=\"";
        markup += escape_markup(item.icon_source);
        markup += "\" />";
    }
    for (int cell = 0; cell < item.cell_count; ++cell) {
        const bool enabled = (item.enabled_mask & (1u << cell)) != 0;
        markup += "<span class=\"managed_list_cell cell_";
        markup += std::to_string(cell);
        if (!enabled) {
            markup += " disabled";
        }
        if (index == window.selected_index && cell == window.selected_cell) {
            markup += " selected";
        }
        markup += "\" data-list-id=\"";
        markup += escape_markup(list_id);
        markup += "\" data-index=\"";
        markup += std::to_string(index);
        markup += "\" data-cell=\"";
        markup += std::to_string(cell);
        markup += "\">";
        const auto& value = item.cells[static_cast<size_t>(cell)];
        if (enabled && cell == checkbox_cell && (value == "0" || value == "1")) {
            markup += "<span class=\"managed_list_checkbox\" data-current=\"";
            markup += value;
            markup += "\"><span class=\"managed_list_checkbox_box";
            if (value == "1") { markup += " checked"; }
            markup += "\">";
            if (value == "1") { markup += "&#10003;"; }
            markup += "</span></span>";
        } else {
            markup += escape_markup(value);
        }
        markup += "</span>";
    }
    markup += "</div>";
}

std::string render_window(std::string_view list_id,
    const UiListWindow& window,
    std::string_view empty_text, int checkbox_cell)
{
    if (window.items.empty()) {
        std::string markup = "<div class=\"managed_list_empty\">";
        markup += escape_markup(window.external && !window.title.empty() ? window.title : empty_text);
        markup += "</div>";
        return markup;
    }

    std::string markup;
    const int visible_rows = window.range.end - window.range.start;
    const int visible_items = std::max(0, visible_rows) * window.columns;
    markup.reserve(128 + static_cast<size_t>(visible_items) * 320);
    append_spacer(markup, window.range.top_spacer_px);
    if (window.columns == 1) {
        for (int index = window.range.start; index < window.range.end; ++index) {
            append_item(markup, list_id, window, index, {}, {}, checkbox_cell);
        }
    } else {
        const std::string item_style = "width:" + column_width(window.columns)
            + "%;height:" + std::to_string(window.row_height) + "dp";
        for (int row = window.range.start; row < window.range.end; ++row) {
            markup += "<div class=\"managed_list_grid_row\" style=\"height:";
            markup += std::to_string(window.row_height);
            markup += "dp\">";
            const int first = row * window.columns;
            const int end = std::min(
                first + window.columns, static_cast<int>(window.items.size()));
            for (int index = first; index < end; ++index) {
                append_item(markup, list_id, window, index,
                    "managed_list_grid_item", item_style, checkbox_cell);
            }
            markup += "</div>";
        }
    }
    append_spacer(markup, window.range.bottom_spacer_px);
    return markup;
}

int scroll_top_for_selected(const UiListWindow& window,
    int viewport_height,
    int current_scroll_top)
{
    if (window.selected_index < 0 || window.columns <= 0) {
        return current_scroll_top;
    }

    VirtualListController controller;
    controller.set_row_height(window.row_height);
    controller.set_total_rows(static_cast<int>(
        (window.items.size() + static_cast<size_t>(window.columns) - 1)
        / static_cast<size_t>(window.columns)));
    controller.set_viewport_height(viewport_height);
    controller.set_scroll_top(current_scroll_top);
    return controller.scroll_top_for_index(
        window.selected_index / window.columns);
}

void update_list_metadata(Rml::ElementDocument* document,
    std::string_view list_id,
    const UiListWindow& window)
{
    Rml::ElementList elements;
    document->GetElementsByClassName(elements, "managed_list_count");
    for (auto* element : elements) {
        if (element->GetAttribute<Rml::String>("data-list-id", "") == list_id) {
            element->SetInnerRML(std::to_string(window.items.size()));
        }
    }

    elements.clear();
    document->GetElementsByClassName(elements, "managed_list_title");
    for (auto* element : elements) {
        if (element->GetAttribute<Rml::String>("data-list-id", "") == list_id) {
            element->SetInnerRML(escape_markup(window.title));
        }
    }

    elements.clear();
    document->GetElementsByClassName(elements, "managed_list_panel");
    for (auto* element : elements) {
        if (element->GetAttribute<Rml::String>("data-list-id", "") == list_id) {
            element->SetClass("active", window.visible);
        }
    }
}

} // namespace

bool position_managed_list_popups(Rml::ElementDocument* document)
{
    // RmlUi owns the document tree and exposes synchronous traversal only as
    // non-owning Element pointers. An index table would duplicate that tree
    // and still require pointer lookup, so this pass keeps the pointers only
    // for the duration of one document update.
    if (!document) {
        return false;
    }

    Rml::ElementList popups;
    document->GetElementsByClassName(popups, "managed_list_popup");
    if (popups.empty()) {
        return false;
    }

    Rml::ElementList rows;
    document->GetElementsByClassName(rows, "managed_list_row");
    bool changed = false;
    for (auto* popup : popups) {
        if (!popup->IsClassSet("active")) {
            continue;
        }

        const std::string anchor_list_id = popup->GetAttribute<Rml::String>(
            "data-anchor-list-id", "");
        const std::string anchor_element_class
            = popup->GetAttribute<Rml::String>(
                "data-anchor-element-class", "");
        const std::string bounds_id = popup->GetAttribute<Rml::String>(
            "data-popup-bounds-id", "");
        const auto popup_height = parse_int(popup->GetAttribute<Rml::String>(
            "data-popup-height", ""));
        const auto anchor_cell = parse_int(popup->GetAttribute<Rml::String>(
            "data-anchor-cell", "-1"));
        if ((anchor_list_id.empty() && anchor_element_class.empty())
            || bounds_id.empty() || !popup_height
            || *popup_height <= 0 || !anchor_cell || *anchor_cell < -1) {
            continue;
        }

        Rml::Element* anchor = nullptr;
        if (!anchor_element_class.empty()) {
            Rml::ElementList anchors;
            document->GetElementsByClassName(
                anchors, anchor_element_class);
            const auto visible = std::ranges::find_if(
                anchors, [](const Rml::Element* element) {
                    return element->IsVisible(true);
                });
            if (visible != anchors.end()) {
                anchor = *visible;
            }
        } else {
            for (auto* row : rows) {
                if (row->IsClassSet("selected")
                    && row->GetAttribute<Rml::String>(
                           "data-list-id", "")
                        == anchor_list_id) {
                    anchor = row;
                    break;
                }
            }
        }
        if (!anchor) {
            continue;
        }
        if (*anchor_cell >= 0) {
            Rml::ElementList cells;
            const std::string cell_class = "cell_" + std::to_string(*anchor_cell);
            anchor->GetElementsByClassName(cells, cell_class);
            if (cells.empty()) {
                continue;
            }
            anchor = cells.front();
        }

        auto* bounds = document->GetElementById(bounds_id);
        if (!bounds) {
            continue;
        }
        const VirtualComboBoxRect anchor_rect{
            .x = static_cast<int>(std::lround(
                anchor->GetAbsoluteLeft() - bounds->GetAbsoluteLeft())),
            .y = static_cast<int>(std::lround(
                anchor->GetAbsoluteTop() - bounds->GetAbsoluteTop())),
            .width = static_cast<int>(std::lround(anchor->GetOffsetWidth())),
            .height = static_cast<int>(std::lround(anchor->GetOffsetHeight())),
        };
        const VirtualComboBoxRect bounds_rect{
            .width = static_cast<int>(std::lround(std::max(
                bounds->GetClientWidth(), bounds->GetOffsetWidth()))),
            .height = static_cast<int>(std::lround(std::max(
                bounds->GetClientHeight(), bounds->GetOffsetHeight()))),
        };
        const auto placement = place_virtual_combobox_popup(
            anchor_rect, bounds_rect, static_cast<int>(std::lround(static_cast<float>(*popup_height) * Rml::ElementUtilities::GetDensityIndependentPixelRatio(popup))));
        if (placement.width <= 0 || placement.height <= 0) {
            continue;
        }

        const std::string signature = std::to_string(placement.left) + ":"
            + std::to_string(placement.top) + ":"
            + std::to_string(placement.width) + ":"
            + std::to_string(placement.height);
        if (popup->GetAttribute<Rml::String>("data-popup-placement", "")
            == signature) {
            continue;
        }
        popup->SetProperty("left", std::to_string(placement.left) + "px");
        popup->SetProperty("top", std::to_string(placement.top) + "px");
        popup->SetProperty("width", std::to_string(placement.width) + "px");
        popup->SetProperty("height", std::to_string(placement.height) + "px");
        popup->SetAttribute("data-popup-placement", signature);
        changed = true;
    }
    return changed;
}

std::string render_managed_list_window(std::string_view list_id,
    const UiListWindow& window,
    std::string_view empty_text, int checkbox_cell)
{
    return render_window(list_id, window, empty_text, checkbox_cell);
}

bool sync_managed_lists(Rml::ElementDocument* document,
    VirtualListHost& host,
    ManagedListRenderState& render_state,
    bool force)
{
    if (!document) {
        return false;
    }

    if (render_state.host_generation != host.generation()) {
        render_state.lists.clear();
        render_state.host_generation = host.generation();
        force = true;
    }

    Rml::ElementList row_elements;
    document->GetElementsByClassName(row_elements, "managed_list_rows");
    bool changed = false;
    for (auto* element : row_elements) {
        const std::string list_id = element->GetAttribute<Rml::String>("data-list-id", "");
        if (list_id.empty()) {
            continue;
        }
        const int viewport_height = std::max(1,
            static_cast<int>(std::lround(std::max(
                                             element->GetClientHeight(), element->GetOffsetHeight())
                / Rml::ElementUtilities::GetDensityIndependentPixelRatio(element))));
        const int observed_scroll_top = std::max(0,
            static_cast<int>(std::lround(element->GetScrollTop() / Rml::ElementUtilities::GetDensityIndependentPixelRatio(element))));
        auto& record = render_state.lists[list_id];
        int scroll_top = observed_scroll_top;
        if (record.requested_scroll_top >= 0) {
            if (record.requested_scroll_top == observed_scroll_top) {
                record.requested_scroll_top = -1;
            } else {
                scroll_top = record.requested_scroll_top;
            }
        }
        auto window = host.window(list_id, viewport_height, scroll_top);
        if (!window) {
            if (element->IsClassSet("reorderable")) {
                element->SetClass("reorderable", false);
                changed = true;
            }
            continue;
        }
        const bool reorderable = host.reorder_snapshot(list_id).has_value();
        if (element->IsClassSet("reorderable") != reorderable) {
            element->SetClass("reorderable", reorderable);
            changed = true;
        }

        const bool source_or_selection_changed = force || !record.rendered
            || record.revision != window->revision;
        if (source_or_selection_changed
            && element->GetAttribute<Rml::String>(
                   "data-scroll-selected", "false")
                == "true") {
            const int selected_scroll_top = scroll_top_for_selected(
                *window, viewport_height, scroll_top);
            if (selected_scroll_top != scroll_top) {
                scroll_top = selected_scroll_top;
                window = host.window(
                    list_id, viewport_height, scroll_top);
                if (!window) {
                    continue;
                }
            }
        }
        const bool request_scroll = scroll_top != observed_scroll_top;
        const int row_count = static_cast<int>(window->items.size());
        const bool replace = force || !record.rendered
            || record.revision != window->revision
            || record.row_count != row_count
            || record.range.start != window->range.start
            || record.range.end != window->range.end;
        if (replace) {
            const std::string empty_text = element->GetAttribute<Rml::String>(
                "data-empty-text", "No rows.");
            element->SetInnerRML(
                render_managed_list_window(list_id, *window, empty_text,
                    element->GetAttribute<int>("data-checkbox-cell", -1)));
            element->SetScrollTop(static_cast<float>(scroll_top) * Rml::ElementUtilities::GetDensityIndependentPixelRatio(element));
            record.range = window->range;
            record.revision = window->revision;
            record.row_count = row_count;
            record.rendered = true;
            update_list_metadata(document, list_id, *window);
            changed = true;
        }
        if (request_scroll) {
            if (!replace) {
                element->SetScrollTop(static_cast<float>(scroll_top) * Rml::ElementUtilities::GetDensityIndependentPixelRatio(element));
                record.requested_scroll_top = -1;
            } else {
                record.requested_scroll_top = scroll_top;
            }
            changed = true;
        }
    }
    return position_managed_list_popups(document) || changed;
}

bool combobox_contains_element(Rml::Element* element)
{
    return ancestor_with_class(element, "combobox_field")
        || combobox_popup_contains_element(element);
}

bool combobox_popup_contains_element(Rml::Element* element)
{
    return ancestor_with_class(element, "combobox_popup");
}

bool activate_managed_list_element(Rml::Element* element, VirtualListHost& host)
{
    auto* list = ancestor_with_class(element, "managed_list_rows");
    auto* cell = ancestor_with_class(element, "managed_list_cell");
    auto* row = ancestor_with_class(element, "managed_list_row");
    if (!list || !row) {
        return false;
    }

    const std::string list_id = row->GetAttribute<Rml::String>("data-list-id", "");
    const auto index = parse_int(row->GetAttribute<Rml::String>("data-index", ""));
    if (list_id.empty() || !index) {
        return false;
    }
    int cell_index = -1;
    if (cell) {
        const auto parsed_cell = parse_int(
            cell->GetAttribute<Rml::String>("data-cell", ""));
        if (!parsed_cell) {
            return false;
        }
        cell_index = *parsed_cell;
    }
    return host.push_activate(list_id, *index, cell_index);
}

std::optional<ManagedListFocusTarget> managed_list_focus_target(
    Rml::Element* element)
{
    auto* list = ancestor_with_class(element, "managed_list_rows");
    if (!list) {
        list = ancestor_with_class(element, "managed_list_cycle");
    }
    if (!list) {
        return std::nullopt;
    }

    const std::string element_id = list->GetAttribute<Rml::String>(
        "data-focus-after-activate", "");
    const auto cell = parse_int(list->GetAttribute<Rml::String>(
        "data-focus-cell", "-1"));
    if (element_id.empty() || !cell || *cell < -1) {
        return std::nullopt;
    }
    return ManagedListFocusTarget{
        .element_id = element_id,
        .cell = *cell,
    };
}

bool focus_managed_list_target(Rml::ElementDocument* document,
    const ManagedListFocusTarget& target)
{
    if (!document || target.element_id.empty() || target.cell < -1) {
        return false;
    }

    auto* focus = document->GetElementById(target.element_id);
    if (!focus) {
        return false;
    }
    if (target.cell >= 0) {
        Rml::ElementList rows;
        focus->GetElementsByClassName(rows, "managed_list_row");
        const auto selected = std::ranges::find_if(rows,
            [](const Rml::Element* row) {
                return row->IsClassSet("selected");
            });
        if (selected == rows.end()) {
            return false;
        }

        Rml::ElementList cells;
        const std::string cell_class = "cell_" + std::to_string(target.cell);
        (*selected)->GetElementsByClassName(cells, cell_class);
        if (cells.empty()) {
            return false;
        }
        focus = cells.front();
    }

    focus->SetAttribute("tabindex", "0");
    focus->Focus();
    return true;
}

bool begin_managed_list_reorder(ManagedListReorderState& state,
    Rml::Element* element,
    const VirtualListHost& host,
    float pointer_x,
    float pointer_y)
{
    auto* list = ancestor_with_class(element, "managed_list_rows");
    if (state.active() || !list || !std::isfinite(pointer_x)
        || !std::isfinite(pointer_y)) {
        return false;
    }
    const std::string list_id = list->GetAttribute<Rml::String>(
        "data-list-id", "");
    const auto snapshot = host.reorder_snapshot(list_id);
    if (!snapshot) {
        return false;
    }
    if (snapshot->publication) {
        const auto* row = ancestor_with_class(element, "managed_list_row");
        if (!row || row->GetAttribute<Rml::String>("data-list-generation", "") != std::to_string(snapshot->generation)
            || row->GetAttribute<Rml::String>("data-list-publication", "") != std::to_string(snapshot->publication)) {
            return false;
        }
    }
    const auto source = row_index(element, list_id, snapshot->item_count);
    if (!source) {
        return false;
    }
    state = ManagedListReorderState{
        .list_id = list_id,
        .item_count = snapshot->item_count,
        .source_index = *source,
        .insertion_index = *source,
        .revision = snapshot->revision,
        .generation = snapshot->generation,
        .publication = snapshot->publication,
        .start_x = pointer_x,
        .start_y = pointer_y,
    };
    return true;
}

bool update_managed_list_reorder(ManagedListReorderState& state,
    Rml::ElementDocument* document,
    VirtualListHost& host,
    ManagedListRenderState& render_state,
    float pointer_x,
    float pointer_y,
    float threshold,
    float scroll_edge,
    float scroll_step)
{
    if (!state.active()) {
        return false;
    }
    const auto snapshot = host.reorder_snapshot(state.list_id);
    auto* list = find_managed_list(document, state.list_id);
    if (!snapshot || snapshot->item_count != state.item_count
        || snapshot->revision != state.revision || snapshot->generation != state.generation
        || snapshot->publication != state.publication || !list
        || !list->IsVisible(true)) {
        clear_managed_list_reorder(state, document);
        return true;
    }

    const Rml::Vector2f point{pointer_x, pointer_y};
    bool pointer_inside = list->IsPointWithinElement(point);
    if (!update_reorder_target(state, list, pointer_x, pointer_y,
            pointer_inside, threshold)) {
        clear_managed_list_reorder(state, document);
        return true;
    }
    if (!state.dragging || !pointer_inside
        || !auto_scroll_reorder(list, pointer_y, scroll_edge, scroll_step)) {
        return true;
    }

    (void)sync_managed_lists(document, host, render_state, false);
    if (auto* context = document->GetContext()) {
        context->Update();
    }
    list = find_managed_list(document, state.list_id);
    if (!list || !list->IsVisible(true)) {
        clear_managed_list_reorder(state, document);
        return true;
    }
    pointer_inside = list->IsPointWithinElement(point);
    (void)update_reorder_target(state, list, pointer_x, pointer_y,
        pointer_inside, threshold);
    return true;
}

std::optional<int> managed_list_reorder_destination(
    const ManagedListReorderState& state) noexcept
{
    if (!state.active() || !state.dragging || state.item_count <= 1
        || state.source_index < 0 || state.source_index >= state.item_count
        || state.insertion_index < 0
        || state.insertion_index > state.item_count) {
        return std::nullopt;
    }
    const int destination = state.insertion_index > state.source_index
        ? state.insertion_index - 1
        : state.insertion_index;
    return destination == state.source_index
        ? std::nullopt
        : std::optional<int>{destination};
}

bool commit_managed_list_reorder(ManagedListReorderState& state,
    Rml::ElementDocument* document,
    VirtualListHost& host)
{
    const auto destination = managed_list_reorder_destination(state);
    const std::string list_id = state.list_id;
    const int source_index = state.source_index;
    const uint64_t revision = state.revision;
    clear_managed_list_reorder(state, document);
    return destination
        && host.push_reorder(
            list_id, source_index, *destination, revision);
}

void clear_managed_list_reorder(
    ManagedListReorderState& state, Rml::ElementDocument* document)
{
    auto* list = find_managed_list(document, state.list_id);
    clear_reorder_classes(list);
    state = {};
}

bool cycle_managed_list_element(
    Rml::Element* element, VirtualListHost& host, int delta)
{
    auto* list = ancestor_with_class(element, "managed_list_cycle");
    if (!list || delta == 0) {
        return false;
    }
    const std::string source_list_id = list->GetAttribute<Rml::String>(
        "data-list-id", "");
    const std::string list_id = list->GetAttribute<Rml::String>(
        "data-cycle-list-id", source_list_id);
    if (list_id.empty()) {
        return false;
    }

    const int viewport_height = std::max(1,
        static_cast<int>(std::lround(std::max(
                                         list->GetClientHeight(), list->GetOffsetHeight())
            / Rml::ElementUtilities::GetDensityIndependentPixelRatio(list))));
    const int scroll_top = std::max(0,
        static_cast<int>(std::lround(list->GetScrollTop() / Rml::ElementUtilities::GetDensityIndependentPixelRatio(list))));
    const auto next_scroll = host.move_and_activate(
        list_id, delta, viewport_height, scroll_top);
    if (!next_scroll) {
        return false;
    }
    if (list_id == source_list_id
        && list->IsClassSet("managed_list_rows")) {
        list->SetScrollTop(static_cast<float>(*next_scroll) * Rml::ElementUtilities::GetDensityIndependentPixelRatio(list));
    }
    return true;
}

} // namespace nw::toolset
