# NWN1 combat: subsystems blocking the remaining rules

Status (2026-12-03): **mostly resolved** on branch `nwn1-combat-subsystems`; remaining explicit open limits are listed at the top and under each section below. Split out of [the combat rules completion plan](closed/nwn1-combat-rules-completion.md) when that closed.

## Summary of resolution (2026-12-03)

Unblocked by `AreaSpatialIndex`, repeating `EventType::tick_effect`, deterministic `DiceRng`, and `nwn1.ability`:

- **Item 1 (On-hit weapon properties) — DONE except `LevelDrain`**: All 24 remaining label-keyed handlers are implemented in `lib/nw/smalls/scripts/nwn1/on_hit.smalls` (`Hold`, `Confusion`, `Daze`, `Doom`, `Fear`, `Silence`, `Deafness`, `Blindness`, `Slow`, `Knock`, recurring per-round DoTs `Wounding`/`ItemPoison`/`Disease` backed by real `disease.2da` via `data_specs/disease.json` and `nwn1.diseases`, `AbilityDrain`, `SlayRG`, `SlayAG`, `SlayAlignment`, and `LesserDispel`/`DispelMagic`/`GreaterDispel`/`MordsDisjunction` stripping magical effects while preserving supernatural effects). Full NWN1 gameplay behavior is also implemented for `Confusion`, `Daze`, `Doom`, `Fear`, `Deafness`, and `Slow` (including Slow `-50%` movement speed wired into `sim_navigation.cpp` and 1 attack/round cap; Deafness `-4` initiative, Listen auto-fail, and 20% verbal spell failure bypassed by Silent Spell and non-verbal `VS` spells). `on_hit.unimplemented_labels()` now reports only `LevelDrain`. Verified by `Nwn1CombatSubsystems.OnHitAllConditionsRecurringDoTsSlayAndDispel`, `Nwn1CombatSubsystems.ConditionBehaviorsDoomSlowDeafnessDazeFearConfusion`, `Nwn1CombatSubsystems.DiseaseOnHitUsesRealAndSyntheticDisease2da`, and `SmallsEngineIntegration.Nwn1OnHitPropertiesResolveByLabelFromTable`.
- **Item 2 (Spatial combat, reach, AoO, flanking, firing-into-melee, Cleave) — DONE**:
  - Data-driven melee reach (`baseitems.2da` `PrefAttackDist` + explicit `2.0m` fallback when unset/unarmed; ranged weapons do not threaten melee AoOs) in `lib/nw/smalls/scripts/nwn1/spatial_combat.smalls`.
  - Real spatial `is_flanked()` via `AreaSpatialIndex` (`core.area.creatures_within`) replacing the `CreatureCombat.off_target` proxy.
  - Firing-into-melee `-4` attack penalty when target is engaged in melee with an ally, negated by `Point Blank Shot` (feat 27, NWN1's Precise Shot equivalent).
  - Attacks of Opportunity: per-round reaction budget (`1 + CreatureCombat.aoo_extra_reactions`), Mobility (+4 dodge AC vs AoO when not flat-footed), Opportunist (+4 AB on AoO), trained-only Tumble DC 15 to avoid movement AoO, Improved Combat Casting (feat 696) to avoid casting AoO, unified attack commit/bookkeeping path (`nw::combat::execute_aoo_attack` / `core.combat.execute_aoo_attack` marking `has_acted`, committing damage/effects, recording `recent_attacks`, and scheduling Cleave on killing blows), movement AoO provocation wired into `SimRuntime` S4a, casting AoO into `actions.cpp`, and ranged-in-melee AoO wired directly into `nwn1.combat.resolve_attack` (before ammo consumption/rolling; aborts cleanly if killed or incapacitated by a reaction AoO).
  - Cleave (feat 6, 1/round) and Great Cleave (feat 391, unbounded per-round, bounded at 16/tick per attacker in `CombatSchedulerState::cleave_chain_counts`) via optional policy hook `resolve_cleave_target`.
  - Verified by `Nwn1CombatSubsystems.SpatialFlankingAndFiringIntoMelee`, `Nwn1CombatSubsystems.ThreatRangeAndAttacksOfOpportunity`, `Nwn1CombatSubsystems.CleaveAndGreatCleaveFollowUpAttacks`, `Nwn1CombatSubsystems.CleaveChainLimitIsPerAttackerNotGlobal`, `Nwn1CombatSubsystems.AoOUsesUnifiedAttackCommitBookkeepingAndTriggersCleave`, `Nwn1CombatSubsystems.RangedAttackWhileThreatenedProvokesAoOAndAbortsOnKillOrIncapacitation`, and `SimCombat.MovementLeavingThreatZoneProvokesAoOInLiveSim`.
- **Item 3 (Casting-in-combat, school-aware saves, armor ASF) — DONE**:
  - Cast-time snapshot (`snapshot_ability_use`) separated from impact-time AoE/SR/immunity resolution (`execute_ability_impact`) in `lib/nw/gameplay/actions.{hpp,cpp}` and `lib/nw/smalls/scripts/nwn1/ability.smalls`.
  - Mid-cast damage Concentration checks (`DC = 10 + dmg + spell_level`), per-tick and pre-impact mid-cast eligibility revalidation via selected-profile `can_continue_casting` hook (interrupting active casts without slot consumption on `Hold`, `Silence`, `Stun`, `Sleep`, `Daze`, `Confusion`, `Fear`, `Knockdown`, or death while preserving the cast-time CL/level/DC snapshot; Silent Spell still completes under Silence), defensive casting (`action_ability_flag_defensive`, `-4` within `4.0m` of an enemy cancelled by Combat Casting feat 7), and arcane/verbal spell failure (bypassed by Still Spell / Silent Spell).
  - School-aware saving throws (`get_saving_throw_for_school`, `resolve_saving_throw_for_school`) wiring `mfeat_arcane_defense` (+2 vs school) and `mod_type_save` dispatch.
  - `armor.2da` (`ACBONUS`, `DEXBONUS`, `ACCHECK`, `ARCANEFAILURE%`) added to `data_specs/armor.json`, `ArmorEntry`, and `equipment.arcane_spell_failure()`.
  - Verified by `Nwn1CombatSubsystems.AbilityPipelineSnapshotImpactSrImmunityAndCastingInCombat`, `Nwn1CombatSubsystems.MidCastIncapacitationAndSilenceInterruptActiveCast`, `Nwn1CombatSubsystems.SchoolAwareSavingThrowsAndArmorArcaneSpellFailure`, and `Nwn1CombatSubsystems.SyntheticArmor2daArcaneSpellFailureAndStillSpellBypass`.
- **Item 4 (Acted-yet flat-footed & Uncanny Dodge/Reflex) — DONE**:
  - Per-combat `has_acted` state tracked on `combat_scheduler` (`query_combatants_acted`, `mark_combatants_acted`, `in_combat`, `has_acted_in_combat`, `mark_acted_in_combat`, hashed in `compute_sim_world_hash`).
  - `combat_primitives.is_flat_footed()` now covers both helplessness and not-yet-acted in combat; `Uncanny Dodge 1-6` (195, 251-255) negates only not-yet-acted flat-footedness (not helplessness); `Uncanny Reflex` (226) negates all flat-footedness.
  - Verified by `Nwn1CombatSubsystems.ActedYetFlatFootedAndUncannyDodge`.

### Explicit remaining open limits
- **`LevelDrain` on-hit property**: requires negative-level engine/rule machinery (effective level penalty, spell slot loss, death at 0 HD); deliberately left in `on_hit.unimplemented_labels()`.
- **Called Shot (feat 5)** and **Defensive Roll (feat 223)**: Called Shot is unbuilt (movement-rate & arm/leg penalties); Defensive Roll needs a once-per-day rest reset substrate.
- **Turn-based combat scheduler mode**: pacing is policy-driven (`resolve_attack_cooldown_ticks`), but a turn-based turn-grant mode has no consumer yet.
- **`baseitems.2da` `MaxRange` unit**: undocumented non-metre scale; ranged distance gating remains separate from melee `PrefAttackDist`.
- **`itempropdef.2da` in synthetic test fixtures**: `ip_definition_*` natives remain unexercised against synthetic fixtures.

---

Status (2026-11-21 — historical record below): Split out of
[the combat rules completion plan](closed/nwn1-combat-rules-completion.md) when
that closed, as the items blocked on a missing subsystem or missing game data
rather than on rules work. Each blocker is shared rather than per-feat. Ordered
by how much new design each needs.

Updated 2026-11-20 after sweeping `feat.2da` against the feat ids the rules
actually name, and the modifier-type enum against what has dispatch behind it.
That found a fourth blocker -- no initiative system -- and a batch of base NWN1
feats that do nothing. The unblocked ones from that batch have since been
implemented (saving-throw feats, combat-mode and special-attack feat gating,
the passive skill bonuses, Disarm); the rest are under Feat backlog below.
Initiative itself was built on 2026-11-21 (item 4), leaving only the
acted-yet-this-combat state it was also blocking.

None of these should be attempted by inferring the missing pieces. The whole
point of the audit that produced the parent issue was that guessed-at or
unreachable rule code looks implemented and silently does nothing.

## 1. On-hit weapon properties — PARTLY DONE 2026-11-20

`on_hit.smalls` has real dispatch: handlers register by
`(property_type, property_subtype)` and `resolve_weapon_on_hit()` fans item
properties out to them, accumulating `negate_hit`, `base_damage_bonus` and
damage rolls. What it has for handlers is three no-op stubs, and
`register_default_handlers()` **is never called from anywhere**, so
`has_handlers()` is false and the entire path is inert at runtime.

**The data blocker was overstated.** This doc said the subtype vocabulary was
"not in the repo", which was true of test data but not of the capability: the
engine already locates a real install (`lib/nw/util/game_install.*`,
`Config::install_path()`) and `StaticKey`/`Bif` can mount `nwn_base.key` +
`base_2da.bif`. The table is `iprp_onhit.2da` (not `iprp_onhittype`), with
`iprp_onhitdur.2da` alongside it. Both are now data specs.

**Test fixtures are synthetic, not game data.** They carry the real labels at
deliberately different rows, which tests the data-driven property harder than
the shipping table would: anything hardcoded to the real ids fails against them.

**The row ids are nothing like a reasonable guess** -- an earlier draft of this
plan guessed Vorpal at 19; it is not -- and the shipping table leaves a gap in
the middle of the range. That is the whole argument against hardcoding them.
Read the labels and ids from the install when you need them rather than copying
them here.

Behaviour is registered against the stable `Label` string and resolved to a row
at load, so a reordered, trimmed or extended table leaves a handler unregistered
rather than bound to the wrong effect. An unknown label binds nothing. The gap
row is handled by the same `id == index` validity test `baseitems.smalls` uses,
because `load_config!` yields a default-constructed entry there whose string
fields are not readable.

**The real model**, which was not obvious: on-hit effects are probabilistic and
timed. The property's `cost_value` indexes `iprp_onhitdur.2da`, which carries
`EffectChance` (a percentage) and `DurationRounds`. A cost value naming no row
means the property never fires, not that it always fires.

Done: the data specs, label-keyed registration, the chance/duration plumbing,
`OnHitResult` carrying effect intents (it could previously only express damage),
and handlers for **Vorpal**, **Sleep** and **Stun**. `register_default_handlers()`
was dead code called from nowhere; it now runs, lazily on first use rather than
from `Init.init()`, because resolving labels loads a 2da and forcing a config
load during init is what disturbed unrelated tests when the weapon-category
feats were first wired eagerly.

Remaining, and inspectable via `on_hit.unimplemented_labels()` rather than
silent:

- **New condition effect types**: Hold, Confusion, Daze, Doom, Fear, Silence,
  Deafness, Blindness, Slow, Knock.
- **Recurring per-round damage** (a repeating event, not expiry): Wounding,
  ItemPoison, Disease.
- **The spell pipeline**: LesserDispel, DispelMagic, GreaterDispel,
  MordsDisjunction.
- **Race/alignment parameter tables**: SlayRG, SlayAG, SlayAlignment.
- **Level machinery**: LevelDrain.
- **Expressible, just not done**: AbilityDrain — `ability_decrease` exists and
  `param_table_for_row()` already reports which parameter table to read.

Still true:
- **Several properties need per-round ticking.** Wounding, item poison and
  disease are damage over time. Single-shot expiry now works (see the shared
  blocker below), but a *recurring* per-round tick does not exist — that needs a
  repeating event, not a scheduled removal.
- **`itempropdef.2da` is still absent from test data**, so the item-property
  definition metadata (`ip_definition_*` natives) remains unexercised.

Reachable subset once the 2da exists: Vorpal and the three Slay variants map
onto the `death` effect type added by the parent issue, and Stun/Sleep map onto
`stunned`/`sleep`. Those need no tick loop.

## 2. Attacks of opportunity and reach — blocked on spatial/movement events

No concept of either exists anywhere, smalls or native. AoO needs three things
that are all absent:

- **Threat ranges.** Reach is the same gap: nothing reads weapon reach, and
  `baseitems.2da` has no reach column.
- **A provoking event.** Specifically "a creature left a square I threaten", plus
  the other provoking actions. There is no movement event. `core.object` exposes
  `get_position`/`set_position` and no notification; `core.area` exposes only
  width, height, tile count and lighting.
- **A spatial neighbour query.** There is no "creatures near X" in smalls at
  all. `is_flanked()` currently fakes awareness by reading
  `CreatureCombat.off_target`, which is really a modifier-cache invalidation
  key, not a gameplay target.

**The same missing neighbour query blocks the firing-into-melee penalty**, which
is why that one item from the parent ledger is also unfinished: a flat -4 is
trivial, but deciding whether the target is engaged in melee with someone else
requires enumerating nearby creatures.

This is the largest of the three and overlaps a design decision that is already
open elsewhere: the real-time vs turn-based scheduling split in
`combat_scheduler`. It should not be designed as a side effect of a rules fix.

The neighbour-query half now has its own plan:
[spatial queries](closed/spatial-queries.md). That covers the index and the "what is
near this point" capability only — threat ranges, provoking actions and a
reaction slot per round remain this item's own design.

## 3. Casting-in-combat layer — blocked on a cast pipeline

Concentration checks, AoO while casting, and spell interruption all need a spell
cast to be an interruptible action with a beginning and an end.
`spells.smalls` and `metamagic.smalls` are metadata-only and there is no cast
action, so there is nothing to hook. The parent plan already suspected this
belongs with Phase 3's event-loop work rather than with rule content, and that
looks right.

Partially landed already by the parent issue: `equipment.arcane_spell_failure()`
sums arcane spell failure from equipped gear using the real `ArcaneSpellFailure`
column (shields 5/15/50, matching NWN). Still missing is the armour-derived
share, which in NWN comes from `armor.2da` keyed by the armour's AC tier — that
column is not in the `ArmorEntry` data spec and `armor.2da` is not in the test
data.

`mfeat_arcane_defense` also waits on this: Arcane Defense keys off spell school,
and saving throws have no school parameter — `SaveVersus` has 20 values and none
of them are schools. `get_saving_throw()` also does not consult the modifier
registry at all, so `mod_type_save` (declared, id 14) has no dispatch; wiring
that is a prerequisite.

## 4. Initiative — MOSTLY DONE 2026-11-21

The roll, its feats and its effect on ordering are built. What remains is the
flat-footed sense that depends on per-combat "has acted yet" state.

**What exists now.**

- `nwn1.combat.resolve_initiative(attacker)` — d20 + Dex modifier + whatever is
  registered against `mod_type_initiative`. It is an *optional* combat-policy
  hook, resolved by name in `initialize_policy` the same way
  `commit_attack_damage` is: a policy without it leaves every creature at 0,
  which ties and falls back to insertion order, i.e. exactly the old behaviour.
  The engine never interprets the number, so a profile is free to make
  initiative mean a speed stat or a card draw.
- `mod_type_initiative` has dispatch. `init.smalls` registers the feat bonuses
  against it, and it is in `modifier._dispatched_modifier_types()`, so the
  registry guard now accepts registrations there instead of reporting them inert.
- **Improved Initiative** (377, +4), **Blooded** (379, +2 initiative and +2
  Spot), **Epic Superior Initiative** (753, +8). Improved's `SUCCESSOR` in
  `feat.2da` is 753, so the pair does **not** stack — the +8 replaces the +4,
  and the rule reads that relationship out of `nwn1.feats.successor()` rather
  than hardcoding it. Blooded's `SUCCESSOR` is unset, so it stacks with
  whichever of the pair applies. A test asserts both `SUCCESSOR` values, which
  is what pins the distinction between this and the save feats to data rather
  than to two literals in two rules.
- **Ordering.** `EventHandle` grew a signed `priority` field, compared as
  `(tick, priority, sequence)` — lowest first, so combat stores the negated
  roll. A tick's attacks come out in initiative order with `sequence` still
  breaking ties deterministically, and priority never outranks the tick. No
  cancel-and-requeue, and nothing that passes no priority changes behaviour
  because 0 is the neutral value.
- **Once per combat.** `AutoAttackState` caches the roll, rolled on the
  inactive→active transition in `start_auto_attack` and cleared when the
  sequence ends (stopped, target gone, target dead). Retargeting mid-fight
  keeps the existing roll. `nw::combat::current_initiative()` and the
  `core.combat.combat_initiative` native expose the cached value read-only.

**What is still blocked.**

- **The other sense of flat-footed.** What is implemented is the *helpless*
  sense (paralyzed/stunned/asleep). NWN's other sense is "has not acted yet
  this combat", which needs per-combat acted-yet state — initiative alone does
  not supply it. This matters for correctness of a feat, not just coverage:
  **Uncanny Dodge** (195, 251-255) and **Uncanny Reflex** (226) negate the
  not-yet-acted sense and should *not* negate genuine helplessness, so
  implementing them against the currently-available sense would be wrong rather
  than incomplete.
- **Turn-based scheduling.** Initiative orders events *within* a tick. A
  genuinely turn-based mode is a different scheduling mode, not a different
  initiative rule, and is still unbuilt. The groundwork is that pacing already
  belongs to the policy, so that mode can replace it without touching the
  scheduler.

## Feat backlog, grouped by what blocks each

Found by diffing `feat.2da` against the feat ids the rules actually name. Every
feat below is in base NWN1 with a standing mechanical effect and does nothing
here. The ones that were *not* blocked have since been implemented -- saves,
the combat-mode and special-attack feats, the passive skill bonuses, Disarm --
so what is left is grouped by its blocker:

**Feat mechanics are now verifiable.** The install's `lang/en/data/dialog.tlk`
plus `feat.2da`'s `FEAT`/`DESCRIPTION` strrefs give the authoritative text for
every feat, which is the input this backlog previously lacked. TLK V3.0 is a
trivial format -- 20-byte header, then 40-byte entries of
`flags, soundResRef[16], volumeVariance, pitchVariance, offsetToString,
stringSize, soundLength`, with string data at `entries_offset + offsetToString`.
Reading it settled four feats and **caught two implementations of mine that were
wrong** (see below). No game data belongs in this repo; read it in place.

| Blocked on | Feats |
| --- | --- |
| Spatial neighbour query (item 2) | **Cleave** (6), **Great Cleave** (391), **Opportunist** (224), **Mobility** (26, +4 AC vs AoO) |
| Acted-yet state (item 4) | **Uncanny Dodge 1-6** (195, 251-255), **Uncanny Reflex** (226) — initiative itself is done; these need the not-yet-acted sense of flat-footed |
| ~~Initiative — done 2026-11-21~~ | **Improved Initiative** (377), **Blooded** (379), **Epic Superior Initiative** (753) |
| ~~Effect expiry~~ — unblocked 2026-11-20 | nothing left here; **Slippery Mind** turned out not to need it (see below) |
| Nothing — just unbuilt | **Called Shot** (5): -4 attack, Discipline check, legs give -20% movement and -2 Dexterity, arms a cumulative -2 attack. `ObjectSpatialState.movement_rate` exists, so this is reachable. **Defensive Roll** (223): Reflex save at DC = damage dealt for half damage, once per day, not while flat-footed — killing-blow detection and flat-footed both exist now, but "once per day" has no reset substrate |
| ~~Nothing — done 2026-11-20~~ | **Crippling Strike** (222), **Skill Mastery** (225), **Slippery Mind** (259) |

**Cleave specifically.** Kill *detection* is now available — `commit_attack()`
sets `AttackData::is_killing_blow` — but Cleave's extra attack is against
*another creature within reach*, and target selection needs the neighbour query.
The natural decomposition when that exists: the rules layer grants the extra
attack on a killing blow, the action layer picks the target. Granting it now
without a consumer would be exactly the registered-and-inert pattern this
cluster of issues exists to eliminate.

**Two corrections from reading the descriptions**, both to code already shipped
in this cluster:

- **Combat Casting** was implemented as a flat +4 to Concentration. It is not:
  it "does not suffer the standard -4 penalty to Concentration checks when
  casting defensively within four meters of an enemy" — it cancels a situational
  penalty. Neither defensive casting nor that penalty exists, so the flat bonus
  was strictly wrong and has been removed. The feat belongs with item 3.
- **Disarm** modelled Improved Disarm as +4 to the target's Discipline DC. It is
  not: the attacker takes **-6** on the attack roll, reduced to **-4** by
  Improved Disarm, and "the combatant with the larger weapon gains a +4 bonus
  per size category of difference." The penalty now sits on the attack roll via
  the special attack's attack-bonus modifier, and the size difference applies to
  the Discipline DC.

Also worth recording: **Slippery Mind** is an immediate "automatic reroll" of a
failed Will save, not the delayed re-save this doc previously assumed, so it
never needed effect expiry. **Skill Mastery** takes **20** — not 10 — on Disable
Trap, Open Lock and Set Trap.

**Point Blank Shot** (27) is in NWN1 but carries no mechanic of its own there --
it is a prerequisite feat -- so nothing is owed. The parent plan's claim that
Called Shot is likewise absent from base NWN1 was simply wrong; see the
correction on that record.

## Registry consistency guards

Added 2026-11-21. The recurring defect in this ruleset has not been wrong logic,
it has been **machinery that is declared, looks implemented, and nothing can
reach**: `mod_type_save` declared with its own declaration as its only reference
in the codebase, Knockdown never registered and therefore *ungated* rather than
disabled, weapon feats keyed only to the unarmed sentinel,
`register_default_handlers()` called from nowhere. Every one needed a person to
go looking. `Nwn1RegistriesAreSelfConsistent` makes that class mechanical.

`modifier.validate()` reports any modifier registered against a type nothing
sums. Registrations are introspectable but dispatch is not, so the dispatched
set is listed in `modifier.smalls` beside the explanation and the check runs
**asymmetrically** — registrations imply dispatch. That is the direction the bug
travels: someone registers against a type nothing reads, sees no effect, and
gets no error.

`special_attack.validate()` reports any requestable attack id that is not
registered. This one matters because `usable()` **returns true for unregistered
ids**, so a missing registration does not disable an attack, it removes its
requirement entirely.

`effects.validate()` reports an effect type registered with an apply or remove
event mask that `on_effects` has no branch for -- it applies and its state
change never happens, which is how a death effect without a handler would look
-- and the reverse, a branch for a type nobody registers, which is unreachable
because `apply_to()` rejects unregistered types outright. Registrations are
recorded script-side because the native registry has no public query.

**That guard found a dead field first.** `EffectTypeMetadata::event_mask` was
written by `add()` and **never read**, while `object_mask` beside it *is* read
to gate apply. So every `effect_event_none` / `_apply` / `_apply_remove` passed
at registration was decorative: `dispatch_on_effects()` marshalled into the VM
and called `on_effects` for every applied effect, including the fourteen types
with no handler. `EffectSystem::wants_event_dispatch()` now consults it and the
batch is filtered before anything is marshalled, which makes the mask mean what
it says and removes a per-application VM call for most types.

`on_hit.validate()` reports a label `register_default_handlers()` asked for that
`iprp_onhit.2da` does not carry -- `register_handler_for_label()` returns false
and callers ignored it, so a typo'd or renamed label registered nothing and the
property went back to doing nothing silently -- and a handler bound to a subtype
with no row, which can never fire.

`master_feats.validate()` was the prototype and is unchanged.

Every guard was confirmed to have teeth rather than trusted, by breaking the
thing it watches and checking the test fails with a message naming the
consequence:

| Injected fault | Caught by |
| --- | --- |
| Knockdown's registration removed | `usable()` defaults open; the attack is ungated rather than disabled |
| Modifier registered against `mod_type_regeneration` | nothing sums this type, so it contributes nothing |
| `effect_type_sleep` registered for dispatch | registered for dispatch with no `on_effects` branch |
| `"Vorpal"` misspelled as `"Vorpall"` | label did not resolve, so the property does nothing |

The test also asserts each registry it inspects is populated -- save modifiers
present, Knockdown registered, more than ten effect types registered, on-hit
handlers present -- so it cannot pass by looking at nothing.

**Known limit.** The dispatched-types list is hand-maintained, because script
cannot introspect whether a consumer exists. So these catch a registration with
no consumer, and *not* a registry nobody reads at all — `mod_type_regeneration`
with zero registrations still looks fine. Closing that needs either a
convention where registries record their consumers, or a build-time scan of call
sites. The asymmetric half is the half that fires in practice.

`mod_type_initiative` was this guard's own example of an inert type until
initiative was built on 2026-11-21; the probe now watches
`mod_type_regeneration` instead, and asserts initiative *is* populated.

**Not yet guarded**, and a different mechanism each: stale documentation
claims, and tests that pass for the wrong reason — the German TLK
test asserting on the pre-save object hid three `save_as` bugs, and a benchmark
that could not fail reported attacks against a corpse.

## Smaller inconsistencies worth a pass

Not blocked on anything, just noted during the audit and left alone rather than
changed mid-task:

- ~~**Two formulas for one concept.**~~ Resolved 2026-11-21: damage immunity
  sums across sources, so `resolve_damage_immunity()` now adds the
  modifier-registry term and the effect delta instead of taking the max, which
  is what `_make_elemental_damage_result()` already did. Summing also keeps
  vulnerability intact without a special case.

  Note this is currently **unobservable**: nothing anywhere registers a
  `mod_type_dmg_immunity` modifier, so that term is always 0 and max and sum
  agree. It is not covered by a new test either — the modifier registry has no
  unregister, and `RestoreGameServices` is a no-op on the common path, so a test
  that registered an immunity modifier would leak into every later test that
  resolves damage. The change matters once a real immunity modifier exists.
- **`is_flanked()` reads `CreatureCombat.off_target`**, which is a
  modifier-cache invalidation key rather than a gameplay target. It works by
  accident, and it is the wrong seam -- the more so now that flanking shares a
  code path with flat-footed in `resolve_target_state()`.
- **`on_hit.register_default_handlers()` is dead code**, called from nowhere, so
  even the stub dispatch never runs. Worth deleting or wiring when item 1 is
  picked up.
- **`armor.2da` is not in the data spec.** `ArmorEntry` carries exactly `id` and
  `cost`. Armour AC tier, the max-Dex cap and armour-derived arcane spell
  failure all live in that 2da, and it is not in the test data either.
- **`baseitems.2da` `MaxRange` is loaded but unused**, because the column's unit
  is undocumented and plainly not metres (a longsword carries 100, a longbow
  200, and one row holds `*`). Ranged range gating waits on knowing the unit.

## Shared blocker: effect expiry — FIXED 2026-11-20

`Effect::duration` was stored and never acted on, so every effect was permanent
regardless of its duration. It turned out `EventType::remove_effect` was already
fully implemented in `EventSystem::process()` and simply never scheduled;
`EffectSystem::apply_to()` now schedules it. Durations are seconds, zero or
negative means permanent, and the condition constructors in `nwn1.effects` take
one. `expire_day`/`expire_time` stay unused — there is no world calendar, and
expiry runs off the tick clock instead.

The canonical rate now lives in one place, `kernel::ticks_per_second` (60), with
`gameplay::action_ticks_per_second` an alias of it rather than a second constant
that merely has to agree.

What this unblocks: timed conditions generally, and specifically the durational
half of **Called Shot** and **Slippery Mind**. Wounding, item poison and disease
additionally need damage *recurring* per round, which is a scheduling question
rather than an expiry one — a repeating event, not a single removal.

Still open, and worth knowing: `round_ticks` in `combat_scheduler` defaults to
**60**, which at 60 ticks/second is a one-second combat round. An NWN round is
six seconds, so that default looks like it should be 360. Nothing depends on it
being wrong today because nothing drives sustained combat, but it will change
attack pacing when something does, so it wants a deliberate decision rather than
a silent fix.

## Combat pacing and who may schedule

Recorded 2026-11-21 because the current division of labour is not obvious from
either side of the boundary.

**How it works today.** C++ owns the loop entirely; scripts are consulted for
decisions and cannot initiate anything.

1. `nw::combat::start_auto_attack()` registers an `AutoAttackState` and posts a
   custom event on `kernel::events()`.
2. `auto_attack_event_callback()` fires, calls the policy's `resolve_attack`,
   commits the result through `commit_attack()`, then asks the policy
   `resolve_attack_cooldown_ticks` how long to wait and posts the next event.
3. `EventSystem` is a tick-ordered priority queue driven by `advance()` /
   `process()`, both C++.

So the policy answers *"what happens"* and *"how long until the next one"*. It
cannot say *"attack again now"*, *"attack this other target"*, or *"wake me in N
ticks"*.

**Pacing is no longer the engine's.** `resolve_attack_cooldown_ticks` and
friends used to default `round_ticks` to 60, which at
`kernel::ticks_per_second` (60) is a one-second round where NWN's is six —
attacks landed six times too fast. The parameter is now `pacing_ticks` and
defaults to **0, meaning "use the policy's own pacing"**; the nwn1 policy
answers with `Const.combat_round_ticks` (360) divided among the attacker's
attacks. An explicit budget is still honoured, so a caller can impose one.

That is the seam the other models plug into, and none of them need the scheduler
to change: a turn-based mode returns a sentinel until its turn is granted, and an
action-driven one a per-attack recovery with no round at all. The round-division
is nwn1's model, commented as such in `resolve_attack_cooldown_ticks`.

**What "scripts can schedule attacks" needs.** Nothing in `core/*.smalls`
exposes scheduling — `core.combat` is queries and dice only — so this is new
surface, in two sizes:

- *Small, and probably enough for combat:* **done 2026-11-21.**
  `core.combat` now exposes `schedule_attack`, `start_auto_attack` and
  `stop_auto_attack`. Request-shaped on purpose: a script asks the engine to
  schedule, and never hands over a closure the engine must retain, which would
  put VM state in the event queue and break the explicit-data contract
  `nw::gameplay`'s action rows already hold themselves to — the thing that makes
  the queue reconstructible for checkpoint and replay.
  `Nwn1ScriptsCanScheduleAttacks` drives a one-shot attack, an auto-attack
  sequence, and a script-issued stop, and checks damage was committed.
- *Larger, and the real generalisation:* a script-callable "call me back in N
  ticks". `EventSystem::add_custom` takes a C function pointer, so a script
  callback needs a dispatch shim — exactly the shape `dispatch_on_effects()`
  already uses to call `on_effects` in smalls, and what
  `EffectSystem::apply_to()` now uses to schedule effect expiry. Worth copying
  that pattern rather than inventing one.

The second is what makes pacing genuinely script-owned rather than
script-advised, and it is the piece a turn-based mode will want anyway, since
"grant this actor its turn" is a scheduling decision rather than a cooldown.
The shape should stay a returned **next-allowed-tick**, not a registered
callback, for the reason above. Not built yet: nothing consumes it, and a
scheduling mode with no consumer is the registered-and-inert pattern this
cluster exists to eliminate.

## Attack-loop benchmarks, and one unexplained symptom

`BM_combat_resolve_attack_cooldown_ticks` and `BM_combat_resolve_and_commit` are
registered in `benchmark_profiles.json` as `cpp`/`combat`, hard in `bench-pr`
(6% threshold), so pacing, commit and scheduler changes show up as regressions.
First numbers on this machine: the pacing query **~7.4 µs**, resolve-plus-commit
**~110-130 µs**. The pacing query is worth noting — the scheduler calls it
between every attack, and it runs a smalls VM call plus a full
attacks-per-round recomputation.

Note benchmarks only run from a directory holding both `test_data` and the
binary's `stdlib`; CI runs them from the install tree. Running from
`build/benchmarks` fails to find fixtures, and running from `build/tests` throws
`multiple directories provide selected package 'nwn1'`.

**Resolved 2026-11-21, and it was not a scheduler bug.** The third benchmark
driving the full `start_auto_attack` cycle stopped partway through a run because
the target was being **killed by Devastating Critical**, which is save-or-die
and therefore ignores hit points entirely: the target was pinned to a million of
them and died in two attacks anyway. The scheduler was behaving correctly --
`auto_attack_event_callback()` stops the sequence when the target is dead.

My reasoning for ruling death out was itself the bug. I argued it could not be
death because `BM_combat_resolve_and_commit` sustained thousands of iterations
against the same pinned target. It sustained them *because it never checks
whether the target is alive* -- it resolved and committed attacks against a
corpse for nearly its entire run. That benchmark was registered and hard-gated
in `bench-pr` while measuring something it did not claim to measure.

Fixed by making the attacker `dexweapfin`, which has no save-or-die feat and
does ordinary damage (~42 per attack), and by adding an explicit liveness check
to both benchmarks so a dead target fails loudly instead of quietly producing a
number. `BM_combat_auto_attack_cycle` is now registered too.

The same flaw had made `Nwn1ScriptsCanScheduleAttacks` flaky rather than wrong:
with drorry attacking, the sequence ended whenever an early attack happened to
crit, and passed whenever it did not. Same fix.

Current numbers on this machine: pacing query **~6.9 µs**, resolve-plus-commit
**~126 µs**, full scheduled cycle **~122 µs**. The cycle matching
resolve-plus-commit is the useful part -- event dispatch and rescheduling are
negligible next to resolving an attack, so the attack itself is where any
optimisation has to go.

Two lessons worth keeping:

- A benchmark that cannot fail is a benchmark that can lie. Both of these now
  assert their own preconditions.
- Save-or-die cannot be defended against with hit points, so anything that
  needs a durable target in a loop has to disable the feat or pick a creature
  without it.
