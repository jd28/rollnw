# Server-owned profile collection authoring

> **Closed 2026-12-16.** Received Feats edits, console routing, two-client admission and crash recovery passed. Reflected records and the spellbook cutover retired the specialized ability path. See the [storage cutover](server-spellbook-storage-cutover.md). [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Tier 2. Design, 2026-11-19. Parent: [current plan](../server-client-plan.md).
First user-visible operation: add/remove a Creature feat using the existing Feats
workbench and `object.creature.set_feat`. Runtime array staging, durable admission, personal history and received Feats
controls are implemented. Connected add/remove, refresh handoff and crash recovery
pass; console routing is connected and tested. Automatic shell refresh and full
two-client workbench acceptance remain.
Inventory ownership/equipment and record-valued collections remain separate gates.

## Problem and observed inputs

The read path already supplies profile-declared array fields and catalogue values.
The command at tools/client/toolset_backend_object_commands.cpp:825 still resolves
an active native Creature and calls local ObjectEditBatch. A connected client has
no such native Creature. lib/nw/server/propset_assignments.cpp:61 deliberately
rejects dynamic arrays because element indices lack structural version tracking.
Removing that rejection would permit stale indices to address different elements.

NWN CreatureStats.feats is `array!(int)`. nwn1/creature_state.smalls:306/327 insert
and erase while preserving sorted, unique, nonnegative IDs. This is profile
policy, not a requirement on generic arrays. Existing selected feat presentation
already accumulates all received pages at an exact view sequence.

Read-only corpus inspection on 2026-11-19 found 822 native Creature blueprints in
The Awakening; all 822 have CreatureStats.feats arrays: minimum 0, median 17,
maximum 109 entries. This measures blueprint cardinality, not edit rates or placed
Creature distributions. A replacement of the largest observed array has 218
before/after integers (872 value bytes), plus bounded metadata. No source files
were changed. ASSUMPTION: most gestures change one feat on one Creature — affects
UI composition only; the authority must admit batches atomically.

Other actual profile arrays include integer skills, EncounterSpawn records,
Sound ResRefs and level-history records. They do not justify putting Creature,
Feat, Encounter or Sound field names into the common protocol. This first primitive
array contract does not pretend to cover record graphs, nested arrays or TextRefs.

## Architecture decision and simplification

Use one typed whole-field array replacement batch addressed by existing propset
schema/field identity and live ObjectHandle. A row carries expected and desired
primitive arrays plus an expected field revision. Whole-array equality is deliberate:
adding/removing entries changes indices. Two different fields/objects remain
independent; concurrent edits to the same array reject for recapture. Do not rebase
indices silently or claim independent undo for two changes to the same array.

Reuse the existing primitive columns (int32, finite float32, canonical bool),
profile schema/domain checks, selected-profile validation, compact durable journal,
UUID/path rebinding and personal inverse history. No `set_feat` wire opcode, no
whole-object JSON on each edit, no client native replicas, and no universal graph
mutation API. Feat sorted/unique policy belongs to the NWN profile and its existing
command/presentation mapping; a second profile may use ordered duplicates.

Keep scalar/fixed-array assignments and their current frame identities unchanged.
Dynamic-array rows are a distinct versioned partition: zero-length arrays are valid,
metadata explicitly includes both lengths, and a whole-field revision replaces
per-index revisions. Do not reinterpret the existing equal-extent scalar metadata.

## Batch transform contract

| Boundary | Input -> output | Owner/lifetime | Failure policy |
| --- | --- | --- | --- |
| Capture | Up to 128 unique owner/schema/field targets across 16 owners -> complete primitive arrays and field revisions | Owned response; existing grants and Runtime generation | Reject transient, unsupported, duplicate, stale, unauthorized or oversized targets atomically |
| Prepare | Expected/desired primitive arrays -> owned staged buffers, checked backing-node indices and versions | Server owner thread; scoped prepared token for current Runtime generation | Validate all values, exact source arrays and profile rules before publication; failure preserves native storage |
| Durable commit | Prepared arrays -> canonical named-field operation rows with path/UUID owners and before/after values | Existing SQLite journal/receipt/history transaction | No success reply or native publication before durable acceptance; storage failure drops staging |
| Publish | Staged buffers -> existing component-array storage, field revision increment and dirty field publication | Exclusive owner-thread commit interval | No allocation, script execution or failure after durable acceptance; preserve HeapPtr alias identity |
| History/replay | Reverse whole-field rows with expected committed revision/value -> same preparation path | Existing stream history and restart binding | Reject intervening same-field edits; unrelated fields survive undo; replay never trusts old ObjectHandle numbers |
| Client display | Existing Feats selection + received array/catalogue -> typed field replacement, then subscribed refresh | Existing workbench controller and session leases | No optimistic native write; retain selection/scene, show denial and recapture stale data |

Ranges: reuse the 128-field/16-owner limits and 16,384 aggregate primitive-element
budget, counting expected and desired elements together. Each field also respects
the existing 65,536 snapshot-array limit. Existing 64 KiB intent and snapshot/transfer
byte caps still apply independently; account for metadata before allocation and
reject a batch that exceeds either cap. Never truncate a collection for editing.
Empty arrays and empty-to-nonempty transitions must be explicit test cases.
A capture larger than the mutation budget is viewable but is not editable through
this first bounded replacement contract; report size and limit plainly.

## Native storage design and costs

ObjectValueComponent currently owns ComponentArray nodes addressed by stable HeapPtr
indices. ComponentArray has contiguous bytes plus size/capacity; ordinary VM
append/resize/set methods can allocate. Runtime::prepare_propset_fields currently
borrows same-extent primitive bytes, which cannot safely publish a resize.

Add a checked prepared replacement path through Runtime/PropsetPoolManager and
ObjectValueComponent. Stage contiguous primitive buffers without mutating the live
array, then exchange buffer/size/capacity inside the existing node. Do not replace
its HeapPtr or allocate a new retained node on every edit. PropsetPool.cpp:564
already creates a zero-capacity component-array node for every array field when
the propset is materialized. Require that existing node, including for empty
arrays; a missing propset/node rejects rather than introducing a creation path.
Publication must not create nodes or grow owner tables. Reject unsupported managed element
types before staging; primitive replacement must not clone nested value graphs.
Prepared tokens must be invalidated by service generation and backing owner/field
identity, and must not dereference a destroyed Runtime during destruction.

On Linux/Windows desktop CPUs, capture/comparison/staging are linear in selected
array elements, with bounded copies into staging and the durable operation. The
common feat gesture scans a small contiguous integer array. Publication exchanges
buffers and marks selected fields dirty; old buffers can be freed after publication.
Native object lookup is required at the identity boundary, but subsequent staging
uses node/field indices, not per-element object pointers. No measured latency claim.
The existing IArray interface is reused; no engine-wide array or VM rewrite.

## Implementation map and gates

1. **Runtime preparation/publication.** Extend ObjectValueComponent,
   PropsetPoolManager and the Runtime edit API with bounded primitive-array batch
   staging. Prove growth, shrink, empty transitions, stable HeapPtr aliases,
   late-row atomic failure, stale token rejection and no per-edit retained-node
   growth. Do not expose unchecked raw replacement to UI code.
2. **Authority and compact history.** Add the array partition to object assignment
   capture/preparation/effects and field revisions. Use canonical schema/field names
   in durable rows and whole-field inverse operations. Implement rollback/replay/
   checkpoint patching before network admission. Preserve unknown source JSON fields.
3. **Versioned transport and grants.** Extend existing capture/intent/durable codecs
   explicitly. Old bytes remain unchanged. Batch caps, malformed lengths, primitive
   mismatch, nonfinite floats, duplicate targets, unauthorized fields and late-row
   failures need atomic-output tests. Require current collection authority rather
   than accepting a raw owner/field merely because it exists.
4. **Real Feats control.** Bind `object.creature.set_feat` to the received target and
   profile-declared field. Reuse the complete received array and rules catalogue;
   construct the changed sorted set using NWN policy. Route capture/submission through
   the existing authoring queue. Profile validation rejects invalid sets on the server.
   Keep the local standalone path where it is still supported.
5. **Acceptance.** Normal add/remove, duplicate no-op, denial, stale same-array
   conflict, disjoint-field two-client edits, personal undo/redo, lost reply retry,
   SIGKILL recovery, source checkpoint and retained workbench/scene selection.
   CPU/network tests are necessary; graphical/Windows acceptance stays explicitly open.

Complete these gates for Feats before adding another collection widget. Then use
measured input shapes to extend the same field-identity contract to other supported
primitive collections. ResRef/record/nested collections, inventory ownership and
full editor coverage remain requirements, not implied completion from this slice.

## Questions to settle in implementation before enabling edits

- Empty storage was inspected: materialized propsets already own array nodes,
  while capture marks absent propsets as absent. No edit-time node reservation or
  never-materialized-field creation is needed for this slice.
- Ensure all admitted array publications advance the whole-field revision, including
  restoration. Ordinary script writes to persistent authored fields must not bypass
  authority; audit those routes rather than asserting that value comparison detects
  every ABA history. Transient simulation arrays remain outside durable authoring.
- Existing scalar admission supplies reflected domains, not a general array-value
  validator. Specify the minimal typed batch validation hook before implementation:
  owner/schema/field rows plus typed before/after columns must be inspectable without
  publishing them or requiring a temporary live mutation. Keep NWN's sorted-unique
  Feat rule in that profile hook, not in common native array storage. Do not weaken
  rollback to accommodate a mutating validator. This design detail remains open.

## Runtime implementation contract (2026-11-19)

Reuse PropsetFieldBindings/PropsetSnapshot and the existing exclusive prepared-token
lifetime. Add prepare/publish_propset_arrays alongside fixed-field edits; before
and after rows identify the same owner/binding/primitive but may have different
whole-array counts. Both columns remain packed and total equals count, first=0;
empty arrays are valid. Reuse current reflected layout validation in
PropsetPoolManager::prepare_primitive_field, extending its private storage result
with the already-owned component node. Change its private byte-borrow helper to
return validity separately from an empty span; empty is data, not failure.

PreparedPropsetArrays owns per-changed-field byte buffers and node indices plus
borrowed PropsetHeader pointers solely for dirty marking. Runtime/pool generation
checks precede publication; the existing exclusive interval forbids scripts, GC,
object/array/service changes between prepare and publish. Publication swaps the
ComponentArray buffer/size/capacity in the existing node, then marks fields dirty.
Move/discard never dereferences native storage. No new lifetime counter or owner
registry is needed. Existing immediate single-field replacement is insufficient:
it reserves and mutates live storage, and cannot roll back a later batch failure.

Runtime checks type/layout, finite floats, canonical bools, unique whole-field
rows, exact bitwise expected values and existing limits. It grants no authoring
permission and supplies no game-rule validation; those remain authority work.
Tests must include all primitive columns, newtype integers, growth/shrink/empty,
unchanged node/array identity, dirty flags, late mismatch, invalid input and token
move/consume behavior. Do not enable dynamic server assignments as part of this
runtime step. The profile validation hook remains an admission-layer design task.

Runtime evidence (2026-11-19): `prepare_propset_arrays` and `publish_propset_arrays`
now stage bounded whole primitive fields and exchange buffers in existing nodes.
Empty storage is validated independently of the empty byte span. Unique selected
field layouts are described once per batch; no new per-element VM values or nodes
are created. Tokens own replacement/retired buffers and reject a replacement
Runtime generation before destination access. The existing exclusive interval
remains required; these tokens are not safe to keep across arbitrary object or
script mutations.

The workspace-target test binary builds at `-j2`. **68 tests pass** in
`tmp/server-client-verification/runtime-array-replacements`: 37 native edit cases
and 31 primitive-authority cases. Four new cases cover integer-newtype/float/bool
growth, shrink and empty transitions; exact float bits; unchanged IArray identity
and node count; dirty flags; move/consume/no-op tokens; late expected-value failure
preserving both live state and a prior ready token; malformed/nonfinite/oversized
input; and stale-Runtime rejection with freed native destinations. Existing fixed/
scalar/element edits remain green. Formatting and diff checks pass. No measured
latency claim, GUI run, durable array operation or newly enabled control follows
from this result. Next: profile validation contract, whole-field revisions and
compact inverse operations, then transport and the actual Feats control.

## Whole-field authority capture (2026-11-19)

Reuse PropsetVersions with UINT32_MAX reserved as the dynamic-array whole-field
slot (valid element indices are below 65536). Scalar/fixed counters keep their
existing keys and admission. Cold seed binding accepts that sentinel only for an
assignable dynamic field with existing valid storage; per-element dynamic seeds
and sentinel scalar seeds reject. Existing prune/epoch/owner lifetime rules apply.

Add a separate array capture batch: ordered target/primitive rows, explicit packed
before/after offsets and counts, and one expected field revision. Grants explicitly
name whole fields; a page-range read grant is insufficient. Capture is <=128 unique
fields/16 owners, discovers lengths before acquiring values, and rejects combined
before/after counts above 16384. Empty fields are valid. Reuse bounded native
snapshot pages; do not bypass reflection or truncate a field. Output publication
is atomic and capture never inserts counters or materializes missing components.
This supplies no live mutation/network route: revisions still need prepared
publication and durable inverse operations before Feats can be enabled.

Capture evidence (2026-11-19): the server capture and whole-field seed contract is
implemented. Native snapshots require a requested count of 1..128, so length
discovery uses one-element probes (empty arrays return zero values), then reads
bounded pages only after the combined size check. Native capture results are
evaluated before passing their diagnostic to `require_with_context`, preserving
the failure message independently of C++ argument evaluation order.

The workspace-target binary builds at `-j2`; **71 focused tests pass** in
`tmp/server-client-verification/array-authority-capture-final` (34 authority,
37 native edit). New authority cases cover empty and 300-element arrays, exact
before/after values, no counter creation during reads, missing/duplicate/wrong-
shape grants, duplicate requests, combined-budget rejection preserving output,
whole-field revision restoration, invalid seed indices, and destroyed-owner
pruning/rejection. Existing dynamic-through-scalar rejection remains green.
No GUI run or capture latency measurement was performed. This is capture and
seed support only: array commit, profile validation, durable history/replay,
wire routing and the Feats control remain incomplete.

## Whole-array server preparation (2026-11-19)

Tier 2 continuation. Inputs are the bounded captured before/after primitive columns
and explicit whole-field grants above; ordinary Feats gestures change one short
integer array, but batches remain authoritative. Reuse native prepared arrays and
the existing sparse revision staging/merge, extracting its slot guard/staging and
capacity-finalization steps for both scalar and array preparation. Do not copy the
100000-slot table or allocate during publication. On Linux/Windows owner threads,
preparation costs linear value validation/copy plus binary revision lookups;
publication merges newly inserted counters using the existing backwards merge.
No latency claim is made without measurement.

Array admission validates epoch, exact whole-field permission, unique bounded
owners/fields, packed primitive columns, reflected type/extent, integer domain,
finite floats/canonical bools, expected field revision and native source values.
Stage changed-only owned before/after batches (row.version is the pre-commit
revision; the accepted revision is row.version+1). No-op fields still check their
guards but allocate no counters. Preserve the old ready output on failure.
Publication checks exact receivers, swaps native buffers, publishes counters and
moves the changed batch without allocation. All borrowed lifetimes obey the same
exclusive synchronous interval as scalar edits. A later durable caller must log
those staged changes before publication. Profile array-rule callbacks remain a
separate required gate before exposing Feats.

Done for this step: growth/shrink/empty/no-op, stale values/revisions, late invalid
rows, failed replacement of a ready token, moved/consumed tokens, receiver mismatch
and shared scalar-counter regression tests pass. No transport/control is enabled.

Preparation evidence (2026-11-19): server prepare/publish now checks whole-field
grants, reflected type/extent and integer bounds; stages native replacements and
changed-only owned batches; and advances each changed field revision exactly once.
Scalar and array paths share the extracted slot guard/staging and capacity-finalize
steps, retaining the original backwards counter merge. Publication allocates no
buffers and runs no script. Invalid receivers leave readiness intact; success
consumes the native token once. Failed preparation preserves a previous ready
output. Native description errors now capture the result before reading its error
string, avoiding argument evaluation-order dependence.

Build succeeded at `-j2`. **122 tests pass** in
`tmp/server-client-verification/array-authority-admission`: 37 primitive authority,
37 native edits, and 48 mixed object-assignment cases. New authority tests cover
growth/shrink/empty/no-op publication, unchanged state before publication, changed-
only effects, exact table receiver checks, moved/consumed tokens, failed replacement
of a ready token, stale values and whole-field revisions, and late two-owner batch
failure followed by successful atomic publication. No latency or GUI claim follows.
Profile callbacks, durable array journal/history/replay and the Feats client route
are still required; this primitive is not yet called by workspace authoring.

## Durable array record partition (2026-11-19)

Tier 2 continuation. Existing RNOP v1-v8 primitive groups assume equal before/after
lengths and element indices. Preserve their bytes. RNOP v9 appends whole-array
rows (owner/descriptor table indices, before_count, after_count), followed by
packed typed before/after columns. Reuse the existing durable path/UUID owner and
profile schema/field descriptors; never store live ObjectHandles or revisions.
Rows implicitly consume their respective typed columns in row order. Empty sides
are valid, but unchanged rows and unused tables/values reject. Up to 128 total
primitive/array groups, 16 owners and 16384 combined scalar/array values for v9;
existing record/aggregate byte budgets remain. Mixed text/scalar operations can
share records; existing exclusive inventory/tile/membership families cannot.

Implementation: extend workspace_operations.hpp and view_protocol_operations.cpp,
with malformed/truncated/typed/no-op/budget/legacy-encoding tests in
server_workspace_operations.cpp. The transform is linear in serialized values,
with existing bounded owner/descriptor uniqueness checks on CPU; no performance
claim. Current replay and checkpoint entry points must explicitly reject array
records until integrated, preventing silent data loss. This codec is not a live
editing or durability-completion gate. Subsequent work binds/replays the named
fields, stages JSON array replacement, and connects admission/history/controls.

Codec evidence (2026-11-19): RNOP v9 whole-array rows and typed columns now encode
and decode with the existing owner/descriptor tables and bounded transactional
outputs. Scalar/text records can accompany arrays; exclusive mutation families
reject mixtures. Native replay and checkpoint staging explicitly reject arrays
pending integration. No live operation emits these records yet.

The target builds at `-j2`; **96 tests pass** in
`tmp/server-client-verification/array-journal-codec` (32 operation cases and 64
intent/history adapter cases). New tests cover mixed legacy/array roundtrips,
integer growth with duplicates/order preserved, float signed-zero bits, boolean
shrink to empty, every truncated prefix, exact older encoding after removing the
new section, bad owner/descriptor/shape/counts, duplicate/no-op rows, unused values,
the 16384-value boundary and explicit replay rejection. Formatting/diff checks
pass. These are codec/guard results, not crash-recovery or editable-Feats acceptance.

## Whole-array checkpoint overlay (2026-11-19)

Reuse PreparedWorkspaceCheckpointUpdates field staging/event/byte accounting.
RNOP array rows resolve existing path/UUID owners and reflected dynamic primitive
fields. Capture native array length and bounded pages; require exact expected or
published desired values according to the existing caller phase. Independently
compare staged JSON with the recorded whole before array (null/missing is accepted
only for an empty before array), then replace only that field in the staged delta.
All sibling fields, unknown metadata and graph identities remain intact. Errors
preserve the prior prepared output and all staged documents. Empty desired arrays
serialize as JSON arrays. Integer JSON expectations must be range checked before
int32 conversion; floats use exact float32 bits and booleans require JSON bool.

Costs: bounded linear reads and copies of selected arrays plus existing JSON event
and byte measurement; no full-document serialization during preparation. Native
capture uses existing pages, with no materialized client objects or new storage
layer. Tests must exercise unpublished/published checks, empty/grow/shrink,
wrong source/native values and no partial replacement on late failures. This
connects checkpoint staging only; native journal replay/history remain gated.

Checkpoint evidence (2026-11-19): whole-array rows now stage replacements through
the existing field transaction and event/byte accounting. Native values are read
with bounded snapshot pages; source JSON is independently checked against recorded
before values. JSON integer checks now reject out-of-int32 values before conversion,
including values whose low bits would otherwise match. Scalar/fixed-array checks
use the same corrected integer validation. Only the selected array field is replaced.

Build succeeded at `-j2`; **102 tests pass** in
`tmp/server-client-verification/array-checkpoint-overlays-final`: 70 checkpoint
cases and 32 operation cases. New tests exercise a 300-element growth, shrink,
empty replacement, published-state overlay, unchanged archived subtree before
publication, sibling/unknown-data preservation, and late source mismatch preserving
a previously prepared scalar patch. The full checkpoint suite also validates the
existing failure, accounting and publication contracts. Native replay remains
explicitly rejected until integrated; no Feats client control is enabled yet.

## Mixed native array transaction (2026-11-19)

Extend existing PreparedObjectFields rather than chain standalone scalar and array
publishers. The shared native batch accepts optional expected/desired array
snapshots using the same reflected bindings. Before any publication it checks all
native receivers/generations, including the array token; publication then performs
only the existing unchecked stores/swaps. Reject any owner/binding selected by
both an element edit and a whole-array edit. Combined primitive rows <=128,
combined owners across all families <=16, and when arrays are present combined
before/after primitive elements <=16384. Empty optional arrays add no prepared
array token; nonempty columns without rows reject. Borrowed lifetime and failure-
atomic output match existing ObjectText contracts. No profile-specific policy.

Reuse Runtime's existing private checked/unchecked publication split for arrays,
accessible only to the mixed native coordinator. Input snapshots remain caller-
owned; prepared buffers own replacements until publish/discard. Cost is bounded
linear preparation over selected values and existing native destination stores;
no performance claim or new dispatch layer. Files: ObjectText.hpp/.cpp,
smalls/runtime.hpp, propset_edits.cpp, tests/objects_text.cpp. Tests cover mixed
scalar/array/text publication, conflicting late rows preserving a prepared token,
overlapping selection rejection, and existing native/server mixed regressions.
Server revision staging/replay integration follows this native atomicity step.

Mixed-native evidence (2026-11-19): PreparedObjectFields now owns an optional
whole-array token, enforces shared owner/primitive-row/value limits, and rejects
overlapping whole-field/element selections. Its pre-publication check includes
the array Runtime/pool generation. Arrays use the same private checked/unchecked
publication split as existing native primitives; no fallible operation follows
the first store. Empty optional array columns require no array preparation.

Build succeeded at `-j2`. **159 tests pass** in
`tmp/server-client-verification/mixed-native-arrays`: 74 native edits, 37 primitive
authority and 48 mixed authority cases. New tests publish scalar, whole-array and
localized text changes together, retain the original ready batch after a later
invalid scalar expectation, preserve all native values before publication, consume
moved tokens once, and reject overlapping element/whole-array targets. Formatting
and diff checks pass. This verifies the native transaction boundary, not integrated
server array history/replay or editable Feats. Those remain the next connection work.

## Shared server scalar/array admission (2026-11-19)

Extend ObjectAssignmentBatch/Effects with an optional array partition and explicit
whole-field grants on preparation. Reuse native mixed publication just verified.
Extract array metadata admission and changed-row/counter staging from standalone
array preparation; standalone and mixed entry points use those same transforms.
Validate packed column offsets, finite values, canonical bools, unique fields,
16-owner/128-row/16384-value bounds before indexing, then stage exact revisions.
Scalar and array counters share one final capacity reservation and one backwards
merge. Native preparation remains the final expected-value check before durability.

Inputs/outputs and lifetimes retain existing native/schema/value contracts; grants
are never inferred from array payloads or read pages. No extra object identity or
full revision-table copy. Costs are bounded metadata/value scans and existing
sparse revision lookups/merge. No measured latency claim. Existing history/wire/
durable capture paths must explicitly reject array partitions until integrated;
never report success after dropping them. Verify mixed change/late failure/no-op,
permission rejection and old scalar/native regressions before enabling callers.

Shared-authority evidence (2026-11-19): standalone and mixed array admission now
reuse packed metadata validation and changed-row/revision staging. Mixed batches
accept explicit whole-field grants and feed arrays into PreparedObjectFields.
Scalar and array counters finalize capacity together and publish with one merge;
no-op array effects normalize to an absent partition. The legacy scalar and
tile-only callers explicitly finalize their existing counter preparation.
History packing/admission and durable effect capture reject array effects until
their inverse/journal integration is connected; they cannot silently omit arrays.

Build succeeded at `-j2`; **267 tests pass** in
`tmp/server-client-verification/mixed-server-arrays`: 50 mixed authority, 37
primitive authority, 74 native edits, 64 intent/history adapters and 42 history
cases. New tests cover explicit-grant rejection, shared scalar/text/array native
publication and revisions, a late array revision conflict preserving a previous
ready batch, no-op revision stability, and rejection by unfinished history/durable
capture paths. Formatting/diff checks pass. Next: named-field replay and inverse
history, then profile validation and the actual Feats command route.

## Named-field array replay (2026-11-19)

Reuse prepare_workspace_operations' exact path set, selected-profile checks,
UUID rebinding, descriptor/type-chain matching and serializer reachability. Resolve
RNOP array groups into whole-field assignment rows using recorded before/after
columns and current whole-field revision guards. Only this trusted recovery path
synthesizes grants; peer admission continues requiring explicit grants. Feed all
partitions into the shared mixed transaction. No native writes occur until its
normal publication. Remove the temporary array replay rejection only after tests.

Cost: bounded owner/field resolution and linear copying of <=16384 values into the
existing preparation data, without whole-document serialization. Tests: mixed
scalar/text/array replay across service restart with reordered native fields and
object handles; duplicate replay rejection; late value conflict preserving a ready
batch; growth/empty/shrink exact values. Durable effect capture and stream-history
integration remain separate gates, so this alone does not enable editing controls.

Replay evidence (2026-11-19): RNOP v9 arrays now resolve through the same durable
owner, descriptor and serializer checks as scalar fields. Current field revisions
guard the reconstructed batch, while recorded before values remain authoritative;
fresh guards never erase those expectations. Whole-field recovery grants are
derived only after trusted record validation and passed explicitly to mixed
admission. The temporary native replay rejection is removed.

Build succeeded at `-j2`; **148 tests pass** in
`tmp/server-client-verification/array-native-replay`: 34 operation cases, 50 mixed
authority cases and 64 intent/history adapter cases. New tests replay mixed
scalar/text/array records after a service restart with reordered fields/objects and
different handles, reject duplicate replay, preserve a ready transaction after a
late array expectation mismatch, and replay empty/growth/shrink transitions with
successive whole-field revisions. These are native replay tests, not a completed
SQLite history/bootstrap or child-server crash acceptance for array authoring.
Durable effect capture, inverse stream history, profile validation and Feats UI
routing remain required. Formatting/diff checks pass.

## Array effect packing and durable capture (2026-11-19)

Share pure bounded array metadata/value validation with admission, without native
reads or copying snapshots just to validate. Forward packing retains accepted
before/after rows and pre-commit revision; inverse packing swaps sides, offsets and
counts and uses revision+1. Validate changed-only rows and reject exhausted/invalid
revisions, malformed columns, duplicate targets and stale schema epochs atomically.
No live owner lookup is required for packing; later admission resolves liveness.

Mixed effect packing includes arrays in the common field/owner/value and byte
budgets. Durable capture reuses selected schema descriptors and serializer reachability,
then records array groups/columns using path/UUID owners. Stream-history admission
remains explicitly fenced until its conflict/retention/reconnect integration is
complete. Tests cover grow/empty inverses, stale same-field guards, malformed-effect
output preservation and actual capture/encode/restart/replay of mixed effects.
Cost is bounded linear validation/copy of selected columns; no document serialization
or network-specific profile vocabulary is introduced.

Packing/capture evidence (2026-11-19): array admission and effect packing share
pure bounded validation. Forward/inverse packing validates changed-only effects;
inverse swaps complete sides/counts/offsets and advances the expected revision.
Mixed packing includes array owners/rows/values in combined limits. Durable effect
capture now emits RNOP v9 groups/columns through the same selected descriptors,
serializer checks and path/UUID identity table as other edits. The temporary
mixed packing/durable-capture rejection is removed; stream-history admission
remains explicitly gated pending its conflict/retention/bootstrap integration.

Build succeeded at `-j2`; **228 tests pass** in
`tmp/server-client-verification/array-inverse-capture`: 38 primitive authority,
50 mixed authority, 34 operation, 42 history and 64 intent/history adapter cases.
New coverage applies an inverse and its reverse, rejects the old inverse after
the values return to the same contents (revision/ABA protection), preserves
output on malformed/no-op effects, and captures/encodes/decodes actual prepared
array effects before replay after service restart. Existing mixed/native behavior
remains covered by the preceding regression evidence. Formatting/diff checks pass.
Personal stream undo/redo and Feats UI are not claimed by these pure inverse tests.

## Personal array history integration (2026-11-19)

Tier 2 continuation. Patterns: `object_history.cpp::stage_entry/stage_rebases`
retain changed effects, sorted slot indices and guard patches; `workspace_history.cpp`
encodes live-lifetime history independently of restartable RNOP recovery. Reuse both.
Input is admitted mixed batches, <=128 primitive fields/16 owners and <=16384
combined array/scalar values. The observed creature collection sizes above motivate
whole-field replacement; no assumption of sorted or unique values in the engine.
Schema metadata is stable per runtime; values/guards change per accepted edit.

Decision/transform: explicit array grants -> existing mixed admission -> retained
array effects plus active guards -> inverse admission -> same-stream guard rebases.
Arrays keep original effect order on the wire and a sorted index for matching.
Add arrays to owned-byte accounting and owner expiry. Append RNHS/RNHI v9 count
and guard columns; preserve older bytes. Runtime history remains live-lifetime,
while RNOP path/UUID recovery handles restart; no new restartable undo is promised.
Failure preserves prior prepared output. Foreign stream edits must never rebase
personal guards, including value-return/ABA cases. Grants are rechecked on undo.

Components: modify object_history.hpp/.cpp and workspace_history.cpp/.hpp; add
native history and durable envelope tests. Cost on the Linux owner thread is
bounded retained value storage, sorted <=128 row indices and linear matching per
retained stream entry (<=128). No full-document serialization. Handle access is
required by native object identity; history matching uses contiguous indices.
Simplification: reuse existing inverse packing, retention, revision ledger and
prepared publication rather than another history system. Done: grow/shrink/empty
undo/redo, sequential same-stream rebasing, disjoint edits, foreign ABA conflict,
revoked grants, owner expiry, durable metadata patch offsets and regression tests.
Profile rules and client collection controls follow this integration.

Personal history evidence (2026-11-19): native stream history now retains whole-array
values, active guards, sorted matching indices and owner dependencies within the
existing byte limits. Explicit whole-field grants are required on edits and
compensations. Same-stream inverses rebase only matching prior revisions/values;
foreign edits never rebase personal guards. Empty/grow/shrink transitions and
mixed scalar/array undo/redo use the existing atomic native publication.
RNHS/RNHI v9 appends array counts/guards in original effect order; v1-v8 encodings
remain unchanged. Durable captures reuse RNOP v9. These encode-only live-lifetime
history envelopes do not introduce restartable undo; crash replay remains RNOP.
The existing network codec explicitly rejects unsupported array-bearing payloads
until its array framing and host routing are implemented, rather than omitting
those values from request identity/encoding.

Build succeeded at `-j2`. `tmp/server-client-verification/array-personal-history`
passes **233 tests** (45 native history, 66 adapters, 50 mixed assignments,
38 primitive assignments, 34 operations). The follow-up
`array-personal-history-mixed` passes **113 tests** (46 history, 67 adapters),
including late-conflict preservation of an already prepared mixed transaction
and independent scalar/array durable guard offsets. Other new cases cover
sequential undo/redo, disjoint foreign scalar edits, foreign array ABA rejection,
revoked grants, no-op retention, owner expiry and exact durable retirement events.
No GPU process was launched. Diff/format checks pass. Profile collection rules,
network capture/assignment framing, host/peer admission, received Feats controls
and actual child-server/two-client collection acceptance remain unfinished.

## Network assignment framing (2026-11-19)

Tier 2 continuation. Runtime profile tile hooks execute the VM; prepared native
array tokens forbid scripts/GC until publication. Collection policy validation
must run before that exclusive preparation interval, not inside a prepared-token
replacement. Keep this constraint for host integration; no temporary live mutation
is an acceptable validator implementation.

Independent next transform: extend RNWI assignment intents with v13 typed
whole-array rows, using existing ObjectAssignmentBatch, Encoding::values and
bounded Decoding::count. Input is <=128 combined primitive fields/16 owners,
<=16384 combined before+after values when arrays occur; owner/schema/field IDs are
opaque to the codec. Preserve ordered duplicates and float bits. Output is a
bounded <=64 KiB frame or stable request digest; unknown versions, bad packing,
unused columns, nonfinite floats, noncanonical booleans, mismatched epochs,
duplicate or scalar/whole-array overlapping targets reject atomically.
Array rows follow the v6 assignment columns (including preceding empty counts),
then ordinary discards; tile/lifecycle/placement mixtures remain rejected.
Older frames keep exact bytes and digests. Cost is linear selected-value copying
and <=128-row duplicate checks on the owner CPU, no objects/files/scripts read.
Reuse batch codec/error semantics; no profile names or Feat logic on the wire.
Implement workspace_intents.cpp/.hpp and protocol tests. Done: typed roundtrips,
empty sides, exact bits, identity sensitivity, truncation/malformed/budget rejection,
older golden identity regressions. Capture framing and host routing remain next.

RNWI v13 evidence (2026-11-19): whole-array assignment frames and stable request
identities now include target, primitive, revision, exact lengths/offsets and typed
before/after columns. Empty sides, ordered duplicates and float signed-zero bits
are preserved. Existing v1-v12 identities/frames remain unchanged. Shape validation
rejects malformed columns, overlapping field/element destinations, foreign epochs,
nonfinite values and invalid booleans before publishing any batch output. Native
permissions/schema resolution and profile rules are not inferred by the codec.
Capture replies still explicitly reject arrays until their framing is implemented.

Build succeeded at `-j2`; **200 tests pass** in
`tmp/server-client-verification/array-intent-frames` (70 intent/history adapters,
46 native history, 50 mixed assignments, 34 operations). Tests cover every truncated
prefix of a mixed typed-array frame, trailing data, unchanged output on late batch
failure, whole-field revision/value/float-bit digest sensitivity, a 16384-value
boolean payload, over-budget rejection and the distinct 64 KiB transport limit.
No GPU process launched. Formatting/diff checks pass. Capture request/reply framing,
profile validation before native preparation, host/peer routing and actual Feats
control acceptance remain open; this is not a completed client collection feature.

## Array capture framing (2026-11-19)

Reuse the existing batched capture request/reply protocol. RNWQ v12 appends
1..128 whole-field selectors (owner/schema/field) after ordinary v7 selector
columns; RNWC v11 reuses RNWI v13 assignment columns with identical before/after
values and lengths. <=128 combined primitive fields, <=16 owners, <=64 KiB frames;
reply values obey the combined 16384-value limit. Empty arrays are valid baselines.
Queries reject duplicate/overlapping targets and mixtures with exclusive terrain,
placement, lifecycle or preview operations. Variable free-name flags remain a
separate capture (no current UI gesture needs this combination). Errors preserve
all output rows; this layer neither resolves handles nor grants permissions.
Cost is linear copying plus bounded selector matching, no VM/file access.
Modify workspace_intents.hpp/.cpp and tests; prove query/reply roundtrips,
exact float bits, empty baselines, changed/failed baselines and truncation rejection.
Host/peer validation must reject unavailable array capture until wired explicitly.

Capture framing evidence (2026-11-19): RNWQ v12 whole-field selectors and RNWC
v11 baselines now roundtrip through the shared bounded codecs. Replies validate
identical lengths/offsets and exact typed values on both sides, including float
signed zero and empty arrays. Duplicate/overlapping selectors and exclusive-family
mixtures reject atomically. Host process_capture explicitly answers unavailable
for array queries until peer grants and policy admission are integrated; it cannot
silently return a partial scalar-only baseline for a mixed request.

Both targets/transport binaries build at `-j2`; **92 tests pass** in
`tmp/server-client-verification/array-capture-frames` (72 adapters, 20 peer-authoring
cases). New tests cover mixed scalar/array queries, every truncated query/reply
prefix, empty array baselines, exact signed-zero bits, changed/failed baseline
rejection and whole-batch output preservation for invalid selectors. Existing peer
regressions pass; these do not claim actual network array capture is enabled.
Formatting/diff checks pass; no GPU launched. Next: host whole-field grants and
capture integration, selected-profile policy before native preparation, Feats UI,
and end-to-end commit/undo/restart/two-client collection acceptance.

## Host whole-array capture (2026-11-19)

Extend WorkspaceAuthoringGrant with an explicit whole-field grant span, and the
existing capture_workspace_assignments batch with whole-field selectors. Reuse
capture_propset_array_assignments for schema, grants, revision and value capture;
stage with existing scalar/text capture and publish only complete output. Check
combined <=128 primitive fields/16 owners/16384 before+after values before exposure.
Reject exclusive tile/placement mixtures and overlapping element/whole-field
selectors. No mutation, receipt consumption, script execution or disk writes.
Inputs are trusted host grants plus caller selectors; failure preserves output.
Cost is bounded selected-value copying and owner deduplication, no new cache.
Verify native baseline values/revisions, denied/stale/overlap requests and retained
output. Transport array capture remains unavailable until peer grant derivation.

Host capture evidence (2026-11-19): capture_workspace_assignments now accepts
whole-field selectors under an explicit WorkspaceAuthoringGrant::arrays span.
It stages array capture with existing scalar/text capture, rejects overlapping
selectors/exclusive mixtures and checks combined owner/field/value budgets before
publishing output. No acceptance or durable sequence is consumed. Array mutation
grants are deliberately not forwarded to history until profile validation exists.
Transport still explicitly answers unavailable for array selectors pending peer
scope/grant integration.

Transport target builds at `-j2`; **65 tests pass** in
`tmp/server-client-verification/array-host-capture` (45 host/bootstrap, 20 peers).
The new independent-profile host test checks missing grants, an authorized empty
baseline with revision 1 alongside text fields, stale epoch denial and overlap
rejection preserving the prior complete output. Existing host/peer regressions pass.
No GUI/GPU launches. Formatting/diff checks pass. This does not claim actual peer
array capture, profile policy, collection mutations or Feats UI completion.

## Peer array capture admission (2026-11-19)

Extend the existing owned WorkspacePeerFields table with whole-field grants.
Trusted grant batches validate through host capture before atomically replacing
peer rows. Ordinary peers require an exact granted owner/schema/field; local
trusted toolset capture derives temporary sorted grants only after checking the
existing live toolset scope. Reuse dependency readiness, stream/epoch/session
validation, response pacing and revocation. Forward selectors to host capture;
no mutation grants are passed to edit admission yet. Cost: <=128 field rows copied
per granted peer and bounded exact membership lookup, no persistent extra identity.
Verify independent peer isolation, granted baseline, revocation and stale epoch
through actual loopback capture messages before enabling collection edits.

Peer capture evidence (2026-11-19): WorkspacePeerFields owns explicit whole-field
grants validated through host capture before replacement. Capture dispatch checks
exact grants for ordinary peers and live toolset scope for local toolset requests,
then forwards complete selectors to the host. The temporary unconditional array
capture-unavailable response is removed. Revocation uses the existing complete
peer grant replacement. Array write grants are still not forwarded to mutation
admission, pending profile validation.

Build succeeds at `-j2`; **138 tests pass** in
`tmp/server-client-verification/array-peer-capture` (21 peer, 45 host/bootstrap,
72 adapters). The new loopback case obtains an authorized empty-array baseline
and its revision, denies the independent ungranted peer, rejects a stale schema
epoch, and denies the original peer after grant revocation without consuming any
durable commit. Existing toolset/peer scope regressions pass; a complete Feats
control acceptance remains open. No GPU launched; diff/format checks pass.

## Selected-profile collection policy boundary (2026-11-19)

Use the existing trusted selected-profile Validation result contract. Add a
Runtime batch adapter taking resolved PropsetFieldBindings and owned before/after
whole-array snapshots, <=128 rows/16 owners/16384 values total. Copy owner, schema,
field, primitive and packed offset/count metadata plus typed values into VM arrays;
no borrowed native component storage is exposed. Optional hook absence fails closed
for nonempty candidates; empty batches succeed. Reject malformed metadata, duplicate
fields, stale bindings, nonfinite floats and invalid bools before executing policy.
The hook must not mutate authoritative objects; like existing tile validation it
is trusted profile code, not a sandbox. Run only before native preparation starts;
VM/GC execution cannot interleave a prepared transaction. Policy rejection/exception
returns the existing bounded diagnostic/status. No native publication occurs here.
NWN policy will validate feat sets in script; generic native arrays preserve ordered
duplicates. Cost is bounded linear copies to GC-owned typed columns per candidate
batch and one VM call with the existing instruction budget. Reuse existing column
construction and Validation decoding; extend the column helper to float explicitly.
Modify runtime.hpp/runtime.cpp/profile_displays.cpp and profile adapter tests first;
then add NWN policy and integrate host before preparation/undo admission.

Profile adapter evidence (2026-11-19): Runtime now binds optional
`validate_array_assignments` with an exact bootstrap-checked signature. Arguments
are row-aligned owner objects, schema strings, field strings, primitive integers
(0=int32, 1=float32, 2=bool), then a packed integer cuts column with four entries
per row (before offset/count, after offset/count), followed by before/after int,
before/after float and before/after bool arrays. Return is core.replication.Validation.
These are GC-owned copies; modifying a candidate argument does not edit the caller's
snapshots. Trusted policy must not mutate authoritative objects. The adapter checks
current bindings, live handles, shape/packing/duplicate/budget/value constraints
before VM execution; missing policy or VM failure returns unavailable. It does not
compare candidate expectations with native values or grant write access; native
admission performs that later. This adapter must run before native preparation.

Build succeeded at `-j2`; **133 tests pass** in
`tmp/server-client-verification/array-profile-policy` (3 array-policy, 12 existing
tile-profile, 46 history, 72 adapter cases). A follow-up `array-profile-exceptions`
passes all 3 array-policy tests after adding throwing-validator coverage. The
independent profile permits ordered duplicate integers, receives all three primitive
columns, rejects its own negative-value domain, modifies only copied input and
reports VM failure without modifying caller candidates. Missing hooks fail closed;
wrong signatures fail bootstrap. Invalid packed metadata and bools reject.
No GPU launched; diff/format checks pass. NWN feat policy and host integration
(including undo validation before native preparation) remain next, followed by
actual Feats control/two-client/crash acceptance.

### NWN feat candidate policy

Reuse nwn1.replication's profile declarations and creature_state.add_feat's sorted,
unique, nonnegative contract. Add the selected-profile forwarding hook and a linear
candidate scan there; no catalogue membership or gameplay prerequisites are imposed
on authoring. Only the desired feat set is checked so malformed legacy data can be
repaired; undo still must satisfy current policy. Other collection destinations fail
closed. Cost is one linear pass over bounded candidate integer columns on the owner
CPU thread, no native writes. Test actual NWN bootstrap, empty/grow/shrink candidates,
negative/duplicate/unsorted IDs and unsupported destinations. Host wiring follows.

NWN policy evidence (2026-11-19): nwn1.profile now forwards whole-array candidates
through nwn1.replication, which accepts only CreatureStats.feats and checks the
sorted/unique/nonnegative desired set. Existing creature_state.add_feat is the
source of this policy; no catalogue lookup or level-up prerequisite was added.
Actual NWN bootstrap tests cover empty/grow/shrink, invalid values/order/duplicates,
repair of malformed prior values, and rejection of unsupported skills replacement.
Build passed at -j2. All 16 headless tests pass in
`tmp/server-client-verification/nwn-array-policy` (1 NWN policy, 3 independent
profile adapters, 12 tile-profile regressions). No GPU launched. Host mutation and
undo admission must still invoke policy before native preparation; Feats UI remains
unconnected to this new path.

### Host policy integration contract

Add validate_propset_array_assignments as a pre-preparation batch transform: reuse
array admission to resolve explicit grants/schema and packed candidate snapshots,
then invoke selected-profile validation. Inputs and native state remain unchanged;
return AdmissionFailure mapped from bounded profile status. Execute at the host's
prepare lambda entry, before any native token exists. Compensation validates the
inverse retained array effects under current grants; history still independently
checks selection/guards and CAS. Forward array grants to existing history staging.
Cost: bounded metadata/value copies and one policy VM call per preparation attempt;
no new persistent state or alternate mutation implementation. Existing generic
native tests remain policy-independent. Verify durable acceptance/rejection and
undo/redo through host tests before enabling peer UI commands.

Host policy integration evidence (2026-11-19): validate_propset_array_assignments
reuses admission/grant/shape validation and maps selected-profile status before any
native preparation. WorkspaceAuthoring validates requested candidates or reversed
retained array effects, forwards current whole-field grants to history preparation,
and includes array owners in document adoption/checkpoint tracking. Native/history
preparation retains independent CAS and compensation selection checks. Bounded VM
copies remain separate from the prepared native lifetime; replay remains native.

Both builds passed at -j2. All **67 tests pass** in
`tmp/server-client-verification/array-host-policy` (46 host/bootstrap, 21 peer).
The new host test commits ordered duplicate values allowed by its independent
profile, undoes to an empty array, redoes the original order, and durably rejects
negative candidates without modifying native values. Existing peer grant isolation
and revocation pass. This is host-level evidence; peer mutation grants, Feats UI,
policy-rejected undo coverage and complete collection crash/checkpoint acceptance
remain open. No GUI/GPU launched; diff check passed.

### Peer array mutation grants

Forward existing owned whole-field grants at intent dispatch. For local toolset
compensation, derive bounded array targets from retained effects only after the
existing current-owner scope check; sort the temporary batch before host admission.
Include arrays in ordinary toolset scope expiry and clear them with other grants.
No new wire message or authority store. Cost is at most 128 temporary target rows
for compensation and existing per-owner scope checks. Verify real loopback commit,
retry, undo, foreign-stream denial and revoked redo before Feats UI integration.

Peer mutation evidence (2026-11-19): process_intent forwards explicit array grants,
reconstructs bounded toolset compensation array grants under current owner scope,
and expires array permissions with other authoring permissions. Build passed at
-j2; all **67 host/peer tests pass** in
`tmp/server-client-verification/array-peer-mutations`. Extended loopback coverage
captures then commits ordered duplicates, observes them through capture, reconciles
an idempotent retry, denies a foreign authenticated stream, undoes to empty, and
rejects redo after grant revocation. The local toolset array compensation branch
still needs direct acceptance coverage. No GUI/GPU launched. Feats controls still
use local-object reads and need a received-snapshot/captured-baseline route; simply
removing their read-only flag would be incorrect.

### Client whole-array gesture

Reuse BrowserAuthoring's single in-flight capture/intent state. A BrowserArrayEdit
owns a bounded generic expected/desired batch and a UI publication lease; request
exact array fields, correlate every returned target, compare expected packed values
against the displayed gesture, then use captured server versions with desired
replacements. Selection expiry/disconnect discards the unsent gesture. Protocol
encoders retain byte/value limits; no local Runtime or profile rules. Cost is bounded
owned copies for the active gesture only. Verify correlation, revision reuse,
expected-value mismatch and cancellation before connecting Feats widget events.

Client gesture evidence (2026-11-19): BrowserArrayEdit now owns the displayed
expected/replacement batch. advance_browser_array_edits captures exact targets,
checks packed baseline values (float bits included), uses server-issued revisions,
and submits through the existing durable intent flow. Capture correlation now
rejects missing/extra/different array targets. Changed-array detection includes
per-field lengths and typed values for redo discard. Suspension clears unsent
array gestures while preserving ambiguous submitted intents.

Builds passed at -j2. All **63 client-authoring tests pass** in
`tmp/server-client-verification/array-client-gesture-expectations`. New cases cover
captured revision reuse, ordered duplicate replacement, redo discard, preservation
of submitted intent on disconnect, stale UI cancellation, wrong capture target,
and signed-zero baseline mismatch without submission. No native object reads or
profile-specific types were introduced. Feats UI event/refresh integration and
full real-client acceptance remain next; this state machine is not yet driven
by the Feats control. No GUI/GPU launched; diff check passed.

### Feats control integration

Retain the complete received assignment order in the widget as an optional generic
array baseline, alongside existing filtered display rows. The installed profile's
catalogue binding supplies schema/field indices; no NWN schema literals in client
routing. Capture click publication identity, queue a sorted add/remove replacement
only for a current matching received row and idle authoring session; preserve local
controls' existing route. The application advances the array gesture while its
publication remains current. Workbench area-cut replacement reacquires displayed
assignments after server publication. Cost is one extra bounded integer list for
the selected Feats widget; no object graph or local runtime lookup. Oversized lists
remain read-only under the existing edit transfer budget. Verify build and headless
widget/client tests; graphical acceptance remains forbidden/unverified.

Feats controls evidence (2026-11-19): received Feats publication retains the complete
unfiltered integer assignment order and manifest-selected field identity in the
widget. Existing Feats row clicks now queue a server array gesture, preserving sorted
add/remove semantics and validating widget publication, current row and idle stream.
The received path skips the local Smalls object lookup; native controls retain their
existing route. Opening Feats can start the authoring session; unsent gestures are
advanced only while the widget publication remains current. Lists over 8000 values
remain inspectable but do not enable edits, reserving room for before+after int32
columns in the existing 64 KiB intent. Clear/republication releases the old baseline.
Array+spatial mixed edits now bypass movement-only sparse publication just like
other potentially visual field edits.

Full client and test builds succeeded at -j2. The focused null-renderer click test
passed with a received creature handle absent from ObjectManager and rejected a
stale publication. All **150 tests pass** in
`tmp/server-client-verification/feats-controls` (20 Feats browser/click, 63 client
state machine, 46 host/bootstrap, 21 peer). Filtering retains the complete baseline;
oversized read-only lists still acquire without truncation. No GUI/GPU launched.
This verifies components, not yet the complete received-widget -> NWN server ->
refreshed-widget loop. That integration, policy-rejected undo, real collection
checkpoint/restart acceptance, and graphical/platform checks remain open. The
console's local creature command route has not yet migrated to this received path.

### Owned-server Feats acceptance

Reuse the existing ClientExternalWorkbench/null-renderer and owned-server harness.
Input is an imported DockerDemo project plus one native creature JSON blueprint;
select a real unassigned catalogue row, acquire complete Feats through BrowserFeats,
click the existing widget and advance BrowserAuthoring over real GNS. Reopen and
reacquire received roots after commit/undo/redo, then cleanly stop the owning server
and compare native JSON feat values. No GPU or local creature authority is needed.
This exercises actual NWN reflection/grants/policy, not the independent-profile
fixture. It is a headless integration test, not automatic shell-refresh or graphical
acceptance. Cost is bounded test-only network polling and a temporary project.

Owned-server integration exposed a remaining metadata gate: TypeTable default
edit eligibility still excluded dynamic primitive arrays, so the real NWN feat
field was not declared assignable even though explicit test declarations worked.
Extend default metadata and optional [[edit]] validation to one-dimensional primitive
arrays (including integer/bool newtypes), preserving integer bounds and rejecting
nested/structured array edit annotations. This is compiler metadata only; host
scope grants and selected-profile policy remain independent and mandatory. Reuse
existing FieldDef metadata, no protocol/UI-specific compiler fields. Verify resolver
metadata tests plus actual owned-server capture/edit; cost is unchanged startup
field reflection, no additional per-edit schema work.

Owned-server Feats acceptance evidence (2026-11-19): the new
ClientExternalWorkbench.ReceivedFeatsCommitUndoRedoAndSaveThroughOwnedServer test
passes in `tmp/server-client-verification/feats-connected-refresh`. It imports a
temporary project, opens a native standalone creature with no equipment references,
acquires its real NWN Feats catalogue/assignments, clicks an unassigned received row,
commits over GNS, reacquires the received root/list after commit/undo/redo, and checks
exact saved native JSON after owned-server shutdown. Client native mutation epoch
and local undo history remain unchanged. Reacquisition is explicitly driven by the
test; automatic shell refresh and rendered pointer acceptance are still unverified.

The first fixture failed correctly on a legacy development equipment dependency;
the Feats-only fixture now removes that equipment without weakening server format
admission. The second failure exposed real default metadata omission for dynamic
primitive arrays. TypeTable and [[edit]] validation now support one-dimensional
primitive arrays (including newtypes) with the same element-domain metadata as
scalars/fixed arrays. Nested array annotations remain rejected; generic metadata
alone grants no peer permission and does not bypass selected-profile validation.

All **129 profile/compiler/array regressions pass** in
`tmp/server-client-verification/feats-profile-regressions-fixed` (123 profile/array,
5 edit-metadata, 1 actual NWN policy). One malformed inspection fixture now replaces
the value-type Row array element directly so it actually supplies the empty label
it intends to test; assigning the label through the indexed temporary had left the
original row unchanged. Builds passed at -j2, no GUI/GPU launched. Remaining gates:
placed-creature/two-client and crash/restart collection acceptance, automatic shell
refresh, policy-rejected undo, console command migration and platform checks.

### Placed-creature acceptance

Reuse the connected Feats test as two explicit cases: standalone blueprint and a
UUID-bearing creature inside a one-tile CAF. The placed case binds a CPU-only scene
with received handles and uses live Area scope for capture/compensation. Verify the
same click/commit/reacquisition/undo/redo sequence and compare the entire CAF after
clean shutdown, ensuring only the intended child's feat set changed. No renderer,
protocol, identity or mutation abstraction is added; shared fixture setup avoids
maintaining two independent acceptance implementations.

Placed-creature evidence (2026-11-19): both connected cases pass in
`tmp/server-client-verification/feats-placed-acceptance`, including exact CAF
comparison after clean shutdown. Extend the same cases with an assigned-row click
to remove the feat, undo that removal, and redo it; the final JSON must equal the
original empty-feat fixture. This covers the second normal gesture using the
existing bounded array batch, with no production change. Automatic shell refresh,
independent clients and crash recovery remain separate gates.

Add/remove acceptance (2026-11-19): both owned-server tests pass in
`tmp/server-client-verification/feats-add-remove-verified`. Each now clicks to add,
undoes/redoes, clicks to remove, and undoes/redoes that removal, reacquiring the
received list after every operation. Exact final standalone/CAF JSON equals the
original fixture after shutdown; client mutation epoch and local undo stay unchanged.
The test wait includes the queued array gesture, preventing a previous operation's
outcome from satisfying the next click's completion. Build passed at -j2 and no
GUI/GPU was launched. This does not prove automatic shell refresh or crash recovery.

### Feats refresh handoff verification

Tier 1 acceptance extension: the application reacts to an invalid root with
resync_requested in client_application_browser.cpp, retaining scene/selection and
workbench restoration intent before reacquisition. Verify the connected Feats
fixture receives that signal after each commit/undo/redo, and that the reacquired
root still exposes the same selected ObjectHandle. Input is the existing two
single-creature fixtures, output is the server root state plus received selection;
no production protocol or refresh machinery changes. Common case is one field
change on one live creature. Polling remains bounded by the existing 15-second test
lease, failure reports missing refresh instead of silently reopening. Reuse the
existing fixture rather than build another client harness. This verifies the
server/application handoff, not the full rendered application loop.

Refresh handoff evidence (2026-11-19): both connected cases pass in
`tmp/server-client-verification/feats-refresh-handoff`. Every add/remove and
undo/redo produces an invalid root with resync_requested; the current selection
remains the same before reacquisition and the received creature retains its live
ObjectHandle afterward. Exact final JSON and unchanged local mutation/undo checks
also pass. Build at -j2 and diff whitespace check pass. Reacquisition is still
explicitly driven by this harness; automatic shell-loop/rendered acceptance remains
open. No production refresh changes were necessary for this handoff contract.

### Feats crash recovery acceptance

Tier 1: reuse WorkspaceStartup's production child-server crash fixture, changing
its two scalar sound fields to one creature Feats array. Input is one native CAF
with a UUID-bearing creature and a decoy CAF opened first before the crash; output
is a recovered array under a new live ObjectHandle and unchanged unrelated JSON.
Commit {1,2} from an empty array, kill before checkpoint, require the original file
still unchanged, restart, capture the recovered values, then cleanly flush and
compare both files. This exercises compact RNOP array replay and child UUID binding
rather than assuming clean-shutdown evidence covers crash recovery. Existing bounded
network polling and child cleanup contain failures; cost is two test server starts
and temporary files, with no new production path or performance claim.

Crash recovery evidence (2026-11-19):
`WorkspaceStartup.FeatsArrayRecoversByUuidAfterHostCrash` passes in
`tmp/server-client-verification/feats-crash-recovery`. A real server commits the
empty -> {1,2} array, SIGKILL occurs with the source CAF still byte-identical to
its original contents, and restart captures {1,2} under a different live handle.
Clean shutdown preserves the decoy byte-for-byte and all other target JSON fields.
This verifies compact array replay plus area-child UUID resolution, not personal
history resumption across restart. Build passed at -j2; no GPU was launched.

### Concurrent array admission acceptance

Tier 1: extend the existing loopback WorkspaceAuthoringPeer harness with two
explicitly granted streams capturing the same primitive array. First commit wins;
the second stale baseline must conflict without mutation. Recapture permits a new
commit, after which the first stream's undo must conflict instead of overwriting
that commit; the second stream can undo its own latest change. Reuse the independent
profile's ordered duplicate array to keep this generic contract distinct from NWN
Feats policy. Inputs are two empty snapshots then {5,2,5}/{8,8}; output is exact
captured values and durable outcome status. All traffic uses existing bounded wire
codecs, with no production changes or additional protocol states. This is transport
admission coverage, not two rendered Feats panels.

Concurrent admission evidence (2026-11-19): all 22 WorkspaceAuthoringPeer tests
pass in `tmp/server-client-verification/arrays-concurrent-verified`. Two granted
streams capture the same array; the second stale write is durably rejected without
changing values, recapture succeeds, the first stream's stale undo is rejected,
and the second stream's valid undo restores its exact before array. Ordered
duplicates survive every wire/capture/history step. The three successful changes
produce exactly three commits. This proves same-field protection at loopback
transport admission; two production Feats workbenches and disjoint-array editing
still need acceptance. Build passed at -j2, no GPU launched.

### Received Feats console route

Tier 1: reuse backend server-command callbacks and the existing received Feats
click execution (which already queues the generic whole-array batch). A console
invocation supplies one feat ID and a boolean, matched against the active received
catalogue row and publication. The current command is a true singleton UI gesture;
the mutation remains a one-row batch. Reject malformed args, missing catalogue,
stale tab and busy authoring; return noop for an already matching received value.
No native creature lookup on the server route. Cost is one displayed-row search
and the existing bounded array copy; no new wire message or profile field literals.
Modify backend callback binding/registration, application binding and creature
workbench adapter; verify no-native-object command execution and connected existing
gestures. A filtered-out row is unavailable until shown; do not invent catalogue
membership from the integer ID.

Console evidence (2026-11-19): client and test builds pass at -j2. Three tests in
`tmp/server-client-verification/feats-console-acceptance` pass: the no-native-object
adapter rejects malformed/missing IDs and busy edits, handles noops, and queues
exact received arrays; the placed-creature owned-server test removes via the actual
console dispatcher then verifies undo/redo and exact persisted CAF. The standalone
case retains pointer add/remove coverage. All 129 command IDs remain represented
by `python3 issues/server-editor-audit.py --check-ledger`; this static audit is not
behavioral acceptance. No GPU was launched. Full automatic shell refresh and two
production workbench acceptance remain open.

### Production two-client disjoint-array acceptance

Tier 1: reuse WorkspaceStartup two-client session/cache and root reacquisition
helpers with two UUID-bearing native creatures in one CAF. Both clients obtain
schema identity from the server, capture both empty feat arrays, then commit one
array each from their initial baselines. After each change both roots must request
resync and both captures must agree. Undo/redo of the first stream must preserve
the second creature; a stale same-field write must be rejected. Clean shutdown
must produce exact expected CAF JSON. Test-only cost is two bounded independent
connections and one child server; no new production code. This proves production
NWN grants/policy, independent field revisions and personal history, not rendered
panels or automatic shell refresh. Existing fixture construction and network
codecs are reused instead of introducing another test framework.

The production two-client test exposed a checkpoint publication failure for a CAF
whose authored name and resref are both empty. Initial catalog enumeration falls
back to the resource filename, but area_label returned empty and metadata admission
rejected shutdown. Retain that existing catalog display name as the final fallback
for checkpoint and derived tile publications. No authored name is changed. This is
a one-string fallback on checkpoint/summary publication, with the unnamed CAF
fixture retained as regression evidence instead of hiding the error by naming it.

Production two-client evidence (2026-11-19): **48 tests pass** in
`tmp/server-client-verification/feats-two-clients-fixed` (two-client Feats, crash
recovery, 46 authoring regressions). Two independent caches/connections edit two
creatures in the same CAF from original disjoint baselines; both clients receive
root invalidation and recapture matching arrays. First-stream undo/redo preserves
the second creature, stale same-field mutation is rejected, and clean shutdown
produces exact expected native JSON. The unnamed-area regression now checkpoints
using the catalog label fallback without adding an authored name. These are real
production NWN server sessions; the test explicitly drives reacquisition and does
not claim two rendered panels or automatic application-loop acceptance. Build at
-j2 and diff whitespace check pass; no GPU launched.

Combined regression evidence (2026-11-19): **550 tests pass** in
`tmp/server-client-verification/collection-regressions`: 74 native edits, 123
profile/replication/assignment cases, 50 mixed assignments, 46 object history,
72 intent/history adapters, 34 durable operations, 70 checkpoints, 63 client
authoring, and 18 workspace wire cases. Targets were rebuilt at -j2 first.
No skipped tests or GPU launches. This broadens regression evidence for the array
integration; it does not satisfy the remaining rendered-shell/platform gates or
standalone inventory reference decision.

### Oversized received-list explanation

Tier 1: the existing 8000-entry client baseline cutoff preserves the complete
received list but exposes only a generic read-only tooltip. Keep the cutoff and
full browsing behavior, publish a diagnostic containing actual count and limit,
and display that diagnostic in the existing tooltip. Unsorted received arrays
also need an explicit reason when no edit baseline is published. No new UI layout,
protocol or limit is introduced. Cost is one diagnostic string per publication;
verify the existing 65536-entry acquisition test retains every row and states the
edit restriction. This is failure-state explanation, not increased authoring scope.

Oversized-list evidence (2026-11-19): all 20 received Feats tests pass in
`tmp/server-client-verification/feats-readonly-explanation`. The 65536-assignment
case retains every row with no editable baseline and explicitly reports the 8000
editing limit. The existing list tooltip now displays that explanation. Client
and test builds pass at -j2; graphical tooltip appearance remains unverified.

### Remaining specialized ability contract (2026-11-21)

`ObjectAbilityLoadoutEntry` fixes source/tier/slot/ability/modifier/flags in C++.
`ObjectAbilityEdits` and server ability assignment/history partitions therefore
remain specialized even though NWN class cleanup policy is profile-owned. Generic
names do not establish cross-profile applicability. This is unfinished migration,
not the target architecture for every RPG collection.

Before extending that path to another concept, design record-valued collection
assignments using reflected schema/field identity and existing bounded primitive
columns. Preserve atomic admission, exact before/after history, current grants,
durable replay and native serialization. Inventory ownership is a separate graph
contract. Do not replace working class controls with a new UI or introduce another
class/feat/spell wire opcode. Required evidence includes an independent profile
with different record fields and the existing class lifecycle regressions; design
and implementation remain open.

The concrete follow-on contract and observed corpus sizes are in
[reflected record collection authoring](server-record-collection-authoring.md).
It reuses existing RecordPage reflection and component-array storage; the migration
must include existing spell/encounter controls and removal of specialized ability
assignment paths, not just a new unused generic API.
