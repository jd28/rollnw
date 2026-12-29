# Shared containers in play

## Patterns & Conventions Found

- `lib/nw/server/sim_runtime.cpp:168` resolves a walkable approach for
  placeable use. The active profile supplies the inventory, lock and trap flags.
- `lib/nw/objects/InventoryPlacements.cpp:454` stages a batch in one
  direction. It checks source membership, item layout, occupancy, service
  generation and collection version. Publishing a prepared grid cannot fail.
- `tools/ui/smalls_creature_inventory.cpp:156` joins a selected page,
  display summaries and icon rows. The local builder accepts placeables too.

## Architecture Decision

Each controlling session owns one open view. The simulation owns the two
grids. An item has the same handle before and after a transfer. No lock is
held while the panel is open. Concurrent commands run serially on the owner
thread and each rechecks the current grids. F9 maps authored selections to
detached objects and runs the same placement and event code on those objects.

## Component Design

The existing RNSC batch carries up to 16 commands. The actor comes from
the current binding. Kind 13 opens a usable inventory through the usual
placeable interaction. Kind 24 targets the exact open placeable. Its flags
select close (1), take (2), store (3), take all (4), page (5) or move
within the chest (6). The low and high halves of an item handle occupy
param0 and param1. Param2 holds the destination page, bottom row and
column in its low three bytes. For take and move the high byte is the
source chest page plus one, or zero for the current page. A move requires
exact cells. Take and store accept -1 for first fit. For a page read
param2 holds just the requested page. All indices start at zero.

RNIV v4 carries the viewer and area handles and an open bit. Open frames
contain one bounded grid, its icons and the three inventory summary fields
per member. A close frame contains just the world and sequence after the
binding. Reject stale sequences, wrong bindings, equipment data in a chest,
bad lengths and trailing data. Backpack frames keep versions 1 through 3.
The client owns each decoded snapshot until replacement or session reset.
The server sends changed pages only to current viewers. Each viewer has
a separate selected page. Reconnect starts with the chest closed.

## Implementation Map

- `lib/nw/server/sim_inventory.cpp:28` selects items, reserves space for
  Take All, and publishes matching detach and attach batches of up to 128.
- `lib/nw/server/sim_inventory.cpp:209` validates and applies commands in
  input order. A rejected command stops that batch. Earlier commits stand.
- `tools/client/preview_session.cpp:738` queues a detached preview request.
- `tools/client/play_preview_inventory.cpp:334` updates the second grid.
  The existing RmlUi drag geometry handles the icon offset and cell outline.
  Both panels share the workbench texture cache. Retain the other panel's
  icon names during composition so the current batch cannot evict them.

## Data Flow

1. A click selects a placeable. After approach, the simulation checks the
   area, live handle, profile flags and reach of 2.25 units horizontally
   and vertically. A locked, trapped or static object exposes no inventory.
2. Open, close and successful changes enqueue the matching placeable hooks
   with the chest and acting creature. The Watch module logs these calls.
   Each viewer has its own open and close events.
3. Hovering a page control changes only the selected page. The client
   keeps the source element and its icon until release or cancellation.
   Releasing sends one handle and the destination cells. A move inside
   the chest stages one placement in the existing grid, checks the source
   page and new footprint, and leaves backpack space and membership alone.
   Take All considers all source pages in native order and reserves the
   first available rectangle per item. Full, infinite and invalid rows stay
   behind. The simulation checks the entire container for emptiness because
   the selected page can be empty while another page has items. An empty
   Take All succeeds silently and skips the inventory disturbance hook.
   A stale take or an occupied destination changes neither grid. Rejections
   go to the client's Output log, including when the panels are closed.
   Storage accepts backpack items. Worn equipment must be stowed first.
4. Movement out of reach, death, control changes and disconnect end access.
   The open view is transient. The items live with their owning objects.

## Build Sequence

Build `rollnw-server`, `rollnw-client` and `rollnw_test` together. Run
`ClientPreview.Loot*`, `ClientRmlRuntime.LiveInventory*`,
`GameplayNarrative.MissingPatrol*` and `LiveClientIntegrationTest.Backpack*`.
With installed game assets, `ClientGfxResources.PlayPreviewItemLoop*` and
`ClientGfxResources.PatrolCombat` capture the two panels and the Watch chest.

## Critical Details

On the Linux server, open views pay a reach and eligibility check per tick
and a version check on collection. A transfer scans source membership and
stages two grids. Only Take All allocates a scratch inventory for repeated
first-fit searches. Cost grows with items and candidate cells, up to the
capacity of each inventory. A failed batch leaves both grids intact for that
batch. A successful earlier batch remains committed. The Linux viewer uses
sorted area handles for Tab and an exact handle for hover. The common closed
case requires no chest snapshot. F9 pays for copying participating chests
and their nested items once per preview.

## Container animation

The server collects open handles by area from active sessions. Each peer's
last published set determines which changes to send. RNSE event 19 carries
the area, placeable and an open bit in value0. The first viewer opens the
lid and the last viewer closes it, including on disconnect. Resync clears
the previous set so the next collection republishes open lids. This adds a
scan of sessions per event collection and a comparison against active
views for each bound session while any chest is open.

F9 maps the copied grid back to its authored visual and restores the
editor's prior animation on exit. Both paths use the door animation
sampler with the placeable clips `close2open`, `open2close`, `open` and
`close`. The Watch chest has 0.633 second transitions. A reversal uses
the complementary fraction of the opposite clip. Missing transitions
use the destination pose. Missing holds freeze the transition's last
frame. Models with neither keep their existing pose. The viewer only
checks transition completion while lids are moving.

## Item actions and examination

One right-click selects one item. F9 projects its detached copy locally.
Direct and Play send RNSC kind 25 with the item handle, the source in
param0 (−2 for open loot, −1 for the pack, 0 through 13 for equipment)
and a positive request ID in param1. This is a read. It leaves queued
movement and attacks alone.

The server retains only the latest request per viewer. Before projection
it checks the current actor and exact slot or selected page. Loot must
still be open and within reach. Remains also check the drop flag. RNIV v6
carries the viewer, area, world, request ID, eligible slot mask and one
game inspection. An empty result discloses no details. The client discards
a stale selection. Opening the menu adds one private reply and no fields
to routine page messages.

The profile chooses the name and description, withholds value and properties
until identification, and checks eligible slots using the equip callbacks.
Selecting an action uses the existing equipment, visibility, drop or loot
command. The server checks the mutation again. Closing the menu changes
neither inventory.

## Healing potions

The Watch supply chest contains three identified potions of Cure Light
Wounds in one stack. Take them, right-click the stack in the backpack and
choose Use. The character stops to drink, hiding both hand attachments
until the clip ends. The drink overlays the current base animation, so
the legs keep their pose. Movement or cancellation interrupts the drink.
The menu offers Use whenever the profile advertises it. At full health
the NWN1 profile keeps the dose and the player sees the reason in the
log (Ctrl+J).
Dropped potions use the base item's bottle mesh when the authored icon
layers have no corresponding meshes.

F9, Direct and Play submit the same action. RNIV v7 reserves bit 14 of
the private action mask for Use. RNSC kind 26 carries only the item
identity. The simulation checks membership, life, health and the profile
effect at start and completion. The NWN1 profile reads the single-use
Cast Spell property through iprp_spells and supports the light, moderate,
serious and critical cure spells. Missing clips commit immediately.

RNSP v4 uses 0x2000–0x3fff for drinking. Bit 12 keeps the combat guard
when Use interrupts an attack. The low 12 bits give the sample time at
60 Hz. During the drink the player keeps the selected target and cannot
land a scheduled swing. Our NWN1 profile uses
[should_resume_action](../lib/nw/smalls/docs/profile-packages.md#resuming-interrupted-actions)
to continue an attack or a walk to a clicked point after item use, including
a full-health refusal. An attack requires the same living target in the same
area. A walk calculates a fresh route to the original point. Moving, stopping
or choosing another action takes precedence. Approaches to doors, containers
and conversations belong to those interactions and do not resume.
RNSE kind 20 carries the actor and actual healing. A zero result goes
only to the player who was already healthy. A successful use refreshes
the selected page and removes the last dose. No item identity is sent
to other players in this event.

## NPC remains

Play and Direct use the same server simulation. The NWN profile reads
`Lootable`, `DecayTime` in milliseconds and `BodyBag` once per NPC death.
A lootable corpse stays until its last eligible item is taken, then starts
its timer. Otherwise the timer starts on death. At expiry the body disappears
and a treasure model replaces it only if loot remains. Zero delay applies
on the same tick. The model follows [bodybag.2da](https://nwn.wiki/spaces/NWN1/pages/38176491/bodybag.2da).
Row zero uses the creature appearance's `BODY_BAG`. The fallback is
placeables row 13. If the model resource is missing, retain a selectable
creature visual. Unclaimed bags currently last until emptied.

The actor keeps its inventory and handle. RNSP pose bit 6 marks loot,
bit 7 marks decay and the upper byte selects the treasure model. Both
bits set mean a bag. Decay alone hides the actor. Revival clears both
bits and the model. No replacement object is spawned. The server scans
the area's pending remains each tick, checking inventory versions and
deadlines. Only changed or expiring rows rescan items. The client checks
these flags during its usual scene membership pass.

RNSC kind 24 operation 7 approaches the actor. RNIV v5 uses the v4 viewer
and area binding with a creature owner. The selected page contains only
finite backpack items with `Dropable` set. Equipment stays private. The
server checks eligibility again on take and Take All. Store and move
within remains are rejected. Emptying the last page with loot closes
every viewer's access. Placeable hooks and lid animations never run for
remains. The [panel](functional-gameplay-ui.md) still needs visual design.

Live checkpoints save poses and vitals. Inventory changes and remaining
countdown durations aren't part of the checkpoint format. On load, fully
decayed bodies stay hidden. Other dead actors use the restored grids,
and pending decay timers start over.

## Splitting and merging

Right-click **Split Stack** in either grid, choose 1 through count minus
one, then **Place** and click a destination. The client holds the source
handle, page, count and chosen quantity until placement. Escape cancels
locally. A normal drag onto a matching stack fills it up to its limit.
Take All, map drops and ordinary moves to empty cells keep the entire stack.

F9 and live publication call the profile's `item_stack_limits` once per
grid rebuild, in grid item order without equipment. The NWN1 profile reads
the base item limit and excludes containers and plot items. Nonpositive,
missing or oversized limits disable stacking. RNIV uses the high bit of
the grid version when at least one item can stack. In that case the grid
is followed by one little-endian u16 per grid item, with 1 for singles
that cannot stack. The three existing display strings are unchanged.

RNSC kind 28 keeps the 52-byte command row. The point bytes hold a u64
destination item handle (empty for a free cell), u16 expected source count,
and u16 quantity (zero for fill). The source handle occupies params 0 and 1.
Param 2 includes source page plus one in its high byte and the exact
destination page, bottom row and column below it. Flags select pack (0),
take (2), store (3) or move within loot (6). Target the actor for pack,
otherwise the open loot owner. Remains only allow taking.

The simulation checks membership, access, counts, limits and placement.
An explicit quantity must fit in full. The profile names the propset
containing the integer `stack_size`. A split serializes one instance and
loads one new item. A merge compares two serialized instances excluding
location and count, so identification, charges, properties and locals
must match. These temporary records exist only during a transfer. The
owner thread stages membership changes before publishing counts. A split
keeps the original handle, a merge keeps the destination handle and only
an exhausted source is destroyed. The ordinary shortcut rules still apply.

## Item shortcuts

One controlled character has up to 36 item references for the session.
The client owns the local labels and icons. Each binding refers to a specific
item handle, independent of the pack page or equipment slot. The server
receives command 27 with the zero-based position in `param0`, a positive
request number in `param1`, and the item handle or an empty target to clear.
This changes the private inventory subscription without interrupting an action.
Control changes and disconnects clear the references.

F9 and live inventory publication both project the 36 positions on an
inventory revision or binding change. Each occupied position checks up to
14 equipment slots and pack membership before calling the profile's
`quickbar_item(creature, item, worn)`. The worn index is −1 for the pack.
The result is a 32-bit integer. Its high 16 bits carry the stack count
(1–65535). Set exactly one low bit, 0–13 for the preferred equipment slot,
14 for use or 15 for stowing worn gear. A zero count, invalid action, missing
item or lost ownership clears the shortcut. Activation goes through the
regular action checks and animation timing.

After the first binding request, RNIV v8 includes the v3 hidden-slot mask
and then a u32 request number and a u8 count before the equipment footprints.
Only occupied slots follow. Each adds a u8 position, u64 handle and u32
profile result, at most 468 bytes for 36 entries. Each update replaces all
positions. The client waits for its latest binding request before applying
the list. Container views and other clients receive no shortcut data.
