# Server-owned client workspace — current plan

Updated 2026-12-16. Tier 2. **The server workspace, browsing, editing through Family 4, v1 protocol consolidation and Details coverage for all 11 object types passed CPU and headless verification. Graphical GPU and Windows runtime checks remain open.**
This index owns current status and priorities. Topic documents retain contracts,
open decisions and evidence. Historical results do not prove later UI acceptance.

The [closed index](closed/README.md#archived-2026-12-16) now holds the completed
authoring records and their acceptance evidence. Both outstanding
[Module regression tests](closed/server-inspector-validation-regressions.md)
passed on December 16. The [command ledger](server-editor-coverage.md) covers
140 static registrations including local weather, launcher and live DM commands.
See [current verification limits](#current-verification-limits) for remaining checks.

## Latest verification (2026-12-03, `toolset-editable-fields`)

- **Complete Details editable-field coverage across all 11 object types**: wired
  all remaining authored strings, ResRefs, scripts, booleans, bounded integers,
  floats, choices (`authored_object_choices_v1` properties `1..11`), dynamic-array
  integer elements (`CreatureStats.skills`), and native Area (`core.area.AreaFields`,
  28 fields) and Module (`core.module.ModuleFields`, 12 fields) fields end-to-end
  through the existing generic single-v1 server assignment/capture/CAS/undo/redo/checkpoint
  pipeline. Profile inventory: `326` scalar/record assignments, `108` text assignments,
  `356` compiled editable propset fields, `20` manifest schemas. See full inventory
  and explicit read-only list in [coverage ledger](server-editor-coverage.md#details-editable-field-coverage-2026-12).
- **CPU/headless verification (standalone `cmake --build --preset default`, zero warnings in modified/added files)**:
  - `git clang-format --diff`: clean
  - `./scripts/ci/preflight.sh --static-only`: **PASS**
  - `python3 issues/server-editor-audit.py --check-ledger`: **130/130 PASS**
  - `rollnw_workspace_targets_test`: **1,049 passed**, 2 skipped, 0 failed
  - `rollnw_browser_test`: **478 passed**, 1 skipped, 0 failed
  - `rollnw_workspace_transport_test`: **325 passed**, 1 skipped, 0 failed
  - `rollnw_test`: **3,649 passed**, 10 skipped, 0 failed (full); **1,906 passed**, 3 skipped, 0 failed (`ObjectsText.*:Client*:Server*:Smalls*` post-review)

## Previous verification (2026-11-28, post-rebase on `main` `98b5f666d`)

- **Protocol consolidation (single v1)**: all unshipped wire/journal protocol versions
  collapsed to single v1 (`RNPB`, `RNPS`, `RNVI`, `RNOP`, `RNHS`/`RNHI`, `RNWI`,
  `RNWQ`/`RNWC`, `RNWV`, `RNWL`, browser v1) with no unshipped fallback decoders.
- **Correctness/accounting review fixes**: committed replay preserves inverse
  restoration semantics without reapplying forward-edit policy, bootstrap outcomes
  acknowledge after publication so adoption progresses beyond the 1,024-outcome
  window, and replica storage accounting includes `manifest.resource_preparations`.
- **Authoritative editing Families 2–4**: Sound Add, Appearance & Item Properties,
  Inventory & Store (equipment, grid/store insert/remove, drag-and-drop), and Area
  & Blueprint lifecycle (`area.create`/`delete`, `blueprint.create`/`save_as`/`update`,
  `blueprint.references.*`, preview test actor) with catalog topology patches and
  tombstones. See [lifecycle authoring](closed/server-lifecycle-authoring.md) and
  [coverage ledger](server-editor-coverage.md).
- **Post-rebase CPU/headless verification (`cmake --build --preset default -j2`, zero failures)**:
  - `python3 issues/server-editor-audit.py --check-ledger`: **130/130 PASS**
  - `rollnw_workspace_protocol_test`: **204/204 PASS**
  - `rollnw_smalls_vm_test`: **55/55 PASS**
  - `rollnw_browser_test`: **476/476 PASS** (+ 1 skipped)
  - `rollnw_browser_scene_test`: **190/190 PASS**
  - `rollnw_workspace_test`: **80/80 PASS** (+ 1 skipped)
  - `rollnw_workspace_targets_test`: **1,042/1,042 PASS** (+ 2 skipped)
  - `rollnw_workspace_transport_test`: **320/320 PASS** (+ 1 skipped)
  - `rollnw_test`: **3,606/3,606 PASS** (+ 10 skipped; 3,605/3,606 on full run + 128/128 across all 13 suites in `tests/rollnw_client_browser_details.cpp` after renaming the fixture choice provider to `slot_choices` for ascending manifest order)
- **Explicitly unverified / open**: graphical GPU/Wayland interactive shell acceptance
  (blocked by Linux desktop-freeze constraint in this environment), Windows runtime
  checks, and hosted CI job duration headroom.

## Unreleased protocol policy

Client and server protocols under development change together. Do not preserve
superseded wire layouts, fallback decoders, aliases or version negotiation merely
to support intermediate builds that have never shipped. Reject mismatched versions
clearly and keep one current implementation. Historical compatibility tests below
are evidence of past work, not requirements to retain those paths.

Protocol consolidation is complete (2026-11-27): all unshipped wire and journal
codecs (`RNPB`, `RNPS`, `RNVI`, `RNOP`, `RNHS`/`RNHI`, `RNWI`, `RNWQ`/`RNWC`,
`RNWV`, `RNWL`, browser) now emit and accept single v1 schemas only, with no
fallback decoders or intermediate migration adapters. Earlier pre-consolidation
version numbers (`RNPS v11`, `RNPB v3`, `RNOP v13`, etc.) in the chronological
notes below are historical evidence only.
Preserving actual user project data and supported HAK/base-game imports remains
a separate requirement. No new compatibility layer without a demonstrated
consumer and an explicit requirement.

CI acceptance also requires a [runtime budget check](server-ci-runtime-budget.md):
full job duration is unmeasured. Duplicate ownership of 11 test sources has been
removed; actual hosted-runner headroom remains unverified. Do not infer CI headroom from focused passes.

## Current verification limits

The live NWN spellbook now uses profile-owned record arrays. Native ability
storage, capture/CAS, server admission, revision storage and shared preparation
source-removal fields are deleted. Old files normalize through the selected
profile; old journal values require conversion before replay. Cold compatibility
DTOs/codecs remain and are not a second live store.

The client and main/focused/transport tests build at -j2. Latest storage-removal
verification passes **270 distinct CPU/headless cases**, including graph accounting,
serialization, local and connected class/spell edits, undo/redo, save/reconnect,
current-record host crash recovery and two independent peers. Evidence and the
corrected connected-fixture failure are in the
[spellbook cutover](closed/server-spellbook-storage-cutover.md).

Full-host recovery of an accepted RNOP v11 ability journal now passes in the
existing class-replacement crash case, followed by a current-record edit and
second recovery. The two crash cases and 46 operation regressions pass in
`tmp/server-client-verification/spellbook-legacy-exact-budget/`.

CI cleanup assigns eleven shared test sources to one executable per configuration,
removing 234 duplicate case executions without reducing the unique test inventory.
The full CPU workspace target now passes: 1,032 cases, two optional corpus skips,
zero failures, 253.56 seconds locally. This run exposed and verified fixes for
three service-generation/propset-generation mismatches in membership history.
Client/server rebuild and eight real-host placement, peer and membership-recovery
cases also pass after correcting a missing insertion policy in a synthetic fixture.
See [CI runtime budget](server-ci-runtime-budget.md) for checks and remaining timing work.

Still unverified: graphical/Windows acceptance and actual CI time headroom.
Full editor command coverage remains incomplete. Do not treat these focused
results as acceptance of those broader requirements.

The record authoring boundary now allows a selected-profile validator for new
edits while retaining structural policy for undo. Existing profile/assignment
regressions pass (135 cases), plus the final two-case fallback check. NWN spell
rule integration now passes seven existing spell cases and 48 host authoring
cases, including forward-only rejection and retained undo/redo. Received known-spell controls and command routing now pass actual blueprint and
placed-creature host click/commit/undo/redo/refresh checks. The generic received-candidate
conversion now passes all 69 client authoring tests, including paged fixed-array
values, target limits and atomic rejection. Its asynchronous capture/query/close
handoff is now connected and passes the same 69-case suite with cancellation,
backpressure and restart checks. Installed Spells edit bindings now resolve server
candidate sources and matching record targets; 29 existing spell/browser tests
pass. Known-spell click/command routing now queues it with explicit Spells
publication ownership; 32 focused spell/UI tests and 69 authoring tests pass.
The two existing connected host lifecycles pass known-spell clicks and history;
33 focused spell/UI/restore checks pass, including non-default class/modifier
retention and cancellation for user navigation. The generic third query parameter now has explicit RNVI/RNPS/RNWV versions,
old-server admission checks and 253 passing protocol/reflection/acquisition/
transport tests. Prepared-use profile sources, installed bindings and received
controls now pass both connected blueprint/placed lifecycles, including direct
increment/decrement, history, refresh and exact saved-file comparisons. Another
135 profile regressions and two binding/declaration cases pass. Both host
lifecycles also verify a retained readied use through shutdown/restart and the
reacquired Spells view. The existing two-client class lifecycle also passes
profile-produced prepared-use commit/undo/redo/undo, invalidation and matching
received counts at both peers, preserving unrelated edits and final JSON.
Graphical acceptance remains open.
See [record collection authoring](closed/server-record-collection-authoring.md).

## Current status

- **Browsing:** the normal server-owned shell, tree, previews, dependency startup
  and session cache are implemented; the first slice was committed in `a64e57aa4`.
  Server connection supplies module identity. Documents open only on selection.
- **Authoritative editing:** text, scalar/fixed-array properties, spatial/spawn
  edits, scalar variables, terrain painting/erasing, Sound lists, Appearance &
  Item Properties, Feats/Classes/Spells record collections, Inventory & Store
  containers/equipment (including standalone preserve-reference identity), and
  Area/Blueprint lifecycle operations use server admission, compact durable v1
  records, personal undo/redo, and native JSON checkpoints. Command coverage
  passes the 130/130 audit ledger (`issues/server-editor-coverage.md`).
- **Identity and schema:** `ObjectHandle` is live identity. Document paths and
  area-object UUIDs identify recovery targets. Supported persistent schema fields
  are assignable by default; the toolset chooses which controls to expose.
  Transient gameplay state is outside durable authoring. Profile policy stays
  outside the generic protocol.
- **Presentation:** supported spatial, tile and membership changes update the
  existing area subscription and scene. Nonstructural refresh and nested inventory
  navigation retain scene/camera/selection where covered by CPU tests. Explicit
  resync reacquires within the existing acquisition lease; stale edit authority
  is retired immediately. See [refresh acceptance](closed/server-in-place-refresh.md).
- **Destructive terrain:** received-grid erase/void uses SET group fitting and
  hook occupancy, combined capture/admission, retained object history, and
  incremental tile/member updates. Actual NWN child-server cases pass void and
  two-cell grouped eraser commit/undo/redo, same-handle restoration and SIGKILL
  recovery. Those cases plus terrain/startup regressions pass **13 tests**.
  Combined tile/item undo also rejects after area close; **18 peer-authoring
  tests** pass. See [terrain contracts and evidence](closed/server-terrain-authoring.md).
- **Persistence:** accepted edits survive crashes; clean shutdown flushes native
  files for normal filesystem/version-control use. Scheduled coalesced checkpoints
  are implemented. Large-area serialization remains synchronous: observed pauses
  were 37.396/34.101 ms for the measured corpus case, not a sub-frame guarantee.
  See [checkpoint scheduling](server-checkpoint-scheduling.md).
- **Verification limits:** the user's earlier confirmation covers dragging,
  retained drop previews and waypoint orientation. It does not validate newer
  terrain gestures or other later changes. Graphical and Windows checks remain
  open; CPU/network tests are not substitutes. Do not launch the GPU client under
  the current desktop-freeze constraint.

Spellbook/class lifecycle and generic record authoring use the same reflected
record preparation, admission, durable history and checkpoint paths. Profile
scripts own class/spell rules; shared preparation carries typed record candidates.
See [spellbook cutover](closed/server-spellbook-storage-cutover.md),
[record collections](closed/server-record-collection-authoring.md), and
[class authoring](closed/server-class-authoring.md) for contracts, historical measurements
and verification. Earlier native-loadout milestones are superseded and preserved
as historical evidence in the cutover document.

## Active work and next gates

The dated finish order below records how the authoring families were delivered.
Use the [roadmap](../ROADMAP.md) for current priorities.

### Agreed finish order — 2026-11-25

This order supersedes older next-step notes below:

1. Finish Sound Add, including the existing resource selector and resource drag,
   and close the Sound family acceptance gaps.
   Add routing and headless WAV/BMU drag are implemented: eleven UI/native checks
   and both connected standalone/CAF cases pass. Module-audio catalog visibility
   and received selector clicks now pass too, with no audio download (39 focused
   cases). Both extended actual-host peer/crash cases pass: ordered resource
   arrays, stale writes, independent history and UUID recovery before checkpoint.
   Graphical/Windows acceptance remains open; proceed to Appearance/Item properties.
   See the
   [Add evidence](closed/server-sound-collection-authoring.md#add-routing-evidence--2026-11-25).
2. Finish Appearance and Item properties.
   [Active implementation contract](closed/server-appearance-authoring.md).
   Profile-owned selected candidates and coupled Creature body initialization
   admission are implemented. Exact native-policy JSON and commit/undo/redo pass;
   211 profile/assignment/history regressions pass. Existing Appearance commands
   now acquire a selected server candidate and submit generic integer edits;
   the connected Creature selector now opens, receives/filter options, rejects
   stale clicks and passes commit, undo/redo, refreshed values and exact saved
   JSON. All 88 targeted Appearance regressions passed before paging; the final
   paged Creature/Door/Placeable selector now passes 10 binding/connected cases,
   plus 82 generic authoring cases. The 16,500-row Placeable fixture exposed a
   native-return GC lifetime defect; its regression fails before the fix and
   passes afterward with all 56 native-module/configuration cases. Creature colors
   now use received palette controls and profile-owned candidates; the actual
   palette click, stale-click rejection, commit/undo/redo and saved JSON pass with
   16 UI/connected checks, seven primitive-policy checks and 82 shared authoring
   checks. Wings/tails now also use received selectors and profile candidates;
   model/None edits, in-flight field switching, stale clicks, history and saved
   JSON pass with 30 Appearance checks, seven policy checks and 82 shared
   authoring checks. Body-part option/candidate sources and forward admission now
   pass seven policy cases. Received body-list activation, model clicks, keyboard
   cycling, stale publication rejection, close, undo/redo and saved JSON now pass
   the connected checks; malformed option conversion also passes. Item
   model-option records, native `ObjectItemVisualState` and
   `ObjectItemPropertyState` assignment bindings (`PropsetNativeStorage::item_visuals`
   and `PropsetNativeStorage::item_properties`), Item appearance controls, Item
   property controls, placed-CAF scene retention, two-client peers, and `SIGKILL`
   crash recovery are now implemented and verified with zero new wire/journal
   versions (202 protocol, 16 target/policy/checkpoint, 38 client/unit/connected,
   and two-client + `SIGKILL` transport tests passing; graphical/Windows remain
   open). See [server-appearance-authoring.md](closed/server-appearance-authoring.md).
3. Finish Inventory and Store.
   Slices 3A–3D (standalone blueprint reference identity, Creature equipment
   equip/unequip/swap, inventory & Store removal, and `.uti` resource drag
   placement into grids, equipment slots, and Store categories) are implemented
   and verified on Linux CPU with zero protocol version sprawl (`RNWI v1` /
   `RNOP v1`). Protocol, target, 26 `ClientInventoryWorkbench.*`, 3
   `WorkspaceContainerAuthoring.*` (CAF, Store + Creature equipment, and
   standalone preserve-reference with uncheckpointed crash recovery), and
   `WorkspaceContainerPeer.TwoPeerWireContainerPlacementRemovalAndRevocation`
   tests pass; graphical/Windows remain open. See
   [server-inventory-authoring.md](closed/server-inventory-authoring.md#family-3-slices-3a3d-completion-2026-11-27).
4. Finish Area and Blueprint lifecycle.
   Implemented and verified on Linux CPU/headless network tests with zero
   protocol version sprawl: append-only dense catalog IDs + `"deleted"`
   tombstones in `browser` v1 `resource_patch`, all 10 lifecycle actions
   (`create_areas`, `delete_areas`, `create_blueprints`, `save_as_blueprints`,
   `update_blueprints`, `scan_blueprint_references`,
   `apply_blueprint_references`, `cancel_blueprint_references`,
   `restore_blueprint_references`, `set_preview_test_actor`) on `workspace` v1,
   client `CommandFlags::server_authoring` routing + `BrowserSession` topology
   patching + connected `preview.test_actor` routing. Protocol, two-peer GNS
   wire lifecycle (create/delete/tombstone, blueprint create/save-as/update,
   reference scan/cancel/apply/conflict-preserving restore, preview test actor
   manifest validation + forbidden-when-disabled), and read-only command-bus
   tests pass; graphical GPU and Windows runtime checks remain open. See
   [server-lifecycle-authoring.md](closed/server-lifecycle-authoring.md).
5. Protocol consolidation & review feedback fixes (2026-11-27):
   - Consolidated all unshipped wire/journal codecs (`RNOP`, `RNHS`/`RNHI`,
     `RNWI`, `RNWQ`, `RNWC`, `RNVI`, `RNWV`, `RNPS`/`RNPB`, `browser`) onto
     single v1 schemas with zero compatibility adapters or legacy ability
     payload branches.
   - Fixed all 3 correctness/accounting review items with focused regressions:
     (1) `ObjectAssignmentOrigin::durable_replay` so startup recovery replays
     accepted retained undos without reapplying forward-edit policy
     (`WorkspaceAuthoringTest.DurableReplayAcceptsRetainedUndoOfPrePolicyAuthoredValue`),
     (2) acknowledgment of `server-uuid-bootstrap` stream outcomes past the
     1,024-outcome window (`WorkspaceAuthoringBootstrap.BootstrapOutcomesAreAcknowledgedPastReceiptWindow`),
     and (3) `manifest.resource_preparations` replica byte accounting
     (`PropsetReplicaTest.ResourcePreparationMetadataIsAccountedAndEnforcesReplicaBudget`).

Families 1–4 and single-v1 protocol consolidation are complete on CPU/headless
verification and ready for the user's main-merge decision. Remaining open gates
are interactive graphical GPU/Wayland shell acceptance, Windows runtime checks,
hosted CI runtime headroom, and post-merge performance baselines
([server-performance-baselines.md](server-performance-baselines.md)). Chronological
slice notes from earlier gates are preserved below as historical evidence.

The next bounded collection slice is [Encounter spawn controls](closed/server-encounter-collection-authoring.md):
received Single Spawn and Remove through existing record candidates, preserving
ordered duplicate rows. Received command routing and stale-publication guards
are implemented: 23 list/UI checks and 69 authoring regressions pass, plus the
extended rendered-list stale-DOM check. Two actual owned-server lifecycle cases
now pass checkbox/Remove commit, undo/redo, received rows and exact blueprint/
area checkpoint JSON. The same cases also pass clean server restart and received
list reacquisition. The placed case now uses the production area loader and
retained-scene handoff: scene generation stays unchanged across edit/history
refreshes, and Remove clears row selection. The independent two-client case also
passes shared list updates, stale-array rejection, personal history and exact
final JSON. The existing sound crash case now also proves Encounter journal
recovery by UUID before native checkpoint, with changed live handles and an
unchanged decoy area. Graphical/Windows checks remain; the CPU fixture does not
prove full event-loop or rendered UX behavior. Creature-blueprint insertion into
the spawn list now has client routing and headless lifecycle coverage. Its
[source-backed record preparation design](closed/server-resource-record-preparation.md)
keeps blueprint resolution/accepted overlays on the server and profile derivation
outside the wire protocol; graphical and broader multi-client acceptance remain open.
Its preparation declarations now compile and validate at profile bootstrap;
114 profile regression cases pass, including an independent profile and the
shipped Encounter binding.
The Runtime candidate transform now also passes these 114 regressions, including
duplicate sources, two destinations and atomic rejection. Host resource loading
and accepted overlays are connected to it; seven placement-source cases pass,
including uncheckpointed source values, unchanged disk bytes and temporary-graph
cleanup. RNWI v16 and direct host durable admission now pass 61 codec and 52
authoring/placement-source cases, including receipt replay after source changes,
undo/redo, stale-revision rejection and exact checkpoint JSON. The two-peer
transport case now passes scope denial, stream isolation, successful commit,
receipt replay after scope closure and rejection of a new edit after revocation.
Client resource-intent history/discard handling passes all 69 authoring cases.
The extended actual-host crash recovery case and four peer regressions pass:
duplicate derived rows recover by UUID, with exact area JSON and unchanged
source/decoy files. Action metadata is now implemented in RNPS v10, with 22
manifest codec and 156 profile/binding cases passing. Its final five-case
network/recovery rerun also passes.
The client resource-record queue and advertised list-action selection now pass
70 browser-authoring and three list-binding cases. This covers captured revision
replacement, value-free submission, cancelled/denied/malformed drafts and
ambiguous submitted-intent retention. The pointer drag path is now connected to
that queue using resource keys, without local blueprint loading. Eight headless
drag/binding/cache checks and two extended owned-server lifecycle tests pass
(2026-11-24). Native project and installed HAK sources insert into standalone and
placed Encounter lists; undo/redo, unchanged source bytes/local object counts,
exact checkpoint JSON and restart reacquisition pass. The restart test exposed
and now verifies a fix for stale model-cache Resref keys across service replacement.
Evidence: `tmp/server-client-verification/encounter-resource-drag/`.
The existing two-client NWN Encounter test now also passes advertised-action
insertion, stale competing insertion rejection, shared received rows, personal
undo/redo, exact final area JSON and unchanged source bytes (2026-11-24).
Evidence: `tmp/server-client-verification/encounter-resource-two-client/`.
Graphical pointer acceptance and Windows runtime remain unverified.

1. **Finish normal editor coverage through real controls.** Use the
   [command/direct-write ledger](server-editor-coverage.md) for every family.
   Area placement/duplication, broader inventory/equipment authoring, remaining
   profile-specific collections, blueprint operations and area lifecycle still
   need their server contracts and acceptance. Start the next unsupported family
   with its existing UI and native transforms; prove operation, denial,
   undo/redo, restart and independent-client behavior before claiming completion.
   The next slice is [area duplication and placement](closed/server-object-insertion.md):
   source-preserving detached copies, fresh UUIDs, profile placement and sorted
   insertion records and initial insertion undo/redo are implemented and tested.
   The versioned request and live coordinator commit/retry/undo/redo/checkpoint
   pass regression checks, including peer lost-reply retry and actual child-server
   crash/clean restart recovery. The existing Duplicate command is wired;
   installed-copy selection and two-client incremental insertion/undo/redo pass
   headless checks without replacing the scene or camera. Received NWN door/mixed
   placement, occupied-hook rejection and restart recovery pass. Graphical command
   checks remain; blueprint placement is the next implementation slice. Accepted
   blueprint capture, exact winning-source binding and source-preserving instance
   composition are connected to the host and pass focused checks. Source comparisons
   detect accepted dependency edits and checkpoint publication without invalidating
   unrelated compact edits. Detached preview ownership/visual capture passes all-nine-
   kind, rollback and ordering checks using shared insertion machinery. Bounded
   per-peer preview retention/cancel/expiry and private source-stamp revalidation
   pass host checks. Shared object-visual codecs and paced compressed transfers
   pass 45 focused tests. Received preview capture/transfer/completion/cancel
   now passes loopback checks alongside host/source and peer-authoring regressions
   (24 tests). Client preview reception and detached ghost acquisition/install/remove
   are implemented; 6 focused CPU lifecycle/scene checks pass. Selected-profile
   placement preparation now resolves NWN hooks/spawn translation on detached roots;
   19 profile preparation/regression tests pass. Consuming drop preparation now
   preserves captured archives and rebuilds current collection indices; 40 distinct
   focused tests pass. The v11 pose-only drop request is implemented and 113
   codec/authoring/preview regressions pass. Retained-preview durable admission is
   now connected: 72 host/peer regressions pass, including received drop ownership,
   retry, undo/redo, checkpoint and SQL rollback. Production blueprint drag routing
   now uses server capture, asynchronous ghosts and durable drop submission, with
   late cancellation and creation selection handling. Client build and 71 focused
   headless regressions pass. Actual-client placement and duplication now both pass
   child-server crash-before-checkpoint recovery, clean shutdown and a third boot,
   preserving fresh UUIDs, accepted poses and source data. Two received CPU viewers
   now pass placement/undo/redo with independent caches, retained scenes/cameras,
   no authored CAF download and no native client object allocation. The received
   preview-to-drop test also acquires/moves/removes the initiator's ghost while
   keeping the other viewport and authoritative snapshots unchanged. Trigger/
   encounter polygon drawing now routes existing click/close controls through
   bounded v12 point submission, using received dimensions and a transient outline
   without client-native objects. NWN polygon validation is shared by toolset and
   server insertion policy. Client builds; 139 headless regressions pass, including
   polygon-bearing placement crash recovery and pose-only two-client updates.
   Door ghosts now use received appearances/tiles/occupancy and the shared NWN
   script hook mapping to preview the same snapped pose submitted to admission;
   87 focused headless tests pass. Actual trigger placement now also passes exact
   polygon crash recovery and two-client CPU geometry insertion/undo/redo with
   stable scenes/cameras (five creation/region regressions pass). Graphical
   gesture and GPU/two-GUI-process acceptance remain open.
   The next implementation family is [profile collection authoring](closed/server-collection-authoring.md),
   starting with the existing Feats add/remove control and a generic typed dynamic-
   array replacement contract. The generic path now includes structural field
   revisions, durable inverse history and received Feats control routing. Native whole-array staging/publication now preserves existing
   array identities. Whole-field capture/revisions and prepared server publication
   now pass 122 native/authority/mixed-assignment tests. The RNOP v9 array record
   section passes 96 codec/intent/history regressions. Whole-array checkpoint
   overlays now pass 102 checkpoint/operation tests. Shared mixed admission passes
   267 regressions, and native named-field replay passes 148 operation/authority/
   adapter tests, including service restart with reordered fields and objects.
   Personal array history and v9 durable history envelopes now pass 233 regressions,
   followed by 113 history/adapter tests including mixed scalar/array guard updates.
   RNWI v13 typed array assignment frames pass 200 intent/history/assignment/operation
   regressions. Array capture framing passes 92 adapter/peer regressions; native host
   capture under explicit whole-field grants passes 65 host/peer regressions.
   Peer capture now passes 138 regressions including loopback grant isolation and
   revocation. The generic copied-value profile validation adapter passes 133
   profile/history/adapter regressions, including independent-profile policy. NWN
   feat policy passes 16 profile regressions. Host mutation/undo policy integration
   passes 67 host/peer regressions, including committed array edits, undo/redo and
   durable policy rejection. Peer mutation wiring passes 67 host/peer regressions,
   including loopback commit/retry/undo and revoked redo. The generic client array
   gesture passes 63 client-authoring tests. Received Feats clicks now queue server
   edits; 150 component regressions pass, including a headless click with no local
   creature. Owned-server Feats click/commit/reacquisition/undo/redo/clean-shutdown
   persistence now passes for standalone and placed creatures, including explicit
   add/remove clicks and undo/redo for both operations. The 129 profile/compiler/array
   regressions also pass. Actual child-server Feats SIGKILL recovery passes with
   source JSON still unflushed and a different live handle after restart. Two-client
   collection admission now passes against the production host: disjoint creatures
   in one CAF, independent undo/redo, refresh signals and exact persistence. An
   unnamed-area checkpoint label failure found by that test is fixed. Automatic
   shell refresh and rendered two-client acceptance remain. The console Feats route now uses the received array path; actual connected
   console removal, undo/redo and CAF persistence pass. A rebuilt combined run of
   550 native/profile/assignment/history/journal/checkpoint/client/wire regressions
   passes. The design records corpus sizes and gates.
   Next creature-family design: [class authoring](closed/server-class-authoring.md).
   Class level +/- controls now use received numeric records and ordinary integer
   edits with retained class-ID dependencies. Dependency guards cover capture,
   durable replay and personal history; profile policy validates class slots before
   native preparation. Both manifests are correlated before widget publication.
   64 client-authoring and 20 Classes component checks pass. Two real child-server
   tests additionally pass standalone and placed level edits, pointer/console
   routing, retained identity, undo/redo, received-value reacquisition and exact
   native JSON persistence on owned-server shutdown. Evidence:
   `tmp/server-client-verification/connected-classes/`.
   Both fixtures also reopen a new owned server, receive persisted level 21,
   commit level 22 using newly acquired bindings, and verify the saved document.
   Evidence: `tmp/server-client-verification/connected-classes-restart/`.
   The connected fixtures now use production Details/Classes composition and
   section restoration through edits/history/restart (22 connected/component
   checks pass). This exposed and fixed dynamic skill arrays incorrectly offered
   as scalar Details controls; 54 authored-record/text regressions also pass.
   Class-level crash replay also passes: acknowledged edit survives SIGKILL
   before JSON checkpoint, with the level write and class-ID dependency rebound
   by UUID to a different live handle; decoy document remains unchanged. Evidence:
   `tmp/server-client-verification/classes-crash/` (Classes and Feats both pass).
   Full application scene-retention acceptance remains; root reacquisition is
   explicit in the headless composition tests. Class add/remove/replacement and spellbook cleanup now use profile record effects;
   connected save/reconnect, class crash recovery and two-peer checks pass after
   native storage removal. Full-host old-journal recovery also passes; full graphical
   scene-retention acceptance remains open. Earlier native lifecycle evidence
   is archived in the [cutover document](closed/server-spellbook-storage-cutover.md).

Received known/prepared Spells controls now have connected lifecycle and peer
evidence recorded above; their graphical acceptance remains open.
The next uncovered control family is [Sound resource collection editing](closed/server-sound-collection-authoring.md):
the received list works, but Add/Remove/reorder and audio-resource drag still use
native Sound objects. Extend generic typed-array assignment to resource references,
preserving the existing ordered `array!(ResRef)` schema, native JSON and UI.
No Sound-specific wire messages or audio downloads are required for list edits.
Native Runtime resource-array capture/replacement now passes 198 edit/snapshot/
profile regressions, including mixed batches, invalid/stale values, reorder and
owned strings across Runtime shutdown. Client and focused tests build at -j2.
RNPS v11/RNPB v3 read codecs and owned replicas now pass 48 focused checks and
the full 202-case protocol executable; numeric byte fixtures remain unchanged.
Live native binding/capture now passes the 60-case snapshot suite, including
reference reorder, stale grants, unchanged numeric columns and owned strings
after Runtime shutdown. Native resource-array assignments now capture, prepare,
publish and invert owned values, preserving numeric behavior; 208 assignment,
snapshot, intent and operation regressions pass. RNWI v17/RNWC v14 now carry
bounded owned reference columns; 109 intent/operation regressions pass, including
identity, truncation, downgrade and frame-limit checks. Numeric encodings remain
unchanged. RNOP v13 now preserves resource arrays through UUID/name-based replay,
native JSON checkpoint overlays and retained personal history. All 170 operation,
checkpoint and history regressions pass, including pending-journal restart,
nonempty reorder and exact saved-file checks.
Subscription invalidation/reacquisition, profile exposure, connected acceptance
and the four received controls remain pending.
The selected-profile array-policy bridge now carries bounded reference strings;
NWN Sound policy preserves ordered duplicates, rejects empty entries and enforces
1,024 entries without downloading assets. All 138 profile/assignment regressions
and two existing durable host-array cases pass. This does not enable remote Sound
list writes; profile exposure and controls remain to connect and prove against
real hosts, two peers and process-crash recovery.

The client array queue now checks resource contents before submitting captured
revisions and recognizes same-length resource reorders when discarding redo.
All 71 client-authoring cases pass. Sound Remove now uses installed schema/field
bindings and the server array queue; 74 profile/list/connected cases pass, including
standalone/CAF removal, undo/redo and exact saved JSON. Reorder now also uses the
server queue with captured list identity; 30 list/drag/connected cases pass,
including both move directions and stale-drag rejection. Add/resource drag,
two-client and graphical checks remain open. See the
[Sound slice](closed/server-sound-collection-authoring.md#client-queue-value-comparison--2026-11-24).

2. **Standalone inventory reference identity (resolved in Family 3 Slice 3A).**
   Preserve-reference semantics for standalone blueprint containers are
   implemented and verified with checkpoint + uncheckpointed crash recovery in
   `WorkspaceContainerAuthoring.StandaloneBlueprintContainerPlacementRemovalUndoAndCrashRecovery`.
   See [inventory completion notes](closed/server-inventory-authoring.md#family-3-slices-3a3d-completion-2026-11-27).
3. **Complete graphical/platform acceptance when permitted.** Exercise current
   controls, area refresh, selection, terrain painting, lights, eraser/void,
   cancellation, two-client behavior and shutdown through the full shell.
   Existing headless terrain coverage includes fitting, combined updates and
   crash recovery; pointer dispatch/rendered acceptance remains unverified.
   Recheck connection lifecycle and Windows runtime requirements in their topics.
4. **Finish checkpoint cost/failure acceptance.** Retain the completed durability
   checks while measuring large-document batches and latency distributions on
   the actual platform. The existing single-large-area test now passes on local
   btrfs/NVMe, with 76.4 ms and 103.7 ms synchronous checkpoint pauses; these two
   samples establish neither a latency bound nor gameplay suitability. The
   polling fixture now retries stable-read rejection during atomic replacement.
   Scheduled SQL failure and metadata-preserving external
   conflicts are covered; no automatic overwrite of external changes is allowed.
   See [checkpoint scheduling](server-checkpoint-scheduling.md).

Completed supporting work and its limits are recorded in
[Module authoring](closed/server-module-authoring.md),
[Variables](closed/server-variable-authoring.md),
[inventory](closed/server-inventory-authoring.md),
[terrain/lifecycle](closed/server-terrain-authoring.md), and
[structure cleanup](closed/server-client-maintenance.md).
Do not restart completed infrastructure merely because an old execution note says
it was still pending. Re-read current code and the latest relevant evidence.

## Requirements by topic

- [Ownership, live world and later connected-world gates](rollnw-server-live-world-architecture.md)
- [Authoritative commands, persistence, history and vault requirements](server-command-routing.md)
- [Complete editing coverage ledger](server-editor-coverage.md)
- [Authoring protocol migration stages](server-editor-protocol-migration.md)
- [Server identity and trust](server-identity.md) — fingerprints exist; verified mutual authentication remains gated work.
- [Process ownership, recents, readiness and shutdown](server-local-connections.md)
- [Module/dependency startup contract](server-module-dependencies.md)
- [Server performance baselines](server-performance-baselines.md) — post-merge measurement plan for edit latency, checkpoint/barrier interference, recovery, and bounded memory.
- [Measurement-gated parallel-area investigation](server-parallel-area-feasibility.md)

Remote roles/trust, shared vaults, travel/handoff, simulation policy and parallel
areas remain separate gated work. Their requirements do not authorize beginning
them before the current editing milestones or without their completed designs.

## Boundaries and verification

Retain the existing shell, GNS transport, resource precedence, profile reflection,
loaders and renderers. The server owns authoritative objects and admission.
Common protocols must remain reusable by gameplay clients. Modern authored server
documents are native JSON; legacy HAK/base-game reads remain supported. Do not
copy/download whole projects to browse, introduce another editor UI, or put
networking in core resources. Do not delete user databases or project data.

The [audit script](server-editor-audit.py) checks all 140 static commands in
its dedicated ledger: `python3 issues/server-editor-audit.py --check-ledger`.
Direct UI/script writes need the separate ledger checks as well.

[Historical evidence](server-client-evidence/README.md) retains requirements,
measurements and unresolved questions. The
[November progress-index snapshot](server-client-evidence/2026-11-18-progress-index.md)
preserves the previous index's chronological notes, including superseded status.
The [original relocation verifier](server-client-evidence/verify.py) checks the
pre-split plan and relocated anchors, but currently fails against the older
committed snapshot; see the [maintenance note](closed/server-client-maintenance.md#archive-verifier-baseline-mismatch).
Equipment-demo results are historical
records, never proof of a usable normal editor.
