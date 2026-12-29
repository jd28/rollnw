# Client UI runtime

To change what a player sees, start with the [inventory and quickbar
layout](../client/ui/preview_inventory.rml). For user preferences, see
[display and shortcuts](../client/docs/settings.md).

For a new control, follow the event from RmlUi through a Smalls handler
to the client command. The widget may change its appearance directly.
Use a command to change a document so validation and undo still apply.

- [Add a button](runtime.md#buttons) or [display a long list](runtime.md#virtual-lists).
- [Connect Smalls handlers](docs/rml_smalls.md) and [send edits](runtime.md#mutation-rule).
- [Find focused tests](runtime.md#tests) for UI behavior.

## Where to look

- [UI events and data](runtime.md) describes the boundary between the
  document and the game.
- [Document transactions](../client/docs/transactions.md) covers undo and
  save behavior.
- [Failure handling](runtime.md#failure-behavior) lists the diagnostics
  available when a binding fails.
