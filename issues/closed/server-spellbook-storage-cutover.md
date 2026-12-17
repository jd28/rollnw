# Single-authority spellbook storage cutover

> **Closed 2026-12-16.** The profile record store replaced native ability storage. The plan records 270 passing cases and the follow-up journal recovery checks. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Tier 2. Implementation design, 2026-11-21. Parent:
[record collections](server-record-collection-authoring.md). This is unfinished
migration work within the existing server-client objective, not another milestone.

## Frame and actual boundaries

Replace the native ability-loadout store with a profile-owned flat record array.
Preserve working class edits, old CAF/UTC data, legacy GFF asset reads and accepted
journal recovery. Do not introduce a mirrored live component or rewrite every
project file at startup. Plan B on incompatible data is a contextual startup/load
failure before publication, retaining the original files and journal.

The current storage has six numeric columns. Old flags accept all u32 values;
Smalls integers are i32. The existing profile converter preserves the flags bit
pattern and maps source/tier/slot/ability/modifier to
class_id/spell_level/slot/spell_id/metamagic. The scan and tests are recorded in the
[parent evidence](server-record-collection-authoring.md#profile-owned-legacy-spellbook-conversion-2026-11-21).

The common case is an acquired creature with an absent or small collection; the
observed maximum is 199 rows. This is observed size, not a declared format limit.
Schemas are stable per Runtime generation; rows change on gameplay and authoring
operations. Persistence format compatibility is cold work; gameplay reads must
remain ordinary propset array reads with no JSON conversion or metadata lookup.

## Patterns and conventions found

- `serialization/component_propset_json.cpp` writes native components, then
  reflected propset sections; loading follows the same two stages. Its interface
  promises no NWN policy dependency. Keep that promise.
- `smalls/runtime.cpp` registers native profile support during service startup,
  selects `<configured-root>.propsets` and `<configured-root>.profile`, and owns
  generation-scoped metadata. Profile selection is explicit configuration, not a
  heuristic over resource names.
- `profiles/nwn1/spellbook_migration.cpp` already owns the checked legacy row
  conversion. Do not duplicate its numeric/domain/duplicate logic in the server.
- `server/workspace_recovery.cpp` verifies original file digests, loads objects,
  stages checkpoint sources and replays durable operations. Replacing bytes before
  its digest check would incorrectly change the journal's external-write baseline.
- `server/workspace_checkpoints.cpp` keeps source JSON separate from native state.
  It must normalize the acquired object's legacy section using the same adapter
  as loading, while preserving the original document digest.
- Class replacement currently derives native ability removals through
  `prepare_primitive_assignments`; that coupling must become a generic record
  effect in the same transaction, not a later script write.

## Architecture decision

One authoritative field: `nwn1.propsets.CreatureSpellbook.entries`, an array of
profile `SpellEntry` value records. Define its six i32 columns in the profile.
The flags column stores the bit pattern, not a signed numeric restriction.
Do not mark this field available to controls until its policy and compatibility
boundaries are installed.

Use an explicitly registered, selected-profile **cold archive adapter** for legacy
object sections. The core invokes a bounded batch transform and knows nothing of
spell fields. Registration belongs to profile bootstrap, alongside existing native
profile support. The callback's input is JSON object envelopes and its output is
normalized envelopes plus whether normalization occurred; it receives no server,
peer, transport, storage, or UI object. Profiles without an adapter retain ordinary
JSON loading unchanged. Do not build a plugin loader, migration graph, arbitrary
script evaluator, or persistent migration registry for this one conversion.

A callback is justified here because the old format has profile-specific validation
and ordering already implemented in C++. It is a cold, generation-bound function
pointer, not a virtual interface or pointer-heavy gameplay traversal. Introducing
JSON values into the Smalls VM solely for compatibility would be substantially
more work and is outside this cutover.

The same registered adapter must be callable by native loading and checkpoint
source preparation. The server never branches on `nwn1` or recognizes spell field
names. Original source bytes/digests remain separate from normalized owned DOMs.
Only normal accepted checkpoint publication writes the migrated representation.

## Archive transform contract

| Input case | Required result |
| --- | --- |
| Neither legacy component nor new field | Empty/default new field; no legacy state allocated |
| Legacy component only | Validate and convert all rows; remove only legacy key in normalized output |
| New propset field only | Ordinary reflected deserialization; no legacy converter |
| Both representations | Reject as ambiguous; do not pick a winner or merge |
| Empty legacy array | Normalize to an empty new array |
| Unknown legacy row fields, malformed values, duplicate keys | Reject before object/source publication, with document/object/row context |
| Other propset/component fields | Preserve exactly in the normalized DOM |

Input: <=16 borrowed object envelopes from bounded acquired documents. Output:
matching owned normalized envelopes with a changed flag. Existing source-document
byte/depth/event limits apply before copies. The whole batch preserves output on
failure and must support nested creatures in CAFs and inventories through the
existing graph traversal, not an independent whole-project scan. An implementation
must not recursively normalize the same child once in a parent and again in the
child loader.

Do not use normalized bytes as the original file digest. An original file changed
externally after acquisition must still fail the existing checkpoint CAS.

## Live and durable transforms

1. **Loading and import:** the adapter normalizes the acquired object envelope;
   propset deserialization populates the single record array. GFF import writes
   this same profile field through the profile adapter. GFF export reads it and
   reinterprets signed flags back to u32. No GFF enters modern server documents.
2. **Gameplay and local toolset reads:** `nwn1/creature.smalls` uses the profile
   record array directly. Retire `core.creature.get_ability_loadout_*` projection
   calls after their consumers move. Profile C++ GFF adapters may use checked
   reflected batch capture; no core spellbook accessor remains.
3. **Gameplay/local writes:** port current add/remove/slot operations into the
   profile using ordinary propset value-array operations. Preserve old return
   values, slot rules, ordering and readiness flags. These are profile semantics;
   do not generalize them into engine commands.
4. **Class edit preparation:** profile policy derives the affected record targets
   and candidate values from the class candidate. Pass complete expected/desired
   generic record rows through the already implemented preparation, journal,
   history and checkpoint participants. The client cannot supply an ungranted
   auxiliary edit. Validate the coupled candidate before creating native tokens.
5. **Old journal compatibility:** retain old wire decoding as decode-only
   compatibility. Convert old ability before/after rows through the selected
   profile adapter and resolve them to the canonical record field before replay.
   UUID/path rebinding and exact expected-value checks still apply. Do not rewrite
   stored request identity, accepted outcome, commit number or old history payload
   bytes merely to normalize operations in memory.
6. **New authoring:** emit only generic record effects. Migrate existing spell
   controls onto `BrowserRecordEdit`, with profile-supplied selection/policy data.
   No new spell opcode or per-widget C++ wire struct.

No persistent personal undo-stack restoration is implied. Existing retained
history bytes/outcomes remain accessible; the live stack's lifetime contract is
unchanged.

## Implementation map and build order

- Profile schema, archive adapter registration and normalization together:
  `nwn1/propsets.smalls`, `profiles/nwn1/spellbook_migration.*`, Runtime bootstrap
  metadata, `serialization/component_propset_json.cpp`, and checkpoint source
  preparation. Keep this disabled until the following readers/writers switch.
- Native/read/write cutover:
  `nwn1/creature.smalls`, `smalls/native/core_creature.cpp`, its core declarations,
  `profiles/nwn1/creature_ability_loadout.*`, `propset_gff_exporter.cpp`,
  `tools/client/object_edits_spells.cpp`, and class edits in `object_edits.cpp`.
- Coupled class edits and decode-only compatibility:
  profile primitive preparation, Runtime result decoding, `object_assignments`,
  `object_history`, `workspace_operations`, `workspace_checkpoints`, and recovery.
  Reuse generic records; remove live specialized ability grants/version partitions.
- Delete the superseded native ability component and `ObjectAbilityEdits` after
  repository-wide caller checks, rather than leaving compatibility writers active.
- Connect existing widgets through generic captures and intents; preserve layout,
  selection/publication leases, undo/redo, and authoritative refresh behavior.

These are dependencies of one cutover. Do not enable only new serialization while
old readers are live, or only new readers while old deserialization still owns
values. Intermediate work may remain unactivated, but cannot be called completion.

## Cost and simplification

Cold normalization costs a bounded object-envelope copy plus O(rows log rows)
legacy ordering and O(rows) staging. It is paid once for each acquired legacy
object/source generation, not per frame, field read or unrelated edit. Normal
reads use contiguous profile value arrays. Generic capture/commit remains bounded
by existing cells/bytes; no latency improvement is claimed without measurements.

Remove the native map/vector store, indexed native accessor calls from profile
loops, specialized live assignment partition and repeated conversion. Retain only
old-format decoding needed to protect user data. Do not retain a synchronous JSON
roundtrip in gameplay operations as a shortcut for native storage mutation.

## Acceptance and failure evidence

- Legacy-only, new-only, neither, both, empty, malformed and full-u32 flag cases;
  both representations must fail without modifying files or publishing objects.
- Placed creatures, blueprint creatures and nested acquired creatures use the
  same normalization. Unrelated JSON content survives checkpointing.
- Original digest remains authoritative after normalization; external writes
  still block checkpoint replacement.
- Existing class add/replace/remove, spell reads/writes, GFF asset import/export,
  undo/redo and class-derived cleanup preserve behavior.
- An accepted old-format journal record replays against a legacy CAF, checkpoints
  to the new representation, then survives a second restart. Idempotent outcomes
  and request identities remain unchanged. Also test a new record journal over a
  normalized legacy source.
- Two clients edit the migrated control; denial, stale values, revoked scope and
  reconnect remain safe. Graphical validation remains separately unverified until
  allowed; do not launch GUI/GPU while the desktop-freeze restriction applies.
- A repository audit finds no live `ObjectAbilityEdits` callers or native loadout
  storage. Old decoding must be explicitly identified as compatibility only.

Any stale-source loss, dual live representation, changed old outcome identity,
non-atomic class cleanup, or hidden C++ profile rule fails this design's done gate.


## Implementation evidence

The profile row and envelope adapters are implemented; see
[record collection evidence](server-record-collection-authoring.md#creature-envelope-normalization-2026-11-21).
Envelope outputs use null for unchanged and owned JSON for replacements. Caller
source-document size/depth limits remain mandatory. Selected-profile Runtime dispatch and component/propset loading/checkpoint
integration are now implemented and verified with an independent profile; see the
[parent evidence](server-record-collection-authoring.md#selected-profile-loading-and-checkpoint-dispatch-2026-11-22).
NWN registration and the single-authority storage cutover are still open.
Do not interpret adapter tests as end-to-end migration acceptance.

## Profile array operations (2026-11-22, in progress)

Implement `SpellEntry` as a profile value record and known-spell batch add/remove,
count and canonical sort in `nwn1/spellbook.smalls`. Existing native operations
(`ObjectComponentSystem.cpp:1358`) supply the parity baseline. Core array sort,
indexing and pop already provide the required mechanics; no new C++ container or
live store is needed. The caller owns the mutable array for its VM lifetime.
Add validates every request and duplicate before writing; removal preserves
unrelated rows and order. Flags preserve all 32 legacy bits.

Cost on Linux/Windows CPU: adding M requests to N existing rows scans O(MN+M²)
keys then sorts the result; removal scans O(NM) and compacts in place. These are
structural costs, not measured timing claims. The observed corpus maximum is 199
rows, not an imposed cap. No performance improvement is claimed. Admission retains
the existing bounded record/journal contracts. The implementation is staged for
the single-store cutover; no propset storage or archive registration is activated
until native readers, prepared slots, class effects and controls are converted.

Verification: native/script row parity including ordering and high flag bits;
invalid and duplicate batches leave rows unchanged. `rollnw_workspace_targets_test`
built with `-j2`; all **13 ObjectAbilities tests** passed with runner exit 0 in
`tmp/server-client-verification/profile-spellbook-operations-fixed/`. The first
run caught script initializer/loop syntax errors, corrected before the passing
run. clang-format and `git diff --check` passed. No graphical, Windows, live
spell-control or full storage-cutover acceptance is claimed.

Prepared-slot writes use the same caller-owned arrays. `set_prepared_spells`
validates all rows and duplicate keys before replacing/inserting by
(class_id, spell_level, slot); flags retain their bits. `clear_prepared_spells`
validates slot keys, then clears spell/modifier/flags while retaining slot rows.
Invalid keys reject the complete batch; missing clear targets are no-ops. Unlike
the old unchecked clear helper, a negative slot cannot accidentally clear a known
spell. Both passes scan O(NM), with set also checking O(M²) duplicate keys and
sorting once. No timing improvement is claimed. Native parity covers valid
replace/insert/clear; explicit tests cover the stricter negative-slot rejection.

Prepared-slot verification: `rollnw_workspace_targets_test` rebuilt with `-j2`;
all **14 ObjectAbilities tests** passed, runner exit 0, in
`tmp/server-client-verification/profile-prepared-spell-operations/`. The new parity
case verifies replacement and insertion, canonical order, all flag bits, retained
empty slots and untouched known spells. Invalid late requests, duplicate set keys,
negative modifiers and missing clear targets exercise whole-batch behavior.
Slot resizing, automatic empty-slot allocation and the live-store cutover remain
open. No GUI or Windows runtime check was performed.

Slot resizing/allocation implementation: `SlotCount` is a profile-local value
request (class, level, nonnegative i32 count). Resize rejects duplicate partitions
or invalid keys/counts before mutation; it compacts discarded slots, fills holes,
and sorts once. Known spells and other partitions survive. The caller must apply
its existing admission/resource budgets before requesting capacity; this does not
invent a new profile limit. Resizing uses linear compaction, then the native
baseline's slot-presence scans. Automatic allocation scans canonical rows and
reserves array indices in a temporary integer array before publishing any writes;
invalid requests or exhausted slots leave all rows unchanged. Cost is O(MN+M²N)
in the worst case for M requests/N rows, with O(M) scratch. No performance claim.
No pointer-heavy path or new live storage is introduced. Planned evidence compares
hole filling, shrinking, zero capacity and allocation order against native calls.

Slot capacity verification: the final `-j2` build and all **15 ObjectAbilities
tests** passed (runner exit 0) in
`tmp/server-client-verification/profile-spell-slot-capacity-record-writes/`.
Cases compare hole filling, automatic allocation order, shrinking and zero
capacity to native operations, and reject duplicate/negative capacity and late
allocation exhaustion without partial publication. The tests exposed a
[value-array member assignment issue](../smalls-value-array-member-assignment.md);
inputs now use whole-record replacement, as production transforms already do.
The earlier failed runs are retained. Format and diff checks passed. Live storage,
class effects, control routing, and remaining spell queries still require cutover.

Remaining query/cleanup transforms: use canonical caller-owned SpellEntry arrays
for empty-slot counts, prepared-use counts, batched first-slot lookup, clearing
prepared uses at/above a known spell's level, and removing class partitions from
staged candidates. These replace the remaining native scans when the store is
switched; class cleanup must still be published atomically with its primitive
candidate. Query misses return -1/count zero. Cleanup validates all keys before
writes; duplicate removals and missing classes are idempotent. Scratch consists
only of the batched lookup output; scans/compaction cost O(NM), counts O(N).
No new core rule identifiers or live mirrored store are introduced.

Query/cleanup verification: `rollnw_workspace_targets_test` rebuilt with `-j2`;
all **16 ObjectAbilities tests** passed with runner exit 0 in
`tmp/server-client-verification/profile-spell-query-cleanup/`. The new case compares
counts, wildcard/exact slot lookup, level-threshold clearing and class-removal
candidates against native operations. It includes missing/duplicate class removals,
negative late keys, and retained flags after rejected batches. No source files were
modified while the build/test process was live. Format/diff checks passed.

Next integration gate: replace profile primitive preparation's specialized
source-removal result with generic record candidates, then switch native loading,
GFF adapters, live callers and controls to the single reflected field. The new
array functions alone are not proof that ObjectAbilityEdits has been retired.

## Generic derived record candidates — integration design (2026-11-22)

Tier 2 continuation. This replaces the specialized source-removal result of
`Runtime::profile_prepare_primitive_assignments`; it is not another public wire
protocol. Current evidence: `core.replication.PrimitivePreparation` has only
`rows/sources`; `profile_displays.cpp` decodes those into
`ObjectAbilitySourceRemoval`; `object_assignments.cpp` captures native ability
rows and merges them with explicit/history effects. That entire chain must be
retired after the compatibility cutover.

### Patterns and conventions found

- `capture_record_arrays` already captures complete ordinary typed VM record
  arrays with reflected columns, 8192 aggregate cells and 1 MiB retained storage.
- `describe_propset_records` already establishes persistent flat record layouts.
- Profile record projections already resolve typed providers and retain returned
  arrays in `Runtime::ScopedRoots` until capture completes.
- Combined admission already prepares generic record effects, assigns field
  revisions, journals them, and records inverses. Reuse that path.
- Primitive preparation currently maps only admitted write rows to owners; read
  dependencies must never become a way to grant an unrelated object edit.

### Architecture decision

Have primitive preparation select derived record candidates by admitted write-row
index, real propset schema/field, and a typed profile provider. Selectors are grouped by provider. The provider takes
a batch of write-row indices plus the same copied primitive candidate columns as
preparation and returns `array!(array!(T))`, one typed array per selection, where T must exactly match the reflected destination's
record type. It computes a detached candidate, without writing live propsets.
NWN's provider uses the final class candidate and `remove_spellbook_classes` on a
copy of its spell records. No core code recognizes classes or spellbook columns.

Do not hand-pack a second integer/float/bool/string representation in Smalls.
Reflect/capture the provider's existing typed array with `capture_record_arrays`.
Do not add JSON conversion, opaque mutation callbacks, schema-name heuristics,
or a second authoritative component. Providers execute only before native tokens
are prepared. Their returned values are data, not callbacks retained by admission.

### Batch contract and authority

Input: at most 16 derived selections per primitive preparation, each containing
an admitted write-row index, schema name, field name, and provider name. Identifier
sizes use existing 256-byte limits. Resolve all selectors before executing any
provider; reject duplicate (owner, schema, field), read-row references, missing or
transient destinations, incompatible provider signatures/return types and foreign
profile declarations. A missing optional preparation hook yields no effects.

Capture the selected native expected record arrays before running providers.
Capture desired arrays through the existing reflection path, with complete
columns, <=8192 cells per side, <=16384 combined cells, <=1 MiB retained candidate storage and <=16
owners. Each capture has its own existing 1 MiB temporary bound; both may coexist
before the combined retained-budget check. Validate actual combined budgets, not just individual provider outputs.
Runtime output owns target identities plus expected/desired RecordPages and its
service generation; no VM pointers survive. Every failure preserves all output
and native state. Profile execution remains trusted/pure by contract, as existing
validation hooks are; this does not claim sandboxing malicious profile code.

Server admission maps each destination to the compiled manifest and field counter.
Derived authority extends only to the owner already admitted for a primitive
write. Explicit record edits still require their own grants. Merge by exact target:
normal explicit/derived candidates must agree on expected and desired values;
retained history must match expected state and may restore its recorded inverse.
A compensation that would derive a changed target absent from recorded effects
fails as a conflict. No-op derived candidates add no history or revision bump.

Prepare the merged primitive and record candidates as one native token and one
durable operation; broadcast only after the existing acceptance boundary.
Undo/redo and restart replay use the existing generic record effect format.
Legacy ability journal rows remain decode-only compatibility input and are
translated by the selected profile before replay; do not rewrite stored receipts
or silently drop effects.

### Implementation map and sequence

1. `core/replication.smalls`, Runtime metadata and `profile_displays.cpp`: add typed
   derived-record selectors and provider resolution/capture. Tests use an
   independent profile and numeric/bool/ResRef records, not an NWN-only fixture.
2. `propset_assignments` / `object_assignments`: return and merge generic candidates
   through existing record preparation. Test grants, repeated targets, explicit
   overlap, late failure, no-op and compensation omissions before native writes.
3. NWN profile: declare the reflected spellbook field and typed cleanup provider;
   switch all readers/writers, legacy asset adapters and loading normalization in
   the same live-storage cutover. Do not enable two stores in parallel.
4. Convert retained legacy operations at the selected-profile recovery boundary;
   exercise uncheckpointed class edit/crash/restart and exact native JSON output.
5. Delete specialized preparation fields, native loadout storage and live
   ObjectAbilityEdits routes; retain only required legacy decoders/adapters.

### Cost, simplification, and done

Linux/Windows owner-thread cost: provider calls scale with derived fields (<=16),
reflection/capture and CAS with acquired record cells. Expected and desired data
are copied once into bounded owned pages; native preparation reuses the existing
record path. This is a structural cost statement, not a timing measurement.
Metadata resolution should reuse Runtime-generation provider metadata where
available; do not add a persistent cache until its actual lifetime is established.

Simplification: reuse typed record arrays and capture; eliminate the specialized
source-removal protocol and avoid introducing another typed-buffer packing scheme.
Provider functions remain profile policy at the existing VM boundary; neither the
wire nor core object storage gains game concepts. The provider-call cost needs
measurement on the existing class-edit fixture after integration, not an invented
sub-millisecond target.

Done requires connected class removal/replacement, personal undo/redo,
uncheckpointed restart recovery, and unchanged JSON rows through the single
reflected store. Independent-profile tests must prove that derived effects do not
require NWN schemas. A surviving live native ability store or a derived write
outside admitted owners fails this gate. Existing standalone profile-array tests
do not establish completion of this integration design.


## Typed derived record capture implemented (2026-11-22)

`core.replication.DerivedRecords` selects row/schema/field/provider. Runtime
preparation now optionally returns owned `ProfileRecordCandidate` batches using
`profile_preparation.cpp`: resolve and validate all selections, capture expected
arrays, group typed provider calls, capture desired arrays, enforce aggregate
retained budgets, then publish both preparation outputs together. The field must
be a persistent supported record array in the selected profile; actual authoring
eligibility remains the server manifest/grant responsibility. Scalar FieldDef
edit flags do not express record-array admission and are not used as a substitute.

The old callers do not opt into derived records yet and reject nonempty record
results explicitly. No server policy result is silently discarded. Native storage
and prepared tokens are untouched. Legacy source cleanup remains temporarily so
the live class editor continues working until the coordinated storage cutover.

Verification: `rollnw_workspace_targets_test` rebuilt with `-j2`; all **135
profile/assignment tests and 16 ObjectAbilities tests (151 total)** passed in
`tmp/server-client-verification/profile-derived-record-candidates-layout/`, every
batch and the runner exiting 0. The independent-profile case covers int, bool,
ResRef and float columns, two owners through one provider, unchanged native data,
duplicate/write-index/foreign-schema/missing-provider rejection, wrong result
count and oversized desired capture, and preservation of prior record output.
Earlier failed fixtures and the scalar-flag correction are retained as evidence.
Formatting and diff checks passed. No GUI/GPU or Windows runtime validation.

Remaining: server merge/grants/counters and compensation semantics, selected-profile
legacy journal conversion, and the live spellbook store/control cutover. This
Runtime gate does not yet authorize any new user-facing editor mutation.

## Combined derived-record admission implemented (2026-11-22)

`PropsetAssignmentChanges::validate_policy` now returns typed derived candidates
alongside temporary legacy cleanup. `PreparedObjectAssignments` checks original
explicit record grants first, maps derived destinations to the current manifest,
requires record assignability, and merges exact expected/desired values. Derived
authority is confined by Runtime's admitted write-row selection. Original grants
are validated before augmentation, including the no-explicit-record case.

Changed derived fields use the current whole-field counter and existing record
native preparation. Forward and inverse record policy run before any native token
is ready. Native CAS, publication, compact effects and personal history use the
same generic record path. Retained-history candidates may restore their recorded
inverse, but a changed derived target absent from retained effects is a conflict.
No-op candidates do not create effects. Explicit overlap requires equal values,
including float bits, and does not acquire a missing explicit grant.

Cost: at most 16 derived targets map to existing manifest schema/field vectors;
field counters use sorted lookup. Existing record layout/policy validation is
reused for merged and inverse candidates. No latency measurement or speedup is
claimed. The merge stays adjacent to the existing ability/primitive preparation
in the currently oversized `object_assignments.cpp` to keep authority checks and
prepared-token order reviewable; decomposing that function remains part of the
existing god-file cleanup, not justification for expanding it indefinitely.

Verification: `rollnw_workspace_targets_test` rebuilt with `-j2`; **59 object
assignment, 51 object history, and 20 workspace history tests (130 total)** passed,
all batches and runner exit 0, in
`tmp/server-client-verification/server-derived-record-admission/`. New independent-
profile tests cover derived primitive+record commit, record policy rejection,
undo/redo with field revision advancement, omitted compensation effects, explicit
grant denial and mismatched/signed-zero overlap. Formatting/diff checks passed.
These are native admission/history tests, not a connected NWN class-edit acceptance
run. No GUI/GPU or Windows runtime checks were performed.

Still open: the NWN single-store cutover, GFF asset adapters, legacy journal
translation, and connected editor/crash-recovery acceptance. The existing NWN
profile continues using legacy cleanup until those pieces switch together.

## Legacy journal conversion implementation contract (2026-11-22)

Cold recovery converts decoded legacy ability operations via the selected-profile
archive adapter, using synthetic legacy object envelopes. The server compatibility
reader knows the old component layout but no NWN destination names. The adapter
must produce exactly one persistent assignable record field. Reuse JsonSerializer
and typed record capture, rejecting lossy round trips, unsupported targets,
expected/desired destination changes and overlaps with existing record effects.

Batch: <=8 decoded commits; equal output span; owned staged operations; aliasing
allowed. Old source bytes, receipt hashes, path/UUID owners and commit identities
stay untouched. Native objects and files do not change during conversion. No
registered adapter means the existing path remains unchanged until the live-store
cutover. Once registered, an unsupported legacy row fails recovery visibly.
Conversion errors preserve the entire output batch. Recovery applies converted
operations to native state and checkpoint overlays, retaining original store rows.

Observed bounds: legacy authoring limits **1024 combined before/after rows across
all owners**, not 1024 per owner. NWN conversion adds six cells per row, within
current record limits. Typed allocations and converted mixed operations retain
existing row/cell/byte budgets; no limit is silently relaxed. Conversion costs
JSON staging plus typed arrays and record copies on server restart only, not the
interactive edit path. No timing result is claimed.

Legacy conversion verification: `rollnw_workspace_targets_test` rebuilt with
`-j2`; **46 operation tests, 72 checkpoint tests, and 16 ObjectAbilities tests
(134 total)** passed, every batch and runner exit 0, in
`tmp/server-client-verification/workspace-legacy-record-migration/`. New tests
cover no-adapter passthrough, typed conversion to an independent profile,
unchanged original RNOP v11 encoding, idempotent conversion, UUID-rebound replay
after native-object/schema reordering, no native ability component creation,
late batch failure and mixed old/new target overlap. Format/diff checks passed.

`workspace_recovery.cpp` invokes conversion on decoded legacy operations when a
selected-profile adapter is registered, before native replay and checkpoint overlay.
Stored operation bytes and receipt data are not rewritten. The new tests exercise
conversion plus replay directly; they do not yet establish a real NWN child-server
crash/restart with its new live store, or restored live undo history after restart.
NWN adapter registration remains gated by the live-store cutover.

## Client queue integration (2026-11-22)

Inspection found `advance_browser_record_edits` implemented and tested but absent
from `sync_object_details_window`, so no queued workbench record edit could
advance. Wire it into the existing session-start and edit pump. Queue publication
means the selected external object's root details publication; all selected field
owners must match that object. Tab/object changes and publication changes cancel
unsent gestures using the existing cancellation path. Ambiguous submitted intents
retain existing reconciliation behavior. Server scopes/grants remain authoritative.

This Tier 1 integration adds no queue state or profile-name branches. Identity
checking scans the existing field batch (accepted captures <=16 fields); data and
revision validation remain in the existing capture/submit transform. It does not
add NWN controls or activate the second storage field. Verification requires the
client build and headless authoring tests for object generations, publications,
mixed-owner rejection and existing request reconciliation. GUI remains prohibited.


Client queue verification: full `rollnw-client` and `rollnw_browser_test` targets
built with `-j2`, including `client_application_workbench.cpp` and client linking.
All **69 BrowserAuthoring tests** passed across three batches, runner exit 0, in
`tmp/server-client-verification/record-workbench-pump/`. The new guard test covers
publication changes, object generation changes, empty selection, multiple fields
on the selected object and mixed-owner rejection. Existing record capture,
stale-value, cancellation and ambiguous-intent tests remain green. Formatting and
diff checks passed. This establishes queue integration, not a new visible spell
control or graphical event-loop acceptance; no GUI/GPU was launched.


## Legacy GFF decoding boundary (2026-11-22)

Tier 2 cutover prerequisite. Patterns: `creature_ability_loadout.cpp` currently
reads ClassList and calls native setters per row; `legacy_spellbook_gff.cpp`
already interprets missing fields; `spellbook_migration.cpp` already validates
and converts the six legacy columns. Reuse both decoders, remove live mutation
from the decoding loop. A selected creature is a singleton load, implemented as
batch size one through the same collector.

Transform contract: <=16 borrowed creature GFF structs -> owned canonical profile
SpellEntry JSON arrays, <=8 class entries each, <=65536 aggregate source spell
rows. GFF storage lives through the call; all outputs publish together. Invalid
structs, excess classes/rows and mismatched counts reject before publication.
Missing optional fields retain the legacy decoder semantics. Duplicate known
spells deduplicate; duplicate classes merge known entries, resize prepared slots,
and retain populated slots when a later duplicate supplies no spell. These are
compatibility semantics, not authoring permission. Modern server authored inputs
remain JSON/CAF only.

Implementation: extend `creature_ability_loadout.hpp/.cpp` with the batch reader;
route the old native importer through the same detached collector and its existing
whole-array deserializer. Test in `objects_abilities.cpp`. No new live store or
profile activation. The existing converter owns canonical profile field spelling.
On Linux/Windows CPU the cold collector retains O(source rows) temporary storage;
known/slot deduplication uses linear searches (worst-case quadratic), matching the
legacy algorithm without per-setter re-sorting. No speedup is claimed. Common
observed collections are small; no new gameplay hot-path work. Simplification:
decode each class once, publish native state once, reuse existing conversion;
no per-object registry or alternate binary format machinery. Done: synthetic GFF
merge/empty-slot parity, batch failure atomicity, headless ability regression suite,
and build/format checks. Live profile cutover and real NWN host recovery remain open.


Verification: `rollnw_workspace_targets_test` built with `-j2`. All **19
ObjectAbilities tests** passed, runner terminal exit 0 and its single batch exit
0, in `tmp/server-client-verification/spellbook-gff-boundary-bounds/`. New cases
cover duplicate known/class rows, empty prepared slots, slot truncation, invalid
class IDs, pure conversion without component creation, old/native-to-profile
parity, empty replacement, preserving live state on a later import failure,
batch output atomicity, and rejecting 65,537 source rows / 17 creatures. One test
initially attempted to default-construct private GffStruct views; corrected to
copy an existing borrowed view before the successful build. Formatting and diff
checks passed. These are CPU synthetic compatibility cases, not whole installed
HAK-corpus or graphical acceptance. No performance measurement or live store
activation is claimed.


## Empty legacy creature envelopes (2026-11-22)

Inspection of `component_propset_json.cpp:468` found the typed loader requires
all persistent schema sections. The old serializer omits components.ability_loadout
when empty, so converting only present loadouts would fail ordinary creatures
without spells after adding CreatureSpellbook. The object base envelope carries
no object-type tag. The NWN archive contract already declares
nwn1.propsets.CreatureDescriptor for creatures (including player creature data).
Use that declared profile section to recognize old empty creature envelopes;
never infer the type from filenames, resrefs or display names.

Tier 1 correction within the cutover: extend the existing <=16-envelope adapter
to supply CreatureSpellbook.entries=[] only when the descriptor exists and both
old/new spellbook representations are absent. Inputs with existing new sections
remain untouched, including malformed ones that the typed loader must reject.
Non-creatures stay unchanged. Native base identity, all other propsets, inventory
and local data survive. Existing batch atomicity, row bounds and null=unchanged
contract remain. No live schema registration yet; no writes to source files.

Cost on the existing Linux/Windows CPU loader: constant additional section lookups
per envelope, and one replacement JSON copy for each old empty creature. This is
cold compatibility work, not per-frame work. Reuse the selected profile archive
adapter rather than adding core type branches or a separate file-upgrade pass.
Verify using real native Creature/Item serializer output, idempotence, aliasing,
malformed-new-section preservation and late batch rejection. No speed claim.


Verification: target `rollnw_workspace_targets_test` built with `-j2`.
`spellbook-empty-envelopes/` records **21 ability + 46 operation tests**, all three
batches exit 0 and runner terminal exit 0. Real native Creature/Item serializer
output exercises the missing-empty-section case; journal migration and unchanged
old wire encoding regression coverage remains green. Formatting and diff checks
pass. No GUI/GPU run, Windows execution, active NWN schema registration, or full
live-storage cutover is claimed. Native ObjectAbilityEdits and the old live store
remain pending removal.


## Live profile store activation — implementation in progress (2026-11-22)

Apply the existing Tier 2 cutover design now: CreatureSpellbook.entries is the
live NWN store. Script readers/mutators consume its flat value array. GFF loads
write this propset; native JSON archives normalize through the selected-profile
adapter at bootstrap. Class replacement declares generic derived record targets;
the provider copies the existing array and removes only sources absent from the
complete candidate. Record policy checks canonical storage keys and value domains;
rule-specific spell gestures remain in nwn1.creature. No second live NWN store.

Local toolset history and legacy GFF export still consume owned compatibility
snapshots with the old six-column C++ DTO. The profile boundary captures those
from propset JSON (cold operation, <=16 owners/65536 rows) and prepares local
restorations through generic record CAS (existing cell/byte bounds). This costs
one temporary JSON representation per owner; no performance claim. It is an
explicit transitional consumer boundary, not a new network protocol or writable
mirror. Generic server history/recovery uses record effects and the prior adapter.
The legacy core component/DTO and tests still exist pending consumer retirement.

Files: NWN propsets/creature/replication/profile scripts; profile GFF importer and
exporter; Runtime bootstrap registration; local class/spell edit bridges. Use
existing generic prepare/publish tokens and batch reflection. Verify required
profile compilation, legacy asset/native JSON round trips, gameplay spell helper
behavior, class derived record admission/undo, and installed client compilation.
This activation is not yet verified; prior prerequisite results do not prove it.


Initial activation verification: full client and workspace target build passed
with -j2. Script bootstrap initially failed on an untyped array literal; supplying
its existing SpellEntry array type fixed compilation. The cold capture bridge
initially assumed heap storage; propset arrays use the existing resolve_array
interface, now used before size checking. **21 ability +135 profile/replication/
assignment +59 combined assignment tests** pass (all batches and runner exit 0)
in `spellbook-live-cutover-storage/`. These do not include NWN class lifecycle
or crash recovery; existing NWN lifecycle tests are being migrated from native
loadout assertions to the same generic record effects they must now exercise.


Removed the old spellbook getters/setters from `core.creature` and its native
bindings after moving every NWN script call to propset arrays. They must not remain
a writable script route into a second native store. Core C++ compatibility DTOs,
legacy journal codecs and direct-test fixtures still remain to retire. The class
lifecycle tests now inspect generic record effects, preserved unrelated rows,
exact inverse restoration, and conflicts after unrelated spellbook changes.


Activation verification after native script API removal: full `rollnw-client` and
`rollnw_workspace_targets_test` build passed. `spellbook-live-class-final/` has
**21 ability +5 NWN primitive-policy +46 journal operation tests**, every batch
and runner exit 0. Existing class lifecycle tests prove generic record effects,
unchanged live state during preparation, no native loadout creation, class removal,
personal inverse/redo, preservation of another class's rows and conflict rejection
when later spell edits were absent from the recorded operation. One expectation
was updated from the old ability diagnostic to the new retained-record diagnostic;
the conflict result was already correct. Final schema-column and aggregate-cell
preflight checks were then added to the cold local bridge; client rebuild and all
**26 ability/class tests** passed again in `spellbook-final-layout/`.

The record validator now reads flat column buffers directly, avoiding per-row
scratch arrays. This is a reduction in explicit allocations, not a measured speed
claim. Formatting/diff checks passed. Still required: full NWN host crash/checkpoint
recovery under the activated store, broader gameplay and local spell-control
checks, removal of the remaining native C++ compatibility machinery, CI runtime
measurement, and deferred graphical/platform acceptance. No commit made.


## Activated host recovery verification (2026-11-22, in progress)

Reuse the existing class-recovery and two-client tests; no new test cases. The
crash fixture now starts from a legacy components.ability_loadout JSON creature,
then uses the real server's class edit, acknowledged compact commit, SIGKILL and
UUID-rebound replay. Assert the source stays byte-identical until checkpoint,
then becomes canonical CreatureSpellbook records with only the removed class's
rows deleted; a loaded-but-untouched decoy must retain its original legacy bytes.
The two-client fixture starts with new profile records and keeps its existing
independent edits, personal undo/redo and checkpoint assertions. These are CPU
headless child-server cases; no GUI/GPU launch. Dominant cost is existing process
startup/network fixture work, not new test volume. Build with -j2, then run the
existing classes-crash and classes-two-clients groups and inspect every terminal
status. Failures are unfinished cutover work, not grounds to weaken assertions.


The first host run failed before editing: `core.array.sort` rejected the object-
owned record array during object_instantiated/recompute_all_available_spell_slots,
leaving area acquisition rejected. This is distinct from the detached-array
parity tests, which passed. Fix the actual generic boundary: use Runtime::resolve_array
(existing heap/object-owned resolver), retain existing comparator/type validation
and sorting algorithm, and mark_array_mutation after writes, including partial
writes on comparator failure. No new array abstraction or profile branch. Extend
the existing GFF spellbook test to scramble/sort the real propset array and compare
the complete resulting rows; keep the case count unchanged. Cost is the existing
sort plus one mutation notification, with no performance claim. Other higher-order
array functions are outside this observed failure and are not rewritten here.

Code inspection also found the cold local class-history bridge prepares a record
publication token and then calls a script setter. That violates the prepared
interval contract even though modern server admission already uses combined
native publication. Before local-controls acceptance, change that bridge to the
existing combined ObjectFields preparation/publication path, with profile policy
executed before any token is prepared. This is remaining cutover work.

## Confirmed initialization/source divergence (2026-11-22)

The existing two-case `classes-crash` run in `spellbook-source-context/` exited 1:
class-level/identity recovery passed, class-replacement recovery failed before
its first commit. The checkpoint diagnostic now includes actual source type and
row count, expected row count and document index, retaining the existing owner,
schema and field error context. It reports **source rows=3, expected rows=43**.
The transport target built successfully with -j2; formatting and diff checks
passed. No new test cases were added and no source fixture assertion was relaxed.

Observed call chain: ObjectManager::run_instantiate_callback always invokes the
profile's object_instantiated hook; NWN's creature branch invokes
recompute_all_available_spell_slots, which resizes CreatureSpellbook.entries for
each memorizing class/tier. This mutates persisted records as a side effect of
acquisition. ServiceMode currently distinguishes game and language only; there is
no existing authoring-mode guard to reuse. The available-slot query also counts
materialized empty rows, so simply removing the initialization call would change
gameplay semantics. This is a storage/derived-state boundary problem, not a
checkpoint comparison problem.

Next implementation must preserve authored spell choices through acquisition and
retain gameplay capacity queries/assignment behavior. Trace the existing slot
allocation consumers before choosing the smallest profile-owned separation of
derived capacity from authored rows. Do not introduce spell-specific branches in
the server, silently normalize source bytes, or weaken source CAS. Acceptance is
the unchanged real-host recovery cases plus existing slot-capacity/assignment
checks against the live store. Performance is unmeasured; no speed claim applies.

Chosen transform: keep canonical authored entries unchanged at instantiation.
Profile slot queries take batches of existing SlotCount capacities and return
available count/first free slot per request by scanning canonical occupied rows.
Missing rows and explicit empty legacy rows both denote free slots; known spells
and rows outside capacity do not consume capacity. Invalid capacities return no
available slot. Output is owned value records; inputs are borrowed for the call.
Cost is O(requests * entries) on the CPU, with an output array per batch and no
persistent capacity cache. The existing explicit resize operation remains for
callers intentionally requesting normalization, but acquisition stops invoking it.
Actual prepare gestures use the same query and existing set_prepared_spells;
local controls ask the profile for the free slot rather than requiring an empty
stored row. This avoids a new service mode or mirrored spellbook component.
Verify existing slot tests with sparse/empty/out-of-capacity cases and unchanged
host crash/two-client cases. No new test suite or network protocol is needed.

Implemented this transform in the NWN spellbook/profile/creature scripts and the
local spell control. Instantiation no longer calls the explicit resize operation.
The existing slot test now checks absent partitions, holes, explicit empty rows,
known spells, populated slots outside capacity, exhausted capacity and invalid
capacity without mutating source entries. Local slot validation distinguishes an
absent free row from capture failure (failure rejects). No server profile branch,
service mode or checkpoint-policy change was introduced.

`spellbook-sparse-capacity/`: **21 ability tests +2 host crash cases +1 two-client
case**, every batch and runner exit 0. The unchanged class-replacement crash case
now commits, recovers by UUID and checkpoints exact canonical rows; the untouched
legacy decoy remains unchanged. Client, workspace and transport targets built
with -j2. This resolves the 3-versus-43 initialization discrepancy recorded above.
Local UI/spell undo behavior and broader gameplay are still unverified for this
change; the old native-store fixtures require migration to the active profile
store before their results can prove acceptance. No new test cases added.

Local spell acceptance next: migrate the existing memorized-spell control test's
fixture setup and assertions from native component pointers to owned snapshots of
the active profile records. Preserve its exact selected-slot/flags and undo/redo
assertions. Extend that same case to remove explicit empty rows, add a spell into
an absent slot through the normal control, and undo/redo it. The existing known-
spell case remains unchanged. This is cold test-only snapshot/JSON bridge cost;
no new production data shape or test executable. Run these two CPU cases in the
existing main test binary, with no GUI/GPU launch. Failure must remain visible;
do not redirect assertions back to the retired native store.

Local spell acceptance result: `rollnw_test` rebuilt successfully with -j2;
`spellbook-local-controls/` ran both existing cases, batch and runner exit 0.
The known-spell case preserves its original assertions. The memorized-spell case
uses owned live-profile snapshots, verifies no native loadout exists, preserves
the exact selected slot and flags across removal/undo/redo, then removes empty
rows and successfully adds into an absent slot through the normal local control,
including undo/redo counts. Source formatting and diff checks pass. No GUI/GPU
was launched, and no new test cases were introduced. This proves these CPU
control paths, not all gameplay consumers or graphical spell UI acceptance.
Next: replace the local class-history script call inside the prepared interval
with combined native field/record publication and migrate its existing test.

Combined local class transaction: keep profile rule validation before any native
preparation. Capture the two existing CreatureLevels fixed arrays (8 elements
each), apply the already validated interleaved class/level patches to owned
candidate buffers, and pass these plus the before/after spell snapshots through
prepare_object_fields/publish_object_fields. The cold profile bridge packs its
six-column records as before but returns PreparedObjectFields, accepting primitive
bindings/snapshots explicitly. Record-only test callers supply current empty
bindings. There is one preparation token and no VM call between prepare/publish.
Input bounds remain <=16 owners, native field/cell limits and canonical records;
failure rejects the whole transaction without notifying the UI. Success increments
the existing mutation epoch once. Cost adds two eight-integer snapshots to this
cold local gesture; no performance claim. Existing class lifecycle assertions will
move to active profile snapshots, retaining reload, inverse/redo and stale-record
rejection checks. This removes the intervening setter and separate publication,
not the profile's admission rules. No new protocol or independent commit path.

Combined local publication implemented and verified: the profile bridge now
returns PreparedObjectFields; the local class route captures classes/class_levels,
stages its validated candidate and spell records, then publishes once without an
intervening VM call. Record-only fixtures use current empty primitive bindings.
The original class lifecycle test now reads/writes the active profile store and
checks that no retired native store exists. Its four prepared/known and
remove/replace combinations retain exact JSON reload, inverse/redo, single UI
mutation notification and rejection after a later spell change with unchanged
class fields and epoch. The existing local level/spell cases also pass.

`spellbook-combined-local/`: **2 local class +2 local spell +21 ability +5 NWN
primitive-policy tests**, every batch and runner exit 0. `rollnw-client`,
`rollnw_test` and `rollnw_workspace_targets_test` builds passed at -j2.
Formatting/diff checks pass. This resolves the prepared-interval issue noted
above; no new test cases, GUI launches or protocol layouts were introduced.
Remaining: retire old native C++ storage/compatibility machinery without breaking
durable history migration, migrate broader gameplay fixtures to active storage,
and finish graphical/platform/CI-budget acceptance.

Gameplay fixture migration: the existing Creature.AbilityLoadout case still
asserts a live native component and legacy JSON output. Update it to owned active
profile snapshots and the existing profile spell mutation API, retaining real
wizard/bard/sorcerer/cleric fixture counts, exact slot checks and casting queries.
Assert saved JSON contains the six-column CreatureSpellbook array and no legacy
component. Run the existing Casting and JSON/GFF round-trip cases alongside it.
Test snapshots are cold allocations, not a new gameplay lookup path. No new test
cases or schema changes; unexpected fixture values require inspection, not
blindly changing expectations. Legacy journal DTO retirement remains separate
from this prerequisite verification.

The updated gameplay case directly counts 74 cleric prepared rows in the source
GFF; the old expected 66 reflected initialization normalization. It now checks
preservation against that source count. A stronger exact six-column comparison
after export/reload found a separate legacy writer defect: it skipped invalid
spell entries, shifting all later slot identities. Fix only that boundary by
emitting an empty list struct at each empty position, which the existing decoder
already recognizes as an empty spell. Input is each ordered legacy prepared
vector; output preserves its length and populated fields. No new sentinel or
format support. Cost is one empty GFF struct per empty slot; failures retain
existing builder/write behavior. Verify exact active rows after export/reload in
the same existing gameplay case, plus its casting and serialization companions.

Legacy slot preservation fix verified in `spellbook-gff-slot-fix/`: **5 gameplay/
serialization +2 local spell +2 local class cases**, all batches and runner exit
0. The active rows now compare exactly after legacy GFF export/reload, including
the cleared interior slot and all later slot numbers. The saved modern JSON
assertions prove profile columns and absence of components.ability_loadout.
Build and formatting/diff checks passed. This adds assertions to existing tests,
not new test cases; full gameplay and CI/platform acceptance remain open.

Native retirement sequence: source scan finds the known/prepared mutation and
query methods in ObjectComponentSystem have no production callers; only four
profile parity tests use them as an oracle. Replace their computed oracle with
explicit expected rows/query values, first checking those values against the old
implementation, then delete the unused methods/declarations. Preserve every
profile assertion and rejection case; do not replace them with a second C++
implementation. This removes gameplay rule machinery from core without touching
legacy journal DTOs or old-format replay yet. Cost is less retained code/API;
no runtime speed claim. Header deletion requires rebuilding affected targets at
-j2. This is one step toward complete native-store retirement, not completion.

Native gameplay API retirement verified: `spellbook-native-oracle/` first passed
all 21 ability tests with explicit expected rows/query values checked against the
old implementation. Removed the unused known/prepared gameplay helper methods
and declarations from ObjectComponentSystem, then removed that oracle setup from
the same four profile tests. Their full row comparisons and rejection checks
remain; names now say expected rows/values rather than native parity. A source
scan found no remaining references to the removed APIs.

The resulting 448-action client/main-test/workspace-test rebuild completed at
-j2. `spellbook-native-api-retired/`: **21 ability +5 NWN primitive-policy +5
gameplay/serialization +2 local spell +2 local class tests**, every batch and
runner exit 0. No new test cases; no GUI/GPU launched. Native component storage,
whole-loadout admission/history and legacy serialized DTOs remain to retire.

Next recovery dependency found: workspace_recovery currently invokes migration
only when an adapter exists; migrate_workspace_legacy_operations otherwise
returns old ability rows unchanged. Before deleting native storage, require a
selected-profile conversion for old journal ability records and fail explicitly
without an adapter. Preserve original journal bytes and atomic outputs. The
existing LegacyJournalMigrationPreservesOriginalBytesAndReplaysRecordsByUuid
case already exercises conversion, unchanged source bytes and UUID-rebound record
replay; extend its no-adapter expectation instead of adding a replacement suite.

Recovery conversion gate: for each decoded batch, ordinary operations remain
unchanged; any old ability rows require the selected profile's archive adapter
and current bindings before conversion. The entry point must call this gate
regardless of adapter availability. Missing adapters reject with profile/row
context and preserve all output slots, including aliased input/output. This
removes the implicit native-store fallback; it does not rewrite journal bytes or
remove old codecs. Reuse existing bounded validation/staging (<=8 commits,
existing owner/row/cell caps), with no new states or API. Cost remains cold
per-recovery batch validation plus existing conversion work. Verify the existing
46 operation cases and both real-host class crash cases; no added test cases.

Recovery gate implemented: workspace_recovery invokes conversion for every old
ability operation, regardless of adapter availability. The conversion helper
rejects missing adapters with profile/row breadcrumbs, preserving staged outputs
and input bytes, including aliases. Ordinary operations pass through without
requiring an adapter. The existing conversion test retains its registered-adapter
conversion and UUID-rebound record replay after checking the rejection path.

`spellbook-recovery-gate/`: **46 operation +2 real-host class crash cases**, every
batch and runner exit 0; workspace/transport builds passed at -j2. Formatting and
diff checks pass. The class host cases exercise current record journal recovery;
the old ability-to-record conversion/UUID assertions are in the operation suite.
Do not conflate those into proof of an old NWN journal through the full host.
Native storage and the old direct admission/history/checkpoint branches still
exist and must be removed after their remaining fixtures/callers are migrated.

Retire direct legacy replay/checkpoint next: prepare_workspace_operations and
checkpoint staging must reject any unconverted ability rows before owner lookup
or mutation, then remove their native-loadout loops and grants. Keep old RNOP
decoding and profile conversion intact. Replace the two obsolete direct-ability
tests with rejection/preservation checks; existing mixed-record checkpoint,
record-journal recovery and conversion/UUID tests retain positive coverage.
Checkpoint rejection must preserve an already prepared ordinary update as well
as native/source state. This removes two old storage transforms; adds only one
empty-legacy-input guard at each boundary. Bounded owned input/output contracts
and costs otherwise stay unchanged. Verify operation and checkpoint suites and
class crash recovery. No new cases or format revisions.

Direct legacy replay/checkpoint branches removed. Both boundaries reject
unconverted ability rows; old decoding and profile conversion remain. The
operation suite passed all 46 cases. The checkpoint run passed its first 71
cases; the last case initially asserted that failed cold recovery remained
ready. Corrected that assertion to require the existing fenced state, and the
individual case passed (`spellbook-derived-record-host/`). Prepared ordinary
updates remain publishable after rejected legacy checkpoint preparation.

The existing derived-cleanup host fixture now uses profile record arrays rather
than native abilities. It covers commit, checkpoint, revoked grant rejection,
undo and redo. Initial runs caught an invalid owned-array reassignment and a
missing record grant in the fixture; both were corrected. Final evidence:
`spellbook-derived-record-host-granted/`: **1 derived-record host +2 class crash
+48 authoring cases**, every batch and runner exit 0. Transport test build passed
at -j2. Existing cases were migrated; no new test cases or GUI/GPU runs. Native
storage and other direct admission/history callers remain; CI headroom is still
unmeasured, as tracked in [CI runtime budget](../server-ci-runtime-budget.md).

History fixture consolidation (Tier 1 within this cutover): the existing native
ability history test and generic record history test both cover same-stream
rebasing, exact undo/redo and foreign conflicts. Move the remaining revoked-grant
preservation/restoration, empty restoration and owner-expiry assertions into the
record case, then remove the obsolete native case and fixture grant vector.
Input is the existing two-stream, one-owner record fixture (integer/float rows);
output is committed record values and retained history guards. Rejection must
preserve values/guards; owner expiry must retire every retained entry. Reuse
existing capture/admission/history APIs, with no production contract changes.
On the Linux CPU test runner this removes one fixture bootstrap/execution;
elapsed savings are unmeasured. Verify the full object-history suite after a
-j2 focused-target build. No new abstraction or test cases are needed.

History consolidation verified: removed the native ability history case and its
fixture grant vector. The existing record test now also checks rejected undo
preserves the rebased guard/value, restored grants permit undo to empty records,
and owner expiry retires all five retained entries across both streams without
creating native ability storage. `spellbook-history-consolidated/`: **50 history
tests**, both batches and runner exit 0; focused target build passed at -j2.
This replaces the previous 51-case suite without adding cases. Formatting and
diff whitespace checks pass. Production native ability history machinery still
remains until its other callers and fixtures are migrated.

Durable history fixture consolidation (Tier 1): native ability and generic
record envelope cases duplicate two edits, reverse compensation and retirement.
Retain exact prior-event byte comparisons, inverse before/after values and empty
restoration in the record case, then remove the native fixture case/grant vector.
Input is two one-row edits on one item; output is existing version-12 record
envelopes and exact retirement metadata. Existing version-11 decoding/conversion
coverage remains separate. Reuse the current record capture and history encoder;
no format/API change, new allocations or production behavior. This removes one
test bootstrap on the Linux CPU runner (timing unmeasured). Verify all remaining
workspace-history cases after a -j2 build, plus format/diff checks.

Durable history consolidation verified: the record-envelope case now checks
exact previous event bytes for both compensations, inverse values 9 -> 3,
restoration to empty records, exact retirement event bytes, and absence of native
ability storage. Removed the obsolete ability-envelope case and fixture grant
vector. `spellbook-workspace-history-consolidated/`: **19 workspace-history
tests**, batch and runner exit 0, down from 20 cases. Focused -j2 build and
format/diff checks pass. Native admission tests and the underlying storage/API
still remain; this does not establish full old-journal host recovery.

Retire native derived-source admission (Tier 1): current NWN and independent
profile fixtures return generic record candidates; the server still expands
legacy owner/source removals into native loadout captures and grants. Remove that
expansion and its optional output from validate_policy. Runtime's legacy output
is temporarily decoded only to reject it with a migration diagnostic; generic
record candidates continue unchanged. This is live profile policy, not durable
journal conversion, so old journal adapters remain supported. Batch boundaries,
limits and prepared-output atomicity stay unchanged. Cost removes native capture,
merge and sorting work from the obsolete branch; no timing claim. Extend the
existing derived-record admission case to verify rejection leaves versions and
native storage untouched. Build focused workspace tests at -j2 and run assignment
and propset policy coverage; no extra cases.

Native derived-source admission removed: validate_policy rejects legacy cleanup
output with an explicit record-migration diagnostic. The server no longer
captures native loadouts, merges inferred ability grants or sorts those grants
for profile-derived cleanup. Generic derived records retain their existing
admission path. The existing derived-record test checks rejection before any
revision/native-store changes, then still commits and compensates generic records.
`spellbook-derived-native-retired/`: **59 object-assignment +40 primitive-assignment
tests**, all batches and runner exit 0; focused build passed at -j2. Format and
diff checks pass. Runtime legacy output decoding and explicit native ability
admission remain to retire; historical journal migration is unchanged.

Runtime preparation contract retirement (Tier 1): expose only owned generic
ProfileRecordCandidate batches from profile_prepare_primitive_assignments. Remove
the ObjectAbilitySourceRemoval output and owner/source decoding/sorting. Legacy
Smalls rows/sources must both be empty at this boundary; reject otherwise before
publishing any record outputs. NWN still uses those columns internally to compute
its profile-specific cleanup, but its exported hook returns records. Preserve
existing candidate bounds, write-owner restrictions, missing-hook empty results
and atomic failure. Reuse existing record projection/capture; callers no longer
allocate a discarded legacy output. Update existing runtime/admission tests,
including sentinel preservation on rejected legacy output. Runtime header fan-out
requires an affected-target rebuild at -j2; no performance claim or new tests.

Runtime preparation contract retired: C++ now returns only owned record
candidates. Removed native source-removal decoding, sorting and the public
ObjectAbilitySourceRemoval output. Legacy script output rejects before result
publication; unavailable status distinguishes this invalid provider contract
from an intentional profile-policy rejection. Existing tests retain sentinel
outputs on failure and exercise single/multiple-owner generic record effects.
`spellbook-runtime-record-contract/`: **135 profile regressions +5 NWN primitive
policy +59 object-assignment cases**, all batches and runner exit 0. Focused
114-action rebuild passed at -j2; format/diff checks pass. No cases added.
NWN's script-internal source calculation remains profile-owned; the exported
hook returns records. Explicit native storage/admission and legacy DTOs remain.

Shared script cleanup (Tier 1): delete rows/sources from core PrimitivePreparation
and its constructor, leaving status/diagnostic/record selections. NWN's internal
class calculation uses a profile-local ClassSources result; no source IDs cross
the runtime boundary. Remove the C++ checks for deleted columns and update all
observed script/fixture callers. Existing runtime preparation tests retain
rejection/status and atomic-output checks, while typed-record tests cover invalid
selections and provider failures. This removes two array fields and obsolete
decoding, without changing wire/journal formats or adding a compatibility layer
for development script APIs. Build workspace/transport targets at -j2; verify
profile, NWN, assignment and derived-host cases. Cost is reduced shared contract
surface; runtime savings unmeasured. No new test cases.

Shared script cleanup verified: core PrimitivePreparation contains only status,
diagnostic and generic records; NWN class-source columns now live in its local
ClassSources type. Deleted runtime decoding of the removed columns and updated
all observed constructor callers. Existing preparation failure coverage now
checks intentional rejection, invalid status, sentinel preservation and copied
candidate values, followed by successful empty output. Workspace/transport builds
passed at -j2. `spellbook-script-record-contract/`: **135 profile regressions +5
NWN policy +59 admission +1 derived-record host +2 class crash cases**, every
batch and runner exit 0. Format/diff checks pass; no added cases or GUI runs.
This completes the preparation contract cleanup, not native storage retirement.

Unused native cleanup helper removal (Tier 1): source search finds no production
callers of capture_object_ability_removals or ObjectAbilitySourceRemoval after
the runtime/server cutover, only their two native implementation tests. Delete
the helper/type and those obsolete cases. Profile ClassPreparation coverage
already checks removed versus retained sources and atomic failure through generic
record candidates; legacy archive tests retain serialized row conversion. No
replacement API or cases needed. This removes native capture/filter logic and
two fixture executions (timing unmeasured), leaving explicit native CAS for its
remaining callers. Rebuild the focused target at -j2 and run remaining ability,
NWN primitive-policy and operation-conversion suites. Done requires no source
references to the removed symbols and passing checks.

Unused helper removal verified: deleted ObjectAbilitySourceRemoval and
capture_object_ability_removals, plus their two obsolete native tests. No symbol
references remain in lib/tests/tools. Focused build passed at -j2;
`spellbook-source-helper-retired/`: **19 remaining ability +5 NWN policy +46
operation cases**, all batches and runner exit 0. Format/diff checks pass.
The ability group decreased from 21 to 19 tests. Profile-owned cleanup and
legacy conversion/rebound replay coverage pass; native CAS/storage remains.

Explicit server ability admission retirement (Tier 1): reject nonempty ability
assignments/grants at the shared prepare boundary before policy/native work.
Delete native capture/CAS preparation and ability revision staging/publication
from PreparedObjectAssignments. Empty batches continue through the generic path;
legacy effect DTO packing remains cold compatibility data, not an admitted edit.
Replace three obsolete native-write tests with one rejection/preservation case
that keeps an ordinary prepared scalar update publishable. Keep encoding and
inverse validation coverage using explicit historical effect values instead of
creating live native writes. This removes native write work, two staging vectors
and their counters; no latency claim. Reuse existing generic record admission
coverage for live cleanup. Build at -j2, verify assignment/history/operation
suites, preserve unchanged native values/revisions on every rejection. No new
formats, alternate write route or added test cases.

Explicit server admission retired: shared preparation rejects ability rows or
grants before policy/native work. Removed native capture/CAS staging, version
updates/inserts, merge/publication and the two staging vectors/counters. Existing
historical effect packing tests use explicit old effect values without admitting
a live native write. The replacement rejection test keeps a prepared scalar
update usable and confirms no native storage or revision changes before publish.
`spellbook-explicit-admission-retired/`: **57 assignment +50 history +19 workspace
history +46 operation cases**, every batch and runner exit 0. Focused build and
format/diff checks pass. Assignment cases decreased by two. Native capture/seed
APIs, lower-level CAS/storage and compatibility DTOs still require retirement.

Retire native server capture/seed APIs (Tier 1): no production callers remain
for capture_ability_assignment_rows; AbilitySlotVersion is used only by that
capture path, native seed/prune storage and two obsolete tests. Remove these
APIs, their ledger vector/accessor/count contribution and optional seed argument.
Keep legacy AbilityAssignment/effect values for cold codecs/conversion. Update
the admission rejection check to assert the entire text ledger stays empty.
Generic propset version tests continue to cover live field revisions. No new
state, fallback or protocol changes. Cost removes one vector per ledger and
native reads/seeding/pruning; elapsed savings unmeasured. Verify no remaining
symbol references, focused -j2 build and assignment/history/operation suites;
delete only the two tests of removed APIs, adding none.

Server capture/seed retirement verified: deleted capture_ability_assignment_rows,
AbilitySlotVersion and its ledger vector, accessor, size accounting, seeding and
pruning. No references to the removed APIs remain. Two obsolete tests removed;
the rejection test verifies the full text/native-field ledger remains empty.
`spellbook-server-capture-retired/`: **55 assignment +50 history +19 workspace
history +46 operation cases**, all batches and runner exit 0; focused -j2 build
and format/diff checks pass. Lower-level native storage/CAS and compatibility
DTOs remain; no full-retirement claim.

Lower-level transaction retirement (Tier 1): native capture/prepare/publish calls
remain only in ObjectText's mixed wrapper and five obsolete native tests. Remove
PreparedObjectAbilities and native capture/CAS APIs; remove the ability span and
token from PreparedObjectFields and update its three record callers. Keep the
owned legacy assignment DTO and metadata validator used by profile conversion
and codecs. Remove three mixed-native tests whose atomicity/move/owner-budget
assertions already exist in MixedRecords tests. Existing generic record and
profile tests prove actual live behavior. No replacement transaction or format;
the shared batch now carries only supported primitive/text/spatial/record fields.
Cost removes a token/vector and unconditional empty native preparation from each
mixed transaction; no measured timing claim. Verify source references, focused
build at -j2, mixed fields, ability conversion, assignment/history and profile
policy tests. Local profile spellbook compilation must still succeed.

Native transaction retirement verified: deleted capture_object_abilities,
prepare_object_abilities, publish_object_abilities and PreparedObjectAbilities.
Mixed field preparation no longer takes an ability span or carries/publishes a
native token. Server and NWN record callers use the reduced signature. Legacy
row DTO/validation remains for conversion; no removed API references remain.
Removed five obsolete native transaction tests and three mixed-native cases;
generic record mixed-transaction tests retain atomicity and owner-budget checks.
`spellbook-native-transaction-retired/`: **39 mixed-field +14 ability/conversion
+5 NWN policy +55 assignment +50 history +19 workspace-history +46 operation
cases**, every batch and runner exit 0 (228 total). Focused -j2 build includes
the NWN profile adapter; format/diff checks pass. Native component storage and
serialization/accounting consumers remain; this is not full storage retirement.

Native component storage removal (Tier 1): remaining production users are native
JSON read/write and graph-size accounting. Archive normalization already runs
before component deserialization. Delete the store/index, lifecycle methods and
accounting; stop writing native ability components and reject an unconverted
legacy component instead of dropping it. Selected-profile adapters continue to
normalize old files before this boundary. Keep cold row DTO/serialization for old
journals. One connected-class fixture still seeds the removed native store;
seed its authored profile record JSON instead. Remove assertions that an API
which no longer exists returns null; retain actual profile snapshots, serialized
values and rejection checks. No new tests. Cost removes the entire second store
and index; core header fan-out requires broad -j2 compilation. Verify migration,
serialization, graph accounting, class edits and host recovery; no GUI launch.

Native component storage removed and verified: deleted the store/index, all
lifecycle/accessor methods, JSON writer and graph-accounting branch. Component
loading rejects unconverted legacy ability JSON; selected-profile normalization
still runs first. The connected-class fixture now seeds and expects profile
Spellbook.entries rather than native component rows. No removed storage API
references remain in lib/tests/tools. Cold legacy DTOs/codecs remain deliberately.

The 500-action client/main/focused/transport rebuild completed at -j2 (no GUI
launch). `spellbook-native-storage-retired/`: **241 cases**, covering mixed fields,
profile/legacy conversion, assignments/history, operations, creature serialization,
local class/spell controls, derived host edits, class crash recovery and two peers;
all batches and runner exit 0. `spellbook-storage-graphs-connected/` passed all
**27 graph cases** before the two connected cases failed in their old expected-JSON
code (`erase` on the deleted component). Corrected those two expectations and
rebuilt the main test binary; `spellbook-connected-storage-fixed/` passed both
connected-class cases, including save and reconnect. **270 distinct passing
cases** overall. Format/diff checks pass. CI timing, graphical/Windows acceptance,
and full-host replay of old ability journals remain unverified; current-record
host crash tests do not prove the last requirement.

Full-host legacy journal proof (Tier 1): extend the existing class-replacement
crash case, with its two existing child-server lifetimes. Before first startup,
commit a valid RNOP v11 ability operation through WorkspaceStore over the fixture's
old CAF baseline: change one retained-class spell, keyed by path/child UUID.
Verify original journal bytes/baseline before startup; require readiness only
after exact profile-record checkpointing. Then run the existing new-record class
edit, SIGKILL, UUID-rebound restart and final JSON/decoy checks, and verify the
legacy request's durable outcome. This uses public store/codec APIs, not SQL
rewrites, and adds no test cases or server launches. Bounded input is three spell
rows in one CAF; checkpoint budget is the exact encoded recovered JSON size,
using the production bounded encoder like the other recovery fixtures. The first
runs exposed fixture setup errors (opening a deleted database, then an undersized
source-plus-4096 budget); neither established successful host recovery. Failure must
fail the existing test before any compatibility claim. Compile transport tests
at -j2 and run both class crash cases plus operation conversion regressions.

Full-host verification completed: transport test build exited 0 at -j2;
`tmp/server-client-verification/spellbook-legacy-exact-budget/` passed both class
crash cases and all 46 operation regressions, with every batch and runner exit 0.
The extended replacement case proves original RNOP v11 bytes are retained before
startup, profile conversion/replay is checkpointed before readiness, the decoy
retains its original bytes, a subsequent current-record class edit survives
SIGKILL and UUID rebinding, and the original request outcome remains committed.
No new cases or server launches were added. This closes the old-journal full-host
proof left open above; CI headroom and graphical/Windows acceptance remain open.

## Superseded plan-index evidence (archived 2026-11-22)

The following index text predates completed native storage removal. It is retained
for unique historical measurements and test references, not as current status.

### Earlier migration verification

The live NWN spellbook cutover is active in the worktree and the client builds.
Headless class removal/undo/redo and compatibility checks pass; full host crash
recovery, broader gameplay/UI checks, and legacy C++ storage retirement remain
unfinished. Do not treat this as a finished checkpoint.

The initialization/source divergence is fixed: acquisition preserves authored
spell rows; available capacity is queried from profile rules and occupied slots.
The existing 21 spellbook tests, two real-host crash-recovery cases and two-client
class-edit case pass in `spellbook-sparse-capacity/`. Both existing local spell-
control CPU tests also pass in `spellbook-local-controls/`, including sparse-slot
addition and exact removal/undo/redo. Local class fields and spell records now
publish through one combined native transaction; all 30 local class/spell,
compatibility and NWN policy checks pass in `spellbook-combined-local/`.
Five gameplay/serialization cases plus the four local control cases pass in
`spellbook-gff-slot-fix/`; legacy export now preserves empty slot positions and
exact spell rows on reload instead of shifting later assignments.
Unused native spellbook gameplay helpers have been removed. The full affected
build and 35 focused checks pass in `spellbook-native-api-retired/`; native
storage and old ability admission/history machinery still remain.
Recovery no longer falls back to native ability storage when a profile converter
is missing. The 46 operation and two class crash cases pass in
`spellbook-recovery-gate/`; missing-converter rejection preserves journal bytes.
Direct replay/checkpoint preparation now rejects unconverted legacy ability rows.
The derived-cleanup host fixture uses generic records; its case, two class crash
cases and 48 authoring cases pass in `spellbook-derived-record-host-granted/`.
Obsolete native history coverage was consolidated into the existing record case:
all 50 remaining history cases pass in `spellbook-history-consolidated/`, with
grant restoration, empty undo and owner expiry preserved. No test cases added.
The equivalent durable-envelope fixture is consolidated too: all 19 remaining
workspace-history cases pass in `spellbook-workspace-history-consolidated/`,
including exact inverse/event bytes and retirement metadata.
Native profile-derived ability cleanup expansion is removed; profiles must return
generic record changes. All 99 object/primitive assignment tests pass in
`spellbook-derived-native-retired/`; legacy journal conversion remains supported.
The runtime preparation API now returns only generic record candidates, with no
native ability-removal output. All 199 profile/NWN-policy/admission checks pass
in `spellbook-runtime-record-contract/`; invalid legacy hook output preserves
caller results and is rejected explicitly.
The shared Smalls preparation type also contains only generic record effects;
NWN source calculations use a profile-local type. All 202 profile, admission and
host/recovery cases pass in `spellbook-script-record-contract/` after rebuilding
both focused targets. Native storage/explicit ability admission still remains.
The unused native source-removal type/helper and its two implementation tests
are deleted. All 70 remaining ability, NWN policy and operation cases pass in
`spellbook-source-helper-retired/`; source scans find no removed-symbol callers.
Explicit native ability admission and its revision publication are removed;
legacy rows/grants reject before mutation. All 172 assignment/history/operation
cases pass in `spellbook-explicit-admission-retired/`. Cold effect compatibility,
capture/seed APIs and lower-level native storage/CAS still remain to retire.
Server native capture/seed APIs and the ability revision ledger are now deleted.
All 170 assignment/history/operation cases pass in
`spellbook-server-capture-retired/`; lower-level storage/CAS and compatibility
DTO retirement remain outstanding.
Lower-level native ability capture/CAS and its mixed-field transaction parameter
are deleted. All 228 mixed-field/profile/conversion/admission/history cases pass
in `spellbook-native-transaction-retired/`; eight obsolete cases removed. Native
component storage and serialization/accounting consumers still remain.
Broader gameplay/graphical acceptance and old native storage retirement remain
outstanding.

Current spellbook cutover: `nwn1.propsets.CreatureSpellbook.entries` is now the
NWN live store. Gameplay helpers operate on its value array, GFF/native JSON
loading supplies it, and class removals produce generic derived record effects.
The old spellbook API has been removed from `core.creature`. Local editor and
legacy export consumers use owned snapshots from the profile store; the old C++
DTO/component/journal machinery still needs retirement. The full client builds;
**21 ability +5 NWN class-policy tests** pass after the final layout checks.
A preceding **72-test ability/class/journal batch** passed, including exact class
undo/redo and conflicts after later spellbook changes. Full host crash recovery
and broader gameplay/UI acceptance remain pending. See
[live activation evidence](server-spellbook-storage-cutover.md#live-profile-store-activation--implementation-in-progress-2026-11-22).

Generic preparation, admission and legacy journal conversion prerequisites retain
their independent-profile evidence in the [cutover document](server-spellbook-storage-cutover.md).
The client record-edit pump has selected-object/publication guards and 69 prior
headless authoring checks; new NWN spell controls and graphical acceptance remain
pending. GFF compatibility and empty native-creature envelopes use the same
profile migration path; no source project files are rewritten during startup.

Historical native class-lifecycle prerequisites (superseded by the record-store
cutover above):  checked forward/inverse loadout effects
and RNOP v11 durable capture/replay/checkpoint overlays are implemented. The
latest 172 focused headless checks pass, including exact JSON overlay publication;
prior replay tests cover UUID rebinding after handle reallocation. Personal
loadout undo/redo now passes 150 focused and 18 durable-history compatibility
checks. RNHS/RNHI v11 loadout history envelopes now pass 164 related regressions;
this does not prove live undo-stack restoration after restart. Client loadout writes remain intentionally unavailable: the server derives
class lifecycle effects from admitted primitive writes. Class add/replace
controls now pass connected headless acceptance (details below). A bounded native source-removal capture
transform passes 171 related regressions. The generic profile preparation
adapter passes 142 profile/schema/native checks. NWN now derives cleanup from
the complete class candidate. Atomic combined admission now applies that cleanup
with class fields; 301 regressions pass, including actual NWN removal/undo/redo.
Production history grant routing now passes 47 host/authoring tests, including
revoked undo and exact saved JSON. Received class removal now passes 27 focused
checks, including actual owned-server blueprint and placed-creature removal,
undo/redo and exact saved spell-loadout JSON. Removal console routing also passes three focused client/connected checks.
Class replacement/cleanup now also passes uncheckpointed child-server kill and
UUID-rebound restart with exact JSON preservation; the two class crash cases and
feats regression pass three checks. Two-peer class replacement and feats
regressions also pass: disjoint same-file edits, independent undo/redo, stale-write
rejection and exact saved JSON. Two-workbench in-place/graphical acceptance
remains open; these network tests reacquire views. Server-supplied class add/replace choice records and
multi-page choice decoding pass 146 focused checks. The existing chooser now
acquires server options and commits paired field assignments. Add/replace, undo/redo
and exact saved JSON pass for blueprints and placed creatures against a child
server. Add Class console opening/selection and Change Class console routing
also pass three focused tests; 181 focused UI/admission/history checks pass. These tests reconstruct the
CPU scene during refresh, so they do not prove in-place graphical stability. See
[class authoring](server-class-authoring.md).

The fixed C++ ability-loadout row remains a specialized storage/edit contract,
not proof of profile-independent record collections. Feats use generic primitive
array assignments; migrating record-valued collections remains open in
[reflected record collection migration](server-record-collection-authoring.md). Do not add another
concept-specific wire contract to extend this coverage. RNPS v8 now carries shared reflected record schemas, with primitive-route
rejection verified in 229 headless schema/native-edit/profile regression tests.
Server-only record preparation now reuses explicit grants and whole-field revisions;
Cold revision restoration and guarded complete record capture are implemented;
247 headless schema/record/native-edit/profile regressions passed at that stage. Subsequent durable record operations,
history and client intent evidence follows. RNOP v12 reflected record encoding
passes all 40 workspace-operation tests, including mixed operations and legacy-byte
compatibility; operation-level record replay is now integrated (see evidence below).
Native record arrays now publish atomically with scalar/text fields (188 passing
native/assignment/history/operation regressions). Server mixed record effects and
revisions, forward/inverse packing and durable capture now pass 208 assignment/
schema/history/operation regressions. RNOP v12 operation-level restart replay now
passes the same 208-test suite, including UUID rebinding after object/schema reordering,
atomic restoration and duplicate rejection (`record-replay-validation-final/`).
Retained live record undo/redo and RNHS/RNHI v12 history encoding now pass
169 history/durable-history/operation/assignment tests (`record-history-validation/`),
including same-stream rebase, foreign ABA refusal and revoked grants. Record policy,
killed-host/client crash acceptance and client migration remain open; this does
not restore personal undo stacks after restart. Store-backed record recovery now
passes 62 operation/durable-history tests (`record-journal-validation/`): accepted
journal/history survive simulated loss before native publication, UUID replay,
CAF checkpoint and a second restart, with idempotent request outcomes retained.
Unsupported record client payloads now reject explicitly instead of being omitted
from intent identity/encoding; 78 adapter regressions pass. Versioned record client
intents and host profile-policy admission are still required. The selected-profile
record validator adapter now passes 134 profile/assignment regressions
(`record-policy-validation/`), with separate schema/field/column identities and
copied typed values. Granted server validation now passes 194 profile/schema tests
(`record-policy-admission-validation-fixed/`), proving authorization before policy
and unchanged native values/revisions. RNWQ v14 record capture selectors now pass
79 adapter tests (`record-query-validation/`); older query bytes are preserved.
RNWI v15/RNWC v13 record intent and baseline payloads now pass 80 adapter tests
(`record-payload-validation-bounds/`), including exact identity, malformed batches
and byte/cell limits. Host capture/intent routing now uses explicit record grants and selected-profile
validation; 48 host and 26 GNS peer tests pass (`record-host-validation/`). The generic
checkpoint participant is now integrated: 42 operation and 72 checkpoint tests
pass, including pre/post-publication JSON updates; expanded reverse/stale-value
checks pass all 42 operation tests (`record-checkpoint-reverse-validation/`).
This closes the cached checkpoint omission. Host-accepted record edits also reach
CAF files through ordinary checkpointing (48 tests in
`record-host-checkpoint-validation/`). Client/profile migration and removal of the
specialized ability contract remain the next gates. The client record gesture/capture
boundary now passes 68 client authoring tests (`record-client-validation-fixed/`),
including exact target matching, captured revisions, redo behavior and stale-value
rejection. Actual profile storage and widget migration are still pending. A profile-owned
legacy spellbook row converter now passes 10 native/migration tests
(`spellbook-migration-bounds-validation/`), preserving all unsigned flag bits and
rejecting partial/ambiguous conversion. It is not yet wired to live loading; the
storage cutover must update readers and class cleanup together. Its
[cutover design](server-spellbook-storage-cutover.md) now spells out shared loader/
checkpoint normalization, original-digest retention, decode-only journal
compatibility, and the single activation gate. The profile envelope adapter now passes 12 native/migration tests
(`spellbook-envelope-validation/`), preserving unrelated content and rejecting
ambiguous dual representations. Selected-profile dispatch is now implemented in component/propset loading and
checkpoint source preparation; 262 headless operation/checkpoint/migration/profile
tests pass (`profile-archive-normalization-validation-fixed/` and
`profile-archive-profile-regressions/`). Normalization alone writes nothing and
retains original digests. The NWN adapter remains unregistered until its live
storage/read/write cutover is complete.
Checked generic record-array binding/capture and atomic native record replacement are implemented; all 41
propset-edit tests pass, including non-NWN mixed-record cases, alias preservation
and rejected-batch rollback. UI/profile migration and killed-host acceptance remain unfinished.


### Earlier active-gate lifecycle notes

Class add/remove/replacement remain disabled pending their
   spellbook/lifecycle design. The lifecycle section now records the exact local
   behavior, measured 822-blueprint loadout sizes, native storage constraints and
   derived-effect requirements before implementation. Whole-loadout CAS per
   creature is selected initially; native bounded capture/staging/publication now
   passes 178 focused/regression tests, without embedding class/spell rules.
   Loadout staging now joins the native mixed transaction and shared owner limit;
   181 focused/regression checks pass. Explicit-grant server capture and shared
   loadout revision seeding/pruning now pass 106 authority/history/native checks.
   Server mixed mutation/effects and shared revision publication now pass 147
   focused/regression tests. History and encoding explicitly reject loadout
   partitions until their integration is complete. Profile-derived lifecycle
   policy, durability and controls remain; this does not enable those controls.
