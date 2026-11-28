> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../server-client-plan.md).

<a id="server-edit-admission"></a>

<a id="legacy-retained-record-server-edit-admission"></a>

### Retained record: server-edit-admission

<a id="legacy-server-edit-admission-and-pushed-equipment-views"></a>

# Server edit admission and pushed equipment views

Status: headless checkpoint verified, 2026-10-25. Tier 2.
Parent: [server architecture](../rollnw-server-live-world-architecture.md#rollnw-server-live-world-architecture).

<a id="legacy-framing-and-data"></a>

## Framing and data

Prove brokered admission and collaborative authoring with the existing equipment
operation. Input is operator-provisioned player/member credentials, destination
grants, and the existing bounded equipment requests. Output is a short-lived
admission, a direct edit session, and authorized pushed equipment views. This
checkpoint is headless; graphical editor reconciliation remains explicit work.

Observed: transport_gns currently binds credentials directly to one World;
protocol v1 has hello/inspect/equipment, 64 KiB messages, 64 receives per pump,
and 256 KiB connection queues. World already has indexed grants, revisions and
receipt replay. Its equipment requests contain at most 18 rows. Existing tests
exercise two callers but require the second caller to inspect after a change.

Platform: Linux development host, process-global kernel and GNS runtime; existing
renderer-free server build. Keep native world mutation on the owner thread.
Broker data needs no loaded module or runtime. Credentials/configuration are
cold; connection and ticket states change on admission/disconnect. Actual edit
traffic rates are unmeasured.

ASSUMPTION: operator-provisioned identities and loopback endpoints are sufficient
for this development proof — affects authentication and advertised endpoints.
Public accounts, arbitrary network registration, and cross-machine deployment
remain outside the verified claim.

ASSUMPTION: a single outstanding ticket per configured player/destination grant
is sufficient — bounds ticket storage to the grant table. Issuing another ticket
replaces the previous ticket; it does not create another active editor session.

<a id="legacy-transform-and-contracts"></a>

## Transform and contracts

1. Validate bounded provisioning tables once. Player/member IDs and credentials
   are unique; grants refer to valid table indices, nonzero actors, and supported
   authoring permissions. Reject malformed configuration before publication.
2. A member authenticates and registers its current incarnation and loopback
   endpoint. Only that authenticated member connection may redeem its tickets.
   Disconnect invalidates its registration and outstanding admissions.
3. Batch admission requests authenticate a player and select an authorized
   online destination. Generate a fresh 256-bit token; retain one bounded row
   containing target incarnation, expiry and redemption binding. No client
   payload supplies permissions or trusted session indices.
4. Destination sends the ticket with its own monotonic connection-attempt ID to
   the broker. Same-attempt retries return the same grant before expiry; another
   attempt cannot replay a consumed ticket. Grant the direct edit connection only
   after redemption succeeds and local world validation passes.
5. Explicit subscriptions reuse owned EquipmentView snapshots. After a new
   commit, push a view to each authorized subscriber for the changed actor,
   including the writer. Send command results before that connection's view.
   Retries/no-ops do not produce another change notification. Reconnect obtains
   a fresh snapshot and grant; old requests cannot mutate the new session.

Batch APIs take equal-length input/output spans and reject mismatched capacities
before mutation. Rows own fixed value data. Broker tables own their rows for the
broker lifetime; network callbacks borrow their host only while open. GNS
handles/API pointers are required by that external transport and remain at the
cold boundary. Native pointers are owner-thread borrows, never message fields.

Reject expired/unknown/wrong-destination/replayed admissions explicitly. A broker
disconnect closes broker-admitted edit sessions in this first implementation;
this is the initial fail-closed revocation policy. Registration retries and
failed redemption cannot expose another actor's state. Slow subscribers are
disconnected for resnapshot instead of accumulating unbounded views.

<a id="legacy-cost-and-simplification"></a>

## Cost and simplification

Cold credential/grant lookups scan bounded contiguous tables. Issuance/redemption
cost includes crypto token generation, bounded lookup and a network round trip.
Ticket storage is O(configured grants), not O(requests). Publishing costs the
authorized subscribers' encoded bytes and native snapshot construction; measure
before optimizing it. No throughput/capacity improvement is asserted.

Reuse GNS, existing status/grant/serializer logic, and native authoring changes.
Share only the concrete GNS lifecycle/message-limit helpers needed by the broker
and edit host. Do not introduce a relay, database, VM workers, or generic command
dispatch framework. Initial views are cold full snapshots, not a speculative
delta compression system. Lifecycle functions are true process-resource singletons;
data transforms have plural APIs, including count-one call sites.

<a id="legacy-implementation-map-and-sequence"></a>

## Implementation map and sequence

- Add broker value tables and batch admission/redemption operations under
  lib/nw/server; add strict bounded broker message encoding/decoding using the
  existing JSON validation policy.
- Add a GNS broker host; extend the edit transport with a broker link, scoped
  admission, and explicit subscriptions. Reuse process GNS lifetime rather than
  initialize/kill it independently for each role.
- Extend tools/server with a broker mode and operator-owned development config.
- Add core/protocol/network tests, update the development README, and run the
  relevant renderer-free and renderer-enabled regression checks.

Done: two independently authenticated clients obtain broker admissions, connect
directly, observe an accepted authoring change without polling, reject a stale
edit, and reconnect coherently. Prove ticket expiry/replay/wrong destination,
unauthorized subscription, and broker disconnect behavior. Also launch the broker
and edit host as separate executable processes; in-process fixture tests alone
do not establish process-level operation.

<a id="legacy-open-questions--remaining-scope"></a>

## Open questions / remaining scope

- Graphical editor binding, names/icons/content views and workspace persistence
  are not supplied by the equipment-only protocol. They remain needed to finish
  the complete collaborative editing milestone.
- Public player/member authentication, active revocation without disconnecting
  everyone, endpoint identity and non-loopback reachability require a deployment
  contract before widening listener access.
- Runtime character persistence, transfers and gameplay clocks remain subsequent
  milestones; editor admission does not depend on creating a playable character.

<a id="legacy-standalone-startup-follow-up-tier-1"></a>

## Standalone startup follow-up (Tier 1)

`rollnw-server --module PATH` hosts the module directly; an admission broker and
equipment-demo provisioning are optional. ASSUMPTION: the no-config development
entry point uses local edit mode and one temporary owner credential. This does
not set the live standalone host's player capacity or public-access policy.

Observed inputs: DockerDemo.mod contains one area and no placed creatures;
module_as_dir contains one area and one unarmed creature; transforms.mod contains
one area and one creature with three equipped items. Other modules' creature
counts and edit rates are unmeasured. Startup traverses existing area/creature
arrays once and registers their handles through `register_objects`; transport
owns a sorted ID array. Native pointer borrows end at startup. Modules exceeding
the existing 65,536-object export bound reject; no entry creature is fabricated.

On the renderer-free Linux host, the added retained table costs 8 bytes per
creature plus vector storage. Existing registration sorts the batch to count
unique additions (O(C log C)); this follow-up does not optimize that startup work.
Discovery serializes at most 128 IDs per reply;
selection checks the sorted table and reuses `set_session_grants`. The common
case is an admitted editor inspecting/editing its selected creature, with no
new selection work until the target changes. Tables are stable for this process;
credentials change at restart and grants change on selection/reconnect. There is
no new frame loop, synchronization, rendering work, or performance claim.

Reuse/style: `tools/server/main.cpp` retains cold singleton startup/provisioning;
`lib/nw/server/protocol.cpp` retains versioned JSON and parallel span outputs;
`transport_gns.cpp` retains indexed connection/session tables and owner-thread
mutation. The server follows `tools/mudl/CMakeLists.txt`'s packaged-stdlib copy
pattern. SDL's executable-directory lookup is unavailable to the headless host,
so startup resolves its invocation path (including PATH) once. No new library or
transport abstraction is introduced.

Simplification: no implicit broker, default actor blueprint, generated config
file, or global equipment permission. Existing actor-scoped grants do the work;
selecting another creature revokes the previous scope and history. All wire
transforms are batches; startup and transport lifecycle are true singletons.
Wrong credentials disconnect, unknown creatures reject without changing grants,
invalid page offsets/world IDs reject, and configured grants cannot enumerate
the standalone creature table. Empty modules return an empty actor page.

Done criteria: module-only startup from an unrelated cwd and via PATH, empty
archive and populated-directory admission, a real equipment change and pushed
view, unchanged configured/brokered behavior, clean shutdown and explicit invalid
startup failures. GUI wiring, saving and cross-platform execution remain outside
this follow-up's validation.

<a id="legacy-verification"></a>

## Verification

Verified on the Linux development machine:

- Standalone follow-up: 40/40 server tests and 19/19 renderer-enabled server
  core/protocol tests. The latter overlap the headless set. Real-process tests
  passed for empty DockerDemo, unarmed module_as_dir and equipped transforms
  modules, including module-only arguments, unrelated cwd, PATH lookup, discovery,
  selection, assignment, pushed view and restoration. Brokered process regression,
  build identity and server version checks also passed. Formatting, Python syntax
  and whitespace checks passed. No new full-suite/release validation was run.

- Renderer-free Release builds produce rollnw-server, rollnw_test, and the
  separate-process probe. All 35 Server* tests pass (the prior 22 plus 13 broker
  and brokered-edit tests).
- The server_edit_processes CTest launches a broker and edit host as separate
  processes with private temporary credentials. Two direct clients receive the
  same accepted edit, reject a stale edit, reconnect with a fresh grant and
  snapshot, and observe restoration. Both hosts shut down cleanly.
- The renderer-enabled test build succeeds; all 124 selected server/native
  equipment/editor/preview/navigation regressions pass. Some server core tests
  overlap the headless suite; these counts are not additive unique coverage.
- Build-identity and server-version checks pass. Formatting, Python syntax,
  documentation links, and whitespace checks pass.

The new broker-disconnect test found an actual shutdown-order defect: closing
the GNS listener first tears down accepted connections ungracefully. Closing the
connections before the listener lets the edit host observe broker shutdown and
revoke its sessions. The regression test now passes.

Simplification/self-check: player/member credential records share one plain
layout; strict JSON validation and GNS lifetime/queue helpers are reused by both
roles. Ticket history remains one row per grant. New records are owned values,
with native/API borrows confined to their documented owner boundaries. Invalid
admission, replay, permission, and stale-edit behavior is covered. No simulation
workers, database, relay, or second equipment implementation was introduced.

Not verified: graphical editor integration, durable authored workspace saves,
public/non-loopback authentication/deployment, non-Linux server execution,
high-load/slow-consumer behavior, 256-player capacity, or full release suites.
This is a working headless equipment-editing slice, not the completed graphical
collaboration milestone. No performance improvement is claimed.
