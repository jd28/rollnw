# Server-owned area object insertion

> **Closed 2026-12-16.** Connected placement, duplication, polygon controls, door snapping, two-client publication and restart tests passed. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Tier 2, implementation in progress, 2026-11-19. Parent: [current plan](../server-client-plan.md).
Duplicate request/admission, copy ownership, durable commit and undo/redo are
implemented with coordinator, peer retry and child-server restart tests. Versioned
creation hints now select installed copies through the existing client command.
Headless two-client insertion/undo/redo keeps the scene, camera and subscriptions.
Received NWN door-only/mixed policy, rejection and recovery also pass. Full-shell
graphical validation remains. Blueprint tree dragging now uses received previews
and durable server drops; crash recovery and two-client CPU presentation pass.
Region-outline controls now submit bounded authored points; door ghosts now snap
to compatible free hooks from received data. Graphical acceptance remains open.
This work follows the implemented deletion/combined-terrain lifecycle; it must
reuse that path rather than create another persistence or replication system.

## Problem, data and limit

The original gap was placing or duplicating server-owned objects. The existing
Duplicate command and blueprint tree drag now use the insertion machinery below;
remaining acceptance is recorded at the end of this document. Catalog or
installed-resource selection needs its own admission contract, not arbitrary
server filesystem paths. Standalone blueprint inventory references remain the
separate unresolved decision in [inventory authoring](server-inventory-authoring.md).
Duplicating inline CAF ownership does not require resolving that decision.

Observed inputs and behavior:

- `tools/client/object_edits_spatial.cpp:369` selects one of four 1.5-unit offsets
  for non-door objects against NWN's 10-unit tile extent. Door-only selection uses
  zero offset before snapping; mixed batches preserve a shared ordinary offset.
- Its clone routine serializes instance-profile data, loads a new native object,
  sets the destination pose and translates encounter spawn points. The membership
  builder then claims free compatible door hooks sequentially. Selection order
  therefore affects results and must remain explicit in the request.
- Local membership admission also checks door transforms and placement/navigation.
  These policies cannot simply be skipped by the server or moved into its generic
  protocol. `tools/client/area_navigation.cpp` currently owns the placement adapter.
- `workspace_memberships.cpp` already reconstructs bounded native archives,
  validates destination UUID collisions and selected-profile insertion policy,
  and prepares Area membership publication. `workspace_authoring.cpp` composes
  deletion/restoration, durable history, source checkpoints, retention and views.
- `workspace_graphs.cpp` walks actual ownership collections (nested inventories,
  equipment and stores). Unknown JSON fields are retained by checkpoint sources.
  A generic recursive search for keys named `uuid` would corrupt extension data.
- Existing removal comparisons carry Area/object handles, collection index and
  revision, and a digest of the current source-preserving subtree. Reuse their
  capture semantics to compare duplication sources, without deleting them.

ASSUMPTION: ordinary usage duplicates a small selection within one Area — affects
straight-line batching, not admission limits. No traffic distribution is measured.
Use the existing limits: at most 128 selected roots, 16 affected Areas, 100,000
aggregate owned nodes, depth 64 and the current 4 MiB lifecycle archive budget.
Reject before native publication when any bound fails. A large copied subtree
may exceed the budget even if selection count is one; report the actual count or
bytes and owning resource. Do not silently truncate or partially duplicate it.

## Architecture decision and simplification

One server-owned insertion transaction serves duplication and later placement.
First implement Duplicate end to end. A duplicate request names existing source
handles and exact captured comparisons in UI selection order; clients never send
serialized source objects or mint native handles/UUIDs. The server resolves the
source once and chooses placement using the selected profile. Persist the resolved
copy, not a callback or instruction to rerun profile/random choices on recovery.

Reuse the native instance serializers, typed ownership walker, source-preserving
archives, membership preparation, compact journal, personal history, retention and
combined area views. Do not add a second identity allocator or editor command
interpreter. Do not load client-native authoritative replicas. UUID regeneration
visits only known owned object records; live consumers still use ObjectHandle.

The duplicate transaction creates new identities for every copied owned object,
including nested inventory/equipment descendants. No source UUID may be retained
by a copy. Unknown non-ownership fields, including UUID-looking extension strings,
remain untouched. A collision rejects preparation without changing the source or
published state; fresh identities are chosen before durable acceptance and never
regenerated for retry, undo/redo or recovery.

## Component design and explicit transforms

| Transform | Input/output and bounds | Owner/lifetime and failure |
|---|---|---|
| Source capture | Selected direct members -> existing source comparisons; <=128 roots, <=16 Areas | Current authenticated toolset scopes; no write, allocation of copies or reservation. Missing, nested-only, stale or unauthorized sources reject. |
| Source preparation | Comparisons + accepted checkpoint sources -> owned source DOMs and typed ownership rows | Server owner thread, pinned source roots. Exact subtree/index/revision mismatch rejects the whole batch. No filesystem reread replacing accepted dirty state. |
| Copy preparation | Validated owned sources -> new instance archives and detached native subtrees with fresh per-node UUIDs | RAII-owned until durable publication transfers ownership. Discard destroys all copies and preserves sources. Budget native/VM and archive storage before admission using existing measured retention paths. |
| Profile placement | Destination Area + ordered source/copy batches -> final detached poses/geometry and validation | Selected-profile hook, not wire-specific NWN rules. Preserve current offset, door-hook, encounter-spawn and navigation policy. Missing/unsupported hook rejects explicitly. No visible/native membership changes. |
| Insertion preparation | Resolved copies + final append indices -> membership effects, candidate identity/graph bindings, checkpoint changes and view cuts | Reuse existing prepared membership/history machinery. Reserve all storage before commit. Validate destination scope, collections, geometry and UUID uniqueness. |
| Durable acceptance | Resolved native instance archives + inverse removal + stable result targets -> one compact journal/history commit | Existing WorkspaceStore request identity/idempotency. SQL/capacity failure publishes nothing. A post-commit failure fences the host and recovery completes the accepted transaction. |
| Publication | Accepted prepared state -> Area collections, UUID bindings, root accounting, retention and one insertion delta | No callbacks/replanning after commit. Preserve original subscription and existing scene/camera; clients acquire only new referenced assets before acknowledging installation. |
| Compensation/recovery | Exact history/stable archives -> remove or restore the same copies | Live undo/redo retains the same handles. Restart uses persistent targets and new live handles. Never allocate a second copy because a receipt was lost. |

One destination is genuinely singular per profile placement call because offsets
and door-hook claims are resolved together within that Area. Its sources/copies
remain aligned batches; a multi-Area request partitions by Area without changing
selection order within each partition. No singleton per-object editing path.

Pointers to pinned native roots and JSON nodes are cold preparation borrows only,
not a hot replication layout. Existing typed ownership traversal needs them to
reuse serializers/native storage. Published selection, membership and wire state
remain indexed arrays/handles. No pointers cross a protocol boundary.

## Protocol and UI integration

- Add a semantic duplicate operation to the existing bounded authoring protocol;
  retain prior assignment/removal/compensation byte compatibility. This is an
  object lifecycle operation, not a per-widget scalar-edit protocol.
- Rename the source comparison concept to membership comparison when it is shared
  with duplication. Preserve its existing removal wire representation. Do not use
  a fake removal followed by restoration to implement Duplicate.
- Duplicate capture must verify current source membership. Admission must verify
  both source and destination authorization; an open catalog does not authorize
  every object. Closing/resyncing the Area invalidates unsent gestures and grants.
- The existing command bus/backend route queues capture and submission; normal
  shell commands remain available. Queue one command, not one request per object.
  Keep the current selection while waiting. Apply selection of the resulting copy
  only after its received scene objects are installed; do not force area reopen.
- A bounded live selection hint associates source-order rows with created handles
  in the matching current incarnation. Durable receipts and recovery remain keyed
  by request identity and document/UUID targets. Lost-response replay reports the
  original outcome without repeating creation; it may omit the selection hint.
  The lifetime/UX contract is recorded below under initial insertion history and
  creation results. The bounded wire representation and client routing remain to
  implement.

## Cost and platform

Linux/Windows CPU owner thread, existing Smalls/profile services, SQLite WAL and
GNS queues constrain the slice. Duplication is cold authoring work: parse/copy and
serialize O(total copied source bytes), traverse O(owned nodes), plus existing
profile placement/door/navigation work. Peak staging includes source DOMs, copied
DOMs, detached native graphs and retained history; enforce existing measured byte
budgets instead of assuming source bytes equal runtime memory. Placement may need
cold navigation-resource loading. Measure that latency before calling it fast or
moving it off-thread. No multithreaded ObjectManager or VM work is proposed.

## Implementation map and gates

1. **Complete placement/result contracts before enabling a wire operation.**
   Extract reusable selected-profile placement policy from existing local helpers,
   preserving door and encounter behavior and navigation validation. Specify the
   bounded creation-result receipt and replay behavior above. Record any remaining
   design questions here; do not guess around them in generic server code.
2. **Prepare source-preserving copies and initial insertion.** Extend the existing
   membership/identity/history preparation in `lib/nw/server`; factor shared work
   with restoration where it has identical inputs. Test nested copies, fresh UUIDs,
   source preservation, limits and cleanup on failure. No partial native ownership.
3. **Connect capture/duplicate admission, durability and subscriptions.** Extend
   `workspace_intents`, `transport_gns`, `workspace_authoring` and existing history
   result codecs. Prove retry, lost reply, revocation, profile rejection, SQL failure,
   undo/redo and startup replay with actual host tests and two independent clients.
4. **Enable the existing Duplicate control.** Wire the current backend/command and
   selection lease to the server path. Test real command -> capture -> commit ->
   installed insertion -> selection, without local mutation or area reopening.
   Keep unsupported placement routes blocked until their own gate is complete.
5. **Extend to blueprint placement.** Server resolves catalog/installed assets with
   existing precedence and loaders, then uses the same copy/insertion transaction.
   Define bounded region/spawn input from the existing placement UI and test all
   current object families. No source project copying or new editor UI.

Acceptance must include ordinary and door-only duplication, mixed selections,
nested inventory/equipment, encounter spawn translation, region geometry,
unknown fields, no-space/hook failures, stale capture, changed source during wait,
multiple clients, exact personal undo/redo, crash and clean-restart persistence,
partial asset failure and history expiry releasing detached copies. The full
shell graphical checks and Windows runtime acceptance remain explicit gates.
Neither helper tests nor handshake success enable the control on their own.

## First implementation increment: shared offset policy

Tier 1 within this design. Move the existing duplicate offset/door-type selection
from the client anonymous namespace into `profiles/nwn1/area_duplication.*` and
make the current local command call it. Input is one live Area plus an ordered
batch of selected live handles; output is one common offset and aligned door-hook
types. This common offset is genuinely a batch result, not a singleton operation.
The caller validates membership and caps batch size; the helper does not allocate
objects, load blueprints, snap doors, or publish edits. Invalid Area dimensions,
unavailable hook policy, nonfinite source positions or no fitting candidate reject
with the existing diagnostics. Preserve the current output/failure behavior.

Reuse `area_door_hook_type` and native spatial columns. Cost remains one hook-type
vector and at most four scans over selected objects on the CPU owner thread;
random component lookups are existing cold preparation, not a new replication
access path. No speedup is claimed. The simplification removes the client-only
copy of a policy the server must also invoke. Build at -j2 and run existing
native duplicate/door membership regressions to prove behavior preservation.
This does not enable server Duplicate or complete its insertion/result contracts.

Implementation evidence: `plan_area_duplicate_offsets` now lives in
`lib/nw/profiles/nwn1/area_duplication.*`; the current local Duplicate command calls
it. The extracted body matches the prior implementation ignoring whitespace and
its renamed function. CMake's explicit native source list includes the new unit.
Client, server and rollnw_test build successfully at -j2. `duplicate-policy`
passes 17 object-edit/placement/membership regressions and 50 terrain/door tests
(67 total). No GUI/GPU or installation. Server duplication remains disabled:
this shares the first real profile policy, not admission, copying or persistence.

## Batch pose planning before native copy allocation

Tier 1 continuation. Replace the public offset-only seam with one profile batch
plan containing the existing common offset and aligned position/orientation rows.
Inputs are the same validated ordered direct members and stable live Area. First
choose the existing offset, then reserve free hooks in one temporary hook snapshot
in source order. Return owned rows only after every source fits; failure leaves a
previous plan and every native pose/membership unchanged. Claim temporary hooks
with source handles as occupied markers (never self-exclude them).

The local clone loop consumes these rows and translates encounter spawns with the
unchanged common offset. It no longer embeds door policy or creates a partial
native batch before discovering a later hook failure. This preflight is reusable
by the server's detached-copy preparation without client UI dependencies. Cost:
one additional flat 24-byte pose row per selection plus the existing hook snapshot;
no throughput/latency improvement is claimed. Verify two doors reserve different
hooks, exhaustion preserves prior output, source poses/membership never change,
and current local duplicate/undo/redo/placement tests remain green. No protocol,
UUID, source-file or persistence behavior changes in this increment.

Verified: `duplicate-poses` passes 18 object-edit/placement/membership tests and
50 terrain/door tests (68 total). The new direct profile test checks two sources
reserve different hooks in order, a later no-free-hook failure preserves the
previous complete plan, empty selection rejects, and native source poses and
membership remain unchanged. Existing generic-door duplicate, changed-hook redo,
all-kind deletion/restoration and blueprint placement regressions pass. Client,
server and main tests build at -j2. No GUI/GPU launch or installation.

The public profile seam is now `plan_area_duplicate_placements`, superseding the
offset-only helper above (which is private). It outputs the common offset and
flat final poses; the client uses that plan when creating copies and retains the
existing encounter spawn translation. Planning failures now happen before native
copy allocation. Server profile-hook wiring, copy identities, durable insertion
and creation-result selection remain pending; Duplicate stays gated remotely.

## Copy archive identity transform

Tier 1 continuation. Reuse `workspace_graphs.cpp`'s typed instance ownership walk
for both reading existing UUIDs and copying validated archives. Inputs are <=128
already byte/depth-bounded native instance DOMs and their placed-object types;
outputs are aligned owned DOMs with every owned object UUID regenerated. The
caller retains the lifecycle archive byte budget before parsing/copying. Enforce
100,000 aggregate owned nodes and ownership depth 64 in the shared walk, reject
nil/malformed/repeated identities within a root and reference-only children.
Repeated source roots may be copied independently; all generated identities must
be unique across the output batch and distinct from every input identity.

Copy each DOM once, walk only schema-defined ownership edges once, and leave
unknown fields untouched. Publish outputs only after all roots and collision
checks succeed. Use the existing UUID generator convention; random/copy failures
leave all inputs and outputs unchanged. No native allocations, file writes,
placement or protocol changes. This is a preparation primitive, not admission.
Cost is O(source bytes + nodes log nodes) for DOM copies and sorted UUID checks,
with contiguous walk/UUID scratch. Cold JSON-node pointers are needed to update
owned DOM locations; they never survive the call. No performance claim. Verify
nested copies, repeated-source disjointness, extension preservation, bad later
roots, reference rejection and batch bounds; run existing graph/membership
regressions because identity reading shares the traversal.

Implemented `copy_workspace_instance_archives` with the existing typed ownership
walker now shared by identity reads. Native JSON copies receive new UUIDs only at
owned object records. Generated IDs are checked for batch uniqueness and against
all input IDs before output publication. The helper allocates no native objects
and grants no permissions; admission must still enforce source/output byte limits
and destination collision checks.

Evidence: `instance-copies` passes 31 graph/copy/archive/reconstruction/restoration
checks plus two membership-codec checks (33 total), no failures or skips. The
optional external-corpus graph test was excluded; no new corpus claim is made.
The targets test build passes at -j2. Focused tests verify nested inventory copies,
independent repeated-source copies, exact preservation of unknown fields and
source JSON, malformed/nil/duplicate identities, reference/legacy rejection,
atomic failure on a later root, count/shape/type bounds and empty batches.
No GUI/GPU, file mutation by the transform, or performance claim. Server Duplicate
still needs admission/native copy publication and the pending result contract.

### Selected-profile duplicate preparation (Tier 2 continuation)

Patterns: `Runtime::profile_validate_area_insertions` and `terrain_native.cpp`
provide bounded arrays and typed Validation outcomes; the existing NWN placement
planner already reserves distinct door hooks without changing sources.

Decision: `prepare_area_duplicates(area, sources, copies)` is a trusted selected-
profile preparation hook, not a wire command or grant. Input is 1..128 ordered,
unique source/copy pairs of matching placed-object types. Sources belong to the
Area; copies are detached, caller-owned reconstructed instances. Empty batches
are a no-op. Runtime rejects stale/aliased/mismatched/attached inputs before policy.
The caller still proves direct membership, ownership, source comparisons and
scope before invoking policy. Copies must be discarded on any failure; the hook
may have modified them. No source, membership, receipt or subscriber publication.

Implementation: add optional signature/bootstrap binding and bounded Runtime
bridge; extend existing NWN terrain-native placement policy to apply planned poses
and encounter spawn translations to copies, retaining their detached state.
Use existing Validation outcomes and GC rooted arrays; no new protocol structs.
Native lookups are cold owner-thread generation-checked borrows, necessary to
operate on existing engine objects; no pointer escapes the call. Work scales with
selection plus copied encounter spawn count and existing door hook planning.
This runs on the server CPU; no measured latency claim. Simplification removes
client-owned encounter translation from the eventual server path and reuses the
planner instead of introducing separate server placement rules.

Done for this increment: selected/missing/invalid hook tests, malformed batch
rejection before policy, actual NWN pose/spawn preparation with source preservation.
Later admission must serialize the prepared differences into preserved archives,
commit durably, attach and publish. This hook alone does not enable Duplicate.

Implemented and verified: the Runtime now binds the optional, signature-checked
`prepare_area_duplicates` profile hook and supplies ordered source/copy arrays.
Runtime rejects malformed counts, repeated/aliased/stale/incompatible roots and
attached copies before policy. Missing policy fails closed; empty valid batches
are no-ops. The NWN native bridge reuses the existing placement planner, applies
final poses and translates encounter spawn points while keeping copies detached.
Sources, Area membership and published views are not changed. Invoke once on fresh
source copies; a retry of preparation must recreate copies, not translate an
already prepared encounter again. Durable request retries must replay receipts.

`duplicate-profile-final` passes the 15 profile/bootstrap checks, 3 native duplicate
checks and 18 existing structural-edit regressions (the suites overlap). Tests
include alternate-profile rejection, missing/bad-signature hooks, malformed and
oversized batches, aliasing, stale handles, type mismatch, attached copies,
encounter pose/spawn translation with source preservation, distinct door slots and
insufficient-slot rejection without modifying prepared door poses. The two-worker
build passed. The first run exposed missing spatial components in blank test
copies; fixtures now initialize detached spatial state as reconstructed instances
would. Production validation was not relaxed. No GUI/GPU or performance result is
claimed. Generic server admission does not yet call the new hook; initial
insertion, source-preserving archive overlay and result selection remain open.

### Detached duplicate batch preparation

Reuse `capture_workspace_area_members` for exact accepted source comparisons,
`copy_workspace_instance_archives` for UUID regeneration, bounded membership
archive decoding/reconstruction for native ownership, and the selected-profile
hook for placement. One active Area is the current UI scope; 1..128 ordered source
roots are the batch. The source capture must still match byte-for-byte. This
preparation does not grant permission: its admission caller must supply validated
source/destination scopes before calling it and keep the owner thread exclusive.

Create `workspace_duplicates.hpp/.cpp`: a move-only prepared batch owns detached
roots, an insertion-only RNOP record, and source-order selection handles. Input is
accepted captured source archives; output insertion rows append to existing typed
collections and are sorted as required by RNOP. Source order survives separately
for profile placement and subsequent selection. Destruction rolls back all copies;
explicit release is only for the coordinator after ownership transfer. The object
manager must outlive the token. Failure preserves prior output and area contents.

After placement, update root location position/orientation and existing spawn-point
values in the preserved archive, retaining unknown fields, nested source data and
spawn-row extensions. The hook's contract for this slice is placement, not arbitrary
field/topology edits. Re-encode under the aggregate 4 MiB RNOP limit before output.
Selected-profile insertion policy and destination UUID collisions are still checked
by existing restoration preparation during admission, alongside native/VM retention
budgets. No durable receipt, attachment or publication happens in this step.

Cost: cold CPU JSON parse/copy/encode proportional to acquired subtree bytes;
existing reconstruction allocates each owned native object once (<=100000 nodes),
with at most 128 root/selection handles. Existing 256 JSON / 64 ownership depth
limits and bounded record encoding apply. No new filesystem reads, network messages
or renderer work. Simplification reuses the real insertion record and reconstruction
instead of inventing a parallel clone loader. Tests must prove unknown-data retention,
fresh descendant identities, source-order mapping, rollback and stale-source denial.

Implemented `PreparedWorkspaceDuplicates` and `prepare_workspace_area_duplicates`.
The preparation rechecks accepted source captures, produces insertion-only RNOP
rows with append indices, regenerates every owned UUID, reconstructs detached
roots, runs selected-profile placement in selection order, and preserves unknown
archive fields while recording resulting root poses/spawn values. Persistence
rows and native roots use the same sorted order; a separate small handle column
retains source order. The move-only token destroys copies on discard and releases
them only through an explicit ownership handoff. No acceptance or attachment is
performed by the transform itself.

Verification: `duplicate-preparation-final` passes five preparation/reconstruction/
restoration checks, 31 instance graph/archive checks and two membership codec
checks (overlapping suites). `duplicate-preparation-array` reruns the five checks
after replacing JSON iterator array access with a checked array reference; the
final incremental build reports no warnings. Builds used -j2. Tests verify fresh
nested UUIDs, exact unknown-data preservation, encounter spawn-row extensions,
source-order selection despite sorted records, detached ownership, successful
existing insertion validation/transfer, failure rollback, prior-output preservation,
and empty/repeated/oversized/stale input rejection. Existing source/tag/native
object counts return to baseline on discard. No graphical or performance claim.

Remaining: this preparation is not wired to live admission. The coordinator still
must validate current grants, account native/VM retention, resolve destination UUID
collisions, prepare source/history/view replacements, commit once, then transfer
ownership and publish. Durable retry/creation-result selection and UI routing remain
open. Trusted profile duplicate preparation is restricted to root placement/spawn
values for this slice; arbitrary schema/topology edits are outside this hook contract.

### Initial insertion history and creation-result contract

The next integration reuses membership history with an initial homogeneous
insertion batch (`before_attached=false`), not a fabricated removal/undo. Existing
native preparation already chooses attachment from this flag, and the durable
history adapter resolves only the Area binding plus the new root's UUID, so it
need not publish a copy's workspace identity early. Remove the initial-removal-only
restriction, retaining uniform direction, sorted unique rows, collection revision
checks, 128-member/16-Area/4 MiB limits and external ownership of detached roots.
Test insert/undo/redo with identical live handles and exact archive retention,
failed preparation/publication without mutation, and durable RNOP/RNHS/RNHI output.
This is a bounded extension of the existing Tier 2 lifecycle transform: same
linear preparation and native collection capacity reservation, no new history
layout or persistent state. Admission still owns grants, profile validation and
retention, and must complete those before committing.

Creation selection is a **live presentation hint**, separate from the durable
outcome. The accepted operation already persists document paths/UUIDs and final
archives. The durable receipt remains keyed by store token/stream/sequence; no
ObjectHandle is persisted as a recovery identity and no extra SQLite result table
is needed. A newly published duplicate reply may include <=128 source-order live
handles plus world/catalog generation. The client selects only after those handles
are installed in the same current Area subscription and only if its pending
selection intent is still current. It does not reopen the Area.

Receipt-only replay/query, restart, expired live history or revoked view authority
may omit the presentation hint. The client then keeps its existing selection and
uses the durable outcome to complete the request. This is an explicit UX tradeoff:
a lost first reply can lose automatic selection, never the edit or its idempotency.
Never rerun allocation/placement to recover a hint. Hints cannot grant reads or
writes; validate attached membership and current recipient scope before sending.
The normal successful first reply must preserve original selection order. Test
lost reply/retry creates one set of copies, stale hint cannot reselect, and view
installation/receipt ordering both lead to at most one selection transition.

Initial insertion history is implemented. `prepare_object_history_memberships`
now accepts either homogeneous initial direction, retaining all existing row,
archive, revision and native membership checks. No history/wire format changed.
The durable adapter already resolves an insertion from its Area identity and the
detached root UUID, so new child bindings need not be published before acceptance.

`initial-insertion-history` passes all 42 ObjectHistory cases, 15 WorkspaceHistory
cases and five duplicate preparation/reconstruction cases (62 checks). New tests
prove initial insert/undo/redo uses identical live handles, invalid append indices
preserve a valid prior preparation, stale publication changes neither collection
nor history, exact archives survive inverse transitions, and RNOP/RNHS v8 output
can be encoded with only the Area's identity bound. Builds used -j2; no graphical
or performance claim. This remains internal until the coordinator validates and
retains the created roots, commits, and publishes all associated state together.

### Duplicate request encoding

RNWI v10 adds lifecycle kind `duplicate_members` (3), followed by the existing
store/stream/sequence/world/generation header, 1..128 ordered membership comparison
rows and normal history discards. Comparison layout is unchanged: Area handle,
source handle, collection revision, source index and canonical subtree digest.
Rows belong to one Area and have unique source handles; source order is meaningful.
No authored values, tile edits, arbitrary archives or compensation may accompany
this operation. Existing capture messages remain byte-compatible and sorted;
the client reorders captured comparisons into its selection order before submission.

Rename the comparison type to `WorkspaceMemberComparison` and the intent column
to `members`; retain existing removal capture APIs/message field names for now.
This reuses one column for lifecycle operations rather than adding a second vector.
Old RNWI v1..v9 encodings and request digests must remain unchanged. Unknown/mismatched
kind/version, bad hashes/handles, repeated roots, multiple Areas and oversized
batches reject atomically. Same <=64 KiB transport cap, <=128 comparisons (~12 KiB).
Duplicate validation may sort a bounded temporary comparison batch to reuse existing
validation; original order is never changed. No per-frame work or performance claim.
Do not enable client routing before coordinator/retention/publication tests pass.

RNWI v10 duplicate request encoding/decoding is implemented. Comparison rows now
use `WorkspaceMemberComparison`; `WorkspaceIntent::members` is shared by removal
and duplicate lifecycle kinds. Existing capture query/reply columns and host grants
retain their removal names and byte layouts for compatibility. Duplicate preserves
source order while validating a sorted temporary copy; the request digest includes
that order and every comparison. Initial client/UI routing is not enabled, and
`WorkspaceAuthoring::State::accept` explicitly returns an unconsumed diagnostic for
Duplicate until its coordinated commit path is wired. Receipt lookup still precedes
this gate, so accepted outcomes remain replayable when admission later changes.

Verification: `duplicate-intent` passes all 60 protocol/history adapter checks;
`duplicate-intent-client` passes 55 client-authoring cases; `duplicate-intent-host`
passes 40 host-authoring and 18 peer-authoring cases (173 checks total). New cases
cover 128 reverse-ordered sources, order-sensitive identity, v10/kind-3 roundtrip,
atomic rejection of mismatched versions/kinds, duplicate roots, multiple Areas,
invalid revisions/digests/types and mixed assignments/compensation. Existing removal,
capture, combined tile, history and client routes pass. The initial client suite
run aborted because `rollnw_browser_test` had not been relinked with the new native
profile hook; rebuilding that target resolved the bootstrap mismatch. All builds
used -j2. No GUI/GPU launch or new performance claim.

Next coordinator integration must remove the explicit gate only after grants,
source comparison, copy retention charges, insertion policy, candidate bindings,
checkpoint/history/view preparations, durable acceptance and ownership transfer
are connected and tested. The wire work alone does not complete live Duplicate.

### Live coordinator integration

Extend the existing `accept_memberships` transaction, not a parallel editor path.
For Duplicate, authorize every source/Area with current membership grants, capture
sorted sources, compare against the ordered request, then restore selection order
for detached-copy preparation. New copies become initial insertion effects; both
new insertion and retained restoration share destination validation, UUID binding,
checkpoint/history staging and inserted-view preparation. Copies stay privately
owned through SQL acceptance. After a committed result, transfer ownership before
native publication; any later failure fences the whole host for recovery.

Extract the existing removal subtree accounting into one batch measurement used
by removal and insertion. Inputs: <=128 live roots, archive-capacity charges and
post-commit attachment flags. Outputs: sorted root charges plus sorted unique owned
handles, <=100000 objects and <=512 MiB root storage. Include native fixed layout,
owned native buffers, propset/VM buffers and archive capacities; shared pools and
allocator overhead remain excluded as before. Measurement borrows owner-thread
objects synchronously; no pointers escape. History/table budgets are checked by
the existing retention planner before commit. Linear graph/storage walks dominate;
no claimed latency improvement, and no new per-frame work.

The newly published result may carry source-order live handles internally; receipt
replays return no selection hint and allocate nothing. Network hint delivery remains
separate. Tests must cover actual coordinator commit/undo/redo/checkpoint, retries,
revoked grants/stale source, selected-profile denial, SQL failure rollback, retained
copy lifetime and later history conflict. Keep wire/UI routing gated until these
checks pass; an unconsumed capacity/internal failure must not become a rejection.

Live coordinator integration is implemented and the temporary Duplicate admission
gate is removed. The same membership transaction now authorizes/captures sources,
prepares copies and initial insertion history, validates destination insertions and
UUID bindings, stages source/view/retention replacements, commits once, and only
then transfers native ownership and publishes. Newly committed calls return a
source-order `created` handle column internally; durable receipt retries return an
empty hint and allocate no objects. Transport hint encoding and UI routing are not
yet implemented. Removal and insertion share `measure_workspace_subtrees`.

`duplicate-coordinator-fixed` passes 43 host-authoring, 18 peer-authoring and 67
checkpoint cases (128 checks). New coverage proves Duplicate commit, exact retry,
source preservation, same-handle undo/redo with incremental inserted/removed cuts,
full checkpoint JSON, retained-copy destruction on orderly close after undo,
revoked grants/stale comparisons, both preparation and insertion profile denial,
and SQL-failure copy/tag/history cleanup. SQL failure deliberately fences the host;
retry requires reopen/recovery, so the test was corrected instead of weakening
storage fencing. Subtree measurement checks nested counts, sorted descendants,
archive-byte caps, overlapping ownership, stale handles and atomic outputs.
Builds used -j2. No GUI/GPU or measured performance claim. A real peer Duplicate
exchange, crash/restart recovery of newly inserted copies, selection-hint delivery
and the existing Duplicate control remain acceptance work.

### Peer retry and live crash recovery acceptance

Reuse the real GNS peer fixture and existing child-server/browser recovery fixture;
no new transport or persistence machinery. Inputs are a captured single-member
Duplicate batch, a second unauthorized peer, an intentionally discarded application
reply, and three consecutive server boots over one temporary CAF workspace. The
tests own their temporary files and child processes. They exercise exact retries,
grant revocation and clean/unclean shutdown outside any renderer. Cost is bounded
CPU/network test work on Linux; no runtime hot-path change or performance claim.

`duplicate-peer` passes all 19 peer-authoring cases. The new case rejects another
peer's ungranted request, discards the first committed reply, revokes source grants,
and retries the identical request. The receipt reports commit 1, with exactly one
new native object and no file checkpoint. Source field grants survive insertion.
Renewing the copy's grant permits undo/redo and exact retries while retaining the
same copied ObjectHandle and leaving the original attached.

`duplicate-restart` passes all 12 terrain/typed startup cases. The new browser test
captures and submits Duplicate to an actual child server with an alternate-profile
no-op placement policy, observes durable acceptance, then SIGKILLs it before the
CAF file changes. The next boot replays exactly one inserted copy with a fresh
valid UUID, preserving the original object and unknown source fields. A second
clean restart preserves the same UUID and complete JSON. Each boot opens the
normal area subscription and checks the visible object count. Module bytes stay
unchanged. Builds used -j2; no GUI/GPU was launched. These checks do not yet prove
two clients' simultaneous incremental insertion presentation or UI selection.

Next: carry the ephemeral source-order creation hint over the outcome protocol,
consume it only after the corresponding current Area insertion is installed, and
route the existing Duplicate control. Include Duplicate in the client's existing
redo-discard handling (`submit_browser_intent` currently includes only assignment
and removal intents). Verify two-client incremental updates without reopening.

### Versioned creation hints and spatial attachment correction

Implemented outcome v2 only when a newly committed operation supplies a live
creation hint; ordinary outcomes and receipt-only replay/query keep their exact
v1 shape. The hint contains a nonzero world, catalog generation in 1..INT64_MAX,
valid Area handle and 1..128 unique live handles in original selection order.
It is owned by the reply/browser outcome, has no SQLite representation and grants
no access. Unknown versions, missing/extra fields, invalid handles/epochs, duplicate
handles, oversized lists and hints on uncommitted outcomes reject. The existing
batch codec retains its per-row failure behavior (failed output row is cleared).
Cost: bounded cold encoding/validation, at most 128 handle entries and one owned
vector per hinted reply. No per-frame work or measured performance claim.

The transport checks the installed Area/source scope before synchronous commit,
then checks every returned handle is live and spatially attached to that Area
before sending. No event loop or peer grant mutation intervenes. Scope must be
captured before publication advances the Area cut; that old installed cut cannot
authorize another edit until the client installs the new view. Receipt retries
do not recreate hints or objects. Browser submission now includes Duplicate in
the existing redo-discard branch, applied only on confirmed commitment.

The child-server assertion exposed a missing native membership invariant:
`publish_area_memberships` changed collection ownership but left copied roots'
existing spatial components detached. It now sets existing spatial area IDs on
insert and clears them on removal, including undo/redo. Components remain optional;
publication never allocates a missing component. Coordinator tests verify initial
attachment, undo detachment and same-handle redo attachment. This is shared native
membership behavior, with no profile policy or renderer special case.

Verification: `duplicate-hint-membership` passes 18 workspace protocol, 55 client
authoring, 43 server authoring, 19 peer authoring, 12 startup/recovery, 67 checkpoint
and 42 native history cases (256 total). The live child-server test confirms hint
world/catalog generation/Area/new handle, followed by kill-before-checkpoint and
two restarts. Protocol tests cover 128 reverse-ordered handles, strict malformed
rejection, document dispatch and unchanged hintless v1. Initial tests caught a
signed JSON version tag (corrected to the protocol's unsigned type) and the spatial
attachment defect above. All builds used -j2; no GUI/GPU was launched.

Remaining: consume hints only after the matching insertion is installed and the
selection intent remains current; enable the existing Duplicate control, verify
stale-hint suppression and both receipt/update orderings, then prove independent
clients receive the insertion without reopening the Area.

### Existing Duplicate command and installed-copy selection

The server command/alias now routes through the same selection-bound member-edit
adapter as Delete. `BrowserMemberEdit` replaces the deletion-specific state and
shares all existing busy/cancel/disconnect guards. It captures 1..128 sorted unique
targets, verifies every returned target, and restores original selection order for
Duplicate before submission. The existing command selects one placed object;
batch protocol support does not introduce a new multiselect UI. Server workspaces
never fall back to local cloning. Local command behavior is retained.

One cold `BrowserCreationSelection` retains the original selection lease and
exact store/stream/sequence/digest. While submitting it matches the pending key;
after confirmation it matches the stored outcome key (receipt processing clears
the pending key). It drops on session/world/catalog/service/scene/subscription/tab
changes, changed active object, disconnect, rejection, replacement request or
hintless receipt. It waits until every hinted handle exists in the installed live
Area, then consumes once and returns the primary selection through the existing
selection/inspection path. Both update-before-reply and reply-before-update are
supported; no native client object allocation or Area reopening is involved.
This is a genuine singleton active selection intent; its member input remains a
bounded batch. Cost is one retained cold lease/key plus bounded membership lookup
while waiting. No measured frame-time improvement is claimed.

Verification: `duplicate-client` passes 56 client-authoring cases, two focused
creation-selection cases and the owned-server command/alias routing case.
`duplicate-client-confirmed` passes all 20 peer cases and 66 Area-presentation
cases. Across these runs 143 distinct cases pass. The extended two-peer fixture
drives Duplicate capture/commit/undo/redo on real transport, installs incremental
updates for both subscribers, and selects the copied handle only for the initiating
client after installation. It asserts unchanged subscriptions, scene pointer,
scene generation and camera; the original remains present and neither peer
downloads the authored CAF. The initial integration failure exposed the cleared
pending-key lifecycle; tests now model actual receipt processing and the helper
uses the confirmed outcome identity afterward.

`rollnw-client`, browser test, CPU scene test and main test targets build at -j2.
The command ledger still covers all 129 registrations, and diff checks pass.
No GUI/GPU launch or Windows runtime verification. Remaining acceptance includes
received NWN door-only/mixed placement and ordinary graphical use of the command;
the synthetic-policy two-peer check is not a substitute for those cases.

### Received NWN door and mixed duplication

`duplicate-nwn-host` passes both new actual-child-server cases under the `nwn1`
profile. They reuse the existing startup fixture with a native JSON CAF, a tiny
module SET declaring two compatible hooks, and a legacy test door converted to
native JSON before startup. The server reads only the modern authored source.
The door-only case duplicates into the free hook. The mixed case requests a
waypoint before a door, preserving that source order in creation hints despite
the sorted capture and membership representation. Received positions/orientations
match the existing NWN placement planner; original poses remain unchanged.

Each case commits, undoes and redoes via received incremental membership updates
on the same subscription. With both hooks occupied, another duplication is
rejected as one batch, with no extra members. SIGKILL before checkpoint leaves
the original file untouched; restart restores the two-door result (and two
waypoints for the mixed case), new UUIDs, original source rows and unknown door
extension data. Module bytes remain unchanged. Neither client acquires the CAF.
The two cases finish successfully with -j2 build and no GUI/GPU launch. This adds
real-profile placement evidence to the existing synthetic-policy two-client tests;
full-shell graphical interaction remains unverified.

Next implementation boundary is existing-blueprint placement into a CAF. Reuse
the same initial insertion/history/checkpoint/view path; specify source identity,
client placement input, selected-profile resolution and admission before adding
the request. Keep the standalone inventory-reference decision separate.

## Blueprint placement: observed boundary and implementation gates

Tier 2 continuation of insertion, not another editing subsystem. Frame: restore
the existing resource drag/ghost/drop interaction for server Areas while keeping
all authored object allocation and placement policy on the server. Plan B is a
visible unsupported/denied placement result, never local mutation or silent
fallback to a different resource. No new editor surface is needed.

### Source and UI facts

- `area_object_editor_runtime.cpp:422` arms one resource and retains the current
  selection/tab. After the drag threshold and a surface hit, the current local
  path calls `load_area_object_blueprints` and appends native-object preview
  scenes. Drop passes those client-native handles to `ToolsetBackend::place_area_objects`.
  Cancel destroys them. That ownership path must not run in a server workspace.
- `object_edits_spatial.cpp:947` accepts a batch of Resource keys, position,
  orientation, positive scale, local polygon points and encounter spawn points.
  It supports the nine placed object types. Region roots require at least three
  points; nonregions reject geometry and nonencounters reject spawn points.
  Current NWN extent, region normalization and door/navigation policy belong in
  the selected profile, not the generic network codec.
- Local materialization calls `ObjectManager::load<T>(resref)`, so placement uses
  the resource registry winner. Preserve existing override/HAK/module precedence;
  an exact project catalog row is not necessarily that winner. A source capture
  must report the resolved server template, and its ghost must depict that same
  template. Do not silently switch placement to exact-file semantics merely
  because the browser already has catalog IDs.
- Existing `read_catalog_blueprints` and `read_resource_blueprints` already own
  frozen bytes, parsed images, dependency edges and layout counts. They acquire
  <=4 roots per batch, preflight <=16 MiB roots/64 MiB closure and <=100000 owned
  objects with depth 64. Installed HAK/base GFF reads remain allowed; authored
  module/development inputs must be native JSON. Reuse this acquisition and the
  existing preview owner; do not implement another recursive blueprint loader.
- The authoring coordinator retains accepted source DOM overlays before CAF
  checkpointing. Placement must include accepted edits to a winning resident
  blueprint; rereading its old file would create a stale copy. Standalone source
  graphs deliberately retain only the authored root for checkpoint overlays;
  inventory references are materialized dependencies, not inline owned source
  rows. Placement creates independent instance ownership without changing how
  those references are stored in the blueprint itself.

ASSUMPTION: the ordinary UI places one resource per gesture; repeated placements
of the same template are common enough to support batch rows, but no frequency
or latency distribution has been measured. The request uses the existing 128-root,
100000-node, depth-64 and 4 MiB resolved-operation ceilings; oversized graphs reject
before publication. Geometry/spawn columns must also obey the existing per-kind
limits and total encoded-byte bound. Reject nonfinite transforms and nonpositive
scale before invoking profile code.

### Chosen data flow and ownership

| Step | Data and responsibility | Lifetime/error behavior |
|---|---|---|
| Resolve source | Advertised resource selection -> server registry winner, native/template view and exact capture comparison | Authenticated read scope; bind world/catalog/resource/profile generations. No peer filesystem paths or authored bytes. Missing/unsupported input rejects. |
| Preview | Server-projected visuals + installed local assets + proposed transform/region -> existing client ghost | Client owns presentation only. No authoritative ObjectManager object. Cancel releases ghost and keeps the original selection. |
| Submit | Destination Area, captured source identity/comparison, ordered placement rows and bounded geometry -> versioned intent | Existing stream/sequence/digest/idempotency. Explicit destination editing scope and current source read scope; stale source rejects instead of substituting a new winner. |
| Materialize | Current accepted template/dependency graphs -> private detached instance roots with fresh UUIDs | Server owner interval, measured subtree charges, RAII rollback. Repeated source rows create independent graphs. Do not mutate the template or persist references to its live handles. |
| Resolve policy | Destination + proposed transforms/regions + private roots -> final instance state | Selected-profile hook owns bounds, hook snapping/claims, region/spawn normalization and navigation. Missing hook fails closed. No rendering or network wait inside policy. |
| Commit/publish | Final instance archives -> existing insertion/history/checkpoint/view transaction | Same precommit reservations, SQL fencing, receipt retry, stable inverse and creation hint as Duplicate. Recovery uses stored resolved archives; never reloads/replans a blueprint. |

Dominant cost is template/dependency materialization and instance serialization on
the server's CPU owner thread; it scales with the expanded owned graph, not just
root count. Client work scales with projected visuals and missing assets. The
existing budgets bound memory/disk/network use; no submillisecond or frame-time
claim is made. Benchmark only after the end-to-end path exists on representative
small and nested templates. Native pointers remain synchronous pinned borrows;
network/view/receipt state uses IDs and flat ordered rows.

Simplification: retain one member-insertion transaction and creation-hint path;
reuse frozen blueprint acquisition and received preview assets; avoid client-native
replicas, new identity allocation, another database format and whole-area reloads.
Do not copy the existing local preview ownership code into the connected path.

### Next implementation order and evidence gates

1. Resolve the source-view binding using the existing resource-winner preview
   owner, and prove accepted dirty blueprint fields are used without rereading
   stale files. Inspect source-to-instance serialization with nested reference
   fixtures before adding wire fields. Record which source extension data is
   represented in the resulting instance; do not silently lose unsupported data.
2. Complete the typed source-comparison and placement-row contract, selected-profile
   preparation hook, detached preparation and generic insertion integration.
   Tests must prove repeated sources, rollback, UUID freshness, lost replies,
   stale winners/epochs and occupied-door rejection before enabling submission.
3. Route the existing drag to received ghost visuals and the new intent. Preserve
   threshold, cancel, tab changes and region drawing. Select only after matching
   insertion installation using the existing creation-selection helper.
4. Verify actual command/gesture -> two independent clients -> undo/redo -> crash
   recovery for representative placed kinds, nested templates and regions. Compare
   supported instance fields/poses with the existing local-loading fixtures.
   Graphical acceptance remains separate from CPU/NullRenderInterface evidence.

The source-binding/serialization checks in step 1 are still open. This records the
observed constraints and selected lifecycle, not a claim that placement wire or UI
implementation is complete. Any conflict with source fidelity or precedence must
be resolved here before the request is introduced.

### Placement source-to-instance evidence — 2026-11-18

`CatalogBlueprintLoading.BlueprintInstanceSerializationEmbedsIndependentNestedReferences`
now exercises a native item blueprint with two references to the same bag, each
containing one referenced leaf. It acquires the registry winner, removes the
source files, loads the frozen graph and serializes an instance. Both bags and
both leaves are embedded objects, not resource strings. Reloading that instance
creates five independent native handles, shares none with the five template
handles, round-trips the native snapshot and performs no additional resource
reads. This supports reuse of the existing loader/instance serializer for the
native portion of placement; it does not prove source fidelity or accepted-edit
capture.

The same test establishes a concrete fidelity gap: extra members under `object`
at the root, bag and leaf are accepted by native loading but absent from instance
serialization. Unknown top-level sections are rejected by the native format,
so they are not valid extension fixtures. Placement must preserve accepted source
members at every expanded ownership node, using the acquired dependency-source
mapping and current accepted overlays. A direct native serialize/load clone is
insufficient. Existing Duplicate source-preservation requirements remain intact.

Verification: `rollnw_workspace_targets_test` rebuilt with `-j2`; all **31**
`CatalogBlueprintReading.*`/`CatalogBlueprintLoading.*` tests passed. Evidence is
under `tmp/server-client-verification/blueprint-instance-confirmed`. No GUI/GPU
execution. The accepted dirty-blueprint source capture, fresh instance identities,
placement wire and connected drag/drop are still open; this test adds no claim
that those paths are implemented.

### Accepted blueprint source capture — 2026-11-18

Tier 1 prerequisite within the placement design. Problem: the resource registry
still exposes the previous file after a blueprint edit is accepted but before its
checkpoint drains. Placement must use the accepted source, including unknown
fields. Reuse `WorkspaceCheckpointSources`, which already owns that exact DOM;
do not reload the file or reconstruct it from native fields. The implementation is
`capture_workspace_blueprint_sources` in `workspace_checkpoints.hpp/.cpp`.

Contract: up to four distinct live standalone blueprint root handles, pinned on
the kernel owner thread, produce an aligned vector of owned `{object,path,bytes}`
archives. Bytes are native JSON with accepted overlays; inventory/equipment
references stay references. The aggregate encoding is bounded to the existing
4 MiB operation limit before serialization. Stale source epochs/handles, unknown
roots, Area/Module/member targets, duplicate roots and limits reject atomically.
An empty batch clears output. This is an internal source read, not an edit grant
or a client-provided path API.

The common case is one resident blueprint. Lookup scans the bounded checkpoint
document table; JSON measurement and encoding scale with selected source size on
the server CPU. The temporary output owns its bytes, and no borrowed JSON/native
pointers escape. There are no file writes, native changes or checkpoint state
transitions. No latency claim has been measured. Simplification removes disk
rereads and a second accepted-state store. Resource precedence, dependency
expansion and source comparison still belong to the placement caller.

`WorkspaceCheckpoints.BlueprintSourcesCaptureAcceptedOverlaysWithoutPublishingCheckpoint`
checks a field change from 3 to 9, preserved unknown source data, exact handle/path
association, unchanged checkpoint baseline, empty input and atomic rejection of
mixed invalid targets, duplicates, oversized row batches and a stale world.
All **68 checkpoint tests** pass after rebuilding `rollnw_workspace_targets_test`
with `-j2`; evidence: `tmp/server-client-verification/blueprint-source-confirmed`.
The byte-limit path reuses the existing measured JSON bound; a new capture-specific
oversized-byte fixture and runtime/service replacement checks remain to add.

This API is not yet wired into source-winner selection. Next: preserve accepted
root/dependency source fields during expansion, assign fresh instance identities,
then join the existing insertion transaction and connected placement gesture.

### Source-preserving instance composition contract

Implement `compose_workspace_blueprint_instances` in the existing graph module,
reusing its typed ownership walk instead of a generic recursive search for keys.
Input rows borrow a blueprint ownership graph, a native instance snapshot and
breadth-first resolved source JSON rows. Output rows own fully embedded instance
JSON. Source properties override native defaults; native location/scale remain
instance-only state. Source reference keys, collection indices, inventory positions
and store flags must match the graph. Every owned UUID is regenerated, without
altering UUID-like extension data. Invalid input preserves all outputs.

The expected single-root case and repeated nested item references use the same
batch path (up to four roots). Graph depth/node and JSON budgets are checked before
copying; native snapshots, expanded source rows and final output each have the
existing 4 MiB operation bound. Source DOMs remain immutable; temporary JSON child
moves avoid recopying complete descendant subtrees at every depth. Cold CPU work
scales with input/output JSON and graph rows; latency remains unmeasured. Temporary
DOM borrows are justified by mutable JSON container storage and never escape the
call. No new native clone loader, source resolver or profile policy is introduced.

Done for this transform requires repeated nested references, preserved extension
and row metadata, fresh identities, unchanged input, instance reload, atomic
rejection of mismatched references/topology and bounded malformed input. Accepted
source-winner capture and placement admission remain the caller's responsibility;
this transform alone does not enable the editor gesture.

Composition implementation/evidence: `compose_workspace_blueprint_instances`
now validates the graph and source budgets, merges authored fields into native
instance defaults, expands resolved item references by moving child DOMs, and
assigns fresh UUIDs only at typed ownership nodes. It preserves source inventory
row metadata and extension fields; native location/scale remain instance state.
Empty known equipment slots are omitted from the resulting instance, while
unknown slots reject. Invalid batches leave all output archives unchanged.

The nested catalog fixture composes the same five-object template twice after
removing its files: ten distinct nonnil identities, independent native reloads,
no resource rereads, preserved root/bag/leaf and inventory-row extension data,
unchanged template, and atomic wrong-reference/null-input/coordinate rejection.
`WorkspaceGraphs.BlueprintInstanceCompositionPreservesAllPlacedKindsAndRejectsMalformedSources`
covers all nine placed types, creature equipment, store inventories, UUID-like
extension text left untouched, preserved source DOMs, native instance spatial
defaults, oversized-source rejection, unknown equipment slots and extra children.

Verification: **63 tests passed** (31 blueprint acquisition/loading and 32
instance-copy/graph tests), rebuilt at `-j2`. Final evidence:
`tmp/server-client-verification/blueprint-compose-verified`. Formatting and diff
whitespace checks pass. No graphics run or measured performance result. This
completes the isolated composition transform; the host must still assemble its
resolved per-node source mapping, include accepted resident-source overlays, and
connect placement admission/ghost/drop to the existing insertion transaction.

### Catalog source mapping into instance composition

Reuse `CatalogBlueprintSources`' frozen parsed documents and source-index edges.
`compose_catalog_blueprint_instances` takes the matching resident owner, frozen
sources, sorted unique `{source_index,current_json}` overlays and aligned output
archives. The host must supply every accepted overlay and verify that the source
still wins; this API does not infer authority from names or identical bytes.
World/catalog/service/resource epochs, resident root keys/counts and profile layout
costs are checked before composing. Topology/reference/coordinate changes reject
and require reacquisition. Output publication remains atomic.

The ordinary native-JSON path borrows retained DOMs, builds breadth-first source
indices and captures existing native instance defaults. No source rereads or
resident mutation occur. Installed HAK/base GFF sources already admitted by the
loader reuse `nwn1::gff_to_propset_component_json`; that existing adapter creates
and releases one transient object per converted unique source without loading its
dependencies. This is additional cold CPU/allocation work, not an unmeasured speed
claim or a new authored GFF path. Native project inputs remain JSON-only. The
composition transform enforces its existing expanded-source/output limits; frozen
acquisition limits bound the canonicalization input. No parallel loader, native
replica or persistence format is introduced.

Verification gates: frozen native source composition after files are removed;
root/dependency overlays preserved without changing resident templates; rejection
of altered references, invalid overlay rows and stale epochs; installed legacy
source composition with independent instance identities. The actual host binding
from winning containers to accepted checkpoint sources still follows this API.

Catalog composition is implemented. It walks the frozen dependency edges in
breadth-first order to align acquired sources with native graph nodes, applies
sorted accepted-source overlays, and calls the source-preserving instance
transform. Per-type layout validation is computed once per call; sorted overlays
are consumed in one forward pass. Installed GFF canonicalization uses only the
existing legacy feeder and does not read files or expand dependencies again.

Evidence: the native nested-item fixture changes root charges to 9 and referenced
leaf charges to 21 via overlays after source files are removed. Composed archives
contain both changes and extension fields, while resident snapshots and resource
read counts remain unchanged. Duplicate overlays, changed catalog generations and
changed inventory coordinates reject atomically. All nine installed blueprint
kinds compose, and a legacy creature's nine-object inventory/equipment graph
reloads as nine independent instance objects after its source files are removed.
Transient converter objects are released; resident counts remain unchanged.
**63 tests pass** (31 blueprint + 32 graph/instance-copy) after the final `-j2`
build, with evidence under `tmp/server-client-verification/catalog-compose-verified`.

Next host integration must map the actual winning container entry to a resident
checkpoint document before selecting overlays. Resource names or byte equality
alone cannot prove that a module document won over an override/HAK. The existing
`resource_container` query identifies the winning container, but exact directory
entry provenance still needs inspection before binding accepted overlays. No
network placement command, preview lease or connected drop is enabled yet.

### Exact winning module document binding

`resolve_catalog_blueprint_documents` maps frozen acquired source rows to module
catalog IDs, with zero for HAK/base/override/custom winners. Inspection found that
BrowserCatalog already retains each module `ContainerKey`, while ResourceRegistry
retains the first key visited for each resource. Reuse the same frozen module
visit order only for keys whose current winning container is the module, then
join those exact keys to catalog rows. Identical bytes and same-named losing files
never select overlays. This avoids a new core resource/protocol API and filesystem
canonicalization or reads during binding.

Contract: current matching world/catalog/service/resource epochs, frozen module
container and aligned catalog tables; output aligns with the acquired source table
(up to 100000 rows). Missing winners, absent/inconsistent module catalog entries,
stale epochs or malformed output spans reject atomically. Captured key pointers
are opaque provenance borrows valid only within this pinned owner-thread call;
indices identify output documents. Authored winners require native JSON in a
StaticDirectory, matching existing catalog/source admission.

Cold cost: one source lookup pass, one module enumeration and one catalog scan;
temporary hash tables scale with requested module winners, not catalog size. This
is deliberate reuse of existing data with no persistent secondary index. Latency
is unmeasured; measure on a large module before adding an index. Acceptance tests
must distinguish duplicate physical files even with identical bytes, skip losing
module entries beneath HAK/override/base winners, and reject stale/corrupt mappings
without changing prior output.

Winning-document binding is implemented and verified by
`CatalogBlueprintLoading.WinningCatalogDocumentsUseExactEntriesAndIgnoreExternalWinners`.
Two physical module files with the same resource name and identical bytes resolve
to the actual first container entry. HAK and override winners do not bind their
same-named module files; a base-only resource maps to zero. Binding still works
after deleting the module fixture files, demonstrating no filesystem reads.
Corrupt path/key association, wrong output sizes, changed catalog generations,
unfrozen registries and replaced registry generations reject without altering the
previous mapping. All **32 blueprint tests pass** after a `-j2` build; evidence:
`tmp/server-client-verification/blueprint-provenance`.

This resolves exact source provenance without modifying ResourceManager or
rebuilding a persistent index. The next remaining host step is to use the mapped
catalog IDs to select current adopted checkpoint roots, capture their accepted
source overlays, and invoke catalog instance composition inside the pinned
owner interval. Peer source capture/admission and the placement gesture remain
unimplemented.

### Authoring coordinator integration for placement sources

`compose_workspace_placement_archives` is an internal host transform called after
source-scope admission. It checks the existing authoring owner, resolves exact
winning catalog documents, and selects only documents already adopted by that
owner. Accepted roots are captured once in existing four-root batches; source rows
share those owned parsed overlays. Aggregate overlay encoding remains <=4 MiB.
Clean/unadopted documents and external winners use acquired sources. It neither
adopts new documents nor checkpoints, attaches objects or accepts a durable edit.
Source admission and placement policy remain subsequent host steps.

The common case selects zero or one adopted source. Bounded linear searches use
the existing <=16 adopted-document table rather than add another index. Temporary
bindings are pairs of source/archive indices, and JSON borrows end with this
owner-thread call. Physical source association compares the canonical project
root plus its already-validated journal-relative path to the catalog source path;
container-relative display paths are not journal identity. All output is staged
by catalog composition and failures retain prior archives.

File-size exception: this small coordinator adapter stays beside existing capture
entry points in `workspace_authoring.cpp` (already 1554 lines before this change).
It needs private State's epoch checks, adopted-document table and checkpoint
sources in one pinned interval. Moving those ownership internals into a shared
header solely for this adapter would broaden this placement change; no new state
or subsystem is added here. This is an explicit localized exception to the
~1500-line target, not permission to collect placement policy or wire code there.

Coordinator integration passes
`WorkspacePlacementSources.CompositionIncludesCommittedRootAndDependencyBeforeCheckpoint`.
The fixture uses an actual module container and two standalone native item
blueprints. The existing assignment capture/admission path commits both names in
one operation. Composition through the authoring coordinator returns both accepted
names plus preserved extension fields, leaves resident object counts unchanged,
and keeps both source files unchanged with files sequence 0 / commit sequence 1.
Stale template generations reject without changing the prior archive. The fixture
also distinguishes container-relative catalog paths from journal-relative paths
under the declared `shared/` authored root.

**44 tests pass** (the new coordinator test plus 43 existing authoring/bootstrap
cases), rebuilt at `-j2`. Evidence:
`tmp/server-client-verification/placement-source-host-confirmed`. No GUI/GPU run.
Source acquisition/provenance/accepted overlays/instance composition are now
connected inside the host. Next: peer source-capture comparison and scope contract,
placement intent admission/profile resolution, then existing drag/ghost/drop UI
and insertion/undo/recovery acceptance. Composition alone remains non-authorizing
and does not mutate area membership.

### Placement source comparison contract

Tier 1 within the insertion subsystem. The pending preview must not silently turn
into a different template when an accepted blueprint edit occurs before drop.
The frozen acquisition already owns source bytes and resource/profile epochs;
`ViewRoot::changed_sequence` tracks accepted changes independently of unrelated
commits (`workspace_authoring.cpp`, `State::publish_cut`). Reuse these facts instead
of hashing instance archives, whose fresh UUIDs necessarily differ each time.

Patterns / architecture: retain one acquisition for the preview lifetime. Capture
an aligned array of module catalog IDs, adopted root handles and their changed
sequences, plus world/catalog/service/resource/runtime epochs. External sources
have zero document/root/cut; unadopted module sources have their document ID but
zero root/cut. This is internal host comparison data, not a permission token or a
new wire identity. It is meaningful only with the same retained frozen acquisition.
Reacquisition requires a new preview, even if its resource keys match.

Component / implementation: `workspace_authoring.hpp/.cpp` expose a bounded batch
capture and return the same comparison alongside composed archives, atomically.
The existing coordinator gathers exact winning-document provenance and adopted
sources once per call. Before eventual drop, recapture against the retained
acquisition and compare the entire value; reject/reacquire on difference. An
adoption or source-root replacement conservatively invalidates the preview.
No event pumping or other writer may interleave capture and composition.

Input shape: <=4 selected roots and <=100000 frozen source rows, including repeated
uses; existing <=16 adopted documents are searched linearly. The common case is
one root and few dependencies. Output owns one aligned contiguous row array and
five epoch values. Cost on the server CPU is the existing provenance scan plus
O(source rows * adopted documents), with O(source rows) scratch/output storage.
No native allocation, serialization, hash or disk access is added to comparison.
No latency claim is made. Bounds/epoch/path/liveness inconsistencies reject without
changing prior output. Handle borrows end inside the pinned owner interval.

Simplification: use existing root publication cuts; no per-field watchers, source
hash cache, global-commit invalidation or second resource registry. All authored
fields of a source affect a new instance, so whole-source invalidation is deliberate
here; it does not change field-level conflicts for existing objects.

Build / done: implement capture and composition integration; test unchanged capture
across independently minted UUIDs, accepted root/dependency edits, unrelated Area
edits, and stale input preserving outputs. Then build at -j2 and run the placement
host and authoring regression groups. This comparison alone does not enable peer
capture or authorize placement; their bounded lifetime and scope checks remain.

Checkpoint edge: content publication increments `BrowserCatalog::content_revision`
without replacing its namespace or resource registry. Flushing also releases dirty
source overlays. Include this existing revision in the comparison to prevent an
unadopted -> edited -> checkpointed source returning to an indistinguishable zero
cut. Any catalog content publication conservatively invalidates the preview,
including unrelated checkpoints/tile-summary publications; ordinary unrelated
compact commits do not. This avoids a new persistent per-resource revision table.
Acquisition and initial archive/comparison capture must share the same exclusive
owner interval; the comparison is for later validation of that retained preview,
not permission to compose old acquisitions after a checkpoint.

Implemented and verified: the coordinator now publishes `WorkspacePlacementSourceCuts`
atomically alongside archives, and `capture_workspace_placement_sources` can
recheck the same retained acquisition without serializing instances. The host test
proves fresh UUIDs leave comparisons unchanged; accepted root/dependency edits
change them; an unrelated Area member commit does not; a later dependency-only
edit updates only its root cut; stale catalog/template generations preserve prior
outputs; checkpoint publication invalidates the original unadopted capture even
though dirty-root records have returned to zero.

**44 tests pass** (placement-source host plus existing authoring/bootstrap), after
a successful `-j2` build. Evidence:
`tmp/server-client-verification/placement-source-cuts`. Formatting and diff checks
pass; no graphical run or latency measurement. Peer preview ownership, scope
admission, placement intent/profile preparation and connected gestures remain open.

### Detached placement preview preparation

Tier 1 within the existing insertion subsystem. Input: <=4 source-order native
instance archives from host composition, a live destination Area and its trusted
journal-relative path. Output: a move-only owner of detached native graphs plus
existing `ViewObjectRows` in source order. The ordinary gesture supplies one root;
all roots/descendants are bounded by the existing 4 MiB operation and 100000-node
limits. Missing Area, invalid paths/types/UUIDs/archives or visual capture failure
reject atomically and destroy every staged native object. No placement policy,
attachment, grant, edit sequence or durable acceptance occurs here.

Patterns / reuse: `PreparedWorkspaceDuplicates` already owns detached insertion
roots and source-order selection; `reconstruct_workspace_memberships` already
validates native archives and checks loaded graph/UUID fidelity;
`capture_workspace_object_visuals` already projects detached objects into shared
game/toolset display rows. Generalize the existing owner name to
`PreparedWorkspaceInsertions`, move that ownership implementation to
`workspace_insertions.hpp/.cpp`, and keep duplicate policy in
`workspace_duplicates.cpp`. No second object loader or preview replica is needed.
The provisional insertion rows use the real destination path and current typed
collection tails. They are not an admitted drop: later submission must recheck
source cuts and destination scope, resolve requested placement through the profile,
recompute current insertion indices and run the existing insertion transaction.

Cost: cold owner-thread JSON encoding/reconstruction and visual projection scale
with acquired subtrees; retained native graphs/archives use the existing insertion
representation. Visual output remains <=16 MiB. No latency claim. Native manager
borrow is solely for RAII destruction; flat handle/index arrays preserve wire and
selection order. Manager and services must outlive the token, which the eventual
peer owner releases on cancel/replacement/disconnect before kernel teardown.

Implementation / done: add the shared insertion owner and bounded preview transform;
update duplicate callers mechanically; test accepted root/dependency values in
preview native state, independent UUIDs, no Area membership change, visual/source
ordering, move/cancel cleanup and failed replacement preserving both old outputs.
Build at -j2; run placement host, authoring and duplicate-preparation regressions.
Then connect peer lifetime and the existing bounded transfer path. This reduces
rather than forks lifecycle machinery; no client-native loading is enabled.

Detached preview preparation is implemented. `PreparedWorkspaceInsertions` now
serves both duplicate preparation and placement previews; the duplicate policy
and transaction are unchanged. Preview construction uses bounded native JSON
encoding and the existing reconstruction preflight (no extra full identity pass),
then captures ordinary shared object visual rows. The destination handle's type
and liveness are checked explicitly before typed native lookup.

**81 tests pass**: placement host (1), existing authoring/bootstrap (43), duplicate
preparation (5), graph/instance checks (32). Evidence:
`tmp/server-client-verification/placement-preview-confirmed`. Tests cover all nine
placed kinds, mixed source order versus durable collection order, accepted root
and nested dependency text, preserved archive extensions, cancellation/move cleanup,
a malformed later object's rollback, duplicate UUIDs, oversized root batches,
invalid paths/null inputs and a non-Area destination preserving both old outputs.
The non-Area test exposed and fixed a missing explicit type check. Native Area
collections remain unchanged; object/tag counts return after preview release.
Builds used -j2; formatting/diff checks pass. No GUI/GPU or latency measurement.

Still open: bind this owner to authenticated peer preview lifetime with retained
memory accounting and existing bounded visual transfer; source/destination scope
admission and cancellation/disconnect cleanup; drop-time profile preparation and
existing insertion transaction; then connected gesture/two-client/recovery checks.
No peer can request or submit placement through this internal transform yet.

### Peer preview lifetime and minimal source retention

Tier 1 continuation. Input is a HOST-prepared insertion owner, source cuts, a
monotonic request ID and destination Area for each of <=8 distinct authenticated
peers. This is not a peer-supplied archive or admission to commit. Retention requires
the existing explicit toolset-authoring policy, an opened stream, dependency
readiness, current session generation and installed Area scope. One cold preview
owner per peer; a successful replacement releases the previous owner. Failure is
atomic for all peers and leaves candidate ownership with the caller.

Reuse source cuts after releasing acquisition bytes/DOMs: initial composition and
capture share the acquisition owner interval. Subsequent validation checks captured
world/catalog lifetime/content/service/resource/runtime epochs and each retained
module-document cut against current adopted roots. External frozen winners need
only unchanged resource epochs. No reacquisition, hashing, source parsing or native
allocation is needed at drop. These stamps remain private host values, never a
capability decoded from the client.

Use the existing native subtree measurer plus insertion metadata/string capacities
and source-cut vector capacity. Retained previews across peers, INCLUDING old
previews during replacement, must fit the existing 64 MiB catalog-area budget
value and 100000-node limit; preview accounting is a separate explicit pool.
Temporary acquisition and projected visual/transfer budgets remain separate.
Allocator/pool slack is excluded as in existing subtree accounting; no latency
claim. The common case is one tiny preview, so scans over bounded peer/source
arrays suffice; no hash tables or per-frame source scans.

Cancellation matches (peer,request), making late cancels harmless. The request ID
must increase on successful replacement and is retained after cancellation. Bind
the preview to the admitted Area subscription. Closing that scope, revoking grants,
closing the connection, or the existing 120-second lease expiring releases the
native graph. An in-flight Area delta does not itself close the preview scope;
full current authoring/source validation is required again at drop.

Implementation: add source-cut validation to the coordinator; reuse insertion
metadata accounting; add a cold preview owner to Connection with bounded batch
retention/cancel APIs, explicit disconnect cleanup and owner-thread expiration in
the existing transport pump. This lifecycle code belongs beside existing grant
and transport lifetime APIs; placement policy and wire codecs stay separate.
Tests must cover two peers, unauthorized/stale preparation preserving both outputs,
late cancellation, replacement/move cleanup, scope closure, expiration and changed
source rejection after frozen acquisition is released. Wire/GUI delivery is not
claimed by direct host lifecycle tests; received-request integration follows.

Implementation refinement: keep `transport_gns.cpp` from accumulating the preview
lifecycle. Place its batch retention/cancel/expiry transforms in
`transport_placements.cpp`; move the unchanged installed authoring-scope predicate
into private `transport_scopes.hpp/.cpp` because both transport routing and preview
retention now use it. This is one shared predicate, not two scope policies. Only
the disconnect reset and expiration call remain in the main transport file.

Implemented: private source-cut revalidation survives release of acquisition bytes
and parsed DOMs. Connection owns one cold move-only preview. Batch retention checks
current host policy/session/installed scope, source epochs and measured native plus
metadata capacity before moving any candidate. Old and replacement owners both
count toward the retention ceiling. Exact-request cancellation, pump expiration,
scope closure/revocation and disconnect cleanup release native roots. Insertion
owners check service generation and current manager identity before destruction
so post-teardown cleanup cannot dereference an old manager.

**102 headless tests pass**: placement-source/lifetime (2), authoring/bootstrap
(43), duplicate preparation (5), graph/instance (32), existing received authoring
(20). Evidence: `tmp/server-client-verification/placement-peer-lifetime`.
Expanded lifetime checks for stale source epochs, revoked sessions and closed peers
also pass in `tmp/server-client-verification/placement-peer-lifetime-confirmed`.
Two host peer rows retain independent previews; rejected batches preserve every
candidate/peer; old-request cancels are inert; successful replacement destroys the
old native graph; pending Area deltas retain the same scope; expiry, scope closure,
revocation and closed-peer maintenance restore native counts. A full retained-budget
fixture rejects replacement without consuming the candidate. Source validation
rejects accepted dependency changes and checkpoint publication without needing the
original frozen acquisition. Builds use -j2; formatting and diff checks pass.

These are direct host preview-lifetime tests plus existing received-edit regressions,
NOT received preview-request acceptance. Preview wire capture/cancel, bounded visual
transfer and client ghosts remain to connect, followed by drop-time profile
preparation/admission and insertion history/recovery. No GUI/GPU checks were run;
service-replacement cleanup guard is not yet covered by a runtime replacement test.

### Shared object-visual transfer for preview delivery

Tier 1 protocol extension. The peer preview currently produces `ViewObjectRows`;
existing RNWV membership deltas serialize that exact row layout, but imply a real
Area membership transition. Do not invent a fake Area or insertion to send a ghost.
Add RNWV v1 kind 19, `ObjectVisualSnapshot`: existing ViewContext, scope handle,
then the existing packed object/model/light columns and optional toolset overlays.
Scope is a valid Area or standalone placed object; 1..128 selected rows, <=16 MiB
encoded/owned storage and existing model/point/string/range limits. Capture order
is preserved. This payload is shared presentation data, not toolset layout or an
authoring/archive format, and confers no object/scope permission.

Reuse `view_protocol_area.cpp` row validation/writer/reader and the RNWT sender,
receiver, compression, offsets, retry, cancel and lease machinery. Kind 19 is
transfer-only; ordinary RNVI open/controls continue to reject it until an explicit
request path establishes the expected transfer. All existing kinds retain bytes.
The eventual preview capture reply establishes context/correlation before begin;
its request and peer-owned preview determine permission, not this codec.

Files: `view_protocol.hpp`, internal overload declarations, area codec and public
codec wrappers; `view_transfer.hpp/.cpp` variant/dispatch/storage bounds; transfer
control kind/budget validation only. Tests: valid overlays/no overlays, malformed
scope/ranges/duplicates/scalars/flags, truncation/trailing bytes and atomic output;
compressed multi-part delivery above 4 MiB, retry/stale correlation/cancel, and
rejection as an independently opened interest. Build protocol tests and client at
-j2 to catch variant consumers; no graphical launch.

Cost: cold linear encoding/decoding of selected rows and strings, <=16 MiB batch
budget, plus the existing bounded frame buffers. No tile grid/environment or
whole-area recapture. No new allocation pipeline, compression implementation or
unmeasured speed claim. The next integration remains preview capture/cancel routing
and client ghosts, followed by drop admission; this shared payload alone does not
enable placement requests.

Checkpoint verification: client/server and protocol tests build successfully at -j2.
All **45 focused object-visual, transfer and interest tests pass** in
`tmp/server-client-verification/object-visual-checkpoint`. The synthetic large
visual fixture encodes to 4,415,782 bytes and transfers in 180 frames totaling
2,553,417 compressed frame bytes. Both RNWT validation and raw decoding accept
kind 19; ordinary RNVI interests still reject it. No GUI/GPU checks were run.
Preview request routing, client ghost installation and drop admission remain open.

### Preview transfer lifetime before request routing

Tier 1. Existing retention/release/expiry in `transport_placements.cpp` owns native
preview graphs, while `Connection::view_send` separately owns serialized bytes.
Routing a visual transfer without joining these lifetimes would allow cancelled
or revoked preview data to remain available. Input is the existing bounded peer
batch (at most eight) or pump scan; output releases only the sender matching the
retained preview's world/request and object-visual kind, then the native owner.
Replacement uses the same cleanup after all preflight checks succeed. Other
kinds/worlds/requests remain untouched. No wire change or additional state.

On the Linux/Windows owner thread this adds constant key comparisons per removed
preview; destruction releases existing allocations. No performance claim. Reuse
one private singleton cleanup helper (one Connection owns one preview and sender),
not another cancellation protocol. Tests extend the host lifetime fixture with
matching transfers and stale cancellation, replacement, expiration and revocation;
check unrelated sender preservation. Build at -j2, headless only. Actual request
routing and client installation remain separate acceptance gates.

Implemented and verified: matching sender storage is released on explicit cancel,
replacement, timeout, session revocation and closed-peer cleanup. A stale cancel
preserves both owners; same-correlation Area payloads remain intact. The transport
test target builds and both placement-source host tests pass in
`tmp/server-client-verification/placement-transfer-lifetime`. These directly test
host state cleanup; they do not claim received preview-request or GUI acceptance.

### Placement preview capture envelope

Tier 1 within the placement subsystem. Patterns: `workspace_intents.cpp:915`
validates capture queries; the four capture codecs use bounded atomic batches;
`catalog_blueprints.cpp:362` already resolves resource keys through the frozen
registry. Extend those codecs rather than adding JSON/control dispatch or sending
native archives. RNWQ v11 contains the existing request/world/schema epoch prefix,
one Area handle and 1..4 source-order resource keys (sized UTF-8 name <=Resref::maximum_size (currently 4096) bytes,
u32 type). Names cannot contain NUL or path separators; resource availability and
supported blueprint types are host decisions. Other capture selector families
must be empty. RNWC v10 ready contains the existing header, Area handle and
nonnegative signed-64-bit authority sequence; no assignment columns. Its request ID
is the subsequent kind-19 transfer subscription correlation. Failed replies retain
v1. Existing versions retain their bytes. Request IDs for previews are bounded to
INT64_MAX to satisfy ViewContext. Neither message grants access.

Implementation: `workspace_intents.hpp/.cpp` adds flat key rows, query/reply fields,
exclusive validation and versioned codecs; `tests/server_workspace_intents.cpp`
adds roundtrip, truncation, invalid/mixed inputs and batch atomicity cases. Owned
strings live with decoded requests; output remains untouched on failure. At most
8 messages of <=64 KiB; dominant work is a linear copy of at most four names per
request on the owner CPU, with existing allocator cost. No new hot lookup or VM
execution and no unmeasured performance claim. Done for this envelope requires
codec tests and build; received routing, permission denial, client ghosts and drop
acceptance remain required for placement completion.

Envelope verification: the target builds and all **61 WorkspaceIntents/history
adapter tests pass** in `tmp/server-client-verification/placement-capture-codec`.
New coverage includes roundtrip, every truncated prefix, trailing data, malformed
names/handles/counts/epochs, mixed values, batch output preservation, and the actual
`Resref::maximum_size` boundary. Existing capture formats remain covered by the
same suite. Resource type interpretation is intentionally deferred to host source
resolution, so a syntactically valid unknown type is not treated as permission.
No preview request is routed to native preparation yet; this is codec evidence.

### Host blueprint-preview preparation

Tier 1 integration. Reuse frozen resource acquisition, accepted-source composition
and detached insertion preparation in one owner-thread call. Inputs: one admitted
Area handle and 1..4 Resource keys. Outputs: move-only detached insertion token,
private source cuts, and ViewObjectRows, published together. Resolve the destination
from the resident authority/catalog to its canonical project-relative CAF path;
never accept a peer path and never adopt/bootstrap the Area merely for a preview.
Reject missing/stale roots, non-directory/non-JSON sources, path escape, publication
barriers, bad sources and existing graph/byte limits. Temporary template roots are
released before successful output publication and on failure. No attachment or
SQLite/filesystem write. Paths are cold filesystem metadata queries; acquisition,
composition and graph projection retain their existing bounded costs. This replaces
the fixture's manually assembled pipeline, not another loader. Files:
`workspace_authoring.hpp/.cpp`, placement host tests. Verify output preservation,
source cleanup, exact nested project path and retained preview lifetime.

Correction from inspected `view_protocol.cpp:7`: view sequence zero is valid.
RNWC preview correlation uses a nondefault Area, not nonzero sequence, so clean
unmodified workspaces can preview without bootstrapping an edit. Positive request
IDs remain required; sequences are [0, INT64_MAX].

Host preparation verification: both transport and target test binaries build.
**64 tests pass** (3 placement host/source tests and 61 capture/history adapters)
in `tmp/server-client-verification/placement-host-preparation`. The host helper
preserves the nested `shared/areas/one.caf.json` journal path, leaves durable
sequence unchanged, returns only the two-node detached fixture graph after
releasing templates, preserves existing outputs on bad sources/destinations, and
returns native counts to baseline after release. Existing peer lifetime tests now
use this helper. Sequence-zero preview replies roundtrip. No received preview
request or client ghost acceptance is claimed yet.

### Received preview capture and transfer dispatch

Tier 1 routing integration. Extend the existing singleton received-message
`process_capture` dispatch (one authenticated connection/message) with the exclusive
preview family. Check local authoring policy, installed Area scope, toolset/area
read grants, fresh request and sender/publication readiness before source IO.
Transform the <=4 resource keys through the host preparation batch, encode ready
and RNWT begin before retention publication, and charge staged sender bytes against
the existing 64 MiB aggregate transfer ceiling. Publish retention and sender, then
send ready before begin on the reliable channel. Send failure uses normal disconnect
cleanup. A completed kind-19 transfer does not install an ordinary subscription;
its preview remains retained for drop. Exact peer/world/request RNWT cancellation
also works after transfer completion and releases the preview without closing the
Area subscription. Stale cancels cannot release another request.

Files: `transport_gns.cpp` dispatch/transfer handling, received placement fixture
in `server_workspace_authoring.cpp`. No new framing, queue, client-native object,
identity or permission model. Cold work retains the existing bounded acquisition,
projection and compression costs; no performance claim. Verify over loopback with
real capture/reply/begin/chunk/ack/cancel messages, denied peer, preserved Area
subscription, detached handles and unchanged durable sequence. Client rendering
and drop admission remain separate required gates.

Received routing verification: **24 tests pass** (received preview 1, host/source
3, existing received authoring 20) in
`tmp/server-client-verification/placement-received-confirmed`. The real GNS
loopback flow denies the unscoped second peer before native allocation, sends
ready before begin, delivers the detached root's visual rows, retains the preview
after final receipt, ignores stale cancellation and releases exact cancellation
after completion. The existing Area subscription/key stays live, native counts
return to baseline and the store sequence is unchanged. The transport test target
and server build pass. A test initially omitted RNWT's required total field in
its cancel frame; corrected to use the announced transfer total. No GUI or client
ghost rendering acceptance is implied. Client request/expectation, ghost installation
and drop admission remain open.

### Client preview capture correlation

Tier 1 boundary extension. `browser_authoring.cpp::matches` currently correlates
request/world/schema and assignment selections, but does not compare preview
metadata. Add exact preview destination matching before publishing a ready capture;
a normal edit must never accept preview metadata, and a preview query must never
accept an assignment-only reply. Existing wire validation already enforces exclusive
families and shape; reuse it rather than revalidating values here. No new state,
allocations, or traversal: one handle comparison in the existing reply path.
Tests use encoded/decoded queries and replies, including sequence zero, denial,
wrong destination, wrong family, and unchanged durable edit counters. This is a
prerequisite for creating the preview transfer expectation, not ghost acceptance.

Client capture verification: `rollnw_browser_test` builds and all **59 client
authoring tests pass** in `tmp/server-client-verification/client-preview-correlation`.
Preview success accepts sequence zero and leaves durable request state untouched;
wrong-area and wrong-family replies fail before capture publication; denial returns
to idle without preview metadata. Visual receiver expectation and cancellation
must still be connected before enabling the placement gesture.

### Client preview visual receiver

Tier 1. One connection owns one transient preview receiver, separate from normal
Area subscriptions (capture IDs and interest IDs are independent namespaces).
Reuse RNWT expectation/chunk/receipt/cancel and RNWV validation. Input: correlated
ready capture + live Area subscription, then bounded transfer frames. Output:
complete ObjectVisualSnapshot only after scope and requested root-count checks;
no native objects, scene mutation or implicit permission. Snapshot storage is
bounded by the existing 16 MiB transfer cap; one cold receiver and optional snapshot
per connection. Cancellation before begin waits for its announced total, then
sends RNWT cancel without requesting parts. Scope loss and lease expiry cancel;
completed receipt retains the snapshot until cancellation/replacement/disconnect.
Stale frames for retired requests are ignored, future/unexpected frames reject.

Implementation: new `browser_preview.hpp/.cpp`, connection capture/frame routing
and pump/close integration; focused headless tests alongside browser views. The
single-connection lifecycle APIs are singleton transitions; the shared codecs
and transfers remain batch transforms. No new renderer, asset loader or protocol.
Tests cover full delivery/receipt, scope/count mismatch, cancellation before begin
and after completion, stale frames and parent loss. Ghost asset installation and
placement admission remain required after receiver acceptance.

Receiver verification: `rollnw_browser_test` builds (including connection routing)
and **151 tests pass**: BrowserPreview 4, client authoring 59, BrowserViews 88, in
`tmp/server-client-verification/client-preview-receiver`. Tests prove complete
visual delivery and receipt, same Area state after cancellation, deferred cancel
on parent loss before begin, rejection of wrong scope/count before snapshot
publication, unrequested/future frames and announcement expiry. Existing authoring
and view lifecycle suites remain green. This is receiver/codec testing, not yet
an end-to-end BrowserConnection preview gesture or rendered ghost test. No GUI/GPU
launch. Asset acquisition/ghost installation and drop admission remain open.

### Shared visual asset acquisition and detached scenes

Tier 1. Existing member acquisition consumes ViewObjectRows and builds detached
scenes with the normal rig/model/helper/material pipeline. Extract its row-based
body into a private shared transform; both AreaMembershipDelta and ObjectVisualSnapshot
entry points validate their own envelope then use those rows. No synthetic Area
membership, authored JSON, native objects or new resource precedence. Inputs are
immutable snapshots plus 1..16 sorted unique selected indices; output owns the
existing NwnAreaAssets bindings or corresponding detached scenes. Invalid indices,
wrong world, stale acquisition/publication and bad rows fail before replacing
outputs. Cost stays selected-row traversal plus the existing asset graph, with no
copy of visual columns. Add the existing count-only writer validation for visual
snapshots (same limits, no encoded allocation). Files: view_protocol public
validator; nwn_area_assets and nwn_area_scene shared body and visual entry points;
headless scene fixture. Verify selected-only acquisition, publication requirement,
correct handle/pose, no native allocation and stale-output preservation using
NullRenderInterface. This does not yet append a ghost to the live viewport.

Visual scene verification: the scene target builds and **3 headless tests pass**
(new selected visual acquisition, existing member acquisition and object-only
acquisition) in `tmp/server-client-verification/preview-visual-scenes`. A valid
selected model is acquired despite an unselected malformed model; no tiles or SETs
are selected. Detached scene identity and world pose match received rows, stale
context preserves prior output, and native object count is unchanged. Normal
publication/asset graph checks are shared with membership scenes. No GPU launch
or live ghost append/movement was tested; the gesture and durable drop remain open.

### Prepared ghost presentation without shared-material mutation

Tier 1 render boundary. Prepared scenes hold shared_ptr<RenderModel>; the legacy
native preview helper mutates model materials directly. The server visual path
must instead apply opacity through ModelInstance material overrides, preserving
existing PLT overrides and shared asset materials. Add a batch transform for 1..16
externally identified detached scenes, opacity finite and strictly (0,1). Preflight
all scene identities/kinds before mutation; allocation failure requires discarding
staging. No native lookup or scene installation in the transform. Cost: one material
override per selected instance material, linear in models/materials plus overlay
vertices. No model/geometry copy. Particle/light rows are cleared on the detached
preview only. Existing ViewerSession prepared insertion/removal and spatial update
then provide ghost installation/movement/removal with publication fences, retaining
the authoritative BrowserView snapshot. Test shared-material preservation and
headless viewport insertion/removal, pose, camera and snapshot retention. Does not
yet connect the pointer gesture or durable placement command.

Prepared ghost verification: scene target builds and **5 headless tests pass**
(ghost lifecycle + existing membership handoff, and 3 selected-visual acquisition
checks) in `tmp/server-client-verification/prepared-ghost-cpu`. The viewport accepts,
moves and removes the prepared ghost without replacing the scene, moving the camera,
changing encoded authoritative Area data, sending an applied control or allocating
native objects. Per-instance alpha overrides preserve shared source materials.
The opacity check uses an explicit CPU material fixture on a geometry-free imported
model: a mesh fixture correctly refused geometry upload without a graphics context.
No GPU context was started. Visible translucency/shadows and pointer-driven
placement remain unverified; the production gesture/orchestration and durable drop
still need connection.

### Preview asset/ghost orchestration

Tier 1. One active viewport consumes a completed BrowserPreview (1..4 rows) and
its existing BrowserAreaPresentation. Add `browser_preview_assets.hpp/.cpp` beside
membership staging, reusing NwnAreaAssets and prepared scene insertion/removal.
Each advance does one existing acquisition step or one bounded scene build; queued
module resources are handled by the normal browser session. Capture world/request,
parent subscription, session/cache/service, resource generation and viewer scene/
publication are checked before every handoff. Complete scenes receive the existing
placement opacity 0.45 once before installation. No authored document, native
object, separate renderer or synchronous network demand.

State owns acquisition/scenes until handoff and only inserted handle rows afterward.
The installed ghost records the resulting visual publication. Removal requires that
exact scene/publication, preventing stale cancellation from deleting replacement
visuals with the same handles. A replaced scene simply retires the old token.
The application must remove ghosts before ordinary visual membership updates; this
ordering remains to connect with pointer gestures. Pending=false/empty error means
more work; errors require discarding uninstalled staging. Cost is bounded selected
asset work plus existing insertion/removal rebuilds, not whole-area deserialization.
Verification targets: staging, cancelled/stale rejection, one handoff and removal,
retained camera/authoritative snapshot and no subscription acknowledgment.


Preview orchestration verification (2026-11-19): `rollnw_browser_scene_test`
builds with `-j2`; **6 headless tests pass** in
`tmp/server-client-verification/preview-asset-lifecycle` (new orchestration lifecycle,
existing ghost/membership handoff, and three selected-visual acquisition checks).
The new test stages two source-ordered waypoint rows without changing the viewport,
rejects cancelled, stale-publication and stale-resource installations without
consuming scenes, installs both ghosts, refuses stale removal, and removes the
exact installed token. Scene identity, generation, camera, encoded authoritative
Area, subscription controls and native object count remain unchanged. No graphical
check or pointer gesture was run. Replaced-scene token retirement is implemented
but is not covered by this new test. Production application ordering and durable
placement admission remain open; this helper alone does not enable placement.

Self-check: bounded 1..4 received rows, existing acquisition/publication/renderer
paths reused, one active viewport documented as the singleton, pending and error
outcomes explicit, and no native ownership or shared-material mutation introduced.
The contiguous handle/scene rows retain received order; scene pointers are required
by the existing detached renderer ownership API, not a new object lookup layer.
No performance measurement or improvement claim is made for this integration.

### Connected preview motion (Tier 1)

Patterns: the local gesture in `client_application_editor.cpp:1254` delegates to
native-object placement, which cannot consume detached remote handles. The existing
`ViewerSession::update_area_object_spatial_states` updates received identities and
model/overlay rows without native lookup. Reuse it behind the preview lifecycle's
session, parent, lease and publication checks; no new renderer or placement policy.

Input is 1..4 source-order absolute spatial rows for exactly the installed preview
handles. All positions/orientations/scales must be finite, scale positive, and area
must match the received preview. Preflight the entire batch before any rendering
change; reject wrong owners, count, cancellation, expiry or stale scene/publication.
The common pointer-motion case makes one renderer batch call. Cost is a bounded
linear preflight plus existing selected model/overlay work on the client CPU; no
network, native mutation, whole-area load or measured speed claim. The installed
preview is a singleton ownership scope; the motion rows are a batch. No policy
approval follows from a visually valid pose. Server drop admission remains required.

Implement in `browser_preview_assets.hpp/.cpp`; extend the headless lifecycle test
with actual overlay movement, invalid-later-row atomic rejection and cancellation.
Done means those operations preserve authoritative data and scene identity; production
pointer wiring and profile placement/drop behavior are separate outstanding gates.

Motion verification (2026-11-19): scene target builds with `-j2`; all **6 tests**
in `tmp/server-client-verification/preview-motion` pass. The lifecycle fixture now
contains two real waypoint overlay ranges. A zero scale in the second row rejects
before the first range moves; cancellation also preserves the original pose. Valid
absolute rows move both ranges to their requested positions. The existing checks
retain scene/camera, authoritative wire bytes, native counts and no applied controls.
This verifies the helper, not production pointer routing or graphical behavior.

Next integration seam, inspected in the current sources: application placement
wrappers at `tools/client/client_application_editor.cpp:1243` still delegate to
local native allocation and must branch before entering that path. On the host,
`WorkspaceAuthoring::State::accept_memberships` already owns insertion/history,
checkpoint and incremental membership publication for duplication. Placement must
reuse that acceptance path with the peer's retained `PreparedWorkspaceInsertions`,
revalidate private source cuts and current destination grants, and rebuild current
collection indices. Receipt lookup must precede preview-token validity so an
accepted drop can be retried after preview ownership transfers. The existing
`profile_validate_area_insertions` is read-only validation, while duplicate
preparation invokes a separate mutating profile hook. Do not overload either with
silent blueprint-placement semantics; requested placement poses, door snapping and
spawn/region preparation need an explicit profile preparation boundary before
acceptance. Missing policy must fail closed, without any local fallback.

### Profile preparation for received placement poses (Tier 1)

Patterns and conventions: Runtime's existing duplicate hook validates native
identity before executing selected-profile policy; `terrain_native.cpp` reuses
NWN door hooks and writes detached copies only. Generic insertion validation is
read-only and remains so. Introduce `profile_prepare_area_placements` with the same
status/error and discard-on-policy-failure contract, rather than teaching common
server code door or encounter rules.

Input/output contract: one live Area context and 0..128 unique detached native
roots with aligned requested position/orientation/positive scale (finite float32
triples); empty is a no-op. Owner thread only, ObjectManager pinned throughout.
Runtime marshals object handles plus nine float32 values per row (position,
orientation, scale) into two flat VM arrays. Selected profile may mutate these
owned detached roots; caller must discard the entire batch on failure. No source
objects, memberships, grants, history or files change. Missing/wrong-signature
policy fails closed. NWN resolves distinct free compatible door hooks, rejects
out-of-bounds points, and translates encounter world spawn positions by the accepted
root displacement. Final insertion/navigation validation remains in admission.

Implementation: runtime.hpp/runtime.cpp declaration and signature binding;
profile_displays.cpp bounded dispatch; nwn1 terrain native/script forwarding and
profile.smalls hook; profile display tests and native policy tests. Existing hook
status decoder and array helpers reused. No new protocol version or editor widget
contract in this step. Cost on Linux/Windows owner CPU: two bounded VM columns
(<=128 handles +1152 floats), linear root checks and existing door-hook construction
only for batches containing doors; no performance improvement claimed. Common
non-door poses use direct columns. Native roots use handles because policy invokes
existing ObjectManager components; no extra identity or lookup table is introduced.
Done: valid pose/spawn preparation, selected-profile rejection, malformed and missing
hooks fail before policy, unchanged destination membership, and existing duplicate
checks pass. Durable drop and UI remain explicit subsequent integration work.

Profile preparation verification (2026-11-19): `rollnw_workspace_targets_test`
builds at `-j2`; **19 tests pass** in
`tmp/server-client-verification/placement-profile-preparation` (four new placement
cases and 15 existing duplicate/tile profile cases). A non-NWN fixture receives
ordered nine-float poses and returns its own rejection; invalid/repeated/stale or
attached roots never invoke policy. Missing and wrong-signature hooks fail closed.
The NWN case rejects a later out-of-bounds encounter before moving either door,
then resolves two distinct hooks and translates encounter world spawn points,
preserving spawn orientation and detached membership. No source archive rewrite,
durable acceptance, client gesture, GUI or Windows check is claimed here.

The new native code's conversion warnings were corrected. The broad header rebuild
also reported existing ObjectText enum and workspace-operation shadow warnings in
untouched code. Self-check: bounded batch API, explicit policy status/error and
caller-discard contract, flat VM input columns, reused hook validation/decoder,
profile-neutral runtime, profile-owned NWN constraints, and no performance claim.
Next is consuming the retained preview into final source-preserving archives and
current insertion indices through the existing durable membership coordinator.

### Final placement insertion preparation (Tier 1)

Reuse `PreparedWorkspaceInsertions` ownership and the duplicate path's native-pose
archive patching. Extract the latter as a private batch method used by duplication
and placement, including non-unit scale and unchanged extension fields. Add a
consuming `prepare_workspace_placement_drops` transform: current host Area/path,
world, 1..4 source-order requested poses, retained preview token -> detached token
with final archives and current typed collection tails. Trusted caller revalidates
peer scope and source cuts first in the same owner interval. The token is consumed
on both success and failure; failure destroys its roots, preserving any separate
output token and Area membership. No durable receipt or publication occurs here.

Bounds: existing <=4 MiB operation/native graph limits; finite positive poses and
profile policy enforced through the new runtime hook. Rebuild indices from current
Area collection sizes rather than stale preview tails. Preserve source-order
selection and sorted RNOP order. Reject stale manager/service, mismatched Area/path,
root/pose shape, UUID/graph corruption, policy denial or archive budget failure.
Cost is cold JSON decode/re-encode of <=4 acquired roots plus existing profile
preparation; no project download or new native reconstruction. Private root pointers
are existing ownership only; no new pointer-heavy lookup or identity map.

Modify workspace_insertions.hpp/.cpp and workspace_duplicates.cpp; extend graph
fixtures for reindexing, source-extension preservation, spawn/scale consistency,
consumed-token rollback and unchanged Area/native counts. Existing duplicate tests
must pass after sharing the patch logic. Done for this step is valid insertion
records ready for the existing durable coordinator, not an accepted client drop.

Final insertion preparation verification (2026-11-19): target builds at `-j2`;
**40 distinct tests pass** (43 executions across overlapping groups) in
`tmp/server-client-verification/placement-drop-preparation`: new consumed-drop
case, duplicate preparation, graph/instance-copy coverage, and selected-profile
placement checks. A new item inserted after preview capture changes the prepared
item tail from 1 to 2. Source order remains item/encounter while RNOP stays sorted.
The final archives equal the captured archives with only accepted pose/scale and
spawn fields replaced, including preserved object extension data and fresh UUIDs.
No new native reconstruction occurs; destination membership stays unchanged.
A later rejected pose releases both consumed roots and preserves a separate valid
output, with native count restored exactly. The fixture initially put extension
data at unsupported top-level JSON; it was corrected to the existing object
extension location. No format policy was loosened.

Profile preparation contract clarification: trusted profile policy prepares only
root position/orientation/scale and existing spawn-point values. It must preserve
UUIDs, ownership, propset values and spawn topology; this is not a general authoring
callback. Final admission still validates profile insertion/navigation constraints.
The shared archive patcher rejects detached-state and spawn-topology mismatches.
Durable receipt/commit integration, wire drop request and production gestures remain
unfinished. Self-check: consuming ownership explicit; output failure behavior,
current-tail rebinding and source-preserving patching verified; no new identity,
protocol or renderer introduced and no unmeasured speed claim.

### Placement drop request contract (Tier 1)

Extend the existing RNWI request/receipt identity with v11 / place_members (kind 4).
Input is workspace token/stream/sequence/world/schema, a positive int64 preview
request, live Area handle, 1..4 source-order poses (nine float32 values each:
position/orientation/scale), and existing personal history discards. No paths,
archives, UUIDs, object ownership claims or profile-specific enums are supplied.
Retained server preview order supplies the object handles. Reject nonfinite poses,
nonpositive scales, invalid Area/request/count, mixed assignments/removals or
compensation. Other kinds must leave the new columns defaulted. Old encodings
remain byte-for-byte unchanged, <=64 KiB wire and existing <=8 batch atomic outputs.
Changing a pose or preview ID changes canonical request identity for retry checks.

Implementation: workspace_intents.hpp/.cpp and codec/identity tests. Until the
membership coordinator is wired, explicitly return unavailable for this kind at
acceptance (after retained receipt lookup); never fall through to empty assignment
acceptance. This temporary fail-closed gate must be removed only with preview
scope/cut validation and the common durable membership path. Cost is <=144 pose
bytes plus request/Area/count and existing header/discards, O(count) validation,
no native work or additional allocations beyond bounded request columns. No new
transport channel or per-widget protocol. Test all truncations, trailing bytes,
kind/version mismatch, float bits and batch atomicity before host integration.

Drop request verification (2026-11-19): both workspace targets and the scene target
build with `-j2`; **113 tests pass** in
`tmp/server-client-verification/placement-drop-wire` (63 adapter/history codec,
44 authoring, six preview/scene checks). v11 round-trips source-order poses,
preserves negative-zero bits, and hashes preview/pose changes into request identity.
All truncated prefixes and trailing frames reject without changing outputs; wrong
kind/version, invalid counts/handles/nonfinite or nonpositive poses and mixed
assignment families reject. Earlier stable identity tests pass unchanged. The new
host test proves the temporary unavailable guard leaves no receipt, native member,
object-count change or file write; it does not prove placement admission.

The rebuild also exposed an unchecked null result after ghost material override
allocation. Added an explicit contextual exception before dereference; the existing
headless ghost checks pass afterward. Allocation exhaustion itself was not injected.
This is a correction to the earlier checkpoint, not a rendering redesign.

Next host integration: replace the explicit place_members unavailable guard only
when a trusted peer-scoped retained-preview grant reaches accept_memberships.
Keep receipt lookup first. Validate preview request/Area/count and private source
cuts; adopt the destination through the existing path before consuming the token.
Map the wire pose rows to server-owned source-order handles and invoke consuming
drop preparation. Feed its roots/archives into the same creation effects, retention,
checkpoint, history and incremental publication path as duplication. Compensation
must use existing same-handle retention. Extend creation hints to use the drop Area
without reading absent duplicate-source members. Release only the exact consumed
peer preview/transfer. Required tests: admission, scope/source denial, retry after
consumption, undo/redo, SQL failure, checkpoint/restart and independent peer updates.
The production gesture remains disconnected until that host path is available.

### Durable retained-preview admission (Tier 2 integration within existing owner)

Patterns: accept_memberships already prepares creation effects, history, subtree
retention, checkpoint patches and sparse publication for duplication; receipt
lookup is before native validation. Extend that path, not a second commit pipeline.
A trusted WorkspaceAuthoringGrant may borrow one WorkspacePlacementPreview for the
synchronous owner-thread interval. This pointer is ownership/capability context for
an already bounded batch, not a new identity or hot lookup structure. The transport
supplies it only for this peer's matching request/Area, live parent subscription,
current scope/capabilities/generation and unexpired lease. Never decode it from wire.

Transform: receipt lookup -> world/schema check -> exact private preview/cut check
-> adopt current Area source if needed -> source-order pose mapping -> consume and
prepare detached insertions -> common creation effects/charges/history/checkpoint
preflight -> compact SQLite commit -> ownership/publication -> creation hint.
Source cuts are checked before synchronous self-adoption; any deferred adoption
retains the preview and requires fresh admission on retry. Semantic rejection is
a durable outcome. After consumption, failed preparation releases roots; a storage
failure follows existing fenced/reconcile behavior. Retry of a committed request
needs no surviving preview or scope. Undo/redo uses existing retained live handles.
Transport releases only the matching terminal/consumed preview and its sender.

Boundaries: 1..4 poses, <=4 MiB insertion records and existing native/history caps;
invalid scope/request/Area/cut/shape rejects, policy denial rejects, unavailable
preparation remains unconsumed in request sequencing. No source-path input, new
DB or synchronous whole-file save. Cost is acquired-subtree preparation plus the
existing membership commit path on the server owner CPU/SQLite WAL. No measured
latency claim. Files: workspace_authoring.hpp/.cpp, transport_gns.cpp, host tests.
Verification: commit/retry with consumed token, revocation/cut rejection, undo/redo,
source-preserving checkpoint, SQL rollback/fencing, and received-peer scope and
creation hint. Restart/two-client graphical gates remain separately required.

Durable admission verification (2026-11-19): transport test/server targets build
with `-j2`; **72 distinct tests pass** in
`tmp/server-client-verification/placement-admission` (six source/drop host tests,
two received-preview/drop tests, 44 authoring and 20 peer-authoring regressions).
The temporary unavailable gate is removed. Missing preview permission now records
a terminal rejection rather than accepting an empty assignment. The host consumes
the exact retained preview into common creation effects and preserves its handles;
a retry after token consumption returns the existing receipt without allocating.
Undo/redo keeps those handles and nested contents alive, and source-preserving
checkpoints match the recorded insertion archive. Stale private cuts, missing
permission, preparation/insertion policy denial and injected recovery-record SQL
failure publish no new member. SQL failure releases consumed roots and fences the
host/store under the existing recovery contract.

The received test completes preview transfer, rejects a second peer's attempt to
use that preview, commits on its owning peer, returns the exact creation hint and
retires only the consumed preview/sender. Membership change still uses the common
publication path. Existing duplication/removal and peer authoring tests pass after
sharing creation effects and moving source-cut validation onto the private owner.
Formatting checks pass. No GUI launch, new drop-specific child-server crash/restart,
or two-client drop rendering acceptance was performed in this step; those gates
and production gesture wiring remain open. Earlier unavailable-gate results above
are historical evidence, superseded by this admitted drop path.

### Client placement history integration (Tier 1)

Patterns: `browser_authoring.cpp` submits all durable intents through one stream
and changes local history only after a confirmed outcome. Its new-edit and outcome
checks currently omit pose-only placement drops. Reuse those checks and the existing
membership history regression; no additional queue or history representation.

Input/output: one pending intent with 1..4 poses and a bounded history vector;
append undone references to a new drop, then retire them and record the new operation
only on a committed receipt. Rejections retain redo. Malformed drops must leave
pending state and history unchanged through the existing encoder validation.
The common case is a valid drop with no redo entries. Cost is the existing linear
history scan on the client CPU, without native object access or network additions.
No performance claim or new benchmark requirement. Change browser_authoring.cpp
and its membership history test; verify placement commit/rejection, wire roundtrip,
and malformed drop state preservation with the headless client authoring suite.
Production gesture wiring remains the next integration boundary.

Verification (2026-11-19): `rollnw_browser_test` builds with `-j2`; all **60 client
authoring tests pass** in `tmp/server-client-verification/placement-client-history`.
Placement drops now include abandoned redo references and become undoable only
after a committed outcome. Rejected drops retain redo; an invalid zero-scale drop
leaves the pending request, outgoing buffer, sequence and history unchanged. Wire
roundtrips preserve the drop and discard list. No graphical acceptance performed.
The connection sends preview controls before authoring controls: gesture release
must remove local ghosts without cancelling the retained server preview before
its drop request is dispatched. This ordering remains required in UI integration.

### Connected placement gesture (Tier 2 composition)

Patterns: client_application_editor.cpp owns pointer wrappers, browser.cpp advances
the installed viewport, BrowserPreviewAssets already stages/installs/moves/removes
bounded received ghosts. BrowserAuthoring owns the single request stream. Reuse
these; no native blueprint loading or second renderer. A new private application
composition file keeps placement routing out of the large editor file.

Contract: one active pointer gesture (a true UI singleton) selects one resource;
server preview and render transforms retain the existing 1..4 batch contracts.
Root application state owns capture correlation, last pointer, release flag and
ghost assets until cancellation or submission. Preserve source orientation/scale;
the pointer supplies world position. Release during loading retains the final
pointer and completes asynchronously. Escape/tab loss cancels, including replies
arriving after cancellation. Authoritative publication cancels a prospective ghost
before changing viewport membership. Submission removes render-only ghosts then
queues the pose-only intent without sending a premature server cancel.

Inputs are frequent pointer events plus asynchronous capture/asset completion;
metadata and source poses are stable for a preview. Invalid surfaces reject drop;
missing scope, stale presentation, failed capture/asset loading cancel with a visible
diagnostic. Cost: one bounded acquisition step per frame while pending, then existing
render pose updates for the active gesture on the client CPU. No performance claim.
All nine blueprint types use server source geometry; drawing a new region outline
is separate authoring work, not implicit local native creation.

Modify application state/editor/browser/release routing and backend preview accessor;
add client_application_placement.cpp. Build client with -j2, run CPU preview and
authoring regressions, and add headless gesture checks where renderer support allows.
Graphical gesture acceptance remains unverified without an authorized safe GPU run.

Implementation/verification (2026-11-19): the production tree drag wrappers now
branch to connected placement before native loading. The frame loop advances
capture, resource acquisition and ghost installation even without pointer motion.
Release retains its world position while loading; successful submission removes
the ghost, retains server ownership until admission, and uses the existing creation
hint selection path. Original local placement remains in its existing helpers.
Escape/release/tab teardown and authoritative area updates remove prospective
ghosts. A receiver-side cancelled capture ID handles replies arriving after their
Area closes, without requesting resource parts or granting another preview scope.

`rollnw-client`, `rollnw_browser_test` and `rollnw_browser_scene_test` build at
`-j2`. **71 focused headless tests pass** under
`tmp/server-client-verification/placement-gesture`: five preview receiver tests,
60 authoring tests, and six CPU ghost/assets/scene tests. The new receiver test
covers cancellation before expectation, absent parent, exact transfer cancellation
and rejection of unrelated requests. These tests cover the reused components and
cancellation race, not an SDL-driven end-to-end gesture. Graphical drag/release,
door snapping presentation, region-outline authoring, and drop-specific restart/
two-client rendering acceptance remain open. No GUI or GPU process was launched.

### Placement crash recovery verification (Tier 1)

Reuse WorkspaceTileStartup's real BrowserConnection/child-server duplicate recovery
test, sharing its three-boot sequence with a placement mode. Input is one native
JSON blueprint and a one-item CAF with unknown extension fields. Output must be
the exact source-preserving inserted archive plus a fresh UUID and accepted pose.
The client must complete preview transfer before submitting the pose-only drop;
kill the child only after its durable committed reply and before file checkpoint.
Recovery must materialize exactly one insertion before readiness, then survive a
clean shutdown and a further restart. Blueprint and unrelated module bytes must
stay unchanged. Runtime handles are never reused as persistence identifiers.

Cost is three short-lived local child processes per case and the existing bounded
network/SQLite/filesystem fixture. No GPU, new recovery machinery or performance
claim. Change only server_workspace_transport.cpp and the verification runner's
named group. Done requires both creation modes passing, with the pre-crash source
still unchanged; failure is evidence of a recovery or fixture-policy mismatch to
investigate, not permission to relax the assertion.

Verification (2026-11-19): both actual-client creation recovery cases pass in
`tmp/server-client-verification/placement-recovery-final` after rebuilding the
transport target at `-j2`. The placement case completes the preview transfer,
commits the exact preview handle with a nondefault position/orientation/scale,
receives its creation hint, and kills the child while the original CAF is still
unchanged. The next startup restores one fresh-UUID instance before readiness;
clean shutdown and a third boot preserve the entire expected document. Blueprint
and unrelated module bytes remain unchanged. The existing duplicate case passes
through the shared fixture as well. This is a custom profile fixture, not an NWN
rule shortcut, and uses no renderer.

The first run found a fixture expectation mismatch: blueprint composition overlays
source fields onto native instance defaults (workspace_graphs.hpp), so the absent
comment becomes an empty default on a new instance. Duplication preserves the
existing instance's omission. The expected placement archive now states that
default explicitly; full JSON equality, extension preservation, UUID checks and
pre-checkpoint file assertions remain intact. The pre-existing warning at
server_workspace_transport.cpp:1661 is unchanged. Two-client placement presentation
and graphical gesture acceptance remain open.

### Received placement publication to two clients (Tier 1 verification)

Extend the existing two-peer membership fixture with placement, retaining deletion
and duplication checks. Input is one acquired blueprint preview/drop and personal
undo/redo; outputs are two correlated incremental membership streams and retained
CPU viewports. Reuse BrowserConnection, preview transfer, membership acquisition
and creation-selection helpers; no new protocol or production state. Existing
fixture renders only the first peer, so explicitly exercise a second ViewerSession
for placement instead of claiming snapshot installation proves both viewports.

Both clients run in one process with the fixture's shared ResourceManager; this
checks independent connection/subscription/scene state, not process-isolated asset
managers. Costs are two small CPU scenes, bounded transfer polling, and four durable
operations. No GPU/performance claim. Preserve original object, exact inserted
handle, cameras, scene pointers/generations and request IDs across insertion,
undo, redo, undo. Neither client downloads the authored CAF. Invalid scope remains
denied before/after subscription. Run all existing membership modes plus the new
placement case; record any fixture adaptation and remaining graphical limitations.

Inspection correction: the in-process membership fixture cannot safely acquire a
blueprint after mounting a client cache: catalog.container must remain the server's
module container. Use the actual child-server creation fixture instead. Extend its
placement mode with a second connection and two CPU ViewerSessions; serially mount
each client's own cache only while acquiring/installing its visuals. The server
keeps a process-isolated ResourceManager. This removes server/client service aliasing
from the test while preserving two independent cache directories and subscriptions.

Verification (2026-11-19): `PlacementUndoRedoKeepsTwoIndependentClientScenes`
passes together with both three-boot creation recovery cases in
`tmp/server-client-verification/placement-two-scenes-final` (**3 tests**).
The actual child server publishes insertion, undo and redo to two BrowserConnections
with separate cache directories. Both CPU ViewerSessions install incremental
membership updates, retain their original scene pointer/generation and distinct
nondefault camera poses, and keep their original request/subscription IDs. Both
retain the original item; the exact preview handle disappears on undo and returns
on redo with its accepted position/orientation/scale. Client native object count
does not increase. Neither session downloads the authored CAF. Clean shutdown
persists the redo result; blueprint and unrelated module bytes remain unchanged.

The implemented two-viewer variant deliberately checks three operations ending
in redo, then clean shutdown. The separate placement/duplication variants retain
their crash-before-checkpoint and subsequent clean-restart checks. Both clients'
cache registries are mounted serially in this CPU fixture; the server has its own
process and registry. This proves independent received presentation state, not
two GUI processes or GPU resource lifetime. The earlier in-process single-renderer
test remains intact. Graphical drag/drop acceptance, region-outline authoring and
prospective NWN door-hook visualization remain open. Build (-j2), formatting and
diff checks pass; no GUI/GPU was launched.

### Preview-to-authoritative handoff in the received fixture (Tier 1)

The two-client case currently receives the preview but only presents the committed
membership. Extend it through BrowserPreviewAssets before submission: acquire from
the initiator's cache, install/move its ghost, assert the other viewer and both
authoritative snapshots still contain only the original item, remove the ghost,
then submit the drop and run the existing insertion/undo/redo assertions. One
received root uses the existing batch transforms with count=1. This adds bounded
CPU acquisition and two viewport publications, no production state or protocol.
Done requires the real transfer -> acquisition -> ghost -> drop -> delta sequence
to preserve both scene identities/cameras and allocate no native client objects.
Graphical pointer dispatch remains a separate unverified boundary.

Verification (2026-11-19): the extended two-client case and both creation recovery
cases pass (**3 tests**) in `tmp/server-client-verification/placement-preview-handoff`.
Before drop, only the initiating CPU viewport contains the acquired/moved ghost;
both authoritative Area snapshots and the other viewport retain one original item.
Removing the ghost restores the initiating viewport's original membership without
changing its scene or camera. The subsequent durable drop and both clients'
incremental insertion/undo/redo still preserve the exact preview handle, accepted
pose, subscriptions and native-client object count. The build uses -j2 and format/
diff checks pass. This closes the received ghost-to-membership composition check,
not graphical pointer acceptance. Next implementation gap: preserve the existing
trigger/encounter polygon-drawing flow with bounded server-admitted geometry;
the current connected drop uses blueprint geometry only.

### Shared NWN polygon policy (Tier 1 prerequisite)

Observed: tools/client/area_regions validates <=1024 world points, finite NWN
10-unit tile bounds, adjacent duplicates, crossings and nonzero XY area. The
server NWN insertion hook currently checks only door hooks. Move this exact
algorithm into profiles/nwn1 so the existing toolset and server share policy;
retain client names through using declarations, not a second implementation.
Expose a bounded plural path over <=128 borrowed polygon spans; singleton helpers
delegate with count=1. One polygon is one ordered point batch, not independent
vertices. Validating a batch returns false at the first invalid path and writes
only its diagnostic; no caller geometry or native objects change.

The server transforms trigger/encounter local points through existing AreaTransforms
before validating the resulting footprint. It rejects missing/oversized geometry,
invalid transforms, outside bounds, intersections and degenerate outlines before
membership publication. NWN extent/type policy stays out of generic wire/core.
Cost is existing O(sum(points^2)) CPU intersection work, <=1024 points per path;
server world-point scratch is reused per root. No latency claim. Files: move
area_regions implementation/header to profiles/nwn1, retain toolset declarations,
update CMake, extend terrain_native validation and CPU profile tests. Verify valid
concave regions, transformed out-of-bounds/crossing/degenerate cases and unchanged
native data. Point-payload, source-preserving geometry capture and original polygon
gesture wiring remain the next dependent steps; no unsupported payload is accepted.

Verification (2026-11-19): client and workspace-target tests build at `-j2`;
**21 tests pass** in `tmp/server-client-verification/placement-region-policy`
(two new region-policy cases, four placement-preparation and fifteen duplicate/
tile-profile regressions). The shared NWN implementation accepts concave outlines,
rejects a later transformed out-of-bounds/crossing/missing footprint without changing
the first object, and enforces the 128-path batch cap. Region policy now runs in
the selected NWN insertion hook, while custom profiles keep their own policy.
The toolset includes the same implementation through its existing names. No new
wire fields, geometry mutation or polygon gesture has been enabled in this step.
The former toolset implementation file is removed; the algorithm is compiled once
under profiles/nwn1. Formatting and diff checks pass. Graphical checks were not run.

### Bounded placement geometry (Tier 2 extension of admitted drops)

Input: 1..4 source-order poses, each optionally carrying 3..1024 finite local-space
polygon points. Empty means retain blueprint geometry, never clear it. Output:
profile-approved detached geometry captured into the existing source-preserving
membership archive; compact journal, UUIDs, inverse membership and recovery stay
unchanged. Native JSON already represents components.geometry as [x,y,z] rows.
The current client stores at most 1024 world points and derives a root/locals;
wire coordinates are local so the existing pose transform remains authoritative.

Protocol RNWI v12 is selected only when any pose supplies points; each v11 pose
is followed by u32 count and count triples. Pose-only requests retain identical
v11 bytes/digests. Decoder rejects malformed counts, nonfinite values, truncation,
wrong kinds and noncanonical empty v12. Existing 64 KiB frame/4 MiB canonical
operation bounds remain. Generic transport knows bounded polygons, not NWN types,
tile widths or topology policy. Each cold pose gains one vector header; worst-case
point payload is 4*1024*12 bytes plus headers, paid per pending client/server request.

Host maps source-order point spans to its owned preview roots, preflights all rows,
sets only those detached components before selected-profile placement, and captures
their final points into the matching sorted archives before encoding. Failure
consumes/releases the preview and preserves output/native Area membership. NWN
rejects region geometry on other object kinds and validates transformed footprints
through its shared insertion policy. Other profiles retain their own semantics.
No new live identity, durable opcode, editor widget protocol or full-file save.

Files: workspace_intents codec/types/tests, workspace_insertions preparation and
graph tests, workspace_authoring span wiring, NWN preparation guard. Build and
verify wire compatibility, malformed/batch atomic rejection, source-order mapping,
preserved extensions and consumed-preview cleanup before enabling UI point input.
The next step connects existing click/close polygon controls to this contract.

Checkpoint verification (2026-11-19): workspace target and transport test binaries
built at `-j2`. All **82 tests pass** in
`tmp/server-client-verification/placement-checkpoint`: intent/history adapters (64),
placement archive preparation (1), region policy (2), placement profile (4),
placement source host (6), placement peer (2), creation recovery (2), and two-client
scene updates (1). Formatting and diff checks pass. Polygon wire and archive
coverage is included; recovery and two-client cases still use pose-only drops.
Client polygon gesture wiring and graphical/GPU acceptance remain unverified and
unfinished. This checkpoint does not mark the full editing plan complete.

### Connected polygon controls (Tier 2 continuation, 2026-11-19)

Patterns/conventions: client_application_release.cpp:152 and
client_application_pointer.cpp:76 already implement drag-to-start, click-to-append,
double-click-to-close and right-click cancellation. area_object_editor_runtime.cpp:607
uses the shared NWN region validator but requires native Area lookup. Reuse the
controls and validator with BrowserAreaPresentation.scene_source dimensions;
never create client-native objects. The existing renderer region overlay accepts
world-point spans independently of native geometry.

Architecture/component map: modify client_application_placement.cpp and release
routing only. Owner-thread input transforms <=1024 world points into the existing
root-plus-local-points geometry and one v12 pose. Gesture state owns points until
submission/cancellation; the queued intent owns its copy thereafter. Empty/missing
area data, invalid paths and failed ray projection reject visibly; disconnected,
expired or replaced preview authority cancels. The server repeats admission.
Reuse preview capture but skip blueprint ghost asset installation for drawn regions:
the outline itself is the prospective geometry. Ordinary placement remains unchanged.

Cost on Linux/Windows desktop CPU: bounded O(n squared) existing polygon validation
on pointer updates, O(n) conversion/copy at close, <=1024 point storage plus candidate
scratch. No measured latency claim. ASSUMPTION: existing surface raycasts and overlay
work in the received scene — compilation/CPU evidence cannot prove graphical input.
The singleton active pointer gesture is not a batch API; polygon data and network
poses remain batch transforms. No new protocol or native resource acquisition.

Build sequence: wire received dimensions/outline and completion; build client at
-j2; run geometry/protocol/recovery regressions; record graphical acceptance as open.
Done for this step means connected controls queue bounded authored points with
identity orientation/unit scale (world shape preserved), clear overlay on cancellation
or submission, and preserve pose-only placement. Full GUI acceptance remains gated.

Implementation/verification: connected region release now starts the existing
click/double-click controls. The outline reads received dimensions, while closure
converts world points through the shared polygon helper and queues one v12 pose.
No client-native blueprint or ghost model is acquired for drawn regions. Cancellation
clears the outline and cancels the retained server preview. The completion cursor
returns to an arrow while admission is pending.

Client and transport binaries build at `-j2`. **139 headless tests pass** in
`tmp/server-client-verification/placement-region-controls`: recovery 2, two-client
scene 1, adapters 64, drop preparation 1, region policy 2, placement profile 4,
preview receiver 5 and client authoring 60. The real-client crash-recovery case
now sends polygon points and compares recovered native JSON through subsequent
boots. Its permissive custom profile allows Item geometry deliberately, proving
that NWN region-kind policy has not entered transport/persistence. Two-client
presentation still covers pose-only drops. No mouse/outline/GPU runtime acceptance
is claimed; no GUI was launched. Existing transport-test compiler warnings remain.

### Prospective door hooks (Tier 2 continuation, 2026-11-19)

Patterns: nwn1/doors.smalls:197 publishes DoorState.appearance into visual state;
workspace_views.cpp:196 already copies that appearance into received previews.
area_door_hooks.hpp supplies borrowed tile/SET/door-position snapshot construction
and nearest-compatible-unoccupied lookup. browser_tile_edits.cpp already uses
that builder with received objects. received_area_tile_grid fences the installed
snapshot and caches the complete SET; authoritative area updates cancel placement.

Decision: reuse those inputs without new wire data or native client objects.
Extract the script appearance mapping so native-object and received-appearance
callers share profile policy. Add a bounded batch adapter in the NWN profile
(<=4 appearances -> aligned hook types; atomic outputs, reject negative values,
size mismatch or unavailable script). Cache its single-row result and the hook
snapshot for the gesture; each pointer update searches the existing nine-tile
neighborhood. Final server admission still recomputes occupancy and pose.

Files/components: nwn1/doors.smalls shared mapping; nwn1/area_door_hooks.hpp/.cpp
batch adapter; client_application_placement.cpp cached received-hook setup and
snapped ghost/drop pose; server_profile_displays.cpp profile/received-data tests.
Existing unique_ptr snapshot ownership follows gesture lifetime, not a pointer-heavy
hot loop: lookup traverses contiguous tile offsets/hooks. Cost is one initial
area-object scan and hook build plus one profile call for the current one-source
UI; each move uses existing neighborhood lookup. No speed claim without timing.

Simplification: no query/reply, new replication kind, model-name inference, repeated
VM call per frame or second snapping algorithm. Invalid/unavailable hooks reject
placement visibly; the server remains authoritative when another peer intervenes.
Build client and focused targets at -j2, test native/received mapping agreement,
late invalid batch atomicity and hook occupancy. GPU/pointer acceptance stays open.

Implementation and verification: the client resolves received appearance through
the shared NWN script mapping once, builds hooks from the received Area/installed
SET and caches them for the gesture. Ghost position/orientation and submitted pose
use the same nearest free compatible hook. No hook removes the ghost; re-entering
an available neighborhood reacquires the ghost through existing asset caches.
This rare transition pays scene preparation again rather than maintaining a second
hidden-ghost state. Area updates already cancel placement and invalidate the cache.
Invalid release reports the hook diagnostic. Final host occupancy checks remain.

Client and workspace-target binaries build at `-j2`; **87 tests pass** in
`tmp/server-client-verification/placement-door-preview` (placement profile 5,
duplicate profile 15, region policy 2, drop preparation 1, adapters/history 64).
New coverage checks generic/typed mappings, received-only hook construction,
occupied typed-hook rejection with a remaining free generic alternative, empty
batches, size limits, and unchanged output after invalid later input. Formatting
and diff checks pass. The existing protocol is unchanged. Graphical ghost motion,
pointer release and two-GUI-client acceptance were not run; no GPU was launched.

### Received-region lifecycle acceptance (2026-11-19)

Tier 1 test extension of the Tier 2 placement contract. The current real-client
recovery case carries points on an Item under a permissive profile, but Items do
not emit toolset polygon overlays; the two-client case carries no points. Neither
proves a newly drawn region's outline is replicated. Reuse the child-server
creation fixture with an actual Trigger blueprint and authored local triangle.
Check exact points in both installed snapshots after placement/redo, absence on
undo, stable scenes/cameras, no native client allocation, retained source bytes,
and a separate crash/restart/native-JSON comparison. Keep the existing item cases.
The fixture's custom profile isolates transport/history/presentation; separate NWN
policy tests remain required. This is bounded test data (one baseline item, one
inserted region, two CPU viewers); no new production machinery or GPU launch.

Verification: **5 tests pass** in
`tmp/server-client-verification/placement-region-lifecycle-final` (two new region
cases, two existing item/duplicate recovery cases, existing item two-client case).
The trigger fixture declares its own persistent region propset; the original
Item-only profile remains unchanged for other tests. Both installed snapshots
retain the exact authored points on placement/redo and remove them on undo.
Both CPU scenes create/remove/restore the region's debug-geometry range with the
accepted root position, retaining scene pointers, generations and cameras, without
new native client objects or authored CAF downloads. Crash recovery compares full
native JSON through recovery, clean shutdown and another boot; source blueprint
and module bytes remain unchanged. Build at -j2, formatting and diff checks pass.
This verifies received-region data and CPU scene installation, not SDL gestures
or GPU rasterization. NWN topology/admission remains covered separately.
