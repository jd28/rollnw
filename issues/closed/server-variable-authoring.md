# Durable scalar variable authoring

> **Closed 2026-12-16.** All five connected controls, peer history and nested recovery passed. The roadmap marks Phase 0 complete. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Status: connected control-family CPU acceptance passed, Tier 2. Graphical and
Windows runtime acceptance remain unverified.

Current: all five Variables controls use server capture/admission, compact durable
records, field guards, personal history and native JSON checkpoints. Actual-host
checks cover controls, collisions, undo/redo, source-preserving shutdown, two-client
view replacement, Module crash recovery and nested waypoint UUID recovery with a
changed live handle. Peer tests cover competing captures, exact retries and
independent undo. This does not claim two rendered client windows, prior-lifetime
personal undo, or full editor completion. Evidence sections below retain the
implementation sequence; earlier temporary limitations are superseded explicitly.

## Observed data and scope

The existing Variables UI exposes add, remove, rename, change-type and set-value
commands. Its rows are keyed by `(name, type)`, not name alone. Editable types are
signed 32-bit integers, finite float32 values and strings. LocalData also retains
object/location values under the same name; scalar edits must preserve those.
The server already sends paged ScalarVariables data (16 owners, 128 rows/page,
16 KiB text and 1 MiB aggregate bounds). The migration began with client-local write helpers; connected controls now use
the server-owned path described below.
Schema/type tags are stable; names, presence and values change with edits.
ASSUMPTION: most gestures affect a few slots — affects staging strategy, not caps.

## Transform and boundaries

Use one batch of typed variable slots with explicit expected/desired presence
and values for all five UI commands. Rename/type-change is an atomic removal and
insertion; absence differs from zero or empty string. Server scope admission and
per-slot comparisons precede changes. Resolve UI collision naming once on the
server; journal the exact chosen destination and inverse. Reuse the existing
authoring stream, durable owner paths/UUIDs, compact journal, personal history,
checkpoint pipeline and received variable pages. Do not add per-widget messages.

| Transform | Data/ownership | Error contract |
| --- | --- | --- |
| Capture | Selected `(ObjectHandle,name,type)` slots → owned presence/value rows | Stale handle, unsupported type, invalid text/float or exceeded existing caps rejects batch |
| Prepare | Expected/desired slot batch → staged native changes and exact inverse | Duplicate destinations, same-slot conflict or failed allocation leaves native data unchanged |
| Commit | Existing admitted stream + prepared changes → durable operations then publication | Uncertain durability fences host; no client-local mutation fallback |
| Checkpoint | Durable document targets + selected slot changes → source-preserving JSON | Preserve other types under the same name, unknown fields, and unrelated variables |
| UI | Existing controls → selected received rows → captured assignments | No active native client lookup; stale page/control rejects or refreshes |

Linux owner-thread CPU verification first, -j2 builds, no GPU. Existing local
edits stage a complete LocalData copy before publication; inspect its allocation
and component-creation behavior before reuse. Do not assert constant-time edits
or latency figures. Preserve unrelated object/location data instead of rebuilding
tables from the scalar page. Keep wire protocols in server code, not LocalData.

## Implementation and acceptance

1. Fix native JSON serialization dropping same-name types: `to_json` currently
   uses mutually exclusive branches although `from_json` accepts independent types.
   Prove all-type instance round-trip and blueprint reference exclusion.
2. Reuse/extend native batch preparation, then integrate typed slots with existing
   assignment validation, field conflicts, inverse history and compact operations.
3. Patch native source locals by name/type, including absent slots and unknown
   data preservation; support Module, standalone and nested area owners.
4. Route all five existing commands and direct UI gestures through server admission.
5. Real-control add/set/rename/type/remove and undo/redo; two-client disjoint and
   conflicting slots; crash recovery; source preservation; invalid/oversized batches;
   no database from browsing and no local dirty/undo changes. Graphical/Windows
   checks remain separately recorded.

Simplification: reuse the existing scalar types and one slot transform, rather
than five protocols or whole-table replacement. No object/location authoring is
added by this scalar migration; their existing data must survive it.

## Native persistence prerequisite evidence

`LocalData::to_json` now emits each independently present type instead of using
mutually exclusive branches. `LocalDataJson.PreservesEveryTypeSharingAName`
compares complete JSON with all five types sharing a name, round-trips it,
checks blueprint exclusion of references and confirms deleting one scalar keeps
its sibling types. The existing scalar page/validation tests also pass: eight
tests total in `tmp/server-client-verification/scalar-variable-persistence/`.
The `rollnw_browser_test` target builds at -j2. No connected variable editing or
graphical acceptance is claimed by this prerequisite.

## Native typed-slot preparation

`ScalarVariables.hpp/.cpp` now provide `ScalarVariableAssignment` and
`prepare_scalar_variable_assignments`: 1..128 distinct expected/desired slots
against one existing LocalData table. Each row keeps its name/type identity;
rename/type-change is a removal plus insertion. Empty names remain representable
so imported slots can be removed or renamed. Presence distinguishes absence from
zero/empty values. Invalid types, non-finite floats, inactive payloads, invalid
text, excess bytes/rows, duplicate slots and stale expectations reject before
publication. The output owns a complete staged table, preserving reference types;
no ObjectManager lookup, component allocation, journal or network work occurs.

The transform compares every row against the original table, then copies once
and applies changes. For K source names and N<=128 assignments the current
preparation is O(N*K + N*N + K) plus string-copy cost, with O(K) staged table
storage; the existing page text/aggregate limits bound assignment payloads, not
the pre-existing table. No latency or constant-time claim is made. Temporary
source iterators never escape the call; output may alias input. Server integration
must aggregate owner batches and publish in its existing exclusive commit interval.

Ten CPU tests pass, including same-name preservation, failed-batch atomicity,
row-order independence, inverse application, aliasing and malformed/bounded input:
`tmp/server-client-verification/scalar-variable-slots-bounds/`. Build (-j2),
clang-format and diff whitespace checks pass. This is native preparation only;
server admission, counters, journal/checkpoint and UI routing remain unfinished.

### Native owner-batch publication contract

Extend the native scalar module with a prepared owner batch (<=16 owners, <=128
slots total). Resolve full live handles, stage each LocalData table, then reserve
missing component capacity before returning the token. Module locals use their
existing direct storage. Preparation changes capacity only; discard creates no
component. Publication validates generation/live owners and installs staged tables
in one exclusive owner-thread interval without another writer or component change.
Store handles and owned replacements, never pointers into the reallocatable
component array. Reuse ObjectComponentSystem's existing index/table storage; no
new component registry. Capacity reservation is linear in table growth when needed;
no measured latency claim. Integrate this token into PreparedObjectFields before
server admission/journal routing, and test discard, stale owners and consume-once.

Implemented in `ScalarVariables`, with capacity reservation in
`ObjectComponentSystem` and composition in `PreparedObjectFields`. Cross-owner
assignment storage is capped at 1 MiB, with 16 owners and 128 total slots. Moves
consume the source token; publication checks every owner before any table changes.
The caller must maintain the documented exclusive interval; this is not a second
concurrency or admission mechanism.

Thirteen Linux CPU tests pass in
`tmp/server-client-verification/scalar-variable-native/`. Added evidence covers
Module plus initially component-free Item publication, no preparation-time
component creation, consume-once, stale-owner whole-batch rejection, and mixed
comment/variable preparation retaining a prior valid token after a late failure.
The browser test target and its native/server/client dependencies build at -j2;
formatting and diff whitespace checks pass. Existing page/persistence tests remain
in the same passing suite. Server wire/effects/history/checkpoint integration and
actual Variables UI editing are still open; these tests do not establish them.

### Selected-slot capture contract

Server assignment capture needs exact slots, including absent insertion targets;
paged inspection cannot establish absence without enumerating every page. Add
`ScalarVariableTarget {owner,name,type}` and a native batch capture returning
owned `ScalarVariableAssignment` rows with equal expected/desired values and
presence. Reuse existing type/text/owner limits: 128 targets, 16 distinct owners,
1 MiB payload, 16 KiB UTF-8 names/strings. Empty names can be inspected/repaired.
Reject duplicate slots, stale owners, malformed selections and oversized values;
leave all outputs unchanged. No component creation or mutation. Linear scans of
existing LocalData entries cost O(targets*names), bounded by 128 targets; no
performance claim. Server grants/versions remain outside this native capture.

Implemented selected-slot capture; 14 focused CPU tests pass in
`tmp/server-client-verification/scalar-variable-capture/`. The added regression
distinguishes present zero/empty values from absent scalar types and reference-only
names, checks equal owned before/after snapshots, and proves duplicate requests,
stale handles and selected NaNs preserve the complete prior output. The browser
target and dependencies build at -j2; formatting and diff checks pass.

Next integration is the explicit variable partition in `object_assignments`
(capture/admission/version guards/effects), `object_history` (slot matching and
personal inverse guards), `workspace_operations`/wire codecs (path/UUID durable
targets), and `workspace_checkpoints` (typed source-preserving locals patches).
Do not expose UI writes until these join the existing authoring transaction.

### Server assignment partition

Extend the existing assignment batch/effects/version ledger with variable slots,
not a separate authoring service. Exact sorted grants select `(owner,name,type)`;
capture returns guard 1 for untouched slots and retained guards thereafter.
Prepare checks grants, expected values and versions before staging native tables.
Keep updates by index and newly inserted keys in bounded vectors; reserve ledger
capacity during preparation and move-merge on publication. Names require owned
strings, unlike numeric text selectors: cap retained name storage at 8 MiB in
addition to the shared 100000-selector limit. Deleted variables retain their
guards until their full owner dies. No whole-ledger copy per edit. Sparse guard
lookup is binary search; new-key publication merges the sorted ledger.
Until downstream codecs/history/checkpoints support this partition, explicitly
reject it there rather than silently dropping rows. Verify native server capture,
grant rejection, disjoint slots, stale guards and exact inversion before wiring UI.

Server capture/admission/preparation/publication now carry variable assignments
and exact effects. Exact grants are checked before capture; each typed slot has a
retained sparse version. Preparation groups slots by native owner, checks the
combined owner limit, stages through PreparedObjectFields and reserves ledger
growth. Publication applies indexed updates and move-merges owned new names;
absent slots retain their guards. Dead-owner pruning removes those guards and
recounts retained name capacity. Payload limits are checked before value copies.

All 41 ObjectAssignments tests and 22 existing WorkspaceOperations tests pass in
`tmp/server-client-verification/variable-server-admission/`. The new server case
captures two independent slots, rejects missing grants, commits in reverse key
order, rejects a stale replay, and confirms deletion advances/retains the guard.
The workspace target builds at -j2. This does not establish variable recovery or
undo: variable forward/reverse history packing and intent/capture encoding
explicitly reject the new partition until their next implementation step. No
connected UI write route is enabled. These are current implementation gaps, not
permanent behavior or additional milestones.

### Forward/inverse variable packing

Reuse ObjectAssignmentEffects and the existing forward/reverse packer. Validate
bounded typed payloads, distinct targets and consecutive version transitions;
copy exact values/presence, swapping sides and selecting the after-version for
inversion. No live lookup or mutation during packing, so deleted owners can still
be represented in retained history; normal admission rejects stale live targets.
Include variable owners in the shared 16-owner cap. Explicitly keep native-file
operation capture rejected until its codec/checkpoint support exists, since the
packer becoming available must not make that older path drop variable effects.
Verify applying the inverse after a disjoint edit, inverse-of-inverse redo, stale
inverse rejection and malformed-effect atomic output. This is assignment reversal,
not yet the personal history stack or durable undo integration.

Forward/inverse variable packing is implemented. A common server payload validator
checks slot identity, active typed values, finite floats, UTF-8/NUL/text limits,
absence payloads and actual changes. Packing also validates distinct slots,
consecutive versions and the combined owner cap before publishing the result.
Workspace native-operation capture now has its own explicit variable rejection;
enabling packing does not allow an older persistence path to omit these effects.

All 42 assignment tests and 22 existing operation tests pass in
`tmp/server-client-verification/variable-inverse/`. The new test proves inverse
application after a disjoint edit, inverse-of-inverse redo, stale inverse rejection,
unchanged output after duplicate/bad-version/bad-absence effects, and explicit
rejection by the unfinished durable-operation path. Build at -j2 succeeds. Personal
history stream rebasing, wire encoding, durable operations/checkpoints and connected
UI routing remain unfinished.

### Personal history integration contract

Add variable guards/order to ObjectHistoryEntry and its prepared change view.
Reuse existing bounded stream entries, byte accounting, expiry, grants and
compensation admission. Sort indices by `(owner,name,type)` with borrowed string
views during synchronous comparisons; do not allocate key copies during rebasing.
Rebase only matching slots in the requesting stream when their recorded restored
value/presence and guard match. Other streams retain their guards. Charge both
payload sides, variable guard arrays and sort indices to existing history budgets.
Append the partition tag to preserve prior tag values. Durable history remains
explicitly rejected for variable entries/rebases until its format is extended.
Verify two-stream disjoint undo, same-slot conflict, consecutive personal undo/redo
rebasing and preservation of historical version transitions.

Personal in-memory variable history is implemented through the existing entry,
retention, compensation and publication paths. Variable effects contribute to
changed-state detection, owned-byte accounting, owners, sort indices, active
guards and prepared descriptions. Compensation passes current exact variable
grants through normal assignment admission. Rebases compare borrowed tuple keys
and exact presence/values within the requesting stream; durable history capture
rejects variable entries/rebases explicitly until its format implementation lands.

All 33 history tests and 42 assignment tests pass in
`tmp/server-client-verification/variable-personal-history/`. Added cases cover
two streams undoing disjoint variables, remote same-slot conflict without advancing
the failed stream, and consecutive personal undo/redo rebasing while retaining
historical version transitions. Build at -j2 passes. These are CPU in-memory tests,
not restart recovery, persistent history or connected-control acceptance.

### RNOP variable records

Append RNOP v5 without changing v1-v4 encodings. After the existing sections,
write 1..128 variable rows: durable owner-table index, bounded UTF-8 name, scalar
type byte, before/after presence bytes, then present typed values (i32/f32/sized
string). The name/type identifies one slot; rename is still remove+insert.
No live handles or version counters persist. Preserve the existing 4 MiB record,
32 MiB batch and 16-owner limits, and 1 MiB scalar assignment payload bound.
Reject invalid types/flags/owners, duplicate/no-op slots, non-finite floats,
inactive/absent payloads and incomplete/trailing frames; publish outputs atomically.
Until native checkpoint and replay consumers are implemented, explicitly reject
variable records there so codec acceptance cannot cause silent data loss. Test
all three types, presence changes, mixed records, old version selection, truncation
and malformed rows. Cost scales with selected operation bytes, not area size.

RNOP v5 variable encoding/decoding is implemented. The writer validates canonical
typed/presence payloads, owner use, duplicate slots and the scalar byte budget;
the decoder bounds strings/rows, validates presence bytes and publishes only a
fully validated record. Prior sections retain their layouts and records without
variables retain their earlier version selection. Replay/checkpoint consumers
explicitly reject variable sections until their next implementation step.

All 23 operation tests and 33 history tests pass in
`tmp/server-client-verification/variable-rnop-v5/`. New evidence covers integer,
float and UTF-8 string slots, insertion/removal presence, coexistence with existing
mixed operation sections, every truncation boundary and malformed owner, duplicate,
inactive/absent payload, non-finite, oversized and no-op rows. Build at -j2 passes.
This establishes the journal record codec, not successful durable variable commits,
restart replay or native source-file checkpointing.

### Native replay and checkpoint patches

Capture accepted variable effects into durable owner indices through existing
path/UUID bindings. Replay resolves owners, obtains current slot guards and uses
normal exact-value preparation with trusted recovery grants. Checkpoint staging
captures selected live slots at the required before/after cut, then patches
`locals` (Module root) or `components.locals` (other native objects) by name/type.
Copy each affected locals table once through existing semantic-field staging;
adjust JSON event accounting only for inserted/removed/replaced members. Preserve
unselected scalar/reference types and unknown metadata. Reject malformed selected
source rows or mismatched source/native values without publishing. Verify nested
area objects across runtime restart/reordering and compare whole source JSON after
checkpointing. Module/standalone graphical acceptance remains separately gated.

Capture/replay/checkpoint support is implemented, superseding the temporary variable
rejections in those paths. Capture uses existing durable owner bindings; replay
resolves current handles and slot guards, preserving recorded expected values.
Checkpoint patches compare both the selected live cut and frozen source values,
then preserve sibling types and unknown row metadata. Empty rows are removed only
when no metadata or other types remain. Module root locals and object component
locals share the same typed patch transform.

All 24 operation, 38 checkpoint and 42 assignment tests pass in
`tmp/server-client-verification/variable-replay-checkpoints/`. New tests cover
stable nested targets across runtime restart and reordered area objects, duplicate
replay rejection, full source JSON preservation and late failed checkpoint
preparation retaining the prior valid token. The additional Module mixed text/float
checkpoint test passes in `tmp/server-client-verification/variable-module-checkpoint/`.
Build at -j2, formatting and diff checks pass. These are native/runtime checks;
actual host crash recovery and connected variable controls are not yet accepted.

### Persistent history envelopes

Extend encode-only RNHS/RNHI to v5 when variable guards exist: RNHS appends the
variable count at offset 88 (92-byte header), RNHI at offset 36 (40-byte header).
Variable active guards/before-versions follow spawn columns in original effect
order. Earlier entries keep their exact v1-v4 layouts. Rebase offsets use each
entry's own header version and preceding column counts. Preserve existing bounds
and byte-exact metadata compare-and-swap in SQLite. These stored envelopes are
not a new restart undo decoder or authorization path. Test actual bytes and
metadata-only rebases, then commit the journal/history batch through WorkspaceStore.

RNHS/RNHI v5 encoding, variable guard columns, metadata-only rebases and exact
retirement metadata are implemented. Prior version selection/layouts are unchanged.
The temporary variable rejection in prepare_workspace_history is removed now that
all selected/rebased columns are represented.

All 11 stored-history, 25 operation and 33 in-memory history tests pass in
`tmp/server-client-verification/variable-stored-history/`. New envelope tests check
documented offsets, before/active versions and consecutive compensation rebases.
A real SQLite test commits variable RNOP plus history together, discards native
preparation, closes/reopens the store, replays the committed value after runtime
restart, and proves exact stored history metadata by rejecting a wrong retirement
guard before accepting the retained bytes. Build at -j2 succeeds. This is not a
restart undo decoder or an actual host SIGKILL/UI acceptance test; those claims
are not implied by storing the history envelope.

### Client capture/intent frames

Append variable selectors/assignments in RNWQ/RNWC/RNWI v5, retaining v1-v4 bytes
when absent. Exact selectors carry live owner/name/type; assignments add slot
version and before/after presence plus active typed values. Reuse the existing
64 KiB peer-message cap, 128 selected slots, 16 combined owners and 16 KiB text
limits. Oversized atomic batches reject rather than split. Canonical receipt
hashes include the same variable rows/order as peer encoding. Failed capture
replies contain no values; ready baselines require identical values/presence and
float bits. No wire selector grants authority. Test all frame families, retries,
malformed/truncated payloads, duplicate slots and unchanged older-version behavior.

RNWQ v5 variable selector encoding/decoding is implemented. Selectors retain
owner/name/type, including distinct types under one name and empty names for
repair. Queries enforce 128 slots, 16 combined owners, valid native variable
owner shapes, UTF-8/no-NUL names and the existing 64 KiB frame cap. Truncated or
invalid input preserves all output rows. Prior query versions remain selected
when variables are absent. All 42 intent/history adapter tests pass in
`tmp/server-client-verification/variable-capture-queries/`; the target builds at
-j2 and formatting/diff checks pass. RNWC/RNWI variable payloads and host routing
remain unfinished; variable selectors must not yet be emitted by client controls.

RNWI/RNWC v5 variable rows are now implemented as well. Integer/float/string
values, absence, slot versions and typed identities roundtrip through the existing
bounded batch codecs. Intent identity hashes include the same exact rows; changing
a desired value changes the receipt digest. Ready replies enforce equal presence,
values and float bits. Duplicate slots, mismatched identities, invalid versions,
inactive payloads and malformed text reject before output publication. Earlier
versions remain selected when variables are absent.

All 45 intent/history adapter tests pass in
`tmp/server-client-verification/variable-intent-values-final/`, including all-byte
truncation tests for variable intents/replies, changed and failed-baseline rejection,
and signed-zero preservation. Linux build at -j2, clang-format and diff checks
pass. No performance improvement is claimed: work is bounded linear encoding plus
the existing bounded duplicate scans, with owned decoded rows. Host variable grant
routing and the connected controls remain unfinished; codec support alone is not
end-to-end variable editing acceptance.

### Owner admission integration

Pass exact variable-slot grants through WorkspaceAuthoring capture, edit and
compensation calls into existing ObjectAssignments/ObjectHistory admission. Include
variable owners in source adoption, checkpoint ownership and notification cuts;
a mixed spatial/variable commit must retain the full snapshot publication boundary.
The existing bounded owner-thread prepare/SQLite commit/native publish interval
remains unchanged. Cost is the existing slot validation and bounded changed-owner
collection; no performance claim. Verify accepted variable insert/checkpoint/undo,
retry identity, stale edits and failed SQLite commits on fixture projects before
connecting peer grants or UI controls. No native change may precede durability.

WorkspaceAuthoring now passes exact variable grants through capture, edit and
compensation admission. Changed-owner collection includes variables, so source
adoption, dirty-document retention, checkpoints and publication cuts include them.
Mixed spatial/variable edits use the existing full snapshot boundary.

All 19 owner admission/bootstrap tests pass in
`tmp/server-client-verification/variable-owner-admission/`. New fixture tests
exercise variable insertion, unchanged source before checkpoint, exact retry
without a second commit, checkpoint materialization, personal undo with version
advancement, and forced SQLite failure preserving native/source/history state.
Linux transport-test target builds at -j2; formatting and diff checks pass.
Peer-owned variable grants, peer scope revalidation and connected UI remain open;
these tests call the composed owner directly, not the network client.

### Peer routing

Extend the existing owned WorkspacePeerFields columns with exact variable slots.
Capture checks each requested owner/name/type against explicit grants, or current
toolset scope before compiling a sorted grant batch. Every edit rechecks current
toolset scope; compensation rebuilds slots from the historical effects only after
owner scope checks. Grant updates stage all peers before publication and retain
existing caps. Reuse composed owner admission; no protocol row is authority.
Variable names require owned strings across peer lifetime; transient sorted copies
are bounded by 128 requested slots. Verify real loopback capture/edit/retry and
revocation/undo, then test toolset scope and connected controls separately.

Peer variable routing is implemented: capture and explicit grant installation
include exact variable slots, toolset capture compiles sorted current-scope grants,
edit admission revalidates scope, and toolset compensation reconstructs variable
grants from the recorded effects after owner checks. Existing native admission
still checks exact slots and versions. All 10 real-transport peer tests pass in
`tmp/server-client-verification/variable-peer-scope/`. New coverage verifies two
peers cannot share grants, same-name different-type slots require distinct grants,
wire insertion/retry, capture versions, undo permission revocation/restoration,
and mixed toolset text/variable edits invalidating the old view scope. Linux build
at -j2, formatting and diff checks pass. Client authoring reply matching and actual
Variables controls remain to be connected; network fixture success alone is not
UI acceptance.

### Client capture and history integration

Extend existing client batch comparison and reply matching, without a parallel
variable session. A ready capture must match requested variable count/order and
owner/name/type; the wire codec already validates equal baseline values. Include
presence/value/float-bit changes when deciding whether a new edit discards redo.
Only a committed outcome changes local history metadata. Work is linear in the
existing bounded rows, no new runtime layout or performance claim. Verify wrong
slot/owner/type replies and insertion/deletion/signed-zero history decisions before
connecting the controls.

Client capture matching now rejects variable replies with different owner/name/type,
order or count. Variable presence/value/float-bit changes participate in redo-discard
and committed history handling. All 34 client authoring tests pass in
`tmp/server-client-verification/variable-client-state/`, covering wrong-slot replies,
insertion/deletion/signed-zero change detection and history updates only after
commit. Linux browser-test target builds at -j2; formatting/diff checks pass.
The existing Variables events still invoke local-object commands and remain
read-only for server objects pending the server-backed command/draft route.

### Variable draft transform

Use one owned BrowserVariableEdit alongside existing authoring drafts: owner,
publication/request correlation and <=128 ScalarVariableAssignment rows. Derive a
single capture query from the rows, compare the returned baseline with the displayed
presence/value/float bits, retain server slot versions, and submit one atomic
intent. Rename/type transitions are two rows (remove/insert), not separate requests.
Stale UI publication cancels unsent drafts; disconnect clears drafts but retains
an already submitted ambiguous intent for existing reconciliation. No native client
object is consulted. Costs are bounded owned row copies and linear comparisons;
existing wire limits reject oversized batches. Verify stale baseline/cancellation,
server versions, atomic rename and disconnect identity before routing controls.

The owned variable draft transform is implemented. All 36 client authoring tests
pass in `tmp/server-client-verification/variable-drafts/`. New cases verify captured
server versions, rejection of a changed baseline without submission, stale-UI
cancellation, atomic remove/insert rename construction, and preserving a submitted
intent's identity across disconnect. Unsent drafts clear on disconnect. Build at
-j2, formatting and diff checks pass. The draft still needs command/UI producers
and the workbench advancement hook before users can edit received variable rows.

### First connected value-control route

Received variable value inputs now carry their snapshot publication and queue an
owned BrowserVariableEdit on Enter/blur. The workbench advances the draft through
capture/submission while the same object/publication remains current, including
starting authoring discovery when needed. Integer/float/string parsing retains
native domains and the 16 KiB string bound. Other variable mutation controls remain
disabled until their command routes are migrated. No local object lookup or local
undo is used by this route. Competing integer/string gestures reject a pending
variable draft. Escape suppresses blur commit before restoring the displayed rows.

The first CPU event test exposed two real routing omissions: external-object event
and keyboard guards were rejecting received variable inputs. Both now explicitly
recognize the value-control route with publication checks. All three targeted
variable-control tests and 36 authoring tests pass in
`tmp/server-client-verification/variable-controls-accepted/`; all 14 received-panel
regression tests pass in `tmp/server-client-verification/variable-ui-regression/`.
The new control test proves blur queues exact expected/desired values, stale DOM
and invalid integers do not queue, Escape cancels, and no native mutation/local
undo occurs. Existing local and read-only variable presentation tests also pass.
Production client and test builds at -j2, formatting and diff checks pass. This is
CPU RmlUi evidence, not graphical acceptance or a control-to-connected-host test.
Remaining work: connected control/host acceptance, command routes and add/remove/
rename/type controls, server-resolved collision names, two-client editing and crash
acceptance for the complete family.

### Connected value-control acceptance

Use the existing actual-owned-server Home fixture with a seeded Module integer
and same-name string sibling. Drive the real RmlUi value input through blur, pump
Home/variable subscriptions and the same draft lifecycle, then check the returned
value, server undo/redo and final JSON after owned shutdown. Compare the complete
JSON against the seeded source with only the selected integer changed. CPU-only;
this does not replace graphical or two-client full-family acceptance.

Actual owned-server value-control acceptance passes in
`tmp/server-client-verification/variable-host-control/` (one CPU-only test).
The Module integer changes from 7 to 19 through the RmlUi blur handler, the client
receives the updated variable table, server undo restores 7 and redo restores 19.
Owned disconnect checkpoints the result. Full saved JSON equals the original
fixture with only that integer changed; a same-name string sibling survives.
No client native mutation/local undo is observed. Production/test build at -j2,
formatting and diff checks pass. This proves the existing-value control path for
this Module fixture, not graphical acceptance, all scalar types or the remaining
add/remove/rename/type command family.

### Single-session gesture exclusion

While wiring remaining commands, inspection found spatial producer guards omitted
the new variable draft, and history submission allowed any unsent draft to be
overtaken. Add variable drafts to every spatial producer busy check, keep scalar/
string producers from overtaking spatial drafts, and reject undo/redo while any
unsent draft exists. This preserves the existing one-control-in-flight contract;
no queue, new state or performance claim. Verify every draft kind against undo and
redo, then rerun value-control regressions. Remaining variable command work is not
completed by these guards.

Single-session guards are implemented. All 37 client authoring tests, three
variable-control tests and the actual-host value-control test pass in
`tmp/server-client-verification/variable-exclusion/`. The new test rejects undo
and redo for each queued draft kind without creating a pending intent, emitting
wire bytes, advancing sequence or changing history. All six spatial producer
busy checks now include variable drafts. Production/client test builds at -j2,
formatting and diff checks pass. Add/remove/rename/type command routing remains
next; no additional control has been enabled by this correction.

### Shared command dispatch

Reuse ToolsetBackend's existing server-transform handler binding pattern for
variable commands. The app binds its live workbench; set-value/remove handlers
route to that received snapshot when connected and never resolve client-native
handles. The same bounded draft builder serves input values and commands. Check
active tab/context, external ownership, publication, exact name/type and one edit
in flight. Local workspaces retain existing handlers. Removal uses presence=false
with zero inactive values. Add/rename/type commands remain blocked until collision
semantics are implemented. Verify removal through the actual host, receive the
missing typed slot, undo, and preserve its same-name sibling in saved source.

Set-value/remove command routing is implemented using the app-bound live
workbench and shared draft builder. The extended actual-owned-server test passes
in `tmp/server-client-verification/variable-command-route-final/`: it removes the
integer slot, receives its disappearance, undoes removal, sets the value to 31
through the command bus, and saves the exact expected JSON with the same-name
string preserved. Clearing the server handler causes a connected remove command
to reject without queuing a draft. The three control tests pass in
`tmp/server-client-verification/variable-command-route/`. Build at -j2, formatting
and diff checks pass. The remove button remains disabled pending publication-safe
click routing; add/rename/type collision handling remains open.

### Received Remove button

Enable only the received remove button alongside value inputs. Stamp its DOM and
captured click with variable publication; reject stale DOM at capture and reject
changed publication/object/tab/module/context at release. Route accepted clicks
through object.variables.remove, never local handles. Add eight bytes to the cold
captured-click record; no new persistent state or performance claim. Extend actual
host acceptance to retain a pre-edit click across refresh (must reject), then
capture a fresh Remove click, receive removal, undo and verify saved JSON.

The received Remove button is enabled and routes through the server command.
All three control tests and the actual-host control test pass in
`tmp/server-client-verification/variable-remove-ui/`. The host test retains a click
from before value edits/refresh, verifies its release rejects without a draft,
then captures a fresh Remove click, receives typed-slot removal, undoes it and
verifies final source preservation. Pending command status counts as successful
queueing only in this click path; global CommandResult::ok semantics are unchanged.
Build at -j2, formatting and diff checks pass. Add, rename and type-change controls
remain disabled pending server collision semantics and their acceptance tests.

### Server collision capture design

Observed local policy: collisions are keyed by (name,type); a free requested name
wins, otherwise suffixes start at `_2`. Other types under the same name are not
collisions. Rename/type replacement releases its source before choosing targets.
For the current UI's one-source gesture, no-op same-name/same-type changes remain
no-ops; other source removals cannot free the requested destination's identity.

Resolve new destinations during server capture, not on the client or inside
replay. Add an explicit bounded new-destination selector flag to capture queries;
return ordinary absent variable baselines with resolved names. Scope admission
precedes native name lookup, and the resolved exact slots receive the existing
write grants. Explicit grants must independently permit the resolved slot; they
must not widen because a name was requested. The client accepts a changed name
only for a declared new destination, copies it into the draft, and submits the
existing v5 exact-slot intent. Durable records/history therefore need no new
representation. Capture does not reserve names: concurrent occupation between
capture and commit causes the ordinary absence/version conflict and asks the
user to retry. An already submitted retry keeps its exact resolved identity.

Resolver contract: <=128 requested new targets/16 live owners -> same-size owned
resolved targets, stable input order, type-specific `_2` suffixes, UTF-8/no-NUL
nonempty names <=16 KiB and <=1 MiB output text. Failure preserves the output
batch. Build sorted borrowed name/type keys once per owner, then probe against
those keys and earlier output slots. Borrowed keys live only within the exclusive
owner-thread call; they cannot escape. Cost is O(K) temporary key metadata and
O(K log K) sorting for existing K typed names per owner, plus bounded-request
candidate probes; no latency claim. Reuse LocalData and existing typed targets;
no reservation table, extra persistence IDs or new per-widget edit protocol.

### Name resolver verification (2026-11-14)

The capture-only `resolve_workspace_variable_targets` batch helper is implemented.
It preserves input order, chooses the first free typed name using the existing
`_2` suffix policy, and accounts for earlier destinations in the same batch.
Native locals are never changed or reserved. Outputs publish only after the whole
batch validates. This helper must be called after peer scope admission; it does
not itself confer access. No network or UI caller is connected yet.

Linux CPU `rollnw_workspace_transport_test` builds at -j2. All 22 authoring tests
pass, including three new resolver cases: type-specific collisions and suffix
gaps, duplicate destinations, no native mutation, invalid UTF-8/NUL/empty names,
stale/invalid owner, capacity rejection, atomic output failure, and a maximum-size
name that fits when free but fails when a suffix is required. Evidence:
`tmp/server-client-verification/variable-name-resolution/`. Clang-format and
`git diff --check` pass. No runtime performance or graphical acceptance claim.

Next: carry an explicit new-destination selector through authenticated capture,
validate returned names in the client draft, and enable Add/Rename/Type through
the existing exact-slot intent and undo pipeline.

### Collision-aware capture wire and peer admission (2026-11-14)

RNWQ v6 carries one 0/1 new-destination flag per variable selector. Empty flags
retain the v5 exact-slot encoding; a nonempty flag batch must match selector count
and contain at least one new destination. New names must be nonempty; existing
empty-name slots remain addressable for repair. RNWC/RNWI and durable records are
unchanged. This adds at most 128 flag bytes per capture, with existing message,
selector and owner caps; no performance improvement is claimed.

The authenticated transport first checks every original selector's scope, resolves
only new destinations in one batch, then independently checks the resolved exact
slots against explicit grants. Toolset grants are built from resolved slots.
Capture still creates no reservation. The resolver now has a server caller;
client draft validation and Add/Rename/Type controls remain the next integration.

Both affected test targets build on Linux CPU at -j2. All 46 intent/history adapter
checks pass (`tmp/server-client-verification/variable-new-capture/`), including v6
roundtrip, every truncation, invalid/empty flags and empty new-name rejection.
All 11 peer checks pass (`tmp/server-client-verification/variable-new-capture-final/`).
The new real-peer case proves a base-name grant cannot authorize its suffix,
explicit suffix permission enables an absent baseline, repeat capture does not
reserve a name, and an intervening accepted edit causes stale capture rejection
without overwriting either variable. The initial test used direct native writes
and returned not_committed; it was replaced with actual accepted edits to exercise
the intended conflict pipeline rather than an out-of-band fixture mutation.

### Client resolved destinations and Add control (2026-11-14)

Absent-to-present draft rows now request new-destination capture. Exact updates
and removals retain exact names. The client validates same owner/type, an absent
baseline, and either the requested name or canonical decimal suffix >=2, with no
leading zero/sign/trailing bytes. It copies the resolved identity into both sides
of the submitted row and retains the captured slot version. Rename drafts retain
source removal and resolved insertion in one batch. No journal format changes.

The existing Add button and object.variables.add command now queue an integer
named variable through the same server callback as Value/Remove. Server naming
handles collisions; no local object is modified. Button capture/release checks the
received publication and current object/tab, and busy-state exclusion is shared.
Rename and Type controls remain disabled pending their command integration.

Linux CPU evidence: production client and rollnw_test builds pass at -j2. All 39
client-authoring checks pass, including canonical-name rejection, occupied-target
rejection, resolved name/version submission and atomic rename draft preservation
(tmp/server-client-verification/variable-client-resolved-rename/). Three focused
controls and the actual owned-server Module test pass
(tmp/server-client-verification/variable-add-ui-final/). The latter clicks Add
twice, receives variable and variable_2, undoes the second, then verifies the full
saved JSON after shutdown along with prior value/remove edits. This is CPU RmlUi
and loopback evidence, not graphical/Windows acceptance. No performance claim.

### Rename control acceptance (2026-11-14)

The existing received name input is enabled with the current publication token.
Enter queues a two-row removal/insertion draft using the displayed typed value;
blur alone does not rename. Same-name requests are no-ops. Empty, oversized,
NUL-containing and invalid UTF-8 destination names reject before queuing. The
object.variables.rename route uses the same received-state callback, busy guard
and server capture as Add/Value/Remove. A small local operation enum replaces the
previous add/remove booleans; no new network or persistence representation.

Linux production/test builds pass at -j2, as do the three focused variable control
checks and actual owned-server Module test. The latter submits Enter through the
name input, renames variable into occupied score, receives score_2, verifies undo
and redo, and compares the full shutdown JSON while retaining both existing score
types. Evidence: tmp/server-client-verification/variable-rename-ui/. Formatting
and git diff --check pass. Type control integration, full-family two-client/crash
acceptance and graphical/Windows checks remain open.

### Type-control implementation contract

Observed existing set_type behavior resets the destination to its type's default
(integer/float zero, string empty); it does not convert the prior value. Preserve
that behavior. A received typed row plus requested type 1..3 becomes two guarded
slots: remove source, insert default destination. Same type is a no-op. Reuse
capture-time suffix resolution and the existing atomic durable batch/inverse.
Invalid type or stale publication rejects without native writes. Fixed two-row
staging cost per gesture; no performance claim or new wire representation. Done:
actual Type button cycles, collision does not overwrite a typed sibling, undo/redo
restore exact rows, and shutdown JSON matches the expected complete document.

### Type control and complete control-family acceptance (2026-11-14)

The received Type button and object.variables.set_type route now queue the same
atomic removal/insertion batch used by Rename. The button cycles integer, float,
string and back; destination values reset to the existing local defaults. Invalid
type values reject, same-type changes are no-ops, and publication/object/tab checks
prevent stale captured clicks. Collision resolution remains server-owned. No
native client writes or new durable/wire representation were introduced.

Production client/test builds pass on Linux CPU at -j2. Three focused controls and
the actual owned-server Module scenario pass after the final source changes:
tmp/server-client-verification/variable-type-ui-final/. That scenario now exercises
Value, Remove, Add, Rename and Type. Type cycles integer to float, checks undo
restores the original integer value and redo, then changes float to string where
an existing same-name string forces score_2. Full saved JSON preserves the prior
string and the same-name integer sibling, with the new string empty as expected.
Clang-format and git diff --check pass. This establishes connected control-family
coverage; two-client collision/disjoint-edit/personal-undo and abrupt-crash
acceptance remain open, along with graphical and Windows runtime verification.

### Two-peer conflicts and Module crash acceptance (2026-11-14)

All 12 real-peer authoring checks pass after adding competing-name and personal
history coverage (tmp/server-client-verification/variable-two-peer/). Two clients
capture the same absent score slot. Only the first commits; retrying the rejected
request remains rejected, while a new capture resolves score_2. Undo of the first
client's insertion preserves the second client's value. A further edit to that
second slot survives the first client's redo. This tests actual authenticated wire
requests and shared native ownership; it does not test two live Variables view
subscriptions or two graphical clients.

The production-host Module variable crash scenario passes
(tmp/server-client-verification/variable-crash-recovery/). It accepts one batch
removing score's integer, inserting renamed=33, removing drop, and inserting a
string. SIGKILL occurs before the native file is checkpointed; the source remains
byte-identical. Restart captures all recovered presences/values, then clean
shutdown produces the expected complete JSON, retaining the same-name string and
unknown source metadata. This is a fixture-owned child process and cache only.

Linux CPU builds, clang-format and git diff --check pass. Remaining Variables
acceptance: two-client live-view propagation and nested area-object crash recovery,
then graphical/Windows verification. No restart-personal-undo claim: the current
host deliberately retires prior-lifetime personal history while preserving durable
outcomes and recovery records.

### Two-client Variables subscription lifecycle (2026-11-14)

The production-host two-client view scenario passes:
tmp/server-client-verification/variable-two-live-views-final/. Both independent
connections install live Module and Variables interests. Each accepted disjoint
edit invalidates both Module roots and closes their dependent Variables interests.
The harness follows that explicit reopen/install lifecycle and verifies both fresh
variable tables after each edit and after personal undo/redo. A stale overwrite
rejects; shutdown JSON contains both clients' final values. No local project data
is used to construct the received tables.

The initial assertion expected Variables themselves to remain invalid. Inspection
showed parent invalidation queues child closes, so a child may instead be closing
or absent. The final test asserts invalid parents and unusable children before
replacement; it does not claim in-place updates or zero reopening. This is the
actual existing protocol lifecycle, not a production behavior change.

Linux CPU build, clang-format and git diff --check pass. This proves two-client
connection/view behavior alongside the earlier one-client RmlUi acceptance; it is
not two rendered windows or graphical responsiveness evidence. Next Variables gate:
nested area-object crash recovery with UUID-based target rebinding. Windows and
graphical runtime acceptance remain unverified.

### Nested area-object crash acceptance (2026-11-14)

The production-host nested Variables crash scenario passes:
tmp/server-client-verification/variable-nested-recovery/. A waypoint with a stored
UUID receives a four-row rename/remove/insert batch. The first run keeps a decoy
area live before opening the selected area. Following SIGKILL, startup recovery
and selection produce a different ObjectHandle (explicitly asserted), while the
persisted UUID resolves the accepted operations to the correct waypoint.

The selected CAF remains byte-identical after the kill; clean shutdown after
recovery matches the complete expected source JSON, preserving the same-name
string and unknown metadata. The decoy CAF remains byte-identical. Test fixtures
use legacy readers only to construct a native CAF; the host reads authored JSON.
This completes the identified nested-recovery CPU gate, alongside Module crash,
real-peer conflicts/personal undo, two-client view lifecycle and all five existing
RmlUi control routes. It does not establish graphical or Windows acceptance.
Linux -j2 build, clang-format and git diff --check pass.

Coverage mapping: all five object.variables command IDs in
[the command ledger](../server-editor-coverage.md) now have connected routes and
actual-control evidence here. Their historical local behavior/requirements remain
in the ledger. No inventory/topology, terrain, creation/deletion or multi-document
coverage is implied by completion of this variable-control slice.
