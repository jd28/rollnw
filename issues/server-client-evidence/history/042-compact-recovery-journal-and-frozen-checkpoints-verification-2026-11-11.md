> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-compact-recovery-journal-and-frozen-checkpoints--verification-2026-11-11"></a>

## Compact recovery journal and frozen checkpoints — verification, 2026-11-11

**Result:** WorkspaceStore v3 now durably appends bounded operation payloads,
touched-document membership and checkpoint-size reservations without writing or
hashing complete authored documents on each compact acceptance. Recovery records
are independent of stream/receipt/personal-history retention. Replacement and
operation batches share the receipt, history, transaction and uncertainty path.
A staged checkpoint stores every dirty document at frozen cut C; subsequent edits
can append, and drain advances files-written only to C while retaining the later
tail and updating its source baselines. Reopening either completes the staged
files and exposes a fenced recovery tail, or refuses ordinary browsing readiness.
Recognized v2 databases recover their pending files before an atomic v3 migration.

**Verification:** `rollnw_workspace_test`, `rollnw_workspace_targets_test`,
`rollnw_workspace_transport_test` and `rollnw-server` built with `-j2`. The initial
build passed without warnings/errors. Sequential CPU/headless runs passed **95
distinct cases**: 59 storage/path/error-context, 17 area-identity and 19 transport/
actual-host startup cases. All processes had external 60-second limits; storage
and transport ran one case per process, identity ran seventeen. No case skipped.
The storage cohort includes 25 new compact cases. The optional real-project corpus
was excluded; no GPU, GUI, offscreen, installation or Windows run occurred.

The first sandboxed transport run could not open its GNS loopback listener; the
permitted outside-sandbox rerun passed the transport cases and exposed an older
startup fixture still copying module-owned GFF factions. That fixture now converts
its original faction data through the existing Faction serializer into native JSON
in the temporary project. No server format restriction was loosened. The focused
rebuild and all nineteen transport/startup cases then passed. The added actual-host
case proves accepted unreplayed operations prevent the readiness file and leave
both source bytes and the accepted receipt/journal recoverable.

**Crash/IO evidence:** the new sweeps ran 268 compact acceptance, 124 checkpoint
staging, 268 checkpoint completion with a later tail, 164 clean-v2 migration, and
84 native file-publication fault/control cases: **908 total**. The existing sweeps
also passed 220 replacement acceptance, 140 cleanup, 116 initialization and 84
native publication cases: **560 total**. These counts include the fault-free
termination controls in each mode. SQLite sweeps cover IO errors, SQLITE_FULL,
process interruption before and after actual write/sync/truncate/journal-unlink
operations; native file sweeps cover write/sync/rename errors, ENOSPC and process
interruption. This is not a physical power-loss test. Clean and pending v2 migration
also pass direct cases; the new migration fault sweep starts with a clean v2 store.

**Boundaries checked:** multiple committed records preserve authored bytes and
mtime; replay admission is explicitly fenced after reopen; receipt identity wins
before new admission; history eviction and stream expiry preserve recovery; exact
4096-record/64 MiB journal and 16-document limits apply backpressure without
consuming the request. Checkpoint reservations enforce aggregate capacity and
postimage bounds, including later shrinking bounds behind a larger frozen image.
Checkpoint coverage/head/base failures, externally changed baseline files, SQL
rollback, malformed/corrupt records, atomic reader outputs, stale recovery
completion and later same/new-document edits all have passing cases. Finishing a
head checkpoint leaves no recovery rows and permits ordinary replacement work.

**Evidence / self-check:** saved `tmp/server-client-verification/compact-journal-*`
artifacts contain exact selected names, per-process status/logs/XML, original
sandbox/fixture failures, rebuild logs and the final hash manifest. The fixture
conversion changes only the temporary project, not its source GFF fixture. Final
checks cover all 71 saved fixture hashes, the 129-command registration audit,
profile boundary, formatting and whitespace; the retained suffix including its
marker stays byte-identical to `04f0ccdee`, SHA-256
`f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`.
The batch/ownership/error and common-path contracts above remain applicable.
Simplification reused one store and one shared receipt/commit implementation,
kept the existing journal mode and bounded checkpoint scope, and avoided a second
live-state or file-copy subsystem. No performance improvement is claimed from
these correctness runs; heap-allocation failure and runtime latency remain
unmeasured/unverified. Page/journal byte caps count operation payloads; bounded
path/row metadata and existing history/checkpoint bytes are additional storage.

**Next required integration:** payloads in these tests are deliberately synthetic
storage bytes. Stable typed operation encoding, exact field/destination eligibility,
profile compatibility, UUID-to-live binding and ordered native replay are not yet
composed with the store. Neither production authoring nor a production compact
acceptance route is enabled. Host checkpoint scheduling and clean-shutdown native
capture before service destruction, all-writer version participation, persistent
outcomes/client reconciliation and full editor coverage remain open. Do not mark
the overall server-client plan complete on this storage evidence.

<a id="legacy-stable-typed-operations-and-native-replay--tier-2-contract-2026-11-11"></a>

## Stable typed operations and native replay — Tier 2 contract, 2026-11-11

**Frame / Patterns & Conventions Found:** the compact store now retains opaque
records, but cannot recover native field changes without a stable typed payload.
`propset_assignments.cpp:571–710` and `object_assignments.cpp:437–498` already
validate accepted changed effects and group sparse indices for reversal. Factor
that implementation for a forward direction rather than duplicate it or reverse
twice. `PropsetManifest` supplies qualified schema/member names, type chains,
shape/extent and intrinsic owner restrictions. `resolve_text_targets` supplies
checked actual TextRef destinations, so no new TextBindings accessor or duplicate
name storage is needed. `workspace_identities` supplies path/UUID bindings.
`view_protocol.cpp:39–169,2190–2260` already provides bounded Writer/Reader and
atomic batch codecs, including non-view propset metadata. Extend these private
helpers with RNOP v1 overloads and shared field-description encoding; do not build
another codec framework or move network code into the core library.

**Data / platform / cost:** Linux single-owner CPU, bounded contiguous native
pools, local SQLite durability and explicit service generations constrain this
work. Input is one already prepared/accepted mixed effect batch: <=16 owners,
<=128 primitive groups/16384 selected scalar or fixed-array elements, <=128 total
localized/StrRef selectors, existing 1 MiB primitive-effect and 1 MiB-per-text-side
bounds. Common values are small scalar edits and sparse selections; ASSUMPTION:
that remains the common authoring workload — affects later performance measurement,
not correctness. Profile descriptors and durable targets are stable across normal
loads; live handles, numeric binding positions, epochs and slot versions are not.
The output is owned selected metadata and values, then bounded encoded bytes or a
native prepared field batch. Temporary values/metadata scale with the edit, never
the complete Area source. Named/UUID lookups and grouping are bounded; encoding
and native preparation traverse selected columns. Capture retains a forward packed
batch while building durable data, so account for both copies rather than claim
zero-copy. No latency, throughput or peak-RSS result is claimed.

**Architecture Decision / Component Design:** create
`workspace_operations.hpp/.cpp`. `WorkspaceObjectOperations` owns profile root,
<=16 `WorkspaceObjectTarget` rows, <=128 primitive descriptors (qualified schema,
owner restriction and existing `PropsetSchemaField`), <=128 text descriptors
(existing `TextAssignmentDefinition` plus intrinsic owner restriction), primitive
groups `(owner index, descriptor index, count)`, one packed element-index vector,
existing before/after `PropsetAssignmentValues` columns, and localized/StrRef rows
using operation-local owner/descriptor indices. Group counts imply successive
index/primitive-column ranges; no native byte offsets enter the record. Float32
values retain exact finite bit patterns, including signed zero. Every table/value
must be used; repeated targets/descriptors/groups/slots, no-op rows, malformed
text/types and out-of-range indices reject the entire output. Record-local table
order carries no persistent identity or authorization; no cross-restart byte
canonicalization is needed for receipt reconciliation.

Capture validates through a shared forward effects packer and current bindings,
then records only selected stable names and targets. Persist no live ObjectHandle,
TypeID, negotiated field ID, Runtime epoch or old slot version. Host no-ops keep the
existing empty operations/documents representation and bypass the typed codec;
RNOP records contain at least one changed slot. Codec batches accept <=8 records,
<=4 MiB encoded/decoded-owned per record and <=32 MiB aggregate. Existing identifier
limits (256 bytes, eight type-chain links), path validation and UTF-8/no-NUL rules
apply. Reader counts/strings are bounded before allocation; truncated, trailing,
unknown-version, non-finite or invalid-boolean payloads reject atomically. The
existing view-codec defaults remain unchanged when adding per-type batch budgets.

**Durable eligibility:** use actual serializer reachability, not profile names or
UI widgets. A selected primitive/TextRef schema must be a current concrete,
non-transient propset registered in `runtime.object_propset_types(owner.type)`;
unrestricted `[[propset]]` types are currently omitted by that registration path
(`PropsetPool.cpp:131–143`) and therefore reject. Native shape, complete declared
type chain, extent, intrinsic restriction and assignment eligibility must match.
Current Area roots do not serialize arbitrary propsets and reject those durable
assignments; their separately serialized object-name and area-name slots are
supported. Inline authored Area descendants use the component/propset serializer.
Reference/preview children never acquire authored identities. Module/standalone
identity and unsupported destination families retain their separate lifecycle
work; do not silently extend identity or serializer policy in this gate. Raw object
references and dynamic-array structural edits remain outside the admitted types.

**Replay transform / ownership:** `prepare_workspace_operations` accepts one
operation's field batch, current identity/binding tables and mutable version
ledgers, plus the storage record's exact touched-path list. Compare that list with
the unique referenced owner paths before native access. Match the selected profile
root and named descriptors against current declarations; for TextRef compare the
actual resolved schema/member, so retargeting a declaration alias cannot redirect
an accepted edit. Resolve current UUID handles, reconstruct indexed expected=
recorded before and desired=recorded after, and use current sorted ledger guards
(missing slot is version one). Never capture current values as new expectations
or treat matching after-values as evidence of prior replay. Derive exact selected
field grants for trusted recovery (full fixed-field ranges, while only recorded
indices are read/written), then reuse `prepare_object_assignments` and its existing
nonthrowing publication. This function is trusted recovery, never admission for a
new peer command. Any schema/target/expected-value failure preserves the previous
prepared output and keeps the host's recovery fence closed.

One record is one atomic field batch; distinct journal commits must be replayed
sequentially, preparing and publishing each before the next. No independently
outstanding native preparations, writers, scripts, GC, lifetime/graph/service or
source changes may interleave each prepare/publication interval. If a later record
fails, discard the partially replayed native world and reload checkpoint bytes
before retrying; do not replay the prefix twice. Persistent record data owns its
strings/arrays and may outlive all original objects/services; native destination
borrows remain confined to the existing prepared token. Old personal-history
versions are not resurrected. Structural compatibility does not prove semantic
compatibility of changed rules; schema-meaning migration remains later policy.
Profile/configuration also remains fixed with the active services and bindings;
changing the selected profile requires replacing those services and bindings.
The current Config accessor is not an independent frozen Runtime provenance token.

**Implementation Map / Build Sequence:** one production agent owns the new module
and forward/reverse packing changes in `propset_assignments`/`object_assignments`;
a codec agent owns `view_protocol.cpp`; test agent owns a new focused
`tests/server_workspace_operations.cpp`. Director owns exact contracts, CMake and
profile-boundary wiring, independent review, root-only builds/tests and evidence.
No changes to core serialization or TextBindings layout are planned. First settle
the shared header, implement the independent transforms/codecs and tests, then
freeze sources for `-j2` builds and sequential CPU/headless tests <=25/process with
external 60-second limits. No GUI/GPU/offscreen/install/user-project/NWN_HOME writes.

**Simplification / done:** questions 1/2/3/8 remove a second binary reader, whole
manifest copies per edit, new text binding metadata, duplicate sparse packing,
persistent runtime IDs and command/script reexecution. Success requires actual
alternate-profile mixed primitive/text/StrRef edits captured before native publish,
stored in WorkspaceStore, replayed after service/world/handle replacement, and
checkpointed/reloaded with exact selected values, UUIDs and unselected sparse gaps.
Use `[[propset(Item)]]` in success fixtures. Reject unrestricted/transient/root
propsets, alias retargeting, changed names/type chain/extent/profile/eligibility,
unknown UUIDs, mismatched paths and before-values, missing components, repeated/
unused rows, malformed wire and bounds. Verify int extremes, bool, exact float
bits, absent versus empty translations and Unicode. Reorder schema fields/exports
and area descendants across restart to prove names/UUIDs replace positions. Show
ordered repeated-slot replay, atomic late-row failure, and failure after a prefix
without clearing storage readiness. Keep codec/reversal regressions, fixture
hashes, audit/profile boundary, formatting and immutable historical suffix checks.
Checkpoint-size reservations remain supplied by a trusted host; payload byte size
is not a bound on complete document JSON. Production scheduling/shutdown, all-writer
participation, role/wire/client authoring and full coverage remain open.

<a id="legacy-stable-typed-operations-and-native-replay--verification-2026-11-11"></a>

## Stable typed operations and native replay — verification, 2026-11-11

**Implemented:** `workspace_operations.hpp/.cpp` captures prepared mixed effects
as stable path/UUID targets, named selected field descriptions and exact owned
before/after columns. Existing forward/reverse sparse packing shares one checked
implementation. `view_protocol.cpp` provides bounded RNOP v1 codecs using its
existing Reader/Writer, with shared propset field-description encoding and
unchanged default view-codec budgets. Trusted replay checks exact storage path
membership, profile, schema/destination compatibility and serializer reachability,
resolves current handles, and prepares the existing atomic native transform with
recorded before-values and fresh slot guards. No live identity is persisted in
the operation payload, no GUI is transmitted, and no per-widget command format
was added. Production mutation admission and the startup replay loop are not yet
wired to this prerequisite.

**Verification:** root built `rollnw_workspace_targets_test`,
`rollnw_workspace_protocol_test` and `rollnw-server` with `-j2`, then ran tests
sequentially with external 60-second limits and at most 25 cases per process.
All **273 distinct Linux CPU/headless checks pass**:

| Cohort | Cases | Evidence |
|---|---:|---|
| Stable operations/native replay | 14 | Alternate profile; actual compact-store acceptance before native publication; restart with new services/world/handles and shifted exports; UUID/name resolution after descendant/field reordering; native CAF checkpoint/reload; later-record failure keeps recovery fenced until baseline reload and full replay |
| Primitive and mixed assignments | 48 | Shared forward/reverse packing, sparse selections, exact guards, atomic publication and malformed effects |
| Personal mixed history | 22 | Conditional compensation and independent streams remain unchanged |
| Area identities | 17 | UUID staging, nested ownership, document paths and lifecycle/restart rejection |
| Existing workspace/view/propset/rule protocols and receivers | 172 | Existing wire formats, default budgets, batch atomicity and receiver contracts remain accepted |

New tests verify direct Area and ObjectBase names, primitive limits, sparse gaps,
integer extremes, Unicode, absent versus empty translations, unsigned StrRefs,
and exact finite float bits including negative zero through native JSON reload.
They reject unregistered/transient/Area-root propsets, missing components without
materialization, changed field extents and structurally valid type chains, changed
assignment eligibility, TextRef alias retargeting, missing UUIDs, incorrect storage
path membership, conflicting before-values and already-applied records. Malformed
wire truncations, headers, counts, trailing bytes, non-finite floats, invalid
booleans/presence bytes, no-op/duplicate/unused entries and bounds preserve prior
outputs. A late native mismatch also preserves the previously prepared batch and
both version ledgers.

The two-item synthetic alternate-profile fixture measures **961 bytes** for its
mixed operation record, **3,453 bytes** for the initial CAF and **3,496 bytes** for
the checkpoint CAF. These are exact fixture byte counts, not a latency benchmark,
a real-area size distribution or a bound on future checkpoint output. Hosts still
must reserve conservative complete-document checkpoint bytes separately.

The first build exposed test-only default-argument aggregate initialization
errors. Explicit `ObjectHandle{}` expressions fixed the helper; the failure logs
are retained alongside the successful build. No test failed after that build.
Evidence is under `tmp/server-client-verification/workspace-operations-*`:
per-process commands, exit statuses, logs, exact case XML, fixture baseline and
the precommit verification manifest. Audit/ledger, profile-boundary, formatting,
whitespace, fixture integrity and the immutable historical suffix are required
final checks before checkpoint.

**Self-check / limits:** this is one atomic field batch per record; distinct
commits replay sequentially. Indexed tables/columns hold persistent values, while
native borrows stay within the existing exclusive prepared-token lifetime.
Profile/configuration changes require service/binding replacement. Shared codecs
and packers remove duplicate machinery; unsupported structural edits remain
explicitly excluded. The tests establish selected native serializer fidelity,
not preservation of every unrelated/unknown authored field family. Structural
schema matching cannot establish semantic equivalence after rule changes.
Allocation failure, physical power loss, Windows runtime behavior and production
latency/throughput remain unverified. No GUI/GPU/offscreen run, installation,
promotion or user-project/NWN_HOME write was performed.

**Next gate:** compose this prerequisite with real host admission and startup
replay, preserving exact receipts, native publication ordering, recovery fencing,
checkpoint reservations and authoritative file barriers. Then integrate coalesced
checkpoint scheduling and stop-admission/drain-before-destruction shutdown. Full
checkpoint fidelity, all-writer participation, permissions, client authoring,
remaining command families, sparse area deltas and presence remain open. Personal
undo history is not restored across incarnations by these records.

<a id="legacy-actual-host-compact-recovery-and-source-preserving-checkpoints--tier-2-contract-2026-11-11"></a>

## Actual host compact recovery and source-preserving checkpoints — Tier 2 contract, 2026-11-11

**Frame / Patterns & Conventions Found:** the typed replay prerequisite is
verified, but `tools/server/main.cpp:307` still uses the opener that refuses an
operation tail. It opens transport before profile binding and destroys services
before draining files. Connect real cold startup to replay/checkpoint before any
listener or readiness publication. Stop at that contract before enabling peer
authoring; existing stream reconciliation remains read-only. Failure closes the
host and preserves accepted recovery data, rather than continuing with a partial
world. Existing-only metadata detection must keep no-database browsing a no-op.

**Real data / platform / cost:** Linux, one native owner thread, bounded native
pools, SQLite and ordinary project files are the platform. Dirty input is <=16
trusted storage paths plus <=4096/64 MiB RNOP records; records arrive in existing
<=16-record/8 MiB pages, and native CAF loading batches are <=4/16 MiB. Baseline
files may collectively exceed the loader's 64 MiB resident-source budget even
when latest checkpoint reservations fit; reject this explicitly, and require
future admission to enforce recoverable baseline/native/DOM budgets. No peer
payload supplies a filesystem path. A recovery journal is the uncommon startup
case; ordinary starts retain existing dependency and browsing behavior. ASSUMPTION:
recovery is less frequent than normal browsing startup — affects cost amortization,
not correctness. No startup latency or peak-RSS claim is made.

`Area.cpp:494` rebuilds native subtrees; `component_propset_json.cpp` emits mapped
fields, and `propset_json.cpp` ignores unknown members on load. A read-only sample
of the first 50 alphabetically sorted Awakening CAFs found three authored
`nwn1.propsets.CreatureLevels.levelup_classes` members absent from the current
declaration, among 1,622 propset sections. A whole native rewrite would lose these.
Do not reject valid source merely because its complete native roundtrip differs.
Preserve its DOM and overlay selected leaves. JSON values are preserved, not
whitespace/key ordering/numeric spelling. Cost is bounded source DOM staging,
graph/UUID indexing, selected native reads per record, one complete encoding per
dirty document and one post-recovery catalog refresh. This work is outside the
future per-edit durable critical path.

**Architecture Decision / Component Design:** add `workspace_checkpoints` for
private cold source staging and `workspace_recovery` for the host composition.
Reuse `load_catalog_areas` with an aligned exact-source output for newly loaded
roots, so baseline digest, UUID binding and native construction use the same file
image. Source output for an already resident root rejects; the startup owner is
empty. Forward existing loaded strings without a second filesystem read. Source
DOM parsing for checkpoint preservation is additional cold work over those exact
bytes; do not create a second general native loader.

Add an existing-only identity binding path: it rejects nil/missing UUIDs before
random generation and performs no bootstrap writes. Existing initialization keeps
its behavior. Retain native roots until all replay and checkpoint work completes;
no transport sweep or script/event-loop turn may interleave. Current profile,
configuration, services, graph ownership and bindings remain fixed. Journal
recovery does not restore personal undo history or authorize a new client edit.

**Batch transform contracts:** checkpoint preparation consumes exact source
bytes, trusted root/path/identity tables and current native graphs. It produces
owned private DOMs and graph-aligned owner lookups, <=16 documents, <=64 MiB input,
<=100000 nodes/depth64, JSON depth256 and <=1,048,576 aggregate JSON events.
Charge added keys/rows/default-gap elements before growing DOM storage; reclaim
removed subtree events. Final encoded-byte bounds remain independent. Future
admission must enforce these recovery bounds before accepting compact edits.
Source descendant UUIDs must
match native identities, not just collection order or ResRefs. Indices organize
lookups. Borrowed DOM pointers are justified by the existing nlohmann tree API;
stable owned document storage keeps them valid, and topology/UUID edits invalidate
the staging. Extend the existing graph borrow contract explicitly for selected
nonownership leaves. No pointer or mutable DOM crosses transport/storage.

After each successfully published native RNOP batch, overlay only its selected
scalar/fixed-array elements, localized translations and StrRef slots using current
native values and existing JsonSerializer/LocString encoding. Preserve unknown
root/object/component/propset members, unselected array indices/translations and
LocString extension keys. Missing/null fields and short fixed arrays use checked
native values for necessary default gaps, never JSON null placeholders. Ambiguous
selected duplicate translations reject. A private staging failure requires
discarding staging and the replayed world; files remain unpublished. Encoding
produces atomic complete WorkspaceChange rows within each reserved checkpoint
size, 16 MiB/file and 64 MiB aggregate, using the existing bounded JSON stream
sink factored into workspace_files. This does not establish admission's future
reservation calculation: compact payload size cannot bound expanded source JSON.

The recovery singleton reads dirty documents, matches checked physical catalog
paths, loads/binds only those areas, and creates current empty version ledgers.
It decodes and prepare/publishes each record sequentially with exact touched-path
membership and recorded before-values, then updates private source staging. All
records and complete output bounds must pass before clearing the recovery fence,
staging the frozen head checkpoint and draining files. Verify files_sequence equals
that head and the journal is drained. Release recovery roots before refreshing
the module resource registry and rebuilding the immutable catalog; use the
existing resource-precedence-preserving refresh. Freeze shared rule catalogues
once after any recovery refresh. Only then may main open transport
and publish readiness. On failure no listener/readiness appears; a later process
starts from retained journal/baseline bytes or the completed checkpoint if a
later catalog refresh failed. Graceful pending-file draining precedes view/module/
service destruction. Later live authoring requires its own retained dirty owner,
admission, scheduling and catalog invalidation integration.

**Implementation Map / Build Sequence:** checkpoint agent owns new staging
module and focused tests plus the graph borrow comment. Host agent owns the new
recovery module, existing-only store opener/identity binder and source-output
loader extension. Host-test agent owns actual-child tests. Director owns main,
CMake/profile-boundary wiring, shared bounded encoding extraction, review and
root-only builds/tests. Freeze every source before `-j2` builds; tests remain
sequential CPU/headless, <=25/process, external 60-second limits. No GUI/GPU,
offscreen, install/promotion or user-project/NWN_HOME writes.

**Simplification / done:** questions 1/2/3/8 remove native whole-document rewrites,
second file reads, per-record JSON encoding, persistent recovery root pins, a new
serializer framework and a serving-time mutable-catalog path. Reuse real host
tests to prove two ordered compact edits survive restart before ready, preserve
unknown source data, refresh catalog names/bytes, checkpoint receipts and restart
again without replay. Bad profiles, UUIDs, before-values and missing identities
must fail before ready without publishing files or losing the journal. Verify
source overlays for nested objects, defaults/gaps, selected language/StrRef changes,
bounded encoding and failure. Existing no-DB browsing, pending-file recovery,
dependency readiness, identities, typed replay and storage checks remain relevant.
If source preservation or actual-host ordering cannot be demonstrated, the gate
is not complete. Full client authoring and the wider plan remain open.

<a id="legacy-actual-host-compact-recovery--verification-2026-11-11"></a>

## Actual-host compact recovery — verification, 2026-11-11

**Implemented:** the real host opens existing recovery metadata without creating
a database for ordinary browsing. Before opening transport, it loads only dirty
native CAF sources, binds their existing descendant UUIDs, replays the complete
ordered typed tail, overlays selected authored values onto retained source JSON,
and checkpoints/drains the recovered head. It then releases recovery owners and
refreshes resources/catalog metadata before declaring readiness. Original unknown
members, unselected fields and omitted defaults survive; JSON formatting may
normalize. Rule catalogues are captured after resource refresh. Shutdown drains
staged files and verifies the file barrier before releasing native services;
failure reports retained accepted data instead of claiming a successful flush.

**Evidence:** all four affected build targets pass with `-j2`. Sequential Linux
CPU/headless runs pass **159 distinct cases**, with an external 60-second limit
and no more than 25 cases per process:

| Cohort | Cases |
|---|---:|
| Source-preserving checkpoint staging/overlay/encoding | 10 |
| Stable typed operations and native replay | 14 |
| Persistent identity/bootstrap | 17 |
| Catalog area/preview loading, including exact-source output | 34 |
| Storage, file publication and error contexts | 59 |
| Transport and actual-host startup/recovery | 25 |

The actual-host success case uses an alternate profile with its own primitive
assignment and a native Area containing an Item UUID. Two accepted records change
the Item field and Area name. Before readiness, the file matches the expected
source-preserving checkpoint; browser catalog names/sizes and transferred bytes
match it too. A second fresh host starts with the same file and UUID, retained
receipts, empty recovery tail/dirty set and equal committed/files-written counters.
An untouched invalid-tileset CAF proves recovery does not instantiate every area.
Existing no-database browsing, dependency readiness, old pending-file recovery
and read-only stream reconciliation also pass.

Six new actual-host cases cover that success and rejection of a changed profile,
unknown UUID, a later record's before-value mismatch, missing descendant UUID and
an insufficient checkpoint reservation. Each failure leaves readiness absent,
original source/module files unchanged and accepted receipts/records intact. The
reservation case allows exactly one byte less than the expected encoded output;
the success fixture measures the real encoding size instead of assuming compact
input size plus a fixed allowance will suffice.

Initial integration attempts exposed three test-fixture omissions: a required
tileset, the alternate profile's Item display/derived-visual initialization, and
space for formatted JSON. These were fixed in the fixture, with the undersized
reservation retained as a negative regression. The sandbox also blocked the
initial loopback listener; the final transport cohort ran with explicit local
loopback approval. Failed-attempt artifacts remain separate from passing results.
No production validation was relaxed to obtain these passes.

Verification records live under `tmp/server-client-verification/host-recovery-*`;
`host-recovery-verification.json` records exact cohorts, source/binary/fixture
hashes, build results and final audit/profile-boundary/format/whitespace checks.
The 129-command audit measures registered command coverage, not all direct-write
semantics. The retained requirements/history suffix remains byte-identical to
`04f0ccdee` (SHA-256
`f4a478cfb4ff97e27fee8c088d6c42174f40e24ec0b20e864414edf7c0f91c35`).

**Final self-check / remaining work:** the documented batch contracts, bounded
error behavior, ownership/borrow lifetime, source-preservation requirements and
simplification decisions are implemented and exercised. This closes cold actual
host recovery for the current typed CAF operations. It does not enable peer
authoring, bootstrap admission, durable live edit acceptance, coalesced checkpoint
scheduling or capture of newly dirty native state at shutdown. Those paths must
enforce recoverable source/native/DOM and encoded-byte reservations before
acceptance. Standalone blueprint/module typed recovery and persistent object
lifecycle changes need their own completed contracts. No startup latency/RSS,
physical power-loss, allocation-failure, GUI/GPU or Windows claim is made. No
installation/promotion or user-project/NWN_HOME write occurred; installed
applications remain at the previous recorded checkpoint. The wider plan remains
active.

<a id="legacy-live-acceptance-prerequisite--source-budget-findings-2026-11-11"></a>

## Live acceptance prerequisite — source-budget findings, 2026-11-11

Tier 2 continuation after `b31051887`. Startup recovery is verified; live typed
acceptance is still absent. The next composition must not durably accept an edit
whose resulting authored document cannot pass the same recovery/checkpoint bounds.

**Observed inputs and reuse:** `PreparedObjectAssignments` owns checked native
writes and exact effects, under an exclusive owner-thread interval.
`capture_workspace_operations` converts those effects to stable path/UUID and
schema descriptions before publication. `WorkspaceStore::commit_operations`
accepts up to eight records, with <=16 dirty documents and bounded recovery bytes;
it trusts the authority's checkpoint reservations. In particular,
`workspace_store.cpp:1036` checks baseline file size for a newly dirty document,
not the size of its future formatted JSON. The last host test demonstrated that
compact source size plus a guessed allowance is insufficient.

`workspace_checkpoints.cpp:275` overlays only after native publication, checks
published values against recorded desired values and invalidates private staging
on failure. Its final encoding at line 401 enforces the reservation after replay.
That is appropriate for cold recovery, where readiness remains unavailable and
the world can be discarded. It cannot serve as live preacceptance validation.
Simply joining prepare -> SQL commit -> native publish -> existing overlay would
allow acknowledged operations that fail checkpoint limits. The current operation
tests compose storage and replay explicitly; they are not a production admission
route or proof of this missing preflight.

**Required next transform:** prepare selected source changes and their resource
bounds alongside the already prepared native batch, before SQL acceptance.
Preparation must own all allocations needed for later source publication. On
rejection/discard, native values, source state, versions and reservations remain
unchanged. After durable acceptance, native/source publication must not introduce
new fallible allocation or validation. Unexpected publication failure stops
admission and forces recovery; it cannot change a committed receipt to rejection.
Duplicate receipt lookup must precede interpreting live handles or preparing work.
Only explicit current host grants may authorize the incoming selections; recovery
reconstructs its own trusted grants and is not a peer authorization shortcut.

**Data and cost constraints:** inputs are the existing bounded typed batches:
<=16 owners, <=128 primitive groups/16384 elements and <=128 text selectors.
Stable input is the retained baseline source/topology; selected values and version
counters change per edit. A Linux owner thread performs the native/SQL boundary;
file encoding and publication remain cold work. ASSUMPTION: most edits touch a
small fraction of an area — affects the benefit of selected-source preparation,
not correctness. No latency claim is made. Preparation must account for escaped
strings, indentation, inserted keys, absent/default fields, fixed-array gaps,
translation insertion/removal and aggregate JSON event limits. The source image
must remain reloadable under the same baseline/native/DOM budgets used by recovery.
Dirty roots must remain owned even if every client closes its view.

**Simplification and open design work:** reuse the existing source DOM, schema
mapping, bounded serializer and batch effects. Do not add a second journal or
serialize/copy the complete area per accepted edit to make this gate pass. A
cold initial accounting pass plus selected-subtree accounting is the candidate
approach; its exact byte accounting, rollback/publication representation and
allocation guarantees require a completed design before implementation. Also
specify baseline replacement/accounting after a frozen checkpoint, and how dirty
ownership interacts with catalog release. These questions remain here as an
explicit local design gate; no new wire protocol or editable control is enabled.

**Done criteria for that prerequisite:** compare incremental bounds with actual
existing serializer output across representative source shapes and escaping;
prove rejected/discarded preparations preserve all state; prove publication does
not allocate; accept and recover multiple disjoint edits in one CAF; exercise
limit crossings before durable acceptance and checkpoint/reopen equivalence.
Then compose live durability, notifications, scheduling and shutdown capture.
This research narrows the next implementation boundary; it does not close it.

<a id="legacy-prepared-source-publication-experiment-2026-11-11"></a>

### Prepared source publication experiment, 2026-11-11

A standalone C++20 probe against the repository's `external/nlohmann` verifies
one candidate mechanism: allocate an absent member in a temporary `object_t`,
extract its map node, insert that node into the destination object, and swap a
prepared replacement into an existing JSON array. An instrumented global
`operator new` counted **zero allocations during those two publication actions**.
The untouched sibling JSON address remained stable, and the previous array value
was retained in the replacement token. The probe compiled and exited successfully
under an external 60-second runtime limit; its source and binary are under
`tmp/server-client-verification/source-preparation/node-publication*`.

This is evidence for the container mechanism, not proof that the complete future
publication path cannot allocate or fail. The implementation contract still must
precheck duplicate/overlapping destinations, preserve compatible allocators and
comparators, guard the source generation and ownership interval, and account for
parent structural overhead when adding keys. No production API changed in this
experiment. Exact encoded-size accounting and selected update preparation remain
the next design/implementation work.

<a id="legacy-indentation-accounting-experiment-2026-11-11"></a>

### Indentation accounting experiment, 2026-11-11

Inspection of the vendored serializer (`external/nlohmann/json.hpp:18115`) shows
that pretty-print indentation is emitted at structural line breaks; embedded
string newlines are escaped. A C++20 probe against that serializer passed **704
comparisons** across 11 JSON shapes and 64 successive wrapping levels. For a
single-element array wrapper, encoded bytes equal child depth-zero bytes plus
four times the child's emitted newline count plus eight wrapper bytes. Inputs
include empty containers, nested objects/arrays, escaped text, Unicode, integers,
negative zero and a small floating-point value. Source and binary are retained as
`tmp/server-client-verification/source-preparation/indent-accounting*`; compilation
and the externally bounded 60-second execution both succeeded.

This supports depth-adjusted selected-subtree accounting without implementing a
second scalar/string formatter. It does not yet verify object-member insertion
arithmetic, malformed values, overflow/budget rejection or production integration.
Cache authored-node depths during initial source analysis; discovering those
depths by traversing the whole CAF for each edit would defeat the intended cost
boundary. Exact accounting and prepared-publication API design remain in progress.

<a id="legacy-json-metrics-implementation-contract--tier-1-prerequisite-2026-11-11"></a>

### JSON metrics implementation contract — Tier 1 prerequisite, 2026-11-11

Implement exact contextual metrics in existing `workspace_files.hpp/.cpp`:
`WorkspaceJsonMeasure { const json* value, uint32_t depth }` inputs and
`WorkspaceJsonMetrics { bytes, events }` outputs, with a batch
`measure_workspace_json` over <=128 borrowed noncontiguous DOM roots and aligned
output rows. Byte counts include the supplied absolute depth (root depth zero). Outputs publish atomically. Reject null roots, capacity mismatches,
unsupported binary/discarded/nonfinite values, invalid UTF-8, depth >256,
aggregate events >1,048,576 or canonical bytes >64 MiB. Empty batches succeed.
The borrowed pointers address existing tree nodes only during this call; copying
JSON values merely to make a contiguous input would add unnecessary work.

Reuse the existing `setw(4)` serializer through a counting stream which retains
no output bytes. A bounded structural pass counts events and rejects excessive absolute
node depth before serialization. The stream charges four additional bytes per
supplied depth for each actual emitted newline, with checked budget arithmetic. Cost is two linear passes over only the supplied
subtrees, plus serializer scratch space; there is no latency claim. Initial
source analysis supplies complete documents once; later preparation supplies only
selected subtrees. The common input is a small selected scalar/field subtree;
error handling lives at batch boundaries. Parent insertion accounting belongs to prepared-source composition, not a second
JSON formatter in this helper. This helper alone does not establish live admission.

Simplification questions 1/2/8 remove materialized serialized output, a separate
formatter and a general formatting/options API. Production agent owns the helper;
test agent owns focused WorkspaceFiles cases in the existing storage test file.
Root owns builds and integration. Done requires exact parity with the existing
encoder for representative parsed sources and scalar/compound/escaped values,
atomic output preservation on later-row failure, and explicit depth/type/budget
rejection. Freeze sources before root-only -j2 build and bounded sequential tests.
No performance, GUI, Windows or complete prepared-publication claim follows.

<a id="legacy-prepared-checkpoint-updates--completed-implementation-design-2026-11-11"></a>

## Prepared checkpoint updates — completed implementation design, 2026-11-11

Tier 2 design prerequisite, 2026-11-11. This is a concrete next implementation
contract, not evidence that live authoring is enabled. The production owner is
the existing `WorkspaceCheckpointSources` in `workspace_checkpoints.hpp/.cpp`.

<a id="legacy-frame-platform-and-data"></a>

### Frame, platform, and data

The server must reject an edit whose eventual source-preserving checkpoint cannot
fit **before** durably accepting it. Current `overlay_workspace_operations` runs
after native publication and can discover structural or output-budget failures
too late. A complete document serialization or DOM copy on every edit is not the
chosen solution.

The real platform is the current C++20 build, vendored nlohmann JSON 3.11.3 with
its default `std::map` object container and standard allocators, and an exclusive
server owner thread. JSON field addresses in map nodes are stable across sibling
insertions; array element addresses are not stable across growth. The existing
checkpoint staging owns its parsed source DOM and pointers to authored graph
objects. Ownership arrays and graph objects therefore cannot be replaced.

Inputs are one validated, bounded RNOP batch captured from the effects of a
successfully prepared native mixed assignment, existing path/UUID bindings, and
the currently retained checkpoint sources. Output is an owned publication token
containing selected field replacements/insertions and exact resulting checkpoint
reservations. No file, native field, source DOM, or ledger changes during prepare.

Common case: an existing primitive field or one existing authored-text field is
edited. Primitive array elements and multiple translations/StrRefs targeting the
same field are coalesced into a single field replacement. Missing/null fields and
short arrays are the bounded less-common materialization cases already supported
by the recovery overlay.

ASSUMPTION: live admission retains one source staging owner and excludes scripts,
GC, graph changes, profile/configuration changes, service/binding replacement, and
other native/source writers from native preparation through publication. This is
the existing prepared-native contract, extended to source staging. This gate does
not introduce peer admission or establish write permission.

<a id="legacy-public-batch-contract"></a>

### Public batch contract

Add a move-only `PreparedWorkspaceCheckpointUpdates`, with `ready()` and an
immutable `documents()` view of the selected `WorkspaceOperationDocument` rows.
The token owns staged JSON values/detached map nodes and small destination/metric
tables. It never owns or replaces graph objects. Destroying an unpublished token
has no effect on sources or native objects.

```cpp
bool prepare_workspace_checkpoint_updates(
    smalls::Runtime& runtime, kernel::Strings& strings,
    std::span<const WorkspaceDocumentIdentities> identities,
    const WorkspaceObjectOperations& input,
    WorkspaceCheckpointSources& sources,
    PreparedWorkspaceCheckpointUpdates& output, std::string& error);

bool publish_workspace_checkpoint_updates(
    WorkspaceCheckpointSources& sources,
    PreparedWorkspaceCheckpointUpdates&& prepared) noexcept;
```

One RNOP is already one atomic mixed batch, not a singular-field API. Separate
accepted RNOP batches prepare/publish sequentially. The exact selected native
before-values must still equal RNOP expectations during source preparation;
desired replacement values come from the RNOP. The native prepared token is
retained concurrently and supplies independent native write authority/guards.

Preparation preserves a previous output token on failure. Publication consumes a
successful token once. False publication before any source write leaves source
state unchanged; the caller must not turn a failure after durable acceptance into
a rejected receipt. That case fences/stops the host and recovers from its journal.

<a id="legacy-transform-and-stored-data"></a>

### Transform and stored data

1. At initial source preparation, retain per-document exact pretty-JSON bytes and
   event counts, original raw source byte length, and a JSON depth aligned with
   every existing graph-node pointer. Obtain depths during the initial bounded
   DOM walk, never by searching a CAF on each edit. Retain a source publication
   generation counter. Do not add per-JSON-node persistent indexes.
2. Resolve selected RNOP owners/schema destinations using the existing mapping
   helpers. A field destination is Area `name` at graph-node depth + 1, or
   `object.name`/a propset member at graph-node depth + 2. The immediate object or
   propset container must already exist, matching current recovery behavior.
   Only the final field can be absent. Reject incompatible container shapes.
3. Coalesce selectors into nonoverlapping semantic field destinations: primitive
   scalar, complete fixed primitive array, or complete LocString. Validate this
   partition before cloning. All selected fields are outside native ownership
   arrays; primitive and authored-text descriptors cannot alias the same field.
4. Clone only the selected existing field subtrees. For absent/null/shorthand
   text, materialize native authored text and then apply the desired RNOP rows.
   Preserve object-shaped LocString extension keys and unselected translations.
   Fill short fixed-array gaps from current native values, then apply all desired
   indexed values. Preserve unrelated existing array elements/source values.
   Reuse the existing scalar serialization conversion, including signed zero.
5. Existing field replacements retain an exact destination `Json*` and staged
   `Json`. Missing fields retain the existing parent `Json::object_t*` and an
   already allocated `object_t::node_type`, extracted from a temporary map using
   the same allocator. Coalesce missing-field metadata by parent for accounting.
6. Measure old and staged new fields at their absolute depths using
   `detail::measure_workspace_json`. Compute resulting per-document and aggregate
   byte/event budgets with checked arithmetic. Allocate all publication metadata
   before success. Retain selected path/digest rows and resulting reservations.

Existing-field publication is `destination->swap(staged)`, which retains the old
value in the token. Missing-field publication is prepared-node insertion into the
existing parent map. These actions do not replace graph objects or ownership
arrays, so graph-node pointers and unselected sibling field addresses survive.
The source staging private DOM is never exposed for unrelated mutation.

<a id="legacy-exact-accounting"></a>

### Exact accounting

The metrics helper uses the existing pretty serializer (`setw(4)`, ordinary
strict UTF-8 behavior). It returns subtree bytes **at the supplied absolute
depth**, excluding its parent's key/separator/leading indentation, plus JSON
parser-style events. It does not emit a retained full string. Use its actual
scalar/key serialization; do not reproduce escaping or floating formatting.

For an existing field at depth `d`, replace its contribution by
`new.bytes - old.bytes` and `new.events - old.events`. Parent cardinality and
framing do not change.

For insertion into an object at parent depth `p`, let `K` be the measured JSON
string bytes of its key (including quotes), and `V` the new field's contextual
bytes at depth `p + 1`. Each new member contributes:

```
K + V + 4 * (p + 1) + 4
```

If that parent was empty, add **another `4 * p` exactly once** for the whole
coalesced insertion set. If it was nonempty, there is no extra adjustment. This
accounts for colon/space, commas/newlines, first/last member framing, and empty
`{}` conversion. Events increase by `1 + value.events` per inserted key/value.
Do not use unsigned subtraction without checking the old contribution first.

No member is removed from these parent maps. Translation deletion happens inside
a staged whole LocString and is covered by its measured replacement delta.

Enforce before acceptance: <=16 documents, <=16 MiB encoded per document,
<=64 MiB encoded aggregate, <=1,048,576 aggregate JSON events, JSON depth <=256,
and the current graph/source residency bounds. Keep baseline residency limits
separate from resulting encoded-size limits: shrinking a document does not reduce
the bytes needed to reopen the still-existing baseline.

The store currently requires first-touch raw baseline size <= reservation. The
source owner therefore supplies `max(original_raw_baseline_bytes,
resulting_encoded_bytes)` as a safe reservation until checkpoint rebasing. This
may conservatively reject growth sooner than the exact encoded-only total, but
does not require a new first-touch state or weaken restart recoverability.

<a id="legacy-publication-proof-and-guards"></a>

### Publication proof and guards

The token records its exact source owner address, source generation, service and
runtime generation, and selected fixed profile/configuration identity. The owner
and native objects must outlive the token and must not move during the prepared
interval. Moves/reinitialization/publications invalidate outstanding generations.

Before the first write, check readiness, owner/generation/service/profile guards,
all selected destination locations, missing-key absence, and compatibility with
the prepared document metric table. Any failure returns false without writes.
Use only nonallocating comparisons/checks here: no new error string, DOM search,
schema resolution, full graph walk, or metric measurement.

After guards, existing-value JSON swaps are noexcept. The vendored default object
container's detached-node insertion reuses allocated nodes with equal standard
allocators; its string comparator performs no allocation and does not throw.
No vector growth, JSON array growth, node allocation, logging, or value
serialization occurs after the first write. Finish with fixed-table metric,
touched, and generation updates; consume the token. Old swapped values are
released with the token outside this publication sequence.

The repository's current `JSON_DIAGNOSTICS=0` configuration matters: direct raw
object-map insertion does not perform diagnostics parent bookkeeping. Make the
supported JSON container/configuration contract explicit at compile time rather
than silently accepting a future incompatible configuration. The map insertion
API is not declared universally noexcept; the guarantee rests on the verified
concrete allocator/comparator operations, not that generic signature.

No rollback is needed after the first write because all remaining operations are
the proven no-fail partition. Unexpected post-durable guard failures are host
contract failures requiring stop/recovery, not an opportunity to discard an
accepted operation.

<a id="legacy-reuse-cost-and-implementation-boundary"></a>

### Reuse, cost, and implementation boundary

Factor destination resolution and selected-field materialization inside
`workspace_checkpoints.cpp`, sharing it between new preacceptance preparation and
existing trusted recovery overlay. The recovery path verifies native values equal
RNOP desired values; the live preparation path verifies expected values. Keep
this distinction internal instead of adding an externally selectable trust mode.
The public recovery API keeps its existing failure/fencing contract.

Initial measurement/depth discovery is once per retained source, linear in its
DOM/encoded bytes. Each edit clones and measures selected **whole** fixed-array
and LocString subtrees. A field may occupy much of the bounded source budget, so
this is explicitly not an O(number of selected elements) claim. Temporary memory
includes old retained DOM plus new selected subtrees and bounded publication
metadata. No full-CAF copy/serialization occurs solely to prepare one field edit.
Publication work scales with coalesced field count and map insertion lookup cost;
the allocation-free claim must be verified for the complete publication path.

Simplification: reuse existing source staging, JSON serializer, identities, and
RNOP schema; count baseline work once; replace complete selected fields to avoid
array-address repair and per-element undo machinery; constrain insertion to final
members under existing parents. No new serializer, persistent per-node map,
checkpoint format, asynchronous checkpoint scheduler, or peer protocol.

Production files: `workspace_checkpoints.hpp/.cpp`; metrics prerequisite remains
`workspace_files.hpp/.cpp`. Only extend the graph walker if needed to provide
aligned initial depths without duplicating its existing structural traversal.
Tests belong in `server_workspace_checkpoints.cpp`, plus metrics tests owned by
the metrics prerequisite.

Required tests: exact metric agreement with real full encoding for replacements,
multiple insertions into empty/nonempty parents at several depths, escapes,
Unicode and signed zero; missing/null/default-gap fields; combined translations
and StrRef on one LocString; unknown extensions retained; exact byte/event/depth
limits rejected before source/native changes; stale/wrong-owner/double-consumed
tokens; discard preserving source; sibling/graph pointers stable; complete
publication performing zero instrumented allocations; recovery overlay parity.
Later host composition must query retained outcomes before native preparation,
retain explicit grants and dirty owners, durably commit before publication, and
stop on postacceptance native failure. None of those authoring routes is enabled
by this prerequisite alone.

Evidence currently available: the root's standalone experiment under this
directory verified detached-node insertion + JSON swap with zero global-new calls
and stable sibling addresses. It does not verify the future complete token path.
No implementation, build, runtime performance measurement, or tests were performed
for this design artifact.

<a id="legacy-json-metrics-prerequisite--verification-2026-11-11"></a>

### JSON metrics prerequisite — verification, 2026-11-11

The batch metrics helper and seven focused cases are implemented. Both affected
test targets build with -j2; **76 headless cases pass** (66 storage/files/context
and 10 checkpoint cases), sequentially with external 60-second process limits.
Tests verify exact contextual encoding sizes against the existing encoder for
scalar/compound values and parsed native UTC/FAC fixtures, depth256, aggregate
64 MiB/event limits, malformed UTF-8/unsupported values, empty/capacity/null inputs,
and atomic output preservation. Existing bounded encoding and checkpoint behavior
remain covered. An initial test-only source-path macro error was fixed using the
existing test_data working-directory convention before the successful run.

Artifacts are under `tmp/server-client-verification/source-preparation/metrics-*`.
This completes the measurement prerequisite, not prepared source publication or
live durable acceptance. The completed design above is the next implementation
contract. No performance benchmark, GUI/GPU, Windows or installation check is
claimed; no user project or NWN_HOME data was changed.
