# Functional gameplay UI

Track player-facing UI that lets us test a mechanic while its design is still
open. Keep the working interactions when replacing a screen. Record the
playtest or review that settles its design before moving it off this list.

Send action feedback to the log. Keep messages out of the panels so the
controls stay in place. The inventory and container panels use **Output**
(**Ctrl+J**) for failed actions. Taking all from an empty container is silent.

## Confirmed during playtesting

### Death, respawn and resurrection

The December 22 Missing Patrol playtest confirmed that the current prompt is
useful for testing. After the fall, **Respawn** returns the player at full HP.
**Wait for Resurrection** shrinks the prompt and leaves respawn available.

- Show which choices the module allows, what respawning costs and where the
  player will return. Make it clear when help from another character is possible.
- Distinguish returning at a spawn point from being revived where the player
  fell. Let the module or profile script choose the resurrection effects,
  sound and timing. Keep the server responsible for health and placement.
- Play through both outcomes, including a rejected request and a revival
  while waiting. Check that the player can tell when they regain control.

See the [current server behavior](../tools/server/DEVELOPMENT.md#player-death-and-respawn)
and [live HUD](../tools/client/ui/live_play_hud.rml).

## Candidates for the next UI review

These screens work today. The questions below are suggestions for the next
[Missing Patrol playtest](../tools/client/docs/playtests.md#playing-the-missing-patrol).

| UI | What works | What to check in play |
| --- | --- | --- |
| Combat HUD | Player and target HP, recent results and floating damage | Can you tell which wolf you are fighting after a kill and notice low health without reading the combat log? |
| [Inventory and equipment](../tools/client/ui/preview_inventory.rml) | Backpack, equipment slots, drag and drop, movement with the panel open | Can you see where the dagger fits, why a move failed and that dragging it onto the map places it there after an approach? |
| [Spell targeting](../tools/client/docs/gameplay.md#target-a-spell) | The first free slot shows the spell icon and remaining casts. The profile’s magic cursor marks targeting. | Is the spell easy to find after moving an item onto its shortcut? Can players tell which targets are valid? |
| [Item quickbar](../tools/client/docs/gameplay.md#item-quickbar) | Assign carried gear and potions, use three shortcut rows, reveal the bar by hovering over its usual position | Can you find the hidden bar after talking to the scout and use a potion while fighting a wolf? |
| Journal | Objectives, progress and completion | Can you tell what to do next and whom to return to without reading internal quest tags? |
| Conversation and history | Replies, locked choices, observers and previous lines | Can you distinguish listening from choosing a reply and return to the current turn after reviewing history? |
| Item actions and Examine | Right-click a carried, equipped or loot item for available actions and profile-filtered details | Can you tell which hand will receive a weapon, which item is unidentified and how to return to inventory? |
| Potion use | Right-click Use, drink animation, healing burst, sound and log | Can you tell when the dose is spent, what interrupted a drink and how many doses remain? |
| Containers and remains | Shared grid, page controls, Take All and take-only NPC loot | Can you tell which bodies or bags hold loot, whether you can deposit items, and why the panel closed? |
| Ground items | Tab and hover highlights, item names and pickup feedback | In a crowded scene, can you tell which item a click will collect and when it enters your pack? |

Check shared item interactions in F9, Direct and Play. Use server-backed play
for combat, death and quest progression. Keep editor and DM tools out of this
list unless players encounter them during ordinary play.
