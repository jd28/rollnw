> Retained topic requirements; historical rollout/status statements are not current acceptance.
> Current status and priorities: [server-client plan](server-client-plan.md).

<a id="server-editor-protocol-migration"></a>

<a id="legacy-retained-record-server-editor-protocol-migration"></a>

### Retained record: server-editor-protocol-migration

<a id="legacy-move-authoring-into-the-editor-protocol"></a>

# Move authoring into the editor protocol

Status: Tier 2 implementation plan, 2026-10-26. Phase-0 inventory and headless
baseline recorded in [editor coverage](server-editor-coverage.md#server-editor-coverage). The two-client
graphical demo exposed the [recorded regressions](server-client-evidence/server-editor-demo-regressions.md#server-editor-demo-regressions)
and is paused. The [common dependency handshake](server-module-dependencies.md#server-module-dependencies)
comes first, followed by the server-provided catalog in the normal workbench.
The equipment prototype is still in place.
Parent: [server architecture](rollnw-server-live-world-architecture.md#rollnw-server-live-world-architecture).

Local checkpoint (2026-10-27): dependency exchange/loading works with a separately
started loopback server. Server-enabled clients now use the
[local connection lifecycle](server-local-connections.md#server-local-connections): filesystem recents or
`--edit-host` start an owned server, while server recents or `--edit-connect` attach
to an existing endpoint. Startup/readiness/error reporting and owned shutdown are
covered by process tests. Use the explicit authentication bypass for this step.
Server verification, GNS trust changes and user authentication are deferred.
This does not complete the normal workbench or server-provided catalog migration.

The result should feel like a shared document: open a project, edit together,
see changes, and leave knowing that accepted work is saved. The server owns the
complete current project. Local editing starts that server automatically;
joining an existing workspace uses the same editor protocol.

This plan covers every **existing authored-data mutation**, plus the document
and resource access needed to use those editors remotely. Camera movement,
selection, panels, rendering, and drag previews stay local. Gameplay actions
belong to the future gameplay protocol. New conversation/code editors, offline
merging, version control, and a full game server are not prerequisites for this
migration. The editor protocol must leave room for the game server without
trying to implement it here.

<a id="legacy-framing-and-data-2"></a>

## Framing and data

1. Frame: move project ownership out of the graphical client without losing
   editing features, visual behavior, or saved work. Finish in usable slices.
   Keep the old local editor available until coverage is complete; never let it
   silently write a server-owned workspace as a fallback.
2. Get data: inventory command handlers, typed backend calls, native mutations,
   script entry points, and filesystem writes. Read actual imported documents.
   UI command names alone do not identify mutations or permissions.
3. State cost: local editing gains process startup, serialization, loopback
   traffic, and durable-save latency. Remote editing adds network delay and asset
   transfer. This is an ownership/features change, not a claimed speedup.
4. Transform: UI intent -> bounded typed edit batches -> server validation and
   document changes -> durable complete project state -> outcomes and subscribed
   updates -> client replicas and rendering. File operations use that boundary too.
5. Simplify: reuse existing native rules, project formats, command UI, GNS,
   serializers, and the current subscription/retry work. Extract shared rules
   rather than write another equipment, terrain, or blueprint implementation.
6. Define done: every inventoried authoring operation works through the protocol
   with two clients, survives restart, and appears in the saved whole project.
   There are no direct client writes to authoritative documents.
7. Verify: each family gets mutation parity, conflicts, reconnect, persistence,
   and UI checks. Full renderer-on/off suites and supported-platform CI gate
   replacing the default local editing path.

<a id="legacy-observed-inputs"></a>

### Observed inputs

The existing project is a `rollnw.json` manifest and resource roots. Module
metadata and blueprints use JSON; a CAF area contains tiles and placed objects,
including nested inventories. Scripts and binary resources also belong to the
project. Maps, meshes converted at runtime, and client caches are derived data.

An actual import during this review used:

```sh
./build/tools/client/rollnw-client import --json \
  tests/test_data/user/modules/DockerDemo.mod \
  /tmp/rollnw-editor-plan-_383mrqg/DockerDemo
```

It produced 14 files totaling 36,949 bytes, including a generated area-map cache.
`shared/areas/start.caf.json` was 17,359 bytes: a 4x4 area, 16 tiles, and six
placeables. `rollnw.json` was 334 bytes; `shared/module.ifo.json` was 1,493 bytes.
The existing `pl_agent_001.utc.json` fixture is 5,513 bytes. These are observed
small fixtures, not production size distributions or performance measurements.
Placed objects in this imported area have resource references and locations,
but no durable editor identity. The area's legacy `id` is `-1`.

ASSUMPTION: common edits change one property, an inventory layout, or a small
selection of transforms/tiles — affects batching and conflict granularity.
Actual edit rates and larger module distributions must be captured in phase 0.

ASSUMPTION: one host owns an actively edited workspace; external tools submit
resource replacements through that owner — affects write coordination. Direct
out-of-band file changes must be detected, not silently accepted or overwritten.

Stable data: document identities, resource bytes until replaced, dependency
order, and rules/profile schemas. Volatile data: pending requests, changed fields,
drag previews, selected documents, and presence. Only authored state and retry
outcomes require durable publication; hover/drag frames and presence do not.

Known bounds include 18 equipment slots, the current 1,024-item edit limit, and
2..32 dimensions for newly created areas. The current transport accepts 64 KiB
messages; the equipment document limit is 4 MiB. Preserve domain validation, but
do not adopt the equipment document limit as a general module-size limit.
General document/transfer limits are a phase-1 deliverable: advertised, checked
before allocation, and tested with clear oversized-input rejection.

Platform: the working headless host is Linux, with a process-global kernel and
mutable Smalls runtime. The graphical client renders independently. The host's
owner thread is the mutation boundary; native object pointers and VM references
cannot be borrowed by arbitrary workers. Client packaging/lifecycle must work on
every supported client platform before this becomes its default editing path.

<a id="legacy-dominant-costs-and-limits"></a>

### Dominant costs and limits

For R changed rows, B bytes in their affected documents, and K subscribers,
validation starts with a linear pass over R plus native lookups and rule work.
Reusing whole-document serializers costs a traversal of B even for a small edit;
the backing store determines additional write amplification. Publishing deltas
costs up to K copies of the encoded change; snapshot recovery sends full document
bytes. Measure these stages independently on the host and clients.

Before/after preparation retains affected data until the commit completes.
Pending requests, history, subscriptions and resource caches need separate byte
caps; exceeding one rejects or pauses new work explicitly. A second client adds
its own replicas and asset cache, while the local host duplicates some state
already loaded by the graphical client. That memory/startup cost is part of the
baseline, not free infrastructure.

The migration temporarily maintains old and new routing paths. Limit that
maintenance cost by porting one operation family at a time and deleting its
obsolete branches at cutover. If a family cannot preserve current semantics,
keep it on the legacy path for legacy workspaces and block it in shared ones;
do not introduce a second writer to make it appear supported.

<a id="legacy-patterns--conventions-found-9"></a>

## Patterns & conventions found

These are concrete reuse points and current obstacles, not proposed APIs.

| Evidence | Consequence |
| --- | --- |
| [Command execution](../tools/client/command_bus.cpp:153) and [context/result types](../tools/client/command_bus.hpp:109) | The bus invokes local handlers; context includes pointers, native handles, prompts, and undo callbacks. Keep that UI interface local. |
| [Typed backend mutations](../tools/client/toolset_backend.cpp:4471) | Placement, transforms, tiles, and inventories also bypass named command execution. Route these entry points explicitly. |
| [Edit application](../tools/client/object_edits.cpp:5230), [appearance side effects](../tools/client/object_edits.cpp:5895) | Reuse validation and native rules; separate mutation results from global visual epochs and UI history. Some Smalls policies mutate before their full result is captured. |
| [Tile batches](../tools/client/area_tile_edits.hpp:13) | Existing before/after arrays and preflight/write split are useful. Tile erase and attached doors form a coupled operation. |
| [Document saving](../tools/client/object_document.cpp:107), [file publication](../tools/client/resource_document.cpp:387) | Serializers exist, but saves currently originate in the client. Per-file results/rename do not establish a durable multi-document commit with its request outcome. |
| [Area creation/deletion](../tools/client/area_commands.cpp:267), [blueprint publication](../tools/client/blueprint_edits.cpp:727) | Authoring includes filesystem creation/deletion and dependency publication, not only in-memory setters. |
| [Blueprint reference jobs](../tools/client/blueprint_operations.cpp:167) | Reuse frozen inputs, checks, progress, and recovery evidence; current per-file publication must move behind workspace commit. |
| [Retired equipment prototype](../tools/server/DEVELOPMENT.md) (`lib/nw/server/edit_workspace.hpp:54`, `tools/client/edit_session.hpp:9`) | The prototype demonstrated request/result and reconnect behavior. Its actor-only documents, immutable source bindings and SQLite layout overlay covered only equipment. |
| [Project loading](../lib/nw/kernel/Kernel.cpp:324), [resource declarations](../lib/nw/resources/ResourceManifest.hpp:13) | Reuse project loading and dependency precedence. Container declarations are not a manifest of immutable resource versions. |
| [Dialog snapshot](../tools/client/dialog_document.hpp:77), [UI script command bridge](../tools/client/script_commands.cpp:244) | The dialog path is currently a viewer. Script-driven UI still routes through client callbacks and needs the same mutation audit. |
| [Existing links](../tools/client/CMakeLists.txt:45), [server library](../lib/nw/server/CMakeLists.txt:1), [.clang-format](../.clang-format:1) | Client core already links `nw-server`. Put extracted headless helpers there; no new RPC framework or library target is needed. Follow existing flat structs, free functions, spans, namespaces, and formatting. |

<a id="legacy-coverage-ledger"></a>

### Coverage ledger

Phase 0 turns these families into an operation-by-operation checklist with the
actual caller, owning document, validator, save path, undo behavior, and test.
Each newly discovered mutation must be classified before default cutover.
The [phase-0 ledger](server-editor-coverage.md#server-editor-coverage) now supplies that checklist for
130 static command IDs, direct backend/UI calls, scripts and filesystem writers.

| Family | Existing entry points to migrate | Data that must be saved |
| --- | --- | --- |
| Details and metadata | `toolset_backend.cpp` property/boolean/int-element/locstring/strref/local-variable commands; module and area properties | Affected fields in their owning area, blueprint, or module document |
| Creature/item editing | Appearance, body parts, accessories/colors, classes/levels, feats, spells, item model parts/properties; current equipment protocol | Complete authored object data and nested item ownership/layout |
| Inventories | Creature, placeable, item/container, and store placement/removal; all workbench drag routes | Items plus their actual containing document; identity and ownership survive moves |
| Placed objects | Placement, duplication, deletion, move/rotate/scale, triggers/encounter regions, encounter spawn points, sound radius/resources | Object lifecycle and spatial/collection fields in CAF areas |
| Tiles | Brush strokes, selection edits, tile lights, erase with doors; `area_tile_edits.*` | Tile rows and any coupled object deletions as one edit |
| Area lifecycle | `area_commands.*`, `area_creation.*` | Area resource and affected module/catalog metadata; generated maps remain derived |
| Blueprints | New, Save As, Update, nested dependencies, reference scan/apply/restore; `blueprint_*` | Created/replaced resources and all affected instances, including unopened documents |
| Workspace/resources | Project import/init, manifest/resource enumeration, resource bytes, shared preview-test actor setting | Whole project membership, writable resources, and project-level settings |
| Save/history/lifecycle | `object_document.*`, `workspace.*`, save-all/close/quit commands, reference-job completion | Durable outcomes; pending state and personal history stay client-side |
| Read-only/currently external content | Dialog viewer, scripts and other resources without an existing native editor | Read/catalog/transfer support now; validated resource replacement provides a path for tools without adding a new text/graph editor |

Camera, tabs, selection, filters, renderer settings, previews of an unsubmitted
drag, command prompts, and local preferences remain client work. Console/script
entry points must not bypass the ledger: unrestricted client-side evaluation is
not a way to mutate a shared project's accepted state.

<a id="legacy-architecture-decision-4"></a>

## Architecture decision

Use one authoritative, always-saved workspace and one versioned editor protocol
for both local and remote editing. Each workspace has one mutation owner. A
client retains presentation state and replicas; it submits intent and renders
accepted results. Move existing behavior in families, preserving native rules.

The workspace must own **complete current project documents and resources**.
An imported `.mod` is an input; it cannot remain necessary as an unchanging
baseline under a growing set of special-case overlays. Reopening the workspace,
opening a complete saved project representation, and capturing a playtest must
all describe the same accepted authored content.

Do not expand the current equipment SQLite sidecar into the assumed storage
design. Its tests describe a prototype. General persistence is a required
phase-1 decision, bounded by the contract below; no database or custom journal
is selected by this plan. Existing project formats and serializers remain the
interchange/read representation. The open storage decision is recorded at the
end of this issue and blocks claims of complete autosave.

<a id="legacy-persistent-identity-and-protocol-data"></a>

### Persistent identity and protocol data

- Identify workspace, document/resource, authored object, and request separately.
  Keep runtime incarnation and native object handles local. An object keeps its
  authored identity through moves/reorders; duplicate creates a new identity;
  deletion leaves an explicit tombstone for outstanding references/history.
- Allocate identities at the host and persist them with the documents that use
  them. Paths, ResRefs, array positions, tags, and display names are not identities.
  Decide the native document metadata schema in phase 1 and verify round trips.
- Extend the editor's versioned handshake with supported operations, schema/rules
  compatibility, resource manifest identity, limits, and resume information.
  Incompatible versions reject explicitly; never silently fall back to local
  mutation. Editor evolution need not change the broker/gameplay wire contract.
- Use explicit operation-family headers and homogeneous row arrays. A request
  identifies its workspace, stream/sequence, operation, targets, and expected
  field/component versions. Variable strings/bytes use bounded owned payloads
  and offsets. JSON may remain the encoding for these authoring messages; raw
  C++ memory layouts, native `TypeID`s, callbacks, and `CommandContext` never cross
  the wire. Do not add a universal arbitrary-field setter or reflection RPC.
- Define allowed property fields and domain operations explicitly. Resolve stable
  schema field IDs into runtime offsets once per loaded schema. Client inspector
  row numbers and UI names cannot select arbitrary memory or authorize a write.

<a id="legacy-batch-transform-contract"></a>

### Batch transform contract

| Transform | Input -> output | Owner/lifetime and failure behavior |
| --- | --- | --- |
| Lower edit intents | Captured selection IDs and typed values -> owned operation batches | UI owner; no retained DOM/native pointers. Reject unsupported operation or full pending queue before submission. |
| Decode/admit batches | Bounded bytes plus authenticated session index -> validated headers/rows | Transport owns incoming bytes until copied/decoded. Reject unknown version/kind, malformed counts, invalid IDs/UTF-8, overflow, or unauthorized scope before allocation/mutation. |
| Prepare document changes | Ordered batches plus current documents/rules -> affected before/after data, dependency checks, prospective result | Workspace owner. Validate the entire coupled edit before publication; stale targets, non-finite values, invalid ranges/ownership and conflicting rows reject the batch. |
| Commit document changes | Prepared document/resource writes/deletes, identity metadata, revisions and request outcomes -> durable commit identity | Store owns prepared bytes until completion. All-or-nothing recovery across affected documents and outcomes; uncertain storage stops further writes pending recovery. |
| Publish updates | Durable commits -> document/catalog deltas and correlated results | Owner publishes only committed revisions. Repeated requests recover outcomes; same ID with different payload rejects; expired retries reject without reapplying. |
| Install replica batches | Snapshot or ordered accepted changes -> client document state and renderer invalidations | UI owner applies once; gaps trigger resnapshot, stale replies cannot target a new tab. Never re-run gameplay callbacks to reconstruct edits. |
| Transfer resources | Manifest IDs/digests and bounded chunks -> verified cached resource bytes | I/O work owns buffers/files; reject wrong digest, invalid offset/path or quota overflow. Publish only complete resources; partial downloads are not usable project content. |

Every implementation uses the batch path for count one. Session/workspace
lifecycle and one active presence target are true singletons. Data tables use
indices; strings, diagnostics, large resource bytes, and undo payloads stay out
of frequently scanned request headers. The dominant scans are linear over changed
rows, with predictable operation-family dispatch. Random native lookups happen
at resolution boundaries; existing object/Smalls APIs require short-lived native
borrows, never pointer-based network or worker protocols.

Some existing setters mutate and then capture policy side effects. Extraction
must separate those writes from UI publication and make every affected field
recoverable. Do not acknowledge or notify observers while preparation is partial.
Prefer already-prepared native batches; where audited policy requires owner-only
staging, capture complete before/after data and prove rollback on failure. An
operation whose effects cannot be bounded/restored is not ready to migrate.

<a id="legacy-concurrent-editing-history-and-saving"></a>

### Concurrent editing, history, and saving

Conflict units follow the edit: a scalar/localized-text field, object transform,
inventory layout, ordered collection, or affected tile rows plus door dependencies.
Document revisions order snapshots and notifications; a single document-wide
revision must not reject all unrelated edits to different objects in one area.
Coupled operations validate their full read/write dependencies atomically.

Two people changing independent fields should both succeed. Conflicting writes
to the same field return current state and retain the rejected intent for review.
Initially localized text commits as a conditional field replacement, matching
the existing editor. Character-by-character text merging/CRDT/OT is outside this
migration; there is no current native shared code editor to migrate.

The client keeps a bounded ordered pending queue and correlation records, not
one global optional equipment request. Coalesce only unsent drag/slider intent;
never alter a submitted request. Edits that depend on earlier pending results
wait for those outcomes. Rendering uses transient previews without pretending
they are accepted document data. Queue pressure is visible; committed edits are
never dropped to keep up.

Personal undo/redo submits conditional inverse/forward batches through the same
validation and persistence path. Remote changes don't enter another editor's
history. Complete history transitions wait for both the outcome and matching
view. Preserve existing undo coverage, explicitly mark unsupported reversals,
and don't clear every editor's history to complete a blueprint job.

Replace server-backed dirty/save prompts with saving/saved/conflicted/disconnected
state. Closing a tab is local; it does not discard accepted edits. Closing while
requests are unresolved must preserve/reconcile them, not imply failure or
blindly resend under new IDs. Ctrl+S can act as a wait-for-saved action during
transition; it cannot be the only path that writes the real project. Export and
preview capture wait for relevant pending edits and pin complete committed state.

<a id="legacy-documents-and-assets"></a>

### Documents and assets

The server provides the project catalog, document snapshots, subscriptions, and
an ordered dependency/resource manifest. A snapshot at sequence S plus changes
after S must form a consistent view; bound buffered changes and resnapshot if
the client falls behind. Adds/deletes and catalog changes participate too.

Keep display replicas separate from cached resource bytes. Use verified local
dependencies when they match the manifest; fetch missing project resources in
bounded batches. Preserve resource precedence and prevent ambient client overrides
from changing what the shared project means. Missing dependencies are reported
explicitly. Network I/O must not enter synchronous renderer resource lookups.

Commands/results, resource chunks, and transient presence need separate queue
budgets and scheduling. Test that a large transfer cannot starve edit outcomes.
Keep the existing tab-eye behavior; cursor streaming and per-frame presence
updates add no requirement here. Resource replacement uploads complete bytes
first, then commits a revision-checked reference through the editor protocol.

<a id="legacy-component-design-and-implementation-map-2"></a>

## Component design and implementation map

Create only the files needed by the phase being implemented. New names below are
planned locations, not an instruction to create empty framework scaffolding.

| Component / files | Responsibility, reuse, and boundary |
| --- | --- |
| Modify `lib/nw/server/edit_workspace.{hpp,cpp}`; add `edit_project.{hpp,cpp}` | Replace actor/layout ownership with a full document/object/resource catalog and project lifecycle. Reuse kernel project loading and serializers. Owner keeps native objects and indexed authored IDs; reject unsupported/corrupt project schemas. |
| Add `lib/nw/server/edit_store.{hpp,cpp}` after phase-1 decision | Own complete project persistence, identity metadata, request outcomes, recovery and captured revisions. Existing per-file save and equipment-store code are evidence/reuse candidates, not sufficient contracts. One concrete implementation; no pluggable storage interface. |
| Modify `edit_protocol.*`, `protocol_json.*`, `transport_gns.*`; add `edit_resources.*` | Versioned operation batches, document subscriptions, bounded asset transfer and resumption. Reuse GNS/authentication; do not duplicate broker logic or introduce arbitrary remote command execution. |
| Add `lib/nw/server/edit_objects.*`, `edit_areas.*`, `edit_blueprints.*` incrementally | Move the headless validation/application parts of `tools/client/object_edits.*`, `area_tile_edits.*`, `area_creation.*`, and blueprint operations. Reuse `nw::objects` equipment/transfer transforms. Return owned changes/invalidations; no RmlUi, SDL, command prompts, or client undo closures. |
| Modify `tools/client/command_bus.*`, `toolset_backend.*`, `edit_commands.*`, `script_commands.*` | Explicit local-presentation vs editor-submission routing. All typed backend and Smalls UI mutation paths use the same submit boundary. Retain prompts and renderer options locally. Shared mutation checks use target ownership, not just the active tab. |
| Modify `tools/client/edit_session.*`, `edit_connection.*`, `workspace.*`; add `edit_resource_cache.*` | General replicas, stable identity bindings, bounded pending/history, resnapshot, resource cache, and saved-state UI. No client writes to host documents; failed responses keep recoverable intent. |
| Add `tools/client/edit_host.*`; modify client application/CLI and `tools/server/main.cpp` | Managed local host using existing SDL process patterns from `project_import.cpp`. Structured readiness/credentials, port selection, one workspace owner, owned shutdown and restart. Dedicated/manual hosts retain independent lifetime. |
| Modify `project.*`, `object_document.*`, `resource_document.*`, area/blueprint commands, workbench/viewport and UI scripts | Remove authoritative file/mutation work family by family. Keep file pickers, local cache installation, presentation, and optional export destinations. Reuse serializers rather than write a network-specific duplicate object format. |
| Modify server/client/root/test CMake and CI; extend existing test families | Headless shared edit helpers in existing `nw-server`; client already links it. Add protocol/store/process tests and migrate existing semantic tests to shared helpers while retaining UI tests. |

`nw-server` must remain renderer-free. Existing low-level object APIs use native
handles inside one owner thread; this is an API boundary justification, not a
reason to put handles in the editor protocol. C++ remains explicit data structs,
free batch functions, owned vectors/spans and straightforward tagged dispatch.

<a id="legacy-data-flow"></a>

## Data flow

```mermaid
flowchart LR
    UI[Editor gestures and commands] --> Q[Typed pending edits]
    Q --> H[Local or remote workspace host]
    H --> V[Validate and prepare affected documents]
    V --> S[Save complete project changes and outcomes]
    S --> P[Publish committed updates]
    P --> A[Client A replica]
    P --> B[Client B replica]
    S --> C[Capture content for export or playtest]
```

Rendering never waits synchronously for that round trip. The single workspace
owner orders mutations. Workers may hash/encode captured bytes or scan frozen
documents; they don't touch its mutable kernel/VM. Reuse existing isolated
blueprint worker patterns for work that needs a separate kernel. Start with a
correct serial owner; worker pools and group commits require measured evidence.

<a id="legacy-build-sequence"></a>

## Build sequence

Each phase ends with a demonstrable result and its tests. Do not convert all
handlers before proving the save/reconnect boundary.

<a id="legacy-0-freeze-the-editing-coverage-and-measure-the-starting-point"></a>

### 0. Freeze the editing coverage and measure the starting point

- [x] Expand the ledger into actual handler/direct-call/file-write coverage,
  including UI scripts, console paths, and project settings.
- [x] Capture existing semantic examples and real fixture/project sizes, including
  larger areas and assets; measure the current native save boundary. See the
  [baseline and limits](server-editor-coverage.md#legacy-baseline-and-verification).
- [x] Map semantic/presentation separation points, operation permissions, existing
  limits and missing transport quotas. Extract helpers only as the first saved-
  project proof needs them; no production behavior changes in the inventory.
- [ ] Capture graphical gesture/frame and Saved latency during the two-client
  checkpoint; retain them as the starting UI baseline before broader migration.

Exit: an auditable coverage list and measured headless baseline, with graphical
measurements explicitly carried into checkpoint 0a. The inventory is ready for
that checkpoint; networked latency/capacity and whole-project durability are not
claimed by the audit.

<a id="legacy-0a-hands-on-checkpoint-one-server-two-graphical-clients"></a>

### 0a. Hands-on checkpoint: one server, two graphical clients

The 2026-10-26 attempt did not pass. Both clients displayed the shared creature,
but inventory rejected its body variant, labels differed, other creature tabs
were hidden, and the shared-document command guard blocked normal shell controls
(including Quit). The user also identified the missing resource/blueprint
browser. That browser is absent because no complete project/catalog is opened
through this protocol. See [demo regressions](server-client-evidence/server-editor-demo-regressions.md#server-editor-demo-regressions).

The next hands-on checkpoint must begin in the normal project workspace with
the resource/blueprint browser available. It must exercise a supported edit,
second-client update and persisted restart through that UI. Shell repairs alone
do not satisfy this gate; complete saved-document work below and the necessary
project/catalog opening path are prerequisites. Do not present the isolated
equipment view as the normal editor.

Keep the equipment fixture below as a focused regression check while building
the complete workspace path. The user-facing checkpoint above replaces the
earlier plan to demonstrate this fixture before the broader protocol migration.

- [ ] Build and verify the pending graphical equipment integration with both
  renderer and server support; resolve blockers to launching two client windows.
- [ ] Start one local host with the equipped `transforms.mod` fixture and an
  isolated state database. Connect two graphical client processes to that host
  with distinct editor names and stream IDs, using the same local asset roots.
  The prototype used a connection file. For current connection instructions see
  [Build and run](../tools/server/DEVELOPMENT.md#build-and-run).
- [ ] Open the same creature in both windows. Move items between pack cells and
  equipment slots from each client; inspect pushed visual/layout changes, viewer
  presence, saving feedback, personal undo/redo, and conflicting edits.
- [ ] Record the phase-0 graphical baseline using separate `ROLLNW_CLIENT_EDIT_TRACE`
  outputs; distinguish frame dispatch-to-present from request-to-Saved and physical
  display latency. Include a tab switch while a response is pending.
- [ ] Disconnect/reconnect one client and restart the host to observe recovery
  of accepted layouts. Record setup friction, confusing states, missing feedback,
  and correctness failures as concrete follow-up work in this issue.

Exit: the user can interact with both windows against the same authority and
review the behavior directly. This checkpoint exercises the equipment prototype;
complete project saving and asset distribution retain their later phase gates.

<a id="legacy-1-prove-the-complete-saved-workspace"></a>

### 1. Prove the complete saved workspace

- [ ] Settle persistent identities, on-disk document metadata, and the store
  decision below. Preserve existing project format interoperability.
- [ ] Open/import a native project at the server; edit a placed object's name
  and transform using bounded typed requests. Save the complete affected CAF,
  identities, revision, and outcome together under the chosen recovery contract.
- [ ] Read the result with a second client, restart the host, and independently
  reopen the complete saved project. Test add/delete/reorder identity stability
  and one transaction touching two documents before relying on the store.
- [ ] Provide an explicit conversion/recovery path for the equipment prototype's
  saved layouts. Never delete its existing store or silently ignore accepted work.

Exit: all three readers agree on the whole authored data; no unchanged source
module is required to reconstruct an equipment overlay. Kill/failure tests cannot
produce a successful receipt for missing or partial project changes.

<a id="legacy-2-make-opening-a-workspace-sufficient"></a>

### 2. Make opening a workspace sufficient

- [ ] General catalog/document subscriptions, consistent snapshot plus updates,
  resource manifest/cache, and bounded transfers through the existing transport.
- [ ] Local managed host startup/readiness/shutdown; preserve the manual
  `rollnw-server --module` path. Surface startup errors and interrupted saving.
- [ ] Exercise a second client with no project copy, including a project-owned
  custom asset. Verify available base dependencies against the host manifest.
- [ ] Introduce protocol capabilities so unported controls are visibly unavailable
  in the new workspace, with no writable local fallback.

Exit: open a project once, join it from a second client, see the same documents
and assets, edit the phase-1 fields, and reconnect without manual folder copying.
Non-loopback remote use also needs an authenticated deployment path; passing
loopback tests is not evidence that public hosting is ready.

<a id="legacy-3-move-object-editors-and-inventories"></a>

### 3. Move object editors and inventories

- [ ] Port details, localized strings, variables, appearance, progression,
  feats/spells, item properties and every inventory owner/workbench route.
- [ ] Replace actor-only replicas and the global single pending edit with the
  general queue. Implement granular conflicts, conditional history, and change
  invalidations for properties and visuals.
- [ ] Move allowed Smalls edit policies to the owner and test all side effects;
  UI scripts continue submitting explicit intent.

Exit: two users can independently change different fields and undo their own
work; conflicts are explicit; equipment appearance/layout and all existing
single-user semantics match the current editor after reconnect/restart.

<a id="legacy-4-move-area-and-spatial-editing"></a>

### 4. Move area and spatial editing

- [ ] Port placement, duplication, deletion, transformations, region points,
  encounter/sound edits, tiles/lights, and tile/door coupled operations.
- [ ] Keep continuous drag/brush previews local; submit completed gesture batches.
  Install incoming changes without corrupting a pending local gesture.
- [ ] Rebuild derived navigation/maps/render state from accepted changed rows;
  stale worker results are discarded by revision.

Exit: two editors build in one area, save automatically, restart, and reopen
identical authored content. Concurrent non-overlapping edits coexist. Geometry,
door hooks, inventory previews, selection, and visual refresh have no regressions.

<a id="legacy-5-move-resource-lifecycle-and-multi-document-work"></a>

### 5. Move resource lifecycle and multi-document work

- [ ] Port new/delete areas; blueprint new/save-as/update; nested dependencies;
  reference scans, apply, cancel, restore, and progress over unopened documents.
- [ ] Move import/init and shared project settings to workspace operations.
  Provide revision-checked resource replacement for files without a native editor.
- [ ] Make coupled publication atomic and recovery repeatable. A cancelled
  uncommitted job publishes nothing; cancelling cannot erase an already saved
  result. Large jobs report progress and revalidate frozen dependencies.
- [ ] Capture complete committed project snapshots for export/playtest consumers.
  Starting a full gameplay preview process remains the next game-server task.

Exit: a project-wide blueprint update and resource lifecycle operations survive
failure without partial publication or loss of someone else's accepted edits.

<a id="legacy-6-make-the-protocol-the-normal-editor-path"></a>

### 6. Make the protocol the normal editor path

- [ ] Every ledger entry is migrated or explicitly presentation-only. Remove
  obsolete authoritative client mutation/save branches and equipment-only protocol
  restrictions; retain pure shared helpers, UI adapters, and read-only viewers.
- [ ] Open Project uses the managed host; Join uses the same protocol. Replace
  ordinary Save/Discard authoring flows with saved-state/pending-outcome behavior.
- [ ] Stop direct external-file and console mutation from bypassing the workspace
  owner. Provide explicit intake/reload or a clear conflict diagnostic.
- [ ] Package matched client/server/protocol versions. Fail clearly on mismatch.
  A renderer build without networking must not silently retain a second editing
  architecture after cutover; a read-only build can remain optional.
- [ ] Run complete renderer-off/on suites, real-process collaboration/failure
  tests, visual interaction checks, and supported-platform CI before release.

Exit: the existing editor's authored-data features all work through one protocol,
alone and together, with complete project persistence. Git/version control,
offline workspace merging, shared vaults and gameplay remain separate work.

<a id="legacy-critical-details-and-acceptance-evidence"></a>

## Critical details and acceptance evidence

Correctness cases must include:

- Independent edits in the same area; same-field conflict; coupled edits;
  permission revocation; stale/deleted target; reordered and duplicated objects.
- Snapshot while commits arrive; duplicate/lost/delayed outcomes; reconnect after
  server restart; expired retry window; a response arriving after a tab changes.
- Failure before/after durable publication; disk full; interrupted multi-document
  commit; incomplete resource download; checksum mismatch; another workspace owner.
- Undo/redo across remote changes; deletion/history conflicts; pending edits on
  close; project replacement while requests or jobs are in flight.
- Native document round trips retaining all fields/nested items, not only the
  fields shown in a particular editor. Derived-cache failure cannot turn an
  acknowledged authored save into lost work.
- Path containment, invalid/corrupt schemas, finite-number/range checks, duplicate
  row targets, count/byte limits, and resource/rules mismatch. Reject deliberately;
  do not clamp authored intent silently or permit arbitrary client file paths.

Reuse `tests/rollnw_client_object_edits.cpp`, area/tile/creation/blueprint/document
and command tests for semantic parity. Extend `server_edit_collaboration.cpp`
and process probes; add `server_edit_project.cpp`, `server_edit_store.cpp`, and
`server_edit_resources.cpp` for new boundaries. Instrument representative user
gestures, not tests that merely repeat an encoder's implementation.

Measure UI event-to-preview latency, request queueing, validation, serialization,
durable commit, acknowledgement, replica install, resource bytes, and peak memory
separately. Whole-area serialization may dominate a small edit; observe it before
adding chunked storage or delta machinery. More worker threads cannot remove
network/durable-save latency. No platform-specific affinity/SIMD work is part of
this migration without a demonstrated hotspot.

Proposed initial responsiveness gate, not a measured result: local small edits
should reach Saved within 100 ms at p95 on the development fixture after warmup;
drag feedback should appear by the next rendered frame without synchronous I/O.
Record a fixed run before implementation and revisit the target explicitly if
real projects invalidate it. Measure frame-time changes against the same local
scene, and repeat latency checks during bulk transfer and delayed network tests.

<a id="legacy-open-decisions-before-implementation"></a>

## Open decisions before implementation

These questions are tracked here as part of this local issue, not implicit TODOs.

1. **Complete workspace persistence — phase 1 blocker.** Specify the authoritative
   project representation, atomic multi-document/outcome publication, crash
   recovery, metadata placement, cleanup, and a complete backup/export path.
   Prototype the smallest implementation using existing serializers/publication
   work; measure bytes rewritten, commit latency, and recovery. Plain rename of
   each file is not sufficient evidence, and the equipment SQLite overlay is not
   the accepted general model. Do not implement a custom database by default or
   select another backend without reviewing its concrete cost and recovery proof.
2. **Authored identities/schema — phase 1 blocker.** Decide where document/object
   IDs live in native JSON and how legacy import, duplication, deletion/undo,
   reference updates, and older serializers preserve or reject that metadata.
   Identity cannot depend on loaded-array order or a native handle.
3. **Content/deployment bounds — phase 2 gate.** Set measured document/asset/cache
   and pending/history caps; pin dependency resolution; define authenticated
   non-loopback access before describing remote collaboration as shipped.
4. **External editing — phase 5 gate.** Define how external tools publish resource
   replacements and how unexpected local file changes are detected. Keep one
   writer; no silent filesystem-watcher merge policy.

<a id="legacy-simplification-and-verification-of-this-plan"></a>

## Simplification and verification of this plan

The simplification pass keeps one owner, one protocol, the existing command UI,
native transforms and project formats. It removes duplicate mutation logic,
per-frame durable writes, full-project copies for ordinary small network edits,
and the need for a new RPC/service/job framework. Read-only viewers remain
read-only. Gameplay, offline merging, text CRDTs, and an offline asset compiler
are not folded into this task.

Initial planning inspected the caller, mutation, save, script and protocol paths,
imported a real fixture and checked links/examples. The subsequent
[phase-0 audit](server-editor-coverage.md#server-editor-coverage) expands that evidence with the command/
direct-call/write ledger, 609 real project areas, native save measurements and
selected semantic test results. It implements no protocol migration and makes
no capacity or whole-project durability claim. Later phase gates remain unchecked
until their implementation evidence exists.



## Current coupled-property status

Sound Placement is connected to the normal Details combobox through profile-owned
choice records and one generic atomic integer/boolean batch. Linux headless
acceptance covers pointer/keyboard input, publication cancellation, actual-server
standalone and placed edits, reacquired Details, personal undo/redo, exact native
JSON/CAF saves, forced-stop UUID recovery with changed live handles, and two-peer
conflicts. Client code does not map NWN field names or option labels to writes.
The legacy local command remains a local path; received controls use the common
authoring queue. No new sound-specific protocol was introduced.

The remaining acceptance is the normal graphics shell's automatic invalid-root
refresh and selection restoration, plus graphical/Windows checks. The following
implementation sections retain the initial design and dated evidence; statements
about work being "next" there describe those earlier checkpoints, not current
status. The [top-level index](server-client-plan.md) owns current priorities.

### Coupled integer/boolean gesture implementation (Tier 2)

Patterns/data: BrowserIntegerEdit currently queues one field; WorkspaceCaptureQuery
and ObjectAssignmentBatch already capture/commit up to 128 field groups across
16 owners atomically. Sound placement has three choices mapping to two profile
boolean fields. Existing Details controls are the common one-row case.

Decision: first remove the client-only singleton restriction. Queue a contiguous
vector of integer/boolean targets with expected/desired values and element indices,
plus one publication lease/request. Existing controls enqueue a batch of one.
Capture all rows once and submit one intent only after every expected value and
reply target matches. Reject empty/oversized batches, unsupported primitives,
extra assignment families, malformed offsets and stale replies without submitting
any row. Client queue owns values until submission/cancellation; no native writes.
The normal UI lease must remain current for every field before advancing.

Cost on Linux/Windows CPU: one bounded vector per gesture, linear capture/reply
processing and existing wire/storage costs; no measured latency claim. Reuse the
existing schema/capture/intent codecs and personal history. No sound names, field
numbers or gameplay rules enter the protocol. No new transport version.

Implementation: browser_authoring.hpp/.cpp, object_workbench_view.cpp and
client_application_workbench.cpp; update existing scalar tests and add mixed
boolean/integer batch plus all-or-nothing stale-row coverage. Use plural advance
API. Then supply profile-defined choice mappings through existing information
records and bind the existing combobox. The latter remains unimplemented until
verified end-to-end with undo/recovery; batch queue tests alone do not enable it.
No reflective VM call or profile table lookup is added per frame by this step.

Batch queue implementation verified (2026-11-15): BrowserIntegerEdit now owns
1..128 assignment rows; advance_browser_integer_edits captures the rows together
and publishes one intent only after complete reply/expected-value validation.
Existing controls enqueue one row and use the same path. The normal shell checks
the publication lease and each displayed field before advancing. Unexpected
assignment families, extra columns, unsupported primitives, stale values and bad
boolean replacements reject without a pending intent.

`integer-gesture-batches-valid`: 44 client-authoring and 14 received-control tests
pass, including mixed boolean/integer-array-element submission and late-row
stale/invalid rejection with no consumed sequence. Client and both test targets
build with -j2; format/diff checks pass. Initial test fixture had an invalid array
extent, correctly rejected by the codec, and was corrected to length six for
element five. No wire or persistence format changed. The profile-defined choice
records and sound combobox binding are still pending; graphical/Windows runtime
behavior has not been verified.

### Profile choice records contract

Use the existing information-record transport, adding a toolset-only
`authored_object_choices_v1` provider with one profile-local integer `property`
argument. Flat value-type rows contain property, option, current option, label,
schema, field, element, expected and desired integers. Repeated option rows form
one atomic replacement batch; labels and schema/member names come from the
profile, not client or transport policy. Property IDs are scoped to this provider
and are not object identities or wire feature tags.

NWN1 property 1 is sound placement: three options, two assignments each (six rows),
read from an existing SoundState after proving the component exists. Zero/one
source domains are explicit; reject invalid field values, unsupported property
IDs and wrong owner types. Preserve batch output on failure through the existing
record capture boundary. The client must bind the provider/property selection to
the same Details publication and validate all option rows against its manifest
before enqueueing a batch. Option records are not write grants; ordinary capture,
field comparisons, scope admission and durable commit remain mandatory.

This first provider step modifies authored_text.smalls, information_records.smalls
and profile.smalls, with native record roundtrip tests for all source combinations
and rejection paths. No GUI/network format change and no core NWN fields. Cost:
O(selected owners) profile reads, six inline rows per Sound, maximum sixteen
owners per request. Common case is one Sound when opening its combobox, not a
per-frame schema scan. Exact bounds/labels/assignments are testable; no latency
claim. Next connect Details property metadata and the normal combo to these rows.

Profile provider verified (2026-11-15), `profile-choice-records`: all 13
AuthoredTextRecords tests pass. `authored_object_choices_v1` is declared toolset-only
and emits six inline rows for sound placement. The new roundtrip test checks all
four zero/one source combinations, exact labels/schema/member names, current
option and before/after values, and proves reads leave the source fields unchanged.
Unknown property IDs, non-Sound owners, gameplay-client requests and out-of-domain
source values reject. Existing Details v2 records remain unchanged. The C++ test
uses Runtime's existing vector argument API; no compiler API was changed.
Build/format/diff checks pass. Client choice record decoding, publication leases
and combobox binding remain outstanding; this is not enabled editing acceptance.

### Client choice decoding (Tier 1 within coupled-edit migration)

Reuse validate_record_selections/validate_information_records and the existing
BrowserIntegerAssignment payload. Existing text/spell column resolvers are private
and tied to their role bindings; this decoder needs only the explicit nine-column
v1 shape, resolved in one metadata pass (no new generic reflection framework).
Input: 1..16 owner/provider/property selections and complete correlated records;
output: owned option headers (key/label/first/count) plus flat assignment rows.
Provider is a manifest view ID, not an NWN name in C++. Require 1..128 rows per
property, contiguous increasing option keys, one current option, consistent
labels/targets/expected values across choices, valid int/bool scalar or fixed-array
members and unique fields per option. Reject malformed metadata/payloads atomically.

Implementation: new workbench_choices.hpp/.cpp in client core and focused tests
using actual profile records plus malformed payloads. No UI integration or native
lookup in decoding. Cost is bounded metadata scans and sorting <=128 rows only
when installing choice records; no per-frame work or latency claim. This extends
the existing client batch flow without changing server permissions or formats.

Decoder evidence (2026-11-15): `client-choice-diagnostics` passes all four
WorkbenchChoices tests. Actual profile records survive wire roundtrip and resolve
without local native objects; ten malformed payload variants reject without
replacing prior output, and a bad second property cannot publish the valid first
property. Invalid selection/column metadata also preserve output. Earlier
`client-choice-decoding` additionally passes all 44 client-authoring regressions.
Errors retain row/option/schema/field breadcrumbs via error_context.

Implementation uses one metadata pass for the nine named columns, owned option
headers and a flat assignment vector; schema/member IDs are resolved from the
received manifest. No profile names or SoundState fields exist in client decoder
policy. Build/format/diff checks pass. Remaining: declare the choice provider and
property on Details, acquire records under the current view/UI lifetime, bind the
existing combobox and prove actual edit/undo/recovery behavior.

### Details choice publication metadata (Tier 1)

Extend the profile Detail projection with choice provider name/property/current
key and publish it as authored_object_details_v3. Preserve v2's exact twelve
columns through an explicit projection for existing consumers. The installed UI
binding selects v3's fifteen columns. Received rows resolve provider names to the
same manifest's view IDs using select_workbench_choices validation; no labels,
SoundState fields or profile-local property IDs become client policy.

Input remains bounded complete Details records (<=16 owners, <=128 visible rows).
Output adds two cold row IDs (provider/property), reusing edit_value for current
choice, and a generic integer_choice editor kind. Reject missing/incompatible
providers, nonpositive property IDs, negative keys, mixed scalar/text/choice
bindings or nonzero unbound metadata atomically. No choices are auto-opened, and
no mutation is enabled until the combo receives its matching publication.
Cost is bounded per-publication metadata resolution plus eight bytes per Details
row; no new VM calls or frame-loop lookups. Reuse the existing record lifecycle
and snapshot builder. Test actual v3-to-row resolution and invalid-provider
atomic rejection, alongside v2 compatibility and existing workbench tests.

Details metadata verified (2026-11-15), `details-choice-metadata`: all five choice,
41 workbench-text and 13 authored-record tests pass. The installed binding selects
v3; v2 explicitly retains its original twelve columns. Real Sound placement rows
resolve to the manifest's choice provider/property/current key and carry no
scalar assignment or localized-text binding. Missing provider names reject with
context and preserve the prior snapshot. New rows use the generic integer_choice
kind; normal combobox acquisition/interaction is not connected yet. Focused core
and test targets build with -j2; full shell build/graphical acceptance follows
widget integration. No protocol or persistence frame was changed.

### Choice acquisition lifetime (Tier 1)

Reuse BrowserDetails' selected-text receipt, timeout, install-before-applied and
retirement helpers. Add one selected-choice demand keyed by owner/provider/property
under the existing Details publication. The widget owns the installed flat choice
copy; BrowserViews owns transport interests. Common case (no open choice control)
is idle with no request. A selected row opens one ordinary information-record
request; it never polls a native object or opens a document.

Selection changes close the old request and clear only this consumer's choice
copy. Root/session/metadata replacement uses existing Details cancellation and
reset handling. Received current option must match the displayed row. Malformed
or stale replies fail the child, preserving usable Details; cleanup uncertainty
continues to require connection reset. Bound outstanding interest count grows by
one (root/text/choice), all sharing existing two-transfer pacing. No new wire type.

Implement in browser_details.hpp/.cpp and widget state/clear helper; exercise
explicit loading, publish-before-acknowledgment, idle retirement, close-before-
acceptance, and stale current option with the existing headless Details fixture.
Cost is one small demand plus a bounded owned copy only while selected. Actual
combobox click/keyboard binding and mutation acceptance remain the following step.

Acquisition verified (2026-11-15), `choice-lifecycle-ordered`: all 31 selected
choice/Details/text lifecycle tests pass. The three choice tests exercise
publish-before-applied, temporary interest retirement without repeated requests,
close-before-acceptance, stale-current-option failure with usable Details, and
explicit recovery. Closing/reopening the same row before a network tick resets
its copy publication, causing a fresh request instead of reusing a failed/cleared
child. The initial fake provider violated ascending manifest names; correcting
the fixture preserved its selected ID and exercised the real protocol checks.
Full client and rollnw_test builds pass with -j2. No graphical launch.

Next interaction step: render/open the existing combobox for integer_choice rows,
show loading/failure without blocking navigation, populate received option labels,
and queue the selected rows as one BrowserIntegerEdit. Preserve a provider/
property/current-option lease with the queued gesture as well as the Details
publication: closing the popup clears its temporary choice copy, but must not
discard an already queued valid gesture. The shell must validate this logical
choice lease rather than requiring every hidden component field to have its own
visible scalar row. Test pointer/keyboard/cancellation before actual-host editing
and undo/recovery acceptance. Sound placement remains unenabled until that step.

### Queued choice publication checks (Tier 1, 2026-11-15)

Patterns: `BrowserIntegerEdit` already owns the bounded assignment rows;
`client_application_workbench.cpp` checks the displayed publication before capture.
The existing scalar check requires each component field to have a visible row,
which is incorrect for a profile-declared logical choice spanning hidden fields.
Reuse these paths rather than add a separate sound operation or retain the popup.

Input is one queued gesture containing 1..128 integer/boolean assignment rows,
plus an optional provider/property/current-option identity. Output is a current/
stale decision against the displayed external Details snapshot. Common scalar
gestures retain their per-row expected-value checks; choices match the logical
row and require every assignment owner to match the displayed object. Changed
publication, owner, provider, property or current option rejects the gesture.
The caller still fences the active tab/session, and server admission remains the
write authority. Popup destruction does not destroy the gesture's identity.

Implementation: `browser_authoring.hpp` owns the optional flat lease;
`workbench_choices.hpp/.cpp` provides the row-batch check; the shell calls it
after its active-tab check. Linux client CPU cost is a bounded owner scan and
Details-row scan for a choice, with a small optional value in each queued gesture.
No additional heap allocation, native-object lookup, transport frame, or measured
speedup is introduced by the check. The copied choice rows already belong to the
gesture. Existing scalar searches retain their previous behavior. Metadata is
stable within a publication; current values and publication change on refresh.

Verification: `choice-gesture-lease` passes all seven choice tests and 44 client
authoring tests. New tests discard the popup copy and destroy the local object
before validating the queued gesture, then reject stale publication, owner,
provider/property, current value, editor kind, nonexternal data and empty rows.
Scalar coverage rejects a missing row, changed expected value and changed array
element. Both `rollnw_browser_test` and `rollnw-client` build at -j2. This proves
the queued lifetime check, not combobox interaction or actual-host sound editing;
those remain the next acceptance gates. No graphical or Windows check performed.

### Received choice combobox interaction (Tier 1, 2026-11-15)

The existing Details combobox now accepts `integer_choice` rows. This reuses
`VirtualComboBox`, the selected-choice acquisition lifecycle, pointer tokens and
the integer assignment batch. There is no new widget, sound-specific wire
operation or client-owned mapping from placement names to component fields.
The legacy local sound control still uses its existing local command path.

Input is one selected Details row and its complete received choice mapping
(bounded to 128 assignment rows). Output is one owned `BrowserIntegerEdit`
containing the chosen option's contiguous rows and logical publication lease.
The singleton UI selection uses the existing batch mutation path. Linux CPU
work is a bounded option-label copy on receipt and assignment-row copy on commit;
the temporary vectors live only with the active combo/queued gesture. No
performance claim is made. No extra request is issued from rendering.

Opening creates a loading placeholder using the combo's existing geometry. The
visible status markup is not an option; it cannot submit. Receipt replaces it
once with escaped profile labels. Error diagnostics remain visible without
blocking navigation. Escape cancels loading or a ready combo. Selecting the
current option closes without an edit. Busy authoring leaves the selection open
without queuing a second gesture. Invalid option ranges or mismatched received
owner/provider/property/current/publication reject before queuing. Pointer
tokens retain provider/property/publication; keyboard input validates the current
DOM publication. External paths do not consult a local native object.

Changed files: `object_workbench_view.hpp/.cpp` (rendering, selection, click
identity, keyboard and commit) and `rollnw_client_browser_workspace.cpp`
(headless interaction tests). The simplification is reuse of the current combo,
receipt and batch queue rather than another sound-placement editor/protocol.

Verified with `choice-widget-interaction`: all 16 received-control, 31 selected
choice/Details/text lifecycle and one native sound-combobox tests pass (48 total).
New interaction tests cover pointer selection of a two-field batch, escaped
labels, nonselectable loading/error text, Escape while loading, keyboard selection,
stale provider/property and DOM publication rejection, retained queued identity
after popup destruction, and unchanged native mutation epoch/local undo history.
Production client and test executable build at -j2. Initial test compilation
needed an explicit `nw::kernel` namespace; the corrected build and runs pass.

The control is connected to the production queue, but actual-host sound placement
commit, refreshed display, personal undo/redo and persistence acceptance remain
next. These headless checks do not establish graphical or Windows acceptance.

### Owned-server sound placement acceptance (2026-11-15)

Added `ClientReceivedTextPanel.SoundChoiceCommitsRefreshesUndoesAndSavesThroughOwnedServer`
using the existing owned-server/headless workbench fixture. Tier 1 verification:
input is a real sound fixture converted to native blueprint JSON with both
placement fields initially zero; the server sees only the native project. Output
is a committed two-row gesture, refreshed profile Details and the final native
file. The test uses ordinary catalog/object/record requests and the real combo
capture/apply handlers, not a fabricated choice mapping or direct submit intent.
Test cost is one temporary imported fixture, child server and bounded network
waits on Linux CPU; it launches no GPU client. No production change was needed.

`sound-choice-connected` passes (one test, none skipped). It loads Details v3 and
profile choices from the server, selects Random Position through the popup, and
advances the normal integer batch queue using the same publication check as the
shell. The server reports committed; reacquired Details reports option 2. Personal
undo commits and reports option 0; redo commits and reports option 2. Client
mutation epoch and local undo count remain unchanged. Clean owned-server shutdown
produces JSON equal to the original document except for SoundState.positional and
SoundState.random_position changing from 0 to 1. Whole-document equality checks
that unrelated fields were preserved. Test runtime reported 3.194 seconds; this
is harness duration, not edit latency.

The test explicitly closes/reopens the root and publishes received Details before
acknowledging each installation. It proves reacquisition, not automatic shell
refresh of an already displayed control. Remaining coupled-property acceptance:
placed sound UUID recovery, two-peer disjoint/conflicting gestures and personal
undo, crash/restart durability, automatic refresh interaction and graphical/
Windows checks. Existing generic batch tests cover atomic capture rejection, but
are not substitutes for those connected cases. Build at -j2, clang-format,
`git diff --check` and the 129-command ledger check pass.

### Area-owned sound placement acceptance (2026-11-15)

Extended the same connected workbench scenario to a one-tile native CAF with one
sound and explicit area/sound UUIDs. Tier 1 test refactor: a shared fixture method
accepts the two observed source cases, standalone blueprint and placed object;
there is no added production format or operation. It opens the existing toolset
area view, selects the sound's received ObjectHandle, and sends the same record
and atomic assignment batches. Cost is one additional small fixture/owned-server
run. The test still avoids client-native writes and preserves existing bounds.

`sound-choice-placed` passes both connected tests, none skipped. The new
`PlacedSoundChoiceCommitsRefreshesUndoesAndSavesWholeArea` test verifies option
0 -> 2 -> undo 0 -> redo 2 through real combobox/server admission. Clean shutdown
saves the entire CAF equal to the original except the placed sound's positional
and random_position fields becoming 1. Area/sound UUIDs and all other area data
are included in that equality check. The standalone case also passes after
sharing the scenario. Build at -j2, clang-format, whitespace and command-ledger
checks pass. This establishes area ownership and clean-shutdown durability;
it does not establish recovery after a crash or a changed live ObjectHandle.
Those and two-peer conflict/undo acceptance remain the next connected checks.

### Placed sound crash recovery (2026-11-15)

Tier 1 acceptance adds `WorkspaceStartup.SoundPlacementBatchRecoversByUuidAfterHostCrash`
to the existing owned-process recovery fixture. Input is a native one-tile CAF
with explicit area/sound UUIDs and a second decoy CAF with different UUIDs. The
test acquires the real server manifest, resolves the two SoundState field IDs,
captures both values and submits one compact assignment batch. This complements
the connected widget test; it does not duplicate the popup implementation.
Cost is two short-lived CPU-only server processes and bounded waits; production
interfaces, storage and protocol remain unchanged.

`sound-choice-crash` passes, none skipped. After the committed response, the test
SIGKILLs only its owned child and requires the source CAF to remain byte-for-byte
equal to its pre-edit contents. On restart it requests the edited area without
first loading the decoy, asserts a different live sound ObjectHandle, and captures
both placement fields as 1. Clean shutdown then produces the whole expected CAF,
including source marker/UUID preservation; the decoy remains byte-for-byte
unchanged. Thus the accepted two-field edit recovered through durable bindings,
not a saved source file or reuse of the old handle.

Linux build at -j2, focused recovery test, formatting, whitespace and the
129-command ledger check pass. No GPU application was launched. Windows runtime,
two-peer conflicts/personal undo and automatic shell refresh still need separate
acceptance; single-peer restart evidence does not establish those behaviors.

### Two-client coupled-field acceptance (2026-11-15)

Tier 1 adds `WorkspaceStartup.TwoSoundClientsRejectPartialBatchesAndKeepPersonalUndoIndependent`
using two connections, independent caches and authoring streams against one
owned server. Input is one placed sound with positional/random_position/volume
initially zero. Field IDs resolve against the server manifest. Output is checked
by capturing all three fields from both peers after each relevant transition,
then comparing the whole saved CAF. Cost is one small temporary project/server
and bounded CPU/network waits; no new production abstraction or protocol.

`sound-choice-two-peers-guards` passes, none skipped. Peer A sets Positional with
one two-field batch; peer B sets volume to 64 from its earlier disjoint capture.
Both personal undo/redo sequences preserve the other client's fields. A stale
Random Position batch has a conflict on positional while random_position is
still unchanged; the whole batch rejects and both peers still capture {1,0,64}.
A fresh overlapping Everywhere edit blocks peer A's old undo. Peer B can undo
its own overlapping edit, restoring {1,0,64}; peer A's old undo remains rejected.
Clean shutdown saves the exact expected area with placement {1,0}, volume 64,
and all other data preserved.

The first test draft incorrectly expected peer A's old undo to become valid when
peer B restored the original values. The initial run exposed that assumption;
the existing slot-version design explicitly forbids refreshing guards solely
because values match, and `RemoteSameSlotAndChangeAwayAndBackKeepPersonalCompensationConflicting`
already tests that contract. The connected test was corrected to retain this
remote change-away-and-back protection; no server conflict checks were relaxed.
See the retained [slot-version design](server-client-evidence/history/040-slot-version-design-findings-retained-for-the-next-gate.md).

Build at -j2, focused connected test, clang-format, whitespace and command-ledger
checks pass. These tests explicitly reacquire views after transitions; automatic
shell refresh, graphical behavior and Windows runtime remain separate acceptance
work. They prove this coupled-field scenario, not all remaining editor families.

### Choice state at the Details refresh boundary (2026-11-15)

Inspection of shell refresh found a publication edge case: same-owner Details
replacement retained the previous combobox row. Ready choice copies would later
fail their publication check, but a still-loading choice had no installed copy
to trigger that cleanup and could remain selected against a new row publication.

Tier 1 fix in `object_workbench_view.cpp`: each new external Details publication
clears owned combobox/choice state, including loading selections. The existing
sync step hides any previously active popup when owned state has been cleared
without a document. Input is replacement Details plus prior transient UI state;
output is the new publication with no inherited popup selection. Any queued
gesture retains its old publication and is rejected by the existing check.
No new request, state flag, protocol or native-object access. UI cost is clearing
the selected owned copy at publication and two existing popup-ID lookups when
sync finds no active combo; markup is cleared only for a still-visible popup.
No runtime performance improvement is claimed.

Reused the headless widget and choice-lifecycle fixtures rather than constructing
another shell or network harness. New tests replace Details while choices are
loading and ready, verify stale click rejection and popup removal, and reopen
against the new current value without reusing the old mapping. A separate ready
but unapplied reply is cancelled after replacement; it is not acknowledged or
installed, and cleanup preserves the newer title/value/publication.

`choice-publication-refresh` passes all 19 received-control tests (including
both owned-server sound scenarios), 32 selected choice/Details/text lifecycle
tests and one native sound-combobox test: 52 total. Production client and test
executable build at -j2. Formatting, whitespace and command-ledger checks pass.
This fixes and tests the publication boundary. The complete renderer/shell
invalid-root -> reacquisition -> selection-restoration loop has been inspected
but is not yet exercised end to end by these tests; full automatic refresh,
graphical and Windows acceptance remain open.

### Remaining normal-shell acceptance

2026-11-15 user check: changing Sound Placement recreates the area scene;
viewport dragging reportedly moves no objects. This is failed graphical
acceptance, not covered by the passing headless choice tests. The server's
`WorkspaceAuthoring::Impl::prepare_spatial_cuts` explicitly falls back to root
invalidation for propset effects, explaining the Placement rebuild. A correct
fix must refresh the affected visual/overlay without leaving stale sound data
or rebuilding unrelated area content. Dragging remains under investigation:
`client_application_pointer.cpp` starts object drags only on the Objects surface,
while the initial area surface is Properties. Confirm the active surface before
attributing the report to selection, surface picking or spatial submission.

Follow-up: the user reports dragging fails on Objects as well, and item editing
visibly refreshes both viewport and Details like a forced re-selection. The tab
restriction therefore does not explain the drag failure. The invalid-root branch
in `client_application_browser.cpp` releases the workbench, clears Details and
reacquires/restores selection; stable in-place visual and Details updates remain
required. Do not count reacquisition tests as meeting that requirement.

Tier 1 diagnostic step: the input is a selected-object pointer press/motion on
the Linux client; the output is a reason for an otherwise silent rejected drag.
Reuse the existing Output warnings, without new gesture state or protocol. Empty
space remains silent. Checks already present in the path supply missing-context,
pending-edit, stale-subscription, missing-surface and cancelled-coordinate-frame
reasons. Cost is warning-string/output storage only on rejection; no performance
claim is made. A gesture is a genuine singleton pointer interaction, retaining
the existing batch spatial path. Done for this diagnostic step means building
the client and preserving rejection semantics; actual runtime failure diagnosis
and the movement fix remain open. The production client builds successfully;
no graphical reproduction has been run by the agent.

The silent drag cancellation is now located and corrected: the SDL event loop
compared every active drag owner with `state.smalls.active_object()` before
dispatching each event. Server scene identities are deliberately not published
to that local script selection, so the next motion event cancelled a server
drag before the new diagnostics or server-scene validation ran. The local
selection guard now applies only when there is no retained browser drag
selection. Server drags retain their existing subscription/context/scene and
viewport validation in `update_area_object_drag`; local drags retain the original
guard. The production client builds and installs to `bin`; all 17 existing
headless input tests pass (`server-drag-input-guard`). These tests cover input
routing, not a graphical end-to-end server drag. Runtime confirmation remains
pending; the separate area/Details re-selection issue is not fixed by this guard.

Follow-up runtime evidence: dragging now moves the sound radius sphere but leaves
its marker behind. The received-area assembler omitted `area_object_editing`,
unlike the local viewport. This classified sound/door/placeable/waypoint models
as static candidates while their dynamic overlays moved. Tier 1 correction:
reuse that existing rendering option for toolset-mode received areas; game-mode
classification and static tile classification remain unchanged. No new layout,
protocol, ownership or lookup mechanism is needed. The cost is loss of static
batching for movable toolset objects on the client, matching the local editor;
frame-time impact is unmeasured. Input is the existing bounded prepared-area
batch, output is the same scenes with editor-appropriate classification.

The CPU-only `NwnAreaScenes.SoundMarkerAndSphereConsumeTheSameSpatialEditWithoutGraphics`
test failed before the fix specifically because the marker was a static
candidate. It now passes classification and shared marker/overlay movement;
the existing authored door pose test also passes (`sound-marker-before` and
`sound-marker-after` evidence directories). Production client and test builds
pass. Actual rendered movement still requires user confirmation; this does not
complete the separate in-place property-refresh requirement.

### Released spatial previews and dependent geometry (2026-11-15)

User evidence after the drag fixes: a moved object jumps to its starting pose on
release, then to the committed destination; moving triggers can reload the area.
The release handler called cancellation before queuing its server intent, so
the initial jump was an explicit client rollback, not a server correction.

Tier 1 handoff change: one active pointer gesture becomes one released preview
while its existing bounded spatial capture/intent is pending. `awaiting_authority`
retains the already-owned before/preview rows and scene lease without owning
pointer motion. No second pose buffer, timer or wire message is added. Rejection,
failed capture/submission, stale scene and disconnect restore the before pose;
a committed outcome retains the preview until the authoritative area update
installs. Camera movement does not cancel the released preview, and new spatial
gestures wait for it. The existing frame boundary rolls back and installs the
authoritative transform together. Cost: one state flag plus existing retained
gesture storage per client; no measured performance claim. Single-pointer
interaction remains a singleton over the batch spatial update/admission APIs.

Production client/test builds pass; 44 authoring, 17 input and two CPU marker/door
checks pass (`released-drag-preview`). They do not exercise the graphical release
handoff, which still needs runtime confirmation.

Trigger/encounter fallback is separately confirmed in `prepare_spatial_cuts`:
any polygon or spawn geometry currently prevents a retained spatial cut. Pure
polygon translation should reuse the existing translated overlay path; rotation,
scale and world-space encounter spawn geometry must be handled explicitly.
Do not remove that guard without testing the corresponding dependent geometry.
The full area/Details refresh regression remains open, including this case.

### Waypoint selection orientation (2026-11-15)

The user reports the released-drag handoff now works, but selecting a waypoint
changes its orientation. A no-movement click starts then cancels a drag, applying
the unchanged spatial row. Initial received-area assembly used the generic
authored-heading matrix; spatial updates/rollback used the existing model-facing
conversion (including the waypoint quarter-turn). Tier 1 correction reuses the
same rendering transform for initial ordinary object models. Authored spatial
rows are unchanged; overlay placement and profile-scaled helpers retain their
separate transforms. No protocol or new profile rule is introduced. Cost is one
additional setup matrix per prepared object; no frame-time claim is made.

`NwnAreaScenes.WaypointSelectionRollbackPreservesInitialOrientationWithoutGraphics`
failed before the correction with a quarter-turn difference and passes afterward.
The existing sound movement and authored-door-pose tests also pass (three CPU
checks; `waypoint-pose-before` / `waypoint-pose-after`). Production client and test
builds pass. Graphical waypoint confirmation remains pending, as do the separate
full-area refresh cases.

### Polygon translation without area replacement — implementation plan

User confirmation: the latest drag handoff and waypoint rendering now look good.
Next Tier 1 correction targets the observed trigger-drag reload. The input is an
existing spatial-effect batch (at most 16 changed owners per retained cut), with
unchanged object-local polygon points. The output is the existing spatial delta;
no geometry transfer is required for translation. The common position-only path
can reuse client overlay translation, selection bounds and retained scene data.
Rotation/scale with polygons, spawn-dependent edits, mixed nonspatial effects and
root edits keep explicit full-refresh fallback. This removes unnecessary work
without adding messages, buffers or object-type-specific protocol policy.
Cost remains bounded effect/owner inspection on the server and existing linear
overlay translation on each client; latency improvement is unmeasured. Done:
server tests prove translation publishes cuts while unsupported transforms retain
fallback; CPU tests prove polygon and picking data translate and undo together.
Graphical and connected trigger acceptance follow those tests.

Implemented: the authority now retains translation cuts for polygon-only
geometry, and the receiving delta validator accepts them only when orientation
and scale match the installed snapshot exactly. Spawn geometry remains rejected.
The existing renderer translates overlay vertices, selection polygon points,
bounds and selection-plane height in place. No wire layout changed.

Verification: three authoring tests pass (translation versus rotation/scale,
ordinary move/compensation, and spawn-dependent fallback); three codec tests
pass, including atomic rejection of mixed valid/invalid batches; one CPU overlay
test passes translation and undo of a rotated/scaled trigger's polygon and
picking data. Evidence: `polygon-translation` and `polygon-translation-client`.
Production client/server and relevant test targets build. Connected trigger and
graphical acceptance are still pending; broader property-driven area/Details
reacquisition remains open.

Connected follow-up: production spatial-host case `/5` now uses a placed Trigger
with polygon points. It passes move, personal undo/redo and another move on the
same subscription after UUID bootstrap; the received polygon points remain
unchanged and the area document is neither downloaded nor cached. The same test
passes forced child termination, replay on restart and clean-shutdown persistence.
Evidence: `polygon-translation-host` (one actual-host scenario, three launches).
Graphical trigger acceptance remains pending. Earlier waypoint/spawn cases retain
their existing parameters and semantics.

The current headless process probe (`tests/rollnw_client_panel_processes.cpp`)
drives Home panels and does not construct a renderer/window/device. Area and
blueprint frame integration in `client_application_browser.cpp` instead obtains
its ViewerSession through ClientRenderer viewport preparation. The NWGFX path
requires initialized Rml/graphics context and a valid viewport; the inactive
renderer path returns null. Therefore the existing probe cannot exercise the
complete area refresh loop unchanged. No replacement shell or speculative
renderer refactor was added solely to turn this check green.

Manual acceptance on a machine where the graphics client runs reliably:

- Open a native area, select a sound, and set Placement from Everywhere to Random
  Position. Without closing the area, verify refreshed Details shows the new
  value and the same sound remains selected.
- Undo and redo through the normal shell; verify the displayed value follows
  both transitions and the selected object remains stable.
- Open Placement while a second client edits that sound. The obsolete popup must
  close on replacement; reopening must show fresh choices. A previously captured
  pointer release must not submit an old choice.
- Repeat with a standalone sound blueprint, switch tabs during loading, and
  close the tab during loading. No stale popup or blocked navigation may remain.
- Record platform/backend and observed result. A prior generic Wayland/GPU check
  is not evidence for this newly enabled control. Windows remains unverified.

The renderer integration has been inspected, and the constituent lifecycle/UI
tests pass; neither fact is a substitute for the above end-to-end check. Keep
this gate open until actual runtime evidence exists.
