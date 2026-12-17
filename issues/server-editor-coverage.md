> Retained topic requirements; historical rollout/status statements are not current acceptance.
> Current status and priorities: [server-client plan](server-client-plan.md).

<a id="server-editor-coverage"></a>

<a id="legacy-retained-record-server-editor-coverage"></a>

### Retained record: server-editor-coverage

<a id="legacy-editor-protocol-coverage-inventory-and-starting-baseline"></a>

# Editor protocol: coverage inventory and starting baseline

Status: phase-0 source inventory and headless baseline, 2026-10-26, on `server`
at `259869f56` plus the pending graphical equipment integration. Parent:
[editor protocol migration](server-editor-protocol-migration.md#server-editor-protocol-migration). This records
existing behavior and migration boundaries; it does not implement new protocol
operations. Graphical latency and usability are measured at the two-client
checkpoint next.

<a id="legacy-framing-and-data-1"></a>

## Framing and data

- **Problem and limit:** find every current authoring entrance and save path
  before moving authority. Inventory the existing editor, including hidden UI
  adapters, typed calls and scripts. New editors and gameplay remain separate.
- **Input/output:** current C++/Smalls handlers, project/fixture bytes and existing
  semantic tests become the classified ledger below, a source-linked boundary
  map, and reproducible measurements. An unknown registration fails the ledger
  check; dynamic script registration is explicitly an open boundary, not counted
  as a finite list of approved operations.
- **Platform/cost:** Linux, one mutable kernel/VM owner, SDL/Vulkan presentation
  in the client. Scanning and sampling are offline. No new runtime machinery is
  added. Current saves traverse/serialize the entire owning document and publish
  a file even when one field changes. Network and durable commit costs are not
  included in the current local-save timing.
- **Common case assumption:** a gesture changes a field, item layout or small
  selection. ASSUMPTION: these are the frequent edits — affects proposed queue
  and conflict granularity; the source audit is not a user-traffic distribution.
- **Bounds/change:** schemas, resource roots and ownership rules are relatively
  stable; selected objects, UI row tokens, native handles and pending edits are
  volatile. Known limits and missing wire bounds are recorded below. Invalid
  intent must reject explicitly; resource files are not input-buffer quotas.
- **Done/evidence:** every static command and direct authoring route is accounted
  for, saves and undo owners are identified, representative data is sampled,
  and verified behavior is separated from unmeasured behavior. A new unexplained
  command, write site or uncaptured policy side effect invalidates completeness.

<a id="legacy-patterns-and-conventions-found"></a>

## Patterns and conventions found

The [command bus](../tools/client/command_bus.cpp:153) invokes local handlers and
pushes returned undo closures. Its `remote_document` opt-in currently checks the
context tab. [Typed backend calls](../tools/client/toolset_backend.cpp:4471)
reach the same native editing helpers without a named command. The
[browser preview-actor action](../tools/client/browser_view.cpp:245) writes a
shared manifest directly. These are three distinct entrances.

Native helpers already use explicit before/after batches, whole-batch preflight,
owned inverse data and `std::span` inputs. Preserve those conventions. For example,
[object edits](../tools/client/object_edits.cpp:5230),
[tile edits](../tools/client/area_tile_edits.cpp:390) and
[inventory edits](../tools/client/object_edits.cpp:4188) are reuse points.
Commit wrappers additionally own local dirty flags, undo closures and visual
epochs; those effects must be separated from authoritative publication.

`CommandContext`, VM type/field indices, active-tab IDs and native handles are
process-local. They cannot be protocol identities or permissions. Permissions
come from the authenticated session and the resolved owning document, never
from an operation's UI label or command name.

<a id="legacy-ownership-and-savehistory-notation"></a>

## Ownership and save/history notation

The tables use these exact ownership rules:

- **Object document:** a standalone blueprint JSON, or the containing CAF when
  the object is placed in an area. A nested item belongs to its enclosing owner
  all the way up to that document; it is not an independent blueprint save.
- **Module document:** `shared/module.ifo.json` through the Home document.
- **Project/catalog:** `rollnw.json`, resource membership and complete resource
  bytes; these operations can affect multiple documents.
- **Local edit history:** native commit functions return conditional inverse/
  forward closures; the bus or typed backend pushes them onto the active tab.
  Changes mark that tab dirty. Later Save writes the containing document.
- **Equipment history:** `submit_edit_batches` / `submit_edit_history` use the
  server's accepted layout and correlated outcome. Client history advances only
  after both outcome and view arrive. Currently one request may be pending.
- **File operations:** do not assume normal edit undo. Creation, deletion,
  publication retry, worker restore and partial save each have their own behavior.

<a id="legacy-authored-command-operations"></a>

## Authored command operations

All IDs in this table were classified from handler bodies and their callees.
Aliases reach the same registration and do not add a separate mutation.
The helpers below live in `tools/client/object_edits.cpp` unless linked otherwise.
For object edits, persistence is the object-document rule above and history is
local edit history except where explicitly stated.

| Operation / command IDs | Actual transform and validation | Owning data / history and evidence |
| --- | --- | --- |
| `object.details.set_locstring_text` | UI row + language + expected/desired text -> `prepare_object_details_locstring_text_edit` -> `commit_object_locstring_edits`; check current metadata and project module editability | Whole localized value in object/module document, including other languages; inverse preserves the full prior value. [handler](../tools/client/toolset_backend.cpp:2309), `ClientObjectEdits.LocStringEditPreservesWholeValueAcrossSaveAndUndo` |
| `object.details.set_locstring_strref` | Resolve current row, parse decimal strref/unset, replace through same localized-value batch | Object/module document; `ClientObjectEdits.LocStringStrrefAcceptsOnlyDecimalRangeAndUnset` |
| `object.details.set_boolean` | Live metadata identifies an explicit boolean field; expected value -> `commit_object_edits`, including area weather flags | Object document or CAF weather; `ClientObjectEdits.DetailsBooleanCommitPersistsAndRestoresUndoRedo`, `AreaLightingBooleansPersistAndRestoreUndoRedo` |
| `object.details.set_integer` | Live metadata supplies field/element and valid range; integer parsing + expected value -> propset integer/element batch | Object document; abilities, skills, saving throws and other displayed ranged fields. [handler](../tools/client/toolset_backend.cpp:2527), `ClientObjectEdits.DetailsIntegerCommitPersistsAndRestoresUndoRedo` |
| `object.details.set_sound_position` | Local option -> coupled native batch; received Details uses profile choice records -> generic server integer batch | Sound's owning document; preserve both mode fields. Connected standalone/CAF, undo, crash and two-peer checks pass; graphics-shell automatic refresh remains open. [Local handler](../tools/client/toolset_backend_property_commands.cpp), [current migration status](server-editor-protocol-migration.md#current-coupled-property-status) |
| `object.variables.add`, `object.variables.remove`, `object.variables.rename`, `object.variables.set_type`, `object.variables.set_value` | Snapshot typed local-variable rows, validate type/value and expected membership, `commit_object_variable_edits`; rename/type collision handling is explicit | Object/module document; exact ordered records retained for undo, including values not representable by a simple string. `ClientObjectEdits.ObjectVariableSnapshotAndBatchEditsRoundTripExactRows`, `ModuleVariableCommitUsesHomeDirtyUndoRedo` |
| `object.transform.set_position`, `object.transform.rotate`, `object.transform.randomize_orientation`, `object.transform.scale` | Parse finite transform, capture actual before/after, `commit_object_transform_edit`; native transform/membership/geometry validation | Placed object's CAF; random orientation is chosen once and the resolved result is replayed. [handler](../tools/client/toolset_backend.cpp:2803), `ClientObjectEdits.TransformCommitRejectsStaleValuesAndReplaysExactResult` |
| `area.object.duplicate` | Local `duplicate_area_objects`; server command/alias queues `BrowserMemberEdit`, captures exact source comparisons and submits `duplicate_members`; server owns cloning and profile placement | CAF membership plus complete nested objects; durable insertion history, same-handle undo/redo, retry and crash recovery. Creation hints select only installed copies with current selection intent. Two-peer headless insertion retains scene/camera/subscriptions; received NWN door/mixed placement and full-hook rejection pass. Graphical use remains unverified. [Current evidence](closed/server-object-insertion.md#existing-duplicate-command-and-installed-copy-selection) |
| `area.object.delete` | Local `delete_area_objects`; server command/viewport key queues selection-bound `BrowserMemberEdit` through capture and `remove_members` submission, without native client mutation | CAF membership; detached trees retained for undo, destroyed when history releases them. 70 client/connected-peer checks cover coordinator and delete/undo/redo; seven owned-server dispatch/command-bus checks verify routing and restrictions. Full-shell graphical route unverified. Local: `ClientObjectEdits.AreaObjectMembershipDeletesAndRestoresAllAuthoredKinds` |
| `object.set_appearance`, `object.door.set_appearance` | `make_*appearance_edit` -> `commit_object_appearance_edit`; profile-valid selectors, snapshot affected integer fields and capture policy side effects | Object document; door uses appearance/generic-type pair. [apply](../tools/client/object_edits.cpp:5895), `ClientObjectEdits.AppearanceUndoRestoresBodyPartsInitializedBySmalls` |
| `object.item.set_model_part` | `make_item_model_part_edits` -> `commit_object_edits`; current item and profile-valid model parts/values | Item's containing document; `ClientBlueprints.NewItemsRetainChosenBaseTypesAndNativeVisualsThroughReload` |
| `object.item.set_color` | `make_item_color_edits` -> native batch; validate part/channel/value and expected state | Item's containing document; same native item-visual validation and inverse path |
| `object.item.add_property`, `object.item.remove_property`, `object.item.set_property_value` | Explicit property records / indexed before-after changes -> `commit_item_property_edits`; validate type, subtype/cost/parameter relationships and snapshot | Item's containing document; ordered list and side effects matter, not only a property ID. [apply](../tools/client/object_edits.cpp:6075) |
| `object.creature.set_body_part`, `object.creature.set_color`, `object.creature.set_accessory` | Local: profile-owned indexed integer batches -> `commit_object_edits`. Server colors/accessories/body parts: received controls -> profile candidates -> scalar capture/CAS/history | Creature's containing document; connected palette/accessory/body-model clicks, keyboard body cycling, None, cancellation, history/save and stale-publication rejection pass. [Appearance evidence](closed/server-appearance-authoring.md#creature-color-control--tier-1-next-transform). Local body: `ClientObjectEdits.CreatureBodyPartBatchRebuildsVisualAndSharesUndoRedo` |
| `object.creature.add_class`, `object.creature.remove_class`, `object.creature.set_class` | Paired class-ID/level rows for eight slots -> `commit_creature_class_edits`; reject duplicates, invalid or stale slots; capture spellbook effects | Creature document; class replacement/removal restores spellbooks on undo. Add currently picks a random available class: host must resolve that choice once. [handlers](../tools/client/toolset_backend.cpp:3496), `ClientObjectEdits.CreatureClassRemovalAndReplacementRestoreExactSpellbooks` |
| `object.creature.adjust_class_level` | Explicit slot and delta -> Smalls class-level policy and recorded changes | Creature document; `ClientObjectEdits.CreatureClassLevelCommitUsesSmallsAndRestoresUndoRedo` |
| `object.creature.set_feat` | Received active Feats catalogue/publication -> generic whole-array server capture/CAS; local mode retains `commit_object_edits` | Native creature/CAF document; connected console removal, undo/redo and persistence pass. Requires loaded received Feats list; no local creature lookup. See [collection acceptance](closed/server-collection-authoring.md). |
| `object.creature.set_known_spell`, `object.creature.adjust_memorized_spell` | Received Spells publication -> profile-produced candidate -> generic record capture/CAS, durable commit and history. Local mode retains `make_creature_*spell_edit` / `commit_creature_spell_edits` | Profile-owned spellbook records; prepared delta is -1/+1. Blueprint/placed received controls, history, retained prepared-use restart and two-peer prepared-use refresh pass headless checks. Graphical acceptance remains open. [Current evidence](closed/server-record-collection-authoring.md) |
| `object.creature.equip_inventory_item`, `object.creature.unequip_slot` | Local: `commit_creature_inventory_edits`; connected: `BrowserPlacementEdit::equipment` -> `RNWI v1` `equipment_actions` with profile `can_equip_item_policy` and `publish_equipment_policy_effects` | Creature's containing CAF or standalone blueprint; durable history, same-handle undo/redo, checkpoints and crash recovery pass CPU checks. Graphical/Windows acceptance open. [Inventory evidence](closed/server-inventory-authoring.md#family-3-slices-3a3d-completion-2026-11-27) |
| `object.inventory.remove` | Local: `remove_inventory_items`; connected: `CommandFlags::server_authoring` -> `BrowserPlacementEdit::container_removals` -> `RNWI v1` `remove_container_items` | Owner's containing CAF or standalone blueprint; same-handle undo/redo, durable checkpoints, crash recovery and two-peer wire revocation pass. Graphical/Windows acceptance open. [Inventory evidence](closed/server-inventory-authoring.md#family-3-slices-3a3d-completion-2026-11-27) |
| `toolset.store.inventory.remove` | Local: `remove_inventory_items`; connected: `CommandFlags::server_authoring` -> `BrowserLists` store_inventory -> `RNWI v1` `remove_container_items` with server-side category resolution | Store's containing CAF or standalone blueprint; category + ordering + infinite flag retained through undo/redo and crash recovery. Graphical/Windows acceptance open. [Inventory evidence](closed/server-inventory-authoring.md#family-3-slices-3a3d-completion-2026-11-27) |
| `toolset.encounter.spawns.remove`, `toolset.encounter.spawns.set_single` | Received list publication -> profile-declared candidate -> generic record capture/CAS/journal; ordered whole-field conflict, no native fallback | Blueprint/placed owned-server control, undo/redo, exact checkpoint/restart and retained CPU scene pass; independent peers observe changes and reject stale arrays/history. [Encounter contracts/evidence](closed/server-encounter-collection-authoring.md). Native `commit_encounter_spawn_edit` remains the local path. Graphical acceptance open |
| `toolset.sound.resources.add` | Existing selector -> current received list and schema binding -> generic resource-array capture/CAS queue; native path retained | Connected standalone/CAF selector submission and Add/history pass; headless WAV/BMU drag/stale checks pass. Received selector clicks and module-only audio catalog entries pass without downloading audio. Two-client stale/conflicting writes and personal history pass; pre-checkpoint crash recovery by UUID passes. Graphical/Windows acceptance remains open. No audio download or Sound wire operation. |
| `toolset.sound.resources.remove` | Native snapshot path retained; received list -> manifest resource-array target -> capture/CAS/server queue | Connected standalone/CAF removal, undo/redo and exact saved JSON pass. [Sound collection status](closed/server-sound-collection-authoring.md#received-remove-and-schema-exposure--2026-11-24); full graphical click acceptance remains open |
| `toolset.sound.resources.reorder` | Native snapshot retained; received drag generation/publication -> generic server array queue, no optimistic row rewrite | Headless drag and connected standalone/CAF checks pass for both directions, stale rejection, undo/redo and saved JSON. [Reorder evidence](closed/server-sound-collection-authoring.md#reorder-evidence); full graphical SDL acceptance remains open |

The details UI is a schema producer, not a second setter registry:
[Smalls details rows](../tools/ui/scripts/toolset/ui.smalls) and
[native metadata preparation](../tools/client/object_workbench.cpp) enumerate
the available fields/ranges for each live type. Migration must replace volatile
row/type/field indices with stable allowed field IDs while reusing these rules.
It must not expose arbitrary propset writes just because a local helper accepts
a runtime index.

<a id="legacy-hidden-ui-adapters-with-authored-effects"></a>

## Hidden UI adapters with authored effects

These are independently reachable registered handlers. They must not be lost
when moving visible command handlers. Each also checks the current editor/list
generation before using UI selection data.

| Command IDs | Submission reached / extra effects |
| --- | --- |
| `toolset.creature.body_parts.option.activate` | Calls `object.creature.set_body_part`, then hides/refreshes the option list |
| `toolset.item.appearance.model.activate` | Calls `object.item.set_model_part`, then refreshes local controls |
| `toolset.item.appearance.reset_model`, `toolset.item.appearance.reset_models` | Directly create and commit a multi-part item-model batch; not merely a UI reset. [helper](../tools/client/toolset_backend.cpp:940) |
| `toolset.item.appearance.apply_color`, `toolset.item.appearance.inherit_color` | Calls `object.item.set_color`; inheritance submits the profile's inherited value |
| `toolset.item.properties.add`, `toolset.item.properties.remove`, `toolset.item.properties.option.activate` | Calls corresponding item-property add/remove/value command; local selection changes only after completion |

<a id="legacy-direct-typedui-authoring-routes"></a>

## Direct typed/UI authoring routes

The following routes bypass `CommandBus::execute`. The owning document and
native inverse semantics are the same as their command equivalents.

| Caller -> backend/native transform | Payload, ownership, validation and parity example |
| --- | --- |
| [Object drag](../tools/client/area_object_editor_runtime.cpp:307) -> `transform_area_object` | One captured object transform; pointer move preview remains local, release commits once. `ClientObjectEdits.TransformCommitRejectsStaleValuesAndReplaysExactResult` |
| [Object placement](../tools/client/area_object_editor_runtime.cpp:703) -> `place_area_objects` | Detached blueprint batch -> CAF ownership; validate membership, navigation/door hooks and bounded region geometry. Caller retains/reclaims rejected inputs; history owns undo-detached accepted objects. `LoadsDetachedBlueprintAndPlacesExactHandleWithUndoOwnership` |
| [Region / encounter points](../tools/client/area_object_editor_runtime.cpp:167) -> `replace_encounter_spawn_points` / transform | Add, move, delete, rotate points and region transforms; validate expected complete geometry, area bounds and finite values. `ClientObjectEdits.EncounterSpawnPointBatchesAddMoveDeleteAndReplay` |
| [Object wheel](../tools/client/area_object_editor.cpp:124) -> `resize_sound_radius`, `replace_encounter_spawn_points` | Sound radius and encounter orientation; native range/profile policy, one undoable completed change. `ClientObjectEdits.SoundRadiusReplacementUsesTypedProfilePolicyAndReplays` |
| [Tile brush release](../tools/client/area_tile_editor_runtime.cpp:971) -> `edit_area_tiles` / `erase_area_tiles` | Changed tile rows with before/after; erase includes detached doors in the same operation. Repeated brush cells coalesce. `ClientAreaTileEdits.EraserRemovesRotatedGroupAndDoorsAsOneUndoAction` |
| [Server tile brush release](../tools/client/client_application_editor.cpp) -> `build_browser_tile_edits` / `build_browser_tile_removals` -> `advance_browser_tile_edits` | Received grid/SET/poses and current Area lease; erase/void captures affected hook occupants with tile fields, then submits one combined intent. No native client writes. `BorrowedVoidExpandsGroupsAndMatchesNativeAfterRelease`, `DestructiveTileSelectionUsesReceivedHookOccupantsOnly`, `CombinedCaptureKeepsBothGrantsAndCommitsOneOperation`; graphical pointer acceptance remains open. |
| [Tile lights](../tools/client/area_tile_editor_runtime.cpp:321) -> `edit_area_tiles` | Current selected tile rows and supported light slot/value; check captured selection epoch. `ClientAreaTileEdits.TileLightBatchUsesNwnRangesAndPreservesOtherFields` |
| [Creature inventory drag](../tools/client/inventory_workbench_view.cpp:640) -> `edit_creature_inventory` | Pack/equipment layout, including displaced equipment; remote bindings use editor request, other owners use native commit. `ClientObjectEdits.CreatureInventoryEquipRestoresExactPositionAcrossUndoRedo` |
| [Resource drag](../tools/client/project_resource_drag.cpp:593) -> `replace_encounter_spawns` / `replace_sound_resources` | Creature blueprint -> spawn record; sound resource -> ordered ResRef list. Resolve input resource before native list validation |
| Same resource drag -> `place_store_items` / `place_items`; connected -> `BrowserPlacementEdit::container_placements` (`RNWI v1` `place_container_items`) | Local: detached item batch into Store/Creature/Item/Placeable; connected: `.uti` resource key only (no local file I/O) into Creature/Item/Placeable grid, Creature equipment slot, or Store category. CAF + standalone preserve-reference, undo/redo, two-peer wire and crash recovery pass CPU checks; graphical/Windows open |
| [Sound catalog](../tools/client/appearance_view.cpp:808) -> `replace_sound_resources` | Selected catalog resource -> list addition; same validator/inverse as resource drag |
| [Preview actor choice](../tools/client/browser_view.cpp:245) -> `save_project_preview_test_actor` (local) / `set_server_preview_test_actor` (connected) | Local writes `rollnw.json`; connected dispatches `WorkspaceLifecycleKind::set_preview_test_actor` on `workspace` v1 with server `.utc.json` catalog containment validation and atomic `rollnw.json` write. `WorkspaceLifecyclePeer.PreviewTestActorUpdatesManifestAndRejectsInvalidPaths`; graphical/Windows open |
| [Project CLI](../tools/client/client_cli.cpp:164) / [import worker](../tools/client/project_import.cpp) -> `initialize_project`, `import_module_project` | Creates manifest/directories and converts/copies module resources. Isolated worker preserves live UI runtime; failure may leave diagnostic staging content. New-project operation, not per-tab undo |

Native workbench details/variables/class/item widgets and keyboard handlers
lower to the named commands above; their [captured UI actions](../tools/client/object_workbench_view.cpp:3281)
must retain target identity across DOM replacement and delayed replies. Area
selection, terrain preview buffers, model catalog selection and spell filters
are presentation; applying the selected values takes the routes in this ledger.

<a id="legacy-file-lifecycle-save-and-history-commands"></a>

## File lifecycle, save and history commands

| Command IDs / entry point | Owner, current behavior and validation | Migration boundary / example |
| --- | --- | --- |
| `workspace.save_tab`, `workspace.save_and_close_tab`, `toolset.save_all` | `save_workspace_documents`: validate tab/path, serialize object/CAF/module, independent per-file replacement; failures retain dirty state and later rows still run | Host persistence; no multi-document atomicity. `ClientDocuments.BatchContinuesAfterFailuresAndRejectsInvalidProtocolBeforeWrites` |
| `workspace.close_tab`, `workspace.quit` | Dirty save/discard/cancel decisions; quit may call save-all; closing releases local history/document owners | Client closing must reconcile pending outcomes and cannot discard accepted server edits |
| `command.undo`, `command.redo` | Local tab closures or remote equipment conditional request according to active tab | Stable target + owning document required for general history; unrelated remote edits must survive. `ClientWorkspace.UndoRedoAreScopedToActiveTab` |
| `area.new`, `area.cancel` | Form construction/cancellation only (`CommandFlags::server_authoring` enabled for connected workspaces) | Local prompts; proposed values are submitted by `area.create` |
| `area.create` | Local: `prepare_new_areas` -> `publish_new_areas`; connected: `WorkspaceLifecycleKind::create_areas` on `workspace` v1 -> atomic CAF write, resman refresh, append-only catalog `added` `resource_patch` | CAF + catalog/module membership; two-peer topology broadcast verified in `WorkspaceLifecyclePeer.AreaCreateAndDeleteBroadcastCatalogTopologyAndEnforceTombstones`; graphical/Windows open |
| `area.delete` | Local: confirm/remove CAF; connected: `WorkspaceLifecycleKind::delete_areas` on `workspace` v1 -> evict live root, remove CAF/map, tombstone `"deleted"` rows (`removed` `resource_patch`), close matching client tabs | Permanent deletion with server-side containment/eviction/tombstone; verified in `WorkspaceLifecyclePeer.AreaCreateAndDeleteBroadcastCatalogTopologyAndEnforceTombstones`; graphical/Windows open |
| `resource.new`, `blueprint.new`, `blueprint.save_as` | Forms choose explicit resource type, source (`server_selected_object_`), and destination (`CommandFlags::server_authoring`) | Local prompt followed by server `create_blueprints` / `save_as_blueprints`; Save As strips UUID and preserves source |
| `blueprint.submit`, `blueprint.commit`, `blueprint.update` | Local: prepare/publish; connected: `create_blueprints` / `save_as_blueprints` / `update_blueprints` on `workspace` v1 with server lossless nested-item check, resman refresh, and `resource_patch` broadcast | Verified in `WorkspaceLifecyclePeer.BlueprintCreateSaveAsUpdateAndValidationBroadcastToPeers`; graphical/Windows open |
| `blueprint.refresh`, `blueprint.cancel` | Local retry/cancel; connected cancel clears pending form/source without local disk writes | Server publishes atomically in one catalog revision |
| `blueprint.references`, `blueprint.references.scan`, `blueprint.references.resolve` | Local: dirty-tab resolution + worker scan; connected: server checkpoints automatically and dispatches `scan_blueprint_references` on `workspace` v1 staging `.before`/`.after` with XXH3-128 fingerprints | Verified in `WorkspaceLifecyclePeer.BlueprintReferencesScanCancelApplyAndConflictPreservingRestore`; graphical/Windows open |
| `blueprint.references.apply`, `blueprint.references.cancel` | Local worker commit/cancel; connected: `apply_blueprint_references` / `cancel_blueprint_references` on `workspace` v1 preserving instance UUIDs and placement, broadcasting `resource_patch` | Verified in `WorkspaceLifecyclePeer.BlueprintReferencesScanCancelApplyAndConflictPreservingRestore`; graphical/Windows open |
| `blueprint.references.restore`, `blueprint.references.restore_apply`, `blueprint.references.retry` | Local worker restore; connected: `restore_blueprint_references` on `workspace` v1 verifying XXH3-128 fingerprints and rejecting with `"Recovery conflict"` if any file has subsequent edits | Verified in `WorkspaceLifecyclePeer.BlueprintReferencesScanCancelApplyAndConflictPreservingRestore`; graphical/Windows open |
| CLI `blueprint-update` + [poll/finalize](../tools/client/blueprint_reference_commands.cpp:352) | Worker phases prepare/commit/restore, then live reload and history reconciliation | Independent filesystem entrance even when no UI command is being dispatched |
| `workspace.connect`, `workspace.disconnect`, `workspace.open` | Connection file validation; actor subscription; read-only replicas on disconnect; retained stream/pending request on reconnect | Existing equipment session lifecycle; catalog/whole documents remain a later migration |

<a id="legacy-script-and-console-boundaries"></a>

## Script and console boundaries

| Entrance | Actual behavior / disposition |
| --- | --- |
| `smalls.call` via palette or terminal | [Handler](../tools/client/toolset_backend.cpp:1300) invokes an arbitrary loaded module/function with string args; no declared authored-effect set or guaranteed inverse. Current active-remote-tab rejection is not target ownership enforcement. Do not turn this into server arbitrary evaluation |
| [TerminalDispatcher](../tools/client/terminal.cpp) | Parses quotes/aliases then dispatches through the bus; it is not a separate mutation implementation. `console_execute` additionally blocks while a blueprint operation/publication is pending |
| `core.commands.v1.command_register` / `command_execute` | [ScriptCommandHost](../tools/client/script_commands.cpp:242) registers arbitrary handlers and optional undo-token callbacks in the global runtime. Dynamic registrations are outside the static command count. Existing script command tests cover dispatch and undo. Remote authority remains separate. |
| [Creature/item editor scripts](../tools/ui/scripts/toolset/creature_editor.smalls), [item callbacks](../tools/ui/scripts/toolset/item_editor.smalls) | Managed-list callbacks submit the hidden commands enumerated above; preserve these UI adapters and move their accepted intent to the host |
| [Details/data-object scripts](../tools/ui/scripts/toolset/ui.smalls), [collection lists](../tools/ui/scripts/toolset/data_object_editor.smalls) | Read live propsets and publish UI row metadata/list content. Their read access is not permission to serialize runtime field indices into requests |
| [Item preview mannequin](../tools/ui/scripts/toolset/item_preview.smalls:19), [native preview](../tools/client/item_preview.cpp:133) | Mutates a disposable copied creature/item for presentation. Keep local; do not persist or broadcast mannequin edits |
| `nwn1.*` editor policies called by native apply helpers | Host must execute allowed semantic policy, capturing every side effect. Appearance/class/spell policies can alter multiple fields; cloning only the requested scalar loses data |

Dynamic scripts and direct public C++ helpers have no independently verified
remote allowlist today. The future host accepts explicit typed operations and
validated targets. Clients can use presentation scripts, but unrestricted native
mutation of their replicas must not masquerade as a saved server change. This is
a source-observed boundary gap, not a claim that a client can bypass the server's
existing equipment validation.

<a id="legacy-presentationread-operations-accounted-for"></a>

## Presentation/read operations accounted for

These registrations were inspected and do not directly publish authored changes.
Loading/replacing a project is still a lifecycle barrier for pending edits;
opening a local native object may initialize runtime state, not save project data.

| Disposition | Exact static command IDs |
| --- | --- |
| Return to launcher | `client.launcher`, `live.launcher` |
| Arm a ground click for a live DM jump request | `dm.jump` |
| Temporary weather and wind overrides in the local view | `area.weather`, `area.weather.auto`, `area.weather.clear`, `area.weather.rain`, `area.weather.snow`, `area.weather.wind`, `area.weather.toggle` |
| Document navigation/read | `object.inventory.open`, `workspace.open_tab`, `workspace.home`, `workspace.activate_tab`, `workspace.move_tab`, `workspace.open_subtab`, `workspace.activate_subtab`, `workspace.close_subtab`, `toolset.open`, `toolset.open_project`, `toolset.open_resource`, `toolset.select_area`, `toolset.open_recent`, `toolset.module_properties` |
| Shell/local preferences | `rollnw.client.palette.toggle`, `rollnw.client.terminal.toggle`, `rollnw.client.terminal.clear`, `rollnw.client.output.toggle`, `rollnw.client.object_editor.toggle`, `rollnw.client.dock.toggle`, `rollnw.client.dock.activate`, `rollnw.client.output.channel` |
| Renderer overrides, not CAF weather setters | `area.toggle_lights`, `area.toggle_debug`, `area.toggle_forward_plus`, `area.set_forward_plus_config`, `area.reset_forward_plus_config`, `area.cycle_forward_plus_debug`, `area.set_forward_plus_debug`, `area.toggle_triggers`, `area.toggle_encounters`, `area.toggle_fog`, `area.toggle_shadows`, `area.toggle_time`, `area.set_time`, `area.reload` |
| Managed editor/list state | `toolset.data_objects.initialize`, `toolset.creature.body_parts.refresh`, `toolset.creature.body_parts.close`, `toolset.creature.body_parts.activate`, `toolset.item.initialize`, `toolset.item.refresh`, `toolset.item.details`, `toolset.item.appearance.open_model`, `toolset.item.appearance.close`, `toolset.item.appearance.open_color`, `toolset.item.appearance.select_color`, `toolset.item.properties.close`, `toolset.item.properties.applied.activate` |

In particular, selecting a pending item color is local; Apply/Inheritance uses
the authored adapter table. `area.set_time` changes `ShellController` preview
time, while the Details weather booleans modify the actual area. Similar names
are not a routing policy.

<a id="legacy-filesystem-publication-inventory"></a>

## Filesystem publication inventory

| Writer | Writes / consumer | Current contract |
| --- | --- | --- |
| [ObjectDocument save](../tools/client/object_document.cpp:107) | Blueprint JSON, CAF JSON, module JSON -> native project loaders | Dirty flag clears per successful file; area-map failure is a separate warning |
| [JSON replacement](../tools/client/resource_document.cpp:504) | Same-directory temporary JSON -> target | Stream flush/close + rename, preserving permissions; no explicit file/directory fsync or multi-file/outcome transaction |
| [Resource batch publication](../tools/client/resource_document.cpp:387) | Create/replace arbitrary prepared resource bytes | Duplicate target rejection; expected-byte check for replacement; rows publish independently, not external-writer compare-and-swap |
| [Area creation](../tools/client/area_creation.cpp), [deletion](../tools/client/area_commands.cpp:433) | New/deleted CAF plus runtime catalog/map | Operation-specific rollback; dependent publication can fail after a file changes |
| [Blueprint publication](../tools/client/blueprint_edits.cpp:727), [command rollback](../tools/client/blueprint_commands.cpp:144) | Blueprint and nested resources -> catalog/live tabs | Prepared ownership/source checks; saved-but-not-published state and explicit retry |
| [Blueprint jobs](../tools/client/blueprint_operations.cpp:167) | Operation request/progress/manifest, frozen before/after files, affected CAF/blueprints | Worker-owned recovery evidence and conditional per-file publication/restore; complete host transaction still needed |
| [Project init/import](../tools/client/project.cpp:173) | Manifest, module/areas/blueprints, copied binary/script resources | Cold creation/import conversion; writes are not one whole-project transaction |
| [Preview test actor](../tools/client/project.cpp:1599) | `rollnw.json` -> future preview selection | Validated path then direct manifest write; currently no ordinary edit undo |
| Equipment store (`edit_workspace.cpp`, removed prototype) | SQLite sidecar: layouts, streams, request outcomes | Accepted layout + outcome in one transaction; immutable source bindings, one owner, fail closed on uncertain storage; not complete project persistence |
| [Area maps](../tools/client/area_map.cpp:388), [project cache](../tools/client/project.cpp:783) | Derived map images/cache JSON -> browser/rendering | Rebuildable; exclude from authored transaction, preserve meaningful warnings |
| [Client preferences](../tools/client/client_preferences.cpp:94), [edit trace](../tools/client/client_edit_trace.cpp:76) | User preference file, optional JSONL -> local UI/diagnostics | Local state, not shared project content |

Runtime resources also have general native serialization APIs. The ledger above
identifies their current editor callers, not an exhaustive list of every core
API that an unrestricted future script could invoke.

<a id="legacy-permissions-ranges-and-contracts-for-migration"></a>

## Permissions, ranges and contracts for migration

| Family | Required host authority | Observed validation / boundary still required |
| --- | --- | --- |
| Catalog/document reads and subscriptions | Read the requested workspace/document/resource | Snapshot sequence and schema match; prototype 64 KiB messages, 4 MiB equipment source document, 32 subscriptions. General document/resource limits remain unset |
| Scalar/text/variables/appearance/progression | Edit the resolved object's owning document and the explicit field/operation | Current native type, expected values, allowed metadata/profile fields, finite values/ranges. Add owned UTF-8 byte/row quotas; no universal arbitrary-field setter |
| Inventory/equipment | Edit all affected source/destination owner documents | 18 equipment slots; native container/grid/category/ownership rules and whole affected layout; prototype item limit 1,024. Cross-document move requires one coupled commit |
| Transforms/regions/points | Edit containing CAF and affected objects | Finite geometry, expected transform, native bounds/hooks; region points limited to 1,024. Submit completed gesture, not pointer-event stream |
| Tiles/lights/erase | Edit containing CAF plus coupled doors | Unique cell rows; valid tile/orientation/light ranges; group/seam/hook preflight; erase and door detach one transaction |
| Create/delete area/blueprint/resource | Create/delete in authorized workspace/catalog scope, plus edit dependent documents | Area creation dimensions 2..32; type/ResRef/path containment and collision checks. Explicit quotas on complete prepared bytes and resource membership; no client-chosen arbitrary filesystem target |
| Blueprint reference apply/restore | Edit every affected document, including unopened ones | Freeze source/scope, validate before publication, preserve later revisions during restore; cap pending prepared/history bytes and report progress |
| Undo/redo | Same authority as the underlying operation | Conditional inverse with stable IDs/current field dependencies; remote operations are not another editor's history |
| Manifest setting/import | Edit project settings or initialize/import destination | Existing preview-actor path validation and import requirements; host owns resource precedence and dependencies |

Current local paths are not all transport-bounded. Do not mistake `uint32_t`
capacity checks for practical payload limits. Protocol-specific byte/row limits
must be advertised and checked before allocation in the implementing phase.
Wrong ownership, stale values/identity, malformed shapes and exceeded budgets
reject without partially applying a coupled edit. Uncertain durable outcomes
stop writes until recovery; they are not ordinary retry-under-a-new-ID failures.

<a id="legacy-architecture-decision-and-implementation-map"></a>

## Architecture decision and implementation map

Keep the migration plan's single workspace mutation owner and explicit typed
batches. Preserve the existing command UI, native rules, serializers and GNS.
One request path serves local and remote editing. This audit adds no RPC, storage
backend, reflection setter, worker pool or second set of editing rules.

| Component | Reuse / next extraction | Ownership and error boundary |
| --- | --- | --- |
| Project/catalog + stable identity | Planned `lib/nw/server/edit_project.*`; existing kernel/project loaders and complete serializers | Host owns authored IDs/documents; local native handles remain short-lived owner-thread borrows; reject stale/deleted targets |
| General persistence | Planned `edit_store.*`; inspect existing file and SQLite evidence before selecting implementation | Store owns prepared bytes/outcomes until atomic durable commit; recovery must include all affected documents |
| Semantic edits | Extract required name/transform parts of `object_edits.*` and metadata validation when implementing the first saved-project slice | Native prepare/apply separated from dirty tabs, closures and global visual epochs; keep complete policy side effects recoverable |
| UI/session | Existing `command_bus.*`, `toolset_backend.*`, `edit_session.*`, direct callers above | UI owns captured intent, bounded pending/history and replicas; output becomes saved only on correlated committed outcome/view |
| Protocol/transport | Existing `edit_protocol.*`, `protocol_json.*`, `transport_gns.*` | Decode bounded owned values; authenticate before target resolution; explicit family dispatch and reject behavior |

Data flow: captured UI intent -> typed batch -> owner/field/version validation ->
prepared whole affected documents -> durable documents and outcome -> ordered
subscriber updates -> replica install and visual invalidation. Failed validation
publishes nothing; failed/uncertain storage requires reconciliation. No worker
borrows the mutable VM. Count-one edits use the same batch path.

<a id="legacy-baseline-and-verification"></a>

## Baseline and verification

The repeatable audit is [server-editor-audit.py](server-editor-audit.py). It
extracts static registrations from the five actual registration files and checks
their IDs occur in this manually reviewed ledger. It does not infer permissions
from names, prove dynamic-script closure, or replace handler review. Re-run it
when a registration or direct writer changes.

```sh
python3 issues/server-editor-audit.py --check-ledger
env CCACHE_DIR=/tmp/ccache CCACHE_TEMPDIR=/tmp/ccache-temp \
  python3 issues/server-editor-audit.py \
    --output tmp/editor-audit-new-run \
    --project /home/josh/projects/the_awakening
```

Measurement requires the existing Release `build-server` test/core libraries,
Ninja compilation database and client import executable. Output directory must
be new. Inputs are read only; imports and save probes write only into that
directory. A small probe links the already configured native libraries and calls
the real `save_live_area_json_atomic` function. There is no replacement serializer
or production build change. The JSON report records raw samples, command source
locations, source hashes and client binary build identity.

Measured on the Linux development host, AMD Ryzen AI 9 HX 370, 24 logical CPUs,
Release build, Btrfs output directory. The final save run followed completion of
the headless tests; no CPU pinning or system-wide load control was applied. Raw
evidence is in `tmp/editor-audit-20261026-final/report.json` (ignored local
artifact; the script and this summary are retained). The import executable
reported `0.3.0-dev+g52c89542d034.dirty`; its import code was unchanged. The save
probe used freshly built `build-server` libraries from the current working tree.

<a id="legacy-observed-fixture-and-project-data"></a>

### Observed fixture and project data

| Input | Observed result |
| --- | --- |
| `DockerDemo.mod` JSON import | 14 output files / 34,436 bytes; CAF 17,359 bytes, 4x4 / 16 tiles, six placeables |
| `transforms.mod` JSON import | 17 output files / 49,938 bytes; CAF 30,786 bytes, 4x4 / 16 tiles, one creature, one placed item, one placeable, four total item records including equipment |
| Read-only `the_awakening/shared` sample | 5,469 files / 85,034,562 bytes; 609 CAF areas totaling 60,088,372 bytes |
| Area file-size distribution in that project | Minimum 5,998; median 53,525; nearest-rank p95 238,925; maximum 4,291,754 bytes |
| Largest file, `z_loot_gen.caf.json` | 2x2 / four tiles, nine stores, 628 item records; exceeds the prototype's 4 MiB equipment document limit by 97,450 bytes |
| Largest grid sample, `fdsaf.caf.json` | 32x32 / 1,024 tiles, 232,800 bytes; chosen by observed grid size, not presumed representativeness from its name |
| Non-JSON files in the shared resource sample | 1,735 files / 9,400,906 bytes; largest 216,611-byte NCS resource. This sample is not a general asset/hak maximum |

Import process wall times were 938.07 ms and 929.33 ms respectively (one run
each, including kernel startup and map generation). These are not save latency
or p95 measurements. Import totals include generated maps/cache and vary with
available resources; the native CAF sizes are separately reported. The sample
is an actual local project, not synthetic stress data or a distribution of users.

<a id="legacy-current-native-area-save-cost"></a>

### Current native area-save cost

One warmup then 20 calls per area to `save_live_area_json_atomic`, changing one
authored comment before each call. Timing includes native serialization, JSON
encoding, temporary-file write/flush and rename. Source parsing/load, field edit,
derived map generation, UI, network and any fsync-backed commit are excluded.
The single-field loop is a synthetic measurement workload on real document
contents. These are warm file-cache measurements of the existing save helper, not the
future editor's Saved acknowledgement latency or a durability result.

| Area | Output bytes | Median ms | p95 ms (nearest rank) | Maximum ms |
| --- | ---: | ---: | ---: | ---: |
| Imported DockerDemo `start` | 17,374 | 0.183 | 0.285 | 0.295 |
| Imported transforms `area001` | 30,801 | 0.214 | 0.267 | 0.317 |
| Project median-size `pl_krooks` | 53,540 | 0.425 | 0.619 | 0.721 |
| Largest payload `z_loot_gen` | 4,291,769 | 19.001 | 24.279 | 73.683 |
| Largest-grid sample `fdsaf` | 232,815 | 0.924 | 1.270 | 2.141 |

All five written JSON values matched the current native serialization, reopened
and reserialized identically, and matched their input JSON except the deliberately
changed comment. This validates sampled serializer round trips; it does not prove
all schema fields, storage failures or crash recovery. One changed field still
causes the full output bytes above to be rewritten. No optimization is proposed
or performance improvement claimed by this audit.

<a id="legacy-semantic-examples-and-remaining-measurements"></a>

### Semantic examples and remaining measurements

The current renderer-free build passed 141 selected tests from seven suites:
65 `ClientObjectEdits`, 42 `ClientAreaTileEdits`, 17 `ClientBlueprints`, nine
`ClientDocuments`, four `ClientAreaCreation`, three `ClientProject`, and one
`ClientScriptCommands`. These include normal edits plus stale/invalid input,
exact undo/redo, containment, file publication and round-trip cases referenced
in the ledger. Raw output: `/tmp/rollnw-editor-audit-tests.json` and `.log`.
Test wall time is not used as edit latency.

The freshly rebuilt renderer-enabled target also passed 12 selected tests:
three isolated blueprint worker/import-recovery jobs, three project-import
process tests, two area create/delete command tests, and four native workbench
details/variables/lighting/door interaction tests. The blueprint job example
updates and restores two CAF documents; interrupted-boundary tests preserve
later edits. Raw output: `/tmp/rollnw-editor-audit-ui-tests.json` and `.log`.
These are renderer-enabled regression harnesses, not a demonstration of two
visible windows or a frame-latency benchmark. Both builds passed, for 153
selected passing cases total; this was not the full release suite.

The next graphical checkpoint must record actual gesture-to-preview and
request-to-Saved observations. Reuse `ROLLNW_CLIENT_EDIT_TRACE` with a different
output path per client. [ClientEditTrace](../tools/client/client_edit_trace.cpp:76)
emits changed-frame `dispatch_to_present_ms`, inclusive phase timings and whether
presentation returned. Its `display_latency_ms` is explicitly null: it does not
measure physical display latency or request-to-durable-ack time. Capture concrete
equipment drag, undo, stale edit, tab-switch and reconnect cases; report that
distinction rather than treating a test duration as a frame measurement.

General field/transform/inventory/terrain sample shapes and behavior already
have existing test evidence above. Real user edit frequencies, delayed-network
Saved latency, bulk asset contention, peak host/client memory, non-Linux runs
and full release suites remain unmeasured. The proposed 100 ms p95 Saved gate
in the parent plan is still a target, not a result.

<a id="legacy-concrete-follow-ups-and-simplification-check"></a>

## Concrete follow-ups and simplification check

1. **Target ownership before general routing.** Active-tab checks in the bus and
   backend do not establish ownership for a delayed target, nested item or
   background manifest write. Resolve the actual target and document at the host;
   retain UI checks only for feedback. Exercise tab switching in the demo.
2. **Complete persistent identities.** The current protocol exports runtime
   world/object mappings and immutable equipment source bindings. Native imported
   area/object JSON has no general durable editor identity. Decide metadata and
   lossless round trips before general object lifecycle/history.
3. **Whole-project commit.** Current Save All is independent file replacement;
   direct manifest writes and blueprint worker publication are additional paths.
   No success receipt may get ahead of complete committed documents/outcome.
4. **Policy effects.** Appearance/class changes capture additional state after
   invoking Smalls. Pure scalar validation alone is insufficient. Extract the
   first name/transform helpers only when their proof needs them; audit rollback
   for other policies as each family migrates.
5. **Document budgets from real data.** The sample includes a 4.29 MB area with
   nine stores and 628 item records. Map dimensions alone do not bound payloads.
   Choose general document/transfer/history budgets from the measured shapes.
6. **Client queue/history.** Replace the equipment session's one optional pending
   request with a bounded ordered queue when migrating general edits; preserve
   uncertain IDs and dependent edit ordering. UI-only failures after a committed
   edit must not be presented as an unsaved authoritative failure.

Simplification: reuse existing native serializers, tests and frame tracing;
group aliases/adapters by their actual semantic callee; do not extract every
helper up front or build a new benchmark framework. No new mutable production
state, pointer-heavy hot path or speculative generality was added. Phase 0 keeps
the current behavior intact and identifies exactly where later code must split.

Self-check: inputs/platform/assumptions and costs are explicit; all static
registrations and direct authoring routes have classifications; native invalid
input behavior and missing protocol quotas are distinguished; single-owner
lifetimes remain; measured and unmeasured results are separate. The next action
is the agreed two-client graphical checkpoint, followed by the saved-project
vertical slice, not a broad rewrite of handlers.

<a id="details-editable-field-coverage-2026-12"></a>

## Complete Details editable-field coverage across all 11 object types (2026-12)

All remaining authored Details/workbench fields across all 11 object types
(`Creature`, `Item`, `Door`, `Placeable`, `Sound`, `Store`, `Trigger`,
`Waypoint`, `Encounter`, `Area`, `Module`) are now wired end-to-end through the
existing server-authoritative assignment, capture, CAS, personal undo/redo,
validation, and exact native JSON checkpoint pathways (`propset_assignments`,
`text_assignments`, `authored_object_choices_v1`, `authored_object_details_v3`,
and single-v1 `RNOP`/`RNWI`/`RNPS`). No local-only bypasses, ad-hoc per-field
wire ops, or new protocol versions were added.

### Infrastructure added within existing generic protocols

- **Plain string & ResRef storage (`ObjectTextStorage`)**: added
  `propset_string`, `propset_resref`, `area_script`, `module_string`,
  `module_resref`, and `module_script`; enabled zero-arg `[[edit]]` on scalar
  `string` and `ResRef` propset fields (reflecting into `profile_text_assignments`
  with canonical lowercase `<= 16`-byte ResRef validation and GC-safe propset
  string writes). `object_comment` is explicitly rejected on `Module` (IFO JSON
  has no comment field); `object_tag` on `Module` patches root `"tag"`.
- **Native Area & Module fields (`PropsetNativeStorage::{area_fields, module_fields}`)**:
  table-driven `core.area.AreaFields` (28 fields: 3 independent Area flags, 18
  weather/lighting/fog fields including `fog_clip_distance` float and 6 RGB color
  ints, 7 rules fields) and `core.module.ModuleFields` (12 fields including
  `entry_position[3]` and `entry_orientation[2]` fixed float arrays).
- **Float, choice, and dynamic-array Details rows**: added
  `ObjectDetailsEditorKind::floating = 11` (`scalar_real` 16th column of
  `authored_object_details_v3`), 11 profile choice properties (`1..11`) in
  `authored_object_choices_v1` with strictly ordered options and fallback current
  entry, and single-element dynamic-array integer commits (e.g. `CreatureStats.skills`)
  through `BrowserArrayEdit`.
- **Profile counts (`nwn1.profile`)**: `profile_propset_assignments` = `326`
  (was `286`), `profile_text_assignments` = `108` (was `15`), compiled editable
  propset fields = `356` (was `289`), `manifest.schemas` = `20` (was `18`).

### Editable-field inventory by object type

| Object type | Newly wired editable fields | Explicitly kept read-only (and why) |
| --- | --- | --- |
| **Creature** | `Subrace`, `Deity`, `Portrait`, `Conversation`, 13 script ResRefs (`on_blocked`..`on_user_defined`), `Gender`/`Race`/`Movement Rate` choices, `Faction`, `Default Package`, `Corpse Decay Time`, `Immortal`, `Bodybag`, `Perception Range`, `Soundset`, `Good / Evil`, `Lawful / Chaotic`, `Natural AC`, `Challenge Rating` (float >= 0), `CR Adjust`, `Base Hit Points`, `Current Hit Points`, `Experience`, and per-skill ranks (`CreatureStats.skills` dynamic array, `[0, 255]`) | Derived totals/combat summaries; `ResRef` identity (file op); `Palette ID` (palette classification); `Classes` / `Feats` / `Spells` / `Appearance` / `Inventory` (edited via dedicated workbench tabs) |
| **Item** | `Unidentified Description` (`ItemState.description` LocString), `Palette ID` stays read-only while `Base Item` / `Model` / `Colors` / `Properties` use dedicated tabs | `Base Item` (dedicated appearance/item flow), computed cost/weight totals, `ResRef` identity |
| **Door** | `Faction`, `Current HP`, `Max HP`, `Hardness`, `Bash DC`, `Loadscreen`, `Portrait ID`, `Interruptable`, `Locked`, `Lockable`, `Auto Remove Key`, `Key Required`, `Key Tag`, `Conversation`, `Linked To`, `Linked To Flags` (choice), `Trap Type`, 13 script ResRefs (`on_click`..`on_user_defined`) | `ResRef` identity; `Appearance` / `Generic Type` (dedicated Door appearance control) |
| **Placeable** | `Faction`, `Current HP`, `Max HP`, `Hardness`, `Bodybag`, `Animation State`, `Portrait ID`, `Static`, `Interruptable`, `Locked`, `Lockable`, `Auto Remove Key`, `Key Required`, `Key Tag`, `Conversation`, `Trap Type`, 13 script ResRefs (`on_click`..`on_user_defined`) | `ResRef` identity; `Appearance` (dedicated Placeable appearance control); `Inventory` (dedicated tab) |
| **Sound** | `Volume Variation`, `Priority`, `Hours` (bitmask `[0, 16777215]`), `Times` (choice), `Pitch Variation` (float >= 0), `Minimum Distance` / `Maximum Distance` (floats with `0 <= distance_min <= distance_max`), `Elevation` (float), `Random Range X/Y` (floats >= 0) | `ResRef` identity; `Sounds` resource list (dedicated Audio list editor) |
| **Store** | `Gold`, `Markup`, `Markdown`, `Maximum Price`, `Identify Price`, `Black Market Markdown`, 2 script ResRefs (`on_open`, `on_closed`) | `ResRef` identity; `Store Inventory` / `Will Buy` / `Will Not Buy` (dedicated Store tabs) |
| **Trigger** | `Faction`, `Trigger Type` (choice), `Loadscreen`, `Portrait`, `Cursor`, `Key Tag`, `Linked To`, `Linked To Flags` (choice), `Highlight Height` (float >= 0), `Trap Flag`, `Detectable`, `Disarmable`, `One Shot`, `Trap Type`, 7 script ResRefs (`on_click`..`on_user_defined`) | `ResRef` identity; polygon geometry (viewport region editor) |
| **Waypoint** | `Appearance` (`[0, 255]`), `Linked To` | `ResRef` identity |
| **Encounter** | `Difficulty`, `Difficulty Index`, `Faction`, `Spawn Option` (choice), 5 script ResRefs (`on_entered`..`on_user_defined`) | `ResRef` identity; `Creatures` spawn list & spawn points (dedicated list/viewport editors) |
| **Area** | 3 flags (`Interior`, `Underground`, `Natural`), `Lighting Scheme`, `Shadow Opacity`, `Sun Fog Amount`, `Moon Fog Amount`, `Fog Clip Distance` (float >= 0), 6 RGB lighting/fog color ints, `Rain/Snow/Lightning Chance`, `Wind Power` (choice), `Day/Night Cycle`, `Always Night`, `Sun Shadows`, `Moon Shadows`, `No Rest`, `PvP` (choice), `Skybox`, `Loadscreen`, `Listen Check Mod`, `Spot Check Mod`, 4 script ResRefs (`on_enter`, `on_exit`, `on_heartbeat`, `on_user_defined`) | `ResRef`, `Tileset`, `Width`/`Height` (immutable area geometry); `Tile` lighting/tiles (terrain editor) |
| **Module** | `Tag` (root `"tag"`), `Creator ID`, `Min Game Version`, `Expansion Pack`, `XP Scale`, `Custom TLK`, `Entry Area`, `Entry Position X/Y/Z` (floats), `Entry Direction X/Y` (floats), `Start Movie`, `Dawn Hour`, `Dusk Hour`, `Minutes Per Hour` (`>= 1` on write), `Start Year`, `Start Month` (`>= 1` on write), `Start Day` (`>= 1` on write), `Start Hour`, 18 script ResRefs (`on_acquire_item`..`on_user_defined`) | `Comments` (read-only: IFO JSON has no comment field); `Areas` / `HAKs` (separate project/module membership lists); `UUID` / `Version` / `Save Game` |

### Verification evidence (2026-12, CPU/headless)

- Full build: standalone `cmake --build --preset default` — **PASS**, zero compiler warnings in modified/added files.
- Formatting & static checks: `git clang-format --diff` clean; `./scripts/ci/preflight.sh --static-only` **PASS**; `python3 issues/server-editor-audit.py --check-ledger` **130/130 PASS**.
- Test suites (all 4 run sequentially with `NWN_ROOT`):
  - `rollnw_workspace_targets_test`: **1,049 passed**, 2 skipped, 0 failed (includes `tests/server_editable_fields.cpp` covering Area/Module native fields, plain strings/ResRefs, GC root pinning across full minor/major GC and discard, all 11 choice properties including UTS Sound `Times` `0=Specific Hours..3=Always`, all 6 Area RGB color Details rows, checkpoint JSON roundtrip, and out-of-range/non-canonical rejection)
  - `rollnw_browser_test`: **478 passed**, 1 skipped, 0 failed (includes `DetailsV3ParsesFloatDynamicArrayAndReadOnlyModuleComment`)
  - `rollnw_workspace_transport_test`: **325 passed**, 1 skipped, 0 failed (includes `ConnectedEditableFieldsCommitUndoRedoRejectAndCheckpointAcrossObjects` verifying connected Details delivery of all 6 Area RGB color rows, commit/undo/redo/reject/checkpoint across Module, Area, standalone Creature blueprint, placed Door, and placed Sound)
  - `rollnw_test`: **3,649 passed**, 10 skipped, 0 failed (full suite); **1,906 passed**, 3 skipped, 0 failed (`ObjectsText.*:Client*:Server*:Smalls*` after review fixes)
- Explicitly unverified: interactive GPU/Wayland graphical shell and Windows runtime checks remain separate.
