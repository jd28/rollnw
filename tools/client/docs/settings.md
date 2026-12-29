# Display and shortcuts

[Client overview](../README.md) · [Play controls](gameplay.md#controls-at-a-glance) · [Editor shortcuts](editing.md#workspace)

## Change the interface size

The client follows your display scale. To set a different size, set
`ROLLNW_TOOLSET_UI_SCALE` before launch. For example, use `1.5` for 150%
of the base size. The client accepts values from `0.5` to `4.0` and falls
back to the display scale for invalid values. Remove the override to follow
the display again.

On Linux or macOS, try it for one launch.

```sh
ROLLNW_TOOLSET_UI_SCALE=1.5 rollnw-client
```

In Windows PowerShell, set it for the current terminal session.

```powershell
$env:ROLLNW_TOOLSET_UI_SCALE = "1.5"
rollnw-client
```

## Change the quickbar

To keep the bar visible, [turn off auto-hide](gameplay.md#item-quickbar).
For other changes, create `quickbar.json` beside `preferences.json` and
restart the client. On Linux the usual location is
`~/.local/share/rollnw/client/quickbar.json`. You only need to include
settings you want to change.

This example puts six keys on the left with an extra Shift row.

```json
{
  "keys": ["1", "2", "3", "4", "5", "6"],
  "rows": ["None", "Shift"],
  "edge": "left",
  "auto_hide": false
}
```

Number keys select replies during conversations. Choose keys that leave
other movement and menu shortcuts available.

| Setting | Accepted values |
| --- | --- |
| `enabled` | `true` or `false` for both the bar and its shortcuts |
| `keys` | 1–12 different SDL key names. Defaults to F1 through F12. |
| `rows` | Start with `None`. Add up to two distinct modifiers from `Shift`, `Ctrl` and `Alt`. |
| `edge` | `bottom` (default), `top`, `left` or `right` |
| `auto_hide` | `false` (default) or `true` |
| `reveal_dp` | Extra margin around the bar, 1–96 density-independent pixels. Defaults to 8. |
| `hide_ms` | Delay before hiding, 0–10000 milliseconds. Defaults to 450. |

In an active editor preview, `preview_modifier` (default `Alt`) combines
with `preview_debug_key` (`F8`) or `preview_exit_key` (`F9`). These take
priority over the bar. Use distinct keys and a modifier from the row list.

An invalid layout leaves the previous settings in effect and logs an error.
Compare your file with the [shipped defaults](../ui/quickbar.json). Mods
can also change the [bar layout and style](../ui/preview_inventory.rml).
The [item shortcut rules](../../../issues/live-loot.md#item-shortcuts) explain
how a profile picks an action.

## Multilingual dialogue

If text is missing, check that you have fonts for the module's languages.
Noto Sans CJK and Noto Sans Arabic are two examples. Builds with PangoCairo
shape dialogue and objective names using system fonts. Arabic reply numbers
appear on the right. Interface labels such as **Leave** remain in English.

For a source build, install pkg-config and the development files for
PangoCairo 1.46 or newer before configuring CMake. Other builds use the
bundled RmlUi fonts with limited script support.
