> Historical execution record; not the live work queue.
> Current status and priorities: [server-client plan](../../server-client-plan.md).

<a id="legacy-factory-lightning-targets--tier-1-plan-2026-11-04"></a>

### Factory lightning targets — Tier 1 plan, 2026-11-04

**Frame / real data:** Abandoned Factory (1), `pl_agents_002`, shows stationary
flickering blue rays toward the origin. The same rays reproduce in a standalone
native-area capture with debug overlays disabled, excluding server projection and
encounter outlines. Its 50 tiles use 21 distinct models. Exporting their particle
definitions found four ordinary emitters and three lightning emitters; the latter
all import with targeting `none`. `tsw01_a03_01` has two emitter/reference-child
pairs, but the P2P-first guard prevents their targets from being bound. Output must
be beams between the authored emitter and reference nodes, transformed with each
tile instance. Scope is this importer defect, not a particle or protocol redesign.
If correcting the binding does not remove the rays, retain the reproduction and
continue isolating render passes rather than hiding effects.

**Patterns & Conventions Found:** `mdl_particle_import.cpp:171` selects targeting;
`:326` finds reference children; `:722` produces existing attachment indices and
fallback transforms. `preview_scene.cpp:846` resolves those to world endpoints.
`tests/model_particles.cpp:753` already covers Lightning with P2P enabled; extend
coverage to disabled P2P using that fixture and the existing GoogleTest style.

**Architecture Decision / Component Design:** Recognize Lightning before the P2P
guard, retaining the existing P2P policy for ordinary particles. Reuse the model
import batch and owned result arrays, source-node indices and viewer attachment
resolution. Models/flags are stable import data; world transforms and beam jitter
change during playback. Non-lightning emitters are the common case in this sample.
Missing reference children retain the existing import warning and external-target
behavior; invalid node indices retain existing authored-transform fallback. No
new ownership, wire format, configuration, thread or hot-path state.

**Implementation Map / Data Flow:** Modify `lib/nw/model/mdl_particle_import.cpp`
(target-mode ordering), `tests/model_particles.cpp` (regression), and this plan
(evidence). MDL emitter batch -> targeting classification -> reference attachment
indices/model-space fallback -> existing world-space endpoint update -> beams.

**Cost / platform:** Linux x86-64, Release build, existing shared CPU particle
simulation and Vulkan renderer; software Vulkan with two threads for bounded
headless verification. One reordered classification check at import; affected
lightning emitters now pay the existing child/index lookup once per import and
existing endpoint resolution at playback. No allocations or lookups are added to
ordinary per-frame particles. No speedup is claimed. No pointer-heavy hot path is
introduced; imported attachments remain indices into existing node arrays.

**Simplification:** Correct classification once and reuse attachment machinery;
no model-name exceptions, debug suppression, origin-specific checks, extra effect
state, or new runtime option. The existing fixture can express both flag values.

**Build Sequence / Define Done / Critical Details:** First demonstrate regression
failure with P2P off, then apply the ordering fix. Build with two jobs and run
model/particle/viewer suites without overlapping fixture-copy builds. Re-render
this actual area from the identical close-up camera and inspect that the origin
rays disappear while local effects remain. Preserve encounters. Install rebuilt
client/server tools through their existing CMake scripts. Hardware GPU behavior
remains unverified here; an unchanged blue-ray capture would falsify this diagnosis.

<a id="legacy-factory-lightning-targets--verification-2026-11-04"></a>

### Factory lightning targets — verification, 2026-11-04

Confirmed: the P2P guard left Lightning reference targets unbound at world origin.
The new regression failed on the old importer, including a simulated beam endpoint
of `(0, 0, 0)` instead of the fixture's authored `(0, 0, 2)`. Recognizing Lightning
first fixes the binding through existing attachment machinery. All **150**
`ModelParticles`, `RenderParticles` and `RenderViewerParticles` tests pass,
including P2P gravity/Bezier, P2P-enabled Lightning and transformed attachment
fallbacks. Builds of tests, mudl, client and server pass with two jobs.

The actual factory was rendered at camera `(35,30,15)` toward `(20,15,0)`,
1024x768, one warmup and one measured frame at 16 ms, software Vulkan/two threads.
`factory-native.png` shows long blue rays converging on the origin;
`factory-native-fixed.png` removes those rays while retaining local blue lightning.
`factory-native-fixed-debug.png` also retains the pink encounter boundaries.
All evidence is under `tmp/server-client-verification/`, including
`factory-lightning-{before,tests}.{log,xml}`, build/install logs, captures and
benchmark JSON. Client/server installation to repo `bin/` and both installed
`--build-info` checks succeed. Hardware GPU and Windows were not rerun; these
captures establish this defect's correction, not full visual parity or performance.

Final self-check: the plan states observed inputs, stable/volatile data, cost and
existing error behavior. The simplification pass removed the incorrect import
guard ordering without adding a new path or state. Existing batch import, owned
arrays and attachment indices suffice; no protocol, profile rules, per-frame
search, source-project write or asset-name policy was added. Formatting and
`git diff --check` pass, and retained plan history is byte-identical. No performance
improvement is asserted. All build/test/capture sessions have terminated.

<a id="legacy-inventory-item-clickback-composition--tier-1-plan-2026-11-04"></a>

### Inventory Item click/back composition — Tier 1 plan, 2026-11-04

**Frame / data:** complete the next normal-application connection: an explicitly
selected equipped or grid Item opens its received Details; Back restores the
owner's same inventory page/selection. The guild fixture has three Creatures,
including Priestess with authored equipment. Existing selected snapshots contain
18 equipment slots and sparse source-index grid rows, capped by the existing
1024-item page bound. Empty slots/pages are ordinary valid inputs; malformed,
stale or nonmember targets reject without native lookup. Nested containers, Store
navigation, Item child sections and previews require subsequent admission work.

**Patterns & Conventions Found:** `browser_details.cpp:28` already validates exact
page membership, context and lifetime. `browser_inventory.cpp:250` checks installed
page/summary/icon lifetimes. `object_workbench_view.cpp:3244` owns cold navigation
intents, and `:2064` rejects scrollbar releases using RmlUi's pressed ancestry.
`inventory_workbench_view.cpp:169` resolves sparse received indices. The normal
frame already prevents external Items from entering native preview construction.

**Architecture Decision / Component Design:** reuse the existing UI buttons and
navigation intent, adding explicit external publication identities. The UI queues
one owned, consumed-once navigation edge; the existing BrowserWorkbench coordinator
validates it against current Details and inventory publications and invokes the
existing nested Details API. One displayed nested Item is a singleton over the
existing batched page/inspection protocols. Native navigation stays distinct.

Retain exactly one parent inventory presentation while its Item is displayed.
Move its snapshot and page/selection facts into an inactive widget state; leave
the real icon cache at its registered address. Keep advancing the installed parent
controller against that retained state, so invalidation/leases still apply. No
second page copy or texture cache is populated. Back explicitly requests the
parent Details and restores retained rows with a fresh publication generation;
no repeat page/summary/icon transfer while the parent remains valid. If it
invalidates during an already requested Back, that explicit request may reacquire
it; otherwise invalidation clears the child, following the existing Details
contract. Cancel nested Details before closing its parent on navigation/session
teardown. Never send child-section requests for
the parent owner while displaying an Item; report unavailable sections explicitly.

**Data Flow / boundaries:** pressed control + current UI rows -> owned intent
(owner/item/tab, Details and inventory generations, page/selection) -> frame-time
scope/membership checks -> retained parent + nested Details -> existing owned
read-only widget. Back reverses presentation ownership. Source/metadata/language/
area/tab replacement cancels both; no retry on stable failed frames. Handles remain
server identities. No VM/DOM/native-object pointer survives an event callback.

**Cost / platform:** Linux owner thread, existing GNS compressed/paced transfers,
software Vulkan with two threads for GUI verification. Cold selection scans at
most one bounded page; stable frames perform existing controller identity checks.
Retention moves rows/text, adding one fixed widget header plus copied parent title,
not another page payload or textures. No network/wire/profile changes. No latency
or FPS improvement is claimed. ASSUMPTION: nested depth remains one for this slice,
as required by current server admission; deeper navigation is not implicitly added.

**Implementation Map / Build Sequence:** modify browser_workbench, existing
workbench navigation/markup and inventory button labels; extend their controller
and RmlUi fixtures. Verify equipped/sparse grid members, exact page/selection Back,
no repeated page acquisition, absent/colliding native handles, no mutations,
pressed/stale/replayed edges, invalidation, owner/tab/session replacement, delayed
receipt and cleanup. Run builds at -j2 separate from tests, then a normal guild
GUI check, install, and update this plan with evidence.

**Simplification / done:** reuse Details admission and the grid's icon cache;
retain the one already acquired page instead of refetching or copying a full object
graph. No new editor, transport, generalized navigation stack or automatic opening.
Successful click/Back with unchanged native/project state and no stale publication
proves this connection. Root-owner requests while an Item is displayed, a retained
page after teardown, or local resolution of server handles falsify it. Remaining
Item sections/preview and hardware GPU/Windows parity stay explicit open gates.

<a id="legacy-inventory-item-graphical-regression--lifecycle-correction-2026-11-04"></a>

### Inventory Item graphical regression — lifecycle correction, 2026-11-04

The first complete GUI attempt failed: installing nested Item Details replaces the
last inventory summary inspection in BrowserViews' two-slot inspection pool.
BrowserInventory then treats its deliberately closed summary as revoked and clears
the parent page/child. The new composition fixture synthesized an installed grid
without that real summary interest, so its passing result did not cover this edge.
Evidence: `tmp/server-client-verification/gui-item-navigation-complete/left-item.png`.

**Revised transform / cost:** summary strings are already copied into the published
grid; earlier summary batches are already closed as later batches replace them.
The exact live inventory page (including its observed members), Area source
sequence and information manifest generation govern all these owned strings.
Retire the final summary interest immediately after successful publication, using
existing close/ack plumbing, before the user can request Item Details. This removes
one persistent snapshot/inspection slot instead of adding retention flags or more
slots. Keep the page and icon interests and all existing loading-time summary
validation. A close failure fails the publication through existing cleanup.

**Verification:** add an assertion that real multi-batch publication closes its
final summary and leaves no inspection slot occupied after acknowledgments. Keep
summary revocation coverage during acquisition; add installed manifest invalidation
coverage. Rerun inventory/composition regressions and actual equipped click/Back.
Missing `ui/inv_slot_*.png` lookup from a non-bin working directory, the existing
selection highlight and title/text-policy mismatch are separate visual-parity
failures, not acceptance of this navigation change.

<a id="legacy-inventory-item-navigation--implementation-and-evidence-2026-11-04"></a>

### Inventory Item navigation — implementation and evidence, 2026-11-04

The existing equipped/grid Inspect controls now queue owned, generation-checked
navigation intents for the normal BrowserWorkbench coordinator. Explicit selection
uses existing page-scoped Details admission. Back reacquires only root Details and
restores the retained inventory rows, page and source-index selection; it does not
reacquire a valid page, summary or icon batch. The displayed texture cache never
moves, and the inactive parent cache remains empty. Native navigation is preserved.

Final verification:

- Client, server and test targets build at `-j2`, separate from tests. All **100
  tests in nine suites pass** in **77.371 s**, including the new navigation,
  RmlUi boundary and publication-lifetime regressions. Final artifacts:
  `tmp/server-client-verification/item-navigation-final.{log,xml}`. Earlier 85+14
  passing checks preceded the discovered GUI regression and do not replace this
  final result. The regression covers sparse source indices, equipment, page and
  selection retention, no repeated page transfers, stale/nonmember/replayed or
  unpressed clicks, rejected/receiving child requests, invalidation, replacement,
  absent/colliding native handles, and unchanged mutation/undo/dirty state.
- The bounded normal-shell GUI check on Linux/X11 with two-thread software Vulkan
  loads The Awakening and its guild Area, selects Priestess, opens equipped
  `Slam1d2` Details, returns to the same inventory, repeats from another equipment
  slot, uses the command palette, disconnects and closes with exit 0. Captures,
  action inputs, logs and driver identity are under
  `tmp/server-client-verification/gui-item-navigation-back/`. The unavailable Item
  Properties section displays its explicit diagnostic. The first complete run
  failed on the summary-lifetime defect; the subsequent opening-only run used the
  creature Back coordinates against the wider Item panel. Neither is recorded as
  successful click/Back acceptance.
- Final GUI logs contain no fatal/crash or inventory-invalidation markers. Session
  cache files are gone after close. SHA256 checks of the project manifest, module
  metadata and guild Area match before/after (`item-navigation-authored-*.json`).
  Both corrected installed executables in `bin` pass `--build-info`; install logs
  and build-info JSON are retained in the same evidence directory.
- The profile display-boundary check, all **129** command audit ledger IDs,
  clang-format and `git diff --check` pass. The retained historical plan suffix
  remains byte-identical to `04f0ccdee`.

Simplification / final self-check: reuse the existing request, UI intent and
close/ack paths; move one owned row batch rather than duplicate it; retire copied
summary interests rather than enlarge the inspection pool. No additional network
protocol, profile rule, native lookup, generalized navigation stack, shared cache,
authoring path or per-frame traversal was added. Error paths retain the existing
explicit failed/reset behavior. The selected workbench is the documented singleton;
array snapshots, publication generations and full server identities preserve its
boundaries. No latency/FPS improvement is claimed.

This completes click/Back composition only. Nested Item child sections, icons and
model preview, deeper containers and Store navigation remain open. The GUI also
shows missing empty-slot artwork from the non-bin working directory, the existing
oversized selection highlight, a hidden selected Inventory tab after Back, and
existing title/Details string-policy mismatch. Item child sections still have
unpopulated default bodies alongside their unavailable diagnostic; they are not
accepted as usable inspectors. Hardware GPU and Windows were not rerun.

<a id="legacy-nested-item-variables--tier-1-plan-2026-11-04"></a>

### Nested Item Variables — Tier 1 plan, 2026-11-04

**Frame / actual data:** finish the selected Item's Variables panel through the
existing scalar protocol. Priestess's three equipped guild Items have empty local
maps; existing scalar fixtures cover populated and multi-page tables. A live
inventory page/equipment row already admits that Item's Details, but Variables
currently permits only Module/Area roots and directly placed objects. Item model,
Appearance and applied-property providers remain subsequent parts of gate 2.
No new editing or descendant-object access is authorized by this read.

**Patterns & Conventions Found:** `view_subscriptions.cpp:560` already finds a
same-peer installed page for selected nested information and binds its lifetime.
`browser_views.cpp:690` sends bounded Variables batches; its common parent checks
and dependent-close handling already understand inventory parents.
`browser_variables.cpp:131` stages and publishes the complete read-only table.
`browser_workbench.cpp:223` retains the owner's grid while showing Item Details.
Extend those paths rather than create another controller or wire family.

**Architecture Decision / Component Design / Data Flow:** explicit Variables
section -> existing retained page request plus displayed full Item handle -> exact
page membership validation -> ordinary scalar request -> server capability,
same-peer page/source/membership checks -> existing bounded capture, paced transfer
and owned table publication. Capture the page context once; keep checking that
exact live page and Area, source, tab/root/publication and session. A page grants
only its returned Items' scalar values, never referenced object/location targets,
sibling pages, deeper containers or another client's interests. Back/section/tab/
selection replacement cancels Variables before changing its displayed root; the
parent inventory remains retained. Stable failures do not retry.

**Bounds / error / frequency:** use existing scalar batch, page, text and 16 MiB
selected-table bounds unchanged. Empty maps are valid. Unsupported peers may
reject the request; display that diagnostic with Back available, without native
fallback or broader requests. Values are immutable within the admitted source
sequence; navigation and replacement are explicit, volatile events. Source and
page invalidation clear only the owned table. Invalid membership rejects before
replacing the previous consumer. No filesystem or authoritative-object writes.

**Cost / platform:** Linux owner-thread client/server, existing compressed GNS
transport. Cold membership work scans the existing bounded page; stable checks
scan fixed interest slots. Capture/staging cost remains proportional to selected
local rows/text, with the existing table budget and no full Item serialization.
One displayed table is a singleton over the shared plural batch API; all retained
state is owned identities/strings/arrays, with no long-lived native/VM/DOM pointer.
No new performance target or speed improvement is asserted.

**Implementation Map / Build Sequence / verification:** extend server admission,
BrowserViews parent/membership checks, BrowserVariables scope facts, and nested
workbench section routing. Add same-peer/capability/receipt/source/parent-close
server cases, encoded multi-page nested receipt and stale-parent browser cases,
and actual coordinator Variables/Back coverage. Build at -j2 separately from tests;
run existing direct Module/Area Variables regressions as well, then graphical
Item Variables/Back, boundary/audit, install and retained-history checks.

**Simplification / done:** reuse existing scalar payload and table; no new schema,
capability bit, endpoint, profile name, native replica or generalized child stack.
The feature is done when the normal selected nested Item displays the server's
locals (including an honest empty table), preserves Back and parent inventory,
and rejects every target outside its live same-peer page. A parent-owner Variables
request while showing an Item, retained data after invalidation, native fallback
or any authored write disproves it. Other Item panels/preview remain open.

<a id="legacy-nested-item-variables--implementation-and-evidence-2026-11-04"></a>

### Nested Item Variables — implementation and evidence, 2026-11-04

The existing scalar Variables path now accepts Items from a live installed
inventory page. The client retains the exact page identity and Area source;
the server requires the same peer's installed page containing every unbound
selected Item. Capability, full native-handle and exact-sequence validation
remain mandatory. The ordinary owned read-only table publishes only complete
results. Section changes and Back retire the child without reopening the parent
inventory; page/source invalidation clears it without automatic retry.

Linux Release builds passed at `-j2`, separately from tests and GUI. **146 distinct
tests passed:** 90 client/controller/UI tests, 19 browser/scalar checks, 26 native
subscription checks, seven protocol/transfer checks and four real GNS loopback
cases. The new nested cases cover grid and equipped Items, a 33-row table across
three pages, foreign/mixed selections, receipt versus installation, missing
capabilities, another peer's page, stale sources, invalidation and Back. The first
GNS attempt failed at socket creation under the sandbox; all four tests passed
when rerun with local networking permitted. Logs/XML are
`tmp/server-client-verification/nested-variables-{regression,browser,targets,protocol,transport-loopback}.*`;
the rejected sandbox attempt is retained as `nested-variables-transport.*`.

The normal-shell software-Vulkan check used The Awakening's guild Priestess:
equipped Item Details -> Variables -> Details -> Variables -> Back, a second
equipped Item -> Back, command-palette disconnect and window close all passed.
The Item's empty local map displayed `No variables.` and Add Variable did not
mutate it. Populated/multi-page tables were verified in fixtures, not this GUI
sample. In the first synthetic-input run the first Variables click did not
activate the section; a repeat with the cursor aligned before clicking activated
it immediately. Both runs are retained in `gui-nested-variables*`; no application
cause for the first missed synthetic click was established. The confirming run
exited zero and both session-cache directories were released. Source hashes for
the project descriptor, Module and guild Area are unchanged. Client/server were
installed into `bin`, and installed build identities match the tested build.
Hardware GPU and Windows were not rerun; the previously recorded missing artwork,
selection highlight and hidden selected Inventory tab remain open UI defects.

Simplification/final review: extended existing page admission, scalar batches and
table/controller lifetime checks. No new wire version, capability, profile field,
native replica, recursive fetch, filesystem write or general navigation stack.
The common empty table follows the same bounded batch path. Membership checks
scan existing bounded page data; no performance improvement is claimed. The
profile-boundary guard, all 129 command-ledger IDs, formatting and whitespace
checks pass. Other Item sections and model/icon preview remain open.
The retained requirements/history suffix is byte-identical to `04f0ccdee`.

<a id="legacy-nested-item-properties--tier-1-plan-2026-11-04"></a>

### Nested Item Properties — Tier 1 plan, 2026-11-04

**Frame / data:** restore the existing Assigned Item Properties list when an
equipped/grid Item is opened from a server inventory page. The guild Priestess's
three equipped Items each contain one property (type 77, subtype 0, cost table 19,
cost value 1, no parameter). Existing tests also contain empty and 130-row lists.
No typical distribution beyond these observations is assumed. Available-property
catalogues and mutations remain outside read-only browsing; model/Appearance
presentation is the subsequent missing Item surface.

**Patterns & Conventions Found:** `nwn1/object_list.smalls:72` already produces
four owned display cells and availability flags using selected-profile rules.
`browser_lists.cpp:121` already stages bounded pages and publishes the complete
list into `VirtualListHost`; `workbench_lists.cpp` loads the installed section,
widget and row-limit policy. `browser_details.cpp:15` and `browser_variables.cpp`
show live page binding. Reuse these paths, the shared list codecs and the same-peer
page admission at `view_subscriptions.cpp:560`. No new property IDs or rules enter
the protocol or core engine.

**Architecture Decision / Component Design / Data Flow:** share Details' existing
Area-selection/page/Item input record with the list consumer as `BrowserObjectTarget`.
The installed Item Properties section selects the existing list binding. Validate
the exact retained page, owning placed selection and selected Item before replacing
the old list. Request only that Item's property rows through the existing list
batch. Server admission requires a same-peer installed page and exact source
sequence. Publish owned rows only after complete validation; retain page identity
until exit. The viewer selection stays on the placed owner. Back, section/tab/
root replacement and page invalidation retire the child; stable failure never
retries or falls back to native handles. A page grants no deeper inventory access.

**Bounds / cost / platform:** Linux client/server owner threads and compressed GNS
transport; page membership scans bounded existing arrays once at selection and
receipt. Stable checks read fixed interest slots. Existing limits remain: 16 pages
per batch, 128 rows/page, 16 KiB/cell, 1 MiB list budget and 16 MiB client staging;
the installed Item Properties UI allows 65,535 rows. Invalid/mixed owners, unknown
surfaces, stale sources and oversized text fail explicitly before publication.
Input is stable within the authoritative sequence; navigation is volatile. Work
and storage scale with selected property rows, never the Item's serialized graph.
One displayed list is a singleton over batch APIs. Full remote handles and copied
contexts are required identity data; rows are contiguous and no native/DOM/VM
pointer is retained. No latency or throughput improvement is claimed.

**Implementation Map / Build Sequence:** move the existing target record to
`browser_area_presentation.hpp`, update Details callers, extend list admission and
BrowserViews page dependency, bind the list controller and nested section routing.
Add encoded multi-page/membership/invalidation tests, coordinator navigation tests
and actual two-peer admission/close tests. Build at `-j2`, then test separately,
compare the normal GUI's Assigned row with the server/profile source, try mutation
controls, check source hashes/cleanup, install and checkpoint.

**Simplification / done:** reuse the existing producer, list, scalar-style page
checks and lifetime machinery; no parallel property protocol, new catalogue,
native replica or general child-navigation stack. Done means the selected Item's
properties render with existing labels and unavailable-cell behavior, remain
read-only, and disappear on invalidation without harming the retained inventory.
Wrong-owner data, transitive access, partial publication or authored writes fail
the gate. Hardware GPU and Windows remain unverified unless run separately.

**UI check refinement:** the existing Item template leaves add/remove buttons and
an edit hint visible even when the command boundary rejects mutations. During
normal Item hydration, disable only those mutation controls, label the view
read-only, and explain why the unrequested Available catalogue has no rows.
Keep Assigned rows selectable and keep all tabs and Back available. Verify these
attributes in the existing external-workbench DOM test and exercise the controls
in the normal GUI. This changes no command authorization or transmitted data.

<a id="legacy-nested-item-properties--implementation-and-evidence-2026-11-04"></a>

### Nested Item Properties — implementation and evidence, 2026-11-04

The existing Item Properties section now requests only the selected nested Item's
assigned-property rows. Details and lists share the existing flat Area/page/Item
target record; the list controller binds the exact page context without moving
the viewer selection away from its placed owner. Both server admission and client
receipt/install validate page membership. Section changes and Back retire only
the child list; invalidation clears rows without retry. Mutation buttons are
disabled, the hint states read-only inspection, and the Available pane explains
that property assignment is unavailable. Assigned rows remain selectable.

**186 distinct checks passed:** 119 client/controller/DOM tests, 18 browser checks,
33 native/profile/admission checks, nine protocol/transfer checks and seven real
GNS loopback cases. New cases cover grid and equipped Items, a 130-row collection
across two requests, rejection before replacing an earlier consumer, membership
changes before installation, page invalidation, Properties/Details/Back transitions,
and two peers independently installing and closing the same Item's lists.
Existing NWN producer tests compare all four cells and availability flags with
the legacy local projection; alternate-profile list admission remains covered.
Loops preserve native object counts and do not follow returned references.
Logs/XML are `tmp/server-client-verification/nested-properties-{client,browser,targets,protocol,transport}.*`.
Builds used `-j2` separately from tests and GUI; an initial test-fixture initializer
error was corrected, equipment fixtures now validate their real Creature-owned
page shape, and the final transport rebuild has no compiler warnings.

The normal-shell software-Vulkan run in `gui-nested-properties/` opens the guild
Priestess's equipped Slam1d2 Item and displays one Assigned row: `Monster Damage`,
unavailable subtype/parameter, and `1d2 Damage`. This matches the source's single
type-77/cost-value-1 property and exercises the actual installed server profile.
The same row remains inspectable on section return. Back restores the parent's
inventory; another equipped Item opens; palette disconnect and window close pass
with exit zero. A wider 1680x900 capture shows all four columns; the original
1280x800 layout retains its existing horizontal overflow. Available-property
catalogues were not requested. Hardware GPU and Windows were not rerun.

The bounded follow-up `gui-nested-properties-controls/` clicked the observed
Add/Remove buttons and highlighted cost cell: the assigned count and value stayed
unchanged, Back/disconnect worked, and exit was zero. Both session caches were
released. Hashes for the project descriptor, Module and guild Area match the
before-run values (`nested-properties-authored-{before,after}.json`). Client and
server were installed into `bin`, with build-info identities equal to the tested
binaries. Existing blank model/icon previews, oversized selection highlight,
Inventory-tab applicability/visibility and other previously recorded UI defects
remain open; this result does not claim full Item presentation parity.

Simplification/final review: extended the existing list producer, codecs, owned
list host and page lifetime. No new wire family, profile rule, catalogue download,
native replica or generalized nested navigation was introduced. The selected
workbench remains a singleton over existing batch APIs. Storage/work scale with
selected rows; no performance improvement is claimed. Item Appearance/model/icon
preview, deeper containers and Store navigation remain open.
The profile-boundary guard, 129-command ledger, formatting and whitespace checks
pass. Retained requirements/history remain byte-identical to `04f0ccdee`.

<a id="legacy-nested-item-icon-preview--tier-1-plan-2026-11-04"></a>

### Nested Item icon preview — Tier 1 plan, 2026-11-04

**Frame / data:** the server inventory already publishes owned icon source strings
for equipped and grid Items, but normal frame layout clears the Item preview for
external owners. Restore that existing icon panel without another transfer. The
observed guild fixture has three equipped Items; controller fixtures cover sparse
grid pages and empty/missing icons. No broader frequency distribution is assumed.
3D models/mannequins and Item Appearance remain separate unfinished consumers.

**Patterns & Conventions Found:** `browser_inventory.cpp` already acquires image
winners and `smalls_creature_inventory.hpp` stores contiguous inventory/equipment
rows with text slices. `browser_workbench.cpp:58` retains those rows while leaving
the registered texture cache at its original widget address. `item_preview.cpp:168`
hydrates the original panel, and `client_application_frame.cpp:175` currently
refreshes only native previews. Reuse these owners and the existing generated
texture registry; no protocol, rule producer, renderer or icon compositor changes.

**Architecture Decision / Component Design / Data Flow:** add an explicitly
external mode to the one displayed ItemPreviewState. A cold singleton refresh
selects one Item from the validated retained page, copies its generated texture
source, and uses the already registered inventory cache. It never resolves a
remote handle through ObjectManager. The existing controller validates page,
selection and Details before publication. External preview_object always returns
invalid, so native renderer and gender controls cannot consume the remote identity.
Root clear/Back/invalidation release the external source. Normal frame hydration
preserves a current external preview instead of running the native adapter.

**Bounds / ownership / cost:** Linux owner thread, RmlUi generated textures and
existing GPU upload. Installed page/cache/publication/resource generations are
stable until replacement; navigation is volatile. Selection scans contiguous
bounded page rows once and copies one source string; unchanged frames check fixed
identity/generation fields. Cache pixels remain singly owned and no VM/DOM pointer
is retained. Missing icons display the existing diagnostic; absent members,
non-ready/non-read-only pages and stale cache generations expose no image. No
network bytes, native replicas or new image composition are needed. One displayed
preview is a true singleton, consuming the existing batch-produced page. No
measured performance improvement is claimed.

**Implementation Map / Build Sequence:** extend `item_preview.hpp/.cpp`; integrate
publication/cleanup in `browser_workbench.cpp`, `object_workbench_view.cpp` and
`client_application_frame.cpp`. Add focused controller and DOM/native-collision
regressions in existing client test files. Build at -j2, then run client/icon tests
without concurrent builds. Exercise the normal guild GUI and source/cache cleanup,
install, and record evidence here.

**Simplification / done:** reuse the page already held for Back; do not request or
compose the icon again, duplicate textures, add another interest or invent model
rules. Done means grid/equipment icons match their retained inventory source,
remain through section changes, disappear on stale/closed roots, and never reach
a native model/mutation route. Invalid membership, extra requests, native object
creation or retained stale icons would disprove the approach. Actual model/armor
preview, hardware GPU and Windows remain unverified by this slice.

<a id="legacy-nested-item-icon-preview--implementation-and-evidence-2026-11-04"></a>

### Nested Item icon preview — implementation and evidence, 2026-11-04

The normal nested Item panel now displays the retained inventory icon. The
singleton adapter copies only the selected generated source string, keeping the
registered inventory texture cache at its original address. Installed frames do
not rescan/recompose the page, add requests or create native Items. An explicit
external preview returns no native render object and rejects mannequin controls,
including when a remote handle collides with a local Item. Root clear, Back,
page invalidation and stale cache generations remove the displayed source.

**Verification:** `rollnw-client` and `rollnw_test` build at `-j2`. The first build
reported one test-variable shadow warning; it was renamed, the final build is
warning-free, and the affected DOM test was rerun successfully. **100 distinct
client tests pass**: 11 inventory/compositor tests (including server/native pixel
parity), three existing native preview tests, 14 external-workbench tests,
15 inventory controller tests, 13 Details tests, eight coordinator tests, nine
Item navigation tests, 21 Details invalidation cases and six new grid/equipment
icon cases. The new coverage checks retained pixel-buffer identity, no additional
icon/page requests, stable frames, section navigation, Back, source invalidation,
missing/stale/malformed sources, and native-handle collisions. The profile boundary
guard and 129-command audit ledger also pass. Formatting and `git diff --check`
pass; retained requirements/history still match `04f0ccdee` byte-for-byte.

**Normal graphical check:** one bounded Linux/X11 software-Vulkan run with
`LP_NUM_THREADS=2` opened The Awakening, the guild Area, Priestess inventory, and
Slam1d2. The existing preview panel showed the same creature-weapon icon as its
equipment slot through Details, Item Properties and Variables. Back retained the
inventory; a second equipped Item displayed its icon; palette disconnect and
normal close succeeded with exit 0. Screenshots were inspected. No session-cache
children remained after exit. Hashes of `rollnw.json`, `shared/module.ifo.json` and
`shared/areas/rad_guild_002.caf.json` are unchanged; this is not a whole-project
hash audit. Source Item data was read only.

**Artifacts:** `tmp/server-client-verification/nested-icon-{build,final-build,
client,final-client,boundary,audit}.log`, client XML results, authored before/after
hash JSON, install logs and matching client/server build-info JSON. The bounded
GUI actions, screenshots, driver proof, client log and exit record are in
`tmp/server-client-verification/gui-nested-icon/`. The verified client and server
are installed into `bin`; their build metadata matches the build tree (pre-commit
identity `53c77bbc59ff.dirty`).

**Simplification / final check:** no new network, asset, renderer or profile path
was needed. The existing page lifetime owns the image and selection; one string
and explicit external identity are sufficient. The common frame checks are fixed
size, invalid data exposes no image/native fallback, and no performance gain is
claimed without measurement. The stated icon gate passes. Item Appearance and
3D model/armor previews remain unfinished, as do deeper containers/Store navigation
and the other plan gates. Existing Item Inventory-tab applicability, narrow layout
overflow, empty-slot artwork from repository-root launches and the green selected
object highlight are unchanged observations. Hardware GPU and Windows were not
rerun for this slice.

<a id="legacy-server-item-appearance--tier-2-implementation-plan-2026-11-04"></a>

### Server Item Appearance — Tier 2 implementation plan, 2026-11-04

**Frame / real data:** restore the normal Item Appearance parts and color
inspection, including equipped/grid Items opened from server pages. Existing
`nwn1.item` producers yield zero/one/three/19 ordered part rows depending on model
type and zero/12/120 color rows (global plus per-part channels). The guild's
creature weapons use one simple part; the cloth/weapon fixtures exercise armor
and composite models. Source changes are fenced by the installed Area/page
sequence; selection and section changes are volatile. No broader distribution or
latency target is assumed. Standalone model/armor preview acquisition remains the
next consumer of server-resolved visuals; this step must not replace it with a
local object or full Item download.

**Patterns & Conventions Found:** `nwn1/item.smalls:928,1209` already derives
part/color presentation; `nwn1/information_records.smalls` registers selected
profile record producers. `workbench_appearance.cpp`, `browser_appearance.cpp`
and `appearance_view.cpp:548` already select, validate and own Appearance batches.
`browser_lists.cpp:22` supplies the exact retained-page binding pattern.
`ItemEditorDataModel` owns the existing RML rows and selectors; it currently
routes every selector through native commands. Extend these paths; no new wire
kind or parallel Item editor.

**Architecture Decision / batch contract:** add named profile records for Item
parts (part, label, value, detail, per-part-colors, split-model/variation, reset)
and colors (part, channel, label, effective/stored values, palette, inherited).
The installed UI declares their source/column bindings. Existing selected record
requests accept 1..16 owners and at most 16 record selections; each Item consumes
two selections. Every role fits one existing 128-row page. Results copy into
WorkbenchAppearance's existing owned per-owner batch, then into the original
Item data model for the selected root. No VM/native/DOM pointer survives a call.
The consumer retains full server handles because they are protocol identities,
not lookup pointers. Native object lookup is forbidden for these rows.

**Component Design / Data Flow:** server profile wrappers batch the existing Item
producers with explicit owner/propset/argument validation. Extend Appearance
bindings and owned validation with Item roles. The existing controller binds the
selected Item to its exact installed inventory page while retaining the placed
viewer selection; common information-record admission/receipt/install remain in
force. Publication occurs only after both roles validate. Back/section/root/page
replacement close the child and clear the owned model; stable failure never
retries. The backend fences native refresh/commands while the external model is
active. Color open/channel/Back navigation uses the copied data locally; model
choice/reset, palette application and inheritance mutations stay disabled.

**Bounds / failure / cost:** Linux server/client owner threads, compressed GNS
records, existing RmlUi model. Parts/colors are contiguous cold arrays bounded to
128 rows each; part/color identifiers are nonnegative except global color part
-1, model/stored values are bytes, effective palette indices must fit the existing
176-cell widget and palette assets. Reject duplicate keys, foreign part colors,
invalid UTF-8/text bounds, out-of-range values and stale sources atomically with
context. A singleton view consumes a batch of one; network/storage scales with
selected part/color rows, with no inventories, option catalogues or texture/model
bytes added. Stable frames compare owned publication/context fields. No latency
improvement is claimed. No new worker, cache, synchronization or abstract API is
needed.

**Implementation Map / Build Sequence:** extend profile declarations/wrappers
and UI bindings; extend WorkbenchAppearance and BrowserAppearances plus nested
coordinator routing; extend the existing Item data model with an external
read-only publication and local color navigation, backend fencing and frame
handoff; bind read-only control states in the original RML. Verify server/profile
parity, alternative source/column names, malformed batches, exact page lifetime,
independent peer admission, native-handle collisions and mutation suppression.
Build at -j2, run tests separately, perform a bounded real-module graphical check,
record source/cache cleanup and install evidence before checkpointing.

**Simplification / done:** reuse the generic records, Appearance controller and
original Item widgets. Do not fetch editable model catalogues, install Item
replicas or transmit UI markup. Done means selected part values and effective /
inherited colors are inspectable with original navigation, no authored mutation
can escape through direct data-model events/native commands, and cancellation
clears old data without disturbing the retained inventory. Native local behavior
must keep passing. Wrong-owner output, partial publication or local rule lookup
for a remote Item disproves the design. The model-preview and remaining full-plan
gates stay open; hardware GPU and Windows require their own runtime evidence.

<a id="legacy-server-item-appearance--implementation-and-evidence-2026-11-05"></a>

### Server Item Appearance — implementation and evidence, 2026-11-05

**Implemented:** selected Items use two named profile record sources for the
existing part/color producers. Installed UI bindings resolve source and column
names; the shared protocol has no new Item-specific message or profile policy.
The existing Appearance controller accepts placed Items or Items admitted by an
exact retained inventory page. Nested navigation preserves the placed selection
and parent page. Complete validated rows publish into the original Item data
model. Color/channel/Back navigation uses owned rows locally; model selection,
reset, palette application and inheritance mutations are disabled, including
forced data-model callbacks. External publication fences native editor refresh
and commands. Stable publication handoff preserves the selected color channel.

**Verification:** 116 distinct Linux checks pass: 113 client/profile tests plus
three live two-peer GNS tests. The main run passed 105; fixture search-path and
sorted-manifest corrections were followed by 17 passing focused cases (eight
newly passing plus nine repeats). The final transport run passed all three.
Evidence is in `tmp/server-client-verification/item-appearance-tests.{log,xml}`,
`item-appearance-rerun.{log,xml}`, and `item-appearance-transport.{log,xml}`.
Coverage includes native/profile parity for armor and composite weapons,
unchanged serialized Items/object counts/mutation epoch, alternative source and
column names, equipment/grid membership, stale page invalidation without retry,
10 invalid Item reply cases on both page shapes, nested coordinator switching and
Back, existing external/native workbench boundaries, native Item editing, and
forced RML mutation suppression with locally navigable colors. Two peers must
independently install their inventory pages; receipt or another peer's installed
page is insufficient. Closing either page retires only its child records.

**Measured payload:** the fixture armor's 19 parts and 120 colors occupy 494
compressed payload bytes per peer through the existing paced transfer. The
combined armor/composite-weapon record fixture encodes to 5,090 uncompressed
bytes. These are different selections, not a compression-ratio comparison.
No full authored Item, option catalogue, inventory graph or asset bytes are added
by Appearance inspection. No latency or hardware-GPU performance claim is made.

**Graphical evidence:** bounded X11/software-Vulkan runs (`LP_NUM_THREADS=2`)
loaded The Awakening and its dependencies through the normal shell. Slam1d2's
single model row and retained icon rendered correctly. Brownie Outfit showed its
armor parts/variations, global color palette, channel switching, inherited Belt
colors and icon. Palette highlights matched the source's Cloth 1=29 and Leather
2=30. Back restored the parent inventory; command-palette disconnect and normal
window close succeeded with exit 0. Evidence: `gui-item-appearance/` and
`gui-item-armor/` under the same artifact directory, especially
`simple-appearance.png`, `armor-appearance.png`, `global-colors.png`,
`second-channel.png`, `part-colors.png`, and `back-inventory.png`.
The first exploratory run's later synthetic navigation missed its intended
second creature; the subsequent warped-pointer runs verified the armor route.
The final armor run used the normal executable directory so relative palette
and slot images resolved; arbitrary-working-directory image resolution remains
an existing limitation. Checked SHA-256 values for project configuration,
module IFO and guild CAF are unchanged (not a full-project audit), and completed
sessions left no cache files.

**Checks / deployment / limits:** client, server, main test and transport targets
build at -j2. Profile display-boundary check, all 129 command-ledger entries,
clang-format on the 17 modified C++ files and `git diff --check` pass. Client and
server install into `bin`; installed/build `--build-info` identities match
`0.3.0-dev+g9a600db47749.dirty` for the client and
`0.1.0-dev+g9a600db47749.dirty` for the server (tested pre-checkpoint builds). Retained issue
history remains byte-identical to `04f0ccdee`. The simplification pass reused
existing producers, records, controller and RML model; it added no replica,
protocol family, worker, persistent cache or model-option downloads. The frame
handoff is a singleton for the one active Item panel; rows remain bounded owned
batches. Full ObjectHandles remain server identities, never local lookup keys.
Item 3D/armor preview acquisition, remaining nested sections, earlier acceptance
failures, other document routes, hardware GPU and Windows checks remain open.
The larger plan and editing gates are not complete.

<a id="legacy-item-preview-parent-context--tier-2-design-2026-11-05"></a>

### Item preview parent context — Tier 2 design, 2026-11-05

**Frame / inspected data:** native armor previews use the inventory's Creature
body when it is humanoid, otherwise the profile's default mannequin, and permit
male/female preview variants. `toolset/item_preview.smalls:19` owns this policy.
The received Item Appearance rows alone cannot reproduce that body. Existing
selected record producers receive only owners and integer arguments; the server
already admits nested Items from a live inventory page but retains only the
flattened member set (`view_subscriptions.hpp:53`), losing the member-to-owner
relation which capture already has. Native Items have no owning-container
back-reference. Neither passing arbitrary parent IDs from a client nor scanning
all world inventories is an acceptable substitute.

**Patterns & Conventions Found:** use `WorkspaceInventoryPage.selection.owner`
and its existing grid/equipment membership, `ViewSubscription.inventory_parent`
and source invalidation, `Runtime::profile_record_sources`' grouped producer
batches, and `capture_workspace_information_records`' immediate rooted capture.
The current profile hook, schema, wire version and ordinary two-argument producers
remain valid. This is a server-local data contract, not a new UI/wire message.

**Architecture Decision / batch contract:** retain sorted `(member, parent)`
ObjectHandle pairs in each installed page subscription. Multiple occurrences of
one member under the same parent collapse; conflicting parents reject the page
atomically. Admission selects the same live same-peer page as today. For each
selected record, supply its admitted parent or the invalid handle for a directly
bound/top-level object. Producers may optionally declare a third aligned
`array!(object)` parameter for these host-supplied parents. Existing two-argument
producers retain their exact call shape and no additional VM array. The runtime
validates all nonempty parent handles before any provider runs; it does not invent
ownership or perform network admission. Results are still ordinary reflected
record rows, owned after immediate capture. No client can choose the parent.
Parent lifetime and source changes are fenced by the existing page subscription.

**Component Design / Implementation Map:** extend the server-local
`ProfileRecordSelection` with a parent and declaration metadata with signature
arity; extend profile signature validation and grouped invocation. Extend
workspace record capture with an optional aligned host parent span. Replace the
page's existing membership array with the two-handle rows and use its item key for
membership/parent lookup. Preserve observed-object invalidation and all other
request paths. Document the optional producer argument beside the API. Add
alternate-profile runtime/GC/preflight and live two-peer page tests before using
the contract in the NWN preview producer. Do not alter ObjectManager or authored
storage to manufacture containment.

**Bounds / cost / platform:** Linux server owner thread, <=16 selected records,
existing bounded inventory pages and observed members. Each membership capacity
slot grows from one 8-byte handle to two; the existing reserve includes repeated
members and empty equipment slots. At the current 16 pages, 100 cells and 18
equipment slots per page, the added reserved payload is at most 15,104 bytes per
page interest (allocator overhead excluded). Capture deduplicates logical members
without shrinking the allocation. It sorts a cold bounded page batch once; admitted parent resolution
uses the same sorted member index, O(log M) per record. Optional producers allocate
one additional <=16-element VM object array per grouped invocation. The common
two-argument path adds no context array or per-frame work. Duplicate ownership,
stale parents, mismatched span lengths, invalid signatures and incomplete batches
reject with breadcrumbs and retain prior output. Full handles are necessary
server identities; stored rows remain contiguous and no native pointers escape.
No throughput/latency improvement is claimed.

**Simplification / sequence / done:** preserve the existing membership table
instead of adding a world ownership index, preserve the records wire instead of
adding parent IDs, and use optional producer arity instead of a second record
registry. First prove this prerequisite with generic profiles, installed-page
admission, independent peers, GC and stale-source checks. Then add pure profile
Item visual/mannequin producers, received-visual asset/scene preparation, and
installation into the existing Item preview viewport with gender/drag/zoom and
full cancellation tests. The larger Item preview is not done at the context
checkpoint. ASSUMPTION: direct containing Creature is the relevant source for the
currently supported one-level nested UI; deeper container navigation must extend
its admitted ancestor context before claiming native ancestor-preview parity.
No unrelated UI change, whole-project copy or core ownership rewrite is planned.

<a id="legacy-item-preview-parent-context--implementation-and-evidence-2026-11-05"></a>

### Item preview parent context — implementation and evidence, 2026-11-05

**Implemented:** installed inventory subscriptions retain sorted Item/parent
handle pairs from their captured pages. Same-parent duplicates collapse; conflicting
parents reject before publishing a subscription, pin or snapshot. Nested named
record selections receive context only from a live installed page belonging to
that peer; directly bound objects receive the canonical invalid parent. Existing
page close, grant, source and observed-handle invalidation also fence child records.
There is no new request field, protocol version, ownership index or native replica.

Profile record producers may optionally accept a third aligned object array.
Two-argument producers keep their original invocation. Whole-batch preflight
validates exact live parent handles, rejects self-parent and malformed invalid
handles, and rejects repeated selections even when their supplied host context
differs. The runtime validates handles; the host admits relationships. Grouped
sources run once and retain original selection order through rooted capture. The
API, core declaration comments and profile-package documentation describe the
host-only contract and its lifetime. Parent-count failures include actual selected
and supplied counts in the existing error-context breadcrumbs.

**Verification:** 55 distinct checks pass: 47 native/runtime/subscription tests
and eight real GNS loopback tests. Alternate-profile coverage uses only core
objects and ordinary records, with no NWN propsets. It verifies mixed two/three-
argument providers, differing parents, top-level invalid parents, input-order
restoration after grouping, GC survival, invalid signatures, stale/forged/self
handles, duplicate selections and retained output on rejection. Native page tests
cover repeated equipment across pages, conflicting owners, exact parent-span
length, same-peer installed-page admission, independent close and source resync.
The two-client alternate-profile transport test receives parent-derived record
values without client parent IDs; seven existing inventory/icon/variable/list/
appearance/record transport checks also pass. Native object counts stay unchanged.

The first native run passed 46/47; the remaining test's synthetic Creature lacked
valid visual appearance metadata and failed root registration before the new
path. Correcting that fixture produced the final 47/47 run. The rebuilt client,
server and focused test executables pass; final build diagnostics contain six
warnings from vendored Taskflow/std::function instantiations, none from changed
code. Formatting, whitespace, the profile boundary check and the complete
129-command audit pass. The retained issue-history suffix is unchanged.
Evidence is retained under `tmp/server-client-verification/record-parent-*`
(build/install logs, native and GNS logs/XML, and `record-parent-summary.json`).

Both tools are installed in `bin` and their build-info matches the build tree:
client `0.3.0-dev+g6fb10461a112.dirty`, server
`0.1.0-dev+g6fb10461a112.dirty` (pre-checkpoint build identities).
No graphical behavior changed in this prerequisite, so this does not claim new
GPU, Wayland or Windows validation. No throughput or latency improvement is
claimed; the bounded storage/allocation costs are stated in the design above.

**Simplification / self-check:** extend the existing page membership table and
record batching/capture path; avoid a world scan, containment registry, client
parent IDs and local native mannequin copies. Common existing producers allocate
no parent VM array; errors reject the batch with owning diagnostics. All plan
criteria for the context prerequisite now pass. Item 3D/armor previews remain
open: next implement pure profile Item/mannequin visual producers, then received
asset/scene preparation and installation into the existing viewport. Deeper
ancestor context, the remaining application work and platform gates remain open;
the overall plan is not complete.

<a id="legacy-resolved-item-preview-producers--tier-2-design-2026-11-05"></a>

### Resolved Item preview producers — Tier 2 design, 2026-11-05

**Frame / data:** the next required output is the same standalone Item or armor
mannequin shown by the local Item viewport, acquired as resolved visual data.
`toolset/item_preview.smalls:19` currently writes a private mannequin; its body
policy is human appearance 6 unless the source Creature resolves as humanoid,
20 body parts, four body colors, phenotype, wings/tail and gender -1/0/1. Native
armor rows use mirroring, skin/tattoo substitution, robe hiding and attachment
helpers in `nwn1/creature.smalls:659,947,1007`. Standalone Item rows use
`nwn1/item.smalls:2191,2318`; palette inheritance already lives at `2234`.
Observed fixtures include `cloth028.uti`, `pl_agent_001.utc`, and ordinary/composite
base-game Items used by existing native preview tests. Common input is one
selected Item; existing records permit <=16 selections, hence <=8 setup/model
pairs. Inputs change on selection, source revision or preview gender, not every
frame. Authored inventories, properties and spell data are not visual inputs.

**Patterns & Conventions Found / Architecture Decision:** reuse existing model
resolvers, core visual row semantics, PLT channels, named record batching and the
host-admitted parent from the previous checkpoint. Extract the native mannequin
body policy into a pure bounded profile value batch and make the old configure
function consume it, so default/source policy has one definition. Extract the
existing body-part/robe row calculation to accept resolved body inputs; native
visual application continues using those same helpers. No native preview objects
are created by record producers and no live visual state is temporarily changed.
Keep all NWN mannequin/body/armor decisions in `nwn1` scripts.

**Component Design / Implementation Map:** modify `nwn1/creature.smalls` with a
20-part/four-color body value and pure Item-preview body/model batches; retain
native wrappers and their existing equipment pass. Modify `nwn1/item.smalls` to
expose its existing inherited palette values and standalone model row batch.
Add `nwn1/item_preview.smalls` for selection validation and flattened setup/model
records, declared by `nwn1/information_records.smalls` and wrapped by `nwn1/profile.smalls`.
Modify `toolset/item_preview.smalls` to apply the shared pure body policy to its
private native mannequin. Extend `rollnw_client_appearance_records.cpp` with
record/native parity, mixed batches, malformed input and no-mutation checks;
retain the existing Item/Creature preview tests as regression coverage.

**Batch contract / transform:** Item owners + one gender argument (-1 source,
0/1 explicit) + aligned trusted parents -> validated Item/source selections ->
owned profile body values -> resolved rig setup and model/attachment rows with
base and per-row palettes -> ordinary bounded named records. Setup is exactly one
row; standalone models are <=3 plus existing default fallback, mannequin models
<=130. Rig candidates are <=3 and colors 0..255. Reject malformed owner/propset,
arguments, unavailable required body assembly, oversized rows, bad colors or stale
handles before publishing any result; retain prior output and contextual diagnostics.
Non-Creature parents and nonhumanoid source Creatures use the existing human
fallback. Empty optional parts use existing resolution behavior. Model filenames
are resolved policy output, never policy selectors in C++.

**Cost / platform / lifetime:** server owner thread on Linux; bounded linear reads
of 20 parts/four colors per body, and at most 130 model rows per selection. Two
record sources independently produce their bounded values (no persistent cache,
world scan or object allocation). Arrays/rows are VM-rooted during capture and
copied into existing <=1 MiB owned records. Local asset lookups/HAKs and received
module dependencies remain the later client acquisition path; documents are not
transferred for previews. Measure encoded/compressed fixture bytes and report
actual counts. This is a correctness milestone, with no performance improvement
claim. Full ObjectHandles identify server inputs; output traversal is indexed
contiguous row data and retains no native pointers.

**Simplification / build sequence / done:** first share the existing body/default,
part, robe and palette calculations instead of duplicating them or creating
server mannequins. Then expose the two named record sources and compare all
output fields with native previews for both genders, default and source bodies,
robe/part overrides, ordinary/composite Items and mixed batches. Assert source
serialization, native visual signatures, object counts and mutation epoch are
unchanged by capture. Finally reuse these rows in the existing viewport through
received asset/scene preparation and cancellation/install barriers; that subsequent
client integration and graphical check remain required for Item preview completion.
ASSUMPTION: direct admitted parent remains the source used by the current one-level
inventory UI; deeper ancestor navigation is still an open later requirement.
The existing renderer's identity/kind assumptions must be checked when adapting
an Item-owned mannequin scene; no fabricated Creature handle may replace the
server Item identity.
