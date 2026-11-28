# Live native-file checkpoint scheduling

Tier 2, initial scheduler and live-host publication verified on small and real
large documents. Latency distributions and Windows acceptance remain open.
This supplements [the current server plan](server-client-plan.md). It does not
change when an edit becomes durable: acknowledgment still follows its compact
SQLite commit. Native JSON is the materialized, version-control-facing copy.

## Frame and observed data

Before this change, the host closed authoring at shutdown without periodically
invoking `checkpoint_workspace_authoring`. Long-lived servers retained a journal
tail and dirty source documents until another prerequisite or shutdown flush.
The required output is periodically refreshed native JSON without serializing a
whole document inside every edit's prepare/commit/publish interval.

Observed boundaries:

- `WorkspaceAuthoring::State::Document` already stores a dirty flag, root, catalog
  slot and source path. At most `workspace_file_limit` (16) documents are adopted.
- Acceptance publishes source-preserving checkpoint updates, then marks changed
  documents dirty. Ordinary browsing does not create the workspace database.
- `State::checkpoint` reads all dirty documents, encodes their complete source
  bytes, prepares catalog publication, stages the complete cut in SQLite, drains
  files and publishes new baselines. It verifies files and commit cuts coincide.
- An outstanding browser publication acknowledgment prevents another publication.
  The current error-string result is not a suitable scheduling signal.
- `tools/server/main.cpp` owns a serial polling loop and sleeps for 2 ms when no
  messages arrive. No script, native mutation or competing SQLite writer may
  interleave an authoring operation.
- Multi-megabyte areas are real inputs. A checkpoint may serialize several of
  them, hash them and perform filesystem and SQLite I/O. An idle network poll is
  not evidence that such work fits a frame budget.

The common scheduling input is a clean workspace or a dirty workspace whose
deadline has not arrived. Document flags are volatile; identity, schema and source
ownership remain stable within the current authoring lifetime.

## Decision and cost

First implement coalesced **synchronous cold checkpoints between polls**, using
the existing whole-workspace committed-cut operation. Do not claim background
execution or a hard network-latency bound. This preserves current transaction,
recovery and source-conflict rules without adding cross-thread native borrows or
a second SQLite owner. Plan B, if measured poll stalls are unacceptable, is a
separately designed frozen-source encoder/drain pipeline; do not silently move
the current checkpoint onto a worker thread.

ASSUMPTION: a 5-second quiet period and a 60-second dirty-age threshold are useful
initial materialization defaults — affects only when durable edits reach JSON.
These are policy choices, not measured optimal values or durability guarantees.
The dirty-age threshold prevents endless debounce under continuous edits, but
publication backpressure can defer either trigger. No automatic VCS commit.

On the existing Linux/Windows x86-64 owner thread, each scheduling poll examines
at most 16 contiguous document flags and scalar clock/cut state. A due checkpoint
pays the existing encoding, hashing and disk costs for the complete dirty batch.
No throughput or latency improvement is claimed. Instrument checkpoint elapsed
time and bytes in the implementation evidence before enabling any tighter claim.

## State and transform contract

One host has one authoring lifetime and committed cut: scheduling is a documented
singleton coordinator over the existing batch checkpoint transform.

| Boundary | Input | Output and ownership | Invalid/deferred behavior |
|---|---|---|---|
| Scheduling observation | monotonic host time in ms; current commit cut; up to 16 dirty document flags | owner-held first-dirty time, last-change time and observed cut | time regression rejects without publishing; clock value zero is valid |
| Eligibility | dirty state, quiet/age deadlines, existing publication barrier | typed clean/waiting/deferred/due decision | barrier defers without diagnostic spam, serialization or DB queries |
| Checkpoint | all dirty sources at the current committed cut | existing staged bytes, source files, catalog publication and baseline update | preserve existing conflict, disk failure and post-staging fence rules |
| Completion | successful current cut | clear scheduling timestamps; subsequent new edits start a new dirty interval | failure does not pretend files are current or reset dirty age |

Use an explicit active flag or optional state rather than time-zero sentinels.
Compute elapsed durations by checked monotonic subtraction, not overflowing
deadline additions. No persistent scheduler metadata is necessary; recovery
already reconstructs authoritative source state from the durable journal.

Observe committed activity conservatively: a changed committed cut resets the
quiet timer only while dirty documents exist. `WorkspaceStore::commit_operations`
sets `changed` from nonempty operation bytes and advances the cut only when
changed; unchanged operations cannot mutate history. Rejected/unconsumed requests
must not postpone a flush. Preserve and test that no-op/cut contract rather than
introducing an additional edit counter. Bootstrap/manual checkpoint completion
resets the schedule separately.

## Implementation map and data flow

- `lib/nw/server/workspace_authoring.hpp/.cpp`: add a typed scheduling result and
  owner-held clock state; reuse `barrier()` and `checkpoint()` directly. Expose
  one singleton maintenance entry that receives time explicitly for deterministic
  testing. Successful manual/bootstrap checkpoints must reset scheduling state
  too, so the following edit receives a fresh quiet interval.
- `tools/server/main.cpp`: after polling/admission, invoke scheduling only when
  authoring is initialized. Browsing alone remains journal-free. Handle typed
  waiting/deferred results without treating them as errors. Real failure follows
  the existing host recovery/fencing policy and reports pending durable edits.
- Existing workspace authoring tests: use supplied timestamps, without sleeps,
  to exercise eligibility and actual source checkpoint behavior.
- Actual-host tests: verify files change while the server remains alive, edits
  continue afterward, and two clients receive catalog patches through normal
  dispatch. Preserve the existing crash-before-checkpoint test as a separate
  controlled scenario; do not weaken its unchanged-source assertion.

Do not pass object pointers across a thread boundary. The current ObjectHandle
lookups and prepared-source ownership remain inside the existing checkpoint
operation. No new pointer-heavy hot path, generic task scheduler, per-peer timer,
per-document transaction or protocol version is required.

## Simplification pass

Reuse the already staged source updates and complete-cut checkpoint; do not build
another serialization or recovery system. Check scalar readiness before encoding.
Do not scan the filesystem to discover dirty work or query SQLite every poll.
Keep one timer for a whole committed batch rather than independent file timers,
which would need new partial-cut semantics. Defer worker-thread machinery until
measurements justify its ownership and publication complexity.

## Acceptance gates

- Clean/no-authoring polls perform no source writes or database creation.
- Several edits within the quiet window materialize once at the latest cut.
- Continuous real edits eventually reach the dirty-age trigger; no-op/rejected
  traffic does not indefinitely postpone checkpointing.
- Pending catalog acknowledgment defers safely; acknowledgment resumes eligibility
  without restarting the dirty-age interval or consuming an edit sequence.
- Clock regression and near-maximum timestamp cases have explicit tested behavior.
- Successful checkpoint permits later edits and personal undo without resetting
  field versions; normal two-client publication dispatch remains operational.
- External file conflicts and disk/SQLite failures preserve durable recovery data;
  post-staging uncertainty fences the owner through existing behavior.
- Shutdown still flushes regardless of scheduling deadlines.
- Record checkpoint bytes and elapsed time for a small document and a real large
  area. Distinguish observed pause from a guaranteed upper bound; Windows remains
  unverified until run there.

Automatic VCS commits, a file-watcher merge policy and background native graph
serialization are outside this design. Their absence does not weaken compact
autosave durability.

## Implementation evidence — 2026-11-15

`maintain_workspace_checkpoints` now owns monotonic polling and quiet/age state,
returns clean/waiting/deferred/checkpointed, and delegates due work to the existing
complete-cut checkpoint. Successful manual checkpoints reset dirty timing. The
normal server loop calls it after transport/admission only for initialized
authoring. Failure uses the existing host recovery reporting path.

`checkpoint-scheduler` records 23 passing authoring/scheduler checks, including
coalescing, no-op traffic, continuous edits, zero/near-maximum clock values,
regression rejection, manual reset and two-peer publication backpressure. The
actual-host inventory SIGKILL/restart regression also passes with scheduling
enabled. Build at `-j2` passes. These checks do not establish an actual host's
5-second live-file publication or its pause distribution; add that acceptance
and the small/large-document elapsed-time measurements before closing this issue.

### Actual-host publication check

Tier 1 verification: share the inventory crash fixture with an explicit second
scenario that keeps pumping the connected client until the exact expected native
JSON appears, asserts the child is still running, then kills/restarts it. Keep
the original immediate-kill scenario and its byte-identical pre-checkpoint source
assertion. Record observed wait and file bytes; the wait includes scheduling and
is not checkpoint execution latency. Existing ten-second fixture timeout bounds
this acceptance test, not production I/O. No configuration or production behavior
changes are needed for this check.

Result (2026-11-15): `checkpoint-live-host` passes both the new live-publication
case and the original immediate-crash case. The running server published the
exact expected 17,385-byte JSON in an observed 4,996 ms after acknowledgment;
the client remained connected and pumping. The test then killed/restarted the
server, recovered the expected placement with a changed live container handle,
and compared final source JSON. The immediate-crash case still proves recovery
while pre-checkpoint source bytes remain unchanged. Build, formatting and diff
checks pass. This single timing sample measures schedule-plus-I/O wait, not the
owner-thread checkpoint pause or a latency guarantee. Large-area measurement,
actual-host editing after publication and Windows runtime checks remain open.

### Continue authoring after live publication

Tier 1 acceptance extension: after the first scheduled file publication, close
the invalidated root, reacquire the catalog root and inventory page, capture the
current placement and commit a second move through the same connected authoring
stream. Wait for a second exact native JSON publication while the child is alive,
then retain the existing restart comparison. This tests normal publication ACK
processing, fresh scope grants and scheduler reset without introducing APIs or
reusing stale view handles. Cost is one further quiet interval in the live-host
case; the immediate-crash case remains unchanged.

Result (2026-11-15): `checkpoint-continued-host` passes the extended live-host
case and the immediate-crash regression. The connected client reacquires root
and page subscriptions after publication, captures x=2, commits x=3 on the same
authoring stream and observes a second exact source publication while the host
remains alive. Restart and clean shutdown preserve x=3 and all unrelated JSON.
Build, formatting and diff checks pass. This closes continued-edit host acceptance
for this placement scenario; large-area execution latency and Windows checks
remain open.

### Measure cold checkpoint execution

Tier 1 instrumentation: time only nonempty checkpoints with steady_clock, starting
before dirty enumeration and ending after file/catalog/baseline publication and
clean-source release. Accumulate encoded byte count in the existing digest loop.
Emit one server log line per completed checkpoint with cut, document count, bytes
and elapsed microseconds. No timer/log is added to scheduler clean/waiting polls.
Retain those lines as actual-host test properties before its restart truncates
host.log. This is measurement, not an optimization; the full owner-thread interval
is the quantity of interest. The largest available real area is z_loot_gen.caf.json
at 4,291,754 bytes; originals must remain unchanged when measuring it later.

Small-document baseline (2026-11-15): `checkpoint-execution-baseline` passes the
connected two-edit publication/restart scenario. Its two one-document checkpoints
encoded 17,385 bytes each and reported 1,076 us and 1,332 us for the full measured
checkpoint interval. Observed first publication wait was 4,998 ms, including the
quiet delay. These are two Linux host samples, not a distribution or upper bound;
no optimization or large-area extrapolation is claimed. Test XML retains the
server timing lines. Build, formatting and diff checks pass. Real large-area and
Windows measurements remain open.

### Real large-area host measurement

Tier 1: z_loot_gen has four tiles and nine stores; its 4,291,754-byte source
contains extensive store inventories, not a dense tile grid. Add an opt-in test
using the existing ROLLNW_WORKSPACE_CORPUS convention. Copy only that CAF into
the isolated host fixture's native module, edit one root integer variable, wait
for exact checkpoint JSON and record server timing. Verify the original source
bytes afterward. No original-module writes, project-wide copies, rendering or
HAK downloads. UUID bootstrap may update the isolated copy; compare each complete
checkpoint to the post-bootstrap source with only the intended variable changed.
Missing installed dependencies or admission limits must fail visibly, not reduce
the document to a smaller synthetic workload.

Real-area baseline (2026-11-15): the pending orchestration returned exec session
97655; polling that same session confirmed successful completion, without a
duplicate launch. `checkpoint-real-large` passes both root-variable commits,
exact post-bootstrap JSON comparisons and unchanged original bytes. The source
CAF is 4,291,754 bytes; each checkpoint output is 7,453,903 bytes. Measured full
owner-thread checkpoint intervals are **37,396 us and 34,101 us**. This includes
encoding, hashes, SQLite/file publication and clean-source release, not the
five-second scheduling delay. No source reduction or synthetic replacement was
used. Build, formatting and diff checks pass.

Output expansion is primarily formatting: the source uses two-space indentation,
while `encode_workspace_json` explicitly writes four spaces. UUID bootstrap also
adds durable identities to the isolated copy. No formatting policy was changed
for this measurement. Content preservation does not imply byte/whitespace
preservation, and this distinction matters for version-control diffs.

These two samples demonstrate a real roughly 34–37 ms owner-thread pause; do not
describe the scheduler as nonblocking or suitable for a strict sub-frame gameplay
latency budget. Coalescing removes per-edit file work but not this periodic pause.
Further work must establish the required latency budget and distribution before
choosing frozen-source/background encoding or partial-drain machinery. Windows,
many-dirty-document worst cases and disk-pressure distributions remain unverified.

### Phase attribution before optimization

Tier 1 measurement refinement: add steady-clock cuts after source encoding/frozen
baseline preparation, catalog publication preparation plus digest proofs, SQLite
staging, and file drain. Report interval microseconds alongside total; final
publication/source release is the remainder. Preserve the same failure/fencing
paths and perform no optimization in this step. Re-run the isolated real-area
case before deciding which duplicated work or concurrency would matter. Cost is
four extra clock reads only for actual nonempty checkpoints, with one existing
log record extended; clean/waiting scheduler polls remain unchanged.

Phase baseline (2026-11-15), `checkpoint-real-phases`: real-area acceptance and
all 23 authoring/scheduler checks pass. Two 7,453,903-byte checkpoints report:

| Cut | Total us | Encode/frozen baseline us | Publication prep/proofs us | SQLite stage us | File drain us | Publication/release us |
|---|---:|---:|---:|---:|---:|---:|
| 2 | 34,170 | 8,473 | 3,093 | 6,142 | 12,772 | 3,689 |
| 3 | 47,884 | 9,536 | 3,115 | 8,692 | 21,321 | 5,219 |

Stage plus drain accounts for the largest observed portion. These two samples
are not stable percentiles; the higher second sample is retained, not discarded.
No optimization was applied. Removing a repeated in-memory digest alone would
not remove the observed blocking durable I/O. Do not weaken recovery/source
conflict checks to obtain a smaller timing number. A future asynchronous drain
requires a frozen committed cut, explicit source ownership and failure handling,
not merely running the current owner-thread function on another thread.
The corpus path is set only in the ignored local evidence runner when the explicit
checkpoint-large group is selected, allowing the established approved runner
command to be reused. The production test stays opt-in via the environment.

### Full dirty-document batch acceptance (Tier 1)

Patterns and data: `WorkspaceAuthoringTest` already builds isolated native CAF
files and drives admission/checkpoint APIs; `workspace_file_limit` and catalog
retention both permit 16 documents. Extend that fixture with a document-count
hook (default one), preserving existing tests. Inputs are sixteen one-tile areas
with one named item each; output is sixteen complete files at one committed cut.
The ordinary case remains the existing single-document fixture.

Architecture/implementation: write all fixture files before constructing its
StaticDirectory, load roots through the existing batch API, then submit one
16-field text batch. At the quiet deadline, compare every full JSON document
against its original with only the intended name changed; before that deadline
require unchanged sources. Verify files_sequence reaches the accepted cut and
the following scheduler poll is clean. Invalid admission fails the test loudly.

Cost/platform: Linux CPU-only fixture, bounded linear work over 16 small files;
no production allocation/layout changes or latency claim. Simplification: reuse
existing owner, store, serializers and scheduler rather than a new host harness.
Fixture-owned roots/selections live through teardown. Build with -j2, run this
test and existing scheduler coverage, then record evidence. This establishes
batch correctness, not large-document throughput or filesystem-wide atomic
visibility to external readers. Windows and 16-large-area timing stay open.

Verification (2026-11-15): `checkpoint-full-batch-bounded` passes all 24
authoring/scheduler checks, including the full 16-document case. The first
fixture attempt exceeded the independent four-resource catalog request cap;
loading in bounded four-resource batches fixes the fixture without changing
production limits. Every source is unchanged before the deadline and every full
JSON document matches the intended change afterward, with files_sequence at the
accepted cut and the following poll clean. `checkpoint-batch-fixture-regression`
passes all three inventory peer and two inventory authoring tests sharing this
fixture. Build uses -j2. No production behavior or protocol changed. Large-area
batch latency, filesystem failure distributions and Windows remain unverified.

### Scheduled failure acceptance (Tier 1)

Reuse the 16-document fixture and existing SQL-abort injection. The input is an
accepted text batch followed by an external byte change to the last destination,
or a SQLite pending-files insert failure. Output must be an explicit failure,
unchanged scheduler result, fenced owner, and preserved committed cut/recovery
data. For the external conflict, verify every file before recovery; explicitly
restore the fixture baseline and reopen storage to finish the durable pending
cut, checking all intended JSON afterward. No automatic merge is introduced.

The transform reuses full-batch drain preflight and startup pending-file recovery;
no new production APIs, states or allocations. Cost is bounded test-only reads
and writes of 16 small Linux files. Success proves scheduler error propagation
and retained durable publication, not races with uncooperative concurrent writers
or physical disk-full behavior. Run focused scheduler/authoring checks.

The initial failure test observed metadata preflight rejecting an altered size
before staging (no pending batch or fence). Refine the digest/recovery case to
preserve source size and modification time while changing bytes, so it exercises
the stronger pending-file digest preflight. This models a metadata-preserving
external rewrite and must not rely on timestamps as proof of unchanged content.

Verified (2026-11-15), `checkpoint-digest-conflict`: all 25 scheduler/authoring
checks pass. A same-size, same-timestamp rewrite of the last of 16 dirty files
is rejected by digest before any replacement; the diagnostic identifies the
conflicting resource. Catalog generation and files_sequence stay unchanged,
the full pending cut remains durable, and the owner is fenced. Explicit fixture
baseline restoration followed by storage reopen publishes every expected JSON
document and clears the pending cut. The existing SQLite insert-abort test now
uses scheduled maintenance and confirms unchanged output status, source bytes,
accepted native value and retained history. No production semantics changed.
Build, clang-format and diff checks pass. Physical disk-full and real platform
failure distributions remain unverified.

### Actionable metadata conflict diagnostics (Tier 1)

Observed input: a changed source is rejected in catalog publication preparation
before durable staging, but the primary error omits its path. Supply the catalog
resource path and, for size mismatch, expected/actual bytes. Preserve error_context
before exception unwind. Reuse existing filesystem probes; format only on failure
(no added successful-path I/O or string allocation). Missing/nonregular sources
and timestamp drift remain explicit rejections, with no automatic conflict merge.

Modify browser_catalog.cpp and the existing scheduler fixture. Verify a source
size change reports its resource and sizes, leaves source/commit cut intact with
no pending stage or fence, and an explicitly restored baseline can checkpoint on
the next poll without restarting the quiet interval. Linux CPU tests only; no
new protocol, profile-specific rule or presentation layout.

Verified (2026-11-15), `checkpoint-conflict-diagnostics`: all 26 scheduler/
authoring checks pass in bounded test batches. The primary size-conflict message
contains the logical resource path and expected/actual byte counts; no breadcrumb
parsing is required. Explicit source and timestamp restoration allows the next
poll to finish the accepted cut without a fresh debounce interval. Nonregular
file and modification-time failures also identify the resource; these two new
message branches have not been independently fault-injected here. Build and
format checks pass.

### Current-cutover measurement follow-up (Tier 1, 2026-11-22)

Reuse the optional large-area measurement; no new CI cases or production changes.
The first run passes, but a repeated run exposes stable-read rejection when the
polling fixture overlaps atomic checkpoint replacement. Retry only the file-read
observation until the existing deadline; parse errors still fail immediately and
the last read diagnostic accompanies timeout. The output must still equal the
complete expected JSON, with the corpus source unchanged. This removes a test
race rather than weakening the server's stable-read contract. Cost is at most
the existing 15-second bounded polling window; no throughput claim.

Verified follow-up: transport test rebuilt at -j2; diff/format checks pass.
`tmp/server-client-verification/checkpoint-observation-fixed/` passes the repaired
optional test (two checkpoints, exact expected JSON, clean shutdown and unchanged
corpus). On this Linux Release build, AMD Ryzen AI 9 HX 370, /tmp is tmpfs:
checkpoint elapsed times were 36,594 and 40,761 microseconds. Earlier passing
`checkpoint-after-spellbook-cutover/` recorded 37,065 and 38,898 microseconds.
The failed repeat is retained in `checkpoint-after-spellbook-cutover-2-retry/`;
it exposed the file-observation race, not an accepted checkpoint corruption.
A preceding listener-open failure is recorded separately in
`checkpoint-after-spellbook-cutover-2/`.

Disk-backed run: set TMPDIR to the isolated
`tmp/server-client-verification/checkpoint-disk-tmp` directory on /dev/nvme0n1p2
(btrfs), leaving the original corpus read-only. The same test passed in
`checkpoint-observation-disk/`, with no skipped cases. Input was 4,291,754 bytes;
materialized output was 7,453,903 bytes. Server-thread checkpoint timings:

| Cut | Total us | Encode us | Prepare us | SQLite stage us | Drain us | Publish us |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 76,362 | 17,323 | 6,559 | 24,279 | 22,785 | 5,414 |
| 3 | 103,690 | 10,170 | 3,140 | 57,720 | 27,214 | 5,445 |

This establishes a real >100 ms synchronous owner-thread pause on the local disk,
not a maximum bound, CI estimate, cold-cache result or latency distribution.
Cache state was not controlled. Multi-large-document batches and Windows remain
unmeasured. Do not describe the current coalesced checkpoints as asynchronous or
suitable for a gameplay tick budget. A frozen-source encoder/drain design needs
explicit ownership/publication/recovery gates before changing the implementation;
these samples do not authorize an unsafe background borrow of live objects.
