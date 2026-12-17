# Stable viewport and workbench refresh

> **Closed 2026-12-16.** Headless tests cover retained scenes, selection, nested navigation and interrupted refresh. The inventory work resolved the standalone reference issue. See the [inventory evidence](server-inventory-authoring.md). [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Status: implementation in progress; renderer integration incomplete. Tier 2.
Part of [the server client plan](../server-client-plan.md). This is the active
property-edit regression, not a new editor or a prerequisite for unrelated edits.

## Problem and acceptance

Editing an item or changing Sound Placement currently behaves like reselecting
the object: the area/preview and Details disappear and return. The client must
retain the displayed scene, selection, camera, scroll position and unchanged
controls while refreshing authoritative data. Affected models and overlays must
actually update; simply suppressing invalidation would display stale state.

Done means actual connected edits, undo/redo and a second client's edits update
the selected object without reopening its area or rebuilding unrelated visuals.
Test text-only item edits, item appearance changes, Sound Placement/radius, and
trigger movement. Rejection, disconnect, changed selection, late replies and
missing assets must not enable stale edits or strand a loading overlay. Existing
resource-cache precedence and native-free client identity rules still apply.

## Patterns and constraints found

- `client_application_browser.cpp` handles an invalid root by closing consumers,
  clearing Details, and reopening the area/object. Navigation restoration is
  recovery after teardown, not an in-place update.
- `browser_area_loading.cpp` already retains an old render description, but clears
  the viewer if exact `ViewArea` equality fails. `reuse_browser_area_scene` can
  preserve a render-identical scene; it cannot install changed object visuals.
- `browser_details.cpp` publishes an empty placeholder both when releasing and
  when starting demand. `publish_object_workbench_details` already recognizes
  same-owner publications and preserves child state in that case, but the earlier
  empty publication defeats that behavior.
- `exchange_prepared_area_visuals` already exchanges 1..16 detached Creature
  scenes while preserving camera, tiles and unrelated models. It explicitly
  validates creature scenes and does not exchange sound/polygon overlays. Reuse
  its model transfer, attachment validation and render-publication fence; do not
  remove validation merely to accept other scene types.
- `ViewArea` stores at most 4096 objects, 16384 model rows and 65536 geometry
  points. Models/lights and toolset geometry use packed indexed ranges. Full
  resource files are not needed to compare these display records.
- Existing spatial deltas preserve the scene but close dependent interests.
  Thus preserving a root alone does not solve Details churn.

Platform: owner-thread C++/RmlUi client on Linux and Windows, asynchronous GNS
delivery, synchronous resource loaders, GPU resource retirement at render-safe
boundaries. Existing scene models own pointers because renderer/GPU lifetimes
outlive protocol buffers; change selection and comparisons should use indices.

ASSUMPTION: ordinary property edits usually affect a small subset of placed
objects. This affects batching efficiency, not correctness; no measured frequency
distribution or latency improvement is claimed.

## Architecture decision

Separate displayed data lifetime from edit authorization lifetime. An invalid
publication immediately retires its control tokens and authoring eligibility,
but does not erase still-owned display data. A replacement becomes editable only
after its correlated data and required assets are installed. Explicit navigation
or disconnect still releases the old display.

Keep the existing root/snapshot protocol for the first integration. Compare the
received render records with the retained description to select changed owners,
then acquire/build/exchange only those owners. This still pays for a full display
snapshot transfer and comparison; it does not satisfy the later sparse visual
replication goal by itself. Once this handoff is verified, transport the same
bounded changed-owner data through negotiated generic object updates. No field
name, NWN propset ID or widget-specific command decides whether visuals changed.

## Batch transforms and ownership

| Transform | Input and output | Lifetime and bounds | Failure behavior |
| --- | --- | --- | --- |
| Compare render publications | Paired validated old/new area views → unchanged, spatial-only, visual/overlay owner indices, or structural replacement | Borrowed input for one call; owned output indices; existing area limits; process owners in batches of 16 | Malformed ranges/identities reject atomically; area geometry/environment/membership changes explicitly require structural handling |
| Prepare changed visuals | Selected display rows and local/published resources → detached scenes and overlays | Existing acquisition owns staging; no renderer reads before transfer completion | Missing/invalid assets report diagnostics; preserve old displayed content until a valid handoff or explicit error presentation |
| Exchange visuals | 1..16 prepared owners and exact scene/publication fence → changed installed owners | Existing render-safe owner-thread exchange; displaced resources released after consumers retire | Invalid input changes nothing; post-mutation failure clears/reset as existing renderer contract requires |
| Replace Details | Complete validated same-owner rows and new publication → updated values, fresh edit tokens | Widget retains owned rows during replacement; old control tokens invalid immediately | Old pointer release/draft cannot submit against replacement; failed refresh stays visibly unavailable, not silently editable |

Comparison must normalize packed range offsets before comparing object payloads:
one object's model-count change can shift later objects' offsets without changing
their visuals. Ordering/duplicate identity errors are not inferred from names.
Sound overlays, authored lights, item ground placement, attachments and hold poses
are part of render equality, not only model resource names.

## Implementation sequence

Nested-item continuity design: the current restoration replays ordinary UI
navigation, publishing each ancestor's Details before returning to the selected
Item. Instead reacquire the bounded ancestor page chain (maximum 12) with existing
BrowserInventory controllers, keeping the selected Item's suspended Details.
Each installed page must prove the next Item's membership before acquiring its
page; only after the complete chain is current should final Item Details publish.
Parent grids remain owned by existing BrowserWorkbenchParent rows for Back.
Missing membership, changed tab/session/selection or failed acquisition cancels
restoration and old authority; no guessed IDs or path-based access. Existing
restore intent carries the page/owner chain, not grants. This removes intermediate
Details/title requests and avoids a second shadow workbench or display cache.
ASSUMPTION: existing grid ancestry covers the reported nested-item edits; Store
ancestry remains a separately gated path. No latency claim is made.

First integration seam (Tier 1): BrowserInventory already constructs owned grid
rows through `build_selected_inventory_rows(..., cache, output)`, but its widget
publication wrapper hardwires each widget's cache. Make that existing dependency
explicit through overloads; retain the ordinary singleton-grid wrapper. Parent
advancement passes the displayed widget's registered ItemIconTextureCache, while
the parent widget owns only its rows. The cache is borrowed for one owner-thread
call and outlives all displayed/retained rows. No new cache, per-frame copy or
texture ownership system is added. Malformed pages preserve rows/cache through
the existing batch adapter. Verify hidden-parent acquisition populates the shared
cache and leaves its own cache empty before wiring direct ancestry restoration.

Retained-refresh failure verification (Tier 1): exercise malformed replacement
records, changed metadata, disconnect and timeout after an installed scene has
been retained. Existing failure policy clears only the owned scene and exact
requests, reports contextual failure and does not retry implicitly. Verify that
no replacement is acknowledged, no native fallback occurs, and explicit retry
remains possible. These are the same bounded record/scene inputs as successful
refresh; no new runtime mechanism or performance claim is proposed. Extend the
existing CPU fixture and change production behavior only if it contradicts that
contract.

Unchanged standalone records (Tier 1): keep the last validated preview record
columns with the active loader and carry them through refresh retention. Compare
the new validated columns once before asset acquisition, requiring identical
owner, profile/rules generations and resource-manager generation. Ignore only
transport context/subscription identities. Equal data reuses the actual scene and
acknowledges the new records without preparation or camera/animation reset;
different data follows the existing replacement path. Empty Trigger previews
reuse their empty scene under the same fences. This removes work for text-only
updates without interpreting profile field names. Cost: one bounded record copy
at retention (existing response cap 1 MiB), one linear comparison and retained
record storage for the active viewport; no global cache. Linux/Windows UI-thread
work, unmeasured latency. Test identity retention across all preview families,
changed records replacing scenes and stale resource-generation fallback.

Standalone loader integration: retain a small value containing exact world,
catalog/service/session/resource/owner and scene-generation fences before closing
old requests. Cancellation may preserve only this same-session scene; replacement
acquisition still uses the existing record/model batch APIs. Keep the old scene
until complete assets are published, then use the fenced renderer handoff for
the same owner. A different received owner uses normal installation. Failure or
navigation clears only the scene matching the retained fence; never a successor.
Application refresh keeps Details through the same existing suspension path.
No authored bytes are fetched and no second writable cache is introduced. Verify
all nine existing preview families, retained camera while loading, cancellation,
stale scene rejection and successful replacement with the existing CPU fixture.

Standalone handoff substep (Tier 1 within this Tier 2 work):
`ViewerSession::install_prepared_object` already validates external ownership and
supported preview kinds; `set_scene` clears draw caches but also refits the camera
and resets time. Extract the existing validation and share it with a fenced
same-owner replacement. The input is one fully prepared owned scene (including
gallery/mannequin variants); output consumes it and advances scene generation.
This viewport is a genuine singleton over existing batched asset/model builders.
Reject stale generation, different owner or invalid ownership/kind unchanged.
Prepare playback before handoff, wait for GPU resource use at the existing safe
boundary, clear per-scene draw caches and preserve camera/session clock. Failed
handoff follows the existing clear/reset error policy. Model animation state may
restart; no pose continuity claim. Cost is existing one-scene preparation plus
GPU-idle retirement, with old and new scene resources briefly live together;
no latency measurement is available. No new resource/identity/protocol layer.
Verify CPU camera/source/owner preservation, fresh generation and stale/invalid
rejection before connecting loader retention. Platform is the existing Linux/
Windows owner-thread renderer; GPU retirement remains unverified graphically.

Repeated refresh follow-up (Tier 1): an adopted display is ready while its
replacement demand is loading. Permit that demand to suspend again using the
same session/owner fences and existing request cleanup. Initial loading has an
empty placeholder and must still clear normally. Input is one owned ready
display plus at most three pending child requests; output keeps its rows but
retires the old requests/tokens. Reuse the existing state path, adding no cache,
allocation policy or wire state. Cost remains one bounded row scan per refresh
on the UI thread. Test both a pending open and a completed-but-unpublished reply,
then a successful replacement, and verify initial loading is not retained.

Details refresh integration (Tier 1): keep a suspended Details demand as the
owner of the retained display, including its existing world/catalog/session,
service, tab, language and object fences. Suspension closes exact old child
requests after retiring edit tokens; normal cancellation still clears owned
display. A matching replacement demand adopts that display without an empty
placeholder, then publishes validated fresh rows through the existing adapter.
Different owners/sessions/tabs use normal clearing. Reuse BrowserDetails rather
than copying rows or adding a separate display cache. The common same-object
refresh adds one bounded row scan and preserves the existing owned buffers;
requests remain asynchronous on the UI thread. Invalid fences cancel retention;
cleanup errors require connection reset. Verify suspension/reacquisition,
changed-owner clearing, stale-session rejection and exact request cleanup in CPU
controller tests. Apply to root refresh and spatial-update workbench cancellation;
standalone scene replacement remains separate. No measured frequency or latency
claim is available. Suspension is a singleton display state over batch records.

Details authority-retirement substep (Tier 1): existing
`object_workbench_view.cpp::publish_object_workbench_details` already preserves
same-owner navigation; `browser_details.cpp::release` currently erases it. Add
a singleton display-slot operation alongside publication that retains owned
rows/text/title/navigation, advances the publication fence, removes row edit
metadata and closes old choice/text controls. Reject native/absent snapshots
and exhausted publication counters before mutation. Reuse existing control
cleanup and list invalidation; do not add another snapshot or token system.
Input is one ready external snapshot with its existing bounded row array;
output is the same display with no assignable rows. Ordinary rows are scanned
linearly once per refresh on the UI owner thread, with no new per-row allocation.
The actual edit frequency is unmeasured. Verify retained display/child state,
rejection of old and newly forged scalar tokens, and unchanged output on invalid
input before integrating consumer cancellation. This primitive alone does not
fix root-refresh blanking: the cancellation/placeholder/application paths must
subsequently use it with exact session and owner fences.

Loader handoff substep (Tier 1): retain the exact displayed snapshot context and
scene/resource lifetime fences. Compare a ready replacement once; structural or
stale-lifetime cases retain the existing full rebuild policy. Nonstructural
changes select owner indices, acquire/build/exchange at most 16 per advance,
and acknowledge only after all batches are installed. Keep the same scene,
camera and selection while acquiring. No editable presentation is rebound until
the final snapshot is installed. Bound staging is one owner batch plus the
existing retained render description; comparison temporarily copies that
description into the validated snapshot input. A later invalidation/lease failure
cancels the request and clears the detached display; renderer partial failures
require reset. Verify changed Sound geometry with an untouched Waypoint instance,
unchanged scene generation, and no tile acquisition during refresh. This does
not yet preserve Details rows, which remains a separate authority/UI handoff.

Acquisition/adapter substep (Tier 1): use sorted unique snapshot object indices
(1..16 per job) to select existing creature/helper/model dependencies. Bind the
indices into the owned acquisition result. Start the existing tile/model job
with an empty tile batch so no SET/tile resources are requested. Keep full-area
acquisition as the same preparation path over all indices. The scene adapter
must verify completed publication and the exact snapshot context before
converting only those bound owners into detached scenes. Reject out-of-range,
duplicate or unsorted indices without replacing a prior job. Cost: existing
full-snapshot validation plus selected dependency work; installed asset winners
stay local and no document download is added. Verify omitted malformed resources
are never requested and subset output matches the acquired owners. Do not infer
the browser catalog or full area membership from this partial job.

Preparation substep (Tier 1): extract the current prepared area's object
validation and construction loops into shared internal batch helpers. Add a
1..16-object detached builder using those same helpers, borrowed creature/helper
recipe spans and existing resources. It must not create tiles, acquire network
assets, or resolve native objects. Output scenes own the models/overlays and
publish only when the complete batch builds; invalid recipe indices, duplicate
owners or invalid transforms reject. Common input is a small changed-owner
subset; no frequency distribution is measured. Cost is the existing construction
work for the selected model/overlay payloads plus bounded staging, on the client
owner thread. Tests compare initial-area and detached-object placement/overlays
and verify invalid later rows preserve output. Reuse removes a second object
placement implementation. This builder is a prerequisite to the loader handoff,
not proof of in-place UI refresh.

Overlay substep (Tier 1): factor the existing validated range compaction into
a shared subset builder, then exchange 1..16 owners' overlay arrays alongside
the existing model exchange. Inputs are borrowed prepared scenes, with one owner
per scene; outputs are the area's replacement arrays and displaced owners'
arrays. Stage all arrays before swapping, reject malformed/foreign/unowned
replacement geometry, and retain unrelated overlays. No native object lookup
or GPU call belongs in this transform. Reuse removes a second remapping
implementation. The bounded subset passes cost O(B * G) for B <= 16 owners and
G existing geometry rows, with one temporary remap at a time and owned staged
output; the common single-owner edit takes two area passes. No latency claim is
made. Verify sound dots, polygon picking, mixed-owner batches, restoration and
atomic rejection before integrating the loader. Full-scene rebuild remains the
fallback for structural changes, not ordinary overlay updates.

Renderer substep (Tier 1): extend the existing 1..16 model exchange to detached
external object visuals. Inputs are already placed, owned scene/model arrays;
outputs remain reversible displaced scenes. Preserve per-row placement metadata
(including item ground offsets) instead of recreating Creature rows. Validate
explicit row ownership before mutation; standalone rows without an explicit
owner bind to their scene owner. Overlay-bearing scenes remain rejected until
the overlay handoff is implemented. This costs the existing linear model scan
and bounded owner lookup on the client owner thread, with no new persistent
state. Reuse the existing transfer and attachment closure checks rather than
introducing another transfer implementation. Verify mixed object kinds,
metadata preservation on exchange/restore, unchanged model handles, and atomic
rejection of foreign owners. This is not acceptance of the complete refresh.

1. Add and test native-free paired render-description comparison beside the
   existing area presentation transforms. Include offset shifts, changed overlays,
   unchanged objects, late generations and structural changes.
2. Extend the existing prepared exchange to the actual ordinary object/helper
   cases, including overlay and picking ownership. Keep unrelated model instances,
   animation state, camera and selection. Do not create a parallel renderer.
3. Integrate retained display with `browser_area_loading`, standalone loading and
   `client_application_browser`: acquire first, exchange at a frame boundary,
   then acknowledge. Keep navigation/cancellation available.
4. Update `browser_details`, `browser_workbench`, `object_workbench_view` and the
   shell publication handling so obsolete authority closes without an empty UI
   publication. Patch same-owner values; rebuild rows only when their structure
   changes. Audit every authoring entry point for stale-publication rejection.
5. Prove connected scenarios and graphical behavior, then migrate transfer to
   sparse generic object updates using the same prepared-data boundary. The full
   plan remains incomplete until that transfer and broader editing gates pass.

Cost: payload comparison is linear in received display records; the existing
snapshot validation also sorts object identities. Changed visuals pay
their existing asset preparation cost. Retaining the old display plus bounded
staging increases temporary memory until handoff. No duplicate full project or
new persistent cache is introduced. Measure unchanged instance counts, area
rebuild counts, transmitted bytes and frame interruption on a real large area;
unit tests alone cannot establish responsiveness.

Overlay exchange preserves the renderer’s vertex, index, selection and sound-dot
ranges as one publication. `replace_area_debug_geometry` and the new prepared
exchange share the same validated subset/compaction implementation. Displaced
overlay ownership now travels with the models for restoration. Changed-owner
preparation and loader integration remain open.

## Verification — 2026-11-15

The user reports that the latest drag and waypoint orientation fixes look good.
This confirms those interactive fixes, not the unfinished property-refresh path.

Step 1 is implemented: paired snapshot comparison identifies spatial and visual
changes by validated object index, compares packed payload slices rather than
their offsets, and distinguishes structural replacement from ordinary changes.
Invalid batches leave all output unchanged. The client and test targets build;
all three `BrowserAreaChanges.*` CPU tests pass (zero skips). Evidence:
`tmp/server-client-verification/area-view-changes/`. These cover shifted model
offsets, sound/polygon payload changes, structural changes, invalid ranges,
world mismatch and older sequences. The comparison is not yet connected to
production refresh, so it does not yet remove the reported repaint. No graphical
process was launched and no performance improvement is claimed.

The prepared model exchange now accepts detached external object visuals instead
of only Creatures, retaining object kind and item ground-placement metadata in
both directions. Owner-bound placeable lights travel with their owner even when
they have no model index. Explicit foreign row owners and stray selection points
reject before mutation. The existing Creature placement/gallery restrictions
remain in their own validator. At that checkpoint, incoming overlay-bearing
scenes still rejected; the subsequent overlay handoff is recorded below.

Both client/test targets build. Seven `PreparedVisualExchange.*` tests pass,
including mixed Item/Door/Placeable/Waypoint/Sound models, restoration of metadata
and placeable lights, retained unrelated instance handles, and invalid inputs.
The waypoint pose test, two sound/door pose tests, and three area comparison
tests also pass: 13 tests, zero skips. Evidence:
`tmp/server-client-verification/prepared-object-exchange/`. Formatting and
`git diff --check` pass. These CPU tests do not establish graphical responsiveness
or complete Sound overlay replacement; no graphical process was launched.

Prepared visual exchange now includes owned overlays: vertices, draw indices,
sound dots, polygon points, picking bounds/ranges and visibility owners. It
preflights/stages all replacement and displaced arrays before publication.
Foreign owners, unowned incoming geometry and malformed later batch rows reject
without replacing models or overlays. The native/local debug refresh uses the
same compaction helper; Creature gallery/placement retains its overlay exclusion.
Subset outputs reserve their retained payload size rather than full-area capacity.
The bounded O(B * G) subset passes remain a stated cost, not a measured speedup.

Client and test builds pass. Evidence in
`tmp/server-client-verification/prepared-overlay-exchange/`: nine prepared
exchange tests, five prepared/native overlay regressions, one waypoint test,
two sound/door pose tests and three area comparisons — 20 tests, zero skips.
The new tests exercise multi-owner overlay replacement/restoration, draw-index
remapping, sound-dot and polygon-picking coordinates, unchanged model handles,
and atomic rejection of an invalid later owner. Formatting and diff checks pass.
No graphical process was launched. The loader still needs to prepare/exchange
only changed owners; stable Details publication and connected UI acceptance
remain unfinished.

Detached placed-object preparation now reuses the initial area's object
validation and construction loops. `build_placed_object_visual_scenes` accepts
1..16 prepared objects and borrowed recipe spans, creates no tile scene, and
publishes owned scenes only after the complete batch succeeds. It prepares the
retained model cache for the current resource generation before loading. Initial
area construction continues through the same shared implementation.

Client/test builds and 25 focused CPU tests pass, with zero skips. Evidence:
`tmp/server-client-verification/placed-object-preparation-fixed/`. Five
preparation/area validation checks cover matching initial waypoint transforms
and sound geometry, rejection of a deliberately wrong-generation cached model,
successful exchange, unchanged native object count, and invalid later batch
rows preserving output. The previous 20 comparison/exchange/overlay/pose checks
also pass. The first test run rejected an incorrectly packed empty model range
in the new fixture; the fixture was corrected without relaxing validation.
Formatting and diff checks pass. This verifies preparation, not connected UI
refresh or performance; changed-owner acquisition/loader integration and stable
Details publication remain open. No graphical process was launched.

Changed-owner acquisition and the production area loader are now connected.
Selected source indices (1..16, sorted and unique) use the existing asset graph
without tile/SET acquisition. Initial and subset scene preparation share object
conversion. The loader exchanges detached owner visuals in bounded batches,
retaining scene generation, camera, selection and unrelated model instances.
Structural changes retain the full replacement fallback. Presentation binding
and the applied acknowledgement wait until every owner batch completes; stale
scene/resource/publication fences reject the handoff.

All relevant client/test targets build. Evidence in
`tmp/server-client-verification/in-place-area-loader/`: 53 area-presentation,
10 acquisition, one subset-scene, five placed-object preparation, nine exchange,
five overlay, one waypoint, two sound-marker and three area-comparison tests
pass (89 total, zero skips). New regressions cover a changed sound with an
unchanged waypoint and a 17-owner refresh spanning two batches, including
acknowledgement ordering. The command audit still covers all 129 static IDs;
`git diff --check` passes. No GUI/GPU process was launched and no latency
improvement was measured. Stable Details publication, standalone previews and
connected graphical acceptance remain open. The user's latest “everything looks
good” confirms their tested drag/waypoint behavior; it is not evidence for this
new, separately implemented loader path.

Details authority retirement is now implemented as a singleton widget operation.
It retains owned rows/text/title, owner/tab/resource and child navigation,
increments the existing publication fence, strips row assignment/choice metadata
and closes stale text/choice controls. Invalid/native/absent snapshots and
exhausted counters reject before mutation. No additional display copy, token
system, network payload or per-row allocation was introduced.

Client and test builds pass. All 34 focused Details/text/choice lifecycle tests
pass, zero skips, in `tmp/server-client-verification/details-retirement/`.
The new tests check retained display and navigation, rejection of both old and
current-token scalar edits after retirement, same-owner replacement preserving
children, and invalid-input preservation. This is the verified widget operation,
not completed root-refresh integration: cancellation, loading placeholders and
application clear calls must still adopt it with exact session/owner checks.
No graphical process or performance measurement was run.

Details refresh integration now retains the existing demand in a suspended phase.
Suspension retires control tokens, closes exact child requests and retains the
display ownership fences. A same-owner/session/tab/language/service replacement
adopts the display without an empty placeholder; different selections and normal
cancellation still clear it. Workbench root/spatial-refresh cancellation uses
this path. Application teardown retains the suspended demand alongside the area
scene, clears it on loading failure, and waits for installed fresh Details before
restoring a text editor. Other child sections still follow their existing
cancellation/restoration paths.

Both client/test builds pass and the client is installed in `bin/rollnw-client`.
Evidence: `tmp/server-client-verification/details-refresh-correct-sequence/`:
37 Details/text/choice, 35 composed-workbench/invalidation and seven nested-grid
navigation checks pass (79 total, zero skips). New tests cover suspended display,
idempotent suspension, matching replacement, changed selection, explicit cancel,
changed session and composed workbench refresh after parent sequence advancement.
The first composed test correctly rejected the fixture's hardcoded sequence-1
reply to a sequence-2 parent; the simulated server now echoes the requested source
sequence. Production validation was unchanged. Formatting, diff and the
129-command ledger checks pass. No graphical process was launched, and no latency
claim is made. Remaining acceptance includes standalone previews, nested-item
display continuity, repeated invalidation during an already-loading replacement,
and graphical/Windows checks; the complete refresh milestone remains open.

Repeated Details invalidation now retains an already-owned ready display while
its replacement demand is loading. The same suspension path closes pending or
completed-but-unpublished records and retires their controls. Initial loading's
empty placeholder is explicitly excluded. Builds pass and the client is installed.
Evidence in `tmp/server-client-verification/details-repeated-refresh/`: 39
Details/text/choice and 35 composed-workbench/invalidation checks pass (74 total,
zero skips), including the two new regressions. Formatting and diff checks pass.
This covers interruption during Details acquisition; it does not establish
recovery from another root invalidation during scene asset preparation. No GPU
process was launched and no latency claim is made.

Next standalone seam confirmed by inspection: `browser_object_loading.cpp`
releases the owned scene in `release`, then calls
`ViewerSession::install_prepared_object` after asset preparation. That method
uses `set_scene`, whereas prepared visual exchange is currently area-only.
Standalone continuity therefore needs an explicit fenced scene handoff plus
loader/application retention, with coverage in `server_browser_object_loading.cpp`;
changing Details cancellation alone cannot preserve its viewport.

Standalone refresh is now wired through renderer, loader, viewport wrapper and
application cancellation. A small retained-scene record fences the exact
session/catalog/service/resource/owner and scene generation. Existing acquisition
keeps the old scene drawable until replacement assets are complete. Same-owner
handoff shares initial object validation and per-scene cache clearing, preserves
the camera/session clock, and advances scene generation. A different owner uses
normal installation. The viewport wrapper skips its separate camera-fit/restore
step for the retained owner. Navigation/failure clears only matching scenes;
stale cancellation cannot erase a successor. Details uses existing suspension.
There is no authored-resource download or new protocol/cache layer.

Client and `rollnw_browser_scene_test` build and the client is installed in
`bin/rollnw-client`. Evidence: `tmp/server-client-verification/standalone-refresh/`:
11 standalone loader/renderer checks and 53 area-presentation regressions pass
(64 total, zero skips). The new loader test refreshes all nine preview families
through encoded replies, checks old-scene visibility/camera until handoff, and
checks no native objects or authored files were acquired. New tests also cover
matching cancellation, successor preservation, stale-generation/different-owner
rejection and renderer camera/source/playback-setting preservation. Formatting,
diff and the 129-command ledger checks pass. No GPU process was launched.
Session-clock preservation is implemented in the shared handoff; model animation
can restart because its scene is rebuilt. Identical visual records are not yet
used to skip standalone reconstruction. Nested-item continuity, graphical/
Windows acceptance and invalidation during scene acquisition remain open.

Unchanged standalone preview records now preserve the actual scene instance.
The active demand retains its validated record columns; refresh compares them
before asset acquisition, fenced by owner, profile/rules and resource-manager
generations. Equal data acknowledges the new interest without rebuilding models;
empty Trigger previews use the equivalent fenced reuse path. New records or
generation mismatch still use the completed replacement path. Resource generation
is rechecked before publication because another consumer may publish between
advances. The retained-record cost is bounded by the existing response cap; this
does not remove record transfer or introduce profile-specific field tests.

Client and scene tests build; the client is installed. All 12 standalone tests
pass, zero skips, in
`tmp/server-client-verification/standalone-identical-records-waypoint/`.
The nine-family refresh regression now verifies exact scene pointer/generation
retention. Changed waypoint scale columns and mismatched resource/rules
generations exercise replacement. The first changed-data fixture used a creature
without a generic scale column and therefore correctly reused identical records;
the fixture now changes a real waypoint column and asserts that records differ.
Formatting and diff checks pass. No graphical process or latency measurement was
run. Unchanged previews no longer restart model animation through reconstruction;
changed visuals still may restart it. Nested-item continuity and the previously
listed graphical/acquisition-recovery gates remain open.

Retained standalone failure coverage now exercises malformed replacement records,
stale metadata, failed connection and expired acquisition lease after retaining an
installed scene. All four cases clear the owned display/root binding, retain a
diagnostic, avoid acknowledging replacement records, do not retry implicitly and
allow explicit retry after the fixture removes the failure condition. Native
object count remains unchanged. Production behavior already matched the contract;
this follow-up adds verification only. All 13 standalone tests pass, zero skips,
in `tmp/server-client-verification/standalone-refresh-failures/`; test build,
formatting and diff checks pass. This is CPU controller evidence, not graphical
failure presentation or real network reconnection acceptance.

Nested restoration's shared-cache seam is implemented. Inventory publication and
advancement can borrow the displayed widget's registered icon cache explicitly;
the normal single-grid entry points forward to that same implementation. Retained
parent advancement now passes the shared cache. Parent widget storage stays rows
only, and cancellation does not destroy the displayed cache's textures.

Client/test builds and all 26 focused CPU checks pass, zero skips: 19 inventory
lifecycle tests and seven nested-navigation regressions in
`tmp/server-client-verification/inventory-shared-cache/`. The new test acquires
17 rows across summary batches, verifies their icon sources resolve in the shared
cache while the hidden widget cache stays empty, and verifies row cancellation
preserves shared textures. Formatting, diff and the 129-command ledger checks
pass; the client is installed. Direct ancestor-page reconstruction still needs
to replace intermediate parent Details navigation before nested display
continuity is complete. No GPU process or latency measurement was run.

Direct ancestor-page reconstruction is now implemented for nested grid Items.
Restoration keeps the final Item's retired Details visible while reacquiring up
to 12 ordered ancestor pages through the existing inventory controller and shared
icon cache. Each page must still contain the next child before acquisition
continues. Only the final Item gets a new Details request; the resulting parent
frames support Back navigation. Changed session/root/language/selection or missing
membership cancels the restoration and releases the suspended display. Abandoning
restoration midway closes partial parents and resumes normal root Details.

Client/test builds and 84 focused CPU tests pass with zero skips: ten nested
navigation, 35 composed refresh and 39 Details/text/choice lifecycle checks.
Evidence: `tmp/server-client-verification/nested-details-continuity/`.
The fixture's old assertion that every applied reply requires installed selected
Details was corrected: ancestor replies may complete while selected Details are
suspended; the test now verifies the retained owner/publication instead.
Formatting, diff and the 129-command ledger checks pass. No GPU process or latency
measurement was run. This completes nested grid Details continuity at controller
level; nested Item preview continuity, Store ancestry, graphical/Windows checks
and invalidation during scene acquisition remain separate open gates.

Tier 1 follow-up: nested Item scene retention. The installed preview is a single
external-owner scene and an exact generation, plus a bounded record/assets demand.
The common refresh changes the root publication while retaining the selected Item;
variants may also change. Retire the old request, retain the matching scene during
replacement acquisition, then reuse the existing same-owner renderer handoff.
Session/service/owner/scene mismatch rejects retention; failed acquisition and
ordinary cancellation clear only the owned scene. This singleton viewport follows
the existing batch record/asset transforms. Linux CPU cost is one old scene plus
replacement staging, with no new protocol or cache. Simplification: reuse the
existing demand and renderer handoff rather than another preview owner/cache.
Done requires retained scene until handoff, camera continuity, failure cleanup and
successor protection in CPU tests; GPU presentation remains unverified.

Implemented the suspended Item preview demand and shell/workbench ownership
handoff. Old interests close before parent pages; the exact scene remains visible
through ancestor and Details acquisition. Same-owner replacement uses the existing
renderer handoff without clearing/refitting the camera. Ordinary cancellation,
failed replacement and failed root loading release the owned scene; successor
scenes survive. This also preserves the scene while changing preview variants.
There is no identical-record reuse yet for this separate Item viewport: a completed
replacement still rebuilds its preview and can restart animation.

Client/test builds, formatting, diff checks and the 129-command audit pass. The
client is installed. All 86 focused CPU tests pass with zero skips in
`tmp/server-client-verification/nested-item-scenes/`: 40 Item lifecycle, 11 nested
navigation and 35 composed refresh checks. The new tests use the supported empty
preview with null render resources and a synthetic external-owner scene; they
verify ownership, camera, request ordering and cleanup, not GPU model rendering.
One fixture initially assumed a replacement request opened before the old close
drained; it now pumps that close before checking acquisition. No GPU process or
latency measurement was run. Store ancestry, graphical/Windows acceptance and
root invalidation during scene acquisition remain open.

Tier 1 Store ancestry follow-up: input is one installed Store membership plus
zero to eleven ordered grid ancestors, owned titles and full ObjectHandle row
keys. Stock order is volatile; handles identify the intended same-session item.
Reacquire the existing bounded Store list, resolve its current index by key, then
use the existing selected-member request before grid acquisition and final Details.
Reject missing membership or changed root/session; never select a replacement by
old index. The displayed Details stay retired but visible. Linux CPU/network cost
is one bounded list acquisition plus one member request, then existing grid work.
Reuse VirtualListHost key lookup, BrowserLists and BrowserInventory; no new wire
format, duplicate row storage or intermediate Store Details publication. Done:
reordered stock restores the same item, nested Back reaches Store, removed stock
fails closed, and existing Store/icon/controller tests pass. Graphical validation
remains separate.

Store ancestry restoration is implemented. The captured intent contains the
Store member handle/title and the existing bounded grid chain. After refresh,
BrowserLists republishes current stock into the existing host; key lookup resolves
the new row index without emitting an activation event. The ordinary membership
request admits that row before restoring nested pages or final Item Details.
Back uses the freshly acquired Store/list frames. Missing stock cancels and clears
the suspended display rather than opening the replacement at the old index.

Client/test builds, formatting, diff checks and the 129-command audit pass; the
client is installed. All 66 focused CPU tests pass, zero skips, in
`tmp/server-client-verification/store-ancestry/`: 20 Store navigation/icon,
11 nested-grid and 35 composed refresh tests. New tests move the selected stock
item from index 0 to 100, restore both direct and nested Items while keeping final
Details visible, exercise Back, and remove the selected item before reacquisition.
The test acknowledgement hook now distinguishes a completed list acknowledgement
after missing-member cleanup from a selected-Details acknowledgement. No GPU
process or latency measurement was run. Graphical/Windows validation, identical
Item preview reuse and root invalidation during scene acquisition remain open.

Tier 1 repeated standalone refresh: an installed scene can already be retained
while its replacement owns incomplete records/assets. A second refresh must copy
the original retention fence, close the incomplete requests and drop staging,
then carry the same scene into the next demand. Reuse the existing exact session,
service, owner and scene-generation validation; reject mismatches. Cost remains
one retained scene plus bounded replacement data; capture copies the existing
bounded record vector, without adding a second scene or lifetime owner. Test
interruption before root acquisition and after changed preview records decode,
then verify a fresh unchanged result reuses the original scene/camera and no
interrupted display request is applied.

Recovery policy still needs an explicit server-resync signal. BrowserViews currently
collapses resync, rejection and unexpected closure into `invalid`; do not retry all
of these automatically. The shell observes installed presentation roots only, so
pre-install area invalidation still fails rather than reopening. Separate resync
from denial/closure before adding paced reacquisition, retain a bounded acquisition
lease across repeated changes, and test both initial and replacement loads.

Repeated standalone retention is implemented and installed. Capture/cancellation
now accept a still-current retained scene during loading, and shell teardown
preserves it through another root refresh. Existing exact lifetime fences remain
mandatory. All 14 standalone CPU lifecycle tests pass, zero skips, in
`tmp/server-client-verification/repeated-standalone-refresh/`; client/scene-test
builds, formatting, diff and the 129-command ledger checks pass. The new test
interrupts before root acquisition and after changed records decode, then checks
that unchanged final records reuse the original scene/camera and incomplete
display requests were never acknowledged. No GPU process was launched. Explicit
resync classification and initial-load reacquisition remain unimplemented.

Tier 1 explicit-resync recovery: preserve a boolean on each invalid view only for
server RNVI resync; rejection, closure and local failures leave it false. Loading
Area/standalone controllers close obsolete requests, discard staging, and reopen
using existing queue capacity checks. Keep the original acquisition start time
across resync; exhaustion fails visibly rather than restarting indefinitely.
Installed root refresh remains shell-owned, now limited to explicit resync.
An Area with already exchanged object batches discards its partial scene because
the old comparison snapshot is no longer valid. Common installed frames gain one
boolean only; retries pay existing acquisition costs and do not introduce queues,
threads or a wire revision. Verify encoded resync versus rejection/closure, changed
request identity, obsolete display non-acknowledgement and lease exhaustion.

Explicit-resync recovery is implemented in both loaders and shell dispatch.
BrowserViews records resync separately from rejection/closure while retaining the
existing invalid-state cleanup. Loading demands reopen through existing capacity
gates, retaining their original acquisition start. Standalone staging is dropped
without acknowledging obsolete display data; a current retained scene survives.
Partial area exchange discards the owned scene and rebuilds from the next snapshot;
that rare fallback does not yet promise camera/selection continuity. Scene
generation checks prevent partial-refresh cleanup from clearing a newer scene.

Client/browser/scene-test builds pass. 153 distinct CPU tests pass, zero skips:
83 wire/view lifecycle tests in `tmp/server-client-verification/explicit-resync/`,
plus 15 standalone and 55 area tests in
`tmp/server-client-verification/explicit-resync-partial/`. Encoded resync, rejection
and closure are distinguished; tests cover new request identity, non-acknowledgement
of interrupted records, expired acquisition rejection, initial Area recovery, and
resync after 16 of 17 changed objects were exchanged. The latter rebuilds all
geometry at the latest positions. Formatting/diff and command-ledger checks pass.
No GPU process or actual-host concurrency scenario was run. End-to-end shell
recovery, retained nested navigation through repeated resync, and graphical/Windows
acceptance remain open; these CPU tests do not close those gates.

Tier 1 repeated workbench restoration: input is the existing <=12-edge cold
intent plus the current retained display and acquisition state. A second refresh
can arrive while parent pages, final Details or the selected grid are pending.
Carry the same intent only when root/session/service, tab/resource, owner, language,
publication and surface still match; user navigation or page changes cancel it.
Restart acquisition at edge zero without copying subscriptions or granting access.
Cost is one bounded intent copy at refresh, not per-frame capture. Reuse the current
capture API and parent acquisition path; no new state machine or protocol. Verify
interruptions during parent and Details acquisition plus user-change rejection,
and retain existing Store/grid tests. Full-shell graphical acceptance remains open.

Repeated workbench intent capture is implemented and installed. Shell root/spatial
refresh now passes its pending restoration intent into capture. Matching retained
Details carry the original path, selected grid item and section forward with
acquisition progress reset; changed navigation, section, language, publication or
root/session/service identity rejects it. Existing membership acquisition still
validates every edge anew. No prior grants or request IDs are copied.

All 67 focused CPU tests pass, zero skips, in
`tmp/server-client-verification/repeated-workbench-refresh/`: 12 nested navigation,
20 Store navigation/icon and 35 composed Details checks. The new test interrupts
parent acquisition and final Details acquisition, verifies continued display and
final grid selection, and rejects a changed section or service generation.
Client/test builds, formatting, diff and the 129-command ledger checks pass.
Full-shell/graphical repeated-resync acceptance remains open; this test drives
the production controllers and encoded mock responses, not the rendered shell.

Tier 1 connected-workbench verification: extend the existing generated-project,
owned-server inventory drag fixture with production BrowserWorkbench navigation
and restoration. Input is one placed container, one nested container and one
carried item with durable UUIDs. Drive the existing widget drop, await the real
server resync, reacquire the root, and let the workbench restore selected Item
Details and grid. Repeat for personal undo/redo and compare the exact shutdown
JSON. The CPU-only scene supplies external server identities without model/GPU
construction; this proves connected controller composition, not rendered shell
acceptance. Reuse the fixture rather than another server harness. Cost is one
short-lived child server and bounded existing test deadlines; no product changes
are intended unless the acceptance test exposes a defect.

Connected workbench acceptance now passes against the owned production server:
normal Details/grid navigation enters the nested container, the real widget drop
commits, server root resync is observed, and BrowserWorkbench restores that same
container and its Details through move, undo and redo. The exact native CAF after
shutdown differs only in the final inventory position; local mutation epoch and
local undo history remain unchanged. The CPU fixture required the ordinary shell's
server-backed WorkspaceState flag, catalog-bound scene source and an empty
AreaRenderScene; initial failures were missing fixture setup, not product defects.

Evidence: `tmp/server-client-verification/connected-workbench-restore/` has the
new composed test plus both existing CAF drag tests passing (three tests, zero
skips). The additional standalone-blueprint test still fails at commit with the
known missing durable identity for a reference inventory child; see
[the source identity decision](server-inventory-authoring.md#standalone-reference-identity-decision).
It remains a failing acceptance test, not an expected-success claim. Test build,
formatting, diff and the 129-command audit pass. No product changes were needed
for this connected verification. Rendered shell/GPU/Windows acceptance remains
open; the CPU scene contains server identities but does not render models.

Tier 1 identical Item preview reuse: retain the installed validated record batch
separately from pending replacement records. Compare fresh results only for the
same retained owner, bindings, manifest/rules generations and resource generation.
Equal records retain the exact scene and acknowledge the new request; changed
records build normally and become the installed baseline only at scene handoff.
Recheck resource generation before reuse publication. Cancellation drops pending
records without relabeling the old scene. Cost is one bounded installed record
batch plus existing staging; no new protocol, resource scan or persistent cache.
Tests must prove exact scene retention, resource-generation replacement and that
interrupted changed records cannot authorize reuse of stale visuals. GPU animation
continuity remains unverified; no latency improvement is claimed without timing.

Identical nested Item preview reuse is implemented and installed. Fresh validated
records retain the exact owned scene only when owner/session, bindings, schema,
rules and resource generations match. Changed records remain separate until their
replacement scene is installed; interrupted acquisition drops staging without
changing the installed baseline. Resource invalidation between comparison and
publication forces replacement.

Evidence: `tmp/server-client-verification/identical-item-preview/` contains 117
passing CPU tests, zero skips: 50 Item preview, 12 nested inventory controller,
20 Store navigation/icon and 35 Details lifecycle checks. New parameterized cases
cover exact scene identity, resource invalidation and interrupted changed records
across area and standalone roots. Client/test builds, formatting, diff and the
129-command ledger checks pass. The client is installed in `bin/`. This verifies
controller and scene ownership behavior; rendered animation continuity and Windows
runtime acceptance remain unverified.

Tier 1 interrupted area exchange: a resync after one 16-owner batch currently
clears the scene because the old comparison snapshot describes only the original
visuals. Keep the bounded changed-owner indices as an outstanding repair set,
skip exact-snapshot reuse while that set is nonempty, and union it with changes
from the latest snapshot. Rebuild those owners through the existing paced batch
path; structural changes still take the existing full rebuild. Object ordering
and identity equality are already structural preconditions. Common uninterrupted
refresh is unchanged; interrupted refresh pays a bounded index sort/deduplication
and may rebuild some not-yet-exchanged owners unnecessarily. No new protocol or
state flag is needed. Test a 17-owner exchange interrupted after 16, followed by a
snapshot reverting all objects: preserve scene, camera and selection, repair all
owners and acknowledge only the latest complete snapshot. Session/generation or
lease failures retain existing rejection/cleanup. Graphical acceptance is separate.

Implemented and installed interrupted owner repair. Resync now discards asset
staging but retains the scene and bounded owner repair set. Reconciliation unions
that set with the latest structurally compatible changes; ordinary uninterrupted
refresh avoids the union's sort/deduplication. Exact-snapshot reuse is disabled
until repair completes. Structural changes still use the existing rebuild path.

All 70 focused CPU tests pass, zero skips, in
`tmp/server-client-verification/interrupted-area-repair/`: 55 area presentation
and 15 standalone refresh checks. The 17-owner regression interrupts after 16
exchanges, receives a snapshot reverting every owner, and verifies repaired
geometry, exact scene identity, camera and selection retention plus the latest
applied acknowledgment. This supersedes the earlier partial-exchange clear/rebuild
behavior documented above. Client/test builds, formatting, diff and the 129-command
ledger pass. Graphical and Windows acceptance remain open.
