#include "nwn1_script_test_helpers.hpp"
#include <nw/kernel/EventSystem.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/rules/Class.hpp>
#include <nw/rules/Spell.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;

// Exercises the ability dispatch contract from smalls, where the context and
// result structs can be inspected directly. Driving it from C++ would only see
// the scalar status the bridge returns.
class Nwn1AbilityPipeline : public ::testing::Test {
};

TEST_F(Nwn1AbilityPipeline, ArmorUsesTypedBonusesAndDispelsAsOne)
{
    auto& runtime = kernel::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.armor_terms", R"(
import core.object as O;
import core.effects as E;
import core.array as A;
import nwn1.effects as Effects;
import nwn1.on_hit as Hit;
import nwn1.modifier as Mod;
import nwn1.constants as Const;

fn check(target: object): bool {
    var base = Mod.compute_armor_class(target, O.invalid);
    var armor = Effects.armor_class_modifier(Const.ac_armor, 1);
    var group: array!(E.Effect) = {};
    A.push(group, armor);
    A.push(group, Effects.armor_class_modifier(Const.ac_deflection, 1));
    A.push(group, Effects.armor_class_modifier(Const.ac_dodge, 1));
    A.push(group, Effects.armor_class_modifier(Const.ac_natural, 1));
    E.set_visual(armor, 16);
    if (!O.apply_linked_effects(target, group)) { return false; }
    if (E.is_link_child(armor) || !E.is_link_child(group[2])) { return false; }
    if (A.len(Hit._resolve_dispel(target, 40, 6)) != 1) { return false; }
    E.set_visual(armor, 42);
    if (Mod.compute_armor_class(target, O.invalid) != base + 4) { return false; }
    var trace = Mod.explain_armor_class(target, O.invalid);
    if (trace.armor_class != base + 4) { return false; }
    if (!O.apply_effect(target, Effects.armor_class_modifier(Const.ac_armor, 3))
        || !O.apply_effect(target, Effects.armor_class_modifier(Const.ac_deflection, 3))
        || !O.apply_effect(target, Effects.armor_class_modifier(Const.ac_natural, 3))
        || !O.apply_effect(target, Effects.armor_class_modifier(Const.ac_dodge, 3))) { return false; }
    if (Mod.compute_armor_class(target, O.invalid) != base + 13
        || Mod.explain_armor_class(target, O.invalid).armor_class != base + 13) { return false; }
    if (!O.remove_effect(target, group[2]) || E.is_valid(armor)) { return false; }
    return Mod.compute_armor_class(target, O.invalid) == base + 12
        && Mod.explain_armor_class(target, O.invalid).armor_class == base + 12;
}
)"),
        nullptr);
    auto* subject = kernel::objects().make<Creature>();
    ASSERT_TRUE(subject);
    auto result = runtime.execute_script("test.armor_terms", "check", {smalls::Value::make_object(subject->handle())});
    EXPECT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
    kernel::objects().destroy(subject->handle());
}

TEST_F(Nwn1AbilityPipeline, LinkedEffectsRejectPartialApplicationAndExpireAsOne)
{
    auto& runtime = kernel::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.linked_effects", R"(
import core.object as O;
import core.effects as E;
import core.array as A;
import nwn1.effects as Effects;
import nwn1.constants as Const;

fn check(target: object): bool {
    var group: array!(E.Effect) = {};
    if (O.apply_linked_effects(target, group)) { return false; }
    var root = Effects.armor_class_modifier(Const.ac_natural, 1);
    E.set_duration(root, 1.0);
    E.set_creator(root, target);
    E.set_spell_id(root, 42);
    E.set_category(root, Const.effect_category_supernatural);
    A.push(group, root);
    A.push(group, root);
    if (O.apply_linked_effects(target, group) || O.has_effect_applied(target, root)) { return false; }
    group[1] = E.invalid();
    if (O.apply_linked_effects(target, group)) { return false; }
    var bad = E.create();
    group[1] = bad;
    if (O.apply_linked_effects(target, group) || O.has_effect_applied(target, root)) { return false; }
    E.destroy(bad);
    group[1] = Effects.attack_modifier(Const.attack_type_any, 2);
    if (!O.apply_linked_effects(target, group)) { return false; }
    E.set_duration(group[1], 2.0);
    E.set_category(group[1], Const.effect_category_magical);
    E.set_spell_id(group[1], 9);
    E.destroy(group[1]);
    return !O.apply_linked_effects(target, group) && !O.apply_effect(target, group[1])
        && E.get_spell_id(group[1]) == 42 && E.get_creator(group[1]) == target
        && E.get_duration(group[1]) == 1.0 && E.get_category(group[1]) == Const.effect_category_supernatural;
}
)"),
        nullptr);
    auto* subject = kernel::objects().make<Creature>();
    ASSERT_TRUE(subject);
    auto& events = kernel::events();
    const auto pending = events.pending();
    const auto apply = [&] {
        const auto result = runtime.execute_script("test.linked_effects", "check", {smalls::Value::make_object(subject->handle())});
        ASSERT_TRUE(result.ok()) << result.error_message;
        ASSERT_TRUE(result.value.data.bval);
        ASSERT_EQ(subject->effects().size(), 2u);
    };
    ASSERT_NO_FATAL_FAILURE(apply());
    EXPECT_EQ(events.pending(), pending + 1);
    const auto root = subject->effects().begin()->effect->link_root;
    ASSERT_TRUE(root.is_valid());
    events.advance(59);
    events.process();
    EXPECT_EQ(subject->effects().size(), 2u);
    events.advance(1);
    events.process();
    EXPECT_EQ(subject->effects().size(), 0u);
    EXPECT_FALSE(kernel::effects().get(root));

    ASSERT_NO_FATAL_FAILURE(apply());
    const auto next = subject->effects().begin()->effect->link_root;
    EXPECT_NE(next, root);
    kernel::objects().destroy(subject->handle());
    EXPECT_FALSE(kernel::effects().get(next));
    events.advance(60);
    events.process();
}

TEST_F(Nwn1AbilityPipeline, DispatchMatchesDomainAndAbilityAndPassesContext)
{
    auto& runtime = kernel::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.ability_dispatch", R"(
import nwn1.ability as Ability;
import core.array as A;
import core.object as O;
from nwn1.ability import { AbilityUse, AbilityUseResult };

var calls: int = 0;
var seen_ability: int = 0;
var seen_dc: int = 0;
var seen_caster_level: int = 0;

fn _probe(use: AbilityUse): AbilityUseResult {
    calls = calls + 1;
    seen_ability = use.ability;
    seen_dc = use.save_dc;
    seen_caster_level = use.caster_level;
    var r = Ability.empty_result();
    r.handled = true;
    r.consume_use = true;
    return r;
}

fn _make_use(domain: int, ability: int, dc: int): AbilityUse {
    var affected: array!(object) = {};
    return AbilityUse {
        domain = domain,
        ability = ability,
        source = 9,
        tier = 1,
        modifier = 0,
        caster = O.invalid as Creature,
        target = O.invalid,
        has_point = false,
        point_x = 0.0,
        point_y = 0.0,
        point_z = 0.0,
        affected = affected,
        caster_level = 7,
        effective_level = 1,
        save_dc = dc,
        is_hostile = true,
    };
}

// A handler registered for one ability receives exactly that ability, and the
// context it is handed carries the caller's values rather than looking them up.
fn exact_match_receives_context(): bool {
    Ability.clear_handlers();
    Ability.register_handler("probe", Ability.domain_spell, 42, _probe);
    calls = 0;
    var r = Ability.resolve_use(_make_use(Ability.domain_spell, 42, 17));
    return r.handled && r.consume_use
        && calls == 1 && seen_ability == 42 && seen_dc == 17 && seen_caster_level == 7;
}

// A different ability in the same domain must not reach the handler.
fn other_ability_is_skipped(): bool {
    Ability.clear_handlers();
    Ability.register_handler("probe", Ability.domain_spell, 42, _probe);
    calls = 0;
    var r = Ability.resolve_use(_make_use(Ability.domain_spell, 43, 17));
    return !r.handled && !r.consume_use && calls == 0;
}

// Neither must the same ability id in a different domain: a feat and a spell
// that happen to share an id are unrelated.
fn other_domain_is_skipped(): bool {
    Ability.clear_handlers();
    Ability.register_handler("probe", Ability.domain_spell, 42, _probe);
    calls = 0;
    var r = Ability.resolve_use(_make_use(Ability.domain_feat, 42, 17));
    return !r.handled && !r.consume_use && calls == 0;
}

// -1 is the wildcard: any ability within the registered domain.
fn wildcard_matches_any_ability_in_domain(): bool {
    Ability.clear_handlers();
    Ability.register_handler("probe", Ability.domain_spell, -1, _probe);
    calls = 0;
    var first = Ability.resolve_use(_make_use(Ability.domain_spell, 1, 11));
    var second = Ability.resolve_use(_make_use(Ability.domain_spell, 2, 12));
    var skipped = Ability.resolve_use(_make_use(Ability.domain_feat, 3, 13));
    return first.handled && second.handled && !skipped.handled
        && calls == 2 && seen_ability == 2 && seen_dc == 12;
}

// Every matching handler runs and the results merge, as on_hit does.
fn multiple_handlers_merge(): bool {
    Ability.clear_handlers();
    Ability.register_handler("a", Ability.domain_spell, -1, _probe);
    Ability.register_handler("b", Ability.domain_spell, 42, _probe);
    calls = 0;
    var r = Ability.resolve_use(_make_use(Ability.domain_spell, 42, 5));
    return r.handled && calls == 2;
}

fn fireball_requires_hostile_point(): bool {
    Ability.register_default_handlers();
    var use = _make_use(Ability.domain_spell, Ability.fireball, 14);
    if (Ability.resolve_use(use).handled) { return false; }
    use.has_point = true;
    use.is_hostile = false;
    if (Ability.resolve_use(use).handled) { return false; }
    use.is_hostile = true;
    var result = Ability.resolve_use(use);
    return result.handled && result.consume_use && result.bursts[0].dice == 7
        && Ability.projectile_ticks(10.0, 2.0) == 34;
}

fn missile_rolls(): bool {
    Ability.register_default_handlers();
    if (Ability.projectile_ticks(10.0) != 68 || Ability.projectile_ticks(0.5) != 15
        || Ability.projectile_ticks(0.0) != 1) { return false; }
    var use = _make_use(Ability.domain_spell, Ability.magic_missile, 0);
    if (Ability.resolve_use(use).handled) { return false; }
    use.target_is_living_enemy = true;
    var blocked = Ability.resolve_use(use);
    if (!blocked.handled || !blocked.consume_use || A.len(blocked.volleys) != 1
        || blocked.volleys[0].projectile != 181 || blocked.volleys[0].impact != 250
        || blocked.volleys[0].dice != 0) { return false; }
    A.push(use.affected, use.target);
    for (var level = 1; level <= 12; level += 1) {
        use.caster_level = level;
        var result = Ability.resolve_use(use);
        if (!result.handled || !result.consume_use || A.len(result.volleys) != 1) { return false; }
        var volley = result.volleys[0];
        var count = level > 8 ? 5 : 1 + (level - 1) / 2;
        if (volley.count != count || volley.spacing_ticks != 6 || volley.projectile != 181
            || volley.impact != 76 || volley.dice != 1 || volley.sides != 4
            || volley.bonus != 1) { return false; }
    }
    use.has_point = true;
    return !Ability.resolve_use(use).handled;
}

fn cure_targets(): bool {
    Ability.register_default_handlers();
    var use = _make_use(Ability.domain_spell, Ability.cure_light_wounds, 0);
    use.is_hostile = false;
    if (Ability.resolve_use(use).handled) { return false; }
    use.target_is_living_ally = true;
    var result = Ability.resolve_use(use);
    if (!result.handled || !result.consume_use || A.len(result.cures) != 1
        || result.cures[0].dice != 1 || result.cures[0].impact != 69
        || A.len(result.volleys) != 0) { return false; }
    use.is_hostile = true;
    if (Ability.resolve_use(use).handled) { return false; }
    use.is_hostile = false;
    use.has_point = true;
    return !Ability.resolve_use(use).handled;
}

fn registry_counts(): bool {
    Ability.clear_handlers();
    if (Ability.handler_count() != 0 || Ability.has_handlers()) { return false; }
    Ability.register_default_handlers();
    if (Ability.handler_count() != 4 || !Ability.has_handlers()) { return false; }
    Ability.clear_handlers();
    return Ability.handler_count() == 0;
}
)"),
        nullptr);

    for (const auto* check : {"exact_match_receives_context",
             "other_ability_is_skipped",
             "other_domain_is_skipped",
             "wildcard_matches_any_ability_in_domain",
             "multiple_handlers_merge",
             "fireball_requires_hostile_point",
             "missile_rolls",
             "cure_targets",
             "registry_counts"}) {
        auto result = runtime.execute_script("test.ability_dispatch", check);
        ASSERT_TRUE(result.ok()) << check << ": " << result.error_message;
        EXPECT_TRUE(result.value.data.bval) << check;
    }
}

// The bridge-facing entry point is callable with the argument shape the action
// layer will use, and gates on slot availability before any handler runs: a
// freshly made creature can pay for nothing.
TEST_F(Nwn1AbilityPipeline, BridgeEntryPointGatesOnAvailability)
{
    constexpr int32_t use_status_unavailable = -1;

    auto* creature = kernel::objects().make<Creature>();
    ASSERT_NE(creature, nullptr);

    const auto wizard = Class::make(10);        // CLASS_TYPE_WIZARD
    const auto magic_missile = Spell::make(107); // SPELL_MAGIC_MISSILE

    Vector<smalls::Value> args;
    args.push_back(nwn1::bridge::make_object_arg(creature->handle()));
    args.push_back(smalls::Value::make_int(*wizard));
    args.push_back(smalls::Value::make_int(*magic_missile));
    args.push_back(smalls::Value::make_int(-1));
    args.push_back(nwn1::bridge::make_object_arg(ObjectHandle{}));
    args.push_back(smalls::Value::make_bool(true));

    const auto status = nwn1::bridge::call_nwn1_module_int("nwn1.ability", "resolve_spell_use", args);
    ASSERT_TRUE(status.has_value());
    EXPECT_EQ(*status, use_status_unavailable);

    kernel::objects().destroy(creature->handle());
}

} // namespace
