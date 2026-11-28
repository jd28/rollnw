#include "../tools/ui/ui_v1.hpp"
#include "../tools/ui/virtual_combobox.hpp"
#include "../tools/ui/virtual_list.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace nw::toolset {
namespace {

class CountingListAdapter final : public VirtualListAdapter {
public:
    explicit CountingListAdapter(int row_count)
        : row_count_{row_count}
    {
    }

    [[nodiscard]] int size() const override { return row_count_; }

    [[nodiscard]] std::string render_row_inner(int i, bool) const override
    {
        return std::to_string(i);
    }

private:
    int row_count_ = 0;
};

size_t count_markup_rows(std::string_view markup)
{
    constexpr std::string_view row_prefix = "<div class=\"vl_row";
    size_t count = 0;
    size_t offset = 0;
    while ((offset = markup.find(row_prefix, offset)) != std::string_view::npos) {
        ++count;
        offset += row_prefix.size();
    }
    return count;
}

VirtualListController make_midpoint_controller(int row_count, int midpoint_row)
{
    VirtualListController controller;
    controller.set_row_height(30);
    controller.set_overscan(8);
    controller.set_total_rows(row_count);
    controller.set_viewport_height(300);
    controller.set_scroll_top(midpoint_row * 30);
    return controller;
}

} // namespace

TEST(ClientVirtualList, MaterializedRowsDependOnViewportNotSourceCount)
{
    auto small_controller = make_midpoint_controller(1'000, 500);
    auto large_controller = make_midpoint_controller(100'000, 50'000);
    const CountingListAdapter small_adapter{1'000};
    const CountingListAdapter large_adapter{100'000};

    const auto small_range = small_controller.compute_range();
    const auto large_range = large_controller.compute_range();
    ASSERT_EQ(small_range.end - small_range.start, 26);
    ASSERT_EQ(large_range.end - large_range.start, 26);

    const std::string small_markup = render_virtual_list(small_controller, small_adapter);
    const std::string large_markup = render_virtual_list(large_controller, large_adapter);
    EXPECT_EQ(count_markup_rows(small_markup), 26);
    EXPECT_EQ(count_markup_rows(large_markup), 26);
}

TEST(ClientVirtualList, ClampsInvalidCountsAndEndRange)
{
    VirtualListController controller;
    controller.set_total_rows(-1);
    controller.set_viewport_height(300);
    controller.set_scroll_top(300);

    EXPECT_EQ(controller.total_rows(), 0);
    EXPECT_EQ(controller.scroll_top(), 0);
    const auto empty_range = controller.compute_range();
    EXPECT_EQ(empty_range.start, 0);
    EXPECT_EQ(empty_range.end, 0);

    controller.set_overscan(-1);
    controller.set_total_rows(5);
    controller.set_viewport_height(61);
    controller.set_scroll_top(300);
    const auto end_range = controller.compute_range();
    EXPECT_EQ(end_range.start, 2);
    EXPECT_EQ(end_range.end, 5);
    EXPECT_EQ(end_range.top_spacer_px, 60);
    EXPECT_EQ(end_range.bottom_spacer_px, 0);
}

TEST(ClientVirtualListHost, ReplacesValidatedBatchesAtomically)
{
    VirtualListHost host;
    ASSERT_TRUE(host.create("items", {.row_height = 30, .overscan = 4}));
    ASSERT_TRUE(host.set_items("items", {
                                            {.key = "one", .cells = {"One", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                        }));
    const auto before = host.window("items", 300, 0);
    ASSERT_TRUE(before);
    ASSERT_EQ(before->items.size(), 1);

    EXPECT_FALSE(host.set_items("items", {
                                             {.key = "duplicate", .cells = {"First", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                             {.key = "duplicate", .cells = {"Second", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                         }));
    EXPECT_FALSE(host.set_items("items", {
                                             {.key = "bad-count", .cell_count = 0, .enabled_mask = 0},
                                         }));
    EXPECT_FALSE(host.set_items("items", {
                                             {.key = "bad-mask", .cells = {"Value", "", "", ""}, .cell_count = 1, .enabled_mask = 2},
                                         }));

    const auto after = host.window("items", 300, 0);
    ASSERT_TRUE(after);
    ASSERT_EQ(after->items.size(), 1);
    EXPECT_EQ(after->items.front().key, "one");
    EXPECT_EQ(after->revision, before->revision);
}

TEST(ClientVirtualListHost, RuntimeResetDropsRowsAndAllowsListRecreation)
{
    VirtualListHost host;
    ASSERT_TRUE(host.create("items", {.row_height = 30, .overscan = 4}));
    ASSERT_TRUE(host.set_items("items", {
                                            {.key = "old", .cells = {"Old", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                        }));
    ASSERT_TRUE(host.register_refresh_callback("old.refresh"));
    const uint64_t generation = host.generation();

    host.reset();

    EXPECT_NE(host.generation(), generation);
    EXPECT_FALSE(host.window("items", 300, 0));
    EXPECT_TRUE(host.refresh_callbacks().empty());
    ASSERT_TRUE(host.create("items", {.row_height = 34, .overscan = 6}));
    ASSERT_TRUE(host.set_items("items", {
                                            {.key = "new", .cells = {"New", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                        }));
    const auto recreated = host.window("items", 300, 0);
    ASSERT_TRUE(recreated);
    ASSERT_EQ(recreated->items.size(), 1);
    EXPECT_EQ(recreated->items.front().key, "new");
}

TEST(ClientVirtualListHost, MaterializesViewportWindowAtMaximumBatchScale)
{
    VirtualListHost host;
    ASSERT_TRUE(host.create("items", {.row_height = 30, .overscan = 8}));
    std::vector<UiListItem> items;
    items.reserve(65'535);
    for (int index = 0; index < 65'535; ++index) {
        items.push_back({
            .key = std::to_string(index),
            .cells = {std::to_string(index), "", "", ""},
            .cell_count = 1,
            .enabled_mask = 1,
        });
    }
    ASSERT_TRUE(host.set_items("items", std::move(items)));

    const auto window = host.window("items", 300, 30'000 * 30);
    ASSERT_TRUE(window);
    EXPECT_EQ(window->items.size(), 65'535);
    EXPECT_EQ(window->range.end - window->range.start, 26);
    EXPECT_EQ(window->range.start, 29'992);
    EXPECT_EQ(window->range.end, 30'018);
}

TEST(ClientVirtualListHost, VirtualizesFixedColumnGridAsLogicalRows)
{
    VirtualListHost host;
    ASSERT_TRUE(host.create("models", {
                                          .row_height = 96,
                                          .overscan = 1,
                                          .columns = 5,
                                      }));
    std::vector<UiListItem> items;
    items.reserve(100);
    for (int index = 0; index < 100; ++index) {
        items.push_back({
            .key = std::to_string(index),
            .cells = {std::to_string(index), "", "", ""},
            .cell_count = 1,
            .enabled_mask = 1,
        });
    }
    ASSERT_TRUE(host.set_items("models", std::move(items)));

    const auto window = host.window("models", 192, 10 * 96);
    ASSERT_TRUE(window);
    EXPECT_EQ(window->items.size(), 100);
    EXPECT_EQ(window->columns, 5);
    EXPECT_EQ(window->row_height, 96);
    EXPECT_EQ(window->range.start, 9);
    EXPECT_EQ(window->range.end, 13);
    EXPECT_EQ(window->range.top_spacer_px, 9 * 96);
    EXPECT_EQ(window->range.bottom_spacer_px, 7 * 96);

    ASSERT_TRUE(host.set_selected("models",
        {.list_id = "models", .key = "52", .index = 52, .cell = -1}, false));
    const auto next_scroll = host.move_and_activate("models", 1, 192, 0);
    ASSERT_TRUE(next_scroll);
    EXPECT_EQ(*next_scroll, 9 * 96);
    const auto selected = host.get_selected("models");
    ASSERT_TRUE(selected);
    EXPECT_EQ(selected->index, 53);
    EXPECT_EQ(selected->key, "53");
}

TEST(ClientVirtualListHost, RejectsInvalidFixedColumnConfigurations)
{
    VirtualListHost host;
    EXPECT_FALSE(host.create("zero", {
                                         .row_height = 96,
                                         .overscan = 1,
                                         .columns = 0,
                                     }));
    EXPECT_FALSE(host.create("too-many", {
                                             .row_height = 96,
                                             .overscan = 1,
                                             .columns = 17,
                                         }));
    EXPECT_TRUE(host.create("maximum", {
                                           .row_height = 96,
                                           .overscan = 1,
                                           .columns = 16,
                                       }));
}

TEST(ClientVirtualListHost, RejectsStaleSelectionsAndDisabledCells)
{
    VirtualListHost host;
    ASSERT_TRUE(host.create("items", {.row_height = 30, .overscan = 4}));
    ASSERT_TRUE(host.set_items("items", {
                                            {.key = "row", .cells = {"Name", "Disabled", "Enabled", ""}, .cell_count = 3, .enabled_mask = 5},
                                        }));
    ASSERT_TRUE(host.set_callback("items", UiListEventType::select, "on_select"));
    ASSERT_TRUE(host.set_callback("items", UiListEventType::activate, "on_activate"));

    EXPECT_FALSE(host.set_selected("items", {.list_id = "items", .key = "row", .index = 1, .cell = 0}));
    EXPECT_FALSE(host.push_activate("items", 0, 1));
    ASSERT_TRUE(host.push_activate("items", 0, 2));

    std::vector<UiListEvent> events;
    host.drain_events([&](const UiListEvent& event) { events.push_back(event); });
    ASSERT_EQ(events.size(), 2);
    EXPECT_EQ(events[0].type, UiListEventType::select);
    EXPECT_EQ(events[1].type, UiListEventType::activate);
    for (const auto& event : events) {
        EXPECT_EQ(event.selection.list_id, "items");
        EXPECT_EQ(event.selection.key, "row");
        EXPECT_EQ(event.selection.index, 0);
        EXPECT_EQ(event.selection.cell, 2);
    }
}

TEST(ClientVirtualListHost, QueuesRevisionCheckedSingleColumnReorders)
{
    VirtualListHost host;
    ASSERT_TRUE(host.create("items", {.row_height = 30, .overscan = 4}));
    ASSERT_TRUE(host.set_items("items", {
                                            {.key = "a", .cells = {"A", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                            {.key = "b", .cells = {"B", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                            {.key = "c", .cells = {"C", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                        }));
    EXPECT_FALSE(host.reorder_snapshot("items"));
    const auto invalid_event = static_cast<UiListEventType>(255);
    EXPECT_FALSE(host.set_callback("items", invalid_event, "invalid"));
    EXPECT_EQ(host.callback_ptr("items", invalid_event), nullptr);
    ASSERT_TRUE(host.set_callback(
        "items", UiListEventType::reorder, "on_reorder"));

    const auto stale = host.reorder_snapshot("items");
    ASSERT_TRUE(stale);
    ASSERT_TRUE(host.set_title("items", "Changed"));
    EXPECT_FALSE(host.push_reorder("items", 0, 2, stale->revision));

    const auto current = host.reorder_snapshot("items");
    ASSERT_TRUE(current);
    EXPECT_FALSE(host.push_reorder("items", -1, 2, current->revision));
    EXPECT_FALSE(host.push_reorder("items", 0, 3, current->revision));
    EXPECT_FALSE(host.push_reorder("items", 1, 1, current->revision));
    ASSERT_TRUE(host.push_reorder("items", 1, 2, current->revision));

    std::vector<UiListEvent> events;
    host.drain_events([&](const UiListEvent& event) {
        events.push_back(event);
    });
    ASSERT_EQ(events.size(), 1);
    EXPECT_EQ(events.front().type, UiListEventType::reorder);
    EXPECT_EQ(events.front().list_id(), "items");
    EXPECT_EQ(events.front().reorder.source_index, 1);
    EXPECT_EQ(events.front().reorder.destination_index, 2);
    ASSERT_NE(host.callback_ptr("items", events.front().type), nullptr);
    EXPECT_EQ(*host.callback_ptr("items", events.front().type), "on_reorder");

    ASSERT_TRUE(host.set_items("items", {
                                            {.key = "a", .cells = {"A", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                            {.key = "c", .cells = {"C", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                            {.key = "b", .cells = {"B", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                        }));
    const auto selected = host.get_selected("items");
    ASSERT_TRUE(selected);
    EXPECT_EQ(selected->index, 2);
    EXPECT_EQ(selected->key, "b");

    VirtualListHost grid_host;
    ASSERT_TRUE(grid_host.create("grid", {
                                             .row_height = 30,
                                             .overscan = 4,
                                             .columns = 2,
                                         }));
    ASSERT_TRUE(grid_host.set_items("grid", {
                                                {.key = "a", .cells = {"A", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                                {.key = "b", .cells = {"B", "", "", ""}, .cell_count = 1, .enabled_mask = 1},
                                            }));
    ASSERT_TRUE(grid_host.set_callback(
        "grid", UiListEventType::reorder, "on_reorder"));
    EXPECT_FALSE(grid_host.reorder_snapshot("grid"));
}

TEST(ClientVirtualListHost, PublishesTitleAndVisibilityByRevision)
{
    VirtualListHost host;
    ASSERT_TRUE(host.create("items", {.row_height = 30, .overscan = 4}));
    const auto initial = host.window("items", 300, 0);
    ASSERT_TRUE(initial);
    EXPECT_TRUE(initial->visible);
    EXPECT_TRUE(initial->title.empty());

    ASSERT_TRUE(host.set_title("items", "Subtype"));
    ASSERT_TRUE(host.set_visible("items", false));
    const auto changed = host.window("items", 300, 0);
    ASSERT_TRUE(changed);
    EXPECT_FALSE(changed->visible);
    EXPECT_EQ(changed->title, "Subtype");
    EXPECT_GT(changed->revision, initial->revision);
}

TEST(ClientVirtualListHost, CyclesActivatesAndScrollsOneManagedPath)
{
    VirtualListHost host;
    ASSERT_TRUE(host.create("items", {.row_height = 30, .overscan = 4}));
    std::vector<UiListItem> items;
    for (int index = 0; index < 20; ++index) {
        items.push_back({
            .key = std::to_string(index * 7),
            .cells = {std::to_string(index), "", "", ""},
            .cell_count = 1,
            .enabled_mask = 1,
        });
    }
    ASSERT_TRUE(host.set_items("items", std::move(items)));
    ASSERT_TRUE(host.set_callback("items", UiListEventType::select, "on_select"));
    ASSERT_TRUE(host.set_callback("items", UiListEventType::activate, "on_activate"));
    ASSERT_TRUE(host.set_selected("items",
        {.list_id = "items", .key = "70", .index = 10, .cell = -1}, false));

    const auto next_scroll = host.move_and_activate("items", 1, 90, 0);
    ASSERT_TRUE(next_scroll);
    EXPECT_EQ(*next_scroll, 270);
    const auto selected = host.get_selected("items");
    ASSERT_TRUE(selected);
    EXPECT_EQ(selected->index, 11);
    EXPECT_EQ(selected->key, "77");

    std::vector<UiListEvent> events;
    host.drain_events([&](const UiListEvent& event) { events.push_back(event); });
    ASSERT_EQ(events.size(), 2);
    EXPECT_EQ(events[0].type, UiListEventType::select);
    EXPECT_EQ(events[1].type, UiListEventType::activate);
    EXPECT_EQ(events[1].selection.key, "77");

    EXPECT_FALSE(host.move_and_activate("missing", 1, 90, 0));
    EXPECT_FALSE(host.move_and_activate("items", 0, 90, 0));
    EXPECT_FALSE(host.move_and_activate("items", 1, 0, 0));
}

TEST(ClientVirtualComboBox, OpensAtSelectedKeyAndMaterializesBoundedRows)
{
    std::vector<VirtualComboBoxItem> items;
    for (int32_t key = 0; key < 100; ++key) {
        items.push_back({key, std::to_string(key), {}});
    }

    VirtualComboBox combobox;
    ASSERT_TRUE(combobox.open(std::move(items), 80));
    EXPECT_EQ(combobox.selected_key(), 80);

    const auto first = combobox.update(300, 0, false);
    EXPECT_TRUE(first.replace_markup);
    EXPECT_TRUE(first.set_scroll);
    EXPECT_EQ(first.scroll_top, 2'130);
    EXPECT_LE(count_markup_rows(first.markup), 18);
    EXPECT_NE(first.markup.find("data-key=\"80\""), std::string::npos);
    EXPECT_NE(first.markup.find("combobox_option"), std::string::npos);
    EXPECT_NE(first.markup.find("combobox_option_value"),
        std::string::npos);

    const auto stable = combobox.update(300, first.scroll_top, false);
    EXPECT_FALSE(stable.replace_markup);
    EXPECT_FALSE(stable.set_scroll);

    EXPECT_EQ(combobox.move_selection(-1), 79);
    EXPECT_EQ(combobox.selected_key(), 79);
}

TEST(ClientVirtualComboBox, RejectsDuplicateKeysAndCloses)
{
    VirtualComboBox combobox;
    std::vector<VirtualComboBoxItem> items{
        {1, "First", {}},
        {1, "Duplicate", {}},
    };

    EXPECT_FALSE(combobox.open(std::move(items), 1));
    EXPECT_FALSE(combobox.is_active());
    EXPECT_EQ(combobox.size(), 0);
    EXPECT_FALSE(combobox.selected_key());
}

TEST(ClientVirtualComboBox, SelectsAndCyclesOnlyExistingSparseKeys)
{
    VirtualComboBox combobox;
    std::vector<VirtualComboBoxItem> items{
        {0, "None", {}},
        {7, "7", {}},
        {119, "119", {}},
    };

    ASSERT_TRUE(combobox.open(std::move(items), 7));
    ASSERT_TRUE(combobox.select_key(119));
    EXPECT_EQ(combobox.selected_key(), 119);
    EXPECT_FALSE(combobox.select_key(8));
    EXPECT_EQ(combobox.selected_key(), 119);

    EXPECT_EQ(combobox.move_selection(1), 2);
    EXPECT_EQ(combobox.selected_key(), 119);
    EXPECT_EQ(combobox.move_selection(-1), 1);
    EXPECT_EQ(combobox.selected_key(), 7);
    EXPECT_EQ(combobox.move_selection(-4), 0);
    EXPECT_EQ(combobox.selected_key(), 0);

    combobox.hide_popup();
    EXPECT_TRUE(combobox.is_active());
    EXPECT_FALSE(combobox.popup_visible());
    EXPECT_FALSE(combobox.update(300, 0, true).replace_markup);
    EXPECT_EQ(combobox.move_selection(1), 1);
    EXPECT_EQ(combobox.selected_key(), 7);

    ASSERT_TRUE(combobox.show_popup());
    EXPECT_TRUE(combobox.popup_visible());
    EXPECT_TRUE(combobox.update(300, 0, true).replace_markup);
    combobox.invalidate_popup_render();
    EXPECT_TRUE(combobox.update(300, 0, false).replace_markup);
}

TEST(ClientVirtualComboBox, PlacesPopupWithoutChangingHostLayout)
{
    VirtualComboBox combobox;
    const VirtualComboBoxRect bounds{0, 0, 440, 900};

    const auto below = combobox.place_popup({328, 120, 112, 30}, bounds);
    EXPECT_EQ(below, (VirtualComboBoxPopupPlacement{328, 150, 112, 300, false}));

    const auto above = combobox.place_popup({328, 760, 112, 30}, bounds);
    EXPECT_EQ(above, (VirtualComboBoxPopupPlacement{328, 460, 112, 300, true}));

    const auto constrained = combobox.place_popup({420, 10, 112, 30}, {0, 0, 440, 200});
    EXPECT_EQ(constrained, (VirtualComboBoxPopupPlacement{328, 0, 112, 200, false}));

    const auto filtered_list = place_virtual_combobox_popup(
        {10, 120, 420, 30}, bounds, 300);
    EXPECT_EQ(filtered_list, (VirtualComboBoxPopupPlacement{10, 150, 420, 300, false}));

    EXPECT_EQ(place_virtual_combobox_popup(
                  {10, 120, 420, 30}, bounds, 0),
        VirtualComboBoxPopupPlacement{});
}

TEST(ClientVirtualListHost, ExternalBatchesKeepNavigationButSuppressNativeWritesAndCallbacks)
{
    VirtualListHost host;
    const std::vector<UiListItem> items{{.key = "one", .cells = {"One"}}, {.key = "two", .cells = {"Two"}}};
    for (const auto id : {"first", "second", "unrelated"}) {
        ASSERT_TRUE(host.create(id, {}));
        ASSERT_TRUE(host.set_items(id, items));
        for (const auto type : {UiListEventType::select, UiListEventType::activate, UiListEventType::hover,
                 UiListEventType::scroll, UiListEventType::reorder}) {
            ASSERT_TRUE(host.set_callback(id, type, "native.callback"));
        }
        ASSERT_TRUE(host.push_activate(id, 0));
    }
    const auto reorder = host.reorder_snapshot("first");
    ASSERT_TRUE(reorder);
    const std::array publications{UiListPublication{"first", "Received first", items},
        UiListPublication{"second", "Received second", items}};
    std::string error;
    ASSERT_TRUE(host.publish_lists(publications, error)) << error;
    for (const auto id : {"first", "second"}) {
        EXPECT_TRUE(host.externally_owned(id));
        ASSERT_TRUE(host.get_selected(id));
        EXPECT_EQ(host.get_selected(id)->index, -1); // Native key coincidence is not continuity.
        EXPECT_FALSE(host.set_items(id, {}));
        EXPECT_FALSE(host.set_title(id, "Native replacement"));
        EXPECT_FALSE(host.set_visible(id, false));
        EXPECT_FALSE(host.set_callback(id, UiListEventType::activate, "another.callback"));
        EXPECT_FALSE(host.destroy(id));
        EXPECT_TRUE(host.callback(id, UiListEventType::activate).empty());
        EXPECT_FALSE(host.reorder_snapshot(id));
        EXPECT_FALSE(host.push_reorder(id, 0, 1, reorder->revision));
        ASSERT_TRUE(host.push_activate(id, 0));
        ASSERT_TRUE(host.move_and_activate(id, 1, 30, 0));
        EXPECT_EQ(host.get_selected(id)->key, "two");
        EXPECT_TRUE(host.push_hover(id, 1));
        EXPECT_TRUE(host.push_scroll(id, 30, 1, 2));
        EXPECT_TRUE(host.set_selected(id, {.key = "one"}));
        const auto window = host.window(id, 60, 0);
        ASSERT_TRUE(window);
        EXPECT_EQ(window->items.size(), 2u);
        EXPECT_TRUE(window->visible);
        EXPECT_EQ(window->title, id == std::string_view{"first"} ? "Received first" : "Received second");
    }
    std::vector<UiListEvent> events;
    host.drain_events([&](const auto& event) { events.push_back(event); });
    ASSERT_EQ(events.size(), 2u);
    for (const auto& event : events) {
        EXPECT_EQ(event.list_id(), "unrelated");
    }
    const auto unrelated_revision = host.window("unrelated", 60, 0)->revision;
    const std::array<std::string_view, 4> release{"first", "second", "unrelated", "missing"};
    host.release_lists(release);
    for (const auto id : {"first", "second"}) {
        EXPECT_FALSE(host.externally_owned(id));
        EXPECT_EQ(host.callback(id, UiListEventType::activate), "native.callback");
        const auto window = host.window(id, 60, 0);
        ASSERT_TRUE(window);
        EXPECT_TRUE(window->items.empty());
        EXPECT_TRUE(window->title.empty());
        EXPECT_EQ(window->selected_index, -1);
        ASSERT_TRUE(host.set_items(id, items));
        ASSERT_TRUE(host.push_activate(id, 1));
    }
    EXPECT_EQ(host.window("unrelated", 60, 0)->revision, unrelated_revision);
    events.clear();
    host.drain_events([&](const auto& event) { events.push_back(event); });
    EXPECT_EQ(events.size(), 4u);
}

TEST(ClientVirtualListHost, InvalidExternalBatchPreservesEveryListAndReportsItsContext)
{
    VirtualListHost host;
    const std::vector<UiListItem> items{{.key = "key", .cells = {"Original"}}};
    ASSERT_TRUE(host.create("first", {}));
    ASSERT_TRUE(host.create("second", {}));
    ASSERT_TRUE(host.set_items("first", items));
    const UiListPublication initial{"second", "Original title", items, false};
    std::string error;
    ASSERT_TRUE(host.publish_lists({&initial, 1}, error)) << error;
    ASSERT_TRUE(host.push_activate("second", 0));
    const auto first_revision = host.window("first", 30, 0)->revision;
    const auto second_revision = host.window("second", 30, 0)->revision;
    auto invalid = items;
    for (int failure = 0; failure < 8; ++failure) {
        SCOPED_TRACE(failure);
        invalid = items;
        std::vector<UiListPublication> input{{"first", "Replacement", items, false}, {"second", "Replacement", invalid, true}};
        if (failure == 0) { invalid[0].key.clear(); }
        if (failure == 1) { invalid[0].cell_count = 0; }
        if (failure == 2) { invalid[0].cell_count = 5; }
        if (failure == 3) { invalid[0].enabled_mask = 2; }
        if (failure == 4) { invalid.push_back(invalid[0]); }
        if (failure == 5) { input[1].list_id = "missing"; }
        if (failure == 6) { input[1].list_id = "first"; }
        if (failure == 7) { invalid.resize(65'536); }
        input[1].items = invalid;
        EXPECT_FALSE(host.publish_lists(input, error));
        EXPECT_NE(error.find("[ui/lists]"), std::string::npos);
        EXPECT_NE(error.find(input[1].list_id), std::string::npos);
        EXPECT_FALSE(host.externally_owned("first"));
        EXPECT_TRUE(host.externally_owned("second"));
        EXPECT_EQ(host.window("first", 30, 0)->revision, first_revision);
        const auto second = host.window("second", 30, 0);
        ASSERT_TRUE(second);
        EXPECT_EQ(second->revision, second_revision);
        EXPECT_FALSE(second->visible);
        EXPECT_EQ(second->title, "Original title");
        EXPECT_EQ(second->items.front().cells[0], "Original");
        EXPECT_EQ(second->selected_index, 0);
    }
    const std::vector<UiListPublication> too_many(17, initial);
    EXPECT_FALSE(host.publish_lists(too_many, error));
    EXPECT_EQ(host.window("second", 30, 0)->revision, second_revision);
    EXPECT_TRUE(host.publish_lists({}, error));
    EXPECT_EQ(host.window("second", 30, 0)->revision, second_revision);
}

TEST(ClientVirtualListHost, ExternalReplacementPreservesKeysUntilExplicitReleaseOrReset)
{
    VirtualListHost host;
    ASSERT_TRUE(host.create("rows", {}));
    std::vector<UiListItem> rows{{.key = "first", .cells = {"A", "B"}, .cell_count = 2, .enabled_mask = 3},
        {.key = "second", .cells = {"C"}}};
    std::string title = "Owned title", error;
    UiListPublication input{"rows", title, rows};
    ASSERT_TRUE(host.publish_lists({&input, 1}, error)) << error;
    ASSERT_TRUE(host.push_activate("rows", 0, 1));
    std::swap(rows[0], rows[1]);
    rows[1].cells[0] = "Changed";
    rows[1].enabled_mask = 1;
    ASSERT_TRUE(host.publish_lists({&input, 1}, error)) << error;
    EXPECT_EQ(host.get_selected("rows")->key, "first");
    EXPECT_EQ(host.get_selected("rows")->index, 1);
    EXPECT_EQ(host.get_selected("rows")->cell, -1);
    rows.clear();
    title.clear();
    const auto owned = host.window("rows", 60, 0);
    ASSERT_TRUE(owned);
    EXPECT_EQ(owned->title, "Owned title");
    EXPECT_EQ(owned->items[1].cells[0], "Changed");
    // Publishing a view borrowed from this same host is also staged before mutation.
    const UiListPublication borrowed{"rows", owned->title, owned->items};
    ASSERT_TRUE(host.publish_lists({&borrowed, 1}, error)) << error;
    EXPECT_EQ(host.get_selected("rows")->key, "first");
    const std::array<std::string_view, 1> ids{"rows"};
    host.release_lists(ids);
    rows.push_back({.key = "first", .cells = {"Different owner"}});
    input = {"rows", "New owner", rows};
    ASSERT_TRUE(host.publish_lists({&input, 1}, error)) << error;
    EXPECT_EQ(host.get_selected("rows")->index, -1);
    const auto generation = host.generation();
    host.reset();
    EXPECT_NE(host.generation(), generation);
    EXPECT_FALSE(host.externally_owned("rows"));
    EXPECT_FALSE(host.contains("rows"));
    host.release_lists(ids);
    EXPECT_TRUE(host.create("rows", {}));
    EXPECT_TRUE(host.set_items("rows", rows));
}

} // namespace nw::toolset
