> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../server-client-plan.md).

<a id="server-editor-demo-regressions"></a>

<a id="legacy-retained-record-server-editor-demo-regressions"></a>

### Retained record: server-editor-demo-regressions

<a id="legacy-two-client-editor-demo-shell-regressions-and-missing-workspace"></a>

# Two-client editor demo: shell regressions and missing workspace

Status: repairs in progress after the 2026-10-26 hands-on attempt. Parent:
[editor protocol migration](../server-editor-protocol-migration.md#server-editor-protocol-migration).

<a id="legacy-framing-and-observed-data"></a>

## Framing and observed data

Tier 1 repair of existing client paths. One local Linux host and two SDL/Vulkan
clients opened the same `transforms.mod` creature. Both displayed a model and
Shared equipment / Saved, but the inventory failed and ordinary shell commands
were rejected. This is not a usable editor checkpoint.

- The real creature has appearance 14, gender 2, three natural equipment items,
  and an empty pack. Its visual body variant is the gender value. Item icons
  have two variants; the renderer already maps female (1) to alternate and other
  nonnegative values to default. The inventory consumer instead rejected 2.
- Shared tabs reject every command without explicit `remote_document` support.
  Quit, command palette, terminal, dock controls and navigation lacked that
  metadata despite having no replica mutation in their handlers.
- The replica initially uses its resource reference as its title. Later label
  refresh can resolve the display name, making the two clients inconsistent.
- The creature workbench hides all non-inventory tabs.
- The resource/blueprint browser has no project/catalog to display: the protocol
  opens individual creatures, not a complete project workspace.

ASSUMPTION: ordinary navigation and presentation controls are the common shell
operations while editing — affects which existing registrations are reviewed;
this is not a measured command-frequency distribution. Project schemas and
command metadata are stable; focus, replica arrival and pending edits are
volatile. No latency target was supplied for these correctness repairs.

<a id="legacy-patterns--conventions-found-8"></a>

## Patterns & conventions found

- `tools/client/command_bus.cpp:151` enforces registration metadata; keep that
  boundary and its default rejection for unsupported mutations.
- `tools/client/toolset_backend.cpp:556` owns native command registrations;
  annotate reviewed shell handlers there, never infer policy from ID prefixes.
- `tools/client/object_document.hpp:70` exposes the existing display-name path.
- `lib/nw/render/viewer/preview_nwn_creature.cpp:101` defines visual body-variant
  selection. Preserve missing/negative visual-state errors in inventory.
- Existing Rml button disabled attributes and native click capture are reused.

<a id="legacy-architecture-decision-and-component-design"></a>

## Architecture decision and component design

Reuse the command registrations, replica creation, icon batch and workbench
hydration. No new subsystem, protocol operation or service owner. Commands keep
their existing argument validation and lifetimes. Shared document mutations
continue through the equipment protocol or reject. Shell operations remain local.

<a id="legacy-implementation-map-and-data-flow"></a>

## Implementation map and data flow

- Review shell/navigation/view registrations in `toolset_backend.cpp`; permit
  only handlers whose effects are presentation or normal lifecycle operations.
- Resolve replica labels in `edit_session.cpp` at creation, before opening tabs.
- Map nonnegative owner body variants to the two icon variants in
  `tools/ui/smalls_creature_inventory.cpp`, before the existing item batch.
- Replace hidden workbench tabs with visible disabled tabs and explanatory
  titles in `object_workbench_view.cpp`; ignore disabled native click targets.
- Add focused regression coverage beside existing shell, inventory and
  collaboration tests. Record the missing full workspace in the parent plan.

<a id="legacy-cost-and-simplification-1"></a>

## Cost and simplification

Linux client UI thread: one registration flag per reviewed command, one existing
name lookup per newly created replica, one scalar icon mapping per inventory
batch, and the existing fixed tab pass. Inventory remains linear in item count;
ownership and contiguous batch buffers are unchanged. No pointer-heavy hot path
is added. No measured performance claim. Reuse removes the need for a new shell
router, name cache, icon producer or alternate workbench.

<a id="legacy-build-sequence-and-done-criteria"></a>

## Build sequence and done criteria

1. Reproduce shell rejection and fixture inventory failure with focused tests.
2. Apply the local repairs, build the client and run relevant UI and replication
   tests. Unsupported document mutation must still reject without local changes.
3. Check that quit, palette, terminal, dock controls and navigation work for a
   shared active tab, and fixture inventory/title data are valid in both replicas.
4. Keep the hands-on checkpoint open until the normal project workspace and
   resource/blueprint browser are available. Do not relaunch the failed demo as
   proof of the complete editor.

<a id="legacy-open-work"></a>

## Open work

- Implement project/catalog discovery and normal browser population through the
  server protocol. Local replica arrival alone is insufficient.
- Verify graphical gestures, saving feedback, pending-close recovery, personal
  undo/redo and reconnect in the complete workspace. Unit tests do not establish
  presentation latency or physical display correctness.
