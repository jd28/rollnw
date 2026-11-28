> Retained topic requirements; historical rollout/status statements are not current acceptance.
> Current status and priorities: [server-client plan](server-client-plan.md).

<a id="server-command-routing"></a>

<a id="legacy-retained-record-server-command-routing"></a>

### Retained record: server-command-routing

<a id="legacy-server-commands-content-ownership-and-the-shared-vault"></a>

# Server commands, content ownership, and the shared vault

Status: equipment slice implemented and locally verified, 2026-10-25. The first durable
graphical path is tracked in [equipment collaboration](server-client-evidence/server-equipment-collaboration.md#server-equipment-collaboration).
Always-saved equipment edits, conditional client history, and active-tab presence
have implementation and tests. Content sync, general command coverage, preview
instances, and vaults remain pending; this document describes their boundaries.
Parent: [server architecture](rollnw-server-live-world-architecture.md#rollnw-server-live-world-architecture).

The [editor protocol migration plan](server-editor-protocol-migration.md#server-editor-protocol-migration) owns
the next steps for complete project persistence and all existing authoring paths.
This document retains the initial equipment scope and wider server boundaries;
its fixed-import prototype is not the general workspace storage design.

<a id="legacy-framing-and-plan"></a>

## Framing and plan

1. Keep the existing command bus as the UI entry point. Make authoritative
   commands independent of the authority's location, using explicit data requests
   and asynchronous completion. Scope the first implementation to equipment.
2. Inspect real callers and storage before choosing boundaries. The current bus
   is synchronous; typed mutations also bypass it through ToolsetBackend. Module
   loading and editor saving currently operate on local files and native objects.
3. Account for serialization, pending-request memory, network latency, cold file
   I/O and durable commit latency separately. No performance gain is asserted.
4. Register execution destinations explicitly; lower client intent into owned
   typed batches; validate and durably commit authored changes at the authority;
   return results and push accepted changes. Keep presentation context local.
5. Reuse the bus, native transforms, equipment protocol and subscriptions. Avoid
   a second command registry/framework, general RPC/reflection, and a wholesale
   rewrite of existing client handlers.
6. Prove one durable equipment edit, stable workspace identity and request-result
   recovery across restart. Connect that operation to the command bus and prove
   two observers, conflicts, delayed replies and reconnect on local/remote hosts.
7. Verify boundaries and failure outcomes before generalizing to file publication
   and vault operations. Exact wire schemas and limits accompany each implemented
   operation; the destination does not accept arbitrary client handler names.

<a id="legacy-observed-patterns-and-data"></a>

## Observed patterns and data

- [command_bus.hpp](../tools/client/command_bus.hpp): CommandInvocation contains
  a command ID and typed arguments. CommandContext contains a WorkspaceState
  pointer, native ObjectHandle, selection and presentation state. CommandResult
  includes prompts, filesystem paths and shared undo callbacks. Those are local
  objects, not a wire schema.
- [CommandBus::execute](../tools/client/command_bus.cpp:153) invokes a handler
  synchronously and immediately pushes successful undo actions into the workspace.
- [ToolsetBackend](../tools/client/toolset_backend.cpp:4460) directly submits
  placement, transforms, tile and inventory edit batches as well as dispatching
  named commands. Networking execute() alone would miss these mutations.
- [Workspace undo](../tools/client/workspace.cpp:411) executes captured functions.
  Keep local presentation undo where appropriate; authoritative undo must become
  a request referring to a previously accepted operation.
- [Workspace saving](../tools/client/object_document.cpp:107) serializes live
  objects to project paths. [ResourceManifest](../lib/nw/resources/ResourceManifest.hpp)
  describes container roots/precedence, not immutable resource digests.
- [StaticDirectory](../lib/nw/resources/StaticDirectory.cpp:40) reads resource bytes
  from filesystem paths on demand. A revision label over a mutable directory is
  therefore insufficient to capture a stable preview or running-world revision.
- [Server equipment requests](../lib/nw/server/world.hpp) already carry world,
  request sequence, grant generation, target, expected revision and up to 18
  changes. The transport bounds messages at 64 KiB and receives at 64 per pump.
  Receipts are bounded and session-local; they do not survive restart/re-admission.
- Local fixtures: seven BIC files total 293,779 bytes (17,722..54,272 each),
  DockerDemo.mod 29,623 bytes, transforms.mod 35,297 bytes, and module_as_dir
  24 files / 151,343 bytes. These demonstrate shapes, not production distributions
  or capacity. The existing Player serializer is a candidate payload adapter,
  not a persistent ownership/transaction protocol.

Platform: current Linux headless host, process-global kernel, direct GNS sessions,
local filesystem and optional local renderer contention. Other deployments and
storage/network budgets are unmeasured. Resource lookups are synchronous today;
network fetches cannot be inserted into rendering-time demand() without a loading
boundary. Threading must respect the existing kernel owner.

ASSUMPTION: frequent editor interactions are small property/inventory/transform
changes, while resource replacement and vault transfer are cold — affects queue
separation and batch representation. Measure actual rates before tuning.

<a id="legacy-command-routing-decision"></a>

## Command routing decision

Keep one user-facing command mechanism. A registered command explicitly declares
local presentation execution or submission to the selected authority. Existing
scope/category/name prefixes do not establish routing or permissions. Server
registrations independently define allowed operations and caller permissions.

Local UI work, such as object.inventory.open, camera controls and prompts, stays
local. Workspace mutations go to the edit authority; gameplay actions go to the
running instance; roster/ownership operations go to group authority. These are
data owners, not a requirement to deploy four new services.

The client resolves selection into explicit target IDs before submission. It
retains tab/context metadata locally, keyed by request identity. A networked
command returns submitted/pending first; completion updates its pending row and
presentation when the authoritative result arrives. Queue-full rejects before
submission. Delayed results must not target a newly selected document by accident.
Success and undo registration occur after the applicable authoritative outcome,
not when send succeeds. Local presentation-only handlers can stay synchronous.

Typed backend mutation methods feed this same submission boundary. Preserve
typed batches for tiles, transforms and equipment; do not round-trip arrays or
coordinates through command-line strings. Keep wire encoding explicit and
versioned. Do not serialize CommandContext, CommandResult, callbacks or native
handles, or introduce a giant universal variant containing every future command.

A local graphical session can launch an ordinary host process and connect over
loopback; a remote session connects to its admitted endpoint. Both use the same
authority/protocol. This fits the current process-global kernel and avoids
requiring an embedded multi-world kernel just to support local hosting.

<a id="legacy-always-saved-workspace-contract"></a>

## Always-saved workspace contract

Decision: the edit server owns the persistent current workspace. An accepted
authoritative edit is durable; there is no separate user Save step needed to make
it survive restart. The client holds subscribed state, cached assets and clearly
pending intent. Server-backed dirty tabs become pending/conflicted operations;
this does not claim that the existing local-file editor has already migrated.

The commit path is: validate permissions and expected revisions -> prepare owned
authored state changes -> durably commit changes, new revisions and the correlated
request result together -> publish the committed view and acknowledge success.
Persist resulting authored changes, not just UI command names or native handles.
Recovery must not re-execute arbitrary UI handlers or gameplay callbacks.

Input is a batch of explicit persistent target IDs, expected revisions, stable
request identities and typed authored changes. Storage owns prepared bytes until
commit completes. The edit owner publishes only committed batches in sequence;
requests with stale revisions reject. Multiple requests may share a storage
transaction while retaining their individual atomicity/outcomes. Conflicting
requests are ordered and revalidated, not independently prepared against stale
state. Count one uses this same path. No storage worker mutates kernel objects.

The successful output is a correlated durable outcome plus committed revision
and subscribed changes. Failed validation or storage does not publish success;
an uncertain storage outcome requires recovery before further conflicting work.
Pending previews/drag motion may be coalesced and shown immediately, but are not
accepted workspace changes. A completed user edit enters the durable command path.

Store request identity, payload identity and result in the same commit as its
effects. If commit succeeds but the connection fails before reply, reconnect can
recover the original outcome without applying the change twice. Retention and
expired-retry rules must be bounded and explicit. The current session-local
receipt ring is insufficient for this promise.

Undo is another validated, durable edit, with conditional preconditions against
current state. It does not delete history or reverse someone else's later work
unconditionally. Publish chooses a revision for live use; Export materializes
module/project files; Preview pins a committed workspace revision. A preview
request that depends on pending edits waits for their outcome before choosing its
revision. Further editing cannot mutate that pinned input.

Cost on the current host is serialization of affected authored data, retained
pending bytes, durable storage writes and commit latency before acknowledgement.
Batch/group commits can amortize storage work; batching adds queueing latency and
must be measured. A small durable change record need not rebuild an entire module
archive. Files can be materialized from committed state after acknowledgement;
the durable records and referenced blobs must already be recoverable then.
Simplification removes manual-save state and independently writable client copies.
One storage owner and bounded queues suffice for the initial implementation.

This contract applies to completed authoring edits and successful vault commits.
Gameplay simulation remains in memory between its explicitly defined durable
boundaries. Movement frames, hover and presence are not individually declared
durable by this decision. Gameplay checkpoint loss bounds and inventory/world
transaction scope remain separate implementation gates below.

<a id="legacy-first-batch-transform-contract"></a>

## First batch transform contract

The following is the existing equipment transport/authority proof to reuse. Its
committed flag currently means an in-memory commit, not a durable save. The
always-saved path adds persistent identity and the commit boundary above before
this operation can be presented as saved or successfully accepted authoring.

Input: an owned batch of current EquipmentRequest value records plus trusted
session indices; each assignment contains 1..18 bounded slot changes. Resolve
client object references to server-issued IDs scoped by the current incarnation.
One invocation uses the same batch path with count one.

Owner/lifetime: the submission queue owns request bytes until consumed; the
world owner validates and mutates. No UI/native pointer crosses the boundary.
Pending client rows contain request identity and local presentation IDs only.

Output: one correlated EquipmentResult per request, followed by authorized
equipment views after new commits. Preserve world sequence, revision, committed
and replayed flags. Current conditional restore is a prototype of server-side
validation, not the final location of each user's undo/redo history.
Conflicts reject and refresh the affected view; they do not silently overwrite it.

Errors: malformed schema/count/slot/IDs reject; wrong world, stale grant/revision,
unauthorized scope, expired history and queue capacity return explicit outcomes.
A timeout is an unknown outcome. Same-session exact retry can use retained
receipts; reconnect must resnapshot/reconcile and cannot blindly replay under a
new grant. Durable cross-session idempotency must be added for the always-saved
path; the existing proof alone does not provide it.

Cost: cold command lookup, typed validation/serialization, network delivery and
O(pending request payload bytes) retained storage. Pending/result tables use
indices and bounded storage. Existing registry std::function handlers remain
local cold dispatch; no new pointer-heavy per-frame path is proposed. Authoritative
mutations stay on their owner; workers may hash/encode owned immutable batches.

<a id="legacy-personal-undoredo-and-tab-presence"></a>

## Personal undo/redo and tab presence

The client owns its workspace/document undo and redo stacks, including labels,
grouping and typed forward/inverse data for its own accepted operations. This
extends the existing per-tab stacks. Other editors' accepted changes update the
view without entering this client's history. Client entries use persistent target
IDs, accepted operation IDs and revision/precondition data, not native snapshots
or closures as network payloads. Initial history is client-session state;
recovering it after closing the application is a separate feature. Accepted
workspace changes remain durable regardless of whether that history is retained.

Undo submits a compensating typed command through the same permission, conflict
and durable-commit path. The server prepares/validates its effects from current
state; client-supplied inverse data cannot bypass normal mutation rules. The
server retains durable state and request outcomes for recovery/idempotency, but
does not need an independently managed UI undo stack for every editor. A pending
undo/redo entry changes stacks only after confirmed success. Failure preserves
the entry with an explicit outcome; timeout remains pending reconciliation.
Successful undo provides the new preconditions for redo. A new local edit clears
its applicable redo branch; remote edits are checked for conflicts rather than
unconditionally clearing every redo entry.

Reversal targets the affected fields/components and their actual dependencies.
For example, undoing one's position change can preserve another editor's rename;
a later position change conflicts and must not be silently overwritten. Coupled
equipment/inventory edits require atomic slot, item-owner and pack-placement
validation, including exact coordinates. The current server proof guards the
whole equipment/inventory snapshot and retains only one reversal per session;
it has neither general client-owned remote history nor independent-field undo.
Reuse native prepare/apply validation, with explicit inverse payloads, as these
operations migrate. No generalized collaborative rebase is required initially.

Cost: client memory grows with retained typed change payloads and must be bounded.
Server work is ordinary command validation plus durable commit. Large deletion
inverses and history eviction require explicit limits before implementation.

Tab presence is a separate transient protocol. The requested presentation is a
small eye beside the tab title when other editors are viewing that document,
with a count for multiple people and a hover tooltip listing their display names.
Exclude the current user and deduplicate multiple sessions belonging to one
person. Presence is informational and confers no edit lock or permission.

Proposed initial meaning: the active document tab of each connected editor;
merely leaving a document open in a background tab does not advertise viewing.
Track a persistent workspace/document identity, not a local tab string or path.
The server authenticates the session and authorizes the target; it supplies viewer
identity, so a client cannot claim to be another user. Deliver presence only to
callers authorized to view that document. Clear it on tab closure, disconnect,
access revocation, or bounded expiry; reconnect supplies a fresh presence view.

Batch contract: authenticated session indices plus active document IDs -> updated
presence rows and authorized viewer deltas. A null document clears presence;
unknown/forbidden documents reject. The owner retains at most one active target
per connected session. Clients map viewer rows into their existing tab markup;
no server-side DOM pointers or client filenames are needed. Activity updates can
be coalesced, with liveness refresh separate from content edits. No durable journal
write, workspace revision change or undo entry results from looking at a tab.

Cost: O(connected sessions) transient rows, changed-view notifications and tab
refresh work. Reuse the workspace tab strip and icon styling; do not add cursor
streaming or per-frame polling to implement this indicator. Verification must
cover two viewers, tab switching, duplicate-user sessions, disconnect/expiry and
permission filtering. History tests must cover independent versus conflicting
edits, redo, delayed outcomes, exact inventory placement and reconnect. These
remain planned behaviors, not current collaborative UI capabilities.

<a id="legacy-content-and-vault-ownership-behind-the-commands"></a>

## Content and vault ownership behind the commands

| Data | Owner and lifecycle | How clients/member servers use it |
| --- | --- | --- |
| Editable workspace | One edit owner; accepted changes durably committed, ordered and revision checked | Clients hold views, caches and pending local intent; commands change authority |
| Captured content revision | Immutable resource bytes plus ordered dependency identities/precedence | Instances pin revisions; clients cache authorized resources by digest |
| Running world | One instance owns mutable entities, clock and area state | Inputs and subscribed views; new instances get independent mutable state |
| Character vault | One group authority owns persistent IDs, revisions and active ownership | Members request rosters, checkpoints and explicit transfers; no independent writable vault copies |

For standalone hosting, local workspace/vault ownership may be colocated in the
host. In a group, the main process may colocate directory/admission and the vault.
Content byte transfer stays outside its ordinary admission/gameplay forwarding
path. Same-machine instances share immutable content files; each retains its own
mutable world and kernel state. Other machines fetch missing verified resources.

Resource replacement is an upload followed by a revision-checked commit command.
Large bytes use bounded, paced transfer storage; commands refer to verified
uploaded content. The existing small-command queue must not accumulate entire
asset files. The first sync implementation can copy whole changed resources;
binary deltas, peer-to-peer distribution and an offline compiler are unnecessary.
Costs are first-load indexing, hashing changed bytes, transfer bytes, retained
revision storage, and runtime conversion. Dependency resolution must be pinned;
ambient local override directories cannot silently change the declared revision.

Editable files cannot be shared as immutable snapshots merely by hard-linking
them. Capture owned bytes from committed workspace state, including changes not
yet exported or published, before publishing a
complete revision. Current synchronous resource readers can consume a materialized
local revision; network loading is staged outside frame/owner mutation loops.
Editor source access and gameplay asset access use distinct authorized views.

Vault writes are authenticated member commands, with expected character revision
and active owner epoch. The client may request permitted roster/create/join work;
it cannot submit arbitrary authoritative character saves. A portal reserves a
compatible destination, freezes the source, durably commits snapshot plus owner
change, and activates the destination under the new epoch. Unknown outcomes
require reconciliation. No automatic takeover is claimed without fencing/recovery.

Persistent authoring/object/item/character IDs must be distinguished from file
paths, resource names/digests, and incarnation-scoped runtime IDs. Resource names
need declared package/rules context across different modules; identical names
cannot establish compatible item definitions. A content hash identifies bytes,
not a particular owned item.

<a id="legacy-implementation-map-and-verification-gates"></a>

## Implementation map and verification gates

1. Define stable workspace/target IDs and durable request outcomes for one
   equipment operation. Reuse existing validation/serializers behind a prepared
   state/commit boundary, and prove acknowledged changes survive restart.
2. Extend command registration/completion in tools/client/command_bus.* only as
   needed for one remote equipment operation. Route its workbench/backend caller
   into existing lib/nw/server request/results and subscribed views. Keep UI
   adapters client-side and authoritative transforms in the library.
3. Prove two graphical editors, correlated delayed replies, permission/conflict
   rejection, conditional undo and reconnect against the same request path on a
   local host and separate endpoint. Measure command-to-authoritative-view latency
   and pending bytes; no capacity threshold is established by the tiny fixtures.
   Inject storage failure before commit and interruption after commit but before
   reply: no false success, no partial accepted edit, and no duplicate mutation on
   recovery/retry. Rebuild subscribed views using persistent identities.
4. Capture a revision and launch an isolated preview from committed state; verify
   ongoing edits cannot change it. Add missing-resource transfer around that same
   revision protocol rather than creating a second project representation.
5. Implement group character records/ownership and test same/different-module
   transfer with disconnects/crashes at every ownership transition.

<a id="legacy-open-decisions-implementation-gates"></a>

## Open decisions (implementation gates)

- Workspace storage/recovery: always-saved acceptance is decided above. Choose
  the minimal schema/backend, blob durability ordering, bounded commit batching
  and recovery procedure. Prove process interruption and required storage-failure
  behavior before claiming the contract implemented. Existing rename-based file
  helpers alone do not establish this multi-record durability contract.
- Persistent identity/import: define IDs for documents, placed objects and item
  instances, rename/import behavior, native mappings and operation-ID retention.
  Current runtime EntityId and per-session receipts are insufficient for restart.
- Vault transaction scope: character checkpoints alone do not prevent duplicates
  after trades, ground-item pickup, or rollback of an older world checkpoint.
  Specify atomic affected-record/ownership commits and world recovery before
  claiming durable inventory transfers. This is distinct from portal admission.
- Specify checkpoint loss bounds, reservation/transfer recovery, content/rules
  compatibility and explicit module-state portability. Do not serialize VM stacks
  or assume recorded command names alone establish deterministic replay.
- Bound pending requests, bulk-transfer bytes/disk usage, snapshot retention and
  digest/canonical manifest formats before implementing their wire/storage paths.
- Bound client inverse history, define large-deletion inverse payloads and history
  eviction, and choose presence liveness/expiry intervals. Personal stack ownership
  and the tab eye are selected behavior; server validation and privacy scopes stay
  mandatory when these protocols are implemented.

Planning self-check: existing call sites and real fixtures inspected; owners,
batch shapes, lifetime, error paths and costs stated. Reuse removed a second
command framework and duplicate local/remote execution behavior. Runtime conversion
and owner-thread mutation remain. Open choices are recorded here locally. This
document was checked against source and links; no implementation tests or
performance claims result from this architecture pass.
