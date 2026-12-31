# Edit a module

Choose **Build** in the [client launcher](../README.md). For a project you
already imported, use **Open Project...** or **Recent Projects**.

## Make your first edit

1. Choose **Import Module...** and select a `.mod` file. Choose a parent
   folder and click **Import**. The client creates a project named after
   the module. It leaves the original file alone and refuses to overwrite
   an existing folder.
2. Open an area from the project browser. Select an object in the
   viewport or the placed-object list. The **Details** panel shows its
   editable properties.
3. Change a numeric property. Press **Enter** or leave the field to apply
   the edit. **Escape** cancels typing. **Ctrl+Z** undoes an applied edit.
4. Try the area in [F9 preview](#play-preview). Back in the editor,
   press **Ctrl+S** to save the document.

Import prepares navigation for all five NWN1 creature sizes. Wait for it
to finish before quitting. If it fails, check `import.log` in the project
folder. You can also [import from a terminal](#command-line-import).

## Workspace

An area opens in the pinned Area tab. Opening another area reuses that
tab and prompts you about unsaved changes. Other resources open in
separate tabs, each with its own undo history.

| Action | Shortcut |
| --- | --- |
| Search the command palette | Ctrl+Shift+P |
| Save the active document | Ctrl+S |
| Save all modified open documents | Ctrl+Shift+S |
| Close the active closable tab | Ctrl+W |
| Undo or redo | Ctrl+Z or Ctrl+Y |
| Show the project or areas sidebar | Ctrl+B |
| Toggle properties or the tile palette | Ctrl+Shift+E |
| Show Output, including errors | Ctrl+J |
| Open or close the terminal | Backtick |

The tree hides Git metadata and respects nested `.gitignore` files and
`!` exceptions. Matching is case-sensitive and works without Git.

### Save and close

The toolset saves areas as combined CAF files and blueprints as JSON.
**Save All** only covers modified open documents. A failed save leaves
the affected document open and marked as modified. Other saves continue.

When you close a modified document, choose **Save**, **Discard** or **Cancel**.
Save or discard pending changes before switching projects. For a shared
workspace, see [connecting to the server](../../server/DEVELOPMENT.md#build-and-run).

## Play preview

Press **F9** in an open area after pending edits finish. The first time,
choose a Creature blueprint from the tree. The project remembers your
choice. Click walkable ground to spawn, or press **F9** or **Escape** to
cancel placement.

The editor prepares navigation for a private copy of the area, including
unsaved edits. Try [movement, inventory, shortcuts and spell targeting](gameplay.md).
**Alt+F8** toggles navigation debugging. **Alt+F9** returns to the editor
and restores its camera, selection and items. With inventory closed and
no spell selected, **Escape** also ends preview.

Switching areas, a server revision change or a disconnect ends preview.
Use [Play](gameplay.md) for combat, conversations and gameplay scripts.

## Editing areas

Choose **Area** in the project browser's **+** menu or search for **New
Area...** in the command palette. Enter the resource name (ResRef),
directory, display name, tileset and dimensions. Each dimension can be
2–32 tiles. **Delete Area...** permanently removes the active native area.
You cannot undo this command.

### Place objects

Drag a Creature, Placeable or Item blueprint from the tree into the
viewport. Creatures need walkable ground. You can place items and
placeables at a chosen height inside the area. Doors snap to compatible
unoccupied hooks.

You can move, duplicate or delete placed objects, including stores,
triggers, waypoints, encounters and sounds. Undo and redo apply to
the area. Opening a different area or using **Reload** restarts the scene.

- **Encounter spawn points.** Select the encounter and Shift-click walkable
  ground. Select a numbered marker to move it. **Ctrl + mouse wheel**
  rotates it in 15-degree steps. **Delete** removes it and renumbers the
  remaining points in saved order. Only the selected encounter shows markers.
- **Sound radius.** Select a sound and turn the wheel to change its maximum
  radius.
- **Numeric fields.** Use **+** or **−** for individual steps. For whole
  numbers, type or use the up and down keys, then press **Enter**.

### Terrain and tiles

Open **Tiles** to paint terrain, features, groups, elevation or crossers.
The preview shows the proposed placement. Crossers go on tile edges.
Replacing or erasing a group affects its entire footprint and attached
doors. Undo restores them together. Check **Output** if placement fails.

| Action | Input |
| --- | --- |
| Paint or raise with Raise/Lower | Left click or drag |
| Select a tile or its whole group | Shift + left click |
| Cycle compatible variations | Shift + right click |
| Orbit or lower with Raise/Lower | Right drag |
| Pan or zoom | Middle drag or mouse wheel |
| Move the camera | W, A, S, D |
| Move down or up | Q or E |
| Orbit and tilt | Arrow keys |
| Rotate a feature or group preview | R |
| Cancel an action or clear the selection | Escape |

### Change a pool

Choose **Tiles → Liquids** and click an exposed pool. The outline marks
connected tiles. Select water, glacial water, silt, blood, slime, crusted
lava or flowing lava. Both lava styles light nearby objects when area
lights are enabled.

**Custom color** previews a tint on the liquid and its glow. Choose
**Apply** or **Cancel**. Select the same preset to clear the tint or
**Restore original** to return to the tileset surface.

This changes existing surfaces only. Shape, height and walkability stay
the same. Pools on the same tile share a material. Native CAF files retain
the override. Exporting to the stock NWN ARE format loses it.

## Area weather

Use **Properties → Weather** to set rain, snow and lightning chances,
wind, lighting, shadows and fog. In an imported exterior, a **Snow Chance**
of 45 means a 45% chance of snow each time the engine generates weather.
It chooses intensity separately. **Wind Power** sets the base wind to
None, Weak or Strong. Storms can increase it. An explicit
[native weather track](../../../lib/nw/render/docs/weather.md) takes priority.

### Local weather commands

To try conditions without changing the area, search the editor command
palette for weather, or open the terminal with **Backtick** in the editor
or live play. Run one command at a time.

| Effect | Command |
| --- | --- |
| Light rain | `area.weather.rain 0.15` |
| Blizzard | `area.weather.snow 1` |
| Half-strength wind toward negative X and positive Y | `area.weather.wind -0.3 0.4` |
| Still air | `area.weather.wind 0 0` |
| Release only the wind override | `area.weather.wind auto` |
| Clear skies | `area.weather.clear` |
| Switch between clear and previous conditions | `area.weather.toggle` |
| Return to the area's weather | `area.weather.auto` |

Rain and snow accept 0 to 1 and default to 0.5.

### Lighting colors

Click a swatch under **Lighting**. Use the hue strip and color square,
enter RGB values from 0 to 255 or enter six hex digits such as `#687E91`.
**Original** restores the starting color. **Apply** records one edit.
**Cancel**, **Escape** or a click outside discards the preview. A stored
`#000000` selects the viewer's fallback color.

Cycling exteriors use the module's clock settings. The editor runs its
own clock while the area tab is active. Live play follows the server.
At two real minutes per game hour, a day takes 48 minutes.

- `area.set_time 13.5` pauses at 1:30 pm. Both 0 and 24 mean midnight.
- `area.toggle_time` resumes the clock at the module rate.
- **Sun Shadows** and **Moon Shadows** control moving shadows independently.
  **Toggle Area Fog** shows the area's fog.

## Blueprints and object editing

Use the project browser's **+** menu to create a Creature, Door, Encounter,
Item, Placeable, Sound, Store, Trigger or Waypoint blueprint. Set a unique
ResRef for its type, a directory and a display name. Creatures also need
a race and class. Items need a base type.

### Edit a creature or collection

- In **Classes**, **Add Class** picks an unassigned class at level 1.
  Change it in the dropdown or adjust the level from 1 to 60. Removing
  or replacing a class clears its spells and slots. Undo restores them.
  Changing levels here does not award feats, skills or hit points.
- In encounter **Spawns**, add or remove creatures and toggle **Single**
  per row. The creature blueprint supplies the read-only challenge rating.
  The numbers in the area identify spawn positions.
- In **Sounds**, add or remove entries or drag to reorder them.

### Edit an inventory

Drag carried gear onto an equipment slot to equip or replace it. Drag it
back into the grid to unequip. A displaced item returns to the vacated
cells if it fits, then tries the first free space. If there is no room,
both items stay put. **Escape** cancels a drag.

Select a carried item and click **−** to remove it from a creature,
container, placeable or store. Unequip worn items first. Undo restores
the contents, position and order, including store category and stock settings.

For a placed instance, select the item and click the **pencil** or use
the pencil on an occupied equipment slot. The **left arrow** returns
to the owner, even inside nested containers. Changes belong to the area
and save in its CAF file. This action is available only for placed instances.

### Preview equipment

The Item editor shows an inventory icon and a 3D preview. Drag to rotate
and scroll to zoom. Armor uses a mannequin with **Male** and **Female**
controls. It starts with a copy of the selected humanoid's appearance
or a human by default. Preview controls leave the creature unchanged.

- The **Models** palette sets the six global colors. A part's palette
  overrides those colors. Choose **Inherit** to use the global colors.
- **×** resets a part to variation 1 or a robe to **None**. The **Models**
  reset handles every part in one undoable edit and preserves colors.
- Set a part to **None** to leave it unset. Mirroring a body part uses
  the variation number with the destination side's mesh.

### Copy or update a blueprint

**Save as New Blueprint** leaves the original alone. Close the new tab
before undoing creation. Conflicting file changes prevent undo or redo.

**Update Blueprint References** replaces matching instances in the
**Current Area** or **Whole Module** while keeping their positions.
**This clears the open area's undo history.** Save the updated open area
yourself. **Restore Original Files** only restores unopened documents.

## Command-line import

```sh
rollnw-client import "/path/to/example.mod" ./example-project
rollnw-client --module ./example-project
```

The first command converts supported resources to native JSON, copies
assets and keeps unsupported legacy resources as source material. The
second opens the project for editing. Omit the destination to use the
module name under the current working directory.

**Command-line import can update an existing folder.** It preserves other
manifest settings and leaves unrelated or stale files in place. Use a new
directory for a clean import. Partial output remains available after a failure.

## Screenshots

[![Project browser with area maps and module details](../screenshots/module_view_2026_08_12.png)](../screenshots/module_view_2026_08_12.png)

[![Area viewport and placed-object list](../screenshots/area_view_2026_08_12.png)](../screenshots/area_view_2026_08_12.png)

[![Creature blueprint and workbench](../screenshots/creature_view_2026_08_12.png)](../screenshots/creature_view_2026_08_12.png)
