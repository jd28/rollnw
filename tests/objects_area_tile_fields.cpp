#include <nw/kernel/Kernel.hpp>
#include <nw/objects/AreaTileFields.hpp>
#include <nw/objects/ObjectManager.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

namespace {
using namespace nw;
class AreaTileFields : public ::testing::Test {
protected:
    void SetUp() override { kernel::services().start(); }
    void TearDown() override { kernel::services().shutdown(); }
    Area* make()
    {
        auto* area = kernel::objects().make<Area>();
        area->width = 2;
        area->height = 1;
        area->tiles.resize(2);
        area->tileset_resref = Resref{"test"};
        return area;
    }
    bool prepare(std::span<const AreaTileFieldAssignment> rows, PreparedAreaTileFields& token)
    {
        return prepare_area_tile_fields(rows, kernel::services().generation(), token, error, &failure);
    }
    std::string error;
    FieldEditFailure failure = FieldEditFailure::none;
};

TEST_F(AreaTileFields, CapturePreservesOutputsOnBadTargetsAndShape)
{
    auto* area = make();
    area->tiles[1].mainlight1 = 255;
    std::array targets{AreaTileFieldTarget{area->handle(), 0, AreaTileField::height},
        AreaTileFieldTarget{area->handle(), 1, AreaTileField::mainlight1}};
    std::array<AreaTileFieldAssignment, 2> rows{};
    ASSERT_TRUE(capture_area_tile_fields(targets, rows, error)) << error;
    EXPECT_EQ(rows[0].expected, rows[0].desired);
    EXPECT_EQ(rows[1].expected, 255);
    const auto before = rows;
    targets[1].field = static_cast<AreaTileField>(255);
    EXPECT_FALSE(capture_area_tile_fields(targets, rows, error));
    EXPECT_EQ(rows, before);
    EXPECT_NE(error.find("row=1"), std::string::npos);
    targets[1] = targets[0];
    EXPECT_FALSE(capture_area_tile_fields(targets, rows, error));
    targets[1] = {area->handle(), 2, AreaTileField::id};
    EXPECT_FALSE(capture_area_tile_fields(targets, rows, error));
    area->width = 3;
    EXPECT_FALSE(capture_area_tile_fields(std::span{targets}.first(1), std::span{rows}.first(1), error));
    EXPECT_EQ(rows, before);
}

TEST_F(AreaTileFields, StagesCompleteRowsWithoutImposingProfileRules)
{
    auto* area = make();
    area->tiles[0].srclight2 = 19;
    const std::array edits{
        AreaTileFieldAssignment{{area->handle(), 0, AreaTileField::height}, 0, INT32_MIN},
        AreaTileFieldAssignment{{area->handle(), 0, AreaTileField::orientation}, 0, 99},
        AreaTileFieldAssignment{{area->handle(), 1, AreaTileField::mainlight1}, 0, 255}};
    PreparedAreaTileFields token;
    ASSERT_TRUE(prepare(edits, token)) << error;
    ASSERT_EQ(token.rows().size(), 2u);
    EXPECT_EQ(token.rows()[0].after.srclight2, 19);
    EXPECT_EQ(area->tiles[0].height, 0);
    PreparedAreaTileFields moved{std::move(token)};
    EXPECT_FALSE(token.ready());
    EXPECT_FALSE(publish_area_tile_fields(std::move(token)));
    ASSERT_TRUE(publish_area_tile_fields(std::move(moved)));
    EXPECT_EQ(area->tiles[0].height, INT32_MIN);
    EXPECT_EQ(area->tiles[0].orientation, 99); // Profile must validate semantic domains.
    EXPECT_EQ(area->tiles[1].mainlight1, 255);
    EXPECT_FALSE(moved.ready());
    EXPECT_TRUE(moved.rows().empty());
    EXPECT_FALSE(publish_area_tile_fields(std::move(moved)));
}

TEST_F(AreaTileFields, DisjointFieldsCompareIndependentlyAndPreserveOtherEdits)
{
    auto* area = make();
    std::array first{AreaTileFieldAssignment{{area->handle(), 0, AreaTileField::mainlight1}, 0, 5}};
    std::array second{AreaTileFieldAssignment{{area->handle(), 0, AreaTileField::mainlight2}, 0, 6}};
    PreparedAreaTileFields token;
    ASSERT_TRUE(prepare(first, token));
    ASSERT_TRUE(publish_area_tile_fields(std::move(token)));
    ASSERT_TRUE(prepare(second, token));
    ASSERT_TRUE(publish_area_tile_fields(std::move(token)));
    std::swap(first[0].expected, first[0].desired);
    ASSERT_TRUE(prepare(first, token));
    ASSERT_TRUE(publish_area_tile_fields(std::move(token)));
    EXPECT_EQ(area->tiles[0].mainlight1, 0);
    EXPECT_EQ(area->tiles[0].mainlight2, 6);
}

TEST_F(AreaTileFields, InvalidLaterFieldPreservesLiveStateAndPriorToken)
{
    auto* area = make();
    std::array edits{
        AreaTileFieldAssignment{{area->handle(), 0, AreaTileField::id}, 0, 7},
        AreaTileFieldAssignment{{area->handle(), 1, AreaTileField::animloop1}, 0, 1}};
    PreparedAreaTileFields token;
    ASSERT_TRUE(prepare(std::span{edits}.first(1), token));
    for (int invalid : {-1, 256}) {
        edits[1].desired = invalid;
        EXPECT_FALSE(prepare(edits, token));
        EXPECT_EQ(failure, FieldEditFailure::unavailable);
        ASSERT_EQ(token.rows().size(), 1u);
        EXPECT_EQ(area->tiles[0].id, 0);
    }
    edits[1].desired = 1;
    edits[1].expected = 1;
    EXPECT_FALSE(prepare(edits, token));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    ASSERT_TRUE(publish_area_tile_fields(std::move(token)));
    EXPECT_EQ(area->tiles[0].id, 7);
    EXPECT_EQ(area->tiles[1].animloop1, 0);
}

TEST_F(AreaTileFields, PublicationRejectsChangedRowsGridAndLifetimeAtomically)
{
    auto* area = make();
    const std::array edits{
        AreaTileFieldAssignment{{area->handle(), 0, AreaTileField::id}, 0, 7},
        AreaTileFieldAssignment{{area->handle(), 1, AreaTileField::height}, 0, 8}};
    PreparedAreaTileFields token;
    ASSERT_TRUE(prepare(edits, token));
    area->tiles[1].srclight1 = 1; // Cross-field profile validation would now be stale.
    EXPECT_FALSE(publish_area_tile_fields(std::move(token)));
    EXPECT_EQ(area->tiles[0].id, 0);
    area->tiles[1].srclight1 = 0;
    area->width = 1;
    area->height = 2;
    EXPECT_FALSE(publish_area_tile_fields(std::move(token)));
    area->width = 2;
    area->height = 1;
    area->tileset_resref = Resref{"changed"};
    EXPECT_FALSE(publish_area_tile_fields(std::move(token)));
    area->tileset_resref = Resref{"test"};
    const auto owner = area->handle();
    kernel::objects().destroy(owner);
    EXPECT_FALSE(publish_area_tile_fields(std::move(token)));
}

TEST_F(AreaTileFields, EnforcesBudgetsOrderingAndServiceGeneration)
{
    auto* area = make();
    std::array edits{
        AreaTileFieldAssignment{{area->handle(), 1, AreaTileField::id}, 0, 1},
        AreaTileFieldAssignment{{area->handle(), 0, AreaTileField::id}, 0, 1}};
    PreparedAreaTileFields token;
    EXPECT_FALSE(prepare(edits, token));
    edits[1] = edits[0];
    EXPECT_FALSE(prepare(edits, token));
    std::vector<AreaTileFieldAssignment> oversized(area_tile_fields_limit + 1);
    EXPECT_FALSE(prepare(oversized, token));
    EXPECT_EQ(failure, FieldEditFailure::capacity);
    std::vector<AreaTileFieldAssignment> owners;
    for (size_t i = 0; i <= area_tile_field_owners_limit; ++i) {
        owners.push_back({{make()->handle(), 0, AreaTileField::id}, 0, 1});
    }
    std::ranges::sort(owners, {}, &AreaTileFieldAssignment::target);
    EXPECT_FALSE(prepare(owners, token));
    EXPECT_EQ(failure, FieldEditFailure::capacity);
    owners.pop_back();
    ASSERT_TRUE(prepare(owners, token)) << error;
    auto* last = kernel::objects().get<Area>(owners.back().target.owner);
    ASSERT_NE(last, nullptr);
    last->tiles[0].id = 9;
    EXPECT_FALSE(publish_area_tile_fields(std::move(token)));
    for (size_t i = 0; i + 1 < owners.size(); ++i) {
        auto* current = kernel::objects().get<Area>(owners[i].target.owner);
        ASSERT_NE(current, nullptr);
        EXPECT_EQ(current->tiles[0].id, 0);
    }
    last->tiles[0].id = 0;
    ASSERT_TRUE(publish_area_tile_fields(std::move(token)));
    for (const auto& row : owners) {
        auto* current = kernel::objects().get<Area>(row.target.owner);
        ASSERT_NE(current, nullptr);
        EXPECT_EQ(current->tiles[0].id, 1);
    }
    ASSERT_TRUE(prepare({}, token));
    EXPECT_FALSE(prepare_area_tile_fields({}, 0, token, error, &failure));
    EXPECT_TRUE(token.ready());
    kernel::services().shutdown();
    kernel::services().start();
    EXPECT_FALSE(publish_area_tile_fields(std::move(token)));
}

TEST_F(AreaTileFields, FullFieldBudgetCapturesAndPublishes)
{
    auto* area = make();
    area->width = 128;
    area->height = 128;
    area->tiles.resize(area_tile_fields_limit);
    std::vector<AreaTileFieldTarget> targets;
    for (uint32_t i = 0; i < area_tile_fields_limit; ++i) {
        targets.push_back({area->handle(), i, AreaTileField::height});
    }
    std::vector<AreaTileFieldAssignment> rows(targets.size());
    ASSERT_TRUE(capture_area_tile_fields(targets, rows, error)) << error;
    for (auto& row : rows) {
        row.desired = int32_t(row.target.tile);
    }
    PreparedAreaTileFields token;
    ASSERT_TRUE(prepare(rows, token)) << error;
    EXPECT_EQ(token.rows().size(), targets.size());
    ASSERT_TRUE(publish_area_tile_fields(std::move(token)));
    for (size_t i = 0; i < area->tiles.size(); ++i) {
        ASSERT_EQ(area->tiles[i].height, i);
    }
    targets.push_back(targets.back());
    rows.resize(targets.size());
    rows[0].desired = 77;
    EXPECT_FALSE(capture_area_tile_fields(targets, rows, error));
    EXPECT_EQ(rows[0].desired, 77);
}
} // namespace
