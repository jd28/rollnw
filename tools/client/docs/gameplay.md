# Play a module

In the [client launcher](../README.md), choose **Play → Local**. Select an
installed module or use **Browse Project...** for a project folder.
Click **Play**. The client starts a local server and prepares navigation.
For a legacy `.mod` file, [import it in Build](editing.md#make-your-first-edit) first.

Click the ground to walk. Click an object to approach it and interact.
Point at a creature to see a soft glow. Enemies glow red. Your character,
allies and neutral creatures glow warm white. Loot stays light blue.
Use **Ctrl+Shift+Q** to return to the launcher.

## Controls at a glance

| Action | Default controls |
| --- | --- |
| Walk forward or back | W or S, or the left stick |
| Turn left or right | A or D |
| Step sideways | Q or E |
| Look around | Arrow keys, right mouse drag or the right stick |
| Pan and recenter | Shift + arrow keys to pan, Home to recenter |
| Zoom | Mouse wheel, controller triggers or shoulder buttons |
| [Find items and containers](#inventory-and-loot) | Hold Tab |
| Open or close your backpack | I |
| [Activate a shortcut](#item-quickbar) | F1 through F12 |
| [Review dialogue and objectives](#conversations-and-journal) | H for history, J for the journal |
| Check an error | Ctrl+J for Output |
| Find a command | Ctrl+Shift+P |

Movement, camera controls, items and [spell targeting](#target-a-spell)
also work in [F9 preview](editing.md#play-preview).
Use Play or Direct for combat, dialogue and quests. [Adjust the interface size
and shortcut keys](settings.md).

## Join a game

Choose **Play → Join Server**. For the [standalone server](../../server/README.md)
on this computer, enter `127.0.0.1:5121` and click **Connect**. Use the
port the server reports if it differs. Joining skips
local navigation preparation.

## Inventory and loot

**Find an item.** Hold **Tab** for light blue outlines. Point at an item
to read its name. Unidentified items show their base type. Click to walk
over and pick it up. Steering away or choosing another destination cancels
an unfinished pickup.

**Open a container.** Click a chest or lootable remains. Click an item
to take it, drag it to specific cells, or choose **Take All**. This checks
every page and leaves anything that won't fit. Walking away closes the
container. You can keep moving with your backpack open.

**Move between pages.** Click an arrow or dot to browse. While dragging,
pause over a page dot to switch pages, then release on the outlined cells.
Crossing an arrow during a drag leaves the page alone. **Escape** cancels
the drag and keeps the inventory open.

**Split or merge a stack.** Right-click a stack and choose **Split Stack**.
Choose a quantity, click **Place**, then click a free cell or compatible
stack. You can change pages before placing. To merge directly, drag one
stack onto another. Excess items stay in the original stack.

### Equip, use or drop an item

Right-click an item for available actions. **Examine** shows what your
character knows. Use **Escape** to dismiss the menu or description.

- **Equip** lets you choose a compatible slot. You can also select an item
  and click the slot, or drag it there. Click worn gear with nothing
  selected to stow it, or choose **Unequip**.
- **Hide** and **Show** change how everyone sees the gear in that slot.
  The item keeps its effects. A hidden slot has a muted background and
  offers **Show** even after you replace the item.
- **Use** drinks a healing potion. With the NWN1 profile, a full-health
  character keeps the dose. Check **Output** for the reason. After use,
  your character can resume an attack or a walk to a clicked destination.
- **Drop** puts the item at your feet. To choose another spot, drag carried
  or equipped gear onto the map. You walk there before placing it. A
  cancelled walk or unreachable spot leaves the item in place. Dropping
  moves a whole stack.

## Item quickbar

1. Drag an item from your backpack or an equipment slot onto the bar.
   Take loot into your pack first. Hold **Shift** or **Ctrl** to assign
   a shortcut on either extra row.
2. Click the slot or press **F1** through **F12** with the same modifier
   to use, equip or stow that item. Right-click to clear the shortcut.
3. To toggle auto-hide, press **Ctrl+Shift+P** and run **Toggle Quickbar
   Auto-Hide** (`quickbar.auto_hide`). This preference survives a restart.

Move the pointer where the bar usually sits, hold a row modifier or drag
an item to reveal a hidden bar. The keys still work while it's hidden.

A shortcut follows the item between pages and equipment slots and shows
its stack count. Losing the item or using the last dose clears the slot.
Switching characters or leaving the session clears all bindings.

## Target a spell

In [The Missing Patrol](playtests.md#playing-the-missing-patrol), click
a spell icon or press its key, then click the target. The number on the
icon shows how many casts remain. Items keep their slots, so check the
key labels if you've bound an item.

| Default key | Spell | Target |
| --- | --- | --- |
| **F1** | Magic Missile (3 casts) | Click a living enemy. Two bolts launch a tenth of a second apart. |
| **F2** | Cure Light Wounds (2 casts) | Click yourself or a living ally. The recruit walks into reach to heal. |
| **F3** | Fireball (6 casts) | Click the ground. The orange circle shows the 5 m blast. Only enemies can take damage. |
| **F4** | Mage Armor (3 casts) | Click yourself or a living ally for 18 seconds of protection. |

Red rings mark exposed enemies. A wolf can run out of the circle or
into it before the fireball lands. The blast stays where you clicked.

Mage Armor takes effect when the rings appear, while the caster's hands
are still lit. It grants +1 each to armor, deflection, dodge and natural armor.
Stronger bonuses of the same type take precedence, except dodge bonuses
which add together. The rings fade while the protection stays active.
A flash above the recipient marks the end. Recasting refreshes the duration.

Timed spells on your character appear in the upper left, even when the
quickbar hides. A gold line under each icon shrinks as time runs out.
The border and line turn amber for the last fifth of the spell. Pausing
freezes the countdown. A dispel removes the icon with the bonus.

Press **Escape**, right-click or press the same key to cancel targeting.
Moving before release interrupts the cast and keeps the charge. You can
move as soon as the first missile launches. Healing a target at full
health keeps the charge. Check the log for damage and healing.

## Combat and recovery

Point at a hostile creature to see the attack cursor. Click once to approach
and attack. When the target dies, you move on to the nearest living hostile
in range. Click the ground to break off. **Ctrl-click** or **Shift-click**
forces an attack on a neutral creature.

Check your health, the target's health and recent results in the lower left.
A miss and a hit that dealt no damage have different messages. Hold **Tab**
after a fight to find lootable bodies and bags. Their contents and how long
they remain depend on the module and profile.

If you fall, **Wait for Resurrection** keeps the world running. You can
still choose **Respawn**. The module determines where you return.

## Conversations and journal

Click a speaker to approach. Choose a reply with the mouse or press its
number (**1** through **9**). Locked replies keep their numbers. Scroll
to read longer speeches and lists of choices.

- **H** or **History** opens the last 48 spoken lines from this session,
  including your confirmed replies. Press **H** or **Escape** to return
  without selecting a reply. Changing characters clears the history.
- **J** opens the journal with personal, party and world objectives.
- To listen to a shared conversation, click the nearby speaker. Only the
  player leading the exchange chooses replies. **Escape** stops listening.

## DM controls

Choose **Direct** to start a local session, or **Direct → Join Server**
and **Connect as DM** to request the role on a running server.

- **Ctrl+B** toggles the area list.
- **Space** pauses or resumes the session outside conversations.
- **Ctrl+Shift+P** opens the command palette. Choose **DM: Jump to Point**
  (`dm.jump`), then click the ground. Right-click or press **Escape** to cancel.
