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
| F9 | Enter or leave play preview. |

Saving supports native CAF areas and JSON blueprints. Closing modified documents
or quitting offers Save, Discard, or Cancel. Failed saves keep the affected
documents open and modified; Save All still attempts the other documents.
Save or discard your changes before opening another project or module.

## Previewing area weather

Open **Properties → Weather** to preview an area's weather locally. Choose
**Rain** or **Snow** and drag the intensity slider. **Clear** switches to
clear skies. Click it again to restore the previous preview. **Auto** follows
the area's forecast. Switching tabs preserves your preview. These controls
leave the saved area and undo history unchanged.

**Forecast now** shows current rain and snow intensity and wind strength.
During a local preview, the top line shows what you see in the viewport.
The forecast continues underneath. **Chance preview** means a changed draft
is temporarily driving the effect. Wind strength includes any storm boost or
local wind override.

Below **Local preview**, the saved settings include rain, snow and lightning
chances, wind power, day/night, lighting, shadows, fog and colors. **Wind
Power** sets the NWN forecast's base wind to None, Weak or Strong. Storms
can increase that base wind. Use **Auto** to see the forecast after editing.

Selecting **Rain Chance** or **Snow Chance** leaves the weather and fog alone.
Type a different value from 0 to 100 or use the arrow keys to preview that
intensity. Returning to the original number restores the previous weather.
Enter or leaving the field applies the chance. Escape cancels.
The viewport then returns to Auto or your previous preview.

For example, typing 45 previews snow at 45% strength. In Auto, a saved
value of 45 gives snow a 45% chance in each two-minute forecast. Storm
strength is rolled separately, so you may see clear skies after applying
the edit. An explicit native weather track takes priority over these chances.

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
**Escape** to cancel.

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
Hover over a visible ground item to highlight it. The highlight follows camera
movement and clears when the pointer leaves the item or an overlay captures input.
Click the item to approach and pick it up. Keyboard/controller movement or a new
world click interrupts that action. When the actor has a pickup clip, it stops
within one world unit, faces the item and
plays the grab before transferring it. The return pose plays afterward. Movement
or another command cancels an unfinished grab; cancelling after transfer keeps
the item. Actors without a pickup clip use an immediate transfer.
Left-click an area surface to request a path there. Press **I**, or open the
command palette with **Ctrl+Shift+P** and run **object.inventory.open**, to open
inventory. Opening it stops the actor. Drag the panel's top edge to move it.
The panel shows equipment slots and a
paged item grid using the items' actual icons and footprints. Drag a carried item
onto an equipment slot to equip it, or drag equipped gear into the pack to
unequip it, or move carried items within the pack. A translucent item follows the
pointer and a footprint outline marks the exact destination cells. Occupied or
out-of-bounds drops leave the item unchanged. Hover over an item to see its name.
Dropping elsewhere cancels the drag. You can also select
a carried item and click a slot, or click equipped gear to unequip it when no
carried item is selected. Select a carried item and press **Delete** to drop it
at the actor's current walkable position. Use **< / >** to cycle pack pages.
Failed requests leave ownership unchanged; equipment follows the current gameplay
rules. The inventory command is available only during play mode.

**I** or **Escape** closes inventory. **F9**, or **Escape** with inventory closed,
ends preview and restores the authored items, editor selection, and camera.
Preview items retain their identity through transfers, then are discarded on
exit. Hand equipment overlays the rig's authored draw channels on the continuing
base animation, commits at its weapon marker, and finishes the clip; unequipping
plays it backward. Unkeyed channels keep their base pose, including the legs.
Movement or another action
can interrupt it, preserving the equipment state already committed. Other slots
and creatures without draw clips change immediately. Combat,
encounters, general gameplay scripts, and gameplay persistence are not included.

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
- Moving inventory Items into the world and picking up ground Items are not
  supported. Area drops create new instances from blueprints.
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
