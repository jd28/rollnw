> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../server-client-plan.md).

<a id="server-equipment-collaboration"></a>

<a id="legacy-retained-record-server-equipment-collaboration"></a>

### Retained record: server-equipment-collaboration

<a id="legacy-durable-collaborative-equipment-editing"></a>

# Durable collaborative equipment editing

Tier 2 implementation, locally verified 2026-10-25. First complete graphical editing slice of
[command routing](../server-command-routing.md#server-command-routing). No performance improvement is
claimed; this change establishes ownership and recovery behavior.

<a id="legacy-patterns-and-conventions-found-1"></a>

## Patterns and conventions found

- `lib/nw/objects/equipment_changes.cpp:78` prepares owned before/after layouts,
  validates ownership and footprints, and publishes without allocating. Reuse it.
- `lib/nw/server/world.cpp:291` already authorizes ordered equipment batches;
  its incarnation/session receipts are deliberately not durable identities.
- `lib/nw/serialization/component_propset_json.cpp:201` serializes inventory and
  equipment instances, including item data. Blueprint serialization loses instance
  values, so it is unsuitable for initializing a graphical replica.
- SQLite is already vendored and linked to `nw`. Existing atomic JSON saves do
  not atomically store multiple documents and request outcomes.
- The workbench submits `EquipmentChangeBatch` through ToolsetBackend. Preserve
  that UI, native validation, and the command bus; add an explicit remote route.

<a id="legacy-architecture-decision-and-data"></a>

## Architecture decision and data

Platform: Linux owner-thread kernel, GNS loopback transport, local durable disk.
Native objects cannot be shared between processes. Disk acknowledgement adds
latency. Keep networking and persistence out of frame preparation hot loops.

Input: authenticated equipment edits for existing module creatures, 18 slots,
fixed six-page 10 by 6 packs, bounded by the native 1,024-item validation ceiling.
Output: committed layout/revision and request outcome, then pushed replicas.
The common case is one drag: a few slot/pack changes. Startup instance JSON is
cold; subsequent traffic contains IDs and layout changes only.

ASSUMPTION: source modules and required local assets remain unchanged during this
first collaboration session and across its restart — affects initial import.
Store the exact imported creature data and stable item layout. Refuse to attach
an existing workspace to changed input instead of guessing which object matches.
Persistent IDs index this imported workspace; native handles remain process-local.
This restriction is explicit until resource revision/import support is implemented.

1. Frame: finish one shared equipment workflow, including restart and failure
   handling. Stop short of generic property replication, file synchronization,
   gameplay hosting, and vault work. Existing local editing remains available.
2. Get data: reuse observed UTC/module fixtures and actual workbench drags.
   No production traffic distribution or storage latency target is known.
3. Cost: startup serialization/storage is proportional to imported creatures and
   items; each commit scans one bounded pack and writes its layout plus receipt.
   One owner performs synchronous SQLite transactions initially. Measure commit
   cost before adding a storage thread, batching policy, or new scheduling states.
4. Transform: authenticate -> validate workspace/target/revision/conditional
   slot and pack rows -> prepare native layout -> commit layout and outcome in
   one SQLite transaction -> apply prepared layout -> acknowledge/push. Failure
   before commit leaves objects unchanged; an uncertain/post-commit failure
   stops edits until recovery. No UI commands or gameplay scripts are replayed.
5. Simplify: persist only this authored layout; reuse immutable imported item
   data. Personal undo retains typed forward/inverse rows on the client. Presence
   is one ephemeral active-document row per connection, outside save/history.
6. Done: two clients edit the existing equipment workbench, receive changes,
   undo only their own compatible changes, show other viewers in tabs, and
   recover committed layouts and retry outcomes after restart. Conflicts,
   wrong ownership, failed storage, and disconnected peers must reject clearly.
7. Verify: native/protocol/storage tests, real process restart and concurrent
   clients, graphical build and UI inspection. Report any unverified behavior.

<a id="legacy-contracts-and-implementation-order"></a>

## Contracts and implementation order

- `lib/nw/server/edit_workspace.*`: SQLite owner and plural edit transforms.
  Owned flat ID/coordinate batches; no native pointers in persisted data. Cold
  sqlite3/World borrows are required by the existing APIs, never shared with workers.
- `lib/nw/server/edit_protocol.*` and `transport_gns.*`: bounded typed messages,
  streamed initial document data, conditional edits/results, active-tab presence.
- `tools/server/main.cpp`: default sidecar workspace for `--module`, optional
  explicit state path for isolated runs/tests. Source files remain input only.
- `tools/client/edit_session.*`, ToolsetBackend, command/workspace integration:
  pending intent, local replica, personal history, and tab eye/name rendering.
- Tests cover the same transforms with batch size one and multiple requests;
  each input is rejected before mutation on invalid IDs, coordinates, counts,
  incompatible equipment, stale preconditions, or capacity exhaustion.

Pending records and history have explicit capacities. Request streams retain a
high-water mark and bounded receipts; an expired retry is rejected, never reapplied.
Names are display data, not identity or permission. Presence is cleared on
disconnect and cannot authorize editing. No pointer crosses a wire or disk boundary.

<a id="legacy-verification-and-simplification"></a>

## Verification and simplification

- 54 server tests pass, including real GNS clients, concurrent conflicts,
  conditional personal undo, lost replies, restart recovery, closed-tab replies,
  presence expiry/revocation, and UTF-8 document text spanning multiple chunks.
- Both separate-process CTests pass: broker admission/direct handoff and module-only
  archive/directory hosting. The latter kills the host after acknowledgement,
  restarts it, retries the same request, and restores the exact original layout.
- 326 client tests pass with the renderer disabled. The renderer-enabled run
  covered 608 client/storage tests: 605 passed, one skipped, and two graphics tests
  lacked the full area assets in the dedicated-server installation. Rerunning all
  four `ClientGfxResources` tests against the installed full game passed, including
  the skipped case. No test expectations were weakened for missing assets.
- The graphical client also builds with `ROLLNW_BUILD_SERVER=OFF`; the optional
  network path does not become a required client dependency. The working build
  was returned to server support enabled after that check.
- A final 12-test command/workspace/inventory regression run passes, including
  rejection of an unbound shared creature through both typed and named equipment
  entry points. Missing or duplicate `--edit-connect` arguments return a
  usage error before opening the graphical application.
- Two real graphical clients were checked in an isolated virtual desktop. A coat
  drag displayed its ghost/footprint and landed in the chosen pack cells. The
  other client received the layout and visual change. Keyboard undo and redo
  updated both windows, and the viewer eye appeared in each tab. Local captures
  are under `/tmp/rollnw-collaboration-ui/`; they are test artifacts, not assets.
- The graphical drag/undo/redo check also passes with one client using the
  dedicated-server asset set (no character mesh) and the other using full assets.
  Both retain the same editable layout; unavailable icons/meshes remain absent
  locally. This does not substitute for resource synchronization.
- The initial UI run caught an unwanted dependency on successful model rendering
  before workbench activation. Shared equipment now opens independently of that
  rendering result. A receipt-before-view test also caught premature Undo;
  completion now waits for both the durable result and the corresponding revision.

The simplification pass retained the existing native equipment preparation,
workbench, object documents, command registry, and vendored SQLite. It removed
optimistic replica mutations, arbitrary handler RPC, persisted UI callbacks,
duplicate item serialization on each edit, persistent presence, and server-owned
undo stacks. The current layout plus bounded outcomes is sufficient for recovery;
this is not an event-sourcing framework.

The owner scans bounded message/slot/pack arrays; document lookup uses a sorted
ID table and item resolution uses indexed native bindings. Imported instance JSON
and display names remain cold data. Native borrows and SQLite/GNS pointers exist
only at existing owner-thread API boundaries. A workspace, connection, active tab,
and history-navigation intent are genuine singletons; document and edit transforms
use batches, with one pending equipment transaction per graphical connection.

No load, storage-latency, player-capacity, or power-loss durability result is
claimed. Process-kill recovery is verified; physical disk/power-loss behavior and
non-Linux builds are not. This is targeted validation, not the full renderer-on/off
release test run or a passing GitHub CI run.

<a id="legacy-open-gates"></a>

## Open gates

- Resource revisions/import/export and adding/removing document objects require
  a separate migration beyond immutable initial source bindings.
- Public network authentication, personal credential provisioning, and content
  distribution remain outside this loopback development slice.
- Full editor mutation coverage is required before presenting the entire toolset
  as a shared workspace; unsupported edits on remote documents must be disabled.
