> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-resident-area-source-proof--verification-2026-11-11"></a>

### Resident area source proof — verification (2026-11-11)

Implemented the contract above. Three CPU targets build successfully:
`rollnw_workspace_targets_test`, `rollnw_workspace_transport_test`, and
`rollnw-server`, with `-j2`. All 60 selected Linux headless tests pass: 35 catalog
and preview tests plus 25 workspace transport/startup/recovery tests. Each test
process has an external 60-second timeout and at most 25 cases. The source-proof
regression confirms that replacing source bytes while preserving length and mtime
does not replace the resident handle or its original digest; release clears the
proof and a new load records the replacement image. Exact-source output and later
parse/native-load failure tests also check proof publication and rollback.

Initial sandbox failures were environmental: ccache write access, then the local
GNS listener. Both passed on approved retries. No GUI/GPU, Windows, installation,
user-project edits or performance measurement. Evidence is retained under
`tmp/server-client-verification/resident-source-proof/`; the final verification
manifest records source/binary hashes, test cases, checks and retained-history
integrity. This is source provenance, not completed live edit admission.

<a id="legacy-next-integrated-authoring-gate--unresolved-design-requirements"></a>

### Next integrated authoring gate — unresolved design requirements

Compose the existing prepared native/source operations, UUID identities and
compact store into one server-owned acceptance/checkpoint lifecycle. Do not stop
at another isolated persistence helper. Exact-load proofs now make resident
baseline comparison possible; dirty-root retention, incremental source adoption,
canonical typed request identity, durable acceptance/publication and checkpoint
metadata refresh still require implementation.

The original owner proposal exposed the following gaps. The integration decisions
below now resolve their design direction; implementation and verification remain:

- UUID bootstrap and file checkpointing must work with clients connected. A
  quiescent-only headless staging API cannot become the final production admission
  condition or require everyone to disconnect to begin editing another area.
- Global view resync can establish a correctness fallback, but does not fulfill
  the requested sparse object/spatial update path.
- Retained personal history must survive recovery-journal truncation and retain
  the versions needed for conditional undo. Reversed recovery operations alone
  do not satisfy that contract. The lifetime-bound history envelope below adds
  the missing guards and logical-entry transaction semantics.

<a id="legacy-live-integration-audit--current-code-evidence-2026-11-11"></a>

### Live integration audit — current code evidence (2026-11-11)

Tier 2 continuation after `8bd5b5ce7`; that checkpoint is verified progress.
The next input is an admitted typed batch for resident CAF objects; the output
must combine a durable receipt, native/source/history publication, live view
updates and eventual file checkpointing without disconnecting healthy clients.
The existing owner-thread, bounded transport queues and independently advancing
file checkpoint are the platform constraints. This audit changes implementation
order: live catalog publication and logical history updates must be part of the
owner integration, not assumed to exist behind current helper APIs.

**Observed catalog boundaries:** `browser_session.cpp:184` accepts readiness
only during dependency startup and rejects a second declaration; subsequent
replies must match its current generation and pending request. Chunk requests
advance a single partial file by offset. `transport_gns.cpp:1031` currently sends
a generic status when files are pending or a catalog request is stale; the normal
browser connection does not decode that as a retryable resource response.
`BrowserViews` copies catalog generation when initialized and emits later opens
using that copy. `viewer_viewport.cpp:304` also keys resource mounting on browser
generation. Therefore simply incrementing catalog generation after a file drain
would break pending requests and later opens, and can unnecessarily remount
unchanged assets. A same-generation metadata rewrite is also insufficient: chunks
could concatenate old and new source bytes. No connected refresh is proven yet.

**Observed history boundaries:** `workspace_operations.hpp` explicitly omits
live handles and slot versions from RNOP; recovery preparation deliberately uses
fresh native guards. `object_history.cpp:509` instead rebases only eligible
same-stream history guards, preserving remote-ABA conflicts. `workspace_store.cpp`
currently appends a `commits` row for each changed request and retains the latest
128 rows per stream; in-memory compensation replaces a logical entry while
preserving its original age. Encoding only inverse RNOP or appending compensation
rows would not implement that history contract. The store exposes neither a
logical history replacement/discard transaction nor history retrieval today.

**Scope correction / simplification:** the persistent-target decision explicitly
leaves cross-incarnation personal-history continuity for a later contract. Native
eviction currently expires corresponding undo entries; checkpointing while a
handle remains alive must not expire them. Do not introduce a restart-stable slot
version database solely to satisfy a promise this gate does not make. Recovering
accepted edits and retained request outcomes remains mandatory. Preserve live
slot versions and conditional undo across checkpoints and same-incarnation
reconnect; report explicit history expiration on restart or native eviction.

**Design constraints for the next implementation:** retain the existing single
WorkspaceStore and profile-declared fields. Integrate prepared native/history and
source changes in one acceptance interval with no post-acceptance allocation.
Persist logical history replacement, same-stream guard changes and explicit
expiry in the same transaction as the recovery operation/receipt. Do not serialize
an entire stream on every edit or independently trim a different history set in
the database. Existing encoded and in-memory budgets both remain admission limits.
Any capacity rejection must precede native publication. Selected source metadata
publication must explicitly retire old transfer generations while preserving
unchanged resource consumers; old correlated replies cannot enter new partial
files. Sparse object/propset updates remain the final view contract, with resync
only a repair path. The implementation decisions below resolve the refresh/history direction; their
end-to-end runtime gates remain unimplemented.

Cost: the current history scan is bounded to 128 entries per stream, and affected
source work to the existing 16-document/64-MiB owner budgets. Connected refresh
adds explicit wire/client state and tests; no latency result is claimed. The
simplification removes speculative restart-history tables and a full catalog/
resource-manager rebuild for every checkpoint, not the required invalidation.
Acceptance must include two connected clients, a partial transfer interrupted by
a checkpoint, unchanged cached assets, first edit requiring UUID bootstrap,
consecutive undo/redo, remote ABA, logical-history retention limits and crash
recovery. This audit is source inspection, not new runtime verification.

<a id="legacy-integrated-authoring-implementation-decisions-2026-11-11"></a>

### Integrated authoring implementation decisions (2026-11-11)

**Connected file publication.** Keep the existing world/catalog generation as the
resource namespace and view/mount epoch. Add a distinct monotonic content revision
for catalog pages and resource chunks. A frozen file checkpoint publishes a bounded
patch of existing resource rows plus the new content revision. The wire rows are
generic `(id, size, name, content_changed)`; they do not encode CAF, NWN types or
minimap relationships. The first producer edits CAF sources only and includes
any paired derived label rows with `content_changed=false`. IDs, paths, types,
formats, startup flags and catalog topology remain fixed in this gate.
Bump the exact browser protocol version for the new revision/patch contract;
upgrade client and server together rather than accepting ambiguous old frames.
Route new browser messages by explicit kind, replacing the connection dispatch's
current enum-order assumption (`kind >= view_capabilities_request`).

At most 16 edited documents can update at most 32 existing catalog rows. Names
remain bounded to 512 UTF-8 bytes without controls. Existing JSON emission disables
ASCII escaping (`protocol_json.cpp:44`); valid names therefore expand at most 2x
for quotes/backslashes, giving at most 32,768 name bytes plus bounded keys/numbers
and headers. Require strict UTF-8 and the exact existing 64-KiB encoded frame cap;
verify worst-case rows, not just the count. There is no need for a CAF-specific
wire record or a multipart patch for this bounded producer.

Preflight patch metadata, revision overflow and publication storage before a file
drain. The owner thread performs no request handling during the synchronous drain
and source-metadata publication. Afterward, a peer's catalog/resource traffic is
fenced until it acknowledges the new revision. Use correlated browser stale/retry
responses for obsolete requests; generic status messages currently fail the
browser decoder. Preserve native view connections and independent live snapshots.
Any failure after durable file publication but before catalog publication fences
the host for recovery; it cannot turn accepted edits into rejections. Metadata
requiring post-drain filesystem observation must be checked before publication.
Retain only one outstanding publication and pace it through existing bounded send
queues; subsequent checkpoints wait for acknowledgment or normal failed-peer
cleanup while compact edits remain admissible within existing journal quotas.

The client retires its one pending browser request, preserves unchanged partial
transfers and cached assets, stages changed-row invalidations and retries at the
new revision. A content change cannot overwrite/delete a file still held by a
consumer: the application must release affected consumers before completing that
invalidation and acknowledging it. Normal area tabs use server projections, so
CAF bytes are not their live scene backing; verify that actual path. Label-only
updates preserve completed minimap images. Do not couple content revision to the
resource-manager mount epoch or reset unchanged views/assets. During initial
catalog enumeration, validate patch IDs against the declared total, update rows
already in the received prefix, and fetch remaining pages at the new revision.
Fixed topology and the complete changed-ID set make the prefix current without
restarting enumeration or starving startup under repeated checkpoints. Retire and
reissue any one pending page at the same offset. Old queued replies must be
recognized by the retired request/revision, not silently applied to a new partial
file. Reject out-of-total IDs, duplicates, invalid revision transitions and
unsolicited stale replies explicitly. Update cached area names without clearing
map paths/pending state, selection or scroll; reuse existing workspace refresh
where it preserves these invariants rather than adding another event flag by
default. This is a required end-to-end server/client change, not merely a codec.

A UUID initialization may publish its file revision and then admit the original
compact edit in the same owner turn while that revision acknowledgment is pending.
Only another file publication waits for the barrier, not ordinary compact edit
acceptance. If an earlier checkpoint publication is still pending, return an
unconsumed retry and discard prepared native borrows before pumping the event loop;
reprepare after the barrier. Do not retain prepared pointers while waiting on a
client.

**Lifetime-bound logical history.** Reuse existing `commits` storage, one row per
logical `(stream, original request sequence)` operation, preserving its original
global commit key/age. An undo or redo advances the authored commit head and adds
its recovery record/outcome, but replaces the selected logical history row.
Prepared same-stream guard rebases update only affected metadata; explicit expiry
removes exactly the references selected by `PreparedObjectHistory`. All these
changes join the same existing SQLite transaction as the edit. Storage validates
resulting limits and expected prior metadata; it must not independently evict a
different history set. Retained history and the recovery journal stay independent.

Use the existing `inverse` column for a versioned latest-transition RNOP envelope
plus aligned before-version columns; RNOP contains both value sides. Use `events`
for lifetime/phase/transition metadata and active guards, avoiding duplicate value
copies. Primitive guard columns must explicitly map existing effect indices into
RNOP's canonical field/element order; text columns follow their selector order.
At most 16,384 primitive slots plus 128 text selectors need each uint64 column:
132,096 bytes, within the current 1-MiB metadata cap. RNOP stays within 4 MiB and
its envelope within the existing 32-MiB inverse limit. Count actual encoded bytes
against per-stream/global storage bounds in addition to existing in-memory bounds.
No cap increase, whole-stream serialization or new persistent slot-version table.

Export the complete prepared history transition before acceptance: selected entry,
phase/reference, guard changes and removals, not just `effects()`. Preserve native
ledgers across checkpoints, even when other history entries expire. Native
eviction, stream retirement and incompatible lifetime replacement explicitly
expire matching history. New host initialization retires obsolete personal
history without deleting receipts or recovery records. Recovery preparation may
never substitute current versions for undo guards. Cross-incarnation history
remapping remains deferred, as already agreed.

**Implementation sequence and done.** Build one integrated `WorkspaceAuthoring`
owner using existing prepared native/history/source tokens and compact transactions;
add incremental source adoption/dirty retention and explicit logical-history store
updates as its internal necessities. Connect the content-revision publication path
through server transport, browser cache, view-open generation handling and normal
application consumer release. Then wire first-UUID initialization, repeated live
checkpointing and shutdown into that same owner. Do not declare this gate complete
from helper tests alone. Prove two connected clients, initial catalog enumeration,
partial transfers on both sides of the revision barrier, held cache consumers,
first edit in a second UUID-less area, exact duplicate receipts, conditional undo
across checkpoints, original-age retention and uncertainty/restart recovery.
Measure owner-thread checkpoint pauses on real CAF data and the bounded dirty set
before production scheduling; synchronous full-file serialization and filesystem
synchronization are cold-path costs, not claimed submillisecond work.
Sparse view deltas and authenticated client edit routes remain separate required
gates; coarse resync cannot be represented as their completion.

<a id="legacy-integrated-authoring-owner--active-implementation-contract-2026-11-11"></a>

### Integrated authoring owner — active implementation contract (2026-11-11)

Tier 2 continuation after connected publication checkpoint `f5937a80d`. Input is
an authenticated stream's bounded typed assignments or conditional compensation
against resident CAF objects; output is one durable receipt, matching native/source
and logical-history publication, then connected file checkpoints. Live handles
remain ObjectHandles; persisted descendants use document path plus existing UUID.
ASSUMPTION: ordinary interactive requests change a few selected slots in an
already adopted area — affects the common-case path, not admission limits. Actual
interactive edit rates remain unmeasured; no latency claim is made.

Platform constraints are the exclusive native owner thread, bounded 64-MiB catalog
and checkpoint source ownership, and SQLite durability before publication. Reuse
`PreparedObjectHistory`, prepared source updates, WorkspaceStore and the verified
connected-publication tokens. The owner must not wait across an event-loop turn
while retaining prepared native borrows. Capacity/revision barriers leave a new
request unconsumed; uncertain acceptance fences the owner and preserves recovery.

Implementation order: (1) narrow incremental checkpoint-source ownership and
separate authoring holds/reservations in CatalogViews; (2) export prepared logical
history transitions and store the selected replacement, exact guard changes and
expirations in the same transaction as RNOP/receipt; (3) compose those contracts in
WorkspaceAuthoring with exact-source adoption, UUID bootstrap, typed request
identity and connected checkpoint/shutdown orchestration; (4) verify real typed
edits, compensation across checkpoints, recovery and multiple connected clients.
Independent source/catalog changes are delegated; director coordinates contracts,
integration and bounded headless verification. No tests/builds run during edits.

Costs: linear passes over at most 16 adopted documents and 64 catalog slots;
existing 128-entry per-stream history scans; selected-field copies before durable
acceptance, with no full-document encoding in the ordinary edit path. Checkpoint
serialization and disk synchronization are explicit cold costs still requiring
measurement on real CAF data. Source DOM adoption moves owned documents rather
than reparsing existing edited sources; authoring retention is separate from peer
pins. These narrow extensions remove repeated parse/copy work and prevent native
release while accepted edits await checkpoints. No new general transaction
framework, resource manager, profile-specific edit protocol or restart-stable slot
version database.

Done requires the integrated runtime evidence above, not only individual helper
tests. Preserve the existing JSON/event/depth, byte, native-node, journal and
history bounds; reject invalid/stale batches atomically. Sparse native deltas and
client write admission remain explicit subsequent gates. No production write grant
is enabled merely because these internal contracts compile.

Logical storage contract: compact operation requests now carry an explicit batch
of at most 129 unique same-stream history mutations (insert/replace, metadata-only
update, erase), with at most one selected insert/replace. Existing targets carry
exact expected metadata; replacements retain the original global commit key and
request sequence. Metadata updates preserve inverse bytes. Selected values and
all guard changes/expirations commit with the recovery record and receipt. An
empty batch deliberately retains no personal history. No schema change is needed.
Whole-file replacement requests retain their existing compatibility behavior.

History admission checks each metadata image <=1 MiB, inverse <=32 MiB and all
supplied before/after history images <=64 MiB; resulting stream retention remains
<=128 rows/32 MiB combined metadata and inverse bytes and global history <=512 MiB.
Quota or allocation pressure leaves
the new sequence unconsumed; malformed references/expected metadata produce a
bounded durable rejection. Exact duplicate receipts are checked first. SQLite
reads only the explicitly selected prior metadata (bounded stream/index scans),
not whole inverse payloads or all history values. No new persistent slot versions.

<a id="legacy-authoring-ownershiphistory-prerequisites--verification-2026-11-11"></a>

### Authoring ownership/history prerequisites — verification (2026-11-11)

Implemented incremental checkpoint-source adoption/removal, exact touched-subset
encoding and prepared checkpoint-baseline publication. Frozen byte reservations
survive later shrinking edits; publishing a drained cut preserves subsequent
source edits. Catalog authoring holds are independent of peer pins, with prepared
nondecreasing source charges under the existing shared budget. Prepared history
now exposes its exact borrowed transition, guard changes and expirations. Compact
storage applies explicit logical history mutations in the recovery/receipt
transaction; it no longer independently chooses history eviction. Whole-file
compatibility commits keep their existing policy. No storage schema change.

All five targets build with `-j2`: native workspace tests, storage tests, transport
tests, client and server. All 243 selected Linux headless cases pass: 24 history,
34 checkpoints, 14 operation/replay, 17 identity, 40 catalog/preview, 75 storage
and 39 connected startup/recovery/publication cases. There are 26 new focused
cases across these contracts. Runs are sequential, <=25 cases per process and
externally limited to 60 seconds. Initial compiler warnings (signed count compare
and an unchecked test pointer) were corrected before the final build/test runs.

Evidence lives under `tmp/server-client-verification/authoring-integration/`;
the manifest records exact source/binary/artifact hashes and test cases. Source
adoption also performs a cold sort of at most 100,000 native handles to reject
cross-document graph sharing; this is O(N log N), with transient handle storage.
Explicit history mutations perform bounded selected-row SQLite queries, potentially
scanning the stream's <=128 retained rows for each of <=129 references. These are
stated costs, not latency claims. Checkpoint serialization remains cold work.

Limits: no full near-64-MiB cross-document frozen-reservation pressure fixture
(the bounded text-growth/floor case passes), no allocation-failure injection
(the retryable bad_alloc boundary was reviewed), and no GUI/GPU, Windows,
installation, user-project edits or latency benchmark. Allocation instrumentation
covers the tested C++ publication calls, not malloc/custom pools/shared-library
internals. Opaque store-history tests do not prove the native history envelope or
live typed acceptance. WorkspaceAuthoring, UUID-bootstrap admission, history
encoding/lifetime retirement, native sparse updates and client write routes remain
unfinished. This checkpoint does not close the integrated authoring gate.

<a id="legacy-workspaceauthoring-composition--active-work-order-2026-11-11"></a>

### WorkspaceAuthoring composition — active work order (2026-11-11)

After `eda0770ab`, compose the actual owner in `workspace_authoring.hpp/.cpp`.
One trusted <=8-row batch API receives exact host grants and owned typed intents
(assignments or compensation), identifies duplicates before native lookup, adopts
bounded resident CAF sources, and prepares native/history/source/catalog changes.
The recovery payload, logical history mutations and receipt commit together;
only then may allocation-free prepared publication change native state. Connected
checkpoint publication uses the existing revision barrier. Clean shutdown drains
before releasing owned native state. Scope remains existing declared primitive/
text slots and resident CAF graphs; broader authoring families remain gated.

`workspace_intents` supplies internal versioned exact-input identity (ordered
rows/packing and float bits preserved), without native/schema lookup. It is not
a second peer protocol. `workspace_history` captures RNOP once and emits bounded
local RNHS metadata/RNHI value+before-version envelopes, reusing exact prepared
history ordering. Runtime undo continues from native history; no restart remapping
or speculative production decoder is introduced. These are concrete owner inputs,
not alternate editing paths.

History lifetime replacement uses one trusted cold store operation after clean
recovery, preserving streams and outcomes. Native eviction uses <=128 explicit
(stream, original operation, expected metadata) retirements, atomically deleting
only those rows without an authored commit. Malformed/stale batches leave all rows
intact; SQL uncertainty fences storage. Old receipts and recovery records survive.

Open required admission issue: existing native/source preparation returns bool
and diagnostics, without typed conflict/capacity classification. The owner must
not infer policy from message substrings. Unclassified preparation failures remain
unconsumed temporarily; explicit owner-known semantic rejection is durable.
Typed failure classification remains required before peer write enablement and
before declaring the integrated admission gate complete. This is not a waiver of
durable semantic-rejection or retryable-capacity requirements.

Delegation stopped at the user’s request. The primary agent owns the remaining
composition, integration tests, review and verification directly. Existing
headless-only, no concurrent edits during builds/tests, <=2 build jobs and bounded
sequential test-process requirements remain. No GUI/install/user-project writes.

Direct integration verification (2026-11-11, incomplete gate): all five targets
(`rollnw_workspace_transport_test`, `rollnw_workspace_targets_test`,
`rollnw_workspace_test`, `rollnw-client`, `rollnw-server`) built at `-j2`.
The new composed-owner fixture uses an independent profile and native CAF source:
localized assignment -> compact durable acceptance -> file checkpoint -> exact
retry without another commit -> personal compensation -> checkpoint passes.
The 11 intent tests, five history-adapter tests and five new storage-retirement
cases also pass (22 focused cases total). Retirement cases ran individually with
60-second process limits. Evidence is under
`tmp/server-client-verification/workspace-authoring/`; initial compile and fixture
failures are retained alongside successful logs. No GPU, installation or user
project writes. The current work is uncommitted and is not a completed admission
gate: UUID bootstrap, integrated fault/restart/connected-client cases, typed
failure classification and the broader regression cohort still need verification.
The first build failed on the default ccache path; the successful build used
`CCACHE_DIR=/tmp/ccache` and `CCACHE_TEMPDIR=/tmp/ccache-temp`.

Maintenance reconciles expired storage streams before retiring dead native owners;
it runs at acceptance/checkpoint/close boundaries, not every transport poll.
A missing retired row is idempotent only after its owning stream is gone or
expired; missing/stale history for a live stream remains a rejection.

Expanded owner verification (2026-11-11): eight composed-owner cases now pass.
Missing descendant UUIDs commit to native JSON before compact edit acceptance;
their live ObjectHandles remain unchanged. No-op edits do not initialize UUIDs or
rewrite files. Exact-source drift rejects before native changes. Own-stream
receipts survive native eviction, while cross-stream receipt requests reject.
Injected SQLite trigger failures at UUID pending-file insertion, compact recovery
insertion and checkpoint staging preserve the appropriate pre-accept/accepted
native state and fence the owner. These are specific SQL rollback tests, not
proof of all OS crash or disk-failure boundaries.

A subsequent sequential headless regression run passed 272 cases: owner 8,
intent/history adapters 16, native history 24, checkpoints 34, operations 14,
identities 17, catalog 40, storage/files/error-context 80, and transport/startup/
revision publication 39. Every test result was inspected for execution, failures
and skips. Evidence: `tmp/server-client-verification/workspace-authoring-regression/`.
The actual-host startup history-retirement assertions pass. Existing connected
publication regressions pass; composed-owner publication with two real connected
clients is still not covered. Typed semantic/capacity failure classification and
that connected integration test remain required before enabling peer edits.

Connected composed-owner verification (2026-11-11): two new real GNS loopback
cases pass with two authenticated browser peers and an independent profile. Both
invoke the composed owner through the trusted host API (peer writes remain off).
The first proves compact edits continue behind a checkpoint ACK barrier, an early
checkpoint is unconsumed without fencing, one peer ACK is insufficient, and both
ACKs allow the next checkpoint and matching revision patches. The second proves
UUID-only file publication precedes the first compact edit checkpoint, with stable
live identity, and clean owner shutdown drains a later accepted edit after closing
transport even while a prior publication was awaiting ACK. The fixture explicitly
pins its resident area; it does not claim presentation subscription coverage.

Build and test evidence: `tmp/server-client-verification/workspace-authoring/`
(`build-connected.log`, `build-connected-bootstrap.log`) and
`tmp/server-client-verification/workspace-authoring-connected-bootstrap/`.
These add two passing cases to the previously recorded 272-case regression run;
the broad cohort was not repeated because production code did not change. This
closes the stated composed checkpoint/UUID two-browser-peer gap, not the remaining
typed admission classification, native delta subscription or client mutation gates.
No GUI/GPU, installation or user-project writes occurred.

Admission classification implementation contract (2026-11-11, Tier 2): use an
explicit scalar failure category alongside existing owning diagnostics. Start at
history selection/discard boundaries: malformed/foreign selections reject;
expired selections and changed phase/transition conflict. Known rejection and
conflict outcomes are persisted through the existing compact receipt transaction;
capacity and unavailable/internal failures remain unconsumed. A successful result
sets none. No diagnostic-string inspection or additional exception hierarchy.
The optional output preserves current diagnostic-only callers during migration.
Input is the existing bounded batch/selection and prepared history; output is an
unchanged token on failure plus category and diagnostic. Owner-thread only, no
new storage or allocation for the category. Existing context capture and storage
transactions are reused. Common successful preparation adds scalar assignments;
no performance improvement is claimed. Verification requires durable rejection
retry, unchanged authored/native history, then successful later request admission.
Lower-level fields/source/retention classification remains explicitly incomplete
until every relevant failure is classified and tested.

History admission classification evidence (2026-11-11): history preparation now
optionally returns `AdmissionFailure` with the diagnostic. Successful preparation
sets none; malformed/foreign discards and selections reject; missing selections or
changed phase/transition conflict; directly caught allocation failure reports
capacity. Other lower-level failures explicitly remain unavailable. The composed
owner commits known rejected/conflict receipts through existing storage without
advancing authored state. Tests prove an invalid applied-history discard rejects,
and a well-formed stale undo phase returns the same rejection on retry while a
later correctly selected undo succeeds. The initial malformed-transition test
failed before history admission and was corrected to exercise this boundary.

Three affected targets built at `-j2`; 50 selected cases pass (owner 10, adapters
16, native history 24). Evidence:
`tmp/server-client-verification/workspace-authoring-admission-fixed/` and
`workspace-authoring/build-admission*.log`. This is partial classification only:
primitive/text field conflicts and source/retention failures must still propagate
typed categories before peer mutation admission is enabled. The prior connected
results predate this production change and are not claimed as a rerun here.

Text-counter admission work order (2026-11-11): propagate the same scalar
failure category through mixed primitive/text preparation. Text version mismatch
is a conflict; exhausted version counters and full retained counter tables are
capacity failures. Preserve existing diagnostics, token atomicity and bounded
batch semantics; no native recapture, duplicate validator or extra lookup is added.
The server pays only scalar category writes at existing checks. Verify stale
captured edits are durably rejected/retriable by identity, while a fresh later
capture succeeds. Unknown lower-level value/grant/primitive failures remain
unavailable until explicitly classified; this does not complete admission.

Text-counter classification verification (2026-11-11): mixed object preparation
now propagates text version conflict/counter capacity categories through history
to composed admission. A stale text capture produces a durable rejected receipt;
exact retry returns it, and a fresh later capture succeeds. The saturated-counter
fixture explicitly checks capacity on a changed selector and none on a successful
no-op selector with another changed primitive. All 71 selected tests pass: composed
owner 11, mixed assignments 20, intent/history adapters 16, native history 24.
Affected server/target/transport binaries built at `-j2`; evidence is in
`tmp/server-client-verification/workspace-authoring-text-admission/` with build
logs under `workspace-authoring/build-text-*.log`. No performance claim is made.
Primitive slot/value checks, text value/native resolution, grant validation and
source/retention categories still require classification; peer writes remain off.

Primitive-counter admission work order (2026-11-11): reuse the existing indexed
primitive counter staging pass for conflict/capacity classification, both directly
and when composed with text. Inputs remain bounded typed batches and version
rows; outputs remain atomic prepared tokens plus scalar failure category. No
additional capture, traversal or allocation is introduced by classification.
Success sets none; stale versions conflict; exhaustion/table capacity remains
unconsumed. Verify saturated slots, stale captures and mixed-field atomicity with
existing independent-profile fixtures. Native values/schema/grants remain pending.

Primitive-counter classification evidence (2026-11-11): existing primitive
counter staging now emits conflict for stale versions and capacity for exhausted
counters/full retained tables. The direct propset and mixed-field entry points
both propagate the category, preserving diagnostic-only callers. Tests assert
capacity and successful no-op behavior for saturated primitive slots, plus
conflict propagation and unchanged mixed primitive/text values for stale captures.
100 selected cases pass: primitive assignments 28, mixed assignments 21, owner 11,
adapters 16, history 24. Server/target/transport builds pass at `-j2`.
Evidence: `tmp/server-client-verification/workspace-authoring-primitive-admission/`
and `workspace-authoring/build-primitive-*.log`. Initial build failure from an
unrelated helper signature edit was corrected before verification. The retained
requirements suffix remains unchanged. Native expected-value comparisons,
schema/grant validation and source/retention failures remain pending; no peer
mutation route has been enabled. No new data traversal or performance claim.

Schema/grant admission work order (2026-11-11): retain the existing trusted-grant
validation followed by client-selection validation. Host grant/binding failures
remain unavailable; invalid client payload/schema/extent/ungranted selections are
rejected. Propagate the category through direct primitive and mixed-field calls.
No duplicate grant scan or allocation is added; common success only writes scalar
status at existing phase boundaries. Allocation exceptions override semantic
status as capacity. Verify absent client grants durably reject, malformed trusted
grants remain unconsumed, and fixing host policy permits the same request to retry.
Native expected-value/source/retention classification remains separate.

Schema/grant classification evidence (2026-11-11): primitive admission and mixed
text preparation distinguish trusted grant validation from client payload/schema/
selection validation. Malformed host grants remain unavailable, while invalid or
ungranted selections reject. The owner test proves host-policy failure leaves the
request reusable, explicit denial commits a stable rejection, restoring permission
does not rewrite that receipt, and a new request succeeds. Primitive tests also
assert unavailable for malformed trusted ranges and rejected for absent grants.
101 selected cases pass: primitive 28, mixed 21, owner 12, adapters 16, history 24.
Three affected targets build at `-j2`; evidence:
`tmp/server-client-verification/workspace-authoring-grant-admission/` and
`workspace-authoring/build-grant-*.log`. Native expected-value/target results must
be expressed by core types rather than importing server policy into the core.
That boundary and source/retention classification remain incomplete; client writes
remain disabled. No GUI/GPU/install/user-project writes or performance claims.

Native field-result contract (2026-11-11): core mixed/primitive preparation
reports a scalar `FieldEditFailure` (none/value_changed/capacity/unavailable).
It contains no peer, receipt, profile or server policy. Existing expected-value
comparisons set value_changed; directly caught allocation failures set capacity.
The server maps those facts into conflict/capacity and alone persists rejection
receipts. Existing callers may omit the result. Input/output bounds, borrowed
prepared-token lifetime and atomic publication are unchanged. Reuse native
comparisons with no recapture or second value traversal; cost is scalar status
writes. Verify unchanged logical versions cannot conceal different native values,
that mixed outputs remain atomic, and the core imports no server headers. Target
resolution and non-allocation capacity diagnostics remain pending until classified.

Native value classification evidence (2026-11-11): core primitive/mixed-field
preparation reports `FieldEditFailure`; server-only conversion maps value_changed
to conflict. Existing contiguous/indexed primitive byte comparisons and localized/
StrRef comparisons supply the result. Direct allocation exceptions report capacity;
other failures remain unavailable. Native headers add no server dependency.
A composed-owner test deliberately changes native text without its logical counter
and confirms a durable, repeatable rejection. Primitive tests verify both indexed
and contiguous expected-value mismatches preserve native state and counters.
155 cases pass: core edits/text 52, primitive 29, mixed 21, owner 13, adapters 16,
history 24. The three requested targets built at `-j2`; the runtime-header change
required rebuilding 162 dependent steps. Evidence:
`tmp/server-client-verification/workspace-authoring-native-values/` and
`workspace-authoring/build-native-value-admission.log`. Target-resolution,
non-allocation resource quotas and source/retention failure classification remain
open; client writes remain off. No performance improvement is claimed and no
GUI/GPU, installation or user-project writes were performed.

Native target classification work order (2026-11-11): classify absent/stale full
owners and missing components at existing text-resolution and primitive-pool
checks. Core reports target_changed without admission policy; server maps it to
conflict. Original pool/schema-layout failures remain unavailable. No additional
owner/component lookup or traversal is added, and output staging remains atomic.
Verify stale owners after eviction durably reject new requests while old receipts
remain queryable; direct native tests must retain their invalid-layout behavior.
Resource quota/source/retention failures remain the next unclassified boundaries.

Native target evidence (2026-11-11): existing primitive pool checks now report
core target_changed only for absent/mismatched full owners and absent/dead component
entries; original schema/layout failures remain unavailable. Text resolution
propagates conflict for dead owners or absent declared components. Server mapping
persists a conflict receipt. New tests prove an evicted target's new request gets
a durable retryable-by-identity rejection and a missing primitive owner never
publishes counters. 157 selected cases pass: native edits/text 52, primitives 30,
mixed 21, owner 14, adapters 16, history 24. Build/test evidence:
`tmp/server-client-verification/workspace-authoring/build-target-admission.log`
and `tmp/server-client-verification/workspace-authoring-native-targets/`.
No GUI/GPU/install/user-project writes; quota/source/retention classification is
still incomplete. The retained requirements suffix remains byte-identical.

<a id="legacy-next-user-visible-delivery-normal-ui-name-edit"></a>

### Next user-visible delivery: normal UI name edit

The user asked whether editing was available; it is not. Prioritize one complete
normal-UI name edit through the shared typed authoring contract, without changing
the full goal or enabling unrelated mutation routes. Do not treat additional
helper tests as delivery of usable editing.

Observed gaps: BrowserConnection owns only browsing/views; the normal workbench
controls still invoke local mutation commands; transport readiness advertises
`can_edit=false`; assignment eligibility is server-local and the NWN profile has
no authored-text assignment declarations yet. Reuse the existing localized-string
control and profile declaration mechanism. No fixed ObjectTextField wire enum,
NWN-specific peer structs, local mutation shortcut or equipment path.

Implement in this order: profile-declared editable fields plus versioned capture
through a bounded generic request protocol; authenticated host-scoped capture/
apply/compensate dispatch to WorkspaceAuthoring with durable outcome reconciliation;
client pending/confirmed state in BrowserConnection; the existing localized-string
control driven by that state; normal undo/redo and peer refresh. Quota/source/
retention failure classification remains an admission prerequisite before enabling
the route, and is completed as part of this end-to-end path, not abandoned.
Explicitly own/create the edit store when authoring is requested; browsing alone
must not create one. First acceptance is an area/placed-object name, since the
current composed source owner supports resident CAF graphs; standalone document
coverage remains required later and must not be advertised as editable yet.

Done evidence: a normal control changes a server-owned name, both clients observe
the accepted value, SQLite durability precedes acknowledgment, native JSON drains
on checkpoint/shutdown, exact retry cannot apply twice, and personal undo preserves
unrelated edits. UI validation remains subject to the current headless-only limit;
do not claim graphical acceptance from headless evidence. Full editing coverage
and the remaining plan gates remain unchanged.

<a id="legacy-profile-name-declarations--implementation-contract"></a>

### Profile name declarations — implementation contract

Patterns/conventions: core.replication.TextAssignment and the existing optional
profile_text_assignments hook already compile sorted text IDs into TextBindings;
nwn1.authored_text owns read-side name selection. Extend that script and forward
the hook from nwn1.profile. Declare area_name, object_name, creature_first_name,
and creature_last_name using existing storage/schema fields. These are metadata,
not permissions: resident-CAF scope and peer grants remain separate admission.
No C++ NWN switch or implicit mapping from read keys to write IDs is introduced.

Input is four stable declarations, output is four compiled IDs per profile epoch.
Creature first/last names live in CreatureDescriptor TextRefs; other placed names
and area names use their existing intrinsic storage. Resolve only on explicit
selection, using full generation-checked ObjectHandles; no native pointer escapes.
Cost is four cold metadata rows and existing bounded batch resolution/capture.
No measured performance claim. Simplification reuses existing declaration and
capture paths rather than creating a name-edit opcode. Done: load the real profile,
compile declarations, resolve area/item/creature fields, and compare authored
capture against existing generic read records on fixtures. Invalid declarations
continue to reject atomically through existing validation. This is discovery
input for the forthcoming peer route, not proof of client editing.

<a id="legacy-typed-intent-peer-codec--implementation-contract"></a>

### Typed intent peer codec — implementation contract

Tier 2 continuation of the normal UI name edit. Patterns/conventions: existing
`workspace_intents.cpp` validation and RNWI identity encoding, `protocol.hpp`'s
64 KiB message cap, and staged batch publication in adjacent view codecs. The
current owner consumes WorkspaceIntent directly; reuse its exact representation
rather than introduce another per-widget operation or a JSON translation.

Architecture decision/component: extend workspace_intents.hpp/.cpp with plural
encode/decode functions (0..8 messages, matching output spans). RNWI version 1
uses the existing little-endian identity bytes. Inputs/outputs own all columns;
string_view borrows last only for the call. Decoding validates version, lengths,
counts, booleans, exact exhaustion, and the existing semantic shape before any
output publication. No schema lookup, native lookup, grant inference or mutation
occurs here. Full ObjectHandles remain required for later generation checking.

Data/cost: Linux owner-thread GNS accepts at most 65536 bytes per message; indexed
primitive columns and localized before/after strings are contiguous. Existing
limits remain 128 field groups, 16384 primitive elements, 128 text selectors,
16 owners, 16 KiB per string. The wire adds a stricter 64 KiB encoded-message
limit; it does not reduce the host-only 4 MiB canonical identity limit. Reject
larger atomic edits before send; do not silently split transactions. ASSUMPTION:
ordinary inspector changes contain one/few fields, not full-array replacement —
affects only the initial peer size cap, not host admission. No traffic frequency
measurement exists yet. Encoding/decoding scans the actual columns and stages at
most eight bounded messages; allocation follows checked counts and remaining
bytes. Existing overlap validation remains bounded quadratic in <=128 groups.
No timing improvement is claimed.

Implementation map/build sequence: extend existing codec and add adversarial and
roundtrip cases to server_workspace_intents.cpp; build the existing targets test
at -j2, run the adapters cohort headlessly. Data flow: typed client intent ->
validated RNWI -> decoded owned intent -> existing trusted host admission (host
routing comes next). Simplification: retain one encoder and one shape validator
for identity and wire; no chunk assembler or second editor protocol. The common
case is an assignment, compensation has its own smaller payload. Bad/truncated/
oversized/version-mismatched input rejects the entire output batch unchanged.

Done for this component: exact receipt identity survives mixed/indexed/undo wire
roundtrips; invalid lengths and bools reject without partial output, including a
valid first row followed by invalid second row. Peer routing, editable discovery,
UI integration and full editing acceptance remain unfinished.

<a id="legacy-typed-intent-wire-and-profile-name-evidence"></a>

### Typed intent wire and profile-name evidence

Implemented encode/decode_workspace_intents using the same RNWI v1 bytes as
receipt identity. There is no separate widget protocol or roundtrip decoder in
the encoder. Peer encoding stops at 64 KiB; decoding checks counts against both
semantic limits and remaining bytes before allocation and publishes batches only
after every request validates. Host-only receipt identity retains its larger cap.
Added real NWN profile text_assignments declarations for area/object and creature
first/last names. These are not grants and do not enable client writes.

Verification: build-profile-names.log completed the targets test build at -j2.
`tmp/server-client-verification/workspace-profile-names/` records 39 executed,
passing tests: authored records 7, text bindings 11, intents/history adapters 21.
Coverage includes mixed/indexed/compensation wire identity, every truncation of a
representative frame, invalid headers/counts/booleans/trailing bytes, exact 65536
byte acceptance and one-byte-over rejection, atomic batch output preservation,
and declared native-name capture equivalence with existing profile read records.
The previous workspace-intent-wire run also passed all 21 adapters tests.
No GUI, GPU, install or user-project runs; no peer mutation dispatch yet. No
performance claim is made. The authenticated capture/apply/outcome route and
normal inspector pending/confirmed integration are the next implementation work.

Self-check: bounded plural transforms reuse existing encoding/validation and
profile declarations; no new live identity, native pointer protocol, per-widget
opcode or implicit authority was added. Input errors reject atomically. Full
end-to-end editing remains incomplete and this is not an editing acceptance gate.

<a id="legacy-authenticated-typed-intent-dispatch--implementation-contract"></a>

### Authenticated typed-intent dispatch — implementation contract

Tier 2 continuation. Patterns: transport_gns.cpp process_workspace already binds
workspace streams to authenticated connections and sends durable outcome replies;
WorkspaceAuthoring accepts typed grants and resolves receipts before live state.
Extend those paths, not the legacy fixed text operation route. Input is one RNWI
frame (<=64 KiB), output the existing correlated WorkspaceOutcomeReply. Dispatch
only after authentication, dependency readiness, store identity and connection's
stream match, and send-queue headroom. No write privilege follows from a browser
subscription. An explicit trusted host batch installs owned field grants for up
to eight peers; changes replace grants atomically and empty selections revoke.
Each grant binds the current stream/world/schema epoch; session revocation still
closes the connection. Malformed wire rejects without touching store/native data.

Component/ownership: add a WorkspaceAuthoring borrow to Transport, attach only to
the exact already-initialized store/catalog/views/transport owner before peers
connect. Owned per-peer primitive/text selections live with the connection and
are released on disconnect. Copy grants after validating all peers and using the
existing typed capture validation; no extra permission engine. The host remains
responsible for choosing grants. Capture/discovery requests and production grant
issuance are subsequent work; default application startup remains read-only until
admission classification and those routes are complete.

Cost/platform: existing Linux GNS owner thread, <=8 peers, <=128 selectors per
partition and existing <=16-owner native validation; cold grant replacement copies
bounded contiguous rows. Normal assignments decode once then use existing durable
prepare/commit/publish. Queue pressure disconnects before accepting new work; a
post-commit send failure is recovered by existing exact outcome queries. Unknown
preparation/storage failure remains unconsumed and reports unavailable; fenced
owner stops the transport rather than acknowledging uncertain publication. No
latency claim. ASSUMPTION: explicit host grants are infrequent compared with reads;
no measured peer-edit distribution yet. No native pointers cross the wire.

Implementation map: transport_gns.hpp/.cpp (attachment, owned grants, RNWI
dispatch); workspace_authoring.hpp/.cpp (exact attachment validation); connected
WorkspaceAuthoring fixture tests (wire stream open, accepted edit, retry, denial,
undo, durable query). Simplification reuses the existing outcome and stream
protocol and native admission; no new response envelope, identity map or second
history implementation. Build server/transport targets at -j2, run headless
connected fixtures sequentially with the existing 60s process bounds. Done here
requires actual GNS requests to mutate only a granted field, preserve exact retry,
and reject another peer's stream. It is not completion of editable UI or general
peer-write enablement; outstanding production gates remain explicit above.

<a id="legacy-authenticated-typed-intent-dispatch--evidence"></a>

### Authenticated typed-intent dispatch — evidence

Implemented explicit authoring attachment with exact native-owner validation,
atomic trusted host grant batches, owned per-connection selections, and RNWI
transport dispatch to WorkspaceAuthoring. No production attachment/grant policy
has been enabled and readiness still advertises read-only. No permission is
inferred from browsing. Existing stream identity, outcome query/retry and queue
headroom paths are reused. Disconnect releases grants; a fenced authoring owner
stops the transport. Semantic rejection is durable through the owner; unavailable
preparation remains unconsumed. Remaining classification/discovery/UI gates are
not waived by this explicit host integration surface.

Actual GNS tests proved: a granted name edit commits before its reply while native
JSON remains at the previous checkpoint; exact retry leaves commit sequence
unchanged; personal undo restores the name; another peer cannot submit/query its
stream; grant revocation denies new edits but preserves old receipt lookup; absent
grants deny; a malformed second grant leaves the first grant unchanged. Additional
admission coverage verifies dependency readiness, foreign store rejection and a
truncated frame cannot consume the valid next sequence or modify the object.
These peers issue frames directly; this is not client inspector acceptance or
proof of presentation-subscription refresh.

Builds: workspace-authoring/build-peer-dispatch.log (server and transport tests),
build-peer-admission.log (added test), both -j2 and successful. Evidence directories:
workspace-peer-dispatch: 57 executed passing tests (2 new peer, 2 publication,
14 owner, 39 transport/startup). workspace-peer-admission: all 3 peer tests pass,
including the added readiness/framing test; production sources unchanged between
these runs. Tests ran sequentially with external 60s bounds and loopback approval.
No graphical/GPU or user-project tests. No measured latency claim.

Self-check: input/output and bounded owned lifetime are explicit; host-only grants
and wire fields remain separate; batch grant publication is atomic; errors do not
silently become accepted edits. Existing canonical identity is currently computed
once for reply correlation and once inside owner acceptance; this is bounded by
64 KiB and is a known removable duplicate when joining the capture/reply API,
not a claimed performance improvement. Next: peer editable-field discovery and
versioned capture, then BrowserConnection pending state and the normal inspector.

<a id="legacy-details-to-assignment-metadata--implementation-contract"></a>

### Details-to-assignment metadata — implementation contract

Tier 2 continuation preserving the existing inspector arrangement. Inspection
shows Details already projects profile-owned read keys, but those keys are not
write IDs. Add an optional fifth Details binding column: a declared assignment
name (empty for rows without supported authoring). nwn1.authored_text derives it
from the actual native row storage/schema/member, never label or resource name.
Only its four declared name destinations are exposed now. This string is a
selection hint, not a grant; named capture must still resolve through TextBindings
and the connection's explicit permissions. Other profile presentations may omit
the column and keep all four existing roles/columns unchanged.

Patterns/reuse: information_records.smalls already declares flexible typed
columns; workbench_text.cpp resolves installed names to manifest column offsets;
ObjectDetailsSnapshot owns a contiguous text buffer. Extend those existing data
paths, not the UI layout or wire envelope. Store an 8-byte PropertyTextSlice per
row pointing into that snapshot buffer, not a heap string or native pointer.
Input <=128 visible rows/16 owners, names 0..256 UTF-8 bytes without NUL; a nonempty
assignment requires a positive text read key. Invalid metadata rejects the entire
snapshot without replacing the prior UI. Native/local rows keep empty slices.

Cost: one bounded string column during Details capture/transfer plus up to 32 KiB
of names and 1 KiB of slice offsets per full 128-row snapshot; typical name rows
are few (fixtures cover area, item and creature). No runtime frequency or latency
claim. Column lookup remains once per binding; row projection is linear. The
profile script is the only place with NWN storage names. The client still owns
sections, labels, popup/control arrangement and input handling.

Implementation map: nwn1 authored_text/information_records scripts, toolset.ui
binding, tools/ui/smalls_object_properties.hpp slice, workbench_text.cpp adapter,
server authored-record tests and client workbench-text tests. Add the existing
CPU workbench-text suite to the browser test target to verify this path without
rendering. Simplification: reuse the existing read-record metadata for field
selection rather than introduce a second discovery inventory or hardcode mappings
in C++. Done: real profile names resolve to the same native destinations; existing
sections/values and alternate four-column profiles are unchanged; copied metadata
outlives received pages; malformed metadata fails atomically. Versioned named
capture and UI submit state still follow; this alone enables no editing controls.

<a id="legacy-details-to-assignment-metadata--evidence"></a>

### Details-to-assignment metadata — evidence

Implemented the optional named assignment column in the real NWN Details producer,
installed toolset binding and client snapshot adapter. ObjectDetailsRow stores an
owned-snapshot text slice; no layout, control arrangement, native destination or
write permission is supplied over this metadata. Four-column alternate profiles
continue to work. Only the four declared names are advertised; module names and
unsupported text destinations retain empty assignment hints.

Verification: client, browser test and workspace targets test builds completed at
-j2. Initial build exposed a missing native Details-builder source in the newly
extended headless test target; added that existing source. Initial tests caught a
second four-column loader cap; corrected it to permit five Details columns while
values remain four. Both failures are retained in build-assignment-metadata.log
and workspace-assignment-metadata evidence rather than overwritten. Final builds:
workspace-authoring/build-assignment-metadata-fixed.log and
build-assignment-metadata-loader.log. Final evidence directory
workspace-assignment-metadata-fixed has 56 executed passing tests: workbench text
38, authored records 7, text bindings 11. The client linked; it was not launched.
No GUI/GPU acceptance is claimed.

Tests cover existing section/value arrangement, four-column alternate profiles,
non-NWN assignment names, owned metadata after incoming pages are released,
malformed/oversized names and non-text hints rejected without replacing the prior
snapshot, real item capture parity, and name hints for every supported Details
object type. Native/local rows have empty assignment slices. No latency claim.
Self-check: existing batch record transform and text arena reused, output remains
atomic, name limits and ownership explicit, no C++ NWN field mapping or implicit
grants. Remaining work is versioned capture by these declared names, inspector
pending/confirmed submission and production grant policy; editing is not enabled.
The previous separate discovery-inventory idea is unnecessary for this first
path: Details already supplies the named selection hint. The server will resolve
it against TextBindings and check the peer's explicit field grant on capture.
