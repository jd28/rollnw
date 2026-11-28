> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-sparse-area-publication--tier-2-design-and-first-contract-2026-11-14"></a>

## Sparse area publication — Tier 2 design and first contract (2026-11-14)

Current evidence: WorkspaceAuthoring::publish_cut advances root.changed_sequence;
view_subscriptions::stale revokes prior cuts, and toolset_authoring_scope requires
a live current cut. No refresh_view_subscriptions/PropsetDelta path remains in the
current source. Catalog revision handling also participates in client reopening.
Do not simply relax these checks: that would admit edits through stale scopes.

Sequence: prepare bounded committed change rows -> publish only after durable
commit -> retain ordered per-root changes under a byte/row budget -> send through
the existing paced view transfer -> validate exact installed baseline -> apply
renderer updates -> acknowledge new cut -> advance peer scope. Revocation,
restart, missed baseline, unsupported/topology/asset changes or retention overflow
must resnapshot. Pending authoring grants must never advance ahead of client
installation. Catalog metadata refresh must be separated from scene replacement
only when this complete path proves the installed data is current.

First transform: RNWV v1 kind 16 AreaSpatialDelta has context(new cut), prior cut,
Area ObjectHandle, count and 1..16 full-handle rows(position/orientation/scale).
Wire size is 52 + 44*rows bytes, explicit little endian; no masks, native padding,
models, tiles or profile fields. Equal <=16 input/output batches; finite values,
positive scale, unique placed owners, valid context and strictly increasing cuts.
Client apply requires same world/subscription/area and exact baseline sequence;
all owners must already exist. Baselines were validated on installation. Stage
indices for every batch before any mutation; preserve output on any failure.
Keep models/tiles/environment and object order/ranges unchanged. Toolset owners
with geometry/spawn ranges reject this spatial-only lane until their dependent
geometry updates exist. No wire support is advertised through transport yet.

Cost: <=16*16 fixed index scratch, O(delta rows * installed object count) bounded
lookup (<=4096 objects each), no snapshot copies or apply allocations. CPU-only
initial verification; no measured latency/bandwidth improvement claimed. Native
handles identify existing rows; per-root retention and peer sequencing remain
next gates, not hidden in this primitive. Reuse Writer/Reader budgets/error_context
and atomic encode/decode machinery in view_protocol.cpp; no new resource layer.
Files: view_protocol.hpp/.cpp and server_view_protocol.cpp. Done for this first
step: exact roundtrip/size, malformed and stale rejection, multi-output atomicity,
and untouched render-support arrays. Later steps must add producer, paced transfer,
acknowledged scope advancement, catalog reconciliation, renderer application and
two-client actual-host evidence before claiming sparse editing is enabled.

<a id="legacy-sparse-spatial-formatapplication-evidence-2026-11-14"></a>

### Sparse spatial format/application evidence (2026-11-14)

Protocol target builds at -j2; logs `workspace-authoring/build-area-spatial-delta*.log`.
19 ViewProtocol checks pass, including two new delta cases; exact-name manifest:
`tmp/server-client-verification/workspace-area-spatial-delta-final/verification-manifest.json`.
Measured encoded sizes in tests: one row 96 bytes; 16 rows 756 bytes. These are
format sizes, not an enabled network saving or latency result. Roundtrip preserves
signed-zero bits. Every truncated prefix, trailing bytes, bad flags/counts,
nonfinite/nonpositive values, repeated owners and nonadvancing cuts reject.
Multi-output encode/decode/apply failures preserve preceding outputs. Apply rejects
wrong world/subscription/area/baseline, missing handle generations and dependent
toolset geometry. Valid apply changes only spatial values and cut; model/tile
buffers keep their addresses. This adds no active transport publication and does
not yet prevent area reopening. Producer retention, paced delivery/acknowledgment,
peer scope/catalog reconciliation, renderer installation and actual two-client
acceptance remain required. Application executables were not rebuilt in this
codec-only pass; no GPU, Windows runtime or timing validation was performed.

<a id="legacy-supported-interest-revision-discovery--tier-1-contract-2026-11-14"></a>

## Supported interest revision discovery — Tier 1 contract (2026-11-14)

Observed browser_protocol.hpp explicitly requires exact versions/coordinated
upgrades; protocol_json::fields rejects unknown fields. Preserve that contract
instead of pretending an additive field is compatible with old binaries. Browser
v5 adds required interest_revision to view_capabilities; all other shapes stay
unchanged. v4 peers fail the existing browser-version check before Area opt-in.
No v4 fallback or parallel protocol stack is introduced.

Input: a correlated capability response with uint32 interest_revision in 0..65535
(the RNVI header's u16 domain). Zero means no advertised revision; no sparse opt-in
may be inferred from permission bits alone. Server advertises v17 support
independently of profile/read grants. Client stores this alongside capabilities,
requires exact revision on duplicate responses, and resets it with view discovery
state. This stores support only; application opens remain v1 until installation
is implemented. CPU cost: one bounded JSON integer per discovery/refresh and one
uint32 in the connection view state; no per-frame reflection or resource access.

Modify browser_protocol.hpp/.cpp, transport_gns.cpp and browser_views.hpp/.cpp;
verify wire bounds/missing fields/v4 rejection and the existing clear-on-codec-failure contract, client
discovery/duplicate handling and real server advertisement. Simplification: one
explicit versioned field, no feature-bit aliases or speculative compatibility.

<a id="legacy-supported-interest-revision-discovery-evidence-2026-11-14"></a>

### Supported interest revision discovery evidence (2026-11-14)

Browser v5 now requires interest_revision in capability responses. The server
advertises RNVI v17 support separately from read grants; BrowserViews stores and
correlates it without opening documents or opting into updates. Exact duplicate
responses must retain both capabilities and revision. Explicit refresh can accept
updated discovery data. This follows the existing coordinated-upgrade contract;
mixed v4/v5 connections are rejected, not silently downgraded.

Client/server executables and browser/transport test targets build successfully
at -j2; logs `workspace-authoring/build-view-revision-discovery*.log`. Fixed the
new test's range-loop copy warning before final verification. Independently
verified 87 exact requested test names and successful terminal/XML results:
`tmp/server-client-verification/workspace-view-revision-discovery/verification-manifest.json`.
Coverage: 79 browser protocol/view checks, 2 real discovery/connection checks,
2 repeated-update GNS cases and 4 production spatial crash/clean-restart modes.
New assertions cover 0/15/17/65535, wrong numeric types, missing/oversized revision,
v4 rejection, existing clear-on-codec-failure behavior, no implicit opens, duplicate
revision mismatch and explicit refresh. Real server/client state reports v17.
No GUI/GPU or Windows runtime validation was performed. BrowserViews pending
delta reception and renderer/catalog installation remain the next integration.

<a id="legacy-negotiated-repeated-spatial-delivery--tier-2-contract-2026-11-14"></a>

## Negotiated repeated spatial delivery — Tier 2 contract (2026-11-14)

Use RNVI v17 Area messages (same 54-byte layout) to opt an individual Area interest
into updates. Version, not a new wire bitmask, carries this capability. v1 Area
interests keep full-resnapshot behavior; v16 remains delta controls only. Client
application opens stay v1 until its renderer/catalog installation path is ready.
The decoded capability is valid only for Area messages and echoed by their
responses; pending delta controls use v16 and no redundant capability flag.

Extend the existing bounded offer batch: full snapshots retain the monotonic
subscription-ID check; deltas require an opted-in installed Area, exact current
selection (including float bits), successful sender/control encoding and existing
aggregate storage limits before beginning pending receipt. Publish accepted-delta
control then paced transfer announcement. Send failure closes the affected peer,
as existing offers do. No arbitrary same-ID reuse or second bulk-transfer path.

Per pump, each ready peer may start one update, round-robin over <=32 interests.
Reuse queue-pressure and workspace fences. Opted-in live interests can wait for a
sender only while complete retention remains; receiving initial snapshots still
resync on change. A pending update never grants current edit scope. Other peers
and non-opted interests remain independent. Client application still must install
data before sending applied; server opt-in is not proof of client correctness.

Input/output: <=16 host offer rows -> prepared RNWT senders plus optional RNVI
controls; peers own one sender and a cursor, no per-peer retained object copies.
Dominant CPU work is bounded selection/encoding (<=16 object rows per update),
with existing compressed sender/queue budgets. No timing claim. Reuse existing
selection, begin, receipt and control functions. Files: view_interest/protocol,
view_subscriptions, transport_gns and focused codec/subscription/GNS tests.
Done: two opted clients receive repeated deltas with independent install barriers,
old clients resync, unsolicited/mismatched updates reject, cancellation releases
pins. Actual application opt-in remains gated on renderer/catalog integration.

<a id="legacy-negotiated-repeated-spatial-delivery-evidence-2026-11-14"></a>

### Negotiated repeated spatial delivery evidence (2026-11-14)

Implemented per-Area v17 opt-in/echo, exact repeated-offer admission and one
round-robin update offer per ready peer/pump. Current interests skip selection;
changed opted-in interests reuse selection, compressed send preparation, existing
aggregate budgets and pending receipt/install transitions. Full-snapshot offers
retain their monotonic subscription-ID guard. Delta admission compares all float
bits with the next retained cut; a numerically equal signed-zero mismatch rejects
before peer mutation. Accepted delta control precedes RNWT announcement. Existing
application opens still use v1 and do not opt in.

Server/client executables and all three focused test binaries build at -j2; logs
`workspace-authoring/build-spatial-delivery*.log`. The initial target rebuild
reported an existing shadow warning in untouched server_propset_replication.cpp;
no warning-free-tree claim. Independently verified 112 exact test names, successful
terminal codes and zero XML failures/skips in
`tmp/server-client-verification/workspace-spatial-delivery/verification-manifest.json`:
2 new GNS update cases, 58 subscription, 35 interest/transfer, 8 existing GNS
lifecycle and 9 authoring-peer checks.

The new GNS fixtures use synthetic retained commits over native Area/Waypoint
objects (durable producer behavior was verified separately). Two real loopback
connections receive deltas on their existing subscription IDs. One installs cuts
9 and 11 while the other remains at 7, then the delayed reader installs 9 and 11
in order. CPU snapshot application agrees across peers, and installed server keys
advance only after applied. Another fixture rejects unrequested opt-in and an
incorrect float bit pattern, verifies v1 readers resync, and cancels a pending
sender through its still-installed Area key without leaking pins. This is
end-to-end transfer/application-to-CPU-snapshot evidence, not graphical renderer
or full production authoring-to-renderer acceptance.

Before application opt-in: expose server-supported interest revision in capability
discovery (so a newer client need not probe an older server with v17), accept
repeated controls in BrowserViews, install scene transforms and cached source
atomically, reconcile dependent panels/catalog refresh, then acknowledge. Existing
update_area_object_spatial_states supplies the batched scene transform path;
validate its failure/rollback contract before reuse. Queue/storage pressure under
repeated updates still needs a dedicated stress fixture; current offer accounting
includes retained completed sender capacity. No GPU/GUI, Windows runtime or
latency measurement was performed.

<a id="legacy-pending-spatial-receipt-and-installation--tier-2-contract-2026-11-14"></a>

## Pending spatial receipt and installation — Tier 2 contract (2026-11-14)

Extend the existing subscription receiving/installing/live phases, retaining the
installed Area key separately from one pending spatial sequence. A host-only
begin batch (<=16 peers, exact installed and prepared transfer keys) rechecks the
next retained cut and grants before changing phase. It never advances the installed
key. Complete RNWT receipt for the pending key changes receiving -> installing;
only an exact RNVI applied for that key advances the installed Area sequence.
Premature/old/future acknowledgments cannot advance scope. Repeated applied is
idempotent; close via installed or pending key releases one pin and the sender.

RNVI v16 kind16 carries spatial control messages using the existing 54-byte Area
control layout. It cannot open a subscription, has no selections and requires an
Area scope/nonzero subscription; explicit kind/version pairing rejects old or
standalone encodings. Existing wire versions remain unchanged. Transport must
negotiate support and prepare the paced sender before invoking begin; scheduling
and client installation are not implicitly enabled by codec support.

After a host begins the first delta, reconciliation may retain this Area interest
while the complete change chain remains available. All service/world/native/read
grant checks and progress/install leases still apply. Unsupported edits, retention
loss, revocation or expiry resync using the active transfer key. Authoring continues
to require live phase and installed sequence >= current root.changed_sequence.
No permission is inferred from pending receipt or selection.

Cost on Linux/Windows owner-thread CPU: one pending sequence and one enabled flag
per subscription, no extra per-peer object rows. Begin validates <=8 retained cuts;
acknowledgments reuse the existing bounded peer scans. No timing claim. Reuse
existing phases, keys, leases and control routing rather than another ack protocol.
Files: view_interest.hpp, view_protocol.cpp, view_subscriptions.hpp/.cpp,
transport_gns.cpp and focused subscription/interest tests. Done: receipt ordering,
exact installed-cut advancement, duplicate/stale ack, lease/revocation/overflow,
close and output preservation evidence; live delivery remains gated on negotiation,
sender scheduling, renderer installation and catalog reconciliation.

<a id="legacy-pending-spatial-receipt-and-installation-evidence-2026-11-14"></a>

### Pending spatial receipt and installation evidence (2026-11-14)

Implemented host-only begin, a separate pending sequence, active transfer-key
routing, receipt/install phases and exact applied advancement. Installed keys
remain Area keys; RNVI v16 kind16 controls identify the pending transfer. Ordinary
interests retain existing behavior. Host-enabled spatial interests retain pins
only while the complete chain and all existing grants/leases remain valid.
Transport cancellation and sender progress now recognize pending keys; a close
of the installed key also clears a sender for that same subscription.

Client/server executables and protocol/target/transport test binaries build at
-j2; logs `workspace-authoring/build-spatial-installation*.log`. Independently
verified exact requested test names, terminal success and no XML failures/skips:
- `tmp/server-client-verification/workspace-spatial-installation/verification-manifest.json`
  (58 subscription + 34 interest/transfer cases).
- `tmp/server-client-verification/workspace-spatial-installation-transport/verification-manifest.json`
  (8 existing GNS lifecycle + 9 authoring-peer cases).

New cases prove premature/old/future applied cannot advance installed state;
duplicate receipt does not renew the lease; exact applied and its repeat are
safe; successive retained cuts install in order; independent readers retain
their own keys; closing pending/installed subscriptions releases one pin;
revocation, retention loss and receipt/install expiry resync the pending key.
Wire checks cover both audiences, all control ops, 54-byte encoding, every
truncated prefix, wrong versions, output preservation and forbidden opens.
The GNS cases are regression evidence for existing transfers, not end-to-end
sparse delivery. No production caller begins spatial updates yet.

Next integration constraint observed in offer_transport_views: its monotonic
last_view_subscription check currently excludes updates on an existing interest.
Add a negotiated repeated-update path tied to exact pending keys, preserving
sender budgets and failure cleanup; do not relax the generic monotonic guard.
Client renderer installation, catalog reconciliation and actual two-client delta
delivery remain required. No GUI/GPU, Windows runtime or timing verification.

<a id="legacy-per-peer-spatial-selection--tier-1-contract-2026-11-14"></a>

## Per-peer spatial selection — Tier 1 contract (2026-11-14)

Observed: reconcile_view_subscriptions currently revokes every outdated root cut;
control_view_subscriptions accepts applied only for the exact accepted key after
transfer receipt. Preserve both while adding the read-only selection transform.
Input: <=16 peers and their exact installed Area keys. Output: per-row ready,
current, resync or unavailable status and, only on ready, one owned delta for the
next retained cut. No peer, pin, phase, accepted key or editing scope changes.
Reuse stale()'s service/world/capability/scope/native checks; the selection-only
mode permits an old Area cut only when the complete retained chain still reaches
the current changed_sequence. Receiving/installing interests are not candidates.

Selection requires a nonempty ordered chain, valid row counts, strictly advancing
cuts, exact adjacency and a first lower bound <= installed sequence. Current
Area opens use the root's changed_sequence, not its carried-forward global cut;
unrelated root commits must not force updates. Missing/evicted
history, revoked grants, stale identities and gaps require resnapshot; unknown
keys never affect another interest. Allocation failures report unavailable and
preserve previous output. Batch shape failures preserve all outputs/statuses.

Cost: two bounded passes over <=8 retained cuts per selected peer plus existing
scope/native validation, then a <=16-row owned copy. CPU owner thread on Linux/Windows; no
native borrows or asynchronous work, no measured timing claim. Simplification:
reuse existing peer keys and stale checks, no new identity table or wire format.
Modify view_subscriptions.hpp/.cpp and server_view_subscriptions.cpp. Verify two
independent baselines, carried-forward sequences, broken/evicted histories, grant
revocation and unchanged peer state. This API alone does not enable delivery;
negotiation, pending receipt/install state and catalog/renderer reconciliation
must land before transport invokes it.

<a id="legacy-per-peer-spatial-selection-evidence-2026-11-14"></a>

### Per-peer spatial selection evidence (2026-11-14)

Implemented select_view_spatial_updates as a read-only batch over exact installed
keys. It reuses existing service/scope/capability/native validation and requires
retained continuity through the current root change cut; future cuts beyond
published root.sequence reject. Existing reconciliation/control callers retain
their original stale-cut behavior. No transport call or grant advancement added.

Initial `workspace-spatial-selection` run exposed an incorrect test assumption:
an Area opened after an unrelated global commit still carries its own last change
cut. Corrected the fixture to use two actual Area change cuts; no production
behavior changed for that failure. All 56 subscription checks then pass, including
two new cases covering independent peer baselines, carried-forward globals,
missing/evicted/gapped/oversized/empty/future history, revoked scopes/capabilities,
unknown keys, receiving/installing phases, current views and batch-shape failure.
Ready selection preserves accepted keys, phases, progress and root pins; ordinary
reconciliation still emits resync. Exact test-name/XML manifest:
`tmp/server-client-verification/workspace-spatial-selection-fixed/verification-manifest.json`.
Client/server executables and focused test target build at -j2; logs
`workspace-authoring/build-spatial-selection*.log`. No GUI/GPU, Windows runtime,
allocation-failure injection or timing verification performed. Pending transfer
and installation acknowledgments, negotiation and client application remain open.

<a id="legacy-committed-spatial-retention--tier-2-producer-contract-2026-11-14"></a>

## Committed spatial retention — Tier 2 producer contract (2026-11-14)

Observed: WorkspaceAuthoring stages native/history/checkpoint changes before
SQLite acceptance and publishes the root cut afterward. Reuse this owner-thread
boundary; no second journal or callback queue. Input is the prepared effect batch
(<=16 owners, <=48 spatial slots) and changed root slots. Output is owned full
position/orientation/scale rows partitioned by registered Area root, published
only after the native/durable commit succeeds. Root registration/unregistration
owns and destroys retention. No native borrows survive preparation.

Initial retention budget: eight cuts per changed Area, each with <=16 fixed rows.
ASSUMPTION: eight cuts is an initial bounded recovery window, not a measured
latency guarantee; clients behind its oldest baseline must resnapshot. Allocate
capacity before acceptance, then append/evict without allocation. Cost on Linux
and Windows CPU is eight native cut structs per participating root (64 roots max),
plus at most seven bounded cut moves on eviction. No timing improvement claimed.
Use previous changed_sequence as the cut's lower bound, not the carried-forward
global sequence: unrelated-root commits must not manufacture a missing update.

Only pure spatial effects on directly bound placed objects with no dependent
geometry/spawn points enter this lane. Mixed/property/topology changes and UUID
bootstrap clear retained continuity. Unsupported projection falls back to full
snapshot; actual preparation failures reject before durable acceptance. Undo/redo
uses the same prepared effects. Noop/replayed/rejected/failed commits append none.
Keep changed_sequence invalidation and current-scope admission unchanged until
peer delivery and installation acknowledgement are implemented.

Files: view_subscriptions.hpp (root-owned bounded cut rows),
workspace_authoring.cpp (prepare/commit publication), server_workspace_authoring.cpp
(real SQLite commit, undo/redo, failure, eviction and fallback evidence).
Simplification: reuse existing root lifetime, effect batches and cut publication;
no per-peer copies, hash maps, asynchronous worker or additional persistence.
Done: prove exact retained values/cuts and no publication on failed acceptance;
live transmission and two-client installation remain separate integration gates.

<a id="legacy-committed-spatial-retention-evidence-2026-11-14"></a>

### Committed spatial retention evidence (2026-11-14)

Producer implemented in WorkspaceAuthoring's existing prepare/accept/publish
path. Root binding lookup uses the existing packed-handle sorted table; captured
native values are copied into fixed rows before acceptance. Root-owned storage
reserves eight cuts before SQLite commit. Publication appends/evicts without
allocation, and unsupported/root-bootstrap publication clears continuity.

Server executable, transport tests and client build successfully at -j2; logs
`workspace-authoring/build-spatial-retention*.log`. The first rebuild also emitted
null-dereference warnings in untouched server_workspace_transport.cpp fixture
code/std::variant; the final producer rebuild emitted no warnings. No claim of a
warning-free full tree. Independently verified 34 test names, terminal success and
zero XML failures/skips in:
- `tmp/server-client-verification/workspace-spatial-retention/verification-manifest.json`
  (17 authoring + 4 spawn cases).
- `tmp/server-client-verification/workspace-spatial-retention-peers/verification-manifest.json`
  (9 peer + 4 production crash/clean-restart cases).

New/extended assertions cover full spatial rows, two changed fields packed into
one owner row, exact cuts, duplicate/rejected requests adding nothing, undo/redo,
SQL failure publishing nothing, ten successive edits retaining only the last
eight cuts, property edits clearing continuity, and the next spatial edit starting
at the new baseline. Dependent spawn movement retains no spatial-only cut. Existing
peer authorization and production recovery checks continue to pass; they do not
exercise live delta delivery. No GUI/GPU, Windows runtime or latency measurement
was performed. Peer selection/installation acknowledgment, capability negotiation
and catalog/renderer reconciliation remain incomplete.

<a id="legacy-paced-area-delta-transfer--tier-1-contract-2026-11-14"></a>

## Paced area delta transfer — Tier 1 contract (2026-11-14)

Extend existing RNWT sender/receiver dispatch with AreaSpatialDelta, preserving
all prior ViewSnapshot alternatives and wire kinds. Add ViewKind 16 for transfer
only; client-opened interests remain rejected. Share the exact 756-byte maximum
with the codec and receiver storage budget. Input is an already admitted key plus
an owned delta; output publishes a decoded delta only after complete, correlated
compressed transfer. Existing offsets, duplicate requests, cancellation, leases
and final receipt remain unchanged; no new queues or parallel transfer engine.
This does not authorize or apply a delta, advance grants, or enable publication.
Cost is the existing bounded sender/receiver encoded storage, at most 756 decoded
bytes per transfer before compression; no timing claim. Modify view_transfer and
view_protocol dispatch plus focused transfer tests. Verify successful receipt,
oversize rejection, wrong inner/outer context, cancel/timeout preserving installed
output, and rejection as an open interest. Live producer/capability negotiation,
installation acknowledgment, catalog and renderer work remain required gates.

<a id="legacy-paced-area-delta-transfer-evidence-2026-11-14"></a>

### Paced area delta transfer evidence (2026-11-14)

Protocol tests, client executable and nw-server-gns library build successfully at
-j2; logs `workspace-authoring/build-area-delta-transfer*.log`. Independently
matched all 52 executed test names against their requested batches and checked
zero failures/skips in XML; manifest:
`tmp/server-client-verification/workspace-area-delta-transfer/verification-manifest.json`.
Coverage includes complete one-/16-row transfers, final receipts, duplicate final
packets, the 756-byte decoded bound, cancellation, expiry, mismatched inner/outer
contexts, preserved previous output and rejection of delta-kind open interests.
Existing transfer/interest and ViewProtocol cases also pass. `git diff --check`
passes. This proves transport support only: live publication, capability
negotiation, retained cuts, installed acknowledgments and catalog/renderer
reconciliation remain incomplete. No GUI/GPU or Windows runtime check was run.

<a id="legacy-shared-command-transform-preparation--tier-1-contract-2026-11-14"></a>

## Shared command transform preparation — Tier 1 contract (2026-11-14)

Observed application-only argument calculation cannot be exercised by existing
headless command tests and duplicates local handlers. Move it into the existing
area_object_editor module: one registered invocation plus <=16 caller-owned
ObjectSpatialState rows -> matching ObjectSpatialAssignment output span. Parse
finite arguments once, stage on a fixed stack array, validate owner types, unique
owners and finite selected fields/results, then publish the whole output. Failure
and aggregate no-op preserve output. Zero rotation/unit scale retain exact values.
Local and server callers use one-row batches; server still owns capture/grants and
local still owns its commit path. No object lookups inside calculation. Random
facing reuses the existing generator. Cost: bounded O(rows+arguments), fixed <=16
assignment scratch rows, no new persistent state or measured performance claim.
Modify editor header/implementation, local handlers and application adapter; add
CPU tests for success, no-op, malformed/nonfinite/overflow and invalid later row
atomicity. Build client/test targets at -j2 and run focused command/input/controller
checks. This closes numeric calculation coverage, not graphical command acceptance.

<a id="legacy-shared-command-transform-preparation-evidence-2026-11-14"></a>

### Shared command transform preparation evidence (2026-11-14)

The application adapter and all four local handlers now call the same bounded
prepare_object_transform_commands transform. Parsing occurs once per command;
up to 16 assignments stage on the stack and publish only after every selected
owner/value/result passes. Rejection and aggregate no-op leave outputs intact.
Native mutation remains in local commit handlers; the server adapter queues the
existing scene-leased draft after successful calculation.

Client/main-test builds pass at -j2. A startup callback shadow warning was fixed
and the client rebuilt; logs `workspace-authoring/build-shared-transform*.log`.
44 headless cases pass (6 input/calculation, 6 bus/terminal, 32 client authoring).
Exact names and successful terminal outcomes verified in
`tmp/server-client-verification/workspace-shared-transform-commands/verification-manifest.json`.
New direct coverage checks position/rotation/scale/random batches, zero/unit no-ops,
nonfinite/malformed/overflowing arguments, invalid later owners/values, duplicate
owners, mismatched output spans and capacity overflow. Saved outputs survive every
rejection. This closes the earlier numeric-calculation test gap; full application
selection/callback execution and graphical palette/terminal acceptance remain
unverified. No GPU or Windows runtime checks, and no timing claim.

<a id="legacy-server-transform-commands--tier-2-integration-contract"></a>

## Server transform commands — Tier 2 integration contract

Patterns: CommandBus::execute/list_commands block authoring before handlers;
ToolsetBackend registers four transform commands; application editor already owns
current viewer selection leases and typed spatial drafts. Reuse those boundaries.
Add an explicit server_authoring flag to migrated handlers only; script commands
remain blocked. A backend transform handler delegates server calls to an
application-bound CommandBus handler; absent binding rejects. Local transforms
retain their handlers. Application lifetime owns backend and renderer, and the
callback borrows them synchronously (renderer outlives state). No async references.

Batch contract: one command's finite numeric arguments -> one typed spatial draft
row with displayed expected value and desired position/orientation/positive scale.
The existing capture pipeline supplies server versions and rejects stale scopes.
Current selection, metadata readiness and idle authoring are required. Unknown,
malformed, nonfinite or unsupported requests reject without queuing. Four exact
registered command IDs define routing; no resource-name policy. Cost is bounded
argument parsing plus one current-snapshot lookup/copy per command on the UI CPU;
no performance claim or new network protocol. Commands report queued, not committed.

Modify command bus flags/gates, backend registration/binding, application editor
adapter and startup binding. Add gate tests proving only opted-in native handlers
pass while scripts remain blocked; compile application and run command/controller
checks. This keeps palette/terminal/form routing through the existing bus, avoiding
an application-only interception that would miss scripts or aliases. Graphical
command UI and complete editor coverage remain separate acceptance gates.

<a id="legacy-server-transform-command-integration-evidence-2026-11-14"></a>

### Server transform command integration evidence (2026-11-14)

Four registered commands now explicitly route connected-workspace calls to the
application's current-selection adapter: set_position, rotate, scale and
randomize_orientation. Existing palette/terminal/form entry points use these bus
handlers. Missing server binding rejects; local handlers remain the local path.
Scripts and unmigrated authoring commands retain the read-only gate. The adapter
validates finite arguments, positive finite scale, current tab/scene selection and
idle authoring, then queues the same captured-version spatial draft as gestures.
Zero rotation, unit scale and unchanged position preserve local no-op behavior.
Queue success does not claim a committed edit.

Client, main-test and browser-test builds pass at -j2. Initial build exposed a
new test namespace mistake, corrected in the resumed build; a bounded-index
conversion warning was fixed in the final client build. Logs:
`workspace-authoring/build-transform-commands*.log` under the verification directory.
43 headless checks pass: 6 bus/terminal, 5 editor-input and 32 client-authoring.
Exact test-name/terminal-result manifest:
`tmp/server-client-verification/workspace-transform-commands/verification-manifest.json`.
The new gate test covers aliases and palette visibility, opted-in native handlers,
blocked scripts and explicitly disabled commands. Existing controller tests cover
orientation/scale versions and stale baselines. Application adapter routing and
numeric validation were inspected and compiled, not executed by these headless
bus tests; full palette/terminal-to-server graphical acceptance and Windows
runtime remain unverified. No GPU process launched or timing claim made.

<a id="legacy-server-random-facing-shortcut--tier-1-contract"></a>

## Server random-facing shortcut — Tier 1 contract

Observed local R action accepts creature/placeable/item and produces a uniform
angle in [0, 2*pi), then orientation {cos(angle), sin(angle), 0}. Preserve that UI
policy; route server R through the current scene lease and existing orientation
assignment draft. Busy/stale selection or unsupported type rejects before queuing.
No native-object read/write or per-widget protocol. Move the existing generator
into area_object_editor's plural span transform, shared by local command and
server shortcut (one-row batches). Output belongs to caller, generator is one
thread-local state; linear work in output count with no per-row allocation.
No performance claim. Modify editor API/implementation, backend caller and server
key adapter; verify generated vectors are finite/unit length, existing key focus
and controller tests, and compile application. Graphical R acceptance remains open.

<a id="legacy-server-random-facing-evidence-2026-11-13"></a>

### Server random-facing evidence (2026-11-13)

Client and main-test builds pass at -j2; log:
`tmp/server-client-verification/workspace-authoring/build-random-facing.log`.
37 checks pass: 5 editor-input/generator cases and 32 client-authoring cases;
exact XML test names and terminal outcomes verified in
`tmp/server-client-verification/workspace-random-facing/verification-manifest.json`.
The new bounded batch case checks empty output, untouched surrounding rows and
64 finite unit-length XY facings. Existing tests check R dispatch/focus and
orientation capture versions/stale-baseline rejection. Local command and server
shortcut share the generator; the server shortcut queues the ordinary orientation
assignment using the current scene lease. This supersedes earlier notes that all
server randomization is unsupported; types outside the local creature/placeable/
item policy remain unavailable. No claim of statistical RNG quality, graphical
shortcut execution or Windows runtime validation. Full command-palette routing
for server transforms remains a separate coverage item.

<a id="legacy-server-spawn-removal--tier-1-contract"></a>

## Server spawn removal — Tier 1 contract

Observed Delete/randomize key actions enter the local native edit handler after
viewport synchronization. Intercept server actions before that handler: Delete
with a current encounter marker queues the existing spawn-array draft, removing
one selected index. Reject stale selection, busy authoring and invalid indices;
unsupported whole-object deletion/randomization reports an explicit diagnostic.
Keep existing input ownership/focus resolution; do not introduce a second shortcut.
Input is current scene lease plus marker index; output owns expected/desired arrays
of <=1024 points until captured version admission. Linear copy/erase per gesture,
no per-frame work, new wire format or native mutation. UI remains owner-thread only.
Modify application editor/header and key routing; build client at -j2 and rerun
controller/input checks. Existing last-point-removal controller coverage is reused;
graphical Delete/focus acceptance and whole-object deletion remain open.

<a id="legacy-server-spawn-removal-evidence-2026-11-13"></a>

### Server spawn removal evidence (2026-11-13)

Client/browser-test and main test targets built at -j2; logs:
`workspace-authoring/build-spawn-removal.log` and
`workspace-authoring/build-spawn-removal-input.log` under the verification directory.
35 headless checks passed: 4 input routing/focus cases and 31 client authoring
cases, including last-point removal with a captured version and unchanged expected
array. Exact requested names and terminal outcomes verified in
`tmp/server-client-verification/workspace-spawn-removal/verification-manifest.json`.
Delete now intercepts server marker selections before local synchronization/native
edit fallback. Unsupported server deletion/randomization reports a diagnostic.
This supersedes the insertion evidence's unfinished removal-wiring note.
Headless input/controller checks do not execute the complete application pointer
and key interaction; graphical selection/Delete acceptance is still unverified.
Whole-object deletion, navigation policy and broader editor coverage remain open.
No GPU process was launched. Historical evidence tail remains unchanged.

<a id="legacy-server-spawn-insertion--tier-1-contract"></a>

## Server spawn insertion — Tier 1 contract

Observed Shift-click routes to the local navigation/native-object implementation,
which cannot author the installed server snapshot. Reuse browser selection leases,
spawn-array drafts and existing capture/intent admission for server workspaces.
Input is a selected encounter and viewport surface hit; output is one bounded
array replacement with an appended point (orientation zero). The common case
copies the displayed array twice once per gesture, at most 1024 points; no
per-frame network traffic or performance claim. Reject busy authoring, stale
selection, invalid hits and a full array before queuing. Empty arrays are valid.
The UI owns draft copies until capture/submission; no native object reads/writes.
Modify client_application_editor.cpp and expand BrowserAuthoringTest to cover
insertion/removal with captured versions. Build client/browser tests at -j2 and
run CPU controller checks. Navigation policy and graphical Shift-click acceptance
remain separate gates. No new protocol, identity or generalized gesture framework.

<a id="legacy-server-spawn-insertion-evidence-2026-11-13"></a>

### Server spawn insertion evidence (2026-11-13)

Client and browser-test targets built at -j2 (`workspace-authoring/build-spawn-insertion.log`).
37 headless checks passed: 31 client controller, 4 spawn admission/peer and 2
actual-host movement/recovery scenarios. Exact requested names and successful
terminal results verified in
`tmp/server-client-verification/workspace-spawn-insertion/verification-manifest.json`.
The controller case now also exercises first-point insertion from an empty
baseline and last-point removal, preserving captured version 9 and exact baseline.
Shift-click application wiring builds and now uses the server draft; no client
native-object lookup or local save is involved. Existing host scenarios verify
point edits/recovery, not the new Shift-click gesture or empty-array insertion
through that gesture. Graphical acceptance remains unverified; removal UI wiring
and server navigation policy remain unfinished. No GPU process was launched.

<a id="legacy-server-point-gestures--tier-1-integration-contract"></a>

## Server point gestures — Tier 1 integration contract

Reuse AreaObjectDragState's encounter_spawn/index/before/preview fields, existing
five-pixel gate and region-hover preview. Resolve the selected marker index into
the installed ViewToolset spawn range under BrowserAreaSelection's scene lease.
Input: current owner/index, surface hit or finite wheel amount. Output: one owned
BrowserSpatialEdit spawn-array row with only that point changed. Capture validates
entire displayed baseline and supplies server versions before submission. No native
object reads/writes, no new wire protocol. Cancel clears hover; stale scene prevents
submission. Whole-object drag retains its existing path. Rotation uses the local
15-degree step and remainder at 2*pi; matching unsent drafts coalesce while keeping
expected values/request. Reject invalid selection, conflicting draft or nonfinite
rotation. Per gesture copies <=1024 points; per-drag update only hover state. CPU
cost is bounded array copy/search, no timing claim. Modify application editor,
build client and run existing controller/CPU scene/production recovery suites.
Graphical input acceptance remains unverified; navigation policy retains the
current server surface-hit behavior, not the local native navigation evaluator.

<a id="legacy-server-point-gesture-integration-evidence-2026-11-13"></a>

### Server point gesture integration evidence (2026-11-13)

Client and focused browser/scene targets built successfully; logs:
`workspace-authoring/build-spawn-gestures.log` and
`workspace-authoring/build-spawn-gesture-tests.log` under
`tmp/server-client-verification`. All 86 headless checks passed: 31 client
controller, 49 CPU area presentation, 2 actual-host recovery modes and 4 spawn
admission/peer cases. Exact requested XML names, successful return codes and
batches <=25 were independently verified in
`tmp/server-client-verification/workspace-spawn-gestures/verification-manifest.json`.
The draft regression now refines orientation after capture is queued and checks
that the captured version and request survive while the latest desired value is
submitted. Production recovery checks cover direct point position/orientation
through forced termination, clean shutdown and restart.

Individual encounter marker drag and Ctrl-wheel rotation are now wired through
the existing pointer/draft/server path. Cancel clears hover preview; ordinary
encounter movement remains separate. This supersedes the preceding unfinished
widget-wiring note. Code inspection and compilation cover application routing;
headless controller/scene tests do not prove actual pointer interaction. Graphical
input, Windows runtime and navigation-policy acceptance remain unverified. No
GPU process was launched and no performance improvement is claimed.

<a id="legacy-server-viewport-movement--tier-1-integration-contract"></a>

## Server viewport movement — Tier 1 integration contract

Input is one pointer gesture over a currently installed server ViewArea and its
full ObjectHandle selection. Output is a position assignment batch of size one
through BrowserAuthoring. Reuse AreaObjectDragState, the existing five-pixel
pointer gate, BrowserAreaSelection scene lease, renderer spatial batch preview,
and durable spatial capture/intent path. No native object lookup or local save.
The UI thread owns the gesture and lease until cancellation or submission.
A changed scene/session/tab cancels; invalid rays and nonfinite previews reject.
Release restores the baseline preview before admission, so rejection cannot
leave an optimistic move behind. Existing changed-resource refresh installs the
accepted authoritative state. No door snapping or native navigation policy is
silently applied on this path.

Cost: one linear ViewArea object lookup at press, one retained selection lease,
and one spatial preview row per motion on Linux/Windows client CPU. No latency
claim; GPU/graphical checks remain unverified. Common case is a single placed
object. Reuse removes another protocol and gesture implementation. Plan B is
retain read-only movement if the current scene cannot be validated. Done requires
client compilation and existing spatial admission/stale-scene headless checks;
graphical pointer acceptance remains a separate outstanding check.

<a id="legacy-spawn-compensation-packing--tier-1-contract"></a>

### Spawn compensation packing — Tier 1 contract

Extend the existing forward/reverse effect transform with complete spawn arrays:
forward uses recorded before-version/values, inverse uses after-version and swaps
the owned arrays. Require valid full handles, unique owners, <=16 combined owners,
<=1024 finite points on each side, a changed exact-bit value and consecutive
versions in 1..INT64_MAX. No live capture or mutation; errors preserve output.
Cost is linear copy/validation of the selected arrays using existing batch storage.
No new inverse protocol or identity. Explicit durable-operation and history
serialization guards remain until RNOP/RNHS support exists, preventing a newly
packable array from being silently omitted. Verify actual apply/inverse/redo,
signed-zero preservation, stale guards, malformed effects and durable rejection.

<a id="legacy-spawn-compensation-packing--verification"></a>

### Spawn compensation packing — verification

Forward/inverse packing now copies complete spawn arrays with before/after
version guards and exact-bit changes. It rejects invalid handles, duplicates,
nonconsecutive versions, unchanged arrays, nonfinite points and oversized arrays
before replacing output. Actual native apply/inverse/redo passes with signed-zero
preservation and advancing counters; stale inverse application rejects.

The earlier generic packing rejection is superseded. Explicit rejection now lives
at durable-operation capture and durable history metadata encoding, while wire
encoding and history recording remain closed. These boundaries cannot silently
omit newly packable arrays. Encounter authoring remains disabled.

All 124 CPU checks pass: 39 assignments, 30 history, 35 adapters and 20 durable
operations. Exact XML names/counts/run status and no skips/failures verified:
`tmp/server-client-verification/workspace-spawn-inverses/verification-manifest.json`.
Tests, client and server build at `-j2`; logs:
`workspace-authoring/build-spawn-inverses-final.log` and
`workspace-authoring/build-spawn-inverses-apps.log`. Initial test-only ObjectHandle
empty-assignment compile error was corrected before verification. Personal-history
recording/rebasing, wire/durable formats, recovery and GUI/Windows acceptance remain
open; this verifies packing and native compensation only.

<a id="legacy-server-spawn-versionsadmission--tier-1-contract"></a>

### Server spawn versions/admission — Tier 1 contract

Extend ObjectAssignmentBatch/Effects with one whole-array spawn slot per owner,
explicit sorted unique ObjectHandle grants and a separate sorted version partition
inside ObjectFieldVersions. Capture returns version 1 for unseen slots; changed
arrays increment through INT64_MAX, no-ops retain versions. The existing 100000
native-selector cap is shared across text, spatial and spawn partitions; prepare
reserves counter storage before native publication. Whole-array CAS is deliberate
because translation touches every spawn; distinct owners/ordinary fields remain
independent. Capture/prepare retain <=16 owners and <=1024 points per spawn array.

Batch transforms use the existing mixed native token and atomic output rules.
Cold rebind starts spawn counters empty until durable restoration support lands;
dead-owner pruning removes its rows. Cost is sorted-table lookup plus linear
point validation/copy, bounded by native limits; no latency claim. Existing wire,
compensation packing and history recording explicitly reject spawn payloads until
their formats support them, preventing silent omission. No production grant is
added in this step. Verify permissions, versions/no-op/stale conflicts, rollback,
pruning and unsupported-boundary rejection. Full durable encounter editing stays
open.

<a id="legacy-server-spawn-versionsadmission--verification"></a>

### Server spawn versions/admission — verification

ObjectAssignmentBatch/Effects now carry complete spawn-array assignments with
exact owner grants and version guards. The sorted spawn-version partition shares
the 100000 native-selector bound; preparation reserves counter merges and uses
the native mixed token. Changed arrays increment once, no-ops retain the counter,
late geometry conflicts preserve native values and all counters, and dead-owner
pruning removes spawn rows. Fresh epoch rebind resets this partition; durable
seed restoration is not yet implemented.

Legacy wire encoding (including failed capture replies), compensation packing
and history staging explicitly reject nonempty spawn payloads. This prevents
silent omission while those formats remain unfinished. No production grants or
encounter gestures were enabled.

All 122 CPU checks pass: 37 assignments, 30 history, 35 adapters and 20 durable
operations. Three new assignment cases cover grant denial, mixed rollback,
version conflicts/no-ops, duplicate selectors/pruning and unsupported wire/packing
rejection. Exact XML names/counts/statuses and no skips/failures verified:
`tmp/server-client-verification/workspace-spawn-versions/verification-manifest.json`.
Workspace-target tests, client and server builds pass at `-j2`:
`workspace-authoring/build-spawn-versions.log` and
`workspace-authoring/build-spawn-versions-apps.log`. Runtime GUI/Windows checks
remain unverified. Counter-exhaustion seeding and full durable encounter editing
remain open; this is not an end-to-end authoring completion claim.

<a id="legacy-mixed-native-spawn-publication--tier-1-contract"></a>

### Mixed native spawn publication — Tier 1 contract

Input is the existing PreparedObjectFields batch plus optional owned spawn-point
assignments. Add those owners to the same 16-owner set, prepare the existing
spawn token, and revalidate it with every other native partition before any
publication. Publish spatial rows and spawn arrays within the same exclusive
owner-thread interval. Move/discard uses owned tokens; all old overloads retain
empty-spawn behavior. No server capture grant, wire or journal support is implied.

Reuse the existing aggregate instead of a second mixed transaction. Cost is the
bounded spawn preparation already documented plus one empty-token check for old
callers; no new per-object state. Tests must show a late spawn conflict prevents
position, primitive and text writes, failed replacement preserves a prior token,
and spawn owners share the mixed 16-owner budget. Scope is native composition;
server version/history/durability integration remains the next gate.

<a id="legacy-mixed-native-spawn-publication--verification"></a>

### Mixed native spawn publication — verification

PreparedObjectFields now owns the prepared spawn-point token, counts its owners
against the same 16-owner budget, and validates it before publishing any spatial,
text or primitive partition. Moves transfer the entire token. Existing callers
use an empty spawn batch. New tests prove late spawn changes block all writes,
failed replacement retains the previous mixed token, late text failure leaves
spawn data untouched, and the owner cap spans text and spawn partitions.

The workspace-target test executable builds at `-j2`. All 68 focused CPU checks
pass (34 ObjectTexts, 34 ObjectAssignments), with exact XML names/counts/run
status and no skipped/failed cases verified. Evidence:
`tmp/server-client-verification/workspace-mixed-spawns/verification-manifest.json`;
build: `workspace-authoring/build-mixed-spawns.log`. This completes native
composition only. Spawn version counters/effects, mixed server admission,
wire/journal/checkpoint encoding, recovery and compensation remain outstanding;
automatic encounter movement is still denied. No graphical/Windows verification.

<a id="legacy-native-spawn-point-assignments--tier-1-implementation-contract"></a>

### Native spawn-point assignments — Tier 1 implementation contract

Observed data: ObjectGeometryState stores a contiguous vector of ObjectSpawnPoint
(position vec3, orientation float); existing editor spawn edits cap each array at
1024. Existing setter validates finite values but may allocate/create components,
so it cannot be the final step of an atomic durable mixed assignment.

Add ObjectGeometryEdits capture/prepare/publish batches for existing geometry
components only: <=16 unique owners, <=1024 expected/desired points per owner,
finite floats, exact-bit expected comparison including signed zero. Capture owns
complete before/after arrays; preparation owns copies and original area IDs.
Publication first revalidates all handles, service generation, membership and
expected arrays, then swaps prepared desired vectors without allocation. No
component creation/removal or pointers retained across phases. Failure preserves
outputs/previous tokens and all live state; moving consumes the source token.
This standalone native primitive does not grant authority or enable encounter UI.

Cost: linear scans of selected points; <=512 KiB point payload for a maximum
prepared before/after batch on current 16-byte point layout, plus row/vector
headers. Heap work is confined to capture/preparation. Common case is a small
existing spawn array. Reuse ObjectComponentSystem storage and FieldEditFailure;
no second identity system, container type or mutation callback. Native tests must
cover mixed-owner rollback, late conflicts, empty arrays, limits/nonfinite inputs,
handle/membership/service invalidation and moved tokens. Later mixed admission,
durable codecs, compensation and checkpoints remain required.

<a id="legacy-native-spawn-point-assignments--verification"></a>

### Native spawn-point assignments — verification

ObjectGeometryEdits now provides bounded owned capture and exact-bit
prepare/publish of existing spawn-point arrays. Whole-batch checks precede swaps;
failed preparation preserves prior tokens and publication rechecks membership,
handles, expected arrays and service lifetime. Unrelated polygon geometry remains
unchanged. Empty desired arrays retain the existing geometry component.

The native test executable builds successfully at `-j2`. Twelve focused CPU
checks pass, including five new spawn cases covering independent owned storage,
multi-owner rollback, signed-zero conflicts, invalid points, 1024-point boundary,
owner limits/duplicates/missing components, membership changes, consumed/moved
and service-expired tokens. Exact XML names/counts/run status and no skips or
failures verified. Evidence:
`tmp/server-client-verification/workspace-spawn-native/verification-manifest.json`;
build logs `workspace-authoring/build-spawn-native.log` and
`workspace-authoring/build-spawn-native-final.log`.

This is a native prerequisite, not completed encounter authoring. Mixed field
versions/history, durable wire/recovery/checkpoint representation and atomic
translation expansion remain required; automatic encounter transform admission
stays denied. No GUI or Windows runtime checks were performed.

<a id="legacy-encounter-movement-admission-correction--tier-1-contract"></a>

### Encounter movement admission correction — Tier 1 contract

Observed gap: generic viewport drag and automatic toolset spatial grants currently
accept encounter roots, but the existing spatial design explicitly requires
atomic dependent spawn-point movement first. Input is a placed encounter selected
in a live server area; output must be a denied spatial capture and no client drag
until that dependent operation is implemented. Other field authoring and ordinary
spatial targets remain available. Limit this correction to automatic toolset
admission and the viewport producer; explicit host grants/native gameplay spatial
transforms retain their contracts. Cost is one type check at gesture/capture
admission, not per-frame simulation. Extend the real-host fixture with an encounter
and prove position/orientation/scale captures deny while waypoint edits still
recover. This corrects an earlier gate violation, not completion of encounter
editing. No new protocol or profile-specific numerical policy.

<a id="legacy-encounter-movement-admission-correction--verification"></a>

### Encounter movement admission correction — verification

Automatic toolset scope denies encounter spatial captures and the viewport cannot
start a root-only encounter drag. This corrects the earlier generic drag's
violation of the dependent-geometry gate. It does not prohibit gameplay/native
spatial transforms or explicit host grants. The real-host restart fixture now
contains a waypoint and encounter with a spawn point; all three encounter spatial
fields deny on each of three server lifetimes, while waypoint movement still
commits and recovers across forced termination and clean shutdown.

Client, server and transport-test builds passed at `-j2`. Ten headless checks
passed (extended real-host scenario plus nine peer tests), with exact XML names,
counts, run status and no skips/failures verified. Evidence:
`tmp/server-client-verification/workspace-encounter-spatial-admission/verification-manifest.json`;
build: `workspace-authoring/build-encounter-spatial-admission.log`.
Atomic encounter spawn-point movement remains required before enabling that
interaction; this restriction is not completion of that requirement. GUI/Windows
checks remain unverified.

<a id="legacy-unsent-wheel-step-coalescing--tier-1-contract"></a>

### Unsent wheel-step coalescing — Tier 1 contract

Input is a further orientation/scale wheel event for the same object, field and
still-current scene lease. Reuse the single BrowserSpatialEdit row: compose from
its desired value, preserve expected value and capture request. Reject different
targets/fields, stale leases, nonfinite results and any submitted intent. Thus
one capture admits the final desired transform without extra messages or queues.
The UI thread owns the draft; cost is constant arithmetic and no new allocation
for a matching step. No timing/performance claim. The immutable submitted-intent
boundary remains unchanged; no replay of steps across refreshed scenes. Verify
captured versions/expectations survive draft refinement and submission retains
its original bytes across retry/disconnect; compile the actual pointer adapter.
