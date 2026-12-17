# Server-owned class authoring

> **Closed 2026-12-16.** Connected level and lifecycle edits, spell cleanup, restart and two-client history passed after the storage cutover. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Tier 2. In progress, updated 2026-11-20. Parent: [current plan](../server-client-plan.md).
Level-only controls are implemented with connected, history and recovery evidence
below. Class add/replacement/removal and spellbook effects remain in scope; see
[the lifecycle design boundary](#class-lifecycle-design-boundary-2026-11-20).
Earlier design observations below describe the starting state, not current status.

## Observed input and current boundary

- `nwn1/propsets.smalls` stores `CreatureLevels.classes` and `class_levels` as
  two fixed arrays of eight integers. Empty slots are (-1, 0).
- `nwn1/creature.smalls:474` validates candidate class-slot batches: available
  class IDs, profile level bounds, no repeated class, consistent empty slots.
  `can_set_class_levels` validates up to eight distinct slots against the current
  class IDs and profile bounds. These are profile rules, not wire rules.
- Local `validate_creature_classes` checks expected values, requires +/-1 for
  level gestures, and validates forward/inverse candidates. Class replacement
  captures related spellbook effects; level assignment itself only writes levels.
- `BrowserClasses` requests named inspections. `build_readonly_class_presentations`
  copies group/label/value strings and deliberately does not recover numeric slot,
  level, bounds or field identity from those strings.
- Primitive assignment admission has schema/type/domain checks. The new selected-
  profile validation hook covers dynamic arrays, not scalar/fixed-array candidates.
- Primitive change extraction excludes unchanged values from effects. Therefore
  sending an unchanged class ID beside a level edit may guard initial admission,
  but does not by itself retain that dependency for later undo/redo.

ASSUMPTION: a usual Classes +/- gesture changes one existing occupied slot. This
bounds the first UI case; validation and history must still operate on batches.
The eight-slot limit belongs to this profile. Do not put it in generic codecs or
assume another RPG has classes. Rates and corpus distribution are not measured.

## Chosen direction and cost

Reuse existing server records/propset schema identity, typed primitive assignment
columns, durable operations and personal history. Add no class wire opcode and do
not parse translated display strings. Profile declarations must identify the
editable value and any rule-dependent source fields. Client layout remains the
existing Classes section; it consumes numeric data and labels from the server.

On Linux/Windows CPU owner threads, candidate validation is bounded by existing
assignment owner/field/element caps. Record capture adds only the numeric values
and binding metadata needed by displayed rows. Runtime metadata is stable for a
service generation; values and revisions change per accepted edit. No measured
latency claim is made. Baseline and changed-array limits remain unchanged.

Simplification: use existing fixed-array storage and wire columns; do not implement
a second class state replica, special class undo engine, or client-side rule-table
validation. Do not extend dynamic whole-array replacement to fixed arrays merely
to avoid correctly modeling dependent reads.

## Contracts that must be finished before enabling controls

| Transform | Input -> output | Lifetime / error policy |
| --- | --- | --- |
| Profile projection | Owner batch -> numeric assigned rows with display label, actual slot, level, bounds, schema/field/element identity and required dependency targets | Owned existing record pages; reject incomplete/invalid declarations, never infer identity from row order |
| Capture | Selected values and dependent fields -> exact values/revisions under current scope grants | Owned captured batch; reject stale, oversized or unauthorized targets before publication |
| Candidate validation | Current authoritative fields plus typed desired rows -> profile acceptance/diagnostic | Owner thread before native preparation; no mutable VM execution while prepared native token exists |
| Commit | Changed fields plus read dependencies -> durable effects and guarded history | Atomic existing journal transaction; no success before durability |
| Compensation | Stored inverse plus retained dependency guards -> same admission path | Reject changed class-slot meaning; unrelated objects/fields remain independent |
| UI update | Successful commit -> existing root/workbench invalidation and reacquisition | Retain active owner/section; stale publication cannot submit a click |

Unresolved contract: represent unchanged read dependencies without treating them
as writes, retain them in personal history, and define when a later inverse can
revalidate/rebase them. Merely validating the new level against whichever class
happens to occupy the slot is insufficient. Compare existing history version
rebasing and mixed-field guards before adding a record. Any required wire/journal
version change needs explicit old-version behavior and replay tests.

## Implementation map and sequence

1. Inspect `propset_assignments`, `object_history`, `workspace_operations` and
   `workspace_history` guard retention with a two-stream class-slot example.
   Finalize the dependency contract here, including storage/recovery cost and
   failure policy, before introducing an API.
2. Extend selected-profile primitive candidate validation using existing runtime
   field bindings/typed snapshots. Keep NWN class/level checks in its profile.
3. Project numeric class edit metadata through existing record declarations and
   installed toolset bindings; update `browser_classes`, class presentation and
   the existing +/- gesture to queue server assignments. Preserve display-only
   operation for unavailable metadata and unsupported profiles.
4. Migrate `object.creature.adjust_class_level` through the same received route.
5. Design class add/replacement/removal together with exact spellbook effects;
   do not enable them by directly assigning class IDs.

## Done criteria

- Existing +/- control and console edit an occupied slot through a real server,
  without client native objects, local rule tables or a new editor UI.
- Invalid/empty slots, bounds violations, stale publication and missing grants
  reject without mutation. A second profile proves generic field identity.
- Another peer replacing the slot class makes delayed level edits and inappropriate
  undo/redo reject. Disjoint edits in the same CAF remain independent.
- Commit/undo/redo refresh numeric and displayed values while retaining selection;
  crash replay uses path/UUID identities and preserves unrelated JSON.
- Class lifecycle operations retain exact spellbook effects and compensation.
- CPU/GNS acceptance precedes rendered/platform checks; current no-GPU restriction
  remains in force. No completion claim until both applicable gates are evidenced.

## Dependency decision and implementation contract (2026-11-19)

Inspection of `PropsetAssignmentChanges::prepare` confirms every supplied version
is checked but unchanged elements are omitted from effects. `stage_rebases` and
compensation retain only recorded effect slots. `PropsetAssignmentEffect` requires
`after_version == before_version + 1`. Do not reinterpret these write effects as
reads or increment class-ID revisions when only levels changed.

Chosen representation: an explicit primitive read-dependency batch beside changed
assignments. Reuse `PropsetBaselineField`, primitive columns and element/version
cuts for layout; each dependency carries one expected value, not duplicated
before/after values. No new profile-specific type or class enum is introduced.
Use a dedicated named struct rather than overloading dynamic-array replacement or
an implicit equality convention. The field identity remains owner/schema/field/
element. One occupied class-level gesture carries one changed level and one
unchanged class-ID dependency.

- Admission resolves both partitions against the same compiled Runtime generation
  and peer scope. Dependencies require granted read access; no dependency grants
  write access. Reject duplicates, overlap with writes, invalid fields/elements,
  mismatched primitive column cuts, nonfinite floats, invalid bools and stale
  values/revisions. Existing owner/element/byte caps count the combined partitions.
- Native preparation validates expected dependency values before preparing writes.
  After validation, both publication and durable acceptance stay in the existing
  synchronous owner-thread interval. No script execution or GC occurs while a
  prepared native token is live. Dependencies generate no dirty events, version
  increments or serialized source-file assignments.
- History retains dependencies with the write entry, using persistent document/
  child UUID and canonical schema/field names for recovery. The journal records
  them as guarded metadata, separate from actual forward/inverse source patches.
  Initial-only guards are insufficient.
- Compensation validates the retained dependency value and current guarded
  revision before preparing inverse writes. If another stream changed the class
  identity, reject even if the numeric level would be legal for the replacement.
  Changing a dependency away and back still invalidates the guard unless explicit
  same-stream undo rebasing proves the exact prior dependency state was restored.
- Same-stream history rebasing must consider dependency targets as well as written
  targets. Rebase only after successful compensation restores exact expected
  value bits; never rebase another stream's entries or on value equality alone.
- Guard-only requests are read checks, not durable edits: do not create history,
  mark documents dirty or broadcast mutations. Their request outcome semantics
  must match existing accepted no-op behavior.
- Old wire/journal versions decode to an empty dependency list. Versions that can
  contain dependencies must reject truncation/unknown layouts, not silently ignore
  this partition. Actual numeric version bumps are assigned against the then-current
  codecs during implementation, not guessed in this document.

### Bounded transform and lifetime

| Boundary | Flat data / ownership | Failure / publication |
| --- | --- | --- |
| Client capture | Existing selected field targets plus dependency targets; one owner for common +/- gesture | Full bounded capture or reject; no native replica |
| Candidate packet | Write columns + expected dependency columns + revisions, <= existing aggregate limits | Correlated request; invalid/overlapping cuts reject |
| Prepare | Resolved binding indices and owned expected dependency values; scoped owner-thread plan | Validate all reads and writes before durable mutation |
| Durable history | Canonical field names + path/UUID + expected values/revisions in entry-owned flat buffers | Atomic journal/history publication; failures retain prior state |
| Replay | Persistent identity -> current live handles and schema indices | Missing/schema-changed targets reject recovery loudly |
| Undo/redo | Entry dependency rows + inverse write rows | No partial mutation; unrelated fields remain independent |

The common primitive dependency costs one target/cut/version row and one primitive
value per dependent element, plus persistent names/identity in durable history.
Reuse existing bounded text/name accounting rather than invent a separate unbounded
metadata path. Access is linear over batch rows, with existing binding and object
resolution at admission; retained history uses sorted target indices for matching.
ObjectHandles are necessary at the network/runtime boundary, not a new heap graph.
No latency measurement exists yet; measure the existing history benchmarks with
zero, one and maximum admitted dependencies before making a performance claim.

### Concrete changes and verification order

1. `propset_assignments.hpp/.cpp`: explicit primitive dependency layout, validation
   and capture using existing field bindings/version tables. Unit tests for exact
   integer/bool/float-bit semantics, duplicate/overlap and budget rejection.
2. `object_assignments.hpp/.cpp`, `object_history.hpp/.cpp`: retain dependencies,
   validate on compensation, account their storage, and extend same-stream restored-
   value rebasing. Test level-like edit + class-like replacement with an independent
   profile before introducing NWN-specific policy.
3. `workspace_operations`, `workspace_history`, `workspace_intents` and operation
   wire codecs: versioned named persistence and live request partitions; old frames
   remain dependency-free. Verify malformed replies, replay and expiry.
4. `workspace_authoring` and transport admission: grant read dependencies from live
   scopes, include dependency owners in authorization/recovery without making them
   dirty. Run two-client conflict, disjoint edit and crash acceptance.
5. Add selected-profile primitive candidate validation and numeric class metadata,
   then connect the existing +/- control and console command. This entire sequence
   is necessary for the class-level slice; do not declare the slice complete after
   the guard infrastructure alone.

### Initial dependency admission implementation

Reuse existing assignment capture/admission with equal expected/desired columns
inside validation, then destroy the prepared token without publishing. The public
batch stores only expected columns. This first implementation accepts persistent
fields already declared by assignment metadata (sufficient for class identity),
with explicit dependency-read grants; it does not enable transient or undeclared
fields. Validation bounds aggregate input before internal copies. Cost is two
bounded temporary value copies plus existing native preparation, not an asserted
zero-allocation path. It preserves native values, dirty flags and logical slot
revisions. The mixed-batch overlap/aggregate checks, history retention and durable
wire partitions still must be integrated before any control can depend on this API.

Dependency admission evidence (2026-11-20): all **40 PropsetAssignments tests**
pass in `tmp/server-client-verification/read-dependencies`, including two new
read-dependency tests. Successful validation preserves full native storage
(including dirty flags) and logical version rows; stale versions, exact float-bit
changes, malformed booleans, missing versions, repeated fields and oversized
columns reject. Failed capture preserves the caller's output. Build passed at
-j2 and diff whitespace check passed. This primitive is not yet wired into mixed
assignments, personal history, durable recovery or class controls.

### Mixed native/history integration scope

First integration retains dependencies on native mixed assignments/effects and
history, validates before preparing any write, counts dependency owners and memory,
and revalidates inverse requests. To keep this intermediate API explicit, dependencies
currently reject whole-array, placement and tile mutation families and any read/write
of the same primitive field (even disjoint elements). Class-ID and level fields are
distinct, so this covers the intended first control without sparse overlap machinery.
The aggregate owner/field/element caps still apply. Guard-only accepted requests create
no history. Foreign changes away and back remain conflicts. Same-stream dependency
rebasing is still pending. Existing intent and durable operation codecs explicitly
reject dependencies until their versioned partitions are implemented; no serialization
may silently discard the guards. This step does not enable network class controls.

Native/history evidence (2026-11-20): **204 tests pass** in
`tmp/server-client-verification/dependency-history` (48 history, 50 assignments,
34 operations, 72 adapters). Native history retains dependency values/revisions;
undo/redo succeeds with unchanged dependencies, foreign mutation rejects undo,
and a foreign change undone back to the original value still rejects by revision.
Dependency-only requests create no history and same-field read/write overlap
rejects without mutation. All 48 history tests pass again in
`tmp/server-client-verification/dependency-codec-gates`, now explicitly checking
that intent/durable encoders reject dependencies and preserve existing outputs.
Builds passed at -j2. Same-stream dependency rebasing, durable/wire version support,
profile primitive validation and actual Classes controls remain unfinished.

### Same-stream dependency rebasing

Match retained dependency elements against the compensated operation's sorted
primitive effects using binary search (bounded elements times log of changed slots).
A rebase requires exact field/element/type, expected revision equal to the original
write's before revision, and exact expected value bits restored by compensation.
Publish only the new revision in the existing prepared patch list, within the
requesting stream. No per-frame lookup table or new heap graph. The patch capacity
is reserved before publication; durable history codecs reject this new patch tag
until their versioned representation is implemented. Verify repeated own undo/redo
restores eligibility while the existing foreign-change test remains rejecting.

Same-stream rebase evidence (2026-11-20): **66 tests pass** in
`tmp/server-client-verification/dependency-rebases` (49 native history, 17 durable
history regressions). Repeated own dependency changes followed by own compensation
restore earlier undo eligibility; another stream's change away/back remains a
conflict. Prepared publication updates only retained dependency revisions. Current
durable formats still reject dependency-bearing entries/rebases. Build at -j2 and
diff whitespace check pass. Wire/durable integration and Classes controls remain.

### Durable dependency codec step

RNOP v10 appends read groups (owner/primitive-descriptor/count), sparse element
indices and typed expected columns after the v9 sections. Reuse the existing
path/UUID owner and named primitive descriptor tables. Dependencies share the
128-field/16384-element admission limits with writes; reject duplicate groups,
read/write field overlap, dynamic fields and exclusive mutation families. Old
versions retain their exact bytes and decode with no dependencies. Dependency-only
records remain invalid. Caller-owned buffers publish atomically under the existing
4 MiB wire/owned budget. Cost is bounded linear encoding plus existing pairwise
duplicate checks; no performance claim. Keep capture, replay and checkpoints
explicitly rejecting dependencies until durable history/recovery is integrated.
Verify roundtrip (including signed-zero bits), truncation, invalid columns/table
indices, overlap, caps and old-version byte stability before enabling producers.

Durable codec evidence (2026-11-20): RNOP v10 now preserves named persistent
primitive read dependencies. **122 tests pass** in
`tmp/server-client-verification/dependency-wire` (35 operations, 17 durable
history, 70 checkpoints). The new codec test covers all three primitive columns,
signed-zero bits, every truncated prefix, invalid owner/descriptor/count/index,
invalid booleans, missing columns, duplicate fields, write overlap, element-cap
overflow and dependency-only records; failure preserves output. Removing the
extension reproduces the prior v3 bytes. Build passed at -j2. Capture still rejects
native dependencies; replay/checkpoint entry points explicitly reject v10 read
partitions until integration. These tests prove serialization, not durable
Class-edit recovery or an available Classes control. Next: persist dependency
revision guards in history, bind dependency identities on replay, and account
read-only owners separately from dirty source documents.

### Dependency recovery transform

Replay binds the v10 owner/descriptor tables through the existing path/UUID and
profile-schema resolvers. Build a separate native expected-value batch using the
current recovery ledger revisions, then validate reads before preparing writes.
Persistent expected values are never replaced by current values. Read and write
selectors share explicit recovery grants; dependency fields remain distinct from
writes and receive no version increments. Missing UUIDs, changed schema, stale
expected values or unauthorized native fields reject the entire preparation.
This is trusted journal replay only; peer admission still uses live captured
revisions. Keep native-effect capture and checkpoint staging fenced until durable
history guards and dirty-document accounting are integrated. Test restart with
reordered objects/fields and both successful and rejected replay, preserving
output/native state on failure. No timing claim; bounded owner/field resolution
and native validation reuse existing paths.

Dependency replay evidence (2026-11-20): **36 operation tests pass** in
`tmp/server-client-verification/dependency-recovery-verified`. Trusted v10 replay
now resolves dependency owners by path/UUID and fields by schema name, checks
persisted expected values, and rebuilds recovery revision guards without treating
reads as writes. The new test restarts Runtime with reordered fields/objects and
new live handles, rejects a changed expected dependency and missing UUID without
native mutation, then publishes the write while retaining sparse dependency
indices/values. Only the written field gets a revision row. Reapplying the same
record rejects its stale write expectation. Test setup was corrected to use the
named field in the serialized baseline rather than assuming zero or column order.
Build passed at -j2. Native-effect capture, checkpoint accounting, durable history
revision guards, peer protocol and Classes controls remain pending; this proves
trusted replay, not end-to-end class authoring.

### Live durable history integration

RNHS/RNHI v10 append dependency count at offsets 108/56 (headers 112/60),
then dependency revisions after existing guard columns. Dependencies may retain
revision 1 because they are not writes. Preserve their row/element order in RNOP
capture and history; rebase offsets use that same order. Existing formats retain
bytes. Capture checks bounded cuts and named bindings before copying expected
columns; no VM execution or native preparation while a history token is held.
The stored history envelopes remain encode-only live-lifetime records: restartable
undo is not added here. Validate exact header/column bytes, compensation metadata
patches and retirement against native history, plus existing format regressions.

Live durable history evidence (2026-11-20): **103 tests pass** in
`tmp/server-client-verification/dependency-durable-history` (49 native history,
18 durable history, 36 operations). Native-effect capture now retains bounded,
canonical named dependency targets, sparse element indices and typed expectations;
RNHS/RNHI v10 store their nonincremented revisions. The new history test checks
exact headers/guard offsets, encoded RNOP payload, same-stream dependency rebase,
subsequent guarded undo and exact retirement metadata. Existing older-format
history tests remain green. Builds passed at -j2 and whitespace checks passed.
Stored history is still live-lifetime/encode-only; this does not implement undo
after restart. Checkpoint dirty-source accounting, peer protocol/admission,
profile primitive validation and actual Classes controls remain pending.

### Checkpoint dependency validation

Checkpoint preparation resolves all operation owners, then reads dependency values
using existing primitive descriptor/native serialization helpers before staging
write fields. Reads never call State::field/append_field, so they add no patches,
JSON events or dirty-document reservations. Native admission/replay already guards
expected values and revisions; checkpoint validation repeats value checks across
its own source-publication boundary, including post-publication replay overlay.
Test a write in one CAF guarded by a primitive in another CAF: only the written
CAF may be reserved/dirty, and the read-only source remains discardable. Invalid
expected reads reject with both source DOMs unchanged. Keep peer admission gated
until its versioned request partition and scopes are integrated.

Checkpoint evidence (2026-11-20): **71 checkpoint tests pass** in
`tmp/server-client-verification/dependency-checkpoint`. Preparation validates
native dependency expectations before staging changes. The new two-CAF test
rejects an incorrect dependency without source publication, reserves only the
written CAF for a valid edit, and proves the dependency CAF remains clean,
discardable and byte-equivalent after publication. Build passed at -j2.
Remaining integration finding: `workspace_operations.cpp::check_paths` still
requires every operation owner path in the storage membership set, and host
capture walks all durable owners. Separate written-owner membership from
read-only recovery loading before exposing dependency requests to peers. The
checkpoint test alone does not prove production cross-document recovery.

### Read-only recovery source loading

Startup currently loads only dirty documents. Add a bounded first journal pass
(16 records at a time) to collect dependency-only owner paths alongside dirty
baselines, capped by workspace_file_limit and existing source bytes. The second
pass replays in order; this trades a second journal read/decode at recovery for
avoiding unbounded retained operation records or a second lazy-loading mechanism.
Dirty baselines retain digest verification; dependency-only sources are loaded
under the existing native catalog checks and validated by recorded expected slots.
They never enter complete_recovery checkpoint writes. Recovery path validation
must match precisely the set of written owner paths, using fixed owner flags over
all mutation partitions; dependency-only owners still resolve through identities.
No new protocol state. Ordinary same-document class edits add no source load.

Read-source recovery implementation evidence (2026-11-20): startup now scans
bounded journal batches for dependency-only paths before loading native baselines;
only dirty documents remain in final checkpoint writes. Replay checks the exact
written-path set across mutation partitions, excluding dependency-only owners.
**38 tests pass** in `tmp/server-client-verification/dependency-read-sources`
(37 operations, one production Feats crash/restart regression). New operation test
captures a CAF write guarded by a separate native blueprint, rejects including
that read-only path in the storage write set, replays with only the CAF path and
preserves the blueprint JSON. Both targets and transport builds pass at -j2.
The existing production crash test is dependency-free; a production restart test
with an actual dependency-only source is still required. The previously noted
host loop over durable owners is in membership removal, which cannot contain
primitive read dependencies; ordinary commits use checkpoint-generated documents.
Peer wire/admission, profile validation and Classes controls remain pending.

Production dependency recovery evidence (2026-11-20): both new production-host
startup tests pass in `tmp/server-client-verification/dependency-startup`.
`DependencyOnlySourceLoadsBeforeReadinessAndRemainsUnwritten` commits a durable
two-record tail referencing a separate read-only CAF, starts the actual host,
checks recovery before readiness, and repeats a clean boot. The written CAF
matches the expected result; dependency source bytes (including formatting and
unknown fields) are unchanged; receipts survive and no dirty rows remain.
`LateDependencyConflictRetainsJournalAndBothSources` changes the second record's
expected dependency, proves startup rejects before readiness, and checks both
original sources, accepted receipts, dirty write membership and complete journal
remain available for recovery. This seeds the journal directly; it does not yet
exercise a peer-submitted dependency request. Build passed at -j2; no GUI/GPU use.
Next: version live intent/capture partitions, admit dependency scope and project
numeric Classes rows before connecting existing +/- controls.

### Live dependency value frames

RNWI v14 and RNWC v12 append a nonempty dependency partition after the existing
scalar/text/spatial/spawn/variable/placement sections (no tile or array section).
Reuse the primitive row layout, typed expected columns, versions and optional
sparse indices; omit desired columns. Epochs inherit the outer assignment header.
Share structural validation/encoding/decoding with primitive columns without
copying expected values into a fabricated desired buffer. Enforce combined owner,
field and element caps, unique dependency fields, no read/write field overlap,
and the existing native-family restrictions. Old frames preserve exact encoding.
Lifecycle and compensation requests cannot carry dependencies. Capture queries
and host scope admission remain separate unfinished integration steps. Tests:
roundtrip/digest sensitivity, every truncated prefix, malformed revisions/cuts,
combined caps/overlap and old-format behavior. No latency claim.

Live value-frame evidence (2026-11-20): **123 tests pass** in
`tmp/server-client-verification/dependency-live-wire` (74 intent/durable-history
adapters, 49 native history). RNWI v14 and RNWC v12 retain dependency columns;
primitive structural checks and column codecs are shared without copying a
synthetic desired buffer. The new test verifies mixed primitive types, signed-zero
bits, digest changes for dependency values/revisions, all truncated prefixes with
unchanged output, overlap/zero revision/bad boolean/bad offset/stale epoch/oversize
rejection and failed capture replies. Existing format regressions pass. Build at
-j2 and whitespace checks pass. RNWQ dependency selectors and host capture/scope
admission remain pending; the new frames alone do not enable Classes editing.

### Dependency capture selectors

RNWQ v13 appends u32 count and primitive selector rows (u64 owner, u32 schema,
field, first, count) after v7 selector columns. Dependencies share 128 fields,
16384 elements and 16 owners with writes; each range <=128 elements. Reject
repeated dependency fields and any read/write field overlap. No arrays, placement,
tiles, lifecycle/preview or free-variable-name mixture. Until host capture and
scope grants are integrated, process_capture explicitly denies these queries;
it must never reply ready while silently dropping the requested guards. Preserve
old encodings and verify truncation/output atomicity, overlap/cap/range limits.

Capture-query codec evidence (2026-11-20): **78 tests pass** in
`tmp/server-client-verification/dependency-query` (75 intent/history adapters,
two dependency-specific production startup cases, one Feats crash regression).
RNWQ v13 preserves bounded dependency selectors. The new query test verifies
roundtrip, all truncated prefixes with unchanged output, overlapping/repeated
fields, invalid range/field counts, exclusive-family rejection and exact legacy
bytes after removing dependencies. Targets and transport builds pass at -j2.
The transport still explicitly denies dependency queries pending capture/scope
integration; no successful partial baseline is returned. Next is replacing that
explicit denial with fully authorized host capture, then profile class candidate
validation and the existing client controls.

### Host capture and grants

Extend the existing batch capture API with dependency selections. Reuse explicit
primitive grants (persistent assignable fields only in this milestone), checking
all dependency ranges/epochs and combined owners before output publication.
Toolset transport validates each read owner against current subscription scope;
fixed-grant peers must already hold the requested primitive range. The installed
primitive grant is the sorted union of write/read selections. Native edit/history
admission rechecks that grant and dependency revisions. Compensation derives
current-scope grants for retained dependencies as well as writes. Adopt identity
and checkpoint sources for both read and written owners, while view updates and
checkpoint write reservations remain based only on actual writes. Test denied
capture, atomic output, stale dependency rejection and captured text edit through
the host; retain independent-profile coverage, no NWN-specific wire policy.

Host integration evidence (2026-11-20): **69 tests pass** in
`tmp/server-client-verification/dependency-host-verified` (23 GNS peer tests,
46 host-authoring tests). The new independent-profile GNS case captures a text
edit plus primitive dependency, denies another peer lacking the primitive grant,
rejects an incorrect expectation, commits the valid wire edit and honors grant
revocation. Fixture declaration was corrected after initial admission correctly
rejected its undeclared field. Source adoption now includes dependency owners;
written document reservations still come from checkpoint patches. Toolset
capture checks read-owner scopes and installs sorted combined primitive grants;
compensation derives dependency ranges after existing retained-owner scope checks.
Build passed at -j2. The new peer test covers fixed grants; a toolset live-scope
and compensation test remains necessary. Numeric Classes records, primitive
profile candidate validation and actual +/- controls remain pending.

Toolset scope evidence (2026-11-20): all **24 GNS peer tests pass** in
`tmp/server-client-verification/dependency-toolset-scope`. New toolset-policy test
rejects capture without a live subscription, captures a guarded text baseline
inside scope, commits it, rejects capture and compensation from the invalidated
cut, then permits undo/redo after installing a fresh live cut. This exercises
transport-generated dependency grants for compensation. Scope installation is
fixture-driven, not a rendered client navigation check. Build passed at -j2.

Next profile-policy requirement: primitive candidate validation must see both the
write selections and declared read dependencies. NWN `can_set_class_levels` checks
current class IDs and bounds, but that check alone cannot require the class-ID
guard; otherwise a client could omit it and create unsafe undo. The generic
profile hook must validate required dependency schema/field/element identity as
well as candidate values before native preparation. Keep that policy in the
profile; do not add a class-specific condition in server C++. Existing dynamic
array hook is complete-field-only and cannot be used unchanged for fixed-array
slot edits. Reuse its typed columns/status/error conventions, supplying explicit
selected indices and read/write partition identity. Finish that contract before
enabling level fields or client controls.

## Primitive candidate policy contract (2026-11-20)

Tier 2 continuation; extends existing `profile_validate_array_assignments` style,
not its whole-array semantics. Observed `PropsetAssignmentChanges::admit` already
resolves fixed/scalar requests to local binding indices, checks grants, domains,
versions and typed value cuts. `PreparedObjectAssignments::prepare` receives that
metadata before `primitives_.prepare`; this is the last suitable VM boundary.
`can_set_class_levels` accepts slot/value batches and validates current class IDs,
unique slots and profile bounds, but does not itself enforce retained dependency
identity. Existing fixed-field edits must keep working in profiles without this
new optional policy hook.

### Decision and cost

Add optional selected-profile `validate_primitive_assignments`, compiled and
signature-checked once per Runtime generation. Absence preserves existing domain-
validated scalar/fixed-array behavior. When present, invoke it for changed primitive
writes, supplying all admitted read dependencies. Hook failure rejects without
native preparation or durable publication. No native fallback for a failed hook.
The NWN hook must reject direct `CreatureLevels.classes` changes until lifecycle/
spellbook migration, and require a read dependency on the same owner's
`CreatureLevels.classes[slot]` for every changed `class_levels[slot]`.

Use flat element rows in this policy boundary, not a second wire message or an
NWN-specific operation. A row holds owner, local field-binding index, element,
read/write role and typed before/after offsets; scalar fields use element zero.
Writes precede reads. Typed before columns contain write expectations and read
expectations; typed after columns contain only desired write values. Read rows
have no after value. Combined rows remain <=16384, owners <=16, fields <=128.
Epochs come from compiled bindings. Revision numbers are admission concerns and
are not exposed as profile values. Exact float bits retain existing semantics.

On Linux/Windows owner-thread CPUs, expansion is linear in selected elements and
adds bounded temporary contiguous rows/columns plus VM argument arrays. Most
class gestures select one write element and one read element (assumption from
existing +/- control; corpus rates unmeasured). Metadata is resolved once during
admission; no per-frame work. No speed claim or sub-millisecond promise. Use
existing ScopedRoots/column helpers and profile validation status decoding.

### Script boundary and ownership

The hook receives aligned `owners: array!(object)`, `schemas: array!(string)`,
`fields: array!(string)`, `elements: array!(int)`, `kinds: array!(int)`,
`reads: array!(bool)`, plus packed cut offsets and typed before/after int/float/bool
columns. Cuts are two integers per row: expected offset and desired offset;
desired offset is -1 for read rows. Strings derive from resolved local bindings;
no caller-provided field names reach policy without binding validation. Inputs
are copied VM-owned values rooted for the synchronous call. No references into
mutable object storage escape. Return existing `core.replication.Validation`.
No UI labels/layout data or network representation belongs in this hook.

### Admission and publication sequence

1. Validate request structure, explicit grants, epoch, combined owner/field/element
   caps and read/write disjointness with current admission helpers.
2. Validate dependency expectations/revisions; collect resolved primitive metadata.
   Equal-value write rows produce no primitive candidate change. A dependency-only
   validation must not recursively invoke a write policy or create history.
3. Expand the admitted primitive write and read partitions into the flat policy
   input and call the optional hook before any prepared native token exists.
4. Native preparation rechecks expected values after the VM call, as it does today;
   profile code is trusted, but VM execution must not weaken CAS checks. Publish
   only through existing durable commit/history flow. Undo and redo use the same
   policy boundary and retained dependency data.

The direct primitive preparation API must apply the same policy for actual writes;
otherwise callers could bypass the mixed assignment entry point. Pure capture and
read-dependency validation do not run a write policy. Policy must not run once in
each layer: share one helper and call it exactly once per entry path.

### NWN profile behavior and next implementation map

- Runtime/bootstrap: add cached hook signature and synchronous primitive candidate
  method beside the existing array method. Reject malformed signatures at startup.
- Server admission: assemble policy rows from resolved metadata, not network IDs;
  integrate both primitive-only and mixed entry points before native preparation.
- NWN profile: group changed class-level rows per owner, require corresponding
  dependency owner/schema/field/element, then call `can_set_class_levels` for the
  candidate slots/values. Unrelated primitive edits retain current policy. Do not
  hardcode eight slots or class schema names in server C++.
- Tests: independent profile accepts/rejects typed candidate batches; absent hook
  keeps existing fields working; malformed hook fails bootstrap; missing/wrong
  class guard rejects; empty slot/out-of-bounds/duplicate class slots reject;
  valid forward/undo/redo pass; failures preserve values, revisions and outputs.
- Then project numeric Classes record bindings and wire the existing +/- and
  console controls. Do not expand into class replacement before its spellbook
  effects are designed and retained.

Simplification: reuse field bindings, typed columns, optional hook bootstrap,
validation statuses and current native CAS. Do not add a validation registry,
class opcode, client rule calculation or per-widget admission path. This section
resolves the hook design; implementation and its tests remain outstanding.

### Primitive policy bootstrap evidence (2026-11-20)

The Runtime now resolves and signature-checks the optional
`validate_primitive_assignments` hook once at profile bootstrap, retaining its
compiled function for the Runtime lifetime. The signature carries element indices
and read roles in addition to typed candidate columns. Malformed signatures and
whole-array signatures fail bootstrap with a named diagnostic; profiles without
the hook retain their existing startup behavior.

Built `rollnw_workspace_targets_test` with `-j2`; all 128 tests in
`collection-profile-regressions` pass, including three new primitive-policy
bootstrap cases. Evidence: `tmp/server-client-verification/primitive-policy-bootstrap/`;
build log: `/tmp/primitive-policy-bootstrap-build.log`. No GUI/GPU was launched.

This verifies signature admission only. Candidate marshalling, invocation before
native preparation, NWN class-slot policy and received Classes controls are still
outstanding. In particular, equal-value dependency checks reuse the direct
primitive preparation path: integration must skip write policy for those checks
and invoke it exactly once for actual changes. No performance result is claimed.

### Primitive candidate invocation and admission (2026-11-20)

Implemented the local candidate boundary and connected it to direct primitive
preparation and mixed object preparation. Flat rows carry owner, local binding,
element and before/after offsets; `UINT32_MAX` after-offset marks a read, avoiding
a redundant role flag in native storage. Typed value spans are borrowed only for
the synchronous call and copied into rooted VM arrays. The hook receives the
explicit boolean read column described above. No wire format changes.

Only changed write elements invoke policy. Equal-value primitive preparation and
read-dependency checks skip it. Mixed admission includes admitted dependencies;
the policy executes before native preparation, which still checks expected values.
Missing hooks preserve existing primitive authoring; failed hooks reject writes.
The selected NWN class policy and numeric Classes control bindings are still open.

Boundary checks cover generation, live owners, fixed/scalar extents, unique slots,
packed columns, finite floats and canonical booleans, <=16 owners, <=128 fields,
and <=16384 element rows. Unavailable owners retain the existing conflict outcome;
a regression caught and verified that classification. Candidate expansion is
linear; duplicate/owner/field checking sorts a bounded index buffer in O(n log n)
with O(n) temporary storage. This refines the earlier linear-only cost estimate.
No measured latency improvement or allocation-free claim is made.

Verification: build with `-j2` passed. `primitive-policy-candidates-fixed` records
130 profile/replication/primitive tests, 50 mixed-assignment tests and 49 personal
history tests passing. `primitive-policy-admission` records six focused cases,
including the additional direct-admission test: an independent profile rejects a
changed value without publishing values/revisions, while equal-value preparation
and read-dependency validation succeed. The other focused cases cover typed
columns, copied VM inputs, policy rejection/VM failure, malformed candidates,
absent-hook validation and startup signatures. 230 distinct tests passed across
these runs. Graphical checks and the NWN class policy remain unverified/unimplemented.

### NWN class-level candidate policy (2026-11-20)

The selected NWN profile now forwards the generic primitive policy hook. It
partitions CreatureLevels candidates from unrelated fields, rejects direct class
identity changes, and requires a matching class-ID read dependency for each
changed level slot. Per-creature batches reuse `can_set_class_levels`, including
occupied/known classes, distinct slots and the existing 1..60 level domain. No
class names, slot counts or level bounds were added to the server protocol/C++.
Guard matching is restricted to at most 128 class rows (16 owners x eight slots),
not repeated over every unrelated candidate. No measured speed claim.

The new NWN test verifies sparse occupied slots, both bounds, missing/wrong guards,
empty slots, unknown classes and prohibited class replacement, with unchanged
native JSON after validation. Generic primitive-policy (6), mixed-assignment (50),
history (49) and operation/replay (37) tests pass alongside that test. All 71
checkpoint tests pass after moving two generic array-gap tests from prohibited
class replacement to editable ability arrays. Their null/short-array, gap-fill,
reservation and event-cap assertions remain covered. Total: 214 distinct tests.
Evidence: `nwn-primitive-policy-fixed` and `nwn-primitive-checkpoints` under
`tmp/server-client-verification/`. Build target passed with `-j2`; no GUI/GPU run.

Remaining before Classes controls: real mixed class-level commit/undo/redo tests
with dependencies, numeric received record bindings, existing +/- and console
routing, then connected-client and persistence acceptance. Validation tests alone
do not establish usable Classes editing.

### Received class record implementation contract (2026-11-20)

Use the existing typed record projection/transfer pipeline for a toolset-only
`authored_creature_classes_v1` view. Each occupied slot yields one flat value row:
slot, class ID, level, localized label, minimum/maximum level, eligibility, and
canonical schema/level-field/identity-field names. The client resolves those names
against its received manifest; it must not parse display strings or consult local
class rules. Unknown class IDs remain inspectable but not editable. Add/remove and
replacement remain disabled independently from level controls.

Projection reads selected-profile class state and batched class rules, writes
owned record pages, and never mutates objects. Each owner has at most eight rows;
the existing record request caps and errors apply. Source provider requires a
Creature and zero arguments. Most requests are one selected creature. Labels use
existing class-rule localization behavior. Cost is bounded per-owner projection
and owned strings; no latency claim. Reuse record metadata reflection and the
existing Classes markup; no new message family, property UI or local rules copy.
Success: sparse slots, numeric values, bounds, identity bindings and unknown-ID
eligibility survive record capture; rejected owners/arguments publish no pages.
Then bind this view to the existing Classes demand and +/- control path.

### Native class history and numeric records verified (2026-11-20)

A real NWN Creature now passes mixed admission and personal-history publication
for a sparse-slot level edit: missing guard rejects without revisions, guarded
commit changes 20 -> 21, undo restores 20 and redo restores 21. A simulated
out-of-stream class replacement at the same slot makes undo conflict and retains
21. This exercises the generic history path with the selected NWN policy, not
only a direct policy call. It is not yet a network/widget acceptance test.

Implemented `authored_creature_classes_v1` through ordinary typed records and a
flat `[[value_type]]` row. The selected profile supplies slot/class/level, label,
bounds, eligibility and canonical field identity. The record is toolset-only and
requires zero arguments. Capture verifies sparse slots 0/3/7, class IDs, numeric
levels, 1..60 bounds, and unknown-class ineligibility; game audience and unexpected
arguments reject. Existing class-state/rule providers are reused.

Build passed with `-j2`; `nwn-class-records` records three class policy/history/
record tests plus 131 profile/replication/assignment regressions passing (134 total).
The earlier `nwn-class-history` run also passed both policy/history tests. No GUI
or GPU run. Client Classes demand still receives inspections; switching it to
this record and routing +/- through guarded capture remains the next work.

### Received numeric Classes adapter (2026-11-20)

Added `build_received_class_presentations`: a batch transform from a complete
record response plus its exact request/manifest to owned Classes widget rows.
It first uses normal record validation, then checks scalar column types, unique
nonnegative slots, positive levels, ordered bounds and canonical primitive-array
bindings. Slot indices must fit both received fields, whose identities must
differ. At most 128 rows per owner are accepted; failure preserves all outputs.
No local Creature lookup, rule-provider execution or script/native borrows.

Rows now retain class ID, schema/level/identity IDs and profile eligibility beside
the existing labels/bounds. Presentation remains read-only until the request and
edit routes are connected. Metadata matching scans bounded manifest columns and
fields at publication, not per frame. The existing widget layout remains intact.

`rollnw_test` and its client dependencies built with `-j2`. All 17
`ClientClassRecords`/`ClientBrowserClasses` tests pass in
`tmp/server-client-verification/received-class-records/`. New tests use an alternate
profile's field names and no native objects; they verify sparse slots, numeric
values and bindings, ineligible rows, and atomic rejection of duplicate/oversized
slots, invalid bounds, missing/identical fields and malformed buffers. Existing
Classes demand lifecycle tests remain green. No GUI/GPU launch.

Next: migrate BrowserClasses from inspection demand to record demand (including
rules-manifest correlation), install this adapter, and route level-only controls
through capture with identity dependencies. Add/remove/replacement stay disabled.

### Classes demand migrated to typed records (2026-11-20)

BrowserClasses now opens the configured typed record view with its existing root
parent and both live manifests, publishes through the received numeric adapter,
and acknowledges only after installation. The installed UI selects
`authored_creature_classes_v1`. Rules generation/context is retained and checked
alongside information generation and root sequence; invalidation releases only
the owned widget publication. Record slot capacity uses the common record-demand
helper. Loading, cancellation, failure and tab/root ownership behavior remains.

The synthetic transport fixture now sends actual typed record frames, not named
inspection frames. Its new rules-manifest request required advancing the fixture
request counter to avoid ID reuse; this was caught by the first run. The installed
UI fixture also had a stale three-binding expectation (the UI has four).
After correction, all 19 received-record, demand-lifecycle and installed-binding
tests pass in `tmp/server-client-verification/classes-record-lifecycle/`.
The explicit rules invalidation test retains scene/title and clears class rows.
`rollnw_test` and client dependencies build with `-j2`; no GUI/GPU run.

Numeric Classes data is now installed in the normal widget. Editing is still
disabled: the next change is the level-only +/- gesture and console route,
capturing both the selected level slot and its retained class-ID dependency.

### Received level controls and guarded client submission (2026-11-20)

Enabled the existing +/- buttons for eligible received class rows. Add, remove
and replacement remain disabled; the tooltip now states this distinction. The
captured gesture retains class ID, slot and publication. Execution checks those
values and queues a normal BrowserIntegerEdit with one level write and one class
identity read dependency. No native Creature lookup or optimistic widget mutation.
The client advance loop validates against the Classes publication and cancels
when the section/owner/value/identity changes; dependency-bearing edits cannot
fall through to Details validation.

The generic integer edit path now captures requested integer dependencies, rejects
mismatched reply selectors or changed displayed expectations, and submits the
captured dependency values/revisions unchanged with the write. Existing integer
edits retain an empty dependency batch. Combined writes/reads are capped at 128
fields before query construction. No separate class wire operation was introduced.

`object.creature.adjust_class_level` now has the explicit server-authoring flag
and a bound handler using the same queued gesture. A disconnected server selection
is denied instead of falling through to local editing. The synthetic click test
covers the handler but cannot prove dispatcher success on a connected server.

Verification: 64 BrowserAuthoring tests pass in `client-integer-dependencies`,
including dependency capture/intent roundtrip, changed identity and missing/wrong
selector rejection. 20 client Classes click/record/lifecycle/binding tests pass in
`client-class-controls-verified`; clicks and direct command handlers queue exact
slot/identity edits without local objects, competing edits reject and stale
publications cancel. Client/browser/test targets build with `-j2`. No GUI/GPU run.

Next required acceptance: real child-server Classes acquisition, +/- and console
commit, refreshed received values, personal undo/redo, native JSON persistence and
restart. Those connected checks are not replaced by the component tests above.

### Connected Classes acceptance plan (2026-11-20)

Tier 1 verification of the existing Tier 2 contract. Reuse the connected Feats
harness in `tests/rollnw_client_browser_workspace.cpp`: temporary DockerDemo
native projects, one standalone or placed creature, sparse class slots 0/3,
levels 7/20 and class IDs 4/10. No source-project writes or GPU work. The Linux
headless client owns one child server at a time; test cost is startup plus seven
bounded network edit/history exchanges, not a production hot-path change.

Acquire real typed Classes records, click +, undo/redo, click or console -, then
undo/redo and leave slot 3 at 21. Check the identity remains 10, local mutation
state and local undo remain unchanged, and shutdown writes exactly the expected
native document. Reuse batch edit/capture APIs; no extra protocol or abstraction.
Failures include diagnostics and bounded waits. Explicit root reacquisition is
used here, so success does not prove application automatic refresh or restart
recovery. Those remain separate acceptance requirements.

### Connected Classes level acceptance passed (2026-11-20)

Both new `ClientExternalWorkbench` tests pass against actual owned child servers:
standalone UTC and UUID-addressed CAF child. They acquire numeric class records,
commit + through the widget, undo/redo, commit - through the widget or actual
console dispatcher, undo/redo, and finally leave level 21 committed. Reacquired
records retain class ID 10 and the live owner; client native mutation epoch and
local undo remain unchanged. After disconnect, the entire saved JSON equals the
expected document with only slot 3's level changed. This proves a non-noop disk
result, not merely returning to the initial document.

Evidence: `tmp/server-client-verification/connected-classes/` (2 tests, zero
failures; runner wall time 6.287 s, not an edit-latency benchmark). Build succeeds
with two workers; `git diff --check` passes. No GUI/GPU launch. Test fixtures use
only temporary projects. Automatic application refresh, restart recovery and
class add/remove/replacement are still outstanding. The new tests intentionally
reacquire roots, matching the earlier Feats harness; do not interpret them as
proof of flicker-free scene retention in the application.

### Clean restart acceptance extension (2026-11-20)

Tier 1 test extension: use the same two temporary projects after clean shutdown,
reconnect to a new owned process, reacquire catalog IDs and live handles rather
than reuse identities from the previous world. Require received level 21 and an
unchanged class ID, commit level 22 through the received widget, and compare the
second shutdown document exactly. Cost is one extra child-server startup per
fixture and one edit; no production API or new state is needed. This tests native
checkpoint restart and continued guarded authoring, not crash journal replay.

### Clean restart acceptance passed (2026-11-20)

Both connected Classes fixtures pass the extended run in
`tmp/server-client-verification/connected-classes-restart/`. Each cleanly stops
its owned server, starts another world, resolves the same resource path again,
receives level 21 and class ID 10, commits level 22 using newly received field
bindings and dependency capture, and verifies the exact saved UTC/CAF document.
The test explicitly rejects retaining the old server world ID. No old live handle
is used as persistent identity. Build and `git diff --check` pass. The initial
compile caught an ambiguous brace assignment to ObjectHandle in the new test;
using the explicit ObjectHandle value fixed it.

Application automatic refresh and abrupt-termination journal replay remain
unverified for this Classes slice. Existing generic history/recovery tests are
not a substitute for those connected acceptance cases.

### Workbench composition acceptance plan (2026-11-20)

Tier 1 verification extension. Replace synthetic Details publication/direct Classes
acquisition in both connected fixtures with existing `advance_browser_workbench`
and installed UI bindings. Capture and replay `BrowserWorkbenchRestore` on each
server invalidation, asserting Classes remains selected and Details retains the
same owner. This removes manual section restoration from the test, reusing the
production state machine with no production changes. Cost is real Details/title
record acquisition per refresh. No GPU or latency claim; root scene acquisition
remains explicit, so full application scene retention is not established here.

The first composition run rejected both fixtures before opening Classes: real
Creature Details exposed dynamic skill-array elements as scalar controls. Default
schema editability now includes whole arrays, but the Details protocol accepts
only scalar/fixed-array assignments. Fix at reflection/presentation boundary:
append `whole_array` to core.object.FieldEdit using existing component-array
metadata, and suppress scalar eligibility for those rows. Preserve general array
editability and existing local skill controls; no field-name special cases and no
wire changes. The added bool uses contiguous value-row storage and one copy per
reflected field. Add scalar schema/field/element context to client rejection.
Connected composition tests are the regression gate; no performance claim.

### Composed Classes acceptance and Details fix passed (2026-11-20)

Both connected tests now use real Details/title records, installed UI bindings,
`advance_browser_workbench`, and its captured section-restoration intent. After
each edit/undo/redo, Classes is restored and the owner is retained; level values,
console routing, restart and exact persistence still pass. This replaces the
synthetic Details publication used in the earlier connected evidence.

The initial run proved the dynamic-array/scalar mismatch described above. The
fixed reflection reports whole-array shape without changing overall assignment
eligibility. Details excludes those fields from scalar controls, preserving their
display. Client rejection now carries schema, field, element and editor context.
No field-name exception, protocol change or extra allocation was added.

Verification: 22 connected/Classes component tests pass in
`tmp/server-client-verification/connected-classes-composition-fixed/`; 13 authored
record and 41 workbench text tests pass in `classes-details-regressions/`. Relevant
targets build with two workers and `git diff --check` passes. No GUI/GPU run.

Limit: headless tests still explicitly reacquire roots and build CPU scenes. They
prove production workbench composition/restoration, not the complete application's
scene reuse/camera/flicker behavior. Abrupt-termination replay and class lifecycle
operations also remain open.

### Abrupt termination acceptance plan (2026-11-20)

Tier 1 test extension using WorkspaceStartup's existing Feats recovery harness.
Parameterize its two concrete cases rather than duplicate the server lifecycle:
whole Feats array, or sparse class level with a same-slot class-ID dependency.
Each uses a UUID-addressed CAF child and a decoy area to perturb live handles.
Commit level 20 -> 21, SIGKILL the exact owned test child, require source JSON
still unchanged, restart, capture level 21 plus identity 10 under a different
handle, then cleanly stop and compare native JSON and untouched decoy bytes.
This covers compact-journal replay of both write and dependency bindings. Cost:
one additional two-process fixture with bounded waits, no production changes.

### Abrupt termination acceptance passed (2026-11-20)

`WorkspaceStartup.ClassLevelAndIdentityDependencyRecoverByUuidAfterHostCrash`
passes, alongside the existing Feats case in the shared harness. Evidence:
`tmp/server-client-verification/classes-crash/`. The test checks acknowledged
commit, unchanged source JSON after SIGKILL, replayed level 21 and identity 10
under a different live ObjectHandle, correct JSON after clean shutdown, unchanged
decoy bytes and preservation of unrelated authored JSON. Thus recovery does not
rely on clean shutdown or retained live handles. Build succeeds with two workers;
`git diff --check` passes. No graphical process launched.

The remaining Classes scope is full-application scene-retention acceptance and
the separately gated class add/remove/replacement design/implementation. Personal
undo remains session-scoped across server restart as previously specified.

## Class lifecycle design boundary (2026-11-20)

This is the next Tier 2 implementation slice, not a completion claim. Level-only
editing is implemented and has connected composition, clean restart and crash
replay evidence above. Add/remove/replace must include native ability-loadout
changes; enabling class-ID writes alone would lose the local editor's semantics.

### Patterns and actual data

- `tools/client/object_edits.cpp:975` builds the final interleaved class/level
  candidate. It removes loadout rows only when their source class is removed from
  the complete final candidate. Swapping two occupied classes retains both
  sources. `apply_creature_class_edits` compares the complete expected loadout,
  prepares the replacement before writing classes, and swaps after successful
  class mutation. Its local undo captures exact before/after rows.
- `toolset_backend_object_commands.cpp` Add selects an unassigned class at level
  one in the first empty slot; Remove writes (-1, 0); Replace changes only the
  class ID, preserving level. Existing local Add chooses randomly from available
  choices. Do not silently change this UI behavior while migrating authority.
- `ObjectComponentSystem.hpp:199` already defines profile-neutral ability rows:
  five signed int32 values (source, tier, slot, ability, modifier) and uint32 flags.
  The native component is a contiguous vector, separate from propset storage.
  NWN interprets source as class and ability as spell; those meanings belong to
  profile code, not a server wire enum.
- `ObjectComponentSystem.cpp:1291` validates and sorts native loadout JSON. Source
  and tier must be nonnegative; slot/ability may be -1; modifier is nonnegative.
  Unslotted identity is (source,tier,ability); slotted identity is
  (source,tier,slot). Flags retain all uint32 bits. Empty and absent components
  serialize identically, but readers must not create components as a side effect.
- Read-only measurement of `/home/josh/projects/the_awakening/shared/**/*.utc.json`
  found 822 blueprints, 665 empty loadouts, minimum/median 0, maximum 199 rows.
  Nonempty examples had at most one source; slots ranged from -1 to 63. This
  measures standalone blueprints only, not placed objects or edit frequency.
  A pair of 199-row before/after buffers has 9,552 value bytes (24 bytes/row),
  excluding framing, identity and allocation overhead. No source files changed.

### Architecture decision and excluded shortcuts

Keep class slots in the existing generic primitive assignment partition. Keep
ability rows in their existing native component; do not move them into a second
propset copy or encode them as arbitrary JSON patches. Reuse the common durable
assignment/history/checkpoint transaction so a class change and exact loadout
change are one acceptance and one inverse.

NWN profile policy must derive which source rows disappear from the final class
candidate. The generic authority must not match `CreatureLevels`, class names,
spell names or RPG-specific IDs. Client requests must not be trusted to omit
required deletions. Merely expanding the current boolean primitive validator
without a way to stage derived component changes is insufficient.

The next design/implementation task is therefore the **bounded profile-derived
assignment contract**: a trusted profile receives copied candidate values and
returns explicit native component row changes for preparation. Inspect existing
profile preparation adapters before adding another VM calling convention. Require
forward and inverse policy to distinguish valid exact restoration from a new
arbitrary loadout insertion. No script executes after native preparation begins.
This contract is not finalized here; do not enable class-ID writes until its
layout, grants and history behavior are implemented and tested.

### Required batch boundaries

| Transform | Input -> output | Ownership and errors |
| --- | --- | --- |
| Class choices | Owner batch + current classes -> allowed ID/label records and empty-slot metadata | Server profile-owned rules; client receives data, never loads rules to infer legality |
| Candidate preparation | Captured primitive slot candidates + current ability rows -> explicit class writes, dependent reads and derived loadout before/after rows | Owner-thread copied data; atomic rejection for unknown class, duplicate class, stale slot, malformed loadout or limits |
| Native staging | Explicit class/loadout batches -> allocation-complete prepared storage | Server owns staged buffers; no mutation on preparation failure; no script/GC after preparation |
| Durable acceptance | Exact effects + inverse + identities -> one journal receipt | No success before durability; SQL failure leaves all native components unchanged |
| Publication | Prepared buffers -> existing authoritative component tables and dirty views | No allocating/failing operation after commit; register revisions for affected data only |
| Undo/replay | Exact retained rows with expected values/revisions -> same admission/preparation path | Reject intervening relevant changes; UUID/path rebinding after restart, no persistent live handles |

The component's absent-to-present case needs a preallocated unpublished component
slot or equivalent existing staging support. Calling get_or_create during capture,
validation, or after journal commit would violate the atomic contract. Examine
ObjectComponentSystem storage before choosing that mechanism.

Conflict granularity must be explicit: the local implementation currently compares
the whole loadout. A first bounded whole-loadout transaction would conflict with
another spell edit on that same creature, even in a different class. It would
still leave other creatures independent. Do not claim source-level independence
unless revisions and inverse guards actually partition by source. The choice
between whole-loadout and source partitions remains a design gate, not an implicit
consequence of vector storage.

### Implementation map and verification gates

1. Finalize derived-effect preparation and native component staging using actual
   call sites. Choose/document collection conflict unit and bounds against the
   existing 64 KiB wire and aggregate edit limits; reject oversized edits visibly.
2. Implement native batch preparation/effects and mixed transaction rollback,
   then exact history, journal replay and source-preserving JSON overlays. Test
   empty/absent storage, late-row rejection and allocation/SQL failure before UI.
3. Extend versioned capture/intent frames only where the chosen contract requires
   it. Never expose a class/spell opcode in the shared protocol. Prove another
   profile can use the common component without NWN rules.
4. Add server choice records and route existing Add/Remove/Replace commands and
   pointer controls through captured authority. Keep level-only operations on
   their current smaller contract.
5. Real server acceptance: add an empty slot, remove a spellcasting class, replace
   while preserving level, swap classes without losing spells, exact undo/redo,
   stale peer edits, crash before checkpoint, restart and unrelated source JSON
   preservation. Include slotted empty records, metamagic/flags and another class's
   rows, not merely creatures with empty spellbooks.

Cost is bounded linear scans/copies of selected loadout rows on Linux/Windows
owner threads plus journal bytes. Preparation must use flat buffers and component
indices after owner lookup. No runtime latency or memory improvement is claimed.
ASSUMPTION: lifecycle edits are infrequent relative to display updates; this does
not justify unbounded copies or changing the established transfer caps.

### Native loadout staging decision (2026-11-20)

Choose whole-loadout CAS/revision per owner for the first lifecycle slice, matching
existing local exact compensation. Different sources on the same owner can
conflict; do not claim per-source independence. Reuse the reserve-then-publish
pattern in ObjectComponentSystem::reserve_locals / PreparedObjectVariables.
Native preparation reserves missing component capacity without inserting rows,
then owned replacement vectors swap at publication. The exclusive owner-thread
prepare/commit/publish interval forbids intervening component writers.

Implement `ObjectAbilityEdits.hpp/.cpp` with batched capture, checked preparation
and one-shot publication, following ObjectGeometryEdits and ScalarVariables.
Inputs: 0..16 unique live owners, canonical native loadout row arrays; at most 1024
aggregate expected+desired rows (24 KiB values, below the 64 KiB wire cap with
room for class fields/metadata; wire must still enforce its independent cap).
Output owns vectors and the service generation, never native pointers. Reject
invalid domains, duplicate slot keys, noncanonical ordering, stale expected rows,
oversized batches and stale owners/generations atomically. Empty/absent read is
empty and does not create a component; empty-to-empty publication stays absent.
Per-owner component lookup is required by ObjectHandle identity; row comparison
and validation scan flat arrays. Cost is linear in bounded row count plus up to
16 owner-table lookups; no measured latency claim.

Tests before mixed-transaction integration: absent capture, insertion reservation
without observable creation, exact removal/restoration, duplicate/domain/order
rejection, late-row rollback, changed-owner/value refusal and token consumption.
This native step grants no server permission and enables no UI by itself. Next
integration must include derived profile effects, revisions and durable history.

### Native loadout staging implemented (2026-11-20)

Added `objects/ObjectAbilityEdits.hpp/.cpp`: capture, whole-loadout CAS preparation
and single-use publication over unique owner batches. Uses existing component
storage and native six-column row layout; accepts any live supported native
owner rather than embedding Creature/class/spell rules. Canonical ordering and
slot uniqueness are checked before copying; aggregate before/after rows are
bounded at 1024. Capture and empty-to-empty publication do not create components.
Missing storage capacity is reserved without inserting rows. Publication validates
all changed owners/current values before swapping any owned vectors; exact flags,
modifiers and empty slot rows are preserved. The contract requires the existing
exclusive owner-thread prepared-edit interval, as for variable publication.

Five new `ObjectAbilities` tests cover absent capture/no-op, insertion, complete
removal/restoration, malformed/domain/duplicate/order/cap rejection, late-owner
failure preserving an earlier prepared output, stale values/deleted owners,
generation rejection and move/one-shot consumption. They deliberately use Item
owners and non-class-specific source IDs to avoid a Creature-only native API.

Verification: 178 tests pass in `tmp/server-client-verification/native-abilities/`
(5 new, 74 existing native edits, 50 assignments, 49 history). The targets build
with two workers and `git diff --check` passes. No GUI/GPU run. No throughput or
latency improvement is claimed.

This step is not yet joined to PreparedObjectFields/server effects/history/wire.
The next required implementation is mixed atomic staging and profile-derived
lifecycle effects; native helpers alone do not enable Add/Remove/Replace.

### Mixed native transaction integration plan (2026-11-20)

Tier 1 extension of the existing Tier 2 pipeline: append an optional ability-row
batch to the fullest prepare_object_fields overload, preserving all existing
callers. Include ability owners in the shared 16-owner limit, prepare without
publication before fallible text/primitive staging, then validate all tokens
before publishing any partition. Move tokens with the existing prepared object.
This avoids a second transaction or rollback-after-write mechanism. Test combined
text/loadout success, stale loadout rejection, later text failure preserving a
previous token, and combined owner overflow. No wire/UI changes in this step;
server effects/history remain separate required integration. Cost: one bounded
loadout validation/copy plus owner-table lookup per changed owner.

### Mixed native staging integrated (2026-11-20)

PreparedObjectFields now owns/moves the ability preparation token and accepts an
optional final ability batch in its fullest overload. Existing overloads/callers
retain empty batches. Ability owners count against the existing combined 16-owner
limit. Preparation occurs before text and primitive staging; all partitions must
pass can_publish before any loadout/text/primitive mutation. No separate rollback
path or wire opcode was introduced.

Three mixed tests verify simultaneous primitive/text/loadout publication and
single-use moved tokens, later primitive failure and stale loadout failure
preserving a previous valid token/all native values, and a 17th owner split across
text/loadout batches rejecting without creating a component. Existing native
stale-publication tests cover the loadout token's value/owner checks.

Verification: 181 tests pass in `tmp/server-client-verification/mixed-abilities/`
(5 ability, 77 native edits, 50 assignment, 49 history). Build uses two workers;
`git diff --check` passes. No GUI/GPU launch. Native staging is now mixed, but the
server still needs loadout effects/revisions, profile-derived lifecycle policy,
durable history/replay/checkpoint overlays and client controls before this feature
is usable. Do not count this as completed class lifecycle authoring.

### Server loadout revision/capture plan (2026-11-20)

Extend the existing ObjectFieldVersions ledger with a sorted owner/revision
partition; no second authority ledger. Cold seed versions remain 2..INT64_MAX,
unretained fields start at 1, aggregate native counters remain capped at 100000,
and pruning removes dead full handles only (not absent/empty components). Add
explicit-grant batch capture, <=4096 sorted unique grant owners and <=16 requested
owners under the native combined row cap. Validate grants before native reads,
then attach current revisions to owned before/after rows atomically. Current
world/schema/Runtime generation is mandatory. Keep these rows outside shared
assignment/wire/history containers until their writers can represent them; do
not allow intermediate encoders to silently omit loadout data.

### Server revision/capture implemented (2026-11-20)

ObjectFieldVersions now includes sorted loadout owner revisions in its existing
100000-counter aggregate budget, cold seed validation, generation binding and
dead-owner pruning. Empty/absent components retain their counters. Explicit-grant
`capture_ability_assignment_rows` validates current epochs and <=4096 sorted live
grants before native reads, returns <=16 owned before/after loadouts with current
revisions, and preserves all outputs on failure. Unretained owners use version 1.
No assignment/wire/history container carries loadout mutations yet, so existing
encoders cannot silently omit a newly accepted partition.

Two new authority tests use the non-NWN profile fixture. They verify grant denial,
duplicate requests, atomic output, empty reads without component creation,
invalid/duplicate cold seeds, same-generation reset denial, retained empty-owner
counters, captured seed versions and pruning only a destroyed full handle.
The first run correctly rejected the fixture's unbound ledger; adding the normal
binding step repaired the test setup rather than weakening admission.

Verification: 106 tests pass in
`tmp/server-client-verification/server-abilities-verified/` (52 assignment, 49
history, 5 native loadout tests). Build and `git diff --check` pass, two workers,
no GUI/GPU launch. Mutation effects/counter publication, history and durable
encoding remain the next required integration, followed by profile derivation
and existing controls. This is not yet a remotely editable loadout operation.

### Server mutation integration plan (2026-11-20)

Join bounded AbilityAssignment rows to ObjectAssignmentBatch and exact changed
rows to effects. Preparation takes explicit sorted owner grants, validates the
whole-loadout revision/value, stages reserved revision inserts/updates in the
existing ledger, and passes native rows to the mixed token. No-op rows do not
increment versions; exhaustion rejects changed rows. Publication merges reserved
sorted counters only after native success. History and wire/durable packing must
reject this partition explicitly until implemented, so no caller can silently
lose loadout effects. Focused tests will cover mixed commit, denial, stale values,
version conflicts, no-op, exhaustion and unsupported serialization. Cost is linear
bounded copies plus logarithmic ledger lookup; no new authority table or profile
names in the common path.

### Server mixed mutation/revisions implemented (2026-11-20)

AbilityAssignment now participates in explicit-grant mixed preparation. The host
checks the retained whole-loadout revision and exact expected rows, stages only
changed effects with consecutive versions, passes owned rows to the native mixed
token, and publishes reserved counter updates/inserts after native success. No-op
rows retain the revision, exhausted changed revisions reject, and inserted owner
counters merge into the sorted shared ledger. Native preparation still enforces
canonical rows, aggregate row bounds and the combined 16-owner bound.

The temporary integration boundary is explicit: history admission and forward/
reverse effect packing reject nonempty loadout partitions; wire intent/capture
validators reject them before encoding. Thus neither persistence nor transport
can silently omit a newly supported native partition. These rejections are to be
replaced by the next history/format implementation, not left as completed scope.
No production client currently grants or submits these mutations.

Four new tests cover primitive+loadout commit with exact effects, explicit grant
denial, captured revisions/no-op/removal, conflicting versions/values and invalid
rows preserving a prior token, exhaustion, sorted merging alongside an exhausted
owner, and non-destructive rejection by unsupported wire/effect packing.

Verification: 147 tests pass in
`tmp/server-client-verification/server-ability-mutations/` (56 assignment, 49
history, 37 durable-operation, 5 native). Relevant target builds with two workers;
`git diff --check` passes. No GUI/GPU run. These tests prove native authority
integration; they do not yet prove durable loadout commit, personal undo or class
lifecycle UI. Those remain required next work.


### Checked loadout effect packing (2026-11-20)

Forward/inverse packing now preserves complete loadout rows and accepted slot
versions. It reuses native canonical-row validation rather than duplicating
profile policy. Metadata validation performs no object lookup or mutation;
owner handles are checked structurally, with authority remaining at admission.
Inputs are capped at 16 owners and 1024 combined before/after rows. Both sides
must be canonical, differ, and carry a consecutive revision transition.
Duplicate owners, invalid row domains, excess rows and excess combined mutation
owners reject the complete batch without replacing output. Read-dependency
owners also participate in the combined bound.

Cost: linear row validation and bounded owned copies on the server CPU; no
performance claim or benchmark was added. The simplification reuses the native
validator and existing forward/reverse path, with no new protocol format.
History and wire admission still reject loadouts. Durable operation capture now
has its own explicit rejection so successful effect packing cannot cause a
loadout partition to be silently omitted from the journal.

Verification: two-worker target build and all 147 focused tests pass in
`tmp/server-client-verification/ability-effect-packing/` (56 assignment, 49
history, 37 operation, 5 native). The updated assignment case checks exact
forward/reverse values and versions, invalid revisions/domains/duplicate owners,
output preservation and durable/wire rejection. No GUI/GPU checks. Durable
loadout records, history integration and class lifecycle controls remain open.

### Durable loadout format implementation contract (2026-11-20)

Tier 1 step within this Tier 2 migration: extend existing RNOP codecs with v11,
retaining v1..v10 bytes. Input is stable owner indices plus complete canonical
before/after native loadout rows; output is owned bounded binary records. Common
case is a small loadout (the earlier corpus had 665/822 empty); accepted limits
remain 16 owners and 1024 combined rows. Static format metadata changes only by
version; row values change on accepted edits. No live handles or profile names
are interpreted as policy. Cost is linear validation/copying, 24 value bytes per
row plus counts and owner indices, paid on the server CPU/disk. No latency claim.

Reuse native validation and current Writer/Reader budgets. Append the section
instead of inventing another envelope. Reject malformed domains/order, duplicate
owners, no-ops, oversized inputs, exclusive-family mixtures and truncation with
unchanged output. Codec support alone must not allow incomplete recovery:
capture, replay and checkpoint paths explicitly reject loadouts until their
integration is implemented. Done for this format step means exact round trips,
malformed/truncated atomic rejection and older-format regression tests pass;
production durable authoring remains a subsequent required gate.

RNOP v11 codec implementation is now present. It appends owner-indexed exact
loadout rows after all prior sections, while older versions keep their encoding.
The native row validator is reused for canonical ordering, domains and duplicate
slot rejection. The reader enforces the shared before/after bound before row
allocation. Nonempty loadouts cannot accompany placement/tile/membership records.

Verification: target build passed with two workers; 148 tests passed in
`tmp/server-client-verification/ability-durable-codec/` (38 operation, 56
assignment, 49 history, 5 native). New coverage verifies all six row values,
UINT32_MAX flags, empty-slot ability -1, both insertion/removal directions,
every truncation offset, invalid owner/domain/order/duplicate/no-op/size cases
and unchanged outputs on failure. Existing format tests remain green. Capture,
replay and checkpoint integration still reject loadouts explicitly; the codec
alone is not evidence of crash-safe class lifecycle editing. No GUI/GPU run.

### Loadout durable capture/replay integration contract (2026-11-20)

Reuse the existing stable owner table, identity resolution and mixed native
preparation. Capture maps accepted effect owners to path/UUID targets without
publishing. Replay resolves those targets, obtains current whole-loadout revision
counters, retains the recorded before/after values, and derives explicit grants
only for trusted recovery. Loadout owners participate in exact storage-path
validation. Work is bounded by 16 owners/1024 rows, with linear row copies and
existing owner lookups; no performance claims. Errors preserve prepared output
and native state. Verify fresh-handle replay, exact values and rejection of a
second replay with mismatched expected state. Checkpoint integration remains
explicitly blocked until native JSON overlays are implemented.

Capture and trusted replay now support loadout records. Capture stores accepted
values under the existing stable owner table; replay resolves UUIDs, reads the
current loadout revision and prepares exact recorded expectations with explicit
recovery grants. Storage path validation includes ability owners. Checkpoint
integration remains blocked explicitly, so production commits cannot silently
save an incomplete native document.

Verification: two-worker build and 149 focused tests pass in
`tmp/server-client-verification/ability-durable-replay/` (39 operation, 56
assignment, 49 history, 5 native). The new test captures and encodes an effect,
restarts the fixture with a different live handle, replays by UUID, checks exact
rows/flags, rejects a repeated replay, and applies the inverse back to empty.
This is in-process service/identity recovery evidence, not a child-server crash
acceptance test. Checkpoint overlays, personal history and class lifecycle UI
remain unfinished; no GUI/GPU checks were run.

### Loadout checkpoint integration contract (2026-11-20)

Extend existing staged source overlays, not filesystem writes during admission.
Input is validated durable loadout rows plus resolved owners and retained native
JSON sources; output is a prepared checkpoint update. Check current native rows
against expected (or desired for post-publication replay), then replace only
components.ability_loadout with the desired rows. Extract the existing six-column
native serializer into a span transform so checkpoints and normal saves use one
format implementation. This copies bounded rows into JSON on the server CPU;
allocation/serialization cost is linear and not benchmarked. Source documents
and prior prepared updates stay unchanged on mismatch/allocation failure. Test
insert/remove, exact flags, rollback, staged publication and post-publication
cold overlay agreement. Personal history remains a separate unfinished gate.

Checkpoint implementation and verification (2026-11-21): the source overlay now
compares complete native loadout rows before staging components.ability_loadout.
Normal saves and overlays share serialize_ability_rows, accepting an explicit
span without consulting live state. Empty desired rows serialize as an empty
array. The existing staged reservation/publication machinery is unchanged.

Two-worker build passed. 172 tests pass with zero failures in
`tmp/server-client-verification/ability-checkpoints/` (72 checkpoints, 39
operations, 56 assignments, 5 native). The new checkpoint case verifies exact
six-field JSON, UINT32_MAX flags, unchanged sources before publication, invalid
expectations retaining a prior prepared update, agreement with post-publication
recovery overlays, and removal to empty. `git diff --check` passes. These are
CPU/component checks; personal history, class lifecycle controls and real
child-server crash acceptance remain required. No GUI/GPU run.

### Loadout personal history contract (2026-11-21)

Extend existing history partitions with whole-owner loadout revisions. Inputs
are admitted bounded effects and explicit ability owner grants; output is a
prepared history/native transaction. Retain exact rows and revision guards;
sort owner indices once for matching/rebase, include row capacities in bounded
history accounting, and include owners in retirement. Own-stream inverse chains
may rebase only on exact value continuity; other streams never receive guard
rebases. Missing grants and changed whole-loadout revisions reject undo/redo
atomically. This reuses the existing sorted merge algorithm, with bounded copied
row payloads; no unmeasured speed claim. Verify own-chain undo/redo, revoked
grants, cross-stream conflict and owner retirement before enabling durable
history capture. Durable history must explicitly reject loadout partitions until
its guard/envelope representation is extended.

Personal loadout history is now integrated with the existing owner revision
partition, exact inverse values, sorted slot matching, own-stream guard rebases,
retained-byte accounting and owner retirement. Explicit grants are passed through
both initial edit preparation and compensations. A different stream's accepted
loadout change does not rebase the first stream, so undo conflicts as required.
Durable history capture rejects nonempty loadout effects explicitly until guard
serialization and recovery are implemented.

Verification: two-worker target build passed. 150 focused tests pass in
`tmp/server-client-verification/ability-personal-history/` (50 personal history,
39 operations, 56 assignments, 5 native), plus 18 durable history regressions in
`tmp/server-client-verification/ability-history-compatibility/`. The new personal
history case covers two edits, chained undo/redo, exact flags, grant revocation,
cross-stream conflict without clobbering values, memory charging and retirement
of all three entries. No GUI/GPU checks. This does not yet establish durable
history after process restart or enable class lifecycle controls.

### Loadout durable history envelope contract (2026-11-21)

Append ability revision columns to RNHS/RNHI v11, after dependency columns,
using existing bounded metadata and exact inverse records. RNHS adds count at
112 (116-byte header), RNHI at 60 (64-byte header); <=16 owner revisions. Older
versions keep their bytes. Include the new header/column in exact rebase offsets,
retirement expectations and byte accounting. Validate column/effect agreement.
This is bounded linear encoding plus existing history patching, no new live
identity layer. Tests inspect fixed offsets independently and exercise own-chain
rebase plus retirement. Important limit: existing durable history envelopes are
not a production restart-restoration decoder for the live undo stack. That
broader acceptance remains unproved; do not describe this step as restoring undo
after restart. Replay of accepted mutation values is separately implemented.

RNHS/RNHI v11 loadout history envelopes are implemented. They retain exact
RNOP records, active guards and before revisions; same-stream rebases and
retirement compare the corresponding complete metadata. Header and guard-column
budgets include abilities. The temporary durable-history rejection is removed.

Verification: target build and 164 tests pass in
`tmp/server-client-verification/ability-durable-history/` (19 durable history,
50 personal history, 39 operations, 56 assignments). The new independent-offset
test checks v11 counts/headers/values, original inverse bytes, chained undo guard
patches and exact retirement expectations. Existing versions remain covered by
regressions. This is durable envelope encoding evidence, not restoration of a
live undo stack after process restart. No GUI/GPU runs. Profile-derived class
lifecycle effects, wire admission and actual controls remain unfinished.

### Profile-derived loadout cleanup boundary (2026-11-21)

Observed local class edits remove only sources absent from the complete final
class candidate; class swaps retain both sources. Keep that rule in NWN profile
code. The native preparation input will be bounded `(owner, source)` removal
rows emitted by trusted profile preparation, not client-selected deletions.
Owners must come from admitted primitive write owners before this native
transform is called. Native code does not inspect class/schema names.

The reusable batch transform captures exact current loadouts once for sorted
unique owners, then filters desired rows by source, preserving every other
column and canonical order. Output contains complete owned before/after rows for
existing CAS, inverse history and journal paths. Cap input at 1024 removal rows
and 16 owners; reject negative sources, duplicate pairs, invalid owners and
native capture limits without replacing output. Missing sources are no-ops.
Cost: bounded sort of removal pairs and linear row filtering with binary lookup;
no performance claim. This removes C++ NWN policy and avoids shipping derived
cleanup from clients. It does not replace the required profile adapter/admission
integration. Tests must prove exact retention, multiple owners, no native writes,
empty inputs and atomic rejection.

The native source-removal capture transform is implemented. It sorts bounded
owner/source pairs, captures unique owners once and filters only matching source
rows. Native state is untouched until the existing prepared publication path is
used. Profile/admission integration is still required; no client can submit this
helper's input through the current protocol.

Verification: two-worker build passed after correcting an empty-handle assignment
in the new test. 171 tests pass in
`tmp/server-client-verification/ability-source-removals/` (7 native, 56
assignment, 50 personal history, 19 durable history, 39 operations). New tests
cover multiple owners, absent sources, exact retained rows, unchanged native
state during capture, later prepared publication, duplicate/negative/invalid
owner/oversized rejection preserving output, and empty input. No GUI/GPU run.

### Primitive profile preparation adapter contract (2026-11-21)

Optional `prepare_primitive_assignments` hook receives the same thirteen copied
candidate columns as primitive validation, but returns a typed Preparation:
status/diagnostic plus parallel integer arrays `rows` and `sources`. Each output
row indexes a primitive **write** candidate; read-only dependencies cannot confer
cleanup authority. C++ maps that index to its live owner, rejects negative sources,
duplicate owner/source pairs, mismatched arrays and >1024 outputs, then publishes
owned removal rows atomically. The selected profile cannot name an unrelated
owner through the result. Native admission still checks grants and CAS.

Reuse candidate packing/validation for both hooks via one internal runner; no
second schema-name lookup pipeline. Missing preparation hook produces no derived
effects. Scripts run only before native prepared tokens. Cost is the existing
bounded VM argument copy plus bounded integer result decoding/sorting, paid on
the server CPU. No new wire opcode or performance claim. Independent-profile
tests must cover copied inputs, output mapping, typed rejection and malformed
result atomicity; NWN source selection and production admission follow.

The optional primitive preparation hook is implemented with shared copied
candidate packing. `core.replication.PrimitivePreparation` is a reflected
script-owned result (no duplicate registered native layout); output columns
reference write-row indices and source IDs. C++ validates limits, matching
columns, live write owners and duplicate pairs before replacing caller output.
Existing missing-owner conflict classification is preserved.

Verification: two-worker build and 142 tests pass in
`tmp/server-client-verification/primitive-preparation-verified/` (132
profile/schema/assignment regressions, 3 NWN primitive policy, 7 native loadout).
The independent-profile preparation test verifies copied columns, exact owner
mapping, dependency-row rejection, duplicates, negative source, mismatched and
oversized columns, out-of-range indices, typed policy rejection and output
preservation. Initial checks exposed and fixed an inappropriate native-result
annotation and a catch handler that overwrote missing-owner conflicts; failed
runs are retained in sibling evidence directories. `git diff --check` passes.
NWN's preparation hook, server admission consumption and class controls are not
yet implemented. No GUI/GPU checks were run.

### NWN class preparation rule implementation (2026-11-21)

For each creature with a class-ID write, build the complete candidate using all
class-ID and class-level writes for that owner. Reuse can_set_class_slots for
valid class IDs, levels, empties and unique class ownership. Compare each changed
slot's current class source against all final candidate class IDs; emit a removal
only if that source disappears. Empty-slot additions and swaps emit none. The
output points back to an admitted class-ID write row. No native loadout writes or
client-derived cleanup. Existing validation continues rejecting class-ID edits
until server admission consumes the derived effects. Test candidate validity,
removal/replacement/addition/swap, exact source output and no native mutation.

NWN now exports primitive preparation through its selected profile. It uses the
existing class-slot policy and derives source removals from the complete candidate,
including sparse slots and swaps. Generic C++ contains no NWN class names or
class-to-loadout rule. Class-ID mutation validation remains gated until admission
consumes these results atomically.

Verification: build and 143 tests pass in
`tmp/server-client-verification/nwn-class-preparation-fixed/` (4 NWN primitive
policy, 132 profile/schema/assignment, 7 native). New NWN coverage checks removal,
replacement, swap retention, empty-slot addition, invalid incomplete removal,
duplicate-class rejection, exact source selection and unchanged serialized native
state. Initial script compilation exposed unsupported nested-index syntax;
named intermediate indices fixed it, matching existing policy style. No GUI/GPU
run. The next required integration is server admission consumption, followed by
received class lifecycle controls and connected/crash acceptance.

### Atomic profile effect admission contract (2026-11-21)

After primitive grants/schema admission, shared policy packing validates the
candidate and derives bounded removals. The combined object route captures exact
native removal rows, attaches current loadout revisions and admits those derived
owners from the already-admitted primitive write owner set. Explicit caller
loadout rows still require their own grants; when they overlap derived cleanup,
require exact before/after agreement (important for redo). Merge only distinct
owners and retain all existing mixed owner/row caps. Primitive-only preparation
rejects nonempty derived effects rather than silently dropping cleanup.

Run all profile VM work before native preparation. One mixed token owns fields,
loadouts and counters; failures publish nothing. NWN validation may then admit
class-ID candidates, while level-only edits retain their class-slot dependency
checks. Cost includes validation and preparation hook argument copies; this is
not claimed as optimized. Reuse existing packed candidate builder and transaction
publication, no class-specific wire/C++ schema recognition. Verify actual NWN
class removal plus loadout cleanup in one history transaction and exact undo.

Atomic combined admission is implemented. Shared primitive admission now obtains
profile-derived removals after validation, and primitive-only admission rejects
required cleanup. Combined preparation captures exact native rows, retains
explicit grant checks, merges derived owner revisions, and requires exact
agreement when history-provided loadout rows overlap cleanup. The existing mixed
native token publishes class fields, loadouts and counters together. NWN now
accepts valid lifecycle candidates while preserving class-slot dependencies for
level-only edits.

Verification: two-worker build and 301 tests pass in
`tmp/server-client-verification/class-admission/` (5 NWN primitive policy, 56
object assignments, 50 personal history, 19 durable history, 39 operations, 132
profile/schema/propset regressions). The new NWN test rejects a primitive-only
bypass, prepares removal without changing live loadout state, publishes class
removal plus selective cleanup, then undoes/restores and redoes exact rows and
class fields through personal history. This is native admission/history evidence,
not yet connected-client or actual child-server crash acceptance. Production
history grant routing and received lifecycle controls remain required. No GUI/GPU
run. A missing header forward declaration found during build was corrected.

### Production compensation authority (2026-11-21)

The host derives ability grants only from retained compensation entries whose
ability owner also appears in that entry's primitive effects. This authorizes
restoration of an existing coupled effect, never arbitrary client loadout writes.
The combined compensation path still re-admits every primitive field against
current grants before touching loadouts, so revoked edit authority rejects the
whole undo. No new general ability permission is added to peer grants. Include
ability owners in changed-owner collection and exclude ability effects from the
spatial-only publication optimization. Verify real coordinator commit, denied
undo, authorized undo/redo and exact checkpoint JSON under an independent profile.

Production host compensation now derives loadout restoration grants from retained
coupled primitive effects. Current primitive permissions are still required by
normal compensation admission. Ability owners participate in change notification
and checkpoint source collection, and mixed ability effects cannot use the
spatial-only publication optimization.

Verification: two-worker transport target build passed, including the server
executable and affected client-core dependencies. 47 tests pass in
`tmp/server-client-verification/ability-host/` (1 new independent-profile host
case plus 46 authoring/bootstrap regressions). The new case commits derived
cleanup through the production coordinator, checkpoints exact retained rows,
rejects undo with revoked primitive grants, then checkpoints authorized undo and
redo. Native values and disk JSON agree. This is in-process production coordinator
evidence, not the still-required received Classes control or child-server crash
acceptance. No GUI/GPU process launched.

### Received class removal controls (2026-11-21)

Tier 1 implementation: reuse `BrowserIntegerEdit` batches and the current Classes
record adapter (`browser_classes.cpp`), presentation and click validation
(`creature_workbench_view.cpp`). The profile projects a `removable` boolean by
validating the complete candidate class slots; the client does not infer removal
permission from level editability. One click emits two compare-and-set writes
(class ID to -1, level to 0), with no redundant read dependency. The host retains
all authority and derives loadout cleanup through the existing preparation hook.

Input is a bounded received class-row page (NWN has eight slots), stable schema
IDs and volatile publication/values. Output is an owned pending batch; reject
stale publication, changed values, missing capability or concurrent pending edits.
Cost on desktop CPU: one row scan and two small vector entries per gesture; no
native client Creature, new protocol or per-frame work. Existing server policy
validation is reused for the removal flag; no measured latency claim. Preserve
local controls. Done evidence: received projection and synthetic click tests verify
exact paired writes, disabled policy, stale rejection and no local object creation;
connected removal and graphical acceptance remain separate required checks.

Received removal implementation and verification: the profile projects a removal
candidate's validity; the client resolves the existing schema/field bindings,
enables Remove only for eligible rows, and queues paired expected/current values
without constructing a local Creature. Publication, capability and value changes
invalidate the pending gesture. Existing level-only behavior and local controls
are retained.

Two-worker client/main-test and targeted-server builds passed. **27 focused tests
pass** in `tmp/server-client-verification/class-removal-connected/`: 19 received
Classes, one click test (now also testing paired removal and stale/disabled
rejection), two actual owned-server tests, and five NWN profile/admission tests.
The connected cases cover blueprint and CAF-child creatures, class removal via the
received button, server undo/redo, and exact final native JSON preserving the other
class's loadout while deleting the removed class's loadout. Their existing clean
restart and level-edit checks also pass. The profile's invalid-class fixture now
proves only removing the invalid slot produces a valid complete candidate.

Limits: these connected tests deliberately reacquire their root/CPU scene on
refresh and do not prove flicker-free rendering. They do not test class-removal
SIGKILL recovery or history restoration after restart. No GPU/GUI was launched.
Received add/replace, console removal routing and remaining connected acceptance
are still required. No new wire format or arbitrary client loadout authority was
introduced.

### Console removal routing (2026-11-21)

Tier 1: route `object.creature.remove_class <slot>` through the existing received
Classes command callback and click executor, like level adjustments. Input is one
integer slot from console; output is the same two-row CAS batch as the button.
Reject wrong command IDs/arity, malformed or missing slots, unavailable server
selection and pending edits before native fallback. Cost is a bounded row scan per
command, no new wire or persistent state. Retain the current callback name until
add/replace completes the shared Classes command interface. Verify invalid inputs,
no-server denial, and actual placed-creature console removal/undo/redo/save while
the blueprint case continues to exercise pointer removal.

Console routing implemented and verified: the existing Remove Class command now
has server-authoring routing and uses the same received Classes executor as the
button. Invalid command IDs, wrong arity, malformed/negative/unavailable slots and
an unattached server reject. Three focused tests pass in
`tmp/server-client-verification/class-removal-console/`, including actual placed
creature console removal/undo/redo and exact saved JSON; the blueprint case keeps
pointer removal coverage. Two-worker incremental build and whitespace checks pass.

Next reuse discovery: `workbench_choices.hpp` already defines server-projected
options backed by flat integer assignment batches; `browser_details.cpp` owns
asynchronous acquisition for Details choices. Existing Classes combobox code in
`object_workbench_view.cpp` still reads native slots and uses
`ToolsetBackend::load_creature_class_choices`. Adapt received Classes to the
existing choice records and combobox, checking option/row bounds and lifetime
before selecting the exact integration. Do not create local Creatures or source
class policy from client-installed tables. Add/replace and connected acceptance
remain incomplete.

### Server-authored class choice batches (2026-11-21)

Tier 1 foundation for the existing chooser: reuse the nine-column IntegerChoice
record and `build_workbench_choices`, not a class-specific wire format. Selected
profile input is (Creature owner, property=slot+1), with eight NWN slots. Output is
options containing two assignments (class ID and level). Option zero retains the
current values, including an empty slot; positive keys are opaque to the client.
The profile enumerates its existing blueprint class choices, excludes the current
class and invalid complete slot candidates, and supplies level 1 for empty slots
or the existing level for replacement. Bounds, labels and sources remain profile
facts. Reject invalid owner/property/arity, mismatched batches and malformed slot
pairs. Server admission remains final authority; displayed choices are not grants.

Cost: per menu, one profile class catalogue enumeration and bounded full-slot
validation per candidate (eight slots); returned records scale with available
choices, two rows each. Desktop client resolves schema fields once per returned
row, owns the flat rows until menu retirement, and does no native lookup. No
performance claim. The existing adapter's 128-row aggregate cap incorrectly
conflates menu size with assignment batch size; use the already validated bounded
record row/byte limits for the menu and retain 128 assignments per option. Existing
record paging handles larger menus. Verify real profile replacement/addition
pairs, duplicate exclusion, malformed selectors and decoding without live client
objects, plus a multi-page menu. UI acquisition/combobox wiring follows and remains
required before add/replace is claimed usable.

Server choice provider implemented: `authored_creature_class_choices_v1` uses the
existing nine-column choice contract and selected profile slot policy. Empty
slots produce level-1 additions; replacement retains level and excludes classes
assigned to other slots. An unchanged option preserves the current values. The
client adapter now accepts bounded multi-page menus while retaining the per-option
128-assignment limit. UI acquisition/combobox wiring remains open.

Verification: **146 tests pass** (9 client choice tests in
`tmp/server-client-verification/class-choice-records-import-fixed/`, plus 132
profile/schema/assignment and 5 NWN policy tests in
`tmp/server-client-verification/class-choice-records-regressions/`). Real profile
records roundtrip over the wire and decode after destroying the native Creature;
exact before/after pairs, duplicate exclusion, invalid slots and a 65-option,
130-row menu are covered. Existing sound-choice tests remain green. The initial
test fixture hit an incomplete-type overload issue; it now uses explicit native
component/propset JSON APIs. Initial profile startup rejected qualified struct
construction in generic array push; using the existing direct type-import syntax
resolved it. No compiler or wire rewrite and no GUI/GPU launch. Add/replace is not
yet exposed to users.

### Explicit class-slot chooser metadata (2026-11-21)

Tier 1 input-contract extension for add/replace controls. Replace the toolset
Classes record declaration with v2: enumerate every profile slot, including
(-1,0) empty pairs, and provide choice source/property/current on each row. This
avoids inferring vacant slots from omitted assigned rows and supports creatures
with no classes. The client partitions one complete bounded record batch into
visible assigned rows and hidden available slots; both retain exact bindings.
Validate pair consistency, unique slots across both partitions, choice provider
signature/owner/selector and existing schema bounds before publishing. Unknown
or malformed metadata rejects atomically. Existing generic choice records and
manifest discovery are reused; no protocol structs or native client owners.

Desktop cost: one bounded pass, two owned vectors and field-name lookups during
record installation, no per-frame reflection. Static profile schemas and volatile
slot values share the existing publication lifetime. The local class presentation
continues to populate assigned rows only. Verify sparse/empty partition, invalid
pairs, independent-profile metadata and actual NWN v2 records before wiring UI.

Chooser wiring: reuse the single existing VirtualComboBox and Details-owned
asynchronous choice acquisition, selecting either a Details row or a Classes slot.
The Classes popup leases its class publication as well as owner/tab/session; queued
batches retain that lease after popup close. Add Class anchors to the first explicit
available slot; replacement anchors to the occupied row. Received option batches
are checked against both original class fields before queueing. No local native
lookup, automatic selection, or parallel popup state. A cold linear slot lookup
returns a non-owning row pointer only during a synchronous UI call (bounded record
rows; no pointer retained across publications). Loading/error status stays inside
the existing popup. Verify input, acquisition, invalidation and actual commit paths;
headless evidence does not establish graphical acceptance.

Connected chooser acceptance exposed two integration faults: installing choice
records retired the Classes record interest unless explicitly retained, and exact
replacement undo disagreed with freshly derived cleanup when the original file
already contained ability data for the replacement class. Use the existing one-
sibling retention API. For compensation, distinguish trusted retained-history
batches from new edits inside server admission (never a client/wire option).
Revalidate profile primitive policy, current grants, exact values and revisions;
when recorded loadout effects exist, restore those exact effects instead of
requiring a new cleanup result to equal the inverse. If inverse cleanup would
change a loadout absent from the recorded effects, reject as a conflict rather
than inventing an undo mutation. New edits still require derived/explicit effects
to agree exactly. Verify retained original data through connected replacement
undo/redo and denial of unrecorded later ability cleanup.

### Connected chooser acceptance (2026-11-21)

Add Class and Change Class now use the existing popup with server-projected options.
Actual child-server tests pass blueprint and UUID-bound placed-creature additions,
replacement, undo/redo, clean restart and exact saved class/loadout JSON. They also
retain the prior level/removal checks. Evidence: two connected cases in
`tmp/server-client-verification/class-chooser-noop/`; 179 policy, received UI,
assignment, history and authoring checks in
`tmp/server-client-verification/class-chooser-regressions/` (181 total).

Compensation restores recorded effects while rechecking current authority and
values. Source-removal capture also returns unchanged rows; admission skips those
before checking for unrecorded compensation effects. The regression uses the
actual history receipt and proves later unrecorded ability changes reject without
mutation. Initial runs exposed sibling-interest retirement, inverse cleanup
disagreement, no-op rejection and a hardcoded test transition; these are resolved
by the checks above. `git diff --check` passes. No performance claim.

Limits: connected tests explicitly reconstruct the root/CPU scene for refresh;
they do not establish flicker-free in-place graphical refresh. No GPU launch.
Connected lifecycle crash recovery and independent-client acceptance remain
separate gates; both Add Class and Change Class console routes are verified below. The ability-loadout implementation is
still a specialized C++ schema; completing this UI does not complete generic
record-valued collection authoring or the full editor plan.

### Received Change Class command routing (Tier 1, 2026-11-21)

Input: existing `set_class <slot> <id>` command strings and one bounded received
Classes publication; output: one generic integer identity assignment plus a level
read dependency. Typical command affects one slot; batch admission is unchanged.
Parse complete nonnegative int32 values, require occupied received slot and choice
metadata, active matching tab/context and idle authoring. Unknown slots, overflow,
pending work and stale publications reject; unchanged identity returns no-op.
Server profile validates class rules, with no client table lookup.

Reuse existing command handler and publication checks rather than inventing a
wire opcode or loading a native Creature. Desktop cost is one bounded row search
and two owned field rows per command; no performance requirement or claim. Verify
malformed/stale/busy inputs without a client Creature, then actual console commit,
undo/redo and saved JSON for a placed creature. Existing popup continues covering
blueprints. Add Class no-argument random local behavior needs chooser integration
and remains a separate UI route; do not copy that random selection to the server.

Change Class console routing is implemented and verified: the existing command
submits one received identity field plus a level dependency, retains the current
publication, and never loads a local Creature. Three focused tests pass in
`tmp/server-client-verification/class-set-console/`: synthetic malformed/busy/stale
checks plus blueprint popup and placed-creature console commit, undo/redo, clean
restart and exact saved JSON. Build and `git diff --check` pass. The Add Class
no-argument console route still needs integration with the existing chooser.

### Add Class command opens existing chooser (Tier 1, 2026-11-21)

The no-argument command consumes the active received Classes snapshot and its
first explicit available slot, then opens the existing rendered Add Class control
through the same combo capture/apply functions. It does not pick a random class,
write any field, load a local Creature or invent a new protocol. Reject arguments,
missing/stale view, absent DOM anchor, unavailable slots and pending authoring.
An accepted command reports chooser opened; only option selection queues a batch.
The application binds after its single document is created (document lifetime
exceeds command use). One UI action is a true singleton; admission remains batch.
Cost is a bounded snapshot lookup and existing popup state update on the desktop.
No performance claim. Verify synthetic rejection/no-mutation, then actual placed
creature console-open -> server choices -> selected add -> undo/redo -> saved JSON.
Blueprint tests retain the pointer-open path.

Add Class console integration is now implemented. Server-owned commands open the
existing received chooser and report success without queuing a mutation; choosing
an option uses the existing guarded integer batch. The application binds this
handler after the document is created. The backend binding is named
`bind_server_class_commands` to cover add, replace, remove and level adjustment.
Three focused tests pass in `tmp/server-client-verification/class-add-console/`: a
synthetic no-native-owner UI case checks unavailable/invalid command rejection,
and connected blueprint/placed-creature cases cover pointer/console opening,
server choices, commit, undo/redo, clean restart and exact saved class/loadout JSON.
Build and `git diff --check` pass. No GPU launch or performance claim. Earlier
notes marking Add Class command routing open are superseded by this evidence.

### Class replacement crash acceptance (Tier 1, 2026-11-21)

Extend the existing real-child recovery fixture with an explicit replacement case
(class 10 -> 2 at level 20) and three loadout rows from sources 2, 4 and 10.
Input is one native CAF with a UUID-bound creature and a separate decoy CAF to
force handle changes. Submit one identity-field write with a level dependency;
the selected profile derives cleanup. Kill only the fixture's child after durable
acknowledgment and before file checkpoint, assert original source bytes remain,
restart and recapture the new identity/unchanged level, then cleanly stop and
compare exact JSON with only source-10 ability rows removed. Decoy and unrelated
source fields must remain unchanged. Reuse the existing fixture rather than a
second transport harness; use an explicit case enum for feats/level/replacement.
Cost is three small child-process scenarios in the headless test suite; no
production data-layout change or performance claim. This proves recovery of the
accepted replacement, not live undo-stack restoration after restart or graphical
refresh.

Crash verification passes: two class cases (level and replacement/cleanup) plus
the shared feats recovery regression, three tests in
`tmp/server-client-verification/class-replacement-crash/`. Replacement was durably
accepted while the CAF still contained the original bytes; SIGKILL/restart changed
the live ObjectHandle, recaptured class 2/level 20 through UUID rebinding and wrote
exact expected native JSON on clean shutdown. Sources 2/4, unknown source fields
and the decoy file survived unchanged; only source 10 was removed. Build and
`git diff --check` pass. Independent clients and graphical acceptance remain open.

### Independent-client class replacement acceptance (Tier 1, 2026-11-21)

Reuse the two-peer feats fixture as a shared test helper with explicit class mode.
Two separate connections/caches/streams subscribe to the same two-creature CAF.
Each captures both identity slots and level dependencies, then writes a different
creature using its original baseline. Both replacements must commit despite a
shared file; peer A undo/redo must preserve peer B, and B's stale write to A's slot
must reject. Exact final native JSON must preserve unrelated loadout rows while
removing each replaced class's source rows. Clients reacquire invalidated views;
this is protocol/state evidence, not two-workbench in-place refresh acceptance.
Cost: one additional small child-server scenario, shared existing harness and
bounded two-owner field rows. No production behavior change or performance claim.

Independent-client protocol/state acceptance passes: class replacement and feats
shared-harness regression, two tests in
`tmp/server-client-verification/class-two-client/`. Distinct sessions, caches and
streams edit different creatures in one CAF using original field baselines; both
commit. Peer A undo/redo leaves B's result intact, and B's stale write to A rejects.
Both peers recapture the expected authoritative identities, and exact final native
JSON preserves unrelated rows while removing both replaced sources. Build and
`git diff --check` pass. This closes the two-peer admission/history gate, not the
two-workbench graphical/in-place-refresh gate; the harness reacquires views.
