# Ability use pipeline: spells, feats, and truthful telegraphs

**Spell targeting in F9, Direct and Play.** Use **F1** on a wolf,
**F2** or **F4** on an ally or yourself and **F3** on the ground between wolves.
See the [playtest guide](../tools/client/docs/playtests.md#playing-the-missing-patrol)
for setup.

## Watch playtest (2026-12-31)

The Missing Patrol grants three prepared casts of Magic Missile and two
of Cure Light Wounds, plus six training casts of Fireball and three of
Mage Armor. Item bindings keep their slots. The spells occupy the first
free slots in that order.
The NWN1 profile provides shortcuts through `quickbar_abilities`
and controls eligibility, damage, healing and prepared slots. F9, Direct
and Play submit `use_ability`. Hostile spells affect enemies. Friendly
shortcuts select allies or the caster. F9 copies authored creatures on
first use and discards the copies on exit.

The client asks the profile for `quickbar_icon(domain, ability)` when the
list changes. NWN1 reads `IconResRef` from the active `spells.2da`. The
quickbar keeps the spell name as a fallback if the TGA can't load.

### Fireball

The [ground targeting notes](fireball-ground-targeting.md) cover the
shared floor and wall checks. Fireball keeps its selected point during
approach, casting and flight. The Watch grants six level 3 spell slots
for this exercise so the recruit can remain a level 3 wizard.

Row 58 conjures for 90 ticks and casts for 60. The projectile takes 34 ticks
at 10 m. Release schedules one callback. At arrival, the profile rolls
3d6 once and checks living enemies within 5 m for cover, immunity, spell
resistance, Reflex saves, evasion and fire protection. Each hit reports
the HP actually lost. The blast plays once even if the enemies have moved.

Fireball supplies a conjure model and no separate cast model. For that
combination on projectile spells the profile carries the same attachment
through both gestures. The client keeps the original particle clock
running through the release pose. A distinct cast model still replaces
the conjure effect.

Run `ClientGfxResources.WatchFireball` with `ROLLNW_CAPTURE_CAST=1` for
synchronized front, back and side captures under `tmp/gameplay/`. In the
10 m replay check frames 89–91 for continuity, 149–151 for handoff and
183–185 for impact. Each camera observes the same tick.

### Cure Light Wounds

The recruit's cleric level grants a 1d8 + 1 heal. The roll uses the same
caster level cap as a potion, five per die. Row 32 uses a 2.5 m touch
range and a 150-tick cast. The profile rechecks range, area, faction and
health at release. A living ally or the caster can receive the heal. A
miss, interruption or full-health target keeps the prepared spell.

The scout's spawn script removes 10 HP once. F9 runs the spawn event on
the detached copy when it first becomes a spell target. A successful heal
plays visual 69 and its impact sound at the recipient without a projectile.
The server sends the target's updated pose. The client logs the gain for
the caster and recipient. A profile returning `ability_status_full_health`
requests a full-health log message.

### Magic Missile release and impact

1. The [profile](../lib/nw/smalls/scripts/nwn1/ability.smalls) reads cast
   timing and `HasProjectile` from the active `spells.2da`. For row 107 the
   recruit conjures for 1500 ms and casts for 1000 ms. Interrupting before
   release keeps the slot.
2. At release (tick 150), the profile checks immunity and resistance
   once per target. The handler returns a volley with the missile count,
   spacing, visual IDs and dice for a single hit. The recruit fires two
   missiles. Higher caster levels grant up to five.
3. The first missile launches at release. Each subsequent missile launches
   six ticks (0.1 seconds) later. The profile spends one prepared cast.
   The caster can move immediately. Both launches and impacts use
   [deadlines relative to release](smalls-delayed-commands.md).
4. Each arrival checks the target handle, area and life state. A hit rolls
   1d4 + 1 and reports the actual HP lost. A resisted shot plays a flash
   and deals no damage. If the first hit kills the wolf, the second callback
   skips the corpse. Removing or transferring a target also skips the hit.

A cast of N projectiles queues N impacts and N − 1 later launches. The
level 3 recruit uses three queue entries. They share one volley and a flag
that becomes true only after the last callback is accepted. If the queue
fills partway through, the remaining callbacks do nothing and the caster
keeps the slot. Stopping the simulation discards all pending callbacks.

The server drains up to 4,096 hit reports per tick before the death checks
and hooks. The [Watch replays](../tests/rollnw_client_live_play.cpp) check
each deadline, cancellation, queue exhaustion, movement, HP, inventory,
detached F9 targets and particle cleanup.

### Client messages

An owner inventory snapshot can set RNIV bit `0x40`. After any stack limits
and before equipment visibility, it carries a count (u8, 1–36) and that many
rows. Each row holds domain (u8, 0–3), ability (u32, up to INT32_MAX),
source plus one (u32, 0–65536), uses (u16), hostile (boolean) and name
(u32 length and 1–64 bytes). With bit `0x20`, each name is followed by
the ground radius (f32, 0–100 m). Zero or an absent field means creature
targeting. Empty lists omit this section. The client rejects malformed
snapshots. The server takes the radius from the profile when casting.

| Area event | When | Payload |
| --- | --- | --- |
| 7, `vitals_changed` | Direct healing or DM adjustment | Current HP, maximum HP and HP restored in `value0..2`. DM adjustments report zero restored. |
| 21, `ability_damage` | HP lost | Caster, target, hit position, actual HP lost and lethal flag |
| 22, `visual_effect` | Script calls `play_visual` or `play_visual_at` | Source, target, point, visual ID in `value0`, flight ticks in `value1`, zero in `value2` |

For a creature target the point is the origin. For an area target the
point is the destination. A traveling shot starts at the caster. An
instant effect uses the area as both handles.

RNSP v5 adds 13 bytes per casting actor after its scale. Domain (u8, 0–3),
ability ID (nonnegative i32), elapsed ticks and duration (both u32) let an
observer join partway through a cast. Elapsed ticks must precede release
and cannot exceed the frame tick.

RNSP v6 retains the casting rows and appends the visible set of active
effect visuals after actor removals. Each pair is a creature handle and
a profile visual ID. RNSP v7 adds a private list of the controlled
character's timed spells and the percentage remaining. An older frame
clears any list it omits. Use matching server and client builds.

### Spell animation and sound for the Watch

The profile maps `game_magic` to the installed magic pointer. F9, Direct
and Play use the same [casting recipe](../lib/nw/smalls/scripts/nwn1/spells.smalls).
The client caches it once per spell in a scene. Missing gestures or clips
fall back to the rig's configured animations.

| Stage | Values in `spells.2da` | Animation clips in the same order |
| --- | --- | --- |
| `ConjAnim` | hand, head | `conjure1`, `conjure2` |
| `CastAnim` | out, up, area, self | `castout`, `castup`, `castarea`, `castself` |
| `CastAnim` | touch or point | `castpoint` |

The conjuring gesture selects `handconjure` or `headconjure`. If the
matching visual is missing, the other column can supply the model for
that socket. At release, `CastHandVisual` takes precedence over
`CastHeadVisual`. The animation and particles share the current stage time.
Live play uses the release clock for the gesture. Only the position needs
the 75 ms interpolation delay during casting.
The Watch recruit's projectile clips last 1.0 and 0.5 seconds. Sampling
them over the 1.5 and 1.0 second stages keeps them moving until release. The cast
motion's profile delay sets a 0.2 second blend from the last conjure pose
and back into locomotion after release. Movement can resume immediately.
Magic Missile uses the hand and outward gestures. The hand anchors both
the emitter and its particle attraction point.
The conjure model also casts a blue light when area lights are enabled.
Only frames with spell lights combine those lights with the visible area
lights for Forward+ rendering. The area light cache stays unchanged.
Interruption clears the hand effect and its light. By default they also
end at release.

Mage Armor uses 90 ticks of conjuring and 30 ticks of the self gesture.
On success, protection and the rings start together. The caster holds
the last pose for one more second unless movement or a new action takes
priority. A light with keyed colors follows its model's animation clock
through the gesture and hold. Invalid tracks use the static light color.

The profile's `cast_recipe` can supply three extra floats. The original
11-field recipe keeps the defaults. The client rejects nonfinite or
out-of-range values and falls back to the rig's default animation.

| Field | Range | Default | Meaning |
| --- | --- | --- | --- |
| `follow_through` | 0–10 | 0 | Seconds to hold the pose and hand effect after impact |
| `hand_size` | 0–16 | 1 | Multiplier for the hand model's sprite sizes |
| `light_scale` | 0–16 | 1 | Multiplier for the hand light's intensity |

The client plays `ConjSoundVFX`, the rig's `ConjSoundMale` or
`ConjSoundFemale` and `CastSound` from `spells.2da`. Sound also plays
for stages without a visual. Interruption and release stop only
that caster's phase audio. Each bolt plays its own `SoundDuration` from
`visualeffects.2da` for up to its flight time. Each hit plays `SoundImpact`.
The SDL client mixes up to 12 simultaneous spell sounds and skips missing
WAV files or excess cues. These sounds use the local resource stack.

[Smalls scripts](../lib/nw/smalls/docs/index.md#play-a-visual-once) can
request a one-shot visual independently of damage. The world buffers up to
4,096 cues. Each contains a source, a creature or area target, two positions,
a nonnegative profile ID and 0–65,535 flight ticks. Zero plays at the target. The server
routes events to the target's area. F9 maps detached creatures back to
visible models and passes the same cues to the client renderer.

The [profile](../lib/nw/smalls/scripts/nwn1/visual_effects.smalls) resolves
local art on first use in a scene. The client caches compiled emitters for
each resolved visual and reuses completed particle systems. Each active
projectile follows a target socket or flies to a fixed point and retains
its own clock and trail. Magic Missile starts with one sprite at the
launch socket. Fireball holds the flame at the hand on the release frame
until its projectile starts emitting on the first flight tick. Distance
trails start only after the projectile moves.
Missing models or sockets fall back to skipping the art or using the
creature's position. Presentation is limited to 256 concurrent systems per
scene. Overflow drops visuals without changing any hits.

Some emitters release particles by distance traveled. The two in
`vim_heal01` orbit a stationary target. For animated effects with these
emitters, the client samples model-space positions at 60 Hz once per
recipe, including parent motion. Each frame interpolates two adjacent
samples. Clips with missing joints, invalid positions or more than 4,096
positions use static attachments.

| Visual | Source in the active module | Playback |
| --- | --- | --- |
| 1000058, Fireball | `spells.2da` → `ProjModel` and `ProjSound` | From the hand to a fixed point with `spr_fireball` |
| 22, explosion | `Imp_Root_M_Node` → `vff_explfire` | At the selected point with `sff_explfire` |
| 69, heal | `Imp_Impact_Node` → `vim_heal01` | Healing burst and `sim_heal01` at the target |
| 181, missile | `visualeffects.2da` → `progfx.2da` row 900 → `vpr_magmisl` | From `handconjure` to `torso_g` |
| 76, hit | `Imp_Impact_Node` → `vim_magblue` | Blue burst at the target |
| 250, resisted | `Imp_HeadCon_Node` → `vim_cntresist` | Flash at the target's head |
| 42, AC bonus | `Imp_Root_M_Node` → `vim_bonac` | Rings around the recipient with `sim_bonac` |
| 206, positive cessation | `Imp_HeadCon_Node` → `vce_positive` | At the recipient's head with `sce_positive` from `SoundCessastion` |

[Mage Armor](persistent-effects.md#linking-effects-in-smalls) plays its
impact separately and links the ending cue to four typed bonuses. Recasting refreshes
the protection without firing an ending cue. The buff stays visually quiet
between events. Effects with ongoing art can still supply a visual ID.
Beams, mesh effects and projectile lights remain open.

For a frame-by-frame check, run `ClientGfxResources.WatchMagicMissile`
with `ROLLNW_CAPTURE_CAST=1` from the test directory. It writes three
synchronized views to `tmp/gameplay/missile-<view>-<frame>.png` at 60 Hz.
Check the launch frames 150 and 156 from the front, side and rear.

The [mudl preview](../tests/test_data/user/development/spell_corpus.json#L59)
and gameplay share the [burst trajectory](../lib/nw/render/projectile_motion.hpp).
To see one bolt at 10 m, run `mudl spell-preview-live 107 missile.png --frame 140`.
The corpus frame 40 shows the conjure stage.

`progfx.2da` row 900 selects path 4 (burst up) and `Param5 = log`. The
[mudl estimator](../tools/mudl/mudl_commands.cpp#L576) uses straight-line
distance in metres to choose the speed. For this path, `d = max(distance, 0.1)`
and `v = max(3 ln(d) + 2, 0.1)` m/s. Flight takes `d / v` seconds, rounded
to milliseconds, subject to the model animation minimum. The 10 m export
includes 1123 ms of flight. Its full 5191 ms loop includes effect tails.

The Watch uses this speed curve from one metre out. At shorter ranges it
keeps the one-metre speed of 2 m/s to avoid a five-second flight at 0.5 m.
Flight rounds up to a whole tick at 60 Hz, with a one-tick minimum.
At 10 m that gives 68 ticks of flight and hits at ticks 218 and 224.

## Completion evidence (2026-12-03)

- **Step 1 (Pipeline, self/single-target, pure handlers)**: Implemented in `lib/nw/gameplay/actions.{hpp,cpp}` (`ActionKind::use_ability`, `ActionPhase::casting`) and `lib/nw/smalls/scripts/nwn1/ability.smalls` (`AbilityUse`, `AbilityUseResult`, `register_handler`, `resolve_use`). Handlers remain pure (explicit context struct, no ambient globals; pipeline commits effects and spends slots).
- **Step 2 (Spell Resistance & Spell Immunity inside pipeline)**:
  - `mod_type_spell_resistance` and `mod_type_spell_immunity` are now dispatched in `ability.smalls` (`get_spell_resistance`, `resolve_spell_resistance`, `is_spell_immune`) and registered in `modifier._dispatched_modifier_types()`.
  - Sources wired: `effect_type_spell_resistance` (917), `effect_type_spell_immunity` (918), `effect_type_spell_level_immunity` (919), Monk Diamond Soul (`10 + monk_level` at Monk >= 13 via `mod_type_spell_resistance`), and `Spell Penetration` (+2, feat 36) / `Greater` (+4, feat 401) / `Epic` (+6, feat 618) superseding progression.
- **Step 3 & Step 4 (Two-phase cast snapshot + impact-time spatial AoE + casting-in-combat)**:
  - Cast start (`snapshot_ability_use`) gates availability and Silence (bypassed by Silent Spell), triggers either defensive casting (`action_ability_flag_defensive`, DC `15 + spell_level`, `-4` within `4.0m` of enemy cancelled by Combat Casting feat 7) or non-defensive casting AoO (`provoke_aoo_casting`, skipped by Improved Combat Casting feat 696), and snapshots `caster_level`, `effective_level`, and `save_dc` onto `ActorActionState`.
  - During `ActionPhase::casting`, mid-cast HP loss triggers a Concentration check (`DC = 10 + dmg + spell_level`) and interrupts on failure without consuming a slot.
  - Impact (`execute_ability_impact`) checks `armor.2da` + shield arcane spell failure (bypassed by Still Spell), populates `AbilityUse.affected` at impact via `AreaSpatialIndex` (`core.area.creatures_within`), filters hostile spell targets through immunity and SR before invoking pure handlers, stamps `creator`/`spell_id` on applied effects, and marks combat acted-yet state.
- **Verified tests**: `Nwn1AbilityPipeline.*`, `Nwn1CombatSubsystems.AbilityPipelineSnapshotImpactSrImmunityAndCastingInCombat`, `Nwn1CombatSubsystems.SchoolAwareSavingThrowsAndArmorArcaneSpellFailure`, `Nwn1CombatSubsystems.SyntheticArmor2daArcaneSpellFailureAndStillSpellBypass`, and `SimLoopback.TwoPeersMovePickupEquipDoorAttackAndCastAbilities`.

## Remaining work for ground targeting

- Check cover on modules with missing or mismatched client walkmeshes.
- Check stacked floors and steep ramps beyond the Watch encounter.

---

<details>
<summary>Original design from November 23, 2026, before runtime casting shipped</summary>

This Tier 1 plan covered using an ability. The
[spellbook storage cutover](closed/server-spellbook-storage-cutover.md)
covered storage, slot authoring and legacy conversion. The design questions
below reflect the state of the project at the time.

## Frame and actual boundaries

There is no runtime casting today. Everything around it exists: spell data
lookups, the full spellbook store, slot accounting, metamagic, saving throws,
effects, and the modifier framework. What is missing is the verb — nothing
validates a use, spends a slot, resolves it against targets, and applies the
result.

In scope: a profile-agnostic "use ability" action in core, a dispatch registry
in the nwn1 profile, and the contract between them. Out of scope: implementing
individual spells, concentration/interruption rules, and the spatial query that
area resolution needs (own tier, see below).

Plan B if the action layer proves the wrong host: the same profile contract can
be driven from a server intent without the tick state machine, at the cost of
losing cast timing. The contract below is deliberately independent of who calls
it.

## Patterns and conventions found

- `nw::ObjectAbilityLoadoutEntry` (`objects/ObjectComponentSystem.hpp:199`) is
  already profile-agnostic: `source / tier / slot / ability / modifier / flags`.
  The nwn1 profile reads those as `class_id / spell_level / slot / spell_id /
  metamagic`. Core stores and validates abilities without knowing what a spell
  is. **This is the "use ability of <type>, type defined by the profile" shape
  already built — it needs a verb, not new storage.**
- `gameplay/actions.hpp` is a 60 Hz tick state machine over `ActionKind` /
  `ActionPhase` / `ActorActionState`, carrying `target` and `destination`
  per row, and already has `ActionStatus::profile_failed`. It is the natural
  host for cast time, interruption and recovery.
- `profiles/nwn1/scriptbridge.hpp` is the core-to-profile seam:
  `call_nwn1_module_{int,bool,void,value}(module, fn, args)`, resolve-by-name.
- `nwn1/on_hit.smalls` is the existing dispatch pattern: a handler array keyed
  on type/subtype, a `payload: fn(...)` taking **every input as an argument**,
  and partial results merged by the caller. It is already the shape this plan
  wants; ability dispatch should look like it rather than invent a second idiom.
- Already implemented and reusable, not to be rewritten: `get_spell_dc`
  (`creature.smalls:2128`, including all three Spell Focus tiers via master
  feats), `get_caster_level` (`:2144`), `get_available_spell_uses` (`:2182`),
  `effective_spell_level` (`:2206`), `remove_memorized_spell` (`:2557`),
  `saving_throws.resolve_saving_throw` (`:91`), and the native
  `core.object.apply_effect`.
- `Const.mod_type_spell_resistance` (17) and `mod_type_spell_immunity` (16) are
  declared and consumed by nothing. This matters: in this codebase declared
  rules stay dead until a consumer exists — Spell Focus sat registered in
  `init.smalls` doing nothing until `get_spell_dc` read it. Spell resistance
  should land *in* this pipeline, not before it, or it becomes a second dead
  declaration with no way to exercise it.

## Architecture decision

### The context is passed, never ambient

A handler is a pure function of an explicit context struct. There is no
`GetSpellDC()`, no `GetSpellTargetObject()`, no `GetSpellCastItem()` — if a
handler needs a value, it is a field on the input.

This is a deliberate rejection of the NWScript model, for three reasons: hidden
per-invocation globals make handlers untestable without a live world; they make
behaviour order-dependent on an invisible stack; and they force every new input
to become another global accessor. A struct makes the full input surface of an
ability visible in one place and lets handlers be unit-tested as data in, data
out.

### Handlers describe, the pipeline applies

Handlers return effects and presentation requests; they do not call
`apply_effect` or spend slots themselves. The pipeline owns application. This
keeps interruption uniform (nothing to unwind), keeps handlers side-effect
free, and means a dry run — "what would this do?" — costs nothing extra, which
the toolset wants for preview.

### Two phases: cast snapshot, impact resolution

Caster-derived values are snapshotted **at cast**; the affected set is resolved
**at impact**. These are different ticks for anything with travel or delay, and
conflating them is wrong in both directions: the caster can be buffed, drained
or killed between the two, and targets move.

- Cast snapshot: `caster_level`, `save_dc`, `effective_level`, `source`,
  `tier`, `modifier`. Fixed at the moment of casting, per tabletop semantics.
- Impact resolution: the affected object set, and the per-target saving throws
  and resistance checks that follow from it.

For instantaneous self and single-target abilities both phases collapse into
one tick, which is why those can ship before the spatial query exists.

## Component design and data flow

```
ActionKind::use_ability                          core C++, actions.cpp
   │ requested → casting → impact → recovering
   │ owns timing, interruption, the loadout row, durable admission
   │ knows nothing about spells
   ├─ can_use(owner, row, target)        ─┐
   ├─ snapshot(owner, row)                ├─ scriptbridge, resolve-by-name
   └─ resolve_impact(snapshot, targets)  ─┘
                                                  nwn1/ability.smalls   (new)
                                                   │ builds context
                                                   │ dispatches on (domain, ability)
                                                   ▼
                                      handler: fn(AbilityUse): AbilityUseResult
```

Profile types, following `on_hit.smalls`:

```smalls
[[value_type]]
type AbilityUse {
    domain: int; ability: int;        // profile-defined meaning
    source: int; tier: int; modifier: int;
    caster: Creature;
    target: object;                   // invalid for point/area
    has_point: bool;
    point_x: float; point_y: float; point_z: float;
    affected: array!(object);         // filled by the pipeline at impact
    caster_level: int;                // cast-time snapshot
    effective_level: int;
    save_dc: int;
    is_hostile: bool;
};

[[value_type]]
type AbilityUseResult {
    handled: bool;
    consume_use: bool;                     // pipeline spends the slot
    effects: array!(EffectApplication);    // { target, effect }
    vfx: array!(VfxRequest);
};

type AbilityHandler {
    tag: string; domain: int; ability: int;   // ability -1 = any in domain
    payload: fn(AbilityUse): AbilityUseResult;
};

fn register_handler(tag, domain, ability, payload);
fn resolve_use(use: AbilityUse): AbilityUseResult;
```

`domain` is an opaque `int32_t` to core, exactly as `source`/`tier` already
are. Core never learns that 0 means spell.

## Targeting and the spatial query boundary

Target collection, not casting, is what the missing spatial query blocks:

| Mode | Target set known from | Blocked |
| --- | --- | --- |
| self | the actor | no |
| single target | `ActorActionRequest.target` | no |
| point / ground | must be discovered **at impact** | yes |
| area around caster or target | must be discovered **at impact** | yes |

Point targeting is *not* unblocked by the point arriving in `destination`. The
point is only an origin; resolving the ability still means asking what is near
it at the moment of impact. Anything whose effect reaches objects it was not
handed must query.

No spatial query exists anywhere today. The `radius` fields in `nw/nav` are
navmesh agent-erosion classes, and the `area_objects` collections in the
renderer and workspace graphs are scene and authoring lists, not a gameplay
index. Positions exist (`ObjectSpatialState`, `location()`); the index and the
area-scoped iteration do not.

That query is its own tier and its own design: a broadphase structure, area
scoping, invalidation as objects move, and — separately — line-of-sight and
wall clipping, which is nav/geometry work rather than indexing. Do not design
the area context here. Adding `affected: array!(object)` later, populated by the
pipeline, costs nothing: handlers that iterate a target list do not care how it
was filled.

## Telegraphs and indicators

Area abilities need the player to see what they are about to hit. The bar to
clear is NWN:EE's area indicators, which are extruded translucent primitives
drawn over the scene: they float rather than meeting the floor, pass straight
through walls and furniture so the drawn region implies reach the spell does not
have, z-fight and obscure what is underneath, become unreadable where two
shapes overlap, and — the real failure — communicate a *shape* while never
showing *which creatures are actually affected*, which is the only thing the
player needs to decide.

The architectural requirement that prevents this class of problem:

**One shape definition drives both the telegraph and the impact query.** The
ability's shape (kind, dimensions, origin, orientation) is authored once in the
profile, sent to the client for preview, and consumed by the server to collect
targets. If the preview geometry and the resolution geometry are separate code
paths they will diverge, and an indicator that lies is worse than none.

Consequences for the renderer, to be designed with the spatial query rather
than now:

- Project the region onto the ground as a decal that conforms to the floor,
  rather than intersecting an extruded mesh with the world.
- Clip the drawn region by the same walkmesh and line-of-sight the resolution
  uses, so what is drawn is what is hit.
- Highlight the affected creatures, not only the region. That is the decision
  information; the shape is context for it.
- Keep edges soft and fills light enough to read the scene underneath, and
  make overlapping telegraphs legible.

The toolset wants the same preview for authoring, so the indicator is not a
play-mode-only concern.

## Implementation map and build order

1. **Pipeline, self and single-target only.** `ActionKind::use_ability` plus
   phases; `nwn1/ability.smalls` with the types, registry and `resolve_use`;
   two scriptbridge entry points; stub handlers proving dispatch end to end.
   Everything it needs already exists.
2. **Spell resistance and immunity, inside the pipeline.** Gives
   `mod_type_spell_resistance` its first consumer, and places the check once
   rather than in every handler. Requires choosing where a creature's SR comes
   from — no racial, effect or item-property source exists yet.
3. **Spatial query.** Own design, own tier. Blocks everything below.
4. **Point and area targeting**, and the telegraph that shares their shape
   definition.

## Cost and simplification

Genuinely new code is three things: one `ActionKind` and its phases, one smalls
module, two bridge entry points. Everything else — DC, caster level, slot
accounting, metamagic, saves, effects, modifiers — is reused as-is. If this
plan grows a fourth new subsystem, it has drifted.

## Open decisions

- **Who spends the use.** Recommend the pipeline, on `consume_use`, so an
  interrupted cast needs no per-handler unwind.
- **Where spell resistance sits.** Recommend the pipeline before dispatch.
- **Where a creature's SR comes from** — racial, effect, item property. None
  exist; one must be built with step 2.
- **Whether `domain` is an enum in the profile or a bare int everywhere.**
  Core must stay opaque either way.

## What this plan deliberately does not do

- It does not implement any individual spell. The first handlers exist to prove
  dispatch, not to be content.
- It does not design the spatial query or the area context. Guessing at that
  interface before the query exists would bake the guess into the context
  struct.
- It does not touch spellbook storage, slot authoring, or legacy conversion.

</details>
