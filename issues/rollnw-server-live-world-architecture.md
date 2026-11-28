> Retained topic requirements; historical rollout/status statements are not current acceptance.
> Current status and priorities: [server-client plan](server-client-plan.md).

<a id="rollnw-server-live-world-architecture"></a>

<a id="legacy-retained-record-rollnw-server-live-world-architecture"></a>

### Retained record: rollnw-server-live-world-architecture

<a id="legacy-rollnw--server-connected-persistent-worlds-and-instanced-co-op"></a>

# rollnw | server: connected persistent worlds and instanced co-op

Status: working architecture plan, updated 2026-10-25. Tier 2.
Branch: server; implementation started from 52c89542d.
Only the verified checkpoint below describes implemented behavior. All other
sections describe requirements, proposed contracts, or measurement gates.

<a id="legacy-architecture-decision-3"></a>

## Architecture Decision

Build a PW/server group with shared players and characters, containing multiple
running module instances. Each module instance owns its simulation and contains
one or more runtime area instances. Every simulation instance runs entirely in
one process on one machine; the group can connect processes on one or several
machines.

The group's main server brokers connections. A client authenticates there and
receives admission to a specific edit or game instance, then connects directly
to that instance. The main server owns group authority and the directory; it
does not relay ordinary editing or gameplay traffic.

Implementation starts with collaborative Edit mode: two editor clients join
the same authoritative workspace through the broker and observe accepted changes.
That workspace is always saved: successful acceptance means the authored change
and its request outcome are durably committed. Publish/export are separate actions.
Shared characters and portals remain required for the first playable milestone.

The group must support these configurations from the first playable milestone:

| Configuration | Purpose |
| --- | --- |
| Different modules | Connected regions or adventures in one PW |
| Multiple instances of the same module | Additional capacity for the same PW |
| Both together | Additional copies of busy content alongside distinct regions |

Characters created through any member server are available through the group.
Players travel through portals without manual character export/import or choosing
network endpoints. The initial proof must exercise both same-module and
different-module travel. This is foundational scope, not a deferred cloud feature.

A group provides a common community, character roster, and admission directory.
It does not make every member process jointly simulate a frame. Multiple copies
of a module have separate NPCs, combat, and area state. Specific PW-wide data
belongs to explicit group records; there is no automatically shared mutable
script heap.

Arelith is the user-facing reference: its documentation describes connected
servers forming one world, automatic travel at server boundaries, and access
to the character vault through different servers. That establishes the desired
experience, not evidence about its internal storage or transfer protocol.
[Arelith overview](https://nwnarelith.com/news-list/how-get-started-arelith),
[connection guide](https://wiki.nwnarelith.com/Connecting).

<a id="legacy-identity-and-ownership"></a>

### Identity and ownership

| Unit | Meaning and owner |
| --- | --- |
| Group | Trusted connected PW/community; owns players, characters, admission, and durable character records |
| Module identity + revision | Authored content; multiple running instances may use the same revision |
| Module instance | One simulation, clock, and module state, initially one process |
| Area template | Content used to instantiate an area; not a runtime destination identity |
| Area instance | Runtime mutation/scheduling shard inside a module instance |
| Player | Group identity with authorized characters and roles |
| Character | Group-issued persistent identity; one active simulation owner |
| Runtime entity | Existing incarnation-scoped EntityId mapped to a native object |
| Group session | Authenticated player identity used for discovery and admission |
| Instance connection/session | Direct client connection with destination-scoped grants; not a world or character |

The existing server World structure represents a module instance in this plan.
Its incarnation and exported EntityId are runtime identities, not persistent
character IDs. Native ObjectHandle values must not become cross-process IDs.
A persistent character maps to a new local entity when admitted elsewhere.

The word server may mean an operating process or a hosting machine in UI.
Protocols must identify a specific module instance and incarnation. A machine
can run several such processes; it is not itself a simulation ownership unit.

Local single-player starts the same authority locally. Co-op adds authorized
connections to it. A dedicated deployment keeps it running independently of
clients. A group of one module instance is the ordinary small case. Local play
must not require an externally operated account or discovery service.

<a id="legacy-framing-and-short-plan"></a>

## Framing and short plan

1. Frame: replace preview-owned gameplay with authoritative simulation that
   supports local play, co-op, connected PWs, collaborative editing, and isolated
   previews. Prove a small connected experience before adding broad gameplay.
2. Get the data: use existing equipment/actions/navigation/Smalls code and real
   module fixtures. Player traffic, AI distributions, and deployment capacity
   remain unmeasured. Keep synthetic workload inputs explicitly labeled.
3. State the cost: separate simulation critical-path time, group persistence and
   handoff latency, network bytes, worker overhead, and per-instance memory.
4. Design: bounded authenticated requests -> authoritative transforms -> ordered
   outcomes and subscribed views. Group ownership crosses processes; area
   ownership divides work inside one process.
5. Simplify: retain runtime asset conversion, native batch operations, GNS, and
   existing stores. Establish a serial baseline before concurrent mutable area
   execution. Use one group authority, without distributed database machinery.
6. Define done: first, two clients join through the broker and collaborate in
   Edit mode. Then prove isolated previews, shared characters and safe portaling
   between module instances. Measured serial workloads establish whether the
   tick/capacity targets are feasible.
7. Verify: correctness and failure-injection tests precede load claims. Reject
   speculative concurrency changes that do not improve the measured workload.

Scope boundary: no simultaneous simulation of one area across processes, live
process migration, transactions spanning arbitrary world simulation state, mandatory
offline compiler, custom job runtime, or platform-wide matchmaking in this slice.
Plan B for expensive parallel scripting is serial area mutation with measured
pure computation on workers; group/portal support remains required either way.

<a id="legacy-patterns--conventions-found-7"></a>

## Patterns & Conventions Found

- [World authority](../lib/nw/server/world.hpp) already has indexed runtime IDs,
  flat equipment requests/results, grant generations, revisions, bounded retry
  receipts, and a single owner. Extend this boundary rather than create another
  equipment/rules implementation.
- [GNS transport](../lib/nw/server/transport_gns.hpp) currently binds directly
  to one World. Direct-development credentials and broker-redeemed edit tickets
  both use the existing scoped grant path. The headless broker now separates
  group admission from the destination's direct client session. The graphical
  workbench now connects directly for durable equipment/pack editing, personal
  undo, and tab presence; see [the bounded editing slice](server-client-evidence/server-equipment-collaboration.md#server-equipment-collaboration).
  Graphical broker login and public authentication remain work to do.
- [Equipment changes](../lib/nw/objects/equipment_changes.hpp) and
  [item transfers](../lib/nw/objects/item_transfers.hpp) provide native validation
  and batch publication. Smalls NWN1 rules implement gameplay eligibility and
  callbacks; authoring and gameplay admission remain different policies.
- [Gameplay actions](../lib/nw/gameplay/actions.hpp) have explicit action state
  and batch prepare/complete paths. Their timing is currently 60 Hz. The preview
  loop also uses 60 Hz and caps catchup; neither establishes server timing.
- [ObjectManager](../lib/nw/objects/ObjectManager.cpp) can allocate and load areas.
  [Area](../lib/nw/objects/Area.cpp) owns member lifecycle; existing module loading
  is not a complete runtime create/transfer/retire service.
- [Kernel](../lib/nw/kernel/Kernel.hpp) has process-global services and one loaded
  module. Separate processes are the smallest current isolation boundary for
  module instances and previews.
- [VirtualMachine](../lib/nw/smalls/VirtualMachine.cpp) reaches the global Runtime.
  Runtime owns mutable heap/GC/module/binding/propset state. BytecodeModule also
  contains globals and mutable bindings; the whole object is not immutable code.
  Several native getters allocate or create spatial state.
- Combat auto-attack state and dice RNG currently use thread-local state.
  Scheduling an actor on another worker cannot silently change its combat state
  or random sequence.
- [NavWorld](../lib/nw/nav/NavWorld.cpp) queries reuse mutable search scratch.
  Tile rebuilding already distributes independent payload builds over up to four
  threads, then publishes to Detour serially. Reuse this split; avoid nested
  worker pools when a server executor is introduced.
- Taskflow 4.1.0 is vendored and used by renderer batches. Its executor,
  partitioners, and strict SPSC ring are available; they do not make kernel
  mutation thread-safe. Existing SQLite and serializers are reuse candidates for
  durable group records, not a reason to design a general storage framework.

Follow flat records, spans, explicit status values, indices, snake_case, existing
clang-format, and plain C-style C++. Existing native pools and services remain
behind narrow adapters; no broad style or ownership rewrite is authorized here.

<a id="legacy-real-data-platform-and-assumptions"></a>

## Real data, platform, and assumptions

Observed development platform: Linux x86-64 Ryzen AI 9 HX 370, 12 physical cores /
24 logical CPUs, 24 MiB aggregate L3 in two cache instances. Cache locality,
uneven worker completion, and competition with a local renderer matter.
Deployment machines and their memory budgets are not established. No affinity
policy or worker count is tied to this CPU.

Observed inputs include pl_agent_001.utc.json (5,513 bytes), drorry.utc.json
(5,695 bytes), DockerDemo.mod, and transforms.mod. Creature data includes
component/propset sections, equipment, and inventory; these fixtures are not a
representative AI or network load trace.

| Data | Shape / range | Stability and access |
| --- | --- | --- |
| Equipment commands | Current fixed records, up to 18 slot rows, parallel results | Infrequent edits assumed; linear admission, indexed target lookup |
| Movement/actions | Actor-indexed commands and explicit phase state | Volatile; process due/input rows, not all content |
| Spatial/perception inputs | Positions, bounds, area membership, candidate indices | Hot per-tick/query arrays; avoid unrelated propsets |
| Module/content revision | Authored resources and dependency identifiers | Stable until explicit publication; pin while referenced |
| Character snapshot | Versioned progression, owned items/equipment, durable state | Admission, checkpoint, logout, and transfer; cold relative to simulation |
| Presence/subscriptions | Session, permissions, instance, interests, last sequence | Changed membership and delivery intervals; bounded retained history |

Current host startup bounds are 1,024 configured actors/sessions and 65,536
exported entities. These are admission/storage limits, not measured player
capacity. Current transport messages are bounded to 64 KiB, 64 messages per pump,
and 256 KiB queued per peer. Large character/content snapshots need explicit
bounded framing/chunking; do not silently increase all hot message records.

Agreed capacity target: approximately 256 active players per module instance.
It is not a measured result, an architectural limit, or a group population cap.

ASSUMPTION: 100 Hz simulation is an appropriate initial cadence — affects workload
ramps and tick budgets. It is not a required per-AI decision frequency.

ASSUMPTION: most input volume comes from movement and ordinary actions, while
equipment/edit/portal operations are less frequent — affects hot/cold separation.
Measure portal bursts, collaborative drags, and reconnects separately.

ASSUMPTION: one active world owner per character is acceptable — enables exclusive
admission and avoids merging divergent character histories.

ASSUMPTION: member modules agree on a character/rules schema and can resolve
persistent content references — affects automatic cross-module character access.
Validate compatibility when registering content/instances, not by stripping items
during travel.

ASSUMPTION: a single durable group authority is sufficient initially — affects
availability and operational simplicity. It is not queried by every AI tick.
Throughput, checkpoint cadence, recovery loss bounds, and storage size are open.

ASSUMPTION: a client can reach each advertised member instance directly — affects
deployment endpoints and cross-machine admission. Do not silently substitute a
gameplay relay when an endpoint is unreachable; fail admission visibly and keep
the source session valid until ownership handoff commits.

Unobserved AI cost is a first-order uncertainty. A faster Smalls interpreter is a
hypothesis; no equivalent NWScript-versus-Smalls gameplay measurement exists.
Interpreter throughput alone does not establish native, GC, perception, or path
cost. Measure the simplest serial system first.

<a id="legacy-component-design-and-data-flow"></a>

## Component Design and Data Flow

<a id="legacy-main-server-as-connection-broker"></a>

### Main server as connection broker

The input is an authenticated group player requesting admission to a registered
module instance/workspace. The output is a destination endpoint/identity and a
short-lived, destination-scoped admission ticket. The main server checks group
membership, current permissions, destination availability and content/protocol
compatibility. For gameplay, it also coordinates character ownership. Edit mode
admits an editor to a workspace without requiring a player character.

~~~text
Client -> Main server: authenticate, select destination, request admission
Main server -> Client: destination and admission ticket
Client <-> Edit/game server: direct session, edits/inputs, changes/state
Edit/game server <-> Main server: ticket redemption, grants, group operations
~~~

The destination authenticates as a registered group member and redeems the ticket
through the broker before exposing state or accepting operations. Redemption
binds the group player and granted scope to that instance connection; clients
cannot supply their own trusted identity or permissions. Tickets expire by wall
time, are scoped to the intended destination incarnation/admission attempt, and
cannot create another session through replay. Define idempotent redemption retries
and abandoned-admission cleanup before implementation. Forged, expired, revoked,
wrong-destination and conflicting replay attempts reject without creating grants.

The instance continues to validate grants, revisions and operation-specific rules
after admission. Revocation updates its existing grant generations; an initial
broker check does not authorize every subsequent edit or gameplay request.
Only explicit instance-registration authority may advertise destinations.

The main server is outside the ordinary client-to-instance data path. Its costs
are authentication/admission work, durable group operations, directory traffic
and connection setup round trips. The first headless implementation closes
broker-admitted edit sessions on member-link failure and requires fresh admission.
New admissions, transfers and durable group commits remain unavailable during a
broker outage. A policy allowing continued editing under previously issued grants
would require explicit revocation rules. Automatic broker failover and relay
deployment are not part of this slice.

Client assets and area state may still need loading when changing instances.
Automatic connection handoff is not a claim of zero interruption or zero latency.
Measure admission/transition latency separately from instance tick performance.

<a id="legacy-group-authority-and-automatic-character-access"></a>

### Group authority and automatic character access

The group owns player/character IDs, roster authorization, durable character
revisions, active owner epochs, and the instance/destination directory.
Character creation through any member server commits to this authority; the
result appears in authorized roster queries through other members. Group roster
access does not require proxying the player's gameplay traffic through the broker.

The active module instance owns local mutable character simulation. It publishes
bounded checkpoints and transfer snapshots to the group, outside the per-actor
hot loop. The group accepts writes only from the current owner epoch and expected
revision. Stale servers cannot overwrite a character after handoff.

Initial persistence should use one owner for durable writes and explicit records,
reusing existing storage facilities where suitable. No shared writable character
files between processes, per-tick database reads, or distributed store are
required. Costs are serialization, storage latency, cold memory, and an
availability dependency during admission/transfer.

A committed in-memory action, a completed gameplay action, and a durable
checkpoint are distinct outcomes. Do not acknowledge durable saving before the
store confirms it. Group unavailability blocks new admission and transfers;
existing instances cannot claim successful checkpoints while disconnected.
Initial crash recovery must fail closed on uncertain ownership. Automatic
failover/lease rules require the separate ownership decision below.

Group-wide quest/economy records are explicit versioned operations when needed.
Existing module-global script variables keep module-instance scope. They must
not silently become distributed synchronous variables.

<a id="legacy-portals-local-areas-same-module-copies-and-different-modules"></a>

### Portals: local areas, same-module copies, and different modules

Authored portals refer to logical module/entry destinations. A running instance
directory resolves the endpoint and runtime area. Network addresses are not
baked into ordinary authored portal content.

Admission considers destination compatibility, availability, free capacity,
party affinity, and requested existing-instance affinity. A same-module pool can
admit players to another copy; a geographic destination can require a particular
instance. These are explicit destination policies, not heuristics based on names.

Use a typed transition intent for the player-facing operation, then partition
execution by destination:

1. Same module instance: validate the destination area and transfer ownership at
   a tick boundary, retaining the character's runtime entity identity.
2. Different module instance: reserve destination admission, freeze the source
   character at a completed tick boundary, capture its portable state, and commit
   a durable ownership handoff through the group.
3. The broker admits the existing group player to the destination. The client
   establishes a direct destination connection using its scoped admission ticket.
   Destination reconstructs local entities from the committed snapshot and
   activates the character only under its new owner epoch. Connection admission
   alone cannot transfer ownership or authorize a second active copy.

Before ownership commit, rejection leaves the source authoritative and able to
resume. After commit, retry/recovery consults the transfer result; it must not
blindly reactivate the old copy. Transfer IDs make repeated requests idempotent.
A full/unavailable destination reports failure without removing the source.

Portable state includes progression, inventory/equipment and stable content
references. Native handles, VM frames/closures, pointers, source-area queries,
and absolute source-clock ticks are not portable. Classify pending actions and
timers explicitly: preserve typed portable state/durations or cancel/replan
source-area work with a reported outcome. Item identity must survive the move.

The first implementation must specify the bounded transfer states and recovery
table before changing ownership. Unknown transfer outcomes are not ordinary
rejections. Reserve/validate destination admission before ownership commit; a
lost connection after commit must recover through the recorded transfer outcome.
The client handles the server change automatically; it does not manually export
a character or ask the player to enter another address. See the open decisions
and failure tests below.

<a id="legacy-area-instances-as-in-process-shards"></a>

### Area instances as in-process shards

An area instance is the default exclusive mutation unit for its actors,
area-local script state, actions, timers, navigation state, and spatial data.
Non-spatial owned inventory follows its actor's ownership; it is not unowned
because it has no area position.

Create multiple runtime instances from a pinned template/revision. Initially
reuse native loading and measure copying/loading cost. Share immutable resources
only where their existing ownership contract permits it; do not claim loading is
already cheap or that every asset is safely shareable.

Creation either publishes a complete instance or cleans up unpublished state.
Transfers validate destination capacity/navigation before removing source
membership. Retirement rejects occupied controlled actors until they transfer,
invalidates pending work, drains retained references, and only then reclaims
storage. Late worker results must match incarnation, instance, and input revision.

Runtime area IDs can use exported typed EntityId rows. Keep template identity
separate. Audit current unversioned spatial ObjectID area membership and global
tag lookups: duplicate templates must not resolve a local tag into another copy.
Default new instance queries to local scope; explicit world/group queries have
different contracts.

One world coordinator initially executes these ownership transitions serially.
Worker scheduling can change later without changing instance identity or portals.

<a id="legacy-clock-actions-pause-and-overload"></a>

### Clock, actions, pause, and overload

Proposed simulation cadence: 100 Hz, a 10 ms logical step. Initial proposed
acceptance budget: p99 tick work at or below 8 ms on a declared workload/platform,
leaving 2 ms scheduling margin. This is a target, not a result or hard real-time
guarantee. NWNX's documentation describes approximately 10 ms main-loop cadence;
that does not imply every AI routine runs at 100 Hz.
[NWNX main-loop documentation](https://nwnxee.github.io/unified/group__dotnet.html).

Current actions use 60 Hz; the current server host has no gameplay tick.
Its idle sleep is not a simulation frequency. Audit action durations, animation
markers, combat timers, and persisted units before adopting 100 Hz. Simply
calling existing tick-based code more often changes gameplay speed.

One module-instance clock initially covers its areas. Gameplay time pauses at a
completed tick boundary; transport, admission, inspection, and authorized editing
continue using wall time. Resume never advances paused gameplay by elapsed wall
time. Portals into paused instances wait/reject under an explicit admission rule.

| Deployment | Initial pause policy |
| --- | --- |
| Local single-player | Player may pause the module instance |
| Private co-op | Host controls a shared pause; individual menus do not pause others |
| PW/group member | Players cannot pause the instance; administrative pause is explicit |
| Preview | Independent clock; pausing cannot pause the editing workspace |

Gameplay-mutating commands while paused initially reject with paused status;
do not accumulate a surprise movement/action burst. Reset stale held movement
on pause/resume. Tactical command queuing is additional behavior, not implicit.

The coordinator advances completed logical ticks in order. Required same-tick
worker results join before publication. Report sustained lateness and bound
input/backlog; do not discard logical ticks using the preview catchup policy.
Content/nav builds can retain the old published revision until a logged apply
boundary. Completion order must not become unrecorded gameplay input.

<a id="legacy-serial-baseline-and-multithreading"></a>

### Serial baseline and multithreading

Use one mutation owner first to establish real AI cost. Area ownership is a
foundation requirement; parallel mutable area execution is a measured decision.

The first worker candidates have explicit immutable inputs and disjoint outputs:
nav payload building, serialization/compression of owned captured data, and
measured perception/path computations with private query scratch. Capture only
needed fields or pin immutable inputs. Copying an entire world each tick is not
the default boundary.

Reuse one bounded persistent Taskflow executor when needed. Existing nav threads
must be accounted for or integrated before concurrent area jobs can nest rebuilds.
Use small dynamic/guided work batches where measurement supports them; a slow
worker must not inherit an unnecessarily large static chunk. Benchmark worker
counts and local rendering contention; avoid CPU-specific affinity assumptions.

Workers fill preallocated disjoint slices. For variable output, compare capped
per-batch blocks plus counts against count/prefix/fill. Choose from measured copy,
memory and join cost. Never append concurrently to a shared vector or write
shared bitsets. Merge in stable input order, independent of worker completion.

True concurrent area mutation requires:
- One exclusive owner per area for the tick, with immutable published world
  inputs and explicit ordered cross-area/world requests.
- Area/actor-owned persistent script state, RNG streams, action and timer data;
  worker-private execution frames, temporary roots, and query scratch.
- Separation of immutable compiled code from mutable globals/bindings/GC roots.
  A separate VM object currently still reaches the global runtime.
- Audited native calls, allocation, effects, object creation/destruction, propsets,
  caches and callbacks. Const-looking API names are not thread-safety evidence.
- Coordinator application of cross-area/global operations at documented
  boundaries. No synchronous worker-to-worker calls or scheduler-dependent RNG.

This is not a promise to put every existing native operation on workers.
Unsupported shared mutation retains explicit coordinator execution. If doing
useful parallel script work requires a broad kernel rewrite, stop and compare
that cost with the measured serial bottleneck.

A crowded single area is a separate case: area-level parallelism cannot divide
its mutation owner automatically. Optimize measured batched computations there.
The bounded experiment and acceptance gates are in
[parallel-area feasibility](server-parallel-area-feasibility.md#server-parallel-area-feasibility).

<a id="legacy-transport-replication-and-collaboration"></a>

### Transport, replication, and collaboration

Keep GNS as the selected transport. Current loopback proof handles equipment;
it is not public deployment authentication or general replication.

The broker handles group authentication and admission; each edit/game instance
owns its direct client connections and replication. Reuse the current explicit
grant validation and bounded receive/send paths. Separate transport receipt from
operation dispatch where admission needs it, without a general proxy framework
or a permanent main-server hop for every input/state message.

When simulation starts, a bounded application transport pump can keep connection
processing responsive. Hand off owned decoded batches through fixed-capacity
storage; ring entries may hold batch-slot indices. A strict SPSC ring is suitable
only where there is exactly one producer and consumer. GNS/native message buffers
are temporary borrows and must be released correctly.

Authenticate before binding permissions. Preserve caller identity, grant
generation, world incarnation, request sequence and relevant entity revision.
Admission never trusts a payload to grant itself control/editor/DM authority.
DM possession uses ordinary actor actions; privileged edits use explicit grants.

Keep ordered lifecycle/results separate from replaceable state and bulk content.
A proposed starting state-delivery rate is 20 Hz, independently measured from
100 Hz simulation and client rendering. Interest filtering is area/spatial and
permission scoped; no all-to-all full-world update every tick. Slow consumers
have bounded queues and explicit resnapshot/disconnection behavior.

Collaborative editing requires pushed accepted changes. Use per-target/component
revision checks so unrelated edits do not conflict on a global revision. Initial
snapshot at sequence S plus changes after S establishes a coherent view.
Presence/selection and drag previews are volatile/coalescible; committed edits
are explicit operations. Conditional undo revalidates current preconditions and
cannot pretend to reverse subsequent script/gameplay consequences.

Each client owns its personal undo/redo stacks and typed inverse/forward data.
Remote edits update its view without entering those stacks. Undo/redo submit
ordinary conditional, durable commands; the server validates actual affected
state and permissions. Stack transitions wait for confirmed outcomes. The
current server's single retained reversal is a prototype, not a shared user
history. Independent changes should be preserved; conflicting reversals reject.

An eye beside a document tab title indicates other active viewers; multiple
viewers add a count and hovering lists their names. Initial presence tracks active
document tabs, is authenticated/permission scoped, and clears on disconnect or
expiry. It is transient and creates no saved edit, undo entry or edit lock. Reuse
the existing tab strip. Contracts and pending verification are recorded in
[command routing and collaboration](server-command-routing.md#server-command-routing).

The existing client command bus remains the user-facing entry point for local
and networked commands. Register execution destinations explicitly; client
presentation commands stay local, while authoritative edits/actions submit owned
typed batches to their owner. Context pointers, native handles and undo closures
stay local. Network submission completes asynchronously; sending is not success.
Several typed ToolsetBackend mutations currently bypass CommandBus and must feed
the same submission boundary as they migrate. Existing command scope/name
prefixes are not routing or permission policy. Start with the implemented
equipment request/results/subscriptions rather than a new RPC framework.

See [command routing, content ownership and vault contracts](server-command-routing.md#server-command-routing)
for the inspected call sites, first batch contract, costs, and persistence/recovery
decisions. Local hosting uses an ordinary host over loopback; remote hosting uses
its admitted endpoint. The current process-global kernel does not require an
embedded multi-world refactor for this path.

Post-commit callback failure remains committed, as in the existing equipment
contract. Group/instance disconnect does not erase acknowledged durable results.
No general CRDT, OT, transport abstraction framework, or new rules engine is
needed for these operations.

<a id="legacy-editing-previews-runtime-state-and-content"></a>

### Editing, previews, runtime state, and content

Edit is an authoritative, always-saved collaborative content workspace. Complete
edits are validated, durably committed, then acknowledged and published to
subscribers. The client may show pending intent immediately. A server-backed edit
does not need a later Save action to survive restart. Undo is another durable,
conditional edit. Request outcomes commit with changes so a lost reply can be
reconciled without repeating the mutation. This is a selected contract, not a
claim about the current in-memory equipment prototype.

Live executes gameplay.
Preview executes the Live simulation path with isolated state and persistence.
Purpose, permissions, clock run-state, and save destination are separate fields.

Launching a preview captures a committed workspace revision, including changes
not yet exported or published for live use. It waits for the outcome of preceding
edits it depends on. A separate process loads that snapshot/overlay and remaps runtime IDs.
Cost: duplicated mutable/kernel state, resource-service memory, and startup work.
Area instances within that process remain in-process shards.

Preview character copies are isolated test data. They cannot overwrite live
group characters or become a second active owner of the real character.
Authoring publication, runtime checkpoints, and character commits are distinct
operations. Keep runtime conversion; no compulsory offline asset compiler.
The authoring durability promise does not imply a storage write for every live
simulation frame; gameplay checkpoint and cross-record transaction contracts
remain explicit decisions. Durable commits add serialization/storage latency;
bounded batching can amortize writes at the cost of queueing latency.

For replay, retain versioned explicit state, typed unfinished actions/timers,
RNG state, content/configuration identity, and accepted ordered inputs. Do not
serialize VM stacks or closures. Worker-count-independent results on the same
build/content/configuration are the first determinism gate; cross-platform
bitwise replay is unproven.

The product milestone is two people editing a small module, launching an
isolated preview, and playing it together, followed through the same group and
instance model used by dedicated hosting. Shared discovery/publishing can build
on module identities and revisions; a centralized public platform is not needed
to prove this experience.

<a id="legacy-batch-transform-contracts"></a>

## Batch Transform Contracts

All boundaries use versioned logical value records with explicit encoding;
native struct padding/pointers are not a wire or file format. Runtime rows use
indices; persistent records use stable IDs. Singular callers use count = 1.
The host/group configuration and one authoritative clock per instance are true
singletons; lifecycle methods need not pretend to be per-actor batch loops.

| Transform | Input -> output | Owner, lifetime, and error behavior |
| --- | --- | --- |
| Broker admissions | Authenticated player/destination rows -> endpoint and scoped ticket or rejection | Group owner retains bounded pending records until redemption/expiry; registered destinations redeem, stale/forged/wrong-target/replayed admissions cannot create grants |
| Admit commands | Session-bound request rows + payload offsets -> one result per row, accepted command rows | Pump owns bytes until coordinator consumes; reject malformed/oversized/unauthorized/stale input before mutation |
| Commit authored changes | Persistent target/request IDs, expected revisions, prepared change batches -> durable outcomes and subscribed revisions | One edit/storage owner; retain prepared bytes until outcome, commit request results with effects, reject stale/invalid input; uncertain commit requires recovery before acknowledgement |
| Create/inspect characters | Authorized player rows + versioned creation data -> persistent IDs/roster views | Group owner; durable acknowledgement only after commit; reject duplicate keys and incompatible schemas |
| Admit/checkpoint characters | Character IDs, revision, owner epoch, snapshot bytes -> grants/commit results | Group owner; bounded owned bytes until result; reject competing ownership/stale writes, never partially publish a character |
| Transfer characters | Transfer IDs, source ownership, reserved destinations, portable snapshots -> durable transfer outcomes | Group serializes ownership changes; retries return retained outcome; uncertain outcome requires reconciliation |
| Create/retire areas | Template/revision rows or runtime instance IDs -> statuses/instance IDs | Coordinator; publish complete instances, reject occupied retirement, retain pinned inputs until jobs drain |
| Transfer local actors | Actor and source/destination IDs, destination positions -> one status per actor/atomic party unit when requested | Coordinator tick boundary; validate first, no source detach on rejection; preserve inventory ownership |
| Prepare/update actors | Stable due actor indices, inputs, tick, area data -> action/movement/effect/event rows | Area owner; tick-local scratch, explicit output capacity; no cross-area mutable borrow |
| Build/query navigation | Captured revision, geometry/query arrays -> owned payloads or bounded result slices | Workers own scratch; owner publishes only matching revisions; preserve documented no-path/output-full statuses |
| Apply cross-area effects | Ordered value requests -> committed change/event rows | Coordinator; documented next boundary, stale targets reject; stable order independent of task scheduling |
| Capture/replicate views | Authorized interests, committed revisions, changed rows -> owned encoded batches | Owner captures; workers may encode frozen data; bounded retention, resnapshot on missed history |
| Publish content/start previews | Committed workspace revision + owned resource overlay -> pinned revision/private instance | Content/host owner; include committed changes not yet exported, wait for dependent pending edits, never substitute stale exported files |

All counts, offsets, integer conversions, and byte lengths validate before access.
Zero/unknown IDs, wrong incarnations, non-finite coordinates, incompatible schema
versions, stale owner epochs, and exceeded configured capacities reject explicitly.
Do not silently truncate inventories or actions. Saturated reliable queues must
produce an explicit backpressure/reconciliation outcome, not silent command loss.

Legacy pointer justification: kernel/native object APIs require short owner-thread
borrows for validation and publication. Those borrows never survive suspension,
transfer, or a worker handoff. Replacing all legacy pools is outside this plan;
new hot rows, request payloads, and worker outputs use indices and owned storage.

<a id="legacy-performance-and-capacity-gate"></a>

## Performance and capacity gate

No supported capacity is established yet. Report capacity as a workload envelope,
including NPC behavior, area distribution, content, server build, and hardware.
A group population is not the same measurement as one instance's active players.

Proposed test points, not observed gameplay distributions:

| Axis | Initial points |
| --- | --- |
| Players per instance | 1, 2–8 co-op, then 64 / 128 / 256 active inputs |
| Area instances | 1 / 8 / 32 / 64, with fixed total actor counts and separately growing load |
| NPCs | 0 / 256 / 1,024 / 2,048 synthetic inputs |
| Distribution | Spread out; one crowded area; co-located combat and perception |
| NPC behavior | Dormant/idle, travelling, fighting, mixed, burst script/event workloads |
| Group traffic | Broker admission/redemption bursts, character creation/checkpoint, simultaneous portals, full destinations, reconnects |
| Editing | Two active editors, placement changes, nav rebuilds, preview launches |

Use targeted combinations and ramps, not the full Cartesian product. A crowded
64-player/256-active-NPC case and a 256-player hotspot are separate stress points,
not promises of support. Stop a ramp when backlog is sustained.

Measure due AI decisions separately from fixed-step motion. A 100 Hz world does
not require every NPC to perceive/replan every tick. Compare explicit decision
rates and event-driven/staggered due batches using equivalent behavior. Do not
declare an area dormant merely because it contains no player.

First harness: run real available rules/Smalls/native/navigation transforms
serially with declared synthetic behavior. Record missing game AI rather than
substituting cheap no-op scripts and claiming gameplay capacity. Add a
representative authored scenario as behavior becomes available.

Record:
- Tick p50/p95/p99/max, lateness and backlog, owner computation, and per-stage
  wall time; separate gameplay waiting from queue delay.
- Script/native/GC/allocation time, event counts and due work, perception
  candidates, paths/repaths, and nav rebuild time.
- Worker submission, input capture, compute, join and merge; profiler cache/bus
  counters where available, especially alongside the local renderer.
- Replication recipients/bytes, serialization and queue pressure; group commit
  and broker admission/portal completion latency; per-instance resident memory
  and startup cost. Include new-login load while existing sessions keep running.

For timing acceptance, use repeatable seeds/input logs and repeated matched runs,
including at least a ten-minute sustained target run after warmup. Report raw
artifacts and workload parameters. The proposed p99 8 ms budget is only accepted
with bounded backlog and correctness; average throughput cannot substitute for
latency. Prototype timing must not be presented as final production capacity.

Dominant cost model:
- Tick latency is serial work plus the slowest required worker batch and joins.
  Area workers cannot remove the serial/global portion or split one area's work
  without another measured transform.
- Interest filtering and encoding scale with changed rows, recipients and bytes.
  Group handoff cost includes capture, durable commit, admission and loading;
  it is not a ten-millisecond per-frame operation.
- Memory includes per-process kernel/resources, live entities, nav data, snapshots,
  queues and worker scratch. Runtime currently allocates a 256 MiB arena block;
  cloning a Runtime per worker/area is not a free solution, nor a measured RSS
  estimate. Measure the complete process instead.
- Existing measured record sizes on the development build: SessionState 32 bytes,
  SessionHistory 9,104 bytes. At 256 sessions that is 8 KiB hot rows and about
  2.22 MiB fixed cold history, excluding dynamic snapshots.

<a id="legacy-implementation-map-and-build-sequence"></a>

## Implementation Map and Build Sequence

Keep each checkpoint independently reviewable; combine related implementation
and tests rather than a long series of speculative framework commits.

| Checkpoint | Work and location | Evidence required |
| --- | --- | --- |
| 0. Existing proof | lib/nw/server, tools/server, tests/server_* | Authority/protocol/GNS tests already recorded below |
| 1. Brokered collaborative editing | Admission/grants; existing command bus and typed authoring operations; persistent workspace identity, durable outcomes, pushed views | Two editors see accepted changes, reject conflicts and recover after reconnect/restart; storage failures cannot produce false success and lost replies cannot duplicate effects |
| 2. Instance and preview isolation | Area lifecycle around existing objects/nav; committed workspace revision capture and private preview startup | Two copies of an area are independent; preview includes committed changes not yet exported/published and cannot mutate its source workspace or another preview |
| 3. First playable connected slice | Group character schema/store and exclusive ownership; authoritative tick/actions; brokered portal handoff | Two game processes support same-module/different-module travel in both directions; character/equipment state persists; competing ownership, full/unavailable destination and retry cases pass; isolated co-op playtest uses the same path |
| 4. Serial performance gate | Headless workload driver using rules/actions/Smalls/nav; bounded stage counters | Declared serial workload envelope and actual bottleneck; no capacity claim from idle sockets |
| 5. Measured concurrency | Pure worker batches first; bounded area-script experiment only when serial evidence warrants | Determinism/race checks, total before/after latency and memory; reject inadequate benefit |
| 6. Deployment/recovery | Authentication, content delivery, install/CI and durable recovery contracts | Process restart and interruption recovery, slow peers, headless packaging, full release validation |

The first edit operation should reuse the existing creature/equipment authoring
path and revision checks. The headless broker/subscription proof is implemented;
next establish persistent target identity and durable command outcomes for one
equipment operation, route it through the existing client command bus and typed
backend submission path, then connect two editor clients. This needs no simulated character
or full gameplay clock. Partial results remain labeled until the graphical
collaboration proof passes.

Measure admission/edit response latency at checkpoint 1 and simulation timing
from checkpoint 3. The serial gate does not require broad AI implementation.
If the declared workload already fits, advance the product rather than rewrite
the VM.

Group support and portals are mandatory before calling the server foundation
playable. Public cloud hosting, remote MCP tooling, discovery/marketplace UI,
and automatic failover are not prerequisites. A future MCP adapter uses the same
permissioned command path and introduces no second authoritative world.

<a id="legacy-open-decisions-and-bounded-investigations"></a>

## Open decisions and bounded investigations

These are local issue records; none is an invitation to add speculative layers.

- Parallel area scripting: ownership audit, feasibility, and stop criteria live
  in [server-client-plan.md#server-parallel-area-feasibility](server-parallel-area-feasibility.md#server-parallel-area-feasibility).
- Group identity/storage: select the minimal group record schema and durable
  backend using actual snapshots. Reuse vendored SQLite if its measured single
  owner workload fits. Group namespace must work locally without a public service.
- Workspace durability: always-saved acceptance is selected. Storage ordering,
  batching, persistent IDs and retry retention still need an implementation and
  interruption tests; see [command routing and persistence](server-command-routing.md#server-command-routing).
- Broker admission: the development proof uses provisioned player/member tokens,
  30-second single-use tickets, member-incarnation/attempt-bound redemption,
  bounded replacement, and disconnects admitted sessions on broker-link failure.
  Public authentication, endpoint identity/reachability and more selective live
  revocation still need deployment contracts; no general relay service is implied.
- Handoff/recovery: define transfer-state transitions, retention/idempotency
  window, destination reservation expiry, and source/destination crash recovery.
  Initial uncertain ownership fails closed. Do not claim safe automatic takeover
  until lease/fencing or verified old-owner shutdown is specified and tested.
- Portable character data: enumerate item/content references, effects, timers,
  module-specific state, and cancellation/replanning rules for in-flight actions.
  Do this before implementing the transfer serializer; no arbitrary VM snapshot.
- Shared PW data: choose the first concrete record that needs group scope.
  Module globals remain local until an explicit operation/schema replaces a
  specific use. Schema/content incompatibility rejects registration/admission.
- Tick conversion: audit existing 60 Hz timing and define serialized units and
  version migration before changing cadence.
- Capacity: representative AI scenarios, target deployment CPU/RAM, expected
  active area counts, checkpoint cadence and maximum acceptable portal latency
  are unmeasured. Keep them reported alongside test results.
- Pause: per-module-instance policy is defined above. Group-wide administrative
  pause and independently paused areas inside one instance are additional needs,
  not implied by the current clock model.

<a id="legacy-simplification-pass-and-final-self-check"></a>

## Simplification pass and final self-check

Removed work: no whole-world-per-tick copies, per-actor jobs, thread-per-area
assignment, parallel script rewrite before a serial baseline, or bespoke queue/
transport/rules framework. Stable content is pinned once; due AI is processed
fewer times; replaceable state can be coalesced. Bounded queues decouple control,
simulation and cold storage work. Group authority stays outside the frame loop;
brokered direct connections remove the proposed permanent gameplay relay hop.

No simulation approximation is accepted without behavioral evidence. Tables
organize identities/revisions and due work; they do not replace measured AI
semantics. Runtime conversion remains. Group size one and batch size one use the
same paths as connected/multiple-instance deployments.

Plan self-check:
- Inputs, outputs, ownership, lifetimes, platform and cost are described.
  Unknown distributions and targets are explicitly labeled.
- Common paths use batches and hot/cold separation; control, loading, portals,
  durable storage and error recovery are outside actor hot loops.
- Boundaries reject invalid/stale/capacity errors; unresolved crash/portability
  semantics are recorded above and block their implementation claims.
- Native pointers are justified as short legacy owner-thread borrows.
- Proposed capacity/latency/parallel benefits remain unverified.
- Runtime availability is reported below; proposed contracts are not treated as
  implemented merely because they appear in the plan.

<a id="legacy-verified-implementation-checkpoint"></a>

## Verified implementation checkpoint

Completed on the development machine:

- Renderer-free Release build produces rollnw-server and tests without SDL/Vulkan
  linkage in the host. GNS v1.6.1 is pinned and built separately to avoid the
  system/repository Abseil dependency collision.
- 40 server tests pass: the original 22 authority/storage/protocol/transport
  tests plus 13 broker/protocol/brokered-edit tests and 5 standalone cases. They cover scoped admission,
  expiry/replay, pushed views, conflicts, reconnects and broker shutdown, alongside
  the existing equipment/permission/receipt cases.
- 124 targeted renderer-enabled regressions pass, including some of those
  server tests; these counts are not additive unique-test coverage.
- Build-identity and server-version tests pass. Installed --version finds GNS
  relative to the install directory. Full install from the target-only build
  stopped at an existing unbuilt extended-test executable; this is not a package
  or release validation.
- Two headless processes loaded DockerDemo.mod, listened on different loopback
  ports with distinct incarnations, and exited cleanly on SIGTERM. This proves
  process startup isolation, not shared character persistence or portaling.
- A separate broker/edit-host process test now verifies admission followed by
  direct client connections, pushed authoring changes to two clients, conflicts,
  reconnect snapshots and clean shutdown. The broker loads no module. See
  [edit admission checkpoint](server-client-evidence/server-edit-admission.md#server-edit-admission) for the bounded scope and
  [development instructions](../tools/server/DEVELOPMENT.md) for reproducible commands.
- Standalone `--module PATH` needs no config file or broker. Real-process tests
  cover an empty archive, a populated directory and an equipped-creature archive,
  admission with the generated local owner token, creature discovery/selection,
  assignment/pushed views/restoration, and clean shutdown. Packaged scripts work
  from an unrelated cwd and through PATH. This development default admits one
  local editor; live player capacity is still a separate design/measurement gate.
- The standalone follow-up also rebuilt the renderer-enabled test target and
  passed its 19 server core/protocol tests. Those overlap the 40 headless tests.
- Linux GCC CI configuration enables the optional server build. No remote CI run
  has verified this branch.

Not yet verified/implemented: group character persistence/ownership, portal transfers,
runtime area lifecycle, server gameplay ticks, representative AI capacity,
parallel area execution, general workspace subscriptions/graphical reconciliation,
always-saved workspace recovery and committed-revision previews, public deployment authentication, non-Linux
server packaging, and full renderer-on/off release suites.

Before any release preparation is declared complete, run the full test suite
with the renderer enabled and disabled, plus applicable transport/integration
and platform CI checks. Targeted server passes do not satisfy that requirement.
