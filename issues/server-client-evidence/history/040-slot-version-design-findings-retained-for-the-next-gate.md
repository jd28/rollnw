> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-slot-version-design-findings-retained-for-the-next-gate"></a>

### Slot-version design findings retained for the next gate

Current `WorkspaceObjectBinding` has three text counters; no production caller
advances them. All translations and StrRef currently conflict at the whole field,
and the native text adapter admits one changed selector per complete target.
The read-only transport still rejects new edits after duplicate-outcome lookup.
This is not an existing general version/history implementation to switch on.

Reuse full owner/schema/field identities with explicit scalar/fixed-element,
dynamic-element and structural selectors. Keep slot versions separate from
document ownership/checkpoint ordering. A missing changed-slot counter can mean
initial version 1 only after current schema, declaration, live membership and
host-grant admission. Same-size reorder requires a structural counter; native
value/extent equality cannot detect it. Actual changes advance counters even
when restoring earlier values; no-op requests still validate current guards.
Do not guard an entire received page for a one-element intent. A 128-row native
batch can select 16,384 elements; any expanded-slot bound must account for that.

A sparse sorted table can retain changed slots only, using binary lookup and
prepared indices. New-slot insertion entails a linear merge; prepare capacity
and all potential failure before native publication, then publish counters with
nonthrowing stores/moves on the same owner thread. No intervening mutation is
permitted. The resident cap, reclamation and typed-history rebasing still require
their completed contract before implementation. Never evict live counters back
to initial 1. True destruction or a fenced epoch reset differs from view closure
or document movement. All enabled native/script/console writers must participate
or invalidate affected scopes; dirty flags cannot supply these versions.

Authored text remains an explicit mapping/selector design: current Details keys
are profile read keys, not the old three write enums. Translate locale/StrRef
effects into current complete LocStrings, preserving unrelated translations;
do not combine the existing primitive and text apply routines and claim an atomic
heterogeneous transaction. The text routine's late-failure reversal is not the
primitive routine's nonfallible publication guarantee. Keep these unresolved
contracts here before implementing general slot history or durable acceptance.

<a id="legacy-profile-assignment-declarations--implementation-and-evidence-2026-11-10"></a>

### Profile assignment declarations — implementation and evidence, 2026-11-10

Implemented the optional typed `propset_assignments` hook and its owned named
rows, strict UTF-8/count/capacity validation, and exact startup signature check.
The span validator accounts row bytes and string capacities; Runtime extraction
also checks the actual staged vector capacity while its VM result remains rooted.
The existing staged information compiler joins declarations only to exported
schema/field identities and stores one eligibility byte per field when needed.
An absent/empty declaration set retains an empty vector. Startup reads the hook
before information publication/readiness. No wire metadata, operation handler,
write grant or NWN field opt-in was added.

Independent source review confirmed index alignment with canonical bindings,
default denial, preservation of previous output on failure, and strictly greater
authority generations for eligibility changes. Read audiences and received
manifests do not supply eligibility or permission. Dynamic primitive declarations
retain their existing storage descriptions but do not bypass the still-required
structural/slot-version admission design.

**Verification:** built Release `rollnw_workspace_targets_test` and
`rollnw-server` with `-j2`. The first build reported one shadowed local in a new
test; it was renamed, and the final incremental build was warning-free. All
**89 distinct headless tests passed**, zero skipped, in five sequential processes
with <=25 cases and external 60-second timeouts: 46 declaration/snapshot checks
(including 10 new assignment cases), 21 native primitive mutation cases, 8 native
text cases and 14 subscription/information-registration regressions.

The new evidence includes an actual 4,097-row script hook rejected before copy,
valid 4,096-row native validation, UTF-8/NUL/256-byte and owned-capacity limits,
malformed/absent/empty hooks, owned results after source discard/GC/runtime
replacement, scalar/fixed/dynamic/newtype mapping, reordered native field IDs,
unexported names, atomic failure/generation replacement and default-none NWN
behavior. Native bytes/dirty flags and object counts remain unchanged; denied
read grants remain denied despite eligible fields. The 129-command ledger audit,
profile boundary, clang-format and whitespace checks are part of the final hash
manifest under `tmp/server-client-verification/propset-assignments-*`, alongside
build logs, exact test selections/process records and XML. Source fixture hashes
and the immutable retained-history suffix remain required integrity checks.

**Final self-check and limits:** the implemented batch contract, ownership,
generation lifetime, bounds and rejection behavior match the design above.
Existing schema identities and indexed storage are reused; there is no new
pointer-heavy hot path or speculative policy dispatcher. Cold compilation and
<=4 KiB eligibility storage are stated costs, not measured speedup claims. No
latency benchmark, real-host connection run, GUI/GPU, Windows/macOS runtime,
installation or promotion was performed for this gate. The server executable
was built; startup composition was reviewed and its hook/registration pieces
were exercised headlessly. General write admission, slot versions, text mapping,
complete policy effects, personal history and durable operation logging remain
open as recorded above; the application remains read-only.

<a id="legacy-versioned-primitive-assignments--owner-thread-contract-2026-11-10"></a>

## Versioned primitive assignments — owner-thread contract, 2026-11-10

**Tier 2 / Frame:** compose explicit assignment eligibility, current host grants,
slot versions and the checked native applier into one in-memory authority
transform. This proves the conflict/publication boundary needed by generic writes;
it does not provide durable acceptance, personal history or a client operation.
Keep existing read-only transport/UI guards. Plan B for unsupported policy or
storage is an explicit rejection, not an unchecked setter.

**Patterns & Conventions Found / actual inputs:** `PropsetGrantedField` already
names full owner/schema/field IDs and `PropsetRequestedField` selects a range.
`PropsetBaselineField` already describes primitive/presence/total/first/count and
typed-column offset. Reuse those rows, but not the baseline envelope's global
source sequence or catalogue stamp. `capture_granted_propsets` requires global
sequence equality, which would incorrectly conflict disjoint edits. The native
`Runtime::apply_propset_fields` captures/compares current values and validates
layout before nonthrowing stores; call it once, without a redundant server
recapture on the apply path. Existing three text counters are not generalized by
renaming them. No new object/field identity or SHA-backed grant wrapper is needed.

Observed alternate-profile inputs include scalar int/newtype/float/bool and
fixed arrays; the native primitive also supports dynamic existing elements.
Dynamic same-size reorder/replacement currently has no maintained structural
counter, so this server gate rejects dynamic assignments and captures explicitly
despite retained declaration eligibility. This is an outstanding required
structural-lifecycle gate, not a permanent exclusion from the mutation contract.
Text/resref/structured fields and callback/dependent-write policies remain outside
raw assignment. Production NWN declarations remain empty.

**Architecture Decision / data boundaries:** add server-local
`propset_assignments.hpp/.cpp`. A `PropsetAssignmentBatch` contains world/schema
generation, <=128 existing `PropsetBaselineField` rows, owned expected/desired
integer/real/boolean columns, and one expected version per selected element packed
in row order. Reuse canonical per-primitive offsets starting at zero; before and
after columns have identical shapes. This is an owned native data contract, not a
wire codec. Singular and empty requests use the same batch path.

Use <=16 full live owners, 1..128 values per nonempty row, <=16,384 selected
elements and existing <=65,536 declared extents. Require present storage, exact
scalar/fixed total and range, matching primitive tags, unique nonoverlapping
native selections, and no unused/gapped/reordered payload. Each owned value side
is bounded by the existing 1 MiB snapshot budget; expected versions are bounded
by the expanded element count. Int/newtype values remain exact, booleans 0/1,
floats finite and bit-exact, including signed zero. Profile declaration means
direct primitive-domain assignment is valid; it does not imply arbitrary
primitive fields have no semantic rules.

The caller supplies current explicit host assignment ranges as a borrowed span
of `PropsetRequestedField`, <=4,096 rows. Grants name full owners and exact
schema/field/range; an entire request range must fit one grant. Validate grant
shape, bounds, ordering and nonoverlap, then check all selected eligibility/grants
before reading native values or versions. No audience, read grant, document
membership or field name supplies permission by inference. Host scope/roles and
revocation are resolved before this synchronous call; grants are not decoded
client data. Reject unknown IDs, missing grants, forged/reused handles, stale
world/schema/runtime or absent storage atomically.

**Component Design / slot storage:** `PropsetSlotVersion` uses the existing
owner/schema/field target, exact element (scalar 0) and a positive counter.
`PropsetVersions` owns a sorted contiguous table under world/schema/runtime
identity, exposing only const inspection. Missing admitted slots mean version 1;
retain changed slots with versions 2..INT64_MAX. Reads/no-ops do not materialize
rows. Compare expected guards even for no-ops; advance once only for bitwise value
changes. A changed saturated counter rejects, while an exact current no-op at
INT64_MAX succeeds. Thus A->B->A cannot resurrect an old expected version.
No global document/source sequence is a conflict precondition.

Set the resident bound to 100,000 rows, a provisional policy choice matching the
existing ownership-table scale, not measured editing demand. At capacity, existing
slots and valid no-ops remain usable; changes requiring new rows reject before
native writes. Record actual row size during verification. Cold
`bind_propset_versions` accepts bounded trusted seed rows, validates current
eligible scalar/fixed identities, full live owners/present components, unique
keys and counter bounds, and atomically initializes the table. Seed ingestion is
an in-process authority boundary, not persistence of raw handles. An initialized
table cannot be reset under the same world/schema identity; a same-world reset
requires a strictly greater schema generation. A changed runtime alone cannot
make old world/schema requests valid again. No normal edit reinitializes it.

`prune_propset_versions` removes only rows whose full native owner has actually
been destroyed/replaced, under the current table epoch. It never removes live
counters because of view closure, grant revocation, history expiry or document
movement. This cold linear sweep is the bounded-storage reclamation path; wrong
epoch rejects before changing the table. Full-handle checks distinguish a reused
native slot. New-world/schema initialization is the other fenced reset boundary.

**Transform APIs / Data Flow:**
- `capture_propset_assignments`: current bindings + grants + version table +
  requested ranges -> an owned batch with current values on both sides and
  current slot versions. Validate full selection/presence before interpreting
  absent counters as 1. Capture once on the owner thread without dirtying native
  state or materializing counters; failure preserves the prior output.
- `apply_propset_assignments`: the same authority inputs + an owned expected/
  desired batch -> native values/dirty marks, advanced slot counters and owned
  changed-slot effects. Resolve negotiated IDs through existing binding offsets.
  Validate syntax/grants/guards, stage native snapshots, actual changed effects,
  existing-index updates and sorted new rows, then reserve all required capacity.
  Call the existing native applier exactly once. If it rejects, no logical counter,
  native value/dirty flag or prior output changes; spare capacity may have grown.
  On success, publish existing counter stores, then merge new rows backwards into
  reserved storage and move the prepared effects. No allocation, formatting,
  callback, capture or fallible validation may follow native success. Resizing
  reserved storage must use trivially nonthrowing row construction/moves.

Effects contain only actual changed slots, with owner/schema/field/element,
primitive and typed-column offset, exact before/after values and before/after
versions, under the same world/schema context. Bound this separately at 16,384
effect rows and 1 MiB owned row/value payload; do not apply the input's 128-range
cap to sparse effects. This preserves disjoint element changes without retaining
unchanged neighbors as undo effects. Effects survive Runtime destruction but are
not restart-stable durable targets or a completed history format.

**Platform, ownership and cost:** Linux single kernel owner thread; no callbacks,
service replacement, concurrent/native/script writers or reentrant mutation may
interleave these calls. All enabled writers must eventually use authoritative
publication or invalidate affected editing scopes; current untracked setters and
dirty bits do not detect ABA. This exclusivity requirement is why this gate stays
disconnected from live authoring. Fixed layout metadata is immutable per Runtime
generation. Requests/effects own values; grant spans and native storage borrows
expire within the call. No native pointer crosses the API boundary.

Common repeated edits visit selected slots and binary-search the sorted table.
New-slot insertion and vector growth may visit resident rows; backward merge is
O(resident + inserted), not touched-slot-only. Use bounded geometric capacity
growth before publication to avoid a new allocation on every first-touch edit.
No full ledger scratch copy, hash table, node allocation or retained entry pointer
is needed. Approximate payload cost at a 32-byte row would be 3.2 MB at capacity,
excluding bounded effect/snapshot staging; confirm sizeof, and make no latency
claim without a dedicated measurement. Cold seed sorting and dead-owner pruning
are separately linear/log-linear work, not part of each repeated edit.

**Simplification / implementation map:** questions 1/2/3/7/8 remove global read
sequence coupling, another field-ID namespace, redundant authoritative recapture,
per-edit ledger copies and fallible rollback after native publication. Add the
new server source to root CMake, narrow capture/apply/bind friends to existing
`PropsetBindings`, and focused native tests. Reuse current profile fixtures and
error-context utilities. Do not restructure the core Runtime, add a callback
framework, change SQLite or enable a transport command in this gate.

**Build Sequence / done:** implementation and tests have separate file owners;
source-review publication before building, then sequential `-j2` builds and
headless batches <=25 cases/process with external 60-second limits. Prove
disjoint fields/elements captured before either edit both succeed; overlap/ABA
and stale no-op reject; signed-zero changes advance; saturated no-op succeeds;
late native failure leaves values/dirty flags/counters/output intact; missing
grants, invalid payloads/epochs/handles/ranges and dynamic selections reject;
new rows merge before/between/after old rows; full capacity still permits existing
slots/no-ops; true owner destruction permits pruning; and all 16,384 changed
elements fit the effect contract. Use moderate fixed extents/multiple owners for
capacity fixtures rather than giant per-object propset allocations. Verify
allocation failure if an isolated harness can do so without replacing production
allocation policy; otherwise report that specific unverified case. Existing
declaration/snapshot/native-edit/text/subscription checks, profile boundary and
129-command audit must remain green. No GUI/GPU, install or promotion.

<a id="legacy-versioned-primitive-assignments--implementation-and-evidence-2026-11-10"></a>

## Versioned primitive assignments — implementation and evidence, 2026-11-10

Implemented the owner-thread contract above in
`lib/nw/server/propset_assignments.hpp/.cpp`. Current compiled eligibility and
explicit host ranges admit bounded scalar/fixed selections, captured through the
existing native snapshot path. Application compares independent slot guards and
calls the checked native applier exactly once. Only changed slots advance and
produce owned before/after effects. Unchanged selected neighbors are absent from
effects. No global source/document revision is a precondition.

The sorted sparse ledger uses existing full `ObjectHandle`/schema/field identity
and element indices, with implicit initial version 1 and retained versions
2..INT64_MAX. Existing updates retain indices; first-touch rows merge backwards
into storage reserved before native publication. Cold seed binding fences epoch
resets; cold pruning removes destroyed/replaced full owners only. A full ledger
still accepts tracked changes and valid no-ops. Grants and declaration eligibility
are checked before component/value/counter reads; read grants confer no write
permission. Dynamic arrays reject explicitly pending structural lifecycle work.

Independent source review found no blocking issue. It checked native binding
uniqueness, full handles, grant admission ordering, epoch fencing, exact float
comparison, capacity growth, backward merge and the post-native publication
boundary. Publication uses reserved storage and nonthrowing row construction,
copy/move assignment and effect movement; numeric target comparisons were
inspected. All allocation, sorting and fallible checks precede the native stores.
This relies on the documented exclusive owner thread and immutable layout per
Runtime generation. The native applier retains its stricter current-storage and
layout checks. No duplicate authoritative recapture, whole-ledger scratch copy,
SHA grant wrapper or new identity allocator was added.

**Linux evidence:** focused tests and `rollnw-server` build with `-j2`; **106
distinct headless checks pass**, sequentially in batches of at most 25 under
external 60-second limits:

| Cohort | Passing cases |
|---|---:|
| Versioned assignment capture/admission/publication | 17 |
| Primitive snapshots and profile assignment declarations | 46 |
| Checked native primitive edits | 21 |
| Authored text mutations | 8 |
| Propset subscriptions and selected profile registration | 14 |

The new cases prove disjoint scalar/fixed-element edits captured before either
commit both succeed; overlap, ABA and stale no-ops reject; signed-zero changes
advance; saturated no-ops succeed; malformed values/ranges/grants/epochs and
forged full handles reject without publication. They also cover absent components,
17-owner rejection, Runtime replacement, sparse changed effects, sorted insertion
before/between/after retained rows, late native failure after preparing existing
updates and a new counter, the 100,000-row capacity, true-owner pruning and all
16,384 changed elements. Failure assertions preserve native bytes/dirty flags,
logical counters and prior outputs. Source review and these failure cases do not
constitute injected allocation-failure testing.

Saved XML reports a **32-byte slot row** and **48-byte effect row** on this Linux
build. At the configured bound, ledger row payload is therefore 3,200,000 bytes;
16,384 effects plus two int/float columns occupy 917,504 bytes, below the 1 MiB
owned effect budget. These are layout/payload calculations, excluding container
headers, allocator metadata and temporary input/native snapshot staging. The
capacity fixture uses 98 owners with 1,024 cells each. No latency/throughput
benchmark or performance improvement is claimed.

The 129-command registration ledger, profile boundary check, changed-C++ format
check and `git diff --check` pass. The initial build found a test-helper aggregate
initialization error; the explicit initialization was corrected before the clean
build/test run. Initial and final logs remain under
`tmp/server-client-verification/propset-versions-*`; the final verification
manifest records exact cases, source/binary/fixture hashes and retained-history
integrity before checkpointing. Historical requirements remain byte-identical to
`04f0ccdee`. The audit proves command registration coverage, not complete mutation
semantics.

**Remaining gates / final self-check:** this closes the scalar/fixed in-memory
conflict/publication prerequisite only. Runtime-local effects are not durable
target identities or personal history. Dynamic structural counters, participation
of all enabled native/script writers, authoring scope/lifetime integration,
remaining authored value types, stable replay targets, compact durable operations
and personal undo/redo remain required before enabling client writes. Production
NWN declarations remain empty. No transport/UI mutation, SQLite/storage change,
GUI/GPU/offscreen run, install/promotion or user-project write was performed.
Allocation-failure injection, Windows and performance measurements remain
unverified. The framing/data/cost contract, batch paths, explicit rejection policy,
source-review simplification and bounded-layout evidence above satisfy this
gate's Tier 2 self-check; unresolved design work remains in this plan.

<a id="legacy-prepared-primitive-publication--owner-thread-contract-2026-11-10"></a>

## Prepared primitive publication — owner-thread contract, 2026-11-10

**Tier 2 / Frame:** separate fallible authoritative preparation from nonthrowing
native/counter publication. The present assignment applier still performs its
last value/layout checks immediately before writing. A future durable commit
must sit after those checks and before any visible effect. Reuse the current
validation and publication loops rather than introducing another setter or
transaction callback. This gate creates that concrete boundary; it does not
implement SQLite operation logging, durable acceptance or client editing.

**Patterns & Conventions Found / actual data:** native `propset_edits.cpp`
already resolves <=128 `PrimitiveFieldStorage` spans, captures current values and
compares exact expected columns before its memcpy/dirty-mark loop. Server
`propset_assignments.cpp` already prepares sparse effects, retained-row indices,
sorted new rows and reserved ledger capacity before calling that native routine.
Move the existing work into preparation once. Keep both existing apply APIs as
prepare/publish wrappers, including single-element and empty batches.

Inputs retain the preceding gate's bounds: <=128 scalar/fixed ranges, <=16 live
owners, <=128 values/range, <=16,384 expanded elements, canonical typed columns,
exact expected values/versions, compiled eligibility and current explicit grants.
The native primitive continues to support its already-checked dynamic element
case; the server gate continues to reject dynamic assignments until structural
versions exist. Expected/desired snapshots are caller-owned only during prepare;
a successful preparation owns replacement values and all changed-slot effects.
No caller input/binding/grant borrow survives preparation. Native destination
storage and the exact version-table object are explicit short-lived borrows.

**Architecture Decision / Component Design:** add move-only
`smalls::PreparedPropsetFields` in the existing snapshot header and
`server::PreparedPropsetAssignments` in the assignment header. Private prepared
rows prevent callers from manufacturing unchecked destination addresses or
counter updates. Public inspection is readiness and, for server preparation,
const owned effects. No virtual interface, new identity or callback is added.
Native preparation owns typed replacement buffers and <=128 resolved changed
spans/dirty destinations. Server preparation owns the native preparation, effects,
existing-index updates and sorted new rows, plus final ledger size and admitted
world/schema/runtime context. Both default to not ready. Moves transfer ownership
and readiness, leaving the source not ready; discarding an unpublished token
changes no native values, dirty flags, logical counters or previously returned
output. It may leave already reserved ledger capacity, as the existing apply does.

**Batch transform contract / Data Flow:**
- `Runtime::prepare_propset_fields(bindings, expected, desired, prepared, error)`
  completes current binding/layout/full-owner/storage/value validation and owns
  desired values. It publishes only a fully ready preparation; any failure leaves
  the previous output and native state unchanged.
- `Runtime::publish_propset_fields(PreparedPropsetFields&&) noexcept` consumes a
  ready preparation, copies its prepared changed values and marks the copied
  field indices dirty. Default, moved/consumed or wrong Runtime identity/generation
  rejects before any destination dereference or store, with a false result and
  no diagnostic allocation. It does not recapture values, run scripts or resolve
  storage. A valid exclusive interval guarantees success.
- `prepare_propset_assignments(runtime, bindings, grants, versions, input,
  prepared, error)` completes all existing server admission, stages effects and
  counter updates, reserves ledger capacity, then completes native preparation.
  It does not mutate authoritative values or logical counters. Effects may be
  inspected/encoded by the future persistence layer before publication.
- `publish_propset_assignments(runtime, versions, PreparedPropsetAssignments&&,
  effects) noexcept` takes explicit live receiver references, rather than
  dereferencing a retained Runtime/table pointer to discover whether it is live.
  Check readiness and exact receiver/context identities before native publication.
  Then publish native stores, existing counters, reserved backward merge and the
  owned effect output. No allocation, sort, capture, lookup, callback or fallible
  validation follows the first native store. Invalid tokens/receivers leave
  values/counters/output unchanged; failed receiver checks do not consume a valid
  token, so it can still be discarded or used with its correct live receivers.

Publication consumes readiness exactly once, including an empty/no-op batch.
Successful existing apply wrappers clear their diagnostic as before. Their
failure behavior and bounds remain unchanged. A publication misuse discovered
after a future durable commit is a committed-operation recovery/fencing failure,
not an admission rejection; no such durable integration is enabled here.

**Lifetime / real platform:** Linux, one kernel owner thread, existing pooled
native storage and synchronous future SQLite I/O. Preparation through publish or
discard is one exclusive synchronous interval, never queued across event-loop
turns or to another thread. No scripts, GC, native/gameplay writes, object/component
unload, array mutation, schema/service replacement, binding/grant changes, another
independently outstanding preparation or version-table move/rebind/prune/edit
may interleave it. Required
borrows must remain alive throughout. Preparing a replacement into the same
output is allowed: failure retains the original ready preparation; success
discards it and installs the replacement. It cannot publish the original midway
through replacement preparation. Wrong-receiver/generation rejection is a
misuse guard, not permission to violate object/storage lifetime. Destructors and
moves never dereference native borrows. No new reservation manager or partial
lock scheme is introduced: it would not cover existing native/script writers.
ASSUMPTION: a future host admission loop can maintain this exclusive interval
through synchronous durable acceptance — affects integration; it must be proven
before enabling writes. This gate's tests use that explicit owner-thread contract.

**Cost / access:** prepare visits admitted rows/values and current native storage,
then retains bounded owned replacement columns and existing effect/counter
staging. Publication walks changed spans and index updates linearly; insertion
retains the existing bounded backward merge cost. Replacement value copying adds
at most 65,536 primitive bytes at the current 16,384-element cap, plus row storage;
no latency/allocation improvement is claimed. Native destination pointers are
justified because storage lies in separate existing pool allocations; resolving
indices after durable acceptance would reintroduce fallible work. These bounded
borrows expire with the synchronous interval and never reach disk or wire.

**Simplification / Implementation Map:** questions 1/2/3/8 retain one validation
path, one native publication path and the existing ledger merge. No apply/reverse
simulation, duplicate post-commit admission, new persistence format or generic
callback framework. Modify `propset_snapshot.hpp`, `runtime.hpp`,
`propset_edits.cpp`, `propset_assignments.hpp/.cpp` and focused existing tests.
The prepared wrappers are private data safeguards over real owned/borrowed rows,
not a second resource/identity model.

**Build Sequence / done:** separate native/server/test source owners; director
reviews publication ordering, then source freeze, sequential -j2 build and
headless test batches <=25 cases with external 60-second limits. Prove successful
prepare leaves native values/dirty bits/counters/output untouched while exposing
exact effects; caller input can be destroyed/changed before publish; discard is
inert; moves transfer readiness; default/double/wrong-receiver publication rejects;
late native prepare failure preserves prior output; empty/no-op publishes once;
and successful publication matches existing apply for typed mixed/fixed fields,
versions and sparse effects. Preserve existing max-element/capacity/ABA/regression
checks, format, profile boundary, command ledger and immutable retained history.
No GUI/GPU/offscreen execution, installation or project writes. Allocation-failure
injection remains explicitly unverified without an isolated existing harness.

<a id="legacy-storage-text-and-history-findings-constraining-the-next-gates"></a>

### Storage, text and history findings constraining the next gates

`WorkspaceStore::commit_changes` currently stores events/inverse and advances the
commit only when complete replacement files differ (`workspace_store.cpp:700,
740–746`). An effects-only call yields a committed no-op receipt without storing
those effects. Its history tests use opaque payload strings and prove retention,
not compensation semantics. Do not attach prepared primitive effects to that API
and claim autosave. The compact-log design still requires durable targets/rebinding,
checkpoint/schema identity, exact replay and idempotent outcome/uncertainty rules.
Raw handles and UUID policy remain undecided for persistence. Ordinary JSON files
remain the VCS representation; current verified storage behavior is unchanged.

For text, profile-authored read keys are not writable slot identities. Current
`ObjectLocStringEdit` compares/replaces whole LocStrings and requires unique
whole targets, so independent translations falsely conflict. The next text gate
must group distinct locale/StrRef selectors against one current owned LocString,
preserve unrelated translations and distinguish empty-present from absent.
Direct LocStrings can publish by nonthrowing move/swap; propset TextRefs need the
same checked original-layout preparation as primitive storage, then POD stores
and dirty marking. Never retain a Strings catalogue pointer across appends.
`make_text_ref` can leave an unused entry if its later copy throws; decide bounded
atomic prepared append before composing heterogeneous publication. References are
mutable catalogue indices, not owned inverse content. Two existing apply calls
in succession are not an atomic mixed primitive/text transaction.

Personal history must retain each entry's latest accepted transition and separate
mutable active slot guards. For consecutive compensation, only same-stream guards
matching the restored full slot, bit-exact value and the selected transition's
recorded before-version may rebase to the accepted compensation's after-version.
Do not refresh guards merely because current values match: that admits remote ABA.
Historical before/after versions remain immutable evidence. Stack/cursor, expiry,
new-edit branching and durable publication rules still need their complete design.

Sparse inverse shape also remains a required boundary: 128 selected pages can
produce 16,384 sparse effects but thousands of disjoint inverse runs, beyond the
current 128-range input. Do not split undo into separately visible applies, drop
changes or shrink forward acceptance to make history tests easier. Design a
bounded atomic sparse application/grouping path that preserves exact slot grants
and unrelated values before claiming every accepted effect batch is undoable.

<a id="legacy-prepared-primitive-publication--implementation-and-evidence-2026-11-10"></a>

## Prepared primitive publication — implementation and evidence, 2026-11-10

Implemented the native/server prepare-publish boundary using the existing
validation and publication paths. Existing apply APIs delegate to the same two
phases. Preparations own replacement values, exact effects and counter staging;
only bounded native destination addresses and the version-table identity are
borrowed through the synchronous exclusive interval. Native publication checks
its explicit live receiver and pool generation before any destination access.
Server publication checks its explicit Runtime/table/context/size/capacity first,
then performs native stores, reserved counter publication and effect movement.
No storage, transport, profile policy or client edit route was enabled.

Move-only private preparations prevent manufactured destination/counter rows.
Default/moved/consumed tokens reject without writes; valid tokens consume once,
including empty/no-op batches. Same-output replacement stages atomically: a late
failure leaves the earlier valid preparation usable. Source review found and
fixed a self-move hazard before building: a default server move assignment could
keep native readiness while self-moving away its vector staging. The explicit
self guard preserves the complete token, and both native/server tests cover it.
No receiver guard authorizes arbitrary object/array/writer interleaving; the
exclusive owner-thread/lifetime contract remains an integration precondition.

**Verification:** Linux focused target and server build pass with -j2, and
**116 distinct headless checks pass** in sequential <=25-case processes under
external 60-second limits:

| Cohort | Passing cases |
|---|---:|
| Assignment authority and prepared server publication | 22 |
| Native primitive edits and prepared native publication | 26 |
| Primitive snapshots/profile declarations | 46 |
| Authored text mutations | 8 |
| Propset subscriptions/profile registration | 14 |

Ten new cases prove prepare-without-publication, owned values after caller input
mutation/destruction, exact effects before publication, discard without changes,
move/self-move and one-time consumption, wrong table/live Runtime rejection,
late failed replacement after counter capacity reservation, successful replacement,
empty/saturated no-ops and final value/dirty/counter parity. Existing 16,384-effect,
100,000-counter capacity, ABA, malformed input, full-handle and alternate/NWN
profile regressions continue to pass. Runtime replacement tests deliberately
exercise the metadata guard through the new live receiver; they do not claim
service changes are supported during an otherwise valid prepared interval.

Saved XML measures `PreparedPropsetFields` at **6,240 bytes** and the server
preparation at **6,512 bytes** on this Linux ABI; these include fixed destination
rows/vector headers, not owned heap payload or temporary validation snapshots.
Slot/effect rows remain 32/48 bytes. The common small scalar/fixed edit shares the
same bounded path as the maximum batch. No latency, throughput or allocation
improvement is claimed. The additional owned replacement copy is bounded by
65,536 primitive bytes at the current expanded-element cap.

The 129-command registration audit, profile boundary, changed-C++ formatting and
whitespace checks pass. The final manifest under
`tmp/server-client-verification/propset-prepared-verification.json` records exact
case lists, build/check logs, source/binary/fixture hashes and retained-history
integrity before checkpoint. Retained requirements remain byte-identical to
`04f0ccdee`. Allocation-failure injection, Windows and performance measurements
remain unverified. No GUI/GPU/offscreen run, installation/promotion or source
project write occurred; installed applications remain `2730ba0cf`.

**Final self-check / remaining work:** the written framing, observed data, bounds,
borrow justification, batch APIs, rejection policy and simplification are matched
by source review and the checks above. This is a preparation/publication gate,
not durable acceptance or semantic history. Keep the recorded text selector and
TextRef staging requirements, sparse inverse shape, personal compensation guards,
all-writer integration and stable recovery targets as required subsequent gates.
The existing replacement-file store cannot accept effects alone; preserve its
verified durability behavior until the compact-log replacement is fully designed
and tested. Autosave and client authoring are not enabled by this checkpoint.

<a id="legacy-grouped-text-and-mixed-native-fields--contract-2026-11-10"></a>

## Grouped text and mixed native fields — contract, 2026-11-10

**Tier 2 / Frame:** compose grouped locale/StrRef changes and existing primitive
ranges into one prepared native publication. Different translations of one field
must not compare/replace an old whole LocString; mixed batches must not partially
publish if their second partition rejects. This is the next native foundation,
not server permission/version admission, a wire schema, undo or durable acceptance.
Keep existing client read-only gates and compatibility text APIs until their
callers migrate. Unsupported sources/values reject explicitly; the existing
verified paths remain available to their current callers.

**Patterns & Conventions Found / observed data:** ObjectText has direct object,
Area and Module LocStrings plus profile-bound scalar TextRefs. Its current apply
compares whole LocStrings, rejects duplicate whole targets and may allocate after
writing starts. LocString contains distinguishes absent from present-empty; its
moves are nonthrowing. The alternate Chronicle fixture has inscription: TextRef
and number: int. The fixture carries English text, French empty-present and a
French feminine translation with StrRef 1000. Inspected native JSON examples:
Agent (5 bytes), Drorry (6), Tildspeas (9) and Pause test bow (14), with empty
fields, an explicit empty description and StrRef 13213. These three fixture files
are 5,513/5,695/2,832 bytes; they establish input cases, not a production workload
distribution. Common authoring is a small selected variant on one existing target;
complete preserved translations can cost more than that selected value.

Strings stores append-only mutable TextEntry rows (authored LocString + runtime
overrides). References are one-based uint32 indices, zero invalid. There is no
release/refcount/reclamation path. make_text_ref(LocString) currently appends then
copies, permitting a stranded entry on copy failure. Current generic TextRef
reads allocate VM values; the new native preparation will read validated POD
storage directly. Reuse full handles, existing ObjectLocStringTarget, Language,
strict string::valid_utf8, checked pool layout and prepared primitive publication.
No field names from an NWN profile, UI keys or display names select write storage.

**Architecture Decision / native input and output:** use separate flat batches
`ObjectLocalizedTextAssignment` (target, language/feminine, expected/desired
presence plus owned text) and `ObjectStrrefAssignment` (target and expected/desired
uint32). Their combined count is <=128. Absent text requires empty bytes; present
empty is valid. StrRef accepts the complete uint32 domain with UINT32_MAX unset;
locale metadata cannot be smuggled into a StrRef row. Reject duplicate complete
selectors, including identical duplicates. Distinct variants and StrRef on the
same target are allowed. Validate selected languages through Language and reject
unsupported feminine variants, NUL, invalid UTF-8 or >16 KiB selected strings.
No normalization/truncation. A no-op still validates its exact selected expected
value but produces no effect, new reference or dirty mark.

One `PreparedObjectFields` privately owns existing PreparedPropsetFields, grouped
text postimages, direct/native TextRef destinations, owned changed-selector
`ObjectTextEffects` and a prepared Strings append. Its const text_effects accessor
exposes selected before/after values, never TextRef indices as inverse content.
Native primitive expected/desired semantics and bounds remain unchanged. Combined
primitive/text inputs may name <=16 full owners; primitive ranges stay <=128 with
<=16,384 elements. Text selections/StrRefs add at most 128 selectors, not another
16 owners. Every single edit uses the same batch path; empty partitions are valid.
This native type is not a replacement server operation envelope or field identity.

**Grouping transform:** validate complete shape/limits first; group by full native
target, not shared TextRef or display name. Resolve each target's existing storage
once, read current authored content once, validate selected expected values and
compose one owned postimage preserving all unselected translations and StrRef.
Direct object_name, area_name, module_name and module_description remain distinct.
An unset TextRef reads as empty; a nonzero stale reference rejects. Preserve exact
selected effects in input order, separately for localized and StrRef partitions.
Copy no TLK resolution into authored content. Preserve the selected target's
runtime overrides in a fresh TextRef postimage; changing authored text is not an
implicit reset of independent runtime state. Existing shared entries/other owners
remain unchanged. No-op targets retain their original reference.

Use a 1 MiB selected owned-value budget per expected/desired side, and separately
bound complete grouped current/postimage text storage to 1 MiB per side. Bound
current content before copying. Composition uses admitted current/selected data;
check the resulting postimage capacities before catalogue/native publication.
This is bounded staging, not a claim that allocator capacities are known before
construction or that all simultaneous staging copies fit in one 1 MiB allocation.
Validate retained source variant structure (supported unique sorted locale IDs,
UTF-8/no NUL and <=16 KiB each) rather than copying malformed hidden variants.
Retain existing feminine variants for any supported base language, as legacy
LocString/override writers permit; the stricter has_feminine policy applies to
selected writes, not unrelated preserved authored text or overrides.
The full-content budget is a provisional authoring policy, not measured
usage. Reject oversized preserved content before publication. Add a conservative
LocString retained-storage accounting accessor (vector capacity and string
capacities, saturated arithmetic), excluding the LocString object itself; charge
small-string capacity conservatively. No general memory accounting framework.

**Prepared Strings append / retention:** introduce one move-only PreparedTextRefs
batch token and TextRefReplacement rows (source reference + authored postimage)
at the existing Strings boundary. prepare_text_refs validates <=128 rows/1 MiB
owned staged entries, source refs/overrides, uint32 index headroom and remaining
quota; copies complete postimages including source overrides before reserving
catalogue capacity. Source zero supplies empty overrides. Proposed refs are
current_size+i+1 in input order, not resolvable until publication. Reserve may
enlarge capacity but changes no logical entry or quota. Same-output replacement
is atomic; failure keeps the original ready token. No-op text groups submit no
append row. Publication consumes once and moves prebuilt TextEntry rows into
reserved storage; no allocation follows the first append. Copy-on-write creates
one reference per changed propset target, not separate before/after entries.
A narrow legacy make_text_ref(LocString) fix stages its complete entry before
push, preserving existing accepted inputs and behavior.

Because accepted replacements have no proven reclamation path, apply provisional
new-path ceilings of **100,000 published authoring entries and 64 MiB cumulative
owned entry/text/override payload per Strings service lifetime**. Charge only
successful publications, using actual retained capacities plus entry storage.
Discard/failure consumes neither references nor quota. At exhaustion reject before
mutation; never evict/reuse live indices or mutate shared entries in place. Quota
resets only with the complete Strings reference universe. Existing legacy loading,
set_text and override setters remain outside this accounting: this bounds new
append-path charges, not total engine text memory or later legacy growth. Those
writers must participate before live authoring is enabled. Global catalogue spare
capacity is separate: grow geometrically with explicit uint32/max-size bounds;
reallocation can visit existing legacy entries. No per-edit full-catalogue copy.

**Checked TextRef destination:** add a narrow private pool resolver alongside
prepare_primitive_field. Require existing pool/original definition, field-count
and object-type compatibility; full live native handle and header owner bits;
original offset_to_field mapping and allocated field type; exact scalar registered core.types.TextRef with
native size/alignment and no heap references; no component array; aligned in-bounds
storage within both current definition and allocated entry. Reuse the pool's
existing per-field uint32 vector to retain original TypeIDs instead of redundant
0..N-1 indices; both primitive and TextRef resolvers compare the original type.
This preserves the vector's storage/allocation cost and rejects in-place descriptor
type changes at the same offset. Normal redefinition already changes the definition
pointer. Never create storage.
Read/write uint32 TextRef POD via memcpy and reuse exact noexcept dirty marking.
Do not expose arbitrary native-value/offset writes or change the primitive wire
enum. The mixed preparation owns the resolved addresses only for its exclusive
interval; no native pointer appears in effects, wire or disk.

**APIs / publication boundary:**
- `prepare_object_fields(runtime, strings, service_generation, native_bindings,
  expected_primitives, desired_primitives, localized_rows, strref_rows, prepared,
  error)` stages grouped text, catalogue append, primitive validation and all
  publication destinations. Prior prepared output/native values/dirty flags/
  logical catalogue/quota remain unchanged on failure; reserve capacity may grow.
  Primitive bindings must be current even for an empty primitive partition.
- `publish_object_fields(runtime, strings, PreparedObjectFields&&) noexcept`
  checks every receiver, service/pool generation, readiness and catalogue
  size/capacity/quota guard BEFORE any append or native store. Then publish reserved
  catalogue rows, primitive spans, direct LocString moves, TextRef PODs and dirty
  marks through private nonthrowing routines, consuming readiness once. There is
  no rejection path after the first mutation. Owned text effects remain inspectable
  after consumption. Default/moved/consumed/wrong-receiver input rejects unchanged.
- Keep public primitive/Strings publishers as checked wrappers over the same
  private ready/unchecked portions. Only the narrow mixed composer receives friend
  access. No callback framework, generic transaction registry or fallback reversal.
  An apply_object_fields wrapper may simply prepare then publish.

**Ownership/lifetime/platform/cost:** Linux single kernel owner thread; all source
inputs may be released after successful preparation. Tokens own postimages/effects;
native/Strings/table addresses are bounded synchronous borrows. The interval through
publish/discard cannot cross a frame/event-loop turn or permit scripts, GC, native
writes, array/object/component/schema/service changes, Strings append/set_text/
override mutations or an independent preparation. Same-output replacement is
allowed; earlier preparation is not published midway. Destroying/moving/discarding
a token never dereferences borrows. This is required host admission behavior before
future live/durable integration, not implemented global writer interception.

Grouping uses bounded indices into contiguous target rows; <=128 prior-row
comparisons avoid a new hash table. Preparation cost scales with selected rows and
complete touched texts, including preserved overrides/copies. Publication traverses
changed destination rows and moves/fixed-size stores; normal deallocation of old
direct values may occur. Rare catalogue growth copies/moves existing entries and
pays for amortized spare capacity. Pointers are justified because resolving pooled
and direct native storage again after durable acceptance would be fallible.
No latency/throughput or zero-allocation preparation claim; measure before claiming
improvement. Count/byte quotas are explicit policy assumptions, not workload facts.

**Simplification / Implementation Map:** reuse existing native targets/primitive
preparation and one composed publication; group once; keep only changed selector
effects; allocate only complete postimages before publishing; retain old entries
rather than invent unsafe reference reclamation. Do not add UI-specific protocols,
resolve rules on the client, change SQLite or opt in profile write fields. Native
work spans ObjectText, private Runtime/PropsetPool publication helpers, Strings
and the small LocString accounting accessor. Existing UI text compatibility routes
remain explicitly unmigrated; this new batch does not silently change their undo.

**Build Sequence / done:** separate source owners for Strings/accounting, native
pool/publication helpers and grouped ObjectText/composition, with matching tests.
Review the exact shared header interfaces before build; source freeze and -j2,
headless <=25 cases/process with external 60-second limits. Prove two translations
captured before either edit both compose; multiple locale/StrRef selectors on one
target, empty-present/removal/full uint32 refs; mixed primitive/direct/TextRef
success and selected reverse content; stale selector or late primitive failure
leaves all participants/catalogue/quota/output unchanged; shared-ref/override
preservation; no-op/discard/move/self-move/default/double/receiver/service guards;
forged handles, shifted layout, absent/stale storage, malformed text/duplicates/
size/count/quota exhaustion; owned inputs/effects and complete limits. Retain prior
primitive/assignment/snapshot/text/subscription checks, add relevant Strings/text
read regressions, audit 129 commands/profile boundary/format/history integrity.
No GUI/GPU/offscreen, install/promotion, user-project write or allocation-failure
claim without isolated injection evidence.

**Open integration work:** server-declared writable text mapping, selector conflict
versions/ABA, all-writer participation, arbitrary sparse compensation, personal
history and durable targets/logging remain subsequent required gates. This mixed
native transform alone supplies no permission and no durable outcome. UUID stays
undecided. Retention quota is backpressure, not reclamation; global text-writer
accounting must be completed before long-running authoring is claimed.

<a id="legacy-grouped-text-and-mixed-native-fields--verification-2026-11-10"></a>

### Grouped text and mixed native fields — verification, 2026-11-10

The native preparation/publication gate is implemented. Ten new ObjectTexts
cases cover grouped selectors and mixed primitive/direct-LocString/TextRef batches;
the eight existing compatibility cases remain unchanged in behavior. Preparation
owns selected effects and replacement content, resolves each text destination once,
and publishes only after every participant's guards pass. Independent code review
confirmed that no allocating or rejecting operation follows the first append/store.
This guarantee requires the documented exclusive synchronous owner-thread interval;
it is not interception of all existing engine writers.

Both `rollnw_workspace_targets_test` and `rollnw-server` build at `-j2`. An explicit
LocString test-initializer warning was corrected; the final rebuild is warning-free.
All **151 Linux CPU/headless cases pass**, run sequentially in eight processes with
at most 25 cases and an external 60-second timeout per process:

| Cohort | Passing cases |
| --- | ---: |
| Server propset assignment/version contracts | 22 |
| Native primitive edit/preparation contracts | 26 |
| Propset snapshots and profile assignment declarations | 46 |
| ObjectText compatibility and mixed native publication | 18 |
| Strings/accounting/prepared references and authored text reads | 25 |
| Propset subscriptions and selected-information registration | 14 |

The new coverage proves disjoint translations captured before either edit still
compose, multiple locale/StrRef selectors share one postimage, and present-empty,
removal and full unsigned StrRefs remain distinct. Mixed success preserves shared
source entries, other owners, unselected translations and runtime overrides,
including retained English feminine content. Late text/native rejection preserves
all live values, dirty flags, logical catalogue/quota and a prior ready output.
Tests also cover owned inputs/effects, no-ops, discard/move/self-move, double
publication, foreign/replaced receivers, exact full handles, absent/stale refs,
same-offset type changes, shifted offsets, malformed/duplicate selections, 128
selectors, the combined 16-owner bound and complete retained/postimage budgets.

Twelve prepared-reference cases exercise actual 100,000-entry and 64 MiB new-path
quota ceilings, unchanged accounting on rejection/discard, empty publication at
exhaustion, and legacy loading outside those quotas. The accounting case verifies
retained vector/string capacity rather than logical string length alone. No claim
of global text-memory accounting or reference reclamation is made.

The 129-command registration audit, profile boundary, changed-C++ formatting and
whitespace checks pass. The boundary check now matches a complete `.propsets`
package identifier, allowing the native `runtime.propsets_` member without
exempting ObjectText or permitting profile dependencies. Five rejected dependency
spellings and two accepted native-member spellings are checked separately.
The 70 saved fixture hashes and immutable retained-history suffix are unchanged.
Exact case lists, build/check logs and final source/binary/fixture hashes are saved
in `tmp/server-client-verification/object-fields-verification.json` before checkpoint.

**Final self-check / remaining work:** framing, real fixture cases, cost/bounds,
batch contracts, borrow justification, rejection policy and simplification are
documented above and checked against this implementation. No latency/throughput,
allocation-failure injection, Windows or GUI/GPU/offscreen result is claimed.
No installation/promotion or user-project write occurred. Server writable text
mapping and selector versions, all-writer participation, sparse inverses, personal
history and compact durable recovery remain subsequent gates. Storage behavior,
profile write opt-ins and client read-only controls are unchanged.

<a id="legacy-declared-text-and-mixed-server-admission--contract-2026-11-11"></a>

## Declared text and mixed server admission — contract, 2026-11-11

**Tier 2 / Frame:** finish the server-side in-memory admission path for mixed
primitive and authored text edits. Explicit selected-profile eligibility, exact
host grants and independent selector versions must lead to one native publication
and one counter/effect publication. This advances generic authoring, not a widget
protocol. No client write route, persistence/undo claim or NWN write opt-in belongs
to this gate. Plan B for unsupported inputs is explicit rejection with unchanged
native values, logical counters and prior outputs; keep current verified APIs.

**Patterns & Conventions Found / real data:** primitive assignment declaration,
version and preparation APIs are in `smalls/propset_views.hpp`,
`server/propset_assignments.hpp/.cpp`; their manifest has primitive fields only.
`ObjectText` now supplies atomic mixed native preparation and grouped selected
text effects. `nwn1/authored_text.smalls` reuses read key 1 for several name storage
locations and key 4 for Module and multiple TextRef descriptions. The alternate
workbench fixture uses keys 700/9001 with renamed sources/columns and reordered
arguments. Neither is a canonical writable identity. Existing native Chronicle
fixtures have TextRef inscription and primitive number fields. Ordinary selected
text is small in the inspected fixtures; production distributions/rates remain
unmeasured. Preserve current synchronous Linux owner-thread service/generation
contracts, bounded batches, error_context diagnostics, formatting and data layout.

**Architecture Decision / explicit declarations:** add an optional typed profile
`text_assignments() -> array!(core.replication.TextAssignment)` hook. Rows name
an authoring field and select existing ObjectLocStringStorage plus schema/field
names only for propset TextRefs. Storage kinds describe generic existing engine
storage, never NWN field codes. Absent/empty hook declares no writes. Each row
opts into direct authored locale/StrRef assignment without required callbacks or
dependent writes; conditional/profile-rule edits remain unsupported. Production
NWN supplies no declarations in this gate. Names are 1..256 strict UTF-8 bytes,
no NUL; <=4096 rows and <=1 MiB owned metadata. Reject unknown storage, malformed
names and schema/field data on direct storage. Preserve output on any failure.

Compile into a bounded `TextBindings` table with owned names, intrinsic owner-type
restrictions and private native layout bindings. Sort names; positions +1 are
world/schema-generation-scoped text field IDs. Reject duplicate names and duplicate
native destinations under different names, avoiding independent counters for
aliases of one physical slot. Shared TextRef catalogue entries on different native
owners remain independent authored slots. Resolve named propset fields once,
requiring exact registered scalar TextRef metadata and retaining its compiled layout;
never create objects/components or run per-edit profile providers. Direct object,
Area and Module storage stays distinct. Current context and full handles guard
batch native resolution; no TypeID, offset or catalogue TextRef is a wire identity.
Metadata resolution checks current compiled layouts and existing components but
does not inspect field bytes. Original allocation/layout and TextRef source
validity are checked by the shared bounded native capture/preparer before content
reads. This avoids adding a separate public engine metadata bridge. Cold version
seed validation uses that bounded native capture to prove capturable original
storage; repeated selectors for one field share a single presence probe. Metadata
resolution remains batched, but each distinct source is probed through a size-one
capture: applying the edit batch's 1 MiB source cap to an arbitrary group of
restored fields would reject valid state accumulated through separate edits.
The cold path pays one bounded native capture call per distinct field; it does
not introduce a second singular implementation or a relaxed edit-budget mode.

This table is separate from primitive read manifests because direct LocStrings and
TextRefs are not primitive fields. Do not change read wire schemas or infer writes
from read keys, names, audiences or returned records. A future client/UI gate must
explicitly join displayed selections to these declared write IDs. Stage text and
existing information declarations together at `register_view_information` before
replacing either table, under the same strictly increasing authority generation.
Gather the optional hook at normal server startup. Existing primitive-only
registration cannot authorize text; mixed admission requires both tables to have
the same current world/schema/runtime epoch.

**Component Design / input contracts:** preserve PropsetAssignmentBatch and its
scalar/fixed primitive path. A mixed ObjectAssignmentBatch contains that primitive
partition (also carrying world/generation when empty), plus separate localized and
StrRef rows using full ObjectHandle and declared text field ID. Localized rows
carry the existing canonical LocString translation ID, expected/desired presence
and owned UTF-8 bytes; StrRef rows carry expected/desired uint32 only. Each carries
its expected selector version. Do not use source TextRef indices or resolved TLK
text as expected/inverse content. Empty partitions use the same batch path.

Host text grants are <=4096 sorted unique exact `(owner, field, selector)` rows;
no wildcard/whole-text permission is implied. Reuse canonical translation IDs;
UINT32_MAX denotes the distinct StrRef selector in grant/version keys only.
Localized input must select a supported authoring language/gender and cannot use
that sentinel. Host scope/role/revocation checks remain outside this transform;
read grants and declaration eligibility never grant an owner write permission.
Admit both partitions' metadata, grants and combined owner bound before native
content or counter reads. Preserve <=128 primitive ranges/16,384 elements and
<=128 total text selectors, with <=16 owners across both partitions. Do not reduce
existing primitive acceptance to simplify mixed effects or later undo.

**Bounded native capture:** add a selected text capture batch beside existing
ObjectText compatibility reads. Inputs are locale selectors and StrRef targets;
outputs are equally sized owned native assignment rows with current values on
both sides. Reuse the mixed preparer's checked target resolver, without VM Value
allocation, component creation, catalogue mutation or whole-LocString copying.
Resolve/group once, validate complete retained authored source structure and its
existing 1 MiB grouped bound before copying selected bytes; enforce <=128 selectors,
<=16 owners, 16 KiB values and the existing selected-owned byte limits. Publish all
output slots only after complete validation. Keep legacy compatibility read APIs
unchanged. Server capture combines this with existing primitive snapshot capture
and exact current selector versions in one exclusive interval.

**Selector versions / retention:** a sorted sparse TextVersions ledger keys full
owner, canonical declared field ID and locale/StrRef selector. Missing admitted
slots have version 1; changed slots retain versions 2..INT64_MAX. No-op validates
both expected value and version, creates no row/effect/ref and permits saturation;
changed saturated slots reject the entire batch. Removing a translation retains
its counter. Thus A->B->A, absent->present->absent and StrRef unset->set->unset
cannot revive stale edits. TextRef replacement must not change guards on untouched
translations. Cold trusted seeds require eligible live fields, unique canonical
keys and versions >=2. Same-world rebind requires a greater schema generation;
prune only genuinely destroyed/replaced full owners, never view closure, revoked
grants, component absence or removal of text.

ASSUMPTION: a separate provisional ceiling of 100,000 text selector counters is
acceptable alongside the existing 100,000 primitive counters — affects resident
memory and rejection policy. State the combined 200,000-row maximum explicitly;
measure row sizes in tests. A full table accepts existing-slot edits/no-ops but
rejects newly changed selectors before native publication. Use bounded geometric
capacity growth and the existing indexed updates/backward merge pattern. This
adds bounded text memory rather than stealing previously admitted primitive slots.
Text expected/desired/effect payloads retain their 1 MiB-per-side and row bounds,
separately from the existing <=1 MiB primitive effect payload; the aggregate is the
sum, not a new shared cap that shrinks either legal partition. Native preparation
also owns its bounded replacements/effects; do not claim a 1 MiB peak process cap.

**Data Flow / single publication:** split reusable private primitive metadata/
snapshot translation and counter/effect staging from native preparation. Existing
primitive APIs use those stages and their existing native publisher; mixed APIs
use them and one PreparedObjectFields. Do not nest a ready primitive native token
inside another native preparation, copy the whole ledger, validate grants twice,
or introduce callbacks/type-erased transaction registries. Primitive and text
staging must complete before any native mutation. Stage exact changed-only owned
before/after effects and selector version transitions, with no resolved TLK text.
Reuse input comparison semantics to stage effects; native preparation proves the
expected values and storage before the token becomes ready.

Prepared mixed output privately owns one native token, both counter update/insert
partitions and effects. It borrows exact runtime/Strings/table identities only for
the documented exclusive synchronous interval. Before any publication, check both
ledger identities/epochs/sizes/capacities, then call publish_object_fields once.
After native success, only no-throw indexed updates, reserved backward merges and
effect moves remain. No lookup, allocation, recapture or rejection follows the
first native store. Failure preserves prior prepared output, native/dirty state,
logical counters, catalogue and quota; reserve capacity may grow. Default/moved/
consumed/wrong-receiver tokens reject; same-output replacement and self-move keep
the existing guarantees. No host event turn, native/script writer, GC, object/
component/schema/service/table/grant mutation or independent preparation may
interleave. Discard/move never dereferences stale borrows.

**Cost / simplification:** cold declarations resolve/sort <=4096 names and retain
bounded metadata; normal resolution indexes compact rows directly. Repeated edits
visit selected values/text and binary-search sparse counters. First-touch insertion
may move resident rows linearly, as the existing primitive ledger does. Selected
capture avoids copying unselected authored text but still validates its bounded
structure. Owned native and server effects duplicate bounded selected text content;
no extra transfer abstraction is justified yet. Questions 1/2/3/8 remove per-widget
write types, inferred read permissions, aliases, duplicate native preparation and
per-edit whole-ledger copies. Native pointers are justified solely by the already
verified no-fail publication interval; ledger hot paths use indices. No latency,
throughput, allocation or memory-improvement claim without measurement.

**Implementation Map / Build Sequence:** extend the selected-profile hook/parser,
core.replication declarations and server registration; add text binding and mixed
assignment modules under lib/nw/server; factor existing primitive staging; extend
ObjectText with bounded selected capture. Add focused declaration/binding, native
capture and mixed server tests. Director owns shared CMake/plan edits; agents own
nonoverlapping production/test files and coordinate headers before implementation.
Review source/publication ordering, freeze all sources, build at -j2, then run
sequential headless cohorts <=25 cases/process with external 60-second limits.

**Define done / verification:** prove alternate-profile declarations, absent and
malformed hooks, alias rejection, atomic registration and generation fencing;
exact grants before content/counters; disjoint locales/StrRef/primitive edits from
old captures; overlap/ABA and stale no-op rejection; empty-present/removal/full
unsigned StrRefs; shared refs/overrides; mixed late failure of either partition;
owned outputs/token lifecycle and live receiver guards; bounds/capacity/saturation/
pruning/changed layouts/full handles. Preserve all prior primitive, text, snapshot,
subscription and profile registration checks. Check command ledger, profile boundary,
format, fixture and immutable-history hashes; save final evidence before checkpoint.
No GUI/GPU/offscreen, install/promotion or source-project writes. Allocation-failure
injection remains unverified without an isolated harness. Any observed partial
publication, alias ABA or grant bypass disproves this design and blocks this gate.

**Still required before live authoring:** all-writer version/quota participation,
explicit UI/read-to-write linkage, authoring grants/lifetime host integration,
sparse inverses and personal history, stable recovery targets and compact durable
logging/checkpointing. Current replacement-file store and client read-only barriers
remain unchanged; UUID remains undecided. These open gates stay in this plan.
