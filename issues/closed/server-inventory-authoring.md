# Server-owned inventory authoring

> **Closed 2026-12-16.** Grid, equipment and Store edits passed placement, removal, history, crash recovery and peer tests. Store reordering remains separate. See the [Store ordering follow-up](../rollnw-client-inventory-removal-and-reordering.md). [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Status: active design, Tier 2. First implementation: move existing items within
one owner's existing grid, through the normal inventory drag UI. Later equipment,
transfer, insertion/removal and Store-category stages remain explicit requirements,
not implied by a successful grid move.

## Frame and observed data

The received inventory browser works; its drag path still resolves a local Creature
and calls prepare_equipment_changes (inventory_workbench_view.cpp). It therefore
cannot author server-owned objects. The command ledger also retains inventory
removal, Store removal and equipment operations that need subsequent coverage.

Inventory owns a bounded FixedVector of at most 1,024 InventoryItem rows. Each row
contains an Item handle (or unresolved blueprint Resref), uint16 x/y and infinite.
Its occupancy is one 100-bit Storage per page; actual rows/columns/page count are
runtime values. Native grid maxima are 10x10, not a new protocol rule. Current
WorkspaceInventorySelection and page capture support Creature, Item and Placeable
owners. Store category grids are separate and are not silently treated as this
same owner selection. Item footprints come from ObjectItemLayoutState populated
by the profile; no NWN base-item tables, equipment slot counts or rule IDs belong
in this operation contract.

Inventory::slot_to_xy / xy_to_slot define a bottom-anchored row convention.
Reuse them: do not hand-code a second coordinate conversion. Received page cells
already contain item handles, dimensions and display coordinates. Native rows and
membership are stable during a grid move; positions and occupied cells change.
ASSUMPTION: normal gestures move one item; batches must also support multiple
items and swaps atomically. This affects UI frequency assumptions, not correctness.

Existing equipment_changes is a reusable source of validation patterns, but its
Creature-only full equipment snapshot and 18-slot policy do not fit a generic
same-owner grid relocation. Inventory's occupancy helpers and profile-populated
footprints do fit. Do not revive the retired equipment protocol or add EntityId.

## Decision and batch contract

Use ObjectHandle owner/item identities and exact expected/desired native x/y
coordinates. No row index is a durable or wire identity. A native prepared batch
validates every owner/item, stages touched occupancy, clears all moving sources,
then inserts all destinations. This permits swaps without intermediate overlap.
Publish coordinates and occupancy together only after durable server admission.

| Boundary | Input / output | Ownership and lifetime | Rejection policy |
| --- | --- | --- | --- |
| Capture | Up to 128 unique (owner,item) targets across up to 16 owners -> ordered current coordinates and per-item placement versions | Owned output rows; owner-thread native lookup only | Stale handles, unresolved items, wrong/duplicate membership or unavailable footprint reject atomically |
| Prepare | Same targets plus expected/desired x/y -> staged coordinates and occupancy for touched owners | Prepared state owns buffers; native borrows confined to exclusive admission/publish interval, guarded by service generation | Wrong source coordinate/version, duplicate item, invalid dimensions, out-of-grid destination, overlapping final layout or changed membership rejects all rows |
| Commit | Prepared row batch plus durable owner/item targets -> existing compact SQLite operation/history commit | Same server owner thread; no acknowledged change before durable commit | Storage failure discards staging; no native changes or broadcast |
| Publish | Prepared batch -> native row coordinates and occupancy, then dirty owners and subscribed view invalidation | No allocation or profile execution after durable acceptance | Preparation must make publication infallible; verify this before integration |
| Replay/checkpoint | Paths/root identity plus nested UUIDs and exact before/after coordinates -> rebound placements and source-preserving JSON position patches | Existing workspace identity/operation/checkpoint services | Missing/ambiguous owner/item, wrong ancestry or source position rejects; never overwrite unrelated inventory content |

The grid dimensions and footprint remain authoritative server data. Existing view
coordinates are enough for tentative drag feedback; acceptance always checks live
membership and occupancy. An item never changes owner, native row order, infinite
flag, equipment state or nested object contents in this first operation. No object
creation/destruction or new pages. Invalid input rejects rather than clamps.

Conflict unit is the item's placement slot, plus validation of currently occupied
destination cells. Two moves of different items need not conflict merely because
they share a file or grid, but cannot overlap. Undo uses the inverse coordinates
and current occupancy; another user's item occupying the original cells rejects
undo instead of moving that item. Membership/ownership changes also invalidate
stale placement requests. Profile footprint changes are read at preparation time.

Use persisted paths for roots and UUIDs for descendants, including both owner and
item. Handle numbers and source indices never enter the durable identity. Existing
same-file graph membership must be proved before writing the operation. No
multi-document commit is needed for this first same-owner relocation.

## Cost and simplification

On Linux/Windows x86-64, preparation scans existing rows for each touched owner,
resolves live footprints, and stages its occupancy. Dominant cost scales with
participating inventory rows and page count, not the area object graph. Batch
limits reuse the existing 128-row/16-owner convention; validate native page/storage
sizes before copying. No measured latency claim. Measure real placement batches
before optimizing or promising a latency budget.

Use contiguous requested/staged rows and page bitsets. Native object handles are
necessary identity boundaries; resolve once per participating owner/item and keep
row indices for the subsequent transform. No per-cell object lookups. Reuse native
coordinate/occupancy routines and the existing durable/history pipeline. Remove
whole-equipment snapshots from this path; do not introduce an RPC per widget,
a second resource manager, a reservation service, or a universal topology editor.

## Implementation sequence and files

1. Native batch preparation/publication in objects/InventoryPlacements.hpp/.cpp,
   using Inventory, ObjectComponentSystem and ObjectManager. Tests cover multiple
   owners, swaps, rectangles, unchanged ordering, stale membership, atomic failure,
   invalid geometry and exact undo. CMake registration only; no server types in core.
2. Extend object_assignments/object_history with exact placement capture, grants,
   retained versions and inverse/rebase behavior. Include owner and item in scope
   and change tracking. Integrate preparation with mixed batches before publication.
3. Extend workspace_operations/history/intents and source-preserving checkpoints
   with a versioned placement partition; old supported frames retain their layout.
   Reuse identity binding for both owner and item. Complete crash replay tests before
   enabling client edits; reject malformed bounds and stale ancestry atomically.
4. Wire authenticated capture/intent admission through existing transport. Grant
   mutation of the owner's layout and membership of the selected item; a visible
   item alone is not write authorization. Recheck scope on undo and reconnect.
5. Bind existing inventory drag state to received cells/publications. Send a batch
   through BrowserAuthoring; clear no client-native inventory. Publish received
   replacement pages through existing lifecycle. Preserve cancellation/tab switches.
6. Actual-control, two-client, rejection, retry, undo/redo, crash/restart and complete
   native JSON comparisons. Linux CPU first; graphical and Windows remain separate.

Done means the ordinary grid drag performs a durable server edit, both clients
receive the new layout, and personal undo plus restart preserve unrelated items
and JSON. A green handshake or native helper test alone is not acceptance.

## Later inventory stages and unresolved questions

- Equipment: profile-owned slot/rule metadata and coupled displacement batches;
  keep gameplay validation shareable without NWN-specific wire fields.
- Transfer across owners/documents: explicit ownership change, cycle prevention,
  coupled durable targets and inverse topology. Complete its design before coding.
- Remove/create: durable subtree representation and detached-object lifetime across
  history/recovery; do not rely on client shared_ptr ownership as authority.
- Store categories: profile-owned category selection and growable-page semantics.
- Existing arbitrary invalid native layouts: first stage rejects with owner/item
  context; repairing malformed layouts is a separate explicit operation.

## Implementation evidence: native capture

InventoryPlacements.hpp/.cpp now provide a batch capture contract over unique
(owner,item) targets and native uint16 x/y coordinates. Output rows preserve input
order with expected == desired; errors leave the caller's entire output unchanged.
The implementation checks live owner/item handles, supported grid owners, actual
grid dimensions/storage count, exact membership, duplicate rows/membership and
profile footprint bounds. It does not grant permissions or change native data.

Current capture cost: bounded stack staging for 128 rows/16 owner identities,
linear membership search per requested item (at most 128 x 1,024 native rows),
plus duplicate-input checks. Capture rows use stack storage; diagnostic context
uses the existing error-context machinery.
This simple first capture does not yet provide the prepared occupancy transform;
that transform must index/cache participating owners and rows rather than repeat
native resolution during publication. No latency or speedup measurement is claimed.

Linux CPU build passes at -j2; all three InventoryPlacements tests pass in
`tmp/server-client-verification/inventory-capture/`. They cover ordered multi-owner
capture, rectangular footprints, native nonmutation, invalid positions/footprints,
duplicate membership, destroyed item handles, owner/row limits and atomic output
failure with diagnostic context. Clang-format and git diff --check pass.

Next: staged occupancy validation and guarded allocation-free publication, followed
by admission/history, durable replay/checkpoints, and the existing received drag UI.
The grid-move feature is not usable yet; native capture alone is not acceptance.

## Implementation evidence: staged native placements

PreparedInventoryPlacements now reconstructs each touched grid using existing
Inventory coordinate/occupancy helpers and profile-populated footprints. It rejects
unresolved/stale/self-owned items, duplicate membership within/across participating
owners, overlapping source rows and inconsistent occupancy. Clearing all moving
sources before inserting destinations permits coupled swaps. Preparation preserves
live rows and an earlier output token on failure. Publish rechecks service lifetime,
full captured rows/occupancy/dimensions and item footprints before any write; it
writes only moved coordinates and swaps staged occupancy without allocation.

The prepared token owns a native staging Inventory per touched owner (including
its existing fixed 1,024-row capacity), a copy of actual source rows, footprint
metadata, source occupancy and moved indices. This deliberately reuses native
occupancy operations rather than introducing a second grid algorithm. Memory cost
is the per-owner native row capacity plus O(actual rows + pages + requested moves).
Capturing source/footprint data once per prepared owner makes publication index-based;
object handles are resolved only for prepublication validation. No native pointers
are retained across calls. Preparation and durable admission/publication must share
one exclusive owner-thread interval; successful publish consumes the token.
No measured latency or speedup claim is made.

Linux CPU build passes at -j2. All eight InventoryPlacements checks pass in
`tmp/server-client-verification/inventory-staging-final/`: capture/error boundaries,
swaps and exact inverse, occupied destination rejection, preserved prior prepared
token, multi-owner late-change atomic rejection, footprint changes, inconsistent
occupancy, out-of-bounds destinations, moved-token consumption and cross-owner
shared membership rejection. Formatting and git diff --check pass. The native
capture/prepare/publish layer is ready for assignment/history integration; no
connected drag or durable inventory operation is claimed yet.

## Implementation evidence: mixed native transaction

PreparedObjectFields now owns the prepared placement partition alongside primitive,
text, spatial, spawn and variable partitions. Placement grid owners share the
existing sixteen-owner budget (item handles are member identities, not separately
mutated field owners). Every partition must pass can_publish before any writes.
Moves transfer/consume the placement token with the enclosing transaction. Empty
placement batches allocate no owner staging vector; common noninventory edits do
not reserve sixteen Inventory staging records.

Linux CPU build passes at -j2. All 35 ObjectTexts checks and 42 server assignment
checks pass in tmp/server-client-verification/inventory-mixed-fields/. The new
mixed test stages a scalar, comment and item move, changes the captured grid, and
proves none publish. Restoring the grid permits the same token to publish all
three. Existing text/spatial/spawn/variable admission regression checks remain
passing. Formatting and git diff --check pass.

Next is the server placement grant/version/effect partition, then history and
durable targets/checkpoints before any connected drag is enabled. Native mixed
publication is not itself a persisted operation. During server admission design,
explicitly address a batch that also changes a profile field affecting item
footprints: final-state footprint policy must be validated before durable commit,
not repaired by a postcommit profile callback. The first grid-drag command contains
placement rows only; no generic field name may be hardcoded to infer this policy.

## Implementation evidence: placement capture and retained versions

The server now captures placement rows only after checking sorted, unique exact
(owner,item) grants against the current binding/service generation. Ordered output
contains native coordinates and the retained placement version (one for untouched
slots). It reuses native capture rather than duplicating membership/footprint
validation. The existing ObjectFieldVersions ledger owns sorted placement seeds;
seeds share the 100,000-selector limit with other field partitions and require
versions 2..INT64_MAX. Invalid seeds preserve the previous ledger. Pruning removes
rows when either identity dies, but retains a live detached item's version so
membership changes cannot reset its conflict history.

Capture uses bounded stack staging, binary grant/version searches and the existing
bounded native membership scans. Cold seed binding sorts once and validates native
targets in batches of sixteen. No latency improvement is claimed. Existing error
context is captured before unwinding; native capture completes before its error
string is converted to a diagnostic view.

Linux CPU build at -j2 and all 44 ObjectAssignments tests pass in
`tmp/server-client-verification/inventory-placement-capture-final/`. Added coverage
checks exact grants, duplicate grants/requests, stale bindings, default/seeded
versions, invalid/duplicate seed atomicity, detached live membership retention and
dead item pruning. Formatting and whitespace verification pass. This adds no wire
or journal placement partition and does not enable connected dragging.

Next: placement admission/effects, counter publication and inverse/history, then
explicit versioned durable adapters. When extending ObjectAssignmentBatch, every
not-yet-supporting serializer must reject placement rows rather than silently drop
them. The first connected command remains placement-only; final-state profile
footprint policy for mixed field/placement edits remains an explicit requirement.

## Admission implementation contract

Reuse PreparedObjectAssignments and PreparedObjectFields for placement batches;
no second transaction or equipment protocol. Extend assignment/effect rows with
flat owner/item targets, versions and native coordinates. Stage sorted counter
insertions/updates before publication; publish only into reserved storage after
all native receivers validate. Capture remains the existing separate ordered batch
API. Changed rows emit consecutive version transitions; no-ops still validate
expected coordinates and versions. Metadata reversal swaps coordinates and uses
the recorded accepted version. Existing exact owner/item grants are required.

Initially reject batches combining placement and other assignment partitions:
profile-derived final footprints are not yet a validated mixed-edit contract.
Reject placement rows explicitly at unsupported history, intent and durable
adapters until those stages land; no serializer may silently discard them.
This is temporary staged integration, not completion of inventory authoring.

CPU cost: bounded native occupancy preparation plus sorted ledger lookup/merge;
new retained memory scales with changed placement slots under the shared 100,000
selector cap. No benchmark claim. Tests must prove grants, swaps/inverse, version
conflicts/exhaustion, no-ops, failed native publication and unsupported-adapter
rejection before connected UI is enabled. Existing text/spatial/variable tests
remain regression gates. Owner-thread exclusivity and service lifetime rules are
unchanged; no pointers to native inventory survive in the retained ledger.

## Implementation evidence: placement admission and inverse effects

ObjectAssignmentBatch and ObjectAssignmentEffects now carry bounded placement
partitions. Existing PreparedObjectAssignments stages exact-grant capture,
version comparisons, native occupancy validation and sorted retained counter
updates. Publication checks the native token before writing either native rows
or counters, then merges into reserved ledger storage. No-op rows validate their
expected state but emit no effects or new versions. Exhausted versions permit
validated no-ops and reject changes; stale versions report conflicts. Changed
effects support checked forward/inverse packing with consecutive versions,
unique item identities and at most sixteen grid owners.

This reuses the existing mixed-transaction owner-thread protocol and native grid
transform. Structural placement identity checks are shared by capture and effect
packing; no scalar-variable or profile-specific selector policy is borrowed.
Retained row count includes placements in the existing shared capacity admission.
There is no runtime latency measurement or improvement claim.

Linux CPU build at -j2 passes. All 106 focused checks pass (48 ObjectAssignments,
33 ObjectHistory regressions, 25 WorkspaceOperations regressions) in
`tmp/server-client-verification/inventory-placement-admission-final/`. New checks
cover exact grants, coupled swap and inverse, stale guards, validated no-ops,
late native-grid changes preventing counter publication, exhausted versions,
invalid/duplicate effects and rejection of mixed placement/property batches.
Unsupported intent/capture and durable operation encoders explicitly reject the
new partition and preserve output buffers; tests prove these rejection paths.
Formatting and git diff --check pass.

Personal history integration, persistent owner/item targets, journal/checkpoint
encoding, authenticated transport and received drag UI remain unfinished. Existing
history regression success does not establish placement undo/redo: only direct
forward/inverse assignment effects are implemented here. Connected placement edits
remain disabled. Mixed placement/property operations remain rejected until final
profile footprint validation is designed and implemented.

## Personal history integration contract

Extend existing history entries with placement guards and sorted row indices,
keyed by (owner,item). Reuse same-stream compensation rebasing; never rebase a
foreign stream. Undo/redo pass through current exact placement grants and native
occupancy admission. Occupied inverse destinations reject the whole compensation
without advancing sequence, guards or native state. Retained history dependencies
include both grid owners and item handles: up to 16 + 128 identities, sorted for
existing expiry searches. This expands only cold history dependency metadata;
assignment owner limits remain sixteen.

History byte accounting includes placement effects, guards and order arrays under
existing per-stream/global retention caps. Durable history encoding must reject
placement entries/rebases until its explicit format update. Verify two streams,
occupied inverse destinations, repeated same-stream undo/redo rebasing, grant
revocation and item-dependency expiry; no connected or durable acceptance claim
from in-memory tests. No new undo service or speculative topology support.

## Implementation evidence: personal placement history

Placement effects now participate in the existing personal history table: guard
arrays, sorted row indices, owned-byte accounting, compensation matching and
same-stream guard rebasing. Undo/redo re-enters assignment admission with current
exact owner/item grants and occupancy validation. A failed compensation leaves
native coordinates, accepted sequence and history phase unchanged. Foreign-stream
compensation does not rebase the requesting user's stale placement guard.

History dependencies include selected item handles as well as grid owners;
expiry can retire an entry by either identity. The bounded scratch dependency
array holds sixteen owners plus 128 members, while the actual retained vector
contains only unique dependencies. The normal sixteen-owner admission bound is
unchanged. Placement effect/guard/order storage counts against existing history
retention budgets. No performance measurement or speedup claim is made.

Linux CPU build at -j2 and all 97 focused checks pass (38 ObjectHistory,
48 ObjectAssignments and 11 WorkspaceHistory regressions) in
`tmp/server-client-verification/inventory-placement-history-final/`. Added tests
prove independent stream moves, occupied inverse rejection without sequence
advance, own-chain repeated undo/redo, revoked-grant rejection, foreign-stream
non-rebasing, item dependency expiry and an eighteen-item batch with nineteen
retained dependencies. Old durable history encoding rejects placement changes
without modifying the caller's output. Formatting and git diff --check pass.

These are in-memory history checks. Durable owner/item binding, journal/replay,
source-preserving JSON checkpointing, authenticated wire operations and ordinary
received inventory dragging are still required before connected acceptance.

## Durable placement layout decision

RNOP v6 retains the v1-v5 prefix and counts, then appends <=128 stable item
targets (path/type/UUID) and <=128 placement rows (owner index u32, item index
u32, expected x/y u16, desired x/y u16). Item UUIDs must be nonnil and type Item;
owner is Creature/Item/Placeable, each item is used once, both targets share one
canonical document path, and at least one placement is present. Mixed operation
families are rejected for the current footprint policy. No live handles or slot
versions enter the record. Existing <=16 owner table and <=128 identity lookup
batch limits remain unchanged; the separate member table fits native batch limits.

Capture identifies owners and members in two existing identity batches; replay
resolves both tables, derives exact recovery grants and fresh ledger guards, then
uses existing placement admission with recorded expected coordinates. Native
membership checks reject a UUID that now belongs to another inventory. Original
codec versions keep their exact encodings. Wire/owned-byte limits remain 4 MiB per
record and 32 MiB per batch. Unsupported checkpoint and history paths reject the
partition until their corresponding integration, never silently discard it.

## Implementation evidence: durable placement codec and replay

RNOP v6 now encodes a separate stable nested-item table and placement rows after
the existing counts. Owner table limits and old version encodings are unchanged.
Validation rejects missing/non-Item UUIDs, same owner/item identity, cross-document
paths, unused/duplicate members, invalid indices, unchanged rows, excessive rows,
unsupported mixed families and truncated payloads. Output remains atomic across
batches. uint16 coordinates retain the native range; live grid bounds remain a
native admission check rather than a profile assumption in the wire codec.

Capture checks live inventory membership, then resolves owner and item identities
in separate existing bounded identity batches. Nonplacement capture skips the
extra member lookup. Replay resolves both stable tables, retains recorded expected
coordinates, derives current ledger guards and exact grants, and reuses native
prepared placement admission. Another resolvable item/owner UUID that does not
match the actual membership is rejected. Checkpoint staging explicitly rejects
placements until source-preserving coordinate patching is implemented; personal
history and client protocol encoding still require their format extensions.

Linux CPU build at -j2 passes. Initial run passed 113 checks (27 operations,
48 assignments, 38 checkpoint regressions) in
`tmp/server-client-verification/inventory-placement-durable/`. After adding the
explicit capture-membership check and wrong-owner/member replay assertions, all
75 affected operation/assignment checks pass again in
`tmp/server-client-verification/inventory-placement-durable-final/`. Codec tests
check every truncated prefix and malformed targets with atomic batch outputs.
The replay test records a nested item, restarts services, reorders area objects,
proves both live handles changed, restores fixture profile footprint data, and
applies the record by UUID. Reapplying stale before-coordinates rejects. Formatting
and git diff --check pass.

This verifies the durable record adapter and in-memory restart replay, not an
accepted production-host placement journal transaction. JSON checkpoint patches,
durable history versions, authenticated client capture/intent and inventory drag
integration remain the next gates.

## Placement checkpoint transform contract

Use the existing checkpoint DOM, source graph and prepared leaf replacements.
Resolve member UUIDs in one bounded identity batch, capture current native
placements, and require native coordinates to match before (prepare) or after
(recovery overlay). For each row locate the member via the document's sorted
handle index; require inventory collection, recorded parent == resolved owner,
inline authored membership, and source wrapper's item pointer == mapped member.
Only stage wrapper.position (two uint16-valued JSON integers); compare its current
value to recorded before-coordinates, not the graph's original bootstrap position.

Preparation owns small position-array replacements under existing JSON metrics,
depth and byte limits. Publication uses the existing allocation-free swaps and
source generation guard. No ownership arrays or object payloads are copied or
reordered. Retained DOM pointers are justified by frozen topology and existing
source generation/lifetime checks. Invalid membership, position shape/value or
late source-generation change rejects atomically. Tests compare complete JSON
including unknown wrapper/item metadata, exercise repeated/inverse moves, and
check failed batch preparation preserves both sources and a prior ready token.

## Implementation evidence: source-preserving placement checkpoints

Checkpoint preparation now resolves stable member identities, checks live native
coordinates and maps each member through the retained document graph. It requires
inline inventory collection membership under the resolved owner and verifies the
source wrapper points to that exact mapped item. Only the wrapper's position array
is staged. Current source coordinates must equal the recorded before-value;
bootstrap graph coordinates are not reused as current state. Existing prepared
leaf publication, metrics, reservations and generation checks apply unchanged.

Linux CPU build at -j2 and all 67 focused checks pass (40 WorkspaceCheckpoints,
27 WorkspaceOperations) in
`tmp/server-client-verification/inventory-placement-checkpoints-final/`. New tests
compare complete JSON after a normal move and inverse recovery overlay, preserving
unknown wrapper/item/root/component data. A second-row failure preserves clean
sources and an earlier ready update, which still publishes correctly afterward.
Tests also verify repeated recovery overlay rejection fences staging, as required
by the existing recovery contract. Initial assertions incorrectly tried to encode
clean sources as dirty and reuse fenced recovery staging; these were corrected
without weakening production behavior. Formatting and git diff --check pass.

The transform stages only two coordinate values per selected row plus existing
per-field metadata; it does not copy inventory object arrays. No timing or speedup
claim is made. Durable history encoding and production journal/transport/UI
integration remain unfinished; successful leaf checkpoint tests are not connected
inventory acceptance.

## Durable placement history envelope contract

RNHS/RNHI v6 add placement counts after variable counts: RNHS offset 92,
96-byte header; RNHI offset 40, 44-byte header. Placement guards and before-version
columns follow variable columns in original effect order. Rebase metadata offsets
include the extra count and preceding column sizes. Old entries keep their exact
v1-v5 bytes. Retirements derive the same v6 expected metadata after object expiry.
These remain encode-only lifetime records; restart recovery uses RNOP, not stored
history as edit authorization. Existing metadata/inverse/transaction quotas apply.
Tests inspect bytes independently, verify two-step undo guard rebases and immutable
inverse payloads, and verify exact expected metadata for retirement.

## Implementation evidence: durable placement history

RNHS/RNHI v6 now encode placement guard/before-version columns and the additional
count. Metadata rebasing writes the placement column at its documented offset;
retirement emits exact v6 expected metadata. The same prepared RNOP bytes are
shared with history inverse storage. Existing lifetime, metadata, inverse and
transaction budgets apply; older partitions retain their versioned encodings.
No restartable personal undo is introduced: stored lifetime history is retired
on restart, while RNOP recovers accepted native changes.

Linux CPU build at -j2 and all 78 focused checks pass (12 WorkspaceHistory,
38 ObjectHistory, 28 WorkspaceOperations) in
`tmp/server-client-verification/inventory-placement-durable-history/`. Independent
byte inspection verifies v6 headers, placement counts, active/before guards,
embedded RNOP, same-stream rebased metadata and exact retirement metadata.
The new real SQLite test commits RNOP and history together, discards the prepared
native edit before publication, closes/reopens the store, restarts native services,
and replays against changed item handles. Exact history retirement succeeds after
reopen; incorrect expected metadata rejects. Formatting and git diff --check pass.

This proves storage/replay through WorkspaceStore and the native adapters, not
production transport/host inventory acceptance. Next: authenticated placement
capture/intents, authority scope and view invalidation, then ordinary inventory
drag UI and actual-host/two-client recovery checks.

## Authenticated authority and live assignment contract

RNWI/RNWC v6 append a placement count and <=128 rows after all prior assignment
counts: owner u64, item u64, version u64, expected/desired x/y u16. Payloads remain
<=64 KiB. Validate handle shape, unique items, <=16 grid owners, positive versions
and placement-only batches before receipt hashing. Ready capture replies require
identical before/after coordinates; failed replies contain no placement rows.
Older wire versions retain their exact bytes. Capture-query transport support is
separate; until it lands no network caller gains an implicit placement grant.

WorkspaceAuthoringGrant gains an exact owner/item span. Authority capture stages
output atomically; acceptance and compensation pass those grants into history.
Dirty-source adoption tracks grid owners (members are dependencies inside their
source graphs), and placement effects force existing full root/view invalidation
rather than a spatial-only cut. Use normal checkpoint/journal publication and
retained receipt behavior. Test actual composed authority capture, commit, retry,
undo and source-preserving checkpoint before binding client dragging.

## Implementation evidence: live assignment wire and workspace authority

RNWI/RNWC v6 now preserve bounded placement rows and include them in canonical
request identities. Codec validation rejects invalid handle shapes, repeated items,
missing versions and unsupported mixed batches; baseline replies require identical
coordinates. Existing query formats and old assignment/reply versions are unchanged.
Workspace authority capture stages placement output atomically, requires exact
grants and routes assignment/compensation through the existing durable transaction.
Changed grid owners drive source adoption, checkpoint staging and normal root/view
invalidation. Placement changes cannot take the sparse spatial-only publication path.

Linux CPU builds at -j2 pass. Initial run passed 119 checks (48 intent/history
adapters, 48 assignments, one inventory authority case and 22 existing authority
checks) in `tmp/server-client-verification/inventory-placement-authority/`.
After adding storage-failure coverage, both inventory authority tests pass in
`tmp/server-client-verification/inventory-placement-authority-final/` (120 unique
checks overall). Codec tests cover roundtrip, every truncated prefix, malformed
rows, hash sensitivity and baseline/failed-reply shape. The composed authority test
covers exact capture grants, commit, duplicate receipt, undo and full source JSON
checkpoint comparison. A SQLite recovery-record insert failure preserves native
rows, occupancy, source bytes and history, and fences the owner under the existing
storage-failure contract. Formatting and git diff --check pass.

Peer capture-query selection/grant retention is still pending; the peer-grant
setter explicitly rejects placement grants rather than silently dropping them.
No client drag or two-peer placement acceptance is claimed. Next: query transport,
peer scope/compensation grants, and received inventory drag integration.

## Placement capture query contract

Tier 1 transport prerequisite. Existing RNWQ v1–6 queries and RNWI/RNWC v6
placement assignments are the reusable paths; no new transport is needed. Input
is a client-owned batch of 1–128 owner/item selectors across at most 16 grid
owners. Output is an atomic decoded selector vector, not permission. RNWQ v7
appends a count and owner/item u64 pairs after zero prior-family counts. Mixed
families, duplicate items, malformed handles, oversized counts and truncated
frames reject without changing output. Lifetime is the decoded request.

On Linux/Windows CPUs this adds bounded linear serialization and bounded pairwise
duplicate checks (128 rows maximum); no latency improvement is claimed. The common
case is a one-item drag. Reuse the existing batch codecs, handle validation and
64 KiB frame cap. No pointer-heavy traversal or format abstraction is added.
Done for this prerequisite means roundtrip, truncation, malformed counts/targets,
atomic output and existing-version tests pass. Peer admission and client dragging
remain subsequent acceptance gates; a decoded selector never grants access.

Implementation evidence: RNWQ v7 placement selectors are implemented. Both
workspace test targets build at -j2. All 64 headless checks pass (50 intent/history
adapters, 12 existing peer-authoring tests, two inventory-authority tests), recorded
in `tmp/server-client-verification/inventory-placement-query-final/`. The new codec
checks cover every truncated prefix, malformed selectors/counts, unchanged outputs,
and 128 members across 16 owners versus rejection of a seventeenth owner.

Peer grant retention is not yet connected: process_capture explicitly denies
placement queries, matching the existing rejection of placement peer grants.
This avoids a successful empty baseline while integration is incomplete. These
existing peer tests are regression evidence, not placement peer acceptance.
Next implement retained owner/item grants, capture scope checks, compensation grant
reconstruction, and a real two-peer placement test before client drag integration.
No GUI or Windows runtime acceptance was performed. No performance claim is made.

## Peer placement admission integration

Tier 1 integration of the existing authoring contract. Input is decoded placement
selectors/assignments and exact host grants; output is a captured baseline or a
durable committed/rejected outcome. Retain sorted owner/item targets in each
connection for its lifetime, bounded by existing capture limits. Toolset scopes
must cover both identities; capture and compensation use current scopes, and the
native layer rechecks actual membership. Explicit peers retain only host grants.
Validate all grant rows before replacing any connection state. Reuse existing
capture, history, outcome, and subscription invalidation transforms; no new
permission service or protocol. Cost is one bounded vector per granted peer and
linear scope scans on requests on the server owner thread, not per frame.

Verify with two loopback clients: allowed capture/move/retry, denied capture and
forged move, revoked undo then regranted undo, plus existing peer regressions.
Local toolset compensation reconstructs exact targets from retained history and
checks scope again. Graphical drag acceptance remains a separate required gate.

Implementation evidence: peer placement grants are retained and used by capture,
commit and compensation. The temporary placement denial is removed. Two new
loopback tests and 14 existing peer/inventory-authority tests pass (16 total), in
`tmp/server-client-verification/inventory-placement-peers-final/`. Tests prove
exact grant isolation, forged move rejection, atomic grant-batch failure, retained
retry outcome, capture version advancement, revoked/regranted undo, and checkpoint
coordinates. Toolset coverage rejects area-only descendant access, requires an
installed inventory page, rejects undo after root invalidation, then reconstructs
history grants after area/page renewal without a new capture.

The first scope test exposed that nested members are intentionally absent from
root direct-object bindings. Placement scope now follows the existing same-peer
inventory_members and inventory_parent chain, bounded by view_interest_limit and
strictly decreasing parent subscription IDs. Each page must be live and current,
with inventory-read capability and an authorized current root. Native admission
separately rechecks membership and occupancy. This applies to installed pages under
area or standalone roots; the new integration fixture verifies the area case only.
Nested multi-level and standalone page runtime acceptance remain to be exercised
with client integration. Subscription setup in the new toolset test is explicit
fixture state, not a claim of testing the complete inventory view handshake.

The scope walk borrows immutable rows in the existing contiguous subscription
vector during one owner-thread request, with no retained pointer or allocation;
this avoids copying subscription payloads. It is bounded request-time work, not a
frame loop. No performance improvement is claimed. Build (-j2), clang-format and
git diff --check pass. No GUI/GPU or Windows runtime check was performed. Next:
received inventory drag capture/submit and end-to-end inventory-page acceptance.

## Client placement gesture queue

Tier 1 client integration. Input is a received-page publication and 1–128
InventoryPlacementAssignment rows (owner/item, displayed before coordinates,
desired coordinates); output is the existing RNWQ capture then RNWI intent.
BrowserAuthoring owns the draft until submission/cancellation and owns an ambiguous
submitted intent through reconnect. The common gesture contains one item. Capture
must match exact ordered targets and displayed coordinates before desired values
are copied into the server-versioned batch. Stale publication, changed baseline,
denial or malformed reply cancels the draft; disconnect preserves only already
submitted intent. Undo cannot overtake a queued placement draft.

Reuse the existing receipt/history/reconciliation paths. No local native lookup,
new queue, occupancy authority or protocol is added. Cost on the UI thread is
bounded copying of up to 128 flat rows per gesture and one capture round trip;
no speed claim is made. Extend capture matching and changed-assignment detection
so placement edits participate in history and redo-discard behavior. Verify
successful batched submission, stale/denied/mismatched replies, cancellation,
no-op/history semantics and disconnect retention before enabling the drag source.

Implementation evidence: BrowserAuthoring now owns placement drafts and advances
batched capture/submission through the existing session. Capture matching includes
exact ordered placement targets. Changed placements participate in redo-discard
selection; unchanged placements preserve redo references. Disconnect drops drafts
while retaining submitted intent identity, and undo/redo cannot overtake a queued
placement draft. All 43 BrowserAuthoring tests pass, including four new placement
tests, in `tmp/server-client-verification/inventory-placement-client-final/`.
The batch test moves two items in one intent with independently captured versions;
stale-publication, changed-coordinate, denied and wrong-member cases do not submit.
Build (-j2), clang-format and git diff --check pass. No local native object lookup
or mutation was introduced in this queue.

The inventory widget does not yet create or advance this draft: received inventory
still blocks dragging. Next connect its received-row hit/drop path, publication
checks and frame advancement, update other control busy guards, and verify through
real inventory-page subscriptions. Coordinate conversion must reuse Inventory's
bottom-anchored convention without resolving server ObjectHandles locally. These
queue tests do not constitute graphical or full client-to-server drag acceptance.

## Received inventory drag integration

Tier 1 UI integration. Received pages already supply sparse row identities,
page/row/column and footprint; DOM gestures supply pointer coordinates. Transform
these into an owner/item before/after placement draft, preserving the existing
widget and pointer-release protocol. One active drag is genuinely singular;
assignment submission remains batch-shaped. Before dropping, require current tab,
publication, selected page/item, valid dimensions and an idle authoring consumer.
Use received footprints for feedback; reject out-of-grid and occupied displayed
cells locally, and always let server capture/admission verify native state.

Share Inventory's coordinate arithmetic through a bounded batch conversion helper
(<=128 slots, rows 1..10, pages 0..254, columns 0..9); validate all inputs before
writing output. Existing scalar Inventory conversion retains its behavior and
shares the arithmetic. No empty native inventory allocation and no local handle
lookup for received data. Cost is linear inspection of the visible page on drag
motion and two coordinate conversions on release. No performance claim is made.

Enable carried-item moves only, not equipment or removal. Advance drafts only
while the displayed publication remains current; other controls cannot overtake
one. Verify with headless RmlUi gestures, non-native handles/colliding local objects,
page replacement and stale releases, existing inventory interactions and queue
tests. Full network/GUI drag acceptance remains a separately reported gate.

Implementation evidence (2026-11-15): received inventory carried-item dragging is
now enabled for Creature, Item and Placeable pages. Geometry reads received
footprints, not ObjectManager. Visible-page bounds/occupancy provide tentative
feedback; release rechecks tab/epochs/publication/item identity, queues an owned
placement draft, and does not mutate native rows. The existing pointer-release
route applies drops. Frame advancement starts/resumes authoring and cancels drafts
when their publication/page is no longer current. Other scalar/text/variable and
spatial controls treat placement drafts as busy. Equipment and removal remain
blocked on received pages.

Inventory coordinate arithmetic is shared by the existing native scalar method
and a new bounded batch helper; no temporary Inventory allocation is needed.
The client executable and rollnw_test build at -j2. All 46 focused headless tests
pass: 20 ClientInventoryWorkbench, 17 input validation/routing and nine native
placement/conversion tests. Evidence:
`tmp/server-client-verification/inventory-placement-widget/`.
The received-page fixture verifies drag start with nonexistent local handles for
all three owner types. The colliding-local-inventory fixture verifies a real RmlUi
drop queues the exact owner/item and converted before coordinates, rejects a stale
release, and preserves local rows, mutation epoch and undo history. Conversion
checks native parity, page boundaries and atomic rejection of invalid slots.
Formatting and git diff --check pass. No graphical/GPU or Windows run was done.

Next acceptance gate: drive the widget drop through real received inventory-page
subscriptions, authoritative commit, refreshed page, personal undo and persistence.
The current widget and transport tests cover their respective halves; they do not
yet prove that complete connected UI path. Standalone and nested-page scope cases
remain required alongside the area fixture. Do not start equipment/transfers yet.

## Connected widget acceptance

Tier 1 verification integration. Use an imported native project with one added
area containing a UUID-bound container and child Item. Start the actual owned
server; install Area, information, inventory-page, summary and icon subscriptions
through BrowserViews. Publish their decoded data to the existing headless RmlUi
widget, perform its drag/drop, advance BrowserAuthoring, and verify a fresh server
page after commit and personal undo. Clean shutdown must leave the expected native
JSON coordinates. No synthetic peer grants or direct native server writes after
startup. The test does not render a 3D area or exercise GPU behavior. Existing
transport and widget fixtures supply the patterns; no new runtime system is needed.

Implementation evidence (2026-11-15):
`ClientInventoryWorkbench.ReceivedDragCommitsRefreshesUndoesAndSavesThroughOwnedServer`
passes headlessly against the actual child server. Evidence:
`tmp/server-client-verification/inventory-placement-connected-final/`.
The fixture imports a native project, adds a UUID-bound placed container with one
inline Item, and uses normal backend startup metadata. Area/page/information/icon
requests are exchanged and acknowledged over the real connection; no peer grant
is injected. The received widget performs RmlUi drag/drop, queues placement
capture, and receives a committed outcome. Fresh subscriptions verify moved,
undone and redone coordinates. Shutdown source JSON equals the original except
for the intended inventory position. Local mutation epoch and local undo remain
unchanged. The test explicitly closes replaced roots; its initial duplicate
metadata discovery and retained-root capacity mistakes were fixture errors fixed
by following the existing startup and consumer-close contracts.

This proves the connected headless widget/authoring path for a placed Item
container. It does not render the 3D scene, exercise the shell's automatic area
refresh scheduling, or claim GUI/Windows acceptance. Nested multi-level page
ancestry, standalone source authorability and two-client disjoint placement UI
acceptance remain separate checks. Existing two-peer exact-grant and native
history tests remain their narrower evidence. Next focus on nested-page scope
acceptance and received-workbench refresh behavior before equipment/transfers.
Build (-j2), formatting and git diff --check pass.

## Nested-page connected acceptance

Tier 1 verification: reuse the owned-server widget scenario with a second container
inside the placed container and one child inside that second grid. Request and
install both inventory pages through the existing parent-page API; author the child
using the same UI queue, then verify refresh, undo/redo and the deeply nested source
position after shutdown. Keep the direct-container case as a separate test. Shared
fixture code takes only the observed topology choice; no production option is added.
Cost is one extra installed page per refresh and a second isolated headless test.
This verifies actual ancestor grants and durable nested UUID binding without
claiming the shell automatically restores its navigation stack after invalidation.

Implementation evidence (2026-11-15): both owned-server widget scenarios pass in
`tmp/server-client-verification/inventory-placement-nested/`. The second case,
`NestedReceivedDragUsesInstalledAncestorPagesAndPersistsByUuid`, installs the
placed container page and its child's page through real parent-dependent requests.
A drag inside the inner container commits, refreshed pages show the changed row,
undo/redo succeed, and shutdown changes only the deepest position in source JSON.
This verifies installed ancestor permission traversal and nested UUID persistence
without injected grants. The shared test helper retains the direct-container case.
No production changes were necessary for this check. Formatting and diff checks
pass; graphical and Windows acceptance remain unverified.

## Remaining shell refresh restoration

Observed in client_application_browser.cpp: full root invalidation retains a placed
BrowserAreaSelection and text selection, then release_client_browser_area cancels
BrowserWorkbench. clear_object_workbench_snapshots clears inventory_item_parents.
No retained inventory path is restored when the new root is installed. Thus the
connected tests' explicit page reopening does not prove automatic nested-navigation
preservation. This is remaining work, not accepted behavior.

Next implementation contract: retain a bounded client-only navigation intent for
the same session/resource/root, containing at most browser_workbench_parent_limit
owner/item/page edges and the selected surface/page. After normal root rebinding,
reacquire each parent page through existing workbench navigation, checking that the
selected Item is present before proceeding to the next edge. Never reuse old
subscription/publication IDs or infer permission from retained handles. Missing
membership stops restoration at the nearest valid parent. Disconnect, resource or
service change, explicit selection/navigation supersedes the retained intent.
Cost is bounded cold intent storage and sequential page acquisition only after a
full refresh; do not add work to ordinary installed frames beyond an empty-intent
check. Reuse current navigation validation and acquisition, not another hierarchy
or protocol. Verify restored page/surface, nested Back behavior, missing members,
stale sessions and user navigation overriding restoration before claiming shell
acceptance. Existing snapshot/gesture tests continue to fence stale releases.

Restoration implementation uses one optional BrowserWorkbenchRestore in shell
state, a fixed array of at most 12 owner/item/page edges, and owned session/tab
identity. Capture/advance are singleton UI-consumer operations (one active
workbench); page acquisition and edits remain existing batch paths. Advance runs
immediately before ordinary workbench advancement, queues a fresh validated
navigation click, then waits for the new owner's Details publication. Pages first
open at zero so their current bounds can be checked before selecting a retained
page. Missing membership or user surface/page/navigation changes cancel restoration
at the current parent. Store ancestry is deliberately excluded from this grid-move
stage. No old grants, subscription IDs or DOM pointers are retained.

Verification (2026-11-15): `inventory-refresh-restore-final` records 24 passing
`ClientInventoryWorkbench` tests and 17 passing input tests. The restoration
checks cover fresh navigation publications, retained page and sparse selection,
missing membership, changed world, explicit user surface/page/navigation changes,
and invalid retained edge counts/indices. The two actual owned-server drag tests
also pass in this run. The incremental `rollnw_test` build at `-j2`, clang-format
dry run on the five restoration source/header files, and `git diff --check` pass.

These are separate scopes of evidence: the connected tests explicitly reacquire
pages; the restoration tests exercise transitions with supplied publications.
They do not yet prove the complete automatic shell invalidation/rebinding sequence,
nested Back behavior after that sequence, or graphical/Windows acceptance. Keep
those gates open. The retained intent adds no protocol or authority; normal page
acquisition must establish fresh access before each child navigation. No latency
improvement is claimed or measured.

### Controller restoration verification

Tier 1: extend the existing ClientNestedGridNavigation fixture, whose protocol
pump supplies bounded inventory pages to the actual workbench controller. Input
is a retained two-edge path plus fresh page replies; output must be the same
selected inner inventory and a usable Back chain. Reuse cancellation, normal
controller advancement and existing page fixtures. Add the root's two pages to
that fixture's response data, release old consumers, restore, then navigate Back.
No production API or protocol changes are planned. Cost is one CPU-only test;
this verifies controller integration, not the renderer-owned shell reload or GPU.
Reject stale paths through existing validation. Success requires fresh page
requests, restored selection, both parent returns, and no native mutations.

Result (2026-11-15): all seven `ClientNestedGridNavigation` tests pass in
`tmp/server-client-verification/inventory-controller-restore/`. The new
`RefreshReacquiresNestedPagesAndRebuildsBackNavigation` runs the actual controller
after cancellation, reacquires a different page request, restores the inner
inventory selection and returns through both rebuilt parent pages with Back.
Native object count and local undo remain unchanged. Build at `-j2` passes.
This closes the controller-level Back verification gap; the fixture supplies
protocol replies, so renderer-owned full shell reload and graphical acceptance
remain unverified.

### Standalone native blueprint acceptance

Tier 1 verification: extend the owned-server drag fixture to write the same
container as a native `.uti.json` catalog root rather than a placed CAF member.
Request that root through open_browser_object, then use the same received grid,
placement queue, undo/redo and shutdown comparison. Input is one inline authored
inventory child with UUID; output must differ only at its position. This does not
claim authorability for unresolved Resref-only members. Reuse the existing fixture
with one explicit topology flag; cost is one isolated CPU host test and no
production protocol/API changes. Failure should identify whether admission,
identity binding or checkpoint materialization needs correction.

Current result: the added standalone test is failing, not accepted. After fixing
its missing explicit JSON serialization-profile argument, the owned server rejects
opening the root with ViewInterestStatus::unavailable (5), before the drag. Evidence:
`inventory-standalone-corrected` has 24 passing tests and this one failure. The
fixture currently writes an instance-profile Item document; catalog_blueprints.cpp
loads standalone sources using SerializationProfile::blueprint. Resolve that
source/profile contract and the handling of inline versus Resref inventory members
before claiming standalone authorability. The failure is retained as a regression
test; no production behavior has been changed for it yet.

### Standalone reference identity decision

Inspection confirms this is an explicit current contract, not an inferred profile
mismatch: read_workspace_blueprint_references requires string item references;
Inventory::from_json(blueprint) reads Resrefs; prepare_workspace_identities truncates
blueprint graphs to the root and rejects reference nodes as authored descendants.
Correct the acceptance fixture to serialize a valid blueprint before assessing
editing. The prior inline instance fixture was invalid for that catalog route.

The source decision is pending user input: preserve item blueprint references with
stable per-entry identity, or embed independent item copies. Preserve-reference
semantics would need UUIDs on authored inventory wrappers, binding only wrapper
placement to the owning source, without treating referenced item properties as
owned by that source. Embedded copies instead require explicit native format,
loader, dependency and ownership changes. Do not silently replace references with
copies to make this test pass. Existing area inline-member support is unaffected.

Valid-source evidence (2026-11-15): the fixture now serializes the standalone root
with SerializationProfile::blueprint. `inventory-blueprint-contract-retry` opens
the root, installs its inventory and queues the real widget drop, then fails the
committed-outcome assertion: status not_committed, diagnostic `Unknown workspace
object handle`. This confirms the reference-child durable binding gap. The first
isolated run instead encountered a child-server startup failure; its cleaned-up
log was unavailable, so no cause is claimed for that run. Keep the standalone
acceptance test failing until the source identity decision is implemented; do not
turn rejection into acceptance or silently embed copies. The existing two CAF
cases remain their previously passing scope. User decision on reference versus
copy semantics is pending.

### Two-peer disjoint placement verification

Tier 1: extend the existing transport fixture with two authored inline inventory
members (one-cell footprints, one four-by-four grid), seeded before identity setup.
Both connected peers capture before either edits, then move different members;
verify the second commit does not conflict on the whole document. Compensate each
stream independently and compare both native positions and checkpoint JSON.
Reuse wire capture/intent/history helpers and exact grants; no new production
state or protocol. Cost is one CPU loopback test and one additional fixture row.
This establishes peer admission/history semantics, not two GUI view refreshes.

Result (2026-11-15): `inventory-two-peer-disjoint-final` passes three peer tests
and two inventory-authority tests with loopback permission. The new two-peer case
captures both baselines before commits, accepts disjoint moves, undoes and redoes
the first stream without altering the second, then undoes the second while keeping
the first move. Final checkpoint JSON equals the original except that first
placement. The intermediate checkpoint was moved after protocol exchanges because
the existing synchronous outcome helper does not dispatch unsolicited catalog
patches. This is a test arrangement, not suppression of server notifications.
The initial sandbox run could not bind GNS; the permitted run verified behavior.
Build at -j2 passes. No GUI refresh or standalone-reference acceptance is claimed.

### Preserve navigation across sparse area updates

Tier 1: inspection found a second refresh boundary: successful spatial delta
installation changes the root ViewContext, so advance_browser_workbench cancels
its old target. That branch retains area/text selection but not inventory intent.
Capture the same bounded workbench intent before installation, explicitly release
the old controller after successful installation, and enqueue restoration only
when root selection can be rebound. This moves the already-required cancellation
earlier; it introduces no extra subscription family or source-format choice.
Failure to release must fail the session rather than retain stale consumers.
Reuse the tested cancellation/restoration controller path. Cost is the same
bounded intent copy and parent reacquisition after context change. Verify build
and controller cases; renderer-owned sparse installation still needs graphical
acceptance, so no claim of full shell verification follows from these checks.

Implementation evidence (2026-11-15): the spatial-install branch now captures
workbench intent, releases the obsolete controller on success, and retains intent
only with rebindable root selection. Failed rebind clears text and inventory
intent together. `inventory-sparse-restore` passes seven nested controller and 17
input tests; build, formatting and diff checks pass. These tests exercise the
reused controller and input paths, not the renderer-owned spatial-install branch.
That graphical integration check remains open. The standalone reference decision
is still pending; this change does not alter blueprint identity or ownership.

### Actual-host inventory crash recovery

Tier 1: reuse WorkspaceStartup's isolated server process, browser protocol pump,
SIGKILL and restart verification. Seed a placed container with one inline UUID
item; open a decoy area first so post-restart live handles differ. Install the
inventory page, submit a placement, verify durable acceptance, kill before source
checkpoint, restart, and recapture the recovered position. Compare source bytes
before restart and full JSON after clean shutdown. No production changes planned;
cost is one sequential Linux CPU host test. This verifies crash replay and UUID
rebinding, not personal history persistence across restarts or Windows shutdown.

Result (2026-11-15): `inventory-host-crash-initialized` passes the actual-host
inventory crash test. The first fixture attempt failed before launch because a
new Item had not been instantiated to populate its footprint; the fixture now
uses normal Item instantiation before adding its member. After durable acceptance,
SIGKILL leaves source bytes unchanged. A new server exposes the recovered x=2
placement despite a changed container handle; clean shutdown changes only the
intended JSON position, preserving the decoy source and arbitrary source marker.
The test uses the normal inventory-page grant and placement capture/intent path.
No production changes were needed. Build, formatting and diff checks pass.
Linux recovery is verified; Windows, full GUI refresh and standalone reference
identity acceptance remain open.

### Missing durable identity diagnostics

Tier 1: workspace outcome boundaries deliberately remove error-context frames
from peer-facing diagnostics; the existing missing-identity message therefore
loses the handle even though ERRARE captured it. On lookup failure only, include
the numeric live handle, type and searched document count in the primary message,
and name the missing durable identity explicitly. Keep breadcrumbs in the server
error and preserve atomic output. No document path can be reported reliably when
no owning table was found; do not guess one or label every failure a blueprint
reference. Cost is formatting only on failure, with unchanged successful lookups.
Verify exact diagnostic values and unchanged output with a missing-table test.

Result (2026-11-15): all 20 identity tests pass in
`inventory-identity-diagnostic`, including the missing-target primary message,
retained error-context frame and atomic output assertion. Workspace target build
at -j2 passes. The successful lookup path and durable identity policy are unchanged.
This improves the diagnostic only; the standalone acceptance failure remains open.

### Connected workbench refresh acceptance

The owned-server fixture now also drives production BrowserWorkbench initial
Details/grid navigation and nested restoration after real server resync. Widget
move, personal undo and redo preserve the nested container's displayed Details
and restore its inventory; clean shutdown matches the exact expected CAF JSON.
The composed case and both existing CAF tests pass in
`tmp/server-client-verification/connected-workbench-restore/`. The standalone
reference case was rerun and still rejects the child with no durable workspace
identity, consistent with the unresolved source decision above. Do not report
standalone acceptance as passed. Full rendered shell and Windows checks remain
open; this is connected CPU controller evidence without GPU model construction.

### Family 3 Slices 3A–3D completion (2026-11-27)

Implemented and verified on Linux CPU (`cmake --build --preset default -j2`):

- **Slice 3A (Standalone Blueprint Reference Identity)**: Preserve-reference
  standalone inventory/equipment/store positions now serialize, checkpoint, and
  replay cleanly using blueprint reference strings (never inline object copies),
  verified by `ClientInventoryWorkbench.StandaloneReceivedDragPersistsNativeBlueprintInventory`
  and `WorkspaceContainerAuthoring.StandaloneBlueprintContainerPlacementRemovalUndoAndCrashRecovery`.
- **Slice 3B (Creature Equipment Authoring)**: `WorkspaceIntentKind::equipment_actions`
  in `RNWI v1` with `can_equip_item_policy` + `publish_equipment_policy_effects`,
  equip/unequip/swap with exact grid coordinates, personal undo/redo, and durable
  crash recovery.
- **Slice 3C (Inventory & Store Removal)** and **Slice 3D (Resource Drag Placement)**:
  - Native batch `prepare_container_memberships` / `publish_container_memberships`
    in `lib/nw/objects/InventoryPlacements.{hpp,cpp}` covering Creature/Item/Placeable
    inventory grids, Creature equipment slots, and all 5 growable Store categories
    with monotonic `nw::Inventory::version` and `Equips::equip_version + 1`.
  - Extended `RNWI v1` (`remove_container_items`, `place_container_items`) and
    `RNOP v1` (`WorkspaceMembershipOperation` container fields) with zero protocol
    version sprawl. Store removal accepts `WorkspaceCollection::root` and resolves
    the concrete `store_*` category authoritatively on the server without UI name
    matching.
  - Client `object.inventory.remove`, `toolset.store.inventory.remove`, inventory
    remove click, and `.uti.json` resource drag into Creature/Item/Placeable grids,
    Creature equipment slots, and Store drop targets route through `BrowserAuthoring`
    using resource keys only (zero local file I/O).
- **Verification**:
  - `rollnw_workspace_protocol_test`: 100% pass (including `WorkspaceIntents.ContainerRemovalAndPlacementRoundTripAndRejectMalformed`).
  - `rollnw_workspace_targets_test --gtest_filter="*Placement*:*Inventory*:*Equipment*:*Membership*"`: 100% pass.
  - `rollnw_test --gtest_filter="ClientInventoryWorkbench.*"`: 26/26 pass.
  - `rollnw_workspace_transport_test --gtest_filter="WorkspaceContainerAuthoring.*:WorkspaceContainerPeer.*"`: 4/4 pass (CAF grid placement/removal/undo/redo/checkpoint/crash-recovery, Store + Creature equipment placement/removal/undo/crash-recovery, standalone `.utc.json`/`.utm.json` preserve-reference placement/removal/undo/crash-recovery, and two-peer GNS wire admission/forged-peer rejection/revocation).
  - Graphical GPU shell and Windows runtime checks remain open under the Linux desktop-freeze constraint.
