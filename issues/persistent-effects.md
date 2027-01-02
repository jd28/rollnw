# Persistent effects in the Watch

## Patterns & Conventions Found

Before this change the Watch prepared three missiles, two cures and six
training Fireballs. Spell 102 in the installed spells table uses touch range, 1500 ms conjuring and a
1000 ms self gesture. The profile owns ally checks, spell slots and the two
armor class calculations. The kernel schedules removal at 60 ticks per second.
The server advances that queue. Detached F9 previews previously advanced
only the simulation clock. The client already resolves one-shot visuals locally.

## Architecture Decision

Apply four typed AC bonuses and a removal cue as a linked group. Recast,
expiry and dispel act on the whole group. An effect can also carry a
profile visual ID. Send the current attachments with pose frames so
stationary actors, late arrivals and packet loss need no replay log. A missing
resource suppresses only its art. Keep impact sound on the one-shot path.

ASSUMPTION: Six seconds per caster level makes expiry observable in the Watch.
This is a playtest duration. Start with three additional training casts on F4.

## Component Design

The simulation owns applied effects. A visual ID of -1 means absent. Only
unapplied effects accept a new ID. Project visible creatures' effect arrays
to unique (actor, nonnegative visual ID) pairs, self first. Limit each frame
to 256 pairs and omit excess art in encounter order. The client's last
accepted frame owns the complete set until replacement or teardown.

## Implementation Map

- `rules/effects` and `core.object` apply and remove linked effects.
  `core.effects` provides group membership and optional ongoing visuals.
- `server/sim_runtime` and `sim_protocol` publish the set. F9 reads the
  same projection from preview copies and maps them to authored models.
- `live_session`, `live_play_runtime` and `viewer/preview_scene` reconcile
  attached local particles against current actor transforms.
- `nwn1/ability`, `effects`, `on_hit` and `profile` own the spell, cue,
  dispel policy and shortcut. Both AC queries use ordinary modifiers.

## Linking effects in Smalls

Build an array of fresh effects, then call `core.object.apply_linked_effects`.
Give the first member the duration, creator, spell ID and category. Each
member keeps its own type, subtype, values and optional tick interval.
The engine applies the entire array or leaves it with the caller.

```smalls
import core.array as A;
import core.effects as E;
import core.object as O;
import nwn1.constants as C;
import nwn1.effects as Fx;
import nwn1.visual_effects as Vfx;

fn protect(target: object): bool {
    var group: array!(E.Effect) = {};
    A.push(group, Fx.armor_class_modifier(C.ac_deflection, 1));
    A.push(group, Fx.visual_on_remove(Vfx.cease_positive));
    E.set_duration(group[0], 12.0);
    return O.apply_linked_effects(target, group);
}
```

Use `push_linked_effects` in an ability handler so the pipeline stamps
the caster and spell before application. The profile can request a refresh
and an impact visual. A successful refresh installs the replacement before
removing the previous group. The ending cue plays only when the spell is
gone. When counting dispel attempts, skip `core.effects.is_link_child(e)`.
Removing any member through Smalls invalidates all handles in that group.

## Data Flow

RNSP v6 appends a u16 count and (u64 handle, i32 ID) pairs after removals.
Reject malformed, duplicate or oversized lists. Versions 1–5 imply an empty
set. At each publication the server looks up visible actors by generation
and scans their contiguous effect handles. The lookup is needed because
the pose array does not own effects. Unbuffed actors emit no rows. Each
nonempty snapshot adds 2 header bytes and 12 per pair. A frame that would
otherwise use v1 also adds 12 scale bytes per published actor. Client work
is bounded by the active pairs and scene particles. Reuse compiled art
across frames.

RNSP v7 permits an empty attachment set and adds one u8 count followed
by up to 32 pairs of i32 spell ID and u8 percent remaining. The owner
receives the full list, including spells an ally applied. Versions 1–6
clear it. With one timed spell and no attachments the two lists add
eight bytes to a v5 frame. F9 reads the same projection locally.
The HUD uses the profile's `active_spell_icon` hook even for spells the
character cannot cast. NWN1 shares the quickbar art. Size, colors and
placement live in `tools/client/ui/preview_inventory.rml`.

The Linux 64-moving-actor test without buffs measured 2,856 bytes per
frame before and after the HUD change. Collect and encode took 7.38 µs
per frame in the earlier ring test and 7.25–7.60 µs in two HUD runs.
These observations do not establish a timing trend. With one countdown,
the same frame encodes to 3,632 bytes, including the v2 scale fields.
Timing with many concurrent buffs remains unmeasured.

## Build Sequence

### NWN1 visual check (Tier 1)

1. Compare the installed NWN1 spell's two cues with Watch playback on Linux.
   The stock spell selects rows 42 and 206. Row 13 belongs to Premonition.
   ASSUMPTION: The positive cessation animation plays once on final removal.
   An original game capture could correct its timing.
2. Row 42 has two distance-driven emitters at the root. Row 206 has three
   at the head. Read the module's table and animation data once per scene.
   Missing art or sound drops that part of the cue. Neither affects AC.
3. Use the existing removal batch in Smalls. Only the removal cue needs
   script dispatch. Check for a replacement of the same spell before playing
   the ending cue. The normal active frame adds no visual pair.
4. Reuse one-shot delivery in F9 and live. Check the same emitter paths
   in mudl and the client. The standalone preview currently emits zero
   AC particles because it keeps moving nodes fixed. Share the existing
   bounded samples (at most 4096 positions per clip) instead of adding
   another animation evaluator. Fall back to static nodes for invalid clips.
5. Check cast, quiet interval, refresh, dispel and expiry with real assets.
   Missing particles, a cue on refresh or a missed ending fails the check.
   Exercise looping attachments separately in tests.

### Initial implementation

Wire projection and expiry first, then rules and the Watch, then playback
and end-to-end tests. Verify typed stacking, recast across the old deadline,
removal, stale and late frames, F9 isolation and moving particles. A stale
bonus or lingering attachment fails the playtest.

## Verification

- `Nwn1AbilityPipeline.ArmorUsesTypedBonusesAndDispelsAsOne` compares
  both AC paths against +3 bonuses of each type. Only dodge stacks.
- `GameplayNarrative.WatchPreviewMageArmorRefreshesAndExpiresInIsolation`
  recasts on the copied scout, advances past the first deadline and checks
  that the authored scout and editor event queue are unchanged. A self
  cast checks the full, half and expired countdowns on the preview clock.
- `ClientGfxResources.QuickbarDisplaysInstalledSpellIcon` captures the
  installed art in `tmp/quickbar-spell.png`. It checks remaining width,
  the ending color class, pause, refresh, auto-hide and multiple icons
  with shortcuts disabled.
- `GameplayNarrative.WatchMageArmor` and `WatchDirectMageArmor` check
  self and ally casting, prepared uses, a fresh baseline, the profile
  dispel roll and a return to the original AC.
- `SimReplication.StationaryAttachmentsReachLatePeersAndLeaveWithTheActor`
  exercises two peers, duplicate sources, visibility and empty snapshots.
  Under packet loss, the next delivered pose replaces the entire list.
  Keep periodic keyframes enabled for stationary peers.
- `ClientGfxResources.WatchMageArmor` checks the root and head anchors,
  all five emitters across the two cues, and one sound per cue. Compare
  `tmp/gameplay/armor.png`, `armor-active.png` and `armor-end.png` in
  the test directory. A separate test input exercises a moving attachment.
- `mudl particle-preview-frames vim_bonac /tmp/armor --duration 1.5 --fps 10 --view top --metadata`
  checks the same sampled paths independently of the cast. Each emitter
  moves over four metres before its earliest particles expire. Use the
  sampled distance times peak rate as a capacity floor before compilation.
  The existing per-emitter and per-effect limits still apply. With the
  installed NWN1 data the two emitters each had 49 live particles at
  0.9 s. The old preview held both nodes still and produced zero. With
  motion alone the four-metre estimate capped each at 41. The three
  ending emitters had 8, 8 and 5 particles at 0.2 s.

## Ring rendering check (Tier 1)

1. Reproduce the flattened sides in the Watch with the Linux Vulkan
   client. Keep the installed motion, size and duration. If the frames
   show only camera foreshortening, keep the geometry and report it.
2. The impact has two moving point emitters. At 0.9 s each has 49
   stationary sprites. Their centres follow a horizontal circle of radius
   1.13 m at height 1.11 m. The 0.5 m sprite contains three horizontal
   strokes. Both emitters spawn ten per metre until the final taper.
   `particle_system.cpp:196` returns zero direction for these births.
   `particle_renderer.cpp:613` then leaves every stroke screen horizontal.
3. The first pass assumed the strokes followed the emitter path at
   birth. The reference check below supersedes that assumption.
4. Test a tangent from the emitter step in the existing direction array.
   Keep the common camera-facing sprites and moving projectiles on their
   current paths. Retain camera axes for degenerate directions. Reuse
   `particle_render.cpp:110` for axes and the cast capture harness in
   `rollnw_client_live_play.cpp:3275` for evidence.
5. Read one motion vector per spawn batch, write directions in spawn
   order and read them by render index on the CPU. No additional particle
   storage, sorting, GPU pass, name filters or changes to the spell.
6. Compare low, oblique and overhead frames through formation and fade.
   Reject a change that collapses the rings at a turn, leaves screen-space
   dashes, changes the orbit or alters moving spell particles. Exercise the
   same path with synthetic inputs in the particle tests.

The 10°, 25°, default follow and 85° captures use the same Watch cast
with `ROLLNW_CAPTURE_CAST=1`. Locking every stroke upright made the high
view faint. Projecting the whole stroke onto the screen pinched the inner
ring at shallow angles. The first pass used the birth tangent as the
stroke direction. In 37 sampled emitters, two qualify. The other
35 keep their existing orientation. The Watch test checks the radius and
tangent. The particle test mixes stationary and moving births in one turn.

### Reference recording correction (Tier 1)

1. The supplied 901 × 969 WebM shows opposing arcs at 7.36 s, three
   rows of radial strokes at 8.20 s and a fading left arc at 8.68 s.
   Our previous 37° view shows three continuous hoops.
2. ASSUMPTION: The birth tangent is the sprite plane normal and world
   up separates the strokes — affects the tilt of oblique sprites.
   Only one reference angle is available.
3. For the same stationary distance emitters, read the saved unit tangent
   by render index. Cross it with world Z to obtain the horizontal axis,
   then compute the perpendicular up axis. Keep camera axes if the
   horizontal vector is degenerate. Compare the existing view-aligned
   plane if the world-up version fails.
4. This uses two cross products and one normalization per qualifying
   sprite on the Linux CPU, with no new arrays, simulation steps, name
   checks, camera tracking or GPU passes. Keep moving sprites untouched.
5. Require distinct spokes, three vertical levels at oblique angles,
   consistent phase and fade, and unchanged radius and birth counts.
   Check the installed Watch effect and synthetic horizontal, vertical
   and turning paths.

The 38° capture at `tmp/gameplay/armor-reference-54.png` shows three
tiers of outward strokes 0.9 s after impact. The far side fades to an
arc on the left in `armor-reference-90.png`. The 85° view is faint
because these vertical sprites are almost edge-on. No overhead reference
was supplied. Set `ROLLNW_CAPTURE_CAST=1` to capture the windup and
five views of the sweep at 768 × 768. File suffixes count 60 Hz ticks
from the cast start for `armor-windup` and from impact for the sweep.

The reference starts raising the hands near 5.2 s. The first strokes
appear by 7.22 s, with hands still glowing at 8.20 s. By 8.35 s the
arms are lowering. The original Watch capture waited for the full
150-tick cast before spawning the strokes, with no hand light remaining
at impact. The [updated timing](server-ability-use-pipeline.md#spell-animation-and-sound-for-the-watch)
keeps the hands lit as the rings open. The supplied clip has no audio
and ends before the buff expires.

The larger offscreen frames also expose a separate material problem.
Parts of the recruit's body sample a face texture and the scout's clothes
render black. Compare the same scene on the desktop renderer before
attributing that to the live client.

## Linked effects (Tier 1)

1. Replace the special AC subtype with four normal modifiers and a
   removal cue. The installed NWN1 spell links five effects and plays
   the impact separately. Use existing Smalls and engine batches. Avoid
   a separate group object, detached ownership graph or new wire format.
2. The Linux server and detached preview share a 60 Hz event queue API,
   generation-checked handles and a type-sorted effect array per target.
   Most applications are independent. Group membership is fixed from
   successful application until removal. A script owns the inputs until
   then. Reject empty, invalid, duplicate, applied or incompatible inputs
   before committing any member. A single entry uses ordinary application.
3. ASSUMPTION: The first member supplies duration, source, category and
   spell for the group — lets scripts build an array and apply it once.
   Members retain their individual types, payloads and tick intervals.
4. Store one eight-byte root handle on each pooled effect, leaving the
   sorted query rows unchanged. Validate the small array once at apply,
   including pairwise duplicate checks. Insert the normal rows and
   schedule only the root expiry. On a linked removal scan the target's
   rows for that root once, notify after detaching the batch, then release
   the handles. Keep unlinked removals on their existing path.
5. Roll dispel on roots and individual effects. Let the profile choose
   the removal visual and skip a refresh while a replacement is present.
   No AC query needs a spell-specific branch. If a member is rejected,
   leave the preceding cast intact.
6. Check both AC computations, all-or-none rejection, child removal,
   one dispel result, expiry, teardown, refreshed deadlines and the Watch
   cues. Any orphaned bonus, double cue or repeated dispel roll fails.

## Active spell icons (Tier 1)

1. Show the controlled character's timed spells in the shared F9 and
   live RmlUi overlay, including when the quickbar hides. Use the profile
   icon lookup and a shrinking gold line. Missing art leaves a spell ID.
2. ASSUMPTION: Show the controlled actor's own countdowns only — affects
   disclosure to nearby players and placement in the upper left.
3. The Watch has five rows for one 18 s spell. Only the root gets an
   expiry on the 60 Hz event clock. Store that exact deadline in place of
   the unused calendar fields. Project the same clock inside F9's swapped
   timeline and during server publication. Skip untimed and expired rows.
4. Send a full owner list in RNSP v7. Coalesce by spell, keeping the longest
   remaining time. Bound the HUD to 32 icons. A count byte plus five bytes
   per spell conveys ID and 1–100 percent. Reject bad lengths, duplicate
   or negative IDs and invalid percentages. Older frames clear the list.
5. Scan the controlled actor's sorted rows once per publication, ignoring
   non-spells before looking up pooled effects. Keep image nodes until IDs
   change. Update only changed percentages. No wall clock timer, extra
   requests, renderer passes or per-spell textures on the wire.
6. Check the initial bar, half duration, pause, refresh, dispel, expiry,
   a late baseline and isolation between peers. Reject a bar that drains
   during pause, duplicates a linked group or vanishes with the quickbar.

## Critical Details

Keep one clock for gameplay expiry in each world. Avoid a second renderer
timer for removal, repeated impact sounds, a new spellbook or saved VM state.
The NWN1 profile resolves the installed spell and visual tables locally.
Mage Armor uses `vco_smhanelec01` for the hand gesture, `vim_bonac`
at impact and `vce_positive` on removal. Row 206 lists the model under
`Imp_HeadCon_Node` and the sound under `SoundCessastion` in the stock table.

## Hover and Mage Armor timing (Tier 1)

- **Patterns & Conventions Found** — One pointer per viewport yields zero or
  one owner per frame. The live pose carries hostility. F9 maps authored
  creatures to preview copies. Both batch opaque and cutout surfaces by owner.
  The common path has no highlighted creature or cast.
- **Architecture Decision** — Keep the existing depth-tested outline pass
  and shared cast recipes. On desktop Vulkan, reuse the prepared draw list,
  skinning and cutouts. Trade more offset instances on one creature for a
  soft edge without a full-screen blur. Fall back to fewer taps if needed.
- **Component Design** — Resolve disposition at the pointer, default unknown
  factions to friendly, clear on miss or death, keep loot blue. Read the
  stable spell recipe once per scene. At 60 Hz, the installed 1500/1000 ms
  gesture currently releases at tick 150. Aim for tick 120 and one second
  of overlap with the impact. Leave projectile timing alone.
- **Implementation Map** — Change the NWN1 recipe, shared cast playback,
  pose sampling and viewer draw constants. Reuse the six hand emitters and
  one authored cyan light (radius 5, multiplier 1.5). No new network state,
  particle system, picking pass or per-frame asset edits.
- **Data Flow** — Per frame, linearly partition visible draws only on hover,
  locate or occlusion. Index the offset table by instance. Advance visible
  cast rows with the current pose, then transform the hand light to world
  space. Reject invalid recipe numbers. Clear on interruption or replacement.
- **Build Sequence** — Compare clear, friendly and hostile captures, then
  step the Watch from windup through recovery. Reject a premature cue,
  residual light, displaced projectile or loss of blue item highlights.
- **Critical Details** — ASSUMPTION: The first visible ring marks gameplay
  impact — affects when armor takes effect. ASSUMPTION: The indoor reference
  gives a relative brightness target — affects hand and ground light tuning
  in the outdoor Watch.

The first sweep showed the hands still separating at impact. Complete
the gesture at release and hold its final pose. The installed hand model
has seven RGB keys over 0.967 seconds and a constant radius. Import the
keys with each light once, use the existing linear sampler on the cast
clock, and fall back to static color for missing or invalid tracks.
This costs seven time/RGB rows per copy of the Watch recipe and at most
six segment checks per lit hand per frame. ASSUMPTION: The short light
clip repeats while the hands glow — affects the color rhythm.

### Watch checks

The shared outline draw uses 32 offsets for one hovered creature and
eight for each highlighted item. No extra depth buffer or full-screen
pass is involved. The viewport owns one pointer, so the picker receives
a one-element span. Player movement clicks still ignore the controlled character.

In the 768 px offscreen capture, the patch of stone at x 215–239,
y 358–390 averaged RGB (89, 85, 84) before casting, (107, 106, 111)
at impact +9 ticks and (88, 84, 83) at +63. Hands are together at +9
and the light is still visible at +54. By +63 the arms are lowering
while the strokes continue. These color readings apply only to this
outdoor scene and camera angle.
