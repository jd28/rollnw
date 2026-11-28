> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-pending-write-storage-verification--linux-2026-10-28"></a>

### Pending-write storage verification — Linux, 2026-10-28

- Replaced the uncommitted full-store schema/API with metadata initialization,
  one pending replacement-file batch, request receipts and bounded typed history.
  Removed complete ingestion, resource/version/blob/projection tables and full-DB
  export/restore. Schema v2 refuses old/foreign databases without adoption. No
  user DB was deleted and the original Awakening project was read only.
- Acceptance captures all changed bytes/outcome in one durable transaction.
  `drain_pending_files` verifies the complete batch, uses private sibling `.rollnw`
  temporary files, preserves permissions, syncs/replaces targets and durably clears
  pending rows only when every target is durable. Open runs that same recovery
  before success. Receipts remain queryable after payload removal. Ordinary
  project files, not a complete SQL archive, hold the working project.
- The review added exact file-count/payload-byte checks to the pending header;
  deleting the last row of a two-file batch now fails recovery before any write.
  Removed unused stream-retirement state and browser-transfer limit coupling.
  Cold SQL/OS pointers are RAII boundaries; per-change bookkeeping uses indices.
- Built `rollnw_workspace_test`, `rollnw-server` and `rollnw_browser_test` with
  `-j2`. **22/22 storage tests passed** on local Btrfs (14.307 s), including
  **220 acceptance, 140 cleanup, 76 initialization and 84 native-file fault cases**.
  These 520 cases include 16 no-fault completion controls; others inject I/O/full
  errors or process exits immediately before/after boundaries. Native write,
  fsync and rename interception is Linux test-only; production has no fault hooks.
- Checks include a partially written two-file batch, missing/corrupt pending data,
  second-process ownership, symlink/hardlink/path rejection, external conflict
  preservation, failed temporary-file publication, file permissions, non-ASCII
  paths, >4 MiB data, 140 repeated writes without retained file-version/tombstone
  rows, and bounded outcomes/history with no duplicate re-execution.
- A private Awakening copy contained **5,470 resources / 85,034,995 bytes**. The
  new database initialized to **49,152 bytes** without importing these resources;
  initialization plus one stream grant took **31.908 ms** in this recorded run.
  The 53,525-byte median CAF and 4,291,754-byte largest CAF saved/reopened, and all
  unaffected file hashes matched. Pending payload tables were empty after drain.
  SQLite may retain free pages; empty rows do not mean the DB file shrinks.
- For 200 median-CAF byte edits on Linux 6.18.49 / Btrfs / Release, acceptance was
  p50 **3.595 ms**, p95 **4.156 ms**, max **6.176 ms**; subsequent native-file drain
  was p50 **6.402 ms**, p95 **7.202 ms**, max **9.688 ms**. This is storage-only
  timing, excluding native edit preparation/serialization, network, rendering,
  source-copy setup and request construction. It does not prove UI Saved latency
  or compare equivalent work with the discarded full-store design.
- Existing browser contracts passed **17/17**. An initial invocation from the
  repository root lacked its relative stdlib fixtures; rerunning from the CMake
  test working directory (`build/tests`) passed. No GUI/GPU workload ran.
  `clang-format --dry-run --Werror`, `git diff --check` and the **129-command**
  coverage audit passed. The retained requirements/history/ledger are unchanged.
- Evidence: `tmp/server-client-verification/pending-workspace-contracts-reviewed.json`
  and `pending-workspace-browser.json`; the earlier 21-test run is retained as
  `pending-workspace-contracts.json`. Source manifest SHA-256 remains
  `47500b9429aa70069d86b2e5d72d90ffa20097098585662322490019ae876bdd`.

Limitations/next gate: no live-edit controls or server startup integration yet;
creation/deletion/rename, module-wide job staging, immutable transfer capture and
VCS commands remain later contracts. Private `.rollnw` directories at every
level need project-ignore guidance when editable project creation is connected;
no existing user ignore files were rewritten. Windows runtime and actual power
removal are unverified. One pending batch intentionally blocks new mutations if
file publication fails, preserving accepted bytes and visible diagnostics.

<a id="legacy-live-protocol-gate--first-implementation-contract-2026-10-28"></a>

### Live protocol gate — first implementation contract (2026-10-28)

Tier 2 continuation, authorized by the user's follow-up. The first protocol work
covers typed property requests, canonical retry digests, outcome query/ack rows,
typed localized-field changes and exact native-handle admission. It does not
advertise editing or declare the whole protocol gate complete before subscription,
snapshot/resource-version and GNS integration checks pass.

- **Patterns & Conventions Found:** `protocol_json.cpp` already bounds messages
  to 64 KiB, JSON depth to eight, objects to ten fields and rejects duplicate keys;
  `browser_protocol.cpp` owns the existing 24 KiB binary-chunk convention. Native
  `ObjectHandle::to_ull/from_ull` explicitly pack IDs/type/version. `ObjectArray::get`
  checks a slot/version but not complete type equality; resolve must compare the
  returned native handle. Native localized editing already validates supported
  language/feminine pairs (`object_edits.cpp:5499`). Reuse these contracts.
- **Architecture Decision / data:** owned flat request rows identify the actual
  server handle, one of the three declared name fields, expected version and
  intended text/StrRef. Common input is one completed field edit; arrays allow
  1..128 unique object/field rows. Context contains store token, incarnation,
  grant generation and schema digest, never a client-selected permission. Query
  outcomes by stream/sequence/digest independently of old live handles.
- **Component Design:** `workspace_protocol.*` handles strict codecs/canonical
  request bytes and bounded change framing; invalid input clears that output row.
  Capacity mismatch leaves outputs untouched. Encoding must reject invalid UTF-8
  rather than silently replace authored text. `workspace_targets.*` holds only
  incarnation-scoped object-to-document/field-version bindings and resolves them
  against trusted session access and the native manager. It allocates no game
  IDs and persists no handles/UUIDs. Native pointers are short owner-thread borrows.
- **Implementation Map:** add those server files, tests in
  `tests/server_workspace_protocol.cpp`, and a native target-admission fixture;
  wire through existing server build flags. Extend only existing protocol helpers
  actually needed for shared chunk conversion. No client command/renderer rewrite
  or equipment session. Do not route unrecognized text commands to an interpreter.
- **Data Flow / contracts:** typed captured intent -> bounded canonical JSON ->
  digest and owned decoded request -> trusted context/permission checks -> exact
  native handle/document/version indices -> later native preparation and pending
  store. Server effect arrays -> ordered bounded change parts -> complete validated
  client payload, never partial application. A single edit is a one-row batch.
- **Build Sequence / done:** codec and malformed/bounds tests; native stale/type/
  owner/grant/schema checks; then the remaining subscription/resource/GNS design
  and integration. Tests must distinguish two fields on one creature, empty text
  vs removal, unknown languages, duplicate targets, canonical counters, stale
  incarnation, forged type and fragmented/interrupted change publication.
- **Cost/simplification:** O(request/change bytes) codec work and bounded owned
  arrays, plus O(rows log rows) duplicate checking on copied contiguous keys.
  Bind native handles once into a sorted vector; each request then resolves its
  rows with O(log mapped objects) indexed searches. Native object addresses are
  transient borrows required by the existing manager API; no stored pointer graph.
  Input and effect traversal is linear, with lookup branches dependent on input;
  these are completed-gesture operations, not render/tick loops. Reuse native IDs
  and strict JSON; no generic RPC/field-offset language,
  callback serialization, new identity scheme or per-object heap wrapper. Keep
  inactive fields out of canonical intent. No performance gain is claimed; actual
  end-to-end latency remains the later two-client editing measurement.

ASSUMPTION: these first fields use their existing native language rules and
completed gestures — affects request validation; transient previews stay local.
The authoritative server remains the only producer of accepted object effects.

<a id="legacy-live-protocol-verification--first-portion-linux-2026-10-28"></a>

### Live protocol verification — first portion, Linux, 2026-10-28

Implemented the property-request codecs, request identity, outcome/query/ack
codecs, readiness capabilities, typed change framing/assembly and native target
admission. This is part of gate 2; **gate 2 is not complete and editing stays
disabled**. No equipment prototype/session, alternative object ID or UUID was
introduced. Ordinary browsing still requires no edit database.

- The version-1 `workspace` envelope currently carries `ready`, `edit`, `outcome`,
  `query_outcome`, `outcomes_applied` and `changes_part`. Each edit holds one typed
  operation and a homogeneous row batch. These implement the corresponding
  responsibilities in the wire-kind table above; codecs themselves accept arrays
  of messages. Each `changes_part` carries the delivery identity, total size and
  offset; a complete contiguous payload is its installation boundary, without
  separate begin/end state. GNS dispatch is still to be connected.
- Native admission checks trusted context/grant/stream, explicit enabled families,
  document permission, full `ObjectHandle` equality and independent localized
  field versions. Slot/version lookup alone is insufficient: a test forges an
  Area type over a live Creature slot and proves that both binding and admission
  reject it. Destroyed/reused slots and exhausted field versions also reject.
- Canonical requests preserve row order and intended UTF-8 values; whitespace
  changes on the wire preserve identity. Unknown fields, duplicate keys/targets,
  unsupported languages/types, noncanonical counters, invalid UTF-8 and over-limit
  requests reject. Readiness advertises request rows/text bytes, document bytes,
  documents per commit, commit bytes, change rows/bytes and chunk bytes; malformed
  or differing limits reject. These remain first-property policies, not measured
  whole-module job capacities.
- Typed changes use the existing 24 KiB chunk convention. Incomplete/corrupt/gapped
  deliveries never yield a publishable effect array. Exact duplicates are ignored,
  older deliveries and superseded world/subscription packets are dropped, and a
  changed retransmission invalidates the delivery stream. Logical deliveries must
  remain ordered and noninterleaved within a subscription. Native replica mutation
  and UI invalidation are later consumers of these complete arrays.
- Simplification removed per-target tree nodes from duplicate checking in favor
  of sorted contiguous keys; the original intent order stays untouched. Raw text
  budgets are checked before building JSON, then escaped wire size is checked too.
  Shared hex conversion and bounded JSON parsing reuse the existing protocol
  helpers. There is no generic callback/RPC serializer or new transport.
- **14/14 protocol**, **9/9 native admission**, **23/23 storage/integration**, and
  **17/17 browser regression tests passed**. The storage rerun took 16.234 s on
  Btrfs and includes the same 520 fault/control cases and private Awakening-copy
  checks recorded above. The added integration test encodes/decodes a typed intent,
  saves prepared bytes, reopens/drains the store, resumes its authenticated stream,
  queries the old request and acknowledges the same durable receipt. Changing the
  old request's incarnation with the same sequence rejects; no duplicate file
  mutation or live-handle resurrection occurs. The fixture's prepared bytes are
  storage test data, not evidence of a completed native property transform.
- Built the server and dedicated tests with `-j2`; final incremental source builds
  are warning-free. No GUI workload ran. Formatting, whitespace checks and the
  129-command ledger audit pass; the retained historical requirements/ledger match
  the read-only commit byte for byte. Windows execution remains unverified.
- Evidence under `tmp/server-client-verification/`:
  `workspace-protocol-contracts.json`, `workspace-target-contracts.json`,
  `pending-workspace-protocol-integrated.json`, `workspace-protocol-browser.json`.

Remaining gate-2 work at that checkpoint: authenticated stream negotiation/dispatch; native graph
traversal and snapshot binding manifests; immutable resource revisions/transfer
capture and their exact retention budget; subscription barriers and bounded
post-snapshot deliveries; GNS control/bulk scheduling and two-client integration.
No editing capability is announced by the application yet. Only after those
checks pass does gate 3 connect the native name transform and existing Details
controls, with server-authoritative effects and personal undo/redo.

<a id="legacy-session-transport-implementation-contract--2026-10-28"></a>

### Session transport implementation contract — 2026-10-28

Tier 2 continuation after checkpoint `547885a11`. This portion connects durable
retry-stream ownership and outcome reconciliation to the existing GNS listener.
It must pass before native document subscriptions and authoring are enabled.

- **Patterns & Conventions Found:** `transport_gns.cpp:159` releases the existing
  dependency-first handshake, and its connection table already owns admission,
  slot reuse and disconnect cleanup. `network_gns.cpp:71` bounds peer queues to
  256 KiB; the receive pump consumes at most 64 messages. `workspace_store.cpp`
  already creates streams, verifies resume-secret hashes against a trusted
  principal and provides durable outcome/query/ack transforms. Reuse those paths.
- **Architecture Decision / input:** add bounded typed stream discovery/open/
  resume messages to `workspace_protocol.*`; requests come from at most eight
  admitted loopback clients. Common activity is an outcome query/ack on an already
  attached stream; open/resume are connection-time work. Stream numbers and
  receipts survive restarts, while connection grants/incarnations are volatile.
  No actor, equipment, client role or local object pointer is an input.
- **Component Design:** the existing `Connection` row records one attached stream
  and the accepted grant generation. A cold attach operation binds an already
  recovered store and host-declared schema to an empty browsing transport.
  The store borrow outlives the transport. Current attachment advertises no edit
  operations; new mutations remain forbidden. Keep discovery explicit so existing
  browsing clients do not receive unfamiliar unsolicited messages.
- **Implementation Map:** extend `workspace_protocol.*` and `transport_gns.*`,
  add `tests/server_workspace_transport.cpp`, and wire a dedicated headless test
  target. Extend codec tests. Ordinary startup must recover an existing pending
  store before loading a directory project, without creating a DB to browse;
  add that lifecycle path to `WorkspaceStore` and `tools/server/main.cpp` with
  private-project tests. No source-project test mutation or new command-line mode.
  If recovery opened an existing store, the actual standalone host attaches it
  before readiness, with a digest of `rollnw.workspace/1;operations=0`. This is an
  explicit empty operation set, not native property-schema verification. Test
  reconciliation against the executable after normal browser startup; hosts
  without metadata still create no DB and expose no workspace stream service.
- **Data Flow / batch contract:** admitted messages -> dependency/current-grant
  check -> owned stream rows -> store create/resume/query/ack -> bounded correlated
  replies. Wire codecs operate on spans; the existing 64-message pump is the
  owner-thread processing batch. Reject foreign stores/streams, duplicate stream
  attachment, changed grants, malformed payloads and unsupported directions.
  A second live owner receives busy; disconnect releases only the attachment,
  never the durable stream. Querying an old accepted request does not execute it.
- **Cost / platform:** Linux loopback GNS, single kernel/store owner, synchronous
  SQLite durability and bounded transport queues. Busy checks scan at most eight
  connection rows; only connection open/resume and explicit acknowledgments write
  metadata. Queries read bounded retained receipts. No background heartbeat DB
  writes, extra thread, RPC framework or duplicate connection table. GNS/SQLite
  pointers are existing cold API borrows; active attachment lookup uses indices.
- **Build Sequence / done:** malformed stream codecs; two real GNS clients with
  independent streams; foreign query/ack rejection, busy resume, reconnect and
  restart reconciliation; grant/service replacement fencing; read-only browser
  compatibility; startup recovery/no-DB tests. Failures must not expose another
  stream's receipts or advance its acknowledgment. Build with `-j2`; no GUI load.

ASSUMPTION: the current loopback admission represents one local workspace owner;
the stream secret distinguishes that owner's independent clients. This supports
local reconnection, not verified remote principals. The host supplies the schema
digest; native schema validation and editing remain the later property gate.

Simplification: use the existing connection lifecycle and storage receipts;
do not add a second session registry or persist live handles. Discovery and store
attachment are singleton host lifecycle boundaries; all request transforms use
the established batch path. Remaining snapshot retention/resource-version and
native authoring questions stay in the implementation gates above.

<a id="legacy-session-transport-and-startup-verification--2026-10-28"></a>

### Session transport and startup verification — 2026-10-28

The stream/reconciliation portion now runs through the real standalone server.
**Gate 2 remains incomplete and authoring remains disabled.** No actor/equipment
session, project copy or full-module database import is required. A directory
open recovers an existing pending-write database before dependency loading and
holds its owner lock until shutdown. With no metadata, browsing creates neither
the database nor its lock. An existing store exposes explicit workspace discovery
after dependency acknowledgment and advertises `can_edit=false, operations=0`.
Current clients receive no unsolicited workspace messages.

- **22/22 GNS/host tests passed** (4.385 s): 12 workspace stream tests, three
  executable-startup tests and seven existing transport tests. Two clients own
  independent durable streams; foreign queries/acknowledgments and invalid
  watermarks reject. Resume requires the secret and current context, and an
  already attached stream returns busy. Disconnect releases the live attachment;
  reconnect/restart can retrieve the original receipt. Exact old typed requests
  return retained outcomes without resolving old handles or executing an edit.
  Altered requests with the same sequence reject. Expired streams cannot resume,
  query a live receipt or acknowledge outcomes. Grant/service/store replacement
  fences connections. New typed mutations remain forbidden.
- The actual executable test leaves a pending module update that removes a
  deliberately missing HAK. The child becomes ready only after recovery writes
  the corrected native module, then the normal browser connection downloads its
  catalog/startup assets. Workspace discovery/resume/query over that same GNS
  connection retrieves the old committed outcome and matching file watermark.
  A competing owner is refused and graceful shutdown exits successfully. A
  second child test browses without creating metadata and rejects workspace
  discovery as unavailable; a third refuses a foreign database before readiness.
  These tests use private projects and separate temporary client caches.
- **27/27 storage tests passed** (13.981 s), including the existing 520 injected
  fault/control cases and a private Awakening copy. The new startup tests cover
  absent metadata, existing unrelated caches, two-file recovery/ownership and
  malformed/incomplete private state. An additional foreign SQLite hot-journal
  test reproduced an unintended recovery during the old SQL format probe. The
  wrapper now checks SQLite's fixed header/application/schema fields read-only
  before opening it; rejection preserves both foreign DB and journal bytes.
  The SQLite engine is unchanged. Expired outcome acknowledgments also reject.
- **17/17 protocol tests** and **17/17 browser regression tests passed**. Stream
  codecs reject inactive/unknown fields, invalid secrets, noncanonical counters
  and server-reply directions. Application browse/navigation guards are unchanged.
  The new GNS tests initially required sandbox approval for loopback sockets;
  approved runs passed. The initial positive child fixtures lacked `repute.fac`;
  copying the tracked faction fixture corrected the test input before the final
  successful run. Neither failure was treated as passing evidence.
- Built at `-j2`, without a concurrent GUI workload; final incremental compilation
  was warning-free. No application UI behavior or native property mutation was
  exercised by these headless tests. Windows runtime, physical power-loss
  durability and GPU validation remain unverified for this new portion.

Evidence under `tmp/server-client-verification/`:
`workspace-session-transport.json`, `workspace-session-storage.json`,
`workspace-session-codecs.json`, and `workspace-session-browser.json`.

Simplification/self-check: reuse the existing connection rows, admission, GNS
pump, durable stream/receipt methods and normal browser startup. The only new
connection state is the accepted grant generation and attached stream number.
Requests are owned typed rows processed by the existing bounded receive batch;
no secret is logged or retained in a connection. Host attachment and startup
recovery are singleton lifecycle operations. Error boundaries, expiry, retained
receipt replay, no-DB browsing and foreign metadata preservation are tested.
The cost remains bounded metadata I/O and at most eight-row attachment scans;
the timings above are test durations, not editing-latency measurements.

Remaining gate-2 work: native graph traversal and exact snapshot bindings;
resource revisions/immutable capture with a completed retention budget;
subscription barriers and bounded post-snapshot deliveries; control/bulk
scheduling; client stream/outbox integration; and renewal of attached-stream
leases on accepted authenticated activity before enabling editing. Currently
creation/resume renew the seven-day lease; queries/acknowledgments do not renew
it, and expiry rejects until a new stream is opened. That narrower behavior is
safe for this reconciliation-only host but does not yet satisfy the editable
activity-renewal contract. The subsequent native name transforms, normal Details
controls, personal undo/redo, graphical acceptance and measured edit latency are
still gates 3–4, not completion claims for this checkpoint.

<a id="legacy-native-snapshot-binding-implementation-contract--2026-10-28"></a>

### Native snapshot binding implementation contract — 2026-10-28

Tier 2 continuation after `13f0e1bf6`. This step supplies the graph/mapping
transforms needed by the snapshot gate. It does not enable property writes or
claim that snapshot transfer/subscription installation is finished.

- **Patterns & Conventions Found:** `Area.cpp:380` walks nine typed child arrays
  but skips failed children; `Inventory.cpp:324` and `Equips.cpp:123` can likewise
  drop contained instances. `blueprint_references.cpp:180` already checks child
  signatures and `:319` traverses native ownership, but also owns client command
  and replacement policy. Reuse their collection/validation semantics in a small
  server component, without linking client policy or moving the interior library.
  `workspace_targets.*` supplies full-handle checks and the 100,000-object bound.
- **Architecture Decision / data:** transform batches of loaded area/creature
  roots into flat, breadth-first rows: actual handle, parent row, typed collection,
  index/slot, inventory position/infinite flag, ResRef and reference provenance.
  Parent indices describe only bootstrap structure. Root area children are native
  instances; children of a blueprint graph are materialized references, following
  the existing serialization profiles. Validate complete instance JSON snapshots
  against these rows before a receiver may pair them with its local graph.
  Mapping preserves server identity even when local allocation order differs.
- **Observed inputs/common case:** the existing corpus has 609 CAFs (median
  53,525 bytes, maximum 4,291,754), with typed area collections and recursively
  contained items. The tracked Drorry blueprint has five inventory references and
  three occupied equipment slots. Ordinary snapshot work happens on document
  open/resync, not each frame or scalar update. Shapes are stable during capture;
  live handles and service generations are volatile. No UUID is read or assigned.
- **Component Design / batch contract:** new `workspace_graphs.*` accepts spans of
  root descriptors and produces owned graph arrays, then checks caller-owned,
  frozen native JSON DOMs and builds sorted server-to-local handle rows. Inputs
  and native objects must remain pinned on the kernel owner during a call; no
  native/JSON pointers survive. Batch failure leaves previously published output
  untouched. Up to 64 roots, 100,000 total objects and 64 ownership edges in a
  path; reject unsupported roots, duplicate/shared ownership, cycles, stale or
  forged handles, unresolved references, malformed collection metadata and
  incomplete/reordered graph structure. Local resolution also checks incarnation
  and service generation. Parsing, byte caps and reference remapping remain the
  later snapshot transport/install boundary, not implied by a DOM check.
- **Implementation Map / Data Flow:** add `lib/nw/server/workspace_graphs.*`,
  extend `nw-server` sources and the dedicated native-target test executable.
  Native roots -> bounded graph rows -> exact snapshot shape validation -> local
  graph comparison -> complete replica map. Reuse native serializers in tests;
  exercise independent allocations, every area collection, nested inventories,
  store lists, references, dropped children and stale handles. Read representative
  real CAF/blueprint fixtures without changing their source files.
- **Cost/platform:** Linux CPU, a single kernel owner and the existing pointer
  arrays/component tables. One linear breadth-first traversal plus bounded hash
  membership checks; mapping sorts O(N log N) once and resolves later batches by
  binary search. Memory is O(N) flat rows plus temporary validation indices.
  Native pointers are short borrows required by current object storage; persisted
  topology uses indices. No network wait, filesystem write, thread, object-ID
  allocator or native object destruction occurs in these transforms.
- **Build Sequence / done:** collect and validate native graphs; match frozen
  snapshot shapes; bind and resolve independent replicas; run adversarial/native
  fixture tests and the existing admission regressions. Build `-j2`, no GUI.
  Done requires no partial map publication, complete nested ownership coverage,
  correct reference provenance and rejection of missing/extra/reordered children.

ASSUMPTION: callers hold the graph stable during capture/validation — affects
the owner-thread borrow contract; subscription barriers will enforce that at the
transport gate. The snapshot DOM contains serialized native **instance state**,
including expanded runtime items; provenance rows preserve which objects came
from blueprint references. This does not authorize writing those expansions back
into an authored blueprint. Source-format fidelity and missing children during
the server's initial source load still need their separate admission checks.

Simplification: numeric parent/collection/index coordinates replace allocated
path strings and recursive tree nodes; one traversal serves area and creature
roots and both server/client graphs. Snapshot pairing never allocates a new
identity or reloads existing observers. Do not add transfer retention, mutation
callbacks or a general graph framework before their concrete callers exist.
Embedded spatial/local/propset object references must be translated before an
actual snapshot is installed; this step only publishes a validated handle map,
and cannot yet install raw serialized server IDs as client state.

<a id="legacy-native-snapshot-binding-verification--2026-10-28"></a>

### Native snapshot binding verification — 2026-10-28

**24/24 native tests passed** (15 graph tests plus nine existing admission tests,
0.524 s total). This verifies the bounded graph/mapping component; it is not yet
called by the application or exposed as a snapshot protocol capability.

- All nine area collections, nested bags, placeable inventories, five store
  categories, equipment slots and exact inventory positions/flags are covered.
  Blueprint materialization retains reference provenance; inspecting/mapping a
  blueprint does not rewrite its children as inline authored objects. The native
  GFF area fixture and JSON creature fixture round-trip through existing loaders
  and serializers into independently allocated local handles.
- A deliberately malformed contained item demonstrates the existing loader's
  warning-and-skip behavior. The loaded root survives, but binding rejects its
  missing child and publishes no replica map. Tests also reject extra children,
  changed coordinates/ResRefs, bad slots, forged types, reused native slots,
  duplicate/cyclic ownership, unresolved references, corrupt manifest order,
  wrong documents/incarnations and kernel-service replacement. Failed output
  batches preserve the previous map; empty batches and the depth/count bounds
  are explicit.
- Read-only real-corpus tests validate the original CAF shape, reserialize native
  state and pair a separately deserialized graph: `pl_krooks.caf.json` is 53,525
  bytes / **27 objects**; `z_loot_gen.caf.json` is 4,291,754 bytes / **638 objects**
  (area + nine stores + 628 items). Before/after file hashes match:
  `26ce492be309e730f5c492dc277d4e6feaafb2c97bd8e78a78cc82a6d9cecc56`
  and `ecac9e36ca00a60ebe089145fe072ea20eecfbc6ee73c5f27ffcc53fa0dd2fa2`.
  This is headless graph validation using the test resource installation, not
  a new 40-HAK/custom-string/rendering acceptance result.
- **17/17 existing protocol tests passed**. Native build/checks use `-j2` and no
  GUI workload. Initial tests found an unhandled empty native `Variant` in an
  unused equipment slot; the traversal now recognizes it. The test helper also
  now stops a failed capture before indexing its empty output. The real-corpus
  fixture path was corrected to `shared/areas` before the successful run.
- **22/22 transport/actual-host regressions passed** (4.652 s). The server link
  check exposed a stale local GNS build referencing removed
  `libprotobuf.so.36.0.0` / `libutf8_validity.so.36.0.0`; installed libraries are
  36.1.0. Reconfiguring, rebuilding at `-j2` and reinstalling GNS into the existing
  `build/gns` prefix restored linking/startup, then the approved loopback test run
  passed. No dependency sources, packages or product install rules changed.
  Existing external-project stamps do not automatically notice this system ABI
  replacement; automatic rebuild tracking remains a build follow-up.

Evidence: `tmp/server-client-verification/workspace-native-graphs.json` and
`workspace-graphs-codecs.json`, plus `workspace-graphs-transport.json`.
Test elapsed times are not editing latency or
native-memory measurements. Windows runtime remains unverified.

Simplification/self-check: one bounded breadth-first transform serves both native
server graphs and receiver graphs. Numeric parent/collection/index rows avoid a
second object registry, per-object tree nodes and path allocations. Maps sort
once and later batches resolve by exact handle; no callbacks, native allocations,
source writes or persistent IDs are added. Snapshot DOM borrows stay within the
call. Batch ownership/lifetime, bounds and rejection behavior are documented and
tested. The retained requirements/ledger are unchanged and all 129 audit command
IDs remain represented.

Remaining snapshot work is explicit: complete immutable byte/revision retention,
bounded wire assembly, subscription barriers, source-format fidelity and full
property validation, and translation of embedded object references before native
publication. Shape equality alone cannot detect exchanged objects whose type,
ResRef and ownership metadata are identical but property values differ. Native
spatial/local records can contain ObjectIDs; generic propset JSON can encode
ObjectHandles. The current NWN1 handle fields found in `CreatureCombat` are
transient and skipped by serialization, but a changed/custom schema must still
be checked. No raw server IDs may be installed as client references. These
requirements remain part of gate 2; UI editing/undo and graphical acceptance have
not been enabled by this component.

<a id="legacy-superseded-full-store-experiment--historical-evidence"></a>

### Superseded full-store experiment — historical evidence

**Withdrawn 2026-10-28.** The following records describe the uncommitted
complete-workspace database experiment authorized on 2026-10-27, before the user
rejected that storage choice. They preserve measured results and reusable failure
cases; their full-store schema, ingestion, metadata caps and backup assumptions
are not implementation requirements. Nothing here establishes that the revised
pending-write design passes gate 1. No project was migrated and this experiment
is not connected to normal server startup. Do not continue it as the foundation.

1. **Frame/data:** ingest the manifest and complete declared authored roots into
   the server store, then transform bounded complete-resource change batches
   into atomic resource revisions plus request outcomes. Existing `project.cpp`
   owns UI/import concerns; do not link it into the headless server. Reuse the
   manifest v1 layout, browser path rules, vendored SQLite and OpenSSL. Existing
   single-file publishers lack checked durable multi-resource acceptance.
2. **Platform/cost:** Linux local filesystem, synchronous single-owner SQLite,
   bounded RAM and existing 64 KiB transport constraints. Cold import/recovery
   verifies O(workspace bytes); commits process O(changed bytes) plus bounded SQL
   metadata scans, with journal and sync cost measured separately. Use at most two compiler jobs. Windows
   filesystem/locking branches require later runtime evidence.
3. **Inputs/common case:** immutable opaque resource bytes, logical UTF-8 paths,
   positive resource/revision/stream counters and canonical request digests.
   Most bytes stay unchanged; the common commit replaces a few already imported
   documents. The measured 4,291,754-byte CAF must fit. Preserve unknown assets
   exactly; native semantic editability is checked at the later authority gate.
   Source changes during import, invalid paths, excessive bytes, stale revisions,
   missing/corrupt blobs and uncertain SQL results fail explicitly.
4. **Transform/contracts:** complete inventory -> bounded staged blob/resource
   transactions -> revalidated inventory -> durable bootstrap-complete marker;
   prepared change rows -> validate/deduplicate -> one SQL transaction -> owned
   outcomes. Store/lock are genuine single-owner RAII resources; input/output
   rows use batch spans and owned byte arrays. File projection, backup and export
   are derived consumers, never the commit authority. No kernel object borrows.
5. **Implementation map/simplification:** add `workspace_store.{hpp,cpp}` and a
   small private `workspace_files.{hpp,cpp}` for checked paths, OS locks, file
   synchronization and replacement. Add headless store/fault tests and CMake
   wiring. No network/GUI dependency, SQL wrapper framework, second database,
   worker, persistent object-ID scheme or new project format. Synchronous
   export/backup holds the owner; concurrent job scheduling waits for a real
   caller. Keep unresolved platform evidence here.
6. **Done/verification:** bootstrap exact bytes (including unknown assets),
   atomically change two documents plus metadata/outcome, reject a second owner,
   reopen without source files, deduplicate retries, reject conflicts/corruption,
   preserve externally modified files, and verify complete export/backup.
   Exercise abrupt process exits and SQLite write/sync faults, not just success
   cases. Update this section with observed results and remaining gates.

ASSUMPTION: source/dependency files are quiescent during cold import — affects
the inventory recheck; no claim of atomic import from concurrently edited files.
ASSUMPTION: a local filesystem honors OS locks/sync — affects power-loss durability;
fault injection verifies integration ordering, not the physical drive firmware.

Implementation details and simplification decisions:

- `WorkspaceStore` owns one connection and one OS lock; all public data operations
  accept batches. Bootstrap/open, stream attachment and complete export/backup
  are singleton owner operations. SQLite and OS handles are cold RAII resources,
  not pointer-heavy object access paths. Native objects are not touched.
- Bootstrap stages at most 64 resources / 8 MiB per transaction; a resource larger
  than that byte budget is staged alone, up to the existing 256 MiB resource cap.
  Only one source resource is owned in memory at a time. A durable private
  bootstrap marker identifies interrupted initial schema creation; unknown
  databases, including foreign SQLite databases, are never reset or adopted.
- Complete document bytes, resource heads, metadata, inverse/event payloads and
  terminal outcomes commit together. The store fences uncertain SQL results,
  retains bounded outcomes/history, and expires old streams without reusing IDs.
  Restoring backups establishes a new retry domain. Native semantic preparation
  and actual undo application belong to the following authority gate.
  The 100,000-row storage metadata cap includes retained resource tombstones;
  reclaiming those rows belongs to the resource-lifecycle gate, before enabling
  repeated create/delete operations through the UI.
- File projection compares expected hashes and uses checked publication. Complete
  export/restore recreates declared empty roots. These cold jobs hold the owner;
  asynchronous transfer pins and incremental network reads must be added at the
  protocol gate before concurrent resource transfers are enabled. There is no
  unused background worker or asynchronous job/pin framework in this slice.
- Use the existing `nw::path_to_string` conversion, as requested. No `u8path`,
  `u8string` or `char8_t` path conversions were added. Windows logical paths reuse
  the already-vendored Nowide conversion at the native filesystem boundary.
- The SQLite CMake library source list no longer includes `shell.c`: its CLI
  `main` was being selected ahead of GoogleTest's entry point. SQLite engine
  source is unchanged. Store sources/crypto linkage are enabled within the
  existing server build option, preserving core-only build dependencies.

Remaining platform/integration gates:

- Windows locking, Unicode paths, file replacement and crash recovery need an
  actual Windows run. Win32 file flush/write-through publication is implemented;
  there is no claim of POSIX directory-fsync equivalence or measured power-loss
  durability on Windows. Exclusive directory publication for macOS export/restore
  currently returns an explicit unsupported-platform error.
- External writers must be quiescent during import and project publication.
  Hash checks detect observed changes; they cannot make a filesystem rename into
  a compare-and-swap against an uncooperative concurrent writer. Conflicts leave
  the database readable/exportable and preserve detected external changes.
- This slice exposes a tested internal store API. Existing server startup and
  the client stay read-only. `--workspace` hosting, dependency/schema binding,
  leased chunks/snapshots, native `ObjectHandle` authority, event codecs, outboxes
  and editable controls are the next gates. Persistent object identity stays
  explicitly deferred.

Storage gate verification — Linux, 2026-10-27:

- Built `rollnw_workspace_test`, `rollnw-server` and `rollnw_browser_test` with
  `-j2`. The headless storage suite passed **27/27** on local Btrfs; existing
  browsing contracts passed **17/17**. The mutation coverage audit still reports
  all **129** registered command IDs. No GUI or GPU workload was needed for this
  storage gate, and no editing controls were enabled.
- The storage suite includes **300 commit recovery trials**, **324 bootstrap
  recovery trials**, and a projection crash after file publication. The two
  sweeps include eight no-fault completion controls; remaining trials inject
  I/O/full-disk errors or exit immediately before/after SQLite write, sync,
  truncate and journal deletion. Recovery checks complete documents, metadata
  and correlated outcomes together. This verifies integration/recovery ordering,
  not physical-drive firmware or actual power removal.
- Additional cases cover a second process holding the owner lock, changed
  duplicate requests, gaps, bounded outcome/history expiry, retained version
  reads, incomplete bootstrap, unknown/foreign database protection, corrupt
  blobs, file/directory/case conflicts within a batch, lost source files,
  interrupted projection, declared empty roots, backup restoration into a new
  retry domain, and native-path conversion. All destructive/fault tests use
  unique temporary projects.
- A temporary copy of Awakening preserved **5,470 authored resources /
  85,034,995 bytes**, including its 433-byte manifest; every resource was compared
  with its source bytes. The 53,525-byte median CAF and 4,291,754-byte maximum CAF
  committed and reopened successfully. The original project was read only.
- On Linux 6.18.49 / local Btrfs / Release, recorded warm-source import time
  changed from **19,707.789 ms** with per-file transactions to **981.278 ms** with
  the bounded batches. These are two recorded runs, not a statistical startup
  guarantee. The final run's 200 median-CAF byte commits measured p50 **10.134 ms**,
  p95 **15.266 ms**, max **18.081 ms**. They exclude native edit preparation,
  serialization, networking, projection and rendering, so they do not establish
  end-to-end Saved latency. Earlier `/tmp` measurements used tmpfs and are kept
  separately rather than presented as persistent-disk timing.
- Evidence: `tmp/server-client-verification/workspace-storage-contracts-reviewed.json`,
  `workspace-storage-contracts-btrfs.json` (before batching),
  `workspace-storage-contracts-final.json` (first batched run), and
  `workspace-storage-browser-regressions.json`. Source manifest SHA-256 is
  `47500b9429aa70069d86b2e5d72d90ffa20097098585662322490019ae876bdd`.

Final self-check: the implementation uses the observed native project layout,
explicit row/byte limits, owned batch data, one database/lock owner and checked
error boundaries. Simplification removed per-file bootstrap commits, unnecessary
collection when no history expires, duplicate path conversion, and the SQLite
shell entry point from the library target. No new editor, networking in resource
loaders, native object layout, VM scheduling or object-identity policy was added.
This was the old experiment's Linux result. Its replacement pending-write
verification above is the current gate-1 evidence; do not use this experiment
as proof of the revised persistence contract.

<a id="legacy-later-stages-and-unresolved-decisions"></a>

## Later stages and unresolved decisions

1. Authoritative editing: implement the [specified foundation](009-frame-and-boundary.md#authoritative-editing-design)
   in its gated order: pending-write autosave/recovery, server `ObjectHandle` targets,
   typed operations/events, durable outcomes and personal conditional undo/redo.
   Persistent object identity is explicitly deferred; it is not a prerequisite
   for this live-handle slice. Cross-incarnation remapping remains gated on it.
2. Full editing coverage: all command/direct-write families in the ledger below,
   multi-document operations and acceptance tests per family.
3. Verified remote access: server proof/trust, privileged keys/roles then normal
   login, broker admission/revocation. Fingerprints alone are not verification.
4. Gameplay/connected worlds: isolated preview, authoritative simulation, group
   character vault, travel/handoff recovery, clocks/pause/shared records.
5. Concurrency: serial workloads first, then bounded measured area investigation.

Decisions specified above supersede matching open questions in the retained
records. Other unresolved questions remain at their later gates, including the
user-deferred persistent-identity choice. No implementation stage starts merely
because browsing works. The user authorized a storage experiment, then rejected
its full-project database model; the current work is the revised design, with
the pending-write storage gate authorized on 2026-10-28. Full-module job staging/limits, bounded immutable transfer
capture, restore/fork workflow, any explicit version-control command, and Windows
durability remain explicit design or runtime gates in this issue. No existing DB
or authored file is deleted by this revision.

<a id="legacy-display-projection-and-compression-revision--2026-10-28"></a>

### Display projection and compression revision — 2026-10-28

This user-directed revision supersedes earlier instructions to bootstrap every
client view from a complete serialized native graph. Server persistence still
serializes complete affected documents for autosave; **that is not the view
transfer payload**. `4af4a1f1c`'s native graph checks remain useful validation
evidence and server-side machinery. They do not mandate sending every contained
item to the client. Existing read-only CAF loading remains until its replacement
passes graphical parity; no new UI or interior-library rewrite is authorized.

- **Frame / platform:** retain the normal UI on Linux/GNS, single native owner,
  synchronous resource loaders and existing renderer. The common case is viewing
  an area and receiving small object/tile changes. Send only the current display
  and requested editing data, with bounded compression. Plan B is to leave the
  existing read-only path enabled while a missing projection adapter is completed,
  not silently fall back to a whole-document editable replica.
- **Patterns & Conventions Found:** `browser_catalog.cpp:123` already produces
  compact width/height/tileset/tile data for minimaps. `ObjectComponentSystem.hpp`
  defines spatial and visual state/rows; `render/docs/visual_asset_protocol.md`
  explicitly lowers gameplay/appearance/equipment decisions into model/light
  rows, including toolset visibility flags. Reuse that boundary. The renderer
  still has native compatibility reads, e.g. `preview_scene.cpp:2517` reads
  creature equipment during model assembly; audit these instead of assuming the
  visual rows alone already cover every rendering input. `CMakeLists.txt` already
  includes Zstd 1.5.6. Do not add a compression dependency or use the EE resource
  container header as a network envelope.
- **Architecture Decision / batch contract:** native server state -> explicit
  subscribed projection rows -> bounded encoded/compressed frames -> complete
  validated view -> existing scene/workbench adapters. View arrays are owned
  contiguous rows with server `ObjectHandle`, schema/generation and component/
  field versions; local lookup indices are presentation-only. Capture at S and
  register interest at the same owner boundary, then deliver relevant typed
  changes after S. Missing data has an explicit unloaded state, not a default
  simulation value. No client gameplay policy runs merely to reconstruct an
  equipped item's visible model; the authority supplies resolved visual changes.
- **Cost:** server projection cost scales with acquired tile/object/field rows;
  compression and decompression add CPU work per bounded frame. Client memory
  scales with those rows and referenced assets, not unrequested nested inventory
  graphs. Existing resource loaders still consume completed cached files before
  rendering. Native pointers are temporary owner-thread extraction borrows;
  wire rows contain values/resource identities, never intern-table pointers or
  native addresses. No new worker until actual CPU/latency measurements justify
  one. No cross-client compression dictionary or persistent cache identity work.

| Consumer / interest | Required data | Excluded until requested |
| --- | --- | --- |
| Catalog/tree/minimap | Existing names/hierarchy and compact tile arrays for visible thumbnails | Full area/object graphs |
| Area drawing and picking | Dimensions/tileset/cells; required environment/light state; visible object handles, types, transforms, resolved visual/animation/material rows and referenced asset identities | Store stock, pack contents, scripts/locals, progression and unrelated simulation state |
| Editor overlays | Explicit enabled-layer geometry/labels/handles for regions, waypoints, stores and other helpers | Full hidden-object property records merely to show a marker |
| Active Details fields | Requested typed values, language/StrRef data, field versions and admission/read-only state; names remain the first editable family | Unopened inspector sections and unrelated properties |
| Tile painting | Current cells, grid/tileset/height/terrain constraints and active palette metadata; send changed-cell batches to the server for validation | Every area's object graph, unrelated blueprints and gameplay state |
| Later inventory/equipment editing | Explicit requested collection membership/positions and the item fields/icons needed by that workbench; appearance changes also update visual subscriptions | Other containers and whole authored items merely to draw an equipped weapon |

Tile painting remains a later authoring family; this revision defines the data
boundary and does not enable that mutation ahead of the name-edit slice. Toolset
interest may include more objects/editor overlays than a player's visibility set,
but the baseline per-object display data remains comparable to gameplay.

**Observed sizes (read-only source experiment):**

| Input | Original CAF bytes | Current hex payload bytes, excluding headers | Existing tile-only JSON | Tile JSON with Zstd level 3 |
| --- | ---: | ---: | ---: | ---: |
| `pl_krooks.caf.json` | 53,525 | 107,050 | 598 | 151 |
| `z_loot_gen.caf.json` | 4,291,754 | 8,583,508 | 598 | 137 |

Both examples have four tiles. Krooks has 26 placed objects; the loot area has
nine placed stores, with the previously measured graph containing 628 contained
items. The 598-byte payload is exactly the existing **tile/minimap projection**,
not a claim that it can draw the complete scene or operate every editor tool.
Object visuals, environment, identifiers and editing fields add data and need
their own measurements. Already installed base-game/HAK assets remain local;
module-owned model/texture resources still require acquisition when needed.
The current browser also classifies most non-document module resources as startup
assets (`browser_catalog.cpp:27`). Audit this separately: retain required startup
schemas/tables/services, but acquire model/texture assets from the active view's
dependency set rather than sending every module asset just because it is present.
Resource precedence and completed-file-before-loader requirements still apply.

Size experiments used the installed Zstd CLI 1.5.7, level 3, and verified lossless
round trips. Whole source files compress to 4,690 / 33,879 bytes respectively;
independent 24 KiB chunks total 5,754 / 152,005 compressed bytes excluding headers.
These are size measurements, not transport latency or performance evidence for
the vendored 1.5.6 implementation. Original source hashes match the native graph
evidence above. Results: `tmp/server-client-verification/workspace-view-transfer-sizes.json`.

**Withdrawn experiment:** the uncommitted full-native-snapshot transfer draft was
archived under `tmp/server-client-verification/withdrawn-full-snapshot-draft/`
and removed from application/library/test sources after the user's correction.
Its 11 framing/barrier tests and 26 passing GNS regressions do not establish the
right data contract. The large synthetic 4,291,754-byte GNS test failed its
30-second deadline: the server had queued 3,465,216 raw bytes, with GNS reporting
a 262,144-byte/s send rate; the small peer completed independently. This used
hex framing and is evidence to measure actual wire costs, not a product latency
target. No source projects or user databases were modified. Earlier committed
read-only/session/native-graph work is retained.

**Implementation Map / next gate, before resuming transfer code:**

1. Enumerate actual consumer fields in `preview_scene.cpp`, tile preview/picking,
   and the active Details adapters. Define flat display rows by reusing the
   existing spatial/visual protocol, adding only observed missing inputs. Verify
   inventory contents cannot affect display except through explicitly resolved
   visual rows. Complete the per-object/per-area row and decoded-memory budgets.
2. Define additions/removals to view/inspector interest and the S boundary so
   opening one inspector/area does not resend unchanged open views. Complete
   bounded binary/compression framing and the receiver's unloaded/loaded state
   contract. Native source fidelity stays on the authority; partial display
   replicas must not masquerade as complete native objects to scripts/commands.
3. Audit startup versus referenced-asset acquisition alongside the view rows.
   Measure raw/framed/compressed bytes, CPU and peak memory against both corpus
   examples and representative creature/area fixtures, then implement the thin
   adapters in the server protocol, existing client browser/workbench boundary
   and renderer ingestion. No networking in `ResourceManager`; no recursive
   graph expansion merely because the native serializer supports it.
4. Prove visual/picking/tile parity, selected-field inspection, two-client
   ordered changes, bounded decompression failures and control responsiveness
   under bulk load before enabling names. Repeat source-integrity/audit checks.
   Linux/Windows graphical evidence and measured edit latency remain separate.

ASSUMPTION: the existing visual-row boundary can support a thin client scene
adapter after its remaining native reads are inventoried. If that requires a
substantial renderer/core rewrite or a changed UI, stop and revise this plan
before implementation. Exact display/inspection rows, budgets and compression
level remain local open design questions in this section, not silently chosen
defaults. This is a revised contract and measured input investigation, not a
claim that projection installation or compression is already implemented.

Simplification: do not transfer unseen state at all; resolve appearance once on
the authority; reuse gameplay visual rows and existing tile extraction; acquire
editing fields only with interest; use independent bounded compression frames.
Compression supplements data selection rather than justifying full document
copies. Verification for this revision consists of source inspection, the
lossless size experiment, unchanged source hashes and retained ledger checks.

<a id="legacy-display-consumer-audit-and-first-adapter--2026-10-28"></a>

### Display consumer audit and first adapter — 2026-10-28

Tier 2 continuation, with a bounded renderer-adapter implementation in this
checkpoint. The user's further clarification retains access to large loot/store
inventories when explicitly opened, using compact compressed batches; it does
not authorize a loot-system migration. The ordinary area view excludes those
contents. Existing native storage and the current read-only connection remain.

**Patterns & Conventions Found / observed reads** (source at `06f5f15e1`):

| Consumer | Actual inputs / proposed view boundary |
| --- | --- |
| `preview_scene.cpp:4330–4435` area and tile assembly | Width/height, tileset identity/height, dense tile IDs/heights/orientations/light slots, flags and weather. Tileset/model data comes from existing resource services. Do not transfer scripts, comments, rest/PVP settings or inventory for this pass. Keep all authored tile fields for the later painting view. |
| `preview_scene.cpp:2512` creature assembly | `ObjectVisualState`: appearance/body variant, base PLT colors/mask, resolved model rows including slot/kind/attachment/PLT metadata, and animation state. Rules/appearance tables resolve rig and attachment scales. Body and item geometry are already driven by these rows. |
| `preview_scene.cpp:2185,2321,2662` equipment/cloak compatibility reads | Native `Item` is used for diagnostic ResRefs; equipment lookups gate which already-resolved slot rows are consumed. Replace those gates with visible visual-row membership and diagnostics with source/slot/model context. No inventory traversal is needed to assemble these visuals. |
| `preview_scene.cpp:2762,3149,3380` local loading wrappers | Item/creature/placeable wrappers call native policy/instantiate before model assembly. Keep those for local authoritative previews; remote presentation enters after preparation and must not invoke them on incomplete native objects. |
| `preview_scene.cpp:4453–4659` placed objects and helpers | Spatial transforms, resolved door/placeable/waypoint models, placeable lights, sound marker/range metadata, store marker, trigger/encounter geometry. Store stock is never read by this rendering pass. Current sound/waypoint/door adapters and marker policy still require explicit projection adapters. |
| `area_render_scene.hpp` picking and `preview_scene.cpp:5110,5410` tile updates | Dense model records, local geometry/bounds, stable object identity, tile coordinates and changed-cell rows. Model geometry stays in existing resource/renderer caches. Picking does not require item properties or contents. |
| `tools/ui/scripts/toolset/ui.smalls:244,688` Details | Existing presentation rows carry group/label/value, editor kind and typed editing metadata. Produce these values on the authority for the selected surface; retain the existing controls. The first writable fields use fixed area-name/creature-first/last-name IDs and field versions, not arbitrary propset paths supplied by a client. |
| `tools/client/object_locstring.cpp:51` localized editor | Selected field's complete language/gender/presence/text entries plus StrRef; conversion of server TextRefs happens on the authority. Client uses its loaded TLKs for string-reference preview. Do not ship server intern-table indices. |
| `ui.smalls:296–312` creature sheet | Presentation generation refreshes combat caches. Run that calculation on the authority when the sheet is requested, then send its bounded rows. Never run it on a partially loaded display replica. |

**Architecture Decision:** first remove the observed creature renderer dependency
on native equipment objects. Expose a batch scene builder that accepts already
prepared `ObjectVisualState` values and reuses the exact existing body/attachment/
material loader. Existing local wrappers call the same helper after normal
native preparation. This closes a real consumer dependency before inventing a
wire representation. It does not enable remote editing or declare the complete
area projection installed.

**Component Design / batch contract:** `build_creature_visual_scenes` takes one
resource facade, a span of immutable visual states, existing load options and a
matching output span of owned scenes. Input ResRefs borrow the existing kernel
string service; the owner thread keeps it and the resource service alive during
the call. The owner handle in the input is not resolved. Outputs contain loaded
models/material/attachment/animation data with no native root-object ownership.
They do not allocate native Creature/Item objects or run gameplay policy. Later
client integration attaches presentation identities through its mapping. Empty
batches succeed; capacity mismatch or failed/invalid visual assembly publishes
no scenes and leaves existing outputs intact. Resource-cache acquisition during
staging is allowed and retains normal ownership. Output scenes must be released
before their viewer device/graphics resources, following existing preview
lifetimes. There is no network read or source write in the renderer.

Valid ranges reuse the prepared visual contract: masks/flags may contain only
known bits; appearance must resolve in the loaded table. Body variant 1 selects
the female rig and other values select the male rig, matching the current
adapter. Unrelated kinds/slots are ignored; missing optional assets retain
warnings/fallbacks. ResRefs are live interned values, not untrusted wire bytes.
There is no new transfer size limit here; bounded wire decoding remains a
separate gate before these rows may originate from a server connection.

**Implementation Map:** modify `preview_scene.cpp/.hpp` to consume prepared
visuals and add the batch boundary; extend focused renderer tests using existing
graphics/test fixtures. Update `render/docs/visual_asset_protocol.md` with the
actual consumed contract. Retain the existing normal preview callers, shell,
workbenches and resource precedence. Do not add another renderer or an object
factory for incomplete server replicas.

**Data Flow / cost:** loaded native object -> normal authoritative visual
preparation -> immutable visual rows -> existing model loading/assembly -> staged
scene batch. Models/PLT/attachments are linear row scans, with the same resource
and appearance-table lookups as today; source-object lookup and inventory access
are removed from assembly. Rendering-resource pointers are existing cold API
borrows; retained scene/model indices remain unchanged. Scene staging temporarily
retains old and replacement model instances as existing refreshes do. This is a
correctness/ownership change; no unmeasured frame-rate improvement is claimed.
Prepared visual rows remain stable between appearance/equipment changes; frame
updates consume the built scenes. The common path is a complete valid row batch
with dependencies already loaded. Metadata scans are linear and classification
branches repeat the existing kind/slot partitions; asset lookup/load failures
stay in the existing cold loading path.

**Build Sequence / done:** use a normal native fixture to capture reference
model/material/attachment output; keep only its visual rows, destroy its creature
and contained/equipped objects, then build through the new entry point and compare
results. Native object count must remain unchanged. Cover multiple inputs,
invalid visual input, output preservation, hidden slot rows and the existing
preview/equipment regressions. Build at `-j2`; run one bounded offscreen software
graphics workload at a time. Report graphical test availability honestly.

ASSUMPTION: already prepared visual rows are authoritative for visibility and
slot membership — follows the documented visual protocol and affects removal of
the redundant native-slot gate. Missing visual rows indicate nothing to draw;
the producer still owns resolver errors. Shared base/module resource tables are
available before assembly, as required by the dependency lifecycle.

Simplification: remove native equipment inputs and diagnostic-only item lookups;
reuse one model-assembly implementation for local and received visual data. Do
not invent a parallel character model, binary schema or partial native object
loader in this change. Remaining area/overlay projection rows, source resource
acquisition, inspector-interest barriers and measured compression framing remain
the protocol gate. Explicit inventory views may later receive all requested
rows in bounded compressed pages, without making those rows a display prerequisite.

**Verification / completed adapter checkpoint:**

- `cmake --build build --target rollnw_test -j2` passed, including the normal
  client/server executable dependencies. Changed C++ ranges match repository
  clang-format. The compiler emitted the existing Taskflow/std::function
  null-dereference warning in the renderer translation unit; no new build errors.
- Linux offscreen Vulkan, with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json`,
  `LP_NUM_THREADS=2` and the installed desktop NWN resource root: **2/2 new tests
  passed, no skips** (2.625 seconds). Drorry plus an equipped cloak creates ten
  native objects. Its 23 prepared model rows reproduce the reference's 24 render
  models and 22 attachments after all ten native objects are destroyed; native
  object count remains unchanged while building two scenes. Model/material
  counts, PLT colors, socket bindings and attachment transforms match. The
  supplied stale owner handle is never resolved. Toolset-hidden weapon/cloak
  rows disappear and remain visible in game mode.
- Empty batches, capacity mismatch, unknown flag bits, invalid palette masks
  and a second-row assembly failure preserve both previously published scenes.
  These are owned renderer rows, not a network parser fuzz test.
- **14/14 existing tests passed, no skips** (16.141 seconds): normal creature
  and equipment previews, both mannequin genders, placed armor edit/equip
  cycles, visual load reports, encounter animation policy, skin/particle frame
  submission, humanoid attachments and non-humanoid area rendering. No desktop
  GUI was launched. Test durations are not frame-rate or transfer benchmarks.
- The first comparison correctly failed with the development fixture's
  synthetic cloak-table/rig overrides. The new acceptance test now isolates its
  resource user root, as existing mannequin tests do, and uses complete install
  assets. It explicitly skips if those cloak payloads are unavailable; the
  recorded desktop run did not skip. No source game/module resources changed.
- Local evidence: `tmp/server-client-verification/creature-visual-build.log`,
  `creature-visual-batches.{json,log}` and
  `creature-visual-regressions.{json,log}`. The test logs record their exact GTest
  filters. The command ledger still includes all 129 static IDs; the retained
  requirements/coverage suffix matches `a64e57aa4` byte-for-byte.

Final self-check: one batch entry point and shared assembly implementation;
documented input/output/resource lifetimes and failure semantics; no native
replica allocation, new protocol abstraction or source writes; linear row
traversal and existing indexed scene storage. Removing the native item inputs
was sufficient; no core resource-library or UI restructuring was needed.

**Remaining limits:** this checkpoint does not change the current client's
network payloads. Scene identity mapping, complete area/overlay projection,
selected inspection/inventory pages, resource acquisition, bounded compression,
subscription/install barriers and the client route are still required before
editing is enabled. Hardware GPU, Windows and end-to-end remote projection
parity were not verified by these offscreen tests. Next, finish the remaining
area/inspection row contract, then implement and measure the compact compressed
transfer against the recorded Krooks/loot corpus before integrating it.
