> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-server-error-context-integration--design-2026-10-30"></a>

### Server error-context integration — design, 2026-10-30

Tier 2 corrective work after `a1b05858f`. User-reported failures identify no
resource, tile, path or expected/actual sizes. Seven server translation units
have independent throwing `require` functions; unwinding removes ERRARE frames
before their API catches run. This work repairs diagnostics, without changing
admission, persistence, wire status contracts or accepted inputs.

**Patterns & Conventions Found:** `util/error_context.hpp:19` owns a thread-local
RAII stack; `get_error_context()` formats live frames lazily. ObjectManager uses
ERRARE around reads and reports while frames remain alive. Existing error string
out-parameters are the public API; status-only wire protocols remain bounded.
`workspace_store.cpp` distinguishes StorageError from validation/file failures to
fence database access: retain that behavioral distinction. No new exception
hierarchy, logger, thread-local recorder or replacement result type is needed.

**Real data / cost / architecture:** inputs are existing bounded arrays of
catalog/resource requests, native area/object rows, wire bytes and pending file/
SQLite operations. Common case succeeds, changes only the linked live context
frames and the shared condition check, and does not format diagnostics. Failure captures owned text before
unwinding. Storage reads/writes and projection execute on their existing owner
thread on Linux; Windows filesystem branches must compile but runtime validation
remains unavailable. Strings referenced by ERRARE must outlive the frame; use
existing path_to_string with named local owners, never temporary string views.
Do not add credentials, SQL bound values, source dumps or complete packets.
ASSUMPTION: existing local diagnostic strings are consumed as human diagnostics,
not parsed contracts — verify tests and callers before changing them. Wire replies
retain typed statuses and existing bounded user-facing diagnostics.

**Component Design / batch contract / Implementation Map:** extend the existing
error_context utility with error_with_context(message) and require_with_context.
The former snapshots live context; already captured current frames are not
appended twice during propagation. The latter throws the existing runtime_error
with owned context at failure. Replace the seven local helpers and context-free
explicit throws in server catalog/files/projection/protocol/storage code. Add
ERRARE at API boundaries and resource/area/object/row/SQL boundaries; capture
third-party parse/filesystem failures while their operation frame is still live.
Boundary input remains the original batch; output is unchanged success data or an
owned diagnostic identifying the failing batch row and available identity/extent.
Atomic publication and storage fencing remain unchanged. Native handles identify
server object lifetimes; no new pointer traversal or data layout is introduced.
Protocol readers report offsets/counts/limits without copying payloads. File
operations report rejected paths and size limits. SQLite diagnostics include
operation/statement and result code, not bound values. Add regressions to existing
utility, browser, native/protocol and workspace-store targets; use the small
workspace target for utility tests to avoid an unrelated monolithic test build.

**Data Flow / Build Sequence / simplification:** live boundary and row frames ->
failure-site snapshot -> existing exception/false return -> existing API error
string -> local logs/tests. Formatting costs O(context depth + diagnostic bytes)
only on failure, plus comparison to suppress duplicate propagation frames; path
conversion cost is paid at filesystem boundaries. No latency improvement claimed.
First add/test shared capture and migrate helpers, then instrument concrete
operations and third-party boundaries, then verify focused and affected suites.
Keep statuses for status-only APIs; do not invent a diagnostic wire protocol or
turn expected failures into unbounded per-packet logs. Single file/database
operations remain existing singleton calls inside batch transforms.

**Done / falsification:** invalid path identifies its value; invalid area reports
resref/full handle and dimensions/actual tile count; malformed catalog tile reports
resource and index/coordinates; malformed wire reports batch/byte offset and bounds;
SQLite failure preserves statement/result/context through unwind and fencing.
Nested frames survive throwing and ordinary false returns, pop normally, and do
not leak into the next operation or another thread. Third-party exceptions retain
operation context. Existing publication/rollback/admission tests remain green.
Build at -j2, do not launch the desktop, and record exact remaining gaps. A changed
wire contract, lost fencing behavior or diagnostic containing secrets fails this
gate. Run simplification and final checks before checkpointing.

**Implementation / simplification:** the seven server-local throwing validators
now use the shared utility. Validation captures the live ERRARE stack into owned
text before unwind; false-return and third-party parser/filesystem boundaries
capture while their operation frame remains alive. Catalog requests identify
request/resource/offset/size; area capture identifies the full ObjectHandle,
resref, dimensions, expected/actual tiles, and failing tile index/coordinates.
Protocol diagnostics identify batch row, byte offset, remaining bytes and bounds.
File diagnostics retain the rejected path and OS error code. SQLite diagnostics
retain the operation, unexpanded SQL and result code; `StorageError` still fences
database failures without treating ordinary validation rejection as corruption.
Its existing distinction was retained rather than adding another error hierarchy.

Context formatting is lazy, propagation avoids repeating active outer frames, and
successful `sqlite3_step` calls return before constructing a statement frame.
Bound credentials/payloads are not added to context. Capture failures are reported
locally; malformed packet diagnostics use verbose logging. Persisted rejection
reasons keep their 512-byte bound and exclude the appended local context. Wire
layouts, typed statuses, file publication, transaction recovery and accepted input
ranges are unchanged. The catalog service now clears stale error text on success.
No changes to SQLite, path conversion policy, profile rules or the desktop UI.

**Linux verification, 2026-10-30:** production client/server and all five affected
test targets built at `-j2`; final build has no warnings. Headless results:

- Wire protocol: **75 passed**.
- Native targets/graphs/views/subscriptions: **101 passed, 2 optional CAF skips**.
- Storage/error-context: **33 passed, 1 optional private-project skip**.
- Browser/client adapters: **129 passed**.
- GNS integration, including independent peers: **42 passed**.

Total: **380 passed, 3 optional skips**.

Regression evidence covers nested exception unwind, ordinary false returns,
thread-local isolation and successful validation without formatting; malformed
GFF tiles and third-party JSON; resource extents; rejected paths, file-size bounds
and OS errors; truncated wire payloads; native area limits and atomic publication;
SQL failure/fencing without credentials; and bounded persisted rejection reasons.
The SQLite fixture's missing table is detected during statement execution, so its
assertion checks the captured SQL rather than assuming preparation must fail.
Old tests expecting bare strings now assert the unchanged reason and relevant
context values. Storage crash/fault/recovery and native admission tests pass.

The profile boundary guard and all **129** audited command IDs pass. The retained
requirements below remain byte-identical to `04f0ccdee`. Evidence is in ignored
`tmp/server-client-verification/error-context-{protocol,native,storage,browser,gns}.{log,xml}`
and `error-context-build*.log`. GNS ran with approved local loopback access.
Windows runtime, private corpus, and graphical/GPU checks were not performed for
this diagnostic change. No runtime performance improvement is claimed.

**Final self-check:** input/output ownership, bounds, failure handling and cost
are documented above; existing plural transforms and singleton file/DB operations
remain intact. Reused ERRARE's linked stack is required for dynamically nested
scopes; no additional pointer-heavy traversal or diagnostic registry was added.
Success paths avoid diagnostic formatting; named path owners keep borrowed views
alive. Removed duplicate validators and extra SQL success-path context work;
no speculative API or wire extension. The next feature gate remains typed
Classes/Feats/Spells selection/catalogue design after this corrective checkpoint.

<a id="legacy-typed-character-state-and-local-rules--design-2026-10-30"></a>

### Typed character state and local rules — design, 2026-10-30

Tier 2 continuation after `da434bfd1`. Complete the Classes capture/local
presentation boundary first; its existing view remains the consumer. Feats and
Spells require the separate state contracts below. Wire admission/transfer and
normal prepared-route dispatch follow in their own verified gate. No editing,
new UI, full character replica or downloaded rule catalogue in this slice.

**Patterns & Conventions Found:** `smalls/profile_displays.cpp` already validates
selected-profile hooks and stages owned batch results; `ObjectList.*` supplies
bounded validation conventions, but its four strings cannot preserve class slot,
ID and level. `nwn1.creature.get_class_slots` reads eight interleaved slots;
`get_property_editor_rows` additionally reads unrelated stats/skills/descriptors
before producing Classes. `tools/ui/smalls_object_properties.cpp:829` then discards
those unrelated rows. Its `CreatureClassPresentationSnapshot` is the existing
consumer shape. Reuse it and the profile's class-name fallback and level bounds.
Use ERRARE/shared failure capture, named owners, existing ScopedRoots and CMake
source lists. No new VM primitive or network/resource lookup is necessary.

**Actual data / platform / cost:** 822 Awakening creature blueprints contain
546 one-class, 188 two-class, 86 three-class and 2 empty class arrays. Assigned
levels range 1..60; common levels are 1 (247), 40 (171), 10 (135), 20 (80),
30 (73), 50 (41). Assigned feat counts have median 17 and maximum 109; native
ability loadouts have median 0 and maximum 199, with numeric source/tier/slot/
ability/modifier/flags. These counts were read from native JSON, without loading
project objects or writing the project. Classes commonly reads one selected
creature's eight fixed slots and returns one row. State is volatile only when
that character changes; rules/TLK are stable within their service generation.
ASSUMPTION: the owner thread freezes the selected source sequence during capture
and publishes a new sequence after mutation — required by future wire admission.

Linux owner-thread C++/Smalls execution, synchronous installed rule lookup and
owned client presentation are the platform constraints. Capture costs O(profile
slots); local rule lookup/formatting and copying cost O(returned class rows +
label bytes). Common state contains only three i32 values per assigned class,
plus its full owner handle and a vector; C++ padding is not a wire format. Batch
limits: 16 owners, 128 assigned rows/owner, slots and IDs in 0..INT32_MAX, level
in 1..INT32_MAX. The 128-row cap is a bounded protocol capacity, not an NWN class
limit. NWN's eight slots and levels 1..60 stay in its scripts. Rule lookup is a
batch of at most 2048 IDs; <=16 KiB/label and <=1 MiB owned rule/presentation
text. No speedup claim; verify values and the eliminated unrelated reads.

**Architecture Decision / component contracts:** introduce `CreatureClassState`
with owner and ordered `CreatureClassLevel {slot, class_id, level}` rows in
`objects/CreatureClasses.*`. Validate structure, ascending unique slots, unique
owners and budgets without native lookup or rules. Do not reject unknown class
IDs by consulting NWN data. `Runtime::profile_creature_classes` validates full
live handles and calls the selected profile's batch capture hook. It publishes
all owned rows atomically and contains no profile propset names. The native owner
is borrowed only during capture; captured rows remain valid after destruction.

A second selected-profile hook, `class_rules(ids)`, consumes only ID columns and
returns owned label/minimum/maximum records. It cannot require a local Creature.
The NWN implementation uses the existing class-name fallback and level constants;
alternate profiles own their own bounds. The client joins copied state with these
locally resolved rules through a plural adapter to the existing Classes snapshot.
Unknown IDs retain the profile's fallback. Invalid schema, NUL/UTF-8/text/budget,
missing hook, bad bounds, stale/forged native handle or malformed result rejects
with context and leaves prior batch consumers intact. The existing singular UI
entry point wraps capture/format as a batch of one and preserves its failure-status
behavior. Read-only presentation does not authorize a mutation.

**Feats/Spells boundary retained for the next stages:** Feats sends assigned,
ordered unique numeric IDs, with first/count/total paging and exact source sequence;
local profile rules supply the complete available catalogue, names and sorting.
Spells reuses native numeric ability-loadout fields, filtered to the selected
source/class before transfer, and joins those with local spell/class/metamagic
rules. Assigned classes/feats needed for choices must match that same source
sequence. Duplicate slotted abilities preserve distinct slot positions; known
and uses are derived with the existing profile rules, not guessed by core. No
catalogue rows, unrelated spell sources, inventory graphs or display strings in
these state payloads. Compression/pacing and receipt/install barriers reuse the
existing view transport. Before implementing these later facets, settle their
exact selection/filter schema, empty-slot handling and page assembly bounds here.
Also resolve profile/version/catalogue compatibility at connection setup before
normal remote activation; matching HAK/TLK alone is not proof of matching profile
code. These are open design gates, not hidden fallback behavior.

**Implementation Map / Data Flow:** add common `CreatureClasses.*` and
`core.creature_classes` record schemas; extend Runtime hook registration and
`profile_displays.cpp`; add NWN capture/format functions and profile delegates.
Extract only the existing Classes adapter to
`tools/ui/creature_class_presentation.cpp`, linked with client core and tests.
State capture -> bounded owned rows -> local selected-profile rule lookup ->
existing owned Classes presentation. Slot/ID/level traversal is linear; full
handles serve only lifetime/authority identity. No pointer escapes and no extra
object registry/cache is introduced. Add native/alternate-profile and consumer
regressions, and extend the profile-boundary guard to the new files.

**Build Sequence / simplification / done:** define and validate numeric state,
implement capture/local rules, replace the existing Classes build path, then
verify native data parity, sparse/empty slots, unknown IDs, malformed/stale batches,
atomic publication, alternate profiles and remote-handle presentation without a
local object. Refactor the NWN full-sheet class loop to reuse its class formatter
so labels/bounds cannot diverge. Eliminate whole-sheet construction for Classes;
no caching, new workers, paging of eight NWN slots, or generalized property bag.
Build production client/server and focused native/browser tests at -j2 with matching
scripts; no test/build fixture overlap or desktop launch. Record skipped platform
checks. This gate is complete when selected character state and local rules are
separable and the original Classes consumer retains its data contract. It does
not claim network Classes subscriptions are connected yet.

<a id="legacy-typed-classes--implementation-and-evidence-2026-10-30"></a>

### Typed Classes — implementation and evidence, 2026-10-30

Implemented the complete Classes capture/local-presentation boundary described
above. `CreatureClassState` owns only full owner identity and ordered slot/ID/level
rows. Native capture consults the selected profile, then validates/stages the
whole batch. Local rule lookup accepts numeric IDs without a native Creature;
NWN labels, fallback and level bounds remain in scripts. The existing Classes
builder now wraps these two batch transforms instead of constructing and filtering
the full property sheet. The plural adapter also accepts copied remote identities
without creating client replicas. Wire subscriptions are not connected by this
checkpoint and no new protocol capability is advertised.

The new adapter lives in client core, so existing UI and headless consumers share
one implementation. The original Classes snapshot, markup, command paths and
status behavior remain intact. Profile hook registration is optional but validates
any declared signature during bootstrap. Missing hooks and malformed data leave
prior batch outputs untouched. The singular compatibility wrapper keeps its
existing invalid-object/invalid-data status behavior. Profile helpers now reuse
the shared context-capturing validator; native and client failures identify owner,
slot, ID, level/bounds or failing row as available.

**Verification:** production client/server and native/browser targets built at
`-j2`. Build validation found two test-only C++ mistakes (implicit empty-handle
assignment and an incorrectly qualified scope-exit helper); both were corrected.
The first headless bootstrap caught unsupported module-qualified Smalls struct
literals; changed these to the existing direct-import syntax. Final matching
native/scripts bootstrap succeeds. The broad build retains the six existing
GCC 16/Taskflow warnings in unchanged preview code; final incremental build is
warning-free. No installed client/scripts were overwritten.

- Native/profile suite: **104 passed, 2 optional CAF skips**. New tests cover
  sparse/empty/unknown class IDs, legacy slot/level/label/bounds parity, duplicate,
  stale and forged owners, malformed/oversized result rows, missing/malformed
  hooks and atomic retention. A core-only alternate profile supplies slot 11,
  level 90 and bounds 80..100 without NWN propsets, demonstrating that core does
  not impose eight slots or level 60. Rule lookup works after native teardown.
- Browser/consumer suite: **132 passed**. New tests cover remote full handles with
  no local native owner, the existing local wrapper, post-destruction numeric
  state, sparse positions, unknown-ID fallback, empty classes, late-batch failure,
  capacity mismatch, invalid rows, NUL/UTF-8/text and aggregate bounds. The local
  wrapper and plural adapter produce the same original Classes snapshot.
- Profile boundary guard, **129** audit-ledger IDs, C++ formatting and diff checks
  pass. The retained historical suffix is byte-identical to `04f0ccdee`.

Total: **236 passed, 2 optional skips**. Evidence:
`tmp/server-client-verification/creature-classes-{native,browser}.log/.xml`,
focused logs/XML, `creature-classes-build*.log`, and the aggregate observed corpus
counts in `creature-classes-corpus.json`. The corpus count is read-only static
inspection, not a real-project runtime/graphical test. No new wire behavior was
introduced; GNS was not rerun for this gate. Windows, desktop/GPU presentation,
normal prepared-route activation and profile compatibility negotiation remain
unverified/gated. No runtime speedup or compression ratio is claimed.

**Simplification / final self-check:** no full property-sheet work for Classes,
no rule catalogue transfer, no new cache/worker/VM native and no copied authored
object graph. Existing profile format logic is shared with the legacy sheet,
and client code has no profile-specific slot count, level ceiling or catalogue
lookup. IDs/levels and local labels have separate owners and budgets. Native
handles are checked only at capture; subsequent transforms use ordered arrays
and indices. Both new transforms are plural, with one shared batch-of-one wrapper.
Bounds/error behavior, observed common cases and costs match the written contract.
Remaining Feats/Spells and connection/profile decisions are recorded above.

**Next gate:** design and implement the bounded Classes wire selection/snapshot,
exact-sequence scoped subscriptions and receipt/install through the existing
transfer lifecycle. Keep rules local and solve profile compatibility before
normal remote activation. Then complete Feats/Spells facet contracts and their
bounded numeric producers; grids/appearance and authoring remain later gates.

<a id="legacy-classes-wire-and-subscription-gate--design-2026-10-30"></a>

## Classes wire and subscription gate — design, 2026-10-30

**Tier 2 / Frame:** deliver the existing numeric Classes batch to explicitly
selected clients without copying character documents or profile catalogues.
Limit this gate to protocol, admission, receipt/install and owned presentation;
normal prepared UI dispatch and profile compatibility negotiation remain gated.
Plan B is explicit rejection with no published partial snapshot.

**Patterns & Conventions Found:** reuse RNWV codecs and atomic budgets in
`lib/nw/server/view_protocol.cpp:680`, paced compressed RNWT transfer in
`view_transfer.cpp`, exact-sequence list/Variables admission in
`view_subscriptions.cpp:272`, and parent-scoped BrowserViews installation in
`tools/client/browser_views.cpp:453`. Reuse `CreatureClasses` validation,
selected-profile capture and the plural local-rules presentation adapter.
Follow shared error-context helpers, owned values, span batches and clang-format.

**Data and platform:** Linux C++ owner-thread server/client loops, 24 KiB decoded
Zstd frames and bounded GNS queues. The prior observed 822-creature Awakening
corpus has 546 one-class, 188 two-class, 86 three-class and 2 empty states;
levels 1..60 are observed profile data, not protocol limits. Stable local rules
supply labels/bounds; server slot/ID/level values can change with authoritative
sequence. Input is 1..16 ordered unique full Creature handles in an explicitly
granted Area, each producing 0..128 ascending slots with nonnegative IDs and
positive levels. Read native state only on the server, local rules only on the
client. No filesystem, persistence, whole sheets, catalogue or object replicas.
ASSUMPTION: the opt-in consumer uses matching profile resources — affects local
interpretation; normal UI activation must wait for compatibility negotiation.

**Architecture Decision / batch contract:** add Classes kind 7 to the existing
snapshot variant. RNWV v1 payload: context, Area:u64, owner count:u32, then
owner:u64/row count:u32 and slot/class ID/level:i32 triples. Maximum 16 owners
and 128 rows each; 32 KiB wire/owned snapshot cap. Calculated wire sizes are
68 bytes for one owner/one class and 24,812 bytes at maximum shape; tests must
measure these. Classes-only RNVI v6 adds exact source sequence and 1..16 full
owner handles; controls have no selections. Existing kinds keep their versions.
Capability bit 128 is advertised/granted only with the selected capture hook.
Reject wrong scope, type/version, duplicate owners, stale sequence, missing
capability/hook, invalid counts/values or over-budget data before publication.

**Component Design / Implementation Map:** modify `view_protocol.*`,
`view_interest.hpp` and `view_transfer.*` for explicit bounded encoding and
existing compressed pacing; `runtime.hpp` exposes capture availability;
`view_subscriptions.*`, `transport_gns.cpp` and `browser_protocol.*` add optional
capability, native ownership admission and observed-owner invalidation.
`tools/client/browser_views.*` adds one active/replacement Classes pair and
plural open/presentation functions. All staging owns values; native references
exist only during owner-thread capture. Parent close/replacement/resync releases
dependent staging; receipt is separate from caller-confirmed installation.
Extend existing protocol/native/browser/GNS tests rather than add a framework.

**Data Flow / cost:** ordered owners -> granted native capture -> numeric
snapshot -> RNWV bytes -> existing one-frame-at-a-time Zstd/GNS -> validated
owned snapshot -> local rules -> existing Classes presentation. Linear row
traversal, predictable validation, no pointer-heavy new hot path. Full handles
are necessary wire identity (including stale-version rejection); native lookup
is existing indexed object-manager access. Per transfer storage is capped at
32 KiB plus existing frame scratch; client adds two view slots and <=12 control
messages. Local formatting retains existing 1 MiB budget. No latency target or
unmeasured performance claim; record actual wire sizes and compressed framing.

**Build Sequence / done:** implement codecs and bounded interest first, then
admission/discovery, then BrowserViews correlation/presentation. Verify malformed
and oversized data preserves output; forged/unbound/stale owners are denied;
receipt does not install; independent peers preserve pins and clean up on close;
local labels match existing fixtures without client native lookup. Run protocol,
native, browser and two-peer GNS suites after a serial -j2 build, plus profile
boundary/audit/format/suffix checks. No GUI launch; GPU/Windows stay unverified.

**Simplification pass:** reuse transfer state, compression, validators, local
formatter and root pins; no separate Classes transport, label transfer, native
replica, cache, retry state or paging for the bounded <=128 numeric rows. A
single owner uses the same batch path. Only connection/discovery are true
singletons. No edits or automatic opening are added.

<a id="legacy-classes-wire--implementation-and-evidence-2026-10-31"></a>

### Classes wire — implementation and evidence, 2026-10-31

Implemented the design above through explicit opt-in BrowserViews consumption.
Classes kind 7 carries ordered full Creature owners and numeric slot/ID/level
rows. RNVI v6 carries exact source sequence and owner selections; the other
families retain their layouts/versions. Discovery advertises bit 128 only when
the selected profile provides capture. Explicit Area opens grant it; Module
opens do not. Native admission checks full owner identity, direct area binding,
capability, source sequence and current services before capture/pinning.

The existing RNWT sender/receiver supplies paced Zstd chunks and separate
receipt/install barriers. BrowserViews now has twelve slots (six active/replacement
pairs), correlates Classes context/area/ordered owners, and resolves local rules
into the existing owned Classes presentation. Parent close/replacement/resync
uses existing dependent cleanup. No new protocol state machine, resource fetch,
character replica, persistent data, edit route or automatic opening was added.
Common validators and `error_context` preserve source parameters across failures.

**Measured fixture bytes:** one owner/one class is **68 bytes** uncompressed.
The synthetic maximum (16 owners × 128 rows) is **24,812 bytes**, delivered in
**two** 24-KiB-bounded frames with **341 bytes** of Zstd frame data in this
repetitive fixture (excluding RNWT/control overhead). This is framing/bounds
evidence, not an estimate of real-module compression ratios or latency. Snapshot
wire/owned storage remains capped at 32 KiB plus existing transfer frame scratch;
local formatting retains its separate budget.

**Verification:** Linux `-j2` build of client, server and all four test targets
completed. Full suites: protocol **80/80**, native **107 passed / 2 optional CAF
corpus tests skipped** (109 total), browser **135/135**, GNS **44/44**. Together,
**366 passed, 2 skipped**. Coverage includes maximum shape and batch limits,
truncation/invalid counts/types/levels/versions, atomic output preservation,
interrupted transfer, stale scope/sequence/owners, optional/missing profile hooks,
receipt-before-install, parent invalidation, twelve-slot queue capacity and
independent close/disconnect cleanup. Alternate-profile subscription capture
uses class ID 701, slot 11 and level 90 without loading NWN class propsets or
requiring a server-side rule formatter. Service-generation change resyncs it.

Two real loopback GNS clients request independent ordered Classes batches and
retain separate pins/install phases. The catalog/BrowserViews integration test
exercises capability discovery, explicit Area grants, numeric capture, receiver
correlation, local formatting and parent closure; it makes no resource-transfer
request and creates no client native copies. Owned presentation survives release
of server source objects. The integration fixture seeds the already-known
catalog after real authentication/dependency acknowledgement; it is not graphical
or cross-machine acceptance evidence.

Evidence: `tmp/server-client-verification/classes-wire-{protocol,native,browser,gns}.log`
and `.xml`, plus `classes-wire-build*.log`. The broad runtime-header rebuild
reported the same six GCC16/Taskflow null-dereference warnings already recorded
at the prior checkpoint; final incremental builds reported no warnings. Tests
ran only after fixture-copying builds completed. Profile-boundary guard, all
129 static mutation ledger IDs, clang-format, `git diff --check`, and retained
plan suffix comparison against `04f0ccdee` pass. Installed `bin` files and source
projects were not changed; no GUI or GPU workload was launched.

**Simplification / final self-check:** existing capture/validation/rule formatting,
compression, admission, receiver, parent lifetime and control queue handle this
family. Numeric row traversal is linear and bounded; tiny owner uniqueness
checks are bounded by sixteen. Full handles are required cross-process identities;
no new pointer-heavy path or generic dispatch framework was introduced. Singular
selections use the plural path. Error ranges, ownership and costs are documented;
measurements above are fixture-specific. No unverified speed claim is made.

**Remaining gate / next work:** design the Feats/Spells selected numeric state
and local catalogue contracts, including acquired-only detail and compression
limits, before implementing them. Matching local profile resources remain an
explicit precondition; compatibility negotiation must be completed before normal
prepared-route UI activation. This checkpoint does not activate Classes in the
normal application dispatcher or implement editing/deltas. Prepared-route
GPU/Windows, graphical parity and large-area frame budgets remain unverified.

<a id="legacy-selective-propset-replication--design-revision-2026-10-31"></a>

## Selective propset replication — design revision, 2026-10-31

<a id="legacy-frame-and-authority"></a>

### Frame and authority

**Tier 2 design revision, prompted by the user.** The protocol is shared by
multiple RPG profiles. A profile without feats/classes/spells must use the same
replication mechanism for its own schemas without adding engine message kinds,
capability bits or native branches for its game concepts. Some built-in contracts
are appropriate: object identity/lifetime, position, ownership/occupancy,
inventory/equipment and reusable ability-loadout storage preserve native engine
invariants. Profiles own game-defined stats, progression and rules. This is the
boundary, not a requirement to make every engine system dynamically defined.

The chosen mechanism is **selective propset replication**, reusing the existing
Smalls schema system. This supersedes adding dedicated Feats/Spells wire families
and the intermediate idea of separately declared numeric collection schemas.
The existing Classes family and fixed game-specific collection surface IDs are
migration debt, not the template for further protocol expansion. Their passing
checks remain useful lifecycle/parity evidence. Do not rename them and claim the
boundary has changed.

Limit this design to read-only subscribed data and its publication contract.
No arbitrary remote propset writes, new editor, full-character replica, persistent
identity decision, schema-language replacement or automatic document opening.
Plan B: deny unsupported selections or resnapshot an invalidated subscription;
never fill missing fields with authoritative-looking defaults. The separate
[native/profile isolation issue](../../closed/nwn-profile-core-isolation.md) retains the wider
core build/lifecycle migration. No interior library restructuring is authorized
by this design note; the first implementation gate is deliberately narrow.

<a id="legacy-patterns--conventions-found-2"></a>

### Patterns & Conventions Found

- `lib/nw/smalls/docs/propset-architecture.md:11,45`: selected-profile schemas
  already own game data; native components own engine invariants. Reuse this
  ownership rule rather than create replicated copies of native ownership in
  arbitrary propsets.
- `lib/nw/smalls/types.hpp:42,53` and `PropsetPool.cpp:350`: field names, declared
  types, offsets, array shape and object restrictions already exist. Runtime
  TypeIDs, offsets and the pool's ordinal `field_ids` are process-local, not
  stable network identifiers. Its private `schema_version = 1` is not a schema
  compatibility protocol.
- `PropsetPool.hpp:24` / `PropsetPool.cpp:425,875`: dirty masks and nested/component
  mutation attribution exist. Fields >=64 conservatively dirty the whole entry;
  the mask is not a 64-field schema limit. There is no revisioned public change
  feed or existing dirty-mask consumer in the inspected code.
- `runtime.cpp:4604` calls `read_field(..., true)`; reading an array/heap field can
  mark it dirty. Replication capture needs an explicit non-mutating batch read
  using the existing pool read mechanism with dirty marking disabled. It must
  use `find`, never `get_or_create`, and must not expose a mutable VM array.
- `propset_json.hpp:15` and `propset_json.cpp:390`: existing reflective archive
  serialization includes unsupported/null-placeholder behavior and full-field
  traversal. Reuse reflection/access machinery, not that permissive archive
  representation as a network contract.
- `view_subscriptions.*`, `view_transfer.*`, `workspace_compression.*` and
  `tools/client/browser_views.*`: reuse full-handle admission, root pins, bounded
  compressed pacing, receipt/install distinction and invalidation cleanup.
- `tools/ui/smalls_creature_feats.cpp:63,163`, `smalls_creature_spells.cpp:168,216`
  and `creature_workbench_view.cpp:457`: existing adapters interpret named NWN
  schemas, named rule modules and the 0..9 tier range. These are NWN presentation
  policy to move behind profile-owned consumers, not generic replication checks.

<a id="legacy-observed-data-assumptions-and-cost"></a>

### Observed data, assumptions and cost

Read-only reinspection of **822** Awakening creature JSON files found assigned
ID arrays of **0..109** elements (median **17**, **40** empty), all sorted/unique.
Every observed class-ID/level pair uses two arrays of length **8**. These are
NWN data facts, not engine constraints. The five observed propsets have at most
5/7/21/23/30 authored fields. For the later native-loadout boundary, **665/822**
objects have no rows; maximum **199** rows per object and per selected source,
with **6** selected-source collections exceeding a 128-row page. **859** groups
repeat an assigned ability in distinct slots; deduplication would corrupt state.
No empty slots were observed, so explicit synthetic empty-slot tests are required.
Fixture rule files have **1116 feat** and **840 spell** rows; these counts are not
measurements of the loaded HAK-overridden catalogues. Evidence:
`tmp/server-client-verification/propset-replication-corpus.json`.

Linux owner-thread C++/Smalls, GNS's 256 KiB queue and existing 24 KiB decoded Zstd
frames are the platform constraints. Schemas/rules are stable within a service
and resource generation; subscribed values change at committed operations or
simulation publication boundaries. The common case is one selected object and
few fields, often a small primitive array. The transform reads only admitted
fields and writes owned snapshots/deltas and client presentation; it does not
write source files, databases, NWN_HOME or authoritative client objects.

ASSUMPTION: profile schemas are trusted installed code and the host publishes
only committed, owner-thread state — affects schema declaration, read grants
and when dirty observations may become network updates. Gameplay simulation uses
its accepted tick boundary; toolset operations use the durable commit boundary.
ASSUMPTION: native loadout rows remain engine-owned under the current ownership
contract — affects their later adapter, not propset schema discovery.

Schema resolution is paid once per runtime generation. Capture cost is linear
in selected values/bytes; native owner lookup reuses indexed pools. Field binding
uses local indices after resolution. Full handles remain necessary network
identity including object reuse/version; no VM or pool pointer survives capture.
Per-peer memory scales with subscribed fields/pages and bounded update backlog,
not all world objects. Static rule catalogues stay local. Replacing a complete
array costs O(selected array bytes); element-diff machinery is deferred until
measurement warrants it. No latency/throughput improvement is claimed.

<a id="legacy-architecture-decision-and-batch-contracts"></a>

### Architecture Decision and batch contracts

**1. Schema binding and permission are separate.** Use the selected profile's
existing propset declarations as the schema source. A trusted profile/host
replication declaration selects exportable schema fields; absence means no
replication. Build an immutable allowlist at startup using existing reflection.
Resolve declarations by qualified schema and field names locally, validate types,
and assign compact schema/field IDs in a connection's negotiated schema generation.
Clients request those IDs, never arbitrary propset paths, memory offsets or
script callbacks. Host grants intersect declared fields with object scope and
session permissions. A declaration/capability alone is not a read grant.

A bounded schema description contains qualified schema identity, declared field
identity, primitive/newtype identity, fixed/dynamic array shape and supported
value-record layout. The server binds these descriptions to its local runtime
indices. The receiver validates supported shapes against the advertised descriptor;
it need not load or bind a local copy of the schema. IDs are generation-scoped and
never persisted object IDs. No downloadable executable schema/profile code.
Unsupported data rejects only the requested replication feature; ordinary shell
navigation remains usable. The server supplies rule-dependent presentation and
derived values. Local rule execution is a separate, optional capability requiring
its own completed compatibility design; it does not gate ordinary display.

**2. Selection is explicit and plural.** A request group contains full server
ObjectHandles, negotiated schema/field IDs, optional array first/count ranges,
and the exact published source sequence. One scalar is the same path with one
selection. Initial bootstrap negotiation is a connection singleton. Admission
checks current world, schema/service generation, object version and scope, field
grant, supported type, ranges and aggregate budgets before reading values.
Requests never instantiate a missing propset or follow object/inventory references.

**3. Values retain schema types.** Initial implementation supports int32 and
int-backed newtypes, bool, finite float32, fixed primitive arrays and paged dynamic
primitive arrays. Preserve order, signed bit values and duplicates; sortedness,
positive levels, known IDs and domain bounds belong to the profile. Explicitly
reject unsupported field kinds. Later add bounded flat value-record arrays for
real consumers, retaining existing native value layouts where applicable.
Strings, TextRefs, maps, recursive graphs and object-valued fields require their
own completed lifetime/reference contracts; no null placeholder or lossy coercion
is permitted. Never transmit pool pointers, HeapPtrs, local TextRef indices,
local TypeIDs or native padding.

A copied field/page identifies owner, schema generation, schema/field, publication
sequence, field revision, total element count, first/count and presence. Missing
propset, empty array, unloaded/unrequested field and failed request are distinct.
Presence is authoritative only for an admitted field; denied fields return no
value/presence disclosure. Counts and type/extent checks precede allocation;
all outputs in a capture group stage before publication. Arrays with the same
field revision assemble only contiguous requested coverage; reject overlap,
missing chunks, changing totals, stale revisions and mismatched owners/types.
Never merge pages across sequences or infer membership from incomplete coverage.

**Initial limits (engineering bounds, not measured profile maxima):** <=16 object
selections and <=128 field/range selections per capture group; <=128 dynamic
array elements per requested page; <=1 MiB complete encoded/owned capture group;
<=4 MiB assembled selected state per object and <=16 MiB per connection including
retained state plus staging. Field policy supplies total-count bounds no greater
than 65,536 elements. A bounded schema manifest is <=256 KiB, <=256 schemas and
<=4096 declared fields, with <=256 UTF-8 bytes per identifier and <=8 levels of
supported type description. These caps must be tested at and beyond boundaries;
reject with actual/limit/schema/field diagnostics rather than truncate. They may
be revised against measured profiles before activation. No 4 MiB authored-document
limit is reintroduced: these caps concern selected data, not resource transfer.

**4. Client storage is a partial, read-only mirror.** Key sparse owned values by
world + full ObjectHandle + schema/field identity and revision. Do not allocate
native Creature replicas or populate the authoritative client PropsetPool with
zero-filled partial objects. Server handles can collide numerically with local
preview handles; world scope remains explicit. Retained fields have presence and
coverage, and reads of unloaded fields fail explicitly. Profile consumers receive
borrowed/copy-only typed batches from this mirror; any Smalls bridge roots temporary
copies for the call and exposes no mutable authoritative propset reference.
Existing `get_propset!` must not silently become remote lookup or materialize
missing client state. Original presentation consumes admitted typed values and
server profile projections. Rule-dependent lookups remain authoritative on the
server; clients may filter/sort already received display rows locally.

Receipt acknowledges complete structurally validated bytes; installation follows
server-manifest/request validation and complete required-field coverage. Unsupported
presentation closes the interest without installing. Reuse the existing
receipt/install barriers and paced frames, never block a synchronous resource
lookup waiting for replication. Local consumer generations must be rebound after
resource/runtime replacement; no schema pointer or stale rules cache is retained.

**5. Changes publish once, then fan out.** Reuse pool mutation attribution to
collect dirty object/schema/field rows in a bounded owner-thread batch. Add the
small public capture/observation APIs required; do not insert networking into
PropsetPool or the VM. Audit scalar setters, fixed-array writes, dynamic-array
replacement and nested/component-array mutation paths. A heap read may cause a
false dirty observation; compare admitted canonical values before emitting a
change. Field >=64 means recapture selected fields, not omit later fields.

The publisher assigns revisions only at an accepted publication boundary. It
captures each changed selection once, freezes owned output, then fans it out to
all admitted subscribers. Dirty state is consumed by the publisher after capture;
no individual peer clears it. Unwatched changes need no retained history because
new subscribers receive a fresh baseline. Failed/rolled-back/uncommitted edits
produce no externally visible state. An observed change beyond an admitted
boundary fences/resyncs affected views; it is not silently treated as committed.

First deltas replace changed scalars or complete selected array coverage; array
size/order changes invalidate old positional pages. No per-element edit identity
is inferred from an index. Delta headers identify base and resulting revision,
subscription and publication sequence. Stage all fields in a publication group
before making them visible together (e.g. IDs and corresponding levels). Duplicate
updates are harmless only when identity/content match. Gap, overflow, grant
revocation, object deletion/reuse, restart or schema-generation change invalidates
or closes the subscription and requires a fresh baseline. Bounded queues retain
no unlimited catch-up log; a slow peer cannot stall other clients. Native visual
updates and propset updates share the publication boundary when both are required
by one committed operation, so consumers never mix old equipment state with new
visual state. Neither notifications nor read permissions authorize editing.

**Native components remain native.** Spatial/visual snapshots stay typed engine
contracts. Inventory/equipment/ability-loadout adapters preserve their native
ownership and invariants; do not move these into profile propsets just for wire
uniformity. Their eventual replication can reuse framing, identities, revisions
and field/value codecs. An NWN spell consumer uses numeric loadout rows plus
profile rules; the protocol need not know spell tiers, metamagic or known/uses
semantics. Duplicate slots and empty slots must survive. Source filtering for
native loadouts needs a bounded native selection contract before that gate.

<a id="legacy-component-design--implementation-map"></a>

### Component Design / Implementation Map

- `lib/nw/smalls/PropsetPool.*`, `runtime.*`, `types.*`: expose a bounded read-only
  schema/field capture boundary and dirty observation batches using existing
  reflection and component-array access. No GNS or profile names here. Existing
  mutable access behavior remains explicit for authoritative scripts.
- New `lib/nw/smalls/propset_snapshot.*`: owned schema/type/value selection rows,
  strict structural validation and batch capture. Reuse the existing type system;
  no second schema language, fallback serializer or profile-specific field enum.
- Selected profile package plus validated Runtime hooks: declare permitted
  replication fields and supply presentation/rules. NWN schema names, classes,
  feats, level limits and spell interpretation remain in that package/adapter.
- New `lib/nw/server/propset_replication.*`: negotiated wire bindings, scoped
  grants, publication revision/baseline records and immutable change batches.
  Extend `view_protocol.*`, `view_interest.hpp`, `view_transfer.*`,
  `view_subscriptions.*`, `transport_gns.*` and browser negotiation for one
  generic propset family. Preserve the existing transport state machine.
- New `tools/client/propset_replica.*`: bounded sparse read-only mirror,
  coverage/revision validation and atomic group installation. Integrate with
  `browser_views.*`; use existing profile consumers and original workbench controls.
  Keep rule interpretation out of this common mirror/transport code.
- `tests/server_profile_displays.cpp`, new `tests/server_propset_replication.cpp`,
  existing protocol/native/browser/GNS suites and profile-boundary guard: verify
  schema independence, no capture mutation, malformed data, lifecycle and parity.
  Update this plan after each gate; do not revise the retained historical ledger.

<a id="legacy-first-implementation-contract-in-process-capture"></a>

### First implementation contract: in-process capture

Use two plural operations in `smalls/propset_snapshot.*`: schema-field description
and selected-field capture. Inputs borrow the caller's Runtime and selection rows
`{owner, local_schema_type, local_field_index, first, count}` for the duration of
the call. These local binding indices never enter the network protocol. Resolve
qualified names once against the current runtime generation; stale bindings fail.
Scalar selection is first=0/count=1. Array selection uses the declared fixed
extent or live dynamic total, first<=total and 1<=count<=128; returned length is
min(count,total-first), including an explicitly present empty range.

Outputs own a flat field-row array and contiguous int32/float32/bool value buffers.
Each field row contains owner, binding index, primitive kind, presence, total,
first and a buffer range. Newtype identity and array shape stay in the immutable
schema description; values retain their primitive representation. There is no
variant or field-name lookup per element. Integers retain all signed values;
floats preserve finite bits, including negative zero; bool bytes must be 0 or 1.
Reject missing/invalid bindings, mismatched object types or versions, overlapping
selections, unsupported types, nonfinite values and over-budget results. Absent
propsets produce an explicit absent row only after valid object/schema selection;
no values or default initialization. One failure preserves the complete prior
output. Snapshot storage outlives native objects/services; descriptors and local
bindings are generation-bound and must be rebuilt after replacement.

The capture reader calls the existing pool's non-dirty read branch and existing
array access; it never returns a mutable array handle. Tests inspect dirty masks
before/after scalar, fixed-array and component-array reads, exercise full/empty
pages and boundary failures, then destroy sources and verify the owned buffers.
No subscriptions, dirty clearing, new annotations or network messages are needed
to prove this first gate. Schema export permissions and dirty publication follow
in their separately gated layers above.

<a id="legacy-in-process-capture-implementation-plan-2026-10-31"></a>

### In-process capture implementation plan (2026-10-31)

**Tier 2 / Patterns & Conventions Found:** `smalls/PropsetPool.cpp:275` supplies
non-creating lookup; `:614` already separates dirty marking from reads, but its
heap branch still repairs/initializes storage. Capture must reject invalid storage
before that branch. `smalls/types.hpp` supplies reflected field/array/newtype
layouts; `Array.hpp:35` supplies const indexed reads. `propset_json.cpp` traverses
whole records and permits unsupported nulls, so it cannot implement this strict
selected-field boundary. Reuse `error_context.hpp` at the batch, field and element
boundaries, capturing diagnostics before unwind.

**Architecture Decision / Component Design:** add `smalls/propset_snapshot.*`
with two Runtime batch methods. Description accepts local schema/field indices
and produces privately owned, read-only bindings with qualified names, primitive
kind, array shape, and the existing pool generation. Capture accepts binding
indices, complete ObjectHandles and ranges, and publishes owned rows plus three
primitive buffers only after the whole batch succeeds. Descriptions retain no
reflection pointers. Runtime and object-manager access remains on the owner
thread; no concurrent script execution, object destruction, GC or schema mutation
is permitted during capture. ASSUMPTION: callers obey this existing Runtime
thread confinement — affects synchronization; no locks or worker are added.

**Data / Cost:** observed input is mostly scalar fields, fixed arrays of length 8,
and dynamic arrays up to 109 in the measured creature corpus. Accept at most 128
bindings/selections, 16 owners, 128 elements per page and 65,536 elements per array;
reject invalid ranges, unsupported types and nonfinite values. Cap complete owned
snapshot data at 1 MiB (currently the count bounds imply a tighter maximum).
On the Linux CPU build, lookup uses existing indexed pools; selected values are
copied linearly into contiguous buffers, with one primitive-kind dispatch per
field. Existing array virtual access and pool pointers are borrowed only during
capture because those are the actual source layouts; there is no new object graph.
Bounded overlap validation is quadratic in selection count (at most 8,128 pairs).
Output staging retains the prior snapshot until success, temporarily paying for
both copies. No timing improvement is claimed; Windows runtime remains unverified.

**Implementation Map / Build Sequence:** add snapshot types/implementation and
register the source in `lib/nw/CMakeLists.txt`; declare the methods in
`smalls/runtime.hpp`; expose the existing pool generation and make its non-dirty
heap read fail without repair. Add `tests/server_propset_replication.cpp` to the
headless workspace-target suite and guard the new source in
`tests/profile_display_boundary.cmake`. Build at `-j2`, then run capture and
existing workspace/profile tests without overlapping fixture copies.

**Simplification / done:** no wire codec, second schema registry, script execution,
JSON roundtrip, mutable array output, or dirty publication in this gate. Generation
binding replaces per-element name resolution; requested pages avoid full arrays.
Verify different profiles including one without NWN concepts, scalar/fixed/dynamic
primitive parity, newtype identity, signed extremes, finite negative zero, absent
versus present-empty, unchanged source bytes/dirty flags, invalid/stale handles
and bindings, bounds/overlaps, atomic rejection and owned data after teardown.
A source mutation, stale read, or partial publication disproves this gate. Record
actual results below before moving to negotiation/publication.

<a id="legacy-data-flow--build-sequence--done-gates"></a>

### Data Flow / Build Sequence / done gates

Installed profile declarations + reflected schemas -> negotiated admitted fields
-> subscribed committed server values -> owned bounded snapshots/changes -> paced
compressed delivery -> partial client mirror -> profile-owned presentation.

1. **Schema/capture gate (implemented; evidence below):** implement only the non-mutating
   in-process batch boundary and supported primitive/array cases. Demonstrate
   capture from two differently named/shaped profiles with no game-name branches,
   no `get_or_create`, no dirty-mask change, no source mutation, correct newtype
   preservation and no retained VM/native borrow. Unsupported fields fail atomically.
   Include an alternate profile with no Classes/Feats/Spells concepts.
2. **Binding/baseline gate:** the server binds its export declarations and grants;
   clients validate advertised IDs/types and exact requests. Implement bounded
   codec/framing and mirror coverage. Test server-only schemas without a client
   Runtime, unsupported data, private/unrequested fields, missing propsets, array
   paging, object reuse and world/service replacement. Two GNS clients independently
   install the same selected data without native replicas or local rule execution.
3. **Publication gate:** complete mutation-path audit and committed-boundary
   collection/fanout. Test rejected and rolled-back edits, nested array changes,
   fields above 63, duplicate/gapped delivery, array insertion/deletion, page
   invalidation and two-peer lag/close/resync. Measure observed bytes and bounded
   retention; no throughput claim without measurement.
4. **Consumer migration gate:** move Classes and assigned-feat presentation onto
   replicated declared fields; preserve original UI and local rules parity. Retire
   the superseded Classes family only after these checks pass. Existing experimental
   IDs are never silently reinterpreted; require the new negotiated version or
   explicitly reject old routes. Add native loadout selection/record support and
   spell consumers only after their separate gate is designed and verified.

Build/test at `-j2`, never overlap builds copying fixtures with tests, and use
headless tests before graphics. No changes to installed binaries or source projects
are part of this design revision. Graphical/GPU/Windows checks remain required
for eventual activation, not claimed by inspection or the prior Classes tests.

<a id="legacy-simplification-unresolved-decisions-and-verification-of-this-design"></a>

### Simplification, unresolved decisions and verification of this design

Reuse the existing propset schema and dirty tracking, not a parallel collection
registry or one codec per NWN feature. Select only requested fields/pages; capture
once and fan out. Keep immutable rule catalogues local, and reuse transport queues,
compression and lifecycle. Begin with field replacement instead of list-edit
algorithms, recursive graph serialization or transparent remote native objects.
The schema itself is the stable layout lookup; no additional per-profile native
branches or speculative VM/scheduler rewrite is needed.

The first schema/capture gate is implemented; verification follows below. Later gates must finish these
specific details before their implementation: server-selected exports/presentation
and generation invalidation; the exact bounded dirty-batch API
and overflow behavior after auditing every mutation path; client typed read bridge
and generation invalidation; native loadout source filtering/empty-slot contract.
These remain here as local tracked design work, not undocumented assumptions.
Semantic profile/rule matching is deferred to optional local rule execution.
Normal UI activation is blocked until the server-described data contract,
complete consumer coverage and existing graphical acceptance gates are satisfied.
The later server-driven revision removes local rule/native equality from this path.

**Design verification / final self-check (docs checkpoint `1d41a796a`):** inspected actual schema/pool/value
access, dirty paths, serializer behavior, UI consumers and corpus inputs; identified
common values, explicit bounds/errors, ownership, batch paths and costs above.
The corpus scan is read-only and its results are recorded. This revision changes
only the plan, not runtime behavior; the 366-pass checkpoint remains historical
implementation evidence, not proof that propset replication exists. The full
retained requirements/coverage suffix must remain byte-identical to `04f0ccdee`.

<a id="legacy-in-process-propset-capture--implementation-and-verification-2026-10-31"></a>

### In-process propset capture — implementation and verification (2026-10-31)

**Implemented:** `smalls/propset_snapshot.*` provides Runtime batch description
and capture. Privately owned, immutable bindings retain qualified schema/field and
newtype names, local type indices, array shape and the existing pool generation.
Capture selects binding indices and ObjectHandle/range rows; outputs contain only
owned rows and contiguous int32, float32 and bool-byte buffers. Runtime types never
become wire IDs. The shared capture source has no NWN/profile-name cases, rule
lookups, script execution or resource downloads.

Scalar/fixed/component-array reads use the existing pool/array accessors without
dirty marking. The pool's non-dirty heap branch now rejects missing/invalid storage
instead of initializing or repairing it. An invalid source, binding, object,
range or value preserves the complete preceding output. Exceptions capture the
existing error-context frames before unwind, including object, schema, field,
range/total and failing element. Names are length-checked before copying. Empty
batches publish no rows; a missing propset is explicitly absent; a present empty
array or end page is explicitly present with zero values. Dynamic pages for absent
propsets retain the requested first index but have no known live total; fixed
extent/scalar and engineering bounds are still checked before reporting absence.

**Verified on Linux:** the headless workspace suite passes **119 tests**, including
**12 new capture tests**, with **2 existing optional CAF corpus tests skipped**.
The Smalls VM suite passes **55 tests**. The profile-boundary CMake guard passes;
`git diff --check` passes. The final `-j2` build has no compiler warnings/errors.
An initial test-only shadow warning was corrected before final verification.

New checks cover the standard NWN Stats/Levels schemas and a separate selected
profile defining Resonance/Sigil data with no NWN schema present. They verify
scalars, fixed primitive/newtype arrays, paged dynamic int-newtype/float/bool arrays,
full signed integer bounds, negative-zero bit preservation, clipped and empty/end
pages, unsupported strings/objects/record arrays, nonfinite floats, no missing
propset materialization, invalid/mismatched/stale ObjectHandles, stale Runtime
bindings, overlaps, field/page/object/array limits and atomic failure. Successful
capture leaves source header/storage bytes, dirty masks/flags, native object count
and VM heap allocation count unchanged. A positive control confirms the ordinary
mutable-array accessor dirties the same source. Owned values/descriptions remain
readable after source destruction and service shutdown. The bounded stress case
captures 128 pages / 16,384 integers; source arrays at 65,536 elements succeed and
65,537 fail. These are correctness observations, not throughput or latency claims.

Evidence is retained in ignored `tmp/server-client-verification/`:
`propset-capture.{log,xml}`, `propset-capture-workspace.{log,xml}`,
`propset-capture-vm.{log,xml}` and `propset-capture-build.log`. No GUI, GPU, Windows
runtime or GNS test is claimed for this in-process gate. No installed binary or
source project was changed. The retained issue ledger remains byte-identical to
`04f0ccdee`.

**Simplification / final self-check:** existing reflection, generation, non-creating
pool lookup, indexed array reads and diagnostics are reused. Names resolve once;
selected values copy into primitive buffers with a per-field dispatch. No second
schema registry, wire family, variant-per-element, persistent identity or worker
was added. Bounds/errors, owner-thread confinement, temporary pointer lifetimes,
staging memory and the bounded overlap scan are documented above; all public
transforms are plural. The narrower count/page bounds already keep primitive
snapshots below the 1 MiB ceiling. No unmeasured performance claim is made.

**Next gate:** finish canonical manifest/profile compatibility and field-grant
design, then implement negotiated bindings and bounded baselines. Dirty publication,
client mirror/consumer migration and network/UI activation remain later gates;
this checkpoint does not enable edits or declare propset replication complete.
