> Historical progress index captured 2026-11-18. Earlier “open” statements
> are chronological evidence, not current status. See the
> [current plan](../server-client-plan.md) for active gates.

# Server-owned client workspace — current plan

Updated 2026-11-18. Tier 2. **In progress; full editing is not complete.**
This index owns current status and priorities. Topic documents retain requirements;
archived execution notes record evidence, not current acceptance claims.

## Current status

- Normal server-owned browsing is committed in `a64e57aa4`. The normal shell,
  resource tree, previews, dependency loading and session cache are retained.
- Production authoring supports selected text, scalar/fixed-array properties and
  spatial/spawn edits, and initial Area-member deletion through server admission,
  field comparisons, durable compact
  SQLite records, personal undo/redo and native JSON checkpoints. This is partial
  editing coverage, not a switch enabling every existing editor control.
- Live identity is `ObjectHandle`. Document paths and area-object UUIDs identify
  durable recovery targets. Accepted edits must survive crashes; clean shutdown
  flushes pending native files. Files remain usable in version control.
- Supported schema fields are assignable by default; toolset presentation chooses
  which controls to expose. Transient gameplay state is outside durable authoring.
  Profile rules and field domains stay in profiles, not in the common protocol.
- Normal area opens now opt into sparse spatial updates. Supported movement,
  undo and redo update the installed scene on the same subscription. Unsupported
  dependent geometry still requires resync. Initial UUID bootstrap also resyncs.
- Latest user confirmation validates dragging, retained drop previews and stable
  waypoint orientation. Polygon-only translations now use spatial deltas, with
  seven focused server/codec/CPU-overlay checks passing. An actual-host trigger
  scenario passes same-subscription move/undo/redo, crash recovery and shutdown
  persistence; graphical trigger acceptance remains open. Nonstructural area
  refresh now prepares and exchanges only changed owners while retaining the
  scene, camera and selection (89 focused CPU checks pass). Same-owner area
  Details now retain displayed rows while retiring stale edit controls through
  root/spatial refresh (79 focused lifecycle checks pass). Standalone refresh now
  retains its scene while loading and preserves the camera at same-owner handoff
  (64 CPU loader/handoff/area regressions pass). Equal validated preview records
  now retain the exact scene instance (12 standalone checks pass), avoiding
  reconstruction for text-only edits. Nested grid Details now retain the selected
  Item while ancestor pages are reacquired directly (84 focused CPU checks pass).
  Nested Item scenes now survive parent/Details reacquisition and same-owner
  replacement (86 focused CPU checks pass). Unchanged nested Item preview records
  retain the exact installed scene, with resource invalidation and interrupted
  replacement covered (117 focused CPU checks pass). Store ancestry now restores by current
  membership after stock reordering (66 focused CPU checks pass). Graphical
  acceptance remains open.
- Area and standalone loading now reacquire on explicit server resync within the
  original acquisition lease; rejection/closure never auto-reopen. 153 focused CPU
  checks cover wire classification, recovery and partial-area rebuild. Interrupted
  owner exchange now retains and repairs the scene against the latest compatible
  snapshot, including reverts (70 focused CPU checks pass). Repeated
  nested navigation intent now survives parent/Details reacquisition (67 focused
  CPU checks pass). Resync through the complete shell and graphical acceptance
  remain open.
- Latest Linux CPU evidence: 176 production spatial-update checks and five actual
  host spatial/recovery scenarios passed. The latter includes durable move,
  undo/redo, forced termination, clean shutdown and restart on one subscription
  after bootstrap. See the [evidence archive](../server-client-evidence/README.md).
- New spatial updates still need graphical acceptance. Windows runtime checks
  remain unverified. Prior Wayland feedback does not validate these newer changes.

## Active work and next gates

Membership recovery now has archive validation, detached reconstruction,
destination collision checks and prepared native insertion. The combined
checkpoint transaction stages and publishes collection/tile values, graph indexes
and replacement UUID tables together (99 focused checks pass). Durable lifecycle
coordination and client membership delivery remain open. Cold removal/restoration
replay is now connected to startup recovery (79 focused component checks pass);
four real headless-server tests also pass for journal replay, clean restart and
failed-recovery preservation using a non-NWN profile. Coordinated removed-door exclusion now passes 70 focused checks and 96 ordinary
operation/native-edit regressions. Restoration hook placement, mixed-direction
records and live-edit crash acceptance remain open. Native membership preparation
now supports combined removals/insertions (61 checkpoint/codec checks pass);
131 local terrain/profile/object-edit/checkpoint regressions now pass. Live
retention publication and history-expiry/close hooks are now implemented
(147 focused retention/history/authoring/recovery checks pass). Membership
admission does not yet populate that table. Removal preparation now emits measured
subtree charges, including archives, native/effect buffers, component arrays and
full GC string backing allocations (201 focused component/history/authoring/host
recovery checks pass). Connecting these rows to live acceptance and history
publication remains open. Native membership publication now advances per-collection
runtime revisions, and removal captures reject stale remove/restore round trips
(103 checkpoint/codec/history checks pass). Cold replay derives fresh revisions;
these counters are never persisted. ObjectHistory now retains membership effects
and guards, publishes native deletion, and compensates with the same live handles;
same-stream undo/redo rebasing and cross-stream conflict checks pass (116 focused
history/checkpoint checks). Durable membership history envelope encoding now passes its two new regression
tests and the existing history/checkpoint suites (118 tests, zero skips). This
proves envelope preparation. A real SQLite integration test now verifies deletion/undo
commit-before-publication, retained handles and reopen records (30 operation tests
pass). RNWI v8 bounded removal requests now pass codec/history and authoring
regressions (83 tests). Trusted host removal capture now uses exact grants and
latest accepted source values. Peer capture/grant routing now passes codec, host
and two-peer checks (100 tests); archives remain server-side. Initial deletion now
passes production owner and peer acceptance, retry, stale-comparison, SQL-failure
and recovery checks (53 tests). Deleted roots remain retained for history;
basic production compensation now passes delete/checkpoint/undo/redo with exact
handle retention. Changed-subtree redo rejection and undo SQL-failure preservation
pass (56 host, peer and recovery checks); wire compensation, retries and explicit
grant revocation/reauthorization pass all 15 peer tests. Toolset admission after
scope renewal and denial for stale/closed scopes pass the expanded 16-test peer
suite; end-to-end client resubscription and cross-document UUID collision coverage
remain open. Selected object display capture now reuses full-area projections
without reading tiles or unselected objects (80 capture/subscription tests pass).
Membership delta codecs and bounded chunk transfers now reuse area display rows
and pass protocol/transfer tests. Explicit subscription opt-in and ordered
membership acknowledgment now pass a 308-test protocol/subscription/authoring
regression run. Committed owner publication now retains removal/insertion payloads
within a 64 MiB authority budget (139 capture/subscription/authoring checks pass).
Atomic display snapshot application now preserves tile storage and passes 193
protocol regressions. Browser transfer-state integration now passes 87 browser
checks, including explicit installation and rejected removals. The prepared renderer
membership transform and viewer publication fence pass 12 CPU scene checks and
58 browser Area regressions. Browser prepared membership handoff now passes 59
Area regressions, retaining scene/model/tile storage through acknowledgement.
Insertion asset acquisition/build now accepts compact delta rows directly (13
non-graphics Area scene tests pass). Paced application-loop preparation and
handoff are implemented; 60 Area tests pass and the client builds. Normal Area
opens now negotiate membership updates (browser v8 / RNVI 21); 165 protocol,
browser and connected transport checks pass, including two independent grants.
Production deletion/undo/redo now reaches two real client pumps on unchanged
subscriptions (106 authoring/client checks pass). This exposed and fixed missing
client deletion history and redo invalidation. Combined connected CPU presentation
now verifies module-model acquisition and deletion/undo/redo without replacing
the scene or camera: 54 peer/authoring checks pass. Only the rendering peer
acquires the model; neither peer downloads the authored area. The checkpoint's
failure was a fixture model-kind error, now corrected. Graphical acceptance
remains open. Combined history preparation now accepts an already-validated tile
token alongside membership changes, including inverse value/version checks;
88 terrain/history checks pass. Combined durable history encoding now reuses RNOP
v8 with both guard columns; 89 terrain/history checks pass, including two-Area
owner remapping through undo/redo. RNWI v9 now admits a combined removal/tile
batch through one durable production transaction; 113 codec/history/authoring
checks pass. Combined view updates now retain tile/member rows under one revision
and select them only for explicitly negotiated version-2 peers; older peers
resync. 268 protocol/subscription/browser/authoring/transport checks pass. Atomic
incremental client rendering now passes 217 scene/browser/authoring/transport
checks; normal clients opt in to the combined format after discovery. The combined RNWV v2 membership/
tile payload and atomic snapshot application pass 116 protocol/browser checks;
Both tile/member asset preparation and one render-owner handoff are implemented;
GUI acceptance remains unverified. Restored placements now pass selected-profile
validation against candidate terrain/occupants before live acceptance or cold
replay publication. The door-placement check is shared with local callers;
138 profile/checkpoint/authoring checks pass, including rejected undo followed by
successful retry and atomic candidate-terrain door recovery. Combined capture and
queued submission pass 129 codec/client/live-peer checks. Erase/void gesture release
now uses received-grid group fitting and profile SET hook occupancy to queue one
combined edit; 177 terrain/profile/client/scene checks pass. Full-shell graphical
acceptance remains open. Actual-host combined tile/item-removal recovery now passes
the 11-case terrain/startup suite, including same-subscription combined undo/redo,
denial after area close, SIGKILL, recovery, clean shutdown and a third boot.
The test exposed and fixed tile compensation grants incorrectly depending on
detached membership owners. All 18 peer-authoring checks also pass. A further
actual-host NWN test now builds void/removal from received grid/door poses,
verifies combined undo/redo with the same door handle and subscription, and
recovers the final state after SIGKILL. A grouped eraser case now also expands
one selected cell to two, fits both to ground, and verifies door removal,
undo/redo and crash recovery. Both cases and the 11 terrain/startup regressions
pass (13 total). Graphical gesture acceptance remains open.
Fixed layout charging is shared with blueprint admission
(84 checks pass). Per-owner component array storage is now measured and tested
(121 checks pass). Native text/component capacity measurement also passes 55
checkpoint checks; shared service pools and allocator overhead are explicitly
outside the logical retained-root charge. Live removal admission now composes
these measurements before durable acceptance. Connected deletion and compensation
also pass under the normal host subscription policy, including denial before
opening and after closing the Area (17 peer checks). The existing Delete command
and viewport key now queue capture/submission through a selection-bound removal
coordinator; 70 client/peer checks pass and the client builds. The scene changes
only when the server membership update arrives. A real owned-server backend test
and six command-bus checks also verify Delete/alias routing, rejection without a
handler, and continued blocking of Duplicate. Full-shell graphical acceptance
remains open. Destructive terrain gestures now use combined capture, durable
admission and incremental presentation. Details are in
[terrain/lifecycle work](../closed/server-terrain-authoring.md).

Latest terrain increment: server Tiles Shift-click now picks the received grid
using the browser camera and populates the existing selection panel without a
native Area. Selection outlines now reuse the original viewport overlay renderer;
49 headless terrain/panel regressions pass, but graphical outlines and full-shell
pointer routing remain unverified. Subsequent painting/refresh evidence follows; see
[terrain authoring](../closed/server-terrain-authoring.md#received-viewport-selection--2026-11-16).
Brush fitting now also consumes borrowed received grids (paint/variation/height),
with 50 terrain/panel checks passing. Shift-right-click variation now queues
server tile edits through the existing capture/compare/submit path (99 component
regressions pass). Freehand terrain/group/crosser/height strokes now collect from
received grids, show cell outlines and queue one batch on release; 99 component
regressions pass. Replacement-model stroke previews are now connected with
generation-bound restoration (51 CPU preview/terrain/panel checks pass).
Released previews now retain through their correlated commit and the replacement
scene load (102 component checks pass). Graphical pointer-to-commit acceptance,
sparse tile refresh and remaining light/void/door lifecycle coverage remain open.
Sparse tile codec and bounded transfer primitives now pass 60 protocol checks;
explicit versioned interest negotiation now also passes 120 codec/transfer/
subscription checks. Committed tile rows now join the bounded Area history before delivery (89
terrain/authoring/subscription check executions pass, including SQL failure and
eight-cut eviction). Mixed-cut selection and transport now pass 62 checks, including actual transport
delivery in spatial/tile/spatial order and legacy-peer resync. The existing in-place
tile renderer now accepts explicit received rows without a native Area; two CPU
refresh/preview tests pass. Browser tile receive/install staging now passes 85
lifecycle checks. Changed-cell asset acquisition and scene/snapshot handoff now
pass 59 CPU checks, preserving camera and scene identity. This also fixes received
tile previews incorrectly requiring a native root. Shell orchestration and production
opt-in now build and pass 155 focused headless checks, including normal-open
negotiation and two-client transport. Atomic synthetic catalog replacement now
passes 119 browser/catalog checks, and checkpoint publication now refreshes
authoritative compact tile summaries (45 authoring/transport test executions).
Visible-only client composition and revision-specific image replacement now pass
five local-server/CPU UI checks, including retaining the previous image on failure.
Live coalesced summary publication before checkpoint now passes 45 server test
executions. Same-name tile patches avoid workspace refresh and retain the previous
image (107 browser checks). The real child-server/two-client edit-to-thumbnail
scenario now passes, including a browsing-only peer, paused polling and no authored
Area download; five related minimap/UI regressions also pass. Matching client/server
builds are installed in `bin/`, with GameNetworkingSockets resolved from `bin/`.
Measured summary publication medians are 0.053 ms at the corpus median grid,
0.730 ms at its largest grid, and 14.166 ms for a synthetic 128x128 stress grid;
details and admission-limit caveats are in the terrain document. Graphical
pointer-to-commit acceptance and multi-area latency remain open. Received
empty-tile removal/restoration and model-light index integrity now pass 61 CPU
checks. Subsequent tile-light and destructive gesture implementation is recorded
below and in the current lifecycle status above.
Tile-light clicks now use borrowed received grids and the existing server
capture/compare/submit coordinator. The installed client includes the route;
103 panel/local/client-authoring checks and two socket-enabled coordinator checks
pass. A further 60 CPU scene checks verify all four light-color lanes, render
buffers, black/restore updates, and retained scene/camera/models after received
light-only changes. Full-shell graphical acceptance remains open. The coupled
terrain/object lifecycle now connects native membership extraction, server
admission/retention, durable replay/history, atomic membership-plus-tile views
and erase/void UI. Tile-only commits continue to reject occupied-hook destruction;
coupled commits include explicit removal comparisons. Earlier foundation evidence: local membership changes now use shared
native prepare/publish batches, with 66 terrain/object regressions passing.
Preparation now also reports existing typed failure facts, so capacity/unavailable
errors cannot be mistaken for value conflicts by admission callers.
Source-preserving Area-member archive capture now also passes 62 checkpoint/
identity checks, including accepted nested edits, unknown fields and byte caps.
Explicit-grant removal preparation now passes 63 checkpoint/identity checks,
including nested-content conflicts and nonmutating prepare/discard. Durable
coordinator/retention integration, lifecycle replay and coupled view cuts remain
unimplemented; removal controls are still gated. RNOP v8 now represents bounded
membership archives plus optional tiles, with 75 codec/operation/checkpoint checks
passing and an additional v7 compatibility check. Field-only consumers explicitly
reject lifecycle records until complete structural replay exists. Ready
removal preparations now build RNOP v8 records directly from admitted archives,
preserving tile owner indices and validating the complete byte budget (47 focused
checks pass). This still does not submit or publish lifecycle changes.

1. The original [structure cleanup](../closed/server-client-maintenance.md) is complete;
   its named batch-admission helpers now use plural names (62 tests pass). Eleven
   inspector failures are fixed (141 focused checks); the layout host test passes
   with loopback permission. [Durable Module authoring](../closed/server-module-authoring.md)
   now passes connected Home rename, server undo/redo and shutdown-save acceptance.
   Module name/description batch crash recovery also passes; the text-binding
   schema expectations are corrected (14 tests pass). Two independent clients
   pass disjoint Module edits, stale-field rejection and personal undo/redo that
   preserves the other client's change. Linux CPU Module text gates are complete;
   graphical/Windows checks remain separate.
2. Continue real editing through the existing UI. Use the
   [command and direct-write coverage ledger](../server-editor-coverage.md) to select
   the next unsupported family and prove its end-to-end operation, rejection,
   undo/redo, crash recovery and two-client behavior.
   The active user-visible regression is
   [stable viewport and Details refresh](../closed/server-in-place-refresh.md): property
   edits now retain the area scene through nonstructural root refresh and retain
   same-owner Details through replacement. Standalone same-owner scene replacement
   now preserves the camera. Nested grid Details continuity passes CPU checks;
   nested preview retention and Store ancestry also pass CPU checks. Graphical
   validation remains. Old edit
   authority is retired immediately during refresh.
   [Scalar Variables authoring](../closed/server-variable-authoring.md) now passes Linux CPU
   acceptance for all five controls, server-selected collisions, exact retry/conflict
   handling, personal undo/redo, two-client view replacement, shutdown persistence,
   Module crash recovery and nested waypoint UUID recovery with a changed live handle.
   Graphical/Windows acceptance remains separate. The next bounded operation is
   [same-owner inventory grid relocation](../closed/server-inventory-authoring.md), with its
   native batch, conflict and durability paths verified. Received-page dragging is
   wired and 46 focused headless widget/input/placement checks pass. An actual
   owned-server test now passes widget drop, page refresh, personal undo/redo and
   shutdown-save comparison for both a placed container and its nested container,
   using real ancestor-page subscriptions. Automatic shell navigation restoration
   is wired; 24 widget and 17 input tests pass, including bounded restoration,
   fresh-publication navigation and cancellation on user changes. Connected
   BrowserWorkbench navigation/restoration now also passes move/undo/redo and exact
   shutdown CAF comparison with the owned server (three CAF cases pass). The
   standalone blueprint-reference identity test still fails; its source semantics
   decision remains open. Rendered-shell and graphical acceptance remain pending. Seven nested
   controller tests also pass, including reacquisition and Back through the
   restored parent chain after cancellation. [Terrain authoring](../closed/server-terrain-authoring.md)
   now has a source-backed boundary/contract inventory and native indexed-field
   binding. Door-hook policy is extracted into the
   NWN profile module, shared by existing client callers (43 local terrain tests
   pass). Native selected-field capture/staging/publication now passes seven new
   tests plus those 43 regressions. Public bindings, admission and durability
   have since been connected as described below; UI controls remain unwired.
   Geometry/hook validation is also shared through the NWN profile, with the
   duplicate client validator removed (52 native/profile/local tests pass).
   Cold profile-name/domain binding now compiles to opaque generation-scoped
   field IDs. Selected-profile bootstrap now compiles propset/text/tile metadata
   atomically before readiness (76 bootstrap/binding/native/profile/subscription
   and connected-edit checks pass). The selected-profile tile validation hook now
   forwards explicitly to the shared NWN validator (127 headless adapter/profile/
   terrain/subscription/connected-edit checks pass). Authorized tile capture and
   the shared counter partition pass 202 capture/terrain/assignment/history/
   subscription/connected-edit checks. Typed validation outcomes now distinguish
   policy rejection, source conflict and unavailability, with rooted diagnostics
   and 240 headless validation/editing regressions passing. Prepared terrain
   assignments now check selected values/versions and profile policy, then publish
   native rows with reserved shared counters (255 headless checks pass). The shared
   assignment/history coordinator now handles tile effects and personal undo/redo,
   including field-level rebasing and policy revalidation (312 distinct headless
   checks pass). RNOP v7 now captures stable tile descriptors and replays through
   current roots/public IDs (343 distinct headless checks pass). CAF checkpoint
   leaf patches now preserve unknown fields and unselected cells, with multi-area
   atomicity and stale-token checks passing (97 distinct headless checks). RNHS/RNHI
   v7 now records tile guards, inverses, rebases and retirement through explicit
   tile bindings (145 terrain/history/adapter/operation checks pass).
   Production recovery now reuses profile tile bindings; nine actual-host startup
   checks cover tile replay, clean restart and failure preservation. Production
   tile admission now uses explicit peer grants; controls remain unwired.
   RNWI/RNWC v7 tile batches now pass
   147 terrain/adapter/history/operation checks, including bounded full-size
   encoding and malformed-frame rejection. RNWQ v8 tile capture selectors now
   pass 148 terrain/adapter/history/operation checks. Host capture, durable commit,
   undo/redo and peer grant routing now pass 58 authoring/connected/recovery checks.
   Tile queries are enabled under grants. Real-client area subscription/capture/
   commit now passes local-scope admission, forced server termination before CAF
   checkpoint, exact recovery, a second edit and clean shutdown/restart. Together
   with capture-correlation and client history checks, 55 tests pass. Toolset area
   snapshots now deliver bounded compiled tile field descriptions and generation
   (31 codec/actual-host checks pass); ordinary area bytes remain unchanged when
   metadata is absent. Queued client tile gestures now capture fresh versions,
   reject changed displayed baselines atomically and retain normal reconnect/history
   handling (57 client/actual-host checks pass). The client frame now validates
   the displayed-area lease and metadata before advancing tile drafts, and other
   gesture families exclude pending tile drafts (103 CPU checks pass). A received
   row adapter now maps explicit profile declarations to public field IDs and
   queues only changed fields (59 client/actual-host checks pass). Palette and
   group-selection builders now accept borrowed grids/installed SET assets without
   native Area ownership (45 terrain regressions pass). The existing Tiles panel
   is now wired to a current received grid, with search/folder navigation and
   borrowed selection/light markup (48 widget/terrain checks pass). Viewport tile
   selection, borrowed brush building, paint/preview handling, sparse tile
   presentation and graphical acceptance remain open.
   Terrain,
   creation/deletion and multi-document coverage
   also remain open.
   Two connected peers now pass disjoint grid moves and independent undo/redo,
   with exact final checkpoint comparison. An actual-host SIGKILL/restart test
   also recovers an accepted inventory placement with a changed live container
   handle, then verifies the exact source change after clean shutdown.
   Coupled-property migration is now underway: the client integer/boolean queue
   submits bounded atomic batches through the existing protocol, with 44
   client-authoring and 14 received-control checks passing. Profile-supplied
   choice mappings now pass 13 authored-record tests. Client choice decoding
   passes five tests, including malformed/atomic-batch rejection and Details v3
   provider resolution without native lookups. The 41 workbench-text and 13
   authored-record checks pass, preserving Details v2. Choice acquisition now
   passes 31 lifecycle checks under the current UI publication, including late
   replies and immediate reopening. Queued choice publication checks now pass
   seven choice and 44 authoring tests, preserving a logical choice after its
   popup copy closes while rejecting stale Details. Combobox pointer/keyboard
   interaction now queues the chosen atomic batch, with 48 headless control,
   lifecycle and local-combobox checks passing. A real owned-server sound test
   now passes combobox submission, reacquired Details, personal undo/redo and
   exact native JSON comparison after shutdown for both standalone and placed
   sounds. The placed case preserves the entire containing CAF and UUIDs except
   the chosen fields. Forced-stop recovery also restores both placement fields
   by UUID with a changed live handle, before any clean-shutdown file save.
   Two-client placement/volume edits now pass disjoint personal undo, atomic
   stale-batch rejection and retained conflicts after remote changes away and
   back. Details replacement now closes ready/loading choice popups and rejects
   late replies; 52 focused checks pass. Full automatic shell refresh and
   graphical acceptance remain open. See
   [coupled gestures](../server-editor-protocol-migration.md#coupled-integerboolean-gesture-implementation-tier-2).
   Standalone blueprint inventory moves
   remain blocked by missing durable reference-entry identities; the source
   reference-versus-copy decision is pending, and its acceptance test is failing.
3. Complete graphical checks for current controls and sparse spatial updates,
   plus outstanding platform and connection lifecycle acceptance.
4. Complete the design/acceptance for live checkpoint scheduling and any explicit
   save/version-control integration. Current actual-host checkpoint evidence covers
   bootstrap, shutdown and scheduled live-file publication for a small document.
   The [live checkpoint scheduling design](../server-checkpoint-scheduling.md) defines
   coalesced cold checkpoints, typed backpressure, timing and failure acceptance.
   The initial scheduler is wired into the server loop; 23 focused checks and
   the inventory crash regression pass. An actual connected host publishes a
   17,385-byte file after the quiet interval, then accepts another move through
   refreshed views and publishes the next file state without disconnecting.
   A real 4,291,754-byte area also passes isolated publication checks, with
   7,453,903-byte checkpoint output and two measured owner-thread pauses of
   37.396/34.101 ms. This is synchronous, not a sub-frame latency guarantee;
   all 26 scheduler/authoring checks now pass, including exact publication of a
   full 16-document batch loaded through four-resource catalog requests. Five
   shared-fixture inventory regressions also pass. Large-document batch latency,
   distributions and Windows acceptance remain open. Scheduled SQLite failure
   and a metadata-preserving external conflict in the last of 16 files also pass:
   no files are replaced on conflict, and explicit baseline restoration plus
   storage reopen completes the durable pending batch. Early metadata conflicts
   now name the resource (and expected/actual bytes for size changes); explicit
   baseline restoration permits immediate scheduled retry.

## Requirements by topic

- [Ownership, live world and later connected-world gates](../rollnw-server-live-world-architecture.md)
- [Authoritative commands, persistence, history and vault requirements](../server-command-routing.md)
- [Complete editing coverage ledger](../server-editor-coverage.md)
- [Authoring protocol migration stages](../server-editor-protocol-migration.md)
- [Server identity, trust and stable player/server authentication](../server-identity.md) — Tier 1 keypair/fingerprint shipped; Tier 2 mutual-authentication design recorded, not yet built.
- [Local process ownership, recents, readiness and shutdown](../server-local-connections.md)
- [Shared module/dependency startup contract](../server-module-dependencies.md)
- [Measurement-gated parallel-area investigation](../server-parallel-area-feasibility.md)

Remote trust/roles, shared vaults, travel/handoff, simulation policy and parallel
areas remain separate gated work. Their retained requirements are not permission
to start them before the current editing milestones.

## Boundaries and verification

Use the existing shell, GNS transport, profile reflection, loaders and renderers.
The server owns authoritative objects and authoring admission. Common data
protocols should be reusable by gameplay clients. Modern authored server documents
are native JSON; legacy HAK/base-game reads remain supported. Do not download a
whole project to browse it, add a second UI, or put networking in core resources.

The [audit script](../server-editor-audit.py) checks the dedicated coverage ledger:
`python3 issues/server-editor-audit.py --check-ledger`.

[Historical evidence and superseded prototype documents](../server-client-evidence/README.md)
retain original requirements, measurements and unresolved questions. The archive's
[relocation verifier](../server-client-evidence/verify.py) reconstructs the pre-split
plan and verifies relocated anchors. Equipment-demo results are historical evidence,
not proof of a usable editor. No user databases or project data are removed.
