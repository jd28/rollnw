#include "ui_v1.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <limits>
#include <type_traits>
#include <utility>

namespace nw::toolset {

namespace {

constexpr int kMaxQueuedEvents = 512;
constexpr size_t kMaxListRows = std::numeric_limits<uint16_t>::max();
constexpr int kMaxRowHeight = 4096;
constexpr int kMaxOverscan = 1024;
constexpr int kMaxColumns = 16;
constexpr size_t kMaxRefreshCallbacks = 64;

constexpr size_t event_slot(UiListEventType type)
{
    return static_cast<size_t>(type);
}

bool valid_event_type(UiListEventType type)
{
    return event_slot(type) < ui_list_event_type_count;
}

int logical_row_count(size_t item_count, int columns)
{
    return static_cast<int>((item_count + static_cast<size_t>(columns) - 1)
        / static_cast<size_t>(columns));
}

int logical_row_for_index(int index, int columns)
{
    return index < 0 ? -1 : index / columns;
}

} // namespace

std::string_view UiListEvent::list_id() const noexcept
{
    switch (type) {
    case UiListEventType::scroll:
        return scroll.list_id;
    case UiListEventType::reorder:
        return reorder.list_id;
    default:
        return selection.list_id;
    }
}

void VirtualListHost::reset() noexcept
{
    lists_.clear();
    events_.clear();
    refresh_callbacks_.clear();
    last_publication_ = 0;
    generation_ = generation_ == std::numeric_limits<uint64_t>::max()
        ? 1
        : generation_ + 1;
}

bool VirtualListHost::contains(std::string_view list_id) const
{
    return lists_.contains(list_id);
}

bool VirtualListHost::externally_owned(std::string_view list_id) const
{
    return publication(list_id) != 0;
}

uint64_t VirtualListHost::publication(std::string_view list_id) const
{
    const auto* state = get_state(list_id);
    return state ? state->publication : 0;
}

bool VirtualListHost::create(std::string list_id, const UiListConfig& cfg)
{
    if (list_id.empty() || cfg.row_height <= 0 || cfg.row_height > kMaxRowHeight
        || cfg.overscan < 0 || cfg.overscan > kMaxOverscan
        || cfg.columns <= 0 || cfg.columns > kMaxColumns
        || lists_.contains(list_id)) {
        return false;
    }

    auto [it, inserted] = lists_.try_emplace(std::move(list_id));
    if (!inserted) {
        return false;
    }
    auto& state = it->second;
    state.config = cfg;
    state.controller.set_row_height(cfg.row_height);
    state.controller.set_overscan(cfg.overscan);
    return true;
}

bool VirtualListHost::destroy(std::string_view list_id)
{
    if (externally_owned(list_id)) { return false; }
    return lists_.erase(std::string(list_id)) > 0;
}

bool VirtualListHost::set_items(std::string_view list_id, std::vector<UiListItem> items)
{
    auto* state = get_state(list_id);
    std::string error;
    return state && !state->publication && replace_items(*state, std::move(items), error);
}

bool VirtualListHost::replace_items(ListState& state, std::vector<UiListItem> items, std::string& error)
{
    if (items.size() > kMaxListRows) {
        error = error_with_context(fmt::format("List has {} rows; maximum is {}", items.size(), kMaxListRows));
        return false;
    }
    std::unordered_map<std::string, int, StringHash, StringEq> keys;
    keys.reserve(items.size());
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        if (item.key.empty()) {
            error = error_with_context(fmt::format("List row {} has an empty key", i));
            return false;
        }
        if (item.cell_count == 0 || item.cell_count > item.cells.size()) {
            error = error_with_context(fmt::format("List row {} has {} cells; expected 1..{}", i, item.cell_count, item.cells.size()));
            return false;
        }
        const uint8_t valid_mask = static_cast<uint8_t>((1u << item.cell_count) - 1u);
        if ((item.enabled_mask & static_cast<uint8_t>(~valid_mask)) != 0) {
            error = error_with_context(fmt::format("List row {} enabled mask {} exceeds cell mask {}", i, item.enabled_mask, valid_mask));
            return false;
        }
        if (!keys.emplace(item.key, static_cast<int>(i)).second) {
            error = error_with_context(fmt::format("List row {} repeats key '{}'", i, item.key));
            return false;
        }
    }

    int next_selected = state.pending_reorder_selection;
    if (next_selected < 0
        || next_selected >= static_cast<int>(items.size())) {
        next_selected = -1;
    }
    if (next_selected < 0 && state.selected_index >= 0
        && state.selected_index < static_cast<int>(state.items.size())) {
        auto it = keys.find(state.items[static_cast<size_t>(state.selected_index)].key);
        if (it != keys.end()) {
            next_selected = it->second;
        }
    }

    state.items = std::move(items);
    state.key_to_index = std::move(keys);
    state.controller.set_total_rows(logical_row_count(state.items.size(), state.config.columns));
    state.pending_reorder_selection = -1;
    state.selected_index = next_selected;
    state.controller.set_selected(logical_row_for_index(next_selected, state.config.columns));
    if (next_selected < 0
        || state.selected_cell >= state.items[static_cast<size_t>(next_selected)].cell_count) {
        state.selected_cell = -1;
    }
    if (state.hovered_index >= static_cast<int>(state.items.size())) {
        state.hovered_index = -1;
    }
    ++state.revision;
    return true;
}

bool VirtualListHost::publish_lists(std::span<const UiListPublication> input, std::string& error)
{
    ERRARE("[ui/lists] publish external list count {}", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= 16, "External list batch exceeds 16 lists");
        require_with_context(input.empty() || last_publication_ != UINT64_MAX, "List publication counter exhausted; reset the host");
        struct Replacement {
            std::string id;
            ListState* target; // Call-scoped; no insertion/erasure occurs during publication.
            ListState next;
        };
        std::vector<Replacement> staged;
        staged.reserve(input.size());
        for (const auto& row : input) {
            ERRARE("[ui/lists] list '{}' rows {} title bytes {}", row.list_id, row.items.size(), row.title.size());
            auto* current = get_state(row.list_id);
            require_with_context(current, "External list must already be configured");
            require_with_context(std::ranges::none_of(staged, [&](const auto& other) { return other.id == row.list_id; }),
                "Repeated external list ID");
            require_with_context(row.items.size() <= kMaxListRows, "External list exceeds 65535 rows");
            auto& replacement = staged.emplace_back(Replacement{std::string{row.list_id}, current, {}});
            auto& next = replacement.next;
            next.config = current->config;
            next.controller = current->controller;
            next.callbacks = current->callbacks;
            next.revision = current->revision;
            next.visible = row.visible.value_or(current->visible);
            next.reorderable = row.reorderable;
            next.title = row.title;
            if (!replace_items(next, {row.items.begin(), row.items.end()}, error)) { return false; }
            next.publication = last_publication_ + 1;
            if (current->publication && current->selected_index >= 0) {
                const auto& key = current->items[static_cast<size_t>(current->selected_index)].key;
                const auto selected = next.key_to_index.find(key);
                if (selected != next.key_to_index.end()) {
                    next.selected_index = selected->second;
                    const auto& item = next.items[static_cast<size_t>(next.selected_index)];
                    const int cell = current->selected_cell;
                    if (cell >= 0 && cell < item.cell_count && (item.enabled_mask & (1u << cell))) {
                        next.selected_cell = cell;
                    }
                    next.controller.set_selected(logical_row_for_index(next.selected_index, next.config.columns));
                }
            }
        }
        // All potentially allocating copies/validation completed. Existing map
        // nodes remain stable and own the new rows before the next UI event.
        static_assert(std::is_nothrow_move_assignable_v<ListState>);
        for (auto& row : staged) {
            *row.target = std::move(row.next);
        }
        if (!staged.empty()) { ++last_publication_; }
        std::erase_if(events_, [&](const UiListEvent& event) {
            return std::ranges::any_of(staged, [&](const auto& row) { return row.id == event.list_id(); });
        });
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

void VirtualListHost::release_lists(std::span<const std::string_view> list_ids)
{
    for (const auto id : list_ids) {
        auto* state = get_state(id);
        if (!state || !state->publication) { continue; }
        std::erase_if(events_, [&](const UiListEvent& event) { return event.list_id() == id; });
        state->items.clear();
        state->key_to_index.clear();
        state->title.clear();
        state->hovered_index = state->selected_index = state->selected_cell = state->pending_reorder_selection = -1;
        state->controller.set_total_rows(0);
        state->publication = 0;
        state->reorderable = false;
        ++state->revision;
    }
}

bool VirtualListHost::set_selected(std::string_view list_id, const UiListSelection& selection, bool emit_event)
{
    auto* state = get_state(list_id);
    if (!state) {
        return false;
    }

    int resolved_index = -1;
    if (!selection.key.empty()) {
        auto it = state->key_to_index.find(selection.key);
        if (it == state->key_to_index.end()
            || (selection.index >= 0 && selection.index != it->second)) {
            return false;
        }
        resolved_index = it->second;
    } else if (selection.index >= 0 && selection.index < static_cast<int>(state->items.size())) {
        resolved_index = selection.index;
    } else if (selection.index >= 0 || selection.cell >= 0) {
        return false;
    }

    int resolved_cell = selection.cell;
    if (resolved_index >= 0 && resolved_cell >= 0) {
        const auto& item = state->items[static_cast<size_t>(resolved_index)];
        if (resolved_cell >= item.cell_count
            || (item.enabled_mask & (1u << resolved_cell)) == 0) {
            return false;
        }
    }

    state->selected_index = resolved_index;
    state->pending_reorder_selection = -1;
    state->controller.set_selected(
        logical_row_for_index(resolved_index, state->config.columns));
    state->selected_cell = resolved_index >= 0 ? resolved_cell : -1;
    ++state->revision;
    if (!state->publication && emit_event && resolved_index >= 0 && !state->callbacks[event_slot(UiListEventType::select)].empty()) {
        UiListEvent event;
        event.type = UiListEventType::select;
        event.selection = selection_from(
            std::string(list_id), *state, resolved_index, state->selected_cell);
        enqueue_ordered(std::move(event));
    }
    return true;
}

std::optional<UiListSelection> VirtualListHost::get_selected(std::string_view list_id) const
{
    const auto* state = get_state(list_id);
    if (!state) {
        return std::nullopt;
    }

    return selection_from(
        std::string(list_id), *state, state->selected_index, state->selected_cell);
}

bool VirtualListHost::set_visible(std::string_view list_id, bool visible)
{
    auto* state = get_state(list_id);
    if (!state || state->publication) {
        return false;
    }
    if (state->visible != visible) {
        state->visible = visible;
        ++state->revision;
    }
    return true;
}

bool VirtualListHost::set_title(std::string_view list_id, std::string title)
{
    auto* state = get_state(list_id);
    if (!state || state->publication) {
        return false;
    }
    if (state->title != title) {
        state->title = std::move(title);
        ++state->revision;
    }
    return true;
}

std::span<const UiListItem> VirtualListHost::rows(std::string_view list_id) const
{
    const auto* state = get_state(list_id);
    return state ? std::span<const UiListItem>{state->items} : std::span<const UiListItem>{};
}

std::optional<UiListWindow> VirtualListHost::window(
    std::string_view list_id, int viewport_height, int scroll_top)
{
    auto* state = get_state(list_id);
    if (!state) {
        return std::nullopt;
    }
    state->controller.set_viewport_height(viewport_height);
    state->controller.set_scroll_top(scroll_top);
    return UiListWindow{
        .items = state->items,
        .range = state->controller.compute_range(),
        .title = state->title,
        .revision = state->revision,
        .selected_index = state->selected_index,
        .selected_cell = state->selected_cell,
        .row_height = state->config.row_height,
        .columns = state->config.columns,
        .visible = state->visible,
        .external = state->publication != 0,
        .generation = generation_,
        .publication = state->publication,
    };
}

bool VirtualListHost::set_callback(std::string_view list_id, UiListEventType type, std::string function_name)
{
    auto* state = get_state(list_id);
    if (!state || state->publication || !valid_event_type(type)) {
        return false;
    }
    auto& callback = state->callbacks[event_slot(type)];
    if (callback != function_name) {
        callback = std::move(function_name);
        ++state->revision;
    }
    return true;
}

std::string VirtualListHost::callback(std::string_view list_id, UiListEventType type) const
{
    if (const auto* ptr = callback_ptr(list_id, type)) {
        return *ptr;
    }
    return {};
}

const std::string* VirtualListHost::callback_ptr(std::string_view list_id, UiListEventType type) const
{
    const auto* state = get_state(list_id);
    if (!state || state->publication || !valid_event_type(type)) {
        return nullptr;
    }
    const std::string& handler = state->callbacks[event_slot(type)];
    return handler.empty() ? nullptr : &handler;
}

bool VirtualListHost::push_hover(std::string_view list_id, int index)
{
    auto* state = get_state(list_id);
    if (!state) {
        return false;
    }
    state->hovered_index = (index >= 0 && index < static_cast<int>(state->items.size())) ? index : -1;

    if (!state->publication && !state->callbacks[event_slot(UiListEventType::hover)].empty()) {
        UiListEvent event;
        event.type = UiListEventType::hover;
        event.selection = selection_from(
            std::string(list_id), *state, state->hovered_index, -1);
        enqueue_coalesced(std::move(event));
    }
    return true;
}

bool VirtualListHost::push_activate(std::string_view list_id, int index, int cell)
{
    auto* state = get_state(list_id);
    if (!state || index < 0 || index >= static_cast<int>(state->items.size())) {
        return false;
    }
    const auto& item = state->items[static_cast<size_t>(index)];
    if (cell >= 0
        && (cell >= item.cell_count || (item.enabled_mask & (1u << cell)) == 0)) {
        return false;
    }

    state->selected_index = index;
    state->pending_reorder_selection = -1;
    state->controller.set_selected(
        logical_row_for_index(index, state->config.columns));
    state->selected_cell = cell;
    ++state->revision;
    if (state->publication) { return true; }
    if (!state->callbacks[event_slot(UiListEventType::select)].empty()) {
        UiListEvent select_event;
        select_event.type = UiListEventType::select;
        select_event.selection = selection_from(std::string(list_id), *state, index, cell);
        enqueue_ordered(std::move(select_event));
    }

    if (!state->callbacks[event_slot(UiListEventType::activate)].empty()) {
        UiListEvent activate_event;
        activate_event.type = UiListEventType::activate;
        activate_event.selection = selection_from(std::string(list_id), *state, index, cell);
        enqueue_ordered(std::move(activate_event));
    }
    return true;
}

std::optional<int> VirtualListHost::move_and_activate(std::string_view list_id,
    int delta,
    int viewport_height,
    int scroll_top)
{
    auto* state = get_state(list_id);
    if (!state || state->items.empty() || delta == 0 || viewport_height <= 0) {
        return std::nullopt;
    }

    state->controller.set_viewport_height(viewport_height);
    state->controller.set_scroll_top(scroll_top);
    const int base = state->selected_index < 0
        ? (delta > 0 ? -1 : static_cast<int>(state->items.size()))
        : state->selected_index;
    const int selected = std::clamp(
        base + delta, 0, static_cast<int>(state->items.size()) - 1);
    if (selected < 0) {
        return std::nullopt;
    }
    const int logical_row = logical_row_for_index(selected, state->config.columns);
    state->controller.set_selected(logical_row);
    state->controller.set_scroll_top(
        state->controller.scroll_top_for_index(logical_row));
    if (!push_activate(list_id, selected)) {
        return std::nullopt;
    }
    return state->controller.scroll_top();
}

bool VirtualListHost::register_refresh_callback(std::string qualified_function)
{
    if (qualified_function.empty() || refresh_callbacks_.size() >= kMaxRefreshCallbacks
        || std::ranges::find(refresh_callbacks_, qualified_function) != refresh_callbacks_.end()) {
        return false;
    }
    refresh_callbacks_.push_back(std::move(qualified_function));
    return true;
}

std::span<const std::string> VirtualListHost::refresh_callbacks() const noexcept
{
    return refresh_callbacks_;
}

bool VirtualListHost::push_scroll(std::string_view list_id, int top, int start, int end)
{
    auto* state = get_state(list_id);
    if (!state) {
        return false;
    }
    if (!state->publication && !state->callbacks[event_slot(UiListEventType::scroll)].empty()) {
        UiListEvent event;
        event.type = UiListEventType::scroll;
        event.scroll = UiListScroll{std::string(list_id), top, start, end};
        enqueue_coalesced(std::move(event));
    }
    return true;
}

std::optional<UiListReorderSnapshot> VirtualListHost::reorder_snapshot(
    std::string_view list_id) const
{
    const auto* state = get_state(list_id);
    if (!state || state->config.columns != 1 || state->items.size() < 2
        || (state->publication ? !state->reorderable : state->callbacks[event_slot(UiListEventType::reorder)].empty())) {
        return std::nullopt;
    }
    return UiListReorderSnapshot{
        .item_count = static_cast<int>(state->items.size()),
        .revision = state->revision,
        .generation = generation_,
        .publication = state->publication,
    };
}

bool VirtualListHost::push_reorder(std::string_view list_id,
    int source_index,
    int destination_index,
    uint64_t expected_revision)
{
    auto* state = get_state(list_id);
    if (!state || state->publication || state->revision != expected_revision
        || state->config.columns != 1
        || state->callbacks[event_slot(UiListEventType::reorder)].empty()
        || source_index < 0 || destination_index < 0
        || source_index >= static_cast<int>(state->items.size())
        || destination_index >= static_cast<int>(state->items.size())
        || source_index == destination_index) {
        return false;
    }

    state->selected_index = destination_index;
    state->selected_cell = -1;
    state->pending_reorder_selection = destination_index;
    state->controller.set_selected(destination_index);
    ++state->revision;

    UiListEvent event;
    event.type = UiListEventType::reorder;
    event.reorder = UiListReorder{
        .list_id = std::string{list_id},
        .source_index = source_index,
        .destination_index = destination_index,
    };
    enqueue_ordered(std::move(event));
    return true;
}

void VirtualListHost::drain_events(const std::function<void(const UiListEvent&)>& sink)
{
    if (!sink || events_.empty()) {
        return;
    }

    std::vector<UiListEvent> drained;
    drained.swap(events_);
    for (const auto& event : drained) {
        sink(event);
    }
}

VirtualListHost::ListState* VirtualListHost::get_state(std::string_view list_id)
{
    auto it = lists_.find(list_id);
    return it != lists_.end() ? &it->second : nullptr;
}

const VirtualListHost::ListState* VirtualListHost::get_state(std::string_view list_id) const
{
    auto it = lists_.find(list_id);
    return it != lists_.end() ? &it->second : nullptr;
}

UiListSelection VirtualListHost::selection_from(
    const std::string& list_id, const ListState& state, int index, int cell)
{
    UiListSelection out;
    out.list_id = list_id;
    out.index = index;
    out.cell = cell;
    if (index >= 0 && index < static_cast<int>(state.items.size())) {
        out.key = state.items[static_cast<size_t>(index)].key;
    }
    return out;
}

void VirtualListHost::enqueue_coalesced(UiListEvent event)
{
    for (auto& existing : events_) {
        if (existing.type == event.type
            && existing.list_id() == event.list_id()
            && (event.type == UiListEventType::hover || event.type == UiListEventType::scroll)) {
            existing = std::move(event);
            return;
        }
    }

    enqueue_ordered(std::move(event));
}

void VirtualListHost::enqueue_ordered(UiListEvent event)
{
    if (static_cast<int>(events_.size()) >= kMaxQueuedEvents) {
        events_.erase(events_.begin());
    }
    events_.push_back(std::move(event));
}

VirtualListHost& ui_v1_host()
{
    static VirtualListHost host;
    return host;
}

} // namespace nw::toolset
