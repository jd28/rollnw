# Received Encounter spawn editing

> **Closed 2026-12-16.** Single Spawn and Remove passed connected history, checkpoint, peer and crash tests. Blueprint drops are covered separately. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Tier 2. In progress, 2026-11-23. Parent: [current plan](../server-client-plan.md).
Next visible controls: Single Spawn and Remove in the existing Encounter list.
Received command routing is implemented; actual host commit/history acceptance
remains open. This is a new authoring family, not completion inferred from the
spellbook record tests.

## Observed data and limits

`EncounterState.creatures` is an ordered `array!(EncounterSpawn)`, with four
columns: appearance int, challenge rating float, ResRef, and single_spawn int.
The native `pause_test_enc.ute.json` fixture has two identical rows (appearance
23, CR 399, resref pause_test_arch, single_spawn 0). Duplicates are meaningful;
do not sort, deduplicate, or identify rows by blueprint name. This one fixture
does not establish production cardinality or common value distributions.

Existing local snapshots cap lists at 1024 rows and reject empty ResRefs,
nonfinite CR and single_spawn outside 0/1. Appearance accepts its stored integer;
do not invent a catalogue constraint. The current checkbox command carries a
publication-derived row key, index, expected bit and desired bit. Remove carries
the selected row. Both currently dereference a client-native Encounter.
BrowserLists already owns the exact owner, root, host generation and publication
for received list data; reuse that identity instead of allocating another one.

ASSUMPTION: most gestures address one row of one selected Encounter — affects
client composition only. Server providers and admission remain batch-based.
Stable schema and UI bindings are loaded per runtime generation; row indices
and values are volatile and require whole-field revision checks.

## Decision and reuse

Use the existing record candidate/capture/intent path. Profile providers produce
complete detached candidates for remove and single-spawn change. Installed UI
bindings name their source, target schema/field and parameter names. Common C++
validates publication and marshals typed values; it contains no EncounterSpawn
layout or encounter rules. Do not add an encounter wire opcode or another editor.

Profile record validation currently accepts only six-column spellbooks. Extend
its dispatch by actual declared schema/field groups; preserve existing spell
validation and reject unknown targets. Encounter structural validation enforces
the local storage domain above. Forward policy permits one requested removal or
single-bit change, preserving every other row and column. History restores exact
captured records under structural policy and whole-field revision checks.

Keep complete-array conflicts: deleting a row changes subsequent indices.
Stale captures reject, even if a different row was changed by another peer.
Do not silently rebase the index or weaken whole-field personal undo.

## Batch transform contract

| Transform | Input/output and owner | Limits and failure behavior |
| --- | --- | --- |
| Candidate projection | Profile-owned owner/index/expected/desired batches -> detached ordered record arrays; no native mutation | <=16 unique owners; <=1024 rows per field; invalid owner/index/bit rejects before returning candidates |
| Capture and conversion | Existing field revisions plus received candidates -> owned BrowserRecordEdit values | Existing combined 16,384-cell, 1 MiB and wire limits; atomic rejection, no truncation |
| Admission/history | Whole-field expected/desired plus exact revisions -> existing durable journal and authoritative record publication | Check profile storage and forward policy before commit; inverse history uses exact retained rows |
| UI handoff | Current list key/publication + installed source/target bindings -> queued candidate request | Reject stale selection, busy authoring, absent bindings or changed parent; no local fallback |
| Refresh | Authoritative invalidation -> existing list reacquisition | Retain selected owner/section; removed row selection clears, never transfers to the row that shifts into its index |

Linux/Windows desktop CPU cost is linear in the selected arrays: four columns
are copied/compared and journaled, with existing bounds and transfer pacing.
The maximum 1024-row list may still exceed aggregate or wire budgets; reject
with the existing size diagnostic rather than promise all capped lists fit.
No measured latency claim. Live ObjectHandle lookup is required at the authority
boundary; candidate loops traverse contiguous indexed rows. No new pointer-heavy
hot path, background service, cache or persistent identity is needed.

## Implementation and gates

1. Extend profile record policy and detached candidates, using reserve/push
   rather than the known value-array slice limitation. Test duplicates, empty
   result, stale expected bit, out-of-range index and no source mutation.
2. Bind the existing Encounter list controls to declared candidate sources and
   target fields. Reuse BrowserRecordEdit; add list publication ownership to the
   existing asynchronous cancellation guard. Enable controls only with complete
   bindings and authority; scripts/console use the same guarded route.
3. Verify actual blueprint and placed-Encounter click/commit, denial, undo/redo,
   retained owner/section, exact JSON checkpoint and restart. Extend existing
   fixtures where useful; do not add process tests merely for each parameter.
4. Verify independent clients observe changes and same-array stale edits reject.
   Graphical/Windows checks remain open under the current no-GPU constraint.

Simplification: reuse record storage, codecs, selected-profile validation,
candidate assembly, journal, history and list renderer. No new transport or
generic action language. Sound ResRef lists, spawn insertion from blueprints and
inventory membership are separate data shapes and are not enabled by this slice.

Open implementation decision: the installed list binding currently only declares
presentation. Determine the smallest paired source/target extension from actual
command call sites; do not encode markup or widget layout in server metadata.

## Implementation evidence

Detached candidate providers are implemented in the NWN profile's existing
information-record module: removal takes an index; Single Spawn takes index,
expected and desired. Toolset-only declarations use the existing generic record
query. They cap 16 unique owners/1024 rows, reject invalid indices/bits and stale
expected values, and copy rows explicitly while preserving duplicate entries.
No record write grant or received control is enabled yet.

The focused `NwnPrimitiveValidation.EncounterCandidatesPreserveOrderedDuplicatesWithoutMutation`
case passes (`/tmp/encounter-candidates-tests.log`): typed columns, duplicate
ordering, stale/out-of-range rejection with unchanged output, removal to empty,
game-audience denial and unchanged native source. All 135 existing profile/
assignment regressions pass in `tmp/server-client-verification/encounter-candidate-profile/`.
Build at -j2 and format/diff checks pass. One focused case was added for this new
data family; no additional process/host test. Initial test member-name and nested
index parsing errors were corrected before passing verification.

Next: extend the selected-profile structural/forward admission policy for this
four-column family, then connect the actual list controls with publication guards.

Selected-profile admission policy is now implemented (2026-11-23). Explicit
assignment metadata includes EncounterState.creatures. The profile validates
four typed columns and stored domains, and dispatches mixed record groups without
changing the existing six-column spellbook policy. Forward Encounter batches
permit only one deletion or one Single Spawn change per collection; duplicate
rows/order and unrelated appearance/CR/ResRef values are preserved. Exact history
restoration uses structural validation, so inverse insertion remains possible
without admitting forward insertion.

The existing candidate test now also checks accepted toggle/removal, rejected
multi-toggle/CR change/empty ResRef/invalid bit, and inverse-only insertion.
Five focused candidate/schema-inventory checks pass in
`/tmp/encounter-admission-tests.log`; 135 profile/assignment regressions pass in
`tmp/server-client-verification/encounter-admission-profile/`. Explicit inventory
expectations changed from 280 to 281 assignment declarations and one to two
record families. Initial unsupported `while` syntax was corrected to the existing
Smalls `for (; condition;)` form. Build at -j2 and format/diff checks pass.

This verifies profile policy and reflection, not a durable Encounter host edit.
Received list controls remain disabled. Next is installed binding and command
routing, then real-host persistence/history/peer acceptance from the gates above.

Installed binding decision: retain the existing five presentation fields and
accept an optional seven-string authoring suffix (remove/single candidate sources,
schema/field and index/expected/desired parameter names). All-or-none declarations
avoid partial controls; no new script hook, nested action language or wire format.
Old five-field declarations stay valid/read-only. Only the existing spawn-control
surface consumes these two roles. The installed NWN UI declares its own names;
common code resolves and checks them against current server record metadata.

The batch selector handles up to four bindings into caller-owned output using
four fixed staging rows; metadata scans occur at selection, not per rendered row.
It rejects missing targets, unequal candidate layouts, wrong audiences and
missing/duplicate parameters atomically. Bindings own seven additional strings
per declaration; selected actions contain schema/field/source/parameter indices.
They convey no write grant. No latency claim or new transport state.

Implemented and verified: all three existing WorkbenchListDeclarations cases
pass in `/tmp/encounter-list-bindings-tests.log`, including shipped declarations,
old read-only fixtures, unrelated schema names, reordered parameters and atomic
failure. Nineteen existing ClientBrowserLists/ClientWorkbenchLists cases pass in
`/tmp/encounter-list-read-regressions.log`. Client/main build at -j2 passes in
`/tmp/encounter-list-bindings-build.log`; no new test cases. Actual command routing,
publication ownership in queued edits and control enabling remain next.

### Received command routing and stale publication checks

Single Spawn and Remove now queue existing record candidates through the
server-only backend route. Admission requires current owner, section, live list
subscription, accepted sequence, session/catalog generation and complete source
bindings. Busy/stale/unavailable authority rejects without native fallback.
The asynchronous record handoff retains list origin and host generation; closing
or replacing the owning publication cancels that authority.

External rendered rows carry host generation and publication values. Checkbox
capture compares them with the current host, and release rechecks captured
ownership. This prevents an old rendered row from acting on a replacement list,
including host reset where publication counters can repeat. Remove uses the
current host selection. No new protocol or per-row server metadata was added.

Verification: 23 existing list/declaration/rendered-widget cases pass in
`/tmp/encounter-command-routing-tests.log`; all 69 authoring regressions pass in
`tmp/server-client-verification/encounter-command-origin/`. The existing rendered
list fixture now verifies publication attributes, command capture and rejection
after republishing while old DOM remains, passing in
`/tmp/encounter-stale-dom-tests.log`. The -j2 build passes in
`/tmp/encounter-stale-dom-build.log`; an initial test wrapper/member compile error
was corrected. No additional test case, GPU launch or performance claim.

Next gate remains actual blueprint/placed Encounter command-to-host commit,
undo/redo, refreshed list, native checkpoint/restart and independent-peer checks.
These focused passes do not prove those gates.

### Actual owned-server edit lifecycle

Two connected CPU cases now pass for standalone and placed Encounters in
`ClientExternalWorkbench.EncounterSpawnControlsCommitUndoAndCheckpoint*`.
They use the rendered checkbox for Single Spawn and the console/backend route
for Remove, then exercise commit/undo/redo and reacquire the received list after
each accepted change. Owner handle and Spawns section survive restoration;
ordered duplicate entries remain distinct. The client mutation epoch/local undo
stack remain unchanged. Clean shutdown produces exact expected native JSON for
the blueprint or whole containing area, including unrelated fields.

Evidence: `/tmp/encounter-host-results.xml` reports two passing cases, 6.556
seconds locally; `/tmp/encounter-host-build.log` records the passing -j2 build.
These are two new lifecycle cases using one shared fixture helper, not one case
per parameter. This duration is not a hosted-CI budget measurement. Initial
fixture failures were missing list initialization after connection replaces the
service generation, and clicking before the list's applied acknowledgement.
The fixture now uses normal initialization after readiness and waits for current
live edit authority. A sandbox-only server startup rejection was rerun with
local-process/network permission. No GPU client was launched.

Still open: restart/reacquisition, two independent clients and stale same-array
admission, removed-row selection behavior in the normal refresh coordinator,
and graphical/Windows acceptance. These tests deliberately close/reacquire views
to inspect authoritative results; they do not prove incremental refresh UX.

The same two lifecycle cases now also pass clean shutdown and restart: a new
server world is confirmed, catalog/live handles are reacquired, and the received
Spawns list contains the remaining unchanged row with no selected index/key.
The native JSON still matches exactly after a second shutdown. Evidence:
`/tmp/encounter-restart-results.xml` (two passes, 10.303 seconds locally) and
`/tmp/encounter-restart-build.log` (-j2). The initial restart assertion incorrectly
treated an existing unselected list as a missing list; it now checks the API's
index -1/empty-key contract. No new cases were added for restart. This proves
clean-restart persistence, not crash-before-checkpoint recovery for this family.
Independent-peer/stale-array admission and normal refresh-coordinator behavior
remain next, along with graphical/Windows acceptance.

The placed lifecycle now uses `begin/advance_browser_area_loading` and retained
`BrowserAreaSceneReuse`, replacing its synthetic scene reconstruction. The same
two cases pass in `/tmp/encounter-refresh-results.xml`; -j2 build evidence is
`/tmp/encounter-refresh-build.log`. Every placed edit/history refresh preserves
the viewport scene generation while restoring the Encounter handle/Spawns
section. Remove clears selection (index -1, empty key) rather than transferring
selection to the row that shifts into the removed index. Restart remains covered.

The fixture supplies a module-owned SET and dummy-node MDL, following existing
CPU area-loader fixtures. The first attempt lacked base tile bytes; a subsequent
mesh-bearing fixture could not construct its render model with the null backend.
The final fixture exercises real acquisition and production retained-scene
handoff without GPU mesh upload. This is scene-ownership evidence, not visual
rendering or camera-input acceptance. The test drives the same workbench restore
and area-loading functions as the application but does not invoke its full event
loop. Independent peers, same-array stale admission and graphical/Windows checks
remain open.

### Independent peers and ordered-collection conflicts

`WorkspaceStartup.TwoClientsObserveEncounterRowsAndRejectStaleCollections`
passes with two independent connections, session caches and authoring streams
against one child server. Both install actual Encounter list subscriptions and
capture the same ordered field. Peer A toggles row zero; both reacquire the
changed list. Peer B's old capture targeting row one rejects, preserving A's
change. A's undo/redo reaches both clients. B then captures fresh state and edits
row one successfully; A's older undo rejects rather than overwriting B. Final
native area JSON matches both accepted changes and all unrelated fields.

Evidence: `/tmp/encounter-peers-results.xml`, one pass in 0.809 seconds locally;
`/tmp/encounter-peers-build.log`, -j2 build. One integration case was added for
this shared-array conflict contract. Initial compilation used the wrong RecordPage
member name (`floats` instead of `reals`), corrected before running. This test
uses generic record assignments directly; the two earlier connected UI cases
cover profile-candidate/checkbox/Remove routing. No new transport or production
state was added, and local runtime is not a hosted-CI headroom claim.

Remaining acceptance for this bounded slice: graphical/Windows checks and
family-specific crash-before-checkpoint recovery. Full application event-loop
behavior is not established by the CPU loader/coordinator checks. Spawn insertion
from blueprint drops remains a separate, unimplemented authoring operation.

### Crash before native checkpoint

The existing `SoundPlacementBatchRecoversByUuidAfterHostCrash` case now includes
an Encounter record edit in the same accepted batch. It kills only its owned
child server after acknowledgement, asserts the native CAF still equals the
pre-edit bytes, and restarts. A decoy area changes live allocation order: both
sound and Encounter handles differ after restart, while UUID recovery restores
the intended fields. The two duplicate spawn rows retain appearance, CR and
ResRef; only row zero's Single Spawn changes. The decoy bytes and unrelated
authored metadata remain exact, and clean shutdown writes the expected combined
JSON. No new test case was needed for this recovery gate.

`/tmp/encounter-crash-results.xml` reports that extended recovery case and the
two-peer case passing (1.815 seconds combined locally); the -j2 build passes in
`/tmp/encounter-crash-build.log`. CPU/network acceptance for Remove and Single
Spawn now covers controls, history, checkpoint, clean/crash restart, peer
invalidation and conflicts, and retained-scene restoration. Graphical/Windows
acceptance remains unverified. Blueprint-drop spawn insertion is next authoring
work, not implied by these two controls.
