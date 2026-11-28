> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-native-inspector-acceptance-reconciliation--tier-1-2026-11-13"></a>

### Native inspector acceptance reconciliation — Tier 1 (2026-11-13)

Observed failing fixtures construct zero-initialized ItemStats (stack_size=0),
while the authored domain is 1..65535. Use an existing deserialized item fixture
for valid native Details parity; keep explicit invalid-range coverage. Update
boolean counts/ranges to the actual profile declarations and test inline text
before TLK with an explicit TLK-only fallback case. Integer rejection probes must
not compute INT32_MAX+1 for encounter bounds. No production policy changes or
runtime cost: this reconciles acceptance inputs with supported authored data.
Done: all native property-tree cases pass alongside authored-record/schema tests;
zero-valued invalid stacks remain explicitly rejected. Bare object allocation is
not a completed authored blueprint; blueprint initialization/default policy remains
separate from this inspector contract.

**Native inspector verification (2026-11-13):** all 24 native property-tree cases,
11 authored-record cases and two NWN schema cases pass. Valid item cases deserialize
`cloth028.uti`; a separate zero-stack rejection case preserves malformed-input
coverage. Updated expectations cover four Item/eight Placeable boolean controls,
Item and Encounter integer ranges, overflow-safe rejection probes, inline text
precedence and TLK-only fallback. This supersedes the five failed native tests
recorded above without weakening the production validator or changing profile
ranges. Evidence: `tmp/server-client-verification/workspace-native-inspector-acceptance/verification-manifest.json`;
build `workspace-authoring/build-native-inspector-acceptance.log`. Historical
source evidence is retained unchanged. CPU/headless only; graphical and Windows
acceptance remain unverified.

<a id="legacy-localized-read-selector-migration--design-contract-2026-11-13"></a>

### Localized read-selector migration — design contract (2026-11-13)

Observed current contract: `authored_text.smalls::_field` maps native storage and
schema/field pairs to five profile-specific integer keys. `values` then reverses
that mapping with five component-presence queries and a second per-object-type
TextRef dispatch. `authored_text_values` exposes two integer parameters (`field`,
`translation`); the client consumes the server-provided field key without assigning
NWN meaning to it. The text assignment path already has canonical identities.
Intrinsic module name/description remain inspectable despite not being editable.

**Decision:** compile a generation-scoped read-source table from selected-profile
TextRef reflection and explicitly selected intrinsic destinations; use its indices
as opaque read selectors. Keep canonical schema/field identity in each source
entry. Do not use inspector row ordinals, flattened aliases, hashes, bit packing,
or editable-assignment eligibility as read identity. Do not widen edit grants to
make read-only text work. This is a bounded metadata table, not another live object
identity allocator: each request still names the existing ObjectHandle.

Reuse `ObjectLocStringTarget` and existing authored-value staging/validation in
`smalls/native/core_text_values.cpp`; the native reader must resolve existing
propsets only, never `get_propset!` or component creation. A read-source entry
contains intrinsic storage or resolved propset TypeID/field index plus canonical
names; it contains no per-object pointer. Source metadata lives exactly for one
Runtime generation and must be rebuilt/rebound on replacement. Profile code
continues to select which source appears in Details and existing peer record grants
continue to authorize reads. Core code must not know CreatureDescriptor or NWN
field names.

Batch contract: compile up to the existing text declaration count/byte caps into
one owned, deterministically ordered source table; resolve descriptor batches to
indices without mutating the table. Read batches retain the existing 0..16 owner,
selector and translation entries and 16 KiB per-cell limit. Unknown selectors,
wrong owner type, absent/transient components, wrong field type, invalid locale,
stale generation or oversized results reject the entire batch before publication.
Empty authored text and missing translation remain distinct; runtime overrides
remain excluded and StrRefs preserve the full unsigned range.

Compatibility: publish a new versioned profile record export for the new numeric
selector meaning and update the profile-owned workbench binding atomically. Do
not reinterpret the old `authored_text_values` keys under an unchanged export.
Existing record wire frames, canonical authoring descriptors, RNOP journals and
personal undo identities remain unchanged. Initial readiness must publish the
new source metadata before dependent Details/values subscriptions are admitted.
A reconnect binds the new generation; old export requests reject normally.

Implementation sequence:
1. Inventory/compile read sources once using current TypeTable reflection and
   explicit intrinsic profile selections. Reuse existing definition validation;
   preserve output/cache on failure, and enforce exact selected-profile module
   scope rather than a broad name prefix.
2. Expose bounded schema/storage-to-selector lookup and selected-source reads to
   Smalls through existing native binding conventions. Reuse authored-text record
   construction. Add an alternate-profile TextRef field test with no core changes.
3. Replace `_field` and `values`' type/field switches with reflected selectors;
   retain profile presentation groups and labels. Change the record export and
   workbench binding together. Remove superseded imports/constants/providers.
4. Verify intrinsic module reads, all eight current TextRefs, additional reflected
   fields, missing components without creation, invalid selectors/locales, source
   table rebuild, stale subscriptions, inline/TLK semantics, and unchanged
   canonical capture/commit/undo/recovery. Compare every current native/read record
   fixture and run actual-host authoring before closing this migration.

Cost: one metadata entry per exposed text source plus owned canonical names per
Runtime; bootstrap scan/sort scales with selected-profile fields. Reads use indexed
source lookup and copy only selected strings. Existing object/propset lookup still
uses ObjectHandle because the owner is a generation-checked external identity;
source metadata itself uses contiguous indices. No measured speedup is claimed.
Simplification removes the two inverse name switches and repeated presence queries;
reuse the current text staging and record codec rather than add a text wire format.
ASSUMPTION: selected-profile schemas are complete at metadata publication; verify
lazy compilation before caching. Intrinsic read-source selection and generation
publication must be implemented explicitly, not inferred from `[[edit]]`.

<a id="legacy-exact-schema-module-boundary--tier-1-2026-11-13"></a>

### Exact schema-module boundary — Tier 1 (2026-11-13)

Before reusing reflection for read-source synthesis, close the existing prefix
match: `<root>.propsets.extra.Type` currently matches `<root>.propsets.` despite
being outside the declared schema module. Match exactly the selected module plus
its direct struct name; imported/nested modules must not silently contribute edit
fields or derived views. Keep explicit hook declarations unchanged. Add compiled
foreign and nested-module fixtures (loading source alone is insufficient evidence),
then verify both scalar and TextRef declarations exclude them. Cost: one suffix
check per reflected type during metadata synthesis; no new runtime state or hot
object-path work. Done: the test fails before the fix and passes after it, with
assignment/schema and authored-record regressions.

**Schema boundary verification (2026-11-13):** the compiled nested-module fixture
failed before the fix: an extra scalar field, TextRef declaration and derived-view
field leaked through the prefix scan. After exact module matching, 35 focused test
executions pass (overlapping annotation/assignment filters), including authored
records and production schema checks. Imported foreign/nested types are compiled
before assertions, so absence from the result is tested against real TypeTable
entries. Evidence: `tmp/server-client-verification/workspace-schema-scope-final/verification-manifest.json`
and `workspace-schema-scope-before/prepared-annotation-synthesis-0.xml`;
build `workspace-authoring/build-schema-scope-fix.log`. No runtime read-source table
or selector migration is claimed by this boundary fix.

<a id="legacy-read-source-bootstrap-implementation-contract-2026-11-13"></a>

### Read-source bootstrap implementation contract (2026-11-13)

Compile the source table during Runtime profile bootstrap after schema pools and
profile hooks are loaded, before profile init or client readiness. A new optional
`text_read_intrinsics(): array!(int)` profile hook explicitly selects localized
intrinsic storage kinds (object/area/module name and module description); missing
hook selects none. Reflect all scalar TextRef fields in the exact selected propset
module, including non-editable fields, excluding transient/foreign schemas. Sources
are read metadata only; no grant is implied. Sort by storage/schema/field and reject
repeated intrinsic kinds, unknown/plain-string kinds, invalid TextRef layout, count
or owned-byte overflow. Store resolved indices and owned names, no native pointers;
expose an immutable span for the Runtime lifetime. No dynamic refresh or per-object
allocation is introduced. This implements the metadata phase; the versioned record
export and profile/client migration remain separate required steps.

**Read-source bootstrap verification (2026-11-13):** implemented immutable
`Runtime::profile_text_sources()` metadata, compiled before profile init/readiness.
The optional profile `text_read_intrinsics` hook selects only localized intrinsic
storage; reflected scalar TextRefs come from the exact non-transient schema
module. Sources retain canonical schema/field names and resolved indices, not
native object pointers. Duplicate/unsupported/oversized intrinsic lists and bad
hook signatures fail startup. Replacing Runtime rebuilds the table; AST/source
compaction leaves owned metadata intact. No extra edit declarations are emitted.

Forty focused test executions pass (annotation/assignment groups overlap), including
five new source-table cases, production NWN schema and authored-record checks. NWN
has 13 read sources: four explicit intrinsics and nine TextRefs, including read-only
ItemDescriptor.description_id, which remains absent from edit assignments.
Evidence: `tmp/server-client-verification/workspace-text-read-sources-final/verification-manifest.json`;
builds `workspace-authoring/build-text-read-sources.log` and
`workspace-authoring/build-text-read-sources-nwn.log`. Runtime header dependents
outside the focused target have not yet been rebuilt. Native selector lookup/read
APIs and versioned record/client migration remain required; the old profile read
switches are still active until that integration is complete.

<a id="legacy-native-read-selector-transform-contract-2026-11-13"></a>

### Native read-selector transform contract (2026-11-13)

Extend existing `core_text_values` staging, not the mutation subsystem. Lookup takes
matching 0..128 storage/schema/field rows and returns aligned 1-based source-table
indices; zero means a descriptor is not exposed. Invalid shape, storage enum or
identifier length rejects the batch. Matching uses sorted metadata and canonical
names; no object or component is touched. Selected reads take matching 0..16
owners/selectors/languages/genders, reject zero/unknown selectors, mismatched
owner kinds, stale handles, invalid locales and missing/stale TextRefs, and reuse
existing owned AuthoredText output construction. TextRef storage uses Runtime::find_propset_ref and read_struct_value_field,
validating the compiled field type and existing component without creation. The
ObjectText preparation resolver is private mutation machinery and remains private. Native borrows end before output allocations. Existing 16 KiB UTF-8
limits, presence semantics, unsigned StrRefs and runtime-override exclusion stay
unchanged. Cost: binary search per descriptor at lookup; indexed source lookup
plus existing native text reads/copies per selected value. No latency claim.
Selectors are Runtime-local; network generation/export enforcement remains the
required integration step, not an implied property of this native API.

**Native selector verification (2026-11-13):** `core.object.text_read_selectors`
resolves bounded canonical descriptor batches against the compiled source table;
`read_authored_fields` reads selected owners through existing authored-value staging.
Runtime's public no-create propset field APIs are used; mutation preparation helpers
remain private. Three new tests plus extended intrinsic parity coverage verify
read-only TextRefs, authored empty/missing distinction, runtime override exclusion,
owned results after object destruction/GC, stale/wrong owners, missing propsets
without creation, unknown selectors, malformed shapes and 128/16 boundary limits.
All four intrinsic source kinds resolve to the correct native storage.

Twenty-nine checks pass across authored native reads, source metadata, authored
records and NWN schema. Evidence:
`tmp/server-client-verification/workspace-native-text-selectors-final/verification-manifest.json`;
build `workspace-authoring/build-native-text-selectors-fixtures.log`. Earlier
compile failure identified the private preparation API and was corrected without
widening its access. A missing-component fixture now explicitly frees propsets:
ordinary object allocation already installs them. Profile `_field`/`values` switch
removal and versioned record/workbench migration are still required; native APIs
alone do not establish network generation or peer admission guarantees.

<a id="legacy-versioned-reflected-text-provider-integration-2026-11-13"></a>

### Versioned reflected text provider integration (2026-11-13)

Switch both Details and value record exports to `_v2` names together with the
profile-owned workbench bindings. This prevents reuse of the former five numeric
keys. Details resolves one bounded descriptor batch per owner and emits opaque
selectors; value projection forwards selected owners/keys/locales to the native
batch reader. Remove `_field`, the five named constants, component TextRef getter
switches, and unused imports. Preserve presentation labels/groups, scalar metadata,
plain Tag/Comments assignments and canonical text edit descriptors. Missing read
sources for a displayed localized row fail explicitly, not silently fall back.
Existing manifest/world/subscription generations govern network use; native keys
are never persisted. Verify old export names absent, each displayed selector reads
the intended canonical destination, current-language records preserve presence and
TLK data, and workbench declarations resolve new exports. Actual-host authoring,
transport reconnect/generation and client build remain acceptance requirements.

**Reflected provider integration verification (2026-11-13):** production exports
are now `authored_object_details_v2` and `authored_text_values_v2`, with matching
profile-owned workbench bindings. Details emits compiled source selectors from
its canonical storage/schema/field descriptors. The values provider forwards
batches to the native reader. Removed `_field`, the five fixed key constants,
per-type TextRef getter switches, repeated presence queries on value reads and
unused profile imports. Module text stays readable without becoming editable;
scalar/plain text controls and canonical journal descriptors remain unchanged.
Old export names are absent, verified explicitly in the record fixture.

136 checks pass: 67 provider/native/schema/record-reflection checks, 63 workbench
and client-authoring checks, two two-client subscription/reconnect scenarios and
four production-host name/description/Tag/Comments scenarios. Host scenarios
exercise commit, undo/redo, forced termination, compact recovery and native JSON
checkpointing. The client, browser tests and transport tests build with `-j2`.
No installed binaries were replaced and no graphical app was launched.
Evidence manifests under `tmp/server-client-verification/`:
`workspace-reflected-text-providers/verification-manifest.json`,
`workspace-reflected-text-workbench/verification-manifest.json`, and
`workspace-reflected-text-host/verification-manifest.json`.
Build logs: `workspace-authoring/build-reflected-text-providers.log` and
`workspace-authoring/build-reflected-text-client-host.log`.
This closes the read-provider cleanup described above; remaining inventory,
performance measurements and graphical/Windows acceptance are not implied.

<a id="legacy-compiled-inventory-verification-contract-2026-11-13"></a>

### Compiled inventory verification contract (2026-11-13)

Inventory the active NWN TypeTable directly, not source regex counts. Record each
exact-module propset's field count, transient flag and edit annotation count,
FieldDef sizeof/alignment, and total allocated reflected-field rows across unique
StructDefs. Cross-check editable fields against scalar/TextRef assignment batches,
and record declaration count after provider reflection. This is a CPU evidence
fixture with no production data changes. Cost is one linear metadata scan during
the test; no application hot-path work. Record actual layout/counts without using
them as latency evidence or asserting the supplied historical estimates.

**Inventory evidence (2026-11-13):** The compiled NWN profile contains 17
propsets and 364 fields (91 transient), with 60 editable fields: 52 scalar/fixed
array assignments and eight TextRefs. There are 12 text assignments (including
four explicitly profile-declared intrinsics), 13 read sources and 24 record
exports. Linux x86_64 FieldDef is 32 bytes, alignment 8; 1,106 reflected rows
occupy 35,392 bytes excluding allocation overhead. Against the documented prior
24-byte layout, the same row count would add 8,848 bytes; this is layout arithmetic,
not a before/after process-memory measurement. The compiled inventory test passes;
evidence: `tmp/server-client-verification/workspace-compiled-schema-inventory/verification-manifest.json`.
Compatibility decisions are implemented: legacy declaration hooks merge with
reflected fields and reject duplicates; old journal aliases resolve only through
verified recovery descriptors; intrinsics require profile declaration; unsupported
editable arrays/types and transient annotations fail compilation. Runtime-owned
read selectors are exported under v2 record names, not legacy numeric meanings.

<a id="legacy-metadata-timing-verification-contract-2026-11-13"></a>

### Metadata timing verification contract (2026-11-13)

Reuse the CPU server-blueprint benchmark bootstrap and add metadata benchmarks
in a separate source file. Measure scalar/text declaration synthesis and batches
of 1/16 item title record captures, comparing the cached path with explicit
metadata refresh before each identical capture. This comparison isolates repeated
declaration work in the current implementation; it is not a historical binary
speedup. Inputs are installed test game resources and existing cloth028 fixture;
outputs are temporary owned declaration vectors and scoped VM records, discarded
each iteration. Setup/teardown stay outside timing. Fail the benchmark on any API
error. Three repetitions report CPU time; no GUI, user project or network access.
Allocation counts and complete cold-bootstrap timings remain separate unverified
requirements. Cost is test-only CPU time; no production abstraction or cache added.

**Timing evidence (2026-11-13):** Release CPU benchmark on Linux x86_64,
three repetitions, 0.1-second minimum per case, CPU scaling enabled. Median CPU
times: scalar declaration synthesis (52 fields) 8.73 us; text declaration
synthesis (12 fields) 12.30 us. Item-title captures with cached metadata took
5.98 us for one owner and 50.01 us for 16; explicitly refreshing declarations
before the same captures took 107.74 us and 187.35 us respectively. This is a
current-code controlled comparison, not a historical speedup or full-bootstrap
measurement. Providers still execute and allocate. All six cases completed
without errors; raw repetitions/context are in
`tmp/server-client-verification/workspace-compiled-schema-inventory/profile-metadata-benchmark.json`.
The benchmark uses the existing CPU server fixture, no graphics or network.
Build: `workspace-authoring/build-profile-metadata-benchmark-final.log`.
Allocation counts, alternate-profile timing, cold bootstrap and Windows runtime
measurement remain unverified. The supplied <5 us synthesis estimate is not
supported by these measurements.

<a id="legacy-remaining-acceptance-work-2026-11-13"></a>

### Remaining acceptance work (2026-11-13)

- Shared inspector bounds and localized read-provider cleanup are implemented;
  retain existing layout, field identity and editing controls through remaining
  inventory/performance/platform acceptance.
- Shared inspector bounds/native property-tree checks pass (37), and reflected
  read-provider/workbench/host integration passes (136, evidence below). Graphical
  connected-inspector acceptance remains separate from these headless checks.
- Reconcile the checklist below against recorded evidence, then complete native
  inspector and connected authoring acceptance. Partial test passes do not close
  the whole subsystem gate. Retain graphical/platform gaps explicitly.

<a id="legacy-build-sequence-and-acceptance-gates"></a>

### Build sequence and acceptance gates

- [x] Inventory current schemas/fields/assignments/record exports and close the
  compatibility, intrinsic registration and unsupported-type decisions above.
- [x] Implement FieldDef metadata extraction and compiler diagnostics. Test plain
  and bounded edits, int aliases/newtypes, invalid arity/types/ranges/transient
  annotations, generic construction and both TypeTable paths.
- [x] Synthesize scalar/TextRef declarations and toolset details view through
  existing compilers. Prove an alternate non-NWN profile needs no core changes.
- [x] Reflect complete record columns and cache validated metadata. Test explicit
  subsets, declaration ordering, bad providers and generation replacement.
- [x] Annotate every currently supported NWN editable field; remove redundant
  tables/matching loops and reflected record lists without changing layout or
  losing current controls, including tag/comment.
- [x] Migrate canonical TextRef identities with old journal recovery fixtures;
  verify captures, assignments, personal undo/redo and restart recovery.
- [x] Run compiler, server_text_bindings, server_propset_replication,
  server_propset_assignments, server_object_assignments,
  server_authored_text_records and rollnw_client_workbench_text coverage, plus
  actual-host authoring/recovery and CPU native-inspector acceptance (evidence below).
- [ ] Complete graphical connected-inspector acceptance; headless checks do not
  prove pointer/keyboard interaction or rendered layout parity.
- [ ] Verify FieldDef size/alignment, memory delta, bootstrap synthesis and
  repeated record capture on representative profiles; record Linux evidence and
  Windows checks still outstanding. Confirm no stale bindings after reload.

<a id="legacy-consolidated-cpu-acceptance-2026-11-13"></a>

### Consolidated CPU acceptance (2026-11-13)

A fresh `-j2` build of rollnw_test, rollnw_workspace_targets_test and
rollnw_browser_test succeeded. All 402 selected checks passed without skips:
2 implicit object-array conversion, 173 resolver/generic, 24 native property-tree,
14 assignment-schema, 31 primitive assignment, 24 object assignment, 14 text
binding, 11 authored record, 38 record reflection, 5 text read-source, 3 NWN
schema/inventory, 40 workbench and 23 client authoring checks. Evidence:
`tmp/server-client-verification/workspace-annotation-acceptance/verification-manifest.json`;
build log `workspace-authoring/build-annotation-acceptance.log`.
The unchanged production path also retains the six actual-host/two-client cases
in `workspace-reflected-text-host/verification-manifest.json`, including restart
recovery and canonical names/descriptions/Tag/Comments. Those are prior evidence,
not additional tests rerun in this consolidated invocation.

This completes the listed CPU regression gate, including native inspector parity.
It does not close graphical/Windows acceptance, remaining allocation/cold-start
measurements or the full authoring command ledger. No graphical application was
launched and no installed binary or user project was changed.

<a id="legacy-allocation-measurement-contract-2026-11-13"></a>

### Allocation measurement contract (2026-11-13)

Tier 1 test-only evidence. Reuse CheckpointAllocationScope and its Linux 64-bit
linker wrapping in the existing workspace target. Inputs: current NWN profile,
52 scalar/12 text declarations and title captures for 1/16 fixture items. Warm
providers first, then sample each cached/refresh capture ten times with fresh
owned output vectors and per-call VM roots. Stop counting before assertions and
JSON reporting. Record raw allocation-call counts; do not assert platform-specific
counts as correctness limits. Validate instrumentation with an explicit allocation
and fail on any API failure or wrong output batch size. No production behavior,
allocator or protocol changes. Cost is bounded CPU-only test work and temporary
fixture objects, destroyed before return. Counts cover instrumented C++ calls
on the current thread, excluding malloc, custom pools and shared-library internals;
they are not total heap bytes or a cold-bootstrap measurement.

**Allocation evidence (2026-11-13):** Four NWN schema/inventory checks pass,
including the new instrumented allocation fixture. Each of ten samples recorded
62 calls for scalar declarations and 47 for text declarations. Cached title
capture recorded 28 calls for one owner and 194 for 16; explicit declaration
refresh plus capture recorded 2,427 and 2,593. Refresh therefore added 2,399
instrumented calls per batch in this current-code comparison. Capture itself is
not allocation-free. The control allocation was observed; counters stop before
assertions/reporting. Raw samples and the coverage exclusions are in
`tmp/server-client-verification/workspace-metadata-allocations/verification-manifest.json`
and `allocation-calls.json` alongside it. Build log:
`workspace-authoring/build-metadata-allocations.log`. No production code changed.
Cold-bootstrap/alternate-profile timings, Windows execution and graphical
acceptance remain open; these counts do not prove total process-memory savings.

<a id="legacy-cost-and-performance-evidence-requirements"></a>

### Cost and performance evidence requirements

Startup synthesis is a linear scan of eligible schemas/fields plus owned string
construction and sorting; it pays on the Linux/Windows CPU during bootstrap.
FieldDef memory grows across **all** reflected fields, not just editable NWN
ones. Cached record vectors retain metadata per Runtime and copy-out may still
allocate. Scalar/record reads should avoid repeated declaration VM execution;
measure call counts and allocations to establish that result.

The supplied “<5 microseconds,” “zero VM bytecode instructions,” “32-byte FieldDef”
and “one VM execution + 25 reflections saved per batch” are **unverified targets
or hypotheses**, not acceptance evidence. Legacy hook merging may still execute
VM code during bootstrap. Record before/after timings and allocations; no claimed
speedup without measurement. Prefer removal of repeated work over speculative
new caches, masks or generalized annotation systems.

<a id="legacy-tagcomment-inspector-integration--tier-1-contract-2026-11-12"></a>

## Tag/comment inspector integration — Tier 1 contract (2026-11-12)

Expose profile-declared plain text through the existing Details assignment column:
positive authored field keys remain localized; an assignment with zero localized
key selects a plain string. Scalar schema metadata cannot coexist with either.
The profile explicitly labels Tag/Comments rows; the client never recognizes
property names to choose policy. Native-only inspection remains read-only for
these rows, with no direct mutation bypass. Register intrinsic destinations via
the existing profile hook, pending the separate annotation refactor.

Use ordinary inline textarea controls (preserve multiline comments), save on blur
or Ctrl+Enter, cancel draft on Escape. One UI-session gesture, as with integer
edits, captures exact server expectations then submits the existing batch. Verify
object, active tab, field, value and publication on every advance; drop stale
unsent gestures/disconnect, retain ambiguous transmitted intents. No optimistic
native writes. Limits remain 16 KiB UTF-8 per field and existing message caps.
Common case is one field; copies and validation scale with its bytes on UI/server
threads. No latency claim. ASSUMPTION: existing Details row height is retained;
textarea scroll supplies multiline access without changing shell layout.
Done: metadata projection/parity, text draft/keyboard/blur tests, no local writes,
actual capture/submit with stale rejection, client build and profile bootstrap.
GUI/GPU checks remain explicitly unverified under the current CPU-only constraint.

**Verification (2026-11-12):** 103 checks pass: 101 CPU inspector/profile/
authoring checks plus two production-host cases (Tag and Comments). Inspector
fixtures cover blur save, Ctrl+Enter, Escape cancellation, stale publication
rejection and no native mutation bypass. Each production-host case captures and
commits, undoes/redoes under server authority, kills the server before clean
shutdown, recovers the accepted edit on restart, then checks exact native JSON
on clean shutdown while preserving unrelated source fields. The client and
focused test targets build successfully with `-j2`; no installed binary was
replaced. Evidence:
`tmp/server-client-verification/workspace-string-inspector/verification-manifest.json`
and `tmp/server-client-verification/workspace-string-inspector-host/verification-manifest.json`.
Build logs: `workspace-authoring/build-string-inspector.log`,
`build-string-inspector-tests.log` and `build-string-inspector-host.log`.
Graphical inspector acceptance and Windows execution remain unverified.
This completes the focused CPU/server verification, not the full authoring plan.

<a id="legacy-intrinsic-string-client-submission-and-compensation-grants--tier-1-2026-11-12"></a>

## Intrinsic-string client submission and compensation grants — Tier 1 (2026-11-12)

Extend the existing BrowserTextEditor capture/submission path with the plain-string
selector. Inputs are profile declaration name, live owner, captured version and
expected/desired bytes plus the current UI publication. Outputs remain existing
RNWQ/RNWI batches. Validate partition/owner/count and exact expected value; reject
stale publications and unrequested columns. Reuse existing pending/reconciliation
and no-op handling, including clearing to an empty string. No local native writes.
Server compensations derive bounded plain-string grants from the selected history
entry only after existing owner scope checks. Combined text selectors remain <=128.
Cost is selected-string copy/validation on UI and server owner threads, no new
protocol family. ASSUMPTION: one pending gesture per existing connection session.
Done: exact captured versions survive submission, wrong partition/stale publication
reject, existing text/primitive edits remain covered. Profile/UI enablement requires
normal inspector and actual-host verification; it is not claimed by this adapter.

**Verification:** 29 checks pass: 22 client authoring tests and 7 loopback
peer tests. The new wire test captures and commits a tag, retries idempotently,
undoes, then redoes under local-owner policy using grants derived from history
rather than a retained field grant. Mixed text compensation grants are sorted
before native admission. The local-policy test also edits a localized name plus
a tag and verifies denial outside a live area scope. Evidence:
`tmp/server-client-verification/workspace-string-client-submission/verification-manifest.json`
and `tmp/server-client-verification/workspace-string-peer-final/verification-manifest.json`.
Build logs: `workspace-authoring/build-string-client-submission.log` and
`workspace-authoring/build-string-peer-final.log` under the verification root.
No profile/UI controls enabled yet; normal inspector connection remains the next
required step. No GPU or GUI launch was performed.

<a id="legacy-intrinsic-string-durable-history--tier-1-contract-2026-11-12"></a>

## Intrinsic-string durable history — Tier 1 contract (2026-11-12)

Reuse selected operation encoding and existing history mutations for plain-string
effects. RNHS v2 uses the reserved count at byte 76 and appends guards; RNHI v2
adds the string count at byte 24, then selected RNOP and before-version columns.
Entries without strings retain exact v1 bytes. Same owner-thread prepared lifetime,
1 MiB metadata/32 MiB inverse/64 MiB batch bounds and publication contracts apply.
Cost is one guard per selected string and the existing owned selected operation;
no snapshots or new history store. ASSUMPTION: history remains scoped to a live
server lifetime, as documented; this does not restore undo stacks after restart.
Done: independently inspect counts/versions/operation bytes, encode chained undo
rebases against exact prior durable metadata, preserve v1 tests and rejection
atomicity. Inspector/grant connection follows this serialization gate.

**Verification:** 98 CPU/headless checks pass: 31 adapter/intent, 27 personal
history, 16 journal-operation and 24 assignment cases. The added test independently
checks v2 counts, exact RNOP bytes and before/active versions, then verifies chained
undo rebases against the previously encoded metadata. Existing v1 envelope tests
continue to pass. Evidence:
`tmp/server-client-verification/workspace-string-durable-history/verification-manifest.json`.
Build: `workspace-authoring/build-string-durable-history.log` under the verification
root. This supersedes older notes below saying history envelopes reject strings.
Server compensation grants and normal inspector integration remain unfinished.

<a id="legacy-intrinsic-string-journal--tier-1-contract-2026-11-12"></a>

## Intrinsic-string journal — Tier 1 contract (2026-11-12)

Add plain before/after rows to RNOP v2 using existing record-local owner/field
indices, project paths/descendant UUIDs and declared text descriptors. Retain
byte-compatible v1 for records without strings and reject empty v2. Capture and
replay reuse mixed assignment staging, live-handle validation, exact expectations
and serializer identity binding. No new identity allocator or per-widget command.
Bounds stay 16 owners, 128 combined text slots, 16 KiB/value, 1 MiB/side and
4 MiB/record; invalid UTF-8, mixed storage, no-ops, duplicate rows or changed
profile declarations reject atomically. Linux owner-thread cost is selected bytes
plus bounded owner/descriptor lookup; no timing claim. ASSUMPTION: tag/comment
edits are sparse interactive batches, not per-frame updates. Done: temp SQLite
journal recovery after service restart with reordered objects and new handles,
correct tag lookup/comment bytes, native JSON round trip and invalid-wire tests.
Checkpoint overlay uses the same selected field staging and exact source metrics:
validate native expected/desired values at the chosen publication cut, stage only
object.tag/comment members, publish with the existing token. Preserve unrelated
JSON and extension keys. Shared native serializer locations were inspected in
`serialization/component_propset_json.cpp`. Done additionally requires precise
reservation accounting, failure preserving an earlier prepared token, and equal
live-update/recovery-overlay documents. Durable undo envelopes and production UI
remain gated until they carry the partition.

**Verification:** 132 CPU/headless checks pass: 97 journal/assignment/adapter/
history checks and 35 checkpoint checks. New tests exercise temporary SQLite
commit and recovery under new handles/reordered descendants, tag-index updates,
comment bytes, repeated-replay rejection, native JSON reload, v2 truncation at
every byte, malformed storage/value rejection, and live/recovery checkpoint
agreement while preserving extensions. Exact checkpoint reservation and failed
preparation preserving a prior token are checked. Evidence:
`tmp/server-client-verification/workspace-string-journal/verification-manifest.json`
and `tmp/server-client-verification/workspace-string-checkpoints/verification-manifest.json`.
Builds: `workspace-authoring/build-string-journal-final.log` and
`workspace-authoring/build-string-checkpoints.log` under the same verification root.
An initial compile failure from a misplaced checkpoint guard was corrected before
verification. Existing history envelopes still explicitly reject plain-string
edits; inspector/grants are not enabled. No GUI or latency result is claimed.

<a id="legacy-intrinsic-string-transport--tier-1-contract-2026-11-12"></a>

## Intrinsic-string transport — Tier 1 contract (2026-11-12)

Extend existing RNWI/RNWQ/RNWC batches with version 2 only when plain-string
rows/selectors occur. Existing empty/primitive/localized requests keep byte-exact
version 1 receipt identities. Inputs are profile field IDs or declaration names,
ObjectHandles, versions and owned expected/desired UTF-8; outputs are bounded
owned frames or assignments. Limits remain 128 combined text slots, 16 owners,
16 KiB per value, 1 MiB per side and 64 KiB peer frames. Reject invalid UTF-8,
NUL, duplicate or mixed-storage slots, unsupported versions, noncanonical v2,
truncation and changed capture baselines without publishing partial outputs.
ASSUMPTION: interactive edits usually select one field; actual frequency is not
measured. On the Linux CPU owner thread, validation/encoding costs selected bytes
plus bounded duplicate checks; no latency claim. Reuse existing staging and
receipt hashing; do not add another message family or persistent schema table.
Done: version 2 round trips, unchanged v1 golden hashes, atomic rejection and
capture selector tests. Durable journal and UI enablement remain separate gates.

**Verification:** 95 CPU/headless checks pass (30 intent/history-adapter,
24 assignments, 27 personal history, 14 operations). Existing v1 golden receipt
hashes remain unchanged. New checks cover v2 mixed plain-string round trips,
identity changes, truncation at every byte, UTF-8/NUL/size/duplicate/storage
rejection, v2 capture selectors and exact unchanged baselines. Build:
`tmp/server-client-verification/workspace-authoring/build-string-transport.log`.
Evidence: `tmp/server-client-verification/workspace-string-transport/verification-manifest.json`.
No production profile declarations or UI controls were enabled. Remaining: stable
journal/replay/checkpoint storage, durable history metadata, grants and inspector.

<a id="legacy-personal-intrinsic-string-history--tier-1-contract-2026-11-12"></a>

## Personal intrinsic-string history — Tier 1 contract (2026-11-12)

Extend existing history partitions to retain plain-string effects, guards and
sorted field indices. Same stream/request/selection contracts, retention limits
and exact-field compensation apply. Include string capacities in history budgets
and string owners in lifecycle tracking. A disjoint field stays independent;
intervening writes to the selected field conflict even if bytes happen to match.
Same-stream undo chains rebase only matching restored slots through the existing
merge, including string slots. All native and ledger changes still publish once.
Cost: two vector headers per entry and selected string bytes/indices/guards, plus
existing linear matching passes; no new history manager or snapshots. Done: two
streams edit different plain fields and undo independently, same-field conflicts
preserve state, chained undo/redo rebases correctly, no-op/retention metadata stays
consistent. Durable history serialization remains closed until its format carries
the new partition; no production UI enablement is claimed by this step.

**Verification:** 92 CPU/headless checks pass: 27 personal-history, 24
assignment, 27 durable-adapter/intent and 14 operation checks. New coverage proves
independent tag/comment undo across streams, foreign same-field writes including
ABA rejection, and unpublished/chained string guard rebasing. Build:
`tmp/server-client-verification/workspace-authoring/build-string-history.log`.
Evidence: `tmp/server-client-verification/workspace-string-history/verification-manifest.json`.
The existing partition merge, capacity accounting and prepared publication are
reused; no second history mechanism was added. Durable history explicitly rejects
string effects rather than omitting them. No GUI or tag/comment inspector editing
is claimed; wire/journal/checkpoint and UI integration remain unfinished.

<a id="legacy-versioned-intrinsic-string-assignments--tier-1-contract-2026-11-12"></a>

## Versioned intrinsic-string assignments — Tier 1 contract (2026-11-12)

Extend the existing ObjectAssignmentBatch/effects with owned plain-string rows
(target field ID/full handle, expected/desired UTF-8, exact slot version). Keep
plain strings separate from localized translations. The existing grant/version
key uses UINT32_MAX-1 only as an internal plain-slot discriminator; plain value
rows carry TextFieldTarget without a translation. Validate the declared storage
kind before granting/resolving a selector. Reuse the same TextVersions table.

Capture partitions bounded selectors once, preserves order within each value
partition and publishes only complete output. Admission checks exact grants,
versions, 128 combined text slots/16 owners, 16 KiB strings and shared 1 MiB side
budgets; mixed native staging already handles atomic publication and tag index
updates. No-op strings do not advance versions. Forward/reverse effects retain
exact fields and guards. Different fields do not invalidate one another.
Cost: one additional vector header in batches/effects and work proportional to
selected string bytes; existing counter lookup/merge and tag-index costs remain.
Cold version seed validation partitions targets by kind before native capture.
No new counter table, identity allocator or bespoke tag command.

Done: granted capture/edit, disjoint-field reversal, stale/ABA guards, no-ops,
malformed values and seed checks. Until history and journal codecs include this
partition, their boundaries explicitly reject it instead of silently dropping
rows. This is a temporary closed boundary, not completion of plain-string editing.
Production declarations and inspector controls remain gated on durable support.

Verification: 89 headless checks pass: 24 object assignments, 24 history,
27 intent/history adapters and 14 stable operations. New cases cover mixed
primitive/localized/plain capture and publication, no-op version behavior, exact
forward/reverse string effects, disjoint comment preservation when reversing a
tag edit, stale-version rejection after returning to an earlier value, and cold
version seeding for both plain fields. Bad UTF-8/NUL/size/version/field kinds,
duplicate rows and missing grants reject without native or counter mutation.
Intent and journal tests assert unsupported plain rows are rejected with prior
output preserved, not silently omitted. Existing history routes explicitly reject
plain rows until that partition is integrated. Evidence:
`tmp/server-client-verification/workspace-versioned-strings/`. The focused target
builds at `-j2`; an initial test-helper typo was corrected before the passing run.
This proves low-level versioned reversal, not completed personal undo, durable
plain-string replay or inspector editing. Those remain the next required work.

<a id="legacy-declared-plain-string-destinations--tier-1-contract-2026-11-12"></a>

## Declared plain-string destinations — Tier 1 contract (2026-11-12)

Reuse TextAssignmentDefinition/TextBindings and their sorted field IDs for both
localized and intrinsic text. Rename the storage enum ObjectTextStorage to state
its expanded meaning; preserve numeric values 0..5 and add tag/comment as 6/7.
This is a mechanical C++ name change across existing call sites, not a wire
version change or permission grant. Core profile constants expose those generic
native destinations; schema/member strings remain forbidden for direct storage.

Batch transform: <=4096 declarations, existing 1 MiB metadata cap -> compiled
bindings; <=128 field IDs/16 live full handles -> ObjectStringTargets. Output is
atomic and input ordered, with repeated reads permitted. Reject mismatched target
kind, bad IDs/owners, stale Runtime, and duplicate native destinations. Localized
resolution must reject intrinsic fields before constructing a localized target.
Cost: existing cold compilation plus linear bounded native resolution, no new
binding table or metadata column. No profile/NWN names in protocol logic.
Done: selected alternate profile declares both kinds; both resolve correctly;
cross-kind, duplicate, stale and capacity cases preserve outputs. Production
NWN declarations and wire decoding remain unchanged until capture/edit/history
and journal support exist, so this cannot enable unjournaled remote writes.

Verification: 130 headless checks pass: 14 text-binding tests, 60 native
field/text edits, 21 server assignments, 24 history, 2 NWN schema and 9 authored
records. A selected non-NWN profile declares localized names, tag and comment
with arbitrary field names, resolves each kind, and rejects cross-kind resolution
without replacing outputs. Tests cover duplicate native destinations, invalid
direct metadata, stale owners/Runtime, output capacity, 128 selections and 16
owners. Existing production declarations remain unchanged. Evidence:
`tmp/server-client-verification/workspace-string-bindings/`. Both the focused
test target and client build at `-j2`; the interrupted build was resumed only
after its process handle disappeared. No GUI/GPU launch or installation.
Plain-string capture/intent/effects/history/recovery and UI enablement remain
required; metadata declarations alone grant no remote edit permission.

<a id="legacy-mixed-intrinsic-string-commits--tier-1-contract-2026-11-12"></a>

## Mixed intrinsic-string commits — Tier 1 contract (2026-11-12)

Extend the existing PreparedObjectFields batch to include native tag/comment
assignments alongside primitive, localized and StrRef partitions. Up to 128
combined text selectors and 16 owners across all partitions; existing primitive
limits remain. Charge intrinsic before/after strings to the shared text budgets.
Prepare every partition before returning a ready token; publish only after all
receiver/generation checks pass. Preserve exact changed intrinsic effects for
subsequent server versions/history, with no effects for no-ops.

Common case retains current controls with an empty intrinsic partition. Cost is
one empty token and vector in that case; selected intrinsic data is staged once,
with the already documented tag-index-copy cost when tags change. Do not add a
second independent server commit or enable unjournaled writes. Simplification:
extend existing mixed ownership/publication rather than orchestrating fallible
publication after a durable commit. Done: a mixed batch updates all partitions;
a late primitive/text failure changes none and preserves prior prepared output;
combined owner limits and no-op effects are tested. Server wire integration and
UI enablement remain required after this native composition boundary.

Verification: 105 headless checks pass (60 native field/text, 21 server
assignment, 24 history cases). New mixed tests prove exact intrinsic effects,
no-op filtering, staged mixed name/numeric/tag/comment publication, moves and
once-only consumption, late primitive and intrinsic stale-value rejection with
correct failure classification, and the shared 16-owner limit. Existing server
calls pass an empty intrinsic partition; plain text wire editing remains disabled.

The duplicate-tag test exposed an existing ObjectManager::get_by_tag boundary
bug: after advancing nth times, it could return the next tag's object. The final
key check now rejects that result; a deterministic two-tag regression passes.
Initial mixed fixtures lacked their native test propset; corrected before this
complete run. Evidence: `tmp/server-client-verification/workspace-mixed-intrinsic-final/`.
Focused target builds at `-j2`; no GUI/GPU or Windows validation. Next required
work remains named string bindings and durable capture/intent/history/replay,
then inspector integration. This native milestone does not claim those complete.

<a id="legacy-plain-intrinsic-text--tier-2-implementation-contract-2026-11-12"></a>

## Plain intrinsic text — Tier 2 implementation contract (2026-11-12)

Observed: ObjectBase.tag is InternedString, comment is String; ObjectManager also
owns a btree_multimap from interned tags to live handles. Writing tag alone leaves
get_by_tag stale. Existing localized-text storage cannot represent these slots;
ordinary strings must not be wrapped in LocString or translation IDs.

Native batch contract: at most 128 unique (ObjectHandle, intrinsic slot) rows,
16 owners, 16 KiB strict UTF-8/no-NUL per side and 1 MiB combined owned values.
Slots are tag and comment. Capture owns exact strings; prepare validates all
expected strings and handles, stages replacements and a replacement tag index
only if tags change; publication consumes once, swaps comments/tag index and
assigns interned tags without allocation. Runtime service generation and the
exclusive owner-thread prepare/publish interval protect borrowed destinations.
No scripts, object lifecycle, GC/service changes or other index writers may
interleave. Failure preserves authored values, index and prior prepared output;
failed preparation may retain interned strings until normal service teardown.

Linux cost: linear selected-byte validation/copy; a tag-changing batch copies the
existing tag index once, O(index rows) time/memory. Comment-only edits do not copy
it. This is an explicit cold authoring cost, not a gameplay tick path or a measured
performance claim. A more elaborate index transaction is deferred until measured
cost warrants it. Batch traversal is indexed; native borrows exist only for the
exclusive commit interval because publication must be allocation-free.

Required following integration: profile-declared intrinsic string bindings;
versioned plain-string value rows in capture/intent/effects/history/replay;
checkpoint preservation of object.tag/comment; existing inspector text controls.
Do not enable controls until the whole durable path is tested. Tags/comments
share this slot contract; propset strings/resrefs additionally need VM ownership
staging and are not silently admitted by this native implementation.
Done for native boundary: batch capture, index consistency including duplicate
tags, atomic late failure, invalid UTF-8/size/owners, discard/move/once-only
publication tests. Full user-facing feature additionally requires exact-field
conflict/undo and actual-host crash recovery tests. Full plan remains active.

Native-boundary verification: 56 headless primitive/text tests pass, including
four new intrinsic-string cases. Tests prove exact capture, staged mixed tag/
comment publication, duplicate-tag lookup preservation, reversal, empty-tag
removal, once-only moves, late stale-value rejection preserving a ready batch,
invalid UTF-8/NUL/length/slot/owner/generation rejection, 16-owner and aggregate
1 MiB limits, and inert discard. Evidence:
`tmp/server-client-verification/workspace-intrinsic-strings/`; focused test target
builds at `-j2`. No controls or wire admission are enabled yet. Next integration
must compose this prepared token with existing primitive/localized publication
before durable acceptance, then add plain-string slot versions/effects/recovery
and inspector editing. No tag-index latency or GUI/GPU performance is claimed.

<a id="legacy-encounter-spawn-counts--tier-1-contract-2026-11-12"></a>

## Encounter spawn counts — Tier 1 contract (2026-11-12)

Observed input: native EncounterState stores signed 32-bit creatures_max,
creatures_recommended, respawns and reset_time. The native pause_test_enc fixture
contains 2/2/-1/600 respectively. Output: the same Details rows become integer
controls with existing server batch capture, autosave, field history and recovery.
ASSUMPTION: counts/time accept nonnegative signed integers and respawns additionally
accepts -1 (unlimited), as in the fixture; affects profile admission bounds. Do not
invent a smaller upper cap or a relationship between recommended and maximum.
Declare bounds 0..2147483647 (respawns -1..2147483647) in the profile and reject
outside them. Keep native serialization and all other fields unchanged.
Common case is one integer edit; protocol, output ownership and transient buffers
are the existing bounded batch path. Cost: four additional schema rows and existing
per-edit capture/commit costs; no performance claim. Simplification: reuse integer
widgets, edit protocol and history; no bespoke encounter operation. Done: metadata
shows exact ranges; actual host accepts maximum and unlimited sentinel, rejects
below minimum, preserves other fields and survives undo/redo/restart. GUI remains
unverified. This changes authored settings, not encounter simulation policy.

Verification: 27 focused headless checks pass: 2 schema, 9 authored records,
12 received inspector UI events and 4 actual-host count edit/recovery cases.
Each count reaches INT32_MAX through the real server and rejects below-minimum
input; respawns starts at -1 and Undo restores that sentinel. Redo, forced
termination, compact recovery and restart preserve the accepted value and other
source fields. Client and focused test targets build at `-j2`. Evidence:
`tmp/server-client-verification/workspace-encounter-counts/` and
`workspace-encounter-counts-host/`. Graphical and Windows checks remain open;
spawn-list membership and spatial editing are not implemented by this change.

<a id="legacy-encounter-inspector-flags--tier-1-contract-2026-11-12"></a>

## Encounter inspector flags — Tier 1 contract (2026-11-12)

Frame/data: existing EncounterState.active/player_only/reset are native integer
flags displayed by normal boolean Details controls; installed fixture
boundelementallo.ute supplies representative data, converted to native JSON for
server tests. Enable these existing controls for direct CAF objects and standalone
roots. Accept only 0/1; stale publications, invalid values and inaccessible owners
remain rejected by existing admission. Schema is stable; user clicks are volatile.
Transform: profile assignment declarations -> existing Details metadata -> exact
slot capture -> generic batch commit -> durable history and refreshed view.
Cost on Linux client/server: three schema declarations; one existing integer batch
per gesture. No new allocations, wire types or native mutation routes are added
by this change. Simplification: reuse all existing control, batching, persistence
and recovery machinery. Spawn-list and spatial edits are separate remaining work.
Done: schema/Details tests prove bindings and bounds; actual-host tests cover all
three flags, invalid value 2, undo/redo, preserved source and forced restart.
No GUI/GPU launch; graphical and Windows validation remain unverified.

Verification: 14 focused Linux headless checks pass (2 profile schema, 9
Details/visual records, 3 actual-host encounter edit/recovery cases). Each flag
is captured and edited through the server, rejects 2, supports undo/redo and
survives forced termination and restart while preserving other source fields.
All three received Details bindings are asserted against the existing inspector
rows. Client and focused test targets build successfully at `-j2`. Evidence:
`tmp/server-client-verification/workspace-encounter-controls/` and
`workspace-encounter-host/`. No new protocol, widget or native write route.
Graphical checks and encounter spawn-list editing remain open.

<a id="legacy-door-state-editing-with-resolved-poses--tier-2-contract-2026-11-12"></a>

## Door-state editing with resolved poses — Tier 2 contract (2026-11-12)

Input: existing DoorState.open_state integer (0 Closed, 1 Open 1, 2 Open 2),
its normal cycle control and an exact captured propset slot. Output: durable
server edit/history plus a refreshed view holding the corresponding authored
pose. Existing areas read cached native visuals; the door profile currently
never sets the authored hold pose. Enabling just the edit would save correctly
while displaying the wrong state.

Batch display contract: optional selected-profile project_object_animations takes
<=4096 distinct live ObjectHandles and returns one bounded animation name per
owner. Output is owned Resref values in input order; malformed types/counts/names,
invalid owners or capacity mismatch preserve the whole prior output. Without a
hook, retain existing native hold names. Native handles are required to resolve
live profile data; traversal and output use contiguous indexed arrays. The NWN
profile resolves door states to closed/opened1/opened2 and preserves other native
holds. Invalid door states fail projection visibly. This mapping stays entirely
in profile scripts. Area snapshots and standalone visual records use the same
pure resolver; neither mutates authored state or cached visuals. Existing wire
hold_animation fields remain unchanged. The renderer honors supplied holds for
static objects, preserving existing placeable-specific presentation behavior.

UI contract: existing cycle control and publication checks enqueue the generic
integer assignment, with server bounds 0..2; no optimistic native mutation.
Reuse optional scalar_editor metadata. Cost: one additional bounded profile
projection per area capture and one Resref per member; standalone projection
reuses already acquired visual states. No new edit messages, journal format or
stateful cache. Posed static area objects use a temporary scene during assembly,
then move the sampled instance into the area through the existing transfer; this
adds per-object temporary allocation only where a hold is supplied. No performance
claim; full area recapture remains until sparse
deltas are implemented. Common case is one changed door through existing batch
capture/edit/history. Done: UI cycles all states and rejects stale actions;
profile/area/object projections agree; renderer receives the hold; actual host
edit, bounds rejection, undo/redo and restart preserve state. CPU verification
only; GUI/GPU/platform and latency evidence remain open.

Verification: 51 focused headless checks pass: 2 profile schema, 9 authored
records, 12 received inspector events, 2 CPU scene tests, 19 workspace views,
1 actual-host door edit/recovery and 6 authoring-peer tests. The door host case
verifies accepted state 2, rejected state 3, undo/redo, forced termination and
restart recovery. CPU scene sampling verifies the selected opened2 clip produces
the expected authored transform after area composition. Client and test targets
build at `-j2`. Evidence: `tmp/server-client-verification/workspace-door-complete/`
and `workspace-door-host/`. During verification, a duplicate script import and
an unsupported nested field access were corrected; the scene fixture was fixed
to supply a matching skeleton root and invoke the normal frame sampling step.
No GUI/GPU or Windows validation was run. Full same-root recapture remains.

<a id="legacy-preserve-specialized-received-controls--tier-1-contract-2026-11-12"></a>

## Preserve specialized received controls — Tier 1 contract (2026-11-12)

Observed regression: remote Sound Volume was projected as a generic integer
control although the normal inspector uses its existing 0..10 slider and the
profile stores 0..127. Preserve the existing conversion and drag/commit behavior.
Add an optional scalar_editor metadata column to existing Details records, using
existing editor identifiers (boolean, integer, sound-volume); no mutation wire
change. Validate kind and compatible bounds before publishing. Older records
retain their existing generic integer/boolean behavior.

Input is one bounded integer field, active UI publication and slider change;
output is one queued exact-before/after propset capture/edit on release or blur.
Keep drag values local until commit. Publication, tab, owner, schema and member
must still match; stale, invalid or cancelled drags are dropped. Native mutation
routes remain unavailable for received rows. Cost: one metadata integer per row
and publication/schema/member on the existing pending drag, no extra round trips.
Common case is one slider gesture. Reuse the local slider, conversion functions,
pending drag and generic integer batch path; no new widget or server operation.
Done: CPU UI events prove rendering, conversion, commit, stale rejection and no
native writes; metadata tests reject invalid hints atomically. GUI remains open.

Verification: client and relevant test targets build successfully at `-j2`.
All 60 focused CPU checks pass (39 workbench metadata, 8 authored records,
11 received inspector UI-event tests, and 2 existing native slider tests).
The new UI case proves an actual range input is rendered, changes coalesce to
one queued server integer assignment, old publications and changed field bindings
cannot commit, fractional/out-of-range slider values are rejected, Escape drops
the gesture, and local mutation/undo state remains untouched. Alternate-profile
metadata rejects unsupported editor identifiers and mismatched volume bounds
without replacing the prior presentation. Evidence:
`tmp/server-client-verification/workspace-slider-verified/`. An initial test
fixture offset error was corrected before this complete passing run. GUI/GPU and
Windows checks remain unverified. No plain string/resref editing is claimed.

Plain string/resref editing remains a required later integration: current
PropsetSnapshot/AssignmentValues support integer/real/boolean only. Adding owned
strings must cover VM heap ownership, atomic preparation, wire validation,
compensation and durable replay before controls are enabled. It cannot be added
by treating ordinary strings as localized text or exposing an unjournaled write.
