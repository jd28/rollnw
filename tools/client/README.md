# rollnw | toolset

`rollnw | toolset` is a Neverwinter Nights module viewer and authoring tool,
installed as `rollnw-client`. Import a module into a local project, explore its
areas and resources, and edit objects and terrain with previews, undo, and save.

**Watch the demos:** [Overview](https://youtu.be/1zftndVT2Is) · [Area Editing](https://youtu.be/PvT9pjiYuU0) · [Item Interactions](https://youtu.be/EhH9qhWr8ok)

## Getting started

The client runs on Linux, Windows, and macOS (Apple Silicon via Metal). See the root README for
[build and launch instructions](../../README.md#build).
You need an NWN:EE installation and the module's required hak files. If they
aren't found automatically, set `NWN_ROOT` to the installation directory and
`NWN_HOME` to the NWN user directory.

1. Launch `rollnw-client` and choose **Import Module...** on Home.
2. Select a `.mod` file and a destination parent folder, then click **Import**.
   The client creates a new project folder named after the module; this workflow
   does not overwrite an existing folder.
3. Open areas and blueprints from the project browser. Use **Open Project...**
   or Recent Projects to return to an imported project later.

You can continue working during import. The imported project opens automatically
when your current work allows it; otherwise, it is available in Recent Projects.
Wait for import to finish before quitting. Failed imports retain their output
folder and `import.log` for troubleshooting.

Import bakes navigation for all five NWN1 creature sizes. The import dialog
shows the number of areas checked and baked. **Play** and **Direct** check
the project before connecting and show the same progress while they prepare
missing, changed or damaged area caches. You can return to the launcher and
retry later. Completed areas are reused.

Joining a running server skips module preparation. The host loads the entry
area before accepting players. Other areas in large modules load their baked
navigation on first use. Players do not download navigation caches.

Projects use native JSON resources, with each area's data combined into a CAF
file. The source module is kept separate from the editable project.

## Workspace

Home provides project navigation and area maps. Areas open in a pinned Area tab;
blueprints and other resources open in their own tabs. Switching tabs preserves
your edits, and undo/redo belongs to the document being edited. Opening another
area reuses the Area tab and prompts if the current area has unsaved changes.

The project tree hides Git metadata and applies project-local `.gitignore`
files, including nested rules and `!` exceptions. Matching is case-sensitive
and controls tree visibility independently of Git tracking; Git is not required.

Select an object in the viewport or placed-object list to inspect it. The
workbench combines general **Details** with focused editors for appearance,
creature progression, item properties, inventory, and other supported data.
The command palette exposes actions, and the terminal provides command and
Smalls access.

| Shortcut | Action |
| --- | --- |
| Ctrl+Shift+P | Open the command palette. |
| Ctrl+S | Save the active document. |
| Ctrl+Shift+S | Save all modified open documents. |
| Ctrl+W | Close the active closable tab. |
| Ctrl+Z / Ctrl+Y | Undo / redo. |
| Ctrl+B | Toggle the left project/areas sidebar. |
| Ctrl+J | Toggle Output. |
| Ctrl+Shift+E | Toggle properties / tile palette beside the viewport or module browser (hidden by default for modules). |
| Backtick | Toggle the terminal. |
| F9 | Start preview or cancel placement. |
| Alt+F8 / Alt+F9 | Toggle navigation debug / leave active preview. |
| F1–F12 | Activate a quickbar slot. Hold Shift or Ctrl for the other two rows. |

Saving supports native CAF areas and JSON blueprints. Closing modified documents
or quitting offers Save, Discard, or Cancel. Failed saves keep the affected
documents open and modified; Save All still attempts the other documents.
Save or discard your changes before opening another project or module.

## Area weather

Use **Properties → Weather** to edit the area's rain, snow and lightning
chances, wind power, day/night cycle, lighting, shadows, fog and colors.
Enter or leaving a numeric field applies the edit. Escape cancels it.
Typing a chance leaves the viewport alone until you apply the edit.

In an imported exterior area, **Snow Chance** of 45 means a 45% chance of
snow each time rollnw generates weather. The engine chooses the intensity
separately. **Wind Power** sets the base wind to None, Weak or Strong.
Storms can increase that wind. An explicit native weather track takes
priority over the imported settings.

### Local weather commands

To test conditions without changing the area or its undo history, use a
local override. Use `area.weather.auto` to resume the area's weather.

Search for `weather` in the editor command palette (Ctrl+Shift+P), or press
Backtick in the editor or live play and enter one of these commands.

| Command | Effect |
| --- | --- |
| `area.weather.rain 0.15` | Light rain |
| `area.weather.snow 1` | Blizzard |
| `area.weather.wind -0.3 0.4` | Set wind toward negative X and positive Y at half strength |
| `area.weather.wind 0 0` | Preview still air, even in a storm |
| `area.weather.wind auto` | Release just the wind override |
| `area.weather.clear` | Clear skies |
| `area.weather.toggle` | Switch between clear skies and the previous weather |
| `area.weather.auto` | Release all weather overrides |

Rain and snow default to 0.5. Both accept 0 (clear) through 1 (full strength).
The earlier `area.weather rain:0.15` form still works.

See [native weather tracks](../../lib/nw/render/docs/weather.md) for timed
changes to wind, visibility, precipitation and light.

## Editing areas

Choose **Area** from the project browser's **+** menu, or **New Area...** from
the command palette. Supply a resource name (ResRef), directory, display name,
tileset, and dimensions. New areas can be 2–32 tiles wide and high and open in
the Area tab. **Delete Area...** permanently removes the active native area
resource; deletion has no undo.

The viewport supports placement, movement, duplication, and deletion of
Creatures, Doors, Encounters, Items, Placeables, Sounds, Stores, Triggers, and
Waypoints. These edits support undo/redo and CAF save. Drag Creature, Placeable,
or Item blueprints from the project tree to preview and place new instances.
Creatures require walkable ground; Placeables and Items allow authored height
within the area's bounds. Doors snap to compatible, unoccupied tileset hooks.

Encounter spawn-point markers can be added, moved, rotated, or removed in the area.
Only the selected Encounter's points are visible and selectable. They are
NWN's native `spawnpoint.mdl` triangular prisms, 2.5 metres high, with our
numbers just above the top. Their color matches the encounter outline.
Each prism follows its point's facing. Numbers start at 1
and follow the encounter's saved spawn-point order; deleting a point renumbers
the remaining points, and undo restores the original order. With an Encounter
selected, Shift-click walkable ground to add a point; select a marker to move
it, Ctrl+wheel to rotate it in 15-degree steps, or press Delete to remove it.
Sound objects show a selectable radius; use the mouse
wheel with a selected Sound to adjust its maximum radius.

Object placement, cancellation, deletion, duplication, appearance changes, and
blueprint instance updates preserve unrelated particles and animations, including
undo/redo. Tile edits update changed tiles in the live area. Sound playback
settings do not reset viewport visuals. Opening another area or using Reload
starts a new scene.

### Numeric properties

In a connected workspace, **+** and **−** apply one step at a time. You can
also type a whole number or use Up and Down, then press Enter or leave the
field to apply it. Escape restores the last saved value. The list stays at
the same position while the server refreshes that selection.

### Lighting colors

Open **Properties → Weather** and click a color swatch under **Lighting**.
Drag the hue strip and the saturation and brightness square, or enter RGB
values from 0 to 255 or a six-digit hex color such as `#687E91`. Click
**Original** to restore the starting color. **Apply** records one edit.
**Cancel**, Escape, or clicking outside discards the preview.

Cycling exteriors in the area editor and F9 preview use the module's start
hour, dawn, dusk and minutes per game hour. At two real minutes per game
hour, a full day takes 48 minutes. The editor keeps its own clock while an
area tab is active. Live play follows the server clock.

Use **Set Area Time** (`area.set_time 13.5`) to pause at a particular hour.
Both 0 and 24 mean midnight. **Toggle Area Time** (`area.toggle_time`)
resumes from that hour at the module rate. **Sun Shadows** and **Moon
Shadows** independently enable moving shadows. Use **Toggle Area Fog**
to see authored fog.
A stored value of `#000000` uses the viewer's fallback for that field.

### Terrain and tiles

Open the **Tiles** tab to paint terrain, features, tileset groups, elevation,
and crossers. The preview shows the proposed placement before you commit it.
Raise/Lower changes terrain height; crossers are placed on tile edges.

Choose **Tiles → Liquids** and click an exposed pool. The outline shows the
connected tiles. Choose **Water**, **Glacial water**, **Silt**, **Blood**,
**Slime**, **Crusted lava** or **Flowing lava** to change them in one edit.
Crusted lava has dark plates and bright cracks. Flowing lava has a continuous
molten surface with drifting bands of heat and a stronger glow. Both light
nearby rocks and characters when area lights are enabled. **Custom color**
previews a tint on the liquid and its glow. Apply commits the color and
Cancel discards it. Choose the same preset to remove a tint, or **Restore original** to use
the tileset surface again. **Back to tiles** returns to terrain editing.

This edits existing liquid surfaces. It keeps the shape, height, walkability,
authored lights and any existing placeables. A covering placeable can still obscure
the result. Separate pools sharing a tile share its material. The override is
saved in native CAF and is lost when exporting stock NWN ARE.

Groups are edited as complete footprints. Replacing or erasing a group also
handles doors attached to affected tiles, and undo restores them together.
Invalid operations leave the area unchanged and report the failure in Output.

| Input | Action |
| --- | --- |
| Left click or drag | Paint; raise with Raise/Lower selected. |
| Shift + left click | Select a tile or its complete group. |
| Shift + right click | Select a tile and cycle a compatible variation. |
| Right drag | Orbit the camera; lower with Raise/Lower selected. |
| Middle drag | Pan. |
| Mouse wheel | Zoom. |
| W / A / S / D | Move the camera relative to its view. |
| Q / E | Move the camera down / up. |
| Arrow keys | Orbit and tilt around the camera focus. |
| R | Rotate the selected feature or group preview. |
| Escape | Clear the tile selection or cancel the current action. |

## Blueprints and object editing

The project browser's **+** menu creates Creature, Door, Encounter, Item,
Placeable, Sound, Store, Trigger, and Waypoint blueprints. Forms ask for a ResRef,
directory, and display name. Creatures also need a race and class; Items need a
base-item type. Continue editing in the new blueprint's workbench.

Focused editors cover creature appearance, classes, feats, spells, inventory,
and equipment, as well as item appearance and properties. Encounter **Spawns**
and Sound **Sounds** support adding and removing entries. In **Spawns**, toggle
the **Single** checkbox directly in the row to change Single Spawn.
CR is read-only and comes from the Creature blueprint. These edits support undo/redo and save in
both blueprints and areas. Spawn-point numbers identify positions in the area,
independently of this Creature list. Sound entries can
also be reordered by dragging.

In Creature **Classes**, **Add Class** adds a random unassigned class at level 1.
Use the inline class dropdown to choose any unassigned class while keeping its level;
the level steppers adjust it from 1 to 60. **×** removes the class. Removing or
replacing a class clears its known and prepared spells, including empty spell
slots. Undo restores the exact class, level, and spellbook. These edits author
class counts; they do not award level-up feats, skills, or hit points.

In Creature, container Item, Placeable, and Store inventories, select an item
and click the **minus** button to remove it. Undo restores its contents, position,
and original order, including Store category and infinite-stock status. Unequip
an equipped item before removing it. Inventory removal saves with the blueprint
or containing area.

To equip or replace gear, drag an inventory item onto the destination equipment
slot. Drag equipped gear back into the inventory to unequip it, or drag carried
items to rearrange them. The footprint outline marks the exact destination cells;
occupied or out-of-bounds drops leave the item unchanged. **Escape** cancels a drag.
The displaced item returns to the vacated inventory cell when
it fits, or the first available space. The entire swap is one undoable action;
insufficient space leaves both items unchanged.

For placed instances in an Area, select an inventory item and click the **pencil**
icon to open it in the Item editor. Occupied equipment slots have their own pencil
icon. The **left arrow** returns to the owner's inventory, including nested containers.
These edits use the Area's undo history and save inside its CAF; equipped visual
changes update the creature. Blueprint inventories do not offer this action.

Every Item workbench shows a live inventory icon and a separate 3D preview.
Non-armor items show their own model; armor uses a mannequin with **Male** and
**Female** controls. Drag the preview to rotate and scroll to zoom.
Armor opened through a humanoid creature starts from
a copy of that creature's appearance; other entry points use a human. Preview
controls never change the placed creature. Returning with the left arrow restores
the Area view and its camera. **Variables** is the last Item editor tab.
Each colorable appearance part has one palette button; open it to choose among
the part's cloth, leather, and metal color channels. The adjacent **×** button
resets that part's variation to 1; for the robe, it selects **None**. The Models
header has matching controls: its palette edits the item's six global color
channels, and its **×** resets all variations in one undoable action. Resets
preserve colors. Parts set to **Inherit** use the global colors; explicit
per-part colors remain unchanged. Both global and per-part edits support
undo/redo and update the icon and armor preview.
Armor parts are independent: **None** leaves that piece unset, allowing a single
shoulder pad. Creature body-part mirroring inherits a variation number and uses
the destination side's mesh.

**Save as New Blueprint** creates a copy of the selected object without changing
the original. Resource names must be unique for their type across project
directories. Creation supports undo/redo; close the new blueprint's editor tab
before undoing its creation. Undo and redo reject conflicting file changes.

**Update Blueprint References** replaces matching instances from a saved blueprint
in the **Current Area** or **Whole Module**, preserving their placement and
container positions. Applying to an open area clears its previous undo history
and leaves it modified for you to save. **Restore Original Files** restores
updates made to unopened documents; it does not restore the live area.

## Play preview

Open an area, wait for pending edits to finish, and press **F9**. On first use,
choose a Creature blueprint from the project tree. The project remembers this
choice. Click a walkable point in the viewport to spawn, or press **F9** or
**Escape** to cancel. Preview prepares navigation for the open area,
including unsaved edits. No separate module build is needed.

In a server workspace, the editor loads a private copy of the current area
and test creature from the server. Movement and item interactions stay local
and leave the authored area unchanged. Switching areas, a change to the
server's content revision, or a disconnect ends the preview.

Move with WASD or the controller's left stick, orbit with the right mouse button
or right stick, and zoom with the wheel, triggers, or shoulder buttons.
Pulling back gradually steepens the view. Hold **Shift + arrow keys** to pan
around the followed character and press **Home** to center the view again.
Home clears any leftover camera offset and stops at a solid wall if the
return path is blocked. These camera controls also work in live play.
In F9, Direct and Play, hold **Tab** to outline selectable ground items in
light blue. Hover over an item to highlight it and see its name. Unidentified
items show their base type. Moving the pointer away or opening an overlay
clears the name. You can hover or click up to 18 pixels from the item's
visible shape. Direct hits on other objects take priority.
Click the item to approach and pick it up. Keyboard/controller movement or a new
world click interrupts that action. When the actor has a pickup clip, it stops
within one world unit, faces the item and
plays the grab before transferring it. The return pose plays afterward.
The main-hand weapon stays equipped and is hidden during both poses. Movement
or another command cancels an unfinished grab. Cancelling after transfer keeps
the item. Actors without a pickup clip use an immediate transfer.
Left-click an area surface to request a path there. Press **I**, or open the
command palette with **Ctrl+Shift+P** and run **object.inventory.open**, to open
inventory. You can keep moving or click outside the panel to walk.
Drag the panel's top edge to move it.
The panel shows equipment slots and a
paged item grid using the items' actual icons and footprints. Drag a carried item
onto an equipment slot to equip it, or drag equipped gear into the pack to
unequip it, or move carried items within the pack. A translucent item follows the
pointer and a footprint outline marks the exact destination cells. Occupied or
out-of-bounds drops leave the item unchanged. Hover over an item to see its name.
The game pointer stays active over both panels and while dragging onto the map.
After F9 preview ends, use **Ctrl+J** to review inventory errors in **Output**.
You can also select a carried item and click a slot, or click equipped gear
to unequip it when no carried item is selected.

In F9, Direct and Play, right-click a backpack item, equipped slot or loot
item for actions. **Examine** shows the name, identification status and any
public description. Identified items can also show a specific description,
value in gold pieces and properties. **Escape** or a click outside dismisses
the menu or examination. You can still move while reading.

Choose **Equip** in the pack or **Unequip** on worn gear. Items that fit
more than one slot list the eligible destinations. **Drop** places the
item at your feet. To choose a spot, drag it onto the map. Loot offers
**Take** alongside **Examine**.

Right-click a stack in the backpack or loot panel and choose **Split Stack**.
Pick a quantity, choose **Place**, then click a free cell or a compatible
stack. You can click a page dot before placing. **Escape** cancels without
moving anything. To merge as many as will fit, drag one stack onto another.
Any excess stays in the original stack. **Take All** and drops onto the map
still move whole stacks.

Click a page dot or arrow to browse the pack or chest. You can drag across
either arrow on the way to the quickbar without changing pages.
To move an item between pages, drag it over the destination dot.
When the page opens, move the outline to the cells you want and release.
Press **Escape** during a drag to cancel it and keep inventory open.

Drag an item from your backpack or an equipment slot onto the map. Your
character walks within reach and bends down to set it there. Equipped gear
stays equipped until then, even with a full backpack. Steer away or click
another destination to cancel the walk. If the spot is unreachable, the item
stays where it was. Inventory is available only during play mode.

**I** or **Escape** closes inventory. **Alt+F9**, or **Escape** with inventory closed,
ends preview and restores the authored items, editor selection, and camera.
Preview items retain their identity through transfers, then are discarded on
exit. Hand equipment overlays the rig's authored draw channels on the continuing
base animation, commits at its weapon marker, and finishes the clip; unequipping
plays it backward. Unkeyed channels keep their base pose, including the legs.
Movement or another action
can interrupt it, preserving the equipment state already committed. Other slots
and creatures without draw clips change immediately. Combat,
encounters, general gameplay scripts, and gameplay persistence are not included.

### Item quickbar

In F9, Direct and Play, drag a potion or gear from the backpack or an
equipped slot onto the bar. The item stays in place. Hold **Shift** or
**Ctrl** while dragging to bind a different row. **Escape** cancels a drag.
Click a slot or press its key (**F1** through **F12**) to use, equip or
unequip the item. Right-click to clear the shortcut.

A shortcut follows one item across backpack pages and equipment slots.
The count tracks its stack. Consuming the last dose, dropping the item or
giving it away clears the slot. Changing characters or ending the session
clears the bar. Take an item from a container before assigning it.

Press **Ctrl+Shift+P** and run **Toggle Quickbar Auto-Hide**
(`quickbar.auto_hide`) in F9, Direct or Play. The command also works in
the terminal. It takes effect immediately and saves only the `auto_hide`
setting in your personal `quickbar.json`. Run it again to keep the bar visible.

With auto-hide enabled, move the pointer over the area where the bar
normally sits to reveal it. Holding a row modifier or dragging an item
also reveals it. Hotkeys work while hidden.

#### Changing the quickbar

Mods can ship [quickbar.json](ui/quickbar.json) with the client UI. To
override individual settings, put `quickbar.json` beside the client's
`preferences.json` and restart the client. On Linux this is normally
`~/.local/share/rollnw/client/quickbar.json`. For example, this layout
places six keys on the left edge with one extra row.

```json
{
  "keys": ["1", "2", "3", "4", "5", "6"],
  "rows": ["None", "Shift"],
  "edge": "left",
  "auto_hide": true,
  "reveal_dp": 8,
  "hide_ms": 450
}
```

- `enabled` turns the bar and its item shortcuts on or off.
- `keys` takes 1–12 distinct SDL key names. `rows` starts with `None` and
  accepts up to two distinct additional modifiers from `Shift`, `Ctrl` and
  `Alt`. Hold one modifier at a time. Avoid keys used by movement and menus.
- `preview_modifier` (default `Alt`), `preview_debug_key` (`F8`) and
  `preview_exit_key` (`F9`) take priority during active editor preview.
  The modifier uses the same names as the rows.
- `edge` accepts `bottom`, `top`, `left` or `right`. Set `auto_hide` to
  `true` to hide the bar when idle. `reveal_dp` adds a margin around its
  full footprint (1–96 density-independent pixels, default 8).
  `hide_ms` sets the delay before hiding (0–10000 ms, default 450).
  The client logs an invalid layout and keeps the previous settings.
- Edit [preview_inventory.rml](ui/preview_inventory.rml) to style the bar,
  slots, labels and worn state. The profile's
  [quickbar_item](../../lib/nw/smalls/scripts/nwn1/profile.smalls) chooses
  the action. See the [shortcut protocol](../../issues/live-loot.md#item-shortcuts)
  for the script return value and ownership rules.

### Playing The Missing Patrol

Build the client, server and tests with renderer support. From the repository
root, generate the small single-player project and launch a fresh live preview.
Use a full NWN installation for the models and animations.

```sh
(cd build/tests && ./rollnw_test --gtest_filter=GameplayNarrative.MissingPatrol)
./build/tools/client/rollnw-client --play build/tests/tmp/gameplay/missing_patrol --play-mode preview
```

Hold **Tab** to find the supply chest beside the scout. Click it to walk
over and open it. The chest and backpack can stay open while you move.
Click an item to take it, or drag between the grids to choose exact cells.
To rearrange the chest, drag an item over a chest page dot and release it
on the cells you want. This works even with a full backpack. **Escape**
cancels the drag.
**Take All** tries every page and leaves anything that does not fit.
An empty chest stays open without a message. Check **Output** (**Ctrl+J**)
for inventory and container errors.
Walking away closes just the chest. The spare short sword is separate from
the patrol sword you need for the quest.

Click the scout ahead of you. Choose **I'll go** to receive a dagger in your
right hand. Press **I** to see your gear. Click an equipped item to stow it,
or drag it to a free spot in your backpack. Drag it between cells to rearrange
the pack. The outline shows the cells the item will occupy. Drag the dagger
back to your right hand to draw it, or select it and click the hand slot.

Right-click the helmet and choose **Examine** to read its unidentified
description. Compare it with the identified dagger. Choose **Hide** or
**Show** on the helmet, chest piece, cloak or either hand item to change
the character's appearance for everyone. A muted blue background marks a
hidden slot. The icon stays in place and the item keeps its effects.
The choice follows the slot when you change gear.

Drag the dagger from your hand or backpack to a spot on the street.
Your character walks over and bends down to place it there. **I** or
**Escape** closes the window. You can walk and steer with inventory open.
Hold **Tab** to locate the dagger, hover to see its name, then click to
recover it. Equip it again before fighting.

Turn around and follow the street south. A storm rolls in on the module clock.
Hover a living wolf for a red outline and the attack cursor. Click once to
approach and keep fighting. When your target dies, you automatically approach
and attack the nearest living hostile in the area of interest. Combat stops
when none remain. A melee swing takes half a second to land.
Click the ground during the windup to break off before contact. Damage numbers
rise above the target when the blow lands. Living creatures block movement.
You can walk over defeated wolves.
**Ctrl-click** or **Shift-click** forces an attack on a neutral creature.
The lower left shows health, target HP and the last three results. A miss and a hit
that dealt zero damage have different messages.

Clear the three wolves. Hold **Tab** to outline loot in light blue. The
northern wolf leaves a lootable body with a dagger. The southern wolf
leaves a pouch with a short sword after five seconds. The third wolf
disappears after five seconds. Click **Remains** to approach and open
the loot panel. Click an item, drag it into your pack, or use **Take All**.
An empty pouch vanishes immediately. The emptied body lasts five seconds.

Look south along the street, just beyond the last wolf. Hover over the
sword to see its name and click it to approach. The sword enters your pack
when the grab finishes. Wait for **Item recovered**.
Press **J** to check your objectives. You can equip the sword or leave it in
your pack. Click the scout to walk back and show the sword. After the report,
talk again for the epilogue.

If you fall, choose **Respawn** to return near the scout at full health.
You keep your gear and quest progress. **Wait for Resurrection** leaves the
world running and keeps **Respawn** available. If a DM or script restores
your health, the prompt clears and you can move again. This adventure uses
the live preview server. F9 applies the same [container rules](../../issues/live-loot.md)
to a copy of the authored area contents. Direct starts near the patrol
sword and has a supply chest nearby for testing.

The [encounter script](../../tests/gameplay/patrol.smalls) owns the quest,
target selection and completion checks. The [combat notes](../../issues/live-patrol-combat.md)
cover server authority, presentation and remaining timing limits.

### Replaying the scout conversation

Run these commands from the repository root after building the client, server and tests.

```sh
(cd build/tests && ./rollnw_test --gtest_filter='GameplayNarrative.ScoutAtTheGate')
./build/tools/client/rollnw-client --play build/tests/tmp/gameplay/scout_gate --play-mode preview
```

The three-by-three block runs a 26-second weather loop. Watch the sky cloud
over and the street darken. Rain peaks at 9 seconds and mixes with snow by 13 seconds.
Snow peaks at 17 seconds. The sky clears while the paving is still wet.
To hold a blizzard during a conversation, press Backtick, enter
`area.weather snow:1` and press Backtick again. The conversation stays open.
Use `area.weather auto` to rejoin the [area forecast](../../lib/nw/render/docs/weather.md#try-it).

Click the scout ahead of you. The first reply shows why it is locked. Click
**Teach me** or press **2**. Finish the exchange, click the ground to walk
away, then click the scout again. Your character walks back and faces the
scout before the greeting starts. An idle scout turns to meet your gaze.
Clicking elsewhere on the ground cancels the approach. Give the signal and
press **J** to see which objectives belong to you, your party and the world.

Keys **1** through **9** select the corresponding numbered replies. Locked
choices keep their numbers. Scroll for longer speeches or lists of replies.

Press **H** during or after a conversation, or click **History** while
speaking. The log opens at the latest line. Scroll up to read earlier lines.
**H** or **Escape** returns you to play without selecting a reply or leaving
the conversation. The log holds its place while you read. Reopen it to see
anything said in the meantime.

Your client keeps the last 48 spoken lines from this session, including
replies confirmed by the server and final words from the speaker. Switching
characters or leaving the session clears the log.

In a shared session, click a nearby NPC who is already speaking to another
player to listen. **Escape** stops listening. Only the controller can choose
replies or end the conversation for everyone. See the
[N1 authoring notes](../../issues/narrative-plot-and-dialogue-architecture.md#existing-dialog-authoring)
for reply labels, lock reasons, private conversations and journal scripts.

### Multilingual dialogue

For Chinese, Arabic and other scripts, install PangoCairo 1.46 or newer with
its development files and pkg-config before configuring the client. The
machine running the game also needs fonts covering the scripts in the
module, such as Noto Sans CJK and Noto Sans Arabic. The client shapes UTF-8
dialogue and objective names using those fonts. Arabic replies put their
numbers on the right. Builds without PangoCairo use the bundled RmlUi fonts
and lack this shaping and fallback. The server supplies the authored text
to all participants. Interface labels such as **Leave** are still in English.

### Replaying camera regressions

With the client and tests built, run the following from the repository root.
The tests generate two playable 3×3 city blocks using the stock NWN tileset.
The street checks a full turn above the buildings. The gate checks wall
contact, recentering and a low orbit.

For a playtest with the camera controls untouched, see the
[camera movement design note](../../issues/camera-collision-and-physics-hulls.md#how-much-should-the-camera-move-near-a-building).

```sh
(cd build/tests && ./rollnw_test --gtest_filter='GameplayCameraTest.*')
./build/tools/client/rollnw-client --play build/tests/tmp/gameplay/camera_street --play-mode preview
./build/tools/client/rollnw-client --play build/tests/tmp/gameplay/camera_gate --play-mode preview
```

To add a scene, pass an area and a spawn position to `write_gameplay_module`
in `tests/gameplay_module.hpp`. Use a unique directory under `tmp/gameplay`.
The test rewrites the project resources on each run.

## Command-line import

```sh
rollnw-client import "/path/to/example.mod" ./example-project
```

Import converts supported authored resources to native JSON, including combined
CAF areas, and copies assets unchanged. There is no legacy output option.
Auxiliary legacy resources without a native converter are retained as source
material but cannot be opened through the server. If the destination is omitted,
it defaults to the module name in the current directory. Relative paths are resolved from the
working directory; quote paths containing spaces.

Unlike the Home import workflow, command-line import can update an existing
destination in place. On success, its manifest selects the native module file
and preserves other settings. Partial output stays available for diagnosis on
failure. Import does not remove stale or unrelated files, so use a new or empty
directory for a clean import.

Run `rollnw-client --help` for CLI usage, or `--version` and `--build-info` to
identify the build. Keep the executable with its packaged assets when moving
an installation.

## Current limits

- Editing does not yet cover every object field or NWToolset workflow.
- In the editor, area drops create new instances from blueprints. Live play
  supports ground pickup and the same **I** inventory grid as F9. The server
  owns the live inventory and validates equipment changes.
- Save All saves open modified native documents. It is not autosave or a
  project-wide export, and binary resources are not overwritten with JSON.

## Screenshots

[![Module viewer showing project resources, area maps, and module details](screenshots/module_view_2026_08_12.png)](screenshots/module_view_2026_08_12.png)

[![Area viewer showing a rendered area and its placed-object list](screenshots/area_view_2026_08_12.png)](screenshots/area_view_2026_08_12.png)

[![Creature blueprint preview and workbench](screenshots/creature_view_2026_08_12.png)](screenshots/creature_view_2026_08_12.png)

## Development

The client uses SDL, RmlUi, Smalls, and the shared rollnw renderer. UI actions,
shortcuts, and scripts share command handlers and document undo history.

- [Application entry and lifecycle](client_application.cpp)
- [Commands and document transactions](docs/transactions.md)
- [UI subsystem](../ui/README.md) and [RmlUi/Smalls binding](../ui/docs/rml_smalls.md)
- [Shared renderer](../../lib/nw/render/README.md)
