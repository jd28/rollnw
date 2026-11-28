> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-shared-version-table--granted-spatial-capture--verification"></a>

### Shared version table / granted spatial capture — verification

TextVersions is now ObjectFieldVersions throughout the live source. It retains
text rows and adds sorted spatial rows under one epoch and combined 100000-counter
limit. Cold binding validates all seed storage before publishing either partition;
pruning keeps counters for live objects even if their component disappears. The
existing mixed capture API now accepts explicit spatial grants/requests, shares
the 16-owner bound and returns exact expected==desired values with default or
seeded counters. It does not grant editing or create spatial history.

Nonempty spatial columns currently reject at write admission, intent identity,
intent encoding and capture-reply encoding. This deliberate integration guard
prevents silent omission until the write/history and versioned codecs are ready.
The existing text/primitive wire formats and durable records are unchanged.

145 checks pass: 28 assignment, 27 history, 17 operation, 32 intent/history-adapter,
40 workbench and one actual-host Additional Cost edit/undo/redo/forced-restart
recovery scenario. The host scenario verifies existing editing survived the shared
counter change; it is not spatial authoring acceptance. Evidence manifests:
workspace-spatial-capture, workspace-spatial-capture-workbench and
workspace-spatial-capture-host under tmp/server-client-verification. All relevant
client/server/browser/transport targets build at -j2; logs are
workspace-authoring/build-spatial-capture-final.log and
build-spatial-capture-apps.log. The earlier build log retains a test-initializer
compile error, corrected before the passing run. No GUI/GPU or Windows runtime
checks were performed; no user projects or installed binaries were changed.

Next: spatial write admission/counters/effects, personal compensation and versioned
journal/replay, then placement-policy and connected-control integration. The full
spatial and server-client milestones remain unfinished.

<a id="legacy-mixed-native-publication--tier-1-integration-contract"></a>

### Mixed native publication — Tier 1 integration contract

Extend PreparedObjectFields with the owned spatial token and an overload accepting
spatial rows; existing overloads delegate with an empty span. All partitions share
the existing 16-owner bound. The native 48 spatial-slot cap remains independent
of the existing text/primitive caps. No new transport or client permission yet.
Spatial preparation must complete without writes, and failure in any later text
or primitive preparation must preserve the caller's previous token. Before any
publication, validate every receiver including spatial expected values, object
lifetimes and area IDs. Only then publish all partitions through their existing
no-fail operations. Move the spatial preflight and unchecked copying into private
methods reused by standalone and mixed publication; do not publish spatial changes
and then attempt a fallible text/propset operation.

Inputs are the current bounded primitive/text spans plus at most 48 spatial rows;
output remains one owner-thread prepared token. Cost is one fixed spatial token
per prepared mixed request and bounded preflight lookups; no per-object state,
new runtime cache or allocation during publication. The native token preserves
ObjectHandles and values; server admission remains responsible for version guards,
grants, placement policy and durable identities. Verification requires successful
mixed position/name/primitive updates, stale spatial preflight preventing all
text/primitive writes, late primitive failure preserving previous preparation,
aggregate owner rejection, moved-token safety and existing nonspatial regression
coverage. No performance claim or graphics acceptance from this CPU integration.

<a id="legacy-mixed-native-spatial-integration--verified"></a>

### Mixed native spatial integration — verified

PreparedObjectFields now owns the spatial preparation and counts its owners in
the combined 16-owner limit. Both standalone and mixed publication reuse the same
private spatial preflight/unchecked-copy implementation. No spatial publication
occurs until all mixed receivers pass validation. Existing nonspatial overloads
use an empty span and retain their behavior. A failed late primitive preparation
preserves prior prepared spatial/text state; a stale spatial value rejects the
whole mixed publication before comments, localized names or primitive fields move.
The prepared token owns fixed spatial values (no component pointers) and moves
with the existing token. No transport or durable spatial encoding is enabled.

All 107 CPU checks pass with no skips: 7 native spatial, 32 mixed/native field,
24 server assignment, 27 personal-history and 17 durable-operation checks.
The latter groups verify existing nonspatial behavior; they do not prove spatial
journal/replay support. Evidence:
tmp/server-client-verification/workspace-spatial-mixed/verification-manifest.json;
build log workspace-authoring/build-spatial-mixed.log (-j2). Formatting and
git diff --check pass. GUI/GPU and Windows runtime were not exercised. No timing
or allocation benchmark is claimed for this integration.

Next required integration is the server assignment/effect, grant/version and
history contract, followed by versioned intent/journal capture and recovery.
Connected transform controls remain disabled until the authority, placement,
dependent-geometry and sparse-view gates above are complete.

<a id="legacy-native-spatial-preparation--implementation-evidence"></a>

### Native spatial preparation — implementation evidence

ObjectSpatialEdits.hpp/cpp now provide bounded capture, atomic preparation and
publication over existing spatial components. Fixed token arrays own all values;
publication re-resolves full handles, rechecks all expectations/area IDs, then
writes the complete batch. It does not create components, retain relocatable
pointers, invoke profile rules or claim edit authority. Exact float comparisons
preserve signed zero. Failure diagnostics capture row/owner/slot and expected,
desired/current values before unwinding. Ordinary position/orientation/scale
setters and existing local authoring remain unchanged.

Seven CPU tests pass: capture/output atomicity, independent slots and moved-token
consumption, same-output failed preparation, whole-batch stale/dead/area checks,
nonfinite/nonpositive scale and signed zero, 48-slot/16-owner/duplicate bounds,
empty batches and service-generation fencing. Evidence:
tmp/server-client-verification/workspace-spatial-native/verification-manifest.json.
Build: workspace-authoring/build-spatial-native-final.log (-j2). The first build
caught an invalid integer assignment to the typed ObjectID in a test fixture;
that log is retained separately. git diff --check passes. No speedup is claimed;
publication's no-allocation property follows its fixed copies/lookups, not a
measured allocator benchmark. GUI/GPU and Windows execution were not performed.

This closes only the native preparation gate. Mixed admission, durable encoding,
recovery, personal undo, placement policy, encounter dependent changes, sparse
updates and connected controls remain unchecked. Do not present this as working
server movement or enable the UI before those gates pass.

<a id="legacy-sound-timing-and-store-flag-controls--tier-1-contract-2026-11-13"></a>

## Sound timing and store flag controls — Tier 1 contract (2026-11-13)

Bind the existing Sound Priority/Interval/Interval Variation rows and Store Black
Market checkbox to annotated fields. NWN import maps Priority to uint8 and timing
to uint32; live propset ints support authoring 0..255 and 0..INT32_MAX respectively.
Black Market uses 0..1. Reject unsupported values; do not clamp, reinterpret
negative imported data or expose unverified pricing policies. Existing row layout,
batched capture/CAS, compact journal and undo/redo serve these controls unchanged.
Four added profile assignments are the only production eligibility change. No
protocol, custom widget, core NWN policy or inventory mutation is introduced.
CPU cost is four additional compiled fields and ordinary integer gesture work;
no new round trips or performance claim. Verify all four row bindings/ranges and
production host cases covering invalid values, accepted edits, compensation,
forced-stop recovery and exact JSON preservation. Sound tests use blue_bell.uts;
Store tests use an empty native fixture to isolate its flag from inventory assets.
Native/connected parity and current-profile inventory must pass; GUI and Windows
runtime checks remain separate. No user project or installed files are changed.

**Verification:** All 83 checks pass: 79 schema, authored-record, native
inspector and workbench checks plus four actual-host cases. Each host case checks
out-of-range rejection, accepted upper-bound/flag edits, undo/redo, forced-stop
recovery and exact native JSON preservation. Store authoring uses the same shared
admission/persistence path as other object types. Profile inventory is now 73
editable fields: 65 scalar/fixed-array and eight TextRefs. All touched application
and test targets build at -j2. Evidence:
`tmp/server-client-verification/workspace-sound-store-controls/verification-manifest.json`
and `workspace-sound-store-host/verification-manifest.json`; build log
`workspace-authoring/build-sound-store-controls.log`. No graphics, installed
binary replacement or user-project writes occurred. Graphical/Windows acceptance
and structural editing remain open.

<a id="legacy-inspector-row-projection-and-schema-authority--follow-up-2026-11-13"></a>

## Inspector row projection and schema authority — follow-up (2026-11-13)

User-requested addition, reconciled against current source:

- [x] FieldEdit is [[value_type]], with native output filled directly into the
  contiguous StructArray buffer. Read-only project_object_inspections bypasses
  describe_edit_fields. The engineering-audit evidence below covers both changes.
- [x] authored_text.Detail is already [[value_type]]. Preserve its existing
  record schema, canonical identities and client workbench bindings.
- [ ] Convert inspection.ObjectDetailsRow to [[value_type]] where supported,
  preserving row construction, mutation/writeback, strings and GC lifetime.
  Trace the complete producer -> array -> C++ RecordPage path before changing
  representation. Validate direct indexed writes and loop-copy semantics; merely
  adding the annotation must not silently discard updates to array elements.
- [ ] Measure transient allocations/GC and capture latency before and after on
  representative creature, area and item inspectors and bounded owner batches.
  Include allocations during indexed reads and C++ column extraction: current
  StructArray::get_value still boxes reads. Strings and arrays also allocate.
  The proposed elimination of nearly all transient GC traffic is a hypothesis,
  not an established result. Optimize measured remaining work using existing
  value/record paths; avoid a second row protocol or new persistent object cache.
- [x] All eight cited CreatureStats scalar fields now carry [[edit]] annotations:
  save_fort/save_reflex/save_will, disarmable/immortal/lootable/chunk_death/plot.
  Their editor bounds derive from reflection; native and connected parity and
  eight actual-host durable recovery scenarios pass (evidence below).
- [ ] Continue the authority audit across remaining supported authoring fields.
  <root>.propsets owns static propset eligibility/bounds; layout, rule-dependent
  calculations, explicit intrinsic destinations and authorization retain their
  separate responsibilities. Dynamic skill editing remains gated on its batch,
  element identity, conflict and persistence contract. Do not claim all authoring
  is schema-driven merely because the cited eight scalar fields are migrated.

Cost/acceptance: value rows trade per-row GC objects for contiguous row storage;
string payloads and copies remain. Pay and measure CPU/memory costs on the existing
Linux harness, recording Windows execution separately. Require identical displayed
rows and owned RecordPage columns, valid lifetime after GC/source release, intact
edits and malformed-batch rejection. File any unresolved semantic decisions here
before implementation. This follow-up does not expand GUI or protocol scope.

<a id="legacy-inline-row-implementation-and-discovered-call-boundary-requirement"></a>

### Inline-row implementation and discovered call-boundary requirement

Baseline benchmark now measures profile_record_sources through capture_record_pages
for cloth028 item, drorry creature and test_area area fixtures, batches 1/16,
three repetitions. Heap allocation counts use live allocations plus GC-reclaimed
objects (ScriptHeap frees occur through GC); C++ output allocations are not counted.
Inputs load outside timing. Evidence: workspace-authoring/inspector-projection-before.json.

ObjectDetailsRow value storage passes Details/lifetime tests but exposes native
Array.sort closure entry assigning heap-boxed value arguments directly to registers.
STACK_FIELDGET requires callee stack values. Fix both native execute entry points
with one batch argument-copy helper: primitive/reference values remain unchanged;
boxed value structs/fixed arrays copy validated heap bytes to callee stack;
reentrant stack values copy from the caller frame. Reject invalid types, stale
heap pointers and out-of-range stack storage. Stack slots retain GC scan metadata.
This reuses existing callee stack allocation, adds no wire format or editor
workaround, and costs one necessary value copy per value argument. Verify sorted
Creature Sheet, direct native value calls, copy isolation, GC roots and errors,
then rerun end-to-end measurements before claiming a benefit.

<a id="legacy-direct-inline-array-reads--tier-1-contract-2026-11-13"></a>

### Direct inline array reads — Tier 1 contract (2026-11-13)

Patterns: VirtualMachine GETARRAY heap reads call Runtime::array_get, which boxes
StructArray elements; ArrayGet intrinsic and immediate-array GETARRAY already copy
raw elements into GC-described frame storage. Reuse IArray::element_data and
CallFrame::stack_alloc. No new opcode, wire layout or array abstraction.

Input is an existing heap array plus an integer index, commonly inspector row
arrays scanned repeatedly (measured batches of 1/16 owners). Output is an owned
frame-local value copy; explicit array writes remain required. Schema/layout is
stable per Runtime, array contents are mutable. Negative/out-of-range indices keep
existing failures. Preserve ordinary reference/primitive and legacy-sized-array
reads through the existing fallback; component arrays retain canonical decoding.

On Linux x86-64 the bounded change replaces a temporary heap allocation followed
by a stack copy with a direct raw-element copy for inline storage. Windows has a
separate switch dispatch implementation and must receive the same change, but
runtime validation remains unverified here. Existing array pointers are borrowed
only during the copy; the interpreter API needs them to address the actual array
buffer. Stack growth cannot relocate heap array storage. GC metadata follows
existing type_may_hold_heap_refs policy. No threading change.

Modify VirtualMachine.cpp in both GETARRAY dispatches; add runtime regressions for
copy isolation, explicit writeback, indexed/foreach reads, strings, bounds failure
and allocation counts independent of repeated reads. Existing plural array loops
consume this instruction; it is a single bytecode instruction, not a new singular
subsystem API. Simplification removes boxing using existing storage; leave compiler
copy elimination and sort allocation changes out until measurements justify them.
The first allocation regression exposed default-string allocations from compiler
STACK_ALLOC immediately before overwriting each indexed/foreach row. Remove those
two redundant allocations/copies in AstCompiler.cpp: GETARRAY now supplies an
independent frame value. Keep local-variable copy initialization unchanged. The
allocation test hoists its comparison string outside the read loop so it measures
array reads rather than repeated string-literal construction.
Build at -j2, run bounded CPU runtime/record/workbench groups, then rerun the six
inspector benchmark cases. Retry ObjectDetailsRow conversion only after measuring
this prerequisite. Done requires identical rows and successful edits/lifetimes,
no per-read script allocation in the targeted regression, and recorded measured
results; any semantic regression rejects the change.

<a id="legacy-direct-read-verification-and-second-inline-row-experiment"></a>

### Direct-read verification and second inline-row experiment

The retained change copies heap StructArray elements straight into frame storage
in both GETARRAY dispatches. Compiler indexed/foreach reads no longer allocate and
initialize a row that GETARRAY already copies. Ordinary local copy initialization
and native array/sort boxing remain separate work. No opcode or protocol changed.

All 230 CPU checks pass: 110 VM/runtime/reentrant, 44 GC/unmanaged/component-array,
12 authored records, 24 native property tree and 40 workbench checks. The new read
regression checks identical script allocation counts for 1 versus 128 iterations,
with independent copies, explicit writeback, strings and invalid-index recovery.
An old foreach test asserted STACK_ALLOC/STACK_COPY instructions; it now executes
closure-bearing rows and verifies loop mutation cannot change source elements.
Evidence: tmp/server-client-verification/workspace-inline-array-final/
verification-manifest.json. Initial failed allocation/old-opcode assertions remain
in workspace-inline-array-reads and workspace-inline-array-copies respectively.

Three-repetition Linux benchmark medians (CPU us / script heap allocations):

| Fixture / owners | Direct reads, reference rows (retained) | Direct reads, inline rows (rejected retry) |
| --- | --- | --- |
| Item / 1 | 100.87 / 426 | 159.76 / 823 |
| Item / 16 | 1228.54 / 6051 | 2422.82 / 12403 |
| Creature / 1 | 577.28 / 2588 | 1033.03 / 4998 |
| Creature / 16 | 8416.75 / 40598 | 15167.66 / 79158 |
| Area / 1 | 68.23 / 294 | 102.80 / 546 |
| Area / 16 | 769.24 / 3969 | 1795.64 / 8001 |

Evidence: workspace-authoring/inspector-projection-direct-reads.json and
inspector-projection-inline-retry.json. Against the earlier retained baseline,
script allocations decrease in all six cases; timing is mixed with CPU scaling
active, so no broad latency win is established. Inline ObjectDetailsRow still
fails the allocation/latency gate and its annotation was again removed. The 230
passing checks used the retained reference-row representation. Remaining observed
work includes default initialization before local copies and boxing in native
array readers/sort. Do not claim most GC traffic is removed or mark the row
conversion complete. No graphical or Windows runtime verification was performed.

<a id="legacy-measured-outcome-retain-reference-rows-for-now"></a>

### Measured outcome: retain reference rows for now

The ObjectDetailsRow value-type experiment failed the allocation/latency gate and
was reverted. FieldEdit and authored_text.Detail remain value types. The native
value-argument copy correctness fix and regression tests remain; no allocation or
latency improvement is claimed for that fix.

Linux CPU benchmark medians, three repetitions (CPU scaling enabled):

| Fixture / owners | Baseline CPU us / script allocations | Inline trial CPU us / script allocations | Retained CPU us / script allocations |
| --- | --- | --- | --- |
| Item / 1 | 84.41 / 453 | 216.46 / 1422 | 85.54 / 453 |
| Item / 16 | 1496.98 / 6483 | 3309.59 / 21987 | 1417.14 / 6483 |
| Creature / 1 | 616.01 / 2686 | 1182.27 / 8176 | 465.39 / 2686 |
| Creature / 16 | 9532.58 / 42166 | 24230.05 / 130006 | 11583.30 / 42166 |
| Area / 1 | 58.84 / 302 | 159.92 / 906 | 58.82 / 302 |
| Area / 16 | 731.20 / 4097 | 2424.15 / 13761 | 921.89 / 4097 |

Evidence: tmp/server-client-verification/workspace-authoring/
inspector-projection-{before,after,retained}.json and
inspector-projection-comparison.json. `after` denotes the rejected experiment,
not the retained implementation. Counts cover the script heap, not all native
allocations. Retained counts match baseline; timings vary, so these measurements
do not establish a speedup. Investigate boxed StructArray reads before retrying
ObjectDetailsRow conversion; keep that optimization unchecked.

Final retained implementation: 185 CPU regression checks pass (109 VM/runtime/
reentrant, 12 authored records, 24 native property tree, 40 workbench text), with
no failures or skips. Evidence:
tmp/server-client-verification/workspace-value-call-final/verification-manifest.json.
Tests cover native value-copy isolation, sorting closures, invalid storage and
recovery, row writeback, string ownership and GC lifetime. Earlier failed trials
remain in their separate evidence directories. GUI/GPU and Windows runtime checks
were not run in this follow-up.

<a id="legacy-annotation-engineering-audit--implementation-contract-2026-11-13"></a>

## Annotation engineering audit — implementation contract (2026-11-13)

User-directed follow-up, Tier 1 per bounded change. Prioritize these ahead of
additional Sound/Store controls (those have not been implemented):

- Complete eight CreatureStats scalar annotations and remove duplicated bounds
  only after checking all consumers. Skills remain dynamic arrays and cannot lose
  their local-only bounds while array authoring is deferred.
- Read-only inspection projects group/label/value directly from the raw producer;
  do not build unused edit metadata. FieldEdit becomes a value type, and its native
  batch producer fills the existing contiguous StructArray storage directly after
  validating layout. Marking the script type alone would leave per-row heap work.
- Audit reflected declaration capacity against the 1 MiB cap before publication;
  preserve atomic outputs and the existing 4096-row/256-byte identifier bounds.
- Verify negative bounds: Parser::parse_annotations uses parse_expr; unary literal
  folding and an explicit INT32_MIN case already exist. Extend regression coverage
  for -1 and -32768 through both TypeTable paths; do not rewrite working parsing.

Batch contract for FieldEdit: two matching string arrays, 0..128 entries, names
at most 256 bytes; output owns inline bool/int32/int32 rows. Missing schema/field
produces false/0/0; invalid shape/type/layout rejects the native call. One buffer
and linear stores use validated reflected offsets; no native struct ABI assumption,
new allocator or per-object persistent cache. Scope remains Runtime lifetime.
Read-only strings must retain parity; editor metadata must retain exact bounds.
Costs are CPU VM/native work on Linux/Windows; removed allocations are expected
from the implementation, with latency claims withheld until measured. Verify
inline storage, returned-value lifetime and existing malformed-batch checks,
compiler bounds, native/connected parity and durable host edits for new fields.

**First audit verification:** 48 checks pass for annotations, alternate-profile
synthesis, authored records, native inspector and object-array regressions.
Read-only projection now bypasses discarded edit reflection. FieldEdit is an
inline value type and native production writes its validated contiguous buffer,
with returned-array lifetime verified across GC. Negative -1/-32768/INT32_MIN
bounds survive both TypeTable construction paths; parser changes were unnecessary.
The inline test exposed a separate compiler defect: direct value-array indexing
left a heap value for stack field access. Indexed value expressions now use the
same stack allocation/copy path as local initializers and for-loops. The initial
failure is retained in `workspace-annotation-audit`; passing evidence is in
`tmp/server-client-verification/workspace-annotation-audit-final/verification-manifest.json`.
Build logs: `workspace-authoring/build-annotation-audit.log` and
`build-annotation-audit-array.log`. No latency or allocation-free capture claim:
StructArray::get_value still boxes reads; eliminating that is not part of this fix.
Eight CreatureStats annotations/bounds cleanup and earlier reflected capacity
accounting remain pending. uint8 constants also serve unannotated dynamic skill
arrays, so removing them indiscriminately would break existing local controls.

**CreatureStats coverage verification:** The eight remaining exposed scalar
fields are now annotated: save_fort/save_reflex/save_will use -32768..32767;
disarmable/immortal/lootable/chunk_death/plot use 0..1. Native creature rows and
shared Details reflect these bounds once at their editor boundary; read-only
inspection uses raw presentation rows. Removed duplicated int16/ability constants;
renamed and retained skill_rank_min/max only for deferred local dynamic skills.

87 checks pass: 79 schema, native/connected inspector and workbench cases plus
eight production-host cases. Each host case rejects an invalid edit, accepts an
edit, undoes/redoes, survives forced termination/recovery and checks exact native
JSON preservation. The first host fixture referenced unavailable custom inventory;
the final fixture uses the established minimal creature as the ability tests do.
The initial stale browser-binary failure is superseded after relinking the current
compiler. Evidence: `tmp/server-client-verification/workspace-creature-scalars-final/verification-manifest.json`
and `workspace-creature-scalars-host-final/verification-manifest.json`.
Build logs: `workspace-authoring/build-creature-scalar-annotations.log`,
`build-creature-scalar-browser.log`, `build-creature-scalar-host.log`.
Current inventory: 69 editable fields, 61 scalar/fixed-array plus eight TextRefs.
Earlier counts remain dated evidence. Graphical/Windows checks and the reflected
string-capacity follow-up remain open; no installed files or user projects changed.

**Reflected-capacity implementation contract:** Count eligible reflected rows
before materializing them, reserve the combined hook/reflection vector once, and
carry one byte counter including actual vector capacity and string capacities
plus terminators. Validate source identifier lengths before copying and canonical
name length before concatenation. Preserve final semantic/duplicate validation
and unchanged caller output on failure. The added linear schema counting pass
replaces repeated vector growth; it is bootstrap work, not a hot capture path.
No speedup claimed. Test oversized scalar and TextRef reflected batches that are
under 4096 rows but exceed 1 MiB, plus existing merge/canonical/atomic-output tests.
The cap describes owned declaration storage; allocator overhead, VM schema memory
and final validator scratch remain outside it, as in the existing contract.

**Capacity verification and four-item audit outcome:** Reflection now counts
eligible rows before materialization, reserves combined declaration capacity and
accounts copied strings (capacity plus terminator) against the same running 1 MiB
budget as hook output. Identifier lengths are checked before copying; canonical
length is checked before concatenation. Final duplicate/semantic validation and
atomic publication remain. Two generated schema cases stay below 4096 fields but
exceed the byte cap (3,600 scalar and 2,600 TextRef fields); both reject with prior
caller output intact. Existing valid/mixed-hook/canonical cases remain passing.

117 test executions pass: 42 schema/assignment checks (some filters overlap),
63 workbench/client-authoring checks and 12 production-host recovery cases (eight
creature fields plus canonical name/description/Tag/Comments). Evidence manifests:
`tmp/server-client-verification/workspace-reflected-capacity/verification-manifest.json`,
`workspace-reflected-capacity-workbench/verification-manifest.json`, and
`workspace-annotation-audit-host-final/verification-manifest.json`.
Client and focused targets build successfully at -j2; logs are
`workspace-authoring/build-reflected-capacity.log` and
`build-reflected-capacity-client-host.log`. All four requested engineering-audit
items are addressed, with skill bounds explicitly retained only for local dynamic
arrays. This closes that audit, not the full editing or graphical/platform gates.
Prior timing/allocation measurements predate these changes; no new speedup claim.

<a id="legacy-item-additional-cost-authoring--tier-1-contract-2026-11-13"></a>

## Item Additional Cost authoring — Tier 1 contract (2026-11-13)

Expose the existing Additional Cost Details row through the existing integer
assignment path. Input is ItemStats.cost_additional, an int32 propset field;
legacy AddCost reads are uint32 in the NWN import policy, while modern authored
operations use signed int32. The supported edit domain is 0..INT32_MAX; reject
negative edits, never clamp or reinterpret them. Existing nonconforming imported
values are not silently repaired. Do not make derived base cost editable.
Add one profile [[edit(0, 2147483647)]] declaration and bind the existing row to
that field; no core field-name policy, new protocol, widget, or persistence path.
Common case is one integer gesture; existing batch capture/CAS/history and native
JSON checkpointing serve it. Cost is one more compiled assignment/manifest field
on Linux/Windows; no measured latency claim or extra round trip.
Verify native/connected row identity and bounds, schema inventory, and one actual
host scenario with max-value acceptance, negative rejection, undo/redo, forced
termination, recovery and exact preservation of unrelated JSON. Preserve all
other controls and record historical inventory measurements as dated evidence.
Graphical and Windows checks remain unverified. This extends the full editing
coverage gate without waiting for unrelated performance measurements.

**Verification:** 80 checks pass: 79 profile, native inspector, connected record
and workbench checks, plus the production-host Additional Cost scenario. The host
accepts INT32_MAX, rejects -1, compensates undo/redo, recovers after forced process
termination and checkpoints exact JSON while preserving unrelated fields. The
native range test now includes this existing row's new integer control. The initial
run's stale expected-range failure is superseded by the final passing run.
Client, general and focused test targets build at `-j2`. Evidence:
`tmp/server-client-verification/workspace-additional-cost-final/verification-manifest.json`
and `workspace-additional-cost-host/verification-manifest.json`; build logs
`workspace-authoring/build-additional-cost.log` and `build-additional-cost-native.log`.
Current profile inventory is now 61 editable fields: 53 scalar/fixed-array and
eight TextRefs. Earlier 60/52 inventory and allocation/timing numbers remain dated
pre-extension evidence. No new protocol or core eligibility policy was added;
GUI/Windows acceptance remains open. No installed binaries were replaced.

<a id="legacy-schema-driven-field-annotations-and-reflection--tier-2-editor--gameplay-client"></a>

## Schema-driven field annotations and reflection — Tier 2 (editor + gameplay client)

**In progress: compiler metadata, assignment/view synthesis, NWN scalar migration and record reflection/cache implemented; canonical text/journal migration and reflected read-provider/workbench integration implemented; compiled inventory and consolidated CPU acceptance complete; final performance/platform acceptance pending.** Shared editor/gameplay metadata
infrastructure, initially scoped to toolset authoring and inspection. Tag/comment
editing is implemented and verified below; preserve that usable editing path
through this refactor. Annotation cleanup must not delay exposing working edits.

<a id="legacy-frame-inputs-and-limits"></a>

### Frame, inputs and limits

Adding an editable property currently duplicates schema/field names and bounds
across propsets, replication assignment tables, authored-text mapping functions
and inspection producers. Propset TextRef fields also use flattened aliases
(`creature_first_name`, `door_description`, `waypoint_map_note`) while scalar
assignments use actual schema/field identities. Make `<root>.propsets` the single
source of static per-field edit eligibility and scalar bounds using `[[edit]]`
and `[[edit(min, max)]]`. Keep multi-field game rules, presentation groups,
widget choice, authorization and gameplay replication policy outside annotations.
An editable declaration is not a peer grant or automatic gameplay disclosure.

Plan B/reuse: retain `PropsetAssignmentDefinition`, `TextAssignmentDefinition`,
`PropsetViewBindings` and `TextBindings` as compilation inputs/results; synthesize
batches from reflected metadata rather than replace admission, protocols or
storage. Preserve the shared server/game-client architecture and profile policy
boundaries. No NWN-specific field names or rules enter core reflection.

Supplied audit baseline: approximately 226 fields, 44 scalar/fixed-array
assignment rows, 6 named views, 10 text assignment rows (2 intrinsic LocStrings
plus 8 TextRefs), and 25 record declarations with 23 exporting every result
field in declaration order. These are **historical/unverified counts**, not sizing
measurements: the pre-migration inventory found **52** `R.assignment(...)` rows
(now migrated to annotations; see implementation evidence below). The supplied
propset counts (14, 16 and a 17-name list) disagree; recount schemas, transient
schemas, fields and exported record coverage before implementation.

Pre-implementation observations: `Parser::parse_decl_struct_member` preserved
member annotations on `VarDecl`, but FieldDef discarded edit metadata and
`profile_record_sources` executed the record declaration hook through
`profile_record_views`. The implementation evidence below supersedes this baseline:
FieldDef now retains eligibility/bounds and record captures use cached metadata.
All type-construction paths must retain identical resolved metadata.
Schemas are stable for a Runtime service generation; field reads and record
projections occur at interactive rates (existing limits include 16 owners and
128 selected fields per batch). Exact call frequencies are unmeasured.

ASSUMPTION: RNPS/RNPB/RNOP wire and durable journal compatibility must survive
migration — affects text identity aliases, descriptor rebinding and cache epochs.
ASSUMPTION: reflected schemas are finalized before profile metadata is published —
affects cache construction and invalidation; verify lazy compilation behavior.

<a id="legacy-chosen-design-and-simplification"></a>

### Chosen design and simplification

- Extract and validate edit facts once during compiler type resolution; store
  resolved metadata in the contiguous `StructDef::fields` table.
- Build sorted assignment batches once per Runtime generation from eligible,
  selected-profile, non-transient propsets. Do not scan unrelated imported
  profiles into authoring authority. Reuse current validators and bounded outputs.
- Remove manual NWN `R.assignment` and propset `R.text_assignment` tables, the
  per-inspector-row linear scan of `Replication.assignments()`, and duplicate
  bounds. Retain explicit intrinsic destinations because they are not propsets.
- Use canonical `<schema>.<field>` identity for propset TextRefs, e.g.
  `nwn1.propsets.CreatureDescriptor.name_first`, `.name_last`, `.description`,
  `nwn1.propsets.ItemDescriptor.description`, `DoorState.description`,
  `PlaceableState.description`, `WaypointState.description` and `.map_note`.
  Replace `_assignment(row)` alias matching with schema/field composition.
  Simplify `_field(row)` using reflected identity; preserve the existing record
  selection contract until its migration is explicitly defined.
- Reflect all provider return-struct fields when a record declaration supplies
  an empty field list. Keep explicit subsets/order where needed. Cache validated
  record-view metadata per generation rather than execute its declaration hook
  on every capture.
- Keep layout/groups in inspection code. Query edit eligibility/bounds by
  `(TypeID, field_index)` through reflection, rather than encode UI layout in
  compiler annotations or duplicate domain facts in widget producers.

<a id="legacy-annotation-and-metadata-contract"></a>

### Annotation and metadata contract

| Annotation | Intended types | Meaning / rejection |
| --- | --- | --- |
| `[[edit]]` | TextRef, bool, int, float, supported fixed arrays | Toolset assignment eligibility; TextRef uses canonical schema/field identity. Integer default domain is INT32_MIN..INT32_MAX. Other primitives retain their existing validation. |
| `[[edit(min, max)]]` | Integer scalar/fixed array and integer newtypes | Inclusive int32 bounds. Reject non-integer bounds, overflow, wrong arity, min > max, duplicate/conflicting annotations and unsupported storage. |
| Dynamic arrays | Proposed `array!(T)` / `array!(int)` extension | Existing assignment/durable code rejects dynamic arrays. Do not advertise editable arrays until element identity, resizing, conflicts, inverse operations and persistence have a completed contract. |

Reject edit annotations on transient propsets and unsupported field types with
compile-time diagnostics at the annotation range, before profile bootstrap makes
objects. Resolve aliases/newtypes consistently with existing field descriptors.
Define whether annotations on non-propset structs are rejected (preferred) before
implementation. Treat invalid annotations as errors, never silently ignore them.

Proposed minimal `FieldDef` addition:

```cpp
bool is_editable = false;
int32_t edit_min = INT32_MIN;
int32_t edit_max = INT32_MAX;
```

Retain existing name, type, offset, generic parameter and component-array fields.
Owned by the TypeTable arena for the Runtime generation; no per-field heap
allocation. The supplied 32-byte total is a **layout target to verify** with
`sizeof`/alignment on supported builds, not a measured fact. The earlier proposed
12-byte `FieldEditMeta` with edit/view client masks and flags is superseded by
this toolset-only syntax; do not add unused masks or annotation string arguments.

Intrinsic `area_name` and `object_name` remain engine-level LocString destinations
(`ObjectTextStorage::area_name/object_name`, current enum spelling). Synthesis
must also preserve the explicit tag/comment destinations being implemented now;
it must not lose existing editable controls during migration. Whether intrinsic
registration is universal or selected by profile is a design gate: do not
silently widen grants or alter synthetic profiles' declaration sets.

<a id="legacy-components-and-implementation-map"></a>

### Components and implementation map

1. **Compiler reflection:** `smalls/types.hpp`, `types.cpp`, `TypeResolver.cpp`.
   Preserve annotations through both TypeTable construction paths and generic
   resolution; validate types/arguments once. Populate resolved FieldDef facts,
   preserving existing layout conventions and generation ownership.
2. **Runtime synthesis:** `smalls/runtime.hpp`, `profile_displays.cpp`.
   `profile_propset_assignments` collects eligible reflected primitive/fixed-array
   fields; `profile_text_assignments` collects eligible TextRefs and explicitly
   selected intrinsic destinations. Produce sorted owned definition vectors.
   Auto-populate the toolset `object_details` view from eligible primitive fields,
   using the existing view/assignment compilers. Define duplicate/merge policy
   before supporting legacy hook results alongside annotations; conflicting
   declarations must fail, not select a last writer.
3. **Record metadata:** same Runtime files plus `core/replication.smalls`.
   Allow `R.records` default `fields = {}` and `parameters = {}` where signature
   defaults permit; an empty field list expands to return `StructDef` indices
   0..field_count-1. Validate provider arity, column types and bounds. Cache
   successful `ProfileRecordView` metadata (proposed
   `std::optional<std::vector<ProfileRecordView>>`) and invalidate on generation
   replacement. Do not cache failed or incomplete bootstrap output. Preserve
   owned copy-out API behavior unless measured evidence justifies changing it.
4. **Profile simplification:** `nwn1/propsets.smalls`, `replication.smalls`,
   `authored_text.smalls`, `inspection.smalls`, `information_records.smalls`,
   `profile.smalls`. Annotate the *current* editable set, remove redundant
   assignment tables and forwarding hooks, compose TextRef names from schema and
   field, reflect bounds, and omit record column lists only for exact all-field
   exports. Preserve non-authoring views and explicit subset ordering.
5. **Tests:** compiler/type metadata tests plus
   `server_authored_text_records.cpp`, `server_propset_replication.cpp`,
   `server_text_bindings.cpp`, scalar/object assignment tests and
   `rollnw_client_workbench_text.cpp`. Update canonical identity expectations only
   alongside migration/replay tests; passing renamed tests alone is insufficient.

<a id="legacy-batch-transforms-bounds-and-ownership"></a>

### Batch transforms, bounds and ownership

| Transform | Input → output | Ownership/lifetime | Failure policy |
| --- | --- | --- | --- |
| Compiler extraction | StructDecl member annotation batches → contiguous resolved FieldDef rows | TypeTable arena, Runtime generation | Diagnostic at source range; reject invalid profile before publication |
| Scalar synthesis | Eligible registered propset FieldDef batches → sorted PropsetAssignmentDefinition vector | Caller-owned strings/rows; may outlive Runtime | Validate current caps (proposed 256 schemas, 4096 fields, 1 MiB); reject excess/duplicates atomically |
| Text synthesis | Explicit intrinsics + eligible TextRefs → TextAssignmentDefinition vector with canonical identity | Caller-owned declarations | Reject duplicate destinations, oversized identifiers/counts and incompatible aliases; preserve output |
| Record reflection | Record declarations + compiled provider return StructDef → validated cached ProfileRecordView vector | Runtime generation cache; owned copy-out | Reject missing provider, arity/type/field mismatch and >64 columns; preserve output |
| Binding/inspection | Resolved schema/field indices + existing grants → compiled assignments/views and existing widgets | Existing generation-scoped bindings/publication leases | Stale generation or ungranted field rejects; annotations never confer access |

The proposed synthesis caps must be reconciled with the existing validators;
do not quietly increase current limits. Identity lookup uses indices into
contiguous fields. Existing arena pointers are generation-scoped compiler data,
not a new pointer-heavy per-object hot path. Rebind consumers when Runtime metadata
changes; no cached native pointers may survive generation replacement.

<a id="legacy-compatibility-and-decisions-to-close-before-implementation"></a>

### Compatibility and decisions to close before implementation

- Canonical names are the target; flattened names must not remain the normal
  authoring API. Existing durable records store old declaration names, so simply
  renaming them breaks replay. Choose and test a bounded legacy-name migration or
  explicit compatibility mapping, separate from current canonical declarations.
  The supplied optional alias idea is a compatibility proposal, not annotation
  syntax or permission to silently rewrite a journal.
- Decide exact merge/deduplication behavior for legacy profile hooks retained by
  synthetic fixtures. Do not preserve two competing production sources of truth.
- Close dynamic-array semantics before marking them editable. Static annotation
  recognition alone does not implement array mutation/undo/recovery.
- Verify metadata cache lifetime against lazy provider compilation, selected
  profile changes and Runtime reload. Define all invalidation points.
- Retain gameplay sharing without making `[[edit]]` a gameplay write grant or
  exposing all toolset fields to game clients. Future client audiences need a
  separate completed design; no speculative masks now.

These unresolved decisions live here in the authoritative local issue; no separate
GitHub issue or inline TODO is required.

<a id="legacy-compiler-implementation-contract-2026-11-12"></a>

### Compiler implementation contract (2026-11-12)

First implementation batch: `FieldDef` gains eligibility and int32 bounds;
`TypeTable::define/add` retain identical literal metadata, and TypeResolver
validates each annotated member before a valid module can publish bindings.
Parser signed-literal folding is reused. Reject non-propset/transient fields,
duplicate annotations, wrong arity/named/non-integer bounds, reversed bounds,
non-integer bounded storage and unsupported dynamic arrays/strings. Plain scalar
TextRef and bool/int/float scalar/fixed-array storage are the initial domain.
No authorization changes or production annotations in this compiler-only batch.
Memory cost is the measured FieldDef size delta times all reflected fields;
compilation adds a linear member/annotation pass. No runtime speed claim.
Tests must check both TypeTable construction paths and invalid declarations;
subsequent synthesis still needs alias/newtype, TextRef and generation tests.

**Compiler evidence (2026-11-12):** the focused annotation tests and all 173
resolver/generic regression cases pass (the three focused cases are included in
that 173 total). Tests retain metadata through TypeTable define/add, reject 12
invalid declarations after successful parsing, and verify generic field defaults.
Generic instantiation now copies the complete source FieldDef before substituting
type/offset; the old partial copy would leave new metadata uninitialized.
FieldDef is 32 bytes on this Linux build. Initial test fixtures failed because
of missing struct semicolons; corrected negative fixtures require an edit-specific
semantic diagnostic rather than accepting any parse failure. Evidence:
`tmp/server-client-verification/workspace-edit-annotations-final/verification-manifest.json`
and `tmp/server-client-verification/workspace-edit-reflection-regression/verification-manifest.json`.
Build logs: `workspace-authoring/build-edit-annotations.log`,
`build-edit-annotations-final.log`, `build-edit-annotations-fixtures.log`.
Runtime synthesis, production annotation migration, TextRef/newtype-specific
coverage, old-journal migration and Windows verification remain open.

<a id="legacy-runtime-synthesis-implementation-contract-2026-11-12"></a>

### Runtime synthesis implementation contract (2026-11-12)

Read annotated fields only from the selected `<root>.propsets` module; imported
foreign profile modules do not confer eligibility. Emit scalar/fixed-array and
canonical TextRef declaration batches through the current assignment validators
and limits. Intrinsic destinations stay explicitly profile-declared. Legacy
hooks retain their existing output ordering; append sorted reflected declarations,
reject duplicate fields/destinations, and publish no partial output on failure.
This preserves fixture hooks while preparing removal of production tables. No
wire format, journal descriptor or peer grant changes in this batch. Cost is a
linear metadata scan and selected declaration copies/sort at declaration loading;
no per-object mutation work is added. Test alternate profile/newtype/TextRef
synthesis, foreign module exclusion, AST discard and duplicate-hook failure.

**Synthesis evidence (2026-11-12):** 45 focused test executions pass across
annotation synthesis, existing assignment schemas, text bindings, authored records
and NWN profile declarations (filters overlap). An alternate profile synthesizes
sorted scalar declarations, integer-newtype bounds and a canonical TextRef field;
unrelated imported profile annotations are excluded, and declarations survive AST
and source discard. Hook/reflection duplicate fields and text destinations reject
without replacing caller output. Existing hook order and production declarations
remain unchanged. The regression run caught a lost error message caused by
combining validator execution and string-view error reporting in one call;
validation now completes before constructing the reporting argument.
Evidence: `tmp/server-client-verification/workspace-annotation-synthesis-final/verification-manifest.json`.
Build logs: `workspace-authoring/build-annotation-synthesis.log`,
`build-annotation-synthesis-final.log`, `build-annotation-synthesis-diagnostics.log`.
Production table removal, reflected inspector lookup, automatic details views,
record reflection/cache, and old-name journal migration remain pending.

<a id="legacy-scalar-profile-migration-contract-2026-11-12"></a>

### Scalar profile migration contract (2026-11-12)

Move the existing 52 scalar assignment rows, with exact current bounds, to field
annotations. Remove NWN's scalar hook/table. The profile explicitly selects
`View.include_assignments` for its toolset details view; no view-name matching
or NWN names enter runtime synthesis. Reject that option for game/shared
presentation, retain ordinary explicit views, and validate combined field caps.
Details uses `core.object.describe_edit_fields` on matching schema/name arrays
(0..128 rows, identifiers <=256 bytes). Output is owned FieldEdit rows containing
eligibility/minimum/maximum; missing/non-propset/transient fields produce disabled
rows, malformed/oversized batches fail. Native fields are borrowed only during
the synchronous owner-thread call; no metadata pointer survives a generation.
This is schema reflection, not object admission. Grouping/widget choice remains
profile-owned. Remove the per-row assignment-table scan; pay one metadata lookup
per source row plus bounded result allocations. No measured speedup is claimed.
Tests cover alternate view names, exclusion of automatic gameplay exposure,
metadata/missing fields, empty/malformed/oversized batches, and unchanged NWN
assignment counts, bounds and authored-record values. Text alias/journal migration
is separate and not silently activated here. Native-only inspector range cleanup
remains pending after the connected inspector is verified.

**Scalar migration evidence (2026-11-12):** 64 focused test executions and
four production-host cases pass. All 52 pre-migration scalar rows match their new
annotations exactly, including bounds; the source inventory is retained at
`tmp/server-client-verification/workspace-authoring/pre-annotation-scalar-fields.json`.
NWN's scalar hook/table and authored Details assignment scan are removed.
Alternate-profile tests exercise a custom view name, reject shared/gameplay
assignment projection, and cover empty/missing/malformed/oversized reflection
batches. FieldEdit uses the existing ordinary-record native return convention;
an initial value-type declaration failed with STACK_FIELDGET and was corrected.
Production host cases cover item stack size, a creature ability, sound volume and
door state through edit, undo/redo, forced restart recovery and clean checkpoint.
Client/server targets build; installed binaries are not replaced. Evidence:
`tmp/server-client-verification/workspace-annotated-scalar-records/verification-manifest.json`
and `tmp/server-client-verification/workspace-annotated-scalar-host/verification-manifest.json`.
Build logs are `workspace-authoring/build-annotated-scalar-*.log`.
Native-only inspector bound deduplication, canonical text/journal migration,
record reflection/cache, graphical inspection and Windows execution remain open.

<a id="legacy-record-reflectioncache-implementation-contract-2026-11-12"></a>

### Record reflection/cache implementation contract (2026-11-12)

An empty field list expands to every provider return-struct field in declaration
order, then passes existing 1..64-column/type/metadata validation. Explicit subsets
and order remain unchanged; unsupported fields are errors, never silently skipped.
`profile_record_views` remains the explicit metadata validation/refresh boundary,
preserving existing refresh callers and diagnostic tests. Successful refreshes
replace an owned Runtime cache atomically; failed refreshes retain caller output
and prior metadata. `profile_record_sources` lazily initializes that cache and
reads a span of cached declarations, copying only selected exports. Runtime teardown
discards metadata; no static cache or native pointer survives generations.
Cost: one retained bounded metadata vector plus one staged copy during explicit
refresh; captures stop running declaration hooks and full-schema reflection.
Measure hook invocation counts rather than claim a latency speedup. Test repeated
captures, explicit success/failure refresh, GC and Runtime replacement. Inventory
actual production return schemas before removing whole-field name lists; compare
pre/post inventories and keep all explicit subsets intact.

**Record reflection evidence (2026-11-12):** 51 focused test executions pass,
including 38 record declaration/source/subscription checks. Tests prove that two
captures reuse one declaration-hook execution, failed explicit refresh preserves
the previous metadata, successful refresh replaces it, and a new Runtime starts
with a fresh cache. GC and explicit subset ordering remain covered. The observed
NWN inventory has 24 exports, 23 complete and one subset (`creature_spell_rows`),
correcting the supplied historical 25-export estimate. Removed the 23 complete
field-name lists; the entire pre/post inventory (names, schemas, field order and
completeness) is identical. Evidence:
`tmp/server-client-verification/workspace-record-reflection-profile/verification-manifest.json`;
baseline `workspace-authoring/pre-record-reflection-inventory.json`.
Build logs: `workspace-authoring/build-record-reflection.log`,
`build-record-reflection-final.log`, `build-record-reflection-profile.log`.
The first build failed on the inventory test's unqualified JSON type; corrected
before verification. No latency benchmark, graphical check or Windows run is
claimed. Canonical TextRef identities/old-journal replay and native-only inspector
bounds deduplication remain open.

<a id="legacy-canonical-textref-migration-contract-2026-11-12"></a>

### Canonical TextRef migration contract (2026-11-12)

Annotate the current eight propset TextRefs and synthesize canonical names; keep
four explicit profile intrinsics (area/object names, tag/comment). Live captures
accept only current declarations. During durable replay, first resolve the stored
name; only if absent and storage is propset TextRef, resolve stored schema.field.
Then verify storage, object type, real schema/field and serializer membership
exactly as before. A reused alias selecting another field must reject rather than
fall back; retired eligibility or changed native destination rejects atomically.
No intrinsic fallback, profile-specific alias table, journal rewrite or wire
version change. Existing persistent root paths/descendant UUIDs are unchanged.
Cost is one extra bounded name construction/lookup for migrated durable fields,
paid at recovery, with no new live capture work. Test SQLite journal restart with
changed handles/order, exact bytes retained, retarget/retirement rejection and
native checkpoint output. Preserve the existing localized read-selection keys
until their separate read-provider contract is migrated; do not claim annotation
alone removes those remaining profile read dispatchers.

**Canonical text evidence (2026-11-13):** 78 focused checks pass. NWN's eight
propset TextRefs are annotated, declarations use schema.field names, and the
flattened assignment-name table is removed. Four intrinsics remain explicitly
profile-declared. Details publishes propset assignments only for editable fields.
SQLite recovery tests read the unchanged old journal bytes after Runtime/handle
replacement and object reordering, reject retired eligibility and a canonical name
retargeted to another native field, then recover localized text and StrRef values,
checkpoint native JSON and reload. Existing alias-retarget rejection remains
covered. The initial migration fixture attempted to reset a version ledger within
the same generation; it now constructs independent candidate fixture ledgers,
without weakening the production reset guard. Evidence:
`tmp/server-client-verification/workspace-canonical-text-final/verification-manifest.json`.
Build logs: `workspace-authoring/build-canonical-text.log` and
`build-canonical-text-fixture.log`. Old text declaration inventory:
`workspace-authoring/pre-canonical-text-fields.json`.
**Production verification:** client and host targets build, and four host cases
pass for canonical item description plus intrinsic object name/tag/comment. Each
covers capture, commit, undo/redo, forced restart and clean checkpoint. Evidence:
`tmp/server-client-verification/workspace-canonical-text-host/verification-manifest.json`;
build `workspace-authoring/build-canonical-text-host.log`. Together with the 78
focused checks, this is 82 passing test executions. Installed binaries were not
replaced. Existing localized read keys/providers, native-only inspector bounds,
graphical checks and Windows remain open.

<a id="legacy-shared-inspector-bounds-contract--tier-1-2026-11-13"></a>

### Shared inspector bounds contract — Tier 1 (2026-11-13)

Apply one bounded reflected-metadata batch when public Details rows are assembled;
retain eligibility alongside the row so connected Details reuses it instead of
looking up the same fields again. Remove the 22 literal integer ranges from the
shared native Details builders, plus door-state/sound-volume bounds; annotated
fields receive bounds from their FieldDef. Preserve existing unannotated local
creature ranges and multi-field sound placement/area-weather policies; this does
not enable additional server mutations. Input/output remain ordered Details rows
with existing labels, values, widgets and locale behavior. The extra internal row
boolean is static eligibility, not authorization and not a wire change. Missing
schema metadata never grants editing. Existing 128-row metadata limit applies.
ASSUMPTION: current native Details outputs fit the same 128-row bound as connected
Details — verify against native property-tree fixtures. Cost: one metadata batch
per Details result, plus one boolean per internal row; connected projection drops
its redundant lookup. No latency claim. Test changed reflected bounds reach both
native and connected rows, and run native/property and authored-record regressions.

<a id="legacy-compiler-object-array-conversion-contract--tier-1-2026-11-13"></a>

### Compiler object-array conversion contract — Tier 1 (2026-11-13)

The shared inspector fixture exposed an accepted `Door` element failing at runtime
when initializing `array!(object)`. The user requires implicit compiler conversion,
not an explicit `as object` workaround. Reuse CAST emission for subtype elements
in dynamic-array literals and indexed writes; cast a temporary, preserving source
register type and runtime storage validation. Input is a resolved array destination
and typed element expression; output is SETARRAY with the declared object type.
Common same-type elements emit no conversion. Cost per converted element: one
scratch register, MOVE and CAST; no runtime container abstraction or new protocol.
Incompatible subtype destinations remain compiler errors. Verify mixed literals,
call-context and nested literals, indexed writes, preserved subtype locals, rejection
of incompatible arrays, and the cast-free shared inspector fixture. No latency claim.

**Compiler verification (2026-11-13):** two object-array tests, 173 resolver/generic
regressions, 11 authored-record checks and two NWN schema checks pass (188).
Mixed-subtype literals, nested/call-context literals, indexed writes and preserved
source subtype storage execute successfully without explicit casts. Incompatible
array element types now reject during resolution, using the existing compatibility
rules for dynamic/fixed array literals. The native property-tree suite ran all 23
cases: 18 pass and five remain failing, so inspector acceptance stays open.
Evidence: `tmp/server-client-verification/workspace-object-array-validation/verification-manifest.json`
and `workspace-object-array-resolver/` logs; builds
`workspace-authoring/build-object-array-conversion.log` and
`workspace-authoring/build-object-array-validation.log`. CPU/headless only, `-j2`;
no installed binary replacement or GUI/Windows acceptance claim.
