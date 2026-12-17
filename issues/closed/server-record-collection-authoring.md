# Reflected record collections for server authoring

> **Closed 2026-12-16.** Connected spell controls, peer history and recovery passed. The spellbook cutover removed the specialized live storage. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Tier 2. Design in progress, 2026-11-21. Parent:
[collection authoring](server-collection-authoring.md). This is required migration
work, not a new completion definition for the server-client plan.

## Problem and observed data

Primitive array assignments are generic; `ObjectAbilityLoadoutEntry` and the
ability partitions of assignment/history/journal records are not. They fix six
columns in core C++. NWN class cleanup policy is profile-owned, but that alone
does not make its storage and edit contract profile-independent.

Read-only inspection of 3,735 JSON files in The Awakening, excluding `.rollnw`,
found the following occurrences (including placed objects, not unique blueprints):

| Collection | Occurrences | Nonempty | Median rows | Maximum rows |
| --- | ---: | ---: | ---: | ---: |
| Stored ability_loadout | 162 | 162 | 36.5 | 199 |
| CreatureStats.special_abilities | 899 | 168 | 0 | 100 |
| EncounterState.creatures | 3,978 | 3,963 | 1 | 6 |
| SoundState.sounds | 342 | 342 | 1 | 25 |

These are file observations, not edit frequencies or performance measurements.
Missing ability components are absent from the first count. ASSUMPTION: a normal
record edit changes one collection on one owner; batching and admission must still
support multiple owners atomically.

Actual record shapes in `nwn1/propsets.smalls` include SpecialAbility (three integer
columns), EncounterSpawn (integers, float and ResRef), and LevelHistoryEntry (nested
arrays). Ability loadout is currently six native numeric columns. Schema metadata
is stable for a Runtime generation; record values and array cardinalities change.
The platform is the existing C++ desktop/server owner thread, Smalls component
storage, bounded GNS messages and durable SQLite journal.

## Reuse and boundary decision

- `smalls/record_snapshot.hpp` already defines owned flat RecordPage columns and
  typed values, reflection, paging and bounded capture. Reuse this representation
  and schema validation; do not invent a second record reflection system.
- `smalls/propset_snapshot.hpp`, `propset_edits.cpp` and `PropsetPool.cpp` already
  bind primitive fields and stage whole-array replacement, but explicitly reject
  record elements. Their primitive metadata cannot describe several column types.
- `ObjectValueComponent` already stores propset-owned inline record arrays.
  Its private primitive byte exchange is safe only after checked layout/ownership
  validation. Extend that storage boundary for validated flat value records; do
  not expose raw writable bytes to callers or replace retained array identities.
- `server/propset_assignments.*`, object assignments/history and workspace operation
  code supply grants, field revisions, exact inverses and durable owner rebinding.
  Extend these paths with reflected collection rows, not spell/class opcodes.

The chosen transform is whole-field replacement of flat value-record arrays,
addressed by ObjectHandle plus reflected propset schema/field. Whole-array CAS is
intentional: insertions invalidate positional indices. Different fields/owners
remain independent; same-collection changes conflict. No hidden index rebasing.

Required first field kinds are int/newtype, finite float, canonical bool, ResRef
and fixed arrays of those fields. ResRef is necessary for the observed encounter
records; numeric-only completion is insufficient. Reject heap strings, TextRef,
ObjectHandle references and nested arrays until their ownership/durable identity
contracts are implemented. Do not mark such collections editable and then fail
only at commit. Nested LevelHistoryEntry remains a separately recorded gate.

## Batch contract

| Boundary | Input / output | Owner and lifetime | Invalid input |
| --- | --- | --- | --- |
| Compile bindings | PropsetFieldRequest batch -> component-array type, complete reflected columns and checked native offsets/stride | Runtime generation; owned metadata, no retained AST pointers | Reject transient schemas, duplicate targets, non-value records, unsupported members or layout overflow atomically |
| Capture | Granted owner/field targets -> complete RecordPage values and field revisions | Caller-owned; no native/VM creation; borrowed storage ends at return | Reject absent/stale owners, unavailable storage, limits or unsupported field kinds; retain prior output |
| Prepare | Exact expected/desired collection batches -> owned native replacement buffers | Exclusive server owner-thread interval; no script/GC/service changes between prepare and publish | Check grants, schema, profile policy, complete rows, CAS, canonical values and revisions before any native mutation |
| Durable acceptance | Prepared effects -> named-schema/field records with path/UUID owner bindings and receipts | Existing SQLite transaction | Failure discards preparation; no success reply or native publish |
| Publish | Prevalidated replacement buffers -> same component nodes and incremented field revisions | Same exclusive interval; no allocation/failure after durable commit | Reject stale preparation before durability; no partial publication |
| Undo/replay | Exact inverse / durable rows -> same checked preparation | Personal stream, current grants; UUID/path rebind on restart | Reject intervening same-field writes; never replay old live handles |
| UI | Received records and profile commands -> same collection batch | Existing workbench/session publications | Stale selection and incomplete data reject; no client-native replicas |

Initial bounds reuse 16 owners, 128 selected collections, 64 columns per record,
16,384 combined before/after cells, and the existing 1 MiB staging / 64 KiB intent
limits. All caps apply before allocating and multiply rows/extents with checked
arithmetic. Oversized collections remain viewable by pages, but a whole-field edit
must report the concrete exceeded limit; never silently truncate. Metadata is
negotiated once; wire writes reference schema/field/column identities, not native
byte offsets. Explicit protocol versions change for new partitions.

Native packing is field-wise: zero padding, verify stride/offsets/alignment, compare
logical values rather than padding bytes. ResRef packing must use its existing
native value API. No generic memcpy of received bytes into component storage.
Prepared storage keeps node indices; transient borrowed header/storage pointers
are justified only by the existing exclusive owner-thread interval and never cross
the network, journal, or service generation.

## Implementation sequence and acceptance

1. Add checked record-array binding/capture/preparation beside existing propset
   and record snapshot functions. Use complete reflected schemas and private
   component storage exchange. Tests must use two unrelated profile schemas,
   mixed columns, empty/growing/shrinking arrays, rejected invalid input, alias
   preservation and unchanged outputs on failure.
2. Extend generic collection grants, revisions, assignment/profile validation,
   wire frames, compact journal, checkpoints and retained inverse history.
   Test multiple owners/collections and storage failures before connecting UI.
3. Declare NWN spell records in profile propsets; convert native loadout reads,
   class cleanup and existing spell workbench edits to those fields. Keep the
   working class UI during migration. No new native spell-specific edit API.
4. Migrate existing native JSON and durable ability records explicitly. Legacy
   GFF import/export stays in the profile adapter. Remove ObjectAbilityEdits and
   special ability assignment partitions only after data/recovery compatibility
   and the existing class tests pass. No deletion of user data.
5. Connect the existing spell and encounter controls to the same reflected record
   mutation contract. Verify real UI operation, denial, undo/redo, crash recovery,
   two clients and source-preserving checkpoints. Full nested record support and
   inventory ownership are distinct gates, not implied by flat records.

Cost is O((before rows + after rows) * columns) capture/validation/packing, plus
owned before/after values and one staged native buffer per changed collection.
This cost is paid on the server owner thread; desktop clients retain acquired
records. The observed 199-row/six-integer loadout needs 2,388 before/after cells
(9,552 value bytes), excluding metadata. This arithmetic is not a latency claim.
Measure representative capture/prepare/journal/checkpoint separately before
claiming a performance improvement. Do not promise sub-millisecond durability.

Simplification: reuse reflection, storage, publication, revisions and transport;
replace a complete bounded collection instead of building row-ID/rebase machinery.
Do not introduce an arbitrary object-graph editor, per-game wire layouts, or a
second UI. Plan B is to keep the working specialized path visibly transitional
until this replacement proves all required behaviors; never silently drop edits.

## Decisions to settle before migration publication

- Existing flags are uint32 while Smalls primitive integers are int32. Preserve all
  existing bits through an explicit profile conversion; do not assume only current
  corpus flag values exist or silently narrow the domain.
- Define versioned conversion for old native `components.ability_loadout` and
  RNOP/RNHS/RNHI ability records, including mixed old/new input and conflicts.
- Define the selected-profile preparation result for dependent collection edits
  so class cleanup returns generic field effects, not owner/source-removal tuples.
- Nested records, heap-managed text, and object references need their own explicit
  persistence/ownership design before they become assignable.

Status: checked native binding/capture and atomic preparation/publication are
implemented and verified below. Server admission, durable protocol/history and
end-to-end UI migration remain unfinished.

### Native binding/capture implementation contract

The first implementation uses `propset_records.hpp/.cpp` for owned local bindings
and Runtime batch methods. Bind up to 16 fields per call (the existing record
reflection batch bound); capture up to 16 pages of at most 128 rows. Full reflected
columns remain in existing RecordPage format. Component-array reads explicitly
skip dirty marking and reject absent storage. One shared reflection/capture call
enforces the aggregate byte budget, rather than resetting a budget per field.
No native write API or protocol admission is enabled by these bindings. Tests use
the non-NWN propset fixture with two different record layouts including ResRef and
fixed bool arrays; reject nested/managed types, invalid pages and stale owners,
check unchanged outputs and observe heap-allocation/dirty counters across capture.

Binding/capture verification: all 39 `PropsetEdits` tests pass, including the two
new record collection cases, in
`tmp/server-client-verification/record-collections-fixture/`. The focused group
was also run separately; it is not an additional unique test count. Mixed ResRef,
integer-newtype, float, boolean and fixed-boolean columns roundtrip through owned
pages, empty arrays retain schema, invalid later pages/overlap/stale owners and
unsupported bindings preserve prior output. Capture leaves observed VM allocation
counts and propset dirty bits/flags unchanged. Build and `git diff --check` pass.
The initial fixture used a heap string that the persistent component compiler
already prohibits; the corrected unsupported case uses TextRef. No compiler
restriction was relaxed. Native assignment/publication, wire/journal migration and
existing spell/encounter UI migration are still required.

### Atomic native record replacement contract

Reuse PreparedPropsetArrays and its existing publish path. Input is <=16 unique
owner/binding assignments, each with complete expected/desired RecordPages;
combined cells <=16,384 and packed before/after native buffers <=1 MiB. Require
canonical complete reflected columns, exact column offsets/counts, finite floats,
0/1 bools and valid canonical UTF-8 ResRefs without NUL. Pack field-wise into
zeroed owned buffers; compare native fields without comparing record padding.
Check live owner/node/type/cardinality and expected values before staging any
publication. Resource interning during preparation may retain capacity on failure;
object fields, array identities, dirty flags and prior prepared output must not
change. Publish uses the existing exclusive owner-thread interval, swaps buffers
without allocation and increments dirty state only for changed collections.
No pointer survives that interval; component node indices preserve aliases.
Tests must cover growth/shrink/empty, mixed columns, stale CAS, invalid later rows,
padding, no-ops, token moves/consumption and service invalidation. This is native
mechanism only; server profile policy/grants/durability remain required before UI
can submit record writes.

Atomic native record preparation/publication is implemented using the existing
PreparedPropsetArrays token. The private array-storage methods now describe flat
values rather than only primitive values; both paths use the same buffer exchange.
All 41 `PropsetEdits` tests pass in
`tmp/server-client-verification/record-array-padding/`, including successful mixed
record growth/emptying, stable aliases, signed-zero retention, no-op dirty state,
nonzero native padding, two-owner publication, invalid-later-row rollback, retained
prior preparation, stale CAS, malformed metadata/values, duplicate targets and
service-generation invalidation. Build, formatting and `git diff --check` pass.
No latency result is claimed. The compile first caught an unqualified UTF-8 helper;
it now uses the existing `nw::string::valid_utf8` implementation. No network record
writes are authorized yet; class/ability migration still uses the old path until
generic grants, compact durable records and history are implemented and verified.

### Shared manifest identity for record fields

Keep ObjectHandle/schema/field IDs and schema-major local binding positions. Add
an explicit record_array shape to local descriptions and a shared sorted record
schema table in RNPS v8; each record field references one table row. This avoids
putting a vector of columns in every primitive field or adding a parallel game-
specific grant namespace. Existing primitive manifests keep their v1-v7 bytes.
New manifests carry record columns once per distinct record type, bounded by
existing schema/column/byte caps. Reject record fields in all primitive capture
and scalar/primitive-array admission paths; metadata alone does not grant writes.
The local primitive binding description may retain record metadata to preserve
flat identity positions, but record values are read/written only through checked
record-array methods. Tests must verify mixed primitive/record IDs, independent
profile metadata, version roundtrip and deliberate primitive-route rejection.
Server record grants/revisions follow this metadata step; do not enable client
record writes before durable admission is integrated.


RNPS v8 metadata is implemented and headless verification passes (2026-11-21).
Record fields share the existing schema/field identity space and reference a
bounded shared record schema table. Installed-schema binding checks the record
columns, and primitive capture, baseline validation and assignment admission reject
record fields rather than treating an empty collection as primitive data.

Evidence: `tmp/server-client-verification/record-manifest-validation-fixed/`:
56 `PropsetSnapshots`, 41 `PropsetEdits`, and 132 profile/replication/assignment
regressions passed (229 total); build used `-j2`. The new independent-profile test
checks mixed field ordering, RNPS v8 encode/decode, local rebinding, invalid schema
IDs, mismatched installed columns, and primitive capture/baseline rejection.
The broader snapshot run exposed stale expectations from primitive-array default
assignment support; expectations now include those arrays and still exclude record
arrays. No GUI/GPU launch or performance measurement was performed. Server record
admission, durable operations/history and existing spell/encounter control migration
remain required; the specialized ability path has not yet been removed.

### Server record preparation and revision admission

Reuse `PropsetAssignmentChanges::stage_slot/finish_preparation/publish` for whole
record fields, with `propset_array_version_element` as the shared collection
revision key. Input is <=16 unique owner/field rows containing complete before/
after RecordPages and expected revisions; output is an exclusive prepared native
array token plus changed-only records and staged counters. Explicit compiled
assignment eligibility and sorted host grants are checked before copying values.
Record layouts/values/CAS use the existing native record preparation validator.
Reject non-default scalar bounds on record declarations: per-column and cross-field
policy must be profile-defined, not silently applied to the integer placeholder.

Common case is one bounded collection replacement. Work is linear in supplied
cells/strings plus existing sorted version lookup; owned copies and replacements
are bounded by the existing 1 MiB/16,384-cell limits. Reuse the existing counter and
native publication machinery instead of introducing a second revision table.
ASSUMPTION: callers honor the existing exclusive preparation/publication interval;
this API, like primitive preparation, does not run policy hooks or commit storage.
No network route is authorized by this step. Done evidence must cover grant denial,
value/revision conflicts, no-op revisions, atomic multi-owner failure, and matching
native/counter publication. Durable/profile integration remains a later gate.


Server-only record preparation/publication is implemented (2026-11-21), reusing
`PropsetVersions` and `PreparedPropsetArrays`. Explicit host grants and compiled
assignment eligibility gate whole-field replacements; checked native preparation
handles layouts, values and expected-value conflicts. Changed-only outputs retain
exact before/after pages and pre-commit revisions. No-op rows do not create or
advance counters. Record declarations reject scalar min/max bounds.

Evidence: `tmp/server-client-verification/record-admission-validation/` contains
57 passing snapshot/schema tests and 132 passing profile/replication/assignment
regressions (189 total). The new two-owner test covers denied grants, unchanged
live values before publication, retained preparation after a revision conflict,
matching native/counter publication, consumed-token rejection, signed zero,
expected-value conflict, no-op revisions, later-owner failure and successful
multi-owner publication. Build used `-j2`; formatting and diff checks pass.

Still open: durable recovery integration,
profile rule validation, generic dependent collection effects, compact durable
record operations/history and client intent wiring. These preparations are not a
network authorization or a durable edit. No GUI/GPU or latency result is claimed.

### Cold record revision restoration

Extend the existing trusted `bind_propset_versions` batch, not a parallel recovery
counter API. Record fields use the whole-array sentinel and revisions 2..INT64_MAX,
require compiled assignment eligibility and live persistent storage, and reject
stale owners, duplicates and invalid element indices atomically. Validate a bounded
first record page using native record capture, including the declared total limit;
never instantiate missing storage. Cost is cold seed-row traversal plus at most one
bounded page per record seed on the server CPU. Existing scalar/primitive behavior
remains unchanged. Verification must cover mixed counters, failed later seeds,
missing storage, rebinding after Runtime replacement and subsequent guarded edits.
UUID/path owner resolution remains the caller's responsibility; this does not
persist live ObjectHandles or implement durable operation replay by itself.


Cold record revision seeding is implemented and verified (2026-11-21).
`bind_propset_versions` accepts eligible record fields with the collection sentinel,
validates existing storage through bounded native capture, and publishes the sorted
counter table only after the complete seed batch succeeds. It creates no propsets.
Evidence: `tmp/server-client-verification/record-revision-seeds/` has 59 passing
schema/snapshot tests plus 132 profile/replication/assignment regressions (191).
New tests cover mixed scalar/record counters, invalid revisions and element keys,
duplicate rows, stale owners, unchanged prior tables on failure, absent storage,
Runtime replacement with explicit owner rebinding, and a guarded edit advancing
the restored record counter while preserving the scalar counter. Build `-j2`,
formatting and diff checks pass. This is a trusted recovery primitive; actual
journal decoding, UUID/path resolution and replay remain integration work.

### Complete record capture for guarded edits

Observed collections exceed the 128-row display page limit (ability maximum 199).
Reuse the record copier with a distinct complete-array entry point: <=16 sources,
<=8192 aggregate cells and <=1 MiB retained output. Existing paged capture retains
its 128-row limit. Complete capture rejects excess cells before value allocation;
all output remains owned and atomic. A native owner/binding batch resolves existing
propset arrays without VM execution or storage creation. The server then captures
expected=desired plus existing whole-field revisions under explicit read grants.
No write permission is inferred from capture. Work is linear in complete selected
cells, with owned before/after copying bounded by the assignment budget. Verify
>128 rows, empty arrays, signed zero, rejected oversized batches and output rollback.
This removes page stitching and repeated reflection rather than adding a separate
record serialization implementation. No timing result is assumed.


Complete native and server edit capture is implemented (2026-11-21). The existing
record copier serves separate paged and complete-array entry points. Display pages
retain their 128-row limit; complete capture enforces 8192 aggregate cells before
allocating column values and the existing retained-memory budget. Server capture
checks explicit sorted read grants, complete field limits and before/after storage
budget, returning owned equal sides plus current whole-field revisions without
creating counters or storage. It grants no writes.

Evidence: `tmp/server-client-verification/record-complete-capture/`: 60 schema/
snapshot tests, 14 record copier tests, 41 native array-edit tests, and 132 profile/
replication/assignment tests passed (247 total). The new integration test captures
all 300 records, preserves signed zero, reports revision 2 after publication,
rejects missing grants and duplicate targets atomically, rejects an over-budget
4100 two-column collection without truncation or output replacement, and accepts
an empty request batch. Build `-j2`, format and diff checks pass; no GUI/GPU launch
or timing claim. A compile error from a misplaced budget counter was corrected.
New diagnostic checks evaluate calls before borrowing their error strings, avoiding
argument-evaluation-order hazards. Durable operations, profile policy, inverse
history and client migration remain required before retiring ability-specific code.

### Durable reflected collection encoding

RNOP v12 appends record descriptors and whole-collection operations after existing
v11 sections. Descriptors own propset schema/field names, object restriction,
record schema, ordered reflected columns and total limit. Operations reference the
existing path/UUID owner table and a descriptor index, then complete before/after
row counts and typed column buffers. No ObjectHandle, runtime binding ID, revision
or game-specific field names enter storage. Existing RNOP versions retain bytes.
Reuse record-column/value codecs; a small sibling codec validates durable record
semantics rather than expanding the existing operation file further. <=16 record
fields/operations, <=16384 combined cells across primitive/array/record writes,
existing 4 MiB per-record storage bounds. Reject invalid or unused descriptors,
duplicate targets, no-ops, malformed ResRefs/bools/floats and exclusive-family
mixtures. Expected/desired values retain float bits. Cost is linear in metadata
and selected cells on encode/decode, paid only for committed record edits.
Codec tests must roundtrip mixed typed data and reject corrupt/truncated inputs
atomically; this does not establish journal capture/replay integration by itself.


RNOP v12 reflected collection encoding is implemented (2026-11-21) in a sibling
`view_protocol_record_operations.cpp`, reusing existing record column and value
codecs. It stores stable owner-table references and named profile descriptors,
with no native handles or feature-specific layout. Record fields can accompany
existing scalar/text operations; exclusive lifecycle/placement/tile mixtures reject.
The existing paged value helpers retain their default limits; durable record calls
supply the 16384-cell assignment limit, including a tested full-size single column.

Evidence: `tmp/server-client-verification/record-operation-mixed/`: all 40
WorkspaceOperations tests pass. Coverage includes typed record roundtrip,
signed-zero preservation, every truncated prefix, owner/field errors, duplicates,
no-ops, bool/ResRef/float failures, inconsistent counts/columns, unused descriptors,
combined limits, mixed scalar/text+record encoding and exact legacy encoding after
removing the record section. Build `-j2`, formatting and diff checks pass.

Capture/replay/history integration is not implemented yet. The existing replay
entry point explicitly rejects record operations, with a regression test, so a
recognized v12 record cannot be silently treated as a successfully replayed empty
edit. Remove this rejection only when mixed record preparation/publication is wired
and recovery tests prove the accepted values are actually restored. No client
write route or new persistence file is enabled by codec support alone.

### Mixed native publication participant

Extend the existing PreparedObjectFields transaction with a second flat-array
preparation token for reflected records. Borrow record bindings/assignment spans
only during prepare; the token owns replacements and retains the same exclusive
native-storage interval as primitive arrays. Validate every participant before
any store, then publish all unchecked stores together. Record owners share the
16-owner cap; primitive/fixed/dynamic/record cells share the combined 16384-cell
cap when collections participate. Existing text and native staging byte caps remain
per participant. No additional transaction coordinator or identity is introduced.
Success requires scalar+text+record publication, late text/record failure preserving
all fields and any prior token, consumed-token rejection, and shared owner bounds.
This native gate precedes server counter/effect, journal and history integration.


Mixed native record publication is implemented and verified (2026-11-21).
PreparedObjectFields owns a record-array token alongside existing participants;
all native publication checks precede any store. Record owners and cells share
existing mixed bounds, and movement/discarding preserves the preparation lifetime.

Evidence: `tmp/server-client-verification/record-native-mixed/`: 42 native object
text/mixed-field tests, 56 server assignment tests, 50 history tests and 40 durable
operation tests passed (188 total). New cases verify scalar+comment+record atomic
publication, no writes during preparation, late text and record failures retaining
a prior prepared transaction, moved/consumed token behavior, signed zero, and the
shared 16-owner cap. Build `-j2`, formatting and diff checks pass. No GUI/GPU or
latency measurement. Server mixed counter/effect staging, durable capture/replay,
record policy and personal history integration remain open; the RNOP replay guard
must remain until that integration is tested.

### Shared mixed server record counters and effects

Extract record admission metadata and changed-counter staging from the standalone
record preparer into the existing private PropsetAssignmentChanges helper. Both
standalone and mixed calls reuse those transforms. The mixed batch owns an optional
record partition; explicit whole-field record grants are separate from scalar/read
grants. Accumulate scalar, primitive-array and record updates in one counter staging
instance and reserve once before native publication. Pass admitted record bindings
and native before/after rows into PreparedObjectFields, avoiding a second native
preparation or independent counter publication. Record counts share native owner/
cell bounds. Reject exclusive tile/placement mixtures. No new client route.

Tests must demonstrate scalar+text+record values and revisions advancing together,
late record/text conflicts preserving all values/counters and a prior token,
no-op behavior, and rejection without explicit record grants. Until effect packing
and history are integrated, those boundaries must reject nonempty record effects
rather than omit them. This is staged migration, not completed durable authoring.


Mixed server record effects/revisions are implemented (2026-11-21). Standalone and
mixed preparation share private record admission and counter staging. The mixed
transaction stages scalar/array/record counters in one PropsetAssignmentChanges
instance, then performs one native mixed publication and one counter publication.
Record write grants are explicit; effects contain changed record fields only.
Tile/placement families reject record mixtures. Forward/inverse effect packing
currently rejects record effects explicitly, preventing journal capture from
silently dropping them until the next integration step.

Evidence: `tmp/server-client-verification/record-server-mixed/`: 57 assignment,
60 schema/admission, 50 history and 40 durable-operation tests passed (207 total).
The new independent-profile test verifies denied implicit grants, unchanged values
and counters before publication, retained preparation after record revision and
late text conflicts, scalar/text/record values and revisions publishing together,
complete recapture, and no-op counters. Existing standalone admission tests cover
the refactored shared transform. Build `-j2`, formatting and diff checks pass.
No client route, record policy hook, undo or durable record replay is claimed yet.

### Record effect packing and durable capture

Add pure forward/inverse packing for accepted record effects. Validate against the
immutable manifest: complete reflected layouts, canonical typed values, unique
owner/field targets, bounded rows/cells/bytes, actual changes and revisions that can
advance. Forward retains before guards; inverse swaps pages and increments guards.
No live capture, rebase or permission grant. Put this cohesive transform in a sibling
source file rather than further expanding propset_assignments.cpp.

Mixed packing includes record owners/cells in shared budgets. Durable capture
converts accepted pages to RNOP v12 descriptors/columns using existing owner_index,
serializer checks and identify_workspace_objects path/UUID mapping. Preserve whole
mixed edits and reject unsupported serializers. Keep replay blocked until mixed
record restoration and recovery tests are implemented. Test forward/inverse values
and revisions, stale inverse refusal, atomic invalid-effect rejection and encoded
mixed durable capture. Runtime cost is bounded linear validation/copying; no native
mutation or new identities, and no measured latency claim.


Forward/inverse record effect packing and durable mixed capture are implemented
(2026-11-21). The sibling `propset_record_effects.cpp` checks manifest layouts,
canonical values, revisions and shared budgets without live capture or mutation.
Mixed packing includes record owners and cells; inverse pages swap and guards
advance. Workspace capture checks the registered serializer, emits RNOP v12 named
descriptors and typed values, and reuses path/UUID owner identification.

Evidence: `tmp/server-client-verification/record-effects-capture/`: 57 assignment,
41 durable operation, 50 history and 60 schema/admission tests passed (208 total).
The mixed assignment test now executes inverse and redo, verifies all counters,
rejects stale inverse and malformed effects atomically, and preserves no-op behavior.
A new independent-profile capture test retains scalar/text/record effects, checks
persistent owner UUID/path and schema names, roundtrips RNOP v12, and confirms
capture itself does not mutate live values. Build `-j2`, formatting and diff checks
pass. This is not retained personal-history or crash-recovery acceptance: history
entry staging and record replay still explicitly reject until their participants
are integrated. Record policy and client migration remain open.


### Record operation replay (2026-11-21)

The recovery preparation path now accepts RNOP v12 record collections. It reuses
path/UUID owner resolution, matches persisted schema/field names, object restrictions,
record columns and declared limits against the current manifest, checks assignment
eligibility and registered serialization, rebuilds complete typed RecordPages and
uses the common mixed preparation/publication transaction. Whole-field revisions
come from the current ledger; exact before-values still reject duplicate replay.
Invalid descriptors preserve native values and counters. No new identity allocator
or concept-specific protocol was added.

The transform is bounded to 16 record operations and the existing 16,384 combined
cell budget, with temporary owned page buffers on the server owner thread. It
copies saved values during recovery, not during rendering. No latency claim is made.
The native preparer performs current Runtime layout validation before publication.

Evidence: `tmp/server-client-verification/record-replay-validation-final/` completed
with exit 0: 41 operations, 57 assignments, 50 history and 60 schema/admission tests
(208 total). The mixed record test restarts from a checkpoint with reordered objects
and schema fields, verifies changed handles, rejects altered column descriptors,
restores scalar/name/record values atomically, preserves unrelated data and signed
zero, and rejects repeat replay. Two earlier runs exposed incorrect snapshot
expectations in the new test (intentional ordering/schema changes and the intrinsic
name destination); corrected expectations compare the full restarted layout.
Build used `-j2`; no GUI launched. This proves operation-level restart replay, not
SQLite crash-recovery acceptance or restored personal undo history. Those gates,
record policy and client control migration remain open.


### Retained record collection history (2026-11-21)

Record collections now participate in existing ObjectHistory: changed detection,
retained-capacity accounting (pages, column metadata and owned strings), owner
tracking, current grants, whole-field guards, inverse publication and same-stream
rebasing. The sorted record-row indices reuse the existing merge/patch transform;
foreign stream ABA does not rebase guards. Float comparison preserves signed zero.
No parallel history store or collection-specific game rules were introduced.

RNHS/RNHI v12 append one record count and record guard column after the ability
column. Older entries retain their existing format. Durable preparation and
retirement include record metadata, and rebase offsets account for the new suffix.
The protocol comment documents exact offsets; these encode-only envelopes still
represent a live native lifetime, not a restored undo stack after restart.

Contract: explicitly granted record targets enter mixed preparation; accepted
before/after pages and revisions become retained entry-owned buffers. Guards and
sorted indices share effect-row order, with <=16 record rows and existing combined
cell/native owner limits. The existing 32 MiB per-stream / 512 MiB global history
budgets include these retained capacities. Errors leave prepared output and native
values unchanged under the existing owner-thread publication interval. Temporary
rebase work uses bounded contiguous index arrays; ObjectHandles remain required
for generation-checked authoritative object identity. Cost scales with retained
page bytes and matched history rows; no latency claim is made.

Evidence: `tmp/server-client-verification/record-history-validation/` exited 0:
51 native-history, 20 durable-history, 41 operation and 57 assignment tests passed
(169 total). New tests exercise record undo/redo, same-stream rebase, a disjoint
foreign scalar edit, foreign ABA refusal, revoked grants, signed zero, exact v12
headers/before and active guard offsets, durable rebase and retirement. Build
used `-j2`; formatting and diff checks pass. No GUI was launched. Full journal
crash-recovery acceptance, record policy, client intent/control migration and
removal of the specialized ability path remain open.


### Record journal acceptance and checkpoint recovery (2026-11-21)

Added a store-backed independent-profile test using the existing WorkspaceStore,
ObjectHistory and operation replay APIs. It durably accepts RNOP v12 plus RNHS/RNHI
v12, repeats the request without advancing the commit, verifies source/native
state is unchanged, then discards preparation before native publication. After
Runtime restart with reordered objects/schema fields and changed handles, the
store opens fenced, yields the accepted operation, and replay restores exact
record values by UUID (including signed zero). Repeat replay rejects. Recovery
completion permits a native CAF checkpoint; disk bytes match that checkpoint,
a second restart restores the saved data, and the store opens unfenced. The
accepted request outcome survives, and exact history retirement still works
while mismatched retirement metadata rejects.

Evidence: `tmp/server-client-verification/record-journal-validation/` exited 0:
42 operation tests and 20 durable-history tests pass (62 total). Build `-j2`.
This verifies the real SQLite journal and file drain with simulated loss before
publication; it is not a killed-host/network-client acceptance test and does not
restore a live undo stack after restart. No production storage path or format was
added by this test. Profile record-policy and client intent/control integration
remain the next implementation work before retiring specialized ability code.


### Client intent boundary audit (2026-11-21)

Tracing profile admission found that WorkspaceIntent identity/encoding and capture
reply encoding did not account for the new records member. A typed caller could
otherwise supply record effects that disappeared from the canonical request.
Both boundaries now reject any nondefault record partition until its versioned
wire layout is implemented, including orphan world/generation metadata. This
matches the existing explicit rejection of unsupported ability payloads. The
native/history/recovery APIs remain usable; no record UI route is enabled yet.

Evidence: `tmp/server-client-verification/record-intent-boundary-validation-fixed/`
exited 0, 78 intent and durable-history adapter tests passed. A new batched test
verifies identity, intent wire and capture reply rejection preserve every output,
including the valid preceding row. The first run exposed an invalid empty baseline
in the test; using the existing valid capture fixture isolates the record boundary.
Build `-j2`, formatting and diff checks pass. This is a correctness fix, not
completion of record client routing.

Next integration boundary: profile validation must receive actual schema/field
identities and complete typed record columns before client routing is enabled.
The existing primitive-array policy adapter supplies object/schema/field columns,
packed before/after values and typed Validation outcomes, and the host validates
inverse candidates before preparing history compensation. Reuse those semantics
for records; record columns additionally need their names, types/extents and row
counts. Do not flatten schema/field/column into aliases or introduce game-specific
C++ identifiers. Keep unavailable policy distinct from a rejected edit. The
client intent implementation must include every admitted record byte in request
identity and preserve batch-atomic failure and existing wire limits.


### Selected-profile record validation adapter (2026-11-21)

Implemented Runtime::profile_validate_record_assignments and bootstrap signature
validation for the optional validate_record_assignments hook. The adapter reuses
the existing rooted VM column builder and typed Validation result decoder. It
accepts <=16 complete collection candidates, <=16,384 combined values and a 1 MiB
value/metadata budget. Binding generation, live owner/type, unique targets, exact
reflected columns, packed offsets, finite floats, boolean domain and canonical
ResRefs are checked before calling profile code. Empty batches succeed; a missing
hook, malformed input or VM failure reports unavailable; the profile can explicitly
accept, reject or report conflict. No native preparation/publication occurs here.

Hook arguments, in order: owners:array!(object), schemas/fields/columns:array!(string),
kinds/extents/cuts:array!(int), before_i/after_i:array!(int), before_f/after_f:array!(float),
before_b/after_b:array!(bool), before_s/after_s:array!(string). There is one descriptor
row per collection column; kind is 0 integer, 1 float, 2 boolean, 3 ResRef. For row i,
cuts[4*i..4*i+4] is before offset/count, after offset/count in that kind's buffers.
Counts include fixed-array extent; schema/field/column identities stay separate.
Columns follow reflected declaration order, collections follow candidate order.
The selected profile owns game rules; nothing names feats, classes or spells.

Copied candidate arrays live in scoped VM roots for the synchronous hook call,
before any prepared token retains native storage. Allocation/copy work scales with
candidate columns and values, on the server CPU at edit admission; no speed claim
is made. Native CAS/authorization remain separate required checks. This adapter is
not yet connected to host record admission or client intents.

Evidence: `tmp/server-client-verification/record-policy-validation/` exited 0,
134 ProfileDisplays/PropsetReplication/PropsetAssignments tests passed. New tests
use a non-NWN profile with int[2], float, bool and ResRef columns, inspect descriptor
and cut ordering, modify VM copies without changing caller values, exercise policy
rejection/panic, reject malformed offsets/extra values/uppercase ResRefs/invalid
bools/nonfinite floats/changed extents/partial pages/duplicate targets, and verify
missing hooks and bad signatures fail closed. Build `-j2`, formatting and diff
checks pass. Next: expose this adapter through granted server record validation,
then versioned client capture/intent routing and existing control migration.


### Granted server record-policy validation (2026-11-21)

Added validate_propset_record_assignments beside the primitive-array policy entry
point. It reuses admit_records for current epochs, explicit sorted whole-field
grants, eligibility, unique targets and bounded native binding construction, then
calls the selected-profile record validator. Typed policy outcomes map to existing
AdmissionFailure categories, including capacity errors. No native token is prepared,
no field values are compared against live storage, and no revisions are published;
CAS remains the subsequent mixed native preparation step. This separation keeps VM
execution before native staging and permits validating inverse candidates for undo.

Input/output and cost follow the existing record admission/Runtime contracts:
<=16 field candidates, bounded owned metadata/value copies, one synchronous policy
execution on the owner thread. No new storage table, identity or domain-specific
rule was added; no performance claim is made. Host/client routing is still pending.

Evidence: `tmp/server-client-verification/record-policy-admission-validation-fixed/`
exited 0: 134 profile/assignment plus 60 schema/admission tests pass (194 total).
The independent-profile test proves denial before a panic hook can run, accepted
copied-value validation, rejection/unavailability classification, stale epoch
rejection, unchanged native collection captures and unchanged revision ledgers.
A test compile namespace typo and an incorrect assumption that Item creation had
not initialized its propset were corrected; native before/after captures now test
the intended invariant directly. Build `-j2`, formatting and diff checks pass.


### Record capture selectors on RNWQ v14 (2026-11-21)

WorkspaceCaptureQuery now carries up to 16 whole-record targets, each a live
ObjectHandle plus advertised schema/field IDs. RNWQ v14 preserves the ordinary
v7 prefix, includes counted array and dependency sections (possibly empty), then
a nonempty record section. It preserves selector order, rejects repeated/zero
field identities and overlaps with primitive/array/dependency selectors, applies
the shared 128-field and 16-owner budgets, and excludes placement/terrain/removal/
preview/free-variable mixtures. Existing queries keep their exact encoding.

This is the query half only. The host explicitly returns unavailable while record
reply framing and scope-grant/capture routing are pending, so new queries cannot
silently yield partial baselines. Record assignment/reply payloads still reject at
the earlier boundary guard. The next step must replace this temporary unavailable
branch with actual granted capture and complete record reply encoding.

Evidence: `tmp/server-client-verification/record-query-validation/` exited 0:
79 intent/durable-history adapter tests pass. New tests cover record-only and mixed
query roundtrips, every truncated prefix, duplicates, invalid field IDs, overlaps,
exclusive mixtures, over-limit counts, batch-atomic rejection and byte-identical
legacy encoding. Both rollnw_workspace_targets_test and rollnw_workspace_transport_test
built with `-j2`, including the host refusal branch. The host branch was compiled,
not exercised over GNS in this step; no GUI was launched. Formatting/diff checks pass.
Cost is bounded linear selector validation/encoding plus bounded pairwise overlap
checks, with owned query vectors; no payload download or rendering work is added.


### Record assignment and baseline payloads (2026-11-21)

RNWI v15 and RNWC v13 now carry generic record collection assignments and capture
baselines. The existing assignment encoder/decoder handles a counted record suffix
after counted arrays/dependencies (empty preceding sections included). Each record
retains target/revision, one schema/column layout and complete before/after typed
buffers; offsets derive from row count/extent. Canonical validation ensures no
unencoded state can alter meaning: epochs match the header, pages are complete,
layouts match, offsets are packed, object references are absent, and there are no
unused values or overlapping primitive/array/dependency targets. Request identity
includes these exact bytes and preserves float bits. Baselines require equal sides,
including float bits. Old frames retain their versions and layouts.

The shared 16-owner, 128-field and 16,384-cell budgets include the record partition;
record targets additionally cap at 16 and columns at 64. Finite floats, bool0/1,
canonical bounded ResRefs, distinct column names and fixed-array extents are checked.
All network frames remain <=64 KiB and reject atomically instead of splitting edits.
Host identity retains its existing larger bounded encoding budget. Existing integer/
float/bool buffer methods were generalized for reuse rather than introducing another
wire primitive. Explicit empty-record epoch rejection remains; supported nonempty
payloads no longer hit the temporary unsupported-partition guard.

Evidence: `tmp/server-client-verification/record-payload-validation-bounds/` exited 0:
80 intent/durable-history adapter tests pass. Tests cover mixed record intent and
baseline roundtrips, every truncated intent prefix, exact signed zero and digest
changes, revision identity, malformed metadata/offsets/values/overlaps/duplicates,
batch preservation, differing baseline float bits, >64 KiB wire rejection and
combined record/primitive cell exhaustion. Build `-j2`, formatting and diff checks
pass; no GUI launched. Host record queries still explicitly return unavailable
until peer-scope grants and capture/admission routing are wired. New wire support
alone is not network editing acceptance.


### Record checkpoint participant (2026-11-21)

Patterns and conventions: `workspace_checkpoints.cpp` stages field replacements
through `PreparedWorkspaceCheckpointUpdates::State::field` and charges JSON events
through `replace`. Primitive-array updates already check native and source values.
Record operations were absent from that transform; the previous journal test used
fresh native serialization for its manual checkpoint and did not prove this path.

Architecture decision: extend that existing atomic participant. Input is the
validated RNOP record batch (<=16 record targets, shared <=16384 before/after cells),
resolved persistent owners and pinned checkpoint sources. Output is staged JSON
field replacements owned by the existing preparation token. Publish swaps them
only after all guards pass; failure preserves source and prior output. No new
profile hook, wire type, or concept-specific collection is introduced.

Component/implementation: `workspace_checkpoints.cpp` now resolves reflected native
record bindings, checks schema/column compatibility, captures native values in
128-row pages, and compares against the operation's before or after values depending
on publication phase. Typed column buffers become JSON record rows including fixed
arrays. Cached source rows must match before-values exactly (null represents an
empty collection); unknown row fields reject rather than silently disappear.
Canonical JSON comparisons preserve signed zero. Existing unrelated source fields,
structural budgets, staging guards and final document limits remain in force.

Cost/access: owner-thread CPU work and temporary JSON/string allocations scale with
the selected collection cells, not the whole area's object graph. Native captures
are paged; checkpoint rows remain staged until publication. No measured latency
claim. Existing JSON DOM pointers are borrowed only inside the source-generation
fence; using that existing field-staging machinery avoids another mutable index.
Simplification: reuse source staging/event accounting and reflected schemas; do not
add a second serializer for feats/classes or recapture whole documents.

Verification: build `-j2` passes. `record-checkpoint-validation-fixed/` exited 0
with 42 operation and 72 checkpoint tests. The expanded reverse-path assertions
then passed all 42 operation tests in `record-checkpoint-reverse-validation/`.
The mixed-record fixture covers pre-publication preparation, post-publication
overlay, native/source serialization equivalence including signed zero, changed
column rejection without invalidating a prior valid token, clearing a nonempty
collection, stale expected-value rejection, and preservation of unrelated fields.
The first run failed a test whitespace expectation (indented checkpoint versus
compact snapshot); the assertion now normalizes formatting before comparison.

Still open: peer-scope host capture/admission routing, connected-client record
editing/recovery acceptance, migration of actual client controls, and retirement
of specialized ability/class paths. No GUI/GPU launched. This checkpoint evidence
does not claim those gates or restore live undo stacks after restart.


### Generic record host routing (2026-11-21)

Patterns/conventions: `workspace_authoring.cpp` already routes primitive arrays
through explicit whole-field grants, selected-profile policy, history preparation,
durable acceptance and checkpoint staging. `transport_gns.cpp` owns copied per-peer
grants and rechecks current toolset scope. Records now use those same boundaries;
the temporary record-query unavailable response is removed.

Architecture/component changes: `WorkspaceAuthoringGrant` borrows a trailing record
grant span; `WorkspacePeerFields` owns its copied vector. Capture accepts a trailing
record selection batch and publishes all output only after every participant passes.
Record selections cap at 16; combined field/owner/value budgets remain 128/16/16384.
Overlapping primitive/array/dependency selectors reject. Native typed captures and
current whole-field revisions supply the baseline. Host edit and inverse policy
validation runs before native preparation; both history routes receive explicit
record grants. Record effects enter changed-owner tracking and cannot take the
spatial-only checkpoint shortcut.

Transport routes RNWQ v14 record selections and RNWI/RNWC payloads through current
peer grants. Toolset captures derive grants only for currently admitted owner scopes;
compensations reacquire their record targets from retained effects after checking
current scope. Revocation clears record grants alongside the other families.
Grant installation validates its whole batch before publishing copied peer fields.
No class/feat/spell names or rules enter these interfaces.

Cost/ownership: <=16 copied record targets per peer grant and bounded, contiguous
selection scans on the host owner thread; capture cost scales with selected record
cells, as it does in the existing record capture implementation. Profile policy
receives copied typed columns. No latency benchmark or speedup claim. Existing
ObjectHandles identify live owners; no new identity allocator or pointer-heavy
lookup path. Simplification reuses array-route admission/history/storage machinery
rather than inventing a second record service or specialized command protocol.

Verification: build `-j2` and `record-host-validation/` exited 0: 48 host authoring
and 26 GNS peer tests pass. Four added independent-profile record tests exercise
explicit capture grants, atomic capture failure, stale epochs/overlap, two-client
competing writes, personal undo with foreign changes, idempotent retry, peer
separation, revocation, profile rejection and undo/redo. The fixture defines only a
value record with integer key; no NWN vocabulary is needed. An additional ordinary
host checkpoint assertion then passed all 48 authoring tests in
`record-host-checkpoint-validation/`, verifying exact accepted rows in the CAF file
and equality of file/commit sequences after checkpointing. No GUI/GPU launched.

Still required: actual NWN profile collection/schema migration and rules hooks,
client controls using these generic records, removal of the specialized ability
contract, and acceptance of those migrated controls including restart. The explicit
peer tests do not by themselves prove local-toolset scope acquisition through real
UI controls or a killed-host record-edit recovery scenario.


### Client record capture/gesture boundary (2026-11-21)

Patterns and design: existing `BrowserArrayEdit` acquires a fresh baseline before
submitting, uses the visible publication as a local cancellation lease, and leaves
ambiguous submitted intents for reconciliation. Apply that same transform to
record pages, not a spell-specific client protocol. The current spell controls
still read native ability-loadout storage; changing them also requires the explicit
profile JSON/journal migration above. Do not introduce a duplicate live copy.

Input/output contract: `BrowserRecordEdit` owns <=16 complete target/expected/desired
record pages and a local publication/request lease. The caller supplies current
selection validity on advance. Capture selects exact owner/schema/field targets;
the response supplies epochs and revisions. Exact reflected layout and typed
before-values must match the displayed gesture before desired pages are submitted.
Float comparisons preserve signed zero. The existing encoder enforces 64 KiB,
shared field/owner/cell bounds and canonical supported values before transmission.
Changed publication drops an unsent gesture; disconnect drops gestures but retains
ambiguous pending intents. Failure leaves no partially submitted request.

Implementation: `browser_authoring.hpp/.cpp` now owns and advances record gestures,
checks exact capture target count/order (including rejection of unsolicited records),
and counts record differences when deciding whether a new edit discards redo.
Previously those last two client checks omitted the record partition. Record no-ops
retain redo. Existing creature/object control busy checks and text-editor admission
include queued record gestures, so another control cannot overwrite them.

Cost/simplification: comparisons and owned staged copies scale with selected cells
on the client UI thread. Reuse `RecordPage`, existing capture/intent encoders and the
session reconciliation state; no local native replica, rules lookup, extra network
protocol, or new retry state. No measured performance claim. The queue is a batch;
single-target gestures use the same path.

Verification: build `-j2`, formatting and diff checks pass. All 68 client authoring
tests pass in `record-client-validation-fixed/` (runner terminal exit 0). Added
mixed int/float/bool/ResRef tests cover captured revisions overriding stale gesture
revisions, redo disposal for changes and retention for no-ops, missing/wrong/unsolicited
record captures, changed typed values and schema columns, signed zero, stale leases,
and preservation of ambiguous pending intents across suspension. The initial test
fixture attempted an invalid empty ready reply; it now supplies a valid mixed
text/record capture to exercise client correlation after wire validation.

Not claimed: this does not yet enable a spell/encounter widget or migrate loadout
storage. Concrete profile schema/data compatibility and existing controls are still
the next required work; no GUI/GPU launch or graphical acceptance was performed.


### Profile-owned legacy spellbook conversion (2026-11-21)

Observed compatibility boundary: the old loader in
`ObjectComponentSystem::from_json_ability_loadout` accepts signed source/tier/slot/
ability/modifier and unsigned 32-bit flags, sorts rows, and rejects duplicate known
spells or prepared slots. Native readers, Smalls bridge functions, GFF import/export,
class cleanup, serialization and old durable ability records still depend on that
storage. A new mutable propset copy alongside it would create split authority and
is not an acceptable migration.

A fresh read-only scan of 3,735 The Awakening JSON files (excluding `.rollnw`)
found 162 legacy collections containing 6,217 rows. Flags were 0 in 104 rows and 1
in 6,113 rows. No missing/extra row fields, noninteger values, range/domain failures,
or duplicate keys were observed. This is a Python shape/domain survey, not a claim
that the C++ converter or migrated editor ran against those complete files.

Architecture decision: keep the compatibility transform in `profiles/nwn1`, outside
shared server protocols. The target profile row names are class_id, spell_level,
slot, spell_id, metamagic and flags. Flags are signed Smalls int bits representing
the exact prior u32 pattern (UINT32_MAX becomes -1); do not clamp or discard upper
bits just because the observed module uses only 0/1. Legacy GFF conversion must
reinterpret those bits when exporting. No runtime schema or live loading switch
has been activated yet.

Component/implementation: new `spellbook_migration.hpp/.cpp` exposes
`migrate_legacy_spellbook_rows`, a batch of borrowed legacy JSON arrays to owned
profile JSON row arrays. <=16 arrays and <=65536 aggregate rows, matching output
span; empty batches/arrays are valid. Exact required keys and integer/domain limits
are checked, ordering is canonicalized, duplicate known-spell/slot keys reject.
Unknown row fields reject rather than being silently lost. The complete output
batch publishes with swaps only after every source succeeds, supporting in-place
use. No files, objects, configuration or native components are touched.

Cost and simplification: cold profile conversion takes O(rows log rows) sorting,
O(rows) fixed six-int scratch and staged JSON. It reuses nlohmann JSON and existing
error contexts; no migration registry, automatic full-project rewrite or second
live store. No measured latency claim. Field names/domain policy stay profile-owned;
the shared record pipeline continues to see reflected columns only.

Verification: build `-j2`, formatting and diff checks pass. All 10 native ability/
migration tests pass in `spellbook-migration-bounds-validation/`. Added cases check
ordering, every mapped column, unsigned flag bit preservation, empty arrays,
input immutability, aliasing, missing/extra fields, invalid domains/types, oversized
integers, duplicate keys, whole-batch output preservation and early batch/row caps.
No GUI/GPU launched and no user file was modified.

Next integration gate remains the atomic storage cutover: introduce the profile
record schema, migrate loading/checkpoint sources, move native/script/GFF consumers
to that single record authority, convert class-derived cleanup and old journal
records, then remove specialized live ability preparation. This helper is ready
for that cutover but is not evidence that loadout storage or widgets are migrated.


The [single-authority storage cutover design](server-spellbook-storage-cutover.md)
records the remaining cross-boundary implementation and acceptance contract.
Archive dispatch must be selected-profile registration, not NWN field-name tests
in generic loading/recovery. Original file digests and old request/outcome identities
must survive in-memory normalization. The profile converter alone does not close
this gate.


### Creature envelope normalization (2026-11-21)

The profile adapter now also supplies `migrate_creature_spellbook_archives`:
<=16 borrowed, already parsed/size/depth-bounded object envelopes to matching owned
replacement envelopes. Null output means no migration, so callers retain their
original source without an unnecessary copy. Nested object enumeration belongs to
the existing graph traversal; this helper does not scan documents or projects.
The loader remains responsible for its existing 16 MiB/document and 64 MiB batch
bounds before calling. The adapter checks object/component/target-section shapes
and aggregate <=65536 legacy rows before copying selected collections.

Legacy rows become `nwn1.propsets.CreatureSpellbook.entries`; only the legacy
component key is removed. Other components, propsets, object identity and extension
fields survive. Both old/new entry representations reject even if both are empty.
New-only envelopes produce no replacement and proceed to ordinary deserialization.
The existing checked row converter supplies domain/order/flag preservation. All
replacements stage before output swaps, preserving the batch on failure and
supporting input/output aliasing. No native state, files or digests are changed.

Cost: unchanged envelopes require inspection only; changed envelopes own a full
bounded copy plus row conversion staging. This is cold compatibility work, with
no measured latency claim. Reusing the row converter avoids duplicating policy or
introducing another live representation.

Evidence: `spellbook-envelope-validation/` exited 0 with all 12 native/migration
tests passing. New tests cover unrelated-content and identity preservation,
existing target extension fields, unsigned flags, absent/new-only sources,
idempotence, aliasing, empty legacy collections, malformed envelope/section/row
shapes and whole-batch rejection of dual representation. Build `-j2`, format and
diff checks pass. Selected-profile loader/checkpoint dispatch and the coordinated
live storage/read/write cutover remain unimplemented; no GUI or user-file writes.


### Selected-profile loading and checkpoint dispatch (2026-11-22)

Patterns/design: Runtime now owns one explicitly registered native archive adapter
for its configured profile. `register_profile_archive_migration` rejects foreign
profiles, null callbacks and repeat registration. This is a bootstrap singleton;
it is not selected by resource contents or inferred schema names. Core code has
no spellbook field names. The function pointer has Runtime lifetime and is only
used on cold loading/source preparation, never gameplay projection loops.

`migrate_profile_archives` accepts <=16 borrowed object envelopes and matching
owned outputs, using null for unchanged. Source document size/depth bounds belong
to the existing loader/parser. It stages adapter results and rejects non-object
replacements before output publication. Adapter false/exception preserves the
whole prior output batch, even if the adapter wrote partial private results.
Without registration, object loading retains its existing path. No built-in
profile is opted in by this change.

Implementation map: new `smalls/profile_archives.cpp`, declarations/owned callback
metadata in `runtime.hpp`, and the normal component/propset deserializer now call
normalization before any component/native mutation. Failure returns through the
existing deserialization result. The selected profile must register its adapter
when its corresponding schema/readers/writers are ready.

Checkpoint preparation uses the same Runtime API on the acquired graph's JSON
nodes. It computes depths and visits children before parents: a parent replacement
therefore contains already-normalized children. Calls use the common batch path
with one node because ancestor input depends on prior child output; no separate
singleton implementation. Borrowed DOM pointers are used only while ancestors
remain intact, then the graph mapping is rebuilt. Existing UUID checks and JSON
measurement/event/byte limits run on the normalized source. Source bytes, raw-byte
accounting and original SHA-256 digest remain distinct and unchanged.

Normalization alone does not mark a document touched or schedule a save. A later
accepted edit updates the normalized source through existing checkpoint staging,
and the resulting WorkspaceChange still compares against the original file digest.
No file writes occur during normalization or browsing.

Cost/simplification: no-adapter loading avoids normalization staging. Registered
checkpoint sources pay a cold graph-depth/order pass, per-node adapter calls, and
remapping/measurement when changed. This reuses existing graph/JSON utilities and
field staging rather than adding another serializer or whole-project conversion.
No measured performance claim. The existing graph's temporary pointers are needed
to locate DOM nodes; depth ordering and remapping bound their lifetime explicitly.

Evidence: build `-j2` passes. `profile-archive-normalization-validation-fixed/`
exited 0 with 44 operation, 72 checkpoint and 12 native/migration tests.
`profile-archive-profile-regressions/` exited 0 with 134 profile/assignment tests:
262 tests total. New independent-profile tests cover selected-profile registration,
repeat/foreign rejection, loading a legacy field, unchanged input, callback failure
before native writes, batch output preservation, parent-and-child normalization,
no save from normalization alone, an ordinary subsequent field edit, and retained
original checkpoint digest. The first test attempt incorrectly tried to checkpoint
an untouched normalized source; its rejection confirmed the intended no-auto-save
boundary, and the corrected test now performs a normal edit first. Formatting and
diff checks pass. No GUI/GPU, full client runtime or Windows check was performed.

Still open: register the NWN adapter only as part of the coordinated single-store
cutover; move its native/script/GFF consumers and class cleanup; translate old
journal abilities to generic records; remove specialized live ability storage;
connect and verify the actual controls. This dispatch does not activate migration
of user spellbooks or claim end-to-end NWN cutover acceptance.

## Next user-visible gate: received spell controls (2026-11-22)

Tier 2. This is an uncovered existing editor route, not a new spell-specific wire
protocol. Current-state inspection: BrowserSpells installs profile-declared class,
modifier and spell-state records without a native object. However,
object.creature.set_known_spell and object.creature.adjust_memorized_spell still
call make_creature_*_spell_edit on bridge_->active_object(). The storage cutover
and connected class cleanup do not prove these controls can edit received data.

Reuse inventory: BrowserRecordEdit already owns a bounded complete record batch
and its displayed publication; advance_browser_record_edits acquires authoritative
revisions, rejects changed captures and submits the normal durable intent.
nwn1.spellbook contains flat value-array transforms. nwn1.creature owns class
spell levels, known-spell capacity, metamagic and prepared-slot selection.
InformationRecords already accepts bounded integer parameters from profile
schema declarations. Existing Spells controls and command names remain the UI.

Design constraints before implementation:
- Keep the six-column spellbook schema and policies in the profile. Do not add
  spell/class/metamagic opcodes to workspace or view protocols.
- A client gesture identifies the displayed owner, publication, class/modifier
  selection and spell row. Stale selection, pending authoring, missing capability
  or unsupported profile must reject visibly before local/native fallback.
- Prepare the proposed record values under server-owned profile rules. A received
  definition row is not proof that a spell may be learned or a slot is available.
  Do not reproduce Classes.spells_known or first-free-slot policy in client C++.
- The final commit must revalidate against current authoritative records and rule
  dependencies, then use existing record CAS, journal, undo and checkpoint paths.
  Preview/candidate data cannot authorize a write by itself.
- Preserve unrelated entries, including other classes and all flags bits. A remove
  action must remove exactly the requested known entry or one selected prepared
  use. Whole-collection conflicts retain the current explicit rejection policy.

Inputs/cost: one displayed creature gesture in the common case, admitted through
bounded batch APIs. The observed corpus maximum is 199 spellbook records; it is
not a replacement for protocol byte/row caps. Existing storage is six numeric
columns and owned before/after arrays; no client object graph or extra live
spellbook store. Candidate preparation and replication CPU/network costs need
measurement; no performance improvement is assumed.

Implementation order: first select the smallest existing profile-projection
contract that can return a candidate plus the dependencies needed at final
admission; document its exact owner/lifetime/range/error contract. Then connect
BrowserSpells/command routing to BrowserRecordEdit with current-publication guards.
Keep controls disabled until that complete authority path exists. Reuse existing
spell tests and connected-workbench fixtures to verify add/remove, one-use
adjustment, stale rejection, personal undo/redo, clean persistence and crash
recovery. Verify two different creatures remain independent. CPU evidence does
not substitute for the separately gated graphical acceptance.

Single-store cutover status supersedes earlier open migration notes above: native
ability storage is removed, archive and old-journal conversion pass, local spell
edits and connected class cleanup pass. See [current cutover evidence](server-spellbook-storage-cutover.md)
and [current plan](../server-client-plan.md); received spell editing remains open.

### Pure known-spell candidate batch (Tier 1)

Implement the first profile preparation transform in nwn1.creature: matching
arrays of <=16 distinct Creature owners, class IDs, spell IDs and desired-known
booleans -> owned candidate SpellEntry arrays in input order. Reuse can_add_known_spell,
get_knows_spell, array.slice and the existing flat spellbook transforms. Reject
bad shapes, duplicates, invalid owners/classes/spells and no-ops by VM diagnostic;
no native or authored array is mutated even if a later request fails. Empty input
returns empty output. Candidate publication grants no authority: record capture,
combined-cell/byte caps, current rules/dependencies and final admission remain
mandatory before these values can reach editing controls.

Cost on Linux/Windows CPU is one bounded owner loop and a copied flat record array
per requested owner (observed maximum 199 records per creature); existing record
capture/admission caps remain the eventual boundary. No latency claim. This keeps
rule calculations server/profile-side and reuses primitive transforms instead
of duplicating an edit implementation in C++. Extend the existing known-spell
edit case to prove candidate removal, unchanged whole native JSON, invalid-batch
rejection and ordinary commit/undo/redo still work. No new case or server launch.

Candidate verification found core.array.slice returns an invalid native value for
this value-record array. Use an explicit reserve-and-copy pass with existing
value-array push instead of expanding the task into an unrelated slice rewrite.
The copy is required for detached candidates; this changes no mutation policy.

Verified pure known-spell candidates: build at -j2 passes. Existing local spell
cases (2) and gameplay spell cases (5) pass in
`known-spell-candidates-copied-built/`; the extended add-and-remove candidate
assertions pass in `known-spell-candidates-both/` (same two existing local cases).
Both candidate directions leave complete native JSON unchanged. Duplicate-owner
rejection after the first candidate, mismatched input, empty batches and normal
commit/undo/redo are covered. Initial slice failure is preserved in
`known-spell-candidates/`; a retry before refreshing staged scripts reproduced
the old failure, then the normal build copy and rerun passed. No case was added.

This is profile preparation only. The received candidate projection, prepared-use
candidate path, current-rule/dependency validation at final admission and received
command/widget routing remain incomplete; no Spells control is enabled by this
step. The unrelated slice limitation is filed in
[Smalls value-array slice](../smalls-value-array-slice.md).

### Pure prepared-use candidate batch (Tier 1)

Matching arrays of <=16 distinct owners, class IDs, spell IDs, metamagic values
and deltas (-1/+1) produce detached SpellEntry arrays in request order. Reuse
get_memorized_spell_editor_value, effective_spell_level, first available slot,
find_prepared_slots, set_prepared_spells and clear_prepared_spells. Normalize the
existing wildcard modifier exactly as local editing does. Reject unavailable
classes/spells/slots, malformed batches, repeated owners and other deltas before
publishing a result; previously prepared candidates never mutate native arrays.
One removal clears one exact slot; unrelated entries/flags survive. Same bounded
owner loop and linear record copies as known-spell preparation, no new protocol
or performance claim. Extend the existing one-use edit/undo case with candidate
add/remove, late duplicate rejection and full JSON non-mutation checks; then run
both local spell tests and gameplay regressions. Received admission/UI is still
not enabled by this preparation helper alone.

Prepared-use candidate verification: -j2 build and all seven existing local/gameplay
spell cases pass in `tmp/server-client-verification/prepared-spell-candidates/`.
The extended one-use case checks detached removal, detached addition without an
explicit empty slot, unchanged complete native JSON, duplicate-owner rejection
after preparing the first result, mismatched shapes, invalid delta and empty batch.
Ordinary local commit, exact flags restoration, undo and redo remain covered.
The initial C++ test build hit a duplicate local variable name; the corrected
candidate assertion now runs before the existing add commit, at the intended
empty-slot baseline. No test cases or server launches were added. Final admission
and received workbench routing remain open; candidate arrays alone are not edits.

### Known-spell candidate projections (Tier 1)

Observed constraint: profile_record_parameters_limit is two, enforced by runtime
metadata and binary record codecs. Known addition/removal therefore use two
profile-declared projections, each taking class and spell IDs; operation choice
is the projection name, not a new C++ opcode. Providers return complete detached
SpellEntry arrays through existing paged records. Toolset-only metadata excludes
gameplay discovery until a profile explicitly offers that surface. Provider batch
arity and argument lengths reject before preparation; pure helper bounds and
rules remain authoritative for candidate construction. Final admission is still
separate and controls remain disabled. Prepared-use projection needs an explicit
three-parameter contract (including metamagic); no bit packing or silent codec
limit change is introduced here.

Reuse nwn1.information_records/profile exports, automatic return-struct reflection
and the existing known-spell test. Cost is the existing detached record copies
plus two temporary scalar parameter arrays; no object allocation or new request
state. Verify both advertised names/argument shapes/client eligibility and invoke
both providers through runtime profile_record_sources, with unchanged native JSON.

Known-spell projection verification: -j2 build passes; seven existing local and
gameplay spell cases pass in `tmp/server-client-verification/known-spell-projections/`.
The known-spell case invokes both declarations through Runtime::profile_record_sources,
checks six reflected fields and the class/spell parameters, rejects gameplay
eligibility, and compares whole native JSON before/after. This proves runtime
projection and pure preparation, not a client network query or admitted edit.
No protocol version or parameter bound changed. Commit-time rule validation,
received candidate reception/gesture guards and command routing remain open.

### Forward record policy boundary (Tier 1)

Problem: detached spell candidates are not admission authority. Current rules
must be rechecked for new peer edits, without imposing today's rules on retained
undo values. Existing workspace preparation already distinguishes compensation;
record validation currently has one structural profile hook for both.

Patterns: profile_displays.cpp:1247 packs bounded copied columns;
workspace_authoring.cpp:1080 selects forward/inverse records;
propset_assignments.cpp:960 admits grants before profile execution. Reuse these
paths, diagnostics and status mapping. No new wire message or identity.

Contract: a host-selected forward_edit flag selects optional validate_record_edits
with the existing 15-array record signature; otherwise validate_record_assignments
remains the policy. The optional forward hook owns complete profile validation,
including structural invariants. The runtime always validates column layouts,
capacity and owner/schema before either hook. Missing structural policy still
fails closed; missing forward override preserves existing profile policy. Only
new explicit workspace assignments select forward mode; derived cleanup and
retained inverses remain on structural policy. The flag is not client-controlled.

Input remains <=16 collections, <=16384 cells and <=1 MiB; copied arrays live for
one synchronous owner-thread invocation. Output is accepted/rejected/conflict/
unavailable, with no native publication or revision changes. Hook pointers live
for the runtime generation and signatures are checked at bootstrap. Common cost
on Linux/Windows CPU is the existing bounded linear column copy plus one hook
selection, one VM invocation. No measured latency improvement claimed.

Simplification: select one hook instead of running two over mutable VM arrays
or packing twice. No spell names or rules enter common C++. Reuse the existing
reflected-column and invalid-signature cases to prove forward-only rejection,
structural fallback, grant-first admission, untouched native values, and malformed
hook rejection. Build at -j2 and run focused CPU tests; no GUI. NWN rule policy
and received controls remain separate required integration work, not acceptance
of editing from this boundary alone.

Forward-policy boundary verification: focused workspace build passes at -j2;
all 135 existing profile/propset/assignment regressions pass in
`tmp/server-client-verification/record-forward-policy/`. The two existing record
validation cases now verify unmodified copied input to the selected forward hook,
forward-only conflict and its server admission classification, structural
acceptance of the same retained values, grant-first admission, both bad hook
signatures, and structural rejection when the optional forward hook is absent.
After adding the final fallback assertion and making host selection explicitly
`WorkspaceIntentKind::assign`, the rebuild and both record validation cases pass
(`fallback.xml`, `/tmp/record-forward-fallback-tests.log`). No new test cases,
protocol fields or GUI/server process launches were introduced. The host call
site compiles; end-to-end forward-policy versus undo invocation remains to be
verified with the NWN policy integration. This does not enable spell controls.

### NWN forward spell rules (Tier 1)

Input is the existing bounded six-column SpellEntry replacement; native expected
values are still checked by CAS. Common gesture changes one known entry or one
prepared slot. Profile validation first checks structural storage, then compares
the proposed complete array to a fresh pure candidate from current authoritative
state. The first differing source/destination rows identify at most two candidate
gestures (remove/add). Exact comparison of all six fields rejects unrelated edits,
wrong slots, flags or multi-gesture replacements. No-op arrays are accepted.

Reuse prepare_known_spell_edits/prepare_memorized_spell_edits and their current
class/spell/capacity rules, prechecking unavailable gestures so invalid peer edits
produce rejected status rather than a VM panic. At most two bounded linear array
copies/comparisons per collection, plus existing profile rule lookup; no measured
latency claim. No NWN names enter common C++; no extra request parameters. Snapshot
arrays are temporary detached values. Rule reads happen synchronously before
native preparation. Retained history bypasses this gesture policy but retains
structural validation/CAS. Extend existing candidate tests for exact acceptance,
tampered records and changed class rules, and the existing host record lifecycle
case for forward-only policy changes across undo/redo. No new test cases.

NWN forward-rule verification (2026-11-23): client/main/transport build completes
at -j2. Initial headless startup failed because the new validator used unsupported
`while` syntax; profile compilation failed and the test process subsequently
segfaulted during startup. The original log is retained in `spell-forward-rules/`.
Corrected to the existing `for (; condition;)` syntax and combined the unchanged
check with first-difference discovery to avoid a duplicate scan.

All seven existing local/gameplay spell cases pass in
`tmp/server-client-verification/spell-forward-rules-fixed/`. The known-spell case
now captures the actual profile candidate into reflected columns, invokes the
selected forward hook for add/remove, rejects an unrelated flags change while
structural validation accepts it, and rejects a previously prepared candidate
when its caster class level changes. Full native JSON remains unchanged after
preparation/validation. Prepared-use add/remove candidates also pass exact rule
validation, including the existing flags=0 removal and undo/redo checks.

All 48 existing host authoring cases pass in `spell-forward-host/`. The record
lifecycle case locks new edits after acceptance, successfully undoes/redoes the
accepted records, rejects a new structurally valid edit through the forward hook,
then unlocks and retains the original negative-value rejection check. Checkpoint
bytes and committed/file sequence checks still pass. No additional test cases or
GUI launches. The broad rebuild had 273 steps; the subsequent script/test-only
rebuild had 14. Neither is a hosted CI timing measurement.

Remaining: received candidate request/response handling, stale publication guards,
known/prepared command routing and clickable controls, prepared metamagic parameter
contract, and received-client persistence/reconnect acceptance. Profile tests and
the synthetic host lifecycle do not prove those user-facing requirements.

### Received candidate handoff (Tier 1, 2026-11-23)

Observed UI: Spells currently receives choice/state rows, not an authored array;
commands still use the local active object. BrowserRecordEdit already captures
revisions and submits generic record CAS. Reuse it with an optional bounded batch
of profile record selections, supplied by installed UI bindings. No spell opcode,
local object replica or client rule execution.

Transform: queued owner/field targets and source selections -> authoritative
workspace capture -> temporary information-record interest -> complete matching
candidate arrays -> existing record edit submission. Capture precedes candidate
construction; a concurrent record change is rejected by final CAS. The server
rechecks current rules at admission. Batch limit remains 16; one pending gesture
per authoring connection. Owners/order/schema/columns must match before replacing
any queued values. Record rows may change length, so column offsets are verified
by the existing decoder and layout comparison excludes row-count-derived offsets.

Lifetime: UI owner-thread only; the gesture owns target/source metadata and copied
pages. The view system owns chunk receipt and close acknowledgement. Close the
exact temporary request on completion, stale publication or failure; retain an
unsent cancellation if the close queue cannot accept it. Connection replacement
must not close a reused request. Timeout is the existing transfer lease. Normal
cost is one capture, one bounded record transfer and existing value copies;
no measured latency claim. Do not add another journal or request dispatcher.

Done for handoff: existing tests prove capture correlation, layout/target checks,
all-or-nothing publication, cancellation, close backpressure and existing CAS.
Received widget/command wiring, prepared metamagic parameters and user-facing
acceptance remain required after the handoff; controls stay gated until connected.

Candidate conversion verification (2026-11-23): implemented the value-conversion
part in browser_record_candidates.{hpp,cpp}, linked into rollnw_client_core.
It validates the existing request/manifest/response contract, matches each captured
target's record schema, repacks paged primitive/fixed-array/ResRef columns, retains
the captured before-values/request/revisions and publishes only the full batch.
No spell/class names, object resolution, profile execution or wire changes.

All 69 existing BrowserAuthoringTest cases pass in
`tmp/server-client-verification/record-candidate-handoff-limits/`. The existing
record-gesture case covers actual conversion into submission and ambiguous-intent
retention, bad generations/owners/columns/page lengths, combined-cell bounds,
129 rows with two-element fields and a second same-kind column, target row limits,
late second-result failure preserving prior output, and empty candidates. Initial
attempts are retained: the wrong executable selected zero tests (not counted as
verification); the first real run rejected incorrectly populated fixed-array test
pages; the next caught a missing target-row-limit check, now fixed. -j2 builds and
diff checks pass. No test cases or GUI launches were added.

This is not yet the asynchronous handoff: temporary query scheduling/cancellation,
source binding and widget/command integration are still required. The conversion
is ready to be called after a complete live-correlated candidate response, before
closing that temporary interest and invoking existing record submission. Existing
read-only Spells UI remains gated. The two-argument prepared-query limit is also
still unchanged; no metamagic packing workaround was introduced.

Async handoff implementation contract (2026-11-23): keep pending candidate demand
inside BrowserRecordEdit so existing authoring-busy checks cover it. Store ordered
source selections, parent/manifest/rules requests, session directory/catalog epoch,
one temporary view request and the existing lease start. No second authoring queue.
The generic commit function must defer while candidate demand is present, including
stale-selection cleanup; the candidate controller owns its temporary view.

The controller checks the current UI lease and session before capture/query work,
correlates capture ID and every target, waits only on matching in-flight states,
and validates the response through existing BrowserViews parent checks. Reuse the
conversion body without revalidating the same view response a second time. Close
queue backpressure retains the unsent gesture and never submits early. Cancellation
is sticky; retry only cleanup, never acquisition. A replaced connection drops the
local gesture without closing a possibly reused request on the new connection.
Complete edits lose the candidate marker and flow through existing CAS submission.
Bounds/cost remain one captured batch and one response per gesture, <=16 targets,
existing byte/cell budgets, owner-thread linear passes and bounded transfer lease.

Async handoff verification (2026-11-23): implemented the candidate controller in
browser_record_candidates.cpp and connected it before ordinary record submission
in client_application_workbench.cpp. Candidate demand lives in the existing
BrowserRecordEdit slot; all existing authoring busy checks see the queued gesture.
The ordinary submit function defers acquisition/cancellation to that controller.
The response's live-parent validation runs once through BrowserViews; conversion
reuses the validated body without a second wire validation pass.

Client and browser-test builds pass at -j2. All 69 existing client authoring cases
pass in `tmp/server-client-verification/record-candidate-lifecycle/`. The extended
record gesture case exercises actual capture initiation, waiting for unrelated
view transfers, candidate request opening and complete response conversion,
pre-acceptance cancellation, close-queue backpressure, sticky cancellation,
timeout cleanup, same-session failure cleanup and connection replacement without
closing reused requests. Completion queues the view close before handing off to
the existing commit path; ambiguous-intent retention still passes. No new test
cases or GUI launches. Prior passing controller checks are in
`record-candidate-async/`; the final run includes the additional lifecycle cases.

Remaining user-visible gate: installed source/target bindings, command and click
routing for received Spells, and post-commit refresh/selection checks. The generic
controller is wired, but no Spells gesture currently queues its candidate demand.
Prepared-use parameter/version design remains required for metamagic. Do not
report received spell editing as enabled until that complete path is exercised.

## Connected known-spell UI bindings (Tier 1, 2026-11-23)

Patterns/conventions: workbench_spells.cpp loads four installed UI roles and
resolves generation-local manifest indices; browser_record_candidates.cpp already
turns complete server candidate records into captured CAS batches. Reuse both.
Input is four read roles plus an optional paired add/remove declaration naming
record source, target schema/field, and class/spell parameter names. Metadata is
stable per profile generation; selection and captured revisions change per click.
No observed click-rate distribution is available; the common gesture is one row.

Architecture/transform: extend the installed bindings to six roles when editing
is offered, resolve candidate sources and target record layouts once, then route
clicks through the existing capture/query/commit pipeline. Empty or four-role
profiles remain read-only. Invalid/incomplete pairs, mismatched record layouts,
unknown names or parameters reject without replacing output. Metadata identifies
targets, never grants server permission. No new wire message or profile rule in
C++. Linux/Windows CPU costs are a bounded metadata scan at selection and existing
bounded record transfers per gesture; latency remains unmeasured. Reuse removes
another edit codec and duplicated client rule execution.

Implementation map/build sequence: extend workbench_spells.hpp/.cpp and installed
UI declarations first; then browser_spells, workbench click/command routing and
publication ownership. These are client-owned value arrays, scoped to the current
manifest. No new pointer-heavy hot path. Extend existing declaration/selector and
received-click/lifecycle tests; build at -j2, no GUI/GPU launches. Done requires an
actual received known-spell click, server rejection of stale edits, undo/redo and
refresh without local rule lookup. Binding tests alone do not prove that gate.
Prepared-use gestures remain separate until their third query parameter has an
explicit versioned contract. No parameter packing workaround.

Binding-phase verification: installed declarations now carry paired known-add and
known-remove candidate sources, canonical target schema/field and named parameters.
The selector resolves them without NWN names in C++ and rejects missing targets,
layout mismatches, missing/repeated parameters and unpaired roles atomically.
Four-role read-only declarations remain supported. Existing selector coverage uses
non-NWN names and reversed parameter order. The first run exposed two fixture
errors (record extent and omitted assignment schemas); corrected fixtures retain
strict production validation. Client/main build at -j2 passes. All 29 existing
spell declaration, conversion, parity and browser lifecycle cases pass in
`/tmp/spell-edit-bindings-tests-fixed.log` (26.491 seconds test time).
No test cases added; format/diff checks pass. No graphical or Windows verification.
Self-check: bounded metadata-only scan, owned indices, explicit rejection and
unchanged output on failure; no wire change or new rule execution. Click/command
routing and Spells publication ownership are still required before editing works.

Gesture integration contract: one active Spells widget is a UI singleton. Its
command handler queues a size-one batch through the existing record candidate
controller, never a native Creature mutation. Commands and clicks must agree on
owner, tab, displayed publication, selected class and current known state. Store
an explicit UI origin on the pending record edit so Details cannot validate a
Spells publication by coincidentally equal counters. Preserve that origin after
candidate conversion. Rejected/missing/stale UI state leaves the authoring queue
unchanged. The existing authoring queue permits only one pending gesture; no new
queue or synchronization is introduced. Server capture and CAS remain authority.

Gesture routing implementation: known-spell commands now carry server_authoring
and route to the bound remote handler before any native Creature lookup. The
installed Spells widget enables known-row capture only when both candidate actions
resolve; prepared-use buttons remain disabled. Click execution checks the spell
publication, selected class/modifier and displayed known state before issuing the
same command. The handler rejects busy authoring, stale widget/session/tab, unknown
rows and malformed inputs, then queues one existing candidate batch using named
parameter offsets. BrowserRecordOrigin distinguishes Details and Spells throughout
capture/conversion/submission; a pending class selection cancels the gesture.

Verification (2026-11-23): first -j2 build was externally terminated with signal
15 after 105 steps, without a compiler error. Process inventory showed no surviving
build/compiler; resumed incremental build completed successfully. All 32 existing
spell binding/browser/local-edit/remote-widget cases pass in
`/tmp/spell-command-routing-tests.log` (17.560 seconds test time). The remote feat
fixture was extended in place to exercise spell command queuing, parameter order,
busy/no-op/invalid input rejection, captured spell publication and stale-click
rejection without a native Creature. All 69 existing client-authoring cases pass
in `tmp/server-client-verification/spell-command-origin/`, including preservation
of the Spells origin after candidate conversion. No new cases or wire formats.

Remaining acceptance: a successful real-server known-spell click, resulting
record commit, undo/redo and automatic refreshed state are not yet proved by these
queue tests. Current BrowserWorkbenchRestore retains section but has no selected
spell class/modifier fields; inspect and cover retention during refresh before
claiming usable connected spell editing. Graphical/Windows checks remain unrun.
Self-check: bounded size-one batch uses existing admission/CAS/candidate pipeline;
explicit rejection preserves queue; owner handles identify server objects rather
than native client pointers. No profile rules moved into common C++, and no
performance gain or full-slice completion is claimed.

Real-host acceptance/refresh (Tier 1): reuse the existing connected Classes
lifecycle for blueprint and placed Creature roots. Temporarily select a casting
class through its existing profile choice, edit a received known-spell row, undo/
redo, then undo the temporary class change so the original final-file comparison
still applies. This shares server startup rather than adding another process test.
Preserve class/modifier selection as two integer UI intents in the existing
workbench restoration state. Revalidate against newly offered choices; removed
choices or explicit user navigation cancel restoration. No rule decision or
permission survives refresh. Cost is two integers plus optional state per active
workbench, with bounded choice scans only during restoration on the client CPU.
Success requires actual backend command dispatch, candidate capture/transfer,
server commit, refreshed row and retained owner/section, and exact final JSON.

Real-host acceptance now passes (2026-11-23): both existing blueprint and placed
Classes lifecycle cases execute an actual received known-spell row click through
ToolsetBackend, server baseline capture, profile candidate transfer and durable
record commit. Each verifies refreshed known state through commit/undo/redo/undo,
retains the Creature handle and Spells section, then undoes the temporary casting
class and completes the original exact-file/save/reconnect lifecycle. Evidence:
`tmp/server-client-verification/spell-host-pending/` (two cases, runner exit 0).
The first attempt targeted a virtualized offscreen class option; the fixture now
chooses visible Bard. The second caught an actual click-routing bug: pending
command acceptance was incorrectly reported as failure by CommandResult::ok().
The remote click handler now explicitly accepts pending, without redefining ok().
Both failed attempts remain in spell-host-click/ and spell-host-visible/.

Refresh stores only selected class/modifier intent in BrowserWorkbenchRestore;
it reacquires choices and cancels restoration for user navigation or unavailable
values. The existing restoration case now proves a non-default pair, changed user
intent, missing class/modifier and changed section. All 33 focused spell/UI/restore
cases pass in `/tmp/spell-restore-check-tests.log` (19.797 seconds); no new test
cases. Final build (-j2) and format/diff checks pass. No GUI/GPU or Windows checks.
This proves received known-spell commit/history and refresh through the CPU
workbench harness. It does not prove prepared-use controls, graphical input,
or a non-undone known-spell edit across reconnect; the shared record persistence
path has separate coverage. Next: prepared-use query's third parameter needs an
explicit versioned contract; preserve the existing bounded query and profile-rule
boundary rather than introducing a bespoke spell command on the wire.

## Three-parameter record selections (Tier 1, 2026-11-23)

Observed input: prepared-use candidates require class/spell/modifier integers;
record providers already receive argument arrays, but reflection and codecs cap
those arrays at two. Existing RNVI requests, RNPS metadata and RNWV responses all
carry counts, so the layout needs no spell-specific fields. Extend the generic
bound to three using RNVI 23, RNPS 9 and RNWV 5 only for messages needing it.
Older versions retain the two-argument bound. RNPS 9 includes the v8 record-schema
table (possibly empty); RNWV 5 includes the v4 per-page object buffer (possibly
empty) and supports all existing scopes. Discovery advertises RNVI 23; client
acquisition rejects three-argument queries against older servers before queuing.

Cost on client/server CPU: one bounded version-selection scan per message,
one additional int32 per selected row (<=16), and existing vector storage; no new
object protocol, channel, capability bit or persistent journal version. Version
branching is outside row transformations. Error behavior stays atomic reject for
oversized/unsupported/older-version data. Simplification: reuse provider argument
arrays and existing bounded codecs; do not pack modifier bits into another value.
Reuse existing protocol roundtrip/corruption tests for new versions and downgrade
rejection, then existing reflection/candidate tests. Compile at -j2. This step does
not enable prepared UI controls until profile sources and UI binding are wired.

Three-parameter query verification: RNVI 23, RNPS 9 and RNWV 5 are implemented;
older wire revisions retain the two-parameter decode bound. Server discovery
advertises 23 and client acquisition gates extended queries before publishing any
request/counter changes. No prepared-spell profile source or UI control is enabled
by this generic change. All 198 protocol cases pass in
`/tmp/record-three-arguments-tests.log`, including all scopes, downgrade rejection,
existing codecs and four-parameter overflow. All 12 BrowserRecordViewsTest cases
pass in `/tmp/record-three-arguments-browser-tests-fixed.log`, including old-server
rejection and revision-23 acceptance. The pre-existing invalid-demand fixture
assumed reducing a root sequence invalidated generation-scoped metadata; changed
that case to an explicitly cancelled parent, retaining atomic rejection checks.
No production validation was relaxed to make it pass.

All 41 record-reflection cases pass in
`tmp/server-client-verification/record-three-arguments/`; the shared-provider/GC
case now declares three parameters and reads the third, preserving input order
and values through capture. Two existing discovery/reconnect transport cases pass
in `record-three-arguments-transport/`. Core/protocol/browser/focused/transport
builds pass at -j2. Initial build errors (misplaced decoder variable, explicit
ObjectHandle initialization, synthetic-source quoting) were corrected; failed
logs remain under /tmp/record-three-arguments*. No new test cases. Diff/format
checks pass; no GUI/GPU/Windows check, no full CI timing claim. Next implementation
is profile-owned prepared add/remove candidates plus installed UI bindings and
received +/- controls using this now-verified query boundary.

Prepared-use integration (Tier 1): extend the existing installed Spells binding
batch with paired prepare/remove roles naming the same authored record collection
and class/spell/modifier parameters. Read-only/known-only profiles remain valid.
The profile candidate providers reuse prepare_memorized_spell_edits (<=16 owners,
exact +/-1 uses, profile-selected slots); common C++ receives only record metadata
and values. The command and pointer handlers reuse the same guarded candidate
queue and origin/publication checks. Enable prepared controls only with paired
bindings and server RNVI revision >=23. Error/missing slot/stale state rejects;
no optimistic native mutation. Cost is two more fixed action descriptors per
active widget, one extra query integer per gesture and the existing bounded
candidate transfer. Extend existing binding/command/local spell and real-host
lifecycle tests; preserve profile ownership, personal history and refresh intent.

Prepared-use verification (2026-11-23): profile add/remove providers and installed
paired bindings now drive received +/- controls and the existing console command
through the generic candidate pipeline. The blueprint and placed-creature host
lifecycles pass click increment, commit/undo/redo/undo, console increment and
click decrement, refreshed counts/class selection, exact saved JSON and subsequent
class deletion. Clearing a use intentionally retains an empty authored slot;
class deletion removes it. The fixture now includes that slot in its full-file
expectation rather than assuming decrement is an exact inverse of increment.

Evidence: `tmp/server-client-verification/prepared-spell-slot-fixed/` contains
two connected cases and 135 profile/assignment regressions, all passing.
`/tmp/prepared-spell-bindings-tests.log` contains two passing existing cases,
including alternate schema names, reordered class/spell/modifier parameters and
atomic rejection of a missing modifier. Build at -j2, diff whitespace and touched
C++ clang-format checks pass. Earlier failed fixture attempts remain in
`prepared-spell-remove/` and `prepared-spell-slot/`; the latter also exposed an
initializer-list mistake in the expected JSON, corrected with an explicit object.
No new test cases or gameplay behavior changes were needed for this verification.

Remaining acceptance: retain a nonempty prepared use across disconnect/restart
and read it through the received Spells view (current lifecycle clears it before
restart); independent-client spell refresh; graphical/Windows checks. These
focused passes do not close full editing coverage or establish hosted CI headroom.

Retained-use restart check (Tier 1): extend the same two connected lifecycles,
undoing decrement so one prepared use survives shutdown. Compare the complete
native document, then select its class in the reacquired Spells view and check
the count before continuing class deletion. Inputs are the existing level-zero,
unmodified spell fixture and received choice metadata; no production contract
changes. Reuse the existing restart rather than add another server process/test.
Cost is one history operation and bounded view acquisition per existing case.
Fail on missing rows, wrong counts or changed unrelated JSON; no performance
claim. Independent-peer refresh remains a separate acceptance requirement.

Retained-use restart verified: both existing blueprint and placed-creature host
cases pass in `tmp/server-client-verification/prepared-spell-restart/`. They undo
the decrement, retain the readied slot in the exact full-document comparison,
reopen against a fresh server world, select class 2 through received choice state,
and assert the same spell has one additional use and remains editable. Subsequent
class deletion still removes its known/prepared rows and passes the final exact
file comparison. Build (`/tmp/prepared-spell-restart-build.log`), clang-format and
diff checks pass. No production changes, additional test cases or GUI launches.
This closes the retained prepared-use restart gap above; independent-peer spell
refresh and graphical/Windows acceptance remain unverified.

Two-peer spell acceptance (Tier 1): extend the existing class peer host after its
disjoint edits, using the now-Cleric first creature. Query prepared spell 11's
candidate from the profile, combine it with captured record revisions using the
existing candidate converter, and commit through the ordinary intent path.
Both peers acquire spell-state rows after invalidation; verify uses 0/1 through
commit, undo, redo and final undo. Reuse the host, caches, history and metadata;
no new test case or production protocol. Cost is bounded record queries and four
edits in that existing CPU/network case. Missing rows, wrong counts, failed
invalidation or unrelated final-file changes fail the test.

Two-peer prepared-use acceptance passes in
`tmp/server-client-verification/prepared-spell-peers-retired/`: the extended class
case and adjacent feat case both pass. Both clients independently acquire the
same spell-state rows, observe invalidation/retirement after peer 0 commits its
profile-produced candidate, and reacquire matching 0/1 counts through commit,
undo, redo and final undo. Exact final JSON preserves both clients' earlier
disjoint class edits. This proves the headless subscription/data path, not two
graphical workbenches or sparse record deltas.

Fixture corrections: choose a level-zero spell actually offered by the received
profile rather than hardcode spell 11; reconstruct the open request from its
accepted response for candidate validation; retain the captured batch epoch;
allow invalidated child interests to be retired entirely. The initial unchecked
row access caused a test-process SIGSEGV, resolved by checking row presence.
Failed attempts remain under `prepared-spell-peers*`. Build at -j2 and format/diff
checks pass. No production code changes, additional test cases or GPU launches.
Remaining: graphical/Windows acceptance and the broader editor coverage ledger.
