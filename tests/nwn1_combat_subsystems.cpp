#include <gtest/gtest.h>

#include "test_kernel_restore.hpp"

#include "nwn1_script_test_helpers.hpp"
#include <nw/gameplay/actions.hpp>
#include <nw/kernel/EventSystem.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/nav/NavTileBuild.hpp>
#include <nw/nav/NavWorld.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaSpatialIndex.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/rules/Dice.hpp>
#include <nw/rules/combat.hpp>
#include <nw/rules/combat_scheduler.hpp>
#include <nw/rules/effects.hpp>
#include <nw/server/sim_navigation.hpp>
#include <nw/server/sim_world.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <vector>

namespace {
using namespace nw;

struct ScopedCombatObjects {
    std::vector<ObjectHandle> handles;

    Area* make_area()
    {
        auto* a = kernel::objects().make<Area>();
        if (a) { handles.push_back(a->handle()); }
        return a;
    }

    Creature* make_creature()
    {
        auto* c = kernel::objects().make<Creature>();
        if (c) { handles.push_back(c->handle()); }
        return c;
    }

    Creature* load_creature(const char* path)
    {
        auto* c = kernel::objects().load_file<Creature>(path);
        if (c) { handles.push_back(c->handle()); }
        return c;
    }

    Item* make_item()
    {
        auto* it = kernel::objects().make<Item>();
        if (it) { handles.push_back(it->handle()); }
        return it;
    }

    ~ScopedCombatObjects()
    {
        auto& objs = kernel::objects();
        for (auto it = handles.rbegin(); it != handles.rend(); ++it) {
            if (objs.valid(*it)) {
                objs.destroy(*it);
            }
        }
    }
};

void place_in_area(ObjectHandle obj, ObjectID area_id, glm::vec3 pos)
{
    Location loc;
    loc.area = area_id;
    loc.position = pos;
    loc.orientation = {1.0f, 0.0f, 0.0f};
    ASSERT_TRUE(kernel::objects().components().set_location(obj, loc));
    reindex_area_spatials(kernel::objects().components(), std::span{&area_id, 1});
}

struct ScopedSeededRng {
    DiceRng rng;
    DiceRng* prev = nullptr;

    explicit ScopedSeededRng(uint64_t seed)
        : rng(DiceRng::from_seed(seed))
        , prev(bind_active_dice_rng(&rng))
    {
    }

    ~ScopedSeededRng()
    {
        bind_active_dice_rng(prev);
    }
};

void set_vitals(ObjectHandle obj, int32_t hp_cur, int32_t hp_max)
{
    auto& components = kernel::objects().components();
    components.set_vitals(obj, hp_cur, hp_max);
}

TEST(Nwn1CombatSubsystems, SpatialFlankingAndFiringIntoMelee)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.spatial_flanking_fim", R"(
import core.item as CoreItem;
import core.object as Obj;
import nwn1.combat as NC;
import nwn1.constants as Const;
import nwn1.creature_state as Cre;
import nwn1.effects as nwn1eff;
import nwn1.init as Init;
import nwn1.spatial_combat as Spatial;
from nwn1.propsets import { CreatureHealth, ItemStats };

fn set_faction(cre: Creature, faction: int) {
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = faction;
    h.hp_max = 100;
    h.hp_current = 100;
}

fn check_flanked(target: Creature, attacker: Creature, dist_sq: float): int {
    Init.init();
    return NC.is_flanked(target, attacker, dist_sq) ? 1 : 0;
}

fn check_fim(attacker: Creature, target: Creature): int {
    Init.init();
    return Spatial.is_firing_into_melee(attacker, target) ? 1 : 0;
}

fn grant_feat(cre: Creature, feat_id: int) {
    Cre.add_feat(cre, Const.Feat(feat_id));
}

fn revoke_feat(cre: Creature, feat_id: int) {
    Cre.remove_feat(cre, Const.Feat(feat_id));
}

fn equip_base_item(cre: Creature, it: Item, base_item_id: int): int {
    var st = get_propset!(ItemStats)(it);
    st.base_item = base_item_id;
    return CoreItem.equip_item_in_slot(cre, it, Const.equip_index_righthand) ? 1 : 0;
}

fn explain_ab(attacker: Creature, target: Creature): int {
    Init.init();
    return NC.explain_attack(attacker, target as object).attack_bonus;
}

fn paralyze_target(target: Creature) {
    Init.init();
    Obj.apply_effect(target as object, nwn1eff.paralyze(30.0));
}
)"),
        nullptr);

    ScopedCombatObjects scope;
    auto* area = scope.make_area();
    auto* attacker = scope.load_creature("test_data/user/development/dexweapfin.utc");
    auto* ally = scope.load_creature("test_data/user/development/drorry.utc");
    auto* target = scope.load_creature("test_data/user/development/nw_chicken.utc");
    auto* bow = scope.make_item();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(attacker, nullptr);
    ASSERT_NE(ally, nullptr);
    ASSERT_NE(target, nullptr);
    ASSERT_NE(bow, nullptr);

    auto call_void = [&](const char* fn, Vector<smalls::Value> args) {
        auto r = rt.execute_script("test.spatial_flanking_fim", fn, args);
        ASSERT_TRUE(r.ok()) << fn << ": " << r.error_message;
    };
    auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
        auto r = rt.execute_script("test.spatial_flanking_fim", fn, args);
        EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
        return r.value.data.ival;
    };

    call_void("set_faction", {nwn1::bridge::make_object_arg(attacker->handle()), smalls::Value::make_int(0)});
    call_void("set_faction", {nwn1::bridge::make_object_arg(ally->handle()), smalls::Value::make_int(0)});
    call_void("set_faction", {nwn1::bridge::make_object_arg(target->handle()), smalls::Value::make_int(1)});

    // Target at (10,10), attacker at (9,10) — no ally nearby -> NOT flanked (off_target proxy gone).
    place_in_area(target->handle(), area->handle().id, {10.0f, 10.0f, 0.0f});
    place_in_area(attacker->handle(), area->handle().id, {9.0f, 10.0f, 0.0f});
    place_in_area(ally->handle(), area->handle().id, {25.0f, 10.0f, 0.0f});
    EXPECT_EQ(call_int("check_flanked", {nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(attacker->handle()), smalls::Value::make_float(1.0f)}), 0);

    // Ally on the SAME side (9, 10.5) -> dot product > 0 -> NOT flanked.
    place_in_area(ally->handle(), area->handle().id, {9.0f, 10.5f, 0.0f});
    EXPECT_EQ(call_int("check_flanked", {nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(attacker->handle()), smalls::Value::make_float(1.0f)}), 0);

    // Ally on the OPPOSITE side (11, 10) within melee reach -> FLANKED!
    place_in_area(ally->handle(), area->handle().id, {11.0f, 10.0f, 0.0f});
    EXPECT_EQ(call_int("check_flanked", {nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(attacker->handle()), smalls::Value::make_float(1.0f)}), 1);

    // Defensive Awareness II (950) negates flanking.
    call_void("grant_feat", {nwn1::bridge::make_object_arg(target->handle()), smalls::Value::make_int(950)});
    EXPECT_EQ(call_int("check_flanked", {nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(attacker->handle()), smalls::Value::make_float(1.0f)}), 0);
    call_void("revoke_feat", {nwn1::bridge::make_object_arg(target->handle()), smalls::Value::make_int(950)});

    // Helpless ally cannot flank.
    call_void("paralyze_target", {nwn1::bridge::make_object_arg(ally->handle())});
    EXPECT_EQ(call_int("check_flanked", {nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(attacker->handle()), smalls::Value::make_float(1.0f)}), 0);

    // Firing into melee: fresh non-paralyzed ally adjacent to target, attacker fires longbow from 10m away.
    auto* ally2 = scope.load_creature("test_data/user/development/drorry.utc");
    ASSERT_NE(ally2, nullptr);
    call_void("set_faction", {nwn1::bridge::make_object_arg(ally2->handle()), smalls::Value::make_int(0)});
    ASSERT_EQ(call_int("equip_base_item", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(bow->handle()), smalls::Value::make_int(8)}), 1); // longbow
    call_void("revoke_feat", {nwn1::bridge::make_object_arg(attacker->handle()), smalls::Value::make_int(27)});                                                               // ensure no Point Blank Shot
    place_in_area(attacker->handle(), area->handle().id, {0.0f, 10.0f, 0.0f});
    place_in_area(ally2->handle(), area->handle().id, {30.0f, 10.0f, 0.0f});
    EXPECT_EQ(call_int("check_fim", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle())}), 0);
    const int ab_clear = call_int("explain_ab", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle())});

    // Move ally2 into melee reach of target -> -4 firing-into-melee penalty.
    place_in_area(ally2->handle(), area->handle().id, {11.0f, 10.0f, 0.0f});
    EXPECT_EQ(call_int("check_fim", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle())}), 1);
    const int ab_in_melee = call_int("explain_ab", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle())});
    EXPECT_EQ(ab_in_melee, ab_clear - 4);

    // Point Blank Shot (feat 27 in NWN1) negates the -4 firing-into-melee penalty.
    call_void("grant_feat", {nwn1::bridge::make_object_arg(attacker->handle()), smalls::Value::make_int(27)});
    const int ab_with_pbs = call_int("explain_ab", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle())});
    EXPECT_EQ(ab_with_pbs, ab_clear);
}

TEST(Nwn1CombatSubsystems, MeleeApproachIncludesTheTargetsHitDistance)
{
    auto& rt = kernel::runtime();
    ASSERT_TRUE(combat::initialize_policy(rt));
    ASSERT_NE(rt.load_module_from_source("test.melee_spacing", R"(
import core.item as CoreItem;
import nwn1.constants as Const;
from nwn1.propsets import { CreatureAppearance, ItemStats };

fn equip(cre: Creature, weapon: Item, base: int) {
    var stats = get_propset!(ItemStats)(weapon);
    stats.base_item = base;
    CoreItem.equip_item_in_slot(cre, weapon, Const.equip_index_righthand);
}

fn set_appearance(cre: Creature, id: int) {
    var appearance = get_propset!(CreatureAppearance)(cre);
    appearance.appearance = id;
}
)"),
        nullptr);
    ScopedCombatObjects scope;
    auto* attacker = scope.load_creature("test_data/user/development/dexweapfin.utc");
    auto* target = scope.make_creature();
    auto* dagger = scope.make_item();
    auto* bow = scope.make_item();
    ASSERT_TRUE(attacker && target && dagger && bow);
    const auto equip = [&](Item* weapon, int id) {
        auto result = rt.execute_script("test.melee_spacing", "equip",
            {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(id)});
        ASSERT_TRUE(result.ok()) << result.error_message;
    };
    const auto appearance = [&](Creature* actor, int id) {
        auto result = rt.execute_script("test.melee_spacing", "set_appearance",
            {nwn1::bridge::make_object_arg(actor->handle()), smalls::Value::make_int(id)});
        ASSERT_TRUE(result.ok()) << result.error_message;
    };

    ASSERT_NO_FATAL_FAILURE(equip(dagger, 22));
    const auto check_windup = [&](int ticks) {
        const auto result = rt.execute_script("nwn1.combat", "resolve_attack_windup_ticks",
            {nwn1::bridge::make_object_arg(attacker->handle())});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_EQ(result.value.data.ival, ticks);
    };
    ASSERT_NO_FATAL_FAILURE(check_windup(30));
    ASSERT_NO_FATAL_FAILURE(appearance(attacker, 6)); // Human
    ASSERT_NO_FATAL_FAILURE(appearance(target, 181)); // Wolf
    EXPECT_FLOAT_EQ(combat::resolve_attack_range(target, 2.5f, attacker->handle()), 2.6f);
    const std::array<const Creature*, 3> attackers{attacker, attacker, nullptr};
    const std::array targets{target->handle(), dagger->handle(), target->handle()};
    std::array<float, 3> ranges{};
    EXPECT_FALSE(combat::resolve_attack_ranges(attackers, ranges, 2.5f, std::span{targets}.first(1)));
    EXPECT_FLOAT_EQ(ranges.front(), 0.0f);
    ASSERT_TRUE(combat::resolve_attack_ranges(attackers, ranges, 2.5f, targets));
    EXPECT_FLOAT_EQ(ranges[0], 1.8f);
    EXPECT_FLOAT_EQ(ranges[1], 1.1f);
    EXPECT_FLOAT_EQ(ranges[2], 2.5f);
    EXPECT_FLOAT_EQ(combat::resolve_attack_range(attacker), 1.1f);
    // A pursuing attack retains its state while either endpoint changes size.
    auto& components = kernel::objects().components();
    server::AreaSimState shard;
    server::AreaNavigationState navigation;
    shard.actor_handles = {attacker->handle(), target->handle()};
    shard.poses.resize(2);
    shard.routes.resize(2);
    shard.actions.resize(2);
    shard.dirty_pose_bits.resize(1);
    shard.actor_index_by_handle.emplace(target->handle().to_ull(), 1);
    auto& action = shard.actions[0];
    action.actor = attacker->handle();
    action.target = target->handle();
    action.kind = gameplay::ActionKind::attack;
    action.phase = gameplay::ActionPhase::moving;
    action.ability_range = ranges[0];
    ASSERT_TRUE(components.set_scale(target->handle(), {1, 2, 3}));
    server::refresh_area_actor_dimensions(shard, navigation);
    EXPECT_FLOAT_EQ(action.ability_range, 2.5f);
    ASSERT_TRUE(components.set_scale(attacker->handle(), {0.5f, 0.25f, 1.0f}));
    server::refresh_area_actor_dimensions(shard, navigation);
    EXPECT_FLOAT_EQ(action.ability_range, 1.95f);
    EXPECT_EQ(action.phase, gameplay::ActionPhase::moving);
    ASSERT_TRUE(components.set_scale(target->handle(), glm::vec3{1.0f}));
    ASSERT_TRUE(components.set_scale(attacker->handle(), glm::vec3{1.0f}));
    server::refresh_area_actor_dimensions(shard, navigation);
    EXPECT_FLOAT_EQ(action.ability_range, 1.8f);
    ASSERT_NO_FATAL_FAILURE(appearance(attacker, 5)); // Half-orc, weapon scale 1.3
    EXPECT_FLOAT_EQ(combat::resolve_attack_range(attacker, 2.5f, target->handle()), 2.13f);
    ASSERT_NO_FATAL_FAILURE(appearance(attacker, 6));
    ASSERT_NO_FATAL_FAILURE(appearance(target, 6));
    EXPECT_FLOAT_EQ(combat::resolve_attack_range(attacker, 2.5f, target->handle()), 1.4f);
    ASSERT_TRUE(components.set_scale(target->handle(), {5, 5, 1}));
    // The two bodies touch at 3 m, beyond the nominal 1.1 + 1.5 m.
    EXPECT_FLOAT_EQ(combat::resolve_attack_range(attacker, 2.5f, target->handle()), 3.01f);
    ASSERT_TRUE(components.set_scale(target->handle(), glm::vec3{1}));
    ASSERT_NO_FATAL_FAILURE(appearance(target, -1));
    EXPECT_FLOAT_EQ(combat::resolve_attack_range(target, 2.5f, attacker->handle()), 2.0f);
    EXPECT_FLOAT_EQ(combat::resolve_attack_range(attacker, 2.5f, target->handle()), 1.1f);
    ASSERT_NO_FATAL_FAILURE(appearance(target, 181));
    ASSERT_NO_FATAL_FAILURE(equip(bow, 8));
    ASSERT_NO_FATAL_FAILURE(check_windup(0));
    ASSERT_TRUE(components.set_scale(attacker->handle(), glm::vec3{2.0f}));
    ASSERT_TRUE(components.set_scale(target->handle(), glm::vec3{0.5f}));
    EXPECT_FLOAT_EQ(combat::resolve_attack_range(attacker, 2.5f, target->handle()), 30.0f);
}

TEST(Nwn1CombatSubsystems, ThreatRangeAndAttacksOfOpportunity)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.aoo_rules", R"(
import core.item as CoreItem;
import core.object as Obj;
import nwn1.combat as NC;
import nwn1.constants as Const;
import nwn1.creature_state as Cre;
import nwn1.init as Init;
import nwn1.spatial_combat as Spatial;
from nwn1.propsets import { CreatureCombat, CreatureHealth, CreatureStats, ItemStats };

fn setup_actor(cre: Creature, faction: int, hp: int) {
    Init.init();
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = faction;
    h.hp_max = hp;
    h.hp_current = hp;
}

fn equip_weapon(cre: Creature, it: Item, base_item_id: int) {
    var st = get_propset!(ItemStats)(it);
    st.base_item = base_item_id;
    CoreItem.equip_item_in_slot(cre, it, Const.equip_index_righthand);
}

fn unequip_weapon(cre: Creature) {
    CoreItem.unequip_item_in_slot(cre, Const.equip_index_righthand);
}

fn threat_range_cm(cre: Creature): int {
    return (Spatial.weapon_threat_range(cre) * 100.0) as int;
}

fn set_extra_aoo(cre: Creature, extra: int) {
    var c = get_propset!(CreatureCombat)(cre);
    c.aoo_extra_reactions = extra;
}

fn grant_feat(cre: Creature, feat_id: int) {
    Cre.add_feat(cre, Const.Feat(feat_id));
}

fn revoke_feat(cre: Creature, feat_id: int) {
    Cre.remove_feat(cre, Const.Feat(feat_id));
}

fn set_tumble_ranks(cre: Creature, ranks: int) {
    var st = get_propset!(CreatureStats)(cre);
    st.skills[Const.skill_tumble as int] = ranks;
}

fn aoo_ac_and_ab(attacker: Creature, target: Creature): int {
    Init.init();
    var data = NC.resolve_aoo_attack(attacker, target as object);
    return data.armor_class * 1000 + (data.attack_bonus + 100);
}

fn normal_ac_and_ab(attacker: Creature, target: Creature): int {
    Init.init();
    var data = NC.resolve_attack(attacker, target as object);
    return data.armor_class * 1000 + (data.attack_bonus + 100);
}

fn trigger_move_aoo(area: Area, mover: Creature, fx: float, fy: float, tx: float, ty: float): int {
    return NC.provoke_aoo_movement(area, mover, fx, fy, 0.0, tx, ty, 0.0);
}

fn trigger_ranged_aoo(area: Area, shooter: Creature): int {
    return NC.provoke_aoo_ranged(area, shooter);
}
)"),
        nullptr);

    DiceRng seeded = DiceRng::from_seed(0xA001234ULL);
    DiceRng* prev_rng = bind_active_dice_rng(&seeded);

    ScopedCombatObjects scope;
    auto* area = scope.make_area();
    auto* guard = scope.load_creature("test_data/user/development/dexweapfin.utc");
    auto* mover = scope.load_creature("test_data/user/development/drorry.utc");
    auto* dagger = scope.make_item();
    auto* halberd = scope.make_item();
    auto* bow = scope.make_item();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(guard, nullptr);
    ASSERT_NE(mover, nullptr);

    auto call_void = [&](const char* fn, Vector<smalls::Value> args) {
        auto r = rt.execute_script("test.aoo_rules", fn, args);
        ASSERT_TRUE(r.ok()) << fn << ": " << r.error_message;
    };
    auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
        auto r = rt.execute_script("test.aoo_rules", fn, args);
        EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
        return r.value.data.ival;
    };

    call_void("setup_actor", {nwn1::bridge::make_object_arg(guard->handle()), smalls::Value::make_int(1), smalls::Value::make_int(500)});
    call_void("setup_actor", {nwn1::bridge::make_object_arg(mover->handle()), smalls::Value::make_int(0), smalls::Value::make_int(500)});
    set_vitals(guard->handle(), 500, 500);
    set_vitals(mover->handle(), 500, 500);

    // Data-driven weapon reach from baseitems.2da PrefAttackDist + explicit unarmed fallback.
    call_void("equip_weapon", {nwn1::bridge::make_object_arg(guard->handle()), nwn1::bridge::make_object_arg(dagger->handle()), smalls::Value::make_int(22)}); // dagger: 1.1m
    EXPECT_EQ(call_int("threat_range_cm", {nwn1::bridge::make_object_arg(guard->handle())}), 110);
    call_void("equip_weapon", {nwn1::bridge::make_object_arg(guard->handle()), nwn1::bridge::make_object_arg(halberd->handle()), smalls::Value::make_int(10)}); // halberd: 1.7m
    EXPECT_EQ(call_int("threat_range_cm", {nwn1::bridge::make_object_arg(guard->handle())}), 170);
    call_void("equip_weapon", {nwn1::bridge::make_object_arg(guard->handle()), nwn1::bridge::make_object_arg(bow->handle()), smalls::Value::make_int(8)}); // longbow: 0.0m (ranged)
    EXPECT_EQ(call_int("threat_range_cm", {nwn1::bridge::make_object_arg(guard->handle())}), 0);
    call_void("unequip_weapon", {nwn1::bridge::make_object_arg(guard->handle())}); // unarmed fallback: 2.0m
    EXPECT_EQ(call_int("threat_range_cm", {nwn1::bridge::make_object_arg(guard->handle())}), 200);

    // Re-equip halberd (1.7m) for AoO geometry tests.
    call_void("equip_weapon", {nwn1::bridge::make_object_arg(guard->handle()), nwn1::bridge::make_object_arg(halberd->handle()), smalls::Value::make_int(10)});
    call_void("set_tumble_ranks", {nwn1::bridge::make_object_arg(mover->handle()), smalls::Value::make_int(0)});

    place_in_area(guard->handle(), area->handle().id, {10.0f, 10.0f, 0.0f});
    place_in_area(mover->handle(), area->handle().id, {11.0f, 10.0f, 0.0f});

    // A 3x halberd threatens beyond the original four-metre search radius.
    ASSERT_TRUE(kernel::objects().components().set_scale(guard->handle(), {3, 2, 1}));
    EXPECT_EQ(call_int("trigger_move_aoo", {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(mover->handle()), smalls::Value::make_float(14.5f), smalls::Value::make_float(10.0f), smalls::Value::make_float(16.0f), smalls::Value::make_float(10.0f)}), 1);
    ASSERT_TRUE(kernel::objects().components().set_scale(guard->handle(), glm::vec3{1.0f}));
    reindex_area_spatials(kernel::objects().components(), {});
    kernel::events().advance(360);
    // Moving WITHIN threat range (11.0 -> 11.2, still <= 1.7m) does NOT provoke.
    EXPECT_EQ(call_int("trigger_move_aoo", {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(mover->handle()), smalls::Value::make_float(11.0f), smalls::Value::make_float(10.0f), smalls::Value::make_float(11.2f), smalls::Value::make_float(10.0f)}), 0);

    // Exiting threat range (11.0 -> 13.0) provokes 1 AoO.
    EXPECT_EQ(call_int("trigger_move_aoo", {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(mover->handle()), smalls::Value::make_float(11.0f), smalls::Value::make_float(10.0f), smalls::Value::make_float(13.0f), smalls::Value::make_float(10.0f)}), 1);

    // Base budget is 1 per round -> second provocation in same round yields 0.
    EXPECT_EQ(call_int("trigger_move_aoo", {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(mover->handle()), smalls::Value::make_float(11.0f), smalls::Value::make_float(10.0f), smalls::Value::make_float(13.0f), smalls::Value::make_float(10.0f)}), 0);

    // Advance 360 ticks (next round) -> reaction budget refreshes!
    kernel::events().advance(360);
    EXPECT_EQ(call_int("trigger_ranged_aoo", {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(mover->handle())}), 1);

    // Extra AoO reactions (e.g. Combat Reflexes budget) allows multiple AoOs per round.
    kernel::events().advance(360);
    call_void("set_extra_aoo", {nwn1::bridge::make_object_arg(guard->handle()), smalls::Value::make_int(2)});
    EXPECT_EQ(call_int("trigger_ranged_aoo", {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(mover->handle())}), 1);
    EXPECT_EQ(call_int("trigger_ranged_aoo", {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(mover->handle())}), 1);
    EXPECT_EQ(call_int("trigger_ranged_aoo", {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(mover->handle())}), 1);
    EXPECT_EQ(call_int("trigger_ranged_aoo", {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(mover->handle())}), 0);

    // Trained Tumble with high ranks avoids movement AoO cleanly.
    kernel::events().advance(360);
    call_void("set_tumble_ranks", {nwn1::bridge::make_object_arg(mover->handle()), smalls::Value::make_int(40)});
    EXPECT_EQ(call_int("trigger_move_aoo", {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(mover->handle()), smalls::Value::make_float(11.0f), smalls::Value::make_float(10.0f), smalls::Value::make_float(13.0f), smalls::Value::make_float(10.0f)}), 0);

    // Mobility (+4 AC vs AoO) and Opportunist (+4 AB on AoO).
    call_void("revoke_feat", {nwn1::bridge::make_object_arg(mover->handle()), smalls::Value::make_int(26)});
    call_void("revoke_feat", {nwn1::bridge::make_object_arg(guard->handle()), smalls::Value::make_int(224)});
    const int base_packed = call_int("normal_ac_and_ab", {nwn1::bridge::make_object_arg(guard->handle()), nwn1::bridge::make_object_arg(mover->handle())});
    const int base_ac = base_packed / 1000;
    const int base_ab = (base_packed % 1000) - 100;

    call_void("grant_feat", {nwn1::bridge::make_object_arg(mover->handle()), smalls::Value::make_int(26)});  // Mobility
    call_void("grant_feat", {nwn1::bridge::make_object_arg(guard->handle()), smalls::Value::make_int(224)}); // Opportunist
    const int aoo_packed = call_int("aoo_ac_and_ab", {nwn1::bridge::make_object_arg(guard->handle()), nwn1::bridge::make_object_arg(mover->handle())});
    const int aoo_ac = aoo_packed / 1000;
    const int aoo_ab = (aoo_packed % 1000) - 100;
    EXPECT_EQ(aoo_ac, base_ac + 4) << "Mobility must grant +4 dodge AC vs AoO";
    EXPECT_EQ(aoo_ab, base_ab + 4) << "Opportunist must grant +4 AB on AoO";

    // Normal attack immediately after must NOT retain Mobility or Opportunist bonuses.
    const int post_packed = call_int("normal_ac_and_ab", {nwn1::bridge::make_object_arg(guard->handle()), nwn1::bridge::make_object_arg(mover->handle())});
    EXPECT_EQ(post_packed / 1000, base_ac);
    EXPECT_EQ((post_packed % 1000) - 100, base_ab);

    bind_active_dice_rng(prev_rng);
}

TEST(Nwn1CombatSubsystems, CleaveAndGreatCleaveFollowUpAttacks)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.cleave_rules", R"(
import core.combat as NativeCombat;
import nwn1.constants as Const;
import nwn1.creature_state as Cre;
import nwn1.init as Init;
from nwn1.propsets import { CreatureHealth };

fn setup_actor(cre: Creature, faction: int, hp: int) {
    Init.init();
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = faction;
    h.hp_max = hp;
    h.hp_current = hp;
}

fn grant_feat(cre: Creature, feat_id: int) {
    Cre.add_feat(cre, Const.Feat(feat_id));
}

fn revoke_feat(cre: Creature, feat_id: int) {
    Cre.remove_feat(cre, Const.Feat(feat_id));
}

fn get_hp(cre: Creature): int {
    return get_propset!(CreatureHealth)(cre).hp_current;
}
)"),
        nullptr);

    auto& events = kernel::events();
    events.process_until(events.current_tick() + 100000);
    events.advance(360);

    ASSERT_TRUE(combat::initialize_policy(rt));
    DiceRng seeded = DiceRng::from_seed(0xC1EA7E01ULL);
    DiceRng* prev_rng = bind_active_dice_rng(&seeded);

    ScopedCombatObjects scope;
    auto* area = scope.make_area();
    auto* fighter = scope.load_creature("test_data/user/development/drorry.utc");
    auto* foe1 = scope.load_creature("test_data/user/development/nw_chicken.utc");
    auto* foe2 = scope.load_creature("test_data/user/development/nw_chicken.utc");
    auto* foe3 = scope.load_creature("test_data/user/development/nw_chicken.utc");
    ASSERT_NE(area, nullptr);
    ASSERT_NE(fighter, nullptr);
    ASSERT_NE(foe1, nullptr);
    ASSERT_NE(foe2, nullptr);
    ASSERT_NE(foe3, nullptr);

    auto call_void = [&](const char* fn, Vector<smalls::Value> args) {
        auto r = rt.execute_script("test.cleave_rules", fn, args);
        ASSERT_TRUE(r.ok()) << fn << ": " << r.error_message;
    };
    auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
        auto r = rt.execute_script("test.cleave_rules", fn, args);
        EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
        return r.value.data.ival;
    };

    call_void("setup_actor", {nwn1::bridge::make_object_arg(fighter->handle()), smalls::Value::make_int(0), smalls::Value::make_int(500)});
    call_void("setup_actor", {nwn1::bridge::make_object_arg(foe1->handle()), smalls::Value::make_int(1), smalls::Value::make_int(1)});
    call_void("setup_actor", {nwn1::bridge::make_object_arg(foe2->handle()), smalls::Value::make_int(1), smalls::Value::make_int(1)});
    call_void("setup_actor", {nwn1::bridge::make_object_arg(foe3->handle()), smalls::Value::make_int(1), smalls::Value::make_int(1)});
    set_vitals(fighter->handle(), 500, 500);
    set_vitals(foe1->handle(), 1, 1);
    set_vitals(foe2->handle(), 1, 1);
    set_vitals(foe3->handle(), 1, 1);

    place_in_area(fighter->handle(), area->handle().id, {10.0f, 10.0f, 0.0f});
    place_in_area(foe1->handle(), area->handle().id, {10.5f, 10.0f, 0.0f});
    place_in_area(foe2->handle(), area->handle().id, {9.5f, 10.0f, 0.0f});
    place_in_area(foe3->handle(), area->handle().id, {10.0f, 10.5f, 0.0f});

    // Regular Cleave (feat 6, without Great Cleave): killing foe1 grants 1 follow-up cleave, NOT 2.
    call_void("grant_feat", {nwn1::bridge::make_object_arg(fighter->handle()), smalls::Value::make_int(6)});
    call_void("revoke_feat", {nwn1::bridge::make_object_arg(fighter->handle()), smalls::Value::make_int(391)});

    // Schedule swings until foe1 drops (avoids natural-1 flake).
    for (int i = 0; i < 10 && call_int("get_hp", {nwn1::bridge::make_object_arg(foe1->handle())}) > 0; ++i) {
        ASSERT_TRUE(combat::schedule_attack(fighter, foe1, 0));
        events.process();
    }
    EXPECT_EQ(call_int("get_hp", {nwn1::bridge::make_object_arg(foe1->handle())}), 0);

    // Cleave must have dropped at most one of {foe2, foe3} in this round (1 cleave/round).
    const int dead_after_cleave = (call_int("get_hp", {nwn1::bridge::make_object_arg(foe2->handle())}) == 0 ? 1 : 0)
        + (call_int("get_hp", {nwn1::bridge::make_object_arg(foe3->handle())}) == 0 ? 1 : 0);
    EXPECT_EQ(dead_after_cleave, 1) << "Regular Cleave allows 1 follow-up attack per round";

    // Next round with Great Cleave (feat 391): reset all 3 foes to 1 HP -> all 3 drop in one chain!
    events.advance(360);
    call_void("grant_feat", {nwn1::bridge::make_object_arg(fighter->handle()), smalls::Value::make_int(391)});
    call_void("setup_actor", {nwn1::bridge::make_object_arg(foe1->handle()), smalls::Value::make_int(1), smalls::Value::make_int(1)});
    call_void("setup_actor", {nwn1::bridge::make_object_arg(foe2->handle()), smalls::Value::make_int(1), smalls::Value::make_int(1)});
    call_void("setup_actor", {nwn1::bridge::make_object_arg(foe3->handle()), smalls::Value::make_int(1), smalls::Value::make_int(1)});
    set_vitals(foe1->handle(), 1, 1);
    set_vitals(foe2->handle(), 1, 1);
    set_vitals(foe3->handle(), 1, 1);

    for (int i = 0; i < 10 && call_int("get_hp", {nwn1::bridge::make_object_arg(foe1->handle())}) > 0; ++i) {
        ASSERT_TRUE(combat::schedule_attack(fighter, foe1, 0));
        events.process();
    }
    EXPECT_EQ(call_int("get_hp", {nwn1::bridge::make_object_arg(foe1->handle())}), 0);
    EXPECT_EQ(call_int("get_hp", {nwn1::bridge::make_object_arg(foe2->handle())}), 0);
    EXPECT_EQ(call_int("get_hp", {nwn1::bridge::make_object_arg(foe3->handle())}), 0);

    bind_active_dice_rng(prev_rng);
}

TEST(Nwn1CombatSubsystems, ActedYetFlatFootedAndUncannyDodge)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.acted_yet_ff", R"(
import core.object as Obj;
import nwn1.combat_primitives as C;
import nwn1.constants as Const;
import nwn1.creature_state as Cre;
import nwn1.effects as nwn1eff;
import nwn1.init as Init;
import nwn1.modifier as Mod;

fn is_ff(target: Creature): int {
    Init.init();
    return C.is_flat_footed(target as object) ? 1 : 0;
}

fn ac_of(target: Creature): int {
    Init.init();
    return Mod.compute_armor_class(target as object, Obj.invalid);
}

fn apply_haste(target: Creature) {
    Init.init();
    Obj.apply_effect(target as object, nwn1eff.haste());
}

fn apply_hold(target: Creature) {
    Init.init();
    Obj.apply_effect(target as object, nwn1eff.hold(60.0));
}

fn grant_feat(cre: Creature, feat_id: int) {
    Cre.add_feat(cre, Const.Feat(feat_id));
}

fn revoke_feat(cre: Creature, feat_id: int) {
    Cre.remove_feat(cre, Const.Feat(feat_id));
}
)"),
        nullptr);

    ScopedCombatObjects scope;
    auto* a = scope.load_creature("test_data/user/development/dexweapfin.utc");
    auto* b = scope.load_creature("test_data/user/development/drorry.utc");
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    // Batch contract validation: mismatched spans reject without mutating outputs.
    auto& scheduler = combat::active_scheduler_state();
    const std::array<ObjectHandle, 2> actors{a->handle(), b->handle()};
    std::array<uint8_t, 1> short_in{9};
    std::array<uint8_t, 2> out_acted{9, 9};
    EXPECT_FALSE(combat::query_combatants_acted(scheduler, actors, short_in, out_acted));
    EXPECT_EQ(short_in[0], 9u);

    auto call_void = [&](const char* fn, Vector<smalls::Value> args) {
        auto r = rt.execute_script("test.acted_yet_ff", fn, args);
        ASSERT_TRUE(r.ok()) << fn << ": " << r.error_message;
    };
    auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
        auto r = rt.execute_script("test.acted_yet_ff", fn, args);
        EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
        return r.value.data.ival;
    };

    // Strip any Uncanny Dodge / Reflex from `a`, give Haste (+4 dodge AC).
    for (int f : {195, 251, 252, 253, 254, 255, 226}) {
        call_void("revoke_feat", {nwn1::bridge::make_object_arg(a->handle()), smalls::Value::make_int(f)});
    }
    call_void("apply_haste", {nwn1::bridge::make_object_arg(a->handle())});

    // Out of combat: not flat-footed, keeps dodge AC.
    EXPECT_EQ(call_int("is_ff", {nwn1::bridge::make_object_arg(a->handle())}), 0);
    const int ac_normal = call_int("ac_of", {nwn1::bridge::make_object_arg(a->handle())});

    // Enter combat with delayed first swing: has_acted=false -> flat-footed, loses dodge AC!
    ASSERT_TRUE(combat::start_auto_attack(a, b, 600, 0));
    EXPECT_TRUE(combat::in_combat(a));
    EXPECT_FALSE(combat::has_acted_in_combat(a));
    EXPECT_EQ(call_int("is_ff", {nwn1::bridge::make_object_arg(a->handle())}), 1);
    EXPECT_LT(call_int("ac_of", {nwn1::bridge::make_object_arg(a->handle())}), ac_normal);

    // Uncanny Dodge I (195) negates the not-yet-acted sense of flat-footed!
    call_void("grant_feat", {nwn1::bridge::make_object_arg(a->handle()), smalls::Value::make_int(195)});
    EXPECT_EQ(call_int("is_ff", {nwn1::bridge::make_object_arg(a->handle())}), 0);
    EXPECT_EQ(call_int("ac_of", {nwn1::bridge::make_object_arg(a->handle())}), ac_normal);

    // Uncanny Dodge must NOT negate genuine helplessness (Hold).
    call_void("apply_hold", {nwn1::bridge::make_object_arg(a->handle())});
    EXPECT_EQ(call_int("is_ff", {nwn1::bridge::make_object_arg(a->handle())}), 1);

    // Uncanny Reflex (226) negates even helplessness flat-footedness.
    call_void("grant_feat", {nwn1::bridge::make_object_arg(a->handle()), smalls::Value::make_int(226)});
    EXPECT_EQ(call_int("is_ff", {nwn1::bridge::make_object_arg(a->handle())}), 0);

    // Mark acted transitions has_acted=true and retargeting preserves it; stopping clears combat.
    ASSERT_TRUE(combat::mark_acted_in_combat(a));
    EXPECT_TRUE(combat::has_acted_in_combat(a));
    ASSERT_TRUE(combat::start_auto_attack(a, b, 600, 0));
    EXPECT_TRUE(combat::has_acted_in_combat(a));
    ASSERT_TRUE(combat::stop_auto_attack(a));
    EXPECT_FALSE(combat::in_combat(a));
    EXPECT_FALSE(combat::has_acted_in_combat(a));
}

TEST(Nwn1CombatSubsystems, AbilityPipelineSnapshotImpactSrImmunityAndCastingInCombat)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.ability_combat", R"(
import core.array as arr;
import core.object as Obj;
from core.types import { Spell };
import nwn1.ability as Ability;
import nwn1.constants as Const;
import nwn1.creature as NCre;
import nwn1.creature_state as Cre;
import nwn1.effects as nwn1eff;
import nwn1.init as Init;
import nwn1.metamagic as Meta;
from nwn1.ability import { AbilityUse, AbilityUseResult };
from nwn1.propsets import { CreatureHealth, CreatureLevels, CreatureSpellbook, CreatureStats, SpellEntry };

var last_seen_dc: int = 0;
var last_seen_cl: int = 0;
var last_seen_affected: int = 0;

fn _aoe_probe(use: AbilityUse): AbilityUseResult {
    last_seen_dc = use.save_dc;
    last_seen_cl = use.caster_level;
    last_seen_affected = arr.len(use.affected);
    var r = Ability.empty_result();
    r.handled = true;
    r.consume_use = true;
    for (var t in use.affected) {
        Ability.push_effect(r, t, nwn1eff.daze(6.0));
    }
    return r;
}

fn register_probe(spell_id: int) {
    Init.init();
    Ability.clear_handlers();
    Ability.register_handler("aoe_probe", Ability.domain_spell, spell_id, _aoe_probe);
}

fn set_concentration(cre: Creature, ranks: int) {
    var st = get_propset!(CreatureStats)(cre);
    var idx = Const.skill_concentration as int;
    for (; arr.len(st.skills) <= idx;) {
        arr.push(st.skills, 0);
    }
    st.skills[idx] = ranks;
}

fn setup_caster(cre: Creature, int_score: int, wiz_levels: int, spell_id: int, meta: int) {
    Init.init();
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[Const.ability_intelligence as int] = int_score;
    st.abilities[Const.ability_constitution as int] = 10;
    set_concentration(cre, 0);
    var lv = get_propset!(CreatureLevels)(cre);
    lv.classes[0] = Const.class_type_wizard as int;
    lv.class_levels[0] = wiz_levels;
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = 0;
    h.hp_max = 100;
    h.hp_current = 100;
    var book = get_propset!(CreatureSpellbook)(cre);
    arr.clear(book.entries);
    const eff_level = NCre.effective_spell_level(Const.class_type_wizard, Spell(spell_id), meta);
    arr.push(book.entries, SpellEntry {
        class_id = Const.class_type_wizard as int,
        spell_level = eff_level >= 0 ? eff_level : 1,
        slot = 0,
        spell_id = spell_id,
        metamagic = meta,
        flags = 0,
    });
}

fn set_int_score(cre: Creature, score: int) {
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[Const.ability_intelligence as int] = score;
}

fn setup_monk_sr(cre: Creature, monk_lvl: int, faction: int) {
    Init.init();
    var lv = get_propset!(CreatureLevels)(cre);
    lv.classes[0] = Const.class_type_monk as int;
    lv.class_levels[0] = monk_lvl;
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = faction;
    h.hp_max = 100;
    h.hp_current = 100;
}

fn get_sr(target: Creature): int {
    Init.init();
    return Ability.get_spell_resistance(target as object, Obj.invalid);
}

fn grant_spell_immunity(target: Creature, spell_id: int) {
    Init.init();
    Obj.apply_effect(target as object, nwn1eff.spell_immunity(spell_id, 60.0));
}

fn grant_sr_effect(target: Creature, sr: int) {
    Init.init();
    Obj.apply_effect(target as object, nwn1eff.spell_resistance(sr, 60.0));
}

fn apply_silence(target: Creature) {
    Init.init();
    Obj.apply_effect(target as object, nwn1eff.silence(60.0));
}

fn pen_bonus(cre: Creature): int {
    return Ability.spell_penetration_bonus(cre);
}

fn grant_feat(cre: Creature, feat_id: int) {
    Cre.add_feat(cre, Const.Feat(feat_id));
}

fn check_def_cast(area: Area, caster: Creature, level: int): int {
    return Ability.check_defensive_casting(area, caster, level) ? 1 : 0;
}

fn get_last_seen_dc(): int { return last_seen_dc; }
fn get_last_seen_cl(): int { return last_seen_cl; }
fn get_last_seen_affected(): int { return last_seen_affected; }
fn get_last_resisted(): int { return Ability.get_last_resisted_count(); }
fn get_last_immune(): int { return Ability.get_last_immune_count(); }
)"),
        nullptr);

    DiceRng seeded = DiceRng::from_seed(0x5AE11001ULL);
    DiceRng* prev_rng = bind_active_dice_rng(&seeded);

    ScopedCombatObjects scope;
    auto* area = scope.make_area();
    auto* caster = scope.make_creature();
    auto* foe_sr = scope.make_creature();
    auto* foe_immune = scope.make_creature();
    auto* foe_normal = scope.make_creature();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(caster, nullptr);
    ASSERT_NE(foe_sr, nullptr);
    ASSERT_NE(foe_immune, nullptr);
    ASSERT_NE(foe_normal, nullptr);

    auto call_void = [&](const char* fn, Vector<smalls::Value> args) {
        auto r = rt.execute_script("test.ability_combat", fn, args);
        ASSERT_TRUE(r.ok()) << fn << ": " << r.error_message;
    };
    auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
        auto r = rt.execute_script("test.ability_combat", fn, args);
        EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
        return r.value.data.ival;
    };

    constexpr int32_t spell_magic_missile = 97;
    call_void("register_probe", {smalls::Value::make_int(spell_magic_missile)});

    // Spell Penetration progression (0 -> +2 -> +4 -> +6, superseding).
    EXPECT_EQ(call_int("pen_bonus", {nwn1::bridge::make_object_arg(caster->handle())}), 0);
    call_void("grant_feat", {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(36)});
    EXPECT_EQ(call_int("pen_bonus", {nwn1::bridge::make_object_arg(caster->handle())}), 2);
    call_void("grant_feat", {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(401)});
    EXPECT_EQ(call_int("pen_bonus", {nwn1::bridge::make_object_arg(caster->handle())}), 4);
    call_void("grant_feat", {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(618)});
    EXPECT_EQ(call_int("pen_bonus", {nwn1::bridge::make_object_arg(caster->handle())}), 6);

    // Monk Diamond Soul SR (mod_type_spell_resistance): Monk 15 -> SR 25.
    call_void("setup_monk_sr", {nwn1::bridge::make_object_arg(foe_sr->handle()), smalls::Value::make_int(15), smalls::Value::make_int(1)});
    EXPECT_EQ(call_int("get_sr", {nwn1::bridge::make_object_arg(foe_sr->handle())}), 25);

    // High SR effect on foe_sr (SR 90 guarantees resist) and spell immunity on foe_immune.
    call_void("grant_sr_effect", {nwn1::bridge::make_object_arg(foe_sr->handle()), smalls::Value::make_int(90)});
    call_void("setup_monk_sr", {nwn1::bridge::make_object_arg(foe_immune->handle()), smalls::Value::make_int(1), smalls::Value::make_int(1)});
    call_void("grant_spell_immunity", {nwn1::bridge::make_object_arg(foe_immune->handle()), smalls::Value::make_int(spell_magic_missile)});
    call_void("setup_monk_sr", {nwn1::bridge::make_object_arg(foe_normal->handle()), smalls::Value::make_int(1), smalls::Value::make_int(1)});

    // Setup caster: INT 20 (+5), Wizard 5 -> DC = 10 + 1 + 5 = 16, CL = 5.
    call_void("setup_caster", {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(20), smalls::Value::make_int(5), smalls::Value::make_int(spell_magic_missile), smalls::Value::make_int(0)});
    set_vitals(caster->handle(), 100, 100);
    place_in_area(caster->handle(), area->handle().id, {0.0f, 0.0f, 0.0f});
    place_in_area(foe_sr->handle(), area->handle().id, {5.0f, 0.0f, 0.0f});
    place_in_area(foe_immune->handle(), area->handle().id, {5.5f, 0.0f, 0.0f});
    place_in_area(foe_normal->handle(), area->handle().id, {50.0f, 0.0f, 0.0f}); // starts outside AoE!

    // Multi-tick cast (cast_ticks = 2) at point (5, 0, 0), radius 3m.
    nav::NavWorldState nav_world;
    std::array<gameplay::ActorActionState, 1> states{gameplay::ActorActionState{.actor = caster->handle()}};
    std::array<gameplay::ActorActionRequest, 1> reqs{gameplay::ActorActionRequest{
        .actor_index = 0,
        .kind = gameplay::ActionKind::use_ability,
        .destination = {5.0f, 0.0f, 0.0f},
        .ability_domain = 0,
        .ability_id = spell_magic_missile,
        .ability_source = 10, // wizard
        .ability_modifier = 0,
        .ability_range = 12.0f,
        .ability_aoe_radius = 3.0f,
        .cast_ticks = 2,
        .ability_flags = static_cast<uint8_t>(gameplay::action_ability_flag_has_point | gameplay::action_ability_flag_hostile),
    }};
    std::array<gameplay::ActorActionResult, 1> submit_res{};
    ASSERT_TRUE(gameplay::submit_actor_actions(states, reqs, submit_res));
    EXPECT_EQ(submit_res[0].status, gameplay::ActionStatus::accepted);

    std::array<gameplay::ActionMovement, 1> motion{};
    std::array<gameplay::ActorActionResult, 1> prep_res{};
    std::array<gameplay::ActionMovementStatus, 1> move_status{gameplay::ActionMovementStatus::arrived};
    std::array<gameplay::ActorActionResult, 1> comp_res{};

    // Tick 0: enters ActionPhase::casting and snapshots DC=17 (10 + innate 2 + INT +5), CL=5.
    ASSERT_TRUE(gameplay::prepare_actor_actions(area->handle(), states, motion, prep_res));
    ASSERT_TRUE(gameplay::complete_actor_actions(area->handle(), nav_world, 1.5f, states, move_status, comp_res));
    EXPECT_EQ(states[0].phase, gameplay::ActionPhase::casting);
    EXPECT_EQ(states[0].ability_context[2], 17);
    EXPECT_EQ(states[0].ability_context[0], 5);

    // Mid-cast: drain caster INT to 10 AND move foe_normal INTO the AoE!
    call_void("set_int_score", {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(10)});
    place_in_area(foe_normal->handle(), area->handle().id, {5.2f, 0.0f, 0.0f});

    // Tick 1: still casting.
    ASSERT_TRUE(gameplay::prepare_actor_actions(area->handle(), states, motion, prep_res));
    ASSERT_TRUE(gameplay::complete_actor_actions(area->handle(), nav_world, 1.5f, states, move_status, comp_res));
    EXPECT_EQ(states[0].phase, gameplay::ActionPhase::casting);

    // Tick 2: impact! Must preserve cast-time DC=17 (NOT 12), resolve AoE at impact
    // (picking up foe_normal!), and filter out foe_sr (resisted) and foe_immune (immune).
    ASSERT_TRUE(gameplay::prepare_actor_actions(area->handle(), states, motion, prep_res));
    ASSERT_TRUE(gameplay::complete_actor_actions(area->handle(), nav_world, 1.5f, states, move_status, comp_res));
    EXPECT_EQ(comp_res[0].status, gameplay::ActionStatus::applied);
    EXPECT_EQ(call_int("get_last_seen_dc", {}), 17) << "impact must use cast-time snapshot DC";
    EXPECT_EQ(call_int("get_last_seen_cl", {}), 5);
    EXPECT_EQ(call_int("get_last_seen_affected", {}), 1) << "only foe_normal should survive SR + immunity filter";
    EXPECT_EQ(call_int("get_last_resisted", {}), 1);
    EXPECT_EQ(call_int("get_last_immune", {}), 1);
    EXPECT_EQ(comp_res[0].applied_effects, 1u);

    // Mid-cast damage interrupts when Concentration check fails!
    call_void("setup_caster", {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(20), smalls::Value::make_int(5), smalls::Value::make_int(spell_magic_missile), smalls::Value::make_int(0)});
    set_vitals(caster->handle(), 100, 100);
    ASSERT_TRUE(gameplay::submit_actor_actions(states, reqs, submit_res));
    ASSERT_TRUE(gameplay::prepare_actor_actions(area->handle(), states, motion, prep_res));
    ASSERT_TRUE(gameplay::complete_actor_actions(area->handle(), nav_world, 1.5f, states, move_status, comp_res));
    EXPECT_EQ(states[0].phase, gameplay::ActionPhase::casting);
    // Deal 50 damage mid-cast (DC = 10 + 50 + 1 = 61 vs Concentration 0 -> guaranteed interrupt).
    set_vitals(caster->handle(), 50, 100);
    ASSERT_TRUE(gameplay::prepare_actor_actions(area->handle(), states, motion, prep_res));
    ASSERT_TRUE(gameplay::complete_actor_actions(area->handle(), nav_world, 1.5f, states, move_status, comp_res));
    EXPECT_EQ(comp_res[0].status, gameplay::ActionStatus::rejected);
    EXPECT_EQ(comp_res[0].ability_status, -2) << "failed concentration check must interrupt cast";

    // Defensive casting: -4 penalty within 4m of enemy, cancelled by Combat Casting (feat 7).
    place_in_area(foe_normal->handle(), area->handle().id, {2.0f, 0.0f, 0.0f});
    // DC = 15 + 1 + 4 = 20 without Combat Casting; with Concentration 16, d20+16 >= 20 can fail on 1..3,
    // while with Concentration 16 + Combat Casting (DC 16), every roll >= 1 succeeds!
    call_void("set_concentration", {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(15)});
    call_void("grant_feat", {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(7)});
    int successes_with_cc = 0;
    for (int i = 0; i < 30; ++i) {
        successes_with_cc += call_int("check_def_cast", {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(1)});
    }
    EXPECT_EQ(successes_with_cc, 30) << "Combat Casting cancels -4 penalty: 15 + d20 >= 16 always passes";

    // Silenced caster cannot cast without Silent Spell (16), CAN cast with Silent Spell!
    call_void("apply_silence", {nwn1::bridge::make_object_arg(caster->handle())});
    call_void("setup_caster", {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(20), smalls::Value::make_int(5), smalls::Value::make_int(spell_magic_missile), smalls::Value::make_int(0)});
    set_vitals(caster->handle(), 100, 100);
    reqs[0].cast_ticks = 0;
    reqs[0].ability_flags = static_cast<uint8_t>(gameplay::action_ability_flag_has_point | gameplay::action_ability_flag_hostile | gameplay::action_ability_flag_profile0);
    ASSERT_TRUE(gameplay::submit_actor_actions(states, reqs, submit_res));
    ASSERT_TRUE(gameplay::prepare_actor_actions(area->handle(), states, motion, prep_res));
    ASSERT_TRUE(gameplay::complete_actor_actions(area->handle(), nav_world, 1.5f, states, move_status, comp_res));
    EXPECT_EQ(comp_res[0].status, gameplay::ActionStatus::rejected);
    EXPECT_EQ(comp_res[0].ability_status, -2) << "silenced caster must be blocked without Silent Spell";

    bind_active_dice_rng(prev_rng);
}

TEST(Nwn1CombatSubsystems, SchoolAwareSavingThrowsAndArmorArcaneSpellFailure)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.saves_and_armor_asf", R"(
import core.item as CoreItem;
import core.object as Obj;
import nwn1.constants as Const;
import nwn1.creature_state as Cre;
import nwn1.equipment as Equip;
import nwn1.init as Init;
import nwn1.saving_throws as Saves;
from nwn1.propsets import { ItemStats };

fn save_for_school(cre: Creature, school_id: int, base: bool): int {
    Init.init();
    return Saves.get_saving_throw_for_school(cre as object, Const.saving_throw_reflex,
        Const.saving_throw_vs_spell, Const.SpellSchool(school_id), Obj.invalid, base);
}

fn grant_feat(cre: Creature, feat_id: int) {
    Cre.add_feat(cre, Const.Feat(feat_id));
}

fn armor_asf_row(armor_id: int): int {
    Init.init();
    return Equip.armor_arcane_spell_failure(armor_id);
}

fn equip_armor_and_get_asf(cre: Creature, chest: Item, armor_id: int, shield: Item, shield_base: int): int {
    Init.init();
    var cs = get_propset!(ItemStats)(chest);
    cs.base_item = Const.base_item_armor as int;
    cs.armor_id = armor_id;
    CoreItem.equip_item_in_slot(cre, chest, Const.equip_index_chest);

    if (shield_base >= 0) {
        var ss = get_propset!(ItemStats)(shield);
        ss.base_item = shield_base;
        CoreItem.equip_item_in_slot(cre, shield, Const.equip_index_lefthand);
    } else {
        CoreItem.unequip_item_in_slot(cre, Const.equip_index_lefthand);
    }
    return Equip.arcane_spell_failure(cre);
}
)"),
        nullptr);

    ScopedCombatObjects scope;
    auto* cre = scope.make_creature();
    auto* chest = scope.make_item();
    auto* shield = scope.make_item();
    ASSERT_NE(cre, nullptr);
    ASSERT_NE(chest, nullptr);
    ASSERT_NE(shield, nullptr);

    auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
        auto r = rt.execute_script("test.saves_and_armor_asf", fn, args);
        EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
        return r.value.data.ival;
    };

    // School-aware saving throws: Arcane Defense (Evocation = feat 419, school 5) grants +2 vs Evocation only.
    const int before_evo = call_int("save_for_school", {nwn1::bridge::make_object_arg(cre->handle()), smalls::Value::make_int(5), smalls::Value::make_bool(false)});
    const int before_abj = call_int("save_for_school", {nwn1::bridge::make_object_arg(cre->handle()), smalls::Value::make_int(1), smalls::Value::make_bool(false)});
    const int before_base = call_int("save_for_school", {nwn1::bridge::make_object_arg(cre->handle()), smalls::Value::make_int(5), smalls::Value::make_bool(true)});

    auto gr = rt.execute_script("test.saves_and_armor_asf", "grant_feat",
        {nwn1::bridge::make_object_arg(cre->handle()), smalls::Value::make_int(419)});
    ASSERT_TRUE(gr.ok()) << gr.error_message;

    EXPECT_EQ(call_int("save_for_school", {nwn1::bridge::make_object_arg(cre->handle()), smalls::Value::make_int(5), smalls::Value::make_bool(false)}), before_evo + 2);
    EXPECT_EQ(call_int("save_for_school", {nwn1::bridge::make_object_arg(cre->handle()), smalls::Value::make_int(1), smalls::Value::make_bool(false)}), before_abj);
    EXPECT_EQ(call_int("save_for_school", {nwn1::bridge::make_object_arg(cre->handle()), smalls::Value::make_int(5), smalls::Value::make_bool(true)}), before_base);

    // armor.2da ARCANEFAILURE% values + out-of-range bounds.
    EXPECT_EQ(call_int("armor_asf_row", {smalls::Value::make_int(-1)}), 0);
    EXPECT_EQ(call_int("armor_asf_row", {smalls::Value::make_int(999)}), 0);
    EXPECT_EQ(call_int("armor_asf_row", {smalls::Value::make_int(0)}), 0);
    EXPECT_EQ(call_int("armor_asf_row", {smalls::Value::make_int(1)}), 5);
    EXPECT_EQ(call_int("armor_asf_row", {smalls::Value::make_int(5)}), 30);
    EXPECT_EQ(call_int("armor_asf_row", {smalls::Value::make_int(8)}), 45);

    // Full plate (45%) + tower shield (50%, base_item 57) = 95% ASF.
    EXPECT_EQ(call_int("equip_armor_and_get_asf", {nwn1::bridge::make_object_arg(cre->handle()), nwn1::bridge::make_object_arg(chest->handle()), smalls::Value::make_int(8), nwn1::bridge::make_object_arg(shield->handle()), smalls::Value::make_int(-1)}), 45);
    EXPECT_EQ(call_int("equip_armor_and_get_asf", {nwn1::bridge::make_object_arg(cre->handle()), nwn1::bridge::make_object_arg(chest->handle()), smalls::Value::make_int(8), nwn1::bridge::make_object_arg(shield->handle()), smalls::Value::make_int(57)}), 95);
}

TEST(Nwn1CombatSubsystems, OnHitAllConditionsRecurringDoTsSlayAndDispel)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.onhit_full", R"(
import core.array as arr;
import core.combat as NativeCombat;
import core.effects as eff;
import core.item as CoreItem;
import core.object as Obj;
import nwn1.combat_primitives as C;
import nwn1.constants as Const;
import nwn1.effects as nwn1eff;
import nwn1.init as Init;
import nwn1.on_hit as on_hit;
import nwn1.onhit_tables as tables;
from nwn1.propsets import { CreatureHealth, CreatureStats };

fn set_target_profile(cre: Creature, race: int, ge: int, lc: int, hp: int) {
    Init.init();
    var st = get_propset!(CreatureStats)(cre);
    st.race = race;
    st.good_evil = ge;
    st.lawful_chaotic = lc;
    var h = get_propset!(CreatureHealth)(cre);
    h.hp_max = hp;
    h.hp_current = hp;
}

fn _set_single_on_hit(weapon: Item, row: int, param_value: int) {
    var ip: CoreItem.ItemProperty = {
        prop_type = Const.ip_on_hit_properties as int,
        subtype = row,
        cost_table = 24,
        cost_value = 0,
        param_table = 255,
        param_value = param_value,
        tag = "",
    };
    var props: array!(CoreItem.ItemProperty) = {ip};
    CoreItem.set_item_properties(weapon, props);
}

fn test_condition_label(attacker: Creature, target: Creature, weapon: Item, which: int): int {
    Init.init();
    var label = "";
    var expected_type = -1;
    if (which == 0) { label = "Hold"; expected_type = Const.effect_type_hold as int; }
    elif (which == 1) { label = "Confusion"; expected_type = Const.effect_type_confusion as int; }
    elif (which == 2) { label = "Daze"; expected_type = Const.effect_type_daze as int; }
    elif (which == 3) { label = "Doom"; expected_type = Const.effect_type_doom as int; }
    elif (which == 4) { label = "Fear"; expected_type = Const.effect_type_fear as int; }
    elif (which == 5) { label = "Silence"; expected_type = Const.effect_type_silence as int; }
    elif (which == 6) { label = "Deafness"; expected_type = Const.effect_type_deafness as int; }
    elif (which == 7) { label = "Blindness"; expected_type = Const.effect_type_blindness as int; }
    elif (which == 8) { label = "Slow"; expected_type = Const.effect_type_slow as int; }
    elif (which == 9) { label = "Knock"; expected_type = Const.effect_type_knockdown as int; }
    elif (which == 10) { label = "Wounding"; expected_type = Const.effect_type_wounding as int; }
    elif (which == 11) { label = "ItemPoison"; expected_type = Const.effect_type_poison as int; }
    elif (which == 12) { label = "Disease"; expected_type = Const.effect_type_disease as int; }
    elif (which == 13) { label = "AbilityDrain"; expected_type = Const.effect_type_ability_decrease as int; }
    else { return -1; }

    var row = tables.row_for_label(label);
    if (row < 0) { return -2; }

    // cost_value = 0 is "Always" (100%, 2 rounds) in synthetic iprp_onhitdur.2da.
    _set_single_on_hit(weapon, row, 2); // Con for poison/ability drain, 2 dmg/tick for wounding

    var res = on_hit.resolve_weapon_on_hit(attacker, target as object, weapon,
        Const.attack_type_onhand, 2, 1, false);
    if (arr.len(res.effects) != 1) { return -3; }
    var e = arr.get(res.effects, 0);
    if (eff.get_type(e) != expected_type) { return -4; }
    if (which >= 10 && which <= 12) {
        if (eff.get_tick_interval(e) != Const.seconds_per_round) { return -5; }
    }
    return 1;
}

fn test_slay(attacker: Creature, target: Creature, weapon: Item, which: int, param: int): int {
    Init.init();
    var label = which == 0 ? "SlayRG" : (which == 1 ? "SlayAG" : "SlayAlignment");
    var row = tables.row_for_label(label);
    if (row < 0) { return -2; }
    _set_single_on_hit(weapon, row, param);
    var res = on_hit.resolve_weapon_on_hit(attacker, target as object, weapon,
        Const.attack_type_onhand, 2, 1, false);
    if (arr.len(res.effects) == 0) { return 0; }
    return eff.get_type(arr.get(res.effects, 0)) == Const.effect_type_death as int ? 1 : -3;
}

fn test_out_of_range_param(attacker: Creature, target: Creature, weapon: Item): int {
    Init.init();
    var row = tables.row_for_label("AbilityDrain");
    _set_single_on_hit(weapon, row, 99);
    var res = on_hit.resolve_weapon_on_hit(attacker, target as object, weapon,
        Const.attack_type_onhand, 2, 1, false);
    return arr.len(res.effects);
}

fn test_dispel(attacker: Creature, target: Creature, weapon: Item): int {
    Init.init();
    // Apply one magical haste and one supernatural haste; MordsDisjunction (CL 40) must strip ONLY the magical one!
    var mag = nwn1eff.haste();
    eff.set_category(mag, Const.effect_category_magical);
    Obj.apply_effect(target as object, mag);

    var sup = nwn1eff.haste();
    eff.set_category(sup, Const.effect_category_supernatural);
    Obj.apply_effect(target as object, sup);

    var row = tables.row_for_label("MordsDisjunction");
    if (row < 0) { return -2; }
    _set_single_on_hit(weapon, row, 0);
    var res = on_hit.resolve_weapon_on_hit(attacker, target as object, weapon,
        Const.attack_type_onhand, 2, 1, false);
    if (arr.len(res.effects_to_remove) != 1) { return -3; }
    var removed = arr.get(res.effects_to_remove, 0);
    return eff.get_category(removed) == Const.effect_category_magical ? 1 : -4;
}

fn apply_wounding_effect(attacker: Creature, target: Creature, weapon: Item): int {
    Init.init();
    var row = tables.row_for_label("Wounding");
    if (row < 0) { return -1; }
    _set_single_on_hit(weapon, row, 4); // 4 dmg per round
    var res = on_hit.resolve_weapon_on_hit(attacker, target as object, weapon,
        Const.attack_type_onhand, 2, 1, false);
    if (arr.len(res.effects) != 1) { return -2; }
    Obj.apply_effect(target as object, arr.get(res.effects, 0));
    return 1;
}

fn get_hp(target: Creature): int {
    return get_propset!(CreatureHealth)(target).hp_current;
}

fn unimplemented_count(): int {
    Init.init();
    on_hit.has_handlers();
    return arr.len(on_hit.unimplemented_labels());
}
)"),
        nullptr);

    ScopedSeededRng rng_scope(0x0417D15EULL);
    ScopedCombatObjects scope;
    auto* attacker = scope.make_creature();
    auto* target = scope.make_creature();
    auto* weapon = scope.make_item();
    ASSERT_NE(attacker, nullptr);
    ASSERT_NE(target, nullptr);
    ASSERT_NE(weapon, nullptr);

    auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
        auto r = rt.execute_script("test.onhit_full", fn, args);
        EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
        return r.value.data.ival;
    };

    // All 14 condition / DoT / AbilityDrain handlers resolve by label from scrambled 2DA.
    for (int i = 0; i < 14; ++i) {
        EXPECT_EQ(call_int("test_condition_label", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(i)}), 1)
            << "on-hit handler index " << i;
    }

    // Out-of-range param rejected cleanly.
    EXPECT_EQ(call_int("test_out_of_range_param", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(weapon->handle())}), 0);

    // SlayRG / SlayAG / SlayAlignment against Lawful Evil (ge=10, lc=90) Undead (race=24).
    auto pr = rt.execute_script("test.onhit_full", "set_target_profile",
        {nwn1::bridge::make_object_arg(target->handle()), smalls::Value::make_int(24), smalls::Value::make_int(10), smalls::Value::make_int(90), smalls::Value::make_int(100)});
    ASSERT_TRUE(pr.ok()) << pr.error_message;

    EXPECT_EQ(call_int("test_slay", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(0), smalls::Value::make_int(24)}), 1); // SlayRG Undead
    EXPECT_EQ(call_int("test_slay", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(0), smalls::Value::make_int(6)}), 0);  // SlayRG Human -> miss
    EXPECT_EQ(call_int("test_slay", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(1), smalls::Value::make_int(5)}), 1);  // SlayAG Evil
    EXPECT_EQ(call_int("test_slay", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(1), smalls::Value::make_int(4)}), 0);  // SlayAG Good -> miss
    EXPECT_EQ(call_int("test_slay", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(2), smalls::Value::make_int(2)}), 1);  // SlayAlignment LE (2)
    EXPECT_EQ(call_int("test_slay", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(2), smalls::Value::make_int(0)}), 0);  // SlayAlignment LG (0) -> miss
    EXPECT_EQ(call_int("test_slay", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(2), smalls::Value::make_int(99)}), 0); // out-of-range -> 0

    // Live repeating EventType::tick_effect verification: Wounding deals 4 damage/round!
    auto& events = kernel::events();
    events.process_until(events.current_tick() + 100000);
    set_vitals(target->handle(), 100, 100);
    ASSERT_EQ(call_int("apply_wounding_effect", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(target->handle()), nwn1::bridge::make_object_arg(weapon->handle())}), 1);
    events.process_until(events.current_tick() + 360); // 1 round (6.0s at 60 Hz)
    EXPECT_EQ(call_int("get_hp", {nwn1::bridge::make_object_arg(target->handle())}), 96) << "Wounding tick must deal 4 HP after 1 round";

    // Dispel strips magical effects while preserving supernatural effects (on a fresh target).
    auto* dispel_target = scope.make_creature();
    ASSERT_NE(dispel_target, nullptr);
    EXPECT_EQ(call_int("test_dispel", {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(dispel_target->handle()), nwn1::bridge::make_object_arg(weapon->handle())}), 1);

    // Only LevelDrain remains unimplemented in the synthetic fixture.
    EXPECT_EQ(call_int("unimplemented_count", {}), 1);
}

TEST(Nwn1CombatSubsystems, SyntheticArmor2daArcaneSpellFailureAndStillSpellBypass)
{
    nw::test::defer_game_services_restore();
    const std::filesystem::path tmp_dir = nw::create_unique_tmp_path();
    const std::filesystem::path ovr_dir = tmp_dir / "ovr";
    std::filesystem::create_directories(ovr_dir);
    {
        std::ofstream f{ovr_dir / "armor.2da", std::ios::binary};
        ASSERT_TRUE(f.good());
        f << "2DA V2.0\n\n"
          << "   ACBONUS DEXBONUS ACCHECK ARCANEFAILURE% WEIGHT COST\n"
          << "0  0       8        0       100            0      1\n"
          << "1  1       8        0       0              5      5\n";
    }

    // Restart kernel services cleanly so smalls::Runtime has no stale cached
    // nwn1.data.armor module, then mount the synthetic armor.2da override.
    kernel::services().shutdown();
    kernel::services().start();
    auto& resman = kernel::resman();
    resman.unfreeze();
    ASSERT_TRUE(resman.add_override_container(tmp_dir, "ovr"));
    resman.build_registry();
    kernel::twodas().clear();

    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.synth_armor_asf", R"(
import core.array as arr;
import core.item as CoreItem;
import core.object as Obj;
import nwn1.ability as Ability;
import nwn1.constants as Const;
import nwn1.equipment as Equip;
import nwn1.init as Init;
import nwn1.metamagic as Meta;
from nwn1.ability import { AbilityUse, AbilityUseResult };
from nwn1.propsets import { CreatureHealth, CreatureLevels, CreatureSpellbook, CreatureStats, ItemStats, SpellEntry };

fn _asf_probe(use: AbilityUse): AbilityUseResult {
    var r = Ability.empty_result();
    r.handled = true;
    r.consume_use = true;
    return r;
}

fn check_synth_armor(): int {
    Init.init();
    Equip.reset_armor_cache();
    if (Equip.armor_arcane_spell_failure(0) != 100) { return -1; }
    if (Equip.armor_arcane_spell_failure(1) != 0) { return -2; }
    return 1;
}

fn cast_with_synth_armor(area: Area, caster: Creature, chest: Item, still: bool): int {
    Init.init();
    Equip.reset_armor_cache();
    Ability.clear_handlers();
    Ability.register_handler("asf_probe", Ability.domain_spell, 97, _asf_probe);

    var cs = get_propset!(ItemStats)(chest);
    cs.base_item = Const.base_item_armor as int;
    cs.armor_id = 0; // Synthetic row 0 -> 100% ASF!
    CoreItem.equip_item_in_slot(caster, chest, Const.equip_index_chest);

    var st = get_propset!(CreatureStats)(caster);
    st.abilities[Const.ability_intelligence as int] = 18;
    var lv = get_propset!(CreatureLevels)(caster);
    lv.classes[0] = Const.class_type_wizard as int;
    lv.class_levels[0] = 5;
    var h = get_propset!(CreatureHealth)(caster);
    h.hp_max = 100;
    h.hp_current = 100;

    var meta = still ? Meta.metamagic_still : 0;
    var book = get_propset!(CreatureSpellbook)(caster);
    arr.clear(book.entries);
    arr.push(book.entries, SpellEntry {
        class_id = Const.class_type_wizard as int,
        spell_level = 1,
        slot = 0,
        spell_id = 97,
        metamagic = meta,
        flags = 0,
    });

    return Ability.execute_ability_impact(
        area, caster, Ability.domain_spell, 97, Const.class_type_wizard as int, meta,
        Obj.invalid, false, 0.0, 0.0, 0.0, 0.0, false, 5, 1, 15);
}
)"),
        nullptr);

    {
        ScopedCombatObjects scope;
        auto* area = scope.make_area();
        auto* caster = scope.make_creature();
        auto* chest = scope.make_item();
        ASSERT_NE(area, nullptr);
        ASSERT_NE(caster, nullptr);
        ASSERT_NE(chest, nullptr);
        place_in_area(caster->handle(), area->handle().id, {0.0f, 0.0f, 0.0f});

        auto r0 = rt.execute_script("test.synth_armor_asf", "check_synth_armor", {});
        ASSERT_TRUE(r0.ok()) << r0.error_message;
        EXPECT_EQ(r0.value.data.ival, 1) << "armor.2da ASF must load dynamically from synthetic table";

        // 100% synthetic ASF without Still Spell -> fizzles (use_status_asf_failed == -3).
        auto r1 = rt.execute_script("test.synth_armor_asf", "cast_with_synth_armor",
            {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(caster->handle()),
                nwn1::bridge::make_object_arg(chest->handle()), smalls::Value::make_bool(false)});
        ASSERT_TRUE(r1.ok()) << r1.error_message;
        EXPECT_EQ(r1.value.data.ival, -3) << "100% synthetic ASF must fizzle arcane spell";

        // Same 100% synthetic ASF WITH Still Spell -> bypasses ASF and applies (use_status_handled == 1)!
        auto r2 = rt.execute_script("test.synth_armor_asf", "cast_with_synth_armor",
            {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(caster->handle()),
                nwn1::bridge::make_object_arg(chest->handle()), smalls::Value::make_bool(true)});
        ASSERT_TRUE(r2.ok()) << r2.error_message;
        EXPECT_EQ(r2.value.data.ival, 1) << "Still Spell must bypass arcane spell failure";
    }

    kernel::services().shutdown();
    std::filesystem::remove_all(tmp_dir);
    kernel::services().start();
}

TEST(Nwn1CombatSubsystems, MidCastIncapacitationAndSilenceInterruptActiveCast)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.midcast_interrupt", R"(
import core.array as arr;
import core.object as Obj;
from core.types import { Spell };
import nwn1.ability as Ability;
import nwn1.constants as Const;
import nwn1.creature as NCre;
import nwn1.effects as nwn1eff;
import nwn1.init as Init;
import nwn1.metamagic as Meta;
from nwn1.ability import { AbilityUse, AbilityUseResult };
from nwn1.propsets import { CreatureHealth, CreatureLevels, CreatureSpellbook, CreatureStats, SpellEntry };

var fired_count: int = 0;
var last_cl: int = 0;
var last_dc: int = 0;

fn _probe(use: AbilityUse): AbilityUseResult {
    fired_count += 1;
    last_cl = use.caster_level;
    last_dc = use.save_dc;
    var r = Ability.empty_result();
    r.handled = true;
    r.consume_use = true;
    return r;
}

fn setup_caster(caster: Creature, spell_id: int, meta: int) {
    Init.init();
    fired_count = 0;
    last_cl = 0;
    last_dc = 0;
    Ability.clear_handlers();
    Ability.register_handler("midcast_probe", Ability.domain_spell, spell_id, _probe);

    var st = get_propset!(CreatureStats)(caster);
    st.abilities[Const.ability_intelligence as int] = 18; // +4 mod
    var lv = get_propset!(CreatureLevels)(caster);
    lv.classes[0] = Const.class_type_wizard as int;
    lv.class_levels[0] = 7;
    var h = get_propset!(CreatureHealth)(caster);
    h.hp_max = 100;
    h.hp_current = 100;

    var book = get_propset!(CreatureSpellbook)(caster);
    arr.clear(book.entries);
    const eff_level = NCre.effective_spell_level(Const.class_type_wizard, Spell(spell_id), meta);
    arr.push(book.entries, SpellEntry {
        class_id = Const.class_type_wizard as int,
        spell_level = eff_level >= 0 ? eff_level : 1,
        slot = 0,
        spell_id = spell_id,
        metamagic = meta,
        flags = 0,
    });
}

fn apply_condition(cre: Creature, kind: int) {
    if (kind == 0) { Obj.apply_effect(cre as object, nwn1eff.hold(60.0)); }
    elif (kind == 1) { Obj.apply_effect(cre as object, nwn1eff.silence(60.0)); }
    elif (kind == 2) { Obj.apply_effect(cre as object, nwn1eff.stunned(60.0)); }
    elif (kind == 3) { Obj.apply_effect(cre as object, nwn1eff.sleep(60.0)); }
    elif (kind == 4) { Obj.apply_effect(cre as object, nwn1eff.daze(60.0)); }
    elif (kind == 5) { Obj.apply_effect(cre as object, nwn1eff.confusion(60.0)); }
    elif (kind == 6) { Obj.apply_effect(cre as object, nwn1eff.fear(60.0)); }
    elif (kind == 7) { Obj.apply_effect(cre as object, nwn1eff.knockdown(60.0)); }
}

fn slot_remaining(caster: Creature, spell_id: int, meta: int): int {
    return Ability.can_use_spell(caster, Const.class_type_wizard, Spell(spell_id), meta) ? 1 : 0;
}

fn get_fired_count(): int { return fired_count; }
fn get_last_cl(): int { return last_cl; }
fn get_last_dc(): int { return last_dc; }
)"),
        nullptr);

    const auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
        auto r = rt.execute_script("test.midcast_interrupt", fn, args);
        EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
        return r.value.data.ival;
    };

    // Magic Missile (107) has VS = "vs" (verbal + somatic).
    constexpr int32_t spell_magic_missile = 107;
    constexpr int32_t meta_none = 0;
    constexpr int32_t meta_silent = 16; // Metamagic.metamagic_silent

    auto run_midcast_case = [&](int32_t condition_kind, int32_t meta, bool expect_complete) {
        ScopedCombatObjects scope;
        auto* area = scope.make_area();
        auto* caster = scope.make_creature();
        auto* target = scope.make_creature();
        ASSERT_NE(area, nullptr);
        ASSERT_NE(caster, nullptr);
        ASSERT_NE(target, nullptr);

        place_in_area(caster->handle(), area->handle().id, {0.0f, 0.0f, 0.0f});
        place_in_area(target->handle(), area->handle().id, {4.0f, 0.0f, 0.0f});
        set_vitals(caster->handle(), 100, 100);
        set_vitals(target->handle(), 100, 100);

        auto sr = rt.execute_script("test.midcast_interrupt", "setup_caster",
            {nwn1::bridge::make_object_arg(caster->handle()),
                smalls::Value::make_int(spell_magic_missile),
                smalls::Value::make_int(meta)});
        ASSERT_TRUE(sr.ok()) << sr.error_message;

        nav::NavWorldState nav_world;
        gameplay::ActorActionState state{};
        state.actor = caster->handle();
        gameplay::ActorActionRequest req{};
        req.actor_index = 0;
        req.kind = gameplay::ActionKind::use_ability;
        req.target = target->handle();
        req.ability_domain = 0; // domain_spell
        req.ability_id = spell_magic_missile;
        req.ability_source = 10; // Wizard
        req.ability_modifier = meta;
        req.ability_range = 20.0f;
        req.cast_ticks = 4;

        gameplay::ActorActionResult submit_res{};
        ASSERT_TRUE(gameplay::submit_actor_actions(
            std::span{&state, 1}, std::span{&req, 1}, std::span{&submit_res, 1}));
        ASSERT_EQ(submit_res.status, gameplay::ActionStatus::accepted);

        // Tick 1: snapshots cast and enters ActionPhase::casting.
        gameplay::ActionMovement move{};
        gameplay::ActorActionResult prep_res{};
        gameplay::ActorActionResult step_res{};
        gameplay::ActionMovementStatus arrived = gameplay::ActionMovementStatus::arrived;
        ASSERT_TRUE(gameplay::prepare_actor_actions(area->handle(), std::span{&state, 1},
            std::span{&move, 1}, std::span{&prep_res, 1}));
        ASSERT_TRUE(gameplay::complete_actor_actions(area->handle(), nav_world, 1.5f,
            std::span{&state, 1}, std::span{&arrived, 1}, std::span{&step_res, 1}));
        ASSERT_EQ(state.phase, gameplay::ActionPhase::casting);

        // Apply condition mid-cast with ZERO HP damage!
        auto ar = rt.execute_script("test.midcast_interrupt", "apply_condition",
            {nwn1::bridge::make_object_arg(caster->handle()),
                smalls::Value::make_int(condition_kind)});
        ASSERT_TRUE(ar.ok()) << ar.error_message;

        // Tick 2+: must interrupt immediately on next tick when blocked, or complete for Silent Spell + Silence.
        for (int tick = 0; tick < 6; ++tick) {
            ASSERT_TRUE(gameplay::prepare_actor_actions(area->handle(), std::span{&state, 1},
                std::span{&move, 1}, std::span{&prep_res, 1}));
            ASSERT_TRUE(gameplay::complete_actor_actions(area->handle(), nav_world, 1.5f,
                std::span{&state, 1}, std::span{&arrived, 1}, std::span{&step_res, 1}));
            if (step_res.status == gameplay::ActionStatus::applied
                || step_res.status == gameplay::ActionStatus::rejected
                || step_res.status == gameplay::ActionStatus::profile_failed) {
                break;
            }
        }

        if (expect_complete) {
            EXPECT_EQ(step_res.status, gameplay::ActionStatus::applied)
                << "condition_kind=" << condition_kind << " meta=" << meta;
            EXPECT_EQ(step_res.ability_status, 1);
            EXPECT_EQ(call_int("get_fired_count", {}), 1);
            EXPECT_EQ(call_int("get_last_cl", {}), 7);
            EXPECT_EQ(call_int("get_last_dc", {}), 15);
            EXPECT_EQ(call_int("slot_remaining", {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(spell_magic_missile), smalls::Value::make_int(meta)}), 0);
        } else {
            EXPECT_EQ(step_res.status, gameplay::ActionStatus::rejected)
                << "condition_kind=" << condition_kind << " meta=" << meta;
            EXPECT_EQ(step_res.ability_status, -2)
                << "expected interrupted status (-2) for condition_kind=" << condition_kind;
            EXPECT_EQ(call_int("get_fired_count", {}), 0)
                << "interrupted spell must NOT fire for condition_kind=" << condition_kind;
            EXPECT_EQ(call_int("slot_remaining", {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(spell_magic_missile), smalls::Value::make_int(meta)}), 1)
                << "interrupted spell must NOT consume slot for condition_kind=" << condition_kind;
        }
    };

    // Hold (0), Silence non-Silent (1), Stun (2), Sleep (3), Daze (4), Confusion (5), Fear (6), Knockdown (7) -> ALL interrupt!
    for (int32_t kind = 0; kind <= 7; ++kind) {
        run_midcast_case(kind, meta_none, false);
    }
    // Silence mid-cast WITH Silent Spell metamagic -> completes and preserves snapshot!
    run_midcast_case(1, meta_silent, true);
}

TEST(Nwn1CombatSubsystems, ConditionBehaviorsDoomSlowDeafnessDazeFearConfusion)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.six_conditions", R"(
import core.array as arr;
import core.effects as eff;
import core.item as CoreItem;
import core.object as Obj;
from core.types import { Spell };
import nwn1.ability as Ability;
import nwn1.combat as NC;
import nwn1.combat_primitives as C;
import nwn1.constants as Const;
import nwn1.creature as NCre;
import nwn1.creature_speeds as Speeds;
import nwn1.creature_state as Cre;
import nwn1.effects as nwn1eff;
import nwn1.init as Init;
import nwn1.metamagic as Meta;
import nwn1.modifier as Mod;
import nwn1.saving_throws as Saves;
import nwn1.spatial_combat as Spatial;
from nwn1.ability import { AbilityUse, AbilityUseResult };
from nwn1.propsets import { CreatureCombat, CreatureHealth, CreatureLevels, CreatureSpellbook, CreatureStats, ItemStats, SpellEntry };

fn _cast_ok(_use: AbilityUse): AbilityUseResult {
    var r = Ability.empty_result();
    r.handled = true;
    r.consume_use = false;
    return r;
}

fn setup_fighter(cre: Creature, weapon: Item, offhand: Item) {
    Init.init();
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[Const.ability_strength as int] = 16;     // +3
    st.abilities[Const.ability_dexterity as int] = 16;    // +3
    st.abilities[Const.ability_constitution as int] = 14; // +2
    st.abilities[Const.ability_intelligence as int] = 16; // +3
    st.abilities[Const.ability_wisdom as int] = 14;       // +2
    st.abilities[Const.ability_charisma as int] = 12;     // +1
    st.save_fort = 5;
    st.save_reflex = 5;
    st.save_will = 5;
    // Give 30 ranks in Listen and Spot so Listen auto-fail under Deafness is unmistakable.
    for (var s = 0; s < 28; s += 1) {
        if (s >= arr.len(st.skills)) { arr.push(st.skills, 10); }
        else { st.skills[s] = 10; }
    }
    st.skills[Const.skill_listen as int] = 30;

    var lv = get_propset!(CreatureLevels)(cre);
    lv.classes[0] = Const.class_type_fighter as int;
    lv.class_levels[0] = 16; // BAB 16 -> 4 onhand attacks
    lv.walkrate = 0;         // PC walkrate = 2.0 m/s
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = 1;
    h.hp_max = 200;
    h.hp_current = 200;

    var ws = get_propset!(ItemStats)(weapon);
    ws.base_item = Const.base_item_longsword as int;
    CoreItem.equip_item_in_slot(cre, weapon, Const.equip_index_righthand);

    if ((offhand as object) != Obj.invalid) {
        var os = get_propset!(ItemStats)(offhand);
        os.base_item = Const.base_item_shortsword as int;
        CoreItem.equip_item_in_slot(cre, offhand, Const.equip_index_lefthand);
    }

    NC.refresh_combat_weapon_cache(cre);
    NCre.update_movement_rate(cre);
}

fn setup_caster(cre: Creature, spell_id: int, meta: int) {
    Init.init();
    Ability.clear_handlers();
    Ability.register_handler("cond_cast", Ability.domain_spell, spell_id, _cast_ok);
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[Const.ability_intelligence as int] = 18;
    var lv = get_propset!(CreatureLevels)(cre);
    lv.classes[0] = Const.class_type_wizard as int;
    lv.class_levels[0] = 7;
    var h = get_propset!(CreatureHealth)(cre);
    h.hp_max = 100;
    h.hp_current = 100;
    var book = get_propset!(CreatureSpellbook)(cre);
    arr.clear(book.entries);
    const eff_level = NCre.effective_spell_level(Const.class_type_wizard, Spell(spell_id), meta);
    arr.push(book.entries, SpellEntry {
        class_id = Const.class_type_wizard as int,
        spell_level = eff_level >= 0 ? eff_level : 1,
        slot = 0,
        spell_id = spell_id,
        metamagic = meta,
        flags = 0,
    });
}

fn apply_cond(cre: Creature, kind: int): eff.Effect {
    var e = eff.invalid();
    if (kind == 0) { e = nwn1eff.doom(60.0); }
    elif (kind == 1) { e = nwn1eff.slow(60.0); }
    elif (kind == 2) { e = nwn1eff.deafness(60.0); }
    elif (kind == 3) { e = nwn1eff.daze(60.0); }
    elif (kind == 4) { e = nwn1eff.fear(60.0); }
    elif (kind == 5) { e = nwn1eff.confusion(60.0); }
    Obj.apply_effect(cre as object, e);
    return e;
}

fn remove_cond(cre: Creature, e: eff.Effect) {
    Obj.remove_effect(cre as object, e);
}

fn get_ab(cre: Creature, tgt: Creature): int {
    return NC.resolve_attack_bonus(cre, Const.attack_type_onhand, tgt as object);
}
fn get_ac(cre: Creature, atk: Creature): int {
    return Mod.compute_armor_class(cre as object, atk as object);
}
fn get_base_dmg(cre: Creature, tgt: Creature): int {
    return NC.resolve_attack_base_damage_result(cre, tgt as object, Const.attack_type_onhand, 1).unblocked;
}
fn get_save(cre: Creature, save_type: int): int {
    return Saves.get_saving_throw(cre as object, Const.Save(save_type), Const.saving_throw_vs_invalid, Obj.invalid, false);
}
fn get_skill_full(cre: Creature, skill_id: int): int {
    return NCre.get_skill_rank_full(cre, Const.Skill(skill_id), Obj.invalid);
}
fn check_listen(cre: Creature, dc: int): int {
    return NCre.resolve_skill_check(cre, Const.skill_listen, dc, Obj.invalid) ? 1 : 0;
}
fn get_attacks_onhand(cre: Creature): int { return NC.resolve_number_of_attacks_onhand(cre); }
fn get_attacks_offhand(cre: Creature): int { return NC.resolve_number_of_attacks_offhand(cre); }
fn get_cooldown(cre: Creature): int { return NC.resolve_attack_cooldown_ticks(cre, 0); }
fn get_init(cre: Creature): int { return NC.resolve_initiative(cre); }
fn get_move_rate(cre: Creature): float { return Speeds.creature_movement_rate(cre); }
fn is_helpless_int(cre: Creature): int { return C.is_helpless(cre as object) ? 1 : 0; }
fn is_flat_footed_int(cre: Creature): int { return C.is_flat_footed(cre as object) ? 1 : 0; }
fn attack_roll_of(cre: Creature, tgt: Creature): int { return NC.resolve_attack(cre, tgt as object).attack_roll; }
fn attack_dmg_of(cre: Creature, tgt: Creature): int { return NC.resolve_attack(cre, tgt as object).damage_total; }
fn can_cast_int(cre: Creature, spell_id: int, meta: int): int {
    return Ability.can_continue_casting(cre, Ability.domain_spell, spell_id, Const.class_type_wizard as int, meta) ? 1 : 0;
}
fn threatens_int(cre: Creature, tgt: Creature): int {
    var pos = Obj.get_position(tgt as object);
    return Spatial.threatens_point(cre, tgt, pos.x, pos.y, pos.z) ? 1 : 0;
}
fn cast_trials_failures(area: Area, caster: Creature, spell_id: int, meta: int, trials: int): int {
    var fails = 0;
    const eff_level = NCre.effective_spell_level(Const.class_type_wizard, Spell(spell_id), meta);
    const slot_level = eff_level >= 0 ? eff_level : 1;
    var book = get_propset!(CreatureSpellbook)(caster);
    for (var i = 0; i < trials; i += 1) {
        arr.clear(book.entries);
        arr.push(book.entries, SpellEntry {
            class_id = Const.class_type_wizard as int,
            spell_level = slot_level,
            slot = 0,
            spell_id = spell_id,
            metamagic = meta,
            flags = 0,
        });
        var st = Ability.execute_ability_impact(area, caster, Ability.domain_spell, spell_id,
            Const.class_type_wizard as int, meta, Obj.invalid, false, 0.0, 0.0, 0.0, 0.0, false, 7, slot_level, 15);
        if (st == -3) {
            fails += 1;
        } elif (st != 1) {
            return -1000 + st;
        }
    }
    return fails;
}
)"),
        nullptr);

    ScopedCombatObjects scope;
    auto* area = scope.make_area();
    auto* f = scope.make_creature();
    auto* dummy = scope.make_creature();
    auto* rh = scope.make_item();
    auto* lh = scope.make_item();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(f, nullptr);
    ASSERT_NE(dummy, nullptr);
    ASSERT_NE(rh, nullptr);
    ASSERT_NE(lh, nullptr);

    place_in_area(f->handle(), area->handle().id, {5.0f, 5.0f, 0.0f});
    place_in_area(dummy->handle(), area->handle().id, {6.0f, 5.0f, 0.0f});
    set_vitals(f->handle(), 200, 200);
    set_vitals(dummy->handle(), 200, 200);

    auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
        auto r = rt.execute_script("test.six_conditions", fn, args);
        EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
        return r.value.data.ival;
    };
    auto apply_cond = [&](Creature* c, int32_t kind) -> smalls::Value {
        auto r = rt.execute_script("test.six_conditions", "apply_cond",
            {nwn1::bridge::make_object_arg(c->handle()), smalls::Value::make_int(kind)});
        EXPECT_TRUE(r.ok()) << r.error_message;
        return r.value;
    };
    auto remove_cond = [&](Creature* c, smalls::Value eff_val) {
        auto r = rt.execute_script("test.six_conditions", "remove_cond",
            {nwn1::bridge::make_object_arg(c->handle()), eff_val});
        EXPECT_TRUE(r.ok()) << r.error_message;
    };

    ASSERT_TRUE(rt.execute_script("test.six_conditions", "setup_fighter",
                      {nwn1::bridge::make_object_arg(f->handle()),
                          nwn1::bridge::make_object_arg(rh->handle()),
                          nwn1::bridge::make_object_arg(lh->handle())})
            .ok());

    const int base_ab = call_int("get_ab", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())});
    const int base_ac = call_int("get_ac", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())});
    const int base_fort = call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(1)});
    const int base_ref = call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(2)});
    const int base_will = call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(3)});
    const int base_skill = call_int("get_skill_full", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(1)}); // Concentration

    int base_dmg = 0;
    {
        ScopedSeededRng rng(0xD00D0001ULL);
        base_dmg = call_int("get_base_dmg", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())});
    }
    int base_init = 0;
    {
        ScopedSeededRng rng(0x14170001ULL);
        base_init = call_int("get_init", {nwn1::bridge::make_object_arg(f->handle())});
    }

    // 1. DOOM: -2 AB, -2 weapon damage, -2 Fort/Ref/Will saves, -2 skill checks.
    {
        auto e = apply_cond(f, 0);
        EXPECT_EQ(call_int("get_ab", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), base_ab - 2);
        {
            ScopedSeededRng rng(0xD00D0001ULL);
            EXPECT_EQ(call_int("get_base_dmg", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), base_dmg - 2);
        }
        EXPECT_EQ(call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(1)}), base_fort - 2);
        EXPECT_EQ(call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(2)}), base_ref - 2);
        EXPECT_EQ(call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(3)}), base_will - 2);
        EXPECT_EQ(call_int("get_skill_full", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(1)}), base_skill - 2);
        remove_cond(f, e);
    }

    // 2. SLOW: -1 AB, -1 AC, -1 Reflex (Fort/Will unchanged), 1 attack/round cap, -50% nav movement speed.
    {
        EXPECT_EQ(call_int("get_attacks_onhand", {nwn1::bridge::make_object_arg(f->handle())}), 4);
        EXPECT_EQ(call_int("get_attacks_offhand", {nwn1::bridge::make_object_arg(f->handle())}), 1);
        EXPECT_EQ(call_int("get_cooldown", {nwn1::bridge::make_object_arg(f->handle())}), 72); // 360 / 5

        // Build real single-tile navmesh and measure 10-tick walking distance normal vs Slowed!
        nw::nav::NavAreaBuildSource src;
        src.surface_walkable = {0u, 1u, 0u};
        src.width = 2;
        src.height = 1;
        for (uint32_t x = 0; x < 2; ++x) {
            const uint32_t v = static_cast<uint32_t>(src.surface_vertices.size());
            const float mx = static_cast<float>(x) * 10.0f;
            src.surface_vertices.insert(src.surface_vertices.end(),
                {{mx, 0.0f, 0.0f}, {mx + 10.0f, 0.0f, 0.0f}, {mx, 10.0f, 0.0f}, {mx + 10.0f, 10.0f, 0.0f}});
            src.surface_indices.insert(src.surface_indices.end(), {v, v + 2, v + 1, v + 1, v + 2, v + 3});
            src.surface_ids.insert(src.surface_ids.end(), {1u, 1u});
        }
        server::AreaSimState sim_area{};
        sim_area.occupied = true;
        sim_area.area_handle = area->handle();
        const uint32_t aidx = 0;
        sim_area.actor_handles.push_back(f->handle());
        sim_area.actor_index_by_handle.emplace(f->handle().to_ull(), aidx);
        sim_area.poses.push_back(server::AreaActorPose{.position = {2.0f, 5.0f, 0.0f}, .yaw = 0.0f});
        sim_area.routes.push_back(server::AreaRouteState{});
        sim_area.actions.push_back(gameplay::ActorActionState{.actor = f->handle()});
        sim_area.dirty_pose_bits.push_back(0u);

        server::AreaNavigationState nav;
        nw::nav::NavTileBuildConfig cfg{};
        cfg.erosion_cells = 1;
        ASSERT_TRUE(server::initialize_area_navigation(nav, std::move(src), Vector<uint8_t>{}, cfg, {}, 0.25f));
        nw::nav::NavStatus nst{};
        ASSERT_TRUE(server::register_area_nav_actors(sim_area, nav, std::span{&aidx, 1}, std::span{&nst, 1}));

        auto step_walk_distance = [&](int ticks) -> float {
            const float start_x = sim_area.poses[aidx].position.x;
            server::AreaDirectMoveInput inp{.actor_index = aidx, .move_axis = {0.0f, 1.0f}, .turn_axis = 0.0f, .walk_rate = -1.0f};
            gameplay::ActionMovementStatus ms{};
            server::AreaNavigationStepStats stats{};
            for (int t = 0; t < ticks; ++t) {
                EXPECT_TRUE(server::step_area_navigation(sim_area, nav, {}, std::span{&inp, 1}, {}, 1.0f / 60.0f,
                    std::span{&ms, 1}, stats));
            }
            return sim_area.poses[aidx].position.x - start_x;
        };

        const float dist_normal = step_walk_distance(30);
        EXPECT_NEAR(dist_normal, 1.0f, 0.05f); // 2.0 m/s * 0.5s = 1.0m

        auto e = apply_cond(f, 1);
        EXPECT_EQ(call_int("get_ab", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), base_ab - 1);
        EXPECT_EQ(call_int("get_ac", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), base_ac - 1);
        EXPECT_EQ(call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(2)}), base_ref - 1);
        EXPECT_EQ(call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(1)}), base_fort);
        EXPECT_EQ(call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(3)}), base_will);
        EXPECT_EQ(call_int("get_attacks_onhand", {nwn1::bridge::make_object_arg(f->handle())}), 1);
        EXPECT_EQ(call_int("get_attacks_offhand", {nwn1::bridge::make_object_arg(f->handle())}), 0);
        EXPECT_EQ(call_int("get_cooldown", {nwn1::bridge::make_object_arg(f->handle())}), 360);

        const auto* live_sp = kernel::objects().components().find_spatial(f->handle());
        ASSERT_NE(live_sp, nullptr);
        EXPECT_FLOAT_EQ(live_sp->movement_rate, 1.0f);

        const float dist_slowed = step_walk_distance(30);
        EXPECT_NEAR(dist_slowed, dist_normal * 0.5f, 0.05f) << "Slow must halve real navigation walk distance";

        remove_cond(f, e);
        EXPECT_FLOAT_EQ(kernel::objects().components().find_spatial(f->handle())->movement_rate, 2.0f);
        const float dist_restored = step_walk_distance(30);
        EXPECT_NEAR(dist_restored, dist_normal, 0.05f) << "Removing Slow must restore full navigation speed";
    }

    // 3. DEAFNESS: -4 initiative, Listen auto-fail, 20% verbal spell failure (bypassed by Silent Spell & non-verbal spells).
    {
        EXPECT_EQ(call_int("check_listen", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(1)}), 1);
        auto e = apply_cond(f, 2);
        {
            ScopedSeededRng rng(0x14170001ULL);
            EXPECT_EQ(call_int("get_init", {nwn1::bridge::make_object_arg(f->handle())}), base_init - 4);
        }
        EXPECT_EQ(call_int("check_listen", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(1)}), 0)
            << "Deafness must automatically fail Listen checks even at DC 1 with 30 ranks";

        auto* caster = scope.make_creature();
        ASSERT_NE(caster, nullptr);
        place_in_area(caster->handle(), area->handle().id, {5.0f, 5.0f, 0.0f});
        auto deaf_caster = apply_cond(caster, 2);

        // Verbal spell (Magic Missile 107, VS="vs") without Silent Spell -> ~20% failure over 200 trials.
        ASSERT_TRUE(rt.execute_script("test.six_conditions", "setup_caster",
                          {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(107), smalls::Value::make_int(0)})
                .ok());
        int verbal_fails = 0;
        {
            ScopedSeededRng rng(0xDEAF0001ULL);
            verbal_fails = call_int("cast_trials_failures",
                {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(caster->handle()),
                    smalls::Value::make_int(107), smalls::Value::make_int(0), smalls::Value::make_int(200)});
        }
        EXPECT_GT(verbal_fails, 20) << "Deafness must cause ~20% verbal spell failure";
        EXPECT_LT(verbal_fails, 65) << "Deafness verbal failure rate should be near 20%";

        // Same verbal spell WITH Silent Spell (16) -> 0 failures!
        ASSERT_TRUE(rt.execute_script("test.six_conditions", "setup_caster",
                          {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(107), smalls::Value::make_int(16)})
                .ok());
        {
            ScopedSeededRng rng(0xDEAF0001ULL);
            EXPECT_EQ(call_int("cast_trials_failures",
                          {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(caster->handle()),
                              smalls::Value::make_int(107), smalls::Value::make_int(16), smalls::Value::make_int(200)}),
                0)
                << "Silent Spell must bypass Deafness verbal spell failure";
        }

        // Somatic-only spell (Clarity 21, VS="s") -> 0 failures!
        ASSERT_TRUE(rt.execute_script("test.six_conditions", "setup_caster",
                          {nwn1::bridge::make_object_arg(caster->handle()), smalls::Value::make_int(21), smalls::Value::make_int(0)})
                .ok());
        {
            ScopedSeededRng rng(0xDEAF0001ULL);
            EXPECT_EQ(call_int("cast_trials_failures",
                          {nwn1::bridge::make_object_arg(area->handle()), nwn1::bridge::make_object_arg(caster->handle()),
                              smalls::Value::make_int(21), smalls::Value::make_int(0), smalls::Value::make_int(200)}),
                0)
                << "Non-verbal spell (VS='s') must not suffer Deafness verbal spell failure";
        }

        remove_cond(caster, deaf_caster);
        remove_cond(f, e);
    }

    // 4. DAZE: blocks offensive attacks and casting, but does NOT make creature helpless or lose Dex/AC.
    {
        auto e = apply_cond(f, 3);
        EXPECT_EQ(call_int("is_helpless_int", {nwn1::bridge::make_object_arg(f->handle())}), 0);
        EXPECT_EQ(call_int("is_flat_footed_int", {nwn1::bridge::make_object_arg(f->handle())}), 0);
        EXPECT_EQ(call_int("get_ac", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), base_ac);
        EXPECT_EQ(call_int("attack_roll_of", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), -1);
        EXPECT_EQ(call_int("attack_dmg_of", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), 0);
        EXPECT_EQ(call_int("can_cast_int", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(107), smalls::Value::make_int(0)}), 0);
        remove_cond(f, e);
    }

    // 5. FEAR: -2 AB, -2 Fort/Ref/Will saves, -2 skills, AND blocks offensive attacks and casting.
    {
        auto e = apply_cond(f, 4);
        EXPECT_EQ(call_int("get_ab", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), base_ab - 2);
        EXPECT_EQ(call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(1)}), base_fort - 2);
        EXPECT_EQ(call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(2)}), base_ref - 2);
        EXPECT_EQ(call_int("get_save", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(3)}), base_will - 2);
        EXPECT_EQ(call_int("get_skill_full", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(1)}), base_skill - 2);
        EXPECT_EQ(call_int("attack_roll_of", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), -1);
        EXPECT_EQ(call_int("can_cast_int", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(107), smalls::Value::make_int(0)}), 0);
        remove_cond(f, e);
    }

    // 6. CONFUSION: blocks controlled attacks, threat/AoOs, and casting.
    {
        auto e = apply_cond(f, 5);
        EXPECT_EQ(call_int("attack_roll_of", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), -1);
        EXPECT_EQ(call_int("attack_dmg_of", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), 0);
        EXPECT_EQ(call_int("threatens_int", {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(dummy->handle())}), 0);
        EXPECT_EQ(call_int("can_cast_int", {nwn1::bridge::make_object_arg(f->handle()), smalls::Value::make_int(107), smalls::Value::make_int(0)}), 0);
        remove_cond(f, e);
    }
}

TEST(Nwn1CombatSubsystems, CleaveChainLimitIsPerAttackerNotGlobal)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.cleave_per_attacker", R"(
import core.item as CoreItem;
import nwn1.combat as NC;
import nwn1.constants as Const;
import nwn1.creature_state as Cre;
import nwn1.init as Init;
from nwn1.propsets import { CreatureHealth, CreatureLevels, CreatureStats, ItemStats };

fn setup_cleaver(cre: Creature, weapon: Item, faction: int, great: bool) {
    Init.init();
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[Const.ability_strength as int] = 40;
    var lv = get_propset!(CreatureLevels)(cre);
    lv.classes[0] = Const.class_type_fighter as int;
    lv.class_levels[0] = 20;
    Cre.add_feat(cre, Const.feat_cleave);
    if (great) { Cre.add_feat(cre, Const.feat_great_cleave); }
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = faction;
    h.hp_max = 500;
    h.hp_current = 500;
    var ws = get_propset!(ItemStats)(weapon);
    ws.base_item = Const.base_item_longsword as int;
    CoreItem.equip_item_in_slot(cre, weapon, Const.equip_index_righthand);
    NC.refresh_combat_weapon_cache(cre);
}

fn setup_minion(cre: Creature, faction: int) {
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[Const.ability_dexterity as int] = 1;
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = faction;
    h.hp_max = 1;
    h.hp_current = 1;
}

fn get_hp(cre: Creature): int {
    return get_propset!(CreatureHealth)(cre).hp_current;
}
)"),
        nullptr);

    ScopedSeededRng rng(0xC1EA0017ULL);
    auto& events = kernel::events();
    events.process_until(events.current_tick() + 100000);

    // Part A: 17 independent fighters on the EXACT same tick must ALL receive their Cleave!
    {
        ScopedCombatObjects scope;
        auto* area = scope.make_area();
        ASSERT_NE(area, nullptr);

        constexpr int fighter_count = 20;
        std::vector<Creature*> fighters;
        std::vector<Creature*> targets_a;
        std::vector<Creature*> targets_b;

        for (int i = 0; i < fighter_count; ++i) {
            auto* f = scope.make_creature();
            auto* w = scope.make_item();
            auto* t1 = scope.make_creature();
            auto* t2 = scope.make_creature();
            ASSERT_NE(f, nullptr);
            ASSERT_NE(w, nullptr);
            ASSERT_NE(t1, nullptr);
            ASSERT_NE(t2, nullptr);

            const float base_x = static_cast<float>(i) * 20.0f;
            place_in_area(f->handle(), area->handle().id, {base_x, 0.0f, 0.0f});
            place_in_area(t1->handle(), area->handle().id, {base_x + 1.0f, 0.0f, 0.0f});
            place_in_area(t2->handle(), area->handle().id, {base_x - 1.0f, 0.0f, 0.0f});
            set_vitals(f->handle(), 500, 500);
            set_vitals(t1->handle(), 1, 1);
            set_vitals(t2->handle(), 1, 1);

            ASSERT_TRUE(rt.execute_script("test.cleave_per_attacker", "setup_cleaver",
                              {nwn1::bridge::make_object_arg(f->handle()), nwn1::bridge::make_object_arg(w->handle()),
                                  smalls::Value::make_int(1), smalls::Value::make_bool(false)})
                    .ok());
            ASSERT_TRUE(rt.execute_script("test.cleave_per_attacker", "setup_minion",
                              {nwn1::bridge::make_object_arg(t1->handle()), smalls::Value::make_int(2)})
                    .ok());
            ASSERT_TRUE(rt.execute_script("test.cleave_per_attacker", "setup_minion",
                              {nwn1::bridge::make_object_arg(t2->handle()), smalls::Value::make_int(2)})
                    .ok());

            fighters.push_back(f);
            targets_a.push_back(t1);
            targets_b.push_back(t2);
        }

        auto& sched = combat::active_scheduler_state();
        sched.recent_attacks.clear();

        // Schedule all 17 primary swings on the exact same tick (delay = 1).
        for (int i = 0; i < fighter_count; ++i) {
            ASSERT_TRUE(combat::schedule_attack(fighters[i], targets_a[i], 1));
        }
        events.process_until(events.current_tick() + 1);

        // Every fighter whose primary swing did not roll natural 1 must kill target_a
        // and receive a Cleave follow-up against target_b on the same tick.
        // Run with 20 fighters so even if 1-2 roll natural 1, strictly > 16 distinct
        // attackers trigger Cleave on the SAME tick (impossible under the old global 16/tick cap!).
        int primary_kills = 0;
        int cleave_followups = 0;
        for (int i = 0; i < fighter_count; ++i) {
            auto r1 = rt.execute_script("test.cleave_per_attacker", "get_hp",
                {nwn1::bridge::make_object_arg(targets_a[i]->handle())});
            ASSERT_TRUE(r1.ok());
            if (r1.value.data.ival == 0) {
                ++primary_kills;
                const bool cleaved = std::any_of(sched.recent_attacks.begin(), sched.recent_attacks.end(),
                    [&](const combat::AttackEventRecord& rec) {
                        return rec.attacker == fighters[i]->handle() && rec.target == targets_b[i]->handle();
                    });
                if (cleaved) {
                    ++cleave_followups;
                }
            }
        }
        EXPECT_GT(primary_kills, 16) << "Expected >16 primary kills to exceed old global 16/tick cap";
        EXPECT_EQ(cleave_followups, primary_kills)
            << "Every fighter that killed its primary target on the same tick must receive its Cleave";
    }

    // Part B: A single Great Cleave fighter surrounded by 20 foes still caps at 16 Cleaves/tick!
    {
        events.process_until(events.current_tick() + 10);
        ScopedCombatObjects scope;
        auto* area = scope.make_area();
        auto* hero = scope.make_creature();
        auto* w = scope.make_item();
        ASSERT_NE(area, nullptr);
        ASSERT_NE(hero, nullptr);
        ASSERT_NE(w, nullptr);

        place_in_area(hero->handle(), area->handle().id, {10.0f, 10.0f, 0.0f});
        set_vitals(hero->handle(), 500, 500);
        ASSERT_TRUE(rt.execute_script("test.cleave_per_attacker", "setup_cleaver",
                          {nwn1::bridge::make_object_arg(hero->handle()), nwn1::bridge::make_object_arg(w->handle()),
                              smalls::Value::make_int(1), smalls::Value::make_bool(true)})
                .ok());

        constexpr int foe_count = 20;
        std::vector<Creature*> foes;
        for (int i = 0; i < foe_count; ++i) {
            auto* foe = scope.make_creature();
            ASSERT_NE(foe, nullptr);
            place_in_area(foe->handle(), area->handle().id, {10.5f, 10.0f, 0.0f});
            set_vitals(foe->handle(), 1, 1);
            ASSERT_TRUE(rt.execute_script("test.cleave_per_attacker", "setup_minion",
                              {nwn1::bridge::make_object_arg(foe->handle()), smalls::Value::make_int(2)})
                    .ok());
            foes.push_back(foe);
        }

        // Seed so none of the 17 swings rolls a natural 1.
        ScopedSeededRng chain_rng(0x6BEA7C1EULL);
        ASSERT_TRUE(combat::schedule_attack(hero, foes[0], 1));
        events.process_until(events.current_tick() + 1);

        int dead_foes = 0;
        for (auto* foe : foes) {
            auto r = rt.execute_script("test.cleave_per_attacker", "get_hp",
                {nwn1::bridge::make_object_arg(foe->handle())});
            ASSERT_TRUE(r.ok());
            if (r.value.data.ival == 0) {
                ++dead_foes;
            }
        }
        EXPECT_LE(dead_foes, 17) << "Single Great Cleave attacker must remain bounded at 16 Cleaves/tick (+1 initial)";
        EXPECT_GT(dead_foes, 1) << "Great Cleave chain must fire multiple Cleaves";
    }
}

TEST(Nwn1CombatSubsystems, AoOUsesUnifiedAttackCommitBookkeepingAndTriggersCleave)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.aoo_unified", R"(
import core.item as CoreItem;
import nwn1.combat as NC;
import nwn1.constants as Const;
import nwn1.creature_state as Cre;
import nwn1.init as Init;
import nwn1.spatial_combat as Spatial;
from nwn1.propsets import { CreatureHealth, CreatureLevels, CreatureStats, ItemStats };

fn setup_reactor(cre: Creature, weapon: Item) {
    Init.init();
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[Const.ability_strength as int] = 40;
    var lv = get_propset!(CreatureLevels)(cre);
    lv.classes[0] = Const.class_type_fighter as int;
    lv.class_levels[0] = 20;
    Cre.add_feat(cre, Const.feat_cleave);
    Cre.add_feat(cre, Const.feat_opportunist);
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = 1;
    h.hp_max = 300;
    h.hp_current = 300;
    var ws = get_propset!(ItemStats)(weapon);
    ws.base_item = Const.base_item_longsword as int;
    CoreItem.equip_item_in_slot(cre, weapon, Const.equip_index_righthand);
    NC.refresh_combat_weapon_cache(cre);
}

fn setup_enemy(cre: Creature, hp: int, mobility: bool) {
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[Const.ability_dexterity as int] = 1;
    if (mobility) { Cre.add_feat(cre, Const.feat_mobility); }
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = 2;
    h.hp_max = hp;
    h.hp_current = hp;
}

fn get_hp(cre: Creature): int { return get_propset!(CreatureHealth)(cre).hp_current; }
fn get_aoo_rem(cre: Creature): int { return Spatial.aoo_remaining(cre, Spatial.current_round()); }
)"),
        nullptr);

    ScopedSeededRng rng(0xA00C1EA7ULL);
    auto& events = kernel::events();
    events.process_until(events.current_tick() + 100000);

    ScopedCombatObjects scope;
    auto* area = scope.make_area();
    auto* reactor = scope.make_creature();
    auto* weapon = scope.make_item();
    auto* mover = scope.make_creature();
    auto* bystander = scope.make_creature();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(reactor, nullptr);
    ASSERT_NE(weapon, nullptr);
    ASSERT_NE(mover, nullptr);
    ASSERT_NE(bystander, nullptr);

    place_in_area(reactor->handle(), area->handle().id, {10.0f, 10.0f, 0.0f});
    place_in_area(mover->handle(), area->handle().id, {11.0f, 10.0f, 0.0f});
    place_in_area(bystander->handle(), area->handle().id, {9.0f, 10.0f, 0.0f});
    set_vitals(reactor->handle(), 300, 300);
    set_vitals(mover->handle(), 1, 1);
    set_vitals(bystander->handle(), 50, 50);

    ASSERT_TRUE(rt.execute_script("test.aoo_unified", "setup_reactor",
                      {nwn1::bridge::make_object_arg(reactor->handle()), nwn1::bridge::make_object_arg(weapon->handle())})
            .ok());
    ASSERT_TRUE(rt.execute_script("test.aoo_unified", "setup_enemy",
                      {nwn1::bridge::make_object_arg(mover->handle()), smalls::Value::make_int(1), smalls::Value::make_bool(true)})
            .ok());
    ASSERT_TRUE(rt.execute_script("test.aoo_unified", "setup_enemy",
                      {nwn1::bridge::make_object_arg(bystander->handle()), smalls::Value::make_int(50), smalls::Value::make_bool(false)})
            .ok());

    // Enter combat with a future delay so reactor has NOT acted yet.
    ASSERT_TRUE(combat::start_auto_attack(reactor, bystander, 100, 0));
    ASSERT_FALSE(combat::has_acted_in_combat(reactor));

    auto& sched = combat::active_scheduler_state();
    sched.recent_attacks.clear();

    // Mover exits reactor's melee reach -> provokes movement reaction (NWN1 AoO)!
    const int32_t aoo_count = combat::on_actor_moved(
        area->handle(), mover->handle(), {11.0f, 10.0f, 0.0f}, {15.0f, 10.0f, 0.0f});
    EXPECT_EQ(aoo_count, 1);

    // 1. Unified bookkeeping updated has_acted, recorded recent_attacks, spent AoO budget, killed mover!
    EXPECT_TRUE(combat::has_acted_in_combat(reactor))
        << "AoO swing must mark reactor as having acted in combat";
    auto rem_r = rt.execute_script("test.aoo_unified", "get_aoo_rem",
        {nwn1::bridge::make_object_arg(reactor->handle())});
    ASSERT_TRUE(rem_r.ok());
    EXPECT_EQ(rem_r.value.data.ival, 0) << "AoO must consume per-round reaction budget";

    ASSERT_EQ(sched.recent_attacks.size(), 1u);
    EXPECT_EQ(sched.recent_attacks[0].attacker, reactor->handle());
    EXPECT_EQ(sched.recent_attacks[0].target, mover->handle());
    EXPECT_TRUE(sched.recent_attacks[0].killing_blow);
    EXPECT_GT(sched.recent_attacks[0].damage_applied, 0);

    // 2. Killing blow on AoO scheduled a tick-0 Cleave against bystander!
    events.process_until(events.current_tick());
    auto bhp = rt.execute_script("test.aoo_unified", "get_hp",
        {nwn1::bridge::make_object_arg(bystander->handle())});
    ASSERT_TRUE(bhp.ok());
    EXPECT_LT(bhp.value.data.ival, 50) << "Killing blow from AoO must trigger Cleave against adjacent bystander";
    EXPECT_EQ(sched.recent_attacks.size(), 2u);
    EXPECT_EQ(sched.recent_attacks[1].target, bystander->handle());

    combat::stop_auto_attack(reactor);
}

TEST(Nwn1CombatSubsystems, RangedAttackWhileThreatenedProvokesAoOAndAbortsOnKillOrIncapacitation)
{
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.ranged_aoo", R"(
import core.array as arr;
import core.item as CoreItem;
import core.object as Obj;
import nwn1.combat as NC;
import nwn1.combat_primitives as C;
import nwn1.constants as Const;
import nwn1.init as Init;
import nwn1.onhit_tables as tables;
from nwn1.propsets import { CreatureHealth, CreatureLevels, CreatureStats, ItemStats };

fn setup_archer(cre: Creature, bow: Item, arrows: Item, hp: int) {
    Init.init();
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[Const.ability_dexterity as int] = 30;
    st.abilities[Const.ability_strength as int] = 20;
    var lv = get_propset!(CreatureLevels)(cre);
    lv.classes[0] = Const.class_type_fighter as int;
    lv.class_levels[0] = 20;
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = 1;
    h.hp_max = hp;
    h.hp_current = hp;

    var bs = get_propset!(ItemStats)(bow);
    bs.base_item = Const.base_item_longbow as int;
    CoreItem.equip_item_in_slot(cre, bow, Const.equip_index_righthand);

    var as_ = get_propset!(ItemStats)(arrows);
    as_.base_item = Const.base_item_arrow as int;
    as_.stack_size = 10;
    CoreItem.equip_item_in_slot(cre, arrows, Const.equip_index_arrows);

    NC.refresh_combat_weapon_cache(cre);
}

fn setup_guard(cre: Creature, weapon: Item, lethal: bool, hold_on_hit: bool) {
    Init.init();
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[Const.ability_strength as int] = lethal ? 40 : 10;
    var lv = get_propset!(CreatureLevels)(cre);
    lv.classes[0] = Const.class_type_fighter as int;
    lv.class_levels[0] = 20;
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = 2;
    h.hp_max = 200;
    h.hp_current = 200;

    var ws = get_propset!(ItemStats)(weapon);
    ws.base_item = Const.base_item_longsword as int;
    if (hold_on_hit) {
        var row = tables.row_for_label("Hold");
        var ip: CoreItem.ItemProperty = {
            prop_type = Const.ip_on_hit_properties as int,
            subtype = row,
            cost_table = 24,
            cost_value = 0, // Always (100%, 2 rounds)
            param_table = 255,
            param_value = 0,
            tag = "",
        };
        var props: array!(CoreItem.ItemProperty) = {ip};
        CoreItem.set_item_properties(weapon, props);
    }
    CoreItem.equip_item_in_slot(cre, weapon, Const.equip_index_righthand);
    NC.refresh_combat_weapon_cache(cre);
}

fn setup_distant_target(cre: Creature, hp: int) {
    var st = get_propset!(CreatureStats)(cre);
    st.abilities[Const.ability_dexterity as int] = 1;
    var h = get_propset!(CreatureHealth)(cre);
    h.faction_id = 2;
    h.hp_max = hp;
    h.hp_current = hp;
}

fn get_hp(cre: Creature): int { return get_propset!(CreatureHealth)(cre).hp_current; }
fn get_arrows(arrows: Item): int { return get_propset!(ItemStats)(arrows).stack_size; }
fn is_helpless_int(cre: Creature): int { return C.is_helpless(cre as object) ? 1 : 0; }
)"),
        nullptr);

    auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
        auto r = rt.execute_script("test.ranged_aoo", fn, args);
        EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
        return r.value.data.ival;
    };

    auto& events = kernel::events();
    events.process_until(events.current_tick() + 100000);

    // Case A: Lethal reaction AoO kills shooter -> ranged shot is aborted (0 target dmg, 0 arrows spent).
    {
        ScopedSeededRng rng(0xB0B00001ULL);
        ScopedCombatObjects scope;
        auto* area = scope.make_area();
        auto* shooter = scope.make_creature();
        auto* bow = scope.make_item();
        auto* arrows = scope.make_item();
        auto* guard = scope.make_creature();
        auto* sword = scope.make_item();
        auto* distant = scope.make_creature();
        ASSERT_NE(area, nullptr);
        ASSERT_NE(shooter, nullptr);
        ASSERT_NE(guard, nullptr);
        ASSERT_NE(distant, nullptr);

        place_in_area(shooter->handle(), area->handle().id, {5.0f, 5.0f, 0.0f});
        place_in_area(guard->handle(), area->handle().id, {6.0f, 5.0f, 0.0f});
        place_in_area(distant->handle(), area->handle().id, {15.0f, 5.0f, 0.0f});
        set_vitals(shooter->handle(), 1, 1);
        set_vitals(guard->handle(), 200, 200);
        set_vitals(distant->handle(), 100, 100);

        ASSERT_TRUE(rt.execute_script("test.ranged_aoo", "setup_archer",
                          {nwn1::bridge::make_object_arg(shooter->handle()), nwn1::bridge::make_object_arg(bow->handle()),
                              nwn1::bridge::make_object_arg(arrows->handle()), smalls::Value::make_int(1)})
                .ok());
        ASSERT_TRUE(rt.execute_script("test.ranged_aoo", "setup_guard",
                          {nwn1::bridge::make_object_arg(guard->handle()), nwn1::bridge::make_object_arg(sword->handle()),
                              smalls::Value::make_bool(true), smalls::Value::make_bool(false)})
                .ok());
        ASSERT_TRUE(rt.execute_script("test.ranged_aoo", "setup_distant_target",
                          {nwn1::bridge::make_object_arg(distant->handle()), smalls::Value::make_int(100)})
                .ok());

        auto& sched = combat::active_scheduler_state();
        sched.recent_attacks.clear();

        ASSERT_TRUE(combat::schedule_attack(shooter, distant, 1));
        events.process_until(events.current_tick() + 1);

        EXPECT_EQ(call_int("get_hp", {nwn1::bridge::make_object_arg(shooter->handle())}), 0)
            << "Threatening melee guard must provoke AoO and kill fragile shooter";
        EXPECT_EQ(call_int("get_hp", {nwn1::bridge::make_object_arg(distant->handle())}), 100)
            << "Shot from shooter killed by reaction AoO must NOT damage distant target";
        EXPECT_EQ(call_int("get_arrows", {nwn1::bridge::make_object_arg(arrows->handle())}), 10)
            << "Aborted ranged shot must NOT consume ammunition";
        ASSERT_EQ(sched.recent_attacks.size(), 1u);
        EXPECT_EQ(sched.recent_attacks[0].attacker, guard->handle());
        EXPECT_EQ(sched.recent_attacks[0].target, shooter->handle());
    }

    // Case B: Non-lethal Hold reaction AoO incapacitates shooter -> ranged shot is aborted!
    {
        events.process_until(events.current_tick() + 400);
        ScopedSeededRng rng(0xB0B00002ULL);
        ScopedCombatObjects scope;
        auto* area = scope.make_area();
        auto* shooter = scope.make_creature();
        auto* bow = scope.make_item();
        auto* arrows = scope.make_item();
        auto* guard = scope.make_creature();
        auto* sword = scope.make_item();
        auto* distant = scope.make_creature();
        ASSERT_NE(area, nullptr);
        ASSERT_NE(shooter, nullptr);
        ASSERT_NE(guard, nullptr);
        ASSERT_NE(distant, nullptr);

        place_in_area(shooter->handle(), area->handle().id, {5.0f, 5.0f, 0.0f});
        place_in_area(guard->handle(), area->handle().id, {6.0f, 5.0f, 0.0f});
        place_in_area(distant->handle(), area->handle().id, {15.0f, 5.0f, 0.0f});
        set_vitals(shooter->handle(), 100, 100);
        set_vitals(guard->handle(), 200, 200);
        set_vitals(distant->handle(), 100, 100);

        ASSERT_TRUE(rt.execute_script("test.ranged_aoo", "setup_archer",
                          {nwn1::bridge::make_object_arg(shooter->handle()), nwn1::bridge::make_object_arg(bow->handle()),
                              nwn1::bridge::make_object_arg(arrows->handle()), smalls::Value::make_int(100)})
                .ok());
        ASSERT_TRUE(rt.execute_script("test.ranged_aoo", "setup_guard",
                          {nwn1::bridge::make_object_arg(guard->handle()), nwn1::bridge::make_object_arg(sword->handle()),
                              smalls::Value::make_bool(false), smalls::Value::make_bool(true)})
                .ok());
        ASSERT_TRUE(rt.execute_script("test.ranged_aoo", "setup_distant_target",
                          {nwn1::bridge::make_object_arg(distant->handle()), smalls::Value::make_int(100)})
                .ok());

        ASSERT_TRUE(combat::schedule_attack(shooter, distant, 1));
        events.process_until(events.current_tick() + 1);

        EXPECT_GT(call_int("get_hp", {nwn1::bridge::make_object_arg(shooter->handle())}), 0);
        EXPECT_EQ(call_int("is_helpless_int", {nwn1::bridge::make_object_arg(shooter->handle())}), 1)
            << "Guard's OnHit Hold AoO must incapacitate shooter";
        EXPECT_EQ(call_int("get_hp", {nwn1::bridge::make_object_arg(distant->handle())}), 100)
            << "Incapacitated shooter must NOT fire ranged shot";
        EXPECT_EQ(call_int("get_arrows", {nwn1::bridge::make_object_arg(arrows->handle())}), 10);
    }

    // Case C: Unthreatened archer fires and hits distant target normally.
    {
        events.process_until(events.current_tick() + 400);
        ScopedSeededRng rng(0xB0B00003ULL);
        ScopedCombatObjects scope;
        auto* area = scope.make_area();
        auto* shooter = scope.make_creature();
        auto* bow = scope.make_item();
        auto* arrows = scope.make_item();
        auto* distant = scope.make_creature();
        ASSERT_NE(area, nullptr);
        ASSERT_NE(shooter, nullptr);
        ASSERT_NE(distant, nullptr);

        place_in_area(shooter->handle(), area->handle().id, {5.0f, 5.0f, 0.0f});
        place_in_area(distant->handle(), area->handle().id, {15.0f, 5.0f, 0.0f});
        set_vitals(shooter->handle(), 100, 100);
        set_vitals(distant->handle(), 100, 100);

        ASSERT_TRUE(rt.execute_script("test.ranged_aoo", "setup_archer",
                          {nwn1::bridge::make_object_arg(shooter->handle()), nwn1::bridge::make_object_arg(bow->handle()),
                              nwn1::bridge::make_object_arg(arrows->handle()), smalls::Value::make_int(100)})
                .ok());
        ASSERT_TRUE(rt.execute_script("test.ranged_aoo", "setup_distant_target",
                          {nwn1::bridge::make_object_arg(distant->handle()), smalls::Value::make_int(100)})
                .ok());

        ASSERT_TRUE(combat::schedule_attack(shooter, distant, 1));
        events.process_until(events.current_tick() + 1);

        EXPECT_LT(call_int("get_hp", {nwn1::bridge::make_object_arg(distant->handle())}), 100);
        EXPECT_EQ(call_int("get_arrows", {nwn1::bridge::make_object_arg(arrows->handle())}), 9);
    }
}

TEST(Nwn1CombatSubsystems, DiseaseOnHitUsesRealAndSyntheticDisease2da)
{
    // Part A: Real disease.2da from $NWN_ROOT.
    {
        auto& rt = kernel::runtime();
        ASSERT_NE(rt.load_module_from_source("test.disease_real", R"(
import core.array as arr;
import core.effects as eff;
import core.item as CoreItem;
import core.object as Obj;
import nwn1.constants as Const;
import nwn1.creature as NCre;
import nwn1.diseases as Diseases;
import nwn1.effects as nwn1eff;
import nwn1.init as Init;
import nwn1.on_hit as on_hit;
import nwn1.onhit_tables as tables;
import nwn1.saving_throws as Saves;
from nwn1.propsets import { CreatureHealth, CreatureStats };

fn check_real_table(): int {
    Init.init();
    Diseases.reset_cache();
    if (Diseases.count() < 17) { return -1; }
    if (Diseases.is_valid(-1)) { return -2; }
    if (Diseases.is_valid(999)) { return -3; }

    var bs = Diseases.row_for_label("Blinding_Sickness");
    if (bs < 0) { return -4; }
    var d_bs = Diseases.entry(bs);
    if (d_bs.first_save != 16 || d_bs.subs_save != 16 || d_bs.dice_1 != 4 || d_bs.dam_1 != 1 || d_bs.type_1 != 0) {
        return -5;
    }

    var mr = Diseases.row_for_label("Mummy_Rot");
    if (mr < 0) { return -6; }
    var d_mr = Diseases.entry(mr);
    if (d_mr.first_save != 20 || d_mr.dice_1 != 6 || d_mr.dam_1 != 1 || d_mr.type_1 != 2 || d_mr.disease_type != "SUPER") {
        return -7;
    }

    var rse = Diseases.row_for_label("Red_Slaad_Eggs");
    if (rse < 0) { return -8; }
    var d_rse = Diseases.entry(rse);
    if (d_rse.dam_1 != 2 || d_rse.dice_1 != 6 || d_rse.type_1 != 1
        || d_rse.dam_2 != 2 || d_rse.dice_2 != 6 || d_rse.type_2 != 0
        || d_rse.dam_3 != 2 || d_rse.dice_3 != 6 || d_rse.type_3 != 2) {
        return -9;
    }
    return 1;
}

fn setup_victim(cre: Creature, fort: int) {
    var st = get_propset!(CreatureStats)(cre);
    st.race = Const.racial_type_human as int;
    for (var i = 0; i < 6; i += 1) { st.abilities[i] = 10; }
    st.save_fort = fort;
    var h = get_propset!(CreatureHealth)(cre);
    h.hp_max = 100;
    h.hp_current = 100;
}

fn trigger_disease_on_hit(attacker: Creature, target: Creature, weapon: Item, disease_row: int, apply: bool): int {
    Init.init();
    var row = tables.row_for_label("Disease");
    if (row < 0) { return -1; }
    var ip: CoreItem.ItemProperty = {
        prop_type = Const.ip_on_hit_properties as int,
        subtype = row,
        cost_table = 24,
        cost_value = 0, // Always (100%, 2 rounds)
        param_table = 255,
        param_value = disease_row,
        tag = "",
    };
    var props: array!(CoreItem.ItemProperty) = {ip};
    CoreItem.set_item_properties(weapon, props);
    var res = on_hit.resolve_weapon_on_hit(attacker, target as object, weapon,
        Const.attack_type_onhand, 2, 1, false);
    if (arr.len(res.effects) == 0) { return 0; }
    var e = arr.get(res.effects, 0);
    if (apply) {
        Obj.apply_effect(target as object, e);
    }
    return eff.get_category(e) == Const.effect_category_supernatural ? 2 : 1;
}

fn get_ability(cre: Creature, ab: int): int {
    return NCre.get_ability_score(cre, Const.Ability(ab), false);
}
)"),
            nullptr);

        auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
            auto r = rt.execute_script("test.disease_real", fn, args);
            EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
            return r.value.data.ival;
        };

        EXPECT_EQ(call_int("check_real_table", {}), 1);

        ScopedSeededRng rng(0xD15EA5E1ULL);
        auto& events = kernel::events();
        events.process_until(events.current_tick() + 100000);

        ScopedCombatObjects scope;
        auto* attacker = scope.make_creature();
        auto* weak = scope.make_creature();
        auto* hardy = scope.make_creature();
        auto* weapon = scope.make_item();
        ASSERT_NE(attacker, nullptr);
        ASSERT_NE(weak, nullptr);
        ASSERT_NE(hardy, nullptr);
        ASSERT_NE(weapon, nullptr);

        ASSERT_TRUE(rt.execute_script("test.disease_real", "setup_victim",
                          {nwn1::bridge::make_object_arg(weak->handle()), smalls::Value::make_int(0)})
                .ok());
        ASSERT_TRUE(rt.execute_script("test.disease_real", "setup_victim",
                          {nwn1::bridge::make_object_arg(hardy->handle()), smalls::Value::make_int(40)})
                .ok());

        // Negative and out-of-range rows rejected strictly.
        EXPECT_EQ(call_int("trigger_disease_on_hit",
                      {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(weak->handle()),
                          nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(-1), smalls::Value::make_bool(false)}),
            0);
        EXPECT_EQ(call_int("trigger_disease_on_hit",
                      {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(weak->handle()),
                          nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(999), smalls::Value::make_bool(false)}),
            0);

        // High-Fort creature resists Filth Fever (row 4, First_Save = 12).
        EXPECT_EQ(call_int("trigger_disease_on_hit",
                      {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(hardy->handle()),
                          nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(4), smalls::Value::make_bool(false)}),
            0);

        // Weak creature contracts Mummy Rot (row 6: Supernatural, First_Save=20, 1d6 CON (2); note 6%6==0 STR, NOT CON!).
        const int contracted = call_int("trigger_disease_on_hit",
            {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(weak->handle()),
                nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(6), smalls::Value::make_bool(true)});
        EXPECT_EQ(contracted, 2) << "Mummy Rot must contract as Supernatural disease";

        // Advance 1 round (360 ticks): Mummy Rot drains 1d6 CON (ability 2), leaving STR (ability 0) untouched!
        events.process_until(events.current_tick() + 360);
        const int str_after = call_int("get_ability", {nwn1::bridge::make_object_arg(weak->handle()), smalls::Value::make_int(0)});
        const int con_after = call_int("get_ability", {nwn1::bridge::make_object_arg(weak->handle()), smalls::Value::make_int(2)});
        EXPECT_EQ(str_after, 10) << "Mummy Rot must NOT drain STR (old 6%6==0 bug)";
        EXPECT_LT(con_after, 10) << "Mummy Rot must drain 1d6 CON from real disease.2da";
        EXPECT_GE(con_after, 4);
    }

    // Part B: Synthetic scrambled disease.2da override (blank row 0 + custom row 1 damaging CHA & WIS, zero hardcoded row IDs).
    nw::test::defer_game_services_restore();
    const std::filesystem::path tmp_dir = nw::create_unique_tmp_path();
    const std::filesystem::path ovr_dir = tmp_dir / "ovr";
    std::filesystem::create_directories(ovr_dir);
    {
        std::ofstream f{ovr_dir / "disease.2da", std::ios::binary};
        ASSERT_TRUE(f.good());
        f << "2DA V2.0\n\n"
          << "   Label          Name  First_Save Subs_Save Incu_Hours Dice_1 Dam_1 Type_1 Dice_2 Dam_2 Type_2 Dice_3 Dam_3 Type_3 Type  End_Incu_Script 24_Hour_Script\n"
          << "0  ****           ****  ****       ****      ****       ****   ****  ****   ****   ****  ****   ****   ****  ****   ****  ****            ****\n"
          << "1  Custom_Plague  1000  25         25        1          4      2     5      6      1     4      ****   ****  ****   SUPER ****            ****\n";
    }

    kernel::services().shutdown();
    kernel::services().start();
    auto& resman = kernel::resman();
    resman.unfreeze();
    ASSERT_TRUE(resman.add_override_container(tmp_dir, "ovr"));
    resman.build_registry();
    kernel::twodas().clear();

    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.disease_synth", R"(
import core.array as arr;
import core.effects as eff;
import core.item as CoreItem;
import core.object as Obj;
import nwn1.constants as Const;
import nwn1.creature as NCre;
import nwn1.diseases as Diseases;
import nwn1.effects as nwn1eff;
import nwn1.init as Init;
import nwn1.on_hit as on_hit;
import nwn1.onhit_tables as tables;
import nwn1.saving_throws as Saves;
from nwn1.propsets import { CreatureHealth, CreatureStats };

fn check_synth_table(): int {
    Init.init();
    Diseases.reset_cache();
    if (Diseases.is_valid(0)) { return -1; } // blank row 0 must be rejected!
    if (!Diseases.is_valid(1)) { return -2; }
    if (Diseases.is_valid(2)) { return -3; }
    if (Diseases.row_for_label("Custom_Plague") != 1) { return -4; }
    var d = Diseases.entry(1);
    if (d.first_save != 25 || d.subs_save != 25) { return -5; }
    if (d.dice_1 != 4 || d.dam_1 != 2 || d.type_1 != 5) { return -6; }
    if (d.dice_2 != 6 || d.dam_2 != 1 || d.type_2 != 4) { return -7; }
    if (d.disease_type != "SUPER") { return -8; }
    if (tables.effect_chance(0) != 100) { return -9; }
    var probs = on_hit.validate();
    if (arr.len(probs) != 0) { return -10; }
    return 1;
}

fn setup_victim(cre: Creature) {
    var st = get_propset!(CreatureStats)(cre);
    st.race = Const.racial_type_human as int;
    for (var i = 0; i < 6; i += 1) { st.abilities[i] = 16; }
    st.save_fort = 0;
    var h = get_propset!(CreatureHealth)(cre);
    h.hp_max = 100;
    h.hp_current = 100;
}

fn trigger_on_hit(attacker: Creature, target: Creature, weapon: Item, disease_row: int, apply: bool): int {
    Init.init();
    Diseases.reset_cache();
    var row = tables.row_for_label("Disease");
    if (row < 0) { return -10; }
    var ip: CoreItem.ItemProperty = {
        prop_type = Const.ip_on_hit_properties as int,
        subtype = row,
        cost_table = 24,
        cost_value = 0,
        param_table = 255,
        param_value = disease_row,
        tag = "",
    };
    var props: array!(CoreItem.ItemProperty) = {ip};
    CoreItem.set_item_properties(weapon, props);
    var res = on_hit.resolve_weapon_on_hit(attacker, target as object, weapon,
        Const.attack_type_onhand, 2, 1, false);
    if (arr.len(res.effects) == 0) { return 0; }
    if (apply) {
        Obj.apply_effect(target as object, arr.get(res.effects, 0));
    }
    return 1;
}

fn get_ability(cre: Creature, ab: int): int {
    return NCre.get_ability_score(cre, Const.Ability(ab), false);
}
)"),
        nullptr);

    {
        ScopedSeededRng rng(0xD15EA5E7ULL);
        ScopedCombatObjects scope;
        auto* attacker = scope.make_creature();
        auto* victim = scope.make_creature();
        auto* weapon = scope.make_item();
        ASSERT_NE(attacker, nullptr);
        ASSERT_NE(victim, nullptr);
        ASSERT_NE(weapon, nullptr);

        auto call_int = [&](const char* fn, Vector<smalls::Value> args) -> int32_t {
            auto r = rt.execute_script("test.disease_synth", fn, args);
            EXPECT_TRUE(r.ok()) << fn << ": " << r.error_message;
            return r.value.data.ival;
        };

        EXPECT_EQ(call_int("check_synth_table", {}), 1);
        ASSERT_TRUE(rt.execute_script("test.disease_synth", "setup_victim",
                          {nwn1::bridge::make_object_arg(victim->handle())})
                .ok());

        // Blank row 0 and out-of-range row 2 must be strictly rejected!
        EXPECT_EQ(call_int("trigger_on_hit",
                      {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(victim->handle()),
                          nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(0), smalls::Value::make_bool(false)}),
            0);
        EXPECT_EQ(call_int("trigger_on_hit",
                      {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(victim->handle()),
                          nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(2), smalls::Value::make_bool(false)}),
            0);

        // Synthetic row 1 (Custom_Plague: 2d4 CHA (5) + 1d6 WIS (4), NOT 1%6==1 DEX!)
        // Retry once if the deterministic save roll happens to land on a natural 20 (5% auto-save).
        int synth_contracted = 0;
        for (int attempt = 0; attempt < 4 && synth_contracted == 0; ++attempt) {
            synth_contracted = call_int("trigger_on_hit",
                {nwn1::bridge::make_object_arg(attacker->handle()), nwn1::bridge::make_object_arg(victim->handle()),
                    nwn1::bridge::make_object_arg(weapon->handle()), smalls::Value::make_int(1), smalls::Value::make_bool(true)});
        }
        EXPECT_EQ(synth_contracted, 1);

        auto& events = kernel::events();
        events.process_until(events.current_tick() + 360);

        const int dex_after = call_int("get_ability", {nwn1::bridge::make_object_arg(victim->handle()), smalls::Value::make_int(1)});
        const int wis_after = call_int("get_ability", {nwn1::bridge::make_object_arg(victim->handle()), smalls::Value::make_int(4)});
        const int cha_after = call_int("get_ability", {nwn1::bridge::make_object_arg(victim->handle()), smalls::Value::make_int(5)});
        EXPECT_EQ(dex_after, 16) << "Synthetic row 1 must NOT drain DEX (old 1%6==1 bug)";
        EXPECT_LE(wis_after, 15) << "Custom_Plague must drain 1d6 WIS";
        EXPECT_GE(wis_after, 10);
        EXPECT_LE(cha_after, 14) << "Custom_Plague must drain 2d4 CHA";
        EXPECT_GE(cha_after, 8);
    }

    kernel::services().shutdown();
    std::filesystem::remove_all(tmp_dir);
    kernel::services().start();
}

} // namespace
