#include <gtest/gtest.h>

#include <nw/gameplay/actions.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/equipment_changes.hpp>
#include <nw/rules/combat_scheduler.hpp>

#include <array>
#include <limits>

namespace {

using namespace nw::gameplay;

class GameplayActions : public ::testing::Test {
protected:
    nw::Area* area = nullptr;
    std::array<ActorActionState, 2> states;
    std::array<ActionMovement, 2> motions;
    std::array<ActorActionResult, 2> results;
    nw::nav::NavAreaBuildSource source;
    nw::nav::NavWorldState navigation;

    void SetUp() override
    {
        area = nw::kernel::objects().make<nw::Area>();
        ASSERT_NE(area, nullptr);
        for (size_t index = 0; index < states.size(); ++index) {
            auto* actor = nw::kernel::objects().make<nw::Creature>();
            ASSERT_NE(actor, nullptr);
            area->creatures.push_back(actor);
            actor->inventory() = nw::Inventory{1, 2, 2, actor};
            states[index].actor = actor->handle();
            ASSERT_TRUE(nw::kernel::objects().components().set_area(actor->handle(), area->handle().id));
            position(actor->handle(), {2.0f, 2.0f + static_cast<float>(index), 0.0f});
        }
        source.width = source.height = 1;
        source.surface_walkable = {0u, 1u};
        source.surface_vertices = {{0, 0, 0}, {10, 0, 0}, {0, 10, 0}, {10, 10, 0}};
        source.surface_indices = {0, 2, 1, 1, 2, 3};
        source.surface_ids = {1, 1};
        nw::nav::NavTileBuildConfig config;
        config.erosion_cells = 1;
        nw::nav::NavTiledWorldBuildStats stats;
        ASSERT_EQ(nw::nav::build_tiled_nav_world(source, {}, config, navigation, stats), nw::nav::NavStatus::ok);
    }

    void TearDown() override
    {
        area->clear();
        nw::kernel::objects().destroy(area->handle());
    }

    void position(nw::ObjectHandle object, glm::vec3 value)
    {
        ASSERT_TRUE(nw::kernel::objects().components().set_position(object, value));
    }

    nw::Item* item(glm::vec3 at = {8, 2, 0})
    {
        auto* result = nw::kernel::objects().make<nw::Item>();
        area->items.push_back(result);
        EXPECT_TRUE(nw::kernel::objects().components().set_item_layout(result->handle(), 1, 1));
        EXPECT_TRUE(nw::kernel::objects().components().set_area(result->handle(), area->handle().id));
        position(result->handle(), at);
        return result;
    }

    void submit(ActorActionRequest request)
    {
        std::array<ActorActionResult, 1> accepted;
        ASSERT_TRUE(submit_actor_actions(states, {&request, 1}, accepted));
        ASSERT_EQ(accepted[0].status, ActionStatus::accepted);
    }

    void prepare()
    {
        ASSERT_TRUE(prepare_actor_actions(area->handle(), states, motions, results));
    }

    void complete(ActionMovementStatus status = ActionMovementStatus::moving)
    {
        const std::array movement{status, status};
        ASSERT_TRUE(complete_actor_actions(area->handle(), navigation, 2.0f, states, movement, results));
    }
};

TEST_F(GameplayActions, RepeatedItemUseKeepsOneAttackAndItsOriginalCooldown)
{
    auto& components = nw::kernel::objects().components();
    for (const auto& state : states) {
        ASSERT_TRUE(components.set_vitals(state.actor, 10, 10));
    }
    const auto actor = states[0].actor;
    const auto target = states[1].actor;
    const auto ground_item = item()->handle();
    submit({.actor_index = 0, .kind = ActionKind::attack, .target = target, .ability_range = 3.5f});
    prepare();
    complete();
    ASSERT_TRUE(results[0].attack_started);
    auto& scheduler = nw::combat::active_scheduler_state();
    auto* row = scheduler.find(actor);
    ASSERT_TRUE(row);
    const auto generation = row->generation;
    const auto due = nw::kernel::events().current_tick() + 180;
    row->next_attack_tick = due;
    row->has_acted = true;
    const auto initiative = row->initiative;

    // Two clicks in the same tick. Ownership fails, and the item result must
    // still refer to the item after the attack is restored.
    const ActorActionRequest use{.actor_index = 0, .kind = ActionKind::use_item, .target = ground_item};
    submit(use);
    submit(use);
    ASSERT_TRUE(row->paused);
    EXPECT_TRUE(states[0].previous.in_guard);
    prepare();
    complete();
    EXPECT_EQ(results[0].status, ActionStatus::rejected);
    EXPECT_EQ(results[0].item, ground_item);
    EXPECT_EQ(states[0].kind, ActionKind::use_item);
    EXPECT_EQ(states[0].previous.kind, ActionKind::attack);
    EXPECT_EQ(states[0].previous.target, target);
    // Moving out of reach during the drink cannot discard the old deadline.
    position(target, {8, 2, 0});
    prepare();
    complete();
    EXPECT_EQ(states[0].phase, ActionPhase::moving);
    EXPECT_EQ(states[0].target, target);
    EXPECT_EQ(states[0].ability_range, 3.5f);
    EXPECT_FALSE(results[0].attack_started);
    position(target, {2, 3, 0});
    prepare();
    complete();
    ASSERT_TRUE(results[0].attack_started);
    row = scheduler.find(actor);
    ASSERT_TRUE(row);
    EXPECT_FALSE(row->paused);
    EXPECT_EQ(row->target, target);
    EXPECT_EQ(row->initiative, initiative);
    EXPECT_TRUE(row->has_acted);
    EXPECT_GT(row->generation, generation);
    EXPECT_EQ(row->next_attack_tick, due);
    prepare();
    complete();
    EXPECT_FALSE(results[0].attack_started);

    submit(use);
    submit({.actor_index = 0, .kind = ActionKind::move_to, .destination = {6, 2, 0}});
    prepare();
    EXPECT_EQ(motions[0].kind, ActionMovementKind::move_to);
    EXPECT_EQ(states[0].previous.target, nw::ObjectHandle{});
    EXPECT_FALSE(scheduler.find(actor));
}

TEST_F(GameplayActions, InterruptedPursuitRechecksTargetAndHonorsReplacement)
{
    auto& components = nw::kernel::objects().components();
    for (const auto& state : states) {
        ASSERT_TRUE(components.set_vitals(state.actor, 10, 10));
    }
    const auto target = states[1].actor;
    const ActorActionRequest use{.actor_index = 0, .kind = ActionKind::use_item, .target = item()->handle()};
    position(target, {8, 2, 0});
    submit({.actor_index = 0, .kind = ActionKind::attack, .target = target});
    prepare();
    ASSERT_EQ(states[0].phase, ActionPhase::moving);
    submit(use);
    EXPECT_FALSE(states[0].previous.in_guard);
    position(target, {6, 2, 0});
    prepare();
    complete();
    prepare();
    EXPECT_EQ(motions[0].kind, ActionMovementKind::move_to);
    EXPECT_EQ(motions[0].destination, glm::vec3(6, 2, 0));

    submit(use);
    const auto other = nw::kernel::objects().make<nw::Creature>();
    ASSERT_TRUE(other);
    area->creatures.push_back(other);
    ASSERT_TRUE(components.set_area(other->handle(), area->handle().id));
    ASSERT_TRUE(components.set_vitals(other->handle(), 10, 10));
    position(other->handle(), {2, 8, 0});
    submit({.actor_index = 0, .kind = ActionKind::attack, .target = other->handle()});
    prepare();
    EXPECT_EQ(motions[0].destination, glm::vec3(2, 8, 0));
    EXPECT_EQ(states[0].previous.target, nw::ObjectHandle{});

    submit(use);
    ASSERT_TRUE(components.set_vitals(other->handle(), 0, 10));
    prepare();
    complete();
    prepare();
    EXPECT_EQ(motions[0].kind, ActionMovementKind::stop);
    EXPECT_EQ(states[0].previous.kind, ActionKind::cancel);
    EXPECT_EQ(states[0].phase, ActionPhase::finished);
    EXPECT_EQ(states[0].previous.target, nw::ObjectHandle{});

    submit({.actor_index = 0, .kind = ActionKind::attack, .target = target});
    submit(use);
    ASSERT_TRUE(components.set_area(target, nw::object_invalid));
    prepare();
    complete();
    prepare();
    EXPECT_EQ(motions[0].kind, ActionMovementKind::stop);
    EXPECT_EQ(states[0].previous.kind, ActionKind::cancel);
    EXPECT_EQ(states[0].phase, ActionPhase::finished);
}

TEST_F(GameplayActions, ProfileKeepsOnePointMoveAndExplicitCommandsTakePrecedence)
{
    ASSERT_TRUE(nw::kernel::objects().components().set_vitals(states[0].actor, 10, 10));
    const auto target = item()->handle();
    const ActorActionRequest walk{.actor_index = 0, .kind = ActionKind::move_to, .destination = {8, 2, 0}};
    const ActorActionRequest use{.actor_index = 0, .kind = ActionKind::use_item, .target = target};
    submit(walk);
    prepare();
    submit(use);
    submit(use);
    prepare();
    complete();
    ASSERT_EQ(results[0].status, ActionStatus::rejected);
    ASSERT_EQ(states[0].previous.kind, ActionKind::move_to);
    prepare();
    EXPECT_EQ(motions[0].kind, ActionMovementKind::move_to);
    EXPECT_EQ(motions[0].destination, walk.destination);
    EXPECT_EQ(states[0].previous.kind, ActionKind::cancel);

    // Cancellation between the result and the next prepare must win.
    submit(use);
    prepare();
    complete();
    submit({.actor_index = 0, .kind = ActionKind::cancel});
    prepare();
    EXPECT_EQ(states[0].previous.kind, ActionKind::cancel);
    EXPECT_EQ(results[0].status, ActionStatus::cancelled);

    // The profile opts out of resuming after a pickup. A move issued to
    // approach an object is not an independent ground click either.
    submit(walk);
    submit({.actor_index = 0, .kind = ActionKind::pickup, .target = target});
    EXPECT_EQ(states[0].previous.kind, ActionKind::cancel);
    submit({.actor_index = 0, .kind = ActionKind::move_to, .target = target, .destination = walk.destination});
    submit(use);
    EXPECT_EQ(states[0].previous.kind, ActionKind::cancel);
}

TEST_F(GameplayActions, PackPlacementCommitsOnlyAtTickAndRejectsUnavailableCells)
{
    auto* target = item({2, 2, 0});
    auto* blocker = item({2, 2, 0});
    for (auto* picked : {target, blocker}) {
        submit({.actor_index = 0, .kind = ActionKind::pickup, .target = picked->handle()});
        prepare();
        complete();
        ASSERT_TRUE(results[0].ok());
    }
    auto* actor = nw::kernel::objects().get<nw::Creature>(states[0].actor);
    ASSERT_NE(actor, nullptr);
    auto& pack = actor->inventory();
    const auto before = pack.items[0];
    const auto version = actor->equipment.equip_version;
    const auto blocked = pack.xy_to_slot(pack.items[1].pos_x, pack.items[1].pos_y);
    submit({.actor_index = 0, .kind = ActionKind::move_inventory, .target = target->handle(), .inventory_cell = {0, 0, 1}});
    prepare();
    EXPECT_EQ(pack.items[0], before);
    complete();
    ASSERT_TRUE(results[0].ok());
    EXPECT_TRUE(results[0].changed);
    EXPECT_FALSE(results[0].equipment_changed);
    EXPECT_EQ(std::pair(pack.items[0].pos_x, pack.items[0].pos_y), pack.slot_to_xy({0, 0, 1}));
    EXPECT_EQ(actor->equipment.equip_version, version);
    const auto placed = pack.items[0];
    submit({.actor_index = 0, .kind = ActionKind::move_inventory, .target = target->handle(), .inventory_cell = blocked});
    prepare();
    complete();
    EXPECT_EQ(results[0].status, ActionStatus::rejected);
    EXPECT_FALSE(results[0].changed);
    EXPECT_EQ(pack.items[0], placed);
}

TEST_F(GameplayActions, ApproachRequestsMovementAndCommitsOnlyOnce)
{
    auto* target = item();
    submit({.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()});
    prepare();
    EXPECT_EQ(motions[0].kind, ActionMovementKind::move_to);
    EXPECT_EQ(motions[0].destination, glm::vec3(8, 2, 0));
    complete();
    EXPECT_EQ(results[0].status, ActionStatus::none);
    EXPECT_EQ(area->items.size(), 1u);
    prepare();
    EXPECT_EQ(motions[0].kind, ActionMovementKind::none);
    position(states[0].actor, {7, 2, 0});
    complete();
    ASSERT_EQ(results[0].status, ActionStatus::applied);
    EXPECT_TRUE(results[0].changed);
    EXPECT_EQ(states[0].phase, ActionPhase::finished);
    EXPECT_TRUE(area->items.empty());

    // Even if the same item returns to the world, the completed action cannot
    // execute its transfer again on a later tick.
    const std::array drop{nw::ItemTransfer{target->handle(), nw::ItemTransferDirection::drop}};
    ASSERT_TRUE(nw::transfer_area_items(area->handle(), states[0].actor, navigation, 2.0f, drop).ok());
    complete(ActionMovementStatus::arrived);
    EXPECT_EQ(results[0].status, ActionStatus::none);
    EXPECT_EQ(area->items.size(), 1u);
}

TEST_F(GameplayActions, MapDropStaysInPackUntilReachableAndCanBeCancelled)
{
    auto* target = item({2, 2, 0});
    auto& pack = area->creatures.front()->inventory();
    submit({.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()});
    prepare();
    complete();
    ASSERT_TRUE(pack.has_item(target));
    const glm::vec3 point{8, 2, 0};
    const ActorActionRequest drop{.actor_index = 0, .kind = ActionKind::drop, .target = target->handle(), .destination = point, .drop_at_point = true};
    submit(drop);
    prepare();
    EXPECT_EQ(motions[0].kind, ActionMovementKind::move_to);
    EXPECT_EQ(motions[0].destination, point);
    complete();
    EXPECT_TRUE(pack.has_item(target));
    EXPECT_TRUE(area->items.empty());
    submit({.actor_index = 0, .kind = ActionKind::cancel});
    prepare();
    EXPECT_EQ(results[0].status, ActionStatus::cancelled);
    complete(ActionMovementStatus::arrived);
    EXPECT_TRUE(pack.has_item(target));

    submit(drop);
    prepare();
    complete(ActionMovementStatus::failed);
    EXPECT_EQ(results[0].status, ActionStatus::movement_failed);
    EXPECT_TRUE(pack.has_item(target));
    submit(drop);
    prepare();
    complete(ActionMovementStatus::arrived);
    EXPECT_EQ(results[0].transfer_status, nw::ItemTransferStatus::out_of_reach);
    EXPECT_TRUE(pack.has_item(target));

    position(states[0].actor, {9, 2, 0});
    auto blocked = drop;
    blocked.destination = {10.5f, 2, 0};
    submit(blocked);
    prepare();
    complete(ActionMovementStatus::arrived);
    EXPECT_EQ(results[0].transfer_status, nw::ItemTransferStatus::blocked);
    EXPECT_TRUE(pack.has_item(target));
    EXPECT_TRUE(area->items.empty());

    position(states[0].actor, {7.3f, 2, 0});
    submit(drop);
    prepare();
    complete();
    EXPECT_TRUE(results[0].changed);
    EXPECT_FALSE(pack.has_item(target));
    EXPECT_EQ(nw::kernel::objects().components().find_spatial(target->handle())->position, point);
    complete();
    EXPECT_FALSE(results[0].changed);
    EXPECT_EQ(area->items.size(), 1u);
}

TEST_F(GameplayActions, EquippedDropWithFullPackCommitsOnceAtContact)
{
    auto* actor = area->creatures.front();
    auto* target = item({2, 2, 0});
    auto* filler = item({2, 2, 0});
    ASSERT_TRUE(nw::kernel::objects().components().set_item_layout(filler->handle(), 2, 2));
    const auto pickup = [&](nw::Item* value) {
        submit({.actor_index = 0, .kind = ActionKind::pickup, .target = value->handle()});
        prepare();
        complete();
        ASSERT_TRUE(results[0].ok());
    };
    ASSERT_NO_FATAL_FAILURE(pickup(target));
    constexpr int32_t hand = static_cast<int32_t>(nw::EquipIndex::righthand);
    const std::array change{nw::EquipmentChange{hand, {}, target->handle()}};
    const auto batch = nw::prepare_equipment_changes(actor->handle(), change);
    ASSERT_TRUE(batch);
    ASSERT_TRUE(nw::apply_equipment_changes(*batch));
    ASSERT_NO_FATAL_FAILURE(pickup(filler));
    ASSERT_LT(actor->inventory().find_slot(1, 1).page, 0);
    const auto version = actor->equipment.equip_version;
    const glm::vec3 point{8, 2, 0};
    const ActorActionRequest drop{.actor_index = 0, .kind = ActionKind::drop, .target = target->handle(), .destination = point, .slot = hand, .drop_at_point = true};
    auto& action = states[0];
    action.pickup_ticks = 3;
    submit(drop);
    prepare();
    complete();
    ASSERT_EQ(action.phase, ActionPhase::moving);
    position(action.actor, {7.5f, 2, 0});
    prepare();
    complete();
    ASSERT_EQ(action.phase, ActionPhase::grabbing);
    submit({.actor_index = 0, .kind = ActionKind::cancel});
    prepare();
    EXPECT_EQ(results[0].status, ActionStatus::cancelled);
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::righthand), target);
    EXPECT_EQ(actor->equipment.equip_version, version);
    EXPECT_TRUE(area->items.empty());

    submit(drop);
    prepare();
    complete();
    for (uint32_t i = 0; i < action.pickup_ticks; ++i) {
        ASSERT_EQ(action.phase, ActionPhase::grabbing);
        EXPECT_EQ(item_action_pose(action) & item_pose_tick_mask, i);
        EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::righthand), target);
        EXPECT_TRUE(area->items.empty());
        prepare();
        EXPECT_EQ(motions[0].kind, ActionMovementKind::stop);
        complete();
    }
    ASSERT_TRUE(results[0].changed);
    EXPECT_TRUE(results[0].equipment_changed);
    EXPECT_EQ(nw::get_equipped_item(actor, nw::EquipIndex::righthand), nullptr);
    ASSERT_EQ(area->items.size(), 1u);
    EXPECT_EQ(area->items.front(), target);
    EXPECT_EQ(nw::kernel::objects().components().find_spatial(target->handle())->position, point);
    for (uint32_t i = action.pickup_ticks; i > 0; --i) {
        ASSERT_EQ(action.phase, ActionPhase::recovering);
        EXPECT_EQ(item_action_pose(action) & item_pose_tick_mask, i);
        prepare();
        complete();
        EXPECT_FALSE(results[0].changed);
    }
    EXPECT_EQ(action.phase, ActionPhase::finished);
    EXPECT_EQ(actor->equipment.equip_version, version + 1);
    EXPECT_EQ(actor->inventory().size(), 1u);
    EXPECT_TRUE(actor->inventory().has_item(filler));
}

TEST_F(GameplayActions, CompetingActorsHaveOneOwnerInStableRowOrder)
{
    auto* target = item({3, 2, 0});
    const std::array requests{
        ActorActionRequest{.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()},
        ActorActionRequest{.actor_index = 1, .kind = ActionKind::pickup, .target = target->handle()},
    };
    ASSERT_TRUE(submit_actor_actions(states, requests, results));
    prepare();
    complete();
    EXPECT_EQ(results[0].status, ActionStatus::applied);
    EXPECT_EQ(results[1].status, ActionStatus::rejected);
    EXPECT_EQ(results[1].transfer_status, nw::ItemTransferStatus::invalid_ownership);
    EXPECT_TRUE(nw::kernel::objects().get<nw::Creature>(states[0].actor)->inventory().has_item(target));
    EXPECT_FALSE(nw::kernel::objects().get<nw::Creature>(states[1].actor)->inventory().has_item(target));
    EXPECT_TRUE(area->items.empty());
}

TEST_F(GameplayActions, CancellationStopsTheOwnedApproachWithoutTransferring)
{
    auto* target = item();
    submit({.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()});
    prepare();
    submit({.actor_index = 0, .kind = ActionKind::cancel});
    prepare();
    EXPECT_EQ(motions[0].kind, ActionMovementKind::stop);
    EXPECT_EQ(results[0].status, ActionStatus::cancelled);
    position(states[0].actor, {7, 2, 0});
    complete(ActionMovementStatus::arrived);
    EXPECT_EQ(results[0].status, ActionStatus::none);
    EXPECT_EQ(area->items.size(), 1u);
}

TEST_F(GameplayActions, ReplacementMoveDoesNotLeavePickupWaiting)
{
    auto* target = item();
    submit({.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()});
    prepare();
    submit({.actor_index = 0, .kind = ActionKind::move_to, .destination = {7, 2, 0}});
    prepare();
    EXPECT_EQ(motions[0].destination, glm::vec3(7, 2, 0));
    position(states[0].actor, {7, 2, 0});
    complete(ActionMovementStatus::arrived);
    EXPECT_EQ(results[0].status, ActionStatus::applied);
    EXPECT_FALSE(results[0].changed);
    EXPECT_EQ(area->items.size(), 1u);
}

TEST_F(GameplayActions, MovedOrRemovedTargetsAreRevalidated)
{
    auto* target = item();
    submit({.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()});
    prepare();
    position(target->handle(), {7, 3, 0});
    prepare();
    EXPECT_EQ(motions[0].kind, ActionMovementKind::move_to);
    EXPECT_EQ(motions[0].destination, glm::vec3(7, 3, 0));
    area->items.clear();
    nw::kernel::objects().destroy(target->handle());
    prepare();
    EXPECT_EQ(motions[0].kind, ActionMovementKind::stop);
    EXPECT_EQ(results[0].status, ActionStatus::rejected);
    EXPECT_EQ(results[0].transfer_status, nw::ItemTransferStatus::invalid_ownership);
}

TEST_F(GameplayActions, FailedAndPartialApproachesDoNotTransfer)
{
    auto* target = item();
    const ActorActionRequest pickup{.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()};
    submit(pickup);
    prepare();
    complete(ActionMovementStatus::failed);
    EXPECT_EQ(results[0].status, ActionStatus::movement_failed);
    EXPECT_EQ(area->items.size(), 1u);
    submit(pickup);
    prepare();
    complete(ActionMovementStatus::arrived);
    EXPECT_EQ(results[0].status, ActionStatus::rejected);
    EXPECT_EQ(results[0].transfer_status, nw::ItemTransferStatus::out_of_reach);
    EXPECT_EQ(area->items.size(), 1u);
}

TEST_F(GameplayActions, MalformedRequestsAndBatchesPreserveActiveWork)
{
    auto* target = item();
    submit({.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()});
    const std::array invalid{
        ActorActionRequest{.actor_index = 3},
        ActorActionRequest{.actor_index = 0, .kind = ActionKind::move_to, .destination = {std::numeric_limits<float>::quiet_NaN(), 0, 0}},
    };
    ASSERT_TRUE(submit_actor_actions(states, invalid, results));
    EXPECT_EQ(results[0].status, ActionStatus::invalid_input);
    EXPECT_EQ(results[1].status, ActionStatus::invalid_input);
    EXPECT_EQ(states[0].kind, ActionKind::pickup);
    EXPECT_EQ(states[0].phase, ActionPhase::requested);
    EXPECT_FALSE(prepare_actor_actions(area->handle(), states, {}, results));
    EXPECT_EQ(states[0].phase, ActionPhase::requested);
    const std::array motion{ActionMovementStatus::arrived, ActionMovementStatus::arrived};
    EXPECT_FALSE(complete_actor_actions(area->handle(), navigation, -1.0f, states, motion, results));
    EXPECT_EQ(area->items.size(), 1u);
}

TEST_F(GameplayActions, GrabCommitsAtTheSimulationBoundaryOnlyOnce)
{
    auto* target = item({3, 2, 0});
    states[0].pickup_ticks = 30;
    submit({.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()});
    prepare();
    complete();
    ASSERT_EQ(states[0].phase, ActionPhase::grabbing);
    EXPECT_EQ(states[0].elapsed_ticks, 0u);
    for (uint32_t tick = 1; tick < 30; ++tick) {
        prepare();
        EXPECT_EQ(motions[0].kind, ActionMovementKind::stop);
        complete(ActionMovementStatus::arrived);
        EXPECT_EQ(states[0].elapsed_ticks, tick);
        EXPECT_FALSE(results[0].changed);
        EXPECT_EQ(area->items.size(), 1u);
    }
    complete(ActionMovementStatus::arrived);
    ASSERT_EQ(results[0].status, ActionStatus::applied);
    EXPECT_TRUE(results[0].changed);
    EXPECT_TRUE(area->items.empty());
    EXPECT_EQ(states[0].phase, ActionPhase::recovering);
    complete();
    EXPECT_FALSE(results[0].changed);
    submit({.actor_index = 0, .kind = ActionKind::cancel});
    prepare();
    EXPECT_EQ(results[0].status, ActionStatus::cancelled);
    EXPECT_TRUE(nw::kernel::objects().get<nw::Creature>(states[0].actor)->inventory().has_item(target));
}

TEST_F(GameplayActions, ReplacingGrabBeforeCommitLeavesTheItemOnTheGround)
{
    auto* target = item({3, 2, 0});
    states[0].pickup_ticks = 2;
    submit({.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()});
    prepare();
    complete();
    complete(ActionMovementStatus::arrived);
    ASSERT_EQ(states[0].elapsed_ticks, 1u);
    submit({.actor_index = 0, .kind = ActionKind::move_to, .destination = {4, 2, 0}});
    prepare();
    complete(ActionMovementStatus::arrived);
    EXPECT_FALSE(results[0].changed);
    EXPECT_EQ(area->items.size(), 1u);
    EXPECT_EQ(states[0].elapsed_ticks, 0u);
    EXPECT_EQ(states[0].pickup_ticks, 2u);
}

TEST_F(GameplayActions, GrabRevalidatesTargetAtCommit)
{
    auto* target = item({3, 2, 0});
    states[0].pickup_ticks = 1;
    submit({.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()});
    prepare();
    complete();
    position(target->handle(), {8, 2, 0});
    prepare();
    complete(ActionMovementStatus::arrived);
    EXPECT_EQ(results[0].status, ActionStatus::rejected);
    EXPECT_EQ(results[0].transfer_status, nw::ItemTransferStatus::out_of_reach);
    EXPECT_EQ(area->items.size(), 1u);
}

TEST_F(GameplayActions, CompetingGrabsStillHaveOnlyOneOwner)
{
    auto* target = item({3, 2, 0});
    for (auto& state : states) {
        state.pickup_ticks = 2;
    }
    const std::array requests{
        ActorActionRequest{.actor_index = 0, .kind = ActionKind::pickup, .target = target->handle()},
        ActorActionRequest{.actor_index = 1, .kind = ActionKind::pickup, .target = target->handle()},
    };
    ASSERT_TRUE(submit_actor_actions(states, requests, results));
    prepare();
    complete();
    complete(ActionMovementStatus::arrived);
    // All unfinished progress survives a value copy, without animation state,
    // callbacks, or a rendering clock. This is not world serialization.
    const auto saved = states;
    states = {};
    states = saved;
    complete(ActionMovementStatus::arrived);
    EXPECT_EQ(results[0].status, ActionStatus::applied);
    EXPECT_EQ(results[1].status, ActionStatus::rejected);
    EXPECT_TRUE(nw::kernel::objects().get<nw::Creature>(states[0].actor)->inventory().has_item(target));
    EXPECT_FALSE(nw::kernel::objects().get<nw::Creature>(states[1].actor)->inventory().has_item(target));
}

} // namespace
