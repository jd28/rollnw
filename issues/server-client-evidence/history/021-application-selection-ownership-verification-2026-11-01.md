> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-application-selection-ownership--verification-2026-11-01"></a>

### Application selection ownership — verification (2026-11-01)

**Result:** the normal renderer's native accessors now use explicit local-only
ViewerSession accessors. A native waypoint retains its original selection; after
installing a prepared area with the identical full handle, only the explicit
external accessor returns that handle. Local object count and spatial state stay
unchanged, and no authored CAF is downloaded in the fixture.

Captured prepared-area selection now carries its world/subscription/sequence,
request, resource, catalog/service/scene generations and session directory.
Capture and one-shot dispatch validate the active catalog path and membership,
including objects without geometry. Twelve stale/foreign input cases preserve
the previous consumer; reconnect and same-path scene replacement invalidate old
events. Scene replacement also invalidates Details/Classes/list handoffs and
reconciliation through their common current-consumer check. Accepted selection
clears prior inspection/list interests even when picking already changed the
highlight. Area-root selection clears the placed target; delayed replacement
acceptance closes without republishing it. A post-selection control failure
clears the consumer for connection reset.

**Linux evidence:** 191 tests passed with no skips: 32 prepared-scene/consumer,
148 browser and 11 headless creature-workbench checks. Six new selection tests
cover the above, and the existing native-collision check also verifies the local
accessors. Client, server and the three test targets build at -j2. An initial
test used arithmetic on the strong ObjectID type; it was corrected to an explicit
foreign handle. One test initially violated the existing single-transfer limit;
the corrected test finishes the Classes replacement before starting a delayed
list replacement. Final builds contain no warnings/errors; all suites ran
sequentially after build completion. Formatting, profile-boundary guard,
`git diff --check` and byte-identical retained-ledger comparison against
`04f0ccdee` pass. Evidence: `tmp/server-client-verification/selection-ownership-*`.

**Simplification / final self-check:** the existing local accessors, scene owner,
member rows and batch close paths serve the new boundary. No identity map,
secondary selection registry, wire change, GUI markup transfer or per-frame
projection was added. Bounds, ownership, singleton event exception, cost and
failure behavior are recorded above. No performance claim, graphical/GPU or
Windows acceptance is made. Normal prepared-area dispatch and profile-owned
widget binding remain the next integration work; document opening is unchanged.

<a id="legacy-explicit-area-request-to-viewport-lifecycle--plan-2026-11-01"></a>

### Explicit area request-to-viewport lifecycle — plan (2026-11-01)

**Tier 1 within Tier 2 / Frame:** the next integration needs a single owner-thread
driver for explicit demand → discovery → area receipt → referenced assets → scene
installation. Existing fixtures drive these stages manually. Enabling normal CAF
opens immediately would also route server handles into unfinished native-reading
workbench sections (`object_workbench_view.cpp:2030–2298`). Revise the activation
order: implement and expose the complete loading/viewport path now; activate normal
commands only after profile-owned workbench bindings preserve the accepted UI.
The working document route is the fallback; no partial replacement UI is introduced.

**Patterns & Conventions Found:** `browser_views.cpp:331–382` supplies bounded
discovery and explicit catalog-ID area opens; its 14 slots admit only one transfer
at a time. `nwn_area_assets.cpp:157–238` advances one existing asset graph step per
call and publishes only complete files. `browser_area_presentation.cpp` installs
before applied and preserves old consumers until handoff. `viewer_viewport.cpp`
owns the normal ViewerSession, device, camera and draw path. Reuse all four;
`ToolsetBackend::open_server_resource` remains unchanged until UI activation.

**Data / platform / common case:** Linux C++/SDL owner thread and the existing GPU
viewport. One pinned Area has one installed scene plus at most one replacement.
Input is an explicit CAF catalog ID, toolset-overlay demand and current ready
session; subsequent inputs are existing correlated view/resource replies. Output
is the existing BrowserAreaPresentation and scene, with applied queued only after
installation. Bounds remain 4,096 placed rows, 65,536 cells and existing bounded
view/resource/asset queues. Wrong resource, stale world/catalog/service/session,
expired lease or malformed assets fail visibly; there is no automatic reopen.
ASSUMPTION: explicit single-area opens dominate; real navigation rates remain
unmeasured. Scope is stable during a connection, volatile on reconnect; the
pending selection and asset step change on input/replies. No authored CAF reads,
local object creation, cache scan or synchronous network lookup is needed.

**Architecture Decision / Component Design / Data Flow:** add one cold
BrowserAreaLoading record containing the selected resource, request, owned scope,
asset staging, phase and diagnostic. Begin validates before discovery; advance
waits for discovery and existing transfer capacity, opens once, then advances
the existing asset state once per call. Publication/installation occurs at the
caller-controlled render-safe boundary with drained control output. Idle calls
do nothing. A bounded wait uses the existing 120-second lease; receipt and asset
stages keep their existing lease semantics. Ready/applied remain distinct.
Failed staging closes its own request and retains the installed area; failed
control cleanup, viewport initialization or post-handoff failure reports reset-required. Cancellation
releases staging and closes only an unfinished request, including delayed
acceptance; installed consumers close through their existing explicit API.
Scope changes never close a reused request from a different session. Release
parsed discovery staging after successful installation; the scene owns its data.

Expose this through the existing ClientViewerViewport and renderer forwarding
layers. The normal device/session, camera/options and draw path remain the owner;
the server path consumes no ObjectDocument and calls no native tile-grid refresh.
All references are call-scoped; callers own connection/loading/presentation state
and cancel/close before cache teardown. No new protocol, callback interface or
thread. This viewport transition is a genuine singleton; receipt, assets, scene
build and close retain their existing batch transforms.

**Cost / simplification:** one pending asset graph/catalog index plus the retained
installed scene; no second snapshot copy or writable cache. Work is one existing
asset step per advance, followed once by synchronous scene construction at handoff.
Scene build frame cost remains unmeasured and is not claimed bounded in time.
Reuse existing phases/queues below the coarse loading status; avoid per-frame
catalog enumeration, retry loops, full-module acquisition and duplicate renderers.

**Implementation Map / Build Sequence:** create
`tools/client/browser_area_loading.hpp/.cpp`; add its source to the existing scene
library in `tools/client/CMakeLists.txt`; extend `viewer_viewport.hpp/.cpp`,
`renderer.hpp/.cpp` and `renderer_nwgfx.hpp/.cpp` with the prepared-area entry point.
Extend `tests/server_nwn_area_scene.cpp` with complete discovery/receipt/acquisition/
installation, invalid demand, bounded waiting, cancel/retry, stale scope,
replacement retention and failure cases. Build client/server and scene/browser/main
tests at -j2, then run affected tests sequentially.

**Done / verification:** one explicit demand reaches an installed scene and applied
without acquiring the authored CAF. Idle polling opens nothing. Installed HAK/base
winners follow existing precedence; incomplete assets remain unpublished. Cancel
and failure cannot replace the retained area, late acceptance cannot resurrect a
cancelled load, and a changed session cannot close unrelated reused requests.
Verify formatting/profile boundary/retained ledger. Normal command activation,
workbench binding, graphical parity, GPU/Windows runtime and large-area frame
measurements remain explicit acceptance gates after this path is available.

**Implementation / verification (2026-11-01):** the driver and existing viewport
entry point are implemented. The renderer observes the session resource cache,
uses the existing device/session/camera/options/draw path and performs no native
ObjectDocument load or tile-grid refresh. Mount/device failure requires reset,
including when an installed subscription exists; dropping only its local binding
would orphan that interest. Normal command dispatch is unchanged.

Built `rollnw-client`, `rollnw-server`, `rollnw_browser_scene_test`,
`rollnw_browser_test` and `rollnw_test` at -j2. No compiler warnings/errors appeared
in this build. After the build completed, sequential Linux runs passed **200 tests,
zero failures/skips**: 41 selected scene/presentation tests, all 148 browser tests
and 11 `ClientCreatureWorkbench.*` tests. Nine new cases exercise explicit
discovery→receipt→asset acquisition→installation→applied, invalid selection,
discovery cancellation, delayed acceptance and retry admission, waiting/ready
lease expiry, missing-asset replacement retention, drained-control handoff,
session replacement, post-handoff acknowledgment failure and disconnect cleanup.
The complete-path fixture contains deliberately invalid authored CAF bytes;
installation succeeds without acquiring them or creating native objects.
The first run exposed a test clock moving backward after deadline injection;
the fixture now advances its shared clock before draining the queued close.

`tests/profile_display_boundary.cmake`, clang-format validation and `git diff
--check` pass. The retained historical suffix is byte-identical to `04f0ccdee`.
Logs/XML remain under `tmp/server-client-verification/area-loading-*`.
No new wire messages or UI markup are introduced. Existing renderer forwarding
and device-initialization failure handling were compiled, not exercised on a GPU
in this slice. No socket/graphical/Windows acceptance or large-area frame-budget
measurement is claimed. Next gate: bind the existing workbench to server-owned
selection/presentation, then activate normal opens and verify graphical parity.

**Simplification / final self-check:** one explicit pinned-area demand owns staging;
existing bounded discovery, receipt, asset and close batches do the work. No new
transport, retry scheduler, snapshot copy, native replica or second renderer.
Control scans cover the fixed 14-row table; referenced assets advance one existing
step per call. Idle input issues no request, failure is terminal, scope checks
prevent closing reused request IDs, and consumers retain their existing ownership
until handoff. Scene-build cost remains synchronous and unmeasured. The singleton
viewport exception, platform assumptions, error boundaries and remaining gates
are recorded above; no added policy enters the common engine or protocol.

<a id="legacy-local-workbench-information-bindings--plan-2026-11-01"></a>

### Local workbench information bindings — plan (2026-11-01)

**Tier 1 within Tier 2 / Frame:** connect the existing named server information
consumer to a declaration owned by the installed toolset package. C++ must not
infer that Classes means `creature_progression`, and the server must not send UI
markup or executable widgets. This slice completes binding and scoped request
admission for the already implemented Classes adapter. Normal area activation
still waits for the other workbench surfaces; the current document route remains
the fallback. Do not retire numeric Classes before replacement UI acceptance.

**Patterns & Conventions Found:** `tools/ui/rml_smalls_bridge.cpp:210` reads a
local `__toolset_ui_bindings` declaration; `tools/ui/smalls_object_properties.cpp:205`
reads owned rows from `toolset.ui`. That installed UI package already imports the
NWN presentation policy. `object_workbench.cpp:22` resolves existing surface names;
`browser_views.cpp:629` admits named batches against live area/manifest parents.
`browser_area_presentation.cpp:58` validates full server membership and current
scene/session, and its Classes installer reuses the existing widget. Extend those
paths; no core Runtime hook, manifest field, protocol version or GUI schema.

**Data/platform/common case:** Linux C++/Smalls owner thread. Local declaration
v1 is an array of `{surface: string, view: string}` from the explicitly supplied
installed UI module's `__toolset_information_bindings_v1()` hook. Only Classes has
a named consumer today, so the table has zero or one entry. Empty deliberately
means no named surface. Input to selection is that table, one existing surface,
1..16 full Creature handles and a supported language; output is an ordered batch
of NamedInspectionSelection with toolset audience. Names use the existing 256-byte
identifier bound, NUL/invalid UTF-8 reject. Unknown/unsupported surfaces, duplicate
bindings or owners, invalid owners/language, missing hooks and wrong result shapes
fail atomically with contextual diagnostics. No silent numeric-route fallback.
ASSUMPTION: one selected Creature is the common case; production selection rates
remain unmeasured. Declarations are stable until UI reload/service replacement;
object selection and live manifests change independently.

**Architecture Decision / Component Design / Data Flow:** read the local hook
through the existing Runtime into an owned small binding table, retaining no VM
or DOM pointers. The application owner reloads on UI/service replacement, not
per frame. Resolve explicit surface+owner batches into opaque named selections;
existing BrowserViews validates advertised audience and manifest scope. Add a
prepared-area request adapter that checks the current external scene, exact
active catalog path and every member before queuing the named batch. Existing
receipt/Classes installation/rendering remains unchanged. One failed member
preserves all output and queues nothing. No automatic discovery or opening.
The server continues to own rule results, grants and sequence identity; local
bindings do not require matching rule implementations.

**Cost / simplification:** parse at UI binding load, one owned name (<=256 bytes),
then copy <=16 selection names per explicit demand. Membership checks scan the
existing bounded area rows; no local native lookup or extra identity index.
References are call-scoped borrows of the current scene/manifest. No measurable
latency target is introduced and no performance improvement is claimed. Reuse the
existing hook idiom, surface enum, named batch API and read-only widget; omit a
new annotation system, configurable layout, profile equality checks and caching
machinery. Single surface selection invokes the same batch path with one owner.

**Implementation Map / Build Sequence:** add
`tools/client/workbench_information.hpp/.cpp` to `rollnw_client_core` for local
binding read/selection; add the declaration to `tools/ui/scripts/toolset/ui.smalls`;
extend `browser_area_presentation.hpp/.cpp` with the scoped request adapter.
Add fixture tests in `tests/server_nwn_area_scene.cpp`, including an alternate
local UI module with a different view name; extend the existing widget test in
`tests/rollnw_client_browser_workspace.cpp` to use the shipped declaration.
Build client/server/scene/browser/main
tests at -j2, then run affected tests sequentially. Preserve formatting and the
retained historical suffix.

**Done / Verify:** the shipped declaration resolves to its declared server view;
an alternate declaration drives a different name through actual request encoding,
receipt, Classes installation and existing rendering. No native object is needed.
Empty/malformed declarations, unknown/game-only views, wrong surface, nonmember or
stale scope queue nothing and preserve output. Test duplicate/invalid batches and
language propagation. Verify existing cancellation, widget read-only guards and
profile-boundary checks. Graphical/GPU/Windows acceptance and complete normal UI
activation remain later gates; no change in current user-visible dispatch.

**Implementation / verification (2026-11-01):** the local v1 declaration loader,
batch selector and prepared-area request adapter are implemented. The NWN name
is supplied only by the installed `toolset.ui` script. The script contains no
server object reads for this declaration; its result owns only the existing
surface identifier and an opaque information name. The alternate fixture supplies
`progression` instead, and that name reaches the existing inspection wire and
owned Classes consumer. The request adapter checks current world/catalog/service/
session/scene scope, active resource path and complete member handles before
admission. Existing manifest audience/sequence checks remain authoritative for
client admission, with permission still decided by the host.

All **204 affected Linux tests pass, zero skips**: 45 scene/presentation checks,
148 browser checks and 11 headless creature-workbench checks. Four new tests cover
alternate declaration→encoded named request→receipt→Classes install, empty and
malformed declarations, duplicate/invalid owner batches, identifier limits and
UTF-8, language propagation, absent/game-only advertisements and stale or foreign
area inputs. The shipped declaration feeds the existing wire-to-RmlUI test, which
retains escaping and read-only controls for a handle absent from the local object
manager. Failed selections preserve outputs/request counters and queue nothing.

The first integration fixture incorrectly attempted creature graphics construction
with a null RenderService, causing a test-process SIGSEGV. That fixture now
supplies prepared identity rows directly and exercises the real area receipt and
named-presentation lifecycle; it does not claim to test creature geometry.
Its default invalid appearance sentinel was then corrected to a valid wire value.
The initial compile also caught invalid arithmetic on the strongly typed ObjectID;
the rejection fixture now constructs a full foreign handle. Final builds of client,
server and all three test targets pass at -j2 without compiler warnings/errors.
Tests ran sequentially after build completion. Logs/XML remain under
`tmp/server-client-verification/workbench-bindings-*`.

Formatting, `tests/profile_display_boundary.cmake`, `git diff --check` and the
byte-identical retained-ledger comparison against `04f0ccdee` pass. No common
engine, protocol, network payload, UI layout or normal command dispatch changed.
No socket/GPU/graphical/Windows acceptance is claimed. The application owner still
needs to load bindings at UI/service activation and replace them on reload when
normal prepared dispatch is enabled. Missing/malformed bindings must be reported
there, never replaced by a hardcoded name or a numeric-route fallback.

**Simplification / final self-check:** reuse the installed UI hook idiom and
existing surface enum, bounded named selections, area member rows, manifest
admission and Classes widget. The table supports only the one implemented named
widget, not a speculative UI schema. No scheduler, cache, native identity mirror
or additional subscription family was added. Binding reads retain no VM pointers;
selection borrows the current scene only for the call. Work per explicit demand is
O(selected owners × area members), bounded by 16 × 4,096 membership comparisons,
plus the existing manifest lookup; no per-frame projection is added. Performance
is unmeasured. Other workbench surfaces, normal dispatch, numeric-route retirement
and graphical acceptance remain explicit gates.

<a id="legacy-server-creature-sheet-publication--plan-2026-11-02"></a>

### Server Creature Sheet publication — plan (2026-11-02)

**Tier 1 within Tier 2 / Frame:** the existing Creature Sheet template still
refreshes through a local native object. Supply its already supported server
inspection rows to the same installed UI model, preserving the template, labels,
section ordering and stripes. Keep ordinary area activation gated on the remaining
workbench consumers; the working local document route remains the fallback.

**Patterns & Conventions Found:** `tools/client/ui/creature_editor.rml:47` renders
`toolset.ui.rml_model` through `RmlSmallsDataModel`; `toolset/ui.smalls:48` currently
builds it from native inspection rows. `core.inspection.Row` already supplies the
same group/label/value data. `browser_area_presentation.cpp:181` installs fixed
Details/Sheet batches before applied; the received snapshot remains owned by
BrowserViews. `selection_area` checks current scene/session/path/member identity.
Reuse those contracts and the existing Runtime array/struct/ScopedRoots APIs.
No named-sheet duplication, protocol change, core hook or new UI template.

**Data / platform / common case:** Linux owner-thread C++/Smalls/RmlUI. Input is
one selected, installed `creature_sheet` ObjectInspection (or an empty batch to
release the singleton sheet). Existing limits: 16 inspection selections upstream,
128 presented rows including headings, 16 KiB/cell, 1 MiB source batch. Output is
the existing local UI model's owned strings and section/alternate flags; no server
ObjectHandle is published into Smalls. ASSUMPTION: one selected sheet is the common
case; no production refresh-rate measurements are available. Snapshot context is
stable until publication/invalidation; desired owner/surface/language changes on
navigation. Invalid surface/owner/text/count/capacity rejects before UI mutation.

**Architecture Decision / Component Design / Data Flow:** add a call-scoped borrow
of the exact installed fixed inspection selected by full handle, surface and
language. Check current area scope, active resource, membership, installed request
and correlated snapshot; ready-but-uninstalled data is unavailable. A single
selected widget is a true singleton; return a borrowed row from the existing
bounded arrays, never a second registry/copy. Borrow ends before any view mutation.
Unavailable/stale selection requires clearing the old UI sheet before drawing.

Add `publish_creature_sheet_inspections` over zero or one inspection, validate via
the common batch validator, then marshal only row triples to the existing Smalls
UI module. The UI owns one external-source flag: while active, native refresh
callbacks do nothing. Empty publication clears rows and releases that flag; native
refresh works again. Share the UI's grouping/stripe transform between native and
server sources. Stage rows before replacing the model; failure preserves the old
model. Caller publishes only on accepted selection/publication/invalidation, never
per-frame, and dirties the existing data model after a successful change.

**Cost / simplification:** bounded linear row transformation and one temporary VM
array plus the final UI rows per publication. Native sheet refresh gains a bounded
row-triple staging array so both sources use one presentation transform. No timing
improvement is claimed. Scoped VM roots keep temporary values alive; raw VM/DOM
borrows do not escape. The selected-inspection lookup scans at most 16 selections
and the existing bounded area membership rows. No new network work, cached native
objects, schema or alternate renderer. Other collections/appearance stay separate.

**Implementation Map / Build Sequence:** add
`tools/ui/creature_sheet_presentation.hpp/.cpp` to the client core library; extend
`tools/ui/scripts/toolset/ui.smalls` with shared row presentation and explicit
external publication/release; extend `browser_area_presentation.hpp/.cpp` with the
scoped inspection borrow. Test receipt/install/selection/replacement/invalidation
in `tests/server_nwn_area_scene.cpp`; test the actual unchanged RmlUI template,
source buffers released, invalid inputs, local-refresh isolation and release back
to native rendering in `tests/rollnw_client_rml_smalls_data_model.cpp`. Build
client/server/scene/browser/main targets at -j2, then run affected suites sequentially.

**Done / Verify:** server rows render with exact escaped values, original sections
and stripes, without a local owner or rule evaluation. Wrong surface/language,
stale sequence, cancelled/uninstalled rows and changed session/scene are unavailable.
Malformed publication preserves the previous model. Explicit release clears it;
native callbacks cannot overwrite an active external sheet. Original native sheet
test passes. Check formatting, profile boundary, historical ledger, and record
headless evidence separately from outstanding graphical/GPU/Windows acceptance.

<a id="legacy-server-creature-sheet-publication--implementation-and-evidence-2026-11-02"></a>

### Server Creature Sheet publication — implementation and evidence (2026-11-02)

**Implemented:** `browser_area_inspection` borrows the exact installed fixed
inspection by full server handle, surface and language. It checks current
session/catalog/service/scene, active resource and area membership, installed
request/parent/source sequence and snapshot correlation. Receipt alone never
publishes rows. Missing/stale rows return null; the consumer must release the
previous sheet before drawing. No native object lookup or duplicate row registry.

`publish_creature_sheet_inspections` validates the existing bounds and marshals
only group/label/value strings into `core.inspection.Row` batches. Scoped VM roots
hold temporary arrays and structs. The installed toolset UI supplies the same
section/stripe transform for local and server rows, and explicitly owns/releases
the singleton external source. Invalid input preserves the prior model. An empty
sheet remains externally owned; an empty input batch clears and releases it.
No server handle, native replica, rule execution or UI layout travels through this
publication API. The RmlUI template and styles are unchanged.

**Verification:** rebuilt `rollnw-client`, `rollnw-server`,
`rollnw_browser_scene_test`, `rollnw_browser_test` and `rollnw_test` at -j2.
The first UI run caught an unsupported qualified row literal in generic
`Array.push`; changed it to the existing directly imported `Row` form. Also
removed a test-variable shadow warning. After the final build completed, ran
the following suites sequentially: **208 passed, 0 failed, 0 skipped**.

- **47 scene/viewport tests:** includes real fixed-inspection receive/install/
  applied/close, same owner with different surfaces/languages, unrequested and
  reused handles, stale context/scene/service/session/parent/sequence, pending
  receipt, selection change and released source lifetime.
- **148 browser tests:** existing bounded acquisition, view selection,
  correlation and invalidation coverage.
- **13 Creature workbench/RmlSmallsDataModel tests:** real NWN profile sheet
  capture → existing inspection codec → absent remote owner → unchanged
  template. Full output equals local rendering after source buffers are released
  and a full VM collection runs. Verifies escaped Unicode/markup, section/stripe
  classes, no injected controls, malformed UTF-8/NUL/owner/language/surface,
  row/text/storage limits, multiple-sheet rejection, external refresh isolation,
  valid empty sheets, template recreation and explicit release back to native
  rendering. Native object count remains unchanged.

Evidence: `tmp/server-client-verification/creature-sheet-build-final.log`,
`creature-sheet-scene.log/.xml`, `creature-sheet-browser.log/.xml` and
`creature-sheet-ui.log/.xml` in the same directory. Profile-display boundary,
clang-format and `git diff --check` pass; the retained historical suffix matches
`04f0ccdee` byte-for-byte.

**Simplification / self-check:** reused the fixed inspection codec, existing row
type and template; no additional sheet declaration, network family, schema or
renderer. One shared presentation transform replaces duplicate grouping logic.
The displayed widget is a documented singleton with a zero/one batch API; its
call-scoped borrow reuses the bounded owned view arrays. Common valid publication
is linear in row count; native refresh adds the documented row staging array.
No latency or allocation improvement is claimed. Boundaries reject explicitly;
temporary VM pointers and view borrows never become a second ownership graph.

**Remaining gate:** the normal application still needs to publish/release this
model at accepted selection, receipt, invalidation and service-lifetime edges,
then dirty its existing data model. Other native-reading workbench collections,
grids and appearance must be supplied before ordinary area commands switch to
prepared server scenes. This slice adds no automatic request/open behavior and
does not enable authoring. GPU/graphical parity, Windows runtime acceptance and
large-area frame-budget measurement remain unverified for the prepared route.

<a id="legacy-creature-sheet-application-lifetime--plan-2026-11-02"></a>

### Creature Sheet application lifetime — plan (2026-11-02)

**Tier 1 within Tier 2 / Frame:** connect the verified row publisher to the
application's existing Smalls bridge lifecycle. The current naked publisher is
deliberately caller-managed; the bridge must release its external source when the
application changes native selection, clears a tab, disconnects or shuts down.
Normal prepared-area activation remains gated on other workbench consumers.

**Patterns & Conventions Found:** `tools/ui/rml_smalls_bridge.cpp:664` owns native
selection publication/clearing; `tools/client/client_application_workspace.cpp:392`
clears that bridge when changing tabs, and `client_application.cpp:306` releases
it before resource teardown. `tools/client/browser_commands.cpp:42` uses the same
clear path on disconnect. `tools/client/smalls_view.cpp:28` synchronizes the
bridge, language binding and model before refresh. Reuse these existing edges,
`publish_creature_sheet_inspections`, service generations, and model dirty flags.
No new backend/renderer accessors, protocol, template or per-tab row registry.

**Data / platform / common case:** owner-thread Linux C++/Smalls/RmlUI; one bridge
coordinates the one displayed toolset model. Input is zero/one already admitted
fixed Sheet inspection, retaining the existing 128 presented-row, 16 KiB/cell and
1 MiB bounds. Output is owned UI row text plus a coalesced model-change bit. The
source view still owns authority/freshness, and must explicitly publish empty on
view invalidation. No server ObjectHandle is passed to the native host.
ASSUMPTION: unchanged frames dominate; no measured selection/refresh distribution
is available. Rows change on accepted publication, selection or service lifetime;
ordinary synchronization must neither rebuild them nor call the publisher.

**Architecture Decision / Component Design / Data Flow:** extend RmlSmallsBridge
with a zero/one sheet publication API and two booleans: external-source ownership
and pending presentation change. Successful nonempty publication clears native
object/area bindings and marks the model dirty. Rejected input preserves prior
rows and bindings. Empty publication releases the external source. Native object
or area publication releases it first; unconditional object clearing also releases
it. Conditional native-object destruction must not clear a server sheet even if
numeric handles collide. Cleanup checks the existing service generation and never
bootstraps a runtime; a dead generation drops ownership without touching the new
runtime. Script-release failures report context and keep source ownership, so
native publication cannot bypass the external-source guard.

After successful bridge/language/model synchronization, consume the change bit
and dirty the existing model. Failed/missing bindings leave that bit pending.
One displayed model is a true singleton; every row transformation remains batched.
No Runtime, DOM or decoded-snapshot pointer is retained by the new state.

**Cost / simplification:** two booleans per bridge and constant work for unchanged
synchronization; row staging cost is paid only for explicit publications. Reuse
the existing lifecycle instead of adding cleanup calls to every application event
or polling all BrowserViews each frame. No timing improvement is claimed. Normal
area request/dispatch work and unsupported workbench sections stay outside scope.

**Implementation Map / Build Sequence:** modify `tools/ui/rml_smalls_bridge.hpp/.cpp`
and `tools/client/smalls_view.cpp`; extend existing headless RmlUI/bridge tests to
exercise model notification, invalid publication, refresh isolation, native handle
collision, clear/native switch/disconnect and runtime replacement. Build affected
client/server and test targets at -j2, then run suites sequentially.

**Done / Verify:** the shipped template updates through the real synchronization
path without manual dirtying. Repeated unchanged sync preserves rows and consumes
no new publication notification. Unconditional clear and native switching release
the source; conditional native destruction cannot claim a server identity.
Disconnect clears before service replacement. An old bridge cannot clear a new
runtime's sheet. Original native workbench behavior passes; report headless results
separately from outstanding application activation/GPU/Windows checks. Run format,
profile boundary, diff and retained historical ledger checks before checkpointing.

<a id="legacy-creature-sheet-application-lifetime--implementation-and-evidence-2026-11-02"></a>

### Creature Sheet application lifetime — implementation and evidence (2026-11-02)

**Implemented:** the existing RmlSmallsBridge now owns external Sheet publication
through the previously verified zero/one inspection publisher. Successful external
publication clears native object/area bindings without installing a server handle
in the native host. Unconditional object clearing and native object/area selection
release that sheet before native refresh can resume. Conditional native-object
destruction cannot clear the external source, including a bit-identical handle.
Release checks service generation, does not create services, and cannot clear a
replacement runtime's sheet. Release failures retain ownership and log context;
native publication stops on that failure.

The existing `synchronize_smalls_view` consumes a coalesced presentation-change bit
only after bridge, language and data-model synchronization succeeds. Missing
bindings leave it pending. No new row publication occurs on unchanged frames;
normal application model synchronization and existing clear/disconnect/teardown
edges now share this lifetime contract. No new per-tab data store, backend accessor,
protocol, renderer or UI template was added.

**Verification:** affected client/server/browser/scene/main test targets built at
-j2. After all builds finished, ran sequentially: **212 passed, 0 failed, 0 skipped
in the selected suites** (47 scene/viewport, 148 browser, 17 UI/bridge). The new
integration case uses the shipped Creature Sheet template and refresh handler,
the real backend-bound bridge and the application model synchronization helper.
It checks invalid publication preserves native bindings, automatic model updates,
missing bindings preserve notifications, repeated synchronization does not notify
again, refresh isolation, native/server handle collision, explicit clear, native
object/area switches, backend disconnect, service replacement and cleanup after
shutdown without service bootstrap. Original native workbench and existing bridge
bootstrap/runtime-replacement tests pass.

The fixture was corrected to bind the backend command host before initializing
the bridge and to load the template using the existing source-directory pattern.
The initial missing-template assertion also exposed unsafe fixture cleanup on
early failure; scoped context/model cleanup now runs before binding destruction.
The focused final test and the complete selected UI suite both pass.

**Additional audit limitation / follow-up:** a broader six-test
`ClientRmlSmallsBridge.*` run had two passes and four failures before reaching their
project behavior assertions. The initial sandbox run could not create the
application cache. Rerunning with access exposed the remaining fixture assumption:
project opening resolves `build/tests/rollnw-client`, which does not exist (the
client is built under `build/tools/client`). The affected tests are
`SaveAllUsesRetainedTabsAndProtectsProjectReplacement`,
`BlueprintFormsCreateAndCopyThroughTheCommandBus`,
`AreaOpeningReusesPinnedTabWithSaveDiscardAndCancel` and
`ConfiguredPackagesSurviveBootstrapAndRepeatedProjectOpens`. Their existing
`open_project` calls now enter the owned-server route; reconcile these older local
authoring fixtures with explicit executable/connection setup and the read-only
milestone separately. This slice does not claim those four tests pass.

Evidence under `tmp/server-client-verification/`: the
`creature-sheet-lifetime-build-final.log`, `creature-sheet-lifetime-focus.log/.xml`,
`creature-sheet-lifetime-ui.log/.xml`, `creature-sheet-lifetime-scene.log/.xml`,
`creature-sheet-lifetime-browser.log/.xml`, and the broader failed audit in
`creature-sheet-lifetime-bridge.log/.xml`. Profile-display boundary, clang-format,
`git diff --check` and retained historical ledger comparison pass.

**Simplification / self-check:** two booleans extend the existing bridge; no
stored Runtime/DOM/view pointer or server identity registry. The unchanged-frame
path consumes no row batch. All row transforms retain the prior bounded API;
singleton source ownership is explicit. Generation checks distinguish teardown
from native publication. No performance improvement is asserted. Remaining work is
request/receipt/invalidation dispatch for prepared workbench selections, the other
native-reading workbench consumers, and prepared-route graphical/GPU/Windows and
large-area measurement gates. Normal area commands and authoring remain unchanged.

<a id="legacy-selected-server-sheet-dispatch--plan-2026-11-02"></a>

### Selected server Sheet dispatch — plan (2026-11-02)

**Tier 1 within Tier 2 / Frame:** connect one explicit prepared-area Creature Sheet
selection to its existing request, bounded receipt, UI bridge publication and
installation acknowledgement. The previous slices verified each part separately.
Do not enable ordinary prepared-area commands until the remaining native-reading
workbench consumers are migrated; the working document route remains the fallback.

**Patterns & Conventions Found:** `browser_area_presentation.cpp:84` captures the
complete area/scene/session selection token; `apply_browser_area_selection` checks
it and cancels dependent inspectors. `browser_views.cpp:409` opens a fixed inspection
batch, and its receiver validates correlation before ready. The existing inspection
installer builds owned read-only Details rows and queues applied. The bridge in
`tools/ui/rml_smalls_bridge.cpp:671` owns sheet text/lifetime and model notification.
The existing `BrowserAreaLoading` uses explicit owner-thread begin/advance/cancel
transitions; reuse that convention for this actual selected-widget demand.

**Data / platform / common case:** Linux owner-thread C++/Smalls/ViewerSession.
One displayed sheet is a true singleton. Input is the captured full server Creature
handle/area context, language and active catalog path; output is one existing fixed
inspection request and owned UI text. Existing batch bounds (16 selections upstream,
128 presented rows, 16 KiB/cell, 1 MiB data) and 120-second transfer/install leases
apply. This consumer requests a batch of one. Fourteen BrowserViews rows and two
inspection slots bound admission scans. No authored document bytes are requested.
ASSUMPTION: repeated frames with unchanged selection dominate; no measured gesture
distribution is available. Selection/context is stable until navigation, scene,
session or service changes; network phase changes during receipt/install.

**Architecture Decision / Component Design / Data Flow:** add a client-only
`BrowserSheet` demand with captured selection, language, request/start time, phase
and diagnostic; no decoded rows, Runtime/DOM pointer or native object is retained.
Begin preflights the captured selection and capability before changing consumers,
cancels prior work, applies the existing scoped selection and publishes an empty
externally owned sheet while waiting. Advance waits for existing control/transfer
capacity, opens once, and publishes only the exact complete ready reply. Reuse the
existing inspection installer after UI publication; applied is queued only after
both succeed. Publication/install failure clears the UI before returning. An
installation failure that invalidates the scene, or failed control cleanup,
requires connection reset. Installed advances validate scope but never republish
rows.

Cancellation releases the sheet before closing its request. Session identity and
exact request/selection checks prevent cancellation of a reused request after
reconnect. Selection/highlight change, tab path change, lost parent, invalidation,
service replacement and timeout clear the owned sheet with an explicit diagnostic;
there is no automatic reopen. Idle cancellation does not clear another surface.
Caller invokes begin on a deliberate Sheet selection, advance before drawing, and
cancel when leaving that surface or releasing resources. Other widget routes are
not added speculatively to this driver.

**Cost / simplification:** one cold demand record; bounded scans of the existing
14-row view table plus existing area-membership validation. The unchanged installed
path does no row copying, VM execution or network opening. UI marshalling and the
existing Details adapter run once per accepted reply. No performance improvement
is claimed. Reuse the existing codec/queues/selection/installer/bridge rather than
another receiver, row registry or event framework. Share the existing selection
validator between application and retained-demand checks; unchanged frames do not
recapture or copy the cold session path. No second identity map is retained.

**Implementation Map / Build Sequence:** add `tools/client/browser_sheet.hpp/.cpp`
to the client and RmlUI-enabled main test target; keep the headless scene library
independent of the UI bridge. Add focused driver tests using a prepared headless
scene, real fixed-inspection encoding/chunk receipt and the real backend-bound UI
bridge. Verify the publication through the existing sheet model, and keep prior
template/lifecycle tests. Build at -j2, then run tests sequentially.

**Done / Verify:** no native replica or authored-area acquisition; exactly one open
per demand; ready receipt alone sends no applied; successful publication/install
precedes applied; repeated installed advances do not dirty the model. Exercise
replacement, cancellation before acceptance and during transfer, late replies,
wrong/stale selections, language changes, capacity waits, timeouts, disconnect,
reconnect/request reuse and invalid data. Preserve existing normal UI dispatch;
record headless evidence and remaining graphical/GPU/Windows gates. Run format,
profile-boundary, diff and historical-ledger checks before checkpointing.

<a id="legacy-selected-server-sheet-dispatch--implemented-and-verified-2026-11-02"></a>

### Selected server Sheet dispatch — implemented and verified (2026-11-02)

`BrowserSheet` now joins explicit scoped selection, the existing fixed-inspection
batch request, bounded complete receipt, bridge publication and installation
acknowledgement. Begin validates before replacing consumers and publishes an empty
externally owned sheet while loading. Advance opens once when existing capacity
allows, publishes exact owner/surface/language rows, then queues applied through
the existing installer. Unchanged installed frames do not republish or reopen.
Cancellation clears consumers before closing the matching interest. Invalidated
interests are released locally without sending redundant closes; a late acceptance
for an already cancelled request still follows BrowserViews' existing close path.

The driver retains one selection and request record; BrowserViews owns receipt,
the bridge owns the UI source, and the area presentation owns read-only Details.
Full server handles remain outside the Smalls model. No native replica, authored
resource acquisition, protocol change, NWN rule evaluation or new UI template was
added. The retained selection and event-application paths now share their scope
validator, avoiding repeated capture/copy of the session path.

**Linux verification:** client, server, browser, prepared-scene and main test
targets build with `-j2`. Tests ran sequentially after the build: **227 passed**
(32 selected UI/bridge/dispatch, 47 prepared-area/selection/scene, 148 browser).
The 15 new dispatch tests use real inspection encoding, chunk receipt and the
backend-bound bridge over explicit prepared-area membership. They verify:

- Complete receipt alone sends no applied; publication and owned installation
  precede applied, with no native object creation or authored-area acquisition.
- Unicode/display text and language/owner replacement reach the existing model;
  unchanged frames do not dirty it or repeat the request.
- Invalid new selection/capability/language preserves the installed sheet;
  cancellation before acceptance and during receipt handles late replies safely.
- Highlight/tab/scene changes, rejected requests, server resync, capacity/receipt/
  applied-acknowledgement timeouts, and disconnect clear stale consumer rows without
  automatic retry. A reconnect never closes a reused request from another session.
- Service replacement preserves a newer runtime's sheet; corrupt ready rows fail
  before applied; a full close queue clears consumers and reports reset_required.

The initial test probe incorrectly accessed an imported Smalls global and was
replaced with the same runtime global/field access used by the existing data model.
The exploratory invalidation test also expected a redundant close; its assertion
now checks the existing invalid-interest release contract. Final selected tests
pass. The four older project-opening fixture failures recorded in the preceding
lifecycle slice remain separate and were not rerun here.

Evidence under `tmp/server-client-verification/`: `browser-sheet-build.log`,
`browser-sheet-ui.log/.xml`, `browser-sheet-scene.log/.xml`, and
`browser-sheet-browser.log/.xml`; `browser-sheet-focus.log/.xml` retains the
intermediate failing test-probe/invalidation run, not final acceptance. Profile
display boundary, clang-format, diff checks and byte-for-byte comparison of the
retained historical ledger against `04f0ccdee` pass.

**Simplification / self-check:** one owner-thread Sheet is the documented singleton;
all request, receipt, publication and close operations use existing batch APIs.
No additional receiver, cache, identity map or retained pointer was introduced.
The short-lived references borrow existing singleton consumers and contiguous
view tables only during calls. Repeated frames scan the bounded 14-row view table
and existing area membership; publication costs scale with accepted text rows and
occur once per complete reply. No frame-time improvement is claimed. Large-area
frame-budget measurements, graphical/prepared-route GPU/Windows parity, remaining
native-reading workbench consumers and normal application activation remain open.
The current document route and read-only authoring boundary are unchanged.

<a id="legacy-resolved-inventory-icons--plan-2026-11-02"></a>

### Resolved inventory icons — plan (2026-11-02)

**Tier 1 within Tier 2 / frame:** an external inventory cannot call the current
`build_item_icon_images` path because it finds each item in the local ObjectManager.
Expose the renderer's existing layer compositor to a batch of resolved icon rows.
This stops at the image boundary; server collection membership, icon-layer delivery,
grid presentation and ordinary application activation remain separate gates.

**Patterns / data:** `tools/ui/smalls_item_icons.cpp:158` already loads DDS/TGA/PLT
from the installed ResourceManager, composites at most six layers per materialized
variant, measures visible bounds, and retains generated textures by resource
generation. `tools/ui/smalls_creature_inventory.cpp:333` and
`tools/client/item_preview.cpp:109` call its native item-handle adapter.
`ObjectComponentSystem.cpp:1109` admits 0..5 additional layers per variant and
rejects bad parts, unknown flags and unusable empty resources. Actual local fixture
`bioRGBA.dds` is installed under `tests/test_data/user/development`. One item can
be the batch of one. ASSUMPTION: visible inventory rows are much fewer than all
module items; no measured distribution is available. The input is a contiguous
layer array plus one count per item in display order; output is one icon source per
item and cache-owned RGBA textures. No object handles or filesystem paths enter the
compositor. Missing image data reports a missing icon without invalidating other
completed rows. Structurally invalid counts/layers reject before cache mutation.

**Architecture / cost / implementation:** add a batch overload to
`smalls_item_icons.hpp/.cpp` which validates counts, ranges, flags and resource
presence, then runs the existing image/composite/cache loop. The local native
adapter gathers its existing component spans into a temporary flat layer array and
calls this path. That adapter pays up to six small layer copies per displayed item
on the client owner thread; the resolved path pays no ObjectManager lookup.
Resource loads and RGBA image allocation remain the dominant unmeasured cost and
are amortized by the existing texture cache. The hot loop reads contiguous counts
and layers linearly; missing resource/invalid input is outside the complete-image
path. The Resref, flags, PLT palette and layer limit are existing display data,
with profile policy applied before this boundary. No new protocol, profile switch,
cache or image renderer is needed. A separate generic icon system would duplicate
the existing compositor; this extraction removes that work.

**Done / verification:** resolved layers render the same source and pixels as the
native adapter on the actual DDS fixture, including repeat cache use. Missing
resources leave other rows intact; malformed counts/flags reject without changing
the previous output or cache. Existing inventory/icon tests pass. Build and run
targeted Linux checks, formatting, profile boundary and retained ledger comparison.
Prepared-route graphical/GPU/Windows and network delivery are explicitly unverified.

<a id="legacy-resolved-inventory-icons--implemented-and-verified-2026-11-02"></a>

### Resolved inventory icons — implemented and verified (2026-11-02)

The icon builder now accepts a flat batch of per-item layer counts and resolved
`ObjectItemIconLayer` rows. It validates the complete batch before touching output
or cached textures, then reuses the existing resource lookup, PLT/DDS/TGA decoder,
compositor, visible-bounds calculation and sorted texture cache. The native handle
entry point copies its materialized component layers into that batch; the resolved
entry point has no ObjectManager call. The public header forward-declares the layer
type to avoid spreading the component-system include to UI consumers. Neither
entry point writes into a project or game-resource directory.

**Linux evidence:** `rollnw-client` and `rollnw_test` build at `-j2`;
`ClientSmallsCreatureInventory.*:ClientInventoryWorkbench.ItemPreview*` passes
**11/11** tests. The new tests use the installed `bioRGBA.dds` fixture. They compare
native and resolved source keys, RGBA pixels and visible bounds; repeat demand
retains the cached image; a missing local image leaves the next icon available;
bad counts, flags and unusable resources preserve the prior output/cache. Error
messages include item and layer positions and the observed count/resource.
Formatting, profile-boundary, diff and retained-ledger checks pass. Evidence is in
`tmp/server-client-verification/resolved-icons-build-final.log` and
`resolved-icons-tests.log/.xml`.

**Simplification / self-check:** no icon protocol, new cache, profile branch or
renderer was introduced. Existing local callers retain one adapter; the only
extra local work is copying up to six layer rows per displayed item into a
temporary contiguous batch. The resolved path reads counts and layers linearly
and shares the existing cache. This is a correctness boundary, not a measured
frame-time improvement. It does not yet fetch or display a server inventory:
selected membership/icon delivery, read-only grid input, graphical/GPU/Windows
parity and large-area frame-budget measurements remain open. Any server icon
producer must derive layers from profile materialization and request only the
resources missing from installed game/HAK mounts.

<a id="legacy-selected-materialized-icon-capture--plan-2026-11-02"></a>

### Selected materialized icon capture — plan (2026-11-02)

**Tier 1 within Tier 2 / frame:** the client compositor can consume resolved
layers, but the server must own the selected item rows before any transport. Do
not use the old equipment editor world or assign a client-local object identity.
This gate captures icon rows only; collection membership/admission and wire
delivery remain separate. If a requested item is not live, reject the whole batch.

**Patterns / real data:** `workspace_views.cpp` already stages trusted, bounded
native display captures with owned output and `Budget`. Materialized
`ObjectItemIconState` has two variants and at most six layers each; each layer has
resource/fallback Resrefs, part, flags and PLT colors. Resrefs are interned in
`kernel::strings()`, so copying the struct would retain service-owned names. The
input is 1..128 ordered full Item handles selected by a future authorized page and
one variant (0 or 1). Output is one row per item with a flat layer range and an
owned string layer table. Empty materialization yields a zero-length range; invalid
handles, variant, malformed layers or exceeded storage reject atomically. The
common case is an unchanged selected page; capture is done once per selected
interest, not each rendered frame. ASSUMPTION: requested pages fit the existing
128-row collection page bound; larger inventories must be paged by the caller.

**Architecture / cost / transform:** trusted caller pins current owner/interest →
validate 1..128 requested handles and variant → resolve each native Item and its
materialized icon state → copy strings and scalar layer data into flat owned arrays
→ publish only after all rows pass. Reuse the workspace view `Budget` and 16 MiB
owned-storage limit, plus the existing component admission limits. On the server
owner thread this performs one ObjectManager lookup and up to six layer/string
copies per selected item. It reads selected items linearly; indexed output ranges
avoid retained native pointers. The ObjectManager lookup is required because full
handles refer to native, generation-checked objects and not a contiguous public
Item array. No profile rule execution, filesystem scan, network message, UI state
or resource downloads are introduced. The game/HAK mounts remain client-local.

**Done / verification:** actual materialized rows retain names/colors/order after
native item destruction, zero-layer rows remain positional, invalid input preserves
the old batch, and exceeding bounds rejects with contextual errors. Build and run
the focused workspace view suite, format, profile boundary and historical-ledger
checks. Wire encoding, grants, selected inventory paging and client grid binding
are explicit remaining gates.

<a id="legacy-selected-materialized-icon-capture--implemented-and-verified-2026-11-02"></a>

### Selected materialized icon capture — implemented and verified (2026-11-02)

`capture_workspace_item_icons` now accepts one ordered selected page of full Item
handles and one materialized variant. It stages positional layer ranges plus owned
resource/fallback strings, palette colors, part and flags in flat arrays. A missing
component produces a zero-layer row. Stale handles, wrong object types, malformed
component counts/flags and exceeded page/storage limits fail before publication;
the old output remains intact. Every failure has the item index/handle context,
with layer index/resource/flags/part context for malformed layers. The caller must
first establish authority; capture itself is a trusted native transform and is not
a new way for a peer to request arbitrary Item handles.

**Linux evidence:** client, server and `rollnw_workspace_targets_test` build at
`-j2` without compiler warnings in the final build log. The focused
`WorkspaceViews.*` suite passed **17/18** tests; the one skipped test requires an
optional real CAF corpus. New tests check ordered full handles and zero-layer
position, owned names/colors after native destruction, stale-handle rejection,
variant/page bounds and malformed flags without replacing previously captured
rows. Formatting, profile-boundary and diff checks pass. Evidence is under
`tmp/server-client-verification/selected-icons-build-final.log` and
`selected-icons-tests.log/.xml`.

**Simplification / self-check:** reused `workspace_views`' existing `Budget`,
error-context and atomic staging instead of a second capture system. Indexed
ranges and owned strings carry the data; only short native borrows exist during
the selected interest, never in output. At most 128 items and six layers/item are
copied, plus two bounded source strings/layer. No frame-time benefit is claimed.
The server does no icon image decode, resource download or profile rule choice in
this transform. A later authorized inventory interest must establish membership,
choose its variant, serialize these rows through the existing bounded transfer,
and give the client enough selected data for the read-only grid. That network and
graphical gate remains unverified.

<a id="legacy-selected-inventory-grid-capture--plan-2026-11-02"></a>

### Selected inventory grid capture — plan (2026-11-02)

**Tier 1 within Tier 2 / frame:** the existing client inventory grid reads a full
native Creature/Item/Placeable and every item in its pack. Capture only the
explicitly selected page and, for a Creature, its visible 18 equipment slots on
the server. This is trusted native extraction after future interest admission;
it is not a peer request handler and does not restore the equipment prototype.
Existing client grid rendering remains the target. Other inventory pages and
nested Item documents are not implied by a returned member handle.

**Patterns / real data:** `Inventory` has 1..255 pages, at most 10 rows by 10
columns, packed native `InventoryItem` entries with x/y and an `infinite` bit.
`tools/ui/smalls_creature_inventory.cpp:188` already maps x/y through
`Inventory::xy_to_slot`, then records full Item handle, source index, page, row,
column, footprint and, separately, 18 equipped slots. The real
`pl_agent_001.utc` test fixture and one-page Item/Placeable tests exercise these
shapes; no production page-size distribution is measured. ASSUMPTION: one visible
page and one owner per interest are common; page demand changes on navigation.
Input is 1..16 owner-handle/page selections and one world; each output owns fixed
equipment handles and a contiguous batch of positions/footprints. Missing
selected-page layout or Items, invalid dimensions/coordinates and stale selected
handles reject atomically. Off-page Item contents are not inspected. An empty page
is valid. Reads are owner-thread native borrows only;
output is value rows. A separate selected name/icon capture supplies presentation
text and images, never an implicit native client replica.

**Architecture / cost / transform:** validate owner/page/dimensions → scan the
native pack once in original source order → select the page and validate each
item's full handle, footprint and grid bounds → collect visible equipment slots
if owner is a Creature → publish the complete owned result. Native page scanning
cost is O(all pack entries) per selected page because the engine stores one flat
list; retained/transferred rows are bounded by the 10×10 visible grid plus 18
equipment slots. The UI receives absolute source indices only for inspected rows.
This uses existing Inventory/Equips and component layout semantics; no new rule,
serialization, cache, DB or resource download is added. One selected page uses the
plural capture path with a batch of one. Native pointer lookup is required to validate the source
engine handles and ends inside this call; row consumers use indices and values.

**Done / verification:** compare captured positions and equipment with the actual
local fixture and existing client snapshot, include Item/Placeable and empty-page
cases, and reject stale/uninstantiated/out-of-grid entries without changing prior
output. Build focused server tests, check formatting, profile boundary and retained
ledger. Admission, profile text, icon attachment, versioned transfer and read-only
grid installation are later gates, and no graphical parity is claimed here.

**Implementation / evidence:** `capture_workspace_inventory_pages` accepts a
bounded batch of full owner handles and zero-based pages, validates native
ownership and dimensions, copies only selected-page rows, and publishes once.
It preserves each selected item's absolute native source index and full handle;
Creature equipment is a fixed 18-slot handle array. Real DockerDemo-backed
Creature and Item fixtures plus an empty Placeable pass focused tests; stale
owner, bad page, invalid footprint, uninstantiated member and out-of-grid source
leave prior output untouched. The `WorkspaceViews.*` run passes 20/21 tests,
with one optional real CAF corpus test skipped because its opt-in fixture was not
provided. Linux build of the workspace test, client and server targets passes.
There is no production inventory-size measurement or graphical check for this
capture-only step. Existing native handle lookups are required at this trusted
owner-thread boundary; the output contains only owned values.

**Simplification / remaining cost:** a page selection filters the existing flat
pack in one scan; no inventory index, native client replica, profile rule, or
resource cache was added. This retains O(pack entries) validation per requested
page, at most 100 selected cells and 18 equipped handles per owner, and up to 16
owner/page selections per call. Future admission and transfer must retain that
bound and verify owner interest before using this capture.
