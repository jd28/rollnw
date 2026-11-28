#include <nw/kernel/Kernel.hpp>
#include <nw/objects/InventoryPlacements.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>

#include <gtest/gtest.h>

#include <array>

namespace {
using namespace nw;
class InventoryPlacements : public ::testing::Test {
protected:
    void SetUp() override { kernel::services().start(); }
    void TearDown() override { kernel::services().shutdown(); }
    InventoryPlacementTarget make(int width = 1, int height = 1)
    {
        auto* owner = kernel::objects().make<Item>();
        auto* item = kernel::objects().make<Item>();
        auto* layout = kernel::objects().components().get_or_create_item_layout(item->handle());
        layout->inventory_width = width;
        layout->inventory_height = height;
        auto* grid = kernel::objects().components().get_or_create_inventory(*owner, 2, 4, 4);
        EXPECT_TRUE(grid->add_item(item));
        return {owner->handle(), item->handle()};
    }
    Inventory& grid(InventoryPlacementTarget target)
    {
        return *kernel::objects().components().find_inventory(*kernel::objects().get_object_base(target.owner));
    }
    std::string error;
};

TEST_F(InventoryPlacements, CapturesOrderedNativeCoordinatesAcrossOwnersWithoutMutation)
{
    const std::array targets{make(2, 2), make()};
    const auto before = grid(targets[0]).inventory_bitset;
    std::array<InventoryPlacementAssignment, 2> result;
    ASSERT_TRUE(capture_inventory_placements(targets, result, error)) << error;
    for (size_t i = 0; i < targets.size(); ++i) {
        EXPECT_EQ(result[i].target, targets[i]);
        EXPECT_EQ(result[i].expected, result[i].desired);
        const auto& member = grid(targets[i]).items[0];
        EXPECT_EQ(result[i].expected, (InventoryPosition{member.pos_x, member.pos_y}));
    }
    EXPECT_EQ(grid(targets[0]).inventory_bitset, before);
    EXPECT_EQ(grid(targets[0]).items.size(), 1u);
}

TEST_F(InventoryPlacements, RejectsStaleMembershipAndInvalidGeometryAtomically)
{
    const auto target = make(2, 2);
    InventoryPlacementAssignment sentinel{target, {9, 9}, {8, 8}};
    auto output = sentinel;
    auto& source = grid(target);
    const auto position = source.items[0].pos_y;
    source.items[0].pos_y = UINT16_MAX;
    EXPECT_FALSE(capture_inventory_placements({&target, 1}, {&output, 1}, error));
    EXPECT_EQ(output, sentinel);
    source.items[0].pos_y = position;
    auto* layout = kernel::objects().components().find_item_layout(target.item);
    layout->inventory_width = 0;
    EXPECT_FALSE(capture_inventory_placements({&target, 1}, {&output, 1}, error));
    EXPECT_EQ(output, sentinel);
    layout->inventory_width = 2;
    source.items.push_back(source.items[0]);
    EXPECT_FALSE(capture_inventory_placements({&target, 1}, {&output, 1}, error));
    EXPECT_EQ(output, sentinel);
    source.items.pop_back();
    kernel::objects().destroy(target.item);
    EXPECT_FALSE(capture_inventory_placements({&target, 1}, {&output, 1}, error));
    EXPECT_EQ(output, sentinel);
    EXPECT_NE(error.find("owner="), error.npos);
}

TEST_F(InventoryPlacements, RejectsDuplicateRowsAndCapacitiesWithoutPartialPublication)
{
    const auto target = make();
    const std::array duplicate{target, target};
    std::array<InventoryPlacementAssignment, 2> result{};
    const auto before = result;
    EXPECT_FALSE(capture_inventory_placements(duplicate, result, error));
    EXPECT_EQ(result, before);
    EXPECT_FALSE(capture_inventory_placements({&target, 1}, result, error));
    EXPECT_EQ(result, before);
    std::vector<InventoryPlacementTarget> targets;
    for (int i = 0; i < 17; ++i) {
        targets.push_back(make());
    }
    std::vector<InventoryPlacementAssignment> outputs(17);
    EXPECT_FALSE(capture_inventory_placements(targets, outputs, error));
    EXPECT_EQ(outputs, std::vector<InventoryPlacementAssignment>(17));
    targets.assign(129, target);
    outputs.resize(129);
    EXPECT_FALSE(capture_inventory_placements(targets, outputs, error));
}
} // namespace

TEST_F(InventoryPlacements, SwapsInOneBatchAndInverseRestoresExactRows)
{
    const auto first = make();
    auto* second_item = kernel::objects().make<Item>();
    auto* shape = kernel::objects().components().get_or_create_item_layout(second_item->handle());
    shape->inventory_width = shape->inventory_height = 1;
    ASSERT_TRUE(grid(first).add_item(second_item));
    const std::array targets{first, InventoryPlacementTarget{first.owner, second_item->handle()}};
    std::array<InventoryPlacementAssignment, 2> rows;
    ASSERT_TRUE(capture_inventory_placements(targets, rows, error)) << error;
    const auto original = rows;
    const auto bits = grid(first).inventory_bitset;
    rows[0].desired = rows[1].expected;
    rows[1].desired = rows[0].expected;
    PreparedInventoryPlacements prepared;
    ASSERT_TRUE(prepare_inventory_placements(rows, kernel::services().generation(), prepared, error)) << error;
    EXPECT_EQ(grid(first).items[0].pos_x, original[0].expected.x);
    ASSERT_TRUE(publish_inventory_placements(std::move(prepared)));
    EXPECT_FALSE(prepared.ready());
    EXPECT_FALSE(publish_inventory_placements(std::move(prepared)));
    std::array<InventoryPlacementAssignment, 2> captured;
    ASSERT_TRUE(capture_inventory_placements(targets, captured, error)) << error;
    EXPECT_EQ(captured[0].expected, rows[0].desired);
    EXPECT_EQ(captured[1].expected, rows[1].desired);
    EXPECT_EQ(grid(first).items[0].item.as<ObjectHandle>(), first.item);
    EXPECT_EQ(grid(first).inventory_bitset, bits);
    for (auto& row : rows) {
        std::swap(row.expected, row.desired);
    }
    ASSERT_TRUE(prepare_inventory_placements(rows, kernel::services().generation(), prepared, error)) << error;
    ASSERT_TRUE(publish_inventory_placements(std::move(prepared)));
    ASSERT_TRUE(capture_inventory_placements(targets, captured, error)) << error;
    EXPECT_EQ(captured, original);
}

TEST_F(InventoryPlacements, FailedPreparationPreservesPreviousTokenAndRejectsCollisions)
{
    const auto first = make();
    auto* second = kernel::objects().make<Item>();
    auto* shape = kernel::objects().components().get_or_create_item_layout(second->handle());
    shape->inventory_width = shape->inventory_height = 1;
    ASSERT_TRUE(grid(first).add_item(second));
    InventoryPlacementAssignment row;
    ASSERT_TRUE(capture_inventory_placements({&first, 1}, {&row, 1}, error)) << error;
    const auto destination = grid(first).slot_to_xy({1, 3, 0});
    row.desired = {destination.first, destination.second};
    PreparedInventoryPlacements prepared;
    ASSERT_TRUE(prepare_inventory_placements({&row, 1}, kernel::services().generation(), prepared, error)) << error;
    auto invalid = row;
    invalid.desired = {grid(first).items[1].pos_x, grid(first).items[1].pos_y};
    EXPECT_FALSE(prepare_inventory_placements({&invalid, 1}, kernel::services().generation(), prepared, error));
    EXPECT_TRUE(prepared.ready());
    ASSERT_TRUE(publish_inventory_placements(std::move(prepared)));
    EXPECT_EQ(grid(first).items[0].pos_y, destination.second);
}

TEST_F(InventoryPlacements, LateOwnerChangesPreventEveryPublication)
{
    const std::array targets{make(), make()};
    std::array<InventoryPlacementAssignment, 2> rows;
    ASSERT_TRUE(capture_inventory_placements(targets, rows, error)) << error;
    for (auto& row : rows) {
        row.desired.x = 2;
    }
    PreparedInventoryPlacements prepared;
    ASSERT_TRUE(prepare_inventory_placements(rows, kernel::services().generation(), prepared, error)) << error;
    const auto first_bits = grid(targets[0]).inventory_bitset;
    grid(targets[1]).items[0].infinite = true;
    EXPECT_FALSE(publish_inventory_placements(std::move(prepared)));
    EXPECT_EQ(grid(targets[0]).items[0].pos_x, rows[0].expected.x);
    EXPECT_EQ(grid(targets[0]).inventory_bitset, first_bits);
    grid(targets[1]).items[0].infinite = false;
    kernel::objects().components().find_item_layout(targets[1].item)->inventory_width = 2;
    EXPECT_FALSE(publish_inventory_placements(std::move(prepared)));
    EXPECT_EQ(grid(targets[0]).items[0].pos_x, rows[0].expected.x);
}

TEST_F(InventoryPlacements, RejectsMalformedOccupancyAndStaleSourceAndMovesTokenOnce)
{
    const auto target = make(2, 2);
    InventoryPlacementAssignment row;
    ASSERT_TRUE(capture_inventory_placements({&target, 1}, {&row, 1}, error)) << error;
    row.desired.x = 2;
    PreparedInventoryPlacements prepared;
    const auto occupancy = grid(target).inventory_bitset;
    grid(target).inventory_bitset[0].flip();
    EXPECT_FALSE(prepare_inventory_placements({&row, 1}, kernel::services().generation(), prepared, error));
    EXPECT_FALSE(prepared.ready());
    grid(target).inventory_bitset = occupancy;
    auto invalid = row;
    invalid.expected.x = 3;
    FieldEditFailure failure;
    EXPECT_FALSE(prepare_inventory_placements({&invalid, 1}, kernel::services().generation(), prepared, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    invalid = row;
    invalid.desired.x = UINT16_MAX;
    EXPECT_FALSE(prepare_inventory_placements({&invalid, 1}, kernel::services().generation(), prepared, error));
    ASSERT_TRUE(prepare_inventory_placements({&row, 1}, kernel::services().generation(), prepared, error)) << error;
    auto moved = std::move(prepared);
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(publish_inventory_placements(std::move(moved)));
    EXPECT_EQ(grid(target).items[0].pos_x, 2);
}

TEST_F(InventoryPlacements, RejectsSharedMembershipAcrossParticipatingOwners)
{
    const std::array targets{make(), make()};
    auto* shared = kernel::objects().get<Item>(targets[0].item);
    ASSERT_NE(shared, nullptr);
    ASSERT_TRUE(grid(targets[1]).add_item(shared));
    std::array<InventoryPlacementAssignment, 2> rows;
    ASSERT_TRUE(capture_inventory_placements(targets, rows, error)) << error;
    for (auto& row : rows) {
        row.desired.x = 3;
    }
    PreparedInventoryPlacements prepared;
    EXPECT_FALSE(prepare_inventory_placements(rows, kernel::services().generation(), prepared, error));
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(grid(targets[0]).items[0].pos_x, rows[0].expected.x);
    EXPECT_EQ(grid(targets[1]).items[0].pos_x, rows[1].expected.x);
    // Remove the deliberately invalid shared membership before native teardown.
    grid(targets[1]).items.pop_back();
}

TEST_F(InventoryPlacements, SlotConversionSharesNativeCoordinatesAndRejectsInvalidBatches)
{
    Inventory grid{255, 10, 10};
    const std::array slots{InventorySlot{0, 0, 0}, InventorySlot{1, 9, 9}, InventorySlot{254, 5, 3}};
    std::array<std::pair<uint16_t, uint16_t>, 3> positions;
    ASSERT_TRUE(inventory_slots_to_xy(10, slots, positions));
    for (size_t i = 0; i < slots.size(); ++i) {
        EXPECT_EQ(positions[i], grid.slot_to_xy(slots[i]));
    }
    EXPECT_EQ(positions[0], (std::pair<uint16_t, uint16_t>{0, 9}));
    EXPECT_EQ(positions[1], (std::pair<uint16_t, uint16_t>{9, 10}));
    EXPECT_EQ(positions[2], (std::pair<uint16_t, uint16_t>{3, 2544}));
    const auto retained = positions;
    for (const auto invalid : {InventorySlot{-1, 0, 0}, InventorySlot{255, 0, 0}, InventorySlot{0, -1, 0}, InventorySlot{0, 10, 0}, InventorySlot{0, 0, -1}, InventorySlot{0, 0, 10}}) {
        auto input = slots;
        input.back() = invalid;
        EXPECT_FALSE(inventory_slots_to_xy(10, input, positions));
        EXPECT_EQ(positions, retained);
    }
    EXPECT_FALSE(inventory_slots_to_xy(0, slots, positions));
    EXPECT_FALSE(inventory_slots_to_xy(11, slots, positions));
    EXPECT_FALSE(inventory_slots_to_xy(10, slots, std::span{positions}.first(2)));
    EXPECT_EQ(positions, retained);
}
