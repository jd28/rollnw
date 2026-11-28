> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-declared-text-and-mixed-server-admission--verification-2026-11-11"></a>

### Declared text and mixed server admission — verification, 2026-11-11

Implemented the optional profile hook, bounded named text binding table, atomic
information/text registration, bounded selected native capture and mixed server
capture/prepare/publish/apply APIs. No production NWN text fields were opted in.
Read keys and audiences confer no write permission; declarations remain server-local
metadata pending an explicit client/read-to-write join. The existing primitive
public APIs now share metadata/counter staging with the mixed path, which owns
exactly one mixed native preparation. Primitive effects move into the combined
result without a second retained copy.

Independent review checked grant-first ordering, full owner and schema/runtime
identity, aliases, per-selector ABA, no-op/saturation behavior, capacity, and the
single native publication followed by nonthrowing counter updates. Review found
and fixed an important cold-seeding boundary: a valid ledger accumulated from
small edits must not be rejected because a subsequent arbitrary group of source
texts exceeds one edit batch's 1 MiB limit. Metadata resolves in batches; each
unique text source is probed through the same bounded size-one capture. A regression
restores 32 selector seeds across 16 owners/two native fields with four 16 KiB
translations per target, totaling 2 MiB of authored content. No edit limit was
relaxed and no second singular capture implementation was introduced.

**Linux evidence:** focused tests and rollnw-server build with -j2. Initial test
compilation exposed explicit ObjectHandle initialization and shadowed-name issues;
those fixture-only issues were fixed before the warning-free final build. All
**182 distinct CPU/headless cases pass**, sequentially in ten processes with at
most 25 cases and an external 60-second timeout each:

| Cohort | Passing cases |
| --- | ---: |
| Profile text declarations, bindings and atomic registration | 12 |
| Mixed server admission, selector versions and publication | 15 |
| Existing primitive server admission/version contracts | 22 |
| Native primitive edits/preparation | 26 |
| Primitive snapshots and profile declarations | 46 |
| Native text compatibility, mixed publication and selected capture | 22 |
| Strings, prepared references and authored text reads | 25 |
| Propset subscriptions and selected-information registration | 14 |

The new server cases exercise disjoint locale/StrRef/primitive edits captured
before either commit; shared-reference/override preservation; presence and StrRef
ABA; current versus stale/saturated no-ops; missing/invalid grants before native
content or counter reads; mixed late failure preserving both tables, native bytes,
dirty flags, quota, effects and a prior ready preparation; token/receiver/service
lifetimes; epoch fencing and true-owner pruning. Capacity checks seed the full
100,000-text-row table using scalar storage, retain existing-slot/no-op behavior,
and prove that text capacity does not steal primitive capacity. The maximal
mixed case publishes all 16,384 primitive effects plus 128 text effects across
16 owners. Native capture tests preserve output on malformed retained sources,
changed layouts/full handles and output/count/owner limits, and leave components,
references and dirty state unchanged.

GTest XML records 24-byte TextSlotVersion rows, 104-byte localized effect rows,
40-byte StrRef effect rows and a 7,576-byte prepared mixed token on this Linux ABI.
At the configured table limits, primitive/text row payload totals 3,200,000 +
2,400,000 = 5,600,000 bytes. These are layout/payload facts, not heap/peak-process
measurements; owned strings, vector allocations, metadata and other staging are
additional. No latency/throughput improvement or allocation-failure injection
result is claimed.

The 129-command registration audit, changed-C++ formatting, whitespace and profile
boundary checks pass. The boundary inventory now covers both new server modules
and primitive assignment staging. Generic package checks distinguish quoted
package names/script imports from C++ members; seven dependency spellings reject
and four native-member spellings pass without exempting any consumer. The 70
saved source fixtures and immutable retained-history suffix are unchanged. Final
case lists, XML, initial/final build logs and source/binary/fixture hashes are saved
in tmp/server-client-verification/object-assignments-verification.json before
checkpoint. No GUI/GPU/offscreen run, install/promotion or user-project write
occurred; Windows remains unverified.

**Final self-check / next gates:** this closes the declared mixed in-memory
admission/version/publication gate, not a live-authoring or durability gate. The
framing, observed inputs, explicit bounds/errors, batch paths, native-borrow
justification and simplification are documented and verified above. Required
remaining work includes all enabled writers participating in conflict versions
and TextRef quotas; host lifetime/scope admission and explicit UI write linkage;
sparse compensation and personal history; stable replay/checkpoint identities,
compact durable operation acceptance and JSON checkpoint drains. Ordinary files
remain the VCS representation; SQLite behavior and existing read-only barriers
are unchanged. The active plan remains incomplete until those gates are satisfied.

<a id="legacy-sparse-mixed-compensation--contract-2026-11-11"></a>

## Sparse mixed compensation — contract, 2026-11-11

**Tier 2 / framing:** close the representability gap between accepted changed
slots and atomic inverse application. A 128-page forward edit can return 16,384
changed elements with thousands of gaps; the existing 128-range input cannot
express every inverse. Do not reduce forward acceptance, write unselected gaps,
or split a compensation into separate visible operations. Personal history and
durable acceptance remain subsequent integrations, not claims of this gate.

**Patterns & Conventions Found / real data:** `propset_assignments.cpp` admits
128 ranges, produces changed-only effects and reserves one counter merge;
`propset_edits.cpp` prepares at most 128 native destinations;
`PropsetPool.cpp:713` already proves original scalar/fixed backing storage and
can resolve a complete field without reading its elements. `ObjectText.cpp`
composes primitive/text publication into one prechecked token. Reuse those paths,
owned column arrays, full ObjectHandles, contextual failures and atomic output
moves. Existing fixtures include fixed Grid[1024] on 16 owners and scalar,
boolean, floating/newtype, localized-presence and unsigned-StrRef values.
ASSUMPTION: ordinary edits select a few contiguous fields; no live edit traffic
exists to establish a frequency distribution — affects keeping the dense path
and its present limits unchanged. Schemas are stable within one owner-thread
epoch; values and guards change per accepted operation.

**Architecture Decision / batch contract:** extend the write-only
`PropsetAssignmentBatch` with owned packed `elements`. Empty means the existing
contiguous representation. Nonempty means at most 128 unique full owner/field
groups; each row has first=0, count=selected cardinality, total=compiled extent.
Indices are packed in row order independently of primitive value-column offsets,
strictly increasing within each group, in [0,total), and total at most 16,384.
Existing expected/desired columns and versions remain packed in row order.
Scalar/fixed fields only; dynamic sparse writes reject until structural version
tracking exists. At most 16 owners across primitive and text partitions; exact
host grants must cover every selected element before any native content/counter
read. Distinct grants can cover separate selected elements; gaps grant nothing.
Dense 128-row/128-elements-per-row behavior and read/wire snapshots are unchanged.
Malformed, duplicate, excess, unsupported, stale or ungranted input rejects the
complete batch without logical mutations or replacement of prior ready output.

**Component Design / Data Flow:** server metadata admission validates indices,
eligibility and per-element grants; shared counter/effect staging uses the actual
selected index. Native write preparation accepts an explicit index span overload;
the dense overload delegates with an empty span. For indexed groups it resolves
the full existing scalar/fixed field once, compares only selected values, owns
replacement values/indices, and publishes only selected bytes. One group-level
choice selects contiguous memcpy or indexed copies; no branch on mode per slot.
All original layout/full-handle checks and <=16-owner checks remain enforced.
Mixed native preparation passes the span through the same token. Publication
still checks every receiver before its first store, then performs only reserved
native writes, dirty flags, counter merges and owned effect moves.

Add `reverse_object_assignments`: owned accepted effects plus current declaration
metadata -> one owned indexed mixed assignment batch, with expected=after,
desired=before and guard=recorded after-version. Sort primitive row indices by
full slot, group once and repack typed columns; preserve bit-exact float values,
text presence and full unsigned StrRefs. Reject malformed/non-changing effects,
invalid transitions, duplicate slots, unknown declarations and budget excess;
output is untouched on failure. The transform reads no live values and grants no
permission. Apply its result through the normal mixed admission/preparation path.
Repeated reversal uses the actual newly accepted transition, never fabricated
historical versions. Later personal history supplies separately rebased active
guards; this transform alone is not a complete undo stack or remote-ABA recovery.

**Cost / platform:** Linux CPU owner thread, existing discontiguous propset pools,
fixed row/value caps and noninterleaved preparation/publication constrain this
work. Indexed preparation owns at most 64 KiB of uint32 indices, charged with
row/value capacity to the existing 1 MiB payload bound; dense requests allocate
no index data. Native destinations stay <=128; no token per fragment or larger
stack arrays. Indexed access is monotonically increasing within each field;
metadata/grants use bounded lookups, counters existing sorted-table lookups.
Reverse grouping costs O(E log E) for E<=16,384 sorted row indices, followed by
linear repacking. Native destination borrows are necessary because existing pool
allocations are separate and resolving them after durable acceptance would be
fallible; their exclusive synchronous lifetime is unchanged. No latency claim;
measure layout/capacity and correctness, leaving end-to-end commit timing open.

**Simplification / Implementation Map:** questions 1/2/3/8 remove chunk tokens,
multiple ledger merges, full-field copies/reads, widening read protocols and
per-widget inverse codecs. Modify existing propset assignment/native preparation,
ObjectText span threading, mixed assignment reversal, and focused native/server
regressions. No new module, protocol version, persistence format, history cursor,
UUID policy or production profile opt-in. Director owns the mixed server/reverse
code and plan; agents own nonoverlapping native and primitive server changes.

**Build Sequence / Define done:** implement and review all boundaries, freeze
sources, build focused tests/server at -j2, then sequential headless cohorts
<=25 cases/process with external 60-second limits. Prove scattered inverse
batches beyond 128 runs, full 16,384-slot acceptance, unchanged gaps (including
foreign edits and unreadable nonfinite gaps), disjoint exact grants, mixed text
atomicity, signed zero, duplicate/order/extent/budget errors, late conflicts,
wrong receivers, token moves and prior-ready-output preservation. Retain existing
dense/native/mixed tests. Audit command ledger, profile boundary, formatting,
fixture hashes and immutable retained-history suffix. Save verification evidence
before checkpoint; afterwards recheck hashes/status only. No GUI/GPU/offscreen,
installation or source-project writes. Any changed gap, broadened grant or partial
publication fails this gate. Allocation-failure injection and runtime platforms
outside these headless checks remain unverified.

**Remaining gates / history research:** server-retained operation records must
keep the latest accepted transition and separate active guards; client per-tab
stacks remain UI-owned. Same-stream rebase requires exact full slot, bit-exact
restored value and the selected transition's recorded before-version, never
value equality alone. Failed/no-op edits do not discard redo; a new edit retires
only the relevant explicitly abandoned branch, not every tab in a stream.
Current file-based WorkspaceStore discards effects-only payloads and requires
pending drains before new edits; leave it unchanged until compact logging,
restart-stable target/schema mapping, exact replay, idempotent outcomes and
uncertain-commit fencing have a complete implementation. Ordinary JSON remains
the VCS checkpoint representation; UUID policy is still deferred.

<a id="legacy-sparse-mixed-compensation--verification-2026-11-11"></a>

### Sparse mixed compensation — verification, 2026-11-11

**Implemented:** existing write batches now carry optional packed element indices.
Contiguous capture/edit limits are unchanged; indexed groups admit exact selected
slots through the same eligibility, grants, version ledger and mixed native
publication. Native preparation owns the indices and compares/copies only selected
bytes after the existing original-pool/full-handle proof. No read snapshot or wire
layout changed. `reverse_propset_assignments` and `reverse_object_assignments`
validate accepted effects and repack one bounded inverse; they perform no live
capture, automatic guard refresh, permission grant or history-stack operation.

**Build and source review:** `rollnw_workspace_targets_test` and `rollnw-server`
built at -j2. The first build exposed one const-span template deduction error in
the new mixed reversal helper; it was fixed only after the process terminated.
The successful build reported two test-local shadow warnings. After the complete
suite passed, those names were corrected, the targets rebuilt without warnings
or errors, and all 31 native mutation tests reran successfully. Production sources
were unchanged by that warning cleanup. Builds and tests never overlapped and
sources were frozen while either ran. Independent read-only review found no
blocker in selection bounds, grant-first admission, ownership or publication.

**Linux CPU/headless evidence:** 198 distinct checks pass in sequential cohorts
of at most 25 cases/process, with external 60-second limits. This includes 16 new
cases and strengthened existing maximum-size tests:

| Cohort | Passing cases |
|---|---:|
| Profile text declarations/bindings | 12 |
| Mixed assignments and sparse reversal | 20 |
| Primitive assignments, versions and reversal | 28 |
| Native primitive preparation/publication | 31 |
| Propset snapshots and assignment declarations | 46 |
| Native grouped text/mixed fields | 22 |
| Strings, prepared TextRefs and authored reads | 25 |
| Propset subscription/registration regressions | 14 |

The maximum mixed batch reverses and reapplies all 16,384 primitive slots plus
128 text selectors through one publication. A separate native case selects
16,384 scattered even elements in sixteen 2,048-element arrays and checks every
gap. Fragmented 512-slot inverses use individual grants, retain a later foreign
gap edit and its counter, and never obtain permission for enclosing gaps. Typed
integer/float/boolean repacking, signed zero, nonfinite unselected gaps, locale
presence and unsigned StrRefs survive reversal. Old guards reject changed-away-
and-back values. Malformed indices/effects, duplicates, ungranted selections,
late value/version conflicts, invalid full handles, original-layout changes,
unsupported dynamic selections, saturation and wrong receivers preserve native
state, counters, effects and prior ready tokens. Empty/no-op/move/discard behavior
and the previous dense contracts remain covered.

**Measured storage, not latency:** GTest properties record 65,536 index payload
bytes for the maximum selected batch, `sizeof(PreparedPropsetFields)==8312`,
`sizeof(PreparedPropsetAssignments)==8600`, and
`sizeof(PreparedObjectAssignments)==9648` on this Linux build. The previous native
and mixed token sizes were 6240 and 7576 bytes; each grows by 2072 bytes for the
128 destination index spans/stride and owned-vector header. Dense requests own
no index payload. Primitive effect/version rows remain 48/32 bytes; text selector
versions remain 24 bytes. These are layout/payload measurements, excluding allocator
metadata and other staging. No latency or throughput result is claimed.

**Audit and artifacts:** the 129-command ledger, profile dependency boundary,
changed-C++ formatting and whitespace checks pass. All 70 saved fixture hashes
and the complete retained-history suffix match their baselines. Evidence is in
`tmp/server-client-verification/sparse-assignments-*`, including build logs, exact
test selections/results/XML, the pre-warning-fix test-binary hash, final checks
and saved verification manifest. The immutable history SHA-256 remains
`f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`.
The ledger checks command registration, not complete direct-write semantics.

**Final self-check / remaining work:** framing, observed data, costs, batch limits,
error behavior, borrow lifetime and simplification are recorded above and checked.
This closes the sparse atomic inverse representation/application prerequisite;
it does not enable client writes or prove personal history, durable acceptance,
replay or autosave. Next compose bounded per-stream history records and active
slot guards with this same preparation/publication boundary; retain all-writer
participation, host grants/lifetimes, explicit UI write linkage and compact durable
recovery/checkpoint gates. Allocation-failure injection, end-to-end timing and
GUI/GPU/Windows acceptance remain unverified. Installed applications and ordinary
project storage behavior are unchanged; no project/NWN_HOME files were written.

<a id="legacy-personal-mixed-history--contract-2026-11-11"></a>

## Personal mixed history — contract, 2026-11-11

**Tier 2 / framing:** build the bounded in-memory personal compensation machine
on the verified sparse mixed assignment path. Accepted operations retain their
exact effects; undo/redo names those server-owned records and reuses current
native permission/value/version admission. The client retains its existing per-tab
UI stacks. This gate must compose history and native publication atomically; an
isolated effects container is insufficient. Durable request admission, operation
logging, restart mapping and live controls remain subsequent required gates.

**Patterns & Conventions Found / inputs:** `workspace.cpp:376–459` owns per-tab
undo/redo stacks and clears only the edited tab's redo branch. The plan already
requires bounded server inverse records, not a server UI cursor.
`PreparedObjectAssignments::effects()` supplies owned validated sparse effects;
`publish_object_assignments` checks every native/counter receiver before stores
and then moves those effects without allocation. `reverse_object_assignments`
reconstructs one mixed inverse without current-value capture. `WorkspaceStore`
still couples opaque history to changed full files; do not reuse it for compact
history publication. Reuse existing epoch, full-handle, exact grant, contextual
error and prepared-token conventions. No new core-engine dependency on history.

ASSUMPTION: ordinary history entries affect a few slots; there is no live authoring
traffic distribution yet — affects metadata/retention design, not correctness.
Actual bounds remain 16,384 primitive effects, 128 text selectors and 16 owners
per operation. Integer/boolean values, bit-exact finite floats, text presence and
unsigned StrRefs all occur in the current fixtures. Schemas/slot identities are
stable per epoch; active guards, retained records and streams change on accepted
operations or explicit lifecycle expiry.

**Architecture Decision / Component Design:** add `server/object_history.hpp/.cpp`.
One `ObjectHistory` belongs to one world/schema/runtime epoch and one kernel owner
thread. It owns at most 256 registered streams; each owns at most 128 retained
entries in original-creation order. Each entry contains original operation ID,
latest accepted transition ID, applied/undone phase, exact latest effects,
separate active version arrays, cached sorted row-index arrays and at most sixteen
unique sorted full owner handles. Effects never have their historical versions
rewritten. Entries/streams are flat vectors; effect payloads remain in their
existing contiguous typed partitions. Readers borrow const rows only until the
next history mutation; asynchronous consumers must own any retained output.

Use existing positive signed-64 stream/request sequences, with zero allowed only
for the initial accepted floor. A history operation sequence must be strictly
greater than its registered stream watermark; gaps are legal because rejected
requests belong to outer receipt admission. This watermark is neither durable
idempotency nor authentication. The host authenticates/admit streams and handles
exact duplicate outcomes before calling these APIs.

**Lifecycle batch contracts:** binding is a true singleton epoch replacement;
same-world replacement needs a greater schema generation, including Runtime
replacement. Explicit registration takes <=256 unique trusted
`{stream, accepted_floor}` rows and rejects already-registered IDs. No edit may
implicitly register a stream or reset a watermark. The host obtains the floor
from its accepted/terminal receipt authority. Batched retirement removes streams
only after the host revokes their attachment; later registration must restore
the trusted floor, never infer zero from missing history. This permits bounded
lease turnover without an unbounded tombstone set. Registration/retirement and
owner expiry preflight all input/allocation, then publish atomically.

Batched owner expiry takes <=100,000 full handles from trusted graph lifecycle
and removes every affected record, reporting original operation references.
Match full handles, not recycled IDs. Keep stream watermarks when records expire.
Cached owner lists avoid scanning cold text/value payloads. Permission revocation
or tab closure alone does not reset guards; current grants still decide whether
a retained compensation can execute. Epoch replacement expires all live history;
no cross-incarnation handle rebinding is implied.

**Edit/compensation contract:** the request identity supplies the trusted stream
and new sequence. New edits take the existing `ObjectAssignmentBatch` plus <=128
explicit abandoned redo references. Validate references as same-stream, unique,
past IDs; retained references must be undone. Already-expired past references are
harmless. A changed new edit retires exactly that supplied branch, then appends
one applied entry with original/latest IDs equal to the request sequence.
Successful no-ops advance the watermark/mutation serial but create no entry,
discard no redo, evict nothing and report changed=false. Failures change neither.

A compensation selects original operation, expected latest transition and
expected current phase (applied for undo, undone for redo). Foreign streams,
missing/expired records, stale transition/phase, epoch mismatches and bad IDs
reject before native work. Reverse the latest retained effects, replace the
inverse request's guards from the entry's active arrays using the cached slot
ordering, and pass it through normal mixed assignment preparation with current
host grants. On success replace that record's latest effects with the actual
accepted transition, set its active guards to new after-versions and toggle phase.
Never accept an arbitrary client inverse or capture fresh guards to make undo fit.

**Consecutive compensation:** for every other retained entry in the same stream,
merge its cached sorted slot indices with the selected transition's slots. Rebase
only if full slot/selector matches, the other's active guard equals the selected
transition's recorded before-version, and its latest after-value equals the
restored value (bit-exact float, text presence included). Patch that guard to the
new compensation's accepted after-version. Do not alter another stream, historical
version evidence, latest transition ID or phase of those other entries. This
supports A/v1->B/v2->C/v3, undo to B/v4 then A/v5, and redo to B/v6 then C/v7.
A remote change-away-and-back between the original edits breaks the version match
and must leave the older compensation conflicting.

**Prepared publication:** `PreparedObjectHistory` owns one existing mixed native
token, a staged entry, guard patches indexed into existing records, expiry indices
and an owned receipt. Build all metadata and allocations before publication.
Expose `effects()` for later durable serialization. Check exact history receiver,
epoch, mutation serial, sizes and capacities before calling
`publish_object_assignments(..., staged_entry.effects)`. Its noexcept move
transfers effects directly into history: no second full effects copy. Afterwards
only precomputed guard stores, noexcept entry replacement/compaction/append,
watermark/accounting updates and receipt moves may run. Apply guard patches before
compaction. Prepared moves/discard are inert; failure preserves prior ready output.
All preparation/publication shares the existing exclusive synchronous owner-thread
interval: no intervening writers, scripts, GC, service/table/binding/grant changes
or independent preparation. Same-output replacement remains allowed.

**Retention / cost / platform:** Linux CPU owner thread, existing separate native
pool allocations and bounded memory are the platform. Reuse proposed initial
policies: 128 records and 32 MiB accounted owned storage per stream, 512 MiB total.
Charge actual vector/string capacities, including guards/order/owner payloads and
reserved entry/stream headers. Binding reserves 256 stream headers; registration
reserves 128 entry headers for that stream. This pays
`256*sizeof(Stream)` plus `128*sizeof(Entry)` per registered stream, but eliminates
live header reallocations and quota surprises during failed token replacement.
No index payload exists for an empty history. Primitive guard/order payload is
12 bytes per retained slot (192 KiB at 16,384), excluding capacities/headers.

Retire explicit redo refs first, then evict oldest entries from that same stream
until its count/byte policy fits; a compensation's selected record is protected
and keeps its original age. Reject a candidate that cannot fit or still exceeds
the global cap; do not evict other streams to make room. Return every removed
reference in the receipt. Pending files/outcomes/snapshots have separate owners
and are not eviction candidates or borrowers of history payloads. Per-edit work
visits at most 128 metadata rows and merge-scans their retained slots; it does not
clone the 512 MiB table or perform selected-slots x retained-slots nested searches.
Owner expiry is a cold bounded metadata pass. Stage patch storage before native
publication. Factor the actual retention decision into a pure bounded transform:
existing payload-byte rows, explicit discard/replacement indices, candidate bytes,
reserved headers and other-stream bytes -> sorted expiry indices and final counts/
bytes under the fixed policies. Production admission uses this same transform;
synthetic byte totals exercise the global boundary and overflow without allocating
512 MiB. This proves accounting decisions, not physical memory-pressure behavior.
No latency claim; record sizes/accounted bytes and verify correctness. Physical
memory-pressure and end-to-end durable latency remain separate checks.

**Simplification / Implementation Map:** questions 1/2/3/8 remove a second UI
cursor, history-specific mutation codecs, whole-table copies, per-slot hash maps,
native callbacks, inferred branch ownership and UUID decisions. Runtime native
borrows stay inside the existing prepared token because resolving discontiguous
pool storage after durable acceptance would be fallible. History hot updates use
indices. Add one production module, one focused test file, wire existing CMake
and profile boundary lists, and update this plan. No storage schema/transport/UI
change or production profile write opt-in. All-writer version/quota participation
remains mandatory before enabling live authoring.

**Build Sequence / Define done:** director owns contract/integration/review;
production and test agents own separate files. Review lifecycle, accounting,
rebase rules and post-store operations, freeze sources, build test/server at -j2,
then sequential CPU/headless cohorts <=25 tests/process with 60-second external
limits. Prove consecutive undo/redo, two streams with disjoint and overlapping
slots, remote ABA including between same-stream edits, multi-slot partial overlap,
signed zero/locales/StrRefs, maximum sparse compensation, no-op and branch rules,
expiry/reused handles/epoch replacement, explicit sequence-floor registration,
count/byte eviction, global rejection accounting, stale phase/transition/grants,
late failures and token moves/wrong receivers/prior-ready preservation. Check
fixture/history hashes, ledger, profile boundary, format and whitespace; save
final evidence before checkpoint. No GUI/GPU/offscreen/install/project writes.
Any partial history/native publication, silently refreshed remote guard or lost
unrelated edit disproves the design. Durability/receipt replay and live-client
acceptance remain explicitly unproven by this in-memory gate.

<a id="legacy-personal-mixed-history--verification-2026-11-11"></a>

## Personal mixed history — verification, 2026-11-11

**Implemented:** `server/object_history.hpp/.cpp` composes the existing mixed
native preparation/publication with bounded per-stream records. New edits retain
their actual sparse effects; undo/redo selects server-owned operation/transition
references and passes the inverse through current schema, grant, value and slot
version admission. Consecutive personal compensations rebase only matching active
guards in the same stream; historical versions and other streams are unchanged.
No production profile fields, client routes or storage schema were enabled.

All metadata, guard patches, eviction decisions and receipt storage are prepared
before any native store. Accepted effects move directly into the retained entry;
publication performs only prepared indexed writes, compaction and nonthrowing
moves after native acceptance. Registration restores explicit trusted sequence
floors; retirement, full-handle owner expiry and epoch replacement report retired
references. No-op requests advance admission watermarks without creating history
or removing redo branches. Limits account actual retained vector/string capacities
and reserved headers; global pressure never evicts another stream's records.

**Build and review:** the test and server targets built at -j2. The initial build
reported potential-null-dereference warnings in test stream lookups. Explicit
assertions and retained local pointers corrected those tests while no process was
running; the rebuild completed without warnings or errors. All tests below ran
against that final binary. Production and independent read-only review found no
blocker in lifecycle, slot ordering, guard rebasing, accounting or the post-store
publication path. Builds/tests did not overlap; sources were frozen while either
ran.

**Linux CPU/headless evidence:** 220 distinct cases pass in sequential cohorts
of at most 25 cases/process, each with an external 60-second limit:

| Cohort | Passing cases |
|---|---:|
| Personal mixed history and fixed retention policy | 22 |
| Profile text declarations/bindings | 12 |
| Mixed assignments and sparse reversal | 20 |
| Primitive assignments, versions and reversal | 28 |
| Native primitive preparation/publication | 31 |
| Propset snapshots and assignment declarations | 46 |
| Native grouped text/mixed fields | 22 |
| Strings, prepared TextRefs and authored reads | 25 |
| Propset subscription/registration regressions | 14 |

The new cases cover consecutive undo/undo/redo/redo, two streams editing disjoint
slots, same-slot conflicts, remote change-away-and-back both after and between
personal edits, and partially overlapping batches. Mixed signed zero, locale
presence and unsigned StrRefs survive compensation; deliberately unsorted effect
partitions prove that rebasing follows slot identity rather than row position.
The maximum primitive history carries 16,384 slots; an 8,192-slot sparse inverse
preserves later foreign edits in every gap. Current-grant failures, late mixed
conflicts, stale phase/transition, bad sequence/discard references, wrong receivers
and failed replacement preserve history, native state, counters and prior ready
tokens. Full-handle expiry, trusted sequence-floor restoration, epoch replacement,
table/token moves and no-op/branch behavior pass.

Count retention evicts the oldest entries only from the requesting stream. The
direct-localized-text fixture crosses the real 32 MiB stream budget without growing
the TextRef catalogue. The production retention transform also rejects synthetic
512 MiB global-boundary/overflow cases and protects selected replacement entries.
Those synthetic totals verify accounting, not physical 512 MiB memory pressure.

**Measured storage, not latency:** GTest properties on this Linux build record
48-byte stream headers, 432-byte entry headers and a 10,296-byte prepared history
token. Registering all 256 empty streams accounts 14,168,064 bytes of reserved
headers. The maximum primitive entry accounts 1,114,240 payload bytes. The text
retention fixture's largest entry accounts 1,052,480 bytes; after compensation it
retains 31 entries and 32,682,176 stream bytes. These values exclude allocator
metadata and temporary preparation buffers. No latency/throughput claim is made.

**Audit and artifacts:** the 129-command ledger, profile dependency boundary,
changed-C++ formatting and whitespace checks pass. All 70 saved fixture hashes
and the complete retained-history suffix match their baselines. Evidence is in
`tmp/server-client-verification/object-history-*`: both build logs, exact test
selections/results/XML, checks, fixture baselines and the final verification
manifest. The immutable history SHA-256 remains
`f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`.
The ledger checks command registration, not complete direct-write semantics.

**Final self-check / remaining work:** the framing, observed inputs/assumptions,
batch limits, costs, error behavior, lifetime and simplification contracts above
are implemented and checked. This closes the bounded in-memory personal history
prerequisite. It does not prove durable acceptance, restart recovery, autosave,
authentication or live-client undo. The next foundation gates must establish
restart-stable target/schema mapping, compact durable receipts/operations and
coalesced JSON checkpoints, alongside version/quota participation by every enabled
writer. Host permission/lifetime integration, explicit UI write linkage and full
command/direct-write migration remain required. Allocation-failure injection,
physical global memory pressure, end-to-end timing and GUI/GPU/Windows acceptance
remain unverified. Installed applications remain at `2730ba0cf`; no user project
or NWN_HOME files were written.

<a id="legacy-persistent-targets-and-clean-shutdown--user-decision-2026-11-11"></a>

## Persistent targets and clean shutdown — user decision, 2026-11-11

The user now selects the existing UUID field for authored objects inside areas,
and file paths for document identity. This supersedes earlier deferral of that
specific decision. Full server `ObjectHandle` remains live/gameplay identity;
there is no new live entity-ID allocator. A durable root target is its trusted
project-relative document path; an inline area descendant is `(path, UUID)`.
Nested inventory, equipment and Store items are descendants in that same authored
document. UUID uniqueness is required within the document, independent of object
type; identical UUIDs in distinct documents do not alias. Persistent moves/renames,
copy/replace identity policy and cross-incarnation personal-history continuity
still need their later lifecycle contracts.

Normal shutdown stops edit admission, completes accepted operations, captures and
flushes every dirty document, verifies the files-written barrier, then releases
native objects/services and exits. A failed drain retains recovery records and
reports failure. Successful clean shutdown leaves no uncheckpointed edits. Crash
or power-loss recovery must still restore acknowledged edits from the durable
journal; shutdown is not a substitute for durable acceptance.

**Storage design findings:** extend the existing WorkspaceStore rather than add
another database/lock. Its current `commits` rows are evictable personal history
and can be deleted with stream expiry; they cannot own the recovery journal.
Future recovery operations remain until their complete file checkpoint is durable,
independently of undo/receipt retention. A staged checkpoint has a frozen commit
cut C; completion advances files-written only to C and preserves later operations
and dirty generations. Healthy dirty state must not reuse the current transport's
pending/recovery fence. Startup finishes staged file publication, then loads and
replays the remaining tail before editing readiness. Shutdown checkpoint capture
must precede the existing `main.cpp` catalog/kernel destruction.

SQLite currently uses DELETE journaling with EXTRA synchronization, not WAL.
Changing to WAL requires extending the current version-1 test VFS with shared-memory
and WAL/checkpoint fault coverage; do not claim the existing crash sweeps prove a
new journal mode. Compact operation records do not by themselves require changing
SQLite's journal mode. Retain explicit SQL uncertainty fencing and duplicate
outcome lookup before interpreting stale live handles. Native replay/schema
compatibility, backlog limits, frozen checkpoints and their fault acceptance
remain required before replacing the verified full-file store behavior.

<a id="legacy-area-identity-bootstrap--tier-2-contract-2026-11-11"></a>

## Area identity bootstrap — Tier 2 contract, 2026-11-11

**Frame / Patterns & Conventions Found:** compact recovery needs stable targets
before any accepted operation refers to them. `ObjectBase.hpp:42` already stores
UUIDs; `component_propset_json.cpp:54–100` preserves nonnil supplied IDs without
assigning or enforcing uniqueness. `workspace_graphs.cpp:120,433` traverses all
nine area collections and recursive inventory/equipment/Store ownership, while
its snapshot walker at :189,250 checks the frozen JSON topology. Area root UUID
roundtrip is absent from compatibility serialization; path identity avoids a core
serializer change. Blueprint dependency loaders clear copied UUIDs and graph rows
mark reference provenance; those materializations are not authored descendants.
`workspace_files.hpp` and `WorkspaceStore` supply checked paths, content digests,
complete replacement durability and retry outcomes. No new storage engine, codec,
core network dependency, editor UI or native graph clone is needed.

**Inputs / real data:** clean, pinned native Area graphs plus exact source CAF JSON,
trusted catalog document IDs and actual project-relative paths (not browser logical
hierarchy paths). Existing recorded Awakening data has 609 areas, largest 4,291,754
bytes, and very few UUIDs. Inspection of the current `pl_agents_002.caf.json` found
39,753 bytes, fourteen object sections and no UUIDs; this is an observation, not a
promise about every project. Schemas/source snapshots are stable during the cold
initialization interval; UUID values change only on explicit initialization or
later separately admitted lifecycle operations. The common initialized case has
no UUID generation or replacement file. ASSUMPTION: the host invokes preparation
against the clean pre-edit document generation — affects eligibility; topology
matching alone does not prove arbitrary native property/source fidelity.

**Architecture Decision / batch transform:** add `workspace_identities.hpp/.cpp`.
Input <=16 Area/instance sources, <=16 MiB/source and <=64 MiB aggregate, using
existing ownership limits of 100,000 total nodes/depth 64. Reject unsupported roots,
blueprint/reference graphs, repeated roots/documents/path keys, invalid relative
paths, malformed/deep/oversized JSON and source/native identity mismatch. Collect
native graphs once and parse each source once with depth <=256 and at most
1,048,576 parser events across the batch, reusing existing area complexity limits.
Aggregate work rejects with a source/count diagnostic before retaining sixteen
independent maximum-size DOMs. Preserve nonnil UUIDs and their source spelling. Reject duplicate binary UUIDs
within each document, including differently spelled duplicates. Missing or nil
UUIDs on inline descendants require initialization; root UUID data is preserved
but never generated or used as target identity.

Generate candidates with the existing vendored UUID v4 generator and a local
`std::random_device`, independent of gameplay RNG. Generation errors/collisions
reject before publication; no unbounded retry loop. Stage every expected/proposed
native UUID and final lookup row. Reuse the existing snapshot ownership traversal
to validate and patch only missing `object.uuid` fields in a private parsed DOM.
Temporary graph coordinates correlate these exact bytes; they are never durable
identities or guessed restart locators. Preserve all other JSON values. Serialize
only changed documents, enforce 16 MiB/file and 64 MiB/batch again after growth,
and produce existing `WorkspaceChange` rows with source digest and complete new
bytes. No filesystem IO, native UUID assignment or permission grant occurs here.

**Ownership / publication:** one prepared token owns replacement bytes, document
paths, UUID/handle bindings, lookup indices and staged UUID writes. Caller source
strings/DOMs may die after prepare. Failure preserves native UUIDs and previous
ready output. Publication checks manager/world/service identity, full live handles,
expected UUIDs and output capacity before the first store, then only assigns UUIDs
and moves owned tables without allocation/failure. Borrowed native destinations
are justified by the existing exclusive owner-thread preparation/publication
interval: no intervening edits, graph/lifetime changes, source/checkpoint changes,
service replacement, GC or event-loop work. Discard/moves do not dereference them.
Only native pointer borrows span this synchronous interval; retained lookup data
uses full handles and sorted integer indices.

The host sequence is prepare -> durably accept the ID-bearing replacement ->
publish native IDs/bindings -> drain pending files -> admit compact edits. Reuse
the pending-file store for this one-time initialization; do not reinterpret its
effects-only no-op path as a journal. An already initialized source has no changes
and needs no fake durable edit. A failure after durable acceptance fences/reloads
and reconciles the outcome, never regenerates IDs or returns rejection for an
accepted replacement. Host-owned bootstrap receipt-stream admission is a required
integration detail, independent of user undo history; this module creates neither
streams nor application routes. A fixture can exercise the sequence with an
explicit trusted test stream before that production integration is enabled.

**Lookup contract:** retain one document table beside its loaded native owner,
with owned path, world/service epoch, root handle, UUID-sorted descendant rows and
handle-sorted row indices. Path plus nil UUID selects the root; nonnil UUID selects
one descendant. Batched forward/reverse lookups validate epoch and exact live
handles/current UUIDs, reject unknown/stale targets, and publish aligned output
atomically. Tables must remain unmodified between admission and lifecycle
replacement. Lookup provides identity, not role/field access or subscription pins.
Rebuild after structural/lifetime changes; never repair a stale target by index,
name, tag or ResRef. Cross-restart tests load new graphs and bind their preserved
UUIDs; no old native handle or personal history is revived.

**Cost / simplification:** Linux CPU cold path, bounded memory and independent
native pools are the platform. Work is O(source bytes + nodes log nodes), plus
serialization of changed sources. Parsed DOM, encoded postimages and identity
rows dominate temporary memory; report actual row/token sizes without claiming
RSS or latency. The initialized case avoids generation/encoding. Questions 1/2/3/8
remove native cloning/temporary mutation, root UUID migration, a second JSON
ownership walker, whole-project stamping, per-edit full-file initialization and
another global live registry. Do not silently add UUIDs to browsing caches or user
projects. Root/path lookup is one document table with batch requests, not a second
singular mutation implementation.

**Implementation Map / Build Sequence / done:** production agent owns the new
module and the small graph-walker extension; independent test agent owns the new
focused test file. Director owns plan, CMake/boundary wiring, review and execution.
Tests must cover mixed existing/nil IDs through all area collections and nested
items; same-document duplicates/cross-document reuse; malformed UUIDs/paths/source
layouts/budgets; only UUID changes in JSON; source lifetime; stale handles/UUIDs/
services, moves/discard/prior-ready output; unchanged-source fast path; root lookup;
reload with different handles and reordered collections; and real temporary-store
acceptance followed by restart before native publication. Compare ordinary JSON
save/reload identity fidelity, without asserting that this proves replay of all
field types. No UUIDs assigned outside fixtures; no production import/copy policy
changes. Build -j2 and run sequential CPU/headless cohorts <=25/process with
external 60-second limits; preserve fixture/history hashes and audit/profile
boundaries, format and whitespace. No GUI/GPU/offscreen/install/NWN_HOME writes.
Any changed non-UUID source value, unresolved recovered target, partial native
UUID publication or preview identity assignment fails this gate. Compact journal,
exact replay, authoring grants/controls and lifecycle families remain open.

<a id="legacy-area-identity-bootstrap--verification-2026-11-11"></a>

## Area identity bootstrap — verification, 2026-11-11

**Result:** `workspace_identities.hpp/.cpp` implements the bounded preparation,
publication and bidirectional target batches from the contract above. The shared
snapshot walker now supports private mutable DOM borrows without duplicating its
ownership schema. Document roots use paths; inline Area descendants use path plus
UUID. `ObjectHandle` remains the live identity. Existing IDs and non-UUID JSON
values are preserved. Missing IDs are generated in staging and exposed as complete
`WorkspaceChange` replacements, with native publication separated from durable
acceptance. No production route invokes this initialization yet.

**Build and checks:** `rollnw_workspace_targets_test`, `rollnw_workspace_test` and
`rollnw-server` built with `-j2`. The initial test compile exposed five ambiguous
`detail::` qualifications; qualifying `nw::server::detail::` fixed them, and the
rebuild passed without warnings. Sequential headless runs passed **142 distinct
cases**, with external 60-second limits and no more than 25 cases per process:
17 identity, 24 ownership graph, 21 area loading, 30 blueprint, 22 personal history,
20 mixed assignment and 8 storage cases. No case failed or skipped. The optional
real-CAF corpus test was excluded; no GUI, GPU, offscreen or Windows run occurred.

The identity cases cover all nine area collections and nested inventory/equipment/
Store ownership, missing/nil/existing IDs, duplicate binary UUID spellings,
cross-document UUID reuse, malformed topology and identity, source and output byte
bounds, aggregate parse work, output preservation, source lifetime, moves, stale
handles/services/UUIDs, duplicate joined tables and shared descendant ambiguity.
Reloading reordered arrays resolves the preserved UUIDs to new live handles. A
separate profile preserves its own Item charge field and UUID without NWN propsets.

The temporary-store recovery case durably accepts ID-bearing CAF bytes, discards
the prepared native publication, closes the store and restarts kernel services.
Reopening the store recovers the exact accepted bytes and receipt. Reload under a
new world with different handles resolves the root and **18 descendants**; preparing
the recovered source produces no replacement. This is a simulated acceptance
boundary using a real temporary WorkspaceStore, not a process-kill/power-loss sweep
and not compact-operation replay or production shutdown integration.

**Measured representation costs:** this Linux build reports 24 bytes per UUID/
handle row plus a 4-byte sorted lookup index, a 104-byte document table header and
a 96-byte prepared token, excluding owned allocations and allocator overhead. The
19-node fixture's compact 20,197-byte source becomes a 116,351-byte indented
replacement during initialization; formatting is therefore a material one-time
byte cost, and bounded encoding rejects oversized output before exposing it.
Initialized documents retain their bytes without re-encoding or UUID generation.
Preparation sorts per-document UUID/handle rows; lookups validate at most 64
document tables and search their cached sorted indices for at most 128 targets.
No latency, throughput or peak-memory performance result is claimed.

**Reproducible evidence:** `tmp/server-client-verification/workspace-identities-*`
contains the bounded runner, per-batch names/status/logs/XML, build logs and final
hash manifest. Final checks cover the 129-command registration ledger, profile
boundary, changed-source formatting and diff whitespace. All 71 fixture hashes,
including the read-only Awakening area sample, must remain unchanged. The retained
requirements suffix including its marker remains byte-identical to `04f0ccdee`,
SHA-256 `f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`.
The registration audit alone does not prove every direct UI/script mutation route.

**Self-check / next gate:** batch contracts, ownership, value bounds, native-borrow
justification, common initialized path and simplification decisions are stated
above; the implementation and tests preserve atomic output and native publication.
Allocation-failure injection remains unverified. User projects, installed apps and
NWN_HOME are untouched; tests create their own temporary data. This gate supplies
identity only. Production host bootstrap receipts, compatible durable field/schema
binding, compact journal retention/replay, frozen file checkpoints, clean shutdown
ordering, all-writer participation and client authoring remain required. A failed
post-acceptance publication must still fence/recover rather than regenerate IDs.

<a id="legacy-compact-recovery-journal-and-frozen-checkpoints--tier-2-contract-2026-11-11"></a>

## Compact recovery journal and frozen checkpoints — Tier 2 contract, 2026-11-11

**Frame / Patterns & Conventions Found:** `workspace_store.cpp:135–174` checks
SQLite identity before recovering a foreign journal; :341–350 requires exactly
one pending replacement and :397 advances files-written to the current head.
Stream expiry at :550–553 deletes personal history. Reuse the existing store,
owner lock, transactions, receipts, path validation and atomic file publication;
recovery records need independent retention and a frozen checkpoint cut. Existing
`commit_changes` events-only calls are no-ops, not compact autosave. The first
compact gate changes storage only; typed replay and production authoring remain
separate required integration work. Plan B is the verified full-file path until
all compact acceptance/replay/checkpoint gates pass.

**Data / platform / cost:** Linux owner-thread CPU and local disk with synchronous
SQLite DELETE/EXTRA durability; Windows runtime checks remain unverified. Inputs
are trusted prepared operation bytes, request identities and up to 16 touched
project-relative paths with their durable baseline hashes and conservative complete
checkpoint-size bounds after the operation. Existing mixed edits
permit 1 MiB primitive effects and 1 MiB text per side; allow 4 MiB per opaque
operation, 64 MiB and 4096 records in the outstanding journal. These are initial
capacity policies, not observed workload distributions. ASSUMPTION: repeated small
field edits to already loaded areas are the common authoring case — affects
checkpoint cadence, which is not selected here. Baseline hashes remain stable
until checkpoint; commit/dirty sequences change per accepted edit. Storage does
not parse profiles or copy source files during compact acceptance. Cost is
proportional to operation bytes and touched paths, plus bounded receipt/history/
journal metadata scans and synchronous SQLite IO; checkpoint pays
whole-file serialization outside storage, then hashing and file IO. Latency and
throughput remain unmeasured. Do not claim sub-millisecond durable acceptance.

**Architecture Decision / Component Design:** extend `workspace_store.hpp/.cpp`
to explicit schema v3 in the same database. Keep recovery records and their exact
path membership independent of streams, outcomes and evictable undo history.
Retain at most 16 dirty documents within the existing 16-file/64 MiB checkpoint
capacity. Each touched document supplies a mandatory trusted `checkpoint_bytes`
upper bound on its complete serialized post-edit image, in 1..16 MiB. Sum the
resulting reservations across all dirty documents and require <=64 MiB before
acceptance. First touch checks source file size against its reservation without
reading source bytes. Persist the latest bound beside the dirty baseline; staging
must also enforce it. The future typed authority must calculate a conservative
bound before durable acceptance, including growth; an underestimated accepted bound
is an invariant failure requiring recovery, never permission to discard edits.
A seventeenth dirty document or full reservation/record/byte budget causes admission
backpressure without consuming the request sequence. This removes partial global
checkpoint machinery: every checkpoint contains all dirty documents at cut C.
No WAL change, worker scheduler, second database, callback replay or native graph
ownership belongs in this gate.

Add owned `WorkspaceOperationDocument` (path/base digest/checkpoint byte bound),
`WorkspaceOperationCommit` (request/documents/operation bytes/optional existing
history/rejection), `WorkspaceRecoveryRecord` (commit/bytes/paths), and
`WorkspaceDirtyDocument` (path/base digest/first and last outstanding sequence/
checkpoint byte bound).
`commit_operations` accepts up to eight requests through the existing per-request
transaction and partial-batch outcome convention. Duplicate lookup precedes
admission fencing. Semantic rejection/no-op has a durable receipt without a
journal record; malformed operation/document pairs reject. SQL uncertainty leaves
an unknown outcome and fences the store. Journal retention never depends on a
stream remaining alive. Existing replacement commits cannot bypass a compact tail.

Inputs are borrowed only through the call and SQLite owns accepted bytes; readers
return owned rows atomically. `read_recovery_records(after, count, output, error)`
returns an ordered page of up to 16 records/8 MiB of operation bytes plus bounded
path/vector metadata, with count in 1..16; a single
record always fits. `read_dirty_documents` returns at most 16 rows. These reads
address one ordered workspace log/checkpoint, so their request cursor is a true
singleton; returned data and all edit/file transforms remain batches. No native
pointers, live handles or runtime IDs enter storage. The authority must validate
operation meaning before calling this API; opaque synthetic records in storage
tests do not establish native replay correctness.

**Frozen checkpoint contract:** `stage_checkpoint(C, changes, error)` requires
C equal to the current head, exact all-dirty path coverage, each retained baseline
hash and checkpoint-size reservation, and existing complete-file byte bounds. It durably stores the complete
postimages before any file publication. Later compact commits may be accepted
while this healthy checkpoint is pending. `drain_pending_files` publishes the
frozen images, then advances files-written to C, deletes recovery records through
C, and preserves every later record. Documents with later edits retain their later
first/last sequences and receive the checkpoint image's new baseline hash;
documents first touched after C keep their baseline. No pending checkpoint may be
replaced or supplemented piecemeal. File/SQL failure preserves recovery data and
fences admission. Clean shutdown later stops admission, captures all dirty native
graphs before destroying services, stages the head and drains it completely.

**Startup / migration:** ordinary `open` and `open_if_present` refuse an unreplayed
tail after finishing staged files; stale browsing must not advertise readiness.
Explicit `open_for_recovery` retains ownership and exposes outcomes/journal behind
an in-memory recovery fence. `complete_recovery(expected_head)` is a trusted host
barrier after exact native replay; stale head cannot clear it. New healthy-session
compact commits do not set this startup fence. Existing transport sees the fence,
but no production caller uses the new journal route yet. Reopening validates
retained baseline bytes before replay to reject external source changes.

Recognize only this application's v2/v3 headers before SQLite access. Validate v2
with its original invariants and finish its accepted pending replacement first.
Then atomically create recovery tables and replace the now-empty pending metadata
with explicit replacement/checkpoint kind and nullable checkpoint receipt fields,
advancing `user_version` to 3. Preserve token, streams, outcomes, history and
counters. Interrupted migration leaves v2 or v3; unknown/foreign databases are
never reset. Keep the existing DELETE/EXTRA fault harness and prove the new SQL
transactions rather than inheriting old crash-sweep claims.

**Implementation Map / Build Sequence:** production agent owns only
`workspace_store.hpp/.cpp`; test agent owns `tests/server_workspace_store.cpp` and
reuses its temporary fixture, SQLite VFS and OS publication fault harness. Director
owns this plan, independent review, bounded test runner, checkpoints and one
headless real-host startup refusal test in `tests/server_workspace_transport.cpp`.
That test must prove an unreplayed journal prevents a readiness file while keeping
the accepted record and source bytes intact. First
implement schema/API/migration, then tests, then freeze sources for root-only
`-j2` builds and sequential headless processes of at most 25 cases with external
60-second limits. Preserve fixture hashes and the immutable retained plan suffix;
run audit, profile boundary, formatting and whitespace checks. No GUI/GPU/offscreen,
installation, user-project or NWN_HOME writes.

**Simplification / done:** questions 1/2/3/7/8 remove per-edit whole-file replacement,
repeated baseline hashing in the healthy edit path, dependency on undo retention,
a second store, and partial global checkpoint scheduling. Success requires exact
multiple-commit receipts with unchanged authored files, independently retained
journal after expiry/eviction, bounded backpressure, atomic reader failure, all-dirty
checkpoint validation, stage C then append C+1 and preserve that tail after drain,
ordinary-open recovery refusal, explicit recovery completion, correct baseline
updates, recognized v2 migration and corruption rejection. Extend process/IO fault
sweeps for append, checkpoint staging/completion and migration; any accepted record
lost, stale file barrier advanced, receipt replayed twice, or external file silently
overwritten fails the gate. Physical power-loss/Windows and runtime replay remain
unverified until their own evidence exists.

**Required stable-field replay design (research retained):** persist selected
accepted effects, deduplicated stable target/field descriptions and the selected
profile root. Reuse `WorkspaceObjectTarget` and `PropsetSchemaField` names,
primitive/shape/extent, owner restriction and alias/newtype chain. Text descriptions
must include the actual TextRef schema/field destination, not only a declaration
alias; retargeting an alias must not redirect old edits. Reject transient propsets
for durable assignments: `component_propset_json.cpp:456,496,521` omits them from
file checkpoints. Current live assignment eligibility alone does not prove this.
Do not persist native handles, TypeIDs, offsets or negotiated field positions.
Rebind after startup to current declarations and reconstruct expected=recorded
before, desired=recorded after with fresh recovery-version guards. Never substitute
current values for recorded expectations or treat matching after-values as proof
of replay. Missing targets, changed destinations/types/extents/eligibility and
before-value mismatch fence recovery. Structural compatibility is not proof that
changed profile rules preserve meaning; schema-semantic migrations remain an
explicit later policy. Cross-incarnation personal history remains separate.


Durable eligibility must also prove the particular native destination is actually
serialized by the owning document. `Area::serialize` and `Module::serialize` do not
serialize arbitrary root propsets; non-transient status alone is insufficient.
Area object-name and area-name storage are distinct serialized values. Module
object-name is not serialized, while module-name and description are. Preserve
these distinctions when compiling durable declarations; a successful live mutation
must never be mistaken for checkpoint fidelity.
