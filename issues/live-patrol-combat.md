# Live patrol combat

[Play The Missing Patrol](../tools/client/README.md#playing-the-missing-patrol)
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
  client stores swing, reaction and first observed death ticks, two
  outcome flags and the guard after the last swing per actor. Death and
  movement take precedence over swings and reactions. An idle attacker
  loops its ready stance between swings.
  Removal, a new baseline or resurrection clears old cues. A corpse first
  seen dead starts at rest. Repeated dead poses do not restart the fall.
- Successful item transfer rows for items in the area snapshot update picking
  and scene membership. A held item has no ground position. A drop supplies
  a finite position. Recovery rows restore membership without a pickup notice.
  Area change discards the table. This path does not supply new item models.
- The Linux client walks the existing dense actor rows linearly. Most rows
  have no cue. Additional storage is linear in visible actors and transferred
  snapshot items. An item transfer checks the area snapshot and membership
  reconciliation visits the changed item table. Only decisions from scripts
  enter server admission. No new poller, wire message, navigation loop or
  combat scheduler was added.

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

In the patrol resources the melee swings last 1 s and mark contact at
0.5 s. NWN1 starts the dodge with the swing and offsets damage reactions
and lethal falls to contact. HP and damage remain immediate on the server.
Each fall lasts 1 s. Timing for other profiles belongs to their display rows.

The client retains the three newest confirmed hits per actor, including
zero damage. Misses leave this history intact. Numbers start at the flinch
or lethal fall delay, rise for one simulation second and pause with the
simulation. The HUD projects the visible model and its attached parts once
per target with active numbers. Removal, baseline replacement and
resurrection discard old hits.

## Live interaction and equipment

- NWN1 opts in to the same faction comparison as its melee rules. RNSP v1/v2
  pose bit 4 means hostile to this viewer. An active attack against the
  controlled actor also sets the bit. Missing or invalid faction IDs outside
  0..65535 do not establish hostility. The simulation compares only published
  rows, up to 256 actors and the viewer per packet. It uses two bounded scratch
  arrays. No faction ID or extra bytes go on the wire. Player hover and click
  share one decision. A hovered living hostile gets a red outline. The
  renderer draws eight depth-tested offsets of its opaque and cutout
  geometry before filling the animated model. DM selection keeps its Shift
  override.
- RNSC v1 command 21 reads one page of the sender's controlled creature.
  Reject foreign targets and pages outside its current grid. Coalesce page
  requests without interrupting gameplay. A page request, item action,
  dialogue gear change, control transfer or resync marks the session dirty.
- For dirty sessions the simulation thread sends RNIV v1 on the reliable lane.
  It contains the existing RNWV page, an icon batch with three game display
  columns per item in icon order (name, resref and stack), and optionally
  the controlled creature's prepared visual. Each section is scoped to the
  controlled actor, world and tick. Native handles include generations because
  the server can recycle object IDs. A single session owns one selected page.
  No other creature's pack is sent.
- Capture scans the pack once, with 18 equipment slots, up to 100 cells,
  16 items per display query and a 64 KiB total message limit. Failed capture
  reports an unavailable inventory. Reject invalid bounds, trailing data or
  mismatched identities. Ignore stale snapshots. Replace a held visual only
  on gear changes or recovery. The client owns the current page until replaced
  or disconnected and retains the previous grid during native drag gestures.
  An idle frame checks the revision. Live clicks and drops use the same action
  commands as other clients. The server validates proficiency and space.

## Verification and open work

`GameplayNarrative.MissingPatrol` generates the module, reloads it, and runs
player commands through the preview simulation. It consumes pose, event,
inventory and journal batches in process. It checks the scout and wolf cursors,
dagger handoff and visual, page selection, equipment changes, pursuit,
both sides' swings, three kills, a single sword transfer, both completed
objectives and the follow-up greeting. Scene-action and RmlUi tests cover stale
input, fallback clips, disabled picking and the health readout.

With full assets, `ClientGfxResources.PatrolCombat` replays the scenario
offscreen. It checks the ground sword, the three attached weapon parts,
unequipping and re-equipping, both strikes and both guards. For each swing,
the sampled joint rotations at its start and end must be closer to the
corresponding guard than to the opposite guard. It also compares the wolf
with and without the hover outline and projects a confirmed hit above its
target.

- The client learns the outcome at resolution. Matching HUD damage timing
  to an earlier swing onset would require scheduled starts and cancellation
  data. A client clip must never decide damage.
- An interactive session still needs to confirm picking and dropped-item
  placement. The development sandbox denied loopback socket creation, so
  acceptance here covers the in-process simulation and offscreen client paths.
- The initial area snapshot has no ground model for items that started in
  someone's pack. Live play blocks dropping those items until a ground visual
  can be delivered with a transfer. Other players' worn equipment changes and
  shared quest turn-in rules remain open.
