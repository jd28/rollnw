#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectGeometryEdits.hpp>
#include <nw/objects/ObjectItemPropertyEdits.hpp>
#include <nw/objects/ObjectItemVisualEdits.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/ObjectSpatialEdits.hpp>

#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <limits>
#include <utility>
#include <vector>

namespace {
using namespace nw;

class ObjectSpatialEdits : public ::testing::Test {
protected:
    void SetUp() override { kernel::services().start(); }
    void TearDown() override { kernel::services().shutdown(); }
    ObjectHandle make()
    {
        const auto owner = kernel::objects().make<Item>()->handle();
        EXPECT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
        return owner;
    }
    bool prepare(std::span<const ObjectSpatialAssignment> rows, PreparedObjectSpatialFields& output)
    {
        return prepare_object_spatial_fields(rows, kernel::services().generation(), output, error, &failure);
    }
    ObjectSpatialState& state(ObjectHandle owner)
    {
        return *kernel::objects().components().find_spatial(owner);
    }
    std::string error;
    FieldEditFailure failure = FieldEditFailure::none;
};

TEST_F(ObjectSpatialEdits, CaptureIsAtomicAndReportsTargetContext)
{
    const auto owner = make();
    std::array targets{ObjectSpatialTarget{owner, ObjectSpatialField::position},
        ObjectSpatialTarget{owner, ObjectSpatialField::scale}};
    std::array<ObjectSpatialAssignment, 2> rows;
    ASSERT_TRUE(capture_object_spatial_fields(targets, rows, error)) << error;
    EXPECT_EQ(rows[0].expected, glm::vec3{0.0f});
    EXPECT_EQ(rows[1].desired, glm::vec3{1.0f});
    targets[1].field = static_cast<ObjectSpatialField>(255);
    rows[0].desired = glm::vec3{7.0f};
    EXPECT_FALSE(capture_object_spatial_fields(targets, rows, error));
    EXPECT_EQ(rows[0].desired, glm::vec3{7.0f});
    EXPECT_NE(error.find("row=1"), std::string::npos);
    EXPECT_FALSE(capture_object_spatial_fields(targets, std::span{rows}.first(1), error));
}

TEST_F(ObjectSpatialEdits, PublishesIndependentSlotsAndConsumesMovedToken)
{
    const auto a = make(), b = make();
    const std::array rows{
        ObjectSpatialAssignment{{a, ObjectSpatialField::position}, glm::vec3{0.0f}, glm::vec3{2.0f}},
        ObjectSpatialAssignment{{b, ObjectSpatialField::orientation}, glm::vec3{0.0f}, glm::vec3{1.0f, 0.0f, 0.0f}}};
    PreparedObjectSpatialFields token;
    ASSERT_TRUE(prepare(rows, token)) << error;
    EXPECT_EQ(state(a).position, glm::vec3{0.0f});
    // Unselected fields do not conflict with this batch.
    state(a).orientation = glm::vec3{3.0f};
    PreparedObjectSpatialFields moved{std::move(token)};
    EXPECT_FALSE(token.ready());
    EXPECT_FALSE(publish_object_spatial_fields(std::move(token)));
    ASSERT_TRUE(publish_object_spatial_fields(std::move(moved)));
    EXPECT_EQ(state(a).position, glm::vec3{2.0f});
    EXPECT_EQ(state(a).orientation, glm::vec3{3.0f});
    EXPECT_EQ(state(b).orientation, rows[1].desired);
    EXPECT_FALSE(moved.ready());
    EXPECT_FALSE(publish_object_spatial_fields(std::move(moved)));
}

TEST_F(ObjectSpatialEdits, FailedPreparationPreservesEarlierTokenAndAllNativeValues)
{
    const auto a = make(), b = make();
    std::array rows{
        ObjectSpatialAssignment{{a, ObjectSpatialField::position}, glm::vec3{0.0f}, glm::vec3{2.0f}},
        ObjectSpatialAssignment{{b, ObjectSpatialField::position}, glm::vec3{0.0f}, glm::vec3{4.0f}}};
    PreparedObjectSpatialFields token;
    ASSERT_TRUE(prepare(std::span{rows}.first(1), token)) << error;
    rows[1].expected.x = 1.0f;
    EXPECT_FALSE(prepare(rows, token));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    EXPECT_EQ(state(a).position, glm::vec3{0.0f});
    ASSERT_TRUE(publish_object_spatial_fields(std::move(token)));
    EXPECT_EQ(state(a).position, glm::vec3{2.0f});
    EXPECT_EQ(state(b).position, glm::vec3{0.0f});
}

TEST_F(ObjectSpatialEdits, PublicationRevalidatesWholeBatchBeforeWriting)
{
    const auto a = make(), b = make();
    const std::array rows{
        ObjectSpatialAssignment{{a, ObjectSpatialField::position}, glm::vec3{0.0f}, glm::vec3{2.0f}},
        ObjectSpatialAssignment{{b, ObjectSpatialField::position}, glm::vec3{0.0f}, glm::vec3{4.0f}}};
    PreparedObjectSpatialFields token;
    ASSERT_TRUE(prepare(rows, token));
    state(b).position.x = 7.0f;
    EXPECT_FALSE(publish_object_spatial_fields(std::move(token)));
    EXPECT_EQ(state(a).position, glm::vec3{0.0f});
    state(b).position.x = 0.0f;
    ASSERT_TRUE(prepare(rows, token));
    state(b).area = a.id;
    EXPECT_FALSE(publish_object_spatial_fields(std::move(token)));
    EXPECT_EQ(state(a).position, glm::vec3{0.0f});
    ASSERT_TRUE(prepare(rows, token));
    kernel::objects().destroy(b);
    EXPECT_FALSE(publish_object_spatial_fields(std::move(token)));
    EXPECT_EQ(state(a).position, glm::vec3{0.0f});
}

TEST_F(ObjectSpatialEdits, RejectsNonfiniteAndNonpositiveScaleAndKeepsFloatBits)
{
    const auto owner = make();
    std::array rows{ObjectSpatialAssignment{{owner, ObjectSpatialField::position}, glm::vec3{0.0f}, glm::vec3{-0.0f}}};
    PreparedObjectSpatialFields token;
    rows[0].expected.x = -0.0f;
    EXPECT_FALSE(prepare(rows, token));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    rows[0].expected.x = 0.0f;
    ASSERT_TRUE(prepare(rows, token));
    ASSERT_TRUE(publish_object_spatial_fields(std::move(token)));
    EXPECT_EQ(std::bit_cast<uint32_t>(state(owner).position.x), std::bit_cast<uint32_t>(-0.0f));
    rows[0] = {{owner, ObjectSpatialField::scale}, glm::vec3{1.0f}, glm::vec3{1.0f}};
    for (float invalid : {0.0f, -1.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        rows[0].desired.x = invalid;
        EXPECT_FALSE(prepare(rows, token));
        EXPECT_EQ(state(owner).scale, glm::vec3{1.0f});
    }
    rows[0].target.field = ObjectSpatialField::position;
    rows[0].expected = glm::vec3{-0.0f};
    rows[0].desired = glm::vec3{std::numeric_limits<float>::infinity()};
    EXPECT_FALSE(prepare(rows, token));
}

TEST_F(ObjectSpatialEdits, EnforcesSlotOwnerAndDuplicateBounds)
{
    std::vector<ObjectSpatialTarget> targets;
    for (size_t i = 0; i < object_spatial_owners_limit; ++i) {
        const auto owner = make();
        for (auto field : {ObjectSpatialField::position, ObjectSpatialField::orientation, ObjectSpatialField::scale}) {
            targets.push_back({owner, field});
        }
    }
    std::vector<ObjectSpatialAssignment> rows(targets.size());
    ASSERT_TRUE(capture_object_spatial_fields(targets, rows, error)) << error;
    PreparedObjectSpatialFields token;
    ASSERT_TRUE(prepare(rows, token));
    ASSERT_TRUE(publish_object_spatial_fields(std::move(token)));
    rows.push_back(rows.front());
    EXPECT_FALSE(prepare(rows, token));
    rows.resize(2);
    rows[1] = rows[0];
    EXPECT_FALSE(prepare(rows, token));
    targets.clear();
    for (size_t i = 0; i <= object_spatial_owners_limit; ++i) {
        targets.push_back({make(), ObjectSpatialField::position});
    }
    rows.resize(targets.size());
    EXPECT_FALSE(capture_object_spatial_fields(targets, rows, error));
}

TEST_F(ObjectSpatialEdits, EmptyBatchAndServiceGenerationFencing)
{
    PreparedObjectSpatialFields token;
    ASSERT_TRUE(prepare({}, token));
    ASSERT_TRUE(publish_object_spatial_fields(std::move(token)));
    EXPECT_FALSE(token.ready());
    ASSERT_TRUE(prepare({}, token));
    EXPECT_FALSE(prepare_object_spatial_fields({}, kernel::services().generation() + 1, token, error));
    EXPECT_TRUE(token.ready());
    kernel::services().shutdown();
    kernel::services().start();
    EXPECT_FALSE(publish_object_spatial_fields(std::move(token)));
}

} // namespace

TEST_F(ObjectSpatialEdits, SpawnBatchCaptureAndPublishOwnStorageAndPreserveOtherGeometry)
{
    const auto a = make(), b = make();
    auto& components = kernel::objects().components();
    const std::array points{ObjectSpawnPoint{{1, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(a, points));
    ASSERT_TRUE(components.set_spawn_points(b, points));
    const std::array shape{glm::vec3{4, 5, 6}};
    ASSERT_TRUE(components.set_geometry(a, shape));
    const std::array owners{a, b};
    std::array<ObjectSpawnAssignment, 2> rows;
    ASSERT_TRUE(capture_object_spawn_points(owners, rows, error)) << error;
    rows[0].desired[0].position.x = 8;
    rows[1].desired.clear();
    PreparedObjectSpawnPoints token;
    ASSERT_TRUE(prepare_object_spawn_points(rows, kernel::services().generation(), token, error));
    rows[0].desired[0].position.x = 999;
    PreparedObjectSpawnPoints moved{std::move(token)};
    EXPECT_FALSE(publish_object_spawn_points(std::move(token)));
    ASSERT_TRUE(publish_object_spawn_points(std::move(moved)));
    EXPECT_EQ(components.find_geometry(a)->spawn_points[0].position.x, 8);
    EXPECT_EQ(components.find_geometry(a)->points[0], shape[0]);
    EXPECT_TRUE(components.find_geometry(b)->spawn_points.empty());
    EXPECT_FALSE(moved.ready());
    EXPECT_FALSE(publish_object_spawn_points(std::move(moved)));
}

TEST_F(ObjectSpatialEdits, SpawnBatchConflictsAndInvalidRowsPreserveAllOwnersAndPriorToken)
{
    const auto a = make(), b = make();
    auto& components = kernel::objects().components();
    const std::array points{ObjectSpawnPoint{{0, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(a, points));
    ASSERT_TRUE(components.set_spawn_points(b, points));
    const std::array owners{a, b};
    std::array<ObjectSpawnAssignment, 2> rows;
    ASSERT_TRUE(capture_object_spawn_points(owners, rows, error));
    for (auto& row : rows) {
        row.desired[0].position.x = 7;
    }
    PreparedObjectSpawnPoints token;
    ASSERT_TRUE(prepare_object_spawn_points(rows, kernel::services().generation(), token, error));
    rows[1].desired[0].orientation = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(prepare_object_spawn_points(rows, kernel::services().generation(), token, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::unavailable);
    EXPECT_NE(error.find("owner="), std::string::npos);
    components.find_geometry(b)->spawn_points[0].position.x = -0.0f;
    EXPECT_FALSE(publish_object_spawn_points(std::move(token)));
    EXPECT_EQ(components.find_geometry(a)->spawn_points[0].position.x, 0);
    components.find_geometry(b)->spawn_points[0].position.x = 0.0f;
    ASSERT_TRUE(publish_object_spawn_points(std::move(token)));
    EXPECT_EQ(components.find_geometry(a)->spawn_points[0].position.x, 7);
    EXPECT_EQ(components.find_geometry(b)->spawn_points[0].position.x, 7);
}

TEST_F(ObjectSpatialEdits, SpawnBatchBoundsTargetsAndMembershipRejectAtomically)
{
    const auto a = make(), b = make();
    auto& components = kernel::objects().components();
    const std::array points{ObjectSpawnPoint{{1, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(a, points));
    std::array<ObjectSpawnAssignment, 2> rows;
    rows[0].owner = b;
    const std::array missing{a, b};
    EXPECT_FALSE(capture_object_spawn_points(missing, rows, error));
    EXPECT_EQ(rows[0].owner, b);
    const std::array duplicate{a, a};
    EXPECT_FALSE(capture_object_spawn_points(duplicate, rows, error));
    ASSERT_TRUE(capture_object_spawn_points(std::span{missing}.first(1), std::span{rows}.first(1), error));
    PreparedObjectSpawnPoints token;
    rows[0].desired.resize(object_spawn_points_limit);
    ASSERT_TRUE(prepare_object_spawn_points(std::span{rows}.first(1), kernel::services().generation(), token, error));
    rows[0].desired.push_back({});
    EXPECT_FALSE(prepare_object_spawn_points(std::span{rows}.first(1), kernel::services().generation(), token, error));
    ASSERT_TRUE(components.set_area(a, ObjectID{123}));
    EXPECT_FALSE(publish_object_spawn_points(std::move(token)));
    EXPECT_EQ(components.find_geometry(a)->spawn_points.size(), 1u);
    std::vector<ObjectSpawnAssignment> excessive(object_spawn_owners_limit + 1, rows[0]);
    EXPECT_FALSE(prepare_object_spawn_points(excessive, kernel::services().generation(), token, error));
}

TEST_F(ObjectSpatialEdits, SpawnBatchEmptyAndExpiredOwnersHaveExplicitLifetime)
{
    PreparedObjectSpawnPoints token;
    ASSERT_TRUE(prepare_object_spawn_points({}, kernel::services().generation(), token, error));
    ASSERT_TRUE(publish_object_spawn_points(std::move(token)));
    const auto a = make();
    const std::array points{ObjectSpawnPoint{{1, 2, 3}, 0.5f}};
    ASSERT_TRUE(kernel::objects().components().set_spawn_points(a, points));
    std::array<ObjectSpawnAssignment, 1> rows;
    ASSERT_TRUE(capture_object_spawn_points(std::span{&a, 1}, rows, error));
    ASSERT_TRUE(prepare_object_spawn_points(rows, kernel::services().generation(), token, error));
    EXPECT_FALSE(prepare_object_spawn_points(rows, kernel::services().generation() + 1, token, error));
    kernel::objects().destroy(a);
    EXPECT_FALSE(publish_object_spawn_points(std::move(token)));
    EXPECT_FALSE(capture_object_spawn_points(std::span{&a, 1}, rows, error));
}

TEST_F(ObjectSpatialEdits, SpawnPreparedTokenExpiresAcrossServiceRestart)
{
    PreparedObjectSpawnPoints token;
    ASSERT_TRUE(prepare_object_spawn_points({}, kernel::services().generation(), token, error));
    kernel::services().shutdown();
    kernel::services().start();
    EXPECT_FALSE(publish_object_spawn_points(std::move(token)));
}

TEST_F(ObjectSpatialEdits, ItemVisualCaptureIsAtomicAndReportsTargetContext)
{
    const auto owner = make();
    auto* visuals = kernel::objects().components().get_or_create_item_visuals(owner);
    ASSERT_NE(visuals, nullptr);
    visuals->model_colors[2] = 44;
    visuals->model_parts[5] = 312;
    visuals->part_colors[17] = 99;
    std::array targets{
        ObjectItemVisualTarget{owner, ObjectItemVisualField::model_color, 2},
        ObjectItemVisualTarget{owner, ObjectItemVisualField::model_part, 5},
        ObjectItemVisualTarget{owner, ObjectItemVisualField::part_color, 17}};
    std::array<ObjectItemVisualAssignment, 3> rows;
    ASSERT_TRUE(capture_object_item_visual_fields(targets, rows, error)) << error;
    EXPECT_EQ(rows[0].expected, 44u);
    EXPECT_EQ(rows[0].desired, 44u);
    EXPECT_EQ(rows[1].expected, 312u);
    EXPECT_EQ(rows[2].desired, 99u);
    targets[1].slot = ObjectItemVisualState::model_part_count;
    rows[0].desired = 123;
    EXPECT_FALSE(capture_object_item_visual_fields(targets, rows, error));
    EXPECT_EQ(rows[0].desired, 123u);
    EXPECT_NE(error.find("row=1"), std::string::npos);
    EXPECT_FALSE(capture_object_item_visual_fields(targets, std::span{rows}.first(2), error));
}

TEST_F(ObjectSpatialEdits, ItemVisualPublishesIndependentSlotsAndConsumesMovedToken)
{
    const auto a = make(), b = make();
    auto& components = kernel::objects().components();
    ASSERT_NE(components.get_or_create_item_visuals(a), nullptr);
    ASSERT_NE(components.get_or_create_item_visuals(b), nullptr);
    const std::array rows{
        ObjectItemVisualAssignment{{a, ObjectItemVisualField::model_part, 0}, 0, 1200},
        ObjectItemVisualAssignment{{a, ObjectItemVisualField::model_color, 5}, 0, 175},
        ObjectItemVisualAssignment{{b, ObjectItemVisualField::part_color, 113}, 255, 12}};
    PreparedObjectItemVisualFields token;
    ASSERT_TRUE(prepare_object_item_visual_fields(rows, kernel::services().generation(), token, error, &failure)) << error;
    EXPECT_EQ(failure, FieldEditFailure::none);
    // Unselected slots do not conflict with this batch.
    components.find_item_visuals(a)->model_parts[1] = 77;
    PreparedObjectItemVisualFields moved{std::move(token)};
    EXPECT_FALSE(token.ready());
    EXPECT_FALSE(publish_object_item_visual_fields(std::move(token)));
    ASSERT_TRUE(publish_object_item_visual_fields(std::move(moved)));
    EXPECT_EQ(components.find_item_visuals(a)->model_parts[0], 1200u);
    EXPECT_EQ(components.find_item_visuals(a)->model_parts[1], 77u);
    EXPECT_EQ(components.find_item_visuals(a)->model_colors[5], 175u);
    EXPECT_EQ(components.find_item_visuals(b)->part_colors[113], 12u);
    EXPECT_FALSE(moved.ready());
    EXPECT_FALSE(publish_object_item_visual_fields(std::move(moved)));
}

TEST_F(ObjectSpatialEdits, ItemVisualRejectsInvalidRangesMissingComponentsAndRevalidatesOnPublish)
{
    const auto a = make(), b = make();
    const auto creature = kernel::objects().make<Creature>()->handle();
    auto& components = kernel::objects().components();
    ASSERT_NE(components.get_or_create_item_visuals(a), nullptr);
    // b has no visual component yet; creature is not an Item.
    PreparedObjectItemVisualFields token;
    const std::array missing_row{ObjectItemVisualAssignment{{b, ObjectItemVisualField::model_part, 0}, 0, 1}};
    EXPECT_FALSE(prepare_object_item_visual_fields(missing_row, kernel::services().generation(), token, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::target_changed);
    const std::array creature_row{ObjectItemVisualAssignment{{creature, ObjectItemVisualField::model_part, 0}, 0, 1}};
    EXPECT_FALSE(prepare_object_item_visual_fields(creature_row, kernel::services().generation(), token, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::target_changed);
    ASSERT_NE(components.get_or_create_item_visuals(b), nullptr);
    // Color value > 255 rejected.
    const std::array bad_color{ObjectItemVisualAssignment{{a, ObjectItemVisualField::model_color, 0}, 0, 256}};
    EXPECT_FALSE(prepare_object_item_visual_fields(bad_color, kernel::services().generation(), token, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::unavailable);
    const std::array bad_part_color{ObjectItemVisualAssignment{{a, ObjectItemVisualField::part_color, 0}, 255, 256}};
    EXPECT_FALSE(prepare_object_item_visual_fields(bad_part_color, kernel::services().generation(), token, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::unavailable);
    // Failed prepare preserves prior token; publish revalidates whole batch.
    std::array rows{
        ObjectItemVisualAssignment{{a, ObjectItemVisualField::model_part, 0}, 0, 5},
        ObjectItemVisualAssignment{{b, ObjectItemVisualField::model_part, 0}, 0, 9}};
    ASSERT_TRUE(prepare_object_item_visual_fields(rows, kernel::services().generation(), token, error, &failure)) << error;
    rows[1].expected = 1;
    EXPECT_FALSE(prepare_object_item_visual_fields(rows, kernel::services().generation(), token, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    EXPECT_TRUE(token.ready());
    components.find_item_visuals(b)->model_parts[0] = 3;
    EXPECT_FALSE(publish_object_item_visual_fields(std::move(token)));
    EXPECT_EQ(components.find_item_visuals(a)->model_parts[0], 0u);
    components.find_item_visuals(b)->model_parts[0] = 0;
    rows[1].expected = 0;
    ASSERT_TRUE(prepare_object_item_visual_fields(rows, kernel::services().generation(), token, error, &failure)) << error;
    components.remove_item_visuals(b);
    EXPECT_FALSE(publish_object_item_visual_fields(std::move(token)));
    EXPECT_EQ(components.find_item_visuals(a)->model_parts[0], 0u);
}

TEST_F(ObjectSpatialEdits, ItemVisualEnforcesSlotOwnerDuplicateBoundsAndServiceRestart)
{
    auto& components = kernel::objects().components();
    std::vector<ObjectItemVisualTarget> targets;
    for (size_t i = 0; i < object_item_visual_owners_limit; ++i) {
        const auto owner = make();
        ASSERT_NE(components.get_or_create_item_visuals(owner), nullptr);
        for (uint8_t slot = 0; slot < 8; ++slot) {
            targets.push_back({owner, ObjectItemVisualField::model_part, slot});
        }
    }
    ASSERT_EQ(targets.size(), object_item_visual_slots_limit);
    std::vector<ObjectItemVisualAssignment> rows(targets.size());
    ASSERT_TRUE(capture_object_item_visual_fields(targets, rows, error)) << error;
    PreparedObjectItemVisualFields token;
    ASSERT_TRUE(prepare_object_item_visual_fields(rows, kernel::services().generation(), token, error, &failure)) << error;
    ASSERT_TRUE(publish_object_item_visual_fields(std::move(token)));
    rows.push_back({{targets.front().owner, ObjectItemVisualField::model_part, 8}, 0, 1});
    EXPECT_FALSE(prepare_object_item_visual_fields(rows, kernel::services().generation(), token, error, &failure));
    rows.resize(2);
    rows[1] = rows[0];
    EXPECT_FALSE(prepare_object_item_visual_fields(rows, kernel::services().generation(), token, error, &failure));
    targets.clear();
    for (size_t i = 0; i <= object_item_visual_owners_limit; ++i) {
        const auto owner = make();
        ASSERT_NE(components.get_or_create_item_visuals(owner), nullptr);
        targets.push_back({owner, ObjectItemVisualField::model_color, 0});
    }
    rows.resize(targets.size());
    EXPECT_FALSE(capture_object_item_visual_fields(targets, rows, error));
    ASSERT_TRUE(prepare_object_item_visual_fields({}, kernel::services().generation(), token, error));
    kernel::services().shutdown();
    kernel::services().start();
    EXPECT_FALSE(publish_object_item_visual_fields(std::move(token)));
}

TEST_F(ObjectSpatialEdits, ItemPropertyCaptureIsAtomicAndHandlesAbsentComponent)
{
    const auto a = make(), b = make();
    const auto creature = kernel::objects().make<Creature>()->handle();
    auto* pa = kernel::objects().components().get_or_create_item_properties(a);
    ASSERT_NE(pa, nullptr);
    pa->entries = {
        ItemProperty{.type = 6, .subtype = 0, .cost_table = 2, .cost_value = 3, .param_table = 255, .param_value = 0, .tag = "tag_a"},
    };
    // b is a live Item without an ObjectItemPropertyState component yet -> captures empty cleanly.
    const std::array owners{a, b};
    std::array<Vector<ItemProperty>, 2> rows;
    ASSERT_TRUE(capture_object_item_properties(owners, rows, error)) << error;
    ASSERT_EQ(rows[0].size(), 1u);
    EXPECT_EQ(rows[0][0].type, 6u);
    EXPECT_EQ(rows[0][0].tag, "tag_a");
    EXPECT_TRUE(rows[1].empty());

    // Non-Item owner fails atomically and preserves output.
    const std::array bad_owners{a, creature};
    rows[0][0].type = 99;
    EXPECT_FALSE(capture_object_item_properties(bad_owners, rows, error));
    EXPECT_EQ(rows[0][0].type, 99u);
    EXPECT_FALSE(capture_object_item_properties(owners, std::span{rows}.first(1), error));
}

TEST_F(ObjectSpatialEdits, ItemPropertyPublishesCreatesUpdatesAndRevalidatesAtomically)
{
    const auto a = make(), b = make();
    auto& components = kernel::objects().components();
    ASSERT_NE(components.get_or_create_item_properties(a), nullptr);
    const ItemProperty p1{.type = 6, .subtype = 0, .cost_table = 2, .cost_value = 1, .param_table = 255, .param_value = 0, .tag = "t1"};
    const ItemProperty p2{.type = 12, .subtype = 4, .cost_table = 0, .cost_value = 0, .param_table = 255, .param_value = 0, .tag = ""};
    const std::array rows{
        ObjectItemPropertyAssignment{a, {}, {p1}},
        ObjectItemPropertyAssignment{b, {}, {p2}},
    };
    PreparedObjectItemPropertyArrays token;
    ASSERT_TRUE(prepare_object_item_properties(rows, kernel::services().generation(), token, error, &failure)) << error;
    EXPECT_EQ(failure, FieldEditFailure::none);
    // b does not have a component until publish.
    EXPECT_EQ(components.find_item_properties(b), nullptr);
    PreparedObjectItemPropertyArrays moved{std::move(token)};
    EXPECT_FALSE(token.ready());
    EXPECT_FALSE(publish_object_item_properties(std::move(token)));
    ASSERT_TRUE(publish_object_item_properties(std::move(moved)));
    ASSERT_NE(components.find_item_properties(a), nullptr);
    ASSERT_NE(components.find_item_properties(b), nullptr);
    ASSERT_EQ(components.find_item_properties(a)->entries.size(), 1u);
    EXPECT_EQ(components.find_item_properties(a)->entries[0].type, 6u);
    EXPECT_EQ(components.find_item_properties(a)->entries[0].tag, "t1");
    ASSERT_EQ(components.find_item_properties(b)->entries.size(), 1u);
    EXPECT_EQ(components.find_item_properties(b)->entries[0].type, 12u);
    EXPECT_EQ(components.find_item_properties(b)->entries[0].subtype, 4u);
    EXPECT_FALSE(moved.ready());
    EXPECT_FALSE(publish_object_item_properties(std::move(moved)));

    // Drift on b causes atomic publish rejection with zero mutation on a.
    const std::array next_rows{
        ObjectItemPropertyAssignment{a, {p1}, {}},
        ObjectItemPropertyAssignment{b, {p2}, {p1, p2}},
    };
    ASSERT_TRUE(prepare_object_item_properties(next_rows, kernel::services().generation(), token, error, &failure)) << error;
    components.find_item_properties(b)->entries.clear();
    EXPECT_FALSE(publish_object_item_properties(std::move(token)));
    ASSERT_EQ(components.find_item_properties(a)->entries.size(), 1u);
    EXPECT_EQ(components.find_item_properties(a)->entries[0].type, 6u);
}

TEST_F(ObjectSpatialEdits, ItemPropertyEnforcesBoundsUtf8DuplicatesAndServiceRestart)
{
    const auto a = make();
    PreparedObjectItemPropertyArrays token;
    // Duplicate owner rejected.
    const std::array dup{ObjectItemPropertyAssignment{a, {}, {}}, ObjectItemPropertyAssignment{a, {}, {}}};
    EXPECT_FALSE(prepare_object_item_properties(dup, kernel::services().generation(), token, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::unavailable);

    // NUL byte or oversized tag (> 256) rejected.
    const ItemProperty bad_nul{.type = 6, .tag = std::string{"a\0b", 3}};
    const std::array bad_nul_row{ObjectItemPropertyAssignment{a, {}, {bad_nul}}};
    EXPECT_FALSE(prepare_object_item_properties(bad_nul_row, kernel::services().generation(), token, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::unavailable);

    const ItemProperty bad_len{.type = 6, .tag = std::string(object_item_property_tag_limit + 1, 'x')};
    const std::array bad_len_row{ObjectItemPropertyAssignment{a, {}, {bad_len}}};
    EXPECT_FALSE(prepare_object_item_properties(bad_len_row, kernel::services().generation(), token, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::unavailable);

    // Owner limit (> 16) rejected.
    std::vector<ObjectHandle> owners;
    for (size_t i = 0; i <= object_item_property_owners_limit; ++i) {
        owners.push_back(make());
    }
    std::vector<Vector<ItemProperty>> captured(owners.size());
    EXPECT_FALSE(capture_object_item_properties(owners, captured, error));

    // Service restart invalidates prepared token.
    ASSERT_TRUE(prepare_object_item_properties({}, kernel::services().generation(), token, error));
    kernel::services().shutdown();
    kernel::services().start();
    EXPECT_FALSE(publish_object_item_properties(std::move(token)));
}
