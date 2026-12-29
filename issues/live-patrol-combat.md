# Live patrol combat

[Play The Missing Patrol](../tools/client/docs/playtests.md#playing-the-missing-patrol)
with the Linux renderer build. The fixture has five combat-capable actors
including the scout and player, a dagger in the scout's pack, one ground
sword and four weather keys.
The supported quest is a fresh single-player preview. The pack counter is
shared. The sword check reads the player's pack and both hands at report time.
On acceptance, the scout trains the fresh avatar in simple and martial weapons,
then transfers the watch dagger. Ordinary equip rules still apply.

## Batch contract

- During simulation script dispatch, one successful creature heartbeat or event
  returning `core.combat.AttackTarget(object)` may emit one actor, target and
  area hint. Use `AttackTarget(O.invalid)` to pass. Use an explicit `as object`
  when wrapping a dynamically typed creature. The caller owns the output vector
  until admission at the end of the same tick. Failed calls, other return types
  and non-creature targets emit nothing.
- On the simulation thread, resolve identities to dense area indices. Skip stale,
  dead, cross-area, self, controlled or busy attackers and dead targets. The first
  accepted choice fills the existing action row. The next tick handles pursuit,
  reach and scheduling exactly as for a player. The scalar request constructor
  just assembles one row inside these batches. No VM references survive.
- In RNSE v1, `attack_resolved` carries the source, target, applied damage,
  AttackResult and kill bit. The client consumes the ordered rows once. Reject
  stale batches and ignore malformed, wrong-area and absent-actor cues. A miss
  uses the result code. Zero applied damage alone does not establish a miss.
  Actor identities include generation because an area index can be reused or
  change on removal. The existing lookup converts each endpoint to an index.
- The 20 Hz RNSP pose stream owns HP, death and the attack phase. The
  client stores the pending windup, confirmed swing, reaction and first
  observed death ticks and the guard after the last confirmed swing. Death and
  movement take precedence over swings and reactions. An idle attacker
  loops its ready stance between swings.
  Removal, a new baseline or resurrection clears old cues. A corpse first
  seen dead starts at rest. Repeated dead poses do not restart the fall.
- F9, Direct and Play share the pickup and drop animation. Dragging from
  the backpack or an equipment slot to the map takes one surface hit at
  release. The drop command carries the source slot (-1 for the backpack)
  and optional destination. The actor walks within reach and bends down.
  At contact, the transfer checks the source, walkability, traversal and
  route length before placing the item. Equipped items go directly to the
  ground. Interrupting before contact preserves ownership and effects.
  Actors without the clip transfer within reach. The inventory submits a
  drop only when the drag ends on the map with a valid surface hit.
- RNSE v2 adds display data for distinct dropped items, including those
  received from a character. After 1–64 event rows, the payload contains
  the existing game object, model and light columns followed by one bounded
  UTF-8 name per object. The server sends only the items exposed by drops.
  The message limit is 64 KiB. Peers must understand v2 to see new drops.
  Batches without display rows keep v1. A v1 drop can restore an area model.
- Each client owns the latest transfer per item handle in the current area.
  It retains the visual and name until pickup. The renderer reconciles
  positions with the installed models. Recovery restores ground items
  without replaying pickup notices. Changing areas clears the table.
- The Linux client walks the existing dense actor rows linearly. Most rows
  have no cue. Additional storage is linear in visible actors and transferred
  snapshot items. An item transfer checks the area snapshot and membership
  reconciliation visits the changed item table. Only decisions from scripts
  enter server admission. Windups reuse the combat scheduler, the existing
  actor pass and the reliable event stream.

## Melee spacing

The server resolves attack distance once when it accepts a player or
scripted attack. Each attacker can have a corresponding target handle in
the reach batch. Missing targets arrive as invalid objects. Mismatched
batch lengths reject the call before any output changes. Existing
attacker-only policies still receive one argument. Navigation and attack
admission both use the resulting center distance in metres.

NWN1 uses the weapon's `PrefAttackDist` and applies positive `WEAPONSCALE`
for parts and full models. Without a melee weapon distance it uses the
attacker's `PREFATCKDIST`. Both include the target's positive `HITDIST`.
Missing target appearances and non-creatures add zero. Ranged weapons keep
their center distance. Missing melee distances retain the 2 m fallback.

In the patrol the human's dagger reaches 1.1 m and the wolf contributes
0.7 m. The player stops within one approach step of 1.8 m. The wolf can
initiate a bite from 2.3 m plus the human's 0.3 m. The server uses
[`CREPERSPACE` for body spacing](nav-character-radius-and-crowd.md#live-creature-spacing).
The human and wolf radii add up to 1.2 m at unit scale.

NWN1 multiplies weapon or natural melee reach by the attacker's larger
horizontal scale and hit distance by the defender's. A double-size wolf
contributes 1.4 m to the dagger attack for a total of 2.5 m. The minimum
melee distance permits contact plus 1 cm when both body radii are known.
Ranged weapon distance stays fixed. A change at either endpoint refreshes
the current attack without resetting the action. The next action pass can
stop pursuing, or cancel a scheduled swing and resume pursuit.

NWN1 supplies a unit-scale departure search bound with
`movement_reaction_radius()`. The engine caches this at profile startup
and multiplies it by the area index's conservative maximum horizontal
creature scale. The profile uses the same bound for threat searches, then
checks each candidate's own weapon and scale. Profiles without a bound
receive all movement notifications.

## Creature motion

The selected package supplies the optional `project_creature_animations`
batch at startup. The runtime copies it once and retains it until profile
unload. The v1 indices in `core.display` select up to 19 distinct motions.
Each row has 1–16 ordered clip candidates of 1–64 bytes and a finite
nonnegative delay and duration in seconds. Ready and swing rows can supply
up to 16 alternate candidates with the same bounds. Missing rows have no
candidates. Malformed or duplicate rows fail profile startup. No script runs
to select a clip during a frame.

The live client applies the swing, dodge, flinch and fall windows to the
bounded simulation clock. The rig records whether a main-hand item was
attached when its visual was built. Armed swing and ready candidates take
priority for those rigs. Ordinary candidates cover unarmed and natural
attacks. Missing actions return to locomotion. Death holds use the corpse
clip, then the last fall frame, then the last available pose.

The first guard leads into the first swing. Its finishing pose is the
alternate guard, which leads into the return swing. The client flips one
flag per distinct swing tick, including misses. The renderer tries the
alternate list only for the second guard and falls back to the ordinary
list when the rig lacks those clips. The two NWN1 one-handed slashes end
in opposite guards, both with the weapon in the right hand.

### Melee contact

The patrol swings last one second and mark contact halfway through.
When an actor action enters reach of a creature, the server calls the
optional combat policy `resolve_attack_windup_ticks(Creature)` once for the
sequence. NWN1 returns 30 ticks for melee and zero for ranged attacks.
Missing or invalid hooks and results outside 0..255 use zero. Explicit
script schedules, reactions and follow-ups keep their existing timing.

On the simulation thread the action starts before the event clock advances.
The first melee roll is due 30 ticks after the start is published. Later
rolls retain the policy's impact-to-impact cooldown. Windup is capped at
that interval. Leaving reach, stopping or changing target invalidates the
old scheduled callback. A blocked roll produces no damage or confirmed hit.

When the profile elects to resume an attack, the interruption pauses
scheduled contact and preserves the target, initiative and next allowed
contact tick. In our NWN1 profile this applies to Use. Repeated Use commands
retain one target. The first normal attack update after use rechecks reach
and schedules a fresh windup with a new generation. Its contact cannot
precede the old deadline. If the target died or left the area during the
drink, the actor finishes the item action without starting a new attack.

Each area keeps one 8-byte deadline per dense actor index until contact,
cancellation or removal. It follows swap removal and resets on restore.
The existing vitals pass compares these deadlines with the scheduler after
event processing. Only active attacks need scheduler lookups. Actor handles
retain their generation across the network because indices can change.

RNSE v1 kind 18 adds one 44-byte reliable row at windup start, with source,
target and 1..255 ticks to impact in value0. A new start replaces an older
one. Zero with an empty target cancels the source's pending swing. Updated
peers are required for this event kind. `attack_resolved` retains the kill
bit and carries the actual windup in the high byte of flags. The client
uses the result tick minus that lead to recover a missed start, even after
a baseline. Invalid bounds and unseen actors produce no cue.

Only a confirmed result changes guards. On melee contact, damage numbers
and hit reactions start immediately. A miss samples the dodge at contact.
Death still requires a dead pose. Immediate attacks use the profile's
existing result-relative delays. No animation commits damage.

The client retains the three newest confirmed hits per actor, including
zero damage. Misses leave this history intact. Numbers rise for one
simulation second and pause with the simulation. The HUD projects the
visible model and its attached parts once
per target with active numbers. Removal, baseline replacement and
resurrection discard old hits.

## Live interaction and equipment

- NWN1 opts in to the same faction comparison as its melee rules. RNSP
  pose bit 4 means hostile to this viewer. An active attack against the
  controlled actor also sets the bit. Missing or invalid faction IDs outside
  0..65535 do not establish hostility. Pose publication compares only published
  rows, up to 256 actors and the viewer per packet. It uses two bounded scratch
  arrays. No faction ID or extra bytes go on the wire. Player hover and click
  share one decision. A hovered living hostile gets a red outline. The
  renderer draws eight depth-tested offsets of its opaque and cutout
  geometry before filling the animated model. DM selection keeps its Shift
  override.
- RNSP bit 5 marks the viewer's current attack target, including pursuit.
  After a death the server checks players still attacking a dead creature.
  It reads factions once for the affected area and scans up to 4,096 poses
  per affected player. Within the horizontal area of interest, shortest
  3D distance wins, then lowest packed handle. All choices use the settled
  death flags before the next batch of attacks is submitted. No candidate
  leaves the existing action to finish normally. NPC scripts and DM commands
  retain control of their actors.
- F9, Direct and Play use the same ground item picker and light blue
  outline. Tab highlights visible items. Hover shows the game-facing name
  in a shared tooltip. The NWN1 profile returns the base type for unidentified
  items and the authored name for identified items. Area view flag 32 adds
  one string per ground item in placement order. An absent name uses “Item”.
- The simulation resolves pickup and hand clips from the actor's model and
  supermodels. It stops and faces the actor toward the item within one unit.
  The grab ends with one validated transfer, then plays in reverse. The
  viewer hides every main-hand part until the action ends or is cancelled.
  Equipment and off-hand visuals stay intact. Missing
  clips keep the immediate transfer. RNSP v3 uses the v2 scale layout and
  stores a clip index and 60 Hz sample in the reserved 16 bits on each pose.
  Frames without item animation still use v1 or v2. A single viewer sampler
  consumes both detached F9 and interpolated server poses.
- RNSC v1 command 21 reads one page of the sender's controlled creature.
  Reject foreign targets and pages outside its current grid. Coalesce page
  requests without interrupting gameplay. A page request, item action,
  dialogue gear change, control transfer or resync marks the session dirty.
- Choosing **Hide** or **Show** in F9, Direct or Play changes one bit of
  the character's appearance. The NWN1 profile uses the mask only to build
  the worn models, including the head and body underneath a helmet or armor.
  RNSC command 23 carries the equipped item handle, slot in param0 and hidden
  flag in param1 (0 or 1). Check authority, current occupant and the supported
  slot indices (0, 1, 4, 5, 6). Keep the mask across gear swaps. No action
  interruption, equipment callback or stat change is involved.
- For dirty sessions the simulation thread sends RNIV on the reliable lane.
  With equipped items, v2 adds a width and height byte per occupied equipment
  slot in slot order after the RNWV page. A nonzero hidden mask selects v3,
  which inserts that 32-bit mask between the page and the dimensions.
  Empty equipment with no hidden slots keeps v1. Legacy v1 gear supports
  clicks without guessing a drag footprint. All versions follow the page
  data with an icon batch and three game display
  columns per item in icon order (name, resref and stack), and optionally
  the controlled creature's prepared visual. Each section is scoped to the
  controlled actor, world and per-session inventory sequence. This sequence
  advances even while paused. Native handles include generations because
  the server can recycle object IDs. A single session owns one selected page.
  No other creature's pack is sent.
- Observers receive one reliable RNWV kind 19 visual per changed player
  in view, also on entry and after resync. Its scope is the area, its
  subscription is the actor handle, and its sequence is the simulation tick.
  Encode once per actor, share the packet among viewers and retry a blocked
  send from current state. The client keeps the latest model per actor until
  a pose is available, then swaps the changed models at their current poses.
- Capture scans the pack once, with 18 equipment slots, up to 100 cells,
  16 items per display query and a 64 KiB total message limit. Failed capture
  reports an unavailable inventory. Reject invalid bounds, trailing data or
  mismatched identities. Ignore stale snapshots. Replace a held visual only
  on gear changes or recovery. The client owns the current page until replaced
  or disconnected. During a drag, hovering over a page dot requests that page.
  Keep the original item and grab point until release. Only a matching reply
  replaces the destination grid. Escape cancels without closing the inventory.
  An idle frame checks the revision. Live clicks and drops use the same action
  commands as other clients. The server validates proficiency and space.

## Verification and open work

`GameplayNarrative.MissingPatrol` generates the module, reloads it, and runs
player commands through the preview simulation. It consumes pose, event,
inventory and journal batches in process. It checks the scout and wolf cursors,
dagger handoff and visual, page selection, equipment changes, pursuit,
both sides' swings, three kills from one attack command, a single sword transfer, both completed
objectives and the follow-up greeting. Scene-action and RmlUi tests cover stale
input, fallback clips, disabled picking and the health readout.

With full assets, `ClientGfxResources.PatrolCombat` replays the scenario
offscreen. It checks blue pixels on Tab and direct hover, picks the sword
from its rendered bounds and checks that it disappears on transfer. The
patrol replay checks pose and area codecs, the grab and recovery, inventory
ownership and the Direct DM role. The scout's dagger starts outside the
area view. Quick and targeted drops check the name, model, ownership and
recovery stream. The offscreen run uses a rendered surface hit and checks
Tab and hover at the drop point.
It checks the three attached weapon parts,
unequipping and re-equipping, both strikes and both guards. For each swing,
the sampled joint rotations at its start and end must be closer to the
corresponding guard than to the opposite guard. It also compares the wolf
with and without the hover outline and projects a confirmed hit above its
target.

`LiveClientIntegrationTest.BackpackAndHandChangesWhileInventoryStaysOpen`
checks a second player joining while the dagger is hidden, then seeing
visibility changes, unequips, equips and drops without a private page.

`SimPolicy.ForgedClientAttackRangeParam0CannotWidenReach` checks cancellation
one tick before contact, loss of reach on a repeated click and the interval
between windup and impact on consecutive swings. The two-peer combat
loopback test receives starts and results on both clients. The live client
tests cover a cancelled swing, miss, hit and lethal result after a baseline.

- The pose and event streams arrive independently. A late HP or death
  pose can still trail the result on a remote client.
- Shared quest turn-in rules remain open.
