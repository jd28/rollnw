# Received Sound resource collection authoring

> **Closed 2026-12-16.** Received Add, Remove, ordering, selector and drag tests passed alongside peer and crash recovery checks. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Tier 2. In progress, 2026-11-24. Native arrays, read codecs/replicas, profile policy,
native assignment/inverse transforms, versioned messages, journal replay,
checkpoint overlays and retained history are verified in CPU fixtures. Default
profile exposure and received Remove/reorder now pass connected standalone/CAF
checks. Add/resource drag, two-peer and process-crash acceptance remain pending.
Parent: [server client plan](../server-client-plan.md).

## Problem, real inputs and limit

Sound resource lists already display server rows, but Add, Remove, reorder and
resource drag still require a client-native Sound. Restore those existing controls
through generic resource-reference array assignment. Do not add a Sound wire
operation, change native JSON, or download audio to append a reference.

Observed inputs:

- `nwn1/propsets.smalls`: `SoundState.sounds: array!(ResRef)`.
- `nwn1/object_list.smalls::sound_resources_page`: one displayed reference per
  ordered row, with paging. `toolset/ui.smalls` declares a 1,024-row list limit.
- `object_edits_encounter_sound.cpp`: native snapshot/add/remove/reorder preserve
  order and duplicates, reject empty references and lists over 1,024 entries.
- The Awakening `shared/blueprints/sounds/blue_bell.uts.json` contains one reference,
  `as_cv_belltower1`, in a JSON string array. This is a sample, not a distribution.
- `PropsetPrimitive` and `PropsetAssignmentValues` currently cover integer, real
  and boolean values only. Record assignment supports ResRef columns, but requires
  a struct element: coercing Sound storage into a record would change its schema
  and file format solely to accommodate transport.
- Existing scalar authored resource-reference edits are separate from array
  replacement; retain them. No change to intrinsic localized text is needed.

ASSUMPTION: the common gesture changes one displayed Sound list — affects queue
ownership and UI validation, not the batch admission contract. No frequency or
performance distribution has been measured.

Linux/Windows clients and the server owner thread pay bounded array capture and
copy cost, proportional to the references in selected arrays. Metadata is stable
per service generation; list revisions, selection and pending gestures are volatile.
No pointer to an interned Resref may cross Runtime teardown or a network boundary.
Reuse existing whole-array revision storage, compact history and checkpoint drains.
Unreleased codecs change on both endpoints together; preserving intermediate
numeric wire encodings is not a requirement.

## Chosen transform and contracts

Extend the existing typed-array path with a resource-reference primitive and an
owned string column. Runtime arrays remain `ResRef`; boundary values are bounded
UTF-8 strings. Do not add general arbitrary-text arrays or a second collection
queue. Existing scalar/fixed-array consumers must explicitly reject a shape they
do not support rather than interpret a new primitive as integer/boolean.

| Transform | Input / output | Ownership and lifetime | Failure policy |
|---|---|---|---|
| Schema binding | Reflected persistent dynamic ResRef arrays -> existing field bindings with resource-reference tag | Compiled once per Runtime generation | Reject transient, unsupported shapes or stale bindings |
| Capture | Batch of granted whole-array targets -> rows/offsets plus owned reference strings | Caller-owned snapshots, independent of Runtime/string pool | Existing field/element/byte caps; reject atomically |
| Edit preparation | Expected/desired arrays and exact field revisions -> prepared array replacements | Owner thread; reuse existing staging/publication | Compare exact order/duplicates; reject stale revision or invalid values before mutation |
| Durable admission/history | Prepared batch -> compact native-name journal rows and inverse values | Server store; UUID/path recovery identities remain unchanged | Durable receipt before acknowledgment; existing rollback and replay rules |
| Checkpoint | Dirty document plus accepted array overlay -> native JSON string array | Existing checkpoint owner | Preserve unrelated fields; retain existing external-change protections |
| Client gesture | Current list publication, selection and captured array -> desired array | Existing array-edit queue owns copies until outcome | Navigation cancels unsent work; stale selection/action rejects; submitted ambiguity retains intent |

Preserve existing generic 128-field, 16,384-edit-element and 1 MiB snapshot budgets;
charge string ownership and payload bytes before allocation/copy. Each reference
must obey `Resref::maximum_size`, no NUL, and valid UTF-8. Empty-reference policy
belongs to the selected profile: NWN Sound rejects empty entries and more than
1,024 entries. Do not require successful audio decoding or file existence as a new
authoring rule; existing native addition validates reference values, not assets.

Array conflicts remain whole-field conflicts. Reordering or adding one reference
changes the ordered list revision; two edits to that same list may conflict.
Disjoint objects/fields remain independent. Undo restores exact prior ordering
and duplicates, subject to the existing conditional history checks.

## Reuse, compatibility and implementation map

1. Native transform: extend `smalls/propset_snapshot.{hpp,cpp}` and
   `smalls/propset_edits.cpp`; reuse array preparation/publication and owned values.
   Extend existing tests with alternate-profile ResRef arrays, empty/duplicate
   values, malformed payloads, unchanged output on rejection and Runtime teardown.
2. Shared assignment: extend `server/propset_assignments.{hpp,cpp}`, replication
   binding/replica and the existing named-field operation/history/checkpoint path.
   Audit all primitive switches (21 source/header files currently mention the tag),
   including numeric-only client consumers. Add explicit rejection where support
   is not part of this slice. No profile field names enter these modules.
3. Wire/journal: allocate revisions against the current codec constants at
   implementation time. New primitive/string sections must never be emitted under
   an old version. Use the current layout on both peers and reject mismatched
   versions; do not retain intermediate encodings or fallback decoders. Exercise RNPS, snapshots,
   RNWI and RNOP boundaries, owned-byte limits, truncation and legacy journals.
4. Profile and UI: declare the Sound field/policy in NWN metadata; extend installed
   list edit bindings beyond Encounter-only guards. Reuse received list publication,
   array capture and gesture queues for Remove/reorder first, then the existing
   resource selector and WAV/BMU drag for additions. Preserve the original shell
   and collection controls. Never resolve a client-native Sound for a remote edit.
5. Acceptance: extend existing native, codec, connected-Sound and peer fixtures
   where practical rather than add duplicate boot scenarios. Cover standalone/CAF,
   duplicates/order, invalid and stale operations, personal undo/redo, exact JSON,
   crash-before-checkpoint and restart, independent clients, unchanged source
   resources and no native client-object mutation. Graphical/Windows checks remain
   separate under current launch constraints.

The simplification is extending one array value layout and its existing lifecycle,
not converting flat authored arrays to synthetic records, introducing a Sound
protocol, downloading audio, or creating another pending-edit state machine.
Capture and validation scan contiguous rows and value columns; strings own their
bytes because intern-pool indices are not portable across service generations.
This cold ownership cost is bounded; no claim of improved runtime speed is made.

## Done and evidence

Done requires all four existing controls to commit server-owned changes, observe
received results, undo/redo and survive recovery without changing schema/files.
The boundary inspection above is not implementation acceptance. Static command
coverage currently passes: `python3 issues/server-editor-audit.py --check-ledger`
reports all 129 IDs accounted for. That check does not prove any command is remote.

Open measurements: full Sound-list size distribution and costs at the 1,024-entry
profile limit. Measure capture/encode/admission with existing harnesses before
claiming latency; do not infer CI headroom from focused tests.

## Native Runtime support (2026-11-24)

Implemented a resource-reference tag and owned `resources` string column on
`PropsetSnapshot`. Binding accepts native dynamic ResRef arrays; capture reads
their flat storage without constructing temporary VM values. Snapshot budgets
charge both string headers and bytes before copying. Generic capture preserves
empty references and duplicates; NWN-specific empty/length policy is still to be
added at admission.

Whole-array preparation validates byte/element limits, UTF-8, NUL exclusion and
canonical reference spelling, then packs native Resref values for the existing
prepared publication path. Expected values compare exactly before any array
publication. Mixed primitive/reference rows retain whole-batch staging, existing
array identities and dirty tracking. Scalar/indexed primitive editing rejects
resource-reference rows explicitly; its existing separate text path is unchanged.
The temporary packing allocations are proportional to selected reference counts
and bounded by the existing combined-element limit. No speed claim is made.

Extended the existing mixed-array grow/shrink/inverse case and added one focused
case for invalid values, preserved prepared output, stale expected state, reorder
and owned snapshot survival after Runtime shutdown. All **198** selected
`PropsetEdits`, `PropsetSnapshots` and `ProfileDisplays` cases pass (84.041 seconds
for this local run). The client/main test target and focused workspace target
build at -j2; format and diff checks pass. Evidence:
`tmp/server-client-verification/resref-array-native/`.

Build correction: the first build used `rollnw_test`; CI deduplication had moved
these native cases to `rollnw_workspace_targets_test`. The latter was subsequently
built and is the executable that produced the 198-case result. No duplicate test
ownership was added.

This did **not** expose Sound editing remotely: compiler default assignment
reflection still excludes resource-reference arrays. Read-codec support follows
below; durable native-name history/checkpoint support must precede enabling
profile declarations or controls. Existing numeric encodings must remain unchanged.

## Read wire and replicas (2026-11-24)

RNPS v11 retains the v10 layout, permits primitive tag 3 only for dynamic
`core.types.ResRef` arrays, and permits an empty resource-preparation table.
At least one resource-array declaration is required for v11; manifests without
one keep their prior version/bytes. Decoding a resource-array declaration under
an earlier version rejects before publication. No Sound names are in the codec.

RNPB v3 uses the existing header/page rows, with each reference value encoded as
bounded u32 byte length plus UTF-8 bytes. Resource rows require v3 even if empty
or absent; numeric-only snapshots retain v2. Reject NUL, invalid UTF-8, excessive
length, unused/missing column values and invalid ranges. Charge vector/string
ownership as well as wire bytes against the existing 1 MiB budget before growing
buffers. Native capture transfers its owned reference column into the baseline;
replicas account for it, compare it when validating replay, and copy selected
pages into caller-owned output. No Runtime/string pool is needed to decode or
read those replicas.

Verification: **48** manifest/baseline/replica checks pass, including truncation,
downgrades, invalid shapes/type identities, malformed/oversized values, empty and
absent arrays, owned-budget overflow and changed-replay rejection. Existing numeric
byte fixtures pass unchanged. The complete protocol executable also passes:
**202 cases**, 1.447 seconds locally, covering surrounding view/transfer/rule frames.
Build -j2, format and diff checks pass. Evidence:
`tmp/server-client-verification/resref-array-wire/`.

This verifies structural read messages and replica ownership, not live host Sound
editing. Resource-aware change detection,
array assignment values, RNWI/RNOP revisions, profile policy and native JSON
checkpoint/history remain the next gates. Profile defaults still do not advertise
resource-reference array edits, and the UI remains disabled until these gates pass.

## Live native capture boundary (2026-11-24)

Next write prerequisite: extend the existing selected-profile array validator
with two owned string columns for expected/desired resource references. Bootstrap
validates the new 13-argument signature; migrate the two shipped profile wrappers
and synthetic hooks together. Validate four packed columns, reference syntax and
the 1 MiB owned-value budget before VM allocation. NWN alone enforces Sound's
1,024-entry/nonempty rule, retaining order and duplicates. The cost is bounded
linear validation plus copies into the existing VM hook, per candidate batch.
Success requires mixed numeric/reference policy tests, invalid-data rejection
before hook execution, unchanged caller values and NWN limit checks. This does
not enable writes before journal/assignment support is finished.

Extended the existing alternate-profile baseline lifetime case with a native
ResRef array. Server declarations bind its actual reflected field, explicit
grants capture ordered duplicates, and a native reorder is captured at the next
sequence without changing numeric columns. Outdated requests/grants reject and
preserve the prior output. The captured owned references encode/decode after
Runtime and object teardown. Capture leaves native bytes/dirty flags unchanged
and does not allocate VM objects in this fixture.

Write declaration compilation now explicitly rejects the resource-reference
primitive. Default reflection already excluded these arrays, but an explicit
profile assignment hook could otherwise expose them to unfinished three-column
assignment code. The existing invalid-declaration case covers rejection without
replacing previous compiled bindings. Remove this restriction only with complete
resource-array assignment support and its validation, not merely profile exposure.

Verification: all **60 PropsetSnapshots cases** pass (24.119 seconds locally).
After adding the declaration guard, both changed boundary cases pass again.
The focused target builds at -j2; format and diff checks pass. Evidence:
`tmp/server-client-verification/resref-array-capture/`.

This is direct server capture evidence, not subscription or connected Sound edit
acceptance. The current subscription implementation invalidates/reacquires these
views; historical references to `capture_propset_deltas` do not describe the live
code. Exercise that existing lifecycle when connecting authoring; do not add a
second update mechanism for this collection.

## Resource-aware profile admission (2026-11-24)

Next transform: extend PropsetAssignmentValues with an owned resource column and
the existing complete-array capture/prepare/inverse path with four-column
validation. Compare strings by content, retaining bitwise float comparisons.
Charge combined field/value/string storage before copying; reject malformed or
noncanonical references at native preparation. Numeric-only element/dependency
paths reject extraneous resources. Until RNWI/RNOP gain explicit versions, their
validation must reject resource values/descriptors rather than omit a column.
Native assignment declarations may then bind reference arrays, while profile
default exposure and received controls remain gated. Verify capture, no-op,
stale expected/revision rejection, reorder, inverse/redo and failed-batch atomicity
with alternate-profile fields; no Sound names in the shared implementation.

Implemented the next prerequisite above: the array policy hook accepts 13 typed
arguments, adding expected/desired string columns after the existing numeric
columns. Bootstrap checks this signature. Both shipped NWN wrappers and the two
synthetic profile hooks migrate together; no network or journal version changes
are part of this step. Four packed columns are checked before invoking the VM.
Combined candidate data is bounded to 16,384 values and 1 MiB of field/value/string
storage, including string headers and terminators; oversized or malformed
references reject before VM allocation. The profile receives copies, not writable
native arrays or caller buffers.

NWN's script now admits SoundState.sounds candidates with a Sound owner, no empty
entries and at most 1,024 references. Order and duplicates remain meaningful.
The generic C++ bridge contains no Sound field names, asset existence checks or
NWN collection limits. It preserves the existing feat policy. Resource-array
write bindings remain explicitly disabled until assignment/journal support lands.

Verification: **138 cases** across ProfileDisplays, NwnArrayValidation and
PropsetAssignments pass (54.595 seconds locally). The two existing host-array
capture/edit cases also pass, exercising explicit grants, durable commit,
undo/redo and profile rejection with the migrated synthetic hook. Added one
Sound-policy case and extended the existing mixed-column policy case; the latter
checks copied reference columns, malformed/unused values and caller preservation.
The Sound case also checks 1,024/1,025 limits and oversized-data rejection without
VM allocations or native mutation. Both focused/transport targets build at -j2;
format and diff checks pass. Evidence:
`tmp/server-client-verification/resref-array-policy/`.

The first run caught an overbroad mechanical signature replacement affecting the
unrelated scalar hook. Corrected that replacement and rebuilt before all results
above. This is policy admission evidence, not remote Sound list editing or recovery
acceptance. The remaining write-path work is unchanged.

## Native assignment and inverse batches (2026-11-24)

Next codec contract: RNWI v17 and RNWC v14 use the existing v15 assignment
layout (including counted empty dependency/record sections), followed by two
counted reference-string columns. Each string is u32 length plus UTF-8 bytes.
Require a resource-array row even when its values are empty; old versions reject
tag 3. Bound combined array-owned values to 1 MiB before string allocation.
Identity includes every reference byte and ordering. Existing numeric versions
and bytes remain unchanged. Capture queries remain unchanged: they already select
whole fields by declared IDs. Verify truncation, downgrades, ownership limits,
invalid references, empty arrays, capture equality and atomic failed batches.

PropsetAssignmentValues now owns a fourth resource-reference column. Complete
array capture, preparation and effect packing preserve ordered values and compare
strings by content; float changes retain their existing bitwise comparison.
Field revisions and prepared native publication are unchanged. Inverse batches
swap the owned columns and guard the accepted revision. Native preparation rejects
noncanonical references before publication. Mixed numeric/reference batches stay
atomic and a rejected preparation preserves a previous prepared token.

Capture charges both expected/desired values; admission bounds combined field,
value and string data to 1 MiB and 16,384 elements. Numeric element/dependency
paths reject extraneous resources. Mixed effect budgets count reference values.
The additional vector header is paid by every PropsetAssignmentValues instance;
string storage/copy work is paid only by acquired resource-array values. This is
an extension of the existing typed-column layout, not a Sound-specific operation.
No latency improvement is claimed.

The temporary declaration-level read-only guard is removed: explicit profile
declarations can now bind native reference-array assignments. Default profile
exposure remains unchanged. RNWI rejects resource value columns and its existing
tag check rejects resource-array rows; RNOP rejects resource columns and descriptors
before any numeric indexing/serialization. Thus incomplete wire/journal support
fails visibly instead of silently dropping the new column. Extend these codecs
with explicit versions, then recovery/checkpoint paths, before enabling controls.

Verification: **208 cases** across PropsetAssignments, PropsetSnapshots,
WorkspaceIntents and WorkspaceOperations pass. Added one alternate-profile
mixed-array case for capture, equal-content no-op, inverse/redo, reorder, stale
values/revisions, invalid strings, preserved prepared output and unchanged native
state on rejection. Extended existing intent/operation rejection cases to cover
unsupported resource values/descriptors; numeric encoding/replay cases pass.
Focused target builds at -j2; format and diff checks pass. Evidence:
`tmp/server-client-verification/resref-array-assignment/`.

Review caught a test-array resize applied to the wrong occurrence; it was corrected
and rebuilt before running tests. A rebuild retry also omitted the usual cache
environment and hit a read-only ccache path; the successful retry restored the
established /tmp cache settings. These results do not prove remote Sound editing,
durable resource-array history, crash recovery or graphical acceptance.

## Versioned resource-array intents and capture replies (2026-11-24)

Next persistence transform: RNOP v13 retains the v12 prefix, permits empty record
tables, and appends expected/desired counted reference strings. Only dynamic
resource-array descriptors select v13; old versions reject tag 3. Reuse the codec
Reader/Budget for a 1 MiB array-owned sub-budget, nested under the 4 MiB operation
budget. Recovery resolves existing path/UUID targets and field names, uses four
array-column offsets, then performs the existing conditional native preparation.
Checkpoint overlays compare references by string content and emit native JSON
string arrays. Verify journal roundtrip/downgrade/truncation, reordered field IDs
and live handles across restart, duplicate replay rejection, and exact checkpoint
JSON. No persistent identity or serializer format changes are needed.

Implemented RNWI v17 / RNWC v14 as specified above. New versions require a
resource-array row, including zero-length arrays; numeric-only inputs retain
their earlier version and bytes. Decoders explicitly reject resource tags under
older versions. The ordinary v15 assignment sections precede two u32-counted
owned reference columns. Empty dependency/record sections are normalized back
to their empty native representation. Query selectors remain unchanged.

Validation covers four packed columns, combined element and owned-value budgets,
bounded UTF-8 references with no NUL, and exact expected/desired equality in
capture replies. Decode charges string headers and bytes before allocation/copy.
Canonical request identity includes every reference byte and its position.
Invalid batch inputs preserve every destination, and failed replies do not replace
previous caller data. No Runtime/string pool is needed by these codecs.

The existing **64 KiB peer-frame limit** remains. Native/canonical validation has
a larger budget, so a valid candidate can still exceed a single peer frame and
be visibly rejected by encoding. No automatic splitting or weakening of atomic
array assignments was introduced. This matters for unusually long references:
the profile's 1,024-entry limit alone does not guarantee a message fits. Common
short NWN references and worst-case profile-limit costs still need measurement
with the connected Sound controls.

Verification: all 63 WorkspaceIntents cases pass, then the final expanded run
passes **109 intent/operation cases**, including existing numeric identity/replay
tests. Two focused codec cases cover reference ordering/content identity, mixed
numeric/reference rows, empty arrays, all truncation points, version downgrades,
invalid strings, unchanged batch outputs, owned-value overflow, and capture
equality. A near-frame-limit payload encodes, while the next larger payload
retains canonical identity but rejects network encoding without replacing output.
Focused target builds at -j2; format and diff checks pass. Evidence:
`tmp/server-client-verification/resref-array-intent/`.

RNOP journal encoding, native-name recovery/checkpoint application and connected
Sound authoring remain incomplete. The existing RNOP rejection remains in force;
do not advertise default reference-array writes or enable controls yet.

## Durable reference arrays, checkpoints and history (2026-11-24)

Implemented RNOP v13 with the v12 prefix and appended owned reference columns.
Empty record tables are permitted only under v13; v12 still requires records.
Earlier versions reject resource descriptors. Canonical UTF-8 references are
bounded, and malformed/unchanged/unused columns reject before output publication.
Numeric-only journal versions and bytes remain unchanged. A scoped child Reader
reuses the existing Budget parent relationship: its array-owned 1 MiB budget
charges the enclosing operation budget before allocations. The parent is borrowed
only during synchronous decoding; no pointer escapes the call.

Replay resolves the existing document path/child UUID and schema/field names,
then uses four column offsets and the existing conditional native preparation.
Checkpoint overlays compare reference strings by content in both native arrays
and source JSON, then emit ordinary JSON string arrays. No SQLite schema or
authored-file format change was introduced.

Retained history now counts actual resource vector/string capacities and compares
reference contents when restoring same-stream undo guards. It preserves the
existing foreign-edit/ABA rejection and releases owned history on owner expiry.
Shared array operations, not Sound-specific commands, perform these transforms.

Verification: the final **170 distinct cases** across WorkspaceOperations,
WorkspaceCheckpoints, ObjectHistoryTest and WorkspaceHistoryTest pass. The new
operation case commits the journal before native publication, closes/reopens the
store and Runtime with different handles/field IDs, resolves the child UUID,
replays once, rejects duplicate replay, checkpoints exact JSON and reloads that
file. A second nonempty reorder checks native/source content comparisons and
unchanged unrelated JSON. The same case checks truncation, old-version rejection,
malformed/noncanonical strings, unchanged failed outputs, and an oversized owned
column rejected under the nested budget. A new retained-history case checks
owned-byte accounting, same-stream undo/redo, a disjoint foreign edit, foreign ABA
rejection and owner-expiry release. Existing numeric history/replay tests pass.
Focused target builds at -j2; format and diff checks pass. Evidence:
`tmp/server-client-verification/resref-array-journal/`.

The first final filter spelled WorkspaceHistory without its Test suffix, so its
19 cases were run separately after the 151-case operation/checkpoint/in-memory
history run. The 170 total counts each case once. This proves the CPU journal and
history transforms; it is not a child-server SIGKILL test or received-control
acceptance. Keep default profile exposure/UI gated until the remaining profile,
binding and connected lifecycle checks are complete.

## Client queue value comparison — 2026-11-24

The existing `advance_browser_array_edits` queue now compares the owned resource
column against the displayed gesture before substituting captured revisions.
Previously only numeric columns were compared, allowing a stale resource list
with unchanged length to pass this client check. A mismatch now clears the unsent
gesture and reports the existing collection-changed diagnostic. The server CAS
remains authoritative.

`changed_assignments` also compares resource contents, so same-length reorder
gestures discard the personal redo branch; exact no-ops preserve it. Both checks
reuse existing vector equality, with linear string-content comparison and no
additional owned buffers or queue states. No measured performance claim is made.

The new queue regression exercises removal, same-length reorder, exact no-op,
and a server-side reorder between display and capture. It checks captured
revision use, ordered duplicate preservation, redo discards, and rejection without
outgoing intent. All **71 BrowserAuthoringTest cases** pass in the CPU-only browser
target; the -j2 build, clang-format and diff checks pass. Evidence:
`tmp/server-client-verification/resref-array-client/`.
This does not enable Sound controls or establish connected UI acceptance. Next:
profile exposure, installed resource-array list bindings, received control routing,
then the connected lifecycle checks above.

## Received Remove and schema exposure — 2026-11-24

Dynamic arrays of the exact native `core.types.ResRef` now receive default field
edit metadata. Scalar/fixed-array resource references remain outside this array
contract. The selected profile's existing assignment synthesis publishes the field;
the NWN Sound validation policy remains in the profile. This adds one reflected NWN
assignment (282 total), rather than a Sound-specific operation or codec.

Installed list bindings now accept a schema/field pair for the existing Sounds
section. The client resolves that pair against the received manifest and requires
a dynamic resource-reference array. Record-candidate names/parameters are rejected
for these bindings. An unrelated `other.Media.clips` fixture verifies that this
resolution does not depend on NWN schema or field names.

The existing Remove command routes external lists to the array queue. Inputs are
the complete displayed ordered row batch, selected row key/index and installed
publication; output is an owned expected/desired array with that row removed.
Capture supplies authoritative revisions. Order and duplicates are preserved;
no audio resolution or download occurs. Unavailable metadata, stale selection,
incomplete lists and conflicting queued work reject before submission. Unsent
gestures additionally retain the list host generation and cancel when the current
owner/publication is lost. Existing creature-array gestures keep their prior owner
checks. This adds a generation value to the existing queue, not a parallel queue.
Copies scale with displayed reference bytes on the client; server capture, wire
and assignment limits remain enforced. No latency improvement is claimed.

Verification: **74 distinct cases** pass: 64 propset/profile cases, eight installed
binding/list cases and two existing connected Sound lifecycles extended with
Remove. The latter cover standalone and CAF Sounds, ordered duplicates, an absent
audio reference, commit/undo/redo, reacquired rows, no local object mutations and
exact saved JSON preserving unrelated fields. No additional host lifecycle test
was introduced. The client and test targets build at -j2. Evidence:
`tmp/server-client-verification/sound-list-bindings/`.

Initial profile failures were two old assignment-count assertions. The connected
fixture initially omitted CPU viewer setup, reused a local name, and retained a
standalone presentation after closing its root; those fixture errors were corrected
before the final passing runs. The placed and standalone final cases both pass.

Remaining: received reorder, Add/catalog selection, WAV/BMU drag, two independent
clients, child-server crash recovery and graphical/Windows acceptance. The
connected removal cases exercise the existing command route with a headless Rml
host; they do not establish pointer/drag behavior in the full graphical shell.

## Received reorder implementation contract — 2026-11-24

Continue the Tier 2 slice through the existing managed-list drag UI. Input is one
completed drag (source/destination indices, row count, host generation, publication
and revision) over a complete received Sound list; output is the same array queue
used by Remove with one reference moved. This is a single UI gesture producing a
batch of one field; no separate singular mutation protocol is added. Copies cost
O(displayed reference bytes), capped by existing list/array/transport limits, on the
client UI thread. No performance improvement is claimed.

Keep external native callbacks and `push_reorder` rejected. A trusted publication
may opt into drag snapshot creation; snapshots retain generation/publication to
reject replacement/reset even if indices and revisions coincide. The client release
handler submits the existing Sound reorder command with that captured identity and
clears only drag decoration. The command rechecks identity and bounds before
constructing expected/desired arrays. No optimistic row rewrite, native Sound
lookup, VM mutation, new wire message or new event-dispatch system is needed.

Done: headless managed-list checks prove stale drag rejection and unchanged received
rows/callback suppression; existing connected standalone/CAF cases prove reorder,
undo/redo and exact saved order. Full graphical pointer acceptance remains separate.

### Reorder evidence

The release handler now submits the captured generation/publication and ordered
indices through the existing server command route. Received rows and selection
are not rewritten optimistically; native reorder callbacks remain blocked. Old
row markup cannot arm a gesture against a new publication, and replacement during
a drag cancels it. The existing command builds a whole-array move using the same
capture/revision queue as Remove, with no new network protocol.

**30 distinct cases pass**: 28 virtual-list, headless Rml managed-list, binding and
workbench-list cases, plus the two existing connected Sound lifecycles. Connected
checks exercise both move directions, invalid indices/generation/publication,
rejection of a pre-refresh drag, undo/redo, duplicates and exact standalone/CAF
JSON after subsequent removal. Existing native list tests remain green. The client
and test executable build at -j2; format/diff checks pass. An initial test argument
type mismatch was corrected before the passing build. Evidence:
`tmp/server-client-verification/sound-list-reorder/` (connected results in XML).

The full SDL release path is built but has not been exercised graphically. Add,
resource drag, two-client acceptance and child-server crash recovery remain open.

## Received Add contract — 2026-11-25

Tier 1 within this existing Tier 2 slice. Reuse the current Sound selector and
received list array queue. Add submits a bounded batch of reference names through
an in-process command; it is not a new network operation. The current complete
list and installed schema binding supply expected values; desired values append
in order, including duplicates. Reject empty/oversized batches, stale publications,
pending edits, wrong selection and capacity overflow before queueing. Profile
admission remains authoritative. No native Sound lookup or audio download.

Input is the selector's existing resource catalog (installed assets), typically
one chosen reference; batch path also supports multiple references within the
list limit. ASSUMPTION: one chosen row is the common gesture, not a measured
traffic distribution. Linux/Windows CPU cost is linear in existing plus appended
string bytes, bounded by the declared list and assignment limits. Reuse command
routing, selector lifetime checks and array capture/CAS/history. No new protocol,
VM callback or optimistic row mutation. Existing native editing remains supported.

Modify browser_lists.cpp, backend command registration, selector submission and
existing connected Sound fixtures. Done for selector routing: standalone/CAF
Add commit, exact received order, undo/redo and JSON checks pass, with invalid
reference/capacity rejection and no pre-ack list mutation. Resource drag and
peer/crash acceptance remain required to finish the family. Build -j2, no GUI.

Resource-drop integration uses the existing one-key drag state with two received
list identity stamps; no second source instance or array snapshot. WAV/BMU drops
require the same owner/surface and current list publication at release, then use
the same Add command. Invalid/stale gestures cancel; native commit rejects remote
gestures. Extend the existing headless drag case for both resource types, missing
local files, unchanged object count, and stale publication/generation rejection.
The selector accepts a pending queue result as successful submission. Both command
routes validate UTF-8 with the existing allocation-free utility before copying.

### Add routing evidence — 2026-11-25

Client/main test targets build at -j2. Eleven existing CPU/headless cases pass:
Sound catalog, native selector validation/history, native resource edits and the
resource-drag cases (extended for remote WAV/BMU, stale identities, no local source
load and native-commit rejection). Both connected Sound cases pass after adding
selector submission, append/duplicate order, undo/redo/undo and received rows to
the existing standalone/CAF lifecycle. Existing subsequent Remove/reorder and
final exact JSON comparisons still pass. The initial connected run failed because
the added fixture steps omitted its root-refresh operation before list reacquisition;
corrected the fixture, then both passed. Initial build also caught array-vs-vector
command arguments; fixed the call to the existing API. No additional test case or
executable introduced. Static ledger accounts for all 130 command IDs.

Evidence: `tmp/server-client-verification/sound-list-add/`. No full SDL graphical
acceptance claimed: connected selector submission and headless drag geometry are
verified separately; release integration is compiled. Remaining: include module-
owned audio from catalog metadata in the selector without fetching bytes, exercise
received selector open/select end-to-end, capacity rejection, peer and crash gates.
Do not mark the Sound family complete yet. Self-check: current generic array
contract reused, bounded copies/explicit rejection, no new wire or compatibility
layer; no performance or Windows claim.

## Module audio selector inputs — 2026-11-25

Tier 1. Existing catalog input is the ambient table plus installed WAV registry;
server module WAV/BMU rows may not exist in the client's partial cache. Feed their
resource keys as an additional batch to the same catalog builder, filtering audio
types and deduplicating by Resref after installed/localized entries. No bytes are
requested. Retain the key batch in the selector state for resource-generation
rebuilds; replace it on opening and clear it when the active catalog is cleared.

Input bounds inherit the validated server catalog. Cost: linear catalog scan on
open, owned Resource keys for audio entries, then the existing dedup/sort when
sources or resource generation change. Query filtering does not rescan the server
catalog. No new protocol, provider hierarchy or persistent cache. Empty/unavailable
inputs keep the existing diagnostic behavior; nonaudio keys are ignored.
Done: module-only audio appears through received open/select, Add/history works,
its cache completion flag stays false, and catalog sorting/dedup/filter tests pass.

The received-click test exposed two production gaps: its shared handler still
required a native scripting-host active object, and WAV/BMU catalog entries were
marked as automatic startup support. Follow existing received Details guards by
applying native-host identity only to local targets; remote edits still require
current server/list admission. Mark audio catalog rows non-startup: names suffice
for list authoring, while explicit resource requests remain supported. This removes
unnecessary startup bytes, without claiming a measured startup-time improvement.
The connected fixture checks the audio completion flag after opening/selecting.

### Module catalog and received-click evidence — 2026-11-25

All 39 distinct checks pass: 32 ServerBrowser/BrowserAssetAcquisition cases and
seven Sound catalog/native-selector/connected cases. Both standalone and placed
Sound cases now capture/apply actual Add and selector-row clicks using a server-
only WAV key, commit and undo/redo it, and assert that its download-completion flag
stays false. Invalid UTF-8 and 1,025-reference batches reject before queueing.
Existing exact final JSON checks pass. Catalog checks cover WAV/BMU dedup/filtering
and nonaudio exclusion; startup checks defer WAV/BMU while explicit bounded asset
acquisition checks remain green. Resource keys come from logical filenames, not
potentially truncated display labels. Build -j2 and diff whitespace checks pass.

Evidence: `tmp/server-client-verification/sound-module-catalog/`, including the
two discovered failures and passing results. No added test case/executable.
Self-check: existing catalog/batch and edit protocols reused; source keys are owned
across resource-generation refreshes and replaced on opening; no new compatibility
layer or audio transfer. No latency, Windows or graphical claim. Remaining Sound
family gates: independent peers, crash recovery, full graphical release flow.

## Peer and recovery acceptance — 2026-11-25

Tier 1 verification extension. Reuse the two existing actual-host Sound cases;
no new executable, boot scenario, runtime interface or layout. Input: ordered
reference arrays (including duplicates/missing audio), two independent streams,
and a placed Sound with persistent UUID. Output: identical captured arrays on
both peers, exact conditional personal history, and recovered native JSON.

Peer case: capture both peers before an append, reject the stale second write,
allow undo/redo alongside a disjoint volume edit, reject undo after another stream
changes the same array, then restore via that stream's inverse. Crash case: include
resource-array replacement in the existing durable scalar/Encounter batch, kill
before checkpoint, reload by UUID with changed handles, verify arrays and exact
CAF while preserving the decoy. Cost is a few additional bounded network requests
in existing Linux CPU fixtures; no CI headroom or latency claim. Run these two
cases at -j2 build, then record outcomes; graphical/Windows acceptance stays open.

Both extended cases pass (2.045 seconds total locally). Independent clients see
the same arrays, including duplicate and missing-resource references; stale
replacement and overlapping undo reject, while disjoint volume changes survive
undo/redo. The existing crash case recovers the combined scalar/resource-array
batch by UUID and verifies exact CAF output with its decoy unchanged. No new
wire operation or intent discriminator was needed. Evidence:
`tmp/server-client-verification/sound-peer-recovery/`. Initial sandbox execution
could not create sockets; the authorized local-network rerun passed. Build -j2
passed. No graphical/Windows or CI-headroom claim. Sound implementation and
CPU/network gates are complete; graphical acceptance remains outstanding.
