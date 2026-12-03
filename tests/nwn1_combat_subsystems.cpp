#include <gtest/gtest.h>

#include "test_kernel_restore.hpp"

#include <nw/gameplay/actions.hpp>
#include <nw/kernel/EventSystem.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/nav/NavWorld.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaSpatialIndex.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/profiles/nwn1/scriptbridge.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/rules/Dice.hpp>
#include <nw/rules/combat.hpp>
#include <nw/rules/combat_scheduler.hpp>
#include <nw/rules/effects.hpp>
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
    arr.push(book.entries, SpellEntry {
        class_id = Const.class_type_wizard as int,
        spell_level = 1,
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
    EXPECT_EQ(states[0].cast_save_dc, 17);
    EXPECT_EQ(states[0].cast_caster_level, 5);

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
    reqs[0].ability_flags = static_cast<uint8_t>(gameplay::action_ability_flag_has_point | gameplay::action_ability_flag_hostile | gameplay::action_ability_flag_defensive);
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

} // namespace
